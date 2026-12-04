// DirectX cube order: +X, -X, +Y, -Y, +Z, -Z.
float3 SkyIblCubeDirection(uint face, uint2 pixel, uint2 size)
{
    const float2 uv = 2.0f * (float2(pixel) + 0.5f) / float2(size) - 1.0f;
    switch (face)
    {
    case 0: return normalize(float3(1.0f, -uv.y, -uv.x));
    case 1: return normalize(float3(-1.0f, -uv.y, uv.x));
    case 2: return normalize(float3(uv.x, 1.0f, uv.y));
    case 3: return normalize(float3(uv.x, -1.0f, -uv.y));
    case 4: return normalize(float3(uv.x, -uv.y, 1.0f));
    default: return normalize(float3(-uv.x, -uv.y, -1.0f));
    }
}
