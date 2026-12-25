// Stage 4 Step 1 (Q6-A): Visibility Buffer Material Resolve Compute Shader.
// Unpacks 32-bit Visibility ID -> fetches Instance / Meshlet / Triangle vertices ->
// evaluates perspective-correct barycentrics and screen-space partial derivatives ->
// writes G-Buffer Diffuse, Normal, PBR, and Emission targets.
// Compatible with Slang DXIL (cs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

#include "visibilityBuffer.hlsli"

ConstantBuffer<VisibilityResolveParams> gResolveParams : register(b0, space3);
ConstantBuffer<VisSceneBufferLayout> gVisLayout : register(b1, space3);

Texture2D<uint> gVisibilityBuffer : register(t0, space3);
ByteAddressBuffer gVisGeomData : register(t6, space3);
StructuredBuffer<GpuVisibilityInstance> gInstances : register(t8, space3);
StructuredBuffer<GpuVisibilityMaterial> gMaterials : register(t9, space3);

[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutDiffuse : register(u2, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutNormal : register(u3, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutPBR : register(u4, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gOutEmission : register(u5, space3);

float3 ComputePerspectiveBarycentrics(float4 clip0, float4 clip1, float4 clip2, float2 pixelNdc)
{
    const float invW0 = rcp(max(abs(clip0.w), 1.0e-6f)) * (clip0.w < 0.0f ? -1.0f : 1.0f);
    const float invW1 = rcp(max(abs(clip1.w), 1.0e-6f)) * (clip1.w < 0.0f ? -1.0f : 1.0f);
    const float invW2 = rcp(max(abs(clip2.w), 1.0e-6f)) * (clip2.w < 0.0f ? -1.0f : 1.0f);

    const float2 ndc0 = clip0.xy * invW0;
    const float2 ndc1 = clip1.xy * invW1;
    const float2 ndc2 = clip2.xy * invW2;

    const float2 e0 = ndc1 - ndc0;
    const float2 e1 = ndc2 - ndc0;
    const float2 p = pixelNdc - ndc0;

    const float det = e0.x * e1.y - e0.y * e1.x;
    const float safeDet = (abs(det) > 1.0e-12f) ? det : (det < 0.0f ? -1.0e-12f : 1.0e-12f);
    const float invDet = rcp(safeDet);

    const float b1 = (p.x * e1.y - p.y * e1.x) * invDet;
    const float b2 = (e0.x * p.y - e0.y * p.x) * invDet;
    const float b0 = 1.0f - b1 - b2;

    const float3 persp = float3(b0 * invW0, b1 * invW1, b2 * invW2);
    const float sumW = persp.x + persp.y + persp.z;
    const float invSumW = (abs(sumW) > 1.0e-12f) ? rcp(sumW) : 1.0f;
    return persp * invSumW;
}

float3 TransformNormalCofactor(float4x4 world, float3 localNormal)
{
    const float3 axisX = float3(world[0][0], world[1][0], world[2][0]);
    const float3 axisY = float3(world[0][1], world[1][1], world[2][1]);
    const float3 axisZ = float3(world[0][2], world[1][2], world[2][2]);

    const float3 nWorld = localNormal.x * cross(axisY, axisZ) +
        localNormal.y * cross(axisZ, axisX) +
        localNormal.z * cross(axisX, axisY);
    const float detSign = dot(axisX, cross(axisY, axisZ)) < 0.0f ? -1.0f : 1.0f;
    const float lenSq = dot(nWorld, nWorld);
    return (lenSq > 1.0e-12f) ? (nWorld * (detSign * rsqrt(lenSq))) : float3(0.0f, 1.0f, 0.0f);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint screenW = max(gResolveParams.ScreenInfo.x, 1u);
    const uint screenH = max(gResolveParams.ScreenInfo.y, 1u);
    if (dispatchId.x >= screenW || dispatchId.y >= screenH)
        return;

    const uint packedVisId = gVisibilityBuffer.Load(int3(int2(dispatchId.xy), 0));
    uint instanceId;
    uint meshletId;
    uint triangleId;
    if (!UnpackVisibilityId(packedVisId, instanceId, meshletId, triangleId) ||
        instanceId >= gResolveParams.ScreenInfo.z)
    {
        gOutDiffuse[dispatchId.xy] = float4(gResolveParams.ClearColor.rgb, 0.0f);
        if (gVisLayout.DebugViewMode == 0u)
        {
            gOutNormal[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            gOutPBR[dispatchId.xy] = float4(0.5f, 0.0f, 1.0f, 0.0f);
            gOutEmission[dispatchId.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        return;
    }

    const GpuVisibilityInstance inst = gInstances[instanceId];
    const MeshletDesc meshlet = LoadVisMeshlet(gVisGeomData, gVisLayout.MeshletsByteOffset, inst.MeshletOffset + meshletId);
    const uint triByteBase = inst.MeshletTriangleBaseOffset + meshlet.TriangleOffset + triangleId * 3u;

    const uint lv0 = LoadVisMicroIndexByte(gVisGeomData, gVisLayout.MeshletTrisByteOffset, triByteBase + 0u);
    const uint lv1 = LoadVisMicroIndexByte(gVisGeomData, gVisLayout.MeshletTrisByteOffset, triByteBase + 1u);
    const uint lv2 = LoadVisMicroIndexByte(gVisGeomData, gVisLayout.MeshletTrisByteOffset, triByteBase + 2u);

    const uint vBase = inst.MeshletVertexBaseOffset + meshlet.VertexOffset;
    const uint gv0 = inst.VertexBaseOffset + LoadVisMeshletVertexIndex(gVisGeomData, gVisLayout.MeshletVertsByteOffset, vBase + lv0);
    const uint gv1 = inst.VertexBaseOffset + LoadVisMeshletVertexIndex(gVisGeomData, gVisLayout.MeshletVertsByteOffset, vBase + lv1);
    const uint gv2 = inst.VertexBaseOffset + LoadVisMeshletVertexIndex(gVisGeomData, gVisLayout.MeshletVertsByteOffset, vBase + lv2);

    const GpuVisibilityVertex vert0 = LoadVisVertex(gVisGeomData, gVisLayout.VerticesByteOffset, gv0);
    const GpuVisibilityVertex vert1 = LoadVisVertex(gVisGeomData, gVisLayout.VerticesByteOffset, gv1);
    const GpuVisibilityVertex vert2 = LoadVisVertex(gVisGeomData, gVisLayout.VerticesByteOffset, gv2);

    const float4 wp0 = mul(inst.WorldMatrix, float4(vert0.PositionAndU.xyz, 1.0f));
    const float4 wp1 = mul(inst.WorldMatrix, float4(vert1.PositionAndU.xyz, 1.0f));
    const float4 wp2 = mul(inst.WorldMatrix, float4(vert2.PositionAndU.xyz, 1.0f));

    const float4 clip0 = mul(gResolveParams.ViewProj, wp0);
    const float4 clip1 = mul(gResolveParams.ViewProj, wp1);
    const float4 clip2 = mul(gResolveParams.ViewProj, wp2);

    const float2 invRes = float2(rcp(float(screenW)), rcp(float(screenH)));
    const float2 uvScreen = (float2(dispatchId.xy) + 0.5f) * invRes;
    const float2 ndcCenter = float2(uvScreen.x * 2.0f - 1.0f, 1.0f - uvScreen.y * 2.0f);
    const float2 ndcDx = ndcCenter + float2(2.0f * invRes.x, 0.0f);
    const float2 ndcDy = ndcCenter + float2(0.0f, -2.0f * invRes.y);

    const float3 bary = ComputePerspectiveBarycentrics(clip0, clip1, clip2, ndcCenter);
    const float3 baryDx = ComputePerspectiveBarycentrics(clip0, clip1, clip2, ndcDx);
    const float3 baryDy = ComputePerspectiveBarycentrics(clip0, clip1, clip2, ndcDy);

    const float2 uv0 = float2(vert0.PositionAndU.w, vert0.NormalAndV.w);
    const float2 uv1 = float2(vert1.PositionAndU.w, vert1.NormalAndV.w);
    const float2 uv2 = float2(vert2.PositionAndU.w, vert2.NormalAndV.w);

    const float2 interpUV = uv0 * bary.x + uv1 * bary.y + uv2 * bary.z;
    const float2 dUVdx = (uv0 * baryDx.x + uv1 * baryDx.y + uv2 * baryDx.z) - interpUV;
    const float2 dUVdy = (uv0 * baryDy.x + uv1 * baryDy.y + uv2 * baryDy.z) - interpUV;
    const float uvGradMag = saturate(max(length(dUVdx), length(dUVdy)));

    const float3 localNormal = normalize(
        vert0.NormalAndV.xyz * bary.x +
        vert1.NormalAndV.xyz * bary.y +
        vert2.NormalAndV.xyz * bary.z);
    const float3 worldNormal = TransformNormalCofactor(inst.WorldMatrix, localNormal);
    const float4 vertexColor = vert0.Color * bary.x + vert1.Color * bary.y + vert2.Color * bary.z;

    const uint safeMatIdx = min(inst.MaterialIndex, max(gResolveParams.ScreenInfo.w, 1u) - 1u);
    const GpuVisibilityMaterial mat = gMaterials[safeMatIdx];

    if (gVisLayout.DebugViewMode == 1u)
    {
        const float shade = 0.45f + 0.55f * saturate(dot(worldNormal, normalize(float3(0.35f, 0.85f, -0.40f))) * 0.5f + 0.5f);
        gOutDiffuse[dispatchId.xy] = float4(VisHashColor(inst.MeshletOffset + meshletId + 1u) * shade, 1.0f);
        return;
    }
    if (gVisLayout.DebugViewMode == 2u)
    {
        const uint triHash = ((inst.MeshletOffset + meshletId) * 127u) ^ (triangleId * 37u + 11u);
        gOutDiffuse[dispatchId.xy] = float4(VisHashColor(triHash), 1.0f);
        return;
    }
    if (gVisLayout.DebugViewMode == 3u)
    {
        const float shade = 0.45f + 0.55f * saturate(dot(worldNormal, normalize(float3(0.35f, 0.85f, -0.40f))) * 0.5f + 0.5f);
        gOutDiffuse[dispatchId.xy] = float4(VisHashColor(instanceId + 1u) * shade, 1.0f);
        return;
    }
    if (gVisLayout.DebugViewMode == 4u)
    {
        const float ndl = saturate(dot(worldNormal, normalize(float3(0.40f, 0.80f, -0.45f))));
        const float3 lit = (mat.BaseColor.rgb * vertexColor.rgb) * (0.22f + 0.78f * ndl) + mat.EmissiveAndRoughness.xyz;
        gOutDiffuse[dispatchId.xy] = float4(lit, 1.0f);
        return;
    }

    gOutDiffuse[dispatchId.xy] = float4((mat.BaseColor * vertexColor).rgb, 1.0f);
    gOutNormal[dispatchId.xy] = float4(worldNormal * 0.5f + 0.5f, 1.0f);
    gOutPBR[dispatchId.xy] = float4(
        saturate(mat.EmissiveAndRoughness.w),
        saturate(mat.MetallicAoSpecFlags.x),
        saturate(mat.MetallicAoSpecFlags.y),
        uvGradMag);
    gOutEmission[dispatchId.xy] = float4(mat.EmissiveAndRoughness.xyz, float(safeMatIdx));
}
