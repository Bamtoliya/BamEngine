#include "NativeScriptSystem.h"
#include "Scene.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "Logger.h"
#include "NativeScriptComponent.h"
#include "World/Entity/Private/CSharpScript.h"
#include "World/Entity/Private/LuaScript.h"

namespace
{
    const std::string& GetScriptBinding(const Engine::NativeScriptComponent& script)
    {
        if (!script.csharpScriptFile.empty()) return script.csharpScriptFile;
        if (!script.luaScriptFile.empty()) return script.luaScriptFile;
        return script.scriptTypeId;
    }

    Engine::NativeScriptComponent* FindRunnableScript(Engine::Scene& scene, entt::entity entity)
    {
        auto& world = scene.GetRegistry();
        if (!scene.IsActive() || scene.IsPaused() || !world.valid(entity)) return nullptr;
        const auto* flag = world.try_get<Engine::FlagComponent>(entity);
        if (flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, Engine::EEntityFlag::Dead) ||
            HasFlag(flag->effectiveFlags, Engine::EEntityFlag::Paused)))
            return nullptr;
        return Engine::TryGetEnabledComponent<Engine::NativeScriptComponent>(world, entity);
    }
}

void Engine::NativeScriptSystem::StopInstance(ScriptableEntity* instance)
{
    if (!instance || !instance->m_Scene || instance->m_Destroyed) return;
    instance->m_Destroyed = true;
    try
    {
        instance->OnDestroy();
    }
    catch (...)
    {
        BAM_LOG(Error, "Engine", "NativeScript", "OnDestroy threw while stopping a native script");
    }
}

void Engine::NativeScriptSystem::OnComponentRemoved(entt::registry& world, entt::entity entity)
{
    const auto& script = world.get<NativeScriptComponent>(entity);
    if (script.registeredInstance) StopInstance(script.registeredInstance->get());
    StopInstance(script.Instance.get());
}

void Engine::NativeScriptSystem::StopScene(Scene& scene)
{
    auto& world = scene.GetRegistry();
    auto scripts = world.view<NativeScriptComponent>();
    for (const auto entity : scripts)
    {
        OnComponentRemoved(world, entity);
        auto& script = scripts.get<NativeScriptComponent>(entity);
        script.registeredInstance.reset();
        script.Instance.reset();
    }
}

Engine::NativeScriptSystem::Execution Engine::NativeScriptSystem::GetOrCreate(Scene& scene, entt::entity entity)
{
    auto* script = FindRunnableScript(scene, entity);
    if (!script) return {};

    const auto binding = GetScriptBinding(*script);
    if (script->instantiatedTypeId != binding)
    {
        OnComponentRemoved(scene.GetRegistry(), entity);
        script->registeredInstance.reset();
        script->Instance.reset();
        script->instantiatedTypeId = binding;
    }

    bool created = false;
    if (!script->csharpScriptFile.empty() || !script->luaScriptFile.empty())
    {
        if (!script->Instance)
        {
            script->Instance = script->csharpScriptFile.empty() ?
                CreateLuaScript(script->luaScriptFile) : CreateCSharpScript(script->csharpScriptFile);
            created = true;
        }
    }
    else if (!script->scriptTypeId.empty())
    {
        if (!script->registeredInstance || !*script->registeredInstance)
        {
            script->registeredInstance = NativeScriptRegistry::Create(script->scriptTypeId);
            created = true;
        }
    }
    else if (!script->Instance && script->InstantiateScript)
    {
        script->Instance = script->InstantiateScript();
        created = true;
    }

    const Execution execution{ script->registeredInstance, script->Instance };
    auto* instance = execution.Get();
    if (!created || !instance) return execution;

    instance->m_Entity = entity;
    instance->m_Scene = &scene;
    if (!script->scriptTypeId.empty())
        NativeScriptRegistry::ApplyReflectedSettings(*script, *instance);
    instance->OnCreate();

    if (FindRunnableScript(scene, entity) != script)
        return {};
    if (binding != GetScriptBinding(*script))
        return {};
    if (execution.Get() != instance || script->registeredInstance != execution.registered || script->Instance != execution.legacy)
        return {};
    return execution;
}

void Engine::NativeScriptSystem::OnUpdate(entt::registry&, const vector<Scene*>& activeScenes, f32 dt)
{
    for (auto* scene : activeScenes)
    {
        if (!scene || !scene->IsActive() || scene->IsPaused()) continue;
        const auto view = scene->GetRegistry().view<NativeScriptComponent>();
        // Callbacks can add or remove scripts, so iterate a snapshot of entity handles.
        const std::vector<entt::entity> entities(view.begin(), view.end());
        for (const auto entity : entities)
        {
            const auto execution = GetOrCreate(*scene, entity);
            if (auto* instance = execution.Get())
                instance->OnUpdate(dt);
        }
    }
}

void Engine::NativeScriptSystem::InvokeEventMethod(Scene& scene, entt::entity self, const std::string& method)
{
    const auto execution = GetOrCreate(scene, self);
    auto* instance = execution.Get();
    if (!instance)
    {
        BAM_LOG(Warn, "NativeScript", "EventMethod", "'{}' ignored: entity has no running native script.", method);
        return;
    }
    NativeScriptRegistry::InvokeEventMethod(*instance, method);
}

void Engine::NativeScriptSystem::DispatchTrigger(Scene& scene, entt::entity self, entt::entity other, ETriggerEventType type)
{
    const auto execution = GetOrCreate(scene, self);
    auto* instance = execution.Get();
    if (!instance) return;

    switch (type)
    {
    case ETriggerEventType::Enter: instance->OnTriggerEnter(other); break;
    case ETriggerEventType::Stay: instance->OnTriggerStay(other); break;
    case ETriggerEventType::Exit: instance->OnTriggerExit(other); break;
    }
}
