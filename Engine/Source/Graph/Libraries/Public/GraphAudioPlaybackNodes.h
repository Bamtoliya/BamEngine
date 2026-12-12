#pragma once

#include "GraphAnnotations.h"
#include "AudioManager.h"
#include "AudioClip.h"
#include "ResourceManager.h"
#include "ResourceHandle.h"
#include <algorithm>
#include <string>

namespace Engine::GraphGameplay
{
	// ── 오디오 노드 (Audio) ──
	FUNCTION(GRAPH_CALLABLE("Audio.PlayOneShot"), DISPLAY_NAME("NODE_AUDIO_PLAY_ONE_SHOT"), CATEGORY("CATEGORY_AUDIO"),
		META("Graph.PinAsset.clipPath", "Audio"),
		GRAPH_PIN_DEFAULT("clipPath", ""), GRAPH_PIN_DEFAULT("volume", 1.0f), GRAPH_PIN_NAME("clipPath", "PIN_CLIP_PATH"),
		GRAPH_PIN_NAME("volume", "PIN_VOLUME"))
		inline bool PlayOneShotAudio(std::string clipPath, float volume)
	{
		if (clipPath.empty() || !AudioManager::IsCreated() || !ResourceManager::IsCreated()) return false;

		const ResourceHandle<AudioClip> clipHandle(ResourceManager::Get().LoadFile(clipPath));
		auto* clip = clipHandle.Get();
		if (!clip) return false;

		auto* sound = clip->GetFMODSound();
		if (!sound) return false;

		return AudioManager::Get().PlayOneShot(sound, std::clamp(volume, 0.0f, 1.0f)) == EResult::Success;
	}

	FUNCTION(GRAPH_CALLABLE("Audio.StopAll"), DISPLAY_NAME("NODE_AUDIO_STOP_ALL"), CATEGORY("CATEGORY_AUDIO"))
		inline void StopAllAudio()
	{
		if (!AudioManager::IsCreated()) return;
		AudioManager::Get().StopAllSounds();
	}

	FUNCTION(GRAPH_CALLABLE("Audio.SetMasterVolume"), DISPLAY_NAME("NODE_AUDIO_SET_MASTER_VOLUME"),
		CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("volume", 1.0f), GRAPH_PIN_NAME("volume", "PIN_VOLUME"))
		inline void SetMasterVolume(float volume)
	{
		if (!AudioManager::IsCreated()) return;
		AudioManager::Get().SetMasterVolume(std::clamp(volume, 0.0f, 1.0f));
	}
}
