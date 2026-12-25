#pragma once

#include "Engine_API.h"
#include "FrustumCuller.h"
#include "MeshletBuilder.h"
#include "RenderCommands.h"
#include "RenderGraph.h"
#include "RenderTypes.h"
#include "Result.h"
#include "Types.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

struct CameraBuffer;

namespace Engine
{
    class RHI;
    class RHIBuffer;
    class RHIPipeline;
    class RHITexture;
    class Mesh;

    // -------------------------------------------------------------------------
    // Visibility Buffer Bit-Packing Constants (matches visibilityBuffer.hlsli)
    // -------------------------------------------------------------------------
    inline constexpr uint32 kVisibilityId32ValidBit = 0x80000000u;
    inline constexpr uint32 kVisibilityId32TriangleBits = 7u;
    inline constexpr uint32 kVisibilityId32MeshletBits = 11u;
    inline constexpr uint32 kVisibilityId32InstanceBits = 13u;
    inline constexpr uint32 kVisibilityId32TriangleMask = (1u << kVisibilityId32TriangleBits) - 1u;  // 0..127
    inline constexpr uint32 kVisibilityId32MeshletMask = (1u << kVisibilityId32MeshletBits) - 1u;    // 0..2047
    inline constexpr uint32 kVisibilityId32InstanceMask = (1u << kVisibilityId32InstanceBits) - 1u;  // 0..8191
    inline constexpr uint32 kVisibilityId32MeshletShift = 7u;
    inline constexpr uint32 kVisibilityId32InstanceShift = 18u;

    inline constexpr uint64 kVisibilityId64ValidBit = 0x0000000080000000ull;
    inline constexpr uint32 kVisibilityId64TriangleMask = 0x7Fu;
    inline constexpr uint32 kVisibilityId64MeshletMask = 0x00FFFFFFu; // 24-bit global meshlet index
    inline constexpr uint32 kVisibilityId64MeshletShift = 7u;

    inline constexpr uint32 kVisibilityInstanceFlagTwoSided = 1u << 0u;
    inline constexpr uint32 kVisibilityCullFlagEnableCone = 1u << 0u;
    inline constexpr uint32 kVisibilityCullFlagEnableHiZ = 1u << 1u;
    inline constexpr uint32 kVisibilityCullFlagHasPrevHiZ = 1u << 2u;

    struct VisibilityId
    {
        uint32 InstanceId = 0u;
        uint32 MeshletId = 0u;
        uint32 TriangleId = 0u;
        bool Valid = false;

        constexpr bool operator==(const VisibilityId&) const noexcept = default;
    };

    // 32-bit Visibility ID encoding:
    //   [31]    = valid bit (1 for geometry; 0u sentinel = sky/empty)
    //   [30:18] = instanceId (13 bits, 0..8191)
    //   [17:7]  = meshletId  (11 bits, 0..2047)
    //   [6:0]   = triangleId ( 7 bits, 0..127)
    [[nodiscard]] constexpr uint32 PackVisibilityId(uint32 instanceId, uint32 meshletId, uint32 triangleId) noexcept
    {
        return kVisibilityId32ValidBit |
            ((instanceId & kVisibilityId32InstanceMask) << kVisibilityId32InstanceShift) |
            ((meshletId & kVisibilityId32MeshletMask) << kVisibilityId32MeshletShift) |
            (triangleId & kVisibilityId32TriangleMask);
    }

    [[nodiscard]] constexpr VisibilityId UnpackVisibilityId(uint32 packed) noexcept
    {
        if ((packed & kVisibilityId32ValidBit) == 0u)
            return {};
        VisibilityId out{};
        out.TriangleId = packed & kVisibilityId32TriangleMask;
        out.MeshletId = (packed >> kVisibilityId32MeshletShift) & kVisibilityId32MeshletMask;
        out.InstanceId = (packed >> kVisibilityId32InstanceShift) & kVisibilityId32InstanceMask;
        out.Valid = true;
        return out;
    }

    [[nodiscard]] constexpr bool UnpackVisibilityId(
        uint32 packed, uint32& outInstanceId, uint32& outMeshletId, uint32& outTriangleId) noexcept
    {
        const VisibilityId id = UnpackVisibilityId(packed);
        outInstanceId = id.InstanceId;
        outMeshletId = id.MeshletId;
        outTriangleId = id.TriangleId;
        return id.Valid;
    }

    // 64-bit Visibility ID encoding (high-capacity / uint2 GPU contract):
    //   [63:32] = instanceId (32 bits)
    //   [31]    = valid bit  (1 for geometry; 0ull sentinel = sky/empty)
    //   [30:7]  = meshletId  (24 bits, 0..16,777,215)
    //   [6:0]   = triangleId ( 7 bits, 0..127)
    [[nodiscard]] constexpr uint64 PackVisibilityId64(uint32 instanceId, uint32 meshletId, uint32 triangleId) noexcept
    {
        const uint64 lo = kVisibilityId64ValidBit |
            (static_cast<uint64>(meshletId & kVisibilityId64MeshletMask) << kVisibilityId64MeshletShift) |
            static_cast<uint64>(triangleId & kVisibilityId64TriangleMask);
        return (static_cast<uint64>(instanceId) << 32u) | lo;
    }

    [[nodiscard]] constexpr VisibilityId UnpackVisibilityId64(uint64 packed) noexcept
    {
        if ((packed & kVisibilityId64ValidBit) == 0ull)
            return {};
        VisibilityId out{};
        out.TriangleId = static_cast<uint32>(packed) & kVisibilityId64TriangleMask;
        out.MeshletId = (static_cast<uint32>(packed) >> kVisibilityId64MeshletShift) & kVisibilityId64MeshletMask;
        out.InstanceId = static_cast<uint32>(packed >> 32u);
        out.Valid = true;
        return out;
    }

    [[nodiscard]] constexpr bool UnpackVisibilityId64(
        uint64 packed, uint32& outInstanceId, uint32& outMeshletId, uint32& outTriangleId) noexcept
    {
        const VisibilityId id = UnpackVisibilityId64(packed);
        outInstanceId = id.InstanceId;
        outMeshletId = id.MeshletId;
        outTriangleId = id.TriangleId;
        return id.Valid;
    }

    // -------------------------------------------------------------------------
    // GPU-Aligned Shared Contract Structs (1:1 with visibilityBuffer.hlsli)
    // -------------------------------------------------------------------------
    struct alignas(16) GpuVisibilityInstance
    {
        mat4 WorldMatrix{ 1.0f };
        mat4 InvWorldMatrix{ 1.0f };
        uint32 MaterialIndex = 0u;
        uint32 MeshletOffset = 0u;
        uint32 MeshletCount = 0u;
        uint32 Flags = 0u;
        uint32 VertexBaseOffset = 0u;
        uint32 MeshletVertexBaseOffset = 0u;
        uint32 MeshletTriangleBaseOffset = 0u;
        uint32 Pad0 = 0u;
    };
    static_assert(sizeof(GpuVisibilityInstance) == 160, "GpuVisibilityInstance must match visibilityBuffer.hlsli (160B)");

    struct alignas(16) MeshletCullCandidate
    {
        uint32 InstanceId = 0u;
        uint32 MeshletId = 0u;
        uint32 Flags = 0u;
        uint32 Pad0 = 0u;
    };
    static_assert(sizeof(MeshletCullCandidate) == 16, "MeshletCullCandidate must match visibilityBuffer.hlsli (16B)");

    struct alignas(16) VisibleMeshletCommand
    {
        uint32 InstanceId = 0u;
        uint32 MeshletId = 0u;
        uint32 TriangleCount = 0u;
        uint32 PassIndex = 0u;
    };
    static_assert(sizeof(VisibleMeshletCommand) == 16, "VisibleMeshletCommand must match visibilityBuffer.hlsli (16B)");

    struct alignas(16) HiZDownsampleParams
    {
        uint32 SrcWidth = 1u;
        uint32 SrcHeight = 1u;
        uint32 DstWidth = 1u;
        uint32 DstHeight = 1u;
        uint32 SrcMip = 0u;
        uint32 Pad0 = 0u;
        uint32 Pad1 = 0u;
        uint32 Pad2 = 0u;
    };
    static_assert(sizeof(HiZDownsampleParams) == 32, "HiZDownsampleParams must match visibilityBuffer.hlsli (32B)");

    struct alignas(16) MeshletCullParams
    {
        mat4 ViewProj{ 1.0f };
        mat4 PrevViewProj{ 1.0f };
        vec4 FrustumPlanes[6] = {};
        vec4 CameraPosAndBias{ 0.0f, 0.0f, 0.0f, 1.0e-5f };
        uint32 HiZInfo[4] = {};   // x: mip0W, y: mip0H, z: mipCount, w: cullFlags
        uint32 Control[4] = {};   // x: passIndex, y: candidateCount, z: maxVisible, w: pass2QueueOffset
    };
    static_assert(sizeof(MeshletCullParams) == 272, "MeshletCullParams must match visibilityBuffer.hlsli (272B)");

    struct alignas(16) VisibilityResolveParams
    {
        mat4 ViewProj{ 1.0f };
        mat4 InvViewProj{ 1.0f };
        uint32 ScreenInfo[4] = {}; // x: width, y: height, z: instanceCount, w: materialCount
        vec4 ClearColor{ 0.0f };
    };
    static_assert(sizeof(VisibilityResolveParams) == 160, "VisibilityResolveParams must match visibilityBuffer.hlsli (160B)");

    struct alignas(16) GpuVisibilityVertex
    {
        vec4 PositionAndU{ 0.0f };
        vec4 NormalAndV{ 0.0f, 1.0f, 0.0f, 0.0f };
        vec4 Color{ 1.0f };
    };
    static_assert(sizeof(GpuVisibilityVertex) == 48, "GpuVisibilityVertex must match visibilityBuffer.hlsli (48B)");

    struct alignas(16) GpuVisibilityMaterial
    {
        vec4 BaseColor{ 1.0f };
        vec4 EmissiveAndRoughness{ 0.0f, 0.0f, 0.0f, 0.5f };
        vec4 MetallicAoSpecFlags{ 0.0f, 1.0f, 0.5f, 0.0f };
    };
    static_assert(sizeof(GpuVisibilityMaterial) == 48, "GpuVisibilityMaterial must match visibilityBuffer.hlsli (48B)");

    struct alignas(16) VisSceneBufferLayout
    {
        uint32 MeshletsByteOffset = 0u;
        uint32 MeshletVertsByteOffset = 0u;
        uint32 MeshletTrisByteOffset = 0u;
        uint32 VerticesByteOffset = 0u;
        uint32 GeomBufferBindlessIndex = 0xFFFFFFFFu;
        uint32 InstancesBufferBindlessIndex = 0xFFFFFFFFu;
        uint32 DebugViewMode = 0u;
        uint32 Pad0 = 0u;
    };
    static_assert(sizeof(VisSceneBufferLayout) == 32, "VisSceneBufferLayout must match visibilityBuffer.hlsli (32B)");

    struct VisibilityBufferGpuFrameInputs
    {
        mat4 ViewProj{ 1.0f };
        mat4 InvViewProj{ 1.0f };
        mat4 PrevViewProj{ 1.0f };
        vec3 CameraPos{ 0.0f };
        uint32 ScreenWidth = 0u;
        uint32 ScreenHeight = 0u;
        uint32 DebugView = 0u;
        bool EnableConeCulling = true;
        bool EnableHiZCulling = true;
        RHITexture* PrevHiZTexture = nullptr;
    };

    struct VisibilityBufferGpuOutputs
    {
        uint32 OverlayBindlessIndex = 0xFFFFFFFFu;
        bool Active = false;
        uint32 DebugView = 0u;
        uint32 InstanceCount = 0u;
        uint32 CandidateCount = 0u;
    };

    // -------------------------------------------------------------------------
    // Conservative Max-Depth Hi-Z Pyramid (Standard-Z: 0=Near, 1=Far)
    // Mirrors hizDownsampleCS.hlsl & meshletCullCS.hlsl 1:1.
    // -------------------------------------------------------------------------
    class ENGINE_API HiZPyramid
    {
    public:
        [[nodiscard]] static uint32 ComputeMipCount(uint32 width, uint32 height) noexcept;

        // Builds full conservative max-depth mip chain from a mip-0 depth buffer (row-major, size = width * height).
        void BuildFromDepthBuffer(uint32 width, uint32 height, std::span<const f32> depthMip0);
        void Clear();

        [[nodiscard]] bool IsValid() const noexcept { return !m_Mips.empty() && m_Width > 0u && m_Height > 0u; }
        [[nodiscard]] uint32 GetWidth(uint32 mip = 0u) const noexcept;
        [[nodiscard]] uint32 GetHeight(uint32 mip = 0u) const noexcept;
        [[nodiscard]] uint32 GetMipCount() const noexcept { return static_cast<uint32>(m_Mips.size()); }
        [[nodiscard]] f32 SampleTexel(uint32 x, uint32 y, uint32 mip) const noexcept;

        [[nodiscard]] static bool ProjectSphereToScreenRect(
            const vec3& worldCenter,
            f32 worldRadius,
            const mat4& viewProj,
            vec2& outMinUV,
            vec2& outMaxUV,
            f32& outMinZ) noexcept;

        // Returns true ONLY when the entire conservative screen-space footprint of the sphere is strictly
        // farther than the farthest occluder texel + depthBias (guaranteed zero false-negative culling).
        [[nodiscard]] bool IsSphereOccluded(
            const vec3& worldCenter,
            f32 worldRadius,
            const mat4& viewProj,
            f32 depthBias = 1.0e-5f) const noexcept;

    private:
        struct MipLevel
        {
            uint32 Width = 0u;
            uint32 Height = 0u;
            std::vector<f32> Texels;
        };

        uint32 m_Width = 0u;
        uint32 m_Height = 0u;
        std::vector<MipLevel> m_Mips;
    };

    // -------------------------------------------------------------------------
    // 2-Pass GPU/CPU-Contract Occlusion Culling & Visibility Buffer Renderer
    // -------------------------------------------------------------------------
    struct TwoPassCullStats
    {
        uint32 CandidateCount = 0u;
        uint32 VisibleCount = 0u;
        uint32 Pass2CandidateCount = 0u;
        uint32 FrustumCulledCount = 0u;
        uint32 ConeCulledCount = 0u;
        uint32 HiZCulledCount = 0u;
    };

    struct TwoPassCullOutput
    {
        std::vector<VisibleMeshletCommand> VisibleMeshlets;
        std::vector<MeshletCullCandidate> Pass2Candidates;
        TwoPassCullStats Stats{};
    };

    class ENGINE_API VisibilityBufferRenderer final
    {
    public:
        EResult Initialize(RHI* rhi);
        void Free();
        [[nodiscard]] bool CanUse();

        // Global runtime toggle (wired to r.VisibilityBuffer.Enabled CVar, default false for zero cost when OFF)
        static void SetGlobalEnabled(bool enabled) noexcept;
        [[nodiscard]] static bool IsGlobalEnabled() noexcept;

        // Live GPU execution lifecycle (called from DeferredSceneRenderer VisibilityBuffer & Lighting passes)
        [[nodiscard]] bool HasGpuResources() const noexcept;
        [[nodiscard]] uint32 GetGpuScreenWidth() const noexcept { return m_GpuScreenWidth; }
        [[nodiscard]] uint32 GetGpuScreenHeight() const noexcept { return m_GpuScreenHeight; }
        void ShutdownGPU();
        void ResetSceneCache();
        [[nodiscard]] bool EnsureGpuResources(RHI* rhi, uint32 screenWidth, uint32 screenHeight);

        bool CullAndDrawVisibilityBufferGPU(
            RHI* rhi,
            const std::vector<StaticDrawCommand>& staticCommands,
            const CameraBuffer& sceneCamera,
            const VisibilityBufferGpuFrameInputs& inputs,
            uint32& outInstanceCount,
            uint32& outMaterialCount,
            uint32& outCandidateCount,
            VisSceneBufferLayout& outLayout);

        bool DispatchResolveGPU(
            RHI* rhi,
            RHITexture* visibilityBufferTex,
            const VisibilityBufferGpuFrameInputs& inputs,
            uint32 instanceCount,
            uint32 materialCount,
            const VisSceneBufferLayout& layout,
            VisibilityBufferGpuOutputs& outOutputs);

        [[nodiscard]] static f32 ComputeWorldMaxScale(const mat4& worldMatrix) noexcept;

        [[nodiscard]] static GpuVisibilityInstance MakeInstance(
            const mat4& worldMatrix,
            uint32 materialIndex,
            uint32 meshletOffset,
            uint32 meshletCount,
            uint32 flags = 0u,
            uint32 vertexBaseOffset = 0u,
            uint32 meshletVertexBaseOffset = 0u,
            uint32 meshletTriangleBaseOffset = 0u) noexcept;

        // Pass 1 (CPU/GPU-contract parity with meshletCullCS.hlsl passIndex=0):
        //   Frustum cull (current ViewProj) + Backface cone cull + Previous-frame Hi-Z occlusion test.
        //   Candidates occluded by PrevHiZ are deferred to Pass2Candidates instead of permanently dropped.
        [[nodiscard]] TwoPassCullOutput EvaluatePass1CPU(
            std::span<const MeshletCullCandidate> candidates,
            std::span<const GpuVisibilityInstance> instances,
            std::span<const MeshletDesc> meshlets,
            const mat4& currentViewProj,
            const mat4& prevViewProj,
            const vec3& cameraPos,
            const HiZPyramid* prevHiZ = nullptr,
            bool enableConeCulling = true,
            bool enableHiZCulling = true,
            f32 depthBias = 1.0e-5f) const;

        // Pass 2 (CPU/GPU-contract parity with meshletCullCS.hlsl passIndex=1):
        //   Re-tests Pass2Candidates against Current-frame Hi-Z pyramid built from Pass 1 depth.
        //   Newly disoccluded meshlets are rescued into VisibleMeshlets; still-occluded meshlets are culled.
        [[nodiscard]] TwoPassCullOutput EvaluatePass2CPU(
            std::span<const MeshletCullCandidate> pass2Candidates,
            std::span<const GpuVisibilityInstance> instances,
            std::span<const MeshletDesc> meshlets,
            const mat4& currentViewProj,
            const HiZPyramid& currentHiZ,
            bool enableHiZCulling = true,
            f32 depthBias = 1.0e-5f) const;

    private:
        struct CachedMeshEntry
        {
            uint64 GeometryVersion = 0u;
            uint32 MeshletOffset = 0u;
            uint32 MeshletCount = 0u;
            uint32 VertexBaseOffset = 0u;
            uint32 MeshletVertexBaseOffset = 0u;
            uint32 MeshletTriangleBaseOffset = 0u;
            bool Valid = false;
        };

        EResult EnsurePipelines();
        bool EnsureLiveGpuPipelines(RHI* rhi);
        bool EnsureStaticGeomBuffer(RHI* rhi);
        bool EnsureFrameBuffers(RHI* rhi, uint32 slot, uint32 instanceCap, uint32 materialCap, uint32 candidateCap);

        RHI* m_RHI = nullptr;
        RHIPipeline* m_HiZDownsamplePipeline = nullptr;
        RHIPipeline* m_ArgsInitPipeline = nullptr;
        RHIPipeline* m_MeshletCullPipeline = nullptr;
        RHIPipeline* m_RasterPipeline = nullptr;
        RHIPipeline* m_ResolvePipeline = nullptr;
        bool m_PipelineFailed = false;
        bool m_LivePipelinesFailed = false;

        // Live GPU resources (allocated lazily only when r.VisibilityBuffer.Enabled == true)
        RHITexture* m_ResolvedOverlayTex = nullptr;
        RHIBuffer* m_UnitMeshletIndexBuffer = nullptr;
        RHIBuffer* m_StaticGeomBuffer = nullptr;
        RHIBuffer* m_VisibleQueueBuffer = nullptr;
        RHIBuffer* m_IndirectArgsBuffer = nullptr;
        std::array<RHIBuffer*, MAX_SWAPCHAIN_BUFFERS> m_InstancesBuffers{};
        std::array<RHIBuffer*, MAX_SWAPCHAIN_BUFFERS> m_MaterialsBuffers{};
        std::array<RHIBuffer*, MAX_SWAPCHAIN_BUFFERS> m_CandidatesBuffers{};
        uint32 m_GpuScreenWidth = 0u;
        uint32 m_GpuScreenHeight = 0u;
        uint32 m_VisibleQueueCapacity = 0u;
        uint32 m_StaticGeomBufferSize = 0u;

        // Cached static meshlet pool (rebuilt only when a new Mesh* or changed GeometryVersion is seen)
        std::unordered_map<const Mesh*, CachedMeshEntry> m_MeshCache;
        std::vector<MeshletDesc> m_CachedMeshlets;
        std::vector<uint32> m_CachedMeshletVertices;
        std::vector<uint8> m_CachedMeshletTriangles;
        std::vector<GpuVisibilityVertex> m_CachedVertices;
        std::vector<uint8> m_StaticGeomStaging;
        VisSceneBufferLayout m_StaticLayout{};
        bool m_StaticGeomDirty = false;

        // Per-frame scratch staging vectors
        std::vector<GpuVisibilityInstance> m_FrameInstances;
        std::vector<GpuVisibilityMaterial> m_FrameMaterials;
        std::vector<MeshletCullCandidate> m_FrameCandidates;
    };

    // -------------------------------------------------------------------------
    // RenderGraph 2.0 Integration for 2-Pass Hi-Z + Visibility Buffer Pipeline
    // -------------------------------------------------------------------------
    struct VisibilityBufferGraphDesc
    {
        uint32 ViewportWidth = 1280u;
        uint32 ViewportHeight = 720u;
        uint32 MaxVisibleMeshlets = 65536u;

        // Optional external resources; if invalid, ScheduleVisibilityBufferPasses creates transient handles.
        RGTextureHandle PreviousHiZ{};
        RGBufferHandle CandidateBuffer{};
        RGBufferHandle InstanceBuffer{};
        RGBufferHandle MeshletBuffer{};
        RGBufferHandle VertexBuffer{};
        RGBufferHandle MaterialBuffer{};

        bool EnablePass2Disocclusion = true;
        bool BuildPostPass2HiZ = true;

        RenderGraph::ExecuteCallback OnCullPass1{};
        RenderGraph::ExecuteCallback OnRasterPass1{};
        RenderGraph::ExecuteCallback OnHiZBuildPass1{};
        RenderGraph::ExecuteCallback OnCullPass2{};
        RenderGraph::ExecuteCallback OnRasterPass2{};
        RenderGraph::ExecuteCallback OnHiZBuildPostPass2{};
        RenderGraph::ExecuteCallback OnMaterialResolve{};
    };

    struct VisibilityBufferGraphHandles
    {
        RGTextureHandle VisibilityBuffer{};
        RGTextureHandle SceneDepth{};
        RGTextureHandle CurrentHiZ{};
        RGTextureHandle NextFrameHiZ{};
        RGTextureHandle GBufferDiffuse{};
        RGTextureHandle GBufferNormal{};
        RGTextureHandle GBufferPBR{};
        RGTextureHandle GBufferEmission{};

        RGBufferHandle Pass1VisibleQueue{};
        RGBufferHandle Pass1IndirectArgs{};
        RGBufferHandle Pass2CandidateQueue{};
        RGBufferHandle Pass2VisibleQueue{};
        RGBufferHandle Pass2IndirectArgs{};

        uint32 CullPass1PassIndex = UINT32_MAX;
        uint32 RasterPass1PassIndex = UINT32_MAX;
        uint32 HiZBuildPass1PassIndex = UINT32_MAX;
        uint32 CullPass2PassIndex = UINT32_MAX;
        uint32 RasterPass2PassIndex = UINT32_MAX;
        uint32 HiZBuildPostPass2PassIndex = UINT32_MAX;
        uint32 MaterialResolvePassIndex = UINT32_MAX;
    };

    struct VisibilityBufferOrderReport
    {
        bool Valid = false;
        bool Pass1CullBeforeRaster = false;
        bool Pass1RasterBeforeHiZ = false;
        bool HiZBeforePass2Cull = false;
        bool Pass2CullBeforeRaster = false;
        bool Pass2RasterBeforeResolve = false;
        bool HiZOnAsyncCompute = false;
        std::string Diagnostics;
    };

    // Registers the 2-pass Hi-Z occlusion culling, Visibility Buffer rasterization,
    // AsyncCompute Hi-Z pyramid downsample, and Visibility Material Resolve passes in RenderGraph 2.0.
    [[nodiscard]] ENGINE_API VisibilityBufferGraphHandles ScheduleVisibilityBufferPasses(
        RenderGraph& graph,
        const VisibilityBufferGraphDesc& desc);

    // Validates compiled RenderGraph execution ordering and AsyncCompute queue scheduling invariants.
    [[nodiscard]] ENGINE_API VisibilityBufferOrderReport ValidateVisibilityBufferPassOrder(
        const RGDebugSnapshot& snapshot,
        const VisibilityBufferGraphHandles& handles);
}
