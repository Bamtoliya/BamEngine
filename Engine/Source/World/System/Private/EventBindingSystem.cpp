#include "EventBindingSystem.h"
#include "ComponentEnable.h"
#include "EventBindingComponent.h"
#include "NativeScriptComponent.h"
#include "NativeScriptSystem.h"
#include "Logger.h"
#include "ReflectionRegistry.h"
#include "Scene.h"
#include <algorithm>
#include <span>
#include <variant>

namespace
{
    struct EventContext
    {
        Engine::Scene* scene = nullptr;
        entt::entity self = entt::null;
        entt::entity other = entt::null;
        entt::entity target = entt::null;
        float value = 0.f;
        float constant = 0.f;
        Engine::vec3 position = Engine::vec3(0.f);
    };
    thread_local EventContext t_Context;
    Engine::EventBindingSystem::GraphEventBridge s_GraphEventBridge{};

    // 호출이 끝나면(함수가 던져도) 이전 컨텍스트로 되돌린다. 바인딩된 함수가 다른 이벤트를 다시 일으켜도 안전하다.
    struct ContextScope
    {
        explicit ContextScope(const EventContext& next) : previous(t_Context) { t_Context = next; }
        ~ContextScope() { t_Context = previous; }
        EventContext previous;
    };

    const std::string* FindString(const reflection::Metadata& metadata, std::string_view key)
    {
        const auto* value = metadata.Find(key);
        return value ? std::get_if<std::string>(value) : nullptr;
    }

    bool IsCallable(const reflection::FunctionInfo& function)
    {
        const auto* flag = function.Metadata.Find("Event.Callable");
        const auto* on = flag ? std::get_if<bool>(flag) : nullptr;
        return on && *on && function.CanInvokeDynamicWithoutObject() && function.Parameters.empty();
    }

    void InvokeFunction(const std::string& id)
    {
        if (!Engine::ReflectionRegistry::IsCreated()) return;
        // shortcut: 호출마다 함수 목록을 훑는다. Stay처럼 매 프레임 오는 이벤트에 바인딩이 많아지면 id → 함수 캐시를 둔다(모듈 교체 시 무효화 필요).
        for (const auto& view : Engine::ReflectionRegistry::Get().GetRegistry().GetFreeFunctions())
        {
            if (!view.Function || !IsCallable(*view.Function)) continue;
            const auto* functionId = FindString(view.Function->Metadata, "Event.Id");
            if (!functionId || *functionId != id) continue;

            const auto result = view.Function->InvokeDynamicWithoutObject(std::span<const std::any>{});
            if (!result.Succeeded())
                BAM_LOG(Warn, "EventBinding", "Invoke", "Function '{}' failed: {}", id, result.Message);
            return;
        }
        BAM_LOG(Warn, "EventBinding", "Invoke", "No EVENT_CALLABLE function with id '{}' (module not loaded?).", id);
    }
}

BEGIN(Engine)

void EventBindingSystem::Dispatch(Scene& scene, entt::entity self, entt::entity other, std::string_view eventName, float value, const vec3& position)
{
    auto& world = scene.GetRegistry();
    const auto* component = TryGetEnabledComponent<EventBindingComponent>(world, self);
    if (!component || component->bindings.empty()) return;

    // 함수가 컴포넌트를 바꾸거나 엔티티를 지울 수 있으므로 사본을 순회한다.
    const auto bindings = component->bindings;
    const ContextScope scope(EventContext{ &scene, self, other, self, value, 0.f, position });
    for (const auto& binding : bindings)
    {
        if (!binding.enabled || binding.event != eventName || binding.target.empty()) continue;
        entt::entity target = self;
        if (binding.targetEntity.PersistentId != 0)
        {
            const auto* entity = scene.FindEntityById(binding.targetEntity.PersistentId);
            if (!entity)
            {
                BAM_LOG(Warn, "EventBinding", "Dispatch", "Target entity {} for '{}' not found; binding skipped.", binding.targetEntity.PersistentId, binding.target);
                continue;
            }
            target = entity->GetEntityHandle();
        }
        t_Context.target = target;
        t_Context.constant = binding.constant;
        if (binding.kind == EEventBindingKind::Function) InvokeFunction(binding.target);
        else if (binding.kind == EEventBindingKind::Graph)
        {
            if (s_GraphEventBridge.DispatchCustomEvent)
                s_GraphEventBridge.DispatchCustomEvent(scene, target, binding.target);
        }
        else if (binding.kind == EEventBindingKind::Script) NativeScriptSystem::InvokeEventMethod(scene, target, binding.target);
    }
}

Scene* EventBindingSystem::GetCurrentScene() { return t_Context.scene; }
entt::entity EventBindingSystem::GetCurrentSelf() { return t_Context.self; }
entt::entity EventBindingSystem::GetCurrentOther() { return t_Context.other; }
entt::entity EventBindingSystem::GetCurrentTarget() { return t_Context.target; }
float EventBindingSystem::GetCurrentValue() { return t_Context.value; }
float EventBindingSystem::GetCurrentConstant() { return t_Context.constant; }
vec3 EventBindingSystem::GetCurrentPosition() { return t_Context.position; }

std::vector<std::string> EventBindingSystem::GetRegisteredEvents()
{
    return { std::string(TriggerEnter), std::string(TriggerStay), std::string(TriggerExit),
             std::string(CollisionEnter), std::string(CollisionStay), std::string(CollisionExit), std::string(UIClick),
             std::string(ParticleCollision) };
}

std::vector<std::string> EventBindingSystem::GetTargetCandidates(EEventBindingKind kind, const entt::registry* world, entt::entity entity)
{
    std::vector<std::string> ids;
    if (kind == EEventBindingKind::Graph)
    {
        if (s_GraphEventBridge.GetCustomEventTags)
            ids = s_GraphEventBridge.GetCustomEventTags(world, entity);
        return ids;
    }
    if (kind == EEventBindingKind::Script)
    {
        const auto* script = world && world->valid(entity) ? world->try_get<NativeScriptComponent>(entity) : nullptr;
        if (script) ids = NativeScriptRegistry::GetEventMethods(script->scriptTypeId);
        return ids;
    }
    if (kind != EEventBindingKind::Function || !ReflectionRegistry::IsCreated()) return ids;
    for (const auto& view : ReflectionRegistry::Get().GetRegistry().GetFreeFunctions())
    {
        if (!view.Function || !IsCallable(*view.Function)) continue;
        if (const auto* id = FindString(view.Function->Metadata, "Event.Id")) ids.push_back(*id);
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

void EventBindingSystem::SetGraphEventBridge(GraphEventBridge bridge)
{
    s_GraphEventBridge = bridge;
}

END
