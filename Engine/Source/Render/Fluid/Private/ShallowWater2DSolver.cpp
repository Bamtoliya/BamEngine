#include "ShallowWater2DSolver.h"

#include "Functions.h"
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

namespace Engine
{
    namespace
    {
        Shader* LoadSweComputeShader(const wchar_t* key, const wchar_t* file)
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

    ShallowWater2DSolver::~ShallowWater2DSolver()
    {
        Shutdown();
    }

    void ShallowWater2DSolver::Initialize(const ShallowWater2DConfig& config)
    {
        m_Config = config;
        m_Config.GridWidth = std::clamp(config.GridWidth, 8u, 512u);
        m_Config.GridHeight = std::clamp(config.GridHeight, 8u, 512u);
        m_Config.WorldOriginXZ = vec2(
            std::isfinite(config.WorldOriginXZ.x) ? config.WorldOriginXZ.x : -16.0f,
            std::isfinite(config.WorldOriginXZ.y) ? config.WorldOriginXZ.y : -16.0f);
        m_Config.WorldExtentXZ = vec2(
            (std::isfinite(config.WorldExtentXZ.x) && config.WorldExtentXZ.x >= 1.0f) ? config.WorldExtentXZ.x : 32.0f,
            (std::isfinite(config.WorldExtentXZ.y) && config.WorldExtentXZ.y >= 1.0f) ? config.WorldExtentXZ.y : 32.0f);
        m_Config.RestWaterHeight = std::isfinite(config.RestWaterHeight) ? config.RestWaterHeight : 0.0f;
        m_Config.BaseDepth = std::isfinite(config.BaseDepth) ? std::clamp(config.BaseDepth, 0.05f, 100.0f) : 1.5f;
        m_Config.WaveSpeed = std::isfinite(config.WaveSpeed) ? std::clamp(config.WaveSpeed, 0.1f, 30.0f) : 4.0f;
        m_Config.Damping = std::isfinite(config.Damping) ? std::clamp(config.Damping, 0.85f, 0.9995f) : 0.992f;
        m_Config.ObstacleReflectivity = std::isfinite(config.ObstacleReflectivity) ? std::clamp(config.ObstacleReflectivity, 0.0f, 1.0f) : 0.95f;
        m_Config.EdgeSpongeWidth = std::isfinite(config.EdgeSpongeWidth) ? std::clamp(config.EdgeSpongeWidth, 1.0f, 32.0f) : 4.0f;
        m_Config.MaxHeightClamp = std::isfinite(config.MaxHeightClamp) ? std::clamp(config.MaxHeightClamp, 0.25f, 20.0f) : 2.0f;

        m_CellSizeX = m_Config.WorldExtentXZ.x / static_cast<f32>(m_Config.GridWidth);
        m_CellSizeZ = m_Config.WorldExtentXZ.y / static_cast<f32>(m_Config.GridHeight);

        const std::size_t count = static_cast<std::size_t>(m_Config.GridWidth) * m_Config.GridHeight;
        m_HeightCurr.assign(count, 0.0f);
        m_HeightPrev.assign(count, 0.0f);
        m_HeightNext.assign(count, 0.0f);
        m_VelocityXZ.assign(count, vec2(0.0f));
        m_ObstacleMask.assign(count, 0u);
        m_PendingImpulses.clear();
        m_ObstacleDirty = true;
    }

    void ShallowWater2DSolver::ClearState()
    {
        std::fill(m_HeightCurr.begin(), m_HeightCurr.end(), 0.0f);
        std::fill(m_HeightPrev.begin(), m_HeightPrev.end(), 0.0f);
        std::fill(m_HeightNext.begin(), m_HeightNext.end(), 0.0f);
        std::fill(m_VelocityXZ.begin(), m_VelocityXZ.end(), vec2(0.0f));
        m_PendingImpulses.clear();
    }

    void ShallowWater2DSolver::ClearObstacles()
    {
        std::fill(m_ObstacleMask.begin(), m_ObstacleMask.end(), 0u);
        m_ObstacleDirty = true;
    }

    void ShallowWater2DSolver::SetObstacleCell(uint32 gx, uint32 gz, bool solid)
    {
        if (!IsInitialized() || gx >= m_Config.GridWidth || gz >= m_Config.GridHeight)
            return;
        const std::size_t idx = static_cast<std::size_t>(gz) * m_Config.GridWidth + gx;
        const uint8 value = solid ? 1u : 0u;
        if (m_ObstacleMask[idx] != value)
        {
            m_ObstacleMask[idx] = value;
            m_ObstacleDirty = true;
        }
        if (solid)
        {
            m_HeightCurr[idx] = 0.0f;
            m_HeightPrev[idx] = 0.0f;
            m_VelocityXZ[idx] = vec2(0.0f);
        }
    }

    bool ShallowWater2DSolver::WorldToGrid(f32 worldX, f32 worldZ, f32& outGx, f32& outGz) const noexcept
    {
        if (!IsInitialized() || !std::isfinite(worldX) || !std::isfinite(worldZ))
            return false;
        const f32 u = (worldX - m_Config.WorldOriginXZ.x) / m_Config.WorldExtentXZ.x;
        const f32 v = (worldZ - m_Config.WorldOriginXZ.y) / m_Config.WorldExtentXZ.y;
        if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
            return false;
        outGx = u * static_cast<f32>(m_Config.GridWidth) - 0.5f;
        outGz = v * static_cast<f32>(m_Config.GridHeight) - 0.5f;
        return true;
    }

    void ShallowWater2DSolver::SetObstacleCircle(const vec2& worldXZ, f32 radius, bool solid)
    {
        if (!IsInitialized() || !std::isfinite(worldXZ.x) || !std::isfinite(worldXZ.y) || !std::isfinite(radius) || radius <= 0.0f)
            return;
        const f32 rSq = radius * radius;
        for (uint32 z = 0; z < m_Config.GridHeight; ++z)
        {
            const f32 wz = m_Config.WorldOriginXZ.y + (static_cast<f32>(z) + 0.5f) * m_CellSizeZ;
            const f32 dz = wz - worldXZ.y;
            for (uint32 x = 0; x < m_Config.GridWidth; ++x)
            {
                const f32 wx = m_Config.WorldOriginXZ.x + (static_cast<f32>(x) + 0.5f) * m_CellSizeX;
                const f32 dx = wx - worldXZ.x;
                if (dx * dx + dz * dz <= rSq)
                {
                    const std::size_t idx = static_cast<std::size_t>(z) * m_Config.GridWidth + x;
                    m_ObstacleMask[idx] = solid ? 1u : 0u;
                    if (solid)
                    {
                        m_HeightCurr[idx] = 0.0f;
                        m_HeightPrev[idx] = 0.0f;
                        m_VelocityXZ[idx] = vec2(0.0f);
                    }
                }
            }
        }
        m_ObstacleDirty = true;
    }

    void ShallowWater2DSolver::SetObstacleBox(const vec2& minXZ, const vec2& maxXZ, bool solid)
    {
        if (!IsInitialized() || !std::isfinite(minXZ.x) || !std::isfinite(minXZ.y) ||
            !std::isfinite(maxXZ.x) || !std::isfinite(maxXZ.y))
            return;
        const vec2 lo((std::min)(minXZ.x, maxXZ.x), (std::min)(minXZ.y, maxXZ.y));
        const vec2 hi((std::max)(minXZ.x, maxXZ.x), (std::max)(minXZ.y, maxXZ.y));
        for (uint32 z = 0; z < m_Config.GridHeight; ++z)
        {
            const f32 wz = m_Config.WorldOriginXZ.y + (static_cast<f32>(z) + 0.5f) * m_CellSizeZ;
            if (wz < lo.y || wz > hi.y)
                continue;
            for (uint32 x = 0; x < m_Config.GridWidth; ++x)
            {
                const f32 wx = m_Config.WorldOriginXZ.x + (static_cast<f32>(x) + 0.5f) * m_CellSizeX;
                if (wx >= lo.x && wx <= hi.x)
                {
                    const std::size_t idx = static_cast<std::size_t>(z) * m_Config.GridWidth + x;
                    m_ObstacleMask[idx] = solid ? 1u : 0u;
                    if (solid)
                    {
                        m_HeightCurr[idx] = 0.0f;
                        m_HeightPrev[idx] = 0.0f;
                        m_VelocityXZ[idx] = vec2(0.0f);
                    }
                }
            }
        }
        m_ObstacleDirty = true;
    }

    void ShallowWater2DSolver::InjectRipple(const vec2& worldXZ, f32 radius, f32 heightDelta)
    {
        if (!IsInitialized() || !std::isfinite(worldXZ.x) || !std::isfinite(worldXZ.y) ||
            !std::isfinite(radius) || radius <= 0.0f || !std::isfinite(heightDelta))
            return;

        const f32 clampedDelta = std::clamp(heightDelta, -m_Config.MaxHeightClamp, m_Config.MaxHeightClamp);
        const f32 safeRadius = (std::max)(radius, 0.05f);
        if (m_PendingImpulses.size() < SWE2D_MAX_IMPULSES)
            m_PendingImpulses.push_back(vec4(worldXZ.x, worldXZ.y, safeRadius, clampedDelta));

        const f32 rSq = safeRadius * safeRadius;
        for (uint32 z = 0; z < m_Config.GridHeight; ++z)
        {
            const f32 wz = m_Config.WorldOriginXZ.y + (static_cast<f32>(z) + 0.5f) * m_CellSizeZ;
            const f32 dz = wz - worldXZ.y;
            if (dz * dz > rSq)
                continue;
            for (uint32 x = 0; x < m_Config.GridWidth; ++x)
            {
                const f32 wx = m_Config.WorldOriginXZ.x + (static_cast<f32>(x) + 0.5f) * m_CellSizeX;
                const f32 dx = wx - worldXZ.x;
                const f32 dSq = dx * dx + dz * dz;
                if (dSq >= rSq)
                    continue;
                const std::size_t idx = static_cast<std::size_t>(z) * m_Config.GridWidth + x;
                if (m_ObstacleMask[idx] != 0u)
                    continue;
                const f32 falloff = 1.0f - std::sqrt(dSq) / safeRadius;
                const f32 impulse = clampedDelta * falloff * falloff;
                m_HeightCurr[idx] = std::clamp(m_HeightCurr[idx] + impulse,
                    -m_Config.MaxHeightClamp, m_Config.MaxHeightClamp);
                m_HeightPrev[idx] = std::clamp(m_HeightPrev[idx] + impulse,
                    -m_Config.MaxHeightClamp, m_Config.MaxHeightClamp);
            }
        }
    }

    void ShallowWater2DSolver::InjectWake(const vec2& worldXZ, f32 radius, const vec2& velocityXZ, f32 strength)
    {
        if (!IsInitialized() || !std::isfinite(velocityXZ.x) || !std::isfinite(velocityXZ.y) || !std::isfinite(strength))
            return;
        const f32 speed = glm::length(velocityXZ);
        if (speed < 0.05f || radius <= 0.0f)
            return;
        const vec2 dir = velocityXZ / speed;
        const f32 amp = std::clamp(strength * (std::min)(speed, 8.0f) * 0.04f, -0.5f, 0.5f);
        // Bow crest ahead + stern trough behind along motion direction.
        InjectRipple(worldXZ + dir * (radius * 0.35f), radius * 0.75f, amp);
        InjectRipple(worldXZ - dir * (radius * 0.35f), radius * 0.75f, -amp * 0.85f);
    }

    void ShallowWater2DSolver::InjectSplashImpulse(const vec2& worldXZ, f32 radius, f32 impactSpeed, f32 strength)
    {
        if (!std::isfinite(impactSpeed) || !std::isfinite(strength))
            return;
        const f32 clampedSpeed = std::clamp(std::abs(impactSpeed), 0.0f, 25.0f);
        const f32 delta = -std::clamp(clampedSpeed * std::clamp(strength, 0.0f, 2.0f) * 0.05f, 0.0f, m_Config.MaxHeightClamp * 0.5f);
        if (std::abs(delta) > 1.0e-5f)
            InjectRipple(worldXZ, (std::max)(radius, 0.25f), delta);
    }

    void ShallowWater2DSolver::StepCPU(f32 dt)
    {
        if (!IsInitialized() || !std::isfinite(dt) || dt <= 0.0f)
            return;

        const uint32 w = m_Config.GridWidth;
        const uint32 h = m_Config.GridHeight;
        const f32 clampedDt = std::clamp(dt, 0.0f, 1.0f / 30.0f);
        const f32 minCell = (std::min)(m_CellSizeX, m_CellSizeZ);
        const f32 cflRaw = (m_Config.WaveSpeed * clampedDt / minCell) * (m_Config.WaveSpeed * clampedDt / minCell);
        // Strict Courant-Friedrichs-Lewy guard guarantees bounded energy and zero blowup.
        const f32 cfl = (std::min)(cflRaw, 0.22f);
        const f32 refl = m_Config.ObstacleReflectivity;
        const f32 damping = m_Config.Damping;
        const f32 spongeWidth = (std::max)(m_Config.EdgeSpongeWidth, 1.0f);

        const auto sampleReflective = [&](int32 gx, int32 gz, f32 centerEta) -> f32
        {
            const uint32 cx = static_cast<uint32>(std::clamp(gx, 0, static_cast<int32>(w) - 1));
            const uint32 cz = static_cast<uint32>(std::clamp(gz, 0, static_cast<int32>(h) - 1));
            const std::size_t nIdx = static_cast<std::size_t>(cz) * w + cx;
            if (m_ObstacleMask[nIdx] != 0u)
                return centerEta * refl;
            return m_HeightCurr[nIdx];
        };

        for (uint32 z = 0; z < h; ++z)
        {
            for (uint32 x = 0; x < w; ++x)
            {
                const std::size_t idx = static_cast<std::size_t>(z) * w + x;
                if (m_ObstacleMask[idx] != 0u)
                {
                    m_HeightNext[idx] = 0.0f;
                    m_VelocityXZ[idx] = vec2(0.0f);
                    continue;
                }

                const f32 etaCurr = m_HeightCurr[idx];
                const f32 etaPrev = m_HeightPrev[idx];
                const f32 hL = sampleReflective(static_cast<int32>(x) - 1, static_cast<int32>(z), etaCurr);
                const f32 hR = sampleReflective(static_cast<int32>(x) + 1, static_cast<int32>(z), etaCurr);
                const f32 hD = sampleReflective(static_cast<int32>(x), static_cast<int32>(z) - 1, etaCurr);
                const f32 hU = sampleReflective(static_cast<int32>(x), static_cast<int32>(z) + 1, etaCurr);

                const f32 laplacian = (hL + hR + hD + hU - 4.0f * etaCurr);
                f32 etaNext = (2.0f * etaCurr - etaPrev + cfl * laplacian) * damping;

                const f32 edgeDist = static_cast<f32>((std::min)(
                    (std::min)(x, w - 1u - x),
                    (std::min)(z, h - 1u - z)));
                const f32 tEdge = std::clamp(edgeDist / spongeWidth, 0.0f, 1.0f);
                const f32 edgeAtten = 0.86f + 0.14f * tEdge;
                etaNext *= edgeAtten;

                if (!std::isfinite(etaNext))
                    etaNext = 0.0f;
                m_HeightNext[idx] = std::clamp(etaNext, -m_Config.MaxHeightClamp, m_Config.MaxHeightClamp);

                const f32 dhdx = (hR - hL) / (2.0f * m_CellSizeX);
                const f32 dhdz = (hU - hD) / (2.0f * m_CellSizeZ);
                vec2 v = (m_VelocityXZ[idx] - vec2(9.81f * dhdx * clampedDt, 9.81f * dhdz * clampedDt)) * damping;
                if (!std::isfinite(v.x) || !std::isfinite(v.y))
                    v = vec2(0.0f);
                m_VelocityXZ[idx] = glm::clamp(v, vec2(-20.0f), vec2(20.0f));
            }
        }

        m_HeightPrev.swap(m_HeightCurr);
        m_HeightCurr.swap(m_HeightNext);
    }

    bool ShallowWater2DSolver::SampleAt(f32 worldX, f32 worldZ, ShallowWater2DSample& outSample) const
    {
        outSample = {};
        f32 gx = 0.0f;
        f32 gz = 0.0f;
        if (!WorldToGrid(worldX, worldZ, gx, gz))
            return false;

        const uint32 w = m_Config.GridWidth;
        const uint32 h = m_Config.GridHeight;
        const int32 ix0 = std::clamp(static_cast<int32>(std::floor(gx)), 0, static_cast<int32>(w) - 1);
        const int32 iz0 = std::clamp(static_cast<int32>(std::floor(gz)), 0, static_cast<int32>(h) - 1);
        const int32 ix1 = std::clamp(ix0 + 1, 0, static_cast<int32>(w) - 1);
        const int32 iz1 = std::clamp(iz0 + 1, 0, static_cast<int32>(h) - 1);
        const f32 tx = std::clamp(gx - static_cast<f32>(ix0), 0.0f, 1.0f);
        const f32 tz = std::clamp(gz - static_cast<f32>(iz0), 0.0f, 1.0f);

        const uint32 nearestX = static_cast<uint32>(std::clamp(static_cast<int32>(std::lround(gx)), 0, static_cast<int32>(w) - 1));
        const uint32 nearestZ = static_cast<uint32>(std::clamp(static_cast<int32>(std::lround(gz)), 0, static_cast<int32>(h) - 1));
        if (m_ObstacleMask[static_cast<std::size_t>(nearestZ) * w + nearestX] != 0u)
        {
            outSample.BlockedByObstacle = true;
            outSample.SurfaceHeight = m_Config.RestWaterHeight;
            outSample.Depth = 0.0f;
            return true;
        }

        const auto hAt = [&](int32 x, int32 z) -> f32
        {
            return m_HeightCurr[static_cast<std::size_t>(z) * w + static_cast<uint32>(x)];
        };
        const f32 h00 = hAt(ix0, iz0);
        const f32 h10 = hAt(ix1, iz0);
        const f32 h01 = hAt(ix0, iz1);
        const f32 h11 = hAt(ix1, iz1);
        const f32 eta = (h00 * (1.0f - tx) + h10 * tx) * (1.0f - tz) + (h01 * (1.0f - tx) + h11 * tx) * tz;

        const uint32 xl = (nearestX > 0u) ? (nearestX - 1u) : nearestX;
        const uint32 xr = (nearestX + 1u < w) ? (nearestX + 1u) : nearestX;
        const uint32 zd = (nearestZ > 0u) ? (nearestZ - 1u) : nearestZ;
        const uint32 zu = (nearestZ + 1u < h) ? (nearestZ + 1u) : nearestZ;
        const f32 dhdx = (m_HeightCurr[static_cast<std::size_t>(nearestZ) * w + xr] -
            m_HeightCurr[static_cast<std::size_t>(nearestZ) * w + xl]) / (2.0f * m_CellSizeX);
        const f32 dhdz = (m_HeightCurr[static_cast<std::size_t>(zu) * w + nearestX] -
            m_HeightCurr[static_cast<std::size_t>(zd) * w + nearestX]) / (2.0f * m_CellSizeZ);
        vec3 n(-dhdx, 1.0f, -dhdz);
        const f32 nLen = glm::length(n);

        outSample.BlockedByObstacle = false;
        outSample.HeightDelta = std::isfinite(eta) ? eta : 0.0f;
        outSample.SurfaceHeight = m_Config.RestWaterHeight + outSample.HeightDelta;
        outSample.Depth = (std::max)(0.0f, m_Config.BaseDepth + outSample.HeightDelta);
        outSample.VelocityXZ = m_VelocityXZ[static_cast<std::size_t>(nearestZ) * w + nearestX];
        outSample.Normal = (nLen > 1.0e-5f) ? (n / nLen) : vec3(0.0f, 1.0f, 0.0f);
        return true;
    }

    f64 ShallowWater2DSolver::ComputeTotalEnergy() const
    {
        if (!IsInitialized())
            return 0.0;
        const f64 cellArea = static_cast<f64>(m_CellSizeX) * static_cast<f64>(m_CellSizeZ);
        f64 energy = 0.0;
        for (std::size_t i = 0; i < m_HeightCurr.size(); ++i)
        {
            if (m_ObstacleMask[i] != 0u)
                continue;
            const f64 eta = static_cast<f64>(m_HeightCurr[i]);
            const f64 dEta = static_cast<f64>(m_HeightCurr[i] - m_HeightPrev[i]);
            // Potential + discrete kinetic energy proxy
            energy += (0.5 * 9.81 * eta * eta + 0.5 * dEta * dEta * 60.0) * cellArea;
        }
        return energy;
    }

    bool ShallowWater2DSolver::HasFiniteState() const noexcept
    {
        for (std::size_t i = 0; i < m_HeightCurr.size(); ++i)
        {
            if (!std::isfinite(m_HeightCurr[i]) || !std::isfinite(m_HeightPrev[i]) ||
                !std::isfinite(m_VelocityXZ[i].x) || !std::isfinite(m_VelocityXZ[i].y))
                return false;
        }
        return true;
    }

    ShallowWater2DStats ShallowWater2DSolver::ComputeStats() const
    {
        ShallowWater2DStats stats{};
        if (!IsInitialized())
            return stats;
        stats.TotalEnergy = ComputeTotalEnergy();
        stats.HasFiniteValues = true;
        for (std::size_t i = 0; i < m_HeightCurr.size(); ++i)
        {
            if (m_ObstacleMask[i] != 0u)
            {
                ++stats.ActiveObstacleCells;
                continue;
            }
            const f32 eta = m_HeightCurr[i];
            const vec2 v = m_VelocityXZ[i];
            if (!std::isfinite(eta) || !std::isfinite(m_HeightPrev[i]) || !std::isfinite(v.x) || !std::isfinite(v.y))
            {
                stats.HasFiniteValues = false;
                continue;
            }
            stats.MaxAbsHeight = (std::max)(stats.MaxAbsHeight, std::abs(eta));
            stats.MaxSpeed = (std::max)(stats.MaxSpeed, glm::length(v));
        }
        return stats;
    }

    void ShallowWater2DSolver::RegisterRenderGraphPass(
        RenderGraph& graph,
        RGTextureHandle& outHeightVelocityMap,
        RenderGraph::ExecuteCallback stepExecute) const
    {
        const uint32 w = m_Config.GridWidth >= 8u ? m_Config.GridWidth : 64u;
        const uint32 h = m_Config.GridHeight >= 8u ? m_Config.GridHeight : 64u;
        outHeightVelocityMap = graph.CreateTexture("ShallowWater2D.HeightVelocity", RGTextureDesc{ w, h, 3 });
        graph.AddPass("ShallowWater2D_Step", ERGPassFlags::Compute,
            [&](RGPassBuilder& b)
            {
                outHeightVelocityMap = b.Write(outHeightVelocityMap, ERGResourceState::UnorderedAccess);
            },
            std::move(stepExecute));
    }

    bool ShallowWater2DSolver::EnsureGpuResources(RHI* rhi)
    {
        if (!rhi || !IsInitialized())
            return false;

        if (!m_StepPipeline)
        {
            if (Shader* cs = LoadSweComputeShader(L"Resources/Shader/ShallowWater2DCS", L"shallowWater2DCS.cso"))
            {
                RHIPipelineDesc desc{};
                desc.pipelineType = EPipelineType::Compute;
                desc.computeShader = cs->GetRHIShader();
                m_StepPipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
            }
        }
        if (!m_StepPipeline)
            return false;

        if (m_GpuWidth != m_Config.GridWidth || m_GpuHeight != m_Config.GridHeight)
        {
            Shutdown();
            RHITextureDesc desc{};
            desc.width = m_Config.GridWidth;
            desc.height = m_Config.GridHeight;
            desc.format = ETextureFormat::R16G16B16A16_FLOAT;
            desc.dimension = ETextureDimension::Texture2D;
            desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;

            RHITextureDesc obsDesc = desc;
            obsDesc.format = ETextureFormat::R32G32B32A32_FLOAT;
            obsDesc.usage = ETextureUsage::Sampler;

            m_StateTex[0] = rhi->CreateTexture(desc);
            m_StateTex[1] = rhi->CreateTexture(desc);
            m_SurfaceTex = rhi->CreateTexture(desc);
            m_ObstacleTex = rhi->CreateTexture(obsDesc);
            if (!m_StateTex[0] || !m_StateTex[1] || !m_SurfaceTex || !m_ObstacleTex)
            {
                Shutdown();
                return false;
            }
            m_GpuWidth = m_Config.GridWidth;
            m_GpuHeight = m_Config.GridHeight;
            m_WriteIndex = 0u;
            m_ObstacleDirty = true;
        }

        if (m_ObstacleDirty)
        {
            std::vector<vec4> maskData(m_ObstacleMask.size());
            for (std::size_t i = 0; i < m_ObstacleMask.size(); ++i)
                maskData[i] = vec4(m_ObstacleMask[i] ? 1.0f : 0.0f, m_Config.BaseDepth, 0.0f, 1.0f);

            RHITextureDesc uploadDesc{};
            uploadDesc.width = m_Config.GridWidth;
            uploadDesc.height = m_Config.GridHeight;
            uploadDesc.format = ETextureFormat::R32G32B32A32_FLOAT;
            uploadDesc.dimension = ETextureDimension::Texture2D;
            uploadDesc.usage = ETextureUsage::Sampler;
            uploadDesc.data = maskData.data();
            uploadDesc.dataSize = static_cast<uint32>(maskData.size() * sizeof(vec4));
            if (IsFailure(rhi->UploadTextureData(m_ObstacleTex, uploadDesc)))
                return false;
            m_ObstacleDirty = false;
        }
        return true;
    }

    bool ShallowWater2DSolver::PrepareGpuResources(RHI* rhi)
    {
        return EnsureGpuResources(rhi);
    }

    bool ShallowWater2DSolver::DispatchGPU(RHI* rhi, f32 dt)
    {
        if (!EnsureGpuResources(rhi))
            return false;

        ShallowWater2DParamsGPU params{};
        params.GridWidth = m_Config.GridWidth;
        params.GridHeight = m_Config.GridHeight;
        params.DeltaTime = (std::isfinite(dt) && dt > 0.0f) ? std::clamp(dt, 0.0f, 1.0f / 30.0f) : (1.0f / 60.0f);
        params.WaveSpeed = m_Config.WaveSpeed;
        params.CellSizeX = m_CellSizeX;
        params.CellSizeZ = m_CellSizeZ;
        params.Damping = m_Config.Damping;
        params.ObstacleReflectivity = m_Config.ObstacleReflectivity;
        params.WorldOriginXZ = m_Config.WorldOriginXZ;
        params.WorldExtentXZ = m_Config.WorldExtentXZ;
        params.EdgeSpongeWidth = m_Config.EdgeSpongeWidth;
        params.MaxHeightClamp = m_Config.MaxHeightClamp;

        const uint32 count = static_cast<uint32>((std::min)(m_PendingImpulses.size(), static_cast<std::size_t>(SWE2D_MAX_IMPULSES)));
        params.ImpulseCount = count;
        for (uint32 i = 0; i < count; ++i)
            params.Impulses[i] = m_PendingImpulses[i];
        m_PendingImpulses.clear();

        RHITexture* prevTex = m_StateTex[m_WriteIndex ^ 1u];
        RHITexture* nextTex = m_StateTex[m_WriteIndex];
        const uint32 groupsX = (m_Config.GridWidth + 7u) / 8u;
        const uint32 groupsY = (m_Config.GridHeight + 7u) / 8u;

        const bool ok = IsSuccess(rhi->BindPipeline(m_StepPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
            IsSuccess(rhi->BindTexture(prevTex, MAX_MATERIAL_TEXTURE_SLOTS + 0u)) &&
            IsSuccess(rhi->BindTexture(m_ObstacleTex, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(nextTex, 0u)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_SurfaceTex, 1u)) &&
            IsSuccess(rhi->Dispatch(groupsX, groupsY, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(nextTex)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_SurfaceTex));
        (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0u);
        (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 1u);
        (void)rhi->BindComputeStorageTexture(nullptr, 0u);
        (void)rhi->BindComputeStorageTexture(nullptr, 1u);
        if (ok)
            m_WriteIndex ^= 1u;
        return ok;
    }

    void ShallowWater2DSolver::Shutdown()
    {
        for (auto*& tex : m_StateTex)
            Safe_Release(tex);
        Safe_Release(m_ObstacleTex);
        Safe_Release(m_SurfaceTex);
        m_GpuWidth = 0u;
        m_GpuHeight = 0u;
        m_ObstacleDirty = true;
    }
}
