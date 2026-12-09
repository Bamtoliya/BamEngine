#pragma once

#include "Renderer.h"
//RHI
#include "RHI.h"
#if !defined(__EMSCRIPTEN__)
#include "SDLGPURHI.h"
#endif
#if defined(_WIN32)
#include "DirectX12RHI.h"
#endif
//Rendering
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "InstanceData.h"
//Pipeline
#include "DeferredProfilePasses.h"
#include "RHIPipeline.h"
#include "PipelineManager.h"
//Resource
#include "ResourceManager.h"
#include "Mesh.h"
#include "MeshWinding.h"
#include "MotionHistory.h"
#include "Shader.h"
#include "Texture.h"
#include "MaterialInterface.h"
//Light
#include "LightManager.h"
#include "RaytracingSceneManager.h"

#include "SamplerManager.h"
#include "SceneManager.h"
#include "WorldComponents.h"
#include "PickingManager.h"

#include "TimeManager.h"
#include "PlatformPath.h"
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <string_view>
#include <unordered_map>

namespace
{
	// 그리는 동안만 값을 바꾸고 어떤 경로로 나가도 되돌린다.
	struct ScopedFlag
	{
		bool& Flag;
		bool Previous;
		ScopedFlag(bool& flag, bool value) : Flag(flag), Previous(flag) { Flag = value; }
		~ScopedFlag() { Flag = Previous; }
	};

	// 한 패스에서 씬 색 복사본을 다시 만드는 최대 횟수(굴절 머티리얼 앞마다 한 번). 전체 해상도 복사라 비싸므로 상한을 둔다.
	constexpr Engine::uint32 MaxRefractionRecopies = 3u;
}

IMPLEMENT_SINGLETON(Renderer)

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
#endif
#if defined(_WIN32)
	case ERHIType::DirectX12:
		m_RHI = DirectX12RHI::Create(desc->rhiDesc);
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

namespace
{
	// 셰이더 그래프 Shader.ObjectBounds가 읽는 메시 로컬 경계(b0, space2). 정적 메시 VS는 이 슬롯을 쓰지 않는다.
	EResult BindMeshBounds(RHI& rhi, const Mesh& mesh, const FoliageTreeSpace* treeSpace = nullptr)
	{
		if (mesh.IsSkinned()) return EResult::Success; // 스키닝 VS는 이 슬롯의 ObjectData를 읽는다
		struct MeshDrawConstants
		{
			vec4 min;
			vec4 max;
			FoliageTreeSpace tree;
		};
		static_assert(offsetof(MeshDrawConstants, tree) == 32 && sizeof(MeshDrawConstants) == 176);
		const MeshDrawConstants data{ vec4(mesh.GetMin(), 0.0f), vec4(mesh.GetMax(), 0.0f),
			treeSpace ? *treeSpace : FoliageTreeSpace{} };
		return rhi.BindConstantBuffer(&data, static_cast<uint32>(sizeof(data)), 1);
	}

	// 반투명 패스: 카메라에서 먼 물체부터 그린다. 거리가 같으면 제출 순서를 유지해 깜빡임을 막는다.
	void SortStaticBackToFront(vector<StaticDrawCommand>& commands, const vec3& cameraPos)
	{
		const auto distanceSq = [&cameraPos](const StaticDrawCommand& command)
			{
				const vec3 center = command.worldBounds ? command.worldBounds->Center() : vec3(command.worldMatrix[3]);
				const vec3 offset = center - cameraPos;
				return glm::dot(offset, offset);
			};

		std::stable_sort(commands.begin(), commands.end(), [&distanceSq](const StaticDrawCommand& a, const StaticDrawCommand& b) { return distanceSq(a) > distanceSq(b); });
	}
}

#pragma region Render Management	
EResult Renderer::BeginFrame()
{
	if (!m_RenderPassManager)
		m_RenderPassManager = &RenderPassManager::Get();
	if (m_RHI)
	{
		const EResult result = m_RHI->BeginFrame();
		if (IsSuccess(result))
			m_GpuDrivenGeometry.BeginFrame();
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

	auto& jobsPerPass = m_ViewportJobsPerPass;
	for (auto& [passID, jobs] : jobsPerPass)
		jobs.clear();

	for (const auto& viewportInfo : m_ViewportCameras)
	{
		if (!viewportInfo.renderPass) continue;
		jobsPerPass[viewportInfo.renderPass->GetID()].push_back({ viewportInfo.cameraBuffer, viewportInfo.hasCamera,
			viewportInfo.lodCamera, viewportInfo.hasLODCamera });
	}

	static uint64 s_RenderGraphFrameCounter = 0;
	DeferredProfilePasses::BeginRenderGraphFrame(++s_RenderGraphFrameCounter);

	const vector<RenderPass*>& renderPasses = m_RenderPassManager->GetAllRenderPasses();

	for (const auto& pass : renderPasses)
	{
		// 1. 패스가 비활성화된 경우: 드로우콜은 모두 건너뛰되, 이전 프레임 잔상을 방지하기 위해 Clear만 수행
		if (!pass->IsEnabled())
		{
			if (pass->GetLoadOperation() == ERenderPassLoadOperation::RPLO_Clear ||
				pass->GetStencilLoadOperation() == ERenderPassLoadOperation::RPLO_Clear ||
				(pass->GetPassType() == ERenderPassType::Shadow && !pass->IsShadowTransmittance()))
			{
				m_RHI->BeginRenderPass(pass);
				// Point Light 큐브맵 섀도우인 경우 6개 면을 모두 1.0(최대 깊이)으로 Clear
				if (pass->GetPassType() == ERenderPassType::Shadow && !pass->GetDepthStencilName().empty())
				{
					if (auto* depthRT = RenderTargetManager::Get().GetRenderTarget(pass->GetDepthStencilName()))
					{
						if (depthRT->GetTexture() && depthRT->GetTexture()->GetDimension() == ETextureDimension::TextureCube)
						{
							for (uint32 face = 0; face < 6; ++face)
							{
								m_RHI->BindDepthSlice(depthRT->GetTexture(), face);
								m_RHI->ClearDepthSlice(depthRT->GetTexture(), face, 1.0f, 0);
							}
						}
					}
				}
				m_RHI->EndRenderPass();
			}
			continue;
		}

		const ERenderPassType passType = pass->GetPassType();
		if (passType == ERenderPassType::Shadow && !LightManager::Get().HasShadowCastingLights())
			continue;
		// ── [핵심 최적화] 실제 수행할 작업이 전혀 없는 빈 패스(Empty Pass) 완전 스킵 ──
		const RenderPassID pid = pass->GetID();
		if (pass->GetRequireNonEmptyPassID() != INVALID_PASS_ID && !HasDrawCommands(pass->GetRequireNonEmptyPassID()))
			continue;

		auto delIt = m_RenderPassDelegates.find(pid);
		const bool hasDelegate = (delIt != m_RenderPassDelegates.end() && delIt->second.IsBound());
		const bool hasCommands =
			HasDrawCommands(pid) ||
			(m_CustomRenderQueues.find(pid) != m_CustomRenderQueues.end() && !m_CustomRenderQueues.at(pid).empty()) ||
			hasDelegate;

		// 디스토션 오프셋 기록 패스는 제출된 드로우가 0건이면 클리어조차 건너뛰어 비용 0을 유지한다.
		if (passType == ERenderPassType::Distortion && !hasCommands)
			continue;

		auto jobsIt = jobsPerPass.find(pid);
		const bool hasJobs = (jobsIt != jobsPerPass.end() && !jobsIt->second.empty());
		const bool needsClear = (pass->GetLoadOperation() == ERenderPassLoadOperation::RPLO_Clear ||
			pass->GetStencilLoadOperation() == ERenderPassLoadOperation::RPLO_Clear);

		// [수정] 드로우 커맨드가 없는 패스 스킵 판정:
		// 1) 뷰포트 카메라(Job)도 없고 커맨드도 없음 -> 쓰로틀링(15 FPS) 등으로 쉰 뷰포트이므로 이전 RT 보존을 위해 완전 스킵!
		// 2) 카메라는 등록되었으나(활성 뷰포트), 커맨드가 없고 클리어도 불필요한 패스(RPLO_Load 패스 등) -> 스킵!
		// 3) 카메라는 등록되었으나 커맨드가 없고 RPLO_Clear인 패스(예: 빈 씬의 GeometryPass) -> 스킵하지 않고 진행하여 RT를 클리어! (이전 프레임 잔상 방지)
		if (!hasCommands && (!hasJobs || !needsClear))
			continue;

		m_RHI->BeginPassMetrics(pass->GetName());

		auto staticIt = m_StaticDrawCommands.find(pass->GetID());
		if (staticIt != m_StaticDrawCommands.end() && staticIt->second.size() > 1 &&
			pass->GetSortType() != ERenderSortType::BackToFront)
		{
			auto& commands = staticIt->second;
			if (passType == ERenderPassType::Shadow)
			{
				std::sort(commands.begin(), commands.end(), [](const StaticDrawCommand& a, const StaticDrawCommand& b)
					{
						if (a.material && b.material)
						{
							// 알파로 구멍을 내는 Masked·반투명 재질은 불투명 뒤에 묶는다.
							const bool aMasked = (a.material->GetBlendMode() != EBlendMode::Opaque);
							const bool bMasked = (b.material->GetBlendMode() != EBlendMode::Opaque);
							if (aMasked != bMasked)
								return aMasked < bMasked;
							if (a.material->GetCullMode() != b.material->GetCullMode())
								return a.material->GetCullMode() < b.material->GetCullMode();
							if (a.material->GetFrontFace() != b.material->GetFrontFace())
								return a.material->GetFrontFace() < b.material->GetFrontFace();
							if (aMasked && a.material != b.material)
								return std::less<MaterialInterface*>{}(a.material, b.material);
						}
						if (a.mesh != b.mesh)
							return std::less<Mesh*>{}(a.mesh, b.mesh);
						if (a.mirrored != b.mirrored)
							return a.mirrored < b.mirrored;
						return std::less<MaterialInterface*>{}(a.material, b.material);
					});
			}
			else
			{
				std::sort(commands.begin(), commands.end(), [passType](const StaticDrawCommand& a, const StaticDrawCommand& b)
					{
						if (a.material != b.material)
						{
							if (a.material && b.material)
							{
								const Shader* aPS = a.material->GetPixelShader(passType);
								const Shader* bPS = b.material->GetPixelShader(passType);
								if (aPS != bPS) return std::less<const Shader*>{}(aPS, bPS);

								const Shader* aVS = a.material->GetVertexShader(passType);
								const Shader* bVS = b.material->GetVertexShader(passType);
								if (aVS != bVS) return std::less<const Shader*>{}(aVS, bVS);

								if (a.material->GetBlendMode() != b.material->GetBlendMode())
									return a.material->GetBlendMode() < b.material->GetBlendMode();
								if (a.material->GetCullMode() != b.material->GetCullMode())
									return a.material->GetCullMode() < b.material->GetCullMode();
								if (a.material->GetFillMode() != b.material->GetFillMode())
									return a.material->GetFillMode() < b.material->GetFillMode();
								if (a.material->GetDepthMode() != b.material->GetDepthMode())
									return a.material->GetDepthMode() < b.material->GetDepthMode();
								if (a.material->GetFrontFace() != b.material->GetFrontFace())
									return a.material->GetFrontFace() < b.material->GetFrontFace();
							}
							return std::less<MaterialInterface*>{}(a.material, b.material);
						}
						if (a.mesh != b.mesh)
							return std::less<Mesh*>{}(a.mesh, b.mesh);
						return a.mirrored < b.mirrored;
					});
			}
		}
		const auto spriteIt = m_SpriteDrawCommands.find(pid);
		if (spriteIt != m_SpriteDrawCommands.end() && passType == ERenderPassType::Geometry &&
			pass->GetSortType() == ERenderSortType::FrontToBack)
		{
			auto& commands = spriteIt->second;
			const auto higherPriorityFirst = [](const SpriteDrawCommand& a, const SpriteDrawCommand& b)
				{
					if (a.sortingLayerID != b.sortingLayerID)
						return a.sortingLayerID > b.sortingLayerID;
					return a.orderInLayer > b.orderInLayer;
				};

			if (!std::is_sorted(commands.begin(), commands.end(), higherPriorityFirst))
				std::stable_sort(commands.begin(), commands.end(), higherPriorityFirst);
		}
		static const vector<ViewportJob> s_DefaultJobs = { ViewportJob{} };
		const vector<ViewportJob>& jobs = hasJobs ? jobsIt->second : s_DefaultJobs;

		for (const auto& job : jobs)
		{
			if (pass->HasPrePassCopy() && m_RHI)
			{
				auto& rtm = RenderTargetManager::Get();
				auto* srcRT = rtm.GetRenderTarget(pass->GetPrePassCopySource());
				auto* dstRT = rtm.GetRenderTarget(pass->GetPrePassCopyDest());
				if (srcRT && dstRT && srcRT->GetTexture() && dstRT->GetTexture())
				{
					m_RHI->CopyTexture(srcRT->GetTexture(), dstRT->GetTexture());
					BuildSceneColorMips(pass);
				}
			}

			DeferredProfilePasses::ExecuteLatestPassPreBarriers(pass->GetID());

			const EResult beginResult = m_RHI->BeginRenderPass(pass);
			if (IsFailure(beginResult))
			{
				ENGINE_LOG_ERROR("BeginRenderPass failed. Pass ID: {}", pass->GetID());
				return beginResult;
			}

			uint32 rtWidth = m_RHI->GetSwapChainWidth();
			uint32 rtHeight = m_RHI->GetSwapChainHeight();
			if (pass->GetRenderTargetCount() > 0)
			{
				RenderTarget* rt = RenderTargetManager::Get().GetRenderTarget(pass->GetRenderTargetName(0));
				if (rt)
				{
					rtWidth = rt->GetWidth();
					rtHeight = rt->GetHeight();
				}
			}
			else if (!pass->GetDepthStencilName().empty())
			{
				RenderTarget* rt = RenderTargetManager::Get().GetRenderTarget(pass->GetDepthStencilName());
				if (rt)
				{
					rtWidth = rt->GetWidth();
					rtHeight = rt->GetHeight();
				}
			}

			// ── Shadow Pass: Directional/Spot Atlas 또는 Point CubeMap ──
			if (passType == ERenderPassType::Shadow)
			{
				for (const auto& [slot, buffer] : pass->GetAllPassConstants())
				{
					if (buffer.empty()) continue;

					const EResult result = m_RHI->BindConstantBuffer(
						buffer.data(), static_cast<uint32>(buffer.size()), slot);
					if (IsFailure(result))
					{
						ENGINE_LOG_ERROR("Failed to bind pass constant buffer. Slot: {}, Pass ID: {}", slot, pass->GetID());
						return result;
					}
				}

				RenderTarget* depthRT = pass->GetDepthStencilName().empty() ? nullptr :
					RenderTargetManager::Get().GetRenderTarget(pass->GetDepthStencilName());
				const bool isCubeShadow = (depthRT && depthRT->GetTexture() &&
					depthRT->GetTexture()->GetDimension() == ETextureDimension::TextureCube);

				const auto meshIt = m_StaticDrawCommands.find(pid);
				const auto skinnedIt = m_SkinnedDrawCommands.find(pid);
				const bool hasStaticCasters = meshIt != m_StaticDrawCommands.end() && !meshIt->second.empty();
				const bool hasSkinnedCasters = skinnedIt != m_SkinnedDrawCommands.end() && !skinnedIt->second.empty();
				// 레이트레이싱하는 광원의 섀도맵에는 이번 프레임 TLAS에 들어가지 못한 캐스터만 그린다.
				// BLAS 대기·실패나 TLAS 빌드 실패 시에는 해당 캐스터가 섀도맵에 남아 그림자가 사라지지 않는다.
				// 같은 아틀라스라도 레이트레이싱하지 않는 광원은 전체 캐스터를 그대로 사용한다.
				// 정적·스킨드 캐스터 모두 같은 기준으로 거른다(스킨드 메시는 Compute 스키닝 BLAS로 TLAS에 들어간다).
				vector<StaticDrawCommand> rasterOnlyCasters;
				vector<SkinnedDrawCommand> rasterOnlySkinnedCasters;
				const bool hasCasters = hasStaticCasters || hasSkinnedCasters;
				const bool filterCascades = hasCasters && !isCubeShadow && pass->SkipsRaytracedShadowCasters();
				const bool filterSpot = hasCasters && !isCubeShadow && pass->SkipsRaytracedSpotCasters();
				const bool filterPoint = hasCasters && isCubeShadow && pass->SkipsRaytracedShadowCasters();
				if (filterCascades || filterSpot || filterPoint)
				{
					const Scene* casterScene = nullptr;
					RenderPassID casterView = INVALID_PASS_ID;
					const RaytracedCasterSet* tracedCasters = nullptr;
					const auto isRasterOnly = [&](const Scene* scene, RenderPassID viewID, uint32 entityIndex)
						{
							if (!scene) return true;
							if (scene != casterScene || viewID != casterView)
							{
								casterScene = scene;
								casterView = viewID;
								tracedCasters = RaytracingSceneManager::IsCreated() ?
									RaytracingSceneManager::Get().GetTopLevelCasters(casterScene, casterView) : nullptr;
							}
							return !tracedCasters || !tracedCasters->Contains(entityIndex);
						};
					if (hasStaticCasters)
					{
						std::copy_if(meshIt->second.begin(), meshIt->second.end(), std::back_inserter(rasterOnlyCasters),
							[&](const StaticDrawCommand& command)
							{ return isRasterOnly(command.raytracedScene, command.raytracedViewID, command.raytracedEntityIndex); });
					}
					if (hasSkinnedCasters)
					{
						std::copy_if(skinnedIt->second.begin(), skinnedIt->second.end(), std::back_inserter(rasterOnlySkinnedCasters),
							[&](const SkinnedDrawCommand& command)
							{ return isRasterOnly(command.raytracedScene, command.raytracedViewID, command.raytracedEntityIndex); });
					}
				}
				bool rasterOnly = false;
				const auto setShadowEnvironment = [&](CameraBuffer& camera)
				{
					camera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
					camera.foliageWind = job.hasViewCamera ? job.viewCamera.foliageWind : FoliageWindData{};
				};
				const auto renderShadowCasters = [&](const CameraBuffer& lightCamera) -> EResult
				{
					const vector<StaticDrawCommand>* staticCasters = hasStaticCasters ? &meshIt->second : nullptr;
					vector<SkinnedDrawCommand>* skinnedCasters = hasSkinnedCasters ? &skinnedIt->second : nullptr;
					if (rasterOnly)
					{
						staticCasters = &rasterOnlyCasters;
						skinnedCasters = &rasterOnlySkinnedCasters;
					}
					if (staticCasters && !staticCasters->empty())
					{
						const Frustum frustum = FrustumCuller::ExtractFrustum(lightCamera.viewProjMatrix);
						const EResult result = RenderMeshes(*staticCasters, pass, &frustum);
						if (IsFailure(result)) return result;
					}
					if (skinnedCasters && !skinnedCasters->empty())
						return RenderSkinnedMeshes(dt, *skinnedCasters, pass->GetSortType(), pass);
					return EResult::Success;
				};

				if (hasStaticCasters || hasSkinnedCasters)
				{
					if (isCubeShadow)
					{
						// ── Point Light: 6면 큐브맵 개별 슬라이스 순회 렌더링 ──
						if (LightManager::Get().HasPointShadow())
						{
							rasterOnly = filterPoint;
							for (uint32 face = 0; face < 6; ++face)
							{
								if (IsFailure(m_RHI->BindDepthSlice(depthRT->GetTexture(), face)) ||
									IsFailure(m_RHI->ClearDepthSlice(depthRT->GetTexture(), face, 1.0f, 0)) ||
									IsFailure(m_RHI->SetViewport(0, 0, rtWidth, rtHeight)))
								{
									ENGINE_LOG_ERROR("Failed to prepare point shadow face. Face: {}", face);
									return EResult::Fail;
								}

								CameraBuffer faceCam = LightManager::Get().GetPointShadowCameraBuffer(face);
								setShadowEnvironment(faceCam);
								if (IsFailure(m_RHI->BindConstantBuffer(&faceCam, sizeof(CameraBuffer), 0)))
								{
									ENGINE_LOG_ERROR("Failed to bind point shadow face camera buffer. Face: {}", face);
									return EResult::Fail;
								}

								const EResult result = renderShadowCasters(faceCam);
								if (IsFailure(result))
								{
									ENGINE_LOG_ERROR("Point shadow mesh rendering failed for face: {}", face);
									return result;
								}
							}
						}
					}
					else
					{
						const uint32 halfW = rtWidth / 2;
						const uint32 halfH = rtHeight / 2;

						// 1) Directional Light CSM (사분면 0, 1, 2). 캐스케이드는 이 패스를 등록한 뷰의 카메라를 덮는다.
						DirectionalShadowCascades cascades;
						const bool hasCascades = LightManager::Get().BuildDirectionalCascades(job.hasViewCamera ? &job.viewCamera : nullptr, cascades);
						for (uint32 c = 0; hasCascades && c < MAX_SHADOW_CASCADES; ++c)
						{
							CameraBuffer cascadeCam = cascades.Cameras[c];
							setShadowEnvironment(cascadeCam);
							if (IsFailure(m_RHI->BindConstantBuffer(&cascadeCam, sizeof(CameraBuffer), 0)))
							{
								ENGINE_LOG_ERROR("Failed to bind shadow cascade camera buffer. Cascade: {}", c);
								return EResult::Fail;
							}

							const int32 vpX = static_cast<int32>((c % 2) * halfW);
							const int32 vpY = static_cast<int32>((c / 2) * halfH);
							const EResult viewportResult = m_RHI->SetViewport(vpX, vpY, halfW, halfH);
							if (IsFailure(viewportResult))
							{
								ENGINE_LOG_ERROR("Failed to set shadow cascade viewport. Cascade: {}", c);
								return viewportResult;
							}

							rasterOnly = filterCascades;
							const EResult result = renderShadowCasters(cascadeCam);
							if (IsFailure(result))
							{
								ENGINE_LOG_ERROR("Shadow mesh rendering failed for cascade: {}", c);
								return result;
							}
						}

						// 2) Spot Light Shadow (우하단 사분면: halfW, halfH)
						if (LightManager::Get().HasSpotShadow())
						{
							CameraBuffer spotCam = LightManager::Get().GetSpotShadowCameraBuffer();
							setShadowEnvironment(spotCam);

							const EResult cameraResult = m_RHI->BindConstantBuffer(&spotCam, sizeof(CameraBuffer), 0);
							if (IsFailure(cameraResult))
							{
								ENGINE_LOG_ERROR("Failed to bind spot shadow camera buffer.");
								return cameraResult;
							}

							const EResult viewportResult = m_RHI->SetViewport(
								static_cast<int32>(halfW), static_cast<int32>(halfH), halfW, halfH);
							if (IsFailure(viewportResult))
							{
								ENGINE_LOG_ERROR("Failed to set spot shadow viewport.");
								return viewportResult;
							}

							rasterOnly = filterSpot;
							const EResult result = renderShadowCasters(spotCam);
							if (IsFailure(result))
							{
								ENGINE_LOG_ERROR("Spot shadow mesh rendering failed.");
								return result;
							}
						}
					}
				}
			}
			else
			{
				CameraBuffer cameraBuffer = {};

				if (passType == ERenderPassType::UI)
				{
					cameraBuffer.viewMatrix = glm::identity<mat4>();
					cameraBuffer.projMatrix = glm::ortho(0.0f, static_cast<f32>(rtWidth), static_cast<f32>(rtHeight), 0.0f, -1.0f, 1.0f);
					cameraBuffer.viewProjMatrix = cameraBuffer.projMatrix * cameraBuffer.viewMatrix;
					cameraBuffer.cameraPosition = vec3(0.f);
				}
				else if (job.hasCamera)
				{
					cameraBuffer = job.cameraBuffer;
				}
				else
				{
					cameraBuffer.viewMatrix = glm::identity<mat4>();
					cameraBuffer.projMatrix = glm::identity<mat4>();
					cameraBuffer.viewProjMatrix = glm::identity<mat4>();
					cameraBuffer.cameraPosition = vec3(0.f);
				}

				cameraBuffer.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
				const auto bindPassState = [this, pass, cameraBuffer, rtWidth, rtHeight]() -> EResult
				{
					if (IsFailure(m_RHI->BindConstantBuffer(&cameraBuffer, sizeof(CameraBuffer), 0)))
						return EResult::Fail;
					for (const auto& [slot, buffer] : pass->GetAllPassConstants())
					{
						if (!buffer.empty() && IsFailure(m_RHI->BindConstantBuffer(buffer.data(), static_cast<uint32>(buffer.size()), slot)))
							return EResult::Fail;
					}
					RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
					for (const auto& [slot, rtName] : pass->GetAllPassTextures())
					{
						if (rtName.empty()) continue;
						auto* target = RenderTargetManager::Get().GetRenderTarget(rtName);
						if (target && target->GetTexture())
							m_RHI->BindTextureSampler(target->GetTexture(), sampler, slot);
					}
					for (const auto& [slot, texture] : pass->GetPassSampledTextures())
						if (IsFailure(m_RHI->BindTextureSampler(texture.get(), sampler, slot)))
							return EResult::Fail;
					return m_RHI->SetViewport(0, 0, rtWidth, rtHeight);
				};
				const EResult bindResult = bindPassState();
				if (IsFailure(bindResult))
				{
					ENGINE_LOG_ERROR("Failed to bind camera or pass resources. Pass ID: {}", pass->GetID());
					return bindResult;
				}

				// Reopening a transparent pass for scene-color recopy must restore the same inputs.
				m_PassStateRebind = nullptr;
				if (passType == ERenderPassType::ForwardTransparent && pass->HasPrePassCopy())
					m_PassStateRebind = bindPassState;

				auto meshIt = m_StaticDrawCommands.find(pass->GetID());
				if (meshIt != m_StaticDrawCommands.end())
				{
					if (pass->GetSortType() == ERenderSortType::BackToFront && job.hasCamera)
						SortStaticBackToFront(meshIt->second, cameraBuffer.cameraPosition);

					Frustum frustum{};
					const Frustum* activeFrustum = nullptr;

					if (passType == ERenderPassType::Geometry && job.hasCamera)
					{
						frustum = FrustumCuller::ExtractFrustum(cameraBuffer.viewProjMatrix);
						activeFrustum = &frustum;
					}

					const bool gpuDriven = m_GpuDrivenGeometryEnabled && activeFrustum;
					const auto gpuDrivenStart = std::chrono::steady_clock::now();
					const EResult result = gpuDriven
							? RenderMeshesGpuDriven(meshIt->second, pass, *activeFrustum)
							: RenderMeshes(meshIt->second, pass, activeFrustum);
					if (gpuDriven)
						m_GpuDrivenGeometry.RecordTotalCpuMs(std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - gpuDrivenStart).count());
					if (IsFailure(result))
					{
						ENGINE_LOG_ERROR("ECS mesh rendering failed. Pass ID: {}", pass->GetID());
						return result;
					}
				}

				const auto foliage = m_FoliageDrawCommands.find(pass->GetID());
				if (passType == ERenderPassType::Geometry && foliage != m_FoliageDrawCommands.end() && !foliage->second.empty())
				{
					const EResult foliageResult = RenderFoliageBatches(foliage->second, pass, cameraBuffer);
					if (IsFailure(foliageResult)) return foliageResult;
				}

				m_PassStateRebind = nullptr;

				auto skinnedIt = m_SkinnedDrawCommands.find(pass->GetID());
				if (skinnedIt != m_SkinnedDrawCommands.end())
				{
					const EResult result = RenderSkinnedMeshes(dt, skinnedIt->second, pass->GetSortType(), pass);
					if (IsFailure(result))
					{
						ENGINE_LOG_ERROR("ECS skinned mesh rendering failed. Pass ID: {}", pass->GetID());
						return result;
					}
				}

				auto spriteIt = m_SpriteDrawCommands.find(pass->GetID());
				if (spriteIt != m_SpriteDrawCommands.end())
				{
					const EResult result = RenderSprite(dt, spriteIt->second, pass->GetSortType(), pass);
					if (IsFailure(result))
					{
						ENGINE_LOG_ERROR("ECS sprite rendering failed. Pass ID: {}", pass->GetID());
						return result;
					}
				}

				if (const auto gpuIt = m_GpuParticleDrawCommands.find(pass->GetID()); gpuIt != m_GpuParticleDrawCommands.end())
				{
					// 카메라가 있으면 이미터 경계로 프러스텀 밖 그리기를 건너뛴다(그림자 패스는 RenderGpuParticles가 이미 제외한다).
					const Frustum particleFrustum = FrustumCuller::ExtractFrustum(cameraBuffer.viewProjMatrix);
					const EResult result = RenderGpuParticles(gpuIt->second, pass, job.hasCamera ? &particleFrustum : nullptr);
					if (IsFailure(result))
					{
						ENGINE_LOG_ERROR("GPU particle rendering failed. Pass ID: {}", pass->GetID());
						return result;
					}
				}

				if (const auto dynIt = m_DynamicGeometryDrawCommands.find(pass->GetID()); dynIt != m_DynamicGeometryDrawCommands.end())
				{
					const EResult result = RenderDynamicGeometry(dynIt->second, pass);
					if (IsFailure(result))
					{
						ENGINE_LOG_ERROR("Dynamic geometry rendering failed. Pass ID: {}", pass->GetID());
						return result;
					}
				}

				if (const auto images = m_UIImageDrawCommands.find(pass->GetID()); images != m_UIImageDrawCommands.end())
				{
					const EResult result = RenderUIImages(images->second, pass, rtWidth, rtHeight);
					if (IsFailure(result))
					{
						ENGINE_LOG_ERROR("ECS UI image rendering failed. Pass ID: {}", pass->GetID());
						return result;
					}
				}
			}
			
			auto customIt = m_CustomRenderQueues.find(pass->GetID());
			if (customIt != m_CustomRenderQueues.end())
			{
				for (const auto& command : customIt->second)
				{
					const EResult result = command(dt, pass);
					if (IsFailure(result))
						return result;
				}
			}

			if (IsFailure(m_RHI->EndRenderPass()))
				return EResult::Fail;
			if (passType == ERenderPassType::Geometry) 
				PickingManager::Get().MarkPickingPass(pass->GetID());
		}
		GetRenderPassDelegate(pass->GetID()).Broadcast(dt);
		m_RHI->EndPassMetrics();
	}

	return EResult::Success;
}

EResult Renderer::RenderMeshes(const vector<StaticDrawCommand>& commands, RenderPass* renderPass, const Frustum* frustum)
{
	if (!m_RHI || !renderPass)
		return EResult::Fail;

	if (commands.empty())
		return EResult::Success;

	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult))
		return prepareResult;

	const ERenderPassType passType = renderPass->GetPassType();
	const ScopedFlag orderIndependentScope(m_OrderIndependentDraw, renderPass->IsOrderIndependent());
	const ScopedFlag shadowTransmittanceScope(m_ShadowTransmittanceDraw, renderPass->IsShadowTransmittance());
	MaterialInterface* lastMaterial = nullptr;
	Mesh* lastMesh = nullptr;
	RHIPipeline* lastPipeline = nullptr;

	bool lastMirrored = false;

	MaterialInterface* batchMaterial = nullptr;
	Mesh* batchMesh = nullptr;
	bool batchMirrored = false;
	const FoliageTreeSpace* batchTreeSpace = nullptr;
	vector<InstanceData> instanceBatch;
	instanceBatch.reserve(128);

	// 다층 굴절: 반투명 패스에서 이미 그린 반투명이 있으면 굴절 머티리얼 앞에서 씬 색 복사본을 다시 만들어 앞 층까지 굴절시킨다.
	// 색을 지우지 않는 패스에서만 쓴다(패스를 다시 열 때 Load여야 한다).
	const bool recopyEnabled = static_cast<bool>(m_PassStateRebind) && renderPass->HasPrePassCopy() && !renderPass->IsOrderIndependent() &&
		renderPass->GetLoadOperation() == ERenderPassLoadOperation::RPLO_Load && renderPass->GetStencilLoadOperation() == ERenderPassLoadOperation::RPLO_Load;
	bool drewSinceCopy = false;
	uint32 recopies = 0;

	auto flushBatch = [&]() -> EResult
		{
			if (instanceBatch.empty() || !batchMesh || !batchMaterial)
				return EResult::Success;

			if (recopyEnabled && drewSinceCopy && recopies < MaxRefractionRecopies && RefractsSceneColor(batchMaterial, passType))
			{
				const EResult recopyResult = RecopySceneColor(renderPass);
				if (IsFailure(recopyResult))
					return recopyResult;
				++recopies;
				drewSinceCopy = false;
				// 패스를 다시 열어 파이프라인·머티리얼·메시 바인딩이 사라졌다.
				lastMaterial = nullptr;
				lastMesh = nullptr;
				lastPipeline = nullptr;
			}

			const bool sameMeshPipelineSignature = (batchMaterial == lastMaterial && lastMesh != nullptr && lastPipeline != nullptr &&
				batchMirrored == lastMirrored &&
				batchMesh->IsSkinned() == lastMesh->IsSkinned() &&
				batchMesh->GetTopology() == lastMesh->GetTopology() &&
				batchMesh->GetInputLayoutDescs() == lastMesh->GetInputLayoutDescs());

			if (!sameMeshPipelineSignature)
			{
				const auto bindResult = BindMeshPipeline(batchMesh, batchMaterial, passType, pipelineDesc, &lastPipeline, batchMirrored);
				if (bindResult != EResult::Success)
				{
					// [결함 격리]: 특정 머티리얼 오류로 전체 프레임 렌더링이 멈추지 않도록 해당 배치만 스킵
					instanceBatch.clear();
					return EResult::Success;
				}
				lastMirrored = batchMirrored;
			}
			if (batchMaterial != lastMaterial)
			{
				const bool needsMaterialBind = (passType != ERenderPassType::Shadow) ||
					UsesMaskedShadow(batchMesh, batchMaterial) ||
					batchMaterial->HasPassShader(ERenderPassType::Shadow);
				if (needsMaterialBind && batchMaterial->Bind(2) != EResult::Success)
				{
					instanceBatch.clear();
					return EResult::Success;
				}
				lastMaterial = batchMaterial;
			}

			if (batchMesh != lastMesh)
			{
				if (IsFailure(batchMesh->Bind(0)))
					return EResult::Fail;
				lastMesh = batchMesh;
			}

			const uint32 instanceCount = static_cast<uint32>(instanceBatch.size());
			if (IsFailure(BindMeshBounds(*m_RHI, *batchMesh, batchTreeSpace)) ||
				IsFailure(m_RHI->BindInstanceBuffer(instanceBatch.data(), instanceCount, sizeof(InstanceData))))
				return EResult::Fail;

			const EResult result = batchMesh->GetIndexBuffer()
				? m_RHI->DrawIndexedInstanced(batchMesh->GetIndexCount(), instanceCount)
				: m_RHI->DrawInstanced(batchMesh->GetVertexCount(), instanceCount);

			drewSinceCopy = true;
			instanceBatch.clear();
			return result;
		};

	for (const auto& command : commands)
	{
		Mesh* mesh = command.mesh;
		MaterialInterface* material = command.material;

		if (!mesh || !material)
			return EResult::Fail;

		// 프러스텀 컬링
		if (frustum && command.worldBounds && !FrustumCuller::TestBoundingBox(*frustum, *command.worldBounds))
			continue;

		// 지형(Heightfield) 등 단일 드로우 특수 객체 처리
		if (command.heightfield)
		{
			if (IsFailure(flushBatch()))
				return EResult::Fail;

			batchMaterial = nullptr;
			batchMesh = nullptr;
			batchTreeSpace = nullptr;

			const bool isTerrainGrid = (command.heightfield->gridMesh != nullptr);
			if (material != lastMaterial || mesh != lastMesh || command.mirrored != lastMirrored)
			{
				if (IsFailure(BindMeshPipeline(mesh, material, passType, pipelineDesc, &lastPipeline, command.mirrored, isTerrainGrid)))
					return EResult::Fail;
				lastMirrored = command.mirrored;
			}

			if (material != lastMaterial)
			{
				if (IsFailure(material->Bind(2)))
					return EResult::Fail;
				lastMaterial = material;
			}

			const auto& heightfield = *command.heightfield;
			RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
			if (!heightfield.heightmap || !heightfield.splatmap || !sampler)
				return EResult::Fail;

			// 높이맵·스플랫·구멍 마스크·레이어 노멀은 머티리얼 텍스처 범위(t0~t7, space1, 셰이더 그래프가 씀) 밖의 space3에 둔다.
			// space3 샘플러는 s0~s7뿐이라 슬롯 16 이상은 텍스처만 묶는다(셰이더는 Load 또는 space1 샘플러로 읽는다).
			if (IsFailure(m_RHI->BindTexture(heightfield.heightmap.get(), TerrainHeightmapSlot)) ||
				IsFailure(m_RHI->BindTexture(heightfield.splatmap.get(), TerrainSplatSlot)))
				return EResult::Fail;
			// 레이어 4~7 가중치, 구멍 마스크, 레이어 알베도(t8~t15, space1), 레이어 노멀(t0~t7, space3).
			if (heightfield.splatmapExtra && IsFailure(m_RHI->BindTexture(heightfield.splatmapExtra.get(), TerrainSplatExtraSlot)))
				return EResult::Fail;
			if (heightfield.holeMask && IsFailure(m_RHI->BindTexture(heightfield.holeMask.get(), TerrainHoleMaskSlot)))
				return EResult::Fail;
			for (uint32 layer = 0; layer < HeightfieldDrawData::MaxLayers; ++layer)
			{
				if (heightfield.layerTextures[layer] &&
					IsFailure(m_RHI->BindTextureSampler(heightfield.layerTextures[layer], sampler, 8 + layer)))
					return EResult::Fail;
				if (heightfield.layerNormalTextures[layer] &&
					IsFailure(m_RHI->BindTexture(heightfield.layerNormalTextures[layer], TerrainLayerNormalBaseSlot + layer)))
					return EResult::Fail;
				if (heightfield.layerOrmhTextures[layer] &&
					IsFailure(m_RHI->BindTexture(heightfield.layerOrmhTextures[layer], TerrainLayerOrmhBaseSlot + layer)))
					return EResult::Fail;
			}

			// 지형 드로우만 SceneUBO 뒤에 레이어 상수를 붙인다. VS·그림자·모션 벡터 셰이더는 앞 96바이트(ObjectData)만 읽는다.
			// terrainPS.hlsl의 TerrainObjectData와 배치가 같아야 한다(BINDING_LAYOUT.md).
			struct TerrainObjectData
			{
				SceneUBO object;
				vec4 layerTiling[2];                                // 레이어 0~7 반복 길이(m)
				vec4 layerTint[HeightfieldDrawData::MaxLayers];     // 레이어 색 배율
				vec4 layerPbrParams[HeightfieldDrawData::MaxLayers]; // z: 노멀 유무, w: bit 0 ORMH, bit 1 Triplanar, bit 2 BC5, bit 3 StochasticTiling
				vec4 terrainShadingParams;                          // x: HeightBlendContrast, y: MacroTilingScale, z: MacroStart, w: MacroEnd
				vec4 terrainShadingExtra;                           // x: MacroBlendStrength, y: CliffCosEnd, z: CliffCosStart, w: CliffLayerIndex(<0 disabled)
			};
			static_assert(offsetof(TerrainObjectData, layerTiling) == 96);
			static_assert(offsetof(TerrainObjectData, layerPbrParams) == 256);
			static_assert(offsetof(TerrainObjectData, terrainShadingParams) == 384);
			static_assert(sizeof(TerrainObjectData) == 416);

			TerrainObjectData objectData{};
			objectData.object.worldMatrix = command.worldMatrix;
			objectData.object.pickingData.x = static_cast<float>(command.pickingId);
			uint32 normalNeighborMask = 0;
			if (passType == ERenderPassType::Geometry && heightfield.normalNeighbors)
			{
				for (uint32 edge = 0; edge < heightfield.normalNeighbors->size(); ++edge)
				{
					const auto& map = (*heightfield.normalNeighbors)[edge];
					if (!map) continue;
					if (IsFailure(m_RHI->BindTexture(map.get(), TerrainNormalNeighborBaseSlot + edge)))
						return EResult::Fail;
					normalNeighborMask |= 1u << edge;
				}
			}
			objectData.object.heightfieldData = vec4(heightfield.maxHeight, heightfield.cellSpacing.x,
				heightfield.cellSpacing.y, static_cast<f32>(normalNeighborMask));
			for (uint32 layer = 0; layer < HeightfieldDrawData::MaxLayers; ++layer)
			{
				objectData.layerTiling[layer / 4][layer % 4] = heightfield.layerTiling[layer];
				objectData.layerTint[layer] = heightfield.layerTints[layer];
				objectData.layerPbrParams[layer] = heightfield.layerPbrParams[layer];
			}
			objectData.terrainShadingParams = heightfield.shadingParams;
			objectData.terrainShadingExtra = heightfield.shadingExtra;

			lastMaterial = nullptr;

			if (IsFailure(m_RHI->BindConstantBuffer(&objectData, sizeof(objectData), 1)))
				return EResult::Fail;

			if (mesh != lastMesh)
			{
				if (IsFailure(mesh->Bind(0)))
					return EResult::Fail;
				lastMesh = mesh;
			}

			EResult result = EResult::Success;
			if (isTerrainGrid)
			{
				result = mesh->GetIndexBuffer()
					? m_RHI->DrawIndexed(mesh->GetIndexCount())
					: m_RHI->Draw(mesh->GetVertexCount());
			}
			else
			{
				InstanceData inst{};
				inst.worldMatrix = command.worldMatrix;
				inst.pickingData = vec4(static_cast<float>(command.pickingId), command.receiveDecals ? 0.f : 1.f, command.distanceFade, command.foliageData);
				inst.customData = command.customData;
				if (IsFailure(m_RHI->BindInstanceBuffer(&inst, 1, sizeof(InstanceData))))
					return EResult::Fail;
				result = mesh->GetIndexBuffer()
					? m_RHI->DrawIndexedInstanced(mesh->GetIndexCount(), 1)
					: m_RHI->DrawInstanced(mesh->GetVertexCount(), 1);
			}

			if (IsFailure(result))
				return result;

			continue;
		}

		// 일반 정적 메시 배칭 플러시 판정:
		// 1) 메시가 달라진 경우 무조건 플러시
		// 2) 일반 패스(Geometry 등): 머티리얼이 달라지면 플러시
		// 3) 섀도우 패스: 깊이 전용 렌더링이므로 CullMode와 FrontFace가 일치하면 서로 다른 머티리얼이라도 단일 인스턴스 배치로 병합 허용
		//    단, 텍스처로 구멍을 내는 Masked 재질은 머티리얼이 다르면 병합하지 않음
		// 4) 동적 링 버퍼 오버플로 방지를 위한 최대 배치 인스턴스 수(1024) 도달 시 분할 플러시
		const bool isShadowPass = (passType == ERenderPassType::Shadow);
		bool needsFlush = false;
		const FoliageTreeSpace* treeSpace = command.foliageOwner && command.foliageOwner->treeSpace
			? &*command.foliageOwner->treeSpace : nullptr;

		if (batchMesh)
		{
			// 감긴 방향이 다르면 앞면 방향이 다른 파이프라인이 필요하다.
			if (mesh != batchMesh || command.mirrored != batchMirrored || treeSpace != batchTreeSpace)
			{
				needsFlush = true;
			}
			else if (!isShadowPass)
			{
				if (material != batchMaterial)
					needsFlush = true;
			}
			else
			{
				if (batchMaterial && material)
				{
					if (material->GetCullMode() != batchMaterial->GetCullMode() ||
						material->GetFrontFace() != batchMaterial->GetFrontFace())
					{
						needsFlush = true;
					}
					else if (material != batchMaterial &&
						(UsesMaskedShadow(mesh, material) || UsesMaskedShadow(batchMesh, batchMaterial)))
					{
						needsFlush = true;
					}
				}
			}

			if (!needsFlush && instanceBatch.size() >= 1024)
			{
				needsFlush = true;
			}
		}

		if (needsFlush)
		{
			if (IsFailure(flushBatch()))
				return EResult::Fail;

			batchMaterial = material;
			batchMesh = mesh;
			batchMirrored = command.mirrored;
			batchTreeSpace = treeSpace;
		}
		else if (!batchMesh)
		{
			batchMaterial = material;
			batchMesh = mesh;
			batchMirrored = command.mirrored;
			batchTreeSpace = treeSpace;
		}

		InstanceData inst{};
		inst.worldMatrix = command.worldMatrix;
		inst.pickingData.x = static_cast<float>(command.pickingId);
		inst.pickingData.y = command.receiveDecals ? 0.0f : 1.0f;
		inst.pickingData.z = command.distanceFade;
		inst.pickingData.w = command.foliageData;
		inst.customData = command.customData;
		instanceBatch.push_back(inst);
	}

	// 잔여 배치 최종 플러시
	return flushBatch();
}

EResult Renderer::RenderMeshesGpuDriven(const vector<StaticDrawCommand>& commands, RenderPass* renderPass, const Frustum& frustum)
{
	if (!m_RHI || !renderPass)
		return EResult::Fail;

	if (commands.empty())
		return EResult::Success;

	// 컬링은 아무 드로우도 기록하기 전에 끝나므로, 실패하면 CPU 기준 경로가 그대로 전체를 그린다.
	GpuDrivenCullResult cull;
	if (!IsSuccess(m_GpuDrivenGeometry.Cull(commands, frustum, cull)) || cull.batches.empty())
		return RenderMeshes(commands, renderPass, &frustum);

	const EResult drawn = DrawGpuDrivenBatches(cull, renderPass);
	if (IsFailure(drawn) || cull.leftover.empty()) return drawn;
	return RenderMeshes(cull.leftover, renderPass, &frustum);
}

EResult Renderer::RenderFoliageBatches(const vector<FoliageDrawBatch>& batches, RenderPass* pass, const CameraBuffer& camera)
{
	const Frustum frustum = FrustumCuller::ExtractFrustum(camera.viewProjMatrix);
	vector<StaticDrawCommand> fallback;
	for (const auto& batch : batches)
	{
		const auto& source = *batch.source;
		if (source.bounds)
		{
			if (!FrustumCuller::TestBoundingBox(frustum, *source.bounds)) continue;
			const vec3 closest = glm::clamp(camera.cameraPosition, source.bounds->min, source.bounds->max);
			const vec3 delta = closest - camera.cameraPosition;
			if (source.range.x > 0.0f && glm::dot(delta, delta) > source.range.x * source.range.x) continue;
		}

		GpuDrivenCullResult cull;
		if ((m_GpuDrivenGeometryEnabled || batch.allowGpu) &&
			m_GpuDrivenGeometry.CullFoliage(batch, frustum, camera.cameraPosition, cull) == EResult::Success)
		{
			const EResult drawn = DrawGpuDrivenBatches(cull, pass);
			if (IsFailure(drawn)) return drawn;
			continue;
		}
		AppendFoliageCpuDraws(batch, &camera.cameraPosition, false, fallback);
	}

	std::sort(fallback.begin(), fallback.end(), [](const StaticDrawCommand& a, const StaticDrawCommand& b)
		{
			if (a.material != b.material) return std::less<MaterialInterface*>{}(a.material, b.material);
			if (a.mesh != b.mesh) return std::less<Mesh*>{}(a.mesh, b.mesh);
			return a.mirrored < b.mirrored;
		});
	return fallback.empty() ? EResult::Success : RenderMeshes(fallback, pass, &frustum);
}

EResult Renderer::DrawGpuDrivenBatches(const GpuDrivenCullResult& cull, RenderPass* renderPass)
{
	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult))
		return prepareResult;

	const ERenderPassType passType = renderPass->GetPassType();
	MaterialInterface* lastMaterial = nullptr;
	Mesh* lastMesh = nullptr;
	RHIPipeline* lastPipeline = nullptr;
	bool lastMirrored = false;

	// 배치마다 RenderMeshes의 flushBatch와 같은 바인딩을 한 뒤, 인스턴스 수만 GPU가 정한 간접 드로우를 낸다.
	for (uint32 batchIndex = 0; batchIndex < cull.batches.size(); ++batchIndex)
	{
		const GpuDrivenBatch& batch = cull.batches[batchIndex];

		const bool sameMeshPipelineSignature = (batch.material == lastMaterial && lastMesh != nullptr && lastPipeline != nullptr &&
			batch.mirrored == lastMirrored &&
			batch.mesh->IsSkinned() == lastMesh->IsSkinned() &&
			batch.mesh->GetTopology() == lastMesh->GetTopology() &&
			batch.mesh->GetInputLayoutDescs() == lastMesh->GetInputLayoutDescs());

		if (!sameMeshPipelineSignature)
		{
			if (BindMeshPipeline(batch.mesh, batch.material, passType, pipelineDesc, &lastPipeline, batch.mirrored) != EResult::Success)
				continue; // [결함 격리]: CPU 경로와 같이 해당 배치만 건너뛴다.
			lastMirrored = batch.mirrored;
		}
		if (batch.material != lastMaterial)
		{
			if (batch.material->Bind(2) != EResult::Success)
				continue;
			lastMaterial = batch.material;
		}
		if (batch.mesh != lastMesh)
		{
			if (IsFailure(batch.mesh->Bind(0)))
				return EResult::Fail;
			lastMesh = batch.mesh;
		}

		if (IsFailure(BindMeshBounds(*m_RHI, *batch.mesh, batch.treeSpace)) ||
			IsFailure(m_RHI->BindInstanceBuffer(cull.instanceBuffer, batch.firstCandidate * static_cast<uint32>(sizeof(InstanceData)))))
			return EResult::Fail;
		if (IsFailure(m_RHI->DrawIndexedInstancedIndirect(cull.argumentBuffer, batchIndex * RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE)))
			return EResult::Fail;
	}

	return EResult::Success;
}

EResult Renderer::RenderSkinnedMeshes(f32 dt, vector<SkinnedDrawCommand>& commands, ERenderSortType sortType, RenderPass* renderPass)
{
	if (!m_RHI || !renderPass) return EResult::Fail;
	if (commands.empty()) return EResult::Success;
	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult)) return prepareResult;
	const ERenderPassType passType = renderPass->GetPassType();
	const ScopedFlag orderIndependentScope(m_OrderIndependentDraw, renderPass->IsOrderIndependent());
	const ScopedFlag shadowTransmittanceScope(m_ShadowTransmittanceDraw, renderPass->IsShadowTransmittance());
	MaterialInterface* lastMaterial = nullptr;
	Mesh* lastMesh = nullptr;
	bool lastMirrored = false;
	static const vector<mat4> s_IdentityBones(256, glm::identity<mat4>());

	for (auto& command : commands)
	{
		if (!command.mesh || !command.material) continue;
		const bool mirrored = IsMirroredTransform(command.worldMatrix);
		if (command.material != lastMaterial || command.mesh != lastMesh || mirrored != lastMirrored)
		{
			if (IsFailure(BindMeshPipeline(command.mesh, command.material, passType, pipelineDesc, nullptr, mirrored)))
				return EResult::Fail;
			lastMirrored = mirrored;
		}
		if (command.material != lastMaterial)
		{
			if (IsFailure(command.material->Bind(2)))
				return EResult::Fail;
			lastMaterial = command.material;
		}
		// 드로우별 머티리얼 상수 버퍼 바인딩 (slot 2: b0, space3)
		// 머티리얼을 공유하더라도 개별 드로우의 상수(피격 발광, 파라미터 오버라이드 등)가 독립 적용되도록 보장
		MaterialConstants drawConstants = command.materialConstants;
		if (drawConstants.materialFlags == 0 && command.material)
		{
			command.material->BuildMaterialConstants(drawConstants);
		}
		if (IsFailure(m_RHI->BindConstantBuffer(&drawConstants, sizeof(MaterialConstants), 2)))
			return EResult::Fail;
		if (command.mesh != lastMesh)
		{
			if (IsFailure(command.mesh->Bind(0)))
				return EResult::Fail;
			lastMesh = command.mesh;
		}
		// 1. 오브젝트 상수 버퍼 (월드 행렬 등) 바인딩: b0, space2 (Root Parameter [3])
		SceneUBO objectData{};
		objectData.worldMatrix = command.worldMatrix;
		objectData.pickingData.x = static_cast<float>(command.pickingId);
		objectData.pickingData.y = command.receiveDecals ? 0.0f : 1.0f;
		objectData.heightfieldData = command.surfaceWetness;
		if (IsFailure(m_RHI->BindConstantBuffer(&objectData, sizeof(objectData), 1)))
			return EResult::Fail;
		// 2. 뼈 행렬 StructuredBuffer 바인딩 (최소 256개 본 크기 보장으로 GPU OOB 원천 차단)
		static vector<mat4> s_BoneUploadBuffer(256, glm::identity<mat4>());
		if (command.boneMatrices && !command.boneMatrices->empty())
		{
			const size_t copyCount = std::min(command.boneMatrices->size(), s_BoneUploadBuffer.size());
			std::memcpy(s_BoneUploadBuffer.data(), command.boneMatrices->data(), copyCount * sizeof(mat4));
			if (copyCount < s_BoneUploadBuffer.size())
			{
				std::fill(s_BoneUploadBuffer.begin() + copyCount, s_BoneUploadBuffer.end(), glm::identity<mat4>());
			}
			if (IsFailure(m_RHI->BindInstanceBuffer(s_BoneUploadBuffer.data(), static_cast<uint32>(s_BoneUploadBuffer.size()), sizeof(mat4))))
				return EResult::Fail;
		}
		else
		{
			if (IsFailure(m_RHI->BindInstanceBuffer(s_IdentityBones.data(), static_cast<uint32>(s_IdentityBones.size()), sizeof(mat4))))
				return EResult::Fail;
		}
		// 3. 인덱스 드로우
		const EResult drawResult = command.mesh->GetIndexBuffer()
			? m_RHI->DrawIndexed(command.mesh->GetIndexCount())
			: m_RHI->Draw(command.mesh->GetVertexCount());
		if (IsFailure(drawResult))
			return drawResult;
	}
	return EResult::Success;
}

// 중간 실패 반환까지 포함해 스프라이트·GPU 입자 그리기의 CPU 시간을 프레임 통계에 더한다.
struct SpriteTimer
{
	Engine::Renderer::SpriteFrameStats& stats;
	std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	~SpriteTimer() { stats.cpuMs += std::chrono::duration<Engine::f64, std::milli>(std::chrono::steady_clock::now() - start).count(); }
};

EResult Renderer::RenderSprite(f32 dt, vector<SpriteDrawCommand>& commands, ERenderSortType sortType, RenderPass* renderPass)
{
	if (!m_RHI || !renderPass)
		return EResult::Fail;

	if (commands.empty())
		return EResult::Success;

	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult))
		return prepareResult;

	const ERenderPassType passType = renderPass->GetPassType();

	auto& samplerManager = SamplerManager::Get();
	RHISampler* sampler = samplerManager.GetDefaultSampler();

	if (renderPass->UsesPointSpriteSampling())
	{
		SamplerDesc desc{};
		desc.MinFilter = ESamplerFilter::Point;
		desc.MagFilter = ESamplerFilter::Point;
		desc.MipFilter = ESamplerFilter::Point;
		sampler = samplerManager.GetOrCreateSampler(desc);
	}

	if (!sampler)
		return EResult::Fail;

	MaterialInterface* lastMaterial = nullptr;
	Mesh* lastMesh = nullptr;
	Texture* lastTexture = nullptr;

	MaterialInterface* batchMaterial = nullptr;
	Mesh* batchMesh = nullptr;
	Texture* batchTexture = nullptr;
	vector<SpriteInstanceData> instanceBatch;
	instanceBatch.reserve(128);

	const SpriteTimer spriteTimer{ m_SpriteStats };
	m_SpriteStats.instances += static_cast<uint32>(commands.size());

	auto flushBatch = [&]() -> EResult
		{
			if (instanceBatch.empty() || !batchMesh || !batchMaterial || !batchTexture)
				return EResult::Success;

			if (batchMaterial != lastMaterial || batchMesh != lastMesh)
			{
				const auto bindResult = BindMeshPipeline(batchMesh, batchMaterial, passType, pipelineDesc);
				if (bindResult != EResult::Success)
				{
					instanceBatch.clear();
					return EResult::Success;
				}
				lastMaterial = batchMaterial;
			}

			if (batchTexture != lastTexture)
			{
				RHITexture* rhiTexture = batchTexture->GetRHITexture();
				if (!rhiTexture || IsFailure(m_RHI->BindTextureSampler(rhiTexture, sampler, 0)))
				{
					instanceBatch.clear();
					return EResult::Fail;
				}
				lastTexture = batchTexture;
			}

			if (batchMesh != lastMesh)
			{
				if (IsFailure(batchMesh->Bind(0)))
				{
					instanceBatch.clear();
					return EResult::Fail;
				}
				lastMesh = batchMesh;
			}

			const uint32 instanceCount = static_cast<uint32>(instanceBatch.size());
			++m_SpriteStats.draws;
			if (IsFailure(m_RHI->BindInstanceBuffer(instanceBatch.data(), instanceCount, sizeof(SpriteInstanceData))))
			{
				instanceBatch.clear();
				return EResult::Fail;
			}

			const EResult result = batchMesh->GetIndexBuffer()
				? m_RHI->DrawIndexedInstanced(batchMesh->GetIndexCount(), instanceCount)
				: m_RHI->DrawInstanced(batchMesh->GetVertexCount(), instanceCount);

			instanceBatch.clear();
			return result;
		};

	for (const auto& command : commands)
	{
		if (!command.mesh || !command.material || !command.texture)
			return EResult::Fail;

		RHITexture* texture = command.texture->GetRHITexture();
		if (!texture || !command.mesh->GetIndexBuffer())
			return EResult::Fail;

		// 머티리얼·메시·텍스처 상태가 변경되거나 최대 인스턴스 배치 수(1024) 도달 시 이전 배치 일괄 제출
		if (batchMesh && (command.material != batchMaterial || command.mesh != batchMesh ||
			command.texture != batchTexture || instanceBatch.size() >= 1024))
		{
			if (IsFailure(flushBatch()))
				return EResult::Fail;
		}

		batchMaterial = command.material;
		batchMesh = command.mesh;
		batchTexture = command.texture;

		SpriteInstanceData inst{};
		inst.worldMatrix = command.worldMatrix;
		inst.color = command.color;
		inst.uvTransform = command.uvTransform;
		inst.pickingData = vec4(static_cast<float>(command.pickingId), 0.0f, 0.0f, 0.0f);
		instanceBatch.push_back(inst);
	}

	return flushBatch();
}

EResult Renderer::RenderGpuParticles(const vector<GpuParticleDrawCommand>& commands, RenderPass* renderPass, const Frustum* frustum)
{
	if (!m_RHI || !renderPass) return EResult::Fail;
	// shortcut: 그림자를 드리우지 않는다(섀도 VS가 입자 위치를 모른다), 필요하면 섀도용 GPU 입자 VS를 따로 만든다.
	if (commands.empty() || m_GpuParticlesFailed || renderPass->GetPassType() == ERenderPassType::Shadow) return EResult::Success;

	RHIPipelineDesc passDesc;
	if (const EResult result = PreparePassPipelineDesc(renderPass, passDesc); IsFailure(result)) return result;
	RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
	if (!m_GpuParticleVS.IsValid() || !m_GpuParticleVS.Get())
		m_GpuParticleVS = ResourceManager::Get().GetResourceHandle<Shader>(L"Resources/Shader/GBufferGpuParticleVS");
	Shader* vertexShader = m_GpuParticleVS.Get();
	if (!sampler || !vertexShader || !vertexShader->GetRHIShader())
	{
		static bool s_Logged = false;
		if (!std::exchange(s_Logged, true)) ENGINE_LOG_ERROR("GPU particle vertex shader is not loaded; GPU particles are not drawn.");
		return EResult::Success;
	}

	const SpriteTimer timer{ m_SpriteStats };
	for (const auto& command : commands)
	{
		if (!command.mesh || !command.material || !command.texture || !command.state || command.count == 0) continue;
		if (frustum && command.worldBounds && !FrustumCuller::TestBoundingBox(*frustum, *command.worldBounds)) continue;
		RHITexture* texture = command.texture->GetRHITexture();
		if (!texture || !command.mesh->GetIndexBuffer()) continue;

		// 머티리얼의 픽셀 셰이더·블렌드·깊이는 그대로 두고 정점 셰이더만 GPU 입자용으로 바꾼다.
		RHIPipelineDesc desc = passDesc;
		if (IsFailure(PrepareMeshPipelineDesc(command.mesh, command.material, renderPass->GetPassType(), desc))) continue;
		desc.vertexShader = vertexShader->GetRHIShader();
		RHIPipeline* pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
		if (!pipeline) continue;

		if (IsFailure(m_RHI->BindPipeline(pipeline)) || IsFailure(m_RHI->BindTextureSampler(texture, sampler, 0)) || IsFailure(command.mesh->Bind(0)) ||
			IsFailure(m_RHI->BindConstantBuffer(&command.constants, sizeof(GpuParticleConstants), 1)) ||
			IsFailure(m_RHI->BindInstanceBuffer(command.state.get(), 0)) ||
			IsFailure(m_RHI->DrawIndexedInstanced(command.mesh->GetIndexCount(), command.count)))
			return EResult::Fail;
		m_SpriteStats.gpuInstances += command.count;
		++m_SpriteStats.gpuDraws;
	}
	return EResult::Success;
}

EResult Renderer::RenderDynamicGeometry(const vector<DynamicGeometryDrawCommand>& commands, RenderPass* renderPass)
{
	if (!m_RHI || !renderPass) return EResult::Fail;
	if (commands.empty()) return EResult::Success;

	RHIPipelineDesc pipelineDesc;
	if (const EResult result = PreparePassPipelineDesc(renderPass, pipelineDesc); IsFailure(result)) return result;
	RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
	if (!sampler) return EResult::Fail;

	// 메시와 같은 2스트림 레이아웃(슬롯 0: 위치, 슬롯 1: 재질 속성)을 써서 기존 스프라이트 VS를 그대로 사용한다.
	static const vector<InputLayoutDesc> s_DynamicLayouts = { VertexPosition::Layout, VertexMaterial::Layout };
	const ERenderPassType passType = renderPass->GetPassType();

	for (const auto& command : commands)
	{
		const uint32 vertexCount = static_cast<uint32>(command.positions.size());
		if (!command.material || !command.texture || vertexCount < 3 || command.attributes.size() != vertexCount) continue;
		RHITexture* rhiTexture = command.texture->GetRHITexture();
		if (!rhiTexture) continue;

		if (PrepareMeshPipelineDesc(nullptr, command.material, passType, pipelineDesc) != EResult::Success) continue;
		pipelineDesc.inputLayouts = s_DynamicLayouts;
		pipelineDesc.topology = command.topology;
		auto* pipeline = PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
		if (!pipeline || IsFailure(m_RHI->BindPipeline(pipeline))) continue;

		// 동적 정점 버퍼를 지원하지 않는 백엔드는 조용히 건너뛴다. (호출 측 대체 경로는 3단계에서 처리)
		const EResult vbResult = m_RHI->BindDynamicVertexBuffer(0, command.positions.data(), vertexCount, sizeof(VertexPosition));
		if (vbResult == EResult::NotImplemented) return EResult::Success;
		if (IsFailure(vbResult) ||
			IsFailure(m_RHI->BindDynamicVertexBuffer(1, command.attributes.data(), vertexCount, sizeof(VertexMaterial))))
			return EResult::Fail;

		SpriteInstanceData instance{};
		instance.worldMatrix = glm::identity<mat4>();
		instance.color = command.color;
		instance.uvTransform = vec4(0.0f, 0.0f, 1.0f, 1.0f);
		instance.pickingData = vec4(static_cast<f32>(command.pickingId), 0.0f, 0.0f, 0.0f);

		if (IsFailure(m_RHI->BindTextureSampler(rhiTexture, sampler, 0)) ||
			IsFailure(m_RHI->BindInstanceBuffer(&instance, 1, sizeof(SpriteInstanceData))) ||
			IsFailure(m_RHI->DrawInstanced(vertexCount, 1)))
			return EResult::Fail;
	}
	return EResult::Success;
}

EResult Renderer::RenderUIImages(const vector<UIImageDrawCommand>& commands, RenderPass* renderPass, uint32 width, uint32 height)
{
	if (!m_RHI || !renderPass) return EResult::Fail;
	if (commands.empty()) return EResult::Success;
	struct AlphaMaskUBO
	{
		vec4 xPlane{ 0.0f };
		vec4 yPlane{ 0.0f };
		vec4 uvTransform{ 0.0f };
		vec4 uvClamp{ 0.0f };
	};
	struct ImageUBO
	{
		mat4 worldMatrix;
		vec4 uvRect;
		vec2 tiling;
		vec2 offset;
		vec4 color;
		UIEllipseMaskPlanes ellipseMaskPlanes;
		std::array<AlphaMaskUBO, MaxUIAlphaMasks> alphaMasks;
	};
	static_assert(sizeof(AlphaMaskUBO) == 64);
	static_assert(sizeof(ImageUBO) == 368);
	static_assert(offsetof(ImageUBO, color) == 96);
	static_assert(offsetof(ImageUBO, ellipseMaskPlanes) == 112);
	static_assert(offsetof(ImageUBO, alphaMasks) == 240);
	auto* sampler = SamplerManager::Get().GetDefaultSampler();
	if (!sampler) return EResult::Fail;
	RHIPipelineDesc pipelineDesc;
	const EResult prepareResult = PreparePassPipelineDesc(renderPass, pipelineDesc);
	if (IsFailure(prepareResult)) return prepareResult;

	const ERenderPassType passType = renderPass->GetPassType();
	auto defaultMaterialHandle = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Engine://Material/UIMaterial.bammat.json");
	if (!defaultMaterialHandle.IsValid())
		defaultMaterialHandle = ResourceManager::Get().GetResourceHandle<MaterialInterface>(L"Resources/Material/UIMaterial.bammat.json");
	auto* defaultMaterial = defaultMaterialHandle.Get();
	auto* defaultPixelShader = defaultMaterial ? defaultMaterial->GetPixelShader(passType) : nullptr;
	MaterialInterface* lastMaterial = nullptr;
	bool bindAlphaTextures = false;
	vec2 lastCanvasSize(0.0f);
	const glm::uvec4 fullScissor(0, 0, width, height);
	glm::uvec4 lastScissor = fullScissor;
	for (const auto& command : commands)
	{
		Texture* texture = command.textureHandle.Get();
		MaterialInterface* material = command.alphaMaskCount > 0 ? defaultMaterial : command.materialHandle.Get();
		if (command.alphaMaskCount > MaxUIAlphaMasks || (command.alphaMaskCount > 0 && !defaultPixelShader)) continue;
		if (!texture || !material || !texture->GetRHITexture() ||
			command.canvasSize.x <= 0.0f || command.canvasSize.y <= 0.0f) return EResult::InvalidArgument;
		if (material != lastMaterial)
		{
			if (IsFailure(BindMeshPipeline(nullptr, material, passType, pipelineDesc)))
			{
				if (defaultMaterial && defaultMaterial != material &&
					IsSuccess(BindMeshPipeline(nullptr, defaultMaterial, passType, pipelineDesc)))
				{
					lastMaterial = defaultMaterial;
				}
				else
				{
					continue;
				}
			}
			else
			{
				lastMaterial = material;
			}
			bindAlphaTextures = defaultPixelShader && lastMaterial->GetPixelShader(passType) == defaultPixelShader;
		}
		if (command.canvasSize != lastCanvasSize)
		{
			CameraBuffer camera{};
			camera.viewMatrix = camera.invViewMatrix = mat4(1.0f);
			camera.projMatrix = glm::ortho(0.0f, command.canvasSize.x, command.canvasSize.y, 0.0f, -1.0f, 1.0f);
			camera.invProjMatrix = glm::inverse(camera.projMatrix);
			camera.viewProjMatrix = camera.projMatrix;
			camera.invViewProjMatrix = camera.invProjMatrix;

			if (IsFailure(m_RHI->BindConstantBuffer(&camera, sizeof(camera), 0)))
				return EResult::Fail;

			lastCanvasSize = command.canvasSize;
		}
		glm::uvec4 scissor = fullScissor;
		if (const auto& clip = command.clipRect)
		{
			if (!std::isfinite(clip->x) || !std::isfinite(clip->y) || !std::isfinite(clip->z) || !std::isfinite(clip->w))
				return EResult::InvalidArgument;
			const vec2 scale = vec2(width, height) / command.canvasSize;
			const auto toPixel = [](float edge, float pixelScale, uint32 limit)
			{
				// Use half-open bounds at pixel centers, matching the logical hit test.
				return static_cast<uint32>(glm::clamp(std::ceil(edge * pixelScale - 0.5f), 0.0f, static_cast<float>(limit)));
			};
			scissor = { toPixel(clip->x, scale.x, width), toPixel(clip->y, scale.y, height),
				toPixel(clip->z, scale.x, width), toPixel(clip->w, scale.y, height) };
			if (scissor.x >= scissor.z || scissor.y >= scissor.w) continue;
		}
		if (scissor != lastScissor)
		{
			if (IsFailure(m_RHI->SetScissorRect(scissor.x, scissor.y, scissor.z, scissor.w))) return EResult::Fail;
			lastScissor = scissor;
		}
		ImageUBO data{};
		data.worldMatrix = command.worldMatrix;
		data.uvRect = vec4(vec2(command.uvTransform),
			vec2(command.uvTransform) + vec2(command.uvTransform.z, command.uvTransform.w));
		data.tiling = vec2(1.0f);
		data.color = command.color;
		data.ellipseMaskPlanes.fill(vec4(0.0f));
		const auto maskPlanes = std::min(command.ellipseMaskCount, MaxUIEllipseMasks) * 2;
		std::copy_n(command.ellipseMaskPlanes.begin(), maskPlanes, data.ellipseMaskPlanes.begin());
		auto* baseTexture = texture->GetRHITexture();
		std::array<RHITexture*, MaxUIAlphaMasks> alphaTextures;
		alphaTextures.fill(baseTexture);
		bool validMasks = true;
		for (std::size_t i = 0; i < command.alphaMaskCount; ++i)
		{
			const auto& region = command.alphaMasks[i];
			const auto* mask = region.texture.Get();
			auto* maskTexture = mask ? mask->GetRHITexture() : nullptr;
			if (!maskTexture || maskTexture->GetWidth() == 0 || maskTexture->GetHeight() == 0)
			{
				validMasks = false;
				break;
			}
			alphaTextures[i] = maskTexture;
			const vec2 textureSize(maskTexture->GetWidth(), maskTexture->GetHeight());
			data.alphaMasks[i] = { region.xPlane, region.yPlane, region.uvTransform, UIAlphaMaskUVBounds(region.uvTransform, textureSize) };
		}
		if (!validMasks) continue;
		if (bindAlphaTextures)
		{
			// SDL declares all fragment descriptors, including both inactive mask slots.
			for (uint32 i = 0; i < alphaTextures.size(); ++i)
				if (IsFailure(m_RHI->BindTextureSampler(alphaTextures[i], sampler, 1 + i))) return EResult::Fail;
		}
		if (IsFailure(m_RHI->BindConstantBuffer(&data, sizeof(data), 1)) ||
			IsFailure(m_RHI->BindTextureSampler(baseTexture, sampler, 0)) ||
			IsFailure(m_RHI->Draw(6))) return EResult::Fail;
	}
	if (lastScissor != fullScissor && IsFailure(m_RHI->SetScissorRect(0, 0, width, height)))
		return EResult::Fail;
	// Restore the pass projection for legacy UI components drawn afterwards.
	if (renderPass->GetRenderTargetCount() > 0)
	{
		if (auto* target = RenderTargetManager::Get().GetRenderTarget(renderPass->GetRenderTargetName(0)))
		{
			CameraBuffer camera{};
			camera.viewMatrix = camera.invViewMatrix = mat4(1.0f);
			camera.projMatrix = glm::ortho(0.0f, float(target->GetWidth()),
				float(target->GetHeight()), 0.0f, -1.0f, 1.0f);
			camera.invProjMatrix = glm::inverse(camera.projMatrix);
			camera.viewProjMatrix = camera.projMatrix;
			camera.invViewProjMatrix = camera.invProjMatrix;
			return m_RHI->BindConstantBuffer(&camera, sizeof(camera), 0);
		}
	}
	return EResult::Success;
}

EResult Renderer::RenderMotionVectors(const MotionVectorInfo& info, MotionHistory& history, RenderPass* renderPass)
{
	if (!m_RHI || !renderPass) return EResult::InvalidArgument;

	static const vector<StaticDrawCommand> noStatic;
	static const vector<SkinnedDrawCommand> noSkinned;
	const auto findStatic = [&](RenderPassID passID) -> const vector<StaticDrawCommand>&
		{
			const auto it = m_StaticDrawCommands.find(passID);
			return it != m_StaticDrawCommands.end() ? it->second : noStatic;
		};
	const auto findSkinned = [&](RenderPassID passID) -> const vector<SkinnedDrawCommand>&
		{
			const auto it = m_SkinnedDrawCommands.find(passID);
			return it != m_SkinnedDrawCommands.end() ? it->second : noSkinned;
		};
	// 반투명 단계는 반투명 패스에 제출된 물체를, 불투명 단계는 Geometry 패스에 제출된 물체를 그린다.
	const RenderPassID sourcePass = info.translucentPhase ? info.transparentPass : info.geometryPass;
	const auto& staticCommands = findStatic(sourcePass);
	const auto& skinnedCommands = findSkinned(sourcePass);

	// 스킨드와 정적 컴포넌트를 함께 가진 엔티티, 같은 엔티티의 불투명·반투명 서브메시를 구분한다.
	constexpr uint64 skinnedKeyBit = 1ull << 63u;
	constexpr uint64 translucentKeyBit = 1ull << 62u;
	const auto motionKey = [](const RenderObjectId& id, bool skinned, bool translucent)
		{
			return (id.GetKey() & ~(skinnedKeyBit | translucentKeyBit)) | (skinned ? skinnedKeyBit : 0ull) | (translucent ? translucentKeyBit : 0ull);
		};
	// 정점이 프레임마다 바뀔 수 있는 메시(동적 메시, 스플라인 변형 메시)는 형상 값을 함께 기록한다. 값이 바뀐 프레임은 이전 월드 행렬로
	// 이동량을 구할 수 없으므로 FindMoved가 돌려주지 않는다(정점이 매 프레임 바뀌는 메시는 늘 제외). 정점을 GeometryVersion을
	// 올리지 않고 바꾸는 메시는 알 수 없으므로 Mesh::SetStreamBuffer 같은 공개 API로만 바꿔야 한다.
	const auto getMotionStamp = [](const StaticDrawCommand& command)
		{
			uint64 stamp = command.motionStamp;
			if (command.mesh && (command.ownedMesh || command.mesh->IsDynamic()))
				stamp = CombineMotionStamp(stamp, MakeMotionStamp(command.mesh, command.mesh->GetGeometryVersion()));
			return stamp;
		};
	// 반투명 단계는 불투명 단계가 이미 기록한 이력(같은 프레임)을 읽기만 한다.
	if (!info.translucentPhase)
	{
		history.Begin();
		const auto record = [&](const vector<StaticDrawCommand>& statics, const vector<SkinnedDrawCommand>& skinneds, bool translucent)
			{
				for (const auto& command : statics)
				{
					if (command.objectId.IsValid())
						history.Record(motionKey(command.objectId, false, translucent), command.worldMatrix, nullptr, getMotionStamp(command));
				}
				for (const auto& command : skinneds)
				{
					if (command.objectId.IsValid()) history.Record(motionKey(command.objectId, true, translucent), command.worldMatrix, command.boneMatrices);
				}
			};
		record(staticCommands, skinnedCommands, false);
		if (info.transparentPass != INVALID_PASS_ID)
			record(findStatic(info.transparentPass), findSkinned(info.transparentPass), true);
		history.End();
	}

	const auto isReady = [](const Shader* shader) { return shader && shader->GetRHIShader(); };
	RHISampler* sampler = SamplerManager::Get().GetDefaultSampler();
	if (!info.draw || !info.position || !sampler || !isReady(info.pixelShader))
		return EResult::Success;

	RHIPipelineDesc desc;
	if (IsFailure(PreparePassPipelineDesc(renderPass, desc))) return EResult::Fail;
	desc.pipelineType = EPipelineType::Graphics;
	desc.pixelShader = info.pixelShader->GetRHIShader();
	desc.cullMode = ECullMode::None;
	// 반투명 단계는 G-Buffer 위치 대신 반투명 패스의 깊이로 불투명 물체에 가려진 곳을 거른다. 깊이는 쓰지 않는다.
	desc.depthStencilState.depthTestEnable = info.translucentPhase && desc.depthStencilAttachmentFormat != ETextureFormat::UNKNOWN;
	desc.depthStencilState.depthWriteEnable = false;
	desc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;

	// motionVector.hlsli의 MotionConstants (b1, space3)
	struct MotionConstants
	{
		mat4 jitteredViewProjection;
		mat4 viewProjection;
		mat4 previousViewProjection;
		vec4 options; // x: 1이면 G-Buffer 위치 비교를 건너뛴다(반투명 단계)
	};
	const MotionConstants constants{ info.jitteredViewProjection, info.viewProjection, info.previousViewProjection,
		vec4(info.translucentPhase ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f) };

	RHIPipeline* lastPipeline = nullptr;
	const auto bindPipeline = [&](Shader* vertexShader, const Mesh& mesh, size_t layoutCount)
		{
			const auto& layouts = mesh.GetInputLayoutDescs();
			if (layouts.size() < layoutCount) return false;
			desc.vertexShader = vertexShader->GetRHIShader();
			desc.inputLayouts.assign(layouts.begin(), layouts.begin() + layoutCount);
			RHIPipeline* pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
			if (!pipeline) return false;
			if (pipeline == lastPipeline) return true;
			if (IsFailure(m_RHI->BindPipeline(pipeline)) || IsFailure(m_RHI->BindConstantBuffer(&constants, sizeof(constants), 3)) ||
				IsFailure(m_RHI->BindTextureSampler(info.position, sampler, MAX_MATERIAL_TEXTURE_SLOTS + 4)))
				return false;
			lastPipeline = pipeline;
			return true;
		};
	const auto draw = [&](Mesh& mesh, uint32 instanceCount)
		{
			return mesh.GetIndexBuffer() ? m_RHI->DrawIndexedInstanced(mesh.GetIndexCount(), instanceCount) : m_RHI->DrawInstanced(mesh.GetVertexCount(), instanceCount);
		};

	// 인스턴스 링 버퍼는 다른 패스와 함께 쓰므로 한도를 두고, 넘친 물체는 카메라 이동만 반영한다.
	// 정적 인스턴스(스플라인 배치 인스턴스 포함) 16384개, 스킨드 128개, 지형 16개까지 그린다.
	constexpr uint32 maxStaticInstances = MaxMotionStaticInstances;
	constexpr uint32 maxSkinnedDraws = MaxMotionSkinnedDraws;
	constexpr size_t maxBatch = 1024u;

	if (isReady(info.staticVertexShader))
	{
		struct MotionInstance
		{
			mat4 world;
			mat4 previousWorld;
		};
		vector<MotionInstance> batch;
		Mesh* batchMesh = nullptr;
		uint32 drawnInstances = 0;
		const auto flush = [&]()
			{
				if (batch.empty()) return true;
				const uint32 count = static_cast<uint32>(batch.size());
				const bool drawn = bindPipeline(info.staticVertexShader, *batchMesh, 1u) && IsSuccess(batchMesh->Bind(0)) &&
					IsSuccess(m_RHI->BindInstanceBuffer(batch.data(), count, sizeof(MotionInstance))) && IsSuccess(draw(*batchMesh, count));
				drawnInstances += count;
				batch.clear();
				return drawn;
			};

		const Frustum frustum = FrustumCuller::ExtractFrustum(info.jitteredViewProjection);
		for (const auto& command : staticCommands)
		{
			if (!command.mesh || command.heightfield || !command.objectId.IsValid()) continue;
			const auto* previous = history.FindMoved(motionKey(command.objectId, false, info.translucentPhase));
			if (!previous || command.mesh->IsSkinned() || command.mesh->GetTopology() != ETopology::TriangleList) continue;
			if (command.worldBounds && !FrustumCuller::TestBoundingBox(frustum, *command.worldBounds)) continue;
			if (drawnInstances + batch.size() >= maxStaticInstances) break;

			if (command.mesh != batchMesh || batch.size() >= maxBatch)
			{
				if (!flush()) return EResult::Fail;
				batchMesh = command.mesh;
			}
			batch.push_back({ command.worldMatrix, previous->World });
		}
		if (!flush()) return EResult::Fail;
	}

	// 지형. 높이맵으로 정점을 옮기므로 별도 정점 셰이더로 그리며, 높이 배열이 아니라 월드 행렬만 움직인 경우를 다룬다.
	// 높이맵이 바뀐 프레임은 지형이 제출되지 않거나 형상 값이 달라 FindMoved에서 빠진다.
	if (!info.translucentPhase && isReady(info.terrainVertexShader))
	{
		constexpr uint32 maxTerrainDraws = MaxMotionTerrainDraws;
		struct TerrainMotionObject
		{
			mat4 world;
			mat4 previousWorld;
			vec4 heightfieldData; // x 최대 높이, yz 칸 간격 (terrainVS의 HeightfieldData와 같다)
		};
		uint32 drawCount = 0;
		for (const auto& command : staticCommands)
		{
			if (!command.mesh || !command.heightfield || !command.objectId.IsValid()) continue;
			const auto* previous = history.FindMoved(command.objectId.GetKey() & ~skinnedKeyBit);
			const auto& heightfield = *command.heightfield;
			if (!previous || !heightfield.heightmap || command.mesh->GetTopology() != ETopology::TriangleList) continue;
			if (drawCount >= maxTerrainDraws) break;

			if (!bindPipeline(info.terrainVertexShader, *command.mesh, 1u)) continue;
			const TerrainMotionObject object{ command.worldMatrix, previous->World, vec4(heightfield.maxHeight, heightfield.cellSpacing.x, heightfield.cellSpacing.y, 0.0f) };
			// 높이맵은 지형 G-Buffer 셰이더와 같은 슬롯(t8, space3)에 묶는다.
			if (IsFailure(m_RHI->BindTexture(heightfield.heightmap.get(), TerrainHeightmapSlot)) ||
				IsFailure(m_RHI->BindConstantBuffer(&object, sizeof(object), 1)) || IsFailure(command.mesh->Bind(0)) ||
				IsFailure(command.mesh->GetIndexBuffer() ? m_RHI->DrawIndexed(command.mesh->GetIndexCount()) : m_RHI->Draw(command.mesh->GetVertexCount())))
				return EResult::Fail;
			++drawCount;
		}
	}

	if (isReady(info.skinnedVertexShader))
	{
		constexpr size_t boneCount = 256u; // motionVectorSkinningVS의 BONE_COUNT
		struct MotionObject
		{
			mat4 world;
			mat4 previousWorld;
		};
		m_MotionPassScratchBones.resize(boneCount * 2u, mat4(1.0f));
		auto& bones = m_MotionPassScratchBones;
		const auto copyBones = [&](const vector<mat4>* source, size_t offset)
			{
				const size_t count = source ? std::min(source->size(), boneCount) : 0u;
				if (count > 0u) std::copy_n(source->begin(), count, bones.begin() + offset);
				std::fill(bones.begin() + offset + count, bones.begin() + offset + boneCount, mat4(1.0f));
			};

		uint32 drawCount = 0;
		for (const auto& command : skinnedCommands)
		{
			if (!command.mesh || !command.objectId.IsValid()) continue;
			const auto* previous = history.FindMoved(motionKey(command.objectId, true, info.translucentPhase));
			if (!previous || !command.mesh->IsSkinned() || command.mesh->GetTopology() != ETopology::TriangleList) continue;
			if (drawCount >= maxSkinnedDraws) break;

			if (!bindPipeline(info.skinnedVertexShader, *command.mesh, 3u)) continue;
			copyBones(command.boneMatrices, 0u);
			copyBones(&previous->Bones, boneCount);
			const MotionObject object{ command.worldMatrix, previous->World };
			if (IsFailure(m_RHI->BindConstantBuffer(&object, sizeof(object), 1)) || IsFailure(command.mesh->Bind(0)) ||
				IsFailure(m_RHI->BindInstanceBuffer(bones.data(), static_cast<uint32>(bones.size()), sizeof(mat4))) || IsFailure(draw(*command.mesh, 1u)))
				return EResult::Fail;
			++drawCount;
		}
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
#pragma endregion

#pragma region Queue Management
void Renderer::SubmitCustomCommand(const CustomRenderCommand& command, RenderPassID passID)
{
	m_CustomRenderQueues[passID].push_back(command);
}

void Renderer::ClearRenderQueue(RenderPassID passID)
{
	auto customIt = m_CustomRenderQueues.find(passID);
	if (customIt != m_CustomRenderQueues.end())
	{
		customIt->second.clear();
		m_CustomRenderQueues.erase(customIt);
	}
	m_StaticDrawCommands.erase(passID);
	m_FoliageDrawCommands.erase(passID);
	m_SkinnedDrawCommands.erase(passID);
	m_SpriteDrawCommands.erase(passID);
	m_GpuParticleDrawCommands.erase(passID);
	m_DynamicGeometryDrawCommands.erase(passID);
	m_UIImageDrawCommands.erase(passID);
	m_ViewportJobsPerPass.erase(passID);
}

void Renderer::ClearAllRenderQueues()
{
	for (auto& pair : m_CustomRenderQueues)
	{
		pair.second.clear();
	}
	m_CustomRenderQueues.clear();
	m_StaticDrawCommands.clear();
	m_FoliageDrawCommands.clear();
	m_SkinnedDrawCommands.clear();
	m_SpriteDrawCommands.clear();
	m_GpuParticleDrawCommands.clear();
	m_DynamicGeometryDrawCommands.clear();
	m_UIImageDrawCommands.clear();
	m_ViewportJobsPerPass.clear();
	m_ViewportCameras.clear();
	if (RaytracingSceneManager::IsCreated())
		RaytracingSceneManager::Get().ClearRequests();
}

void Renderer::ForgetRenderPass(RenderPassID passID)
{
	ClearRenderQueue(passID);
	UnregisterViewportCamera(passID);
	m_RenderPassDelegates.erase(passID);
}

//Entity Submit
void Renderer::SubmitFoliage(const FoliageDrawBatch& batch, RenderPassID passID)
{
	m_FoliageDrawCommands[passID].push_back(batch);
}

void Renderer::SubmitStatic(const StaticDrawCommand& command, RenderPassID passID)
{
	auto& submitted = m_StaticDrawCommands[passID].emplace_back(command);
	submitted.mirrored = submitted.foliageData != -4.0f && IsMirroredTransform(submitted.worldMatrix);
}
void Renderer::SubmitSkinned(const SkinnedDrawCommand& command, RenderPassID passID)
{
	m_SkinnedDrawCommands[passID].push_back(command);
}
void Renderer::SubmitSprite(const SpriteDrawCommand& command, RenderPassID passID)
{
	m_SpriteDrawCommands[passID].push_back(command);
}
void Renderer::SubmitGpuParticleUpdate(GpuParticleUpdateCommand command)
{
	if (!command.state || command.count == 0) return;
	// 적분은 단계마다 쌓이므로 합치지 않는다(미리보기는 한 프레임에 같은 버퍼를 여러 단계 보낸다). 제출 순서대로 실행한다.
	m_GpuParticleUpdates.push_back(std::move(command));
}
void Renderer::SetParticleCollisionView(const Scene* scene, const CameraBuffer& camera, const wstring& diffuse, const wstring& normal, const wstring& position)
{
	// shortcut: 장면마다 처음 등록한 뷰포트 하나만 쓴다(같은 장면을 두 뷰포트가 그리면 먼저 제출한 쪽). 뷰포트별 충돌이 필요하면 이미터 명령을 뷰포트마다 나눈다.
	if (!scene || std::any_of(m_PendingParticleCollisionViews.begin(), m_PendingParticleCollisionViews.end(), [scene](const ParticleCollisionView& v) { return v.scene == scene; })) return;
	m_PendingParticleCollisionViews.push_back({ scene, diffuse, normal, position, camera.viewProjMatrix, camera.cameraPosition });
}
void Renderer::SubmitGpuParticles(GpuParticleDrawCommand command, RenderPassID passID)
{
	m_GpuParticleDrawCommands[passID].push_back(std::move(command));
}
bool Renderer::SupportsGpuParticles() const
{
	// 버퍼를 인스턴스 SRV로 바로 묶는 경로(BindInstanceBuffer(RHIBuffer*))와 Compute는 DX12만 구현되어 있다.
	return m_RHI && m_RHIType == ERHIType::DirectX12 && m_RHI->GetCapabilities().SupportsCompute && !m_GpuParticlesFailed;
}

void Renderer::DispatchGpuParticleUpdates()
{
	if (m_GpuParticleUpdates.empty() || !m_RHI || m_GpuParticlesFailed) return;
	if (!m_GpuParticleSpawnPipeline)
	{
		Shader* shader = ResourceManager::Get().GetResourceHandle<Shader>(L"Resources/Shader/GpuParticleSpawnCS").Get();
		RHIPipelineDesc desc{};
		desc.pipelineType = EPipelineType::Compute;
		desc.computeShader = shader ? shader->GetRHIShader() : nullptr;
		m_GpuParticleSpawnPipeline = desc.computeShader ? m_RHI->CreatePipeline(desc) : nullptr;
		uint32 empty[4] = {};
		m_GpuParticleEmptySurface = m_RHI->CreateBuffer(empty, sizeof(empty), sizeof(uint32), ERHIBufferType::Structured);
		if (!m_GpuParticleSpawnPipeline || !m_GpuParticleEmptySurface)
		{
			// 오류 로그가 매 프레임 쌓이지 않게 한 번만 시도한다. SupportsGpuParticles가 false가 되어 이후 이미터는 CPU로 돈다.
			ENGINE_LOG_ERROR("GPU particle spawn compute shader is not loaded; GPU particles fall back to the CPU.");
			m_GpuParticlesFailed = true;
			m_GpuParticleUpdates.clear();
			return;
		}
	}

	constexpr uint32 GroupSize = 64u; // gpuParticleSpawnCS.hlsl의 numthreads와 같아야 한다
	m_RHI->BeginPassMetrics(L"GpuParticleSpawn");
	for (auto& update : m_GpuParticleUpdates)
	{
		if (update.constants.size() < sizeof(GpuParticleSpawnConstants)) continue;
		auto* constants = reinterpret_cast<GpuParticleSpawnConstants*>(update.constants.data());
		if (update.reset) constants->control.x |= GpuParticleSpawnReset;
		RHITexture* noise = update.noise ? update.noise->GetRHITexture() : nullptr;
		RHITexture* albedo = update.albedo ? update.albedo->GetRHITexture() : nullptr;
		if (noise) constants->control.x |= GpuParticleSpawnNoise;
		if (albedo) constants->control.x |= GpuParticleSpawnAlbedo;
		// 화면 깊이 충돌: 같은 장면을 그린 지난 프레임 G-Buffer(t0·t1·t4, space3, 조명 패스와 같은 자리)와 그 카메라. 없으면 이번 단계는 충돌 없이 움직인다.
		RHITexture* sceneTextures[3] = {};
		if (constants->control.x & GpuParticleSpawnSceneDepth)
		{
			const auto view = std::find_if(m_ParticleCollisionViews.begin(), m_ParticleCollisionViews.end(), [&update](const ParticleCollisionView& v) { return v.scene == update.scene; });
			if (view != m_ParticleCollisionViews.end())
			{
				auto& targets = RenderTargetManager::Get();
				const wstring* names[3] = { &view->diffuse, &view->normal, &view->position };
				for (uint32 t = 0; t < 3; ++t)
					if (const auto* target = targets.GetRenderTarget(*names[t])) sceneTextures[t] = target->GetTexture();
				constants->collisionViewProj = view->viewProj;
				constants->collisionCamera = vec4(view->cameraPosition, constants->collisionCamera.w);
			}
			if (!sceneTextures[0] || !sceneTextures[1] || !sceneTextures[2]) constants->control.x &= ~GpuParticleSpawnSceneDepth;
		}

		// t6, space3 = 표면 표, u0 = 입자 칸, t0·t1, space1 = 노이즈·알베도(Load로 읽어 샘플러가 필요 없다), b0, space3 = 상수 + 뼈
		EResult status = m_RHI->BindPipeline(m_GpuParticleSpawnPipeline);
		if (IsSuccess(status)) status = m_RHI->BindStorageBuffer(update.surface ? update.surface.get() : m_GpuParticleEmptySurface, 0);
		if (IsSuccess(status)) status = m_RHI->BindTexture(noise, 0);
		if (IsSuccess(status)) status = m_RHI->BindTexture(albedo, 1);
		if (IsSuccess(status)) status = m_RHI->BindTexture(sceneTextures[0], MAX_MATERIAL_TEXTURE_SLOTS + 0);
		if (IsSuccess(status)) status = m_RHI->BindTexture(sceneTextures[1], MAX_MATERIAL_TEXTURE_SLOTS + 1);
		if (IsSuccess(status)) status = m_RHI->BindTexture(sceneTextures[2], MAX_MATERIAL_TEXTURE_SLOTS + 4);
		if (IsSuccess(status)) status = m_RHI->BindComputeStorageBuffer(update.state.get(), 0);
		if (IsSuccess(status)) status = m_RHI->BindConstantBuffer(update.constants.data(), static_cast<uint32>(update.constants.size()), 2);
		if (IsSuccess(status)) status = m_RHI->Dispatch((update.count + GroupSize - 1u) / GroupSize, 1, 1);
		// 같은 버퍼의 다음 단계가 이번 쓰기를 읽어야 한다
		if (IsSuccess(status)) status = m_RHI->ResourceBarrierUAV(update.state.get());
		if (IsFailure(status)) ENGINE_LOG_ERROR("GPU particle spawn dispatch failed ({} particles).", update.count);
	}
	// 읽기 전환은 버퍼마다 마지막 단계 뒤 한 번만 한다(전환 뒤에는 이번 프레임에 다시 쓸 수 없다).
	for (size_t i = 0; i < m_GpuParticleUpdates.size(); ++i)
	{
		RHIBuffer* state = m_GpuParticleUpdates[i].state.get();
		const bool later = std::any_of(m_GpuParticleUpdates.begin() + i + 1, m_GpuParticleUpdates.end(), [state](const GpuParticleUpdateCommand& u) { return u.state.get() == state; });
		if (!later) m_RHI->TransitionStorageBufferToShaderRead(state);
	}
	m_RHI->EndPassMetrics();

	// 후속 그래픽스 드로우가 파이프라인을 다시 묶고, 이 Compute의 입력이 다음 SRV 테이블에 남지 않게 한다.
	m_RHI->InvalidatePipelineBinding(m_GpuParticleSpawnPipeline);
	m_RHI->BindStorageBuffer(nullptr, 0);
	m_RHI->BindTexture(nullptr, 0);
	m_RHI->BindTexture(nullptr, 1);
	m_RHI->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
	m_RHI->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1);
	m_RHI->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 4);
}
void Renderer::SubmitDynamicGeometry(DynamicGeometryDrawCommand command, RenderPassID passID)
{
	m_DynamicGeometryDrawCommands[passID].push_back(std::move(command));
}
void Renderer::SubmitUIImage(const UIImageDrawCommand& command, RenderPassID passID)
{
	m_UIImageDrawCommands[passID].push_back(command);
}
const vector<StaticDrawCommand>& Renderer::GetStaticDrawCommands(RenderPassID passID) const
{
	static const vector<StaticDrawCommand> none;
	const auto it = m_StaticDrawCommands.find(passID);
	return it != m_StaticDrawCommands.end() ? it->second : none;
}
bool Renderer::HasDrawCommands(RenderPassID passID) const
{
	const auto nonEmpty = [passID](const auto& table)
		{
			const auto it = table.find(passID);
			return it != table.end() && !it->second.empty();
		};
	return nonEmpty(m_StaticDrawCommands) || nonEmpty(m_FoliageDrawCommands) || nonEmpty(m_SkinnedDrawCommands) ||
		nonEmpty(m_SpriteDrawCommands) || nonEmpty(m_GpuParticleDrawCommands) || nonEmpty(m_UIImageDrawCommands) ||
		nonEmpty(m_DynamicGeometryDrawCommands);
}
#pragma endregion

#pragma region Viewport Camera Management

void Renderer::RegisterViewportCamera(const CameraBuffer& cameraBuffer, RenderPass* renderPass, bool acceptsSceneSubmissions, RenderPassID viewID)
{
	if (!renderPass) return;
	ViewportCameraInfo viewport{ cameraBuffer, true, renderPass };
	viewport.acceptsSceneSubmissions = acceptsSceneSubmissions;
	if (viewID == INVALID_PASS_ID && renderPass->GetPassType() == ERenderPassType::Geometry)
		viewID = renderPass->GetID();
	viewport.viewID = viewID;
	viewport.lodCamera = cameraBuffer;
	viewport.hasLODCamera = true;
	m_ViewportCameras.push_back(viewport);
}

void Renderer::RegisterShadowPassForView(RenderPass* renderPass, const CameraBuffer& viewCamera, RenderPassID viewID)
{
	if (!renderPass) return;
	ViewportCameraInfo viewport{ {}, false, renderPass };
	viewport.viewID = viewID;
	viewport.lodCamera = viewCamera;
	viewport.hasLODCamera = true;
	m_ViewportCameras.push_back(viewport);
}

void Renderer::RegisterViewportCamera(RenderPass* renderPass)
{
	if (!renderPass) return;
	m_ViewportCameras.push_back({ {}, false, renderPass });
}

void Renderer::RegisterUIPass(RenderPass* uiPass, const CameraBuffer& viewCamera)
{
	if (!uiPass) return;
	ViewportCameraInfo viewport{ {}, false, uiPass };
	viewport.uiViewCamera = viewCamera;
	viewport.hasUIViewCamera = true;
	m_ViewportCameras.push_back(viewport);
}

void Renderer::RegisterUICanvas(Scene* scene, entt::entity canvas, RenderPass* renderPass)
{
	if (renderPass) m_ViewportCameras.push_back({ {}, false, renderPass, scene, canvas, true });
}

void Renderer::UnregisterViewportCamera(RenderPassID passID)
{
	m_ViewportCameras.erase(std::remove_if(m_ViewportCameras.begin(), m_ViewportCameras.end(),
		[passID](const ViewportCameraInfo& info) { return info.renderPass->GetID() == passID; }), m_ViewportCameras.end());
}
vector<ViewportCameraInfo> Renderer::CollectGeometryViewportCameras() const
{
	vector<ViewportCameraInfo> targets;
	for (const auto& viewport : m_ViewportCameras)
	{
		auto* pass = viewport.renderPass;
		if (!pass || !viewport.hasCamera || !viewport.acceptsSceneSubmissions || pass->GetPassType() != ERenderPassType::Geometry) continue;

		if (std::ranges::find(targets, pass, &ViewportCameraInfo::renderPass) == targets.end())
			targets.push_back(viewport);
	}

	return targets;
}
#pragma endregion

#pragma region Binding
EResult Renderer::PreparePassPipelineDesc(RenderPass* renderPass, RHIPipelineDesc& desc)
{
	if (!renderPass)
		return EResult::InvalidArgument;

	desc = RHIPipelineDesc{};
	desc.colorAttachmentCount = renderPass->GetRenderTargetCount();

	if (desc.colorAttachmentCount > MAX_RENDER_TARGET_COUNT)
		return EResult::InvalidArgument;

	auto& rtManager = RenderTargetManager::Get();

	for (uint32 i = 0; i < desc.colorAttachmentCount; ++i)
	{
		RenderTarget* rt = rtManager.GetRenderTarget(renderPass->GetRenderTargetName(i));
		if (!rt)
			return EResult::InvalidArgument;

		desc.colorAttachmentFormats[i] = rt->GetFormat();
	}

	const wstring& depthStencilName = renderPass->GetDepthStencilName();

	// [수정] 렌더 타깃이 없고 Depth도 없는 백버퍼(스왑체인) 전용 패스인 경우 백버퍼 RTV 1개 설정
	if (desc.colorAttachmentCount == 0 && depthStencilName.empty())
	{
		desc.colorAttachmentCount = 1;
		desc.colorAttachmentFormats[0] = ETextureFormat::R8G8B8A8_UNORM;
	}

	desc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;

	if (!depthStencilName.empty())
	{
		RenderTarget* ds = rtManager.GetRenderTarget(depthStencilName);
		if (!ds)
			return EResult::InvalidArgument;

		desc.depthStencilAttachmentFormat = ds->GetFormat();
	}

	return EResult::Success;
}

EResult Renderer::PrepareMeshPipelineDesc(Mesh* mesh, MaterialInterface* material, ERenderPassType passType, RHIPipelineDesc& desc, bool mirrored, bool isTerrainGrid)
{
	if (!m_RHI || !material) return EResult::InvalidArgument;
	Shader* vs = ResolveVertexShader(mesh, material, passType);
	Shader* ps = material->GetPixelShader(passType);

	// 지형 머티리얼을 프리뷰 구체/평면 등 일반 메시로 그릴 때는 지형 높이맵 변위 VS 대신 일반 GBuffer/Shadow VS를 쓴다.
	// 데칼·후처리 머티리얼은 데칼 패스·후처리 스택만 그린다. 메시에 붙으면 그 배치를 건너뛴다.
	if (material->GetDomain() == EMaterialDomain::Decal || material->GetDomain() == EMaterialDomain::PostProcess)
		return EResult::Fail;
	if (!isTerrainGrid && material->GetDomain() == EMaterialDomain::Terrain)
	{
		EnsureDefaultShaders();
		const bool isSkinned = mesh && mesh->IsSkinned();
		if (passType == ERenderPassType::Shadow)
			vs = isSkinned ? m_DefaultShadowDepthSkinningVS.Get() : m_DefaultShadowDepthVS.Get();
		else
			vs = isSkinned ? m_DefaultGBufferSkinningVS.Get() : m_DefaultGBufferVS.Get();
	}

	// 타 패스(Shadow 등)에 머티리얼 전용 오버라이드가 없어 nullptr를 반환한 경우, 렌더러 기본 섀도우 셰이더로 안전 폴백
	if (passType == ERenderPassType::Shadow && (!vs || !ps))
	{
		EnsureDefaultShaders();
		const bool isSkinned = mesh && mesh->IsSkinned();
		if (!vs) vs = isSkinned ? m_DefaultShadowDepthSkinningVS.Get() : m_DefaultShadowDepthVS.Get();
		if (!ps) ps = m_DefaultShadowDepthPS.Get();
	}
	if (passType == ERenderPassType::Shadow && UsesMaskedShadow(mesh, material))
	{
		vs = mesh->IsSkinned() ? m_MaskedShadowDepthSkinningVS.Get() : m_MaskedShadowDepthVS.Get();
		// 투과율 패스는 같은 알파 식으로 깊이 대신 투과율을 색 타깃에 쓴다.
		ps = m_ShadowTransmittanceDraw ? m_ShadowTransmittancePS.Get() : m_MaskedShadowDepthPS.Get();
	}
	else if (m_ShadowTransmittanceDraw)
	{
		// 알파 식을 알 수 없는 재질은 투과율을 만들 수 없으므로 그리지 않는다.
		return EResult::InvalidArgument;
	}

	if (!vs || !ps || !vs->GetRHIShader() || !ps->GetRHIShader()) return EResult::InvalidArgument;
	if (vs->GetShaderType() != EShaderType::Vertex || ps->GetShaderType() != EShaderType::Fragment)
	{
		static std::unordered_set<std::string> s_LoggedTypeMismatches;
		const std::string errKey = fmt::format("{}_{}", vs ? Engine::Unicode::WideToUtf8(vs->GetKey()) : "null", ps ? Engine::Unicode::WideToUtf8(ps->GetKey()) : "null");
		if (s_LoggedTypeMismatches.insert(errKey).second)
		{
			BAM_LOG(Error, "Renderer", "PrepareMeshPipelineDesc",
				"Shader stage type mismatch! VS '{}' (type={}) must be Vertex, PS '{}' (type={}) must be Fragment. Skipping pipeline creation.",
				vs ? Engine::Unicode::WideToUtf8(vs->GetKey()) : "null", static_cast<int>(vs ? vs->GetShaderType() : EShaderType::Unknown),
				ps ? Engine::Unicode::WideToUtf8(ps->GetKey()) : "null", static_cast<int>(ps ? ps->GetShaderType() : EShaderType::Unknown));
		}
		return EResult::InvalidArgument;
	}

	// ── VS와 PS의 시그니처 링키지(호환성) 검증 및 자동 보정 ──
	const bool isGBufferPS = ps->IsGBufferPS();
	const bool isGBufferVS = vs->IsGBufferVS();

	// GBuffer 픽셀 셰이더인데 정점 셰이더가 GBuffer용(WorldPos, PickingId 출력)이 아닌 경우 (예: DefaultVS)
	if (isGBufferPS && !isGBufferVS)
	{
		EnsureDefaultShaders();
		const bool isSkinned = mesh && mesh->IsSkinned();
		Shader* fallbackVS = isSkinned ? m_DefaultGBufferSkinningVS.Get() : m_DefaultGBufferVS.Get();
		if (fallbackVS && fallbackVS->GetRHIShader())
		{
			static std::unordered_set<std::string> s_LoggedFixes;
			const std::string vsKeyStr = ToLowerStr(Engine::Unicode::WideToUtf8(vs->GetKey()));
			const std::string psKeyStr = ToLowerStr(Engine::Unicode::WideToUtf8(ps->GetKey()));
			if (s_LoggedFixes.insert(vsKeyStr + "->" + psKeyStr).second)
			{
				BAM_LOG(Warn, "Renderer", "PrepareMeshPipelineDesc",
					"Incompatible shader pair: VS '{}' lacks required outputs for GBuffer PS '{}'. Automatically substituting with GBufferVS.",
					Engine::Unicode::WideToUtf8(vs->GetKey()), Engine::Unicode::WideToUtf8(ps->GetKey()));
			}
			vs = fallbackVS;
		}
		else
		{
			return EResult::InvalidArgument;
		}
	}
	// 포워드/레거시 픽셀 셰이더(DefaultPS)인데 정점 셰이더가 GBufferVS인 경우 (BINORMAL 부재 등)
	else if (!isGBufferPS && isGBufferVS && ps->IsDefaultPS())
	{
		EnsureDefaultShaders();
		Shader* fallbackVS = m_DefaultVS.Get();
		if (fallbackVS && fallbackVS->GetRHIShader())
		{
			vs = fallbackVS;
		}
		else
		{
			return EResult::InvalidArgument;
		}
	}
	desc.pipelineType = EPipelineType::Graphics;
	desc.topology = mesh ? mesh->GetTopology() : ETopology::TriangleList;
	if (mesh)
	{
		const auto& inputLayouts = mesh->GetInputLayoutDescs();
		const bool isSkinningVS = vs->IsSkinningShader();
		const bool hasSkinLayout = (inputLayouts.size() > 2);
		if (isSkinningVS && !hasSkinLayout) return EResult::InvalidArgument;
		// 정적 VS인데 스킨드 레이아웃이 온 경우, 셰이더가 요구하지 않는 슬롯 2(SkinData)를 제외하고 안전하게 정적 레이아웃만 전달
		if (!isSkinningVS && hasSkinLayout)
		{
			desc.inputLayouts.assign(inputLayouts.begin(), inputLayouts.begin() + 2);
		}
		else
		{
			if (desc.inputLayouts != inputLayouts) desc.inputLayouts = inputLayouts;
		}
	}
	else
	{
		desc.inputLayouts.clear();
	}
	desc.vertexShader = vs->GetRHIShader();
	desc.pixelShader = ps->GetRHIShader();
	desc.frontFace = ResolveFrontFace(material->GetFrontFace(), mirrored);
	desc.cullMode = material->GetCullMode();
	desc.fillMode = material->GetFillMode();
	desc.blendState = material->GetBlendState();
	const bool hasDepthStencil = desc.depthStencilAttachmentFormat != ETextureFormat::UNKNOWN;
	if (passType == ERenderPassType::Distortion)
	{
		// 디스토션 V2 오프셋 버퍼는 반투명 메시·파티클·트레일이 Additive(One/One)로 누적하며 깊이 테스트 LessEqual, 깊이 쓰기 Off를 보장한다.
		desc.blendState = BlendState(EBlendMode::Distortion);
		desc.depthStencilState.depthTestEnable = hasDepthStencil;
		desc.depthStencilState.depthWriteEnable = false;
		desc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
	}
	else
	{
		desc.depthStencilState.depthTestEnable = hasDepthStencil && material->GetDepthMode() != EDepthMode::None;
		desc.depthStencilState.depthWriteEnable = hasDepthStencil && material->GetDepthMode() == EDepthMode::ReadWrite;
		desc.depthStencilState.depthCompareOp = material->GetDepthCompareOp();
		// 반투명 재질은 깊이를 읽기만 하지만 섀도맵에는 디더링으로 남은 픽셀의 깊이를 써야 한다.
		if (passType == ERenderPassType::Shadow && IsDitheredShadowBlendMode(material->GetBlendMode()))
		{
			desc.depthStencilState.depthTestEnable = hasDepthStencil;
			desc.depthStencilState.depthWriteEnable = hasDepthStencil;
			desc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
		}
	}
	// 반투명 투과율 섀도맵: rgb는 곱셈(dst × 투과율), a는 가장 앞 반투명 깊이(최솟값). 불투명 섀도맵 깊이는 읽기만 한다.
	// 양면을 모두 그리지 않도록 컬링은 끈다(한 겹짜리 판도 빛 방향과 무관하게 한 번만 쌓인다).
	if (m_ShadowTransmittanceDraw)
	{
		BlendState transmittance;
		transmittance.enable = true;
		transmittance.srcColor = EBlendFactor::Zero;
		transmittance.dstColor = EBlendFactor::SrcColor;
		transmittance.colorBlendOp = EBlendOp::Add;
		transmittance.srcAlpha = EBlendFactor::One;
		transmittance.dstAlpha = EBlendFactor::One;
		transmittance.alphaBlendOp = EBlendOp::Min;
		transmittance.colorWriteMask = EColorChannel::RGBA;
		desc.blendState = transmittance;
		desc.cullMode = ECullMode::None;
		desc.depthStencilState.depthTestEnable = hasDepthStencil;
		desc.depthStencilState.depthWriteEnable = false;
		desc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
	}
	// 순서 무관 투명: 색×알파와 알파를 더한다(가중 평균). 합성 패스가 평균 색과 덮는 정도로 바꿔 장면에 섞는다.
	if (m_OrderIndependentDraw)
	{
		BlendState accumulate;
		accumulate.enable = true;
		accumulate.srcColor = EBlendFactor::SrcAlpha;
		accumulate.dstColor = EBlendFactor::One;
		accumulate.colorBlendOp = EBlendOp::Add;
		accumulate.srcAlpha = EBlendFactor::One;
		accumulate.dstAlpha = EBlendFactor::One;
		accumulate.alphaBlendOp = EBlendOp::Add;
		accumulate.colorWriteMask = EColorChannel::RGBA;
		desc.blendState = accumulate;
		desc.depthStencilState.depthWriteEnable = false;
	}
	return EResult::Success;
}

EResult Renderer::BindMeshPipeline(Mesh* mesh, MaterialInterface* material, ERenderPassType passType, RHIPipelineDesc& desc, RHIPipeline** inOutLastPipeline, bool mirrored, bool isTerrainGrid)
{
	const auto result = PrepareMeshPipelineDesc(mesh, material, passType, desc, mirrored, isTerrainGrid);
	if (result != EResult::Success)
	{
		static std::unordered_set<std::string> s_LoggedInvalidMaterials;
		const std::string matKey = material ? Engine::Unicode::WideToUtf8(material->GetKey()) : "null";
		if (s_LoggedInvalidMaterials.insert(matKey).second)
		{
			BAM_LOG(Warn, "Renderer", "BindMeshPipeline", "Failed to prepare pipeline for material: '{}' (Missing VS/PS). Skipping draw call.", matKey);
		}
		return result;
	}
	auto* pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
	if (!pipeline) return EResult::Fail;
	if (inOutLastPipeline && *inOutLastPipeline == pipeline)
		return EResult::Success;
	const EResult bindResult = m_RHI->BindPipeline(pipeline);
	if (IsSuccess(bindResult) && inOutLastPipeline)
		*inOutLastPipeline = pipeline;
	return bindResult;
}

EResult Renderer::ValidateMeshMaterial(Mesh* mesh, MaterialInterface* material, RenderPass* renderPass)
{
	if (!m_RHI || !mesh || !material || !renderPass || !PipelineManager::IsCreated())
		return EResult::InvalidArgument;

	RHIPipelineDesc desc;
	auto result = PreparePassPipelineDesc(renderPass, desc);
	if (result != EResult::Success) return result;

	result = PrepareMeshPipelineDesc(mesh, material, renderPass->GetPassType(), desc);
	if (result != EResult::Success) return result;

	return PipelineManager::Get().GetOrCreatePipeline(desc) ? EResult::Success : EResult::Fail;
}

EResult Renderer::BindMeshPipeline(Mesh* mesh, MaterialInterface* material, RenderPass* renderPass)
{
	if (!m_RHI || !material || !renderPass)
		return EResult::InvalidArgument;

	RHIPipelineDesc desc;
	const auto result = PreparePassPipelineDesc(renderPass, desc);
	if (IsFailure(result)) return result;

	return BindMeshPipeline(mesh, material, renderPass->GetPassType(), desc);
}
#pragma endregion

#pragma region Default Shaders
void Renderer::EnsureDefaultShaders()
{
	if (m_DefaultGBufferVS.IsValid() && m_DefaultGBufferVS.Get()) return;
	auto& rm = ResourceManager::Get();
	auto getOrLoad = [&](const std::wstring& path) -> ResourceHandle<Shader>
		{
			auto handle = rm.GetResourceHandle<Shader>(path);
			if (!handle.IsValid() || !handle.Get())
			{
				auto loaded = rm.LoadFile(path);
				if (loaded.IsValid()) handle = ResourceHandle<Shader>(loaded);
			}
			return handle;
		};
	m_DefaultGBufferVS = getOrLoad(L"Resources/Shader/GBufferVS");
	m_DefaultGBufferSkinningVS = getOrLoad(L"Resources/Shader/GBufferSkinningVS");
	m_DefaultGBufferPS = getOrLoad(L"Resources/Shader/GBufferPS");
	m_DefaultVS = getOrLoad(L"Resources/Shader/DefaultVS");
	m_DefaultShadowDepthVS = getOrLoad(L"Resources/Shader/ShadowDepthVS");
	m_DefaultShadowDepthSkinningVS = getOrLoad(L"Resources/Shader/ShadowDepthSkinningVS");
	m_DefaultShadowDepthPS = getOrLoad(L"Resources/Shader/ShadowDepthPS");

	// 시작 매니페스트와 재질 에셋이 참조하지 않는 셰이더라 바이너리 경로로 직접 등록한다.
	const auto binRoot = PlatformPath::GetEngineResourceRoot() / "Shader" / "bin";
	const auto getOrRegister = [&](const wchar_t* key, const std::wstring& stem, EShaderType type) -> ResourceHandle<Shader>
		{
			auto handle = rm.GetResourceHandle<Shader>(key);
			if (handle.IsValid() && handle.Get()) return handle;
			ShaderDesc desc{};
			desc.Key = key;
			desc.dxilPath = (binRoot / "dxil" / (stem + L".cso")).wstring();
			desc.spirvPath = (binRoot / "spirv" / (stem + L".spv")).wstring();
			desc.wgslPath = (binRoot / "wgsl" / (stem + L".wgsl")).wstring();
			desc.Path = m_RHIType == ERHIType::DirectX12 ? desc.dxilPath :
				(m_RHIType == ERHIType::WebGPU ? desc.wgslPath : desc.spirvPath);
			desc.shaderType = type;
			return rm.LoadResource<Shader>(&desc);
		};
	m_MaskedShadowDepthVS = getOrRegister(L"Resources/Shader/ShadowDepthMaskedVS", L"shadowDepthMaskedVS", EShaderType::Vertex);
	m_MaskedShadowDepthSkinningVS = getOrRegister(L"Resources/Shader/ShadowDepthMaskedSkinningVS", L"shadowDepthMaskedSkinningVS", EShaderType::Vertex);
	m_MaskedShadowDepthPS = getOrRegister(L"Resources/Shader/ShadowDepthMaskedPS", L"shadowDepthMaskedPS", EShaderType::Fragment);
	m_ShadowTransmittancePS = getOrRegister(L"Resources/Shader/ShadowTransmittancePS", L"shadowTransmittancePS", EShaderType::Fragment);
}
bool Renderer::UsesMaskedShadow(Mesh* mesh, MaterialInterface* material)
{
	// Masked는 알파 기준값으로 자르고, 반투명(AlphaBlend·NonPremultiplied)은 같은 셰이더가 알파만큼 디더링으로 버린다.
	const EBlendMode blendMode = material ? material->GetBlendMode() : EBlendMode::Opaque;
	const bool dithered = IsDitheredShadowBlendMode(blendMode);
	if (!mesh || !material || (blendMode != EBlendMode::Masked && !dithered) || !mesh->GetMaterialBuffer())
		return false;
	// 셰이더 그래프 반투명은 알파 식을 알 수 없으므로 그림자를 드리우지 않는다.
	if (dithered && !material->GetShaderGraphPath().empty())
		return false;
	EnsureDefaultShaders();
	const auto matches = [](const Shader* shader, const Shader* defaultShader)
		{
			return shader && defaultShader && (shader == defaultShader || shader->GetKey() == defaultShader->GetKey());
		};
	// 셰이더 그래프처럼 알파 식이 다른 픽셀 셰이더나 전용 그림자 셰이더를 쓰는 재질은 기존 경로를 유지한다.
	// 반투명 재질의 지오메트리 셰이더는 포워드용이라 이 비교에서 뺀다.
	if (!dithered && !matches(material->GetPixelShader(ERenderPassType::Geometry), m_DefaultGBufferPS.Get()))
		return false;
	const Shader* shadowVS = material->GetVertexShader(ERenderPassType::Shadow);
	const Shader* shadowPS = material->GetPixelShader(ERenderPassType::Shadow);
	if (shadowVS && !matches(shadowVS, m_DefaultShadowDepthVS.Get()) && !matches(shadowVS, m_DefaultShadowDepthSkinningVS.Get()))
		return false;
	if (shadowPS && !matches(shadowPS, m_DefaultShadowDepthPS.Get()))
		return false;
	const Shader* maskedVS = mesh->IsSkinned() ? m_MaskedShadowDepthSkinningVS.Get() : m_MaskedShadowDepthVS.Get();
	const Shader* maskedPS = m_MaskedShadowDepthPS.Get();
	return maskedVS && maskedVS->GetRHIShader() && maskedPS && maskedPS->GetRHIShader();
}
bool Renderer::RefractsSceneColor(MaterialInterface* material, ERenderPassType passType)
{
	if (!material)
		return false;
	const Shader* shader = material->GetPixelShader(passType);
	if (!shader)
		return false;
	// shortcut: 셰이더 키 이름으로 판단한다. 셰이더 그래프의 Shader.SceneColor나 사용자 셰이더는 다층 굴절을 받지 못한다(머티리얼 표시가 필요하면 확장).
	static std::unordered_map<const Shader*, bool> s_Cache;
	const auto [found, inserted] = s_Cache.try_emplace(shader, false);
	if (inserted)
	{
		std::wstring key = shader->GetKey();
		std::transform(key.begin(), key.end(), key.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
		for (const wchar_t* suffix : { L"glassps", L"waterps", L"waveps", L"oceanps" })
		{
			const std::wstring_view tail(suffix);
			if (key.size() >= tail.size() && std::wstring_view(key).substr(key.size() - tail.size()) == tail)
				found->second = true;
		}
	}
	return found->second;
}

EResult Renderer::RecopySceneColor(RenderPass* pass)
{
	if (!m_RHI || !pass || !m_PassStateRebind)
		return EResult::Fail;
	auto& rtm = RenderTargetManager::Get();
	auto* srcRT = rtm.GetRenderTarget(pass->GetPrePassCopySource());
	auto* dstRT = rtm.GetRenderTarget(pass->GetPrePassCopyDest());
	if (!srcRT || !dstRT || !srcRT->GetTexture() || !dstRT->GetTexture())
		return EResult::Success;
	if (IsFailure(m_RHI->EndRenderPass()))
		return EResult::Fail;
	m_RHI->CopyTexture(srcRT->GetTexture(), dstRT->GetTexture());
	BuildSceneColorMips(pass);
	if (IsFailure(m_RHI->BeginRenderPass(pass)))
		return EResult::Fail;
	return m_PassStateRebind();
}

void Renderer::BuildSceneColorMips(RenderPass* pass)
{
	if (!m_RHI || !pass || pass->GetPrePassCopyMips().empty() || m_SceneColorMipsFailed || m_RHIType != ERHIType::DirectX12 ||
		!m_RHI->GetCapabilities().SupportsCompute)
		return;
	auto& rtm = RenderTargetManager::Get();
	auto* source = rtm.GetRenderTarget(pass->GetPrePassCopyDest());
	auto* mips = rtm.GetRenderTarget(pass->GetPrePassCopyMips());
	RHITexture* mipTexture = mips ? mips->GetTexture() : nullptr;
	if (!source || !source->GetTexture() || !mipTexture || mipTexture->GetMipLevels() < 4)
		return;
	if (!m_SceneColorMipsPipeline)
	{
		// 시작 매니페스트에 없는 DX12 전용 Compute라 바이너리를 직접 등록한다.
		ShaderDesc shaderDesc{};
		shaderDesc.Key = L"Resources/Shader/SceneColorMipsCS";
		shaderDesc.dxilPath = (PlatformPath::GetEngineResourceRoot() / "Shader" / "bin" / "dxil" / "sceneColorMipsCS.cso").wstring();
		shaderDesc.Path = shaderDesc.dxilPath;
		shaderDesc.shaderType = EShaderType::Compute;
		auto& rm = ResourceManager::Get();
		m_SceneColorMipsCS = rm.GetResourceHandle<Shader>(shaderDesc.Key);
		if (!m_SceneColorMipsCS.Get())
			m_SceneColorMipsCS = rm.LoadResource<Shader>(&shaderDesc);
		RHIPipelineDesc desc{};
		desc.pipelineType = EPipelineType::Compute;
		desc.computeShader = m_SceneColorMipsCS.Get() ? m_SceneColorMipsCS->GetRHIShader() : nullptr;
		m_SceneColorMipsPipeline = desc.computeShader ? m_RHI->CreatePipeline(desc) : nullptr;
		if (!m_SceneColorMipsPipeline)
		{
			// 매 프레임 로그가 쌓이지 않게 한 번만 시도한다. 피라미드가 비면 반투명 PS는 GetDimensions로 보고 원본만 쓴다.
			ENGINE_LOG_ERROR("Scene color mip compute shader is not loaded; rough refraction stays sharp.");
			m_SceneColorMipsFailed = true;
			return;
		}
	}

	// sceneColorMipsCS: 그룹 하나가 밉 0의 16×16을 맡는다.
	const uint32 width = mipTexture->GetWidth();
	const uint32 height = mipTexture->GetHeight();
	// 다시 복사할 때는 반투명 패스가 피라미드를 SRV(t18)로 묶어 둔 상태라 같은 텍스처를 UAV로 쓰려면 먼저 비운다.
	for (uint32 slot = 0; slot < MAX_TEXTURE_SLOTS; ++slot)
		(void)m_RHI->BindTexture(nullptr, slot);
	bool succeeded = IsSuccess(m_RHI->BindPipeline(m_SceneColorMipsPipeline)) &&
		IsSuccess(m_RHI->BindTexture(source->GetTexture(), MAX_MATERIAL_TEXTURE_SLOTS));
	for (uint32 mip = 0; succeeded && mip < 4; ++mip)
		succeeded = IsSuccess(m_RHI->BindComputeStorageTexture(mipTexture, mip, mip));
	if (succeeded && IsFailure(m_RHI->Dispatch((width + 15) / 16, (height + 15) / 16, 1)))
		ENGINE_LOG_ERROR("Scene color mip dispatch failed.");
	(void)m_RHI->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS);
	for (uint32 slot = 0; slot < 4; ++slot)
		(void)m_RHI->BindComputeStorageTexture(nullptr, slot);
	m_RHI->InvalidatePipelineBinding(m_SceneColorMipsPipeline);
}

bool Renderer::HasShadowTransmittanceShader()
{
	EnsureDefaultShaders();
	const Shader* ps = m_ShadowTransmittancePS.Get();
	return ps && ps->GetRHIShader();
}

Shader* Renderer::GetDefaultShadowDepthVertexShader()
{
	EnsureDefaultShaders();
	return m_DefaultShadowDepthVS.Get();
}
Shader* Renderer::GetDefaultShadowDepthPixelShader()
{
	EnsureDefaultShaders();
	return m_DefaultShadowDepthPS.Get();
}
Shader* Renderer::GetDefaultShadowDepthSkinningVertexShader()
{
	EnsureDefaultShaders();
	return m_DefaultShadowDepthSkinningVS.Get();
}
Shader* Renderer::ResolveVertexShader(Mesh* mesh, MaterialInterface* material, ERenderPassType passType)
{
	Shader* matVS = material ? material->GetVertexShader(passType) : nullptr;
	if (!mesh || !matVS) return matVS;
	const bool isSkinned = mesh->IsSkinned();
	const std::wstring vsKey = matVS->GetKey();
	const bool isSkinningVS = (vsKey.find(L"Skinning") != std::wstring::npos || vsKey.find(L"skinning") != std::wstring::npos);
	// 1. [안전 보장] 메시와 머티리얼의 스키닝 속성이 일치하면 기존 셰이더를 100% 그대로 유지합니다.
	// (기존의 모든 정상적인 정적 메시 드로우콜은 이 분기를 타고 그대로 렌더링되므로 안전합니다.)
	if (isSkinned == isSkinningVS)
	{
		return matVS;
	}
	// 2. [불일치 해결] 오직 타입이 어긋났을 때만 대체 셰이더를 찾습니다.
	EnsureDefaultShaders();
	if (isSkinned)
	{
		// 스킨드 메시인데 정적 VS가 온 경우 -> 스키닝 VS로 자동 승격
		if (passType == ERenderPassType::Shadow)
		{
			Shader* shadowSkinVS = m_DefaultShadowDepthSkinningVS.Get();
			return shadowSkinVS ? shadowSkinVS : matVS;
		}
		Shader* gbufferSkinVS = m_DefaultGBufferSkinningVS.Get();
		return gbufferSkinVS ? gbufferSkinVS : matVS;
	}
	else
	{
		// 정적 메시인데 스키닝 VS가 온 경우 -> 정적 VS로 안전 강등 (마테리얼 에디터 프리뷰 구체 등)
		if (passType == ERenderPassType::Shadow)
		{
			Shader* shadowVS = m_DefaultShadowDepthVS.Get();
			return shadowVS ? shadowVS : matVS;
		}
		Shader* gbufferVS = m_DefaultGBufferVS.Get();
		return gbufferVS ? gbufferVS : matVS;
	}
}
#pragma endregion
