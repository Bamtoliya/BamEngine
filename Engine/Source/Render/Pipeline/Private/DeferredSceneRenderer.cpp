#include "DeferredSceneRenderer.h"
#include "DeferredSceneInputs.h"
#include "AtmosphereTransmittance.h"
#include "CloudResources.h"
#include "ComponentEnable.h"
#include "ConsoleRegistry.h"

#include "DeferredProfileShaders.h"
#include "PipelineManager.h"
#include "FlagComponent.h"
#include "LightComponent.h"
#include "WorldTransformComponent.h"
#include "TimeManager.h"
#include "RaytracingSceneManager.h"
#include "RenderTarget.h"
#include "RHI.h"
#include "Shader.h"
#include "MaterialInterface.h"
#include "Mesh.h"
#include "StaticMeshRendererComponent.h"
#include "InstanceData.h"
#include "PlatformPath.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "SceneDomainHooks.h"
#include "SceneEnvironment.h"
#include "SceneRainRenderer.h"
#include "SceneManager.h"
#include "SkyAtmosphereComponent.h"
#include "TemporalAA.h"
#include "BuoyancyComponent.h"
#include "ColliderComponent.h"
#include "ParticleFluidVolumeComponent.h"
#include "RenderDomainHooks.h"
#include "TemporalUpscaling.h"
#include "UpscalerFactory.h"
#include "VolumetricCloudComponent.h"
#include "WindComponent.h"
#include <algorithm>
#include <cmath>
#include <glm/gtc/constants.hpp>
#include <mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
	constexpr uint32 SkyTransmittanceSlot = MAX_MATERIAL_TEXTURE_SLOTS + 12;
	constexpr uint32 SkyMultipleScatteringSlot = MAX_MATERIAL_TEXTURE_SLOTS + 13;
	constexpr uint32 CloudHistoryColorSlot = MAX_MATERIAL_TEXTURE_SLOTS + 20;
	constexpr uint32 CloudHistoryDistanceSlot = MAX_MATERIAL_TEXTURE_SLOTS + 21;
	constexpr uint32 CloudSunCacheSlot = MAX_MATERIAL_TEXTURE_SLOTS + 23;
	// Match cloudSunCache.hlsli.
	constexpr uint32 CloudSunCacheWidth = 256u;
	constexpr uint32 CloudSunCacheHeight = 128u;
	constexpr uint32 CloudSunCacheSlices = 96u;
	constexpr uint32 SkyViewWidth = 192;
	constexpr uint32 SkyViewHeight = 64;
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
		constexpr f32 extent = 15000.0f; // Focus sun cache on near 15 km; distant steps use fallback.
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

	struct PbfWetnessCacheKey
	{
		const Engine::Scene* ScenePtr = nullptr;
		uint32 EntityRaw = 0u;
		bool operator==(const PbfWetnessCacheKey& o) const noexcept
		{
			return ScenePtr == o.ScenePtr && EntityRaw == o.EntityRaw;
		}
	};

	struct PbfWetnessCacheKeyHash
	{
		std::size_t operator()(const PbfWetnessCacheKey& k) const noexcept
		{
			return std::hash<const void*>{}(k.ScenePtr) ^ (static_cast<std::size_t>(k.EntityRaw) * 2654435761ull);
		}
	};

	struct PbfWetnessCacheEntry
	{
		f32 Strength = 0.0f;
		double LastTime = 0.0;
		vec3 EmitWorld{ 0.0f };
		vec3 Vel0{ 0.0f, -2.0f, 0.0f };
		vec3 Accel{ 0.0f, -9.81f, 0.0f };
		f32 EmitterSpan = 1.5f;
		f32 FallTime = 1.2f;
		vec3 VolumeCenter{ 0.0f };
		vec3 VolumeHalfExtents{ 8.0f };
		bool EnableCollider = true;
	};

	std::mutex s_PbfWetnessCacheMutex;
	std::unordered_map<PbfWetnessCacheKey, PbfWetnessCacheEntry, PbfWetnessCacheKeyHash> s_PbfWetnessCache;

	void PopulateWaterAndFluidContactWetness(const Engine::Scene& scene, CameraBuffer& viewCamera)
	{
		using namespace Engine;
		const auto& registry = scene.GetRegistry();
		const auto& waterHooks = RenderDomainHooks::GetTerrainWaterHooks();

		viewCamera.environmentPadding[0] = 0.0f;
		viewCamera.environmentPadding[1] = 0.0f;
		if (waterHooks.CollectWaterContactWetness)
		{
			waterHooks.CollectWaterContactWetness(
				registry,
				viewCamera.cameraPosition,
				viewCamera.environmentPadding[0],
				viewCamera.environmentPadding[1],
				viewCamera.rainWetnessPatches,
				viewCamera.rainWetnessCount);
		}

		const auto pushPriorityPatch = [&](const RainWetnessPatch& patch)
		{
			constexpr uint32 kMaxPatches = RainImpactWetness::Capacity;
			if (viewCamera.rainWetnessCount < kMaxPatches)
			{
				viewCamera.rainWetnessPatches[viewCamera.rainWetnessCount++] = patch;
				return;
			}
			// 슬롯이 가득 찼을 때는 카메라에서 가장 먼 패치를 교체해 근경 폭포·장애물 접촉 습윤을 보장한다.
			uint32 farthestIdx = kMaxPatches - 1u;
			f32 farthestDistSq = -1.0f;
			for (uint32 i = 0; i < kMaxPatches; ++i)
			{
				const vec3 d = vec3(viewCamera.rainWetnessPatches[i].PositionAndStrength) - viewCamera.cameraPosition;
				const f32 dSq = glm::dot(d, d);
				if (dSq > farthestDistSq)
				{
					farthestDistSq = dSq;
					farthestIdx = i;
				}
			}
			viewCamera.rainWetnessPatches[farthestIdx] = patch;
		};

		const double now = static_cast<double>(viewCamera.time);
		const vec2 windDir(viewCamera.foliageWind.directionSpeedStrength.x, viewCamera.foliageWind.directionSpeedStrength.y);
		const f32 windAccelScale = viewCamera.foliageWind.directionSpeedStrength.z * viewCamera.foliageWind.directionSpeedStrength.w * 0.28f;

		std::vector<PbfWetnessCacheEntry> activeFluidEntries;
		{
			std::lock_guard<std::mutex> lock(s_PbfWetnessCacheMutex);
			std::unordered_set<PbfWetnessCacheKey, PbfWetnessCacheKeyHash> seenKeys;

			for (auto [entity, fluid, transform] : registry.view<const ParticleFluidVolumeComponent, const WorldTransformComponent>().each())
			{
				const auto* flag = registry.try_get<FlagComponent>(entity);
				const bool entityAlive = !flag || (flag->IsActiveInHierarchy() && flag->IsVisibleInHierarchy() && !HasFlag(flag->effectiveFlags, EEntityFlag::Dead));
				const bool emitting = entityAlive && IsComponentEnabled(registry, entity, fluid) && fluid.EmissionRate > 1.0f;

				const PbfWetnessCacheKey key{ &scene, static_cast<uint32>(entt::to_integral(entity)) };
				seenKeys.insert(key);
				auto& entry = s_PbfWetnessCache[key];
				const f32 dt = (entry.LastTime > 0.0 && now >= entry.LastTime)
					? static_cast<f32>((std::min)(now - entry.LastTime, 0.25))
					: (1.0f / 60.0f);
				entry.LastTime = now;

				if (emitting)
				{
					entry.Strength = 1.0f;
					entry.VolumeCenter = vec3(transform.worldMatrix[3]);
					const vec3 scaleVec(
						glm::length(vec3(transform.worldMatrix[0])),
						glm::length(vec3(transform.worldMatrix[1])),
						glm::length(vec3(transform.worldMatrix[2])));
					entry.VolumeHalfExtents = glm::max(fluid.BoundsHalfExtents * glm::max(scaleVec, vec3(0.1f)), vec3(0.5f));
					entry.EmitWorld = vec3(transform.worldMatrix * vec4(fluid.EmitterOffset, 1.0f));
					entry.Vel0 = mat3(transform.worldMatrix) * fluid.InitialVelocity;
					entry.Accel = vec3(
						fluid.UseSceneWind ? windDir.x * windAccelScale : 0.0f,
						-9.81f,
						fluid.UseSceneWind ? windDir.y * windAccelScale : 0.0f);
					entry.EmitterSpan = (std::max)({ fluid.EmitterHalfExtents.x, fluid.EmitterHalfExtents.z, 0.5f });
					entry.EnableCollider = fluid.EnableColliderCollision;

					f32 targetY = entry.VolumeCenter.y - entry.VolumeHalfExtents.y;
					if (viewCamera.environmentPadding[1] > 0.001f)
						targetY = (std::max)(targetY, viewCamera.environmentPadding[0]);
					if (waterHooks.SampleTerrainHeightWorld)
					{
						f32 terrY = 0.0f;
						const vec2 impactGuessXZ(entry.EmitWorld.x + entry.Vel0.x * 1.1f, entry.EmitWorld.z + entry.Vel0.z * 1.1f);
						if (waterHooks.SampleTerrainHeightWorld(registry, impactGuessXZ.x, impactGuessXZ.y, terrY) && std::isfinite(terrY))
							targetY = (std::max)(targetY, terrY);
					}
					const f32 dropH = (std::max)(entry.EmitWorld.y - targetY, 0.5f);
					const f32 vy0 = entry.Vel0.y;
					const f32 disc = vy0 * vy0 + 2.0f * 9.81f * dropH;
					entry.FallTime = std::clamp((vy0 + std::sqrt((std::max)(disc, 0.0f))) / 9.81f, 0.35f, 3.2f);
				}
				else if (entry.Strength > 0.005f)
				{
					// U2-4.4: 방출 중지 후 잔류 습윤 지수 건조 감쇠(시정수 5.5초)
					entry.Strength *= std::exp(-dt / 5.5f);
					if (entry.Strength < 0.01f)
						entry.Strength = 0.0f;
				}

				if (entry.Strength > 0.01f)
					activeFluidEntries.push_back(entry);
			}

			for (auto it = s_PbfWetnessCache.begin(); it != s_PbfWetnessCache.end(); )
			{
				if (it->first.ScenePtr == &scene && seenKeys.find(it->first) == seenKeys.end())
				{
					it->second.Strength *= std::exp(-(1.0f / 60.0f) / 5.5f);
					if (it->second.Strength < 0.01f)
					{
						it = s_PbfWetnessCache.erase(it);
						continue;
					}
					activeFluidEntries.push_back(it->second);
				}
				++it;
			}
		}

		for (const auto& entry : activeFluidEntries)
		{
			constexpr f32 kFracs[4] = { 0.08f, 0.40f, 0.72f, 1.00f };
			for (int s = 0; s < 4; ++s)
			{
				const f32 t = entry.FallTime * kFracs[s];
				const vec3 spinePt = entry.EmitWorld + entry.Vel0 * t + 0.5f * entry.Accel * (t * t);
				const f32 sprayRadius = (s == 3)
					? (entry.EmitterSpan * 1.75f + 4.2f)
					: (entry.EmitterSpan * (1.05f + 0.35f * kFracs[s]) + 2.1f);
				RainWetnessPatch sprayPatch{};
				sprayPatch.PositionAndStrength = vec4(spinePt, (s == 3 ? 0.98f : 0.92f) * entry.Strength);
				sprayPatch.NormalAndHold = vec4(0.0f, 0.0f, 0.0f, sprayRadius);
				pushPriorityPatch(sprayPatch);
			}

			if (!entry.EnableCollider)
				continue;

			// U2-4.4: 폭포 유로 내 활성 고체 콜라이더(바위 등)에 대해 법선·평면 두께 인지 방향성 접촉 패치(w < 0) 생성
			for (auto [colEnt, collider, colXf] : registry.view<const ColliderComponent, const WorldTransformComponent>().each())
			{
				if (!IsComponentEnabled(registry, colEnt, collider))
					continue;
				const auto* colFlag = registry.try_get<FlagComponent>(colEnt);
				if (colFlag && (!colFlag->IsActiveInHierarchy() || HasFlag(colFlag->effectiveFlags, EEntityFlag::Dead)))
					continue;

				const vec3 scale(
					glm::length(vec3(colXf.worldMatrix[0])),
					glm::length(vec3(colXf.worldMatrix[1])),
					glm::length(vec3(colXf.worldMatrix[2])));
				const f32 maxScale = (std::max)({ scale.x, scale.y, scale.z, 0.1f });
				const vec3 obsCenter = vec3(colXf.worldMatrix * vec4(collider.GetOffset(), 1.0f));
				const vec3 relVol = glm::abs(obsCenter - entry.VolumeCenter);
				if (relVol.x > entry.VolumeHalfExtents.x + 4.0f ||
					relVol.y > entry.VolumeHalfExtents.y + 4.0f ||
					relVol.z > entry.VolumeHalfExtents.z + 4.0f)
					continue;

				f32 obsRadius = 1.0f;
				std::visit([&](const auto& shape)
				{
					using T = std::decay_t<decltype(shape)>;
					if constexpr (std::is_same_v<T, BoxShape>)
						obsRadius = 0.5f * glm::length(shape.Size * scale);
					else if constexpr (std::is_same_v<T, SphereShape>)
						obsRadius = shape.Radius * maxScale;
					else if constexpr (std::is_same_v<T, CapsuleShape>)
						obsRadius = 0.5f * shape.Height * maxScale;
					else
						obsRadius = 1.5f * maxScale;
				}, collider.GetShape());
				obsRadius = std::clamp(obsRadius, 0.35f, 8.0f);

				f32 bestDistSq = std::numeric_limits<f32>::max();
				vec3 bestSpinePt = entry.EmitWorld;
				vec3 bestFlowDir(0.0f, -1.0f, 0.0f);
				for (int step = 0; step <= 8; ++step)
				{
					const f32 t = entry.FallTime * (static_cast<f32>(step) / 8.0f);
					const vec3 p = entry.EmitWorld + entry.Vel0 * t + 0.5f * entry.Accel * (t * t);
					const f32 dSq = glm::dot(obsCenter - p, obsCenter - p);
					if (dSq < bestDistSq)
					{
						bestDistSq = dSq;
						bestSpinePt = p;
						const vec3 v = entry.Vel0 + entry.Accel * t;
						bestFlowDir = (glm::length(v) > 1e-4f) ? glm::normalize(v) : vec3(0.0f, -1.0f, 0.0f);
					}
				}

				const f32 reach = obsRadius + entry.EmitterSpan + 2.2f;
				if (bestDistSq > reach * reach)
					continue;

				const vec3 toStream = bestSpinePt - obsCenter;
				const vec3 radialOut = (glm::length(toStream) > 1e-4f) ? glm::normalize(toStream) : -bestFlowDir;
				vec3 impactNormal = radialOut * 0.55f + (-bestFlowDir) * 0.45f;
				impactNormal = (glm::length(impactNormal) > 1e-4f) ? glm::normalize(impactNormal) : vec3(0.0f, 1.0f, 0.0f);

				const vec3 contactPos = obsCenter + impactNormal * (obsRadius * 0.55f);
				const f32 contactRadius = std::clamp(obsRadius * 1.25f + 0.85f, 1.1f, 6.5f);
				RainWetnessPatch solidPatch{};
				solidPatch.PositionAndStrength = vec4(contactPos, 0.98f * entry.Strength);
				solidPatch.NormalAndHold = vec4(impactNormal, -contactRadius);
				pushPriorityPatch(solidPatch);
			}
		}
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

	Engine::FoliageWindData CollectFoliageWind(Engine::Scene* scene, const Engine::WindComponent* wind)
	{
		Engine::FoliageWindData data{};
		if (!scene) return data;

		const auto& world = scene->GetRegistry();

		const auto bounded = [](f32 value, f32 maximum) { return std::isfinite(value) ? std::clamp(value, 0.0f, maximum) : 0.0f; };
		if (wind)
		{
			data.directionSpeedStrength = Engine::ReadSceneWindMotion(wind);
			data.gustTurbulenceCount = vec4(bounded(wind->GustFrequency, 8.0f), bounded(wind->GustStrength, 2.0f),
				bounded(wind->Turbulence, 1.0f), 0.0f);
		}

		uint32 count = 0u;
		for (auto [entity, interactor, transform] : world.view<const Engine::FoliageInteractorComponent, const Engine::WorldTransformComponent>().each())
		{
			if (!Engine::IsComponentEnabled(world, entity, interactor)) continue;
			const vec3 center(transform.worldMatrix[3]);
			const f32 radius = bounded(interactor.Radius, 20.0f);
			const f32 strength = bounded(interactor.Strength, 1.0f);
			if (radius <= 0.0f || strength <= 0.0f || !std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z)) continue;

			data.interactors[count] = vec4(center, radius);
			data.interactorStrengths[count >> 2u][count & 3u] = strength;
			++count;
			if (count == Engine::FoliageWindData::MaxInteractors) break;
		}
		data.gustTurbulenceCount.w = static_cast<f32>(count);
		return data;
	}

	// iWave 수직 미분 커널(Tessendorf 2004): 기호가 |k|인 연산자 √(−∇²)의 13×13 격자 근사. 대칭이라 (|i|, |j|) 7×7 값만 둔다(waterWakeCS).
	// 격자 기본 영역 [−π, π]²에서 |k|·exp(−σ|k|²)를 역변환하고(σ는 13×13 잘림 물결을 줄인다), 합을 0으로 맞춘 뒤(평균 수위가 떠오르지 않게)
	// k = 0.5 rad/텍셀에서 기호가 |k|가 되도록 배율을 맞춘다. 자체 확인에 실패하면 빈 커널을 돌려 항적 높이장을 끈다.
	std::array<f32, 52> BuildWaterWakeKernel()
	{
		constexpr int radius = 6;
		constexpr int samples = 96;
		constexpr double sigma = 0.1;
		const double pi = glm::pi<double>();
		double kernel[radius + 1][radius + 1]{};
		for (int i = 0; i <= radius; ++i)
		{
			for (int j = i; j <= radius; ++j)
			{
				// 짝함수라 (1/π²)∫∫[0,π]² S(k) cos(kx·i) cos(kz·j) dk, 중점 규칙.
				double sum = 0.0;
				for (int a = 0; a < samples; ++a)
				{
					const double kx = (a + 0.5) * pi / samples;
					for (int b = 0; b < samples; ++b)
					{
						const double kz = (b + 0.5) * pi / samples;
						const double k = std::sqrt(kx * kx + kz * kz);
						sum += k * std::exp(-sigma * k * k) * std::cos(kx * i) * std::cos(kz * j);
					}
				}
				kernel[i][j] = kernel[j][i] = sum / (samples * samples);
			}
		}
		const auto symbol = [&](double kx, double kz)
		{
			double value = 0.0;
			for (int i = -radius; i <= radius; ++i)
				for (int j = -radius; j <= radius; ++j)
					value += kernel[std::abs(i)][std::abs(j)] * std::cos(kx * i + kz * j);
			return value;
		};
		kernel[0][0] -= symbol(0.0, 0.0);
		const double scale = 0.5 / symbol(0.5, 0.0);

		// 자체 확인: 0.5~1.5 rad/텍셀(0.25 m 격자에서 파장 약 1~3 m)에서 기호가 |k|의 ±25% 안이고, 영역 어디서도 음수가 아니어야 한다(음수면 파가 지수로 자란다).
		// 13×13 커널은 합이 0이라 k → 0에서 기호가 |k|가 아니라 k²로 줄어든다(0.25 rad/텍셀에서 0.62배). 이 구간을 검사하면 늘 실패한다.
		// shortcut: 파장이 약 3 m(12텍셀)보다 긴 파는 실제보다 느려 짧게 그려진다(속력 2 m/s 이상 물체의 가로 파), 빠른 배가 어색하면 FFT 스펙트럼 방식으로 바꾼다.
		bool valid = std::isfinite(scale) && scale > 0.0;
		for (const double k : { 0.5, 1.0, 1.5 })
			valid = valid && std::abs(symbol(k, 0.0) * scale / k - 1.0) < 0.25;
		for (int a = 0; a <= 16 && valid; ++a)
			for (int b = 0; b <= 16 && valid; ++b)
				valid = symbol(a * pi / 16.0, b * pi / 16.0) * scale > -1.0e-3;
		std::array<f32, 52> result{};
		if (!valid)
		{
			ENGINE_LOG_WARN("Water wake kernel failed its dispersion check; wake simulation disabled.");
			return result;
		}
		for (int i = 0; i <= radius; ++i)
			for (int j = 0; j <= radius; ++j)
				result[i * 7 + j] = static_cast<f32>(kernel[i][j] * scale);
		return result;
	}

	std::mutex s_ActiveDeferredRenderersMutex;
	std::unordered_set<Engine::DeferredSceneRenderer*> s_ActiveDeferredRenderers;

	void OnSceneOpenedResetDeferredRenderers(Engine::Scene&)
	{
		Engine::DeferredSceneRenderer::ResetAllForSceneSwitch();
	}
}

Engine::DeferredSceneRenderer::~DeferredSceneRenderer()
{
	Free();
}

void Engine::DeferredSceneRenderer::Free()
{
	{
		std::lock_guard<std::mutex> lock(s_ActiveDeferredRenderersMutex);
		s_ActiveDeferredRenderers.erase(this);
		if (s_ActiveDeferredRenderers.empty())
			Engine::SceneDomainHooks::UnregisterSceneOpenedHook(&s_ActiveDeferredRenderers);
	}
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
	for (auto*& texture : m_WaterFoam.Textures)
		Safe_Release(texture);
	m_WaterFoam = {};
	for (auto*& texture : m_WaterWake.Textures)
		Safe_Release(texture);
	m_WaterWake = {};
	m_OceanFftSolver.Shutdown();
	m_OceanFftWindSpeed = -1.0f;
	m_OceanFftChoppiness = -1.0f;
	m_OceanFftPatchSize = -1.0f;
	m_OceanFftResolution = 0u;
	m_ShallowWaterSolver.Shutdown();
	m_SweCachedOrigin = vec2(0.0f);
	m_SweCachedExtent = vec2(0.0f);
	m_SweCachedGridSize = 0u;
	m_SweLastTime = 0.0;
	if (m_FoliageHiZ.ViewID != INVALID_PASS_ID && Engine::Renderer::IsCreated())
		Engine::Renderer::Get().ClearFoliageOcclusionHiZ(m_FoliageHiZ.ViewID);
	Safe_Release(m_WaterShoreSdf.Texture);
	m_WaterShoreSdf = {};
	m_RiverFlowField.Shutdown();
	m_WaterSplashSystem.Shutdown();
	m_WaterSplashLastTime = 0.0;
	m_WaterSplashActive = false;
	m_WaterSplashLastHadWork.store(false, std::memory_order_release);
	Safe_Release(m_FoliageHiZ.Texture);
	m_FoliageHiZ = {};
	if (m_FoliageTrail.ViewID != INVALID_PASS_ID && Engine::Renderer::IsCreated())
		Engine::Renderer::Get().ClearFoliageTrailMap(m_FoliageTrail.ViewID);
	for (auto*& texture : m_FoliageTrail.Textures)
		Safe_Release(texture);
	m_FoliageTrail = {};
	for (auto*& texture : m_WorldStamp.Textures)
		Safe_Release(texture);
	m_WorldStamp = {};
	for (auto*& buffer : m_LocalLightBuffer)
		Safe_Release(buffer);
	m_WeatherOcclusionPipeline = nullptr;
	m_WeatherOcclusionDepthValid = false;
	m_WeatherOcclusionLastBounds = vec4(0.0f);
	m_SsrPrevViewProj = mat4(1.0f);
	m_SsrPrevViewProjValid = false;
	m_WeatherMapDrift = vec2(0.0f);
	m_WeatherMapDriftLastTime = 0.0;
	m_WeatherMapDriftInitialized = false;
	m_LastGlobalParamScene = nullptr;
	m_LightingPipeline = nullptr;
	m_ParticleFluidManager.Shutdown();
	m_ParticleFluidActive = false;
	m_ReSTIRManager.Free();
	m_ReSTIRPrevInvViewProj = mat4(1.0f);
	m_ReSTIRPrevValid = false;
	m_VSMManager.Free();
	m_VsmFrameActive = false;
	m_VisibilityBufferRenderer.Free();
	m_VisBufFrameActive = false;
	m_VisBufRasterProduced = false;
	m_VisBufPrevValid = false;
	for (RenderPassID* pass : { &m_WeatherOcclusionPassID, &m_SssBlurPassID, &m_SssCompositePassID, &m_TemporalPassID, &m_TranslucentMotionPassID, &m_MotionPassID, &m_DecalPassID, &m_ForwardDecalPassID, &m_TranslucentDepthPassID, &m_LiquidSurfacePassID, &m_WaterSplashPassID, &m_OitAccumPassID, &m_OitCompositePassID, &m_ShadowTransmittancePassID, &m_VsmShadowPassID, &m_VisBufPassID, &m_DistortionWritePassID, &m_DistortionCompositePassID })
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
	removeTarget(m_WeatherOcclusionDepthName);
	removeTarget(m_SsrTargetName);
	m_SubsurfaceActive = false;
	m_AmbientSource = EAmbientSource::Unknown;
	removeTarget(m_TranslucentDepthTargetName);
	m_TranslucentDepthActive = false;
	removeTarget(m_LiquidSceneCopyTargetName);
	removeTarget(m_OitTargetName);
	m_OitActive = false;
	removeTarget(m_TranslucentShadowTargetName);
	m_TranslucentShadowActive = false;
	removeTarget(m_VsmPoolTargetName);
	removeTarget(m_VisBufTargetName);
	removeTarget(m_VisBufDepthName);
	for (auto& name : m_ReflectionTargetNames)
		removeTarget(name);
	removeTarget(m_WaterReflectionTargetName);
	m_ReflectionHistory.Reset();
	for (auto& name : m_TemporalTargetNames)
		removeTarget(name);
	ReleaseSharedProbeGICache(this);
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
	Safe_Release(m_GroundWetnessTexture);
}

void Engine::DeferredSceneRenderer::ResetSceneTemporalState()
{
	m_TemporalHistory.Reset();
	m_MotionHistory.Reset();
	m_PreviousMotionTime = 0.0f;
	m_TemporalJitterNDC = vec2(0.0f);
	m_ShadowHistory.Reset();
	m_ShadowHistoryLights = {};
	m_ReflectionHistory.Reset();
	m_AmbientOcclusionHistory.Reset();
	m_AmbientOcclusionHistoryPath = EAmbientOcclusionMode::Off;
	m_AmbientOcclusionPrevJitterNDC = vec2(0.0f);
	m_CloudTemporal.History.Reset();
	m_ProbeGISchedule.Reset();
	m_SsrPrevViewProj = mat4(1.0f);
	m_SsrPrevViewProjValid = false;
	m_WeatherOcclusionDepthValid = false;
	m_WeatherOcclusionLastBounds = vec4(0.0f);
	m_WeatherMapDrift = vec2(0.0f);
	m_WeatherMapDriftLastTime = 0.0;
	m_WeatherMapDriftInitialized = false;
	{
		std::lock_guard<std::mutex> lock(s_PbfWetnessCacheMutex);
		s_PbfWetnessCache.clear();
	}
	m_WaterFoam.Valid = false;
	m_WaterWake.Valid = false;
	m_WaterWake.DraftCount = 0;
	const bool needsWaterSolverFlush = (m_OceanFftSolver.GetDisplacementTexture() != nullptr) ||
		(m_ShallowWaterSolver.GetSurfaceTexture() != nullptr) ||
		m_RiverFlowField.IsActive() ||
		m_WaterSplashSystem.HasGpuResources();
	if (needsWaterSolverFlush && Engine::Renderer::IsCreated())
		Engine::Renderer::Get().FlushRenderThread();
	m_OceanFftSolver.Shutdown();
	m_OceanFftWindSpeed = -1.0f;
	m_OceanFftChoppiness = -1.0f;
	m_OceanFftPatchSize = -1.0f;
	m_OceanFftResolution = 0u;
	m_ShallowWaterSolver.Shutdown();
	m_SweCachedOrigin = vec2(0.0f);
	m_SweCachedExtent = vec2(0.0f);
	m_SweCachedGridSize = 0u;
	m_SweLastTime = 0.0;
	m_RiverFlowField.Shutdown();
	m_WaterSplashSystem.Shutdown();
	m_WaterSplashLastTime = 0.0;
	m_WaterSplashActive = false;
	m_WaterSplashLastHadWork.store(false, std::memory_order_release);
	m_FoliageTrail.Valid = false;
	m_WorldStamp.Valid = false;
	if (m_ParticleFluidManager.GetAllocatedSlotCount() > 0u)
	{
		if (Engine::Renderer::IsCreated())
			Engine::Renderer::Get().FlushRenderThread();
		m_ParticleFluidManager.Shutdown();
	}
	m_ParticleFluidActive = false;
	if (m_ReSTIRManager.HasGpuResources())
	{
		if (Engine::Renderer::IsCreated())
			Engine::Renderer::Get().FlushRenderThread();
		m_ReSTIRManager.ShutdownGPU();
	}
	m_ReSTIRManager.ResetHistory();
	m_ReSTIRPrevInvViewProj = mat4(1.0f);
	m_ReSTIRPrevValid = false;
	if (m_VSMManager.HasGpuResources() || m_VsmShadowPassID != INVALID_PASS_ID || !m_VsmPoolTargetName.empty())
	{
		if (Engine::Renderer::IsCreated())
		{
			Engine::Renderer::Get().FlushRenderThread();
			if (auto* rhi = Engine::Renderer::Get().GetRHI())
				rhi->WaitForGPU();
		}
		m_VSMManager.ShutdownGPU();
		if (m_VsmShadowPassID != INVALID_PASS_ID && Engine::RenderPassManager::IsCreated())
		{
			Engine::RenderPassManager::Get().RemoveRenderPass(m_VsmShadowPassID);
			m_VsmShadowPassID = INVALID_PASS_ID;
		}
		if (!m_VsmPoolTargetName.empty() && Engine::RenderTargetManager::IsCreated())
		{
			Engine::RenderTargetManager::Get().RemoveRenderTarget(m_VsmPoolTargetName);
			m_VsmPoolTargetName.clear();
		}
	}
	if (m_VSMManager.IsInitialized())
		m_VSMManager.ResetPool();
	m_VsmFrameActive = false;
	if (m_VisibilityBufferRenderer.HasGpuResources() || m_VisBufPassID != INVALID_PASS_ID ||
		!m_VisBufTargetName.empty() || !m_VisBufDepthName.empty())
	{
		if (Engine::Renderer::IsCreated())
		{
			Engine::Renderer::Get().FlushRenderThread();
			if (auto* rhi = Engine::Renderer::Get().GetRHI())
				rhi->WaitForGPU();
		}
		m_VisibilityBufferRenderer.ShutdownGPU();
		if (m_VisBufPassID != INVALID_PASS_ID && Engine::RenderPassManager::IsCreated())
		{
			Engine::RenderPassManager::Get().RemoveRenderPass(m_VisBufPassID);
			m_VisBufPassID = INVALID_PASS_ID;
		}
		if (Engine::RenderTargetManager::IsCreated())
		{
			if (!m_VisBufTargetName.empty())
				Engine::RenderTargetManager::Get().RemoveRenderTarget(m_VisBufTargetName);
			if (!m_VisBufDepthName.empty())
				Engine::RenderTargetManager::Get().RemoveRenderTarget(m_VisBufDepthName);
		}
		m_VisBufTargetName.clear();
		m_VisBufDepthName.clear();
	}
	m_VisibilityBufferRenderer.ResetSceneCache();
	m_VisBufPrevViewProj = mat4(1.0f);
	m_VisBufPrevValid = false;
	m_VisBufFrameActive = false;
	m_VisBufRasterProduced = false;
	m_LastGlobalParamScene = nullptr;
}

void Engine::DeferredSceneRenderer::ResetAllForSceneSwitch()
{
	std::vector<DeferredSceneRenderer*> snapshot;
	{
		std::lock_guard<std::mutex> lock(s_ActiveDeferredRenderersMutex);
		snapshot.assign(s_ActiveDeferredRenderers.begin(), s_ActiveDeferredRenderers.end());
	}
	for (DeferredSceneRenderer* renderer : snapshot)
	{
		if (renderer)
			renderer->ResetSceneTemporalState();
	}
	ReleaseSharedProbeGICache(nullptr);
	if (Engine::Renderer::IsCreated())
		Engine::Renderer::Get().ResetGlobalMaterialParams();
}

bool Engine::DeferredSceneRenderer::Initialize()
{
	m_LightingPipeline = nullptr;
	m_SkyIblCaptureShaderMissing = false;
	m_SkyViewShaderMissing = false;
	m_CloudTraceShaderMissing = false;
	m_CloudSunCacheShaderMissing = false;
	m_AerialPerspectiveShaderMissing = false;
	m_WaterRaytracedReflectionShaderMissing = false;
	m_TransmittanceLutUnavailable = false;
	m_MultipleScatteringLutUnavailable = false;
	m_SkyIblFilterShaderMissing = false;
	if (!CreateLightingPipeline())
		return false;
	{
		std::lock_guard<std::mutex> lock(s_ActiveDeferredRenderersMutex);
		const bool wasEmpty = s_ActiveDeferredRenderers.empty();
		s_ActiveDeferredRenderers.insert(this);
		if (wasEmpty)
			Engine::SceneDomainHooks::RegisterSceneOpenedHook(&s_ActiveDeferredRenderers, &OnSceneOpenedResetDeferredRenderers);
	}
	return true;
}

void Engine::DeferredSceneRenderer::Submit(const CameraBuffer& cameraBuffer, Scene* targetScene,
	const DeferredScenePassBindings& passes)
{
	using namespace Engine::DeferredSceneInputs;
	auto& rpm = Engine::RenderPassManager::Get();
	auto& renderer = Engine::Renderer::Get();

	Engine::Scene* sceneToQuery = targetScene;
	if (!sceneToQuery && Engine::SceneManager::IsCreated())
		sceneToQuery = Engine::SceneManager::Get().GetCurrentScene();
	const SceneEnvironment environment = sceneToQuery ? ResolveSceneEnvironment(sceneToQuery->GetRegistry()) : SceneEnvironment{};
	CameraBuffer viewCamera = cameraBuffer;
	viewCamera.foliageWind = passes.AcceptSceneMeshes ? CollectFoliageWind(sceneToQuery, environment.Wind) : FoliageWindData{};
	if (passes.AcceptSceneMeshes && m_FoliageTrail.Valid && m_FoliageTrail.Textures[m_FoliageTrail.WriteIndex ^ 1u])
	{
		viewCamera.foliageWind.trailOriginAndInvSpan = vec4(
			m_FoliageTrail.Origin.x, m_FoliageTrail.Origin.y, 1.0f / FoliageTrail::WorldSpan, 1.0f);
	}
	viewCamera.surfaceWetness = passes.AcceptSceneMeshes ? environment.SurfaceWetness : 0.0f;
	if (passes.AcceptSceneMeshes)
	{
		if (m_LastGlobalParamScene && sceneToQuery != m_LastGlobalParamScene)
		{
			Renderer::Get().ResetGlobalMaterialParams();
			m_WeatherMapDrift = vec2(0.0f);
			m_WeatherMapDriftInitialized = false;
		}
		m_LastGlobalParamScene = sceneToQuery;
		viewCamera.globalMaterialParams = Renderer::Get().GetGlobalMaterialParams();
	}
	else
	{
		viewCamera.globalMaterialParams.fill(vec4(0.0f));
	}
	viewCamera.worldStampBounds = vec4(0.0f);
	viewCamera.worldStampTextureIndex = RHI::INVALID_BINDLESS_INDEX;
	if (passes.AcceptSceneMeshes && m_WorldStamp.Valid && m_WorldStamp.LatestBindlessIndex != RHI::INVALID_BINDLESS_INDEX)
	{
		viewCamera.worldStampBounds = vec4(
			m_WorldStamp.Origin.x, m_WorldStamp.Origin.y, 1.0f / WorldStamp::WorldSpan, WorldStamp::TexelSize);
		viewCamera.worldStampTextureIndex = m_WorldStamp.LatestBindlessIndex;
	}
	viewCamera.weatherParams = vec4(0.0f);
	viewCamera.weatherMapParams = vec4(0.0f);
	if (passes.AcceptSceneMeshes)
	{
		const auto& w = environment.Weather;
		viewCamera.weatherParams = vec4(
			w.Accumulation,
			static_cast<f32>(w.AccumulationType),
			w.Rain,
			w.MinAltitude);
		if (w.UseWeatherMap && w.WeatherMapScale > 0.0f)
		{
			const vec2 windDir(viewCamera.foliageWind.directionSpeedStrength.x, viewCamera.foliageWind.directionSpeedStrength.y);
			const f32 driftSpeed = viewCamera.foliageWind.directionSpeedStrength.z * 0.35f;
			const double now = static_cast<double>(viewCamera.time);
			if (!m_WeatherMapDriftInitialized || now < m_WeatherMapDriftLastTime)
			{
				m_WeatherMapDriftLastTime = now;
				m_WeatherMapDriftInitialized = true;
			}
			else
			{
				const f32 dt = static_cast<f32>((std::clamp)(now - m_WeatherMapDriftLastTime, 0.0, 0.25));
				m_WeatherMapDrift += windDir * (driftSpeed * dt);
				// 누적 좌표가 과도하게 커져 float 정밀도가 떨어지지 않도록 타일 주기로 감싼다.
				m_WeatherMapDrift.x = std::fmod(m_WeatherMapDrift.x, w.WeatherMapScale);
				m_WeatherMapDrift.y = std::fmod(m_WeatherMapDrift.y, w.WeatherMapScale);
				m_WeatherMapDriftLastTime = now;
			}
			viewCamera.weatherMapParams = vec4(m_WeatherMapDrift.x, m_WeatherMapDrift.y, 1.0f / w.WeatherMapScale, w.WeatherMapContrast);
		}
		const bool needOcclusion = (w.Accumulation > 0.001f || w.Rain > 0.01f || environment.SurfaceWetness > 0.01f);
		SubmitWeatherOcclusionPass(viewCamera, passes, sceneToQuery, needOcclusion, viewCamera);
	}
	viewCamera.rainWetnessCount = 0;
	viewCamera.groundWetnessCenterAndWidth = vec4(0.0f);
	viewCamera.groundWetnessTextureIndex = RHI::INVALID_BINDLESS_INDEX;
	if (passes.AcceptSceneMeshes && environment.Weather.UseImpactWetness && sceneToQuery)
	{
		if (const auto* grid = sceneToQuery->GetRegistry().ctx().find<GroundWetnessGrid>();
			grid && grid->CenterAndWidth.w > 0.0f && renderer.GetRHI() && renderer.GetRHI()->GetCapabilities().SupportsAdvancedDeferredPasses)
		{
			if (auto* rhi = renderer.GetRHI())
			{
				RHITextureDesc desc{};
				desc.width = GroundWetnessGrid::Side;
				desc.height = GroundWetnessGrid::Side;
				desc.mipLevels = 1;
				desc.arraySize = 1;
				desc.format = ETextureFormat::R32_FLOAT;
				desc.dimension = ETextureDimension::Texture2D;
				desc.usage = ETextureUsage::Sampler;
				desc.data = const_cast<vec4*>(grid->Water.data());
				desc.dataSize = static_cast<uint32>(sizeof(grid->Water));
				if (!m_GroundWetnessTexture)
					m_GroundWetnessTexture = rhi->CreateTexture(desc);
				else
					(void)rhi->UploadTextureData(m_GroundWetnessTexture, desc);
				if (m_GroundWetnessTexture)
				{
					const uint32 idx = rhi->GetBindlessIndex(m_GroundWetnessTexture);
					if (idx != RHI::INVALID_BINDLESS_INDEX)
					{
						viewCamera.groundWetnessCenterAndWidth = grid->CenterAndWidth;
						viewCamera.groundWetnessTextureIndex = idx;
					}
				}
			}
		}
		if (const auto* wetness = ReadRainImpactWetness(sceneToQuery->GetRegistry()))
		{
			viewCamera.rainWetnessCount = wetness->Count;
			viewCamera.rainWetnessPatches = wetness->Patches;
		}
	}
	if (passes.AcceptSceneMeshes && sceneToQuery)
	{
		PopulateWaterAndFluidContactWetness(*sceneToQuery, viewCamera);
	}
	Engine::SkyAtmosphereData skyData = BuildSkyAtmosphereData(environment, viewCamera.foliageWind);
	RHITexture* transmittanceLut = nullptr;
	RHITexture* multipleScatteringLut = nullptr;
	if (environment.Sky && environment.Sky->EnableTransmittanceLut && !m_TransmittanceLutUnavailable &&
		renderer.GetRHI() && renderer.GetRHI()->GetCapabilities().SupportsCompute && renderer.GetRHI()->GetCapabilities().SupportsStorageTextures)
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
	{
		m_ReflectionHistory.Reset();
		if (!m_WaterReflectionTargetName.empty() && Engine::RenderTargetManager::IsCreated())
		{
			Engine::RenderTargetManager::Get().RemoveRenderTarget(m_WaterReflectionTargetName);
			m_WaterReflectionTargetName.clear();
		}
	}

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
		renderer.RegisterShadowPassForView(shadowPass, viewCamera, passes.Geometry, passes.AcceptSceneMeshes);
	SubmitTranslucentShadowMap(shadowPass, viewCamera, passes);
	SubmitVirtualShadowMapPass(shadowPass, viewCamera, sceneToQuery, passes);

	auto* pointShadowPass = rpm.GetRenderPassByID(passes.PointShadow);
	if (pointShadowPass)
		pointShadowPass->SetSkipsRaytracedShadowCasters(raytracedLights.Contains(shadowLights.PointLight));
	if (pointShadowPass && pointShadowPass->IsEnabled())
		renderer.RegisterShadowPassForView(pointShadowPass, viewCamera, passes.Geometry, passes.AcceptSceneMeshes);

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
		(void)EnsureLiquidSurfacePass(passes.ForwardTransparent, colorName);
		(void)EnsureWaterSplashPass(passes.ForwardTransparent, colorName);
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

	// 2-0. Q6-A Visibility Buffer: 메시렛 GPU 컬링 + 단일 DrawIndexedInstancedIndirect R32_UINT 래스터 (기본 꺼짐, 0 VRAM / 0 ms)
	SubmitVisibilityBufferPass(sceneCamera, passes);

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
		forwardTransPass->SetPassTexture(MAX_MATERIAL_TEXTURE_SLOTS + 4,
			forwardTransPass->HasPrePassDepthCopy() ? forwardTransPass->GetPrePassDepthCopyDest() : passes.LightingInputs[4]);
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
			pass->SetPassSampledTexture(SkyViewSlot, nullptr);
			pass->SetPassSampledTexture(WaterFoamHistorySlot, nullptr);
			pass->SetPassSampledTexture(WaterWakeSlot, nullptr);
			pass->SetPassSampledTexture(WaterRaytracedReflectionSlot, nullptr);
			if (pass->IsEnabled())
				pass->SetPassConstantStruct(3, waterData);
		}
	}

	// 3-0-1. 반투명 메시 위의 데칼. 2-1에서 모은 데칼 목록을 그대로 쓴다.
	SubmitForwardDecalPass(sceneCamera, passes);

	// 3-0-2. Pre-TAA 3D 입자 액체 활성 여부를 먼저 결정해 TranslucentDepth가 같은 프레임에 준비되도록 한다.
	m_ParticleFluidActive = sceneToQuery && passes.AcceptSceneMeshes &&
		!SelectActiveParticleFluidEntities(sceneToQuery->GetRegistry(), sceneCamera.cameraPosition, PBF_MAX_ACTIVE_VOLUMES).empty();

	// 3-0-3. 피사계 심도·3D 액체용 반투명 깊이. 반투명 패스가 끝난 뒤 같은 정렬 순서로 다시 그린다.
	SubmitTranslucentDepthPass(sceneCamera, passes);

	// 3-0-4. Pre-TAA 3D 입자 액체(SDF/SSFR + CoreSheet + Whitewater). TranslucentDepth 뒤, Distortion·TAA 앞에 실행한다.
	// Feature (6): Opt-In Hero Fluid CVar 전파 (기본 모두 OFF = 0 VRAM / 0 ms)
	{
		auto& console = ConsoleRegistry::Get();
		m_ParticleFluidManager.SetHeroAnisotropicSsfrEnabled(console.GetBool("r.Fluid.HeroAnisotropicSsfr", false));
		m_ParticleFluidManager.SetHeroLocalFlipApicEnabled(console.GetBool("r.Fluid.HeroLocalFlipApic", false));
		m_ParticleFluidManager.SetHeroHighResSdf128Enabled(console.GetBool("r.Fluid.HeroHighResSdf128", false));
		m_ParticleFluidManager.SetHeroFlipRatio(console.GetFloat("r.Fluid.HeroFlipRatio", 0.95f));
	}
	SubmitLiquidSurfacePass(sceneCamera, sceneToQuery, passes);

	// 3-1. 앰비언트 오클루전 방식. 쓰기 텍스처가 필요한 Compute라 DirectX12만 지원하고, 독립 프리뷰와 직교 카메라는 제외한다.
	const EAmbientOcclusionMode requestedOcclusion = ResolveAmbientOcclusion(m_AmbientOcclusionOverrides);
	EAmbientOcclusionMode ambientOcclusion = EAmbientOcclusionMode::Off;
	if (requestedOcclusion != EAmbientOcclusionMode::Off && sceneToQuery && lightingPass && lightingPass->IsEnabled() && passes.AcceptSceneMeshes &&
		SupportsScreenSpaceAmbientOcclusion(cameraBuffer.projMatrix) && renderer.GetRHI() &&
		renderer.GetRHI()->GetCapabilities().SupportsCompute && renderer.GetRHI()->GetCapabilities().SupportsStorageTextures)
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
		SubmitWaterSplashPass(sceneCamera, environment, skyData, passes);
	}
	else
	{
		m_CloudTemporal.History.Reset();
		m_SsrPrevViewProjValid = false;
		m_WaterView = {}; // 조명 패스가 없으면 대기 패스는 고정 계수 수중 경로로 돌아간다.
		m_WaterSplashActive = false;
		if (m_WaterSplashPassID != INVALID_PASS_ID)
		{
			if (auto* splashPass = rpm.GetRenderPassByID(m_WaterSplashPassID))
				splashPass->SetEnabled(false);
		}
	}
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
		skyData.Cloud.WeatherEvolutionStrength = std::isfinite(cloud.WeatherEvolutionStrength)
			? std::clamp(cloud.WeatherEvolutionStrength, 0.0f, 1.0f) : 0.35f;
		skyData.Cloud.WindShearStrength = std::isfinite(cloud.WindShearStrength)
			? std::clamp(cloud.WindShearStrength, 0.0f, 2.0f) : 0.25f;
		skyData.Cloud.CloudAlbedo = cloud.CloudAlbedo;
		skyData.Cloud.ExtinctionFactor = cloud.ExtinctionFactor;
		skyData.Cloud.PowderExtinction = cloud.PowderExtinction;

		// 날씨 강수(비·눈보라·화산재)에 따라 구름을 묵직한 먹구름·설운·화산재 암운 톤으로 연동한다.
		const f32 rainStorm = std::clamp(environment.Weather.Rain, 0.0f, 1.0f);
		const f32 snowStorm = std::clamp(environment.Weather.Snow, 0.0f, 1.0f);
		const f32 ashStorm = std::clamp(environment.Weather.Ash, 0.0f, 1.0f);
		if (rainStorm > 0.001f)
		{
			skyData.Cloud.CloudAlbedo = glm::mix(skyData.Cloud.CloudAlbedo, cloud.CloudAlbedo * vec3(0.45f, 0.49f, 0.56f), rainStorm);
			skyData.Cloud.ExtinctionFactor *= 1.0f + 0.55f * rainStorm;
			skyData.Cloud.AmbientOcclusionStrength = std::max(skyData.Cloud.AmbientOcclusionStrength, 0.35f * rainStorm);
		}
		if (snowStorm > 0.001f)
		{
			skyData.Cloud.CloudAlbedo = glm::mix(skyData.Cloud.CloudAlbedo, cloud.CloudAlbedo * vec3(0.68f, 0.72f, 0.78f), snowStorm);
			skyData.Cloud.ExtinctionFactor *= 1.0f + 0.25f * snowStorm;
		}
		if (ashStorm > 0.001f)
		{
			skyData.Cloud.CloudAlbedo = glm::mix(skyData.Cloud.CloudAlbedo, cloud.CloudAlbedo * vec3(0.28f, 0.26f, 0.25f), ashStorm);
			skyData.Cloud.ExtinctionFactor *= 1.0f + 0.75f * ashStorm;
			skyData.Cloud.AmbientOcclusionStrength = std::max(skyData.Cloud.AmbientOcclusionStrength, 0.45f * ashStorm);
		}
	}

	return skyData;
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

Engine::RHITexture* Engine::DeferredSceneRenderer::UpdateWaterFoamHistory(RHI& rhi, RHIPipeline& pipeline, const void* waterLighting,
	uint32 waterLightingSize, const vec2& wind, const vec3& cameraPosition, double frameTime, const vec4* wakeSources,
	uint32 wakeSourceCount, vec4& outParams, RHITexture* waterImpactMap, const vec4& waterImpactBounds)
{
	// 1024 텍셀 × 0.25 m = 카메라 주변 256 m(반경 128 m). 근접 0.25 m 해상도를 유지하면서 원거리에서도 폭포 플룸·항적 거품이 유지된다.
	// shortcut: 범위·해상도·수명·표류 속도가 상수다, 바다 크기나 풍속에 맞춰야 하면 OceanWavesComponent 값으로 옮긴다.
	constexpr uint32 resolution = 1024;
	constexpr f32 texelSize = 0.25f;
	constexpr f32 lifetime = 3.0f;
	constexpr f32 wakeLifetime = 8.0f;
	constexpr f32 driftSpeed = 0.3f; // 거품 무늬 두 층의 표류(0.25·0.4 m/s)와 맞춘 값
	constexpr f32 fadeRate = 0.05f;  // 초당 선형 감소(덮임 1이 항적은 약 8초, 마루 접힘은 약 4.5초 뒤 0)
	outParams = vec4(0.0f);

	auto& state = m_WaterFoam;
	for (auto*& texture : state.Textures)
	{
		if (texture)
			continue;
		RHITextureDesc desc{};
		desc.width = resolution;
		desc.height = resolution;
		desc.format = ETextureFormat::R16G16B16A16_FLOAT;
		desc.dimension = ETextureDimension::Texture2D;
		desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
		texture = rhi.CreateTexture(desc);
		if (!texture)
			return nullptr;
		state.Valid = false;
	}

	// 시간이 되돌아가거나(재생 재시작) 크게 건너뛰면 이력을 버린다. 멈춰 있으면(dt 0) 감쇠도 멈춘다.
	const double dt = frameTime - state.Time;
	const bool historyValid = state.Valid && dt >= 0.0 && dt < 1.0;
	const f32 step = historyValid ? static_cast<f32>(dt) : 0.0f;
	const vec2 windDirection = glm::length(wind) > 1.0e-4f ? glm::normalize(wind) : vec2(1.0f, 0.0f);
	const vec2 drift = (historyValid ? state.Drift : vec2(0.0f)) + windDirection * (driftSpeed * step);
	const f32 half = 0.5f * static_cast<f32>(resolution) * texelSize;
	const vec2 origin = glm::floor((vec2(cameraPosition.x, cameraPosition.z) - drift - half) / texelSize) * texelSize;

	struct Params
	{
		vec2 Origin;
		int32 Shift[2];
		f32 TexelSize;
		f32 Time;
		f32 Decay;
		uint32 HistoryValid;
		uint32 WakeSourceCount;
		f32 WakeDecay;
		f32 FadeStep;
		f32 Padding;
		vec4 WakeSources[DeferredSceneInputs::WaterWakeSourceVectors * DeferredSceneInputs::MaxWaterWakeSources];
		vec4 ImpactBounds;
	} params{};
	static_assert(sizeof(Params) == 48 + 48 * DeferredSceneInputs::MaxWaterWakeSources + 16);
	params.Origin = origin + drift; // 셰이더는 정지 XZ로 파도를 평가한다
	params.Shift[0] = static_cast<int32>(std::lround((origin.x - state.Origin.x) / texelSize));
	params.Shift[1] = static_cast<int32>(std::lround((origin.y - state.Origin.y) / texelSize));
	params.TexelSize = texelSize;
	params.Time = static_cast<f32>(frameTime);
	params.Decay = std::exp(-step / lifetime);
	params.HistoryValid = historyValid ? 1u : 0u;
	params.WakeSourceCount = wakeSources ? (std::min)(wakeSourceCount, DeferredSceneInputs::MaxWaterWakeSources) : 0u;
	params.WakeDecay = std::exp(-step / wakeLifetime);
	params.FadeStep = fadeRate * step;
	for (uint32 i = 0; i < DeferredSceneInputs::WaterWakeSourceVectors * params.WakeSourceCount; ++i)
		params.WakeSources[i] = wakeSources[i];
	const bool hasImpact = waterImpactMap != nullptr && waterImpactBounds.z > 0.0f;
	params.ImpactBounds = hasImpact ? waterImpactBounds : vec4(0.0f);

	RHITexture* previous = state.Textures[state.WriteIndex ^ 1u];
	RHITexture* output = state.Textures[state.WriteIndex];
	rhi.BeginPassMetrics(L"WaterFoamHistory");
	const bool updated = IsSuccess(rhi.BindPipeline(&pipeline)) &&
		IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 2)) &&
		IsSuccess(rhi.BindConstantBuffer(waterLighting, waterLightingSize, 3)) &&
		IsSuccess(rhi.BindTexture(previous, DeferredSceneInputs::WaterFoamHistorySlot)) &&
		(!hasImpact || IsSuccess(rhi.BindTexture(waterImpactMap, DeferredSceneInputs::WaterImpactMapSlot))) &&
		IsSuccess(rhi.BindComputeStorageTexture(output, 0)) &&
		IsSuccess(rhi.Dispatch((resolution + 7) / 8, (resolution + 7) / 8, 1));
	(void)rhi.BindTexture(nullptr, DeferredSceneInputs::WaterFoamHistorySlot);
	if (hasImpact)
		(void)rhi.BindTexture(nullptr, DeferredSceneInputs::WaterImpactMapSlot);
	(void)rhi.BindComputeStorageTexture(nullptr, 0);
	rhi.EndPassMetrics();
	if (!updated)
	{
		state.Valid = false;
		return nullptr;
	}

	state.Valid = true;
	state.Origin = origin;
	state.Drift = drift;
	state.Time = frameTime;
	state.WriteIndex ^= 1u;
	outParams = vec4(params.Origin, static_cast<f32>(resolution) * texelSize, params.Time);
	return output;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::UpdateFoliageHiZ(RHI& rhi, RHIPipeline& pipeline,
	RHITexture* positionTexture, const mat4& viewProj, RenderPassID viewID)
{
	if (!positionTexture || !rhi.GetCapabilities().SupportsCompute)
		return nullptr;

	const uint32 srcW = positionTexture->GetWidth();
	const uint32 srcH = positionTexture->GetHeight();
	if (srcW == 0u || srcH == 0u)
		return nullptr;

	const uint32 dstW = (srcW + 7u) / 8u;
	const uint32 dstH = (srcH + 7u) / 8u;
	if (!m_FoliageHiZ.Texture || m_FoliageHiZ.Width != dstW || m_FoliageHiZ.Height != dstH)
	{
		if (m_FoliageHiZ.ViewID != INVALID_PASS_ID && Engine::Renderer::IsCreated())
			Engine::Renderer::Get().ClearFoliageOcclusionHiZ(m_FoliageHiZ.ViewID);
		Safe_Release(m_WaterShoreSdf.Texture);
	m_WaterShoreSdf = {};
	Safe_Release(m_FoliageHiZ.Texture);
		m_FoliageHiZ = {};

		RHITextureDesc desc{};
		desc.width = dstW;
		desc.height = dstH;
		desc.format = ETextureFormat::R32_FLOAT;
		desc.dimension = ETextureDimension::Texture2D;
		desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
		m_FoliageHiZ.Texture = rhi.CreateTexture(desc);
		if (!m_FoliageHiZ.Texture)
			return nullptr;
		m_FoliageHiZ.Width = dstW;
		m_FoliageHiZ.Height = dstH;
	}
	m_FoliageHiZ.ViewID = viewID;

	struct HiZBuildConstants
	{
		mat4 ViewProj;
		glm::uvec4 Dimensions;
	};
	HiZBuildConstants cb{ viewProj, glm::uvec4(srcW, srcH, dstW, dstH) };

	EResult status = rhi.BindPipeline(&pipeline);
	if (status == EResult::Success) status = rhi.BindTexture(positionTexture, MAX_MATERIAL_TEXTURE_SLOTS + 0);
	if (status == EResult::Success) status = rhi.BindComputeStorageTexture(m_FoliageHiZ.Texture, 0, 0);
	if (status == EResult::Success) status = rhi.BindConstantBuffer(&cb, sizeof(cb), 2);
	if (status == EResult::Success) status = rhi.Dispatch((dstW + 7u) / 8u, (dstH + 7u) / 8u, 1u);
	if (status == EResult::Success) status = rhi.ResourceBarrierUAV(m_FoliageHiZ.Texture);
	rhi.BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
	rhi.InvalidatePipelineBinding(&pipeline);
	return status == EResult::Success ? m_FoliageHiZ.Texture : nullptr;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::UpdateFoliageTrail(RHI& rhi, RHIPipeline& pipeline,
	const vec3& cameraPosition, double frameTime, const FoliageWindData& windData, RenderPassID viewID)
{
	if (!rhi.GetCapabilities().SupportsCompute)
		return nullptr;

	constexpr uint32 resolution = FoliageTrail::Resolution;
	constexpr f32 texelSize = FoliageTrail::TexelSize;
	constexpr f32 worldSpan = FoliageTrail::WorldSpan;
	constexpr f32 recoverySeconds = 6.0f;
	constexpr double idleTimeout = 20.0;

	const uint32 interactorCount = (std::min)(static_cast<uint32>(windData.gustTurbulenceCount.w), FoliageWindData::MaxInteractors);
	if (interactorCount > 0u)
		m_FoliageTrail.LastActiveTime = frameTime;

	// 인터랙터가 없고 기존 자국도 충분히 복원되었으면 디스패치를 생략한다(Idle GPU 비용 0).
	if (interactorCount == 0u && (!m_FoliageTrail.Valid || (frameTime - m_FoliageTrail.LastActiveTime) > idleTimeout))
	{
		if (m_FoliageTrail.Valid)
		{
			m_FoliageTrail.Valid = false;
			if (m_FoliageTrail.ViewID != INVALID_PASS_ID && Engine::Renderer::IsCreated())
				Engine::Renderer::Get().ClearFoliageTrailMap(m_FoliageTrail.ViewID);
		}
		return nullptr;
	}

	if (!m_FoliageTrail.Textures[0] || !m_FoliageTrail.Textures[1])
	{
		for (auto*& texture : m_FoliageTrail.Textures)
			Safe_Release(texture);
		RHITextureDesc desc{};
		desc.width = resolution;
		desc.height = resolution;
		desc.format = ETextureFormat::R16G16B16A16_FLOAT;
		desc.dimension = ETextureDimension::Texture2D;
		desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
		m_FoliageTrail.Textures[0] = rhi.CreateTexture(desc);
		m_FoliageTrail.Textures[1] = rhi.CreateTexture(desc);
		if (!m_FoliageTrail.Textures[0] || !m_FoliageTrail.Textures[1])
		{
			for (auto*& texture : m_FoliageTrail.Textures)
				Safe_Release(texture);
			return nullptr;
		}
		m_FoliageTrail.WriteIndex = 0u;
		m_FoliageTrail.Valid = false;
	}

	const vec2 rawOrigin(cameraPosition.x - worldSpan * 0.5f, cameraPosition.z - worldSpan * 0.5f);
	const glm::ivec2 newTexelOrigin(
		static_cast<int32>(std::floor(rawOrigin.x / texelSize)),
		static_cast<int32>(std::floor(rawOrigin.y / texelSize)));
	const vec2 snappedOrigin(static_cast<f32>(newTexelOrigin.x) * texelSize, static_cast<f32>(newTexelOrigin.y) * texelSize);

	glm::ivec2 shift(0, 0);
	f32 dt = 1.0f / 60.0f;
	bool historyValid = m_FoliageTrail.Valid;
	if (historyValid)
	{
		const glm::ivec2 oldTexelOrigin(
			static_cast<int32>(std::round(m_FoliageTrail.Origin.x / texelSize)),
			static_cast<int32>(std::round(m_FoliageTrail.Origin.y / texelSize)));
		shift = newTexelOrigin - oldTexelOrigin;
		if (std::abs(shift.x) >= static_cast<int32>(resolution) || std::abs(shift.y) >= static_cast<int32>(resolution))
			historyValid = false;
		const double elapsed = frameTime - m_FoliageTrail.Time;
		if (elapsed < 0.0 || elapsed > 1.0)
			dt = 1.0f / 60.0f;
		else
			dt = static_cast<f32>(elapsed);
	}

	struct FoliageTrailParams
	{
		vec2 Origin;
		glm::ivec2 Shift;
		f32 TexelSize;
		f32 Decay;
		uint32 HistoryValid;
		uint32 InteractorCount;
		vec4 Interactors[FoliageWindData::MaxInteractors];
		vec4 InteractorStrengths[2];
	};
	FoliageTrailParams cb{};
	cb.Origin = snappedOrigin;
	cb.Shift = shift;
	cb.TexelSize = texelSize;
	cb.Decay = std::exp(-dt / recoverySeconds);
	cb.HistoryValid = historyValid ? 1u : 0u;
	cb.InteractorCount = interactorCount;
	for (uint32 i = 0u; i < FoliageWindData::MaxInteractors; ++i)
		cb.Interactors[i] = windData.interactors[i];
	cb.InteractorStrengths[0] = windData.interactorStrengths[0];
	cb.InteractorStrengths[1] = windData.interactorStrengths[1];

	RHITexture* prevTex = m_FoliageTrail.Textures[m_FoliageTrail.WriteIndex ^ 1u];
	RHITexture* outTex = m_FoliageTrail.Textures[m_FoliageTrail.WriteIndex];

	EResult status = rhi.BindPipeline(&pipeline);
	if (status == EResult::Success) status = rhi.BindTexture(historyValid ? prevTex : nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
	if (status == EResult::Success) status = rhi.BindComputeStorageTexture(outTex, 0, 0);
	if (status == EResult::Success) status = rhi.BindConstantBuffer(&cb, sizeof(cb), 2);
	if (status == EResult::Success) status = rhi.Dispatch((resolution + 15u) / 16u, (resolution + 15u) / 16u, 1u);
	if (status == EResult::Success) status = rhi.ResourceBarrierUAV(outTex);
	rhi.BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
	rhi.InvalidatePipelineBinding(&pipeline);

	if (status != EResult::Success)
		return nullptr;

	m_FoliageTrail.Origin = snappedOrigin;
	m_FoliageTrail.Time = frameTime;
	m_FoliageTrail.Valid = true;
	m_FoliageTrail.ViewID = viewID;
	m_FoliageTrail.WriteIndex ^= 1u;
	return outTex;
}

Engine::RHITexture* Engine::DeferredSceneRenderer::UpdateWorldStampMap(RHI& rhi, RHIPipeline& pipeline,
	const vec3& cameraPosition, double frameTime, const FoliageWindData& windData, f32 weatherAccumulation)
{
	if (!rhi.GetCapabilities().SupportsCompute || !rhi.GetCapabilities().SupportsBindlessResources)
		return nullptr;

	constexpr uint32 resolution = WorldStamp::Resolution;
	constexpr f32 texelSize = WorldStamp::TexelSize;
	constexpr f32 worldSpan = WorldStamp::WorldSpan;
	constexpr double idleTimeout = 30.0;

	std::array<vec4, WorldStamp::MaxStamps> stampPosRadius{};
	std::array<vec4, WorldStamp::MaxStamps> stampDepthRim{};
	uint32 stampCount = 0u;

	if (Engine::Renderer::IsCreated())
	{
		for (const auto& s : Engine::Renderer::Get().GetWorldStamps())
		{
			if (stampCount >= WorldStamp::MaxStamps) break;
			stampPosRadius[stampCount] = vec4(s.position, s.radius);
			stampDepthRim[stampCount] = vec4(s.depth, s.rim, 0.0f, 0.0f);
			++stampCount;
		}
	}

	const uint32 interactorCount = (std::min)(static_cast<uint32>(windData.gustTurbulenceCount.w), FoliageWindData::MaxInteractors);
	for (uint32 i = 0u; i < interactorCount && stampCount < WorldStamp::MaxStamps; ++i)
	{
		const vec4& interactor = windData.interactors[i];
		const f32 strength = std::clamp(windData.interactorStrengths[i >> 2u][i & 3u], 0.0f, 1.0f);
		if (interactor.w <= 0.0f || strength <= 0.0f) continue;
		stampPosRadius[stampCount] = interactor;
		stampDepthRim[stampCount] = vec4(strength, 0.45f * strength, 0.0f, 0.0f);
		++stampCount;
	}

	if (stampCount > 0u)
		m_WorldStamp.LastActiveTime = frameTime;

	f32 refillRate = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetWorldStampRefillRate() : 0.0f;
	if (refillRate <= 0.0f && weatherAccumulation > 0.1f)
		refillRate = 0.025f * weatherAccumulation;

	if (stampCount == 0u && (!m_WorldStamp.Valid || (refillRate > 0.0f && (frameTime - m_WorldStamp.LastActiveTime) > idleTimeout)))
	{
		m_WorldStamp.Valid = false;
		m_WorldStamp.LatestBindlessIndex = RHI::INVALID_BINDLESS_INDEX;
		return nullptr;
	}

	if (!m_WorldStamp.Textures[0] || !m_WorldStamp.Textures[1])
	{
		for (auto*& texture : m_WorldStamp.Textures)
			Safe_Release(texture);
		RHITextureDesc desc{};
		desc.width = resolution;
		desc.height = resolution;
		desc.format = ETextureFormat::R16G16_FLOAT;
		desc.dimension = ETextureDimension::Texture2D;
		desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
		m_WorldStamp.Textures[0] = rhi.CreateTexture(desc);
		m_WorldStamp.Textures[1] = rhi.CreateTexture(desc);
		if (!m_WorldStamp.Textures[0] || !m_WorldStamp.Textures[1])
		{
			for (auto*& texture : m_WorldStamp.Textures)
				Safe_Release(texture);
			m_WorldStamp.Valid = false;
			m_WorldStamp.LatestBindlessIndex = RHI::INVALID_BINDLESS_INDEX;
			return nullptr;
		}
		m_WorldStamp.WriteIndex = 0u;
		m_WorldStamp.Valid = false;
		m_WorldStamp.LatestBindlessIndex = RHI::INVALID_BINDLESS_INDEX;
	}

	const vec2 rawOrigin(cameraPosition.x - worldSpan * 0.5f, cameraPosition.z - worldSpan * 0.5f);
	const glm::ivec2 newTexelOrigin(
		static_cast<int32>(std::floor(rawOrigin.x / texelSize)),
		static_cast<int32>(std::floor(rawOrigin.y / texelSize)));
	const vec2 snappedOrigin(static_cast<f32>(newTexelOrigin.x) * texelSize, static_cast<f32>(newTexelOrigin.y) * texelSize);

	glm::ivec2 shift(0, 0);
	f32 dt = 1.0f / 60.0f;
	bool historyValid = m_WorldStamp.Valid;
	if (historyValid)
	{
		const glm::ivec2 oldTexelOrigin(
			static_cast<int32>(std::round(m_WorldStamp.Origin.x / texelSize)),
			static_cast<int32>(std::round(m_WorldStamp.Origin.y / texelSize)));
		shift = newTexelOrigin - oldTexelOrigin;
		if (std::abs(shift.x) >= static_cast<int32>(resolution) || std::abs(shift.y) >= static_cast<int32>(resolution))
			historyValid = false;
		const double elapsed = frameTime - m_WorldStamp.Time;
		if (elapsed >= 0.0 && elapsed <= 1.0)
			dt = static_cast<f32>(elapsed);
	}

	if (stampCount == 0u && historyValid && refillRate <= 0.0f && shift.x == 0 && shift.y == 0)
	{
		m_WorldStamp.Time = frameTime;
		return m_WorldStamp.Textures[m_WorldStamp.WriteIndex ^ 1u];
	}

	struct WorldStampParams
	{
		vec2 Origin;
		glm::ivec2 Shift;
		f32 TexelSize;
		f32 RefillFactor;
		uint32 HistoryValid;
		uint32 StampCount;
		std::array<vec4, WorldStamp::MaxStamps> StampPosRadius;
		std::array<vec4, WorldStamp::MaxStamps> StampDepthRim;
	};
	WorldStampParams cb{};
	cb.Origin = snappedOrigin;
	cb.Shift = shift;
	cb.TexelSize = texelSize;
	cb.RefillFactor = refillRate > 0.0f ? std::exp(-dt * refillRate) : 1.0f;
	cb.HistoryValid = historyValid ? 1u : 0u;
	cb.StampCount = stampCount;
	cb.StampPosRadius = stampPosRadius;
	cb.StampDepthRim = stampDepthRim;

	RHITexture* prevTex = m_WorldStamp.Textures[m_WorldStamp.WriteIndex ^ 1u];
	RHITexture* outTex = m_WorldStamp.Textures[m_WorldStamp.WriteIndex];

	EResult status = rhi.BindPipeline(&pipeline);
	if (status == EResult::Success) status = rhi.BindTexture(historyValid ? prevTex : nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
	if (status == EResult::Success) status = rhi.BindComputeStorageTexture(outTex, 0, 0);
	if (status == EResult::Success) status = rhi.BindConstantBuffer(&cb, sizeof(cb), 2);
	if (status == EResult::Success) status = rhi.Dispatch((resolution + 15u) / 16u, (resolution + 15u) / 16u, 1u);
	if (status == EResult::Success) status = rhi.ResourceBarrierUAV(outTex);
	rhi.BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
	rhi.InvalidatePipelineBinding(&pipeline);

	if (status != EResult::Success)
		return nullptr;

	// 다음 프레임 그래픽스 패스의 Bindless SRV 읽기에 대비해 ALL_SHADER_RESOURCE 상태로 전이한다.
	m_WorldStamp.LatestBindlessIndex = rhi.GetBindlessIndex(outTex);
	m_WorldStamp.Origin = snappedOrigin;
	m_WorldStamp.Time = frameTime;
	m_WorldStamp.Valid = true;
	m_WorldStamp.WriteIndex ^= 1u;
	return outTex;
}

void Engine::DeferredSceneRenderer::SubmitWeatherOcclusionPass(const CameraBuffer& viewCamera, const DeferredScenePassBindings& passes,
	const Scene* scene, bool needOcclusion, CameraBuffer& outCamera)
{
	outCamera.weatherOcclusionBounds = vec4(0.0f);
	outCamera.weatherOcclusionTextureIndex = RHI::INVALID_BINDLESS_INDEX;

	auto& renderer = Engine::Renderer::Get();
	auto* rhi = renderer.GetRHI();
	if (!needOcclusion || !scene || !rhi || !rhi->GetCapabilities().SupportsAdvancedDeferredPasses)
	{
		if (m_WeatherOcclusionPassID != INVALID_PASS_ID && Engine::RenderPassManager::IsCreated())
		{
			if (auto* pass = Engine::RenderPassManager::Get().GetRenderPassByID(m_WeatherOcclusionPassID))
				pass->SetEnabled(false);
		}
		return;
	}

	auto& rpm = Engine::RenderPassManager::Get();
	auto& rtm = Engine::RenderTargetManager::Get();
	auto* geomPass = rpm.GetRenderPassByID(passes.Geometry);
	if (!geomPass)
		return;

	constexpr uint32 occRes = 512u;
	constexpr f32 occSpan = 64.0f;
	constexpr f32 occHalf = occSpan * 0.5f;
	constexpr f32 occDepthRange = 240.0f;
	constexpr uint32 maxOccluders = 256u;

	if (m_WeatherOcclusionDepthName.empty())
	{
		m_WeatherOcclusionDepthName = geomPass->GetName() + L"_WeatherOcclusionDepth";
		if (!rtm.GetRenderTarget(m_WeatherOcclusionDepthName))
		{
			RenderTargetDesc rtDesc{};
			rtDesc.name = m_WeatherOcclusionDepthName;
			rtDesc.fixedSize = true;
			rtDesc.textureDesc.width = occRes;
			rtDesc.textureDesc.height = occRes;
			rtDesc.textureDesc.format = ETextureFormat::D32_FLOAT;
			rtDesc.textureDesc.dimension = ETextureDimension::Texture2D;
			rtDesc.textureDesc.usage = ETextureUsage::DepthStencilTarget | ETextureUsage::Sampler;
			if (!rtm.CreateRenderTarget(&rtDesc))
			{
				m_WeatherOcclusionDepthName.clear();
				return;
			}
		}
	}

	auto* depthRT = rtm.GetRenderTarget(m_WeatherOcclusionDepthName);
	RHITexture* depthTex = depthRT ? depthRT->GetTexture() : nullptr;
	const uint32 bindlessIdx = depthTex ? rhi->PeekBindlessIndex(depthTex) : RHI::INVALID_BINDLESS_INDEX;
	if (!depthTex || bindlessIdx == RHI::INVALID_BINDLESS_INDEX)
		return;

	if (m_WeatherOcclusionPassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = geomPass->GetName() + L"_WeatherOcclusionPass";
		// 적설 변위는 그림자 정점 단계에서도 이번 프레임의 차폐 깊이를 읽는다.
		auto firstConsumer = geomPass->GetPriority();
		for (const auto id : { passes.DirectionalShadow, passes.PointShadow })
		{
			if (auto* shadow = rpm.GetRenderPassByID(id))
				firstConsumer = (std::min)(firstConsumer, shadow->GetPriority());
		}
		desc.priority = firstConsumer > 0u ? firstConsumer - 1u : 0u;
		desc.clearFlag = ERenderPassClearFlag::Depth;
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Discard;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Clear;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		desc.depthStencilName = m_WeatherOcclusionDepthName;
		m_WeatherOcclusionPassID = rpm.RegisterRenderPass(std::move(desc));
		if (m_WeatherOcclusionPassID == INVALID_PASS_ID)
			return;
	}

	auto* occPass = rpm.GetRenderPassByID(m_WeatherOcclusionPassID);
	if (!occPass)
		return;

	// 카메라 XZ는 0.5m(4텍셀), Y는 16m 배수로 스냅해 이동 시 처마 경계·고도 깜빡임을 방지한다.
	const f32 cx = std::floor(viewCamera.cameraPosition.x * 2.0f) * 0.5f;
	const f32 cz = std::floor(viewCamera.cameraPosition.z * 2.0f) * 0.5f;
	const f32 topY = std::floor((viewCamera.cameraPosition.y + 120.0f) / 16.0f) * 16.0f + 16.0f;

	struct OccluderDraw
	{
		Mesh* mesh = nullptr;
		InstanceData instance{};
		f32 distSq = 0.0f;
	};
	std::vector<OccluderDraw> draws;
	draws.reserve(64u);

	const auto& reg = scene->GetRegistry();
	for (auto [entity, meshComp, transComp] : reg.view<const StaticMeshRendererComponent, const WorldTransformComponent>().each())
	{
		if (!meshComp.castShadow || !IsComponentEnabled(reg, entity, meshComp))
			continue;
		if (const auto* flag = reg.try_get<FlagComponent>(entity);
			flag && (!flag->IsActiveInHierarchy() || !flag->IsVisibleInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead)))
			continue;
		auto* mesh = meshComp.meshHandle.Get();
		if (!mesh || !mesh->GetPositionBuffer() || !mesh->GetIndexBuffer() || mesh->GetIndexCount() == 0)
			continue;

		// 원점 기준이 아닌 메시 월드 AABB로 차폐 영역(±occHalf)과 교차 여부를 판정해 대형 지붕 누락을 방지한다.
		const vec3 localMin = mesh->GetMin();
		const vec3 localMax = mesh->GetMax();
		const vec3 localCenter = (localMin + localMax) * 0.5f;
		const vec3 localExtent = glm::max((localMax - localMin) * 0.5f, vec3(0.0f));
		const vec3 worldCenter = vec3(transComp.worldMatrix * vec4(localCenter, 1.0f));
		const f32 extX = std::abs(transComp.worldMatrix[0][0]) * localExtent.x + std::abs(transComp.worldMatrix[1][0]) * localExtent.y + std::abs(transComp.worldMatrix[2][0]) * localExtent.z;
		const f32 extZ = std::abs(transComp.worldMatrix[0][2]) * localExtent.x + std::abs(transComp.worldMatrix[1][2]) * localExtent.y + std::abs(transComp.worldMatrix[2][2]) * localExtent.z;
		if (worldCenter.x + extX < cx - occHalf || worldCenter.x - extX > cx + occHalf ||
			worldCenter.z + extZ < cz - occHalf || worldCenter.z - extZ > cz + occHalf)
			continue;

		const f32 dx = worldCenter.x - cx;
		const f32 dz = worldCenter.z - cz;
		OccluderDraw item{};
		item.mesh = mesh;
		item.instance.worldMatrix = transComp.worldMatrix;
		item.instance.pickingData = vec4(0.0f);
		item.instance.customData = vec4(0.0f);
		item.distSq = dx * dx + dz * dz;
		draws.push_back(item);
	}
	if (draws.size() > maxOccluders)
	{
		std::nth_element(draws.begin(), draws.begin() + maxOccluders, draws.end(),
			[](const OccluderDraw& a, const OccluderDraw& b) { return a.distSq < b.distSq; });
		draws.resize(maxOccluders);
	}

	occPass->SetEnabled(true);
	const vec4 currentBounds(cx, cz, topY, 1.0f / occSpan);
	const mat4 occView = glm::lookAtLH(vec3(cx, topY, cz), vec3(cx, topY - 1.0f, cz), vec3(0.0f, 0.0f, 1.0f));
	const mat4 occProj = glm::orthoLH_ZO(-occHalf, occHalf, -occHalf, occHalf, 0.1f, occDepthRange);
	const CameraBuffer occCamera = CameraBuffer::FromMatrices(occView, occProj, vec3(cx, topY, cz), viewCamera.time);

	renderer.RegisterViewportCamera(occCamera, occPass, false, passes.Geometry);
	renderer.SubmitCustomCommand(
		[this, occCamera, currentBounds, draws = std::move(draws)](f32, RenderPass*) -> EResult
		{
			m_WeatherOcclusionDepthValid = true;
			m_WeatherOcclusionLastBounds = currentBounds;
			if (draws.empty())
				return EResult::Success;
			auto* rhi = Renderer::Get().GetRHI();
			if (!rhi)
				return EResult::Fail;

			if (!m_WeatherOcclusionPipeline)
			{
				auto& rm = ResourceManager::Get();
				auto vsHandle = rm.GetResourceHandle<Shader>(L"Resources/Shader/ShadowDepthVS");
				auto psHandle = rm.GetResourceHandle<Shader>(L"Resources/Shader/ShadowDepthPS");
				auto* vs = vsHandle.Get();
				auto* ps = psHandle.Get();
				if (!vs || !ps || !vs->GetRHIShader() || !ps->GetRHIShader())
					return EResult::Success;

				RHIPipelineDesc pDesc{};
				pDesc.pipelineType = EPipelineType::Graphics;
				pDesc.vertexShader = vs->GetRHIShader();
				pDesc.pixelShader = ps->GetRHIShader();
				pDesc.inputLayouts = draws[0].mesh->GetInputLayoutDescs();
				pDesc.topology = ETopology::TriangleList;
				pDesc.cullMode = ECullMode::None; // 단면 평면 지붕도 위에서 차폐
				pDesc.fillMode = EFillMode::Solid;
				pDesc.depthStencilState.depthTestEnable = true;
				pDesc.depthStencilState.depthWriteEnable = true;
				pDesc.depthStencilState.depthCompareOp = ECompareOp::Less;
				pDesc.depthStencilAttachmentFormat = ETextureFormat::D32_FLOAT;
				pDesc.colorAttachmentCount = 0;
				m_WeatherOcclusionPipeline = PipelineManager::Get().GetOrCreatePipeline(pDesc);
				if (!m_WeatherOcclusionPipeline)
					return EResult::Success;
			}

			if (IsFailure(rhi->BindPipeline(m_WeatherOcclusionPipeline)))
				return EResult::Fail;
			if (IsFailure(rhi->BindConstantBuffer(&occCamera, sizeof(CameraBuffer), 0)))
				return EResult::Fail;

			for (std::size_t i = 0; i < draws.size(); ++i)
			{
				if (IsFailure(rhi->BindInstanceBuffer(&draws[i].instance, 1, static_cast<uint32>(sizeof(InstanceData)))))
					return EResult::Fail;
				if (IsFailure(draws[i].mesh->Bind(0)))
					return EResult::Fail;
				if (IsFailure(rhi->DrawIndexedInstanced(draws[i].mesh->GetIndexCount(), 1, 0, 0, 0)))
					return EResult::Fail;
			}
			m_WeatherOcclusionDepthValid = true;
			return EResult::Success;
		}, m_WeatherOcclusionPassID);

	if (geomPass->GetPriority() > 0u)
	{
		outCamera.weatherOcclusionBounds = currentBounds;
		outCamera.weatherOcclusionTextureIndex = bindlessIdx;
	}
	else if (m_WeatherOcclusionDepthValid && m_WeatherOcclusionLastBounds.w > 0.0f)
	{
		// 지오메트리 패스 우선순위가 0이면 직전 프레임 깊이 맵과 당시 바운드를 짝맞춰 1프레임 밀림을 막는다.
		outCamera.weatherOcclusionBounds = m_WeatherOcclusionLastBounds;
		outCamera.weatherOcclusionTextureIndex = bindlessIdx;
	}
}

bool Engine::DeferredSceneRenderer::EnsureWaterSplashPass(RenderPassID transparentPass, const std::wstring& prefix)
{
	if (m_WaterSplashPassID != INVALID_PASS_ID)
		return true;

	auto& rpm = Engine::RenderPassManager::Get();
	const auto* transparent = rpm.GetRenderPassByID(transparentPass);
	if (!transparent)
		return false;

	// LiquidSurfacePass 바로 뒤, Distortion·TAA 앞에 실행되도록 꺼진 상태로 미리 등록한다.
	// 순수 AlphaBlend + 수동 SceneDepth 소프트 파티클이므로 DSV와 PrePassCopy가 불필요하다.
	RenderPassDesc desc{};
	desc.name = prefix + L"_WaterSplashPass";
	desc.priority = transparent->GetPriority();
	desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
	desc.passType = ERenderPassType::PostProcess;
	desc.acceptedBlendModes = EBlendMode::None;
	desc.isEnabled = false;
	m_WaterSplashPassID = rpm.RegisterRenderPass(std::move(desc));
	return m_WaterSplashPassID != INVALID_PASS_ID;
}

void Engine::DeferredSceneRenderer::SubmitWaterSplashPass(const CameraBuffer& sceneCamera, const SceneEnvironment& environment,
	const SkyAtmosphereData& skyData, const DeferredScenePassBindings& passes)
{
	auto& rpm = Engine::RenderPassManager::Get();
	auto& targets = Engine::RenderTargetManager::Get();
	auto* splashPass = m_WaterSplashPassID != INVALID_PASS_ID ? rpm.GetRenderPassByID(m_WaterSplashPassID) : nullptr;
	if (!splashPass)
		return;

	const auto* transparent = rpm.GetRenderPassByID(passes.ForwardTransparent);
	if (!m_WaterSplashActive || !passes.AcceptSceneMeshes || !transparent || !transparent->IsEnabled() ||
		transparent->GetRenderTargetCount() == 0u)
	{
		splashPass->SetEnabled(false);
		return;
	}

	const std::wstring colorName = transparent->GetRenderTargetName(0);
	const auto* colorTarget = targets.GetRenderTarget(colorName);
	if (!colorTarget || !colorTarget->GetTexture() || colorTarget->GetWidth() == 0u || colorTarget->GetHeight() == 0u)
	{
		splashPass->SetEnabled(false);
		return;
	}

	splashPass->SetColorAttachments({ colorName });
	splashPass->SetEnabled(true);

	CameraBuffer splashCamera = sceneCamera;
	splashCamera.time = static_cast<f32>(TimeManager::Get().GetTotalTime());
	const std::wstring depthName = passes.LightingInputs[4];
	const ETextureFormat colorFormat = colorTarget->GetFormat();
	const vec3 sunDir = glm::length(skyData.SunDirection) > 0.001f ? glm::normalize(skyData.SunDirection) : glm::normalize(vec3(0.4f, 0.85f, 0.35f));
	const f32 sunIntensity = skyData.SunIntensity * environment.Celestial.SunVisibility;
	const vec3 sunColor = glm::length(skyData.SunColor) > 0.001f ? skyData.SunColor : vec3(1.0f, 0.96f, 0.90f);

	Renderer::Get().SubmitCustomCommand(
		[this, splashCamera, depthName, colorFormat, sunDir, sunIntensity, sunColor](f32, RenderPass*) -> EResult
		{
			auto* rhiLocal = Renderer::Get().GetRHI();
			if (!rhiLocal || !m_WaterSplashSystem.HasActiveWork())
			{
				m_WaterSplashLastHadWork.store(false, std::memory_order_release);
				return EResult::Success;
			}
			const auto* depthTarget = RenderTargetManager::Get().GetRenderTarget(depthName);
			WaterSplashDrawContext ctx{};
			ctx.Camera = &splashCamera;
			ctx.WaterLightingData = m_WaterView.Constants.empty() ? nullptr : m_WaterView.Constants.data();
			ctx.WaterLightingSize = static_cast<uint32>(m_WaterView.Constants.size());
			ctx.SceneDepth = depthTarget ? depthTarget->GetTexture() : nullptr;
			ctx.PrefilteredEnvMap = m_WaterView.Prefiltered;
			ctx.SkyViewLut = m_WaterView.SkyViewLut;
			ctx.ColorFormat = colorFormat;
			ctx.SunDirection = sunDir;
			ctx.SunIntensity = sunIntensity;
			ctx.SunColor = sunColor;
			(void)m_WaterSplashSystem.Render(rhiLocal, ctx);
			m_WaterSplashLastHadWork.store(m_WaterSplashSystem.HasActiveWork(), std::memory_order_release);
			return EResult::Success;
		},
		m_WaterSplashPassID);
}

Engine::RHITexture* Engine::DeferredSceneRenderer::UpdateWaterWake(RHI& rhi, RHIPipeline& pipeline, const vec3& cameraPosition,
	double frameTime, const vec4* wakeSources, uint32 wakeSourceCount, vec4& outParams, const uint64* wakeSourceIds,
	RHITexture* waterImpactMap, const vec4& waterImpactBounds, RHITexture* shoreSdfTex, const vec4& shoreSdfDomain,
	RHITexture* riverFlowTex, const vec4& riverFlowDomain, f32 riverFlowStrength)
{
	// 512 텍셀 × 0.25 m = 카메라 주변 128 m. 0.25 m 격자는 파장 약 1 m(속력 약 1.3 m/s 물체의 켈빈 파장)까지 표현한다.
	// shortcut: 범위·해상도·감쇠·흡수 띠가 상수다, 큰 배나 먼 항적이 잘리면 범위를 넓히거나 두 단계 격자로 바꾼다.
	constexpr uint32 resolution = 512;
	constexpr f32 texelSize = 0.25f;
	constexpr double stepTime = 1.0 / 60.0;
	constexpr uint32 maxSteps = 4;
	constexpr f32 damping = 0.2f;     // α(1/s): 파가 약 5초에 e배 줄어든다
	constexpr f32 edgeWidth = 8.0f;   // m
	constexpr double quietTime = 20.0; // 원천이 사라진 뒤 남은 파를 이만큼 더 진행한다(초)
	static const std::array<f32, 52> kernel = BuildWaterWakeKernel();
	outParams = vec4(0.0f);
	auto& state = m_WaterWake;
	const bool hasImpact = waterImpactMap != nullptr && waterImpactBounds.z > 0.0f;
	const bool hasActiveSource = (wakeSourceCount > 0u && wakeSources) || hasImpact;
	if (hasActiveSource)
		state.LastSourceTime = frameTime;
	if (kernel[0] == 0.0f || (!hasActiveSource && (!state.Valid || frameTime - state.LastSourceTime > quietTime)))
	{
		state.Valid = false;
		return nullptr;
	}

	for (auto*& texture : state.Textures)
	{
		if (texture)
			continue;
		RHITextureDesc desc{};
		desc.width = resolution;
		desc.height = resolution;
		desc.format = ETextureFormat::R16G16B16A16_FLOAT;
		desc.dimension = ETextureDimension::Texture2D;
		desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
		texture = rhi.CreateTexture(desc);
		if (!texture)
			return nullptr;
		state.Valid = false;
	}

	// 고정 간격으로 진행한다(도약 개구리 적분은 간격이 일정해야 한다). 시간이 되돌아가거나 크게 건너뛰면 평형에서 다시 시작한다.
	const double elapsed = frameTime - state.Time;
	if (elapsed < 0.0 || elapsed > 1.0)
		state.Valid = false;
	if (!state.Valid)
	{
		state.Time = frameTime - stepTime;
		state.DraftCount = 0;
	}
	const uint32 sourceCount = wakeSources ? (std::min)(wakeSourceCount, DeferredSceneInputs::MaxWaterWakeSources) : 0u;
	std::array<f32, DeferredSceneInputs::MaxWaterWakeSources> currentDrafts{};
	for (uint32 i = 0; i < sourceCount; ++i)
	{
		const f32 targetDraft = wakeSources[DeferredSceneInputs::WaterWakeSourceVectors * i + 1u].z;
		if (!state.Valid)
		{
			// 이력이 없는 첫 프레임은 셰이더가 평형(h = -D)으로 시작하므로 목표 흘수를 바로 쓴다.
			currentDrafts[i] = targetDraft;
			continue;
		}
		const uint64 sourceId = wakeSourceIds ? wakeSourceIds[i] : static_cast<uint64>(i + 1u);
		f32 previousDraft = 0.0f;
		for (uint32 d = 0; d < state.DraftCount; ++d)
		{
			if (state.Drafts[d].Id == sourceId)
			{
				previousDraft = state.Drafts[d].Value;
				break;
			}
		}
		currentDrafts[i] = previousDraft;
	}
	constexpr f32 draftTimeConstant = 0.35f; // 목표 흘수까지 부드럽게 올라가는 시간 상수(초)
	constexpr f32 maxDraftRate = 1.5f;       // 급낙하·출수 시 흘수 최대 변화 속도(m/s)
	const f32 draftAlpha = 1.0f - std::exp(-static_cast<f32>(stepTime) / draftTimeConstant);
	const f32 maxDraftDelta = maxDraftRate * static_cast<f32>(stepTime);
	const uint32 steps = state.Valid ? (std::min)(static_cast<uint32>(elapsed / stepTime), maxSteps) : 1u;
	const f32 half = 0.5f * static_cast<f32>(resolution) * texelSize;
	const vec2 origin = glm::floor((vec2(cameraPosition.x, cameraPosition.z) - half) / texelSize) * texelSize;

	struct Params
	{
		vec2 Origin;
		int32 Shift[2];
		f32 TexelSize;
		f32 CurrentWeight;
		f32 PreviousWeight;
		f32 GravityWeight;
		uint32 HistoryValid;
		uint32 SourceCount;
		f32 EdgeWidth;
		f32 ImpactPulseNow;
		f32 Kernel[52];
		vec4 Sources[DeferredSceneInputs::MaxWaterWakeSources];
		vec4 NextSources[DeferredSceneInputs::MaxWaterWakeSources];
		vec4 Hulls[DeferredSceneInputs::MaxWaterWakeSources];
		vec4 ImpactBounds;
		vec4 ShoreSdfBounds;
		vec4 RiverFlowBounds;
	} params{};
	static_assert(sizeof(Params) == 48 + 208 + 48 * DeferredSceneInputs::MaxWaterWakeSources + 48);
	const f32 dt = static_cast<f32>(stepTime);
	const f32 denominator = 1.0f + damping * dt;
	params.TexelSize = texelSize;
	params.CurrentWeight = (2.0f - damping * dt) / denominator;
	params.PreviousWeight = 1.0f / denominator;
	params.GravityWeight = 9.81f * dt * dt / (texelSize * denominator);
	params.SourceCount = sourceCount;
	params.EdgeWidth = edgeWidth;
	std::copy(kernel.begin(), kernel.end(), params.Kernel);

	rhi.BeginPassMetrics(L"WaterWake");
	bool updated = true;
	for (uint32 step = 0; step < steps && updated; ++step)
	{
		// 원천 위치는 이번 프레임 값을 단계 시각까지 속도로 되돌려 잡는다. 이번 단계(누르는 수두)와 다음 단계(상태 r에 더할 수두) 두 시각이 필요하다.
		const double time = state.Time;
		for (uint32 i = 0; i < params.SourceCount; ++i)
		{
			const vec4& shape = wakeSources[DeferredSceneInputs::WaterWakeSourceVectors * i];
			const vec4& motion = wakeSources[DeferredSceneInputs::WaterWakeSourceVectors * i + 1u];
			const f32 draftBefore = currentDrafts[i];
			const f32 draftAfter = state.Valid
				? draftBefore + std::clamp((motion.z - draftBefore) * draftAlpha, -maxDraftDelta, maxDraftDelta)
				: draftBefore;
			const auto at = [&](double t, f32 draft)
			{
				const f32 back = static_cast<f32>(t - frameTime);
				return vec4(shape.x + motion.x * back, shape.y + motion.y * back, shape.z, draft);
			};
			params.Sources[i] = at(time, draftBefore);
			params.NextSources[i] = at(time + stepTime, draftAfter);
			params.Hulls[i] = wakeSources[DeferredSceneInputs::WaterWakeSourceVectors * i + 2u];
			currentDrafts[i] = draftAfter;
		}
		params.Origin = origin;
		params.Shift[0] = state.Valid ? static_cast<int32>(std::lround((origin.x - state.Origin.x) / texelSize)) : 0;
		params.Shift[1] = state.Valid ? static_cast<int32>(std::lround((origin.y - state.Origin.y) / texelSize)) : 0;
		params.HistoryValid = state.Valid ? 1u : 0u;
		auto impactPulseAt = [](double t) noexcept -> f32
		{
			const f32 tf = static_cast<f32>(t);
			return 0.68f + 0.22f * std::sin(tf * 3.4f) + 0.12f * std::cos(tf * 5.7f);
		};
		const bool hasShoreSdf = shoreSdfTex != nullptr && shoreSdfDomain.z > 0.0f;
		const bool hasRiverFlow = riverFlowTex != nullptr && riverFlowDomain.z > 0.0f && riverFlowStrength > 0.001f;
		params.ImpactPulseNow = hasImpact ? impactPulseAt(time) : 0.0f;
		params.ImpactBounds = hasImpact
			? vec4(waterImpactBounds.x, waterImpactBounds.y, waterImpactBounds.z, impactPulseAt(time + stepTime))
			: vec4(0.0f);
		params.ShoreSdfBounds = hasShoreSdf
			? vec4(shoreSdfDomain.x, shoreSdfDomain.y, 1.0f / shoreSdfDomain.z, 0.88f)
			: vec4(0.0f);
		params.RiverFlowBounds = hasRiverFlow
			? vec4(riverFlowDomain.x, riverFlowDomain.y, 1.0f / riverFlowDomain.z, riverFlowStrength * dt)
			: vec4(0.0f);

		RHITexture* previous = state.Textures[state.WriteIndex ^ 1u];
		RHITexture* output = state.Textures[state.WriteIndex];
		updated = IsSuccess(rhi.BindPipeline(&pipeline)) &&
			IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 2)) &&
			IsSuccess(rhi.BindTexture(previous, DeferredSceneInputs::WaterWakeSlot)) &&
			(!hasImpact || IsSuccess(rhi.BindTexture(waterImpactMap, DeferredSceneInputs::WaterImpactMapSlot))) &&
			(!hasShoreSdf || IsSuccess(rhi.BindTexture(shoreSdfTex, DeferredSceneInputs::WaterShoreSdfSlot))) &&
			(!hasRiverFlow || IsSuccess(rhi.BindTexture(riverFlowTex, DeferredSceneInputs::WaterRiverFlowSlot))) &&
			IsSuccess(rhi.BindComputeStorageTexture(output, 0)) &&
			IsSuccess(rhi.Dispatch((resolution + 15) / 16, (resolution + 15) / 16, 1));
		(void)rhi.BindTexture(nullptr, DeferredSceneInputs::WaterWakeSlot);
		if (hasImpact)
			(void)rhi.BindTexture(nullptr, DeferredSceneInputs::WaterImpactMapSlot);
		if (hasShoreSdf)
			(void)rhi.BindTexture(nullptr, DeferredSceneInputs::WaterShoreSdfSlot);
		if (hasRiverFlow)
			(void)rhi.BindTexture(nullptr, DeferredSceneInputs::WaterRiverFlowSlot);
		(void)rhi.BindComputeStorageTexture(nullptr, 0);
		if (updated)
		{
			state.Valid = true;
			state.Origin = origin;
			state.Time = time + stepTime;
			state.WriteIndex ^= 1u;
		}
	}
	rhi.EndPassMetrics();
	if (!updated || !state.Valid)
	{
		state.Valid = false;
		state.DraftCount = 0;
		return nullptr;
	}
	// 이번 프레임에 보인 원천만 남긴다(물 밖으로 나간 원천은 재입수 시 0에서 다시 부드럽게 올라간다).
	state.DraftCount = sourceCount;
	for (uint32 i = 0; i < sourceCount; ++i)
		state.Drafts[i] = { wakeSourceIds ? wakeSourceIds[i] : static_cast<uint64>(i + 1u), currentDrafts[i] };
	// 4단계로도 못 따라가면(15 fps 미만) 밀린 시간을 버린다. 그런 프레임에서는 파가 느려 보인다.
	if (frameTime - state.Time >= stepTime)
		state.Time = frameTime;
	outParams = vec4(state.Origin, static_cast<f32>(resolution) * texelSize, 0.0f);
	return state.Textures[state.WriteIndex ^ 1u];
}

bool Engine::DeferredSceneRenderer::EnsureWaterShoreSdf(RHI& rhi, const Scene* scene, const vec3& cameraPosition, f32 standingWaterY)
{
	if (!scene || !std::isfinite(standingWaterY))
	{
		m_WaterShoreSdf.Valid = false;
		return false;
	}
	const auto& waterHooks = RenderDomainHooks::GetTerrainWaterHooks();
	if (!waterHooks.SampleTerrainHeightWorld)
	{
		m_WaterShoreSdf.Valid = false;
		return false;
	}

	constexpr uint32 res = WaterShoreSdf::Resolution;
	constexpr f32 cellSize = WaterShoreSdf::CellSize;
	constexpr f32 span = WaterShoreSdf::Span;
	constexpr f32 halfSpan = 0.5f * span;

	const vec2 centerXZ = m_WaterShoreSdf.OriginXZ + vec2(halfSpan);
	const bool needsRebuild = !m_WaterShoreSdf.Valid || !m_WaterShoreSdf.Texture ||
		m_WaterShoreSdf.ScenePtr != scene ||
		std::abs(m_WaterShoreSdf.WaterY - standingWaterY) > 0.15f ||
		glm::length(vec2(cameraPosition.x, cameraPosition.z) - centerXZ) > 24.0f;
	if (!needsRebuild)
		return true;

	if (!m_WaterShoreSdf.Texture)
	{
		RHITextureDesc desc{};
		desc.width = res;
		desc.height = res;
		desc.format = ETextureFormat::R32G32B32A32_FLOAT;
		desc.dimension = ETextureDimension::Texture2D;
		desc.usage = ETextureUsage::Sampler;
		m_WaterShoreSdf.Texture = rhi.CreateTexture(desc);
		if (!m_WaterShoreSdf.Texture)
		{
			m_WaterShoreSdf.Valid = false;
			return false;
		}
	}

	const vec2 originXZ = glm::floor((vec2(cameraPosition.x, cameraPosition.z) - vec2(halfSpan)) / cellSize) * cellSize;
	const std::size_t cellCount = static_cast<std::size_t>(res) * res;
	std::vector<uint8> isLand(cellCount, 0u);
	std::vector<f32> waterDepth(cellCount, 10.0f);
	const auto& reg = scene->GetRegistry();

	uint32 dryCount = 0u;
	bool anyTerrain = false;
	for (uint32 gz = 0u; gz < res; ++gz)
	{
		const f32 wz = originXZ.y + (static_cast<f32>(gz) + 0.5f) * cellSize;
		for (uint32 gx = 0u; gx < res; ++gx)
		{
			const f32 wx = originXZ.x + (static_cast<f32>(gx) + 0.5f) * cellSize;
			f32 terrainY = 0.0f;
			if (waterHooks.SampleTerrainHeightWorld(reg, wx, wz, terrainY) && std::isfinite(terrainY))
			{
				anyTerrain = true;
				const std::size_t idx = static_cast<std::size_t>(gz) * res + gx;
				const f32 depth = standingWaterY - terrainY;
				waterDepth[idx] = (std::max)(depth, 0.0f);
				if (terrainY >= standingWaterY - 0.02f)
				{
					isLand[idx] = 1u;
					++dryCount;
				}
			}
		}
	}

	// 수변 정적 바위/기둥 ColliderComponent도 해안선 장애물로 함께 마킹(떠 있는 부력 강체는 제외)
	for (auto [entity, collider, xf] : reg.view<const ColliderComponent, const WorldTransformComponent>().each())
	{
		if (!IsComponentEnabled(reg, entity, collider) || reg.any_of<BuoyancyComponent>(entity))
			continue;
		if (const auto* flag = reg.try_get<FlagComponent>(entity);
			flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead)))
			continue;
		const vec3 scale(glm::length(vec3(xf.worldMatrix[0])), glm::length(vec3(xf.worldMatrix[1])), glm::length(vec3(xf.worldMatrix[2])));
		const vec3 obsCenter = vec3(xf.worldMatrix * vec4(collider.GetOffset(), 1.0f));
		if (obsCenter.x + 12.0f < originXZ.x || obsCenter.x - 12.0f > originXZ.x + span ||
			obsCenter.z + 12.0f < originXZ.y || obsCenter.z - 12.0f > originXZ.y + span)
			continue;

		vec3 localHalf{ 0.5f };
		bool isSphereOrCapsule = false;
		f32 cylRadius = 0.5f;
		f32 halfHeightY = 0.5f;
		bool supported = true;
		std::visit([&](const auto& shape)
		{
			using T = std::decay_t<decltype(shape)>;
			if constexpr (std::is_same_v<T, BoxShape>)
			{
				localHalf = shape.Size * 0.5f;
				halfHeightY = glm::dot(glm::abs(vec3(xf.worldMatrix[0].y, xf.worldMatrix[1].y, xf.worldMatrix[2].y)), localHalf);
			}
			else if constexpr (std::is_same_v<T, SphereShape>)
			{
				isSphereOrCapsule = true;
				cylRadius = shape.Radius * (std::max)({ scale.x, scale.y, scale.z, 0.1f });
				halfHeightY = cylRadius;
			}
			else if constexpr (std::is_same_v<T, CapsuleShape>)
			{
				isSphereOrCapsule = true;
				cylRadius = shape.Radius * (std::max)(scale.x, scale.z);
				halfHeightY = 0.5f * shape.Height * (std::max)(scale.y, 0.1f);
			}
			else
			{
				supported = false;
			}
		}, collider.GetShape());
		if (!supported)
			continue;
		if (obsCenter.y - halfHeightY > standingWaterY + 0.35f || obsCenter.y + halfHeightY < standingWaterY - 0.35f)
			continue;

		const f32 reachX = isSphereOrCapsule ? cylRadius : glm::dot(glm::abs(vec3(xf.worldMatrix[0].x, xf.worldMatrix[1].x, xf.worldMatrix[2].x)), localHalf);
		const f32 reachZ = isSphereOrCapsule ? cylRadius : glm::dot(glm::abs(vec3(xf.worldMatrix[0].z, xf.worldMatrix[1].z, xf.worldMatrix[2].z)), localHalf);
		if (reachX > 32.0f || reachZ > 32.0f)
			continue;
		const int32 minX = std::clamp(static_cast<int32>(std::floor((obsCenter.x - reachX - originXZ.x) / cellSize)), 0, static_cast<int32>(res) - 1);
		const int32 maxX = std::clamp(static_cast<int32>(std::floor((obsCenter.x + reachX - originXZ.x) / cellSize)), 0, static_cast<int32>(res) - 1);
		const int32 minZ = std::clamp(static_cast<int32>(std::floor((obsCenter.z - reachZ - originXZ.y) / cellSize)), 0, static_cast<int32>(res) - 1);
		const int32 maxZ = std::clamp(static_cast<int32>(std::floor((obsCenter.z + reachZ - originXZ.y) / cellSize)), 0, static_cast<int32>(res) - 1);
		const mat4 invMat = isSphereOrCapsule ? mat4(1.0f) : glm::inverse(xf.worldMatrix);
		for (int32 gz = minZ; gz <= maxZ; ++gz)
		{
			const f32 wz = originXZ.y + (static_cast<f32>(gz) + 0.5f) * cellSize;
			for (int32 gx = minX; gx <= maxX; ++gx)
			{
				const std::size_t idx = static_cast<std::size_t>(gz) * res + static_cast<std::size_t>(gx);
				if (isLand[idx])
					continue;
				const f32 wx = originXZ.x + (static_cast<f32>(gx) + 0.5f) * cellSize;
				bool hit = false;
				if (isSphereOrCapsule)
				{
					const vec2 d(wx - obsCenter.x, wz - obsCenter.z);
					hit = glm::dot(d, d) <= cylRadius * cylRadius;
				}
				else
				{
					const vec3 lp = vec3(invMat * vec4(wx, standingWaterY, wz, 1.0f)) - collider.GetOffset();
					hit = std::abs(lp.x) <= localHalf.x && std::abs(lp.y) <= localHalf.y + 0.25f && std::abs(lp.z) <= localHalf.z;
				}
				if (hit)
				{
					isLand[idx] = 1u;
					waterDepth[idx] = 0.0f;
					++dryCount;
					anyTerrain = true;
				}
			}
		}
	}

	if (!anyTerrain || dryCount == 0u || dryCount == cellCount)
	{
		m_WaterShoreSdf.OriginXZ = originXZ;
		m_WaterShoreSdf.WaterY = standingWaterY;
		m_WaterShoreSdf.ScenePtr = scene;
		m_WaterShoreSdf.Valid = false;
		return false;
	}

	// Felzenszwalb-Huttenlocher Exact 2D Squared Euclidean Distance Transform (O(N))
	auto edt1D = [](const f32* f, f32* d, int32 n, std::vector<int32>& v, std::vector<f32>& z)
	{
		int32 k = 0;
		v[0] = 0;
		z[0] = -1.0e20f;
		z[1] = 1.0e20f;
		for (int32 q = 1; q < n; ++q)
		{
			f32 s = ((f[q] + static_cast<f32>(q * q)) - (f[v[k]] + static_cast<f32>(v[k] * v[k])))
				/ static_cast<f32>(2 * q - 2 * v[k]);
			while (k > 0 && s <= z[k])
			{
				--k;
				s = ((f[q] + static_cast<f32>(q * q)) - (f[v[k]] + static_cast<f32>(v[k] * v[k])))
					/ static_cast<f32>(2 * q - 2 * v[k]);
			}
			++k;
			v[k] = q;
			z[k] = s;
			z[k + 1] = 1.0e20f;
		}
		k = 0;
		for (int32 q = 0; q < n; ++q)
		{
			while (z[k + 1] < static_cast<f32>(q))
				++k;
			const f32 diff = static_cast<f32>(q - v[k]);
			d[q] = diff * diff + f[v[k]];
		}
	};

	constexpr f32 kInf = 1.0e12f;
	std::vector<f32> tmp(cellCount, kInf);
	std::vector<f32> distToLandSq(cellCount, kInf);
	std::vector<f32> distToWaterSq(cellCount, kInf);
	std::vector<f32> lineIn(res, 0.0f);
	std::vector<f32> lineOut(res, 0.0f);
	std::vector<int32> v(res, 0);
	std::vector<f32> z(res + 1u, 0.0f);

	auto computeEdt2D = [&](uint8 targetValue, std::vector<f32>& outSq)
	{
		for (uint32 gz = 0u; gz < res; ++gz)
		{
			for (uint32 gx = 0u; gx < res; ++gx)
				lineIn[gx] = (isLand[static_cast<std::size_t>(gz) * res + gx] == targetValue) ? 0.0f : kInf;
			edt1D(lineIn.data(), lineOut.data(), static_cast<int32>(res), v, z);
			for (uint32 gx = 0u; gx < res; ++gx)
				tmp[static_cast<std::size_t>(gz) * res + gx] = lineOut[gx];
		}
		for (uint32 gx = 0u; gx < res; ++gx)
		{
			for (uint32 gz = 0u; gz < res; ++gz)
				lineIn[gz] = tmp[static_cast<std::size_t>(gz) * res + gx];
			edt1D(lineIn.data(), lineOut.data(), static_cast<int32>(res), v, z);
			for (uint32 gz = 0u; gz < res; ++gz)
				outSq[static_cast<std::size_t>(gz) * res + gx] = lineOut[gz];
		}
	};

	computeEdt2D(1u, distToLandSq);
	computeEdt2D(0u, distToWaterSq);

	std::vector<f32> signedDist(cellCount, 0.0f);
	for (std::size_t i = 0; i < cellCount; ++i)
		signedDist[i] = isLand[i] ? (-std::sqrt(distToWaterSq[i]) * cellSize) : (std::sqrt(distToLandSq[i]) * cellSize);

	std::vector<vec4> sdfPixels(cellCount);
	const int32 last = static_cast<int32>(res) - 1;
	for (int32 gz = 0; gz < static_cast<int32>(res); ++gz)
	{
		const int32 z0 = (std::max)(gz - 1, 0);
		const int32 z1 = (std::min)(gz + 1, last);
		for (int32 gx = 0; gx < static_cast<int32>(res); ++gx)
		{
			const int32 x0 = (std::max)(gx - 1, 0);
			const int32 x1 = (std::min)(gx + 1, last);
			const std::size_t idx = static_cast<std::size_t>(gz) * res + static_cast<std::size_t>(gx);
			const f32 ddx = signedDist[static_cast<std::size_t>(gz) * res + static_cast<std::size_t>(x1)]
				- signedDist[static_cast<std::size_t>(gz) * res + static_cast<std::size_t>(x0)];
			const f32 ddz = signedDist[static_cast<std::size_t>(z1) * res + static_cast<std::size_t>(gx)]
				- signedDist[static_cast<std::size_t>(z0) * res + static_cast<std::size_t>(gx)];
			vec2 n(ddx, ddz);
			const f32 nLen = glm::length(n);
			n = (nLen > 1.0e-5f) ? (n / nLen) : vec2(0.0f, 0.0f);
			sdfPixels[idx] = vec4(signedDist[idx], n.x, n.y, waterDepth[idx]);
		}
	}

	RHITextureDesc uploadDesc{};
	uploadDesc.width = res;
	uploadDesc.height = res;
	uploadDesc.format = ETextureFormat::R32G32B32A32_FLOAT;
	uploadDesc.dimension = ETextureDimension::Texture2D;
	uploadDesc.usage = ETextureUsage::Sampler;
	uploadDesc.data = sdfPixels.data();
	uploadDesc.dataSize = static_cast<uint32>(sdfPixels.size() * sizeof(vec4));
	if (IsFailure(rhi.UploadTextureData(m_WaterShoreSdf.Texture, uploadDesc)))
	{
		m_WaterShoreSdf.Valid = false;
		return false;
	}

	m_WaterShoreSdf.OriginXZ = originXZ;
	m_WaterShoreSdf.WaterY = standingWaterY;
	m_WaterShoreSdf.ScenePtr = scene;
	m_WaterShoreSdf.Valid = true;
	return true;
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
		const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
		ShaderDesc desc{};
		desc.Key = shaderKey;
		PopulateShaderDescBinaryPaths(desc, binRoot, shaderFile, rhiType);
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

void Engine::DeferredSceneRenderer::SubmitVirtualShadowMapPass(RenderPass* shadowPass, const CameraBuffer& viewCamera,
	Scene* scene, const DeferredScenePassBindings& passes)
{
	m_VsmFrameActive = false;
	auto& rpm = Engine::RenderPassManager::Get();
	auto& rtm = Engine::RenderTargetManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* rhi = renderer.GetRHI();

	const auto deactivate = [&]()
	{
		if (m_VSMManager.HasGpuResources() || m_VsmShadowPassID != INVALID_PASS_ID || !m_VsmPoolTargetName.empty())
		{
			renderer.FlushRenderThread();
			if (rhi)
				rhi->WaitForGPU();
			m_VSMManager.ShutdownGPU();
			if (m_VsmShadowPassID != INVALID_PASS_ID)
			{
				rpm.RemoveRenderPass(m_VsmShadowPassID);
				m_VsmShadowPassID = INVALID_PASS_ID;
			}
			if (!m_VsmPoolTargetName.empty())
			{
				rtm.RemoveRenderTarget(m_VsmPoolTargetName);
				m_VsmPoolTargetName.clear();
			}
		}
	};

	const bool vsmEnabled = passes.AcceptSceneMeshes && VirtualShadowMapManager::IsGlobalEnabled() &&
		scene && shadowPass && shadowPass->IsEnabled() && rhi &&
		rhi->GetCapabilities().SupportsCompute && rhi->GetCapabilities().SupportsBindlessResources;
	auto* depthRT = rtm.GetRenderTarget(passes.LightingInputs[4]);
	const uint32 screenW = depthRT ? depthRT->GetWidth() : 0u;
	const uint32 screenH = depthRT ? depthRT->GetHeight() : 0u;
	if (!vsmEnabled || screenW == 0u || screenH == 0u)
	{
		deactivate();
		return;
	}

	auto& console = ConsoleRegistry::Get();
	VSMGpuFrameInputs inputs{};
	inputs.DirectionalLight.Enabled = false;
	inputs.InvViewProj = viewCamera.invViewProjMatrix;
	inputs.CameraWorldPos = viewCamera.cameraPosition;
	inputs.CameraNearZ = 0.1f;
	inputs.MaxPhysicalPages = static_cast<uint32>(std::clamp(console.GetInt("r.VSM.MaxPhysicalPages", 1024), 256, 4096));
	inputs.MaxDirtyPagesPerFrame = static_cast<uint32>(std::clamp(console.GetInt("r.VSM.MaxDirtyPagesPerFrame", 16), 4, 256));
	inputs.PcfRadiusTexels = std::clamp(console.GetFloat("r.VSM.PcfRadius", 1.5f), 0.5f, 4.0f);
	inputs.ScreenWidth = screenW;
	inputs.ScreenHeight = screenH;
	inputs.DebugView = static_cast<uint32>(std::clamp(console.GetInt("r.VSM.DebugView", 0), 0, 3));

	struct LocalLightCandidate
	{
		f32 DistSq = 0.0f;
		VSMLocalLightDesc Desc{};
	};
	std::vector<LocalLightCandidate> localCandidates;
	const auto& reg = scene->GetRegistry();
	for (auto [entity, light] : reg.view<const Engine::LightComponent>().each())
	{
		if (!IsComponentEnabled(reg, entity, light))
			continue;
		if (const auto* flag = reg.try_get<FlagComponent>(entity);
			flag && (!flag->IsActiveInHierarchy() || !flag->IsVisibleInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead)))
			continue;
		if (!HasFlag(light.Flags, ELightFlags::CastShadows) || !HasFlag(light.Flags, ELightFlags::UseInDeferredRendering))
			continue;
		const auto optGpu = light.GetGPULightDesc();
		if (!optGpu.has_value())
			continue;

		if (light.LightType == ELightType::Directional)
		{
			if (!inputs.DirectionalLight.Enabled)
			{
				inputs.DirectionalLight.Enabled = true;
				inputs.DirectionalLight.Direction = optGpu->Direction;
				inputs.DirectionalLight.ShadowStrength = std::clamp(optGpu->ShadowStrength, 0.0f, 1.0f);
				inputs.DirectionalLight.DepthBias = std::clamp(light.ShadowBias * 0.03f, 1.5e-5f, 0.00012f);
				inputs.DirectionalLight.NormalBias = std::clamp(light.ShadowNormalBias, 0.005f, 0.1f);
			}
		}
		else if (light.LightType == ELightType::Spot || light.LightType == ELightType::Point)
		{
			if (!std::isfinite(optGpu->Range) || optGpu->Range <= 0.1f)
				continue;
			VSMLocalLightDesc local{};
			local.LightId = static_cast<uint32>(entt::to_integral(entity)) + 1u;
			local.LightType = (light.LightType == ELightType::Spot) ? VSM_LIGHT_TYPE_SPOT : VSM_LIGHT_TYPE_POINT;
			local.Position = optGpu->Position;
			local.Direction = optGpu->Direction;
			local.Range = optGpu->Range;
			local.SpotInnerAngleDeg = light.SpotInnerAngle;
			local.SpotOuterAngleDeg = light.SpotOuterAngle;
			local.ShadowStrength = std::clamp(optGpu->ShadowStrength, 0.0f, 1.0f);
			local.DepthBias = std::clamp(light.ShadowBias, 0.0001f, 0.01f);
			local.NormalBias = std::clamp(light.ShadowNormalBias, 0.005f, 0.2f);
			local.IsDynamic = true;
			const vec3 d = local.Position - viewCamera.cameraPosition;
			localCandidates.push_back({ glm::dot(d, d), local });
		}
	}

	if (!inputs.DirectionalLight.Enabled && localCandidates.empty())
	{
		deactivate();
		return;
	}

	std::sort(localCandidates.begin(), localCandidates.end(),
		[](const LocalLightCandidate& a, const LocalLightCandidate& b) { return a.DistSq < b.DistSq; });

	uint32 neededVirtualMaps = 7u;
	inputs.LocalLights.reserve((std::min)(localCandidates.size(), static_cast<std::size_t>(VSM_MAX_LOCAL_LIGHTS)));
	for (const auto& cand : localCandidates)
	{
		if (inputs.LocalLights.size() >= VSM_MAX_LOCAL_LIGHTS)
			break;
		const uint32 maps = (cand.Desc.LightType == VSM_LIGHT_TYPE_POINT) ? 6u : 1u;
		if (neededVirtualMaps + maps > VSM_MAX_VIRTUAL_MAPS)
			continue;
		inputs.LocalLights.push_back(cand.Desc);
		neededVirtualMaps += maps;
	}

	uint32 atlasW = 0u;
	uint32 atlasH = 0u;
	VirtualShadowMapManager::ComputeAtlasDimensions(inputs.MaxPhysicalPages, atlasW, atlasH);
	const std::wstring poolName = shadowPass->GetName() + L"_VSMPhysicalPool";
	auto* existingPool = !m_VsmPoolTargetName.empty() ? rtm.GetRenderTarget(m_VsmPoolTargetName) : nullptr;
	const bool poolMismatch = !existingPool || !existingPool->GetTexture() ||
		m_VsmPoolTargetName != poolName || existingPool->GetWidth() != atlasW || existingPool->GetHeight() != atlasH;
	const bool gpuMismatch = !m_VSMManager.HasGpuResources() ||
		m_VSMManager.GetGpuScreenWidth() != screenW || m_VSMManager.GetGpuScreenHeight() != screenH ||
		neededVirtualMaps > m_VSMManager.GetGpuVirtualMapCapacity();

	if (poolMismatch || gpuMismatch)
	{
		renderer.FlushRenderThread();
		rhi->WaitForGPU();
		if (poolMismatch)
		{
			if (!m_VsmPoolTargetName.empty())
			{
				rtm.RemoveRenderTarget(m_VsmPoolTargetName);
				m_VsmPoolTargetName.clear();
			}
			RenderTargetDesc poolDesc{};
			poolDesc.name = poolName;
			poolDesc.fixedSize = true;
			poolDesc.textureDesc.width = atlasW;
			poolDesc.textureDesc.height = atlasH;
			poolDesc.textureDesc.format = ETextureFormat::D32_FLOAT;
			poolDesc.textureDesc.dimension = ETextureDimension::Texture2D;
			poolDesc.textureDesc.usage = ETextureUsage::DepthStencilTarget | ETextureUsage::Sampler;
			poolDesc.textureDesc.clearColor = vec4(1.0f);
			if (!rtm.CreateRenderTarget(&poolDesc))
			{
				deactivate();
				return;
			}
			m_VsmPoolTargetName = poolName;
		}
		if (!m_VSMManager.EnsureGpuResources(rhi, screenW, screenH, neededVirtualMaps))
		{
			deactivate();
			return;
		}
	}

	if (m_VsmShadowPassID == INVALID_PASS_ID)
	{
		// 같은 우선순위에 나중에 등록하므로 방향 섀도 패스 직후, 지오메트리·조명 패스 이전에 실행된다.
		RenderPassDesc desc{};
		desc.name = shadowPass->GetName() + L"_VSM";
		desc.priority = shadowPass->GetPriority();
		desc.clearFlag = ERenderPassClearFlag::None;
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.sortType = ERenderSortType::None;
		desc.passType = ERenderPassType::Shadow;
		desc.acceptedBlendModes = EBlendMode::None;
		desc.depthStencilName = m_VsmPoolTargetName;
		m_VsmShadowPassID = rpm.RegisterRenderPass(std::move(desc));
		if (m_VsmShadowPassID == INVALID_PASS_ID)
		{
			deactivate();
			return;
		}
	}

	auto* vsmPass = rpm.GetRenderPassByID(m_VsmShadowPassID);
	if (!vsmPass)
	{
		deactivate();
		return;
	}
	vsmPass->SetDepthStencilAttachment(m_VsmPoolTargetName);
	vsmPass->SetEnabled(true);

	m_VsmFrameInputs = inputs;
	m_VsmFrameActive = true;

	renderer.RegisterViewportCamera(viewCamera, vsmPass, false, passes.Geometry);
	renderer.SubmitCustomCommand(
		[this, inputs, viewCamera, sourceShadowPassID = passes.DirectionalShadow, poolName = m_VsmPoolTargetName](f32 dt, RenderPass* pass) -> EResult
		{
			auto* rhiPtr = Renderer::Get().GetRHI();
			if (!rhiPtr || !pass)
				return EResult::Success;
			auto* poolRT = RenderTargetManager::Get().GetRenderTarget(poolName);
			RHITexture* poolTex = poolRT ? poolRT->GetTexture() : nullptr;
			if (!poolTex)
				return EResult::Success;

			std::vector<BoundingBox> dynamicBounds;
			const auto& skinnedCasters = Renderer::Get().GetSkinnedDrawCommands(sourceShadowPassID);
			if (!skinnedCasters.empty())
			{
				dynamicBounds.reserve(skinnedCasters.size());
				for (const auto& cmd : skinnedCasters)
				{
					if (!cmd.mesh)
						continue;
					const vec3 lmin = cmd.mesh->GetMin();
					const vec3 lmax = cmd.mesh->GetMax();
					const vec3 lcenter = (lmin + lmax) * 0.5f;
					const vec3 lext = glm::max((lmax - lmin) * 0.5f, vec3(0.5f)) + vec3(0.5f);
					const vec3 wcenter = vec3(cmd.worldMatrix * vec4(lcenter, 1.0f));
					const vec3 wext(
						std::abs(cmd.worldMatrix[0][0]) * lext.x + std::abs(cmd.worldMatrix[1][0]) * lext.y + std::abs(cmd.worldMatrix[2][0]) * lext.z,
						std::abs(cmd.worldMatrix[0][1]) * lext.x + std::abs(cmd.worldMatrix[1][1]) * lext.y + std::abs(cmd.worldMatrix[2][1]) * lext.z,
						std::abs(cmd.worldMatrix[0][2]) * lext.x + std::abs(cmd.worldMatrix[1][2]) * lext.y + std::abs(cmd.worldMatrix[2][2]) * lext.z);
					BoundingBox box;
					box.min = wcenter - wext;
					box.max = wcenter + wext;
					dynamicBounds.push_back(box);
				}
			}

			std::vector<VSMDirtyPageJob> dirtyBatch;
			bool needsFullClear = false;
			if (!m_VSMManager.PrepareDirtyPagesForFrame(rhiPtr, inputs, dynamicBounds, dirtyBatch, needsFullClear))
				return EResult::Success;

			if (needsFullClear)
				(void)rhiPtr->ClearDepthStencil(poolTex, 1.0f, 0);

			if (dirtyBatch.empty())
				return EResult::Success;

			RHIPipeline* clearPagePipeline = m_VSMManager.GetClearPagePipeline(rhiPtr);
			if (!clearPagePipeline)
				return EResult::Success;

			auto& rendererRef = Renderer::Get();
			const f32 activeTime = TimeManager::IsCreated() ? static_cast<f32>(TimeManager::Get().GetTotalTime()) : viewCamera.time;
			for (const VSMDirtyPageJob& job : dirtyBatch)
			{
				bool isDirectional = false;
				uint32 levelOrFace = 0u;
				const mat4 pageVP = m_VSMManager.BuildDirtyPageViewProj(job, isDirectional, levelOrFace);

				CameraBuffer pageCam = viewCamera;
				pageCam.viewMatrix = mat4(1.0f);
				pageCam.projMatrix = pageVP;
				pageCam.viewProjMatrix = pageVP;
				pageCam.invViewProjMatrix = glm::inverse(pageVP);
				pageCam.time = activeTime;

				const int32 vpX = static_cast<int32>(job.AtlasPageX * VSM_PAGE_SIZE);
				const int32 vpY = static_cast<int32>(job.AtlasPageY * VSM_PAGE_SIZE);
				if (IsFailure(rhiPtr->SetViewport(vpX, vpY, VSM_PAGE_SIZE, VSM_PAGE_SIZE)))
					return EResult::Fail;
				if (IsFailure(rhiPtr->BindConstantBuffer(&pageCam, sizeof(CameraBuffer), 0)))
					return EResult::Fail;
				if (IsFailure(rhiPtr->BindPipeline(clearPagePipeline)) || IsFailure(rhiPtr->Draw(3u)))
					return EResult::Fail;

				// 타일 루프 안에서 GPU CullFoliage Compute를 반복 실행하면 Pass SRV 테이블이 고갈되고 Compute↔Graphics 스톨이 발생하므로 순수 그래픽스 캐스터만 래스터한다.
				if (IsFailure(rendererRef.RenderShadowCastersFromPass(dt, sourceShadowPassID, pass, pageCam, false, isDirectional)))
					return EResult::Fail;
			}

			m_VSMManager.CommitRenderedDirtyPages(dirtyBatch);
			return EResult::Success;
		},
		m_VsmShadowPassID);
}

void Engine::DeferredSceneRenderer::SubmitVisibilityBufferPass(const CameraBuffer& sceneCamera, const DeferredScenePassBindings& passes)
{
	m_VisBufFrameActive = false;
	auto& rpm = Engine::RenderPassManager::Get();
	auto& rtm = Engine::RenderTargetManager::Get();
	auto& renderer = Engine::Renderer::Get();
	auto* rhi = renderer.GetRHI();

	const auto deactivate = [&]()
	{
		if (m_VisibilityBufferRenderer.HasGpuResources() || m_VisBufPassID != INVALID_PASS_ID ||
			!m_VisBufTargetName.empty() || !m_VisBufDepthName.empty())
		{
			renderer.FlushRenderThread();
			if (rhi)
				rhi->WaitForGPU();
			m_VisibilityBufferRenderer.ShutdownGPU();
			if (m_VisBufPassID != INVALID_PASS_ID)
			{
				rpm.RemoveRenderPass(m_VisBufPassID);
				m_VisBufPassID = INVALID_PASS_ID;
			}
			if (!m_VisBufTargetName.empty())
			{
				rtm.RemoveRenderTarget(m_VisBufTargetName);
				m_VisBufTargetName.clear();
			}
			if (!m_VisBufDepthName.empty())
			{
				rtm.RemoveRenderTarget(m_VisBufDepthName);
				m_VisBufDepthName.clear();
			}
		}
		m_VisBufPrevValid = false;
		m_VisBufRasterProduced = false;
	};

	auto* geomPass = rpm.GetRenderPassByID(passes.Geometry);
	auto* depthRT = rtm.GetRenderTarget(passes.LightingInputs[4]);
	const uint32 screenW = depthRT ? depthRT->GetWidth() : 0u;
	const uint32 screenH = depthRT ? depthRT->GetHeight() : 0u;
	const bool visEnabled = passes.AcceptSceneMeshes && VisibilityBufferRenderer::IsGlobalEnabled() &&
		geomPass && geomPass->IsEnabled() && rhi &&
		rhi->GetCapabilities().SupportsCompute && rhi->GetCapabilities().SupportsIndirectDraw &&
		rhi->GetCapabilities().SupportsBindlessResources && screenW > 0u && screenH > 0u;
	if (!visEnabled)
	{
		deactivate();
		return;
	}

	auto& console = ConsoleRegistry::Get();
	VisibilityBufferGpuFrameInputs inputs{};
	inputs.ViewProj = sceneCamera.viewProjMatrix;
	inputs.InvViewProj = sceneCamera.invViewProjMatrix;
	inputs.PrevViewProj = m_VisBufPrevValid ? m_VisBufPrevViewProj : sceneCamera.viewProjMatrix;
	inputs.CameraPos = sceneCamera.cameraPosition;
	inputs.ScreenWidth = screenW;
	inputs.ScreenHeight = screenH;
	inputs.DebugView = static_cast<uint32>(std::clamp(console.GetInt("r.VisibilityBuffer.DebugView", 0), 0, 4));
	inputs.EnableConeCulling = console.GetBool("r.VisibilityBuffer.ConeCulling", true);
	inputs.EnableHiZCulling = console.GetBool("r.VisibilityBuffer.HiZCulling", true);

	const std::wstring visTargetName = geomPass->GetName() + L"_VisBuffer";
	const std::wstring visDepthName = geomPass->GetName() + L"_VisDepth";
	auto* existingVis = !m_VisBufTargetName.empty() ? rtm.GetRenderTarget(m_VisBufTargetName) : nullptr;
	auto* existingDepth = !m_VisBufDepthName.empty() ? rtm.GetRenderTarget(m_VisBufDepthName) : nullptr;
	const bool targetMismatch = !existingVis || !existingVis->GetTexture() || m_VisBufTargetName != visTargetName ||
		existingVis->GetWidth() != screenW || existingVis->GetHeight() != screenH ||
		!existingDepth || !existingDepth->GetTexture() || m_VisBufDepthName != visDepthName ||
		existingDepth->GetWidth() != screenW || existingDepth->GetHeight() != screenH;
	const bool gpuMismatch = !m_VisibilityBufferRenderer.HasGpuResources() ||
		m_VisibilityBufferRenderer.GetGpuScreenWidth() != screenW ||
		m_VisibilityBufferRenderer.GetGpuScreenHeight() != screenH;

	if (targetMismatch || gpuMismatch)
	{
		renderer.FlushRenderThread();
		rhi->WaitForGPU();
		if (targetMismatch)
		{
			if (!m_VisBufTargetName.empty())
			{
				rtm.RemoveRenderTarget(m_VisBufTargetName);
				m_VisBufTargetName.clear();
			}
			if (!m_VisBufDepthName.empty())
			{
				rtm.RemoveRenderTarget(m_VisBufDepthName);
				m_VisBufDepthName.clear();
			}
			RenderTargetDesc visDesc{};
			visDesc.name = visTargetName;
			visDesc.fixedSize = true;
			visDesc.textureDesc.width = screenW;
			visDesc.textureDesc.height = screenH;
			visDesc.textureDesc.format = ETextureFormat::R32_UINT;
			visDesc.textureDesc.dimension = ETextureDimension::Texture2D;
			visDesc.textureDesc.usage = ETextureUsage::RenderTarget | ETextureUsage::Sampler;
			visDesc.textureDesc.clearColor = vec4(0.0f);
			if (!rtm.CreateRenderTarget(&visDesc))
			{
				deactivate();
				return;
			}
			m_VisBufTargetName = visTargetName;

			RenderTargetDesc depthDesc{};
			depthDesc.name = visDepthName;
			depthDesc.fixedSize = true;
			depthDesc.textureDesc.width = screenW;
			depthDesc.textureDesc.height = screenH;
			depthDesc.textureDesc.format = ETextureFormat::D32_FLOAT;
			depthDesc.textureDesc.dimension = ETextureDimension::Texture2D;
			depthDesc.textureDesc.usage = ETextureUsage::DepthStencilTarget | ETextureUsage::Sampler;
			depthDesc.textureDesc.clearColor = vec4(1.0f);
			if (!rtm.CreateRenderTarget(&depthDesc))
			{
				deactivate();
				return;
			}
			m_VisBufDepthName = visDepthName;
		}
		if (!m_VisibilityBufferRenderer.EnsureGpuResources(rhi, screenW, screenH))
		{
			deactivate();
			return;
		}
	}

	if (m_VisBufPassID == INVALID_PASS_ID)
	{
		RenderPassDesc desc{};
		desc.name = geomPass->GetName() + L"_VisibilityBuffer";
		desc.priority = geomPass->GetPriority();
		desc.clearFlag = ERenderPassClearFlag::Color;
		desc.loadOperation = ERenderPassLoadOperation::RPLO_Clear;
		desc.stencilLoadOperation = ERenderPassLoadOperation::RPLO_Load;
		desc.overrideClearColor = vec4(0.0f);
		desc.sortType = ERenderSortType::None;
		desc.passType = ERenderPassType::PostProcess;
		desc.acceptedBlendModes = EBlendMode::None;
		desc.renderTargetNames = { m_VisBufTargetName };
		desc.depthStencilName = m_VisBufDepthName;
		desc.prePassDepthCopySrcRT = passes.LightingInputs[4];
		desc.prePassDepthCopyDstRT = m_VisBufDepthName;
		m_VisBufPassID = rpm.RegisterRenderPass(std::move(desc));
		if (m_VisBufPassID == INVALID_PASS_ID)
		{
			deactivate();
			return;
		}
	}

	auto* visPass = rpm.GetRenderPassByID(m_VisBufPassID);
	if (!visPass)
	{
		deactivate();
		return;
	}
	visPass->SetColorAttachments({ m_VisBufTargetName });
	visPass->SetDepthStencilAttachment(m_VisBufDepthName);
	visPass->SetPrePassDepthCopy(passes.LightingInputs[4], m_VisBufDepthName);
	visPass->SetEnabled(true);

	m_VisBufFrameInputs = inputs;
	m_VisBufFrameActive = true;

	renderer.RegisterViewportCamera(sceneCamera, visPass, false, passes.Geometry);
	renderer.SubmitCustomCommand(
		[this, sceneCamera, inputs, geometryPassID = passes.Geometry](f32, RenderPass*) -> EResult
		{
			m_VisBufRasterProduced = false;
			auto* rhiPtr = Renderer::Get().GetRHI();
			if (!rhiPtr)
				return EResult::Success;

			const auto& staticCommands = Renderer::Get().GetStaticDrawCommands(geometryPassID);
			VisibilityBufferGpuFrameInputs frameInputs = inputs;
			frameInputs.PrevViewProj = m_VisBufPrevValid ? m_VisBufPrevViewProj : sceneCamera.viewProjMatrix;
			frameInputs.PrevHiZTexture = (m_VisBufPrevValid && m_FoliageHiZ.Texture) ? m_FoliageHiZ.Texture : nullptr;

			uint32 instCount = 0u;
			uint32 matCount = 0u;
			uint32 candCount = 0u;
			VisSceneBufferLayout layout{};
			const bool ok = m_VisibilityBufferRenderer.CullAndDrawVisibilityBufferGPU(
				rhiPtr, staticCommands, sceneCamera, frameInputs, instCount, matCount, candCount, layout);
			if (ok)
			{
				m_VisBufLastInstanceCount = instCount;
				m_VisBufLastMaterialCount = matCount;
				m_VisBufLastLayout = layout;
				m_VisBufRasterProduced = true;
			}
			m_VisBufPrevViewProj = sceneCamera.viewProjMatrix;
			m_VisBufPrevValid = true;
			return EResult::Success;
		},
		m_VisBufPassID);
}
