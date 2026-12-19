#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "AudioMixer.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Engine
{
	struct ENGINE_API AudioClipVariation
	{
		std::string clipPath{};
		f32 weight = 1.0f;
	};

	struct ENGINE_API AudioEventPlaybackState
	{
		int32 lastVariationIndex = -1;
		f32 lastPlayTime = -1.0e9f;
		uint64 playCount = 0;
	};

	struct ENGINE_API ResolvedAudioEvent
	{
		bool valid = false;
		int32 variationIndex = -1;
		std::string clipPath{};
		f32 volume = 1.0f;
		f32 pitch = 1.0f;
		EAudioBus bus = EAudioBus::SFX;
		bool spatial3D = true;
	};

	struct ENGINE_API AudioEventAsset
	{
		std::string name{};
		std::vector<AudioClipVariation> variations{};
		bool avoidImmediateRepeat = true;
		f32 volumeMin = 1.0f;
		f32 volumeMax = 1.0f;
		f32 pitchMin = 1.0f;
		f32 pitchMax = 1.0f;
		f32 cooldownSeconds = 0.0f;
		EAudioBus bus = EAudioBus::SFX;
		bool spatial3D = true;

		[[nodiscard]] ResolvedAudioEvent ResolveVariation(AudioEventPlaybackState& state, f32 currentTimeSeconds, uint64 seed = 0) const;

		[[nodiscard]] bool SaveToFile(const std::filesystem::path& path) const;
		[[nodiscard]] bool LoadFromFile(const std::filesystem::path& path);
		[[nodiscard]] bool SaveToJson(std::string& outJson) const;
		[[nodiscard]] bool LoadFromJson(std::string_view json);
	};

	[[nodiscard]] ENGINE_API ResolvedAudioEvent ResolveVariation(
		const AudioEventAsset& asset, AudioEventPlaybackState& state, f32 currentTimeSeconds, uint64 seed = 0);
}
