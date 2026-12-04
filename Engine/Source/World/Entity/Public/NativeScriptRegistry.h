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
        static ENGINE_API bool ApplyReflectedSettings(const NativeScriptComponent& script, ScriptableEntity& instance);
        static ENGINE_API bool Unregister(const std::string& id, Factory factory);
        static ENGINE_API std::vector<std::string> GetRegisteredIds();
        static ENGINE_API InstanceSlot Create(const std::string& id);

        // 이벤트 바인딩용(EventBindingPlan.md 5단계). 반사된 스크립트 클래스의 EVENT_METHOD 멤버 함수(인자 없음) 이름 목록(정렬).
        // 스크립트 클래스가 리플렉션에 등록돼 있지 않으면 비어 있다. id의 타입은 처음 한 번 팩토리로 임시 인스턴스를 만들어 알아낸다.
        static ENGINE_API std::vector<std::string> GetEventMethods(const std::string& id);
        // 같은 이름의 EVENT_METHOD 함수를 script의 실제(가장 파생된) 클래스 기준으로 호출한다. 호출했으면 true.
        static ENGINE_API bool InvokeEventMethod(ScriptableEntity& script, const std::string& method);
    };
}
