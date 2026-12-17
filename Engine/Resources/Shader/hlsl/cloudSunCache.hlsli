#ifndef BAM_CLOUD_SUN_CACHE_HLSLI
#define BAM_CLOUD_SUN_CACHE_HLSLI

static const uint CLOUD_SUN_CACHE_WIDTH = 256u;
static const uint CLOUD_SUN_CACHE_HEIGHT = 128u;
static const uint CLOUD_SUN_CACHE_SLICES = 96u;

struct CloudSunCacheData
{
    float4 CenterAndEnabled;
    float4 RightAndWidth;
    float4 UpAndHeight;
    float4 DepthAndLength;
};

#endif
