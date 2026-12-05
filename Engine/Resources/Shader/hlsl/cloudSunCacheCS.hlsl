#define BAM_ATMOSPHERE_COMPUTE
#include "common.hlsli"
#include "atmosphereSkyRadiance.hlsli"
#include "cloudSunCache.hlsli"

ConstantBuffer<CloudSunCacheData> SunCache : register(b0, space3);
RWTexture2D<float> CloudSunCacheOutput : register(u2, space3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= CLOUD_SUN_CACHE_WIDTH || id.y >= CLOUD_SUN_CACHE_HEIGHT) return;

    const float2 uv = (float2(id.xy) + 0.5f) / float2(CLOUD_SUN_CACHE_WIDTH, CLOUD_SUN_CACHE_HEIGHT) - 0.5f;
    const float3 depthAxis = SunCache.DepthAndLength.xyz;
    const float depthStep = SunCache.DepthAndLength.w / float(CLOUD_SUN_CACHE_SLICES - 1u);
    const float3 start = SunCache.CenterAndEnabled.xyz + float3(0.0f, PLANET_RADIUS, 0.0f) +
        SunCache.RightAndWidth.xyz * (uv.x * SunCache.RightAndWidth.w) +
        SunCache.UpAndHeight.xyz * (uv.y * SunCache.UpAndHeight.w) - depthAxis * (0.5f * SunCache.DepthAndLength.w);
    const float layerBottom = PLANET_RADIUS + sky.Cloud.LayerBottomAltitude;
    const float layerTop = layerBottom + sky.Cloud.LayerHeight;
    const float extinction = max(sky.Cloud.ExtinctionFactor, 0.0f) * 0.004f;
    const float3 wind = GetCloudWindOffset(sky.Cloud, commonData.Time);

    // Include distant occluders beyond the volume with one bounded trace per column.
    const float outside = ComputeCloudSunTransmittance(start, -depthAxis, PLANET_RADIUS, layerBottom, layerTop, extinction,
        sky.Cloud, wind, commonData.Time, sky.Cloud.SunTransmittanceMaxSteps, 0.0f, false,
        baseShapeTex, weatherMapTex, cloudSampler, 0.0f).x;
    float opticalDepth = -log(max(outside, exp(-16.0f)));
    CloudSunCacheOutput[id.xy] = opticalDepth;

    float entry, exit;
    const bool intersectsCloudLayer = IntersectSphere(start, depthAxis, layerTop, entry, exit);
    [loop]
    for (uint slice = 1u; slice < CLOUD_SUN_CACHE_SLICES; ++slice)
    {
        const float s0 = max(float(slice - 1u) * depthStep, entry);
        const float s1 = min(float(slice) * depthStep, exit);
        if (intersectsCloudLayer && s1 > s0 && opticalDepth < 16.0f)
        {
            const uint substeps = clamp(uint(ceil((s1 - s0) / 150.0f)), 1u, 4u);
            const float stepLength = (s1 - s0) / float(substeps);
            [loop]
            for (uint tap = 0; tap < substeps; ++tap)
            {
                const float t = s0 + (float(tap) + 0.5f) * stepLength;
                const float density = SampleCloudDensity(start + depthAxis * t, layerBottom, layerTop,
                    sky.Cloud, wind, commonData.Time, baseShapeTex, weatherMapTex, cloudSampler, 0.0f);
                opticalDepth += density * extinction * stepLength;
            }
            opticalDepth = min(opticalDepth, 16.0f);
        }
        CloudSunCacheOutput[uint2(id.x, id.y + slice * CLOUD_SUN_CACHE_HEIGHT)] = opticalDepth;
    }
}
