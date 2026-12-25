#pragma once

#include "Engine_API.h"
#include "Light.h"
#include "RenderGraph.h"
#include "Result.h"
#include "Types.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Engine
{
    class RHI;
    class RHIBuffer;
    class RHIPipeline;
    class RHITexture;

    // -------------------------------------------------------------------------
    // ReSTIR DI / GI Constants (1:1 with restirCommon.hlsli)
    // -------------------------------------------------------------------------
    inline constexpr uint32 RESTIR_INVALID_LIGHT_INDEX = 0xFFFFFFFFu;
    inline constexpr uint32 RESTIR_MAX_INITIAL_CANDIDATES = 64u;
    inline constexpr uint32 RESTIR_MAX_SPATIAL_NEIGHBORS = 8u;
    inline constexpr uint32 RESTIR_MAX_TEMPORAL_HISTORY = 64u;
    inline constexpr uint32 RESTIR_DEFAULT_TEMPORAL_HISTORY = 20u;
    inline constexpr f32 RESTIR_DEFAULT_WEIGHT_CLAMP = 64.0f;
    inline constexpr f32 RESTIR_PI = 3.14159265359f;

    inline constexpr uint32 RESTIR_BIAS_MODE_BASIC = 0u;
    inline constexpr uint32 RESTIR_BIAS_MODE_TALBOT = 1u;
    inline constexpr uint32 RESTIR_BIAS_MODE_PAIRWISE = 2u;

    inline constexpr uint32 RESTIR_FLAG_VALID = (1u << 0u);
    inline constexpr uint32 RESTIR_FLAG_VISIBILITY_TESTED = (1u << 1u);
    inline constexpr uint32 RESTIR_FLAG_DISOCCLUDED = (1u << 2u);
    inline constexpr uint32 RESTIR_FLAG_PROBE_FALLBACK = (1u << 3u);

    enum class EReSTIRBiasCorrectionMode : uint32
    {
        Basic = RESTIR_BIAS_MODE_BASIC,
        TalbotMIS = RESTIR_BIAS_MODE_TALBOT,
        PairwiseMIS = RESTIR_BIAS_MODE_PAIRWISE
    };

    // -------------------------------------------------------------------------
    // Shared GPU/CPU Contract Structs (1:1 with restirCommon.hlsli)
    // -------------------------------------------------------------------------
    struct alignas(16) ReSTIRDIReservoir
    {
        uint32 SelectedLightIndex = RESTIR_INVALID_LIGHT_INDEX; // offset 0
        f32 WeightSum = 0.0f;                                   // offset 4
        f32 TargetPdf = 0.0f;                                   // offset 8
        uint32 M = 0u;                                          // offset 12
        uint32 SampleSeed = 0u;                                 // offset 16
        uint32 Age = 0u;                                        // offset 20
        f32 FinalWeight = 0.0f;                                 // offset 24 (unbiased W)
        uint32 Flags = 0u;                                      // offset 28
    };
    static_assert(sizeof(ReSTIRDIReservoir) == 32, "ReSTIRDIReservoir must match restirCommon.hlsli (32B)");
    static_assert(offsetof(ReSTIRDIReservoir, SelectedLightIndex) == 0);
    static_assert(offsetof(ReSTIRDIReservoir, WeightSum) == 4);
    static_assert(offsetof(ReSTIRDIReservoir, TargetPdf) == 8);
    static_assert(offsetof(ReSTIRDIReservoir, M) == 12);
    static_assert(offsetof(ReSTIRDIReservoir, SampleSeed) == 16);
    static_assert(offsetof(ReSTIRDIReservoir, Age) == 20);
    static_assert(offsetof(ReSTIRDIReservoir, FinalWeight) == 24);
    static_assert(offsetof(ReSTIRDIReservoir, Flags) == 28);

    struct alignas(16) ReSTIRGIReservoir
    {
        vec3 SamplePosition{ 0.0f };            // offset 0
        f32 WeightSum = 0.0f;                   // offset 12
        vec3 SampleNormal{ 0.0f, 1.0f, 0.0f };  // offset 16
        f32 TargetPdf = 0.0f;                   // offset 28
        vec3 SampleRadiance{ 0.0f };            // offset 32
        uint32 M = 0u;                          // offset 44
        uint32 Age = 0u;                        // offset 48
        f32 FinalWeight = 0.0f;                 // offset 52 (unbiased W)
        uint32 SampleSeed = 0u;                 // offset 56
        uint32 Flags = 0u;                      // offset 60
    };
    static_assert(sizeof(ReSTIRGIReservoir) == 64, "ReSTIRGIReservoir must match restirCommon.hlsli (64B)");
    static_assert(offsetof(ReSTIRGIReservoir, SamplePosition) == 0);
    static_assert(offsetof(ReSTIRGIReservoir, WeightSum) == 12);
    static_assert(offsetof(ReSTIRGIReservoir, SampleNormal) == 16);
    static_assert(offsetof(ReSTIRGIReservoir, TargetPdf) == 28);
    static_assert(offsetof(ReSTIRGIReservoir, SampleRadiance) == 32);
    static_assert(offsetof(ReSTIRGIReservoir, M) == 44);
    static_assert(offsetof(ReSTIRGIReservoir, Age) == 48);
    static_assert(offsetof(ReSTIRGIReservoir, FinalWeight) == 52);
    static_assert(offsetof(ReSTIRGIReservoir, SampleSeed) == 56);
    static_assert(offsetof(ReSTIRGIReservoir, Flags) == 60);

    struct alignas(16) ReSTIRParams
    {
        mat4 InvViewProj{ 1.0f };                          // offset 0   (64B)
        mat4 PrevViewProj{ 1.0f };                         // offset 64  (64B)
        vec4 CameraPosAndNear{ 0.0f, 0.0f, 0.0f, 0.1f };   // offset 128 (16B): xyz = cameraPos, w = nearZ
        vec4 InvResolutionAndFar{ 1.0f / 1280.0f, 1.0f / 720.0f, 500.0f, 1.0f }; // offset 144 (16B): xy = invRes, z = farZ, w = giIntensity
        glm::uvec2 Resolution{ 1280u, 720u };              // offset 160 (8B)
        uint32 FrameIndex = 0u;                            // offset 168 (4B)
        uint32 InitialCandidateCount = 32u;                // offset 172 (4B)
        uint32 TemporalHistoryLimit = RESTIR_DEFAULT_TEMPORAL_HISTORY; // offset 176 (4B)
        uint32 SpatialNeighborCount = 4u;                  // offset 180 (4B)
        f32 SpatialRadius = 16.0f;                         // offset 184 (4B)
        f32 DepthRejectionThreshold = 0.10f;               // offset 188 (4B)
        f32 NormalRejectionCos = 0.90f;                    // offset 192 (4B)
        uint32 BiasCorrectionMode = RESTIR_BIAS_MODE_TALBOT; // offset 196 (4B)
        uint32 EnableDI = 1u;                              // offset 200 (4B)
        uint32 EnableGI = 1u;                              // offset 204 (4B)
        uint32 LightCount = 0u;                            // offset 208 (4B)
        uint32 MaxReservoirAge = 30u;                      // offset 212 (4B)
        f32 MaxWeightClamp = RESTIR_DEFAULT_WEIGHT_CLAMP;  // offset 216 (4B)
        f32 MotionRejectionThreshold = 0.25f;              // offset 220 (4B)
        vec4 ProbeGridOriginAndBlend{ 0.0f };              // offset 224 (16B): xyz = probe origin, w = probe GI blend [0..1]
        vec4 ProbeGridSpacingAndScale{ 1.0f };             // offset 240 (16B): xyz = probe spacing, w = GI bounce scale
    };
    static_assert(sizeof(ReSTIRParams) == 256, "ReSTIRParams must match restirCommon.hlsli (256B)");
    static_assert(offsetof(ReSTIRParams, InvViewProj) == 0);
    static_assert(offsetof(ReSTIRParams, PrevViewProj) == 64);
    static_assert(offsetof(ReSTIRParams, CameraPosAndNear) == 128);
    static_assert(offsetof(ReSTIRParams, InvResolutionAndFar) == 144);
    static_assert(offsetof(ReSTIRParams, Resolution) == 160);
    static_assert(offsetof(ReSTIRParams, FrameIndex) == 168);
    static_assert(offsetof(ReSTIRParams, InitialCandidateCount) == 172);
    static_assert(offsetof(ReSTIRParams, TemporalHistoryLimit) == 176);
    static_assert(offsetof(ReSTIRParams, SpatialNeighborCount) == 180);
    static_assert(offsetof(ReSTIRParams, SpatialRadius) == 184);
    static_assert(offsetof(ReSTIRParams, DepthRejectionThreshold) == 188);
    static_assert(offsetof(ReSTIRParams, NormalRejectionCos) == 192);
    static_assert(offsetof(ReSTIRParams, BiasCorrectionMode) == 196);
    static_assert(offsetof(ReSTIRParams, EnableDI) == 200);
    static_assert(offsetof(ReSTIRParams, EnableGI) == 204);
    static_assert(offsetof(ReSTIRParams, LightCount) == 208);
    static_assert(offsetof(ReSTIRParams, MaxReservoirAge) == 212);
    static_assert(offsetof(ReSTIRParams, MaxWeightClamp) == 216);
    static_assert(offsetof(ReSTIRParams, MotionRejectionThreshold) == 220);
    static_assert(offsetof(ReSTIRParams, ProbeGridOriginAndBlend) == 224);
    static_assert(offsetof(ReSTIRParams, ProbeGridSpacingAndScale) == 240);

    // -------------------------------------------------------------------------
    // CPU Reference Surface & Temporal Validation Descriptors
    // -------------------------------------------------------------------------
    struct ReSTIRSurfacePoint
    {
        vec3 Position{ 0.0f };
        vec3 Normal{ 0.0f, 1.0f, 0.0f };
        vec3 Albedo{ 1.0f };
        vec3 ViewDir{ 0.0f, 0.0f, -1.0f };
        f32 LinearDepth = 1.0f;
        f32 Roughness = 0.5f;
        f32 Metallic = 0.0f;
        bool Valid = true;
    };

    struct ReSTIRTemporalQuery
    {
        vec2 CurrentUV{ 0.5f, 0.5f };
        vec2 MotionVector{ 0.0f, 0.0f }; // Screen-space UV delta: currUV - prevUV
        f32 CurrentLinearDepth = 1.0f;
        f32 PrevLinearDepth = 1.0f;
        vec3 CurrentNormal{ 0.0f, 1.0f, 0.0f };
        vec3 PrevNormal{ 0.0f, 1.0f, 0.0f };
        uint32 PrevReservoirM = 1u;
        uint32 PrevReservoirAge = 0u;
        glm::uvec2 Resolution{ 1280u, 720u };
    };

    struct ReSTIRConfig
    {
        uint32 InitialCandidateCount = 32u;
        uint32 TemporalHistoryLimit = RESTIR_DEFAULT_TEMPORAL_HISTORY;
        uint32 SpatialNeighborCount = 4u;
        f32 SpatialRadius = 16.0f;
        f32 DepthRejectionThreshold = 0.10f;
        f32 NormalRejectionCos = 0.90f;
        f32 MotionRejectionThreshold = 0.25f;
        uint32 MaxReservoirAge = 30u;
        f32 MaxWeightClamp = RESTIR_DEFAULT_WEIGHT_CLAMP;
        f32 GIIntensity = 1.0f;
        f32 GIBounceScale = 1.0f;
        EReSTIRBiasCorrectionMode BiasCorrectionMode = EReSTIRBiasCorrectionMode::TalbotMIS;
        bool EnableDI = true;
        bool EnableGI = true;
    };

    struct ReSTIRFrameStats
    {
        uint32 FrameIndex = 0u;
        uint32 ActiveLightCount = 0u;
        uint32 TemporalAcceptedPixels = 0u;
        uint32 TemporalRejectedPixels = 0u;
        uint32 SanitizedReservoirs = 0u;
        f32 MaxObservedWeight = 0.0f;
    };

    // -------------------------------------------------------------------------
    // Deterministic PCG / Wang Hash RNG (1:1 with restirCommon.hlsli)
    // -------------------------------------------------------------------------
    [[nodiscard]] constexpr uint32 ReSTIRWangHash(uint32 seed) noexcept
    {
        seed = (seed ^ 61u) ^ (seed >> 16u);
        seed *= 9u;
        seed = seed ^ (seed >> 4u);
        seed *= 0x27D4EB2Du;
        seed = seed ^ (seed >> 15u);
        return seed;
    }

    [[nodiscard]] constexpr uint32 ReSTIRInitRng(uint32 pixelX, uint32 pixelY, uint32 frameIndex, uint32 passSalt = 0u) noexcept
    {
        uint32 state = pixelX * 1973u + pixelY * 9277u + frameIndex * 26699u + passSalt * 104729u + 1u;
        return ReSTIRWangHash(state);
    }

    [[nodiscard]] constexpr uint32 ReSTIRPcgNext(uint32& state) noexcept
    {
        state = state * 747796405u + 2891336453u;
        const uint32 word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
        return (word >> 22u) ^ word;
    }

    [[nodiscard]] inline f32 ReSTIRNextRand(uint32& state) noexcept
    {
        const uint32 bits = ReSTIRPcgNext(state);
        return static_cast<f32>(bits >> 8u) * (1.0f / 16777216.0f); // [0, 1)
    }

    // -------------------------------------------------------------------------
    // CPU Reference & Validation Helpers (DI + GI)
    // -------------------------------------------------------------------------
    [[nodiscard]] ENGINE_API f32 ReSTIRLuminance(const vec3& rgb) noexcept;

    [[nodiscard]] ENGINE_API vec3 EvaluateDIRadiance(
        const GPULight& light,
        const ReSTIRSurfacePoint& surface) noexcept;

    [[nodiscard]] ENGINE_API f32 EvaluateDITargetPdf(
        const GPULight& light,
        const ReSTIRSurfacePoint& surface) noexcept;

    [[nodiscard]] ENGINE_API f32 EvaluateGITargetPdf(
        const vec3& samplePosition,
        const vec3& sampleRadiance,
        const ReSTIRSurfacePoint& surface) noexcept;

    [[nodiscard]] ENGINE_API f32 ComputeReSTIRGIJacobian(
        const vec3& receiverPos,
        const vec3& neighborPos,
        const vec3& samplePos,
        const vec3& sampleNormal) noexcept;

    // Guards against NaN/Inf/negative weights, clamps M to temporalHistoryLimit and FinalWeight to maxWeightClamp.
    // Returns true if the reservoir was already clean, false if sanitization repaired invalid/corrupted state.
    ENGINE_API bool SanitizeReservoir(
        ReSTIRDIReservoir& reservoir,
        uint32 temporalHistoryLimit = RESTIR_MAX_TEMPORAL_HISTORY,
        f32 maxWeightClamp = RESTIR_DEFAULT_WEIGHT_CLAMP) noexcept;

    ENGINE_API bool SanitizeReservoir(
        ReSTIRGIReservoir& reservoir,
        uint32 temporalHistoryLimit = RESTIR_MAX_TEMPORAL_HISTORY,
        f32 maxWeightClamp = RESTIR_DEFAULT_WEIGHT_CLAMP) noexcept;

    // Weighted Reservoir Sampling (WRS) streaming update for DI and GI reservoirs.
    ENGINE_API bool UpdateReservoir(
        ReSTIRDIReservoir& reservoir,
        uint32 lightIndex,
        f32 targetPdf,
        f32 weight,
        uint32 sampleSeed,
        uint32& rngState,
        uint32 candidateM = 1u) noexcept;

    ENGINE_API bool UpdateReservoir(
        ReSTIRGIReservoir& reservoir,
        const vec3& samplePosition,
        const vec3& sampleNormal,
        const vec3& sampleRadiance,
        f32 targetPdf,
        f32 weight,
        uint32 sampleSeed,
        uint32& rngState,
        uint32 candidateM = 1u) noexcept;

    ENGINE_API void FinalizeReservoir(
        ReSTIRDIReservoir& reservoir,
        bool misWeighted,
        uint32 temporalHistoryLimit = RESTIR_DEFAULT_TEMPORAL_HISTORY,
        f32 maxWeightClamp = RESTIR_DEFAULT_WEIGHT_CLAMP) noexcept;

    ENGINE_API void FinalizeReservoir(
        ReSTIRGIReservoir& reservoir,
        bool misWeighted,
        uint32 temporalHistoryLimit = RESTIR_DEFAULT_TEMPORAL_HISTORY,
        f32 maxWeightClamp = RESTIR_DEFAULT_WEIGHT_CLAMP) noexcept;

    // Combines reservoirs using Basic (1/M), Talbot MIS, or Pairwise MIS (unbiased, prevents boiling/energy explosion).
    // inputs[0] is treated as the canonical pixel reservoir when available.
    [[nodiscard]] ENGINE_API ReSTIRDIReservoir CombineReservoirs(
        std::span<const ReSTIRDIReservoir> inputs,
        std::span<const ReSTIRSurfacePoint> inputSurfaces,
        const ReSTIRSurfacePoint& canonicalSurface,
        std::span<const GPULight> lights,
        EReSTIRBiasCorrectionMode biasMode,
        uint32 temporalHistoryLimit,
        f32 maxWeightClamp,
        uint32& rngState) noexcept;

    [[nodiscard]] ENGINE_API ReSTIRGIReservoir CombineReservoirs(
        std::span<const ReSTIRGIReservoir> inputs,
        std::span<const ReSTIRSurfacePoint> inputSurfaces,
        const ReSTIRSurfacePoint& canonicalSurface,
        EReSTIRBiasCorrectionMode biasMode,
        uint32 temporalHistoryLimit,
        f32 maxWeightClamp,
        uint32& rngState) noexcept;

    // Motion-vector reprojection + depth/normal/age disocclusion rejection.
    [[nodiscard]] ENGINE_API bool IsTemporalNeighborValid(
        const ReSTIRTemporalQuery& query,
        const ReSTIRParams& params,
        vec2* outPrevUV = nullptr,
        glm::ivec2* outPrevPixel = nullptr) noexcept;

    // -------------------------------------------------------------------------
    // ReSTIRManager
    struct ReSTIRGpuInputs
    {
        RHITexture* DepthTex = nullptr;
        RHITexture* NormalTex = nullptr;
        RHITexture* AlbedoTex = nullptr;
        RHITexture* MotionVectorsTex = nullptr;
        RHITexture* PrevSceneColorTex = nullptr;
        RHITexture* ProbeIrradianceTex = nullptr;
        uint32 Width = 0u;
        uint32 Height = 0u;
        mat4 InvViewProj{ 1.0f };
        mat4 PrevViewProj{ 1.0f };
        mat4 PrevInvViewProj{ 1.0f };
        vec3 CameraPos{ 0.0f };
        vec3 PrevCameraPos{ 0.0f };
        uint32 LightCount = 0u;
        f32 NearZ = 0.1f;
        f32 FarZ = 500.0f;
        vec3 ProbeGridOrigin{ 0.0f };
        f32 ProbeGridBlend = 0.0f;
        vec3 ProbeGridSpacing{ 1.0f };
    };

    struct ReSTIRGpuOutputs
    {
        RHITexture* DirectLightingTex = nullptr;
        RHITexture* IndirectLightingTex = nullptr;
        uint32 DirectBindlessIndex = 0xFFFFFFFFu;
        uint32 IndirectBindlessIndex = 0xFFFFFFFFu;
    };

    // Coordinates ReSTIR DI & ReSTIR GI configuration, GPU parameter export,
    // optional RHI compute pipelines, CPU reference resampling, and CVar toggle.
    // -------------------------------------------------------------------------
    class ENGINE_API ReSTIRManager final
    {
    public:
        ReSTIRManager() = default;
        ~ReSTIRManager();

        ReSTIRManager(const ReSTIRManager&) = delete;
        ReSTIRManager& operator=(const ReSTIRManager&) = delete;

        // Global toggle synchronized with `r.ReSTIR.Enabled` CVar in ConsoleBindings.cpp.
        static void SetGlobalEnabled(bool enabled) noexcept;
        [[nodiscard]] static bool IsGlobalEnabled() noexcept;

        EResult Initialize(const ReSTIRConfig& config = {}, RHI* rhi = nullptr);
        void Free();
        void ShutdownGPU();
        void ResetHistory() noexcept;

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Initialized; }
        [[nodiscard]] bool HasGpuResources() const noexcept
        {
            return m_DirectLightingTex != nullptr || m_IndirectLightingTex != nullptr ||
                m_PrevDepthTex != nullptr || m_DIReservoirBuffers[0] != nullptr || m_GIReservoirBuffers[0] != nullptr;
        }
        [[nodiscard]] bool CanUseGPU();
        bool DispatchGPU(RHI* rhi, const ReSTIRGpuInputs& inputs, ReSTIRGpuOutputs& outOutputs);

        void BeginFrame(uint32 frameIndex) noexcept;
        void SetConfig(const ReSTIRConfig& config) noexcept;
        [[nodiscard]] const ReSTIRConfig& GetConfig() const noexcept { return m_Config; }
        [[nodiscard]] const ReSTIRFrameStats& GetFrameStats() const noexcept { return m_Stats; }

        [[nodiscard]] ReSTIRParams BuildGPUParams(
            uint32 width,
            uint32 height,
            const mat4& invViewProj,
            const mat4& prevViewProj,
            const vec3& cameraWorldPos,
            uint32 lightCount,
            f32 nearZ = 0.1f,
            f32 farZ = 500.0f,
            const vec3& probeGridOrigin = vec3(0.0f),
            f32 probeGridBlend = 0.0f,
            const vec3& probeGridSpacing = vec3(1.0f)) const noexcept;

        // Deterministic CPU reference RIS + temporal/spatial resampling helpers.
        [[nodiscard]] ReSTIRDIReservoir SampleInitialDIReservoirCPU(
            const ReSTIRSurfacePoint& surface,
            std::span<const GPULight> lights,
            uint32 pixelX,
            uint32 pixelY,
            uint32 frameIndex) const noexcept;

        [[nodiscard]] ReSTIRDIReservoir ResampleTemporalDIReservoirCPU(
            const ReSTIRDIReservoir& currentReservoir,
            const ReSTIRSurfacePoint& currentSurface,
            const ReSTIRDIReservoir& prevReservoir,
            const ReSTIRSurfacePoint& prevSurface,
            const ReSTIRTemporalQuery& temporalQuery,
            std::span<const GPULight> lights,
            uint32 pixelX,
            uint32 pixelY,
            uint32 frameIndex) noexcept;

        [[nodiscard]] ReSTIRDIReservoir ResampleSpatialDIReservoirCPU(
            std::span<const ReSTIRDIReservoir> neighborhoodReservoirs,
            std::span<const ReSTIRSurfacePoint> neighborhoodSurfaces,
            const ReSTIRSurfacePoint& canonicalSurface,
            std::span<const GPULight> lights,
            uint32 pixelX,
            uint32 pixelY,
            uint32 frameIndex) noexcept;

    private:
        EResult EnsureGPUPipelines();
        bool EnsureGpuResources(RHI* rhi, uint32 width, uint32 height, RHITexture* depthTex, RHITexture* normalTex);

        ReSTIRConfig m_Config{};
        ReSTIRFrameStats m_Stats{};
        bool m_Initialized = false;
        bool m_HistoryValid = false;
        uint32 m_FrameIndex = 0u;
        uint32 m_PingPongIndex = 0u;
        uint32 m_GpuWidth = 0u;
        uint32 m_GpuHeight = 0u;
        bool m_GpuAllocatedDI = false;
        bool m_GpuAllocatedGI = false;

        // Optional RHI compute pipelines (non-owning PipelineManager-cached pointers)
        RHI* m_RHI = nullptr;
        RHIPipeline* m_DiTemporalPipeline = nullptr;
        RHIPipeline* m_DiSpatialPipeline = nullptr;
        RHIPipeline* m_GiResamplePipeline = nullptr;
        RHIPipeline* m_CompositePipeline = nullptr;
        bool m_PipelineFailed = false;

        // GPU ping-pong reservoir buffers & outputs (lazily allocated when r.ReSTIR.Enabled == true)
        RHIBuffer* m_DIReservoirBuffers[2]{ nullptr, nullptr };
        RHIBuffer* m_DITemporalBuffer = nullptr;
        RHIBuffer* m_GIReservoirBuffers[2]{ nullptr, nullptr };
        RHITexture* m_DirectLightingTex = nullptr;
        RHITexture* m_IndirectLightingTex = nullptr;
        RHITexture* m_PrevDepthTex = nullptr;
        RHITexture* m_PrevNormalTex = nullptr;
    };

    // -------------------------------------------------------------------------
    // RenderGraph 2.0 Integration for ReSTIR DI & GI
    // -------------------------------------------------------------------------
    struct ReSTIRGraphDesc
    {
        uint32 ViewportWidth = 1280u;
        uint32 ViewportHeight = 720u;
        bool EnableDI = true;
        bool EnableGI = true;

        // External G-Buffer / history / lighting inputs; if invalid, transient placeholders are created.
        RGTextureHandle SceneDepth{};
        RGTextureHandle SceneNormal{};
        RGTextureHandle SceneAlbedo{};
        RGTextureHandle MotionVectors{};
        RGTextureHandle PrevSceneDepth{};
        RGTextureHandle PrevSceneNormal{};
        RGTextureHandle PrevSceneColor{};
        RGTextureHandle ProbeIrradianceAtlas{};
        RGBufferHandle LightBuffer{};
        RGBufferHandle PrevDIReservoirs{};
        RGBufferHandle PrevGIReservoirs{};

        RenderGraph::ExecuteCallback OnDITemporal{};
        RenderGraph::ExecuteCallback OnDISpatial{};
        RenderGraph::ExecuteCallback OnGIResample{};
        RenderGraph::ExecuteCallback OnComposite{};
    };

    struct ReSTIRGraphHandles
    {
        RGBufferHandle TemporalDIReservoirs{};
        RGBufferHandle SpatialDIReservoirs{};
        RGBufferHandle GIReservoirs{};

        RGTextureHandle DirectLightingOutput{};
        RGTextureHandle IndirectLightingOutput{};
        RGTextureHandle CompositedLightingOutput{};

        uint32 DITemporalPassIndex = UINT32_MAX;
        uint32 DISpatialPassIndex = UINT32_MAX;
        uint32 GIResamplePassIndex = UINT32_MAX;
        uint32 CompositePassIndex = UINT32_MAX;
    };

    struct ReSTIROrderReport
    {
        bool Valid = false;
        bool DITemporalBeforeDISpatial = false;
        bool DISpatialBeforeComposite = false;
        bool GIResampleBeforeComposite = false;
        bool DITemporalOnAsyncCompute = false;
        bool GIResampleOnAsyncCompute = false;
        std::string Diagnostics;
    };

    // Registers:
    //   1. ReSTIR_DI_InitialAndTemporal (Compute | PreferAsyncCompute)
    //   2. ReSTIR_DI_Spatial            (Compute)
    //   3. ReSTIR_GI_TemporalAndSpatial (Compute | PreferAsyncCompute)
    //   4. ReSTIR_Composite             (Compute)
    [[nodiscard]] ENGINE_API ReSTIRGraphHandles ScheduleReSTIRPasses(
        RenderGraph& graph,
        const ReSTIRGraphDesc& desc);

    [[nodiscard]] ENGINE_API ReSTIROrderReport ValidateReSTIRPassOrder(
        const RGDebugSnapshot& snapshot,
        const ReSTIRGraphHandles& handles);
}
