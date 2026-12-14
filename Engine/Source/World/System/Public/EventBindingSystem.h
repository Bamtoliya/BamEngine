#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"
#include "EventBindingAnnotations.h"
#include "EventBindingComponent.h"
#include <entt/entity/registry.hpp>
#include <string>
#include <string_view>
#include <vector>

BEGIN(Engine)
class Scene;

// 이벤트 소스(트리거 등)가 Dispatch를 부르면, 그 엔티티의 EventBindingComponent에서 이벤트 이름이 일치하는 항목을 실행한다.
// ISystem이 아니다: 지금은 소스가 직접 호출한다(NativeScriptSystem::DispatchTrigger와 같은 방식). UI 클릭 소스가 생기면 갱신 시스템을 더한다.
class ENGINE_API EventBindingSystem final
{
public:
    static constexpr std::string_view TriggerEnter = "Trigger.Enter";
    static constexpr std::string_view TriggerStay = "Trigger.Stay";
    static constexpr std::string_view TriggerExit = "Trigger.Exit";
    static constexpr std::string_view CollisionEnter = "Collision.Enter";
    static constexpr std::string_view CollisionStay = "Collision.Stay";
    static constexpr std::string_view CollisionExit = "Collision.Exit";
    static constexpr std::string_view UIClick = "UI.Click"; // RuntimeUIInput::Update가 Click 이벤트의 대상 엔티티에 보낸다
    // 파티클 이펙트 엔티티에 보낸다(충돌 이벤트를 켠 이미터만). 값은 충돌 속력, 위치는 충돌 지점, 상대는 레이캐스트로 맞은 엔티티(바닥 평면이면 없음)
    static constexpr std::string_view ParticleCollision = "Particle.Collision";

    static void Dispatch(Scene& scene, entt::entity self, entt::entity other, std::string_view eventName, float value = 0.f, const vec3& position = vec3(0.f));

    // EVENT_CALLABLE 함수가 호출되는 동안만 유효하다. 호출 밖에서는 null.
    static Scene* GetCurrentScene();
    static entt::entity GetCurrentSelf();   // 이벤트를 받은 엔티티
    static entt::entity GetCurrentOther();  // 상대 엔티티(없으면 null)
    static entt::entity GetCurrentTarget(); // 바인딩의 대상 엔티티(targetEntity, 비어 있으면 self)
    static float GetCurrentValue();         // 값 인자: 이벤트 소스가 준 값(Collision.*은 상대 속력). 주지 않으면 0
    static float GetCurrentConstant();      // 상수 인자: 지금 실행 중인 바인딩의 constant
    static vec3 GetCurrentPosition();       // 위치 인자: 이벤트 소스가 준 월드 위치(Particle.Collision은 충돌 지점). 주지 않으면 0

    // 인스펙터 목록용. 이벤트 소스가 Dispatch로 실제로 보내는 이벤트 이름만 돌려준다.
    static std::vector<std::string> GetRegisteredEvents();

    // 인스펙터 목록용: 대상 종류별 후보(정렬, 중복 없음).
    // Function: EVENT_CALLABLE 함수 id. Graph: 그 엔티티의 GraphBindingComponent 그래프에 있는 Event.OnCustomEvent 태그(world와 entity 필요).
    // Script: 그 엔티티의 NativeScriptComponent 스크립트 클래스에서 EVENT_METHOD가 붙은 멤버 함수 이름(world와 entity 필요).
    static std::vector<std::string> GetTargetCandidates(EEventBindingKind kind, const entt::registry* world = nullptr, entt::entity entity = entt::null);

    struct GraphEventBridge
    {
        void (*DispatchCustomEvent)(Scene& scene, entt::entity target, std::string_view tag) = nullptr;
        std::vector<std::string> (*GetCustomEventTags)(const entt::registry* world, entt::entity entity) = nullptr;
    };
    static void SetGraphEventBridge(GraphEventBridge bridge);
};
END
