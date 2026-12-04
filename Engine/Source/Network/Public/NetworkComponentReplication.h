#pragma once

#include "Engine_API.h"
#include "NetworkTypes.h"
#include "PacketStream.h"
#include <entt/entity/registry.hpp>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Engine::Network
{
    constexpr std::uint32_t HashComponentTypeName(std::string_view name) noexcept
    {
        std::uint32_t hash = 2166136261u;
        for (char c : name)
        {
            hash ^= static_cast<std::uint8_t>(c);
            hash *= 16777619u;
        }
        return hash;
    }

    struct ComponentReplicationHandler
    {
        std::string typeName;
        std::uint32_t typeHash = 0;
        // 변경된 필드가 있으면 DirtyMask와 필드를 writer에 기록하고 true 반환
        std::function<bool(entt::registry&, entt::entity, NetId, PacketWriter&)> writeDelta;
        // reader에서 DirtyMask와 필드를 읽어 엔티티 컴포넌트에 적용
        std::function<bool(entt::registry&, entt::entity, PacketReader&)> readDelta;
        // 엔티티 언등록/세션 종료 시 캐시 정리
        std::function<void(NetId)> clearCache;
    };

    class ENGINE_API NetworkComponentReplicator
    {
    public:
        void RegisterHandler(ComponentReplicationHandler handler)
        {
            if (handler.typeHash == 0 && !handler.typeName.empty())
                handler.typeHash = HashComponentTypeName(handler.typeName);
            if (handler.typeHash == 0) return;
            m_Handlers[handler.typeHash] = std::move(handler);
        }

        void UnregisterHandler(std::uint32_t typeHash) { m_Handlers.erase(typeHash); }

        const ComponentReplicationHandler* FindHandler(std::uint32_t typeHash) const
        {
            const auto it = m_Handlers.find(typeHash);
            return it != m_Handlers.end() ? &it->second : nullptr;
        }

        const std::unordered_map<std::uint32_t, ComponentReplicationHandler>& GetHandlers() const { return m_Handlers; }

        void ClearEntityCache(NetId netId)
        {
            for (auto& [hash, handler] : m_Handlers)
            {
                if (handler.clearCache) handler.clearCache(netId);
            }
        }

        void Clear() { m_Handlers.clear(); }

    private:
        std::unordered_map<std::uint32_t, ComponentReplicationHandler> m_Handlers;
    };
}
