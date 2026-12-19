#include "EntityPool.h"
#include "Scene.h"
#include "FlagComponent.h"

#include <utility>

namespace Engine
{
    EntityPool::EntityPool(Scene* scene, FactoryFn onCreate, ResetFn onAcquire, ResetFn onRelease)
        : m_OnCreate(std::move(onCreate))
        , m_OnAcquire(std::move(onAcquire))
        , m_OnRelease(std::move(onRelease))
    {
        BindScene(scene);
    }

    EntityPool::~EntityPool()
    {
        Clear();
    }

    EntityPool::EntityPool(EntityPool&& other) noexcept
        : m_SceneHandle(std::exchange(other.m_SceneHandle, SceneHandle{}))
        , m_OnCreate(std::move(other.m_OnCreate))
        , m_OnAcquire(std::move(other.m_OnAcquire))
        , m_OnRelease(std::move(other.m_OnRelease))
        , m_Inactive(std::move(other.m_Inactive))
        , m_Active(std::move(other.m_Active))
    {
    }

    EntityPool& EntityPool::operator=(EntityPool&& other) noexcept
    {
        if (this == &other)
        {
            return *this;
        }

        Clear();

        m_SceneHandle = std::exchange(other.m_SceneHandle, SceneHandle{});
        m_OnCreate = std::move(other.m_OnCreate);
        m_OnAcquire = std::move(other.m_OnAcquire);
        m_OnRelease = std::move(other.m_OnRelease);
        m_Inactive = std::move(other.m_Inactive);
        m_Active = std::move(other.m_Active);
        return *this;
    }

    void EntityPool::BindScene(Scene* scene)
    {
        const SceneHandle newHandle = scene ? scene->GetSceneHandle() : SceneHandle{};
        if (m_SceneHandle == newHandle && (scene == nullptr || IsSceneValid()))
        {
            return;
        }

        Clear();
        m_SceneHandle = newHandle;
    }

    bool EntityPool::IsSceneValid() const noexcept
    {
        return SceneHandleRegistry::ResolveScene(m_SceneHandle) != nullptr;
    }

    Entity EntityPool::ResolveValidEntity(Entity entry) const
    {
        Scene* scene = GetScene();
        if (!scene || entry.GetSceneHandle() != m_SceneHandle || !scene->IsValidEntity(entry))
        {
            return Entity::Null();
        }
        return entry;
    }

    void EntityPool::SetEntityActiveState(entt::entity handle, bool active) const
    {
        Scene* scene = GetScene();
        if (!scene || !scene->GetRegistry().valid(handle))
        {
            return;
        }

        auto& flag = scene->GetRegistry().get_or_emplace<FlagComponent>(handle);
        flag.SetActive(active);
        flag.SetVisible(active);
        flag.effectiveFlags = flag.flags;
    }

    Entity EntityPool::CreatePooledEntity()
    {
        Scene* scene = GetScene();
        if (!scene)
        {
            return Entity::Null();
        }

        const Entity entity = m_OnCreate ? m_OnCreate(*scene) : scene->CreateEntity();
        if (!scene->IsValidEntity(entity))
        {
            return Entity::Null();
        }

        return entity;
    }

    std::size_t EntityPool::Prewarm(std::size_t count)
    {
        if (!IsSceneValid() || count == 0)
        {
            return 0;
        }

        PruneInvalid();
        const std::size_t currentTotal = m_Active.size() + m_Inactive.size();
        if (currentTotal >= count)
        {
            return 0;
        }

        const std::size_t toCreate = count - currentTotal;
        m_Inactive.reserve(m_Inactive.size() + toCreate);

        std::size_t created = 0;
        for (std::size_t i = 0; i < toCreate; ++i)
        {
            const Entity entity = CreatePooledEntity();
            if (!entity)
            {
                break;
            }

            SetEntityActiveState(entity.GetEntityHandle(), false);
            m_Inactive.push_back(entity);
            ++created;
        }

        return created;
    }

    Entity EntityPool::Acquire()
    {
        if (!IsSceneValid())
        {
            m_Inactive.clear();
            m_Active.clear();
            return Entity::Null();
        }

        Entity entity = Entity::Null();
        while (!m_Inactive.empty())
        {
            const Entity entry = m_Inactive.back();
            m_Inactive.pop_back();

            entity = ResolveValidEntity(entry);
            if (entity)
            {
                break;
            }
        }

        if (!entity)
        {
            entity = CreatePooledEntity();
            if (!entity)
            {
                return Entity::Null();
            }
        }

        const entt::entity handle = entity.GetEntityHandle();
        SetEntityActiveState(handle, true);
        m_Active.insert_or_assign(handle, entity);

        if (m_OnAcquire)
        {
            m_OnAcquire(entity);
        }

        return entity;
    }

    bool EntityPool::Release(Entity entity)
    {
        Scene* scene = GetScene();
        if (!scene || entity.GetSceneHandle() != m_SceneHandle)
        {
            return false;
        }

        const entt::entity handle = entity.GetEntityHandle();
        if (!scene->IsValidEntity(entity))
        {
            m_Active.erase(handle);
            return false;
        }

        const auto activeIt = m_Active.find(handle);
        if (activeIt == m_Active.end())
        {
            return false;
        }

        m_Active.erase(activeIt);

        if (m_OnRelease)
        {
            m_OnRelease(entity);
        }

        // 사용자 리셋 콜백 내부에서 엔티티나 씬이 파괴되었을 수 있으므로 재검증합니다.
        scene = GetScene();
        if (!scene || !scene->IsValidEntity(entity))
        {
            return false;
        }

        SetEntityActiveState(handle, false);
        m_Inactive.push_back(entity);
        return true;
    }

    bool EntityPool::Release(entt::entity handle)
    {
        Scene* scene = GetScene();
        if (!scene || handle == entt::null)
        {
            return false;
        }

        return Release(scene->FindEntity(handle));
    }

    void EntityPool::Clear()
    {
        if (Scene* scene = GetScene())
        {
            for (const auto& [handle, entry] : m_Active)
            {
                if (const Entity entity = ResolveValidEntity(entry))
                {
                    (void)scene->DestroyEntity(entity);
                }
            }

            for (const Entity entry : m_Inactive)
            {
                if (const Entity entity = ResolveValidEntity(entry))
                {
                    (void)scene->DestroyEntity(entity);
                }
            }
        }

        m_Active.clear();
        m_Inactive.clear();
    }

    std::size_t EntityPool::PruneInvalid()
    {
        if (!IsSceneValid())
        {
            const std::size_t removed = m_Active.size() + m_Inactive.size();
            m_Active.clear();
            m_Inactive.clear();
            return removed;
        }

        std::size_t removed = 0;

        for (auto it = m_Active.begin(); it != m_Active.end();)
        {
            if (!ResolveValidEntity(it->second))
            {
                it = m_Active.erase(it);
                ++removed;
            }
            else
            {
                ++it;
            }
        }

        std::erase_if(m_Inactive, [this, &removed](const Entity entry) {
            if (!ResolveValidEntity(entry))
            {
                ++removed;
                return true;
            }
            return false;
        });

        return removed;
    }

    std::size_t EntityPool::GetActiveCount() const
    {
        if (!IsSceneValid())
        {
            return 0;
        }

        std::size_t count = 0;
        for (const auto& [handle, entry] : m_Active)
        {
            if (ResolveValidEntity(entry))
            {
                ++count;
            }
        }
        return count;
    }

    std::size_t EntityPool::GetAvailableCount() const
    {
        if (!IsSceneValid())
        {
            return 0;
        }

        std::size_t count = 0;
        for (const Entity entry : m_Inactive)
        {
            if (ResolveValidEntity(entry))
            {
                ++count;
            }
        }
        return count;
    }

    std::size_t EntityPool::GetTotalCount() const
    {
        return GetActiveCount() + GetAvailableCount();
    }

    bool EntityPool::IsInUse(entt::entity handle) const
    {
        if (!IsSceneValid() || handle == entt::null)
        {
            return false;
        }

        const auto it = m_Active.find(handle);
        return it != m_Active.end() && ResolveValidEntity(it->second).IsValid();
    }
}
