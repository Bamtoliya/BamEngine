#define BAM_ATMOSPHERE_COMPUTE
#define BAM_SKY_VIEW_BAKE
#include "atmosphereSkyRadiance.hlsli"

cbuffer SkyViewParams : register(b0, space3)
{
    float3 CameraPosition;
    float Padding;
};
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> SkyViewOutput : register(u2, space3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    SkyViewOutput.GetDimensions(width, height);
    if (id.x >= width || id.y >= height)
        return;

    const float3 localPosition = CameraPosition + float3(0.0f, PLANET_RADIUS, 0.0f);
    const float radius = length(localPosition);
    const float3 up = localPosition / radius;
    const float sunCosine = clamp(dot(AtmosphereSunDirection(), up), -1.0f, 1.0f);
    const float3 sunDir = float3(sqrt(saturate(1.0f - sunCosine * sunCosine)), sunCosine, 0.0f);
    const float2 uv = float2(id.xy) / (float2(width, height) - 1.0f);
    const float azimuth = uv.x * PI;
    const float horizon = SkyViewHorizonAngle(radius);
    const float elevation = lerp(horizon, 0.5f * PI, uv.y * uv.y);
    const float horizontal = cos(elevation);
    const float3 rayDir = float3(horizontal * cos(azimuth), sin(elevation), horizontal * sin(azimuth));
    const float3 rayOrigin = float3(0.0f, radius, 0.0f);

    float nearDistance, farDistance;
    RaySphereIntersect(rayOrigin, rayDir, ATMOS_RADIUS, nearDistance, farDistance);
    float rayleighDepth, mieDepth;
    const float3 scattering = IntegrateAtmosphere(rayOrigin, rayDir, sunDir, 0.0f, farDistance, 0.0f, rayleighDepth, mieDepth);
    SkyViewOutput[id.xy] = float4(scattering, 1.0f);
}
