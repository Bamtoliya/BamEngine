// U4-3 Opt-In Hero Fluid: High-Res 128^3 R16F Local Collision SDF Generator
// Evaluates exact local signed distance from terrain heightfield + domain bounds + static/dynamic Box/Sphere/Capsule colliders.
// Zero-Cost OFF: Only dispatched when bEnableHighResSdf128 or r.Fluid.HeroHighResSdf128 is enabled.
#include "pbfFluid.hlsli"

Texture2D<float2> gTerrainHeight : register(t0, space3);
SamplerState gLinearClamp : register(s0, space1);
[[vk::image_format("r16f")]]
RWTexture3D<float> gCollisionSdf128Out : register(u2, space3);

static const uint HERO_SDF128_DIM = 128u;

[numthreads(8, 8, 8)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= HERO_SDF128_DIM || id.y >= HERO_SDF128_DIM || id.z >= HERO_SDF128_DIM)
        return;

    float3 uvw = (float3(id) + 0.5f) / float(HERO_SDF128_DIM);
    float3 localPos = (uvw * 2.0f - 1.0f) * BoundsHalfExtents;

    float sdf = 256.0f;

    // 1. Domain boundary walls / floor plane
    if ((Flags & PBF_FLAG_CONTAIN_IN_BOX) != 0u)
    {
        float3 distToWall = BoundsHalfExtents - abs(localPos);
        float boxInteriorSdf = min(distToWall.x, min(distToWall.y, distToWall.z));
        sdf = min(sdf, boxInteriorSdf);
    }
    else
    {
        sdf = min(sdf, localPos.y - TerrainFloorPlane.w);
    }

    // 2. Terrain heightfield (slope-corrected perpendicular signed distance)
    if ((Flags & PBF_FLAG_TERRAIN_COLLISION) != 0u && (Flags & PBF_FLAG_HAS_TERRAIN_HEIGHTMAP) != 0u)
    {
        float2 sampled = gTerrainHeight.SampleLevel(gLinearClamp, uvw.xz, 0.0f);
        float terrainY = sampled.x;
        float waterY = sampled.y;
        // Preserve plunge pool submergence below water surface while colliding accurately with dry terrain slopes
        bool isPlungePool = (waterY > terrainY + 0.02f) && (waterY < EmitterOffset.y - 2.5f);
        if (!isPlungePool && terrainY > TerrainFloorPlane.w)
        {
            float3 terrainNormal = PbfTerrainNormal(gTerrainHeight, gLinearClamp, uvw.xz);
            float terrainSdf = (localPos.y - terrainY) * max(terrainNormal.y, 0.15f);
            sdf = min(sdf, terrainSdf);
        }
    }

    // 3. Static / Dynamic Box OBB, Sphere, and Capsule colliders inside the volume AABB
    if ((Flags & PBF_FLAG_COLLIDER_COLLISION) != 0u)
    {
        const uint obstacles = min(ObstacleCount, PBF_MAX_OBSTACLES);
        [loop]
        for (uint o = 0u; o < obstacles; ++o)
        {
            float3 obsNormal;
            float obsSdf = EvaluatePbfObstacleSdf(Obstacles[o], localPos, obsNormal);
            sdf = min(sdf, obsSdf);
        }
    }

    gCollisionSdf128Out[id] = clamp(sdf, -256.0f, 256.0f);
}
