#include "NetworkSystem.h"
#include "ComponentEnable.h"
#include "HealthComponent.h"
#include "TransformComponent.h"
#include <algorithm>
#include <cmath>

BEGIN(Engine)

NetworkSystem* NetworkSystem::s_ActiveInstance = nullptr;

NetworkSystem* NetworkSystem::Create(void* arg)
{
    NetworkSystem* instance = new NetworkSystem();
    if (instance->Initialize(arg) != EResult::Success)
    {
        delete instance;
        return nullptr;
    }
    return instance;
}

void NetworkSystem::Free()
{
    if (s_ActiveInstance == this)
        s_ActiveInstance = nullptr;
    if (m_Driver)
    {
        m_Driver->Stop(Network::EDisconnectReason::Requested);
        m_Driver.reset();
    }
    m_RpcRegistry.Clear();
    m_ComponentReplicator.Clear();
    m_PredictionBuffers.clear();
    m_LobbyPlayers.clear();
    m_NetIdToEntity.clear();
}

EResult NetworkSystem::Initialize(void* arg)
{
    m_Driver = std::make_unique<Network::NetworkDriver>();
    RegisterBuiltinComponentReplicators();
    s_ActiveInstance = this;
    return EResult::Success;
}

void NetworkSystem::RegisterNetworkHandlers(entt::registry& registry)
{
    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::SpawnEntity,
        [this, &registry](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleSpawnEntity(header, reader, registry);
        });

    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::DestroyEntity,
        [this, &registry](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleDestroyEntity(header, reader, registry);
        });

    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::SyncTransform,
        [this, &registry](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleSyncTransform(header, reader, registry);
        });

    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::SyncComponentDelta,
        [this, &registry](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleSyncComponentDelta(header, reader, registry);
        });

    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::ClientMoveInput,
        [this, &registry](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleClientMoveInput(header, reader, registry, sender);
        });

    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::ServerMoveSnapshot,
        [this, &registry](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleServerMoveSnapshot(header, reader, registry);
        });

    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::LobbyState,
        [this](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleLobbyState(header, reader);
        });

    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::LobbySetReady,
        [this](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleLobbySetReady(header, reader);
        });

    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::LobbySceneChange,
        [this](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleLobbySceneChange(header, reader);
        });

    m_Driver->GetDispatcher().RegisterHandler(Network::EPacketId::RPCMessage,
        [this](const Network::PacketHeader& header, Network::PacketReader& reader, const Network::NetworkAddress& sender) {
            HandleRpcMessage(header, reader);
        });
}

void NetworkSystem::OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
    if (!m_Driver) return;

    // 패킷 핸들러 지연 바인딩 (레지스트리 참조 연결)
    RegisterNetworkHandlers(registry);

    // RPC 레지스트리 서버 상태 동기화
    m_RpcRegistry.SetIsServer(m_Driver->IsServer());

    // 1. 소켓 수신 폴링, 하트비트, 타임아웃 틱
    m_Driver->Update(dt);

    // 2. 서버/클라이언트 모드별 트랜스폼 동기화 처리
    if (m_Driver->IsServer())
    {
        UpdateServerSync(registry, dt);
    }
    else if (m_Driver->IsClient())
    {
        UpdateClientInterpolation(registry, dt);
    }
}

void NetworkSystem::UpdateServerSync(entt::registry& registry, f32 dt)
{
    auto view = registry.view<NetworkIdentityComponent, TransformComponent, NetworkTransformComponent>();

    for (auto entity : view)
    {
        if (!IsComponentEnabled<NetworkIdentityComponent, NetworkTransformComponent>(registry, entity)) continue;
        auto& netId = view.get<NetworkIdentityComponent>(entity);
        auto& trans = view.get<TransformComponent>(entity);
        auto& netTrans = view.get<NetworkTransformComponent>(entity);

        if (netId.NetworkId == Network::InvalidNetId || netId.IsServerOnly) continue;

        netTrans.SyncAccumulator += dt;
        float syncInterval = (netTrans.SyncRate > 0.0f) ? (1.0f / netTrans.SyncRate) : 0.05f;
        netTrans.SnapshotInterval = syncInterval;

        if (netTrans.SyncAccumulator >= syncInterval)
        {
            glm::vec3 velocity{ 0.0f };
            if (netTrans.HasInitialState && netTrans.SyncAccumulator > 0.0f)
            {
                velocity = (trans.position - netTrans.LastSentPosition) / netTrans.SyncAccumulator;
            }

            netTrans.SyncAccumulator = 0.0f;

            // 더티 체크 (위치 또는 회전이 임계치 이상 변경되었는가?)
            bool posDirty = netTrans.SyncPosition && (glm::distance(trans.position, netTrans.LastSentPosition) >= netTrans.PositionThreshold);
            bool rotDirty = netTrans.SyncRotation && (glm::length(trans.rotation - netTrans.LastSentRotation) >= netTrans.RotationThreshold);

            if (posDirty || rotDirty || !netTrans.HasInitialState)
            {
                Network::PacketWriter writer(Network::EPacketId::SyncTransform);
                writer.Write<Network::NetId>(netId.NetworkId);

                // flags: bit 0 = pos dirty, bit 1 = rot dirty, bit 2 = has velocity
                std::uint8_t flags = (posDirty || !netTrans.HasInitialState ? 1 : 0) |
                                     (rotDirty || !netTrans.HasInitialState ? 2 : 0) | 4;
                writer.Write<std::uint8_t>(flags);

                writer.WriteVec3(trans.position);
                writer.WriteQuat(trans.rotation);
                writer.WriteVec3(velocity);

                m_Driver->Broadcast(writer);

                netTrans.LastSentPosition = trans.position;
                netTrans.LastSentRotation = trans.rotation;
                netTrans.LastSentVelocity = velocity;
                netTrans.HasInitialState = true;
            }
        }
    }

    // 범용 컴포넌트 DirtyMask 델타 리플리케이션
    if (!m_ComponentReplicator.GetHandlers().empty())
    {
        auto idView = registry.view<NetworkIdentityComponent>();
        for (auto entity : idView)
        {
            const auto& netId = idView.get<NetworkIdentityComponent>(entity);
            if (netId.NetworkId == Network::InvalidNetId || netId.IsServerOnly) continue;

            for (const auto& [typeHash, handler] : m_ComponentReplicator.GetHandlers())
            {
                if (!handler.writeDelta) continue;
                Network::PacketWriter writer(Network::EPacketId::SyncComponentDelta);
                writer.Write<Network::NetId>(netId.NetworkId);
                writer.Write<std::uint32_t>(typeHash);
                if (handler.writeDelta(registry, entity, netId.NetworkId, writer))
                {
                    m_Driver->Broadcast(writer);
                }
            }
        }
    }
}

void NetworkSystem::UpdateClientInterpolation(entt::registry& registry, f32 dt)
{
    auto view = registry.view<NetworkIdentityComponent, TransformComponent, NetworkTransformComponent>();
    Network::ClientId localId = m_Driver->GetLocalClientId();

    for (auto entity : view)
    {
        if (!IsComponentEnabled<NetworkIdentityComponent, NetworkTransformComponent>(registry, entity)) continue;
        auto& netId = view.get<NetworkIdentityComponent>(entity);
        auto& trans = view.get<TransformComponent>(entity);
        auto& netTrans = view.get<NetworkTransformComponent>(entity);

        // 로컬 플레이어가 직접 조작하는 엔티티는 LERP 보간을 건너뜀
        if (netId.IsLocallyControlled(localId)) continue;
        if (!netTrans.HasInitialState) continue;

        netTrans.TimeSinceLastSnapshot += dt;

        float syncInterval = (netTrans.SyncRate > 0.0f) ? (1.0f / netTrans.SyncRate) : 0.05f;
        netTrans.SnapshotInterval = syncInterval;

        glm::vec3 desiredTargetPos = netTrans.TargetPosition;

        // Dead Reckoning: 스냅샷 주기보다 지연되었을 때 속도 기반 외삽
        if (netTrans.UseDeadReckoning && netTrans.TimeSinceLastSnapshot > syncInterval)
        {
            float extrapTime = netTrans.TimeSinceLastSnapshot - syncInterval;
            extrapTime = std::min(extrapTime, netTrans.MaxExtrapolationTime);
            desiredTargetPos += netTrans.TargetVelocity * extrapTime;
        }

        // 부드러운 LERP/SLERP 추종
        float t = std::clamp(netTrans.InterpolationSpeed * dt, 0.0f, 1.0f);
        trans.position = glm::mix(trans.position, desiredTargetPos, t);
        trans.rotation = glm::slerp(trans.rotation, netTrans.TargetRotation, t);
        trans.eulerRotation = glm::degrees(glm::eulerAngles(trans.rotation));
    }
}

void NetworkSystem::HandleSyncTransform(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry)
{
    Network::NetId netId = Network::InvalidNetId;
    std::uint8_t flags = 0;
    glm::vec3 pos{ 0.0f };
    glm::quat rot = glm::identity<glm::quat>();
    glm::vec3 vel{ 0.0f };

    if (!reader.Read<Network::NetId>(netId)) return;
    if (!reader.Read<std::uint8_t>(flags)) return;
    if (!reader.ReadVec3(pos)) return;
    if (!reader.ReadQuat(rot)) return;
    if (reader.GetRemainingBytes() >= sizeof(glm::vec3))
    {
        reader.ReadVec3(vel);
    }

    entt::entity entity = FindEntityByNetId(netId);
    if (entity == entt::null || !registry.valid(entity) ||
        !IsComponentEnabled<NetworkIdentityComponent, NetworkTransformComponent>(registry, entity)) return;

    auto* trans = registry.try_get<TransformComponent>(entity);
    auto* netTrans = registry.try_get<NetworkTransformComponent>(entity);
    if (!trans || !netTrans) return;

    if (!netTrans->HasInitialState)
    {
        // 최초 수신 시에는 보간 없이 즉시 스냅(Teleport)
        trans->position = pos;
        trans->rotation = rot;
        trans->eulerRotation = glm::degrees(glm::eulerAngles(rot));

        netTrans->PreviousPosition = pos;
        netTrans->PreviousRotation = rot;
        netTrans->TargetPosition = pos;
        netTrans->TargetRotation = rot;
        netTrans->TargetVelocity = vel;
        netTrans->TimeSinceLastSnapshot = 0.0f;
        netTrans->HasInitialState = true;
    }
    else
    {
        // 텔레포트 임계치 검사: 오차가 너무 크면 즉시 스냅
        if (netTrans->TeleportThreshold > 0.0f && glm::distance(trans->position, pos) > netTrans->TeleportThreshold)
        {
            trans->position = pos;
            trans->rotation = rot;
            trans->eulerRotation = glm::degrees(glm::eulerAngles(rot));

            netTrans->PreviousPosition = pos;
            netTrans->PreviousRotation = rot;
            netTrans->TargetPosition = pos;
            netTrans->TargetRotation = rot;
            netTrans->TargetVelocity = vel;
            netTrans->TimeSinceLastSnapshot = 0.0f;
        }
        else
        {
            // 스냅샷 갱신
            netTrans->PreviousPosition = trans->position;
            netTrans->PreviousRotation = trans->rotation;
            netTrans->TargetPosition = pos;
            netTrans->TargetRotation = rot;
            netTrans->TargetVelocity = vel;
            netTrans->TimeSinceLastSnapshot = 0.0f;
        }
    }
}

void NetworkSystem::HandleRpcMessage(const Network::PacketHeader& header, Network::PacketReader& reader)
{
    Network::RpcMessage msg;
    if (!Network::NetworkRpcRegistry::DecodeRpc(reader, msg)) return;

    if (m_Driver->IsServer())
    {
        if (msg.target == Network::ERpcTarget::Server)
        {
            m_RpcRegistry.DispatchIncoming(msg, true);
        }
        else if (msg.target == Network::ERpcTarget::Multicast)
        {
            // 서버에서 로컬 실행 후 타 클라이언트로 브로드캐스트
            m_RpcRegistry.DispatchIncoming(msg, true);

            Network::PacketWriter forwardWriter(Network::EPacketId::RPCMessage);
            Network::NetworkRpcRegistry::EncodeRpc(msg, forwardWriter);
            m_Driver->Broadcast(forwardWriter, msg.senderClientId);
        }
        else if (msg.target == Network::ERpcTarget::Client)
        {
            // 클라이언트 지정 RPC를 서버가 브로드캐스트/전달
            Network::PacketWriter forwardWriter(Network::EPacketId::RPCMessage);
            Network::NetworkRpcRegistry::EncodeRpc(msg, forwardWriter);
            m_Driver->Broadcast(forwardWriter, msg.senderClientId);
        }
    }
    else if (m_Driver->IsClient())
    {
        m_RpcRegistry.DispatchIncoming(msg, false);
    }
}

bool NetworkSystem::SendRpc(const Network::RpcMessage& message, Network::ClientId targetClientId)
{
    if (!m_Driver) return false;

    // 서버가 ServerRPC를 로컬 호출하는 경우 즉시 디스패치
    if (m_Driver->IsServer() && message.target == Network::ERpcTarget::Server)
    {
        return m_RpcRegistry.DispatchIncoming(message, true);
    }

    return m_Driver->SendRpc(message, targetClientId);
}

void NetworkSystem::RegisterEntity(Network::NetId netId, entt::entity entity)
{
    if (netId != Network::InvalidNetId)
    {
        m_NetIdToEntity[netId] = entity;
    }
}

void NetworkSystem::UnregisterEntity(Network::NetId netId)
{
    m_NetIdToEntity.erase(netId);
    m_PredictionBuffers.erase(netId);
    m_ComponentReplicator.ClearEntityCache(netId);
}

entt::entity NetworkSystem::FindEntityByNetId(Network::NetId netId) const
{
    auto it = m_NetIdToEntity.find(netId);
    return (it != m_NetIdToEntity.end()) ? it->second : entt::null;
}

Network::NetId NetworkSystem::AssignNetId(entt::registry& registry, entt::entity entity, Network::ClientId ownerClientId)
{
    Network::NetId newNetId = m_NextServerNetId++;
    auto& netIdComp = registry.get_or_emplace<NetworkIdentityComponent>(entity);
    netIdComp.NetworkId = newNetId;
    netIdComp.OwnerClientId = ownerClientId;

    RegisterEntity(newNetId, entity);
    return newNetId;
}

void NetworkSystem::BroadcastSpawnEntity(entt::registry& registry, entt::entity entity, Network::ClientId targetClientId)
{
    if (!m_Driver || !m_Driver->IsServer() || !registry.valid(entity)) return;
    const auto* netId = registry.try_get<NetworkIdentityComponent>(entity);
    if (!netId || netId->NetworkId == Network::InvalidNetId || netId->IsServerOnly) return;

    vec3 pos{ 0.0f };
    quat rot = glm::identity<quat>();
    vec3 scale{ 1.0f };
    if (const auto* trans = registry.try_get<TransformComponent>(entity))
    {
        pos = trans->position;
        rot = trans->rotation;
        scale = trans->scale;
    }

    Network::PacketWriter writer(Network::EPacketId::SpawnEntity);
    writer.Write<Network::NetId>(netId->NetworkId);
    writer.Write<Network::ClientId>(netId->OwnerClientId);
    writer.WriteString(netId->PrefabUri);
    writer.WriteVec3(pos);
    writer.WriteQuat(rot);
    writer.WriteVec3(scale);

    if (targetClientId == Network::InvalidClientId)
        m_Driver->BroadcastReliable(writer);
    else
        m_Driver->SendReliableToClient(targetClientId, writer);
}

void NetworkSystem::BroadcastDestroyEntity(entt::registry& registry, Network::NetId netId)
{
    if (!m_Driver || !m_Driver->IsServer() || netId == Network::InvalidNetId) return;

    UnregisterEntity(netId);

    Network::PacketWriter writer(Network::EPacketId::DestroyEntity);
    writer.Write<Network::NetId>(netId);
    m_Driver->BroadcastReliable(writer);
}

void NetworkSystem::SendInitialSnapshotToClient(entt::registry& registry, Network::ClientId clientId)
{
    if (!m_Driver || !m_Driver->IsServer() || clientId == Network::InvalidClientId) return;

    auto view = registry.view<NetworkIdentityComponent>();
    for (auto entity : view)
    {
        const auto& netId = view.get<NetworkIdentityComponent>(entity);
        if (netId.NetworkId == Network::InvalidNetId || netId.IsServerOnly) continue;
        BroadcastSpawnEntity(registry, entity, clientId);
    }
}

void NetworkSystem::HandleSpawnEntity(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry)
{
    if (!m_Driver || !m_Driver->IsClient()) return;

    Network::NetId netId = Network::InvalidNetId;
    Network::ClientId ownerClientId = Network::ServerClientId;
    std::string prefabUri;
    vec3 pos{ 0.0f };
    quat rot = glm::identity<quat>();
    vec3 scale{ 1.0f };

    if (!reader.Read<Network::NetId>(netId) || netId == Network::InvalidNetId) return;
    if (!reader.Read<Network::ClientId>(ownerClientId)) return;
    if (!reader.ReadString(prefabUri)) return;
    if (!reader.ReadVec3(pos)) return;
    if (!reader.ReadQuat(rot)) return;
    if (!reader.ReadVec3(scale)) return;

    entt::entity existing = FindEntityByNetId(netId);
    if (existing != entt::null && registry.valid(existing))
    {
        if (auto* trans = registry.try_get<TransformComponent>(existing))
        {
            trans->position = pos;
            trans->rotation = rot;
            trans->eulerRotation = glm::degrees(glm::eulerAngles(rot));
            trans->scale = scale;
        }
        return;
    }

    entt::entity entity = entt::null;
    if (m_SpawnFactory)
        entity = m_SpawnFactory(registry, netId, ownerClientId, prefabUri, pos, rot);

    if (entity == entt::null || !registry.valid(entity))
    {
        entity = registry.create();
        auto& trans = registry.emplace<TransformComponent>(entity);
        trans.position = pos;
        trans.rotation = rot;
        trans.eulerRotation = glm::degrees(glm::eulerAngles(rot));
        trans.scale = scale;
    }

    auto& idComp = registry.get_or_emplace<NetworkIdentityComponent>(entity);
    idComp.NetworkId = netId;
    idComp.OwnerClientId = ownerClientId;
    idComp.PrefabUri = prefabUri;

    auto& netTrans = registry.get_or_emplace<NetworkTransformComponent>(entity);
    netTrans.PreviousPosition = pos;
    netTrans.PreviousRotation = rot;
    netTrans.TargetPosition = pos;
    netTrans.TargetRotation = rot;
    netTrans.HasInitialState = true;

    RegisterEntity(netId, entity);
}

void NetworkSystem::RegisterBuiltinComponentReplicators()
{
    struct HealthSnapshot
    {
        f32 maxHealth = 100.0f;
        f32 currentHealth = 100.0f;
        bool invulnerable = false;
        bool isDead = false;
    };
    auto healthCache = std::make_shared<std::unordered_map<Network::NetId, HealthSnapshot>>();

    Network::ComponentReplicationHandler healthHandler;
    healthHandler.typeName = "HealthComponent";
    healthHandler.typeHash = Network::HashComponentTypeName(healthHandler.typeName);
    healthHandler.writeDelta = [healthCache](entt::registry& reg, entt::entity entity, Network::NetId netId, Network::PacketWriter& writer) -> bool {
        const auto* hp = reg.try_get<HealthComponent>(entity);
        if (!hp) return false;

        const auto it = healthCache->find(netId);
        const bool first = (it == healthCache->end());
        std::uint8_t dirtyMask = 0;
        if (first || std::fabs(hp->maxHealth - it->second.maxHealth) > 1e-4f) dirtyMask |= 1u;
        if (first || std::fabs(hp->currentHealth - it->second.currentHealth) > 1e-4f) dirtyMask |= 2u;
        if (first || hp->invulnerable != it->second.invulnerable) dirtyMask |= 4u;
        if (first || hp->isDead != it->second.isDead) dirtyMask |= 8u;
        if (dirtyMask == 0) return false;

        writer.Write<std::uint8_t>(dirtyMask);
        if (dirtyMask & 1u) writer.Write<f32>(hp->maxHealth);
        if (dirtyMask & 2u) writer.Write<f32>(hp->currentHealth);
        if (dirtyMask & 4u) writer.Write<std::uint8_t>(hp->invulnerable ? 1 : 0);
        if (dirtyMask & 8u) writer.Write<std::uint8_t>(hp->isDead ? 1 : 0);

        (*healthCache)[netId] = { hp->maxHealth, hp->currentHealth, hp->invulnerable, hp->isDead };
        return true;
    };
    healthHandler.readDelta = [](entt::registry& reg, entt::entity entity, Network::PacketReader& reader) -> bool {
        std::uint8_t dirtyMask = 0;
        if (!reader.Read<std::uint8_t>(dirtyMask)) return false;

        auto& hp = reg.get_or_emplace<HealthComponent>(entity);
        if (dirtyMask & 1u) { if (!reader.Read<f32>(hp.maxHealth)) return false; }
        if (dirtyMask & 2u) { if (!reader.Read<f32>(hp.currentHealth)) return false; }
        if (dirtyMask & 4u) { std::uint8_t v = 0; if (!reader.Read<std::uint8_t>(v)) return false; hp.invulnerable = (v != 0); }
        if (dirtyMask & 8u) { std::uint8_t v = 0; if (!reader.Read<std::uint8_t>(v)) return false; hp.isDead = (v != 0); }
        return true;
    };
    healthHandler.clearCache = [healthCache](Network::NetId netId) { healthCache->erase(netId); };

    m_ComponentReplicator.RegisterHandler(std::move(healthHandler));
}

void NetworkSystem::HandleSyncComponentDelta(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry)
{
    if (!m_Driver || !m_Driver->IsClient()) return;

    Network::NetId netId = Network::InvalidNetId;
    std::uint32_t typeHash = 0;
    if (!reader.Read<Network::NetId>(netId) || !reader.Read<std::uint32_t>(typeHash)) return;

    const auto* handler = m_ComponentReplicator.FindHandler(typeHash);
    if (!handler || !handler->readDelta) return;

    const entt::entity entity = FindEntityByNetId(netId);
    if (entity == entt::null || !registry.valid(entity)) return;

    handler->readDelta(registry, entity, reader);
}

std::uint32_t NetworkSystem::SubmitPredictedMoveInput(entt::registry& registry, entt::entity entity, const vec3& moveDelta, f32 dt)
{
    if (!m_Driver || !m_Driver->IsClient() || !registry.valid(entity)) return 0;
    const auto* netId = registry.try_get<NetworkIdentityComponent>(entity);
    auto* trans = registry.try_get<TransformComponent>(entity);
    if (!netId || !trans || netId->NetworkId == Network::InvalidNetId) return 0;

    // 1. 로컬 즉시 예측 적용
    trans->position += moveDelta;

    const std::uint32_t seq = m_NextInputSequence++;
    if (m_NextInputSequence == 0) m_NextInputSequence = 1;

    Network::NetworkTransformSnapshot predicted{};
    predicted.position = trans->position;
    predicted.rotation = trans->rotation;
    predicted.velocity = dt > 1e-5f ? (moveDelta / dt) : vec3{ 0.0f };

    auto [it, inserted] = m_PredictionBuffers.try_emplace(
        netId->NetworkId, 128, 0.05f, &Network::ComputeTransformPositionError);
    it->second.RecordInput(seq, NetworkMoveInput{ moveDelta, dt }, predicted);

    // 2. 서버로 입력 시퀀스 송신
    Network::PacketWriter writer(Network::EPacketId::ClientMoveInput);
    writer.Write<Network::NetId>(netId->NetworkId);
    writer.Write<std::uint32_t>(seq);
    writer.WriteVec3(moveDelta);
    writer.Write<f32>(dt);
    m_Driver->SendToServer(writer);
    return seq;
}

std::size_t NetworkSystem::GetPredictionPendingCount(Network::NetId netId) const
{
    const auto it = m_PredictionBuffers.find(netId);
    return it != m_PredictionBuffers.end() ? it->second.GetPendingCount() : 0;
}

void NetworkSystem::HandleClientMoveInput(const Network::PacketHeader& header, Network::PacketReader& reader,
    entt::registry& registry, const Network::NetworkAddress& sender)
{
    if (!m_Driver || !m_Driver->IsServer()) return;

    Network::NetId netId = Network::InvalidNetId;
    std::uint32_t seq = 0;
    vec3 moveDelta{ 0.0f };
    f32 dt = 0.0f;
    if (!reader.Read<Network::NetId>(netId) || !reader.Read<std::uint32_t>(seq) ||
        !reader.ReadVec3(moveDelta) || !reader.Read<f32>(dt))
        return;

    const entt::entity entity = FindEntityByNetId(netId);
    if (entity == entt::null || !registry.valid(entity)) return;

    const auto* idComp = registry.try_get<NetworkIdentityComponent>(entity);
    auto* trans = registry.try_get<TransformComponent>(entity);
    if (!idComp || !trans) return;

    // 서버 권위 위치 갱신
    trans->position += moveDelta;

    // 처리된 시퀀스 + 권위 스냅샷 회신
    Network::PacketWriter snapWriter(Network::EPacketId::ServerMoveSnapshot);
    snapWriter.Write<Network::NetId>(netId);
    snapWriter.Write<std::uint32_t>(seq);
    snapWriter.WriteVec3(trans->position);
    snapWriter.WriteQuat(trans->rotation);
    if (idComp->OwnerClientId != Network::ServerClientId)
        m_Driver->SendToClient(idComp->OwnerClientId, snapWriter);
    else
        m_Driver->Broadcast(snapWriter);
}

void NetworkSystem::HandleServerMoveSnapshot(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry)
{
    if (!m_Driver || !m_Driver->IsClient()) return;

    Network::NetId netId = Network::InvalidNetId;
    std::uint32_t processedSeq = 0;
    vec3 serverPos{ 0.0f };
    quat serverRot = glm::identity<quat>();
    if (!reader.Read<Network::NetId>(netId) || !reader.Read<std::uint32_t>(processedSeq) ||
        !reader.ReadVec3(serverPos) || !reader.ReadQuat(serverRot))
        return;

    const entt::entity entity = FindEntityByNetId(netId);
    if (entity == entt::null || !registry.valid(entity)) return;
    auto* trans = registry.try_get<TransformComponent>(entity);
    if (!trans) return;

    auto it = m_PredictionBuffers.find(netId);
    if (it == m_PredictionBuffers.end())
    {
        trans->position = serverPos;
        trans->rotation = serverRot;
        trans->eulerRotation = glm::degrees(glm::eulerAngles(serverRot));
        return;
    }

    Network::NetworkTransformSnapshot authSnap{};
    authSnap.position = serverPos;
    authSnap.rotation = serverRot;

    const auto result = it->second.Reconcile(processedSeq, authSnap,
        [](Network::NetworkTransformSnapshot& state, const NetworkMoveInput& input) {
            state.position += input.moveDelta;
        });

    if (!result.stale && result.corrected)
    {
        trans->position = result.state.position;
        trans->rotation = result.state.rotation;
        trans->eulerRotation = glm::degrees(glm::eulerAngles(result.state.rotation));
    }
}

bool NetworkSystem::AreAllLobbyPlayersReady() const
{
    if (m_LobbyPlayers.empty()) return false;
    return std::all_of(m_LobbyPlayers.begin(), m_LobbyPlayers.end(),
        [](const NetworkLobbyPlayer& p) { return p.isReady; });
}

void NetworkSystem::SetLobbyPlayerReady(bool ready)
{
    if (!m_Driver) return;
    if (m_Driver->IsClient())
    {
        Network::PacketWriter writer(Network::EPacketId::LobbySetReady);
        writer.Write<Network::ClientId>(m_Driver->GetLocalClientId());
        writer.Write<std::uint8_t>(ready ? 1 : 0);
        m_Driver->SendReliableToServer(writer);
    }
    else if (m_Driver->IsServer())
    {
        AddOrUpdateLobbyPlayer(Network::ServerClientId, "Host", ready);
    }
}

void NetworkSystem::AddOrUpdateLobbyPlayer(Network::ClientId clientId, const std::string& displayName, bool ready)
{
    const auto it = std::find_if(m_LobbyPlayers.begin(), m_LobbyPlayers.end(),
        [clientId](const NetworkLobbyPlayer& p) { return p.clientId == clientId; });
    if (it != m_LobbyPlayers.end())
    {
        if (!displayName.empty()) it->displayName = displayName;
        it->isReady = ready;
    }
    else
    {
        m_LobbyPlayers.push_back({ clientId, displayName, ready });
    }

    if (m_Driver && m_Driver->IsServer())
        BroadcastLobbyState();
    if (m_OnLobbyStateChanged)
        m_OnLobbyStateChanged(m_LobbyPlayers);
}

void NetworkSystem::RemoveLobbyPlayer(Network::ClientId clientId)
{
    const auto prevSize = m_LobbyPlayers.size();
    m_LobbyPlayers.erase(
        std::remove_if(m_LobbyPlayers.begin(), m_LobbyPlayers.end(),
            [clientId](const NetworkLobbyPlayer& p) { return p.clientId == clientId; }),
        m_LobbyPlayers.end());

    if (m_LobbyPlayers.size() != prevSize)
    {
        if (m_Driver && m_Driver->IsServer())
            BroadcastLobbyState();
        if (m_OnLobbyStateChanged)
            m_OnLobbyStateChanged(m_LobbyPlayers);
    }
}

void NetworkSystem::BroadcastLobbyState()
{
    if (!m_Driver || !m_Driver->IsServer()) return;

    Network::PacketWriter writer(Network::EPacketId::LobbyState);
    writer.Write<std::uint16_t>(static_cast<std::uint16_t>(m_LobbyPlayers.size()));
    for (const auto& player : m_LobbyPlayers)
    {
        writer.Write<Network::ClientId>(player.clientId);
        writer.WriteString(player.displayName);
        writer.Write<std::uint8_t>(player.isReady ? 1 : 0);
    }
    m_Driver->BroadcastReliable(writer);
}

void NetworkSystem::BroadcastSceneChange(const std::string& sceneUri)
{
    if (!m_Driver || !m_Driver->IsServer() || sceneUri.empty()) return;

    Network::PacketWriter writer(Network::EPacketId::LobbySceneChange);
    writer.WriteString(sceneUri);
    m_Driver->BroadcastReliable(writer);

    if (m_OnSceneChangeRequested)
        m_OnSceneChangeRequested(sceneUri);
}

void NetworkSystem::HandleLobbySetReady(const Network::PacketHeader& header, Network::PacketReader& reader)
{
    if (!m_Driver || !m_Driver->IsServer()) return;
    Network::ClientId clientId = Network::InvalidClientId;
    std::uint8_t readyFlag = 0;
    if (!reader.Read<Network::ClientId>(clientId) || !reader.Read<std::uint8_t>(readyFlag)) return;
    AddOrUpdateLobbyPlayer(clientId, "", readyFlag != 0);
}

void NetworkSystem::HandleLobbyState(const Network::PacketHeader& header, Network::PacketReader& reader)
{
    if (!m_Driver || !m_Driver->IsClient()) return;
    std::uint16_t count = 0;
    if (!reader.Read<std::uint16_t>(count)) return;

    std::vector<NetworkLobbyPlayer> updated;
    updated.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i)
    {
        NetworkLobbyPlayer player;
        std::uint8_t readyFlag = 0;
        if (!reader.Read<Network::ClientId>(player.clientId) ||
            !reader.ReadString(player.displayName) ||
            !reader.Read<std::uint8_t>(readyFlag))
            return;
        player.isReady = (readyFlag != 0);
        updated.push_back(std::move(player));
    }

    m_LobbyPlayers = std::move(updated);
    if (m_OnLobbyStateChanged)
        m_OnLobbyStateChanged(m_LobbyPlayers);
}

void NetworkSystem::HandleLobbySceneChange(const Network::PacketHeader& header, Network::PacketReader& reader)
{
    if (!m_Driver || !m_Driver->IsClient()) return;
    std::string sceneUri;
    if (!reader.ReadString(sceneUri) || sceneUri.empty()) return;

    if (m_OnSceneChangeRequested)
        m_OnSceneChangeRequested(sceneUri);
}

void NetworkSystem::HandleDestroyEntity(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry)
{
    if (!m_Driver || !m_Driver->IsClient()) return;

    Network::NetId netId = Network::InvalidNetId;
    if (!reader.Read<Network::NetId>(netId) || netId == Network::InvalidNetId) return;

    entt::entity entity = FindEntityByNetId(netId);
    UnregisterEntity(netId);
    if (entity != entt::null && registry.valid(entity))
    {
        registry.destroy(entity);
    }
}

END
