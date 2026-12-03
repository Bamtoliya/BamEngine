#pragma once

#include "ComponentAnnotations.h"
#include "SceneEntityReference.h"
#include <string>
#include <vector>

namespace Engine
{
    // 이벤트가 일으킬 동작의 종류. 현재는 Function만 동작한다(Script, Graph는 EventBindingPlan.md 4·5단계).
    ENUM()
    enum class EEventBindingKind
    {
        Function,
        Script,
        Graph
    };

    // 이벤트 이름 규칙: 소스가 "<소스>.<이벤트>" 형태로 정한다. 현재 소스는 트리거(Trigger.Enter/Stay/Exit)다.
    STRUCT()
    struct EventBinding
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_EVENT_NAME"))
        std::string event;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_EVENT_KIND"))
        EEventBindingKind kind = EEventBindingKind::Function;

        // Function: EVENT_CALLABLE 함수 id, Script: 메서드 이름, Graph: 이벤트 태그. 이름 문자열로만 저장해 모듈 언로드와 프리팹에 안전하다.
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_EVENT_TARGET"))
        std::string target;

        // Script·Graph 대상을 실행할 엔티티. 비어 있으면 바인딩이 붙은 엔티티 자신이다.
        // 프리팹·복사에서는 같은 서브트리 안 참조만 유지되고 밖을 가리키면 0이 된다(SceneArchive 재매핑).
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TARGET_ENTITY"))
        SceneEntityReference targetEntity;

        // 상수 인자: 대상이 EventBindingSystem::GetCurrentConstant()로 읽는다. 값 인자(이벤트가 주는 값)는 GetCurrentValue().
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_EVENT_CONSTANT"))
        float constant = 0.f;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"))
        bool enabled = true;
    };

    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_EVENT_BINDING"), CATEGORY("CATEGORY_CORE"))
    struct EventBindingComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_EVENT_BINDINGS"), CATEGORY("CATEGORY_SCRIPT_BINDING"))
        std::vector<EventBinding> bindings;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool enabled = true;
        static constexpr auto ComponentEnableMember = &EventBindingComponent::enabled;
    };
}
