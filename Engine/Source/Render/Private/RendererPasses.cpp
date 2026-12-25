#include "Renderer.h"
#include "RenderPass.h"
#include "RenderTargetManager.h"
#include "DeferredProfilePasses.h"
#include "RenderQueueOrder.h"
#include "LightManager.h"
#include "RaytracingSceneManager.h"
#include "PickingManager.h"
#include "SamplerManager.h"
#include "TimeManager.h"
#include "Mesh.h"
#include "MaterialInterface.h"
#include "Shader.h"
#include "Texture.h"
#include "RHI.h"
#include <algorithm>
#include <chrono>

void Renderer::BuildViewportJobs()
{
	for (auto& [passID, jobs] : m_ViewportJobsPerPass)
		jobs.clear();

	for (const auto& viewportInfo : m_RenderViewportCameras)
	{
		if (!viewportInfo.renderPass) continue;
		m_ViewportJobsPerPass[viewportInfo.renderPass->GetID()].push_back({ viewportInfo.cameraBuffer, viewportInfo.hasCamera,
			viewportInfo.lodCamera, viewportInfo.hasLODCamera });
	}
}

EResult Renderer::ClearDisabledPass(RenderPass* pass)
{
	const bool shadow = pass->GetPassType() == ERenderPassType::Shadow;
	if (pass->GetLoadOperation() != ERenderPassLoadOperation::RPLO_Clear &&
		pass->GetStencilLoadOperation() != ERenderPassLoadOperation::RPLO_Clear &&
		(!shadow || pass->IsShadowTransmittance()))
		return EResult::Success;

	if (const EResult begin = m_RHI->BeginRenderPass(pass); IsFailure(begin))
		return begin;
	EResult result = EResult::Success;
	if (shadow && !pass->GetDepthStencilName().empty())
	{
		auto* target = RenderTargetManager::Get().GetRenderTarget(pass->GetDepthStencilName());
		auto* depth = target ? target->GetTexture() : nullptr;
		if (depth && depth->GetDimension() == ETextureDimension::TextureCube)
		{
			for (uint32 face = 0; face < 6; ++face)
			{
				result = m_RHI->BindDepthSlice(depth, face);
				if (IsSuccess(result)) result = m_RHI->ClearDepthSlice(depth, face, 1.0f, 0);
				if (IsFailure(result)) break;
			}
		}
	}
	const EResult end = m_RHI->EndRenderPass();
	return IsFailure(result) ? result : end;
}

bool Renderer::ShouldExecutePass(const RenderPass& pass, bool hasJobs) const
{
	const auto type = pass.GetPassType();
	if (type == ERenderPassType::Shadow && !LightManager::Get().HasShadowCastingLights())
		return false;

	// 선행 패스 조건은 드로우만 센다. 현재 패스의 실행 조건에는 커스텀 명령과 델리게이트도 포함한다.
	const auto required = pass.GetRequireNonEmptyPassID();
	if (required != INVALID_PASS_ID && !HasDrawCommands(required))
		return false;

	const auto id = pass.GetID();
	const auto custom = m_CustomRenderQueues.find(id);
	const auto delegate = m_RenderPassDelegates.find(id);
	if (HasDrawCommands(id) || (custom != m_CustomRenderQueues.end() && !custom->second.empty()) ||
		(delegate != m_RenderPassDelegates.end() && delegate->second.IsBound()))
		return true;

	// 쉬는 뷰의 이전 화면은 보존한다. 빈 Distortion은 활성 뷰에서도 지우지 않는다.
	return hasJobs && type != ERenderPassType::Distortion &&
		(pass.GetLoadOperation() == ERenderPassLoadOperation::RPLO_Clear ||
			pass.GetStencilLoadOperation() == ERenderPassLoadOperation::RPLO_Clear);
}

EResult Renderer::RenderPassJobs(f32 dt, RenderPass* pass, const std::vector<ViewportJob>& jobs)
{
	const auto pid = pass->GetID();
	const auto passType = pass->GetPassType();
	m_RHI->BeginPassMetrics(pass->GetName());
	SortPassCommands(*pass);

	for (const auto& job : jobs)
	{
		if (pass->HasPrePassCopy() && m_RHI)
		{
			auto& rtm = RenderTargetManager::Get();
			auto* srcRT = rtm.GetRenderTarget(pass->GetPrePassCopySource());
			auto* dstRT = rtm.GetRenderTarget(pass->GetPrePassCopyDest());
			if (srcRT && dstRT && srcRT->GetTexture() && dstRT->GetTexture())
			{
				if (IsSuccess(m_RHI->CopyTexture(srcRT->GetTexture(), dstRT->GetTexture())))
				{
					dstRT->MarkPrePassCopy();
					BuildSceneColorMips(pass);
				}
			}
		}
		if (pass->HasPrePassDepthCopy() && m_RHI)
		{
			auto& rtm = RenderTargetManager::Get();
			auto* srcRT = rtm.GetRenderTarget(pass->GetPrePassDepthCopySource());
			auto* dstRT = rtm.GetRenderTarget(pass->GetPrePassDepthCopyDest());
			if (srcRT && dstRT && srcRT->GetTexture() && dstRT->GetTexture())
				m_RHI->CopyTexture(srcRT->GetTexture(), dstRT->GetTexture());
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

		const auto drawResult = passType == ERenderPassType::Shadow
			? RenderShadowJob(dt, pass, pid, job, rtWidth, rtHeight)
			: RenderColorJob(dt, pass, passType, job, rtWidth, rtHeight);
		if (drawResult != EResult::Success)
			return drawResult;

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
		CaptureFlickerTraceRoi(pass);
		if (passType == ERenderPassType::Geometry)
			PickingManager::MarkPickingPassIfActive(pass->GetID());
	}
	GetRenderPassDelegate(pass->GetID()).Broadcast(dt);
	m_RHI->EndPassMetrics();
	return EResult::Success;
}

EResult Renderer::RenderShadowJob(f32 dt, RenderPass* pass, RenderPassID pid, const ViewportJob& job,
	uint32 rtWidth, uint32 rtHeight)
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
	const auto foliageIt = m_FoliageDrawCommands.find(pid);
	const bool hasStaticCasters = meshIt != m_StaticDrawCommands.end() && !meshIt->second.empty();
	const bool hasSkinnedCasters = skinnedIt != m_SkinnedDrawCommands.end() && !skinnedIt->second.empty();
	const bool hasFoliageCasters = foliageIt != m_FoliageDrawCommands.end() && !foliageIt->second.empty();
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
		const auto isRasterOnly = [&](const Scene* scene, RenderPassID viewID, uint32 entityIndex, uint32 partId)
			{
				if (!scene) return true;
				if (scene != casterScene || viewID != casterView)
				{
					casterScene = scene;
					casterView = viewID;
					tracedCasters = RaytracingSceneManager::IsCreated() ?
						RaytracingSceneManager::Get().GetTopLevelCasters(casterScene, casterView) : nullptr;
				}
				return !tracedCasters || !tracedCasters->Contains(entityIndex, partId);
			};
		if (hasStaticCasters)
		{
			std::copy_if(meshIt->second.begin(), meshIt->second.end(), std::back_inserter(rasterOnlyCasters),
				[&](const StaticDrawCommand& command)
				{ return isRasterOnly(command.raytracedScene, command.raytracedViewID, command.raytracedEntityIndex, command.objectId.subId); });
		}
		if (hasSkinnedCasters)
		{
			std::copy_if(skinnedIt->second.begin(), skinnedIt->second.end(), std::back_inserter(rasterOnlySkinnedCasters),
				[&](const SkinnedDrawCommand& command)
				{ return isRasterOnly(command.raytracedScene, command.raytracedViewID, command.raytracedEntityIndex, command.objectId.subId); });
		}
	}
	ProducedShadowOutput shadowOutput{};
	DirectionalShadowCascades cascades{};
	bool hasCascades = false;
	const auto& shadowLights = LightManager::Get().GetShadowLights();
	bool rasterOnly = false;
	const auto setShadowEnvironment = [&](CameraBuffer& camera)
	{
		camera.time = GetActiveFrameTime();
		camera.foliageWind = job.hasViewCamera ? job.viewCamera.foliageWind : FoliageWindData{};
		if (job.hasViewCamera)
		{
			camera.weatherParams = job.viewCamera.weatherParams;
			camera.weatherMapParams = job.viewCamera.weatherMapParams;
			camera.weatherOcclusionBounds = job.viewCamera.weatherOcclusionBounds;
			camera.weatherOcclusionTextureIndex = job.viewCamera.weatherOcclusionTextureIndex;
		}
	};
	const auto renderShadowCasters = [&](const CameraBuffer& lightCamera, bool includeFoliage = true) -> EResult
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
		if (hasFoliageCasters && includeFoliage)
		{
			const EResult foliageResult = RenderFoliageBatches(foliageIt->second, pass, lightCamera);
			if (IsFailure(foliageResult)) return foliageResult;
		}
		if (skinnedCasters && !skinnedCasters->empty())
			return RenderSkinnedMeshes(dt, *skinnedCasters, pass->GetSortType(), pass);
		return EResult::Success;
	};

	if (hasStaticCasters || hasSkinnedCasters || hasFoliageCasters)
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
				shadowOutput.PointLight = shadowLights.PointLight;
			}
		}
		else
		{
			const uint32 halfW = rtWidth / 2;
			const uint32 halfH = rtHeight / 2;

			// 1) Directional Light CSM (사분면 0, 1, 2). 캐스케이드는 이 패스를 등록한 뷰의 카메라를 덮는다.
			hasCascades = LightManager::Get().BuildDirectionalCascades(job.hasViewCamera ? &job.viewCamera : nullptr, cascades);
			{
				struct ScopedPancaking { bool& flag; bool prev; ScopedPancaking(bool& f, bool v) : flag(f), prev(f) { flag = v; } ~ScopedPancaking() { flag = prev; } };
				const ScopedPancaking pancakingScope(m_DirectionalShadowPancaking, true);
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
                    if (m_FlickerTraceActive && pass->GetName() == L"Scene View_ShadowPass" && c < 3u)
                    {
                        m_FlickerTraceCascade = static_cast<int32>(c);
                        m_FlickerTraceRow.candidates[c] += hasStaticCasters ? static_cast<uint32>(meshIt->second.size()) : 0u;
                    }
					// 최원거리 CSM 캐스케이드(c >= 2)는 식생 그림자 시인성이 낮아 GPU 비용 절감을 위해 생략한다.
					const EResult result = renderShadowCasters(cascadeCam, c < 2u);
					m_FlickerTraceCascade = -1;
					if (IsFailure(result))
					{
						ENGINE_LOG_ERROR("Shadow mesh rendering failed for cascade: {}", c);
						return result;
					}
				}
			}
			if (hasCascades) shadowOutput.CascadeLight = shadowLights.CascadeLight;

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
				shadowOutput.SpotLight = shadowLights.SpotLight;
			}
		}
	}
	// Store the exact matrices and owners used to write this depth target.
	if (depthRT && depthRT->GetTexture() && !pass->IsShadowTransmittance())
	{
		shadowOutput.Data = LightManager::Get().GetShadowDataFromCascades(hasCascades ? &cascades : nullptr);
		m_ProducedShadowOutputs[pid] = shadowOutput;
		TraceShadowProducer(pass, shadowOutput, depthRT->GetTexture());
	}
	return EResult::Success;
}

EResult Renderer::RenderShadowCastersFromPass(f32 dt, RenderPassID sourceShadowPassID, RenderPass* targetShadowPass,
	const CameraBuffer& lightCamera, bool includeFoliage, bool directionalPancaking)
{
	if (!m_RHI || !targetShadowPass)
		return EResult::Fail;

	if (IsFailure(m_RHI->BindConstantBuffer(&lightCamera, sizeof(CameraBuffer), 0)))
		return EResult::Fail;

	struct ScopedPancaking
	{
		bool& flag;
		bool prev;
		ScopedPancaking(bool& f, bool v) : flag(f), prev(f) { flag = v; }
		~ScopedPancaking() { flag = prev; }
	};
	const ScopedPancaking pancakingScope(m_DirectionalShadowPancaking, directionalPancaking);

	const auto meshIt = m_StaticDrawCommands.find(sourceShadowPassID);
	if (meshIt != m_StaticDrawCommands.end() && !meshIt->second.empty())
	{
		const Frustum frustum = FrustumCuller::ExtractFrustum(lightCamera.viewProjMatrix);
		if (const EResult res = RenderMeshes(meshIt->second, targetShadowPass, &frustum); IsFailure(res))
			return res;
	}

	if (includeFoliage)
	{
		const auto foliageIt = m_FoliageDrawCommands.find(sourceShadowPassID);
		if (foliageIt != m_FoliageDrawCommands.end() && !foliageIt->second.empty())
		{
			if (const EResult res = RenderFoliageBatches(foliageIt->second, targetShadowPass, lightCamera); IsFailure(res))
				return res;
		}
	}

	const auto skinnedIt = m_SkinnedDrawCommands.find(sourceShadowPassID);
	if (skinnedIt != m_SkinnedDrawCommands.end() && !skinnedIt->second.empty())
	{
		if (const EResult res = RenderSkinnedMeshes(dt, skinnedIt->second, targetShadowPass->GetSortType(), targetShadowPass); IsFailure(res))
			return res;
	}

	return EResult::Success;
}

EResult Renderer::RenderColorJob(f32 dt, RenderPass* pass, ERenderPassType passType, const ViewportJob& job,
	uint32 rtWidth, uint32 rtHeight)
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

	cameraBuffer.time = GetActiveFrameTime();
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

	// Reopening a transparent or separated water pass for scene-color recopy must restore the same inputs.
	m_PassStateRebind = nullptr;
	if ((passType == ERenderPassType::ForwardTransparent || pass->IsPreTAAWaterStage() || pass->IsPostTAAWaterStage()) && pass->HasPrePassCopy())
		m_PassStateRebind = bindPassState;

	auto meshIt = m_StaticDrawCommands.find(pass->GetID());
	if (meshIt != m_StaticDrawCommands.end())
	{
		if (pass->GetSortType() == ERenderSortType::BackToFront && job.hasCamera)
			RenderQueueOrder::SortStaticBackToFront(meshIt->second, cameraBuffer.cameraPosition);

		Frustum frustum{};
		const Frustum* activeFrustum = nullptr;

		if (passType == ERenderPassType::Geometry && job.hasCamera)
		{
			frustum = FrustumCuller::ExtractFrustum(cameraBuffer.viewProjMatrix);
			activeFrustum = &frustum;
			// 지형 ColorBake는 지형 드로우와 같은 텍스처 슬롯을 쓴다. 기록했으면 카메라·패스 입력을 다시 묶는다.
			if (BakeTerrainColors(meshIt->second) && IsFailure(bindPassState()))
			{
				ENGINE_LOG_ERROR("Failed to rebind pass resources after terrain color bake. Pass ID: {}", pass->GetID());
				return EResult::Fail;
			}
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
	return EResult::Success;
}
