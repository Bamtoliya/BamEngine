#define BAM_ATMOSPHERE_COMPUTE
#include "common.hlsli"
#include "cloudSunCache.hlsli"

cbuffer CloudTraceParams : register(b0, space3)
{
    float4x4 PrevViewProjection;
    float3 PrevCameraPosition;
    uint HistoryValid;
    float3 WindDelta;
    float Padding;
    float2 InverseViewportSize;
    float TraceDivisor;
    uint WriteHistory;
    CloudSunCacheData SunCache;
};
Texture2D<float> CloudSunCache : register(t23, space3);
#define BAM_CLOUD_SUN_CACHE_LOOKUP
#include "atmosphereSkyRadiance.hlsli"

Texture2D<float4> PrevCloudRadiance : register(t20, space3);
Texture2D<float> PrevCloudDistance : register(t21, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> CloudTraceOutput : register(u2, space3);
RWTexture2D<float> CloudDistanceOutput : register(u3, space3);

float4 ResolveCloudHistory(float4 current, float3 previousPosition, uint2 size)
{
    const float4 clip = mul(PrevViewProjection, float4(previousPosition, 1.0f));
    if (clip.w <= 0.0f) return current;
    const float2 uv = clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
    if (any(uv < 0.0f) || any(uv > 1.0f)) return current;

    const float2 texel = uv / (InverseViewportSize * TraceDivisor) - 0.5f;
    const int2 base = int2(floor(texel));
    const float2 f = frac(texel);
    const float expectedDistance = length(previousPosition - PrevCameraPosition);
    const float distanceTolerance = clamp(expectedDistance * 0.04f, 30.0f, 400.0f);
    float4 history = 0.0f;
    float weight = 0.0f;
    // Reject each tap before filtering, so another cloud layer cannot leak across a silhouette.
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const int2 offset = int2(i & 1, i >> 1);
        const int2 coord = clamp(base + offset, int2(0, 0), int2(size) - 1);
        const float oldDistance = PrevCloudDistance.Load(int3(coord, 0));
        if (oldDistance <= 0.0f || abs(oldDistance - expectedDistance) > distanceTolerance) continue;
        const float4 old = PrevCloudRadiance.Load(int3(coord, 0));
        const float alphaAgreement = 1.0f - smoothstep(0.05f, 0.25f, abs(old.a - current.a));
        const float2 tapWeight = lerp(1.0f - f, f, float2(offset));
        const float w = tapWeight.x * tapWeight.y * alphaAgreement;
        history += old * w;
        weight += w;
    }
    if (weight <= 0.0001f) return current;
    history /= weight;
    // Limit old radiance after lighting or morphology changes using the fresh sample's range.
    const float3 radius = max(current.rgb * 0.75f, 0.025f * current.a);
    history.rgb = clamp(history.rgb, max(current.rgb - radius, 0.0f), current.rgb + radius);
    return lerp(current, history, saturate(weight) * 0.8f);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    CloudTraceOutput.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;

    const float2 pixel = (float2(id.xy) + 0.5f) * TraceDivisor;
    const float2 ndc = pixel * InverseViewportSize * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    const float4 view = mul(commonData.InvProjection, float4(ndc, 0.5f, 1.0f));
    const float3 rayDir = normalize(mul((float3x3)commonData.InvView, view.xyz));
    const float3 rayOrigin = commonData.CameraPos + float3(0.0f, PLANET_RADIUS, 0.0f);
    float tPlanet;
    const bool hitPlanet = GetPlanetGroundHitDistance(rayOrigin, rayDir, PLANET_RADIUS, tPlanet);
    const float3 sunColor = length(sky.SunColor) > 0.001f ? sky.SunColor : float3(1.0f, 0.95f, 0.85f);
    const float sunIntensity = sky.SunIntensity > 0.001f ? sky.SunIntensity : 2.5f;
    const float skyIntensity = sky.SkyIntensity > 0.001f ? sky.SkyIntensity : 1.0f;

    // shortcut: trace the viewport until measurements justify a conservative opaque-coverage mask.
    float cloudDistance;
    const float4 cloud = EvaluateAtmosphereClouds(rayOrigin, rayDir, AtmosphereSunDirection(), sunColor,
        sunIntensity, skyIntensity, commonData.Time, pixel, hitPlanet, tPlanet, CLOUD_DEBUG_SHADED,
        WriteHistory != 0u, cloudDistance);
    const float4 current = float4(cloud.rgb * cloud.a, cloud.a);
    float4 resolved = current;
    [branch]
    if (WriteHistory != 0u)
    {
        CloudDistanceOutput[id.xy] = current.a > 0.01f ? cloudDistance : 0.0f;
        [branch]
        if (HistoryValid != 0u && cloudDistance > 0.0f && current.a > 0.01f)
        {
            const float3 previousPosition = commonData.CameraPos + rayDir * cloudDistance - WindDelta;
            resolved = ResolveCloudHistory(current, previousPosition, uint2(width, height));
        }
    }
    CloudTraceOutput[id.xy] = resolved;
}
