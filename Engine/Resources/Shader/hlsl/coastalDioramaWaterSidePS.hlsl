#include "common.hlsli"
#include "waterLighting.hlsli"

struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float3 WorldPos : WORLD_POSITION;
    float3 Normal : NORMAL;
    // Keep the GBufferVS output order so COLOR0 links to the same DXIL register.
    float2 TexCoord : TEXCOORD0;
    float3 Tangent : TANGENT;
    float4 Color : COLOR0;
};

float4 main(PS_INPUT input) : SV_TARGET
{
    const float3 normal = normalize(input.Normal);
    const float3 view = normalize(commonData.CameraPos - input.WorldPos);
    const float fresnel = pow(1.0f - saturate(dot(normal, view)), 4.0f);
    const float3 legacyZenith = float3(0.65f, 0.78f, 0.92f);
    const float3 ambient = WaterAmbientScale(legacyZenith);
    const float3 reflection = SampleWaterSky(reflect(-view, normal), 0.25f, legacyZenith);
    // Use authored depth tint and one layer of alpha blending along the cut face.
    const float3 color = lerp(input.Color.rgb * ambient, reflection, fresnel * 0.15f);
    return float4(color, saturate(input.Color.a + fresnel * 0.14f));
}
