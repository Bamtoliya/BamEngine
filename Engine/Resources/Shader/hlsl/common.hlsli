#ifndef BAM_COMMON_HLSL
#define BAM_COMMON_HLSL

struct FoliageWindData
{
	float4 DirectionSpeedStrength;
	float4 GustTurbulenceCount;
	float4 Interactors[8];
	float4 TrailOriginAndInvSpan; // xy: world XZ origin, z: 1 / worldSpan, w: enabled (1 or 0)
	float4 InteractorStrengths[2]; // 각 인터랙터별 눌림 강도 [0..1] (index i -> [i>>2][i&3])
};

struct RainWetnessPatch
{
	float4 PositionAndStrength;
	float4 NormalAndHold;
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
	uint RainWetnessCount;
	float2 EnvironmentPadding;
	RainWetnessPatch RainWetnessPatches[24];
	float4 GroundWetnessCenterAndWidth;
	uint   GroundWetnessTextureIndex;
	uint3  GroundWetnessPadding;
	float4 WeatherParams;    // x: Accumulation (0..1), y: Type (0=None, 1=Snow, 2=Ash), z: RainIntensity, w: MinAltitude (m)
	float4 WeatherMapParams; // xy: Wind drift XZ (m), z: 1/Scale (0=disabled), w: Contrast (0..1)
	float4 WeatherOcclusionBounds; // xy: centerXZ, z: topY, w: 1/Span (0=disabled)
	uint   WeatherOcclusionTextureIndex;
	uint3  WeatherOcclusionPadding;
	float4 GlobalMaterialParams[16]; // Phase E3: 범용 전역 머티리얼 파라미터 (MPC)
	float4 WorldStampBounds; // xy: originXZ (m), z: 1/Span (0=disabled), w: texelSize (m)
	uint   WorldStampTextureIndex;
	uint3  WorldStampPadding;
};

#ifdef BAM_COMMON_SDL_VERTEX_BINDING
[[vk::binding(0, 1)]]
#endif
ConstantBuffer<CommonData> commonData : register(b0, space0);

#endif
