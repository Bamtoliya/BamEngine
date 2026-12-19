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
#include "RenderPassManager.h"
#include "DeferredProfilePasses.h"
#include "RHIPipeline.h"
#include "RHIBuffer.h"
#include "Shader.h"
#include "Texture.h"
#include "LightManager.h"
#include "RaytracingSceneManager.h"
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
	m_GpuDrivenGeometry.Free();
	m_GpuParticleUpdates.clear();
	m_GpuParticleDrawCommands.clear();
	Safe_Release(m_GpuParticleSpawnPipeline);
	Safe_Release(m_SceneColorMipsPipeline);
	Safe_Release(m_TerrainColorBakePipeline);
	m_PendingTerrainColorBakes.clear();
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
		}
		return result;
	}
	return EResult::Fail;
}

EResult Renderer::Render(f32 dt)
{
	m_PreRenderDelegate.Broadcast(dt);

	const EResult lightResult = LightManager::Get().UpdateLightBuffer();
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
			ClearDisabledPass(pass);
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
	}
	return EResult::Success;
}

void Renderer::ClearFrameQueues()
{
	m_LastSpriteStats = m_SpriteStats;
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

	m_ViewportCameras.clear();
	m_WorldStamps.clear();
	if (RaytracingSceneManager::IsCreated())
		RaytracingSceneManager::Get().ClearRequests();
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
