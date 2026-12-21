#include "shading_flags.hlsli"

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
SamplerState textureSampler : register(s0, space1);

float3 DecodeSpriteSRGB(float3 srgb)
{
    srgb = max(srgb, 0.0f);
    float3 lo = srgb / 12.92f;
    float3 hi = pow((srgb + 0.055f) / 1.055f, 2.4f);
    return lerp(hi, lo, step(srgb, 0.04045f.xxx));
}

PS_OUTPUT main(PS_INPUT input)
{
    float4 texSample = texSampler.Sample(textureSampler, input.TexCoord);
    if (input.SpriteMeta.x > 0.5f)
        texSample.rgb = DecodeSpriteSRGB(texSample.rgb);

    float4 texColor = texSample * input.Color;

    // 불투명 G-Buffer 패스는 Masked(0.5) 기준을 적용해 반투명 AA 외곽선이 검은 테두리로 남지 않게 한다.
    clip(texColor.a - 0.5f);
    if (texColor.a < 0.5f) discard;

    PS_OUTPUT output;
    output.Diffuse = float4(texColor.rgb, 1.0f);
    // 2D 스프라이트는 Z축을 바라보는 기본 노멀(0, 0, -1 -> 0.5, 0.5, 0.0) 대신 Unlit 플래그를 기록
    output.Normal = float4(0.5f, 0.5f, 1.0f, PackShadingData(SHADING_MODEL_UNLIT, 0u));
    output.PBR = float4(1.0f, 0.0f, 0.0f, 1.0f);
    // 일반 스프라이트 과노출(albedo + emission 중복 더하기) 방지: 기본 Emission은 0
    // HDR 발광(파티클 등 color > 1.0)일 때만 초과분을 Emission으로 전달하여 블룸 연동
    float3 hdrEmission = max(texColor.rgb - float3(1.0f, 1.0f, 1.0f), float3(0.0f, 0.0f, 0.0f));
    output.Emission = float4(hdrEmission, 1.0f);
    output.Picking = input.PickingId;
    output.ShadingData = DEFAULT_SHADING_DATA;
    return output;
}
