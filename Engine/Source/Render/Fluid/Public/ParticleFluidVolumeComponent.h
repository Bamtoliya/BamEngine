#pragma once

#include "ComponentAnnotations.h"
#include "MaterialInterface.h"
#include "ResourceHandle.h"
#include "Types.h"
#include <entt/entity/entity.hpp>

namespace Engine
{
    ENUM(DISPLAY_NAME("ENUM_PARTICLE_FLUID_SURFACE_MODE"))
    enum class EParticleFluidSurfaceMode : uint32
    {
        DebugSpheres = 0,     // 입자 디버그 구 렌더링 (물리 검증용)
        SdfVolume3D = 1,      // 3D Texture SDF Splatting + OBB Sphere-Tracing (근경 액체·슬라임)
        ScreenSpaceFluid = 2  // Screen-Space Fluid Rendering (폭포·광역 물줄기)
    };

    ENUM(DISPLAY_NAME("ENUM_PARTICLE_FLUID_EMITTER_SHAPE"))
    enum class EParticleFluidEmitterShape : uint32
    {
        Box = 0,     // 폭포 상단 직사각형 영역
        Nozzle = 1,  // 분수/호스 원형 노즐
        Sphere = 2   // 구형 액체 덩어리
    };

    ENUM(DISPLAY_NAME("ENUM_PARTICLE_FLUID_BUDGET"))
    enum class EParticleFluidBudget : uint32
    {
        Low = 0,     // 8,192
        Medium = 1,  // 16,384
        High = 2,    // 32,768
        Ultra = 3    // 65,536
    };

    ENUM(DISPLAY_NAME("ENUM_PARTICLE_FLUID_APPEARANCE_PROFILE"))
    enum class EParticleFluidAppearanceProfile : uint32
    {
        ClearLiquid = 0,       // 맑은 물·유리 광택·풀 프레넬·선명한 굴절·깊이 SSS
        AeratedWaterfall = 1,  // 폭포·급류·공기 혼입 수막 + 젖은 광택 대비
        Custom = 2             // AerationStrength 직접 제어
    };

    inline constexpr uint32 PBF_WORKGROUP_SIZE = 256u;
    inline constexpr uint32 PBF_MAX_ACTIVE_VOLUMES = 2u;
    inline constexpr uint32 PBF_HASH_TABLE_SIZE = 65536u;
    inline constexpr uint32 PBF_CONTACT_CAPACITY = 2048u;
    inline constexpr uint32 PBF_CONTACT_HEADER_BYTES = 16u;
    inline constexpr uint32 PBF_CONTACT_STRIDE = 64u;
    inline constexpr uint32 PBF_CONTACT_BYTES = PBF_CONTACT_HEADER_BYTES + PBF_CONTACT_CAPACITY * PBF_CONTACT_STRIDE;

    constexpr uint32 PbfContactOffset(uint32 particleCount) noexcept
    {
        return (PBF_HASH_TABLE_SIZE + particleCount) * 4u;
    }
    inline constexpr uint32 PBF_SDF_GRID_DIMENSION = 64u;
    inline constexpr uint32 PBF_HERO_SDF_GRID_DIMENSION = 128u;
    inline constexpr uint32 PBF_HERO_FLIP_DEFAULT_GRID_DIM = 32u;
    inline constexpr uint32 PBF_DEFAULT_SOLVER_ITERATIONS = 4u;

    // GPU PBF 입자 상태 구조체 (StructuredBuffer, 64 bytes)
    struct GpuFluidParticleState
    {
        vec4 PositionAndAge{ 0.0f, 0.0f, 0.0f, -1.0f };       // xyz: 로컬 위치, w: 남은 수명 (< 0 비활성)
        vec4 PredictedPosAndLambda{ 0.0f, 0.0f, 0.0f, 0.0f }; // xyz: 예측 위치 p*, w: 라그랑주 승수 lambda
        vec4 VelocityAndFoam{ 0.0f, 0.0f, 0.0f, 0.0f };       // xyz: 속도 v, w: Whitewater(거품/물보라) 에너지
        vec4 ColorAndRadius{ 0.12f, 0.42f, 0.52f, 0.08f };    // rgb: 액체 틴트, w: 입자 반경
    };
    static_assert(sizeof(GpuFluidParticleState) == 64, "GpuFluidParticleState must be 64 bytes");

    // U4-1 Anisotropic SSFR 입자별 주축 공분산 출력 구조체 (StructuredBuffer, 64 bytes)
    struct GpuParticleAnisotropy
    {
        vec4 SmoothedPosAndWeight{ 0.0f, 0.0f, 0.0f, 0.0f }; // xyz: 이웃 가중 평균 보정 위치(로컬), w: 비등방 가중치(0..1)
        vec4 Axis0AndScale{ 1.0f, 0.0f, 0.0f, 1.0f };        // xyz: 주축 0 (최대 고유값, 로컬 단위벡터), w: 주축 0 반경 배율
        vec4 Axis1AndScale{ 0.0f, 1.0f, 0.0f, 1.0f };        // xyz: 주축 1 (중간 고유값, 로컬 단위벡터), w: 주축 1 반경 배율
        vec4 Axis2AndScale{ 0.0f, 0.0f, 1.0f, 1.0f };        // xyz: 주축 2 (최소 고유값, 로컬 단위벡터), w: 주축 2 반경 배율
    };
    static_assert(sizeof(GpuParticleAnisotropy) == 64, "GpuParticleAnisotropy must be 64 bytes");

    // U4-2 Local 3D APIC/FLIP 입자별 3x3 아핀 속도 행렬 C_p (StructuredBuffer, 48 bytes)
    struct GpuFlipParticleAffine
    {
        vec4 Row0{ 0.0f }; // C_p row 0 (xyz), w reserved
        vec4 Row1{ 0.0f }; // C_p row 1 (xyz), w reserved
        vec4 Row2{ 0.0f }; // C_p row 2 (xyz), w reserved
    };
    static_assert(sizeof(GpuFlipParticleAffine) == 48, "GpuFlipParticleAffine must be 48 bytes");

    constexpr uint32 GetParticleFluidMaxCount(EParticleFluidBudget budget) noexcept
    {
        switch (budget)
        {
        case EParticleFluidBudget::Low:
            return 8192u;
        case EParticleFluidBudget::Medium:
            return 16384u;
        case EParticleFluidBudget::Ultra:
            return 65536u;
        case EParticleFluidBudget::High:
        default:
            return 32768u;
        }
    }

    constexpr f32 GetParticleFluidKernelRadius(f32 particleRadius) noexcept
    {
        const f32 clamped = particleRadius < 0.02f ? 0.02f : (particleRadius > 1.0f ? 1.0f : particleRadius);
        return clamped * 2.2f;
    }

    inline constexpr f32 PBF_DEFAULT_WATERFALL_AERATION = 0.62f;

    constexpr f32 ResolveParticleFluidAerationStrength(EParticleFluidAppearanceProfile profile, f32 customAeration) noexcept
    {
        switch (profile)
        {
        case EParticleFluidAppearanceProfile::ClearLiquid:
            return 0.0f;
        case EParticleFluidAppearanceProfile::Custom:
            if (!(customAeration >= 0.0f))
                return 0.0f;
            return customAeration > 1.0f ? 1.0f : customAeration;
        case EParticleFluidAppearanceProfile::AeratedWaterfall:
        default:
            return PBF_DEFAULT_WATERFALL_AERATION;
        }
    }

    constexpr uint32 GetParticleFluidDispatchGroups(uint32 particleCount) noexcept
    {
        return (particleCount + PBF_WORKGROUP_SIZE - 1u) / PBF_WORKGROUP_SIZE;
    }

    constexpr uint64 EstimateParticleFluidVramBytes(EParticleFluidBudget budget, EParticleFluidSurfaceMode mode) noexcept
    {
        const uint64 count = static_cast<uint64>(GetParticleFluidMaxCount(budget));
        const uint64 particleBytes = count * sizeof(GpuFluidParticleState);
        // 키/인덱스 정렬 버퍼(16B/입자) + 해시 테이블 CellStart/End(8B/셀)
        const uint64 hashBytes = count * 16ull + static_cast<uint64>(PBF_HASH_TABLE_SIZE) * 8ull;
        const uint64 sdfBytes = (mode == EParticleFluidSurfaceMode::SdfVolume3D)
            ? (static_cast<uint64>(PBF_SDF_GRID_DIMENSION) * PBF_SDF_GRID_DIMENSION * PBF_SDF_GRID_DIMENSION * 2ull * 2ull)
            : 0ull;
        return particleBytes + hashBytes + sdfBytes + PBF_CONTACT_BYTES;
    }

    constexpr uint64 EstimateHeroFluidExtensionVramBytes(
        EParticleFluidBudget budget,
        bool enableAnisotropicSsfr,
        bool enableLocalFlipApic,
        bool enableHighResSdf128,
        uint32 flipGridDim = PBF_HERO_FLIP_DEFAULT_GRID_DIM) noexcept
    {
        const uint64 count = static_cast<uint64>(GetParticleFluidMaxCount(budget));
        uint64 total = 0ull;
        if (enableAnisotropicSsfr)
            total += count * sizeof(GpuParticleAnisotropy);
        if (enableLocalFlipApic)
        {
            const uint64 dim = static_cast<uint64>(flipGridDim < 16u ? 16u : (flipGridDim > 64u ? 64u : flipGridDim));
            const uint64 cells = dim * dim * dim;
            // GridAccum(16B/cell) + 2x RGBA16F Vel(16B/cell) + 2x RG16F PressureDiv(8B/cell) + 2x APIC Affine C(48B/particle)
            total += cells * (16ull + 16ull + 8ull) + count * sizeof(GpuFlipParticleAffine) * 2ull;
        }
        if (enableHighResSdf128)
        {
            const uint64 d = static_cast<uint64>(PBF_HERO_SDF_GRID_DIMENSION);
            total += d * d * d * 2ull; // 128^3 R16F = 4 MiB
        }
        return total;
    }

    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_PARTICLE_FLUID_VOLUME"), CATEGORY("CATEGORY_RENDER"))
    struct ParticleFluidVolumeComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool IsEnabled = true;
        static constexpr auto ComponentEnableMember = &ParticleFluidVolumeComponent::IsEnabled;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_SURFACE_MODE"), CATEGORY("CATEGORY_PBF_RENDERING"))
        EParticleFluidSurfaceMode SurfaceMode = EParticleFluidSurfaceMode::ScreenSpaceFluid;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_EMITTER_SHAPE"), CATEGORY("CATEGORY_PBF_EMITTER"))
        EParticleFluidEmitterShape EmitterShape = EParticleFluidEmitterShape::Box;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_PARTICLE_BUDGET"), CATEGORY("CATEGORY_PBF_SIMULATION"))
        EParticleFluidBudget ParticleBudget = EParticleFluidBudget::High;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.5f, 100.0f, 0.1f), DISPLAY_NAME("PROP_FLUID_BOUNDS_HALF_EXTENTS"), CATEGORY("CATEGORY_FLUID_BOUNDS"))
        vec3 BoundsHalfExtents{ 8.0f, 10.0f, 8.0f };

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(-100.0f, 100.0f, 0.1f), DISPLAY_NAME("PROP_PBF_EMITTER_OFFSET"), CATEGORY("CATEGORY_PBF_EMITTER"))
        vec3 EmitterOffset{ 0.0f, 8.0f, 0.0f };

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.05f, 50.0f, 0.05f), DISPLAY_NAME("PROP_PBF_EMITTER_HALF_EXTENTS"), CATEGORY("CATEGORY_PBF_EMITTER"))
        vec3 EmitterHalfExtents{ 2.5f, 0.4f, 0.6f };

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.02f, 1.0f, 0.01f), DISPLAY_NAME("PROP_PBF_PARTICLE_RADIUS"), CATEGORY("CATEGORY_PBF_SIMULATION"))
        f32 ParticleRadius = 0.08f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(100.0f, 5000.0f, 10.0f), DISPLAY_NAME("PROP_PBF_REST_DENSITY"), CATEGORY("CATEGORY_PBF_SIMULATION"))
        f32 RestDensity = 1000.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.005f), DISPLAY_NAME("PROP_PBF_VISCOSITY"), CATEGORY("CATEGORY_PBF_SIMULATION"))
        f32 Viscosity = 0.04f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 0.1f, 0.001f), DISPLAY_NAME("PROP_PBF_SURFACE_TENSION"), CATEGORY("CATEGORY_PBF_SIMULATION"))
        f32 SurfaceTension = 0.002f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 20000.0f, 50.0f), DISPLAY_NAME("PROP_PBF_EMISSION_RATE"), CATEGORY("CATEGORY_PBF_EMITTER"))
        f32 EmissionRate = 4000.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(-50.0f, 50.0f, 0.1f), DISPLAY_NAME("PROP_PBF_INITIAL_VELOCITY"), CATEGORY("CATEGORY_PBF_EMITTER"))
        vec3 InitialVelocity{ 0.0f, -2.0f, 2.0f };

        PROPERTY(EDITABLE, ALLOW_MISSING, COLOR_PROPERTY, DISPLAY_NAME("PROP_PBF_LIQUID_COLOR"), CATEGORY("CATEGORY_PBF_RENDERING"))
        vec3 LiquidColor{ 0.12f, 0.42f, 0.52f };

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_APPEARANCE_PROFILE"), CATEGORY("CATEGORY_PBF_RENDERING"))
        EParticleFluidAppearanceProfile AppearanceProfile = EParticleFluidAppearanceProfile::AeratedWaterfall;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.02f), DISPLAY_NAME("PROP_PBF_AERATION_STRENGTH"), CATEGORY("CATEGORY_PBF_RENDERING"))
        f32 AerationStrength = PBF_DEFAULT_WATERFALL_AERATION;

        // 비어 있으면 씬의 활성 WaterBody/Terrain WaterMaterial 광학 계수(Absorption/Backscattering/ScatterTint/Roughness)를 자동 상속한다.
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WATER_MATERIAL"), CATEGORY("CATEGORY_PBF_RENDERING"))
        ResourceHandle<MaterialInterface> WaterMaterial;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_ENABLE_WHITEWATER"), CATEGORY("CATEGORY_PBF_RENDERING"))
        bool EnableWhitewater = true;

        // Phase Q6: 대형 폭포용 하이브리드 곡면 코어 수막 리본(에미터 포물선·바람·착수 높이 자동 추종)
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_ENABLE_CORE_SHEET"), CATEGORY("CATEGORY_PBF_RENDERING"))
        bool EnableCoreSheet = false;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.05f, 1.0f, 0.02f), DISPLAY_NAME("PROP_PBF_CORE_SHEET_OPACITY"), CATEGORY("CATEGORY_PBF_RENDERING"))
        f32 CoreSheetOpacity = 0.76f;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.2f, 12.0f, 0.1f), DISPLAY_NAME("PROP_PBF_CORE_SHEET_SCROLL_SPEED"), CATEGORY("CATEGORY_PBF_RENDERING"))
        f32 CoreSheetScrollSpeed = 2.8f;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_ENABLE_TERRAIN_COLLISION"), CATEGORY("CATEGORY_FLUID_INTERACTION"))
        bool EnableTerrainCollision = true;

        // 씬의 활성 ColliderComponent(Box/Sphere/Capsule) 장애물과 PBF 유체 표면 충돌 및 비산 활성화
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_ENABLE_COLLIDER_COLLISION"), CATEGORY("CATEGORY_FLUID_INTERACTION"))
        bool EnableColliderCollision = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_CONTAIN_IN_BOX"), CATEGORY("CATEGORY_FLUID_BOUNDS"))
        bool ContainInBox = false;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_FLUID_ENABLE_INTERACTORS"), CATEGORY("CATEGORY_FLUID_INTERACTION"))
        bool EnableInteractors = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_FLUID_USE_SCENE_WIND"), CATEGORY("CATEGORY_FLUID_INTERACTION"))
        bool UseSceneWind = true;

        // U4-1 Opt-In Hero Fluid: 이웃 공분산 3x3 야코비 고유분해 기반 비등방 SSFR 타원체 스플래팅 (기본 OFF = 0 VRAM / 0 ms)
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_ENABLE_ANISOTROPIC_SSFR"), CATEGORY("CATEGORY_PBF_RENDERING"))
        bool bEnableAnisotropicSsfr = false;

        // U4-2 Opt-In Hero Fluid: 볼륨 로컬 3D MAC APIC/FLIP 하이브리드 압력 투영 솔버 (기본 OFF = 0 VRAM / 0 ms)
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_ENABLE_LOCAL_FLIP_APIC"), CATEGORY("CATEGORY_PBF_SIMULATION"))
        bool bEnableLocalFlipApic = false;

        // U4-2 FLIP/PIC 속도 블렌딩 비율 (1.0 = 순수 FLIP, 0.0 = 순수 PIC, 기본 0.95)
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0f, 1.0f, 0.01f), DISPLAY_NAME("PROP_PBF_HERO_FLIP_RATIO"), CATEGORY("CATEGORY_PBF_SIMULATION"))
        f32 HeroFlipRatio = 0.95f;

        // U4-3 Opt-In Hero Fluid: 128^3 R16F 고정밀 로컬 충돌 SDF 생성 (지형 + Box/Sphere/Capsule 장애물, 기본 OFF = 0 VRAM / 0 ms)
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_PBF_ENABLE_HIGH_RES_SDF128"), CATEGORY("CATEGORY_FLUID_INTERACTION"))
        bool bEnableHighResSdf128 = false;

        // 런타임 전용 응집 슬라임 블롭 모드(연속 분사 대신 1회 구형 스폰 + 입자 간 응집 + 비산 억제)
        bool CohesiveBlobMode = false;
        uint32 CohesiveBlobParticleCount = 640u;
        f32 BlobAnchorStiffness = 0.0f;
        entt::entity IgnoreObstacleEntity = entt::null;
    };
}
