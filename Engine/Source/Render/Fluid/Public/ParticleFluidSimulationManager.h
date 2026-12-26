#pragma once

#include "Engine_API.h"
#include "HeroFluidFlipSolver.h"
#include "ParticleFluidVolumeComponent.h"
#include "Texture.h"

#include <entt/entity/registry.hpp>
#include <array>
#include <atomic>
#include <memory>
#include <unordered_map>
#include <vector>

namespace Engine
{
    class RHI;
    class RHIBuffer;
    class RHIPipeline;
    class RHISampler;
    class RHITexture;
    class ShallowWater2DSolver;
    class WaterFoamHistoryState;
    struct WaterSplashEvent;

    // SSFR supports 50-100% of the active render extent with a 1080p pixel budget.
    [[nodiscard]] ENGINE_API glm::uvec2 ResolveParticleFluidSsfrExtent(uint32 width, uint32 height, f32 scale) noexcept;

    inline constexpr uint32 PBF_MAX_INTERACTORS = 8u;
    inline constexpr uint32 PBF_MAX_OBSTACLES = 16u;
    inline constexpr uint32 PBF_FLAG_RESET = 1u << 0u;
    inline constexpr uint32 PBF_FLAG_TERRAIN_COLLISION = 1u << 1u;
    inline constexpr uint32 PBF_FLAG_WHITEWATER = 1u << 2u;
    inline constexpr uint32 PBF_FLAG_CONTAIN_IN_BOX = 1u << 3u;
    inline constexpr uint32 PBF_FLAG_HAS_TERRAIN_HEIGHTMAP = 1u << 4u;
    inline constexpr uint32 PBF_FLAG_COLLIDER_COLLISION = 1u << 5u;
    inline constexpr uint32 PBF_FLAG_COHESIVE_BLOB = 1u << 6u;
    inline constexpr uint32 PBF_TERRAIN_HEIGHTMAP_DIM = 64u;
    inline constexpr uint32 PBF_WATER_IMPACT_DIM = 128u;

    inline constexpr uint32 PBF_OBSTACLE_BOX = 0u;
    inline constexpr uint32 PBF_OBSTACLE_SPHERE = 1u;
    inline constexpr uint32 PBF_OBSTACLE_CAPSULE = 2u;

    struct PbfBoundarySample
    {
        bool HasTerrain = false;
        bool HasWater = false;
        f32 TerrainY = 0.0f;
        f32 WaterY = 0.0f;

        bool DiffersFrom(const PbfBoundarySample& baked) const noexcept
        {
            constexpr f32 tolerance = 0.05f;
            return HasTerrain != baked.HasTerrain || HasWater != baked.HasWater ||
                (HasTerrain && glm::abs(TerrainY - baked.TerrainY) > tolerance) ||
                (HasWater && glm::abs(WaterY - baked.WaterY) > tolerance);
        }
    };

    struct PbfInteractorData
    {
        vec4 LocalPositionAndRadius{ 0.0f };
        vec4 LocalVelocityAndStrength{ 0.0f };
    };
    static_assert(sizeof(PbfInteractorData) == 32, "PbfInteractorData must be 32 bytes");

    // 볼륨 로컬 공간 기준 해석적 장애물 SDF (Box OBB / Sphere / Capsule Y, 80 bytes)
    struct PbfObstacleData
    {
        vec4 LocalToObsRow0{ 1.0f, 0.0f, 0.0f, 0.0f }; // xyz: 로컬 X단위축, w: -dot(X, center)
        vec4 LocalToObsRow1{ 0.0f, 1.0f, 0.0f, 0.0f }; // xyz: 로컬 Y단위축, w: -dot(Y, center)
        vec4 LocalToObsRow2{ 0.0f, 0.0f, 1.0f, 0.0f }; // xyz: 로컬 Z단위축, w: -dot(Z, center)
        vec4 ExtentsAndType{ 0.5f, 0.5f, 0.5f, 0.0f }; // Box: halfExtents, Sphere: (r,r,r), Capsule: (r,halfCyl,r), w: type
        vec4 VelocityAndFriction{ 0.0f, 0.0f, 0.0f, 0.25f }; // xyz: 볼륨 로컬 선속도(m/s), w: 마찰 계수
    };
    static_assert(sizeof(PbfObstacleData) == 80, "PbfObstacleData must be 80 bytes");

    struct PbfWorldInteractor
    {
        vec3 WorldPosition{ 0.0f };
        f32 Radius = 1.5f;
        vec3 WorldVelocity{ 0.0f };
        f32 Strength = 1.0f;
    };

    struct PbfWorldObstacle
    {
        entt::entity Owner = entt::null;
        uint32 ShapeType = PBF_OBSTACLE_BOX;
        vec3 WorldCenter{ 0.0f };
        vec3 WorldAxisX{ 1.0f, 0.0f, 0.0f };
        vec3 WorldAxisY{ 0.0f, 1.0f, 0.0f };
        vec3 WorldAxisZ{ 0.0f, 0.0f, 1.0f };
        vec3 WorldExtents{ 0.5f, 0.5f, 0.5f }; // Box: halfExtents, Sphere: (r,r,r), Capsule: (r, halfCyl, r)
        vec3 WorldVelocity{ 0.0f };
        f32 Friction = 0.25f;
    };

    // pbfFluid.hlsli의 PbfSimParams (b0, space3, RHI CBV slot 2)와 1:1 일치 (1,920 bytes)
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
        f32 DebugSdfMode = 1.0f;
        uint32 ObstacleCount = 0u;
        uint32 ContactCapacity = 0u;
        f32 BlobAnchorStiffness = 0.0f;

        PbfInteractorData Interactors[PBF_MAX_INTERACTORS]{};
        PbfObstacleData Obstacles[PBF_MAX_OBSTACLES]{};
        mat4 ContactLocalToWorld{ 1.0f };
        mat4 ContactNormalToWorld{ 1.0f };
        uint32 ObstacleOwners[PBF_MAX_OBSTACLES]{};
    };
    static_assert(sizeof(PbfSimParams) == 1920, "PbfSimParams must match pbfFluid.hlsli (1920 bytes)");
    static_assert(PBF_MAX_OBSTACLES == 16u && PBF_CONTACT_CAPACITY <= PBF_HASH_TABLE_SIZE);
    static_assert((PBF_CONTACT_CAPACITY & (PBF_CONTACT_CAPACITY - 1u)) == 0u);

    inline constexpr uint32 PBF_WHITEWATER_MAX_PARTICLES = 4096u;

    struct GpuWhitewaterParticle
    {
        vec4 PosAndAge{ 0.0f, 0.0f, 0.0f, -1.0f };
        vec4 VelAndMaxAge{ 0.0f, 0.0f, 0.0f, 1.0f };
        vec4 SizeRotTypeSeed{ 0.0f, 0.0f, 0.0f, 0.0f };
    };
    static_assert(sizeof(GpuWhitewaterParticle) == 48, "GpuWhitewaterParticle must match pbfWhitewater*.hlsl (48 bytes)");

    // pbfAnisotropyCS.hlsl의 PbfAnisotropyParams (b1, space3, RHI CBV slot 3)와 1:1 일치 (32 bytes)
    struct PbfAnisotropyParamsGPU
    {
        uint32 HashGridBindlessIndex = 0xFFFFFFFFu;
        f32 SmoothingLambda = 0.55f;
        f32 MaxStretchRatio = 4.0f;
        f32 MinScale = 0.35f;

        f32 MaxScale = 2.2f;
        uint32 MinNeighbors = 6u;
        uint32 Pad0 = 0u;
        uint32 Pad1 = 0u;
    };
    static_assert(sizeof(PbfAnisotropyParamsGPU) == 32, "PbfAnisotropyParamsGPU must match pbfAnisotropyCS.hlsl (32 bytes)");

    // Phase L3(3D SDF) / Phase L4(SSFR) / Phase Q3(Whitewater 빌보드) / U4 Hero 렌더링 패스 소비용 읽기 전용 뷰
    struct ActiveParticleFluidView
    {
        entt::entity Entity = entt::null;
        RHIBuffer* ParticleBuffer = nullptr;
        RHIBuffer* HashGridBuffer = nullptr;
        // 이번 시뮬레이션 스텝의 u1 접촉 테이블. 0이면 이전 프레임 내용도 읽지 않는다.
        uint32 ContactOffsetBytes = 0u;
        RHIBuffer* WhitewaterBuffer = nullptr;
        RHITexture* SdfVolumeSRV = nullptr;
        // U4 Opt-In Hero Fluid 리소스 (비활성 시 항상 nullptr)
        RHIBuffer* AnisotropyBuffer = nullptr;
        RHITexture* HighResCollisionSdfSRV = nullptr;
        bool AnisotropicSsfrActive = false;
        bool LocalFlipApicActive = false;
        bool HighResSdf128Active = false;
        uint32 MaxParticles = 0u;
        uint32 WhitewaterCount = 0u;
        mat4 LocalToWorld{ 1.0f };
        mat4 WorldToLocal{ 1.0f };
        vec3 BoundsHalfExtents{ 8.0f, 10.0f, 8.0f };
        f32 ParticleRadius = 0.08f;
        vec3 LiquidColor{ 0.12f, 0.42f, 0.52f };
        EParticleFluidSurfaceMode SurfaceMode = EParticleFluidSurfaceMode::ScreenSpaceFluid;
        EParticleFluidAppearanceProfile AppearanceProfile = EParticleFluidAppearanceProfile::AeratedWaterfall;
        f32 EffectiveAeration = PBF_DEFAULT_WATERFALL_AERATION;
        // Phase Q6: 하이브리드 폭포 코어 수막 리본 파라미터
        bool EnableCoreSheet = false;
        f32 CoreSheetOpacity = 0.76f;
        f32 CoreSheetScrollSpeed = 2.8f;
        vec3 CoreEmitWorld{ 0.0f };
        vec3 CoreAxisX{ 1.0f, 0.0f, 0.0f };
        f32 CoreHalfWidth = 2.0f;
        f32 CoreThickness = 0.35f;
        vec3 CoreVelWorld{ 0.0f, -2.0f, 2.0f };
        vec3 CoreAccelWorld{ 0.0f, -9.81f, 0.0f };
        f32 CoreFallTime = 1.4f;
        f32 CoreWaterY = 0.0f;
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

    ENGINE_API std::vector<PbfWorldObstacle> CollectPbfWorldObstacles(
        const entt::registry& registry,
        const std::unordered_map<entt::entity, vec3>& prevPositions,
        std::unordered_map<entt::entity, vec3>& nextPositions,
        f32 dt);

    ENGINE_API uint32 PopulatePbfLocalObstacles(
        PbfSimParams& params,
        entt::entity fluidEntity,
        const mat4& worldToLocal,
        const std::vector<PbfWorldObstacle>& worldObstacles,
        entt::entity ignoreEntity = entt::null) noexcept;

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
        RHITexture* GetSsfrAttrSRV() const noexcept { return m_SsfrAttrSmoothB; }
        RHITexture* GetSsfrThicknessSRV() const noexcept { return m_SsfrThicknessU32; }
        RHITexture* GetSsfrFoamSRV() const noexcept { return m_SsfrFoamU32; }
        RHITexture* GetWaterImpactTexture() const noexcept { return m_HasWaterImpact ? m_WaterImpactU32 : nullptr; }
        vec4 GetWaterImpactBounds() const noexcept { return m_HasWaterImpact ? m_WaterImpactBounds : vec4(0.0f); }
        bool HasWaterImpact() const noexcept { return m_HasWaterImpact; }
        RHIPipeline* GetWhitewaterDrawPipeline() const noexcept { return m_WhitewaterDrawPipeline; }
        RHIPipeline* GetCoreSheetDrawPipeline() const noexcept { return m_CoreSheetDrawPipeline; }
        RHITexture* GetWhitewaterSplashFlipbookSRV() const noexcept;
        RHITexture* GetWhitewaterMistFlipbookSRV() const noexcept;
        vec3 GetSsfrLiquidColor() const noexcept { return m_SsfrLiquidColor; }
        f32 GetSsfrAerationStrength() const noexcept { return m_SsfrAerationStrength; }
        bool HasActiveSsfrVolumes() const noexcept { return m_HasActiveSsfrVolumes; }
        uint32 GetAllocatedSlotCount() const noexcept;
        void SetSolverIterations(uint32 iterations) noexcept;
        uint32 GetSolverIterations() const noexcept { return m_SolverIterations; }

        // U4 Opt-In Hero Fluid 전역 게이트 및 진단 (기본 OFF = 0 VRAM / 0 ms GPU)
        void SetHeroAnisotropicSsfrEnabled(bool enabled);
        [[nodiscard]] bool IsHeroAnisotropicSsfrEnabled() const noexcept { return m_HeroAnisotropicSsfrEnabled.load(std::memory_order_relaxed); }
        void SetHeroLocalFlipApicEnabled(bool enabled);
        [[nodiscard]] bool IsHeroLocalFlipApicEnabled() const noexcept { return m_HeroLocalFlipApicEnabled.load(std::memory_order_relaxed); }
        void SetHeroHighResSdf128Enabled(bool enabled);
        [[nodiscard]] bool IsHeroHighResSdf128Enabled() const noexcept { return m_HeroHighResSdf128Enabled.load(std::memory_order_relaxed); }
        void SetHeroFlipRatio(f32 ratio) noexcept;
        [[nodiscard]] f32 GetHeroFlipRatio() const noexcept { return m_HeroFlipRatio.load(std::memory_order_relaxed); }
        [[nodiscard]] uint32 GetAllocatedHeroAnisotropyCount() const noexcept;
        [[nodiscard]] uint32 GetAllocatedHeroFlipSolverCount() const noexcept;
        [[nodiscard]] uint32 GetAllocatedHeroSdf128Count() const noexcept;
        [[nodiscard]] uint64 GetAllocatedHeroVramBytes() const noexcept;

        // U4: Couples active waterfall/particle plunge contacts directly into U3 ShallowWater2DSolver and U1 WaterFoamHistoryState
        // using the unified water surface query without duplicating simulation states.
        uint32 CouplePlungeSplashes(
            const entt::registry& registry,
            f32 time,
            ShallowWater2DSolver* shallowWaterSolver,
            WaterFoamHistoryState* foamHistory,
            std::vector<WaterSplashEvent>* outEvents = nullptr) const;

    private:
        struct VolumeSlot
        {
            entt::entity Owner = entt::null;
            EParticleFluidBudget Budget = EParticleFluidBudget::High;
            uint32 MaxParticles = 0u;
            RHIBuffer* ParticleBuffer = nullptr;
            RHIBuffer* HashGridBuffer = nullptr;
            RHIBuffer* WhitewaterBuffer = nullptr;
            RHITexture* SdfVolume = nullptr;
            RHITexture* TerrainHeightTex = nullptr;
            // U4 Opt-In Hero Fluid 리소스 (모두 기본 nullptr, 비활성 시 0 바이트)
            RHIBuffer* AnisotropyBuffer = nullptr;
            RHITexture* HighResCollisionSdf128 = nullptr;
            std::unique_ptr<HeroFluidFlipSolver> FlipSolver{};
            uint64 HighResSdf128Hash = 0ull;
            bool HighResSdf128Dirty = true;
            bool ComponentWantsAniso = false;
            bool ComponentWantsFlip = false;
            bool ComponentWantsSdf128 = false;
            vec3 BakedTerrainOrigin{ 0.0f };
            vec3 BakedTerrainExtents{ 0.0f };
            vec3 BakedTerrainAxisX{ 1.0f, 0.0f, 0.0f };
            vec3 BakedTerrainAxisZ{ 0.0f, 0.0f, 1.0f };
            bool HasBakedTerrain = false;
            std::array<vec2, 3> BoundaryXZ{};
            std::array<PbfBoundarySample, 3> BakedBoundary{};
            uint64 NextBoundaryCheck = 0u;
            vec3 PlungeEmitCache{ 0.0f };
            vec3 PlungeVelCache{ 0.0f };
            vec3 PlungeWindCache{ 0.0f };
            vec3 PlungeWorld{ 0.0f };
            f32 PlungeRadius = 1.4f;
            f32 PlungeSpeed = 6.0f;
            f32 PlungeFallTime = 1.4f;
            bool HasPlungeWater = false;
            bool HasBakedPlunge = false;
            bool PlungeTerrainCollision = false;
            uint32 SpawnCursor = 0u;
            f32 SpawnAccumulator = 0.0f;
            uint32 WhitewaterCursor = 0u;
            f32 WhitewaterSpawnAccum = 0.0f;
            bool NeedsReset = true;
            bool WhitewaterNeedsReset = true;
            uint64 LastUsedFrame = 0u;

            bool IsAllocated() const noexcept { return ParticleBuffer != nullptr && HashGridBuffer != nullptr && SdfVolume != nullptr; }
        };

        bool EnsurePipelines();
        bool EnsureAnisotropyPipeline();
        bool EnsureHeroSdf128Pipeline();
        void EnsureWhitewaterFlipbooks();
        bool EnsureSlotBuffers(RHI* rhi, VolumeSlot& slot, EParticleFluidBudget budget);
        bool EnsureSlotAnisotropyBuffer(RHI* rhi, VolumeSlot& slot);
        void ReleaseSlotAnisotropyBuffer(VolumeSlot& slot);
        bool EnsureSlotHighResSdf128(RHI* rhi, VolumeSlot& slot);
        void ReleaseSlotHighResSdf128(VolumeSlot& slot);
        void ReleaseSlotFlipSolver(VolumeSlot& slot);
        void EnsureSlotTerrainHeightmap(RHI* rhi, const entt::registry& registry, VolumeSlot& slot,
            const mat4& worldMatrix, const mat4& worldToLocal, const vec3& halfExtents, const vec3& emitWorld);
        bool EnsureSsfrTextures(RHI* rhi, uint32 width, uint32 height);
        void ReleaseSsfrTextures();
        bool EnsureWaterImpactTexture(RHI* rhi);
        void DispatchWaterImpactMap(RHI* rhi);
        void ReleaseSlotBuffers(VolumeSlot& slot);
        VolumeSlot* AcquireSlot(RHI* rhi, entt::entity entity, EParticleFluidBudget budget);
        bool DispatchPbfSimulation(RHI* rhi, VolumeSlot& slot, const PbfSimParams& params, bool splat3DSdf);
        bool DispatchHighResCollisionSdf128(RHI* rhi, VolumeSlot& slot, const PbfSimParams& params);
        bool DispatchAnisotropyPass(RHI* rhi, VolumeSlot& slot, const PbfSimParams& params);
        [[nodiscard]] bool ResolveGlobalAnisotropicSsfr() const noexcept;
        [[nodiscard]] bool ResolveGlobalLocalFlipApic() const noexcept;
        [[nodiscard]] bool ResolveGlobalHighResSdf128() const noexcept;
        [[nodiscard]] f32 ResolveHeroFlipRatio(f32 componentRatio) const noexcept;

    private:
        std::array<VolumeSlot, PBF_MAX_ACTIVE_VOLUMES> m_Slots{};
        std::vector<ActiveParticleFluidView> m_ActiveViews{};
        std::unordered_map<entt::entity, vec3> m_PrevInteractorPositions{};
        std::unordered_map<entt::entity, vec3> m_PrevObstaclePositions{};

        RHIPipeline* m_PredictPipeline = nullptr;
        RHIPipeline* m_HashClearPipeline = nullptr;
        RHIPipeline* m_HashBuildPipeline = nullptr;
        RHIPipeline* m_DensityLambdaPipeline = nullptr;
        RHIPipeline* m_SolveDeltaPosPipeline = nullptr;
        RHIPipeline* m_FinalizeVelocityPipeline = nullptr;
        RHIPipeline* m_WaterImpactPipeline = nullptr;
        RHIPipeline* m_SplatSdfPipeline = nullptr;
        RHIPipeline* m_SsfrClearPipeline = nullptr;
        RHIPipeline* m_SsfrSplatPipeline = nullptr;
        RHIPipeline* m_SsfrSmoothPipeline = nullptr;
        RHIPipeline* m_WhitewaterSimPipeline = nullptr;
        RHIPipeline* m_WhitewaterDrawPipeline = nullptr;
        RHIPipeline* m_CoreSheetDrawPipeline = nullptr;
        RHIPipeline* m_AnisotropyPipeline = nullptr;
        RHIPipeline* m_HeroSdf128Pipeline = nullptr;
        RHISampler* m_LinearClampSampler = nullptr;

        ResourceHandle<Texture> m_SplashFlipbook{};
        ResourceHandle<Texture> m_MistFlipbook{};
        bool m_FlipbooksChecked = false;

        RHITexture* m_SsfrDepthU32 = nullptr;
        RHITexture* m_SsfrThicknessU32 = nullptr;
        RHITexture* m_SsfrFoamU32 = nullptr;
        RHITexture* m_SsfrDepthSmoothA = nullptr;
        RHITexture* m_SsfrDepthSmoothB = nullptr;
        RHITexture* m_SsfrAttrSmoothA = nullptr;
        RHITexture* m_SsfrAttrSmoothB = nullptr;
        RHITexture* m_WaterImpactU32 = nullptr;
        vec4 m_WaterImpactBounds{ 0.0f };
        bool m_HasWaterImpact = false;
        uint32 m_SsfrWidth = 0u;
        uint32 m_SsfrHeight = 0u;
        vec3 m_SsfrLiquidColor{ 0.12f, 0.42f, 0.52f };
        f32 m_SsfrAerationStrength = PBF_DEFAULT_WATERFALL_AERATION;
        bool m_HasActiveSsfrVolumes = false;

        bool m_PipelinesUnavailable = false;
        bool m_AnisotropyPipelineUnavailable = false;
        bool m_HeroSdf128PipelineUnavailable = false;
        std::atomic<bool> m_HeroAnisotropicSsfrEnabled{ false };
        std::atomic<bool> m_HeroLocalFlipApicEnabled{ false };
        std::atomic<bool> m_HeroHighResSdf128Enabled{ false };
        std::atomic<bool> m_HasGlobalOnlyHeroAniso{ false };
        std::atomic<bool> m_HasGlobalOnlyHeroFlip{ false };
        std::atomic<bool> m_HasGlobalOnlyHeroSdf128{ false };
        std::atomic<f32> m_HeroFlipRatio{ 0.95f };
        uint32 m_SolverIterations = PBF_DEFAULT_SOLVER_ITERATIONS;
        uint64 m_FrameCounter = 0u;
    };
}
