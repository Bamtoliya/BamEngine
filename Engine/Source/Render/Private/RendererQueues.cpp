#include "Renderer.h"
#include "RenderPass.h"
#include "RenderTargetManager.h"
#include "RHI.h"
#include "RHIPipeline.h"
#include "RHIBuffer.h"
#include "ResourceManager.h"
#include "RaytracingSceneManager.h"
#include "Mesh.h"
#include "MeshWinding.h"
#include "Shader.h"
#include "MaterialInterface.h"
#include "Texture.h"
#include "FoliageRenderData.h"
#include <algorithm>

#pragma region Queue Management
void Renderer::SubmitCustomCommand(const CustomRenderCommand& command, RenderPassID passID)
{
	m_StagingCustomRenderQueues[passID].push_back(command);
}

void Renderer::ClearRenderQueue(RenderPassID passID)
{
	auto clearMap = [passID](auto& table)
	{
		auto it = table.find(passID);
		if (it != table.end())
		{
			it->second.clear();
			table.erase(it);
		}
	};

	clearMap(m_StagingCustomRenderQueues);
	m_StagingStaticDrawCommands.erase(passID);
	m_StagingFoliageDrawCommands.erase(passID);
	m_StagingSkinnedDrawCommands.erase(passID);
	m_StagingSpriteDrawCommands.erase(passID);
	m_StagingGpuParticleDrawCommands.erase(passID);
	m_StagingDynamicGeometryDrawCommands.erase(passID);
	m_StagingUIImageDrawCommands.erase(passID);

	if (!m_RenderThread.IsRunning())
	{
		clearMap(m_CustomRenderQueues);
		m_StaticDrawCommands.erase(passID);
		m_FoliageDrawCommands.erase(passID);
		m_SkinnedDrawCommands.erase(passID);
		m_SpriteDrawCommands.erase(passID);
		m_GpuParticleDrawCommands.erase(passID);
		m_DynamicGeometryDrawCommands.erase(passID);
		m_UIImageDrawCommands.erase(passID);
		m_ViewportJobsPerPass.erase(passID);
	}
}

void Renderer::ClearAllRenderQueues()
{
	FlushRenderThread();
	ClearStagingQueues();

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
	m_GpuParticleUpdates.clear();
	m_PendingParticleCollisionViews.clear();
	m_DynamicGeometryDrawCommands.clear();
	m_UIImageDrawCommands.clear();
	m_ViewportJobsPerPass.clear();
	m_RenderViewportCameras.clear();
	if (RaytracingSceneManager::IsCreated())
		RaytracingSceneManager::Get().ClearRequests();
}

void Renderer::ForgetRenderPass(RenderPassID passID)
{
	FlushRenderThread();
	ClearRenderQueue(passID);
	m_CustomRenderQueues.erase(passID);
	m_StaticDrawCommands.erase(passID);
	m_FoliageDrawCommands.erase(passID);
	m_SkinnedDrawCommands.erase(passID);
	m_SpriteDrawCommands.erase(passID);
	m_GpuParticleDrawCommands.erase(passID);
	m_DynamicGeometryDrawCommands.erase(passID);
	m_UIImageDrawCommands.erase(passID);
	m_ViewportJobsPerPass.erase(passID);
	UnregisterViewportCamera(passID);
	m_RenderPassDelegates.erase(passID);
	m_FoliageHiZ.erase(passID);
}

void Renderer::SetFoliageOcclusionHiZ(RenderPassID viewID, RHITexture* hizTexture, const mat4& prevViewProj)
{
	if (viewID == INVALID_PASS_ID) return;
	if (!hizTexture)
	{
		m_FoliageHiZ.erase(viewID);
		return;
	}
	m_FoliageHiZ[viewID] = { hizTexture, prevViewProj };
}

void Renderer::ClearFoliageOcclusionHiZ(RenderPassID viewID)
{
	if (viewID != INVALID_PASS_ID)
		m_FoliageHiZ.erase(viewID);
}

void Renderer::SetFoliageTrailMap(RenderPassID viewID, RHITexture* trailTexture)
{
	if (viewID == INVALID_PASS_ID) return;
	if (!trailTexture)
	{
		m_FoliageTrail.erase(viewID);
		return;
	}
	m_FoliageTrail[viewID] = trailTexture;
}

void Renderer::ClearFoliageTrailMap(RenderPassID viewID)
{
	if (viewID != INVALID_PASS_ID)
		m_FoliageTrail.erase(viewID);
}

//Entity Submit
void Renderer::SubmitFoliage(const FoliageDrawBatch& batch, RenderPassID passID)
{
	m_StagingFoliageDrawCommands[passID].push_back(batch);
}

void Renderer::SubmitStatic(const StaticDrawCommand& command, RenderPassID passID)
{
	auto& submitted = m_StagingStaticDrawCommands[passID].emplace_back(command);
	submitted.mirrored = submitted.foliageData != -4.0f && IsMirroredTransform(submitted.worldMatrix);
}
void Renderer::SubmitSkinned(const SkinnedDrawCommand& command, RenderPassID passID)
{
	m_StagingSkinnedDrawCommands[passID].push_back(command);
}
void Renderer::SubmitSprite(const SpriteDrawCommand& command, RenderPassID passID)
{
	m_StagingSpriteDrawCommands[passID].push_back(command);
}
void Renderer::SubmitGpuParticleUpdate(GpuParticleUpdateCommand command)
{
	if (!command.state || command.count == 0) return;
	// 적분은 단계마다 쌓이므로 합치지 않는다(미리보기는 한 프레임에 같은 버퍼를 여러 단계 보낸다). 제출 순서대로 실행한다.
	m_StagingGpuParticleUpdates.push_back(std::move(command));
}
void Renderer::SetParticleCollisionView(const Scene* scene, const CameraBuffer& camera, const wstring& diffuse, const wstring& normal, const wstring& position)
{
	// shortcut: 장면마다 처음 등록한 뷰포트 하나만 쓴다(같은 장면을 두 뷰포트가 그리면 먼저 제출한 쪽). 뷰포트별 충돌이 필요하면 이미터 명령을 뷰포트마다 나눈다.
	if (!scene || std::any_of(m_StagingPendingParticleCollisionViews.begin(), m_StagingPendingParticleCollisionViews.end(), [scene](const ParticleCollisionView& v) { return v.scene == scene; })) return;
	m_StagingPendingParticleCollisionViews.push_back({ scene, diffuse, normal, position, camera.viewProjMatrix, camera.cameraPosition });
}
void Renderer::SubmitGpuParticles(GpuParticleDrawCommand command, RenderPassID passID)
{
	m_StagingGpuParticleDrawCommands[passID].push_back(std::move(command));
}
bool Renderer::SupportsGpuParticles() const
{
	// 버퍼를 인스턴스 SRV로 바로 묶는 경로(BindInstanceBuffer(RHIBuffer*))와 Compute 지원 여부를 Capabilities로 판정한다.
	return m_RHI && m_RHI->GetCapabilities().SupportsCompute && m_RHI->GetCapabilities().SupportsInstancing && !m_GpuParticlesFailed;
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
		const auto view = std::find_if(m_ParticleCollisionViews.begin(), m_ParticleCollisionViews.end(),
			[&update](const ParticleCollisionView& v) { return v.scene == update.scene; });
		if (constants->control.x & GpuParticleSpawnSceneDepth)
		{
			if (view != m_ParticleCollisionViews.end())
			{
				auto& targets = RenderTargetManager::Get();
				const wstring* names[3] = { &view->diffuse, &view->normal, &view->position };
				for (uint32 t = 0; t < 3; ++t)
					if (const auto* target = targets.GetRenderTarget(*names[t])) sceneTextures[t] = target->GetTexture();
				constants->collisionViewProj = view->viewProj;
				constants->collisionInvViewProj = glm::inverse(view->viewProj);
				constants->collisionCamera = vec4(view->cameraPosition, constants->collisionCamera.w);
			}
			if (!sceneTextures[0] || !sceneTextures[1] || !sceneTextures[2]) constants->control.x &= ~GpuParticleSpawnSceneDepth;
		}
		if ((constants->control.x & GpuParticleSpawnCameraWrap) && !(constants->control.x & GpuParticleSpawnSceneDepth))
		{
			if (view != m_ParticleCollisionViews.end())
			{
				constants->collisionCamera = vec4(view->cameraPosition, constants->collisionCamera.w);
			}
			else
			{
				for (const auto& vp : m_RenderViewportCameras)
				{
					if (vp.acceptsSceneSubmissions && vp.hasCamera)
					{
						constants->collisionCamera = vec4(vp.cameraBuffer.cameraPosition, constants->collisionCamera.w);
						break;
					}
				}
			}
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
	m_StagingDynamicGeometryDrawCommands[passID].push_back(std::move(command));
}
void Renderer::SubmitUIImage(const UIImageDrawCommand& command, RenderPassID passID)
{
	m_StagingUIImageDrawCommands[passID].push_back(command);
}
const vector<StaticDrawCommand>& Renderer::GetStaticDrawCommands(RenderPassID passID) const
{
	static const vector<StaticDrawCommand> none;
	const auto it = m_StaticDrawCommands.find(passID);
	return it != m_StaticDrawCommands.end() ? it->second : none;
}
const vector<SkinnedDrawCommand>& Renderer::GetSkinnedDrawCommands(RenderPassID passID) const
{
    static const vector<SkinnedDrawCommand> none;
    const auto it = m_SkinnedDrawCommands.find(passID);
    return it != m_SkinnedDrawCommands.end() ? it->second : none;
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

void Renderer::RegisterShadowPassForView(RenderPass* renderPass, const CameraBuffer& viewCamera, RenderPassID viewID, bool acceptsSceneSubmissions)
{
	if (!renderPass) return;
	ViewportCameraInfo viewport{ {}, false, renderPass };
	viewport.acceptsSceneSubmissions = acceptsSceneSubmissions;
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

void Renderer::SetViewportCameraAttachedVFXEnabled(RenderPassID viewID, bool enabled)
{
	if (viewID == INVALID_PASS_ID) return;
	for (auto& info : m_ViewportCameras)
	{
		if (info.viewID == viewID || (info.renderPass && info.renderPass->GetID() == viewID))
			info.allowCameraAttachedVFX = enabled;
	}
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
vector<ViewportCameraInfo> Renderer::CollectSpriteViewportCameras() const
{
	vector<ViewportCameraInfo> targets;
	for (const auto& viewport : m_ViewportCameras)
	{
		auto* pass = viewport.renderPass;
		if (!pass || !viewport.hasCamera || !viewport.acceptsSceneSubmissions || !pass->IsEnabled() || pass->IsOrderIndependent()) continue;
		const ERenderPassType type = pass->GetPassType();
		if (type != ERenderPassType::Geometry && type != ERenderPassType::Forward && type != ERenderPassType::ForwardTransparent) continue;
		if (pass->GetAcceptedBlendModes() == EBlendMode::None) continue;

		if (std::ranges::find(targets, pass, &ViewportCameraInfo::renderPass) == targets.end())
			targets.push_back(viewport);
	}

	return targets;
}
#pragma endregion
