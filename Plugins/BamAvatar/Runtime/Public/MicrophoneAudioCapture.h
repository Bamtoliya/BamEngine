#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace FMOD
{
	class Sound;
}

namespace Engine::Avatar
{
	struct ENGINE_API MicDeviceInfo
	{
		int32 deviceId = 0;
		std::string name;
		uint32 sampleRate = 48000u;
		uint32 channels = 1u;
		bool connected = false;
		bool isDefault = false;
	};

	// 이미 링크된 FMOD Core Recording API(FMOD::System::recordStart + 루프 PCMFLOAT 버퍼)를 사용해
	// 외부 SDK 추가 없이 논블로킹으로 마이크 오디오 샘플을 폴링한다.
	class ENGINE_API MicrophoneAudioCapture
	{
	public:
		MicrophoneAudioCapture() = default;
		~MicrophoneAudioCapture() { Stop(); }

		MicrophoneAudioCapture(const MicrophoneAudioCapture&) = delete;
		MicrophoneAudioCapture& operator=(const MicrophoneAudioCapture&) = delete;

		// 현재 시스템에 등록된 FMOD 녹음(마이크) 장치 목록을 조회한다. AudioManager 미초기화 시 빈 목록을 반환한다.
		static std::vector<MicDeviceInfo> EnumerateDevices();

		// requestedDeviceId < 0 이면 시스템 기본(Default) 연결 마이크를 자동 선택해 루프 캡처를 시작한다.
		bool Start(int32 requestedDeviceId = -1);
		void Stop();

		// 직전 폴링 이후 새로 녹음된 float32 인터리브 PCM 샘플을 논블로킹으로 읽어온다.
		// 캡처 중이 아니거나 장치가 분리된 경우 false를 반환한다(새 샘플이 아직 0프레임인 정상 대기는 true + 빈 벡터).
		bool PollSamples(std::vector<f32>& outSamples, uint32& outSampleRate, uint32& outChannels);

		[[nodiscard]] bool IsCapturing() const { return m_Capturing; }
		[[nodiscard]] int32 GetRequestedDeviceId() const { return m_RequestedDeviceId; }
		[[nodiscard]] int32 GetActiveDeviceId() const { return m_ActiveDeviceId; }
		[[nodiscard]] const std::string& GetActiveDeviceName() const { return m_ActiveDeviceName; }
		[[nodiscard]] uint32 GetSampleRate() const { return m_SampleRate; }
		[[nodiscard]] uint32 GetChannels() const { return m_Channels; }

	private:
		FMOD::Sound* m_RecordSound = nullptr;
		int32 m_RequestedDeviceId = -1;
		int32 m_ActiveDeviceId = -1;
		std::string m_ActiveDeviceName;
		uint32 m_SampleRate = 48000u;
		uint32 m_Channels = 1u;
		uint32 m_BufferFrames = 0u;
		uint32 m_LastReadFrame = 0u;
		bool m_Capturing = false;
	};
}
