#include "common.hlsli"

struct VS_INPUT
{
    float3 Position     : POSITION;
    float3 Normal       : NORMAL;
    float2 TexCoord     : TEXCOORD0;
    float3 Tangent      : TANGENT;
    float3 Binormal     : BINORMAL;
    float4 Color        : COLOR;
};

struct VS_OUTPUT
{
    float4 Position     : SV_POSITION;
    float3 Direction    : TEXCOORD0;
};

VS_OUTPUT main(VS_INPUT input)
{
    VS_OUTPUT output;

    // View 행렬의 3x3 회전만 적용하여 카메라 위치 이동에 영향을 받지 않는 무한대 스카이 형성
    float3 viewPos = mul((float3x3)commonData.View, input.Position);

    // 2D/직교 투영에서는 단위 구 메쉬가 화면 중앙에 작은 구로 투영되어 카메라를 따라다니므로,
    // 현재 직교 뷰포트 전체를 덮도록 반경을 확장하고 전방 반구만 최원거리 깊이에 배치한다.
    if (abs(commonData.Projection[3][3]) > 0.5f)
    {
        const float halfWidth = 1.0f / max(abs(commonData.Projection[0][0]), 1e-4f);
        const float halfHeight = 1.0f / max(abs(commonData.Projection[1][1]), 1e-4f);
        const float orthoScale = max(halfWidth, halfHeight) * 4.0f;
        const float4 clipPos = mul(commonData.Projection, float4(viewPos * orthoScale, 1.0f));
        const float dirZ = normalize(viewPos).z;
        // 양면(CullMode::None) 스카이 구의 앞/뒤 반구 Z-fighting 방지: 전방(+Z) 반구가 우선 통과
        const float orthoDepth = 0.99999f - saturate(dirZ * 0.5f + 0.5f) * 1e-5f;
        output.Position = float4(clipPos.x, clipPos.y, orthoDepth, 1.0f);
        output.Direction = input.Position;
        return output;
    }

    float4 clipPos = mul(commonData.Projection, float4(viewPos, 1.0f));

    // 깊이 버퍼(1.0)와의 부동소수점 오차로 인한 Depth Reject를 방지하기 위해 0.99999f 적용
    output.Position = float4(clipPos.x, clipPos.y, clipPos.w * 0.99999f, clipPos.w);
    output.Direction = input.Position;

    return output;
}