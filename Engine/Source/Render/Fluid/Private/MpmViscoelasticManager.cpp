#include "MpmViscoelasticManager.h"

#include "ConsoleRegistry.h"
#include "FlagComponent.h"
#include "Logger.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RHIBuffer.h"
#include "RHITexture.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "SamplerManager.h"
#include "Shader.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <cmath>

namespace Engine
{
    namespace
    {
        constexpr f32 kMpmPi = 3.14159265358979323846f;
        constexpr f32 kMpmMaxFrameDt = 1.0f / 30.0f;
        constexpr f32 kMpmMaxSubDt = 0.0022f;
        constexpr uint32 kMpmMinSubsteps = 5u;
        constexpr uint32 kMpmMaxSubsteps = 9u;
        constexpr f32 kMpmStatsScale = 1024.0f;

        bool MpmIsFiniteVec3(const vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        Shader* LoadMpmShader(const wchar_t* key, const wchar_t* file, EShaderType type)
        {
            auto& rm = ResourceManager::Get();
            auto handle = rm.GetResourceHandle<Shader>(key);
            if (!handle.Get())
            {
                const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
                ShaderDesc desc{};
                desc.Key = key;
                PopulateShaderDescBinaryPaths(desc, PlatformPath::GetEngineResourceRoot() / "Shader" / "bin", file, rhiType);
                desc.shaderType = type;
                handle = rm.LoadResource<Shader>(&desc);
            }
            Shader* shader = handle.Get();
            if (!shader || !shader->GetRHIShader())
            {
                ENGINE_LOG_ERROR("MpmViscoelastic shader unavailable: {}", Unicode::WideToUtf8(file));
                return nullptr;
            }
            return shader;
        }

        RHIPipeline* CreateMpmComputePipeline(const wchar_t* key, const wchar_t* file)
        {
            Shader* cs = LoadMpmShader(key, file, EShaderType::Compute);
            if (!cs) return nullptr;
            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Compute;
            desc.computeShader = cs->GetRHIShader();
            return PipelineManager::Get().GetOrCreatePipeline(desc);
        }

        RHIPipeline* CreateMpmCompositePipeline()
        {
            auto& rm = ResourceManager::Get();
            auto vsHandle = rm.GetResourceHandle<Shader>(L"FullscreenQuadVS");
            Shader* vs = vsHandle.Get();
            if (!vs || !vs->GetRHIShader())
                vs = LoadMpmShader(L"MpmFullscreenQuadVS", L"fullscreenQuadVS", EShaderType::Vertex);
            Shader* ps = LoadMpmShader(L"MpmCompositePS", L"mpmCompositePS", EShaderType::Fragment);
            if (!vs || !vs->GetRHIShader() || !ps || !ps->GetRHIShader())
                return nullptr;

            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Graphics;
            desc.vertexShader = vs->GetRHIShader();
            desc.pixelShader = ps->GetRHIShader();
            desc.colorAttachmentCount = 1u;
            desc.colorAttachmentFormats[0] = ETextureFormat::R16G16B16A16_FLOAT;
            desc.depthStencilAttachmentFormat = ETextureFormat::UNKNOWN;
            desc.depthStencilState.depthTestEnable = false;
            desc.depthStencilState.depthWriteEnable = false;
            desc.topology = ETopology::TriangleList;
            desc.cullMode = ECullMode::None;
            desc.blendState = BlendState(EBlendMode::AlphaBlend);
            return PipelineManager::Get().GetOrCreatePipeline(desc);
        }

        uint32 PopulateMpmWorldObstacles(
            MpmSimParamsGpu& params,
            entt::entity ownerEntity,
            entt::entity ignoreEntity,
            const vec3& gridCenter,
            f32 halfSpan,
            const std::vector<PbfWorldObstacle>& worldObstacles) noexcept
        {
            params.ObstacleCount = 0u;
            if (worldObstacles.empty()) return 0u;

            struct Candidate
            {
                MpmObstacleGpu Data;
                f32 DistSq;
            };
            std::vector<Candidate> candidates;
            candidates.reserve(worldObstacles.size());

            for (const auto& src : worldObstacles)
            {
                if (src.Owner != entt::null && (src.Owner == ownerEntity || src.Owner == ignoreEntity))
                    continue;
                if (!MpmIsFiniteVec3(src.WorldCenter) || !MpmIsFiniteVec3(src.WorldExtents))
                    continue;

                const f32 boundR = (src.ShapeType == PBF_OBSTACLE_SPHERE)
                    ? src.WorldExtents.x
                    : (src.ShapeType == PBF_OBSTACLE_CAPSULE ? (src.WorldExtents.x + src.WorldExtents.y) : glm::length(src.WorldExtents));
                const vec3 rel = src.WorldCenter - gridCenter;
                const f32 reach = halfSpan + boundR + params.GridCellSize * 3.0f;
                if (std::abs(rel.x) > reach || std::abs(rel.y) > reach || std::abs(rel.z) > reach)
                    continue;

                MpmObstacleGpu dst{};
                dst.WorldToObsRow0 = vec4(src.WorldAxisX, -glm::dot(src.WorldAxisX, src.WorldCenter));
                dst.WorldToObsRow1 = vec4(src.WorldAxisY, -glm::dot(src.WorldAxisY, src.WorldCenter));
                dst.WorldToObsRow2 = vec4(src.WorldAxisZ, -glm::dot(src.WorldAxisZ, src.WorldCenter));
                dst.ExtentsAndType = vec4(src.WorldExtents, static_cast<f32>(src.ShapeType));
                const vec3 vel = MpmIsFiniteVec3(src.WorldVelocity) ? src.WorldVelocity : vec3(0.0f);
                dst.VelocityAndFriction = vec4(vel, std::clamp(src.Friction, 0.05f, 1.0f));

                // 장애물 표면까지 근사 거리 기준 우선 정렬 (바닥/근접 벽 우선 포함)
                const vec3 q(
                    glm::dot(src.WorldAxisX, gridCenter) + dst.WorldToObsRow0.w,
                    glm::dot(src.WorldAxisY, gridCenter) + dst.WorldToObsRow1.w,
                    glm::dot(src.WorldAxisZ, gridCenter) + dst.WorldToObsRow2.w);
                const vec3 excess = glm::max(glm::abs(q) - src.WorldExtents, vec3(0.0f));
                candidates.push_back({ dst, glm::dot(excess, excess) });
            }

            std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.DistSq < b.DistSq; });
            const uint32 count = std::min<uint32>(static_cast<uint32>(candidates.size()), MPM_MAX_OBSTACLES);
            for (uint32 i = 0u; i < count; ++i)
                params.Obstacles[i] = candidates[i].Data;
            params.ObstacleCount = count;
            return count;
        }
    }

    std::vector<entt::entity> SelectActiveMpmViscoelasticEntities(
        const entt::registry& registry,
        const vec3& cameraPosition,
        uint32 maxCount)
    {
        struct Entry { entt::entity Entity; f32 DistSq; };
        std::vector<Entry> list;
        for (auto [entity, mpm] : registry.view<const MpmViscoelasticComponent>().each())
        {
            if (!mpm.IsEnabled) continue;
            if (const auto* flags = registry.try_get<FlagComponent>(entity))
                if (!flags->IsActiveInHierarchy() || HasFlag(flags->effectiveFlags, EEntityFlag::Dead))
                    continue;
            const vec3 ref = mpm.HasValidTelemetry ? mpm.LiveCenterOfMass : mpm.SpawnCenterWorld;
            const vec3 diff = ref - cameraPosition;
            list.push_back({ entity, glm::dot(diff, diff) });
        }
        std::sort(list.begin(), list.end(), [](const Entry& a, const Entry& b) { return a.DistSq < b.DistSq; });
        std::vector<entt::entity> out;
        const size_t n = std::min<size_t>(list.size(), maxCount);
        out.reserve(n);
        for (size_t i = 0; i < n; ++i) out.push_back(list[i].Entity);
        return out;
    }

    MpmViscoelasticManager::~MpmViscoelasticManager()
    {
        Shutdown();
    }

    bool MpmViscoelasticManager::EnsurePipelines()
    {
        if (m_PipelinesUnavailable) return false;
        if (m_InitPipeline && m_GridClearPipeline && m_P2GPipeline && m_GridUpdatePipeline &&
            m_G2PPipeline && m_SsfrClearPipeline && m_SsfrSplatPipeline && m_SsfrSmoothPipeline &&
            m_CompositePipeline)
            return true;

        m_InitPipeline = CreateMpmComputePipeline(L"MpmInitCS", L"mpmInitCS");
        m_GridClearPipeline = CreateMpmComputePipeline(L"MpmGridClearCS", L"mpmGridClearCS");
        m_P2GPipeline = CreateMpmComputePipeline(L"MpmP2GCS", L"mpmP2GCS");
        m_GridUpdatePipeline = CreateMpmComputePipeline(L"MpmGridUpdateCS", L"mpmGridUpdateCS");
        m_G2PPipeline = CreateMpmComputePipeline(L"MpmG2PCS", L"mpmG2PCS");
        m_SsfrClearPipeline = CreateMpmComputePipeline(L"MpmSsfrClearCS", L"mpmSsfrClearCS");
        m_SsfrSplatPipeline = CreateMpmComputePipeline(L"MpmSsfrSplatCS", L"mpmSsfrSplatCS");
        m_SsfrSmoothPipeline = CreateMpmComputePipeline(L"MpmSsfrSmoothCS", L"mpmSsfrSmoothCS");
        m_CompositePipeline = CreateMpmCompositePipeline();

        if (!m_InitPipeline || !m_GridClearPipeline || !m_P2GPipeline || !m_GridUpdatePipeline ||
            !m_G2PPipeline || !m_SsfrClearPipeline || !m_SsfrSplatPipeline || !m_SsfrSmoothPipeline ||
            !m_CompositePipeline)
        {
            m_PipelinesUnavailable = true;
            return false;
        }
        return true;
    }

    bool MpmViscoelasticManager::EnsureSlotBuffers(RHI* rhi, VolumeSlot& slot, uint32 particleCount)
    {
        const uint32 clampedCount = std::clamp(particleCount, 1024u, 16384u);
        if (slot.IsAllocated() && slot.ParticleCapacity == clampedCount)
            return true;

        ReleaseSlotBuffers(slot);

        const uint32 particleBytes = clampedCount * static_cast<uint32>(sizeof(MpmParticleGpu));
        const uint32 gridBytes = MPM_STATS_HEADER_BYTES + MPM_GRID_CELLS * 16u;
        slot.ParticleBuffer = rhi->CreateBuffer(nullptr, particleBytes, sizeof(MpmParticleGpu), ERHIBufferType::Storage);
        slot.GridBuffer = rhi->CreateBuffer(nullptr, gridBytes, sizeof(uint32), ERHIBufferType::Storage);
        for (uint32 i = 0u; i < MPM_READBACK_RING; ++i)
        {
            slot.StatsReadback[i] = rhi->CreateBuffer(nullptr, MPM_STATS_HEADER_BYTES, sizeof(uint32), ERHIBufferType::Readback);
            slot.ReadbackArmed[i] = false;
            slot.GridOriginAtWrite[i] = vec3(0.0f);
        }

        if (!slot.ParticleBuffer || !slot.GridBuffer || !slot.StatsReadback[0])
        {
            ENGINE_LOG_ERROR("MpmViscoelasticManager: failed to allocate GPU buffers ({} particles).", clampedCount);
            ReleaseSlotBuffers(slot);
            return false;
        }

        slot.ParticleCapacity = clampedCount;
        slot.ActiveParticles = clampedCount;
        slot.Initialized = false;
        return true;
    }

    bool MpmViscoelasticManager::EnsureScratchTextures(RHI* rhi, uint32 screenWidth, uint32 screenHeight)
    {
        const auto target = ResolveParticleFluidSsfrExtent(screenWidth, screenHeight,
            ConsoleRegistry::Get().GetFloat("r.Water.SsfrScale", 0.85f));
        const uint32 w = target.x;
        const uint32 h = target.y;
        bool allSlotsReady = (m_SsfrWidth == w && m_SsfrHeight == h && m_DepthU32 && m_ThicknessU32 && m_StrainU32 &&
            m_DepthSmoothA && m_AttrSmoothA && m_DepthSmoothB && m_AttrSmoothB);
        for (const auto& s : m_Slots)
            allSlotsReady = allSlotsReady && (s.DepthFinal != nullptr && s.AttrFinal != nullptr);
        if (allSlotsReady)
            return true;

        ReleaseScratchTextures();

        auto createTex2D = [&](ETextureFormat fmt) -> RHITexture*
        {
            RHITextureDesc d{};
            d.width = w;
            d.height = h;
            d.depth = 1u;
            d.mipLevels = 1u;
            d.arraySize = 1u;
            d.dimension = ETextureDimension::Texture2D;
            d.format = fmt;
            d.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
            return rhi->CreateTexture(d);
        };

        m_DepthU32 = createTex2D(ETextureFormat::R32_UINT);
        m_ThicknessU32 = createTex2D(ETextureFormat::R32_UINT);
        m_StrainU32 = createTex2D(ETextureFormat::R32_UINT);
        m_DepthSmoothA = createTex2D(ETextureFormat::R32_FLOAT);
        m_AttrSmoothA = createTex2D(ETextureFormat::R16G16_FLOAT);
        m_DepthSmoothB = createTex2D(ETextureFormat::R32_FLOAT);
        m_AttrSmoothB = createTex2D(ETextureFormat::R16G16_FLOAT);

        bool ok = (m_DepthU32 && m_ThicknessU32 && m_StrainU32 && m_DepthSmoothA && m_AttrSmoothA && m_DepthSmoothB && m_AttrSmoothB);
        for (auto& s : m_Slots)
        {
            s.DepthFinal = createTex2D(ETextureFormat::R32_FLOAT);
            s.AttrFinal = createTex2D(ETextureFormat::R16G16_FLOAT);
            ok = ok && (s.DepthFinal != nullptr && s.AttrFinal != nullptr);
        }
        if (!ok)
        {
            ReleaseScratchTextures();
            return false;
        }
        m_SsfrWidth = w;
        m_SsfrHeight = h;
        return true;
    }

    void MpmViscoelasticManager::ReleaseSlotBuffers(VolumeSlot& slot)
    {
        Safe_Release(slot.ParticleBuffer);
        Safe_Release(slot.GridBuffer);
        for (uint32 i = 0u; i < MPM_READBACK_RING; ++i)
        {
            Safe_Release(slot.StatsReadback[i]);
            slot.ReadbackArmed[i] = false;
        }
        slot.Owner = entt::null;
        slot.ParticleCapacity = 0u;
        slot.ActiveParticles = 0u;
        slot.Initialized = false;
    }

    void MpmViscoelasticManager::ReleaseScratchTextures()
    {
        Safe_Release(m_DepthU32);
        Safe_Release(m_ThicknessU32);
        Safe_Release(m_StrainU32);
        Safe_Release(m_DepthSmoothA);
        Safe_Release(m_AttrSmoothA);
        Safe_Release(m_DepthSmoothB);
        Safe_Release(m_AttrSmoothB);
        for (auto& s : m_Slots)
        {
            Safe_Release(s.DepthFinal);
            Safe_Release(s.AttrFinal);
        }
        m_SsfrWidth = 0u;
        m_SsfrHeight = 0u;
    }

    MpmViscoelasticManager::VolumeSlot* MpmViscoelasticManager::AcquireSlot(RHI* rhi, entt::entity entity, uint32 particleCount)
    {
        for (auto& s : m_Slots)
        {
            if (s.Owner == entity)
            {
                if (!EnsureSlotBuffers(rhi, s, particleCount)) return nullptr;
                return &s;
            }
        }
        for (auto& s : m_Slots)
        {
            if (s.Owner == entt::null)
            {
                if (!EnsureSlotBuffers(rhi, s, particleCount)) return nullptr;
                s.Owner = entity;
                return &s;
            }
        }
        return nullptr;
    }

    uint32 MpmViscoelasticManager::GetAllocatedSlotCount() const noexcept
    {
        uint32 n = 0u;
        for (const auto& s : m_Slots)
            if (s.IsAllocated()) ++n;
        return n;
    }

    void MpmViscoelasticManager::Shutdown()
    {
        for (auto& s : m_Slots) ReleaseSlotBuffers(s);
        ReleaseScratchTextures();
        m_RenderOrder.clear();
        m_PrevObstaclePositions.clear();
        m_InitPipeline = nullptr;
        m_GridClearPipeline = nullptr;
        m_P2GPipeline = nullptr;
        m_GridUpdatePipeline = nullptr;
        m_G2PPipeline = nullptr;
        m_SsfrClearPipeline = nullptr;
        m_SsfrSplatPipeline = nullptr;
        m_SsfrSmoothPipeline = nullptr;
        m_CompositePipeline = nullptr;
        m_PipelinesUnavailable = false;
    }

    bool MpmViscoelasticManager::SimulateAndRenderSsfr(
        RHI* rhi,
        entt::registry& registry,
        const vec3& cameraPosition,
        const mat4& view,
        const mat4& viewProj,
        f32 projY,
        uint32 screenWidth,
        uint32 screenHeight,
        f32 dt)
    {
        m_RenderOrder.clear();
        ++m_FrameCounter;

        const auto selected = SelectActiveMpmViscoelasticEntities(registry, cameraPosition, MPM_MAX_ACTIVE_VOLUMES);
        if (selected.empty())
        {
            if (GetAllocatedSlotCount() > 0u) Shutdown();
            return false;
        }
        if (!rhi || screenWidth == 0u || screenHeight == 0u || !EnsurePipelines() || !EnsureScratchTextures(rhi, screenWidth, screenHeight))
            return false;

        for (auto& s : m_Slots)
        {
            if (s.Owner != entt::null && std::find(selected.begin(), selected.end(), s.Owner) == selected.end())
                ReleaseSlotBuffers(s);
        }

        const f32 frameDt = (std::isfinite(dt) && dt > 1e-5f) ? std::clamp(dt, 1e-4f, kMpmMaxFrameDt) : 0.0f;
        std::unordered_map<entt::entity, vec3> nextObsPos;
        const auto worldObstacles = CollectPbfWorldObstacles(registry, m_PrevObstaclePositions, nextObsPos, frameDt);
        m_PrevObstaclePositions = std::move(nextObsPos);

        const uint32 rbSlot = rhi->GetFrameResourceIndex() % MPM_READBACK_RING;
        const uint32 gridGroups = (MPM_GRID_CELLS + 255u) / 256u;
        const uint32 gx = (m_SsfrWidth + 7u) / 8u;
        const uint32 gy = (m_SsfrHeight + 7u) / 8u;
        constexpr uint32 passSlot = MAX_MATERIAL_TEXTURE_SLOTS;

        rhi->BeginPassMetrics(L"MpmViscoelasticSim");

        for (entt::entity ent : selected)
        {
            auto* comp = registry.try_get<MpmViscoelasticComponent>(ent);
            if (!comp || !comp->IsEnabled) continue;

            VolumeSlot* slotPtr = AcquireSlot(rhi, ent, comp->ParticleCount);
            if (!slotPtr) continue;
            VolumeSlot& slot = *slotPtr;

            // 1. 이전 프레임 GPU 리드백(COM · 속도 · 접촉 법선) 회수 (스톨 0)
            if (slot.ReadbackArmed[rbSlot] && slot.StatsReadback[rbSlot] && !comp->RequestReset && slot.Initialized)
            {
                if (const auto* words = static_cast<const uint32*>(slot.StatsReadback[rbSlot]->GetMappedPointer()))
                {
                    const uint32 count = words[0];
                    if (count > 32u && count <= slot.ParticleCapacity * 2u)
                    {
                        const f32 invN = 1.0f / (static_cast<f32>(count) * kMpmStatsScale);
                        const vec3 com = slot.GridOriginAtWrite[rbSlot] + vec3(
                            static_cast<f32>(static_cast<int32>(words[1])) * invN,
                            static_cast<f32>(static_cast<int32>(words[2])) * invN,
                            static_cast<f32>(static_cast<int32>(words[3])) * invN);
                        const vec3 vel(
                            static_cast<f32>(static_cast<int32>(words[4])) * invN,
                            static_cast<f32>(static_cast<int32>(words[5])) * invN,
                            static_cast<f32>(static_cast<int32>(words[6])) * invN);
                        if (MpmIsFiniteVec3(com) && MpmIsFiniteVec3(vel))
                        {
                            slot.TrackedCom = com;
                            comp->LiveCenterOfMass = com;
                            comp->LiveVelocity = vel;
                            comp->HasValidTelemetry = true;
                        }
                        const uint32 contactCells = words[7];
                        if (contactCells > 0u)
                        {
                            const vec3 rawN(
                                static_cast<f32>(static_cast<int32>(words[8])),
                                static_cast<f32>(static_cast<int32>(words[9])),
                                static_cast<f32>(static_cast<int32>(words[10])));
                            const f32 nLen = glm::length(rawN);
                            comp->HasLiveContact = (nLen > 1e-3f);
                            comp->LiveContactNormal = (nLen > 1e-3f) ? (rawN / nLen) : vec3(0.0f, 1.0f, 0.0f);
                        }
                        else
                        {
                            comp->HasLiveContact = false;
                            comp->LiveContactNormal = vec3(0.0f, 1.0f, 0.0f);
                        }
                    }
                }
                slot.ReadbackArmed[rbSlot] = false;
            }

            const f32 dx = std::clamp(comp->GridCellSize, 0.04f, 0.20f);
            const f32 spawnR = std::clamp(comp->SpawnRadius, 0.15f, 2.0f);
            const f32 totalVol = (4.0f / 3.0f) * kMpmPi * spawnR * spawnR * spawnR;
            const f32 restVol = totalVol / static_cast<f32>(slot.ActiveParticles);
            const f32 density = 1000.0f;
            const f32 pMass = density * restVol;

            const bool largeHybridJump = comp->HybridCoreFollow && slot.Initialized && comp->HasValidTelemetry &&
                MpmIsFiniteVec3(comp->SpawnCenterWorld) &&
                glm::length(comp->SpawnCenterWorld - comp->LiveCenterOfMass) > (dx * static_cast<f32>(MPM_GRID_DIM) * 0.42f);
            const bool doReset = comp->RequestReset || !slot.Initialized || largeHybridJump;
            if (doReset)
            {
                slot.TrackedCom = MpmIsFiniteVec3(comp->SpawnCenterWorld) ? comp->SpawnCenterWorld : vec3(0.0f, 1.5f, 0.0f);
                comp->LiveCenterOfMass = slot.TrackedCom;
                comp->LiveVelocity = vec3(0.0f);
                comp->HasLiveContact = false;
                comp->HasValidTelemetry = false;
                for (bool& armed : slot.ReadbackArmed) armed = false;
            }
            else if (comp->HybridCoreFollow && MpmIsFiniteVec3(comp->SpawnCenterWorld))
            {
                // 하이브리드 모드: 64^3 격자 중심을 레거시 조작 코어에 동기화해 고속 이동·새총에도 이탈 0%
                slot.TrackedCom = comp->SpawnCenterWorld;
            }

            // 64^3 격자 원점을 현재 질량 중심 기준으로 dx 배수에 스냅 (월드 공간 무한 이동 + 격자 지터 방지)
            const f32 halfSpan = 0.5f * static_cast<f32>(MPM_GRID_DIM) * dx;
            const vec3 gridOrigin = glm::floor((slot.TrackedCom - vec3(halfSpan)) / dx) * dx;
            const vec3 gridCenter = gridOrigin + vec3(halfSpan);

            const f32 E = std::clamp(comp->YoungsModulus, 1500.0f, 150000.0f);
            const f32 nu = std::clamp(comp->PoissonsRatio, 0.10f, 0.45f);
            const f32 mu = E / (2.0f * (1.0f + nu));
            const f32 lambda = (E * nu) / ((1.0f + nu) * (1.0f - 2.0f * nu));

            MpmSimParamsGpu sim{};
            sim.GridOriginWorld = gridOrigin;
            sim.GridCellSize = dx;
            sim.SpawnCenterWorld = slot.TrackedCom;
            sim.InvGridCellSize = 1.0f / dx;
            sim.PrevComWorld = slot.TrackedCom;
            sim.SpawnRadius = spawnR;
            sim.GravityWorld = vec3(0.0f, -9.81f * std::clamp(comp->GravityScale, 0.0f, 3.0f), 0.0f);
            sim.ControlAccelWorld = MpmIsFiniteVec3(comp->ControlAccelWorld) ? comp->ControlAccelWorld : vec3(0.0f);
            sim.LambdaLame = lambda;
            sim.PendingImpulseWorld = MpmIsFiniteVec3(comp->PendingImpulseWorld) ? comp->PendingImpulseWorld : vec3(0.0f);
            sim.MuLame = mu;
            sim.SplitAxisWorld = (MpmIsFiniteVec3(comp->SplitAxisWorld) && glm::length(comp->SplitAxisWorld) > 1e-4f)
                ? glm::normalize(comp->SplitAxisWorld) : vec3(1.0f, 0.0f, 0.0f);
            sim.SplitStrength = std::clamp(comp->SplitStrength, 0.0f, 15.0f);
            sim.PlasticityRelaxation = std::clamp(comp->PlasticityRelaxation, 0.0f, 40.0f);
            sim.ShearThickening = std::clamp(comp->ShearThickening, 0.0f, 12.0f);
            sim.Viscosity = std::clamp(comp->Viscosity, 0.0f, 2.0f);
            sim.SurfaceTension = std::clamp(comp->SurfaceTension, 0.0f, 30.0f);
            sim.Friction = std::clamp(comp->Friction, 0.0f, 1.5f);
            sim.Restitution = std::clamp(comp->Restitution, 0.0f, 0.80f);
            sim.Adhesion = std::clamp(comp->Adhesion, 0.0f, 45.0f);
            sim.MergeAttraction = std::clamp(comp->MergeAttraction, 0.0f, 140.0f);
            sim.ParticleCount = slot.ActiveParticles;
            sim.FrameSeed = static_cast<uint32>(m_FrameCounter);
            sim.FloorPlaneY = -1000.0f;
            sim.ParticleMass = pMass;
            sim.ParticleRestVol = restVol;

            PopulateMpmWorldObstacles(sim, ent, comp->IgnoreObstacleEntity, gridCenter, halfSpan, worldObstacles);
            const uint32 particleGroups = (slot.ActiveParticles + 255u) / 256u;

            // 2. 초기 스폰 패스 (1회, 균일 구 격자 배치 -> 밀도 폭발 0%)
            if (doReset)
            {
                const bool initOk =
                    IsSuccess(rhi->BindPipeline(m_InitPipeline)) &&
                    IsSuccess(rhi->BindConstantBuffer(&sim, sizeof(sim), 2)) &&
                    IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
                    IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
                    IsSuccess(rhi->ResourceBarrierUAV(slot.ParticleBuffer));
                if (!initOk) continue;
                slot.Initialized = true;
                comp->RequestReset = false;
            }

            // 3. MLS-MPM 서브스텝 적분 (Clear -> P2G -> GridUpdate -> G2P)
            if (frameDt > 0.0f)
            {
                const uint32 substeps = std::clamp(static_cast<uint32>(std::ceil(frameDt / kMpmMaxSubDt)), kMpmMinSubsteps, kMpmMaxSubsteps);
                sim.SubDt = frameDt / static_cast<f32>(substeps);

                bool simOk = true;
                for (uint32 sub = 0u; sub < substeps && simOk; ++sub)
                {
                    sim.Flags = 0u;
                    if (sub == 0u) sim.Flags |= 1u; // MPM_FLAG_APPLY_IMPULSE
                    if (sub + 1u == substeps) sim.Flags |= 2u; // MPM_FLAG_FINAL_SUBSTEP
                    if (comp->HybridCoreFollow) sim.Flags |= 8u; // MPM_FLAG_HYBRID_CORE

                    simOk =
                        IsSuccess(rhi->BindPipeline(m_GridClearPipeline)) &&
                        IsSuccess(rhi->BindConstantBuffer(&sim, sizeof(sim), 2)) &&
                        IsSuccess(rhi->BindComputeStorageBuffer(slot.GridBuffer, 1u)) &&
                        IsSuccess(rhi->Dispatch(gridGroups, 1u, 1u)) &&
                        IsSuccess(rhi->ResourceBarrierUAV(slot.GridBuffer)) &&

                        IsSuccess(rhi->BindPipeline(m_P2GPipeline)) &&
                        IsSuccess(rhi->BindConstantBuffer(&sim, sizeof(sim), 2)) &&
                        IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
                        IsSuccess(rhi->BindComputeStorageBuffer(slot.GridBuffer, 1u)) &&
                        IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
                        IsSuccess(rhi->ResourceBarrierUAV(slot.GridBuffer)) &&
                        IsSuccess(rhi->ResourceBarrierUAV(slot.ParticleBuffer)) &&

                        IsSuccess(rhi->BindPipeline(m_GridUpdatePipeline)) &&
                        IsSuccess(rhi->BindConstantBuffer(&sim, sizeof(sim), 2)) &&
                        IsSuccess(rhi->BindComputeStorageBuffer(slot.GridBuffer, 1u)) &&
                        IsSuccess(rhi->Dispatch(gridGroups, 1u, 1u)) &&
                        IsSuccess(rhi->ResourceBarrierUAV(slot.GridBuffer)) &&

                        IsSuccess(rhi->BindPipeline(m_G2PPipeline)) &&
                        IsSuccess(rhi->BindConstantBuffer(&sim, sizeof(sim), 2)) &&
                        IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
                        IsSuccess(rhi->BindComputeStorageBuffer(slot.GridBuffer, 1u)) &&
                        IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
                        IsSuccess(rhi->ResourceBarrierUAV(slot.ParticleBuffer)) &&
                        IsSuccess(rhi->ResourceBarrierUAV(slot.GridBuffer));
                }

                // 원샷 임펄스 및 분열 소비
                comp->PendingImpulseWorld = vec3(0.0f);
                comp->SplitStrength = 0.0f;

                if (simOk && slot.StatsReadback[rbSlot])
                {
                    if (IsSuccess(rhi->TransitionStorageBufferToCopySource(slot.GridBuffer)) &&
                        IsSuccess(rhi->CopyBufferToReadback(slot.GridBuffer, slot.StatsReadback[rbSlot], MPM_STATS_HEADER_BYTES)))
                    {
                        slot.GridOriginAtWrite[rbSlot] = gridOrigin;
                        slot.ReadbackArmed[rbSlot] = true;
                    }
                }
            }

            // 4. SSFR 스플래팅 + 4패스 Narrow-Range Bilateral 스무딩 (H -> V -> H -> V) -> 슬롯 전용 Final 텍스처
            MpmSsfrParamsGpu ssfr{};
            ssfr.View = view;
            ssfr.ViewProj = viewProj;
            ssfr.ScreenWidth = m_SsfrWidth;
            ssfr.ScreenHeight = m_SsfrHeight;
            ssfr.ParticleCountSsfr = slot.ActiveParticles;
            ssfr.ParticleRenderRadius = std::clamp(comp->ParticleRenderRadius, 0.025f, 0.20f);
            ssfr.ProjY = projY;
            ssfr.PixelScale = 2.0f * static_cast<f32>(m_SsfrHeight) / static_cast<f32>(screenHeight);

            bool ssfrOk =
                IsSuccess(rhi->BindPipeline(m_SsfrClearPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&ssfr, sizeof(ssfr), 3)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_DepthU32, 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_ThicknessU32, 1u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_StrainU32, 2u)) &&
                IsSuccess(rhi->Dispatch(gx, gy, 1u)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_DepthU32)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_ThicknessU32)) &&
                IsSuccess(rhi->ResourceBarrierUAV(m_StrainU32));

            if (ssfrOk)
            {
                ssfrOk =
                    IsSuccess(rhi->BindPipeline(m_SsfrSplatPipeline)) &&
                    IsSuccess(rhi->BindConstantBuffer(&ssfr, sizeof(ssfr), 3)) &&
                    IsSuccess(rhi->BindComputeStorageBuffer(slot.ParticleBuffer, 0u)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(m_DepthU32, 0u)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(m_ThicknessU32, 1u)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(m_StrainU32, 2u)) &&
                    IsSuccess(rhi->Dispatch(particleGroups, 1u, 1u)) &&
                    IsSuccess(rhi->ResourceBarrierUAV(m_DepthU32)) &&
                    IsSuccess(rhi->ResourceBarrierUAV(m_ThicknessU32)) &&
                    IsSuccess(rhi->ResourceBarrierUAV(m_StrainU32));
            }
            rhi->BindComputeStorageTexture(nullptr, 0u);
            rhi->BindComputeStorageTexture(nullptr, 1u);
            rhi->BindComputeStorageTexture(nullptr, 2u);

            auto runSmooth = [&](uint32 passIdx, f32 dirX, f32 dirY, RHITexture* depthIn, RHITexture* attrIn, RHITexture* depthOut, RHITexture* attrOut) -> bool
            {
                MpmSsfrParamsGpu sp = ssfr;
                sp.PassIndex = passIdx;
                sp.BlurDirX = dirX;
                sp.BlurDirY = dirY;
                bool bound =
                    IsSuccess(rhi->BindPipeline(m_SsfrSmoothPipeline)) &&
                    IsSuccess(rhi->BindConstantBuffer(&sp, sizeof(sp), 3)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(depthOut, 0u)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(attrOut, 1u));
                if (passIdx == 0u)
                {
                    bound = bound &&
                        IsSuccess(rhi->BindTexture(m_DepthU32, passSlot + 0u)) &&
                        IsSuccess(rhi->BindTexture(m_ThicknessU32, passSlot + 2u)) &&
                        IsSuccess(rhi->BindTexture(m_StrainU32, passSlot + 3u));
                }
                else
                {
                    bound = bound &&
                        IsSuccess(rhi->BindTexture(depthIn, passSlot + 1u)) &&
                        IsSuccess(rhi->BindTexture(attrIn, passSlot + 4u));
                }
                const bool ok = bound &&
                    IsSuccess(rhi->Dispatch(gx, gy, 1u)) &&
                    IsSuccess(rhi->ResourceBarrierUAV(depthOut)) &&
                    IsSuccess(rhi->ResourceBarrierUAV(attrOut));
                if (passIdx == 0u)
                {
                    rhi->BindTexture(nullptr, passSlot + 0u);
                    rhi->BindTexture(nullptr, passSlot + 2u);
                    rhi->BindTexture(nullptr, passSlot + 3u);
                }
                else
                {
                    rhi->BindTexture(nullptr, passSlot + 1u);
                    rhi->BindTexture(nullptr, passSlot + 4u);
                }
                rhi->BindComputeStorageTexture(nullptr, 0u);
                rhi->BindComputeStorageTexture(nullptr, 1u);
                return ok;
            };

            if (ssfrOk)
            {
                ssfrOk =
                    runSmooth(0u, 1.0f, 0.0f, nullptr, nullptr, m_DepthSmoothA, m_AttrSmoothA) &&
                    runSmooth(1u, 0.0f, 1.0f, m_DepthSmoothA, m_AttrSmoothA, m_DepthSmoothB, m_AttrSmoothB) &&
                    runSmooth(2u, 1.0f, 0.0f, m_DepthSmoothB, m_AttrSmoothB, m_DepthSmoothA, m_AttrSmoothA) &&
                    runSmooth(3u, 0.0f, 1.0f, m_DepthSmoothA, m_AttrSmoothA, slot.DepthFinal, slot.AttrFinal);
            }

            if (ssfrOk)
            {
                slot.CompositeParams.BaseColorAndIor = vec4(glm::clamp(comp->BaseColor, vec3(0.0f), vec3(1.0f)), std::clamp(comp->RefractiveIndex, 1.15f, 1.65f));
                slot.CompositeParams.DeepColorAndDispersion = vec4(glm::clamp(comp->DeepColor, vec3(0.0f), vec3(1.0f)), std::clamp(comp->Dispersion, 0.0f, 0.12f));
                slot.CompositeParams.LightColorAndMode.w = static_cast<f32>(comp->ShadingMode);
                slot.CompositeParams.SurfaceParams.x = std::clamp(comp->Glossiness, 0.1f, 1.0f);
                const vec3 diff = slot.TrackedCom - cameraPosition;
                slot.CameraDistSq = glm::dot(diff, diff);
                const uint32 slotIndex = static_cast<uint32>(&slot - m_Slots.data());
                m_RenderOrder.push_back(slotIndex);
            }
        }

        rhi->EndPassMetrics();

        // 멀리 있는 볼륨부터 앞쪽으로(Back-to-Front) 합성 정렬
        std::sort(m_RenderOrder.begin(), m_RenderOrder.end(), [&](uint32 a, uint32 b)
        {
            return m_Slots[a].CameraDistSq > m_Slots[b].CameraDistSq;
        });
        return !m_RenderOrder.empty();
    }

    bool MpmViscoelasticManager::CompositeOverlays(
        RHI* rhi,
        const void* cameraCBuffer,
        uint32 cameraCBufferSize,
        RHITexture* sceneColor,
        RHITexture* sceneDepth,
        RHITexture* translucentDepth,
        RHITexture* envPrefiltered,
        const vec4& sunDirAndIntensity,
        const vec4& sunColor,
        f32 elapsedTime)
    {
        if (!rhi || !m_CompositePipeline || m_RenderOrder.empty() || !cameraCBuffer || cameraCBufferSize == 0u || !sceneColor || !sceneDepth)
            return false;

        SamplerDesc linearDesc{};
        linearDesc.MinFilter = linearDesc.MagFilter = linearDesc.MipFilter = ESamplerFilter::Linear;
        linearDesc.AddressU = linearDesc.AddressV = linearDesc.AddressW = ESamplerAddressMode::Clamp;
        auto* sampler = SamplerManager::Get().GetOrCreateSampler(linearDesc);
        if (!sampler) return false;

        constexpr uint32 slot = MAX_MATERIAL_TEXTURE_SLOTS;
        bool ok = true;

        for (uint32 idx : m_RenderOrder)
        {
            const auto& s = m_Slots[idx];
            if (!s.DepthFinal || !s.AttrFinal) continue;

            MpmCompositeParamsGpu cp = s.CompositeParams;
            const vec3 sunDir = (glm::length(vec3(sunDirAndIntensity)) > 1e-3f)
                ? glm::normalize(vec3(sunDirAndIntensity)) : glm::normalize(vec3(0.45f, 0.80f, 0.38f));
            cp.LightDirAndIntensity = vec4(sunDir, std::max(sunDirAndIntensity.w, 1.4f));
            cp.LightColorAndMode.x = sunColor.x > 0.05f ? sunColor.x : 1.0f;
            cp.LightColorAndMode.y = sunColor.y > 0.05f ? sunColor.y : 0.98f;
            cp.LightColorAndMode.z = sunColor.z > 0.05f ? sunColor.z : 0.94f;
            cp.SurfaceParams.y = envPrefiltered ? 1.0f : 0.0f;
            cp.SurfaceParams.z = elapsedTime;
            cp.SurfaceParams.w = translucentDepth ? 1.0f : 0.0f;

            if (IsFailure(rhi->BindPipeline(m_CompositePipeline)) ||
                IsFailure(rhi->BindConstantBuffer(cameraCBuffer, cameraCBufferSize, 0)) ||
                IsFailure(rhi->BindConstantBuffer(&cp, sizeof(cp), 2)) ||
                IsFailure(rhi->BindTextureSampler(sceneColor, sampler, slot + 0u)) ||
                IsFailure(rhi->BindTextureSampler(sceneDepth, sampler, slot + 1u)) ||
                IsFailure(rhi->BindTextureSampler(translucentDepth ? translucentDepth : sceneDepth, sampler, slot + 4u)) ||
                IsFailure(rhi->BindTextureSampler(s.DepthFinal, sampler, slot + 5u)) ||
                IsFailure(rhi->BindTextureSampler(s.AttrFinal, sampler, slot + 6u)) ||
                (envPrefiltered ? IsFailure(rhi->BindTextureSampler(envPrefiltered, sampler, slot + 11u))
                                : IsFailure(rhi->BindTexture(nullptr, slot + 11u))))
            {
                ok = false;
                break;
            }
            if (IsFailure(rhi->Draw(3u)))
            {
                ok = false;
                break;
            }
        }

        rhi->BindTexture(nullptr, slot + 5u);
        rhi->BindTexture(nullptr, slot + 6u);
        return ok;
    }
}
