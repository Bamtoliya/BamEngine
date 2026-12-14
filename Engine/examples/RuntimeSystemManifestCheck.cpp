#include "RuntimeSystemManifest.h"
#include "EngineContext.h"
#include "RuntimeLifecycleHooks.h"
#include "NativeScriptSystem.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <typeindex>
#include <vector>

namespace
{
    using namespace Engine;

    struct RecordingSystemManager
    {
        std::size_t FailOnAttempt = 0;
        std::vector<std::type_index> Attempts;

        template<typename SystemType>
        bool AddSystem()
        {
            Attempts.emplace_back(typeid(SystemType));
            return Attempts.size() != FailOnAttempt;
        }
    };

    template<typename... SystemTypes>
    std::vector<std::type_index> SystemOrder()
    {
        return { std::type_index(typeid(SystemTypes))... };
    }

    bool CheckRegistration(const char* name, auto registerSystems, const std::vector<std::type_index>& expected)
    {
        RecordingSystemManager manager;
        if (!registerSystems(manager) || manager.Attempts != expected)
        {
            std::cerr << "[FAIL] " << name << " registration order mismatch.\n";
            return false;
        }

        for (std::size_t attempt = 1; attempt <= expected.size(); ++attempt)
        {
            RecordingSystemManager failingManager{ attempt, {} };
            if (registerSystems(failingManager) || failingManager.Attempts.size() != attempt ||
                !std::equal(failingManager.Attempts.begin(), failingManager.Attempts.end(), expected.begin()))
            {
                std::cerr << "[FAIL] " << name << " did not stop at failed registration " << attempt << ".\n";
                return false;
            }
        }

        return true;
    }

    bool CheckRuntimeContextAndLifecycleHooks()
    {
        EngineContext defaultCtx;
        if (defaultCtx.IsValid() || defaultCtx.GlobalRegistry != nullptr || defaultCtx.Scenes != nullptr || defaultCtx.RendererService != nullptr)
        {
            std::cerr << "[FAIL] Default EngineContext must be invalid and null-initialized.\n";
            return false;
        }

        RuntimeLifecycleHooks hooks;
        if (hooks.RegisterPreUpdate({}) != InvalidRuntimeHookHandle || hooks.RegisterShutdown({}) != InvalidRuntimeHookHandle)
        {
            std::cerr << "[FAIL] Empty hook registration must return InvalidRuntimeHookHandle.\n";
            return false;
        }

        std::vector<int> order;
        RuntimeHookHandle selfRemoveHandle = InvalidRuntimeHookHandle;
        const auto h1 = hooks.RegisterPreUpdate([&](const std::vector<Scene*>&, f32 rawDt, uint8, f32& scaledDt)
        {
            order.push_back(1);
            scaledDt = rawDt * 0.5f;
        });
        selfRemoveHandle = hooks.RegisterPreUpdate([&](const std::vector<Scene*>&, f32, uint8, f32& scaledDt)
        {
            order.push_back(2);
            scaledDt *= 0.5f;
            hooks.UnregisterPreUpdate(selfRemoveHandle);
        });
        const auto h3 = hooks.RegisterPreUpdate([&](const std::vector<Scene*>&, f32, uint8, f32&)
        {
            order.push_back(3);
        });

        if (h1 == InvalidRuntimeHookHandle || selfRemoveHandle == InvalidRuntimeHookHandle || h3 == InvalidRuntimeHookHandle ||
            hooks.GetPreUpdateHookCount() != 3)
        {
            std::cerr << "[FAIL] PreUpdate hook registration failed.\n";
            return false;
        }

        f32 scaledDt = 2.0f;
        hooks.RunPreUpdate({}, 2.0f, static_cast<uint8>(ESystemPhase::All), scaledDt);
        if (order != std::vector<int>{ 1, 2, 3 } || std::abs(scaledDt - 0.5f) > 1e-5f || hooks.GetPreUpdateHookCount() != 2)
        {
            std::cerr << "[FAIL] PreUpdate hook execution order, scaledDt propagation, or self-unregister failed.\n";
            return false;
        }

        order.clear();
        if (!hooks.UnregisterPreUpdate(h3) || hooks.UnregisterPreUpdate(h3))
        {
            std::cerr << "[FAIL] UnregisterPreUpdate return value mismatch.\n";
            return false;
        }

        scaledDt = 4.0f;
        hooks.RunPreUpdate({}, 4.0f, static_cast<uint8>(ESystemPhase::All), scaledDt);
        if (order != std::vector<int>{ 1 } || std::abs(scaledDt - 2.0f) > 1e-5f)
        {
            std::cerr << "[FAIL] PreUpdate after unregister did not match expected hooks.\n";
            return false;
        }

        std::vector<int> shutdownOrder;
        const auto s1 = hooks.RegisterShutdown([&]() { shutdownOrder.push_back(1); });
        const auto s2 = hooks.RegisterShutdown([&]() { shutdownOrder.push_back(2); });
        const auto s3 = hooks.RegisterShutdown([&]() { shutdownOrder.push_back(3); });
        if (!hooks.UnregisterShutdown(s2) || hooks.GetShutdownHookCount() != 2)
        {
            std::cerr << "[FAIL] UnregisterShutdown failed.\n";
            return false;
        }

        hooks.RunShutdown();
        if (shutdownOrder != std::vector<int>{ 3, 1 } || hooks.GetShutdownHookCount() != 0)
        {
            std::cerr << "[FAIL] Shutdown hooks must run in reverse registration order and clear after execution.\n";
            return false;
        }
        (void)s1;
        (void)s3;

        hooks.Clear();
        if (hooks.GetPreUpdateHookCount() != 0 || hooks.GetShutdownHookCount() != 0)
        {
            std::cerr << "[FAIL] RuntimeLifecycleHooks::Clear did not empty all hooks.\n";
            return false;
        }

        return true;
    }
}

int main()
{
    using namespace Engine;

#if !defined(__EMSCRIPTEN__)
    const auto editorOrder = SystemOrder<
        TransformSystem, MeshRenderSystem, SpriteRenderSystem, SpriteAnimationSystem, TilemapRenderSystem,
        AnimationSystem, ThirdPersonControllerSystem, RagdollSystem, BuoyancySystem, ParticleSystem,
        ActionTimelineSystem, CompositeVFXSystem, NetworkSystem, NavigationSystem, AIDecisionSystem,
        KinematicCharacterSystem, CameraSystem, SpringArmSystem, LightSystem, UIRenderSystem,
        AudioSystem, TerrainSystem, PhysicsSystem, NativeScriptSystem, GraphSystem, SplineFollowSystem>();

    if (!CheckRegistration("Editor",
            [](auto& manager) { return RuntimeSystemManifest::RegisterEditor(manager); }, editorOrder))
        return 1;
#endif

    auto clientOrder = SystemOrder<
        TransformSystem, SpringArmSystem, CameraSystem, LightSystem, MeshRenderSystem, SpriteRenderSystem,
        SpriteAnimationSystem, TilemapRenderSystem, AnimationSystem, ParticleSystem, ActionTimelineSystem,
        CompositeVFXSystem, ThirdPersonControllerSystem, NavigationSystem, AIDecisionSystem,
        KinematicCharacterSystem, RagdollSystem, BuoyancySystem,
#if !defined(__EMSCRIPTEN__)
        NetworkSystem,
#endif
        UIRenderSystem, AudioSystem, TerrainSystem, PhysicsSystem, NativeScriptSystem, GraphSystem>();

    if (!CheckRegistration("Client with light",
            [](auto& manager) { return RuntimeSystemManifest::RegisterClient(manager, true); }, clientOrder))
        return 1;
    std::erase(clientOrder, std::type_index(typeid(LightSystem)));
    if (!CheckRegistration("Client without light",
            [](auto& manager) { return RuntimeSystemManifest::RegisterClient(manager, false); }, clientOrder))
        return 1;

    auto commonOrder = SystemOrder<
        TransformSystem, SpringArmSystem, CameraSystem, LightSystem, MeshRenderSystem, SpriteRenderSystem,
        SpriteAnimationSystem, TilemapRenderSystem, AnimationSystem, ParticleSystem, ActionTimelineSystem,
        CompositeVFXSystem, ThirdPersonControllerSystem, KinematicCharacterSystem, RagdollSystem, BuoyancySystem,
#if !defined(__EMSCRIPTEN__)
        NetworkSystem,
#endif
        UIRenderSystem, UISettingsMenuSystem, AudioSystem, TerrainSystem, PhysicsSystem, GameplayCombatSystem,
        NavigationSystem, AIDecisionSystem, GraphSystem, SplineFollowSystem>();

    if (!CheckRegistration("Common with light",
            [](auto& manager) { return RuntimeSystemManifest::RegisterCommon(manager, true); }, commonOrder))
        return 1;
    std::erase(commonOrder, std::type_index(typeid(LightSystem)));
    if (!CheckRegistration("Common without light",
            [](auto& manager) { return RuntimeSystemManifest::RegisterCommon(manager, false); }, commonOrder))
        return 1;

    if (!CheckRuntimeContextAndLifecycleHooks())
        return 1;

    return 0;
}
