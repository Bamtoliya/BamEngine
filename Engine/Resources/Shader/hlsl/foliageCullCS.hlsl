#include "gpuDriven.hlsli"

struct FoliageCullConstants
{
    float4 Planes[6];
    float4 CameraPosition;
    float4 Transition;
    float4 RangePicking;
    float4 Shape[3];
    float4 Mode;
    uint4 IndexCountsAndLods;
    uint4 Control; // x: source count, y: initialize counters, z/w: picking base/count
    float4 Density; // x: density falloff distance (0 disables), y: minimum kept fraction
    float4x4 PrevViewProj;
    float4 HiZParams; // x: dstW, y: dstH, z: enabled (>0.5), w: depthBias
};
ConstantBuffer<FoliageCullConstants> foliage : register(b0, space3);
Texture2D<float> g_HiZ : register(t0, space3);

bool IsOccludedByHiZ(float3 center, float radius)
{
    if (foliage.HiZParams.z < 0.5f || radius <= 0.0f)
        return false;

    const float3 offsets[6] = {
        float3(radius, 0.0f, 0.0f), float3(-radius, 0.0f, 0.0f),
        float3(0.0f, radius, 0.0f), float3(0.0f, -radius, 0.0f),
        float3(0.0f, 0.0f, radius), float3(0.0f, 0.0f, -radius)
    };

    float2 minUV = float2(1.0f, 1.0f);
    float2 maxUV = float2(0.0f, 0.0f);
    float minZ = 1.0f;

    [unroll]
    for (uint i = 0u; i < 6u; ++i)
    {
        const float4 clip = mul(foliage.PrevViewProj, float4(center + offsets[i], 1.0f));
        if (clip.w <= 0.05f)
            return false; // 카메라 뒤 또는 근평면 교차 시 보수적으로 통과
        const float invW = rcp(clip.w);
        const float3 ndc = clip.xyz * invW;
        const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        minUV = min(minUV, uv);
        maxUV = max(maxUV, uv);
        minZ = min(minZ, ndc.z);
    }

    if (minZ <= 0.0f || maxUV.x < 0.0f || minUV.x > 1.0f || maxUV.y < 0.0f || minUV.y > 1.0f)
        return false;

    const float2 hizSize = foliage.HiZParams.xy;
    const int2 maxCoord = int2(hizSize) - int2(1, 1);
    const int2 pMin = clamp(int2(floor(saturate(minUV) * hizSize)), int2(0, 0), maxCoord);
    const int2 pMax = clamp(int2(floor(saturate(maxUV) * hizSize)), int2(0, 0), maxCoord);

    // 화면에서 4x4 Hi-Z 텍셀(32x32 픽셀)보다 큰 근거리 객체는 보수적으로 통과한다.
    if ((pMax.x - pMin.x) > 3 || (pMax.y - pMin.y) > 3)
        return false;

    float maxDepth = 0.0f;
    for (int y = pMin.y; y <= pMax.y; ++y)
    {
        for (int x = pMin.x; x <= pMax.x; ++x)
            maxDepth = max(maxDepth, g_HiZ.Load(int3(x, y, 0)));
    }
    return minZ > (maxDepth + foliage.HiZParams.w);
}

// Same rule as ThinFoliageByDistance in FoliageRenderData.h. Returns false when the instance is thinned out.
bool ThinFoliage(float3 center, float distance, out float scale, out float fade)
{
    scale = 1.0f;
    fade = 0.0f;
    const float falloff = foliage.Density.x;
    if (!(falloff > 0.0f) || !(distance > falloff))
        return true;
    const float keep = max(falloff / distance, foliage.Density.y);
    uint h = asuint(center.x) * 0x9E3779B1u ^ asuint(center.z) * 0x85EBCA77u;
    h ^= h >> 16u; h *= 0x7FEB352Du; h ^= h >> 15u; h *= 0x846CA68Bu; h ^= h >> 16u;
    const float random = (float)(h >> 8u) * (1.0f / 16777216.0f);
    if (random >= keep)
        return false;
    scale = 1.0f / sqrt(keep);
    fade = saturate(5.0f * random / keep - 4.0f);
    return true;
}

void EmitFoliage(uint lod, float fade, uint base, float scale)
{
    InstanceRaw instance;
    [unroll]
    for (uint i = 0u; i < 6u; ++i)
        instance.v[i] = g_Candidates.Load4(base + i * 16u);
    // Columns 0-2 are the local axes and column 3 the origin. Scale about the instance root (sphere center),
    // not the part origin, so every part of a model instance stays attached. Same as AppendFoliageCpuDraws.
    if (scale != 1.0f)
    {
        [unroll]
        for (uint axis = 0u; axis < 3u; ++axis)
            instance.v[axis] = asuint(asfloat(instance.v[axis]) * scale);
        const float3 root = asfloat(g_Candidates.Load3(base + 96u));
        instance.v[3].xyz = asuint(root + (asfloat(instance.v[3].xyz) - root) * scale);
    }
    const float instanceIndex = asfloat(instance.v[4].x);
    const bool validPickingIndex = foliage.Control.z != 0u && instanceIndex >= 0.0f &&
        instanceIndex < (float)foliage.Control.w && floor(instanceIndex) == instanceIndex;
    const float pickingId = validPickingIndex ? (float)(foliage.Control.z + (uint)instanceIndex) : foliage.RangePicking.z;
    instance.v[4].x = asuint(pickingId);
    instance.v[4].z = asuint(fade);
    if (foliage.Mode[lod] < 0.0f)
    {
        instance.v[4].w = asuint(foliage.Mode[lod]);
        const uint mode = (uint)-foliage.Mode[lod];
        instance.v[5] = (mode & 8u) != 0u ? uint4(g_Candidates.Load3(base + 96u), asuint(0.0f)) : asuint(foliage.Shape[lod]);
    }
    else if (foliage.Shape[lod].y > 0.0f)
        instance.v[5] = asuint(foliage.Shape[lod]); // 모델 잔디: 부품 높이 정규화(최소 Y, 1/높이)


    uint index;
    InterlockedAdd(g_Args[lod * GPU_DRIVEN_ARGUMENT_UINTS + 1u], 1u, index);
    g_Visible[lod * foliage.Control.x + index] = instance;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint lodCount = foliage.IndexCountsAndLods.w;
    if (foliage.Control.y != 0u)
    {
        if (id.x >= lodCount) return;
        const uint arg = id.x * GPU_DRIVEN_ARGUMENT_UINTS;
        g_Args[arg] = foliage.IndexCountsAndLods[id.x];
        g_Args[arg + 1u] = 0u;
        g_Args[arg + 2u] = 0u;
        g_Args[arg + 3u] = 0u;
        g_Args[arg + 4u] = 0u;
        return;
    }

    if (id.x >= foliage.Control.x) return;
    const uint base = id.x * 112u;
    const float4 sphere = asfloat(g_Candidates.Load4(base + 96u));
    const float3 delta = sphere.xyz - foliage.CameraPosition.xyz;
    const float distanceSq = dot(delta, delta);
    if (foliage.RangePicking.w > 0.0f && distanceSq < foliage.RangePicking.w * foliage.RangePicking.w)
        return;
    if (foliage.RangePicking.x > 0.0f && distanceSq > foliage.RangePicking.x * foliage.RangePicking.x)
        return;
    const float distance = sqrt(distanceSq);
    float scale, thinFade;
    if (!ThinFoliage(sphere.xyz, distance, scale, thinFade))
        return;
    if (sphere.w >= 0.0f)
    {
        [unroll]
        for (uint plane = 0u; plane < 6u; ++plane)
            if (dot(foliage.Planes[plane].xyz, sphere.xyz) + foliage.Planes[plane].w < -sphere.w * scale)
                return;
        if (IsOccludedByHiZ(sphere.xyz, sphere.w * scale))
            return;
    }

    const float fadeInEnd = foliage.CameraPosition.w;
    if (fadeInEnd > 0.0f)
    {
        const float fadeInStart = foliage.RangePicking.w;
        const float width = fadeInEnd - fadeInStart;
        if (width > 0.0f && distance < fadeInEnd)
        {
            EmitFoliage(0u, (distance - fadeInStart) / width - 1.0f, base, scale);
            return;
        }
        if (width == 0.0f && distance == fadeInStart)
        {
            EmitFoliage(0u, -1.0f, base, scale);
            return;
        }
    }
    uint lod = 0u;
    for (; lod + 1u < lodCount; ++lod)
    {
        const float start = foliage.Transition[lod * 2u];
        const float end = foliage.Transition[lod * 2u + 1u];
        if (distance < start) break;
        if (distance >= end) continue;

        const float fraction = (distance - start) / (end - start);
        EmitFoliage(lod, fraction, base, scale);
        EmitFoliage(lod + 1u, fraction - 1.0f, base, scale);
        return;
    }
    const float width = foliage.RangePicking.x - foliage.RangePicking.y;
    const float fade = width > 0.0f ? saturate((distance - foliage.RangePicking.y) / width) : 0.0f;
    EmitFoliage(lod, max(fade, thinFade), base, scale);
}
