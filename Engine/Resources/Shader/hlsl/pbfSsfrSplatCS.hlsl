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
    float SsfrPad0;
    float SsfrPad1;
    uint SsfrPad2;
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

    float renderRadius = max(SsfrParticleRadius * 2.15f, 0.05f);
    float baseRadiusPx = clamp(renderRadius * abs(SsfrProjY) * (0.5f * float(SsfrScreenHeight)) / viewPos.z, 1.5f, 13.0f);

    // 속도 방향 타원체(Anisotropic Velocity-Stretched Ellipsoid): 떨어지는 물줄기·비산 물방울에서 구슬 형태 제거
    float3 worldVel = mul((float3x3)SsfrLocalToWorld, p.VelocityAndFoam.xyz);
    float3 viewVel = mul((float3x3)SsfrView, worldVel);
    float2 screenVel = float2(viewVel.x, -viewVel.y);
    float screenSpeed = length(screenVel);
    float2 velDir = (screenSpeed > 0.25f) ? (screenVel / screenSpeed) : float2(0.0f, 1.0f);
    float2 perpDir = float2(-velDir.y, velDir.x);

    float stretch = clamp(1.0f + screenSpeed * 0.14f, 1.0f, 2.5f);
    float squash = 1.0f / sqrt(stretch);
    float majorRadPx = clamp(baseRadiusPx * stretch, 1.5f, 18.0f);
    float minorRadPx = clamp(baseRadiusPx * squash, 1.25f, 12.0f);
    int rInt = int(ceil(majorRadPx));

    int minX = max(int(floor(centerPx.x)) - rInt, 0);
    int maxX = min(int(ceil(centerPx.x)) + rInt, int(SsfrScreenWidth) - 1);
    int minY = max(int(floor(centerPx.y)) - rInt, 0);
    int maxY = min(int(ceil(centerPx.y)) + rInt, int(SsfrScreenHeight) - 1);

    float invMajor = 1.0f / max(majorRadPx, 1.0f);
    float invMinor = 1.0f / max(minorRadPx, 1.0f);
    uint foamFixed = uint(saturate(p.VelocityAndFoam.w) * 65535.0f);

    [loop]
    for (int py = minY; py <= maxY; ++py)
    {
        [loop]
        for (int px = minX; px <= maxX; ++px)
        {
            float2 d = (float2(px, py) + 0.5f) - centerPx;
            float along = dot(d, velDir) * invMajor;
            float across = dot(d, perpDir) * invMinor;
            float d2 = along * along + across * across;
            if (d2 >= 1.0f)
                continue;

            float dome = sqrt(1.0f - d2);
            float zSphere = max(viewPos.z - dome * renderRadius, 0.05f);
            uint zBits = asuint(zSphere);

            InterlockedMin(gDepthU32[uint2(px, py)], zBits);

            // 고정소수점 두께 누적 (과도한 어두워짐 방지를 위해 1.0m = 96 스케일)
            uint thickFixed = uint(max(dome * renderRadius * 2.0f * 96.0f, 1.0f));
            InterlockedAdd(gThicknessU32[uint2(px, py)], thickFixed);

            if (foamFixed > 0u)
                InterlockedMax(gFoamU32[uint2(px, py)], foamFixed);
        }
    }
}
