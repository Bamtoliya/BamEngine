#include "terrainSnow.hlsli"

struct VS_INPUT
{
    float3 Position : POSITION;
    float3 Normal : NORMAL;
    float2 TexCoord : TEXCOORD0;
    float3 Tangent : TANGENT;
    float3 Binormal : BINORMAL;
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
};

struct ObjectData
{
    float4x4 WorldMatrix;
    float4 PickingData;
    float4 HeightfieldData;
};

ConstantBuffer<ObjectData> ubo : register(b0, space2);
// BINDING_LAYOUT.md: heightfield textures share the pass SRV table.
Texture2D<float> heightMap : register(t8, space3);
Texture2D<float> neighborNegX : register(t12, space3);
Texture2D<float> neighborPosX : register(t13, space3);
Texture2D<float> neighborNegZ : register(t14, space3);
Texture2D<float> neighborPosZ : register(t15, space3);

VS_OUTPUT main(VS_INPUT input, uint vertexId : SV_VertexID)
{
    VS_OUTPUT output;

    uint width, height;
    heightMap.GetDimensions(width, height);

    const int2 lastIndex = int2(width, height) - 1;
    const float maxHeight = ubo.HeightfieldData.x;
    const float2 cellSpacing = max(ubo.HeightfieldData.yz, float2(1e-6f, 1e-6f));

    // 로컬 XZ 위치에서 전체 높이맵 격자 인덱스를 복원하므로 단일 그리드와 청크/LOD 메시가 같은 경로로 동작한다.
    const float2 gridCoord = input.Position.xz / cellSpacing + 0.5f * float2(lastIndex);
    const int2 index = clamp(int2(round(gridCoord)), int2(0, 0), lastIndex);

    float3 displacedPosition = input.Position;
    displacedPosition.y = heightMap.Load(int3(index, 0)) * maxHeight + input.Position.y;

    float4 worldPosition = mul(ubo.WorldMatrix, float4(displacedPosition, 1.0f));
    worldPosition.y += TerrainSnowHeight(heightMap, index, lastIndex, ubo.HeightfieldData.xyz, ubo.WorldMatrix, worldPosition.xyz);
    output.Position = mul(commonData.ViewProjection, worldPosition);
    output.WorldPos = worldPosition.xyz;

    const int2 left = int2(max(index.x - 1, 0), index.y);
    const int2 right = int2(min(index.x + 1, lastIndex.x), index.y);
    const int2 down = int2(index.x, max(index.y - 1, 0));
    const int2 up = int2(index.x, min(index.y + 1, lastIndex.y));

    float hL = heightMap.Load(int3(left, 0)) * maxHeight;
    float hR = heightMap.Load(int3(right, 0)) * maxHeight;
    float hD = heightMap.Load(int3(down, 0)) * maxHeight;
    float hU = heightMap.Load(int3(up, 0)) * maxHeight;

    float distanceX = float(right.x - left.x) * cellSpacing.x;
    float distanceZ = float(up.y - down.y) * cellSpacing.y;
    const uint neighborMask = (uint)ubo.HeightfieldData.w;
    // Read one sample past the shared vertex so both tiles use the same central difference.
    [branch] if (index.x == 0 && (neighborMask & 1u) != 0u)
    {
        hL = neighborNegX.Load(int3(lastIndex.x - 1, index.y, 0)) * maxHeight;
        distanceX += cellSpacing.x;
    }
    [branch] if (index.x == lastIndex.x && (neighborMask & 2u) != 0u)
    {
        hR = neighborPosX.Load(int3(1, index.y, 0)) * maxHeight;
        distanceX += cellSpacing.x;
    }
    [branch] if (index.y == 0 && (neighborMask & 4u) != 0u)
    {
        hD = neighborNegZ.Load(int3(index.x, lastIndex.y - 1, 0)) * maxHeight;
        distanceZ += cellSpacing.y;
    }
    [branch] if (index.y == lastIndex.y && (neighborMask & 8u) != 0u)
    {
        hU = neighborPosZ.Load(int3(index.x, 1, 0)) * maxHeight;
        distanceZ += cellSpacing.y;
    }
    const float slopeX = (hR - hL) / distanceX;
    const float slopeZ = (hU - hD) / distanceZ;

    const float3 localTangent = float3(1.0f, slopeX, 0.0f);
    const float3 localBitangent = float3(0.0f, slopeZ, 1.0f);
    const float3 worldTangent = mul(ubo.WorldMatrix, float4(localTangent, 0.0f)).xyz;
    const float3 worldBitangent = mul(ubo.WorldMatrix, float4(localBitangent, 0.0f)).xyz;

    output.Normal = normalize(cross(worldBitangent, worldTangent));
    output.Tangent = normalize(worldTangent);
    output.TexCoord = input.TexCoord;
    output.Color = input.Color;
    output.PickingId = ubo.PickingData.x;
    return output;
}
