#pragma once

#include "ComponentAnnotations.h"
#include "ResourceHandle.h"
#include "AudioClip.h"
#include "AudioMixer.h"

namespace FMOD
{
	class Channel;
}

namespace Engine
{
	class AudioSystem;

	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_AUDIO_SOURCE"), CATEGORY("CATEGORY_AUDIO"))
	struct ENGINE_API AudioSourceComponent
	{
	public:
		AudioSourceComponent() = default;
		~AudioSourceComponent();

		AudioSourceComponent(const AudioSourceComponent& other);
		AudioSourceComponent& operator=(const AudioSourceComponent& other);

		AudioSourceComponent(AudioSourceComponent&& other) noexcept;
		AudioSourceComponent& operator=(AudioSourceComponent&& other) noexcept;

		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_AUDIO_CLIP"), CATEGORY("CATEGORY_AUDIO_PLAYBACK"))
		ResourceHandle<AudioClip> clip;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AUDIO_BUS"), CATEGORY("CATEGORY_AUDIO_PLAYBACK"),
			META("HiddenEntries", "Count"))
		EAudioBus bus = EAudioBus::SFX;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_VOLUME"), CATEGORY("CATEGORY_AUDIO_PLAYBACK"))
		f32 volume = 1.f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_PITCH"), CATEGORY("CATEGORY_AUDIO_PLAYBACK"))
		f32 pitch = 1.f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_LOOP"), CATEGORY("CATEGORY_AUDIO_PLAYBACK"))
		bool loop = false;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_PLAY_ON_AWAKE"), CATEGORY("CATEGORY_AUDIO_PLAYBACK"))
		bool playOnAwake = true;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_IS_3D"), CATEGORY("CATEGORY_AUDIO_SPATIAL"))
		bool is3D = true;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MIN_DISTANCE"), EDITCONDITION(is3D), CATEGORY("CATEGORY_AUDIO_SPATIAL"))
		f32 minDistance = 1.f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MAX_DISTANCE"), EDITCONDITION(is3D), CATEGORY("CATEGORY_AUDIO_SPATIAL"))
		f32 maxDistance = 20.f;

	public:
		void Play() { m_PlayRequested = true; m_StopRequested = false; }
		void Stop() { m_StopRequested = true; m_PlayRequested = false; }
		void Pause() { m_PauseRequested = true; }
		void Resume() { m_ResumeRequested = true; }
		void StopImmediate();
		bool IsPlaying() const { return m_IsPlaying; }

	private:
		friend class AudioSystem;
		FMOD::Channel* m_Channel = { nullptr };
		bool m_IsPlaying = false;
		bool m_PlayRequested = false;
		bool m_StopRequested = false;
		bool m_PauseRequested = false;
		bool m_ResumeRequested = false;
		bool m_AwakeTriggered = false;
	};
}
