struct HiZBuildConstants
{
    float4x4 ViewProj;
    uint4 Dimensions; // x: srcW, y: srcH, z: dstW, w: dstH
};
ConstantBuffer<HiZBuildConstants> hiz : register(b0, space3);

Texture2D<float> g_SceneDepth : register(t0, space3);
RWTexture2D<float> g_HiZOut : register(u2, space3);

// 8x8 소스 픽셀 블록의 보수적 최대 깊이(Standard-Z: 0=Near, 1=Far)를 1텍셀로 다운샘플한다.
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= hiz.Dimensions.z || id.y >= hiz.Dimensions.w)
        return;

    const uint2 base = id.xy * 8u;
    float maxDepth = 0.0f;

    for (uint dy = 0u; dy < 8u; ++dy)
    {
        const uint py = min(base.y + dy, hiz.Dimensions.y - 1u);
        for (uint dx = 0u; dx < 8u; ++dx)
        {
            const uint px = min(base.x + dx, hiz.Dimensions.x - 1u);
            const float depth = g_SceneDepth.Load(int3(px, py, 0));
            maxDepth = max(maxDepth, depth);
        }
    }

    g_HiZOut[id.xy] = maxDepth;
}
