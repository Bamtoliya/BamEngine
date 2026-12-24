#pragma once

#include "Engine_API.h"
#include "MpmViscoelasticComponent.h"
#include "ParticleFluidSimulationManager.h"

#include <entt/entity/registry.hpp>
#include <array>
#include <unordered_map>
#include <vector>

namespace Engine
{
    class RHI;
    class RHIBuffer;
    class RHIPipeline;
    class RHITexture;

    inline constexpr uint32 MPM_GRID_DIM = 64u;
    inline constexpr uint32 MPM_GRID_CELLS = MPM_GRID_DIM * MPM_GRID_DIM * MPM_GRID_DIM;
    inline constexpr uint32 MPM_STATS_HEADER_BYTES = 64u;
    inline constexpr uint32 MPM_MAX_OBSTACLES = 16u;
    inline constexpr uint32 MPM_MAX_ACTIVE_VOLUMES = 2u;
    inline constexpr uint32 MPM_READBACK_RING = 4u;

    struct MpmParticleGpu
    {
        vec4 PosMass{ 0.0f };
        vec4 VelVol{ 0.0f };
        vec4 C0{ 0.0f };
        vec4 C1{ 0.0f };
        vec4 C2{ 0.0f };
        vec4 F0{ 1.0f, 0.0f, 0.0f, 0.0f };
        vec4 F1{ 0.0f, 1.0f, 0.0f, 0.0f };
        vec4 F2{ 0.0f, 0.0f, 1.0f, 0.0f };
    };
    static_assert(sizeof(MpmParticleGpu) == 128, "MpmParticleGpu must match mpmFluid.hlsli (128 bytes)");

    struct MpmObstacleGpu
    {
        vec4 WorldToObsRow0{ 1.0f, 0.0f, 0.0f, 0.0f };
        vec4 WorldToObsRow1{ 0.0f, 1.0f, 0.0f, 0.0f };
        vec4 WorldToObsRow2{ 0.0f, 0.0f, 1.0f, 0.0f };
        vec4 ExtentsAndType{ 0.5f, 0.5f, 0.5f, 0.0f };
        vec4 VelocityAndFriction{ 0.0f, 0.0f, 0.0f, 0.4f };
    };
    static_assert(sizeof(MpmObstacleGpu) == 80, "MpmObstacleGpu must match mpmFluid.hlsli (80 bytes)");

    struct MpmSimParamsGpu
    {
        vec3 GridOriginWorld{ 0.0f };
        f32 GridCellSize = 0.075f;

        vec3 SpawnCenterWorld{ 0.0f };
        f32 InvGridCellSize = 1.0f / 0.075f;

        vec3 PrevComWorld{ 0.0f };
        f32 SpawnRadius = 0.5f;

        vec3 GravityWorld{ 0.0f, -9.81f, 0.0f };
        f32 SubDt = 0.002f;

        vec3 ControlAccelWorld{ 0.0f };
        f32 LambdaLame = 10000.0f;

        vec3 PendingImpulseWorld{ 0.0f };
        f32 MuLame = 10000.0f;

        vec3 SplitAxisWorld{ 1.0f, 0.0f, 0.0f };
        f32 SplitStrength = 0.0f;

        f32 PlasticityRelaxation = 3.8f;
        f32 ShearThickening = 0.0f;
        f32 Viscosity = 0.1f;
        f32 SurfaceTension = 7.5f;

        f32 Friction = 0.45f;
        f32 Restitution = 0.12f;
        f32 Adhesion = 2.0f;
        f32 MergeAttraction = 0.0f;

        uint32 ParticleCount = 8192u;
        uint32 ObstacleCount = 0u;
        uint32 Flags = 0u;
        uint32 FrameSeed = 0u;

        f32 FloorPlaneY = -1000.0f;
        f32 ParticleMass = 0.064f;
        f32 ParticleRestVol = 6.4e-5f;
        f32 Pad0 = 0.0f;

        MpmObstacleGpu Obstacles[MPM_MAX_OBSTACLES]{};
    };
    static_assert(sizeof(MpmSimParamsGpu) == 1456, "MpmSimParamsGpu must match mpmFluid.hlsli (1456 bytes)");

    struct MpmSsfrParamsGpu
    {
        mat4 View{ 1.0f };
        mat4 ViewProj{ 1.0f };

        uint32 ScreenWidth = 1u;
        uint32 ScreenHeight = 1u;
        uint32 ParticleCountSsfr = 8192u;
        f32 ParticleRenderRadius = 0.068f;

        f32 ProjY = 1.0f;
        f32 PixelScale = 1.0f;
        f32 BlurDirX = 1.0f;
        f32 BlurDirY = 0.0f;

        uint32 PassIndex = 0u;
        vec3 SsfrPad{ 0.0f };
    };
    static_assert(sizeof(MpmSsfrParamsGpu) == 176, "MpmSsfrParamsGpu must match mpmFluid.hlsli (176 bytes)");

    struct MpmCompositeParamsGpu
    {
        vec4 BaseColorAndIor{ 0.14f, 0.92f, 0.56f, 1.38f };
        vec4 DeepColorAndDispersion{ 0.02f, 0.34f, 0.24f, 0.032f };
        vec4 LightDirAndIntensity{ 0.4f, 0.8f, 0.3f, 2.0f };
        vec4 LightColorAndMode{ 1.0f, 0.98f, 0.94f, 0.0f };
        vec4 SurfaceParams{ 0.96f, 0.0f, 0.0f, 0.0f };
    };
    static_assert(sizeof(MpmCompositeParamsGpu) == 80, "MpmCompositeParamsGpu must match mpmCompositePS.hlsl (80 bytes)");

    ENGINE_API std::vector<entt::entity> SelectActiveMpmViscoelasticEntities(
        const entt::registry& registry,
        const vec3& cameraPosition,
        uint32 maxCount = MPM_MAX_ACTIVE_VOLUMES);

    class ENGINE_API MpmViscoelasticManager
    {
    public:
        MpmViscoelasticManager() = default;
        ~MpmViscoelasticManager();

        MpmViscoelasticManager(const MpmViscoelasticManager&) = delete;
        MpmViscoelasticManager& operator=(const MpmViscoelasticManager&) = delete;

        bool SimulateAndRenderSsfr(
            RHI* rhi,
            entt::registry& registry,
            const vec3& cameraPosition,
            const mat4& view,
            const mat4& viewProj,
            f32 projY,
            uint32 screenWidth,
            uint32 screenHeight,
            f32 dt);

        bool CompositeOverlays(
            RHI* rhi,
            const void* cameraCBuffer,
            uint32 cameraCBufferSize,
            RHITexture* sceneColor,
            RHITexture* sceneDepth,
            RHITexture* translucentDepth,
            RHITexture* envPrefiltered,
            const vec4& sunDirAndIntensity,
            const vec4& sunColor,
            f32 elapsedTime);

        void Shutdown();
        bool HasActiveOverlays() const noexcept { return !m_RenderOrder.empty(); }
        uint32 GetAllocatedSlotCount() const noexcept;

    private:
        struct VolumeSlot
        {
            entt::entity Owner = entt::null;
            uint32 ParticleCapacity = 0u;
            uint32 ActiveParticles = 0u;
            RHIBuffer* ParticleBuffer = nullptr;
            RHIBuffer* GridBuffer = nullptr;
            std::array<RHIBuffer*, MPM_READBACK_RING> StatsReadback{};
            std::array<vec3, MPM_READBACK_RING> GridOriginAtWrite{};
            std::array<bool, MPM_READBACK_RING> ReadbackArmed{};
            RHITexture* DepthFinal = nullptr;
            RHITexture* AttrFinal = nullptr;
            vec3 TrackedCom{ 0.0f };
            bool Initialized = false;
            MpmCompositeParamsGpu CompositeParams{};
            f32 CameraDistSq = 0.0f;

            bool IsAllocated() const noexcept { return ParticleBuffer != nullptr && GridBuffer != nullptr; }
        };

        bool EnsurePipelines();
        bool EnsureSlotBuffers(RHI* rhi, VolumeSlot& slot, uint32 particleCount);
        bool EnsureScratchTextures(RHI* rhi, uint32 screenWidth, uint32 screenHeight);
        void ReleaseSlotBuffers(VolumeSlot& slot);
        void ReleaseScratchTextures();
        VolumeSlot* AcquireSlot(RHI* rhi, entt::entity entity, uint32 particleCount);

        RHIPipeline* m_InitPipeline = nullptr;
        RHIPipeline* m_GridClearPipeline = nullptr;
        RHIPipeline* m_P2GPipeline = nullptr;
        RHIPipeline* m_GridUpdatePipeline = nullptr;
        RHIPipeline* m_G2PPipeline = nullptr;
        RHIPipeline* m_SsfrClearPipeline = nullptr;
        RHIPipeline* m_SsfrSplatPipeline = nullptr;
        RHIPipeline* m_SsfrSmoothPipeline = nullptr;
        RHIPipeline* m_CompositePipeline = nullptr;
        bool m_PipelinesUnavailable = false;

        std::array<VolumeSlot, MPM_MAX_ACTIVE_VOLUMES> m_Slots{};
        std::vector<uint32> m_RenderOrder;
        std::unordered_map<entt::entity, vec3> m_PrevObstaclePositions;

        RHITexture* m_DepthU32 = nullptr;
        RHITexture* m_ThicknessU32 = nullptr;
        RHITexture* m_StrainU32 = nullptr;
        RHITexture* m_DepthSmoothA = nullptr;
        RHITexture* m_AttrSmoothA = nullptr;
        RHITexture* m_DepthSmoothB = nullptr;
        RHITexture* m_AttrSmoothB = nullptr;
        uint32 m_SsfrWidth = 0u;
        uint32 m_SsfrHeight = 0u;
        uint64 m_FrameCounter = 0u;
    };
}
