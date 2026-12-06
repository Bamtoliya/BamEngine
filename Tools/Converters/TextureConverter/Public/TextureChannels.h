#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Tools
{
	enum class ETextureChannel : uint8_t
	{
		Red,
		Green,
		Blue,
		Alpha,
	};

	enum class ETextureChannelResult
	{
		Success,
		InvalidDimensions,
		InvalidImage,
		ImageSizeMismatch,
		InvalidSource,
		InvalidChannel,
	};

	struct TextureChannelImage
	{
		uint32_t Width = 0;
		uint32_t Height = 0;
		std::vector<uint8_t> Pixels;
	};

	struct TextureChannelSource
	{
		bool UseConstant = true;
		uint8_t Constant = 0;
		std::size_t ImageIndex = 0;
		ETextureChannel Channel = ETextureChannel::Red;
	};

	// Pixels are tightly packed RGBA8 values; no color-space conversion is performed.
	ETextureChannelResult PackTextureChannels(uint32_t width, uint32_t height,
		std::span<const TextureChannelImage> images, const std::array<TextureChannelSource, 4>& sources,
		TextureChannelImage& output);
	ETextureChannelResult ExtractTextureChannel(const TextureChannelImage& image, ETextureChannel channel,
		TextureChannelImage& output);
}
