#include "common.hlsli"
#include "matrix.hlsli"

struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float2 NDC : TEXCOORD0;
};

struct PS_OUTPUT
{
    float4 Color : SV_TARGET;
    float Depth : SV_Depth;
};

// Grid.cpp의 depthParams (b1, space3)
struct GridDepthParams
{
    float2 JitterNDC; // 깊이 타깃을 그린 카메라의 TAA 지터. 끄면 0
    float2 _pad;
};
ConstantBuffer<GridDepthParams> gDepthParams : register(b1, space3);

// 뷰 공간에서 언프로젝션 후 InvView의 회전 성분((float3x3))만 적용해 카메라 기준 상대 좌표를 구한다.
// InvViewProjection의 큰 카메라 이동 항을 거치지 않으므로 원점에서 수만 m 멀어져도 정밀도가 깨지지 않는다.
void ComputeCameraRelativeRay(float2 ndc, out float3 relOrigin, out float3 rayDir)
{
    float4 viewNear = mul(commonData.InvProjection, float4(ndc, 0.0f, 1.0f));
    float4 viewFar  = mul(commonData.InvProjection, float4(ndc, 0.5f, 1.0f));
    float3 nearV = viewNear.xyz / viewNear.w;
    float3 farV  = viewFar.xyz / viewFar.w;

    float3x3 invViewRot = (float3x3)commonData.InvView;
    relOrigin = mul(invViewRot, nearV);
    rayDir    = mul(invViewRot, farV - nearV);
}

float4 EvaluateGridLayer(float2 relXZ, float2 cameraXZ, float scale, float lineWidth, float3 lineColor, float maxAlpha)
{
    // 큰 월드 좌표를 만들지 않고 relXZ * scale + frac(cameraXZ * scale)로 작은 수 범위에서만 계산한다.
    float2 camFrac = frac(cameraXZ * scale);
    float2 coordinate = relXZ * scale + camFrac;
    float2 derivative = max(fwidth(coordinate), float2(1e-5f, 1e-5f));
    float2 grid = abs(frac(coordinate - 0.5f) - 0.5f) / derivative;
    float lineDist = min(grid.x, grid.y) / max(lineWidth, 0.1f);
    float lineAlpha = 1.0f - min(lineDist, 1.0f);

    // 1픽셀 안에 격자가 과밀해지는 나이퀴스트 한계 이상에서는 부드럽게 페이드아웃해 모아레를 차단한다.
    float maxDeriv = max(derivative.x, derivative.y);
    float nyquistFade = 1.0f - smoothstep(0.2f, 0.65f, maxDeriv);
    return float4(lineColor, lineAlpha * nyquistFade * maxAlpha);
}

float4 BlendOver(float4 dst, float4 src)
{
    float outA = src.a + dst.a * (1.0f - src.a);
    float3 outRGB = (outA > 1e-5f) ? ((src.rgb * src.a + dst.rgb * dst.a * (1.0f - src.a)) / outA) : float3(0.0f, 0.0f, 0.0f);
    return float4(outRGB, outA);
}

PS_OUTPUT main(PS_INPUT input)
{
    float3 relOrigin;
    float3 rayDirection;
    ComputeCameraRelativeRay(input.NDC, relOrigin, rayDirection);
    if (abs(rayDirection.y) < 1e-5f) discard;

    float t = -(commonData.CameraPos.y + relOrigin.y) / rayDirection.y;
    if (t < 0.0f) discard;

    // 카메라 기준 상대 교차점 (항상 카메라 주변의 작은 값)
    float3 relPos = relOrigin + t * rayDirection;

    // 깊이 타깃의 이 픽셀에는 지터만큼 옮긴 방향의 면이 들어 있다. 카메라 상대 공간에서 바로 투영해 원거리 깊이 정밀도도 보존한다.
    float3 depthRelOrigin;
    float3 depthRayDir;
    ComputeCameraRelativeRay(input.NDC - gDepthParams.JitterNDC, depthRelOrigin, depthRayDir);
    float depthT = abs(depthRayDir.y) >= 1e-5f ? (-(commonData.CameraPos.y + depthRelOrigin.y) / depthRayDir.y) : -1.0f;
    float3 depthRelPos = depthT > 0.0f ? (depthRelOrigin + depthT * depthRayDir) : relPos;
    float3 depthViewPos = mul((float3x3)commonData.View, depthRelPos);
    float4 clipPosition = mul(commonData.Projection, float4(depthViewPos, 1.0f));

    const float2 relXZ = relPos.xz;
    const float2 cameraXZ = commonData.CameraPos.xz;

    // 하위 스케일부터 상위 스케일 순으로 알파 합성 (RGB 과다 가산 및 회색 뭉개짐 방지)
    float4 color = EvaluateGridLayer(relXZ, cameraXZ, 1.0f, 1.0f, float3(0.28f, 0.28f, 0.28f), 0.55f);
    color = BlendOver(color, EvaluateGridLayer(relXZ, cameraXZ, 0.1f, 1.35f, float3(0.38f, 0.38f, 0.38f), 0.75f));
    color = BlendOver(color, EvaluateGridLayer(relXZ, cameraXZ, 0.01f, 1.75f, float3(0.48f, 0.48f, 0.48f), 0.85f));
    color = BlendOver(color, EvaluateGridLayer(relXZ, cameraXZ, 0.001f, 2.0f, float3(0.58f, 0.58f, 0.58f), 0.90f));

    // 월드 X(빨강) / Z(파랑) 축선: 화면 미분 기반 안티앨리어싱
    float2 relDeriv = max(fwidth(relXZ), float2(1e-5f, 1e-5f));
    float2 worldXZ = cameraXZ + relXZ;
    float zAxisAlpha = 1.0f - min(abs(worldXZ.x) / (relDeriv.x * 1.5f), 1.0f);
    float xAxisAlpha = 1.0f - min(abs(worldXZ.y) / (relDeriv.y * 1.5f), 1.0f);
    color = BlendOver(color, float4(0.2f, 0.35f, 1.0f, zAxisAlpha * 0.95f));
    color = BlendOver(color, float4(1.0f, 0.25f, 0.25f, xAxisAlpha * 0.95f));

    // 카메라 높이 기준 거리 페이드 + 지평선 시선 각도 페이드
    float fadeDistance = max(120.0f, abs(commonData.CameraPos.y) * 18.0f);
    float distFade = 1.0f - smoothstep(fadeDistance * 0.35f, fadeDistance, length(relPos));
    float angleFade = smoothstep(0.0f, 0.06f, abs(normalize(rayDirection).y));
    color.a *= distFade * angleFade;
    if (color.a <= 0.001f) discard;

    PS_OUTPUT output;
    output.Color = color;
    output.Depth = saturate(clipPosition.z / clipPosition.w + 0.00005f);
    return output;
}