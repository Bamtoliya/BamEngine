// Stage 4 Step 1 (Q6-A): 2-Pass GPU Instance + Meshlet Frustum / Backface Cone / Hi-Z Occlusion Culling.
// Pass 0 (Pass 1): Tests Frustum + Normal Cone + Previous-Frame Hi-Z -> emits visible meshlets into [0..MaxVisible)
//                  and Hi-Z occluded candidates into [Pass2QueueOffset..) for Pass 2 disocclusion re-test.
// Pass 1 (Pass 2): Re-tests Pass 2 candidates against Current-Frame Hi-Z -> emits newly disoccluded meshlets.
// Compatible with Slang DXIL (cs_6_0), SPIR-V (vulkan1.3), and WebGPU WGSL.

#include "visibilityBuffer.hlsli"

ConstantBuffer<MeshletCullParams> gCullParams : register(b0, space3);
ConstantBuffer<VisSceneBufferLayout> gVisLayout : register(b1, space3);

Texture2D<float> gHiZPyramid : register(t0, space3);
ByteAddressBuffer gVisGeomData : register(t6, space3);
StructuredBuffer<GpuVisibilityInstance> gInstances : register(t8, space3);
StructuredBuffer<MeshletCullCandidate> gCandidates : register(t9, space3);

// u0: [0..MaxVisible) = compacted visible meshlets; [Pass2QueueOffset..) = Pass-2 disoccluded candidates.
RWStructuredBuffer<VisibleMeshletCommand> gOutputQueue : register(u0, space3);
// u1: Indirect args + atomic counters (see VIS_COUNTER_* offsets in visibilityBuffer.hlsli).
RWStructuredBuffer<uint> gIndirectArgs : register(u1, space3);

bool IsSphereOccludedByHiZ(float3 worldCenter, float worldRadius, float4x4 viewProj)
{
    float2 minUV;
    float2 maxUV;
    float minZ;
    if (!ProjectSphereToScreenRect(worldCenter, worldRadius, viewProj, minUV, maxUV, minZ))
        return false;

    const uint mip0W = max(gCullParams.HiZInfo.x, 1u);
    const uint mip0H = max(gCullParams.HiZInfo.y, 1u);
    const uint mipCount = max(gCullParams.HiZInfo.z, 1u);

    const float2 mip0Size = float2(float(mip0W), float(mip0H));
    const int2 pxMin = clamp(int2(floor(minUV * mip0Size)), int2(0, 0), int2(int(mip0W) - 1, int(mip0H) - 1));
    const int2 pxMax = clamp(int2(floor(maxUV * mip0Size)), int2(0, 0), int2(int(mip0W) - 1, int(mip0H) - 1));

    const float extent = float(max(pxMax.x - pxMin.x + 1, pxMax.y - pxMin.y + 1));
    uint mip = uint(clamp(ceil(log2(max(extent, 1.0f))), 0.0f, float(mipCount - 1u)));

    uint mipW = max(mip0W >> mip, 1u);
    uint mipH = max(mip0H >> mip, 1u);
    int2 tMin = clamp(int2(floor(minUV * float2(float(mipW), float(mipH)))), int2(0, 0), int2(int(mipW) - 1, int(mipH) - 1));
    int2 tMax = clamp(int2(floor(maxUV * float2(float(mipW), float(mipH)))), int2(0, 0), int2(int(mipW) - 1, int(mipH) - 1));

    if (((tMax.x - tMin.x) > 1 || (tMax.y - tMin.y) > 1) && (mip + 1u < mipCount))
    {
        mip += 1u;
        mipW = max(mip0W >> mip, 1u);
        mipH = max(mip0H >> mip, 1u);
        tMin = clamp(int2(floor(minUV * float2(float(mipW), float(mipH)))), int2(0, 0), int2(int(mipW) - 1, int(mipH) - 1));
        tMax = clamp(int2(floor(maxUV * float2(float(mipW), float(mipH)))), int2(0, 0), int2(int(mipW) - 1, int(mipH) - 1));
    }

    float occluderDepth = 0.0f;
    for (int y = tMin.y; y <= tMax.y; ++y)
    {
        for (int x = tMin.x; x <= tMax.x; ++x)
        {
            occluderDepth = max(occluderDepth, gHiZPyramid.Load(int3(x, y, int(mip))));
        }
    }

    return minZ > (occluderDepth + gCullParams.CameraPosAndBias.w);
}

[numthreads(64, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint passIndex = gCullParams.Control.x;
    const uint candidateCount = (passIndex == 0u) ? gCullParams.Control.y : gIndirectArgs[VIS_COUNTER_PASS2_COUNT];
    if (dispatchId.x >= candidateCount)
        return;

    const MeshletCullCandidate cand = gCandidates[dispatchId.x];
    const GpuVisibilityInstance inst = gInstances[cand.InstanceId];
    const MeshletDesc meshlet = LoadVisMeshlet(gVisGeomData, gVisLayout.MeshletsByteOffset, inst.MeshletOffset + cand.MeshletId);

    const float3 worldCenter = mul(inst.WorldMatrix, float4(meshlet.BoundsCenter, 1.0f)).xyz;
    const float worldRadius = meshlet.BoundsRadius * ComputeWorldMaxScale(inst.WorldMatrix);
    const uint flags = gCullParams.HiZInfo.w;

    if (passIndex == 0u)
    {
        // 1. Frustum cull (current frame ViewProj planes)
        if (IsSphereOutsideFrustum(worldCenter, worldRadius, gCullParams.FrustumPlanes))
        {
            uint dummy;
            InterlockedAdd(gIndirectArgs[VIS_COUNTER_FRUSTUM_CULLED], 1u, dummy);
            return;
        }

        // 2. Backface normal-cone cull (affine-invariant local-space test)
        if ((flags & VIS_CULL_FLAG_ENABLE_CONE) != 0u &&
            IsMeshletConeBackfacing(meshlet, inst.InvWorldMatrix, gCullParams.CameraPosAndBias.xyz, inst.Flags | cand.Flags))
        {
            uint dummy;
            InterlockedAdd(gIndirectArgs[VIS_COUNTER_CONE_CULLED], 1u, dummy);
            return;
        }

        // 3. Pass-1 Hi-Z test against Previous-Frame Hi-Z pyramid
        const bool testPrevHiZ = ((flags & VIS_CULL_FLAG_ENABLE_HIZ) != 0u) && ((flags & VIS_CULL_FLAG_HAS_PREV_HIZ) != 0u);
        if (testPrevHiZ && IsSphereOccludedByHiZ(worldCenter, worldRadius, gCullParams.PrevViewProj))
        {
            // Emit to Pass-2 disocclusion candidate queue instead of permanently discarding.
            uint p2Slot;
            InterlockedAdd(gIndirectArgs[VIS_COUNTER_PASS2_COUNT], 1u, p2Slot);
            const uint p2QueueIdx = gCullParams.Control.w + p2Slot;
            if (p2Slot < gCullParams.Control.z)
            {
                VisibleMeshletCommand p2Cmd;
                p2Cmd.InstanceId = cand.InstanceId;
                p2Cmd.MeshletId = cand.MeshletId;
                p2Cmd.TriangleCount = meshlet.TriangleCount;
                p2Cmd.PassIndex = 1u;
                gOutputQueue[p2QueueIdx] = p2Cmd;
            }
            const uint requiredGroups = (p2Slot + 64u) >> 6u;
            uint prevGroups;
            InterlockedMax(gIndirectArgs[VIS_COUNTER_PASS2_DISPATCHX], requiredGroups, prevGroups);
            gIndirectArgs[VIS_COUNTER_PASS2_DISPATCHY] = 1u;
            gIndirectArgs[VIS_COUNTER_PASS2_DISPATCHZ] = 1u;
            return;
        }
    }
    else
    {
        // Pass 2: Re-test Pass-1 Hi-Z occluded candidate against Current-Frame Hi-Z pyramid.
        if ((flags & VIS_CULL_FLAG_ENABLE_HIZ) != 0u &&
            IsSphereOccludedByHiZ(worldCenter, worldRadius, gCullParams.ViewProj))
        {
            uint dummy;
            InterlockedAdd(gIndirectArgs[VIS_COUNTER_HIZ_CULLED], 1u, dummy);
            return;
        }
    }

    // Emit visible meshlet command and update indirect draw/dispatch counters.
    uint outSlot;
    InterlockedAdd(gIndirectArgs[VIS_COUNTER_VISIBLE_COUNT], 1u, outSlot);
    if (outSlot < gCullParams.Control.z)
    {
        VisibleMeshletCommand cmd;
        cmd.InstanceId = cand.InstanceId;
        cmd.MeshletId = cand.MeshletId;
        cmd.TriangleCount = meshlet.TriangleCount;
        cmd.PassIndex = passIndex;
        gOutputQueue[outSlot] = cmd;
    }

    uint prevInstCount;
    InterlockedAdd(gIndirectArgs[1u], 1u, prevInstCount);
}
