#pragma once

#include "ComponentAnnotations.h"
#include "ScriptableEntity.h"
#include "NativeScriptRegistry.h"
#include <memory>
#include <functional>
#include <string>
#include <type_traits>
#include <unordered_map>

namespace Engine
{
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_NATIVE_SCRIPT"), CATEGORY("CATEGORY_CORE"))
    struct NativeScriptComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_NATIVE_SCRIPT_TYPE_ID"), CATEGORY("CATEGORY_SCRIPT_BINDING"))
        std::string scriptTypeId;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_LUA_SCRIPT_FILE"), CATEGORY("CATEGORY_SCRIPT_BINDING"))
        std::string luaScriptFile;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_CSHARP_SCRIPT_FILE"), CATEGORY("CATEGORY_SCRIPT_BINDING"))
        std::string csharpScriptFile;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool enabled = true;
        static constexpr auto ComponentEnableMember = &NativeScriptComponent::enabled;

        PROPERTY(ALLOW_MISSING, VISIBLE(false))
        std::unordered_map<std::string, float> floatSettings;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_SETTINGS"), CATEGORY("CATEGORY_SCRIPT_BINDING"))
        std::unordered_map<std::string, std::string> settingsByType;

        std::shared_ptr<ScriptableEntity> Instance;
        std::function<std::unique_ptr<ScriptableEntity>()> InstantiateScript;
        NativeScriptRegistry::InstanceSlot registeredInstance;
        std::string instantiatedTypeId;

        NativeScriptComponent() = default;
        NativeScriptComponent(const NativeScriptComponent& other)
            : scriptTypeId(other.scriptTypeId), luaScriptFile(other.luaScriptFile), csharpScriptFile(other.csharpScriptFile),
              enabled(other.enabled), floatSettings(other.floatSettings),
              settingsByType(other.settingsByType),
              InstantiateScript(other.InstantiateScript)
        {
        }
        NativeScriptComponent& operator=(const NativeScriptComponent& other)
        {
            if (this != &other)
                *this = NativeScriptComponent(other);
            return *this;
        }
        NativeScriptComponent(NativeScriptComponent&&) = default;
        NativeScriptComponent& operator=(NativeScriptComponent&&) = default;

        template<typename T>
        void Bind()
        {
            static_assert(std::is_base_of_v<ScriptableEntity, T>, "T must derive from ScriptableEntity");
            InstantiateScript = []() { return std::make_unique<T>(); };
        }
    };
}
