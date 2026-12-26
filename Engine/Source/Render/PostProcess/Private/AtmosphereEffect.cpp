#include "AtmosphereEffect.h"
#include "ComponentEnable.h"
#include "ConsoleRegistry.h"
#include "FlagComponent.h"
#include "LightComponent.h"
#include "LightManager.h"
#include "LocalFogVolumeComponent.h"
#include "MaterialInterface.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "PostProcessPipeline.h"
#include "RHI.h"
#include "RHITexture.h"
#include "Renderer.h"
#include "RenderTargetManager.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "Scene.h"
#include "SceneEnvironment.h"
#include "Shader.h"
#include "SkyAtmosphereComponent.h"
#include "TimeManager.h"
#include "WorldTransformComponent.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
	constexpr uint32 MaxLocalFogVolumes = 8;
	constexpr uint32 UnderwaterGodRaysGroupSize = 8u;
	constexpr uint32 UnderwaterGodRaysPassSlot = 21u; // t21, space3 (reserved in BINDING_LAYOUT)
	constexpr f32 UnderwaterGodRaysMaxRangeMeters = 60.0f;

	constexpr uint32 UnderwaterFlagSnellsWindow = 1u << 0u;
	constexpr uint32 UnderwaterFlagCaustics = 1u << 1u;
	constexpr uint32 UnderwaterFlagGodRays = 1u << 2u;
	constexpr uint32 UnderwaterFlagGodRaysTexReady = 1u << 3u;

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
		// 오프셋 1216: Feature (5) 수중 비주얼 업그레이드 (Snell's Window / Caustics / Half-Res Temporal God Rays)
		uint32 UnderwaterFeatureFlags = 0u;
		f32 UnderwaterGodRaysIntensity = 1.0f;
		f32 UnderwaterGodRaysMaxRange = UnderwaterGodRaysMaxRangeMeters;
		f32 _UnderwaterPad = 0.0f;
	};
	static_assert(MAX_SHADOW_CASCADES == 3);
	static_assert(offsetof(AtmosphereParams, ShadowMatrices) == 96);
	static_assert(offsetof(AtmosphereParams, ShadowSplitsAndBias) == 288);
	static_assert(offsetof(AtmosphereParams, LocalFogCount) == 304 && offsetof(AtmosphereParams, UnderwaterEnabled) == 308);
	static_assert(offsetof(AtmosphereParams, GlobalFogNoiseStrength) == 312);
	static_assert(offsetof(AtmosphereParams, LocalFogVolumes) == 320);
	static_assert(offsetof(AtmosphereParams, Underwater) == 704);
	static_assert(offsetof(AtmosphereParams, FluidVolumeCount) == 816);
	static_assert(offsetof(AtmosphereParams, UnderwaterFeatureFlags) == 1216);
	static_assert(offsetof(AtmosphereParams, UnderwaterGodRaysIntensity) == 1220);
	static_assert(offsetof(AtmosphereParams, UnderwaterGodRaysMaxRange) == 1224);
	static_assert(sizeof(AtmosphereParams) == 1232);

	// underwaterGodRaysCS.hlsl의 UnderwaterGodRaysParams (b0, space3, RHI CBV slot 2)
	struct UnderwaterGodRaysParams
	{
		mat4 PrevViewProjection{ 1.0f };
		mat4 ShadowMatrices[MAX_SHADOW_CASCADES]{};
		vec4 ShadowSplitsAndBias{ 0.0f };
		vec4 SunDirectionAndIntensity{ 0.0f };
		vec4 SunColorAndScatter{ 0.0f };
		vec4 WaterAbsorptionAndRestY{ 0.0f };
		vec4 WaterSurfaceAndCaustics{ 0.0f };
		vec4 RippleWindAndTile{ 1.0f, 0.0f, 0.04f, 8.0f };
		vec4 PrevCameraPosAndMaxRange{ 0.0f, 0.0f, 0.0f, UnderwaterGodRaysMaxRangeMeters };
		vec4 IntensityAndFlags{ 0.0f };
		uint32 FullWidth = 0u;
		uint32 FullHeight = 0u;
		uint32 HalfWidth = 0u;
		uint32 HalfHeight = 0u;
		uint32 HistoryValid = 0u;
		uint32 FrameIndex = 0u;
		uint32 HasShadowMap = 0u;
		uint32 CausticsEnabled = 0u;
	};
	static_assert(offsetof(UnderwaterGodRaysParams, PrevViewProjection) == 0);
	static_assert(offsetof(UnderwaterGodRaysParams, ShadowMatrices) == 64);
	static_assert(offsetof(UnderwaterGodRaysParams, ShadowSplitsAndBias) == 256);
	static_assert(offsetof(UnderwaterGodRaysParams, SunDirectionAndIntensity) == 272);
	static_assert(offsetof(UnderwaterGodRaysParams, SunColorAndScatter) == 288);
	static_assert(offsetof(UnderwaterGodRaysParams, WaterAbsorptionAndRestY) == 304);
	static_assert(offsetof(UnderwaterGodRaysParams, WaterSurfaceAndCaustics) == 320);
	static_assert(offsetof(UnderwaterGodRaysParams, RippleWindAndTile) == 336);
	static_assert(offsetof(UnderwaterGodRaysParams, PrevCameraPosAndMaxRange) == 352);
	static_assert(offsetof(UnderwaterGodRaysParams, IntensityAndFlags) == 368);
	static_assert(offsetof(UnderwaterGodRaysParams, FullWidth) == 384);
	static_assert(offsetof(UnderwaterGodRaysParams, HistoryValid) == 400);
	static_assert(sizeof(UnderwaterGodRaysParams) == 416);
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

Engine::AtmosphereEffect::~AtmosphereEffect()
{
	Free();
}

void Engine::AtmosphereEffect::Free()
{
	ReleaseGodRaysTargets();
	m_FluidManager.Shutdown();
	m_Pipeline = nullptr;
	m_GodRaysPipeline = nullptr;
	m_GodRaysPipelineUnavailable = false;
}

void Engine::AtmosphereEffect::ResetHistory()
{
	m_GodRaysHistoryValid = false;
	m_GodRaysFrameIndex = 0u;
}

bool Engine::AtmosphereEffect::EnsureGodRaysPipeline(const RHI* rhi)
{
	if (m_GodRaysPipelineUnavailable)
		return false;
	if (m_GodRaysPipeline && m_GodRaysPipeline->GetNativeHandle())
		return true;
	if (!rhi || !rhi->GetCapabilities().SupportsCompute || !rhi->GetCapabilities().SupportsStorageTextures)
	{
		m_GodRaysPipelineUnavailable = true;
		return false;
	}

	auto& resources = ResourceManager::Get();
	auto cs = resources.GetResourceHandle<Shader>(L"PostProcess_UnderwaterGodRaysCS");
	if (!cs.Get())
	{
		const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
		ShaderDesc desc{};
		desc.Key = L"PostProcess_UnderwaterGodRaysCS";
		PopulateShaderDescBinaryPaths(desc, PlatformPath::GetEngineResourceRoot() / "Shader" / "bin", L"underwaterGodRaysCS.cso", rhiType);
		desc.shaderType = EShaderType::Compute;
		cs = resources.LoadResource<Shader>(&desc);
	}
	if (!cs.Get() || !cs->GetRHIShader())
	{
		m_GodRaysPipelineUnavailable = true;
		return false;
	}

	RHIPipelineDesc desc{};
	desc.pipelineType = EPipelineType::Compute;
	desc.computeShader = cs->GetRHIShader();
	m_GodRaysPipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
	if (!m_GodRaysPipeline || !m_GodRaysPipeline->GetNativeHandle())
	{
		m_GodRaysPipelineUnavailable = true;
		return false;
	}
	return true;
}

bool Engine::AtmosphereEffect::EnsureGodRaysTargets(RHI* rhi, uint32 halfWidth, uint32 halfHeight)
{
	if (!rhi || halfWidth == 0u || halfHeight == 0u)
		return false;
	if (m_GodRaysHistory[0] && m_GodRaysHistory[1] && m_GodRaysWidth == halfWidth && m_GodRaysHeight == halfHeight)
		return true;

	ReleaseGodRaysTargets();

	RHITextureDesc desc{};
	desc.width = halfWidth;
	desc.height = halfHeight;
	desc.depth = 1u;
	desc.mipLevels = 1u;
	desc.arraySize = 1u;
	desc.sampleCount = ETextureSampleCount::TextureSampleCount1;
	desc.dimension = ETextureDimension::Texture2D;
	desc.format = ETextureFormat::R16G16B16A16_FLOAT;
	desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;

	m_GodRaysHistory[0] = rhi->CreateTexture(desc);
	m_GodRaysHistory[1] = rhi->CreateTexture(desc);
	if (!m_GodRaysHistory[0] || !m_GodRaysHistory[1])
	{
		ReleaseGodRaysTargets();
		return false;
	}

	m_GodRaysWidth = halfWidth;
	m_GodRaysHeight = halfHeight;
	m_GodRaysWriteIndex = 0u;
	m_GodRaysFrameIndex = 0u;
	m_GodRaysHistoryValid = false;
	return true;
}

void Engine::AtmosphereEffect::ReleaseGodRaysTargets()
{
	Safe_Release(m_GodRaysHistory[0]);
	Safe_Release(m_GodRaysHistory[1]);
	m_GodRaysWidth = 0u;
	m_GodRaysHeight = 0u;
	m_GodRaysWriteIndex = 0u;
	m_GodRaysFrameIndex = 0u;
	m_GodRaysHistoryValid = false;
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
	const bool underwaterImmersed = immersion > 0.001f;
	const auto& console = ConsoleRegistry::Get();
	const bool snellsWindowEnabled = console.GetBool("r.Underwater.SnellsWindow", true);
	const bool causticsEnabled = console.GetBool("r.Underwater.Caustics", true);
	const bool godRaysCvarEnabled = console.GetBool("r.Underwater.GodRays", true);
	const f32 godRaysIntensity = std::clamp(console.GetFloat("r.Underwater.GodRaysIntensity", 1.0f), 0.0f, 4.0f);
	// ZERO-COST ABOVE WATER: immersion <= 0.001f이면 God Rays 타깃 할당 0, 디스패치 0, PS 비용 0.
	const bool wantsGodRays = underwaterImmersed && godRaysCvarEnabled && (godRaysIntensity > 0.001f);

	// 물 표면 광학이면 카메라 점이 물 밖이어도 화면 아래쪽이 잠길 수 있어 켠다. 픽셀별 수면선은 셰이더가 정한다.
	params.UnderwaterEnabled = immersion > 0.0f || waterOptics ? 1u : 0u;
	m_UnderwaterLastFrame = params.UnderwaterEnabled != 0u;
	params.UnderwaterFeatureFlags = 0u;
	if (underwaterImmersed && snellsWindowEnabled)
		params.UnderwaterFeatureFlags |= UnderwaterFlagSnellsWindow;
	if (params.UnderwaterEnabled != 0u && causticsEnabled)
		params.UnderwaterFeatureFlags |= UnderwaterFlagCaustics;
	if (wantsGodRays)
		params.UnderwaterFeatureFlags |= UnderwaterFlagGodRays;
	params.UnderwaterGodRaysIntensity = wantsGodRays ? godRaysIntensity : 0.0f;
	params.UnderwaterGodRaysMaxRange = UnderwaterGodRaysMaxRangeMeters;

	// R4c 빛줄기·물속 커스틱이 읽는 잔물결 기울기 맵(물 머티리얼 슬롯 0). 없으면 절차적 커스틱 폴백이 동작하도록 세기를 0으로 표시한다.
	const Texture* rippleTexture = waterMaterial ? waterMaterial->GetTextureBySlot(0) : nullptr;
	RHITexture* rippleMap = rippleTexture ? rippleTexture->GetRHITexture() : nullptr;
	if (!rippleMap || !causticsEnabled)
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
	m_FluidLastFrame = hasFluid;
	const bool hasFog = params.FogSettings.x > 0.0f || params.LocalFogCount != 0u;
	const LightComponent* primaryLight = nullptr;
	bool wantsDirectionalShadow = false;
	// 물속 빛줄기·커스틱·스넬 창, 3D 유체 연기 자가 그림자도 태양 방향광·그림자 맵을 쓴다.
	if ((hasFog && params.FogColorAndScattering.w > 0.0f) || hasFluid || params.UnderwaterEnabled != 0u)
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
		if (!primaryLight && params.UnderwaterEnabled != 0u && FindSceneSky(world) != entt::null)
		{
			const auto celestial = ReadSceneCelestialLighting(world);
			params.LightDirectionAndIntensity = vec4(celestial.SunDirection, glm::max(celestial.SunIntensity, 0.0f));
			params.LightColor = vec4(celestial.SunColor, 0.0f);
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
	if (!hasFog && !hasFluid && params.Flare.z <= 0.0f && params.UnderwaterEnabled == 0u)
	{
		if (!wantsGodRays && (m_GodRaysHistory[0] || m_GodRaysHistory[1]))
		{
			if (Renderer::Get().IsRenderThreadEnabled())
				Renderer::Get().FlushRenderThread();
			ReleaseGodRaysTargets();
		}
		return EResult::Fail;
	}

	Scene* sourceScene = m_Inputs->SourceScene;
	const wstring shadowName = wantsDirectionalShadow ? m_Inputs->DirectionalShadowRT : wstring{};
	Renderer::Get().SubmitCustomCommand(
		[this, pipeline = m_Pipeline, sourceRT, posName = m_Inputs->PositionRT,
			diffuseName = m_Inputs->DiffuseRT, translucentName = m_Inputs->TranslucentDepthRT, shadowName,
			camera, params, water = m_Inputs->Water, rippleMap, sourceScene, dt, hasFluid, wantsGodRays,
			causticsEnabled, waterOptics]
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

			const auto* translucent = translucentName.empty() ? nullptr : targets.GetRenderTarget(translucentName);
			auto* translucentDepth = translucent ? translucent->GetTexture() : nullptr;
			params.LightColor.w = translucentDepth ? 1.0f : 0.0f;

			auto* shadow = !shadowName.empty() ? targets.GetRenderTarget(shadowName) : nullptr;
			auto* shadowTexture = src->GetTexture();
			bool hasShadowMap = false;
			const auto* shadowOutput = Renderer::Get().GetProducedDirectionalShadowDepth(shadowName);
			if (shadow && shadow->GetTexture() && shadowOutput)
			{
				const auto& shadowData = shadowOutput->Data;
				for (uint32 i = 0; i < MAX_SHADOW_CASCADES; ++i)
					params.ShadowMatrices[i] = shadowData.LightViewProjMatrices[i];
				params.ShadowSplitsAndBias = vec4(vec3(shadowData.CascadeSplits), shadowData.ShadowParams.x);
				shadowTexture = shadow->GetTexture();
				hasShadowMap = true;
			}

			SamplerDesc rippleDesc{};
			rippleDesc.MinFilter = rippleDesc.MagFilter = rippleDesc.MipFilter = ESamplerFilter::Linear;
			rippleDesc.AddressU = rippleDesc.AddressV = rippleDesc.AddressW = ESamplerAddressMode::Wrap;
			auto* rippleSampler = SamplerManager::Get().GetOrCreateSampler(rippleDesc);

			// Feature (5): 반해상도 수중 볼류메트릭 빛줄기 Compute 패스 (UnderwaterImmersion > 0.001 && r.Underwater.GodRays == true 전용)
			RHITexture* godRaysOutput = nullptr;
			if (!wantsGodRays)
			{
				if (m_GodRaysHistory[0] || m_GodRaysHistory[1])
					ReleaseGodRaysTargets();
			}
			else if (EnsureGodRaysPipeline(rhi))
			{
				const uint32 fullW = src->GetWidth();
				const uint32 fullH = src->GetHeight();
				const uint32 halfW = std::max<uint32>(1u, (fullW + 1u) / 2u);
				const uint32 halfH = std::max<uint32>(1u, (fullH + 1u) / 2u);
				if (EnsureGodRaysTargets(rhi, halfW, halfH))
				{
					const uint32 writeIdx = m_GodRaysWriteIndex & 1u;
					const uint32 readIdx = 1u - writeIdx;
					RHITexture* writeTex = m_GodRaysHistory[writeIdx];
					RHITexture* readTex = m_GodRaysHistory[readIdx];

					UnderwaterGodRaysParams grParams{};
					grParams.PrevViewProjection = m_GodRaysHistoryValid ? m_PrevGodRaysViewProj : camera.viewProjMatrix;
					for (uint32 i = 0; i < MAX_SHADOW_CASCADES; ++i)
						grParams.ShadowMatrices[i] = params.ShadowMatrices[i];
					grParams.ShadowSplitsAndBias = params.ShadowSplitsAndBias;
					grParams.SunDirectionAndIntensity = params.LightDirectionAndIntensity;

					const vec3 sunColor = vec3(params.LightColor);
					if (waterOptics)
					{
						const vec3 absorption = glm::max(vec3(params.Underwater.Absorption), vec3(0.0f));
						const f32 backscattering = std::max(params.Underwater.Absorption.w, 0.0f);
						const vec3 extinction = glm::max(absorption + vec3(backscattering), vec3(1.0e-3f));
						const vec3 tint = glm::max(vec3(params.Underwater.ScatterTint), vec3(0.0f));
						const f32 scatterCoeff = std::max(backscattering * 50.0f, 0.025f);
						grParams.SunColorAndScatter = vec4(sunColor * tint, scatterCoeff);
						grParams.WaterAbsorptionAndRestY = vec4(extinction, params.Underwater.Surface.x);
						const f32 waveTime = params.Underwater.Surface.w < 0.0f ? -params.Underwater.Surface.w : camera.time;
						grParams.WaterSurfaceAndCaustics = vec4(
							params.Underwater.Surface.z,
							params.Underwater.Caustics.x,
							params.Underwater.Caustics.y,
							waveTime);
					}
					else
					{
						const f32 density = std::max(params.Underwater.MaximumAndDensity.w, 0.12f);
						const vec3 extinction = vec3(1.9f, 0.85f, 0.55f) * density;
						const vec3 tint = glm::max(vec3(params.Underwater.ScatterColor) * 3.5f, vec3(0.28f, 0.68f, 0.82f));
						grParams.SunColorAndScatter = vec4(sunColor * tint, 0.045f * std::max(density, 0.25f));
						grParams.WaterAbsorptionAndRestY = vec4(extinction, params.Underwater.MaximumAndDensity.y);
						grParams.WaterSurfaceAndCaustics = vec4(0.0f, 1.0f, 1.0f, camera.time);
					}

					vec2 windDir(camera.foliageWind.directionSpeedStrength.x, camera.foliageWind.directionSpeedStrength.y);
					const f32 windLen = glm::length(windDir);
					windDir = (std::isfinite(windLen) && windLen > 1.0e-4f) ? (windDir / windLen) : vec2(1.0f, 0.0f);
					grParams.RippleWindAndTile = vec4(windDir.x, windDir.y, 0.04f, 8.0f);
					grParams.PrevCameraPosAndMaxRange = vec4(
						m_GodRaysHistoryValid ? m_PrevGodRaysCameraPos : camera.cameraPosition,
						UnderwaterGodRaysMaxRangeMeters);
					const bool hasRipple = rippleMap != nullptr && rippleSampler != nullptr && params.Underwater.Caustics.x > 0.0f;
					grParams.IntensityAndFlags = vec4(
						params.UnderwaterGodRaysIntensity,
						params.Underwater.MinimumAndImmersion.w,
						translucentDepth ? 1.0f : 0.0f,
						hasRipple ? 1.0f : 0.0f);
					grParams.FullWidth = fullW;
					grParams.FullHeight = fullH;
					grParams.HalfWidth = halfW;
					grParams.HalfHeight = halfH;
					grParams.HistoryValid = m_GodRaysHistoryValid ? 1u : 0u;
					grParams.FrameIndex = m_GodRaysFrameIndex;
					grParams.HasShadowMap = hasShadowMap ? 1u : 0u;
					grParams.CausticsEnabled = causticsEnabled ? 1u : 0u;

					const uint32 groupsX = (halfW + UnderwaterGodRaysGroupSize - 1u) / UnderwaterGodRaysGroupSize;
					const uint32 groupsY = (halfH + UnderwaterGodRaysGroupSize - 1u) / UnderwaterGodRaysGroupSize;

					// Compute 파이프라인을 먼저 바인딩해야 BindSampler가 Graphics space3가 아닌 Compute space1(s0)로 라우팅된다.
					bool boundRipple = IsSuccess(rhi->BindPipeline(m_GodRaysPipeline));
					if (boundRipple)
					{
						if (hasRipple)
							boundRipple = IsSuccess(rhi->BindTextureSampler(rippleMap, rippleSampler, 0u));
						else
						{
							(void)rhi->BindTexture(nullptr, 0u);
							if (rippleSampler)
								(void)rhi->BindSampler(rippleSampler);
						}
					}

					// DX12 RHI는 매 Dispatch() 직후 BindComputeStorageTexture를 비우므로 디스패치 직전에 UAV를 명시적으로 바인딩한다.
					const bool dispatched = boundRipple &&
						IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(camera), 0)) &&
						IsSuccess(rhi->BindConstantBuffer(&grParams, sizeof(grParams), 2)) &&
						IsSuccess(rhi->BindTexture(pos->GetTexture(), slot + 0u)) &&
						IsSuccess(rhi->BindTexture(translucentDepth ? translucentDepth : pos->GetTexture(), slot + 1u)) &&
						IsSuccess(rhi->BindTexture(shadowTexture, slot + 2u)) &&
						IsSuccess(rhi->BindTexture(readTex, slot + 3u)) &&
						IsSuccess(rhi->BindComputeStorageTexture(writeTex, 0u)) &&
						IsSuccess(rhi->Dispatch(groupsX, groupsY, 1u));

					// UAV 쓰기 완료 + 명시적 UnorderedAccess -> ShaderResource 전이 배리어 (PS t21 샘플링 안전 보장)
					if (dispatched)
					{
						RHI::RHIResourceBarrier barriers[2]{};
						barriers[0].texture = writeTex;
						barriers[0].isUAV = true;
						barriers[1].texture = writeTex;
						barriers[1].targetState = ERHIResourceState::ShaderResource;
						barriers[1].isUAV = false;
						(void)rhi->ResourceBarriers(barriers, 2u);
						godRaysOutput = writeTex;
						params.UnderwaterFeatureFlags |= UnderwaterFlagGodRaysTexReady;
						m_GodRaysWriteIndex = readIdx;
						m_PrevGodRaysViewProj = camera.viewProjMatrix;
						m_PrevGodRaysCameraPos = camera.cameraPosition;
						m_GodRaysHistoryValid = true;
						++m_GodRaysFrameIndex;
					}

					(void)rhi->BindComputeStorageTexture(nullptr, 0u);
					for (uint32 i = 0u; i < 4u; ++i)
						(void)rhi->BindTexture(nullptr, slot + i);
				}
			}

			SamplerDesc desc{};
			desc.MinFilter = desc.MagFilter = desc.MipFilter = ESamplerFilter::Point;
			desc.AddressU = desc.AddressV = desc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(desc);
			// 물 표면 아래(R4b): 조명 패스가 물 패스에 묶은 것과 같은 물 조명 값(b1)·하늘 큐브(t11)·SkyView LUT(t14, space3).
			const bool wantsWaterLighting = (params.Underwater.ScatterTint.w > 0.5f);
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
			if (params.Underwater.ScatterTint.w > 0.5f && params.Underwater.Caustics.x > 0.0f)
			{
				// 잔물결 맵은 머티리얼 슬롯 0(t0·s0, space1)에 물 패스와 같은 반복·삼선형 샘플러로 묶는다. 패스 샘플러(s0, space3)와 따로다.
				if (!rippleSampler || IsFailure(rhi->BindTextureSampler(rippleMap, rippleSampler, 0)))
					params.Underwater.Caustics.x = 0.0f;
			}
			// 3D 유체 밀도 텍스처(t5..t8, space3) 및 샘플러(s1, space1)
			if (params.FluidVolumeCount > 0u)
			{
				SamplerDesc fluidSamplerDesc{};
				fluidSamplerDesc.MinFilter = fluidSamplerDesc.MagFilter = fluidSamplerDesc.MipFilter = ESamplerFilter::Linear;
				fluidSamplerDesc.AddressU = fluidSamplerDesc.AddressV = fluidSamplerDesc.AddressW = ESamplerAddressMode::Clamp;
				auto* fluidSampler = SamplerManager::Get().GetOrCreateSampler(fluidSamplerDesc);
				const bool samplerBound = fluidSampler && IsSuccess(rhi->BindMaterialSampler(fluidSampler, 1u));
				if (!samplerBound)
				{
					params.FluidVolumeCount = 0u;
				}
				else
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
			}

			if (godRaysOutput)
			{
				if (IsFailure(rhi->BindTexture(godRaysOutput, slot + UnderwaterGodRaysPassSlot)))
				{
					params.UnderwaterFeatureFlags &= ~UnderwaterFlagGodRaysTexReady;
					godRaysOutput = nullptr;
				}
			}

			if (!sampler || IsFailure(rhi->BindTextureSampler(src->GetTexture(), sampler, slot)) ||
				IsFailure(rhi->BindTextureSampler(pos->GetTexture(), sampler, slot + 1)) ||
				IsFailure(rhi->BindTextureSampler(diffuse->GetTexture(), sampler, slot + 2)) ||
				IsFailure(rhi->BindTextureSampler(shadowTexture, sampler, slot + 3)) ||
				IsFailure(rhi->BindTextureSampler(translucentDepth ? translucentDepth : pos->GetTexture(), sampler, slot + 4)) ||
				IsFailure(rhi->BindConstantBuffer(&camera, sizeof(camera), 0)) ||
				IsFailure(rhi->BindConstantBuffer(&params, sizeof(params), 2)) || IsFailure(rhi->BindPipeline(pipeline)))
				return EResult::Fail;
			EResult drawResult = rhi->Draw(3);

			if (godRaysOutput)
				(void)rhi->BindTexture(nullptr, slot + UnderwaterGodRaysPassSlot);
			if (params.FluidVolumeCount > 0u)
			{
				for (uint32 i = 0; i < MAX_ACTIVE_FLUID_VOLUMES; ++i)
					rhi->BindTexture(nullptr, slot + 5u + i);
			}
			return drawResult;
		}, passID);
	return EResult::Success;
}
