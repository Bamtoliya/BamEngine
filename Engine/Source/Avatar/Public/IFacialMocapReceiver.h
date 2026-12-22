#pragma once

#include "AvatarTrackingTypes.h"
#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace Engine::Network
{
	class SocketTransport;
}

namespace Engine::Avatar
{
	struct ENGINE_API IFacialMocapConfig
	{
		std::string bindIp = "0.0.0.0";
		uint16 port = 49983u; // iFacialMocap 표준 UDP 수신 포트
		uint32 maxPacketsPerPoll = 64u;
		bool normalizeArkitSideSuffix = true; // eyeBlink_L -> eyeBlinkLeft 변환
	};

	// iPhone TrueDepth / iFacialMocap (ARKit 52 BlendShapes + Head/Eye) UDP 수신기.
	// VmcTrackingReceiver와 동일한 AvatarTrackingFrame 공통 계약을 출력한다.
	class ENGINE_API IFacialMocapReceiver
	{
	public:
		IFacialMocapReceiver();
		~IFacialMocapReceiver();

		IFacialMocapReceiver(const IFacialMocapReceiver&) = delete;
		IFacialMocapReceiver& operator=(const IFacialMocapReceiver&) = delete;

		bool Start(const IFacialMocapConfig& config = {});
		void Stop();

		[[nodiscard]] bool IsRunning() const { return m_Running; }
		[[nodiscard]] uint16 GetBoundPort() const { return m_BoundPort; }

		bool Poll(f64 nowSeconds, AvatarTrackingFrame& outFrame);

		// 소켓 없이 UTF-8 텍스트 데이터그램을 직접 파싱 (단위 테스트·외부 IPC 공용).
		bool ProcessDatagram(std::string_view textPacket, f64 nowSeconds);
		bool ProcessDatagram(std::span<const uint8> datagram, f64 nowSeconds);

		// ARKit/iFacialMocap 표정 키(_L/_R 접미사)를 표준 Left/Right 이름으로 정규화한다.
		[[nodiscard]] static std::string NormalizeArkitKey(std::string_view rawKey);

		[[nodiscard]] const AvatarTrackingFrame& GetLatestFrame() const { return m_LatestFrame; }
		[[nodiscard]] uint64 GetPacketsReceived() const { return m_PacketsReceived; }
		[[nodiscard]] uint64 GetMalformedPackets() const { return m_MalformedPackets; }

	private:
		IFacialMocapConfig m_Config{};
		std::unique_ptr<Network::SocketTransport> m_Socket;
		bool m_Running = false;
		uint16 m_BoundPort = 0u;
		bool m_FrameDirty = false;
		uint64 m_PacketsReceived = 0u;
		uint64 m_MalformedPackets = 0u;
		uint64 m_Sequence = 0u;
		AvatarTrackingFrame m_LatestFrame{};
	};
}
