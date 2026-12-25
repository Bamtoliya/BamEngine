// 하이브리드 폭포 코어 수막 리본 픽셀 셰이더 (Phase Q6 + Unified Water Harmony)
// 전면 3D PBF SSFR 유체를 가리지 않고 내부 틈새만 보강하며, 호수·강과 동일한 에메랄드 광학 및 태양 산란 안개를 공유한다.
#include "common.hlsli"
#include "worldPosition.hlsli"
#include "waterSurface.hlsli"

cbuffer CoreSheetParams : register(b0, space3)
{
    float4 EmitWorldAndHalfWidth;
    float4 AxisXAndThickness;
    float4 VelWorldAndFallTime;
    float4 AccelWorldAndOpacity;
    float4 AbsorptionAndBackscatter;
    float4 ScatterTintAndRoughness;
    float4 FogSettings;
    float4 FogColorAndWaterFlag;
    float4 SunDirAndIntensity;
    float4 SunColorAndTranslucent;
    float4 ScrollAndWaterY; // x: scrollSpeed, y: waterY, z: ssfrBoundFlag, w: sunScattering
};

Texture2D<float> gDepth : register(t1, space3);
Texture2D<float> gTranslucentDepth : register(t4, space3);
Texture2D<float> gSsfrDepth : register(t12, space3);
Texture2D<float2> gSsfrAttr : register(t17, space3);

struct PSInput
{
    float4 Position    : SV_POSITION;
    float2 SheetUV     : TEXCOORD0;
    float3 WorldPos    : TEXCOORD1;
    float3 WorldNormal : TEXCOORD2;
    float  ViewZ       : TEXCOORD3;
    float2 LayerInfo   : TEXCOORD4;
};

float4 main(PSInput input, bool frontFace : SV_IsFrontFace) : SV_TARGET
{
    if (input.ViewZ <= 0.15f)
        discard;

    uint depthW, depthH;
    gDepth.GetDimensions(depthW, depthH);
    if (depthW == 0u || depthH == 0u)
        discard;

    float2 screenUV = input.Position.xy / float2(depthW, depthH);

    // 1. Soft Depth-Fade: 불투명 바위/지형 및 호수 수면(gTranslucentDepth)과의 교차선 0%
    float sceneViewZ = 1.0e5f;
    float ndcDepth = gDepth.SampleLevel(g_PassSampler, screenUV, 0.0f);
    if (ndcDepth < 0.99999f)
    {
        float3 opaqueWorld = ReconstructWorldPosition(screenUV, ndcDepth);
        sceneViewZ = min(sceneViewZ, mul(commonData.View, float4(opaqueWorld, 1.0f)).z);
    }
    if (SunColorAndTranslucent.w > 0.5f)
    {
        float transZ = gTranslucentDepth.SampleLevel(g_PassSampler, screenUV, 0.0f);
        if (transZ > 0.0f)
            sceneViewZ = min(sceneViewZ, transZ);
    }

    float depthDiff = sceneViewZ - input.ViewZ;
    if (depthDiff <= 0.02f)
        discard;
    float depthFade = smoothstep(0.02f, 0.95f, depthDiff);

    // 3D PBF SSFR 유체가 이미 전면에 그려진 픽셀은 3D 유체가 외곽 실루엣·바위 분기·굴절을 온전히 주도하고,
    // 코어 수막은 입자가 중력 가속으로 벌어진 내부 틈새만 뒤에서 자연스럽게 메워 '앞에 뜬 거품막 괴리'를 제거한다.
    float ssfrGapFactor = 1.0f;
    if (ScrollAndWaterY.z >= -0.25f)
    {
        uint attrW = 0u, attrH = 0u;
        gSsfrAttr.GetDimensions(attrW, attrH);
        if (attrW > 0u && attrH > 0u)
        {
            const float ssfrViewZ = gSsfrDepth.SampleLevel(g_PassSampler, screenUV, 0.0f);
            if (ssfrViewZ > 0.01f && ssfrViewZ < 5000.0f)
            {
                const float2 ssfrAttr = gSsfrAttr.SampleLevel(g_PassSampler, screenUV, 0.0f);
                const float ssfrFrontCover = smoothstep(0.32f, 0.90f, ssfrAttr.x)
                    * smoothstep(-0.40f, 0.16f, input.ViewZ - ssfrViewZ);
                // SSFR is soft composited, not an opaque replacement for the core sheet.
                ssfrGapFactor = 1.0f - ssfrFrontCover * 0.25f;
            }
        }
    }

    // 2. 3겹 레이어별 독립 위상 + 도메인 워프된 비등방성 폭포 수포 실타래(그물망 패턴 제거)
    float u = input.SheetUV.x;
    float v = input.SheetUV.y;
    float layerSeed = input.LayerInfo.y;
    float scrollSpeed = max(ScrollAndWaterY.x, 0.2f);
    float widthMeters = max(EmitWorldAndHalfWidth.w * 2.0f, 1.0f);
    float camDist = length(input.WorldPos - commonData.CameraPos);
    float mipLod = clamp(log2(max(camDist * 0.25f, 1.0f)), 0.0f, 4.5f);

    // World-space fall distance prevents identical normalized strips repeating along the sheet.
    const float acrossMeters = (u - 0.5f) * widthMeters;
    const float fallMeters = max(EmitWorldAndHalfWidth.y + 0.62f - input.WorldPos.y, 0.0f);
    const float advectedFall = fallMeters - commonData.Time * scrollSpeed;
    const float2 flowCoord = float2(acrossMeters, advectedFall);
    const float2 warp = float2(
        WaterOrganicNoise2D(flowCoord * float2(0.72f, 0.24f) + layerSeed * 7.1f),
        WaterOrganicNoise2D(flowCoord * float2(0.41f, 0.31f) + float2(19.7f, 8.3f))) - 0.5f;
    const float2 warpedCoord = flowCoord + warp * float2(0.58f, 1.12f);
    const float2 uvLayer0 = warpedCoord * float2(0.71f, 0.19f) + float2(layerSeed * 1.9f, 0.3f);
    const float2 uvLayer1 = warpedCoord * float2(1.23f, 0.317f) + float2(0.41f - layerSeed * 1.3f, 8.7f);

    float4 tex0 = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, uvLayer0, mipLod);
    float4 tex1 = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, uvLayer1, mipLod);
    float streak0 = (tex0.a >= 0.5f) ? lerp(tex0.r, tex0.g, 0.38f) : WaterOrganicNoise2D(uvLayer0 * 3.2f);
    float streak1 = (tex1.a >= 0.5f) ? lerp(tex1.r, tex1.g, 0.45f) : WaterOrganicNoise2D(uvLayer1 * 4.5f);
    float foamPillow = (tex0.a >= 0.5f && tex1.a >= 0.5f) ? (0.5f * (tex0.b + tex1.b)) : 0.72f;
    const float coarseStreak = WaterOrganicNoise2D(warpedCoord * float2(1.7f, 0.24f) + float2(4.2f, 2.7f));
    const float fineStreak = WaterOrganicNoise2D(warpedCoord * float2(4.1f, 0.77f) + float2(12.3f, -3.2f));
    float procStreak = coarseStreak * 0.65f + fineStreak * 0.35f;
    float combinedStreaks = saturate(sqrt(max(streak0 * streak1, 0.0f)) * 0.32f + procStreak * 0.68f);

    // 3. 좌우 가장자리 & 상하단 노이즈 찢어짐 페이드 + 측면 그레이징 각도 페이드
    float edgeNoise = (streak0 - 0.5f) * 0.22f;
    float sideFade = smoothstep(0.0f, 0.14f, u + edgeNoise) * smoothstep(0.0f, 0.14f, (1.0f - u) - edgeNoise);
    float topFade = smoothstep(0.0f, 0.08f, v + (streak1 - 0.5f) * 0.04f);
    float bottomFade = 1.0f - smoothstep(0.86f, 1.0f, v);

    float3 N = normalize(frontFace ? input.WorldNormal : -input.WorldNormal);
    float3 V = normalize(commonData.CameraPos - input.WorldPos);
    float grazingFade = smoothstep(0.06f, 0.46f, abs(dot(N, V)));

    float foamMask = smoothstep(0.32f - 0.08f * v, 0.78f, combinedStreaks);
    float layerAlphaScale = (abs(input.LayerInfo.x) < 0.1f) ? 0.68f : 0.48f;
    float sheetAlpha = saturate(AccelWorldAndOpacity.w * layerAlphaScale * ssfrGapFactor * sideFade * topFade * bottomFade * depthFade * grazingFade * lerp(0.42f, 0.88f, foamMask) * lerp(0.92f, 1.04f, foamPillow));
    if (sheetAlpha <= 0.005f)
        discard;

    // 4. 호수·강·3D 폭포와 동일한 에메랄드 물리 광학 + 다채널 3D 거품 조명 + Mie 역광 산란
    const bool useWaterLighting = (FogColorAndWaterFlag.w > 0.5f);
    const float3 absorption = AbsorptionAndBackscatter.rgb;
    const float backscattering = AbsorptionAndBackscatter.w;
    const float3 extinction = absorption + backscattering;
    const float3 scatterTint = ScatterTintAndRoughness.rgb;
    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);

    float3 toSun = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? normalize(waterLighting.SunDirection + float3(0.0f, 1e-5f, 0.0f))
        : normalize(SunDirAndIntensity.xyz + float3(0.0f, 1e-5f, 0.0f));
    float lightIntensity = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? max(waterLighting.SunIntensity, 0.0f)
        : max(SunDirAndIntensity.w, 0.0f);
    float3 sunBaseColor = useWaterLighting && waterLighting.HasSceneLighting != 0u
        ? waterLighting.SunColor
        : SunColorAndTranslucent.rgb;
    float3 sunColor = sunBaseColor * lightIntensity;

    float3 waterBody;
    float3 foamRadiance;
    if (useWaterLighting)
    {
        float3 trans = WaterTransmittance(extinction, 0.95f);
        float3 inscatter = WaterInscatter(absorption, max(backscattering, 0.0f), trans, legacyZenith) * scatterTint;
        float3 aeration = WaterDownwelling(legacyZenith) * lerp(scatterTint, float3(0.90f, 0.96f, 1.0f), 0.62f) * lerp(0.06f, 0.24f, foamMask);
        // Break planar sheet glints with the same advected streak field used by the foam.
        const float3 sheetAxis = normalize(AxisXAndThickness.xyz + float3(1e-5f, 0.0f, 0.0f));
        const float3 tangent = normalize(sheetAxis - N * dot(sheetAxis, N) + float3(1e-5f, 0.0f, 0.0f));
        const float3 sheetFlow = normalize(cross(N, tangent));
        const float3 shadingNormal = normalize(N + tangent * ((streak0 - streak1) * 0.24f) + sheetFlow * ((procStreak - 0.5f) * 0.12f));
        float3 reflDir = reflect(-V, shadingNormal);
        reflDir = normalize(float3(reflDir.x, max(reflDir.y, 0.16f), reflDir.z));
        float roughness = lerp(clamp(ScatterTintAndRoughness.w, 0.04f, 0.45f), 0.28f, saturate(foamMask));
        float3 skyRefl = SampleWaterSurfaceSky(reflDir, max(roughness, 0.14f), legacyZenith);
        float reflLuma = dot(skyRefl, float3(0.2126f, 0.7152f, 0.0722f));
        skyRefl = lerp(skyRefl, float3(reflLuma, reflLuma, reflLuma) * float3(0.95f, 0.99f, 1.01f), 0.38f);
        float fresnel = (WATER_F0 + (1.0f - WATER_F0) * pow(1.0f - saturate(dot(shadingNormal, V)), 5.0f)) * lerp(0.86f, 0.48f, foamMask);
        float3 wetSpec = (waterLighting.HasSceneLighting != 0u)
            ? WaterSunSpecular(shadingNormal, V, roughness) * lerp(0.85f, 0.22f, foamMask)
            : 0.0f.xxx;
        waterBody = lerp(inscatter + aeration, skyRefl, fresnel * 0.56f) + wetSpec;
        foamRadiance = WaterFoamRadiance(
            normalize(lerp(float3(0.0f, 1.0f, 0.0f), N, 0.18f)),
            lerp(0.46f, 0.94f, foamMask),
            foamPillow,
            extinction,
            legacyZenith) * 1.04f;
    }
    else
    {
        waterBody = float3(0.32f, 0.56f, 0.62f);
        foamRadiance = float3(0.88f, 0.92f, 0.96f) * (0.65f + 0.35f * saturate(toSun.y));
    }

    float mieBacklit = pow(saturate(dot(-V, toSun)), 3.0f) * saturate(toSun.y * 4.0f);
    float3 forwardScatter = sunColor * lerp(scatterTint, float3(0.96f, 0.99f, 1.0f), foamMask) * (mieBacklit * 0.18f);

    float3 color = lerp(waterBody, foamRadiance, lerp(0.18f, 0.76f, foamMask)) + forwardScatter;

    // 5. 호수·강(ResolveVolume)과 100% 동일한 통합 고도·태양 산란 대기 안개
    color = ApplyUnifiedVolumetricFog(
        color, input.WorldPos, commonData.CameraPos,
        FogSettings, FogColorAndWaterFlag.rgb,
        toSun, sunBaseColor, lightIntensity,
        (ScrollAndWaterY.w >= 0.5f) ? max(ScrollAndWaterY.w - 1.0f, 0.0f) : 0.35f);

    return float4(max(color, float3(0.0f, 0.0f, 0.0f)), sheetAlpha);
}
