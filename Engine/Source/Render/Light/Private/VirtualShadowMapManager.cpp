#include "VirtualShadowMapManager.h"

#include "PipelineManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderTargetTypes.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Shader.h"
#include "Unicode.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

namespace Engine
{
    namespace
    {
        std::atomic<bool> g_VSMGlobalEnabled{ false };

        constexpr uint32 kVsmFormatD32Float = 11u;
        constexpr uint32 kVsmFormatRGBA16Float = 13u;

        constexpr std::array<vec3, 6> kCubeFaceDirections = { {
            {  1.0f,  0.0f,  0.0f },
            { -1.0f,  0.0f,  0.0f },
            {  0.0f,  1.0f,  0.0f },
            {  0.0f, -1.0f,  0.0f },
            {  0.0f,  0.0f,  1.0f },
            {  0.0f,  0.0f, -1.0f }
        } };

        constexpr std::array<vec3, 6> kCubeFaceUps = { {
            { 0.0f, 1.0f,  0.0f },
            { 0.0f, 1.0f,  0.0f },
            { 0.0f, 0.0f, -1.0f },
            { 0.0f, 0.0f,  1.0f },
            { 0.0f, 1.0f,  0.0f },
            { 0.0f, 1.0f,  0.0f }
        } };

        constexpr std::array<std::array<uint32, 2>, 12> kAabbEdges = { {
            { 0u, 1u }, { 2u, 3u }, { 4u, 5u }, { 6u, 7u },
            { 0u, 2u }, { 1u, 3u }, { 4u, 6u }, { 5u, 7u },
            { 0u, 4u }, { 1u, 5u }, { 2u, 6u }, { 3u, 7u }
        } };

        Shader* VSMEnsureShader(const wchar_t* key, const wchar_t* file, EShaderType stage)
        {
            auto& resources = ResourceManager::Get();
            auto handle = resources.GetResourceHandle<Shader>(key);
            if (!handle.Get())
            {
                const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
                ShaderDesc desc{};
                desc.Key = key;
                PopulateShaderDescBinaryPaths(desc, PlatformPath::GetEngineResourceRoot() / "Shader" / "bin", file, rhiType);
                desc.shaderType = stage;
                handle = resources.LoadResource<Shader>(&desc);
            }
            Shader* shader = handle.Get();
            if (!shader || !shader->GetRHIShader())
            {
                ENGINE_LOG_WARN("VSM shader unavailable: {}", Unicode::WideToUtf8(key));
                return nullptr;
            }
            return shader;
        }

        EResult VSMEnsureComputePipeline(const wchar_t* key, const wchar_t* file, RHIPipeline*& pipeline)
        {
            if (pipeline)
                return EResult::Success;
            if (!PipelineManager::IsCreated())
                return EResult::Fail;

            Shader* shader = VSMEnsureShader(key, file, EShaderType::Compute);
            if (!shader)
                return EResult::Fail;

            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Compute;
            desc.computeShader = shader->GetRHIShader();
            pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
            if (!pipeline)
            {
                ENGINE_LOG_WARN("VSM compute pipeline creation failed: {}", Unicode::WideToUtf8(key));
                return EResult::Fail;
            }
            return EResult::Success;
        }

        uint32 ChooseAtlasPagesX(uint32 maxPhysicalPages) noexcept
        {
            const f32 root = std::sqrt(static_cast<f32>((std::max)(maxPhysicalPages, 1u)));
            uint32 dim = 4u;
            while (dim < 64u && static_cast<f32>(dim) < root)
                dim <<= 1u;
            return (std::min)(dim, 64u);
        }

        bool VSMIsFiniteVec3(const vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        bool VSMIsFiniteMat4(const mat4& m) noexcept
        {
            for (int col = 0; col < 4; ++col)
                for (int row = 0; row < 4; ++row)
                    if (!std::isfinite(m[col][row]))
                        return false;
            return true;
        }

        vec3 VSMSafeNormalize(const vec3& v, const vec3& fallback) noexcept
        {
            const f32 lenSq = glm::dot(v, v);
            if (!std::isfinite(lenSq) || lenSq <= 1.0e-12f)
                return fallback;
            return v / std::sqrt(lenSq);
        }

        vec3 ChooseStableUp(const vec3& direction) noexcept
        {
            vec3 up(0.0f, 1.0f, 0.0f);
            if (std::abs(glm::dot(direction, up)) > 0.999f)
                up = vec3(1.0f, 0.0f, 0.0f);
            return up;
        }

        bool ProjectPointToVSMCPU(
            const vec3& worldPos,
            const mat4& viewProj,
            f32 uvMargin,
            vec2& outUV,
            f32& outDepth) noexcept
        {
            const vec4 clip = viewProj * vec4(worldPos, 1.0f);
            if (!std::isfinite(clip.w) || clip.w <= 1.0e-5f)
            {
                outUV = vec2(-1.0f);
                outDepth = 1.0f;
                return false;
            }

            const f32 invW = 1.0f / clip.w;
            const vec3 ndc = vec3(clip) * invW;
            outUV = vec2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
            outDepth = ndc.z;

            return std::isfinite(outUV.x) && std::isfinite(outUV.y) && std::isfinite(outDepth) &&
                outUV.x >= uvMargin && outUV.x <= (1.0f - uvMargin) &&
                outUV.y >= uvMargin && outUV.y <= (1.0f - uvMargin) &&
                outDepth >= 0.0f && outDepth <= 1.0f;
        }

        void VirtualUVToPageCoordsCPU(const vec2& uv, uint32& outPX, uint32& outPY) noexcept
        {
            const int32 px = std::clamp(
                static_cast<int32>(std::floor(uv.x * static_cast<f32>(VSM_PAGE_TABLE_DIM))),
                0,
                static_cast<int32>(VSM_PAGE_TABLE_DIM) - 1);
            const int32 py = std::clamp(
                static_cast<int32>(std::floor(uv.y * static_cast<f32>(VSM_PAGE_TABLE_DIM))),
                0,
                static_cast<int32>(VSM_PAGE_TABLE_DIM) - 1);
            outPX = static_cast<uint32>(px);
            outPY = static_cast<uint32>(py);
        }

        uint32 ComputeBaseClipmapLevelCPU(
            const vec3& worldPos,
            const vec3& cameraPos,
            f32 baseWorldExtent,
            f32 footprintScale,
            uint32 clipmapCount) noexcept
        {
            if (clipmapCount <= 1u)
                return 0u;

            const f32 dist = glm::length(worldPos - cameraPos);
            const f32 safeHalfBase = (std::max)(baseWorldExtent * 0.5f * (std::max)(footprintScale, 0.1f), 1.0e-3f);
            const f32 ratio = (std::max)(dist / safeHalfBase, 1.0f);
            const uint32 level = static_cast<uint32>(std::floor(std::log2(ratio)));
            return (std::min)(level, clipmapCount - 1u);
        }

        vec3 ReconstructWorldPositionCPU(const vec2& screenUV, f32 ndcDepth, const mat4& invViewProj) noexcept
        {
            const vec2 ndcXY(screenUV.x * 2.0f - 1.0f, 1.0f - screenUV.y * 2.0f);
            const vec4 worldH = invViewProj * vec4(ndcXY, ndcDepth, 1.0f);
            const f32 safeW = (std::max)(std::abs(worldH.w), 1.0e-6f) * (worldH.w < 0.0f ? -1.0f : 1.0f);
            return vec3(worldH) / safeW;
        }

        // Projects an AABB into virtual map UV [0..1] bounds, clipping edges against w = 1e-4 for perspective near-plane safety.
        bool ProjectAabbToVirtualPageRect(
            const std::array<vec3, 8>& corners,
            const mat4& viewProj,
            uint32& outMinPX,
            uint32& outMaxPX,
            uint32& outMinPY,
            uint32& outMaxPY) noexcept
        {
            std::array<vec4, 8> clips{};
            uint32 inFrontCount = 0u;
            for (uint32 i = 0u; i < 8u; ++i)
            {
                clips[i] = viewProj * vec4(corners[i], 1.0f);
                if (clips[i].w > 1.0e-4f)
                    ++inFrontCount;
            }

            if (inFrontCount == 0u)
                return false;

            vec2 minUV(1.0e9f);
            vec2 maxUV(-1.0e9f);
            f32 minZ = 1.0e9f;
            f32 maxZ = -1.0e9f;

            auto accumulateClip = [&](const vec4& c)
            {
                const f32 invW = 1.0f / c.w;
                const vec3 ndc = vec3(c) * invW;
                const vec2 uv(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
                minUV = glm::min(minUV, uv);
                maxUV = glm::max(maxUV, uv);
                minZ = (std::min)(minZ, ndc.z);
                maxZ = (std::max)(maxZ, ndc.z);
            };

            for (uint32 i = 0u; i < 8u; ++i)
            {
                if (clips[i].w > 1.0e-4f)
                    accumulateClip(clips[i]);
            }

            // If the AABB straddles the projection plane, clip intersecting edges onto w = 1e-4f.
            if (inFrontCount < 8u)
            {
                constexpr f32 kClipW = 1.0e-4f;
                for (const auto& edge : kAabbEdges)
                {
                    const vec4& a = clips[edge[0]];
                    const vec4& b = clips[edge[1]];
                    const bool aFront = a.w > kClipW;
                    const bool bFront = b.w > kClipW;
                    if (aFront != bFront)
                    {
                        const f32 t = (kClipW - a.w) / (b.w - a.w);
                        const vec4 clipped = a + (b - a) * std::clamp(t, 0.0f, 1.0f);
                        accumulateClip(vec4(clipped.x, clipped.y, clipped.z, kClipW));
                    }
                }
            }

            if (maxUV.x < 0.0f || minUV.x > 1.0f || maxUV.y < 0.0f || minUV.y > 1.0f || maxZ < 0.0f || minZ > 1.0f)
                return false;

            const vec2 clampedMin = glm::clamp(minUV, vec2(0.0f), vec2(0.999999f));
            const vec2 clampedMax = glm::clamp(maxUV, vec2(0.0f), vec2(0.999999f));

            VirtualUVToPageCoordsCPU(clampedMin, outMinPX, outMinPY);
            VirtualUVToPageCoordsCPU(clampedMax, outMaxPX, outMaxPY);
            if (outMinPX > outMaxPX) std::swap(outMinPX, outMaxPX);
            if (outMinPY > outMaxPY) std::swap(outMinPY, outMaxPY);
            return true;
        }

        const RGDebugPassInfo* VSMFindPassInfo(const RGDebugSnapshot& snapshot, uint32 passIndex) noexcept
        {
            if (passIndex == UINT32_MAX)
                return nullptr;
            for (const auto& pass : snapshot.Passes)
            {
                if (pass.PassIndex == passIndex)
                    return &pass;
            }
            return nullptr;
        }
    }

    // -------------------------------------------------------------------------
    // Free Helper
    // -------------------------------------------------------------------------
    uint32 SelectVSMPointLightFace(const vec3& deltaFromLight) noexcept
    {
        const vec3 a = glm::abs(deltaFromLight);
        if (a.x >= a.y && a.x >= a.z)
            return (deltaFromLight.x >= 0.0f) ? 0u : 1u;
        if (a.y >= a.x && a.y >= a.z)
            return (deltaFromLight.y >= 0.0f) ? 2u : 3u;
        return (deltaFromLight.z >= 0.0f) ? 4u : 5u;
    }

    // -------------------------------------------------------------------------
    // VirtualShadowMapManager Lifecycle
    // -------------------------------------------------------------------------
    VirtualShadowMapManager::~VirtualShadowMapManager()
    {
        Free();
    }

    EResult VirtualShadowMapManager::Initialize(const VirtualShadowMapConfig& config, RHI* rhi)
    {
        Free();

        m_Config = config;
        m_Config.MaxPhysicalPages = std::clamp(m_Config.MaxPhysicalPages, VSM_MIN_PHYSICAL_PAGES, VSM_MAX_PHYSICAL_PAGES);
        m_Config.ClipmapLevelCount = std::clamp(m_Config.ClipmapLevelCount, 1u, VSM_MAX_CLIPMAP_LEVELS);
        if (!std::isfinite(m_Config.ClipmapBaseWorldExtent) || m_Config.ClipmapBaseWorldExtent <= 0.1f)
            m_Config.ClipmapBaseWorldExtent = 16.0f;
        if (!std::isfinite(m_Config.ClipmapFootprintScale) || m_Config.ClipmapFootprintScale <= 0.1f)
            m_Config.ClipmapFootprintScale = 0.75f;

        m_RHI = rhi;
        m_PipelineFailed = false;

        m_AtlasPagesX = ChooseAtlasPagesX(m_Config.MaxPhysicalPages);
        m_AtlasPagesY = (m_Config.MaxPhysicalPages + m_AtlasPagesX - 1u) / m_AtlasPagesX;

        m_VirtualMapSlotInUse.assign(VSM_MAX_VIRTUAL_MAPS, false);
        m_VirtualMaps.assign(VSM_MAX_VIRTUAL_MAPS, VSMVirtualMapData{});
        m_PageTables.resize(VSM_MAX_VIRTUAL_MAPS);

        m_ClipmapLevels.assign(m_Config.ClipmapLevelCount, VSMClipmapLevelData{});
        m_ClipmapHistories.assign(m_Config.ClipmapLevelCount, ClipmapHistory{});
        for (uint32 level = 0u; level < m_Config.ClipmapLevelCount; ++level)
        {
            m_VirtualMapSlotInUse[level] = true;
            m_ClipmapLevels[level].VirtualMapIndex = level;
            m_ClipmapLevels[level].LevelIndex = level;
            EnsureVirtualMapTableAllocated(level);
        }
        m_ActiveVirtualMapCount = m_Config.ClipmapLevelCount;

        ResetPool();
        m_Initialized = true;
        return EResult::Success;
    }

    void VirtualShadowMapManager::Free()
    {
        m_Initialized = false;
        ShutdownGPU();
        m_RHI = nullptr;
        m_PipelineFailed = false;

        m_PhysicalPool.clear();
        m_FreeList.clear();
        m_LruHead = VSM_INVALID_PHYSICAL_PAGE;
        m_LruTail = VSM_INVALID_PHYSICAL_PAGE;

        m_PageTables.clear();
        m_VirtualMapSlotInUse.clear();
        m_VirtualMaps.clear();
        m_ClipmapLevels.clear();
        m_ClipmapHistories.clear();
        m_LocalLights.clear();
        m_LocalLightCache.clear();
        m_RequestedPages.clear();
        m_DirtyPages.clear();
        m_PrevDynamicBounds.clear();
        m_MetadataStaging.clear();
        m_PageTableStaging.clear();

        m_ActiveVirtualMapCount = 0u;
        m_HasDirectionalHistory = false;
        m_FrameIndex = 0u;
        m_GpuFrameCounter = 0u;
        m_PoolClearedOnce = false;
        m_Stats = {};
        m_Initialized = false;
    }

    void VirtualShadowMapManager::ResetPool()
    {
        const uint32 maxPages = m_Config.MaxPhysicalPages;
        m_PhysicalPool.assign(maxPages, PhysicalSlot{});
        m_FreeList.clear();
        m_FreeList.reserve(maxPages);

        for (uint32 i = 0u; i < maxPages; ++i)
        {
            auto& slot = m_PhysicalPool[i];
            slot.Info.PhysicalIndex = static_cast<uint16>(i);
            slot.Info.AtlasPageX = static_cast<uint16>(i % m_AtlasPagesX);
            slot.Info.AtlasPageY = static_cast<uint16>(i / m_AtlasPagesX);
            slot.Info.OwnerVirtualMapId = UINT32_MAX;
            slot.Info.Resident = false;
            slot.Info.StaticCached = false;
            slot.Info.Dirty = false;
            slot.LruPrev = VSM_INVALID_PHYSICAL_PAGE;
            slot.LruNext = VSM_INVALID_PHYSICAL_PAGE;
        }
        // Push in reverse so physical page 0 is allocated first.
        for (uint32 i = maxPages; i-- > 0u;)
            m_FreeList.push_back(static_cast<uint16>(i));

        m_LruHead = VSM_INVALID_PHYSICAL_PAGE;
        m_LruTail = VSM_INVALID_PHYSICAL_PAGE;

        for (uint32 vmId = 0u; vmId < m_PageTables.size(); ++vmId)
        {
            if (!m_PageTables[vmId].empty())
            {
                for (VSMPageTableEntry& entry : m_PageTables[vmId])
                {
                    entry = VSMPageTableEntry{};
                    entry.VirtualMapId = vmId;
                }
            }
        }

        for (auto& history : m_ClipmapHistories)
            history = ClipmapHistory{};
        m_HasDirectionalHistory = false;

        m_RequestedPages.clear();
        m_DirtyPages.clear();

        m_Stats = {};
        m_Stats.MaxPhysicalPages = maxPages;
        m_Stats.FreePhysicalPages = maxPages;
        m_Stats.ActiveVirtualMaps = m_ActiveVirtualMapCount;
    }

    void VirtualShadowMapManager::SetGlobalEnabled(bool enabled) noexcept
    {
        g_VSMGlobalEnabled.store(enabled, std::memory_order_release);
    }

    bool VirtualShadowMapManager::IsGlobalEnabled() noexcept
    {
        return g_VSMGlobalEnabled.load(std::memory_order_acquire);
    }

    void VirtualShadowMapManager::ComputeAtlasDimensions(uint32 maxPhysicalPages, uint32& outWidth, uint32& outHeight) noexcept
    {
        const uint32 clamped = std::clamp(maxPhysicalPages, VSM_MIN_PHYSICAL_PAGES, VSM_MAX_PHYSICAL_PAGES);
        const uint32 pagesX = ChooseAtlasPagesX(clamped);
        const uint32 pagesY = (clamped + pagesX - 1u) / pagesX;
        outWidth = pagesX * VSM_PAGE_SIZE;
        outHeight = pagesY * VSM_PAGE_SIZE;
    }

    bool VirtualShadowMapManager::HasGpuResources() const noexcept
    {
        return m_ShadowMaskTex != nullptr || m_PageRequestBuffer != nullptr || m_MarkStatsBuffer != nullptr;
    }

    void VirtualShadowMapManager::ShutdownGPU()
    {
        Safe_Release(m_ShadowMaskTex);
        for (RHIBuffer*& buf : m_MetadataBuffers)
            Safe_Release(buf);
        for (RHIBuffer*& buf : m_PageTableBuffers)
            Safe_Release(buf);
        Safe_Release(m_PageRequestBuffer);
        Safe_Release(m_MarkStatsBuffer);
        for (RHIBuffer*& buf : m_PageRequestReadbacks)
            Safe_Release(buf);

        m_ReadbackVirtualMaps.fill(0u);
        m_ReadbackPending.fill(false);
        m_ClearRequestsPipeline = nullptr;
        m_MarkPagesPipeline = nullptr;
        m_ResolveShadowPipeline = nullptr;
        m_ClearPagePipeline = nullptr;
        m_PipelineFailed = false;
        m_GpuScreenWidth = 0u;
        m_GpuScreenHeight = 0u;
        m_GpuVirtualMapCapacity = 0u;
        m_PoolClearedOnce = false;
        m_PrevDynamicBounds.clear();
        if (m_Initialized)
            ResetPool();
    }

    bool VirtualShadowMapManager::CanUseGPU()
    {
        if (!m_Initialized || !m_RHI || m_PipelineFailed)
            return false;
        if (!m_RHI->GetCapabilities().SupportsCompute)
            return false;
        m_PipelineFailed = !IsSuccess(EnsureGPUPipelines());
        return !m_PipelineFailed;
    }

    EResult VirtualShadowMapManager::EnsureGPUPipelines()
    {
        if (!IsSuccess(VSMEnsureComputePipeline(L"Resources/Shader/vsmClearRequestsCS", L"vsmClearRequestsCS.cso", m_ClearRequestsPipeline)))
            return EResult::Fail;
        if (!IsSuccess(VSMEnsureComputePipeline(L"Resources/Shader/vsmMarkPagesCS", L"vsmMarkPagesCS.cso", m_MarkPagesPipeline)))
            return EResult::Fail;
        return VSMEnsureComputePipeline(L"Resources/Shader/vsmResolveShadowCS", L"vsmResolveShadowCS.cso", m_ResolveShadowPipeline);
    }

    RHIPipeline* VirtualShadowMapManager::GetClearPagePipeline(RHI* rhi)
    {
        if (m_ClearPagePipeline)
            return m_ClearPagePipeline;
        if (!rhi || !PipelineManager::IsCreated())
            return nullptr;

        Shader* vs = VSMEnsureShader(L"Resources/Shader/vsmClearPageVS", L"vsmClearPageVS.cso", EShaderType::Vertex);
        Shader* ps = VSMEnsureShader(L"Resources/Shader/ShadowDepthPS", L"shadowDepthPS.cso", EShaderType::Fragment);
        if (!vs || !ps)
            return nullptr;

        RHIPipelineDesc desc{};
        desc.pipelineType = EPipelineType::Graphics;
        desc.vertexShader = vs->GetRHIShader();
        desc.pixelShader = ps->GetRHIShader();
        desc.topology = ETopology::TriangleList;
        desc.cullMode = ECullMode::None;
        desc.fillMode = EFillMode::Solid;
        desc.depthStencilState.depthTestEnable = true;
        desc.depthStencilState.depthWriteEnable = true;
        desc.depthStencilState.depthCompareOp = ECompareOp::Always;
        desc.depthStencilAttachmentFormat = ETextureFormat::D32_FLOAT;
        desc.colorAttachmentCount = 0;
        m_ClearPagePipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
        return m_ClearPagePipeline;
    }

    bool VirtualShadowMapManager::EnsureGpuResources(RHI* rhi, uint32 screenWidth, uint32 screenHeight, uint32 requiredVirtualMaps)
    {
        if (!rhi || screenWidth == 0u || screenHeight == 0u)
            return false;
        if (!rhi->GetCapabilities().SupportsCompute || !rhi->GetCapabilities().SupportsBindlessResources)
            return false;

        m_RHI = rhi;
        if (!m_Initialized)
        {
            VirtualShadowMapConfig gpuCfg{};
            gpuCfg.ClipmapBaseWorldExtent = 32.0f;
            gpuCfg.ClipmapFootprintScale = 0.40f;
            if (IsFailure(Initialize(gpuCfg, rhi)))
                return false;
        }
        if (!CanUseGPU())
            return false;

        const uint32 alignedCap = std::clamp(
            ((std::max)(requiredVirtualMaps, VSM_DEFAULT_GPU_VIRTUAL_MAP_CAPACITY) + 31u) & ~31u,
            VSM_DEFAULT_GPU_VIRTUAL_MAP_CAPACITY,
            VSM_MAX_VIRTUAL_MAPS);
        const uint32 frameSlots = (std::min)(rhi->GetFrameResourceCount(), static_cast<uint32>(MAX_SWAPCHAIN_BUFFERS));

        if (!m_ShadowMaskTex || m_GpuScreenWidth != screenWidth || m_GpuScreenHeight != screenHeight)
        {
            Safe_Release(m_ShadowMaskTex);
            RHITextureDesc maskDesc{};
            maskDesc.width = screenWidth;
            maskDesc.height = screenHeight;
            maskDesc.format = ETextureFormat::R16G16B16A16_FLOAT;
            maskDesc.dimension = ETextureDimension::Texture2D;
            maskDesc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
            m_ShadowMaskTex = rhi->CreateTexture(maskDesc);
            if (!m_ShadowMaskTex)
            {
                ShutdownGPU();
                return false;
            }
            m_GpuScreenWidth = screenWidth;
            m_GpuScreenHeight = screenHeight;
        }

        const bool needBuffers = !m_PageRequestBuffer || !m_MarkStatsBuffer || m_GpuVirtualMapCapacity < alignedCap;
        if (needBuffers)
        {
            for (RHIBuffer*& buf : m_MetadataBuffers)
                Safe_Release(buf);
            for (RHIBuffer*& buf : m_PageTableBuffers)
                Safe_Release(buf);
            Safe_Release(m_PageRequestBuffer);
            Safe_Release(m_MarkStatsBuffer);
            for (RHIBuffer*& buf : m_PageRequestReadbacks)
                Safe_Release(buf);
            m_ReadbackVirtualMaps.fill(0u);
            m_ReadbackPending.fill(false);

            const uint32 pageCount = alignedCap * VSM_PAGES_PER_MAP;
            const uint32 reqBytes = pageCount * static_cast<uint32>(sizeof(uint32));
            const uint32 tableBytes = pageCount * static_cast<uint32>(sizeof(VSMPageTableEntry));

            m_PageRequestBuffer = rhi->CreateBuffer(nullptr, reqBytes, sizeof(uint32), ERHIBufferType::Storage);
            m_MarkStatsBuffer = rhi->CreateBuffer(nullptr, 16u, sizeof(uint32), ERHIBufferType::Storage);
            if (!m_PageRequestBuffer || !m_MarkStatsBuffer)
            {
                ShutdownGPU();
                return false;
            }

            for (uint32 i = 0u; i < frameSlots; ++i)
            {
                m_MetadataBuffers[i] = rhi->CreateBuffer(nullptr, VSM_META_TOTAL_BYTES, sizeof(uint32), ERHIBufferType::Structured);
                m_PageTableBuffers[i] = rhi->CreateBuffer(nullptr, tableBytes, sizeof(VSMPageTableEntry), ERHIBufferType::Structured);
                m_PageRequestReadbacks[i] = rhi->CreateBuffer(nullptr, reqBytes, sizeof(uint32), ERHIBufferType::Readback);
                if (!m_MetadataBuffers[i] || !m_PageTableBuffers[i] || !m_PageRequestReadbacks[i])
                {
                    ShutdownGPU();
                    return false;
                }
            }

            m_GpuVirtualMapCapacity = alignedCap;
            m_MetadataStaging.assign(VSM_META_TOTAL_BYTES, 0u);
            m_PageTableStaging.assign(pageCount, VSMPageTableEntry{});
        }

        return true;
    }

    bool VirtualShadowMapManager::PrepareDirtyPagesForFrame(
        RHI* rhi,
        const VSMGpuFrameInputs& inputs,
        std::span<const BoundingBox> dynamicCasterBounds,
        std::vector<VSMDirtyPageJob>& outBatch,
        bool& outNeedsFullPoolClear)
    {
        outBatch.clear();
        outNeedsFullPoolClear = false;
        if (!rhi)
            return false;

        const uint32 desiredPhysPages = std::clamp(inputs.MaxPhysicalPages, VSM_MIN_PHYSICAL_PAGES, VSM_MAX_PHYSICAL_PAGES);
        if (!m_Initialized || m_Config.MaxPhysicalPages != desiredPhysPages)
        {
            // Reinitialize CPU virtual/physical page pool cleanly while keeping live GPU buffers intact.
            VirtualShadowMapConfig cfg = m_Initialized ? m_Config : VirtualShadowMapConfig{};
            cfg.MaxPhysicalPages = desiredPhysPages;
            cfg.PcfRadiusTexels = std::clamp(inputs.PcfRadiusTexels, 0.5f, 4.0f);
            // Balance 16K virtual precision (~1.95mm/texel at L0) against bounded 1024-page physical pool coverage.
            cfg.ClipmapBaseWorldExtent = 32.0f;
            cfg.ClipmapFootprintScale = 0.40f;

            m_Config = cfg;
            m_Config.ClipmapLevelCount = std::clamp(m_Config.ClipmapLevelCount, 1u, VSM_MAX_CLIPMAP_LEVELS);
            m_RHI = rhi;
            m_AtlasPagesX = ChooseAtlasPagesX(m_Config.MaxPhysicalPages);
            m_AtlasPagesY = (m_Config.MaxPhysicalPages + m_AtlasPagesX - 1u) / m_AtlasPagesX;

            m_VirtualMapSlotInUse.assign(VSM_MAX_VIRTUAL_MAPS, false);
            m_VirtualMaps.assign(VSM_MAX_VIRTUAL_MAPS, VSMVirtualMapData{});
            m_PageTables.clear();
            m_PageTables.resize(VSM_MAX_VIRTUAL_MAPS);
            m_LocalLights.clear();
            m_LocalLightCache.clear();
            m_ClipmapLevels.assign(m_Config.ClipmapLevelCount, VSMClipmapLevelData{});
            m_ClipmapHistories.assign(m_Config.ClipmapLevelCount, ClipmapHistory{});
            for (uint32 level = 0u; level < m_Config.ClipmapLevelCount; ++level)
            {
                m_VirtualMapSlotInUse[level] = true;
                m_ClipmapLevels[level].VirtualMapIndex = level;
                m_ClipmapLevels[level].LevelIndex = level;
                EnsureVirtualMapTableAllocated(level);
            }
            m_ActiveVirtualMapCount = m_Config.ClipmapLevelCount;
            ResetPool();
            m_Initialized = true;
            m_PoolClearedOnce = false;
            m_PrevDynamicBounds.clear();
            m_ReadbackPending.fill(false);
        }

        m_Config.PcfRadiusTexels = std::clamp(inputs.PcfRadiusTexels, 0.5f, 4.0f);
        if (!m_PoolClearedOnce)
        {
            outNeedsFullPoolClear = true;
            m_PoolClearedOnce = true;
        }

        BeginFrame(++m_GpuFrameCounter);
        UpdateDirectionalClipmaps(inputs.DirectionalLight, inputs.CameraWorldPos);
        UpdateLocalLights(inputs.LocalLights);

        for (const BoundingBox& prevBounds : m_PrevDynamicBounds)
            (void)InvalidateWorldBounds(prevBounds);
        for (const BoundingBox& curBounds : dynamicCasterBounds)
            (void)InvalidateWorldBounds(curBounds);
        m_PrevDynamicBounds.assign(dynamicCasterBounds.begin(), dynamicCasterBounds.end());

        // Consume zero-stall GPU page request readback from the ring slot whose fence already retired at BeginFrame.
        const uint32 slot = rhi->GetFrameResourceIndex() % MAX_SWAPCHAIN_BUFFERS;
        if (m_ReadbackPending[slot] && m_PageRequestReadbacks[slot])
        {
            const void* rawPtr = m_PageRequestReadbacks[slot]->GetMappedPointer();
            const uint32 readMaps = (std::min)(m_ReadbackVirtualMaps[slot], m_ActiveVirtualMapCount);
            if (rawPtr && readMaps > 0u)
            {
                const auto* words64 = static_cast<const uint64*>(rawPtr);
                constexpr uint32 kPairsPerMap = VSM_PAGES_PER_MAP / 2u;
                for (uint32 vmId = 0u; vmId < readMaps; ++vmId)
                {
                    if (!m_VirtualMapSlotInUse[vmId])
                        continue;
                    const uint32 basePair = vmId * kPairsPerMap;
                    for (uint32 p = 0u; p < kPairsPerMap; ++p)
                    {
                        const uint64 pair = words64[basePair + p];
                        if (pair == 0ull)
                            continue;
                        const uint32 lo = static_cast<uint32>(pair & 0xFFFFFFFFull);
                        const uint32 hi = static_cast<uint32>(pair >> 32u);
                        const uint32 idx0 = p * 2u;
                        if ((lo & VSM_PAGE_FLAG_REQUESTED) != 0u)
                            (void)MarkPage(vmId, idx0 & (VSM_PAGE_TABLE_DIM - 1u), idx0 / VSM_PAGE_TABLE_DIM);
                        if ((hi & VSM_PAGE_FLAG_REQUESTED) != 0u)
                        {
                            const uint32 idx1 = idx0 + 1u;
                            (void)MarkPage(vmId, idx1 & (VSM_PAGE_TABLE_DIM - 1u), idx1 / VSM_PAGE_TABLE_DIM);
                        }
                    }
                }
            }
            m_ReadbackPending[slot] = false;
        }

        // Warm-start bootstrap for cold frames before the first GPU page-request readback arrives.
        if (m_RequestedPages.empty() && VSMIsFiniteMat4(inputs.InvViewProj) && VSMIsFiniteVec3(inputs.CameraWorldPos))
        {
            (void)MarkPagesForWorldPoint(inputs.CameraWorldPos, inputs.CameraWorldPos);
            constexpr f32 kSeedDepths[2] = { 0.85f, 0.965f };
            for (f32 d : kSeedDepths)
            {
                for (uint32 sy = 0u; sy < 3u; ++sy)
                {
                    const f32 v = 0.25f + 0.25f * static_cast<f32>(sy);
                    for (uint32 sx = 0u; sx < 3u; ++sx)
                    {
                        const f32 u = 0.25f + 0.25f * static_cast<f32>(sx);
                        const vec3 wp = ReconstructWorldPositionCPU(vec2(u, v), d, inputs.InvViewProj);
                        (void)MarkPagesForWorldPoint(wp, inputs.CameraWorldPos);
                    }
                }
            }
        }

        // Allocate coarser directional clipmaps BEFORE finer ones so fallback levels are never starved under budget.
        if (m_RequestedPages.size() > 1u)
        {
            const uint32 clipmapCount = m_Config.ClipmapLevelCount;
            std::sort(m_RequestedPages.begin(), m_RequestedPages.end(), [clipmapCount](const PageRequestKey& a, const PageRequestKey& b)
            {
                const bool aClip = a.VirtualMapId < clipmapCount;
                const bool bClip = b.VirtualMapId < clipmapCount;
                if (aClip != bClip)
                    return aClip;
                if (a.VirtualMapId != b.VirtualMapId)
                    return aClip ? (a.VirtualMapId > b.VirtualMapId) : (a.VirtualMapId < b.VirtualMapId);
                if (a.WrappedPageY != b.WrappedPageY)
                    return a.WrappedPageY < b.WrappedPageY;
                return a.WrappedPageX < b.WrappedPageX;
            });
        }

        AllocateRequestedPages();

        if (!m_DirtyPages.empty())
        {
            outBatch = m_DirtyPages;
            const uint32 clipmapCount = m_Config.ClipmapLevelCount;
            // Render coarser directional clipmaps first so hierarchical fallback covers the whole screen immediately.
            std::sort(outBatch.begin(), outBatch.end(), [clipmapCount](const VSMDirtyPageJob& a, const VSMDirtyPageJob& b)
            {
                const bool aClip = a.VirtualMapId < clipmapCount;
                const bool bClip = b.VirtualMapId < clipmapCount;
                if (aClip != bClip)
                    return aClip;
                if (a.VirtualMapId != b.VirtualMapId)
                    return aClip ? (a.VirtualMapId > b.VirtualMapId) : (a.VirtualMapId < b.VirtualMapId);
                if (a.WrappedPageY != b.WrappedPageY)
                    return a.WrappedPageY < b.WrappedPageY;
                return a.WrappedPageX < b.WrappedPageX;
            });

            const uint32 budget = std::clamp(inputs.MaxDirtyPagesPerFrame, 1u, VSM_MAX_PHYSICAL_PAGES);
            if (outBatch.size() > budget)
                outBatch.resize(budget);
        }

        return true;
    }

    void VirtualShadowMapManager::CommitRenderedDirtyPages(std::span<const VSMDirtyPageJob> renderedBatch)
    {
        if (!m_Initialized)
            return;

        for (const VSMDirtyPageJob& job : renderedBatch)
        {
            if (job.VirtualMapId < m_PageTables.size() && !m_PageTables[job.VirtualMapId].empty())
            {
                const uint32 localIdx = static_cast<uint32>(job.WrappedPageY) * VSM_PAGE_TABLE_DIM + job.WrappedPageX;
                VSMPageTableEntry& entry = m_PageTables[job.VirtualMapId][localIdx];
                if (IsVSMPageValid(entry.PackedState) && UnpackVSMPagePhysicalIndex(entry.PackedState) == job.PhysicalIndex)
                {
                    entry.PackedState &= ~(VSM_PAGE_FLAG_DIRTY | VSM_PAGE_FLAG_DYNAMIC_DIRTY | VSM_PAGE_FLAG_UNCACHED);
                    entry.PackedState |= VSM_PAGE_FLAG_STATIC_CACHED;
                }
            }

            if (job.PhysicalIndex < m_PhysicalPool.size())
            {
                PhysicalSlot& slot = m_PhysicalPool[job.PhysicalIndex];
                if (slot.Info.Resident && slot.Info.OwnerVirtualMapId == job.VirtualMapId &&
                    slot.Info.OwnerPageX == job.WrappedPageX && slot.Info.OwnerPageY == job.WrappedPageY)
                {
                    slot.Info.Dirty = false;
                    slot.Info.StaticCached = true;
                    slot.Info.LastRenderedFrame = m_FrameIndex;
                }
            }
        }

        m_DirtyPages.clear();
        m_Stats.DirtyPagesToRender = static_cast<uint32>(renderedBatch.size());

        uint32 staticCachedCount = 0u;
        for (const PhysicalSlot& slot : m_PhysicalPool)
        {
            if (slot.Info.Resident && slot.Info.StaticCached && !slot.Info.Dirty)
                ++staticCachedCount;
        }
        m_Stats.StaticCachedPhysicalPages = staticCachedCount;
    }

    mat4 VirtualShadowMapManager::BuildDirtyPageViewProj(
        const VSMDirtyPageJob& job,
        bool& outIsDirectional,
        uint32& outLevelOrFace) const noexcept
    {
        outIsDirectional = false;
        outLevelOrFace = 0u;
        if (!m_Initialized || job.VirtualMapId >= m_VirtualMaps.size())
            return mat4(1.0f);

        const VSMVirtualMapData& vm = m_VirtualMaps[job.VirtualMapId];
        outIsDirectional = (job.VirtualMapId < m_Config.ClipmapLevelCount);
        outLevelOrFace = vm.FaceOrLevel;

        // Exact inverse of ComputeWrappedVSMPageCoord: wx = (vpx + offsetX) & 127, wy = (vpy - offsetY) & 127.
        const uint32 vpx = WrapVSMPageCoord(static_cast<int32>(job.WrappedPageX) - vm.PageOffsetX);
        const uint32 vpy = WrapVSMPageCoord(static_cast<int32>(job.WrappedPageY) + vm.PageOffsetY);

        mat4 tileMat(1.0f);
        tileMat[0][0] = static_cast<f32>(VSM_PAGE_TABLE_DIM);
        tileMat[1][1] = static_cast<f32>(VSM_PAGE_TABLE_DIM);
        tileMat[3][0] = static_cast<f32>(VSM_PAGE_TABLE_DIM) - 1.0f - 2.0f * static_cast<f32>(vpx);
        tileMat[3][1] = 2.0f * static_cast<f32>(vpy) + 1.0f - static_cast<f32>(VSM_PAGE_TABLE_DIM);
        return tileMat * vm.ViewProj;
    }

    bool VirtualShadowMapManager::DispatchMarkAndResolveGPU(
        RHI* rhi,
        RHITexture* depthTex,
        RHITexture* normalTex,
        RHITexture* physicalPoolTex,
        const VSMGpuFrameInputs& inputs,
        VSMGpuOutputs& outOutputs)
    {
        outOutputs = {};
        if (!rhi || !m_Initialized || !depthTex || !normalTex || !physicalPoolTex || !m_ShadowMaskTex)
            return false;
        if (!CanUseGPU() || m_GpuVirtualMapCapacity == 0u)
            return false;

        const uint32 screenW = depthTex->GetWidth();
        const uint32 screenH = depthTex->GetHeight();
        if (screenW == 0u || screenH == 0u || screenW != m_GpuScreenWidth || screenH != m_GpuScreenHeight)
            return false;

        const uint32 slot = rhi->GetFrameResourceIndex() % MAX_SWAPCHAIN_BUFFERS;
        RHIBuffer* metaBuf = m_MetadataBuffers[slot];
        RHIBuffer* pageTableBuf = m_PageTableBuffers[slot];
        RHIBuffer* readbackBuf = m_PageRequestReadbacks[slot];
        if (!metaBuf || !pageTableBuf || !readbackBuf || !m_PageRequestBuffer || !m_MarkStatsBuffer)
            return false;

        const uint32 gpuActiveMaps = (std::min)(m_ActiveVirtualMapCount, m_GpuVirtualMapCapacity);
        if (gpuActiveMaps == 0u)
            return false;

        // 1. Pack read-only VSM metadata ByteAddressBuffer (13,184 B: Clipmaps + LocalLights + VirtualMaps).
        if (m_MetadataStaging.size() < VSM_META_TOTAL_BYTES)
            m_MetadataStaging.resize(VSM_META_TOTAL_BYTES, 0u);
        std::memset(m_MetadataStaging.data(), 0, VSM_META_TOTAL_BYTES);
        if (!m_ClipmapLevels.empty())
        {
            const uint32 count = (std::min)(static_cast<uint32>(m_ClipmapLevels.size()), VSM_MAX_CLIPMAP_LEVELS);
            std::memcpy(m_MetadataStaging.data() + VSM_META_CLIPMAPS_OFFSET, m_ClipmapLevels.data(), count * sizeof(VSMClipmapLevelData));
        }
        if (!m_LocalLights.empty())
        {
            const uint32 count = (std::min)(static_cast<uint32>(m_LocalLights.size()), VSM_MAX_LOCAL_LIGHTS);
            std::memcpy(m_MetadataStaging.data() + VSM_META_LOCAL_LIGHTS_OFFSET, m_LocalLights.data(), count * sizeof(VSMLightData));
        }
        if (!m_VirtualMaps.empty())
        {
            const uint32 count = (std::min)(gpuActiveMaps, static_cast<uint32>(m_VirtualMaps.size()));
            std::memcpy(m_MetadataStaging.data() + VSM_META_VIRTUAL_MAPS_OFFSET, m_VirtualMaps.data(), count * sizeof(VSMVirtualMapData));
        }
        metaBuf->SetData(m_MetadataStaging.data(), VSM_META_TOTAL_BYTES);

        // 2. Pack contiguous active virtual page tables into the frame's upload StructuredBuffer (16 B/entry).
        const uint32 totalPages = gpuActiveMaps * VSM_PAGES_PER_MAP;
        if (m_PageTableStaging.size() < totalPages)
            m_PageTableStaging.resize(totalPages, VSMPageTableEntry{});
        for (uint32 vmId = 0u; vmId < gpuActiveMaps; ++vmId)
        {
            VSMPageTableEntry* dst = m_PageTableStaging.data() + vmId * VSM_PAGES_PER_MAP;
            if (vmId < m_PageTables.size() && m_PageTables[vmId].size() == VSM_PAGES_PER_MAP)
            {
                std::memcpy(dst, m_PageTables[vmId].data(), VSM_PAGES_PER_MAP * sizeof(VSMPageTableEntry));
            }
            else
            {
                for (uint32 k = 0u; k < VSM_PAGES_PER_MAP; ++k)
                    dst[k] = VSMPageTableEntry{};
            }
        }
        pageTableBuf->SetData(m_PageTableStaging.data(), totalPages * static_cast<uint32>(sizeof(VSMPageTableEntry)));

        VSMParams params = BuildGPUParams(screenW, screenH, inputs.InvViewProj, inputs.CameraWorldPos, inputs.CameraNearZ);
        params.Counts[2] = gpuActiveMaps;

        const uint32 groupsX = (screenW + 7u) / 8u;
        const uint32 groupsY = (screenH + 7u) / 8u;
        const uint32 clearGroups = (totalPages + 63u) / 64u;
        const uint32 reqCopyBytes = totalPages * static_cast<uint32>(sizeof(uint32));

        // 3. Clear page request flags & atomic stats buffer.
        bool ok = IsSuccess(rhi->BindPipeline(m_ClearRequestsPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&params, sizeof(VSMParams), 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_PageRequestBuffer, 0)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_MarkStatsBuffer, 1)) &&
            IsSuccess(rhi->Dispatch(clearGroups, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_PageRequestBuffer)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_MarkStatsBuffer));

        // 4. Mark visible screen pixels' virtual pages and schedule zero-stall async readback.
        if (ok)
        {
            ok = IsSuccess(rhi->BindPipeline(m_MarkPagesPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(VSMParams), 2)) &&
                IsSuccess(rhi->BindTexture(depthTex, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
                IsSuccess(rhi->BindStorageBuffer(metaBuf, 0)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(m_PageRequestBuffer, 0)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(m_MarkStatsBuffer, 1)) &&
                IsSuccess(rhi->Dispatch(groupsX, groupsY, 1u)) &&
                IsSuccess(rhi->TransitionStorageBufferToCopySource(m_PageRequestBuffer)) &&
                IsSuccess(rhi->CopyBufferToReadback(m_PageRequestBuffer, readbackBuf, reqCopyBytes));
            if (ok)
            {
                m_ReadbackVirtualMaps[slot] = gpuActiveMaps;
                m_ReadbackPending[slot] = true;
            }
        }

        // 5. Resolve screen-space directional & local-light shadow mask via 9-tap cross-page PCF.
        if (ok)
        {
            ok = IsSuccess(rhi->BindPipeline(m_ResolveShadowPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(VSMParams), 2)) &&
                IsSuccess(rhi->BindTexture(depthTex, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
                IsSuccess(rhi->BindTexture(normalTex, MAX_MATERIAL_TEXTURE_SLOTS + 1)) &&
                IsSuccess(rhi->BindTexture(physicalPoolTex, MAX_MATERIAL_TEXTURE_SLOTS + 2)) &&
                IsSuccess(rhi->BindStorageBuffer(metaBuf, 0)) &&
                IsSuccess(rhi->BindStorageBuffer(pageTableBuf, 1)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_ShadowMaskTex, 0)) &&
                IsSuccess(rhi->Dispatch(groupsX, groupsY, 1u));
        }

        (void)rhi->BindComputeStorageTexture(nullptr, 0);
        (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 2);
        if (!ok)
            return false;

        // Transition ShadowMask UAV -> ShaderResource for subsequent Bindless space4 read in lightingPS.
        RHI::RHIResourceBarrier maskBarrier{};
        maskBarrier.texture = m_ShadowMaskTex;
        maskBarrier.targetState = RHI::ERHIResourceState::ShaderResource;
        if (IsFailure(rhi->ResourceBarriers(&maskBarrier, 1u)))
            return false;

        const uint32 maskIdx = rhi->GetBindlessIndex(m_ShadowMaskTex);
        if (maskIdx == RHI::INVALID_BINDLESS_INDEX)
            return false;

        outOutputs.ShadowMaskBindlessIndex = maskIdx;
        outOutputs.Active = true;
        outOutputs.DebugView = inputs.DebugView;
        outOutputs.Stats = m_Stats;
        return true;
    }

    // -------------------------------------------------------------------------
    // Internal Virtual Map & Page Helpers
    // -------------------------------------------------------------------------
    void VirtualShadowMapManager::EnsureVirtualMapTableAllocated(uint32 virtualMapId)
    {
        if (virtualMapId >= m_PageTables.size())
            return;
        if (m_PageTables[virtualMapId].empty())
        {
            m_PageTables[virtualMapId].assign(VSM_PAGES_PER_MAP, VSMPageTableEntry{});
            for (VSMPageTableEntry& entry : m_PageTables[virtualMapId])
                entry.VirtualMapId = virtualMapId;
        }
    }

    void VirtualShadowMapManager::ReleaseVirtualMapPages(uint32 virtualMapId)
    {
        if (virtualMapId >= m_PageTables.size() || m_PageTables[virtualMapId].empty())
            return;

        auto& table = m_PageTables[virtualMapId];
        for (VSMPageTableEntry& entry : table)
        {
            if (IsVSMPageValid(entry.PackedState))
            {
                const uint16 physIdx = UnpackVSMPagePhysicalIndex(entry.PackedState);
                if (physIdx < m_PhysicalPool.size())
                {
                    LruRemove(physIdx);
                    PhysicalSlot& slot = m_PhysicalPool[physIdx];
                    slot.Info.OwnerVirtualMapId = UINT32_MAX;
                    slot.Info.OwnerPageX = 0u;
                    slot.Info.OwnerPageY = 0u;
                    slot.Info.LastUsedFrame = 0u;
                    slot.Info.LastRenderedFrame = 0u;
                    slot.Info.Resident = false;
                    slot.Info.StaticCached = false;
                    slot.Info.Dirty = false;
                    m_FreeList.push_back(physIdx);
                }
            }
            entry = VSMPageTableEntry{};
            entry.VirtualMapId = virtualMapId;
        }
    }

    void VirtualShadowMapManager::InvalidatePageEntry(
        uint32 virtualMapId,
        uint32 wrappedX,
        uint32 wrappedY,
        bool dynamicInvalidation)
    {
        if (virtualMapId >= m_PageTables.size() || m_PageTables[virtualMapId].empty())
            return;
        if (wrappedX >= VSM_PAGE_TABLE_DIM || wrappedY >= VSM_PAGE_TABLE_DIM)
            return;

        VSMPageTableEntry& entry = m_PageTables[virtualMapId][wrappedY * VSM_PAGE_TABLE_DIM + wrappedX];
        if (!IsVSMPageValid(entry.PackedState))
            return;

        const uint16 physIdx = UnpackVSMPagePhysicalIndex(entry.PackedState);
        entry.PackedState &= ~VSM_PAGE_FLAG_STATIC_CACHED;
        entry.PackedState |= VSM_PAGE_FLAG_DIRTY | (dynamicInvalidation ? VSM_PAGE_FLAG_DYNAMIC_DIRTY : VSM_PAGE_FLAG_UNCACHED);

        if (physIdx < m_PhysicalPool.size())
        {
            m_PhysicalPool[physIdx].Info.StaticCached = false;
            m_PhysicalPool[physIdx].Info.Dirty = true;
        }
    }

    void VirtualShadowMapManager::InvalidateVirtualMap(uint32 virtualMapId)
    {
        if (virtualMapId >= m_PageTables.size() || m_PageTables[virtualMapId].empty())
            return;

        auto& table = m_PageTables[virtualMapId];
        for (uint32 idx = 0u; idx < VSM_PAGES_PER_MAP; ++idx)
        {
            VSMPageTableEntry& entry = table[idx];
            if (!IsVSMPageValid(entry.PackedState))
                continue;

            const uint16 physIdx = UnpackVSMPagePhysicalIndex(entry.PackedState);
            entry.PackedState &= ~VSM_PAGE_FLAG_STATIC_CACHED;
            entry.PackedState |= (VSM_PAGE_FLAG_DIRTY | VSM_PAGE_FLAG_UNCACHED);
            if (physIdx < m_PhysicalPool.size())
            {
                m_PhysicalPool[physIdx].Info.StaticCached = false;
                m_PhysicalPool[physIdx].Info.Dirty = true;
            }
        }
    }

    void VirtualShadowMapManager::InvalidateClipmapBorderStrip(
        uint32 levelIndex,
        int32 oldOffsetX,
        int32 oldOffsetY,
        int32 newOffsetX,
        int32 newOffsetY)
    {
        const int32 dx = newOffsetX - oldOffsetX;
        const int32 dy = newOffsetY - oldOffsetY;
        const int32 dim = static_cast<int32>(VSM_PAGE_TABLE_DIM);

        if (std::abs(dx) >= dim || std::abs(dy) >= dim)
        {
            InvalidateVirtualMap(levelIndex);
            return;
        }

        // Invalidate newly entered X columns (toroidal wrap)
        if (dx > 0)
        {
            for (int32 vx = dim - dx; vx < dim; ++vx)
            {
                const uint32 wx = WrapVSMPageCoord(vx + newOffsetX);
                for (uint32 wy = 0u; wy < VSM_PAGE_TABLE_DIM; ++wy)
                    InvalidatePageEntry(levelIndex, wx, wy, false);
            }
        }
        else if (dx < 0)
        {
            for (int32 vx = 0; vx < -dx; ++vx)
            {
                const uint32 wx = WrapVSMPageCoord(vx + newOffsetX);
                for (uint32 wy = 0u; wy < VSM_PAGE_TABLE_DIM; ++wy)
                    InvalidatePageEntry(levelIndex, wx, wy, false);
            }
        }

        // Invalidate newly entered Y rows (remember uv.y flips light-space +Y)
        if (dy > 0)
        {
            for (int32 vy = 0; vy < dy; ++vy)
            {
                const uint32 wy = WrapVSMPageCoord(vy - newOffsetY);
                for (uint32 wx = 0u; wx < VSM_PAGE_TABLE_DIM; ++wx)
                    InvalidatePageEntry(levelIndex, wx, wy, false);
            }
        }
        else if (dy < 0)
        {
            for (int32 vy = dim + dy; vy < dim; ++vy)
            {
                const uint32 wy = WrapVSMPageCoord(vy - newOffsetY);
                for (uint32 wx = 0u; wx < VSM_PAGE_TABLE_DIM; ++wx)
                    InvalidatePageEntry(levelIndex, wx, wy, false);
            }
        }
    }

    uint32 VirtualShadowMapManager::AllocateContiguousVirtualMaps(uint32 count)
    {
        if (count == 0u || count > VSM_MAX_VIRTUAL_MAPS)
            return UINT32_MAX;

        const uint32 startSearch = m_Config.ClipmapLevelCount;
        uint32 runStart = startSearch;
        uint32 runLen = 0u;

        for (uint32 i = startSearch; i < VSM_MAX_VIRTUAL_MAPS; ++i)
        {
            if (!m_VirtualMapSlotInUse[i])
            {
                if (runLen == 0u)
                    runStart = i;
                ++runLen;
                if (runLen == count)
                {
                    for (uint32 k = 0u; k < count; ++k)
                    {
                        m_VirtualMapSlotInUse[runStart + k] = true;
                        EnsureVirtualMapTableAllocated(runStart + k);
                    }
                    return runStart;
                }
            }
            else
            {
                runLen = 0u;
            }
        }
        return UINT32_MAX;
    }

    void VirtualShadowMapManager::FreeContiguousVirtualMaps(uint32 firstIndex, uint32 count)
    {
        for (uint32 k = 0u; k < count; ++k)
        {
            const uint32 idx = firstIndex + k;
            if (idx >= m_Config.ClipmapLevelCount && idx < VSM_MAX_VIRTUAL_MAPS)
            {
                ReleaseVirtualMapPages(idx);
                m_VirtualMapSlotInUse[idx] = false;
                m_VirtualMaps[idx] = VSMVirtualMapData{};
            }
        }
    }

    // -------------------------------------------------------------------------
    // O(1) Intrusive LRU Doubly-Linked List
    // -------------------------------------------------------------------------
    void VirtualShadowMapManager::LruPushFront(uint16 physIdx) noexcept
    {
        PhysicalSlot& node = m_PhysicalPool[physIdx];
        node.LruPrev = VSM_INVALID_PHYSICAL_PAGE;
        node.LruNext = m_LruHead;
        if (m_LruHead != VSM_INVALID_PHYSICAL_PAGE)
            m_PhysicalPool[m_LruHead].LruPrev = physIdx;
        else
            m_LruTail = physIdx;
        m_LruHead = physIdx;
    }

    void VirtualShadowMapManager::LruRemove(uint16 physIdx) noexcept
    {
        PhysicalSlot& node = m_PhysicalPool[physIdx];
        const uint16 prev = node.LruPrev;
        const uint16 next = node.LruNext;

        if (prev != VSM_INVALID_PHYSICAL_PAGE)
            m_PhysicalPool[prev].LruNext = next;
        else if (m_LruHead == physIdx)
            m_LruHead = next;

        if (next != VSM_INVALID_PHYSICAL_PAGE)
            m_PhysicalPool[next].LruPrev = prev;
        else if (m_LruTail == physIdx)
            m_LruTail = prev;

        node.LruPrev = VSM_INVALID_PHYSICAL_PAGE;
        node.LruNext = VSM_INVALID_PHYSICAL_PAGE;
    }

    void VirtualShadowMapManager::LruTouch(uint16 physIdx) noexcept
    {
        if (m_LruHead == physIdx)
            return;
        LruRemove(physIdx);
        LruPushFront(physIdx);
    }

    uint16 VirtualShadowMapManager::FindEvictableLruPage() const noexcept
    {
        uint16 cur = m_LruTail;
        while (cur != VSM_INVALID_PHYSICAL_PAGE)
        {
            const PhysicalSlot& slot = m_PhysicalPool[cur];
            if (slot.Info.Resident && slot.Info.LastUsedFrame < m_FrameIndex)
                return cur;
            cur = slot.LruPrev;
        }
        return VSM_INVALID_PHYSICAL_PAGE;
    }

    // -------------------------------------------------------------------------
    // Per-Frame Update
    // -------------------------------------------------------------------------
    void VirtualShadowMapManager::BeginFrame(uint32 frameIndex)
    {
        if (!m_Initialized)
            return;

        // Guarantee monotonic frame counter (> 0 so LastUsedFrame=0 is always older than frame 1+).
        m_FrameIndex = (frameIndex > 0u) ? frameIndex : (m_FrameIndex + 1u);

        // Clear REQUESTED bits from previous frame in O(previous requested count).
        for (const PageRequestKey& key : m_RequestedPages)
        {
            if (key.VirtualMapId < m_PageTables.size() && !m_PageTables[key.VirtualMapId].empty())
            {
                const uint32 localIdx = static_cast<uint32>(key.WrappedPageY) * VSM_PAGE_TABLE_DIM + key.WrappedPageX;
                m_PageTables[key.VirtualMapId][localIdx].PackedState &= ~VSM_PAGE_FLAG_REQUESTED;
            }
        }
        m_RequestedPages.clear();
        m_DirtyPages.clear();

        m_Stats.FrameIndex = m_FrameIndex;
        m_Stats.MaxPhysicalPages = m_Config.MaxPhysicalPages;
        m_Stats.RequestedPagesThisFrame = 0u;
        m_Stats.CachedPageHitsThisFrame = 0u;
        m_Stats.NewlyAllocatedPagesThisFrame = 0u;
        m_Stats.EvictedPagesThisFrame = 0u;
        m_Stats.DirtyPagesToRender = 0u;
        m_Stats.BudgetDeniedPagesThisFrame = 0u;
    }

    void VirtualShadowMapManager::UpdateDirectionalClipmaps(
        const VSMDirectionalLightDesc& light,
        const vec3& cameraWorldPos)
    {
        if (!m_Initialized)
            return;

        m_DirectionalLight = light;
        if (!light.Enabled || !VSMIsFiniteVec3(light.Direction) || !VSMIsFiniteVec3(cameraWorldPos))
        {
            m_Stats.ActiveClipmapLevels = 0u;
            return;
        }

        const vec3 dir = VSMSafeNormalize(light.Direction, vec3(0.0f, -1.0f, 0.0f));
        const vec3 up = ChooseStableUp(dir);
        const bool directionChanged = !m_HasDirectionalHistory || (glm::dot(m_LastDirectionalDir, dir) < 0.999999f);
        m_LastDirectionalDir = dir;
        m_HasDirectionalHistory = true;

        // Stable light-space orthonormal basis independent of camera orientation/position.
        const mat4 lightAxes = glm::lookAtLH(vec3(0.0f), dir, up);
        const mat4 lightAxesInv = glm::inverse(lightAxes);
        const vec3 camLS = vec3(lightAxes * vec4(cameraWorldPos, 1.0f));

        for (uint32 level = 0u; level < m_Config.ClipmapLevelCount; ++level)
        {
            const f32 worldExtent = m_Config.ClipmapBaseWorldExtent * static_cast<f32>(1u << level);
            const f32 halfExtent = worldExtent * 0.5f;
            const f32 pageWorldSize = worldExtent / static_cast<f32>(VSM_PAGE_TABLE_DIM);
            const f32 texelWorldSize = worldExtent / static_cast<f32>(VSM_VIRTUAL_RES);

            // World-space page-aligned snapping (exact integer multiple of 128 texels -> zero texel shimmer).
            const int32 pageOffsetX = static_cast<int32>(std::floor(camLS.x / pageWorldSize));
            const int32 pageOffsetY = static_cast<int32>(std::floor(camLS.y / pageWorldSize));
            const f32 zSnapStep = (std::max)(worldExtent, 256.0f);
            const int32 zOrigin = static_cast<int32>(std::floor(camLS.z / zSnapStep));

            const vec3 snappedCenterLS(
                static_cast<f32>(pageOffsetX) * pageWorldSize,
                static_cast<f32>(pageOffsetY) * pageWorldSize,
                static_cast<f32>(zOrigin) * zSnapStep);
            const vec3 snappedCenterWorld = vec3(lightAxesInv * vec4(snappedCenterLS, 1.0f));

            const f32 depthRange = (std::max)(worldExtent * 4.0f, 1024.0f);
            const f32 pullback = depthRange * 0.5f;
            // Construct shadowView directly from the invariant lightAxes rotation and integer-page translation
            // so float32 lookAt re-orthonormalization cannot introduce sub-texel rotation drift at 16K resolution.
            mat4 shadowView = lightAxes;
            shadowView[3] = vec4(-snappedCenterLS.x, -snappedCenterLS.y, pullback - snappedCenterLS.z, 1.0f);
            const mat4 shadowProj = glm::orthoLH_ZO(-halfExtent, halfExtent, -halfExtent, halfExtent, 0.0f, depthRange);
            const mat4 shadowViewProj = shadowProj * shadowView;

            ClipmapHistory& history = m_ClipmapHistories[level];
            if (!history.Valid || directionChanged || history.ZOrigin != zOrigin)
            {
                InvalidateVirtualMap(level);
            }
            else if (history.PageOffsetX != pageOffsetX || history.PageOffsetY != pageOffsetY)
            {
                InvalidateClipmapBorderStrip(level, history.PageOffsetX, history.PageOffsetY, pageOffsetX, pageOffsetY);
            }

            history.Valid = true;
            history.PageOffsetX = pageOffsetX;
            history.PageOffsetY = pageOffsetY;
            history.ZOrigin = zOrigin;

            VSMClipmapLevelData& dst = m_ClipmapLevels[level];
            dst.ViewProj = shadowViewProj;
            dst.WorldCenterAndExtent = vec4(snappedCenterWorld, worldExtent);
            dst.ResolutionParams = vec4(pageWorldSize, texelWorldSize, depthRange, light.DepthBias);
            dst.PageOffsetX = pageOffsetX;
            dst.PageOffsetY = pageOffsetY;
            dst.VirtualMapIndex = level;
            dst.LevelIndex = level;

            VSMVirtualMapData& vm = m_VirtualMaps[level];
            vm.ViewProj = shadowViewProj;
            vm.PageOffsetX = pageOffsetX;
            vm.PageOffsetY = pageOffsetY;
            vm.LightIndex = 0u;
            vm.FaceOrLevel = level;
        }

        m_Stats.ActiveClipmapLevels = m_Config.ClipmapLevelCount;
    }

    void VirtualShadowMapManager::UpdateLocalLights(std::span<const VSMLocalLightDesc> lights)
    {
        if (!m_Initialized)
            return;

        m_LocalLights.clear();
        const uint32 maxLights = (std::min)(static_cast<uint32>(lights.size()), VSM_MAX_LOCAL_LIGHTS);

        for (uint32 i = 0u; i < maxLights; ++i)
        {
            const VSMLocalLightDesc& src = lights[i];
            if (src.LightType != VSM_LIGHT_TYPE_SPOT && src.LightType != VSM_LIGHT_TYPE_POINT)
                continue;
            if (!VSMIsFiniteVec3(src.Position) || !std::isfinite(src.Range) || src.Range <= 0.1f)
                continue;

            const uint32 requiredMaps = (src.LightType == VSM_LIGHT_TYPE_POINT) ? 6u : 1u;
            const vec3 normDir = VSMSafeNormalize(src.Direction, vec3(0.0f, -1.0f, 0.0f));
            const f32 clampedInner = std::clamp(src.SpotInnerAngleDeg, 0.5f, 88.5f);
            const f32 clampedOuter = std::clamp(src.SpotOuterAngleDeg, clampedInner, 89.0f);

            auto it = m_LocalLightCache.find(src.LightId);
            bool needInvalidate = false;
            if (it == m_LocalLightCache.end() || it->second.VirtualMapCount != requiredMaps || it->second.LightType != src.LightType)
            {
                if (it != m_LocalLightCache.end())
                    FreeContiguousVirtualMaps(it->second.FirstVirtualMapIndex, it->second.VirtualMapCount);

                const uint32 firstVm = AllocateContiguousVirtualMaps(requiredMaps);
                if (firstVm == UINT32_MAX)
                    continue; // Out of virtual map slots

                LocalLightCacheEntry entry{};
                entry.FirstVirtualMapIndex = firstVm;
                entry.VirtualMapCount = requiredMaps;
                entry.LightType = src.LightType;
                it = m_LocalLightCache.insert_or_assign(src.LightId, entry).first;
                needInvalidate = true;
            }
            else
            {
                const LocalLightCacheEntry& prev = it->second;
                const bool posChanged = glm::dot(prev.Position - src.Position, prev.Position - src.Position) > 1.0e-8f;
                const bool dirChanged = (src.LightType == VSM_LIGHT_TYPE_SPOT) && (glm::dot(prev.Direction, normDir) < 0.999999f);
                const bool rangeChanged = std::abs(prev.Range - src.Range) > 1.0e-4f;
                const bool coneChanged = (src.LightType == VSM_LIGHT_TYPE_SPOT) &&
                    (std::abs(prev.SpotOuterAngleDeg - clampedOuter) > 1.0e-3f);
                needInvalidate = posChanged || dirChanged || rangeChanged || coneChanged;
            }

            LocalLightCacheEntry& cached = it->second;
            cached.Position = src.Position;
            cached.Direction = normDir;
            cached.Range = src.Range;
            cached.SpotInnerAngleDeg = clampedInner;
            cached.SpotOuterAngleDeg = clampedOuter;
            cached.LastSeenFrame = m_FrameIndex;

            const uint32 localLightIndex = static_cast<uint32>(m_LocalLights.size());
            const f32 nearZ = 0.05f;
            const f32 farZ = (std::max)(src.Range, 0.1f);

            bool validMatrices = true;
            if (src.LightType == VSM_LIGHT_TYPE_SPOT)
            {
                const vec3 up = ChooseStableUp(normDir);
                const f32 fovRad = std::clamp(glm::radians(clampedOuter * 2.0f), glm::radians(1.0f), glm::radians(179.0f));
                const mat4 view = glm::lookAtLH(src.Position, src.Position + normDir, up);
                const mat4 proj = glm::perspectiveLH_ZO(fovRad, 1.0f, nearZ, farZ);
                const mat4 vp = proj * view;
                if (!VSMIsFiniteMat4(vp))
                {
                    validMatrices = false;
                }
                else
                {
                    VSMVirtualMapData& vm = m_VirtualMaps[cached.FirstVirtualMapIndex];
                    vm.ViewProj = vp;
                    vm.PageOffsetX = 0;
                    vm.PageOffsetY = 0;
                    vm.LightIndex = localLightIndex;
                    vm.FaceOrLevel = 0u;
                }
            }
            else
            {
                const mat4 proj = glm::perspectiveLH_ZO(glm::radians(90.0f), 1.0f, nearZ, farZ);
                for (uint32 face = 0u; face < 6u; ++face)
                {
                    const mat4 view = glm::lookAtLH(src.Position, src.Position + kCubeFaceDirections[face], kCubeFaceUps[face]);
                    const mat4 vp = proj * view;
                    if (!VSMIsFiniteMat4(vp))
                    {
                        validMatrices = false;
                        break;
                    }
                    VSMVirtualMapData& vm = m_VirtualMaps[cached.FirstVirtualMapIndex + face];
                    vm.ViewProj = vp;
                    vm.PageOffsetX = 0;
                    vm.PageOffsetY = 0;
                    vm.LightIndex = localLightIndex;
                    vm.FaceOrLevel = face;
                }
            }

            if (!validMatrices)
                continue;

            if (needInvalidate)
            {
                for (uint32 f = 0u; f < cached.VirtualMapCount; ++f)
                    InvalidateVirtualMap(cached.FirstVirtualMapIndex + f);
            }

            VSMLightData gpuLight{};
            gpuLight.PositionAndRange = vec4(src.Position, farZ);
            gpuLight.DirectionAndStrength = vec4(normDir, std::clamp(src.ShadowStrength, 0.0f, 1.0f));
            gpuLight.SpotCosAndBias = vec4(
                std::cos(glm::radians(clampedInner)),
                std::cos(glm::radians(clampedOuter)),
                (std::max)(src.DepthBias, 0.0f),
                (std::max)(src.NormalBias, 0.0f));
            gpuLight.VirtualMapInfo[0] = cached.FirstVirtualMapIndex;
            gpuLight.VirtualMapInfo[1] = cached.VirtualMapCount;
            gpuLight.VirtualMapInfo[2] = src.LightType;
            gpuLight.VirtualMapInfo[3] = VSM_LIGHT_FLAG_ACTIVE | (src.IsDynamic ? VSM_LIGHT_FLAG_DYNAMIC : 0u);
            m_LocalLights.push_back(gpuLight);
        }

        // Prune removed lights and return their physical pages to the free list.
        for (auto it = m_LocalLightCache.begin(); it != m_LocalLightCache.end();)
        {
            if (it->second.LastSeenFrame != m_FrameIndex)
            {
                FreeContiguousVirtualMaps(it->second.FirstVirtualMapIndex, it->second.VirtualMapCount);
                it = m_LocalLightCache.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // Compute highest active virtual map index + 1 for shader bounds.
        uint32 maxActiveEnd = m_Config.ClipmapLevelCount;
        for (uint32 vmId = m_Config.ClipmapLevelCount; vmId < VSM_MAX_VIRTUAL_MAPS; ++vmId)
        {
            if (m_VirtualMapSlotInUse[vmId])
                maxActiveEnd = vmId + 1u;
        }
        m_ActiveVirtualMapCount = maxActiveEnd;
        m_Stats.ActiveLocalLights = static_cast<uint32>(m_LocalLights.size());
        m_Stats.ActiveVirtualMaps = m_ActiveVirtualMapCount;
    }

    // -------------------------------------------------------------------------
    // Clipmap Selection & CPU Page Request Marking
    // -------------------------------------------------------------------------
    VSMClipmapSelection VirtualShadowMapManager::ProjectToClipmapLevel(
        uint32 levelIndex,
        const vec3& worldPos) const noexcept
    {
        VSMClipmapSelection result{};
        if (!m_Initialized || levelIndex >= m_ClipmapLevels.size() || !m_DirectionalLight.Enabled)
            return result;

        const VSMClipmapLevelData& clip = m_ClipmapLevels[levelIndex];
        vec2 uv{};
        f32 depth = 1.0f;
        if (!ProjectPointToVSMCPU(worldPos, clip.ViewProj, 0.0f, uv, depth))
            return result;

        uint32 vPageX = 0u;
        uint32 vPageY = 0u;
        VirtualUVToPageCoordsCPU(uv, vPageX, vPageY);

        uint32 wrappedX = 0u;
        uint32 wrappedY = 0u;
        ComputeWrappedVSMPageCoord(vPageX, vPageY, clip.PageOffsetX, clip.PageOffsetY, wrappedX, wrappedY);

        result.Valid = true;
        result.LevelIndex = levelIndex;
        result.VirtualMapId = clip.VirtualMapIndex;
        result.VirtualUV = uv;
        result.Depth = depth;
        result.VirtualPageX = vPageX;
        result.VirtualPageY = vPageY;
        result.WrappedPageX = wrappedX;
        result.WrappedPageY = wrappedY;
        result.VirtualTexelCoord = uv * static_cast<f32>(VSM_VIRTUAL_RES);
        return result;
    }

    VSMClipmapSelection VirtualShadowMapManager::SelectDirectionalClipmap(
        const vec3& worldPos,
        const vec3& cameraWorldPos) const noexcept
    {
        VSMClipmapSelection result{};
        if (!m_Initialized || m_ClipmapLevels.empty() || !m_DirectionalLight.Enabled)
            return result;

        const uint32 clipmapCount = static_cast<uint32>(m_ClipmapLevels.size());
        const uint32 startLevel = ComputeBaseClipmapLevelCPU(
            worldPos,
            cameraWorldPos,
            m_Config.ClipmapBaseWorldExtent,
            m_Config.ClipmapFootprintScale,
            clipmapCount);

        for (uint32 level = startLevel; level < clipmapCount; ++level)
        {
            const VSMClipmapLevelData& clip = m_ClipmapLevels[level];
            const f32 margin = (level + 1u < clipmapCount) ? (1.0f / static_cast<f32>(VSM_PAGE_TABLE_DIM)) : 0.0f;
            vec2 uv{};
            f32 depth = 1.0f;
            if (ProjectPointToVSMCPU(worldPos, clip.ViewProj, margin, uv, depth))
            {
                uint32 vPageX = 0u;
                uint32 vPageY = 0u;
                VirtualUVToPageCoordsCPU(uv, vPageX, vPageY);

                uint32 wrappedX = 0u;
                uint32 wrappedY = 0u;
                ComputeWrappedVSMPageCoord(vPageX, vPageY, clip.PageOffsetX, clip.PageOffsetY, wrappedX, wrappedY);

                result.Valid = true;
                result.LevelIndex = level;
                result.VirtualMapId = clip.VirtualMapIndex;
                result.VirtualUV = uv;
                result.Depth = depth;
                result.VirtualPageX = vPageX;
                result.VirtualPageY = vPageY;
                result.WrappedPageX = wrappedX;
                result.WrappedPageY = wrappedY;
                result.VirtualTexelCoord = uv * static_cast<f32>(VSM_VIRTUAL_RES);
                return result;
            }
        }

        return result;
    }

    uint32 VirtualShadowMapManager::MarkPage(uint32 virtualMapId, uint32 wrappedPageX, uint32 wrappedPageY)
    {
        if (!m_Initialized || virtualMapId >= m_ActiveVirtualMapCount ||
            wrappedPageX >= VSM_PAGE_TABLE_DIM || wrappedPageY >= VSM_PAGE_TABLE_DIM)
        {
            return 0u;
        }
        if (!m_VirtualMapSlotInUse[virtualMapId])
            return 0u;

        EnsureVirtualMapTableAllocated(virtualMapId);
        const uint32 localIdx = wrappedPageY * VSM_PAGE_TABLE_DIM + wrappedPageX;
        VSMPageTableEntry& entry = m_PageTables[virtualMapId][localIdx];
        if ((entry.PackedState & VSM_PAGE_FLAG_REQUESTED) != 0u)
            return 0u;

        entry.PackedState |= VSM_PAGE_FLAG_REQUESTED;
        m_RequestedPages.push_back(PageRequestKey{
            virtualMapId,
            static_cast<uint16>(wrappedPageX),
            static_cast<uint16>(wrappedPageY)
        });
        ++m_Stats.RequestedPagesThisFrame;
        return 1u;
    }

    uint32 VirtualShadowMapManager::MarkPagesForWorldPoint(const vec3& worldPos, const vec3& cameraWorldPos)
    {
        if (!m_Initialized || !VSMIsFiniteVec3(worldPos))
            return 0u;

        uint32 newlyMarked = 0u;

        // 1. Directional clipmap request
        if (m_DirectionalLight.Enabled)
        {
            const VSMClipmapSelection sel = SelectDirectionalClipmap(worldPos, cameraWorldPos);
            if (sel.Valid)
                newlyMarked += MarkPage(sel.VirtualMapId, sel.WrappedPageX, sel.WrappedPageY);
        }

        // 2. Local light (Spot / 6-face Point) requests
        for (const VSMLightData& light : m_LocalLights)
        {
            if ((light.VirtualMapInfo[3] & VSM_LIGHT_FLAG_ACTIVE) == 0u)
                continue;

            const vec3 lightPos(light.PositionAndRange);
            const f32 range = light.PositionAndRange.w;
            const vec3 toPoint = worldPos - lightPos;
            const f32 distSq = glm::dot(toPoint, toPoint);
            if (distSq > range * range || distSq <= 1.0e-8f)
                continue;

            const uint32 lightType = light.VirtualMapInfo[2];
            uint32 virtualMapIdx = light.VirtualMapInfo[0];

            if (lightType == VSM_LIGHT_TYPE_SPOT)
            {
                const vec3 lightDir(light.DirectionAndStrength);
                const f32 cosAngle = glm::dot(toPoint / std::sqrt(distSq), lightDir);
                if (cosAngle < light.SpotCosAndBias.y)
                    continue;
            }
            else if (lightType == VSM_LIGHT_TYPE_POINT)
            {
                const uint32 faceIdx = SelectVSMPointLightFace(toPoint);
                if (faceIdx >= light.VirtualMapInfo[1])
                    continue;
                virtualMapIdx += faceIdx;
            }
            else
            {
                continue;
            }

            if (virtualMapIdx >= m_ActiveVirtualMapCount)
                continue;

            const VSMVirtualMapData& vm = m_VirtualMaps[virtualMapIdx];
            vec2 uv{};
            f32 depth = 1.0f;
            if (ProjectPointToVSMCPU(worldPos, vm.ViewProj, 0.0f, uv, depth))
            {
                uint32 vPageX = 0u;
                uint32 vPageY = 0u;
                VirtualUVToPageCoordsCPU(uv, vPageX, vPageY);

                uint32 wrappedX = 0u;
                uint32 wrappedY = 0u;
                ComputeWrappedVSMPageCoord(vPageX, vPageY, vm.PageOffsetX, vm.PageOffsetY, wrappedX, wrappedY);
                newlyMarked += MarkPage(virtualMapIdx, wrappedX, wrappedY);
            }
        }

        return newlyMarked;
    }

    uint32 VirtualShadowMapManager::MarkRequestedPagesCPU(
        uint32 width,
        uint32 height,
        std::span<const f32> depthBuffer,
        const mat4& invViewProj,
        const vec3& cameraWorldPos)
    {
        if (!m_Initialized || width == 0u || height == 0u)
            return 0u;
        const sizet expected = static_cast<sizet>(width) * height;
        if (depthBuffer.size() < expected)
            return 0u;

        const vec2 invRes(1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height));
        uint32 newlyMarked = 0u;

        for (uint32 y = 0u; y < height; ++y)
        {
            for (uint32 x = 0u; x < width; ++x)
            {
                const f32 d = depthBuffer[static_cast<sizet>(y) * width + x];
                if (!std::isfinite(d) || d <= 0.0f || d >= 1.0f)
                    continue;

                const vec2 screenUV((static_cast<f32>(x) + 0.5f) * invRes.x, (static_cast<f32>(y) + 0.5f) * invRes.y);
                const vec3 worldPos = ReconstructWorldPositionCPU(screenUV, d, invViewProj);
                newlyMarked += MarkPagesForWorldPoint(worldPos, cameraWorldPos);
            }
        }

        return newlyMarked;
    }

    uint32 VirtualShadowMapManager::MarkRequestedPagesCPU(
        std::span<const vec3> worldPositions,
        const vec3& cameraWorldPos)
    {
        if (!m_Initialized)
            return 0u;

        uint32 newlyMarked = 0u;
        for (const vec3& pos : worldPositions)
            newlyMarked += MarkPagesForWorldPoint(pos, cameraWorldPos);
        return newlyMarked;
    }

    // -------------------------------------------------------------------------
    // Physical Page Pool Allocation & LRU Eviction
    // -------------------------------------------------------------------------
    void VirtualShadowMapManager::AllocateRequestedPages()
    {
        if (!m_Initialized)
            return;

        m_DirtyPages.clear();

        // Pass 1: Touch all already-resident requested pages FIRST so they move to MRU head
        // and cannot be evicted while allocating newly missed pages in the same frame.
        for (const PageRequestKey& req : m_RequestedPages)
        {
            if (req.VirtualMapId >= m_PageTables.size() || m_PageTables[req.VirtualMapId].empty())
                continue;

            const uint32 localIdx = static_cast<uint32>(req.WrappedPageY) * VSM_PAGE_TABLE_DIM + req.WrappedPageX;
            VSMPageTableEntry& entry = m_PageTables[req.VirtualMapId][localIdx];
            if (!IsVSMPageValid(entry.PackedState))
                continue;

            const uint16 physIdx = UnpackVSMPagePhysicalIndex(entry.PackedState);
            if (physIdx >= m_PhysicalPool.size())
                continue;

            PhysicalSlot& slot = m_PhysicalPool[physIdx];
            slot.Info.LastUsedFrame = m_FrameIndex;
            entry.LastUsedFrame = m_FrameIndex;
            LruTouch(physIdx);

            if ((entry.PackedState & VSM_PAGE_FLAG_DIRTY) != 0u)
            {
                m_DirtyPages.push_back(VSMDirtyPageJob{
                    req.VirtualMapId,
                    req.WrappedPageX,
                    req.WrappedPageY,
                    physIdx,
                    slot.Info.AtlasPageX,
                    slot.Info.AtlasPageY,
                    (entry.PackedState & VSM_PAGE_FLAG_UNCACHED) != 0u,
                    (entry.PackedState & VSM_PAGE_FLAG_DYNAMIC_DIRTY) != 0u
                });
            }
            else
            {
                ++m_Stats.CachedPageHitsThisFrame;
            }
        }

        // Pass 2: Allocate free physical pages or evict unreferenced LRU pages for cache misses.
        for (const PageRequestKey& req : m_RequestedPages)
        {
            if (req.VirtualMapId >= m_PageTables.size() || m_PageTables[req.VirtualMapId].empty())
                continue;

            const uint32 localIdx = static_cast<uint32>(req.WrappedPageY) * VSM_PAGE_TABLE_DIM + req.WrappedPageX;
            VSMPageTableEntry& entry = m_PageTables[req.VirtualMapId][localIdx];
            if (IsVSMPageValid(entry.PackedState))
                continue;

            uint16 physIdx = VSM_INVALID_PHYSICAL_PAGE;
            if (!m_FreeList.empty())
            {
                physIdx = m_FreeList.back();
                m_FreeList.pop_back();
            }
            else
            {
                physIdx = FindEvictableLruPage();
                if (physIdx == VSM_INVALID_PHYSICAL_PAGE)
                {
                    // Strict physical page pool budget enforcement: never exceed MaxPhysicalPages.
                    ++m_Stats.BudgetDeniedPagesThisFrame;
                    continue;
                }

                // Clear evicted owner's virtual page table entry before reassignment.
                PhysicalSlot& victim = m_PhysicalPool[physIdx];
                if (victim.Info.OwnerVirtualMapId < m_PageTables.size() &&
                    !m_PageTables[victim.Info.OwnerVirtualMapId].empty())
                {
                    const uint32 victimLocalIdx =
                        static_cast<uint32>(victim.Info.OwnerPageY) * VSM_PAGE_TABLE_DIM + victim.Info.OwnerPageX;
                    VSMPageTableEntry& victimEntry = m_PageTables[victim.Info.OwnerVirtualMapId][victimLocalIdx];
                    victimEntry.PackedState = VSM_INVALID_PHYSICAL_PAGE;
                    victimEntry.PhysicalAtlasXY = 0u;
                    victimEntry.LastUsedFrame = 0u;
                }
                LruRemove(physIdx);
                ++m_Stats.EvictedPagesThisFrame;
            }

            PhysicalSlot& slot = m_PhysicalPool[physIdx];
            slot.Info.OwnerVirtualMapId = req.VirtualMapId;
            slot.Info.OwnerPageX = req.WrappedPageX;
            slot.Info.OwnerPageY = req.WrappedPageY;
            slot.Info.LastUsedFrame = m_FrameIndex;
            slot.Info.Resident = true;
            slot.Info.StaticCached = false;
            slot.Info.Dirty = true;
            LruPushFront(physIdx);

            entry.PackedState = PackVSMPageState(
                physIdx,
                VSM_PAGE_FLAG_VALID | VSM_PAGE_FLAG_REQUESTED | VSM_PAGE_FLAG_DIRTY | VSM_PAGE_FLAG_UNCACHED);
            entry.PhysicalAtlasXY = PackVSMPhysicalAtlasXY(slot.Info.AtlasPageX, slot.Info.AtlasPageY);
            entry.LastUsedFrame = m_FrameIndex;
            entry.VirtualMapId = req.VirtualMapId;

            ++m_Stats.NewlyAllocatedPagesThisFrame;
            m_DirtyPages.push_back(VSMDirtyPageJob{
                req.VirtualMapId,
                req.WrappedPageX,
                req.WrappedPageY,
                physIdx,
                slot.Info.AtlasPageX,
                slot.Info.AtlasPageY,
                true,
                false
            });
        }

        m_Stats.FreePhysicalPages = static_cast<uint32>(m_FreeList.size());
        m_Stats.AllocatedPhysicalPages = m_Config.MaxPhysicalPages - m_Stats.FreePhysicalPages;
        m_Stats.DirtyPagesToRender = static_cast<uint32>(m_DirtyPages.size());

        uint32 staticCachedCount = 0u;
        for (const PhysicalSlot& slot : m_PhysicalPool)
        {
            if (slot.Info.Resident && slot.Info.StaticCached && !slot.Info.Dirty)
                ++staticCachedCount;
        }
        m_Stats.StaticCachedPhysicalPages = staticCachedCount;
    }

    void VirtualShadowMapManager::MarkDirtyPagesRendered()
    {
        if (!m_Initialized)
            return;

        for (const VSMDirtyPageJob& job : m_DirtyPages)
        {
            if (job.VirtualMapId < m_PageTables.size() && !m_PageTables[job.VirtualMapId].empty())
            {
                const uint32 localIdx = static_cast<uint32>(job.WrappedPageY) * VSM_PAGE_TABLE_DIM + job.WrappedPageX;
                VSMPageTableEntry& entry = m_PageTables[job.VirtualMapId][localIdx];
                if (IsVSMPageValid(entry.PackedState) && UnpackVSMPagePhysicalIndex(entry.PackedState) == job.PhysicalIndex)
                {
                    entry.PackedState &= ~(VSM_PAGE_FLAG_DIRTY | VSM_PAGE_FLAG_DYNAMIC_DIRTY | VSM_PAGE_FLAG_UNCACHED);
                    entry.PackedState |= VSM_PAGE_FLAG_STATIC_CACHED;
                }
            }

            if (job.PhysicalIndex < m_PhysicalPool.size())
            {
                PhysicalSlot& slot = m_PhysicalPool[job.PhysicalIndex];
                if (slot.Info.Resident && slot.Info.OwnerVirtualMapId == job.VirtualMapId &&
                    slot.Info.OwnerPageX == job.WrappedPageX && slot.Info.OwnerPageY == job.WrappedPageY)
                {
                    slot.Info.Dirty = false;
                    slot.Info.StaticCached = true;
                    slot.Info.LastRenderedFrame = m_FrameIndex;
                }
            }
        }

        m_DirtyPages.clear();
        m_Stats.DirtyPagesToRender = 0u;

        uint32 staticCachedCount = 0u;
        for (const PhysicalSlot& slot : m_PhysicalPool)
        {
            if (slot.Info.Resident && slot.Info.StaticCached && !slot.Info.Dirty)
                ++staticCachedCount;
        }
        m_Stats.StaticCachedPhysicalPages = staticCachedCount;
    }

    // -------------------------------------------------------------------------
    // Partial Dynamic World-Bounds Invalidation
    // -------------------------------------------------------------------------
    VSMInvalidationStats VirtualShadowMapManager::InvalidateWorldBounds(const BoundingBox& worldBounds)
    {
        VSMInvalidationStats stats{};
        if (!m_Initialized || !worldBounds.IsValid())
            return stats;

        const std::array<vec3, 8> corners = { {
            { worldBounds.min.x, worldBounds.min.y, worldBounds.min.z },
            { worldBounds.max.x, worldBounds.min.y, worldBounds.min.z },
            { worldBounds.min.x, worldBounds.max.y, worldBounds.min.z },
            { worldBounds.max.x, worldBounds.max.y, worldBounds.min.z },
            { worldBounds.min.x, worldBounds.min.y, worldBounds.max.z },
            { worldBounds.max.x, worldBounds.min.y, worldBounds.max.z },
            { worldBounds.min.x, worldBounds.max.y, worldBounds.max.z },
            { worldBounds.max.x, worldBounds.max.y, worldBounds.max.z }
        } };

        auto invalidateRectInVirtualMap = [&](uint32 vmId, int32 pageOffsetX, int32 pageOffsetY,
            uint32 minPX, uint32 maxPX, uint32 minPY, uint32 maxPY) -> uint32
        {
            if (vmId >= m_PageTables.size() || m_PageTables[vmId].empty())
                return 0u;

            uint32 invalidated = 0u;
            for (uint32 py = minPY; py <= maxPY; ++py)
            {
                for (uint32 px = minPX; px <= maxPX; ++px)
                {
                    uint32 wx = 0u;
                    uint32 wy = 0u;
                    ComputeWrappedVSMPageCoord(px, py, pageOffsetX, pageOffsetY, wx, wy);
                    const uint32 localIdx = wy * VSM_PAGE_TABLE_DIM + wx;
                    const VSMPageTableEntry& entry = m_PageTables[vmId][localIdx];
                    if (IsVSMPageValid(entry.PackedState) && (entry.PackedState & VSM_PAGE_FLAG_DYNAMIC_DIRTY) == 0u)
                    {
                        InvalidatePageEntry(vmId, wx, wy, true);
                        ++invalidated;
                    }
                }
            }
            return invalidated;
        };

        // 1. Directional clipmaps (orthographic projection)
        if (m_DirectionalLight.Enabled)
        {
            for (const VSMClipmapLevelData& clip : m_ClipmapLevels)
            {
                uint32 minPX = 0u, maxPX = 0u, minPY = 0u, maxPY = 0u;
                if (!ProjectAabbToVirtualPageRect(corners, clip.ViewProj, minPX, maxPX, minPY, maxPY))
                    continue;

                const uint32 count = invalidateRectInVirtualMap(
                    clip.VirtualMapIndex, clip.PageOffsetX, clip.PageOffsetY, minPX, maxPX, minPY, maxPY);
                if (count > 0u)
                {
                    ++stats.AffectedVirtualMapCount;
                    stats.InvalidatedPageCount += count;
                }
            }
        }

        // 2. Local lights (Spot & 6-face Point)
        for (const VSMLightData& light : m_LocalLights)
        {
            if ((light.VirtualMapInfo[3] & VSM_LIGHT_FLAG_ACTIVE) == 0u)
                continue;

            const vec3 lightPos(light.PositionAndRange);
            const f32 range = light.PositionAndRange.w;
            const vec3 closest = glm::clamp(lightPos, worldBounds.min, worldBounds.max);
            const vec3 diff = closest - lightPos;
            if (glm::dot(diff, diff) > range * range)
                continue;

            const uint32 firstVm = light.VirtualMapInfo[0];
            const uint32 vmCount = light.VirtualMapInfo[1];
            const bool lightInsideBox = worldBounds.Contains(lightPos);

            for (uint32 f = 0u; f < vmCount; ++f)
            {
                const uint32 vmId = firstVm + f;
                if (vmId >= m_ActiveVirtualMapCount)
                    continue;

                uint32 minPX = 0u, maxPX = VSM_PAGE_TABLE_DIM - 1u;
                uint32 minPY = 0u, maxPY = VSM_PAGE_TABLE_DIM - 1u;
                const VSMVirtualMapData& vm = m_VirtualMaps[vmId];
                if (!lightInsideBox && !ProjectAabbToVirtualPageRect(corners, vm.ViewProj, minPX, maxPX, minPY, maxPY))
                    continue;

                const uint32 count = invalidateRectInVirtualMap(
                    vmId, vm.PageOffsetX, vm.PageOffsetY, minPX, maxPX, minPY, maxPY);
                if (count > 0u)
                {
                    ++stats.AffectedVirtualMapCount;
                    stats.InvalidatedPageCount += count;
                }
            }
        }

        uint32 preservedStatic = 0u;
        for (const PhysicalSlot& slot : m_PhysicalPool)
        {
            if (slot.Info.Resident && slot.Info.StaticCached && !slot.Info.Dirty)
                ++preservedStatic;
        }
        stats.PreservedStaticPageCount = preservedStatic;
        m_Stats.StaticCachedPhysicalPages = preservedStatic;
        return stats;
    }

    // -------------------------------------------------------------------------
    // Inspection & GPU Parameter Export
    // -------------------------------------------------------------------------
    const VSMPageTableEntry* VirtualShadowMapManager::GetPageTableEntry(
        uint32 virtualMapId,
        uint32 wrappedPageX,
        uint32 wrappedPageY) const noexcept
    {
        if (!m_Initialized || virtualMapId >= m_PageTables.size() || m_PageTables[virtualMapId].empty() ||
            wrappedPageX >= VSM_PAGE_TABLE_DIM || wrappedPageY >= VSM_PAGE_TABLE_DIM)
        {
            return nullptr;
        }
        return &m_PageTables[virtualMapId][wrappedPageY * VSM_PAGE_TABLE_DIM + wrappedPageX];
    }

    const VSMPhysicalPageInfo* VirtualShadowMapManager::GetPhysicalPageInfo(uint16 physicalIndex) const noexcept
    {
        if (!m_Initialized || physicalIndex >= m_PhysicalPool.size())
            return nullptr;
        return &m_PhysicalPool[physicalIndex].Info;
    }

    VSMParams VirtualShadowMapManager::BuildGPUParams(
        uint32 screenWidth,
        uint32 screenHeight,
        const mat4& invViewProj,
        const vec3& cameraWorldPos,
        f32 cameraNearZ) const noexcept
    {
        VSMParams params{};
        const uint32 safeW = (std::max)(screenWidth, 1u);
        const uint32 safeH = (std::max)(screenHeight, 1u);
        const f32 atlasW = static_cast<f32>(GetAtlasWidth());
        const f32 atlasH = static_cast<f32>(GetAtlasHeight());

        params.InvViewProj = invViewProj;
        params.CameraPosAndNear = vec4(cameraWorldPos, cameraNearZ);
        params.ScreenSizeAndInv = vec4(
            static_cast<f32>(safeW),
            static_cast<f32>(safeH),
            1.0f / static_cast<f32>(safeW),
            1.0f / static_cast<f32>(safeH));
        params.PhysicalAtlasParams = vec4(atlasW, atlasH, 1.0f / atlasW, 1.0f / atlasH);
        params.ClipmapBaseAndPcf = vec4(
            m_Config.ClipmapBaseWorldExtent,
            m_Config.ClipmapFootprintScale,
            m_Config.PcfRadiusTexels,
            m_Config.DefaultDepthBias);
        params.DirectionalLightDir = vec4(
            m_LastDirectionalDir,
            m_DirectionalLight.Enabled ? std::clamp(m_DirectionalLight.ShadowStrength, 0.0f, 1.0f) : 0.0f);

        params.Counts[0] = m_DirectionalLight.Enabled ? m_Config.ClipmapLevelCount : 0u;
        params.Counts[1] = static_cast<uint32>(m_LocalLights.size());
        params.Counts[2] = m_ActiveVirtualMapCount;
        params.Counts[3] = m_Config.MaxPhysicalPages;

        params.AtlasGridAndFrame[0] = m_AtlasPagesX;
        params.AtlasGridAndFrame[1] = m_AtlasPagesY;
        params.AtlasGridAndFrame[2] = m_FrameIndex;
        params.AtlasGridAndFrame[3] = 0u;
        return params;
    }

    // -------------------------------------------------------------------------
    // RenderGraph 2.0 Integration (VSM_MarkPages -> VSM_AllocatePages ->
    // VSM_RenderDirtyPages -> VSM_ResolveShadow)
    // -------------------------------------------------------------------------
    VSMGraphHandles ScheduleVSMPasses(RenderGraph& graph, const VSMGraphDesc& desc)
    {
        VSMGraphHandles handles{};
        const uint32 width = (std::max)(desc.ViewportWidth, 1u);
        const uint32 height = (std::max)(desc.ViewportHeight, 1u);
        const uint32 maxPhys = std::clamp(desc.MaxPhysicalPages, VSM_MIN_PHYSICAL_PAGES, VSM_MAX_PHYSICAL_PAGES);
        const uint32 activeMaps = std::clamp(desc.ActiveVirtualMaps, 1u, VSM_MAX_VIRTUAL_MAPS);
        const uint32 atlasPagesX = ChooseAtlasPagesX(maxPhys);
        const uint32 atlasPagesY = (maxPhys + atlasPagesX - 1u) / atlasPagesX;

        const uint64 totalVirtualPages = static_cast<uint64>(activeMaps) * VSM_PAGES_PER_MAP;
        handles.PageRequestBuffer = graph.CreateBuffer(
            "VSM_PageRequestFlags",
            RGBufferDesc{ totalVirtualPages * sizeof(uint32), sizeof(uint32) });
        handles.PageTableBuffer = graph.CreateBuffer(
            "VSM_PageTable",
            RGBufferDesc{ totalVirtualPages * sizeof(VSMPageTableEntry), sizeof(VSMPageTableEntry) });
        handles.PhysicalPageMetaBuffer = graph.CreateBuffer(
            "VSM_PhysicalPageMeta",
            RGBufferDesc{ static_cast<uint64>(maxPhys) * sizeof(VSMPageTableEntry), sizeof(VSMPageTableEntry) });
        handles.DirtyPageListBuffer = graph.CreateBuffer(
            "VSM_DirtyPageList",
            RGBufferDesc{ static_cast<uint64>(maxPhys) * sizeof(uint32) * 4ull, sizeof(uint32) * 4u });
        handles.DirtyPageIndirectArgs = graph.CreateBuffer(
            "VSM_DirtyPageIndirectArgs",
            RGBufferDesc{ 64ull, sizeof(uint32) });

        if (desc.ExternalPhysicalPagePool.IsValid())
        {
            handles.PhysicalPagePool = desc.ExternalPhysicalPagePool;
        }
        else
        {
            handles.PhysicalPagePool = graph.CreateTexture(
                "VSM_PhysicalPagePool",
                RGTextureDesc{ atlasPagesX * VSM_PAGE_SIZE, atlasPagesY * VSM_PAGE_SIZE, kVsmFormatD32Float, 1u, 1u });
        }

        handles.ShadowMask = graph.CreateTexture(
            "VSM_ShadowMask",
            RGTextureDesc{ width, height, kVsmFormatRGBA16Float, 1u, 1u });

        // 1. VSM_MarkPages (Compute | PreferAsyncCompute): marks requested virtual pages from depth.
        handles.MarkPagesPassIndex = graph.AddPass(
            "VSM_MarkPages",
            ERGPassFlags::Compute | ERGPassFlags::PreferAsyncCompute,
            [&](RGPassBuilder& b)
            {
                if (desc.SceneDepth.IsValid())
                    b.Read(desc.SceneDepth, ERGResourceState::ShaderResource);
                if (desc.LightBuffer.IsValid())
                    b.Read(desc.LightBuffer, ERGResourceState::ShaderResource);
                handles.PageRequestBuffer = b.Write(handles.PageRequestBuffer, ERGResourceState::UnorderedAccess);
            },
            desc.OnMarkPages);

        // 2. VSM_AllocatePages (Compute): runs physical page pool LRU allocation & emits dirty page jobs.
        handles.AllocatePagesPassIndex = graph.AddPass(
            "VSM_AllocatePages",
            ERGPassFlags::Compute,
            [&](RGPassBuilder& b)
            {
                b.Read(handles.PageRequestBuffer, ERGResourceState::ShaderResource);
                handles.PageTableBuffer = b.Write(handles.PageTableBuffer, ERGResourceState::UnorderedAccess);
                handles.PhysicalPageMetaBuffer = b.Write(handles.PhysicalPageMetaBuffer, ERGResourceState::UnorderedAccess);
                handles.DirtyPageListBuffer = b.Write(handles.DirtyPageListBuffer, ERGResourceState::UnorderedAccess);
                handles.DirtyPageIndirectArgs = b.Write(handles.DirtyPageIndirectArgs, ERGResourceState::UnorderedAccess);
            },
            desc.OnAllocatePages);

        // 3. VSM_RenderDirtyPages (Graphics): rasterizes ONLY dirty physical pages into the physical page pool.
        handles.RenderDirtyPagesPassIndex = graph.AddPass(
            "VSM_RenderDirtyPages",
            ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                b.Read(handles.PageTableBuffer, ERGResourceState::ShaderResource);
                b.Read(handles.DirtyPageListBuffer, ERGResourceState::ShaderResource);
                b.Read(handles.DirtyPageIndirectArgs, ERGResourceState::IndirectArgument);
                if (desc.ExternalPhysicalPagePool.IsValid())
                    handles.PhysicalPagePool = b.ReadWrite(handles.PhysicalPagePool, ERGResourceState::DepthWrite);
                else
                    handles.PhysicalPagePool = b.Write(handles.PhysicalPagePool, ERGResourceState::DepthWrite);
            },
            desc.OnRenderDirtyPages);

        // 4. VSM_ResolveShadow (Compute): resolves screen-space shadow visibility via page-table indirection + PCF.
        handles.ResolveShadowPassIndex = graph.AddPass(
            "VSM_ResolveShadow",
            ERGPassFlags::Compute,
            [&](RGPassBuilder& b)
            {
                if (desc.SceneDepth.IsValid())
                    b.Read(desc.SceneDepth, ERGResourceState::ShaderResource);
                if (desc.SceneNormal.IsValid())
                    b.Read(desc.SceneNormal, ERGResourceState::ShaderResource);
                if (desc.LightBuffer.IsValid())
                    b.Read(desc.LightBuffer, ERGResourceState::ShaderResource);
                b.Read(handles.PageTableBuffer, ERGResourceState::ShaderResource);
                b.Read(handles.PhysicalPagePool, ERGResourceState::ShaderResource);
                handles.ShadowMask = b.Write(handles.ShadowMask, ERGResourceState::UnorderedAccess);
            },
            desc.OnResolveShadow);

        return handles;
    }

    VSMOrderReport ValidateVSMPassOrder(const RGDebugSnapshot& snapshot, const VSMGraphHandles& handles)
    {
        VSMOrderReport report{};
        const RGDebugPassInfo* pMark = VSMFindPassInfo(snapshot, handles.MarkPagesPassIndex);
        const RGDebugPassInfo* pAlloc = VSMFindPassInfo(snapshot, handles.AllocatePagesPassIndex);
        const RGDebugPassInfo* pRender = VSMFindPassInfo(snapshot, handles.RenderDirtyPagesPassIndex);
        const RGDebugPassInfo* pResolve = VSMFindPassInfo(snapshot, handles.ResolveShadowPassIndex);

        if (!pMark || !pAlloc || !pRender || !pResolve)
        {
            report.Diagnostics = "One or more VSM passes were not found in the RenderGraph snapshot.";
            return report;
        }
        if (pMark->Culled || pAlloc->Culled || pRender->Culled || pResolve->Culled)
        {
            report.Diagnostics = "One or more VSM passes were unexpectedly culled.";
            return report;
        }

        report.MarkBeforeAllocate = pMark->ExecutionIndex >= 0 && pMark->ExecutionIndex < pAlloc->ExecutionIndex;
        report.AllocateBeforeRenderDirty = pAlloc->ExecutionIndex < pRender->ExecutionIndex;
        report.RenderDirtyBeforeResolve = pRender->ExecutionIndex < pResolve->ExecutionIndex;
        report.MarkPagesOnAsyncCompute = (pMark->Queue == ERGQueueType::AsyncCompute);

        report.Valid = report.MarkBeforeAllocate &&
            report.AllocateBeforeRenderDirty &&
            report.RenderDirtyBeforeResolve;

        if (!report.Valid)
        {
            report.Diagnostics = "VSM pass execution order violated: expected MarkPages -> AllocatePages -> RenderDirtyPages -> ResolveShadow.";
        }
        else
        {
            report.Diagnostics = "OK";
        }
        return report;
    }
}
