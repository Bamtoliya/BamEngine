#pragma once

#include "Engine_API.h"
#include <entt/entity/entity.hpp>
#include <cstdint>
#include <unordered_map>

namespace Engine
{
    // 변환표는 호출자가 소유한다. Engine과 SDK가 같은 스레드에서 활성 범위를 공유한다.
    struct EntityIdRemapContext
    {
        const std::unordered_map<entt::entity, std::uint64_t>* EntityToPersistentId = nullptr;
        const std::unordered_map<std::uint64_t, entt::entity>* PersistentIdToEntity = nullptr;
        // 프리팹·클립보드 쓰기: 서브트리 엔티티의 IDComponent id → 프리팹 로컬 id. 없는 id(서브트리 밖)는 0으로 쓴다.
        const std::unordered_map<std::uint64_t, std::uint64_t>* PersistentIdToLocalId = nullptr;
        bool IsPrefab = false;

        ENGINE_API static void SetActiveContext(const EntityIdRemapContext* context) noexcept;
        ENGINE_API static const EntityIdRemapContext* GetActiveContext() noexcept;
    };

    struct EntityIdRemapScope
    {
        explicit EntityIdRemapScope(const EntityIdRemapContext* context) noexcept
            : m_Previous(EntityIdRemapContext::GetActiveContext())
        {
            EntityIdRemapContext::SetActiveContext(context);
        }
        ~EntityIdRemapScope() { EntityIdRemapContext::SetActiveContext(m_Previous); }
        EntityIdRemapScope(const EntityIdRemapScope&) = delete;
        EntityIdRemapScope& operator=(const EntityIdRemapScope&) = delete;

    private:
        const EntityIdRemapContext* m_Previous = nullptr;
    };
}
