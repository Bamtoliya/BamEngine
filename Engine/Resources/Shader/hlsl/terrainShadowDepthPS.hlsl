// terrainPS와 같은 구멍 마스크(t11, space3)와 기준값(>= 0.5)으로 그림자 픽셀을 절단해 G-Buffer와 경계를 일치시킨다.
struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

Texture2D<float> terrainHoleMask : register(t11, space3);
SamplerState terrainShadowSampler : register(s0, space1);

void main(PS_INPUT input)
{
    if (terrainHoleMask.Sample(terrainShadowSampler, input.TexCoord) >= 0.5f)
        clip(-1);
}
