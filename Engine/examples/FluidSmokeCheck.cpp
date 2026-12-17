#include "FluidSmokeVolumeComponent.h"
#include "FluidSimulationManager.h"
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
        std::fprintf(stderr, "FluidSmokeCheck failed: %s\n", message);
        ++g_Failures;
    }

    bool Near(f32 a, f32 b, f32 tolerance = 1e-5f)
    {
        return std::abs(a - b) <= tolerance;
    }

    void CheckComponentDefaults()
    {
        FluidSmokeVolumeComponent comp{};
        Expect(comp.IsEnabled, "default IsEnabled must be true");
        Expect(comp.*FluidSmokeVolumeComponent::ComponentEnableMember, "ComponentEnableMember must point to IsEnabled");
        comp.*FluidSmokeVolumeComponent::ComponentEnableMember = false;
        Expect(!comp.IsEnabled, "mutating ComponentEnableMember must update IsEnabled");

        Expect(comp.GridPreset == EFluidGridResolution::Medium, "default GridPreset must be Medium (48^3)");
        Expect(Near(comp.BoundsHalfExtents.x, 4.0f) && Near(comp.BoundsHalfExtents.y, 4.0f) && Near(comp.BoundsHalfExtents.z, 4.0f),
            "default BoundsHalfExtents must be (4, 4, 4)");
        Expect(Near(comp.DensityScale, 1.2f), "default DensityScale must be 1.2");
        Expect(Near(comp.FogColor.x, 0.75f) && Near(comp.FogColor.y, 0.78f) && Near(comp.FogColor.z, 0.82f),
            "default FogColor must be (0.75, 0.78, 0.82)");
        Expect(Near(comp.SourceOffset.x, 0.0f) && Near(comp.SourceOffset.y, -2.5f) && Near(comp.SourceOffset.z, 0.0f),
            "default SourceOffset must be (0, -2.5, 0)");
        Expect(Near(comp.SourceRadius, 1.0f), "default SourceRadius must be 1.0");
        Expect(Near(comp.InjectionRate, 1.5f), "default InjectionRate must be 1.5");
        Expect(Near(comp.Buoyancy, 1.8f), "default Buoyancy must be 1.8");
        Expect(Near(comp.Vorticity, 2.5f), "default Vorticity must be 2.5");
        Expect(Near(comp.Dissipation, 0.985f), "default Dissipation must be 0.985");
        Expect(comp.UseSceneWind, "default UseSceneWind must be true");
        Expect(Near(comp.WindInfluence, 1.0f), "default WindInfluence must be 1.0");
        Expect(comp.EnableInteractors, "default EnableInteractors must be true");
    }

    void CheckGridResolutionAndBudget()
    {
        Expect(MAX_ACTIVE_FLUID_VOLUMES == 4u, "MaxActiveFluidVolumes must be 4");
        Expect(FLUID_WORKGROUP_SIZE == 8u, "workgroup size must be 8");
        Expect(FLUID_VOLUME_TEXTURE_COUNT == 7u, "fluid volume texture count must be 7");

        Expect(GetFluidGridDimension(EFluidGridResolution::Low) == 32u, "Low preset must be 32^3");
        Expect(GetFluidGridDimension(EFluidGridResolution::Medium) == 48u, "Medium preset must be 48^3");
        Expect(GetFluidGridDimension(EFluidGridResolution::High) == 64u, "High preset must be 64^3");

        Expect(GetFluidDispatchGroupCount(32u) == 4u, "32^3 dispatch must be 4 groups per axis");
        Expect(GetFluidDispatchGroupCount(48u) == 6u, "48^3 dispatch must be 6 groups per axis");
        Expect(GetFluidDispatchGroupCount(64u) == 8u, "64^3 dispatch must be 8 groups per axis");
        Expect(GetFluidDispatchGroupCount(49u) == 7u, "non-multiple grid size must round up dispatch groups");

        const uint64 lowBytes = EstimateFluidVolumeVramBytes(EFluidGridResolution::Low);
        const uint64 medBytes = EstimateFluidVolumeVramBytes(EFluidGridResolution::Medium);
        const uint64 highBytes = EstimateFluidVolumeVramBytes(EFluidGridResolution::High);
        Expect(lowBytes == 32ull * 32ull * 32ull * 30ull, "Low VRAM calculation mismatch");
        Expect(medBytes == 48ull * 48ull * 48ull * 30ull, "Medium VRAM calculation mismatch");
        Expect(highBytes == 64ull * 64ull * 64ull * 30ull, "High VRAM calculation mismatch (expected 7.5 MiB)");
        Expect(highBytes * MAX_ACTIVE_FLUID_VOLUMES == 30ull * 1024ull * 1024ull, "4x High volumes must equal exactly 30 MiB");
    }

    void CheckTexture3DSpecs()
    {
        Expect(GetUncompressedBytesPerPixel(ETextureFormat::R16G16B16A16_FLOAT) == 8u, "Velocity format must be 8 bytes/voxel");
        Expect(GetUncompressedBytesPerPixel(ETextureFormat::R16G16_FLOAT) == 4u, "DensityTemp format must be 4 bytes/voxel");
        Expect(GetUncompressedBytesPerPixel(ETextureFormat::R16_FLOAT) == 2u, "Divergence/Pressure format must be 2 bytes/voxel");

        RHITextureDesc desc{};
        const uint32 dim = GetFluidGridDimension(EFluidGridResolution::High);
        desc.width = dim;
        desc.height = dim;
        desc.depth = dim;
        desc.mipLevels = 1u;
        desc.arraySize = 1u;
        desc.dimension = ETextureDimension::Texture3D;
        desc.format = ETextureFormat::R16G16_FLOAT;
        desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;

        Expect(desc.dimension == ETextureDimension::Texture3D, "Texture3D dimension must be preserved");
        Expect(HasFlag(desc.usage, ETextureUsage::Sampler), "fluid texture must allow SRV sampling");
        Expect(HasFlag(desc.usage, ETextureUsage::ComputeReadWrite), "fluid texture must allow UAV compute read/write");
    }

    void CheckSimParamsAndWindTransform()
    {
        static_assert(sizeof(FluidInteractorData) == 32, "FluidInteractorData must be 32 bytes");
        static_assert(sizeof(FluidSimParams) == 368, "FluidSimParams must be 368 bytes");

        FluidSmokeVolumeComponent volume{};
        volume.GridPreset = EFluidGridResolution::High;
        volume.UseSceneWind = true;
        volume.WindInfluence = 2.0f;

        WindComponent wind{};
        wind.Direction = vec2(1.0f, 0.0f); // World +X
        wind.Speed = 4.0f;
        wind.Strength = 0.5f;
        const vec4 windMotion = ReadSceneWindMotion(&wind); // (+1, 0, 4.0, 0.5) => worldWind = (4.0, 0, 0) with WindInfluence=2.0

        // 항등 행렬: 로컬 바람 = (+4, 0, 0)
        const FluidSimParams identityParams = BuildFluidSimParams(volume, mat4(1.0f), windMotion, 0.1f, 3.0f, true);
        Expect(identityParams.GridSizeX == 64u && identityParams.GridSizeY == 64u && identityParams.GridSizeZ == 64u,
            "High preset params must have 64^3 grid size");
        Expect(Near(identityParams.DeltaTime, 1.0f / 30.0f), "large dt must be clamped to 1/30s for stability");
        Expect(identityParams.ResetFlag == 1u, "reset flag must be propagated");
        Expect(Near(identityParams.LocalWindAccel.x, 4.0f) && Near(identityParams.LocalWindAccel.y, 0.0f) && Near(identityParams.LocalWindAccel.z, 0.0f),
            "identity world transform must keep +X wind along local +X");

        // Y축 +90도 회전: 로컬 X축이 월드 -Z, 로컬 Z축이 월드 +X => 월드 +X 바람은 로컬 +Z로 변환
        const mat4 rotated90 = glm::rotate(mat4(1.0f), glm::radians(90.0f), vec3(0.0f, 1.0f, 0.0f));
        const FluidSimParams rotatedParams = BuildFluidSimParams(volume, rotated90, windMotion, 0.016f, 3.0f, false);
        Expect(Near(rotatedParams.DeltaTime, 0.016f), "normal dt must not be clamped");
        Expect(rotatedParams.ResetFlag == 0u, "reset flag must be 0 when false");
        Expect(Near(rotatedParams.LocalWindAccel.x, 0.0f, 1e-4f) &&
               Near(rotatedParams.LocalWindAccel.y, 0.0f, 1e-4f) &&
               Near(rotatedParams.LocalWindAccel.z, 4.0f, 1e-4f),
            "Y+90 deg rotated volume must receive world +X wind along local +Z");

        // UseSceneWind = false 이면 바람 가속도는 0
        volume.UseSceneWind = false;
        const FluidSimParams noWindParams = BuildFluidSimParams(volume, mat4(1.0f), windMotion, 0.016f, 3.0f, false);
        Expect(Near(noWindParams.LocalWindAccel.x, 0.0f) && Near(noWindParams.LocalWindAccel.y, 0.0f) && Near(noWindParams.LocalWindAccel.z, 0.0f),
            "UseSceneWind=false must zero LocalWindAccel");
        Expect(noWindParams.UseBFECC == 1u, "UseBFECC must default to enabled (1)");
    }

    void CheckInteractorProjection()
    {
        FluidSmokeVolumeComponent volume{};
        volume.BoundsHalfExtents = vec3(4.0f, 4.0f, 4.0f);
        const mat4 worldMatrix = glm::translate(mat4(1.0f), vec3(10.0f, 0.0f, 0.0f));
        const mat4 worldToLocal = glm::inverse(worldMatrix);
        FluidSimParams params = BuildFluidSimParams(volume, worldMatrix, vec4(0.0f), 0.016f, 1.0f, false);

        std::vector<FluidWorldInteractor> interactors = {
            { vec3(11.0f, 1.0f, -1.0f), 1.5f, vec3(3.0f, 0.0f, -2.0f), 0.8f }, // 내부
            { vec3(50.0f, 0.0f, 0.0f), 1.5f, vec3(1.0f, 0.0f, 0.0f), 1.0f },   // 범위 밖 (컬링 대상)
            { vec3(10.0f, 0.0f, 0.0f), 1.0f, vec3(100.0f, 0.0f, 0.0f), 1.0f }, // 속도 클램프 대상
        };

        const uint32 added = PopulateLocalFluidInteractors(params, worldToLocal, interactors);
        Expect(added == 2u && params.InteractorCount == 2u, "only in-range interactors must be populated");
        Expect(Near(params.Interactors[0].LocalPositionAndRadius.x, 1.0f) &&
               Near(params.Interactors[0].LocalPositionAndRadius.y, 1.0f) &&
               Near(params.Interactors[0].LocalPositionAndRadius.z, -1.0f) &&
               Near(params.Interactors[0].LocalPositionAndRadius.w, 1.5f),
            "interactor world position must transform into volume local coordinates");
        Expect(Near(params.Interactors[0].LocalVelocityAndStrength.x, 3.0f) &&
               Near(params.Interactors[0].LocalVelocityAndStrength.z, -2.0f) &&
               Near(params.Interactors[0].LocalVelocityAndStrength.w, 0.8f),
            "interactor velocity and strength must be preserved");
        Expect(Near(glm::length(vec3(params.Interactors[1].LocalVelocityAndStrength)), 30.0f, 1e-3f),
            "extreme interactor velocity must clamp to 30 m/s");
    }

    void CheckActiveVolumeSelection()
    {
        entt::registry registry;
        auto addVolume = [&](const vec3& pos, bool enabled, bool activeFlag = true)
        {
            const auto entity = registry.create();
            auto& vol = registry.emplace<FluidSmokeVolumeComponent>(entity);
            vol.IsEnabled = enabled;
            auto& wt = registry.emplace<WorldTransformComponent>(entity);
            wt.worldMatrix = glm::translate(mat4(1.0f), pos);
            auto& flags = registry.emplace<FlagComponent>(entity);
            flags.effectiveFlags = activeFlag ? EEntityFlag::Default : EEntityFlag::None;
            return entity;
        };

        const auto eFar = addVolume(vec3(50.0f, 0.0f, 0.0f), true);
        const auto eDisabled = addVolume(vec3(1.0f, 0.0f, 0.0f), false);
        const auto eInactive = addVolume(vec3(2.0f, 0.0f, 0.0f), true, false);
        const auto eNear1 = addVolume(vec3(3.0f, 0.0f, 0.0f), true);
        const auto eNear2 = addVolume(vec3(6.0f, 0.0f, 0.0f), true);
        const auto eNear3 = addVolume(vec3(9.0f, 0.0f, 0.0f), true);
        const auto eNear4 = addVolume(vec3(12.0f, 0.0f, 0.0f), true);
        const auto eExtra = addVolume(vec3(20.0f, 0.0f, 0.0f), true);

        const auto selected = SelectActiveFluidVolumeEntities(registry, vec3(0.0f), MAX_ACTIVE_FLUID_VOLUMES);
        Expect(selected.size() == 4u, "must cap active fluid volumes to MaxActiveFluidVolumes (4)");
        Expect(selected[0] == eNear1 && selected[1] == eNear2 && selected[2] == eNear3 && selected[3] == eNear4,
            "selected fluid volumes must be sorted by camera distance and exclude disabled/inactive entities");
        (void)eFar; (void)eDisabled; (void)eInactive; (void)eExtra;

        FluidSimulationManager manager;
        Expect(manager.GetAllocatedSlotCount() == 0u, "manager must not allocate GPU textures before active volumes exist");
        manager.SetJacobiIterations(25u);
        Expect(manager.GetJacobiIterations() == FluidSimulationManager::MaxJacobiIterations, "Jacobi iterations must clamp to MaxJacobiIterations");
    }
}

int main()
{
    CheckComponentDefaults();
    CheckGridResolutionAndBudget();
    CheckTexture3DSpecs();
    CheckSimParamsAndWindTransform();
    CheckInteractorProjection();
    CheckActiveVolumeSelection();

    if (g_Failures != 0)
    {
        std::fprintf(stderr, "FluidSmokeCheck failed with %d error(s).\n", g_Failures);
        return 1;
    }

    std::printf("FluidSmokeCheck passed.\n");
    return 0;
}
