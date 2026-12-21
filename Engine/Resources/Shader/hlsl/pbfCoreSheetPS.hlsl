// 하이브리드 폭포 코어 수막 리본 픽셀 셰이더 (Phase Q6)
// 호수 waterSurface.hlsli의 광학 + 2층 Y축 스크롤링 수포 실타래 + Mie 역광 전방 산란 + Soft Depth-Fade를 공유한다.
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
    float4 ScrollAndWaterY;
};

Texture2D<float> gDepth : register(t1, space3);
Texture2D<float> gTranslucentDepth : register(t4, space3);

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

    // 2. 3겹 레이어별 독립 위상 + 도메인 워프된 비등방성 폭포 수포 실타래(그물망 패턴 제거)
    float u = input.SheetUV.x;
    float v = input.SheetUV.y;
    float layerSeed = input.LayerInfo.y;
    float scrollSpeed = max(ScrollAndWaterY.x, 0.2f);
    float widthMeters = max(EmitWorldAndHalfWidth.w * 2.0f, 1.0f);
    float camDist = length(input.WorldPos - commonData.CameraPos);
    float mipLod = clamp(log2(max(camDist * 0.25f, 1.0f)), 0.0f, 4.5f);

    float accelV = v * (0.70f + 0.55f * v);
    float lateralWarp = (WaterValueNoise2D(float2(u * 3.7f + layerSeed * 2.3f, accelV * 2.1f - commonData.Time * scrollSpeed * 0.42f)) - 0.5f) * 0.22f;
    float2 uvLayer0 = float2((u + lateralWarp) * widthMeters * 0.64f + layerSeed * 1.9f, accelV * 1.30f - commonData.Time * scrollSpeed * (0.34f + layerSeed * 0.08f));
    float2 uvLayer1 = float2((u - lateralWarp * 0.8f) * widthMeters * 1.18f + 0.41f - layerSeed * 1.3f, accelV * 2.35f - commonData.Time * scrollSpeed * (0.56f + layerSeed * 0.10f));

    float4 tex0 = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, uvLayer0, mipLod);
    float4 tex1 = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, uvLayer1, mipLod);
    float streak0 = (tex0.a >= 0.5f) ? tex0.r : WaterValueNoise2D(uvLayer0 * 3.2f);
    float streak1 = (tex1.a >= 0.5f) ? tex1.r : WaterValueNoise2D(uvLayer1 * 4.5f);
    float procStreak = WaterValueNoise2D(float2((u + lateralWarp * 0.5f) * widthMeters * 2.4f, accelV * 1.8f - commonData.Time * scrollSpeed * 0.48f));
    float combinedStreaks = saturate(sqrt(max(streak0 * streak1, 0.0f)) * 0.55f + procStreak * 0.45f);

    // 3. 좌우 가장자리 & 상하단 노이즈 찢어짐 페이드 + 측면 그레이징 각도 페이드(상단·좌우·측면 완전 커버)
    float edgeNoise = (streak0 - 0.5f) * 0.20f;
    float sideFade = smoothstep(0.0f, 0.10f, u + edgeNoise) * smoothstep(0.0f, 0.10f, (1.0f - u) - edgeNoise);
    float topFade = smoothstep(0.0f, 0.05f, v + (streak1 - 0.5f) * 0.04f);
    float bottomFade = 1.0f - smoothstep(0.90f, 1.0f, v);

    float3 N = normalize(frontFace ? input.WorldNormal : -input.WorldNormal);
    float3 V = normalize(commonData.CameraPos - input.WorldPos);
    // 정면~60도 사선에서는 100% 풀 커버를 유지하고, 75~90도 측면 칼날 각도에서만 평행 단면 선을 0%로 페이드
    float grazingFade = smoothstep(0.06f, 0.46f, abs(dot(N, V)));

    // 아래로 떨어질수록 공기 혼입(수포 밀도) 증가 + 상단 PBF 밀집부와 하단 수막의 불투명도 균형 유지
    float foamMask = smoothstep(0.26f - 0.12f * v, 0.76f, combinedStreaks);
    float layerAlphaScale = (abs(input.LayerInfo.x) < 0.1f) ? 0.68f : 0.50f;
    float sheetAlpha = saturate(AccelWorldAndOpacity.w * layerAlphaScale * sideFade * topFade * bottomFade * depthFade * grazingFade * lerp(0.36f, 0.94f, foamMask));
    if (sheetAlpha <= 0.005f)
        discard;

    // 4. 호수(waterSurface.hlsli)와 동일한 물리 광학 + Mie 역광 전방 산란
    const bool useWaterLighting = (FogColorAndWaterFlag.w > 0.5f);
    const float3 absorption = AbsorptionAndBackscatter.rgb;
    const float backscattering = AbsorptionAndBackscatter.w;
    const float3 extinction = absorption + backscattering;
    const float3 scatterTint = ScatterTintAndRoughness.rgb;
    const float3 legacyZenith = float3(0.32f, 0.48f, 0.68f);

    float3 toSun = normalize(SunDirAndIntensity.xyz + float3(0.0f, 1e-5f, 0.0f));
    float lightIntensity = max(SunDirAndIntensity.w, 0.0f);
    float3 sunColor = SunColorAndTranslucent.rgb * lightIntensity;

    float3 waterBody;
    float3 foamRadiance;
    if (useWaterLighting)
    {
        float3 trans = WaterTransmittance(extinction, 0.85f);
        float3 inscatter = WaterInscatter(absorption, max(backscattering, 0.03f), trans, legacyZenith) * scatterTint;
        float3 aeration = WaterDownwelling(legacyZenith) * lerp(scatterTint, float3(0.90f, 0.96f, 1.0f), 0.72f) * 0.34f;
        float3 reflDir = reflect(-V, N);
        reflDir = normalize(float3(reflDir.x, max(reflDir.y, 0.25f), reflDir.z));
        float3 skyRefl = SampleWaterSurfaceSky(reflDir, 0.45f, legacyZenith);
        float reflLuma = dot(skyRefl, float3(0.2126f, 0.7152f, 0.0722f));
        skyRefl = lerp(skyRefl, float3(reflLuma, reflLuma, reflLuma) * float3(0.96f, 0.99f, 1.02f), 0.60f);
        float fresnel = (WATER_F0 + (1.0f - WATER_F0) * pow(1.0f - saturate(dot(N, V)), 5.0f)) * 0.38f;
        waterBody = lerp(inscatter + aeration, skyRefl, fresnel);
        foamRadiance = WaterFoamRadiance(normalize(lerp(float3(0.0f, 1.0f, 0.0f), N, 0.20f)), lerp(0.55f, 0.98f, foamMask), extinction, legacyZenith) * 1.12f;
    }
    else
    {
        waterBody = float3(0.45f, 0.62f, 0.68f);
        foamRadiance = float3(0.88f, 0.92f, 0.96f) * (0.65f + 0.35f * saturate(toSun.y));
    }

    // Mie 전방 산란: 측면 역광에서도 물줄기 수막이 은빛·백색으로 밝게 빛남
    float mieBacklit = pow(saturate(dot(-V, toSun)), 3.0f) * saturate(toSun.y * 4.0f);
    float3 forwardScatter = sunColor * (mieBacklit * 0.22f);

    float3 color = lerp(waterBody, foamRadiance, foamMask) + forwardScatter;

    // 5. 배경·호수와 동일한 글로벌 안개 감쇠
    if (FogSettings.x > 0.0f)
    {
        float fogDist = min(camDist, FogSettings.w);
        float heightTerm = exp(-max(input.WorldPos.y - FogSettings.y, 0.0f) * max(FogSettings.z, 0.0f));
        float fogT = exp(-FogSettings.x * heightTerm * fogDist);
        float3 fogColor = FogColorAndWaterFlag.rgb * 0.72f;
        color = lerp(fogColor, color, saturate(fogT));
    }

    return float4(max(color, float3(0.0f, 0.0f, 0.0f)), sheetAlpha);
}
