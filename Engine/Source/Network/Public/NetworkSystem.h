#pragma once

#include "System.h"
#include "NetworkDriver.h"
#include "NetworkIdentityComponent.h"
#include "NetworkTransformComponent.h"
#include "NetworkComponentReplication.h"
#include "NetworkPrediction.h"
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
    virtual void OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt) override;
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

    // 범용 컴포넌트 델타 리플리케이터 접근자
    Network::NetworkComponentReplicator& GetComponentReplicator() { return m_ComponentReplicator; }
    const Network::NetworkComponentReplicator& GetComponentReplicator() const { return m_ComponentReplicator; }

    // 클라이언트 예측용 이동 입력 구조체
    struct NetworkMoveInput
    {
        vec3 moveDelta{ 0.0f };
        f32 dt = 0.0f;
    };

    // 클라이언트 예측 이동 입력 제출 (로컬 즉시 적용 + 서버 전송 + 예측 버퍼 기록)
    std::uint32_t SubmitPredictedMoveInput(entt::registry& registry, entt::entity entity, const vec3& moveDelta, f32 dt);
    [[nodiscard]] std::size_t GetPredictionPendingCount(Network::NetId netId) const;

    // 로비 접속자 상태
    struct NetworkLobbyPlayer
    {
        Network::ClientId clientId = Network::InvalidClientId;
        std::string displayName;
        bool isReady = false;
    };

    using LobbyStateCallback = std::function<void(const std::vector<NetworkLobbyPlayer>&)>;
    using SceneChangeCallback = std::function<void(const std::string&)>;

    [[nodiscard]] const std::vector<NetworkLobbyPlayer>& GetLobbyPlayers() const { return m_LobbyPlayers; }
    [[nodiscard]] bool AreAllLobbyPlayersReady() const;
    void SetLobbyPlayerReady(bool ready);
    void AddOrUpdateLobbyPlayer(Network::ClientId clientId, const std::string& displayName, bool ready = false);
    void RemoveLobbyPlayer(Network::ClientId clientId);
    void BroadcastLobbyState();
    void BroadcastSceneChange(const std::string& sceneUri);
    void SetOnLobbyStateChanged(LobbyStateCallback cb) { m_OnLobbyStateChanged = std::move(cb); }
    void SetOnSceneChangeRequested(SceneChangeCallback cb) { m_OnSceneChangeRequested = std::move(cb); }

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
    void HandleSyncComponentDelta(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry);
    void HandleClientMoveInput(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry, const Network::NetworkAddress& sender);
    void HandleServerMoveSnapshot(const Network::PacketHeader& header, Network::PacketReader& reader, entt::registry& registry);
    void HandleLobbyState(const Network::PacketHeader& header, Network::PacketReader& reader);
    void HandleLobbySetReady(const Network::PacketHeader& header, Network::PacketReader& reader);
    void HandleLobbySceneChange(const Network::PacketHeader& header, Network::PacketReader& reader);
    void HandleRpcMessage(const Network::PacketHeader& header, Network::PacketReader& reader);
    void RegisterBuiltinComponentReplicators();

private:
    std::unique_ptr<Network::NetworkDriver> m_Driver;
    Network::NetworkRpcRegistry m_RpcRegistry;
    Network::NetworkComponentReplicator m_ComponentReplicator;
    std::unordered_map<Network::NetId, entt::entity> m_NetIdToEntity;
    using PredictionBuffer = Network::NetworkPredictionBuffer<NetworkMoveInput, Network::NetworkTransformSnapshot>;
    std::unordered_map<Network::NetId, PredictionBuffer> m_PredictionBuffers;
    std::uint32_t m_NextInputSequence = 1;
    Network::NetId m_NextServerNetId = 1;
    SpawnFactoryCallback m_SpawnFactory;
    std::vector<NetworkLobbyPlayer> m_LobbyPlayers;
    LobbyStateCallback m_OnLobbyStateChanged;
    SceneChangeCallback m_OnSceneChangeRequested;
    static NetworkSystem* s_ActiveInstance;
};

END
