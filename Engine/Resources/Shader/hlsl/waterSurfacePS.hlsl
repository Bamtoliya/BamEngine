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
    p = frac(p * float2(123.34f, 456.21f));
    p += dot(p, p + 45.32f);
    return frac(p.x * p.y);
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

// 수면 위에서 바라본 화면 공간 반사(SSR): 절벽·침엽수·수변 바위를 24단계 비선형 행진 + 4회 이분 탐색으로 추적한다.
// 배경 지형 절벽은 두꺼운 깊이 두께를 허용하고, 수면보다 앞쪽인 전경 실루엣만 엄격히 걸러 선명한 수면 반사를 만든다.
float3 WaterAboveSurfaceReflection(float3 reflectionDir, float3 worldPos, float roughness, out float outConfidence)
{
    outConfidence = 0.0f;
    const float roughnessFade = 1.0f - smoothstep(0.20f, 0.58f, roughness);
    if (roughnessFade <= 0.001f || reflectionDir.y < -0.18f)
        return 0.0f.xxx;

    const float camDist = length(worldPos - commonData.CameraPos);
    const float maxReach = clamp(camDist * 2.6f + 42.0f, 55.0f, 220.0f);
    const float3 startPos = worldPos + float3(0.0f, 0.035f, 0.0f);
    float previous = 0.0f;

    [loop] for (int i = 1; i <= 24; ++i)
    {
        const float s = (float)i / 24.0f;
        const float t = maxReach * (0.09f * s + 0.91f * s * s);
        float2 uv;
        float4 hit;
        float behind;
        if (!WaterProjectReflection(startPos + reflectionDir * t, uv, hit, behind))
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
                WaterProjectReflection(startPos + reflectionDir * mid, midUV, midHit, midBehind);
                if (midBehind > 0.0f)
                {
                    hi = mid;
                    uv = midUV;
                    hit = midHit;
                    behind = midBehind;
                }
                else
                {
                    lo = mid;
                }
            }
            const float hitCamDist = length(hit.xyz - commonData.CameraPos);
            // 수면 픽셀보다 뒤쪽 배경(절벽·산비탈)은 지형 솔리드 두께를 넉넉히 허용하고, 근접 물체만 얇은 두께로 제한
            const float thicknessLimit = (hitCamDist > camDist * 1.02f)
                ? (8.0f + 0.65f * hitCamDist)
                : (0.65f + 0.12f * hitCamDist);
            if (behind > 0.0f && behind < thicknessLimit && hit.y >= worldPos.y - 0.12f && hitCamDist > camDist * 0.93f)
            {
                const float2 edge = min(uv, 1.0f - uv);
                const float edgeFade = smoothstep(0.01f, 0.10f, min(edge.x, edge.y));
                const float distFade = 1.0f - smoothstep(maxReach * 0.78f, maxReach, hi);
                outConfidence = saturate(edgeFade * distFade * roughnessFade);
                return g_SceneColor.SampleLevel(g_PassSampler, uv, 0.0f).rgb;
            }
        }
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

    // 강·천수 메시는 정점 색에 흐름을 담는다(rg 방향, b 속도/4, a < 0.5면 흐름: CreateRiverSplineMesh, ShallowWaterSolver, 기존 waterPS와 같은 약속).
    // 반면 파도 바다/호수(waves == true, R6c-3)는 정점 색 a에 정지 수심(m)을 담으므로, 0.5m 미만 얕은 구역이 흐름으로 오판되어
    // UV·애니메이션·거품이 직선 경계로 단절되지 않도록 !waves 조건을 함께 확인한다.
    // 흐름 맵 두 위상: 잔물결·거품·바닥 커스틱 표본 위치를 흐름 쪽으로 밀고, 한 위상이 처음으로 되돌아갈 때는 다른 위상이 가린다.
    // 흐름 여부는 메시 전체가 같으므로 분기 안의 ddx/ddy가 안전하다.
    const bool waves = input.WaveShading.y > 0.0f;
    const bool flowing = !waves && input.Color.a < 0.5f;
    const float2 flow = flowing ? normalize(input.Color.rg * 2.0f - 1.0f + float2(1.0e-5f, 0.0f)) * (input.Color.b * 4.0f) : float2(0.0f, 0.0f);
    const float flowPeriod = 2.0f; // 초. 길수록 굽은 강에서 무늬가 더 늘어난다.
    const float flowPhase = frac(input.WaveShading.x / flowPeriod);
    const float2 flowXZ = input.RestXZ - flow * (flowPhase * flowPeriod);
    const float2 flowXZOther = input.RestXZ - flow * (frac(flowPhase + 0.5f) * flowPeriod);
    const float flowWeight = 1.0f - abs(2.0f * flowPhase - 1.0f); // flowXZ 쪽 가중치, 그 위상이 되돌아가는 순간 0
    // 흐르는 물에서는 잔물결·바람 얼룩·거품의 바람 표류(시간 의존)를 멈춘다. 표류가 흐름보다 빠르면(얼룩 2 m/s) 무늬가 풍향으로 흘러 보인다.
    // 흐르는 메시는 파도가 없으므로(BodyType River·ShallowWater) 시각 0이 정점 대역 파도에 영향을 주지 않는다.
    const float rippleTime = flowing ? 0.0f : input.WaveShading.x;

    WaterSurfaceSample surface = EvaluateWaterSurface(input.Normal, flowXZ, rippleTime, input.WaveShading.y > 0.0f,
        gMaterial.rippleStrength, input.WaveScale);
    [branch] if (flowing)
    {
        const WaterSurfaceSample other = EvaluateWaterSurface(input.Normal, flowXZOther, rippleTime, input.WaveShading.y > 0.0f,
            gMaterial.rippleStrength, input.WaveScale);
        surface.Normal = normalize(lerp(other.Normal, surface.Normal, flowWeight));
        surface.SlopeVariance = lerp(other.SlopeVariance, surface.SlopeVariance, flowWeight);
    }
    // 물체 항적 높이장(B1)과 우천 동심원 빗방울 파장(Phase W2)의 기울기를 더한다.
    const float3 wake = WaterWakeSample(input.RestXZ);
    const float waterSkyExposure = SampleWeatherOcclusion(input.WorldPos);
    const float2 rainRippleSlope = EvaluateRainRippleSlope(input.RestXZ, length(commonData.CameraPos - input.WorldPos), commonData.WeatherParams.z, waterSkyExposure);
    const float2 extraSlope = wake.yz + rainRippleSlope;
    [branch] if (any(extraSlope != 0.0f))
    {
        const float2 slope = -surface.Normal.xz / max(surface.Normal.y, 0.05f) + extraSlope;
        surface.Normal = normalize(float3(-slope.x, 1.0f, -slope.y));
    }
    float3 N = surface.Normal;
    // 시선과 등진 파도 사면은 뒤집지 않고 시선 쪽으로 살짝 굽힌다. 뒤집으면 반사가 엉뚱한 방향으로 튄다.
    const float nDotV = dot(N, V);
    if (nDotV < 0.02f)
        N = normalize(N + V * (0.02f - nDotV));

    // 시선이 물속을 지나는 길이. 배경이 없으면(하늘·먼 바다) 충분히 깊은 물로 본다.
    const WaterDepthSample depth = EvaluateWaterDepth(g_SceneDepth, screenUV, input.WorldPos, commonData.CameraPos, 1.0f);
    const float3 absorption = max(gMaterial.absorption, 0.0f);
    const float backscattering = max(gMaterial.backscattering, 0.0f);

    // 굴절(R3b → 2026-12-16 흔들림만): 실제 법선 N과 평평한 법선으로 각각 꺾은 시선을 직선 시선 수심까지 내려 화면에 투영하고,
    // 그 차이만큼만 직선 시선 위치에서 옮겨 바닥을 다시 읽는다(바닥의 수심으로 한 번 더). 평평한 물은 이동이 0이다.
    // 평평한 수면 기준의 큰 이동(바닥이 1/1.33로 얕아 보이는 효과)까지 옮기면 물속 화면 전체가 화면 높이의 7~23%(카메라 높이 6~1 m)만큼
    // 밀려 화면 아래 띠·물체 뒤 사각형에 읽을 바닥이 없다(사용자 2026-12-16 확인, RefractionStrength 0이면 사라짐).
    // shortcut: 바닥이 실제보다 깊어 보인다(겉보기 수심 효과 없음), 얕아 보이는 효과가 필요하면 화면보다 넓은 장면 버퍼가 있어야 한다.
    // 수심 0(해안선)이면 이동도 0이라 이음새가 없다. 큰 파도에서 이동이 화면 밖·앞쪽 물체에 닿으면:
    // - 화면 가장자리: 남은 거리의 절반까지만 옮겨 가장자리 쪽 바닥을 압축한다(가장자리 한 줄에 맞춰 자르면 세로 줄무늬로 늘어진다).
    // - 앞쪽 물체·수면 위 점: 이분 탐색으로 가려지기 직전까지 옮기고 2픽셀 더 물러난다(윤곽 픽셀의 장면색에는 물체색이 섞여 있다).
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
                // 직전 바닥(0)은 유효하고 끝점(reach)은 가려졌다. 윤곽 하나를 사이에 둔다고 보고 이분 탐색한다.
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
    // 바닥이 없으면(먼 바다·바닥 메시 없음) 무한 수심: 투과 0, 산란색만 남는다.
    const float bottomDepth = HasWaterBackground(refractedBottom) ? max(0.0f, input.WorldPos.y - refractedBottom.y) : 1.0e3f;
    const float pathLength = WaterTwoWayPath(N, V, bottomDepth);
    // 커스틱은 바닥점 위 수면의 잔물결로 정해지므로 같은 흐름 이동(수면 XZ 차이)만큼 바닥점을 밀어 읽는다.
    const float3 flowShift = float3(input.RestXZ - flowXZ, 0.0f).xzy;
    float caustics = WaterCaustics(refractedBottom.xyz - flowShift, bottomDepth, rippleTime, max(gMaterial.causticStrength, 0.0f),
        gMaterial.rippleStrength);
    [branch] if (flowing)
    {
        const float3 flowShiftOther = float3(input.RestXZ - flowXZOther, 0.0f).xzy;
        caustics = lerp(WaterCaustics(refractedBottom.xyz - flowShiftOther, bottomDepth, rippleTime, max(gMaterial.causticStrength, 0.0f),
            gMaterial.rippleStrength), caustics, flowWeight);
    }
    // 거품 덮임(야코비안·마루 높이는 픽셀에서 다시 평가한 값): 마루가 접히는 곳(야코비안 0.8 미만부터) + 수심이 얕은 곳(해안선과 물에 잠긴 물체 둘레, 화면에 보이는 깊이만)
    // + 파도가 부서지는 곳(마루 높이가 정지 수심의 약 0.4배 이상, 파고/수심 0.78 기준). 쇄파 거품은 마루와 함께 해안으로 밀려온다.
    // 해안·쇄파 거품은 흐르는 얼룩으로 띠를 끊는다.
    // 마루 거품은 지속성 버퍼(R5c-1)의 접힘 이력으로 마루가 지난 뒤에도 수 초 남아 옅어진다. 이력은 진폭 배율 1 기준이라 수심 감쇠 배율을 곱한다.
    // shortcut: 쇄파·해안 거품은 바닥 깊이가 화면 공간에만 있어 이력에 넣지 않는다(마루가 지나면 바로 사라진다), 바닥 높이를 Compute에서 읽게 되면 넣는다.
    const bool hasBottom = frontFace && depth.HasBackground && !depth.IsOccluded; // 물속에서 보면 배경이 수면 위라 해안 판정이 없다
    // 항적 거품(B2)은 파도와 관계없이 더한다(파도 없는 호수의 배도 남긴다): 버퍼 g(선체 접촉·고물 난류 꼬리) + 항적 높이장 마루가
    // 가파른 곳(기울기 0.15~0.35, 깊은 물 쇄파 한계 약 0.45보다 낮게 시작). 작은 배의 V자 팔은 완만해 대부분 뱃머리 근처에만 생긴다.
    // shortcut: 높이장 마루 거품은 지속되지 않는다(마루와 함께 움직인다), V자 팔에 남는 거품 줄이 필요하면 버퍼에 넣는다.
    const float2 history = WaterFoamHistorySample(input.RestXZ, input.WaveShading.x);
    const float wakeCrest = wake.x > 0.0f ? smoothstep(0.15f, 0.35f, length(wake.yz)) : 0.0f;
    const float historyFold = waves ? input.WaveScale * history.x : 0.0f;
    const float crestCoverage = waves ? saturate((max(1.0f - surface.Jacobian, historyFold) - 0.2f) * 2.0f) : 0.0f;
    const float shoreWidth = max(gMaterial.shoreFoamWidth, 0.01f);
    // 정점 보간 WorldPos.y 대신 픽셀 해석 파도 높이(RestWaterLevel + surface.Elevation)로 수심을 구해 1m 수면 메시 삼각형 패싯을 제거한다.
    const float smoothWaterY = waves ? (input.RestWaterLevel + surface.Elevation) : input.WorldPos.y;
    const float smoothVerticalDepth = max(0.0f, smoothWaterY - depth.BackgroundPosition.y);
    // 수직 수심(완만한 해안)과 시선상 수면-배경 거리(가파른 바위·절벽 측면)를 결합해 물체 접촉 거품까지 자연스럽게 형성한다.
    const float contactDepth = min(smoothVerticalDepth, depth.OpticalDepth * 0.65f);
    const float shoreBand = hasBottom ? (1.0f - smoothstep(0.0f, shoreWidth * 1.55f, contactDepth)) : 0.0f;
    const float shoreCoverage = shoreBand * 0.12f;
    const float restDepth = input.RestWaterLevel - depth.BackgroundPosition.y;
    const float breakingCoverage = waves && hasBottom ? smoothstep(0.35f, 0.68f, surface.Elevation / max(restDepth, 0.08f)) : 0.0f;
    const float edgeCoverage = (shoreCoverage + breakingCoverage * 0.65f) * WaterFoamPatchiness(input.RestXZ, input.WaveShading.x);
    const float foamCoverage = saturate((crestCoverage + edgeCoverage + history.y + wakeCrest) * max(gMaterial.foamStrength, 0.0f));
    const float shoreZone = shoreBand * saturate(gMaterial.foamStrength);
    // Phase Q4/L6: 착수 풀(history.y) C2-연속 회전 FBM 기반 3단계 유기적 포말 (격자·직선 그물망 0%)
    const float plungeZone = smoothstep(0.02f, 0.28f, history.y) * saturate(gMaterial.foamStrength);
    const float boilCore = smoothstep(0.26f, 0.82f, history.y) * saturate(gMaterial.foamStrength);

    float plungeOrganic = 0.0f;
    float plungeFine = 0.0f;
    if (plungeZone > 0.005f)
    {
        plungeOrganic = PlungeRotatedFbm(flowXZ * 0.68f, rippleTime, plungeFine);
        if (boilCore > 0.01f)
        {
            // 미세 기포 끓어오름 법선 요동 (축 정렬 없는 회전 고주파 노이즈)
            const float2 boilSlope = float2(
                PlungeSmoothNoise(flowXZ * 3.1f + float2(1.2f, -0.9f) * rippleTime) - 0.5f,
                PlungeSmoothNoise(flowXZ * 3.1f + float2(-0.8f, 1.3f) * rippleTime + 7.4f) - 0.5f) * (boilCore * 0.34f);
            const float2 slope = -N.xz / max(N.y, 0.05f) + boilSlope;
            N = normalize(float3(-slope.x, 1.0f, -slope.y));
        }
    }
    // 수면 바로 아래 잠긴 방울 층(R5c-2): 같은 덮임의 70%를 다른 무늬 위치에서 읽는다.
    const float2 submergedOffset = float2(3.7f, -5.3f);
    // 착수 풀 영역에서는 바다용 고대비 직선 그물망(WaterFoamMask) 기여를 억제하고 유기적 포말로 대체
    const float baseFoamCoverage = saturate((crestCoverage + edgeCoverage + history.y * lerp(1.0f, 0.16f, plungeZone) + wakeCrest) * max(gMaterial.foamStrength, 0.0f));
    float foamThickness, submergedThickness;
    float foam = WaterFoamMask(flowXZ, rippleTime, baseFoamCoverage, foamThickness);
    float submerged = WaterFoamMask(flowXZ + submergedOffset, rippleTime, foamCoverage * 0.7f, submergedThickness);
    [branch] if (flowing)
    {
        float otherThickness;
        foam = lerp(WaterFoamMask(flowXZOther, rippleTime, baseFoamCoverage, otherThickness), foam, flowWeight);
        foamThickness = lerp(otherThickness, foamThickness, flowWeight);
        submerged = lerp(WaterFoamMask(flowXZOther + submergedOffset, rippleTime, foamCoverage * 0.7f, otherThickness), submerged, flowWeight);
    }
    if (plungeZone > 0.005f)
    {
        // 도메인 워프된 교차 기포(sqrt(A*B))로 보로노이 그물망을 제거하고 C2 회전 FBM 기포 구름과 결합
        const float2 plungeWarp = (plungeOrganic - 0.5f) * float2(0.85f, -0.72f);
        const float2 texMicroA = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, (flowXZ + plungeWarp) * 0.36f + float2(0.06f, -0.05f) * rippleTime, 1.5f).ra;
        const float2 texMicroB = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, mul(float2x2(0.8f, -0.6f, 0.6f, 0.8f), (flowXZ - plungeWarp) * 0.63f) - float2(0.07f, 0.08f) * rippleTime, 1.5f).ra;
        const float microBubbles = (texMicroA.y >= 0.5f && texMicroB.y >= 0.5f)
            ? lerp(plungeFine, sqrt(max(texMicroA.x * texMicroB.x, 0.0f)), 0.34f)
            : plungeFine;

        const float outerThreshold = lerp(0.58f, 0.24f, saturate(history.y * 1.15f));
        const float organicWisps = smoothstep(outerThreshold - 0.15f, outerThreshold + 0.24f, plungeOrganic);
        const float outerFade = smoothstep(0.02f, 0.38f, history.y);
        const float wispyFilm = organicWisps * outerFade * lerp(0.32f, 0.78f, microBubbles) * saturate(gMaterial.foamStrength);
        const float coreCream = boilCore * smoothstep(0.20f, 0.72f, plungeOrganic * 0.65f + microBubbles * 0.35f) * 0.84f;

        foam = max(foam * lerp(1.0f, 0.25f, plungeZone), max(wispyFilm, coreCream));
        foamThickness = max(foamThickness * lerp(1.0f, 0.35f, plungeZone), saturate(wispyFilm * 0.55f + coreCream * 0.95f));
    }
    // 해안선·바위 접촉 유기적 포말: C2 회전 FBM 도메인 워프 + 비조화 매크로 군집으로 그물망 패턴과 반복 띠를 원천 제거한다.
    if (shoreZone > 0.005f)
    {
        float shoreFine = 0.0f;
        const float shoreOrganic = PlungeRotatedFbm(flowXZ * 0.82f, rippleTime * 0.68f, shoreFine);
        const float2 shoreWarp = float2(shoreOrganic - 0.5f, shoreFine - 0.5f) * 1.15f;
        const float2 shoreTexA = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, (flowXZ + shoreWarp) * 0.43f + float2(0.04f, -0.03f) * rippleTime, 1.0f).ra;
        const float2 shoreTexB = g_WaterFoamCaustics.SampleLevel(g_WaterRippleSampler, mul(float2x2(0.8f, -0.6f, 0.6f, 0.8f), (flowXZ - shoreWarp) * 0.79f) - float2(0.05f, 0.04f) * rippleTime, 1.0f).ra;
        const float shoreBubbles = (shoreTexA.y >= 0.5f && shoreTexB.y >= 0.5f)
            ? lerp(shoreFine, sqrt(max(shoreTexA.x * shoreTexB.x, 0.0f)), 0.32f)
            : shoreFine;
        const float shoreMacro = saturate(WaterFoamPatchiness(flowXZ * 0.55f, rippleTime * 0.40f) * 0.55f + 0.15f);

        const float warpedDepth = max(0.0f, contactDepth + (shoreOrganic - 0.5f) * shoreWidth * 0.65f);
        const float warpedBand = (1.0f - smoothstep(0.0f, shoreWidth * 1.45f, warpedDepth)) * lerp(0.45f, 1.15f, shoreMacro);
        const float contactEdgeFeather = smoothstep(0.0f, 0.045f, contactDepth);

        const float swashPhase = warpedDepth * (10.5f / max(shoreWidth, 0.35f)) - rippleTime * 1.65f + (shoreOrganic - 0.5f) * 4.2f;
        const float swashRing = pow(saturate(0.5f + 0.5f * sin(swashPhase)), 3.0f)
            * smoothstep(0.05f, 0.35f, warpedBand) * (1.0f - smoothstep(0.70f, 0.96f, warpedBand));

        const float foamPattern = saturate(shoreBubbles * 0.52f + shoreOrganic * 0.48f);
        const float innerCollar = smoothstep(0.66f, 0.96f, warpedBand)
            * smoothstep(0.32f, 0.76f, foamPattern) * contactEdgeFeather;
        const float laceThreshold = lerp(0.80f, 0.34f, saturate(warpedBand * 0.85f + swashRing * 0.55f));
        const float laceMask = smoothstep(laceThreshold - 0.14f, laceThreshold + 0.18f, foamPattern);
        const float outerLace = laceMask * smoothstep(0.04f, 0.50f, warpedBand + swashRing * 0.50f)
            * lerp(0.25f, 0.78f, shoreBubbles) * contactEdgeFeather;

        const float shoreFoam = saturate(max(innerCollar * 0.78f, outerLace * 0.70f) * saturate(gMaterial.foamStrength));
        const float shoreFoamThick = saturate(innerCollar * 0.82f + outerLace * 0.45f);

        foam = max(foam, shoreFoam);
        foamThickness = max(foamThickness, shoreFoamThick);
        submerged = max(submerged, warpedBand * smoothstep(0.34f, 0.80f, foamPattern) * 0.32f * contactEdgeFeather * saturate(gMaterial.foamStrength));
    }
    if (depth.IsOccluded || !WaterSurfaceVisibleFace(frontFace, input))
        discard;
    const float roughness = WaterEffectiveRoughness(clamp(gMaterial.roughness, 0.02f, 1.0f), surface.SlopeVariance);
    // 보이는 뒷면은 카메라가 물속이라는 뜻이다(WaterSurfaceVisibleFace).
    if (!frontFace)
        return float4(ShadeWaterUnderside(surface.Normal, V, input.WorldPos, depth, roughness, foam, absorption, backscattering, legacyZenith), 1.0f);

    const float3 transmittance = WaterTransmittance(absorption + backscattering, pathLength);
    // 수중 바닥 휘도 기반 그림자 마스킹 + 수심 초점 엔벨로프(0.05m~3m) + 과포화 소프트 압축으로 과도한 형광 커스틱 억제
    const float3 rawSceneColor = g_SceneColor.Sample(g_PassSampler, refractedUV).rgb;
    const float bedLuma = dot(rawSceneColor, float3(0.2126f, 0.7152f, 0.0722f));
    const float causticShadowMask = smoothstep(0.035f, 0.24f, bedLuma);
    const float causticDepthMask = smoothstep(0.05f, 0.38f, bottomDepth) * exp(-bottomDepth * 0.48f);
    const float causticFoamBlock = 1.0f - saturate(foam * 1.25f);
    const float causticEnvelope = causticShadowMask * causticDepthMask * causticFoamBlock;
    float3 chromaticCaustics = 1.0f.xxx;
    if (gMaterial.causticStrength > 0.0f && waterLighting.HasSceneLighting != 0u && causticEnvelope > 0.005f)
    {
        const float3 rawAnim = EvaluateUnifiedAnimatedCaustics(refractedBottom.xyz - flowShift, bottomDepth, rippleTime,
            waterLighting.SunDirection, max(gMaterial.causticStrength, 0.0f) * 0.22f, 0.012f);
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
    const float3 skyDir = normalize(float3(reflectionDir.x, max(reflectionDir.y, 0.0f), reflectionDir.z) + float3(0.0f, 1.0e-3f, 0.0f));
    float3 sky = SampleWaterSurfaceSky(skyDir, roughness, legacyZenith);
    if (WATER_SURFACE_DEBUG == 3u && waterLighting.HasSceneLighting != 0u)
        sky = lerp(waterLighting.SkyHorizon, waterLighting.SkyZenith, skyDir.y) * waterLighting.IBLIntensity;
    float3 reflection = lerp(sky, body, smoothstep(0.0f, 0.15f, -reflectionDir.y));
    if (WATER_SURFACE_DEBUG != 3u)
    {
        float ssrConfidence = 0.0f;
        const float3 ssrColor = WaterAboveSurfaceReflection(reflectionDir, input.WorldPos, roughness, ssrConfidence);
        reflection = lerp(reflection, ssrColor, ssrConfidence);
    }
    if (WATER_SURFACE_DEBUG == 1u)
        return float4(reflection * fresnel, 1.0f);
    if (WATER_SURFACE_DEBUG == 2u)
        return float4(body * (1.0f - fresnel), 1.0f);
    // 잠긴 방울(R5c-2) + Phase Q4/L6 착수 풀 깊은 수중 청록 기포 구름(Turquoise Aerated Plume):
    // 도메인 왜곡 유기적 포말(plungeOrganic)을 공유해 수중 에메랄드 기포와 수면 포말이 한 몸처럼 소용돌이친다.
    const float3 extinction = absorption + backscattering;
    const float plumeNoise = (plungeZone > 0.005f) ? plungeOrganic : WaterValueNoise2D(flowXZ * 0.85f + float2(0.25f, -0.2f) * rippleTime);
    const float deepPlume = smoothstep(0.03f, 0.60f, history.y) * lerp(0.50f, 1.20f, plumeNoise) * saturate(bottomDepth / 0.45f);
    const float submergedCover = saturate(submerged * lerp(0.60f, 0.28f, plungeZone) * saturate(bottomDepth / 0.3f) + deepPlume * 0.52f);
    const float3 plumeTint = lerp(exp(-extinction * 0.6f), exp(-extinction * 0.42f) * float3(0.72f, 1.18f, 1.15f), saturate(deepPlume));
    const float3 bubbleBody = lerp(body, WaterFoamRadiance(N, 1.0f, extinction, legacyZenith) * plumeTint, submergedCover);
    // 수면 거품은 반사·정반사·물 몸체를 모두 가리는 층이다. 덮는 정도와 색은 두께를 따른다(WaterFoamMask, WaterFoamRadiance).
    // U1: Add micro-normal wet foam specular sheen so foam transitions catch sunlight cleanly.
    const float2 foamGrad = float2(ddx(foamThickness), ddy(foamThickness));
    const float3 foamWetSpec = waterLighting.HasSceneLighting != 0u
        ? EvaluateUnifiedWetFoamSpecular(N, foamGrad, V, waterLighting.SunDirection, waterLighting.SunColor, waterLighting.SunIntensity, foamThickness)
        : 0.0f.xxx;
    const float3 foamLit = WaterFoamRadiance(N, foamThickness, extinction, legacyZenith) + foamWetSpec;
    const float3 color = lerp(lerp(bubbleBody, reflection, fresnel) + WaterSunSpecular(N, V, roughness),
        foamLit, foam);

    // 굴절된 장면색에는 이미 대기·안개가 들어 있으므로 그 몫(투과분)은 다시 적용하지 않는다.
    // ApplyWaterAtmosphere는 넘긴 값에 (1 - surfaceWeight)를 곱해 이미 대기가 적용된 몫으로 본다.
    // 그 몫이 transmitted × (1 - fresnel) × (1 - foam) × (1 - 잠긴 방울)이 되게 나눠 넘긴다.
    const float meanTransmittance = dot(transmittance, 1.0f / 3.0f);
    const float surfaceWeight = 1.0f - (1.0f - fresnel) * (1.0f - foam) * (1.0f - submergedCover) * meanTransmittance;
    return float4(ApplyWaterAtmosphere(color, input.WorldPos, commonData.CameraPos, surfaceWeight,
        transmitted / max(meanTransmittance, 1.0e-4f)), 1.0f);
}
