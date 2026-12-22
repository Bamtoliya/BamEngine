#pragma once

#include "Engine_API.h"
#include "OceanFFTSolver.h"
#include "RenderDomainHooks.h"
#include "RenderGraph.h"
#include "ShallowWater2DSolver.h"
#include "Types.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Engine
{
    struct WaterfallImpact
    {
        vec3 World{ 0.0f };
        f32 ImpactSpeed = 0.0f;
        f32 FallTime = 1.4f;
        bool HitWater = false;
        bool HitTerrain = false;
    };
    // Predict direct water contact, or a bounded downhill runoff along the incoming horizontal motion.
    // Mesh collider contacts and fluid spreading are not simulated by this CPU approximation.
    ENGINE_API WaterfallImpact PredictWaterfallImpact(const entt::registry& world,
        const RenderTerrainWaterHooks& hooks, const vec3& source, const vec3& velocity,
        const vec3& acceleration, bool terrainCollision);

    // U1: Matches unifiedWater.hlsli UnifiedWaterParams (64 bytes, 16-byte aligned).
    struct UnifiedWaterParams
    {
        vec3 Absorption{ 0.35f, 0.07f, 0.03f };
        f32 Backscattering = 0.002f;

        vec3 ScatterTint{ 1.0f, 1.0f, 1.0f };
        f32 RefractionStrength = 1.0f;

        f32 ShoreFoamWidth = 0.65f;
        f32 CrestFoamThreshold = 0.78f;
        f32 FoamStrength = 1.0f;
        f32 CausticStrength = 1.0f;

        f32 CausticChromaticAberration = 0.015f;
        f32 CrestSssStrength = 0.45f;
        f32 FoamAdvectionDecay = 0.94f;
        f32 WaterF0 = 0.02f;

        ENGINE_API void ValidateAndSanitize() noexcept;
    };
    static_assert(sizeof(UnifiedWaterParams) == 64, "UnifiedWaterParams must match unifiedWater.hlsli (64 bytes)");

    // U1: Multi-channel persistent foam history grid (R=crest, G=shore, B=wake/splash, A=age/density).
    class ENGINE_API WaterFoamHistoryState
    {
    public:
        void Initialize(uint32 resolution, const vec2& worldOriginXZ, const vec2& worldExtentXZ);
        void Clear();
        void InjectSplashFoam(const vec2& worldXZ, f32 radius, f32 intensity);
        void InjectCrestFoam(const vec2& worldXZ, f32 radius, f32 jacobian, f32 threshold = 0.78f);
        void StepAdvectAndDecay(f32 dt, const vec2& driftVelocityXZ, f32 decayRate = 0.94f);

        [[nodiscard]] vec4 SampleAt(f32 worldX, f32 worldZ) const;
        [[nodiscard]] f32 GetMaxFoamCoverage() const noexcept;
        [[nodiscard]] bool HasFiniteState() const noexcept;
        [[nodiscard]] bool IsInitialized() const noexcept { return m_Resolution >= 4u && !m_Channels.empty(); }

    private:
        uint32 m_Resolution = 0u;
        vec2 m_WorldOriginXZ{ -32.0f, -32.0f };
        vec2 m_WorldExtentXZ{ 64.0f, 64.0f };
        std::vector<vec4> m_Channels;
        std::vector<vec4> m_Scratch;
    };

    // U0: RenderGraph 2.0 unified water pipeline scheduling descriptor & handles.
    struct UnifiedWaterGraphDesc
    {
        uint32 ViewportWidth = 1280u;
        uint32 ViewportHeight = 720u;
        RGTextureHandle OpaqueColor{};
        RGTextureHandle OpaqueDepth{};
        const OceanFFTSolver* OceanFFT = nullptr;
        const ShallowWater2DSolver* ShallowWater = nullptr;
        bool EnableOceanFFT = true;
        bool EnableShallowWater = true;
        bool EnableUnderwaterComposite = true;

        RenderGraph::ExecuteCallback OnOceanSpectrum{};
        RenderGraph::ExecuteCallback OnOceanIFFT{};
        RenderGraph::ExecuteCallback OnShallowWaterStep{};
        RenderGraph::ExecuteCallback OnFoamHistory{};
        RenderGraph::ExecuteCallback OnWaterPreTAARefractionCopy{};
        RenderGraph::ExecuteCallback OnWaterPreTAAVelocity{};
        RenderGraph::ExecuteCallback OnTemporalAA{};
        RenderGraph::ExecuteCallback OnWaterSurfaceComposite{};
        RenderGraph::ExecuteCallback OnUnderwaterComposite{};
    };

    struct UnifiedWaterGraphHandles
    {
        RGTextureHandle OceanDisplacement{};
        RGTextureHandle OceanNormalJacobian{};
        RGTextureHandle ShallowWaterField{};
        RGTextureHandle FoamHistory{};
        RGTextureHandle RefractionColor{};
        RGTextureHandle RefractionDepth{};
        RGTextureHandle WaterVelocity{};
        RGTextureHandle WaterReactiveMask{};
        RGTextureHandle TemporalAAColor{};
        RGTextureHandle WaterCompositeColor{};
        RGTextureHandle FinalColor{};

        uint32 OceanSpectrumPassIndex = UINT32_MAX;
        uint32 OceanIfftPassIndex = UINT32_MAX;
        uint32 ShallowWaterPassIndex = UINT32_MAX;
        uint32 FoamHistoryPassIndex = UINT32_MAX;
        uint32 WaterPreTAACopyPassIndex = UINT32_MAX;
        uint32 WaterPreTAAVelocityPassIndex = UINT32_MAX;
        uint32 TemporalAAPassIndex = UINT32_MAX;
        uint32 WaterSurfacePassIndex = UINT32_MAX;
        uint32 UnderwaterPassIndex = UINT32_MAX;
    };

    struct UnifiedWaterOrderReport
    {
        bool Valid = false;
        bool PreTAABeforeTAA = false;
        bool TAABeforeWaterComposite = false;
        bool WaterBeforeUnderwater = false;
        bool OceanFFTOnAsyncCompute = false;
        std::string Diagnostics;
    };

    // U4: Particle waterfall / droplet impact record coupled into U1 foam & U3 SWE.
    struct ParticleSplashContact
    {
        vec3 WorldPosition{ 0.0f };
        vec3 WorldVelocity{ 0.0f };
        f32 ParticleRadius = 0.08f;
        f32 MassScale = 1.0f;
    };

    struct WaterSplashEvent
    {
        vec3 WorldPosition{ 0.0f };
        vec3 SplashVelocity{ 0.0f };
        f32 ImpactSpeed = 0.0f;
        f32 Radius = 0.5f;
        f32 FoamIntensity = 0.0f;
        f32 RippleAmplitude = 0.0f;
    };

    // U0: Schedules pre-TAA water refraction copy & velocity/reactive mask -> TAA -> water/underwater composite
    // along with U2 AsyncCompute Ocean FFT and U3 2D SWE Compute passes.
    [[nodiscard]] ENGINE_API UnifiedWaterGraphHandles ScheduleUnifiedWaterPasses(
        RenderGraph& graph,
        const UnifiedWaterGraphDesc& desc);

    // U0: Validates compiled RenderGraph pass order & AsyncCompute queue assignment for U0/U2 invariants.
    [[nodiscard]] ENGINE_API UnifiedWaterOrderReport ValidateUnifiedWaterPassOrder(
        const RGDebugSnapshot& snapshot,
        const UnifiedWaterGraphHandles& handles);

    // U1: CPU optical & multi-channel foam functions matching unifiedWater.hlsli 1:1.
    [[nodiscard]] ENGINE_API vec3 EvaluateBeerLambertTransmittance(const vec3& absorption, f32 backscattering, f32 pathLength) noexcept;
    [[nodiscard]] ENGINE_API f32 EvaluateWaterFresnel(f32 nDotV, f32 f0 = 0.02f) noexcept;
    [[nodiscard]] ENGINE_API vec2 EvaluateSnellRefractionOffset(const vec3& normal, const vec3& viewDir, f32 depth, f32 refractionStrength) noexcept;
    [[nodiscard]] ENGINE_API vec4 EvaluateMultiChannelFoam(f32 jacobian, f32 verticalDepth, f32 historyCrestFold, f32 wakeFoam, f32 splashFoam, const UnifiedWaterParams& params) noexcept;
    [[nodiscard]] ENGINE_API vec3 EvaluateAnimatedCaustics(const vec3& bottomWorldPos, f32 bottomDepth, f32 time, const vec3& sunDir, const UnifiedWaterParams& params) noexcept;
    [[nodiscard]] ENGINE_API vec3 EvaluateWaveCrestSSS(f32 elevation, const vec3& normal, const vec3& viewDir, const vec3& sunDir, const vec3& sunColor, f32 sunIntensity, const UnifiedWaterParams& params) noexcept;

    // U4: Evaluates particle impacts against a unified water sample and injects coupled ripples (U3) & foam (U1).
    ENGINE_API uint32 CoupleParticleSplashToWater(
        std::span<const ParticleSplashContact> contacts,
        const RenderWaterSample& waterSample,
        ShallowWater2DSolver* shallowWaterSolver,
        WaterFoamHistoryState* foamHistory,
        std::vector<WaterSplashEvent>* outEvents = nullptr);
}
