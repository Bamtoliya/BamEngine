#pragma once

namespace Engine
{
	class RHI;
	class RHITexture;

	// Shared by sky draws and HDR captures. The resource manager owns the texture.
	RHITexture* GetAtmosphereTransmittanceLut(RHI& rhi);
	RHITexture* GetAtmosphereMultipleScatteringLut(RHI& rhi);
}
