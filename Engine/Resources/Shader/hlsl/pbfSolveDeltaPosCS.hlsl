#include "pbfFluid.hlsli"

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWByteAddressBuffer gHashGrid : register(u1, space3);
Texture2D<float> gTerrainHeight : register(t0, space3);
SamplerState gLinearClamp : register(s0, space1);

[numthreads(256, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
    uint idx = dispatchId.x;
    if (idx >= MaxParticles)
        return;

    GpuFluidParticleState p = gParticles[idx];
    if (p.PositionAndAge.w < 0.0f)
        return;

    float3 posI = p.PredictedPosAndLambda.xyz;
    float lambdaI = p.PredictedPosAndLambda.w;
    int3 baseCell = PbfPosToCell(posI);

    float h = KernelRadius;
    float hSq = h * h;
    float invRestDensity = 1.0f / max(RestDensity, 1.0f);
    float dq = 0.2f * h;
    float wDq = max(PbfPoly6(dq * dq, hSq), 1e-6f);

    float3 deltaP = float3(0.0f, 0.0f, 0.0f);

    [loop]
    for (int dz = -1; dz <= 1; ++dz)
    {
        [loop]
        for (int dy = -1; dy <= 1; ++dy)
        {
            [loop]
            for (int dx = -1; dx <= 1; ++dx)
            {
                uint bucket = PbfHashCell(baseCell + int3(dx, dy, dz));
                uint neighbor = gHashGrid.Load(bucket * 4u);
                uint visited = 0u;

                [loop]
                while (neighbor != PBF_INVALID_INDEX && visited < PBF_MAX_NEIGHBORS_PER_CELL)
                {
                    if (neighbor != idx)
                    {
                        float4 predJ = gParticles[neighbor].PredictedPosAndLambda;
                        float3 diff = posI - predJ.xyz;
                        float rSq = dot(diff, diff);
                        if (rSq > 1e-10f && rSq < hSq)
                        {
                            float r = sqrt(rSq);
                            float wRatio = PbfPoly6(rSq, hSq) / wDq;
                            float wRatio2 = wRatio * wRatio;
                            float sCorr = -SurfaceTension * (wRatio2 * wRatio2);
                            deltaP += (lambdaI + predJ.w + sCorr) * PbfSpikyGrad(diff, r, h);
                        }
                    }

                    neighbor = gHashGrid.Load((HashTableSize + neighbor) * 4u);
                    ++visited;
                }
            }
        }
    }

    deltaP *= (ParticleMass * invRestDensity);
    float maxCorrection = h * 0.45f;
    float corrLen = length(deltaP);
    if (corrLen > maxCorrection)
        deltaP *= (maxCorrection / corrLen);

    float3 newPos = posI + deltaP;

    // 1. 인터랙터 구 표면 충돌 해결 (물줄기 가르기)
    const uint interactors = min(InteractorCount, PBF_MAX_INTERACTORS);
    [loop]
    for (uint i = 0u; i < interactors; ++i)
    {
        float3 iPos = Interactors[i].LocalPositionAndRadius.xyz;
        float iRad = max(Interactors[i].LocalPositionAndRadius.w, 0.05f) + ParticleRadius;
        float3 offset = newPos - iPos;
        float dist = length(offset);
        if (dist < iRad)
        {
            float3 pushDir = (dist > 1e-4f) ? (offset / dist) : float3(0.0f, 1.0f, 0.0f);
            newPos = iPos + pushDir * iRad;
        }
    }

    // 2. 지형 높이맵 / 바닥 평면 충돌 (바닥에 부딪히면 위 입자 밀도 압력으로 자연스럽게 사방으로 퍼짐)
    if ((Flags & PBF_FLAG_TERRAIN_COLLISION) != 0u)
    {
        float floorY = TerrainFloorPlane.w;
        if ((Flags & PBF_FLAG_HAS_TERRAIN_HEIGHTMAP) != 0u)
        {
            float2 hUV = saturate(newPos.xz / max(BoundsHalfExtents.xz * 2.0f, float2(0.1f, 0.1f)) + 0.5f);
            float sampledY = gTerrainHeight.SampleLevel(gLinearClamp, hUV, 0.0f);
            floorY = max(floorY, sampledY);
        }
        float minY = floorY + ParticleRadius;
        if (newPos.y < minY)
            newPos.y = minY;
    }

    // 3. 볼륨 경계: ContainInBox일 때만 6면 가두기, 기본(Open)은 바닥만 유지하고 측면 유출 허용
    float3 minBound = -BoundsHalfExtents + ParticleRadius;
    float3 maxBound =  BoundsHalfExtents - ParticleRadius;
    if ((Flags & PBF_FLAG_CONTAIN_IN_BOX) != 0u)
    {
        newPos = clamp(newPos, minBound, maxBound);
    }
    else
    {
        if (newPos.y < minBound.y)
            newPos.y = minBound.y;
    }

    gParticles[idx].PredictedPosAndLambda.xyz = newPos;
}
