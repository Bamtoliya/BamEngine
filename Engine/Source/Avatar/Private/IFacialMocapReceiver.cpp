#include "IFacialMocapReceiver.h"

#if !defined(__EMSCRIPTEN__)
#include "Transport/NetworkAddress.h"
#include "Transport/SocketTransport.h"
#endif

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>

namespace Engine::Avatar
{
	namespace
	{
		bool ParseFloatToken(std::string_view sv, f32& outVal)
		{
			while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
				sv.remove_prefix(1u);
			while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
				sv.remove_suffix(1u);
			if (sv.empty())
				return false;

			std::string buf(sv);
			char* endPtr = nullptr;
			const float parsed = std::strtof(buf.c_str(), &endPtr);
			if (endPtr == buf.c_str() || !std::isfinite(parsed))
				return false;
			outVal = parsed;
			return true;
		}

		bool ParseEulerDegTriplet(std::string_view csv, vec3& outDeg, vec3* outOptionalPos = nullptr)
		{
			std::array<f32, 6> vals{};
			std::size_t count = 0u;
			std::size_t pos = 0u;
			while (pos <= csv.size() && count < vals.size())
			{
				const std::size_t comma = csv.find(',', pos);
				const std::string_view token = (comma == std::string_view::npos) ? csv.substr(pos) : csv.substr(pos, comma - pos);
				f32 v = 0.0f;
				if (!ParseFloatToken(token, v))
					return false;
				vals[count++] = v;
				if (comma == std::string_view::npos)
					break;
				pos = comma + 1u;
			}

			if (count < 3u)
				return false;
			outDeg = vec3(vals[0], vals[1], vals[2]);
			if (outOptionalPos && count >= 6u)
				*outOptionalPos = vec3(vals[3], vals[4], vals[5]);
			return true;
		}

		quat EulerDegreesToQuat(const vec3& deg)
		{
			const vec3 rad = glm::radians(deg);
			return glm::normalize(quat(rad));
		}
	}

	IFacialMocapReceiver::IFacialMocapReceiver() = default;

	IFacialMocapReceiver::~IFacialMocapReceiver()
	{
		Stop();
	}

	std::string IFacialMocapReceiver::NormalizeArkitKey(std::string_view rawKey)
	{
		if (rawKey.size() > 2u && rawKey.ends_with("_L"))
			return std::string(rawKey.substr(0u, rawKey.size() - 2u)) + "Left";
		if (rawKey.size() > 2u && rawKey.ends_with("_R"))
			return std::string(rawKey.substr(0u, rawKey.size() - 2u)) + "Right";
		return std::string(rawKey);
	}

	bool IFacialMocapReceiver::Start(const IFacialMocapConfig& config)
	{
		Stop();
		m_Config = config;
		m_LatestFrame = {};
		m_LatestFrame.sourceId = "ifacialmocap:" + std::to_string(config.port);
		m_LatestFrame.coordSystem = ETrackingCoordinateSystem::RightHandedYUp;
		m_FrameDirty = false;
		m_PacketsReceived = 0u;
		m_MalformedPackets = 0u;
		m_Sequence = 0u;

#if !defined(__EMSCRIPTEN__)
		m_Socket = std::make_unique<Network::SocketTransport>(Network::ENetworkProtocol::UDP);
		if (!m_Socket->Initialize())
		{
			m_Socket.reset();
			return false;
		}
		m_Socket->SetReuseAddress(true);
		const Network::NetworkAddress addr = config.bindIp.empty()
			? Network::NetworkAddress::Any(config.port)
			: Network::NetworkAddress(config.bindIp, config.port);
		if (!addr.IsValid() || m_Socket->Bind(addr) != Network::ENetworkResult::Success)
		{
			m_Socket->Shutdown();
			m_Socket.reset();
			return false;
		}
		if (!m_Socket->SetNonBlocking(true))
		{
			m_Socket->Close();
			m_Socket->Shutdown();
			m_Socket.reset();
			return false;
		}
		m_BoundPort = m_Socket->GetLocalAddress().GetPort();
		m_LatestFrame.sourceId = "ifacialmocap:" + std::to_string(m_BoundPort);
		m_Running = true;
		return true;
#else
		return false;
#endif
	}

	void IFacialMocapReceiver::Stop()
	{
		m_Running = false;
		m_BoundPort = 0u;
#if !defined(__EMSCRIPTEN__)
		if (m_Socket)
		{
			m_Socket->Close();
			m_Socket->Shutdown();
			m_Socket.reset();
		}
#endif
	}

	bool IFacialMocapReceiver::ProcessDatagram(std::span<const uint8> datagram, f64 nowSeconds)
	{
		if (datagram.empty())
		{
			++m_MalformedPackets;
			return false;
		}
		const std::string_view text(reinterpret_cast<const char*>(datagram.data()), datagram.size());
		return ProcessDatagram(text, nowSeconds);
	}

	bool IFacialMocapReceiver::ProcessDatagram(std::string_view textPacket, f64 nowSeconds)
	{
		if (textPacket.empty())
		{
			++m_MalformedPackets;
			return false;
		}

		bool updatedAny = false;
		std::size_t pos = 0u;
		while (pos < textPacket.size())
		{
			const std::size_t sep = textPacket.find('|', pos);
			std::string_view segment = (sep == std::string_view::npos)
				? textPacket.substr(pos)
				: textPacket.substr(pos, sep - pos);
			pos = (sep == std::string_view::npos) ? textPacket.size() : (sep + 1u);

			if (segment.empty())
				continue;

			// 선행 '=' 구분자 제거 (예: "=head#rx,ry,rz,px,py,pz")
			if (segment.front() == '=')
				segment.remove_prefix(1u);

			if (const std::size_t hashPos = segment.find('#'); hashPos != std::string_view::npos)
			{
				const std::string_view key = segment.substr(0u, hashPos);
				const std::string_view payload = segment.substr(hashPos + 1u);
				if (key == "head")
				{
					vec3 deg(0.0f);
					vec3 headPos(0.0f);
					if (ParseEulerDegTriplet(payload, deg, &headPos))
					{
						TrackedBonePose pose{};
						pose.rotation = EulerDegreesToQuat(deg);
						pose.hasRotation = true;
						pose.position = headPos;
						pose.hasPosition = true;
						m_LatestFrame.bonePoses["Head"] = pose;
						updatedAny = true;
					}
				}
				else if (key == "leftEye" || key == "rightEye")
				{
					vec3 deg(0.0f);
					if (ParseEulerDegTriplet(payload, deg))
					{
						TrackedBonePose pose{};
						pose.rotation = EulerDegreesToQuat(deg);
						pose.hasRotation = true;
						m_LatestFrame.bonePoses[(key == "leftEye") ? "LeftEye" : "RightEye"] = pose;
						updatedAny = true;
					}
				}
				continue;
			}

			// 표정 토큰: "<blendshapeKey>-<0..100>" (마지막 '-' 기준으로 키/값 분리)
			const std::size_t dashPos = segment.rfind('-');
			if (dashPos != std::string_view::npos && dashPos > 0u && dashPos + 1u < segment.size())
			{
				const std::string_view rawKey = segment.substr(0u, dashPos);
				const std::string_view valSv = segment.substr(dashPos + 1u);
				f32 rawScore = 0.0f;
				if (ParseFloatToken(valSv, rawScore))
				{
					const f32 normalized = std::clamp(rawScore / 100.0f, 0.0f, 1.0f);
					const std::string finalKey = m_Config.normalizeArkitSideSuffix
						? NormalizeArkitKey(rawKey)
						: std::string(rawKey);
					m_LatestFrame.blendshapes[finalKey] = normalized;
					updatedAny = true;
				}
			}
		}

		if (!updatedAny)
		{
			++m_MalformedPackets;
			return false;
		}

		++m_PacketsReceived;
		++m_Sequence;
		m_LatestFrame.valid = true;
		m_LatestFrame.confidence = 1.0f;
		m_LatestFrame.sequence = m_Sequence;
		m_LatestFrame.timestampMicros = static_cast<uint64>(std::max(0.0, nowSeconds) * 1000000.0);
		m_FrameDirty = true;
		return true;
	}

	bool IFacialMocapReceiver::Poll(f64 nowSeconds, AvatarTrackingFrame& outFrame)
	{
#if !defined(__EMSCRIPTEN__)
		if (!m_Running || !m_Socket)
			return false;

		std::array<uint8, 4096> buffer{};
		for (uint32 i = 0u; i < m_Config.maxPacketsPerPoll; ++i)
		{
			std::size_t bytesReceived = 0u;
			Network::NetworkAddress sender;
			const Network::ENetworkResult res = m_Socket->ReceiveFrom(buffer.data(), buffer.size(), bytesReceived, sender);
			if (res != Network::ENetworkResult::Success || bytesReceived == 0u)
				break;
			(void)ProcessDatagram(std::span<const uint8>(buffer.data(), bytesReceived), nowSeconds);
		}
#else
		(void)nowSeconds;
#endif

		if (!m_FrameDirty)
			return false;

		m_FrameDirty = false;
		outFrame = m_LatestFrame;
		return true;
	}
}
