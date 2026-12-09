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
};
ConstantBuffer<FoliageCullConstants> foliage : register(b0, space3);

void EmitFoliage(uint lod, float fade, uint base)
{
    InstanceRaw instance;
    [unroll]
    for (uint i = 0u; i < 6u; ++i)
        instance.v[i] = g_Candidates.Load4(base + i * 16u);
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
    if (sphere.w >= 0.0f)
    {
        [unroll]
        for (uint plane = 0u; plane < 6u; ++plane)
            if (dot(foliage.Planes[plane].xyz, sphere.xyz) + foliage.Planes[plane].w < -sphere.w)
                return;
    }

    const float distance = sqrt(distanceSq);
    const float fadeInEnd = foliage.CameraPosition.w;
    if (fadeInEnd > 0.0f)
    {
        const float fadeInStart = foliage.RangePicking.w;
        const float width = fadeInEnd - fadeInStart;
        if (width > 0.0f && distance < fadeInEnd)
        {
            EmitFoliage(0u, (distance - fadeInStart) / width - 1.0f, base);
            return;
        }
        if (width == 0.0f && distance == fadeInStart)
        {
            EmitFoliage(0u, -1.0f, base);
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
        EmitFoliage(lod, fraction, base);
        EmitFoliage(lod + 1u, fraction - 1.0f, base);
        return;
    }
    const float width = foliage.RangePicking.x - foliage.RangePicking.y;
    const float fade = width > 0.0f ? saturate((distance - foliage.RangePicking.y) / width) : 0.0f;
    EmitFoliage(lod, fade, base);
}
