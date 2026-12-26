#include "pbfFluid.hlsli"
#define PBF_SSFR_SKIP_B0_CBUFFER
#include "pbfSsfr.hlsli"

// SSFR 스플래팅 상수는 b1, space3 (RHI CBV slot 3)로 전달해 b0, space3 충돌 방지 (240 bytes, SsfrParams와 1:1 일치)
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
    uint SsfrSourceHeightBits;    // splat-only alias of PassIndex

    // U4-1 Opt-In Anisotropic SSFR (offset 224, total 240 bytes)
    uint SsfrAnisotropyBufferIndex; // space5 Bindless index (0xFFFFFFFFu = default spherical path)
    float SsfrAnisotropyStrength;   // 0..1 blend strength
    float SsfrAnisotropyMinScale;   // lower scale clamp
    float SsfrAnisotropyMaxScale;   // upper scale clamp
};

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWTexture2D<uint> gDepthU32 : register(u2, space3);
RWTexture2D<uint> gThicknessU32 : register(u3, space3);
RWTexture2D<uint> gFoamU32 : register(u4, space3);
ByteAddressBuffer gBindlessBuffers[] : register(t0, space5);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= SsfrMaxParticles)
        return;

    GpuFluidParticleState p = gParticles[idx];
    if (p.PositionAndAge.w < 0.0f)
        return;

    float3 localPos = p.PositionAndAge.xyz;

    // U4-1 Opt-In Anisotropic SSFR: read precomputed principal axes only when explicitly enabled
    bool useAnisotropy = (SsfrAnisotropyBufferIndex != SSFR_INVALID_BINDLESS_INDEX) && (SsfrAnisotropyStrength > 0.001f);
    GpuParticleAnisotropy aniso;
    aniso.SmoothedPosAndWeight = float4(localPos, 0.0f);
    aniso.Axis0AndScale = float4(1.0f, 0.0f, 0.0f, 1.0f);
    aniso.Axis1AndScale = float4(0.0f, 1.0f, 0.0f, 1.0f);
    aniso.Axis2AndScale = float4(0.0f, 0.0f, 1.0f, 1.0f);
    if (useAnisotropy)
    {
        aniso = LoadParticleAnisotropy(gBindlessBuffers[NonUniformResourceIndex(SsfrAnisotropyBufferIndex)], idx);
        float wSmooth = saturate(aniso.SmoothedPosAndWeight.w * SsfrAnisotropyStrength);
        if (wSmooth > 0.01f)
            localPos = lerp(localPos, aniso.SmoothedPosAndWeight.xyz, wSmooth);
        else
            useAnisotropy = false;
    }

    float3 worldPos = mul(SsfrLocalToWorld, float4(localPos, 1.0f)).xyz;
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
    float pxPerMeter = abs(SsfrProjY) * (0.5f * float(SsfrScreenHeight)) / viewPos.z;
    float baseRadiusPx = clamp(renderRadius * pxPerMeter, 1.5f * pixelScale, 16.0f * pixelScale);

    float2 majorDir = float2(0.0f, 1.0f);
    float2 minorDir = float2(-1.0f, 0.0f);
    float majorRadPx = baseRadiusPx;
    float minorRadPx = baseRadiusPx;
    float depthRadiusView = renderRadius;
    float2 depthSlopePx = float2(0.0f, 0.0f);

    if (useAnisotropy)
    {
        // Project 3D covariance ellipsoid (semi-axes a0, a1, a2) into view space and 2D screen plane
        float3x3 localToView = mul((float3x3)SsfrView, (float3x3)SsfrLocalToWorld);
        float minS = clamp(SsfrAnisotropyMinScale, 0.25f, 0.95f);
        float maxS = clamp(SsfrAnisotropyMaxScale, 1.05f, 3.0f);
        float blend = saturate(aniso.SmoothedPosAndWeight.w * SsfrAnisotropyStrength);

        float s0 = lerp(1.0f, clamp(aniso.Axis0AndScale.w, minS, maxS), blend);
        float s1 = lerp(1.0f, clamp(aniso.Axis1AndScale.w, minS, maxS), blend);
        float s2 = lerp(1.0f, clamp(aniso.Axis2AndScale.w, minS, maxS), blend);

        float3 v0 = mul(localToView, aniso.Axis0AndScale.xyz) * (renderRadius * s0);
        float3 v1 = mul(localToView, aniso.Axis1AndScale.xyz) * (renderRadius * s1);
        float3 v2 = mul(localToView, aniso.Axis2AndScale.xyz) * (renderRadius * s2);

        // Screen-space pixel footprint tangents (note screen Y is inverted relative to view Y)
        float2 p0 = float2(v0.x, -v0.y) * pxPerMeter;
        float2 p1 = float2(v1.x, -v1.y) * pxPerMeter;
        float2 p2 = float2(v2.x, -v2.y) * pxPerMeter;

        // 2x2 symmetric projected ellipse covariance M = p0*p0^T + p1*p1^T + p2*p2^T
        float m00 = p0.x * p0.x + p1.x * p1.x + p2.x * p2.x;
        float m01 = p0.x * p0.y + p1.x * p1.y + p2.x * p2.y;
        float m11 = p0.y * p0.y + p1.y * p1.y + p2.y * p2.y;

        // Analytic 2x2 symmetric eigendecomposition
        float traceHalf = 0.5f * (m00 + m11);
        float diffHalf = 0.5f * (m00 - m11);
        float disc = sqrt(max(diffHalf * diffHalf + m01 * m01, 0.0f));
        float lamMax = max(traceHalf + disc, 1e-4f);
        float lamMin = max(traceHalf - disc, 1e-4f);

        if (abs(m01) > 1e-5f)
            majorDir = normalize(float2(lamMax - m11, m01));
        else
            majorDir = (m00 >= m11) ? float2(1.0f, 0.0f) : float2(0.0f, 1.0f);
        minorDir = float2(-majorDir.y, majorDir.x);

        majorRadPx = clamp(sqrt(lamMax), 1.5f * pixelScale, 21.0f * pixelScale);
        minorRadPx = clamp(sqrt(lamMin), 1.25f * pixelScale, 16.0f * pixelScale);

        // View-space Z extent and linear depth tilt across the projected ellipsoid
        float zVar = v0.z * v0.z + v1.z * v1.z + v2.z * v2.z;
        depthRadiusView = clamp(sqrt(max(zVar, 1e-6f)), renderRadius * minS, renderRadius * maxS);

        // Cross-covariance between screen XY and view Z for tilted fluid sheets
        float2 covXZ = p0 * v0.z + p1 * v1.z + p2 * v2.z;
        float detM = max(m00 * m11 - m01 * m01, 1e-3f);
        float2 rawSlope = float2(m11 * covXZ.x - m01 * covXZ.y, -m01 * covXZ.x + m00 * covXZ.y) / detM;
        float maxSlope = depthRadiusView / max(minorRadPx, 1.0f);
        float slopeLen = length(rawSlope);
        depthSlopePx = (slopeLen > maxSlope) ? (rawSlope * (maxSlope / slopeLen)) : rawSlope;
    }
    else
    {
        // Default spherical + velocity-streak path (100% preserved when Anisotropic SSFR is OFF)
        float3 worldVel = mul((float3x3)SsfrLocalToWorld, p.VelocityAndFoam.xyz);
        float3 viewVel = mul((float3x3)SsfrView, worldVel);
        float2 screenVel = float2(viewVel.x, -viewVel.y);
        float screenSpeed = length(screenVel);
        majorDir = (screenSpeed > 0.25f) ? (screenVel / screenSpeed) : float2(0.0f, 1.0f);
        minorDir = float2(-majorDir.y, majorDir.x);

        float stretch = clamp(1.0f + screenSpeed * 0.09f, 1.0f, 1.68f);
        float squash = 1.0f / sqrt(stretch);
        majorRadPx = clamp(baseRadiusPx * stretch, 1.5f * pixelScale, 19.0f * pixelScale);
        minorRadPx = clamp(baseRadiusPx * squash, 1.25f * pixelScale, 13.0f * pixelScale);
    }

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
            float along = dot(d, majorDir) * invMajor;
            float across = dot(d, minorDir) * invMinor;
            float rawD2 = along * along + across * across;
            if (rawD2 >= 1.28f)
                continue;

            float d2 = rawD2;
            if (!useAnisotropy)
            {
                // 다중 고조파 각도 섭동으로 매끈한 타원 경계를 불규칙한 물줄기/물방울 윤곽으로 깨뜨림
                float ang = atan2(across, along);
                float wobble = 1.0f + 0.16f * sin(ang * 3.0f + pPhase0)
                    + 0.11f * cos(ang * 5.0f - pPhase1)
                    + 0.06f * sin(ang * 7.0f + pPhase0 * 1.6f);
                d2 = rawD2 * wobble;
            }
            if (d2 >= 1.0f)
                continue;

            float dome = sqrt(1.0f - d2);
            float softEdge = pow(dome, 1.35f);
            float zSurface = viewPos.z + dot(depthSlopePx, d) - dome * depthRadiusView;
            float zSphere = max(zSurface, 0.05f);
            uint zBits = asuint(zSphere);

            InterlockedMin(gDepthU32[uint2(px, py)], zBits);

            // 고정소수점 두께 누적 (가장자리 softEdge 감쇠로 개별 타원 테두리 단차 제거)
            uint thickFixed = uint(max(softEdge * depthRadiusView * 2.0f * 116.0f * sourceFade * lerp(0.20f, 1.0f, ageFade), 1.0f));
            InterlockedAdd(gThicknessU32[uint2(px, py)], thickFixed);

            // Foam contributes continuously across the particle instead of a flat disk.
            const uint coveredFoam = uint(float(foamFixed) * smoothstep(0.18f, 0.88f, dome));
            if (coveredFoam > 0u)
                InterlockedMax(gFoamU32[uint2(px, py)], coveredFoam);
        }
    }
}
