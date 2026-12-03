#include "common.hlsli"

struct AtmosphereParams
{
    float4 FogSettings;
    float4 FogColorAndScattering;
    float4 LightDirectionAndIntensity;
    float4 LightColor; // RGB: directional light color, W: translucent depth available.
    float4 Flare;
    float4 FlareColorAndRadius;
    float4x4 ShadowMatrices[3];
    float4 ShadowSplitsAndBias;
    float4 LocalFogCenterAndRadius;
    float4 LocalFogColorAndDensity;
    float4 LocalFogFalloff;
};

struct PSInput
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

Texture2D<float4> gScene : register(t0, space3);
Texture2D<float4> gPosition : register(t1, space3);
Texture2D<float4> gDiffuse : register(t2, space3);
Texture2D<float> gShadow : register(t3, space3);
Texture2D<float> gTranslucentDepth : register(t4, space3);
SamplerState gPointClamp : register(s0, space3);
ConstantBuffer<AtmosphereParams> gAtmosphere : register(b0, space3);

float SampleCascade(float3 worldPosition, uint cascade)
{
    float4 clip = mul(gAtmosphere.ShadowMatrices[cascade], float4(worldPosition, 1.0f));
    float3 projection = clip.xyz / max(clip.w, 0.0001f);
    if (any(abs(projection.xy) > 1.0f) || projection.z < 0.0f || projection.z > 1.0f)
        return 1.0f;

    float2 offset = float2(cascade % 2u, cascade / 2u) * 0.5f;
    float2 uv = projection.xy * float2(0.25f, -0.25f) + 0.25f + offset;
    uint width, height;
    gShadow.GetDimensions(width, height);
    float2 inset = 0.5f / float2(width, height);
    float depth = gShadow.SampleLevel(gPointClamp, clamp(uv, offset + inset, offset + 0.5f - inset), 0);
    return projection.z - max(gAtmosphere.ShadowSplitsAndBias.w, 0.0001f) <= depth ? 1.0f : 0.0f;
}

float LightVisibility(float3 worldPosition)
{
    float3 splits = gAtmosphere.ShadowSplitsAndBias.xyz;
    float viewDepth = mul(commonData.View, float4(worldPosition, 1.0f)).z;
    if (viewDepth <= 0.0f || viewDepth >= splits.z)
        return 1.0f;

    uint cascade = viewDepth > splits.y ? 2u : (viewDepth > splits.x ? 1u : 0u);
    float visibility = SampleCascade(worldPosition, cascade);
    float blend = smoothstep(splits[cascade] * 0.85f, splits[cascade], viewDepth);
    if (blend > 0.0f)
        visibility = lerp(visibility, cascade < 2u ? SampleCascade(worldPosition, cascade + 1u) : 1.0f, blend);
    return visibility;
}

bool ClipLocalFog(float3 start, float3 direction, float limit, out float2 interval)
{
    interval = 0.0f;
    float radius = gAtmosphere.LocalFogCenterAndRadius.w;
    if (radius <= 0.0f)
        return false;

    float3 fromCenter = start - gAtmosphere.LocalFogCenterAndRadius.xyz;
    float alongRay = dot(fromCenter, direction);
    float3 closestOffset = fromCenter - direction * alongRay;
    float halfChordSquared = radius * radius - dot(closestOffset, closestOffset);
    if (halfChordSquared <= 0.0f)
        return false;

    float halfChord = sqrt(halfChordSquared);
    interval = clamp(float2(-alongRay - halfChord, -alongRay + halfChord), 0.0f, limit);
    return interval.y > interval.x;
}

void IntegrateFogRange(float3 start, float3 direction, float2 interval, uint stepCount, bool hasLocalFog,
    float3 globalAmbient, float3 sun, inout float3 scattering, inout float transmittance)
{
    if (interval.y <= interval.x || (!hasLocalFog && gAtmosphere.FogSettings.x <= 0.0f))
        return;

    float previous = interval.x;
    [loop]
    for (uint i = 0; i < stepCount && transmittance >= 0.005f; ++i)
    {
        float t = float(i + 1u) / float(stepCount);
        float end = lerp(interval.x, interval.y, hasLocalFog ? t : t * t);
        float3 samplePosition = start + direction * ((previous + end) * 0.5f);
        float height = (gAtmosphere.FogSettings.y - samplePosition.y) * gAtmosphere.FogSettings.z;
        float density = min(gAtmosphere.FogSettings.x * exp(clamp(height, -16.0f, 8.0f)), 2.0f);
        float3 ambient = globalAmbient;

        if (hasLocalFog)
        {
            float radius = gAtmosphere.LocalFogCenterAndRadius.w;
            float fraction = distance(samplePosition, gAtmosphere.LocalFogCenterAndRadius.xyz) / radius;
            float edgeWeight = 1.0f - smoothstep(1.0f - gAtmosphere.LocalFogFalloff.x, 1.0f, fraction);
            float localDensity = edgeWeight * gAtmosphere.LocalFogColorAndDensity.w;
            float totalDensity = density + localDensity;
            float3 localAmbient = gAtmosphere.LocalFogColorAndDensity.rgb * 0.58f;
            ambient = (density * globalAmbient + localDensity * localAmbient) / max(totalDensity, 0.00001f);
            density = totalDensity;
        }

        float segmentT = exp(-density * (end - previous));
        float visibility = 1.0f;
        if (any(sun > 0.0f) && gAtmosphere.ShadowSplitsAndBias.z > 0.0f)
            visibility = LightVisibility(samplePosition);
        scattering += transmittance * (1.0f - segmentT) * (ambient + sun * visibility);
        transmittance *= segmentT;
        previous = end;
    }
}

float3 ResolveVolume(float3 sceneColor, float2 uv, bool hasSurface, float3 surface)
{
    float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    float4 nearPoint = mul(commonData.InvViewProjection, float4(ndc, 0.0f, 1.0f));
    float4 midPoint = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    float3 start = nearPoint.xyz / nearPoint.w;
    float3 direction = normalize(midPoint.xyz / midPoint.w - start);
    float distanceLimit = gAtmosphere.FogSettings.w;
    if (hasSurface)
        distanceLimit = clamp(dot(surface - start, direction), 0.0f, distanceLimit);

    if (gAtmosphere.LightColor.w > 0.5f)
    {
        float depth = gTranslucentDepth.SampleLevel(gPointClamp, uv, 0);
        float startZ = mul(commonData.View, float4(start, 1.0f)).z;
        float directionZ = mul(commonData.View, float4(direction, 0.0f)).z;
        // shortcut: the nearest mesh depth also limits fog behind it; use per-layer fog for accurate transmission.
        if (depth > 0.0f && directionZ > 0.0001f)
            distanceLimit = min(distanceLimit, max((depth - startZ) / directionZ, 0.0f));
    }

    const float g = 0.62f;
    float cosine = dot(direction, gAtmosphere.LightDirectionAndIntensity.xyz);
    float phase = (1.0f - g * g) / pow(max(1.0f + g * g - 2.0f * g * cosine, 0.05f), 1.5f);
    float strength = gAtmosphere.LightDirectionAndIntensity.w * gAtmosphere.FogColorAndScattering.w;
    float3 sun = gAtmosphere.LightColor.rgb * (phase * strength);
    float3 ambient = gAtmosphere.FogColorAndScattering.rgb * 0.58f;
    float3 scattering = 0.0f;
    float transmittance = 1.0f;
    float2 localInterval;
    if (ClipLocalFog(start, direction, distanceLimit, localInterval))
    {
        IntegrateFogRange(start, direction, float2(0.0f, localInterval.x), 8u, false, ambient, sun, scattering, transmittance);
        IntegrateFogRange(start, direction, localInterval, 8u, true, ambient, sun, scattering, transmittance);
        IntegrateFogRange(start, direction, float2(localInterval.y, distanceLimit), 8u, false, ambient, sun, scattering, transmittance);
    }
    else
        IntegrateFogRange(start, direction, float2(0.0f, distanceLimit), 16u, false, ambient, sun, scattering, transmittance);
    return sceneColor * transmittance + scattering;
}

float SunVisibility(float2 uv, float radius, float aspect)
{
    static const float2 offsets[5] = {
        float2(0, 0), float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1)
    };
    float visibility = 0.0f;
    [unroll]
    for (uint i = 0; i < 5u; ++i)
    {
        float2 sampleUV = uv + offsets[i] * radius * 0.48f / float2(aspect, 1);
        float3 color = gScene.SampleLevel(gPointClamp, sampleUV, 0).rgb;
        float sky = 1.0f - step(0.01f, gDiffuse.SampleLevel(gPointClamp, sampleUV, 0).a);
        visibility += sky * smoothstep(0.48f, 0.91f, max(color.r, max(color.g, color.b)));
    }
    return visibility * 0.2f;
}

float3 ResolveFlare(float2 uv)
{
    float2 sun = gAtmosphere.Flare.xy;
    float2 aspect = float2(gAtmosphere.Flare.w, 1.0f);
    float sunRadius = gAtmosphere.FlareColorAndRadius.w;
    float visibility = SunVisibility(sun, sunRadius, aspect.x);
    float2 axis = float2(0.5f, 0.5f) - sun;
    float glow = exp(-length((uv - sun) * aspect) / (sunRadius + 0.016f));
    float ghost1 = 1.0f - smoothstep(0.016f, 0.048f, length((uv - (sun + axis * 1.29f)) * aspect));
    float ghost2 = 1.0f - smoothstep(0.007f, 0.027f, length((uv - (sun + axis * 1.7f)) * aspect));
    float halo = exp(-abs(length((uv - (sun + axis * 2.0f)) * aspect) - 0.10f) * 72.0f);
    return (glow * gAtmosphere.FlareColorAndRadius.rgb + ghost1 * float3(0.28f, 0.53f, 0.45f) +
        ghost2 * float3(0.6f, 0.3f, 0.14f) + halo * float3(0.30f, 0.19f, 0.12f)) *
        (gAtmosphere.Flare.z * visibility);
}

float4 main(PSInput input) : SV_TARGET
{
    float4 source = gScene.SampleLevel(gPointClamp, input.TexCoord, 0);
    if (gAtmosphere.FogSettings.x > 0.0f || gAtmosphere.LocalFogCenterAndRadius.w > 0.0f)
    {
        bool hasSurface = gDiffuse.SampleLevel(gPointClamp, input.TexCoord, 0).a >= 0.01f;
        float3 surface = gPosition.SampleLevel(gPointClamp, input.TexCoord, 0).xyz;
        source.rgb = ResolveVolume(source.rgb, input.TexCoord, hasSurface, surface);
    }
    if (gAtmosphere.Flare.z > 0.0f)
        source.rgb += ResolveFlare(input.TexCoord);
    return source;
}
