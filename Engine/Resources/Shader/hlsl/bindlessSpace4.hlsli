#ifndef BAM_BINDLESS_SPACE4_HLSLI
#define BAM_BINDLESS_SPACE4_HLSLI

#ifndef _WEBGPU_
// 공용 Bindless Texture2D 배열 및 리니어 샘플러 (space4).
// WeatherOcclusion, WorldStamp 등 space4 bindless 텍스처를 함께 쓰는 셰이더에서 중복 선언 충돌을 방지한다.
Texture2D<float4> g_BindlessTextures2D[] : register(t0, space4);
SamplerState g_BindlessLinearSampler : register(s0, space4);
#endif

#endif
