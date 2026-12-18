#pragma once

#include <cctype>
#include <string_view>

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

	constexpr ERHIType DefaultHostRHIType() noexcept
	{
#if defined(__EMSCRIPTEN__)
		return ERHIType::WebGPU;
#elif defined(_WIN32)
		return ERHIType::DirectX12;
#else
		return ERHIType::Vulkan;
#endif
	}

	constexpr const char* RHITypeToString(ERHIType type) noexcept
	{
		switch (type)
		{
		case ERHIType::SDLGPU: return "SDLGPU";
		case ERHIType::DirectX12: return "DirectX12";
		case ERHIType::Vulkan: return "Vulkan";
		case ERHIType::Metal: return "Metal";
		case ERHIType::WebGPU: return "WebGPU";
		default: return "Unknown";
		}
	}

	inline bool ParseRHIType(std::string_view text, ERHIType& outType) noexcept
	{
		auto equalsIgnoreCase = [](std::string_view a, std::string_view b) noexcept -> bool
		{
			if (a.size() != b.size()) return false;
			for (std::size_t i = 0; i < a.size(); ++i)
			{
				if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
					return false;
			}
			return true;
		};

		if (equalsIgnoreCase(text, "dx12") || equalsIgnoreCase(text, "directx12") || equalsIgnoreCase(text, "d3d12"))
		{
			outType = ERHIType::DirectX12;
			return true;
		}
		if (equalsIgnoreCase(text, "vulkan") || equalsIgnoreCase(text, "vk"))
		{
			outType = ERHIType::Vulkan;
			return true;
		}
		if (equalsIgnoreCase(text, "sdlgpu") || equalsIgnoreCase(text, "sdl"))
		{
			outType = ERHIType::SDLGPU;
			return true;
		}
		if (equalsIgnoreCase(text, "webgpu"))
		{
			outType = ERHIType::WebGPU;
			return true;
		}
		if (equalsIgnoreCase(text, "metal"))
		{
			outType = ERHIType::Metal;
			return true;
		}
		return false;
	}
}
