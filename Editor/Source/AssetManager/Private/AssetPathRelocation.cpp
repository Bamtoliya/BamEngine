#include "AssetPathRelocation.h"
#include "Engine_Includes.h"
#include "Functions.h"
#include "AnimatorComponent.h"
#include "ActionTimelineAsset.h"
#include "ActionTimelineComponent.h"
#if BAM_WITH_SIMULATION_MODULE
#include "ArticulatedPolicyPlayerComponent.h"
#endif
#if BAM_WITH_AVATAR_MODULE
#include "Avatar2DComponent.h"
#include "AvatarControllerComponent.h"
#endif
#include "PrefabInstanceComponent.h"
#include "GraphBindingComponent.h"
#include "GraphSystem.h"
#include <algorithm>
#include <entt/entity/registry.hpp>

namespace Editor
{
    bool AssetPathRelocation::Rewrites(const std::filesystem::path& path) const
    {
        if (path.empty())
            return false;
        const auto physical = Engine::PlatformPath::ResolveUri(path);
        return std::ranges::any_of(m_Documents, [&physical](const auto& document)
        {
            return Engine::PlatformPath::IsSamePath(physical, document);
        });
    }

    bool AssetPathRelocation::Affects(const std::filesystem::path& path) const
    {
        if (path.empty())
            return false;
        const auto physical = Engine::PlatformPath::Normalize(Engine::PlatformPath::ResolveUri(path));
        return Engine::PlatformPath::RemapFilePath(physical, m_Changes) != physical || Rewrites(path);
    }

    bool AssetPathRelocation::Add(std::filesystem::path& path)
    {
        if (path.empty())
            return false;
        const auto physical = Engine::PlatformPath::Normalize(Engine::PlatformPath::ResolveUri(path));
        auto mapped = Engine::PlatformPath::RemapFilePath(physical, m_Changes);
        if (physical == mapped)
            return false;
        if (Engine::PlatformPath::IsVirtualUri(path.wstring()))
            mapped = Engine::PlatformPath::ToVirtualUri(mapped);
        m_Updates.emplace_back([&path, mapped = std::move(mapped)]() mutable { path.swap(mapped); });
        return true;
    }

    bool AssetPathRelocation::AddUtf8(std::string& path, bool asUri)
    {
        return Engine::PlatformPath::PrepareUtf8FilePathUpdate(path, m_Changes, m_Utf8Updates, asUri);
    }

    bool AssetPathRelocation::AddTimelineNotifyPaths(std::vector<Engine::TimelineNotifyTrack>& tracks)
    {
        const auto previousSize = m_Utf8Updates.size();
        Engine::ActionTimelineAsset::PrepareNotifyPathRelocation(tracks, m_Changes, m_Utf8Updates);
        return m_Utf8Updates.size() != previousSize;
    }

    void AssetPathRelocation::AddWidePath(std::wstring& path, const std::filesystem::path& physical, bool asUri)
    {
        const auto before = Engine::PlatformPath::Normalize(physical);
        const auto after = Engine::PlatformPath::RemapFilePath(before, m_Changes);
        if (after == before) return;
        auto replacement = asUri ? Engine::PlatformPath::ToVirtualUri(after) : after.wstring();
        m_Updates.emplace_back([&path, replacement = std::move(replacement)]() mutable { path.swap(replacement); });
    }

    bool AssetPathRelocation::PrepareScenePaths(entt::registry& registry)
    {
        for (const auto entity : std::as_const(registry).view<Engine::PrefabInstanceComponent>())
        {
            auto& prefab = registry.get<Engine::PrefabInstanceComponent>(entity);
            AddWidePath(prefab.prefabAssetPath, Engine::PlatformPath::ResolveUri(prefab.prefabAssetPath), true);
        }
        for (const auto entity : std::as_const(registry).view<Engine::GraphBindingComponent>())
        {
            auto& binding = registry.get<Engine::GraphBindingComponent>(entity);
            AddWidePath(binding.graphFile, Engine::GraphSystem::ResolveGraphPath(binding.graphFile), true);
            if (auto* runtime = registry.try_get<Engine::GraphRuntimeState>(entity))
            {
                const std::filesystem::path physical(runtime->sourcePath);
                AddWidePath(runtime->loadedPath, physical, true);
                AddWidePath(runtime->sourcePath, physical, false);
            }
        }
        for (const auto entity : std::as_const(registry).view<Engine::ActionTimelineComponent>())
        {
            auto& timeline = registry.get<Engine::ActionTimelineComponent>(entity);
            AddUtf8(timeline.timelinePath, true);
            AddUtf8(timeline.loadedTimelinePath, true);
        }
        for (const auto entity : std::as_const(registry).view<Engine::AnimatorComponent>())
        {
            auto& animator = registry.get<Engine::AnimatorComponent>(entity);
            AddUtf8(animator.controllerPath, true);
            AddUtf8(animator.loadedControllerPath, true);
        }
#if BAM_WITH_AVATAR_MODULE
        for (const auto entity : std::as_const(registry).view<Engine::AvatarControllerComponent>())
        {
            auto& avatar = registry.get<Engine::AvatarControllerComponent>(entity);
            AddUtf8(avatar.vrmSpringBonePath, true);
        }
        for (const auto entity : std::as_const(registry).view<Engine::Avatar2DComponent>())
        {
            auto& av2d = registry.get<Engine::Avatar2DComponent>(entity);
            AddUtf8(av2d.assetPath, true);
        }
#endif
#if BAM_WITH_SIMULATION_MODULE
        for (const auto entity : std::as_const(registry).view<Engine::ArticulatedPolicyPlayerComponent>())
        {
            auto& player = registry.get<Engine::ArticulatedPolicyPlayerComponent>(entity);
            AddUtf8(player.policyPath, true);
            AddUtf8(player.rigOverridePath, true);
        }
#endif
        return true;
    }

    void AssetPathRelocation::Apply()
    {
        for (auto& update : m_Updates)
            update();
        for (auto& update : m_Utf8Updates)
            update.Apply();
        for (auto& action : m_AfterCommit)
            action();
        m_Updates.clear();
        m_Utf8Updates.clear();
        m_AfterCommit.clear();
    }
}
