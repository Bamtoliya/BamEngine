#pragma once

#include "GraphAnnotations.h"
#include "GraphGameplayApi.h"
#include <cstdint>
#include <string>

namespace Engine::GraphGameplay
{
	// ── 오디오 믹서 노드 (Audio) ──
	FUNCTION(GRAPH_CALLABLE("Audio.SetBusVolume"), DISPLAY_NAME("NODE_AUDIO_SET_BUS_VOLUME"), CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("busName", "Master"), GRAPH_PIN_DEFAULT("volume", 1.0f), GRAPH_PIN_NAME("busName", "PIN_BUS_NAME"),
		GRAPH_PIN_NAME("volume", "PIN_VOLUME"))
	inline void SetBusVolume(std::string busName, float volume)
	{
		GraphGameplayLibrary::SetBusVolume(busName, volume);
	}

	FUNCTION(GRAPH_PURE("Audio.GetBusVolume"), DISPLAY_NAME("NODE_AUDIO_GET_BUS_VOLUME"), CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("busName", "Master"), GRAPH_PIN_NAME("busName", "PIN_BUS_NAME"))
	inline float GetBusVolume(std::string busName)
	{
		return GraphGameplayLibrary::GetBusVolume(busName);
	}

	FUNCTION(GRAPH_CALLABLE("Audio.SetBusMuted"), DISPLAY_NAME("NODE_AUDIO_SET_BUS_MUTED"), CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("busName", "Master"), GRAPH_PIN_DEFAULT("muted", false), GRAPH_PIN_NAME("busName", "PIN_BUS_NAME"),
		GRAPH_PIN_NAME("muted", "PIN_MUTED"))
	inline void SetBusMuted(std::string busName, bool muted)
	{
		GraphGameplayLibrary::SetBusMuted(busName, muted);
	}

	FUNCTION(GRAPH_CALLABLE("Audio.FadeBusVolume"), DISPLAY_NAME("NODE_AUDIO_FADE_BUS_VOLUME"), CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("busName", "Master"), GRAPH_PIN_DEFAULT("targetVolume", 1.0f), GRAPH_PIN_DEFAULT("duration", 1.0f),
		GRAPH_PIN_NAME("busName", "PIN_BUS_NAME"), GRAPH_PIN_NAME("targetVolume", "PIN_TARGET_VOLUME"),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"))
	inline void FadeBusVolume(std::string busName, float targetVolume, float duration)
	{
		GraphGameplayLibrary::FadeBusVolume(busName, targetVolume, duration);
	}

	// ── BGM 크로스페이드 / 정지 노드 (Audio) ──
	FUNCTION(GRAPH_CALLABLE("Audio.CrossfadeBGM"), DISPLAY_NAME("NODE_AUDIO_CROSSFADE_BGM"), CATEGORY("CATEGORY_AUDIO"),
		META("Graph.PinAsset.audioPath", "Audio"),
		GRAPH_PIN_DEFAULT("audioPath", ""), GRAPH_PIN_DEFAULT("fadeDuration", 1.0f), GRAPH_PIN_DEFAULT("volume", 1.0f),
		GRAPH_PIN_NAME("audioPath", "PIN_AUDIO_PATH"), GRAPH_PIN_NAME("fadeDuration", "PIN_FADE_DURATION"),
		GRAPH_PIN_NAME("volume", "PIN_VOLUME"))
	inline bool CrossfadeBGMByPath(std::string audioPath, float fadeDuration, float volume)
	{
		return GraphGameplayLibrary::CrossfadeBGMByPath(audioPath, fadeDuration, volume);
	}

	FUNCTION(GRAPH_CALLABLE("Audio.StopBGM"), DISPLAY_NAME("NODE_AUDIO_STOP_BGM"), CATEGORY("CATEGORY_AUDIO"))
	inline void StopBGM()
	{
		GraphGameplayLibrary::StopBGM();
	}

	FUNCTION(GRAPH_PURE("Audio.IsBGMPlaying"), DISPLAY_NAME("NODE_AUDIO_IS_BGM_PLAYING"), CATEGORY("CATEGORY_AUDIO"))
	inline bool IsBGMPlaying()
	{
		return GraphGameplayLibrary::IsBGMPlaying();
	}

	FUNCTION(GRAPH_PURE("Audio.IsBGMCrossfading"), DISPLAY_NAME("NODE_AUDIO_IS_BGM_CROSSFADING"),
		CATEGORY("CATEGORY_AUDIO"))
	inline bool IsBGMCrossfading()
	{
		return GraphGameplayLibrary::IsBGMCrossfading();
	}

	FUNCTION(GRAPH_CALLABLE("Audio.SetSoundConcurrency"), DISPLAY_NAME("NODE_AUDIO_SET_SOUND_CONCURRENCY"), CATEGORY("CATEGORY_AUDIO"),
		META("Graph.PinAsset.audioPath", "Audio"),
		GRAPH_PIN_DEFAULT("audioPath", ""), GRAPH_PIN_DEFAULT("maxConcurrentVoices", 0), GRAPH_PIN_DEFAULT("minRetriggerInterval", 0.0f),
		GRAPH_PIN_NAME("audioPath", "PIN_AUDIO_PATH"), GRAPH_PIN_NAME("maxConcurrentVoices", "PIN_MAX_CONCURRENT_VOICES"),
		GRAPH_PIN_NAME("minRetriggerInterval", "PIN_MIN_RETRIGGER_INTERVAL"))
	inline bool SetSoundConcurrencyByPath(std::string audioPath, std::int64_t maxConcurrentVoices, float minRetriggerInterval)
	{
		return GraphGameplayLibrary::SetSoundConcurrencyByPath(audioPath, static_cast<int32>(maxConcurrentVoices), minRetriggerInterval);
	}
}
