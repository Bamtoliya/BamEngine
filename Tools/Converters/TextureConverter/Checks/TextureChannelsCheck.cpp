#include "TextureChannels.h"

#include <array>
#include <iostream>

namespace
{
	int failures = 0;

	void Expect(bool condition, const char* name)
	{
		std::cout << (condition ? "[PASS] " : "[FAIL] ") << name << '\n';
		if (!condition) ++failures;
	}
}

int main()
{
	using namespace Tools;
	const std::array<TextureChannelImage, 2> images = {
		TextureChannelImage{ 2, 1, { 10, 20, 30, 40, 50, 60, 70, 80 } },
		TextureChannelImage{ 2, 1, { 1, 2, 3, 4, 5, 6, 7, 8 } }
	};
	const std::array<TextureChannelSource, 4> sources = {
		TextureChannelSource{ false, 0, 0, ETextureChannel::Green },
		TextureChannelSource{ false, 0, 1, ETextureChannel::Alpha },
		TextureChannelSource{ true, 123 },
		TextureChannelSource{ false, 0, 0, ETextureChannel::Red }
	};
	TextureChannelImage output;
	auto result = PackTextureChannels(2, 1, images, sources, output);
	Expect(result == ETextureChannelResult::Success && output.Width == 2 && output.Height == 1 &&
		output.Pixels == std::vector<uint8_t>{ 20, 4, 123, 10, 60, 8, 123, 50 }, "pack sources and constant");

	result = ExtractTextureChannel(images[0], ETextureChannel::Alpha, output);
	Expect(result == ETextureChannelResult::Success &&
		output.Pixels == std::vector<uint8_t>{ 40, 40, 40, 255, 80, 80, 80, 255 }, "extract alpha");

	TextureChannelImage inPlace = images[0];
	result = ExtractTextureChannel(inPlace, ETextureChannel::Blue, inPlace);
	Expect(result == ETextureChannelResult::Success &&
		inPlace.Pixels == std::vector<uint8_t>{ 30, 30, 30, 255, 70, 70, 70, 255 }, "extract in place");

	const auto previous = output.Pixels;
	result = PackTextureChannels(1, 1, images, sources, output);
	Expect(result == ETextureChannelResult::ImageSizeMismatch && output.Pixels == previous, "size mismatch preserves output");
	auto invalidSources = sources;
	invalidSources[0].ImageIndex = images.size();
	result = PackTextureChannels(2, 1, images, invalidSources, output);
	Expect(result == ETextureChannelResult::InvalidSource && output.Pixels == previous, "invalid source preserves output");
	invalidSources = sources;
	invalidSources[0].Channel = static_cast<ETextureChannel>(4);
	result = PackTextureChannels(2, 1, images, invalidSources, output);
	Expect(result == ETextureChannelResult::InvalidChannel && output.Pixels == previous, "invalid channel");
	result = PackTextureChannels(0, 1, images, sources, output);
	Expect(result == ETextureChannelResult::InvalidDimensions && output.Pixels == previous, "invalid dimensions");
	const TextureChannelImage invalidImage{ 1, 1, { 1, 2, 3 } };
	result = ExtractTextureChannel(invalidImage, ETextureChannel::Red, output);
	Expect(result == ETextureChannelResult::InvalidImage && output.Pixels == previous, "invalid pixel buffer");

	const std::array<TextureChannelSource, 4> constants = {
		TextureChannelSource{ true, 1 }, TextureChannelSource{ true, 2 },
		TextureChannelSource{ true, 3 }, TextureChannelSource{ true, 255 }
	};
	result = PackTextureChannels(1, 1, {}, constants, output);
	Expect(result == ETextureChannelResult::Success && output.Pixels == std::vector<uint8_t>{ 1, 2, 3, 255 },
		"constant-only image");
	return failures == 0 ? 0 : 1;
}
