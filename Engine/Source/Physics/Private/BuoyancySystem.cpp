#include "BuoyancySystem.h"
#include "PhysicsDomainHooks.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "Functions.h"
#include "HierarchyComponent.h"
#include "PhysicsSystem.h"
#include "Scene.h"
#include "TimeManager.h"
#include "WorldTransformComponent.h"
#include <algorithm>
#include <cmath>

namespace Engine
{
    namespace
    {
        constexpr f32 kBuoyancyMaxDt = 1.0f / 30.0f;
        constexpr int32 kBuoyancyPontoonCount = 8;
    }

    EResult BuoyancySystem::Initialize(void* arg)
    {
        (void)arg;
        return EResult::Success;
    }

    BuoyancySystem* BuoyancySystem::Create(void* arg)
    {
        auto* system = new BuoyancySystem();
        if (system->Initialize(arg) != EResult::Success)
        {
            Safe_Release(system);
            return nullptr;
        }
        return system;
    }

    void BuoyancySystem::Free() {}

    void BuoyancySystem::Apply(BuoyancyComponent& buoyancy, RigidBodyComponent& body, const mat4& worldMatrix, f32 time, const vec3& gravity, const entt::registry* sceneRegistry)
    {
        buoyancy.SubmergedRatio = 0.f;
        buoyancy.SurfaceVelocity = vec3(0.f);
        buoyancy.SurfaceRestOffset = vec2(0.f);
        const f32 gravityMagnitude = glm::length(gravity);
        if (!std::isfinite(time) || !std::isfinite(buoyancy.FluidDensity) || !std::isfinite(buoyancy.BodyVolume) ||
            buoyancy.FluidDensity <= 0.f || buoyancy.BodyVolume <= 0.f || !std::isfinite(gravityMagnitude) || gravityMagnitude <= 0.f ||
            !IsFinite(buoyancy.PontoonHalfExtents) || !IsFinite(body.LinearVelocity) || !IsFinite(body.AngularVelocity))
            return;

        const vec3 center = vec3(worldMatrix[3]);
        const f32 volumePerPontoon = buoyancy.BodyVolume / static_cast<f32>(kBuoyancyPontoonCount);
        // 폰툰은 상자 위·아래 절반의 중심(±hy/2)에 두고, 반지름이 그 절반 두께의 절반 이상이어야 평평한 물에서 잠긴 부피가 상자와 같다.
        // 꼭짓점(±hy)에 작은 구를 두면 두 층 사이에 부력이 변하지 않는 구간이 생겨 잠김 깊이가 틀리고 상자가 떠다닌다.
        const f32 layerHalfHeight = 0.5f * std::abs(buoyancy.PontoonHalfExtents.y) * glm::length(vec3(worldMatrix[1]));
        const f32 radius = std::max(std::max(0.f, buoyancy.PontoonRadius), std::isfinite(layerHalfHeight) ? layerHalfHeight : 0.f);
        const f32 dragPerPontoon = std::max(0.f, buoyancy.LinearDrag) / static_cast<f32>(kBuoyancyPontoonCount);

        // shortcut: 몸체마다 스펙트럼을 다시 만든다(파도 16개). 부력 물체가 많아 비용이 보이면 씬 단위로 캐시한다.
        const WaterSurface::OceanSpectrum spectrum = WaterSurface::ResolveOceanSpectrum(sceneRegistry);
        vec3 force(0.f);
        vec3 torque(0.f);
        f32 submergedSum = 0.f;
        vec3 surfaceVelocitySum(0.f);
        vec2 restOffsetSum(0.f);
        for (int i = 0; i < kBuoyancyPontoonCount; ++i)
        {
            const vec3 local((i & 1) ? buoyancy.PontoonHalfExtents.x : -buoyancy.PontoonHalfExtents.x,
                (i & 2) ? 0.5f * buoyancy.PontoonHalfExtents.y : -0.5f * buoyancy.PontoonHalfExtents.y,
                (i & 4) ? buoyancy.PontoonHalfExtents.z : -buoyancy.PontoonHalfExtents.z);
            const vec3 point = vec3(worldMatrix * vec4(local, 1.f));
            WaterSurface::Sample surface = WaterSurface::SampleOcean(spectrum, point.x, point.z, time, buoyancy.WaterLevel, buoyancy.UseOceanWaves);
            if (sceneRegistry)
            {
                PhysicsWaterSample query{};
                if (const auto& terrainHooks = PhysicsDomainHooks::GetTerrainHooks();
                    terrainHooks.SampleWaterAt && terrainHooks.SampleWaterAt(*sceneRegistry, point.x, point.z, time, query))
                {
                    surface.Height = query.Height;
                    surface.Normal = query.Normal;
                    surface.Velocity = query.Velocity;
                    surface.RestOffset = query.RestOffset;
                }
            }
            const f32 submerged = WaterSurface::SubmergedFraction(point.y, surface.Height, radius);
            if (submerged <= 0.f)
                continue;
            submergedSum += submerged;
            surfaceVelocitySum += submerged * surface.Velocity;
            restOffsetSum += submerged * surface.RestOffset;

            const vec3 arm = point - center;
            const vec3 pointVelocity = body.LinearVelocity + glm::cross(body.AngularVelocity, arm);
            // 부력은 항상 위쪽(+Y). 크기는 밀도 × 중력 × 잠긴 부피다.
            vec3 pontoonForce(0.f, buoyancy.FluidDensity * gravityMagnitude * volumePerPontoon * submerged, 0.f);
            // 수면이 움직이는 속도에 대한 상대 속도로 항력을 준다(떠내려가는 물체가 물과 같이 움직인다).
            pontoonForce -= dragPerPontoon * submerged * (pointVelocity - surface.Velocity);

            force += pontoonForce;
            torque += glm::cross(arm, pontoonForce);
        }

        buoyancy.SubmergedRatio = submergedSum / static_cast<f32>(kBuoyancyPontoonCount);
        if (submergedSum <= 0.f)
            return;
        buoyancy.SurfaceVelocity = surfaceVelocitySum / submergedSum;
        buoyancy.SurfaceRestOffset = restOffsetSum / submergedSum;

        torque -= std::max(0.f, buoyancy.AngularDrag) * buoyancy.SubmergedRatio * body.AngularVelocity;
        if (!IsFinite(force) || !IsFinite(torque))
            return;
        body.AccumulatedForce += force;
        body.AccumulatedTorque += torque;
    }

    void BuoyancySystem::OnFixedUpdate(entt::registry& globalRegistry, const vector<Scene*>& activeScenes, f32 dt)
    {
        (void)globalRegistry;
        if (!std::isfinite(dt) || dt <= 0.f)
            return;
        dt = std::min(dt, kBuoyancyMaxDt);
        // oceanVS의 commonData.Time과 같은 시계(렌더러가 TimeManager의 총 시간을 float으로 넘긴다)를 쓴다.
        const f32 time = static_cast<f32>(TimeManager::Get().GetTotalTime());
        const vec3 gravity = PhysicsSystem::GetSettings().Gravity3D;

        for (Scene* scene : activeScenes)
        {
            if (!scene || !scene->IsActive() || scene->IsPaused()) continue;
            auto& world = scene->GetRegistry();
            for (auto entity : world.view<BuoyancyComponent, RigidBodyComponent, WorldTransformComponent>())
            {
                if (!IsComponentEnabled<BuoyancyComponent>(world, entity) || !IsComponentEnabled<RigidBodyComponent>(world, entity)) continue;
                auto& body = world.get<RigidBodyComponent>(entity);
                if (body.BodyType != ERigidBodyType::Dynamic) continue;

                const auto* flag = world.try_get<FlagComponent>(entity);
                if (flag && (!flag->IsActive() || HasFlag(flag->flags, EEntityFlag::Paused) || HasFlag(flag->flags, EEntityFlag::Dead)))
                    continue;
                // PhysicsSystem은 부모가 있는 강체를 적분하지 않으므로 힘도 주지 않는다.
                const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
                if (hierarchy && hierarchy->parent != entt::null) continue;

                auto& buoyancy = world.get<BuoyancyComponent>(entity);
                Apply(buoyancy, body, world.get<WorldTransformComponent>(entity).worldMatrix, time, gravity, &world);
                if (buoyancy.SubmergedRatio > 0.f)
                    body.WakeUp();
            }
        }
    }
}
