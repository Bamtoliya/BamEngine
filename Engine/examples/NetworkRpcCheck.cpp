#include "NetworkRpc.h"
#include "NetworkDriver.h"
#include "NetworkSystem.h"
#include "Functions.h"
#include "NetworkIdentityComponent.h"
#include "NetworkTransformComponent.h"
#include "TransformComponent.h"
#include "HealthComponent.h"
#include "PacketStream.h"
#include "PacketHeader.h"
#include <entt/entity/registry.hpp>
#include <chrono>
#include <iostream>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>
#include <vector>

using namespace Engine;
using namespace Engine::Network;

namespace
{
    void CheckOrExit(bool cond, const char* expr, int line)
    {
        if (!cond)
        {
            std::cerr << "[FAIL] NetworkRpcCheck line " << line << ": " << expr << std::endl;
            std::exit(1);
        }
    }
    #define NET_CHECK(expr) CheckOrExit((expr), #expr, __LINE__)

    void TestRpcSerializationRoundtrip()
    {
        std::cout << "[Step 1] Verifying RpcMessage Serialization Roundtrip...\n";

        RpcMessage original;
        original.netId = 42;
        original.rpcNameHash = HashRpcName("TakeDamage");
        original.target = ERpcTarget::Server;
        original.senderClientId = 3;

        // 페이로드: damage (float 45.5f), weapon (string "RocketLauncher"), hitZone (uint32 2)
        PacketWriter payloadWriter;
        payloadWriter.Write<float>(45.5f);
        payloadWriter.WriteString("RocketLauncher");
        payloadWriter.Write<std::uint32_t>(2);
        original.payload.assign(payloadWriter.GetData(), payloadWriter.GetData() + payloadWriter.GetSize());

        // 패킷 인코딩
        PacketWriter writer(EPacketId::RPCMessage);
        NetworkRpcRegistry::EncodeRpc(original, writer);

        std::size_t totalSize = 0;
        const std::uint8_t* data = writer.FinalizePacket(totalSize);
        assert(totalSize > PacketHeader::HeaderSize);

        // 패킷 헤더 및 페이로드 판독
        PacketReader packetReader(data, totalSize);
        PacketHeader header{};
        assert(packetReader.Read<PacketHeader>(header));
        assert(header.IsValid());
        assert(header.PacketId == static_cast<std::uint16_t>(EPacketId::RPCMessage));

        RpcMessage decoded;
        bool decodeOk = NetworkRpcRegistry::DecodeRpc(packetReader, decoded);
        assert(decodeOk);
        assert(decoded.netId == 42);
        assert(decoded.rpcNameHash == HashRpcName("TakeDamage"));
        assert(decoded.target == ERpcTarget::Server);
        assert(decoded.senderClientId == 3);
        assert(decoded.payload.size() == original.payload.size());

        // 페이로드 역직렬화 내용 검증
        PacketReader payloadReader(decoded.payload.data(), decoded.payload.size());
        float damage = 0.0f;
        std::string weapon;
        std::uint32_t hitZone = 0;
        assert(payloadReader.Read<float>(damage));
        assert(payloadReader.ReadString(weapon));
        assert(payloadReader.Read<std::uint32_t>(hitZone));
        assert(damage == 45.5f);
        assert(weapon == "RocketLauncher");
        assert(hitZone == 2);
        assert(!payloadReader.HasError());

        std::cout << "  -> RpcMessage serialization and payload roundtrip passed!\n";
    }

    void TestRpcDispatchAndAuthorityFiltering()
    {
        std::cout << "[Step 2] Verifying RPC Dispatch & Authority Filtering...\n";

        NetworkRpcRegistry registry;

        int serverCallCount = 0;
        int clientCallCount = 0;
        int multicastCallCount = 0;

        registry.RegisterRpc("ServerAttack", ERpcTarget::Server, [&](const RpcMessage& msg) {
            assert(msg.target == ERpcTarget::Server);
            serverCallCount++;
        });

        registry.RegisterRpc("ClientPlayHurtAnim", ERpcTarget::Client, [&](const RpcMessage& msg) {
            assert(msg.target == ERpcTarget::Client);
            clientCallCount++;
        });

        registry.RegisterRpc("MulticastExplosion", ERpcTarget::Multicast, [&](const RpcMessage& msg) {
            assert(msg.target == ERpcTarget::Multicast);
            multicastCallCount++;
        });

        assert(registry.IsRpcRegistered("ServerAttack"));
        assert(registry.IsRpcRegistered("ClientPlayHurtAnim"));
        assert(registry.IsRpcRegistered("MulticastExplosion"));
        assert(!registry.IsRpcRegistered("UnknownRpc"));

        RpcMessage serverMsg{ 10, HashRpcName("ServerAttack"), ERpcTarget::Server, 1, {} };
        RpcMessage clientMsg{ 10, HashRpcName("ClientPlayHurtAnim"), ERpcTarget::Client, 0, {} };
        RpcMessage multiMsg{ 10, HashRpcName("MulticastExplosion"), ERpcTarget::Multicast, 0, {} };

        // --- 서버 컨텍스트 (isServer = true) 검증 ---
        // 1. Server RPC: 서버 실행 허용
        assert(registry.DispatchIncoming(serverMsg, true) == true);
        assert(serverCallCount == 1);

        // 2. Client RPC: 서버 실행 거부 (클라이언트용 RPC를 서버가 로컬 실행하면 안 됨)
        assert(registry.DispatchIncoming(clientMsg, true) == false);
        assert(clientCallCount == 0);

        // 3. Multicast RPC: 서버 실행 허용
        assert(registry.DispatchIncoming(multiMsg, true) == true);
        assert(multicastCallCount == 1);

        // --- 클라이언트 컨텍스트 (isServer = false) 검증 ---
        // 4. Server RPC: 클라이언트 로컬 실행 거부
        assert(registry.DispatchIncoming(serverMsg, false) == false);
        assert(serverCallCount == 1); // 변화 없음

        // 5. Client RPC: 클라이언트 실행 허용
        assert(registry.DispatchIncoming(clientMsg, false) == true);
        assert(clientCallCount == 1);

        // 6. Multicast RPC: 클라이언트 실행 허용
        assert(registry.DispatchIncoming(multiMsg, false) == true);
        assert(multicastCallCount == 2);

        // --- 타깃 위변조 검사 ---
        RpcMessage spoofedMsg = serverMsg;
        spoofedMsg.target = ERpcTarget::Client; // 해시는 ServerAttack(Server)이나 타깃을 Client로 조작
        assert(registry.DispatchIncoming(spoofedMsg, false) == false);
        assert(registry.DispatchIncoming(spoofedMsg, true) == false);

        // --- 미등록 알 수 없는 RPC 검사 ---
        RpcMessage unknownMsg{ 10, 0x12345678, ERpcTarget::Server, 1, {} };
        assert(registry.DispatchIncoming(unknownMsg, true) == false);

        std::cout << "  -> RPC dispatch authority rules (Server/Client/Multicast) passed!\n";
    }

    void TestSnapshotInterpolationAndDeadReckoning()
    {
        std::cout << "[Step 3] Verifying Snapshot Interpolation & Dead Reckoning...\n";

        entt::registry world;
        auto entity = world.create();

        auto& trans = world.emplace<TransformComponent>(entity);
        trans.position = glm::vec3(0.0f, 0.0f, 0.0f);
        trans.rotation = glm::identity<glm::quat>();

        auto& netId = world.emplace<NetworkIdentityComponent>(entity);
        netId.NetworkId = 100;
        netId.OwnerClientId = 1; // 원격 플레이어 (로컬 클라이언트 ID 2와 다름)

        auto& netTrans = world.emplace<NetworkTransformComponent>(entity);
        netTrans.SyncRate = 20.0f; // 50ms 간격
        netTrans.InterpolationSpeed = 10.0f;
        netTrans.UseDeadReckoning = true;
        netTrans.MaxExtrapolationTime = 0.5f;
        netTrans.TeleportThreshold = 10.0f;

        NetworkSystem* netSys = NetworkSystem::Create();
        assert(netSys != nullptr);
        netSys->RegisterEntity(100, entity);

        // 클라이언트 모드로 세팅 (로컬 클라이언트 ID = 2)
        netSys->GetDriver().SetNetworkMode(ENetworkMode::Client, 2);

        // 패킷 핸들러 지연 바인딩을 위해 초기 틱 1회 실행
        std::vector<Scene*> scenes;
        netSys->OnUpdate(world, scenes, 0.0f);

        // 1단계: 첫 번째 스냅샷 수신 (최초 상태는 보간 없이 즉시 순간이동)
        {
            PacketWriter writer(EPacketId::SyncTransform);
            writer.Write<Network::NetId>(100);
            writer.Write<std::uint8_t>(7); // pos + rot + vel
            writer.WriteVec3(glm::vec3(10.0f, 0.0f, 0.0f));
            writer.WriteQuat(glm::identity<glm::quat>());
            writer.WriteVec3(glm::vec3(5.0f, 0.0f, 0.0f));

            std::size_t sz = 0;
            const std::uint8_t* p = writer.FinalizePacket(sz);
            netSys->GetDriver().GetDispatcher().DispatchPacket(p, sz, NetworkAddress::Loopback(7777));

            assert(netTrans.HasInitialState == true);
            assert(trans.position.x == 10.0f);
            assert(netTrans.TargetPosition.x == 10.0f);
            assert(netTrans.TargetVelocity.x == 5.0f);
        }

        // 2단계: 두 번째 스냅샷 수신 (위치 11.0f, 속도 10.0f)
        {
            PacketWriter writer(EPacketId::SyncTransform);
            writer.Write<Network::NetId>(100);
            writer.Write<std::uint8_t>(7);
            writer.WriteVec3(glm::vec3(11.0f, 0.0f, 0.0f));
            writer.WriteQuat(glm::identity<glm::quat>());
            writer.WriteVec3(glm::vec3(10.0f, 0.0f, 0.0f));

            std::size_t sz = 0;
            const std::uint8_t* p = writer.FinalizePacket(sz);
            netSys->GetDriver().GetDispatcher().DispatchPacket(p, sz, NetworkAddress::Loopback(7777));

            assert(netTrans.TargetPosition.x == 11.0f);
            assert(netTrans.TargetVelocity.x == 10.0f);
        }

        // 3단계: 일반 보간 틱 진행 (dt = 0.02s < 0.05s)
        netSys->OnUpdate(world, scenes, 0.02f);
        // 위치가 10.0f에서 11.0f 방향으로 이동했는지 확인
        assert(trans.position.x > 10.0f && trans.position.x < 11.0f);

        // 4단계: Dead Reckoning 외삽 검증
        // 다음 스냅샷이 누락되어 시간이 syncInterval(0.05s)을 초과한 상황 모의 (총 0.25s 이상 경과)
        for (int i = 0; i < 5; ++i)
        {
            netSys->OnUpdate(world, scenes, 0.05f);
        }
        // 속도(10.0f m/s) 기반으로 외삽되어 11.0f를 넘어 전방으로 추정 이동했음을 검증
        assert(trans.position.x > 11.0f);

        // 5단계: TeleportThreshold 초과 시 즉각 텔레포트 검증 (오차 > 10m)
        {
            PacketWriter writer(EPacketId::SyncTransform);
            writer.Write<Network::NetId>(100);
            writer.Write<std::uint8_t>(7);
            writer.WriteVec3(glm::vec3(500.0f, 0.0f, 0.0f)); // 500m로 순간이동
            writer.WriteQuat(glm::identity<glm::quat>());
            writer.WriteVec3(glm::vec3(0.0f, 0.0f, 0.0f));

            std::size_t sz = 0;
            const std::uint8_t* p = writer.FinalizePacket(sz);
            netSys->GetDriver().GetDispatcher().DispatchPacket(p, sz, NetworkAddress::Loopback(7777));

            assert(trans.position.x == 500.0f);
            assert(netTrans.TargetPosition.x == 500.0f);
        }

        netSys->Free();
        std::cout << "  -> Snapshot interpolation, Dead Reckoning extrapolation and teleport passed!\n";
    }

    void TestNetworkSimulatorDelayAndLoss()
    {
        std::cout << "[Step 4] Verifying Network Simulator Delay Queue & Packet Drop...\n";

        NetworkDriver driver;
        driver.SetNetworkMode(ENetworkMode::Client, 1);

        bool packetDelivered = false;
        std::string deliveredContent;

        driver.GetDispatcher().RegisterHandler(EPacketId::CustomStart, [&](const PacketHeader& h, PacketReader& r, const NetworkAddress& s) {
            packetDelivered = true;
            r.ReadString(deliveredContent);
        });

        PacketWriter writer(EPacketId::CustomStart);
        writer.WriteString("SimulatedPayload");
        std::size_t sz = 0;
        const std::uint8_t* p = writer.FinalizePacket(sz);

        // --- Part A: 인위적 지연 큐 검증 (100ms 지연) ---
        NetworkSimSettings simSettings;
        simSettings.simulatedLatencyMs = 100.0f; // 0.10s
        simSettings.simulatedJitterMs = 0.0f;
        simSettings.simulatedPacketLossPercent = 0.0f;
        driver.SetSimSettings(simSettings);

        bool queued = driver.SimulateReceivePacket(p, sz, NetworkAddress::Loopback(7777));
        assert(queued);
        assert(driver.GetSimulatedIncomingQueueSize() == 1);
        assert(!packetDelivered);

        // 40ms 경과: 아직 전달 안 됨
        driver.Update(0.04f);
        assert(driver.GetSimulatedIncomingQueueSize() == 1);
        assert(!packetDelivered);

        // 추가 40ms 경과 (누적 80ms < 100ms): 아직 전달 안 됨
        driver.Update(0.04f);
        assert(driver.GetSimulatedIncomingQueueSize() == 1);
        assert(!packetDelivered);

        // 추가 30ms 경과 (누적 110ms >= 100ms): 지연 큐에서 전달 완료!
        driver.Update(0.03f);
        assert(driver.GetSimulatedIncomingQueueSize() == 0);
        assert(packetDelivered);
        assert(deliveredContent == "SimulatedPayload");

        // --- Part B: 패킷 손실율 100% 검증 (드롭) ---
        packetDelivered = false;
        deliveredContent.clear();

        simSettings.simulatedLatencyMs = 0.0f;
        simSettings.simulatedPacketLossPercent = 100.0f;
        driver.SetSimSettings(simSettings);

        bool received = driver.SimulateReceivePacket(p, sz, NetworkAddress::Loopback(7777));
        assert(!received); // 드롭됨
        assert(driver.GetSimulatedIncomingQueueSize() == 0);
        assert(!packetDelivered);

        driver.Update(0.1f);
        assert(!packetDelivered);

        // --- Part C: 패킷 손실율 0% 검증 (즉시 수신) ---
        simSettings.simulatedPacketLossPercent = 0.0f;
        driver.SetSimSettings(simSettings);

        received = driver.SimulateReceivePacket(p, sz, NetworkAddress::Loopback(7777));
        assert(received);
        assert(packetDelivered);
        assert(deliveredContent == "SimulatedPayload");

        std::cout << "  -> Network simulator latency queue and packet drop passed!\n";
    }

    struct LoopbackPair
    {
        NetworkSystem* server = nullptr;
        NetworkSystem* client = nullptr;
        entt::registry serverReg;
        entt::registry clientReg;
        std::vector<Scene*> emptyScenes;
        std::uint16_t port = 0;

        bool Connect()
        {
            server = NetworkSystem::Create();
            client = NetworkSystem::Create();
            if (!server || !client) return false;

            for (std::uint16_t candidate = 39177; candidate <= 39199; ++candidate)
            {
                if (server->GetDriver().StartServer(candidate))
                {
                    port = candidate;
                    break;
                }
            }
            if (port == 0) return false;
            if (!client->GetDriver().ConnectToServer(NetworkAddress::Loopback(port))) return false;

            auto isBothConnected = [&]() {
                if (!client->GetDriver().IsConnected()) return false;
                const ClientId cliId = client->GetDriver().GetLocalClientId();
                const auto* srvConn = cliId != InvalidClientId ? server->GetDriver().GetConnection(cliId) : nullptr;
                return srvConn && srvConn->GetState() == EConnectionState::Connected;
            };

            for (int i = 0; i < 60 && !isBothConnected(); ++i)
            {
                Tick(0.016f);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return isBothConnected();
        }

        void Tick(float dt = 0.016f)
        {
            server->OnUpdate(serverReg, emptyScenes, dt);
            client->OnUpdate(clientReg, emptyScenes, dt);
        }

        void PumpUntil(const std::function<bool()>& pred, int maxSteps = 80, float dt = 0.02f)
        {
            for (int i = 0; i < maxSteps && !pred(); ++i)
            {
                Tick(dt);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }

        ~LoopbackPair()
        {
            Safe_Release(client);
            Safe_Release(server);
        }
    };

    void TestSpawnDestroyAndInitialSnapshot()
    {
        std::cout << "[Step 5] Verifying SpawnEntity, DestroyEntity, and Initial Snapshot...\n";

        LoopbackPair pair;
        NET_CHECK(pair.Connect());

        const entt::entity srvEntity = pair.serverReg.create();
        auto& srvTrans = pair.serverReg.emplace<TransformComponent>(srvEntity);
        srvTrans.position = vec3(5.0f, 1.0f, -3.0f);
        const NetId netId = pair.server->AssignNetId(pair.serverReg, srvEntity, pair.client->GetDriver().GetLocalClientId());
        pair.serverReg.get<NetworkIdentityComponent>(srvEntity).PrefabUri = "Project://Prefabs/Hero.bamprefab.json";

        // 서버 전용 엔티티는 초기 스냅샷에서 제외되어야 한다.
        const entt::entity srvOnly = pair.serverReg.create();
        const NetId srvOnlyId = pair.server->AssignNetId(pair.serverReg, srvOnly);
        pair.serverReg.get<NetworkIdentityComponent>(srvOnly).IsServerOnly = true;

        pair.server->SendInitialSnapshotToClient(pair.serverReg, pair.client->GetDriver().GetLocalClientId());
        pair.PumpUntil([&]() { return pair.client->FindEntityByNetId(netId) != entt::null; });

        const entt::entity cliEntity = pair.client->FindEntityByNetId(netId);
        NET_CHECK(cliEntity != entt::null && pair.clientReg.valid(cliEntity));
        NET_CHECK(pair.client->FindEntityByNetId(srvOnlyId) == entt::null);
        const auto& cliTrans = pair.clientReg.get<TransformComponent>(cliEntity);
        NET_CHECK(std::fabs(cliTrans.position.x - 5.0f) < 1e-4f);
        NET_CHECK(pair.clientReg.get<NetworkIdentityComponent>(cliEntity).PrefabUri == "Project://Prefabs/Hero.bamprefab.json");

        // 같은 NetId 재스폰 시 중복 엔티티 생성 금지
        pair.server->BroadcastSpawnEntity(pair.serverReg, srvEntity);
        pair.Tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        pair.Tick();
        NET_CHECK(pair.client->FindEntityByNetId(netId) == cliEntity);

        // 파괴 브로드캐스트 검증
        pair.server->BroadcastDestroyEntity(pair.serverReg, netId);
        pair.PumpUntil([&]() { return pair.client->FindEntityByNetId(netId) == entt::null; });
        NET_CHECK(!pair.clientReg.valid(cliEntity));

        std::cout << "  -> SpawnEntity, DestroyEntity, and Initial Snapshot passed!\n";
    }

    void TestReliableUdpAckRetransmitAndDedup()
    {
        std::cout << "[Step 6] Verifying Reliable UDP ACK, Retransmission, and Dedup...\n";

        LoopbackPair pair;
        NET_CHECK(pair.Connect());

        int receivedCount = 0;
        std::string lastText;
        pair.client->GetDriver().GetDispatcher().RegisterHandler(EPacketId::CustomStart,
            [&](const PacketHeader&, PacketReader& reader, const NetworkAddress&) {
                if (reader.ReadString(lastText)) ++receivedCount;
            });

        // 50% 패킷 손실 주입 후 재전송으로 최종 도달 및 PendingReliableCount == 0 수렴 확인
        NetworkSimSettings lossSim;
        lossSim.simulatedPacketLossPercent = 50.0f;
        pair.server->GetDriver().SetSimSettings(lossSim);
        pair.server->GetDriver().SetSimRandomSeed(42);

        PacketWriter reliableWriter(EPacketId::CustomStart);
        reliableWriter.WriteString("ReliablePayload");
        pair.server->GetDriver().BroadcastReliable(reliableWriter);
        NET_CHECK(pair.server->GetDriver().GetPendingReliableCount() == 1);

        // 0.1초 간격으로 틱 진행하여 재전송 트리거(0.25s) 및 ACK 회수 확인 (타임아웃 미만 유지)
        pair.PumpUntil([&]() {
            return receivedCount == 1 && pair.server->GetDriver().GetPendingReliableCount() == 0;
        }, 50, 0.1f);

        NET_CHECK(receivedCount == 1);
        NET_CHECK(lastText == "ReliablePayload");
        NET_CHECK(pair.server->GetDriver().GetPendingReliableCount() == 0);

        std::cout << "  -> Reliable UDP ACK, retransmission, and dedup passed!\n";
    }

    void TestDirtyMaskHealthReplication()
    {
        std::cout << "[Step 7] Verifying Generic DirtyMask HealthComponent Replication...\n";

        LoopbackPair pair;
        NET_CHECK(pair.Connect());

        const entt::entity srvEntity = pair.serverReg.create();
        pair.serverReg.emplace<TransformComponent>(srvEntity);
        auto& srvHp = pair.serverReg.emplace<HealthComponent>(srvEntity);
        srvHp.maxHealth = 100.0f;
        srvHp.currentHealth = 100.0f;
        const NetId netId = pair.server->AssignNetId(pair.serverReg, srvEntity);

        pair.server->BroadcastSpawnEntity(pair.serverReg, srvEntity);
        pair.PumpUntil([&]() { return pair.client->FindEntityByNetId(netId) != entt::null; });

        const entt::entity cliEntity = pair.client->FindEntityByNetId(netId);
        srvHp.ApplyDamage(30.0f);
        NET_CHECK(std::fabs(srvHp.currentHealth - 70.0f) < 1e-4f);

        pair.PumpUntil([&]() {
            const auto* hp = pair.clientReg.try_get<HealthComponent>(cliEntity);
            return hp && std::fabs(hp->currentHealth - 70.0f) < 1e-4f;
        });

        const auto& cliHp = pair.clientReg.get<HealthComponent>(cliEntity);
        NET_CHECK(std::fabs(cliHp.currentHealth - 70.0f) < 1e-4f);
        NET_CHECK(!cliHp.isDead);

        std::cout << "  -> DirtyMask HealthComponent replication passed!\n";
    }

    void TestClientPredictionAndReconciliation()
    {
        std::cout << "[Step 8] Verifying Client Prediction and Server Reconciliation...\n";

        LoopbackPair pair;
        NET_CHECK(pair.Connect());

        const entt::entity srvEntity = pair.serverReg.create();
        pair.serverReg.emplace<TransformComponent>(srvEntity);
        const NetId netId = pair.server->AssignNetId(pair.serverReg, srvEntity, pair.client->GetDriver().GetLocalClientId());

        pair.server->BroadcastSpawnEntity(pair.serverReg, srvEntity);
        pair.PumpUntil([&]() { return pair.client->FindEntityByNetId(netId) != entt::null; });

        const entt::entity cliEntity = pair.client->FindEntityByNetId(netId);
        // 클라이언트가 3회 예측 이동 (각 +1m)
        const std::uint32_t seq1 = pair.client->SubmitPredictedMoveInput(pair.clientReg, cliEntity, vec3(1.0f, 0.0f, 0.0f), 0.016f);
        const std::uint32_t seq2 = pair.client->SubmitPredictedMoveInput(pair.clientReg, cliEntity, vec3(1.0f, 0.0f, 0.0f), 0.016f);
        const std::uint32_t seq3 = pair.client->SubmitPredictedMoveInput(pair.clientReg, cliEntity, vec3(1.0f, 0.0f, 0.0f), 0.016f);
        NET_CHECK(seq1 == 1 && seq2 == 2 && seq3 == 3);
        NET_CHECK(pair.client->GetPredictionPendingCount(netId) == 3);
        NET_CHECK(std::fabs(pair.clientReg.get<TransformComponent>(cliEntity).position.x - 3.0f) < 1e-4f);

        // 서버가 모두 처리하고 스냅샷 회신 완료 대기
        pair.PumpUntil([&]() { return pair.client->GetPredictionPendingCount(netId) == 0; });
        NET_CHECK(std::fabs(pair.serverReg.get<TransformComponent>(srvEntity).position.x - 3.0f) < 1e-4f);
        NET_CHECK(std::fabs(pair.clientReg.get<TransformComponent>(cliEntity).position.x - 3.0f) < 1e-4f);

        // 의도적 서버 오차(벽 충돌 등으로 서버 위치가 x=1.5로 밀린 상태) 후 예측(+2.0 -> 클라 5.0, 서버 3.5) 보정 검증
        pair.serverReg.get<TransformComponent>(srvEntity).position.x = 1.5f;
        const std::uint32_t seq4 = pair.client->SubmitPredictedMoveInput(pair.clientReg, cliEntity, vec3(2.0f, 0.0f, 0.0f), 0.016f);
        NET_CHECK(seq4 == 4);
        NET_CHECK(std::fabs(pair.clientReg.get<TransformComponent>(cliEntity).position.x - 5.0f) < 1e-4f);

        pair.PumpUntil([&]() {
            return pair.client->GetPredictionPendingCount(netId) == 0 &&
                std::fabs(pair.clientReg.get<TransformComponent>(cliEntity).position.x - 3.5f) < 1e-3f;
        });
        NET_CHECK(std::fabs(pair.clientReg.get<TransformComponent>(cliEntity).position.x - 3.5f) < 1e-3f);

        std::cout << "  -> Client prediction and reconciliation passed!\n";
    }

    void TestLobbyStateAndSceneSync()
    {
        std::cout << "[Step 9] Verifying Lobby Ready State and Scene Change Broadcast...\n";

        LoopbackPair pair;
        NET_CHECK(pair.Connect());

        const ClientId cliId = pair.client->GetDriver().GetLocalClientId();
        pair.server->AddOrUpdateLobbyPlayer(ServerClientId, "Host", true);
        pair.server->AddOrUpdateLobbyPlayer(cliId, "Player2", false);
        NET_CHECK(!pair.server->AreAllLobbyPlayersReady());

        std::string receivedSceneUri;
        pair.client->SetOnSceneChangeRequested([&](const std::string& uri) { receivedSceneUri = uri; });

        // 클라이언트가 Ready 전송 -> 서버 전원 Ready 확인
        pair.client->SetLobbyPlayerReady(true);
        pair.PumpUntil([&]() { return pair.server->AreAllLobbyPlayersReady(); });
        NET_CHECK(pair.server->AreAllLobbyPlayersReady());

        // 서버가 씬 전환 브로드캐스트 -> 클라이언트 콜백 수신 확인
        pair.server->BroadcastSceneChange("Project://Scenes/Stage1.bamscene.json");
        pair.PumpUntil([&]() { return !receivedSceneUri.empty(); });
        NET_CHECK(receivedSceneUri == "Project://Scenes/Stage1.bamscene.json");

        // 클라이언트 퇴장 시 로비 목록 정리 확인
        pair.server->RemoveLobbyPlayer(cliId);
        NET_CHECK(pair.server->GetLobbyPlayers().size() == 1);

        std::cout << "  -> Lobby state and scene change broadcast passed!\n";
    }
}

int main()
{
    std::cout << "========================================\n";
    std::cout << "  Running NetworkRpcCheck Headless Suite \n";
    std::cout << "========================================\n";

    TestRpcSerializationRoundtrip();
    TestRpcDispatchAndAuthorityFiltering();
    TestSnapshotInterpolationAndDeadReckoning();
    TestNetworkSimulatorDelayAndLoss();
    TestSpawnDestroyAndInitialSnapshot();
    TestReliableUdpAckRetransmitAndDedup();
    TestDirtyMaskHealthReplication();
    TestClientPredictionAndReconciliation();
    TestLobbyStateAndSceneSync();

    std::cout << "\n[PASS] NetworkRpcCheck: All RPC and interpolation/simulation tests passed successfully!\n";
    return 0;
}
