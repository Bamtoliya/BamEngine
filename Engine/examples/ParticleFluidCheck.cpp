#include "ParticleFluidVolumeComponent.h"
#include "ParticleFluidSimulationManager.h"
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
        Expect(Near(comp.BoundsHalfExtents.x, 8.0f) && Near(comp.BoundsHalfExtents.y, 10.0f) && Near(comp.BoundsHalfExtents.z, 8.0f),
            "default BoundsHalfExtents must be (8, 10, 8)");
        Expect(Near(comp.ParticleRadius, 0.08f), "default ParticleRadius must be 0.08");
        Expect(Near(comp.RestDensity, 1000.0f), "default RestDensity must be 1000.0");
        Expect(Near(comp.Viscosity, 0.04f), "default Viscosity must be 0.04");
        Expect(Near(comp.SurfaceTension, 0.002f), "default SurfaceTension must be 0.002");
        Expect(Near(comp.EmissionRate, 4000.0f), "default EmissionRate must be 4000.0");
        Expect(comp.EnableWhitewater && comp.EnableTerrainCollision && comp.EnableInteractors && comp.UseSceneWind,
            "default interaction/whitewater/wind toggles must be enabled");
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
        Expect(ssfrBytes == 32768ull * 64ull + 32768ull * 16ull + 65536ull * 8ull, "SSFR buffer VRAM calculation mismatch");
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
        static_assert(sizeof(PbfSimParams) == 448, "PbfSimParams must be 448 bytes");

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
        Expect((params.Flags & PBF_FLAG_TERRAIN_COLLISION) != 0u && (params.Flags & PBF_FLAG_WHITEWATER) != 0u && (params.Flags & PBF_FLAG_RESET) == 0u,
            "simulation flags must match component toggles");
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
    CheckComponentDefaults();
    CheckBudgetAndBufferSpecs();
    CheckPbfSimParamsAndPhysics();
    CheckSelectionAndInteractors();

    if (g_Failures != 0)
    {
        std::fprintf(stderr, "ParticleFluidCheck failed with %d error(s).\n", g_Failures);
        return 1;
    }

    std::printf("ParticleFluidCheck passed.\n");
    return 0;
}
