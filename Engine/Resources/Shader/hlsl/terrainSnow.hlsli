#ifndef BAM_TERRAIN_SNOW_HLSLI
#define BAM_TERRAIN_SNOW_HLSLI

#include "surfaceAccumulation.hlsli"

float TerrainSnowDryMask(Texture2D<float> mask, float2 uv)
{
    uint w, h;
    mask.GetDimensions(w, h);
    if (w < 2 || h < 2)
        return 1.0f;

    const int2 last = int2(w, h) - 1;
    const float2 coord = saturate(uv) * float2(last);
    const int2 center = int2(round(coord));
    const float3 wx = SnowFilterWeights(coord.x - center.x);
    const float3 wy = SnowFilterWeights(coord.y - center.y);
    float water = 0.0f;
    [unroll] for (int y = 0; y < 3; ++y)
    {
        [unroll] for (int x = 0; x < 3; ++x)
        {
            const int2 p = clamp(center + int2(x - 1, y - 1), int2(0, 0), last);
            const float v = mask.Load(int3(p, 0));
            water += wx[x] * wy[y] * ((v > 0.12f && v < 0.5f) ? 1.0f : 0.0f);
        }
    }
    return 1.0f - smoothstep(0.02f, 0.80f, water);
}

#ifndef BAM_TERRAIN_SNOW_PIXEL
Texture2D<float> snowTerrainMask : register(t11, space3);

// 지형, 그림자, 모션 패스에서 같은 원본 정점의 월드 Y 오프셋을 계산한다.
float TerrainSnowHeight(Texture2D<float> heights, int2 index, int2 last, float3 heightfield,
    float4x4 world, float3 worldPos)
{
    const float amount = saturate(commonData.WeatherParams.x);
    [branch] if (amount <= 0.3f || round(commonData.WeatherParams.y) != 1.0f)
        return 0.0f;

    const int2 lo = max(index - 1, 0);
    const int2 hi = min(index + 1, last);
    const float dx = heights.Load(int3(hi.x, index.y, 0)) - heights.Load(int3(lo.x, index.y, 0));
    const float dz = heights.Load(int3(index.x, hi.y, 0)) - heights.Load(int3(index.x, lo.y, 0));
    const float2 span = max(float2(hi - lo) * heightfield.yz, float2(1e-6f, 1e-6f));
    const float3 tx = mul(world, float4(span.x, dx * heightfield.x, 0, 0)).xyz;
    const float3 tz = mul(world, float4(0, dz * heightfield.x, span.y, 0)).xyz;
    const float slope = smoothstep(0.36f, 0.82f, normalize(cross(tz, tx)).y);
    const float altitude = smoothstep(-2.0f, 4.0f, worldPos.y - commonData.WeatherParams.w);
    const float2 uv = float2(index) / max(float2(last), 1.0f);
    const float exposure = TerrainSnowDryMask(snowTerrainMask, uv) * SampleWeatherOcclusion(worldPos, true);
    const float localAmount = amount * (0.45f + 0.55f * SampleSpatialWeatherFactor(worldPos.xz));
    const float drift = WeatherValueNoise(worldPos.xz * 0.45f);
    return 0.06f * smoothstep(0.3f, 1.0f, localAmount * altitude * exposure) * slope * lerp(0.65f, 1.0f, drift);
}
#endif

#endif
