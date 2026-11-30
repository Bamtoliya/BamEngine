#pragma once

#include "Engine_API.h"
#include "Types.h"
#include <cstddef>

namespace Engine
{
	struct ENGINE_API SoundConcurrencyConfig
	{
		uint32 MaxConcurrentVoices = 0; // 0이면 무제한
		f32 MinRetriggerInterval = 0.f; // 초 단위, 0 이하이면 쿨다운 없음
	};

	// FMOD 없이 검사할 수 있는 순수 판정: true면 이번 재생을 건너뛴다(오류 아님).
	inline bool ShouldSkipSoundPlay(const SoundConcurrencyConfig& config, f32 now, f32 lastPlayTime, size_t activeVoices)
	{
		if (config.MinRetriggerInterval > 0.f && (now - lastPlayTime) < config.MinRetriggerInterval) return true;
		if (config.MaxConcurrentVoices > 0 && activeVoices >= config.MaxConcurrentVoices) return true;
		return false;
	}
}
