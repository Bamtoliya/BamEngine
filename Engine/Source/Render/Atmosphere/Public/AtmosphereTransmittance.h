#pragma once

#include "Types.h"

namespace Engine
{
	class RHI;
	class RHITexture;

	// Shared by sky draws and HDR captures. The resource manager owns the texture.
	RHITexture* GetAtmosphereTransmittanceLut(RHI& rhi);
	RHITexture* GetAtmosphereMultipleScatteringLut(RHI& rhi);
	// CPU-side atmospheric transmittance lookup matching the GPU LUT (sunCosZenith = SunDirection.y).
	vec3 SampleAtmosphereTransmittance(f32 sunCosZenith, f32 altitudeMeters = 2.0f);
}
