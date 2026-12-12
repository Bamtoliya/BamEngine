#include "RuntimeSystemManifest.h"
#include "NativeScriptSystem.h"

#include <algorithm>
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

    return 0;
}
