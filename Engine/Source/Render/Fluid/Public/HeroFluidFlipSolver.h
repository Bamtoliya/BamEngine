#pragma once

#include "Engine_API.h"
#include "ParticleFluidVolumeComponent.h"
#include "Types.h"

#include <array>
#include <cstddef>

namespace Engine
{
    class RHI;
    class RHIBuffer;
    class RHIPipeline;
    class RHISampler;
    class RHITexture;

    inline constexpr uint32 FLIP_APIC_FLAG_RESET = 1u << 0u;
    inline constexpr uint32 FLIP_APIC_FLAG_HAS_SDF128 = 1u << 1u;
    inline constexpr uint32 FLIP_APIC_FLAG_CONTAIN_IN_BOX = 1u << 2u;
    inline constexpr uint32 FLIP_APIC_FLAG_HAS_TERRAIN_HEIGHT = 1u << 3u;
    inline constexpr uint32 FLIP_APIC_FLAG_HAS_AFFINE_HISTORY = 1u << 4u;

    struct HeroFluidFlipConfig
    {
        uint32 GridDim = PBF_HERO_FLIP_DEFAULT_GRID_DIM; // 32^3 default, clamped [16..64]
        uint32 PressureIterations = 16u;                 // Red-Black SOR pressure iterations, clamped [4..32]
        f32 FlipRatio = 0.95f;                           // 0.0 = PIC, 1.0 = FLIP
        f32 SorOmega = 1.55f;                            // Red-Black SOR relaxation [1.0..1.65]
    };

    struct HeroFluidFlipStepInput
    {
        vec3 BoundsHalfExtents{ 8.0f, 10.0f, 8.0f };
        vec3 GravityLocal{ 0.0f, -9.81f, 0.0f };
        vec3 LocalWindAccel{ 0.0f, 0.0f, 0.0f };
        vec4 TerrainFloorPlane{ 0.0f, 1.0f, 0.0f, -10.0f };
        f32 DeltaTime = 0.0f;
        f32 ParticleRadius = 0.08f;
        uint32 MaxParticles = 0u;
        bool ContainInBox = false;
        bool ResetHistory = false;
        RHITexture* CollisionSdf128SRV = nullptr;
        RHITexture* TerrainHeightSRV = nullptr;
        RHISampler* LinearClampSampler = nullptr;
    };

    // flipApicP2GCS / flipApicPressureCS / flipApicG2PCS (b0, space3, RHI CBV slot 2)와 1:1 일치 (128 bytes)
    struct FlipApicParamsGPU
    {
        vec3 BoundsHalfExtents{ 8.0f, 10.0f, 8.0f };
        f32 DeltaTime = 0.0f;

        vec3 GravityLocal{ 0.0f, -9.81f, 0.0f };
        f32 FlipRatio = 0.95f;

        uint32 GridDimX = PBF_HERO_FLIP_DEFAULT_GRID_DIM;
        uint32 GridDimY = PBF_HERO_FLIP_DEFAULT_GRID_DIM;
        uint32 GridDimZ = PBF_HERO_FLIP_DEFAULT_GRID_DIM;
        uint32 MaxParticles = 0u;

        f32 InvCellSizeX = 2.0f;
        f32 InvCellSizeY = 1.6f;
        f32 InvCellSizeZ = 2.0f;
        f32 ParticleRadius = 0.08f;

        uint32 PassMode = 0u;
        uint32 Flags = 0u;
        uint32 PressureIterIndex = 0u;
        uint32 AffineBufferBindless = 0xFFFFFFFFu;

        vec3 LocalWindAccel{ 0.0f, 0.0f, 0.0f };
        f32 SorOmega = 1.55f;

        vec3 CellSize{ 0.5f, 0.625f, 0.5f };
        f32 MaxVelocity = 35.0f;

        vec4 TerrainFloorPlane{ 0.0f, 1.0f, 0.0f, -10.0f };
    };
    static_assert(sizeof(FlipApicParamsGPU) == 128, "FlipApicParamsGPU must match flipApic*.hlsl (128 bytes)");
    static_assert(offsetof(FlipApicParamsGPU, GridDimX) == 32);
    static_assert(offsetof(FlipApicParamsGPU, PassMode) == 64);
    static_assert(offsetof(FlipApicParamsGPU, CellSize) == 96);
    static_assert(offsetof(FlipApicParamsGPU, TerrainFloorPlane) == 112);

    ENGINE_API FlipApicParamsGPU BuildFlipApicParams(
        const HeroFluidFlipConfig& config,
        const HeroFluidFlipStepInput& input) noexcept;

    // U4-2: Opt-in local 3D MAC APIC/FLIP hybrid solver (P2G affine scatter -> Red-Black SOR pressure -> G2P FLIP/PIC blend).
    // Zero-Cost OFF: allocates 0 GPU resources until DispatchStep() is actively invoked; Shutdown() frees all GPU memory immediately.
    class ENGINE_API HeroFluidFlipSolver
    {
    public:
        HeroFluidFlipSolver() = default;
        ~HeroFluidFlipSolver();

        HeroFluidFlipSolver(const HeroFluidFlipSolver&) = delete;
        HeroFluidFlipSolver& operator=(const HeroFluidFlipSolver&) = delete;

        bool DispatchStep(
            RHI* rhi,
            RHIBuffer* particleBuffer,
            const HeroFluidFlipConfig& config,
            const HeroFluidFlipStepInput& input);

        void ResetHistory() noexcept { m_HasValidAffineHistory = false; }
        void Shutdown();

        [[nodiscard]] bool IsAllocated() const noexcept;
        [[nodiscard]] uint32 GetGridDim() const noexcept { return m_AllocatedGridDim; }
        [[nodiscard]] uint32 GetMaxParticles() const noexcept { return m_AllocatedMaxParticles; }
        [[nodiscard]] uint64 GetAllocatedVramBytes() const noexcept;
        [[nodiscard]] RHITexture* GetVelocityGridSRV() const noexcept { return m_VelocityTexA; }

    private:
        bool EnsurePipelines();
        bool EnsureResources(RHI* rhi, uint32 gridDim, uint32 maxParticles);
        void ReleaseResources();

        RHIPipeline* m_P2GPipeline = nullptr;
        RHIPipeline* m_PressurePipeline = nullptr;
        RHIPipeline* m_G2PPipeline = nullptr;
        bool m_PipelinesUnavailable = false;

        RHIBuffer* m_GridAccumBuffer = nullptr;
        std::array<RHIBuffer*, 2> m_AffineBuffers{};
        RHITexture* m_VelocityTexA = nullptr;
        RHITexture* m_VelocityTexPrev = nullptr;
        RHITexture* m_PressureTexA = nullptr;
        RHITexture* m_PressureTexB = nullptr;

        uint32 m_AllocatedGridDim = 0u;
        uint32 m_AllocatedMaxParticles = 0u;
        uint32 m_ReadAffineIndex = 0u;
        bool m_HasValidAffineHistory = false;
    };
}
