#ifndef BAM_VISIBILITY_BUFFER_HLSLI
#define BAM_VISIBILITY_BUFFER_HLSLI

// Stage 4 Step 1 (Q6-A): Shared Meshlet + 2-Pass Hi-Z Occlusion + Visibility Buffer GPU contracts.
// All struct byte layouts match MeshletBuilder.h and VisibilityBufferRenderer.h 1:1.

static const uint VIS_ID32_VALID_BIT      = 0x80000000u;
static const uint VIS_ID32_TRIANGLE_BITS  = 7u;
static const uint VIS_ID32_MESHLET_BITS   = 11u;
static const uint VIS_ID32_INSTANCE_BITS  = 13u;
static const uint VIS_ID32_TRIANGLE_MASK  = (1u << VIS_ID32_TRIANGLE_BITS) - 1u;  // 0x7F (0..127)
static const uint VIS_ID32_MESHLET_MASK   = (1u << VIS_ID32_MESHLET_BITS) - 1u;   // 0x7FF (0..2047)
static const uint VIS_ID32_INSTANCE_MASK  = (1u << VIS_ID32_INSTANCE_BITS) - 1u;  // 0x1FFF (0..8191)
static const uint VIS_ID32_MESHLET_SHIFT  = 7u;
static const uint VIS_ID32_INSTANCE_SHIFT = 18u;

static const uint VIS_ID64_VALID_BIT      = 0x80000000u;
static const uint VIS_ID64_TRIANGLE_MASK  = 0x7Fu;
static const uint VIS_ID64_MESHLET_MASK   = 0xFFFFFFu; // 24-bit global meshlet index
static const uint VIS_ID64_MESHLET_SHIFT  = 7u;

static const uint VIS_INSTANCE_FLAG_TWO_SIDED = 1u << 0u;
static const uint VIS_CULL_FLAG_ENABLE_CONE   = 1u << 0u;
static const uint VIS_CULL_FLAG_ENABLE_HIZ    = 1u << 1u;
static const uint VIS_CULL_FLAG_HAS_PREV_HIZ  = 1u << 2u;

// Indirect args & stats layout in RWStructuredBuffer<uint> g_IndirectArgs (u1, space3):
//   [0..4]   : Current pass DrawIndexedIndirect / DispatchMeshIndirect args
//   [5]      : VisibleMeshletCount (current pass)
//   [6]      : Pass2CandidateCount (disoccluded candidates emitted in Pass 1)
//   [7]      : FrustumCulledCount
//   [8]      : ConeCulledCount
//   [9]      : HiZCulledCount
//   [10..12] : Pass2 DispatchIndirect args (ThreadGroupCountX, 1, 1)
static const uint VIS_COUNTER_VISIBLE_COUNT   = 5u;
static const uint VIS_COUNTER_PASS2_COUNT     = 6u;
static const uint VIS_COUNTER_FRUSTUM_CULLED  = 7u;
static const uint VIS_COUNTER_CONE_CULLED     = 8u;
static const uint VIS_COUNTER_HIZ_CULLED      = 9u;
static const uint VIS_COUNTER_PASS2_DISPATCHX = 10u;
static const uint VIS_COUNTER_PASS2_DISPATCHY = 11u;
static const uint VIS_COUNTER_PASS2_DISPATCHZ = 12u;

// 64 bytes; matches Engine::MeshletDesc.
struct MeshletDesc
{
    uint VertexOffset;
    uint VertexCount;
    uint TriangleOffset;
    uint TriangleCount;

    float3 BoundsCenter;
    float BoundsRadius;

    float3 ConeApex;
    float ConeCutoff;

    float3 ConeAxis;
    uint PackedConeS8;
};

// 160 bytes; matches Engine::GpuVisibilityInstance.
struct GpuVisibilityInstance
{
    float4x4 WorldMatrix;
    float4x4 InvWorldMatrix;
    uint MaterialIndex;
    uint MeshletOffset;
    uint MeshletCount;
    uint Flags;
    uint VertexBaseOffset;
    uint MeshletVertexBaseOffset;
    uint MeshletTriangleBaseOffset;
    uint Pad0;
};

// 16 bytes; matches Engine::MeshletCullCandidate.
struct MeshletCullCandidate
{
    uint InstanceId;
    uint MeshletId;
    uint Flags;
    uint Pad0;
};

// 16 bytes; matches Engine::VisibleMeshletCommand.
struct VisibleMeshletCommand
{
    uint InstanceId;
    uint MeshletId;
    uint TriangleCount;
    uint PassIndex;
};

// 32 bytes; matches Engine::HiZDownsampleParams.
struct HiZDownsampleParams
{
    uint SrcWidth;
    uint SrcHeight;
    uint DstWidth;
    uint DstHeight;
    uint SrcMip;
    uint Pad0;
    uint Pad1;
    uint Pad2;
};

// 272 bytes; matches Engine::MeshletCullParams.
struct MeshletCullParams
{
    float4x4 ViewProj;
    float4x4 PrevViewProj;
    float4 FrustumPlanes[6];
    float4 CameraPosAndBias; // xyz: World camera pos, w: Hi-Z depth bias (Standard-Z)
    uint4 HiZInfo;           // x: mip0Width, y: mip0Height, z: mipCount, w: flags
    uint4 Control;           // x: passIndex (0=Pass1, 1=Pass2), y: candidateCount, z: maxVisible, w: pass2QueueOffset
};

// 160 bytes; matches Engine::VisibilityResolveParams.
struct VisibilityResolveParams
{
    float4x4 ViewProj;
    float4x4 InvViewProj;
    uint4 ScreenInfo; // x: width, y: height, z: instanceCount, w: materialCount
    float4 ClearColor;
};

// 48 bytes; matches Engine::GpuVisibilityVertex.
struct GpuVisibilityVertex
{
    float4 PositionAndU; // xyz: local position, w: uv.x
    float4 NormalAndV;   // xyz: local normal, w: uv.y
    float4 Color;        // rgba vertex color
};

// 48 bytes; matches Engine::GpuVisibilityMaterial.
struct GpuVisibilityMaterial
{
    float4 BaseColor;
    float4 EmissiveAndRoughness; // xyz: emissive, w: roughness
    float4 MetallicAoSpecFlags;  // x: metallic, y: ao, z: specularLevel, w: flags (as float/uint)
};

// 32 bytes; matches Engine::VisSceneBufferLayout (b1, space3 in Compute; b0, space3 in visibilityBufferVS).
struct VisSceneBufferLayout
{
    uint MeshletsByteOffset;
    uint MeshletVertsByteOffset;
    uint MeshletTrisByteOffset;
    uint VerticesByteOffset;
    uint GeomBufferBindlessIndex;
    uint InstancesBufferBindlessIndex;
    uint DebugViewMode; // 0=Off/Resolved, 1=MeshletID, 2=TriangleID, 3=InstanceID, 4=ResolvedLit
    uint Pad0;
};

static const uint VIS_MESHLET_STRIDE_BYTES  = 64u;
static const uint VIS_INSTANCE_STRIDE_BYTES = 160u;
static const uint VIS_VERTEX_STRIDE_BYTES   = 48u;

float4x4 LoadVisMatrix(ByteAddressBuffer buf, uint byteOffset)
{
    const float4 c0 = asfloat(buf.Load4(byteOffset + 0u));
    const float4 c1 = asfloat(buf.Load4(byteOffset + 16u));
    const float4 c2 = asfloat(buf.Load4(byteOffset + 32u));
    const float4 c3 = asfloat(buf.Load4(byteOffset + 48u));
    return transpose(float4x4(c0, c1, c2, c3));
}

MeshletDesc LoadVisMeshlet(ByteAddressBuffer geomBuf, uint meshletsBaseByte, uint globalMeshletIdx)
{
    const uint base = meshletsBaseByte + globalMeshletIdx * VIS_MESHLET_STRIDE_BYTES;
    MeshletDesc m;
    const uint4 h = geomBuf.Load4(base + 0u);
    m.VertexOffset = h.x;
    m.VertexCount = h.y;
    m.TriangleOffset = h.z;
    m.TriangleCount = h.w;
    const float4 b = asfloat(geomBuf.Load4(base + 16u));
    m.BoundsCenter = b.xyz;
    m.BoundsRadius = b.w;
    const float4 ca = asfloat(geomBuf.Load4(base + 32u));
    m.ConeApex = ca.xyz;
    m.ConeCutoff = ca.w;
    const uint4 cx = geomBuf.Load4(base + 48u);
    m.ConeAxis = asfloat(cx.xyz);
    m.PackedConeS8 = cx.w;
    return m;
}

GpuVisibilityInstance LoadVisInstance(ByteAddressBuffer instBuf, uint instanceIdx)
{
    const uint base = instanceIdx * VIS_INSTANCE_STRIDE_BYTES;
    GpuVisibilityInstance inst;
    inst.WorldMatrix = LoadVisMatrix(instBuf, base + 0u);
    inst.InvWorldMatrix = LoadVisMatrix(instBuf, base + 64u);
    const uint4 t0 = instBuf.Load4(base + 128u);
    const uint4 t1 = instBuf.Load4(base + 144u);
    inst.MaterialIndex = t0.x;
    inst.MeshletOffset = t0.y;
    inst.MeshletCount = t0.z;
    inst.Flags = t0.w;
    inst.VertexBaseOffset = t1.x;
    inst.MeshletVertexBaseOffset = t1.y;
    inst.MeshletTriangleBaseOffset = t1.z;
    inst.Pad0 = t1.w;
    return inst;
}

GpuVisibilityVertex LoadVisVertex(ByteAddressBuffer geomBuf, uint verticesBaseByte, uint globalVertexIdx)
{
    const uint base = verticesBaseByte + globalVertexIdx * VIS_VERTEX_STRIDE_BYTES;
    GpuVisibilityVertex v;
    v.PositionAndU = asfloat(geomBuf.Load4(base + 0u));
    v.NormalAndV = asfloat(geomBuf.Load4(base + 16u));
    v.Color = asfloat(geomBuf.Load4(base + 32u));
    return v;
}

uint LoadVisMeshletVertexIndex(ByteAddressBuffer geomBuf, uint meshletVertsBaseByte, uint index)
{
    return geomBuf.Load(meshletVertsBaseByte + index * 4u);
}

uint LoadVisMicroIndexByte(ByteAddressBuffer geomBuf, uint meshletTrisBaseByte, uint byteOffset)
{
    const uint totalByte = meshletTrisBaseByte + byteOffset;
    const uint alignedOffset = totalByte & ~3u;
    const uint shift = (totalByte & 3u) * 8u;
    return (geomBuf.Load(alignedOffset) >> shift) & 0xFFu;
}

float3 VisHashColor(uint id)
{
    uint h = id * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    const float r = float((h >> 0u) & 255u) / 255.0f;
    const float g = float((h >> 8u) & 255u) / 255.0f;
    const float b = float((h >> 16u) & 255u) / 255.0f;
    return saturate(0.22f + 0.72f * float3(r, g, b));
}

// -----------------------------------------------------------------------------
// Visibility ID Pack / Unpack (32-bit and 64-bit uint2)
// -----------------------------------------------------------------------------
uint PackVisibilityId(uint instanceId, uint meshletId, uint triangleId)
{
    return VIS_ID32_VALID_BIT |
        ((instanceId & VIS_ID32_INSTANCE_MASK) << VIS_ID32_INSTANCE_SHIFT) |
        ((meshletId & VIS_ID32_MESHLET_MASK) << VIS_ID32_MESHLET_SHIFT) |
        (triangleId & VIS_ID32_TRIANGLE_MASK);
}

bool UnpackVisibilityId(uint packed, out uint instanceId, out uint meshletId, out uint triangleId)
{
    if ((packed & VIS_ID32_VALID_BIT) == 0u)
    {
        instanceId = 0u;
        meshletId = 0u;
        triangleId = 0u;
        return false;
    }
    triangleId = packed & VIS_ID32_TRIANGLE_MASK;
    meshletId = (packed >> VIS_ID32_MESHLET_SHIFT) & VIS_ID32_MESHLET_MASK;
    instanceId = (packed >> VIS_ID32_INSTANCE_SHIFT) & VIS_ID32_INSTANCE_MASK;
    return true;
}

uint2 PackVisibilityId64(uint instanceId, uint meshletId, uint triangleId)
{
    const uint lo = VIS_ID64_VALID_BIT |
        ((meshletId & VIS_ID64_MESHLET_MASK) << VIS_ID64_MESHLET_SHIFT) |
        (triangleId & VIS_ID64_TRIANGLE_MASK);
    return uint2(lo, instanceId);
}

bool UnpackVisibilityId64(uint2 packed, out uint instanceId, out uint meshletId, out uint triangleId)
{
    if ((packed.x & VIS_ID64_VALID_BIT) == 0u)
    {
        instanceId = 0u;
        meshletId = 0u;
        triangleId = 0u;
        return false;
    }
    triangleId = packed.x & VIS_ID64_TRIANGLE_MASK;
    meshletId = (packed.x >> VIS_ID64_MESHLET_SHIFT) & VIS_ID64_MESHLET_MASK;
    instanceId = packed.y;
    return true;
}

// -----------------------------------------------------------------------------
// Shared Geometric Culling Helpers
// -----------------------------------------------------------------------------
float ComputeWorldMaxScale(float4x4 world)
{
    const float3 col0 = float3(world[0][0], world[1][0], world[2][0]);
    const float3 col1 = float3(world[0][1], world[1][1], world[2][1]);
    const float3 col2 = float3(world[0][2], world[1][2], world[2][2]);
    return max(length(col0), max(length(col1), length(col2)));
}

bool IsSphereOutsideFrustum(float3 center, float radius, float4 planes[6])
{
    [unroll]
    for (uint i = 0u; i < 6u; ++i)
    {
        if (dot(planes[i].xyz, center) + planes[i].w < -radius)
            return true;
    }
    return false;
}

bool IsMeshletConeBackfacing(MeshletDesc m, float4x4 invWorld, float3 worldCamPos, uint instanceFlags)
{
    if ((instanceFlags & VIS_INSTANCE_FLAG_TWO_SIDED) != 0u || m.ConeCutoff >= 1.0f)
        return false;

    const float3 localCam = mul(invWorld, float4(worldCamPos, 1.0f)).xyz;
    const float3 viewFromCam = m.ConeApex - localCam;
    const float distSq = dot(viewFromCam, viewFromCam);
    if (!(distSq > 1.0e-12f))
        return false;

    return dot(viewFromCam, m.ConeAxis) >= m.ConeCutoff * sqrt(distSq);
}

// Projects conservative world AABB enclosing sphere (center, radius) into screen UV [0..1] and Standard-Z minZ.
// Returns false if any corner touches/crosses the near plane or lies outside screen (conservative pass-through).
bool ProjectSphereToScreenRect(
    float3 center,
    float radius,
    float4x4 viewProj,
    out float2 outMinUV,
    out float2 outMaxUV,
    out float outMinZ)
{
    outMinUV = float2(1.0f, 1.0f);
    outMaxUV = float2(0.0f, 0.0f);
    outMinZ = 1.0f;

    if (radius <= 0.0f)
        return false;

    [unroll]
    for (uint c = 0u; c < 8u; ++c)
    {
        const float3 corner = center + float3(
            (c & 1u) != 0u ? radius : -radius,
            (c & 2u) != 0u ? radius : -radius,
            (c & 4u) != 0u ? radius : -radius);
        const float4 clip = mul(viewProj, float4(corner, 1.0f));
        if (clip.w <= 1.0e-4f)
            return false;

        const float invW = rcp(clip.w);
        const float3 ndc = clip.xyz * invW;
        const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        outMinUV = min(outMinUV, uv);
        outMaxUV = max(outMaxUV, uv);
        outMinZ = min(outMinZ, ndc.z);
    }

    if (outMinZ <= 0.0f || outMaxUV.x < 0.0f || outMinUV.x > 1.0f || outMaxUV.y < 0.0f || outMinUV.y > 1.0f)
        return false;

    outMinUV = saturate(outMinUV);
    outMaxUV = saturate(outMaxUV);
    return true;
}

#endif
