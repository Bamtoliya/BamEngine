#include "terrainSnow.hlsli"

struct VS_INPUT
{
    float3 Position : POSITION;
    float2 TexCoord : TEXCOORD0;
};

struct VS_OUTPUT
{
    float4 Position : SV_POSITION;
    float2 TexCoord : TEXCOORD0;
};

struct ObjectData
{
    float4x4 WorldMatrix;
    float4 PickingData;
    float4 HeightfieldData;
};

ConstantBuffer<ObjectData> ubo : register(b0, space2);
Texture2D<float> heightMap : register(t8, space3); // 머티리얼 범위(t0~t7, space1) 밖. BINDING_LAYOUT.md "지형 바인딩"

VS_OUTPUT main(VS_INPUT input, uint vertexId : SV_VertexID)
{
    VS_OUTPUT output;

    uint width, height;
    heightMap.GetDimensions(width, height);

    const int2 lastIndex = int2(width, height) - 1;
    const float2 cellSpacing = max(ubo.HeightfieldData.yz, float2(1e-6f, 1e-6f));
    const float2 gridCoord = input.Position.xz / cellSpacing + 0.5f * float2(lastIndex);
    const int2 index = clamp(int2(round(gridCoord)), int2(0, 0), lastIndex);

    float3 position = input.Position;
    position.y = heightMap.Load(int3(index, 0)) * ubo.HeightfieldData.x + input.Position.y;

    float4 worldPosition = mul(ubo.WorldMatrix, float4(position, 1.0f));
    worldPosition.y += TerrainSnowHeight(heightMap, index, lastIndex, ubo.HeightfieldData.xyz, ubo.WorldMatrix, worldPosition.xyz);
    output.Position = mul(commonData.ViewProjection, worldPosition);
    output.TexCoord = input.TexCoord;
    return output;
}
