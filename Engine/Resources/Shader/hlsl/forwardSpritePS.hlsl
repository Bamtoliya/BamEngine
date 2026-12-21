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

Texture2D texSampler : register(t0, space1);
SamplerState textureSampler : register(s0, space1);

float3 DecodeSpriteSRGB(float3 srgb)
{
    srgb = max(srgb, 0.0f);
    float3 lo = srgb / 12.92f;
    float3 hi = pow((srgb + 0.055f) / 1.055f, 2.4f);
    return lerp(hi, lo, step(srgb, 0.04045f.xxx));
}

float4 main(PS_INPUT input) : SV_TARGET0
{
    float4 texSample = texSampler.Sample(textureSampler, input.TexCoord);
    if (input.SpriteMeta.x > 0.5f)
        texSample.rgb = DecodeSpriteSRGB(texSample.rgb);

    float4 texColor = texSample * input.Color;
    clip(texColor.a - 0.005f);
    if (texColor.a < 0.005f) discard;
    return texColor;
}
