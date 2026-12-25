#pragma once

#include "Engine_API.h"
#include "RenderGraph.h"
#include "Types.h"

#include <array>
#include <complex>
#include <cstdint>
#include <vector>

namespace Engine
{
    class RHI;
    class RHIPipeline;
    class RHITexture;

    struct OceanFFTConfig
    {
        uint32 GridResolution = 64u;       // Power of two in [16, 512]
        f32 PatchSizeMeters = 100.0f;      // Periodic tile size (m)
        f32 WindSpeed = 10.0f;             // U10 wind speed (m/s)
        vec2 WindDirection{ 0.8f, 0.6f };  // Horizontal wind direction (normalized internally)
        f32 Choppiness = 1.2f;             // Horizontal Gerstner/FFT choppiness factor
        f32 AmplitudeScale = 1.0f;         // Global wave amplitude multiplier
        f32 DepthMeters = 120.0f;          // Finite-depth dispersion water depth (m)
        f32 Gravity = 9.81f;               // Gravity acceleration (m/s^2)
        f32 FoamBias = 0.78f;              // Jacobian threshold below which crest foam appears
        uint32 RandomSeed = 1337u;         // Deterministic spectrum phase seed
    };

    // Matches oceanSpectrumCS.hlsl OceanSpectrumParams (32 bytes).
    struct OceanSpectrumParamsGPU
    {
        uint32 GridResolution = 64u;
        f32 PatchSizeMeters = 100.0f;
        f32 TimeSeconds = 0.0f;
        f32 Gravity = 9.81f;

        f32 Choppiness = 1.2f;
        f32 AmplitudeScale = 1.0f;
        f32 DepthMeters = 120.0f;
        f32 Pad0 = 0.0f;
    };
    static_assert(sizeof(OceanSpectrumParamsGPU) == 32, "OceanSpectrumParamsGPU must match oceanSpectrumCS.hlsl (32 bytes)");

    // Matches oceanFftCS.hlsl OceanFftParams (32 bytes).
    struct OceanFftParamsGPU
    {
        uint32 GridResolution = 64u;
        uint32 StageIndex = 0u;
        uint32 PassMode = 0u;
        f32 PatchSizeMeters = 100.0f;

        f32 Choppiness = 1.2f;
        f32 FoamBias = 0.78f;
        f32 InvGridArea = 1.0f / 4096.0f; // GPU resolve normalization scale (matches 1/sqrt(N) pre-scaled h0 upload)
        f32 Pad0 = 0.0f;
    };
    static_assert(sizeof(OceanFftParamsGPU) == 32, "OceanFftParamsGPU must match oceanFftCS.hlsl (32 bytes)");

    struct OceanFFTSample
    {
        vec3 Displacement{ 0.0f };
        vec3 Normal{ 0.0f, 1.0f, 0.0f };
        f32 Jacobian = 1.0f;
        f32 FoamMask = 0.0f;
    };

    struct OceanFFTStats
    {
        f64 TotalSpectralEnergy = 0.0;
        f32 MinHeight = 0.0f;
        f32 MaxHeight = 0.0f;
        f32 MinJacobian = 1.0f;
        f32 MaxJacobian = 1.0f;
        bool HasFiniteValues = true;
    };

    // U2: Async Compute FFT Ocean Spectrum Solver.
    // Supports deterministic CPU spectrum + 2D Radix-2 IFFT (for headless validation & WaterQuery coupling)
    // as well as GPU Compute dispatch (oceanSpectrumCS / oceanFftCS) scheduled via RenderGraph AsyncCompute.
    class ENGINE_API OceanFFTSolver
    {
    public:
        OceanFFTSolver() = default;
        ~OceanFFTSolver();

        OceanFFTSolver(const OceanFFTSolver&) = delete;
        OceanFFTSolver& operator=(const OceanFFTSolver&) = delete;

        void Initialize(const OceanFFTConfig& config = {}, bool runInitialCpuStep = true);
        void StepCPU(f32 timeSeconds);

        [[nodiscard]] OceanFFTSample SampleAt(f32 worldX, f32 worldZ) const;
        [[nodiscard]] OceanFFTStats ComputeStats() const;
        [[nodiscard]] f64 ComputeTotalSpectralEnergy() const;

        // Registers U2 AsyncCompute passes (OceanFFT_Spectrum -> OceanFFT_IFFT) on a RenderGraph.
        void RegisterRenderGraphPasses(
            RenderGraph& graph,
            RGTextureHandle& outDisplacement,
            RGTextureHandle& outNormalJacobian,
            RenderGraph::ExecuteCallback spectrumExecute = {},
            RenderGraph::ExecuteCallback fftExecute = {}) const;

        // Creates GPU resources and uploads initial spectrum h0 outside an active render pass (Submit stage).
        bool PrepareGpuResources(RHI* rhi);
        // Dispatches oceanSpectrumCS + Stockham oceanFftCS stages on GPU when an RHI is active.
        bool DispatchGPU(RHI* rhi, f32 timeSeconds);
        void Shutdown();

        [[nodiscard]] bool IsInitialized() const noexcept { return m_Resolution >= 16u && !m_H0.empty(); }
        [[nodiscard]] bool IsGpuReady() const noexcept
        {
            return IsInitialized() && m_InitialSpectrumUploaded && m_GpuAllocatedResolution == m_Resolution &&
                m_SpectrumPipeline != nullptr && m_FftPipeline != nullptr &&
                m_InitialSpectrumTex != nullptr && m_DisplacementTex != nullptr && m_NormalJacobianTex != nullptr;
        }
        [[nodiscard]] const OceanFFTConfig& GetConfig() const noexcept { return m_Config; }
        [[nodiscard]] uint32 GetResolution() const noexcept { return m_Resolution; }
        [[nodiscard]] f32 GetLastTime() const noexcept { return m_LastTime; }
        [[nodiscard]] RHITexture* GetDisplacementTexture() const noexcept { return m_DisplacementTex; }
        [[nodiscard]] RHITexture* GetNormalJacobianTexture() const noexcept { return m_NormalJacobianTex; }

        static uint32 SanitizePowerOfTwoResolution(uint32 resolution) noexcept;

    private:
        using ComplexF = std::complex<f32>;

        static void RunRadix2IFFT1D(std::vector<ComplexF>& data);
        static void RunRadix2IFFT2D(uint32 n, std::vector<ComplexF>& field);
        bool EnsureGpuResources(RHI* rhi);

        OceanFFTConfig m_Config{};
        uint32 m_Resolution = 0u;
        f32 m_LastTime = 0.0f;

        // Initial spectrum h0(k) and conj(h0(-k)) + dispersion angular frequency omega(k).
        std::vector<ComplexF> m_H0;
        std::vector<ComplexF> m_H0ConjNegK;
        std::vector<f32> m_Omega;

        // Spatial domain outputs updated by StepCPU.
        std::vector<vec4> m_DisplacementMap;   // (dx, dy, dz, foamMask)
        std::vector<vec4> m_NormalJacobianMap; // (nx, ny, nz, jacobian)

        // Scratch buffers for CPU 2D IFFT.
        std::vector<ComplexF> m_HeightField;
        std::vector<ComplexF> m_ChopXField;
        std::vector<ComplexF> m_ChopZField;

        // GPU Async Compute resources.
        RHITexture* m_InitialSpectrumTex = nullptr;
        std::array<RHITexture*, 2> m_PingPongA{};
        std::array<RHITexture*, 2> m_PingPongB{};
        RHITexture* m_DisplacementTex = nullptr;
        RHITexture* m_NormalJacobianTex = nullptr;
        RHIPipeline* m_SpectrumPipeline = nullptr;
        RHIPipeline* m_FftPipeline = nullptr;
        bool m_InitialSpectrumUploaded = false;
        uint32 m_GpuAllocatedResolution = 0u;
    };
}
