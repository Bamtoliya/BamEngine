#include "mpmFluid.hlsli"

RWStructuredBuffer<MpmParticle> gParticles : register(u0, space3);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= ParticleCount)
        return;

    // 균일 구 내부 골든-스파이럴 + 반경 분포 배치 (초기 밀도 균일, 폭발 없음)
    const float goldenAngle = 2.39996323f;
    float u = (float(idx) + 0.5f) / float(max(ParticleCount, 1u));
    // 층별 균등 분포를 위해 R3 준난수(Halton 유사)로 구 내부를 고르게 채움
    uint seed = idx ^ (FrameSeed * 2654435761u + 97u);
    float rx = MpmRand01(seed, 0u);
    float ry = MpmRand01(seed, 1u);
    float rz = MpmRand01(seed, 2u);

    float cosTheta = 1.0f - 2.0f * u;
    float sinTheta = sqrt(max(0.0f, 1.0f - cosTheta * cosTheta));
    float phi = float(idx) * goldenAngle + (rx - 0.5f) * 0.15f;
    float rad = pow(saturate(0.02f + 0.96f * ry), 1.0f / 3.0f) * SpawnRadius;

    float3 localDir = float3(sinTheta * cos(phi), cosTheta, sinTheta * sin(phi));
    float3 jitter = (float3(rx, ry, rz) - 0.5f) * (GridCellSize * 0.18f);
    float3 pos = SpawnCenterWorld + localDir * rad + jitter;

    MpmParticle p;
    p.PosMass = float4(pos, ParticleMass);
    p.VelVol = float4(0.0f, 0.0f, 0.0f, ParticleRestVol);
    p.C0 = float4(0.0f, 0.0f, 0.0f, 0.0f);
    p.C1 = float4(0.0f, 0.0f, 0.0f, 0.0f);
    p.C2 = float4(0.0f, 0.0f, 0.0f, 0.0f);
    p.F0 = float4(1.0f, 0.0f, 0.0f, 0.0f);
    p.F1 = float4(0.0f, 1.0f, 0.0f, 0.0f);
    p.F2 = float4(0.0f, 0.0f, 1.0f, 0.0f);
    gParticles[idx] = p;
}
