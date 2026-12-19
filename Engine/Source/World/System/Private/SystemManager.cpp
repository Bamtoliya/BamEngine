#pragma once
#include "SystemManager.h"
#include "Scene.h"
#if BAM_EDITOR
#include "Logger.h"
#include <chrono>
#include <typeinfo>
#include <utility>
namespace
{
	struct ScopedSystemUpdateTimer
	{
		bool Enabled = false;
		const Engine::ISystem* System = nullptr;
		std::chrono::steady_clock::time_point Start{};

		ScopedSystemUpdateTimer(bool enabled, const Engine::ISystem* system)
			: Enabled(enabled), System(system)
			, Start(enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{})
		{
		}

		~ScopedSystemUpdateTimer()
		{
			if (!Enabled || !System) return;
			const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
			if (elapsed >= 5.0)
				BAM_LOG(Info, "Engine", "UpdateTiming", "First PIE update: {} took {:.2f} ms", typeid(*System).name(), elapsed);
		}
	};
}
#else
namespace
{
	struct ScopedSystemUpdateTimer
	{
		ScopedSystemUpdateTimer(bool, const Engine::ISystem*) {}
	};
}
#endif

IMPLEMENT_SINGLETON(SystemManager)

namespace
{
	thread_local bool t_HasUpdatePhaseMask = false;
	thread_local uint8 t_UpdatePhaseMask = static_cast<uint8>(ESystemPhase::All);
}

SystemManager::ScopedUpdatePhaseMask::ScopedUpdatePhaseMask(uint8 phaseMask) noexcept
	: m_HadPrevious(t_HasUpdatePhaseMask)
	, m_PreviousMask(t_UpdatePhaseMask)
{
	t_HasUpdatePhaseMask = true;
	t_UpdatePhaseMask = phaseMask;
}

SystemManager::ScopedUpdatePhaseMask::~ScopedUpdatePhaseMask() noexcept
{
	t_HasUpdatePhaseMask = m_HadPrevious;
	t_UpdatePhaseMask = m_PreviousMask;
}

bool SystemManager::IsGameplayUpdateAllowed() noexcept
{
	if (t_HasUpdatePhaseMask)
		return (t_UpdatePhaseMask & static_cast<uint8>(ESystemPhase::Gameplay)) != 0;
	return !IsCreated() || (Get().GetUpdatePhaseMask() & static_cast<uint8>(ESystemPhase::Gameplay)) != 0;
}

EResult SystemManager::Initialize(void* arg)
{
	return EResult::Success;
}

void SystemManager::Free()
{
	ClearSystems();
}

void SystemManager::FixedUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	if (!std::isfinite(dt) || dt <= 0.f)
		return;

	for (ISystem* system : m_Systems)
	{
		if (system->IsActive())
			system->OnFixedUpdate(registry, activeScenes, dt);
	}

	for (ISystem* system : m_Systems)
	{
		if (system->IsActive())
			system->OnPostFixedUpdate(registry, activeScenes, dt);
	}
}

void SystemManager::Update(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt, uint8 phaseMask)
{
	m_UpdatePhaseMask = phaseMask;
	ScopedUpdatePhaseMask phaseScope(phaseMask);
	bool measure = false;
	BAM_EDITOR_ONLY(measure = std::exchange(m_UpdateTimingRequested, false));
	for (ISystem* system : m_Systems)
	{
		if (!system->IsActive() || !(system->GetExecutionPhases() & phaseMask)) continue;

		ScopedSystemUpdateTimer timer(measure, system);
		system->OnUpdate(registry, activeScenes, dt);
	}
}

void SystemManager::LateUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	for (ISystem* system : m_Systems)
	{
		if (system->IsActive())
			system->OnLateUpdate(registry, activeScenes, dt);
	}
}

void SystemManager::Submit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	for (ISystem* system : m_Systems)
	{
		if (system->IsActive())
			system->OnSubmit(registry, activeScenes, dt);
	}
}

void SystemManager::InitializeSystems()
{
	for (ISystem* system : m_Systems)
	{
		system->OnAwake();
		system->OnInitialize();
	}
}

void SystemManager::ClearSystems()
{
	auto systems = std::move(m_Systems);
	m_Systems.clear();
	m_SystemMap.clear();

	for (ISystem* system : systems)
	{
		if (system)
			system->OnFree();
		Safe_Release(system);
	}
}


