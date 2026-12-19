// 반투명 흐린 굴절(G9)용 장면 색 밉 피라미드. 장면 색 복사본(t0, space3)을 2×2 평균으로 줄여
// 피라미드 텍스처의 밉 0~3(원본의 1/2~1/16)을 u2~u5, space3에 한 번의 Dispatch로 쓴다.
// 스레드 그룹 하나가 밉 0의 16×16 영역을 맡는다(밉 1 8×8, 밉 2 4×4, 밉 3 2×2).

Texture2D<float4> gSource : register(t0, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gMip0 : register(u2, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gMip1 : register(u3, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gMip2 : register(u4, space3);
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> gMip3 : register(u5, space3);

groupshared float4 gTile[8][8];

float4 LoadSource(int2 pixel, int2 sourceMax)
{
    return gSource.Load(int3(min(pixel, sourceMax), 0));
}

// 리소스를 함수 인자로 넘기지 않는다(SPIR-V 빌드 호환). 밉 크기를 넘는 텍셀은 쓰지 않는다.
#define STORE_MIP(target, pixel, value) { uint w_, h_; target.GetDimensions(w_, h_); if ((pixel).x < w_ && (pixel).y < h_) target[pixel] = (value); }

[numthreads(8, 8, 1)]
void main(uint3 groupId : SV_GroupID, uint3 threadId : SV_GroupThreadID)
{
    uint sourceWidth, sourceHeight;
    gSource.GetDimensions(sourceWidth, sourceHeight);
    const int2 sourceMax = int2(max(sourceWidth, 1u), max(sourceHeight, 1u)) - 1;

    // 밉 0: 스레드마다 2×2 텍셀. 각 텍셀은 원본 2×2 평균이다.
    float4 sum = 0.0f;
    [unroll]
    for (uint y = 0; y < 2; ++y)
    {
        [unroll]
        for (uint x = 0; x < 2; ++x)
        {
            const uint2 mip0 = groupId.xy * 16u + threadId.xy * 2u + uint2(x, y);
            const int2 source = int2(mip0 * 2u);
            const float4 value = 0.25f * (LoadSource(source, sourceMax) + LoadSource(source + int2(1, 0), sourceMax) +
                LoadSource(source + int2(0, 1), sourceMax) + LoadSource(source + int2(1, 1), sourceMax));
            STORE_MIP(gMip0, mip0, value)
            sum += value;
        }
    }

    // 밉 1: 자기 2×2의 평균.
    const float4 mip1 = sum * 0.25f;
    const uint2 mip1Pixel = groupId.xy * 8u + threadId.xy;
    STORE_MIP(gMip1, mip1Pixel, mip1)
    gTile[threadId.y][threadId.x] = mip1;
    GroupMemoryBarrierWithGroupSync();

    // 밉 2: 짝수 스레드가 이웃 2×2 스레드의 밉 1을 평균한다.
    float4 mip2 = 0.0f;
    const bool evenThread = all((threadId.xy & 1u) == 0u);
    if (evenThread)
    {
        mip2 = 0.25f * (gTile[threadId.y][threadId.x] + gTile[threadId.y][threadId.x + 1] +
            gTile[threadId.y + 1][threadId.x] + gTile[threadId.y + 1][threadId.x + 1]);
        const uint2 mip2Pixel = groupId.xy * 4u + threadId.xy / 2u;
        STORE_MIP(gMip2, mip2Pixel, mip2)
    }
    GroupMemoryBarrierWithGroupSync();
    if (evenThread)
        gTile[threadId.y][threadId.x] = mip2;
    GroupMemoryBarrierWithGroupSync();

    // 밉 3: 4의 배수 스레드가 짝수 자리에 남긴 밉 2를 평균한다.
    if (all((threadId.xy & 3u) == 0u))
    {
        const float4 mip3 = 0.25f * (gTile[threadId.y][threadId.x] + gTile[threadId.y][threadId.x + 2] +
            gTile[threadId.y + 2][threadId.x] + gTile[threadId.y + 2][threadId.x + 2]);
        const uint2 mip3Pixel = groupId.xy * 2u + threadId.xy / 4u;
        STORE_MIP(gMip3, mip3Pixel, mip3)
    }
}
