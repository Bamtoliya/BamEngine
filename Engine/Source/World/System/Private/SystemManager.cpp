#pragma once
#include "SystemManager.h"
#include "EngineServiceSlot.h"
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

namespace { Engine::EngineServiceSlot<SystemManager> s_SystemManagerSlot; }

SystemManager* SystemManager::CreateInstance(void* arg)
{
	auto* instance = new SystemManager();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void SystemManager::BindActiveInstance(SystemManager* instance) noexcept { s_SystemManagerSlot.Bind(instance); }
void SystemManager::UnbindActiveInstance(SystemManager* instance) noexcept { s_SystemManagerSlot.Unbind(instance); }
SystemManager* SystemManager::Create(void* arg) { return s_SystemManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
SystemManager& SystemManager::Get() { return s_SystemManagerSlot.GetRequired(); }
int32_t SystemManager::Destroy() { return s_SystemManagerSlot.DestroyActive(); }
bool SystemManager::IsCreated() noexcept { return s_SystemManagerSlot.IsBound(); }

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

	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		system->OnFixedUpdate(registry, activeScenes, dt);
	}, static_cast<uint8>(ESystemPhase::All), false);

	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		system->OnPostFixedUpdate(registry, activeScenes, dt);
	}, static_cast<uint8>(ESystemPhase::All), false);
}

void SystemManager::Update(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt, uint8 phaseMask)
{
	m_UpdatePhaseMask = phaseMask;
	ScopedUpdatePhaseMask phaseScope(phaseMask);
	bool measure = false;
	BAM_EDITOR_ONLY(measure = std::exchange(m_UpdateTimingRequested, false));
	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		ScopedUpdatePhaseMask workerPhaseScope(phaseMask);
		ScopedSystemUpdateTimer timer(measure, system);
		system->OnUpdate(registry, activeScenes, dt);
	}, phaseMask, true);
}

void SystemManager::LateUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		system->OnLateUpdate(registry, activeScenes, dt);
	}, static_cast<uint8>(ESystemPhase::All), false);
}

void SystemManager::Submit(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		system->OnSubmit(registry, activeScenes, dt);
	}, static_cast<uint8>(ESystemPhase::All), false);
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
	m_Scheduler.MarkDirty();

	for (ISystem* system : systems)
	{
		if (system)
			system->OnFree();
		Safe_Release(system);
	}
}


