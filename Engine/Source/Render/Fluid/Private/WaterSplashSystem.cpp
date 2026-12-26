#include "WaterSplashSystem.h"

#include "CameraBuffer.h"
#include "Functions.h"
#include "Logger.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderTargetTypes.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "Shader.h"
#include "UnifiedWaterPipeline.h"

#include <algorithm>
#include <cmath>
#include <filesystem>

namespace Engine
{
    namespace
    {
        constexpr f32 kMaxSplashDt = 1.0f / 30.0f;
        constexpr f32 kMaxParticleTtlSeconds = 1.65f;
        constexpr std::size_t kMaxPendingReturnImpulses = 64u;

        constexpr const wchar_t* kSplashSimCSKey = L"Resources/Shader/waterSplashSimCS";
        constexpr const wchar_t* kSplashSimCSFile = L"waterSplashSimCS.cso";
        constexpr const wchar_t* kSplashVSKey = L"Resources/Shader/waterSplashVS";
        constexpr const wchar_t* kSplashVSFile = L"waterSplashVS.cso";
        constexpr const wchar_t* kSplashPSKey = L"Resources/Shader/waterSplashPS";
        constexpr const wchar_t* kSplashPSFile = L"waterSplashPS.cso";

        bool IsFiniteVec3(const vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        f32 SmoothstepF(f32 edge0, f32 edge1, f32 x) noexcept
        {
            const f32 denom = edge1 - edge0;
            if (std::abs(denom) < 1.0e-6f)
                return x >= edge1 ? 1.0f : 0.0f;
            const f32 t = std::clamp((x - edge0) / denom, 0.0f, 1.0f);
            return t * t * (3.0f - 2.0f * t);
        }

        uint32 ProcHash(uint32 x) noexcept
        {
            x ^= x >> 16u;
            x *= 0x7feb352du;
            x ^= x >> 15u;
            x *= 0x846ca68bu;
            x ^= x >> 16u;
            return x;
        }

        f32 ProcRand01(uint32 seed, uint32 salt) noexcept
        {
            return static_cast<f32>(ProcHash(seed ^ (salt * 2654435761u)) & 0x00FFFFFFu) * (1.0f / 16777216.0f);
        }

        f32 ProcHash21(int32 ix, int32 iy) noexcept
        {
            const uint32 h = ProcHash(static_cast<uint32>(ix) * 0x8da6b343u ^ static_cast<uint32>(iy) * 0xd8163841u);
            return static_cast<f32>(h & 0x00FFFFFFu) * (1.0f / 16777216.0f);
        }

        f32 ProcValueNoise2D(f32 x, f32 y) noexcept
        {
            const int32 ix = static_cast<int32>(std::floor(x));
            const int32 iy = static_cast<int32>(std::floor(y));
            const f32 fx = x - static_cast<f32>(ix);
            const f32 fy = y - static_cast<f32>(iy);
            const f32 ux = fx * fx * (3.0f - 2.0f * fx);
            const f32 uy = fy * fy * (3.0f - 2.0f * fy);
            const f32 a = ProcHash21(ix, iy);
            const f32 b = ProcHash21(ix + 1, iy);
            const f32 c = ProcHash21(ix, iy + 1);
            const f32 d = ProcHash21(ix + 1, iy + 1);
            return (a + (b - a) * ux) + ((c + (d - c) * ux) - (a + (b - a) * ux)) * uy;
        }

        uint8 FloatToByte(f32 v) noexcept
        {
            const f32 clamped = std::clamp(v, 0.0f, 1.0f);
            return static_cast<uint8>(std::lround(clamped * 255.0f));
        }

        Shader* LoadSplashShader(const wchar_t* key, const wchar_t* file, EShaderType type, const char* label)
        {
            if (!ResourceManager::IsCreated())
                return nullptr;
            auto& resources = ResourceManager::Get();
            auto handle = resources.GetResourceHandle<Shader>(key);
            if (!handle.Get())
            {
                const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
                ShaderDesc desc{};
                desc.Key = key;
                PopulateShaderDescBinaryPaths(desc, PlatformPath::GetEngineResourceRoot() / "Shader" / "bin", file, rhiType);
                desc.shaderType = type;
                handle = resources.LoadResource<Shader>(&desc);
            }
            Shader* shader = handle.Get();
            if (!shader || !shader->GetRHIShader())
            {
                ENGINE_LOG_WARN("WaterSplashSystem: shader not available ({}).", label);
                return nullptr;
            }
            return shader;
        }
    }

    WaterSplashSystem::~WaterSplashSystem()
    {
        Shutdown();
    }

    void WaterSplashSystem::GenerateProceduralFlipbook8x8(
        std::vector<uint8>& outAtlasRgba8,
        std::vector<uint8>& outFlowRgba8,
        uint32 tileSize)
    {
        const uint32 safeTile = std::clamp(tileSize, 16u, 128u);
        const uint32 gridDim = WATER_SPLASH_ATLAS_GRID_DIM;
        const uint32 totalFrames = gridDim * gridDim;
        const uint32 atlasDim = gridDim * safeTile;
        const std::size_t byteCount = static_cast<std::size_t>(atlasDim) * atlasDim * 4u;

        outAtlasRgba8.assign(byteCount, 0u);
        outFlowRgba8.assign(byteCount, 0u);

        // Precompute deterministic crown jets & satellite ballistic droplets in normalized tile space [-1, 1]^2
        struct SplashJet
        {
            f32 BaseX;
            f32 BaseY;
            f32 VelX;
            f32 VelY;
            f32 Gravity;
            f32 Radius;
            f32 BirthT;
            f32 DeathT;
            f32 Strength;
            bool IsDroplet;
        };

        constexpr uint32 kCrownJets = 14u;
        constexpr uint32 kSatelliteDroplets = 28u;
        std::array<SplashJet, kCrownJets + kSatelliteDroplets> jets{};

        for (uint32 i = 0u; i < kCrownJets; ++i)
        {
            const f32 fracIdx = (static_cast<f32>(i) + 0.5f) / static_cast<f32>(kCrownJets);
            const f32 fanAngle = (fracIdx * 2.0f - 1.0f) * 1.18f + (ProcRand01(i + 17u, 1u) - 0.5f) * 0.16f;
            const f32 speed = 0.72f + 0.48f * ProcRand01(i + 17u, 2u);
            jets[i] = SplashJet{
                std::sin(fanAngle) * 0.12f,
                -0.46f + 0.08f * ProcRand01(i + 17u, 3u),
                std::sin(fanAngle) * speed * 0.92f,
                std::cos(fanAngle) * speed * 1.65f,
                1.95f + 0.40f * ProcRand01(i + 17u, 4u),
                0.145f + 0.065f * ProcRand01(i + 17u, 5u),
                0.0f,
                0.76f + 0.22f * ProcRand01(i + 17u, 6u),
                0.95f,
                false
            };
        }

        for (uint32 i = 0u; i < kSatelliteDroplets; ++i)
        {
            const uint32 seed = 101u + i * 7u;
            const f32 fanAngle = (ProcRand01(seed, 1u) * 2.0f - 1.0f) * 1.38f;
            const f32 speed = 0.90f + 0.72f * ProcRand01(seed, 2u);
            jets[kCrownJets + i] = SplashJet{
                std::sin(fanAngle) * (0.14f + 0.12f * ProcRand01(seed, 3u)),
                -0.38f + 0.18f * ProcRand01(seed, 4u),
                std::sin(fanAngle) * speed * 0.95f,
                std::cos(fanAngle) * speed * 1.85f,
                2.35f + 0.55f * ProcRand01(seed, 5u),
                0.042f + 0.036f * ProcRand01(seed, 6u),
                0.04f + 0.22f * ProcRand01(seed, 7u),
                0.55f + 0.44f * ProcRand01(seed, 8u),
                1.05f,
                true
            };
        }

        const f32 dtFrame = 1.0f / static_cast<f32>(totalFrames - 1u);
        const f32 invTile = 1.0f / static_cast<f32>(safeTile);
        // Scale analytical per-frame UV displacement so full flow range maps cleanly into [-1, 1]
        constexpr f32 kFlowNormScale = 1.0f / 0.085f;

        for (uint32 frame = 0u; frame < totalFrames; ++frame)
        {
            const f32 t = static_cast<f32>(frame) * dtFrame;
            const uint32 tileX = frame % gridDim;
            const uint32 tileY = frame / gridDim;
            const uint32 basePx = tileX * safeTile;
            const uint32 basePy = tileY * safeTile;

            // Global crown envelope rises early, expands outward, then breaks apart
            const f32 crownEnv = SmoothstepF(0.0f, 0.14f, t) * (1.0f - SmoothstepF(0.45f, 0.96f, t));
            const f32 crownCenterY = -0.34f + 0.62f * t - 0.58f * t * t;
            const f32 crownVelY = 0.62f - 1.16f * t;
            const f32 crownRadX = 0.26f + 0.52f * std::sqrt(t);
            const f32 crownRadY = 0.22f + 0.36f * SmoothstepF(0.0f, 0.55f, t);

            for (uint32 py = 0u; py < safeTile; ++py)
            {
                const f32 cellV = (static_cast<f32>(py) + 0.5f) * invTile;
                const f32 qy = 1.0f - cellV * 2.0f; // +1 at top, -1 at bottom

                for (uint32 px = 0u; px < safeTile; ++px)
                {
                    const f32 cellU = (static_cast<f32>(px) + 0.5f) * invTile;
                    const f32 qx = cellU * 2.0f - 1.0f; // -1 left, +1 right

                    const f32 r2 = qx * qx + qy * qy;
                    const f32 borderFade = 1.0f - SmoothstepF(0.76f, 0.96f, std::sqrt(r2));

                    f32 sheetAccum = 0.0f;
                    f32 microAccum = 0.0f;
                    f32 flowSumU = 0.0f;
                    f32 flowSumV = 0.0f;
                    f32 flowWeight = 0.0f;

                    // 1. Expanding splash crown core with turbulent breakup
                    if (crownEnv > 0.005f)
                    {
                        const f32 dx = qx / (std::max)(crownRadX, 0.1f);
                        const f32 dy = (qy - crownCenterY) / (std::max)(crownRadY, 0.1f);
                        const f32 ellipseR2 = dx * dx + dy * dy;
                        if (ellipseR2 < 1.35f)
                        {
                            const f32 n1 = ProcValueNoise2D(qx * 4.2f + 3.1f, qy * 4.2f - t * 2.8f);
                            const f32 n2 = ProcValueNoise2D(qx * 9.5f - 1.7f, qy * 9.5f - t * 4.4f);
                            const f32 breakup = SmoothstepF(0.18f + t * 0.42f, 0.78f, n1 * 0.62f + n2 * 0.38f + (1.0f - ellipseR2) * 0.45f);
                            const f32 ringBias = SmoothstepF(0.05f, 0.55f, ellipseR2) * (1.0f - SmoothstepF(0.55f, 1.25f, ellipseR2));
                            const f32 coreFill = (1.0f - SmoothstepF(0.0f, 1.05f, ellipseR2)) * (1.0f - t * 0.65f);
                            const f32 crownVal = (coreFill * 0.65f + ringBias * 0.85f) * breakup * crownEnv;
                            sheetAccum += crownVal;
                            microAccum += crownVal * n2 * 0.85f;

                            const f32 expandVx = qx * (0.28f / (std::max)(std::sqrt(t) + 0.25f, 0.25f));
                            const f32 dU = (expandVx * 0.5f) * dtFrame;
                            const f32 dV = (-crownVelY * 0.5f) * dtFrame; // cellV increases downward
                            flowSumU += dU * crownVal;
                            flowSumV += dV * crownVal;
                            flowWeight += crownVal;
                        }
                    }

                    // 2. Ballistic crown jets & discrete ejected droplets
                    for (const SplashJet& j : jets)
                    {
                        if (t < j.BirthT || t > j.DeathT)
                            continue;
                        const f32 localT = t - j.BirthT;
                        const f32 lifeFrac = localT / (std::max)(j.DeathT - j.BirthT, 0.05f);
                        const f32 jx = j.BaseX + j.VelX * localT;
                        const f32 jy = j.BaseY + j.VelY * localT - 0.5f * j.Gravity * localT * localT;
                        const f32 vx = j.VelX;
                        const f32 vy = j.VelY - j.Gravity * localT;

                        const f32 dx = qx - jx;
                        const f32 dy = qy - jy;
                        const f32 curRad = j.Radius * (j.IsDroplet ? (1.0f - 0.35f * lifeFrac) : (0.72f + 0.68f * lifeFrac));
                        const f32 radSq = curRad * curRad;
                        const f32 distSq = dx * dx + dy * dy;
                        if (distSq >= radSq * 2.25f)
                            continue;

                        // Slight stretch along instantaneous velocity vector
                        const f32 vLen = std::sqrt(vx * vx + vy * vy);
                        f32 shapeD2 = distSq / (std::max)(radSq, 1.0e-5f);
                        if (vLen > 0.25f)
                        {
                            const f32 nvx = vx / vLen;
                            const f32 nvy = vy / vLen;
                            const f32 along = dx * nvx + dy * nvy;
                            const f32 perp = -dx * nvy + dy * nvx;
                            const f32 stretch = j.IsDroplet ? 1.55f : 1.35f;
                            const f32 aN = along / (curRad * stretch);
                            const f32 pN = perp / (curRad * 0.85f);
                            shapeD2 = aN * aN + pN * pN;
                        }

                        const f32 fade = SmoothstepF(0.0f, 0.14f, lifeFrac) * (1.0f - SmoothstepF(0.55f, 1.0f, lifeFrac));
                        const f32 blob = (1.0f - SmoothstepF(0.18f, 1.05f, shapeD2)) * fade * j.Strength;
                        if (blob <= 0.001f)
                            continue;

                        if (j.IsDroplet)
                        {
                            microAccum += blob * 1.15f;
                            sheetAccum += blob * 0.65f;
                        }
                        else
                        {
                            const f32 fineN = ProcValueNoise2D(qx * 7.5f + jx * 4.0f, qy * 7.5f - t * 3.5f);
                            sheetAccum += blob * (0.62f + 0.50f * fineN);
                            microAccum += blob * fineN * 0.90f;
                        }

                        const f32 dU = (vx * 0.5f) * dtFrame;
                        const f32 dV = (-vy * 0.5f) * dtFrame;
                        flowSumU += dU * blob;
                        flowSumV += dV * blob;
                        flowWeight += blob;
                    }

                    const f32 macroDensity = std::clamp(sheetAccum * borderFade, 0.0f, 1.0f);
                    const f32 microDetail = std::clamp(microAccum * borderFade, 0.0f, 1.0f);
                    const f32 alpha = std::clamp(SmoothstepF(0.08f, 0.82f, (std::max)(macroDensity, microDetail * 0.95f)) * borderFade, 0.0f, 1.0f);
                    const f32 heightLit = std::clamp(0.35f + 0.45f * (qy * 0.5f + 0.5f) + 0.25f * microDetail, 0.0f, 1.0f);

                    f32 flowU = 0.0f;
                    f32 flowV = 0.0f;
                    if (flowWeight > 1.0e-4f)
                    {
                        flowU = flowSumU / flowWeight;
                        flowV = flowSumV / flowWeight;
                    }
                    const f32 flowConf = SmoothstepF(0.02f, 0.30f, alpha);

                    const std::size_t idx = (static_cast<std::size_t>(basePy + py) * atlasDim + (basePx + px)) * 4u;
                    outAtlasRgba8[idx + 0u] = FloatToByte(macroDensity);
                    outAtlasRgba8[idx + 1u] = FloatToByte(microDetail);
                    outAtlasRgba8[idx + 2u] = FloatToByte(heightLit);
                    outAtlasRgba8[idx + 3u] = FloatToByte(alpha);

                    outFlowRgba8[idx + 0u] = FloatToByte(0.5f + 0.5f * std::clamp(flowU * kFlowNormScale, -1.0f, 1.0f));
                    outFlowRgba8[idx + 1u] = FloatToByte(0.5f + 0.5f * std::clamp(flowV * kFlowNormScale, -1.0f, 1.0f));
                    outFlowRgba8[idx + 2u] = FloatToByte(flowConf);
                    outFlowRgba8[idx + 3u] = 255u;
                }
            }
        }
    }

    void WaterSplashSystem::Configure(const WaterSplashConfig& config)
    {
        const bool wasEnabled = m_Config.Enabled;
        m_Config.Enabled = config.Enabled;
        m_Config.MaxParticles = std::clamp(config.MaxParticles, WATER_SPLASH_MIN_PARTICLES, WATER_SPLASH_MAX_PARTICLES);
        m_Config.IntensityScale = std::isfinite(config.IntensityScale) ? std::clamp(config.IntensityScale, 0.0f, 3.0f) : 1.0f;
        m_Config.OpticalFlowStrength = std::isfinite(config.OpticalFlowStrength) ? std::clamp(config.OpticalFlowStrength, 0.0f, 0.25f) : 0.085f;

        if (!m_Config.Enabled)
        {
            if (wasEnabled || HasGpuResources())
                Shutdown();
            return;
        }

        if (m_MaxParticles != m_Config.MaxParticles)
        {
            m_MaxParticles = m_Config.MaxParticles;
            m_SpawnCursor = 0u;
            m_NeedsReset = true;
            if (m_ParticleBuffer && m_AllocatedParticleCount != m_MaxParticles)
                ReleaseParticleBuffer();
        }
    }

    void WaterSplashSystem::SetEnabled(bool enabled)
    {
        if (m_Config.Enabled == enabled)
            return;
        m_Config.Enabled = enabled;
        if (!enabled)
            Shutdown();
    }

    bool WaterSplashSystem::HasActiveWork() const noexcept
    {
        if (!m_Config.Enabled)
            return false;
        return !m_PendingEmitters.empty() || m_ActiveParticleTtl > 0.0f;
    }

    void WaterSplashSystem::ClearFrameEmitters() noexcept
    {
        m_PendingEmitters.clear();
    }

    void WaterSplashSystem::PushEmitter(const WaterSplashEmitter& emitter)
    {
        if (!m_Config.Enabled)
            return;
        if (m_PendingEmitters.size() >= WATER_SPLASH_MAX_EMITTERS)
            return;
        if (!IsFiniteVec3(emitter.WorldPosition) || !IsFiniteVec3(emitter.BaseVelocity) ||
            !std::isfinite(emitter.Radius) || !std::isfinite(emitter.ImpactSpeed) ||
            !std::isfinite(emitter.WaterY) || !std::isfinite(emitter.Intensity))
            return;
        if (emitter.SpawnCount == 0u || emitter.Intensity <= 0.01f || emitter.Radius <= 0.01f)
            return;

        WaterSplashEmitter sanitized = emitter;
        sanitized.Radius = std::clamp(emitter.Radius, 0.05f, 12.0f);
        sanitized.ImpactSpeed = std::clamp(emitter.ImpactSpeed, 0.5f, 24.0f);
        sanitized.Intensity = std::clamp(emitter.Intensity, 0.05f, 2.5f);
        sanitized.SpawnCount = std::clamp(emitter.SpawnCount, 1u, m_MaxParticles / 4u);
        m_PendingEmitters.push_back(sanitized);
        m_ActiveParticleTtl = (std::max)(m_ActiveParticleTtl, kMaxParticleTtlSeconds);

        // U2-3: Queue delayed ballistic splash-ring return impulse for high-energy splashes
        if (m_PendingReturns.size() < kMaxPendingReturnImpulses && sanitized.ImpactSpeed >= 1.8f)
        {
            PendingReturnImpulse ret{};
            ret.WorldPosition = vec3(sanitized.WorldPosition.x, sanitized.WaterY, sanitized.WorldPosition.z);
            ret.Velocity = sanitized.BaseVelocity;
            ret.Radius = std::clamp(sanitized.Radius * 1.15f, 0.30f, 4.0f);
            ret.ImpactSpeed = sanitized.ImpactSpeed;
            ret.Intensity = sanitized.Intensity;
            ret.DelayRemaining = std::clamp(0.28f + sanitized.ImpactSpeed * 0.045f, 0.28f, 0.75f);
            m_PendingReturns.push_back(ret);
        }
    }

    void WaterSplashSystem::PushWaterfallImpact(const vec3& worldPos, f32 radius, f32 impactSpeed, f32 waterY, f32 intensity)
    {
        if (!m_Config.Enabled || impactSpeed < 1.2f || intensity <= 0.01f)
            return;
        WaterSplashEmitter em{};
        em.WorldPosition = vec3(worldPos.x, (std::max)(worldPos.y, waterY + 0.04f), worldPos.z);
        em.Radius = std::clamp(radius, 0.25f, 6.0f);
        em.BaseVelocity = vec3(0.0f, std::clamp(impactSpeed * 0.28f, 1.2f, 4.5f), 0.0f);
        em.ImpactSpeed = impactSpeed;
        em.WaterY = waterY;
        em.Intensity = intensity;
        em.SpawnCount = static_cast<uint32>(std::clamp(impactSpeed * 4.5f * intensity, 6.0f, 64.0f));
        em.Source = EWaterSplashSource::WaterfallImpact;
        PushEmitter(em);
    }

    void WaterSplashSystem::PushBuoyancyEntry(const vec3& worldPos, const vec3& velocity, f32 radius, f32 submergedRatio, f32 waterY)
    {
        if (!m_Config.Enabled || !IsFiniteVec3(velocity) || submergedRatio <= 0.02f)
            return;
        const f32 speed = glm::length(velocity);
        const f32 downSpeed = (std::max)(-velocity.y, 0.0f);
        const f32 energySpeed = (std::max)(speed * 0.85f, downSpeed * 1.35f);
        if (energySpeed < 1.1f)
            return;

        WaterSplashEmitter em{};
        em.WorldPosition = vec3(worldPos.x, waterY + 0.05f, worldPos.z);
        em.Radius = std::clamp(radius * 0.95f, 0.20f, 5.0f);
        em.BaseVelocity = vec3(velocity.x * 0.45f, std::clamp(energySpeed * 0.55f, 1.0f, 4.8f), velocity.z * 0.45f);
        em.ImpactSpeed = energySpeed;
        em.WaterY = waterY;
        em.Intensity = std::clamp(submergedRatio * 1.2f * (energySpeed / 4.5f), 0.25f, 1.8f);
        em.SpawnCount = static_cast<uint32>(std::clamp(energySpeed * 4.0f * (0.6f + submergedRatio), 4.0f, 48.0f));
        em.Source = EWaterSplashSource::BuoyancyEntry;
        PushEmitter(em);
    }

    void WaterSplashSystem::PushCharacterImpact(const vec3& worldPos, const vec3& velocity, f32 radius, f32 waterY, f32 strength)
    {
        if (!m_Config.Enabled || !IsFiniteVec3(velocity) || strength <= 0.02f)
            return;
        const f32 speed = glm::length(velocity);
        if (speed < 0.85f)
            return;

        WaterSplashEmitter em{};
        em.WorldPosition = vec3(worldPos.x, waterY + 0.06f, worldPos.z);
        em.Radius = std::clamp(radius, 0.18f, 3.0f);
        em.BaseVelocity = vec3(velocity.x * 0.60f, std::clamp(speed * 0.52f + 0.8f, 1.0f, 4.4f), velocity.z * 0.60f);
        em.ImpactSpeed = speed * 1.15f;
        em.WaterY = waterY;
        em.Intensity = std::clamp(strength * (speed / 3.5f), 0.25f, 1.6f);
        em.SpawnCount = static_cast<uint32>(std::clamp(speed * 3.8f * strength, 4.0f, 40.0f));
        em.Source = EWaterSplashSource::CharacterDynamic;
        PushEmitter(em);
    }

    void WaterSplashSystem::PushShorelineSurf(const vec3& worldPos, const vec2& shoreNormalXZ, f32 waveHeight, f32 waterY, f32 intensity)
    {
        if (!m_Config.Enabled || waveHeight < 0.08f || intensity <= 0.02f)
            return;
        const f32 nLen = glm::length(shoreNormalXZ);
        const vec2 outN = (std::isfinite(nLen) && nLen > 1.0e-4f) ? (shoreNormalXZ / nLen) : vec2(0.0f, 1.0f);

        WaterSplashEmitter em{};
        em.WorldPosition = vec3(worldPos.x, waterY + 0.05f, worldPos.z);
        em.Radius = std::clamp(0.45f + waveHeight * 1.4f, 0.35f, 3.5f);
        em.BaseVelocity = vec3(outN.x * (0.8f + waveHeight * 1.4f), 1.1f + waveHeight * 2.2f, outN.y * (0.8f + waveHeight * 1.4f));
        em.ImpactSpeed = 1.6f + waveHeight * 4.5f;
        em.WaterY = waterY;
        em.Intensity = std::clamp(intensity * (0.5f + waveHeight), 0.20f, 1.6f);
        em.SpawnCount = static_cast<uint32>(std::clamp((3.0f + waveHeight * 16.0f) * intensity, 4.0f, 32.0f));
        em.Source = EWaterSplashSource::ShorelineSurf;
        PushEmitter(em);
    }

    uint32 WaterSplashSystem::CollectFromWakeSources(std::span<const vec4> packedWakeSources, uint32 sourceCount, f32 waterY)
    {
        if (!m_Config.Enabled || sourceCount == 0u || packedWakeSources.size() < 3u)
            return 0u;
        const uint32 maxFromSpan = static_cast<uint32>(packedWakeSources.size() / 3u);
        const uint32 count = (std::min)(sourceCount, maxFromSpan);
        uint32 emitted = 0u;
        for (uint32 i = 0u; i < count; ++i)
        {
            const vec4& posRadSub = packedWakeSources[i * 3u + 0u];
            const vec4& velDraftRel = packedWakeSources[i * 3u + 1u];
            const f32 relSpeed = velDraftRel.w;
            const f32 submerged = posRadSub.w;
            if (!std::isfinite(relSpeed) || relSpeed < 1.25f || submerged <= 0.02f)
                continue;
            const vec3 worldPos(posRadSub.x, waterY, posRadSub.y);
            const vec3 vel(velDraftRel.x, 0.0f, velDraftRel.y);
            PushBuoyancyEntry(worldPos, vel, (std::max)(posRadSub.z, 0.25f), submerged, waterY);
            ++emitted;
        }
        return emitted;
    }

    bool WaterSplashSystem::EnsureComputePipeline()
    {
        if (m_SimPipeline)
            return true;
        if (m_PipelinesUnavailable)
            return false;

        const auto* rhi = Renderer::IsCreated() ? Renderer::Get().GetRHI() : nullptr;
        if (!rhi || !rhi->GetCapabilities().SupportsCompute)
        {
            m_PipelinesUnavailable = true;
            return false;
        }

        Shader* cs = LoadSplashShader(kSplashSimCSKey, kSplashSimCSFile, EShaderType::Compute, "waterSplashSimCS");
        if (!cs)
        {
            m_PipelinesUnavailable = true;
            return false;
        }
        RHIPipelineDesc desc{};
        desc.pipelineType = EPipelineType::Compute;
        desc.computeShader = cs->GetRHIShader();
        m_SimPipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
        if (!m_SimPipeline)
        {
            m_PipelinesUnavailable = true;
            return false;
        }
        return true;
    }

    bool WaterSplashSystem::EnsureDrawPipeline(ETextureFormat colorFormat)
    {
        if (m_DrawPipeline && m_DrawPipelineFormat == colorFormat && m_LinearClampSampler && m_PointClampSampler)
            return true;
        if (m_PipelinesUnavailable)
            return false;

        Shader* vs = LoadSplashShader(kSplashVSKey, kSplashVSFile, EShaderType::Vertex, "waterSplashVS");
        Shader* ps = LoadSplashShader(kSplashPSKey, kSplashPSFile, EShaderType::Fragment, "waterSplashPS");
        if (!vs || !ps)
        {
            m_PipelinesUnavailable = true;
            return false;
        }

        RHIPipelineDesc desc{};
        desc.pipelineType = EPipelineType::Graphics;
        desc.vertexShader = vs->GetRHIShader();
        desc.pixelShader = ps->GetRHIShader();
        desc.colorAttachmentCount = 1u;
        desc.colorAttachmentFormats[0] = colorFormat;
        desc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
        desc.depthStencilState.depthTestEnable = false;
        desc.depthStencilState.depthWriteEnable = false;
        desc.topology = ETopology::TriangleList;
        desc.cullMode = ECullMode::None;
        desc.blendState = BlendState(EBlendMode::AlphaBlend);
        m_DrawPipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
        if (!m_DrawPipeline)
        {
            m_PipelinesUnavailable = true;
            return false;
        }
        m_DrawPipelineFormat = colorFormat;

        if (!m_LinearClampSampler)
        {
            SamplerDesc linearDesc{};
            linearDesc.MinFilter = ESamplerFilter::Linear;
            linearDesc.MagFilter = ESamplerFilter::Linear;
            linearDesc.MipFilter = ESamplerFilter::Linear;
            linearDesc.AddressU = ESamplerAddressMode::Clamp;
            linearDesc.AddressV = ESamplerAddressMode::Clamp;
            linearDesc.AddressW = ESamplerAddressMode::Clamp;
            m_LinearClampSampler = SamplerManager::Get().GetOrCreateSampler(linearDesc);
        }
        if (!m_PointClampSampler)
        {
            SamplerDesc pointDesc{};
            pointDesc.MinFilter = ESamplerFilter::Point;
            pointDesc.MagFilter = ESamplerFilter::Point;
            pointDesc.MipFilter = ESamplerFilter::Point;
            pointDesc.AddressU = ESamplerAddressMode::Clamp;
            pointDesc.AddressV = ESamplerAddressMode::Clamp;
            pointDesc.AddressW = ESamplerAddressMode::Clamp;
            m_PointClampSampler = SamplerManager::Get().GetOrCreateSampler(pointDesc);
        }

        return m_DrawPipeline != nullptr && m_LinearClampSampler != nullptr && m_PointClampSampler != nullptr;
    }

    bool WaterSplashSystem::EnsureParticleBuffer(RHI* rhi)
    {
        if (!rhi)
            return false;
        if (m_ParticleBuffer && m_AllocatedParticleCount == m_MaxParticles)
            return true;

        ReleaseParticleBuffer();
        const uint32 bufBytes = m_MaxParticles * static_cast<uint32>(sizeof(GpuSplashParticle));
        m_ParticleBuffer = rhi->CreateBuffer(nullptr, bufBytes, sizeof(GpuSplashParticle), ERHIBufferType::Storage);
        if (!m_ParticleBuffer)
        {
            ENGINE_LOG_ERROR("WaterSplashSystem: failed to allocate particle storage buffer ({} particles).", m_MaxParticles);
            return false;
        }
        m_AllocatedParticleCount = m_MaxParticles;
        m_SpawnCursor = 0u;
        m_NeedsReset = true;
        return true;
    }

    bool WaterSplashSystem::EnsureFlipbookTextures(RHI* rhi)
    {
        if (!m_Config.Enabled || !rhi)
            return false;

        if (GetSplashAtlasTexture() && GetSplashFlowMapTexture())
            return true;

        // 1. Check optional authored 8x8 disk assets first
        if (!m_DiskFlipbooksChecked && ResourceManager::IsCreated())
        {
            m_DiskFlipbooksChecked = true;
            auto tryLoadDisk = [](const wchar_t* key, const char* fileName) -> ResourceHandle<Texture>
            {
                const auto diskPath = PlatformPath::GetEngineResourceRoot() / "Texture" / "Water" / fileName;
                if (!std::filesystem::exists(diskPath))
                    return {};
                auto& resources = ResourceManager::Get();
                auto handle = resources.GetResourceHandle<Texture>(key);
                if (!handle.Get())
                {
                    TextureCreateDesc desc{};
                    desc.Key = key;
                    desc.Path = diskPath.wstring();
                    desc.generateMips = false;
                    desc.sRGB = false;
                    handle = resources.LoadResource<Texture>(&desc);
                }
                if (Texture* tex = handle.Get())
                    static_cast<void>(tex->EnsureResident());
                return handle;
            };
            m_DiskAtlasTex = tryLoadDisk(L"Engine://Texture/Water/WaterSplash8x8Atlas.png", "WaterSplash8x8Atlas.png");
            m_DiskFlowTex = tryLoadDisk(L"Engine://Texture/Water/WaterSplash8x8Flow.png", "WaterSplash8x8Flow.png");
        }

        if (GetSplashAtlasTexture() && GetSplashFlowMapTexture())
            return true;

        // 2. Built-in procedural 8x8 Optical Flow fallback atlas generator (zero missing art assets)
        if (!m_ProceduralAtlasTex || !m_ProceduralFlowTex)
        {
            std::vector<uint8> atlasBytes;
            std::vector<uint8> flowBytes;
            GenerateProceduralFlipbook8x8(atlasBytes, flowBytes, WATER_SPLASH_ATLAS_TILE_SIZE);

            RHITextureDesc texDesc{};
            texDesc.width = WATER_SPLASH_ATLAS_RESOLUTION;
            texDesc.height = WATER_SPLASH_ATLAS_RESOLUTION;
            texDesc.depth = 1u;
            texDesc.mipLevels = 1u;
            texDesc.arraySize = 1u;
            texDesc.dimension = ETextureDimension::Texture2D;
            texDesc.format = ETextureFormat::R8G8B8A8_UNORM;
            texDesc.usage = ETextureUsage::Sampler;
            texDesc.sRGB = false;

            if (!m_ProceduralAtlasTex)
            {
                m_ProceduralAtlasTex = rhi->CreateTexture(texDesc);
                if (m_ProceduralAtlasTex)
                {
                    RHITextureDesc upload = texDesc;
                    upload.data = atlasBytes.data();
                    upload.dataSize = static_cast<uint32>(atlasBytes.size());
                    if (IsFailure(rhi->UploadTextureData(m_ProceduralAtlasTex, upload)))
                        Safe_Release(m_ProceduralAtlasTex);
                }
            }
            if (!m_ProceduralFlowTex)
            {
                m_ProceduralFlowTex = rhi->CreateTexture(texDesc);
                if (m_ProceduralFlowTex)
                {
                    RHITextureDesc upload = texDesc;
                    upload.data = flowBytes.data();
                    upload.dataSize = static_cast<uint32>(flowBytes.size());
                    if (IsFailure(rhi->UploadTextureData(m_ProceduralFlowTex, upload)))
                        Safe_Release(m_ProceduralFlowTex);
                }
            }

            if (m_ProceduralAtlasTex && m_ProceduralFlowTex)
            {
                ENGINE_LOG_INFO("WaterSplashSystem: generated built-in procedural 8x8 Optical Flow splash atlas ({}x{}).",
                    WATER_SPLASH_ATLAS_RESOLUTION, WATER_SPLASH_ATLAS_RESOLUTION);
            }
        }

        return GetSplashAtlasTexture() != nullptr;
    }

    bool WaterSplashSystem::PrepareGpuResources(RHI* rhi)
    {
        if (!HasActiveWork() || !rhi)
            return false;
        if (!EnsureParticleBuffer(rhi))
            return false;
        (void)EnsureFlipbookTextures(rhi);
        return true;
    }

    bool WaterSplashSystem::Simulate(RHI* rhi, f32 dt, f32 elapsedTime, const vec3& worldWindVelocity)
    {
        if (!HasActiveWork())
            return false;
        if (!rhi || !EnsureComputePipeline() || !EnsureParticleBuffer(rhi))
            return false;

        const f32 safeDt = (std::isfinite(dt) && dt > 0.0f) ? std::clamp(dt, 0.0f, kMaxSplashDt) : 0.0f;
        const vec3 safeWind = IsFiniteVec3(worldWindVelocity) ? worldWindVelocity : vec3(0.0f);
        const f32 safeElapsed = std::isfinite(elapsedTime) ? elapsedTime : 0.0f;
        const uint32 groups = (m_MaxParticles + WATER_SPLASH_WORKGROUP_SIZE - 1u) / WATER_SPLASH_WORKGROUP_SIZE;

        if (m_NeedsReset)
        {
            WaterSplashSimParamsGPU resetParams{};
            resetParams.WindAndDeltaTime = vec4(safeWind, 0.0f);
            resetParams.TimeGravityDragReset = vec4(safeElapsed, -9.81f, 0.75f, 1.0f);
            resetParams.MaxParticles = m_MaxParticles;
            resetParams.FrameSeed = static_cast<uint32>(++m_FrameCounter);
            const bool resetOk =
                IsSuccess(rhi->BindPipeline(m_SimPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&resetParams, sizeof(resetParams), 2u)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(m_ParticleBuffer, 0u)) &&
                IsSuccess(rhi->Dispatch(groups, 1u, 1u)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_ParticleBuffer));
            if (!resetOk)
                return false;
            m_NeedsReset = false;
            m_SpawnCursor = 0u;
            if (m_PendingEmitters.empty())
            {
                return IsSuccess(rhi->TransitionStorageBufferToShaderRead(m_ParticleBuffer));
            }
        }

        WaterSplashSimParamsGPU params{};
        params.WindAndDeltaTime = vec4(safeWind, safeDt);
        params.TimeGravityDragReset = vec4(safeElapsed, -9.81f, 0.75f, 0.0f);
        params.MaxParticles = m_MaxParticles;
        params.SpawnStart = m_SpawnCursor;
        params.FrameSeed = static_cast<uint32>(++m_FrameCounter);
        params.Flags = 0u;

        uint32 totalSpawn = 0u;
        uint32 emitterCount = 0u;
        if (!m_PendingEmitters.empty())
        {
            const uint32 maxBudgetPerFrame = (std::max)(m_MaxParticles / 2u, 64u);
            for (const auto& em : m_PendingEmitters)
            {
                if (emitterCount >= WATER_SPLASH_MAX_EMITTERS || totalSpawn >= maxBudgetPerFrame)
                    break;
                const uint32 spawn = (std::min)(em.SpawnCount, maxBudgetPerFrame - totalSpawn);
                if (spawn == 0u)
                    continue;
                totalSpawn += spawn;
                auto& dst = params.Emitters[emitterCount++];
                dst.PosAndRadius = vec4(em.WorldPosition, em.Radius);
                dst.VelAndWaterY = vec4(em.BaseVelocity, em.WaterY);
                dst.SpeedIntensitySourceEnd = vec4(
                    em.ImpactSpeed,
                    em.Intensity,
                    static_cast<f32>(static_cast<uint32>(em.Source)),
                    static_cast<f32>(totalSpawn));
            }
        }
        params.TotalSpawnCount = totalSpawn;
        params.EmitterCount = emitterCount;

        const bool ok =
            IsSuccess(rhi->BindPipeline(m_SimPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2u)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_ParticleBuffer, 0u)) &&
            IsSuccess(rhi->Dispatch(groups, 1u, 1u)) &&
            IsSuccess(rhi->TransitionStorageBufferToShaderRead(m_ParticleBuffer));

        if (ok)
        {
            if (totalSpawn > 0u)
            {
                m_SpawnCursor = (m_SpawnCursor + totalSpawn) % m_MaxParticles;
                m_ActiveParticleTtl = kMaxParticleTtlSeconds;
            }
            else if (safeDt > 0.0f)
            {
                m_ActiveParticleTtl = (std::max)(m_ActiveParticleTtl - safeDt, 0.0f);
            }
        }

        m_PendingEmitters.clear();
        return ok;
    }

    bool WaterSplashSystem::Render(RHI* rhi, const WaterSplashDrawContext& ctx)
    {
        if (!m_Config.Enabled || m_ActiveParticleTtl <= 0.0f || !rhi || !m_ParticleBuffer || !ctx.Camera)
            return false;
        if (!EnsureDrawPipeline(ctx.ColorFormat))
            return false;

        RHITexture* atlasTex = GetSplashAtlasTexture();
        RHITexture* flowTex = GetSplashFlowMapTexture();

        bool waterLightingBound = false;
        bool boundPrefiltered = false;
        bool boundSkyView = false;
        if (ctx.WaterLightingData && ctx.WaterLightingSize > 0u &&
            IsSuccess(rhi->BindConstantBuffer(ctx.WaterLightingData, ctx.WaterLightingSize, 3u)))
        {
            waterLightingBound = true;
            if (ctx.PrefilteredEnvMap &&
                IsSuccess(rhi->BindTextureSampler(ctx.PrefilteredEnvMap, m_PointClampSampler, MAX_MATERIAL_TEXTURE_SLOTS + 11u)))
            {
                boundPrefiltered = true;
            }
            if (ctx.SkyViewLut &&
                IsSuccess(rhi->BindTextureSampler(ctx.SkyViewLut, m_PointClampSampler, MAX_MATERIAL_TEXTURE_SLOTS + 14u)))
            {
                boundSkyView = true;
            }
        }

        const bool depthBound = ctx.SceneDepth &&
            IsSuccess(rhi->BindTextureSampler(ctx.SceneDepth, m_PointClampSampler, MAX_MATERIAL_TEXTURE_SLOTS + 4u));
        const bool atlasBound = atlasTex && IsSuccess(rhi->BindTextureSampler(atlasTex, m_LinearClampSampler, 0u));
        const bool flowBound = flowTex && IsSuccess(rhi->BindTextureSampler(flowTex, m_LinearClampSampler, 1u));

        WaterSplashRenderParamsGPU renderParams{};
        renderParams.AbsorptionAndBackscatter = ctx.AbsorptionAndBackscatter;
        renderParams.FogSettings = ctx.FogSettings;
        const f32 scatterEncoded = 2.0f + (std::max)(ctx.SunScattering, 0.0f);
        renderParams.FogColorAndWaterFlag = vec4(ctx.FogColor, waterLightingBound ? scatterEncoded : -scatterEncoded);
        renderParams.SunDirAndIntensity = vec4(ctx.SunDirection, (std::max)(ctx.SunIntensity, 0.0f));
        renderParams.SunColorAndFlags = vec4(ctx.SunColor, depthBound ? 1.0f : 0.0f);
        renderParams.FlipbookParams = vec4(
            static_cast<f32>(WATER_SPLASH_ATLAS_GRID_DIM),
            flowBound ? m_Config.OpticalFlowStrength : 0.0f,
            m_Config.IntensityScale,
            atlasBound ? 1.0f : 0.0f);

        const bool ok =
            IsSuccess(rhi->BindPipeline(m_DrawPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(ctx.Camera, sizeof(CameraBuffer), 0u)) &&
            IsSuccess(rhi->BindConstantBuffer(&renderParams, sizeof(renderParams), 2u)) &&
            IsSuccess(rhi->BindInstanceBuffer(m_ParticleBuffer, 0u)) &&
            IsSuccess(rhi->Draw(m_MaxParticles * 6u));

        // Clean up temporary texture slot bindings
        if (atlasBound)
            (void)rhi->BindTexture(nullptr, 0u);
        if (flowBound)
            (void)rhi->BindTexture(nullptr, 1u);
        if (depthBound)
            (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 4u);
        if (boundPrefiltered)
            (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 11u);
        if (boundSkyView)
            (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 14u);

        return ok;
    }

    uint32 WaterSplashSystem::CollectReturnImpulses(f32 dt, std::vector<WaterSplashEvent>& outEvents)
    {
        if (!m_Config.Enabled || m_PendingReturns.empty())
            return 0u;
        const f32 safeDt = (std::isfinite(dt) && dt > 0.0f) ? std::clamp(dt, 0.0f, kMaxSplashDt) : 0.0f;
        uint32 emitted = 0u;
        for (auto it = m_PendingReturns.begin(); it != m_PendingReturns.end(); )
        {
            it->DelayRemaining -= safeDt;
            if (it->DelayRemaining <= 0.0f)
            {
                WaterSplashEvent ev{};
                ev.WorldPosition = it->WorldPosition;
                ev.SplashVelocity = vec3(it->Velocity.x * 0.25f, -it->ImpactSpeed * 0.45f, it->Velocity.z * 0.25f);
                ev.ImpactSpeed = it->ImpactSpeed * 0.55f;
                ev.Radius = it->Radius;
                ev.FoamIntensity = std::clamp(it->Intensity * 0.55f, 0.10f, 1.0f);
                ev.RippleAmplitude = std::clamp(it->ImpactSpeed * 0.018f * it->Intensity, 0.01f, 0.22f);
                outEvents.push_back(ev);
                ++emitted;
                it = m_PendingReturns.erase(it);
            }
            else
            {
                ++it;
            }
        }
        return emitted;
    }

    void WaterSplashSystem::ResetParticles() noexcept
    {
        m_PendingEmitters.clear();
        m_PendingReturns.clear();
        m_SpawnCursor = 0u;
        m_ActiveParticleTtl = 0.0f;
        m_NeedsReset = true;
    }

    void WaterSplashSystem::ReleaseParticleBuffer()
    {
        Safe_Release(m_ParticleBuffer);
        m_AllocatedParticleCount = 0u;
        m_SpawnCursor = 0u;
        m_NeedsReset = true;
    }

    void WaterSplashSystem::ReleaseFlipbookTextures()
    {
        Safe_Release(m_ProceduralAtlasTex);
        Safe_Release(m_ProceduralFlowTex);
        m_DiskAtlasTex = {};
        m_DiskFlowTex = {};
        m_DiskFlipbooksChecked = false;
    }

    void WaterSplashSystem::Shutdown()
    {
        ReleaseParticleBuffer();
        ReleaseFlipbookTextures();
        m_PendingEmitters.clear();
        m_PendingReturns.clear();
        m_ActiveParticleTtl = 0.0f;
        m_SimPipeline = nullptr;
        m_DrawPipeline = nullptr;
        m_DrawPipelineFormat = ETextureFormat::UNKNOWN;
        m_LinearClampSampler = nullptr;
        m_PointClampSampler = nullptr;
        m_PipelinesUnavailable = false;
    }

    RHITexture* WaterSplashSystem::GetSplashAtlasTexture() const noexcept
    {
        if (const Texture* tex = m_DiskAtlasTex.Get(); tex && tex->GetRHITexture())
            return tex->GetRHITexture();
        return m_ProceduralAtlasTex;
    }

    RHITexture* WaterSplashSystem::GetSplashFlowMapTexture() const noexcept
    {
        if (const Texture* tex = m_DiskFlowTex.Get(); tex && tex->GetRHITexture())
            return tex->GetRHITexture();
        return m_ProceduralFlowTex;
    }

    uint32 WaterSplashSystem::GetSplashAtlasBindlessIndex(RHI* rhi) const
    {
        if (!rhi)
            return RHI::INVALID_BINDLESS_INDEX;
        RHITexture* tex = GetSplashAtlasTexture();
        return tex ? rhi->GetBindlessIndex(tex) : RHI::INVALID_BINDLESS_INDEX;
    }

    uint32 WaterSplashSystem::GetSplashFlowMapBindlessIndex(RHI* rhi) const
    {
        if (!rhi)
            return RHI::INVALID_BINDLESS_INDEX;
        RHITexture* tex = GetSplashFlowMapTexture();
        return tex ? rhi->GetBindlessIndex(tex) : RHI::INVALID_BINDLESS_INDEX;
    }
}
