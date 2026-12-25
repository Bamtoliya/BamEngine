// Stage 4 Step 1 (Q6-A): Vertex-pulling Visibility Buffer rasterization Vertex Shader.
// Draws all GPU-culled visible meshlets in a single DrawIndexedInstancedIndirect call.
// Compatible with DXIL (vs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

#include "common.hlsli"
#include "visibilityBuffer.hlsli"

ConstantBuffer<VisSceneBufferLayout> gVisLayout : register(b0, space3);
StructuredBuffer<VisibleMeshletCommand> gVisibleMeshlets : register(t0, space2);

#if !defined(_WEBGPU_)
ByteAddressBuffer gBindlessBuffers[] : register(t0, space5);
#else
ByteAddressBuffer gVisGeomDataFallback : register(t6, space3);
ByteAddressBuffer gVisInstancesFallback : register(t8, space3);
#endif

struct VS_OUTPUT
{
    float4 Position : SV_POSITION;
    nointerpolation uint PackedVisId : TEXCOORD0;
};

VS_OUTPUT main(uint vertexId : SV_VertexID, uint instanceId : SV_InstanceID)
{
    VS_OUTPUT output;
    output.Position = float4(0.0f, 0.0f, 0.0f, 0.0f);
    output.PackedVisId = 0u;

    const VisibleMeshletCommand cmd = gVisibleMeshlets[instanceId];
    const uint triIdx = vertexId / 3u;
    const uint corner = vertexId - triIdx * 3u;
    if (triIdx >= cmd.TriangleCount)
        return output;

#if !defined(_WEBGPU_)
    ByteAddressBuffer geomBuf = gBindlessBuffers[NonUniformResourceIndex(gVisLayout.GeomBufferBindlessIndex)];
    ByteAddressBuffer instBuf = gBindlessBuffers[NonUniformResourceIndex(gVisLayout.InstancesBufferBindlessIndex)];
#else
    ByteAddressBuffer geomBuf = gVisGeomDataFallback;
    ByteAddressBuffer instBuf = gVisInstancesFallback;
#endif

    const GpuVisibilityInstance inst = LoadVisInstance(instBuf, cmd.InstanceId);
    const MeshletDesc meshlet = LoadVisMeshlet(geomBuf, gVisLayout.MeshletsByteOffset, inst.MeshletOffset + cmd.MeshletId);
    if (triIdx >= meshlet.TriangleCount)
        return output;

    const uint microByteOffset = inst.MeshletTriangleBaseOffset + meshlet.TriangleOffset + triIdx * 3u + corner;
    const uint localVert = LoadVisMicroIndexByte(geomBuf, gVisLayout.MeshletTrisByteOffset, microByteOffset);
    const uint meshletVert = LoadVisMeshletVertexIndex(geomBuf, gVisLayout.MeshletVertsByteOffset, inst.MeshletVertexBaseOffset + meshlet.VertexOffset + localVert);
    const GpuVisibilityVertex vert = LoadVisVertex(geomBuf, gVisLayout.VerticesByteOffset, inst.VertexBaseOffset + meshletVert);

    const float4 worldPos = mul(inst.WorldMatrix, float4(vert.PositionAndU.xyz, 1.0f));
    output.Position = mul(commonData.ViewProjection, worldPos);
    output.PackedVisId = PackVisibilityId(cmd.InstanceId, cmd.MeshletId, triIdx);
    return output;
}
