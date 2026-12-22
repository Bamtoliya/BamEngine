#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Engine::Avatar
{
	using OscArgValue = std::variant<int32, f32, std::string, bool>;

	struct ENGINE_API OscMessage
	{
		std::string address;
		std::vector<OscArgValue> args;

		[[nodiscard]] bool TryGetString(std::size_t idx, std::string& out) const;
		[[nodiscard]] bool TryGetFloat(std::size_t idx, f32& out) const;
		[[nodiscard]] bool TryGetInt(std::size_t idx, int32& out) const;
	};

	// OSC 1.0 패킷(단일 메시지 및 재귀 #bundle) 디코더/인코더.
	// VMC Protocol(UDP OSC) 전용으로 게임 멀티플레이 세션 계층과 분리된다.
	class ENGINE_API OscPacket
	{
	public:
		// 잘못되거나 잘린 패킷은 크래시 없이 false를 반환한다.
		[[nodiscard]] static bool Decode(std::span<const uint8> datagram, std::vector<OscMessage>& outMessages, uint64* outBundleTimetag = nullptr);

		// 테스트 및 외부 송신기 연동용 OSC 1.0 메시지/번들 인코더.
		static void EncodeMessage(const OscMessage& message, std::vector<uint8>& outBytes);
		static void EncodeBundle(const std::vector<OscMessage>& messages, uint64 timetag, std::vector<uint8>& outBytes);
	};
}
