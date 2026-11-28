#pragma once

#include "NativeScriptRegistry.h"
#include "System.h"
#include "TriggerEvent.h"

namespace Engine
{
    class ENGINE_API NativeScriptSystem final : public ISystem
    {
    public:
        static NativeScriptSystem* Create() { return new NativeScriptSystem(); }
        void OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt) override;

        static void DispatchTrigger(Scene& scene, entt::entity self, entt::entity other, ETriggerEventType type);
        static void OnComponentRemoved(entt::registry& world, entt::entity entity);
        static void StopScene(Scene& scene);

    private:
        friend class NativeScriptRegistry;
        static void StopInstance(ScriptableEntity* instance);
        struct Execution
        {
            NativeScriptRegistry::InstanceSlot registered;
            std::shared_ptr<ScriptableEntity> legacy;

            ScriptableEntity* Get() const { return registered ? registered->get() : legacy.get(); }
        };

        static Execution GetOrCreate(Scene& scene, entt::entity entity);
    };
}
