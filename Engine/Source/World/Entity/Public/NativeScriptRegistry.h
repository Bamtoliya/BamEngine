#pragma once

#include "Engine_API.h"
#include <reflection/ObjectView.h>
#include <memory>
#include <string>
#include <vector>

namespace Engine
{
    class ScriptableEntity;
    struct NativeScriptComponent;

    class NativeScriptRegistry
    {
    public:
        using Factory = ScriptableEntity* (*)();
        using InstanceSlot = std::shared_ptr<std::unique_ptr<ScriptableEntity>>;

        struct SettingsObject
        {
            std::shared_ptr<void> owner;
            reflection::ObjectView view;
        };
        using SettingsFactory = SettingsObject (*)();

        static ENGINE_API bool Register(const std::string& id, Factory factory, SettingsFactory settingsFactory = nullptr);
        static ENGINE_API SettingsObject CreateSettings(const std::string& id);
        static ENGINE_API bool ReadSettings(const NativeScriptComponent& script, const reflection::ObjectView& settings);
        static ENGINE_API bool WriteSettings(const reflection::ObjectView& settings, std::string& json);
        static ENGINE_API bool Unregister(const std::string& id, Factory factory);
        static ENGINE_API std::vector<std::string> GetRegisteredIds();
        static ENGINE_API InstanceSlot Create(const std::string& id);
    };
}
