#ifndef PBF_SSFR_HLSLI
#define PBF_SSFR_HLSLI

static const uint SSFR_MAX_DEPTH_U32 = 0x7F7FFFFFu;
static const float SSFR_SKY_DEPTH = 1.0e5f;

cbuffer SsfrParams : register(b0, space3)
{
    float4x4 LocalToWorld;
    float4x4 View;
    float4x4 ViewProj;

    uint ScreenWidth;
    uint ScreenHeight;
    uint MaxParticles;
    float ParticleRadius;

    float ProjY;
    float BlurDirX;
    float BlurDirY;
    uint PassIndex; // 0: uint->float 수평 블러, 1: float->float 수직 블러
};

#endif // PBF_SSFR_HLSLI
