#include "common.hlsli"
#include "waterLighting.hlsli"

struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float3 WorldPos : WORLD_POSITION;
    float3 Normal   : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float3 Tangent  : TANGENT;
    float4 Color    : COLOR0;
    nointerpolation float PickingId : TEXCOORD5;
    nointerpolation float RestWaterLevel : TEXCOORD6;
};

// MaterialConstants (Space 3, b0 / RHI Slot 2)
struct MaterialConstants
{
    uint materialFlags;
    float roughness;
    float metallic;
    float cavity;
    float4 baseColor;     // 얕은 물 틴트 (Shallow Water Tint)
    float3 emissiveColor; // 깊은 물 색상 (Deep Water Color)
    float ao;             // Depth Fade 거리 스케일 (Water Depth Falloff)
    float3 shadingParams;
    float specularLevel;
};

ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);

// Pass Textures (Space 3)
// Slot 16 (t0, space3): SceneColorCopy (불투명 씬 컬러 복사 버퍼)
Texture2D g_SceneColor : register(t0, space3);

// Slot 20 (t4, space3): GBuffer_Position (불투명 물체의 월드 위치 xyz)
Texture2D g_ScenePosition : register(t4, space3);

// Material Texture: Water Ripple Normal Map (Space 1, t1)
Texture2D g_NormalMap : register(t1, space1);
SamplerState g_MaterialSampler : register(s0, space1);

float4 main(PS_INPUT input, bool frontFace : SV_IsFrontFace) : SV_TARGET
{
    // 1. 화면 해상도 조회 및 화면 UV 계산
    float width, height;
    g_SceneColor.GetDimensions(width, height);
    float2 screenUV = input.Position.xy / float2(width, height);

    // Use the mesh's moving wave normal. Only an authored normal map adds small ripples.
    const float3 N = normalize(input.Normal);
    const float3 T = normalize(input.Tangent - dot(input.Tangent, N) * N);
    const float3x3 TBN = float3x3(T, cross(N, T), N);
    const float time = commonData.Time;
    const float2 worldUV = input.WorldPos.xz;
    float3 worldNormal = N;
    if (WATER_MICRO_NORMALS && (gMaterial.materialFlags & 0x02u) != 0u)
    {
        const float3 ripple = SampleWaveNormal(g_NormalMap, g_MaterialSampler, worldUV, time,
            IsBC5MaterialTexture(gMaterial.materialFlags, 1u));
        worldNormal = normalize(lerp(N, mul(ripple, TBN), 0.35f));
    }

    // 시선 벡터 (카메라 -> 수면)
    float3 V = normalize(commonData.CameraPos - input.WorldPos);
    if (dot(worldNormal, V) < 0.0f)
        worldNormal = -worldNormal;

    // 3. Depth Fade: 파도 표면과 뒤쪽 불투명 지형/물체 간의 수심(Optical Depth) 계산
    float4 bgPosSample = ReadWaterBackground(g_ScenePosition, screenUV);
    const bool hasBackground = HasWaterBackground(bgPosSample);

    float waterDist = length(input.WorldPos - commonData.CameraPos);
    float bgDist = hasBackground ? length(bgPosSample.xyz - commonData.CameraPos) : (waterDist + 50.0f);

    // 깊이 역전(바닥 관통 시) 안전장치
    bool isOccludedByForeground = hasBackground && (bgDist < waterDist - 0.02f);
    float waterDepth = isOccludedByForeground ? 0.0f : max(0.0f, bgDist - waterDist);

    float fadeDistance = (gMaterial.ao > 0.01f) ? (gMaterial.ao * 3.5f) : 3.0f;
    float depthFactor = saturate(waterDepth / fadeDistance);

    // 4. 뷰 공간 법선 기반 굴절 오프셋
    float3 viewNormal = mul((float3x3)commonData.View, worldNormal);
    float refractionStrength = 0.02f * (1.0f - depthFactor * 0.35f);
    float2 uvOffset = float2(viewNormal.x, -viewNormal.y) * refractionStrength;
    float2 refractedUV = clamp(screenUV + uvOffset, float2(0.001f, 0.001f), float2(0.999f, 0.999f));

    // 물 앞쪽 물체의 고스트 아티팩트 방지
    const float4 refractedBottom = ResolveWaterRefraction(g_ScenePosition, screenUV, bgPosSample,
        commonData.CameraPos, waterDist, refractedUV);

    // 5. 굴절된 배경 씬 컬러 샘플링
    float3 sceneColor = g_SceneColor.Sample(g_PassSampler, refractedUV).rgb;
    const float3 causticColor = ApplyWaterCaustics(sceneColor, refractedBottom, input.WorldPos.y, commonData.CameraPos, time);
    const float foamNoise = WaterFoamPattern(worldUV, 4.0f, time);

    if (isOccludedByForeground || !WaterVisibleFace(frontFace, input.RestWaterLevel))
        discard;

    // 6. 맑은 투과 및 수심별 색상 그라데이션 (Beer-Lambert 모델)
    float3 shallowTint = gMaterial.baseColor.rgb;
    if (dot(shallowTint, shallowTint) < 0.001f)
        shallowTint = float3(0.85f, 0.96f, 0.98f);

    float3 deepColor = gMaterial.emissiveColor;
    if (dot(deepColor, deepColor) < 0.001f)
        deepColor = float3(0.015f, 0.10f, 0.28f);

    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);
    const float3 ambientScale = WaterAmbientScale(legacyZenith);
    const float3 tintedRefraction = causticColor * shallowTint;
    float3 waterBodyColor = lerp(tintedRefraction, deepColor * ambientScale, depthFactor);

     // 7. 파도 마루(Wave Crest Whitecap) 거품 노이즈도 월드 좌표 기반으로 변경
    float crestFoam = saturate((1.0f - N.y) * 3.5f - 0.6f);
    float totalFoam = crestFoam * foamNoise * 0.6f;

    // 해안선 초미세 림 거품 (4cm 이하 접촉선)
    float shorelineDist = 0.05f;
    if (WATER_FOAM && waterDepth < shorelineDist && waterDepth > 0.001f)
    {
        float shorelineT = saturate(1.0f - waterDepth / shorelineDist);
        totalFoam = max(totalFoam, shorelineT * 0.45f);
    }

    if (totalFoam > 0.01f)
    {
        float3 foamColor = float3(0.95f, 0.98f, 1.0f);
        waterBodyColor = lerp(waterBodyColor, foamColor * ambientScale, totalFoam);
    }

    // 8. Schlick Fresnel 반사율 계산 (물 IOR 1.333 -> F0 = 0.02)
    float NdotV = saturate(dot(worldNormal, V));
    float F0 = 0.02f;
    float fresnel = F0 + (1.0f - F0) * pow(1.0f - NdotV, 5.0f);

    const float3 reflection = SampleWaterSky(reflect(-V, worldNormal), max(gMaterial.roughness, 0.04f), legacyZenith);
    const float reflectionWeight = fresnel * 0.4f;
    const float3 finalColor = lerp(waterBodyColor, reflection, reflectionWeight) + WaterDirectGlints(worldNormal, V, 96.0f) * 0.28f;
    const float surfaceWeight = 1.0f - (1.0f - depthFactor) * (1.0f - totalFoam) * (1.0f - reflectionWeight);
    return float4(ApplyWaterAtmosphere(finalColor, input.WorldPos, commonData.CameraPos, surfaceWeight,
        tintedRefraction), 1.0f);
}
