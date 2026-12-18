#include "SceneEnvironment.h"
#include "AtmosphereTransmittance.h"
#include "WaterQuery.h"

#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "FogComponent.h"
#include "RainVolumeComponent.h"
#include "LightComponent.h"
#include "SkyAtmosphereComponent.h"
#include "UnderwaterVolumeComponent.h"
#include "VolumetricCloudComponent.h"
#include "WindComponent.h"
#include "SurfaceWetnessComponent.h"
#include "SurfaceWetnessReceiverComponent.h"
#include "AnimationSceneQuery.h"
#include "PhysicsSystem.h"
#include "Scene.h"
#include "SkinnedMeshRendererComponent.h"
#include "SceneWeatherComponent.h"
#include "WorldTransformComponent.h"
#include "BoundingBox.h"
#include "MaterialInterface.h"
#include "Mesh.h"
#include "Shader.h"
#include "StaticMeshRendererComponent.h"
#include "TimeManager.h"
#include "WaterSurface.h"
#include "WaterBodyComponent.h"
#include "TerrainComponent.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace
{
	bool IsEnvironmentEntityActive(const entt::registry& registry, entt::entity entity)
	{
		const auto* flag = registry.try_get<Engine::FlagComponent>(entity);
		return !flag || (flag->IsActiveInHierarchy() && !HasFlag(flag->effectiveFlags, Engine::EEntityFlag::Dead));
	}

	template<class Component>
	entt::entity FindEnabledEnvironmentComponent(const entt::registry& registry)
	{
		for (auto [entity, component] : registry.view<const Component>().each())
			if (Engine::IsComponentEnabled(registry, entity, component) && IsEnvironmentEntityActive(registry, entity))
				return entity;
		return entt::null;
	}

	struct SceneWeatherTransition
	{
		entt::entity Source = entt::null;
		Engine::ESceneWeather Target = Engine::ESceneWeather::Clear;
		Engine::vec4 Start{ 0.0f }; // x: Overcast, y: Rain, z: Snow, w: Ash
		Engine::SceneWeather Current;
		Engine::f32 Elapsed = 0.0f;
		Engine::f32 Duration = 0.0f;
	};

	Engine::vec4 WeatherTarget(Engine::ESceneWeather condition)
	{
		using Engine::ESceneWeather;
		switch (condition)
		{
		case ESceneWeather::Overcast: return { 0.65f, 0.0f, 0.0f, 0.0f };
		case ESceneWeather::Rain: return { 1.0f, 1.0f, 0.0f, 0.0f };
		case ESceneWeather::Clearing: return { 0.2f, 0.0f, 0.0f, 0.0f };
		case ESceneWeather::Snow: return { 0.85f, 0.0f, 1.0f, 0.0f };
		case ESceneWeather::Blizzard: return { 1.0f, 0.0f, 1.6f, 0.0f };
		case ESceneWeather::Ashfall: return { 0.80f, 0.0f, 0.0f, 1.0f };
		default: return { 0.0f, 0.0f, 0.0f, 0.0f };
		}
	}

	Engine::uint32 ResolveAccumulationType(const Engine::SceneWeatherComponent& weather)
	{
		if (weather.AccumulationType != Engine::EWeatherAccumulationType::None)
			return static_cast<Engine::uint32>(weather.AccumulationType);
		if (weather.Condition == Engine::ESceneWeather::Snow || weather.Condition == Engine::ESceneWeather::Blizzard)
			return static_cast<Engine::uint32>(Engine::EWeatherAccumulationType::Snow);
		if (weather.Condition == Engine::ESceneWeather::Ashfall)
			return static_cast<Engine::uint32>(Engine::EWeatherAccumulationType::Ash);
		return 0u;
	}

	Engine::f32 ReadRainIntensity(const Engine::SceneWeatherComponent& weather)
	{
		return std::isfinite(weather.RainIntensity) ? std::clamp(weather.RainIntensity, 0.0f, Engine::MaxSceneRainIntensity) : 1.0f;
	}

	Engine::SceneCelestialLighting ResolveCelestialLighting(const entt::registry& registry)
	{
		using namespace Engine;
		SceneCelestialLighting result;
		entt::entity automaticSun = entt::null;
		for (auto [entity, source] : registry.view<const LightComponent>().each())
		{
			if (source.LightType != ELightType::Directional || !registry.all_of<WorldTransformComponent>(entity) ||
				!IsComponentEnabled(registry, entity, source) || !IsEnvironmentEntityActive(registry, entity))
				continue;

			if (source.AtmosphereRole == EAtmosphereLightRole::Sun && result.Sun == entt::null)
				result.Sun = entity;
			else if (source.AtmosphereRole == EAtmosphereLightRole::Moon && result.Moon == entt::null)
				result.Moon = entity;
			else if (source.AtmosphereRole == EAtmosphereLightRole::Automatic && automaticSun == entt::null)
				automaticSun = entity;
		}
		if (result.Sun == entt::null)
			result.Sun = automaticSun;

		const auto* sky = registry.try_get<SkyAtmosphereComponent>(FindSceneSky(registry));
		if (!sky) return result;

		const bool validTime = std::isfinite(sky->TimeOfDay) && std::isfinite(sky->Latitude);
		if (validTime)
		{
			result.SunDirection = sky->GetSunDirection();
			const f32 offset = std::isfinite(sky->MoonOrbitOffsetHours) ? std::clamp(sky->MoonOrbitOffsetHours, 0.0f, 24.0f) : 12.0f;
			const f32 tilt = std::isfinite(sky->MoonOrbitTilt) ? std::clamp(sky->MoonOrbitTilt, -90.0f, 90.0f) : 0.0f;
			const f32 hour = glm::radians((std::fmod(sky->TimeOfDay, 24.0f) - 12.0f + offset) * 15.0f);
			const f32 latitude = glm::radians(std::remainder(sky->Latitude, 360.0f) + tilt);
			const f32 sinHour = std::sin(hour), cosHour = std::cos(hour);
			const f32 sinLatitude = std::sin(latitude), cosLatitude = std::cos(latitude);
			result.MoonDirection = vec3(sinHour, cosHour * cosLatitude, -cosHour * sinLatitude);
			result.MoonTangent = vec3(cosHour, -sinHour * cosLatitude, sinHour * sinLatitude);
		}

		// shortcut: an authored phase and a 24-hour orbit, extend when a multi-day calendar is needed.
		const f32 phase = std::isfinite(sky->MoonPhase) ? std::clamp(sky->MoonPhase, 0.0f, 1.0f) : 0.5f;
		const f32 phaseAngle = glm::radians(360.0f * phase);
		result.MoonPhaseLight = vec2(std::sin(phaseAngle), -std::cos(phaseAngle));

		result.SunVisibility = glm::smoothstep(0.0f, std::sin(glm::radians(4.0f)), result.SunDirection.y);
		result.SyncDirectionalLights = validTime && sky->AutoSyncDirectionalLight;
		result.UsePhysicalUnits = sky->UsePhysicalUnits;
		result.SunTransmittance = result.UsePhysicalUnits
			? SampleAtmosphereTransmittance(result.SunDirection.y)
			: vec3(1.0f, 1.0f, 1.0f);
		result.SunColor = sky->CustomSunColor;
		result.SunIntensity = sky->CustomSunIntensity;
		if (const auto* sun = result.SyncDirectionalLights ? registry.try_get<LightComponent>(result.Sun) : nullptr)
		{
			result.SunColor = sun->Color;
			if (sky->SkyFollowsSunIntensity)
				result.SunIntensity = sun->Intensity;
		}
		if (const auto* moon = result.SyncDirectionalLights ? registry.try_get<LightComponent>(result.Moon) : nullptr)
		{
			const auto& color = moon->Color;
			if (std::isfinite(color.r) && std::isfinite(color.g) && std::isfinite(color.b) && std::isfinite(moon->Intensity))
			{
				result.MoonColor = glm::max(color, vec3(0.0f));
				result.MoonIntensity = glm::max(moon->Intensity, 0.0f);
			}
		}

		const f32 night = 1.0f - glm::smoothstep(std::sin(glm::radians(-12.0f)),
			std::sin(glm::radians(-3.0f)), result.SunDirection.y);
		const f32 aboveHorizon = glm::smoothstep(0.0f, std::sin(glm::radians(3.0f)), result.MoonDirection.y);
		result.MoonVisibility = night * aboveHorizon * (0.5f + 0.5f * result.MoonPhaseLight.y);
		return result;
	}
}

namespace Engine
{
	UnderwaterViewData ResolveUnderwaterView(const entt::registry& registry, const vec3& cameraPosition, const MaterialInterface** waterMaterial)
	{
		UnderwaterViewData result;
		if (waterMaterial)
			*waterMaterial = nullptr;
		const auto finite = [](const vec3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		};
		if (!finite(cameraPosition))
			return result;

		for (auto [entity, volume, transform] : registry.view<const UnderwaterVolumeComponent, const WorldTransformComponent>().each())
		{
			if (!IsComponentEnabled(registry, entity, volume) || !IsEnvironmentEntityActive(registry, entity))
				continue;
			const vec3 center(transform.worldMatrix[3]);
			if (!finite(center) || !finite(volume.HalfExtents) || glm::any(glm::lessThanEqual(volume.HalfExtents, vec3(0.0f))) ||
				!std::isfinite(volume.Density) || volume.Density <= 0.0f || !finite(volume.ScatterColor))
				continue;
			const vec3 minimum = center - volume.HalfExtents;
			const vec3 maximum = center + volume.HalfExtents;
			if (glm::any(glm::lessThan(cameraPosition, minimum)) || glm::any(glm::greaterThan(cameraPosition, maximum)))
				continue;

			const f32 immersion = glm::smoothstep(0.0f, 0.18f, maximum.y - cameraPosition.y);
			if (immersion <= result.MinimumAndImmersion.w)
				continue;
			result.MinimumAndImmersion = vec4(minimum, immersion);
			result.MaximumAndDensity = vec4(maximum, std::min(volume.Density, 2.0f));
			result.ScatterColor = vec4(glm::clamp(volume.ScatterColor, vec3(0.0f), vec3(1.0f)), 0.0f);
			if (immersion >= 1.0f)
				break;
		}
		// 물 표면 머티리얼(Absorption·Backscattering 매개변수, waterSurfacePS 계열) 메시의 XZ 범위 안에서 파도 마루가 닿을 수 있는 높이보다 낮으면 그 머티리얼의 광학 계수를 넘긴다(R4b).
		// 몰입도는 카메라 바로 위 수면(부력과 같은 파도 식)으로 정하고, 반쯤 잠긴 화면의 수면선은 대기 패스가 픽셀마다 정한다.
		// UnderwaterVolumeComponent 박스가 먼저 잡았으면 그 박스를 따른다.
		// WaterBodyComponent(강·호수·바다·천수)가 새 물 머티리얼을 쓰면 같은 방식으로 판정한다(R6a). 파도 여부는 BodyType 기준(렌더·부력과 같음).
		// 지형에 칠한 물도 지형 수면 머티리얼이 새 물 머티리얼이면 같은 방식이다(R6c-1 후속).
		// shortcut: 처음 찾은 물 표면 하나만 쓴다(겹친 물 메시는 첫 엔티티), 물 메시가 겹치는 장면이 생기면 가장 가까운 수면을 고른다.
		if (result.MinimumAndImmersion.w <= 0.0f)
		{
			const auto spectrum = WaterSurface::ResolveOceanSpectrum(&registry);
			f32 waveReach = 0.0f;
			for (uint32 i = 0; i < spectrum.Count; ++i)
				waveReach += spectrum.Waves[i].Amplitude;
			// customW: 물 VS와 같은 파도 시각 약속(음수면 고정 시각 −w, 아니면 엔진 누적 시간).
			// waveScale: 카메라 지점 수심의 파도 진폭 배율(R6c-3, 수체만. 메시 렌더러는 1).
			const auto tryWaterSurface = [&](const MaterialInterface* material, const Mesh* mesh, const mat4& world, bool waves, f32 restLevel, f32 customW,
				f32 waveScale)
			{
				// 셰이더 키 대신 물 광학 매개변수로 찾는다. 같은 매개변수를 쓰는 스타일라이즈 물 PS도 포함된다.
				if (!mesh || !material || !material->HasParameter("Absorption") || !material->HasParameter("Backscattering"))
					return false;
				BoundingBox bounds;
				if (!BoundingBox(mesh->GetMin(), mesh->GetMax()).TryTransformToAABB(world, bounds) ||
					cameraPosition.x < bounds.min.x || cameraPosition.x > bounds.max.x ||
					cameraPosition.z < bounds.min.z || cameraPosition.z > bounds.max.z)
					return false;

				const f32 reach = waves ? waveReach * waveScale : 0.0f;
				// 카메라가 수면 바로 위여도 근평면 아래쪽이 잠길 수 있어 여유를 둔다(근평면 반높이보다 크게).
				constexpr f32 lensMargin = 0.25f;
				if (!std::isfinite(restLevel) || cameraPosition.y >= restLevel + reach + lensMargin)
					return false;

				const f32 time = customW < 0.0f ? -customW : static_cast<f32>(TimeManager::Get().GetTotalTime());
				const f32 height = WaterSurface::SampleOcean(spectrum, cameraPosition.x, cameraPosition.z, time, restLevel, waves, waveScale).Height;
				const vec3 absorption = glm::max(material->GetParameter<vec3>("Absorption", vec3(0.35f, 0.07f, 0.03f)), vec3(0.0f));
				const f32 backscattering = std::max(material->GetParameter<f32>("Backscattering", 0.002f), 0.0f);
				const vec3 tint = glm::max(material->GetParameter<vec3>("ScatterTint", vec3(1.0f)), vec3(0.0f));
				if (!finite(absorption) || !std::isfinite(backscattering) || !finite(tint))
					return false;

				result.MinimumAndImmersion = vec4(cameraPosition.x - 50.0f, restLevel - 1000.0f, cameraPosition.z - 50.0f,
					glm::smoothstep(0.0f, 0.18f, height - cameraPosition.y));
				// 아래 세 값은 대기 패스가 물 조명 값을 받지 못한 프레임의 고정 계수 경로용이다(WaterQuery 경로와 같은 값).
				result.MaximumAndDensity = vec4(cameraPosition.x + 50.0f, height, cameraPosition.z + 50.0f, 0.36f);
				result.ScatterColor = vec4(0.022f, 0.17f, 0.25f, 0.0f);
				result.Absorption = vec4(absorption, backscattering);
				result.ScatterTint = vec4(tint, 1.0f);
				result.Surface = vec4(restLevel, waves ? waveScale : 0.0f, reach, customW);
				result.Caustics = vec4(std::max(material->GetParameter<f32>("CausticStrength", 1.0f), 0.0f),
					std::max(material->GetParameter<f32>("RippleStrength", 1.0f), 0.0f), 0.0f, 0.0f);
				if (!std::isfinite(result.Caustics.x) || !std::isfinite(result.Caustics.y))
					result.Caustics = vec4(0.0f);
				if (waterMaterial)
					*waterMaterial = material;
				return true;
			};

			for (auto [entity, renderer, transform] : registry.view<const StaticMeshRendererComponent, const WorldTransformComponent>().each())
			{
				if (!IsComponentEnabled(registry, entity, renderer) || !IsEnvironmentEntityActive(registry, entity))
					continue;
				const auto* material = renderer.materialHandle.Get();
				const auto* vertexShader = material ? material->GetVertexShaderHandle().Get() : nullptr;
				const bool waves = vertexShader && vertexShader->GetKey().find(L"waterSurfaceFlatVS") == wstring::npos;
				if (tryWaterSurface(material, renderer.meshHandle.Get(), transform.worldMatrix, waves, transform.worldMatrix[3].y, renderer.customData.w, 1.0f))
					return result;
			}

			std::optional<WaterQueryResult> slopedWater; // 강·천수 수면 높이, 필요할 때 한 번만 조회
			for (auto [entity, body, transform] : registry.view<const WaterBodyComponent, const WorldTransformComponent>().each())
			{
				// CachedMesh는 TerrainSystem이 렌더 제출 때 만든다. 첫 프레임처럼 아직 없으면 건너뛴다.
				if (!body.CachedMesh || !IsComponentEnabled(registry, entity, body) || !IsEnvironmentEntityActive(registry, entity))
					continue;
				const bool waves = body.BodyType == EWaterBodyType::Ocean && body.UseOceanWaves;
				f32 restLevel = transform.worldMatrix[3].y;
				// 강·천수는 수면이 기울거나 변하므로 정지 수면을 카메라 XZ의 수면 높이(부력과 같은 WaterQuery)로 본다.
				// shortcut: WaterQuery는 겹친 수체 중 가장 높은 수면을 돌려준다, 강·호수가 겹치는 장면이 생기면 엔티티별 질의로 바꾼다.
				if (body.BodyType == EWaterBodyType::River || body.BodyType == EWaterBodyType::ShallowWater)
				{
					if (!slopedWater)
					{
						WaterQueryResult query{};
						slopedWater = WaterQuery::SampleAt(registry, cameraPosition.x, cameraPosition.z, 0.0f, query) ? query : WaterQueryResult{};
					}
					if (!slopedWater->HasWater)
						continue;
					restLevel = slopedWater->WaterHeight;
				}
				// 닫힌 볼륨(R6b)이면 옆면 바닥보다 아래는 물 밖이다. shortcut: 가장 깊은 옆면 바닥 기준이다, 바닥이 고르지 않은 수체에서 틀리면 지점별로 판정한다.
				BoundingBox skirtBounds;
				if (body.CachedSkirtMesh && BoundingBox(body.CachedSkirtMesh->GetMin(), body.CachedSkirtMesh->GetMax()).TryTransformToAABB(transform.worldMatrix, skirtBounds) &&
					cameraPosition.y < skirtBounds.min.y)
					continue;
				const f32 waveScale = waves ? WaterQuery::BodyWaveScale(registry, body, spectrum, restLevel, cameraPosition.x, cameraPosition.z) : 1.0f;
				if (tryWaterSurface(body.WaterMaterial.Get(), body.CachedMesh.get(), transform.worldMatrix, waves, restLevel, 0.0f, waveScale))
					return result;
			}

			// 지형에 칠한 물도 새 물 머티리얼(지형 수면 머티리얼, R6c-1)이면 같은 방식으로 판정한다. 파도는 없고(평면) 정지 수면은 카메라 XZ의 WaterQuery 수면이다.
			// shortcut: WaterQuery는 겹친 물 중 가장 높은 수면이고 물가 칸에서는 마른 정점의 지형 높이와 보간돼 조금 낮다, 물가에서 수면선이 어긋나면 칠한 물 수위를 직접 읽는다.
			for (auto [entity, terrain, transform] : registry.view<const TerrainComponent, const WorldTransformComponent>().each())
			{
				const MaterialInterface* material = terrain.WaterMaterial.Get();
				if (!material || !material->HasParameter("Absorption") || !IsComponentEnabled(registry, entity, terrain) || !IsEnvironmentEntityActive(registry, entity))
					continue;
				if (!slopedWater)
				{
					WaterQueryResult query{};
					slopedWater = WaterQuery::SampleAt(registry, cameraPosition.x, cameraPosition.z, 0.0f, query) ? query : WaterQueryResult{};
				}
				if (!slopedWater->HasWater)
					break;
				// 메시는 카메라 XZ가 칠한 물 범위 안인지 보는 데만 쓴다(청크 LOD면 청크마다).
				const auto tryPainted = [&](const Mesh* mesh) { return tryWaterSurface(material, mesh, transform.worldMatrix, false, slopedWater->WaterHeight, 0.0f, 1.0f); };
				if (terrain.SingleWaterMesh && tryPainted(terrain.SingleWaterMesh.get()))
					return result;
				for (const auto& chunk : terrain.Chunks)
					if (chunk.WaterMesh && tryPainted(chunk.WaterMesh.get()))
						return result;
			}
		}
		// UnderwaterVolumeComponent 박스 밖이라도 실제 수면(W2/W3/W4) 아래로 카메라가 들어가면 수중 효과를 자동 활성화한다.
		if (result.MinimumAndImmersion.w < 1.0f)
		{
			WaterQueryResult water{};
			if (WaterQuery::SampleAt(registry, cameraPosition.x, cameraPosition.z, 0.0f, water) &&
				cameraPosition.y < water.WaterHeight)
			{
				const f32 immersion = glm::smoothstep(0.0f, 0.18f, water.WaterHeight - cameraPosition.y);
				if (immersion > result.MinimumAndImmersion.w)
				{
					result.MinimumAndImmersion = vec4(cameraPosition.x - 50.0f, water.TerrainHeight, cameraPosition.z - 50.0f, immersion);
					result.MaximumAndDensity = vec4(cameraPosition.x + 50.0f, water.WaterHeight, cameraPosition.z + 50.0f, 0.36f);
					result.ScatterColor = vec4(0.022f, 0.17f, 0.25f, 0.0f);
				}
			}
		}
		return result;
	}

	entt::entity FindSceneSky(const entt::registry& registry)
	{
		return FindEnabledEnvironmentComponent<SkyAtmosphereComponent>(registry);
	}

	entt::entity FindSceneSun(const entt::registry& registry)
	{
		return ResolveCelestialLighting(registry).Sun;
	}

	SceneCelestialLighting UpdateSceneCelestialLighting(entt::registry& registry)
	{
		const auto result = ResolveCelestialLighting(registry);
		if (auto* previous = registry.ctx().find<SceneCelestialLighting>())
			*previous = result;
		else
			registry.ctx().emplace<SceneCelestialLighting>(result);
		return result;
	}

	SceneCelestialLighting ReadSceneCelestialLighting(const entt::registry& registry)
	{
		if (const auto* previous = registry.ctx().find<SceneCelestialLighting>())
			return *previous;
		return ResolveCelestialLighting(registry);
	}

	const WindComponent* FindSceneWind(const entt::registry& registry)
	{
		return registry.try_get<WindComponent>(FindEnabledEnvironmentComponent<WindComponent>(registry));
	}

	vec4 ReadSceneWindMotion(const WindComponent* wind)
	{
		if (!wind) return vec4(0.0f);
		const f32 lengthSquared = glm::dot(wind->Direction, wind->Direction);
		const vec2 direction = std::isfinite(lengthSquared) && lengthSquared > 1e-6f
			? wind->Direction * glm::inversesqrt(lengthSquared) : vec2(0.0f);
		const f32 speed = std::isfinite(wind->Speed) ? std::clamp(wind->Speed, 0.0f, 50.0f) : 0.0f;
		const f32 strength = std::isfinite(wind->Strength) ? std::clamp(wind->Strength, 0.0f, 2.0f) : 0.0f;
		return vec4(direction, speed, strength);
	}

	void UpdateSceneWeatherAndWetness(Scene& scene, f32 dt)
	{
		UpdateSceneWeather(scene.GetRegistry(), dt);
		UpdateGroundWetness(scene, dt);
		UpdateSurfaceWetnessReceivers(scene, dt);
	}

	void UpdateSceneWeather(entt::registry& registry, f32 dt)
	{
		const auto entity = FindEnabledEnvironmentComponent<SceneWeatherComponent>(registry);
		const auto* weather = registry.try_get<SceneWeatherComponent>(entity);
		if (!weather || !weather->UseImpactWetness)
			registry.ctx().erase<RainImpactWetness>();
		if (!weather)
		{
			registry.ctx().erase<SceneWeatherTransition>();
			return;
		}
		if (!std::isfinite(dt) || dt <= 0.0f) return;
		if (auto* wetness = registry.ctx().find<RainImpactWetness>())
		{
			uint32 count = 0;
			for (uint32 i = 0; i < wetness->Count; ++i)
			{
				auto patch = wetness->Patches[i];
				const f32 dryingTime = std::max(dt - patch.NormalAndHold.w, 0.0f);
				patch.NormalAndHold.w = std::max(patch.NormalAndHold.w - dt, 0.0f);
				patch.PositionAndStrength.w -= dryingTime / 12.0f;
				if (patch.PositionAndStrength.w > 0.0f) wetness->Patches[count++] = patch;
			}
			wetness->Count = count;
		}

		const vec4 target = WeatherTarget(weather->Condition);
		const f32 baseAccum = std::isfinite(weather->AccumulationAmount) ? std::clamp(weather->AccumulationAmount, 0.0f, 1.0f) : 0.0f;
		auto& state = registry.ctx().emplace<SceneWeatherTransition>();
		if (state.Source != entity)
		{
			registry.ctx().erase<GroundWetnessGrid>();
			state = {};
			state.Source = entity;
			state.Target = weather->Condition;
			state.Start = target;
			state.Current.Overcast = target.x;
			state.Current.Rain = target.y;
			state.Current.Snow = target.z;
			state.Current.Ash = target.w;
			state.Current.Accumulation = baseAccum;
		}
		else if (state.Target != weather->Condition)
		{
			state.Target = weather->Condition;
			state.Start = vec4(state.Current.Overcast, state.Current.Rain, state.Current.Snow, state.Current.Ash);
			state.Elapsed = 0.0f;
			state.Duration = std::isfinite(weather->TransitionSeconds) ? std::clamp(weather->TransitionSeconds, 0.0f, 60.0f) : 5.0f;
		}

		state.Elapsed = std::min(state.Elapsed + dt, state.Duration);
		const f32 progress = state.Duration > 0.0f ? glm::smoothstep(0.0f, 1.0f, state.Elapsed / state.Duration) : 1.0f;
		const vec4 current = glm::mix(state.Start, target, progress);
		state.Current.Overcast = current.x;
		state.Current.Rain = current.y;
		state.Current.Snow = current.z;
		state.Current.Ash = current.w;

		const f32 intensity = ReadRainIntensity(*weather);
		const f32 wetnessTarget = std::min(current.y * intensity, 1.0f);
		state.Current.Wetness += std::clamp(wetnessTarget - state.Current.Wetness, -dt / 24.0f, dt / 8.0f);

		const f32 accumRate = std::isfinite(weather->AccumulationRate) ? std::clamp(weather->AccumulationRate, 0.0f, 0.5f) : 0.02f;
		const f32 meltRate = std::isfinite(weather->MeltRate) ? std::clamp(weather->MeltRate, 0.0f, 0.5f) : 0.01f;
		const f32 solidPrecip = std::max(current.z, current.w) * intensity;
		if (accumRate <= 0.0f && meltRate <= 0.0f)
		{
			state.Current.Accumulation = baseAccum;
		}
		else if (solidPrecip > 0.01f)
		{
			state.Current.Accumulation = std::min(1.0f, std::max(state.Current.Accumulation, baseAccum) + accumRate * std::min(solidPrecip, 2.0f) * dt);
		}
		else
		{
			const f32 rainMeltBoost = 1.0f + current.y * 2.0f;
			const f32 nextAccum = state.Current.Accumulation - meltRate * rainMeltBoost * dt;
			state.Current.Accumulation = std::max(baseAccum, std::max(0.0f, nextAccum));
		}
	}

	SceneWeather ReadSceneWeather(const entt::registry& registry)
	{
		const auto entity = FindEnabledEnvironmentComponent<SceneWeatherComponent>(registry);
		const auto* weather = registry.try_get<SceneWeatherComponent>(entity);
		if (!weather) return {};
		const f32 intensity = ReadRainIntensity(*weather);
		const uint32 accumType = ResolveAccumulationType(*weather);
		const f32 minAlt = std::isfinite(weather->AccumulationMinAltitude) ? weather->AccumulationMinAltitude : -1000.0f;
		const f32 mapScale = std::isfinite(weather->WeatherMapScale) ? std::clamp(weather->WeatherMapScale, 20.0f, 4000.0f) : 250.0f;
		const f32 mapContrast = std::isfinite(weather->WeatherMapContrast) ? std::clamp(weather->WeatherMapContrast, 0.0f, 1.0f) : 0.6f;

		if (const auto* state = registry.ctx().find<SceneWeatherTransition>(); state && state->Source == entity)
		{
			auto result = state->Current;
			result.Rain *= intensity;
			result.Snow *= intensity;
			result.Ash *= intensity;
			result.AccumulationType = accumType;
			result.MinAltitude = minAlt;
			result.WeatherMapScale = mapScale;
			result.WeatherMapContrast = mapContrast;
			result.UseWeatherMap = weather->UseWeatherMap;
			result.RenderRain = weather->RenderRain;
			result.UseImpactWetness = weather->UseImpactWetness;
			return result;
		}
		const vec4 target = WeatherTarget(weather->Condition);
		SceneWeather result{};
		result.Overcast = target.x;
		result.Rain = target.y * intensity;
		result.Snow = target.z * intensity;
		result.Ash = target.w * intensity;
		result.Accumulation = std::isfinite(weather->AccumulationAmount) ? std::clamp(weather->AccumulationAmount, 0.0f, 1.0f) : 0.0f;
		result.AccumulationType = accumType;
		result.MinAltitude = minAlt;
		result.WeatherMapScale = mapScale;
		result.WeatherMapContrast = mapContrast;
		result.UseWeatherMap = weather->UseWeatherMap;
		result.RenderRain = weather->RenderRain;
		result.UseImpactWetness = weather->UseImpactWetness;
		return result;
	}

	std::vector<SceneRainBox> CollectSceneRainBoxes(const entt::registry& registry)
	{
		std::vector<SceneRainBox> boxes;
		for (auto [entity, rain, transform] : registry.view<const RainVolumeComponent, const WorldTransformComponent>().each())
		{
			if (!IsComponentEnabled(registry, entity, rain) || !IsEnvironmentEntityActive(registry, entity) || !std::isfinite(rain.Intensity))
				continue;
			const vec3 center(transform.worldMatrix[3]);
			const vec3 extent = rain.HalfExtents;
			if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
				!std::isfinite(extent.x) || !std::isfinite(extent.y) || !std::isfinite(extent.z) ||
				glm::any(glm::lessThanEqual(extent, vec3(0.0f))))
				continue;
			const vec3 halfExtents = glm::min(extent, vec3(1000.0f));
			boxes.push_back({ center - halfExtents, center + halfExtents, std::clamp(rain.Intensity, 0.0f, MaxSceneRainIntensity) });
		}
		return boxes;
	}

	f32 ResolveSceneRainAt(const vec3& position, f32 sceneRain, std::span<const SceneRainBox> boxes)
	{
		f32 localRain = -1.0f;
		for (const auto& box : boxes)
			if (glm::all(glm::greaterThanEqual(position, box.Minimum)) && glm::all(glm::lessThanEqual(position, box.Maximum)))
				localRain = std::max(localRain, box.Intensity);
		return localRain >= 0.0f ? localRain : sceneRain;
	}

	void UpdateGroundWetness(Scene& scene, f32 dt)
	{
		auto& registry = scene.GetRegistry();
		auto& context = registry.ctx();
		auto* transition = context.find<SceneWeatherTransition>();
		const auto entity = transition ? transition->Source : entt::entity(entt::null);
		const auto* config = registry.try_get<SceneWeatherComponent>(entity);
		const auto* transform = registry.try_get<WorldTransformComponent>(entity);
		const vec3 center = transform ? vec3(transform->worldMatrix[3]) : vec3(0.0f);
		if (!config || !config->UseImpactWetness || !transform || !std::isfinite(config->GroundWetnessWidth) ||
			config->GroundWetnessWidth <= 0.0f || !std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z))
		{
			context.erase<GroundWetnessGrid>();
			return;
		}
		if (!std::isfinite(dt) || dt <= 0.0f) return;

		auto& grid = context.emplace<GroundWetnessGrid>();
		const f32 width = std::clamp(config->GroundWetnessWidth, 0.5f, 32.0f);
		const vec4 region(center, width);
		if (grid.CenterAndWidth != region)
		{
			grid.CenterAndWidth = region;
			grid.Water.fill(vec4(0.0f));
		}
		// shortcut: a CPU grid for a single plane, move to tiled textures for larger wet surfaces.
		const f32 cellSize = width / GroundWetnessGrid::Side;
		const f32 maxStep = std::min(0.1f, cellSize * cellSize / 0.08f);
		f32 remaining = dt;
		while (remaining > 0.0f)
		{
			const f32 step = std::min(remaining, maxStep);
			const f32 diffusion = 0.01f * step / (cellSize * cellSize);
			const f32 retention = std::exp(-0.69314718f * step / 30.0f);
			const auto previous = grid.Water;
			for (uint32 z = 0; z < grid.Side; ++z)
			for (uint32 x = 0; x < grid.Side; ++x)
			{
				const uint32 i = z * grid.Side + x;
				const f32 water = previous[i / 4][i % 4];
				f32 flow = 0.0f;
				const uint32 neighbors[] = { x > 0 ? i - 1 : i, x + 1 < grid.Side ? i + 1 : i,
					z > 0 ? i - grid.Side : i, z + 1 < grid.Side ? i + grid.Side : i };
				for (const auto neighbor : neighbors)
					flow += previous[neighbor / 4][neighbor % 4] - water;
				grid.Water[i / 4][i % 4] = std::clamp((water + diffusion * flow) * retention, 0.0f, 1.0f);
			}
			remaining -= step;
		}
	}

	void UpdateSurfaceWetnessReceivers(Scene& scene, f32 dt)
	{
		if (!std::isfinite(dt) || dt <= 0.0f) return;
		auto& registry = scene.GetRegistry();
		auto receivers = registry.view<SurfaceWetnessReceiverComponent, const SkinnedMeshRendererComponent, const WorldTransformComponent>();
		if (receivers.size_hint() == 0) return;
		const auto weather = ReadSceneWeather(registry);
		const auto boxes = CollectSceneRainBoxes(registry);
		for (auto [entity, receiver, mesh, transform] : receivers.each())
		{
			if (!IsEnvironmentEntityActive(registry, entity) || !IsComponentEnabled(registry, entity, receiver) ||
				!IsComponentEnabled(registry, entity, mesh)) continue;

			const auto animator = FindAnimatorEntityInAncestors(registry, entity);
			const auto* rootTransform = registry.try_get<WorldTransformComponent>(animator);
			const mat4& world = rootTransform ? rootTransform->worldMatrix : transform.worldMatrix;
			const vec3 sample(world * vec4(receiver.SamplePoint, 1.0f));
			const f32 exposure = std::isfinite(receiver.Exposure) ? std::clamp(receiver.Exposure, 0.0f, 1.0f) : 0.0f;
			f32 rain = 0.0f;
			if (exposure > 0.0f && std::isfinite(sample.x) && std::isfinite(sample.y) && std::isfinite(sample.z))
			{
				rain = ResolveSceneRainAt(sample, weather.Rain, boxes) * exposure;
				if (rain > 0.0f)
				{
					const vec3 up(0.0f, 1.0f, 0.0f);
					RaycastQuery query;
					query.maxDistance = 30.0f;
					query.ignoreEntity = animator != entt::null ? animator : entity;
					SceneRaycastHit hit;
					if (PhysicsSystem::Raycast(scene, Ray(sample + up * 0.05f, up), hit, query)) rain = 0.0f;
				}
			}

			const bool cloth = receiver.Response == EWetSurfaceResponse::Cloth;
			const auto integrate = [dt](f32 current, f32 supply, f32 drying)
			{
				const f32 rate = supply + drying;
				return glm::mix(supply / rate, current, std::exp(-rate * dt));
			};
			const f32 absorbed = rain * (cloth ? 0.38f : 0.025f);
			const f32 film = rain * (cloth ? 0.10f + 0.12f * receiver.AbsorbedWater : 0.56f);
			receiver.AbsorbedWater = integrate(receiver.AbsorbedWater, absorbed, 0.055f);
			receiver.SurfaceWater = integrate(receiver.SurfaceWater, film, cloth ? 0.40f : 0.24f);
		}
	}

	const RainImpactWetness* ReadRainImpactWetness(const entt::registry& registry)
	{
		return registry.ctx().find<RainImpactWetness>();
	}

	void AddRainWetnessImpact(entt::registry& registry, const vec3& position, const vec3& normal, f32 intensity)
	{
		const f32 normalLength = glm::dot(normal, normal);
		if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
			!std::isfinite(normalLength) || normalLength < 1e-6f || !std::isfinite(intensity) || intensity <= 0.0f)
			return;

		const vec3 direction = normal * glm::inversesqrt(normalLength);
		if (auto* grid = registry.ctx().find<GroundWetnessGrid>(); grid && grid->CenterAndWidth.w > 0.0f &&
			direction.y >= 0.9f && std::abs(position.y - grid->CenterAndWidth.y) <= 0.04f)
		{
			const vec2 uv = (vec2(position.x, position.z) - vec2(grid->CenterAndWidth.x, grid->CenterAndWidth.z)) /
				grid->CenterAndWidth.w + 0.5f;
			if (glm::all(glm::greaterThanEqual(uv, vec2(0.0f))) && glm::all(glm::lessThanEqual(uv, vec2(1.0f))))
			{
				const f32 cellSize = grid->CenterAndWidth.w / grid->Side;
				const vec2 cell = uv * static_cast<f32>(grid->Side) - 0.5f;
				const f32 radius = std::max(0.18f / cellSize, 1.0f);
				const glm::ivec2 first = glm::max(glm::ivec2(glm::floor(cell - radius)), glm::ivec2(0));
				const glm::ivec2 last = glm::min(glm::ivec2(glm::ceil(cell + radius)), glm::ivec2(grid->Side - 1));
				for (int z = first.y; z <= last.y; ++z)
				for (int x = first.x; x <= last.x; ++x)
				{
					const f32 weight = 1.0f - glm::smoothstep(0.0f, radius, glm::length(vec2(x, z) - cell));
					const uint32 i = z * grid->Side + x;
					auto& water = grid->Water[i / 4][i % 4];
					water = std::min(1.0f, water + 0.65f * weight);
				}
				return;
			}
		}

		const f32 amount = std::min(intensity, 1.5f) * 0.32f;
		constexpr f32 holdSeconds = 1.5f;
		auto& wetness = registry.ctx().emplace<RainImpactWetness>();
		RainWetnessPatch* receiver = nullptr;
		f32 nearestDistanceSquared = 0.42f * 0.42f;
		for (uint32 i = 0; i < wetness.Count; ++i)
		{
			auto& patch = wetness.Patches[i];
			const vec3 delta = position - vec3(patch.PositionAndStrength);
			const f32 distanceSquared = glm::dot(delta, delta);
			if (distanceSquared < nearestDistanceSquared && glm::dot(direction, vec3(patch.NormalAndHold)) > 0.9f &&
				std::abs(glm::dot(delta, direction)) < 0.04f)
			{
				receiver = &patch;
				nearestDistanceSquared = distanceSquared;
			}
		}
		if (receiver)
		{
			receiver->PositionAndStrength.w = std::min(1.0f, receiver->PositionAndStrength.w + amount);
			receiver->NormalAndHold.w = holdSeconds;
		}
		// shortcut: keep wet patches until they dry, use a surface mask for broader coverage.
		else if (wetness.Count < RainImpactWetness::Capacity)
			wetness.Patches[wetness.Count++] = { vec4(position, amount), vec4(direction, holdSeconds) };
	}

	SceneEnvironment ResolveSceneEnvironment(const entt::registry& registry)
	{
		const auto* wetness = registry.try_get<SurfaceWetnessComponent>(FindEnabledEnvironmentComponent<SurfaceWetnessComponent>(registry));
		const f32 surfaceWetness = wetness && std::isfinite(wetness->Wetness) ? std::clamp(wetness->Wetness, 0.0f, 1.0f) : 0.0f;
		const auto weather = ReadSceneWeather(registry);
		return {
			registry.try_get<SkyAtmosphereComponent>(FindSceneSky(registry)),
			ReadSceneCelestialLighting(registry),
			registry.try_get<VolumetricCloudComponent>(FindEnabledEnvironmentComponent<VolumetricCloudComponent>(registry)),
			FindSceneWind(registry),
			registry.try_get<FogComponent>(FindEnabledEnvironmentComponent<FogComponent>(registry)),
			weather.UseImpactWetness ? surfaceWetness : std::max(surfaceWetness, weather.Wetness),
			weather
		};
	}
}
