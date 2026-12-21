#pragma once

#include "Result.h"
#include "SystemManager.h"
#include "Systems.h"
#include "NativeScriptSystem.h"
#include "UITween.h"

BEGIN(Engine)

namespace RuntimeSystemManifest
{
    // The host order is also the update order. Stop at the first failed creation.
    template<typename... Systems, typename Manager>
    bool Add(Manager& manager)
    {
        return (... && static_cast<bool>(manager.template AddSystem<Systems>()));
    }

    template<typename Manager>
    bool RegisterRendering(Manager& manager)
    {
        return Add<MeshRenderSystem, SpriteRenderSystem, SpriteAnimationSystem, TilemapRenderSystem, AnimationSystem, AvatarSystem>(manager);
    }

    template<typename Manager>
    bool RegisterEffects(Manager& manager)
    {
        return Add<ParticleSystem, ActionTimelineSystem, CompositeVFXSystem>(manager);
    }

    template<typename Manager>
    bool RegisterNavigation(Manager& manager)
    {
        return Add<NavigationSystem, AIDecisionSystem>(manager);
    }

    template<typename Manager>
    bool RegisterWorld(Manager& manager)
    {
        return Add<AudioSystem, TerrainSystem, PhysicsSystem>(manager);
    }

    template<typename Manager>
    bool RegisterNetwork(Manager& manager)
    {
#if defined(__EMSCRIPTEN__)
        return true;
#else
        return Add<NetworkSystem>(manager);
#endif
    }

    template<typename Manager>
    bool RegisterThirdPersonController(Manager& manager)
    {
#if BAM_WITH_GAMEPLAY_PACK
        return Add<ThirdPersonControllerSystem>(manager);
#else
        (void)manager;
        return true;
#endif
    }

    template<typename Manager>
    bool RegisterGameplayCombat(Manager& manager)
    {
#if BAM_WITH_GAMEPLAY_PACK
        return Add<GameplayCombatSystem>(manager);
#else
        (void)manager;
        return true;
#endif
    }

#if !defined(__EMSCRIPTEN__)
    template<typename Manager>
    bool RegisterEditor(Manager& manager)
    {
        return Add<TransformSystem>(manager) &&
            RegisterRendering(manager) &&
            RegisterThirdPersonController(manager) &&
            Add<RagdollSystem, BuoyancySystem>(manager) &&
            RegisterEffects(manager) &&
            RegisterNetwork(manager) &&
            RegisterNavigation(manager) &&
            Add<KinematicCharacterSystem, SpringArmSystem, CameraSystem, LightSystem, UIRenderSystem, UISettingsMenuSystem, UITweenSystem>(manager) &&
            RegisterWorld(manager) &&
            RegisterGameplayCombat(manager) &&
            Add<NativeScriptSystem, GraphSystem, SplineFollowSystem>(manager);
    }
#endif

    template<typename Manager>
    bool RegisterView(Manager& manager, bool registerLight)
    {
        return Add<TransformSystem, SpringArmSystem, CameraSystem>(manager) &&
            (!registerLight || Add<LightSystem>(manager));
    }

    template<typename Manager>
    bool RegisterClient(Manager& manager, bool registerLight)
    {
        return RegisterView(manager, registerLight) &&
            RegisterRendering(manager) &&
            RegisterEffects(manager) &&
            RegisterThirdPersonController(manager) &&
            RegisterNavigation(manager) &&
            Add<KinematicCharacterSystem, RagdollSystem, BuoyancySystem>(manager) &&
            RegisterNetwork(manager) &&
            Add<UIRenderSystem, UISettingsMenuSystem, UITweenSystem>(manager) &&
            RegisterWorld(manager) &&
            RegisterGameplayCombat(manager) &&
            Add<NativeScriptSystem, GraphSystem, SplineFollowSystem>(manager);
    }

    // Keep the original common manifest distinct from the Editor and Client lists.
    template<typename Manager>
    bool RegisterCommon(Manager& manager, bool registerLight)
    {
        return RegisterView(manager, registerLight) &&
            RegisterRendering(manager) &&
            RegisterEffects(manager) &&
            RegisterThirdPersonController(manager) &&
            Add<KinematicCharacterSystem, RagdollSystem, BuoyancySystem>(manager) &&
            RegisterNetwork(manager) &&
            Add<UIRenderSystem, UISettingsMenuSystem>(manager) &&
            RegisterWorld(manager) &&
            RegisterGameplayCombat(manager) &&
            RegisterNavigation(manager) &&
            Add<GraphSystem, SplineFollowSystem>(manager);
    }
}

inline EResult RegisterCommonRuntimeSystems(SystemManager& systemManager, bool registerLightSystem = true)
{
    return RuntimeSystemManifest::RegisterCommon(systemManager, registerLightSystem) ? EResult::Success : EResult::Fail;
}

END
