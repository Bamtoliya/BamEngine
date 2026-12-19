#include "World.h"
#include "SystemManager.h"
#include <algorithm>
#include <atomic>
#include <cmath>

BEGIN(Engine)

namespace
{
	std::atomic<uint64> g_NextWorldId{ 1 };
}

bool WorldTimeState::SetFixedStep(f32 step) noexcept
{
	if (!std::isfinite(step) || step < MinFixedStep)
		return false;
	FixedStep = step;
	return true;
}

bool WorldTimeState::SetTimeScale(f32 scale) noexcept
{
	if (!std::isfinite(scale))
		return false;
	TimeScale = std::clamp(scale, MinTimeScale, MaxTimeScale);
	return true;
}

uint32 WorldTimeState::Advance(f32 unscaledDt, uint32 maxFixedSteps) noexcept
{
	if (!std::isfinite(unscaledDt) || unscaledDt < 0.0f)
		unscaledDt = 0.0f;

	UnscaledDeltaTime = unscaledDt;
	if (Paused)
	{
		DeltaTime = 0.0f;
		return 0;
	}

	const f64 scaledDt = static_cast<f64>(unscaledDt) * static_cast<f64>(TimeScale);
	DeltaTime = static_cast<f32>(scaledDt);
	TotalTime += scaledDt;
	++TickCount;

	if (FixedStep < MinFixedStep || scaledDt <= 0.0)
		return 0;

	FixedAccumulator = std::min(FixedAccumulator + scaledDt, MaxAccumulatedTime);
	uint32 steps = 0;
	while (FixedAccumulator + 1.0e-7 >= static_cast<f64>(FixedStep) && steps < maxFixedSteps)
	{
		FixedAccumulator = std::max(0.0, FixedAccumulator - static_cast<f64>(FixedStep));
		++steps;
	}

	if (steps == maxFixedSteps && FixedAccumulator >= static_cast<f64>(FixedStep))
	{
		const f64 dropped = FixedAccumulator;
		FixedAccumulator = 0.0;
		TotalTime = std::max(0.0, TotalTime - dropped);
	}

	FixedTickCount += steps;
	return steps;
}

void WorldTimeState::Reset() noexcept
{
	DeltaTime = 0.0f;
	UnscaledDeltaTime = 0.0f;
	TotalTime = 0.0;
	FixedAccumulator = 0.0;
	TickCount = 0;
	FixedTickCount = 0;
}

World::World(WorldCreateDesc desc)
	: World(std::move(desc.Name), desc.DefaultPhaseMask)
{
}

World::World(wstring name, uint8 defaultPhaseMask)
	: m_WorldId(g_NextWorldId.fetch_add(1, std::memory_order_relaxed))
	, m_Name(std::move(name))
	, m_DefaultPhaseMask(defaultPhaseMask)
	, m_LastUpdatePhaseMask(defaultPhaseMask)
{
}

World::~World()
{
	Shutdown();
}

void World::Shutdown()
{
	ClearScenes();
	ClearSystems();
	m_GlobalRegistry.clear();
	m_Time.Reset();
}

Scene* World::CreateScene(const wstring& name, bool setAsCurrent)
{
	SceneCreateDesc desc{};
	desc.name = name;
	Scene* scene = Scene::Create(&desc);
	if (!scene)
		return nullptr;

	if (IsFailure(AddScene(scene, setAsCurrent)))
	{
		Safe_Release(scene);
		return nullptr;
	}

	// AddScene이 참조를 보유했으므로 Create의 초기 참조는 균형을 맞춘다.
	Safe_Release(scene);
	return m_Scenes.back();
}

EResult World::AddScene(Scene* scene, bool setAsCurrent)
{
	if (!scene)
		return EResult::InvalidArgument;

	if (std::find(m_Scenes.begin(), m_Scenes.end(), scene) == m_Scenes.end())
	{
		Safe_AddRef(scene);
		m_Scenes.push_back(scene);
	}

	if (setAsCurrent || !m_CurrentScene)
		m_CurrentScene = scene;

	return EResult::Success;
}

EResult World::RemoveScene(Scene* scene)
{
	if (!scene)
		return EResult::InvalidArgument;

	const auto it = std::find(m_Scenes.begin(), m_Scenes.end(), scene);
	if (it == m_Scenes.end())
		return EResult::Fail;

	m_Scenes.erase(it);
	if (m_CurrentScene == scene)
		m_CurrentScene = m_Scenes.empty() ? nullptr : m_Scenes.back();

	Safe_Release(scene);
	return EResult::Success;
}

EResult World::SetCurrentScene(Scene* scene)
{
	if (!scene)
	{
		m_CurrentScene = nullptr;
		return EResult::Success;
	}

	if (std::find(m_Scenes.begin(), m_Scenes.end(), scene) == m_Scenes.end())
		return EResult::Fail;

	m_CurrentScene = scene;
	return EResult::Success;
}

std::vector<Scene*> World::GetActiveScenes() const
{
	std::vector<Scene*> active;
	active.reserve(m_Scenes.size());
	for (Scene* scene : m_Scenes)
	{
		if (scene && scene->IsActive())
			active.push_back(scene);
	}
	return active;
}

void World::ClearScenes()
{
	auto scenes = std::move(m_Scenes);
	m_Scenes.clear();
	m_CurrentScene = nullptr;

	for (Scene* scene : scenes)
		Safe_Release(scene);
}

void World::InitializeSystems()
{
	for (ISystem* system : m_Systems)
	{
		if (!system) continue;
		system->OnAwake();
		system->OnInitialize();
	}
}

void World::ClearSystems()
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

void World::Tick(f32 unscaledDt, uint32 maxFixedSteps)
{
	Tick(unscaledDt, GetDefaultPhaseMask(), maxFixedSteps);
}

void World::Tick(f32 unscaledDt, uint8 phaseMask, uint32 maxFixedSteps)
{
	const uint32 fixedSteps = m_Time.Advance(unscaledDt, maxFixedSteps);

	if ((phaseMask & static_cast<uint8>(ESystemPhase::Gameplay)) != 0)
	{
		for (uint32 i = 0; i < fixedSteps; ++i)
			FixedUpdate(m_Time.FixedStep);
	}

	const f32 updateDt = m_Time.Paused ? 0.0f : m_Time.DeltaTime;
	Update(updateDt, phaseMask);
	LateUpdate(updateDt);
}

void World::FixedUpdate(f32 fixedDt)
{
	if (!std::isfinite(fixedDt) || fixedDt <= 0.0f)
		return;

	const auto activeScenes = GetActiveScenes();
	for (Scene* scene : activeScenes)
	{
		if (scene && !scene->IsPaused())
			scene->FixedUpdate(fixedDt);
	}

	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		system->OnFixedUpdate(m_GlobalRegistry, activeScenes, fixedDt);
	}, static_cast<uint8>(ESystemPhase::All), false);

	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		system->OnPostFixedUpdate(m_GlobalRegistry, activeScenes, fixedDt);
	}, static_cast<uint8>(ESystemPhase::All), false);
}

void World::Update(f32 dt, uint8 phaseMask)
{
	m_LastUpdatePhaseMask = phaseMask;
	SystemManager::ScopedUpdatePhaseMask phaseScope(phaseMask);

	const auto activeScenes = GetActiveScenes();
	for (Scene* scene : activeScenes)
	{
		if (scene && !scene->IsPaused())
			scene->Update(dt);
	}

	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		SystemManager::ScopedUpdatePhaseMask workerPhaseScope(phaseMask);
		system->OnUpdate(m_GlobalRegistry, activeScenes, dt);
	}, phaseMask, true);
}

void World::LateUpdate(f32 dt)
{
	const auto activeScenes = GetActiveScenes();
	for (Scene* scene : activeScenes)
	{
		if (scene && !scene->IsPaused())
			scene->LateUpdate(dt);
	}

	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		system->OnLateUpdate(m_GlobalRegistry, activeScenes, dt);
	}, static_cast<uint8>(ESystemPhase::All), false);
}

void World::Submit(f32 dt)
{
	const auto activeScenes = GetActiveScenes();
	m_Scheduler.Execute(m_Systems, [&](ISystem* system)
	{
		system->OnSubmit(m_GlobalRegistry, activeScenes, dt);
	}, static_cast<uint8>(ESystemPhase::All), false);
}

END
