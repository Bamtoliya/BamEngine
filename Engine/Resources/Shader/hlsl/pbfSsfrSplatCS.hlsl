#include "pbfFluid.hlsli"

// SSFR 스플래팅 상수는 b1, space3 (RHI CBV slot 3)로 전달해 b0, space3 충돌 방지
cbuffer SsfrSplatParams : register(b1, space3)
{
    float4x4 SsfrLocalToWorld;
    float4x4 SsfrView;
    float4x4 SsfrViewProj;

    uint SsfrScreenWidth;
    uint SsfrScreenHeight;
    uint SsfrMaxParticles;
    float SsfrParticleRadius;

    float SsfrProjY;
    float SsfrPixelScale;
    float SsfrSourceFadeDistance; // splat-only alias of BlurDirY; zero disables
    uint SsfrSourceHeightBits;   // splat-only alias of PassIndex
};

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWTexture2D<uint> gDepthU32 : register(u2, space3);
RWTexture2D<uint> gThicknessU32 : register(u3, space3);
RWTexture2D<uint> gFoamU32 : register(u4, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= SsfrMaxParticles)
        return;

    GpuFluidParticleState p = gParticles[idx];
    if (p.PositionAndAge.w < 0.0f)
        return;

    float3 worldPos = mul(SsfrLocalToWorld, float4(p.PositionAndAge.xyz, 1.0f)).xyz;
    // Do not render a solid copy of the box emitter. Preserve the physical simulation.
    float sourceFade = 1.0f;
    if (SsfrSourceFadeDistance > 0.0f)
    {
        const float drop = asfloat(SsfrSourceHeightBits) - worldPos.y;
        sourceFade = smoothstep(0.0f, SsfrSourceFadeDistance, drop);
        if (sourceFade <= 0.005f)
            return;
    }
    float3 viewPos = mul(SsfrView, float4(worldPos, 1.0f)).xyz;
    if (viewPos.z <= 0.15f)
        return;

    float4 clipPos = mul(SsfrViewProj, float4(worldPos, 1.0f));
    if (clipPos.w <= 1e-4f)
        return;

    float2 ndc = clipPos.xy / clipPos.w;
    if (abs(ndc.x) > 1.1f || abs(ndc.y) > 1.1f)
        return;

    float2 uv = ndc * float2(0.5f, -0.5f) + 0.5f;
    float2 centerPx = uv * float2(SsfrScreenWidth, SsfrScreenHeight);

    // Phase Q4/Q6: 근경 타원(알약) 실루엣 방지 — Bilateral Smooth(10px)와 맞는 반경·신장 상한 유지 + 수면 퍼짐 시 부드럽게 감쇠
    float ageFade = smoothstep(0.02f, 0.32f, p.PositionAndAge.w);
    float ageScale = lerp(0.70f, 1.0f, ageFade);
    const float foamEnergy = saturate(p.VelocityAndFoam.w);
    float volumeScale = (SsfrSourceFadeDistance > 0.0f) ? lerp(2.20f, 1.80f, foamEnergy) : lerp(1.95f, 1.60f, foamEnergy);
    float renderRadius = max(SsfrParticleRadius * volumeScale * ageScale * sqrt(sourceFade), 0.032f);
    // The old limits were calibrated for half-res. Keep the world-space footprint when resolution changes.
    const float pixelScale = clamp(SsfrPixelScale, 0.5f, 2.0f);
    float baseRadiusPx = clamp(renderRadius * abs(SsfrProjY) * (0.5f * float(SsfrScreenHeight)) / viewPos.z, 1.5f * pixelScale, 16.0f * pixelScale);

    // 속도 방향 스트릭은 적당히 절제해 근접 시 개별 소시지 타원 실루엣이 드러나지 않도록 유지
    float3 worldVel = mul((float3x3)SsfrLocalToWorld, p.VelocityAndFoam.xyz);
    float3 viewVel = mul((float3x3)SsfrView, worldVel);
    float2 screenVel = float2(viewVel.x, -viewVel.y);
    float screenSpeed = length(screenVel);
    float2 velDir = (screenSpeed > 0.25f) ? (screenVel / screenSpeed) : float2(0.0f, 1.0f);
    float2 perpDir = float2(-velDir.y, velDir.x);

    float stretch = clamp(1.0f + screenSpeed * 0.09f, 1.0f, 1.68f);
    float squash = 1.0f / sqrt(stretch);
    float majorRadPx = clamp(baseRadiusPx * stretch, 1.5f * pixelScale, 19.0f * pixelScale);
    float minorRadPx = clamp(baseRadiusPx * squash, 1.25f * pixelScale, 13.0f * pixelScale);
    int rInt = int(ceil(majorRadPx));

    int minX = max(int(floor(centerPx.x)) - rInt, 0);
    int maxX = min(int(ceil(centerPx.x)) + rInt, int(SsfrScreenWidth) - 1);
    int minY = max(int(floor(centerPx.y)) - rInt, 0);
    int maxY = min(int(ceil(centerPx.y)) + rInt, int(SsfrScreenHeight) - 1);

    float invMajor = 1.0f / max(majorRadPx, 1.0f);
    float invMinor = 1.0f / max(minorRadPx, 1.0f);
    uint foamFixed = uint(saturate(p.VelocityAndFoam.w) * sourceFade * 65535.0f);
    float pPhase0 = PbfRand01(idx, 11u) * 6.2831853f;
    float pPhase1 = PbfRand01(idx, 12u) * 6.2831853f;

    [loop]
    for (int py = minY; py <= maxY; ++py)
    {
        [loop]
        for (int px = minX; px <= maxX; ++px)
        {
            float2 d = (float2(px, py) + 0.5f) - centerPx;
            float along = dot(d, velDir) * invMajor;
            float across = dot(d, perpDir) * invMinor;
            float rawD2 = along * along + across * across;
            if (rawD2 >= 1.28f)
                continue;

            // 다중 고조파 각도 섭동으로 매끈한 타원 경계를 불규칙한 물줄기/물방울 윤곽으로 깨뜨림
            float ang = atan2(across, along);
            float wobble = 1.0f + 0.16f * sin(ang * 3.0f + pPhase0)
                + 0.11f * cos(ang * 5.0f - pPhase1)
                + 0.06f * sin(ang * 7.0f + pPhase0 * 1.6f);
            float d2 = rawD2 * wobble;
            if (d2 >= 1.0f)
                continue;

            float dome = sqrt(1.0f - d2);
            float softEdge = pow(dome, 1.35f);
            float zSphere = max(viewPos.z - dome * renderRadius, 0.05f);
            uint zBits = asuint(zSphere);

            InterlockedMin(gDepthU32[uint2(px, py)], zBits);

            // 고정소수점 두께 누적 (가장자리 softEdge 감쇠로 개별 타원 테두리 단차 제거)
            uint thickFixed = uint(max(softEdge * renderRadius * 2.0f * 116.0f * sourceFade * lerp(0.20f, 1.0f, ageFade), 1.0f));
            InterlockedAdd(gThicknessU32[uint2(px, py)], thickFixed);

            // Foam contributes continuously across the particle instead of a flat disk.
            const uint coveredFoam = uint(float(foamFixed) * smoothstep(0.18f, 0.88f, dome));
            if (coveredFoam > 0u)
                InterlockedMax(gFoamU32[uint2(px, py)], coveredFoam);
        }
    }
}
