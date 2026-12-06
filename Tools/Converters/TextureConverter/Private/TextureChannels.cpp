#include "TextureChannels.h"

#include <limits>
#include <utility>

namespace Tools
{
	namespace
	{
		bool GetPixelBufferSize(uint32_t width, uint32_t height, std::size_t& size)
		{
			if (width == 0 || height == 0) return false;
			const std::size_t maxSize = (std::numeric_limits<std::size_t>::max)();
			if (static_cast<std::size_t>(width) > maxSize / 4 / height) return false;
			size = static_cast<std::size_t>(width) * height * 4;
			return true;
		}

		bool IsValidChannel(ETextureChannel channel)
		{
			return static_cast<uint8_t>(channel) <= static_cast<uint8_t>(ETextureChannel::Alpha);
		}
	}

	ETextureChannelResult PackTextureChannels(uint32_t width, uint32_t height,
		std::span<const TextureChannelImage> images, const std::array<TextureChannelSource, 4>& sources,
		TextureChannelImage& output)
	{
		std::size_t size = 0;
		if (!GetPixelBufferSize(width, height, size)) return ETextureChannelResult::InvalidDimensions;

		for (const auto& source : sources)
		{
			if (source.UseConstant) continue;
			if (!IsValidChannel(source.Channel)) return ETextureChannelResult::InvalidChannel;
			if (source.ImageIndex >= images.size()) return ETextureChannelResult::InvalidSource;
			const auto& image = images[source.ImageIndex];
			std::size_t imageSize = 0;
			if (!GetPixelBufferSize(image.Width, image.Height, imageSize) || image.Pixels.size() != imageSize)
				return ETextureChannelResult::InvalidImage;
			if (image.Width != width || image.Height != height) return ETextureChannelResult::ImageSizeMismatch;
		}

		TextureChannelImage result{ width, height, std::vector<uint8_t>(size) };
		for (std::size_t pixel = 0; pixel < size; pixel += 4)
		{
			for (std::size_t channel = 0; channel < sources.size(); ++channel)
			{
				const auto& source = sources[channel];
				result.Pixels[pixel + channel] = source.UseConstant ? source.Constant
					: images[source.ImageIndex].Pixels[pixel + static_cast<std::size_t>(source.Channel)];
			}
		}
		output = std::move(result);
		return ETextureChannelResult::Success;
	}

	ETextureChannelResult ExtractTextureChannel(const TextureChannelImage& image, ETextureChannel channel,
		TextureChannelImage& output)
	{
		std::size_t size = 0;
		if (!GetPixelBufferSize(image.Width, image.Height, size) || image.Pixels.size() != size)
			return ETextureChannelResult::InvalidImage;
		if (!IsValidChannel(channel)) return ETextureChannelResult::InvalidChannel;

		TextureChannelImage result{ image.Width, image.Height, std::vector<uint8_t>(size) };
		for (std::size_t pixel = 0; pixel < size; pixel += 4)
		{
			const uint8_t value = image.Pixels[pixel + static_cast<std::size_t>(channel)];
			result.Pixels[pixel] = value;
			result.Pixels[pixel + 1] = value;
			result.Pixels[pixel + 2] = value;
			result.Pixels[pixel + 3] = 255;
		}
		output = std::move(result);
		return ETextureChannelResult::Success;
	}
}
