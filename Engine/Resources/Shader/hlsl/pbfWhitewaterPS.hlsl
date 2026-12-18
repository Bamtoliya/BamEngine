// GPU 입자 유체 착수부 Whitewater(Splash + Mist) 소프트 빌보드 픽셀 셰이더 (Phase Q3)
// 호수 waterSurface.hlsli의 WaterFoamRadiance와 g_WaterFoamCaustics 텍스처를 공유해 호수 거품과 100% 일관된 색감·질감을 구현한다.
#include "common.hlsli"
#include "worldPosition.hlsli"
#include "waterSurface.hlsli"

cbuffer WhitewaterDrawParams : register(b0, space3)
{
    float4 AbsorptionAndBackscatter; // rgb: 호수 Absorption, w: Backscattering
    float4 FogSettings;              // x: density, y: fogHeight, z: heightFalloff, w: maxDistance
    float4 FogColorAndWaterFlag;     // rgb: fogColor, w: useWaterLighting (1/0)
    float4 SunDirAndIntensity;       // xyz: toSun, w: intensity
    float4 SunColorAndTranslucent;   // rgb: sunColor, w: hasTranslucentDepth (1/0)
};

Texture2D<float> gDepth : register(t1, space3);
Texture2D<float> gTranslucentDepth : register(t4, space3);
// Phase Q5: 빌트인 4x4 Sub-UV 애니메이션 플립북 (미생성 시 자동 절차적 폴백)
Texture2D<float4> g_WhitewaterSplashFlipbook : register(t2, space1);
Texture2D<float4> g_WhitewaterMistFlipbook   : register(t3, space1);
SamplerState g_WhitewaterFlipbookSampler     : register(s1, space1);

float4 SampleFlipbook4x4Blended(Texture2D<float4> atlas, float2 quadUV, float life, float seed, out bool valid)
{
    uint w, h;
    atlas.GetDimensions(w, h);
    if (w < 64u || h < 64u)
    {
        valid = false;
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    valid = true;
    // 입자 시드별 미세 도메인 왜곡 + 랜덤 위상 오프셋으로 도장(Stamp) 반복 패턴 해체
    float2 noiseP = quadUV * 2.1f + float2(seed * 11.3f, seed * 7.9f);
    float2 warp = float2(
        WaterValueNoise2D(noiseP + float2(1.7f, -2.1f)) - 0.5f,
        WaterValueNoise2D(noiseP + float2(-3.4f, 4.3f)) - 0.5f) * 0.16f;
    float2 cellUV = clamp((quadUV + warp) * 0.5f + 0.5f, float2(0.03f, 0.03f), float2(0.97f, 0.97f));
    if (seed > 0.5f)
        cellUV.x = 1.0f - cellUV.x;
    if (frac(seed * 3.7f) > 0.5f)
        cellUV.y = 1.0f - cellUV.y;

    float frameOffset = frac(seed * 5.3f) * 3.0f;
    float framePos = clamp(life * 13.0f + frameOffset, 0.0f, 15.0f);
    uint f0 = min(uint(floor(framePos)), 15u);
    uint f1 = min(f0 + 1u, 15u);
    float blend = frac(framePos);

    float2 uv0 = (float2(float(f0 % 4u), float(f0 / 4u)) + cellUV) * 0.25f;
    float2 uv1 = (float2(float(f1 % 4u), float(f1 / 4u)) + cellUV) * 0.25f;
    float4 s0 = atlas.SampleLevel(g_WhitewaterFlipbookSampler, uv0, 0.5f);
    float4 s1 = atlas.SampleLevel(g_WhitewaterFlipbookSampler, uv1, 0.5f);
    return lerp(s0, s1, blend);
}

struct PSInput
{
    float4 Position : SV_POSITION;
    float2 QuadUV   : TEXCOORD0;
    float3 WorldPos : TEXCOORD1;
    float  ViewZ    : TEXCOORD2;
    float  Life     : TEXCOORD3;
    float  Type     : TEXCOORD4;
    float  Seed     : TEXCOORD5;
};

float4 main(PSInput input) : SV_TARGET
{
    float r2 = dot(input.QuadUV, input.QuadUV);
    if (r2 >= 1.0f)
        discard;

    uint depthW, depthH;
    gDepth.GetDimensions(depthW, depthH);
    if (depthW == 0u || depthH == 0u)
        discard;

    float2 screenUV = input.Position.xy / float2(depthW, depthH);
    bool isMist = (input.Type >= 0.5f);

    // 1. Soft Depth-Fade: 불투명 지형/바위 및 호수 수면(gTranslucentDepth)과의 교차선 0%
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
    float fadeRange = isMist ? 0.85f : 0.30f;
    if (depthDiff <= -0.08f)
        discard;
    float depthFade = smoothstep(-0.08f, fadeRange, depthDiff);

    // 2. 수명 페이드 인/아웃
    float lifeFadeIn = smoothstep(0.0f, isMist ? 0.22f : 0.12f, input.Life);
    float lifeFadeOut = 1.0f - smoothstep(isMist ? 0.35f : 0.45f, 1.0f, input.Life);
    float lifeAlpha = lifeFadeIn * lifeFadeOut;

    // 3. Phase Q5 Sub-UV 4x4 애니메이션 플립북 우선 샘플링 (미생성 시 Phase Q4 도메인 왜곡 절차적 폴백)
    bool hasFlipbook = false;
    float4 fbSample = isMist
        ? SampleFlipbook4x4Blended(g_WhitewaterMistFlipbook, input.QuadUV, input.Life, input.Seed, hasFlipbook)
        : SampleFlipbook4x4Blended(g_WhitewaterSplashFlipbook, input.QuadUV, input.Life, input.Seed, hasFlipbook);

    float shapeAlpha = 0.0f;
    float detailHighlight = 0.0f;
    float hemiTop = saturate(input.QuadUV.y * 0.5f + 0.5f);

    if (hasFlipbook)
    {
        // 부드러운 방사형 감쇠를 곱해 도장 사각 윤곽과 과도한 고대비 알갱이 방지
        float softRadial = smoothstep(1.0f, 0.12f, r2);
        if (!isMist)
        {
            shapeAlpha = pow(saturate(fbSample.a), 0.85f) * softRadial * 0.42f;
            detailHighlight = fbSample.g * 0.45f;
        }
        else
        {
            shapeAlpha = fbSample.a * softRadial * 0.045f;
            detailHighlight = fbSample.g * 0.35f;
        }
        // hemiTop 하한을 0.62로 보장해 플립북 내부의 어두운 검은 반점(구멍 음영)을 원천 차단
        hemiTop = lerp(0.62f, 1.0f, saturate(lerp(hemiTop, fbSample.b, 0.40f)));
    }
    else
    {
        float2 baseUV = (input.QuadUV * 0.5f + 0.5f) * (isMist ? 0.55f : 0.95f) + float2(input.Seed * 3.7f, input.Seed * 5.3f + commonData.Time * 0.10f);
        float warpX = WaterValueNoise2D(baseUV * 3.2f + float2(1.7f, -2.3f)) - 0.5f;
        float warpY = WaterValueNoise2D(baseUV * 3.2f + float2(-4.1f, 3.9f)) - 0.5f;
        float2 warpedQuad = input.QuadUV + float2(warpX, warpY) * (isMist ? 0.42f : 0.58f);
        float wr2 = dot(warpedQuad, warpedQuad);
        if (wr2 >= 1.0f)
            discard;

        float2 texUV = baseUV + float2(warpX, warpY) * 0.22f;
        float4 foamTex = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, texUV, 1.0f);
        float4 foamTex2 = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, texUV * 1.65f + float2(0.31f, -0.47f), 1.0f);
        float pattern = (foamTex.a >= 0.5f) ? max(foamTex.r, foamTex2.r * 0.85f) : WaterValueNoise2D(texUV * 4.5f);

        if (!isMist)
        {
            float radial = pow(saturate(1.0f - wr2), 1.75f);
            float dropletBreakup = smoothstep(0.38f, 0.82f, pattern * 0.85f + radial * 0.35f);
            shapeAlpha = radial * dropletBreakup * 0.48f;
            detailHighlight = dropletBreakup * 0.35f;
        }
        else
        {
            float softCloud = exp(-wr2 * 3.2f) * (1.0f - smoothstep(0.48f, 1.0f, wr2));
            float wisp = lerp(0.55f, 1.25f, pattern);
            shapeAlpha = softCloud * wisp * 0.036f;
        }
    }

    float finalAlpha = saturate(shapeAlpha * lifeAlpha * depthFade);
    if (finalAlpha <= 0.003f)
        discard;

    // 4. Phase Q4/Q5: 입체 반구 조명 (상단·태양면 밝은 하이라이트 + 하단 호수 청록 바운스 + Mie 전방 산란)
    const bool useWaterLighting = (FogColorAndWaterFlag.w > 0.5f);
    const float3 extinction = AbsorptionAndBackscatter.rgb + AbsorptionAndBackscatter.w;
    const float3 legacyZenith = float3(0.32f, 0.48f, 0.68f);
    const float3 toSun = normalize(SunDirAndIntensity.xyz + float3(0.0f, 1e-5f, 0.0f));
    const float3 viewDir = normalize(commonData.CameraPos - input.WorldPos);

    const float3 hemiNormal = normalize(float3(input.QuadUV.x * 0.35f, lerp(0.25f, 1.0f, hemiTop), 0.35f));

    float3 color;
    if (useWaterLighting)
    {
        float brightnessBoost = (isMist ? 1.04f : 1.18f) + detailHighlight * 0.18f;
        float3 litTop = WaterFoamRadiance(hemiNormal, isMist ? 0.92f : 0.96f, extinction, legacyZenith) * brightnessBoost;
        // 하단 바운스가 너무 어두워져 검은 반점으로 보이지 않도록 연한 청백색 하한 유지
        float3 softBounceTint = lerp(float3(0.84f, 0.94f, 0.97f), float3(1.0f, 1.0f, 1.0f), hemiTop);
        color = litTop * softBounceTint;
        float forwardScatter = pow(saturate(dot(-viewDir, toSun)), 3.5f) * saturate(toSun.y * 4.0f);
        color += SunColorAndTranslucent.rgb * (SunDirAndIntensity.w * forwardScatter * (isMist ? 0.10f : 0.09f));
    }
    else
    {
        color = float3(0.88f, 0.92f, 0.96f) * lerp(0.68f, 1.0f, hemiTop) * (0.65f + 0.35f * saturate(toSun.y));
    }

    // 5. 배경·호수와 동일한 글로벌 안개 감쇠
    if (FogSettings.x > 0.0f)
    {
        float camDist = min(length(input.WorldPos - commonData.CameraPos), FogSettings.w);
        float heightTerm = exp(-max(input.WorldPos.y - FogSettings.y, 0.0f) * max(FogSettings.z, 0.0f));
        float fogT = exp(-FogSettings.x * heightTerm * camDist);
        float3 fogColor = FogColorAndWaterFlag.rgb * 0.72f;
        color = lerp(fogColor, color, saturate(fogT));
    }

    return float4(max(color, float3(0.0f, 0.0f, 0.0f)), finalAlpha);
}
