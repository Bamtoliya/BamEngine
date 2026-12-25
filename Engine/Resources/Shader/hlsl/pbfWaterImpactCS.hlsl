// GPU 입자 유체(PBF) 실제 수면 접촉점 XZ 밀도 스플랫 Compute 셰이더 (Stage 2)
// PassMode 0: 128x128 R32_UINT 임팩트 맵 클리어, PassMode 1: 수면 접촉(-999)/유입(+500) 입자를 월드 XZ에 5x5 가중 스플랫
// pbfFluid.hlsli의 b0(PbfSimParams)와 충돌하지 않도록 GpuFluidParticleState만 단독 선언한다.
struct GpuFluidParticleState
{
    float4 PositionAndAge;
    float4 PredictedPosAndLambda; // w < -900: 수면 직접 착수, w > 400: 수면 위 방사형 유입
    float4 VelocityAndFoam;
    float4 ColorAndRadius;
};

cbuffer WaterImpactSplatParams : register(b0, space3)
{
    float4x4 ImpactLocalToWorld;
    float4 ImpactOriginAndInvSpan; // xy: worldOriginXZ(m), z: invSpan(1/m), w: unused
    uint ImpactResolution;         // 128
    uint ImpactMaxParticles;
    uint ImpactPassMode;           // 0: Clear, 1: Splat
    uint ImpactPad;
};

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWTexture2D<uint> gWaterImpactU32 : register(u2, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    const uint idx = dispatchId.x;
    const uint res = ImpactResolution;
    if (res == 0u)
        return;

    if (ImpactPassMode == 0u)
    {
        const uint totalTexels = res * res;
        if (idx >= totalTexels)
            return;
        gWaterImpactU32[uint2(idx % res, idx / res)] = 0u;
        return;
    }

    if (idx >= ImpactMaxParticles)
        return;

    const GpuFluidParticleState p = gParticles[idx];
    if (p.PositionAndAge.w <= 0.0f)
        return;

    const float marker = p.PredictedPosAndLambda.w;
    const bool isDirectImpact = (marker < -900.0f);
    const bool isSurfaceOutflow = (marker > 400.0f);
    if (!isDirectImpact && !isSurfaceOutflow)
        return;

    const float3 worldPos = mul(ImpactLocalToWorld, float4(p.PositionAndAge.xyz, 1.0f)).xyz;
    const float2 uv = (worldPos.xz - ImpactOriginAndInvSpan.xy) * ImpactOriginAndInvSpan.z;
    if (any(uv < 0.0f) || any(uv >= 1.0f))
        return;

    const int2 center = clamp(int2(floor(uv * float(res))), int2(0, 0), int2(int(res) - 1, int(res) - 1));
    const float3 worldVel = mul((float3x3)ImpactLocalToWorld, p.VelocityAndFoam.xyz);
    const float speed = length(worldVel);
    const uint centerWeight = isDirectImpact ? uint(clamp(speed * 10.0f, 28.0f, 96.0f)) : 18u;

    const int last = int(res) - 1;
    [unroll]
    for (int dy = -2; dy <= 2; ++dy)
    {
        const int py = center.y + dy;
        if (py < 0 || py > last)
            continue;
        [unroll]
        for (int dx = -2; dx <= 2; ++dx)
        {
            const int px = center.x + dx;
            if (px < 0 || px > last)
                continue;
            const uint distSq = uint(dx * dx + dy * dy);
            if (distSq > 5u)
                continue;
            const uint shift = (distSq == 0u) ? 0u : ((distSq <= 1u) ? 1u : ((distSq <= 2u) ? 2u : 3u));
            const uint w = max(centerWeight >> shift, 1u);
            InterlockedAdd(gWaterImpactU32[uint2(px, py)], w);
        }
    }
}
