#include "NetworkDriver.h"
#include "SocketTransport.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace Engine::Network
{
    NetworkDriver::NetworkDriver()
    {
        RegisterInternalHandlers();
    }

    NetworkDriver::~NetworkDriver()
    {
        Stop(EDisconnectReason::Requested);
    }

    void NetworkDriver::RegisterInternalHandlers()
    {
        m_Dispatcher.RegisterHandler(EPacketId::ConnectRequest, [this](const PacketHeader& h, PacketReader& r, const NetworkAddress& s) { HandleConnectRequest(h, r, s); });
        m_Dispatcher.RegisterHandler(EPacketId::ConnectAccept, [this](const PacketHeader& h, PacketReader& r, const NetworkAddress& s) { HandleConnectAccept(h, r, s); });
        m_Dispatcher.RegisterHandler(EPacketId::ConnectAck, [this](const PacketHeader& h, PacketReader& r, const NetworkAddress& s) { HandleConnectAck(h, r, s); });
        m_Dispatcher.RegisterHandler(EPacketId::HeartbeatPing, [this](const PacketHeader& h, PacketReader& r, const NetworkAddress& s) { HandleHeartbeatPing(h, r, s); });
        m_Dispatcher.RegisterHandler(EPacketId::HeartbeatPong, [this](const PacketHeader& h, PacketReader& r, const NetworkAddress& s) { HandleHeartbeatPong(h, r, s); });
        m_Dispatcher.RegisterHandler(EPacketId::Disconnect, [this](const PacketHeader& h, PacketReader& r, const NetworkAddress& s) { HandleDisconnect(h, r, s); });
        m_Dispatcher.RegisterHandler(EPacketId::ReliableAck, [this](const PacketHeader& h, PacketReader& r, const NetworkAddress& s) { HandleReliableAck(h, r, s); });
    }

    bool NetworkDriver::StartServer(std::uint16_t port, const NetworkSessionConfig& config)
    {
        Stop();
        m_Config = config;
        m_Config.ServerPort = port;
        m_Mode = ENetworkMode::DedicatedServer;
        m_LocalClientId = ServerClientId;

        m_Transport = std::make_unique<SocketTransport>(ENetworkProtocol::UDP);
        if (!m_Transport->Initialize()) return false;

        NetworkAddress bindAddr = NetworkAddress::Any(port);
        if (m_Transport->Bind(bindAddr) != ENetworkResult::Success)
        {
            m_Transport->Shutdown();
            m_Transport.reset();
            return false;
        }

        return true;
    }

    bool NetworkDriver::ConnectToServer(const NetworkAddress& serverAddress, const NetworkSessionConfig& config)
    {
        Stop();
        m_Config = config;
        m_Mode = ENetworkMode::Client;
        m_LocalClientId = InvalidClientId;

        m_Transport = std::make_unique<SocketTransport>(ENetworkProtocol::UDP);
        if (!m_Transport->Initialize()) return false;

        m_ServerConnection = NetworkConnection(ServerClientId, serverAddress);
        m_ServerConnection.SetState(EConnectionState::Connecting);

        // ConnectRequest 패킷 전송
        PacketWriter writer(EPacketId::ConnectRequest);
        writer.Write<std::uint32_t>(m_Config.ProtocolVersion);
        writer.WriteString("BamClient");

        std::size_t totalSize = 0;
        const std::uint8_t* data = writer.FinalizePacket(totalSize);

        std::size_t sentBytes = 0;
        m_Transport->SendTo(data, totalSize, serverAddress, sentBytes);
        m_ServerConnection.OnPacketSent(m_CurrentTime, sentBytes);

        if (m_OnConnectionStateChanged) m_OnConnectionStateChanged(EConnectionState::Connecting, EDisconnectReason::None);
        return true;
    }

    void NetworkDriver::Stop(EDisconnectReason reason)
    {
        if (m_Mode == ENetworkMode::Standalone) return;

        if (IsServer())
        {
            // 모든 클라이언트에게 Disconnect 패킷 브로드캐스트
            PacketWriter writer(EPacketId::Disconnect);
            writer.Write<std::uint8_t>(static_cast<std::uint8_t>(reason));
            Broadcast(writer);

            m_Connections.clear();
            m_AddressToClient.clear();
        }
        else if (IsClient() && m_ServerConnection.GetState() == EConnectionState::Connected)
        {
            PacketWriter writer(EPacketId::Disconnect);
            writer.Write<std::uint8_t>(static_cast<std::uint8_t>(reason));
            SendToServer(writer);
            m_ServerConnection.SetState(EConnectionState::Disconnected);
        }

        if (m_Transport)
        {
            m_Transport->Close();
            m_Transport->Shutdown();
            m_Transport.reset();
        }

        ClearSimulatedQueues();
        m_PendingReliablePackets.clear();
        m_RecentReliableSeqs.clear();
        m_NextReliableSequence = 1;

        m_Mode = ENetworkMode::Standalone;
        m_LocalClientId = InvalidClientId;
        m_CurrentTime = 0.0f;
        m_HeartbeatTimer = 0.0f;
    }

    void NetworkDriver::Update(float deltaTime)
    {
        m_CurrentTime += deltaTime;

        // 지연 시뮬레이터 큐 먼저 틱
        ProcessSimulatedQueues(m_CurrentTime);

        if (m_Mode == ENetworkMode::Standalone || !m_Transport) return;

        PollIncomingPackets();
        UpdateReliableRetransmissions();
        UpdateHeartbeat(deltaTime);
        CheckTimeouts();
    }

    void NetworkDriver::PollIncomingPackets()
    {
        if (!m_Transport) return;

        std::uint8_t buffer[2048] = { 0 };
        NetworkAddress senderAddr;
        std::size_t bytesReceived = 0;

        // 논블로킹 수신 루프 (WouldBlock을 만날 때까지 모두 폴링)
        while (true)
        {
            ENetworkResult res = m_Transport->ReceiveFrom(buffer, sizeof(buffer), senderAddr, bytesReceived);
            if (res == ENetworkResult::Success && bytesReceived > 0)
            {
                if (m_SimSettings.IsActive())
                {
                    if (ShouldDropPacket())
                    {
                        continue; // 패킷 손실 시뮬레이션: 드롭
                    }

                    float delay = CalculateSimulatedDelaySeconds();
                    if (delay > 0.0f)
                    {
                        SimulatedDelayedPacket delayed;
                        delayed.buffer.assign(buffer, buffer + bytesReceived);
                        delayed.address = senderAddr;
                        delayed.deliverTime = m_CurrentTime + delay;
                        delayed.isOutgoing = false;
                        m_SimulatedIncomingQueue.push_back(std::move(delayed));
                        continue;
                    }
                }

                DeliverPacket(buffer, bytesReceived, senderAddr);
            }
            else
            {
                break; // 읽을 데이터 없음 (WouldBlock) 또는 소켓 에러
            }
        }
    }

    void NetworkDriver::DeliverPacket(const std::uint8_t* data, std::size_t size, const NetworkAddress& sender)
    {
        if (!data || size == 0) return;

        if (IsServer())
        {
            ClientId cid = FindClientIdByAddress(sender);
            if (cid != InvalidClientId)
            {
                m_Connections[cid].OnPacketReceived(m_CurrentTime, size);
            }
        }
        else if (IsClient() && sender == m_ServerConnection.GetAddress())
        {
            m_ServerConnection.OnPacketReceived(m_CurrentTime, size);
        }

        // 신뢰성 패킷(Sequence != 0) 수신 시 즉시 ACK 회신 및 중복 패킷 필터링
        if (size >= PacketHeader::HeaderSize)
        {
            PacketHeader hdr{};
            std::memcpy(&hdr, data, PacketHeader::HeaderSize);
            if (hdr.IsValid() && hdr.Sequence != 0 && hdr.PacketId != static_cast<std::uint16_t>(EPacketId::ReliableAck))
            {
                PacketWriter ackWriter(EPacketId::ReliableAck);
                ackWriter.Write<std::uint16_t>(hdr.Sequence);
                std::size_t ackSize = 0;
                const std::uint8_t* ackData = ackWriter.FinalizePacket(ackSize);
                SendRawToAddress(ackData, ackSize, sender, IsServer() ? FindClientIdByAddress(sender) : InvalidClientId);

                const std::string senderKey = sender.ToString();
                auto& recent = m_RecentReliableSeqs[senderKey];
                if (std::find(recent.begin(), recent.end(), hdr.Sequence) != recent.end())
                    return; // 이미 처리한 신뢰성 패킷 중복 수신 무시

                recent.push_back(hdr.Sequence);
                if (recent.size() > 256)
                    recent.pop_front();
            }
        }

        m_Dispatcher.DispatchPacket(data, size, sender);
    }

    void NetworkDriver::DeliverOutgoingPacket(const SimulatedDelayedPacket& packet)
    {
        if (!m_Transport || packet.buffer.empty()) return;

        std::size_t sent = 0;
        ENetworkResult res = m_Transport->SendTo(packet.buffer.data(), packet.buffer.size(), packet.address, sent);
        if (res == ENetworkResult::Success)
        {
            if (packet.targetClientId != InvalidClientId)
            {
                auto it = m_Connections.find(packet.targetClientId);
                if (it != m_Connections.end())
                {
                    it->second.OnPacketSent(m_CurrentTime, sent);
                }
            }
            else if (IsClient())
            {
                m_ServerConnection.OnPacketSent(m_CurrentTime, sent);
            }
        }
    }

    void NetworkDriver::ProcessSimulatedQueues(float currentTime)
    {
        // 1. 수신 지연 큐 처리
        if (!m_SimulatedIncomingQueue.empty())
        {
            std::vector<SimulatedDelayedPacket> remaining;
            for (auto& packet : m_SimulatedIncomingQueue)
            {
                if (currentTime >= packet.deliverTime)
                {
                    DeliverPacket(packet.buffer.data(), packet.buffer.size(), packet.address);
                }
                else
                {
                    remaining.push_back(std::move(packet));
                }
            }
            m_SimulatedIncomingQueue = std::move(remaining);
        }

        // 2. 송신 지연 큐 처리
        if (!m_SimulatedOutgoingQueue.empty())
        {
            std::vector<SimulatedDelayedPacket> remaining;
            for (auto& packet : m_SimulatedOutgoingQueue)
            {
                if (currentTime >= packet.deliverTime)
                {
                    DeliverOutgoingPacket(packet);
                }
                else
                {
                    remaining.push_back(std::move(packet));
                }
            }
            m_SimulatedOutgoingQueue = std::move(remaining);
        }
    }

    void NetworkDriver::ClearSimulatedQueues()
    {
        m_SimulatedIncomingQueue.clear();
        m_SimulatedOutgoingQueue.clear();
    }

    float NetworkDriver::RandomFloat01()
    {
        m_SimRngState = m_SimRngState * 1664525u + 1013904223u;
        return static_cast<float>(m_SimRngState >> 8) / 16777216.0f;
    }

    bool NetworkDriver::ShouldDropPacket()
    {
        if (m_SimSettings.simulatedPacketLossPercent <= 0.0f) return false;
        if (m_SimSettings.simulatedPacketLossPercent >= 100.0f) return true;
        return (RandomFloat01() * 100.0f) < m_SimSettings.simulatedPacketLossPercent;
    }

    float NetworkDriver::CalculateSimulatedDelaySeconds()
    {
        float delaySec = std::max(0.0f, m_SimSettings.simulatedLatencyMs) / 1000.0f;
        if (m_SimSettings.simulatedJitterMs > 0.0f)
        {
            float jitterSec = (RandomFloat01() * 2.0f - 1.0f) * (m_SimSettings.simulatedJitterMs / 1000.0f);
            delaySec = std::max(0.0f, delaySec + jitterSec);
        }
        return delaySec;
    }

    bool NetworkDriver::SimulateReceivePacket(const std::uint8_t* data, std::size_t size, const NetworkAddress& sender)
    {
        if (!data || size == 0) return false;

        if (m_SimSettings.IsActive())
        {
            if (ShouldDropPacket()) return false;

            float delay = CalculateSimulatedDelaySeconds();
            if (delay > 0.0f)
            {
                SimulatedDelayedPacket delayed;
                delayed.buffer.assign(data, data + size);
                delayed.address = sender;
                delayed.deliverTime = m_CurrentTime + delay;
                delayed.isOutgoing = false;
                m_SimulatedIncomingQueue.push_back(std::move(delayed));
                return true;
            }
        }

        DeliverPacket(data, size, sender);
        return true;
    }

    bool NetworkDriver::SimulateSendPacket(const std::uint8_t* data, std::size_t size, const NetworkAddress& target)
    {
        if (!data || size == 0) return false;

        if (m_SimSettings.IsActive())
        {
            if (ShouldDropPacket()) return false;

            float delay = CalculateSimulatedDelaySeconds();
            if (delay > 0.0f)
            {
                SimulatedDelayedPacket delayed;
                delayed.buffer.assign(data, data + size);
                delayed.address = target;
                delayed.deliverTime = m_CurrentTime + delay;
                delayed.isOutgoing = true;
                m_SimulatedOutgoingQueue.push_back(std::move(delayed));
                return true;
            }
        }

        if (m_Transport)
        {
            std::size_t sent = 0;
            return m_Transport->SendTo(data, size, target, sent) == ENetworkResult::Success;
        }

        return true;
    }

    void NetworkDriver::UpdateHeartbeat(float deltaTime)
    {
        m_HeartbeatTimer += deltaTime;
        if (m_HeartbeatTimer < m_Config.HeartbeatInterval) return;
        m_HeartbeatTimer = 0.0f;

        std::uint32_t timestampMs = static_cast<std::uint32_t>(m_CurrentTime * 1000.0f);

        if (IsClient())
        {
            if (m_ServerConnection.GetState() == EConnectionState::Connected)
            {
                PacketWriter ping(EPacketId::HeartbeatPing);
                ping.Write<std::uint32_t>(timestampMs);
                SendToServer(ping);
                m_ServerConnection.OnPingSent(m_CurrentTime);
            }
            else if (m_ServerConnection.GetState() == EConnectionState::Connecting)
            {
                PacketWriter req(EPacketId::ConnectRequest);
                req.Write<std::uint32_t>(m_Config.ProtocolVersion);
                req.WriteString("BamClient");
                SendToServer(req);
            }
        }
    }

    void NetworkDriver::CheckTimeouts()
    {
        if (IsServer())
        {
            std::vector<ClientId> timedOutClients;
            for (const auto& [cid, conn] : m_Connections)
            {
                if (conn.IsTimedOut(m_CurrentTime, m_Config.TimeoutThreshold))
                {
                    timedOutClients.push_back(cid);
                }
            }

            for (ClientId cid : timedOutClients)
            {
                DisconnectClientInternal(cid, EDisconnectReason::TimedOut, true);
            }
        }
        else if (IsClient() && m_ServerConnection.GetState() != EConnectionState::Disconnected)
        {
            if (m_ServerConnection.IsTimedOut(m_CurrentTime, m_Config.TimeoutThreshold))
            {
                m_ServerConnection.SetState(EConnectionState::Disconnected);
                m_RecentReliableSeqs.erase(m_ServerConnection.GetAddress().ToString());
                if (m_OnConnectionStateChanged) m_OnConnectionStateChanged(EConnectionState::Disconnected, EDisconnectReason::TimedOut);
            }
        }
    }

    std::uint16_t NetworkDriver::AllocateReliableSequence()
    {
        const std::uint16_t seq = m_NextReliableSequence++;
        if (m_NextReliableSequence == 0)
            m_NextReliableSequence = 1;
        return seq;
    }

    bool NetworkDriver::SendRawToAddress(const std::uint8_t* data, std::size_t size, const NetworkAddress& address, ClientId targetClientId)
    {
        if (!m_Transport || !data || size == 0) return false;

        if (m_SimSettings.IsActive())
        {
            if (ShouldDropPacket()) return true;

            float delay = CalculateSimulatedDelaySeconds();
            if (delay > 0.0f)
            {
                SimulatedDelayedPacket delayed;
                delayed.buffer.assign(data, data + size);
                delayed.address = address;
                delayed.deliverTime = m_CurrentTime + delay;
                delayed.targetClientId = targetClientId;
                delayed.isOutgoing = true;
                m_SimulatedOutgoingQueue.push_back(std::move(delayed));
                return true;
            }
        }

        std::size_t sent = 0;
        ENetworkResult res = m_Transport->SendTo(data, size, address, sent);
        if (res == ENetworkResult::Success)
        {
            if (targetClientId != InvalidClientId)
            {
                auto it = m_Connections.find(targetClientId);
                if (it != m_Connections.end())
                    it->second.OnPacketSent(m_CurrentTime, sent);
            }
            else if (IsClient())
            {
                m_ServerConnection.OnPacketSent(m_CurrentTime, sent);
            }
            return true;
        }
        return false;
    }

    bool NetworkDriver::SendReliableToClient(ClientId clientId, PacketWriter& writer)
    {
        if (!IsServer() || !m_Transport) return false;
        auto it = m_Connections.find(clientId);
        if (it == m_Connections.end() || it->second.GetState() != EConnectionState::Connected) return false;

        std::size_t totalSize = 0;
        const std::uint8_t* finalized = writer.FinalizePacket(totalSize);
        if (!finalized || totalSize < PacketHeader::HeaderSize) return false;

        const std::uint16_t seq = AllocateReliableSequence();
        std::vector<std::uint8_t> raw(finalized, finalized + totalSize);
        PacketHeader hdr{};
        std::memcpy(&hdr, raw.data(), PacketHeader::HeaderSize);
        hdr.Sequence = seq;
        std::memcpy(raw.data(), &hdr, PacketHeader::HeaderSize);

        const bool sent = SendRawToAddress(raw.data(), raw.size(), it->second.GetAddress(), clientId);
        m_PendingReliablePackets.push_back({ seq, clientId, it->second.GetAddress(), std::move(raw), m_CurrentTime, 0 });
        return sent;
    }

    void NetworkDriver::BroadcastReliable(PacketWriter& writer, ClientId ignoreClient)
    {
        if (!IsServer() || !m_Transport) return;
        std::size_t totalSize = 0;
        const std::uint8_t* finalized = writer.FinalizePacket(totalSize);
        if (!finalized || totalSize < PacketHeader::HeaderSize) return;

        for (auto& [cid, conn] : m_Connections)
        {
            if (cid == ignoreClient || conn.GetState() != EConnectionState::Connected) continue;
            const std::uint16_t seq = AllocateReliableSequence();
            std::vector<std::uint8_t> raw(finalized, finalized + totalSize);
            PacketHeader hdr{};
            std::memcpy(&hdr, raw.data(), PacketHeader::HeaderSize);
            hdr.Sequence = seq;
            std::memcpy(raw.data(), &hdr, PacketHeader::HeaderSize);

            SendRawToAddress(raw.data(), raw.size(), conn.GetAddress(), cid);
            m_PendingReliablePackets.push_back({ seq, cid, conn.GetAddress(), std::move(raw), m_CurrentTime, 0 });
        }
    }

    bool NetworkDriver::SendReliableToServer(PacketWriter& writer)
    {
        if (!IsClient() || !m_Transport || m_ServerConnection.GetState() != EConnectionState::Connected) return false;

        std::size_t totalSize = 0;
        const std::uint8_t* finalized = writer.FinalizePacket(totalSize);
        if (!finalized || totalSize < PacketHeader::HeaderSize) return false;

        const std::uint16_t seq = AllocateReliableSequence();
        std::vector<std::uint8_t> raw(finalized, finalized + totalSize);
        PacketHeader hdr{};
        std::memcpy(&hdr, raw.data(), PacketHeader::HeaderSize);
        hdr.Sequence = seq;
        std::memcpy(raw.data(), &hdr, PacketHeader::HeaderSize);

        const bool sent = SendRawToAddress(raw.data(), raw.size(), m_ServerConnection.GetAddress(), InvalidClientId);
        m_PendingReliablePackets.push_back({ seq, ServerClientId, m_ServerConnection.GetAddress(), std::move(raw), m_CurrentTime, 0 });
        return sent;
    }

    void NetworkDriver::UpdateReliableRetransmissions()
    {
        if (m_PendingReliablePackets.empty()) return;

        constexpr float retransmitInterval = 0.25f;
        constexpr std::uint8_t maxRetries = 8;

        for (auto it = m_PendingReliablePackets.begin(); it != m_PendingReliablePackets.end();)
        {
            if ((m_CurrentTime - it->lastSentTime) < retransmitInterval)
            {
                ++it;
                continue;
            }

            if (it->retryCount >= maxRetries)
            {
                it = m_PendingReliablePackets.erase(it);
                continue;
            }

            const ClientId targetCid = IsServer() ? it->targetClientId : InvalidClientId;
            SendRawToAddress(it->rawPacket.data(), it->rawPacket.size(), it->targetAddress, targetCid);
            it->lastSentTime = m_CurrentTime;
            ++it->retryCount;
            ++it;
        }
    }

    void NetworkDriver::HandleReliableAck(const PacketHeader& header, PacketReader& reader, const NetworkAddress& sender)
    {
        std::uint16_t ackedSeq = 0;
        if (!reader.Read<std::uint16_t>(ackedSeq) || ackedSeq == 0) return;

        const auto it = std::find_if(m_PendingReliablePackets.begin(), m_PendingReliablePackets.end(),
            [ackedSeq, &sender](const PendingReliablePacket& pkt) {
                return pkt.sequence == ackedSeq && pkt.targetAddress == sender;
            });
        if (it != m_PendingReliablePackets.end())
        {
            m_PendingReliablePackets.erase(it);
        }
    }

    bool NetworkDriver::SendToClient(ClientId clientId, PacketWriter& writer)
    {
        if (!IsServer() || !m_Transport) return false;
        auto it = m_Connections.find(clientId);
        if (it == m_Connections.end() || it->second.GetState() != EConnectionState::Connected) return false;

        std::size_t totalSize = 0;
        const std::uint8_t* data = writer.FinalizePacket(totalSize);

        if (m_SimSettings.IsActive())
        {
            if (ShouldDropPacket()) return true;

            float delay = CalculateSimulatedDelaySeconds();
            if (delay > 0.0f)
            {
                SimulatedDelayedPacket delayed;
                delayed.buffer.assign(data, data + totalSize);
                delayed.address = it->second.GetAddress();
                delayed.deliverTime = m_CurrentTime + delay;
                delayed.targetClientId = clientId;
                delayed.isOutgoing = true;
                m_SimulatedOutgoingQueue.push_back(std::move(delayed));
                return true;
            }
        }

        std::size_t sent = 0;
        ENetworkResult res = m_Transport->SendTo(data, totalSize, it->second.GetAddress(), sent);
        if (res == ENetworkResult::Success)
        {
            it->second.OnPacketSent(m_CurrentTime, sent);
            return true;
        }
        return false;
    }

    void NetworkDriver::Broadcast(PacketWriter& writer, ClientId ignoreClient)
    {
        if (!IsServer() || !m_Transport) return;
        std::size_t totalSize = 0;
        const std::uint8_t* data = writer.FinalizePacket(totalSize);

        for (auto& [cid, conn] : m_Connections)
        {
            if (cid == ignoreClient || conn.GetState() != EConnectionState::Connected) continue;

            if (m_SimSettings.IsActive())
            {
                if (ShouldDropPacket()) continue;

                float delay = CalculateSimulatedDelaySeconds();
                if (delay > 0.0f)
                {
                    SimulatedDelayedPacket delayed;
                    delayed.buffer.assign(data, data + totalSize);
                    delayed.address = conn.GetAddress();
                    delayed.deliverTime = m_CurrentTime + delay;
                    delayed.targetClientId = cid;
                    delayed.isOutgoing = true;
                    m_SimulatedOutgoingQueue.push_back(std::move(delayed));
                    continue;
                }
            }

            std::size_t sent = 0;
            if (m_Transport->SendTo(data, totalSize, conn.GetAddress(), sent) == ENetworkResult::Success)
            {
                conn.OnPacketSent(m_CurrentTime, sent);
            }
        }
    }

    bool NetworkDriver::SendToServer(PacketWriter& writer)
    {
        if (!IsClient() || !m_Transport) return false;
        std::size_t totalSize = 0;
        const std::uint8_t* data = writer.FinalizePacket(totalSize);

        if (m_SimSettings.IsActive())
        {
            if (ShouldDropPacket()) return true;

            float delay = CalculateSimulatedDelaySeconds();
            if (delay > 0.0f)
            {
                SimulatedDelayedPacket delayed;
                delayed.buffer.assign(data, data + totalSize);
                delayed.address = m_ServerConnection.GetAddress();
                delayed.deliverTime = m_CurrentTime + delay;
                delayed.targetClientId = ServerClientId;
                delayed.isOutgoing = true;
                m_SimulatedOutgoingQueue.push_back(std::move(delayed));
                return true;
            }
        }

        std::size_t sent = 0;
        ENetworkResult res = m_Transport->SendTo(data, totalSize, m_ServerConnection.GetAddress(), sent);
        if (res == ENetworkResult::Success)
        {
            m_ServerConnection.OnPacketSent(m_CurrentTime, sent);
            return true;
        }
        return false;
    }

    bool NetworkDriver::SendRpc(const RpcMessage& message, ClientId targetClientId)
    {
        PacketWriter writer(EPacketId::RPCMessage);
        RpcMessage msgCopy = message;

        if (IsClient())
        {
            msgCopy.senderClientId = m_LocalClientId;
            NetworkRpcRegistry::EncodeRpc(msgCopy, writer);
            return SendToServer(writer);
        }
        else if (IsServer())
        {
            msgCopy.senderClientId = ServerClientId;
            NetworkRpcRegistry::EncodeRpc(msgCopy, writer);

            if (msgCopy.target == ERpcTarget::Multicast)
            {
                Broadcast(writer, targetClientId);
                return true;
            }
            else if (msgCopy.target == ERpcTarget::Client)
            {
                if (targetClientId != InvalidClientId)
                {
                    return SendToClient(targetClientId, writer);
                }
                else
                {
                    Broadcast(writer);
                    return true;
                }
            }
            else
            {
                return false;
            }
        }
        return false;
    }

    bool NetworkDriver::IsConnected() const
    {
        if (IsServer()) return true;
        if (IsClient()) return m_ServerConnection.GetState() == EConnectionState::Connected;
        return false;
    }

    const NetworkConnection* NetworkDriver::GetConnection(ClientId clientId) const
    {
        auto it = m_Connections.find(clientId);
        return (it != m_Connections.end()) ? &it->second : nullptr;
    }

    float NetworkDriver::GetSmoothedRTT() const
    {
        return IsClient() ? m_ServerConnection.GetSmoothedRTT() : 0.0f;
    }

    ClientId NetworkDriver::FindClientIdByAddress(const NetworkAddress& address) const
    {
        auto it = m_AddressToClient.find(address.ToString());
        return (it != m_AddressToClient.end()) ? it->second : InvalidClientId;
    }

    void NetworkDriver::DisconnectClientInternal(ClientId clientId, EDisconnectReason reason, bool notifyRemote)
    {
        auto it = m_Connections.find(clientId);
        if (it == m_Connections.end()) return;

        if (notifyRemote && m_Transport)
        {
            PacketWriter writer(EPacketId::Disconnect);
            writer.Write<std::uint8_t>(static_cast<std::uint8_t>(reason));
            SendToClient(clientId, writer);
        }

        const std::string addrKey = it->second.GetAddress().ToString();
        m_AddressToClient.erase(addrKey);
        m_RecentReliableSeqs.erase(addrKey);
        m_Connections.erase(it);

        if (m_OnClientDisconnected) m_OnClientDisconnected(clientId, reason);
    }

    // =========================================================================
    // 핸드셰이크 & 하트비트 내부 프로토콜 처리
    // =========================================================================
    void NetworkDriver::HandleConnectRequest(const PacketHeader& header, PacketReader& reader, const NetworkAddress& sender)
    {
        if (!IsServer()) return;

        std::uint32_t protocolVersion = 0;
        std::string clientToken;
        if (!reader.Read<std::uint32_t>(protocolVersion) || !reader.ReadString(clientToken)) return;

        // 버전 불일치 검사
        if (protocolVersion != m_Config.ProtocolVersion)
        {
            PacketWriter reject(EPacketId::Disconnect);
            reject.Write<std::uint8_t>(static_cast<std::uint8_t>(EDisconnectReason::VersionMismatch));
            std::size_t sz = 0;
            const std::uint8_t* p = reject.FinalizePacket(sz);
            SendRawToAddress(p, sz, sender, InvalidClientId);
            return;
        }

        // 기존 동일 주소 세션 처리 (ConnectAccept 유실 시 ConnectRequest 재전송 대응)
        ClientId assignedId = InvalidClientId;
        const ClientId existingId = FindClientIdByAddress(sender);
        if (existingId != InvalidClientId)
        {
            auto existingIt = m_Connections.find(existingId);
            if (existingIt != m_Connections.end() && existingIt->second.GetState() == EConnectionState::Connecting)
            {
                assignedId = existingId;
                existingIt->second.OnPacketReceived(m_CurrentTime, PacketHeader::HeaderSize + header.PayloadSize);
            }
            else
            {
                DisconnectClientInternal(existingId, EDisconnectReason::ConnectionLost, false);
            }
        }

        if (assignedId == InvalidClientId)
        {
            if (m_Connections.size() >= m_Config.MaxClients)
            {
                PacketWriter reject(EPacketId::Disconnect);
                reject.Write<std::uint8_t>(static_cast<std::uint8_t>(EDisconnectReason::ServerFull));
                std::size_t sz = 0;
                const std::uint8_t* p = reject.FinalizePacket(sz);
                SendRawToAddress(p, sz, sender, InvalidClientId);
                return;
            }

            // 새 ClientId 발급 및 세션 등록
            assignedId = m_NextClientId++;
            m_Connections[assignedId] = NetworkConnection(assignedId, sender);
            m_Connections[assignedId].OnPacketReceived(m_CurrentTime, PacketHeader::HeaderSize + header.PayloadSize);
            m_AddressToClient[sender.ToString()] = assignedId;
        }

        // ConnectAccept 회신
        PacketWriter accept(EPacketId::ConnectAccept);
        accept.Write<ClientId>(assignedId);
        accept.Write<std::uint32_t>(60); // Server Tick Rate

        std::size_t sz = 0;
        const std::uint8_t* p = accept.FinalizePacket(sz);
        SendRawToAddress(p, sz, sender, assignedId);
    }

    void NetworkDriver::HandleConnectAccept(const PacketHeader& header, PacketReader& reader, const NetworkAddress& sender)
    {
        if (!IsClient() || sender != m_ServerConnection.GetAddress()) return;

        ClientId assignedId = InvalidClientId;
        std::uint32_t serverTickRate = 0;
        reader.Read<ClientId>(assignedId);
        reader.Read<std::uint32_t>(serverTickRate);

        const bool wasConnecting = (m_ServerConnection.GetState() != EConnectionState::Connected);
        m_LocalClientId = assignedId;
        m_ServerConnection.SetState(EConnectionState::Connected);

        // ConnectAck 회신
        PacketWriter ack(EPacketId::ConnectAck);
        ack.Write<ClientId>(m_LocalClientId);
        SendToServer(ack);

        if (wasConnecting && m_OnConnectionStateChanged) m_OnConnectionStateChanged(EConnectionState::Connected, EDisconnectReason::None);
    }

    void NetworkDriver::HandleConnectAck(const PacketHeader& header, PacketReader& reader, const NetworkAddress& sender)
    {
        if (!IsServer()) return;
        ClientId cid = FindClientIdByAddress(sender);
        if (cid != InvalidClientId)
        {
            auto it = m_Connections.find(cid);
            if (it != m_Connections.end() && it->second.GetState() == EConnectionState::Connecting)
            {
                it->second.SetState(EConnectionState::Connected);
                if (m_OnClientConnected) m_OnClientConnected(cid, sender);
            }
        }
    }

    void NetworkDriver::HandleHeartbeatPing(const PacketHeader& header, PacketReader& reader, const NetworkAddress& sender)
    {
        if (!IsServer()) return;
        std::uint32_t timestamp = 0;
        reader.Read<std::uint32_t>(timestamp);

        // Pong 패킷으로 동일 타임스탬프 반사
        PacketWriter pong(EPacketId::HeartbeatPong);
        pong.Write<std::uint32_t>(timestamp);

        ClientId cid = FindClientIdByAddress(sender);
        if (cid != InvalidClientId)
        {
            SendToClient(cid, pong);
        }
    }

    void NetworkDriver::HandleHeartbeatPong(const PacketHeader& header, PacketReader& reader, const NetworkAddress& sender)
    {
        if (!IsClient() || sender != m_ServerConnection.GetAddress()) return;
        std::uint32_t timestamp = 0;
        reader.Read<std::uint32_t>(timestamp);

        m_ServerConnection.OnPongReceived(m_CurrentTime, timestamp);
    }

    void NetworkDriver::HandleDisconnect(const PacketHeader& header, PacketReader& reader, const NetworkAddress& sender)
    {
        std::uint8_t reasonByte = 0;
        reader.Read<std::uint8_t>(reasonByte);
        EDisconnectReason reason = static_cast<EDisconnectReason>(reasonByte);

        if (IsServer())
        {
            ClientId cid = FindClientIdByAddress(sender);
            if (cid != InvalidClientId)
            {
                DisconnectClientInternal(cid, reason, false);
            }
        }
        else if (IsClient() && sender == m_ServerConnection.GetAddress())
        {
            m_ServerConnection.SetState(EConnectionState::Disconnected);
            m_RecentReliableSeqs.erase(m_ServerConnection.GetAddress().ToString());
            if (m_OnConnectionStateChanged) m_OnConnectionStateChanged(EConnectionState::Disconnected, reason);
        }
    }
}
