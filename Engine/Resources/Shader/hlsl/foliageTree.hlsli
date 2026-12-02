#ifndef BAM_FOLIAGE_TREE_HLSLI
#define BAM_FOLIAGE_TREE_HLSLI

#include "common.hlsli"
#include "instanceData.hlsli"

float4x4 GetFoliageWorldMatrix(InstanceData instance)
{
    const float4x4 world = instance.WorldMatrix;
    if (instance.PickingData.w != -4.0f)
        return world;

    const float3 origin = float3(world[0][3], world[1][3], world[2][3]);
    const bool orthographic = abs(commonData.Projection[3][3]) > 0.5f;
    const float2 direction = orthographic ? float2(commonData.InvView[0][2], commonData.InvView[2][2])
        : origin.xz - commonData.CameraPos.xz;
    const float lengthSq = dot(direction, direction);
    const float2 forward = lengthSq > 1e-6f ? direction * rsqrt(lengthSq) : float2(0.0f, 1.0f);
    const float horizontalScale = max(length(float3(world[0][0], world[1][0], world[2][0])),
        length(float3(world[0][2], world[1][2], world[2][2])));
    const float verticalScale = length(float3(world[0][1], world[1][1], world[2][1]));
    const float halfWidth = horizontalScale * instance.CustomData.z;
    const float halfHeight = verticalScale * instance.CustomData.y * 0.5f;
    const float centerY = origin.y + verticalScale * instance.CustomData.x + halfHeight;
    // 기본 QuadMesh는 x/y가 ±1이며 앞면은 로컬 -Z다.
    return float4x4(forward.y * halfWidth, 0.0f, forward.x, origin.x,
        0.0f, halfHeight, 0.0f, centerY,
        -forward.x * halfWidth, 0.0f, forward.y, origin.z,
        0.0f, 0.0f, 0.0f, 1.0f);
}

float3 GetFoliageLocalNormal(float3 position, float3 normal, InstanceData instance)
{
    if ((GetFoliageMode(instance) & 2u) == 0u)
        return normal;

    const float height = (position.y - instance.CustomData.x) * instance.CustomData.y;
    const float weight = smoothstep(0.45f, 0.8f, height);
    const float canopyY = instance.CustomData.x + 0.65f / instance.CustomData.y;
    const float3 radial = position - float3(instance.CustomData.z, canopyY, instance.CustomData.w);
    const float lengthSq = dot(radial, radial);
    const float3 blended = lerp(normal, radial * rsqrt(max(lengthSq, 1e-6f)), weight);
    return lengthSq > 1e-6f && dot(blended, blended) > 1e-6f ? blended : normal;
}

#endif
