#include "DeferredSceneRenderer.h"
#include "DeferredSceneInputs.h"
#include "ComponentEnable.h"
#include "ConsoleRegistry.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "PakArchive.h"
#include "RenderTarget.h"
#include "RHI.h"
#if defined(_WIN32)
#include "DirectX12RHI.h"
#endif
#include "Shader.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderTargetManager.h"
#include "Scene.h"
#include "CloudResources.h"
#include "IBLManager.h"
#include "RenderDomainHooks.h"
#include "UnifiedWaterPipeline.h"
#include "DeferredProfileShaders.h"
#include "Light.h"
#include "LightComponent.h"
#include "LightManager.h"
#include "RaytracingSceneManager.h"
#include "RenderPass.h"
#include "RenderPassManager.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "SceneEnvironment.h"
#include "SceneManager.h"
#include "SkyAtmosphereComponent.h"
#include "Texture.h"
#include "TimeManager.h"
#include "BuoyancyComponent.h"
#include "FlagComponent.h"
#include "OceanWavesComponent.h"
#include "ParticleFluidVolumeComponent.h"
#include "RigidBodyComponent.h"
#include "WorldTransformComponent.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace Engine::DeferredSceneInputs
{
	uint32 CollectWaterWakeSources(const Engine::Scene* scene, const vec3& cameraPosition, std::array<vec4, WaterWakeSourceVectors * MaxWaterWakeSources>& out,
		std::array<uint64, MaxWaterWakeSources>* outIds, bool includeWaterfallFallback)
	{
		if (!scene)
			return 0u;
		struct Source { uint64 Id; f32 Distance; vec4 Shape; vec4 Motion; vec4 Hull; };
		std::vector<Source> sources;
		const auto& registry = scene->GetRegistry();
		for (auto [entity, buoyancy, body, transform] :
			registry.view<const BuoyancyComponent, const RigidBodyComponent, const WorldTransformComponent>().each())
		{
			if (buoyancy.SubmergedRatio <= 0.0f || !Engine::IsComponentEnabled(registry, entity, buoyancy))
				continue;
			const vec3 position(transform.worldMatrix[3]);
			const f32 scale = (std::max)(glm::length(vec3(transform.worldMatrix[0])), glm::length(vec3(transform.worldMatrix[2])));
			// shortcut: 회전과 관계없이 폰툰 상자 XZ 대각선 절반을 반지름으로 본다, 길쭉한 배의 항적 폭이 어색하면 진행 방향 폭을 쓴다.
			const f32 radius = (std::max)(glm::length(vec2(buoyancy.PontoonHalfExtents.x, buoyancy.PontoonHalfExtents.z)) * scale, 0.1f);
			const f32 submerged = std::clamp(buoyancy.SubmergedRatio, 0.0f, 1.0f);
			// 흘수 = 폰툰 높이 × 평형 잠김 비율(질량 / (밀도 × 부피), 아르키메데스). 순간 잠김 비율을 쓰면 파도에 실려 오르내리는
			// 물체의 흘수가 0.8 m ↔ 0으로 펌프질해, 풀린 구덩이가 가운데로 모여 수 m 물기둥으로 솟았다(BL_Water 2026-12-16).
			// 순간 비율은 물에 닿았는지만 본다. 평형 비율이 1에 가까우면(가라앉는 물체) 수면을 누르지 않는 것으로 본다.
			// shortcut: 완전히 잠긴 채 수면 가까이 움직이는 물체는 항적 높이장을 만들지 않는다, 잠수 물체 항적이 필요하면 깊이 감쇠 원천으로 바꾼다.
			const f32 equilibrium = body.Mass / (buoyancy.FluidDensity * buoyancy.BodyVolume);
			const f32 displaced = std::isfinite(equilibrium) ? std::clamp(equilibrium, 0.0f, 1.0f) : submerged;
			const f32 draft = 2.0f * buoyancy.PontoonHalfExtents.y * glm::length(vec3(transform.worldMatrix[1])) * displaced *
				std::clamp((1.0f - displaced) * 5.0f, 0.0f, 1.0f) * std::clamp(submerged * 5.0f, 0.0f, 1.0f);
			// 항적·거품 버퍼는 물 입자의 정지 XZ로 그리므로 원천도 정지 좌표(월드 XZ − 수면 수평 변위)에 두고, 그 좌표의 변화율인
			// 물에 대한 상대 속도로 움직인다. 월드 XZ에 두면 파도 궤도 운동(큰 파도에서 약 1 m)만큼 원천이 흔들려 파를 펌프질했다.
			// 파도에 실려 같이 출렁이는 물체는 정지 좌표에서 멈춰 있어 거품도 높이장 파도도 만들지 않는다. w = 상대 속력.
			const vec2 restPosition = vec2(position.x, position.z) - buoyancy.SurfaceRestOffset;
			const vec2 relativeVelocity = vec2(body.LinearVelocity.x - buoyancy.SurfaceVelocity.x, body.LinearVelocity.z - buoyancy.SurfaceVelocity.z);
			const f32 relativeSpeed = glm::length(relativeVelocity);
			// 선체 발자국(B1): 폰툰 상자를 수평면에 눕힌 타원. 로컬 X축의 수평 방향과 두 축 반길이(스케일 포함).
			// shortcut: 기울기(롤·피치)를 무시하고 상자를 타원으로 본다, 배 모양 수선면이 필요하면 메시 단면을 쓴다.
			const vec2 axisX(transform.worldMatrix[0].x, transform.worldMatrix[0].z);
			const vec2 axisZ(transform.worldMatrix[2].x, transform.worldMatrix[2].z);
			const f32 axisLength = glm::length(axisX);
			const vec4 hull = axisLength > 1.0e-4f
				? vec4(axisX / axisLength, (std::max)(buoyancy.PontoonHalfExtents.x * axisLength, 0.1f), (std::max)(buoyancy.PontoonHalfExtents.z * glm::length(axisZ), 0.1f))
				: vec4(1.0f, 0.0f, radius, radius);
			sources.push_back({ static_cast<uint64>(entity), glm::distance(position, cameraPosition), vec4(restPosition, radius, submerged),
				vec4(relativeVelocity, draft, relativeSpeed), hull });
		}
		// Phase Q1: GPU 실제 수면 접촉점 스플랫(pbfWaterImpactCS)이 아직 준비되지 않았을 때만 CPU 포물선 착수 예측으로 폴백
		if (includeWaterfallFallback)
		{
		struct FluidPlungeCacheEntry
		{
			uint64 EntityId = 0u;
			vec3 EmitWorld{ 0.0f };
			vec3 VelWorld{ 0.0f };
			vec3 WindAccel{ 0.0f };
			vec3 ImpactWorld{ 0.0f };
			f32 ImpactSpeedY = 0.0f;
			bool HitWater = false;
			bool TerrainCollision = false;
			double LastQueryTime = -100.0;
		};
		static std::vector<FluidPlungeCacheEntry> s_FluidPlungeCache;
		const double wakeTime = Engine::TimeManager::IsCreated() ? Engine::TimeManager::Get().GetTotalTime() : 0.0;
		const vec4 sceneWind = Engine::ReadSceneWindMotion(Engine::FindSceneWind(registry));
		const f32 windSpeed = std::isfinite(sceneWind.z) ? (std::max)(sceneWind.z, 0.0f) : 0.0f;
		const f32 windStrength = std::isfinite(sceneWind.w) ? (std::max)(sceneWind.w, 0.0f) : 0.0f;
		const vec3 sceneWorldWind(
			std::isfinite(sceneWind.x) ? sceneWind.x * windSpeed * windStrength : 0.0f,
			0.0f,
			std::isfinite(sceneWind.y) ? sceneWind.y * windSpeed * windStrength : 0.0f);
		for (auto [entity, fluid, transform] :
			registry.view<const Engine::ParticleFluidVolumeComponent, const Engine::WorldTransformComponent>().each())
		{
			if (!Engine::IsComponentEnabled(registry, entity, fluid) || fluid.EmissionRate <= 0.0f)
				continue;
			if (const auto* flags = registry.try_get<Engine::FlagComponent>(entity);
				flags && (!flags->IsActiveInHierarchy() || Engine::HasFlag(flags->effectiveFlags, Engine::EEntityFlag::Dead)))
				continue;

			const vec3 emitWorld = vec3(transform.worldMatrix * vec4(fluid.EmitterOffset, 1.0f));
			const vec3 velWorld = glm::mat3(transform.worldMatrix) * fluid.InitialVelocity;
			const vec3 windAccel = fluid.UseSceneWind ? sceneWorldWind : vec3(0.0f);
			// BuildPbfSimParams와 완전히 동일한 중력 + 씬 바람 가속도로 실제 PBF 물줄기 착수 좌표와 일치시킴
			const vec3 accelWorld = vec3(0.0f, -9.81f, 0.0f) + windAccel;

			const uint64 eid = static_cast<uint64>(entity);
			FluidPlungeCacheEntry* cacheEntry = nullptr;
			for (auto& entry : s_FluidPlungeCache)
			{
				if (entry.EntityId == eid)
				{
					cacheEntry = &entry;
					break;
				}
			}
			const bool needsRequery = !cacheEntry ||
				glm::length(emitWorld - cacheEntry->EmitWorld) > 0.1f ||
				glm::length(velWorld - cacheEntry->VelWorld) > 0.1f ||
				glm::length(windAccel - cacheEntry->WindAccel) > 0.1f ||
				cacheEntry->TerrainCollision != fluid.EnableTerrainCollision ||
				(wakeTime - cacheEntry->LastQueryTime) > 1.5 ||
				(wakeTime < cacheEntry->LastQueryTime);

			bool hitWater = cacheEntry ? cacheEntry->HitWater : false;
			vec3 impactWorld = cacheEntry ? cacheEntry->ImpactWorld : emitWorld;
			f32 impactSpeedY = cacheEntry ? cacheEntry->ImpactSpeedY : std::abs(velWorld.y);

			if (needsRequery)
			{
				// 에미터에서 중력+바람 포물선 궤적을 따라 호수 수면(WaterQuery::SampleAt)과 만나는 정확한 착수 지점 탐색
				const auto impact = Engine::PredictWaterfallImpact(registry, Engine::RenderDomainHooks::GetTerrainWaterHooks(),
				    emitWorld, velWorld, accelWorld, fluid.EnableTerrainCollision);
				hitWater = impact.HitWater;
				impactWorld = impact.World;
				impactSpeedY = impact.ImpactSpeed;
				if (!cacheEntry)
				{
					if (s_FluidPlungeCache.size() >= 64u)
						s_FluidPlungeCache.clear();
					s_FluidPlungeCache.push_back({});
					cacheEntry = &s_FluidPlungeCache.back();
				}
				cacheEntry->EntityId = eid;
				cacheEntry->EmitWorld = emitWorld;
				cacheEntry->VelWorld = velWorld;
				cacheEntry->WindAccel = windAccel;
				cacheEntry->ImpactWorld = impactWorld;
				cacheEntry->ImpactSpeedY = impactSpeedY;
				cacheEntry->HitWater = hitWater;
				cacheEntry->TerrainCollision = fluid.EnableTerrainCollision;
				cacheEntry->LastQueryTime = wakeTime;
			}
			if (!hitWater)
				continue;

			// 둥근 원이 아니라 실제 폭포 에미터의 가로/세로 축과 반길이(EmitterHalfExtents.x, z)를 그대로 타원 발자국에 반영
			const vec2 axisX(transform.worldMatrix[0].x, transform.worldMatrix[0].z);
			const vec2 axisZ(transform.worldMatrix[2].x, transform.worldMatrix[2].z);
			const f32 lenX = glm::length(axisX);
			const f32 lenZ = glm::length(axisZ);
			const vec2 dirX = (lenX > 1.0e-4f) ? (axisX / lenX) : vec2(1.0f, 0.0f);
			const f32 halfA = std::clamp(fluid.EmitterHalfExtents.x * (std::max)(lenX, 0.1f) * 1.05f + 0.40f, 0.55f, 4.5f);
			const f32 halfB = std::clamp(fluid.EmitterHalfExtents.z * (std::max)(lenZ, 0.1f) * 1.15f + 0.45f, 0.55f, 3.0f);
			const f32 plungeRadius = (std::max)(halfA, halfB);
			const f32 rateFactor = std::clamp(fluid.EmissionRate / 1200.0f, 0.35f, 1.5f);
			const f32 speedFactor = std::clamp(impactSpeedY / 6.0f, 0.45f, 1.6f);
			// Tessendorf iWave(waterWakeCS)가 착수 지점에서 분산 동심원 파동을 지속 방출하도록 흘수를 저주파 맥동
			const f32 phase = static_cast<f32>(entt::to_integral(entity) % 17u) * 0.73f;
			const f32 pulse = 0.68f + 0.24f * std::sin(static_cast<f32>(wakeTime) * 3.1f + phase)
				+ 0.12f * std::cos(static_cast<f32>(wakeTime) * 5.3f + phase * 1.7f);
			const f32 draft = std::clamp(0.15f * rateFactor * speedFactor, 0.08f, 0.28f) * pulse;
			const f32 foamStrength = std::clamp(0.48f + 0.72f * rateFactor * speedFactor, 0.55f, 1.55f);

			// motion.xy = (0, 0), motion.w = foamStrength로 전달해 waterFoamHistoryCS가 폭포 타원 착수 풀 거품으로 인식
			const vec2 impactXZ(impactWorld.x, impactWorld.z);
			const vec4 shape(impactXZ, plungeRadius, 1.0f);
			const vec4 motion(0.0f, 0.0f, draft, foamStrength);
			const vec4 hull(dirX.x, dirX.y, halfA, halfB);
			sources.push_back({ static_cast<uint64>(entity) | (1ull << 62), glm::distance(impactWorld, cameraPosition), shape, motion, hull });
		}
		}
		// 원천이 많으면 카메라에서 가까운 것만 쓴다.
		const std::size_t count = (std::min)(sources.size(), static_cast<std::size_t>(MaxWaterWakeSources));
		std::partial_sort(sources.begin(), sources.begin() + count, sources.end(),
			[](const Source& a, const Source& b) { return a.Distance < b.Distance; });
		for (std::size_t i = 0; i < count; ++i)
		{
			out[i * WaterWakeSourceVectors] = sources[i].Shape;
			out[i * WaterWakeSourceVectors + 1] = sources[i].Motion;
			out[i * WaterWakeSourceVectors + 2] = sources[i].Hull;
			if (outIds)
				(*outIds)[i] = sources[i].Id;
		}
		return static_cast<uint32>(count);
	}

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
		const auto spectrum = Engine::WaterSurface::ResolveOceanSpectrum(scene ? &scene->GetRegistry() : nullptr);
		data.OceanWaveCount = spectrum.Count;
		for (uint32 i = 0; i < spectrum.Count; ++i)
		{
			const auto& wave = spectrum.Waves[i];
			data.OceanWaveShape[i] = vec4(wave.DirX, wave.DirZ, wave.Wavelength, wave.Amplitude);
			data.OceanWaveMotion[i] = vec4(wave.Steepness, wave.Phase, 0.0f, 0.0f);
		}
		data.OceanRipple = vec4(spectrum.WindDirection, spectrum.RippleSlopeVariance, spectrum.RippleTileSize);
		data.OceanUnresolvedSlopeVariance = spectrum.UnresolvedSlopeVariance;
		// SkyView LUT 값에 곱하는 배율. atmosphereSkyRadiance.hlsli EvaluateAtmosphereSky와 같은 기본값·식이다. w는 LUT를 묶을 때 켠다.
		const vec3 lutSun = glm::length(skyData.SunDirection) > 0.001f ? glm::normalize(skyData.SunDirection) : glm::normalize(vec3(0.4f, 0.7f, -0.5f));
		const vec3 lutSunColor = glm::length(skyData.SunColor) > 0.001f ? skyData.SunColor : vec3(1.0f, 0.95f, 0.85f);
		const f32 lutScale = (skyData.SunIntensity > 0.001f ? skyData.SunIntensity : 2.5f) * (skyData.SkyIntensity > 0.001f ? skyData.SkyIntensity : 1.0f) *
			(skyData.SkyRadianceScale > 0.001f ? skyData.SkyRadianceScale : 3.0f);
		data.SkyViewSun = vec4(lutSun, 0.0f);
		data.SkyViewRadiance = vec4(lutSunColor * lutScale, glm::length(camera.cameraPosition + vec3(0.0f, 6360000.0f, 0.0f)));
		const auto* lightingRhi = Engine::Renderer::Get().GetRHI();
		if (scene && camera.projMatrix[3][3] == 0.0f && lightingRhi && lightingRhi->GetCapabilities().SupportsAdvancedDeferredPasses)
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

		// 수면에 반사·산란될 동적 포인트 라이트(발광 추, 케미라이트, 부두 랜턴 등) 수집
		if (scene)
		{
			struct WaterPointCandidate
			{
				f32 Score = 0.0f;
				vec4 PosRange{ 0.0f };
				vec4 ColorIntensity{ 0.0f };
			};
			std::vector<WaterPointCandidate> candidates;
			const auto& reg = scene->GetRegistry();
			auto ptView = reg.view<const Engine::LightComponent, const Engine::WorldTransformComponent, const Engine::FlagComponent>();
			for (auto [entity, lt, wt, flag] : ptView.each())
			{
				if (lt.LightType != Engine::ELightType::Point) continue;
				if (!Engine::IsComponentEnabled(reg, entity, lt)) continue;
				if (!flag.IsActiveInHierarchy() || Engine::HasFlag(flag.effectiveFlags, Engine::EEntityFlag::Dead)) continue;
				if (!std::isfinite(lt.Intensity) || lt.Intensity <= 0.001f || !std::isfinite(lt.Range) || lt.Range <= 0.05f) continue;

				const vec3 pos = vec3(wt.worldMatrix[3]);
				const f32 dist = glm::distance(pos, camera.cameraPosition);
				if (dist > lt.Range + 220.0f) continue;
				candidates.push_back({
					dist / (std::max)(lt.Intensity, 0.25f),
					vec4(pos, lt.Range),
					vec4(glm::max(lt.Color, vec3(0.0f)), lt.Intensity)
				});
			}
			const std::size_t ptCount = (std::min)(candidates.size(), static_cast<std::size_t>(MaxWaterPointLights));
			if (ptCount > 0)
			{
				std::partial_sort(candidates.begin(), candidates.begin() + ptCount, candidates.end(),
					[](const WaterPointCandidate& a, const WaterPointCandidate& b) { return a.Score < b.Score; });
				data.PointLightCount = static_cast<uint32>(ptCount);
				for (std::size_t i = 0; i < ptCount; ++i)
				{
					data.PointLightPosRange[i] = candidates[i].PosRange;
					data.PointLightColorIntensity[i] = candidates[i].ColorIntensity;
				}
			}
		}
		return data;
	}
}

namespace
{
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

	struct alignas(16) ScreenSpaceReflectionParams
	{
		Engine::mat4 PrevViewProj{ 1.0f };
		Engine::uint32 PrevSceneColorIdx = Engine::RHI::INVALID_BINDLESS_INDEX;
		Engine::uint32 RtReflectionIdx = Engine::RHI::INVALID_BINDLESS_INDEX;
		Engine::uint32 HiZIdx = Engine::RHI::INVALID_BINDLESS_INDEX;
		Engine::uint32 Flags = 0u;
		Engine::vec4 ScreenAndParams{ 0.0f };
	};
	static_assert(sizeof(ScreenSpaceReflectionParams) == 96);

	struct DeferredLightingPassData
	{
		LightShadowData Shadow{};
		VolumetricCloudData Cloud{};
		uint32 CloudShadowLight = INVALID_SHADOW_LIGHT;
		uint32 UseSubsurfaceScattering = 0u; // 1이면 Subsurface 확산광을 _SssDiffuse로 분리한다(화면 공간 산란 패스가 켜질 때만)
		uint32 DebugModeAndFrameSlot = 0u; // Low byte: mode; high byte: RHI frame-resource slot.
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
		Engine::DeferredSceneInputs::AerialPerspectiveData Aerial;
		// Q6-C ReSTIR DI/GI 출력(space4 Bindless, 0xFFFFFFFF이면 비활성)
		uint32 ReSTIRIndirectTex = 0xFFFFFFFFu;
		uint32 ReSTIRDirectTex = 0xFFFFFFFFu;
		f32 ReSTIRGIBlend = 0.0f;
		uint32 ReSTIRDIBlendAndDebug = 0u;
		// Q6-B Virtual Shadow Maps 출력(space4 Bindless, 0xFFFFFFFF이면 비활성)
		uint32 VSMShadowMaskTex = 0xFFFFFFFFu;
		uint32 VSMFlagsAndDebug = 0u;
		// Q6-A Visibility Buffer 디버그/리졸브 출력(space4 Bindless, 0xFFFFFFFF이면 비활성)
		uint32 VisBufOverlayTex = 0xFFFFFFFFu;
		uint32 VisBufFlagsAndDebug = 0u;
		// Feature (3): 해안선·폭포 바위 수막(U2-4.4..U2-4.6, space4 Bindless ShoreSDF 공유)
		vec4 ShoreSdfDomain{ 0.0f };
		uint32 ShoreSdfTex = 0xFFFFFFFFu;
		f32 WetnessFilmStrength = 0.0f;
		f32 WetnessStreakSpeed = 1.0f;
		f32 WetnessPad = 0.0f;
	};
	static_assert(sizeof(DeferredLightingPassData) == 720 && offsetof(DeferredLightingPassData, Aerial) == 624);
	static_assert(offsetof(DeferredLightingPassData, ReSTIRIndirectTex) == 656 && offsetof(DeferredLightingPassData, ReSTIRDIBlendAndDebug) == 668);
	static_assert(offsetof(DeferredLightingPassData, VSMShadowMaskTex) == 672 && offsetof(DeferredLightingPassData, VSMFlagsAndDebug) == 676);
	static_assert(offsetof(DeferredLightingPassData, VisBufOverlayTex) == 680 && offsetof(DeferredLightingPassData, VisBufFlagsAndDebug) == 684);
	static_assert(offsetof(DeferredLightingPassData, ShoreSdfDomain) == 688 && offsetof(DeferredLightingPassData, ShoreSdfTex) == 704 && offsetof(DeferredLightingPassData, WetnessFilmStrength) == 708);
	static_assert(offsetof(DeferredLightingPassData, ProbeGI) == 560);
	static_assert(offsetof(DeferredLightingPassData, UseAmbientOcclusion) == 544);
	static_assert(offsetof(DeferredLightingPassData, CloudShadowStrength) == 552);
	static_assert(offsetof(DeferredLightingPassData, CloudShadowScale) == 556);
	static_assert(offsetof(DeferredLightingPassData, Shadow) == 0);
	static_assert(offsetof(DeferredLightingPassData, Cloud) == 336);
	static_assert(offsetof(DeferredLightingPassData, CloudShadowLight) == 464);
	static_assert(offsetof(DeferredLightingPassData, DebugModeAndFrameSlot) == 472);
	static_assert(offsetof(DeferredLightingPassData, PlanetRadius) == 476);
	static_assert(offsetof(DeferredLightingPassData, HasIBLMaps) == 480);
	static_assert(offsetof(DeferredLightingPassData, IBLIntensity) == 484);
	static_assert(offsetof(DeferredLightingPassData, UseTiledCulling) == 488);
	static_assert(offsetof(DeferredLightingPassData, ShadowAmbientFloor) == 492);
	static_assert(offsetof(DeferredLightingPassData, SkyZenithColor) == 496);
	static_assert(offsetof(DeferredLightingPassData, SkyIntensity) == 508);
	static_assert(offsetof(DeferredLightingPassData, RaytracedShadowLights) == 512);
	static_assert(offsetof(DeferredLightingPassData, CascadeShadowLight) == 528);

	constexpr Engine::uint32 RaytracedShadowMaskSlot = MAX_MATERIAL_TEXTURE_SLOTS + 14; // t14, space3 (lightingPS)
	constexpr Engine::uint32 RaytracedReflectionSlot = MAX_MATERIAL_TEXTURE_SLOTS + 15; // t15, space3 (lightingPS)
	// lightingPS의 t13. Compute에서는 같은 번호에 TLAS를 묶으므로 그 전에 비운다.
	constexpr Engine::uint32 AmbientOcclusionSlot = MAX_MATERIAL_TEXTURE_SLOTS + 13;
}

namespace
{
    bool WantsDiagnosticLightingWitness()
    {
#if !BAM_SHIPPING
        return Engine::Renderer::IsCreated() &&
            Engine::Renderer::Get().GetRHIType() == Engine::ERHIType::DirectX12 &&
            Engine::ConsoleRegistry::Get().GetBool("r.DX12LightingWitnessPS", false);
#else
        return false;
#endif
    }

    bool WantsDiagnosticDxcLighting()
    {
#if !BAM_SHIPPING
        return Engine::Renderer::IsCreated() &&
            Engine::Renderer::Get().GetRHIType() == Engine::ERHIType::DirectX12 &&
            Engine::ConsoleRegistry::Get().GetBool("r.LightingAltDXC", false);
#else
        return false;
#endif
    }
}

bool Engine::DeferredSceneRenderer::CreateLightingPipeline()
{
	m_LightingShaderGeneration = Engine::GetLightingPixelShaderGeneration();
	auto& manager = Engine::ResourceManager::Get();
	const auto vs = manager.GetResourceHandle<Engine::Shader>(L"FullscreenQuadVS");
	auto ps = Engine::GetLightingPixelShader();
    const bool previousRequest = m_LightingAltDxcRequested;
    const bool previousWitness = m_LightingWitnessRequested;
    m_LightingAltDxcRequested = WantsDiagnosticDxcLighting();
    m_LightingWitnessRequested = WantsDiagnosticLightingWitness();
    if (m_LightingWitnessRequested)
    {
        const std::wstring key = L"LightingPS_Witness_Diagnostic";
        auto witness = manager.GetResourceHandle<Engine::Shader>(key);
        if (!witness.Get())
        {
            ShaderDesc desc{};
            desc.Key = key;
            desc.shaderType = EShaderType::Fragment;
            desc.dxilPath = PlatformPath::ResolveUri(L"Engine://Shader/bin/dxil/lightingWitnessPS.cso").wstring();
            desc.Path = desc.dxilPath;
            if (PakMountManager::Get().ExistsOrOnDisk(desc.Path))
                witness = manager.LoadResource<Shader>(&desc);
        }
        if (!witness.Get() || !witness->GetRHIShader())
        {
            ENGINE_LOG_ERROR("Lighting witness shader unavailable; diagnostic was not activated.");
            return false;
        }
        ps = witness;
    }
    else if (m_LightingAltDxcRequested)
    {
        // Do not replace a project-specific lighting shader with the engine diagnostic.
        if (ps.Get() && ps->GetKey() == L"LightingPS")
        {
            const std::wstring key = L"LightingPS_DXC_Diagnostic";
            auto alternate = manager.GetResourceHandle<Engine::Shader>(key);
            if (!alternate.Get())
            {
                ShaderDesc desc{};
                desc.Key = key;
                desc.shaderType = EShaderType::Fragment;
                desc.dxilPath = PlatformPath::ResolveUri(L"Engine://Shader/bin/dxil/lightingPS_dxc_diagnostic.cso").wstring();
                desc.Path = desc.dxilPath;
                if (PakMountManager::Get().ExistsOrOnDisk(desc.Path))
                    alternate = manager.LoadResource<Shader>(&desc);
            }
            if (alternate.Get() && alternate->GetRHIShader())
                ps = alternate;
        }
        if (!ps.Get() || ps->GetKey() != L"LightingPS_DXC_Diagnostic")
            ENGINE_LOG_ERROR("DXC lighting diagnostic unavailable; using normal lighting shader.");
    }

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
    const bool success = m_LightingPipeline && m_LightingPipeline->GetNativeHandle();
    if (m_LightingWitnessRequested || previousWitness)
    {
        if (success)
            ENGINE_LOG_INFO("Lighting witness diagnostic: active={}", m_LightingWitnessRequested ? "witness" : "normal");
        else
            ENGINE_LOG_ERROR("Lighting witness diagnostic pipeline creation failed.");
    }
    if (!m_LightingWitnessRequested && (m_LightingAltDxcRequested || previousRequest))
    {
        if (success)
            ENGINE_LOG_INFO("Lighting compiler diagnostic: active={}", ps->GetKey() == L"LightingPS_DXC_Diagnostic" ? "DXC" : "normal");
        else
            ENGINE_LOG_ERROR("Lighting compiler diagnostic pipeline creation failed.");
    }
	return success;
}

void Engine::DeferredSceneRenderer::SubmitLightingPass(const CameraBuffer& cameraBuffer, const CameraBuffer& sceneCamera, Scene* targetScene,
	const SkyAtmosphereData& skyData, const SceneEnvironment& environment, const DeferredScenePassBindings& passes,
	bool useRaytracedShadow, bool useRaytracedReflection, EAmbientOcclusionMode ambientOcclusion, const vec2& previousJitterNDC,
	bool useProbeGI, RHITexture* transmittanceLut, RHITexture* multipleScatteringLut)
{
	using namespace Engine::DeferredSceneInputs;
	// 프로젝트 조명 셰이더가 실행 중에 새로 생겼으면 재시작 없이 PS를 다시 고른다. 실패하면 이전 파이프라인을 유지한다.
	if (m_LightingShaderGeneration != Engine::GetLightingPixelShaderGeneration() ||
        m_LightingAltDxcRequested != WantsDiagnosticDxcLighting() ||
        m_LightingWitnessRequested != WantsDiagnosticLightingWitness())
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
	const f32 shadowAmbientFloor = sky ? (sky->UsePhysicalUnits ? 0.0f : sky->ShadowAmbientFloor) : 0.15f;
	for (auto* texture : { irradiance.Get(), prefiltered.Get(), brdfLut.Get() })
		if (texture) static_cast<void>(texture->EnsureResident());

	const auto getCube = [](Texture* texture) -> RHITexture*
		{
			return texture && texture->GetRHITexture() && texture->GetRHITexture()->GetDimension() == ETextureDimension::TextureCube
				? texture->GetRHITexture() : nullptr;
		};
	auto* manualIrradiance = getCube(irradiance.Get());
	auto* manualPrefiltered = getCube(prefiltered.Get());
	const bool hasManualIbl = manualIrradiance || manualPrefiltered;
	const bool needsStaticConvolve = hasManualIbl && (!manualIrradiance || !manualPrefiltered || manualIrradiance == manualPrefiltered);
	RHIPipeline* skyCapture = nullptr;
	RHIPipeline* skyFilter = nullptr;
	const f32 skyIblThreshold = sky ? sky->DynamicIBLUpdateThresholdDeg : 1.0f;
	auto* submitRhi = Renderer::Get().GetRHI();
	const bool supportsComputeStorage = submitRhi && submitRhi->GetCapabilities().SupportsCompute && submitRhi->GetCapabilities().SupportsStorageTextures;
	if ((needsStaticConvolve || (!hasManualIbl && sky && sky->EnableDynamicSkyIBL)) &&
		passes.AcceptSceneMeshes && supportsComputeStorage)
	{
		if (!hasManualIbl)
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
		sceneCamera.projMatrix[3][3] == 0.0f && supportsComputeStorage)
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

	// 거품 지속성 버퍼(R5c-1): 파도 표나 항적 원천이 있고 물 패스가 켜졌을 때만 갱신한다.
	// 항적(R5c-3)만 있어도 갱신한다(파도 없는 호수의 배).
	std::array<vec4, WaterWakeSourceVectors * MaxWaterWakeSources> wakeSources{};
	std::array<uint64, MaxWaterWakeSources> wakeSourceIds{};
	const bool hasGpuWaterImpact = m_ParticleFluidActive && m_ParticleFluidManager.HasWaterImpact();
	const uint32 wakeSourceCount = passes.AcceptSceneMeshes
		? CollectWaterWakeSources(targetScene, sceneCamera.cameraPosition, wakeSources, &wakeSourceIds, !hasGpuWaterImpact)
		: 0u;
	RHIPipeline* waterFoamPipeline = nullptr;
	if ((waterData.OceanWaveCount > 0u || wakeSourceCount > 0u || hasGpuWaterImpact) && passes.AcceptSceneMeshes)
	{
		const auto* waterPass = RenderPassManager::Get().GetRenderPassByID(passes.ForwardTransparent);
		if (waterPass && waterPass->IsEnabled())
			waterFoamPipeline = GetRaytracingPipeline(L"Resources/Shader/WaterFoamHistoryCS", L"waterFoamHistoryCS.cso", m_WaterFoamShaderMissing);
	}
	// 물체 항적 높이장(B1): 물 패스가 켜졌으면 준비만 하고, 돌릴지는 렌더 명령이 원천·남은 파로 정한다(UpdateWaterWake).
	RHIPipeline* waterWakePipeline = nullptr;
	bool waterPassEnabled = false;
	if (passes.AcceptSceneMeshes)
	{
		const auto* waterPass = RenderPassManager::Get().GetRenderPassByID(passes.ForwardTransparent);
		if (waterPass && waterPass->IsEnabled())
		{
			waterPassEnabled = true;
			waterWakePipeline = GetRaytracingPipeline(L"Resources/Shader/WaterWakeCS", L"waterWakeCS.cso", m_WaterWakeShaderMissing);
		}
	}
	// U3-1/U3-3: OceanFFT · ShallowWater2D GPU 리소스 생성 및 초기 텍스처 업로드는 렌더 패스 밖(Submit 단계)에서 수행한다.
	const bool canWaterBindlessCompute = passes.AcceptSceneMeshes && waterPassEnabled &&
		submitRhi && submitRhi->GetCapabilities().SupportsCompute && submitRhi->GetCapabilities().SupportsBindlessResources;
	bool oceanFftActive = false;
	bool oceanFftReady = false;
	f32 oceanFftPatchSize = 90.0f;
	f32 oceanFftRequestedBlend = 0.0f;
	if (canWaterBindlessCompute && waterData.OceanWaveCount > 0u && sceneCamera.environmentPadding[1] > 0.001f &&
		ConsoleRegistry::Get().GetBool("r.Water.OceanFFT", true))
	{
		oceanFftRequestedBlend = std::clamp(ConsoleRegistry::Get().GetFloat("r.Water.OceanFFTBlend", 0.65f), 0.0f, 1.0f);
		if (oceanFftRequestedBlend > 0.001f)
		{
			oceanFftActive = true;
			f32 oceanFftWindSpeed = 10.0f;
			f32 oceanFftChoppiness = 0.6f;
			if (targetScene)
			{
				const auto& reg = targetScene->GetRegistry();
				for (auto [entity, waves] : reg.view<const OceanWavesComponent>().each())
				{
					if (!IsComponentEnabled(reg, entity, waves))
						continue;
					oceanFftWindSpeed = std::clamp(waves.WindSpeed, 0.5f, 30.0f);
					oceanFftChoppiness = std::clamp(waves.Choppiness, 0.0f, 1.8f);
					break;
				}
			}
			const uint32 reqRes = OceanFFTSolver::SanitizePowerOfTwoResolution(
				static_cast<uint32>(std::clamp(ConsoleRegistry::Get().GetInt("r.Water.OceanFFTResolution", 128), 64, 256)));
			const vec2 windDir = glm::length(vec2(waterData.OceanRipple)) > 1.0e-4f
				? glm::normalize(vec2(waterData.OceanRipple)) : vec2(0.8f, 0.6f);
			const bool configChanged = !m_OceanFftSolver.IsInitialized() ||
				m_OceanFftResolution != reqRes ||
				std::abs(m_OceanFftPatchSize - oceanFftPatchSize) > 0.1f ||
				std::abs(m_OceanFftWindSpeed - oceanFftWindSpeed) > 0.05f ||
				std::abs(m_OceanFftChoppiness - oceanFftChoppiness) > 0.02f ||
				glm::length(m_OceanFftWindDir - windDir) > 0.02f;
			if (configChanged || !m_OceanFftSolver.IsGpuReady())
			{
				Renderer::Get().FlushRenderThread();
				if (configChanged)
				{
					OceanFFTConfig fftCfg{};
					fftCfg.GridResolution = reqRes;
					fftCfg.PatchSizeMeters = oceanFftPatchSize;
					fftCfg.WindSpeed = oceanFftWindSpeed;
					fftCfg.WindDirection = windDir;
					fftCfg.Choppiness = std::clamp(oceanFftChoppiness * 1.45f, 0.25f, 1.8f);
					fftCfg.AmplitudeScale = 0.45f;
					m_OceanFftSolver.Initialize(fftCfg, /*runInitialCpuStep=*/false);
					m_OceanFftResolution = reqRes;
					m_OceanFftPatchSize = oceanFftPatchSize;
					m_OceanFftWindSpeed = oceanFftWindSpeed;
					m_OceanFftChoppiness = oceanFftChoppiness;
					m_OceanFftWindDir = windDir;
				}
				oceanFftReady = m_OceanFftSolver.PrepareGpuResources(submitRhi);
			}
			else
				oceanFftReady = true;
		}
	}
	if (!oceanFftActive && m_OceanFftSolver.GetDisplacementTexture() != nullptr)
	{
		Renderer::Get().FlushRenderThread();
		m_OceanFftSolver.Shutdown();
		m_OceanFftWindSpeed = -1.0f;
		m_OceanFftChoppiness = -1.0f;
		m_OceanFftPatchSize = -1.0f;
		m_OceanFftResolution = 0u;
	}
	// U3-3: 활성 ShallowWater2D 도메인 조회 및 GPU 리소스 준비(RenderDomainHooks로 LAY-01 계층 경계 유지)
	RenderShallowWaterDomain activeSweDomain{};
	bool sweActive = false;
	bool sweReady = false;
	if (canWaterBindlessCompute && targetScene && ConsoleRegistry::Get().GetBool("r.Water.ShallowWater2D", true))
	{
		const auto& waterHooks = RenderDomainHooks::GetTerrainWaterHooks();
		if (waterHooks.FindActiveShallowWaterDomain &&
			waterHooks.FindActiveShallowWaterDomain(targetScene->GetRegistry(), sceneCamera.cameraPosition, activeSweDomain))
		{
			sweActive = true;
			const bool domainChanged = !m_ShallowWaterSolver.IsInitialized() ||
				m_SweCachedGridSize != activeSweDomain.GridSize ||
				glm::length(m_SweCachedOrigin - activeSweDomain.OriginXZ) > 0.05f ||
				glm::length(m_SweCachedExtent - activeSweDomain.ExtentXZ) > 0.05f;
			if (domainChanged || !m_ShallowWaterSolver.IsGpuReady())
			{
				Renderer::Get().FlushRenderThread();
				if (domainChanged)
				{
					ShallowWater2DConfig sweCfg{};
					sweCfg.GridWidth = activeSweDomain.GridSize;
					sweCfg.GridHeight = activeSweDomain.GridSize;
					sweCfg.WorldOriginXZ = activeSweDomain.OriginXZ;
					sweCfg.WorldExtentXZ = activeSweDomain.ExtentXZ;
					sweCfg.RestWaterHeight = activeSweDomain.RestWaterY;
					sweCfg.BaseDepth = activeSweDomain.BaseDepth;
					m_ShallowWaterSolver.Initialize(sweCfg);
					// 지형 해안선/섬 경계를 GPU SWE 장애물 마스크에 반영해 반사파가 마른 지형을 뚫지 않도록 한다.
					if (waterHooks.SampleTerrainHeightWorld)
					{
						const auto& reg = targetScene->GetRegistry();
						const uint32 gridW = sweCfg.GridWidth;
						const uint32 gridH = sweCfg.GridHeight;
						const f32 cellX = m_ShallowWaterSolver.GetCellSizeX();
						const f32 cellZ = m_ShallowWaterSolver.GetCellSizeZ();
						std::vector<f32> terrainSamples(static_cast<std::size_t>(gridW) * gridH, 0.0f);
						std::vector<uint8> hasTerrainSample(terrainSamples.size(), 0u);
						f32 minTerrainY = (std::numeric_limits<f32>::max)();
						bool anyTerrain = false;
						for (uint32 gz = 0u; gz < gridH; ++gz)
						{
							const f32 wz = sweCfg.WorldOriginXZ.y + (static_cast<f32>(gz) + 0.5f) * cellZ;
							for (uint32 gx = 0u; gx < gridW; ++gx)
							{
								const f32 wx = sweCfg.WorldOriginXZ.x + (static_cast<f32>(gx) + 0.5f) * cellX;
								f32 terrainY = 0.0f;
								if (waterHooks.SampleTerrainHeightWorld(reg, wx, wz, terrainY))
								{
									const std::size_t idx = static_cast<std::size_t>(gz) * gridW + gx;
									terrainSamples[idx] = terrainY;
									hasTerrainSample[idx] = 1u;
									minTerrainY = (std::min)(minTerrainY, terrainY);
									anyTerrain = true;
								}
							}
						}
						if (anyTerrain)
						{
							const f32 shorelineY = (std::max)(sweCfg.RestWaterHeight, minTerrainY + sweCfg.BaseDepth) - 0.02f;
							uint32 dryCount = 0u;
							for (std::size_t idx = 0; idx < terrainSamples.size(); ++idx)
								if (hasTerrainSample[idx] && terrainSamples[idx] >= shorelineY) ++dryCount;
							if (dryCount > 0u && dryCount < terrainSamples.size())
							{
								for (uint32 gz = 0u; gz < gridH; ++gz)
									for (uint32 gx = 0u; gx < gridW; ++gx)
									{
										const std::size_t idx = static_cast<std::size_t>(gz) * gridW + gx;
										if (hasTerrainSample[idx] && terrainSamples[idx] >= shorelineY)
											m_ShallowWaterSolver.SetObstacleCell(gx, gz, true);
									}
							}
						}
					}
					m_SweCachedOrigin = activeSweDomain.OriginXZ;
					m_SweCachedExtent = activeSweDomain.ExtentXZ;
					m_SweCachedGridSize = activeSweDomain.GridSize;
					m_SweLastTime = 0.0;
				}
				sweReady = m_ShallowWaterSolver.PrepareGpuResources(submitRhi);
			}
			else
				sweReady = true;
		}
	}
	if (!sweActive && m_ShallowWaterSolver.GetSurfaceTexture() != nullptr)
	{
		Renderer::Get().FlushRenderThread();
		m_ShallowWaterSolver.Shutdown();
		m_SweCachedOrigin = vec2(0.0f);
		m_SweCachedExtent = vec2(0.0f);
		m_SweCachedGridSize = 0u;
		m_SweLastTime = 0.0;
	}
	// 2D 해안선 SDF(지형 + 수변 바위): 카메라 24m 이동·씬/수위 변경 시에만 1회 계산해 잔물결 반사·유동 우회·iWave 경계에 공유한다.
	bool shoreSdfReady = false;
	if (passes.AcceptSceneMeshes && waterPassEnabled && submitRhi && targetScene && sceneCamera.environmentPadding[1] > 0.001f)
	{
		const vec2 shoreCenter = m_WaterShoreSdf.OriginXZ + vec2(0.5f * WaterShoreSdf::Span);
		const bool shoreDirty = !m_WaterShoreSdf.Valid || !m_WaterShoreSdf.Texture ||
			m_WaterShoreSdf.ScenePtr != targetScene ||
			std::abs(m_WaterShoreSdf.WaterY - sceneCamera.environmentPadding[0]) > 0.15f ||
			glm::length(vec2(sceneCamera.cameraPosition.x, sceneCamera.cameraPosition.z) - shoreCenter) > 24.0f;
		if (shoreDirty)
			Renderer::Get().FlushRenderThread();
		shoreSdfReady = EnsureWaterShoreSdf(*submitRhi, targetScene, sceneCamera.cameraPosition, sceneCamera.environmentPadding[0]);
	}
	// Feature (4): 베이크 2D RG16F 강 유속장 (Submit 단계에서 활성 강이 있을 때만 베이크·업로드, 강이 없으면 0 VRAM / 0 플러시)
	const bool riverFlowEnabled = passes.AcceptSceneMeshes && waterPassEnabled && submitRhi && targetScene &&
		ConsoleRegistry::Get().GetBool("r.Water.RiverFlowField", true);
	const f32 riverFlowStrength = riverFlowEnabled
		? std::clamp(ConsoleRegistry::Get().GetFloat("r.Water.RiverFlowStrength", 1.0f), 0.0f, 4.0f)
		: 0.0f;
	(void)m_RiverFlowField.Update(submitRhi, targetScene, sceneCamera.cameraPosition, riverFlowEnabled,
		[]() { Renderer::Get().FlushRenderThread(); });
	const bool riverFlowReady = riverFlowEnabled && m_RiverFlowField.IsActive() && m_RiverFlowField.GetTexture() != nullptr;
	const vec4 riverFlowDomain = riverFlowReady ? m_RiverFlowField.GetDomain() : vec4(0.0f);
	RHITexture* riverFlowTex = riverFlowReady ? m_RiverFlowField.GetTexture() : nullptr;

	// Feature (3): 해안선·폭포 바위 수막(U2-4.4..U2-4.6) CVar 평가
	const bool wetnessFilmEnabled = passes.AcceptSceneMeshes &&
		ConsoleRegistry::Get().GetBool("r.Water.WetnessFilm", true);
	const f32 wetnessFilmStrength = wetnessFilmEnabled
		? std::clamp(ConsoleRegistry::Get().GetFloat("r.Water.WetnessFilmStrength", 1.0f), 0.0f, 2.0f)
		: 0.0f;

	// Feature (2): 통합 GPU 스플래시 & 8x8 옵티컬 플로우 플립북 준비 (비활성·유휴 시 0 VRAM / 0 디스패치)
	const bool splashEnabled = passes.AcceptSceneMeshes && waterPassEnabled && submitRhi &&
		submitRhi->GetCapabilities().SupportsCompute &&
		ConsoleRegistry::Get().GetBool("r.Water.Splash", true);
	const uint32 splashMaxParticles = static_cast<uint32>(std::clamp(
		ConsoleRegistry::Get().GetInt("r.Water.SplashMaxParticles", static_cast<int32>(WATER_SPLASH_DEFAULT_MAX_PARTICLES)),
		static_cast<int32>(WATER_SPLASH_MIN_PARTICLES), 16384));
	const bool splashConfigChanged = (m_WaterSplashSystem.IsEnabled() != splashEnabled) ||
		(splashEnabled && m_WaterSplashSystem.GetMaxParticles() != splashMaxParticles);
	if (splashConfigChanged)
	{
		if (m_WaterSplashSystem.HasGpuResources())
			Renderer::Get().FlushRenderThread();
		WaterSplashConfig splashCfg{};
		splashCfg.Enabled = splashEnabled;
		splashCfg.MaxParticles = splashMaxParticles;
		m_WaterSplashSystem.Configure(splashCfg);
	}
	const f32 splashWaterY = (sceneCamera.environmentPadding[1] > 0.001f) ? sceneCamera.environmentPadding[0] : 0.0f;
	const bool lastSplashHadWork = m_WaterSplashLastHadWork.load(std::memory_order_acquire);
	const bool hasFrameSplashInput = splashEnabled && (wakeSourceCount > 0u || hasGpuWaterImpact);
	const bool needsSplashFlipbook = splashEnabled && (hasFrameSplashInput || lastSplashHadWork || m_ParticleFluidActive);
	if (needsSplashFlipbook && (!m_WaterSplashSystem.GetSplashAtlasTexture() || !m_WaterSplashSystem.GetSplashFlowMapTexture()))
	{
		Renderer::Get().FlushRenderThread();
		(void)m_WaterSplashSystem.EnsureFlipbookTextures(submitRhi);
	}
	m_WaterSplashActive = splashEnabled && (hasFrameSplashInput || lastSplashHadWork);
	if (!ReSTIRManager::IsGlobalEnabled() && m_ReSTIRManager.HasGpuResources())
	{
		Renderer::Get().FlushRenderThread();
		m_ReSTIRManager.ShutdownGPU();
		m_ReSTIRPrevValid = false;
	}
	RHIPipeline* hizPipeline = nullptr;
	RHIPipeline* foliageTrailPipeline = nullptr;
	RHIPipeline* worldStampPipeline = nullptr;
	if (passes.AcceptSceneMeshes)
	{
		hizPipeline = GetRaytracingPipeline(L"Resources/Shader/hizBuildCS", L"hizBuildCS.cso", m_HiZShaderMissing);
		foliageTrailPipeline = GetRaytracingPipeline(L"Resources/Shader/foliageTrailCS", L"foliageTrailCS.cso", m_FoliageTrailShaderMissing);
		worldStampPipeline = GetRaytracingPipeline(L"Resources/Shader/worldStampCS", L"worldStampCS.cso", m_WorldStampShaderMissing);
	}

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
			iblIntensity, shadowAmbientFloor, skyIblThreshold, skyCapture, skyFilter, skyView, aerialPipeline, waterFoamPipeline, waterWakePipeline,
			oceanFftReady, oceanFftPatchSize, oceanFftRequestedBlend, activeSweDomain, sweReady, shoreSdfReady,
			riverFlowReady, riverFlowDomain, riverFlowTex, riverFlowStrength, wetnessFilmStrength,
			splashEnabled, splashWaterY, hasGpuWaterImpact,
			hizPipeline, foliageTrailPipeline, worldStampPipeline, wakeSources, wakeSourceIds, wakeSourceCount, cloudShadow, atmosphereSun,
			forwardOpaque = passes.ForwardOpaque, cloudTrace, cloudTraceDivisor, cloudTemporal, cloudSunCache, inputs = passes.LightingInputs,
			pointDepth = passes.PointShadowInput, directionalShadowPassID = passes.DirectionalShadow, pointShadowPassID = passes.PointShadow,
			acceptSceneMeshes = passes.AcceptSceneMeshes, viewID = passes.Geometry, useRaytracedShadow, useRaytracedReflection,
			raytracedOverrides = m_RaytracedShadowOverrides, ambientOcclusion, previousJitterNDC, useProbeGI,
			jitterNDC = m_TemporalJitterNDC,
			probeGIVolume = m_ProbeGIVolume, probeGIDebugView = m_ProbeGIDebugView, useSubsurface = m_SubsurfaceActive,
			vsmFrameActive = m_VsmFrameActive, vsmFrameInputs = m_VsmFrameInputs, vsmPoolName = m_VsmPoolTargetName,
			visBufFrameActive = m_VisBufFrameActive, visBufFrameInputs = m_VisBufFrameInputs, visBufTargetName = m_VisBufTargetName](f32, Engine::RenderPass* lightingPass) -> Engine::EResult
		{
			// 실패로 일찍 끝난 프레임에 대기 패스가 지난 프레임의 텍스처 포인터를 쓰지 않도록 먼저 비운다.
			m_WaterView = {};
			const bool hadSsrView = m_SsrPrevViewProjValid;
			m_SsrPrevViewProjValid = false;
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
			DynamicSkyIblMaps staticIbl{};
			auto* manualIrr = getCube(irradiance.Get());
			auto* manualPref = getCube(prefiltered.Get());
			RHITexture* staticSourceCube = (!manualIrr || !manualPref || manualIrr == manualPref)
				? (manualPref ? manualPref : manualIrr) : nullptr;
			if (staticSourceCube && skyFilter)
				staticIbl = IBLManager::Get().GetOrConvolveStaticIbl(*rhi, staticSourceCube, skyFilter, sampler);
			else if (targetScene && skyCapture && skyFilter)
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
			RHITexture* skyViewLut = nullptr; // 물 반사도 IBL이 없으면 화면 하늘과 같은 LUT를 쓴다(아래 물 패스 바인딩).
			if (skyPass && skyPass->IsEnabled())
			{
				// The cloud-free LUT is optional when the separate cloud target was produced this frame.
				auto* lut = skyView && (skyData.Cloud.EnableClouds == 0u || cloudTexture)
					? UpdateAtmosphereViewLut(m_SkyViewLut, false, *rhi, *skyView, *sampler, sceneCamera.cameraPosition,
						skyData, transmittanceLut, multipleScatteringLut) : nullptr;
				skyViewLut = lut;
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
			// U3-1: GPU FFT 오션 스펙트럼·IFFT를 거품 지속성 버퍼보다 먼저 디스패치해 거품 마루가 FFT 파도와 일치하도록 한다.
			uint32 oceanFftDispIdx = Engine::RHI::INVALID_BINDLESS_INDEX;
			uint32 oceanFftNormJacIdx = Engine::RHI::INVALID_BINDLESS_INDEX;
			f32 oceanFftBlend = 0.0f;
			if (oceanFftReady)
			{
				rhi->BeginPassMetrics(sourceNames[4] + L"_OceanFFT");
				const bool fftOk = m_OceanFftSolver.DispatchGPU(rhi, static_cast<f32>(frameTime));
				rhi->EndPassMetrics();
				if (fftOk)
				{
					const uint32 dispIdx = rhi->GetBindlessIndex(m_OceanFftSolver.GetDisplacementTexture());
					const uint32 normIdx = rhi->GetBindlessIndex(m_OceanFftSolver.GetNormalJacobianTexture());
					if (dispIdx != Engine::RHI::INVALID_BINDLESS_INDEX && normIdx != Engine::RHI::INVALID_BINDLESS_INDEX)
					{
						oceanFftDispIdx = dispIdx;
						oceanFftNormJacIdx = normIdx;
						oceanFftBlend = oceanFftRequestedBlend;
					}
				}
			}
			// 거품 지속성 버퍼(R5c-1). FFT·해안선 SDF Bindless 인덱스가 반영된 WaterLightingData로 EvaluateOcean/경계 반사를 평가한다.
			uint32 shoreSdfTexIdx = Engine::RHI::INVALID_BINDLESS_INDEX;
			vec4 shoreSdfDomainParams{ 0.0f };
			RHITexture* shoreSdfTex = nullptr;
			if (shoreSdfReady && m_WaterShoreSdf.Valid && m_WaterShoreSdf.Texture)
			{
				shoreSdfTex = m_WaterShoreSdf.Texture;
				shoreSdfDomainParams = vec4(m_WaterShoreSdf.OriginXZ, WaterShoreSdf::Span, m_WaterShoreSdf.WaterY);
				const uint32 idx = rhi->GetBindlessIndex(shoreSdfTex);
				if (idx != Engine::RHI::INVALID_BINDLESS_INDEX)
					shoreSdfTexIdx = idx;
			}
			const uint32 riverFlowTexIdx = (riverFlowReady && riverFlowTex)
				? m_RiverFlowField.GetBindlessIndex(rhi)
				: Engine::RHI::INVALID_BINDLESS_INDEX;
			WaterLightingData foamWaterData = waterData;
			foamWaterData.OceanFftDispTex = oceanFftDispIdx;
			foamWaterData.OceanFftNormJacTex = oceanFftNormJacIdx;
			foamWaterData.OceanFftPatchSize = oceanFftPatchSize;
			foamWaterData.OceanFftBlend = oceanFftBlend;
			foamWaterData.ShoreSdfDomain = shoreSdfDomainParams;
			foamWaterData.ShoreSdfTex = shoreSdfTexIdx;
			foamWaterData.ShoreSdfCellSize = WaterShoreSdf::CellSize;
			foamWaterData.ShoreReflectStrength = 1.0f;
			foamWaterData.RiverFlowDomain = riverFlowDomain;
			foamWaterData.RiverFlowTex = riverFlowTexIdx;
			foamWaterData.RiverFlowStrength = riverFlowStrength;
			foamWaterData.WetnessFilmStrength = wetnessFilmStrength;
			foamWaterData.WetnessStreakSpeed = 1.0f;
			foamWaterData.WetnessPorosityDarken = 0.56f;
			RHITexture* gpuWaterImpact = m_ParticleFluidManager.GetWaterImpactTexture();
			const vec4 gpuWaterImpactBounds = m_ParticleFluidManager.GetWaterImpactBounds();
			vec4 foamHistoryParams{ 0.0f };
			RHITexture* foamHistory = waterFoamPipeline
				? UpdateWaterFoamHistory(*rhi, *waterFoamPipeline, &foamWaterData, sizeof(foamWaterData), vec2(waterData.OceanRipple),
					sceneCamera.cameraPosition, frameTime, wakeSources.data(), wakeSourceCount, foamHistoryParams, gpuWaterImpact, gpuWaterImpactBounds)
				: nullptr;
			if (!foamHistory)
				m_WaterFoam.Valid = false;
			vec4 wakeHeightParams{ 0.0f };
			RHITexture* wakeHeight = waterWakePipeline
				? UpdateWaterWake(*rhi, *waterWakePipeline, sceneCamera.cameraPosition, frameTime, wakeSources.data(), wakeSourceCount, wakeHeightParams, wakeSourceIds.data(),
					gpuWaterImpact, gpuWaterImpactBounds, shoreSdfTex, shoreSdfDomainParams, riverFlowTex, riverFlowDomain, riverFlowStrength)
				: nullptr;
			if (!wakeHeight)
				m_WaterWake.Valid = false;
			// Feature (2): 통합 GPU 스플래시 Compute 시뮬레이션 및 U2-3 낙하 충격파(SWE) 피드백
			std::vector<WaterSplashEvent> splashReturnImpulses;
			if (splashEnabled && (wakeSourceCount > 0u || hasGpuWaterImpact || m_WaterSplashSystem.HasActiveWork()))
			{
				const f32 splashDt = (m_WaterSplashLastTime > 0.0 && frameTime > m_WaterSplashLastTime)
					? static_cast<f32>(std::clamp(frameTime - m_WaterSplashLastTime, 1.0 / 240.0, 1.0 / 20.0))
					: (1.0f / 60.0f);
				m_WaterSplashLastTime = frameTime;
				m_WaterSplashSystem.ClearFrameEmitters();
				if (wakeSourceCount > 0u)
					(void)m_WaterSplashSystem.CollectFromWakeSources(wakeSources, wakeSourceCount, splashWaterY);
				if (hasGpuWaterImpact && gpuWaterImpactBounds.z > 0.0f)
				{
					const f32 impactSpan = 1.0f / gpuWaterImpactBounds.z;
					const vec3 impactCenter(
						gpuWaterImpactBounds.x + 0.5f * impactSpan,
						splashWaterY,
						gpuWaterImpactBounds.y + 0.5f * impactSpan);
					m_WaterSplashSystem.PushWaterfallImpact(impactCenter, std::clamp(impactSpan * 0.12f, 0.8f, 3.0f), 6.0f, splashWaterY, 0.85f);
				}
				const vec4 windMot = sceneCamBuf.foliageWind.directionSpeedStrength;
				const vec3 worldWind(windMot.x * windMot.z * windMot.w, 0.0f, windMot.y * windMot.z * windMot.w);
				rhi->BeginPassMetrics(sourceNames[4] + L"_WaterSplashSim");
				(void)m_WaterSplashSystem.Simulate(rhi, splashDt, static_cast<f32>(frameTime), worldWind);
				rhi->EndPassMetrics();
				(void)m_WaterSplashSystem.CollectReturnImpulses(splashDt, splashReturnImpulses);
				m_WaterSplashLastHadWork.store(m_WaterSplashSystem.HasActiveWork(), std::memory_order_release);
			}
			else
			{
				m_WaterSplashLastHadWork.store(false, std::memory_order_release);
			}
			// U3-3: 로컬 2D 천수 방정식(SWE) Compute 디스패치 (활성 ShallowWater 수체가 있을 때만 실행)
			uint32 sweSurfaceIdx = Engine::RHI::INVALID_BINDLESS_INDEX;
			vec4 sweDomainParams{ 0.0f };
			f32 sweCellSize = 0.5f;
			f32 sweRestY = 0.0f;
			if (sweReady)
			{
				const f32 sweDt = (m_SweLastTime > 0.0 && frameTime > m_SweLastTime)
					? static_cast<f32>(std::clamp(frameTime - m_SweLastTime, 1.0 / 240.0, 1.0 / 30.0))
					: (1.0f / 60.0f);
				m_SweLastTime = frameTime;

				const vec2 sweMaxXZ = activeSweDomain.OriginXZ + activeSweDomain.ExtentXZ;
				for (uint32 i = 0u; i < wakeSourceCount; ++i)
				{
					const vec4& shape = wakeSources[i * WaterWakeSourceVectors];
					const vec4& motion = wakeSources[i * WaterWakeSourceVectors + 1u];
					const vec2 srcXZ(shape.x, shape.y);
					if (srcXZ.x < activeSweDomain.OriginXZ.x || srcXZ.x > sweMaxXZ.x ||
						srcXZ.y < activeSweDomain.OriginXZ.y || srcXZ.y > sweMaxXZ.y)
						continue;
					const vec2 velXZ(motion.x, motion.y);
					if (glm::length(velXZ) > 0.1f)
						m_ShallowWaterSolver.InjectWake(srcXZ, shape.z, velXZ, std::clamp(motion.z * 0.45f, 0.05f, 0.35f));
					else
						m_ShallowWaterSolver.InjectSplashImpulse(srcXZ, shape.z, (std::max)(motion.w * 2.5f, 1.0f), std::clamp(motion.z * 0.55f, 0.05f, 0.30f));
				}
				for (const auto& ev : splashReturnImpulses)
				{
					const vec2 evXZ(ev.WorldPosition.x, ev.WorldPosition.z);
					if (evXZ.x >= activeSweDomain.OriginXZ.x && evXZ.x <= sweMaxXZ.x &&
						evXZ.y >= activeSweDomain.OriginXZ.y && evXZ.y <= sweMaxXZ.y)
					{
						m_ShallowWaterSolver.InjectSplashImpulse(evXZ, ev.Radius, ev.ImpactSpeed, ev.RippleAmplitude);
					}
				}

				rhi->BeginPassMetrics(sourceNames[4] + L"_ShallowWater2D");
				const bool sweOk = m_ShallowWaterSolver.DispatchGPU(rhi, sweDt);
				rhi->EndPassMetrics();
				if (sweOk)
				{
					const uint32 idx = rhi->GetBindlessIndex(m_ShallowWaterSolver.GetSurfaceTexture());
					if (idx != Engine::RHI::INVALID_BINDLESS_INDEX)
					{
						sweSurfaceIdx = idx;
						sweDomainParams = vec4(activeSweDomain.OriginXZ.x, activeSweDomain.OriginXZ.y, activeSweDomain.ExtentXZ.x, activeSweDomain.ExtentXZ.y);
						sweCellSize = 0.5f * (m_ShallowWaterSolver.GetCellSizeX() + m_ShallowWaterSolver.GetCellSizeZ());
						sweRestY = activeSweDomain.RestWaterY;
					}
				}
			}
			bool useTiledCulling = false;
			Engine::RHITexture* currentHiZTexture = nullptr;
			// 1. 타일 기반 광원 컬링 Compute Shader 디스패치 (메인 씬인 경우에만 그래픽스 상태 확립 전에 선행 실행)
			if (acceptSceneMeshes)
			{
				if (auto* posRT = rtMgr.GetRenderTarget(sourceNames[4]))
				{
					if (auto* posTex = posRT->GetTexture())
					{
						useTiledCulling = Engine::IsSuccess(lightManager.DispatchLightCulling(sceneCamBuf, posTex));
						if (hizPipeline)
						{
							if (auto* hizTex = UpdateFoliageHiZ(*rhi, *hizPipeline, posTex, sceneCamBuf.viewProjMatrix, viewID))
							{
								currentHiZTexture = hizTex;
								Engine::Renderer::Get().SetFoliageOcclusionHiZ(viewID, hizTex, sceneCamBuf.viewProjMatrix);
							}
						}
						if (foliageTrailPipeline)
						{
							if (auto* trailTex = UpdateFoliageTrail(*rhi, *foliageTrailPipeline, sceneCamera.cameraPosition, frameTime, sceneCamera.foliageWind, viewID))
								Engine::Renderer::Get().SetFoliageTrailMap(viewID, trailTex);
						}
						if (worldStampPipeline)
						{
							UpdateWorldStampMap(*rhi, *worldStampPipeline, sceneCamera.cameraPosition, frameTime, sceneCamera.foliageWind, sceneCamera.weatherParams.x);
						}
					}
				}
			}
			// 2. 조명 그래픽스 파이프라인 바인딩 (모든 그래픽스 리소스 바인딩보다 먼저 실행하여 Root Signature 상태 확립)
			if (Engine::IsFailure(rhi->BindPipeline(m_LightingPipeline)))
				return Engine::EResult::Fail;
			// 3. AO·RT 깊이 복원은 G-Buffer를 그린 카메라, 이력의 이동 판정은 원래 카메라를 쓴다.
			if (Engine::IsFailure(rhi->BindConstantBuffer(&sceneCamBuf, sizeof(CameraBuffer), 0)))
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
			if (useTiledCulling)
			{
				useTiledCulling = Engine::IsSuccess(rhi->BindStorageBuffer(lightManager.GetTileLightGridBuffer(), 1)) &&
					Engine::IsSuccess(rhi->BindStorageBuffer(lightManager.GetTileLightIndexBuffer(), 2));
			}
			// 7. 독립 프리뷰 광원 버퍼 바인딩 (slot 0 -> t6, space3)
			ShadowLightSet localShadowLights;
			uint32 localAtmosphereSunIndex = INVALID_SHADOW_LIGHT;
			if (!acceptSceneMeshes)
			{
				// [격리] 독립 프리뷰 뷰(!acceptSceneMeshes)는 자체 버퍼를 바인딩하여 씬 뷰포트의 LightManager 오염 방지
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
						if (const auto& vfxHooks = Engine::RenderDomainHooks::GetVFXHooks(); vfxHooks.CollectFlashLights)
							count += vfxHooks.CollectFlashLights(*targetScene, remaining);
					}
					header->NumLights = count;
					m_LocalLightBuffer[frameIndex]->SetData(data.data(), totalSize);
					if (Engine::IsFailure(rhi->BindStorageBuffer(m_LocalLightBuffer[frameIndex], 0)))
						return Engine::EResult::Fail;
				}
			}
			// 7-0. 앰비언트 오클루전 (G-Buffer·광원 버퍼 바인딩을 그대로 사용하는 Compute).
			// 지난 프레임에 t13·t14·t15에 묶은 결과가 남아 있으면 TLAS나 쓰기 텍스처와 겹치므로 먼저 비운다.
			for (const uint32 slot : { AmbientOcclusionSlot, AmbientOcclusionRawSlot, AmbientOcclusionHistorySlot, AmbientOcclusionMotionSlot })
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
			// The shadow light existing is not proof that its raster atlas was produced.
			const auto& renderer = Engine::Renderer::Get();
			const auto* directionalOutput = acceptSceneMeshes ? renderer.GetProducedShadowOutput(directionalShadowPassID) : nullptr;
			const auto* pointOutput = acceptSceneMeshes ? renderer.GetProducedShadowOutput(pointShadowPassID) : nullptr;
			const bool directionalShadowReady = directionalOutput && directionalOutput->CascadeLight != INVALID_SHADOW_LIGHT;
			if (directionalOutput)
			{
				lightingData.Shadow = directionalOutput->Data;
				lightingData.CascadeShadowLight = directionalOutput->CascadeLight;
				lightingData.SpotShadowLight = directionalOutput->SpotLight;
			}
			if (pointOutput)
			{
				lightingData.Shadow.PointShadowParams = pointOutput->Data.PointShadowParams;
				lightingData.Shadow.PointShadowPosRange = pointOutput->Data.PointShadowPosRange;
				lightingData.PointShadowLight = pointOutput->PointLight;
			}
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
				Engine::RHITexture* shadowMask = DispatchRaytracedShadowMask(*rhi, targetScene, viewID, sourceNames[4],
					camBuf, jitterNDC, previousJitterNDC, raytracedLights, denoise);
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
			// 전역 LightManager 그림자 행렬은 활성 씬 광원 기준이다. 독립 프리뷰는 자기 씬 광원(localShadowLights)만 쓴다.
			// Do not rebuild shadow matrices here: the depth producer is authoritative.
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
			if (staticIbl.Irradiance && staticIbl.Prefiltered)
			{
				irradianceCube = staticIbl.Irradiance;
				prefilteredCube = staticIbl.Prefiltered;
			}
			else if (!irradianceCube && !prefilteredCube)
			{
				irradianceCube = dynamicIbl.Irradiance;
				prefilteredCube = dynamicIbl.Prefiltered;
			}
			if (!irradianceCube) irradianceCube = prefilteredCube;
			if (!prefilteredCube) prefilteredCube = irradianceCube;
			const bool waterIbl = prefilteredCube && rhi->GetCapabilities().SupportsAdvancedDeferredPasses;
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
			// 8-1. 프로브 GI 갱신 (광원·환경광 바인딩을 그대로 사용하는 Compute). RT 반사 ShadeHit과 조명 패스 모두가 이번 프레임 아틀라스를 쓴다.
			ProbeGIAtlases probeAtlases{};
			bool probeUpdated = false;
			if (useProbeGI)
			{
				RaytracedReflectionInputs probeEnvironment;
				probeEnvironment.SkyZenith = glm::max(lightingData.SkyZenithColor, vec3(0.05f)) * glm::max(lightingData.SkyIntensity, 0.2f);
				probeEnvironment.IBLIntensity = lightingData.IBLIntensity;
				probeEnvironment.HasIBLMaps = lightingData.HasIBLMaps != 0u;
				rhi->BeginPassMetrics(sourceNames[4] + L"_ProbeGIUpdate");
				probeUpdated = DispatchProbeGIUpdate(*rhi, targetScene, viewID, sourceNames[4], probeGIVolume, probeEnvironment, probeAtlases);
				rhi->EndPassMetrics();
			}
			// 8-2. 레이트레이싱 반사 (G-Buffer·광원·환경광·Probe GI 아틀라스 바인딩을 사용하는 Compute)
			Engine::RHITexture* reflectionTexture = nullptr;
			Engine::RHITexture* waterRaytracedReflection = nullptr;
			if (useRaytracedReflection)
			{
				// 이전 프레임의 출력이 SRV로 남아 있으면 같은 텍스처에 쓸 수 없다.
				(void)rhi->BindTexture(nullptr, RaytracedReflectionSlot);
				RaytracedReflectionInputs reflectionInputs;
				reflectionInputs.SunLight = shadowLights.CascadeLight;
				reflectionInputs.SkyZenith = glm::max(lightingData.SkyZenithColor, vec3(0.05f)) * glm::max(lightingData.SkyIntensity, 0.2f);
				reflectionInputs.IBLIntensity = lightingData.IBLIntensity;
				reflectionInputs.HasIBLMaps = lightingData.HasIBLMaps != 0u;
				if (probeUpdated)
				{
					reflectionInputs.ProbeGI = &probeGIVolume;
					reflectionInputs.ProbeAtlases = probeAtlases;
				}
				rhi->BeginPassMetrics(sourceNames[4] + L"_RaytracedReflection");
				reflectionTexture = DispatchRaytracedReflection(*rhi, targetScene, viewID, sourceNames[4],
					camBuf, jitterNDC, previousJitterNDC, reflectionInputs);
				rhi->EndPassMetrics();

				// 8-2a. 수면·3D 액체 전용 반해상도 DXR 반사 (U1-2: RT → SSR → Sky 3단 폴백의 1순위)
				// b0(space0)에는 수면 높이(environmentPadding)가 채워진 sceneCamBuf가 바인딩되어 있으므로 sceneCamBuf 기준으로 판정한다.
				if (sceneCamBuf.environmentPadding[1] > 0.001f)
				{
					(void)rhi->BindTexture(nullptr, WaterRaytracedReflectionSlot);
					waterRaytracedReflection = DispatchWaterRaytracedReflection(*rhi, targetScene, viewID, sourceNames[4],
						sceneCamBuf, reflectionInputs);
				}
			}
			// 8-2b. 하이브리드 Hi-Z SSR + 3단 반사 폴백 (P5-2: RT → SSR → Probe 감쇠 IBL)
			// DXR 반사가 없거나 미스(지형·비TLAS)인 픽셀을 직전 프레임 HDR 컬러 + 8x8 Hi-Z로 보완한다.
			Engine::RenderTarget* ssrCopy = nullptr;
			if (acceptSceneMeshes && rhi->GetCapabilities().SupportsCompute && rhi->GetCapabilities().SupportsBindlessResources)
			{
				if (const auto* transparentPass = RenderPassManager::Get().GetRenderPassByID(waterPassID);
					transparentPass && transparentPass->IsEnabled() && transparentPass->HasPrePassCopy())
					ssrCopy = rtMgr.GetRenderTarget(transparentPass->GetPrePassCopyDest());

				// ForwardTransparent and OIT can both skip the copy. Never pair an older image with the last view.
				auto* prevSceneColor = ssrCopy ? ssrCopy->GetTexture() : nullptr;
				if (prevSceneColor && hadSsrView && ssrCopy->GetPrePassCopyRevision() != 0 &&
					ssrCopy->GetPrePassCopyRevision() != m_SsrCopyRevision)
				{
					(void)rhi->BindTexture(nullptr, RaytracedReflectionSlot);
					rhi->BeginPassMetrics(sourceNames[4] + L"_SSR");
					// Hi-Z SSR은 지터가 포함된 G-Buffer 깊이/Hi-Z/직전 컬러 좌표계를 사용하므로 sceneCamBuf로 맞춘다.
					if (Engine::IsSuccess(rhi->BindConstantBuffer(&sceneCamBuf, sizeof(CameraBuffer), 0)))
					{
						if (Engine::RHITexture* ssrTex = DispatchScreenSpaceReflection(*rhi, sourceNames[4], prevSceneColor, reflectionTexture, currentHiZTexture))
							reflectionTexture = ssrTex;
					}
					rhi->EndPassMetrics();
				}
			}
			// 8-2c. Q6-C ReSTIR DI / GI 시공간 리저버 리샘플링 (r.ReSTIR.Enabled 시 Compute 실행, 비활성 시 0 ms · Submit 단계에서 VRAM 해제)
			bool restirDispatched = false;
			if (acceptSceneMeshes && ReSTIRManager::IsGlobalEnabled() &&
				rhi->GetCapabilities().SupportsCompute && rhi->GetCapabilities().SupportsBindlessResources)
			{
				auto* albedoRT = rtMgr.GetRenderTarget(sourceNames[0]);
				auto* normalRT = rtMgr.GetRenderTarget(sourceNames[1]);
				auto* depthRT = rtMgr.GetRenderTarget(sourceNames[4]);
				auto* albedoTex = albedoRT ? albedoRT->GetTexture() : nullptr;
				auto* normalTex = normalRT ? normalRT->GetTexture() : nullptr;
				auto* depthTex = depthRT ? depthRT->GetTexture() : nullptr;
				if (albedoTex && normalTex && depthTex && depthTex->GetWidth() > 0u && depthTex->GetHeight() > 0u)
				{
					auto& console = ConsoleRegistry::Get();
					ReSTIRConfig restirCfg = m_ReSTIRManager.GetConfig();
					restirCfg.EnableDI = console.GetBool("r.ReSTIR.EnableDI", true);
					restirCfg.EnableGI = console.GetBool("r.ReSTIR.EnableGI", true);
					m_ReSTIRManager.SetConfig(restirCfg);

					RHITexture* motionTex = nullptr;
					if (!m_TemporalTargetNames[TemporalMotion].empty())
					{
						if (auto* motionRT = rtMgr.GetRenderTarget(m_TemporalTargetNames[TemporalMotion]))
							motionTex = motionRT->GetTexture();
					}
					RHITexture* prevSceneColorTex = ssrCopy ? ssrCopy->GetTexture() : nullptr;

					ReSTIRGpuInputs restirInputs{};
					restirInputs.DepthTex = depthTex;
					restirInputs.NormalTex = normalTex;
					restirInputs.AlbedoTex = albedoTex;
					restirInputs.MotionVectorsTex = motionTex;
					restirInputs.PrevSceneColorTex = prevSceneColorTex;
					// 다중 프로브 DDGI 아틀라스는 단일 옥타헤드럴 샘플링과 호환되지 않으므로 트릴리니어 프로브 조회 연결 전까지 반구 폴백을 사용한다.
					restirInputs.ProbeIrradianceTex = nullptr;
					restirInputs.Width = depthTex->GetWidth();
					restirInputs.Height = depthTex->GetHeight();
					restirInputs.InvViewProj = sceneCamBuf.invViewProjMatrix;
					restirInputs.PrevViewProj = m_ReSTIRPrevValid ? m_ReSTIRPrevViewProj : sceneCamBuf.viewProjMatrix;
					restirInputs.PrevInvViewProj = m_ReSTIRPrevValid ? m_ReSTIRPrevInvViewProj : sceneCamBuf.invViewProjMatrix;
					restirInputs.CameraPos = sceneCamBuf.cameraPosition;
					restirInputs.PrevCameraPos = m_ReSTIRPrevValid ? m_ReSTIRPrevCameraPos : sceneCamBuf.cameraPosition;
					restirInputs.LightCount = 0u; // GPU gLightBuffer.Load(0u) 헤더 광원 수 직접 사용
					restirInputs.NearZ = 0.1f;
					restirInputs.FarZ = 500.0f;
					restirInputs.ProbeGridBlend = 0.0f;

					// 정적 픽셀 재투영(commonData.ViewProjection)이 지터 포함 G-Buffer 카메라와 일치하도록 보장한다.
					if (Engine::IsSuccess(rhi->BindConstantBuffer(&sceneCamBuf, sizeof(CameraBuffer), 0)))
					{
						restirDispatched = true;
						ReSTIRGpuOutputs restirOutputs{};
						if (m_ReSTIRManager.DispatchGPU(rhi, restirInputs, restirOutputs))
						{
							const f32 giBlend = std::clamp(console.GetFloat("r.ReSTIR.GIBlend", 0.75f), 0.0f, 1.0f);
							const f32 diBlend = std::clamp(console.GetFloat("r.ReSTIR.DIBlend", 0.0f), 0.0f, 1.0f);
							const uint32 debugView = static_cast<uint32>(std::clamp(console.GetInt("r.ReSTIR.DebugView", 0), 0, 3));
							lightingData.ReSTIRIndirectTex = restirOutputs.IndirectBindlessIndex;
							lightingData.ReSTIRDirectTex = restirOutputs.DirectBindlessIndex;
							lightingData.ReSTIRGIBlend = giBlend;
							lightingData.ReSTIRDIBlendAndDebug =
								(static_cast<uint32>(std::lround(diBlend * 1000.0f)) & 0xFFFFu) |
								((debugView & 0xFu) << 16u);
							m_ReSTIRPrevViewProj = sceneCamBuf.viewProjMatrix;
							m_ReSTIRPrevInvViewProj = sceneCamBuf.invViewProjMatrix;
							m_ReSTIRPrevCameraPos = sceneCamBuf.cameraPosition;
							m_ReSTIRPrevValid = true;
						}
					}
				}
			}
			// 8-2d. Q6-B Virtual Shadow Maps 페이지 요청 마킹(0-stall 비동기 리드백) + 9-tap PCF 리졸브
			bool vsmDispatched = false;
			if (acceptSceneMeshes && vsmFrameActive && VirtualShadowMapManager::IsGlobalEnabled() &&
				!vsmPoolName.empty() && rhi->GetCapabilities().SupportsCompute && rhi->GetCapabilities().SupportsBindlessResources)
			{
				auto* normalRT = rtMgr.GetRenderTarget(sourceNames[1]);
				auto* depthRT = rtMgr.GetRenderTarget(sourceNames[4]);
				auto* poolRT = rtMgr.GetRenderTarget(vsmPoolName);
				auto* normalTex = normalRT ? normalRT->GetTexture() : nullptr;
				auto* depthTex = depthRT ? depthRT->GetTexture() : nullptr;
				auto* poolTex = poolRT ? poolRT->GetTexture() : nullptr;
				if (normalTex && depthTex && poolTex)
				{
					VSMGpuFrameInputs resolveInputs = vsmFrameInputs;
					resolveInputs.InvViewProj = sceneCamBuf.invViewProjMatrix;
					resolveInputs.CameraWorldPos = sceneCamBuf.cameraPosition;
					resolveInputs.ScreenWidth = depthTex->GetWidth();
					resolveInputs.ScreenHeight = depthTex->GetHeight();
					VSMGpuOutputs vsmOutputs{};
					rhi->BeginPassMetrics(sourceNames[4] + L"_VSMMarkAndResolve");
					vsmDispatched = true;
					const bool vsmOk = m_VSMManager.DispatchMarkAndResolveGPU(rhi, depthTex, normalTex, poolTex, resolveInputs, vsmOutputs);
					rhi->EndPassMetrics();
					if (vsmOk && vsmOutputs.Active)
					{
						lightingData.VSMShadowMaskTex = vsmOutputs.ShadowMaskBindlessIndex;
						lightingData.VSMFlagsAndDebug = 1u | ((vsmOutputs.DebugView & 0xFu) << 16u);
					}
				}
			}
			// 8-2e. Q6-A Visibility Buffer 머티리얼/디버그 리졸브 Compute (r.VisibilityBuffer.Enabled 시 실행)
			bool visBufDispatched = false;
			if (acceptSceneMeshes && visBufFrameActive && m_VisBufRasterProduced && VisibilityBufferRenderer::IsGlobalEnabled() &&
				!visBufTargetName.empty() && rhi->GetCapabilities().SupportsCompute && rhi->GetCapabilities().SupportsBindlessResources)
			{
				auto* visBufRT = rtMgr.GetRenderTarget(visBufTargetName);
				auto* visBufTex = visBufRT ? visBufRT->GetTexture() : nullptr;
				if (visBufTex)
				{
					VisibilityBufferGpuFrameInputs resolveInputs = visBufFrameInputs;
					resolveInputs.ViewProj = sceneCamBuf.viewProjMatrix;
					resolveInputs.InvViewProj = sceneCamBuf.invViewProjMatrix;
					resolveInputs.CameraPos = sceneCamBuf.cameraPosition;
					VisibilityBufferGpuOutputs visOut{};
					rhi->BeginPassMetrics(sourceNames[4] + L"_VisibilityBufferResolve");
					visBufDispatched = true;
					const bool visOk = m_VisibilityBufferRenderer.DispatchResolveGPU(
						rhi, visBufTex, resolveInputs, m_VisBufLastInstanceCount, m_VisBufLastMaterialCount, m_VisBufLastLayout, visOut);
					rhi->EndPassMetrics();
					if (visOk && visOut.Active)
					{
						lightingData.VisBufOverlayTex = visOut.OverlayBindlessIndex;
						lightingData.VisBufFlagsAndDebug = 1u | ((visOut.DebugView & 0xFu) << 16u);
					}
				}
			}
			// A compute dispatch can fail after binding its pipeline.
			if (Engine::IsFailure(rhi->BindPipeline(m_LightingPipeline)))
				return Engine::EResult::Fail;
			if (restirDispatched || vsmDispatched || visBufDispatched)
			{
				// ReSTIR/VSM/VisibilityBuffer Compute가 b0/b1(space3), t0..t5/t12/t13 및 StorageBuffer 슬롯 0·1·2를 사용하므로 조명 패스 입력을 복원한다.
				if (Engine::IsFailure(rhi->BindConstantBuffer(&sceneCamBuf, sizeof(CameraBuffer), 0)) ||
					Engine::IsFailure(rhi->BindConstantBuffer(&fogData, sizeof(fogData), 2)))
					return Engine::EResult::Fail;
				for (uint32 i = 0; i < sourceNames.size(); ++i)
				{
					auto* source = rtMgr.GetRenderTarget(sourceNames[i]);
					if (!source || !source->GetTexture()) return Engine::EResult::Fail;
					const uint32 slot = i < 5 ? i : (i == 5 ? 17u : 5u);
					if (Engine::IsFailure(rhi->BindTextureSampler(source->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + slot)))
						return Engine::EResult::Fail;
				}
				if (auto* pointShadowRT = rtMgr.GetRenderTarget(pointDepth); pointShadowRT && pointShadowRT->GetTexture())
					(void)rhi->BindTextureSampler(pointShadowRT->GetTexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 7);
				if (vsmDispatched || visBufDispatched)
				{
					if (acceptSceneMeshes)
					{
						if (Engine::IsFailure(lightManager.Bind(0)))
							return Engine::EResult::Fail;
					}
					else if (Engine::IsFailure(rhi->BindStorageBuffer(m_LocalLightBuffer[rhi->GetFrameResourceIndex()], 0)))
						return Engine::EResult::Fail;
				}
				if (useTiledCulling)
				{
					(void)rhi->BindStorageBuffer(lightManager.GetTileLightGridBuffer(), 1);
					(void)rhi->BindStorageBuffer(lightManager.GetTileLightIndexBuffer(), 2);
				}
				if (lightingData.HasIBLMaps != 0u && irradianceCube && prefilteredCube && resolvedLut && resolvedLut->GetRHITexture())
				{
					(void)rhi->BindTextureSampler(irradianceCube, sampler, MAX_MATERIAL_TEXTURE_SLOTS + 10);
					(void)rhi->BindTextureSampler(prefilteredCube, sampler, MAX_MATERIAL_TEXTURE_SLOTS + 11);
					(void)rhi->BindTextureSampler(resolvedLut->GetRHITexture(), sampler, MAX_MATERIAL_TEXTURE_SLOTS + 12);
				}
			}
			if (reflectionTexture)
			{
				if (Engine::IsSuccess(rhi->BindTextureSampler(reflectionTexture, sampler, RaytracedReflectionSlot)))
				{
					lightingData.UseRaytracedReflections = 1u;
				}
			}
			else if (useRaytracedReflection && !m_RaytracedReflectionFailureLogged)
			{
				// 첫 프레임이나 빈 씬(0 instance)처럼 TLAS 또는 인스턴스 표가 아직 준비되지 않은 정상 상태에서는 에러 로그를 남기지 않는다.
				const bool hasReadyTlas = targetScene && Engine::RaytracingSceneManager::IsCreated() &&
					Engine::RaytracingSceneManager::Get().GetTopLevelAS(targetScene, viewID) != nullptr &&
					Engine::RaytracingSceneManager::Get().GetInstanceTableIndex(targetScene, viewID) != Engine::RHI::INVALID_BINDLESS_INDEX;
				if (hasReadyTlas)
				{
					ENGINE_LOG_ERROR("Raytraced reflections were not produced; environment reflections are used instead.");
					m_RaytracedReflectionFailureLogged = true;
				}
			}
			bool probeGIBound = false;
			if (useProbeGI)
			{
				// 재질 슬롯 2·3·4(t2·t3·t4, space1)에 기본 선형 샘플러로 묶는다. 셰이더는 gBufferSampler로 읽는다.
				probeGIBound = probeUpdated && Engine::IsSuccess(rhi->BindTextureSampler(probeAtlases.Irradiance, sampler, ProbeGIIrradianceSlot)) &&
					Engine::IsSuccess(rhi->BindTextureSampler(probeAtlases.Distance, sampler, ProbeGIDistanceSlot)) &&
					Engine::IsSuccess(rhi->BindTextureSampler(probeAtlases.ProbeData, sampler, ProbeGIProbeDataSlot));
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
			if (directionalShadowReady && m_TranslucentShadowActive && renderer.HasProducedShadowPass(m_ShadowTransmittancePassID))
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
			auto surfaceLighting = waterData;
			surfaceLighting.HasPrefilteredMap = waterIbl ? 1u : 0u;
			surfaceLighting.HasWaterRaytracedReflection = waterRaytracedReflection ? 1u : 0u;
			surfaceLighting.Aerial = lightingData.Aerial;
			surfaceLighting.SkyViewSun.w = skyViewLut ? 1.0f : 0.0f;
			surfaceLighting.FoamHistory = foamHistory ? foamHistoryParams : vec4(0.0f);
			surfaceLighting.WakeHeight = wakeHeight ? wakeHeightParams : vec4(0.0f);
			surfaceLighting.OceanFftDispTex = oceanFftDispIdx;
			surfaceLighting.OceanFftNormJacTex = oceanFftNormJacIdx;
			surfaceLighting.OceanFftPatchSize = oceanFftPatchSize;
			surfaceLighting.OceanFftBlend = oceanFftBlend;
			surfaceLighting.ShallowWaterDomain = sweDomainParams;
			surfaceLighting.ShallowWaterSurfaceTex = sweSurfaceIdx;
			surfaceLighting.ShallowWaterCellSize = sweCellSize;
			surfaceLighting.ShallowWaterRestY = sweRestY;
			surfaceLighting.ShoreSdfDomain = shoreSdfDomainParams;
			surfaceLighting.ShoreSdfTex = shoreSdfTexIdx;
			surfaceLighting.ShoreSdfCellSize = WaterShoreSdf::CellSize;
			surfaceLighting.ShoreReflectStrength = 1.0f;
			surfaceLighting.RiverFlowDomain = riverFlowDomain;
			surfaceLighting.RiverFlowTex = riverFlowTexIdx;
			surfaceLighting.RiverFlowStrength = riverFlowStrength;
			surfaceLighting.SplashAtlasTex = splashEnabled ? m_WaterSplashSystem.GetSplashAtlasBindlessIndex(rhi) : Engine::RHI::INVALID_BINDLESS_INDEX;
			surfaceLighting.SplashFlowMapTex = splashEnabled ? m_WaterSplashSystem.GetSplashFlowMapBindlessIndex(rhi) : Engine::RHI::INVALID_BINDLESS_INDEX;
			surfaceLighting.WetnessFilmStrength = wetnessFilmStrength;
			surfaceLighting.WetnessStreakSpeed = 1.0f;
			surfaceLighting.WetnessPorosityDarken = 0.56f;
			lightingData.ShoreSdfDomain = shoreSdfDomainParams;
			lightingData.ShoreSdfTex = shoreSdfTexIdx;
			lightingData.WetnessFilmStrength = wetnessFilmStrength;
			lightingData.WetnessStreakSpeed = 1.0f;
			// 수중 시점 대기 패스(R4b)와 Pre-TAA 액체 패스(U1-1/U1-2)가 물 패스와 같은 하늘·파도·RT 반사 값을 공유한다.
			const auto* waterBytes = reinterpret_cast<const uint8*>(&surfaceLighting);
			m_WaterView = { std::vector<uint8>(waterBytes, waterBytes + sizeof(surfaceLighting)), waterIbl ? prefilteredCube : nullptr, skyViewLut, waterRaytracedReflection };
			for (const auto passID : { waterPassID, waterOitPassID })
			{
				if (auto* pass = RenderPassManager::Get().GetRenderPassByID(passID); pass && pass->IsEnabled())
				{
					pass->SetPassSampledTexture(WaterReflectionSlot, waterIbl ? prefilteredCube : nullptr);
					pass->SetPassSampledTexture(AerialPerspectiveSlot, lightingData.Aerial.Enabled ? aerialLut : nullptr);
					pass->SetPassSampledTexture(SkyViewSlot, skyViewLut);
					pass->SetPassSampledTexture(WaterFoamHistorySlot, foamHistory);
					pass->SetPassSampledTexture(WaterWakeSlot, wakeHeight);
					pass->SetPassSampledTexture(WaterRaytracedReflectionSlot, waterRaytracedReflection);
					pass->SetPassConstantStruct(3, surfaceLighting);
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
			// Diagnostic modes modify only the final lighting draw; all producers and render passes keep running.
			// In particular, no shader hot-reload or temporal-history reset is needed to compare modes.
			const auto debugMode = static_cast<uint32>(std::clamp(ConsoleRegistry::Get().GetInt("r.LightingDebug", 0), 0, 37));
			const uint32 shaderDebugMode = debugMode == 36u ? 34u : (debugMode == 37u ? 0u : debugMode);
            lightingData.DebugModeAndFrameSlot = (shaderDebugMode == 1u || shaderDebugMode >= 12u)
                ? shaderDebugMode | ((rhi->GetFrameResourceIndex() & 0xffu) << 8u) : 0u;
            // A second CBV witnesses the exact per-draw lighting word independently.
            // High 16 bits identify stale data even if mode and frame-slot happen to match.
            if (shaderDebugMode == 13u || shaderDebugMode == 32u || shaderDebugMode == 34u || shaderDebugMode == 35u)
            {
                static thread_local uint32 drawNonce = 0;
                lightingData.DebugModeAndFrameSlot |= ((++drawNonce & 0xffffu) << 16u);
                sceneCamBuf.worldStampPadding[0] = 0x42414D46u; // diagnostic magic, unused padding
                sceneCamBuf.worldStampPadding[1] = lightingData.DebugModeAndFrameSlot;
            }
			// A matrix fingerprint is order-independent (GLM and shader matrix indexing can differ).
			// Print each view/resource slot only when its CPU values change in diagnostic mode.
			static thread_local std::unordered_map<uint64, std::array<uint32, 6>> lastFingerprints;
			if (debugMode == 12u)
			{
				const auto fingerprint = [](const mat4& matrix)
				{
					uint32 hash = 0u;
					for (uint32 column = 0; column < 4u; ++column)
						for (uint32 row = 0; row < 4u; ++row)
						{
							uint32 bits = std::bit_cast<uint32>(matrix[column][row]);
							bits = (bits ^ (bits >> 16u)) * 0x045d9f3bu;
							bits = (bits ^ (bits >> 16u)) * 0x045d9f3bu;
							hash += bits ^ (bits >> 16u);
						}
					return hash;
				};
				const std::array<uint32, 6> hashes{
					fingerprint(sceneCamBuf.invViewProjMatrix), fingerprint(sceneCamBuf.viewMatrix),
					lightingData.CascadeShadowLight != INVALID_SHADOW_LIGHT ? fingerprint(lightingData.Shadow.LightViewProjMatrices[0]) : 0u,
					lightingData.CascadeShadowLight != INVALID_SHADOW_LIGHT ? fingerprint(lightingData.Shadow.LightViewProjMatrices[1]) : 0u,
					lightingData.CascadeShadowLight != INVALID_SHADOW_LIGHT ? fingerprint(lightingData.Shadow.LightViewProjMatrices[2]) : 0u,
					lightingData.CascadeShadowLight
				};
				const uint32 slot = rhi->GetFrameResourceIndex();
				const uint64 key = (static_cast<uint64>(viewID) << 32u) | slot;
				const auto found = lastFingerprints.find(key);
				if (found == lastFingerprints.end() || found->second != hashes)
				{
					lastFingerprints[key] = hashes;
					ENGINE_LOG_INFO("LightingInputFingerprint View={} Slot={} InvVP={:08x} ViewMatrix={:08x} CSM0={:08x} CSM1={:08x} CSM2={:08x} Owner={}",
						viewID, slot, hashes[0], hashes[1], hashes[2], hashes[3], hashes[4], hashes[5]);
				}
			}
			else if (!lastFingerprints.empty())
				lastFingerprints.clear();
			switch (debugMode)
			{
			case 2u: lightingData.CascadeShadowLight = INVALID_SHADOW_LIGHT; break;
			case 3u: lightingData.UseTranslucentShadow = 0u; break;
			case 4u: lightingData.CloudShadowLight = INVALID_SHADOW_LIGHT; break;
			case 5u: lightingData.UseTiledCulling = 0u; break;
			case 6u: lightingData.Aerial.Enabled = 0u; break;
			case 7u: lightingData.UseRaytracedReflections = 0u; break;
			case 8u:
				lightingData.CascadeShadowLight = lightingData.SpotShadowLight = lightingData.PointShadowLight = INVALID_SHADOW_LIGHT;
				lightingData.RaytracedShadowLights.fill(INVALID_SHADOW_LIGHT);
				break;
            case 27u: // CSM t5 only
            case 28u: // G-buffer only
            case 29u: // light/tile buffers only
            case 30u: // fog CBV only
            case 31u: // pass sampler only
            case 9u:
			{
                const bool all = debugMode == 9u;
				// Force the RHI to rebuild the base SRV bindings after all nested compute dispatches.
				// Deliberately leave the optional results (reflection/IBL/GI/etc.) unchanged.
				for (uint32 i = 0; i < sourceNames.size(); ++i)
				{
					auto* target = rtMgr.GetRenderTarget(sourceNames[i]);
					if (!target || !target->GetTexture()) return Engine::EResult::Fail;
                    const bool isCsm = i > 5u;
                    if (!all && !((debugMode == 27u && isCsm) || (debugMode == 28u && !isCsm))) continue;
					const uint32 slot = MAX_MATERIAL_TEXTURE_SLOTS + (i < 5 ? i : (i == 5 ? 17u : 5u));
					if (Engine::IsFailure(rhi->BindTexture(nullptr, slot)) ||
						Engine::IsFailure(rhi->BindTextureSampler(target->GetTexture(), sampler, slot)))
						return Engine::EResult::Fail;
				}
				if (auto* target = rtMgr.GetRenderTarget(pointDepth); all && target && target->GetTexture())
				{
					const uint32 slot = MAX_MATERIAL_TEXTURE_SLOTS + 7;
					if (Engine::IsFailure(rhi->BindTexture(nullptr, slot)) ||
						Engine::IsFailure(rhi->BindTextureSampler(target->GetTexture(), sampler, slot)))
						return Engine::EResult::Fail;
				}
                if (all || debugMode == 29u)
                {
					if (Engine::IsFailure(rhi->BindStorageBuffer(nullptr, 0))) return Engine::EResult::Fail;
					if (acceptSceneMeshes)
					{
						if (Engine::IsFailure(lightManager.Bind(0))) return Engine::EResult::Fail;
					}
					else if (Engine::IsFailure(rhi->BindStorageBuffer(m_LocalLightBuffer[rhi->GetFrameResourceIndex()], 0)))
						return Engine::EResult::Fail;
					if (lightingData.UseTiledCulling != 0u)
					{
						if (Engine::IsFailure(rhi->BindStorageBuffer(nullptr, 1)) ||
							Engine::IsFailure(rhi->BindStorageBuffer(nullptr, 2)) ||
							Engine::IsFailure(rhi->BindStorageBuffer(lightManager.GetTileLightGridBuffer(), 1)) ||
							Engine::IsFailure(rhi->BindStorageBuffer(lightManager.GetTileLightIndexBuffer(), 2)))
							return Engine::EResult::Fail;
					}
                }
                if ((all || debugMode == 30u) && Engine::IsFailure(rhi->BindConstantBuffer(&fogData, sizeof(fogData), 2))) return Engine::EResult::Fail;
                if (debugMode == 31u && Engine::IsFailure(rhi->BindSampler(sampler))) return Engine::EResult::Fail;
				break;
			}
			case 10u:
			{
				auto debugFog = fogData;
				debugFog.FogEnabled = 0u;
				if (Engine::IsFailure(rhi->BindConstantBuffer(&debugFog, sizeof(debugFog), 2))) return Engine::EResult::Fail;
				break;
			}
			case 11u: lightingData.HasIBLMaps = 0u; break;
            case 34u:
            case 36u:
            {
                // Independent descriptor table, but same expected native texture as pass t5.
                // A direct per-texel comparison distinguishes wrong SRV from wrong atlas contents.
                auto* atlas = rtMgr.GetRenderTarget(sourceNames.back());
                if (!atlas || !atlas->GetTexture() || Engine::IsFailure(rhi->BindTexture(atlas->GetTexture(), 6u)))
                    return Engine::EResult::Fail;
                break;
            }
			default: break;
			}
            if (lightingPass && lightingPass->GetName() == L"Scene View_LightingPass")
            {
                auto* atlas = rtMgr.GetRenderTarget(sourceNames.back());
                Engine::Renderer::Get().TraceLightingInput(lightingPass, lightingData.CascadeShadowLight,
                    lightingData.Shadow, atlas ? atlas->GetTexture() : nullptr);
            }
			EResult lightingBind = EResult::Fail;
#if defined(_WIN32)
            if ((debugMode == 36u || debugMode == 37u) && renderer.GetRHIType() == ERHIType::DirectX12)
                lightingBind = static_cast<DirectX12RHI*>(rhi)->BindDiagnosticConstantFromInstanceRing(&lightingData, sizeof(lightingData), 3);
            else
#endif
                lightingBind = rhi->BindConstantBuffer(&lightingData, sizeof(lightingData), 3);
            if (Engine::IsFailure(lightingBind)) return Engine::EResult::Fail;
			// 10. 조명은 접촉 그림자에서 G-Buffer 위치를 화면 좌표로 다시 찾으므로 G-Buffer를 그린 카메라로 바꾼다.
			if (Engine::IsFailure(rhi->BindConstantBuffer(&sceneCamBuf, sizeof(CameraBuffer), 0)))
				return Engine::EResult::Fail;
			// 11. 풀스크린 쿼드 조명 합성 실행
            if (debugMode == 35u)
            {
                if (!lightingPass || lightingPass->GetRenderTargetCount() != 2u) return Engine::EResult::Fail;
                RHITexture* outputs[2]{};
                for (uint32 i = 0; i < 2; ++i)
                {
                    auto* target = rtMgr.GetRenderTarget(lightingPass->GetRenderTargetName(i));
                    if (!target || !target->GetTexture()) return Engine::EResult::Fail;
                    outputs[i] = target->GetTexture();
                }
                if (Engine::IsFailure(rhi->BindRenderTargets(2u, outputs, nullptr))) return Engine::EResult::Fail;
            }
#if defined(_WIN32) && !BAM_SHIPPING
            // Stage before the draw and retain it through all readback diagnostics.
            if (renderer.GetRHIType() == ERHIType::DirectX12 &&
                Engine::IsFailure(static_cast<DirectX12RHI*>(rhi)->StageDiagnosticLightingCbvs()))
                return Engine::EResult::Fail;
#endif
            Engine::Renderer::Get().TraceLightingPreDraw(lightingPass);
			if (Engine::IsFailure(rhi->Draw(3)))
				return Engine::EResult::Fail;
            Engine::Renderer::Get().TraceLightingDraw(lightingPass, lightingData.DebugModeAndFrameSlot,
                static_cast<uint32>(offsetof(DeferredLightingPassData, DebugModeAndFrameSlot)), static_cast<uint32>(sizeof(lightingData)));
            if (debugMode == 34u || debugMode == 36u)
                (void)rhi->BindTexture(nullptr, 6u);
			if (ssrCopy)
			{
				m_SsrCopyRevision = ssrCopy->GetPrePassCopyRevision();
				m_SsrPrevViewProj = sceneCamBuf.viewProjMatrix;
				m_SsrPrevViewProjValid = true;
			}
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

Engine::RHITexture* Engine::DeferredSceneRenderer::DispatchScreenSpaceReflection(Engine::RHI& rhi,
	const std::wstring& positionTargetName, Engine::RHITexture* prevSceneColor, Engine::RHITexture* rtReflection, Engine::RHITexture* hizTexture)
{
	if (!prevSceneColor)
		return nullptr;

	auto* position = Engine::RenderTargetManager::Get().GetRenderTarget(positionTargetName);
	if (!position || !position->GetTexture())
		return nullptr;

	Engine::RHIPipeline* pipeline = GetRaytracingPipeline(L"Resources/Shader/ScreenSpaceReflectionCS", L"screenSpaceReflectionCS.cso", m_SsrShaderMissing);
	if (!pipeline)
		return nullptr;

	const Engine::uint32 width = position->GetWidth();
	const Engine::uint32 height = position->GetHeight();
	if (width == 0u || height == 0u)
		return nullptr;

	Engine::RenderTarget* outRT = EnsureOwnedTarget(positionTargetName + L"_SSR", Engine::ETextureFormat::R16G16B16A16_FLOAT,
		width, height, m_SsrTargetName);
	if (!outRT || !outRT->GetTexture())
		return nullptr;

	Engine::RHITexture* outTex = outRT->GetTexture();
	const Engine::uint32 prevColorIdx = rhi.GetBindlessIndex(prevSceneColor);
	if (prevColorIdx == Engine::RHI::INVALID_BINDLESS_INDEX)
		return nullptr;

	ScreenSpaceReflectionParams params{};
	params.PrevViewProj = m_SsrPrevViewProj;
	params.PrevSceneColorIdx = prevColorIdx;
	params.Flags = 1u; // bit 0: hasPrevColor
	if (rtReflection)
	{
		const Engine::uint32 rtIdx = rhi.GetBindlessIndex(rtReflection);
		if (rtIdx != Engine::RHI::INVALID_BINDLESS_INDEX)
		{
			params.RtReflectionIdx = rtIdx;
			params.Flags |= 2u; // bit 1: hasRtReflection
		}
	}
	if (hizTexture)
	{
		const Engine::uint32 hizIdx = rhi.GetBindlessIndex(hizTexture);
		if (hizIdx != Engine::RHI::INVALID_BINDLESS_INDEX)
		{
			params.HiZIdx = hizIdx;
			params.Flags |= 4u; // bit 2: hasHiZ
		}
	}
	params.ScreenAndParams = Engine::vec4(static_cast<Engine::f32>(width), static_cast<Engine::f32>(height), 0.60f, 60.0f);

	const bool ok = Engine::IsSuccess(rhi.BindPipeline(pipeline)) &&
		Engine::IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 3)) &&
		Engine::IsSuccess(rhi.BindComputeStorageTexture(outTex, 0)) &&
		Engine::IsSuccess(rhi.Dispatch((width + 7u) / 8u, (height + 7u) / 8u, 1u)) &&
		Engine::IsSuccess(rhi.ResourceBarrierUAV(outTex));
	return ok ? outTex : nullptr;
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
