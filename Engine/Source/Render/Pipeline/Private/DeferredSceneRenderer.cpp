#include "DeferredSceneRenderer.h"
#include "AtmosphereTransmittance.h"
#include "CloudResources.h"
#include "ComponentEnable.h"

#include "IBLManager.h"
#include "CompositeVFXSystem.h"
#include "DecalCollector.h"
#include "DeferredProfileShaders.h"
#include "FogComponent.h"
#include "LightComponent.h"
#include "LightManager.h"
#include "Mesh.h"
#include "DepthOfField.h"
#include "PipelineManager.h"
#include "FlagComponent.h"
#include "ProbeGIVolumeComponent.h"
#include "WorldTransformComponent.h"
#include "RaytracingSceneManager.h"
#include "RenderTarget.h"
#include "RHI.h"
#include "Shader.h"
#include "MaterialInterface.h"
#include "PlatformPath.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "Scene.h"
#include "SceneEnvironment.h"
#include "SceneRainRenderer.h"
#include "SceneManager.h"
#include "SkyAtmosphereComponent.h"
#include "TemporalAA.h"
#include "TemporalUpscaling.h"
#include "UpscalerFactory.h"
#include "TimeManager.h"
#include "VolumetricCloudComponent.h"
#include "WindComponent.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <span>

namespace
{
	constexpr uint32 WaterReflectionSlot = MAX_MATERIAL_TEXTURE_SLOTS + 11;
	constexpr uint32 SkyTransmittanceSlot = MAX_MATERIAL_TEXTURE_SLOTS + 12;
	constexpr uint32 SkyMultipleScatteringSlot = MAX_MATERIAL_TEXTURE_SLOTS + 13;
	constexpr uint32 SkyViewSlot = MAX_MATERIAL_TEXTURE_SLOTS + 14;
	constexpr uint32 CloudHistoryColorSlot = MAX_MATERIAL_TEXTURE_SLOTS + 20;
	constexpr uint32 CloudHistoryDistanceSlot = MAX_MATERIAL_TEXTURE_SLOTS + 21;
	constexpr uint32 CloudTraceSlot = MAX_MATERIAL_TEXTURE_SLOTS + 22;
	constexpr uint32 CloudSunCacheSlot = MAX_MATERIAL_TEXTURE_SLOTS + 23;
	// Match cloudSunCache.hlsli.
	constexpr uint32 CloudSunCacheWidth = 256u;
	constexpr uint32 CloudSunCacheHeight = 64u;
	constexpr uint32 CloudSunCacheSlices = 96u;
	constexpr uint32 SkyViewWidth = 192;
	constexpr uint32 SkyViewHeight = 64;
	constexpr uint32 AerialPerspectiveSlot = MAX_MATERIAL_TEXTURE_SLOTS + 16;
	// Match the atlas and per-ray dispatch dimensions in aerialPerspective.hlsli.
	constexpr uint32 AerialWidth = 64;
	constexpr uint32 AerialHeight = 33;
	constexpr uint32 AerialSlices = 32;

	struct CloudSunCacheData
	{
		vec4 CenterAndEnabled{ 0.0f };
		vec4 RightAndWidth{ 0.0f };
		vec4 UpAndHeight{ 0.0f };
		vec4 DepthAndLength{ 0.0f };
	};
	static_assert(sizeof(CloudSunCacheData) == 64);

	CloudSunCacheData MakeCloudSunCacheData(const vec3& cameraPosition, const Engine::SkyAtmosphereData& sky)
	{
		constexpr f32 radius = 6360000.0f; // Match PLANET_RADIUS in atmosphereSkyRadiance.hlsli.
		constexpr f32 extent = 30000.0f; // Match CLOUD_DISTANCE_FADE_END in cloud.hlsli.
		const vec2 horizontal = glm::abs(vec2(cameraPosition.x, cameraPosition.z));
		const vec2 farthest = horizontal + extent;
		const vec2 closest = glm::max(horizontal - extent, vec2(0.0f));
		const f32 innerRadius = radius + sky.Cloud.LayerBottomAltitude;
		const f32 outerRadius = innerRadius + sky.Cloud.LayerHeight;
		const f32 lowerSquare = innerRadius * innerRadius - glm::dot(farthest, farthest);
		const f32 upperSquare = outerRadius * outerRadius - glm::dot(closest, closest);
		if (!(innerRadius > 0.0f && lowerSquare > 0.0f && upperSquare > lowerSquare) || !std::isfinite(upperSquare))
			return {};
		const f32 low = std::sqrt(lowerSquare) - radius;
		const f32 high = std::sqrt(upperSquare) - radius;
		const vec3 center(cameraPosition.x, (low + high) * 0.5f, cameraPosition.z);
		const vec3 halfExtent(extent, (high - low) * 0.5f, extent);
		const f32 sunLength = glm::length(sky.SunDirection);
		const vec3 sun = sunLength > 0.001f && std::isfinite(sunLength) ? sky.SunDirection / sunLength
			: glm::normalize(vec3(0.4f, 0.7f, -0.5f));
		const vec3 axis = std::abs(sun.y) < 0.95f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
		const vec3 right = glm::normalize(glm::cross(axis, sun));
		const vec3 up = glm::cross(sun, right);
		const vec3 depth = -sun;
		const auto span = [&](const vec3& direction, uint32 intervals)
		{
			// Leave two cells at each boundary for the fallback transition and center snapping.
			return 2.0f * glm::dot(glm::abs(direction), halfExtent) * (static_cast<f32>(intervals) / (intervals - 4u));
		};
		const f32 width = span(right, CloudSunCacheWidth);
		const f32 height = span(up, CloudSunCacheHeight);
		const f32 length = span(depth, CloudSunCacheSlices - 1u);
		const auto snap = [&](const vec3& direction, f32 size, uint32 intervals)
		{
			const f32 step = size / intervals;
			return std::round(glm::dot(center, direction) / step) * step;
		};
		const vec3 snappedCenter = right * snap(right, width, CloudSunCacheWidth) + up * snap(up, height, CloudSunCacheHeight) +
			depth * snap(depth, length, CloudSunCacheSlices - 1u);
		return { vec4(snappedCenter, 1.0f), vec4(right, width), vec4(up, height), vec4(depth, length) };
	}

	struct CloudTraceParams
	{
		mat4 PrevViewProjection{ 1.0f };
		vec3 PrevCameraPosition{ 0.0f };
		uint32 HistoryValid = 0;
		vec3 WindDelta{ 0.0f };
		f32 Padding = 0.0f;
		vec2 InverseViewportSize{ 0.0f };
		f32 TraceDivisor = 1.0f;
		uint32 WriteHistory = 0;
		CloudSunCacheData SunCache;
	};
	static_assert(sizeof(CloudTraceParams) == 176 && offsetof(CloudTraceParams, HistoryValid) == 76 &&
		offsetof(CloudTraceParams, WindDelta) == 80 && offsetof(CloudTraceParams, InverseViewportSize) == 96 &&
		offsetof(CloudTraceParams, WriteHistory) == 108 && offsetof(CloudTraceParams, SunCache) == 112);

	struct AerialPerspectiveData
	{
		vec3 SunDirection{ 0.0f };
		uint32 Enabled = 0;
		vec3 SunRadiance{ 0.0f };
		float Padding = 0.0f;
	};
	static_assert(sizeof(AerialPerspectiveData) == 32 && offsetof(AerialPerspectiveData, SunRadiance) == 16);

	struct WaterLightingData
	{
		Engine::FogData Fog;
		vec3 SunDirection{ 0.0f, 1.0f, 0.0f };
		f32 SunIntensity = 0.0f;
		vec3 SunColor{ 0.0f };
		f32 MoonIntensity = 0.0f;
		vec3 MoonColor{ 0.0f };
		f32 IBLIntensity = 1.0f;
		vec3 SkyZenith{ 0.65f, 0.78f, 0.92f };
		uint32 HasPrefilteredMap = 0;
		vec3 SkyHorizon{ 0.35f, 0.48f, 0.65f };
		uint32 HasSceneLighting = 0;
		vec3 MoonDirection{ 0.0f, -1.0f, 0.0f };
		float UnderwaterImmersion = 0.0f;
		AerialPerspectiveData Aerial;
	};
	static_assert(sizeof(WaterLightingData) == 176 && offsetof(WaterLightingData, SunDirection) == 48);
	static_assert(offsetof(WaterLightingData, HasPrefilteredMap) == 108 && offsetof(WaterLightingData, HasSceneLighting) == 124);
	static_assert(offsetof(WaterLightingData, MoonDirection) == 128 && offsetof(WaterLightingData, UnderwaterImmersion) == 140);
	static_assert(offsetof(WaterLightingData, Aerial) == 144);

	Engine::FogData BuildSceneFogData(const Engine::SceneEnvironment& environment)
	{
		Engine::FogData data{};
		data.FogEnabled = 0u;
		if (const auto* fog = environment.Fog)
		{
			data.FogEnabled = 1u;
			data.FogType = static_cast<uint32>(fog->FogType);
			data.FogColor = fog->AutoSyncAtmosphere && environment.Sky
				? glm::mix(fog->FogColor, environment.Sky->HorizonColor, 0.65f) : fog->FogColor;
			data.FogDensity = fog->FogDensity;
			data.FogHeight = fog->FogHeight;
			data.FogHeightFalloff = fog->FogHeightFalloff;
			data.FogStartDistance = fog->FogStartDistance;
			data.FogEndDistance = fog->FogEndDistance;
			data.FogMaxOpacity = fog->FogMaxOpacity;
			if (environment.Weather.Rain > 0.0f)
			{
				const f32 rainHaze = 1.0f + 1.5f * std::min(environment.Weather.Rain, 1.0f);
				if (fog->FogType == Engine::EFogType::Linear)
					data.FogEndDistance = data.FogStartDistance + (data.FogEndDistance - data.FogStartDistance) / rainHaze;
				else
					data.FogDensity *= rainHaze;
			}
		}
		return data;
	}

	WaterLightingData BuildWaterLighting(const Engine::SceneEnvironment& environment, const Engine::SkyAtmosphereData& skyData,
		const Engine::Scene* scene, const Engine::FogData& fog, const CameraBuffer& camera)
	{
		WaterLightingData data;
		data.Fog = fog;
		if (scene && camera.projMatrix[3][3] == 0.0f && Engine::Renderer::Get().GetRHIType() == Engine::ERHIType::DirectX12)
			data.UnderwaterImmersion = Engine::ResolveUnderwaterView(scene->GetRegistry(), camera.cameraPosition).MinimumAndImmersion.w;
		if (const auto* sky = environment.Sky)
		{
			data.HasSceneLighting = 1;
			data.SunDirection = skyData.SunDirection;
			data.SunColor = skyData.SunColor;
			data.SunIntensity = skyData.SunIntensity * environment.Celestial.SunVisibility;
			data.IBLIntensity = sky->IBLIntensity;
			data.SkyZenith = sky->ZenithColor * sky->SkyIntensity;
			data.SkyHorizon = sky->HorizonColor * sky->SkyIntensity;
			data.MoonColor = skyData.MoonColor;
			data.MoonIntensity = skyData.MoonIntensity;
			data.MoonDirection = skyData.MoonDirection;
		}
		if (scene && !environment.Celestial.SyncDirectionalLights)
		{
			const auto* sun = scene->GetRegistry().try_get<Engine::LightComponent>(environment.Celestial.Sun);
			if (const auto gpu = sun ? sun->GetGPULightDesc() : std::nullopt)
			{
				data.HasSceneLighting = 1;
				data.SunDirection = -gpu->Direction;
				data.SunColor = gpu->Color;
				data.SunIntensity = gpu->Intensity;
			}
		}
		return data;
	}

	Engine::FoliageWindData CollectFoliageWind(Engine::Scene* scene, const Engine::WindComponent* wind)
	{
		Engine::FoliageWindData data{};
		if (!scene || !wind) return data;

		const auto& world = scene->GetRegistry();

		const auto bounded = [](f32 value, f32 maximum) { return std::isfinite(value) ? std::clamp(value, 0.0f, maximum) : 0.0f; };
		data.directionSpeedStrength = Engine::ReadSceneWindMotion(wind);
		data.gustTurbulenceCount = vec4(bounded(wind->GustFrequency, 8.0f), bounded(wind->GustStrength, 2.0f),
			bounded(wind->Turbulence, 1.0f), 0.0f);

		uint32 count = 0u;
		for (auto [entity, interactor, transform] : world.view<const Engine::FoliageInteractorComponent, const Engine::WorldTransformComponent>().each())
		{
			if (!Engine::IsComponentEnabled(world, entity, interactor)) continue;
			const vec3 center(transform.worldMatrix[3]);
			const f32 radius = bounded(interactor.Radius, 20.0f);
			if (radius <= 0.0f || !std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z)) continue;

			data.interactors[count++] = vec4(center, radius);
			if (count == Engine::FoliageWindData::MaxInteractors) break;
		}
		data.gustTurbulenceCount.w = static_cast<f32>(count);
		return data;
	}

	// probeGISample.hlsli의 ProbeGILightingData (LightingPassData 끝, 64바이트)
	struct ProbeGILightingData
	{
		vec3 GridOrigin{ 0.0f };
		uint32 Enabled = 0u;
		vec3 GridSpacing{ 1.0f };
		f32 Intensity = 1.0f;
		std::array<uint32, 3> GridCounts{ 2u, 2u, 2u };
		f32 BlendDistance = 1.0f;
		f32 NormalBias = 0.0f;
		f32 ViewBias = 0.0f;
		uint32 DebugView = 0u;
		uint32 Pad = 0u;
	};
	static_assert(sizeof(ProbeGILightingData) == 64);
	static_assert(offsetof(ProbeGILightingData, GridCounts) == 32);

	// lightingPS의 gProbeIrradianceAtlas(t2, space1)·gProbeDistanceAtlas(t3, space1)
	constexpr Engine::uint32 ProbeGIIrradianceSlot = 2;
	constexpr Engine::uint32 ProbeGIDistanceSlot = 3;
	constexpr Engine::uint32 ProbeGIProbeDataSlot = 4; // gProbeData(t4, space1)
	constexpr Engine::uint32 TranslucentShadowSlot = 5; // gShadowTransmittance(t5, space1)

	struct DeferredLightingPassData
	{
		LightShadowData Shadow{};
		VolumetricCloudData Cloud{};
		uint32 CloudShadowLight = INVALID_SHADOW_LIGHT;
		uint32 UseSubsurfaceScattering = 0u; // 1이면 Subsurface 확산광을 _SssDiffuse로 분리한다(화면 공간 산란 패스가 켜질 때만)
		uint32 CloudShadowPad = 0u;
		f32 PlanetRadius = 6360000.0f;
		uint32 HasIBLMaps = 0u;
		f32 IBLIntensity = 1.0f;
		uint32 UseTiledCulling = 1u; // 0: 직접 광원 순회(프리뷰), 1: 타일 컬링 광원 순회(메인 씬)
		f32 ShadowAmbientFloor = 0.15f;
		vec3 SkyZenithColor{ 0.18f, 0.42f, 0.85f };
		f32 SkyIntensity = 1.0f;
		// 마스크(t14)의 채널별 광원 버퍼 인덱스. 마스크가 없으면 모두 INVALID_SHADOW_LIGHT
		std::array<uint32, MAX_RAYTRACED_SHADOW_LIGHTS> RaytracedShadowLights{ INVALID_SHADOW_LIGHT, INVALID_SHADOW_LIGHT, INVALID_SHADOW_LIGHT, INVALID_SHADOW_LIGHT };
		// 섀도맵을 가진 광원의 버퍼 인덱스. 다른 광원은 섀도맵을 읽지 않는다.
		uint32 CascadeShadowLight = INVALID_SHADOW_LIGHT;
		uint32 SpotShadowLight = INVALID_SHADOW_LIGHT;
		uint32 PointShadowLight = INVALID_SHADOW_LIGHT;
		uint32 UseRaytracedReflections = 0u;
		uint32 UseAmbientOcclusion = 0u; // 1이면 t13의 앰비언트 오클루전을 환경광에 곱한다
		uint32 UseTranslucentShadow = 0u; // 1이면 space1 t5의 투과율 섀도맵(rgb 투과율, a 가장 앞 반투명 깊이)을 섀도맵 필터에 곱한다
		f32 CloudShadowStrength = 0.0f;
		f32 CloudShadowScale = 0.0f;
		ProbeGILightingData ProbeGI{};
		AerialPerspectiveData Aerial;
	};
	static_assert(sizeof(DeferredLightingPassData) == 656 && offsetof(DeferredLightingPassData, Aerial) == 624);
	static_assert(offsetof(DeferredLightingPassData, ProbeGI) == 560);
	static_assert(offsetof(DeferredLightingPassData, UseAmbientOcclusion) == 544);
	static_assert(offsetof(DeferredLightingPassData, CloudShadowStrength) == 552);
	static_assert(offsetof(DeferredLightingPassData, CloudShadowScale) == 556);
	static_assert(offsetof(DeferredLightingPassData, Shadow) == 0);
	static_assert(offsetof(DeferredLightingPassData, Cloud) == 336);
	static_assert(offsetof(DeferredLightingPassData, CloudShadowLight) == 464);
	static_assert(offsetof(DeferredLightingPassData, PlanetRadius) == 476);
	static_assert(offsetof(DeferredLightingPassData, HasIBLMaps) == 480);
	static_assert(offsetof(DeferredLightingPassData, IBLIntensity) == 484);
	static_assert(offsetof(DeferredLightingPassData, UseTiledCulling) == 488);
	static_assert(offsetof(DeferredLightingPassData, ShadowAmbientFloor) == 492);
	static_assert(offsetof(DeferredLightingPassData, SkyZenithColor) == 496);
	static_assert(offsetof(DeferredLightingPassData, SkyIntensity) == 508);
	static_assert(offsetof(DeferredLightingPassData, RaytracedShadowLights) == 512);
	static_assert(offsetof(DeferredLightingPassData, CascadeShadowLight) == 528);

	// raytracedShadowMaskRTCS.hlsl의 RaytracedShadowParams (b1, space3)
	struct RaytracedShadowParams
	{
		f32 NormalBias = 0.02f;
		f32 DistanceBiasScale = 0.0005f;
		f32 RayMaxDistance = 10000.0f;
		uint32 FrameIndex = 0u;
		std::array<uint32, MAX_RAYTRACED_SHADOW_LIGHTS> Lights{};
		uint32 WritePenumbra = 0u;
		uint32 InstanceTable = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 Pad[2]{};
	};
	static_assert(sizeof(RaytracedShadowParams) == 48);

	// raytracedShadow.hlsli의 RaytracedShadowDenoiseParams (b1, space3)
	struct RaytracedShadowDenoiseParams
	{
		mat4 PrevViewProjection{ 1.0f };
		vec3 PrevCameraPosition{ 0.0f };
		uint32 HistoryState = 0u; // 0 이력 없음, 1 카메라가 움직임, 2 카메라가 멈춤
		uint32 InputTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 PenumbraTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 HistoryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 PenumbraHistoryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 GeometryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		// 측정 전 시작값. 카메라가 움직이면 이 값의 3/8까지만 이어 쓴다.
		f32 MaxHistory = 32.0f;
		f32 PixelSizeConstant = 0.0f;
		f32 PixelSizePerMeter = 0.001f;
		std::array<uint32, MAX_RAYTRACED_SHADOW_LIGHTS> Lights{};
	};
	static_assert(sizeof(RaytracedShadowDenoiseParams) == 128);
	static_assert(offsetof(RaytracedShadowDenoiseParams, Lights) == 112);

	constexpr const wchar_t* ShadowTemporalShaderKey = L"Resources/Shader/RaytracedShadowTemporalRTCS";
	constexpr const wchar_t* ShadowTemporalShaderFile = L"raytracedShadowTemporalRTCS.cso";
	constexpr const wchar_t* ShadowFilterShaderKey = L"Resources/Shader/RaytracedShadowFilterRTCS";
	constexpr const wchar_t* ShadowFilterShaderFile = L"raytracedShadowFilterRTCS.cso";

	constexpr const wchar_t* RaytracedShadowShaderKey = L"Resources/Shader/RaytracedShadowMaskRTCS";
	constexpr const wchar_t* RaytracedShadowShaderFile = L"raytracedShadowMaskRTCS.cso";
	constexpr Engine::uint32 RaytracedShadowTLASSlot = MAX_MATERIAL_TEXTURE_SLOTS + 13; // t13, space3
	constexpr Engine::uint32 RaytracedShadowMaskSlot = MAX_MATERIAL_TEXTURE_SLOTS + 14; // t14, space3 (lightingPS)

	// 이보다 매끈한 면은 거울 방향만 추적하고 누적하지 않는다.
	constexpr f32 ReflectionMirrorRoughness = 0.1f;
	constexpr f32 ReflectionRoughnessFadeEnd = 0.6f;

	// reflection.hlsli의 ReflectionDenoiseParams (b1, space3)
	struct ReflectionDenoiseParams
	{
		mat4 PrevViewProjection{ 1.0f };
		vec3 PrevCameraPosition{ 0.0f };
		uint32 HistoryState = 0u; // 0 이력 없음, 1 카메라가 움직임, 2 카메라가 멈춤
		uint32 InputTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 HitDistanceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 HistoryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 GeometryTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		f32 MirrorRoughness = ReflectionMirrorRoughness;
		f32 RoughnessFadeEnd = ReflectionRoughnessFadeEnd;
		f32 MaxHistory = 64.0f;
		uint32 FrameIndex = 0u;
		uint32 MotionTexture = Engine::RHI::INVALID_BINDLESS_INDEX; // 이번 프레임의 모션 벡터(TAA가 켜져 있을 때만)
		uint32 Padding[3]{};
	};
	static_assert(sizeof(ReflectionDenoiseParams) == 128);

	constexpr const wchar_t* ReflectionTemporalShaderKey = L"Resources/Shader/RaytracedReflectionTemporalRTCS";
	constexpr const wchar_t* ReflectionTemporalShaderFile = L"raytracedReflectionTemporalRTCS.cso";
	constexpr const wchar_t* ReflectionFilterShaderKey = L"Resources/Shader/RaytracedReflectionFilterRTCS";
	constexpr const wchar_t* ReflectionFilterShaderFile = L"raytracedReflectionFilterRTCS.cso";

	// raytracedReflectionRTCS.hlsl의 RaytracedReflectionParams (b1, space3)
	struct RaytracedReflectionParams
	{
		f32 NormalBias = 0.02f;
		f32 DistanceBiasScale = 0.0005f;
		f32 RayMaxDistance = 10000.0f;
		// 아주 거친 면은 표본 하나로 안정되지 않고 환경광과 차이도 작아 추적하지 않는다. 측정 전 시작값이다.
		f32 RoughnessFadeStart = 0.45f;
		f32 RoughnessFadeEnd = ReflectionRoughnessFadeEnd;
		uint32 InstanceTable = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 SunLight = INVALID_SHADOW_LIGHT;
		f32 PixelSpread = 0.001f;
		vec3 SkyZenith{ 0.0f };
		f32 IBLIntensity = 1.0f;
		uint32 HasIBLMaps = 0u;
		uint32 MaxHitLights = 64u;
		uint32 FrameIndex = 0u;
		f32 MirrorRoughness = ReflectionMirrorRoughness;
	};
	static_assert(sizeof(RaytracedReflectionParams) == 64);
	static_assert(offsetof(RaytracedReflectionParams, SkyZenith) == 32);

	constexpr const wchar_t* RaytracedReflectionShaderKey = L"Resources/Shader/RaytracedReflectionRTCS";
	constexpr const wchar_t* RaytracedReflectionShaderFile = L"raytracedReflectionRTCS.cso";
	constexpr Engine::uint32 RaytracedReflectionSlot = MAX_MATERIAL_TEXTURE_SLOTS + 15; // t15, space3 (lightingPS)

	// probeGI.hlsli의 ProbeGIUpdateParams (b1, space3)
	struct ProbeGIUpdateParams
	{
		vec3 GridOrigin{ 0.0f };
		uint32 RaysPerProbe = 128u;
		vec3 GridSpacing{ 1.0f };
		uint32 ProbeCount = 0u;
		std::array<uint32, 3> GridCounts{};
		uint32 UpdateCount = 0u;
		uint32 FirstProbe = 0u;
		uint32 FreshCount = 0u;
		uint32 InstanceTable = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 ClearAll = 0u;
		// 광선 묶음 회전의 행(xyz)
		vec4 RayRotation0{ 1.0f, 0.0f, 0.0f, 0.0f };
		vec4 RayRotation1{ 0.0f, 1.0f, 0.0f, 0.0f };
		vec4 RayRotation2{ 0.0f, 0.0f, 1.0f, 0.0f };
		vec3 SkyZenith{ 0.0f };
		f32 IBLIntensity = 1.0f;
		uint32 HasIBLMaps = 0u;
		// 닿은 면에서 확인할 광원 수. 그림자를 드리우는 광원마다 그림자 광선을 쏘므로 반사보다 적게 둔다. 측정 전 시작값이다.
		uint32 MaxHitLights = 16u;
		f32 NormalBias = 0.02f;
		f32 RayMaxDistance = 10000.0f;
		f32 Hysteresis = 0.97f;
		f32 MaxProbeDistance = 1.0f;
		uint32 RayDataTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		// 거리는 방향이 아주 가까운 광선만 섞어 날카롭게 둔다(DDGI 기본값)
		f32 DistanceExponent = 50.0f;
		uint32 ProbeDataTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		// 다중 반사에 쓰는 지난 프레임 아틀라스. 없으면 닿은 면은 기존 환경광을 쓴다.
		uint32 IrradianceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		uint32 DistanceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
		f32 BlendDistance = 1.0f;
		f32 SampleNormalBias = 0.0f;
		f32 SampleViewBias = 0.0f;
		// 이전 값의 이 배수보다 크게 바뀐 조도 텍셀은 이력 비율을 0.75 낮춘다. 측정 전 시작값이다.
		f32 ChangeThreshold = 0.5f;
		f32 Pad = 0.0f;
	};
	static_assert(sizeof(ProbeGIUpdateParams) == 192);
	static_assert(offsetof(ProbeGIUpdateParams, ProbeDataTexture) == 160);
	static_assert(offsetof(ProbeGIUpdateParams, GridCounts) == 32);
	static_assert(offsetof(ProbeGIUpdateParams, RayRotation0) == 64);
	static_assert(offsetof(ProbeGIUpdateParams, SkyZenith) == 112);
	static_assert(offsetof(ProbeGIUpdateParams, HasIBLMaps) == 128);
	static_assert(offsetof(ProbeGIUpdateParams, Hysteresis) == 144);

	constexpr const wchar_t* ProbeGITraceShaderKey = L"Resources/Shader/ProbeGITraceRTCS";
	constexpr const wchar_t* ProbeGITraceShaderFile = L"probeGITraceRTCS.cso";
	constexpr const wchar_t* ProbeGIIrradianceShaderKey = L"Resources/Shader/ProbeGIBlendIrradianceRTCS";
	constexpr const wchar_t* ProbeGIIrradianceShaderFile = L"probeGIBlendIrradianceRTCS.cso";
	constexpr const wchar_t* ProbeGIDistanceShaderKey = L"Resources/Shader/ProbeGIBlendDistanceRTCS";
	constexpr const wchar_t* ProbeGIDistanceShaderFile = L"probeGIBlendDistanceRTCS.cso";
	constexpr const wchar_t* ProbeGIRelocateShaderKey = L"Resources/Shader/ProbeGIRelocateRTCS";
	constexpr const wchar_t* ProbeGIRelocateShaderFile = L"probeGIRelocateRTCS.cso";

	// temporalAAPS.hlsl의 TemporalAAParams (b1, space3)
	struct TemporalAAParams
	{
		mat4 ViewProjection{ 1.0f };
		mat4 PreviousViewProjection{ 1.0f };
		mat4 InvViewProjection{ 1.0f };
		vec3 CameraPosition{ 0.0f };
		uint32 HasHistory = 0u;
		vec2 JitterPixels{ 0.0f };
		// 이번 프레임을 섞는 비율. 작을수록 매끈하지만 잔상이 길다. 측정 전 시작값이다.
		f32 StillBlend = 0.06f;
		f32 MovingBlend = 0.15f;
		f32 Sharpness = 0.0f;
		f32 Pad0[3] = { 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(TemporalAAParams) == 240);
	static_assert(offsetof(TemporalAAParams, CameraPosition) == 192);
	static_assert(offsetof(TemporalAAParams, JitterPixels) == 208);

	// temporalAAPS.hlsl의 NO_MOTION
	constexpr f32 NoMotion = 100.0f;

	constexpr const wchar_t* TemporalAAShaderKey = L"Resources/Shader/TemporalAAPS";
	constexpr const wchar_t* TemporalAAShaderFile = L"temporalAAPS.cso";
	constexpr const wchar_t* MotionVectorVSKey = L"Resources/Shader/MotionVectorVS";
	constexpr const wchar_t* MotionVectorVSFile = L"motionVectorVS.cso";
	constexpr const wchar_t* MotionVectorSkinningVSKey = L"Resources/Shader/MotionVectorSkinningVS";
	constexpr const wchar_t* MotionVectorSkinningVSFile = L"motionVectorSkinningVS.cso";
	constexpr const wchar_t* MotionVectorTerrainVSKey = L"Resources/Shader/MotionVectorTerrainVS";
	constexpr const wchar_t* MotionVectorTerrainVSFile = L"motionVectorTerrainVS.cso";
	constexpr const wchar_t* MotionVectorPSKey = L"Resources/Shader/MotionVectorPS";
	constexpr const wchar_t* MotionVectorPSFile = L"motionVectorPS.cso";

	// ambientOcclusion.hlsli의 AmbientOcclusionParams (b1, space3)
	struct AmbientOcclusionParams
	{
		mat4 PrevViewProjection{ 1.0f };
		vec3 CameraPosition{ 0.0f };
		f32 Radius = 0.5f;
		vec3 ScreenRight{ 1.0f, 0.0f, 0.0f };
		f32 PixelsPerMeter = 0.0f;
		vec3 ScreenUp{ 0.0f, 1.0f, 0.0f };
		f32 MaxRadiusPixels = 128.0f;
		vec3 PrevCameraPosition{ 0.0f };
		f32 Power = 1.0f;
		vec2 PrevJitterUV{ 0.0f };
		uint32 FrameIndex = 0u;
		uint32 HistoryValid = 0u;
		uint32 SliceCount = 2u;
		uint32 StepCount = 6u;
		uint32 RayCount = 2u;
		f32 MaxHistory = 16.0f;
		f32 NormalBias = 0.02f;
		f32 DistanceBiasScale = 0.0005f;
		vec2 Pad{ 0.0f };
	};
	static_assert(sizeof(AmbientOcclusionParams) == 176);
	static_assert(offsetof(AmbientOcclusionParams, CameraPosition) == 64);
	static_assert(offsetof(AmbientOcclusionParams, PrevJitterUV) == 128);
	static_assert(offsetof(AmbientOcclusionParams, SliceCount) == 144);

	// 화면 공간은 접촉부 음영, 레이트레이싱은 조금 더 넓은 차폐를 본다. 모두 측정 전 시작값이다.
	constexpr f32 ScreenSpaceAORadius = 0.5f;
	constexpr f32 ScreenSpaceAOPower = 1.5f;
	constexpr f32 ScreenSpaceAOMaxHistory = 16.0f;
	constexpr f32 ScreenSpaceAOMaxRadiusFraction = 0.1f; // 화면 높이 대비 최대 반경
	constexpr f32 RaytracedAORadius = 1.0f;
	constexpr uint32 RaytracedAORayCount = 2u;
	constexpr f32 RaytracedAOMaxHistory = 32.0f;

	constexpr const wchar_t* ScreenSpaceAOShaderKey = L"Resources/Shader/ScreenSpaceAmbientOcclusionCS";
	constexpr const wchar_t* ScreenSpaceAOShaderFile = L"screenSpaceAmbientOcclusionCS.cso";
	constexpr const wchar_t* RaytracedAOShaderKey = L"Resources/Shader/RaytracedAmbientOcclusionRTCS";
	constexpr const wchar_t* RaytracedAOShaderFile = L"raytracedAmbientOcclusionRTCS.cso";
	constexpr const wchar_t* AmbientOcclusionTemporalShaderKey = L"Resources/Shader/AmbientOcclusionTemporalCS";
	constexpr const wchar_t* AmbientOcclusionTemporalShaderFile = L"ambientOcclusionTemporalCS.cso";
	// lightingPS의 t13. Compute에서는 같은 번호에 TLAS를 묶으므로 그 전에 비운다.
	constexpr Engine::uint32 AmbientOcclusionSlot = MAX_MATERIAL_TEXTURE_SLOTS + 13;
	// 시간 누적 Compute의 입력(t14 이번 프레임 값, t15 이전 결과). 이후 그림자 마스크·반사가 같은 번호를 다시 묶는다.
	constexpr Engine::uint32 AmbientOcclusionRawSlot = MAX_MATERIAL_TEXTURE_SLOTS + 14;
	constexpr Engine::uint32 AmbientOcclusionHistorySlot = MAX_MATERIAL_TEXTURE_SLOTS + 15;
	// decal.hlsli의 DecalParams (b1, space3)
	struct DecalParams
	{
		mat4 BoxToWorld{ 1.0f };
		mat4 WorldToBox{ 1.0f };
		vec4 BaseColor{ 1.0f };
		vec3 AxisX{ 1.0f, 0.0f, 0.0f };
		f32 Opacity = 1.0f;
		vec3 AxisY{ 0.0f, 1.0f, 0.0f };
		f32 NormalOpacity = 1.0f;
		vec3 AxisZ{ 0.0f, 0.0f, 1.0f };
		f32 PBROpacity = 0.0f;
		vec2 AngleFadeRange{ 0.0f, 1.0f };
		f32 DepthFade = 0.1f;
		f32 Roughness = 0.5f;
		f32 Metallic = 0.0f;
		uint32 TextureFlags = 0u;
		vec2 Padding{ 0.0f };
		vec4 UVScaleOffset{ 1.0f, 1.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(DecalParams) == 240);
	static_assert(offsetof(DecalParams, BaseColor) == 128);
	static_assert(offsetof(DecalParams, AxisZ) == 176);
	static_assert(offsetof(DecalParams, AngleFadeRange) == 192);
	static_assert(offsetof(DecalParams, TextureFlags) == 212);
	static_assert(offsetof(DecalParams, UVScaleOffset) == 224);

	// decal.hlsli의 DECAL_HAS_*_TEXTURE
	constexpr Engine::uint32 DecalHasBaseColorTexture = 1u << 0u;
	constexpr Engine::uint32 DecalHasNormalTexture = 1u << 1u;
	constexpr Engine::uint32 DecalNormalTextureBC5 = 1u << 3u;
	constexpr Engine::uint32 DecalHasPBRTexture = 1u << 2u;

	constexpr const wchar_t* DecalVSKey = L"Resources/Shader/DecalVS";
	constexpr const wchar_t* DecalVSFile = L"decalVS.cso";
	constexpr const wchar_t* DecalPSKey = L"Resources/Shader/DecalPS";
	constexpr const wchar_t* DecalPSFile = L"decalPS.cso";
	constexpr const wchar_t* DistortionCompositePSKey = L"Resources/Shader/DistortionCompositePS";
	constexpr const wchar_t* DistortionCompositePSFile = L"distortionCompositePS.cso";
	constexpr const wchar_t* SssBlurPSKey = L"Resources/Shader/SssBlurPS";
	constexpr const wchar_t* SssBlurPSFile = L"sssBlurPS.cso";

	// 화면 공간 서브서피스 산란 커널(sssBlurPS.hlsl의 SssBlurParams와 같은 배치)
	constexpr int SssSampleCount = 11;
	struct SssBlurParams
	{
		std::array<vec4, SssSampleCount> Kernel{};
		vec2 Direction{ 1.0f, 0.0f };
		vec2 ProjScale{ 1.0f };
		vec3 CameraPos{ 0.0f };
		f32 Width = 0.0f;
	};
	static_assert(sizeof(SssBlurParams) == 208);
	// 번짐 폭(월드 길이, m)의 기본값. 머리 크기 정도의 피부에 맞춘 시작값이다.
	constexpr f32 SssDefaultWidth = 0.02f;

	// Jimenez 외의 피부 프로파일(가우시안 5개 합)로 가중치를 만든다. rgb는 합이 1이고 0번이 중심, a는 오프셋이다.
	std::array<vec4, SssSampleCount> BuildSssKernel()
	{
		constexpr float range = 2.0f;
		const vec3 falloff(1.0f, 0.37f, 0.3f);
		const auto gaussian = [](float variance, float r, float falloffChannel)
			{
				const float rr = r / (0.001f + falloffChannel);
				return std::exp(-(rr * rr) / (2.0f * variance)) / (2.0f * 3.14159265f * variance);
			};
		const auto profile = [&](float r)
			{
				vec3 result(0.0f);
				for (int channel = 0; channel < 3; ++channel)
				{
					const float f = falloff[channel];
					result[channel] = 0.100f * gaussian(0.0484f, r, f) + 0.118f * gaussian(0.187f, r, f) +
						0.113f * gaussian(0.567f, r, f) + 0.358f * gaussian(1.99f, r, f) + 0.078f * gaussian(7.41f, r, f);
				}
				return result;
			};

		std::array<vec4, SssSampleCount> kernel{};
		const float step = 2.0f * range / (SssSampleCount - 1);
		for (int i = 0; i < SssSampleCount; ++i)
		{
			const float o = -range + static_cast<float>(i) * step;
			kernel[i].w = range * (o < 0.0f ? -1.0f : 1.0f) * (o * o) / (range * range);
		}
		for (int i = 0; i < SssSampleCount; ++i)
		{
			const float w0 = i > 0 ? std::abs(kernel[i].w - kernel[i - 1].w) : 0.0f;
			const float w1 = i < SssSampleCount - 1 ? std::abs(kernel[i].w - kernel[i + 1].w) : 0.0f;
			const vec3 weight = (w0 + w1) * 0.5f * profile(kernel[i].w);
			kernel[i] = vec4(weight, kernel[i].w);
		}
		// 오프셋 0이 맨 앞에 오도록 옮긴다.
		const vec4 centerSample = kernel[SssSampleCount / 2];
		for (int i = SssSampleCount / 2; i > 0; --i)
			kernel[i] = kernel[i - 1];
		kernel[0] = centerSample;

		vec3 sum(0.0f);
		for (const auto& sample : kernel)
			sum += vec3(sample);
		for (auto& sample : kernel)
			sample = vec4(vec3(sample) / sum, sample.w);
		return kernel;
	}

	vec3 NormalizedAxis(const vec3& axis)
	{
		const f32 lengthSquared = glm::dot(axis, axis);
		return lengthSquared > 1e-12f ? axis / std::sqrt(lengthSquared) : vec3(0.0f);
	}

	// 데칼 한 개의 상수. TextureFlags는 호출자가 실제로 묶은 텍스처에 맞춰 채운다. 부피가 없는 상자면 false.
	bool TryMakeDecalParams(const Engine::DecalDrawData& decal, DecalParams& params)
	{
		if (!Engine::TryGetDecalWorldToBox(decal.BoxToWorld, params.WorldToBox))
			return false;
		params.BoxToWorld = decal.BoxToWorld;
		params.BaseColor = decal.BaseColor;
		params.AxisX = NormalizedAxis(vec3(decal.BoxToWorld[0]));
		params.AxisY = NormalizedAxis(vec3(decal.BoxToWorld[1]));
		params.AxisZ = NormalizedAxis(vec3(decal.BoxToWorld[2]));
		params.Opacity = decal.Opacity;
		params.NormalOpacity = decal.NormalOpacity;
		params.PBROpacity = decal.PBROpacity;
		params.AngleFadeRange = Engine::GetDecalAngleFadeRange(decal.MaxAngle);
		params.DepthFade = decal.DepthFade;
		params.Roughness = decal.Roughness;
		params.Metallic = decal.Metallic;
		params.UVScaleOffset = decal.UVScaleOffset;
		return true;
	}

	constexpr const wchar_t* DecalForwardVSKey = L"Resources/Shader/DecalForwardVS";
	constexpr const wchar_t* DecalForwardVSFile = L"decalForwardVS.cso";
	constexpr const wchar_t* DecalForwardPSKey = L"Resources/Shader/DecalForwardPS";
	constexpr const wchar_t* DecalForwardPSFile = L"decalForwardPS.cso";
	// 반투명 메시 한 배치의 인스턴스 수와 한 프레임의 드로우 수 상한. 넘친 메시는 데칼을 받지 못한다.
	constexpr size_t MaxForwardDecalBatch = 1024u;
	constexpr Engine::uint32 MaxForwardDecalDraws = 4096u;

	// translucentDepthPS.hlsl의 TranslucentDepthParams
	struct TranslucentDepthParams
	{
		Engine::vec3 CameraPosition{ 0.0f };
		Engine::f32 Padding0 = 0.0f;
		Engine::vec3 CameraForward{ 0.0f, 0.0f, 1.0f };
		Engine::f32 Padding1 = 0.0f;
	};
	static_assert(sizeof(TranslucentDepthParams) == 32);
	constexpr const wchar_t* TranslucentDepthPSKey = L"Resources/Shader/TranslucentDepthPS";
	constexpr const wchar_t* TranslucentDepthPSFile = L"translucentDepthPS.cso";
	constexpr Engine::uint32 MaxTranslucentDepthDraws = 4096u;

	constexpr const wchar_t* OitCompositePSKey = L"Resources/Shader/OitCompositePS";
	constexpr const wchar_t* OitCompositePSFile = L"oitCompositePS.cso";
}

Engine::DeferredSceneRenderer::~DeferredSceneRenderer()
{
	Free();
}

void Engine::DeferredSceneRenderer::Free()
{
	if (m_ExternalUpscaler)
	{
		m_ExternalUpscaler->Shutdown();
		m_ExternalUpscaler.reset();
	}
	m_ExternalUpscalerWidth = m_ExternalUpscalerHeight = 0;
	if (!m_FSROutputRTName.empty() && Engine::RenderTargetManager::IsCreated())
		Engine::RenderTargetManager::Get().RemoveRenderTarget(m_FSROutputRTName);
	m_FSROutputRTName.clear();
	m_FSRActive = false;
	for (auto* lut : { &m_SkyViewLut, &m_AerialPerspectiveLut })
	{
		Safe_Release(lut->Texture);
		*lut = {};
	}
	for (auto*& buffer : m_LocalLightBuffer)
		Safe_Release(buffer);
	m_LightingPipeline = nullptr;
	for (RenderPassID* pass : { &m_SssBlurPassID, &m_SssCompositePassID, &m_TemporalPassID, &m_TranslucentMotionPassID, &m_MotionPassID, &m_DecalPassID, &m_ForwardDecalPassID, &m_TranslucentDepthPassID, &m_OitAccumPassID, &m_OitCompositePassID, &m_ShadowTransmittancePassID, &m_DistortionWritePassID, &m_DistortionCompositePassID })
	{
		if (*pass != INVALID_PASS_ID && Engine::RenderPassManager::IsCreated())
			Engine::RenderPassManager::Get().RemoveRenderPass(*pass);
		*pass = INVALID_PASS_ID;
	}
	const auto removeTarget = [](std::wstring& name)
		{
			if (!name.empty() && Engine::RenderTargetManager::IsCreated())
				Engine::RenderTargetManager::Get().RemoveRenderTarget(name);
			name.clear();
		};
	removeTarget(m_RaytracedShadowMaskName);
	removeTarget(m_CloudTraceTargetName);
	removeTarget(m_CloudSunCacheTargetName);
	for (auto& name : m_CloudTemporal.ColorTargets)
		removeTarget(name);
	for (auto& name : m_CloudTemporal.DistanceTargets)
		removeTarget(name);
	m_CloudTemporal.History.Reset();
	for (auto& name : m_ShadowTargetNames)
		removeTarget(name);
	m_ShadowHistory.Reset();
	removeTarget(m_DecalNormalCopyName);
	m_Decals.clear();
	removeTarget(m_DistortionOffsetTargetName);
	removeTarget(m_SssTempTargetName);
	m_SubsurfaceActive = false;
	m_AmbientSource = EAmbientSource::Unknown;
	removeTarget(m_TranslucentDepthTargetName);
	m_TranslucentDepthActive = false;
	removeTarget(m_OitTargetName);
	m_OitActive = false;
	removeTarget(m_TranslucentShadowTargetName);
	m_TranslucentShadowActive = false;
	for (auto& name : m_ReflectionTargetNames)
		removeTarget(name);
	m_ReflectionHistory.Reset();
	for (auto& name : m_TemporalTargetNames)
		removeTarget(name);
	m_TemporalHistory.Reset();
	m_MotionHistory.Reset();
	m_TemporalAAActive = false;
	m_FSRActive = false;
	m_TemporalJitterNDC = vec2(0.0f);
	for (auto& name : m_AmbientOcclusionTargetNames)
		removeTarget(name);
	m_AmbientOcclusionHistory.Reset();
	m_AmbientOcclusionActive = EAmbientOcclusionMode::Off;
	m_AmbientOcclusionHistoryPath = EAmbientOcclusionMode::Off;
	m_AmbientOcclusionPrevJitterNDC = vec2(0.0f);
	for (auto& name : m_ProbeGITargetNames)
		removeTarget(name);
	m_ProbeGISchedule.Reset();
	m_ProbeGIActive = false;
}

bool Engine::DeferredSceneRenderer::Initialize()
{
	m_LightingPipeline = nullptr;
	m_SkyIblCaptureShaderMissing = false;
	m_SkyViewShaderMissing = false;
	m_CloudTraceShaderMissing = false;
	m_CloudSunCacheShaderMissing = false;
	m_AerialPerspectiveShaderMissing = false;
	m_TransmittanceLutUnavailable = false;
	m_MultipleScatteringLutUnavailable = false;
	m_SkyIblFilterShaderMissing = false;
	return CreateLightingPipeline();
}

bool Engine::DeferredSceneRenderer::CreateLightingPipeline()
{
	m_LightingShaderGeneration = Engine::GetLightingPixelShaderGeneration();
	auto& manager = Engine::ResourceManager::Get();
	const auto vs = manager.GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	const auto ps = Engine::GetLightingPixelShader();

	if (!vs.IsValid() || !ps.IsValid() || !vs.Get() || !ps.Get())
		return false;

	if (!vs->GetRHIShader() || !ps->GetRHIShader())
		return false;

	RHIPipelineDesc pd{};
	pd.pipelineType = Engine::EPipelineType::Graphics;
	pd.vertexShader = vs->GetRHIShader();
	pd.pixelShader = ps->GetRHIShader();
	// 0: HdrColor, 1: _SssDiffuse(Subsurface 확산광 분리, lightingPS의 SV_TARGET1)
	pd.colorAttachmentCount = 2;
	pd.colorAttachmentFormats[0] = Engine::ETextureFormat::R16G16B16A16_FLOAT;
	pd.colorAttachmentFormats[1] = Engine::ETextureFormat::R16G16B16A16_FLOAT;
	pd.depthStencilAttachmentFormat = Engine::ETextureFormat::UNKNOWN;
	pd.depthStencilState.depthTestEnable = false;
	pd.depthStencilState.depthWriteEnable = false;
	pd.topology = Engine::ETopology::TriangleList;
	pd.cullMode = Engine::ECullMode::None;
	pd.blendState = Engine::BlendState{};

	m_LightingPipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pd);
	return m_LightingPipeline && m_LightingPipeline->GetNativeHandle();
}

void Engine::DeferredSceneRenderer::Submit(const CameraBuffer& cameraBuffer, Scene* targetScene,
	const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();

	Engine::Scene* sceneToQuery = targetScene;
	if (!sceneToQuery && Engine::SceneManager::IsCreated())
		sceneToQuery = Engine::SceneManager::Get().GetCurrentScene();
	const SceneEnvironment environment = sceneToQuery ? ResolveSceneEnvironment(sceneToQuery->GetRegistry()) : SceneEnvironment{};
	CameraBuffer viewCamera = cameraBuffer;
	viewCamera.foliageWind = passes.AcceptSceneMeshes ? CollectFoliageWind(sceneToQuery, environment.Wind) : FoliageWindData{};
	viewCamera.surfaceWetness = passes.AcceptSceneMeshes ? environment.SurfaceWetness : 0.0f;
	viewCamera.rainWetnessCount = 0;
	viewCamera.groundWetness.CenterAndWidth.w = 0.0f;
	if (passes.AcceptSceneMeshes && environment.Weather.UseImpactWetness && sceneToQuery)
	{
		if (const auto* grid = sceneToQuery->GetRegistry().ctx().find<GroundWetnessGrid>())
			viewCamera.groundWetness = *grid;
		if (const auto* wetness = ReadRainImpactWetness(sceneToQuery->GetRegistry()))
		{
			viewCamera.rainWetnessCount = wetness->Count;
			viewCamera.rainWetnessPatches = wetness->Patches;
		}
	}
	Engine::SkyAtmosphereData skyData = BuildSkyAtmosphereData(environment, viewCamera.foliageWind);
	RHITexture* transmittanceLut = nullptr;
	RHITexture* multipleScatteringLut = nullptr;
	if (environment.Sky && environment.Sky->EnableTransmittanceLut && !m_TransmittanceLutUnavailable &&
		renderer.GetRHIType() == ERHIType::DirectX12)
	{
		if (auto* rhi = renderer.GetRHI())
		{
			transmittanceLut = GetAtmosphereTransmittanceLut(*rhi);
			if (!transmittanceLut)
			{
				m_TransmittanceLutUnavailable = true;
				ENGINE_LOG_WARN("Atmosphere transmittance LUT unavailable; using the reference integration.");
			}
			else if (environment.Sky->EnableMultipleScatteringLut && !m_MultipleScatteringLutUnavailable)
			{
				multipleScatteringLut = GetAtmosphereMultipleScatteringLut(*rhi);
				if (!multipleScatteringLut)
				{
					m_MultipleScatteringLutUnavailable = true;
					ENGINE_LOG_WARN("Atmosphere multiple scattering LUT unavailable; using single scattering.");
				}
			}
		}
	}
	skyData.UseTransmittanceLut = transmittanceLut ? 1u : 0u;
	skyData.UseMultipleScatteringLut = multipleScatteringLut ? 1u : 0u;
	if (skyData.Cloud.EnableClouds != 0u)
		CloudResources::Prepare();

	// 0. 레이트레이싱 그림자 사용 여부. 켜지면 방향광 캐스케이드에서는 TLAS가 맡는 캐스터를 그리지 않는다.
	// 셰이더를 쓸 수 없으면 캐스터를 빼기 전에 섀도맵으로 되돌린다.
	auto* lightingPass = rpm.GetRenderPassByID(passes.Lighting);
	ShadowLightSet shadowLights;
	RaytracedShadowAssignment raytracedLights;
	if (sceneToQuery && lightingPass && lightingPass->IsEnabled() &&
		Engine::RaytracingSceneManager::IsCreated() && Engine::RaytracingSceneManager::Get().IsSupported())
	{
		shadowLights = CollectViewShadowLights(sceneToQuery, passes.AcceptSceneMeshes);
		raytracedLights = AssignRaytracedShadows(shadowLights, m_RaytracedShadowOverrides);
		if (!raytracedLights.Empty() && !GetRaytracedShadowPipeline())
			raytracedLights = {};
	}
	const bool useRaytracedShadow = !raytracedLights.Empty();
	m_RaytracedShadowActive = useRaytracedShadow;
	// 껐다 켜면 오래된 결과를 이어 쓰지 않는다.
	if (!useRaytracedShadow)
		m_ShadowHistory.Reset();

	// 0-1. 레이트레이싱 반사 사용 여부. 독립 프리뷰는 제외한다.
	const auto* rhi = renderer.GetRHI();
	const bool useRaytracedReflection = sceneToQuery && lightingPass && lightingPass->IsEnabled() && passes.AcceptSceneMeshes &&
		ResolveRaytracedShadow(false, m_RaytracedReflectionOverrides) && rhi && rhi->GetCapabilities().SupportsBindlessResources &&
		Engine::RaytracingSceneManager::IsCreated() && Engine::RaytracingSceneManager::Get().IsSupported() && GetRaytracedReflectionPipeline();
	m_RaytracedReflectionActive = useRaytracedReflection;
	// 껐다 켜면 오래된 결과를 이어 쓰지 않는다.
	if (!useRaytracedReflection)
		m_ReflectionHistory.Reset();

	// 0-2. 프로브 GI 사용 여부. 반사와 같은 광선 조회 조건에 활성 볼륨이 있어야 한다. 독립 프리뷰는 제외한다.
	// 갱신은 조명 명령 안에서 하며, 셰이더가 없거나 기록에 실패하면 그 프레임만 건너뛴다.
	const bool useProbeGI = sceneToQuery && lightingPass && lightingPass->IsEnabled() && passes.AcceptSceneMeshes &&
		ResolveRaytracedShadow(false, m_ProbeGIOverrides) && rhi && rhi->GetCapabilities().SupportsBindlessResources &&
		Engine::RaytracingSceneManager::IsCreated() && Engine::RaytracingSceneManager::Get().IsSupported() &&
		FindProbeGIVolume(sceneToQuery, cameraBuffer.cameraPosition, m_ProbeGIVolume);
	m_ProbeGIActive = useProbeGI;
	// 껐다 켜면 오래된 아틀라스를 이어 쓰지 않는다.
	if (!useProbeGI)
		m_ProbeGISchedule.Reset();

	// 1. ShadowPass & PointShadowPass 카메라 등록
	auto* shadowPass = rpm.GetRenderPassByID(passes.DirectionalShadow);
	if (shadowPass)
	{
		shadowPass->SetSkipsRaytracedShadowCasters(raytracedLights.Contains(shadowLights.CascadeLight));
		shadowPass->SetSkipsRaytracedSpotCasters(raytracedLights.Contains(shadowLights.SpotLight));
	}
	if (shadowPass && shadowPass->IsEnabled())
		renderer.RegisterShadowPassForView(shadowPass, viewCamera, passes.Geometry);
	SubmitTranslucentShadowMap(shadowPass, viewCamera, passes);

	auto* pointShadowPass = rpm.GetRenderPassByID(passes.PointShadow);
	if (pointShadowPass)
		pointShadowPass->SetSkipsRaytracedShadowCasters(raytracedLights.Contains(shadowLights.PointLight));
	if (pointShadowPass && pointShadowPass->IsEnabled())
		renderer.RegisterShadowPassForView(pointShadowPass, viewCamera, passes.Geometry);

	// 1-0. 디스토션 V2 패스를 TAA보다 먼저 등록해 ForwardTransparent → DistortionWrite → DistortionComposite → TAA 순서를 보장한다.
	if (auto* transparentPass = rpm.GetRenderPassByID(passes.ForwardTransparent);
		transparentPass && transparentPass->IsEnabled() && transparentPass->GetRenderTargetCount() > 0u && transparentPass->HasPrePassCopy())
	{
		const std::wstring colorName = transparentPass->GetRenderTargetName(0);
		const std::wstring copyName = transparentPass->GetPrePassCopyDest();
		// 반투명 데칼은 디스토션이 장면 색을 복사하기 전에 그려 함께 일그러지게 한다.
		// 순서 무관 투명 패스는 반투명 패스 바로 뒤, 데칼·디스토션·TAA보다 앞에 실행되도록 가장 먼저 등록한다.
		(void)EnsureOrderIndependentPasses(passes.ForwardTransparent, colorName);
		(void)EnsureForwardDecalPass(passes.ForwardTransparent, colorName);
		(void)EnsureTranslucentDepthPass(passes.ForwardTransparent, colorName);
		(void)EnsureDistortionPasses(passes.ForwardTransparent, colorName, colorName, copyName);
	}

	// 1-1. TAA를 쓰면 장면을 그리는 패스와 조명만 지터 카메라를 쓴다. 그림자·반사·기즈모는 원래 카메라를 쓴다.
	const CameraBuffer sceneCamera = PrepareTemporalAA(viewCamera, sceneToQuery, passes);

	// 2. GeometryPass 카메라 등록 (씬 메쉬들이 GBuffer에 렌더링됨)
	auto* geomPass = rpm.GetRenderPassByID(passes.Geometry);
	if (geomPass && geomPass->IsEnabled())
	{
		renderer.RegisterViewportCamera(sceneCamera, geomPass, passes.AcceptSceneMeshes, passes.Geometry);
		// 화면 깊이 파티클 충돌: 이 G-Buffer를 다음 프레임 GPU 입자 Compute가 읽는다. 장면 메시를 그리지 않는 미리보기 뷰는 제외한다.
		if (passes.AcceptSceneMeshes)
			renderer.SetParticleCollisionView(sceneToQuery, sceneCamera, passes.LightingInputs[0], passes.LightingInputs[1], passes.LightingInputs[4]);
	}

	// 2-1. 데칼: G-Buffer 뒤·조명 앞. G-Buffer 위치를 화면 좌표로 다시 찾으므로 G-Buffer를 그린 카메라를 쓴다.
	SubmitDecalPass(sceneCamera, sceneToQuery, passes);

	// 3. ForwardPass & ForwardTransparentPass 카메라 등록 (스카이 데이터 상수버퍼 slot 3 주입)
	auto* forwardPass = rpm.GetRenderPassByID(passes.ForwardOpaque);
	if (forwardPass && forwardPass->IsEnabled())
	{
		forwardPass->SetPassConstantStruct(3, skyData);
		forwardPass->SetPassSampledTexture(SkyTransmittanceSlot, transmittanceLut);
		forwardPass->SetPassSampledTexture(SkyMultipleScatteringSlot, multipleScatteringLut);
		forwardPass->SetPassSampledTexture(SkyViewSlot, nullptr);
		forwardPass->SetPassSampledTexture(CloudTraceSlot, nullptr);
		renderer.RegisterViewportCamera(sceneCamera, forwardPass, passes.AcceptSceneMeshes, passes.Geometry);
	}

	auto* forwardTransPass = rpm.GetRenderPassByID(passes.ForwardTransparent);
	if (forwardTransPass && forwardTransPass->IsEnabled())
	{
		forwardTransPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 1, passes.LightingInputs[1]);
		forwardTransPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 4, passes.LightingInputs[4]);
		renderer.RegisterViewportCamera(sceneCamera, forwardTransPass, passes.AcceptSceneMeshes, passes.Geometry);
		if (sceneToQuery && passes.AcceptSceneMeshes)
			SubmitSceneRain(*sceneToQuery, environment, sceneCamera, *forwardTransPass);
	}

	// 3-0. 디스토션 V2: 오프셋 버퍼 기록 패스 카메라 등록 및 조건부 합성 패스 제출 (제출 0건 시 완전 스킵)
	SubmitDistortionPasses(sceneCamera, passes);

	// 3-0-0. 순서 무관 투명: 알파 반투명 메시를 누적 패스로 돌리고 합성 패스를 켠다.
	SubmitOrderIndependentTransparency(sceneCamera, passes);
	const auto waterData = BuildWaterLighting(environment, skyData, sceneToQuery, BuildSceneFogData(environment), sceneCamera);
	for (const auto passID : { passes.ForwardTransparent, m_OitAccumPassID })
	{
		if (auto* pass = rpm.GetRenderPassByID(passID))
		{
			pass->SetPassSampledTexture(WaterReflectionSlot, nullptr);
			pass->SetPassSampledTexture(AerialPerspectiveSlot, nullptr);
			if (pass->IsEnabled())
				pass->SetPassConstantStruct(3, waterData);
		}
	}

	// 3-0-1. 반투명 메시 위의 데칼. 2-1에서 모은 데칼 목록을 그대로 쓴다.
	SubmitForwardDecalPass(sceneCamera, passes);

	// 3-0-2. 피사계 심도용 반투명 깊이. 반투명 패스가 끝난 뒤 같은 정렬 순서로 다시 그린다.
	SubmitTranslucentDepthPass(sceneCamera, passes);

	// 3-1. 앰비언트 오클루전 방식. 쓰기 텍스처가 필요한 Compute라 DirectX12만 지원하고, 독립 프리뷰와 직교 카메라는 제외한다.
	const EAmbientOcclusionMode requestedOcclusion = ResolveAmbientOcclusion(m_AmbientOcclusionOverrides);
	EAmbientOcclusionMode ambientOcclusion = EAmbientOcclusionMode::Off;
	if (requestedOcclusion != EAmbientOcclusionMode::Off && sceneToQuery && lightingPass && lightingPass->IsEnabled() && passes.AcceptSceneMeshes &&
		SupportsScreenSpaceAmbientOcclusion(cameraBuffer.projMatrix) && renderer.GetRHIType() == ERHIType::DirectX12)
	{
		const bool screenSpaceAvailable = GetRaytracingPipeline(ScreenSpaceAOShaderKey, ScreenSpaceAOShaderFile, m_ScreenSpaceAOShaderMissing) &&
			GetRaytracingPipeline(AmbientOcclusionTemporalShaderKey, AmbientOcclusionTemporalShaderFile, m_AmbientOcclusionTemporalShaderMissing);
		const bool raytracingAvailable = requestedOcclusion == EAmbientOcclusionMode::Raytraced &&
			Engine::RaytracingSceneManager::IsCreated() && Engine::RaytracingSceneManager::Get().IsSupported() &&
			GetRaytracingPipeline(RaytracedAOShaderKey, RaytracedAOShaderFile, m_RaytracedAOShaderMissing);
		ambientOcclusion = SelectAmbientOcclusionPath(requestedOcclusion, screenSpaceAvailable, raytracingAvailable);
	}
	// 실제로 쓴 방식은 조명 명령이 실행될 때 기록한다(TLAS가 없으면 화면 공간으로 바뀔 수 있다).
	if (ambientOcclusion == EAmbientOcclusionMode::Off)
	{
		m_AmbientOcclusionActive = EAmbientOcclusionMode::Off;
		m_AmbientOcclusionHistory.Reset();
	}
	// 이전 결과는 지난 프레임의 지터로 그린 G-Buffer 위치에 있다.
	const vec2 previousJitterNDC = m_AmbientOcclusionPrevJitterNDC;
	m_AmbientOcclusionPrevJitterNDC = m_TemporalJitterNDC;

	// 3-2. 서브서피스 산란 패스를 먼저 정한다. 켜져야만 조명 패스가 확산광을 분리한다(분리만 하고 합성이 없으면 확산광이 사라진다).
	m_SubsurfaceActive = SubmitSubsurfaceScattering(sceneCamera, passes);

	// 4. LightingPass 풀스크린 조명 커스텀 커맨드 제출
	if (lightingPass && lightingPass->IsEnabled())
	{
		// 레이트레이싱 그림자·반사·AO·프로브 GI를 쓰는 씬만 TLAS를 요청한다(빌드는 Renderer::Render 시작 시).
		// 프로브 GI는 반사처럼 닿은 면의 재질을 읽으므로 인스턴스 표도 준비한다.
		if (useRaytracedShadow || useRaytracedReflection || ambientOcclusion == EAmbientOcclusionMode::Raytraced || useProbeGI)
			RaytracingSceneManager::Get().RequestScene(sceneToQuery, passes.Geometry, useRaytracedReflection || useProbeGI, &cameraBuffer.cameraPosition);
		SubmitLightingPass(cameraBuffer, sceneCamera, sceneToQuery, skyData, environment, passes, useRaytracedShadow,
			useRaytracedReflection, ambientOcclusion,
			previousJitterNDC, useProbeGI, transmittanceLut, multipleScatteringLut);
	}
	else
		m_CloudTemporal.History.Reset();
}

Engine::SkyAtmosphereData Engine::DeferredSceneRenderer::BuildSkyAtmosphereData(const SceneEnvironment& environment, const FoliageWindData& wind)
{
	Engine::SkyAtmosphereData skyData{};
	skyData.Cloud.EnableClouds = 0u;
	if (environment.Sky)
	{
		const auto& sky = *environment.Sky;
		skyData.SunDirection = environment.Celestial.SunDirection;
		skyData.ZenithColor = sky.ZenithColor;
		skyData.HorizonColor = sky.HorizonColor;
		skyData.GroundColor = sky.GroundColor;
		skyData.HorizonBlend = sky.HorizonBlend;
		skyData.SkyIntensity = sky.SkyIntensity;
		skyData.SunSize = sky.SunSize;
		skyData.SkyRadianceScale = sky.SkyRadianceScale;
		skyData.SunColor = environment.Celestial.SunColor;
		skyData.SunIntensity = environment.Celestial.SunIntensity * environment.Weather.SunTransmission();
		const auto& moon = environment.Celestial;
		skyData.MoonColor = moon.MoonColor;
		skyData.MoonIntensity = moon.MoonIntensity * moon.MoonVisibility;
		skyData.MoonDirection = moon.MoonDirection;
		skyData.MoonTangent = moon.MoonTangent;
		skyData.MoonPhaseLight = moon.MoonPhaseLight;
		const auto bounded = [](f32 value, f32 minimum, f32 maximum, f32 fallback)
		{
			return std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
		};
		skyData.MoonAngularRadius = bounded(sky.MoonAngularRadius, 0.05f, 10.0f, skyData.MoonAngularRadius);
		skyData.MoonDiscIntensity = bounded(sky.MoonDiscIntensity, 0.0f, 20.0f, skyData.MoonDiscIntensity);
		skyData.MoonHaloRadius = bounded(sky.MoonHaloRadius, 0.1f, 30.0f, skyData.MoonHaloRadius);
		skyData.MoonHaloIntensity = bounded(sky.MoonHaloIntensity, 0.0f, 2.0f, skyData.MoonHaloIntensity);
	}

	if (environment.Clouds)
	{
		const auto& cloud = *environment.Clouds;
		skyData.Cloud.EnableClouds = 1u;
		skyData.Cloud.LayerBottomAltitude = cloud.LayerBottomAltitude;
		skyData.Cloud.LayerHeight = cloud.LayerHeight;
		skyData.Cloud.TracingMaxDistance = cloud.TracingMaxDistance;
		skyData.Cloud.ViewRaySampleMultiplier = std::clamp(cloud.ViewRaySampleMultiplier, int32{ 1 }, int32{ 2 });
		skyData.Cloud.CloudCoverage = cloud.CloudCoverage;
		skyData.Cloud.CloudDensity = cloud.CloudDensity;
		if (environment.Weather.Overcast > 0.0f)
		{
			skyData.Cloud.CloudCoverage = glm::mix(cloud.CloudCoverage, std::max(cloud.CloudCoverage, 0.9f), environment.Weather.Overcast);
			skyData.Cloud.CloudDensity *= 1.0f + 0.2f * environment.Weather.Overcast;
		}
		skyData.Cloud.WeatherScale = 1.0f / std::max(cloud.WeatherMapSize, 100.0f);
		skyData.Cloud.WeatherMapClearThreshold = std::isfinite(cloud.WeatherMapClearThreshold)
			? std::clamp(cloud.WeatherMapClearThreshold, 0.0f, 1.0f) : 0.0f;
		skyData.Cloud.ShapeScale = 1.0f / std::max(cloud.ShapeNoiseSize, 50.0f);
		skyData.Cloud.DetailScale = 1.0f / std::max(cloud.DetailNoiseSize, 10.0f);
		skyData.Cloud.DetailErosionStrength = std::isfinite(cloud.DetailErosionStrength)
			? std::clamp(cloud.DetailErosionStrength, 0.0f, 1.0f) : 1.0f;
		skyData.Cloud.VerticalShapeStrength = std::isfinite(cloud.VerticalShapeStrength)
			? std::clamp(cloud.VerticalShapeStrength, 0.0f, 1.0f) : 0.0f;
		skyData.Cloud.AmbientOcclusionStrength = std::isfinite(cloud.AmbientOcclusionStrength)
			? std::clamp(cloud.AmbientOcclusionStrength, 0.0f, 1.0f) : 0.0f;
		skyData.Cloud.SunTransmittanceMaxSteps = std::clamp(cloud.SunTransmittanceMaxSteps, int32{ 4 }, int32{ 8 });
		skyData.Cloud.SunShadowConeAngle = std::isfinite(cloud.SunShadowConeAngle)
			? std::clamp(cloud.SunShadowConeAngle, 0.0f, 3.0f) : 0.0f;
		skyData.Cloud.CloudDebugView = std::clamp(cloud.CloudDebugView, int32{ 0 }, int32{ 10 });
		skyData.Cloud.DebugViewStepMeters = std::isfinite(cloud.DebugViewStepMeters)
			? std::clamp(cloud.DebugViewStepMeters, 25.0f, 1000.0f) : 100.0f;
		skyData.Cloud.DebugLightStepMeters = std::isfinite(cloud.DebugLightStepMeters)
			? std::clamp(cloud.DebugLightStepMeters, 25.0f, 1000.0f) : 100.0f;
		skyData.Cloud.MultipleScatteringSoftness = std::isfinite(cloud.MultipleScatteringSoftness)
			? std::clamp(cloud.MultipleScatteringSoftness, 0.0f, 1.0f) : 0.0f;
		skyData.Cloud.WindDirection = cloud.WindDirection;
		skyData.Cloud.WindSpeed = cloud.WindSpeed;
		const vec2 direction(wind.directionSpeedStrength);
		if (cloud.UseSceneWind && glm::dot(direction, direction) > 0.0f)
		{
			skyData.Cloud.WindDirection = vec3(direction.x, 0.0f, direction.y);
			skyData.Cloud.WindSpeed = wind.directionSpeedStrength.z;
		}
		skyData.Cloud.MorphSpeed = cloud.MorphSpeed;
		skyData.Cloud.CloudAlbedo = cloud.CloudAlbedo;
		skyData.Cloud.ExtinctionFactor = cloud.ExtinctionFactor;
		skyData.Cloud.PowderExtinction = cloud.PowderExtinction;
	}

	return skyData;
}

void Engine::DeferredSceneRenderer::SubmitLightingPass(const CameraBuffer& cameraBuffer, const CameraBuffer& sceneCamera, Scene* targetScene,
	const SkyAtmosphereData& skyData, const SceneEnvironment& environment, const DeferredScenePassBindings& passes,
	bool useRaytracedShadow, bool useRaytracedReflection, EAmbientOcclusionMode ambientOcclusion, const vec2& previousJitterNDC,
	bool useProbeGI, RHITexture* transmittanceLut, RHITexture* multipleScatteringLut)
{
	// 프로젝트 조명 셰이더가 실행 중에 새로 생겼으면 재시작 없이 PS를 다시 고른다. 실패하면 이전 파이프라인을 유지한다.
	if (m_LightingShaderGeneration != Engine::GetLightingPixelShaderGeneration())
	{
		RHIPipeline* previous = m_LightingPipeline;
		if (!CreateLightingPipeline())
			m_LightingPipeline = previous;
	}

	const auto* sky = environment.Sky;
	const FogData fogData = BuildSceneFogData(environment);
	const auto waterData = BuildWaterLighting(environment, skyData, targetScene, fogData, sceneCamera);
	vec2 cloudShadow{ 0.0f };
	const auto atmosphereSun = environment.Celestial.Sun;
	if (const auto* cloud = environment.Clouds; sky && cloud && cloud->CastCloudShadows &&
		atmosphereSun != entt::null && std::isfinite(cloud->CloudShadowStrength) && std::isfinite(cloud->CloudShadowScale))
	{
		cloudShadow.x = std::clamp(cloud->CloudShadowStrength, 0.0f, 1.0f);
		cloudShadow.y = std::clamp(cloud->CloudShadowScale, 0.0f, 4.0f);
	}

	// Complete texture residency before the render pass starts.
	const auto irradiance = sky ? sky->IrradianceMap : ResourceHandle<Texture>{};
	const auto prefiltered = sky ? sky->PrefilteredMap : ResourceHandle<Texture>{};
	const auto brdfLut = sky ? sky->BRDFLutMap : ResourceHandle<Texture>{};
	const f32 iblIntensity = sky ? sky->IBLIntensity : 1.0f;
	const f32 shadowAmbientFloor = sky ? sky->ShadowAmbientFloor : 0.15f;
	for (auto* texture : { irradiance.Get(), prefiltered.Get(), brdfLut.Get() })
		if (texture) static_cast<void>(texture->EnsureResident());

	const auto getCube = [](Texture* texture) -> RHITexture*
		{
			return texture && texture->GetRHITexture() && texture->GetRHITexture()->GetDimension() == ETextureDimension::TextureCube
				? texture->GetRHITexture() : nullptr;
		};
	const bool hasManualIbl = getCube(irradiance.Get()) || getCube(prefiltered.Get());
	RHIPipeline* skyCapture = nullptr;
	RHIPipeline* skyFilter = nullptr;
	const f32 skyIblThreshold = sky ? sky->DynamicIBLUpdateThresholdDeg : 1.0f;
	if (!hasManualIbl && sky && sky->EnableDynamicSkyIBL && passes.AcceptSceneMeshes &&
		Renderer::Get().GetRHIType() == ERHIType::DirectX12)
	{
		skyCapture = GetRaytracingPipeline(L"Resources/Shader/SkyIblCaptureCS", L"skyIblCaptureCS.cso", m_SkyIblCaptureShaderMissing);
		skyFilter = GetRaytracingPipeline(L"Resources/Shader/SkyIblFilterCS", L"skyIblFilterCS.cso", m_SkyIblFilterShaderMissing);
	}

	RHIPipeline* skyView = nullptr;
	const auto* forwardPass = RenderPassManager::Get().GetRenderPassByID(passes.ForwardOpaque);
	const int32 cloudTraceDivisor = environment.Clouds ? std::clamp(environment.Clouds->CloudRenderPassMode, int32{ 0 }, int32{ 2 }) : 0;
	const bool cloudTemporal = cloudTraceDivisor == 2 && environment.Clouds->EnableCloudTemporalReconstruction;
	RHIPipeline* cloudTrace = nullptr;
	const auto& cloud = skyData.Cloud;
	if (sky && cloud.EnableClouds != 0u && cloud.CloudDebugView == 0 && cloudTraceDivisor > 0 &&
		cloud.CloudCoverage > 0.0f && cloud.CloudDensity > 0.0f && cloud.LayerHeight > 0.0f && cloud.TracingMaxDistance > 0.0f &&
		passes.AcceptSceneMeshes && forwardPass && forwardPass->IsEnabled() && forwardPass->GetRenderTargetCount() > 0 &&
		sceneCamera.projMatrix[3][3] == 0.0f && Renderer::Get().GetRHIType() == ERHIType::DirectX12)
	{
		cloudTrace = GetRaytracingPipeline(L"Resources/Shader/CloudTraceCS", L"cloudTraceCS.cso", m_CloudTraceShaderMissing);
	}
	if (sky && sky->EnableSkyViewLut && transmittanceLut &&
		(cloud.EnableClouds == 0u || (sky->EnableSkyViewLutWithClouds && cloudTrace)) &&
		passes.AcceptSceneMeshes && forwardPass && forwardPass->IsEnabled())
		skyView = GetRaytracingPipeline(L"Resources/Shader/SkyViewLutCS", L"skyViewLutCS.cso", m_SkyViewShaderMissing);
	RHIPipeline* cloudSunCache = nullptr;
	if (cloudTrace && cloudTraceDivisor == 2 && environment.Clouds->EnableCloudSunCache && cloud.ExtinctionFactor > 0.0f)
		cloudSunCache = GetRaytracingPipeline(L"Resources/Shader/CloudSunCacheCS", L"cloudSunCacheCS.cso", m_CloudSunCacheShaderMissing);

	RHIPipeline* aerialPipeline = nullptr;
	// The LUT rays start at the camera position, as in the perspective projection.
	if (sky && sky->EnableAerialPerspective && transmittanceLut && passes.AcceptSceneMeshes && sceneCamera.projMatrix[3][3] == 0.0f)
		aerialPipeline = GetRaytracingPipeline(L"Resources/Shader/AerialPerspectiveLutCS",
			L"aerialPerspectiveLutCS.cso", m_AerialPerspectiveShaderMissing);

	Texture* defaultLut = nullptr;
	const auto* lut = brdfLut.Get();
	if ((hasManualIbl || (skyCapture && skyFilter)) && (!lut || !lut->GetRHITexture()))
		defaultLut = IBLManager::Get().GetDefaultBRDFLUT();

	ResourceHandle<Texture> cloudShape;
	ResourceHandle<Texture> cloudWeather;
	if (ResourceManager::IsCreated())
	{
		auto& resources = ResourceManager::Get();
		cloudShape = resources.GetResourceHandle<Texture>(CloudResources::BaseShapeKey);
		cloudWeather = resources.GetResourceHandle<Texture>(CloudResources::WeatherMapKey);
		for (auto* texture : { cloudShape.Get(), cloudWeather.Get() })
			if (texture) static_cast<void>(texture->EnsureResident());
	}

	Engine::Renderer::Get().SubmitCustomCommand(
		[this, cameraBuffer, sceneCamera, targetScene, skyData, fogData, irradiance, prefiltered, brdfLut, defaultLut, getCube,
			cloudShape, cloudWeather, transmittanceLut, multipleScatteringLut, waterData, waterPassID = passes.ForwardTransparent, waterOitPassID = m_OitAccumPassID,
			iblIntensity, shadowAmbientFloor, skyIblThreshold, skyCapture, skyFilter, skyView, aerialPipeline, cloudShadow, atmosphereSun,
			forwardOpaque = passes.ForwardOpaque, cloudTrace, cloudTraceDivisor, cloudTemporal, cloudSunCache, inputs = passes.LightingInputs,
			pointDepth = passes.PointShadowInput, acceptSceneMeshes = passes.AcceptSceneMeshes, viewID = passes.Geometry, useRaytracedShadow, useRaytracedReflection,
			raytracedOverrides = m_RaytracedShadowOverrides, ambientOcclusion, previousJitterNDC, useProbeGI,
			probeGIVolume = m_ProbeGIVolume, probeGIDebugView = m_ProbeGIDebugView, useSubsurface = m_SubsurfaceActive](f32, Engine::RenderPass*) -> Engine::EResult
		{
			auto* rhi = Engine::Renderer::Get().GetRHI();
			auto& rtMgr = Engine::RenderTargetManager::Get();
			auto* sampler = Engine::SamplerManager::Get().GetDefaultSampler();
			if (!rhi || !sampler || !m_LightingPipeline) return Engine::EResult::Fail;
			auto& lightManager = Engine::LightManager::Get();
			// DX12's shared compute resource table requires the light buffer before the sky dispatch.
			if (acceptSceneMeshes && Engine::IsFailure(lightManager.Bind(0)))
				return Engine::EResult::Fail;

			auto* aerialLut = aerialPipeline
				? UpdateAtmosphereViewLut(m_AerialPerspectiveLut, true, *rhi, *aerialPipeline, *sampler,
					sceneCamera.cameraPosition, skyData, transmittanceLut, multipleScatteringLut)
				: nullptr;

			const double frameTime = TimeManager::Get().GetTotalTime();
			auto* shapeTexture = cloudShape.Get();
			auto* weatherTexture = cloudWeather.Get();
			auto* shapeRHI = shapeTexture ? shapeTexture->GetRHITexture() : nullptr;
			auto* weatherRHI = weatherTexture ? weatherTexture->GetRHITexture() : nullptr;
			DynamicSkyIblMaps dynamicIbl{};
			if (targetScene && skyCapture && skyFilter)
				dynamicIbl = IBLManager::Get().UpdateDynamicSky(*rhi, *targetScene, skyData, skyIblThreshold,
					frameTime, skyCapture, skyFilter, sampler, shapeRHI, weatherRHI, transmittanceLut, multipleScatteringLut);

			CameraBuffer camBuf = cameraBuffer;
			camBuf.time = static_cast<f32>(frameTime);
			CameraBuffer sceneCamBuf = sceneCamera;
			sceneCamBuf.time = camBuf.time;
			auto* skyPass = (cloudTrace || skyView) ? RenderPassManager::Get().GetRenderPassByID(forwardOpaque) : nullptr;
			RHITexture* cloudTexture = nullptr;
			if (skyPass && skyPass->IsEnabled() && cloudTrace && shapeRHI && weatherRHI)
			{
				cloudTexture = TraceCloudView(*rhi, *cloudTrace, *sampler, skyPass->GetRenderTargetName(0), sceneCamBuf,
					cameraBuffer.projMatrix, targetScene, frameTime, skyData, *shapeRHI, *weatherRHI,
					static_cast<uint32>(cloudTraceDivisor), cloudTemporal, cloudSunCache);
			}
			else
				m_CloudTemporal.History.Reset();
			if (skyPass && skyPass->IsEnabled())
			{
				// The cloud-free LUT is optional when the separate cloud target was produced this frame.
				auto* lut = skyView && (skyData.Cloud.EnableClouds == 0u || cloudTexture)
					? UpdateAtmosphereViewLut(m_SkyViewLut, false, *rhi, *skyView, *sampler, sceneCamera.cameraPosition,
						skyData, transmittanceLut, multipleScatteringLut) : nullptr;
				if (cloudTexture || lut)
				{
					auto screenSky = skyData;
					screenSky.CloudTargetDivisor = cloudTexture ? static_cast<uint32>(cloudTraceDivisor) : 0u;
					screenSky.UseSkyViewLut = lut ? 1u : 0u;
					skyPass->SetPassConstantStruct(3, screenSky);
					skyPass->SetPassSampledTexture(CloudTraceSlot, cloudTexture);
					skyPass->SetPassSampledTexture(SkyViewSlot, lut);
				}
			}
			const auto& sourceNames = inputs;
			bool useTiledCulling = false;
			// 1. 타일 기반 광원 컬링 Compute Shader 디스패치 (메인 씬인 경우에만 그래픽스 상태 확립 전에 선행 실행)
			if (acceptSceneMeshes)
			{
				if (auto* posRT = rtMgr.GetRenderTarget(sourceNames[4]))
				{
					if (auto* posTex = posRT->GetTexture())
						useTiledCulling = Engine::IsSuccess(lightManager.DispatchLightCulling(sceneCamBuf, posTex));
				}
			}
			// 2. 조명 그래픽스 파이프라인 바인딩 (모든 그래픽스 리소스 바인딩보다 먼저 실행하여 Root Signature 상태 확립)
			if (Engine::IsFailure(rhi->BindPipeline(m_LightingPipeline)))
				return Engine::EResult::Fail;
			// 3. 카메라 버퍼 바인딩 (slot 0 -> b0, space0). 반사 누적은 지터가 없는 카메라로 이전 화면을 찾는다.
			if (Engine::IsFailure(rhi->BindConstantBuffer(&camBuf, sizeof(CameraBuffer), 0)))
				return Engine::EResult::Fail;
			// 4. FogData (b0, space3)
			if (Engine::IsFailure(rhi->BindConstantBuffer(&fogData, sizeof(fogData), 2)))
				return Engine::EResult::Fail;
			// 5. GBuffer RT0~4 (t0~t4), ShadingData (t17), ShadowDepth (t5, space3) 바인딩 및 Root Parameter 8번 Sampler Table 설정
			for (uint32 i = 0; i < sourceNames.size(); ++i)
			{
				auto* source = rtMgr.GetRenderTarget(sourceNames[i]);
				if (!source || !source->GetTexture()) return Engine::EResult::Fail;
				const uint32 slot = i < 5 ? i : (i == 5 ? 17u : 5u);
				if (Engine::IsFailure(rhi->BindTextureSampler(source->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + slot)))
					return Engine::EResult::Fail;
			}
			// 5-1. Point Light TextureCube 바인딩 (t7, space3)
			if (auto* pointShadowRT = rtMgr.GetRenderTarget(pointDepth))
			{
				if (auto* pointShadowTex = pointShadowRT->GetTexture())
				{
					if (Engine::IsFailure(rhi->BindTextureSampler(pointShadowTex, sampler, MAX_MATERIAL_TEXTURE_SLOTS + 7)))
						return Engine::EResult::Fail;
				}
			}
			// 6. 타일 결과 버퍼 바인딩 (슬롯 1 -> t8, 슬롯 2 -> t9)
			if (auto* gridBuf = lightManager.GetTileLightGridBuffer())
				rhi->BindStorageBuffer(gridBuf, 1);
			if (auto* idxBuf = lightManager.GetTileLightIndexBuffer())
				rhi->BindStorageBuffer(idxBuf, 2);
			// 7. 독립 프리뷰 광원 버퍼 바인딩 (slot 0 -> t6, space3)
			ShadowLightSet localShadowLights;
			uint32 localAtmosphereSunIndex = INVALID_SHADOW_LIGHT;
			if (!acceptSceneMeshes)
			{
				// [격리] 독립 프리뷰(Thumbnail, MatPreview)는 자체 버퍼를 바인딩하여 씬 뷰포트의 LightManager 오염 방지
				const uint32 frameIndex = rhi->GetFrameResourceIndex();
				constexpr uint32 headerSize = sizeof(LightBufferHeader);
				const uint32 totalSize = headerSize + static_cast<uint32>(sizeof(GPULight)) * MAX_LIGHTS;
				if (!m_LocalLightBuffer[frameIndex])
				{
					std::vector<uint8> zeros(totalSize, 0);
					m_LocalLightBuffer[frameIndex] = rhi->CreateBuffer(zeros.data(), totalSize, sizeof(GPULight), ERHIBufferType::Structured);
				}
				if (m_LocalLightBuffer[frameIndex])
				{
					std::vector<uint8> data(totalSize, 0);
					auto* header = reinterpret_cast<LightBufferHeader*>(data.data());
					auto* gpuLights = reinterpret_cast<GPULight*>(data.data() + headerSize);
					uint32 count = 0;
					if (targetScene)
					{
						auto view = targetScene->GetRegistry().view<Engine::LightComponent>();
						for (const auto entity : view)
						{
							if (count >= MAX_LIGHTS) break;
							const auto& light = view.get<Engine::LightComponent>(entity);
							if (!IsComponentEnabled(targetScene->GetRegistry(), entity, light)) continue;
							const auto optGpuLight = light.GetGPULightDesc();
							if (!optGpuLight.has_value()) continue;
							LightManager::AddShadowLight(localShadowLights, light, *optGpuLight, count);
							if (entity == atmosphereSun)
								localAtmosphereSunIndex = count;
							gpuLights[count++] = optGpuLight.value();
						}
						auto remaining = std::span<GPULight>{ gpuLights + count, MAX_LIGHTS - count };
						count += Engine::CompositeVFXSystem::CollectFlashLights(*targetScene, remaining);
					}
					header->NumLights = count;
					m_LocalLightBuffer[frameIndex]->SetData(data.data(), totalSize);
					if (Engine::IsFailure(rhi->BindStorageBuffer(m_LocalLightBuffer[frameIndex], 0)))
						return Engine::EResult::Fail;
				}
			}
			// 7-0. 앰비언트 오클루전 (G-Buffer·광원 버퍼 바인딩을 그대로 사용하는 Compute).
			// 지난 프레임에 t13·t14·t15에 묶은 결과가 남아 있으면 TLAS나 쓰기 텍스처와 겹치므로 먼저 비운다.
			for (const uint32 slot : { AmbientOcclusionSlot, AmbientOcclusionRawSlot, AmbientOcclusionHistorySlot })
				(void)rhi->BindTexture(nullptr, slot);
			Engine::RHITexture* ambientOcclusionTexture = nullptr;
			if (ambientOcclusion != EAmbientOcclusionMode::Off)
			{
				ambientOcclusionTexture = DispatchAmbientOcclusion(*rhi, targetScene, viewID, sourceNames[4], camBuf, sceneCamBuf, ambientOcclusion, previousJitterNDC);
				if (Engine::IsFailure(rhi->BindPipeline(m_LightingPipeline)))
					return Engine::EResult::Fail;
				if (!ambientOcclusionTexture)
				{
					m_AmbientOcclusionActive = EAmbientOcclusionMode::Off;
					if (!m_AmbientOcclusionFailureLogged)
					{
						ENGINE_LOG_ERROR("Ambient occlusion was not produced; only material occlusion is applied this frame.");
						m_AmbientOcclusionFailureLogged = true;
					}
				}
			}
			// 7-1. 레이트레이싱 그림자 마스크 (G-Buffer·카메라·광원 버퍼 바인딩을 그대로 사용하는 Compute)
			DeferredLightingPassData lightingData{};
			const ShadowLightSet& shadowLights = acceptSceneMeshes ? lightManager.GetShadowLights() : localShadowLights;
			lightingData.CascadeShadowLight = shadowLights.CascadeLight;
			lightingData.SpotShadowLight = shadowLights.SpotLight;
			lightingData.PointShadowLight = shadowLights.PointLight;
			// 채널은 이번 프레임 광원 버퍼의 인덱스로 다시 정한다.
			const RaytracedShadowAssignment raytracedLights = useRaytracedShadow ?
				AssignRaytracedShadows(shadowLights, raytracedOverrides) : RaytracedShadowAssignment{};
			if (!raytracedLights.Empty())
			{
				// 조명 패스 안에서 실행되므로 추적 비용을 별도 구간으로 잰다(조명 시간에도 포함된다).
				// 이전 프레임의 출력이 SRV로 남아 있으면 같은 텍스처에 쓸 수 없다.
				(void)rhi->BindTexture(nullptr, RaytracedShadowMaskSlot);
				// 크기가 있는 광원만 누적·필터한다. 번호로 읽는 리소스를 쓸 수 없으면 한 표본의 결과를 그대로 쓴다.
				const bool denoise = HasSoftRaytracedShadow(shadowLights, raytracedLights) && rhi->GetCapabilities().SupportsBindlessResources;
				rhi->BeginPassMetrics(sourceNames[4] + L"_RaytracedShadowMask");
				Engine::RHITexture* shadowMask = DispatchRaytracedShadowMask(*rhi, targetScene, viewID, sourceNames[4], camBuf, raytracedLights, denoise);
				rhi->EndPassMetrics();
				// Compute 파이프라인으로 바뀐 상태를 조명 파이프라인으로 되돌린다(같은 루트 시그니처라 그래픽 바인딩은 유지된다).
				if (Engine::IsFailure(rhi->BindPipeline(m_LightingPipeline)))
					return Engine::EResult::Fail;
				if (shadowMask && Engine::IsSuccess(rhi->BindTextureSampler(shadowMask, sampler, RaytracedShadowMaskSlot)))
				{
					lightingData.RaytracedShadowLights = raytracedLights.Lights;
				}
				else if (!m_RaytracedShadowFailureLogged)
				{
					// 섀도맵에서 TLAS 캐스터를 이미 제외했으므로 이번 프레임에는 해당 그림자가 빠진다.
					ENGINE_LOG_ERROR("Raytraced shadow mask was not produced; casters handled by raytracing are missing from shadows this frame.");
					m_RaytracedShadowFailureLogged = true;
				}
			}
			if (lightManager.HasShadowCastingLights())
				lightingData.Shadow = lightManager.GetShadowData(cameraBuffer);
			// 메인 씬만 타일 기반 컬링을 켜고, 독립 프리뷰는 타일 컬링 없이 전체 스튜디오 광원 순회
			lightingData.UseTiledCulling = useTiledCulling ? 1u : 0u;
			lightingData.UseSubsurfaceScattering = useSubsurface ? 1u : 0u;
			// skyData로부터 태양 방향 및 구름, 대기 조명 데이터 주입
			lightingData.Cloud = skyData.Cloud;
			lightingData.SkyZenithColor = skyData.ZenithColor;
			lightingData.SkyIntensity = skyData.SkyIntensity;
			// 8. IBL textures (t10, t11, t12, space3).
			lightingData.IBLIntensity = iblIntensity;
			lightingData.ShadowAmbientFloor = shadowAmbientFloor;
			auto* irradianceCube = getCube(irradiance.Get());
			auto* prefilteredCube = getCube(prefiltered.Get());
			const bool usesDynamicIbl = !irradianceCube && !prefilteredCube;
			if (!irradianceCube && !prefilteredCube)
			{
				irradianceCube = dynamicIbl.Irradiance;
				prefilteredCube = dynamicIbl.Prefiltered;
			}
			if (!irradianceCube) irradianceCube = prefilteredCube;
			if (!prefilteredCube) prefilteredCube = irradianceCube;
			const bool waterIbl = prefilteredCube && Renderer::Get().GetRHIType() == ERHIType::DirectX12;
			auto* resolvedLut = brdfLut.Get();
			if (!resolvedLut || !resolvedLut->GetRHITexture()) resolvedLut = defaultLut;
			if (irradianceCube && prefilteredCube && resolvedLut && resolvedLut->GetRHITexture())
			{
				if (Engine::IsSuccess(rhi->BindTextureSampler(irradianceCube, sampler, MAX_MATERIAL_TEXTURE_SLOTS + 10)) &&
					Engine::IsSuccess(rhi->BindTextureSampler(prefilteredCube, sampler, MAX_MATERIAL_TEXTURE_SLOTS + 11)) &&
					Engine::IsSuccess(rhi->BindTextureSampler(resolvedLut->GetRHITexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 12)))
					lightingData.HasIBLMaps = 1u;
			}
			m_AmbientSource = lightingData.HasIBLMaps != 0u ? (usesDynamicIbl ? EAmbientSource::DynamicIBL : EAmbientSource::StaticIBL)
				: (lightManager.HasSkyLight() ? EAmbientSource::SkyLight : EAmbientSource::SkyColor);
			// 8-1. 레이트레이싱 반사 (G-Buffer·광원·환경광 바인딩을 그대로 사용하는 Compute)
			if (useRaytracedReflection)
			{
				// 이전 프레임의 출력이 SRV로 남아 있으면 같은 텍스처에 쓸 수 없다.
				(void)rhi->BindTexture(nullptr, RaytracedReflectionSlot);
				RaytracedReflectionInputs reflectionInputs;
				reflectionInputs.SunLight = shadowLights.CascadeLight;
				reflectionInputs.SkyZenith = glm::max(lightingData.SkyZenithColor, vec3(0.05f)) * glm::max(lightingData.SkyIntensity, 0.2f);
				reflectionInputs.IBLIntensity = lightingData.IBLIntensity;
				reflectionInputs.HasIBLMaps = lightingData.HasIBLMaps != 0u;
				rhi->BeginPassMetrics(sourceNames[4] + L"_RaytracedReflection");
				Engine::RHITexture* reflection = DispatchRaytracedReflection(*rhi, targetScene, viewID, sourceNames[4], camBuf, reflectionInputs);
				rhi->EndPassMetrics();
				if (Engine::IsFailure(rhi->BindPipeline(m_LightingPipeline)))
					return Engine::EResult::Fail;
				if (reflection && Engine::IsSuccess(rhi->BindTextureSampler(reflection, sampler, RaytracedReflectionSlot)))
				{
					lightingData.UseRaytracedReflections = 1u;
				}
				else if (!m_RaytracedReflectionFailureLogged)
				{
					ENGINE_LOG_ERROR("Raytraced reflections were not produced; environment reflections are used instead.");
					m_RaytracedReflectionFailureLogged = true;
				}
			}
			// 8-2. 프로브 GI 갱신 (광원·환경광 바인딩을 그대로 사용하는 Compute). 이번 프레임에 갱신한 아틀라스만 조명에 쓴다.
			bool probeGIBound = false;
			if (useProbeGI)
			{
				RaytracedReflectionInputs probeEnvironment;
				probeEnvironment.SkyZenith = glm::max(lightingData.SkyZenithColor, vec3(0.05f)) * glm::max(lightingData.SkyIntensity, 0.2f);
				probeEnvironment.IBLIntensity = lightingData.IBLIntensity;
				probeEnvironment.HasIBLMaps = lightingData.HasIBLMaps != 0u;
				ProbeGIAtlases atlases;
				rhi->BeginPassMetrics(sourceNames[4] + L"_ProbeGIUpdate");
				const bool updated = DispatchProbeGIUpdate(*rhi, targetScene, viewID, sourceNames[4], probeGIVolume, probeEnvironment, atlases);
				rhi->EndPassMetrics();
				if (Engine::IsFailure(rhi->BindPipeline(m_LightingPipeline)))
					return Engine::EResult::Fail;
				// 재질 슬롯 2·3·4(t2·t3·t4, space1)에 기본 선형 샘플러로 묶는다. 셰이더는 gBufferSampler로 읽는다.
				probeGIBound = updated && Engine::IsSuccess(rhi->BindTextureSampler(atlases.Irradiance, sampler, ProbeGIIrradianceSlot)) &&
					Engine::IsSuccess(rhi->BindTextureSampler(atlases.Distance, sampler, ProbeGIDistanceSlot)) &&
					Engine::IsSuccess(rhi->BindTextureSampler(atlases.ProbeData, sampler, ProbeGIProbeDataSlot));
				if (probeGIBound)
				{
					const ProbeGrid::GridDesc& grid = probeGIVolume.Grid;
					ProbeGILightingData& gi = lightingData.ProbeGI;
					gi.Enabled = 1u;
					gi.GridOrigin = grid.Origin;
					gi.GridSpacing = grid.Spacing;
					gi.GridCounts = { grid.Counts.X, grid.Counts.Y, grid.Counts.Z };
					gi.Intensity = probeGIVolume.Intensity;
					gi.BlendDistance = probeGIVolume.BlendDistance;
					gi.NormalBias = probeGIVolume.NormalBias;
					gi.ViewBias = probeGIVolume.ViewBias;
					gi.DebugView = probeGIDebugView ? 1u : 0u;
				}
				else if (!m_ProbeGIFailureLogged)
				{
					ENGINE_LOG_ERROR("Probe GI was not updated this frame; the previous ambient lighting is used instead.");
					m_ProbeGIFailureLogged = true;
				}
			}
			// 8-3. 앰비언트 오클루전 결과 (t13). 그림자·반사·프로브 Compute가 TLAS를 쓰고 난 뒤에 묶는다.
			if (ambientOcclusionTexture && Engine::IsSuccess(rhi->BindTextureSampler(ambientOcclusionTexture, sampler, AmbientOcclusionSlot)))
				lightingData.UseAmbientOcclusion = 1u;
			// 8-4. 반투명 투과율 섀도맵 (t5, space1). 쓰지 못하면 셰이더가 섀도맵 필터만 쓴다.
			Engine::RHITexture* translucentShadowTexture = nullptr;
			if (m_TranslucentShadowActive)
			{
				if (auto* translucentShadow = rtMgr.GetRenderTarget(m_TranslucentShadowTargetName))
					translucentShadowTexture = translucentShadow->GetTexture();
			}
			if (translucentShadowTexture && Engine::IsSuccess(rhi->BindTextureSampler(translucentShadowTexture, sampler, TranslucentShadowSlot)))
				lightingData.UseTranslucentShadow = 1u;
			if (aerialLut && IsSuccess(rhi->BindTextureSampler(aerialLut, sampler, AerialPerspectiveSlot)))
			{
				const auto sun = glm::length(skyData.SunDirection) > 0.001f
					? glm::normalize(skyData.SunDirection) : glm::normalize(vec3(0.4f, 0.7f, -0.5f));
				const auto color = glm::length(skyData.SunColor) > 0.001f ? skyData.SunColor : vec3(1.0f, 0.95f, 0.85f);
				const float intensity = skyData.SunIntensity > 0.001f ? skyData.SunIntensity : 2.5f;
				const float skyIntensity = skyData.SkyIntensity > 0.001f ? skyData.SkyIntensity : 1.0f;
				lightingData.Aerial = { sun, 1u, color * (intensity * skyIntensity * 20.0f) };
			}
			if (waterIbl || lightingData.Aerial.Enabled != 0u)
			{
				auto surfaceLighting = waterData;
				surfaceLighting.HasPrefilteredMap = waterIbl ? 1u : 0u;
				surfaceLighting.Aerial = lightingData.Aerial;
				for (const auto passID : { waterPassID, waterOitPassID })
				{
					if (auto* pass = RenderPassManager::Get().GetRenderPassByID(passID); pass && pass->IsEnabled())
					{
						pass->SetPassSampledTexture(WaterReflectionSlot, waterIbl ? prefilteredCube : nullptr);
						pass->SetPassSampledTexture(AerialPerspectiveSlot, lightingData.Aerial.Enabled ? aerialLut : nullptr);
						pass->SetPassConstantStruct(3, surfaceLighting);
					}
				}
			}
			// 9. 조명 패스 상수 버퍼 바인딩 (slot 3 -> b1, space3)
			const uint32 sunIndex = acceptSceneMeshes ? lightManager.GetAtmosphereSunIndex(targetScene) : localAtmosphereSunIndex;
			if (sunIndex != INVALID_SHADOW_LIGHT && cloudShadow.x > 0.0f && cloudShadow.y > 0.0f && shapeRHI && weatherRHI &&
				Engine::IsSuccess(rhi->BindTextureSampler(shapeRHI, sampler, 0)) &&
				Engine::IsSuccess(rhi->BindTextureSampler(weatherRHI, sampler, 1)))
			{
				lightingData.CloudShadowLight = sunIndex;
				lightingData.CloudShadowStrength = cloudShadow.x;
				lightingData.CloudShadowScale = cloudShadow.y;
			}
			if (Engine::IsFailure(rhi->BindConstantBuffer(&lightingData, sizeof(lightingData), 3)))
				return Engine::EResult::Fail;
			// 10. 조명은 접촉 그림자에서 G-Buffer 위치를 화면 좌표로 다시 찾으므로 G-Buffer를 그린 카메라로 바꾼다.
			if (Engine::IsFailure(rhi->BindConstantBuffer(&sceneCamBuf, sizeof(CameraBuffer), 0)))
				return Engine::EResult::Fail;
			// 11. 풀스크린 쿼드 조명 합성 실행
			if (Engine::IsFailure(rhi->Draw(3)))
				return Engine::EResult::Fail;
			if (lightingData.Aerial.Enabled)
				(void)rhi->BindTexture(nullptr, AerialPerspectiveSlot);
			// t13에 남은 AO가 다른 뷰포트의 TLAS 바인딩과 겹치지 않게 비운다(이미 기록한 Draw에는 영향이 없다).
			if (ambientOcclusionTexture)
				(void)rhi->BindTexture(nullptr, AmbientOcclusionSlot);
			// 다음 프레임에 투과율 패스가 이 타깃에 쓰므로 읽기 바인딩을 남기지 않는다.
			if (translucentShadowTexture)
				(void)rhi->BindTexture(nullptr, TranslucentShadowSlot);
			// 다음 프레임 갱신 Compute가 같은 아틀라스에 쓰므로 읽기 바인딩을 남기지 않는다.
			if (probeGIBound)
			{
				for (const uint32 slot : { ProbeGIIrradianceSlot, ProbeGIDistanceSlot, ProbeGIProbeDataSlot })
					(void)rhi->BindTexture(nullptr, slot);
			}
			return Engine::EResult::Success;
		},
		passes.Lighting
	);
}

Engine::ShadowLightSet Engine::DeferredSceneRenderer::CollectViewShadowLights(Engine::Scene* scene, bool usesGlobalLights) const
{
	// 메인 뷰포트는 LightManager가 모은 활성 씬 전체의 광원을, 독립 프리뷰는 자기 씬의 광원만 사용한다.
	std::vector<Engine::Scene*> scenes;
	if (usesGlobalLights && Engine::SceneManager::IsCreated())
		scenes = Engine::SceneManager::Get().GetActiveScenes();
	else
		scenes.push_back(scene);
	return Engine::LightManager::CollectShadowLights(scenes);
}

bool Engine::DeferredSceneRenderer::FindProbeGIVolume(Engine::Scene* scene, const vec3& cameraPosition, ProbeGIVolumeData& volume)
{
	if (!scene)
		return false;
	auto& registry = scene->GetRegistry();
	bool found = false;
	f32 bestDistance = 0.0f;
	for (auto [entity, component, transform] : registry.view<Engine::ProbeGIVolumeComponent, Engine::WorldTransformComponent>().each())
	{
		if (!IsComponentEnabled(registry, entity, component))
			continue;
		if (const auto* flags = registry.try_get<Engine::FlagComponent>(entity); flags && !flags->IsActiveInHierarchy())
			continue;
		const ProbeGrid::GridDesc grid = ProbeGrid::MakeGrid(vec3(transform.worldMatrix[3]), component.Size,
			component.ProbeCountX, component.ProbeCountY, component.ProbeCountZ);
		// 볼륨은 뷰마다 하나만 쓴다. 카메라를 담은 볼륨을, 없으면 가장 가까운 볼륨을 고른다.
		const f32 distance = ProbeGrid::DistanceToVolume(grid, cameraPosition);
		if (found && distance >= bestDistance)
			continue;
		found = true;
		bestDistance = distance;
		volume.Grid = grid;
		volume.RaysPerProbe = ProbeGrid::ClampRaysPerProbe(component.RaysPerProbe);
		volume.ProbesPerFrame = component.ProbesPerFrame;
		volume.Hysteresis = glm::clamp(component.Hysteresis, 0.0f, 0.99f);
		volume.Intensity = glm::max(component.Intensity, 0.0f);
		volume.BlendDistance = glm::max(component.BlendDistance, 0.0f);
		volume.NormalBias = glm::clamp(component.NormalBias, 0.0f, 1.0f);
		volume.ViewBias = glm::clamp(component.ViewBias, 0.0f, 1.0f);
	}
	return found;
}

bool Engine::DeferredSceneRenderer::DispatchProbeGIUpdate(Engine::RHI& rhi, Engine::Scene* scene, RenderPassID viewID,
	const std::wstring& positionTargetName, const ProbeGIVolumeData& volume, const RaytracedReflectionInputs& env,
	ProbeGIAtlases& atlases)
{
	atlases = {};
	if (!scene || !Engine::RaytracingSceneManager::IsCreated())
		return false;
	auto& raytracing = Engine::RaytracingSceneManager::Get();
	Engine::RHIAccelerationStructure* topLevel = raytracing.GetTopLevelAS(scene, viewID);
	const Engine::uint32 instanceTable = raytracing.GetInstanceTableIndex(scene, viewID);
	if (!topLevel || instanceTable == Engine::RHI::INVALID_BINDLESS_INDEX)
		return false;

	Engine::RHIPipeline* tracePipeline = GetRaytracingPipeline(ProbeGITraceShaderKey, ProbeGITraceShaderFile, m_ProbeGITraceShaderMissing);
	Engine::RHIPipeline* relocatePipeline = GetRaytracingPipeline(ProbeGIRelocateShaderKey, ProbeGIRelocateShaderFile, m_ProbeGIRelocateShaderMissing);
	Engine::RHIPipeline* irradiancePipeline = GetRaytracingPipeline(ProbeGIIrradianceShaderKey, ProbeGIIrradianceShaderFile, m_ProbeGIIrradianceShaderMissing);
	Engine::RHIPipeline* distancePipeline = GetRaytracingPipeline(ProbeGIDistanceShaderKey, ProbeGIDistanceShaderFile, m_ProbeGIDistanceShaderMissing);
	if (!tracePipeline || !relocatePipeline || !irradiancePipeline || !distancePipeline)
		return false;

	const ProbeGrid::GridCounts& counts = volume.Grid.Counts;
	const auto frame = m_ProbeGISchedule.Begin(volume.Grid, scene, volume.ProbesPerFrame);
	if (frame.UpdateCount == 0u)
		return false;

	// 아틀라스와 프로브 상태는 격자 크기, 광선 결과는 (광선 수 × 이번 프레임 갱신 수) 크기다.
	// 아틀라스나 상태를 새로 만들거나 크기를 바꾸면 내용이 정해지지 않으므로 일정이 비우기부터 다시 시작한다.
	const ProbeGrid::AtlasSize irradianceSize = ProbeGrid::GetAtlasSize(counts, ProbeGrid::IrradianceTexels);
	const ProbeGrid::AtlasSize distanceSize = ProbeGrid::GetAtlasSize(counts, ProbeGrid::DistanceTexels);
	struct TargetInfo { const wchar_t* Suffix; Engine::uint32 Width; Engine::uint32 Height; };
	const TargetInfo targetInfos[ProbeGITargetCount] = {
		{ L"_ProbeGIRayData", volume.RaysPerProbe, frame.UpdateCount },
		{ L"_ProbeGIIrradiance", irradianceSize.Width, irradianceSize.Height },
		{ L"_ProbeGIDistance", distanceSize.Width, distanceSize.Height },
		{ L"_ProbeGIProbeData", counts.X * counts.Y, counts.Z },
	};
	std::array<Engine::RHITexture*, ProbeGITargetCount> textures{};
	for (int index = 0; index < ProbeGITargetCount; ++index)
	{
		const std::wstring name = positionTargetName + targetInfos[index].Suffix;
		Engine::RenderTarget* existing = Engine::RenderTargetManager::Get().GetRenderTarget(name);
		if (index != ProbeGIRayData && (!existing || existing->GetWidth() != targetInfos[index].Width || existing->GetHeight() != targetInfos[index].Height))
			m_ProbeGISchedule.Reset();
		Engine::RenderTarget* target = EnsureOwnedTarget(name, Engine::ETextureFormat::R16G16B16A16_FLOAT,
			targetInfos[index].Width, targetInfos[index].Height, m_ProbeGITargetNames[index]);
		if (!target)
			return false;
		textures[index] = target->GetTexture();
	}
	// 위에서 일정을 초기화했을 수 있으므로 다시 받는다(같은 프레임에 두 번 불러도 Commit 전에는 같은 값이다).
	const auto scheduled = m_ProbeGISchedule.Begin(volume.Grid, scene, volume.ProbesPerFrame);

	ProbeGIUpdateParams params{};
	params.GridOrigin = volume.Grid.Origin;
	params.GridSpacing = volume.Grid.Spacing;
	params.GridCounts = { counts.X, counts.Y, counts.Z };
	params.ProbeCount = counts.Total();
	params.RaysPerProbe = volume.RaysPerProbe;
	params.UpdateCount = scheduled.UpdateCount;
	params.FirstProbe = scheduled.FirstProbe;
	params.FreshCount = scheduled.FreshCount;
	params.InstanceTable = instanceTable;
	const mat3 rotation = ProbeGrid::RandomRayRotation(scheduled.Index);
	params.RayRotation0 = vec4(rotation[0][0], rotation[1][0], rotation[2][0], 0.0f);
	params.RayRotation1 = vec4(rotation[0][1], rotation[1][1], rotation[2][1], 0.0f);
	params.RayRotation2 = vec4(rotation[0][2], rotation[1][2], rotation[2][2], 0.0f);
	params.SkyZenith = env.SkyZenith;
	params.IBLIntensity = env.IBLIntensity;
	params.HasIBLMaps = env.HasIBLMaps ? 1u : 0u;
	params.Hysteresis = volume.Hysteresis;
	// DDGI처럼 대각선 간격의 1.5배까지만 거리를 기록한다. 그보다 먼 면은 가시성 검사에서 차이가 없다.
	params.MaxProbeDistance = glm::length(volume.Grid.Spacing) * 1.5f;
	params.BlendDistance = volume.BlendDistance;
	params.SampleNormalBias = volume.NormalBias;
	params.SampleViewBias = volume.ViewBias;

	const auto dispatch = [&](const wchar_t* name, Engine::RHIPipeline* pipeline, Engine::RHITexture* output, bool traces,
		Engine::uint32 groupsX, Engine::uint32 groupsY)
		{
			rhi.BeginPassMetrics(positionTargetName + name);
			bool succeeded = Engine::IsSuccess(rhi.BindPipeline(pipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 3));
			if (succeeded && traces)
				succeeded = Engine::IsSuccess(rhi.BindAccelerationStructure(topLevel, RaytracedShadowTLASSlot));
			succeeded = succeeded && Engine::IsSuccess(rhi.BindComputeStorageTexture(output, 0)) &&
				Engine::IsSuccess(rhi.Dispatch(groupsX, groupsY, 1u));
			rhi.EndPassMetrics();
			return succeeded;
		};

	// 0. 새로 시작하면 모든 프로브 칸을 0으로, 프로브 상태를 격자 위치·켠 상태로 비운다(행·스레드 = 프로브 번호).
	if (scheduled.Clear)
	{
		params.ClearAll = 1u;
		if (!dispatch(L"_ProbeGIClear", irradiancePipeline, textures[ProbeGIIrradiance], false, params.ProbeCount, 1u) ||
			!dispatch(L"_ProbeGIClear", distancePipeline, textures[ProbeGIDistance], false, params.ProbeCount, 1u) ||
			!dispatch(L"_ProbeGIClear", relocatePipeline, textures[ProbeGIProbeData], false, (params.ProbeCount + 63u) / 64u, 1u))
			return false;
		params.ClearAll = 0u;
	}

	// 1. 추적. 광선 32개씩 한 그룹, 행마다 프로브 하나. 프로브 위치와 다중 반사에 지난 프레임의 상태·아틀라스를 번호로 읽는다.
	//    번호를 얻을 때 읽기 상태로 바뀌므로 위의 비우기 쓰기도 끝난 뒤 읽는다. 이번 프레임에 비웠으면 닿은 면은 기존 환경광을 쓴다.
	params.ProbeDataTexture = rhi.GetBindlessIndex(textures[ProbeGIProbeData]);
	params.IrradianceTexture = rhi.GetBindlessIndex(textures[ProbeGIIrradiance]);
	params.DistanceTexture = rhi.GetBindlessIndex(textures[ProbeGIDistance]);
	if (params.ProbeDataTexture == Engine::RHI::INVALID_BINDLESS_INDEX)
		return false;
	if (params.DistanceTexture == Engine::RHI::INVALID_BINDLESS_INDEX)
		params.IrradianceTexture = Engine::RHI::INVALID_BINDLESS_INDEX;
	if (!dispatch(L"_ProbeGITracePass", tracePipeline, textures[ProbeGIRayData], true, (params.RaysPerProbe + 31u) / 32u, params.UpdateCount))
		return false;

	// 2. 벽 속 프로브 옮기기·끄기, 3. 섞기. 광선 결과는 번호로 읽는다. 섞기는 프로브 칸 하나가 스레드 그룹 하나다.
	params.RayDataTexture = rhi.GetBindlessIndex(textures[ProbeGIRayData]);
	if (params.RayDataTexture == Engine::RHI::INVALID_BINDLESS_INDEX ||
		!dispatch(L"_ProbeGIRelocatePass", relocatePipeline, textures[ProbeGIProbeData], false, (params.UpdateCount + 63u) / 64u, 1u) ||
		!dispatch(L"_ProbeGIIrradiancePass", irradiancePipeline, textures[ProbeGIIrradiance], false, params.UpdateCount, 1u) ||
		!dispatch(L"_ProbeGIDistancePass", distancePipeline, textures[ProbeGIDistance], false, params.UpdateCount, 1u))
		return false;

	m_ProbeGISchedule.Commit();
	atlases.Irradiance = textures[ProbeGIIrradiance];
	atlases.Distance = textures[ProbeGIDistance];
	atlases.ProbeData = textures[ProbeGIProbeData];
	return true;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::TraceCloudView(RHI& rhi, RHIPipeline& pipeline, RHISampler& sampler,
	const std::wstring& colorName, const CameraBuffer& camera, const mat4& projection, const Scene* scene,
	double frameTime, const SkyAtmosphereData& skyData, RHITexture& shape, RHITexture& weather, uint32 divisor,
	bool temporal, RHIPipeline* sunCachePipeline)
{
	auto& state = m_CloudTemporal;
	const auto* viewport = RenderTargetManager::Get().GetRenderTarget(colorName);
	if (!viewport || viewport->GetWidth() == 0 || viewport->GetHeight() == 0)
	{
		state.History.Reset();
		return nullptr;
	}
	const uint32 viewportWidth = viewport->GetWidth();
	const uint32 viewportHeight = viewport->GetHeight();
	const uint32 width = (viewportWidth + divisor - 1u) / divisor;
	const uint32 height = (viewportHeight + divisor - 1u) / divisor;
	const auto usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
	const std::wstring traceName = colorName + L"_CloudTrace";
	const auto makeTarget = [&](const std::wstring& name, ETextureFormat format, std::wstring& ownedName) -> RHITexture*
	{
		auto* target = EnsureOwnedTarget(name, format, width, height, ownedName, usage, vec4(0.0f));
		return target ? target->GetTexture() : nullptr;
	};

	CloudTraceParams params{};
	params.InverseViewportSize = vec2(1.0f / viewportWidth, 1.0f / viewportHeight);
	params.TraceDivisor = static_cast<f32>(divisor);
	RHITexture* sunCache = nullptr;
	if (sunCachePipeline)
	{
		const auto cacheData = MakeCloudSunCacheData(camera.cameraPosition, skyData);
		if (cacheData.CenterAndEnabled.w != 0.0f)
		{
			const std::wstring cacheName = colorName + L"_CloudSunCache";
			auto* target = EnsureOwnedTarget(cacheName, ETextureFormat::R32_FLOAT, CloudSunCacheWidth,
				CloudSunCacheHeight * CloudSunCacheSlices, m_CloudSunCacheTargetName, usage, vec4(0.0f));
			if (target)
			{
				rhi.BeginPassMetrics(cacheName);
				const bool baked = IsSuccess(rhi.BindPipeline(sunCachePipeline)) && IsSuccess(rhi.BindSampler(&sampler)) &&
					IsSuccess(rhi.BindTexture(&shape, 0)) && IsSuccess(rhi.BindTexture(&weather, 1)) &&
					IsSuccess(rhi.BindConstantBuffer(&camera, sizeof(camera), 0)) &&
					IsSuccess(rhi.BindConstantBuffer(&cacheData, sizeof(cacheData), 2)) &&
					IsSuccess(rhi.BindConstantBuffer(&skyData, sizeof(skyData), 3)) &&
					IsSuccess(rhi.BindComputeStorageTexture(target->GetTexture(), 0)) &&
					IsSuccess(rhi.Dispatch(CloudSunCacheWidth / 8u, CloudSunCacheHeight / 8u, 1u));
				(void)rhi.BindComputeStorageTexture(nullptr, 0);
				(void)rhi.BindTexture(nullptr, 0);
				(void)rhi.BindTexture(nullptr, 1);
				rhi.EndPassMetrics();
				if (baked)
				{
					sunCache = target->GetTexture();
					params.SunCache = cacheData;
				}
			}
		}
	}
	RHITexture* output = nullptr;
	RHITexture* outputDistance = nullptr;
	RHITexture* previousColor = nullptr;
	RHITexture* previousDistance = nullptr;
	auto cloudKey = skyData.Cloud;
	cloudKey.DebugViewStepMeters = 100.0f;
	cloudKey.DebugLightStepMeters = 100.0f;
	const vec3 forward(camera.invViewMatrix[2]);
	const vec4 sunDirectionAndIntensity(skyData.SunDirection, skyData.SunIntensity);
	const vec4 moonDirectionAndIntensity(skyData.MoonDirection, skyData.MoonIntensity);
	const vec4 sunColorAndSkyIntensity(skyData.SunColor, skyData.SkyIntensity);
	if (temporal)
	{
		const double elapsed = frameTime - state.Time;
		if (state.ColorTargets[0] != traceName + L"History0" || state.Cloud != cloudKey || state.Projection != projection ||
			state.SunCacheActive != (sunCache != nullptr) ||
			elapsed < 0.0 || elapsed > 0.25 || glm::distance(state.Forward, forward) > 0.35f ||
			glm::distance(state.SunDirectionAndIntensity, sunDirectionAndIntensity) > 0.025f ||
			glm::distance(state.MoonDirectionAndIntensity, moonDirectionAndIntensity) > 0.025f ||
			glm::distance(state.SunColorAndSkyIntensity, sunColorAndSkyIntensity) > 0.05f ||
			glm::distance(state.MoonColor, skyData.MoonColor) > 0.05f)
			state.History.Reset();

		std::array<RHITexture*, 2> colors{};
		std::array<RHITexture*, 2> distances{};
		for (uint32 i = 0; i < 2; ++i)
		{
			const std::wstring suffix = std::to_wstring(i);
			colors[i] = makeTarget(traceName + L"History" + suffix, ETextureFormat::R16G16B16A16_FLOAT, state.ColorTargets[i]);
			distances[i] = makeTarget(traceName + L"Distance" + suffix, ETextureFormat::R32_FLOAT, state.DistanceTargets[i]);
		}
		if (colors[0] && colors[1] && distances[0] && distances[1])
		{
			// Store the jittered projection actually used to trace the cloud texture.
			const auto frame = state.History.Begin(camera, scene, viewportWidth, viewportHeight);
			output = colors[frame.WriteIndex];
			outputDistance = distances[frame.WriteIndex];
			params.WriteHistory = 1u;
			if (frame.Valid)
			{
				previousColor = colors[frame.ReadIndex];
				previousDistance = distances[frame.ReadIndex];
				params.HistoryValid = 1u;
				params.PrevViewProjection = frame.PrevViewProjection;
				params.PrevCameraPosition = frame.PrevCameraPosition;
				const float dt = camera.time - static_cast<f32>(state.Time);
				params.WindDelta = skyData.Cloud.WindDirection *
					(dt * skyData.Cloud.WindSpeed / std::max(glm::length(skyData.Cloud.WindDirection), 0.0001f));
			}
		}
	}
	if (!output)
	{
		state.History.Reset();
		output = makeTarget(traceName, ETextureFormat::R16G16B16A16_FLOAT, m_CloudTraceTargetName);
	}
	if (!output) return nullptr;

	rhi.BeginPassMetrics(traceName);
	const bool traced = IsSuccess(rhi.BindPipeline(&pipeline)) && IsSuccess(rhi.BindSampler(&sampler)) &&
		IsSuccess(rhi.BindTexture(&shape, 0)) && IsSuccess(rhi.BindTexture(&weather, 1)) &&
		IsSuccess(rhi.BindTexture(previousColor, CloudHistoryColorSlot)) && IsSuccess(rhi.BindTexture(previousDistance, CloudHistoryDistanceSlot)) &&
		IsSuccess(rhi.BindTexture(sunCache, CloudSunCacheSlot)) &&
		IsSuccess(rhi.BindConstantBuffer(&camera, sizeof(camera), 0)) && IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 2)) &&
		IsSuccess(rhi.BindConstantBuffer(&skyData, sizeof(skyData), 3)) &&
		IsSuccess(rhi.BindComputeStorageTexture(output, 0)) && IsSuccess(rhi.BindComputeStorageTexture(outputDistance, 1)) &&
		IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
	(void)rhi.BindComputeStorageTexture(nullptr, 0);
	(void)rhi.BindComputeStorageTexture(nullptr, 1);
	(void)rhi.BindTexture(nullptr, CloudHistoryColorSlot);
	(void)rhi.BindTexture(nullptr, CloudHistoryDistanceSlot);
	(void)rhi.BindTexture(nullptr, CloudSunCacheSlot);
	(void)rhi.BindTexture(nullptr, 0);
	(void)rhi.BindTexture(nullptr, 1);
	rhi.EndPassMetrics();
	if (traced && params.WriteHistory != 0u)
	{
		state.Cloud = cloudKey;
		state.Projection = projection;
		state.Forward = forward;
		state.SunDirectionAndIntensity = sunDirectionAndIntensity;
		state.MoonDirectionAndIntensity = moonDirectionAndIntensity;
		state.SunColorAndSkyIntensity = sunColorAndSkyIntensity;
		state.MoonColor = skyData.MoonColor;
		state.Time = frameTime;
		state.SunCacheActive = sunCache != nullptr;
		state.History.Commit();
	}
	return traced ? output : nullptr;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::UpdateAtmosphereViewLut(AtmosphereViewLut& lut, bool aerial,
	RHI& rhi, RHIPipeline& pipeline, RHISampler& sampler, const vec3& cameraPosition,
	const SkyAtmosphereData& skyData, RHITexture* transmittanceLut, RHITexture* multipleScatteringLut)
{
	// Match the atmosphere's supported camera range and planet center in HLSL.
	const float radius = glm::length(cameraPosition + vec3(0.0f, 6360000.0f, 0.0f));
	if (!(radius >= 6360000.0f && radius < 6420000.0f))
		return nullptr;

	if (lut.Pipeline == &pipeline && lut.Camera == cameraPosition && lut.Sun == skyData.SunDirection &&
		lut.UseMultipleScattering == skyData.UseMultipleScatteringLut)
		return lut.Texture;

	const uint32 width = aerial ? AerialWidth : SkyViewWidth;
	const uint32 height = aerial ? AerialHeight : SkyViewHeight;
	const wchar_t* passName = aerial ? L"AerialPerspectiveLut" : L"SkyViewLut";
	if (!lut.Texture)
	{
		RHITextureDesc desc{};
		desc.width = aerial ? width * 2 : width;
		desc.height = aerial ? height * AerialSlices : height;
		desc.format = ETextureFormat::R16G16B16A16_FLOAT;
		desc.dimension = ETextureDimension::Texture2D;
		desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
		lut.Texture = rhi.CreateTexture(desc);
	}

	lut.Pipeline = nullptr;
	if (lut.Texture)
	{
		const vec4 params(cameraPosition, 0.0f);
		rhi.BeginPassMetrics(passName);
		const bool generated = IsSuccess(rhi.BindPipeline(&pipeline)) &&
			IsSuccess(rhi.BindSampler(&sampler)) &&
			IsSuccess(rhi.BindTexture(transmittanceLut, SkyTransmittanceSlot)) &&
			IsSuccess(rhi.BindTexture(multipleScatteringLut, SkyMultipleScatteringSlot)) &&
			IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 2)) &&
			IsSuccess(rhi.BindConstantBuffer(&skyData, sizeof(skyData), 3)) &&
			IsSuccess(rhi.BindComputeStorageTexture(lut.Texture, 0)) &&
			IsSuccess(rhi.Dispatch((width + 7) / 8, (height + 7) / 8, 1));
		(void)rhi.BindTexture(nullptr, SkyTransmittanceSlot);
		(void)rhi.BindTexture(nullptr, SkyMultipleScatteringSlot);
		(void)rhi.BindComputeStorageTexture(nullptr, 0);
		rhi.EndPassMetrics();
		if (generated)
		{
			lut.Pipeline = &pipeline;
			lut.Camera = cameraPosition;
			lut.Sun = skyData.SunDirection;
			lut.UseMultipleScattering = skyData.UseMultipleScatteringLut;
			return lut.Texture;
		}
	}
	if (!lut.FailureLogged)
	{
		ENGINE_LOG_WARN("Atmosphere view LUT unavailable: {}", Engine::Unicode::WideToUtf8(passName));
		lut.FailureLogged = true;
	}
	return nullptr;
}

Engine::RHIPipeline* Engine::DeferredSceneRenderer::GetRaytracedShadowPipeline()
{
	return GetRaytracingPipeline(RaytracedShadowShaderKey, RaytracedShadowShaderFile, m_RaytracedShadowShaderMissing);
}

Engine::RHIPipeline* Engine::DeferredSceneRenderer::GetRaytracedReflectionPipeline()
{
	return GetRaytracingPipeline(RaytracedReflectionShaderKey, RaytracedReflectionShaderFile, m_RaytracedReflectionShaderMissing);
}

Engine::RHIPipeline* Engine::DeferredSceneRenderer::GetRaytracingPipeline(const wchar_t* shaderKey, const wchar_t* shaderFile, bool& shaderMissing)
{
	Engine::Shader* shader = GetOwnedShader(shaderKey, shaderFile, EShaderType::Compute, shaderMissing);
	if (!shader)
		return nullptr;

	// 셰이더 핫 리로드로 RHI 셰이더가 바뀌어도 맞는 파이프라인을 쓰도록 매번 캐시에서 조회한다.
	RHIPipelineDesc desc{};
	desc.pipelineType = Engine::EPipelineType::Compute;
	desc.computeShader = shader->GetRHIShader();
	return Engine::PipelineManager::Get().GetOrCreatePipeline(desc);
}

Engine::Shader* Engine::DeferredSceneRenderer::GetOwnedShader(const wchar_t* shaderKey, const wchar_t* shaderFile, EShaderType type, bool& shaderMissing)
{
	if (shaderMissing)
		return nullptr;

	// DirectX12 전용 셰이더라 시작 매니페스트·프로필 공용 로드에 기대지 않고 처음 사용할 때 DXIL을 직접 등록한다.
	auto& resources = Engine::ResourceManager::Get();
	auto handle = resources.GetResourceHandle<Engine::Shader>(shaderKey);
	if (!handle.Get())
	{
		const auto binRoot = PlatformPath::GetEngineResourceRoot() / "Shader" / "bin";
		const std::wstring stem = std::filesystem::path(shaderFile).stem().wstring();
		const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : ERHIType::DirectX12;
		ShaderDesc desc{};
		desc.Key = shaderKey;
		desc.dxilPath = (binRoot / "dxil" / shaderFile).wstring();
		desc.spirvPath = (binRoot / "spirv" / (stem + L".spv")).wstring();
		desc.wgslPath = (binRoot / "wgsl" / (stem + L".wgsl")).wstring();
		desc.Path = (rhiType == ERHIType::DirectX12) ? desc.dxilPath :
			(rhiType == ERHIType::WebGPU ? desc.wgslPath : desc.spirvPath);
		desc.shaderType = type;
		handle = resources.LoadResource<Engine::Shader>(&desc);
	}

	Engine::Shader* shader = handle.Get();
	if (!shader || !shader->GetRHIShader())
	{
		ENGINE_LOG_ERROR("Shader is not available: {}", Engine::Unicode::WideToUtf8(shaderFile));
		shaderMissing = true;
		return nullptr;
	}
	return shader;
}

Engine::RenderTarget* Engine::DeferredSceneRenderer::EnsureOwnedTarget(const std::wstring& name, ETextureFormat format,
	Engine::uint32 width, Engine::uint32 height, std::wstring& ownedName, ETextureUsage usage, const vec4& clearColor)
{
	auto& targets = Engine::RenderTargetManager::Get();
	if (!ownedName.empty() && ownedName != name)
		targets.RemoveRenderTarget(ownedName);
	ownedName = name;

	Engine::RenderTarget* target = targets.GetRenderTarget(name);
	if (!target)
	{
		// 렌더 타깃 목록·진단 뷰어에서 볼 수 있도록 RenderTargetManager에 등록한다.
		Engine::RenderTargetDesc desc{};
		desc.name = name;
		desc.textureDesc.width = width;
		desc.textureDesc.height = height;
		desc.textureDesc.format = format;
		desc.textureDesc.dimension = Engine::ETextureDimension::Texture2D;
		desc.textureDesc.usage = usage;
		desc.textureDesc.clearColor = clearColor;
		target = targets.CreateRenderTarget(&desc);
	}
	else if (target->GetWidth() != width || target->GetHeight() != height)
	{
		if (Engine::IsFailure(target->Resize(width, height)))
			return nullptr;
	}
	return target && target->GetTexture() ? target : nullptr;
}

void Engine::DeferredSceneRenderer::SubmitDecalPass(const CameraBuffer& sceneCamera, Engine::Scene* scene, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* decalPass = m_DecalPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DecalPassID) : nullptr;
	const auto disable = [&]()
		{
			if (decalPass)
				decalPass->SetEnabled(false);
		};

	const auto* geometry = rpm.GetRenderPassByID(passes.Geometry);
	if (!geometry || !geometry->IsEnabled() || renderer.GetRHIType() != ERHIType::DirectX12 || m_DecalShaderMissing)
		return disable();

	// 메인 뷰포트는 활성 씬 전체, 독립 프리뷰는 자기 씬의 데칼만 모은다(그림자 광원과 같은 규칙).
	m_Decals.clear();
	std::vector<Engine::Scene*> scenes;
	if (passes.AcceptSceneMeshes && Engine::SceneManager::IsCreated())
		scenes = Engine::SceneManager::Get().GetActiveScenes();
	else if (scene)
		scenes.push_back(scene);
	for (Engine::Scene* source : scenes)
	{
		if (!source) continue;
		CollectDecalComponents(*source, m_Decals);
		CompositeVFXSystem::CollectDecals(*source, m_Decals);
	}
	if (m_Decals.empty())
		return disable();
	if (m_Decals.size() > MaxDecalsPerView && !m_DecalLimitLogged)
	{
		ENGINE_LOG_WARN("More than {} decals are in view; decals with the highest sort orders are skipped.", MaxDecalsPerView);
		m_DecalLimitLogged = true;
	}
	SortDecals(m_Decals);

	// 자리만 등록된 텍스처는 처음 읽을 때 GPU에 올리는데, 렌더 패스 안에서는 올릴 수 없다(DirectX12RHI::UploadTextureData).
	// 그리기 명령을 기록하기 전인 지금 올린다. 읽지 못한 텍스처는 다시 시도하지 않으므로 빼고 색만 칠한다.
	for (DecalDrawData& decal : m_Decals)
	{
		for (Texture** texture : { &decal.BaseColorTexture, &decal.NormalTexture, &decal.PBRTexture })
		{
			if (*texture && IsFailure((*texture)->EnsureResident()))
				*texture = nullptr;
		}
	}
	auto white = Engine::ResourceManager::Get().GetResourceHandle<Texture>(L"Engine://Texture/white1x1.png");
	if (!white.Get())
		white = Engine::ResourceManager::Get().GetResourceHandle<Texture>(L"Resources/Texture/white1x1.png");
	if (white.Get())
		static_cast<void>(white->EnsureResident());

	auto& targets = Engine::RenderTargetManager::Get();
	const std::wstring& diffuseName = passes.LightingInputs[0];
	const std::wstring& normalName = passes.LightingInputs[1];
	const std::wstring& pbrName = passes.LightingInputs[2];
	const std::wstring& positionName = passes.LightingInputs[4];
	const auto* diffuse = targets.GetRenderTarget(diffuseName);
	const auto* normal = targets.GetRenderTarget(normalName);
	const auto* pbr = targets.GetRenderTarget(pbrName);
	if (!diffuse || !normal || !pbr || !targets.GetRenderTarget(positionName))
		return disable();
	if (!EnsureOwnedTarget(normalName + L"_DecalNormalCopy", normal->GetFormat(), normal->GetWidth(), normal->GetHeight(), m_DecalNormalCopyName,
		ETextureUsage::RenderTarget | ETextureUsage::Sampler))
		return disable();

	Engine::Shader* vs = GetOwnedShader(DecalVSKey, DecalVSFile, EShaderType::Vertex, m_DecalShaderMissing);
	Engine::Shader* ps = GetOwnedShader(DecalPSKey, DecalPSFile, EShaderType::Fragment, m_DecalShaderMissing);
	if (!vs || !ps)
		return disable();

	// 같은 우선순위에서는 나중에 등록한 패스가 뒤에 실행된다: G-Buffer → 데칼 → 조명(더 큰 우선순위)
	if (!decalPass)
	{
		RenderPassDesc desc{};
		desc.name = geometry->GetName() + L"_DecalPass";
		desc.priority = geometry->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		m_DecalPassID = rpm.RegisterRenderPass(std::move(desc));
		decalPass = m_DecalPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DecalPassID) : nullptr;
		if (!decalPass)
			return;
	}
	decalPass->SetColorAttachments({ diffuseName, normalName, pbrName });
	decalPass->SetPrePassCopy(normalName, m_DecalNormalCopyName);
	decalPass->SetEnabled(true);

	// 각 타깃의 RGB만 섞는다. a에는 하늘 판정(디퓨즈), 셰이딩 플래그(법선), AO(PBR)가 있다.
	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = vs->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 3;
	pipelineDesc.colorAttachmentFormats[0] = diffuse->GetFormat();
	pipelineDesc.colorAttachmentFormats[1] = normal->GetFormat();
	pipelineDesc.colorAttachmentFormats[2] = pbr->GetFormat();
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.frontFace = EFrontFace::Clockwise;
	pipelineDesc.blendState.enable = true;
	pipelineDesc.blendState.srcColor = EBlendFactor::SrcAlpha;
	pipelineDesc.blendState.dstColor = EBlendFactor::InvSrcAlpha;
	pipelineDesc.blendState.colorBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.srcAlpha = EBlendFactor::Zero;
	pipelineDesc.blendState.dstAlpha = EBlendFactor::One;
	pipelineDesc.blendState.alphaBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.enableColorWriteMask = true;
	pipelineDesc.blendState.colorWriteMask = EColorChannel::RGB;
	// 바깥면을 버리고 안쪽 면만 그려 카메라가 상자 안에 있어도 한 번씩만 섞는다. 뒤집힌 상자는 반대쪽을 버린다.
	pipelineDesc.cullMode = ECullMode::Front;
	RHIPipeline* pipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	pipelineDesc.cullMode = ECullMode::Back;
	RHIPipeline* mirroredPipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!pipeline || !mirroredPipeline)
		return disable();

	// 데칼 도메인 그래프 머티리얼(G11): 정점 셰이더·블렌드는 같고 픽셀 셰이더만 머티리얼 것이다. 그릴 수 없으면 텍스처 경로로 그린다.
	std::vector<std::pair<RHIPipeline*, RHIPipeline*>> materialPipelines(m_Decals.size());
	for (size_t index = 0; index < m_Decals.size(); ++index)
	{
		DecalDrawData& decal = m_Decals[index];
		Engine::Shader* graphPS = decal.Material && decal.Material->GetDomain() == EMaterialDomain::Decal
			? decal.Material->GetPixelShader(ERenderPassType::Geometry) : nullptr;
		RHIPipelineDesc materialDesc = pipelineDesc;
		materialDesc.pixelShader = graphPS ? graphPS->GetRHIShader() : nullptr;
		materialDesc.cullMode = ECullMode::Front;
		RHIPipeline* front = materialDesc.pixelShader ? Engine::PipelineManager::Get().GetOrCreatePipeline(materialDesc) : nullptr;
		materialDesc.cullMode = ECullMode::Back;
		RHIPipeline* back = front ? Engine::PipelineManager::Get().GetOrCreatePipeline(materialDesc) : nullptr;
		if (!back)
			decal.Material = nullptr;
		else
			materialPipelines[index] = { front, back };
	}

	renderer.SubmitCustomCommand([this, pipeline, mirroredPipeline, sceneCamera, decals = m_Decals, materialPipelines, positionName,
		normalCopyName = m_DecalNormalCopyName](f32, RenderPass*) -> EResult
		{
			auto* rhi = Renderer::Get().GetRHI();
			auto& targetManager = RenderTargetManager::Get();
			const auto* position = targetManager.GetRenderTarget(positionName);
			const auto* normalCopy = targetManager.GetRenderTarget(normalCopyName);
			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
			auto white = ResourceManager::Get().GetResourceHandle<Texture>(L"Engine://Texture/white1x1.png");
			if (!white.Get())
				white = ResourceManager::Get().GetResourceHandle<Texture>(L"Resources/Texture/white1x1.png");
			RHITexture* fallback = white.Get() ? white->GetRHITexture() : nullptr;

			CameraBuffer camera = sceneCamera;
			camera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
			RHIPipeline* bound = nullptr;
			// 파이프라인을 바꾼 뒤에도 공통 입력이 묶여 있도록 다시 묶는다.
			const auto bindPipeline = [&](RHIPipeline* next) -> bool
				{
					if (next == bound) return true;
					bound = next;
					return IsSuccess(rhi->BindPipeline(next)) && IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(CameraBuffer), 0)) &&
						IsSuccess(rhi->BindTextureSampler(position->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
						IsSuccess(rhi->BindTextureSampler(normalCopy->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 1));
				};

			bool succeeded = rhi && sampler && fallback && position && position->GetTexture() && normalCopy && normalCopy->GetTexture();
			for (size_t index = 0; index < decals.size(); ++index)
			{
				if (!succeeded) break;
				const DecalDrawData& decal = decals[index];
				DecalParams params{};
				if (!TryMakeDecalParams(decal, params))
					continue;

				if (decal.Material)
				{
					const auto& [front, back] = materialPipelines[index];
					succeeded = bindPipeline(IsDecalBoxMirrored(decal.BoxToWorld) ? back : front) && IsSuccess(decal.Material->Bind(2)) &&
						IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 3)) && IsSuccess(rhi->Draw(36));
					continue;
				}

				const Texture* textures[3] = { decal.BaseColorTexture, decal.NormalTexture, decal.PBRTexture };
				const uint32 textureFlags[3] = { DecalHasBaseColorTexture, DecalHasNormalTexture, DecalHasPBRTexture };
				succeeded = bindPipeline(IsDecalBoxMirrored(decal.BoxToWorld) ? mirroredPipeline : pipeline);
				for (uint32 slot = 0; succeeded && slot < 3; ++slot)
				{
					RHITexture* texture = textures[slot] ? textures[slot]->GetRHITexture() : nullptr;
					if (texture)
					{
						params.TextureFlags |= textureFlags[slot];
						if (slot == 1 && texture->GetFormat() == ETextureFormat::BC5_RG_UNORM)
							params.TextureFlags |= DecalNormalTextureBC5;
					}
					succeeded = IsSuccess(rhi->BindTextureSampler(texture ? texture : fallback, sampler, slot));
				}
				succeeded = succeeded && IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 3)) && IsSuccess(rhi->Draw(36));
			}
			if (!succeeded && !m_DecalFailureLogged)
			{
				ENGINE_LOG_ERROR("Decals were not drawn this frame.");
				m_DecalFailureLogged = true;
			}
			return EResult::Success;
		}, m_DecalPassID);
}

bool Engine::DeferredSceneRenderer::EnsureForwardDecalPass(RenderPassID transparentPass, const std::wstring& prefix)
{
	if (m_ForwardDecalPassID != INVALID_PASS_ID)
		return true;
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	// 같은 우선순위에서는 나중에 등록한 패스가 뒤에 실행된다: 반투명 → 반투명 데칼 → 디스토션 → TAA
	RenderPassDesc desc{};
	desc.name = prefix + L"_ForwardDecalPass";
	desc.priority = transparent->GetPriority();
	desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.passType = ERenderPassType::PostProcess;
	desc.acceptedBlendModes = EBlendMode::None;
	m_ForwardDecalPassID = rpm.RegisterRenderPass(std::move(desc));
	return m_ForwardDecalPassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitForwardDecalPass(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* forwardDecalPass = m_ForwardDecalPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_ForwardDecalPassID) : nullptr;
	const auto* deferredDecalPass = m_DecalPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DecalPassID) : nullptr;
	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	if (!forwardDecalPass || !deferredDecalPass || !deferredDecalPass->IsEnabled() || m_Decals.empty() || !transparent || !transparent->IsEnabled() ||
		transparent->GetRenderTargetCount() == 0u || transparent->GetDepthStencilName().empty() || renderer.GetRHIType() != ERHIType::DirectX12 ||
		m_ForwardDecalShaderMissing)
		return;

	auto& targets = Engine::RenderTargetManager::Get();
	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const auto* color = targets.GetRenderTarget(colorName);
	const auto* depth = targets.GetRenderTarget(transparent->GetDepthStencilName());
	Engine::Shader* vs = GetOwnedShader(DecalForwardVSKey, DecalForwardVSFile, EShaderType::Vertex, m_ForwardDecalShaderMissing);
	Engine::Shader* ps = GetOwnedShader(DecalForwardPSKey, DecalForwardPSFile, EShaderType::Fragment, m_ForwardDecalShaderMissing);
	if (!color || !depth || !vs || !ps)
		return;

	forwardDecalPass->SetColorAttachments({ colorName });
	forwardDecalPass->SetDepthStencilAttachment(transparent->GetDepthStencilName());

	// 장면 색의 RGB만 알파로 섞는다. 알파는 TAA가 그대로 쓰므로 건드리지 않는다.
	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = vs->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = color->GetFormat();
	pipelineDesc.depthStencilAttachmentFormat = depth->GetFormat();
	// 반투명 메시는 깊이를 쓰지 않으므로 불투명 물체에 가려진 곳만 걸러진다.
	pipelineDesc.depthStencilState.depthTestEnable = true;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.frontFace = EFrontFace::Clockwise;
	pipelineDesc.cullMode = ECullMode::None;
	pipelineDesc.blendState.enable = true;
	pipelineDesc.blendState.srcColor = EBlendFactor::SrcAlpha;
	pipelineDesc.blendState.dstColor = EBlendFactor::InvSrcAlpha;
	pipelineDesc.blendState.colorBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.srcAlpha = EBlendFactor::Zero;
	pipelineDesc.blendState.dstAlpha = EBlendFactor::One;
	pipelineDesc.blendState.alphaBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.enableColorWriteMask = true;
	pipelineDesc.blendState.colorWriteMask = EColorChannel::RGB;

	renderer.SubmitCustomCommand([this, pipelineDesc, sceneCamera, decals = m_Decals, transparentPass = passes.ForwardTransparent](f32, RenderPass*) mutable -> EResult
		{
			auto& rendererRef = Renderer::Get();
			auto* rhi = rendererRef.GetRHI();
			const auto& commands = rendererRef.GetStaticDrawCommands(transparentPass);
			if (commands.empty())
				return EResult::Success;

			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
			auto white = ResourceManager::Get().GetResourceHandle<Texture>(L"Engine://Texture/white1x1.png");
			if (!white.Get())
				white = ResourceManager::Get().GetResourceHandle<Texture>(L"Resources/Texture/white1x1.png");
			RHITexture* fallback = white.Get() ? white->GetRHITexture() : nullptr;

			CameraBuffer camera = sceneCamera;
			camera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
			bool succeeded = rhi && sampler && fallback;
			uint32 drawCount = 0;
			bool limited = false;

			for (const DecalDrawData& decal : decals)
			{
				if (!succeeded) break;
				DecalParams params{};
				if (!TryMakeDecalParams(decal, params))
					continue;
				const Texture* baseColor = decal.BaseColorTexture;
				RHITexture* baseColorTexture = baseColor ? baseColor->GetRHITexture() : nullptr;
				if (baseColorTexture)
					params.TextureFlags |= DecalHasBaseColorTexture;

				// 데칼 상자의 월드 경계. 겹치지 않는 메시는 그리지 않는다.
				vec3 boxMin(std::numeric_limits<f32>::max());
				vec3 boxMax(std::numeric_limits<f32>::lowest());
				for (uint32 corner = 0; corner < 8u; ++corner)
				{
					const vec3 point = vec3(decal.BoxToWorld * vec4(GetDecalBoxCorner(corner), 1.0f));
					boxMin = glm::min(boxMin, point);
					boxMax = glm::max(boxMax, point);
				}

				RHIPipeline* bound = nullptr;
				std::vector<mat4> batch;
				Mesh* batchMesh = nullptr;
				const auto flush = [&]() -> bool
					{
						if (batch.empty() || !batchMesh) return true;
						const auto& layouts = batchMesh->GetInputLayoutDescs();
						pipelineDesc.inputLayouts.assign(layouts.begin(), layouts.begin() + 1);
						RHIPipeline* pipeline = PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
						bool drawn = pipeline != nullptr;
						// 파이프라인이 바뀌면 공통 입력을 다시 묶는다.
						if (drawn && pipeline != bound)
						{
							drawn = IsSuccess(rhi->BindPipeline(pipeline)) && IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(CameraBuffer), 0)) &&
								IsSuccess(rhi->BindTextureSampler(baseColorTexture ? baseColorTexture : fallback, sampler, 0)) &&
								IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 3));
							bound = drawn ? pipeline : nullptr;
						}
						const uint32 count = static_cast<uint32>(batch.size());
						drawn = drawn && IsSuccess(batchMesh->Bind(0)) && IsSuccess(rhi->BindInstanceBuffer(batch.data(), count, sizeof(mat4))) &&
							IsSuccess(batchMesh->GetIndexBuffer() ? rhi->DrawIndexedInstanced(batchMesh->GetIndexCount(), count)
								: rhi->DrawInstanced(batchMesh->GetVertexCount(), count));
						++drawCount;
						batch.clear();
						return drawn;
					};

				for (const StaticDrawCommand& command : commands)
				{
					if (!command.mesh || command.heightfield || !command.receiveDecals || command.mesh->IsSkinned() ||
						command.mesh->GetTopology() != ETopology::TriangleList || command.mesh->GetInputLayoutDescs().empty())
						continue;
					if (command.worldBounds && (glm::any(glm::greaterThan(command.worldBounds->min, boxMax)) || glm::any(glm::lessThan(command.worldBounds->max, boxMin))))
						continue;
					if (drawCount >= MaxForwardDecalDraws)
					{
						limited = true;
						break;
					}
					if (command.mesh != batchMesh || batch.size() >= MaxForwardDecalBatch)
					{
						succeeded = flush();
						if (!succeeded) break;
						batchMesh = command.mesh;
					}
					batch.push_back(command.worldMatrix);
				}
				succeeded = succeeded && flush();
				if (limited) break;
			}
			if (limited && !m_ForwardDecalLimitLogged)
			{
				ENGINE_LOG_WARN("More than {} translucent decal draws in a view; remaining translucent meshes do not receive decals.", MaxForwardDecalDraws);
				m_ForwardDecalLimitLogged = true;
			}
			if (!succeeded && !m_ForwardDecalFailureLogged)
			{
				ENGINE_LOG_ERROR("Decals on translucent meshes were not drawn this frame.");
				m_ForwardDecalFailureLogged = true;
			}
			return EResult::Success;
		}, m_ForwardDecalPassID);
}

void Engine::DeferredSceneRenderer::SetOrderIndependentTransparency(bool enabled)
{
	m_OitRequested = enabled;
}

void Engine::DeferredSceneRenderer::SetSubsurfaceScattering(bool enabled, f32 width)
{
	m_SubsurfaceRequested = enabled;
	m_SubsurfaceWidth = std::isfinite(width) ? std::clamp(width, 0.0f, 0.1f) : SssDefaultWidth;
}

bool Engine::DeferredSceneRenderer::IsOrderIndependentTransparencyActive() const
{
	return m_OitActive;
}

bool Engine::DeferredSceneRenderer::EnsureOrderIndependentPasses(RenderPassID transparentPass, const std::wstring& prefix)
{
	if (m_OitAccumPassID != INVALID_PASS_ID && m_OitCompositePassID != INVALID_PASS_ID)
		return true;
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	// 같은 우선순위에서는 먼저 등록한 패스가 먼저 실행된다: 반투명 → 누적 → 합성 → (이후 등록되는) 데칼·디스토션·TAA.
	// 꺼진 동안은 Load/비활성이라 지우기조차 하지 않는다. 켜질 때 색 타깃과 지우기 연산을 정한다.
	if (m_OitAccumPassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = prefix + L"_OITAccumPass";
		desc.priority = transparent->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.overrideClearColor = vec4(0.0f);
		desc.sortType = ERenderSortType::None;
		desc.passType = ERenderPassType::ForwardTransparent;
		desc.acceptedBlendModes = EBlendMode::AlphaBlend | EBlendMode::NonPremultiplied;
		desc.isEnabled = false;
		desc.orderIndependent = true;
		m_OitAccumPassID = rpm.RegisterRenderPass(std::move(desc));
	}
	if (m_OitAccumPassID != INVALID_PASS_ID && m_OitCompositePassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = prefix + L"_OITCompositePass";
		desc.priority = transparent->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		desc.isEnabled = false;
		desc.requireNonEmptyPassID = m_OitAccumPassID; // 누적한 메시가 없으면 합성도 건너뛴다.
		m_OitCompositePassID = rpm.RegisterRenderPass(std::move(desc));
	}
	return m_OitAccumPassID != INVALID_PASS_ID && m_OitCompositePassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitOrderIndependentTransparency(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* accumPass = m_OitAccumPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_OitAccumPassID) : nullptr;
	auto* compositePass = m_OitCompositePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_OitCompositePassID) : nullptr;
	if (!accumPass || !compositePass)
	{
		m_OitActive = false;
		return;
	}

	// 쓸 수 없으면 두 패스를 끄고 Load로 되돌린다(켜 둔 채 누적 타깃이 사라지면 지우기 패스가 남기 때문).
	const auto deactivate = [&]()
		{
			accumPass->SetEnabled(false);
			accumPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Load);
			compositePass->SetEnabled(false);
			if (!m_OitTargetName.empty())
			{
				Engine::RenderTargetManager::Get().RemoveRenderTarget(m_OitTargetName);
				m_OitTargetName.clear();
			}
			m_OitActive = false;
		};

	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	if (!m_OitRequested || !transparent || !transparent->IsEnabled() || transparent->GetRenderTargetCount() == 0u ||
		transparent->GetDepthStencilName().empty() || !transparent->HasPrePassCopy() || renderer.GetRHIType() != ERHIType::DirectX12 || m_OitShaderMissing)
	{
		deactivate();
		return;
	}

	auto& targets = Engine::RenderTargetManager::Get();
	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const std::wstring copyName = transparent->GetPrePassCopyDest();
	const auto* color = targets.GetRenderTarget(colorName);
	Engine::Shader* ps = GetOwnedShader(OitCompositePSKey, OitCompositePSFile, EShaderType::Fragment, m_OitShaderMissing);
	const auto fullscreenVS = Engine::ResourceManager::Get().GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	if (!color || !ps || !fullscreenVS.Get() || !fullscreenVS->GetRHIShader())
	{
		deactivate();
		return;
	}
	const auto* accum = EnsureOwnedTarget(colorName + L"_OITAccum", ETextureFormat::R16G16B16A16_FLOAT, color->GetWidth(), color->GetHeight(),
		m_OitTargetName, ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(0.0f));
	if (!accum)
	{
		deactivate();
		return;
	}

	// 누적 패스: 누적 타깃을 0으로 지우고 반투명 패스의 깊이(읽기만)로 가린다. 굴절 머티리얼이 읽는 씬 색 복사본과 G-Buffer 입력은 반투명 패스와 같다.
	accumPass->SetColorAttachments({ m_OitTargetName });
	accumPass->SetDepthStencilAttachment(transparent->GetDepthStencilName());
	accumPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Clear);
	accumPass->SetOverrideClearColor(vec4(0.0f));
	accumPass->SetPrePassCopy(colorName, copyName);
	accumPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 0, copyName);
	// 흐린 굴절(G9) 피라미드도 반투명 패스와 같이 다시 만들고 t18에 묶는다.
	accumPass->SetPrePassCopyMips(transparent->GetPrePassCopyMips());
	accumPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 18, transparent->GetPrePassCopyMips());
	accumPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 1, passes.LightingInputs[1]);
	accumPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 4, passes.LightingInputs[4]);
	accumPass->SetEnabled(true);
	compositePass->SetColorAttachments({ colorName });
	compositePass->SetEnabled(true);

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = fullscreenVS->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = color->GetFormat();
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.cullMode = ECullMode::None;
	// 평균 색을 덮는 정도로 섞는다. 장면 알파는 TAA가 그대로 쓰므로 RGB만 쓴다.
	pipelineDesc.blendState.enable = true;
	pipelineDesc.blendState.srcColor = EBlendFactor::SrcAlpha;
	pipelineDesc.blendState.dstColor = EBlendFactor::InvSrcAlpha;
	pipelineDesc.blendState.colorBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.srcAlpha = EBlendFactor::Zero;
	pipelineDesc.blendState.dstAlpha = EBlendFactor::One;
	pipelineDesc.blendState.alphaBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.enableColorWriteMask = true;
	pipelineDesc.blendState.colorWriteMask = EColorChannel::RGB;
	RHIPipeline* pipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!pipeline)
	{
		deactivate();
		return;
	}

	renderer.RegisterViewportCamera(sceneCamera, accumPass, passes.AcceptSceneMeshes, passes.Geometry);
	m_OitActive = true;

	const std::wstring accumName = m_OitTargetName;
	renderer.SubmitCustomCommand([this, pipeline, accumName](f32, RenderPass*) -> EResult
		{
			auto* rhi = Renderer::Get().GetRHI();
			const auto* accumRT = RenderTargetManager::Get().GetRenderTarget(accumName);
			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
			const bool succeeded = rhi && sampler && accumRT && accumRT->GetTexture() &&
				IsSuccess(rhi->BindPipeline(pipeline)) &&
				IsSuccess(rhi->BindTextureSampler(accumRT->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
				IsSuccess(rhi->Draw(3));
			if (!succeeded && !m_OitFailureLogged)
			{
				ENGINE_LOG_ERROR("Order independent transparency was not composited this frame.");
				m_OitFailureLogged = true;
			}
			return EResult::Success;
		}, m_OitCompositePassID);
}

void Engine::DeferredSceneRenderer::SetTranslucentDepthEnabled(bool enabled)
{
	m_TranslucentDepthRequested = enabled;
}

const std::wstring& Engine::DeferredSceneRenderer::GetTranslucentDepthRTName() const
{
	return m_TranslucentDepthActive ? m_TranslucentDepthTargetName : m_EmptyName;
}

void Engine::DeferredSceneRenderer::SubmitTranslucentShadowMap(RenderPass* shadowPass, const CameraBuffer& viewCamera, const DeferredScenePassBindings& passes)
{
	m_TranslucentShadowActive = false;
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();

	// 쓸 수 없으면 패스를 끄고 Load로 되돌린다. 지우기 패스와 쓰지 않는 아틀라스 크기 타깃이 남지 않게 한다.
	const auto deactivate = [&]()
		{
			if (auto* mapPass = m_ShadowTransmittancePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_ShadowTransmittancePassID) : nullptr)
			{
				mapPass->SetEnabled(false);
				mapPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Load);
			}
			if (shadowPass)
				shadowPass->SetUsesTransmittanceShadow(false);
			if (!m_TranslucentShadowTargetName.empty())
			{
				Engine::RenderTargetManager::Get().RemoveRenderTarget(m_TranslucentShadowTargetName);
				m_TranslucentShadowTargetName.clear();
			}
		};

	auto& targets = Engine::RenderTargetManager::Get();
	const auto* depth = shadowPass && !shadowPass->GetDepthStencilName().empty() ? targets.GetRenderTarget(shadowPass->GetDepthStencilName()) : nullptr;
	const bool canDraw = m_TranslucentShadowRequested && shadowPass && shadowPass->IsEnabled() && depth && depth->GetTexture() &&
		depth->GetTexture()->GetDimension() == ETextureDimension::Texture2D && renderer.GetRHIType() == ERHIType::DirectX12 &&
		renderer.HasShadowTransmittanceShader();
	if (!canDraw)
	{
		deactivate();
		return;
	}

	if (m_ShadowTransmittancePassID == INVALID_PASS_ID)
	{
		// 같은 우선순위에서는 나중에 등록한 패스가 나중에 실행된다: 방향 섀도 패스 → 투과율 패스 → 지오메트리·조명.
		RenderPassDesc desc{};
		desc.name = shadowPass->GetName() + L"_TransmittancePass";
		desc.priority = shadowPass->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.overrideClearColor = vec4(1.0f); // 투과율 1(빛이 그대로 통과), 가장 앞 깊이 1(없음)
		desc.sortType = ERenderSortType::None;
		desc.passType = ERenderPassType::Shadow;
		desc.acceptedBlendModes = EBlendMode::AlphaBlend | EBlendMode::NonPremultiplied;
		desc.isEnabled = false;
		desc.shadowTransmittance = true;
		m_ShadowTransmittancePassID = rpm.RegisterRenderPass(std::move(desc));
	}
	auto* mapPass = m_ShadowTransmittancePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_ShadowTransmittancePassID) : nullptr;
	const auto* target = mapPass ? EnsureOwnedTarget(shadowPass->GetDepthStencilName() + L"_Transmittance", ETextureFormat::R16G16B16A16_UNORM,
		depth->GetWidth(), depth->GetHeight(), m_TranslucentShadowTargetName, ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(1.0f)) : nullptr;
	if (!target)
	{
		if (!m_TranslucentShadowFailureLogged)
		{
			ENGINE_LOG_ERROR("Translucent shadow map could not be created; translucent casters use dithered shadow maps instead.");
			m_TranslucentShadowFailureLogged = true;
		}
		deactivate();
		return;
	}

	// 색은 매 프레임 1로 지우고 깊이는 불투명 섀도맵을 그대로 읽는다(쓰지 않는다).
	mapPass->SetColorAttachments({ m_TranslucentShadowTargetName });
	mapPass->SetDepthStencilAttachment(shadowPass->GetDepthStencilName());
	mapPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Clear);
	mapPass->SetEnabled(true);
	shadowPass->SetUsesTransmittanceShadow(true);
	renderer.RegisterShadowPassForView(mapPass, viewCamera, passes.Geometry);
	m_TranslucentShadowActive = true;
}

bool Engine::DeferredSceneRenderer::EnsureTranslucentDepthPass(RenderPassID transparentPass, const std::wstring& prefix)
{
	if (m_TranslucentDepthPassID != INVALID_PASS_ID)
		return true;
	// 처음 요청할 때 만든다. 색 타깃이 정해지기 전에 지우기 패스가 먼저 돌지 않게 하려는 것이다.
	if (!m_TranslucentDepthRequested || m_TranslucentDepthShaderMissing)
		return false;
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	// 색은 지우고 깊이·스텐실은 읽기만 하므로 지우지 않는다. 반투명 패스보다 나중에 등록되어 뒤에 실행된다.
	RenderPassDesc desc{};
	desc.name = prefix + L"_TranslucentDepthPass";
	desc.priority = transparent->GetPriority();
	desc.loadOperation = ERenderPassLoadOperation::RPLO_Clear;
	desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.overrideClearColor = vec4(0.0f);
	desc.passType = ERenderPassType::PostProcess;
	desc.acceptedBlendModes = EBlendMode::None;
	m_TranslucentDepthPassID = rpm.RegisterRenderPass(std::move(desc));
	return m_TranslucentDepthPassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitTranslucentDepthPass(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	m_TranslucentDepthActive = false;
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* depthPass = m_TranslucentDepthPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_TranslucentDepthPassID) : nullptr;
	if (!depthPass)
		return;
	// 그릴 수 없는 프레임은 패스와 타깃을 없앤다. 색 타깃 없이 지우기 패스가 남거나, 쓰지 않는 전체 해상도 타깃이 남지 않게 한다.
	// 다시 요청하면 EnsureTranslucentDepthPass가 새로 만든다.
	const auto release = [&]()
		{
			rpm.RemoveRenderPass(m_TranslucentDepthPassID);
			m_TranslucentDepthPassID = INVALID_PASS_ID;
			if (!m_TranslucentDepthTargetName.empty())
				Engine::RenderTargetManager::Get().RemoveRenderTarget(m_TranslucentDepthTargetName);
			m_TranslucentDepthTargetName.clear();
		};
	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	const bool canDraw = m_TranslucentDepthRequested && transparent && transparent->IsEnabled() && transparent->GetRenderTargetCount() > 0u &&
		!transparent->GetDepthStencilName().empty() && renderer.GetRHIType() == ERHIType::DirectX12 && !m_TranslucentDepthShaderMissing;
	if (!canDraw)
	{
		release();
		return;
	}

	auto& targets = Engine::RenderTargetManager::Get();
	const auto* color = targets.GetRenderTarget(transparent->GetRenderTargetName(0));
	const auto* depth = targets.GetRenderTarget(transparent->GetDepthStencilName());
	Engine::Shader* vs = GetOwnedShader(DecalForwardVSKey, DecalForwardVSFile, EShaderType::Vertex, m_TranslucentDepthShaderMissing);
	Engine::Shader* ps = GetOwnedShader(TranslucentDepthPSKey, TranslucentDepthPSFile, EShaderType::Fragment, m_TranslucentDepthShaderMissing);
	const auto* target = color && depth && vs && ps ? EnsureOwnedTarget(transparent->GetRenderTargetName(0) + L"_TranslucentDepth",
		ETextureFormat::R32_FLOAT, color->GetWidth(), color->GetHeight(), m_TranslucentDepthTargetName,
		ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(0.0f)) : nullptr;
	if (!target)
	{
		release();
		return;
	}
	depthPass->SetColorAttachments({ m_TranslucentDepthTargetName });
	depthPass->SetDepthStencilAttachment(transparent->GetDepthStencilName());
	m_TranslucentDepthActive = true;

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = vs->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = ETextureFormat::R32_FLOAT;
	pipelineDesc.depthStencilAttachmentFormat = depth->GetFormat();
	// 반투명 메시는 깊이를 쓰지 않으므로 불투명 물체에 가려진 곳만 걸러진다. 겹치면 나중에 그린 것이 덮어쓴다.
	pipelineDesc.depthStencilState.depthTestEnable = true;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.frontFace = EFrontFace::Clockwise;
	pipelineDesc.cullMode = ECullMode::None;
	pipelineDesc.blendState = BlendState(EBlendMode::None);

	TranslucentDepthParams params;
	params.CameraPosition = sceneCamera.cameraPosition;
	params.CameraForward = GetCameraForward(sceneCamera);

	renderer.SubmitCustomCommand([this, pipelineDesc, sceneCamera, params, transparentPass = passes.ForwardTransparent](f32, RenderPass*) mutable -> EResult
		{
			auto& rendererRef = Renderer::Get();
			auto* rhi = rendererRef.GetRHI();
			const auto& commands = rendererRef.GetStaticDrawCommands(transparentPass);
			if (commands.empty())
				return EResult::Success;

			CameraBuffer camera = sceneCamera;
			camera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
			bool succeeded = rhi != nullptr;
			uint32 drawCount = 0;
			bool limited = false;
			RHIPipeline* bound = nullptr;
			std::vector<mat4> batch;
			Mesh* batchMesh = nullptr;
			const auto flush = [&]() -> bool
				{
					if (batch.empty() || !batchMesh) return true;
					const auto& layouts = batchMesh->GetInputLayoutDescs();
					pipelineDesc.inputLayouts.assign(layouts.begin(), layouts.begin() + 1);
					RHIPipeline* pipeline = PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
					bool drawn = pipeline != nullptr;
					if (drawn && pipeline != bound)
					{
						drawn = IsSuccess(rhi->BindPipeline(pipeline)) && IsSuccess(rhi->BindConstantBuffer(&camera, sizeof(CameraBuffer), 0)) &&
							IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2));
						bound = drawn ? pipeline : nullptr;
					}
					const uint32 count = static_cast<uint32>(batch.size());
					drawn = drawn && IsSuccess(batchMesh->Bind(0)) && IsSuccess(rhi->BindInstanceBuffer(batch.data(), count, sizeof(mat4))) &&
						IsSuccess(batchMesh->GetIndexBuffer() ? rhi->DrawIndexedInstanced(batchMesh->GetIndexCount(), count)
							: rhi->DrawInstanced(batchMesh->GetVertexCount(), count));
					++drawCount;
					batch.clear();
					return drawn;
				};

			// 반투명 패스가 정렬한 순서(뒤 → 앞) 그대로 그려 가장 앞 표면이 남게 한다. 같은 메시가 이어질 때만 묶는다.
			for (const StaticDrawCommand& command : commands)
			{
				if (!command.contributeTranslucentDepth || !command.mesh || command.heightfield || command.mesh->IsSkinned() ||
					command.mesh->GetTopology() != ETopology::TriangleList || command.mesh->GetInputLayoutDescs().empty())
					continue;
				if (drawCount >= MaxTranslucentDepthDraws)
				{
					limited = true;
					break;
				}
				if (command.mesh != batchMesh || batch.size() >= MaxForwardDecalBatch)
				{
					succeeded = flush();
					if (!succeeded) break;
					batchMesh = command.mesh;
				}
				batch.push_back(command.worldMatrix);
			}
			succeeded = succeeded && flush();
			if (limited && !m_TranslucentDepthLimitLogged)
			{
				ENGINE_LOG_WARN("More than {} translucent depth draws in a view; remaining translucent meshes do not affect depth of field.", MaxTranslucentDepthDraws);
				m_TranslucentDepthLimitLogged = true;
			}
			if (!succeeded && !m_TranslucentDepthFailureLogged)
			{
				ENGINE_LOG_ERROR("Translucent depth was not drawn this frame.");
				m_TranslucentDepthFailureLogged = true;
			}
			return EResult::Success;
		}, m_TranslucentDepthPassID);
}

bool Engine::DeferredSceneRenderer::EnsureTemporalAAPasses(RenderPassID geometryPass, RenderPassID transparentPass, const std::wstring& prefix)
{
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* geometry = rpm.GetRenderPassByID(geometryPass);
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!geometry || !transparent)
		return false;

	// 같은 우선순위에서는 나중에 등록한 패스가 뒤에 실행된다.
	// 모션 벡터는 G-Buffer 위치만 읽으므로 G-Buffer 직후(조명 앞)에 그린다. 조명 안의 레이트레이싱 반사 누적이 같은 프레임의
	// 이동량을 읽기 위해서다: G-Buffer → 모션 벡터 → 조명 → … → 반투명 → TAA → 후처리
	const auto ensure = [&](RenderPassID& id, const wchar_t* suffix, ERenderPassLoadOperation load, const RenderPass& priorityPass)
		{
			if (id == INVALID_PASS_ID)
			{
				RenderPassDesc desc{};
				desc.name = prefix + suffix;
				desc.priority = priorityPass.GetPriority();
				desc.loadOperation = load;
				desc.passType = ERenderPassType::PostProcess;
				desc.acceptedBlendModes = EBlendMode::None;
				id = rpm.RegisterRenderPass(std::move(desc));
			}
			return id != INVALID_PASS_ID;
		};
	if (!ensure(m_MotionPassID, L"_MotionVectorPass", ERenderPassLoadOperation::RPLO_Clear, *geometry))
		return false;
	// 움직인 반투명 메시의 모션 벡터. 반투명 패스의 깊이를 읽기만 하므로 색·깊이·스텐실을 모두 지우지 않는다.
	// 반드시 TAA 패스보다 먼저 등록한다.
	if (m_TranslucentMotionPassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = prefix + L"_TranslucentMotionVectorPass";
		desc.priority = transparent->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		m_TranslucentMotionPassID = rpm.RegisterRenderPass(std::move(desc));
		if (m_TranslucentMotionPassID == INVALID_PASS_ID)
			return false;
	}
	return ensure(m_TemporalPassID, L"_TemporalAAPass", ERenderPassLoadOperation::RPLO_Load, *transparent);
}

bool Engine::DeferredSceneRenderer::EnsureDistortionPasses(RenderPassID transparentPass, const std::wstring& prefix,
	const std::wstring& colorName, const std::wstring& copyName)
{
	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	if (m_DistortionWritePassID == INVALID_PASS_ID)
	{
		RenderPassDesc writeDesc{};
		writeDesc.name = prefix + L"_DistortionWritePass";
		writeDesc.priority = transparent->GetPriority();
		writeDesc.loadOperation = ERenderPassLoadOperation::RPLO_Clear;
		writeDesc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		writeDesc.depthStencilName = transparent->GetDepthStencilName();
		writeDesc.sortType = ERenderSortType::None;
		writeDesc.passType = ERenderPassType::Distortion;
		writeDesc.acceptedBlendModes = EBlendMode::Distortion;
		m_DistortionWritePassID = rpm.RegisterRenderPass(std::move(writeDesc));
	}

	if (m_DistortionWritePassID != INVALID_PASS_ID && m_DistortionCompositePassID == INVALID_PASS_ID)
	{
		RenderPassDesc compositeDesc{};
		compositeDesc.name = prefix + L"_DistortionCompositePass";
		compositeDesc.priority = transparent->GetPriority();
		compositeDesc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		compositeDesc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		compositeDesc.renderTargetNames = { colorName };
		compositeDesc.prePassCopySrcRT = colorName;
		compositeDesc.prePassCopyDstRT = copyName;
		compositeDesc.requireNonEmptyPassID = m_DistortionWritePassID;
		compositeDesc.passType = ERenderPassType::PostProcess;
		compositeDesc.acceptedBlendModes = EBlendMode::None;
		m_DistortionCompositePassID = rpm.RegisterRenderPass(std::move(compositeDesc));
	}

	return m_DistortionWritePassID != INVALID_PASS_ID && m_DistortionCompositePassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitDistortionPasses(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto* writePass = m_DistortionWritePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DistortionWritePassID) : nullptr;
	auto* compositePass = m_DistortionCompositePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_DistortionCompositePassID) : nullptr;
	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	if (!writePass || !compositePass || !transparent || !transparent->IsEnabled() ||
		transparent->GetRenderTargetCount() == 0u || !transparent->HasPrePassCopy())
		return;

	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const std::wstring copyName = transparent->GetPrePassCopyDest();
	auto& targets = Engine::RenderTargetManager::Get();
	const auto* color = targets.GetRenderTarget(colorName);
	if (!color || !targets.GetRenderTarget(copyName))
		return;

	Engine::Shader* compositePS = GetOwnedShader(DistortionCompositePSKey, DistortionCompositePSFile, EShaderType::Fragment, m_DistortionShaderMissing);
	const auto fullscreenVS = Engine::ResourceManager::Get().GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	if (!compositePS || !fullscreenVS.Get() || !fullscreenVS->GetRHIShader())
		return;

	const auto* offsetTarget = EnsureOwnedTarget(colorName + L"_DistortionOffset", ETextureFormat::R16G16_FLOAT,
		color->GetWidth(), color->GetHeight(), m_DistortionOffsetTargetName,
		ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(0.0f));
	if (!offsetTarget)
		return;

	writePass->SetColorAttachments({ m_DistortionOffsetTargetName });
	writePass->SetDepthStencilAttachment(transparent->GetDepthStencilName());
	compositePass->SetColorAttachments({ colorName });
	compositePass->SetPrePassCopy(colorName, copyName);
	compositePass->SetRequireNonEmptyPassID(m_DistortionWritePassID);

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = fullscreenVS->GetRHIShader();
	pipelineDesc.pixelShader = compositePS->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = color->GetFormat();
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.cullMode = ECullMode::None;
	RHIPipeline* pipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!pipeline)
		return;

	auto& renderer = Engine::Renderer::Get();
	renderer.RegisterViewportCamera(sceneCamera, writePass, passes.AcceptSceneMeshes, passes.Geometry);

	const std::wstring offsetName = m_DistortionOffsetTargetName;
	renderer.SubmitCustomCommand([this, pipeline, copyName, offsetName](f32, RenderPass*) -> EResult
		{
			auto* rhi = Renderer::Get().GetRHI();
			auto& rtm = RenderTargetManager::Get();
			const auto* sceneCopy = rtm.GetRenderTarget(copyName);
			const auto* offsetRT = rtm.GetRenderTarget(offsetName);
			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);

			const bool succeeded = rhi && sampler && sceneCopy && sceneCopy->GetTexture() && offsetRT && offsetRT->GetTexture() &&
				IsSuccess(rhi->BindPipeline(pipeline)) &&
				IsSuccess(rhi->BindTextureSampler(sceneCopy->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
				IsSuccess(rhi->BindTextureSampler(offsetRT->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 1)) &&
				IsSuccess(rhi->Draw(3));
			if (!succeeded && !m_DistortionFailureLogged)
			{
				ENGINE_LOG_ERROR("Distortion composite pass failed.");
				m_DistortionFailureLogged = true;
			}
			return EResult::Success;
		}, m_DistortionCompositePassID);
}

bool Engine::DeferredSceneRenderer::SubmitSubsurfaceScattering(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	const auto setEnabled = [&](bool enabled)
		{
			for (const auto id : { m_SssBlurPassID, m_SssCompositePassID })
				if (auto* pass = id != INVALID_PASS_ID ? rpm.GetRenderPassByID(id) : nullptr)
					pass->SetEnabled(enabled);
		};

	// 조명 패스가 _SssDiffuse를 둘째 대상으로 가지고 있어야 한다. 직교 카메라는 거리 기반 번짐 폭을 정할 수 없어 제외한다.
	const auto* lighting = rpm.GetRenderPassByID(passes.Lighting);
	if (!m_SubsurfaceRequested || m_SubsurfaceWidth <= 0.0f || !lighting || !lighting->IsEnabled() || lighting->GetRenderTargetCount() < 2u || m_SssShaderMissing ||
		!SupportsScreenSpaceAmbientOcclusion(sceneCamera.projMatrix))
	{
		setEnabled(false);
		return false;
	}

	auto& targets = Engine::RenderTargetManager::Get();
	const std::wstring colorName = lighting->GetRenderTargetName(0);
	const std::wstring sssName = lighting->GetRenderTargetName(1);
	const auto* color = targets.GetRenderTarget(colorName);
	const auto* sss = targets.GetRenderTarget(sssName);
	Engine::Shader* ps = GetOwnedShader(SssBlurPSKey, SssBlurPSFile, EShaderType::Fragment, m_SssShaderMissing);
	const auto fullscreenVS = Engine::ResourceManager::Get().GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	if (!color || !sss || !ps || !fullscreenVS.Get() || !fullscreenVS->GetRHIShader())
	{
		setEnabled(false);
		return false;
	}
	const auto* temp = EnsureOwnedTarget(colorName + L"_SssBlurTemp", ETextureFormat::R16G16B16A16_FLOAT, color->GetWidth(), color->GetHeight(),
		m_SssTempTargetName, ETextureUsage::RenderTarget | ETextureUsage::Sampler, vec4(0.0f));
	if (!temp)
	{
		setEnabled(false);
		return false;
	}

	// 조명 패스와 같은 우선순위에 나중에 등록해 조명 → 가로 블러 → 합성 → 포워드 순서를 지킨다.
	if (m_SssBlurPassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = colorName + L"_SssBlurPass";
		desc.priority = lighting->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Clear;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		desc.isEnabled = false;
		m_SssBlurPassID = rpm.RegisterRenderPass(std::move(desc));
	}
	if (m_SssBlurPassID != INVALID_PASS_ID && m_SssCompositePassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = colorName + L"_SssCompositePass";
		desc.priority = lighting->GetPriority();
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		desc.isEnabled = false;
		m_SssCompositePassID = rpm.RegisterRenderPass(std::move(desc));
	}
	auto* blurPass = m_SssBlurPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_SssBlurPassID) : nullptr;
	auto* compositePass = m_SssCompositePassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_SssCompositePassID) : nullptr;
	if (!blurPass || !compositePass)
	{
		setEnabled(false);
		return false;
	}

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = fullscreenVS->GetRHIShader();
	pipelineDesc.pixelShader = ps->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 1;
	pipelineDesc.colorAttachmentFormats[0] = ETextureFormat::R16G16B16A16_FLOAT;
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.cullMode = ECullMode::None;
	RHIPipeline* blurPipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	// 합성 패스는 같은 셰이더로 HdrColor에 더한다.
	pipelineDesc.colorAttachmentFormats[0] = color->GetFormat();
	pipelineDesc.blendState.enable = true;
	pipelineDesc.blendState.srcColor = EBlendFactor::One;
	pipelineDesc.blendState.dstColor = EBlendFactor::One;
	pipelineDesc.blendState.colorBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.srcAlpha = EBlendFactor::Zero;
	pipelineDesc.blendState.dstAlpha = EBlendFactor::One;
	pipelineDesc.blendState.alphaBlendOp = EBlendOp::Add;
	pipelineDesc.blendState.enableColorWriteMask = true;
	pipelineDesc.blendState.colorWriteMask = EColorChannel::RGB;
	RHIPipeline* compositePipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!blurPipeline || !compositePipeline)
	{
		setEnabled(false);
		return false;
	}

	blurPass->SetColorAttachments({ m_SssTempTargetName });
	blurPass->SetLoadOperation(ERenderPassLoadOperation::RPLO_Clear);
	compositePass->SetColorAttachments({ colorName });
	blurPass->SetEnabled(true);
	compositePass->SetEnabled(true);

	static const std::array<vec4, SssSampleCount> kernel = BuildSssKernel();
	SssBlurParams params;
	params.Kernel = kernel;
	params.ProjScale = vec2(sceneCamera.projMatrix[0][0], sceneCamera.projMatrix[1][1]);
	params.CameraPos = sceneCamera.cameraPosition;
	params.Width = m_SubsurfaceWidth;

	const std::wstring positionName = passes.LightingInputs[4];
	const std::wstring shadingName = passes.LightingInputs[5];
	const auto submit = [&](RenderPassID passID, RHIPipeline* pipeline, const std::wstring& sourceName, const vec2& direction)
		{
			SssBlurParams passParams = params;
			passParams.Direction = direction;
			renderer.SubmitCustomCommand([this, pipeline, passParams, sourceName, positionName, shadingName](f32, RenderPass*) -> EResult
				{
					auto* rhi = Renderer::Get().GetRHI();
					auto& rtm = RenderTargetManager::Get();
					const auto* source = rtm.GetRenderTarget(sourceName);
					const auto* position = rtm.GetRenderTarget(positionName);
					const auto* shading = rtm.GetRenderTarget(shadingName);
					SamplerDesc samplerDesc{};
					samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
					auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
					const bool succeeded = rhi && sampler && source && source->GetTexture() && position && position->GetTexture() &&
						shading && shading->GetTexture() &&
						IsSuccess(rhi->BindPipeline(pipeline)) &&
						IsSuccess(rhi->BindConstantBuffer(&passParams, sizeof(passParams), 3)) &&
						IsSuccess(rhi->BindTextureSampler(source->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
						IsSuccess(rhi->BindTextureSampler(position->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 1)) &&
						IsSuccess(rhi->BindTextureSampler(shading->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 2)) &&
						IsSuccess(rhi->Draw(3));
					if (!succeeded && !m_SssFailureLogged)
					{
						ENGINE_LOG_ERROR("Subsurface scattering pass failed.");
						m_SssFailureLogged = true;
					}
					return EResult::Success;
				}, passID);
		};
	submit(m_SssBlurPassID, blurPipeline, sssName, vec2(1.0f, 0.0f));
	submit(m_SssCompositePassID, compositePipeline, m_SssTempTargetName, vec2(0.0f, 1.0f));
	return true;
}

CameraBuffer Engine::DeferredSceneRenderer::PrepareTemporalAA(const CameraBuffer& camera, Engine::Scene* scene, const DeferredScenePassBindings& passes)
{
	// 쓰지 않는 동안의 이력은 다시 켤 때 이어 쓰지 않는다.
	const auto disable = [&]() -> const CameraBuffer&
		{
			m_TemporalAAActive = false;
			m_TemporalJitterNDC = vec2(0.0f);
			m_TemporalHistory.Reset();
			m_MotionHistory.Reset();
			return camera;
		};

	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	const auto* geometry = rpm.GetRenderPassByID(passes.Geometry);
	const auto* lighting = rpm.GetRenderPassByID(passes.Lighting);
	if (!scene || !passes.AcceptSceneMeshes || !m_TemporalAAEnabled || !SupportsTemporalAA(camera) ||
		renderer.GetRHIType() != ERHIType::DirectX12 || !geometry || !geometry->IsEnabled() || !lighting || !lighting->IsEnabled() ||
		!transparent || transparent->GetRenderTargetCount() == 0u || !transparent->HasPrePassCopy())
		return disable();

	// 반투명 패스가 쓰고 난 장면 복사 타깃을 이번 프레임의 입력으로 다시 쓴다.
	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const std::wstring copyName = transparent->GetPrePassCopyDest();
	auto& targets = Engine::RenderTargetManager::Get();
	const auto* color = targets.GetRenderTarget(colorName);
	if (!color || !targets.GetRenderTarget(copyName) || !targets.GetRenderTarget(passes.LightingInputs[0]) || !targets.GetRenderTarget(passes.LightingInputs[4]))
		return disable();

	Engine::Shader* resolvePS = GetOwnedShader(TemporalAAShaderKey, TemporalAAShaderFile, EShaderType::Fragment, m_TemporalShaderMissing);
	Engine::Shader* motionVS = GetOwnedShader(MotionVectorVSKey, MotionVectorVSFile, EShaderType::Vertex, m_TemporalShaderMissing);
	Engine::Shader* motionSkinningVS = GetOwnedShader(MotionVectorSkinningVSKey, MotionVectorSkinningVSFile, EShaderType::Vertex, m_TemporalShaderMissing);
	Engine::Shader* motionPS = GetOwnedShader(MotionVectorPSKey, MotionVectorPSFile, EShaderType::Fragment, m_TemporalShaderMissing);
	// 지형 셰이더가 없어도 TAA는 켜 두고 움직인 지형만 카메라 이동으로 처리한다.
	Engine::Shader* motionTerrainVS = GetOwnedShader(MotionVectorTerrainVSKey, MotionVectorTerrainVSFile, EShaderType::Vertex, m_MotionTerrainShaderMissing);
	const auto fullscreenVS = Engine::ResourceManager::Get().GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	if (!resolvePS || !motionVS || !motionSkinningVS || !motionPS || !fullscreenVS.Get() || !fullscreenVS->GetRHIShader())
		return disable();

	const uint32 width = color->GetWidth();
	const uint32 height = color->GetHeight();
	struct TargetInfo { const wchar_t* Suffix; ETextureFormat Format; vec4 ClearColor; };
	const TargetInfo targetInfos[TemporalTargetCount] = {
		{ L"_MotionVectors", ETextureFormat::R16G16_FLOAT, vec4(NoMotion, NoMotion, 0.0f, 0.0f) },
		{ L"_TemporalColor0", ETextureFormat::R16G16B16A16_FLOAT, vec4(0.0f) },
		{ L"_TemporalColor1", ETextureFormat::R16G16B16A16_FLOAT, vec4(0.0f) },
	};
	for (int index = 0; index < TemporalTargetCount; ++index)
	{
		if (!EnsureOwnedTarget(colorName + targetInfos[index].Suffix, targetInfos[index].Format, width, height, m_TemporalTargetNames[index],
			ETextureUsage::RenderTarget | ETextureUsage::Sampler, targetInfos[index].ClearColor))
			return disable();
	}
	if (!EnsureTemporalAAPasses(passes.Geometry, passes.ForwardTransparent, colorName))
		return disable();
	auto* motionPass = rpm.GetRenderPassByID(m_MotionPassID);
	auto* temporalPass = rpm.GetRenderPassByID(m_TemporalPassID);
	if (!motionPass || !temporalPass)
		return disable();

	RHIPipelineDesc pipelineDesc{};
	pipelineDesc.pipelineType = EPipelineType::Graphics;
	pipelineDesc.vertexShader = fullscreenVS->GetRHIShader();
	pipelineDesc.pixelShader = resolvePS->GetRHIShader();
	pipelineDesc.colorAttachmentCount = 2;
	pipelineDesc.colorAttachmentFormats[0] = color->GetFormat();
	pipelineDesc.colorAttachmentFormats[1] = ETextureFormat::R16G16B16A16_FLOAT;
	pipelineDesc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
	pipelineDesc.depthStencilState.depthTestEnable = false;
	pipelineDesc.depthStencilState.depthWriteEnable = false;
	pipelineDesc.topology = ETopology::TriangleList;
	pipelineDesc.cullMode = ECullMode::None;
	RHIPipeline* pipeline = Engine::PipelineManager::Get().GetOrCreatePipeline(pipelineDesc);
	if (!pipeline)
		return disable();

	const auto frame = m_TemporalHistory.Begin(camera, scene, width, height);
	const uint32 jitterPhases = ComputeTemporalJitterPhaseCount(
		width, m_UpscalingDisplayWidth > 0u ? m_UpscalingDisplayWidth : width);
	const vec2 jitter = TemporalJitterPixels(frame.FrameIndex, jitterPhases);
	const CameraBuffer jittered = MakeJitteredCamera(camera, jitter, width, height);
	const std::wstring historyName = m_TemporalTargetNames[TemporalColor0 + frame.ReadIndex];
	const std::wstring writeName = m_TemporalTargetNames[TemporalColor0 + frame.WriteIndex];
	motionPass->SetColorAttachments({ m_TemporalTargetNames[TemporalMotion] });
	auto* translucentMotionPass = rpm.GetRenderPassByID(m_TranslucentMotionPassID);
	if (!translucentMotionPass)
		return disable();
	translucentMotionPass->SetColorAttachments({ m_TemporalTargetNames[TemporalMotion] });
	translucentMotionPass->SetDepthStencilAttachment(transparent->GetDepthStencilName());
	temporalPass->SetColorAttachments({ colorName, writeName });
	temporalPass->SetPrePassCopy(colorName, copyName);

	// 1. 움직인 물체의 모션 벡터. 실패해도 카메라 이동만 반영하고 계속한다.
	MotionVectorInfo motionInfo;
	motionInfo.geometryPass = passes.Geometry;
	motionInfo.transparentPass = passes.ForwardTransparent;
	motionInfo.jitteredViewProjection = jittered.viewProjMatrix;
	motionInfo.viewProjection = camera.viewProjMatrix;
	motionInfo.previousViewProjection = frame.PrevViewProjection;
	motionInfo.staticVertexShader = motionVS;
	motionInfo.skinnedVertexShader = motionSkinningVS;
	motionInfo.terrainVertexShader = motionTerrainVS;
	motionInfo.pixelShader = motionPS;
	motionInfo.draw = frame.Valid;
	renderer.SubmitCustomCommand([this, motionInfo, positionName = passes.LightingInputs[4]](f32, RenderPass* pass) mutable -> EResult
		{
			const auto* position = RenderTargetManager::Get().GetRenderTarget(positionName);
			motionInfo.position = position ? position->GetTexture() : nullptr;
			if (IsFailure(Renderer::Get().RenderMotionVectors(motionInfo, m_MotionHistory, pass)) && !m_TemporalFailureLogged)
			{
				ENGINE_LOG_ERROR("Motion vectors were not drawn; moving objects are treated as static by temporal anti-aliasing.");
				m_TemporalFailureLogged = true;
			}
			return EResult::Success;
		}, m_MotionPassID);

	// 1-1. 움직인 반투명 메시의 모션 벡터. 반투명 패스 뒤에 같은 타깃에 덧그려, 뒤의 불투명 물체가 아니라 반투명 표면과 함께 이력이 움직이게 한다.
	// 이력은 위 명령이 이미 기록했다. 반투명 메시 전체 실루엣에 쓰므로 알파가 낮은 부분도 반투명 표면의 이동량을 따른다.
	motionInfo.translucentPhase = true;
	renderer.SubmitCustomCommand([this, motionInfo, positionName = passes.LightingInputs[4]](f32, RenderPass* pass) mutable -> EResult
		{
			const auto* position = RenderTargetManager::Get().GetRenderTarget(positionName);
			motionInfo.position = position ? position->GetTexture() : nullptr;
			if (IsFailure(Renderer::Get().RenderMotionVectors(motionInfo, m_MotionHistory, pass)) && !m_TemporalFailureLogged)
			{
				ENGINE_LOG_ERROR("Translucent motion vectors were not drawn; moving translucent objects are treated as static by temporal anti-aliasing.");
				m_TemporalFailureLogged = true;
			}
			return EResult::Success;
		}, m_TranslucentMotionPassID);

	// 2. 이전 결과와 섞어 장면 색과 다음 프레임의 이력에 함께 쓴다.
	TemporalAAParams params{};
	params.ViewProjection = camera.viewProjMatrix;
	params.PreviousViewProjection = frame.PrevViewProjection;
	params.InvViewProjection = camera.invViewProjMatrix;
	params.CameraPosition = camera.cameraPosition;
	params.HasHistory = frame.Valid ? 1u : 0u;
	params.JitterPixels = jitter;
	params.Sharpness = std::clamp(m_UpscalingSharpness, 0.0f, 1.0f);
	const std::array<std::wstring, 5> inputs{ passes.LightingInputs[0], copyName, historyName, m_TemporalTargetNames[TemporalMotion], passes.LightingInputs[4] };

	// AMD FidelityFX FSR 경로 준비 (선택 시 출력 해상도 UAV 텍스처 확보 + 컨텍스트 초기화)
	bool tryFSR = false;
	const uint32 dispW = m_UpscalingDisplayWidth > 0u ? m_UpscalingDisplayWidth : width;
	const uint32 dispH = m_UpscalingDisplayHeight > 0u ? m_UpscalingDisplayHeight : height;
	const std::wstring depthRTName = transparent->GetDepthStencilName();
	if (m_UpscalerBackend == EUpscalerBackend::FSR && !depthRTName.empty() && Renderer::IsCreated() && Renderer::Get().GetRHI())
	{
		RHI* rhi = Renderer::Get().GetRHI();
		if (QueryUpscalerSupport(rhi).FSRSupported)
		{
			if (!m_ExternalUpscaler || m_ExternalUpscaler->GetBackend() != EUpscalerBackend::FSR)
				m_ExternalUpscaler = CreateExternalUpscaler(EUpscalerBackend::FSR, rhi);

			if (m_ExternalUpscaler &&
				(m_ExternalUpscalerWidth != dispW || m_ExternalUpscalerHeight != dispH))
			{
				if (m_ExternalUpscaler->Initialize(*rhi, dispW, dispH))
				{
					m_ExternalUpscalerWidth = dispW;
					m_ExternalUpscalerHeight = dispH;
				}
				else
				{
					m_ExternalUpscaler.reset();
					m_ExternalUpscalerWidth = m_ExternalUpscalerHeight = 0;
				}
			}

			if (m_ExternalUpscaler)
			{
				if (m_FSROutputRTName.empty())
					m_FSROutputRTName = colorName + L"_FSROutput";
				auto& rtMgr = RenderTargetManager::Get();
				auto* fsrRT = rtMgr.GetRenderTarget(m_FSROutputRTName);
				if (!fsrRT)
				{
					RenderTargetDesc fsrDesc{};
					fsrDesc.name = m_FSROutputRTName;
					fsrDesc.textureDesc.width = dispW;
					fsrDesc.textureDesc.height = dispH;
					fsrDesc.textureDesc.format = ETextureFormat::R16G16B16A16_FLOAT;
					fsrDesc.textureDesc.dimension = ETextureDimension::Texture2D;
					fsrDesc.textureDesc.arraySize = 1;
					fsrDesc.textureDesc.usage = ETextureUsage::Sampler | ETextureUsage::RenderTarget | ETextureUsage::ComputeReadWrite;
					fsrRT = rtMgr.CreateRenderTarget(&fsrDesc);
				}
				else if (fsrRT->GetTexture() &&
					(fsrRT->GetTexture()->GetWidth() != dispW || fsrRT->GetTexture()->GetHeight() != dispH))
				{
					(void)fsrRT->Resize(dispW, dispH);
				}
				tryFSR = fsrRT && fsrRT->GetTexture() && fsrRT->GetTexture()->GetNativeHandle();
			}
		}
	}
	m_FSRActive = tryFSR;

	renderer.SubmitCustomCommand([this, pipeline, params, inputs, tryFSR, depthRTName, width, height, dispW, dispH, resetHistory = !frame.Valid](f32 dt, RenderPass*) -> EResult
		{
			auto* rhi = Renderer::Get().GetRHI();
			if (tryFSR && rhi && m_ExternalUpscaler)
			{
				auto& rtMgr = RenderTargetManager::Get();
				auto* colorRT = rtMgr.GetRenderTarget(inputs[1]);
				auto* depthRT = rtMgr.GetRenderTarget(depthRTName);
				auto* motionRT = rtMgr.GetRenderTarget(inputs[3]);
				auto* outRT = rtMgr.GetRenderTarget(m_FSROutputRTName);
				if (colorRT && colorRT->GetTexture() && depthRT && depthRT->GetTexture() &&
					motionRT && motionRT->GetTexture() && outRT && outRT->GetTexture())
				{
					RHI::RHIResourceBarrier preBarriers[4]{};
					preBarriers[0] = { colorRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					preBarriers[1] = { depthRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					preBarriers[2] = { motionRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					preBarriers[3] = { outRT->GetTexture(), nullptr, RHI::ERHIResourceState::UnorderedAccess, false };
					(void)rhi->ResourceBarriers(preBarriers, 4);

					UpscalerDispatchDesc fsrDesc{};
					fsrDesc.ColorInput = colorRT->GetTexture();
					fsrDesc.DepthInput = depthRT->GetTexture();
					fsrDesc.MotionVectors = motionRT->GetTexture();
					fsrDesc.OutputColor = outRT->GetTexture();
					fsrDesc.RenderWidth = width;
					fsrDesc.RenderHeight = height;
					fsrDesc.DisplayWidth = dispW;
					fsrDesc.DisplayHeight = dispH;
					fsrDesc.JitterOffsetPixels = params.JitterPixels;
					fsrDesc.DeltaTimeSeconds = dt > 0.0f ? dt : 0.016f;
					fsrDesc.Sharpness = params.Sharpness;
					fsrDesc.ResetHistory = resetHistory;

					const bool fsrOk = m_ExternalUpscaler->Dispatch(*rhi, fsrDesc);
					RHI::RHIResourceBarrier postBarrier{ outRT->GetTexture(), nullptr, RHI::ERHIResourceState::ShaderResource, false };
					(void)rhi->ResourceBarriers(&postBarrier, 1);
					if (fsrOk)
					{
						m_TemporalHistory.Commit();
						return EResult::Success;
					}
				}
				m_FSRActive = false;
			}

			SamplerDesc samplerDesc{};
			samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = ESamplerAddressMode::Clamp;
			auto* sampler = SamplerManager::Get().GetOrCreateSampler(samplerDesc);
			bool succeeded = rhi && sampler && IsSuccess(rhi->BindPipeline(pipeline)) && IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 3));
			for (uint32 index = 0; succeeded && index < inputs.size(); ++index)
			{
				const auto* input = RenderTargetManager::Get().GetRenderTarget(inputs[index]);
				succeeded = input && input->GetTexture() && IsSuccess(rhi->BindTextureSampler(input->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + index));
			}
			succeeded = succeeded && IsSuccess(rhi->Draw(3));
			if (succeeded)
			{
				m_TemporalHistory.Commit();
			}
			else if (!m_TemporalFailureLogged)
			{
				ENGINE_LOG_ERROR("Temporal anti-aliasing was not applied.");
				m_TemporalFailureLogged = true;
			}
			return EResult::Success;
		}, m_TemporalPassID);

	m_TemporalAAActive = true;
	m_TemporalJitterNDC = TemporalJitterNDC(jitter, width, height);
	return jittered;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::DispatchRaytracedReflection(Engine::RHI& rhi, Engine::Scene* scene, RenderPassID viewID,
	const std::wstring& positionTargetName, const CameraBuffer& camera, const RaytracedReflectionInputs& inputs)
{
	if (!scene || !Engine::RaytracingSceneManager::IsCreated())
		return nullptr;

	auto& raytracing = Engine::RaytracingSceneManager::Get();
	Engine::RHIAccelerationStructure* topLevel = raytracing.GetTopLevelAS(scene, viewID);
	Engine::RenderTarget* position = Engine::RenderTargetManager::Get().GetRenderTarget(positionTargetName);
	if (!topLevel || !position || !position->GetTexture())
		return nullptr;

	RaytracedReflectionParams params{};
	params.InstanceTable = raytracing.GetInstanceTableIndex(scene, viewID);
	if (params.InstanceTable == Engine::RHI::INVALID_BINDLESS_INDEX)
		return nullptr;

	const Engine::uint32 width = position->GetWidth();
	const Engine::uint32 height = position->GetHeight();
	struct TargetInfo { const wchar_t* Suffix; Engine::ETextureFormat Format; };
	static constexpr TargetInfo targetInfos[ReflectionTargetCount] = {
		{ L"_ReflectionTrace", Engine::ETextureFormat::R16G16B16A16_FLOAT },        // 비율을 곱한 색, 합성 비율
		{ L"_ReflectionDistance", Engine::ETextureFormat::R16_FLOAT },
		{ L"_ReflectionAccumulated0", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_ReflectionAccumulated1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_ReflectionGeometry0", Engine::ETextureFormat::R16G16B16A16_FLOAT },     // 카메라 거리, 법선, 누적 횟수
		{ L"_ReflectionGeometry1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedReflection", Engine::ETextureFormat::R16G16B16A16_FLOAT },
	};
	std::array<Engine::RHITexture*, ReflectionTargetCount> textures{};
	for (int index = 0; index < ReflectionTargetCount; ++index)
	{
		Engine::RenderTarget* target = EnsureOwnedTarget(positionTargetName + targetInfos[index].Suffix, targetInfos[index].Format,
			width, height, m_ReflectionTargetNames[index]);
		if (!target)
			return nullptr;
		textures[index] = target->GetTexture();
	}

	Engine::RHIPipeline* tracePipeline = GetRaytracedReflectionPipeline();
	Engine::RHIPipeline* temporalPipeline = GetRaytracingPipeline(ReflectionTemporalShaderKey, ReflectionTemporalShaderFile, m_ReflectionTemporalShaderMissing);
	Engine::RHIPipeline* filterPipeline = GetRaytracingPipeline(ReflectionFilterShaderKey, ReflectionFilterShaderFile, m_ReflectionFilterShaderMissing);
	if (!tracePipeline || !temporalPipeline || !filterPipeline)
		return nullptr;

	const auto frame = m_ReflectionHistory.Begin(camera, scene, width, height);
	const auto dispatch = [&](const wchar_t* name, Engine::RHIPipeline* pipeline, const auto& constants, std::initializer_list<Engine::RHITexture*> outputs, bool traces)
		{
			rhi.BeginPassMetrics(positionTargetName + name);
			bool succeeded = Engine::IsSuccess(rhi.BindPipeline(pipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(&constants, sizeof(constants), 3));
			if (succeeded && traces)
				succeeded = Engine::IsSuccess(rhi.BindAccelerationStructure(topLevel, RaytracedShadowTLASSlot));
			Engine::uint32 slot = 0;
			for (auto* output : outputs)
				succeeded = succeeded && Engine::IsSuccess(rhi.BindComputeStorageTexture(output, slot++));
			succeeded = succeeded && Engine::IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
			rhi.EndPassMetrics();
			return succeeded;
		};

	// 1. 추적
	params.SunLight = inputs.SunLight;
	params.SkyZenith = inputs.SkyZenith;
	params.IBLIntensity = inputs.IBLIntensity;
	params.HasIBLMaps = inputs.HasIBLMaps ? 1u : 0u;
	params.PixelSpread = 2.0f / (glm::max(std::abs(camera.projMatrix[1][1]), 0.1f) * static_cast<Engine::f32>(glm::max(height, 1u)));
	params.FrameIndex = frame.FrameIndex;
	if (!dispatch(L"_ReflectionTracePass", tracePipeline, params, { textures[ReflectionTrace], textures[ReflectionDistance] }, true))
		return nullptr;

	// 2. 시간 누적. 앞 패스가 쓴 텍스처의 번호를 얻을 때 읽기 상태로 바뀐다.
	Engine::RHITexture* accumulated = textures[ReflectionAccumulated0 + frame.WriteIndex];
	Engine::RHITexture* geometry = textures[ReflectionGeometry0 + frame.WriteIndex];
	ReflectionDenoiseParams denoise{};
	denoise.PrevViewProjection = frame.PrevViewProjection;
	denoise.PrevCameraPosition = frame.PrevCameraPosition;
	denoise.HistoryState = !frame.Valid ? 0u : (frame.CameraMoved ? 1u : 2u);
	denoise.FrameIndex = frame.FrameIndex;
	denoise.InputTexture = rhi.GetBindlessIndex(textures[ReflectionTrace]);
	denoise.HitDistanceTexture = rhi.GetBindlessIndex(textures[ReflectionDistance]);
	denoise.HistoryTexture = rhi.GetBindlessIndex(textures[ReflectionAccumulated0 + frame.ReadIndex]);
	denoise.GeometryTexture = rhi.GetBindlessIndex(textures[ReflectionGeometry0 + frame.ReadIndex]);
	// TAA가 켜져 있으면 모션 벡터 패스가 조명 앞에서 이번 프레임의 이동량을 이미 그렸다. 얻지 못하면 카메라 이동만 반영한다.
	if (m_TemporalAAActive && !m_TemporalTargetNames[TemporalMotion].empty())
	{
		const Engine::RenderTarget* motion = Engine::RenderTargetManager::Get().GetRenderTarget(m_TemporalTargetNames[TemporalMotion]);
		if (motion && motion->GetTexture())
			denoise.MotionTexture = rhi.GetBindlessIndex(motion->GetTexture());
	}
	for (const Engine::uint32 index : { denoise.InputTexture, denoise.HitDistanceTexture, denoise.HistoryTexture, denoise.GeometryTexture })
	{
		if (index == Engine::RHI::INVALID_BINDLESS_INDEX)
			return nullptr;
	}
	if (!dispatch(L"_ReflectionTemporalPass", temporalPipeline, denoise, { accumulated, geometry }, false))
		return nullptr;

	// 3. 공간 필터. 결과를 누적에 되먹이지 않아 시간이 지나도 더 번지지 않는다.
	denoise.InputTexture = rhi.GetBindlessIndex(accumulated);
	denoise.GeometryTexture = rhi.GetBindlessIndex(geometry);
	if (denoise.InputTexture == Engine::RHI::INVALID_BINDLESS_INDEX || denoise.GeometryTexture == Engine::RHI::INVALID_BINDLESS_INDEX ||
		!dispatch(L"_ReflectionFilterPass", filterPipeline, denoise, { textures[ReflectionFiltered] }, false))
		return nullptr;

	m_ReflectionHistory.Commit();
	return textures[ReflectionFiltered];
}

Engine::RHITexture* Engine::DeferredSceneRenderer::DispatchAmbientOcclusion(Engine::RHI& rhi, Engine::Scene* scene, RenderPassID viewID,
	const std::wstring& positionTargetName, const CameraBuffer& camera, const CameraBuffer& sceneCamera, EAmbientOcclusionMode mode,
	const vec2& previousJitterNDC)
{
	Engine::RenderTarget* position = Engine::RenderTargetManager::Get().GetRenderTarget(positionTargetName);
	if (!scene || !position || !position->GetTexture())
		return nullptr;

	// TLAS 빌드에 실패했거나 셰이더가 없으면 이번 프레임은 화면 공간으로 계산한다.
	Engine::RHIAccelerationStructure* topLevel = nullptr;
	Engine::RHIPipeline* raytracedPipeline = nullptr;
	if (mode == EAmbientOcclusionMode::Raytraced)
	{
		topLevel = Engine::RaytracingSceneManager::IsCreated() ? Engine::RaytracingSceneManager::Get().GetTopLevelAS(scene, viewID) : nullptr;
		raytracedPipeline = topLevel ? GetRaytracingPipeline(RaytracedAOShaderKey, RaytracedAOShaderFile, m_RaytracedAOShaderMissing) : nullptr;
		if (!raytracedPipeline)
			mode = EAmbientOcclusionMode::ScreenSpace;
	}
	const bool raytraced = mode == EAmbientOcclusionMode::Raytraced;
	Engine::RHIPipeline* occlusionPipeline = raytraced ? raytracedPipeline :
		GetRaytracingPipeline(ScreenSpaceAOShaderKey, ScreenSpaceAOShaderFile, m_ScreenSpaceAOShaderMissing);
	Engine::RHIPipeline* temporalPipeline = GetRaytracingPipeline(AmbientOcclusionTemporalShaderKey, AmbientOcclusionTemporalShaderFile, m_AmbientOcclusionTemporalShaderMissing);
	if (!occlusionPipeline || !temporalPipeline)
		return nullptr;

	const Engine::uint32 width = position->GetWidth();
	const Engine::uint32 height = position->GetHeight();
	struct TargetInfo { const wchar_t* Suffix; Engine::ETextureFormat Format; };
	static constexpr TargetInfo targetInfos[AmbientOcclusionTargetCount] = {
		{ L"_AmbientOcclusionRaw", Engine::ETextureFormat::R32_FLOAT },               // 이번 프레임 가시성
		{ L"_AmbientOcclusion0", Engine::ETextureFormat::R16G16B16A16_FLOAT },        // 가시성, 카메라 거리, 누적 횟수
		{ L"_AmbientOcclusion1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
	};
	std::array<Engine::RHITexture*, AmbientOcclusionTargetCount> textures{};
	for (int index = 0; index < AmbientOcclusionTargetCount; ++index)
	{
		Engine::RenderTarget* target = EnsureOwnedTarget(positionTargetName + targetInfos[index].Suffix, targetInfos[index].Format,
			width, height, m_AmbientOcclusionTargetNames[index]);
		if (!target)
			return nullptr;
		textures[index] = target->GetTexture();
	}

	// 방식이 바뀌면 노이즈 성질이 달라 이전 결과를 이어 쓰지 않는다.
	if (m_AmbientOcclusionHistoryPath != mode)
		m_AmbientOcclusionHistory.Reset();
	m_AmbientOcclusionHistoryPath = mode;
	m_AmbientOcclusionActive = mode;
	const auto frame = m_AmbientOcclusionHistory.Begin(camera, scene, width, height);

	// 화면 방향과 반경은 G-Buffer를 그린 카메라 기준이다(지터는 방향과 크기를 바꾸지 않는다).
	const ScreenAxes axes = GetScreenAxes(sceneCamera.viewMatrix, sceneCamera.projMatrix);
	AmbientOcclusionParams params{};
	params.PrevViewProjection = frame.PrevViewProjection;
	params.CameraPosition = sceneCamera.cameraPosition;
	params.Radius = raytraced ? RaytracedAORadius : ScreenSpaceAORadius;
	params.ScreenRight = axes.Right;
	params.PixelsPerMeter = PixelsPerMeterAtUnitDistance(sceneCamera.projMatrix, height);
	params.ScreenUp = axes.Up;
	params.MaxRadiusPixels = glm::max(ScreenSpaceAOMaxRadiusFraction * static_cast<f32>(height), 8.0f);
	params.PrevCameraPosition = frame.PrevCameraPosition;
	params.Power = raytraced ? 1.0f : ScreenSpaceAOPower;
	params.PrevJitterUV = NDCOffsetToUV(previousJitterNDC);
	params.FrameIndex = frame.FrameIndex;
	params.HistoryValid = frame.Valid ? 1u : 0u;
	params.RayCount = RaytracedAORayCount;
	params.MaxHistory = raytraced ? RaytracedAOMaxHistory : ScreenSpaceAOMaxHistory;

	// 1. 이번 프레임 값
	rhi.BeginPassMetrics(positionTargetName + (raytraced ? L"_RaytracedAOPass" : L"_ScreenSpaceAOPass"));
	bool succeeded = Engine::IsSuccess(rhi.BindPipeline(occlusionPipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 3));
	if (succeeded && raytraced)
		succeeded = Engine::IsSuccess(rhi.BindAccelerationStructure(topLevel, RaytracedShadowTLASSlot));
	succeeded = succeeded && Engine::IsSuccess(rhi.BindComputeStorageTexture(textures[AmbientOcclusionRaw], 0)) &&
		Engine::IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
	rhi.EndPassMetrics();
	if (!succeeded)
		return nullptr;

	// 2. 공간 필터와 시간 누적. 입력은 t14·t15로 읽고 다음 Compute 전에 비운다.
	Engine::RHITexture* history = textures[AmbientOcclusionHistory0 + frame.ReadIndex];
	Engine::RHITexture* accumulated = textures[AmbientOcclusionHistory0 + frame.WriteIndex];
	rhi.BeginPassMetrics(positionTargetName + L"_AmbientOcclusionTemporalPass");
	succeeded = Engine::IsSuccess(rhi.BindPipeline(temporalPipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 3)) &&
		Engine::IsSuccess(rhi.BindTexture(textures[AmbientOcclusionRaw], AmbientOcclusionRawSlot)) &&
		Engine::IsSuccess(rhi.BindTexture(history, AmbientOcclusionHistorySlot)) &&
		Engine::IsSuccess(rhi.BindComputeStorageTexture(accumulated, 0)) &&
		Engine::IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
	rhi.EndPassMetrics();
	(void)rhi.BindTexture(nullptr, AmbientOcclusionRawSlot);
	(void)rhi.BindTexture(nullptr, AmbientOcclusionHistorySlot);
	if (!succeeded)
		return nullptr;

	m_AmbientOcclusionHistory.Commit();
	return accumulated;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::DispatchRaytracedShadowMask(Engine::RHI& rhi, Engine::Scene* scene,
	RenderPassID viewID, const std::wstring& positionTargetName, const CameraBuffer& camera, const RaytracedShadowAssignment& lights, bool denoise)
{
	if (!scene || !Engine::RaytracingSceneManager::IsCreated())
		return nullptr;

	Engine::RHIAccelerationStructure* topLevel = Engine::RaytracingSceneManager::Get().GetTopLevelAS(scene, viewID);
	Engine::RenderTarget* position = Engine::RenderTargetManager::Get().GetRenderTarget(positionTargetName);
	if (!topLevel || !position || !position->GetTexture())
		return nullptr;

	const Engine::uint32 width = position->GetWidth();
	const Engine::uint32 height = position->GetHeight();
	Engine::RenderTarget* mask = EnsureOwnedTarget(positionTargetName + L"_RaytracedShadowMask",
		Engine::ETextureFormat::R8G8B8A8_UNORM, width, height, m_RaytracedShadowMaskName); // 광원 최대 4개의 가시성을 채널마다 담는다.
	Engine::RHIPipeline* pipeline = GetRaytracedShadowPipeline();
	if (!mask || !pipeline)
		return nullptr;

	const auto dispatch = [&](const wchar_t* name, Engine::RHIPipeline* computePipeline, const void* constants, Engine::uint32 constantSize,
		std::initializer_list<Engine::RHITexture*> outputs, bool traces)
		{
			rhi.BeginPassMetrics(positionTargetName + name);
			bool succeeded = Engine::IsSuccess(rhi.BindPipeline(computePipeline)) && Engine::IsSuccess(rhi.BindConstantBuffer(constants, constantSize, 3));
			if (succeeded && traces)
				succeeded = Engine::IsSuccess(rhi.BindAccelerationStructure(topLevel, RaytracedShadowTLASSlot));
			Engine::uint32 slot = 0;
			for (auto* output : outputs)
				succeeded = succeeded && Engine::IsSuccess(rhi.BindComputeStorageTexture(output, slot++));
			succeeded = succeeded && Engine::IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u));
			rhi.EndPassMetrics();
			return succeeded;
		};

	// 누적에 쓸 타깃과 셰이더. 하나라도 없으면 한 표본의 결과를 그대로 쓴다.
	struct TargetInfo { const wchar_t* Suffix; Engine::ETextureFormat Format; };
	static constexpr TargetInfo targetInfos[ShadowTargetCount] = {
		{ L"_RaytracedShadowTrace", Engine::ETextureFormat::R8G8B8A8_UNORM },
		{ L"_RaytracedShadowPenumbra", Engine::ETextureFormat::R16G16B16A16_FLOAT },          // 채널별 반그림자 반지름(m)
		{ L"_RaytracedShadowAccumulated0", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedShadowAccumulated1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedShadowPenumbraHistory0", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedShadowPenumbraHistory1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
		{ L"_RaytracedShadowGeometry0", Engine::ETextureFormat::R16G16B16A16_FLOAT },          // 카메라 거리, 법선, 누적 횟수
		{ L"_RaytracedShadowGeometry1", Engine::ETextureFormat::R16G16B16A16_FLOAT },
	};
	std::array<Engine::RHITexture*, ShadowTargetCount> textures{};
	Engine::RHIPipeline* temporalPipeline = nullptr;
	Engine::RHIPipeline* filterPipeline = nullptr;
	if (denoise)
	{
		temporalPipeline = GetRaytracingPipeline(ShadowTemporalShaderKey, ShadowTemporalShaderFile, m_ShadowTemporalShaderMissing);
		filterPipeline = GetRaytracingPipeline(ShadowFilterShaderKey, ShadowFilterShaderFile, m_ShadowFilterShaderMissing);
		denoise = temporalPipeline && filterPipeline;
		for (int index = 0; denoise && index < ShadowTargetCount; ++index)
		{
			Engine::RenderTarget* target = EnsureOwnedTarget(positionTargetName + targetInfos[index].Suffix, targetInfos[index].Format,
				width, height, m_ShadowTargetNames[index]);
			textures[index] = target ? target->GetTexture() : nullptr;
			denoise = textures[index] != nullptr;
		}
	}

	RaytracedShadowParams params{};
	params.Lights = lights.Lights;
	if (rhi.GetCapabilities().SupportsBindlessResources)
		params.InstanceTable = Engine::RaytracingSceneManager::Get().GetInstanceTableIndex(scene, viewID);
	if (!denoise)
	{
		m_ShadowHistory.Reset();
		return dispatch(L"_RaytracedShadowTracePass", pipeline, &params, sizeof(params), { mask->GetTexture() }, true) ? mask->GetTexture() : nullptr;
	}

	if (lights.Lights != m_ShadowHistoryLights.Lights)
	{
		m_ShadowHistory.Reset();
		m_ShadowHistoryLights = lights;
	}
	const auto frame = m_ShadowHistory.Begin(camera, scene, width, height);

	// 1. 추적. 광원 원판의 표본을 프레임마다 바꾼다.
	params.FrameIndex = frame.FrameIndex;
	params.WritePenumbra = 1u;
	if (!dispatch(L"_RaytracedShadowTracePass", pipeline, &params, sizeof(params), { textures[ShadowTrace], textures[ShadowPenumbra] }, true))
		return nullptr;

	// 2. 시간 누적. 앞 패스가 쓴 텍스처의 번호를 얻을 때 읽기 상태로 바뀐다.
	RaytracedShadowDenoiseParams denoiseParams{};
	denoiseParams.PrevViewProjection = frame.PrevViewProjection;
	denoiseParams.PrevCameraPosition = frame.PrevCameraPosition;
	denoiseParams.HistoryState = !frame.Valid ? 0u : (frame.CameraMoved ? 1u : 2u);
	denoiseParams.Lights = lights.Lights;
	// 픽셀 하나의 월드 크기. 원근 투영은 카메라 거리에 비례하고 직교 투영은 일정하다.
	const Engine::f32 pixelSpread = 2.0f / (glm::max(std::abs(camera.projMatrix[1][1]), 1e-4f) * static_cast<Engine::f32>(glm::max(height, 1u)));
	const bool orthographic = std::abs(camera.projMatrix[3][3] - 1.0f) < 1e-4f;
	denoiseParams.PixelSizeConstant = orthographic ? pixelSpread : 0.0f;
	denoiseParams.PixelSizePerMeter = orthographic ? 0.0f : pixelSpread;
	denoiseParams.InputTexture = rhi.GetBindlessIndex(textures[ShadowTrace]);
	denoiseParams.PenumbraTexture = rhi.GetBindlessIndex(textures[ShadowPenumbra]);
	denoiseParams.HistoryTexture = rhi.GetBindlessIndex(textures[ShadowAccumulated0 + frame.ReadIndex]);
	denoiseParams.PenumbraHistoryTexture = rhi.GetBindlessIndex(textures[ShadowPenumbraHistory0 + frame.ReadIndex]);
	denoiseParams.GeometryTexture = rhi.GetBindlessIndex(textures[ShadowGeometry0 + frame.ReadIndex]);
	for (const Engine::uint32 index : { denoiseParams.InputTexture, denoiseParams.PenumbraTexture, denoiseParams.HistoryTexture,
		denoiseParams.PenumbraHistoryTexture, denoiseParams.GeometryTexture })
	{
		if (index == Engine::RHI::INVALID_BINDLESS_INDEX)
			return nullptr;
	}
	Engine::RHITexture* accumulated = textures[ShadowAccumulated0 + frame.WriteIndex];
	Engine::RHITexture* penumbra = textures[ShadowPenumbraHistory0 + frame.WriteIndex];
	Engine::RHITexture* geometry = textures[ShadowGeometry0 + frame.WriteIndex];
	if (!dispatch(L"_RaytracedShadowTemporalPass", temporalPipeline, &denoiseParams, sizeof(denoiseParams), { accumulated, penumbra, geometry }, false))
		return nullptr;

	// 3. 공간 필터. 결과를 누적에 되먹이지 않아 시간이 지나도 더 번지지 않는다.
	denoiseParams.InputTexture = rhi.GetBindlessIndex(accumulated);
	denoiseParams.PenumbraTexture = rhi.GetBindlessIndex(penumbra);
	denoiseParams.GeometryTexture = rhi.GetBindlessIndex(geometry);
	if (denoiseParams.InputTexture == Engine::RHI::INVALID_BINDLESS_INDEX || denoiseParams.PenumbraTexture == Engine::RHI::INVALID_BINDLESS_INDEX ||
		denoiseParams.GeometryTexture == Engine::RHI::INVALID_BINDLESS_INDEX ||
		!dispatch(L"_RaytracedShadowFilterPass", filterPipeline, &denoiseParams, sizeof(denoiseParams), { mask->GetTexture() }, false))
		return nullptr;

	m_ShadowHistory.Commit();
	return mask->GetTexture();
}
