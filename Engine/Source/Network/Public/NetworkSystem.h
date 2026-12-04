#pragma once

#include "System.h"
#include "NetworkDriver.h"
#include "NetworkIdentityComponent.h"
#include "NetworkTransformComponent.h"
#include "NetworkRpc.h"
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

BEGIN(Engine)

class ENGINE_API NetworkSystem : public ISystem
{
private:
    NetworkSystem() = default;
    virtual ~NetworkSystem() override = default;
    EResult Initialize(void* arg = nullptr);

public:
    static NetworkSystem* Create(void* arg = nullptr);
    static NetworkSystem* GetActive() noexcept { return s_ActiveInstance; }
    virtual void Free() override;

public:
    virtual void OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt) override;
    virtual uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::Gameplay); }

    // 네트워크 드라이버 접근자
    Network::NetworkDriver& GetDriver() { return *m_Driver; }
    const Network::NetworkDriver& GetDriver() const { return *m_Driver; }

    // RPC 레지스트리 접근자 및 RPC 송신
    Network::NetworkRpcRegistry& GetRpcRegistry() { return m_RpcRegistry; }
    const Network::NetworkRpcRegistry& GetRpcRegistry() const { return m_RpcRegistry; }
    bool SendRpc(const Network::RpcMessage& message, Network::ClientId targetClientId = Network::InvalidClientId);

    // NetId <-> entt::entity 등록 및 조회
    void RegisterEntity(Network::NetId netId, entt::entity entity);
    void UnregisterEntity(Network::NetId netId);
    entt::entity FindEntityByNetId(Network::NetId netId) const;

    // 서버 전용: 엔티티에 고유 NetId 자동 발급
    Network::NetId AssignNetId(entt::registry& registry, entt::entity entity, Network::ClientId ownerClientId = Network::ServerClientId);

    // 엔티티 스폰/파괴 리플리케이션 및 신규 접속 초기 스냅샷
    using SpawnFactoryCallback = std::function<entt::entity(entt::registry&, Network::NetId, Network::ClientId, const std::string&, const vec3&, const quat&)>;
    void SetSpawnFactory(SpawnFactoryCallback factory) { m_SpawnFactory = std::move(factory); }
    void BroadcastSpawnEntity(entt::registry& registry, entt::entity entity, Network::ClientId targetClientId = Network::InvalidClientId);
    void BroadcastDestroyEntity(entt::registry& registry, Network::NetId netId);
    void SendInitialSnapshotToClient(entt::registry& registry, Network::ClientId clientId);

private:
    void RegisterNetworkHandlers(entt::registry& registry);
    void UpdateServerSync(entt::registry& registry, f32 dt);
    void UpdateClientInterpolation(entt::registry& registry, f32 dt);

    void HandleSpawnEntity(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry);
    void HandleDestroyEntity(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry);
    void HandleSyncTransform(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry);
    void HandleRpcMessage(const Network::PacketHeader& header, Network::PacketReader& reader);

private:
    std::unique_ptr<Network::NetworkDriver> m_Driver;
    Network::NetworkRpcRegistry m_RpcRegistry;
    std::unordered_map<Network::NetId, entt::entity> m_NetIdToEntity;
    Network::NetId m_NextServerNetId = 1;
    SpawnFactoryCallback m_SpawnFactory;
    static NetworkSystem* s_ActiveInstance;
};

END
