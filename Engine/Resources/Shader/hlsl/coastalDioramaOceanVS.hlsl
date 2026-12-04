#include "common.hlsli"
#include "instanceData.hlsli"
#include "oceanWaves.hlsli"

struct VS_INPUT
{
    float3 Position : POSITION;
    float2 TexCoord : TEXCOORD0;
    float4 Color : COLOR;
};

struct VS_OUTPUT
{
    float4 Position : SV_POSITION;
    float3 WorldPos : WORLD_POSITION;
    float3 Normal : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float3 Tangent : TANGENT;
    float4 Color : COLOR0;
    nointerpolation float PickingId : TEXCOORD5;
    float Jacobian : TEXCOORD6;
    nointerpolation float2 WaveShading : TEXCOORD8;
    float2 RestXZ : TEXCOORD9;
};

VS_OUTPUT main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
    const InstanceData instance = g_Instances[instanceId];
    const float3 origin = mul(instance.WorldMatrix, float4(input.Position, 1.0f)).xyz;
    // The authored edge weight is zero on the cut faces, which share the top mesh's waterline.
    const float edgeWeight = input.Color.a;
    const OceanSurface wave = EvaluateOcean(origin.xz * 3.2f, commonData.Time * 0.62f);
    VS_OUTPUT output;
    output.WorldPos = origin + edgeWeight * wave.Offset * float3(0.09f, 0.14f, 0.09f);
    output.Position = mul(commonData.ViewProjection, float4(output.WorldPos, 1.0f));
    output.Normal = normalize(lerp(float3(0.0f, 1.0f, 0.0f), wave.Normal, edgeWeight * 0.448f));
    const float3 tangent = lerp(float3(1.0f, 0.0f, 0.0f), wave.Tangent, edgeWeight * 0.448f);
    output.Tangent = normalize(tangent - output.Normal * dot(tangent, output.Normal));
    output.TexCoord = input.TexCoord;
    output.Color = float4(input.Color.rgb, 1.0f);
    output.PickingId = instance.PickingData.x;
    output.Jacobian = lerp(1.0f, wave.Jacobian, edgeWeight * 0.55f);
    output.WaveShading = float2(commonData.Time, 0.0f);
    output.RestXZ = origin.xz;
    return output;
}
