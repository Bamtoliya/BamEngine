#include "pbfFluid.hlsli"

RWStructuredBuffer<GpuFluidParticleState> gParticles : register(u0, space3);
RWByteAddressBuffer gHashGrid : register(u1, space3);
[[vk::image_format("rg16f")]]
RWTexture3D<float2> gSdfOut : register(u2, space3);

static const uint PBF_SDF_DIM = 64u;

float SmoothMin(float a, float b, float k)
{
    if (k <= 1e-5f)
        return min(a, b);
    float h = saturate(0.5f + 0.5f * (b - a) / k);
    return lerp(b, a, h) - k * h * (1.0f - h);
}

[numthreads(8, 8, 8)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= PBF_SDF_DIM || id.y >= PBF_SDF_DIM || id.z >= PBF_SDF_DIM)
        return;

    float3 uvw = (float3(id) + 0.5f) / float(PBF_SDF_DIM);
    float3 voxelPos = (uvw * 2.0f - 1.0f) * BoundsHalfExtents;

    float maxExtent = max(BoundsHalfExtents.x, max(BoundsHalfExtents.y, BoundsHalfExtents.z));
    float voxelSize = (maxExtent * 2.0f) / float(PBF_SDF_DIM);
    // 복셀 해상도 대비 입자가 누락되지 않도록 시각적 융합 반경 보정 (27-셀 탐색 범위 내 유지)
    const bool cohesiveBlob = (Flags & PBF_FLAG_COHESIVE_BLOB) != 0u;
    float renderRadius = cohesiveBlob
        ? clamp(max(ParticleRadius * 2.05f, voxelSize * 1.10f), 0.05f, max(KernelRadius * 1.55f, voxelSize * 1.40f))
        : clamp(max(ParticleRadius * 2.1f, voxelSize * 0.95f), 0.05f, max(KernelRadius * 1.65f, voxelSize * 1.15f));
    // DebugSdfMode == 0 이면 DebugSpheres (샤프 구), 그 외 Smooth-Min 액체/슬라임 융합
    float smoothK = (DebugSdfMode < 0.5f) ? 0.0f : (renderRadius * (cohesiveBlob ? 1.35f : 0.85f));

    int3 baseCell = PbfPosToCell(voxelPos);
    float minSdf = renderRadius * 2.5f;
    float foamWeightedSum = 0.0f;
    float foamWeightTotal = 0.0f;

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
                    GpuFluidParticleState p = gParticles[neighbor];
                    if (p.PositionAndAge.w >= 0.0f)
                    {
                        float d = length(voxelPos - p.PositionAndAge.xyz) - renderRadius;
                        minSdf = SmoothMin(minSdf, d, smoothK);

                        float w = saturate(1.0f - d / (renderRadius * 1.5f));
                        if (w > 0.0f)
                        {
                            foamWeightedSum += p.VelocityAndFoam.w * w;
                            foamWeightTotal += w;
                        }
                    }

                    neighbor = gHashGrid.Load((HashTableSize + neighbor) * 4u);
                    ++visited;
                }
            }
        }
    }

    float avgFoam = (foamWeightTotal > 1e-4f) ? saturate(foamWeightedSum / foamWeightTotal) : 0.0f;
    gSdfOut[id] = float2(minSdf, avgFoam);
}
