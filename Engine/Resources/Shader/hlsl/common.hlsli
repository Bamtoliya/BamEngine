#ifndef BAM_COMMON_HLSL
#define BAM_COMMON_HLSL

struct FoliageWindData
{
	float4 DirectionSpeedStrength;
	float4 GustTurbulenceCount;
	float4 Interactors[8];
};

struct CommonData
{
	float4x4 View;
	float4x4 InvView;
	float4x4 Projection;
	float4x4 InvProjection;
	float4x4 ViewProjection;
	float4x4 InvViewProjection;
	float3 CameraPos;
	float Time;
	FoliageWindData FoliageWind;
	float SurfaceWetness;
	float3 EnvironmentPadding;
};

#ifdef BAM_COMMON_SDL_VERTEX_BINDING
[[vk::binding(0, 1)]]
#endif
ConstantBuffer<CommonData> commonData : register(b0, space0);

#endif
