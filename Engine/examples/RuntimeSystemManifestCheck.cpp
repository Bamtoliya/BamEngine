#include "RuntimeSystemManifest.h"
#include "RuntimeSystemRegistry.h"
#if BAM_WITH_AVATAR_MODULE
#include "AvatarSystem.h"
#endif
#if BAM_WITH_TILEMAP_MODULE
#include "TilemapRenderSystem.h"
#endif
#if BAM_WITH_TIMELINE_MODULE
#include "ActionTimelineSystem.h"
#endif
#if BAM_WITH_AI_MODULE
#include "AIDecisionSystem.h"
#endif
#if BAM_WITH_NETWORK_MODULE
#include "NetworkSystem.h"
#endif
#if BAM_WITH_NAVIGATION_MODULE
#include "NavigationSystem.h"
#endif
#if BAM_WITH_SPLINE_MODULE
#include "SplineFollowSystem.h"
#endif
#if BAM_WITH_TERRAIN_MODULE
#include "TerrainSystem.h"
#endif
#include "EngineContext.h"
#include "RuntimeLifecycleHooks.h"
#include "LocalizationCatalogRegistry.h"
#include "LocalizationManager.h"
#include "EventBindingSystem.h"
#include "PhysicsSystem.h"
#include "SceneManager.h"
#include "Scene.h"
#include "NativeScriptSystem.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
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

        bool AddSystemByType(std::type_index typeIndex)
        {
            Attempts.push_back(typeIndex);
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

    bool CheckGraphDecouplingHooks()
    {
        // 1. EventBindingSystem::SetGraphEventBridge
        static std::string s_DispatchedTag;
        static int s_DispatchCount = 0;
        s_DispatchedTag.clear();
        s_DispatchCount = 0;

        EventBindingSystem::SetGraphEventBridge({
            [](Scene&, entt::entity, std::string_view tag) {
                ++s_DispatchCount;
                s_DispatchedTag = std::string(tag);
            },
            [](const entt::registry*, entt::entity) -> std::vector<std::string> {
                return { "OnInteract", "OnWave6" };
            }
        });

        const auto candidates = EventBindingSystem::GetTargetCandidates(EEventBindingKind::Graph);
        if (candidates.size() != 2 || candidates[0] != "OnInteract" || candidates[1] != "OnWave6")
        {
            std::cerr << "EventBindingSystem GraphEventBridge GetTargetCandidates mismatch\n";
            EventBindingSystem::SetGraphEventBridge({});
            return false;
        }

        // 2. PhysicsSystem::SetExternalTriggerDispatcher + EventBindingSystem::Dispatch
        Scene* scene = Scene::Create();
        if (!scene)
        {
            std::cerr << "Failed to create test Scene for decoupling hook check\n";
            EventBindingSystem::SetGraphEventBridge({});
            return false;
        }

        auto& world = scene->GetRegistry();
        const entt::entity entityA = world.create();
        const entt::entity entityB = world.create();
        auto& bindings = world.emplace<EventBindingComponent>(entityA);
        bindings.bindings.push_back({ std::string(EventBindingSystem::TriggerEnter), EEventBindingKind::Graph, "OnWave6" });

        static int s_TriggerHookCount = 0;
        static ETriggerEventType s_TriggerHookType = ETriggerEventType::Exit;
        s_TriggerHookCount = 0;
        s_TriggerHookType = ETriggerEventType::Exit;

        PhysicsSystem::SetExternalTriggerDispatcher([](Scene&, entt::entity self, entt::entity other, ETriggerEventType type) {
            if (self != entt::null && other != entt::null)
            {
                ++s_TriggerHookCount;
                s_TriggerHookType = type;
            }
        });

        const std::vector<TriggerEvent> events{ TriggerEvent{ entityA, entityB, ETriggerEventType::Enter } };
        PhysicsSystem::DispatchTriggerEvents(*scene, events);

        PhysicsSystem::SetExternalTriggerDispatcher(nullptr);
        EventBindingSystem::SetGraphEventBridge({});

        if (s_TriggerHookCount != 2 || s_TriggerHookType != ETriggerEventType::Enter ||
            s_DispatchCount != 1 || s_DispatchedTag != "OnWave6")
        {
            std::cerr << "PhysicsSystem/EventBindingSystem decoupling dispatch mismatch\n";
            Safe_Release(scene);
            return false;
        }

        // 3. SceneManager::RegisterScenePreparedCallback / UnregisterScenePreparedCallback
        int ownerToken = 0;
        static int s_PreparedCount = 0;
        s_PreparedCount = 0;
        SceneManager::RegisterScenePreparedCallback(&ownerToken, [](Scene&) { ++s_PreparedCount; });
        SceneManager::RegisterScenePreparedCallback(&ownerToken, [](Scene&) { s_PreparedCount += 10; });
        SceneManager::UnregisterScenePreparedCallback(&ownerToken);

        Safe_Release(scene);
        return true;
    }

    bool CheckRuntimeSystemRegistry()
    {
#if BAM_WITH_AVATAR_MODULE
        if (!RuntimeSystemRegistry::IsRegistered("AvatarSystem"))
        {
            std::cerr << "[FAIL] AvatarSystem must be self-registered in RuntimeSystemRegistry.\n";
            return false;
        }

        // 중복 이름 등록 차단 및 우선순위·타깃 마스크 필터링 검증
        RuntimeSystemRegistration dupReg;
        dupReg.Name = "AvatarSystem";
        dupReg.Slot = ERuntimeSystemSlot::Rendering;
        dupReg.Factory = [](SystemManager&) { return true; };
        if (RuntimeSystemRegistry::Register(dupReg) != InvalidRuntimeSystemHandle)
        {
            std::cerr << "[FAIL] Duplicate RuntimeSystemRegistry name must be rejected.\n";
            return false;
        }
#else
        if (RuntimeSystemRegistry::IsRegistered("AvatarSystem"))
        {
            std::cerr << "[FAIL] AvatarSystem must not be registered when BAM_WITH_AVATAR_MODULE=0.\n";
            return false;
        }
#endif

        std::vector<std::string> visitedOrder;
        RuntimeSystemRegistration regB;
        regB.Name = "TestModB";
        regB.Slot = ERuntimeSystemSlot::PostAll;
        regB.Priority = 10;
        regB.TargetMask = static_cast<uint8>(ERuntimeSystemTarget::Editor);
        regB.TypeIndex = std::type_index(typeid(int));
        regB.Factory = [](SystemManager&) { return true; };

        RuntimeSystemRegistration regA;
        regA.Name = "TestModA";
        regA.Slot = ERuntimeSystemSlot::PostAll;
        regA.Priority = -5;
        regA.TargetMask = static_cast<uint8>(ERuntimeSystemTarget::All);
        regA.TypeIndex = std::type_index(typeid(double));
        regA.Factory = [](SystemManager&) { return true; };

        const auto handleB = RuntimeSystemRegistry::Register(std::move(regB));
        const auto handleA = RuntimeSystemRegistry::Register(std::move(regA));
        if (handleA == InvalidRuntimeSystemHandle || handleB == InvalidRuntimeSystemHandle)
        {
            std::cerr << "[FAIL] RuntimeSystemRegistry test registration failed.\n";
            return false;
        }

        RuntimeSystemRegistry::VisitSlot(ERuntimeSystemSlot::PostAll, ERuntimeSystemTarget::Editor,
            [&](const RuntimeSystemRegistration& reg)
            {
                if (reg.Name == "TestModA" || reg.Name == "TestModB")
                    visitedOrder.push_back(reg.Name);
                return true;
            });

        std::vector<std::string> clientOrder;
        RuntimeSystemRegistry::VisitSlot(ERuntimeSystemSlot::PostAll, ERuntimeSystemTarget::Client,
            [&](const RuntimeSystemRegistration& reg)
            {
                if (reg.Name == "TestModA" || reg.Name == "TestModB")
                    clientOrder.push_back(reg.Name);
                return true;
            });

        const bool unregOk = RuntimeSystemRegistry::Unregister(handleA) &&
            RuntimeSystemRegistry::Unregister(handleB) &&
            !RuntimeSystemRegistry::Unregister(handleA);

        if (!unregOk || visitedOrder != std::vector<std::string>{ "TestModA", "TestModB" } ||
            clientOrder != std::vector<std::string>{ "TestModA" })
        {
            std::cerr << "[FAIL] RuntimeSystemRegistry priority/target filtering or unregister mismatch.\n";
            return false;
        }

        return true;
    }

    bool CheckLocalizationCatalogRegistry()
    {
        const auto tempCsvPath = std::filesystem::temp_directory_path() / L"bam_p0_loc_test.csv";
        {
            std::ofstream out(tempCsvPath, std::ios::binary);
            out << "Group,Key,English,Korean\n"
                << "P0Mod,Hello,\"Hello Module\",\"안녕 모듈\"\n";
        }

        const auto handle = LocalizationCatalogRegistry::RegisterCatalog("P0TestMod", tempCsvPath.wstring(), 5);
        if (handle == InvalidLocalizationCatalogHandle || !LocalizationCatalogRegistry::IsRegistered(tempCsvPath.wstring()))
        {
            std::error_code ec;
            std::filesystem::remove(tempCsvPath, ec);
            std::cerr << "[FAIL] LocalizationCatalogRegistry::RegisterCatalog failed.\n";
            return false;
        }

        const bool createdHere = !LocalizationManager::IsCreated();
        LocalizationManager* loc = createdHere ? LocalizationManager::Create() : &LocalizationManager::Get();
        const EResult loadRes = loc->LoadData();
        loc->SetCurrentLanguage(ELocalizationLanguage::Korean);
        const std::string koText = loc->GetText("P0Mod.Hello");
        loc->SetCurrentLanguage(ELocalizationLanguage::English);
        const std::string enText = loc->GetText("P0Mod.Hello");

        const bool unregOk = LocalizationCatalogRegistry::UnregisterCatalog(handle);
        if (createdHere)
            LocalizationManager::Destroy();

        std::error_code ec;
        std::filesystem::remove(tempCsvPath, ec);

        if (loadRes != EResult::Success || !unregOk || koText != "안녕 모듈" || enText != "Hello Module")
        {
            std::cerr << "[FAIL] LocalizationCatalogRegistry CSV merge mismatch (ko='" << koText << "', en='" << enText << "').\n";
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
        TransformSystem, MeshRenderSystem, SpriteRenderSystem, SpriteAnimationSystem, AnimationSystem,
#if BAM_WITH_TILEMAP_MODULE
        TilemapRenderSystem,
#endif
#if BAM_WITH_AVATAR_MODULE
        AvatarSystem,
#endif
#if BAM_WITH_GAMEPLAY_PACK
        ThirdPersonControllerSystem,
#endif
        RagdollSystem, BuoyancySystem, ParticleSystem, CompositeVFXSystem, ScreenEffectSystem,
#if BAM_WITH_TIMELINE_MODULE
        ActionTimelineSystem,
#endif
#if BAM_WITH_NETWORK_MODULE
        NetworkSystem,
#endif
#if BAM_WITH_NAVIGATION_MODULE
        NavigationSystem,
#endif
#if BAM_WITH_AI_MODULE
        AIDecisionSystem,
#endif
        KinematicCharacterSystem, SpringArmSystem, CameraSystem, LightSystem,
        UIRenderSystem, UISettingsMenuSystem, UITweenSystem,
        AudioSystem,
#if BAM_WITH_TERRAIN_MODULE
        TerrainSystem,
#endif
        PhysicsSystem,
#if BAM_WITH_GAMEPLAY_PACK
        GameplayCombatSystem,
#endif
        NativeScriptSystem, GraphSystem
#if BAM_WITH_SPLINE_MODULE
        , SplineFollowSystem
#endif
        >();

    if (!CheckRegistration("Editor",
            [](auto& manager) { return RuntimeSystemManifest::RegisterEditor(manager); }, editorOrder))
        return 1;
#endif

    auto clientOrder = SystemOrder<
        TransformSystem, SpringArmSystem, CameraSystem, LightSystem, MeshRenderSystem, SpriteRenderSystem,
        SpriteAnimationSystem, AnimationSystem,
#if BAM_WITH_TILEMAP_MODULE
        TilemapRenderSystem,
#endif
#if BAM_WITH_AVATAR_MODULE
        AvatarSystem,
#endif
        ParticleSystem, CompositeVFXSystem, ScreenEffectSystem,
#if BAM_WITH_TIMELINE_MODULE
        ActionTimelineSystem,
#endif
#if BAM_WITH_GAMEPLAY_PACK
        ThirdPersonControllerSystem,
#endif
#if BAM_WITH_NAVIGATION_MODULE
        NavigationSystem,
#endif
#if BAM_WITH_AI_MODULE
        AIDecisionSystem,
#endif
        KinematicCharacterSystem, RagdollSystem, BuoyancySystem,
#if BAM_WITH_NETWORK_MODULE
        NetworkSystem,
#endif
        UIRenderSystem, UISettingsMenuSystem, UITweenSystem, AudioSystem,
#if BAM_WITH_TERRAIN_MODULE
        TerrainSystem,
#endif
        PhysicsSystem,
#if BAM_WITH_GAMEPLAY_PACK
        GameplayCombatSystem,
#endif
        NativeScriptSystem, GraphSystem
#if BAM_WITH_SPLINE_MODULE
        , SplineFollowSystem
#endif
        >();

    if (!CheckRegistration("Client with light",
            [](auto& manager) { return RuntimeSystemManifest::RegisterClient(manager, true); }, clientOrder))
        return 1;
    std::erase(clientOrder, std::type_index(typeid(LightSystem)));
    if (!CheckRegistration("Client without light",
            [](auto& manager) { return RuntimeSystemManifest::RegisterClient(manager, false); }, clientOrder))
        return 1;

    auto commonOrder = SystemOrder<
        TransformSystem, SpringArmSystem, CameraSystem, LightSystem, MeshRenderSystem, SpriteRenderSystem,
        SpriteAnimationSystem, AnimationSystem,
#if BAM_WITH_TILEMAP_MODULE
        TilemapRenderSystem,
#endif
#if BAM_WITH_AVATAR_MODULE
        AvatarSystem,
#endif
        ParticleSystem, CompositeVFXSystem, ScreenEffectSystem,
#if BAM_WITH_TIMELINE_MODULE
        ActionTimelineSystem,
#endif
#if BAM_WITH_GAMEPLAY_PACK
        ThirdPersonControllerSystem,
#endif
        KinematicCharacterSystem, RagdollSystem, BuoyancySystem,
#if BAM_WITH_NETWORK_MODULE
        NetworkSystem,
#endif
        UIRenderSystem, UISettingsMenuSystem, AudioSystem,
#if BAM_WITH_TERRAIN_MODULE
        TerrainSystem,
#endif
        PhysicsSystem,
#if BAM_WITH_GAMEPLAY_PACK
        GameplayCombatSystem,
#endif
#if BAM_WITH_NAVIGATION_MODULE
        NavigationSystem,
#endif
#if BAM_WITH_AI_MODULE
        AIDecisionSystem,
#endif
        GraphSystem
#if BAM_WITH_SPLINE_MODULE
        , SplineFollowSystem
#endif
        >();

    if (!CheckRegistration("Common with light",
            [](auto& manager) { return RuntimeSystemManifest::RegisterCommon(manager, true); }, commonOrder))
        return 1;
    std::erase(commonOrder, std::type_index(typeid(LightSystem)));
    if (!CheckRegistration("Common without light",
            [](auto& manager) { return RuntimeSystemManifest::RegisterCommon(manager, false); }, commonOrder))
        return 1;

    if (!CheckRuntimeContextAndLifecycleHooks())
        return 1;

    if (!CheckGraphDecouplingHooks())
        return 1;

    if (!CheckRuntimeSystemRegistry())
        return 1;

    if (!CheckLocalizationCatalogRegistry())
        return 1;

    return 0;
}
