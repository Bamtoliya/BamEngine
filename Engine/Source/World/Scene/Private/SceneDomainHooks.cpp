#include "SceneDomainHooks.h"
#include <algorithm>
#include <vector>

BEGIN(Engine)

namespace
{
	SceneNavigationHooks g_NavigationHooks{};
	SceneRenderArchiveHooks g_RenderArchiveHooks{};
	SceneUIHierarchyHooks g_UIHierarchyHooks{};

	struct SceneOpenedEntry
	{
		const void* Owner = nullptr;
		SceneDomainHooks::SceneOpenedCallback Callback = nullptr;
	};

	std::vector<SceneOpenedEntry>& SceneOpenedHooks()
	{
		static std::vector<SceneOpenedEntry> s_Hooks;
		return s_Hooks;
	}
}

void SceneDomainHooks::SetNavigationHooks(const SceneNavigationHooks& hooks) noexcept
{
	g_NavigationHooks = hooks;
}

const SceneNavigationHooks& SceneDomainHooks::GetNavigationHooks() noexcept
{
	return g_NavigationHooks;
}

void SceneDomainHooks::SetRenderArchiveHooks(const SceneRenderArchiveHooks& hooks) noexcept
{
	g_RenderArchiveHooks = hooks;
}

const SceneRenderArchiveHooks& SceneDomainHooks::GetRenderArchiveHooks() noexcept
{
	return g_RenderArchiveHooks;
}

void SceneDomainHooks::SetUIHierarchyHooks(const SceneUIHierarchyHooks& hooks) noexcept
{
	g_UIHierarchyHooks = hooks;
}

const SceneUIHierarchyHooks& SceneDomainHooks::GetUIHierarchyHooks() noexcept
{
	return g_UIHierarchyHooks;
}

void SceneDomainHooks::RegisterSceneOpenedHook(const void* owner, SceneOpenedCallback callback)
{
	if (!owner || !callback)
		return;
	auto& hooks = SceneOpenedHooks();
	for (auto& entry : hooks)
	{
		if (entry.Owner == owner)
		{
			entry.Callback = callback;
			return;
		}
	}
	hooks.push_back({ owner, callback });
}

void SceneDomainHooks::UnregisterSceneOpenedHook(const void* owner)
{
	auto& hooks = SceneOpenedHooks();
	std::erase_if(hooks, [owner](const SceneOpenedEntry& entry) { return entry.Owner == owner; });
}

void SceneDomainHooks::InvokeSceneOpenedHooks(Scene& scene)
{
	const auto snapshot = SceneOpenedHooks();
	for (const auto& entry : snapshot)
	{
		if (entry.Callback)
			entry.Callback(scene);
	}
}

END
