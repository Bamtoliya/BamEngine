#include "NativeScriptRegistry.h"
#include "NativeScriptSystem.h"
#include "ScriptableEntity.h"
#include "Logger.h"
#include "NativeScriptComponent.h"
#include "ReflectionRegistry.h"
#include <archive/JsonArchive.h>
#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <algorithm>
#include <any>
#include <map>
#include <optional>
#include <span>
#include <typeindex>
#include <variant>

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
        std::optional<std::type_index> type; // GetEventMethods가 처음 채운다. 등록이 지워질 때 함께 사라진다.
    };

    // 이벤트 바인딩 대상이 되는 멤버 함수: EVENT_METHOD 표시, 인자 없음, 동적 호출 가능.
    bool IsEventMethod(const reflection::FunctionInfo& function)
    {
        const auto* flag = function.Metadata.Find("Event.Callable");
        const auto* on = flag ? std::get_if<bool>(flag) : nullptr;
        return on && *on && function.CanInvokeDynamic() && function.Parameters.empty();
    }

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
    if (it == Factories().end()) return SettingsObject{};
    if (it->second.settingsFactory) return it->second.settingsFactory();

    if (!ReflectionRegistry::IsCreated() || !it->second.factory) return SettingsObject{};
    std::shared_ptr<ScriptableEntity> instance(it->second.factory());
    if (!instance) return SettingsObject{};

    const std::type_index cppType(typeid(*instance));
    const auto* type = ReflectionRegistry::Get().GetRegistry().FindType(cppType);
    if (!type || type->Properties.empty()) return SettingsObject{};

    void* address = dynamic_cast<void*>(instance.get());
    if (!address) return SettingsObject{};
    return SettingsObject{ instance, reflection::ObjectView::FromRaw(address, cppType) };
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

bool Engine::NativeScriptRegistry::ApplyReflectedSettings(const NativeScriptComponent& script, ScriptableEntity& instance)
{
    if (!ReflectionRegistry::IsCreated()) return false;
    const std::type_index cppType(typeid(instance));
    const auto* type = ReflectionRegistry::Get().GetRegistry().FindType(cppType);
    if (!type || type->Properties.empty()) return false;

    void* address = dynamic_cast<void*>(&instance);
    if (!address) return false;
    return ReadSettings(script, reflection::ObjectView::FromRaw(address, cppType));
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

std::vector<std::string> Engine::NativeScriptRegistry::GetEventMethods(const std::string& id)
{
    std::vector<std::string> names;
    const auto it = Factories().find(id);
    if (it == Factories().end() || !ReflectionRegistry::IsCreated()) return names;

    auto& registration = it->second;
    if (!registration.type)
    {
        const std::unique_ptr<ScriptableEntity> probe(registration.factory());
        if (!probe) return names;
        registration.type = std::type_index(typeid(*probe));
    }
    const auto* type = ReflectionRegistry::Get().GetRegistry().FindType(*registration.type);
    if (!type) return names;

    for (const auto& function : type->Functions)
        if (IsEventMethod(function)) names.push_back(function.Name);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

bool Engine::NativeScriptRegistry::InvokeEventMethod(ScriptableEntity& script, const std::string& method)
{
    if (!ReflectionRegistry::IsCreated()) return false;
    const auto* type = ReflectionRegistry::Get().GetRegistry().FindType(std::type_index(typeid(script)));
    if (!type)
    {
        BAM_LOG(Warn, "NativeScript", "EventMethod", "Script class is not reflected; cannot call '{}'.", method);
        return false;
    }
    for (const auto& function : type->Functions)
    {
        if (function.Name != method || !IsEventMethod(function)) continue;
        // dynamic_cast<void*>는 가장 파생된 객체의 주소를 준다. 리플렉션이 이 클래스(typeid)의 멤버 함수를 등록했으므로 Owner 주소와 같다.
        const auto result = function.InvokeDynamic(dynamic_cast<void*>(&script), std::span<const std::any>{});
        if (!result.Succeeded())
            BAM_LOG(Warn, "NativeScript", "EventMethod", "Method '{}' failed: {}", method, result.Message);
        return result.Succeeded();
    }
    BAM_LOG(Warn, "NativeScript", "EventMethod", "No EVENT_METHOD '{}' on the script class.", method);
    return false;
}
