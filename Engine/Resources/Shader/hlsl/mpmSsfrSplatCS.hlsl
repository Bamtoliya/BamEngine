#include "mpmFluid.hlsli"

RWStructuredBuffer<MpmParticle> gParticles : register(u0, space3);
RWTexture2D<uint> gDepthU32 : register(u2, space3);
RWTexture2D<uint> gThicknessU32 : register(u3, space3);
RWTexture2D<uint> gStrainU32 : register(u4, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= ParticleCountSsfr)
        return;

    MpmParticle p = gParticles[idx];
    if (p.PosMass.w <= 1e-6f)
        return;

    float3 worldPos = p.PosMass.xyz;
    float3 viewPos = mul(View, float4(worldPos, 1.0f)).xyz;
    if (viewPos.z <= 0.12f)
        return;

    float4 clipPos = mul(ViewProj, float4(worldPos, 1.0f));
    if (clipPos.w <= 1e-4f)
        return;

    float2 ndc = clipPos.xy / clipPos.w;
    if (abs(ndc.x) > 1.15f || abs(ndc.y) > 1.15f)
        return;

    float2 uv = ndc * float2(0.5f, -0.5f) + 0.5f;
    float2 centerPx = uv * float2(ScreenWidth, ScreenHeight);

    float renderRadius = max(ParticleRenderRadius, 0.025f);
    float pixelScale = clamp(PixelScale, 0.5f, 2.0f);
    float baseRadPx = clamp(renderRadius * abs(ProjY) * (0.5f * float(ScreenHeight)) / viewPos.z, 1.75f * pixelScale, 20.0f * pixelScale);

    // 변형 구배 F와 속도 기반 이방성(Anisotropic) 타원 스플래팅 -> 늘어나는 끈적한 다리·필라멘트가 끊김 없이 매끈하게 연결됨
    float3 worldVel = p.VelVol.xyz;
    float3 viewVel = mul((float3x3)View, worldVel);
    float2 screenVel = float2(viewVel.x, -viewVel.y);
    float screenSpeed = length(screenVel);
    float2 dir = (screenSpeed > 0.35f) ? (screenVel / screenSpeed) : float2(1.0f, 0.0f);
    float2 perp = float2(-dir.y, dir.x);

    float strain = saturate(p.C0.w);
    float stretch = clamp(1.0f + screenSpeed * 0.055f + strain * 0.25f, 1.0f, 1.75f);
    float squash = 1.0f / sqrt(stretch);
    float majorPx = clamp(baseRadPx * stretch, 1.75f * pixelScale, 22.0f * pixelScale);
    float minorPx = clamp(baseRadPx * squash, 1.50f * pixelScale, 18.0f * pixelScale);
    int rInt = int(ceil(majorPx));

    int minX = max(int(floor(centerPx.x)) - rInt, 0);
    int maxX = min(int(ceil(centerPx.x)) + rInt, int(ScreenWidth) - 1);
    int minY = max(int(floor(centerPx.y)) - rInt, 0);
    int maxY = min(int(ceil(centerPx.y)) + rInt, int(ScreenHeight) - 1);

    float invMajor = 1.0f / max(majorPx, 1.0f);
    float invMinor = 1.0f / max(minorPx, 1.0f);
    uint strainFixed = uint(strain * 65535.0f);

    [loop]
    for (int py = minY; py <= maxY; ++py)
    {
        [loop]
        for (int px = minX; px <= maxX; ++px)
        {
            float2 d = (float2(px, py) + 0.5f) - centerPx;
            float a = dot(d, dir) * invMajor;
            float b = dot(d, perp) * invMinor;
            float d2 = a * a + b * b;
            if (d2 >= 1.0f)
                continue;

            float dome = sqrt(1.0f - d2);
            float zSphere = max(viewPos.z - dome * renderRadius, 0.05f);
            InterlockedMin(gDepthU32[uint2(px, py)], asuint(zSphere));

            // 광학 두께 누적 (8192 입자 기준 Beer-Lambert 흡수 및 불투명도 알파가 0.5~2.5 구간에 정확히 안착하도록 보정)
            uint thickFixed = uint(max(dome * renderRadius * 2.0f * 185.0f, 4.0f));
            InterlockedAdd(gThicknessU32[uint2(px, py)], thickFixed);

            if (strainFixed > 0u)
                InterlockedMax(gStrainU32[uint2(px, py)], uint(float(strainFixed) * dome));
        }
    }
}
