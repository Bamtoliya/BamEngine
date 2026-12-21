#include "VmcTrackingReceiver.h"
#include "OscPacket.h"

#if !defined(__EMSCRIPTEN__)
#include "Transport/NetworkAddress.h"
#include "Transport/SocketTransport.h"
#endif

#include <cmath>
#include <vector>

namespace Engine::Avatar
{
	VmcTrackingReceiver::VmcTrackingReceiver() = default;

	VmcTrackingReceiver::~VmcTrackingReceiver()
	{
		Stop();
	}

	bool VmcTrackingReceiver::Start(const VmcReceiverConfig& config)
	{
		Stop();
		m_Config = config;
		m_PendingBlends.clear();
		m_LatestFrame = {};
		m_LatestFrame.sourceId = "vmc:" + std::to_string(config.port);
		m_LatestFrame.coordSystem = ETrackingCoordinateSystem::LeftHandedYUp;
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
		m_LatestFrame.sourceId = "vmc:" + std::to_string(m_BoundPort);
		m_Running = true;
		return true;
#else
		return false;
#endif
	}

	void VmcTrackingReceiver::Stop()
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

	bool VmcTrackingReceiver::ProcessDatagram(std::span<const uint8> datagram, f64 nowSeconds)
	{
		std::vector<OscMessage> messages;
		uint64 bundleTimetag = 0u;
		if (!OscPacket::Decode(datagram, messages, &bundleTimetag))
		{
			++m_MalformedPackets;
			return false;
		}

		bool updated = false;
		for (const auto& msg : messages)
		{
			if (msg.address == "/VMC/Ext/Blend/Val")
			{
				std::string name;
				f32 value = 0.0f;
				if (msg.TryGetString(0, name) && msg.TryGetFloat(1, value) && std::isfinite(value))
				{
					if (m_Config.requireBlendApplyCommit)
					{
						m_PendingBlends[name] = value;
					}
					else
					{
						m_LatestFrame.blendshapes[name] = value;
						updated = true;
					}
				}
			}
			else if (msg.address == "/VMC/Ext/Blend/Apply")
			{
				for (const auto& [name, val] : m_PendingBlends)
					m_LatestFrame.blendshapes[name] = val;
				m_PendingBlends.clear();
				updated = true;
			}
			else if (msg.address == "/VMC/Ext/Bone/Pos" || msg.address == "/VMC/Ext/Root/Pos")
			{
				std::string name;
				f32 px = 0.f, py = 0.f, pz = 0.f;
				f32 qx = 0.f, qy = 0.f, qz = 0.f, qw = 1.f;
				if (msg.TryGetString(0, name) &&
					msg.TryGetFloat(1, px) && msg.TryGetFloat(2, py) && msg.TryGetFloat(3, pz) &&
					msg.TryGetFloat(4, qx) && msg.TryGetFloat(5, qy) && msg.TryGetFloat(6, qz) && msg.TryGetFloat(7, qw))
				{
					TrackedBonePose pose{};
					pose.position = vec3(px, py, pz);
					pose.rotation = quat(qw, qx, qy, qz);
					pose.hasPosition = true;
					pose.hasRotation = true;
					if (msg.address == "/VMC/Ext/Root/Pos")
						m_LatestFrame.rootPose = pose;
					else
						m_LatestFrame.bonePoses[name] = pose;
					updated = true;
				}
			}
			else if (msg.address == "/VMC/Ext/OK")
			{
				int32 loaded = 0;
				if (msg.TryGetInt(0, loaded))
				{
					m_LatestFrame.confidence = (loaded != 0) ? 1.0f : 0.0f;
					updated = true;
				}
			}
		}

		++m_PacketsReceived;
		if (updated)
		{
			m_LatestFrame.valid = true;
			m_LatestFrame.sequence = ++m_Sequence;
			m_LatestFrame.timestampMicros = static_cast<uint64>(nowSeconds > 0.0 ? nowSeconds * 1.0e6 : 0.0);
			m_FrameDirty = true;
		}
		return updated;
	}

	bool VmcTrackingReceiver::Poll(f64 nowSeconds, AvatarTrackingFrame& outFrame)
	{
#if !defined(__EMSCRIPTEN__)
		if (!m_Running || !m_Socket)
			return false;

		uint8 buffer[4096];
		const uint32 maxPackets = m_Config.maxPacketsPerPoll > 0u ? m_Config.maxPacketsPerPoll : 64u;
		for (uint32 i = 0; i < maxPackets; ++i)
		{
			Network::NetworkAddress sender;
			std::size_t bytesReceived = 0u;
			const Network::ENetworkResult res = m_Socket->ReceiveFrom(buffer, sizeof(buffer), sender, bytesReceived);
			if (res != Network::ENetworkResult::Success || bytesReceived == 0u)
				break;
			(void)ProcessDatagram(std::span<const uint8>(buffer, bytesReceived), nowSeconds);
		}
#else
		(void)nowSeconds;
#endif
		if (!m_FrameDirty)
			return false;

		outFrame = m_LatestFrame;
		m_FrameDirty = false;
		return true;
	}
}
