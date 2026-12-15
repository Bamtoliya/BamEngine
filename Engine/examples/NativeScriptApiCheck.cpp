#include "ScriptableEntity.h"
#include "NativeScriptRegistry.h"
#include "NativeScriptComponent.h"
#include "ConsoleRegistry.h"
#include <iostream>

namespace
{
    class TriggerScript final : public Engine::ScriptableEntity
    {
    public:
        void OnTriggerEnter(entt::entity other) override { lastTrigger = other; }
        entt::entity lastTrigger = entt::null;
    };

    Engine::ScriptableEntity* CreateTrigger() { return new TriggerScript(); }

    bool CheckDirectBinding()
    {
        Engine::NativeScriptComponent source;
        source.Bind<TriggerScript>();
        source.Instance = source.InstantiateScript();
        const auto other = static_cast<entt::entity>(7);
        source.Instance->OnTriggerEnter(other);
        if (static_cast<TriggerScript&>(*source.Instance).lastTrigger != other) return false;

        // A copied component keeps its factory and starts with a fresh script.
        Engine::NativeScriptComponent copy = source;
        if (copy.Instance || !copy.InstantiateScript) return false;
        copy.Instance = copy.InstantiateScript();
        return copy.Instance && static_cast<TriggerScript&>(*copy.Instance).lastTrigger == entt::null;
    }

    bool CheckModuleBinding()
    {
        using Registry = Engine::NativeScriptRegistry;
        const char* id = "check.Trigger";
        if (!Registry::Register(id, &CreateTrigger)) return false;
        const bool duplicateRejected = !Registry::Register(id, &CreateTrigger);
        Engine::NativeScriptComponent source;
        source.scriptTypeId = id;
        source.registeredInstance = Registry::Create(id);
        const auto& slot = source.registeredInstance;
        const Engine::NativeScriptComponent copy = source;
        const bool created = slot && *slot && !(*slot)->GetScene() && (*slot)->GetEntityHandle() == entt::null;
        const bool copied = copy.scriptTypeId == id && !copy.registeredInstance;
        const bool removed = Registry::Unregister(id, &CreateTrigger);
        return duplicateRejected && created && copied && removed && !*slot && !Registry::Create(id);
    }
}

int main()
{
    if (!CheckDirectBinding())
    {
        std::cerr << "[FAIL] Direct script binding and component copy\n";
        return 1;
    }
    if (!CheckModuleBinding())
    {
        std::cerr << "[FAIL] Script registration, instance slots and unregistration\n";
        return 1;
    }
    return 0;
}
