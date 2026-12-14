// 새 물 경로(WaterRenderingRebuildPlan R1) 픽셀 셰이더. 기존 waterPS·oceanPS·wavePS와 나란히 비교하기 위한 기초다.
// 굴절된 바닥 × 채널별 Beer-Lambert 투과 + 단일 산란 + 프레넬 하늘 반사 + GGX 태양 정반사.
// 거품·커스틱·잔물결 노멀·수중 시점은 아직 없다(R2·R4·R5).
#include "common.hlsli"
#include "waterSurface.hlsli"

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

// 앞 64바이트는 C++ MaterialConstants. 64부터는 WaterSurfaceMaterial의 m_BufferLayout과 같은 순서다.
struct WaterSurfaceConstants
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
    float3 absorption;         // 64: 채널별 흡수 계수(1/m)
    float backscattering;      // 76: 후방 산란 계수(1/m). 맑은 바다 약 0.002, 탁한 물일수록 크다
    float3 scatterTint;        // 80: 산란색 배율. 1이면 물리값 그대로, 스타일라이즈 조정용
    float refractionStrength;  // 92: 굴절 화면 오프셋 배율
};

// 진단용(셰이더 핫 리로드로 바꿔 캡처): 0 정상, 1 반사 항만, 2 물 몸체(투과+산란)만, 3 반사를 큐브맵 대신 장면 하늘색 그라데이션으로,
// 4 바인딩 확인(빨강: 반사 큐브맵 있음, 초록: 대기 원근 LUT 있음, 파랑: 장면 조명 있음).
static const uint WATER_SURFACE_DEBUG = 0u;

ConstantBuffer<WaterSurfaceConstants> gMaterial : register(b0, space3);

Texture2D g_SceneColor : register(t0, space3);
Texture2D g_ScenePosition : register(t4, space3);

float4 main(PS_INPUT input, bool frontFace : SV_IsFrontFace) : SV_TARGET
{
    if (WATER_SURFACE_DEBUG == 4u)
        return float4(waterLighting.HasPrefilteredMap != 0u ? 1.0f : 0.0f, waterLighting.Aerial.Enabled != 0u ? 1.0f : 0.0f,
            waterLighting.HasSceneLighting != 0u ? 1.0f : 0.0f, 1.0f);
    float width, height;
    g_SceneColor.GetDimensions(width, height);
    const float2 screenUV = input.Position.xy / float2(width, height);
    const float3 V = normalize(commonData.CameraPos - input.WorldPos);
    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);

    float3 N = EvaluateWaterSurfaceNormal(input.Normal, input.RestXZ, input.WaveShading.x, input.WaveShading.y > 0.0f);
    // 시선과 등진 파도 사면은 뒤집지 않고 시선 쪽으로 살짝 굽힌다. 뒤집으면 반사가 엉뚱한 방향으로 튄다.
    const float nDotV = dot(N, V);
    if (nDotV < 0.02f)
        N = normalize(N + V * (0.02f - nDotV));

    // 시선이 물속을 지나는 길이. 배경이 없으면(하늘·먼 바다) 충분히 깊은 물로 본다.
    const WaterDepthSample depth = EvaluateWaterDepth(g_ScenePosition, screenUV, input.WorldPos, commonData.CameraPos, 1.0f);
    const float3 absorption = max(gMaterial.absorption, 0.0f);
    const float backscattering = max(gMaterial.backscattering, 0.0f);

    // 굴절: 얕은 곳은 거의 휘지 않고 깊을수록 오프셋이 커진다. 앞쪽 물체가 끼어들면 원래 UV로 되돌린다.
    const float3 viewNormal = mul((float3x3)commonData.View, N);
    const float offsetScale = gMaterial.refractionStrength * saturate(depth.OpticalDepth * 0.5f);
    float2 refractedUV = clamp(screenUV + float2(viewNormal.x, -viewNormal.y) * offsetScale, 0.001f, 0.999f);
    const float4 refractedBottom = ResolveWaterRefraction(g_ScenePosition, screenUV, depth.BackgroundPosition,
        commonData.CameraPos, depth.WaterDistance, refractedUV);
    const float pathLength = HasWaterBackground(refractedBottom)
        ? max(0.0f, length(refractedBottom.xyz - commonData.CameraPos) - depth.WaterDistance)
        : depth.OpticalDepth;
    if (depth.IsOccluded || !WaterVisibleFace(frontFace, input.RestWaterLevel))
        discard;

    const float3 transmittance = WaterTransmittance(absorption + backscattering, pathLength);
    const float3 sceneColor = g_SceneColor.Sample(g_PassSampler, refractedUV).rgb;
    const float3 transmitted = sceneColor * transmittance;
    const float3 body = transmitted + WaterInscatter(absorption, backscattering, transmittance, legacyZenith) * max(gMaterial.scatterTint, 0.0f);

    const float roughness = clamp(gMaterial.roughness, 0.02f, 1.0f);
    const float fresnel = WaterFresnel(dot(N, V));
    // 수평선 아래로 향한 반사는 맞은편 파도, 즉 깊은 바다 자신을 비춘다. 하늘 큐브맵 아래 반구나 수평선 띠 대신
    // 무한 수심의 물 색(투과 0인 산란)으로 섞는다.
    // shortcut: 맞은편 파도의 실제 기울기·하이라이트는 없음, 화면 공간 반사가 생기면 그것으로 바꾼다.
    const float3 reflectionDir = reflect(-V, N);
    const float3 skyDir = normalize(float3(reflectionDir.x, max(reflectionDir.y, 0.0f), reflectionDir.z) + float3(0.0f, 1.0e-3f, 0.0f));
    const float3 deepWater = WaterInscatter(absorption, backscattering, 0.0f, legacyZenith) * max(gMaterial.scatterTint, 0.0f);
    float3 sky = SampleWaterSky(skyDir, roughness, legacyZenith);
    if (WATER_SURFACE_DEBUG == 3u && waterLighting.HasSceneLighting != 0u)
        sky = lerp(waterLighting.SkyHorizon, waterLighting.SkyZenith, skyDir.y) * waterLighting.IBLIntensity;
    const float3 reflection = lerp(sky, deepWater, smoothstep(0.0f, 0.15f, -reflectionDir.y));
    if (WATER_SURFACE_DEBUG == 1u)
        return float4(reflection * fresnel, 1.0f);
    if (WATER_SURFACE_DEBUG == 2u)
        return float4(body * (1.0f - fresnel), 1.0f);
    const float3 color = lerp(body, reflection, fresnel) + WaterSunSpecular(N, V, roughness);

    // 굴절된 장면색에는 이미 대기·안개가 들어 있으므로 그 몫(투과분)은 다시 적용하지 않는다.
    // ApplyWaterAtmosphere는 넘긴 값에 (1 - surfaceWeight)를 곱해 이미 대기가 적용된 몫으로 본다. 그 몫이 transmitted × (1 - fresnel)이 되게 나눠 넘긴다.
    const float meanTransmittance = dot(transmittance, 1.0f / 3.0f);
    const float surfaceWeight = 1.0f - (1.0f - fresnel) * meanTransmittance;
    return float4(ApplyWaterAtmosphere(color, input.WorldPos, commonData.CameraPos, surfaceWeight,
        transmitted / max(meanTransmittance, 1.0e-4f)), 1.0f);
}
