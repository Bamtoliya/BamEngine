#include "shading_flags.hlsli"

// 조명 받는 스프라이트 파티클(메시→파티클 등). gbufferSpritePS와 같되 DEFAULT_LIT과 실제 법선을 쓴다.
// 법선은 gbufferSpriteVS가 월드 행렬로 돌린 사각형 법선이다(표면 원판이면 표면 법선). 양면이므로 뒷면이면 뒤집는다.
struct PS_INPUT
{
    float4 Position                 : SV_POSITION;
    float3 WorldPos                 : WORLD_POSITION;
    float3 Normal                   : NORMAL;
    float2 TexCoord                 : TEXCOORD0;
    float3 Tangent                  : TANGENT;
    float4 Color                    : COLOR0;
    nointerpolation float PickingId : TEXCOORD5;
    float4 ParticleData             : TEXCOORD1;
    nointerpolation float3 SpriteMeta : TEXCOORD6;
};

struct PS_OUTPUT
{
    float4 Diffuse  : SV_TARGET0;
    float4 Normal   : SV_TARGET1;
    float4 PBR      : SV_TARGET2;
    float4 Emission : SV_TARGET3;
    float  Picking  : SV_TARGET4;
    float4 ShadingData : SV_TARGET5;
};

Texture2D texSampler : register(t0, space1);
Texture2D normalSampler : register(t1, space1);
SamplerState textureSampler : register(s0, space1);

float3 DecodeSpriteSRGB(float3 srgb)
{
    srgb = max(srgb, 0.0f);
    float3 lo = srgb / 12.92f;
    float3 hi = pow((srgb + 0.055f) / 1.055f, 2.4f);
    return lerp(hi, lo, step(srgb, 0.04045f.xxx));
}

PS_OUTPUT main(PS_INPUT input, bool isFrontFace : SV_IsFrontFace)
{
    float4 texSample = texSampler.Sample(textureSampler, input.TexCoord);
    if (input.SpriteMeta.x > 0.5f)
        texSample.rgb = DecodeSpriteSRGB(texSample.rgb);

    float4 texColor = texSample * input.Color;
    clip(texColor.a - 0.5f); // Masked: 반투명 가장자리는 버린다

    float3 baseNormal = isFrontFace ? input.Normal : -input.Normal;
    float3 N = (dot(baseNormal, baseNormal) > 1e-6f) ? normalize(baseNormal) : float3(0.0f, 0.0f, 1.0f);

    // t1, space1 노멀 맵이 유효하게 바인딩된 경우 TBN 변환을 적용한다.
    // 미바인딩(0,0,0), 영벡터(0.5,0.5,0.5), 평탄 노멀(0.5,0.5,1.0) 시 기존 N으로 안전 폴백한다.
    float3 normalSample = normalSampler.Sample(textureSampler, input.TexCoord).xyz;
    if (dot(normalSample, normalSample) > 1e-6f)
    {
        float3 tangentNormal = normalSample * 2.0f - 1.0f;
        const float2 flipSign = float2(
            input.SpriteMeta.y < 0.0f ? -1.0f : 1.0f,
            input.SpriteMeta.z < 0.0f ? -1.0f : 1.0f);
        tangentNormal.xy *= flipSign;

        float tangentNormalLenSq = dot(tangentNormal, tangentNormal);
        float tangentLenSq = dot(input.Tangent, input.Tangent);
        if (tangentNormalLenSq > 1e-6f && tangentLenSq > 1e-6f)
        {
            tangentNormal *= rsqrt(tangentNormalLenSq);
            float3 T = normalize(input.Tangent);
            float3 B = cross(N, T);
            float bitangentLenSq = dot(B, B);
            if (bitangentLenSq > 1e-6f)
            {
                B *= rsqrt(bitangentLenSq);
                float3 worldNormal = T * tangentNormal.x + B * tangentNormal.y + N * tangentNormal.z;
                float worldNormalLenSq = dot(worldNormal, worldNormal);
                if (worldNormalLenSq > 1e-6f)
                    N = worldNormal * rsqrt(worldNormalLenSq);
            }
        }
    }

    PS_OUTPUT output;
    output.Diffuse = float4(saturate(texColor.rgb), 1.0f);
    output.Normal = float4(N * 0.5f + 0.5f, PackShadingData(SHADING_MODEL_DEFAULT_LIT, FLAG_RECEIVE_SHADOWS | FLAG_APPLY_SSAO));
    output.PBR = float4(0.8f, 0.0f, 0.5f, 1.0f); // roughness, metallic, cavity, ao
    // 색이 1을 넘는 부분(HDR 발광)만 Emission으로 보내 블룸과 이어지게 한다.
    output.Emission = float4(max(texColor.rgb - 1.0f, 0.0f), 1.0f);
    output.Picking = input.PickingId;
    output.ShadingData = DEFAULT_SHADING_DATA;
    return output;
}
