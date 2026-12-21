#include "common.hlsli"
#include "instanceData.hlsli"
#include "foliageCard.hlsli"
#include "foliageWind.hlsli"
#include "foliageTree.hlsli"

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
    // 1이면 데칼을 받지 않는다(PickingData.y).
    nointerpolation float NoDecals : TEXCOORD6;
    nointerpolation float DistanceFade : TEXCOORD8;
    nointerpolation float4 GrassRoot : TEXCOORD9;
    float CardHeight : TEXCOORD10;
    nointerpolation float3 GrassVariation : TEXCOORD11;
};

VS_OUTPUT main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
    VS_OUTPUT output;
    const InstanceData instance = g_Instances[instanceId];
    const float4x4 world = GetFoliageWorldMatrix(instance);
    const float4 baseWorldPosition = mul(world, float4(input.Position, 1.0f));
    const float3 windOffset = ComputeFoliageWindOffset(input.Position, baseWorldPosition.xyz, instance, input.Color);
    const float4 worldPosition = float4(baseWorldPosition.xyz + windOffset, baseWorldPosition.w);

    output.Position = mul(commonData.ViewProjection, worldPosition);
    output.WorldPos = worldPosition.xyz;

    // 비균일/음수 스케일 역전치 법선 보정 (외적을 통한 여인수 기저 계산)
    float3 axisX = float3(world[0][0], world[1][0], world[2][0]);
    float3 axisY = float3(world[0][1], world[1][1], world[2][1]);
    float3 axisZ = float3(world[0][2], world[1][2], world[2][2]);

    const float3 localNormal = GetFoliageLocalNormal(input.Position, input.Normal, instance);
    float3 normalWorld = localNormal.x * cross(axisY, axisZ) +
                        localNormal.y * cross(axisZ, axisX) +
                        localNormal.z * cross(axisX, axisY);

    float determinantSign = dot(axisX, cross(axisY, axisZ)) < 0.0f ? -1.0f : 1.0f;
    output.Normal = normalize(normalWorld * determinantSign);
    output.TexCoord = input.TexCoord;
    const float3 tangent = instance.PickingData.w == -4.0f ? float3(1.0f, 0.0f, 0.0f) : input.Tangent;
    output.Tangent = normalize(mul(world, float4(tangent, 0.0f)).xyz);
    output.Color = input.Color;
    output.PickingId = instance.PickingData.x;
    output.NoDecals = instance.PickingData.y;

    output.DistanceFade = instance.PickingData.z;
    output.GrassRoot = BuildGrassCardRoot(cross(axisZ, axisX) * determinantSign, instance.PickingData.w);
    output.CardHeight = GrassHeight(input.Position.y, instance.CustomData, input.TexCoord.y);
    if (instance.PickingData.w > 0.0f)
    {
        // 잔디가 바람 결로 누울 때 법선도 함께 기울여 초원 위를 흐르는 햇빛·하늘 반사 물결(Wind Sheen)을 만든다.
        output.Normal = normalize(output.Normal + float3(windOffset.x, 0.0f, windOffset.z) * (0.85f * output.CardHeight));
        const float3 reorthoT = output.Tangent - output.Normal * dot(output.Tangent, output.Normal);
        if (dot(reorthoT, reorthoT) > 1e-6f)
            output.Tangent = normalize(reorthoT);
    }
    if (instance.PickingData.w == -4.0f)
    {
        // 임포스터 빌보드: 원본 인스턴스의 수평 회전(Yaw) 및 미러 부호를 전달해 3D 나무와 각도를 동기화한다.
        const float2 instX = float2(instance.WorldMatrix[0][0], instance.WorldMatrix[2][0]);
        const float2 instZ = float2(instance.WorldMatrix[0][2], instance.WorldMatrix[2][2]);
        const float instXLenSq = dot(instX, instX);
        const float2 lx = instXLenSq > 1e-6f ? (instX * rsqrt(instXLenSq)) : float2(1.0f, 0.0f);
        const float detSign = (instX.x * instZ.y - instX.y * instZ.x) >= 0.0f ? 1.0f : -1.0f;
        output.GrassVariation = float3(lx.x, lx.y, detSign);
    }
    else
    {
        output.GrassVariation = BuildGrassClumpVariation(world, instance.CustomData);
    }
    return output;
}