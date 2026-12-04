#include "common.hlsli"
#include "waterLighting.hlsli"
#include "coastalDioramaVolume.hlsli"

Texture2D gSceneColor : register(t0, space3);
Texture2D gPosition : register(t4, space3);

float4 main(CoastalWaterVaryings input, bool frontFace : SV_IsFrontFace) : SV_TARGET
{
    const bool inside = waterLighting.UnderwaterImmersion > 0.0f;
    if (inside == frontFace)
        discard;

    uint width, height;
    gSceneColor.GetDimensions(width, height);
    const float2 screenUV = input.Position.xy / float2(width, height);
    const float3 segment = input.WorldPos - commonData.CameraPos;
    const float surfaceDistance = length(segment);
    const float3 view = -segment / max(surfaceDistance, 0.0001f);
    const float3 normal = normalize(input.Normal) * (frontFace ? 1.0f : -1.0f);
    const float3 viewNormal = mul((float3x3)commonData.View, normal);
    float2 uv = clamp(screenUV + viewNormal.xy * float2(0.007f, -0.007f), 0.001f, 0.999f);
    const float4 floorAtPixel = ReadWaterBackground(gPosition, screenUV);
    const float4 background = ResolveWaterRefraction(gPosition, screenUV, floorAtPixel, commonData.CameraPos, surfaceDistance, uv);
    const float3 sceneColor = gSceneColor.SampleLevel(g_PassSampler, uv, 0).rgb;

    const float3 skyReference = float3(0.65f, 0.78f, 0.92f);
    const float3 reflected = SampleWaterSky(reflect(-view, normal), 0.22f, skyReference);
    const float viewCosine = saturate(dot(normal, view));
    const float fresnel = 0.02f + 0.98f * pow(1.0f - viewCosine, 5.0f);
    if (inside)
    {
        // The atmosphere pass handles the segment between the underwater camera and this exit face.
        const float internalReflection = 1.0f - smoothstep(0.56f, 0.76f, viewCosine);
        return float4(lerp(sceneColor, reflected * float3(0.33f, 0.64f, 0.74f), internalReflection * 0.72f), 1.0f);
    }

    const float3 ambient = WaterAmbientScale(skyReference);
    const float opticalDistance = HasWaterBackground(background)
        ? clamp(length(background.xyz - commonData.CameraPos) - surfaceDistance, 0.0f, 8.0f) : 5.0f;
    const float3 transmission = exp(-opticalDistance * float3(0.65f, 0.24f, 0.16f));
    const float3 waterColor = float3(0.025f, 0.25f, 0.31f) * ambient;
    const float3 refracted = sceneColor * transmission;
    const float3 body = refracted + waterColor * (1.0f - transmission);

    // Keep the large wave shoulders readable. Reflection is broad and foam only marks the larger shapes.
    const float shelfDepth = HasWaterBackground(floorAtPixel) ? input.WorldPos.y - floorAtPixel.y : 10.0f;
    const float shore = (1.0f - smoothstep(0.07f, 0.42f, shelfDepth)) * smoothstep(0.0f, 0.08f, shelfDepth);
    const float crest = smoothstep(0.17f, 0.37f, input.Surface.y) * smoothstep(0.03f, 0.22f, 1.0f - normal.y);
    const float foam = WATER_FOAM ? max(shore * 0.55f, crest * 0.19f) * input.Surface.x : 0.0f;
    const float reflectionWeight = min(fresnel, 0.58f);
    const float3 color = lerp(lerp(body, reflected, reflectionWeight), float3(0.77f, 0.87f, 0.85f) * ambient, foam);
    const float3 compositedRefraction = refracted * (1.0f - reflectionWeight) * (1.0f - foam);
    const float surfaceWeight = 1.0f - (transmission.r + transmission.g + transmission.b) / 3.0f *
        (1.0f - reflectionWeight) * (1.0f - foam);
    const float3 aerial = ApplyAerialPerspective(color, input.WorldPos, commonData.CameraPos, waterLighting.Aerial,
        g_PassSampler, compositedRefraction, surfaceWeight);
    const float4 fog = CalculateFog(waterLighting.Fog, input.WorldPos, commonData.CameraPos);
    return float4(lerp(aerial, fog.rgb, fog.a * surfaceWeight), 1.0f);
}
