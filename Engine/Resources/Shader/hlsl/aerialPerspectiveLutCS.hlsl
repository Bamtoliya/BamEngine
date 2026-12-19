#define BAM_ATMOSPHERE_COMPUTE
#define BAM_AERIAL_BAKE
#include "atmosphereSkyRadiance.hlsli"
#include "aerialPerspective.hlsli"

cbuffer AerialParams : register(b0, space3)
{
    float3 CameraPosition;
    float Padding;
};
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> AerialOutput : register(u2, space3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= AERIAL_WIDTH || id.y >= AERIAL_HEIGHT)
        return;

    const float3 localPosition = AerialLocalPosition(CameraPosition);
    const float radius = length(localPosition);
    const float3 up = localPosition / radius;
    const float sunCosine = clamp(dot(AtmosphereSunDirection(), up), -1.0f, 1.0f);
    const float3 sunDir = float3(sqrt(saturate(1.0f - sunCosine * sunCosine)), sunCosine, 0.0f);
    const float2 uv = float2(id.xy) / float2(AERIAL_WIDTH - 1, AERIAL_HEIGHT - 1);
    const float azimuth = uv.x * AERIAL_PI;
    const float e = uv.y * 2.0f - 1.0f;
    const float elevation = e * abs(e) * (0.5f * AERIAL_PI);
    const float horizontal = cos(elevation);
    const float3 rayDir = float3(horizontal * cos(azimuth), sin(elevation), horizontal * sin(azimuth));
    // shortcut: evaluate clear air, add cloud shadows when the bake can represent world-position changes.
    const float3 rayOrigin = float3(0.0f, radius, 0.0f);
    float nearDistance, farDistance, groundDistance;
    RaySphereIntersect(rayOrigin, rayDir, ATMOS_RADIUS, nearDistance, farDistance);
    const bool hitsGround = GetPlanetGroundHitDistance(rayOrigin, rayDir, PLANET_RADIUS, groundDistance);
    const float limit = max(0.0f, hitsGround ? min(farDistance, groundDistance) : farDistance);

    float3 scattering = 0.0f;
    float rayleighDepth = 0.0f;
    float mieDepth = 0.0f;
    float previous = 0.0f;
    [loop]
    for (uint slice = 0; slice < AERIAL_SLICES; ++slice)
    {
        const float u = float(slice) / float(AERIAL_SLICES - 1);
        const float end = min(limit, AERIAL_MAX_DISTANCE * u * u);
        if (end > previous)
            scattering += AccumulateAtmosphere(rayOrigin, rayDir, sunDir, previous, end, 0.0f, 3, rayleighDepth, mieDepth);

        const uint y = id.y + slice * AERIAL_HEIGHT;
        AerialOutput[uint2(id.x, y)] = float4(scattering, 1.0f);
        AerialOutput[uint2(id.x + AERIAL_WIDTH, y)] = float4(SkyPathTransmittance(rayleighDepth, mieDepth), 1.0f);
        previous = end;
    }
}
