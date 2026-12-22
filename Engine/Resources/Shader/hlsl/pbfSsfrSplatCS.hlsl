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

    // Phase Q4/Q6: 공중 낙하 본체는 빈틈(파편화)을 줄이도록 2.10배로 융합하고, 수면 흡수 직전 입자(age < 0.35s)만 축소
    float ageScale = lerp(0.42f, 1.0f, smoothstep(0.02f, 0.35f, p.PositionAndAge.w));
    const float foamEnergy = saturate(p.VelocityAndFoam.w);
    float renderRadius = max(SsfrParticleRadius * lerp(1.95f, 1.22f, foamEnergy) * ageScale * sqrt(sourceFade), 0.028f);
    // The old limits were calibrated for half-res. Keep the world-space footprint when resolution changes.
    const float pixelScale = clamp(SsfrPixelScale, 0.5f, 2.0f);
    float baseRadiusPx = clamp(renderRadius * abs(SsfrProjY) * (0.5f * float(SsfrScreenHeight)) / viewPos.z, 1.5f * pixelScale, 14.0f * pixelScale);

    // 완화된 속도 방향 스트릭 + 입자별 유기적 외곽 흔들림(Organic Edge Warp)으로 매끈한 타원 젤리 윤곽 해체
    float3 worldVel = mul((float3x3)SsfrLocalToWorld, p.VelocityAndFoam.xyz);
    float3 viewVel = mul((float3x3)SsfrView, worldVel);
    float2 screenVel = float2(viewVel.x, -viewVel.y);
    float screenSpeed = length(screenVel);
    float2 velDir = (screenSpeed > 0.25f) ? (screenVel / screenSpeed) : float2(0.0f, 1.0f);
    float2 perpDir = float2(-velDir.y, velDir.x);

    float stretch = clamp(1.0f + screenSpeed * 0.09f, 1.0f, 1.85f);
    float squash = 1.0f / sqrt(stretch);
    float majorRadPx = clamp(baseRadiusPx * stretch, 1.5f * pixelScale, 16.5f * pixelScale);
    float minorRadPx = clamp(baseRadiusPx * squash, 1.25f * pixelScale, 11.5f * pixelScale);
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
            if (rawD2 >= 1.15f)
                continue;

            // 입자별 저주파 각도 섭동으로 완벽한 타원 윤곽을 자연스러운 물방울/수포 실루엣으로 깨뜨림
            float ang = atan2(across, along);
            float wobble = 1.0f + 0.07f * sin(ang * 3.0f + pPhase0) + 0.04f * cos(ang * 5.0f - pPhase1);
            float d2 = rawD2 * wobble;
            if (d2 >= 1.0f)
                continue;

            float dome = sqrt(1.0f - d2);
            float zSphere = max(viewPos.z - dome * renderRadius, 0.05f);
            uint zBits = asuint(zSphere);

            InterlockedMin(gDepthU32[uint2(px, py)], zBits);

            // 고정소수점 두께 누적 (과도한 어두워짐 방지를 위해 1.0m = 96 스케일)
            uint thickFixed = uint(max(dome * renderRadius * 2.0f * 96.0f * sourceFade, 1.0f));
            InterlockedAdd(gThicknessU32[uint2(px, py)], thickFixed);

            // Foam contributes continuously across the particle instead of a flat disk.
            const uint coveredFoam = uint(float(foamFixed) * smoothstep(0.15f, 0.85f, dome));
            if (coveredFoam > 0u)
                InterlockedMax(gFoamU32[uint2(px, py)], coveredFoam);
        }
    }
}
