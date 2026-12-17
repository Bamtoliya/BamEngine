#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"

namespace Engine
{
    ENUM(DISPLAY_NAME("ENUM_FLUID_GRID_RESOLUTION"))
    enum class EFluidGridResolution : uint32
    {
        Low = 0,     // 32^3
        Medium = 1,  // 48^3
        High = 2     // 64^3
    };

    inline constexpr uint32 MAX_ACTIVE_FLUID_VOLUMES = 4u;
    inline constexpr uint32 FLUID_WORKGROUP_SIZE = 8u;
    inline constexpr uint32 FLUID_VOLUME_TEXTURE_COUNT = 7u;

    constexpr uint32 GetFluidGridDimension(EFluidGridResolution preset) noexcept
    {
        switch (preset)
        {
        case EFluidGridResolution::Low:
            return 32u;
        case EFluidGridResolution::High:
            return 64u;
        case EFluidGridResolution::Medium:
        default:
            return 48u;
        }
    }

    constexpr uint32 GetFluidDispatchGroupCount(uint32 gridDimension) noexcept
    {
        return (gridDimension + FLUID_WORKGROUP_SIZE - 1u) / FLUID_WORKGROUP_SIZE;
    }

    // 1볼륨당 7장(Velocity 2xR16G16B16A16F + DensityTemp 2xR16G16F + Divergence 1xR16F + Pressure 2xR16F = 30 B/voxel)
    constexpr uint64 EstimateFluidVolumeVramBytes(EFluidGridResolution preset) noexcept
    {
        const uint64 dim = static_cast<uint64>(GetFluidGridDimension(preset));
        const uint64 voxelCount = dim * dim * dim;
        constexpr uint64 bytesPerVoxel = 2u * 8u + 2u * 4u + 1u * 2u + 2u * 2u;
        return voxelCount * bytesPerVoxel;
    }

    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_FLUID_SMOKE_VOLUME"), CATEGORY("CATEGORY_RENDER"))
    struct FluidSmokeVolumeComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool IsEnabled = true;
        static constexpr auto ComponentEnableMember = &FluidSmokeVolumeComponent::IsEnabled;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_FLUID_GRID_PRESET"), CATEGORY("CATEGORY_FLUID_SIMULATION"))
        EFluidGridResolution GridPreset = EFluidGridResolution::Medium;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.25f, 100.0f, 0.1f), DISPLAY_NAME("PROP_FLUID_BOUNDS_HALF_EXTENTS"), CATEGORY("CATEGORY_FLUID_BOUNDS"))
        vec3 BoundsHalfExtents{ 4.0f, 4.0f, 4.0f };

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 10.0f, 0.05f), DISPLAY_NAME("PROP_FLUID_DENSITY_SCALE"), CATEGORY("CATEGORY_FLUID_APPEARANCE"))
        f32 DensityScale = 1.2f;

        PROPERTY(EDITABLE, ALLOW_MISSING, COLOR_PROPERTY, DISPLAY_NAME("PROP_FOG_COLOR"), CATEGORY("CATEGORY_FLUID_APPEARANCE"))
        vec3 FogColor{ 0.75f, 0.78f, 0.82f };

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(-100.0f, 100.0f, 0.1f), DISPLAY_NAME("PROP_FLUID_SOURCE_OFFSET"), CATEGORY("CATEGORY_FLUID_SOURCE"))
        vec3 SourceOffset{ 0.0f, -2.5f, 0.0f };

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.05f, 50.0f, 0.05f), DISPLAY_NAME("PROP_FLUID_SOURCE_RADIUS"), CATEGORY("CATEGORY_FLUID_SOURCE"))
        f32 SourceRadius = 1.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 20.0f, 0.05f), DISPLAY_NAME("PROP_FLUID_INJECTION_RATE"), CATEGORY("CATEGORY_FLUID_SOURCE"))
        f32 InjectionRate = 1.5f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(-10.0f, 20.0f, 0.05f), DISPLAY_NAME("PROP_FLUID_BUOYANCY"), CATEGORY("CATEGORY_FLUID_SIMULATION"))
        f32 Buoyancy = 1.8f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 10.0f, 0.05f), DISPLAY_NAME("PROP_FLUID_VORTICITY"), CATEGORY("CATEGORY_FLUID_SIMULATION"))
        f32 Vorticity = 2.5f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.8f, 1.0f, 0.001f), DISPLAY_NAME("PROP_FLUID_DISSIPATION"), CATEGORY("CATEGORY_FLUID_SIMULATION"))
        f32 Dissipation = 0.985f;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_FLUID_USE_SCENE_WIND"), CATEGORY("CATEGORY_FLUID_INTERACTION"))
        bool UseSceneWind = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 4.0f, 0.05f), DISPLAY_NAME("PROP_LOCAL_FOG_WIND_INFLUENCE"), CATEGORY("CATEGORY_FLUID_INTERACTION"), EDITCONDITION(UseSceneWind))
        f32 WindInfluence = 1.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_FLUID_ENABLE_INTERACTORS"), CATEGORY("CATEGORY_FLUID_INTERACTION"))
        bool EnableInteractors = true;
    };
}
