#pragma once

#include "Engine_API.h"
#include <entt/entity/entity.hpp>

namespace Engine
{
class Scene;

class ENGINE_API ScriptableEntity
{
    friend class NativeScriptSystem;
    friend struct NativeScriptComponent;
public:
    virtual ~ScriptableEntity() = default;

    virtual void OnCreate() {}
    // Cleanup hook. Registry structure must stay unchanged while components are being removed.
    virtual void OnDestroy() {}
    virtual void OnUpdate(float dt) {}
    virtual void OnTriggerEnter(entt::entity other) {}
    virtual void OnTriggerStay(entt::entity other) {}
    virtual void OnTriggerExit(entt::entity other) {}

public:
    entt::entity GetEntityHandle() const { return m_Entity; }
    Scene* GetScene() const { return m_Scene; }

private:
    entt::entity m_Entity = entt::null;
    Scene* m_Scene = nullptr;
    bool m_Destroyed = false;
};
}
