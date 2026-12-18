#pragma once

#include "Engine_API.h"
#include "ParticleFluidVolumeComponent.h"

#include <entt/entity/registry.hpp>
#include <array>
#include <unordered_map>
#include <vector>

namespace Engine
{
    class RHI;
    class RHIBuffer;
    class RHIPipeline;
    class RHISampler;
    class RHITexture;

    inline constexpr uint32 PBF_MAX_INTERACTORS = 8u;
    inline constexpr uint32 PBF_FLAG_RESET = 1u << 0u;
    inline constexpr uint32 PBF_FLAG_TERRAIN_COLLISION = 1u << 1u;
    inline constexpr uint32 PBF_FLAG_WHITEWATER = 1u << 2u;
    inline constexpr uint32 PBF_FLAG_CONTAIN_IN_BOX = 1u << 3u;
    inline constexpr uint32 PBF_FLAG_HAS_TERRAIN_HEIGHTMAP = 1u << 4u;
    inline constexpr uint32 PBF_TERRAIN_HEIGHTMAP_DIM = 64u;

    struct PbfInteractorData
    {
        vec4 LocalPositionAndRadius{ 0.0f };
        vec4 LocalVelocityAndStrength{ 0.0f };
    };
    static_assert(sizeof(PbfInteractorData) == 32, "PbfInteractorData must be 32 bytes");

    struct PbfWorldInteractor
    {
        vec3 WorldPosition{ 0.0f };
        f32 Radius = 1.5f;
        vec3 WorldVelocity{ 0.0f };
        f32 Strength = 1.0f;
    };

    // pbfFluid.hlsli의 PbfSimParams (b0, space3, RHI CBV slot 2)와 1:1 일치 (448 bytes)
    struct PbfSimParams
    {
        uint32 MaxParticles = 32768u;
        uint32 SpawnStartIndex = 0u;
        uint32 SpawnCount = 0u;
        f32 DeltaTime = 0.0f;

        vec3 BoundsHalfExtents{ 8.0f, 10.0f, 8.0f };
        f32 ParticleRadius = 0.08f;

        vec3 EmitterOffset{ 0.0f, 8.0f, 0.0f };
        f32 KernelRadius = 0.176f;

        vec3 EmitterHalfExtents{ 2.5f, 0.4f, 0.6f };
        f32 RestDensity = 1000.0f;

        vec3 InitialVelocity{ 0.0f, -2.0f, 2.0f };
        f32 Viscosity = 0.04f;

        vec3 LocalWindAccel{ 0.0f, 0.0f, 0.0f };
        f32 SurfaceTension = 0.002f;

        vec3 GravityLocal{ 0.0f, -9.81f, 0.0f };
        f32 ElapsedTime = 0.0f;

        vec3 LiquidColor{ 0.12f, 0.42f, 0.52f };
        uint32 EmitterShape = 0u;

        uint32 HashTableSize = PBF_HASH_TABLE_SIZE;
        uint32 Flags = 0u;
        uint32 FrameSeed = 0u;
        uint32 InteractorCount = 0u;

        f32 Poly6Coeff = 0.0f;
        f32 SpikyGradCoeff = 0.0f;
        f32 InvKernelRadius = 1.0f / 0.176f;
        f32 ParticleMass = 1.0f;

        vec4 TerrainFloorPlane{ 0.0f, 1.0f, 0.0f, -10.0f };
        vec4 PadParams{ 0.0f };

        PbfInteractorData Interactors[PBF_MAX_INTERACTORS]{};
    };
    static_assert(sizeof(PbfSimParams) == 448, "PbfSimParams must match pbfFluid.hlsli (448 bytes)");

    // Phase L3(3D SDF) / Phase L4(SSFR) 렌더링 패스 소비용 읽기 전용 뷰
    struct ActiveParticleFluidView
    {
        entt::entity Entity = entt::null;
        RHIBuffer* ParticleBuffer = nullptr;
        RHIBuffer* HashGridBuffer = nullptr;
        RHITexture* SdfVolumeSRV = nullptr;
        uint32 MaxParticles = 0u;
        mat4 LocalToWorld{ 1.0f };
        mat4 WorldToLocal{ 1.0f };
        vec3 BoundsHalfExtents{ 8.0f, 10.0f, 8.0f };
        f32 ParticleRadius = 0.08f;
        vec3 LiquidColor{ 0.12f, 0.42f, 0.52f };
        EParticleFluidSurfaceMode SurfaceMode = EParticleFluidSurfaceMode::ScreenSpaceFluid;
    };

    ENGINE_API PbfSimParams BuildPbfSimParams(
        const ParticleFluidVolumeComponent& volume,
        const mat4& worldMatrix,
        const vec4& sceneWindMotion,
        f32 dt,
        f32 elapsedTime,
        uint32 spawnStart,
        uint32 spawnCount,
        uint32 frameSeed,
        bool reset) noexcept;

    ENGINE_API std::vector<entt::entity> SelectActiveParticleFluidEntities(
        const entt::registry& registry,
        const vec3& cameraPosition,
        uint32 maxCount = PBF_MAX_ACTIVE_VOLUMES);

    ENGINE_API uint32 PopulatePbfLocalInteractors(
        PbfSimParams& params,
        const mat4& worldToLocal,
        const std::vector<PbfWorldInteractor>& worldInteractors) noexcept;

    class ENGINE_API ParticleFluidSimulationManager
    {
    public:
        static constexpr uint32 MaxSolverIterations = 6u;

        ParticleFluidSimulationManager() = default;
        ~ParticleFluidSimulationManager();

        ParticleFluidSimulationManager(const ParticleFluidSimulationManager&) = delete;
        ParticleFluidSimulationManager& operator=(const ParticleFluidSimulationManager&) = delete;

        // RenderPass가 열리기 전 Submit 단계에서 지형 높이맵 텍스처를 사전 업로드한다.
        void PrepareTerrainHeightmaps(RHI* rhi, const entt::registry& registry, const vec3& cameraPosition);
        void SimulateFrame(RHI* rhi, const entt::registry& registry, const vec3& cameraPosition, f32 dt, f32 elapsedTime);
        bool RenderScreenSpaceFluid(RHI* rhi, const mat4& view, const mat4& viewProj, f32 projY, uint32 screenWidth, uint32 screenHeight);
        void Shutdown();

        const std::vector<ActiveParticleFluidView>& GetActiveVolumes() const noexcept { return m_ActiveViews; }
        RHITexture* GetSsfrDepthSRV() const noexcept { return m_SsfrDepthSmoothB; }
        RHITexture* GetSsfrThicknessSRV() const noexcept { return m_SsfrThicknessU32; }
        RHITexture* GetSsfrFoamSRV() const noexcept { return m_SsfrFoamU32; }
        vec3 GetSsfrLiquidColor() const noexcept { return m_SsfrLiquidColor; }
        bool HasActiveSsfrVolumes() const noexcept { return m_HasActiveSsfrVolumes; }
        uint32 GetAllocatedSlotCount() const noexcept;
        void SetSolverIterations(uint32 iterations) noexcept;
        uint32 GetSolverIterations() const noexcept { return m_SolverIterations; }

    private:
        struct VolumeSlot
        {
            entt::entity Owner = entt::null;
            EParticleFluidBudget Budget = EParticleFluidBudget::High;
            uint32 MaxParticles = 0u;
            RHIBuffer* ParticleBuffer = nullptr;
            RHIBuffer* HashGridBuffer = nullptr;
            RHITexture* SdfVolume = nullptr;
            RHITexture* TerrainHeightTex = nullptr;
            vec3 BakedTerrainOrigin{ 0.0f };
            vec3 BakedTerrainExtents{ 0.0f };
            bool HasBakedTerrain = false;
            uint32 SpawnCursor = 0u;
            f32 SpawnAccumulator = 0.0f;
            bool NeedsReset = true;
            uint64 LastUsedFrame = 0u;

            bool IsAllocated() const noexcept { return ParticleBuffer != nullptr && HashGridBuffer != nullptr && SdfVolume != nullptr; }
        };

        bool EnsurePipelines();
        bool EnsureSlotBuffers(RHI* rhi, VolumeSlot& slot, EParticleFluidBudget budget);
        void EnsureSlotTerrainHeightmap(RHI* rhi, const entt::registry& registry, VolumeSlot& slot,
            const mat4& worldMatrix, const mat4& worldToLocal, const vec3& halfExtents);
        bool EnsureSsfrTextures(RHI* rhi, uint32 width, uint32 height);
        void ReleaseSsfrTextures();
        void ReleaseSlotBuffers(VolumeSlot& slot);
        VolumeSlot* AcquireSlot(RHI* rhi, entt::entity entity, EParticleFluidBudget budget);
        bool DispatchPbfSimulation(RHI* rhi, VolumeSlot& slot, const PbfSimParams& params, bool splat3DSdf);

    private:
        std::array<VolumeSlot, PBF_MAX_ACTIVE_VOLUMES> m_Slots{};
        std::vector<ActiveParticleFluidView> m_ActiveViews{};
        std::unordered_map<entt::entity, vec3> m_PrevInteractorPositions{};

        RHIPipeline* m_PredictPipeline = nullptr;
        RHIPipeline* m_HashClearPipeline = nullptr;
        RHIPipeline* m_HashBuildPipeline = nullptr;
        RHIPipeline* m_DensityLambdaPipeline = nullptr;
        RHIPipeline* m_SolveDeltaPosPipeline = nullptr;
        RHIPipeline* m_FinalizeVelocityPipeline = nullptr;
        RHIPipeline* m_SplatSdfPipeline = nullptr;
        RHIPipeline* m_SsfrClearPipeline = nullptr;
        RHIPipeline* m_SsfrSplatPipeline = nullptr;
        RHIPipeline* m_SsfrSmoothPipeline = nullptr;
        RHISampler* m_LinearClampSampler = nullptr;

        RHITexture* m_SsfrDepthU32 = nullptr;
        RHITexture* m_SsfrThicknessU32 = nullptr;
        RHITexture* m_SsfrFoamU32 = nullptr;
        RHITexture* m_SsfrDepthSmoothA = nullptr;
        RHITexture* m_SsfrDepthSmoothB = nullptr;
        uint32 m_SsfrWidth = 0u;
        uint32 m_SsfrHeight = 0u;
        vec3 m_SsfrLiquidColor{ 0.12f, 0.42f, 0.52f };
        bool m_HasActiveSsfrVolumes = false;

        bool m_PipelinesUnavailable = false;
        uint32 m_SolverIterations = PBF_DEFAULT_SOLVER_ITERATIONS;
        uint64 m_FrameCounter = 0u;
    };
}
