#include "RuntimePluginInterface.h"
#include "RuntimeSystemRegistry.h"
#include "LocalizationCatalogRegistry.h"
#include "GameplayCombatSystem.h"
#include "ThirdPersonControllerSystem.h"
#include "Logger.h"

#include <string>
#include <vector>

namespace BamGameplayPlugin
{
    class BamGameplayRuntimePlugin final : public Engine::IRuntimePlugin
    {
    public:
        const char* GetPluginId() const override
        {
            return "com.bam.gameplay";
        }

        bool OnLoad(const Engine::RuntimePluginContext& context) override
        {
            const std::string ownerId = context.PluginId.empty() ? std::string(GetPluginId()) : context.PluginId;

            auto registerIfMissing = [&](std::string name,
                Engine::ERuntimeSystemSlot slot,
                Engine::int32 priority,
                std::type_index typeIndex,
                std::function<bool(Engine::SystemManager&)> factory) -> bool
            {
                if (Engine::RuntimeSystemRegistry::IsRegistered(name))
                    return true;

                Engine::RuntimeSystemRegistration reg;
                reg.Name = std::move(name);
                reg.Owner = ownerId;
                reg.Slot = slot;
                reg.Priority = priority;
                reg.TargetMask = static_cast<Engine::uint8>(Engine::ERuntimeSystemTarget::All);
                reg.TypeIndex = typeIndex;
                reg.Factory = std::move(factory);
                const auto handle = Engine::RuntimeSystemRegistry::Register(std::move(reg));
                if (handle == Engine::InvalidRuntimeSystemHandle)
                    return false;
                m_RegisteredSystems.push_back(handle);
                return true;
            };

            if (!registerIfMissing(
                "GameplayCombatSystem",
                Engine::ERuntimeSystemSlot::World,
                20,
                std::type_index(typeid(Engine::GameplayCombatSystem)),
                [](Engine::SystemManager& manager) -> bool
                {
                    return manager.AddSystem<Engine::GameplayCombatSystem>() != nullptr;
                }))
            {
                return false;
            }

            if (!registerIfMissing(
                "ThirdPersonControllerSystem",
                Engine::ERuntimeSystemSlot::World,
                25,
                std::type_index(typeid(Engine::ThirdPersonControllerSystem)),
                [](Engine::SystemManager& manager) -> bool
                {
                    return manager.AddSystem<Engine::ThirdPersonControllerSystem>() != nullptr;
                }))
            {
                return false;
            }

            if (!registerIfMissing(
                "BamGameplay::RuntimePluginHook",
                Engine::ERuntimeSystemSlot::PostAll,
                1001,
                std::type_index(typeid(void)),
                [](Engine::SystemManager&) -> bool { return true; }))
            {
                return false;
            }

            if (!Engine::LocalizationCatalogRegistry::IsRegistered(L"Plugin://BamGameplay/Localization/gameplay.json"))
            {
                const auto locHandle = Engine::LocalizationCatalogRegistry::RegisterCatalog(
                    ownerId, L"Plugin://BamGameplay/Localization/gameplay.json", 25);
                if (locHandle != Engine::InvalidLocalizationCatalogHandle)
                    m_RegisteredCatalogs.push_back(locHandle);
            }

            BAM_LOG(Info, "Plugin", "BamGameplay",
                "[BamGameplayRuntimePlugin] Loaded (owner='{}', systems={}, catalogs={}).",
                ownerId, m_RegisteredSystems.size(), m_RegisteredCatalogs.size());
            return true;
        }

        void OnUnload() override
        {
            for (auto it = m_RegisteredCatalogs.rbegin(); it != m_RegisteredCatalogs.rend(); ++it)
                Engine::LocalizationCatalogRegistry::UnregisterCatalog(*it);
            m_RegisteredCatalogs.clear();

            for (auto it = m_RegisteredSystems.rbegin(); it != m_RegisteredSystems.rend(); ++it)
                Engine::RuntimeSystemRegistry::Unregister(*it);
            m_RegisteredSystems.clear();

            BAM_LOG(Info, "Plugin", "BamGameplay", "[BamGameplayRuntimePlugin] Unloaded.");
        }

    private:
        std::vector<Engine::RuntimeSystemHandle> m_RegisteredSystems;
        std::vector<Engine::LocalizationCatalogHandle> m_RegisteredCatalogs;
    };
}

IMPLEMENT_RUNTIME_PLUGIN(BamGameplayPlugin::BamGameplayRuntimePlugin)
