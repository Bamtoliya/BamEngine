#ifndef BAM_AERIAL_PERSPECTIVE_HLSLI
#define BAM_AERIAL_PERSPECTIVE_HLSLI

// The two halves of each distance slice store scattering and RGB transmittance.
static const uint AERIAL_WIDTH = 64;
static const uint AERIAL_HEIGHT = 33;
static const uint AERIAL_SLICES = 32;
static const float AERIAL_MAX_DISTANCE = 120000.0f;
static const float AERIAL_PI = 3.14159265359f;
static const float AERIAL_PLANET_RADIUS = 6360000.0f;

float3 AerialLocalPosition(float3 cameraPosition)
{
    return cameraPosition + float3(0.0f, AERIAL_PLANET_RADIUS, 0.0f);
}

struct AerialPerspectiveData
{
    float3 SunDirection; uint Enabled;
    float3 SunRadiance; float Padding;
};

#if (defined(_DX12_) || defined(__spirv__)) && !defined(BAM_AERIAL_BAKE)
Texture2D<float4> gAerialPerspective : register(t16, space3);

void SampleAerialSlice(float2 texel, uint slice, SamplerState lutSampler, out float3 scatter, out float3 transmission)
{
    const float2 size = float2(AERIAL_WIDTH * 2, AERIAL_HEIGHT * AERIAL_SLICES);
    const float2 offset = float2(0.5f, float(slice * AERIAL_HEIGHT) + 0.5f);
    scatter = gAerialPerspective.SampleLevel(lutSampler, (texel + offset) / size, 0).rgb;
    transmission = gAerialPerspective.SampleLevel(lutSampler, (texel + offset + float2(AERIAL_WIDTH, 0.0f)) / size, 0).rgb;
}
#endif

float3 ApplyAerialPerspectiveWithTransmission(float3 color, float3 worldPosition, float3 cameraPosition, AerialPerspectiveData aerial,
    SamplerState lutSampler, float3 compositedRefraction, float surfaceWeight, out float3 transmission)
{
    transmission = float3(1.0f, 1.0f, 1.0f);
#if (defined(_DX12_) || defined(__spirv__)) && !defined(BAM_AERIAL_BAKE)
    [branch]
    if (aerial.Enabled != 0u)
    {
        const float3 segment = worldPosition - cameraPosition;
        const float distance = length(segment);
        if (distance > 0.0f)
        {
            const float3 up = normalize(AerialLocalPosition(cameraPosition));
            const float3 ray = segment / distance;
            const float elevation = asin(clamp(dot(ray, up), -1.0f, 1.0f));
            const float3 horizontal = ray - up * dot(ray, up);
            const float3 sunHorizontal = aerial.SunDirection - up * dot(aerial.SunDirection, up);
            const float lengths = length(horizontal) * length(sunHorizontal);
            const float azimuth = lengths > 1e-6f
                ? acos(clamp(dot(horizontal, sunHorizontal) / lengths, -1.0f, 1.0f)) : 0.0f;
            const float signedElevation = elevation / (0.5f * AERIAL_PI);
            const float v = 0.5f + 0.5f * sign(signedElevation) * sqrt(abs(signedElevation));
            const float2 texel = float2(azimuth / AERIAL_PI, v) * float2(AERIAL_WIDTH - 1, AERIAL_HEIGHT - 1);
            const float depth = sqrt(saturate(distance / AERIAL_MAX_DISTANCE)) * float(AERIAL_SLICES - 1);
            const uint first = uint(depth);
            const uint second = min(first + 1u, AERIAL_SLICES - 1);
            float3 s0, s1, t0, t1;
            SampleAerialSlice(texel, first, lutSampler, s0, t0);
            SampleAerialSlice(texel, second, lutSampler, s1, t1);
            // Interpolate in meters so a zero-length segment approaches the clear slice linearly.
            const float span = float(second * second - first * first);
            const float weight = saturate((depth * depth - float(first * first)) / max(span, 1.0f));
            const float3 scatter = lerp(s0, s1, weight) * aerial.SunRadiance;
            transmission = lerp(t0, t1, weight);
            return compositedRefraction + (color - compositedRefraction) * transmission + scatter * surfaceWeight;
        }
    }
#endif
    return color;
}

float3 ApplyAerialPerspective(float3 color, float3 worldPosition, float3 cameraPosition, AerialPerspectiveData aerial,
    SamplerState lutSampler, float3 compositedRefraction, float surfaceWeight)
{
    float3 transmission;
    return ApplyAerialPerspectiveWithTransmission(color, worldPosition, cameraPosition, aerial,
        lutSampler, compositedRefraction, surfaceWeight, transmission);
}
#endif
