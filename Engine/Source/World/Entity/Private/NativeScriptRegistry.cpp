#include "NativeScriptRegistry.h"
#include "NativeScriptSystem.h"
#include "ScriptableEntity.h"
#include "Logger.h"
#include "NativeScriptComponent.h"
#include "ReflectionRegistry.h"
#include <archive/JsonArchive.h>
#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <map>

namespace
{
    using Registry = Engine::NativeScriptRegistry;

    class TriggerProbe final : public Engine::ScriptableEntity
    {
        void OnTriggerEnter(entt::entity) override
        {
            BAM_LOG(Info, "Engine", "NativeScript", "TriggerProbe received OnTriggerEnter");
        }
    };

    Engine::ScriptableEntity* CreateTriggerProbe() { return new TriggerProbe(); }

    struct Registration
    {
        Registry::Factory factory;
        std::vector<std::weak_ptr<std::unique_ptr<Engine::ScriptableEntity>>> instances;
        Registry::SettingsFactory settingsFactory;
    };

    std::map<std::string, Registration>& Factories()
    {
        static std::map<std::string, Registration> factories{
            { "engine.TriggerProbe", { &CreateTriggerProbe, {}, {} } }
        };
        return factories;
    }
}

bool Engine::NativeScriptRegistry::Register(const std::string& id, Factory factory, SettingsFactory settingsFactory)
{
    return !id.empty() && id.find('/') == std::string::npos && factory &&
        Factories().try_emplace(id, Registration{ factory, {}, settingsFactory }).second;
}

Engine::NativeScriptRegistry::SettingsObject Engine::NativeScriptRegistry::CreateSettings(const std::string& id)
{
    const auto it = Factories().find(id);
    return it == Factories().end() || !it->second.settingsFactory ? SettingsObject{} : it->second.settingsFactory();
}

bool Engine::NativeScriptRegistry::ReadSettings(const NativeScriptComponent& script, const reflection::ObjectView& settings)
{
    if (!ReflectionRegistry::IsCreated() || !settings.IsValid() || settings.IsReadOnly()) return false;
    const auto& reflection = ReflectionRegistry::Get();
    const auto& registry = reflection.GetRegistry();
    const auto* type = registry.FindType(settings.GetCppType());
    if (!type) return false;

    const auto saved = script.settingsByType.find(script.scriptTypeId);
    if (saved == script.settingsByType.end())
    {
        for (const auto& property : type->Properties)
        {
            if (property.GetValueCppType() != typeid(float) || !property.CanWrite()) continue;
            const auto legacy = script.floatSettings.find(script.scriptTypeId + "/" + property.Name);
            if (legacy != script.floatSettings.end() &&
                property.TryWriteValue(settings, reflection::ValueView::From(legacy->second)) !=
                    reflection::PropertyAccessError::None)
                return false;
        }
        return true;
    }

    archive::JsonArchive reader;
    if (!reader.Parse(saved->second)) return false;
    bool unused = false;
    return static_cast<bool>(reader.ReadObject("Settings", unused, [&](archive::IArchive& data, bool&)
    {
        return archive_reflection::detail::ReadProperties(data, *type, settings, &registry, &reflection.GetPropertyCodecs());
    }));
}

bool Engine::NativeScriptRegistry::WriteSettings(const reflection::ObjectView& settings, std::string& json)
{
    if (!ReflectionRegistry::IsCreated() || !settings.IsValid()) return false;
    const auto& reflection = ReflectionRegistry::Get();
    const auto& registry = reflection.GetRegistry();
    const auto* type = registry.FindType(settings.GetCppType());
    if (!type) return false;

    archive::JsonArchive writer;
    return archive_reflection::WriteObject(writer, "Settings", *type, settings, &registry, &reflection.GetPropertyCodecs()) &&
        writer.ToJson(json);
}

bool Engine::NativeScriptRegistry::Unregister(const std::string& id, Factory factory)
{
    auto& factories = Factories();
    const auto it = factories.find(id);
    if (it == factories.end() || it->second.factory != factory) return false;
    auto registration = factories.extract(it);
    for (const auto& instance : registration.mapped().instances)
    {
        if (auto slot = instance.lock())
        {
            auto script = std::move(*slot);
            NativeScriptSystem::StopInstance(script.get());
        }
    }
    return true;
}

std::vector<std::string> Engine::NativeScriptRegistry::GetRegisteredIds()
{
    std::vector<std::string> ids;
    ids.reserve(Factories().size());
    for (const auto& registration : Factories())
        ids.push_back(registration.first);
    return ids;
}

Engine::NativeScriptRegistry::InstanceSlot Engine::NativeScriptRegistry::Create(const std::string& id)
{
    const auto it = Factories().find(id);
    if (it == Factories().end()) return {};
    auto slot = std::make_shared<std::unique_ptr<ScriptableEntity>>();
    auto& registration = it->second;
    std::erase_if(registration.instances, [](const auto& instance) { return instance.expired(); });
    registration.instances.push_back(slot);
    slot->reset(registration.factory());
    return slot;
}
