// 하이브리드 폭포 코어 수막 리본 정점 셰이더 (Phase Q6)
// C++ Draw(12*24*6 = 1728 정점)를 그대로 활용해 3겹 x 6 x 16 = 288 쿼드 입체 곡면 수막을 생성한다.
#include "common.hlsli"

static const uint CORE_LAYERS = 3u;  // 앞/중간/뒤 3겹 입체 볼륨 수막 (PBF 중심선 spinePos 대칭)
static const uint CORE_SEG_U  = 6u;  // 가로 분할
static const uint CORE_SEG_V  = 16u; // 세로(낙하) 분할
static const uint CORE_QUADS_PER_LAYER = CORE_SEG_U * CORE_SEG_V; // 96 quads * 3 = 288 quads

cbuffer CoreSheetParams : register(b0, space3)
{
    float4 EmitWorldAndHalfWidth;    // xyz: 에미터 월드 중심, w: 가로 반폭(m)
    float4 AxisXAndThickness;        // xyz: 에미터 가로 축(단위), w: 에미터 두께 반폭(m)
    float4 VelWorldAndFallTime;      // xyz: 초기 월드 속도, w: 총 낙하 시간(s)
    float4 AccelWorldAndOpacity;     // xyz: 중력+바람 월드 가속도, w: CoreSheetOpacity
    float4 AbsorptionAndBackscatter; // rgb: 호수 Absorption, w: Backscattering
    float4 ScatterTintAndRoughness;  // rgb: ScatterTint, w: Roughness
    float4 FogSettings;              // x: density, y: fogHeight, z: heightFalloff, w: maxDistance
    float4 FogColorAndWaterFlag;     // rgb: fogColor, w: useWaterLighting(1/0)
    float4 SunDirAndIntensity;       // xyz: toSun, w: intensity
    float4 SunColorAndTranslucent;   // rgb: sunColor, w: hasTranslucentDepth(1/0)
    float4 ScrollAndWaterY;          // x: CoreSheetScrollSpeed, y: waterY, z/w: pad
};

struct VSOutput
{
    float4 Position    : SV_POSITION;
    float2 SheetUV     : TEXCOORD0; // x: 0..1 가로, y: 0..1 위→아래
    float3 WorldPos    : TEXCOORD1;
    float3 WorldNormal : TEXCOORD2;
    float  ViewZ       : TEXCOORD3;
    float2 LayerInfo   : TEXCOORD4; // x: layerSigned(-1..1), y: layerSeed
};

static const uint2 kTriOffsets[6] = {
    uint2(0u, 0u), uint2(1u, 0u), uint2(1u, 1u),
    uint2(0u, 0u), uint2(1u, 1u), uint2(0u, 1u)
};

VSOutput main(uint vertexId : SV_VertexID)
{
    VSOutput output;
    uint quadIdx = vertexId / 6u;
    uint cornerIdx = vertexId % 6u;
    uint layerIdx = min(quadIdx / CORE_QUADS_PER_LAYER, CORE_LAYERS - 1u);
    uint localQuad = quadIdx % CORE_QUADS_PER_LAYER;
    uint cellU = localQuad % CORE_SEG_U;
    uint cellV = localQuad / CORE_SEG_U;

    uint2 gridPt = uint2(cellU, cellV) + kTriOffsets[cornerIdx];
    float u = float(gridPt.x) / float(CORE_SEG_U);
    float v = float(gridPt.y) / float(CORE_SEG_V);

    // v를 1.12까지 연장하고 상단 시작점을 +0.62m까지 올려 PBF 압력 팽창 상단부와 호수 수면을 빈틈없이 커버
    float fallTime = max(VelWorldAndFallTime.w, 0.25f);
    float t = v * fallTime * 1.12f;

    float3 emitWorld = EmitWorldAndHalfWidth.xyz + float3(0.0f, 0.62f, 0.0f);
    float halfWidth = max(EmitWorldAndHalfWidth.w, 0.2f);
    float3 vel0 = VelWorldAndFallTime.xyz;
    float3 accel = AccelWorldAndOpacity.xyz;
    // InitialVelocity의 수평 방향(XZ)을 바꾸면 거품막 가로축(axisX)도 흐름 방향에 수직으로 자동 회전해 PBF 유체와 정렬한다.
    float2 velHorizXZ = vel0.xz + accel.xz * (0.35f * fallTime);
    float velHorizLen = length(velHorizXZ);
    float3 axisX = (velHorizLen > 0.20f)
        ? normalize(float3(-velHorizXZ.y, 0.0f, velHorizXZ.x))
        : normalize(AxisXAndThickness.xyz + float3(1e-5f, 0.0f, 0.0f));
    float halfDepth = max(AxisXAndThickness.w, 0.12f);

    // 실제 PBF 입자와 동일한 중력 + 바람 포물선 중심선(spinePos) 및 흐름 접선(tangent)
    float3 spinePos = emitWorld + vel0 * t + 0.5f * accel * (t * t);
    float3 tangent = normalize(vel0 + accel * t + float3(0.0f, -1e-4f, 0.0f));
    float3 sheetNormal = normalize(cross(tangent, axisX) + float3(0.0f, 0.0f, 1e-4f));

    // 3겹 레이어를 spinePos 기준으로 앞/중간/뒤 대칭 배치 (PBF 실제 앞뒤 두께 안에 밀착시켜 측면 돌출 방지)
    float layerSigned = (float(layerIdx) - 1.0f);
    float depthSpread = halfDepth * lerp(0.85f, 1.20f, v);
    float depthOffset = layerSigned * depthSpread * 0.78f;
    // 중앙(u=0.5)에 살짝만 볼록함을 주되 앞/뒤 층은 서로 반대 방향 아치를 주어 입체 원통형 단면 형성
    float arch = (sin(u * 3.14159265f) - 0.5f) * (halfDepth * 0.32f) * (layerSigned != 0.0f ? layerSigned : 0.25f);

    // PBF 압력 팽창(1.10 -> 1.42) + 좌우 바람 방향 꼬리(Downwind Wind Shear)만 비대칭 확장
    float uSigned = u * 2.0f - 1.0f;
    float spreadWidth = halfWidth * lerp(1.10f, 1.42f, v) * (layerIdx == 1u ? 1.0f : 0.96f);
    float lateral = uSigned * spreadWidth;

    float3 windHoriz = float3(accel.x, 0.0f, accel.z);
    float windAlongX = dot(windHoriz, axisX);
    float windSign = (windAlongX >= 0.0f) ? 1.0f : -1.0f;
    float downwindMask = saturate((uSigned * windSign + 0.22f) / 1.22f);
    float3 windShear = axisX * (windAlongX * 0.38f * t * t * downwindMask);

    float3 worldPos = spinePos + axisX * lateral + sheetNormal * (depthOffset + arch) + windShear;

    // 측면에서도 부드럽게 빛을 받는 입체 곡면 법선
    float3 curvedNormal = normalize(sheetNormal * (layerSigned < 0.0f ? -1.0f : 1.0f) + axisX * ((u * 2.0f - 1.0f) * 0.45f));
    float3 viewPos = mul(commonData.View, float4(worldPos, 1.0f)).xyz;

    output.Position = mul(commonData.ViewProjection, float4(worldPos, 1.0f));
    output.SheetUV = float2(u, v);
    output.WorldPos = worldPos;
    output.WorldNormal = curvedNormal;
    output.ViewZ = viewPos.z;
    output.LayerInfo = float2(layerSigned, float(layerIdx) * 0.37f);
    return output;
}
