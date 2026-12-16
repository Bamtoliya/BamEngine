#ifndef BAM_FOLIAGE_TREE_HLSLI
#define BAM_FOLIAGE_TREE_HLSLI

#include "common.hlsli"
#include "instanceData.hlsli"
#include "foliageTreeSpace.hlsli"

float4x4 GetFoliageWorldMatrix(InstanceData instance)
{
    const float4x4 world = instance.WorldMatrix;
    if (instance.PickingData.w != -4.0f)
        return world;

    const float3 origin = float3(world[0][3], world[1][3], world[2][3]);
    const float horizontalScale = max(length(float3(world[0][0], world[1][0], world[2][0])),
        length(float3(world[0][2], world[1][2], world[2][2])));
    const float verticalScale = length(float3(world[0][1], world[1][1], world[2][1]));
    const float halfWidth = horizontalScale * instance.CustomData.z;
    const float halfHeight = verticalScale * instance.CustomData.y * 0.5f;
    const float centerY = origin.y + verticalScale * instance.CustomData.x + halfHeight;
    const float3 center = float3(origin.x, centerY, origin.z);

    // 8면체 임포스터가 위에서 내려다보는 각도에서도 납작하게 눌리지 않도록 구면 빌보드 기저를 사용한다.
    const bool orthographic = abs(commonData.Projection[3][3]) > 0.5f;
    const float3 toCamera = orthographic
        ? -float3(commonData.InvView[0][2], commonData.InvView[1][2], commonData.InvView[2][2])
        : (commonData.CameraPos.xyz - center);
    const float lenSq = dot(toCamera, toCamera);
    const float3 forward = lenSq > 1e-6f ? (-toCamera * rsqrt(lenSq)) : float3(0.0f, 0.0f, 1.0f);
    const float3 refUp = abs(forward.y) > 0.98f ? float3(0.0f, 0.0f, 1.0f) : float3(0.0f, 1.0f, 0.0f);
    const float3 right = normalize(cross(refUp, forward));
    const float3 up = cross(forward, right);
    // 원근 베이킹(FOV 60°, Distance = maxExtent * 1.05)에서 앞쪽 수관의 원근 팽창을 고려해 1:1 halfExtent를 사용한다.
    const float halfExtent = max(halfWidth, halfHeight);
    // 기본 QuadMesh는 x/y가 ±1이며 앞면은 로컬 -Z다.
    return float4x4(
        right.x * halfExtent, up.x * halfExtent, forward.x, center.x,
        right.y * halfExtent, up.y * halfExtent, forward.y, center.y,
        right.z * halfExtent, up.z * halfExtent, forward.z, center.z,
        0.0f, 0.0f, 0.0f, 1.0f);
}

float3 GetFoliageLocalNormal(float3 position, float3 normal, InstanceData instance)
{
    if ((GetFoliageMode(instance) & 2u) == 0u)
        return normal;

    if ((GetFoliageMode(instance) & 8u) != 0u)
    {
        const float3 modelPosition = mul(foliagePartToModel, float4(position, 1.0f)).xyz;
        const float height = (modelPosition.y - foliageModelShape.x) * foliageModelShape.y;
        const float weight = smoothstep(0.45f, 0.8f, height);
        const float canopyY = foliageModelShape.x + 0.65f / foliageModelShape.y;
        const float3 radial = modelPosition - float3(foliageModelShape.z, canopyY, foliageModelShape.w);
        const float3 modelNormal = mul((float3x3)foliageNormalToModel, normal);
        const float radialScale = max(max(abs(radial.x), abs(radial.y)), abs(radial.z));
        const float normalScale = max(max(abs(modelNormal.x), abs(modelNormal.y)), abs(modelNormal.z));
        if (radialScale == 0.0f || normalScale == 0.0f)
            return normal;
        const float3 blended = lerp(normalize(modelNormal / normalScale), normalize(radial / radialScale), weight);
        const float3 localNormal = mul(transpose((float3x3)foliagePartToModel), blended);
        const float localScale = max(max(abs(localNormal.x), abs(localNormal.y)), abs(localNormal.z));
        return localScale > 0.0f ? normalize(localNormal / localScale) : normal;
    }

    const float height = (position.y - instance.CustomData.x) * instance.CustomData.y;
    const float weight = smoothstep(0.45f, 0.8f, height);
    const float canopyY = instance.CustomData.x + 0.65f / instance.CustomData.y;
    const float3 radial = position - float3(instance.CustomData.z, canopyY, instance.CustomData.w);
    const float lengthSq = dot(radial, radial);
    const float3 blended = lerp(normal, radial * rsqrt(max(lengthSq, 1e-6f)), weight);
    return lengthSq > 1e-6f && dot(blended, blended) > 1e-6f ? blended : normal;
}

#endif
