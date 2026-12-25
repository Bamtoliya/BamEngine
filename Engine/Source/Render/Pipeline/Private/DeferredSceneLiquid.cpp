#include "DeferredSceneRenderer.h"
#include "ComponentEnable.h"
#include "LightComponent.h"
#include "MaterialInterface.h"
#include "ParticleFluidVolumeComponent.h"
#include "PipelineManager.h"
#include "RHI.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderDomainHooks.h"
#include "RenderPassManager.h"
#include "RenderTarget.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "Scene.h"
#include "SceneEnvironment.h"
#include "Shader.h"
#include "Texture.h"
#include "TimeManager.h"
#include <algorithm>
#include <cmath>

namespace
{
	constexpr const wchar_t* LiquidCompositePSKey = L"Resources/Shader/LiquidSurfaceCompositePS";
	constexpr const wchar_t* LiquidCompositePSFile = L"liquidSurfaceCompositePS.cso";

	struct LiquidVolumeData
	{
		Engine::mat4 WorldToLocal{ 1.0f };
		Engine::vec4 BoundsAndRadius{ 8.0f, 10.0f, 8.0f, 0.08f }; // xyz: BoundsHalfExtents, w: ParticleRadius
		Engine::vec4 ColorAndAeration{ 0.12f, 0.42f, 0.52f, Engine::PBF_DEFAULT_WATERFALL_AERATION }; // rgb: LiquidColor, w: EffectiveAeration(0..1)
	};
	static_assert(sizeof(LiquidVolumeData) == 96);

	// liquidSurfaceCompositePS.hlsl의 LiquidSurfaceParams (b0, space3, 512 bytes)
	struct LiquidSurfaceParams
	{
		Engine::vec4 LightDirectionAndIntensity{ 0.0f };
		Engine::vec4 LightColor{ 0.0f }; // RGB: 방향광 색상, W: 반투명 깊이 사용 여부 (1/0)
		Engine::mat4 ShadowMatrices[MAX_SHADOW_CASCADES]{};
		Engine::vec4 ShadowSplitsAndBias{ 0.0f };
		Engine::uint32 ParticleFluidCount = 0u;
		Engine::uint32 SsfrEnabled = 0u;
		Engine::uint32 Pad[2]{ 0u, 0u };
		LiquidVolumeData LiquidVolumes[Engine::PBF_MAX_ACTIVE_VOLUMES]{};
		Engine::vec4 SsfrLiquidColor{ 0.12f, 0.42f, 0.52f, 0.0f }; // w: 1이면 WaterLightingData + 하늘 IBL 바인딩 활성
		Engine::vec4 LiquidAbsorption{ 0.35f, 0.07f, 0.03f, 0.002f }; // rgb: Absorption(1/m), w: Backscattering(1/m)
		Engine::vec4 LiquidScatterTintAndRoughness{ 1.0f, 1.0f, 1.0f, 0.06f }; // rgb: ScatterTint, w: Roughness
		Engine::vec4 SsfrAppearance{ Engine::PBF_DEFAULT_WATERFALL_AERATION, 0.0f, 0.0f, 0.0f }; // x: SSFR AerationStrength(0..1)
	};
	static_assert(MAX_SHADOW_CASCADES == 3);
	static_assert(offsetof(LiquidSurfaceParams, ShadowMatrices) == 32);
	static_assert(offsetof(LiquidSurfaceParams, ShadowSplitsAndBias) == 224);
	static_assert(offsetof(LiquidSurfaceParams, ParticleFluidCount) == 240);
	static_assert(offsetof(LiquidSurfaceParams, LiquidVolumes) == 256);
	static_assert(offsetof(LiquidSurfaceParams, SsfrLiquidColor) == 448);
	static_assert(offsetof(LiquidSurfaceParams, LiquidAbsorption) == 464);
	static_assert(offsetof(LiquidSurfaceParams, SsfrAppearance) == 496 && sizeof(LiquidSurfaceParams) == 512);

	const Engine::MaterialInterface* ResolveSharedWaterMaterial(
		const entt::registry& world, const Engine::ParticleFluidVolumeComponent* volume)
	{
		auto isWaterMat = [](const Engine::MaterialInterface* mat) -> bool
		{
			return mat && mat->HasParameter("Absorption") && mat->HasParameter("Backscattering");
		};
		if (volume && isWaterMat(volume->WaterMaterial.Get()))
			return volume->WaterMaterial.Get();
		if (const auto& terrainWaterHooks = Engine::RenderDomainHooks::GetTerrainWaterHooks();
			terrainWaterHooks.FindTerrainOrWaterBodyMaterial)
		{
			if (const auto* mat = terrainWaterHooks.FindTerrainOrWaterBodyMaterial(world); isWaterMat(mat))
				return mat;
		}
		auto fallback = Engine::ResourceManager::Get().GetResourceHandle<Engine::MaterialInterface>(L"Engine://Material/WaterMaterial.bammat.json");
		return isWaterMat(fallback.Get()) ? fallback.Get() : nullptr;
	}
}

bool Engine::DeferredSceneRenderer::EnsureLiquidSurfacePass(RenderPassID transparentPass, const std::wstring& prefix)
{
	if (m_LiquidSurfacePassID != INVALID_PASS_ID)
		return true;

	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	// TranslucentDepthPass 바로 뒤, Distortion·TranslucentMotion(ReactiveMask)·TAA 앞에 실행되도록 꺼진 상태로 미리 등록한다.
	RenderPassDesc desc{};
	desc.name = prefix + L"_LiquidSurfacePass";
	desc.priority = transparent->GetPriority();
	desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.passType = ERenderPassType::PostProcess;
	desc.acceptedBlendModes = EBlendMode::None;
	desc.isEnabled = false;
	m_LiquidSurfacePassID = rpm.RegisterRenderPass(std::move(desc));
	return m_LiquidSurfacePassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitLiquidSurfacePass(const CameraBuffer& sceneCamera, Scene* scene, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& targets = Engine::RenderTargetManager::Get();
	auto* liquidPass = m_LiquidSurfacePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_LiquidSurfacePassID) : nullptr;
	if (!liquidPass)
		return;

	const auto deactivate = [&]()
	{
		liquidPass->SetEnabled(false);
		liquidPass->SetPrePassCopy(L"", L"");
		if (!m_LiquidSceneCopyTargetName.empty())
		{
			targets.RemoveRenderTarget(m_LiquidSceneCopyTargetName);
			m_LiquidSceneCopyTargetName.clear();
		}
		if (m_ParticleFluidManager.GetAllocatedSlotCount() > 0u)
		{
			if (Renderer::IsCreated())
				Renderer::Get().FlushRenderThread();
			m_ParticleFluidManager.Shutdown();
		}
		m_ParticleFluidActive = false;
	};

	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	const auto* rhi = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
	if (!m_ParticleFluidActive || !scene || !passes.AcceptSceneMeshes || !transparent || !transparent->IsEnabled() ||
		transparent->GetRenderTargetCount() == 0u || !rhi || !rhi->GetCapabilities().SupportsAdvancedDeferredPasses ||
		!rhi->GetCapabilities().SupportsCompute || !rhi->GetCapabilities().SupportsStorageTextures)
	{
		deactivate();
		return;
	}

	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const auto* colorTarget = targets.GetRenderTarget(colorName);
	if (!colorTarget || !colorTarget->GetTexture() || colorTarget->GetWidth() == 0u || colorTarget->GetHeight() == 0u)
	{
		deactivate();
		return;
	}

	auto& world = scene->GetRegistry();
	const auto activeParticleFluidEntities = SelectActiveParticleFluidEntities(world, sceneCamera.cameraPosition, PBF_MAX_ACTIVE_VOLUMES);
	if (activeParticleFluidEntities.empty())
	{
		deactivate();
		return;
	}

	Shader* compositePS = GetOwnedShader(LiquidCompositePSKey, LiquidCompositePSFile, EShaderType::Fragment, m_LiquidCompositeShaderMissing);
	const auto fullscreenVS = ResourceManager::Get().GetResourceHandle<Shader>(L"FullscreenQuadVS");
	if (!compositePS || !compositePS->GetRHIShader() || !fullscreenVS.Get() || !fullscreenVS->GetRHIShader())
	{
		deactivate();
		return;
	}

	RHIPipelineDesc compositeDesc{};
	compositeDesc.pipelineType = EPipelineType::Graphics;
	compositeDesc.vertexShader = fullscreenVS->GetRHIShader();
	compositeDesc.pixelShader = compositePS->GetRHIShader();
	compositeDesc.colorAttachmentCount = 1u;
	compositeDesc.colorAttachmentFormats[0] = colorTarget->GetFormat();
	compositeDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	compositeDesc.depthStencilState.depthTestEnable = false;
	compositeDesc.depthStencilState.depthWriteEnable = false;
	compositeDesc.topology = ETopology::TriangleList;
	compositeDesc.cullMode = ECullMode::None;
	compositeDesc.blendState = BlendState(EBlendMode::None);
	RHIPipeline* compositePipeline = PipelineManager::Get().GetOrCreatePipeline(compositeDesc);
	if (!compositePipeline)
	{
		deactivate();
		return;
	}

	// 불투명 전용 copyName을 오염시키지 않기 위해(ReactiveMask 보존) 액체 패스 전용 배경 복사 타깃을 지연 생성한다.
	const auto* sceneCopyTarget = EnsureOwnedTarget(colorName + L"_LiquidSceneCopy", colorTarget->GetFormat(),
		colorTarget->GetWidth(), colorTarget->GetHeight(), m_LiquidSceneCopyTargetName,
		ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(0.0f));
	if (!sceneCopyTarget)
	{
		deactivate();
		return;
	}

	m_ParticleFluidManager.PrepareTerrainHeightmaps(Renderer::Get().GetRHI(), world, sceneCamera.cameraPosition);

	LiquidSurfaceParams params{};
	MaterialInterface* customLiquidMaterial = nullptr;
	RHITexture* liquidFoamMap = nullptr;
	const auto* primaryFluid = world.try_get<ParticleFluidVolumeComponent>(activeParticleFluidEntities[0]);
	if (primaryFluid)
	{
		MaterialInterface* assigned = primaryFluid->WaterMaterial.Get();
		if (assigned && assigned->GetDomain() == EMaterialDomain::PostProcess &&
			assigned->GetPixelShader(ERenderPassType::PostProcess) &&
			assigned->GetPixelShader(ERenderPassType::PostProcess)->GetRHIShader())
		{
			customLiquidMaterial = assigned;
		}
	}
	if (const MaterialInterface* sharedMat = ResolveSharedWaterMaterial(world, primaryFluid))
	{
		const vec3 absorption = glm::max(sharedMat->GetParameter<vec3>("Absorption", vec3(0.35f, 0.07f, 0.03f)), vec3(0.0f));
		const f32 backscattering = std::max(sharedMat->GetParameter<f32>("Backscattering", 0.002f), 0.0f);
		const vec3 scatterTint = glm::max(sharedMat->GetParameter<vec3>("ScatterTint", vec3(1.0f)), vec3(0.0f));
		const f32 roughness = std::clamp(sharedMat->GetParameter<f32>("Roughness", 0.06f), 0.01f, 0.8f);
		params.LiquidAbsorption = vec4(absorption, backscattering);
		params.LiquidScatterTintAndRoughness = vec4(scatterTint, roughness);
		if (const Texture* foamTex = sharedMat->GetTextureBySlot(1))
			liquidFoamMap = foamTex->GetRHITexture();
	}

	const LightComponent* primaryLight = nullptr;
	bool wantsDirectionalShadow = false;
	const uint32 shadowFlags = static_cast<uint32>(ELightFlags::CastShadows | ELightFlags::UseInDeferredRendering);
	for (auto [entity, light] : world.view<LightComponent>().each())
	{
		if (light.LightType != ELightType::Directional || !IsComponentEnabled(world, entity, light))
			continue;
		const auto gpu = light.GetGPULightDesc();
		if (!gpu || (primaryLight && (gpu->PackedFlags & shadowFlags) != shadowFlags))
			continue;
		primaryLight = &light;
		params.LightDirectionAndIntensity = vec4(-gpu->Direction, glm::max(gpu->Intensity, 0.0f));
		params.LightColor = vec4(gpu->Color, 0.0f);
		wantsDirectionalShadow = (gpu->PackedFlags & shadowFlags) == shadowFlags;
		if (wantsDirectionalShadow)
			break;
	}

	CameraBuffer liquidCamera = sceneCamera;
	liquidCamera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
	liquidCamera.foliageWind.directionSpeedStrength = ReadSceneWindMotion(FindSceneWind(world));

	liquidPass->SetColorAttachments({ colorName });
	liquidPass->SetPrePassCopy(colorName, m_LiquidSceneCopyTargetName);
	liquidPass->SetEnabled(true);

	const std::wstring copyName = m_LiquidSceneCopyTargetName;
	const std::wstring posName = passes.LightingInputs[4];
	const std::wstring normalName = passes.LightingInputs[1];
	const std::wstring diffuseName = passes.LightingInputs[0];
	const std::wstring translucentName = GetTranslucentDepthRTName();
	const std::wstring shadowName = wantsDirectionalShadow ? passes.LightingInputs[6] : std::wstring{};
	const ETextureFormat colorFormat = colorTarget->GetFormat();

	Renderer::Get().SubmitCustomCommand(
		[this, compositePipeline, copyName, posName, normalName, diffuseName, translucentName, shadowName,
			liquidCamera, params, liquidFoamMap, scene, customLiquidMaterial, colorFormat]
		(f32 dt, RenderPass*) mutable -> EResult
		{
			auto& rtm = RenderTargetManager::Get();
			const auto* src = rtm.GetRenderTarget(copyName);
			const auto* pos = rtm.GetRenderTarget(posName);
			const auto* diffuse = rtm.GetRenderTarget(diffuseName);
			auto* rhiLocal = Renderer::Get().GetRHI();
			if (!rhiLocal || !src || !src->GetTexture() || !pos || !pos->GetTexture() || !diffuse || !diffuse->GetTexture() || !scene)
				return EResult::Success;

			constexpr uint32 slot = MAX_MATERIAL_TEXTURE_SLOTS;

			// 1. GPU 입자 유체(PBF) 시뮬레이션 + 3D SDF / SSFR 생성
			m_ParticleFluidManager.SimulateFrame(rhiLocal, scene->GetRegistry(), liquidCamera.cameraPosition, dt, liquidCamera.time);
			const auto& activeLiquids = m_ParticleFluidManager.GetActiveVolumes();
			uint32 sdfCount = 0u;
			for (const auto& view : activeLiquids)
			{
				if (view.SurfaceMode == EParticleFluidSurfaceMode::ScreenSpaceFluid)
					continue;
				if (sdfCount >= PBF_MAX_ACTIVE_VOLUMES)
					break;
				auto& dst = params.LiquidVolumes[sdfCount++];
				dst.WorldToLocal = view.WorldToLocal;
				dst.BoundsAndRadius = vec4(view.BoundsHalfExtents, view.ParticleRadius);
				dst.ColorAndAeration = vec4(view.LiquidColor, view.EffectiveAeration);
			}
			params.ParticleFluidCount = sdfCount;

			if (m_ParticleFluidManager.RenderScreenSpaceFluid(
				rhiLocal, liquidCamera.viewMatrix, liquidCamera.viewProjMatrix, liquidCamera.projMatrix[1][1], src->GetWidth(), src->GetHeight()))
			{
				params.SsfrEnabled = 1u;
				params.SsfrLiquidColor = vec4(m_ParticleFluidManager.GetSsfrLiquidColor(), 1.0f);
				params.SsfrAppearance = vec4(m_ParticleFluidManager.GetSsfrAerationStrength(), 0.0f, 0.0f, 0.0f);
			}

			const auto* translucent = translucentName.empty() ? nullptr : rtm.GetRenderTarget(translucentName);
			auto* translucentDepth = translucent ? translucent->GetTexture() : nullptr;
			params.LightColor.w = translucentDepth ? 1.0f : 0.0f;

			auto* shadow = !shadowName.empty() ? rtm.GetRenderTarget(shadowName) : nullptr;
			auto* shadowTexture = src->GetTexture();
			const auto* shadowOutput = Renderer::Get().GetProducedDirectionalShadowDepth(shadowName);
			if (shadow && shadow->GetTexture() && shadowOutput)
			{
				const auto& shadowData = shadowOutput->Data;
				for (uint32 i = 0; i < MAX_SHADOW_CASCADES; ++i)
					params.ShadowMatrices[i] = shadowData.LightViewProjMatrices[i];
				params.ShadowSplitsAndBias = vec4(vec3(shadowData.CascadeSplits), shadowData.ShadowParams.x);
				shadowTexture = shadow->GetTexture();
			}

			SamplerDesc pointDesc{};
			pointDesc.MinFilter = pointDesc.MagFilter = pointDesc.MipFilter = ESamplerFilter::Point;
			pointDesc.AddressU = pointDesc.AddressV = pointDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(pointDesc);

			const WaterViewBinding* water = &m_WaterView;
			auto* aerialLut = m_AerialPerspectiveLut.Texture;
			bool waterLightingBound = false;
			if (sampler && !water->Constants.empty() &&
				IsSuccess(rhiLocal->BindConstantBuffer(water->Constants.data(), static_cast<uint32>(water->Constants.size()), 3)) &&
				(!water->Prefiltered || IsSuccess(rhiLocal->BindTextureSampler(water->Prefiltered, sampler, slot + 11u))) &&
				(!water->SkyViewLut || IsSuccess(rhiLocal->BindTextureSampler(water->SkyViewLut, sampler, slot + 14u))) &&
				(!aerialLut || IsSuccess(rhiLocal->BindTextureSampler(aerialLut, sampler, slot + 16u))) &&
				(!water->RaytracedReflection || IsSuccess(rhiLocal->BindTextureSampler(water->RaytracedReflection, sampler, slot + 19u))))
			{
				waterLightingBound = true;
			}
			params.SsfrLiquidColor.w = waterLightingBound ? 1.0f : 0.0f;

			// 거품 텍스처(t1/s0, space1) 및 선형 클램프 샘플러(s1, space1) 공유 바인딩
			SamplerDesc wrapDesc{};
			wrapDesc.MinFilter = wrapDesc.MagFilter = wrapDesc.MipFilter = ESamplerFilter::Linear;
			wrapDesc.AddressU = wrapDesc.AddressV = wrapDesc.AddressW = ESamplerAddressMode::Wrap;
			if (auto* wrapSampler = SamplerManager::Get().GetOrCreateSampler(wrapDesc))
				rhiLocal->BindMaterialSampler(wrapSampler, 0u);
			rhiLocal->BindTexture(liquidFoamMap, 1u);

			SamplerDesc fluidSamplerDesc{};
			fluidSamplerDesc.MinFilter = fluidSamplerDesc.MagFilter = fluidSamplerDesc.MipFilter = ESamplerFilter::Linear;
			fluidSamplerDesc.AddressU = fluidSamplerDesc.AddressV = fluidSamplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* fluidSampler = SamplerManager::Get().GetOrCreateSampler(fluidSamplerDesc);
			if (!fluidSampler || IsFailure(rhiLocal->BindMaterialSampler(fluidSampler, 1u)))
			{
				params.ParticleFluidCount = 0u;
				params.SsfrEnabled = 0u;
			}
			else
			{
				if (params.ParticleFluidCount > 0u)
				{
					bool liquidBound = true;
					uint32 bindIdx = 0u;
					for (const auto& view : activeLiquids)
					{
						if (view.SurfaceMode == EParticleFluidSurfaceMode::ScreenSpaceFluid)
							continue;
						if (bindIdx >= params.ParticleFluidCount)
							break;
						liquidBound = liquidBound && view.SdfVolumeSRV &&
							IsSuccess(rhiLocal->BindTexture(view.SdfVolumeSRV, slot + 9u + bindIdx));
						++bindIdx;
					}
					if (!liquidBound)
						params.ParticleFluidCount = 0u;
				}
				if (params.SsfrEnabled != 0u)
				{
					auto* ssfrDepth = m_ParticleFluidManager.GetSsfrDepthSRV();
					auto* ssfrThick = m_ParticleFluidManager.GetSsfrThicknessSRV();
					auto* ssfrFoam = m_ParticleFluidManager.GetSsfrFoamSRV();
					auto* ssfrAttr = m_ParticleFluidManager.GetSsfrAttrSRV();
					if (!ssfrDepth || !ssfrThick || !ssfrFoam || !ssfrAttr ||
						IsFailure(rhiLocal->BindTexture(ssfrDepth, slot + 12u)) ||
						IsFailure(rhiLocal->BindTexture(ssfrThick, slot + 13u)) ||
						IsFailure(rhiLocal->BindTexture(ssfrFoam, slot + 15u)) ||
						IsFailure(rhiLocal->BindTexture(ssfrAttr, slot + 17u)))
					{
						params.SsfrEnabled = 0u;
					}
				}
				if (params.SsfrEnabled == 0u)
				{
					rhiLocal->BindTexture(pos->GetTexture(), slot + 12u);
					rhiLocal->BindTexture(src->GetTexture(), slot + 17u);
				}
			}

			const bool ssfrReady = (params.SsfrEnabled != 0u);
			const bool useCustomLiquidGraph = (customLiquidMaterial != nullptr && ssfrReady);
			if (useCustomLiquidGraph)
				params.SsfrEnabled = 0u;

			EResult drawResult = EResult::Success;
			const bool commonBound = sampler &&
				IsSuccess(rhiLocal->BindTextureSampler(src->GetTexture(), sampler, slot)) &&
				IsSuccess(rhiLocal->BindTextureSampler(pos->GetTexture(), sampler, slot + 1u)) &&
				IsSuccess(rhiLocal->BindTextureSampler(diffuse->GetTexture(), sampler, slot + 2u)) &&
				IsSuccess(rhiLocal->BindTextureSampler(shadowTexture, sampler, slot + 3u)) &&
				IsSuccess(rhiLocal->BindTextureSampler(translucentDepth ? translucentDepth : pos->GetTexture(), sampler, slot + 4u));

			// 2. 3D 액체 SDF / SSFR 합성 풀스크린 드로우 (빈 픽셀은 discard로 HdrColor 원본 보존)
			if (commonBound && (params.ParticleFluidCount > 0u || params.SsfrEnabled != 0u))
			{
				if (IsSuccess(rhiLocal->BindConstantBuffer(&liquidCamera, sizeof(liquidCamera), 0)) &&
					IsSuccess(rhiLocal->BindConstantBuffer(&params, sizeof(params), 2)) &&
					IsSuccess(rhiLocal->BindPipeline(compositePipeline)))
				{
					drawResult = rhiLocal->Draw(3);
				}
				else
				{
					drawResult = EResult::Fail;
				}
			}
			else if (!commonBound && !m_LiquidFailureLogged)
			{
				ENGINE_LOG_ERROR("Pre-TAA LiquidSurfacePass common texture binding failed.");
				m_LiquidFailureLogged = true;
			}

			// 3. 하이브리드 폭포 코어 수막 리본 드로우 (AtmosphereEffect가 뒤에서 안개를 1회 처리하므로 FogSettings=0)
			if (commonBound && IsSuccess(drawResult))
			{
				if (auto* corePipe = m_ParticleFluidManager.GetCoreSheetDrawPipeline())
				{
					struct CoreSheetParams
					{
						vec4 EmitWorldAndHalfWidth;
						vec4 AxisXAndThickness;
						vec4 VelWorldAndFallTime;
						vec4 AccelWorldAndOpacity;
						vec4 AbsorptionAndBackscatter;
						vec4 ScatterTintAndRoughness;
						vec4 FogSettings;
						vec4 FogColorAndWaterFlag;
						vec4 SunDirAndIntensity;
						vec4 SunColorAndTranslucent;
						vec4 ScrollAndWaterY;
					};
					static_assert(sizeof(CoreSheetParams) == 176);

					for (const auto& view : activeLiquids)
					{
						if (!view.EnableCoreSheet || view.CoreSheetOpacity <= 0.005f)
							continue;
						CoreSheetParams cs{};
						cs.EmitWorldAndHalfWidth = vec4(view.CoreEmitWorld, view.CoreHalfWidth);
						cs.AxisXAndThickness = vec4(view.CoreAxisX, view.CoreThickness);
						cs.VelWorldAndFallTime = vec4(view.CoreVelWorld, view.CoreFallTime);
						cs.AccelWorldAndOpacity = vec4(view.CoreAccelWorld, view.CoreSheetOpacity);
						cs.AbsorptionAndBackscatter = params.LiquidAbsorption;
						cs.ScatterTintAndRoughness = params.LiquidScatterTintAndRoughness;
						cs.FogSettings = vec4(0.0f);
						cs.FogColorAndWaterFlag = vec4(0.0f, 0.0f, 0.0f, waterLightingBound ? 1.0f : 0.0f);
						cs.SunDirAndIntensity = params.LightDirectionAndIntensity;
						cs.SunColorAndTranslucent = params.LightColor;
						cs.ScrollAndWaterY = vec4(
							view.CoreSheetScrollSpeed,
							view.CoreWaterY,
							ssfrReady ? 1.0f : -1.0f,
							1.0f);

						if (IsSuccess(rhiLocal->BindPipeline(corePipe)) &&
							IsSuccess(rhiLocal->BindConstantBuffer(&liquidCamera, sizeof(liquidCamera), 0)) &&
							IsSuccess(rhiLocal->BindConstantBuffer(&cs, sizeof(cs), 2)))
						{
							drawResult = rhiLocal->Draw(12u * 24u * 6u);
						}
					}
				}
			}

			// 4. 전용 GPU Whitewater(Splash + Mist) 소프트 빌보드 드로우
			if (commonBound && IsSuccess(drawResult))
			{
				if (auto* wwPipe = m_ParticleFluidManager.GetWhitewaterDrawPipeline())
				{
					struct WhitewaterDrawParams
					{
						vec4 AbsorptionAndBackscatter;
						vec4 FogSettings;
						vec4 FogColorAndWaterFlag;
						vec4 SunDirAndIntensity;
						vec4 SunColorAndTranslucent;
					};
					static_assert(sizeof(WhitewaterDrawParams) == 80);

					WhitewaterDrawParams wwDraw{};
					wwDraw.AbsorptionAndBackscatter = params.LiquidAbsorption;
					wwDraw.FogSettings = vec4(0.0f);
					wwDraw.FogColorAndWaterFlag = vec4(0.0f, 0.0f, 0.0f, waterLightingBound ? 2.0f : -2.0f);
					wwDraw.SunDirAndIntensity = params.LightDirectionAndIntensity;
					wwDraw.SunColorAndTranslucent = params.LightColor;

					auto* splashFb = m_ParticleFluidManager.GetWhitewaterSplashFlipbookSRV();
					auto* mistFb = m_ParticleFluidManager.GetWhitewaterMistFlipbookSRV();
					rhiLocal->BindTexture(splashFb, 2u);
					rhiLocal->BindTexture(mistFb, 3u);

					for (const auto& view : activeLiquids)
					{
						if (!view.WhitewaterBuffer || view.WhitewaterCount == 0u)
							continue;
						if (IsSuccess(rhiLocal->BindPipeline(wwPipe)) &&
							IsSuccess(rhiLocal->BindConstantBuffer(&liquidCamera, sizeof(liquidCamera), 0)) &&
							IsSuccess(rhiLocal->BindConstantBuffer(&wwDraw, sizeof(wwDraw), 2)) &&
							IsSuccess(rhiLocal->BindInstanceBuffer(view.WhitewaterBuffer, 0u)))
						{
							drawResult = rhiLocal->Draw(view.WhitewaterCount * 6u);
						}
					}

					rhiLocal->BindTexture(nullptr, 2u);
					rhiLocal->BindTexture(nullptr, 3u);
				}
			}

			// 5. 커스텀 PostProcess 셰이더 그래프 액체 머티리얼 오버레이
			if (commonBound && IsSuccess(drawResult) && useCustomLiquidGraph)
			{
				Shader* vs = customLiquidMaterial->GetVertexShader(ERenderPassType::PostProcess);
				if (!vs) vs = ResourceManager::Get().GetResourceHandle<Shader>(L"FullscreenQuadVS").Get();
				Shader* ps = customLiquidMaterial->GetPixelShader(ERenderPassType::PostProcess);
				if (vs && vs->GetRHIShader() && ps && ps->GetRHIShader())
				{
					RHIPipelineDesc pd{};
					pd.pipelineType = EPipelineType::Graphics;
					pd.vertexShader = vs->GetRHIShader();
					pd.pixelShader = ps->GetRHIShader();
					pd.colorAttachmentCount = 1u;
					pd.colorAttachmentFormats[0] = colorFormat;
					pd.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
					pd.depthStencilState.depthTestEnable = false;
					pd.depthStencilState.depthWriteEnable = false;
					pd.topology = ETopology::TriangleList;
					pd.cullMode = ECullMode::None;
					pd.blendState = BlendState(EBlendMode::AlphaBlend);
					if (auto* customPipe = PipelineManager::Get().GetOrCreatePipeline(pd))
					{
						SamplerDesc customLiquidSamplerDesc{};
						customLiquidSamplerDesc.MinFilter = customLiquidSamplerDesc.MagFilter = customLiquidSamplerDesc.MipFilter = ESamplerFilter::Linear;
						customLiquidSamplerDesc.AddressU = customLiquidSamplerDesc.AddressV = customLiquidSamplerDesc.AddressW = ESamplerAddressMode::Clamp;
						auto* customLiquidSampler = SamplerManager::Get().GetOrCreateSampler(customLiquidSamplerDesc);
						const auto* normalTarget = normalName.empty() ? nullptr : rtm.GetRenderTarget(normalName);
						if (IsSuccess(rhiLocal->BindPipeline(customPipe)) &&
							IsSuccess(rhiLocal->BindConstantBuffer(&liquidCamera, sizeof(liquidCamera), 0)) &&
							IsSuccess(customLiquidMaterial->Bind(2)) &&
							(!customLiquidSampler || IsSuccess(rhiLocal->BindMaterialSampler(customLiquidSampler, 1u))) &&
							IsSuccess(rhiLocal->BindTextureSampler(src->GetTexture(), sampler, slot)) &&
							IsSuccess(rhiLocal->BindTextureSampler(pos->GetTexture(), sampler, slot + 1u)) &&
							IsSuccess(normalTarget && normalTarget->GetTexture()
								? rhiLocal->BindTextureSampler(normalTarget->GetTexture(), sampler, slot + 2u)
								: rhiLocal->BindTexture(nullptr, slot + 2u)))
						{
							drawResult = rhiLocal->Draw(3);
						}
					}
				}
			}

			// 바인딩 정리 (후속 패스 슬롯 오염 및 UAV 전이 충돌 방지)
			if (params.ParticleFluidCount > 0u)
			{
				for (uint32 i = 0; i < PBF_MAX_ACTIVE_VOLUMES; ++i)
					rhiLocal->BindTexture(nullptr, slot + 9u + i);
			}
			rhiLocal->BindTexture(nullptr, 1u);
			rhiLocal->BindTexture(nullptr, slot + 11u);
			rhiLocal->BindTexture(nullptr, slot + 12u);
			rhiLocal->BindTexture(nullptr, slot + 13u);
			rhiLocal->BindTexture(nullptr, slot + 14u);
			rhiLocal->BindTexture(nullptr, slot + 15u);
			rhiLocal->BindTexture(nullptr, slot + 16u);
			rhiLocal->BindTexture(nullptr, slot + 17u);
			rhiLocal->BindTexture(nullptr, slot + 19u);
			return EResult::Success;
		}, m_LiquidSurfacePassID);
}
