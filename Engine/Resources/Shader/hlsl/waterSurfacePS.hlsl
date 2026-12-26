// 새 물 경로(WaterRenderingRebuildPlan R1) 픽셀 셰이더. 기존 waterPS·oceanPS·wavePS와 나란히 비교하기 위한 기초다.
// 굴절된 바닥 × 채널별 Beer-Lambert 투과 + 단일 산란 + 프레넬 하늘 반사 + GGX 태양 정반사.
// 잔물결은 같은 스펙트럼의 고주파 대역(R2b), 수심 광학(R3), 거품·커스틱(R5, 커스틱은 잔물결 곡률로 계산), 물속에서 본 수면(R4a: 스넬 창·전반사, R4d: 전반사 바닥 반사).
#include "common.hlsli"
#include "waterSurface.hlsli"
#include "unifiedWater.hlsli"
#include "rainRipples.hlsli"
#include "weatherOcclusion.hlsli"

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
    nointerpolation float3 WaveShading : TEXCOORD8; // z: 0 열린 수면, 1 닫힌 볼륨 옆면, 2 닫힌 볼륨 수면(R6b)
    float2 RestXZ : TEXCOORD9;
    float WaveScale : TEXCOORD10; // 수심 감쇠 파도 진폭 배율(R6c-3)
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
    float refractionStrength;  // 92: 굴절 정도. 굴절률 1 + 0.333 × 값: 1 실제 물, 0 꺾이지 않음, 1 초과는 과장
    float rippleStrength;      // 96: 잔물결·표현 밖 물결의 기울기 배율. 1이면 바람 스펙트럼 그대로
    float foamStrength;        // 100: 거품 덮임 배율(마루 접힘 + 얕은 곳). 0이면 거품 없음
    float shoreFoamWidth;      // 104: 해안·물체 접촉 거품이 생기는 수심(m)
    float causticStrength;     // 108: 커스틱 대비 배율. 1이면 잔물결 곡률 그대로
};

// 진단용(셰이더 핫 리로드로 바꿔 캡처): 0 정상, 1 반사 항만, 2 물 몸체(투과+산란)만, 3 반사를 큐브맵 대신 장면 하늘색 그라데이션으로,
// 4 바인딩 확인(빨강: 반사 큐브맵 있음, 초록: 대기 원근 LUT 있음, 파랑: 장면 조명 있음),
// 5 항적 높이장(B1): 빨강 솟음·파랑 꺼짐(√ 눈금이라 약한 파도 보인다, 3 cm에서 포화), 초록 5 mm 간격 등고선(1 mm 미만은 생략),
//   어두운 회색 = 항적 버퍼 없음(원천 없음·커널 검사 실패·셰이더 없음).
static const uint WATER_SURFACE_DEBUG = 0u;

ConstantBuffer<WaterSurfaceConstants> gMaterial : register(b0, space3);

Texture2D g_SceneColor : register(t0, space3);
Texture2D<float> g_SceneDepth : register(t4, space3);
#if defined(_DX12_) || defined(__spirv__)
// 거품 지속성 버퍼(R5c-1, waterFoamHistoryCS). r = 정지 좌표 텍셀의 마루 접힘 이력(진폭 배율 1 기준), g = 항적 덮임(R5c-3).
Texture2D<float4> g_WaterFoamHistory : register(t15, space3);
#endif

// Phase L6: 격자 축 정렬 및 미분 불연속(사각형 타일/등고선 접힘)을 원천 차단하는 C2 Quintic 보간 + 회전 FBM 노이즈
float PlungeHash21(float2 p)
{
    return WaterOrganicHash21(p + float2(17.0f, 31.0f));
}

float PlungeSmoothNoise(float2 p)
{
    float2 i = floor(p);
    float2 u = frac(p);
    // C2-continuous quintic Hermite curve: 1차·2차 도함수가 격자 경계에서 모두 0
    float2 f = u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f);
    float a = PlungeHash21(i);
    float b = PlungeHash21(i + float2(1.0f, 0.0f));
    float c = PlungeHash21(i + float2(0.0f, 1.0f));
    float d = PlungeHash21(i + float2(1.0f, 1.0f));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float PlungeRotatedFbm(float2 p, float t, out float outFine)
{
    static const float2x2 kRot = float2x2(0.80f, -0.60f, 0.60f, 0.80f);
    // 완만한 1단 회전 워프(접힘 줄무늬 0%) + 4-옥타브 회전 FBM
    float2 q = float2(
        PlungeSmoothNoise(p * 0.85f + float2(0.16f, -0.12f) * t),
        PlungeSmoothNoise(mul(kRot, p * 0.85f) + float2(-0.14f, 0.19f) * t + float2(5.2f, 1.3f)));
    float2 wp = p + (q - 0.5f) * 0.55f;

    float2 p0 = wp * 1.45f + float2(0.20f, -0.15f) * t;
    float2 p1 = mul(kRot, wp * 2.95f) + float2(-0.28f, 0.22f) * t + float2(7.1f, 3.4f);
    float2 p2 = mul(kRot, p1 * 1.95f) + float2(0.35f, 0.26f) * t + float2(13.7f, 9.2f);
    float2 p3 = mul(kRot, p2 * 1.90f) - float2(0.42f, -0.31f) * t + float2(3.9f, 17.5f);

    float n0 = PlungeSmoothNoise(p0);
    float n1 = PlungeSmoothNoise(p1);
    float n2 = PlungeSmoothNoise(p2);
    float n3 = PlungeSmoothNoise(p3);
    outFine = n2 * 0.60f + n3 * 0.40f;
    return n0 * 0.46f + n1 * 0.28f + n2 * 0.16f + n3 * 0.10f;
}

// 이 물 입자(정지 XZ)의 마루 접힘 이력(x)과 항적 덮임(y)을 쌍선형으로 읽는다. 버퍼 가장자리 8 m에서 0으로 줄여 순간값과 이어 붙인다.
// 버퍼가 없거나(DX12 외, 파도·항적 없음) 파도 시각이 버퍼와 다르면(CustomData.w 고정 시각) 0이다.
float2 WaterFoamHistorySample(float2 restXZ, float waveTime)
{
#if defined(_DX12_) || defined(__spirv__)
    const float4 history = waterLighting.FoamHistory;
    if (history.z <= 0.0f || abs(waveTime - history.w) > 0.05f)
        return 0.0f.xx;
    const float2 local = (restXZ - history.xy) / history.z;
    const float edge = min(min(local.x, 1.0f - local.x), min(local.y, 1.0f - local.y)) * history.z;
    if (edge <= 0.0f)
        return 0.0f.xx;
    uint width, height;
    g_WaterFoamHistory.GetDimensions(width, height);
    const float2 p = local * float2(width, height) - 0.5f;
    const float2 f = frac(p);
    const int2 base = int2(floor(p));
    const int2 last = int2(width, height) - 1;
    const float2 a = g_WaterFoamHistory.Load(int3(clamp(base, 0, last), 0)).rg;
    const float2 b = g_WaterFoamHistory.Load(int3(clamp(base + int2(1, 0), 0, last), 0)).rg;
    const float2 c = g_WaterFoamHistory.Load(int3(clamp(base + int2(0, 1), 0, last), 0)).rg;
    const float2 d = g_WaterFoamHistory.Load(int3(clamp(base + int2(1, 1), 0, last), 0)).rg;
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y) * saturate(edge / 8.0f);
#else
    return 0.0f.xx;
#endif
}

// 물속에서 올려다본 수면(R4a). 물 쪽 법선 −N으로 보고, 공기 쪽 굴절 방향 t가 없으면(입사각 48.6° 밖) 전반사다.
// 투과(스넬 창): 하늘 반구 전체가 약 97° 원뿔 안으로 모이므로 t 방향 하늘을 읽는다. t 방향에 수면 위 물체가 화면에 있으면 그 장면색을 쓴다.
//   밀한 매질로 들어오며 복사휘도가 η²배가 되고, 프레넬은 공기 쪽 각도로 계산한다(Schlick은 큰 쪽 각도를 써야 한다).
// 반사·전반사: 물속을 비춘다(R4d 화면 공간 반사, WaterUndersideReflection). 못 찾으면 무한 수심의 물 몸체 색(위로 올라오는 산란광)이다.
// 거품: 아래에서는 반사하지 않은 몫(1 − 반사율)이 흩어져 내려오는 흰 막으로 보인다.
// 카메라와 수면 사이 물의 감쇠·산란은 여기서 하지 않는다. 수중 후처리(R4b)가 맡는다.

// 반사 시선 위 점 p를 화면에 투영해 그 화면 위치의 장면 위치를 읽는다. behind > 0이면 p가 장면 표면 뒤다(같은 카메라 시선 위 거리 차).
// 화면 밖이거나 카메라 뒤면 false.
bool WaterProjectReflection(float3 p, out float2 uv, out float4 hit, out float behind)
{
    uv = 0.0f;
    hit = 0.0f;
    behind = -1.0f;
    const float4 clip = mul(commonData.ViewProjection, float4(p, 1.0f));
    if (clip.w <= 1.0e-4f)
        return false;
    uv = clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
    if (any(uv <= 0.0f) || any(uv >= 1.0f))
        return false;
    hit = ReadWaterBackground(g_SceneDepth, uv);
    if (HasWaterBackground(hit))
        behind = length(p - commonData.CameraPos) - length(hit.xyz - commonData.CameraPos);
    return true;
}

// 수면 위 반사 투영(U1-2): 로컬 수면 접평면(waterOriginPos, waterPlaneGradXZ) 및 정지 호수면(standingLakeY) 아래에 있는
// 수중 강바닥·호수바닥 픽셀은 아직 수면 위 육지 장애물에 닿지 않은 열린 수면 구간으로 취급(behind = -1)하여
// 비스듬한 반사 광선이 호수·강을 건너편 육지 절벽·바위·침엽수까지 자연스럽게 통과하게 한다.
bool WaterProjectAboveWaterReflection(float3 p, float3 waterOriginPos, float2 waterPlaneGradXZ, float standingLakeY,
    out float2 uv, out float4 hit, out float behind, out float minAboveYAtHit)
{
    uv = 0.0f;
    hit = 0.0f;
    behind = -1.0f;
    minAboveYAtHit = waterOriginPos.y + 0.08f;
    const float4 clip = mul(commonData.ViewProjection, float4(p, 1.0f));
    if (clip.w <= 1.0e-4f)
        return false;
    uv = clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
    if (any(uv <= 0.0f) || any(uv >= 1.0f))
        return false;
    hit = ReadWaterBackground(g_SceneDepth, uv);
    if (HasWaterBackground(hit))
    {
        const float projectedWaterY = clamp(
            waterOriginPos.y + dot(hit.xz - waterOriginPos.xz, waterPlaneGradXZ),
            standingLakeY,
            waterOriginPos.y + 2.5f);
        minAboveYAtHit = max(standingLakeY, projectedWaterY) + 0.08f;
        if (hit.y > minAboveYAtHit)
            behind = length(p - commonData.CameraPos) - length(hit.xyz - commonData.CameraPos);
    }
    return true;
}

// 수면 위에서 바라본 화면 공간 육지 반사(U1-2): 수중 바닥 오히트를 원천 배제하고, 비스듬한 그레이징 각도에서
// 호수·강 너머 절벽, 침엽수, 수변 바위를 40단계 비선형 행진 + 화면 경계 클리핑 + 5회 이분 탐색으로 선명하고 안정되게 추적한다.
float3 WaterAboveSurfaceReflection(float3 reflectionDir, float3 worldPos, float2 waterPlaneGradXZ, float standingLakeY,
    float roughness, out float outConfidence)
{
    outConfidence = 0.0f;
    const float roughnessFade = 1.0f - smoothstep(0.32f, 0.78f, roughness);
    if (roughnessFade <= 0.001f || reflectionDir.y < -0.02f)
        return 0.0f.xxx;

    const float camDist = length(worldPos - commonData.CameraPos);
    const float maxReach = clamp(camDist * 3.4f + 75.0f, 85.0f, 260.0f);
    const float3 startPos = worldPos + float3(0.0f, 0.04f, 0.0f);
    float previous = 0.0f;

    [loop] for (int i = 1; i <= 40; ++i)
    {
        const float s = (float)i / 40.0f;
        float t = maxReach * (0.10f * s + 0.90f * s * s);
        float2 uv;
        float4 hit;
        float behind;
        float minAboveYAtHit;
        bool projected = WaterProjectAboveWaterReflection(startPos + reflectionDir * t, worldPos, waterPlaneGradXZ, standingLakeY, uv, hit, behind, minAboveYAtHit);
        if (!projected)
        {
            // 광선이 한 스텝에서 화면 상단 밖으로 건너뛴 경우 [previous, t] 구간을 이분 클리핑해 화면 상단 지형 절벽 교차를 회수한다.
            if (i <= 1)
                break;
            float inLo = previous;
            float outHi = t;
            bool foundIn = false;
            [unroll] for (int c = 0; c < 4; ++c)
            {
                const float mid = 0.5f * (inLo + outHi);
                float2 cUV;
                float4 cHit;
                float cBehind;
                float cMinAboveY;
                if (WaterProjectAboveWaterReflection(startPos + reflectionDir * mid, worldPos, waterPlaneGradXZ, standingLakeY, cUV, cHit, cBehind, cMinAboveY))
                {
                    inLo = mid;
                    uv = cUV;
                    hit = cHit;
                    behind = cBehind;
                    minAboveYAtHit = cMinAboveY;
                    foundIn = true;
                }
                else
                {
                    outHi = mid;
                }
            }
            if (!foundIn || behind <= 0.0f)
                break;
            t = inLo;
        }
        if (behind > 0.0f)
        {
            float lo = previous;
            float hi = t;
            [unroll] for (int k = 0; k < 5; ++k)
            {
                const float mid = 0.5f * (lo + hi);
                float2 midUV;
                float4 midHit;
                float midBehind;
                float midMinAboveY;
                WaterProjectAboveWaterReflection(startPos + reflectionDir * mid, worldPos, waterPlaneGradXZ, standingLakeY, midUV, midHit, midBehind, midMinAboveY);
                if (midBehind > 0.0f)
                {
                    hi = mid;
                    uv = midUV;
                    hit = midHit;
                    behind = midBehind;
                    minAboveYAtHit = midMinAboveY;
                }
                else
                {
                    lo = mid;
                }
            }
            const float hitCamDist = length(hit.xyz - commonData.CameraPos);
            const float thicknessLimit = (hitCamDist > camDist * 1.01f)
                ? (12.0f + 0.80f * hitCamDist)
                : (0.85f + 0.14f * hitCamDist);
            const bool validForeground = (hitCamDist > camDist * 0.94f) || (hi < 4.5f && behind < 0.85f);
            if (behind > 0.0f && behind < thicknessLimit && hit.y > minAboveYAtHit && validForeground)
            {
                const float2 edge = min(uv, 1.0f - uv);
                const float edgeFade = smoothstep(0.005f, 0.055f, min(edge.x, edge.y));
                const float distFade = 1.0f - smoothstep(maxReach * 0.80f, maxReach, hi);
                const float heightConfidence = smoothstep(minAboveYAtHit, minAboveYAtHit + 0.22f, hit.y);
                outConfidence = saturate(edgeFade * distFade * roughnessFade * heightConfidence);
                return g_SceneColor.SampleLevel(g_PassSampler, uv, 0.0f).rgb;
            }
        }
        if (!projected)
            break;
        previous = t;
    }
    return 0.0f.xxx;
}

// 물속에서 본 수면의 반사(R4d). 반사 시선을 20 m까지 16단계(가까울수록 촘촘)로 따라가 수면 아래 장면(바닥·물체)을 지나치면 그 색을 쓴다.
// 스치는 카메라 시선에서는 바닥을 조금만 지나도 거리 차가 커지므로, 처음 지나친 단계를 이분법 4회로 좁힌 뒤 판정한다.
// 수면에서 맞은 점까지 R3 감쇠·산란을 적용하고, 화면 가장자리에서는 깊은 물 색으로 서서히 섞는다. 못 찾거나 화면 밖이면 깊은 물 색이다.
// shortcut: 반사된 바닥에 물속 커스틱이 없다(대기 패스가 나중에 그린다), 반사가 밋밋해 보이면 커스틱을 곱한다.
float3 WaterUndersideReflection(float3 n, float3 V, float3 worldPos, float3 absorption, float backscattering, float3 deepWater,
    float3 legacyZenith)
{
    const float3 r = reflect(-V, n);
    float previous = 0.0f;
    [loop] for (int i = 1; i <= 16; ++i)
    {
        const float t = 20.0f * (i / 16.0f) * (i / 16.0f);
        float2 uv;
        float4 hit;
        float behind;
        if (!WaterProjectReflection(worldPos + r * t, uv, hit, behind))
            break;
        if (behind > 0.0f)
        {
            float lo = previous;
            float hi = t;
            [unroll] for (int k = 0; k < 4; ++k)
            {
                const float mid = 0.5f * (lo + hi);
                float2 midUV;
                float4 midHit;
                float midBehind;
                // 양 끝이 화면 안·카메라 앞이므로 중간점도 그렇다.
                WaterProjectReflection(worldPos + r * mid, midUV, midHit, midBehind);
                if (midBehind > 0.0f)
                {
                    hi = mid;
                    uv = midUV;
                    hit = midHit;
                    behind = midBehind;
                }
                else
                    lo = mid;
            }
        }
        // 맞은 점: 수면 아래 장면이고 교차점 근처다. 거리 차가 크면 앞을 가린 물체 뒤로 지나간 것이라 계속 따라간다.
        if (behind > 0.0f && hit.y < worldPos.y && behind < 0.25f + 0.05f * length(hit.xyz - commonData.CameraPos))
        {
            const float3 transmittance = WaterTransmittance(absorption + backscattering, length(hit.xyz - worldPos));
            const float3 color = g_SceneColor.SampleLevel(g_PassSampler, uv, 0).rgb * transmittance +
                WaterInscatter(absorption, backscattering, transmittance, legacyZenith) * max(gMaterial.scatterTint, 0.0f);
            const float2 edge = min(uv, 1.0f - uv);
            return lerp(deepWater, color, smoothstep(0.0f, 0.1f, min(edge.x, edge.y)));
        }
        previous = t;
    }
    return deepWater;
}

float3 ShadeWaterUnderside(float3 normal, float3 V, float3 worldPos, WaterDepthSample depth, float roughness, float foam,
    float3 absorption, float backscattering, float3 legacyZenith)
{
    // 시선과 등진 파도 사면은 물 위 경로처럼 시선 쪽으로 살짝 굽힌다.
    float3 n = -normal;
    const float nDotV = dot(n, V);
    if (nDotV < 0.02f)
        n = normalize(n + V * (0.02f - nDotV));
    const float3 t = refract(-V, n, 1.333f);
    const bool totalReflection = dot(t, t) < 1.0e-6f;
    const float fresnel = totalReflection ? 1.0f : WaterFresnel(dot(t, -n));

    float3 transmitted = 0.0f;
    if (!totalReflection)
    {
        float3 above = SampleWaterSurfaceSky(normalize(float3(t.x, max(t.y, 1.0e-3f), t.z)), roughness, legacyZenith);
        // 수면 위 물체: 원래 시선 뒤 배경까지의 거리만큼 t로 나아간 점을 화면에 투영한다.
        const float reach = depth.HasBackground ? clamp(length(depth.BackgroundPosition.xyz - worldPos), 1.0f, 200.0f) : 200.0f;
        const float4 clip = mul(commonData.ViewProjection, float4(worldPos + t * reach, 1.0f));
        if (clip.w > 0.0f)
        {
            const float2 uv = clip.xy / clip.w * float2(0.5f, -0.5f) + 0.5f;
            const float4 background = ReadWaterBackground(g_SceneDepth, uv);
            if (all(uv > 0.0f) && all(uv < 1.0f) && HasWaterBackground(background) && background.y > worldPos.y)
                above = g_SceneColor.SampleLevel(g_PassSampler, uv, 0).rgb;
        }
        transmitted = above * ((1.0f - fresnel) * 1.333f * 1.333f) + WaterSunTransmission(-n, V, roughness);
    }
    const float3 deepWater = WaterInscatter(absorption, backscattering, 0.0f, legacyZenith) * max(gMaterial.scatterTint, 0.0f);
    const float3 reflected = WaterUndersideReflection(n, V, worldPos, absorption, backscattering, deepWater, legacyZenith);
    return lerp(transmitted + reflected * fresnel, (1.0f - WATER_FOAM_ALBEDO) * WaterDownwelling(legacyZenith), foam);
}

// 보이는 면 판정. 닫힌 볼륨(옆면·그 수면)은 수체 밖이면서 수면보다 낮은 카메라가 있을 수 있어 높이 비교 없이 CPU 물속 판정만 쓴다.
// shortcut: UnderwaterImmersion은 장면에 하나라 카메라가 한 수체 안이면 다른 닫힌 볼륨도 물속 시점으로 그린다, 겹쳐 보이는 수체가 생기면 수체별 판정을 넘긴다.
// 굴절 시선이 읽은 배경이 이 수면 아래 바닥인가. 앞쪽 물체(물 위로 나온 선체 등)·수면보다 높은 점·배경 없음이면 아니다.
bool WaterRefractedBottomValid(float4 background, float waterY, float waterDistance)
{
    return HasWaterBackground(background) && background.y <= waterY &&
        length(background.xyz - commonData.CameraPos) >= waterDistance - 0.02f;
}

bool WaterSurfaceVisibleFace(bool frontFace, PS_INPUT input)
{
    if (input.WaveShading.z > 0.5f)
        return frontFace != (waterLighting.UnderwaterImmersion > 0.0f);
    // A non-volume river is a sloped sheet, not a horizontal underwater boundary.
    // Camera Y below an upstream vertex does not mean the camera is under the river.
    if (input.WaveShading.y <= 0.0f && input.Color.a < 0.5f)
        return frontFace;
    return WaterVisibleFace(frontFace, input.RestWaterLevel);
}

// 닫힌 볼륨 옆면(R6b). 밖에서 보면 벽 뒤 장면까지 물속 직선 경로의 투과·산란에 프레넬 하늘 반사를 섞는다.
// 안(물속)에서 보면 장면색을 그대로 보인다: 물속 매질 후처리가 반투명 깊이로 이 벽에서 멈추므로 벽 너머는 물 밖이다.
// shortcut: 벽에서 굴절하지 않는다, 벽 너머까지 물로 세는 경로(장면이 맞은편 벽 밖)도 있다. 옆면이 많이 보이는 장면이 생기면 굴절·맞은편 벽 거리를 더한다.
// shortcut: 벽 너머 바닥에 커스틱이 없다(수면 PS·물속 대기 패스만 그린다), 수체 옆에서 물속 바닥을 보는 장면이 생기면 WaterCaustics를 곱한다(강은 흐름 이동도).
float4 ShadeWaterSkirt(PS_INPUT input, bool frontFace, float2 screenUV, float3 V, float3 legacyZenith)
{
    const WaterDepthSample depth = EvaluateWaterDepth(g_SceneDepth, screenUV, input.WorldPos, commonData.CameraPos, 1.0f);
    if (depth.IsOccluded || !WaterSurfaceVisibleFace(frontFace, input))
        discard;
    const float3 sceneColor = g_SceneColor.SampleLevel(g_PassSampler, screenUV, 0).rgb;
    if (!frontFace)
        return float4(sceneColor, 1.0f);

    const float3 absorption = max(gMaterial.absorption, 0.0f);
    const float backscattering = max(gMaterial.backscattering, 0.0f);
    const float3 transmittance = WaterTransmittance(absorption + backscattering, depth.OpticalDepth);
    const float3 transmitted = sceneColor * transmittance;
    const float3 body = transmitted + WaterInscatter(absorption, backscattering, transmittance, legacyZenith) * max(gMaterial.scatterTint, 0.0f);
    const float3 N = normalize(input.Normal);
    const float fresnel = WaterFresnel(saturate(dot(N, V)));
    const float3 reflectionDir = reflect(-V, N);
    const float3 skyDir = normalize(float3(reflectionDir.x, max(reflectionDir.y, 0.0f), reflectionDir.z) + float3(0.0f, 1.0e-3f, 0.0f));
    const float3 sky = SampleWaterSurfaceSky(skyDir, clamp(gMaterial.roughness, 0.02f, 1.0f), legacyZenith);
    // 수면과 같은 대기 처리: 굴절된 장면색에는 이미 대기가 들어 있어 그 몫(투과분)은 다시 적용하지 않는다.
    const float meanTransmittance = dot(transmittance, 1.0f / 3.0f);
    const float surfaceWeight = 1.0f - (1.0f - fresnel) * meanTransmittance;
    return float4(ApplyWaterAtmosphere(lerp(body, sky, fresnel), input.WorldPos, commonData.CameraPos, surfaceWeight,
        transmitted / max(meanTransmittance, 1.0e-4f)), 1.0f);
}

struct WaterFoamZoneResult
{
    float Foam;
    float Thickness;
    float Height;
    float Submerged;
    float PlumeNoise;
    float2 BoilSlope;
};

WaterFoamZoneResult EvaluateWaterFoamZonesAt(
    float2 sampleXZ,
    float animTime,
    float2 footprintDx,
    float2 footprintDy,
    float baseFoamCoverage,
    float submergedCoverage,
    float contactDepth,
    float shoreWidth,
    float shoreZone,
    float plungeZone,
    float boilCore,
    float historyY,
    float rapidsZone,
    float2 flowDir,
    float foamStrength)
{
    WaterFoamZoneResult res;
    res.BoilSlope = 0.0f.xx;

    const float2 submergedOffset = float2(3.7f, -5.3f);
    float subThick = 0.0f;
    float subHeight = 0.5f;
    res.Foam = WaterFoamMaskGrad(sampleXZ, animTime, baseFoamCoverage, footprintDx, footprintDy, res.Thickness, res.Height);
    res.Submerged = WaterFoamMaskGrad(sampleXZ + submergedOffset, animTime, submergedCoverage, footprintDx, footprintDy, subThick, subHeight);

    float plungeOrganic = 0.0f;
    float plungeFine = 0.0f;
    if (plungeZone > 0.005f)
    {
        plungeOrganic = PlungeRotatedFbm(sampleXZ * 0.68f, animTime, plungeFine);
        if (boilCore > 0.01f)
        {
            res.BoilSlope = float2(
                PlungeSmoothNoise(sampleXZ * 3.1f + float2(1.2f, -0.9f) * animTime) - 0.5f,
                PlungeSmoothNoise(sampleXZ * 3.1f + float2(-0.8f, 1.3f) * animTime + 7.4f) - 0.5f) * (boilCore * 0.58f);
        }

        const float2 plungeWarp = (plungeOrganic - 0.5f) * float2(0.85f, -0.72f);
        const float4 texMicroA = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, (sampleXZ + plungeWarp) * 0.36f + float2(0.06f, -0.05f) * animTime, 1.5f);
        const float4 texMicroB = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, mul(float2x2(0.8f, -0.6f, 0.6f, 0.8f), (sampleXZ - plungeWarp) * 0.63f) - float2(0.07f, 0.08f) * animTime, 1.5f);
        const bool hasTex = (texMicroA.a >= 0.5f && texMicroB.a >= 0.5f);
        const float microBubbles = hasTex
            ? lerp(plungeFine, saturate(sqrt(max(texMicroA.r * texMicroB.r, 0.0f)) * 0.55f + max(texMicroA.g, texMicroB.g) * 0.45f), 0.42f)
            : plungeFine;
        const float plungePillow = hasTex ? (0.5f * (texMicroA.b + texMicroB.b)) : 0.78f;

        const float outerThreshold = lerp(0.56f, 0.18f, saturate(historyY * 1.25f));
        const float organicWisps = smoothstep(outerThreshold - 0.16f, outerThreshold + 0.22f, plungeOrganic);
        const float outerFade = smoothstep(0.015f, 0.52f, historyY);
        const float wispyFilm = organicWisps * outerFade * lerp(0.28f, 0.86f, microBubbles) * foamStrength;
        const float coreCream = boilCore * outerFade * smoothstep(0.14f, 0.64f, plungeOrganic * 0.62f + microBubbles * 0.38f) * 0.94f;

        res.Foam = max(res.Foam * lerp(1.0f, 0.25f, plungeZone), max(wispyFilm, coreCream));
        res.Thickness = max(res.Thickness * lerp(1.0f, 0.35f, plungeZone), saturate(wispyFilm * 0.55f + coreCream * 0.95f));
        res.Height = lerp(res.Height, plungePillow, saturate(max(wispyFilm, coreCream)));
    }

    if (shoreZone > 0.005f)
    {
        float shoreFine = 0.0f;
        const float shoreOrganic = PlungeRotatedFbm(sampleXZ * 0.82f, animTime * 0.68f, shoreFine);
        const float2 shoreWarp = float2(shoreOrganic - 0.5f, shoreFine - 0.5f) * 1.15f;
        const float4 shoreTexA = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, (sampleXZ + shoreWarp) * 0.42f + float2(0.04f, -0.03f) * animTime, 1.0f);
        const float4 shoreTexB = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, mul(float2x2(0.8f, -0.6f, 0.6f, 0.8f), (sampleXZ - shoreWarp) * 0.77f) - float2(0.05f, 0.04f) * animTime, 1.0f);
        const bool hasShoreTex = (shoreTexA.a >= 0.5f && shoreTexB.a >= 0.5f);
        const float shoreBubbles = hasShoreTex
            ? lerp(shoreFine, saturate(sqrt(max(shoreTexA.r * shoreTexB.r, 0.0f)) * 0.55f + sqrt(max(shoreTexA.g * shoreTexB.g, 0.0f)) * 0.45f), 0.44f)
            : shoreFine;
        const float shorePillow = hasShoreTex ? (0.5f * (shoreTexA.b + shoreTexB.b)) : 0.72f;
        const float shoreMacro = saturate(WaterFoamPatchiness(sampleXZ * 0.55f, animTime * 0.40f) * 0.55f + 0.15f);

        const float warpedDepth = max(0.0f, contactDepth + (shoreOrganic - 0.5f) * shoreWidth * 0.65f);
        const float warpedBand = (1.0f - smoothstep(0.0f, shoreWidth * 1.45f, warpedDepth)) * lerp(0.42f, 1.15f, shoreMacro);
        const float contactEdgeFeather = smoothstep(0.0f, 0.045f, contactDepth);

        const float swashPhase = warpedDepth * (10.0f / max(shoreWidth, 0.35f)) - animTime * 1.55f + (shoreOrganic - 0.5f) * 4.4f;
        const float swashRing = pow(saturate(0.5f + 0.5f * sin(swashPhase)), 3.0f)
            * smoothstep(0.05f, 0.35f, warpedBand) * (1.0f - smoothstep(0.70f, 0.96f, warpedBand));

        const float foamPattern = saturate(shoreBubbles * 0.54f + shoreOrganic * 0.46f);
        const float innerCollar = smoothstep(0.68f, 0.96f, warpedBand)
            * smoothstep(0.32f, 0.78f, foamPattern) * contactEdgeFeather;
        const float laceThreshold = lerp(0.82f, 0.34f, saturate(warpedBand * 0.85f + swashRing * 0.50f));
        const float laceMask = smoothstep(laceThreshold - 0.15f, laceThreshold + 0.18f, foamPattern);
        const float outerLace = laceMask * smoothstep(0.04f, 0.50f, warpedBand + swashRing * 0.48f)
            * lerp(0.24f, 0.76f, shoreBubbles) * contactEdgeFeather;

        const float shoreFoam = saturate(max(innerCollar * 0.76f, outerLace * 0.68f) * foamStrength);
        const float shoreFoamThick = saturate(innerCollar * 0.80f + outerLace * 0.42f);

        if (shoreFoam > res.Foam)
            res.Height = lerp(res.Height, shorePillow, saturate(shoreFoam * 1.25f));
        res.Foam = max(res.Foam, shoreFoam);
        res.Thickness = max(res.Thickness, shoreFoamThick);
        res.Submerged = max(res.Submerged, warpedBand * smoothstep(0.34f, 0.80f, foamPattern) * 0.30f * contactEdgeFeather * foamStrength);
    }

    // 산악 급류·여울(Rapids) 비등방성 수포 줄기: 흐름 방향으로 길게 찢어진 자연 급류 포말
    if (rapidsZone > 0.005f)
    {
        const float2 along = normalize(flowDir + float2(1.0e-5f, 0.0f));
        const float2 across = float2(-along.y, along.x);
        const float2 streakCoord = float2(dot(sampleXZ, along) * 0.38f, dot(sampleXZ, across) * 1.45f);
        float rapidsFine = 0.0f;
        const float rapidsFbm = PlungeRotatedFbm(streakCoord, 0.0f, rapidsFine);
        const float4 rapidsTex = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, streakCoord * 0.55f + (rapidsFbm - 0.5f) * 0.35f, 1.0f);
        const float rapidsMicro = (rapidsTex.a >= 0.5f) ? lerp(rapidsTex.r, rapidsTex.g, 0.48f) : rapidsFine;
        const float rapidsMask = smoothstep(0.46f, 0.82f, rapidsFbm * 0.76f + rapidsMicro * 0.24f) * rapidsZone;
        const float rapidsFoam = saturate(rapidsMask * 0.72f * foamStrength);
        res.Foam = max(res.Foam, rapidsFoam);
        res.Thickness = max(res.Thickness, rapidsFoam * 0.78f);
        res.Submerged = max(res.Submerged, rapidsMask * 0.24f * foamStrength);
    }

    const float fallbackPlumeNoise = WaterValueNoise2D(sampleXZ * 0.85f + float2(0.25f, -0.2f) * animTime);
    res.PlumeNoise = lerp(fallbackPlumeNoise, plungeOrganic, smoothstep(0.005f, 0.08f, plungeZone));
    return res;
}

// Feature (4): 베이크된 2D RG16F 강 유속장(space4 Bindless) 샘플링(강 하구·호수 유입부 잔물결 흐름 연동).
float2 SampleWaterRiverFlowSurface(float2 worldXZ)
{
#if !defined(_WEBGPU_) && (defined(_DX12_) || defined(__spirv__))
    const float4 domain = waterLighting.RiverFlowDomain;
    const uint texIdx = waterLighting.RiverFlowTex;
    const float strength = waterLighting.RiverFlowStrength;
    if (domain.z <= 0.0f || texIdx == 0xFFFFFFFFu || strength <= 0.001f)
        return 0.0f.xx;
    const float2 local = (worldXZ - domain.xy) / domain.z;
    if (any(local <= 0.0f) || any(local >= 1.0f))
        return 0.0f.xx;
    uint w = 0u, h = 0u;
    g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].GetDimensions(w, h);
    if (w < 2u || h < 2u)
        return 0.0f.xx;
    const float2 p = local * float2(w, h) - 0.5f;
    const float2 f = frac(p);
    const int2 base = int2(floor(p));
    const int2 last = int2(int(w) - 1, int(h) - 1);
    const float2 v00 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base, 0, last), 0)).rg;
    const float2 v10 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, 0), 0, last), 0)).rg;
    const float2 v01 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(0, 1), 0, last), 0)).rg;
    const float2 v11 = g_BindlessTextures2D[NonUniformResourceIndex(texIdx)].Load(int3(clamp(base + int2(1, 1), 0, last), 0)).rg;
    const float edgeDist = min(min(local.x, 1.0f - local.x), min(local.y, 1.0f - local.y)) * domain.z;
    const float edgeFade = smoothstep(0.0f, 4.0f, edgeDist);
    return lerp(lerp(v00, v10, f.x), lerp(v01, v11, f.x), f.y) * (strength * edgeFade);
#else
    return 0.0f.xx;
#endif
}

float4 main(PS_INPUT input, bool frontFace : SV_IsFrontFace) : SV_TARGET
{
    if (WATER_SURFACE_DEBUG == 4u)
        return float4(waterLighting.HasPrefilteredMap != 0u ? 1.0f : 0.0f, waterLighting.Aerial.Enabled != 0u ? 1.0f : 0.0f,
            waterLighting.HasSceneLighting != 0u ? 1.0f : 0.0f, 1.0f);
    if (WATER_SURFACE_DEBUG == 5u)
    {
        if (waterLighting.WakeHeight.z <= 0.0f)
            return float4(0.15f, 0.15f, 0.15f, 1.0f);
        const float height = WaterWakeSample(input.RestXZ).x;
        const float level = sqrt(saturate(abs(height) / 0.03f));
        const float scaled = height / 0.005f;
        const float contour = abs(height) < 0.001f ? 0.0f : 1.0f - saturate(abs(frac(scaled + 0.5f) - 0.5f) / max(fwidth(scaled), 1.0e-4f));
        return float4(height > 0.0f ? level : 0.0f, 0.6f * contour, height < 0.0f ? level : 0.0f, 1.0f);
    }
    float width, height;
    g_SceneColor.GetDimensions(width, height);
    const float2 screenUV = input.Position.xy / float2(width, height);
    const float3 V = normalize(commonData.CameraPos - input.WorldPos);
    const float3 legacyZenith = float3(0.68f, 0.80f, 0.94f);
    [branch] if (input.WaveShading.z > 0.5f && input.WaveShading.z < 1.5f)
        return ShadeWaterSkirt(input, frontFace, screenUV, V, legacyZenith);

    // 위상 래핑 경계에서 ddx/ddy가 튀지 않도록 정지 수면 좌표의 화면 발자국을 균일 흐름에서 먼저 구한다.
    const float2 baseFootprintDx = ddx(input.RestXZ);
    const float2 baseFootprintDy = ddy(input.RestXZ);

    const bool waves = input.WaveShading.y > 0.0f;
    const bool flowing = !waves && input.Color.a < 0.5f;
    const float flowSpeed = flowing ? (input.Color.b * 4.0f) : 0.0f;
    const float2 flowDir = flowing ? normalize(input.Color.rg * 2.0f - 1.0f + float2(1.0e-5f, 0.0f)) : float2(0.0f, 0.0f);
    const float2 flow = flowDir * flowSpeed;

    // 연속 강 흐름(Dual-Phase Raised-Cosine + 유로 호길이 공간 위상 오프셋):
    // 강 전체가 동시에 리셋되거나 2초마다 노이즈 패턴이 끊기는 현상을 원천 제거한다.
    const float flowPeriod = 3.8f;
    const float spatialFlowOffset = flowing ? (input.TexCoord.y * 0.13f + input.TexCoord.x * 0.04f) : 0.0f;
    const float flowPhase = frac(input.WaveShading.x / flowPeriod - spatialFlowOffset);
    const float flowPhaseOther = frac(flowPhase + 0.5f);
    const float2 flowXZ = input.RestXZ - flow * (flowPhase * flowPeriod);
    const float2 flowXZOther = input.RestXZ - flow * (flowPhaseOther * flowPeriod);
    const float flowWeight = 0.5f - 0.5f * cos(6.2831853f * flowPhase);
    const float rippleTime = flowing ? 0.0f : input.WaveShading.x;
    // Advect surface patterns along the fall as well as horizontal flow; do not alter
    // the physical world coordinates used for depth, caustics, wake or reflection.
    const float steepPattern = flowing ? smoothstep(0.10f, 0.60f, 1.0f - normalize(input.Normal).y) : 0.0f;
    const float2 patternBase = input.RestXZ - flowDir * input.WorldPos.y * steepPattern;
    float2 patternWarp = 0.0f.xx;
    if (flowing && steepPattern > 0.0f)
    {
        const float2 warpUV = patternBase * 0.45f;
        patternWarp = (float2(WaterOrganicNoise2D(warpUV + 4.7f),
            WaterOrganicNoise2D(warpUV + float2(-8.1f, 3.2f))) - 0.5f) * (0.65f * steepPattern);
    }
    const float2 patternXZ = patternBase + patternWarp - flow * (flowPhase * flowPeriod);
    const float2 patternXZOther = patternBase + patternWarp - flow * (flowPhaseOther * flowPeriod);
    const float2 patternDx = ddx(patternBase + patternWarp);
    const float2 patternDy = ddy(patternBase + patternWarp);

    WaterSurfaceSample surface = EvaluateWaterSurfaceGrad(input.Normal, patternXZ, rippleTime, waves,
        gMaterial.rippleStrength, input.WaveScale, patternDx, patternDy);
    [branch] if (flowing)
    {
        const WaterSurfaceSample other = EvaluateWaterSurfaceGrad(input.Normal, patternXZOther, rippleTime, waves,
            gMaterial.rippleStrength, input.WaveScale, patternDx, patternDy);
        surface.Normal = normalize(lerp(other.Normal, surface.Normal, flowWeight));
        surface.SlopeVariance = lerp(other.SlopeVariance, surface.SlopeVariance, flowWeight);
    }
    else if (!waves && waterLighting.RiverFlowDomain.z > 0.0f && waterLighting.RiverFlowTex != 0xFFFFFFFFu)
    {
        // Feature (4): 강 유속장 영역에 걸쳐 있는 호수·유입부 잔물결을 베이크 유속으로 부드럽게 이류한다.
        const float2 bakedFlow = SampleWaterRiverFlowSurface(input.RestXZ);
        const float bakedSpeed = length(bakedFlow);
        if (bakedSpeed > 0.05f)
        {
            const float bakedPhase = frac(input.WaveShading.x / flowPeriod);
            const float bakedPhaseOther = frac(bakedPhase + 0.5f);
            const float bakedWeight = 0.5f - 0.5f * cos(6.2831853f * bakedPhase);
            const float2 bakedXZ = input.RestXZ - bakedFlow * (bakedPhase * flowPeriod);
            const float2 bakedXZOther = input.RestXZ - bakedFlow * (bakedPhaseOther * flowPeriod);
            const WaterSurfaceSample sA = EvaluateWaterSurfaceGrad(input.Normal, bakedXZ, 0.0f, false,
                gMaterial.rippleStrength, input.WaveScale, baseFootprintDx, baseFootprintDy);
            const WaterSurfaceSample sB = EvaluateWaterSurfaceGrad(input.Normal, bakedXZOther, 0.0f, false,
                gMaterial.rippleStrength, input.WaveScale, baseFootprintDx, baseFootprintDy);
            const float blend = smoothstep(0.05f, 0.45f, bakedSpeed);
            surface.Normal = normalize(lerp(surface.Normal, normalize(lerp(sB.Normal, sA.Normal, bakedWeight)), blend));
            surface.SlopeVariance = lerp(surface.SlopeVariance, lerp(sB.SlopeVariance, sA.SlopeVariance, bakedWeight), blend);
        }
    }

    const float3 wake = WaterWakeSample(input.RestXZ);
    const float4 swe = SampleShallowWater2D(input.RestXZ);
    const float waterSkyExposure = SampleWeatherOcclusion(input.WorldPos);
    const float2 rainRippleSlope = EvaluateRainRippleSlope(input.RestXZ, length(commonData.CameraPos - input.WorldPos), commonData.WeatherParams.z, waterSkyExposure);
    const float2 extraSlope = wake.yz * 1.15f * (1.0f - swe.w) + swe.yz + rainRippleSlope;
    [branch] if (any(extraSlope != 0.0f))
    {
        const float2 slope = -surface.Normal.xz / max(surface.Normal.y, 0.05f) + extraSlope;
        surface.Normal = normalize(float3(-slope.x, 1.0f, -slope.y));
    }
    float3 N = surface.Normal;
    const float nDotV = dot(N, V);
    if (nDotV < 0.02f)
        N = normalize(N + V * (0.02f - nDotV));

    const WaterDepthSample depth = EvaluateWaterDepth(g_SceneDepth, screenUV, input.WorldPos, commonData.CameraPos, 1.0f);
    const float3 absorption = max(gMaterial.absorption, 0.0f);
    const float backscattering = max(gMaterial.backscattering, 0.0f);

    float2 refractedUV = screenUV;
    float4 refractedBottom = depth.BackgroundPosition;
    const float eta = 1.0f / (1.0f + 0.333f * max(gMaterial.refractionStrength, 0.0f));
    const float3 T = refract(-V, N, eta);
    const float3 flatT = refract(-V, float3(0.0f, 1.0f, 0.0f), eta);
    [branch] if (frontFace && depth.HasBackground && !depth.IsOccluded && T.y < -1.0e-3f && flatT.y < -1.0e-3f)
    {
        float refractedDepth = depth.VerticalDepth;
        uint sceneWidth, sceneHeight;
        g_SceneDepth.GetDimensions(sceneWidth, sceneHeight);
        [unroll] for (int i = 0; i < 2; ++i)
        {
            const float4 clip = mul(commonData.ViewProjection, float4(input.WorldPos + T * (refractedDepth / max(-T.y, 0.1f)), 1.0f));
            const float4 flatClip = mul(commonData.ViewProjection, float4(input.WorldPos + flatT * (refractedDepth / max(-flatT.y, 0.1f)), 1.0f));
            if (clip.w <= 1.0e-4f || flatClip.w <= 1.0e-4f)
                break;
            const float2 target = screenUV + (clip.xy / clip.w - flatClip.xy / flatClip.w) * float2(0.5f, -0.5f);
            const float2 delta = target - refractedUV;
            const float edge = 1.0e-3f;
            const float reachX = delta.x < 0.0f ? (refractedUV.x - edge) / -delta.x : (1.0f - edge - refractedUV.x) / max(delta.x, 1.0e-6f);
            const float reachY = delta.y < 0.0f ? (refractedUV.y - edge) / -delta.y : (1.0f - edge - refractedUV.y) / max(delta.y, 1.0e-6f);
            float reach = saturate(0.5f * min(reachX, reachY));
            float4 background = ReadWaterBackground(g_SceneDepth, refractedUV + delta * reach);
            [branch] if (!WaterRefractedBottomValid(background, input.WorldPos.y, depth.WaterDistance))
            {
                float valid = 0.0f;
                float blocked = reach;
                background = refractedBottom;
                [unroll] for (int s = 0; s < 4; ++s)
                {
                    const float middle = 0.5f * (valid + blocked);
                    const float4 candidate = ReadWaterBackground(g_SceneDepth, refractedUV + delta * middle);
                    if (WaterRefractedBottomValid(candidate, input.WorldPos.y, depth.WaterDistance))
                    {
                        valid = middle;
                        background = candidate;
                    }
                    else
                        blocked = middle;
                }
                reach = max(valid - 2.0f / max(length(delta * float2(sceneWidth, sceneHeight)), 1.0e-3f), 0.0f);
                background = reach > 0.0f ? ReadWaterBackground(g_SceneDepth, refractedUV + delta * reach) : refractedBottom;
                if (!WaterRefractedBottomValid(background, input.WorldPos.y, depth.WaterDistance))
                    break;
            }
            if (reach <= 0.0f)
                break;
            refractedUV += delta * reach;
            refractedBottom = background;
            refractedDepth = input.WorldPos.y - background.y;
        }
    }

    const float bottomDepth = HasWaterBackground(refractedBottom) ? max(0.0f, input.WorldPos.y - refractedBottom.y) : 1.0e3f;
    const float pathLength = WaterTwoWayPath(N, V, bottomDepth);
    const float3 flowShift = float3(input.RestXZ - flowXZ, 0.0f).xzy;
    float caustics = WaterCaustics(refractedBottom.xyz - flowShift, bottomDepth, rippleTime, max(gMaterial.causticStrength, 0.0f),
        gMaterial.rippleStrength, baseFootprintDx, baseFootprintDy);
    [branch] if (flowing)
    {
        const float3 flowShiftOther = float3(input.RestXZ - flowXZOther, 0.0f).xzy;
        caustics = lerp(WaterCaustics(refractedBottom.xyz - flowShiftOther, bottomDepth, rippleTime, max(gMaterial.causticStrength, 0.0f),
            gMaterial.rippleStrength, baseFootprintDx, baseFootprintDy), caustics, flowWeight);
    }

    const bool hasBottom = frontFace && depth.HasBackground && !depth.IsOccluded;
    const float2 history = WaterFoamHistorySample(input.RestXZ, input.WaveShading.x);
    const float wakeCrest = wake.x > 0.0f ? smoothstep(0.15f, 0.35f, length(wake.yz)) : 0.0f;
    const float historyFold = waves ? input.WaveScale * history.x : 0.0f;
    const float crestCoverage = waves ? saturate((max(1.0f - surface.Jacobian, historyFold) - 0.2f) * 2.0f) : 0.0f;
    const float shoreWidth = max(gMaterial.shoreFoamWidth, 0.01f);
    const float smoothWaterY = waves ? (input.RestWaterLevel + surface.Elevation) : input.WorldPos.y;
    const float smoothVerticalDepth = max(0.0f, smoothWaterY - depth.BackgroundPosition.y);
    const float contactDepth = min(smoothVerticalDepth, depth.OpticalDepth * 0.65f);
    const float shoreBand = hasBottom ? (1.0f - smoothstep(0.0f, shoreWidth * 1.55f, contactDepth)) : 0.0f;
    const float shoreCoverage = shoreBand * 0.12f;
    const float restDepth = input.RestWaterLevel - depth.BackgroundPosition.y;
    const float breakingCoverage = waves && hasBottom ? smoothstep(0.35f, 0.68f, surface.Elevation / max(restDepth, 0.08f)) : 0.0f;
    const float patchTime = flowing ? 0.0f : input.WaveShading.x;
    const float edgeCoverage = (shoreCoverage + breakingCoverage * 0.65f) * WaterFoamPatchiness(input.RestXZ, patchTime);
    const float foamStrength = saturate(gMaterial.foamStrength);
    const float foamCoverage = saturate((crestCoverage + edgeCoverage + history.y + wakeCrest) * max(gMaterial.foamStrength, 0.0f));
    const float shoreZone = shoreBand * foamStrength;
    const float plungeZone = smoothstep(0.02f, 0.28f, history.y) * foamStrength;
    const float boilCore = smoothstep(0.26f, 0.82f, history.y) * foamStrength;
    const float baseFoamCoverage = saturate((crestCoverage + edgeCoverage + history.y * lerp(1.0f, 0.16f, plungeZone) + wakeCrest) * max(gMaterial.foamStrength, 0.0f));

    // 산악 강 여울/급경사 구간 유속·얕은 암반 포말 활성도
    const float3 geoN = normalize(input.Normal);
    const float riverSlope = flowing ? saturate(1.0f - geoN.y) : 0.0f;
    const float heightAboveLake = (flowing && commonData.EnvironmentPadding.y > 0.001f)
        ? (input.WorldPos.y - commonData.EnvironmentPadding.x)
        : 100.0f;
    const float lakeLevelProx = flowing ? (1.0f - smoothstep(0.01f, 0.85f, heightAboveLake)) : 0.0f;
    // TexCoord.y is arc length divided by width, not normalized progress.
    const float mouthCalm = saturate(lakeLevelProx * 0.84f);
    const float inflowEddy = flowing
        ? lakeLevelProx * 0.30f * smoothstep(-0.04f, 0.08f, heightAboveLake) * 0.42f * foamStrength
        : 0.0f;
    const float rapidsZone = flowing
        ? saturate(((smoothstep(1.35f, 2.85f, flowSpeed) * 0.65f + smoothstep(0.04f, 0.22f, riverSlope) * 0.55f)
            * lerp(0.55f, 1.0f, hasBottom ? (1.0f - smoothstep(0.08f, 0.65f, smoothVerticalDepth)) : 0.0f) * (1.0f - mouthCalm * 0.55f)
            + inflowEddy)) * foamStrength
        : 0.0f;

    WaterFoamZoneResult foamZones = EvaluateWaterFoamZonesAt(
        patternXZ, rippleTime, patternDx, patternDy,
        baseFoamCoverage, foamCoverage * 0.7f, contactDepth, shoreWidth,
        shoreZone, plungeZone, boilCore, history.y, rapidsZone, flowDir, foamStrength);
    [branch] if (flowing)
    {
        const WaterFoamZoneResult foamZonesOther = EvaluateWaterFoamZonesAt(
            patternXZOther, rippleTime, patternDx, patternDy,
            baseFoamCoverage, foamCoverage * 0.7f, contactDepth, shoreWidth,
            shoreZone, plungeZone, boilCore, history.y, rapidsZone, flowDir, foamStrength);
        foamZones.Foam = lerp(foamZonesOther.Foam, foamZones.Foam, flowWeight);
        foamZones.Thickness = lerp(foamZonesOther.Thickness, foamZones.Thickness, flowWeight);
        foamZones.Height = lerp(foamZonesOther.Height, foamZones.Height, flowWeight);
        foamZones.Submerged = lerp(foamZonesOther.Submerged, foamZones.Submerged, flowWeight);
        foamZones.PlumeNoise = lerp(foamZonesOther.PlumeNoise, foamZones.PlumeNoise, flowWeight);
        foamZones.BoilSlope = lerp(foamZonesOther.BoilSlope, foamZones.BoilSlope, flowWeight);
    }

    if (any(foamZones.BoilSlope != 0.0f))
    {
        const float2 slope = -N.xz / max(N.y, 0.05f) + foamZones.BoilSlope;
        N = normalize(float3(-slope.x, 1.0f, -slope.y));
    }
    if (mouthCalm > 0.001f)
    {
        N = normalize(lerp(N, float3(0.0f, 1.0f, 0.0f), mouthCalm * 0.36f));
    }
    // Aerate steep, fast spline flow without changing calm standing water.
    float streamStreak = 0.5f;
    if (flowing)
    {
        const float2 across = float2(-flowDir.y, flowDir.x);
        // A vertical drop has little XZ extent; include its fall height in the flow coordinate.
        const float steep = steepPattern;
        const float2 streakUV = float2(dot(patternXZ, across) * 3.2f, dot(patternXZ, flowDir) * 0.85f);
        const float2 otherUV = float2(dot(patternXZOther, across) * 3.2f, dot(patternXZOther, flowDir) * 0.85f);
        const float coarse = lerp(WaterOrganicNoise2D(otherUV), WaterOrganicNoise2D(streakUV), flowWeight);
        const float fine = lerp(WaterOrganicNoise2D(otherUV * float2(2.15f, 1.7f) + 7.3f),
            WaterOrganicNoise2D(streakUV * float2(2.15f, 1.7f) + 7.3f), flowWeight);
        streamStreak = lerp(coarse, coarse * 0.65f + fine * 0.35f, steep);
    }
    const float streamBubbleCover = flowing
        ? saturate((smoothstep(0.04f, 0.38f, riverSlope) * smoothstep(0.8f, 2.6f, flowSpeed) * 0.64f
            + rapidsZone * 0.16f) * (1.0f - mouthCalm) * foamStrength * lerp(0.35f, 1.35f, smoothstep(0.18f, 0.82f, streamStreak)))
        : 0.0f;
    const float bankEdge01 = min(input.TexCoord.x, 1.0f - input.TexCoord.x);
    const float bankFroth = flowing ? (1.0f - smoothstep(0.04f, 0.25f, bankEdge01))
        * steepPattern * smoothstep(0.46f, 0.80f, streamStreak) * (1.0f - mouthCalm) * 0.14f : 0.0f;
    const float foam = saturate(foamZones.Foam + streamBubbleCover * smoothstep(0.58f, 0.88f, streamStreak) * 0.35f + bankFroth);
    const float foamThickness = foamZones.Thickness;
    const float foamHeight = foamZones.Height;
    const float submerged = foamZones.Submerged;
    const float plumeNoise = foamZones.PlumeNoise;

    if (depth.IsOccluded || !WaterSurfaceVisibleFace(frontFace, input))
        discard;

    const float roughness = WaterEffectiveRoughness(lerp(clamp(gMaterial.roughness, 0.02f, 1.0f), 0.22f, streamBubbleCover),
        surface.SlopeVariance * (1.0f - mouthCalm * 0.40f));
    const float3 dNdx = ddx(N);
    const float3 dNdy = ddy(N);
    const float normalFootprintVar = 0.35f * (dot(dNdx, dNdx) + dot(dNdy, dNdy));
    const float specRoughness = WaterEffectiveRoughness(roughness, normalFootprintVar);

    if (!frontFace)
        return float4(ShadeWaterUnderside(surface.Normal, V, input.WorldPos, depth, roughness, foam, absorption, backscattering, legacyZenith), 1.0f);

    const float3 transmittance = WaterTransmittance(absorption + backscattering, pathLength);
    const float3 rawSceneColor = g_SceneColor.Sample(g_PassSampler, refractedUV).rgb;
    const float bedLuma = dot(rawSceneColor, float3(0.2126f, 0.7152f, 0.0722f));
    const float causticShadowMask = smoothstep(0.035f, 0.24f, bedLuma);
    const float causticDepthMask = smoothstep(0.05f, 0.38f, bottomDepth) * exp(-bottomDepth * 0.48f);
    const float causticFoamBlock = 1.0f - saturate(foam * 1.25f);
    const float causticEnvelope = causticShadowMask * causticDepthMask * causticFoamBlock;
    float3 chromaticCaustics = 1.0f.xxx;
    if (gMaterial.causticStrength > 0.0f && waterLighting.HasSceneLighting != 0u && causticEnvelope > 0.005f)
    {
        float3 rawAnim = EvaluateUnifiedAnimatedCaustics(refractedBottom.xyz - flowShift, bottomDepth, rippleTime,
            waterLighting.SunDirection, max(gMaterial.causticStrength, 0.0f) * 0.22f, 0.012f);
        [branch] if (flowing)
        {
            const float3 flowShiftOther = float3(input.RestXZ - flowXZOther, 0.0f).xzy;
            const float3 rawAnimOther = EvaluateUnifiedAnimatedCaustics(refractedBottom.xyz - flowShiftOther, bottomDepth, rippleTime,
                waterLighting.SunDirection, max(gMaterial.causticStrength, 0.0f) * 0.22f, 0.012f);
            rawAnim = lerp(rawAnimOther, rawAnim, flowWeight);
        }
        const float3 combinedCaustics = lerp(caustics.xxx, caustics.xxx * rawAnim, 0.28f);
        const float3 deltaC = combinedCaustics - 1.0f.xxx;
        const float3 softDelta = deltaC / (1.0f.xxx + abs(deltaC) * 2.1f);
        chromaticCaustics = max(1.0f.xxx + softDelta * causticEnvelope, 0.75f.xxx);
    }
    const float3 sceneColor = rawSceneColor * chromaticCaustics;
    const float3 transmitted = sceneColor * transmittance;
    const float3 crestSss = waterLighting.HasSceneLighting != 0u
        ? EvaluateUnifiedCrestSSS(surface.Elevation, N, V, waterLighting.SunDirection, waterLighting.SunColor,
            waterLighting.SunIntensity, max(gMaterial.scatterTint, 0.0f), waves ? 0.45f : 0.15f)
        : 0.0f.xxx;
    const float3 body = transmitted + WaterInscatter(absorption, backscattering, transmittance, legacyZenith) * max(gMaterial.scatterTint, 0.0f) + crestSss;

    const float fresnel = saturate(lerp(0.036f, 1.0f, WaterFresnel(dot(N, V))));
    const float3 reflectionDir = reflect(-V, N);
    const float3 traceReflDir = normalize(float3(
        reflectionDir.x,
        max(reflectionDir.y, abs(reflectionDir.y) * 0.18f + 0.004f),
        reflectionDir.z));
    const float3 skyDir = normalize(float3(traceReflDir.x, max(traceReflDir.y, 0.0f), traceReflDir.z) + float3(0.0f, 1.0e-3f, 0.0f));
    float3 sky = SampleWaterSurfaceSky(skyDir, roughness, legacyZenith);
    if (WATER_SURFACE_DEBUG == 3u && waterLighting.HasSceneLighting != 0u)
        sky = lerp(waterLighting.SkyHorizon, waterLighting.SkyZenith, skyDir.y) * waterLighting.IBLIntensity;
    float3 reflection = lerp(sky, lerp(sky, body, 0.45f), smoothstep(0.06f, 0.30f, -reflectionDir.y));
    if (WATER_SURFACE_DEBUG != 3u)
    {
        // 3단 반사 폴백(U1-2): 1순위 반해상도 DXR RT 반사 -> 미스/경계만 2순위 SSR -> 3순위 SkyView/IBL
        float rtWeight = 0.0f;
        float3 rtColor = 0.0f.xxx;
        if (!flowing && waterLighting.HasWaterRaytracedReflection != 0u)
        {
            const float3 viewWaveDelta = mul((float3x3)commonData.View, N - float3(0.0f, 1.0f, 0.0f));
            const float2 rtReflUV = saturate(screenUV + float2(viewWaveDelta.x, -viewWaveDelta.y) * (0.032f * saturate(1.0f - roughness)));
            float rtConfidence = 0.0f;
            rtColor = SampleWaterRaytracedReflection(rtReflUV, rtConfidence);
            const float rtRoughnessFade = 1.0f - smoothstep(0.32f, 0.72f, roughness);
            rtWeight = saturate(rtConfidence * rtRoughnessFade);
        }

        [branch] if (rtWeight < 0.995f)
        {
            const float standingLakeY = (commonData.EnvironmentPadding.y > 0.001f) ? commonData.EnvironmentPadding.x : smoothWaterY;
            const float2 waterPlaneGradXZ = flowing ? (-geoN.xz / max(geoN.y, 0.25f)) : float2(0.0f, 0.0f);
            float ssrConfidence = 0.0f;
            const float3 ssrColor = WaterAboveSurfaceReflection(
                traceReflDir, float3(input.WorldPos.x, smoothWaterY, input.WorldPos.z),
                waterPlaneGradXZ, standingLakeY, roughness, ssrConfidence);
            reflection = lerp(reflection, ssrColor, ssrConfidence);
        }

        reflection = lerp(reflection, rtColor, rtWeight);
    }
    if (WATER_SURFACE_DEBUG == 1u)
        return float4(reflection * fresnel, 1.0f);
    if (WATER_SURFACE_DEBUG == 2u)
        return float4(body * (1.0f - fresnel), 1.0f);

    const float3 extinction = absorption + backscattering;
    const float foamSunVis = hasBottom
        ? lerp(1.0f, clamp(smoothstep(0.015f, 0.14f, bedLuma), 0.36f, 1.0f), saturate(1.0f - bottomDepth * 0.42f) * 0.65f)
        : 1.0f;
    // 착수부 수중 에메랄드 기포 플룸: 정지 수면 기준 수심(restBottomDepth)으로 거친 메시 쿼드 경계선 없이 부드럽게 페이드
    const float restBottomDepth = HasWaterBackground(refractedBottom) ? max(0.0f, input.RestWaterLevel - refractedBottom.y) : 1.0e3f;
    const float parallaxReach = min(restBottomDepth * 0.20f, 0.28f);
    const float2 parallaxPlumeXZ = input.RestXZ - V.xz / max(abs(V.y), 0.45f) * parallaxReach;
    const float deepHistory = WaterFoamHistorySample(parallaxPlumeXZ, input.WaveShading.x).y;
    const float deepPlumeNoise0 = WaterValueNoise2D(parallaxPlumeXZ * 0.95f + float2(-0.18f, 0.24f) * input.WaveShading.x);
    const float deepPlumeNoise1 = WaterValueNoise2D(parallaxPlumeXZ * 2.35f + float2(0.27f, -0.31f) * input.WaveShading.x + 5.7f);
    const float deepPlumeBreakup = lerp(plumeNoise, deepPlumeNoise0 * 0.65f + deepPlumeNoise1 * 0.35f, 0.55f);
    const float combinedPlume = max(history.y, deepHistory * 0.88f) * lerp(0.55f, 1.25f, deepPlumeBreakup);
    const float deepPlume = saturate(smoothstep(0.06f, 0.82f, combinedPlume) * lerp(0.35f, 1.0f, deepPlumeBreakup))
        * smoothstep(0.04f, 0.50f, restBottomDepth);
    const float submergedCover = saturate(submerged * lerp(0.54f, 0.28f, plungeZone) * smoothstep(0.03f, 0.35f, restBottomDepth)
        + deepPlume * 0.56f + streamBubbleCover);
    const float3 plumeTint = lerp(exp(-extinction * 0.55f), exp(-extinction * 0.28f) * float3(0.58f, 1.32f, 1.30f), saturate(deepPlume));
    const float3 plungeEmeraldBoost = WaterDownwelling(legacyZenith) * float3(0.06f, 0.25f, 0.26f) * (deepPlume * saturate(0.40f + foamSunVis * 0.60f));
    const float3 bubbleBody = lerp(body, WaterFoamRadianceShadowed(N, 1.0f, 0.88f, extinction, legacyZenith, foamSunVis) * plumeTint, submergedCover) + plungeEmeraldBoost;

    const float worldPixelSpan = max(max(length(baseFootprintDx), length(baseFootprintDy)), 0.025f);
    const float foamRelief = foamHeight * foamThickness;
    const float2 foamGrad = float2(ddx(foamRelief), ddy(foamRelief)) / worldPixelSpan;
    const float3 foamWetSpec = waterLighting.HasSceneLighting != 0u
        ? EvaluateUnifiedWetFoamSpecular(N, foamGrad, V, waterLighting.SunDirection, waterLighting.SunColor, waterLighting.SunIntensity * foamSunVis, foamThickness)
        : 0.0f.xxx;
    const float3 foamLit = WaterFoamRadianceShadowed(N, foamThickness, foamHeight, extinction, legacyZenith, foamSunVis) + foamWetSpec;
    const float3 pointWaterLight = EvaluateWaterPointLights(input.WorldPos, N, V, specRoughness, max(gMaterial.scatterTint, 0.0f));
    // 공기가 많이 섞인 기포 플룸 구간은 거울 수면보다 프레넬 반사가 약해 원거리·낮은 시야각에서도 옥색 플룸이 자연스럽게 유지된다.
    const float effectiveFresnel = fresnel * lerp(1.0f, 0.55f, deepPlume);
    const float3 color = lerp(lerp(bubbleBody, reflection, effectiveFresnel) + WaterSunSpecular(N, V, specRoughness) + pointWaterLight,
        foamLit + pointWaterLight * 0.45f, foam);

    float outAlpha = 1.0f;
    if (flowing)
    {
        // Break the perfectly straight rail with a stable, asymmetric bank profile.
        const float bankEdge = bankEdge01;
        const float bankSide = input.TexCoord.x < 0.5f ? 2.7f : 16.4f;
        const float bankShape = WaterOrganicNoise2D(float2(input.TexCoord.y * 2.8f, bankSide)) * 0.65f
            + WaterOrganicNoise2D(float2(input.TexCoord.y * 8.1f, bankSide + 4.2f)) * 0.35f;
        const float bankInset = lerp(0.005f, 0.095f, bankShape) * steepPattern;
        const float bankWidth = lerp(0.08f, lerp(0.16f, 0.27f, bankShape), steepPattern);
        float bankFeather = smoothstep(bankInset, bankInset + bankWidth, bankEdge);
        if (hasBottom)
        {
            // Terrain may intersect the interior of the spline ribbon. UV-only fading cannot
            // soften that boundary, so apply a depth-based film taper across the whole river.
            const float contactNoise = WaterOrganicNoise2D(patternBase * 1.85f + 11.3f);
            const float contactWidth = lerp(0.075f, 0.24f, steepPattern) * lerp(0.80f, 1.20f, contactNoise);
            const float contactFade = smoothstep(0.012f, contactWidth, depth.OpticalDepth);
            bankFeather *= contactFade;
        }
        float lakeMouthFade = 1.0f;
        if (commonData.EnvironmentPadding.y > 0.001f)
        {
            const float depthFadeIntoLake = smoothstep(-0.045f, 0.045f, heightAboveLake);
            lakeMouthFade = depthFadeIntoLake * (1.0f - lakeLevelProx * 0.72f);
        }
        // River mesh alpha stores open, steep endpoint fade (0..0.49); it remains below the flowing discriminator.
        const float endpointFade = 1.0f - saturate(input.Color.a / 0.49f);
        outAlpha = saturate(bankFeather * lakeMouthFade * endpointFade);
        if (outAlpha <= 0.004f)
            discard;
    }

    const float meanTransmittance = dot(transmittance, 1.0f / 3.0f);
    const float surfaceWeight = 1.0f - (1.0f - effectiveFresnel) * (1.0f - foam) * (1.0f - submergedCover) * meanTransmittance;
    return float4(ApplyWaterAtmosphere(color, input.WorldPos, commonData.CameraPos, surfaceWeight,
        transmitted / max(meanTransmittance, 1.0e-4f)), outAlpha);
}
