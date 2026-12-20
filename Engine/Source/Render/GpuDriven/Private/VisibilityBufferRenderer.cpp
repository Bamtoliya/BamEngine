#include "VisibilityBufferRenderer.h"

#include "RHI.h"
#include "RHIPipeline.h"
#include "ResourceManager.h"
#include "Shader.h"
#include "Unicode.h"

#include <algorithm>
#include <cmath>

namespace Engine
{
    namespace
    {
        constexpr uint32 kVisBufFormatR32Uint = 10u;
        constexpr uint32 kVisBufFormatD32Float = 11u;
        constexpr uint32 kVisBufFormatR32Float = 12u;
        constexpr uint32 kVisBufFormatRGBA16Float = 13u;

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

    void VisibilityBufferRenderer::Free()
    {
        Safe_Release(m_HiZDownsamplePipeline);
        Safe_Release(m_MeshletCullPipeline);
        Safe_Release(m_ResolvePipeline);
        m_PipelineFailed = false;
        m_RHI = nullptr;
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
