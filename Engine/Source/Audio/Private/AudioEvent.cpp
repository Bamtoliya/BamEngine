#include "AudioEvent.h"

#include <archive/JsonArchive.h>

#include <algorithm>
#include <cmath>
#include <random>

namespace Engine
{
	namespace AudioEventDetail
	{
		static uint64 MixSeed(uint64 seed, uint64 playCount) noexcept
		{
			uint64 z = seed + (playCount + 1ULL) * 0x9e3779b97f4a7c15ULL;
			z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
			z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
			return z ^ (z >> 31);
		}

		static archive::ArchiveResult WriteAsset(archive::IArchive& ar, const AudioEventAsset& asset)
		{
			if (const auto res = ar.Write("Name", asset.name); !res) return res;
			if (const auto res = ar.Write("AvoidImmediateRepeat", asset.avoidImmediateRepeat); !res) return res;
			if (const auto res = ar.Write("VolumeMin", asset.volumeMin); !res) return res;
			if (const auto res = ar.Write("VolumeMax", asset.volumeMax); !res) return res;
			if (const auto res = ar.Write("PitchMin", asset.pitchMin); !res) return res;
			if (const auto res = ar.Write("PitchMax", asset.pitchMax); !res) return res;
			if (const auto res = ar.Write("CooldownSeconds", asset.cooldownSeconds); !res) return res;
			if (const auto res = ar.Write("Bus", std::string(AudioMixer::GetBusName(asset.bus))); !res) return res;
			if (const auto res = ar.Write("Spatial3D", asset.spatial3D); !res) return res;

			return ar.WriteObjectArray("Variations", asset.variations, [](archive::IArchive& elemAr, const AudioClipVariation& v) {
				if (const auto r = elemAr.Write("ClipPath", v.clipPath); !r) return r;
				if (const auto r = elemAr.Write("Weight", v.weight); !r) return r;
				return archive::ArchiveResult{};
			});
		}

		static archive::ArchiveResult ReadAsset(const archive::IArchive& ar, AudioEventAsset& outAsset)
		{
			AudioEventAsset candidate{};
			(void)ar.Read("Name", candidate.name);
			(void)ar.Read("AvoidImmediateRepeat", candidate.avoidImmediateRepeat);
			(void)ar.Read("VolumeMin", candidate.volumeMin);
			(void)ar.Read("VolumeMax", candidate.volumeMax);
			(void)ar.Read("PitchMin", candidate.pitchMin);
			(void)ar.Read("PitchMax", candidate.pitchMax);
			(void)ar.Read("CooldownSeconds", candidate.cooldownSeconds);

			std::string busName;
			if (ar.Read("Bus", busName))
			{
				if (const auto parsed = AudioMixer::ParseBusName(busName); parsed.has_value())
				{
					candidate.bus = *parsed;
				}
			}

			(void)ar.Read("Spatial3D", candidate.spatial3D);

			if (const auto res = ar.ReadObjectArray("Variations", candidate.variations, [](archive::IArchive& elemAr, AudioClipVariation& v) {
				if (const auto r = elemAr.Read("ClipPath", v.clipPath); !r) return r;
				(void)elemAr.Read("Weight", v.weight);
				v.weight = std::max(0.0f, v.weight);
				return archive::ArchiveResult{};
			}); !res)
			{
				return res;
			}

			candidate.volumeMin = std::max(0.0f, candidate.volumeMin);
			candidate.volumeMax = std::max(0.0f, candidate.volumeMax);
			candidate.pitchMin = std::max(0.01f, candidate.pitchMin);
			candidate.pitchMax = std::max(0.01f, candidate.pitchMax);
			candidate.cooldownSeconds = std::max(0.0f, candidate.cooldownSeconds);

			outAsset = std::move(candidate);
			return {};
		}
	}

	ResolvedAudioEvent AudioEventAsset::ResolveVariation(AudioEventPlaybackState& state, f32 currentTimeSeconds, uint64 seed) const
	{
		return Engine::ResolveVariation(*this, state, currentTimeSeconds, seed);
	}

	ResolvedAudioEvent ResolveVariation(
		const AudioEventAsset& asset, AudioEventPlaybackState& state, f32 currentTimeSeconds, uint64 seed)
	{
		ResolvedAudioEvent result{};
		if (asset.variations.empty()) return result;

		if (asset.cooldownSeconds > 0.0f && (currentTimeSeconds - state.lastPlayTime) < asset.cooldownSeconds)
		{
			return result;
		}

		struct Candidate
		{
			int32 index = -1;
			f32 weight = 0.0f;
		};

		std::vector<Candidate> candidates;
		candidates.reserve(asset.variations.size());

		for (size_t i = 0; i < asset.variations.size(); ++i)
		{
			const auto& variation = asset.variations[i];
			if (variation.clipPath.empty()) continue;
			if (variation.weight > 0.0f && std::isfinite(variation.weight))
			{
				candidates.push_back(Candidate{ static_cast<int32>(i), variation.weight });
			}
		}

		if (candidates.empty()) return result;

		std::vector<Candidate> filtered;
		filtered.reserve(candidates.size());
		if (asset.avoidImmediateRepeat && candidates.size() > 1 && state.lastVariationIndex >= 0)
		{
			for (const auto& c : candidates)
			{
				if (c.index != state.lastVariationIndex)
				{
					filtered.push_back(c);
				}
			}
		}

		const auto& pool = filtered.empty() ? candidates : filtered;

		f32 totalWeight = 0.0f;
		for (const auto& c : pool) totalWeight += c.weight;
		if (totalWeight <= 0.0f) return result;

		std::mt19937_64 rng(AudioEventDetail::MixSeed(seed, state.playCount));
		std::uniform_real_distribution<f32> weightDist(0.0f, totalWeight);
		const f32 pick = weightDist(rng);

		int32 chosenIndex = pool.back().index;
		f32 accum = 0.0f;
		for (const auto& c : pool)
		{
			accum += c.weight;
			if (pick < accum)
			{
				chosenIndex = c.index;
				break;
			}
		}

		const f32 minVol = std::max(0.0f, std::min(asset.volumeMin, asset.volumeMax));
		const f32 maxVol = std::max(minVol, std::max(asset.volumeMin, asset.volumeMax));
		const f32 minPitch = std::max(0.01f, std::min(asset.pitchMin, asset.pitchMax));
		const f32 maxPitch = std::max(minPitch, std::max(asset.pitchMin, asset.pitchMax));

		std::uniform_real_distribution<f32> volDist(minVol, maxVol);
		std::uniform_real_distribution<f32> pitchDist(minPitch, maxPitch);

		result.valid = true;
		result.variationIndex = chosenIndex;
		result.clipPath = asset.variations[static_cast<size_t>(chosenIndex)].clipPath;
		result.volume = (minVol == maxVol) ? minVol : volDist(rng);
		result.pitch = (minPitch == maxPitch) ? minPitch : pitchDist(rng);
		result.bus = asset.bus;
		result.spatial3D = asset.spatial3D;

		state.lastVariationIndex = chosenIndex;
		state.lastPlayTime = currentTimeSeconds;
		++state.playCount;
		return result;
	}

	bool AudioEventAsset::SaveToFile(const std::filesystem::path& path) const
	{
		archive::JsonArchive writer;
		if (!AudioEventDetail::WriteAsset(writer, *this)) return false;
		return static_cast<bool>(writer.SaveToFile(path));
	}

	bool AudioEventAsset::LoadFromFile(const std::filesystem::path& path)
	{
		archive::JsonArchive reader;
		if (!reader.LoadFromFile(path)) return false;
		return static_cast<bool>(AudioEventDetail::ReadAsset(reader, *this));
	}

	bool AudioEventAsset::SaveToJson(std::string& outJson) const
	{
		archive::JsonArchive writer;
		if (!AudioEventDetail::WriteAsset(writer, *this)) return false;
		return static_cast<bool>(writer.ToJson(outJson));
	}

	bool AudioEventAsset::LoadFromJson(std::string_view json)
	{
		archive::JsonArchive reader;
		if (!reader.Parse(json)) return false;
		return static_cast<bool>(AudioEventDetail::ReadAsset(reader, *this));
	}
}
