#include "VisibilityBufferRenderer.h"

#include "CameraBuffer.h"
#include "MaterialInterface.h"
#include "Mesh.h"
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
#include "Vertex.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace Engine
{
    namespace
    {
        std::atomic<bool> g_VisBufGlobalEnabled{ false };

        constexpr uint32 kVisBufFormatR32Uint = 10u;
        constexpr uint32 kVisBufFormatD32Float = 11u;
        constexpr uint32 kVisBufFormatR32Float = 12u;
        constexpr uint32 kVisBufFormatRGBA16Float = 13u;
        constexpr uint32 kVisBufMaxInstances = 8191u;
        constexpr uint32 kVisBufMaxLocalMeshlets = 2047u;
        constexpr uint32 kVisBufMaxCandidates = 262144u;
        constexpr uint32 kVisBufMaxTrianglesPerMeshlet = 124u;

        Shader* VisBufEnsureShader(const wchar_t* key, const wchar_t* file, EShaderType stage)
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
                ENGINE_LOG_WARN("VisibilityBuffer shader unavailable: {}", Unicode::WideToUtf8(key));
                return nullptr;
            }
            return shader;
        }

        EResult VisBufEnsureManagedComputePipeline(const wchar_t* key, const wchar_t* file, RHIPipeline*& pipeline)
        {
            if (pipeline)
                return EResult::Success;
            if (!PipelineManager::IsCreated())
                return EResult::Fail;

            Shader* shader = VisBufEnsureShader(key, file, EShaderType::Compute);
            if (!shader)
                return EResult::Fail;

            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Compute;
            desc.computeShader = shader->GetRHIShader();
            pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
            if (!pipeline)
            {
                ENGINE_LOG_WARN("VisibilityBuffer compute pipeline creation failed: {}", Unicode::WideToUtf8(key));
                return EResult::Fail;
            }
            return EResult::Success;
        }

        constexpr uint32 VisBufAlign16(uint32 v) noexcept
        {
            return (v + 15u) & ~15u;
        }

        EResult VisBufEnsureComputePipeline(RHI* rhi, const wchar_t* key, RHIPipeline*& pipeline)
        {
            if (pipeline)
                return EResult::Success;

            auto handle = ResourceManager::Get().GetResourceHandle<Shader>(key);
            Shader* shader = handle.Get();
            if (!shader || !shader->GetRHIShader())
            {
                ENGINE_LOG_WARN("VisibilityBuffer compute shader unavailable: {}", Unicode::WideToUtf8(key));
                return EResult::Fail;
            }

            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Compute;
            desc.computeShader = shader->GetRHIShader();
            pipeline = rhi->CreatePipeline(desc);
            if (!pipeline)
            {
                ENGINE_LOG_WARN("VisibilityBuffer compute pipeline creation failed: {}", Unicode::WideToUtf8(key));
                return EResult::Fail;
            }
            return EResult::Success;
        }

        bool VisBufIsSphereOutsideFrustumCPU(const vec3& center, f32 radius, const Frustum& frustum) noexcept
        {
            for (const FrustumPlane& plane : frustum.Planes)
            {
                if (glm::dot(plane.Normal, center) + plane.Distance < -radius)
                    return true;
            }
            return false;
        }

        const RGDebugPassInfo* VisBufFindPassInfo(const RGDebugSnapshot& snapshot, uint32 passIndex) noexcept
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
    // HiZPyramid
    // -------------------------------------------------------------------------
    uint32 HiZPyramid::ComputeMipCount(uint32 width, uint32 height) noexcept
    {
        uint32 maxDim = (std::max)(width, height);
        if (maxDim == 0u)
            return 0u;
        uint32 count = 1u;
        while (maxDim > 1u)
        {
            maxDim >>= 1u;
            ++count;
        }
        return count;
    }

    void HiZPyramid::Clear()
    {
        m_Width = 0u;
        m_Height = 0u;
        m_Mips.clear();
    }

    void HiZPyramid::BuildFromDepthBuffer(uint32 width, uint32 height, std::span<const f32> depthMip0)
    {
        Clear();
        if (width == 0u || height == 0u)
            return;
        const sizet expected = static_cast<sizet>(width) * height;
        if (depthMip0.size() < expected)
            return;

        m_Width = width;
        m_Height = height;
        const uint32 mipCount = ComputeMipCount(width, height);
        m_Mips.resize(mipCount);

        // Mip 0: direct sanitized copy (Standard-Z in [0..1])
        m_Mips[0].Width = width;
        m_Mips[0].Height = height;
        m_Mips[0].Texels.resize(expected);
        for (sizet i = 0u; i < expected; ++i)
        {
            const f32 d = depthMip0[i];
            m_Mips[0].Texels[i] = std::isfinite(d) ? std::clamp(d, 0.0f, 1.0f) : 1.0f;
        }

        // Mips 1..N-1: conservative 2x2 max-depth reduction with odd-edge coverage (matches hizDownsampleCS.hlsl)
        for (uint32 mip = 1u; mip < mipCount; ++mip)
        {
            const MipLevel& src = m_Mips[mip - 1u];
            MipLevel& dst = m_Mips[mip];
            dst.Width = (std::max)(src.Width >> 1u, 1u);
            dst.Height = (std::max)(src.Height >> 1u, 1u);
            dst.Texels.resize(static_cast<sizet>(dst.Width) * dst.Height, 1.0f);

            const auto loadSrc = [&](uint32 x, uint32 y) -> f32
            {
                const uint32 cx = (std::min)(x, src.Width - 1u);
                const uint32 cy = (std::min)(y, src.Height - 1u);
                return src.Texels[static_cast<sizet>(cy) * src.Width + cx];
            };

            for (uint32 y = 0u; y < dst.Height; ++y)
            {
                const uint32 by = y * 2u;
                const bool extraY = ((src.Height & 1u) != 0u) && (y + 1u == dst.Height) && (by + 2u < src.Height);
                for (uint32 x = 0u; x < dst.Width; ++x)
                {
                    const uint32 bx = x * 2u;
                    const bool extraX = ((src.Width & 1u) != 0u) && (x + 1u == dst.Width) && (bx + 2u < src.Width);

                    f32 maxD = (std::max)(
                        (std::max)(loadSrc(bx + 0u, by + 0u), loadSrc(bx + 1u, by + 0u)),
                        (std::max)(loadSrc(bx + 0u, by + 1u), loadSrc(bx + 1u, by + 1u)));

                    if (extraX)
                        maxD = (std::max)(maxD, (std::max)(loadSrc(bx + 2u, by + 0u), loadSrc(bx + 2u, by + 1u)));
                    if (extraY)
                        maxD = (std::max)(maxD, (std::max)(loadSrc(bx + 0u, by + 2u), loadSrc(bx + 1u, by + 2u)));
                    if (extraX && extraY)
                        maxD = (std::max)(maxD, loadSrc(bx + 2u, by + 2u));

                    dst.Texels[static_cast<sizet>(y) * dst.Width + x] = maxD;
                }
            }
        }
    }

    uint32 HiZPyramid::GetWidth(uint32 mip) const noexcept
    {
        return mip < m_Mips.size() ? m_Mips[mip].Width : 0u;
    }

    uint32 HiZPyramid::GetHeight(uint32 mip) const noexcept
    {
        return mip < m_Mips.size() ? m_Mips[mip].Height : 0u;
    }

    f32 HiZPyramid::SampleTexel(uint32 x, uint32 y, uint32 mip) const noexcept
    {
        if (mip >= m_Mips.size())
            return 1.0f;
        const MipLevel& level = m_Mips[mip];
        if (level.Width == 0u || level.Height == 0u)
            return 1.0f;
        const uint32 cx = (std::min)(x, level.Width - 1u);
        const uint32 cy = (std::min)(y, level.Height - 1u);
        return level.Texels[static_cast<sizet>(cy) * level.Width + cx];
    }

    bool HiZPyramid::ProjectSphereToScreenRect(
        const vec3& worldCenter,
        f32 worldRadius,
        const mat4& viewProj,
        vec2& outMinUV,
        vec2& outMaxUV,
        f32& outMinZ) noexcept
    {
        outMinUV = vec2(1.0f, 1.0f);
        outMaxUV = vec2(0.0f, 0.0f);
        outMinZ = 1.0f;

        if (!std::isfinite(worldRadius) || worldRadius <= 0.0f)
            return false;

        for (uint32 c = 0u; c < 8u; ++c)
        {
            const vec3 corner = worldCenter + vec3(
                (c & 1u) != 0u ? worldRadius : -worldRadius,
                (c & 2u) != 0u ? worldRadius : -worldRadius,
                (c & 4u) != 0u ? worldRadius : -worldRadius);
            const vec4 clip = viewProj * vec4(corner, 1.0f);
            if (!std::isfinite(clip.w) || clip.w <= 1.0e-4f)
                return false;

            const f32 invW = 1.0f / clip.w;
            const vec3 ndc = vec3(clip) * invW;
            const vec2 uv(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
            outMinUV = glm::min(outMinUV, uv);
            outMaxUV = glm::max(outMaxUV, uv);
            outMinZ = (std::min)(outMinZ, ndc.z);
        }

        if (outMinZ <= 0.0f || outMaxUV.x < 0.0f || outMinUV.x > 1.0f || outMaxUV.y < 0.0f || outMinUV.y > 1.0f)
            return false;

        outMinUV = glm::clamp(outMinUV, vec2(0.0f), vec2(1.0f));
        outMaxUV = glm::clamp(outMaxUV, vec2(0.0f), vec2(1.0f));
        return true;
    }

    bool HiZPyramid::IsSphereOccluded(
        const vec3& worldCenter,
        f32 worldRadius,
        const mat4& viewProj,
        f32 depthBias) const noexcept
    {
        if (!IsValid())
            return false;

        vec2 minUV{};
        vec2 maxUV{};
        f32 minZ = 1.0f;
        if (!ProjectSphereToScreenRect(worldCenter, worldRadius, viewProj, minUV, maxUV, minZ))
            return false;

        const uint32 mipCount = static_cast<uint32>(m_Mips.size());
        const vec2 mip0Size(static_cast<f32>(m_Width), static_cast<f32>(m_Height));
        const int32 pxMinX = std::clamp(static_cast<int32>(std::floor(minUV.x * mip0Size.x)), 0, static_cast<int32>(m_Width) - 1);
        const int32 pxMinY = std::clamp(static_cast<int32>(std::floor(minUV.y * mip0Size.y)), 0, static_cast<int32>(m_Height) - 1);
        const int32 pxMaxX = std::clamp(static_cast<int32>(std::floor(maxUV.x * mip0Size.x)), 0, static_cast<int32>(m_Width) - 1);
        const int32 pxMaxY = std::clamp(static_cast<int32>(std::floor(maxUV.y * mip0Size.y)), 0, static_cast<int32>(m_Height) - 1);

        const f32 extent = static_cast<f32>((std::max)(pxMaxX - pxMinX + 1, pxMaxY - pxMinY + 1));
        uint32 mip = static_cast<uint32>(std::clamp(
            std::ceil(std::log2((std::max)(extent, 1.0f))), 0.0f, static_cast<f32>(mipCount - 1u)));

        auto computeTexelRect = [&](uint32 levelIdx, int32& outMinX, int32& outMinY, int32& outMaxX, int32& outMaxY)
        {
            const uint32 mw = m_Mips[levelIdx].Width;
            const uint32 mh = m_Mips[levelIdx].Height;
            outMinX = std::clamp(static_cast<int32>(std::floor(minUV.x * static_cast<f32>(mw))), 0, static_cast<int32>(mw) - 1);
            outMinY = std::clamp(static_cast<int32>(std::floor(minUV.y * static_cast<f32>(mh))), 0, static_cast<int32>(mh) - 1);
            outMaxX = std::clamp(static_cast<int32>(std::floor(maxUV.x * static_cast<f32>(mw))), 0, static_cast<int32>(mw) - 1);
            outMaxY = std::clamp(static_cast<int32>(std::floor(maxUV.y * static_cast<f32>(mh))), 0, static_cast<int32>(mh) - 1);
        };

        int32 tMinX = 0, tMinY = 0, tMaxX = 0, tMaxY = 0;
        computeTexelRect(mip, tMinX, tMinY, tMaxX, tMaxY);
        if (((tMaxX - tMinX) > 1 || (tMaxY - tMinY) > 1) && (mip + 1u < mipCount))
        {
            ++mip;
            computeTexelRect(mip, tMinX, tMinY, tMaxX, tMaxY);
        }

        f32 occluderDepth = 0.0f;
        for (int32 y = tMinY; y <= tMaxY; ++y)
        {
            for (int32 x = tMinX; x <= tMaxX; ++x)
            {
                occluderDepth = (std::max)(occluderDepth, SampleTexel(static_cast<uint32>(x), static_cast<uint32>(y), mip));
            }
        }

        return minZ > (occluderDepth + (std::max)(depthBias, 0.0f));
    }

    // -------------------------------------------------------------------------
    // VisibilityBufferRenderer
    // -------------------------------------------------------------------------
    EResult VisibilityBufferRenderer::Initialize(RHI* rhi)
    {
        if (!rhi)
            return EResult::InvalidArgument;
        m_RHI = rhi;
        m_PipelineFailed = false;
        return EResult::Success;
    }

    void VisibilityBufferRenderer::SetGlobalEnabled(bool enabled) noexcept
    {
        g_VisBufGlobalEnabled.store(enabled, std::memory_order_release);
    }

    bool VisibilityBufferRenderer::IsGlobalEnabled() noexcept
    {
        return g_VisBufGlobalEnabled.load(std::memory_order_acquire);
    }

    bool VisibilityBufferRenderer::HasGpuResources() const noexcept
    {
        return m_ResolvedOverlayTex != nullptr || m_UnitMeshletIndexBuffer != nullptr ||
            m_StaticGeomBuffer != nullptr || m_VisibleQueueBuffer != nullptr || m_IndirectArgsBuffer != nullptr;
    }

    void VisibilityBufferRenderer::ResetSceneCache()
    {
        m_MeshCache.clear();
        m_CachedMeshlets.clear();
        m_CachedMeshletVertices.clear();
        m_CachedMeshletTriangles.clear();
        m_CachedVertices.clear();
        m_StaticGeomStaging.clear();
        m_StaticLayout = {};
        m_StaticGeomDirty = false;
    }

    void VisibilityBufferRenderer::ShutdownGPU()
    {
        Safe_Release(m_ResolvedOverlayTex);
        Safe_Release(m_UnitMeshletIndexBuffer);
        Safe_Release(m_StaticGeomBuffer);
        Safe_Release(m_VisibleQueueBuffer);
        Safe_Release(m_IndirectArgsBuffer);
        for (RHIBuffer*& buf : m_InstancesBuffers)
            Safe_Release(buf);
        for (RHIBuffer*& buf : m_MaterialsBuffers)
            Safe_Release(buf);
        for (RHIBuffer*& buf : m_CandidatesBuffers)
            Safe_Release(buf);

        m_ArgsInitPipeline = nullptr;
        m_RasterPipeline = nullptr;
        m_MeshletCullPipeline = nullptr;
        m_ResolvePipeline = nullptr;
        m_LivePipelinesFailed = false;
        m_GpuScreenWidth = 0u;
        m_GpuScreenHeight = 0u;
        m_VisibleQueueCapacity = 0u;
        m_StaticGeomBufferSize = 0u;
        ResetSceneCache();
    }

    void VisibilityBufferRenderer::Free()
    {
        ShutdownGPU();
        Safe_Release(m_HiZDownsamplePipeline);
        m_PipelineFailed = false;
        m_RHI = nullptr;
    }

    bool VisibilityBufferRenderer::EnsureLiveGpuPipelines(RHI* rhi)
    {
        if (m_LivePipelinesFailed || !rhi || !PipelineManager::IsCreated())
            return false;

        if (!IsSuccess(VisBufEnsureManagedComputePipeline(L"Resources/Shader/visibilityBufferArgsInitCS", L"visibilityBufferArgsInitCS.cso", m_ArgsInitPipeline)) ||
            !IsSuccess(VisBufEnsureManagedComputePipeline(L"Resources/Shader/meshletCullCS", L"meshletCullCS.cso", m_MeshletCullPipeline)) ||
            !IsSuccess(VisBufEnsureManagedComputePipeline(L"Resources/Shader/visibilityBufferResolveCS", L"visibilityBufferResolveCS.cso", m_ResolvePipeline)))
        {
            m_LivePipelinesFailed = true;
            return false;
        }

        if (!m_RasterPipeline)
        {
            Shader* vs = VisBufEnsureShader(L"Resources/Shader/visibilityBufferVS", L"visibilityBufferVS.cso", EShaderType::Vertex);
            Shader* ps = VisBufEnsureShader(L"Resources/Shader/visibilityBufferPS", L"visibilityBufferPS.cso", EShaderType::Fragment);
            if (!vs || !ps)
            {
                m_LivePipelinesFailed = true;
                return false;
            }
            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Graphics;
            desc.vertexShader = vs->GetRHIShader();
            desc.pixelShader = ps->GetRHIShader();
            desc.topology = ETopology::TriangleList;
            desc.cullMode = ECullMode::None; // Backface cone culling runs in meshletCullCS; None safely handles mirrored & two-sided meshes.
            desc.fillMode = EFillMode::Solid;
            desc.colorAttachmentCount = 1;
            desc.colorAttachmentFormats[0] = ETextureFormat::R32_UINT;
            desc.depthStencilAttachmentFormat = ETextureFormat::D32_FLOAT;
            desc.depthStencilState.depthTestEnable = true;
            desc.depthStencilState.depthWriteEnable = true;
            desc.depthStencilState.depthCompareOp = ECompareOp::LessOrEqual;
            m_RasterPipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
            if (!m_RasterPipeline)
            {
                m_LivePipelinesFailed = true;
                return false;
            }
        }
        return true;
    }

    bool VisibilityBufferRenderer::EnsureGpuResources(RHI* rhi, uint32 screenWidth, uint32 screenHeight)
    {
        if (!rhi || screenWidth == 0u || screenHeight == 0u)
            return false;
        const RHICapabilities& caps = rhi->GetCapabilities();
        if (!caps.SupportsCompute || !caps.SupportsIndirectDraw || !caps.SupportsBindlessResources)
            return false;

        m_RHI = rhi;
        if (!EnsureLiveGpuPipelines(rhi))
            return false;

        if (!m_ResolvedOverlayTex || m_GpuScreenWidth != screenWidth || m_GpuScreenHeight != screenHeight)
        {
            Safe_Release(m_ResolvedOverlayTex);
            RHITextureDesc desc{};
            desc.width = screenWidth;
            desc.height = screenHeight;
            desc.format = ETextureFormat::R16G16B16A16_FLOAT;
            desc.dimension = ETextureDimension::Texture2D;
            desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
            m_ResolvedOverlayTex = rhi->CreateTexture(desc);
            if (!m_ResolvedOverlayTex)
            {
                ShutdownGPU();
                return false;
            }
            m_GpuScreenWidth = screenWidth;
            m_GpuScreenHeight = screenHeight;
        }

        if (!m_UnitMeshletIndexBuffer)
        {
            std::array<uint32, kVisBufMaxTrianglesPerMeshlet * 3u> unitIndices{};
            for (uint32 i = 0u; i < unitIndices.size(); ++i)
                unitIndices[i] = i;
            m_UnitMeshletIndexBuffer = rhi->CreateIndexBuffer(
                unitIndices.data(),
                static_cast<uint32>(unitIndices.size() * sizeof(uint32)),
                sizeof(uint32));
            if (!m_UnitMeshletIndexBuffer)
            {
                ShutdownGPU();
                return false;
            }
        }

        if (!m_IndirectArgsBuffer)
        {
            m_IndirectArgsBuffer = rhi->CreateBuffer(nullptr, 64u, sizeof(uint32), ERHIBufferType::IndirectArgs);
            if (!m_IndirectArgsBuffer)
            {
                ShutdownGPU();
                return false;
            }
        }

        if (!m_VisibleQueueBuffer)
        {
            m_VisibleQueueCapacity = kVisBufMaxCandidates;
            m_VisibleQueueBuffer = rhi->CreateBuffer(
                nullptr,
                m_VisibleQueueCapacity * static_cast<uint32>(sizeof(VisibleMeshletCommand)),
                sizeof(VisibleMeshletCommand),
                ERHIBufferType::Storage);
            if (!m_VisibleQueueBuffer)
            {
                ShutdownGPU();
                return false;
            }
        }

        const uint32 frameSlots = (std::min)(rhi->GetFrameResourceCount(), static_cast<uint32>(MAX_SWAPCHAIN_BUFFERS));
        for (uint32 i = 0u; i < frameSlots; ++i)
        {
            if (!EnsureFrameBuffers(rhi, i, 2048u, 2048u, 65536u))
            {
                ShutdownGPU();
                return false;
            }
        }

        return true;
    }

    bool VisibilityBufferRenderer::EnsureFrameBuffers(RHI* rhi, uint32 slot, uint32 instanceCap, uint32 materialCap, uint32 candidateCap)
    {
        if (!rhi || slot >= MAX_SWAPCHAIN_BUFFERS)
            return false;

        const uint32 instBytes = (std::max)(instanceCap, 256u) * static_cast<uint32>(sizeof(GpuVisibilityInstance));
        if (!m_InstancesBuffers[slot] || m_InstancesBuffers[slot]->GetSize() < instBytes)
        {
            Safe_Release(m_InstancesBuffers[slot]);
            m_InstancesBuffers[slot] = rhi->CreateBuffer(nullptr, instBytes, sizeof(GpuVisibilityInstance), ERHIBufferType::Structured);
            if (!m_InstancesBuffers[slot])
                return false;
        }

        const uint32 matBytes = (std::max)(materialCap, 256u) * static_cast<uint32>(sizeof(GpuVisibilityMaterial));
        if (!m_MaterialsBuffers[slot] || m_MaterialsBuffers[slot]->GetSize() < matBytes)
        {
            Safe_Release(m_MaterialsBuffers[slot]);
            m_MaterialsBuffers[slot] = rhi->CreateBuffer(nullptr, matBytes, sizeof(GpuVisibilityMaterial), ERHIBufferType::Structured);
            if (!m_MaterialsBuffers[slot])
                return false;
        }

        const uint32 candBytes = (std::max)(candidateCap, 4096u) * static_cast<uint32>(sizeof(MeshletCullCandidate));
        if (!m_CandidatesBuffers[slot] || m_CandidatesBuffers[slot]->GetSize() < candBytes)
        {
            Safe_Release(m_CandidatesBuffers[slot]);
            m_CandidatesBuffers[slot] = rhi->CreateBuffer(nullptr, candBytes, sizeof(MeshletCullCandidate), ERHIBufferType::Structured);
            if (!m_CandidatesBuffers[slot])
                return false;
        }

        return true;
    }

    bool VisibilityBufferRenderer::EnsureStaticGeomBuffer(RHI* rhi)
    {
        if (!m_StaticGeomDirty && m_StaticGeomBuffer)
            return true;
        if (!rhi || m_CachedMeshlets.empty() || m_CachedVertices.empty())
            return false;

        const uint32 meshletsBytes = static_cast<uint32>(m_CachedMeshlets.size() * sizeof(MeshletDesc));
        const uint32 meshletVertsBytes = static_cast<uint32>(m_CachedMeshletVertices.size() * sizeof(uint32));
        const uint32 meshletTrisBytes = static_cast<uint32>(m_CachedMeshletTriangles.size());
        const uint32 verticesBytes = static_cast<uint32>(m_CachedVertices.size() * sizeof(GpuVisibilityVertex));

        const uint32 offMeshlets = 0u;
        const uint32 offMeshletVerts = VisBufAlign16(offMeshlets + meshletsBytes);
        const uint32 offMeshletTris = VisBufAlign16(offMeshletVerts + meshletVertsBytes);
        const uint32 offVertices = VisBufAlign16(offMeshletTris + meshletTrisBytes);
        const uint32 totalBytes = VisBufAlign16(offVertices + verticesBytes);
        if (totalBytes == 0u)
            return false;

        m_StaticGeomStaging.assign(totalBytes, 0u);
        std::memcpy(m_StaticGeomStaging.data() + offMeshlets, m_CachedMeshlets.data(), meshletsBytes);
        if (meshletVertsBytes > 0u)
            std::memcpy(m_StaticGeomStaging.data() + offMeshletVerts, m_CachedMeshletVertices.data(), meshletVertsBytes);
        if (meshletTrisBytes > 0u)
            std::memcpy(m_StaticGeomStaging.data() + offMeshletTris, m_CachedMeshletTriangles.data(), meshletTrisBytes);
        std::memcpy(m_StaticGeomStaging.data() + offVertices, m_CachedVertices.data(), verticesBytes);

        // Recreate on dirty so prior in-flight GPU frames never see shifted section offsets in-place.
        // DirectX12Buffer::Free defers D3D12 resource release until the owning GPU frame completes.
        Safe_Release(m_StaticGeomBuffer);
        m_StaticGeomBuffer = rhi->CreateBuffer(nullptr, totalBytes, sizeof(uint32), ERHIBufferType::Structured);
        if (!m_StaticGeomBuffer)
            return false;
        m_StaticGeomBufferSize = totalBytes;
        m_StaticGeomBuffer->SetData(m_StaticGeomStaging.data(), totalBytes);

        m_StaticLayout.MeshletsByteOffset = offMeshlets;
        m_StaticLayout.MeshletVertsByteOffset = offMeshletVerts;
        m_StaticLayout.MeshletTrisByteOffset = offMeshletTris;
        m_StaticLayout.VerticesByteOffset = offVertices;
        m_StaticGeomDirty = false;
        return true;
    }

    bool VisibilityBufferRenderer::CullAndDrawVisibilityBufferGPU(
        RHI* rhi,
        const std::vector<StaticDrawCommand>& staticCommands,
        const CameraBuffer& sceneCamera,
        const VisibilityBufferGpuFrameInputs& inputs,
        uint32& outInstanceCount,
        uint32& outMaterialCount,
        uint32& outCandidateCount,
        VisSceneBufferLayout& outLayout)
    {
        outInstanceCount = 0u;
        outMaterialCount = 0u;
        outCandidateCount = 0u;
        outLayout = {};

        if (!rhi || !m_UnitMeshletIndexBuffer || !m_VisibleQueueBuffer || !m_IndirectArgsBuffer ||
            !m_ArgsInitPipeline || !m_MeshletCullPipeline || !m_RasterPipeline)
            return false;
        if (staticCommands.empty() || inputs.ScreenWidth == 0u || inputs.ScreenHeight == 0u)
            return false;

        m_FrameInstances.clear();
        m_FrameMaterials.clear();
        m_FrameCandidates.clear();

        // 1. Lazily cache per-mesh MeshletData + GpuVisibilityVertex into the static geometry pool and build per-frame instances/candidates.
        for (const StaticDrawCommand& cmd : staticCommands)
        {
            if (m_FrameInstances.size() >= kVisBufMaxInstances || m_FrameCandidates.size() >= kVisBufMaxCandidates)
                break;
            if (!cmd.mesh || cmd.heightfield.has_value() || cmd.mesh->IsSkinned() || cmd.mesh->GetTopology() != ETopology::TriangleList)
                continue;

            const Mesh* mesh = cmd.mesh;
            const uint64 version = mesh->GetGeometryVersion();
            auto cacheIt = m_MeshCache.find(mesh);
            if (cacheIt == m_MeshCache.end() || cacheIt->second.GeometryVersion != version)
            {
                CachedMeshEntry entry{};
                entry.GeometryVersion = version;
                const MeshletData& mdata = mesh->GetMeshletData();
                const uint32 vCount = mesh->GetStreamCount(EMeshStream::Position);
                const uint32 posStride = mesh->GetStreamStride(EMeshStream::Position);
                const auto& posRaw = mesh->GetRawStreamData(EMeshStream::Position);
                if (mdata.IsValid() && vCount >= 3u && posStride >= sizeof(vec3) &&
                    posRaw.size() >= static_cast<sizet>(vCount) * posStride)
                {
                    entry.MeshletOffset = static_cast<uint32>(m_CachedMeshlets.size());
                    entry.MeshletCount = static_cast<uint32>(mdata.Meshlets.size());
                    entry.VertexBaseOffset = static_cast<uint32>(m_CachedVertices.size());
                    entry.MeshletVertexBaseOffset = static_cast<uint32>(m_CachedMeshletVertices.size());
                    entry.MeshletTriangleBaseOffset = static_cast<uint32>(m_CachedMeshletTriangles.size());

                    m_CachedMeshlets.insert(m_CachedMeshlets.end(), mdata.Meshlets.begin(), mdata.Meshlets.end());
                    m_CachedMeshletVertices.insert(m_CachedMeshletVertices.end(), mdata.MeshletVertices.begin(), mdata.MeshletVertices.end());
                    m_CachedMeshletTriangles.insert(m_CachedMeshletTriangles.end(), mdata.MeshletTriangles.begin(), mdata.MeshletTriangles.end());
                    while ((m_CachedMeshletTriangles.size() & 3u) != 0u)
                        m_CachedMeshletTriangles.push_back(0u);

                    const uint32 matCount = mesh->GetStreamCount(EMeshStream::Material);
                    const uint32 matStride = mesh->GetStreamStride(EMeshStream::Material);
                    const auto& matRaw = mesh->GetRawStreamData(EMeshStream::Material);
                    const bool hasMatStream = (matCount >= vCount) && (matStride >= sizeof(VertexMaterial)) &&
                        (matRaw.size() >= static_cast<sizet>(vCount) * matStride);

                    m_CachedVertices.reserve(m_CachedVertices.size() + vCount);
                    for (uint32 vi = 0u; vi < vCount; ++vi)
                    {
                        vec3 pos{ 0.0f };
                        std::memcpy(&pos, posRaw.data() + static_cast<sizet>(vi) * posStride, sizeof(vec3));
                        GpuVisibilityVertex v{};
                        v.PositionAndU = vec4(pos, 0.0f);
                        v.NormalAndV = vec4(0.0f, 1.0f, 0.0f, 0.0f);
                        v.Color = vec4(1.0f);
                        if (hasMatStream)
                        {
                            VertexMaterial vm{};
                            std::memcpy(&vm, matRaw.data() + static_cast<sizet>(vi) * matStride, sizeof(VertexMaterial));
                            v.PositionAndU.w = vm.texCoord.x;
                            v.NormalAndV = vec4(vm.normal, vm.texCoord.y);
                            v.Color = vm.color;
                        }
                        m_CachedVertices.push_back(v);
                    }

                    entry.Valid = true;
                    m_StaticGeomDirty = true;
                }
                cacheIt = m_MeshCache.insert_or_assign(mesh, entry).first;
            }

            const CachedMeshEntry& entry = cacheIt->second;
            if (!entry.Valid || entry.MeshletCount == 0u)
                continue;

            const uint32 localMeshlets = (std::min)(entry.MeshletCount, kVisBufMaxLocalMeshlets);
            if (m_FrameCandidates.size() + localMeshlets > kVisBufMaxCandidates)
                continue;

            GpuVisibilityMaterial gpuMat{};
            uint32 instFlags = 0u;
            if (cmd.material)
            {
                MaterialConstants mc{};
                cmd.material->BuildMaterialConstants(mc);
                gpuMat.BaseColor = mc.baseColor;
                gpuMat.EmissiveAndRoughness = vec4(mc.emissiveColor, mc.roughness);
                gpuMat.MetallicAoSpecFlags = vec4(mc.metallic, mc.ao, mc.specularLevel, 0.0f);
                if (cmd.material->GetCullMode() == ECullMode::None)
                    instFlags |= kVisibilityInstanceFlagTwoSided;
            }

            const uint32 instIdx = static_cast<uint32>(m_FrameInstances.size());
            const uint32 matIdx = static_cast<uint32>(m_FrameMaterials.size());
            m_FrameMaterials.push_back(gpuMat);
            m_FrameInstances.push_back(MakeInstance(
                cmd.worldMatrix,
                matIdx,
                entry.MeshletOffset,
                localMeshlets,
                instFlags,
                entry.VertexBaseOffset,
                entry.MeshletVertexBaseOffset,
                entry.MeshletTriangleBaseOffset));

            for (uint32 m = 0u; m < localMeshlets; ++m)
                m_FrameCandidates.push_back(MeshletCullCandidate{ instIdx, m, instFlags, 0u });
        }

        if (m_FrameInstances.empty() || m_FrameCandidates.empty())
            return false;

        if (!EnsureStaticGeomBuffer(rhi))
            return false;

        const uint32 slot = rhi->GetFrameResourceIndex() % MAX_SWAPCHAIN_BUFFERS;
        if (!EnsureFrameBuffers(
                rhi,
                slot,
                static_cast<uint32>(m_FrameInstances.size()),
                static_cast<uint32>(m_FrameMaterials.size()),
                static_cast<uint32>(m_FrameCandidates.size())))
            return false;

        RHIBuffer* instBuf = m_InstancesBuffers[slot];
        RHIBuffer* matBuf = m_MaterialsBuffers[slot];
        RHIBuffer* candBuf = m_CandidatesBuffers[slot];
        instBuf->SetData(m_FrameInstances.data(), static_cast<uint32>(m_FrameInstances.size() * sizeof(GpuVisibilityInstance)));
        matBuf->SetData(m_FrameMaterials.data(), static_cast<uint32>(m_FrameMaterials.size() * sizeof(GpuVisibilityMaterial)));
        candBuf->SetData(m_FrameCandidates.data(), static_cast<uint32>(m_FrameCandidates.size() * sizeof(MeshletCullCandidate)));

        const uint32 geomBindless = rhi->GetBindlessIndex(m_StaticGeomBuffer);
        const uint32 instBindless = rhi->GetBindlessIndex(instBuf);
        if (geomBindless == RHI::INVALID_BINDLESS_INDEX || instBindless == RHI::INVALID_BINDLESS_INDEX)
            return false;

        VisSceneBufferLayout layout = m_StaticLayout;
        layout.GeomBufferBindlessIndex = geomBindless;
        layout.InstancesBufferBindlessIndex = instBindless;
        layout.DebugViewMode = inputs.DebugView;

        // 2. GPU Meshlet Frustum + Normal-Cone + Optional Prev-Frame Hi-Z Culling.
        MeshletCullParams cullParams{};
        cullParams.ViewProj = inputs.ViewProj;
        cullParams.PrevViewProj = inputs.PrevViewProj;
        const Frustum frustum = FrustumCuller::ExtractFrustum(inputs.ViewProj);
        for (uint32 i = 0u; i < 6u; ++i)
            cullParams.FrustumPlanes[i] = vec4(frustum.Planes[i].Normal, frustum.Planes[i].Distance);
        cullParams.CameraPosAndBias = vec4(inputs.CameraPos, 1.0e-4f);

        const bool hasHiZ = inputs.EnableHiZCulling && inputs.PrevHiZTexture != nullptr &&
            inputs.PrevHiZTexture->GetWidth() > 0u && inputs.PrevHiZTexture->GetHeight() > 0u;
        cullParams.HiZInfo[0] = hasHiZ ? inputs.PrevHiZTexture->GetWidth() : 1u;
        cullParams.HiZInfo[1] = hasHiZ ? inputs.PrevHiZTexture->GetHeight() : 1u;
        cullParams.HiZInfo[2] = hasHiZ ? (std::max)(inputs.PrevHiZTexture->GetMipLevels(), 1u) : 1u;
        cullParams.HiZInfo[3] =
            (inputs.EnableConeCulling ? kVisibilityCullFlagEnableCone : 0u) |
            (hasHiZ ? (kVisibilityCullFlagEnableHiZ | kVisibilityCullFlagHasPrevHiZ) : 0u);

        const uint32 candidateCount = static_cast<uint32>(m_FrameCandidates.size());
        cullParams.Control[0] = 0u; // Pass 1
        cullParams.Control[1] = candidateCount;
        cullParams.Control[2] = m_VisibleQueueCapacity;
        cullParams.Control[3] = m_VisibleQueueCapacity; // No pass-2 queue overlap in single-pass indirect path

        const uint32 cullGroups = (candidateCount + 63u) / 64u;
        bool ok = IsSuccess(rhi->BindPipeline(m_ArgsInitPipeline)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_IndirectArgsBuffer, 1)) &&
            IsSuccess(rhi->Dispatch(1u, 1u, 1u)) &&
            IsSuccess(rhi->ResourceBarrierUAV(m_IndirectArgsBuffer)) &&
            IsSuccess(rhi->BindPipeline(m_MeshletCullPipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&cullParams, sizeof(MeshletCullParams), 2)) &&
            IsSuccess(rhi->BindConstantBuffer(&layout, sizeof(VisSceneBufferLayout), 3)) &&
            IsSuccess(rhi->BindTexture(hasHiZ ? inputs.PrevHiZTexture : nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
            IsSuccess(rhi->BindStorageBuffer(m_StaticGeomBuffer, 0)) &&
            IsSuccess(rhi->BindStorageBuffer(instBuf, 1)) &&
            IsSuccess(rhi->BindStorageBuffer(candBuf, 2)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_VisibleQueueBuffer, 0)) &&
            IsSuccess(rhi->BindComputeStorageBuffer(m_IndirectArgsBuffer, 1)) &&
            IsSuccess(rhi->Dispatch(cullGroups, 1u, 1u)) &&
            IsSuccess(rhi->TransitionStorageBufferToShaderRead(m_VisibleQueueBuffer)) &&
            IsSuccess(rhi->TransitionBufferToIndirectArgument(m_IndirectArgsBuffer));

        (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
        (void)rhi->BindStorageBuffer(nullptr, 0);
        (void)rhi->BindStorageBuffer(nullptr, 1);
        (void)rhi->BindStorageBuffer(nullptr, 2);
        if (!ok)
            return false;

        // 3. Single GPU-Driven DrawIndexedInstancedIndirect into R32_UINT VisibilityBuffer + Scene Depth.
        ok = IsSuccess(rhi->BindPipeline(m_RasterPipeline)) &&
            IsSuccess(rhi->SetViewport(0, 0, inputs.ScreenWidth, inputs.ScreenHeight)) &&
            IsSuccess(rhi->BindConstantBuffer(&sceneCamera, sizeof(CameraBuffer), 0)) &&
            IsSuccess(rhi->BindConstantBuffer(&layout, sizeof(VisSceneBufferLayout), 2)) &&
            IsSuccess(rhi->BindInstanceBuffer(m_VisibleQueueBuffer, 0)) &&
            IsSuccess(rhi->BindIndexBuffer(m_UnitMeshletIndexBuffer)) &&
            IsSuccess(rhi->DrawIndexedInstancedIndirect(m_IndirectArgsBuffer, 0u, 1u));
        if (!ok)
            return false;

        outInstanceCount = static_cast<uint32>(m_FrameInstances.size());
        outMaterialCount = static_cast<uint32>(m_FrameMaterials.size());
        outCandidateCount = candidateCount;
        outLayout = layout;
        return true;
    }

    bool VisibilityBufferRenderer::DispatchResolveGPU(
        RHI* rhi,
        RHITexture* visibilityBufferTex,
        const VisibilityBufferGpuFrameInputs& inputs,
        uint32 instanceCount,
        uint32 materialCount,
        const VisSceneBufferLayout& layout,
        VisibilityBufferGpuOutputs& outOutputs)
    {
        outOutputs = {};
        if (!rhi || !visibilityBufferTex || !m_ResolvedOverlayTex || !m_StaticGeomBuffer || !m_ResolvePipeline)
            return false;
        if (instanceCount == 0u || materialCount == 0u)
            return false;

        const uint32 screenW = visibilityBufferTex->GetWidth();
        const uint32 screenH = visibilityBufferTex->GetHeight();
        if (screenW == 0u || screenH == 0u || screenW != m_GpuScreenWidth || screenH != m_GpuScreenHeight)
            return false;

        const uint32 slot = rhi->GetFrameResourceIndex() % MAX_SWAPCHAIN_BUFFERS;
        RHIBuffer* instBuf = m_InstancesBuffers[slot];
        RHIBuffer* matBuf = m_MaterialsBuffers[slot];
        if (!instBuf || !matBuf)
            return false;

        VisibilityResolveParams resolveParams{};
        resolveParams.ViewProj = inputs.ViewProj;
        resolveParams.InvViewProj = inputs.InvViewProj;
        resolveParams.ScreenInfo[0] = screenW;
        resolveParams.ScreenInfo[1] = screenH;
        resolveParams.ScreenInfo[2] = instanceCount;
        resolveParams.ScreenInfo[3] = materialCount;
        resolveParams.ClearColor = vec4(0.0f);

        VisSceneBufferLayout resolveLayout = layout;
        resolveLayout.DebugViewMode = inputs.DebugView;

        const uint32 groupsX = (screenW + 7u) / 8u;
        const uint32 groupsY = (screenH + 7u) / 8u;

        const bool ok = IsSuccess(rhi->BindPipeline(m_ResolvePipeline)) &&
            IsSuccess(rhi->BindConstantBuffer(&resolveParams, sizeof(VisibilityResolveParams), 2)) &&
            IsSuccess(rhi->BindConstantBuffer(&resolveLayout, sizeof(VisSceneBufferLayout), 3)) &&
            IsSuccess(rhi->BindTexture(visibilityBufferTex, MAX_MATERIAL_TEXTURE_SLOTS + 0)) &&
            IsSuccess(rhi->BindStorageBuffer(m_StaticGeomBuffer, 0)) &&
            IsSuccess(rhi->BindStorageBuffer(instBuf, 1)) &&
            IsSuccess(rhi->BindStorageBuffer(matBuf, 2)) &&
            IsSuccess(rhi->BindComputeStorageTexture(m_ResolvedOverlayTex, 0)) &&
            IsSuccess(rhi->Dispatch(groupsX, groupsY, 1u));

        (void)rhi->BindComputeStorageTexture(nullptr, 0);
        (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + 0);
        if (!ok)
            return false;

        RHI::RHIResourceBarrier barrier{};
        barrier.texture = m_ResolvedOverlayTex;
        barrier.targetState = RHI::ERHIResourceState::ShaderResource;
        if (IsFailure(rhi->ResourceBarriers(&barrier, 1u)))
            return false;

        const uint32 overlayIdx = rhi->GetBindlessIndex(m_ResolvedOverlayTex);
        if (overlayIdx == RHI::INVALID_BINDLESS_INDEX)
            return false;

        outOutputs.OverlayBindlessIndex = overlayIdx;
        outOutputs.Active = true;
        outOutputs.DebugView = inputs.DebugView;
        outOutputs.InstanceCount = instanceCount;
        return true;
    }

    bool VisibilityBufferRenderer::CanUse()
    {
        if (!m_RHI || m_PipelineFailed)
            return false;
        const RHICapabilities& caps = m_RHI->GetCapabilities();
        if (!caps.SupportsCompute || !caps.SupportsIndirectDraw)
            return false;
        m_PipelineFailed = !IsSuccess(EnsurePipelines());
        return !m_PipelineFailed;
    }

    EResult VisibilityBufferRenderer::EnsurePipelines()
    {
        if (!IsSuccess(VisBufEnsureComputePipeline(m_RHI, L"Resources/Shader/hizDownsampleCS", m_HiZDownsamplePipeline)))
            return EResult::Fail;
        if (!IsSuccess(VisBufEnsureComputePipeline(m_RHI, L"Resources/Shader/meshletCullCS", m_MeshletCullPipeline)))
            return EResult::Fail;
        return VisBufEnsureComputePipeline(m_RHI, L"Resources/Shader/visibilityBufferResolveCS", m_ResolvePipeline);
    }

    f32 VisibilityBufferRenderer::ComputeWorldMaxScale(const mat4& worldMatrix) noexcept
    {
        const f32 sx = glm::length(vec3(worldMatrix[0]));
        const f32 sy = glm::length(vec3(worldMatrix[1]));
        const f32 sz = glm::length(vec3(worldMatrix[2]));
        return (std::max)(sx, (std::max)(sy, sz));
    }

    GpuVisibilityInstance VisibilityBufferRenderer::MakeInstance(
        const mat4& worldMatrix,
        uint32 materialIndex,
        uint32 meshletOffset,
        uint32 meshletCount,
        uint32 flags,
        uint32 vertexBaseOffset,
        uint32 meshletVertexBaseOffset,
        uint32 meshletTriangleBaseOffset) noexcept
    {
        GpuVisibilityInstance inst{};
        inst.WorldMatrix = worldMatrix;
        const f32 det = glm::determinant(mat3(worldMatrix));
        inst.InvWorldMatrix = (std::isfinite(det) && std::abs(det) >= 1.0e-12f) ? glm::inverse(worldMatrix) : mat4(1.0f);
        inst.MaterialIndex = materialIndex;
        inst.MeshletOffset = meshletOffset;
        inst.MeshletCount = meshletCount;
        inst.Flags = flags;
        inst.VertexBaseOffset = vertexBaseOffset;
        inst.MeshletVertexBaseOffset = meshletVertexBaseOffset;
        inst.MeshletTriangleBaseOffset = meshletTriangleBaseOffset;
        return inst;
    }

    TwoPassCullOutput VisibilityBufferRenderer::EvaluatePass1CPU(
        std::span<const MeshletCullCandidate> candidates,
        std::span<const GpuVisibilityInstance> instances,
        std::span<const MeshletDesc> meshlets,
        const mat4& currentViewProj,
        const mat4& prevViewProj,
        const vec3& cameraPos,
        const HiZPyramid* prevHiZ,
        bool enableConeCulling,
        bool enableHiZCulling,
        f32 depthBias) const
    {
        TwoPassCullOutput out{};
        out.Stats.CandidateCount = static_cast<uint32>(candidates.size());
        const Frustum frustum = FrustumCuller::ExtractFrustum(currentViewProj);

        for (const MeshletCullCandidate& cand : candidates)
        {
            if (cand.InstanceId >= instances.size())
                continue;
            const GpuVisibilityInstance& inst = instances[cand.InstanceId];
            const uint32 globalMeshletIdx = inst.MeshletOffset + cand.MeshletId;
            if (globalMeshletIdx >= meshlets.size())
                continue;
            const MeshletDesc& meshlet = meshlets[globalMeshletIdx];

            const vec3 worldCenter = vec3(inst.WorldMatrix * vec4(meshlet.BoundsCenter, 1.0f));
            const f32 worldRadius = meshlet.BoundsRadius * ComputeWorldMaxScale(inst.WorldMatrix);

            // 1. Frustum cull (current frame)
            if (VisBufIsSphereOutsideFrustumCPU(worldCenter, worldRadius, frustum))
            {
                ++out.Stats.FrustumCulledCount;
                continue;
            }

            // 2. Normal-cone backface cull
            const bool twoSided = ((inst.Flags | cand.Flags) & kVisibilityInstanceFlagTwoSided) != 0u;
            if (enableConeCulling && !twoSided)
            {
                const vec3 localCam = vec3(inst.InvWorldMatrix * vec4(cameraPos, 1.0f));
                if (MeshletBuilder::IsMeshletBackfaceCulled(meshlet, localCam))
                {
                    ++out.Stats.ConeCulledCount;
                    continue;
                }
            }

            // 3. Pass-1 Hi-Z occlusion test against Previous-frame Hi-Z pyramid
            if (enableHiZCulling && prevHiZ && prevHiZ->IsValid() &&
                prevHiZ->IsSphereOccluded(worldCenter, worldRadius, prevViewProj, depthBias))
            {
                // Defer to Pass-2 disocclusion re-test
                out.Pass2Candidates.push_back(cand);
                ++out.Stats.Pass2CandidateCount;
                continue;
            }

            VisibleMeshletCommand cmd{};
            cmd.InstanceId = cand.InstanceId;
            cmd.MeshletId = cand.MeshletId;
            cmd.TriangleCount = meshlet.TriangleCount;
            cmd.PassIndex = 0u;
            out.VisibleMeshlets.push_back(cmd);
            ++out.Stats.VisibleCount;
        }

        return out;
    }

    TwoPassCullOutput VisibilityBufferRenderer::EvaluatePass2CPU(
        std::span<const MeshletCullCandidate> pass2Candidates,
        std::span<const GpuVisibilityInstance> instances,
        std::span<const MeshletDesc> meshlets,
        const mat4& currentViewProj,
        const HiZPyramid& currentHiZ,
        bool enableHiZCulling,
        f32 depthBias) const
    {
        TwoPassCullOutput out{};
        out.Stats.CandidateCount = static_cast<uint32>(pass2Candidates.size());

        for (const MeshletCullCandidate& cand : pass2Candidates)
        {
            if (cand.InstanceId >= instances.size())
                continue;
            const GpuVisibilityInstance& inst = instances[cand.InstanceId];
            const uint32 globalMeshletIdx = inst.MeshletOffset + cand.MeshletId;
            if (globalMeshletIdx >= meshlets.size())
                continue;
            const MeshletDesc& meshlet = meshlets[globalMeshletIdx];

            const vec3 worldCenter = vec3(inst.WorldMatrix * vec4(meshlet.BoundsCenter, 1.0f));
            const f32 worldRadius = meshlet.BoundsRadius * ComputeWorldMaxScale(inst.WorldMatrix);

            if (enableHiZCulling && currentHiZ.IsValid() &&
                currentHiZ.IsSphereOccluded(worldCenter, worldRadius, currentViewProj, depthBias))
            {
                ++out.Stats.HiZCulledCount;
                continue;
            }

            VisibleMeshletCommand cmd{};
            cmd.InstanceId = cand.InstanceId;
            cmd.MeshletId = cand.MeshletId;
            cmd.TriangleCount = meshlet.TriangleCount;
            cmd.PassIndex = 1u;
            out.VisibleMeshlets.push_back(cmd);
            ++out.Stats.VisibleCount;
        }

        return out;
    }

    // -------------------------------------------------------------------------
    // RenderGraph 2.0 Scheduling & Verification
    // -------------------------------------------------------------------------
    VisibilityBufferGraphHandles ScheduleVisibilityBufferPasses(
        RenderGraph& graph,
        const VisibilityBufferGraphDesc& desc)
    {
        VisibilityBufferGraphHandles handles{};
        const uint32 width = (std::max)(desc.ViewportWidth, 1u);
        const uint32 height = (std::max)(desc.ViewportHeight, 1u);
        const uint16 hizMips = static_cast<uint16>(HiZPyramid::ComputeMipCount(width, height));
        const uint64 queueBytes = static_cast<uint64>((std::max)(desc.MaxVisibleMeshlets, 64u)) * sizeof(VisibleMeshletCommand);
        const uint64 argsBytes = 64ull;

        const RGTextureDesc visDesc{ width, height, kVisBufFormatR32Uint, 1u, 1u };
        const RGTextureDesc depthDesc{ width, height, kVisBufFormatD32Float, 1u, 1u };
        const RGTextureDesc hizDesc{ width, height, kVisBufFormatR32Float, hizMips, 1u };
        const RGTextureDesc gbufDesc{ width, height, kVisBufFormatRGBA16Float, 1u, 1u };

        handles.VisibilityBuffer = graph.CreateTexture("VisBuf_VisibilityId", visDesc);
        handles.SceneDepth = graph.CreateTexture("VisBuf_SceneDepth", depthDesc);
        handles.CurrentHiZ = graph.CreateTexture("VisBuf_HiZ_Pass1", hizDesc);
        handles.GBufferDiffuse = graph.CreateTexture("VisBuf_GBufferDiffuse", gbufDesc);
        handles.GBufferNormal = graph.CreateTexture("VisBuf_GBufferNormal", gbufDesc);
        handles.GBufferPBR = graph.CreateTexture("VisBuf_GBufferPBR", gbufDesc);
        handles.GBufferEmission = graph.CreateTexture("VisBuf_GBufferEmission", gbufDesc);

        handles.Pass1VisibleQueue = graph.CreateBuffer("VisBuf_Pass1VisibleQueue", RGBufferDesc{ queueBytes, sizeof(VisibleMeshletCommand) });
        handles.Pass1IndirectArgs = graph.CreateBuffer("VisBuf_Pass1IndirectArgs", RGBufferDesc{ argsBytes, sizeof(uint32) });
        handles.Pass2CandidateQueue = graph.CreateBuffer("VisBuf_Pass2CandidateQueue", RGBufferDesc{ queueBytes, sizeof(MeshletCullCandidate) });
        if (desc.EnablePass2Disocclusion)
        {
            handles.Pass2VisibleQueue = graph.CreateBuffer("VisBuf_Pass2VisibleQueue", RGBufferDesc{ queueBytes, sizeof(VisibleMeshletCommand) });
            handles.Pass2IndirectArgs = graph.CreateBuffer("VisBuf_Pass2IndirectArgs", RGBufferDesc{ argsBytes, sizeof(uint32) });
        }
        if (desc.BuildPostPass2HiZ)
        {
            handles.NextFrameHiZ = graph.CreateTexture("VisBuf_HiZ_NextFrame", hizDesc);
        }

        // 1. Pass-1 Culling (Frustum + Cone + Prev-Hi-Z)
        handles.CullPass1PassIndex = graph.AddPass(
            "VisBuf_CullPass1",
            ERGPassFlags::Compute,
            [&](RGPassBuilder& b)
            {
                if (desc.PreviousHiZ.IsValid())
                    b.Read(desc.PreviousHiZ, ERGResourceState::ShaderResource);
                if (desc.CandidateBuffer.IsValid())
                    b.Read(desc.CandidateBuffer, ERGResourceState::ShaderResource);
                if (desc.InstanceBuffer.IsValid())
                    b.Read(desc.InstanceBuffer, ERGResourceState::ShaderResource);
                if (desc.MeshletBuffer.IsValid())
                    b.Read(desc.MeshletBuffer, ERGResourceState::ShaderResource);

                handles.Pass1VisibleQueue = b.Write(handles.Pass1VisibleQueue, ERGResourceState::UnorderedAccess);
                handles.Pass1IndirectArgs = b.Write(handles.Pass1IndirectArgs, ERGResourceState::UnorderedAccess);
                handles.Pass2CandidateQueue = b.Write(handles.Pass2CandidateQueue, ERGResourceState::UnorderedAccess);
            },
            desc.OnCullPass1);

        // 2. Pass-1 Visibility Rasterization
        handles.RasterPass1PassIndex = graph.AddPass(
            "VisBuf_RasterPass1",
            ERGPassFlags::Graphics,
            [&](RGPassBuilder& b)
            {
                b.Read(handles.Pass1VisibleQueue, ERGResourceState::ShaderResource);
                b.Read(handles.Pass1IndirectArgs, ERGResourceState::IndirectArgument);
                if (desc.InstanceBuffer.IsValid())
                    b.Read(desc.InstanceBuffer, ERGResourceState::ShaderResource);
                if (desc.MeshletBuffer.IsValid())
                    b.Read(desc.MeshletBuffer, ERGResourceState::ShaderResource);
                if (desc.VertexBuffer.IsValid())
                    b.Read(desc.VertexBuffer, ERGResourceState::ShaderResource);

                handles.VisibilityBuffer = b.Write(handles.VisibilityBuffer, ERGResourceState::RenderTarget);
                handles.SceneDepth = b.Write(handles.SceneDepth, ERGResourceState::DepthWrite);
            },
            desc.OnRasterPass1);

        // 3. Hi-Z Downsample Pyramid Build (PreferAsyncCompute)
        handles.HiZBuildPass1PassIndex = graph.AddPass(
            "VisBuf_HiZBuildPass1",
            ERGPassFlags::Compute | ERGPassFlags::PreferAsyncCompute,
            [&](RGPassBuilder& b)
            {
                b.Read(handles.SceneDepth, ERGResourceState::ShaderResource);
                handles.CurrentHiZ = b.Write(handles.CurrentHiZ, ERGResourceState::UnorderedAccess);
            },
            desc.OnHiZBuildPass1);
        if (!desc.EnablePass2Disocclusion)
            graph.MarkOutput(handles.CurrentHiZ);

        // 4 & 5. Optional Pass-2 Disocclusion Culling & Rasterization
        if (desc.EnablePass2Disocclusion)
        {
            handles.CullPass2PassIndex = graph.AddPass(
                "VisBuf_CullPass2",
                ERGPassFlags::Compute,
                [&](RGPassBuilder& b)
                {
                    b.Read(handles.CurrentHiZ, ERGResourceState::ShaderResource);
                    b.Read(handles.Pass2CandidateQueue, ERGResourceState::ShaderResource);
                    if (desc.InstanceBuffer.IsValid())
                        b.Read(desc.InstanceBuffer, ERGResourceState::ShaderResource);
                    if (desc.MeshletBuffer.IsValid())
                        b.Read(desc.MeshletBuffer, ERGResourceState::ShaderResource);

                    handles.Pass2VisibleQueue = b.Write(handles.Pass2VisibleQueue, ERGResourceState::UnorderedAccess);
                    handles.Pass2IndirectArgs = b.Write(handles.Pass2IndirectArgs, ERGResourceState::UnorderedAccess);
                },
                desc.OnCullPass2);

            handles.RasterPass2PassIndex = graph.AddPass(
                "VisBuf_RasterPass2",
                ERGPassFlags::Graphics,
                [&](RGPassBuilder& b)
                {
                    b.Read(handles.Pass2VisibleQueue, ERGResourceState::ShaderResource);
                    b.Read(handles.Pass2IndirectArgs, ERGResourceState::IndirectArgument);
                    if (desc.InstanceBuffer.IsValid())
                        b.Read(desc.InstanceBuffer, ERGResourceState::ShaderResource);
                    if (desc.MeshletBuffer.IsValid())
                        b.Read(desc.MeshletBuffer, ERGResourceState::ShaderResource);
                    if (desc.VertexBuffer.IsValid())
                        b.Read(desc.VertexBuffer, ERGResourceState::ShaderResource);

                    handles.VisibilityBuffer = b.ReadWrite(handles.VisibilityBuffer, ERGResourceState::RenderTarget);
                    handles.SceneDepth = b.ReadWrite(handles.SceneDepth, ERGResourceState::DepthWrite);
                },
                desc.OnRasterPass2);
        }

        // 6. Optional Post-Pass-2 Hi-Z Pyramid Rebuild for Next Frame (PreferAsyncCompute; overlaps with Resolve)
        if (desc.BuildPostPass2HiZ)
        {
            handles.HiZBuildPostPass2PassIndex = graph.AddPass(
                "VisBuf_HiZBuildPostPass2",
                ERGPassFlags::Compute | ERGPassFlags::PreferAsyncCompute,
                [&](RGPassBuilder& b)
                {
                    b.Read(handles.SceneDepth, ERGResourceState::ShaderResource);
                    handles.NextFrameHiZ = b.Write(handles.NextFrameHiZ, ERGResourceState::UnorderedAccess);
                },
                desc.OnHiZBuildPostPass2);
            graph.MarkOutput(handles.NextFrameHiZ);
        }

        // 7. Visibility Buffer Material Resolve -> G-Buffer
        handles.MaterialResolvePassIndex = graph.AddPass(
            "VisBuf_MaterialResolve",
            ERGPassFlags::Compute,
            [&](RGPassBuilder& b)
            {
                b.Read(handles.VisibilityBuffer, ERGResourceState::ShaderResource);
                b.Read(handles.SceneDepth, ERGResourceState::ShaderResource);
                if (desc.InstanceBuffer.IsValid())
                    b.Read(desc.InstanceBuffer, ERGResourceState::ShaderResource);
                if (desc.MeshletBuffer.IsValid())
                    b.Read(desc.MeshletBuffer, ERGResourceState::ShaderResource);
                if (desc.VertexBuffer.IsValid())
                    b.Read(desc.VertexBuffer, ERGResourceState::ShaderResource);
                if (desc.MaterialBuffer.IsValid())
                    b.Read(desc.MaterialBuffer, ERGResourceState::ShaderResource);

                handles.GBufferDiffuse = b.Write(handles.GBufferDiffuse, ERGResourceState::UnorderedAccess);
                handles.GBufferNormal = b.Write(handles.GBufferNormal, ERGResourceState::UnorderedAccess);
                handles.GBufferPBR = b.Write(handles.GBufferPBR, ERGResourceState::UnorderedAccess);
                handles.GBufferEmission = b.Write(handles.GBufferEmission, ERGResourceState::UnorderedAccess);
            },
            desc.OnMaterialResolve);

        return handles;
    }

    VisibilityBufferOrderReport ValidateVisibilityBufferPassOrder(
        const RGDebugSnapshot& snapshot,
        const VisibilityBufferGraphHandles& handles)
    {
        VisibilityBufferOrderReport report{};

        const RGDebugPassInfo* pCull1 = VisBufFindPassInfo(snapshot, handles.CullPass1PassIndex);
        const RGDebugPassInfo* pRaster1 = VisBufFindPassInfo(snapshot, handles.RasterPass1PassIndex);
        const RGDebugPassInfo* pHiZ1 = VisBufFindPassInfo(snapshot, handles.HiZBuildPass1PassIndex);
        const RGDebugPassInfo* pCull2 = VisBufFindPassInfo(snapshot, handles.CullPass2PassIndex);
        const RGDebugPassInfo* pRaster2 = VisBufFindPassInfo(snapshot, handles.RasterPass2PassIndex);
        const RGDebugPassInfo* pHiZ2 = VisBufFindPassInfo(snapshot, handles.HiZBuildPostPass2PassIndex);
        const RGDebugPassInfo* pResolve = VisBufFindPassInfo(snapshot, handles.MaterialResolvePassIndex);

        if (!pCull1 || !pRaster1 || !pHiZ1 || !pResolve)
        {
            report.Diagnostics = "Missing required Visibility Buffer passes in RenderGraph snapshot.";
            return report;
        }
        if (pCull1->Culled || pRaster1->Culled || pHiZ1->Culled || pResolve->Culled)
        {
            report.Diagnostics = "One or more core Visibility Buffer passes were unexpectedly culled.";
            return report;
        }

        report.Pass1CullBeforeRaster = pCull1->ExecutionIndex < pRaster1->ExecutionIndex;
        report.Pass1RasterBeforeHiZ = pRaster1->ExecutionIndex < pHiZ1->ExecutionIndex;

        if (pCull2 && pRaster2)
        {
            if (pCull2->Culled || pRaster2->Culled)
            {
                report.Diagnostics = "Pass-2 disocclusion passes were unexpectedly culled.";
                return report;
            }
            report.HiZBeforePass2Cull = pHiZ1->ExecutionIndex < pCull2->ExecutionIndex;
            report.Pass2CullBeforeRaster = pCull2->ExecutionIndex < pRaster2->ExecutionIndex;
            report.Pass2RasterBeforeResolve = pRaster2->ExecutionIndex < pResolve->ExecutionIndex;
        }
        else
        {
            report.HiZBeforePass2Cull = true;
            report.Pass2CullBeforeRaster = true;
            report.Pass2RasterBeforeResolve = pRaster1->ExecutionIndex < pResolve->ExecutionIndex;
        }

        const bool hiz1Async = pHiZ1->Queue == ERGQueueType::AsyncCompute;
        const bool hiz2Async = (!pHiZ2 || pHiZ2->Culled || pHiZ2->Queue == ERGQueueType::AsyncCompute);
        report.HiZOnAsyncCompute = hiz1Async && hiz2Async;

        report.Valid = report.Pass1CullBeforeRaster &&
            report.Pass1RasterBeforeHiZ &&
            report.HiZBeforePass2Cull &&
            report.Pass2CullBeforeRaster &&
            report.Pass2RasterBeforeResolve;

        if (!report.Valid)
            report.Diagnostics = "Visibility Buffer pass ordering invariant violated.";
        else
            report.Diagnostics = "OK";
        return report;
    }
}
