#include "OceanFFTSolver.h"

#include "Functions.h"
#include "Logger.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderTargetTypes.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Shader.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Engine
{
    namespace
    {
        constexpr f32 kTwoPi = 6.28318530717958647692f;
        constexpr f32 kPi = 3.14159265358979323846f;

        uint64 SplitMix64(uint64& state) noexcept
        {
            uint64 z = (state += 0x9e3779b97f4a7c15ull);
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            return z ^ (z >> 31);
        }

        f32 NextUniform01(uint64& state) noexcept
        {
            const uint32 bits = static_cast<uint32>(SplitMix64(state) >> 40);
            return (static_cast<f32>(bits) + 0.5f) / 16777216.0f;
        }

        vec2 NextGaussianPair(uint64& state) noexcept
        {
            const f32 u1 = (std::max)(NextUniform01(state), 1.0e-6f);
            const f32 u2 = NextUniform01(state);
            const f32 r = std::sqrt(-2.0f * std::log(u1));
            const f32 theta = kTwoPi * u2;
            return vec2(r * std::cos(theta), r * std::sin(theta));
        }

        // Phillips-JONSWAP hybrid directional ocean wave spectrum amplitude.
        f32 EvaluatePhillipsSpectrum(const vec2& kVec, const vec2& windDir, f32 windSpeed, f32 gravity, f32 patchSize) noexcept
        {
            const f32 kLenSq = glm::dot(kVec, kVec);
            if (kLenSq < 1.0e-8f)
                return 0.0f;

            const f32 kLen = std::sqrt(kLenSq);
            const f32 kLen4 = kLenSq * kLenSq;
            const f32 v = (std::max)(windSpeed, 0.5f);
            const f32 lMax = (v * v) / (std::max)(gravity, 0.1f);
            const f32 kDotW = glm::dot(kVec / kLen, windDir);
            const f32 dirFactor = (kDotW > 0.0f) ? (0.25f + 0.75f * kDotW * kDotW) : (0.12f * kDotW * kDotW);

            // High-frequency capillary suppression to keep grid sampling clean.
            const f32 smallWave = patchSize * 0.0015f;
            const f32 phillipsA = 0.0081f;
            const f32 ph = phillipsA * (std::exp(-1.0f / (kLenSq * lMax * lMax)) / kLen4) * dirFactor *
                std::exp(-kLenSq * smallWave * smallWave);
            return (std::isfinite(ph) && ph > 0.0f) ? ph : 0.0f;
        }

        Shader* LoadOceanComputeShader(const wchar_t* key, const wchar_t* file)
        {
            auto& resources = ResourceManager::Get();
            auto handle = resources.GetResourceHandle<Shader>(key);
            if (!handle.Get())
            {
                const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
                ShaderDesc desc{};
                desc.Key = key;
                PopulateShaderDescBinaryPaths(desc, PlatformPath::GetEngineResourceRoot() / "Shader" / "bin", file, rhiType);
                desc.shaderType = EShaderType::Compute;
                handle = resources.LoadResource<Shader>(&desc);
            }
            Shader* shader = handle.Get();
            return (shader && shader->GetRHIShader()) ? shader : nullptr;
        }
    }

    OceanFFTSolver::~OceanFFTSolver()
    {
        Shutdown();
    }

    uint32 OceanFFTSolver::SanitizePowerOfTwoResolution(uint32 resolution) noexcept
    {
        const uint32 clamped = std::clamp(resolution, 16u, 512u);
        uint32 pot = 16u;
        while ((pot << 1u) <= clamped)
            pot <<= 1u;
        return pot;
    }

    void OceanFFTSolver::Initialize(const OceanFFTConfig& config, bool runInitialCpuStep)
    {
        m_Config = config;
        m_Resolution = SanitizePowerOfTwoResolution(config.GridResolution);
        m_Config.GridResolution = m_Resolution;
        m_Config.PatchSizeMeters = (std::isfinite(config.PatchSizeMeters) && config.PatchSizeMeters >= 4.0f)
            ? std::clamp(config.PatchSizeMeters, 4.0f, 4096.0f) : 100.0f;
        m_Config.WindSpeed = (std::isfinite(config.WindSpeed) && config.WindSpeed >= 0.0f)
            ? std::clamp(config.WindSpeed, 0.0f, 60.0f) : 10.0f;
        const f32 windLen = glm::length(config.WindDirection);
        m_Config.WindDirection = (std::isfinite(windLen) && windLen > 1.0e-4f)
            ? (config.WindDirection / windLen) : vec2(0.8f, 0.6f);
        m_Config.Choppiness = std::isfinite(config.Choppiness) ? std::clamp(config.Choppiness, 0.0f, 2.5f) : 1.2f;
        m_Config.AmplitudeScale = std::isfinite(config.AmplitudeScale) ? std::clamp(config.AmplitudeScale, 0.0f, 5.0f) : 1.0f;
        m_Config.DepthMeters = std::isfinite(config.DepthMeters) ? std::clamp(config.DepthMeters, 1.0f, 2000.0f) : 120.0f;
        m_Config.Gravity = (std::isfinite(config.Gravity) && config.Gravity > 0.1f) ? config.Gravity : 9.81f;
        m_Config.FoamBias = std::isfinite(config.FoamBias) ? std::clamp(config.FoamBias, 0.1f, 1.5f) : 0.78f;

        const std::size_t count = static_cast<std::size_t>(m_Resolution) * m_Resolution;
        m_H0.assign(count, ComplexF(0.0f, 0.0f));
        m_H0ConjNegK.assign(count, ComplexF(0.0f, 0.0f));
        m_Omega.assign(count, 0.0f);
        m_DisplacementMap.assign(count, vec4(0.0f));
        m_NormalJacobianMap.assign(count, vec4(0.0f, 1.0f, 0.0f, 1.0f));
        m_HeightField.assign(count, ComplexF(0.0f, 0.0f));
        m_ChopXField.assign(count, ComplexF(0.0f, 0.0f));
        m_ChopZField.assign(count, ComplexF(0.0f, 0.0f));

        const f32 dk = kTwoPi / m_Config.PatchSizeMeters;
        const f32 invSqrt2 = 0.7071067811865475f;
        const int32 halfN = static_cast<int32>(m_Resolution / 2u);
        uint64 rngState = static_cast<uint64>(m_Config.RandomSeed) * 6364136223846793005ull + 1442695040888963407ull;

        for (uint32 y = 0; y < m_Resolution; ++y)
        {
            const int32 nz = static_cast<int32>(y) - halfN;
            for (uint32 x = 0; x < m_Resolution; ++x)
            {
                const int32 nx = static_cast<int32>(x) - halfN;
                const std::size_t idx = static_cast<std::size_t>(y) * m_Resolution + x;
                const vec2 kVec(static_cast<f32>(nx) * dk, static_cast<f32>(nz) * dk);
                const f32 kLen = glm::length(kVec);
                if (kLen < 1.0e-5f)
                {
                    m_H0[idx] = ComplexF(0.0f, 0.0f);
                    m_Omega[idx] = 0.0f;
                    continue;
                }

                const f32 ph = EvaluatePhillipsSpectrum(kVec, m_Config.WindDirection, m_Config.WindSpeed, m_Config.Gravity, m_Config.PatchSizeMeters);
                const f32 amp = invSqrt2 * std::sqrt(ph * dk * dk) * static_cast<f32>(m_Resolution);
                const vec2 xi = NextGaussianPair(rngState);
                m_H0[idx] = ComplexF(xi.x * amp, xi.y * amp);

                const f32 kd = std::clamp(kLen * m_Config.DepthMeters, 0.001f, 20.0f);
                m_Omega[idx] = std::sqrt(m_Config.Gravity * kLen * std::tanh(kd));
            }
        }

        // Populate Hermitian conjugate partner h0*(-k) so spatial inverse FFT is real-valued.
        for (uint32 y = 0; y < m_Resolution; ++y)
        {
            const uint32 negY = (m_Resolution - y) & (m_Resolution - 1u);
            for (uint32 x = 0; x < m_Resolution; ++x)
            {
                const uint32 negX = (m_Resolution - x) & (m_Resolution - 1u);
                const std::size_t idx = static_cast<std::size_t>(y) * m_Resolution + x;
                const std::size_t negIdx = static_cast<std::size_t>(negY) * m_Resolution + negX;
                m_H0ConjNegK[idx] = std::conj(m_H0[negIdx]);
            }
        }

        m_InitialSpectrumUploaded = false;
        m_LastTime = 0.0f;
        if (runInitialCpuStep)
            StepCPU(0.0f);
    }

    void OceanFFTSolver::RunRadix2IFFT1D(std::vector<ComplexF>& data)
    {
        const std::size_t n = data.size();
        if (n <= 1u)
            return;

        // Bit-reversal permutation
        for (std::size_t i = 1u, j = 0u; i < n; ++i)
        {
            std::size_t bit = n >> 1u;
            for (; j & bit; bit >>= 1u)
                j ^= bit;
            j ^= bit;
            if (i < j)
                std::swap(data[i], data[j]);
        }

        // Iterative Cooley-Tukey inverse FFT (+2pi twiddle)
        for (std::size_t len = 2u; len <= n; len <<= 1u)
        {
            const f32 angle = kTwoPi / static_cast<f32>(len);
            const ComplexF wLen(std::cos(angle), std::sin(angle));
            const std::size_t halfLen = len >> 1u;
            for (std::size_t i = 0u; i < n; i += len)
            {
                ComplexF w(1.0f, 0.0f);
                for (std::size_t j = 0u; j < halfLen; ++j)
                {
                    const ComplexF u = data[i + j];
                    const ComplexF v = data[i + j + halfLen] * w;
                    data[i + j] = u + v;
                    data[i + j + halfLen] = u - v;
                    w *= wLen;
                }
            }
        }
    }

    void OceanFFTSolver::RunRadix2IFFT2D(uint32 n, std::vector<ComplexF>& field)
    {
        std::vector<ComplexF> line(n);
        for (uint32 y = 0; y < n; ++y)
        {
            const std::size_t row = static_cast<std::size_t>(y) * n;
            for (uint32 x = 0; x < n; ++x)
                line[x] = field[row + x];
            RunRadix2IFFT1D(line);
            for (uint32 x = 0; x < n; ++x)
                field[row + x] = line[x];
        }

        for (uint32 x = 0; x < n; ++x)
        {
            for (uint32 y = 0; y < n; ++y)
                line[y] = field[static_cast<std::size_t>(y) * n + x];
            RunRadix2IFFT1D(line);
            for (uint32 y = 0; y < n; ++y)
                field[static_cast<std::size_t>(y) * n + x] = line[y];
        }
    }

    void OceanFFTSolver::StepCPU(f32 timeSeconds)
    {
        if (!IsInitialized())
            Initialize({});

        const f32 safeTime = std::isfinite(timeSeconds) ? timeSeconds : 0.0f;
        m_LastTime = safeTime;

        const uint32 n = m_Resolution;
        const int32 halfN = static_cast<int32>(n / 2u);
        const f32 dk = kTwoPi / m_Config.PatchSizeMeters;

        for (uint32 y = 0; y < n; ++y)
        {
            const int32 nz = static_cast<int32>(y) - halfN;
            for (uint32 x = 0; x < n; ++x)
            {
                const int32 nx = static_cast<int32>(x) - halfN;
                const std::size_t idx = static_cast<std::size_t>(y) * n + x;
                const vec2 kVec(static_cast<f32>(nx) * dk, static_cast<f32>(nz) * dk);
                const f32 kLen = glm::length(kVec);
                if (kLen < 1.0e-5f)
                {
                    m_HeightField[idx] = ComplexF(0.0f, 0.0f);
                    m_ChopXField[idx] = ComplexF(0.0f, 0.0f);
                    m_ChopZField[idx] = ComplexF(0.0f, 0.0f);
                    continue;
                }

                const f32 phase = m_Omega[idx] * safeTime;
                const ComplexF expPos(std::cos(phase), std::sin(phase));
                const ComplexF expNeg(std::cos(phase), -std::sin(phase));
                const ComplexF ht = (m_H0[idx] * expPos + m_H0ConjNegK[idx] * expNeg) * m_Config.AmplitudeScale;

                m_HeightField[idx] = ht;
                const vec2 kDir = kVec / kLen;
                // -i * kDir * ht = (ht.imag * kDir, -ht.real * kDir)
                m_ChopXField[idx] = ComplexF(ht.imag() * kDir.x, -ht.real() * kDir.x) * m_Config.Choppiness;
                m_ChopZField[idx] = ComplexF(ht.imag() * kDir.y, -ht.real() * kDir.y) * m_Config.Choppiness;
            }
        }

        RunRadix2IFFT2D(n, m_HeightField);
        RunRadix2IFFT2D(n, m_ChopXField);
        RunRadix2IFFT2D(n, m_ChopZField);

        // h0는 N 배율로 저장되므로 0.5/N 정규화를 써야 격자 해상도(N)와 무관하게 파고가 물리적으로 일정하다.
        const f32 invNorm = 0.5f / static_cast<f32>(n);
        const f32 dxMeters = (std::max)(m_Config.PatchSizeMeters / static_cast<f32>(n), 1.0e-3f);
        const f32 invTwoDx = 0.5f / dxMeters;

        const auto heightAt = [&](uint32 x, uint32 y) -> f32
        {
            const f32 sign = (((x + y) & 1u) != 0u) ? -1.0f : 1.0f;
            const f32 v = m_HeightField[static_cast<std::size_t>(y) * n + x].real() * sign * invNorm;
            return std::isfinite(v) ? v : 0.0f;
        };
        const auto chopXAt = [&](uint32 x, uint32 y) -> f32
        {
            const f32 sign = (((x + y) & 1u) != 0u) ? -1.0f : 1.0f;
            const f32 v = m_ChopXField[static_cast<std::size_t>(y) * n + x].real() * sign * invNorm;
            return std::isfinite(v) ? v : 0.0f;
        };
        const auto chopZAt = [&](uint32 x, uint32 y) -> f32
        {
            const f32 sign = (((x + y) & 1u) != 0u) ? -1.0f : 1.0f;
            const f32 v = m_ChopZField[static_cast<std::size_t>(y) * n + x].real() * sign * invNorm;
            return std::isfinite(v) ? v : 0.0f;
        };

        for (uint32 y = 0; y < n; ++y)
        {
            const uint32 yD = (y + n - 1u) & (n - 1u);
            const uint32 yU = (y + 1u) & (n - 1u);
            for (uint32 x = 0; x < n; ++x)
            {
                const uint32 xL = (x + n - 1u) & (n - 1u);
                const uint32 xR = (x + 1u) & (n - 1u);
                const std::size_t idx = static_cast<std::size_t>(y) * n + x;

                const f32 hC = heightAt(x, y);
                const f32 dhdx = (heightAt(xR, y) - heightAt(xL, y)) * invTwoDx;
                const f32 dhdz = (heightAt(x, yU) - heightAt(x, yD)) * invTwoDx;
                vec3 normal(-dhdx, 1.0f, -dhdz);
                const f32 nLen = glm::length(normal);
                normal = (nLen > 1.0e-5f) ? (normal / nLen) : vec3(0.0f, 1.0f, 0.0f);

                const f32 dxC = chopXAt(x, y);
                const f32 dzC = chopZAt(x, y);
                const f32 dDxdx = (chopXAt(xR, y) - chopXAt(xL, y)) * invTwoDx;
                const f32 dDzdz = (chopZAt(x, yU) - chopZAt(x, yD)) * invTwoDx;
                const f32 dDxdz = (chopXAt(x, yU) - chopXAt(x, yD)) * invTwoDx;
                const f32 jacobian = (1.0f + dDxdx) * (1.0f + dDzdz) - dDxdz * dDxdz;
                const f32 foamMask = std::clamp((m_Config.FoamBias - jacobian) * 1.85f, 0.0f, 1.0f);

                m_DisplacementMap[idx] = vec4(dxC, hC, dzC, foamMask);
                m_NormalJacobianMap[idx] = vec4(normal, jacobian);
            }
        }
    }

    OceanFFTSample OceanFFTSolver::SampleAt(f32 worldX, f32 worldZ) const
    {
        OceanFFTSample out{};
        if (!IsInitialized() || !std::isfinite(worldX) || !std::isfinite(worldZ))
            return out;

        const f32 invPatch = 1.0f / (std::max)(m_Config.PatchSizeMeters, 1.0f);
        auto wrap01 = [](f32 v) -> f32
        {
            f32 f = v - std::floor(v);
            return (f < 0.0f) ? (f + 1.0f) : f;
        };

        const f32 u = wrap01(worldX * invPatch) * static_cast<f32>(m_Resolution);
        const f32 v = wrap01(worldZ * invPatch) * static_cast<f32>(m_Resolution);
        const uint32 mask = m_Resolution - 1u;
        const uint32 x0 = static_cast<uint32>(std::floor(u)) & mask;
        const uint32 y0 = static_cast<uint32>(std::floor(v)) & mask;
        const uint32 x1 = (x0 + 1u) & mask;
        const uint32 y1 = (y0 + 1u) & mask;
        const f32 tx = u - std::floor(u);
        const f32 tz = v - std::floor(v);

        const auto bilerp4 = [&](const std::vector<vec4>& tex) -> vec4
        {
            const vec4 c00 = tex[static_cast<std::size_t>(y0) * m_Resolution + x0];
            const vec4 c10 = tex[static_cast<std::size_t>(y0) * m_Resolution + x1];
            const vec4 c01 = tex[static_cast<std::size_t>(y1) * m_Resolution + x0];
            const vec4 c11 = tex[static_cast<std::size_t>(y1) * m_Resolution + x1];
            return glm::mix(glm::mix(c00, c10, tx), glm::mix(c01, c11, tx), tz);
        };

        const vec4 disp = bilerp4(m_DisplacementMap);
        const vec4 normJac = bilerp4(m_NormalJacobianMap);
        out.Displacement = vec3(disp.x, disp.y, disp.z);
        out.FoamMask = std::clamp(disp.w, 0.0f, 1.0f);
        const vec3 n(normJac.x, normJac.y, normJac.z);
        const f32 nLen = glm::length(n);
        out.Normal = (nLen > 1.0e-5f) ? (n / nLen) : vec3(0.0f, 1.0f, 0.0f);
        out.Jacobian = std::isfinite(normJac.w) ? normJac.w : 1.0f;
        return out;
    }

    f64 OceanFFTSolver::ComputeTotalSpectralEnergy() const
    {
        if (!IsInitialized())
            return 0.0;
        const f64 invAreaSq = 1.0 / (static_cast<f64>(m_Resolution) * static_cast<f64>(m_Resolution));
        f64 sum = 0.0;
        for (const auto& c : m_H0)
            sum += static_cast<f64>(c.real()) * c.real() + static_cast<f64>(c.imag()) * c.imag();
        return sum * invAreaSq;
    }

    OceanFFTStats OceanFFTSolver::ComputeStats() const
    {
        OceanFFTStats stats{};
        if (!IsInitialized())
            return stats;

        stats.TotalSpectralEnergy = ComputeTotalSpectralEnergy();
        stats.MinHeight = (std::numeric_limits<f32>::max)();
        stats.MaxHeight = -(std::numeric_limits<f32>::max)();
        stats.MinJacobian = (std::numeric_limits<f32>::max)();
        stats.MaxJacobian = -(std::numeric_limits<f32>::max)();
        stats.HasFiniteValues = true;

        for (std::size_t i = 0; i < m_DisplacementMap.size(); ++i)
        {
            const vec4& d = m_DisplacementMap[i];
            const vec4& nj = m_NormalJacobianMap[i];
            if (!std::isfinite(d.x) || !std::isfinite(d.y) || !std::isfinite(d.z) || !std::isfinite(d.w) ||
                !std::isfinite(nj.x) || !std::isfinite(nj.y) || !std::isfinite(nj.z) || !std::isfinite(nj.w))
            {
                stats.HasFiniteValues = false;
                continue;
            }
            stats.MinHeight = (std::min)(stats.MinHeight, d.y);
            stats.MaxHeight = (std::max)(stats.MaxHeight, d.y);
            stats.MinJacobian = (std::min)(stats.MinJacobian, nj.w);
            stats.MaxJacobian = (std::max)(stats.MaxJacobian, nj.w);
        }
        return stats;
    }

    void OceanFFTSolver::RegisterRenderGraphPasses(
        RenderGraph& graph,
        RGTextureHandle& outDisplacement,
        RGTextureHandle& outNormalJacobian,
        RenderGraph::ExecuteCallback spectrumExecute,
        RenderGraph::ExecuteCallback fftExecute) const
    {
        const uint32 res = m_Resolution >= 16u ? m_Resolution : SanitizePowerOfTwoResolution(m_Config.GridResolution);
        RGTextureHandle heightSpec = graph.CreateTexture("OceanFFT.HeightSpectrum", RGTextureDesc{ res, res, 3 });
        RGTextureHandle choppySpec = graph.CreateTexture("OceanFFT.ChoppySpectrum", RGTextureDesc{ res, res, 3 });
        outDisplacement = graph.CreateTexture("OceanFFT.Displacement", RGTextureDesc{ res, res, 3 });
        outNormalJacobian = graph.CreateTexture("OceanFFT.NormalJacobian", RGTextureDesc{ res, res, 3 });

        graph.AddPass("OceanFFT_Spectrum", ERGPassFlags::Compute | ERGPassFlags::AsyncCompute,
            [&](RGPassBuilder& b)
            {
                heightSpec = b.Write(heightSpec, ERGResourceState::UnorderedAccess);
                choppySpec = b.Write(choppySpec, ERGResourceState::UnorderedAccess);
            },
            std::move(spectrumExecute));

        graph.AddPass("OceanFFT_IFFT", ERGPassFlags::Compute | ERGPassFlags::AsyncCompute,
            [&](RGPassBuilder& b)
            {
                b.Read(heightSpec, ERGResourceState::ShaderResource);
                b.Read(choppySpec, ERGResourceState::ShaderResource);
                outDisplacement = b.Write(outDisplacement, ERGResourceState::UnorderedAccess);
                outNormalJacobian = b.Write(outNormalJacobian, ERGResourceState::UnorderedAccess);
            },
            std::move(fftExecute));
    }

    bool OceanFFTSolver::EnsureGpuResources(RHI* rhi)
    {
        if (!rhi || !IsInitialized())
            return false;

        if (!m_SpectrumPipeline)
        {
            if (Shader* cs = LoadOceanComputeShader(L"Resources/Shader/OceanSpectrumCS", L"oceanSpectrumCS.cso"))
            {
                RHIPipelineDesc desc{};
                desc.pipelineType = EPipelineType::Compute;
                desc.computeShader = cs->GetRHIShader();
                m_SpectrumPipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
            }
        }
        if (!m_FftPipeline)
        {
            if (Shader* cs = LoadOceanComputeShader(L"Resources/Shader/OceanFftCS", L"oceanFftCS.cso"))
            {
                RHIPipelineDesc desc{};
                desc.pipelineType = EPipelineType::Compute;
                desc.computeShader = cs->GetRHIShader();
                m_FftPipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
            }
        }
        if (!m_SpectrumPipeline || !m_FftPipeline)
            return false;

        if (m_GpuAllocatedResolution != m_Resolution)
        {
            Shutdown();
            RHITextureDesc desc{};
            desc.width = m_Resolution;
            desc.height = m_Resolution;
            desc.format = ETextureFormat::R16G16B16A16_FLOAT;
            desc.dimension = ETextureDimension::Texture2D;
            desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;

            RHITextureDesc h0Desc = desc;
            h0Desc.format = ETextureFormat::R32G32B32A32_FLOAT;
            h0Desc.usage = ETextureUsage::Sampler;

            m_InitialSpectrumTex = rhi->CreateTexture(h0Desc);
            m_PingPongA[0] = rhi->CreateTexture(desc);
            m_PingPongA[1] = rhi->CreateTexture(desc);
            m_PingPongB[0] = rhi->CreateTexture(desc);
            m_PingPongB[1] = rhi->CreateTexture(desc);
            m_DisplacementTex = rhi->CreateTexture(desc);
            m_NormalJacobianTex = rhi->CreateTexture(desc);
            if (!m_InitialSpectrumTex || !m_PingPongA[0] || !m_PingPongA[1] || !m_PingPongB[0] || !m_PingPongB[1] ||
                !m_DisplacementTex || !m_NormalJacobianTex)
            {
                Shutdown();
                return false;
            }
            m_GpuAllocatedResolution = m_Resolution;
            m_InitialSpectrumUploaded = false;
        }

        if (!m_InitialSpectrumUploaded)
        {
            // m_H0는 N 배율로 저장되므로 GPU 업로드 시 1/sqrt(N)만 먼저 스케일해 RGBA16F 버터플라이 중간값의
            // 오버플로와 서브노멀 손실을 동시에 방지한다(PassMode 2의 0.5/sqrt(N)와 곱해져 총 0.5/N 동일).
            const f32 gpuH0Scale = 1.0f / std::sqrt(static_cast<f32>(m_Resolution));
            std::vector<vec4> h0Data(m_H0.size());
            for (std::size_t i = 0; i < m_H0.size(); ++i)
            {
                h0Data[i] = vec4(m_H0[i].real(), m_H0[i].imag(), m_H0ConjNegK[i].real(), m_H0ConjNegK[i].imag()) * gpuH0Scale;
            }
            RHITextureDesc uploadDesc{};
            uploadDesc.width = m_Resolution;
            uploadDesc.height = m_Resolution;
            uploadDesc.format = ETextureFormat::R32G32B32A32_FLOAT;
            uploadDesc.dimension = ETextureDimension::Texture2D;
            uploadDesc.usage = ETextureUsage::Sampler;
            uploadDesc.data = h0Data.data();
            uploadDesc.dataSize = static_cast<uint32>(h0Data.size() * sizeof(vec4));
            if (IsFailure(rhi->UploadTextureData(m_InitialSpectrumTex, uploadDesc)))
                return false;
            m_InitialSpectrumUploaded = true;
        }
        return true;
    }

    bool OceanFFTSolver::PrepareGpuResources(RHI* rhi)
    {
        return EnsureGpuResources(rhi);
    }

    bool OceanFFTSolver::DispatchGPU(RHI* rhi, f32 timeSeconds)
    {
        if (!EnsureGpuResources(rhi))
            return false;

        const uint32 groups = (m_Resolution + 7u) / 8u;
        OceanSpectrumParamsGPU specParams{};
        specParams.GridResolution = m_Resolution;
        specParams.PatchSizeMeters = m_Config.PatchSizeMeters;
        specParams.TimeSeconds = std::isfinite(timeSeconds) ? timeSeconds : 0.0f;
        specParams.Gravity = m_Config.Gravity;
        specParams.Choppiness = m_Config.Choppiness;
        specParams.AmplitudeScale = m_Config.AmplitudeScale;
        specParams.DepthMeters = m_Config.DepthMeters;

        bool ok = IsSuccess(rhi->BindPipeline(m_SpectrumPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&specParams, sizeof(specParams), 2)) &&
            IsSuccess(rhi->BindTexture(m_InitialSpectrumTex, MAX_MATERIAL_TEXTURE_SLOTS + 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_PingPongA[0], 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_PingPongB[0], 1u)) &&
            IsSuccess(rhi->Dispatch(groups, groups, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_PingPongA[0])) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_PingPongB[0]));
        (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0u);
        (void)rhi->BindComputeStorageTexture(nullptr, 0u);
        (void)rhi->BindComputeStorageTexture(nullptr, 1u);
        if (!ok)
            return false;

        uint32 log2N = 0u;
        for (uint32 v = m_Resolution; v > 1u; v >>= 1u)
            ++log2N;

        uint32 srcIdx = 0u;
        OceanFftParamsGPU fftParams{};
        fftParams.GridResolution = m_Resolution;
        fftParams.PatchSizeMeters = m_Config.PatchSizeMeters;
        fftParams.Choppiness = m_Config.Choppiness;
        fftParams.FoamBias = m_Config.FoamBias;
        fftParams.InvGridArea = 0.5f / std::sqrt(static_cast<f32>(m_Resolution));

        for (uint32 passMode = 0u; passMode < 2u && ok; ++passMode)
        {
            fftParams.PassMode = passMode;
            for (uint32 stage = 0u; stage < log2N && ok; ++stage)
            {
                const uint32 dstIdx = srcIdx ^ 1u;
                fftParams.StageIndex = stage;
                ok = IsSuccess(rhi->BindPipeline(m_FftPipeline)) &&
                    IsSuccess(rhi->BindConstantBuffer(&fftParams, sizeof(fftParams), 2)) &&
                    IsSuccess(rhi->BindTexture(m_PingPongA[srcIdx], MAX_MATERIAL_TEXTURE_SLOTS + 0u)) &&
                    IsSuccess(rhi->BindTexture(m_PingPongB[srcIdx], MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(m_PingPongA[dstIdx], 0u)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(m_PingPongB[dstIdx], 1u)) &&
                    IsSuccess(rhi->Dispatch(groups, groups, 1u)) &&
                    IsSuccess(rhi->ResourceBarrierUAV(m_PingPongA[dstIdx])) &&
                    IsSuccess(rhi->ResourceBarrierUAV(m_PingPongB[dstIdx]));
                (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0u);
                (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
                (void)rhi->BindComputeStorageTexture(nullptr, 0u);
                (void)rhi->BindComputeStorageTexture(nullptr, 1u);
                srcIdx = dstIdx;
            }
        }

        if (ok)
        {
            fftParams.PassMode = 2u;
            fftParams.StageIndex = 0u;
            ok = IsSuccess(rhi->BindPipeline(m_FftPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&fftParams, sizeof(fftParams), 2)) &&
                IsSuccess(rhi->BindTexture(m_PingPongA[srcIdx], MAX_MATERIAL_TEXTURE_SLOTS + 0u)) &&
                IsSuccess(rhi->BindTexture(m_PingPongB[srcIdx], MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_DisplacementTex, 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_NormalJacobianTex, 1u)) &&
                IsSuccess(rhi->Dispatch(groups, groups, 1u)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_DisplacementTex)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_NormalJacobianTex));
            (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0u);
            (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
            (void)rhi->BindComputeStorageTexture(nullptr, 0u);
            (void)rhi->BindComputeStorageTexture(nullptr, 1u);
        }
        return ok;
    }

    void OceanFFTSolver::Shutdown()
    {
        Safe_Release(m_InitialSpectrumTex);
        for (auto*& tex : m_PingPongA)
            Safe_Release(tex);
        for (auto*& tex : m_PingPongB)
            Safe_Release(tex);
        Safe_Release(m_DisplacementTex);
        Safe_Release(m_NormalJacobianTex);
        m_InitialSpectrumUploaded = false;
        m_GpuAllocatedResolution = 0u;
    }
}
