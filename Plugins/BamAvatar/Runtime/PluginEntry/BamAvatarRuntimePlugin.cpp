#include "RuntimePluginInterface.h"
#include "RuntimeSystemRegistry.h"
#include "LocalizationCatalogRegistry.h"
#include "AvatarSystem.h"
#include "Logger.h"

#include <string>
#include <vector>

namespace BamAvatarPlugin
{
    class BamAvatarRuntimePlugin final : public Engine::IRuntimePlugin
    {
    public:
        const char* GetPluginId() const override
        {
            return "com.bam.avatar";
        }

        bool OnLoad(const Engine::RuntimePluginContext& context) override
        {
            const std::string ownerId = context.PluginId.empty() ? std::string(GetPluginId()) : context.PluginId;

            // 정적 링크 모드에서 AvatarSystem이 이미 등록되어 있으면 중복 등록을 피하고,
            // 동적 전용 모드에서는 플러그인이 직접 RuntimeSystemRegistry에 등록한다.
            if (!Engine::RuntimeSystemRegistry::IsRegistered("AvatarSystem"))
            {
                Engine::RuntimeSystemRegistration reg;
                reg.Name = "AvatarSystem";
                reg.Owner = ownerId;
                reg.Slot = Engine::ERuntimeSystemSlot::PostTransform;
                reg.Priority = 10;
                reg.TargetMask = static_cast<Engine::uint8>(Engine::ERuntimeSystemTarget::All);
                reg.TypeIndex = std::type_index(typeid(Engine::AvatarSystem));
                reg.Factory = [](Engine::SystemManager& manager) -> bool
                {
                    return manager.AddSystem<Engine::AvatarSystem>() != nullptr;
                };
                const auto handle = Engine::RuntimeSystemRegistry::Register(std::move(reg));
                if (handle != Engine::InvalidRuntimeSystemHandle)
                    m_RegisteredSystems.push_back(handle);
            }

            // 플러그인 활성 상태 및 소유자 기반 언로드 정리를 추적할 런타임 훅 등록
            if (!Engine::RuntimeSystemRegistry::IsRegistered("BamAvatar::RuntimePluginHook"))
            {
                Engine::RuntimeSystemRegistration hook;
                hook.Name = "BamAvatar::RuntimePluginHook";
                hook.Owner = ownerId;
                hook.Slot = Engine::ERuntimeSystemSlot::PostAll;
                hook.Priority = 1000;
                hook.TargetMask = static_cast<Engine::uint8>(Engine::ERuntimeSystemTarget::All);
                hook.Factory = [](Engine::SystemManager&) -> bool { return true; };
                const auto handle = Engine::RuntimeSystemRegistry::Register(std::move(hook));
                if (handle == Engine::InvalidRuntimeSystemHandle)
                    return false;
                m_RegisteredSystems.push_back(handle);
            }

            // 플러그인 전용 번역 카탈로그 등록
            if (!Engine::LocalizationCatalogRegistry::IsRegistered(L"Plugin://BamAvatar/Localization/avatar.json"))
            {
                const auto locHandle = Engine::LocalizationCatalogRegistry::RegisterCatalog(
                    ownerId, L"Plugin://BamAvatar/Localization/avatar.json", 20);
                if (locHandle != Engine::InvalidLocalizationCatalogHandle)
                    m_RegisteredCatalogs.push_back(locHandle);
            }

            BAM_LOG(Info, "Plugin", "BamAvatar",
                "[BamAvatarRuntimePlugin] Loaded (owner='{}', systems={}, catalogs={}).",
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

            BAM_LOG(Info, "Plugin", "BamAvatar", "[BamAvatarRuntimePlugin] Unloaded.");
        }

    private:
        std::vector<Engine::RuntimeSystemHandle> m_RegisteredSystems;
        std::vector<Engine::LocalizationCatalogHandle> m_RegisteredCatalogs;
    };
}

IMPLEMENT_RUNTIME_PLUGIN(BamAvatarPlugin::BamAvatarRuntimePlugin)
