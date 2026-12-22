#pragma once

#include "Result.h"
#include "SystemManager.h"
#include "RuntimeSystemRegistry.h"
#include "Systems.h"
#include "NativeScriptSystem.h"
#include "UITween.h"

#include <type_traits>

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
    bool RegisterSlot(Manager& manager, ERuntimeSystemSlot slot, ERuntimeSystemTarget target)
    {
        if constexpr (std::is_same_v<std::decay_t<Manager>, SystemManager>)
        {
            return RuntimeSystemRegistry::ApplySlot(manager, slot, target);
        }
        else if constexpr (requires(std::type_index typeIndex) { manager.AddSystemByType(typeIndex); })
        {
            return RuntimeSystemRegistry::VisitSlot(slot, target, [&](const RuntimeSystemRegistration& reg)
            {
                return static_cast<bool>(manager.AddSystemByType(reg.TypeIndex));
            });
        }
        else
        {
            (void)manager;
            (void)slot;
            (void)target;
            return true;
        }
    }

    template<typename Manager>
    bool RegisterRendering(Manager& manager, ERuntimeSystemTarget target = ERuntimeSystemTarget::All)
    {
        return Add<MeshRenderSystem, SpriteRenderSystem, SpriteAnimationSystem, TilemapRenderSystem, AnimationSystem>(manager) &&
            RegisterSlot(manager, ERuntimeSystemSlot::Rendering, target);
    }

    template<typename Manager>
    bool RegisterEffects(Manager& manager, ERuntimeSystemTarget target = ERuntimeSystemTarget::All)
    {
        return Add<ParticleSystem, ActionTimelineSystem, CompositeVFXSystem>(manager) &&
            RegisterSlot(manager, ERuntimeSystemSlot::Effects, target);
    }

    template<typename Manager>
    bool RegisterNavigation(Manager& manager, ERuntimeSystemTarget target = ERuntimeSystemTarget::All)
    {
        return Add<NavigationSystem, AIDecisionSystem>(manager) &&
            RegisterSlot(manager, ERuntimeSystemSlot::Navigation, target);
    }

    template<typename Manager>
    bool RegisterWorld(Manager& manager, ERuntimeSystemTarget target = ERuntimeSystemTarget::All)
    {
        return Add<AudioSystem, TerrainSystem, PhysicsSystem>(manager) &&
            RegisterSlot(manager, ERuntimeSystemSlot::World, target);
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
        constexpr auto target = ERuntimeSystemTarget::Editor;
        return Add<TransformSystem>(manager) &&
            RegisterSlot(manager, ERuntimeSystemSlot::PostTransform, target) &&
            RegisterRendering(manager, target) &&
            RegisterThirdPersonController(manager) &&
            Add<RagdollSystem, BuoyancySystem>(manager) &&
            RegisterEffects(manager, target) &&
            RegisterNetwork(manager) &&
            RegisterNavigation(manager, target) &&
            Add<KinematicCharacterSystem, SpringArmSystem, CameraSystem, LightSystem, UIRenderSystem, UISettingsMenuSystem, UITweenSystem>(manager) &&
            RegisterWorld(manager, target) &&
            RegisterGameplayCombat(manager) &&
            Add<NativeScriptSystem, GraphSystem, SplineFollowSystem>(manager) &&
            RegisterSlot(manager, ERuntimeSystemSlot::PostAll, target);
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
        constexpr auto target = ERuntimeSystemTarget::Client;
        return RegisterView(manager, registerLight) &&
            RegisterSlot(manager, ERuntimeSystemSlot::PostTransform, target) &&
            RegisterRendering(manager, target) &&
            RegisterEffects(manager, target) &&
            RegisterThirdPersonController(manager) &&
            RegisterNavigation(manager, target) &&
            Add<KinematicCharacterSystem, RagdollSystem, BuoyancySystem>(manager) &&
            RegisterNetwork(manager) &&
            Add<UIRenderSystem, UISettingsMenuSystem, UITweenSystem>(manager) &&
            RegisterWorld(manager, target) &&
            RegisterGameplayCombat(manager) &&
            Add<NativeScriptSystem, GraphSystem, SplineFollowSystem>(manager) &&
            RegisterSlot(manager, ERuntimeSystemSlot::PostAll, target);
    }

    // Keep the original common manifest distinct from the Editor and Client lists.
    template<typename Manager>
    bool RegisterCommon(Manager& manager, bool registerLight)
    {
        constexpr auto target = ERuntimeSystemTarget::Common;
        return RegisterView(manager, registerLight) &&
            RegisterSlot(manager, ERuntimeSystemSlot::PostTransform, target) &&
            RegisterRendering(manager, target) &&
            RegisterEffects(manager, target) &&
            RegisterThirdPersonController(manager) &&
            Add<KinematicCharacterSystem, RagdollSystem, BuoyancySystem>(manager) &&
            RegisterNetwork(manager) &&
            Add<UIRenderSystem, UISettingsMenuSystem>(manager) &&
            RegisterWorld(manager, target) &&
            RegisterGameplayCombat(manager) &&
            RegisterNavigation(manager, target) &&
            Add<GraphSystem, SplineFollowSystem>(manager) &&
            RegisterSlot(manager, ERuntimeSystemSlot::PostAll, target);
    }
}

inline EResult RegisterCommonRuntimeSystems(SystemManager& systemManager, bool registerLightSystem = true)
{
    return RuntimeSystemManifest::RegisterCommon(systemManager, registerLightSystem) ? EResult::Success : EResult::Fail;
}

END
