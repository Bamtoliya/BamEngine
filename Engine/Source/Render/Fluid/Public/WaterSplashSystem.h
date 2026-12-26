#pragma once

#include "Engine_API.h"
#include "RHITextureTypes.h"
#include "ResourceHandle.h"
#include "Texture.h"
#include "Types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

struct CameraBuffer;

namespace Engine
{
    class RHI;
    class RHIBuffer;
    class RHIPipeline;
    class RHISampler;
    class RHITexture;
    struct WaterSplashEvent;

    inline constexpr uint32 WATER_SPLASH_WORKGROUP_SIZE = 256u;
    inline constexpr uint32 WATER_SPLASH_MAX_EMITTERS = 32u;
    inline constexpr uint32 WATER_SPLASH_DEFAULT_MAX_PARTICLES = 4096u;
    inline constexpr uint32 WATER_SPLASH_MIN_PARTICLES = 256u;
    inline constexpr uint32 WATER_SPLASH_MAX_PARTICLES = 32768u;
    inline constexpr uint32 WATER_SPLASH_ATLAS_GRID_DIM = 8u;
    inline constexpr uint32 WATER_SPLASH_ATLAS_TILE_SIZE = 64u;
    inline constexpr uint32 WATER_SPLASH_ATLAS_RESOLUTION = WATER_SPLASH_ATLAS_GRID_DIM * WATER_SPLASH_ATLAS_TILE_SIZE;

    enum class EWaterSplashSource : uint32
    {
        WaterfallImpact = 0u,
        BuoyancyEntry = 1u,
        CharacterDynamic = 2u,
        ShorelineSurf = 3u
    };

    enum class EWaterSplashParticleType : uint32
    {
        DropletStreak = 0u,
        SplashCrown = 1u,
        FineMist = 2u
    };

    // Matches waterSplashSimCS.hlsl / waterSplashVS.hlsl GpuSplashParticle (64 bytes).
    struct GpuSplashParticle
    {
        vec4 PosAndAge{ 0.0f, 0.0f, 0.0f, -1.0f };
        vec4 VelAndMaxAge{ 0.0f, 0.0f, 0.0f, 1.0f };
        vec4 SizeRotTypeSeed{ 0.1f, 0.0f, 0.0f, 0.0f };
        vec4 WaterYStretchAlphaSource{ 0.0f, 1.0f, 1.0f, 0.0f };
    };
    static_assert(sizeof(GpuSplashParticle) == 64, "GpuSplashParticle must match waterSplash*.hlsl (64 bytes)");

    // Matches waterSplashSimCS.hlsl GpuSplashEmitterData (48 bytes).
    struct GpuSplashEmitterData
    {
        vec4 PosAndRadius{ 0.0f };
        vec4 VelAndWaterY{ 0.0f };
        vec4 SpeedIntensitySourceEnd{ 0.0f };
    };
    static_assert(sizeof(GpuSplashEmitterData) == 48, "GpuSplashEmitterData must match waterSplashSimCS.hlsl (48 bytes)");

    // Matches waterSplashSimCS.hlsl WaterSplashSimParams (b0, space3, 1600 bytes).
    struct WaterSplashSimParamsGPU
    {
        vec4 WindAndDeltaTime{ 0.0f };
        vec4 TimeGravityDragReset{ 0.0f, -9.81f, 0.75f, 0.0f };
        uint32 MaxParticles = WATER_SPLASH_DEFAULT_MAX_PARTICLES;
        uint32 SpawnStart = 0u;
        uint32 TotalSpawnCount = 0u;
        uint32 EmitterCount = 0u;
        uint32 FrameSeed = 0u;
        uint32 Flags = 0u;
        uint32 Pad0 = 0u;
        uint32 Pad1 = 0u;
        GpuSplashEmitterData Emitters[WATER_SPLASH_MAX_EMITTERS]{};
    };
    static_assert(sizeof(WaterSplashSimParamsGPU) == 1600, "WaterSplashSimParamsGPU must match waterSplashSimCS.hlsl (1600 bytes)");
    static_assert(offsetof(WaterSplashSimParamsGPU, Emitters) == 64);

    // Matches waterSplashPS.hlsl WaterSplashRenderParams (b0, space3, 96 bytes).
    struct WaterSplashRenderParamsGPU
    {
        vec4 AbsorptionAndBackscatter{ 0.35f, 0.07f, 0.03f, 0.002f };
        vec4 FogSettings{ 0.0f };
        vec4 FogColorAndWaterFlag{ 0.0f, 0.0f, 0.0f, 2.0f };
        vec4 SunDirAndIntensity{ 0.4f, 0.85f, 0.35f, 1.0f };
        vec4 SunColorAndFlags{ 1.0f, 0.96f, 0.90f, 0.0f };
        vec4 FlipbookParams{ 8.0f, 0.085f, 1.0f, 0.0f };
    };
    static_assert(sizeof(WaterSplashRenderParamsGPU) == 96, "WaterSplashRenderParamsGPU must match waterSplashPS.hlsl (96 bytes)");

    struct WaterSplashConfig
    {
        bool Enabled = true;
        uint32 MaxParticles = WATER_SPLASH_DEFAULT_MAX_PARTICLES;
        f32 IntensityScale = 1.0f;
        f32 OpticalFlowStrength = 0.085f;
    };

    struct WaterSplashEmitter
    {
        vec3 WorldPosition{ 0.0f };
        f32 Radius = 0.6f;
        vec3 BaseVelocity{ 0.0f, 2.5f, 0.0f };
        f32 ImpactSpeed = 4.0f;
        f32 WaterY = 0.0f;
        f32 Intensity = 1.0f;
        uint32 SpawnCount = 16u;
        EWaterSplashSource Source = EWaterSplashSource::WaterfallImpact;
    };

    struct WaterSplashDrawContext
    {
        const CameraBuffer* Camera = nullptr;
        const void* WaterLightingData = nullptr;
        uint32 WaterLightingSize = 0u;
        RHITexture* SceneDepth = nullptr;
        RHITexture* PrefilteredEnvMap = nullptr;
        RHITexture* SkyViewLut = nullptr;
        ETextureFormat ColorFormat = ETextureFormat::R16G16B16A16_FLOAT;
        vec4 AbsorptionAndBackscatter{ 0.35f, 0.07f, 0.03f, 0.002f };
        vec4 FogSettings{ 0.0f };
        vec3 FogColor{ 0.0f };
        f32 SunScattering = 0.35f;
        vec3 SunDirection{ 0.4f, 0.85f, 0.35f };
        f32 SunIntensity = 1.0f;
        vec3 SunColor{ 1.0f, 0.96f, 0.90f };
    };

    // U2-1..U2-3: Unified GPU Splash & 8x8 Optical Flow Flipbook System.
    // Zero-cost OFF: when disabled or idle (no active emitters / expired TTL), allocates 0 GPU resources and performs 0 dispatches/draws.
    class ENGINE_API WaterSplashSystem
    {
    public:
        WaterSplashSystem() = default;
        ~WaterSplashSystem();

        WaterSplashSystem(const WaterSplashSystem&) = delete;
        WaterSplashSystem& operator=(const WaterSplashSystem&) = delete;

        // Deterministic CPU procedural 8x8 RGBA8 color/alpha atlas + 8x8 optical flow map generator (headless-testable).
        static void GenerateProceduralFlipbook8x8(
            std::vector<uint8>& outAtlasRgba8,
            std::vector<uint8>& outFlowRgba8,
            uint32 tileSize = WATER_SPLASH_ATLAS_TILE_SIZE);

        void Configure(const WaterSplashConfig& config);
        void SetEnabled(bool enabled);
        [[nodiscard]] bool IsEnabled() const noexcept { return m_Config.Enabled; }
        [[nodiscard]] uint32 GetMaxParticles() const noexcept { return m_MaxParticles; }
        [[nodiscard]] bool HasActiveWork() const noexcept;
        [[nodiscard]] bool HasGpuResources() const noexcept { return m_ParticleBuffer != nullptr || m_ProceduralAtlasTex != nullptr; }

        // Frame emitter ingestion (4 unified sources).
        void ClearFrameEmitters() noexcept;
        void PushEmitter(const WaterSplashEmitter& emitter);
        void PushWaterfallImpact(const vec3& worldPos, f32 radius, f32 impactSpeed, f32 waterY, f32 intensity = 1.0f);
        void PushBuoyancyEntry(const vec3& worldPos, const vec3& velocity, f32 radius, f32 submergedRatio, f32 waterY);
        void PushCharacterImpact(const vec3& worldPos, const vec3& velocity, f32 radius, f32 waterY, f32 strength = 1.0f);
        void PushShorelineSurf(const vec3& worldPos, const vec2& shoreNormalXZ, f32 waveHeight, f32 waterY, f32 intensity = 1.0f);

        // Convenience adapter: feeds DeferredSceneInputs::CollectWaterWakeSources output directly into Buoyancy/Dynamic emitters.
        uint32 CollectFromWakeSources(std::span<const vec4> packedWakeSources, uint32 sourceCount, f32 waterY);

        // Call in Submit stage (outside RenderPass) to lazily create/upload particle buffer & 8x8 flipbook textures.
        // Returns false (zero allocation) when disabled or idle with no active emitters.
        bool PrepareGpuResources(RHI* rhi);

        // Ensures the 8x8 splash atlas & optical flow map are resident (e.g. for shared space4 Bindless use by pbfWhitewaterPS).
        bool EnsureFlipbookTextures(RHI* rhi);

        // Dispatches waterSplashSimCS and transitions the particle buffer to shader-read state.
        bool Simulate(RHI* rhi, f32 dt, f32 elapsedTime, const vec3& worldWindVelocity);

        // Draws active splash billboards (AlphaBlend) into the currently bound HDR color target.
        bool Render(RHI* rhi, const WaterSplashDrawContext& ctx);

        // U2-3: Emits delayed ballistic drop-back WaterSplashEvents for ShallowWater2DSolver & WaterFoamHistoryState.
        uint32 CollectReturnImpulses(f32 dt, std::vector<WaterSplashEvent>& outEvents);

        void ResetParticles() noexcept;
        void Shutdown();

        [[nodiscard]] RHITexture* GetSplashAtlasTexture() const noexcept;
        [[nodiscard]] RHITexture* GetSplashFlowMapTexture() const noexcept;
        [[nodiscard]] uint32 GetSplashAtlasBindlessIndex(RHI* rhi) const;
        [[nodiscard]] uint32 GetSplashFlowMapBindlessIndex(RHI* rhi) const;
        [[nodiscard]] uint32 GetPendingEmitterCount() const noexcept { return static_cast<uint32>(m_PendingEmitters.size()); }

    private:
        struct PendingReturnImpulse
        {
            vec3 WorldPosition{ 0.0f };
            vec3 Velocity{ 0.0f };
            f32 Radius = 0.5f;
            f32 ImpactSpeed = 2.0f;
            f32 Intensity = 0.5f;
            f32 DelayRemaining = 0.4f;
        };

        bool EnsureComputePipeline();
        bool EnsureDrawPipeline(ETextureFormat colorFormat);
        bool EnsureParticleBuffer(RHI* rhi);
        void ReleaseParticleBuffer();
        void ReleaseFlipbookTextures();

    private:
        WaterSplashConfig m_Config{};
        uint32 m_MaxParticles = WATER_SPLASH_DEFAULT_MAX_PARTICLES;
        uint32 m_SpawnCursor = 0u;
        uint64 m_FrameCounter = 0u;
        f32 m_ActiveParticleTtl = 0.0f;
        bool m_NeedsReset = true;
        bool m_PipelinesUnavailable = false;
        bool m_DiskFlipbooksChecked = false;

        std::vector<WaterSplashEmitter> m_PendingEmitters{};
        std::vector<PendingReturnImpulse> m_PendingReturns{};

        RHIBuffer* m_ParticleBuffer = nullptr;
        uint32 m_AllocatedParticleCount = 0u;

        ResourceHandle<Texture> m_DiskAtlasTex{};
        ResourceHandle<Texture> m_DiskFlowTex{};
        RHITexture* m_ProceduralAtlasTex = nullptr;
        RHITexture* m_ProceduralFlowTex = nullptr;

        RHIPipeline* m_SimPipeline = nullptr;
        RHIPipeline* m_DrawPipeline = nullptr;
        ETextureFormat m_DrawPipelineFormat = ETextureFormat::UNKNOWN;
        RHISampler* m_LinearClampSampler = nullptr;
        RHISampler* m_PointClampSampler = nullptr;
    };
}
