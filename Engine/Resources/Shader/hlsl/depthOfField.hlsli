// 피사계 심도 공용 선언. DepthOfFieldEffect.cpp의 DepthOfFieldShaderParams, DepthOfField.h의 ComputeDepthOfFieldCoC와 맞춘다.
#ifndef DEPTH_OF_FIELD_HLSLI
#define DEPTH_OF_FIELD_HLSLI

struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

struct DepthOfFieldParams
{
    float3 CameraPosition;
    float FocusDistance;   // m
    float3 CameraForward;  // 카메라가 바라보는 방향(월드)
    float HalfRange;       // FocusRange 식: 선명한 폭의 절반 (m)
    float InvTransition;   // FocusRange 식: 1 / 흐림이 최대가 되기까지의 거리
    float LensScale;       // PhysicalLens 식: 무한히 먼 곳의 CoC (전체 해상도 픽셀)
    float MaxRadius;       // CoC 상한 (전체 해상도 픽셀)
    uint Mode;             // 0: FocusRange, 1: PhysicalLens
    float2 SourceSize;     // 전체 해상도
    float2 InvSourceSize;
    float2 HalfSize;       // 절반 해상도
    float2 InvHalfSize;
    uint NearPass;         // 흐림 패스: 0이면 뒤쪽, 1이면 앞쪽
    uint DilateTiles;      // 앞쪽 CoC 타일을 넓히는 반지름 (타일)
    uint UseTranslucentDepth; // 1이면 반투명 깊이 텍스처를 읽는다
    float Padding;
    float4x4 InvProjection;   // D32_FLOAT 깊이 → 뷰 공간 Z 복원용
};

ConstantBuffer<DepthOfFieldParams> gDof : register(b0, space3);
SamplerState gLinearClamp : register(s0, space3);

// 하늘은 무한히 먼 곳으로 본다.
static const float DOF_SKY_DEPTH = 1.0e9f;

// G-Buffer 알베도의 a가 0.01보다 작거나 깊이가 1.0(하늘)이면 표면이 없다.
float DofViewDepth(float2 uv, float ndcDepth, float diffuseAlpha)
{
    if (diffuseAlpha < 0.01f || ndcDepth >= 0.99999f)
        return DOF_SKY_DEPTH;
    const float4 viewH = mul(gDof.InvProjection, float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), ndcDepth, 1.0f));
    return viewH.z / max(abs(viewH.w), 1e-6f);
}

// 가장 앞 반투명 표면(translucentDepth > 0)이 G-Buffer 표면보다 앞이면 그 거리를 쓴다.
// 반투명이 덮은 픽셀은 뒤에 비치는 표면까지 반투명 표면의 거리로 흐려진다.
float DofSurfaceDepth(float opaqueDepth, float translucentDepth)
{
    if (gDof.UseTranslucentDepth != 0u && translucentDepth > 0.0f)
        return min(opaqueDepth, translucentDepth);
    return opaqueDepth;
}

// 시선 방향 거리 z(m)의 흐림 반지름. 앞은 음수, 뒤는 양수다.
float DofComputeCoC(float z)
{
    z = max(z, 0.001f);
    float coc;
    if (gDof.Mode == 1u)
    {
        coc = gDof.LensScale * (1.0f - gDof.FocusDistance / z);
    }
    else
    {
        const float offset = z - gDof.FocusDistance;
        const float blur = saturate((abs(offset) - gDof.HalfRange) * gDof.InvTransition);
        coc = (offset < 0.0f ? -1.0f : 1.0f) * gDof.MaxRadius * blur;
    }
    return clamp(coc, -gDof.MaxRadius, gDof.MaxRadius);
}

#endif
