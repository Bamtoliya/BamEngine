struct HiZBuildConstants
{
    float4x4 ViewProj;
    uint4 Dimensions; // x: srcW, y: srcH, z: dstW, w: dstH
};
ConstantBuffer<HiZBuildConstants> hiz : register(b0, space3);

Texture2D<float4> g_ScenePosition : register(t0, space3);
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
            const float4 pos = g_ScenePosition.Load(int3(px, py, 0));
            if (pos.w <= 0.5f)
            {
                // 하늘/빈 픽셀이 하나라도 포함되면 보수적으로 원거리(1.0)로 처리해 오컬링을 막는다.
                maxDepth = 1.0f;
                g_HiZOut[id.xy] = maxDepth;
                return;
            }
            const float4 clip = mul(hiz.ViewProj, float4(pos.xyz, 1.0f));
            const float depth = (clip.w > 1e-5f) ? saturate(clip.z / clip.w) : 0.0f;
            maxDepth = max(maxDepth, depth);
        }
    }

    g_HiZOut[id.xy] = maxDepth;
}
