#ifndef PBF_SSFR_HLSLI
#define PBF_SSFR_HLSLI

static const uint SSFR_MAX_DEPTH_U32 = 0x7F7FFFFFu;
static const float SSFR_SKY_DEPTH = 1.0e5f;
static const uint SSFR_INVALID_BINDLESS_INDEX = 0xFFFFFFFFu;
static const uint PBF_ANISOTROPY_STRIDE = 64u;

// U4-1 Anisotropic SSFR 입자별 주축 공분산 출력 구조체 (64 bytes, ParticleFluidVolumeComponent.h와 1:1 일치)
struct GpuParticleAnisotropy
{
    float4 SmoothedPosAndWeight; // xyz: 이웃 가중 평균 보정 위치(로컬), w: 비등방 가중치(0..1)
    float4 Axis0AndScale;        // xyz: 주축 0 (로컬 단위벡터), w: 반경 배율
    float4 Axis1AndScale;        // xyz: 주축 1 (로컬 단위벡터), w: 반경 배율
    float4 Axis2AndScale;        // xyz: 주축 2 (로컬 단위벡터), w: 반경 배율
};

GpuParticleAnisotropy LoadParticleAnisotropy(ByteAddressBuffer buf, uint idx)
{
    const uint baseAddr = idx * PBF_ANISOTROPY_STRIDE;
    GpuParticleAnisotropy a;
    a.SmoothedPosAndWeight = asfloat(buf.Load4(baseAddr));
    a.Axis0AndScale = asfloat(buf.Load4(baseAddr + 16u));
    a.Axis1AndScale = asfloat(buf.Load4(baseAddr + 32u));
    a.Axis2AndScale = asfloat(buf.Load4(baseAddr + 48u));
    return a;
}

#ifndef PBF_SSFR_SKIP_B0_CBUFFER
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

    // U4-1 Opt-In Anisotropic SSFR (offset 224, total 240 bytes)
    uint AnisotropyBufferIndex; // space5 Bindless index (0xFFFFFFFFu = default spherical path)
    float AnisotropyStrength;   // 0..1 blend strength
    float AnisotropyMinScale;   // lower eigenvalue scale clamp
    float AnisotropyMaxScale;   // upper eigenvalue scale clamp
};
#endif

#endif // PBF_SSFR_HLSLI
