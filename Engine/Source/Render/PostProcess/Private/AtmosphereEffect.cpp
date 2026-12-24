#include "AtmosphereEffect.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "LightComponent.h"
#include "LightManager.h"
#include "LocalFogVolumeComponent.h"
#include "MaterialInterface.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "PostProcessPipeline.h"
#include "Renderer.h"
#include "RenderTargetManager.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "Scene.h"
#include "SceneEnvironment.h"
#include "Shader.h"
#include "SkyAtmosphereComponent.h"
#include "TimeManager.h"
#include "RenderDomainHooks.h"
#include "WorldTransformComponent.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
	constexpr uint32 MaxLocalFogVolumes = 8;

	struct LocalFogData
	{
		vec4 CenterAndRadius{ 0.0f };
		vec4 ColorAndDensity{ 0.0f };
		vec4 Falloff{ 0.0f };
	};
	static_assert(sizeof(LocalFogData) == 48);

	struct FluidVolumeData
	{
		mat4 WorldToLocal{ 1.0f };
		vec4 BoundsAndDensity{ 4.0f, 4.0f, 4.0f, 0.0f }; // xyz: BoundsHalfExtents, w: DensityScale
		vec4 ColorAndGrid{ 0.75f, 0.78f, 0.82f, 48.0f }; // rgb: FogColor, w: GridDimension
	};
	static_assert(sizeof(FluidVolumeData) == 96);

	struct LiquidVolumeData
	{
		mat4 WorldToLocal{ 1.0f };
		vec4 BoundsAndRadius{ 8.0f, 10.0f, 8.0f, 0.08f }; // xyz: BoundsHalfExtents, w: ParticleRadius
		vec4 ColorAndMode{ 0.12f, 0.42f, 0.52f, 1.0f };   // rgb: LiquidColor, w: SurfaceMode
	};
	static_assert(sizeof(LiquidVolumeData) == 96);

	struct AtmosphereParams
	{
		vec4 FogSettings{ 0.0f }; // 밀도, 높이, 높이 감쇠, 최대 거리
		vec4 FogColorAndScattering{ 0.0f };
		vec4 LightDirectionAndIntensity{ 0.0f };
		vec4 LightColor{ 0.0f }; // RGB는 방향광 색상, W는 반투명 깊이 사용 여부
		vec4 Flare{ 0.0f }; // 태양 UV, 강도, 화면 종횡비
		vec4 FlareColorAndRadius{ 0.0f };
		mat4 ShadowMatrices[MAX_SHADOW_CASCADES]{};
		vec4 ShadowSplitsAndBias{ 0.0f };
		uint32 LocalFogCount = 0;
		uint32 UnderwaterEnabled = 0;
		f32 GlobalFogNoiseStrength = 0.0f;
		f32 GlobalFogWindInfluence = 1.0f;
		LocalFogData LocalFogVolumes[MaxLocalFogVolumes]{};
		Engine::UnderwaterViewData Underwater;
		// 기존 816바이트 ABI 보존 후 오프셋 816부터 3D GPU 유체 연기 볼륨 메타데이터 확장
		uint32 FluidVolumeCount = 0;
		uint32 _FluidPad[3]{};
		FluidVolumeData FluidVolumes[Engine::MAX_ACTIVE_FLUID_VOLUMES]{};
		// 오프셋 1216부터 GPU 입자 유체(PBF) 3D SDF 액체 볼륨 메타데이터 확장
		uint32 ParticleFluidCount = 0;
		uint32 SsfrEnabled = 0;
		uint32 _LiquidPad[2]{};
		LiquidVolumeData LiquidVolumes[Engine::PBF_MAX_ACTIVE_VOLUMES]{};
		vec4 SsfrLiquidColor{ 0.12f, 0.42f, 0.52f, 0.0f }; // w: 1이면 WaterLightingData + 하늘 IBL 바인딩 활성
		// 오프셋 1440부터 호수 WaterMaterial 공용 광학 계수(방안 A)
		vec4 LiquidAbsorption{ 0.35f, 0.07f, 0.03f, 0.002f }; // rgb: Absorption(1/m), w: Backscattering(1/m)
		vec4 LiquidScatterTintAndRoughness{ 1.0f, 1.0f, 1.0f, 0.06f }; // rgb: ScatterTint, w: Roughness
	};
	static_assert(MAX_SHADOW_CASCADES == 3);
	static_assert(offsetof(AtmosphereParams, ShadowMatrices) == 96);
	static_assert(offsetof(AtmosphereParams, ShadowSplitsAndBias) == 288);
	static_assert(offsetof(AtmosphereParams, LocalFogCount) == 304 && offsetof(AtmosphereParams, UnderwaterEnabled) == 308);
	static_assert(offsetof(AtmosphereParams, GlobalFogNoiseStrength) == 312);
	static_assert(offsetof(AtmosphereParams, LocalFogVolumes) == 320);
	static_assert(offsetof(AtmosphereParams, Underwater) == 704);
	static_assert(offsetof(AtmosphereParams, FluidVolumeCount) == 816);
	static_assert(offsetof(AtmosphereParams, ParticleFluidCount) == 1216);
	static_assert(offsetof(AtmosphereParams, LiquidAbsorption) == 1440 && sizeof(AtmosphereParams) == 1472);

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

Engine::AtmosphereEffect::AtmosphereEffect()
	: IPostProcessEffect(L"Volumetric Atmosphere", "EFFECT_POST_PROCESS_VOLUMETRIC_ATMOSPHERE")
{
	const auto addFloat = [this](const char* name, f32 value, f32 minValue, f32 maxValue, const char* key)
	{
		m_Parameters.emplace(name, MaterialParameter(EMaterialParameterType::Float, &value, sizeof(value), 0,
			minValue, maxValue, key));
	};
	addFloat("FogDensity", 0.025f, 0.0f, 1.0f, "PROP_POST_PROCESS_ATMOSPHERE_FOG_DENSITY");
	addFloat("FogHeight", 0.0f, -5000.0f, 5000.0f, "PROP_POST_PROCESS_ATMOSPHERE_FOG_HEIGHT");
	addFloat("HeightFalloff", 0.15f, 0.0f, 2.0f, "PROP_POST_PROCESS_ATMOSPHERE_HEIGHT_FALLOFF");
	addFloat("MaxDistance", 80.0f, 1.0f, 1000.0f, "PROP_POST_PROCESS_ATMOSPHERE_MAX_DISTANCE");
	addFloat("SunScattering", 0.35f, 0.0f, 2.0f, "PROP_POST_PROCESS_ATMOSPHERE_SUN_SCATTERING");
	addFloat("FlareIntensity", 0.15f, 0.0f, 2.0f, "PROP_POST_PROCESS_ATMOSPHERE_FLARE_INTENSITY");
	addFloat("FogNoiseStrength", 0.0f, 0.0f, 1.0f, "PROP_POST_PROCESS_ATMOSPHERE_FOG_NOISE_STRENGTH");
	addFloat("FogWindInfluence", 1.0f, 0.0f, 4.0f, "PROP_POST_PROCESS_ATMOSPHERE_FOG_WIND_INFLUENCE");
	const vec3 color(0.67f, 0.75f, 0.81f);
	m_Parameters.emplace("FogColor", MaterialParameter(EMaterialParameterType::Float3, &color, sizeof(color),
		0, 0.0f, 1.0f, "PROP_POST_PROCESS_ATMOSPHERE_FOG_COLOR", true));
}

void Engine::AtmosphereEffect::Initialize(const wstring&)
{
	const auto* rhi = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
	if (!rhi || !rhi->GetCapabilities().SupportsAdvancedDeferredPasses)
	{
		ENGINE_LOG_WARN("Atmosphere post-process requires AdvancedDeferredPasses capability; skipping.");
		return;
	}

	auto& resources = ResourceManager::Get();
	const auto vs = resources.GetResourceHandle<Shader>(L"FullscreenQuadVS");
	auto ps = resources.GetResourceHandle<Shader>(L"PostProcess_AtmospherePS");
	if (!ps.Get())
	{
		const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
		ShaderDesc desc{};
		desc.Key = L"PostProcess_AtmospherePS";
		PopulateShaderDescBinaryPaths(desc, PlatformPath::GetEngineResourceRoot() / "Shader" / "bin", L"postProcessAtmospherePS.cso", rhiType);
		desc.shaderType = EShaderType::Fragment;
		ps = resources.LoadResource<Shader>(&desc);
	}
	if (!vs.Get() || !ps.Get() || !vs->GetRHIShader() || !ps->GetRHIShader())
		return;

	RHIPipelineDesc desc{};
	desc.pipelineType = EPipelineType::Graphics;
	desc.vertexShader = vs->GetRHIShader();
	desc.pixelShader = ps->GetRHIShader();
	desc.colorAttachmentCount = 1;
	desc.colorAttachmentFormats[0] = PostProcessPipeline::HdrFormat;
	desc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	desc.depthStencilState.depthTestEnable = false;
	desc.depthStencilState.depthWriteEnable = false;
	desc.topology = ETopology::TriangleList;
	desc.cullMode = ECullMode::None;
	desc.blendState = BlendState(EBlendMode::None);
	m_Pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
}

void Engine::AtmosphereEffect::SetFloat(const string& name, f32 value)
{
	const auto param = m_Parameters.find(name);
	if (param == m_Parameters.end() || param->second.type != EMaterialParameterType::Float || !std::isfinite(value))
		return;
	value = glm::clamp(value, param->second.minValue, param->second.maxValue);
	std::memcpy(param->second.data.data(), &value, sizeof(value));
}

void Engine::AtmosphereEffect::SetFloat3(const string& name, const vec3& value)
{
	const auto param = m_Parameters.find(name);
	if (param == m_Parameters.end() || param->second.type != EMaterialParameterType::Float3 ||
		!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z))
		return;
	const vec3 color = glm::clamp(value, vec3(0.0f), vec3(1.0f));
	std::memcpy(param->second.data.data(), &color, sizeof(color));
}

void Engine::AtmosphereEffect::ResetParameter(const string& name)
{
	if (const auto param = m_Parameters.find(name); param != m_Parameters.end())
		param->second.data = param->second.defaultValue;
}

void Engine::AtmosphereEffect::ResetAllParameters()
{
	for (auto& [name, param] : m_Parameters)
		param.data = param.defaultValue;
}

Engine::f32 Engine::AtmosphereEffect::ReadFloat(const char* name) const
{
	f32 value{};
	std::memcpy(&value, m_Parameters.at(name).data.data(), sizeof(value));
	return value;
}

Engine::EResult Engine::AtmosphereEffect::SubmitPass(f32 dt, RenderPassID passID, const wstring& sourceRT)
{
	if (!m_Pipeline || !m_Pipeline->GetNativeHandle() || !m_Inputs || !m_Inputs->IsValid() || !m_Inputs->SourceScene)
		return EResult::Fail;

	auto& targets = RenderTargetManager::Get();
	const auto* src = targets.GetRenderTarget(sourceRT);
	const auto* pos = targets.GetRenderTarget(m_Inputs->PositionRT);
	const auto* diffuse = targets.GetRenderTarget(m_Inputs->DiffuseRT);
	if (!src || !src->GetTexture() || !src->GetWidth() || !src->GetHeight() ||
		!pos || !pos->GetTexture() || !diffuse || !diffuse->GetTexture())
		return EResult::Fail;

	// 꺼져 있으면 공기 안개·국소 안개·플레어는 그리지 않고 물속 매질만 그린다(SubmitsWhenDisabled).
	const bool enabled = IsEnabled();
	AtmosphereParams params{};
	params.FogSettings = vec4(enabled ? ReadFloat("FogDensity") : 0.0f, ReadFloat("FogHeight"), ReadFloat("HeightFalloff"), ReadFloat("MaxDistance"));
	params.GlobalFogNoiseStrength = enabled ? glm::clamp(ReadFloat("FogNoiseStrength"), 0.0f, 1.0f) : 0.0f;
	params.GlobalFogWindInfluence = enabled ? glm::clamp(ReadFloat("FogWindInfluence"), 0.0f, 4.0f) : 1.0f;
	vec3 fogColor{};
	std::memcpy(&fogColor, m_Parameters.at("FogColor").data.data(), sizeof(fogColor));
	params.FogColorAndScattering = vec4(fogColor, ReadFloat("SunScattering"));

	auto& world = m_Inputs->SourceScene->GetRegistry();
	CameraBuffer camera = m_Inputs->Camera;
	camera.time = static_cast<f32>(TimeManager::Get().GetTotalTime()); // 물 VS와 같은 파도 시각(수면선)
	camera.foliageWind.directionSpeedStrength = ReadSceneWindMotion(FindSceneWind(world));
	const MaterialInterface* waterMaterial = nullptr;
	if (camera.projMatrix[3][3] == 0.0f)
		params.Underwater = ResolveUnderwaterView(world, camera.cameraPosition, &waterMaterial);
	const float immersion = params.Underwater.MinimumAndImmersion.w;
	const bool waterOptics = params.Underwater.ScatterTint.w > 0.5f;
	// 물 표면 광학이면 카메라 점이 물 밖이어도 화면 아래쪽이 잠길 수 있어 켠다. 픽셀별 수면선은 셰이더가 정한다.
	params.UnderwaterEnabled = immersion > 0.0f || waterOptics ? 1u : 0u;
	m_UnderwaterLastFrame = params.UnderwaterEnabled != 0u;
	// R4c 빛줄기·물속 커스틱이 읽는 잔물결 기울기 맵(물 머티리얼 슬롯 0). 없으면 커스틱을 끈다(빈 슬롯에 다른 머티리얼 텍스처가 남아 있을 수 있다).
	const Texture* rippleTexture = waterMaterial ? waterMaterial->GetTextureBySlot(0) : nullptr;
	RHITexture* rippleMap = rippleTexture ? rippleTexture->GetRHITexture() : nullptr;
	if (!rippleMap)
		params.Underwater.Caustics.x = 0.0f;
	if (immersion > 0.0f && FindSceneSky(world) != entt::null)
	{
		const auto sky = ReadSceneCelestialLighting(world);
		const float daylight = glm::smoothstep(-0.14f, 0.31f, sky.SunDirection.y);
		params.Underwater.ScatterColor *= glm::mix(0.24f, 1.0f, daylight);
	}
	// shortcut: keep a camera-independent set of eight volumes until larger scenes need spatial culling.
	if (enabled)
	for (auto [entity, volume, transform] : world.view<const LocalFogVolumeComponent, const WorldTransformComponent>().each())
	{
		if (!IsComponentEnabled(world, entity, volume) || !std::isfinite(volume.Radius) || volume.Radius <= 0.0f ||
			!std::isfinite(volume.Density) || volume.Density <= 0.0f || !std::isfinite(volume.EdgeFalloff) ||
			!std::isfinite(volume.FogColor.x) || !std::isfinite(volume.FogColor.y) || !std::isfinite(volume.FogColor.z))
			continue;

		const auto* flags = world.try_get<FlagComponent>(entity);
		if (flags && (!flags->IsActiveInHierarchy() || HasFlag(flags->effectiveFlags, EEntityFlag::Dead)))
			continue;

		const vec3 center(transform.worldMatrix[3]);
		if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z))
			continue;

		auto& fog = params.LocalFogVolumes[params.LocalFogCount++];
		fog.CenterAndRadius = vec4(center, glm::clamp(volume.Radius, 0.05f, 1000.0f));
		fog.ColorAndDensity = vec4(glm::clamp(volume.FogColor, vec3(0.0f), vec3(1.0f)), glm::min(volume.Density, 2.0f));
		fog.Falloff.x = glm::clamp(volume.EdgeFalloff, 0.01f, 1.0f);
		fog.Falloff.y = std::isfinite(volume.NoiseStrength) ? glm::clamp(volume.NoiseStrength, 0.0f, 1.0f) : 0.0f;
		fog.Falloff.z = std::isfinite(volume.NoiseScale) ? glm::clamp(volume.NoiseScale, 0.05f, 4.0f) : 0.35f;
		fog.Falloff.w = std::isfinite(volume.WindInfluence) ? glm::clamp(volume.WindInfluence, 0.0f, 4.0f) : 1.0f;
		if (params.LocalFogCount == MaxLocalFogVolumes)
			break;
	}
	const bool hasFluid = !SelectActiveFluidVolumeEntities(world, camera.cameraPosition, MAX_ACTIVE_FLUID_VOLUMES).empty();
	const auto activeParticleFluidEntities = SelectActiveParticleFluidEntities(world, camera.cameraPosition, PBF_MAX_ACTIVE_VOLUMES);
	const bool hasParticleFluid = !activeParticleFluidEntities.empty();
	const bool hasMpmFluid = !SelectActiveMpmViscoelasticEntities(world, camera.cameraPosition, MPM_MAX_ACTIVE_VOLUMES).empty();
	MaterialInterface* customLiquidMaterial = nullptr;
	RHITexture* liquidFoamMap = nullptr;
	if (hasParticleFluid)
	{
		m_ParticleFluidManager.PrepareTerrainHeightmaps(Renderer::Get().GetRHI(), world, camera.cameraPosition);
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
	}
	m_FluidLastFrame = hasFluid;
	m_ParticleFluidLastFrame = hasParticleFluid;
	m_MpmLastFrame = hasMpmFluid;
	const bool hasFog = params.FogSettings.x > 0.0f || params.LocalFogCount != 0u;
	const LightComponent* primaryLight = nullptr;
	bool wantsDirectionalShadow = false;
	// 물속 빛줄기(R4c), 3D 유체 연기 자가 그림자, GPU 입자/MPM 점탄성 유체도 태양 방향광·그림자 맵을 쓴다.
	if ((hasFog && params.FogColorAndScattering.w > 0.0f) || hasFluid || hasParticleFluid || hasMpmFluid || waterOptics)
	{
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
	}

	const f32 flareIntensity = enabled ? ReadFloat("FlareIntensity") : 0.0f;
	if (const auto* sky = flareIntensity > 0.0f ? world.try_get<SkyAtmosphereComponent>(FindSceneSky(world)) : nullptr)
	{
		const auto celestial = ReadSceneCelestialLighting(world);
		const vec3 sun = celestial.SunDirection;
		const vec4 clip = camera.viewProjMatrix * vec4(sun, 0.0f);
		if (sun.y > 0.0f && clip.w > 0.001f)
		{
			const vec2 uv = vec2(clip) / clip.w * vec2(0.5f, -0.5f) + 0.5f;
			const f32 edge = glm::min(glm::min(uv.x, uv.y), glm::min(1.0f - uv.x, 1.0f - uv.y));
			params.Flare = vec4(uv, flareIntensity * glm::smoothstep(0.0f, 0.07f, edge),
				static_cast<f32>(src->GetWidth()) / static_cast<f32>(src->GetHeight()));
			const f32 sunRadius = glm::clamp(std::sqrt(glm::max(sky->SunSize, 0.001f) * 0.5f) *
				std::abs(camera.projMatrix[1][1]) * 0.5f, 0.006f, 0.09f);
			params.FlareColorAndRadius = vec4(celestial.SunColor, sunRadius);
		}
	}
	params.Flare.z *= 1.0f - immersion;
	if (!hasFog && !hasFluid && !hasParticleFluid && !hasMpmFluid && params.Flare.z <= 0.0f && params.UnderwaterEnabled == 0u)
		return EResult::Fail;

	Scene* sourceScene = m_Inputs->SourceScene;
	const wstring shadowName = wantsDirectionalShadow ? m_Inputs->DirectionalShadowRT : wstring{};
	Renderer::Get().SubmitCustomCommand(
		[this, pipeline = m_Pipeline, sourceRT, posName = m_Inputs->PositionRT, normalName = m_Inputs->NormalRT,
			diffuseName = m_Inputs->DiffuseRT, translucentName = m_Inputs->TranslucentDepthRT, shadowName,
			camera, params, water = m_Inputs->Water, rippleMap, liquidFoamMap, sourceScene, dt, hasFluid, hasParticleFluid, hasMpmFluid, customLiquidMaterial]
		(f32, RenderPass*) mutable -> EResult
		{
			auto& targets = RenderTargetManager::Get();
			const auto* src = targets.GetRenderTarget(sourceRT);
			const auto* pos = targets.GetRenderTarget(posName);
			const auto* diffuse = targets.GetRenderTarget(diffuseName);
			if (!src || !src->GetTexture() || !pos || !pos->GetTexture() || !diffuse || !diffuse->GetTexture())
				return EResult::Fail;

			auto* rhi = Renderer::Get().GetRHI();
			constexpr uint32 slot = MAX_MATERIAL_TEXTURE_SLOTS;

			// 3D GPU 유체 연기 시뮬레이션 (씬에 활성 FluidSmokeVolumeComponent가 있을 때만 실행, 없으면 비용 0)
			if (hasFluid && sourceScene)
			{
				m_FluidManager.SimulateFrame(rhi, sourceScene->GetRegistry(), camera.cameraPosition, dt, camera.time);
				const auto& activeFluids = m_FluidManager.GetActiveVolumes();
				const uint32 count = std::min<uint32>(static_cast<uint32>(activeFluids.size()), MAX_ACTIVE_FLUID_VOLUMES);
				params.FluidVolumeCount = count;
				for (uint32 i = 0; i < count; ++i)
				{
					const auto& view = activeFluids[i];
					auto& dst = params.FluidVolumes[i];
					dst.WorldToLocal = view.WorldToLocal;
					dst.BoundsAndDensity = vec4(view.BoundsHalfExtents, view.DensityScale);
					dst.ColorAndGrid = vec4(view.FogColor, static_cast<f32>(view.GridDimension));
				}
			}
			else if (m_FluidManager.GetAllocatedSlotCount() > 0u)
			{
				m_FluidManager.Shutdown();
			}

			// GPU 입자 유체(PBF) 시뮬레이션 + 3D SDF / SSFR 생성 (씬에 활성 ParticleFluidVolumeComponent가 있을 때만 실행)
			if (hasParticleFluid && sourceScene)
			{
				m_ParticleFluidManager.SimulateFrame(rhi, sourceScene->GetRegistry(), camera.cameraPosition, dt, camera.time);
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
					dst.ColorAndMode = vec4(view.LiquidColor, static_cast<f32>(view.SurfaceMode));
				}
				params.ParticleFluidCount = sdfCount;

				if (m_ParticleFluidManager.RenderScreenSpaceFluid(
					rhi, camera.viewMatrix, camera.viewProjMatrix, camera.projMatrix[1][1], src->GetWidth(), src->GetHeight()))
				{
					params.SsfrEnabled = 1u;
					params.SsfrLiquidColor = vec4(m_ParticleFluidManager.GetSsfrLiquidColor(), 1.0f);
				}
			}
			else if (m_ParticleFluidManager.GetAllocatedSlotCount() > 0u)
			{
				m_ParticleFluidManager.Shutdown();
			}

			// GPU MLS-MPM 점탄성 연속체 시뮬레이션 + SSFR 깊이/두께 스무딩 (씬에 활성 MpmViscoelasticComponent가 있을 때만 실행)
			bool hasMpmOverlays = false;
			if (hasMpmFluid && sourceScene)
			{
				hasMpmOverlays = m_MpmManager.SimulateAndRenderSsfr(
					rhi, sourceScene->GetRegistry(), camera.cameraPosition,
					camera.viewMatrix, camera.viewProjMatrix, camera.projMatrix[1][1],
					src->GetWidth(), src->GetHeight(), dt);
			}
			else if (m_MpmManager.GetAllocatedSlotCount() > 0u)
			{
				m_MpmManager.Shutdown();
			}

			const auto* translucent = translucentName.empty() ? nullptr : targets.GetRenderTarget(translucentName);
			auto* translucentDepth = translucent ? translucent->GetTexture() : nullptr;
			params.LightColor.w = translucentDepth ? 1.0f : 0.0f;

			auto* shadow = !shadowName.empty() ? targets.GetRenderTarget(shadowName) : nullptr;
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

			SamplerDesc desc{};
			desc.MinFilter = desc.MagFilter = desc.MipFilter = ESamplerFilter::Point;
			desc.AddressU = desc.AddressV = desc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(desc);
			// 물 표면 아래(R4b) 및 입자 액체 유체(방안 A): 조명 패스가 물 패스에 묶은 것과 같은 물 조명 값(b1)·하늘 큐브(t11)·SkyView LUT(t14, space3).
			const bool wantsWaterLighting = (params.Underwater.ScatterTint.w > 0.5f) || (params.ParticleFluidCount > 0u) || (params.SsfrEnabled != 0u);
			bool waterLightingBound = false;
			if (wantsWaterLighting && sampler && water && !water->Constants.empty() &&
				IsSuccess(rhi->BindConstantBuffer(water->Constants.data(), static_cast<uint32>(water->Constants.size()), 3)) &&
				(!water->Prefiltered || IsSuccess(rhi->BindTextureSampler(water->Prefiltered, sampler, slot + 11))) &&
				(!water->SkyViewLut || IsSuccess(rhi->BindTextureSampler(water->SkyViewLut, sampler, slot + 14))))
			{
				waterLightingBound = true;
			}
			if (params.Underwater.ScatterTint.w > 0.5f && !waterLightingBound)
				params.Underwater.ScatterTint.w = 0.0f;
			params.SsfrLiquidColor.w = waterLightingBound ? 1.0f : 0.0f;
			if (params.Underwater.ScatterTint.w > 0.5f && params.Underwater.Caustics.x > 0.0f)
			{
				// 잔물결 맵은 머티리얼 슬롯 0(t0·s0, space1)에 물 패스와 같은 반복·삼선형 샘플러로 묶는다. 패스 샘플러(s0, space3)와 따로다.
				SamplerDesc rippleDesc{};
				rippleDesc.MinFilter = rippleDesc.MagFilter = rippleDesc.MipFilter = ESamplerFilter::Linear;
				rippleDesc.AddressU = rippleDesc.AddressV = rippleDesc.AddressW = ESamplerAddressMode::Wrap;
				auto* rippleSampler = SamplerManager::Get().GetOrCreateSampler(rippleDesc);
				if (!rippleSampler || IsFailure(rhi->BindTextureSampler(rippleMap, rippleSampler, 0)))
					params.Underwater.Caustics.x = 0.0f;
			}
			// Phase Q2: 호수 머티리얼의 거품 텍스처(슬롯 1, g_WaterFoamCaustics)를 입자 유체 패스에 직접 공유 바인딩
			const bool wantsLiquidFoam = (params.ParticleFluidCount > 0u || params.SsfrEnabled != 0u);
			if (wantsLiquidFoam)
			{
				SamplerDesc wrapDesc{};
				wrapDesc.MinFilter = wrapDesc.MagFilter = wrapDesc.MipFilter = ESamplerFilter::Linear;
				wrapDesc.AddressU = wrapDesc.AddressV = wrapDesc.AddressW = ESamplerAddressMode::Wrap;
				if (auto* wrapSampler = SamplerManager::Get().GetOrCreateSampler(wrapDesc))
					rhi->BindMaterialSampler(wrapSampler, 0u);
				rhi->BindTexture(liquidFoamMap, 1u);
			}
			// 3D 유체 밀도 텍스처(t5..t8, space3) + 3D 액체 SDF(t9..t10, space3) + SSFR(t12,t13,t15,t17, space3) 및 샘플러(s1, space1)
			if (params.FluidVolumeCount > 0u || params.ParticleFluidCount > 0u || params.SsfrEnabled != 0u)
			{
				SamplerDesc fluidSamplerDesc{};
				fluidSamplerDesc.MinFilter = fluidSamplerDesc.MagFilter = fluidSamplerDesc.MipFilter = ESamplerFilter::Linear;
				fluidSamplerDesc.AddressU = fluidSamplerDesc.AddressV = fluidSamplerDesc.AddressW = ESamplerAddressMode::Clamp;
				auto* fluidSampler = SamplerManager::Get().GetOrCreateSampler(fluidSamplerDesc);
				const bool samplerBound = fluidSampler && IsSuccess(rhi->BindMaterialSampler(fluidSampler, 1u));
				if (!samplerBound)
				{
					params.FluidVolumeCount = 0u;
					params.ParticleFluidCount = 0u;
					params.SsfrEnabled = 0u;
				}
				else
				{
					if (params.FluidVolumeCount > 0u)
					{
						const auto& activeFluids = m_FluidManager.GetActiveVolumes();
						bool fluidBound = true;
						for (uint32 i = 0; i < params.FluidVolumeCount && fluidBound; ++i)
						{
							fluidBound = activeFluids[i].DensityTempSRV &&
								IsSuccess(rhi->BindTexture(activeFluids[i].DensityTempSRV, slot + 5u + i));
						}
						if (!fluidBound)
							params.FluidVolumeCount = 0u;
					}
					if (params.ParticleFluidCount > 0u)
					{
						const auto& activeLiquids = m_ParticleFluidManager.GetActiveVolumes();
						bool liquidBound = true;
						uint32 bindIdx = 0u;
						for (const auto& view : activeLiquids)
						{
							if (view.SurfaceMode == EParticleFluidSurfaceMode::ScreenSpaceFluid)
								continue;
							if (bindIdx >= params.ParticleFluidCount)
								break;
							liquidBound = liquidBound && view.SdfVolumeSRV &&
								IsSuccess(rhi->BindTexture(view.SdfVolumeSRV, slot + 9u + bindIdx));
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
							IsFailure(rhi->BindTexture(ssfrDepth, slot + 12u)) ||
							IsFailure(rhi->BindTexture(ssfrThick, slot + 13u)) ||
							IsFailure(rhi->BindTexture(ssfrFoam, slot + 15u)) ||
							IsFailure(rhi->BindTexture(ssfrAttr, slot + 17u)))
						{
							params.SsfrEnabled = 0u;
						}
					}
					if (hasParticleFluid && params.SsfrEnabled == 0u)
					{
						rhi->BindTexture(pos->GetTexture(), slot + 12u);
						rhi->BindTexture(src->GetTexture(), slot + 17u);
					}
				}
			}
			// 방안 B: 커스텀 PostProcess 셰이더 그래프 머티리얼이 지정되면 기본 SSFR 합성을 끄고 뒤이어 커스텀 머티리얼로 덧그린다.
			const bool useCustomLiquidGraph = (customLiquidMaterial != nullptr && params.SsfrEnabled != 0u);
			if (useCustomLiquidGraph)
				params.SsfrEnabled = 0u;

			if (!sampler || IsFailure(rhi->BindTextureSampler(src->GetTexture(), sampler, slot)) ||
				IsFailure(rhi->BindTextureSampler(pos->GetTexture(), sampler, slot + 1)) ||
				IsFailure(rhi->BindTextureSampler(diffuse->GetTexture(), sampler, slot + 2)) ||
				IsFailure(rhi->BindTextureSampler(shadowTexture, sampler, slot + 3)) ||
				IsFailure(rhi->BindTextureSampler(translucentDepth ? translucentDepth : pos->GetTexture(), sampler, slot + 4)) ||
				IsFailure(rhi->BindConstantBuffer(&camera, sizeof(camera), 0)) ||
				IsFailure(rhi->BindConstantBuffer(&params, sizeof(params), 2)) || IsFailure(rhi->BindPipeline(pipeline)))
				return EResult::Fail;
			EResult drawResult = rhi->Draw(3);

			// Phase Q6: 하이브리드 폭포 코어 수막 리본 드로우 (Vertex Buffer 없이 SV_VertexID 12x24 곡면 리본)
			if (IsSuccess(drawResult) && hasParticleFluid)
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

					for (const auto& view : m_ParticleFluidManager.GetActiveVolumes())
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
						cs.FogSettings = params.FogSettings;
						cs.FogColorAndWaterFlag = vec4(vec3(params.FogColorAndScattering), waterLightingBound ? 1.0f : 0.0f);
						cs.SunDirAndIntensity = params.LightDirectionAndIntensity;
						cs.SunColorAndTranslucent = params.LightColor;
						const f32 coreSunScatter = std::clamp(params.FogColorAndScattering.w, 0.0f, 4.0f);
						cs.ScrollAndWaterY = vec4(
							view.CoreSheetScrollSpeed,
							view.CoreWaterY,
							params.SsfrEnabled != 0u ? 1.0f : -1.0f,
							1.0f + coreSunScatter);

						if (IsSuccess(rhi->BindPipeline(corePipe)) &&
							IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(camera), 0)) &&
							IsSuccess(rhi->BindConstantBuffer(&cs, sizeof(cs), 2)))
						{
							drawResult = rhi->Draw(12u * 24u * 6u);
						}
					}
				}
			}

			// Phase Q3/Q5: 전용 GPU Whitewater(Splash 물보라 + Mist 물안개) 소프트 빌보드 드로우 (4x4 Sub-UV 플립북 공유)
			if (IsSuccess(drawResult) && hasParticleFluid)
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

					const f32 sunScattering = std::clamp(params.FogColorAndScattering.w, 0.0f, 4.0f);
					WhitewaterDrawParams wwDraw{};
					wwDraw.AbsorptionAndBackscatter = params.LiquidAbsorption;
					wwDraw.FogSettings = params.FogSettings;
					wwDraw.FogColorAndWaterFlag = vec4(
						vec3(params.FogColorAndScattering),
						waterLightingBound ? (2.0f + sunScattering) : (-2.0f - sunScattering));
					wwDraw.SunDirAndIntensity = params.LightDirectionAndIntensity;
					wwDraw.SunColorAndTranslucent = params.LightColor;

					auto* splashFb = m_ParticleFluidManager.GetWhitewaterSplashFlipbookSRV();
					auto* mistFb = m_ParticleFluidManager.GetWhitewaterMistFlipbookSRV();
					rhi->BindTexture(splashFb, 2u);
					rhi->BindTexture(mistFb, 3u);

					for (const auto& view : m_ParticleFluidManager.GetActiveVolumes())
					{
						if (!view.WhitewaterBuffer || view.WhitewaterCount == 0u)
							continue;
						if (IsSuccess(rhi->BindPipeline(wwPipe)) &&
							IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(camera), 0)) &&
							IsSuccess(rhi->BindConstantBuffer(&wwDraw, sizeof(wwDraw), 2)) &&
							IsSuccess(rhi->BindInstanceBuffer(view.WhitewaterBuffer, 0u)))
						{
							drawResult = rhi->Draw(view.WhitewaterCount * 6u);
						}
					}

					rhi->BindTexture(nullptr, 2u);
					rhi->BindTexture(nullptr, 3u);
				}
			}

			if (IsSuccess(drawResult) && useCustomLiquidGraph)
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
					pd.colorAttachmentCount = 1;
					pd.colorAttachmentFormats[0] = PostProcessPipeline::HdrFormat;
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
						const auto* normalTarget = normalName.empty() ? nullptr : targets.GetRenderTarget(normalName);
						if (IsSuccess(rhi->BindPipeline(customPipe)) &&
							IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(camera), 0)) &&
							IsSuccess(customLiquidMaterial->Bind(2)) &&
							(!customLiquidSampler || IsSuccess(rhi->BindMaterialSampler(customLiquidSampler, 1u))) &&
							IsSuccess(rhi->BindTextureSampler(src->GetTexture(), sampler, slot)) &&
							IsSuccess(rhi->BindTextureSampler(pos->GetTexture(), sampler, slot + 1)) &&
							IsSuccess(normalTarget && normalTarget->GetTexture()
								? rhi->BindTextureSampler(normalTarget->GetTexture(), sampler, slot + 2)
								: rhi->BindTexture(nullptr, slot + 2)))
						{
							drawResult = rhi->Draw(3);
						}
					}
				}
			}

			if (IsSuccess(drawResult) && hasMpmOverlays)
			{
				(void)m_MpmManager.CompositeOverlays(
					rhi, &camera, sizeof(camera), src->GetTexture(), pos->GetTexture(), translucentDepth,
					water ? water->Prefiltered : nullptr,
					params.LightDirectionAndIntensity, params.LightColor, camera.time);
			}

			if (params.FluidVolumeCount > 0u)
			{
				for (uint32 i = 0; i < MAX_ACTIVE_FLUID_VOLUMES; ++i)
					rhi->BindTexture(nullptr, slot + 5u + i);
			}
			if (params.ParticleFluidCount > 0u)
			{
				for (uint32 i = 0; i < PBF_MAX_ACTIVE_VOLUMES; ++i)
					rhi->BindTexture(nullptr, slot + 9u + i);
			}
			if (wantsLiquidFoam)
				rhi->BindTexture(nullptr, 1u);
			if (params.SsfrEnabled != 0u || useCustomLiquidGraph)
			{
				rhi->BindTexture(nullptr, slot + 12u);
				rhi->BindTexture(nullptr, slot + 13u);
				rhi->BindTexture(nullptr, slot + 15u);
				rhi->BindTexture(nullptr, slot + 17u);
			}
			return drawResult;
		}, passID);
	return EResult::Success;
}
