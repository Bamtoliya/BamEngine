#pragma once

#include "AvatarTrackingTypes.h"
#include "Engine_API.h"
#include "Types.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>

namespace Engine::Network
{
	class SocketTransport;
}

namespace Engine::Avatar
{
	struct ENGINE_API VmcReceiverConfig
	{
		std::string bindIp = "127.0.0.1";
		uint16 port = 39539u; // VMC Protocol 기본 수신 포트
		uint32 maxPacketsPerPoll = 64u;
		bool requireBlendApplyCommit = true; // /VMC/Ext/Blend/Apply 수신 시 표정 배치 커밋
	};

	// VMC Protocol (OSC over UDP) 1차 추적 수신기.
	// SocketTransport(UDP)만 공유하며 게임 멀티플레이 세션 계층과 독립적으로 동작한다.
	class ENGINE_API VmcTrackingReceiver
	{
	public:
		VmcTrackingReceiver();
		~VmcTrackingReceiver();

		VmcTrackingReceiver(const VmcTrackingReceiver&) = delete;
		VmcTrackingReceiver& operator=(const VmcTrackingReceiver&) = delete;

		bool Start(const VmcReceiverConfig& config = {});
		void Stop();

		[[nodiscard]] bool IsRunning() const { return m_Running; }
		[[nodiscard]] uint16 GetBoundPort() const { return m_BoundPort; }

		// 논블로킹 UDP 수신 큐에서 최대 maxPacketsPerPoll개를 읽어 최신 추적 프레임을 갱신한다.
		// 새 프레임이 준비되면 true를 반환하고 outFrame에 복사한다.
		bool Poll(f64 nowSeconds, AvatarTrackingFrame& outFrame);

		// 소켓 없이 OSC 바이너리 데이터그램을 직접 처리 (단위 테스트·외부 IPC 재사용 공용).
		bool ProcessDatagram(std::span<const uint8> datagram, f64 nowSeconds);

		[[nodiscard]] const AvatarTrackingFrame& GetLatestFrame() const { return m_LatestFrame; }
		[[nodiscard]] uint64 GetPacketsReceived() const { return m_PacketsReceived; }
		[[nodiscard]] uint64 GetMalformedPackets() const { return m_MalformedPackets; }

	private:
		VmcReceiverConfig m_Config{};
		std::unique_ptr<Network::SocketTransport> m_Socket;
		bool m_Running = false;
		uint16 m_BoundPort = 0u;
		bool m_FrameDirty = false;
		uint64 m_PacketsReceived = 0u;
		uint64 m_MalformedPackets = 0u;
		uint64 m_Sequence = 0u;

		std::unordered_map<std::string, f32> m_PendingBlends;
		AvatarTrackingFrame m_LatestFrame{};
	};
}
