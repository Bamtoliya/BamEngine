#include "UnifiedWaterPipeline.h"

#include <algorithm>
#include <cmath>

namespace Engine
{
    namespace
    {
        f32 SanitizeFinite(f32 value, f32 fallback, f32 minVal, f32 maxVal) noexcept
        {
            if (!std::isfinite(value))
                return fallback;
            return std::clamp(value, minVal, maxVal);
        }

        vec3 SanitizeFiniteVec3(const vec3& v, const vec3& fallback, f32 minVal, f32 maxVal) noexcept
        {
            return vec3(
                SanitizeFinite(v.x, fallback.x, minVal, maxVal),
                SanitizeFinite(v.y, fallback.y, minVal, maxVal),
                SanitizeFinite(v.z, fallback.z, minVal, maxVal));
        }

        f32 Smoothstep(f32 edge0, f32 edge1, f32 x) noexcept
        {
            const f32 denom = edge1 - edge0;
            if (std::abs(denom) < 1.0e-6f)
                return x >= edge1 ? 1.0f : 0.0f;
            const f32 t = std::clamp((x - edge0) / denom, 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }

        f32 CausticLayerCPU(const vec2& uv, f32 time) noexcept
        {
            const vec2 p0 = uv * 1.45f + vec2(0.32f, -0.21f) * time;
            const vec2 p1 = vec2(uv.x * 0.8f - uv.y * 0.6f, uv.x * 0.6f + uv.y * 0.8f) * 1.92f + vec2(-0.27f, 0.35f) * time;
            const f32 w0 = std::abs(std::sin(p0.x + 0.65f * std::sin(p0.y * 1.15f + 0.4f * time)));
            const f32 w1 = std::abs(std::sin(p1.y + 0.65f * std::sin(p1.x * 1.10f - 0.35f * time)));
            const f32 ridge = 1.0f - std::clamp((std::min)(w0, w1), 0.0f, 1.0f);
            return ridge * ridge * ridge;
        }
    }

    WaterfallImpact PredictWaterfallImpact(const entt::registry& world,
        const RenderTerrainWaterHooks& hooks, const vec3& source, const vec3& velocity,
        const vec3& acceleration, bool terrainCollision)
    {
        WaterfallImpact result{};
        result.World = source;
        result.ImpactSpeed = std::abs(velocity.y);
        const auto finite = [](const vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
        if (!hooks.SampleWaterAt || !finite(source) || !finite(velocity) || !finite(acceleration))
            return result;
        const auto sampleTerrain = [&](const vec3& p, f32& height)
        {
            return terrainCollision && hooks.SampleTerrainHeightWorld
                && hooks.SampleTerrainHeightWorld(world, p.x, p.z, height) && std::isfinite(height);
        };
        const auto sampleWater = [&](const vec3& p, RenderWaterSample& water)
        {
            return hooks.SampleWaterAt(world, p.x, p.z, 0.0f, water) && water.HasWater
                && std::isfinite(water.WaterHeight) && water.Depth > 0.0f;
        };
        constexpr f32 dt = 0.15f;
        vec3 previous = source;
        for (int step = 0; step <= 28; ++step)
        {
            const f32 t = static_cast<f32>(step) * dt;
            const vec3 p = source + velocity * t + 0.5f * acceleration * t * t;
            f32 ground = 0.0f;
            const bool hasGround = sampleTerrain(p, ground);
            RenderWaterSample water{};
            if (sampleWater(p, water) && (!hasGround || water.WaterHeight > ground) && p.y <= water.WaterHeight + 0.2f)
            {
                const f32 fraction = step > 0 && previous.y > water.WaterHeight
                    ? std::clamp((previous.y - water.WaterHeight) / (std::max)(previous.y - p.y, 1.0e-4f), 0.0f, 1.0f) : 1.0f;
                const vec3 cross = glm::mix(previous, p, fraction);
                result.World = vec3(cross.x, water.WaterHeight, cross.z);
                result.FallTime = (std::max)(t - (1.0f - fraction) * dt, 0.2f);
                result.ImpactSpeed = std::abs(velocity.y + acceleration.y * result.FallTime);
                result.HitWater = true;
                return result;
            }
            if (hasGround && p.y <= ground)
            {
                result.HitTerrain = true;
                result.FallTime = (std::max)(t, 0.2f);
                result.World = vec3(p.x, ground, p.z);
                result.ImpactSpeed = std::abs(velocity.y + acceleration.y * t);
                const vec3 incoming = velocity + acceleration * t;
                const vec2 horizontal(incoming.x, incoming.z);
                const f32 speed = glm::length(horizontal);
                if (!std::isfinite(speed) || speed < 0.1f)
                    return result;
                const vec2 direction = horizontal / speed;
                vec3 runoff = result.World;
                const f32 impactGround = ground;
                // Stay on the ground; stop at uphill barriers or missing terrain.
                for (int i = 0; i < 24; ++i)
                {
                    const vec3 next = runoff + vec3(direction.x, 0.0f, direction.y) * 0.5f;
                    f32 nextGround = 0.0f;
                    if (!sampleTerrain(next, nextGround) || nextGround > runoff.y + 0.05f)
                        break;
                    runoff = vec3(next.x, nextGround, next.z);
                    RenderWaterSample shore{};
                    if (sampleWater(runoff, shore) && shore.WaterHeight > nextGround + 0.02f)
                    {
                        result.World = vec3(runoff.x, shore.WaterHeight, runoff.z);
                        result.ImpactSpeed = std::clamp(std::sqrt(speed * speed + 9.81f * (std::max)(impactGround - nextGround, 0.0f)), 1.0f, 6.0f);
                        result.HitWater = true;
                        return result;
                    }
                }
                return result;
            }
            previous = p;
        }
        return result;
    }

    void UnifiedWaterParams::ValidateAndSanitize() noexcept
    {
        Absorption = SanitizeFiniteVec3(Absorption, vec3(0.35f, 0.07f, 0.03f), 0.0f, 10.0f);
        Backscattering = SanitizeFinite(Backscattering, 0.002f, 0.0f, 5.0f);
        ScatterTint = SanitizeFiniteVec3(ScatterTint, vec3(1.0f), 0.0f, 4.0f);
        RefractionStrength = SanitizeFinite(RefractionStrength, 1.0f, 0.0f, 3.0f);
        ShoreFoamWidth = SanitizeFinite(ShoreFoamWidth, 0.65f, 0.02f, 20.0f);
        CrestFoamThreshold = SanitizeFinite(CrestFoamThreshold, 0.78f, 0.05f, 0.99f);
        FoamStrength = SanitizeFinite(FoamStrength, 1.0f, 0.0f, 4.0f);
        CausticStrength = SanitizeFinite(CausticStrength, 1.0f, 0.0f, 4.0f);
        CausticChromaticAberration = SanitizeFinite(CausticChromaticAberration, 0.015f, 0.0f, 0.08f);
        CrestSssStrength = SanitizeFinite(CrestSssStrength, 0.45f, 0.0f, 4.0f);
        FoamAdvectionDecay = SanitizeFinite(FoamAdvectionDecay, 0.94f, 0.0f, 0.999f);
        WaterF0 = SanitizeFinite(WaterF0, 0.02f, 0.001f, 0.25f);
    }

    void WaterFoamHistoryState::Initialize(uint32 resolution, const vec2& worldOriginXZ, const vec2& worldExtentXZ)
    {
        m_Resolution = std::clamp(resolution, 8u, 512u);
        m_WorldOriginXZ = vec2(
            std::isfinite(worldOriginXZ.x) ? worldOriginXZ.x : -32.0f,
            std::isfinite(worldOriginXZ.y) ? worldOriginXZ.y : -32.0f);
        m_WorldExtentXZ = vec2(
            (std::isfinite(worldExtentXZ.x) && worldExtentXZ.x >= 1.0f) ? worldExtentXZ.x : 64.0f,
            (std::isfinite(worldExtentXZ.y) && worldExtentXZ.y >= 1.0f) ? worldExtentXZ.y : 64.0f);
        const std::size_t count = static_cast<std::size_t>(m_Resolution) * m_Resolution;
        m_Channels.assign(count, vec4(0.0f));
        m_Scratch.assign(count, vec4(0.0f));
    }

    void WaterFoamHistoryState::Clear()
    {
        std::fill(m_Channels.begin(), m_Channels.end(), vec4(0.0f));
    }

    void WaterFoamHistoryState::InjectSplashFoam(const vec2& worldXZ, f32 radius, f32 intensity)
    {
        if (!IsInitialized() || !std::isfinite(worldXZ.x) || !std::isfinite(worldXZ.y) ||
            !std::isfinite(radius) || radius <= 0.0f || !std::isfinite(intensity) || intensity <= 0.0f)
            return;

        const f32 safeRadius = (std::max)(radius, 0.1f);
        const f32 safeIntensity = std::clamp(intensity, 0.0f, 1.0f);
        const f32 cellX = m_WorldExtentXZ.x / static_cast<f32>(m_Resolution);
        const f32 cellZ = m_WorldExtentXZ.y / static_cast<f32>(m_Resolution);
        const f32 rSq = safeRadius * safeRadius;

        for (uint32 z = 0; z < m_Resolution; ++z)
        {
            const f32 wz = m_WorldOriginXZ.y + (static_cast<f32>(z) + 0.5f) * cellZ;
            const f32 dz = wz - worldXZ.y;
            if (dz * dz > rSq)
                continue;
            for (uint32 x = 0; x < m_Resolution; ++x)
            {
                const f32 wx = m_WorldOriginXZ.x + (static_cast<f32>(x) + 0.5f) * cellX;
                const f32 dx = wx - worldXZ.x;
                const f32 dSq = dx * dx + dz * dz;
                if (dSq >= rSq)
                    continue;
                const f32 falloff = 1.0f - std::sqrt(dSq) / safeRadius;
                const f32 add = safeIntensity * falloff;
                vec4& ch = m_Channels[static_cast<std::size_t>(z) * m_Resolution + x];
                ch.z = (std::max)(ch.z, add);
                ch.w = (std::max)(ch.w, add);
            }
        }
    }

    void WaterFoamHistoryState::InjectCrestFoam(const vec2& worldXZ, f32 radius, f32 jacobian, f32 threshold)
    {
        if (!IsInitialized() || !std::isfinite(jacobian) || !std::isfinite(threshold))
            return;
        const f32 fold = std::clamp((threshold - jacobian) / (std::max)(threshold, 0.05f), 0.0f, 1.0f);
        if (fold <= 0.0f)
            return;

        const f32 safeRadius = (std::max)(radius, 0.1f);
        const f32 cellX = m_WorldExtentXZ.x / static_cast<f32>(m_Resolution);
        const f32 cellZ = m_WorldExtentXZ.y / static_cast<f32>(m_Resolution);
        const f32 rSq = safeRadius * safeRadius;
        for (uint32 z = 0; z < m_Resolution; ++z)
        {
            const f32 wz = m_WorldOriginXZ.y + (static_cast<f32>(z) + 0.5f) * cellZ;
            const f32 dz = wz - worldXZ.y;
            if (dz * dz > rSq)
                continue;
            for (uint32 x = 0; x < m_Resolution; ++x)
            {
                const f32 wx = m_WorldOriginXZ.x + (static_cast<f32>(x) + 0.5f) * cellX;
                const f32 dx = wx - worldXZ.x;
                const f32 dSq = dx * dx + dz * dz;
                if (dSq >= rSq)
                    continue;
                const f32 falloff = 1.0f - std::sqrt(dSq) / safeRadius;
                vec4& ch = m_Channels[static_cast<std::size_t>(z) * m_Resolution + x];
                ch.x = (std::max)(ch.x, fold * falloff);
                ch.w = (std::max)(ch.w, ch.x);
            }
        }
    }

    void WaterFoamHistoryState::StepAdvectAndDecay(f32 dt, const vec2& driftVelocityXZ, f32 decayRate)
    {
        if (!IsInitialized() || !std::isfinite(dt) || dt <= 0.0f)
            return;
        const f32 clampedDt = std::clamp(dt, 0.0f, 0.1f);
        const f32 safeDecay = std::isfinite(decayRate) ? std::clamp(decayRate, 0.0f, 0.999f) : 0.94f;
        const vec2 safeDrift(
            std::isfinite(driftVelocityXZ.x) ? driftVelocityXZ.x : 0.0f,
            std::isfinite(driftVelocityXZ.y) ? driftVelocityXZ.y : 0.0f);

        const f32 cellX = m_WorldExtentXZ.x / static_cast<f32>(m_Resolution);
        const f32 cellZ = m_WorldExtentXZ.y / static_cast<f32>(m_Resolution);
        const f32 shiftX = (safeDrift.x * clampedDt) / (std::max)(cellX, 1.0e-3f);
        const f32 shiftZ = (safeDrift.y * clampedDt) / (std::max)(cellZ, 1.0e-3f);
        const f32 linearFade = 0.02f * clampedDt;

        for (uint32 z = 0; z < m_Resolution; ++z)
        {
            for (uint32 x = 0; x < m_Resolution; ++x)
            {
                const f32 sx = static_cast<f32>(x) - shiftX;
                const f32 sz = static_cast<f32>(z) - shiftZ;
                vec4 sampled(0.0f);
                if (sx >= 0.0f && sz >= 0.0f && sx <= static_cast<f32>(m_Resolution - 1u) && sz <= static_cast<f32>(m_Resolution - 1u))
                {
                    const uint32 x0 = static_cast<uint32>(std::floor(sx));
                    const uint32 z0 = static_cast<uint32>(std::floor(sz));
                    const uint32 x1 = (std::min)(x0 + 1u, m_Resolution - 1u);
                    const uint32 z1 = (std::min)(z0 + 1u, m_Resolution - 1u);
                    const f32 fx = sx - static_cast<f32>(x0);
                    const f32 fz = sz - static_cast<f32>(z0);
                    const vec4 c00 = m_Channels[static_cast<std::size_t>(z0) * m_Resolution + x0];
                    const vec4 c10 = m_Channels[static_cast<std::size_t>(z0) * m_Resolution + x1];
                    const vec4 c01 = m_Channels[static_cast<std::size_t>(z1) * m_Resolution + x0];
                    const vec4 c11 = m_Channels[static_cast<std::size_t>(z1) * m_Resolution + x1];
                    sampled = glm::mix(glm::mix(c00, c10, fx), glm::mix(c01, c11, fx), fz);
                }
                vec4 next = glm::max(sampled * safeDecay - vec4(linearFade), vec4(0.0f));
                next.w = std::clamp((std::max)(next.x, (std::max)(next.y, next.z)), 0.0f, 1.0f);
                m_Scratch[static_cast<std::size_t>(z) * m_Resolution + x] = next;
            }
        }
        m_Channels.swap(m_Scratch);
    }

    vec4 WaterFoamHistoryState::SampleAt(f32 worldX, f32 worldZ) const
    {
        if (!IsInitialized() || !std::isfinite(worldX) || !std::isfinite(worldZ))
            return vec4(0.0f);
        const f32 u = (worldX - m_WorldOriginXZ.x) / m_WorldExtentXZ.x;
        const f32 v = (worldZ - m_WorldOriginXZ.y) / m_WorldExtentXZ.y;
        if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
            return vec4(0.0f);
        const f32 gx = std::clamp(u * static_cast<f32>(m_Resolution) - 0.5f, 0.0f, static_cast<f32>(m_Resolution - 1u));
        const f32 gz = std::clamp(v * static_cast<f32>(m_Resolution) - 0.5f, 0.0f, static_cast<f32>(m_Resolution - 1u));
        const uint32 x0 = static_cast<uint32>(std::floor(gx));
        const uint32 z0 = static_cast<uint32>(std::floor(gz));
        const uint32 x1 = (std::min)(x0 + 1u, m_Resolution - 1u);
        const uint32 z1 = (std::min)(z0 + 1u, m_Resolution - 1u);
        const f32 fx = gx - static_cast<f32>(x0);
        const f32 fz = gz - static_cast<f32>(z0);
        const vec4 c00 = m_Channels[static_cast<std::size_t>(z0) * m_Resolution + x0];
        const vec4 c10 = m_Channels[static_cast<std::size_t>(z0) * m_Resolution + x1];
        const vec4 c01 = m_Channels[static_cast<std::size_t>(z1) * m_Resolution + x0];
        const vec4 c11 = m_Channels[static_cast<std::size_t>(z1) * m_Resolution + x1];
        return glm::mix(glm::mix(c00, c10, fx), glm::mix(c01, c11, fx), fz);
    }

    f32 WaterFoamHistoryState::GetMaxFoamCoverage() const noexcept
    {
        f32 maxVal = 0.0f;
        for (const auto& c : m_Channels)
        {
            if (std::isfinite(c.w))
                maxVal = (std::max)(maxVal, c.w);
        }
        return maxVal;
    }

    bool WaterFoamHistoryState::HasFiniteState() const noexcept
    {
        for (const auto& c : m_Channels)
        {
            if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) || !std::isfinite(c.w))
                return false;
        }
        return true;
    }

    UnifiedWaterGraphHandles ScheduleUnifiedWaterPasses(RenderGraph& graph, const UnifiedWaterGraphDesc& desc)
    {
        UnifiedWaterGraphHandles handles{};
        const uint32 width = (std::max)(desc.ViewportWidth, 1u);
        const uint32 height = (std::max)(desc.ViewportHeight, 1u);

        // 1. U2: AsyncCompute Ocean FFT spectrum + 2D IFFT
        if (desc.EnableOceanFFT)
        {
            const uint32 fftRes = desc.OceanFFT ? (std::max)(desc.OceanFFT->GetResolution(), 16u) : 256u;
            RGTextureHandle heightSpec = graph.CreateTexture("OceanFFT.HeightSpectrum", RGTextureDesc{ fftRes, fftRes, 3 });
            RGTextureHandle choppySpec = graph.CreateTexture("OceanFFT.ChoppySpectrum", RGTextureDesc{ fftRes, fftRes, 3 });
            handles.OceanDisplacement = graph.CreateTexture("OceanFFT.Displacement", RGTextureDesc{ fftRes, fftRes, 3 });
            handles.OceanNormalJacobian = graph.CreateTexture("OceanFFT.NormalJacobian", RGTextureDesc{ fftRes, fftRes, 3 });

            handles.OceanSpectrumPassIndex = graph.AddPass("OceanFFT_Spectrum", ERGPassFlags::Compute | ERGPassFlags::AsyncCompute,
                [&](RGPassBuilder& b)
                {
                    heightSpec = b.Write(heightSpec, ERGResourceState::UnorderedAccess);
                    choppySpec = b.Write(choppySpec, ERGResourceState::UnorderedAccess);
                },
                desc.OnOceanSpectrum);

            handles.OceanIfftPassIndex = graph.AddPass("OceanFFT_IFFT", ERGPassFlags::Compute | ERGPassFlags::AsyncCompute,
                [&](RGPassBuilder& b)
                {
                    b.Read(heightSpec, ERGResourceState::ShaderResource);
                    b.Read(choppySpec, ERGResourceState::ShaderResource);
                    handles.OceanDisplacement = b.Write(handles.OceanDisplacement, ERGResourceState::UnorderedAccess);
                    handles.OceanNormalJacobian = b.Write(handles.OceanNormalJacobian, ERGResourceState::UnorderedAccess);
                },
                desc.OnOceanIFFT);
        }

        // 2. U3: 2D Shallow Water Equations Compute pass
        if (desc.EnableShallowWater)
        {
            const uint32 sweW = desc.ShallowWater ? (std::max)(desc.ShallowWater->GetGridWidth(), 8u) : 256u;
            const uint32 sweH = desc.ShallowWater ? (std::max)(desc.ShallowWater->GetGridHeight(), 8u) : 256u;
            handles.ShallowWaterField = graph.CreateTexture("ShallowWater2D.HeightVelocity", RGTextureDesc{ sweW, sweH, 3 });
            handles.ShallowWaterPassIndex = graph.AddPass("ShallowWater2D_Step", ERGPassFlags::Compute,
                [&](RGPassBuilder& b)
                {
                    handles.ShallowWaterField = b.Write(handles.ShallowWaterField, ERGResourceState::UnorderedAccess);
                },
                desc.OnShallowWaterStep);
        }

        // 3. U1: Multi-channel Foam History Advection Compute pass
        handles.FoamHistory = graph.CreateTexture("Water.FoamHistory", RGTextureDesc{ 512u, 512u, 3 });
        handles.FoamHistoryPassIndex = graph.AddPass("WaterFoamHistory_Advect", ERGPassFlags::Compute,
            [&](RGPassBuilder& b)
            {
                if (handles.OceanNormalJacobian.IsValid())
                    b.Read(handles.OceanNormalJacobian, ERGResourceState::ShaderResource);
                if (handles.ShallowWaterField.IsValid())
                    b.Read(handles.ShallowWaterField, ERGResourceState::ShaderResource);
                handles.FoamHistory = b.Write(handles.FoamHistory, ERGResourceState::UnorderedAccess);
            },
            desc.OnFoamHistory);

        // 4. U0: Pre-TAA Water Refraction Copy + Water Velocity / Reactive Mask separation
        handles.RefractionColor = graph.CreateTexture("Water.RefractionColor", RGTextureDesc{ width, height, 3 });
        handles.RefractionDepth = graph.CreateTexture("Water.RefractionDepth", RGTextureDesc{ width, height, 1 });
        handles.WaterVelocity = graph.CreateTexture("Water.Velocity", RGTextureDesc{ width, height, 2 });
        handles.WaterReactiveMask = graph.CreateTexture("Water.ReactiveMask", RGTextureDesc{ width, height, 4 });

        handles.WaterPreTAACopyPassIndex = graph.AddPass("WaterPreTAA_RefractionCopy", ERGPassFlags::Copy,
            [&](RGPassBuilder& b)
            {
                b.Read(desc.OpaqueColor, ERGResourceState::CopySource);
                b.Read(desc.OpaqueDepth, ERGResourceState::CopySource);
                handles.RefractionColor = b.Write(handles.RefractionColor, ERGResourceState::CopyDest);
                handles.RefractionDepth = b.Write(handles.RefractionDepth, ERGResourceState::CopyDest);
            },
            desc.OnWaterPreTAARefractionCopy);

        handles.WaterPreTAAVelocityPassIndex = graph.AddPass("WaterPreTAA_VelocityReactive", ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                b.Read(desc.OpaqueDepth, ERGResourceState::DepthRead);
                b.Read(handles.RefractionColor, ERGResourceState::ShaderResource);
                handles.WaterVelocity = b.Write(handles.WaterVelocity, ERGResourceState::RenderTarget);
                handles.WaterReactiveMask = b.Write(handles.WaterReactiveMask, ERGResourceState::RenderTarget);
            },
            desc.OnWaterPreTAAVelocity);

        // 5. Temporal AA Resolve (consumes opaque color + water velocity + reactive mask so ripples/foam never ghost)
        handles.TemporalAAColor = graph.CreateTexture("TAA.ResolvedColor", RGTextureDesc{ width, height, 3 });
        handles.TemporalAAPassIndex = graph.AddPass("TemporalAA_Resolve", ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                b.Read(desc.OpaqueColor, ERGResourceState::ShaderResource);
                b.Read(desc.OpaqueDepth, ERGResourceState::ShaderResource);
                b.Read(handles.WaterVelocity, ERGResourceState::ShaderResource);
                b.Read(handles.WaterReactiveMask, ERGResourceState::ShaderResource);
                handles.TemporalAAColor = b.Write(handles.TemporalAAColor, ERGResourceState::RenderTarget);
            },
            desc.OnTemporalAA);

        // 6. Post-TAA Water Surface Composite (consumes TAA color + Pre-TAA refraction + AsyncCompute FFT + SWE + Foam)
        handles.WaterCompositeColor = graph.CreateTexture("Water.CompositedColor", RGTextureDesc{ width, height, 3 });
        handles.WaterSurfacePassIndex = graph.AddPass("WaterSurface_Composite", ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                b.Read(handles.TemporalAAColor, ERGResourceState::ShaderResource);
                b.Read(handles.RefractionColor, ERGResourceState::ShaderResource);
                b.Read(handles.RefractionDepth, ERGResourceState::ShaderResource);
                b.Read(handles.FoamHistory, ERGResourceState::ShaderResource);
                if (handles.OceanDisplacement.IsValid())
                    b.Read(handles.OceanDisplacement, ERGResourceState::ShaderResource);
                if (handles.OceanNormalJacobian.IsValid())
                    b.Read(handles.OceanNormalJacobian, ERGResourceState::ShaderResource);
                if (handles.ShallowWaterField.IsValid())
                    b.Read(handles.ShallowWaterField, ERGResourceState::ShaderResource);
                handles.WaterCompositeColor = b.Write(handles.WaterCompositeColor, ERGResourceState::RenderTarget);
            },
            desc.OnWaterSurfaceComposite);

        // 7. Post-TAA Underwater Optical Composite
        if (desc.EnableUnderwaterComposite)
        {
            handles.FinalColor = graph.CreateTexture("Water.UnderwaterOutput", RGTextureDesc{ width, height, 3 });
            handles.UnderwaterPassIndex = graph.AddPass("Underwater_Composite", ERGPassFlags::Graphics,
                [&](RGPassBuilder& b)
                {
                    b.Read(handles.WaterCompositeColor, ERGResourceState::ShaderResource);
                    b.Read(desc.OpaqueDepth, ERGResourceState::ShaderResource);
                    b.Read(handles.FoamHistory, ERGResourceState::ShaderResource);
                    handles.FinalColor = b.Write(handles.FinalColor, ERGResourceState::RenderTarget);
                },
                desc.OnUnderwaterComposite);
        }
        else
        {
            handles.FinalColor = handles.WaterCompositeColor;
        }

        return handles;
    }

    UnifiedWaterOrderReport ValidateUnifiedWaterPassOrder(
        const RGDebugSnapshot& snapshot,
        const UnifiedWaterGraphHandles& handles)
    {
        UnifiedWaterOrderReport report{};
        auto execIndex = [&](uint32 passIdx) -> std::int32_t
        {
            if (passIdx >= snapshot.Passes.size() || snapshot.Passes[passIdx].Culled)
                return -1;
            return snapshot.Passes[passIdx].ExecutionIndex;
        };

        const std::int32_t copyExec = execIndex(handles.WaterPreTAACopyPassIndex);
        const std::int32_t velExec = execIndex(handles.WaterPreTAAVelocityPassIndex);
        const std::int32_t taaExec = execIndex(handles.TemporalAAPassIndex);
        const std::int32_t waterExec = execIndex(handles.WaterSurfacePassIndex);
        const std::int32_t underwaterExec = (handles.UnderwaterPassIndex != UINT32_MAX) ? execIndex(handles.UnderwaterPassIndex) : -1;

        report.PreTAABeforeTAA = (copyExec >= 0 && velExec >= 0 && taaExec >= 0 && copyExec < taaExec && velExec < taaExec);
        report.TAABeforeWaterComposite = (taaExec >= 0 && waterExec >= 0 && taaExec < waterExec);
        report.WaterBeforeUnderwater = (handles.UnderwaterPassIndex == UINT32_MAX)
            ? true
            : (waterExec >= 0 && underwaterExec >= 0 && waterExec < underwaterExec);

        if (handles.OceanSpectrumPassIndex != UINT32_MAX && handles.OceanIfftPassIndex != UINT32_MAX)
        {
            const bool validIndices = handles.OceanSpectrumPassIndex < snapshot.Passes.size() &&
                handles.OceanIfftPassIndex < snapshot.Passes.size();
            if (validIndices)
            {
                const auto& specPass = snapshot.Passes[handles.OceanSpectrumPassIndex];
                const auto& ifftPass = snapshot.Passes[handles.OceanIfftPassIndex];
                report.OceanFFTOnAsyncCompute = !specPass.Culled && !ifftPass.Culled &&
                    specPass.Queue == ERGQueueType::AsyncCompute &&
                    ifftPass.Queue == ERGQueueType::AsyncCompute &&
                    specPass.ExecutionIndex < ifftPass.ExecutionIndex &&
                    ifftPass.ExecutionIndex < waterExec;
            }
        }
        else
        {
            report.OceanFFTOnAsyncCompute = true;
        }

        report.Valid = report.PreTAABeforeTAA && report.TAABeforeWaterComposite &&
            report.WaterBeforeUnderwater && report.OceanFFTOnAsyncCompute;
        if (!report.Valid)
        {
            report.Diagnostics = "UnifiedWater pass order violation: "
                "PreTAA<TAA=" + std::to_string(report.PreTAABeforeTAA) +
                " TAA<Water=" + std::to_string(report.TAABeforeWaterComposite) +
                " Water<Underwater=" + std::to_string(report.WaterBeforeUnderwater) +
                " FFTAsync=" + std::to_string(report.OceanFFTOnAsyncCompute);
        }
        return report;
    }

    vec3 EvaluateBeerLambertTransmittance(const vec3& absorption, f32 backscattering, f32 pathLength) noexcept
    {
        const f32 d = (std::isfinite(pathLength) && pathLength > 0.0f) ? pathLength : 0.0f;
        const f32 bb = (std::isfinite(backscattering) && backscattering > 0.0f) ? backscattering : 0.0f;
        const vec3 ext(
            (std::isfinite(absorption.x) && absorption.x > 0.0f ? absorption.x : 0.0f) + bb,
            (std::isfinite(absorption.y) && absorption.y > 0.0f ? absorption.y : 0.0f) + bb,
            (std::isfinite(absorption.z) && absorption.z > 0.0f ? absorption.z : 0.0f) + bb);
        return vec3(std::exp(-ext.x * d), std::exp(-ext.y * d), std::exp(-ext.z * d));
    }

    f32 EvaluateWaterFresnel(f32 nDotV, f32 f0) noexcept
    {
        const f32 safeF0 = std::isfinite(f0) ? std::clamp(f0, 0.0f, 1.0f) : 0.02f;
        const f32 c = std::isfinite(nDotV) ? std::clamp(nDotV, 0.0f, 1.0f) : 0.0f;
        const f32 x = 1.0f - c;
        const f32 x2 = x * x;
        return safeF0 + (1.0f - safeF0) * (x2 * x2 * x);
    }

    vec2 EvaluateSnellRefractionOffset(const vec3& normal, const vec3& viewDir, f32 depth, f32 refractionStrength) noexcept
    {
        if (!std::isfinite(depth) || depth <= 0.0f || !std::isfinite(refractionStrength) || refractionStrength <= 0.0f)
            return vec2(0.0f);
        const f32 nLen = glm::length(normal);
        const f32 vLen = glm::length(viewDir);
        if (nLen < 1.0e-5f || vLen < 1.0e-5f)
            return vec2(0.0f);

        const vec3 n = normal / nLen;
        const vec3 v = viewDir / vLen;
        const f32 eta = 1.0f / (1.0f + 0.333f * std::clamp(refractionStrength, 0.0f, 3.0f));
        const vec3 refracted = glm::refract(-v, n, eta);
        const vec3 flatRefracted = glm::refract(-v, vec3(0.0f, 1.0f, 0.0f), eta);
        if (refracted.y >= -1.0e-3f || flatRefracted.y >= -1.0e-3f)
            return vec2(0.0f);
        const f32 safeDepth = (std::min)(depth, 10.0f);
        const vec2 hitRefracted = vec2(refracted.x, refracted.z) * (safeDepth / (std::max)(-refracted.y, 0.1f));
        const vec2 hitFlat = vec2(flatRefracted.x, flatRefracted.z) * (safeDepth / (std::max)(-flatRefracted.y, 0.1f));
        return hitRefracted - hitFlat;
    }

    vec4 EvaluateMultiChannelFoam(
        f32 jacobian,
        f32 verticalDepth,
        f32 historyCrestFold,
        f32 wakeFoam,
        f32 splashFoam,
        const UnifiedWaterParams& params) noexcept
    {
        UnifiedWaterParams safe = params;
        safe.ValidateAndSanitize();

        const f32 j = std::isfinite(jacobian) ? jacobian : 1.0f;
        const f32 depth = (std::isfinite(verticalDepth) && verticalDepth >= 0.0f) ? verticalDepth : 100.0f;
        const f32 hist = (std::isfinite(historyCrestFold) && historyCrestFold > 0.0f) ? historyCrestFold : 0.0f;
        const f32 wake = std::isfinite(wakeFoam) ? std::clamp(wakeFoam, 0.0f, 1.0f) : 0.0f;
        const f32 splash = std::isfinite(splashFoam) ? std::clamp(splashFoam, 0.0f, 1.0f) : 0.0f;

        const f32 fold = (std::max)(1.0f - j, hist);
        const f32 crestMask = std::clamp((fold - (1.0f - safe.CrestFoamThreshold)) / (std::max)(safe.CrestFoamThreshold, 0.05f), 0.0f, 1.0f);
        const f32 shoreMask = 1.0f - Smoothstep(0.0f, safe.ShoreFoamWidth, depth);
        const f32 wakeSplashMask = std::clamp((std::max)(wake, splash), 0.0f, 1.0f);
        const f32 combined = std::clamp((crestMask + shoreMask + wakeSplashMask) * safe.FoamStrength, 0.0f, 1.0f);
        return vec4(crestMask, shoreMask, wakeSplashMask, combined);
    }

    vec3 EvaluateAnimatedCaustics(
        const vec3& bottomWorldPos,
        f32 bottomDepth,
        f32 time,
        const vec3& sunDir,
        const UnifiedWaterParams& params) noexcept
    {
        UnifiedWaterParams safe = params;
        safe.ValidateAndSanitize();

        const f32 sLen = glm::length(sunDir);
        if (safe.CausticStrength <= 0.0f || sLen < 1.0e-5f || !std::isfinite(bottomDepth) || bottomDepth <= 0.0f)
            return vec3(1.0f);
        const vec3 sun = sunDir / sLen;
        if (sun.y <= 0.0f)
            return vec3(1.0f);

        const f32 safeTime = std::isfinite(time) ? time : 0.0f;
        const f32 sunFade = Smoothstep(0.0f, 0.22f, sun.y);
        const f32 depthRamp = Smoothstep(0.02f, 0.35f, bottomDepth) * (1.0f - Smoothstep(6.0f, 18.0f, bottomDepth));
        const f32 weight = safe.CausticStrength * sunFade * depthRamp;
        if (weight <= 1.0e-4f)
            return vec3(1.0f);

        const vec3 refracted = glm::refract(-sun, vec3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f);
        const f32 denom = (std::max)(-refracted.y, 0.45f);
        const vec2 projected = vec2(bottomWorldPos.x, bottomWorldPos.z) -
            vec2(refracted.x, refracted.z) * ((std::min)(bottomDepth, 16.0f) / denom);
        const f32 disp = safe.CausticChromaticAberration * (1.0f + (std::min)(bottomDepth, 6.0f) * 0.15f);

        const f32 cR = CausticLayerCPU(projected + vec2(disp, -disp * 0.5f), safeTime);
        const f32 cG = CausticLayerCPU(projected, safeTime);
        const f32 cB = CausticLayerCPU(projected - vec2(disp, -disp * 0.5f), safeTime);
        return glm::max(vec3(1.0f) + weight * (vec3(cR, cG, cB) * 1.45f - vec3(0.32f)), vec3(0.25f));
    }

    vec3 EvaluateWaveCrestSSS(
        f32 elevation,
        const vec3& normal,
        const vec3& viewDir,
        const vec3& sunDir,
        const vec3& sunColor,
        f32 sunIntensity,
        const UnifiedWaterParams& params) noexcept
    {
        UnifiedWaterParams safe = params;
        safe.ValidateAndSanitize();

        if (safe.CrestSssStrength <= 0.0f || !std::isfinite(sunIntensity) || sunIntensity <= 0.0f)
            return vec3(0.0f);
        const f32 nLen = glm::length(normal);
        const f32 vLen = glm::length(viewDir);
        const f32 sLen = glm::length(sunDir);
        if (nLen < 1.0e-5f || vLen < 1.0e-5f || sLen < 1.0e-5f)
            return vec3(0.0f);
        const vec3 n = normal / nLen;
        const vec3 v = viewDir / vLen;
        const vec3 s = sunDir / sLen;
        if (s.y <= -0.05f)
            return vec3(0.0f);

        const vec3 distortedLight = glm::normalize(s + n * 0.45f);
        const f32 backLight = std::pow(std::clamp(glm::dot(v, -distortedLight), 0.0f, 1.0f), 4.0f);
        const f32 grazing = std::pow(1.0f - std::clamp(glm::dot(n, v), 0.0f, 1.0f), 2.0f);
        const f32 elev = std::isfinite(elevation) ? elevation : 0.0f;
        const f32 crestHeight = std::clamp(elev * 0.85f + 0.15f, 0.0f, 1.0f);
        const f32 slopeMask = std::clamp(1.0f - n.y, 0.0f, 1.0f) * 1.6f;
        const f32 sunLift = Smoothstep(-0.05f, 0.25f, s.y);

        const vec3 emeraldTint = vec3(0.08f, 0.62f, 0.54f) * safe.ScatterTint;
        const f32 scatter = (backLight * 0.78f + grazing * 0.22f) *
            std::clamp(crestHeight + slopeMask * 0.5f, 0.0f, 1.0f) * safe.CrestSssStrength * sunLift;
        return emeraldTint * glm::max(sunColor, vec3(0.0f)) * (sunIntensity * scatter * 0.35f);
    }

    uint32 CoupleParticleSplashToWater(
        std::span<const ParticleSplashContact> contacts,
        const RenderWaterSample& waterSample,
        ShallowWater2DSolver* shallowWaterSolver,
        WaterFoamHistoryState* foamHistory,
        std::vector<WaterSplashEvent>* outEvents)
    {
        if (!waterSample.HasWater || !std::isfinite(waterSample.WaterHeight))
            return 0u;

        uint32 emitted = 0u;
        const vec3 waterVel = (std::isfinite(waterSample.Velocity.x) && std::isfinite(waterSample.Velocity.y) && std::isfinite(waterSample.Velocity.z))
            ? waterSample.Velocity : vec3(0.0f);
        const vec3 waterNorm = (std::isfinite(waterSample.SurfaceNormal.x) && std::isfinite(waterSample.SurfaceNormal.y) &&
            std::isfinite(waterSample.SurfaceNormal.z) && glm::length(waterSample.SurfaceNormal) > 1.0e-4f)
            ? glm::normalize(waterSample.SurfaceNormal) : vec3(0.0f, 1.0f, 0.0f);

        for (const auto& contact : contacts)
        {
            if (!std::isfinite(contact.WorldPosition.x) || !std::isfinite(contact.WorldPosition.y) || !std::isfinite(contact.WorldPosition.z) ||
                !std::isfinite(contact.WorldVelocity.x) || !std::isfinite(contact.WorldVelocity.y) || !std::isfinite(contact.WorldVelocity.z))
                continue;

            const f32 radius = std::isfinite(contact.ParticleRadius) ? std::clamp(contact.ParticleRadius, 0.02f, 2.5f) : 0.08f;
            const f32 massScale = std::isfinite(contact.MassScale) ? std::clamp(contact.MassScale, 0.1f, 10.0f) : 1.0f;

            // Only emit splash when particle crosses or is within surface contact band moving downward relative to water.
            const f32 heightAboveSurface = contact.WorldPosition.y - waterSample.WaterHeight;
            if (heightAboveSurface > radius * 3.0f || heightAboveSurface < -radius * 6.0f)
                continue;

            const vec3 relVel = contact.WorldVelocity - waterVel;
            const f32 downwardSpeed = -glm::dot(relVel, waterNorm);
            if (!std::isfinite(downwardSpeed) || downwardSpeed < 0.35f)
                continue;

            const f32 clampedSpeed = std::clamp(downwardSpeed, 0.35f, 25.0f);
            const f32 splashRadius = std::clamp(radius * 3.5f + clampedSpeed * 0.08f, 0.25f, 3.5f);
            const f32 foamIntensity = std::clamp((clampedSpeed / 10.0f) * massScale, 0.05f, 1.0f);
            const f32 rippleAmp = std::clamp(clampedSpeed * 0.03f * massScale, 0.005f, 0.45f);

            const vec2 posXZ(contact.WorldPosition.x, contact.WorldPosition.z);
            if (shallowWaterSolver && shallowWaterSolver->IsInitialized())
                shallowWaterSolver->InjectSplashImpulse(posXZ, splashRadius, clampedSpeed, 0.25f * massScale);
            if (foamHistory && foamHistory->IsInitialized())
                foamHistory->InjectSplashFoam(posXZ, splashRadius * 1.25f, foamIntensity);

            if (outEvents)
            {
                WaterSplashEvent evt{};
                evt.WorldPosition = vec3(contact.WorldPosition.x, waterSample.WaterHeight, contact.WorldPosition.z);
                evt.SplashVelocity = waterVel + waterNorm * (clampedSpeed * 0.45f) + vec3(relVel.x * 0.25f, 0.0f, relVel.z * 0.25f);
                evt.ImpactSpeed = clampedSpeed;
                evt.Radius = splashRadius;
                evt.FoamIntensity = foamIntensity;
                evt.RippleAmplitude = rippleAmp;
                outEvents->push_back(evt);
            }
            ++emitted;
        }
        return emitted;
    }
}
