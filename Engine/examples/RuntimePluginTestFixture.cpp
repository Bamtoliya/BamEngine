#include "RuntimePluginInterface.h"
#include "ReflectionRegistry.h"
#include "RuntimeSystemRegistry.h"
#include "LocalizationCatalogRegistry.h"

#include <reflection/PropertyInfo.h>
#include <reflection/TypeInfo.h>

#include <string>

namespace TestPlugin
{
    struct SamplePluginComponent
    {
        std::string Label = "Default";
        Engine::int32 Power = 42;
        bool Active = true;
    };

    class SampleRuntimePlugin final : public Engine::IRuntimePlugin
    {
    public:
        const char* GetPluginId() const override
        {
            return "com.bam.test.runtime_plugin";
        }

        bool OnLoad(const Engine::RuntimePluginContext& context) override
        {
            auto& reflectionReg = Engine::ReflectionRegistry::Get();

            reflection::TypeInfo typeInfo = reflection::TypeInfo::For<SamplePluginComponent>("TestPlugin::SamplePluginComponent");
            typeInfo.Properties.push_back(reflection::MakeProperty<&SamplePluginComponent::Label>("Label", "std::string"));
            typeInfo.Properties.push_back(reflection::MakeProperty<&SamplePluginComponent::Power>("Power", "int32"));
            typeInfo.Properties.push_back(reflection::MakeProperty<&SamplePluginComponent::Active>("Active", "bool"));

            if (!reflectionReg.GetMutableRegistry().Register(std::move(typeInfo)))
                return false;

            if (!reflectionReg.RegisterComponent<SamplePluginComponent>("Sample Plugin Component", "TestPlugin"))
                return false;

            Engine::RuntimeSystemRegistration sysReg;
            sysReg.Name = "TestPlugin::SampleRuntimeSystem";
            sysReg.Owner = context.PluginId;
            sysReg.Slot = Engine::ERuntimeSystemSlot::PostAll;
            sysReg.Priority = 100;
            sysReg.Factory = [](Engine::SystemManager&) -> bool { return true; };
            m_SystemHandle = Engine::RuntimeSystemRegistry::Register(std::move(sysReg));
            if (m_SystemHandle == Engine::InvalidRuntimeSystemHandle)
                return false;

            m_LocHandle = Engine::LocalizationCatalogRegistry::RegisterCatalog(
                context.PluginId, L"Plugin://TestPlugin/Localization/ko.json", 50);
            if (m_LocHandle == Engine::InvalidLocalizationCatalogHandle)
                return false;

            return true;
        }

        void OnUnload() override
        {
            // 의도적으로 일부 레지스트리(Reflection/RuntimeSystem/Localization)는
            // RuntimePluginManager의 언로드 안전 정리 가드가 일괄 정리하는지 검증하기 위해 남겨둘 수 있다.
            m_SystemHandle = Engine::InvalidRuntimeSystemHandle;
            m_LocHandle = Engine::InvalidLocalizationCatalogHandle;
        }

    private:
        Engine::RuntimeSystemHandle m_SystemHandle = Engine::InvalidRuntimeSystemHandle;
        Engine::LocalizationCatalogHandle m_LocHandle = Engine::InvalidLocalizationCatalogHandle;
    };
}

IMPLEMENT_RUNTIME_PLUGIN(TestPlugin::SampleRuntimePlugin)
