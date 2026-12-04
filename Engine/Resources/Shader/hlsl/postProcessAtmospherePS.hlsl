#include "common.hlsli"

static const uint MAX_LOCAL_FOG_VOLUMES = 8u;

struct LocalFogData
{
    float4 CenterAndRadius;
    float4 ColorAndDensity;
    float4 Falloff;
};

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
    uint LocalFogCount;
    uint UnderwaterEnabled;
    uint2 LocalFogPadding;
    LocalFogData LocalFogVolumes[MAX_LOCAL_FOG_VOLUMES];
    float4 WaterMinimumAndImmersion;
    float4 WaterMaximumAndDensity;
    float4 WaterScatterColor;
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

bool ClipLocalFog(float3 start, float3 direction, float limit, float4 centerAndRadius, out float2 interval)
{
    interval = 0.0f;
    float radius = centerAndRadius.w;
    float3 fromCenter = start - centerAndRadius.xyz;
    float alongRay = dot(fromCenter, direction);
    float3 closestOffset = fromCenter - direction * alongRay;
    float halfChordSquared = radius * radius - dot(closestOffset, closestOffset);
    if (halfChordSquared <= 0.0f)
        return false;

    float halfChord = sqrt(halfChordSquared);
    interval = clamp(float2(-alongRay - halfChord, -alongRay + halfChord), 0.0f, limit);
    return interval.y > interval.x;
}

void IntegrateFogRange(float3 start, float3 direction, float2 interval, uint stepCount, uint localMask,
    float3 globalAmbient, float3 sun, inout float3 scattering, inout float transmittance)
{
    const bool hasLocalFog = localMask != 0u;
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
        float3 weightedAmbient = density * globalAmbient;
        uint remainingVolumes = localMask;
        [loop]
        while (remainingVolumes != 0u)
        {
            const uint index = firstbitlow(remainingVolumes);
            remainingVolumes &= remainingVolumes - 1u;
            const LocalFogData fog = gAtmosphere.LocalFogVolumes[index];
            const float fraction = distance(samplePosition, fog.CenterAndRadius.xyz) / fog.CenterAndRadius.w;
            const float edgeWeight = 1.0f - smoothstep(1.0f - fog.Falloff.x, 1.0f, fraction);
            const float localDensity = edgeWeight * fog.ColorAndDensity.w;
            weightedAmbient += localDensity * fog.ColorAndDensity.rgb * 0.58f;
            density += localDensity;
        }
        const float3 ambient = hasLocalFog ? weightedAmbient / max(density, 0.00001f) : globalAmbient;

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
    float2 intervals[MAX_LOCAL_FOG_VOLUMES];
    uint hitMask = 0u;
    [loop]
    for (uint index = 0u; index < gAtmosphere.LocalFogCount; ++index)
    {
        const float4 sphere = gAtmosphere.LocalFogVolumes[index].CenterAndRadius;
        if (ClipLocalFog(start, direction, distanceLimit, sphere, intervals[index]))
            hitMask |= 1u << index;
    }
    if (hitMask == 0u)
    {
        IntegrateFogRange(start, direction, float2(0.0f, distanceLimit), 16u, 0u, ambient, sun, scattering, transmittance);
        return sceneColor * transmittance + scattering;
    }

    const uint hitCount = countbits(hitMask);
    const uint globalSteps = 16u / (hitCount + 1u);
    const uint localSteps = min(8u, 32u / (2u * hitCount - 1u));
    float intervalStart = 0.0f;
    [loop]
    for (uint segment = 0u; segment <= 2u * hitCount && intervalStart < distanceLimit && transmittance >= 0.005f; ++segment)
    {
        float intervalEnd = distanceLimit;
        uint activeMask = 0u;
        uint remainingHits = hitMask;
        [loop]
        while (remainingHits != 0u)
        {
            const uint index = firstbitlow(remainingHits);
            remainingHits &= remainingHits - 1u;
            const float2 range = intervals[index];
            if (intervalStart < range.x)
                intervalEnd = min(intervalEnd, range.x);
            else if (intervalStart < range.y)
            {
                intervalEnd = min(intervalEnd, range.y);
                activeMask |= 1u << index;
            }
        }
        IntegrateFogRange(start, direction, float2(intervalStart, intervalEnd),
            activeMask != 0u ? localSteps : globalSteps, activeMask, ambient, sun, scattering, transmittance);
        intervalStart = intervalEnd;
    }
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

float WaterExitDistance(float origin, float direction, float minimum, float maximum)
{
    if (abs(direction) < 1e-5f)
        return 1e6f;
    return ((direction > 0.0f ? maximum : minimum) - origin) / direction;
}

float3 ResolveUnderwater(float3 sceneColor, float2 uv, bool hasSurface, float3 surface)
{
    const float2 ndc = uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f);
    const float4 target = mul(commonData.InvViewProjection, float4(ndc, 0.5f, 1.0f));
    const float3 origin = commonData.CameraPos;
    const float3 ray = normalize(target.xyz / target.w - origin);
    const float3 lower = gAtmosphere.WaterMinimumAndImmersion.xyz;
    const float3 upper = gAtmosphere.WaterMaximumAndDensity.xyz;
    const float x = WaterExitDistance(origin.x, ray.x, lower.x, upper.x);
    const float y = WaterExitDistance(origin.y, ray.y, lower.y, upper.y);
    const float z = WaterExitDistance(origin.z, ray.z, lower.z, upper.z);
    float distance = min(min(x, y), z);
    if (hasSurface)
        distance = min(distance, dot(surface - origin, ray));
    if (gAtmosphere.LightColor.w > 0.5f)
    {
        const float translucentDepth = gTranslucentDepth.SampleLevel(gPointClamp, uv, 0);
        const float viewRayZ = mul((float3x3)commonData.View, ray).z;
        if (translucentDepth > 0.0f && viewRayZ > 0.0001f)
            distance = min(distance, translucentDepth / viewRayZ);
    }

    const float path = max(distance, 0.0f) * gAtmosphere.WaterMaximumAndDensity.w;
    const float3 transmission = exp(-path * float3(1.9f, 0.85f, 0.55f));
    const float3 submerged = sceneColor * transmission + gAtmosphere.WaterScatterColor.rgb * (1.0f - transmission);
    return lerp(sceneColor, submerged, gAtmosphere.WaterMinimumAndImmersion.w);
}

float4 main(PSInput input) : SV_TARGET
{
    float4 source = gScene.SampleLevel(gPointClamp, input.TexCoord, 0);
    const bool fog = gAtmosphere.FogSettings.x > 0.0f || gAtmosphere.LocalFogCount != 0u;
    const bool underwater = gAtmosphere.UnderwaterEnabled != 0u;
    if (fog || underwater)
    {
        bool hasSurface = gDiffuse.SampleLevel(gPointClamp, input.TexCoord, 0).a >= 0.01f;
        float3 surface = gPosition.SampleLevel(gPointClamp, input.TexCoord, 0).xyz;
        if (fog)
            source.rgb = ResolveVolume(source.rgb, input.TexCoord, hasSurface, surface);
        if (underwater)
            source.rgb = ResolveUnderwater(source.rgb, input.TexCoord, hasSurface, surface);
    }
    if (gAtmosphere.Flare.z > 0.0f)
        source.rgb += ResolveFlare(input.TexCoord);
    return source;
}
