#pragma once

struct RHIDesc;

namespace Engine
{
	enum class ERHIType
	{
		Unknown,
		SDLGPU,
		DirectX12,		// LH, Z:[0,1], Y-UP Row-Major (adjust needed)
		Vulkan,			// LH, Z:[0,1], Y-DOWN Column-Major
		Metal,			// LH, Z:[0,1], Y-UP Column-Major
		WebGPU
	};

	struct RendererDesc
	{
		ERHIType rhiType = ERHIType::Unknown;
		RHIDesc* rhiDesc = {};
	};
}
