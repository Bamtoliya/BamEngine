#ifndef BAM_SURFACE_WETNESS_HLSLI
#define BAM_SURFACE_WETNESS_HLSLI

#include "common.hlsli"

void ApplySurfaceWetness(inout float3 albedo, inout float roughness, float metallic)
{
	const float amount = commonData.SurfaceWetness * (1.0f - metallic);
	if (amount <= 0.0f)
		return;

	albedo *= lerp(1.0f, 0.72f, amount);
	roughness = lerp(roughness, max(roughness * 0.55f, 0.04f), amount);
}

#endif
