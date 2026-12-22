#include "MicrophoneAudioCapture.h"
#include "AudioManager.h"
#include "Logger.h"

#include <fmod.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Engine::Avatar
{
	namespace
	{
		FMOD::System* TryGetLiveFmodSystem()
		{
			if (!AudioManager::IsCreated()) return nullptr;
			return AudioManager::Get().GetFMODSystem();
		}
	}

	std::vector<MicDeviceInfo> MicrophoneAudioCapture::EnumerateDevices()
	{
		std::vector<MicDeviceInfo> devices;
		FMOD::System* sys = TryGetLiveFmodSystem();
		if (!sys) return devices;

		int numDrivers = 0;
		int numConnected = 0;
		if (sys->getRecordNumDrivers(&numDrivers, &numConnected) != FMOD_OK || numDrivers <= 0)
			return devices;

		devices.reserve(static_cast<std::size_t>(numDrivers));
		for (int id = 0; id < numDrivers; ++id)
		{
			char nameBuf[256] = {};
			FMOD_GUID guid{};
			int systemRate = 48000;
			FMOD_SPEAKERMODE speakerMode = FMOD_SPEAKERMODE_DEFAULT;
			int speakerChannels = 1;
			FMOD_DRIVER_STATE state = 0u;
			if (sys->getRecordDriverInfo(id, nameBuf, sizeof(nameBuf), &guid, &systemRate, &speakerMode, &speakerChannels, &state) != FMOD_OK)
				continue;

			MicDeviceInfo info{};
			info.deviceId = id;
			info.name = (nameBuf[0] != '\0') ? std::string(nameBuf) : ("Microphone #" + std::to_string(id));
			info.sampleRate = static_cast<uint32>(std::clamp(systemRate, 8000, 96000));
			info.channels = static_cast<uint32>(std::clamp(speakerChannels, 1, 2));
			info.connected = (state & FMOD_DRIVER_STATE_CONNECTED) != 0u;
			info.isDefault = (state & FMOD_DRIVER_STATE_DEFAULT) != 0u;
			devices.push_back(std::move(info));
		}
		return devices;
	}

	bool MicrophoneAudioCapture::Start(int32 requestedDeviceId)
	{
		Stop();
		m_RequestedDeviceId = requestedDeviceId;

		FMOD::System* sys = TryGetLiveFmodSystem();
		if (!sys) return false;

		const auto devices = EnumerateDevices();
		if (devices.empty()) return false;

		const MicDeviceInfo* chosen = nullptr;
		if (requestedDeviceId >= 0)
		{
			for (const auto& d : devices)
			{
				if (d.deviceId == requestedDeviceId && d.connected)
				{
					chosen = &d;
					break;
				}
			}
		}
		else
		{
			for (const auto& d : devices)
			{
				if (d.connected && d.isDefault)
				{
					chosen = &d;
					break;
				}
			}
			if (!chosen)
			{
				for (const auto& d : devices)
				{
					if (d.connected)
					{
						chosen = &d;
						break;
					}
				}
			}
		}

		if (!chosen) return false;

		m_SampleRate = std::clamp(chosen->sampleRate, 8000u, 96000u);
		m_Channels = std::clamp(chosen->channels, 1u, 2u);
		m_BufferFrames = m_SampleRate; // 1초 분량 순환 링버퍼

		FMOD_CREATESOUNDEXINFO exInfo{};
		exInfo.cbsize = sizeof(FMOD_CREATESOUNDEXINFO);
		exInfo.numchannels = static_cast<int>(m_Channels);
		exInfo.defaultfrequency = static_cast<int>(m_SampleRate);
		exInfo.format = FMOD_SOUND_FORMAT_PCMFLOAT;
		exInfo.length = m_BufferFrames * m_Channels * static_cast<uint32>(sizeof(f32));

		FMOD::Sound* sound = nullptr;
		const FMOD_MODE mode = FMOD_2D | FMOD_LOOP_NORMAL | FMOD_OPENUSER;
		if (sys->createSound(nullptr, mode, &exInfo, &sound) != FMOD_OK || !sound)
			return false;

		if (sys->recordStart(chosen->deviceId, sound, true) != FMOD_OK)
		{
			sound->release();
			return false;
		}

		unsigned int startPos = 0u;
		(void)sys->getRecordPosition(chosen->deviceId, &startPos);

		m_RecordSound = sound;
		m_ActiveDeviceId = chosen->deviceId;
		m_ActiveDeviceName = chosen->name;
		m_LastReadFrame = (m_BufferFrames > 0u) ? (startPos % m_BufferFrames) : 0u;
		m_Capturing = true;
		BAM_LOG(Info, "Engine", "AvatarMic", "Started microphone capture on [{}] '{}' ({} Hz, {} ch)", m_ActiveDeviceId, m_ActiveDeviceName, m_SampleRate, m_Channels);
		return true;
	}

	void MicrophoneAudioCapture::Stop()
	{
		FMOD::System* sys = TryGetLiveFmodSystem();
		if (m_Capturing && sys && m_ActiveDeviceId >= 0)
			(void)sys->recordStop(m_ActiveDeviceId);

		if (m_RecordSound)
		{
			if (sys)
				(void)m_RecordSound->release();
			m_RecordSound = nullptr;
		}

		m_Capturing = false;
		m_ActiveDeviceId = -1;
		m_ActiveDeviceName.clear();
		m_BufferFrames = 0u;
		m_LastReadFrame = 0u;
	}

	bool MicrophoneAudioCapture::PollSamples(std::vector<f32>& outSamples, uint32& outSampleRate, uint32& outChannels)
	{
		outSamples.clear();
		outSampleRate = m_SampleRate;
		outChannels = m_Channels;

		if (!m_Capturing || !m_RecordSound || m_ActiveDeviceId < 0 || m_BufferFrames == 0u)
			return false;

		FMOD::System* sys = TryGetLiveFmodSystem();
		if (!sys)
		{
			m_RecordSound = nullptr;
			m_Capturing = false;
			return false;
		}

		bool recording = false;
		if (sys->isRecording(m_ActiveDeviceId, &recording) != FMOD_OK || !recording)
		{
			Stop();
			return false;
		}

		unsigned int writePosRaw = 0u;
		if (sys->getRecordPosition(m_ActiveDeviceId, &writePosRaw) != FMOD_OK)
			return false;

		const uint32 writeFrame = writePosRaw % m_BufferFrames;
		if (writeFrame == m_LastReadFrame)
			return true;

		uint32 availFrames = (writeFrame >= m_LastReadFrame)
			? (writeFrame - m_LastReadFrame)
			: (m_BufferFrames - m_LastReadFrame + writeFrame);

		// 에디터 창 이동·일시 정지 등으로 0.25초 이상 누적되면 최신 2048프레임만 읽어 립싱크 지연을 방지한다.
		const uint32 maxStallFrames = std::max(m_BufferFrames / 4u, 2048u);
		if (availFrames > maxStallFrames)
		{
			const uint32 keepFrames = std::min(2048u, m_BufferFrames - 1u);
			m_LastReadFrame = (writeFrame + m_BufferFrames - keepFrames) % m_BufferFrames;
			availFrames = keepFrames;
		}

		const uint32 bytesPerFrame = m_Channels * static_cast<uint32>(sizeof(f32));
		const unsigned int byteOffset = m_LastReadFrame * bytesPerFrame;
		const unsigned int byteLength = availFrames * bytesPerFrame;

		void* ptr1 = nullptr;
		void* ptr2 = nullptr;
		unsigned int len1 = 0u;
		unsigned int len2 = 0u;
		if (m_RecordSound->lock(byteOffset, byteLength, &ptr1, &ptr2, &len1, &len2) != FMOD_OK)
			return false;

		const std::size_t count1 = len1 / sizeof(f32);
		const std::size_t count2 = len2 / sizeof(f32);
		outSamples.resize(count1 + count2, 0.0f);
		if (ptr1 && count1 > 0u)
			std::memcpy(outSamples.data(), ptr1, count1 * sizeof(f32));
		if (ptr2 && count2 > 0u)
			std::memcpy(outSamples.data() + count1, ptr2, count2 * sizeof(f32));

		(void)m_RecordSound->unlock(ptr1, ptr2, len1, len2);
		m_LastReadFrame = writeFrame;

		for (f32& s : outSamples)
		{
			if (!std::isfinite(s)) s = 0.0f;
		}
		return true;
	}
}
