#pragma once

#include "Engine_Includes.h"

BEGIN(Engine)

// 씬·프리팹 직렬화 중 엔티티 참조 코덱(entt::entity, SceneEntityReference)이 읽는 id 변환표. 한 스레드에서 EntityIdRemapScope로 켠다.
// SceneArchive.cpp와 ReflectionRegistry.cpp가 같은 정의를 쓰도록 한곳에 둔다.
struct EntityIdRemapContext
{
    const std::unordered_map<entt::entity, uint64>* EntityToPersistentId = nullptr;
    const std::unordered_map<uint64, entt::entity>* PersistentIdToEntity = nullptr;
    // 프리팹·클립보드 쓰기: 서브트리 엔티티의 IDComponent id → 프리팹 로컬 id. 없는 id(서브트리 밖)는 0으로 쓴다.
    const std::unordered_map<uint64, uint64>* PersistentIdToLocalId = nullptr;
    bool IsPrefab = false;

    static void SetActiveContext(const EntityIdRemapContext* context) noexcept { s_ActiveContext = context; }
    static const EntityIdRemapContext* GetActiveContext() noexcept { return s_ActiveContext; }

private:
    inline static thread_local const EntityIdRemapContext* s_ActiveContext = nullptr;
};

struct EntityIdRemapScope
{
    explicit EntityIdRemapScope(const EntityIdRemapContext* context) : m_Previous(EntityIdRemapContext::GetActiveContext())
    {
        EntityIdRemapContext::SetActiveContext(context);
    }
    ~EntityIdRemapScope() { EntityIdRemapContext::SetActiveContext(m_Previous); }
    EntityIdRemapScope(const EntityIdRemapScope&) = delete;
    EntityIdRemapScope& operator=(const EntityIdRemapScope&) = delete;

private:
    const EntityIdRemapContext* m_Previous = nullptr;
};

END
