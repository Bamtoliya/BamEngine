// 넓은 바다 수면 픽셀 셰이더. wavePS.hlsl의 투과·프레넬 모델에 다음을 더한다.
//  1) 파도 야코비안으로 마루가 모이는 곳에 쇄파 거품(whitecap)을 만든다.
//  2) 해안(바닥이 수면에 가까운 곳)에서 파도가 부서지며 밀려오는 거품 띠와 줄무늬를 만든다.
//  3) 거리에 따라 잔물결 법선·거품 노이즈를 줄여 먼 바다의 반짝임(앨리어싱)을 막고, 수평선 쪽은 하늘색으로 섞는다.
// 머티리얼 상수는 wavePS와 같다: baseColor = 얕은 물 틴트, emissiveColor = 깊은 물 색, ao = 수심 색 변화 거리 배율.
#include "common.hlsli"
#include "waterLighting.hlsli"
#include "oceanWaves.hlsli"

struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float3 WorldPos : WORLD_POSITION;
    float3 Normal   : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float3 Tangent  : TANGENT;
    float4 Color    : COLOR0;
    nointerpolation float PickingId : TEXCOORD5;
    float Jacobian  : TEXCOORD6;
    nointerpolation float RestWaterLevel : TEXCOORD7;
    nointerpolation float2 WaveShading : TEXCOORD8;
    float2 RestXZ : TEXCOORD9;
};

struct MaterialConstants
{
    uint materialFlags;
    float roughness;
    float metallic;
    float cavity;
    float4 baseColor;
    float3 emissiveColor;
    float ao;
    float3 shadingParams;
    float specularLevel;
};

ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);

Texture2D g_SceneColor : register(t0, space3);
Texture2D g_ScenePosition : register(t4, space3);

Texture2D g_NormalMap : register(t1, space1);
SamplerState g_MaterialSampler : register(s0, space1);

static const float MICRO_NORMAL_FADE_DISTANCE = 220.0f;
static const float HORIZON_FADE_START = 250.0f;
static const float HORIZON_FADE_RANGE = 900.0f;
// 야코비안이 이 값보다 작아지는 곳부터 마루가 모여 거품이 생긴다(1은 변형 없음, 0은 마루가 말림).
static const float WHITECAP_JACOBIAN_START = 0.62f;
static const float WHITECAP_JACOBIAN_END = 0.38f;
// 수면 높이와 바닥 높이의 차가 이 값보다 작으면 파도가 부서진다.
static const float BREAKER_DEPTH = 1.6f;

float Hash21(float2 p)
{
    return frac(sin(dot(p, float2(127.1f, 311.7f))) * 43758.5453f);
}

float ValueNoise(float2 p)
{
    const float2 i = floor(p);
    const float2 f = frac(p);
    const float2 u = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(Hash21(i), Hash21(i + float2(1.0f, 0.0f)), u.x),
                lerp(Hash21(i + float2(0.0f, 1.0f)), Hash21(i + float2(1.0f, 1.0f)), u.x), u.y);
}

float4 main(PS_INPUT input, bool frontFace : SV_IsFrontFace) : SV_TARGET
{
    float width, height;
    g_SceneColor.GetDimensions(width, height);
    const float2 screenUV = input.Position.xy / float2(width, height);

    const float time = input.WaveShading.x;
    const float3 V = normalize(commonData.CameraPos - input.WorldPos);
    const float waterDist = length(input.WorldPos - commonData.CameraPos);
    const float detail = saturate(1.0f - waterDist / MICRO_NORMAL_FADE_DISTANCE);

    // 1. 법선: 파도 법선 + 거리에 따라 줄어드는 잔물결
    float3 N = normalize(input.Normal);
    float3 tangent = input.Tangent;
    const float2 restDx = ddx(input.RestXZ);
    const float2 restDy = ddy(input.RestXZ);
    const float pixelNormalWeight = input.WaveShading.y * (1.0f - smoothstep(120.0f, 220.0f, waterDist));
    [branch] if (pixelNormalWeight > 0.0f)
    {
        // The wave phase is defined in the original plane, before Gerstner displacement.
        const OceanSurface shadingSurface = EvaluateOcean(input.RestXZ, time, restDx, restDy);
        N = normalize(lerp(N, normalize(shadingSurface.Normal), pixelNormalWeight));
        tangent = lerp(tangent, normalize(shadingSurface.Tangent), pixelNormalWeight);
    }
    const float3 T = normalize(tangent - dot(tangent, N) * N);
    const float3 B = cross(N, T);
    const float3x3 TBN = float3x3(T, B, N);

    float3 worldNormal = N;
    if (WATER_MICRO_NORMALS && (gMaterial.materialFlags & 0x02u) != 0u)
    {
        const float3 ripple = SampleWaveNormal(g_NormalMap, g_MaterialSampler, input.WorldPos.xz, time,
            IsBC5MaterialTexture(gMaterial.materialFlags, 1u));
        worldNormal = normalize(lerp(N, mul(ripple, TBN), detail * 0.35f));
    }
    if (dot(worldNormal, V) < 0.0f)
        worldNormal = -worldNormal;

    // 2. 뒤쪽 불투명 표면까지의 거리(Depth Fade)와 수직 수심
    const float4 bgPosSample = ReadWaterBackground(g_ScenePosition, screenUV);
    const bool hasBackground = HasWaterBackground(bgPosSample);
    const float bgDist = hasBackground ? length(bgPosSample.xyz - commonData.CameraPos) : (waterDist + 50.0f);
    const bool occluded = hasBackground && (bgDist < waterDist - 0.02f);
    const float waterDepth = occluded ? 0.0f : max(0.0f, bgDist - waterDist);
    const float fadeDistance = (gMaterial.ao > 0.01f) ? (gMaterial.ao * 3.5f) : 6.0f;
    const float depthFactor = saturate(waterDepth / fadeDistance);
    // 수면과 바닥의 높이 차. 바닥이 수면보다 낮을 때만 의미가 있다.
    const float verticalDepth = (hasBackground && !occluded) ? max(0.0f, input.WorldPos.y - bgPosSample.y) : 1.0e3f;

    const float2 foamUV = input.WorldPos.xz;
    const float2 foamFootprint = fwidth(foamUV);
    const float noiseFootprint = max(foamFootprint.x, foamFootprint.y);
    const float depthFootprint = fwidth(input.WorldPos.y - bgPosSample.y);

    // 3. 굴절
    const float3 viewNormal = mul((float3x3)commonData.View, worldNormal);
    const float2 uvOffset = float2(viewNormal.x, -viewNormal.y) * (0.02f * (1.0f - depthFactor * 0.35f));
    float2 refractedUV = clamp(screenUV + uvOffset, float2(0.001f, 0.001f), float2(0.999f, 0.999f));
    const float4 refractedBottom = ResolveWaterRefraction(g_ScenePosition, screenUV, bgPosSample,
        commonData.CameraPos, waterDist, refractedUV);

    const float3 sceneColor = g_SceneColor.Sample(g_PassSampler, refractedUV).rgb;
    const float3 causticColor = ApplyWaterCaustics(sceneColor, refractedBottom, input.WorldPos.y, commonData.CameraPos, time);
    if (occluded || !WaterVisibleFace(frontFace, input.RestWaterLevel))
        discard;

    // 4. 수심별 색
    float3 shallowTint = gMaterial.baseColor.rgb;
    if (dot(shallowTint, shallowTint) < 0.001f)
        shallowTint = float3(0.85f, 0.96f, 0.98f);
    float3 deepColor = gMaterial.emissiveColor;
    if (dot(deepColor, deepColor) < 0.001f)
        deepColor = float3(0.01f, 0.07f, 0.20f);
    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);
    const float3 ambientScale = WaterAmbientScale(legacyZenith);
    const float3 tintedRefraction = causticColor * shallowTint;
    float3 waterBodyColor = lerp(tintedRefraction, deepColor * ambientScale, depthFactor);

    float totalFoam = 0.0f;
    if (WATER_FOAM)
    {
        const float lowWeight = 1.0f - smoothstep(0.45f, 1.0f, noiseFootprint * 1.7f);
        const float highWeight = 1.0f - smoothstep(0.45f, 1.0f, noiseFootprint * 5.3f);
        const float lowNoise = lerp(0.5f, ValueNoise(foamUV * 1.7f + float2(time * 0.35f, -time * 0.2f)), lowWeight);
        const float highNoise = lerp(0.5f, ValueNoise(foamUV * 5.3f - time * 0.5f), highWeight);
        const float foamNoise = lerp(0.65f, lowNoise * 0.7f + highNoise * 0.3f, detail);
        const float whitecap = smoothstep(WHITECAP_JACOBIAN_START, WHITECAP_JACOBIAN_END, input.Jacobian) * foamNoise;

        const float shoreT = saturate(1.0f - verticalDepth / BREAKER_DEPTH);
        const float surgePhase = verticalDepth * 14.0f - time * 2.6f + ValueNoise(foamUV * 0.8f) * 6.2831853f;
        // The derivative of the smooth value-noise interpolation is bounded by 1.5 per cell.
        const float noisePhaseFootprint = (foamFootprint.x + foamFootprint.y) * (0.8f * 1.5f * 6.2831853f);
        const float surgeFootprint = depthFootprint * 14.0f + noisePhaseFootprint;
        const float surge = 0.5f + 0.5f * sin(surgePhase) * WaterPhaseWeight(surgeFootprint);
        const float shoreFoam = shoreT * shoreT * lerp(0.45f, 1.0f, surge) * lerp(0.7f, 1.0f, foamNoise);
        const float edgeWidth = clamp(depthFootprint * 0.5f, 0.005f, 0.08f);
        const float edgeFoam = 1.0f - smoothstep(0.08f - edgeWidth, 0.08f + edgeWidth, verticalDepth);
        totalFoam = saturate(max(max(whitecap * 0.85f, shoreFoam), edgeFoam * 0.8f));
    }
    waterBodyColor = lerp(waterBodyColor, float3(0.95f, 0.98f, 1.0f) * ambientScale, totalFoam);

    // 7. 프레넬 반사 + 태양 반짝임. 거품 낀 곳은 반사를 줄인다.
    const float NdotV = saturate(dot(worldNormal, V));
    const float fresnel = 0.02f + 0.98f * pow(1.0f - NdotV, 5.0f);
    const float3 reflection = SampleWaterSky(reflect(-V, worldNormal), max(gMaterial.roughness, 0.04f), legacyZenith);
    const float reflectionWeight = fresnel * 0.4f * (1.0f - totalFoam);
    const float3 glints = WaterDirectGlints(worldNormal, V, 96.0f) * (0.28f * (1.0f - totalFoam) * detail);
    float3 finalColor = lerp(waterBodyColor, reflection, reflectionWeight) + glints;

    const float horizonWeight = saturate((waterDist - HORIZON_FADE_START) / HORIZON_FADE_RANGE);
    finalColor = lerp(finalColor, reflection, horizonWeight);
    const float surfaceWeight = 1.0f - (1.0f - depthFactor) * (1.0f - totalFoam) *
        (1.0f - reflectionWeight) * (1.0f - horizonWeight);
    return float4(ApplyWaterAtmosphere(finalColor, input.WorldPos, commonData.CameraPos, surfaceWeight,
        tintedRefraction), 1.0f);
}
