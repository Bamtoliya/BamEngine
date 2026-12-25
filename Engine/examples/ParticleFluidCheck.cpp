#include "ParticleFluidVolumeComponent.h"
#include "ParticleFluidSimulationManager.h"
#include "ColliderComponent.h"
#include "ComponentEnable.h"
#include <algorithm>
#include "FlagComponent.h"
#include "RHITexture.h"
#include "SceneEnvironment.h"
#include "WindComponent.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <cstdio>

using namespace Engine;

namespace
{
    int g_Failures = 0;

    void Expect(bool condition, const char* message)
    {
        if (condition) return;
        std::fprintf(stderr, "ParticleFluidCheck failed: %s\n", message);
        ++g_Failures;
    }

    bool Near(f32 a, f32 b, f32 tolerance = 1e-5f)
    {
        return std::abs(a - b) <= tolerance;
    }

    void CheckSsfrExtent()
    {
        Expect(ResolveParticleFluidSsfrExtent(1920u, 1080u, 0.5f) == glm::uvec2(960u, 540u), "half-resolution SSFR extent");
        Expect(ResolveParticleFluidSsfrExtent(1920u, 1080u, 0.75f) == glm::uvec2(1440u, 810u), "three-quarter SSFR extent");
        Expect(ResolveParticleFluidSsfrExtent(1920u, 1080u, 1.0f) == glm::uvec2(1920u, 1080u), "full-resolution SSFR extent");
        Expect(ResolveParticleFluidSsfrExtent(3840u, 2160u, 1.0f) == glm::uvec2(1920u, 1080u), "SSFR pixel budget cap");
        Expect(ResolveParticleFluidSsfrExtent(1u, 1u, 0.5f) == glm::uvec2(1u, 1u), "small viewport must not be enlarged");
        Expect(ResolveParticleFluidSsfrExtent(0u, 1080u, 1.0f) == glm::uvec2(0u), "zero viewport must be rejected");
        Expect(ResolveParticleFluidSsfrExtent(1920u, 1080u, std::nanf("")) == glm::uvec2(1440u, 810u), "invalid scale falls back to default");
    }

    void CheckComponentDefaults()
    {
        ParticleFluidVolumeComponent comp{};
        Expect(comp.IsEnabled, "default IsEnabled must be true");
        Expect(comp.*ParticleFluidVolumeComponent::ComponentEnableMember, "ComponentEnableMember must point to IsEnabled");
        comp.*ParticleFluidVolumeComponent::ComponentEnableMember = false;
        Expect(!comp.IsEnabled, "mutating ComponentEnableMember must update IsEnabled");

        Expect(comp.SurfaceMode == EParticleFluidSurfaceMode::ScreenSpaceFluid, "default SurfaceMode must be ScreenSpaceFluid");
        Expect(comp.EmitterShape == EParticleFluidEmitterShape::Box, "default EmitterShape must be Box");
        Expect(comp.ParticleBudget == EParticleFluidBudget::High, "default ParticleBudget must be High (32K)");
        Expect(comp.AppearanceProfile == EParticleFluidAppearanceProfile::AeratedWaterfall, "default AppearanceProfile must be AeratedWaterfall");
        Expect(Near(comp.AerationStrength, PBF_DEFAULT_WATERFALL_AERATION), "default AerationStrength must match waterfall default");
        Expect(Near(ResolveParticleFluidAerationStrength(EParticleFluidAppearanceProfile::ClearLiquid, 0.9f), 0.0f),
            "ClearLiquid profile must force zero aeration");
        Expect(Near(ResolveParticleFluidAerationStrength(EParticleFluidAppearanceProfile::AeratedWaterfall, 0.0f), PBF_DEFAULT_WATERFALL_AERATION),
            "AeratedWaterfall profile must use default waterfall aeration");
        Expect(Near(ResolveParticleFluidAerationStrength(EParticleFluidAppearanceProfile::Custom, 0.35f), 0.35f),
            "Custom profile must honor AerationStrength");
        Expect(Near(ResolveParticleFluidAerationStrength(EParticleFluidAppearanceProfile::Custom, -0.5f), 0.0f) &&
            Near(ResolveParticleFluidAerationStrength(EParticleFluidAppearanceProfile::Custom, 2.0f), 1.0f) &&
            Near(ResolveParticleFluidAerationStrength(EParticleFluidAppearanceProfile::Custom, std::nanf("")), 0.0f),
            "Custom profile aeration must clamp invalid/out-of-range values");
        Expect(Near(comp.BoundsHalfExtents.x, 8.0f) && Near(comp.BoundsHalfExtents.y, 10.0f) && Near(comp.BoundsHalfExtents.z, 8.0f),
            "default BoundsHalfExtents must be (8, 10, 8)");
        Expect(Near(comp.ParticleRadius, 0.08f), "default ParticleRadius must be 0.08");
        Expect(Near(comp.RestDensity, 1000.0f), "default RestDensity must be 1000.0");
        Expect(Near(comp.Viscosity, 0.04f), "default Viscosity must be 0.04");
        Expect(Near(comp.SurfaceTension, 0.002f), "default SurfaceTension must be 0.002");
        Expect(Near(comp.EmissionRate, 4000.0f), "default EmissionRate must be 4000.0");
        Expect(comp.EnableWhitewater && comp.EnableTerrainCollision && comp.EnableColliderCollision && comp.EnableInteractors && comp.UseSceneWind,
            "default interaction/whitewater/collider/wind toggles must be enabled");
        Expect(!comp.ContainInBox, "default ContainInBox must be false (open side boundaries for waterfall/splash)");
    }

    void CheckBudgetAndBufferSpecs()
    {
        static_assert(sizeof(GpuFluidParticleState) == 64, "GpuFluidParticleState must be 64 bytes");
        Expect(PBF_WORKGROUP_SIZE == 256u, "PBF workgroup size must be 256");
        Expect(PBF_MAX_ACTIVE_VOLUMES == 2u, "PBF max active volumes must be 2");
        Expect(PBF_SDF_GRID_DIMENSION == 64u, "SDF grid dimension must be 64");

        Expect(GetParticleFluidMaxCount(EParticleFluidBudget::Low) == 8192u, "Low budget must be 8192");
        Expect(GetParticleFluidMaxCount(EParticleFluidBudget::Medium) == 16384u, "Medium budget must be 16384");
        Expect(GetParticleFluidMaxCount(EParticleFluidBudget::High) == 32768u, "High budget must be 32768");
        Expect(GetParticleFluidMaxCount(EParticleFluidBudget::Ultra) == 65536u, "Ultra budget must be 65536");

        Expect(GetParticleFluidDispatchGroups(32768u) == 128u, "32768 particles must dispatch 128 groups");
        Expect(GetParticleFluidDispatchGroups(32769u) == 129u, "non-multiple particle count must round up dispatch groups");

        Expect(Near(GetParticleFluidKernelRadius(0.08f), 0.176f), "kernel radius must be 2.2 * particleRadius");
        Expect(Near(GetParticleFluidKernelRadius(0.0f), 0.02f * 2.2f), "too-small particle radius must clamp to 0.02m");
        Expect(Near(GetParticleFluidKernelRadius(5.0f), 1.0f * 2.2f), "too-large particle radius must clamp to 1.0m");

        const uint64 ssfrBytes = EstimateParticleFluidVramBytes(EParticleFluidBudget::High, EParticleFluidSurfaceMode::ScreenSpaceFluid);
        const uint64 sdfBytes = EstimateParticleFluidVramBytes(EParticleFluidBudget::High, EParticleFluidSurfaceMode::SdfVolume3D);
        Expect(ssfrBytes == 32768ull * 64ull + 32768ull * 16ull + 65536ull * 8ull + PBF_CONTACT_BYTES,
            "SSFR estimate must include the GPU contact table");
        static_assert(PBF_CONTACT_BYTES == 16u + 2048u * 64u);
        static_assert(PbfContactOffset(65536u) == 524288u);
        static_assert(GetParticleFluidMaxCount(EParticleFluidBudget::Ultra) <= 65536u);
        Expect(ActiveParticleFluidView{}.ContactOffsetBytes == 0u, "no contacts until a successful finalize");
        Expect(sdfBytes - ssfrBytes == 64ull * 64ull * 64ull * 4ull, "SDF mode must add exactly 1 MiB for 2x 64^3 R16F textures");

        RHITextureDesc sdfDesc{};
        sdfDesc.width = PBF_SDF_GRID_DIMENSION;
        sdfDesc.height = PBF_SDF_GRID_DIMENSION;
        sdfDesc.depth = PBF_SDF_GRID_DIMENSION;
        sdfDesc.dimension = ETextureDimension::Texture3D;
        sdfDesc.format = ETextureFormat::R16_FLOAT;
        sdfDesc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
        Expect(GetUncompressedBytesPerPixel(sdfDesc.format) == 2u, "SDF 3D texture format must be 2 bytes/voxel");
        Expect(HasFlag(sdfDesc.usage, ETextureUsage::Sampler) && HasFlag(sdfDesc.usage, ETextureUsage::ComputeReadWrite),
            "SDF 3D texture must support SRV + UAV");
    }

    void CheckPbfSimParamsAndPhysics()
    {
        static_assert(sizeof(PbfInteractorData) == 32, "PbfInteractorData must be 32 bytes");
        static_assert(sizeof(PbfObstacleData) == 80, "PbfObstacleData must be 80 bytes");
        static_assert(sizeof(PbfSimParams) == 1920, "PbfSimParams must be 1920 bytes");
        static_assert(offsetof(PbfSimParams, ContactCapacity) == 184);
        static_assert(offsetof(PbfSimParams, ContactLocalToWorld) == 1728);
        static_assert(offsetof(PbfSimParams, ContactNormalToWorld) == 1792);
        static_assert(offsetof(PbfSimParams, ObstacleOwners) == 1856);

        ParticleFluidVolumeComponent vol{};
        vol.ParticleBudget = EParticleFluidBudget::Medium; // 16384
        vol.ParticleRadius = 0.1f;
        vol.UseSceneWind = true;

        WindComponent wind{};
        wind.Direction = vec2(1.0f, 0.0f);
        wind.Speed = 5.0f;
        wind.Strength = 0.4f;
        const vec4 windMotion = ReadSceneWindMotion(&wind); // worldWind = (+2, 0, 0)

        // Y축 +90도 회전: 월드 +X 바람 -> 로컬 +Z, 월드 중력 -Y -> 로컬 -Y 유지
        const mat4 rotY90 = glm::rotate(mat4(1.0f), glm::radians(90.0f), vec3(0.0f, 1.0f, 0.0f));
        const PbfSimParams params = BuildPbfSimParams(vol, rotY90, windMotion, 0.1f, 2.0f, 20000u, 120u, 7u, false);

        Expect(params.MaxParticles == 16384u, "Medium budget must set MaxParticles to 16384");
        Expect(params.SpawnStartIndex == (20000u % 16384u), "SpawnStartIndex must wrap modulo MaxParticles");
        Expect(params.SpawnCount == 120u, "SpawnCount must be preserved");
        Expect(Near(params.DeltaTime, 1.0f / 45.0f), "large dt must clamp to 1/45s for PBF stability");
        Expect(params.Poly6Coeff > 0.0f && params.SpikyGradCoeff < 0.0f && params.ParticleMass > 0.0f,
            "SPH Poly6/Spiky kernel coefficients and mass must be valid");
        Expect(Near(params.GravityLocal.x, 0.0f, 1e-4f) && Near(params.GravityLocal.y, -9.81f, 1e-3f) && Near(params.GravityLocal.z, 0.0f, 1e-4f),
            "Y-rotated volume must preserve local gravity along -Y");
        Expect(Near(params.LocalWindAccel.x, 0.0f, 1e-4f) && Near(params.LocalWindAccel.y, 0.0f, 1e-4f) && Near(params.LocalWindAccel.z, 2.0f, 1e-4f),
            "Y+90 deg rotated volume must map world +X wind to local +Z");
        Expect((params.Flags & PBF_FLAG_TERRAIN_COLLISION) != 0u && (params.Flags & PBF_FLAG_COLLIDER_COLLISION) != 0u &&
            (params.Flags & PBF_FLAG_WHITEWATER) != 0u && (params.Flags & PBF_FLAG_RESET) == 0u,
            "simulation flags must match component toggles");
    }

    void CheckPbfObstacleCollectionAndTransform()
    {
        entt::registry registry;
        const auto fluidEntity = registry.create();
        {
            // 유체 엔티티 자신에 붙은 콜라이더는 자기 자신 충돌에서 제외되어야 함
            auto& selfCol = registry.emplace<ColliderComponent>(fluidEntity);
            (void)selfCol.SetShape(BoxShape{ vec3(4.0f, 4.0f, 4.0f) });
            auto& wt = registry.emplace<WorldTransformComponent>(fluidEntity);
            wt.worldMatrix = glm::translate(mat4(1.0f), vec3(10.0f, 0.0f, 0.0f));
            registry.emplace<FlagComponent>(fluidEntity);
        }

        // 1. 회전 + 스케일된 Box 바위 장애물
        const auto boxEntity = registry.create();
        {
            auto& col = registry.emplace<ColliderComponent>(boxEntity);
            (void)col.SetShape(BoxShape{ vec3(2.0f, 4.0f, 1.0f) });
            (void)col.SetOffset(vec3(0.0f, 0.5f, 0.0f));
            ColliderSettings s{};
            s.Friction = 0.4f;
            (void)col.SetSettings(s);
            auto& wt = registry.emplace<WorldTransformComponent>(boxEntity);
            wt.worldMatrix = glm::translate(mat4(1.0f), vec3(12.0f, 1.0f, 0.0f)) *
                glm::rotate(mat4(1.0f), glm::radians(90.0f), vec3(0.0f, 1.0f, 0.0f));
            registry.emplace<FlagComponent>(boxEntity);
        }

        // 2. Sphere 장애물
        const auto sphereEntity = registry.create();
        {
            auto& col = registry.emplace<ColliderComponent>(sphereEntity);
            (void)col.SetShape(SphereShape{ 1.25f });
            auto& wt = registry.emplace<WorldTransformComponent>(sphereEntity);
            wt.worldMatrix = glm::translate(mat4(1.0f), vec3(9.0f, 2.0f, 1.0f));
            registry.emplace<FlagComponent>(sphereEntity);
        }

        // 3. Capsule 장애물
        const auto capsuleEntity = registry.create();
        {
            auto& col = registry.emplace<ColliderComponent>(capsuleEntity);
            (void)col.SetShape(CapsuleShape{ 0.5f, 3.0f }); // halfCyl = 1.0
            auto& wt = registry.emplace<WorldTransformComponent>(capsuleEntity);
            wt.worldMatrix = glm::translate(mat4(1.0f), vec3(11.0f, -1.0f, -1.0f));
            registry.emplace<FlagComponent>(capsuleEntity);
        }

        // 4. Trigger & Disabled & 범위 밖 장애물 (모두 필터링되어야 함)
        const auto triggerEntity = registry.create();
        {
            auto& col = registry.emplace<ColliderComponent>(triggerEntity);
            ColliderSettings s{};
            s.IsTrigger = true;
            (void)col.SetSettings(s);
            auto& wt = registry.emplace<WorldTransformComponent>(triggerEntity);
            wt.worldMatrix = glm::translate(mat4(1.0f), vec3(10.0f, 0.0f, 0.0f));
            registry.emplace<FlagComponent>(triggerEntity);
        }
        const auto disabledEntity = registry.create();
        {
            auto& col = registry.emplace<ColliderComponent>(disabledEntity);
            ColliderSettings s{};
            s.Enabled = false;
            (void)col.SetSettings(s);
            auto& wt = registry.emplace<WorldTransformComponent>(disabledEntity);
            wt.worldMatrix = glm::translate(mat4(1.0f), vec3(10.0f, 0.0f, 0.0f));
            registry.emplace<FlagComponent>(disabledEntity);
        }
        const auto farEntity = registry.create();
        {
            auto& col = registry.emplace<ColliderComponent>(farEntity);
            (void)col.SetShape(BoxShape{ vec3(1.0f) });
            auto& wt = registry.emplace<WorldTransformComponent>(farEntity);
            wt.worldMatrix = glm::translate(mat4(1.0f), vec3(120.0f, 0.0f, 0.0f));
            registry.emplace<FlagComponent>(farEntity);
        }

        std::unordered_map<entt::entity, vec3> prevPos;
        prevPos[boxEntity] = vec3(11.0f, 1.5f, 0.0f); // dx = +1.0m over dt=0.5s -> vx = +2.0 m/s
        std::unordered_map<entt::entity, vec3> nextPos;
        const auto worldObs = CollectPbfWorldObstacles(registry, prevPos, nextPos, 0.5f);
        // self + box + sphere + capsule + far = 5 (trigger/disabled 제외)
        Expect(worldObs.size() == 5u, "CollectPbfWorldObstacles must filter trigger and disabled colliders");

        ParticleFluidVolumeComponent vol{};
        const mat4 fluidWorld = glm::translate(mat4(1.0f), vec3(10.0f, 0.0f, 0.0f));
        PbfSimParams params = BuildPbfSimParams(vol, fluidWorld, vec4(0.0f), 0.016f, 1.0f, 0u, 0u, 1u, false);
        const uint32 added = PopulatePbfLocalObstacles(params, fluidEntity, glm::inverse(fluidWorld), worldObs);
        Expect(added == 3u && params.ObstacleCount == 3u,
            "PopulatePbfLocalObstacles must exclude self and far obstacles, keeping box/sphere/capsule");

        bool foundBox = false;
        bool foundSphere = false;
        bool foundCapsule = false;
        for (uint32 i = 0u; i < params.ObstacleCount; ++i)
        {
            const auto& o = params.Obstacles[i];
            const uint32 type = static_cast<uint32>(o.ExtentsAndType.w + 0.5f);
            if (type == PBF_OBSTACLE_BOX)
            {
                foundBox = true;
                Expect(params.ObstacleOwners[i] == entt::to_integral(boxEntity),
                    "Box contact must carry its entity ID after sorting");
                Expect(Near(o.ExtentsAndType.x, 1.0f, 1e-4f) && Near(o.ExtentsAndType.y, 2.0f, 1e-4f) && Near(o.ExtentsAndType.z, 0.5f, 1e-4f),
                    "box obstacle half extents must match Size * 0.5");
                Expect(Near(o.VelocityAndFriction.x, 2.0f, 1e-4f) && Near(o.VelocityAndFriction.w, 0.4f, 1e-4f),
                    "box obstacle dynamic velocity and friction must match");
                // 로컬 중심 (2.0, 1.5, 0.0)을 장애물 로컬로 변환하면 원점 (0, 0, 0)
                const vec3 centerL(2.0f, 1.5f, 0.0f);
                const f32 qx = glm::dot(vec3(o.LocalToObsRow0), centerL) + o.LocalToObsRow0.w;
                const f32 qy = glm::dot(vec3(o.LocalToObsRow1), centerL) + o.LocalToObsRow1.w;
                const f32 qz = glm::dot(vec3(o.LocalToObsRow2), centerL) + o.LocalToObsRow2.w;
                Expect(Near(qx, 0.0f, 1e-4f) && Near(qy, 0.0f, 1e-4f) && Near(qz, 0.0f, 1e-4f),
                    "box obstacle LocalToObs transform must map center to origin");
            }
            else if (type == PBF_OBSTACLE_SPHERE)
            {
                foundSphere = true;
                Expect(params.ObstacleOwners[i] == entt::to_integral(sphereEntity),
                    "Sphere contact must carry its entity ID after sorting");
                Expect(Near(o.ExtentsAndType.x, 1.25f, 1e-4f), "sphere obstacle radius must match");
            }
            else if (type == PBF_OBSTACLE_CAPSULE)
            {
                foundCapsule = true;
                Expect(params.ObstacleOwners[i] == entt::to_integral(capsuleEntity),
                    "Capsule contact must carry its entity ID after sorting");
                Expect(Near(o.ExtentsAndType.x, 0.5f, 1e-4f) && Near(o.ExtentsAndType.y, 1.0f, 1e-4f),
                    "capsule obstacle radius and half-cylinder height must match");
            }
        }
        Expect(foundBox && foundSphere && foundCapsule, "all three collider obstacle shapes must be populated");

        Engine::detail::SetComponentEnabled<ColliderComponent>(registry, boxEntity, false);
        const auto filtered = CollectPbfWorldObstacles(registry, prevPos, nextPos, 0.5f);
        Expect(filtered.size() == 4u && nextPos.count(boxEntity) == 0u, "disabled component must leave PBF tracking");

        std::vector<PbfWorldObstacle> tied(PBF_MAX_OBSTACLES + 1u);
        for (uint32 i = 0; i < tied.size(); ++i)
        {
            tied[i].Owner = registry.create();
            tied[i].WorldExtents.x = 0.1f + 0.01f * static_cast<f32>(i);
        }
        PopulatePbfLocalObstacles(params, fluidEntity, mat4(1.0f), tied);
        const auto first = params;
        std::reverse(tied.begin(), tied.end());
        PopulatePbfLocalObstacles(params, fluidEntity, mat4(1.0f), tied);
        Expect(first.ObstacleCount == PBF_MAX_OBSTACLES && params.ObstacleCount == PBF_MAX_OBSTACLES,
            "equidistant obstacles must respect the slot limit");
        for (uint32 i = 0; i < params.ObstacleCount; ++i)
        {
            Expect(first.Obstacles[i].ExtentsAndType.x == params.Obstacles[i].ExtentsAndType.x,
                "equidistant obstacle slots must be independent of registry order");
            Expect(first.ObstacleOwners[i] == params.ObstacleOwners[i], "contact receiver must follow selection");
        }
    }

    void CheckPbfBoundaryChanges()
    {
        const PbfBoundarySample empty{};
        const PbfBoundarySample terrain{ true, false, 19.0f, 0.0f };
        const PbfBoundarySample stream{ true, true, 19.0f, 19.38f };
        Expect(terrain.DiffersFrom(empty) && stream.DiffersFrom(terrain) && terrain.DiffersFrom(stream),
            "late terrain, new water and removed water must invalidate the baked boundary");
        auto current = stream;
        current.WaterY += 0.01f;
        Expect(!current.DiffersFrom(stream), "small water fluctuations must not trigger a full bake");
        current.WaterY += 0.06f;
        Expect(current.DiffersFrom(stream), "changed stream height must refresh the plunge prediction");
        current = stream;
        current.TerrainY -= 0.2f;
        Expect(current.DiffersFrom(stream), "terrain changes must refresh the collision map");
    }

    void CheckSelectionAndInteractors()
    {
        entt::registry registry;
        auto addVol = [&](const vec3& pos, bool enabled)
        {
            const auto e = registry.create();
            auto& v = registry.emplace<ParticleFluidVolumeComponent>(e);
            v.IsEnabled = enabled;
            auto& wt = registry.emplace<WorldTransformComponent>(e);
            wt.worldMatrix = glm::translate(mat4(1.0f), pos);
            registry.emplace<FlagComponent>(e);
            return e;
        };

        const auto eDisabled = addVol(vec3(1.0f, 0.0f, 0.0f), false);
        const auto eFar = addVol(vec3(30.0f, 0.0f, 0.0f), true);
        const auto eNear1 = addVol(vec3(4.0f, 0.0f, 0.0f), true);
        const auto eNear2 = addVol(vec3(9.0f, 0.0f, 0.0f), true);
        (void)eDisabled; (void)eFar;

        const auto selected = SelectActiveParticleFluidEntities(registry, vec3(0.0f), PBF_MAX_ACTIVE_VOLUMES);
        Expect(selected.size() == 2u && selected[0] == eNear1 && selected[1] == eNear2,
            "must select nearest 2 enabled particle fluid volumes");

        ParticleFluidVolumeComponent vol{};
        const mat4 worldMat = glm::translate(mat4(1.0f), vec3(10.0f, 0.0f, 0.0f));
        PbfSimParams params = BuildPbfSimParams(vol, worldMat, vec4(0.0f), 0.016f, 1.0f, 0u, 0u, 1u, false);
        std::vector<PbfWorldInteractor> interactors = {
            { vec3(12.0f, 1.0f, 0.0f), 1.5f, vec3(4.0f, 0.0f, 0.0f), 1.0f },
            { vec3(80.0f, 0.0f, 0.0f), 1.5f, vec3(1.0f, 0.0f, 0.0f), 1.0f }
        };
        const uint32 added = PopulatePbfLocalInteractors(params, glm::inverse(worldMat), interactors);
        Expect(added == 1u && params.InteractorCount == 1u, "out-of-range interactors must be culled");
        Expect(Near(params.Interactors[0].LocalPositionAndRadius.x, 2.0f) && Near(params.Interactors[0].LocalVelocityAndStrength.x, 4.0f),
            "interactor local position and velocity must match");

        ParticleFluidSimulationManager manager;
        Expect(manager.GetAllocatedSlotCount() == 0u, "manager must not allocate GPU buffers without active volumes");
        manager.SetSolverIterations(10u);
        Expect(manager.GetSolverIterations() == ParticleFluidSimulationManager::MaxSolverIterations, "solver iterations must clamp to max");
    }
}

int main()
{
    CheckSsfrExtent();
    CheckComponentDefaults();
    CheckBudgetAndBufferSpecs();
    CheckPbfSimParamsAndPhysics();
    CheckPbfObstacleCollectionAndTransform();
    CheckPbfBoundaryChanges();
    CheckSelectionAndInteractors();

    if (g_Failures != 0)
    {
        std::fprintf(stderr, "ParticleFluidCheck failed with %d error(s).\n", g_Failures);
        return 1;
    }

    std::printf("ParticleFluidCheck passed.\n");
    return 0;
}
