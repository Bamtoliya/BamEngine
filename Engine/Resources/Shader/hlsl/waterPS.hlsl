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

// Slot 20 (t4, space3): SceneDepthCopy (D32_FLOAT 불투명 깊이 → 월드 위치 복원)
Texture2D<float> g_SceneDepth : register(t4, space3);

// Material Textures: Detail Noise (Space 1, t0: R=Foam, G=Caustics) & Water Ripple Normal Map (Space 1, t1)
Texture2D g_DetailNoiseMap : register(t0, space1);
Texture2D g_NormalMap : register(t1, space1);
SamplerState g_MaterialSampler : register(s0, space1);

float4 main(PS_INPUT input) : SV_TARGET
{
    // 1. 화면 해상도 조회 및 화면 UV 계산
    float width, height;
    g_SceneColor.GetDimensions(width, height);
    float2 screenUV = input.Position.xy / float2(width, height);

    // 2. 시간 기반 유기적 잔물결 계산 (월드 공간 XZ 기준 타일링)
    float time = commonData.Time;
    float waveSpeed = 0.55f;
    float waveScale = 0.42f;
    float2 worldUV = input.WorldPos.xz;
    float2 uv1 = worldUV * waveScale;
    float2 uv2 = worldUV * (waveScale * 1.63f);

    float3 N = normalize(input.Normal);
    float3 T = normalize(input.Tangent - dot(input.Tangent, N) * N);
    float3 B = cross(N, T);
    float3x3 TBN = float3x3(T, B, N);

    float3 waveNormalTangent;
    const bool useFlow = (input.Color.a < 0.5f);
    const float2 flowDir = useFlow ? normalize(input.Color.rg * 2.0f - 1.0f + float2(1e-5f, 0.0f)) : float2(0.0f, 0.0f);
    const float flowSpeed = useFlow ? (input.Color.b * 4.0f) : 0.0f;

    const float2 windRaw = commonData.FoliageWind.DirectionSpeedStrength.xy;
    const float windLen = length(windRaw);
    const float2 windDir = windLen > 1e-4f ? (windRaw / windLen) : normalize(float2(0.8f, 0.6f));
    const float2 windPerp = float2(-windDir.y, windDir.x);

    if (!WATER_MICRO_NORMALS)
        waveNormalTangent = float3(0.0f, 0.0f, 1.0f);
    else if ((gMaterial.materialFlags & 0x02u) != 0u) // FLAG_HAS_NORMAL_MAP
    {
        const bool isBC5 = IsBC5MaterialTexture(gMaterial.materialFlags, 1u);
        if (useFlow)
        {
            const float phase0 = frac(time * 0.35f);
            const float phase1 = frac(time * 0.35f + 0.5f);
            const float flowBlend = abs(phase0 * 2.0f - 1.0f);
            const float3 n1 = DecodeTangentNormal(g_NormalMap.Sample(g_MaterialSampler, uv1 - flowDir * (phase0 * flowSpeed)).xyz, isBC5);
            const float3 n2 = DecodeTangentNormal(g_NormalMap.Sample(g_MaterialSampler, uv1 - flowDir * (phase1 * flowSpeed)).xyz, isBC5);
            waveNormalTangent = normalize(lerp(n1, n2, flowBlend));
        }
        else
        {
            const float2 dir1 = windDir * 0.94f - windPerp * 0.34f;
            const float2 dir2 = windDir * 0.90f + windPerp * 0.44f;
            const float windRate = max(commonData.FoliageWind.DirectionSpeedStrength.z * 0.008f, 0.035f) * waveSpeed;
            float2 scrollUV1 = uv1 - dir1 * (time * windRate);
            float2 scrollUV2 = uv2 - dir2 * (time * windRate * 0.85f);
            const float3 n1 = DecodeTangentNormal(g_NormalMap.Sample(g_MaterialSampler, scrollUV1).xyz, isBC5);
            const float3 n2 = DecodeTangentNormal(g_NormalMap.Sample(g_MaterialSampler, scrollUV2).xyz, isBC5);
            waveNormalTangent = normalize(float3(n1.xy + n2.xy, n1.z * n2.z));
        }
    }
    else
    {
        // 서로 비조화 각도와 위상 왜곡을 써서 삼각함수 격자(땡땡이) 무늬를 제거한 잔잔한 물결 (+windDir 방향 전진)
        float2 dir1 = windDir * 0.951f - windPerp * 0.309f; // -18°
        float2 dir2 = windDir * 0.914f + windPerp * 0.407f; // +24°
        float2 dir3 = windDir * 0.743f + windPerp * 0.669f; // +42°

        const float2 flowShift = useFlow ? (-flowDir * (time * flowSpeed * 0.45f)) : float2(0.0f, 0.0f);
        const float2 fuv1 = uv1 + flowShift;
        const float2 fuv2 = uv2 + flowShift * 1.23f;

        float t = time * waveSpeed;
        float warp = sin(dot(fuv1, windPerp) * 2.1f - t * 0.7f) * 0.65f;
        float p1 = dot(fuv1, dir1) * 4.3f + warp - t * 1.0f;
        float p2 = dot(fuv1, dir2) * 6.7f - warp * 0.8f - t * 1.17f;
        float p3 = dot(fuv2, dir3) * 9.1f - t * 0.91f;

        const float3 waves = float3(WaterFilteredCos(p1), WaterFilteredCos(p2), WaterFilteredCos(p3));
        float dHdx = waves.x * dir1.x * 0.032f + waves.y * dir2.x * 0.024f + waves.z * dir3.x * 0.018f;
        float dHdy = waves.x * dir1.y * 0.032f + waves.y * dir2.y * 0.024f + waves.z * dir3.y * 0.018f;
        waveNormalTangent = normalize(float3(-dHdx, -dHdy, 1.0f));
    }

    const float waterDistPre = length(input.WorldPos - commonData.CameraPos);
    const float rippleDistFade = 1.0f - smoothstep(25.0f, 95.0f, waterDistPre);
    waveNormalTangent = normalize(lerp(float3(0.0f, 0.0f, 1.0f), waveNormalTangent, rippleDistFade * 0.48f));
    float3 worldNormal = normalize(mul(waveNormalTangent, TBN));

    // 시선 벡터 (카메라 -> 수면)
    float3 V = normalize(commonData.CameraPos - input.WorldPos);
    if (dot(worldNormal, V) < 0.0f)
        worldNormal = -worldNormal;

    // 3. Depth Fade: 수면과 뒤쪽 불투명 지형/물체 간의 수심(Optical / Vertical Depth) 계산
    const float fadeDistance = (gMaterial.ao > 0.01f) ? (gMaterial.ao * 3.5f) : 3.0f;
    const WaterDepthSample depth = EvaluateWaterDepth(g_SceneDepth, screenUV, input.WorldPos, commonData.CameraPos, fadeDistance);
    const float4 bgPosSample = depth.BackgroundPosition;
    const float waterDist = depth.WaterDistance;
    const bool isOccludedByForeground = depth.IsOccluded;
    const float depthFactor = depth.DepthFactor;

    // 4. 뷰 공간 법선 기반 굴절 오프셋
    float3 viewNormal = mul((float3x3)commonData.View, worldNormal);
    float refractionStrength = 0.030f * (1.0f - depthFactor * 0.35f);
    float2 uvOffset = float2(viewNormal.x, -viewNormal.y) * refractionStrength;
    float2 refractedUV = clamp(screenUV + uvOffset, float2(0.001f, 0.001f), float2(0.999f, 0.999f));

    // 물 앞쪽 물체의 고스트 아티팩트 방지: 굴절 샘플이 수면보다 앞쪽이면 왜곡 취소
    const float4 refractedBottom = ResolveWaterRefraction(g_SceneDepth, screenUV, bgPosSample,
        commonData.CameraPos, waterDist, refractedUV);

    // 5. 굴절된 배경 씬 컬러 샘플링
    float3 sceneColor = g_SceneColor.Sample(g_PassSampler, refractedUV).rgb;
    float3 causticColor = ApplyWaterCaustics(sceneColor, refractedBottom, input.WorldPos.y, commonData.CameraPos, time);
    float foamNoise = WaterFoamPattern(worldUV, 6.0f, time);
    if ((gMaterial.materialFlags & 0x01u) != 0u)
    {
        const float f1 = g_DetailNoiseMap.Sample(g_MaterialSampler, worldUV * 0.22f + float2(0.03f, -0.02f) * time).r;
        const float f2 = g_DetailNoiseMap.Sample(g_MaterialSampler, worldUV * 0.47f + float2(-0.02f, 0.035f) * time).r;
        foamNoise = saturate(f1 * f2 * 1.6f);

        if (WATER_CAUSTICS && HasWaterBackground(refractedBottom) && commonData.CameraPos.y > input.WorldPos.y)
        {
            const float cDepth = input.WorldPos.y - refractedBottom.y;
            if (cDepth > 0.05f && cDepth < 3.5f)
            {
                const float2 cUV = refractedBottom.xz * 0.18f;
                const float c1 = g_DetailNoiseMap.Sample(g_MaterialSampler, cUV + float2(0.04f, 0.02f) * time).g;
                const float c2 = g_DetailNoiseMap.Sample(g_MaterialSampler, cUV * 1.37f - float2(0.025f, 0.035f) * time).g;
                const float cPattern = pow(saturate(min(c1, c2) * 1.35f), 3.0f);
                const float cFade = (1.0f - smoothstep(0.5f, 3.5f, cDepth)) * (1.0f - smoothstep(35.0f, 80.0f, length(refractedBottom.xyz - commonData.CameraPos)));
                causticColor = sceneColor * (1.0f + waterLighting.SunColor * (cPattern * cFade * 0.45f));
            }
        }
    }

    // 만약 바닥 평면 아래로 파묻힌 관통 영역(bgDist < waterDist)이라면:
    // 하얗게 칠하지 않고 배경 씬 컬러를 그대로 통과시켜 하얗게 새는 현상을 원천 방어
    if (isOccludedByForeground)
    {
        return float4(sceneColor, 1.0f);
    }

    // 6. 수심별 볼륨감 및 색상 그라데이션 (얕은 곳 투과 + 깊은 곳 묵직한 네이비 흡수)
    float3 shallowTint = gMaterial.baseColor.rgb;
    if (dot(shallowTint, shallowTint) < 0.001f)
        shallowTint = float3(0.86f, 0.96f, 0.98f);

    float3 deepColor = gMaterial.emissiveColor;
    if (dot(deepColor, deepColor) < 0.001f)
        deepColor = float3(0.02f, 0.12f, 0.30f);

    const float3 legacyZenith = float3(0.65f, 0.78f, 0.92f);
    const float3 ambientScale = WaterAmbientScale(legacyZenith);
    const float3 tintedRefraction = causticColor * shallowTint;
    float3 waterBodyColor = lerp(tintedRefraction, deepColor * ambientScale, depthFactor);

    // 7. 해안선 접촉 거품 (상향 수면 윗면에서만 수직 수심 기준으로 얇게 발생)
    float isTopSurface = saturate((N.y - 0.4f) * 2.5f);
    float foamWeight = 0.0f;
    float foamDist = 0.08f;
    if (WATER_FOAM && isTopSurface > 0.05f && depth.VerticalDepth < foamDist && depth.VerticalDepth > 0.001f)
    {
        float foamT = saturate(1.0f - depth.VerticalDepth / foamDist);
        float3 foamColor = float3(0.92f, 0.96f, 1.0f);
        foamWeight = foamT * foamNoise * 0.35f * isTopSurface;
        waterBodyColor = lerp(waterBodyColor, foamColor * ambientScale, foamWeight);
    }

    // 8. Schlick Fresnel 반사율 (물 IOR 1.333 -> F0 = 0.02, 수평선/사선 각도에서 짙은 하늘 반사)
    float NdotV = saturate(dot(worldNormal, V));
    float F0 = 0.02f;
    float fresnel = F0 + (1.0f - F0) * pow(1.0f - NdotV, 5.0f);

    const float3 reflection = SampleWaterSky(reflect(-V, worldNormal), max(gMaterial.roughness, 0.04f), legacyZenith);
    const float reflectionWeight = saturate(fresnel * 0.92f);
    const float3 glints = WaterDirectGlints(worldNormal, V) * (0.6f * isTopSurface);
    const float3 finalColor = lerp(waterBodyColor, reflection, reflectionWeight) + glints;
    const float shorelineAlpha = WaterShorelineAlpha(depth, 0.14f);
    const float surfaceWeight = (1.0f - (1.0f - depthFactor) * (1.0f - foamWeight) * (1.0f - reflectionWeight)) * shorelineAlpha;
    return float4(ApplyWaterAtmosphere(finalColor, input.WorldPos, commonData.CameraPos, surfaceWeight,
        tintedRefraction), 1.0f);
}
