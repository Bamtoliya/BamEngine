#include "Renderer.h"
#include "EngineServiceSlot.h"
//RHI
#include "RHI.h"
#if !defined(__EMSCRIPTEN__)
#include "SDLGPURHI.h"
#include "VulkanRHI.h"
#else
#include "WebGPURHI.h"
#endif
#if defined(_WIN32)
#include "DirectX12RHI.h"
#endif
#include "RenderPass.h"
#include "RenderPassManager.h"
#include "DeferredProfilePasses.h"
#include "RHIPipeline.h"
#include "RHIBuffer.h"
#include "Shader.h"
#include "Texture.h"
#include "LightManager.h"
#include "RaytracingSceneManager.h"
#include "TimeManager.h"
#include <algorithm>
#include <cmath>

namespace { Engine::EngineServiceSlot<Renderer> s_RendererSlot; }

Renderer* Renderer::CreateInstance(void* arg)
{
	auto* instance = new Renderer();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void Renderer::BindActiveInstance(Renderer* instance) noexcept { s_RendererSlot.Bind(instance); }
void Renderer::UnbindActiveInstance(Renderer* instance) noexcept { s_RendererSlot.Unbind(instance); }
Renderer* Renderer::Create(void* arg) { return s_RendererSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
Renderer& Renderer::Get() { return s_RendererSlot.GetRequired(); }
int32_t Renderer::Destroy() { return s_RendererSlot.DestroyActive(); }
bool Renderer::IsCreated() noexcept { return s_RendererSlot.IsBound(); }

#pragma region Constructor&Destructor
EResult Renderer::Initialize(void* arg)
{
	if (!arg) return EResult::InvalidArgument;

	CAST_DESC
	m_RHIType = desc->rhiType;
	switch (m_RHIType)
	{
#if !defined(__EMSCRIPTEN__)
	case ERHIType::SDLGPU:
		m_RHI = SDLGPURHI::Create(desc->rhiDesc);
		break;
	case ERHIType::Vulkan:
		m_RHI = VulkanRHI::Create(desc->rhiDesc);
		break;
#endif
#if defined(_WIN32)
	case ERHIType::DirectX12:
		m_RHI = DirectX12RHI::Create(desc->rhiDesc);
		break;
#endif
#if defined(__EMSCRIPTEN__)
	case ERHIType::WebGPU:
		m_RHI = WebGPURHI::Create(desc->rhiDesc);
		break;
#endif
	default:
		return EResult::Fail;
	}

	if (!m_RHI)
		return EResult::Fail;

	m_GpuDrivenGeometry.Initialize(m_RHI);
	return EResult::Success;
}

void Renderer::Free()
{
	// GPU 파이프라인 및 RHI를 해제하기 전에 Render Thread를 반드시 플러시·종료한다.
	m_RenderThreadEnabled.store(false, std::memory_order_release);
	m_RenderThread.Flush();
	m_SnapshotBuffers.AbortWaiters();
	m_RenderThread.Shutdown();
	m_SnapshotBuffers.Reset();
	ClearStagingQueues();

	m_GpuDrivenGeometry.Free();
	m_GpuParticleUpdates.clear();
	m_GpuParticleDrawCommands.clear();
	Safe_Release(m_GpuParticleSpawnPipeline);
	Safe_Release(m_SceneColorMipsPipeline);
	Safe_Release(m_TerrainColorBakePipeline);
	m_PendingTerrainColorBakes.clear();
	FreeFlickerTrace();
	Safe_Release(m_GpuParticleEmptySurface);
	m_GpuParticleVS = {};

	// 기본 셰이더 핸들 초기화
	m_DefaultGBufferVS = {};
	m_DefaultGBufferSkinningVS = {};
	m_DefaultShadowDepthVS = {};
	m_DefaultShadowDepthSkinningVS = {};
	m_DefaultShadowDepthPS = {};
	m_MaskedShadowDepthVS = {};
	m_MaskedShadowDepthSkinningVS = {};
	m_MaskedShadowDepthPS = {};
	m_ShadowTransmittancePS = {};

	m_RenderPassManager = nullptr;

	if (m_RHI)
	{
		Safe_Release(m_RHI);
	}
}
#pragma endregion

#pragma region Render Management
EResult Renderer::BeginFrame()
{
	if (!m_RenderPassManager)
		m_RenderPassManager = &RenderPassManager::Get();
	if (m_RHI)
	{
		const EResult result = m_RHI->BeginFrame();
		if (IsSuccess(result))
		{
			m_GpuDrivenGeometry.BeginFrame();
			CompleteTerrainColorBakes();
			BeginFlickerTraceFrame();
		}
		return result;
	}
	return EResult::Fail;
}

bool Renderer::HasProducedShadowPass(RenderPassID passID) const
{
	return std::find(m_ProducedShadowPasses.begin(), m_ProducedShadowPasses.end(), passID) != m_ProducedShadowPasses.end();
}

const ProducedShadowOutput* Renderer::GetProducedShadowOutput(RenderPassID passID) const
{
	if (!HasProducedShadowPass(passID)) return nullptr;
	const auto found = m_ProducedShadowOutputs.find(passID);
	return found == m_ProducedShadowOutputs.end() ? nullptr : &found->second;
}

const ProducedShadowOutput* Renderer::GetProducedDirectionalShadowDepth(const std::wstring& depthName) const
{
	if (depthName.empty() || !m_RenderPassManager) return nullptr;
	for (const auto passID : m_ProducedShadowPasses)
	{
		const auto* pass = m_RenderPassManager->GetRenderPassByID(passID);
		const auto* output = GetProducedShadowOutput(passID);
		if (pass && output && output->CascadeLight != INVALID_SHADOW_LIGHT &&
			!pass->IsShadowTransmittance() && pass->GetDepthStencilName() == depthName)
			return output;
	}
	return nullptr;
}

EResult Renderer::Render(f32 dt)
{
	m_ProducedShadowPasses.clear();
	m_ProducedShadowOutputs.clear();
	// 직접 Renderer::Render(dt)를 호출하는 레거시/단독 경로에서는 스테이징 큐를 즉시 실행 큐로 이관한다.
	if (!m_HasActiveSnapshot)
		MoveStagingToRenderQueues();

	m_PreRenderDelegate.Broadcast(dt);

	const EResult lightResult = (m_ActiveSnapshotPtr && m_ActiveSnapshotPtr->HasExtractedLights)
		? LightManager::Get().UpdateLightBufferFromSnapshot(*m_ActiveSnapshotPtr)
		: LightManager::Get().UpdateLightBuffer();
	if (IsFailure(lightResult))
		return lightResult;

	// 레이트레이싱 그림자용 BLAS/TLAS를 패스 실행 전에 빌드한다.
	// 실패한 씬은 GetTopLevelAS가 nullptr를 반환해 기존 섀도맵 경로로 남으므로 프레임은 계속 진행한다.
	if (RaytracingSceneManager::IsCreated())
	{
		auto& raytracing = RaytracingSceneManager::Get();
		const bool measure = raytracing.HasRequests();
		if (measure) m_RHI->BeginPassMetrics(L"RaytracingAccelerationStructures");
		raytracing.BuildRequestedScenes();
		if (measure) m_RHI->EndPassMetrics();
	}

	DispatchGpuParticleUpdates();
	// 이번 프레임 패스가 그릴 G-Buffer를 다음 프레임 Compute의 충돌 원본으로 넘긴다.
	m_ParticleCollisionViews = std::move(m_PendingParticleCollisionViews);
	m_PendingParticleCollisionViews.clear();

	BuildViewportJobs();
	static uint64 s_RenderGraphFrameCounter = 0;
	DeferredProfilePasses::BeginRenderGraphFrame(++s_RenderGraphFrameCounter);

	for (auto* pass : m_RenderPassManager->GetAllRenderPasses())
	{
		if (!pass->IsEnabled())
		{
			if (const EResult clearResult = ClearDisabledPass(pass); IsFailure(clearResult))
				return clearResult;
			continue;
		}

		const auto it = m_ViewportJobsPerPass.find(pass->GetID());
		const bool hasJobs = it != m_ViewportJobsPerPass.end() && !it->second.empty();
		if (!ShouldExecutePass(*pass, hasJobs))
			continue;

		// 카메라가 없는 커스텀 명령과 델리게이트도 한 번 실행한다.
		static const std::vector<ViewportJob> defaultJobs{ ViewportJob{} };
		const EResult result = RenderPassJobs(dt, pass, hasJobs ? it->second : defaultJobs);
		if (result != EResult::Success)
			return result;
		if (pass->GetPassType() == ERenderPassType::Shadow)
			m_ProducedShadowPasses.push_back(pass->GetID());
	}
	return EResult::Success;
}

void Renderer::ClearFrameQueues()
{
	{
		std::lock_guard<std::mutex> lock(m_StatsMutex);
		m_LastSpriteStats = m_SpriteStats;
	}
	m_SpriteStats = {};
	for (auto& [passID, queue] : m_CustomRenderQueues) queue.clear();
	for (auto& [passID, queue] : m_StaticDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_FoliageDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_SkinnedDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_SpriteDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_GpuParticleDrawCommands) queue.clear();
	m_GpuParticleUpdates.clear();
	m_PendingParticleCollisionViews.clear();
	for (auto& [passID, queue] : m_DynamicGeometryDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_UIImageDrawCommands) queue.clear();
	for (auto& [passID, jobs] : m_ViewportJobsPerPass) jobs.clear();

	m_RenderViewportCameras.clear();
	if (RaytracingSceneManager::IsCreated())
		RaytracingSceneManager::Get().ClearRequests();
}

void Renderer::ClearStagingQueues()
{
	for (auto& [passID, queue] : m_StagingCustomRenderQueues) queue.clear();
	for (auto& [passID, queue] : m_StagingStaticDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_StagingFoliageDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_StagingSkinnedDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_StagingSpriteDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_StagingGpuParticleDrawCommands) queue.clear();
	m_StagingGpuParticleUpdates.clear();
	m_StagingPendingParticleCollisionViews.clear();
	for (auto& [passID, queue] : m_StagingDynamicGeometryDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_StagingUIImageDrawCommands) queue.clear();
	m_ViewportCameras.clear();
	m_WorldStamps.clear();
}

void Renderer::MoveStagingToRenderQueues()
{
	for (auto& [passID, queue] : m_CustomRenderQueues) queue.clear();
	for (auto& [passID, queue] : m_StaticDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_FoliageDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_SkinnedDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_SpriteDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_GpuParticleDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_DynamicGeometryDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_UIImageDrawCommands) queue.clear();

	for (auto& [passID, queue] : m_StagingCustomRenderQueues)
		if (!queue.empty()) m_CustomRenderQueues[passID] = std::move(queue);
	for (auto& [passID, queue] : m_StagingStaticDrawCommands)
		if (!queue.empty()) m_StaticDrawCommands[passID] = std::move(queue);
	for (auto& [passID, queue] : m_StagingFoliageDrawCommands)
		if (!queue.empty()) m_FoliageDrawCommands[passID] = std::move(queue);
	for (auto& [passID, queue] : m_StagingSkinnedDrawCommands)
		if (!queue.empty()) m_SkinnedDrawCommands[passID] = std::move(queue);
	for (auto& [passID, queue] : m_StagingSpriteDrawCommands)
		if (!queue.empty()) m_SpriteDrawCommands[passID] = std::move(queue);
	for (auto& [passID, queue] : m_StagingGpuParticleDrawCommands)
		if (!queue.empty()) m_GpuParticleDrawCommands[passID] = std::move(queue);
	for (auto& [passID, queue] : m_StagingDynamicGeometryDrawCommands)
		if (!queue.empty()) m_DynamicGeometryDrawCommands[passID] = std::move(queue);
	for (auto& [passID, queue] : m_StagingUIImageDrawCommands)
		if (!queue.empty()) m_UIImageDrawCommands[passID] = std::move(queue);

	m_GpuParticleUpdates = std::move(m_StagingGpuParticleUpdates);
	m_PendingParticleCollisionViews = std::move(m_StagingPendingParticleCollisionViews);
	m_RenderViewportCameras = std::move(m_ViewportCameras);
	ClearStagingQueues();
}

void Renderer::SetRenderThreadEnabled(bool enabled)
{
	if (enabled && !IsRenderThreadEnabled()) m_FlickerTraceActive = false;
#if defined(__EMSCRIPTEN__)
	(void)enabled;
	m_RenderThreadEnabled.store(false, std::memory_order_release);
	return;
#else
	const bool wasEnabled = m_RenderThreadEnabled.load(std::memory_order_acquire);
	if (wasEnabled == enabled)
		return;

	if (enabled)
	{
		m_SnapshotBuffers.Reset();
		if (m_RenderThread.Start())
			m_RenderThreadEnabled.store(true, std::memory_order_release);
	}
	else
	{
		m_RenderThreadEnabled.store(false, std::memory_order_release);
		m_RenderThread.Flush();
		m_RenderThread.Shutdown();
		m_SnapshotBuffers.Reset();
	}
#endif
}

void Renderer::FlushRenderThread()
{
	m_RenderThread.Flush();
}

EResult Renderer::WaitForRenderThreadFrame(uint64 sequenceId)
{
	return m_RenderThread.WaitForFrame(sequenceId);
}

uint64 Renderer::EnqueueRenderThreadFrame(const RenderSceneSnapshot* snapshot, RenderThread::FrameTask task,
	RenderThread::CompletionCallback onComplete)
{
	return m_RenderThread.EnqueueFrame(snapshot, std::move(task), std::move(onComplete));
}

void Renderer::CaptureFrameSnapshot(RenderSceneSnapshot& dst, uint64 frameIndex, f32 dt, f64 totalTime,
	std::span<Scene* const> scenes)
{
	dst.FrameIndex = frameIndex;
	dst.DeltaTime = dt;
	dst.TotalTime = totalTime;
	dst.GlobalMaterialParams = m_GlobalMaterialParams;
	dst.WorldStampRefillRate = m_WorldStampRefillRate;

	dst.WorldStamps.reserve(m_WorldStamps.size());
	for (const auto& stamp : m_WorldStamps)
		dst.WorldStamps.push_back({ stamp.position, stamp.radius, stamp.depth, stamp.rim });

	dst.ViewportCameras.reserve(m_ViewportCameras.size());
	for (const auto& vp : m_ViewportCameras)
	{
		SnapshotCameraItem item{};
		item.Camera = vp.cameraBuffer;
		item.HasCamera = vp.hasCamera;
		item.RenderPassPtr = vp.renderPass;
		item.PassID = vp.renderPass ? vp.renderPass->GetID() : INVALID_PASS_ID;
		item.ViewID = vp.viewID;
		item.AcceptsSceneSubmissions = vp.acceptsSceneSubmissions;
		item.LodCamera = vp.lodCamera;
		item.HasLodCamera = vp.hasLODCamera;
		item.UIViewCamera = vp.uiViewCamera;
		item.HasUIViewCamera = vp.hasUIViewCamera;
		item.UIScene = vp.uiScene;
		item.UICanvas = vp.uiCanvas;
		item.FilterUICanvas = vp.filterUICanvas;
		dst.ViewportCameras.push_back(item);
	}

	for (auto& [passID, queue] : m_StagingStaticDrawCommands)
	{
		if (!queue.empty())
			dst.PassQueues[passID].StaticDraws = std::move(queue);
	}
	for (auto& [passID, queue] : m_StagingFoliageDrawCommands)
	{
		if (!queue.empty())
			dst.PassQueues[passID].FoliageDraws = std::move(queue);
	}
	for (auto& [passID, queue] : m_StagingSkinnedDrawCommands)
	{
		if (!queue.empty())
		{
			auto& dstSkinned = dst.PassQueues[passID].SkinnedDraws;
			dstSkinned.reserve(queue.size());
			for (const auto& cmd : queue)
				dstSkinned.emplace_back(cmd);
		}
	}
	for (auto& [passID, queue] : m_StagingSpriteDrawCommands)
	{
		if (!queue.empty())
			dst.PassQueues[passID].SpriteDraws = std::move(queue);
	}
	for (auto& [passID, queue] : m_StagingGpuParticleDrawCommands)
	{
		if (!queue.empty())
			dst.PassQueues[passID].GpuParticleDraws = std::move(queue);
	}
	for (auto& [passID, queue] : m_StagingDynamicGeometryDrawCommands)
	{
		if (!queue.empty())
			dst.PassQueues[passID].DynamicGeometryDraws = std::move(queue);
	}
	for (auto& [passID, queue] : m_StagingUIImageDrawCommands)
	{
		if (!queue.empty())
			dst.PassQueues[passID].UIImageDraws = std::move(queue);
	}
	for (auto& [passID, queue] : m_StagingCustomRenderQueues)
	{
		if (!queue.empty())
			dst.PassQueues[passID].CustomCommands = std::move(queue);
	}

	dst.GpuParticleUpdates = std::move(m_StagingGpuParticleUpdates);
	dst.PendingParticleCollisionViews.reserve(m_StagingPendingParticleCollisionViews.size());
	for (auto& view : m_StagingPendingParticleCollisionViews)
	{
		dst.PendingParticleCollisionViews.push_back({
			view.scene,
			std::move(view.diffuse),
			std::move(view.normal),
			std::move(view.position),
			view.viewProj,
			view.cameraPosition
		});
	}

	dst.ExtractFromScenes(scenes);
	ClearStagingQueues();
	m_SubmittedSnapshotFrame.store(frameIndex, std::memory_order_release);
}

void Renderer::LoadSnapshotIntoRenderQueues(const RenderSceneSnapshot& snapshot)
{
	for (auto& [passID, queue] : m_CustomRenderQueues) queue.clear();
	for (auto& [passID, queue] : m_StaticDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_FoliageDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_SkinnedDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_SpriteDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_GpuParticleDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_DynamicGeometryDrawCommands) queue.clear();
	for (auto& [passID, queue] : m_UIImageDrawCommands) queue.clear();
	m_GpuParticleUpdates.clear();
	m_PendingParticleCollisionViews.clear();
	m_RenderViewportCameras.clear();

	m_RenderViewportCameras.reserve(snapshot.ViewportCameras.size());
	for (const auto& item : snapshot.ViewportCameras)
	{
		ViewportCameraInfo vp{};
		vp.cameraBuffer = item.Camera;
		vp.hasCamera = item.HasCamera;
		vp.renderPass = item.RenderPassPtr;
		vp.uiScene = item.UIScene;
		vp.uiCanvas = item.UICanvas;
		vp.filterUICanvas = item.FilterUICanvas;
		vp.acceptsSceneSubmissions = item.AcceptsSceneSubmissions;
		vp.viewID = item.ViewID;
		vp.lodCamera = item.LodCamera;
		vp.hasLODCamera = item.HasLodCamera;
		vp.uiViewCamera = item.UIViewCamera;
		vp.hasUIViewCamera = item.HasUIViewCamera;
		m_RenderViewportCameras.push_back(vp);
	}

	for (const auto& [passID, bucket] : snapshot.PassQueues)
	{
		if (!bucket.StaticDraws.empty())
			m_StaticDrawCommands[passID] = bucket.StaticDraws;
		if (!bucket.FoliageDraws.empty())
			m_FoliageDrawCommands[passID] = bucket.FoliageDraws;
		if (!bucket.SkinnedDraws.empty())
		{
			auto& dstSkinned = m_SkinnedDrawCommands[passID];
			dstSkinned.reserve(bucket.SkinnedDraws.size());
			for (const auto& item : bucket.SkinnedDraws)
				dstSkinned.push_back(item.Command);
		}
		if (!bucket.SpriteDraws.empty())
			m_SpriteDrawCommands[passID] = bucket.SpriteDraws;
		if (!bucket.GpuParticleDraws.empty())
			m_GpuParticleDrawCommands[passID] = bucket.GpuParticleDraws;
		if (!bucket.DynamicGeometryDraws.empty())
			m_DynamicGeometryDrawCommands[passID] = bucket.DynamicGeometryDraws;
		if (!bucket.UIImageDraws.empty())
			m_UIImageDrawCommands[passID] = bucket.UIImageDraws;
		if (!bucket.CustomCommands.empty())
			m_CustomRenderQueues[passID] = bucket.CustomCommands;
	}

	m_GpuParticleUpdates = snapshot.GpuParticleUpdates;
	m_PendingParticleCollisionViews.reserve(snapshot.PendingParticleCollisionViews.size());
	for (const auto& view : snapshot.PendingParticleCollisionViews)
	{
		m_PendingParticleCollisionViews.push_back({
			view.ScenePtr,
			view.Diffuse,
			view.Normal,
			view.Position,
			view.ViewProj,
			view.CameraPosition
		});
	}
}

EResult Renderer::RenderSnapshot(const RenderSceneSnapshot& snapshot)
{
	LoadSnapshotIntoRenderQueues(snapshot);

	struct ScopedActiveSnapshot
	{
		Renderer& Owner;
		ScopedActiveSnapshot(Renderer& owner, const RenderSceneSnapshot& snap)
			: Owner(owner)
		{
			Owner.m_HasActiveSnapshot = true;
			Owner.m_ActiveSnapshotPtr = &snap;
			Owner.m_ActiveSnapshotTotalTime = snap.TotalTime;
		}
		~ScopedActiveSnapshot()
		{
			Owner.m_HasActiveSnapshot = false;
			Owner.m_ActiveSnapshotPtr = nullptr;
			Owner.m_ActiveSnapshotTotalTime = 0.0;
		}
	};

	const ScopedActiveSnapshot scope(*this, snapshot);
	const EResult result = Render(snapshot.DeltaTime);
	m_RenderedSnapshotFrame.store(snapshot.FrameIndex, std::memory_order_release);
	return result;
}

f32 Renderer::GetActiveFrameTime() const
{
	if (m_HasActiveSnapshot)
		return static_cast<f32>(m_ActiveSnapshotTotalTime);
	return TimeManager::IsCreated() ? static_cast<f32>(TimeManager::Get().GetTotalTime()) : 0.0f;
}

EResult Renderer::EndFrame()
{
	EResult frameResult = EResult::Fail;
	if (m_RHI)
	{
		frameResult = m_RHI->EndRenderPass();
		if (IsSuccess(frameResult))
			frameResult = m_RHI->EndFrame();
	}

	EndFlickerTraceFrame(IsSuccess(frameResult));
	ClearFrameQueues();
	return frameResult;
}

void Renderer::SetGlobalMaterialParam(uint32 slot, const vec4& value)
{
	if (slot < MaxGlobalMaterialParams)
		m_GlobalMaterialParams[slot] = value;
}

vec4 Renderer::GetGlobalMaterialParam(uint32 slot) const
{
	return slot < MaxGlobalMaterialParams ? m_GlobalMaterialParams[slot] : vec4(0.0f);
}

void Renderer::ResetGlobalMaterialParams()
{
	m_GlobalMaterialParams.fill(vec4(0.0f));
}

void Renderer::AddWorldStamp(const vec3& position, f32 radius, f32 depth, f32 rim)
{
	if (m_WorldStamps.size() >= MaxWorldStampsPerFrame)
		return;
	if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
		!std::isfinite(radius) || !std::isfinite(depth) || !std::isfinite(rim))
		return;
	if (radius <= 0.0f || depth <= 0.0f)
		return;
	m_WorldStamps.push_back(WorldStampInput{
		position,
		std::min(radius, 32.0f),
		std::clamp(depth, 0.0f, 1.0f),
		std::clamp(rim, 0.0f, 1.0f) });
}

void Renderer::SetWorldStampRefillRate(f32 ratePerSecond)
{
	m_WorldStampRefillRate = std::isfinite(ratePerSecond) ? std::max(ratePerSecond, 0.0f) : 0.0f;
}
#pragma endregion
