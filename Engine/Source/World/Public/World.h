#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Scene.h"
#include "System.h"
#include "SystemPhase.h"
#include "SystemScheduler.h"
#include <entt/core/type_info.hpp>
#include <entt/entity/registry.hpp>
#include <algorithm>
#include <cstdint>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

BEGIN(Engine)

struct WorldCreateDesc
{
	wstring Name = L"World";
	uint8 DefaultPhaseMask = static_cast<uint8>(ESystemPhase::All);
};

struct ENGINE_API WorldTimeState
{
	static constexpr f32 DefaultFixedStep = 1.0f / 60.0f;
	static constexpr f32 MinFixedStep = 0.001f;
	static constexpr f64 MaxAccumulatedTime = 0.5;
	static constexpr f32 MinTimeScale = 0.0f;
	static constexpr f32 MaxTimeScale = 10.0f;

	f32 DeltaTime = 0.0f;
	f32 UnscaledDeltaTime = 0.0f;
	f64 TotalTime = 0.0;
	f32 FixedStep = DefaultFixedStep;
	f64 FixedAccumulator = 0.0;
	f32 TimeScale = 1.0f;
	uint64 TickCount = 0;
	uint64 FixedTickCount = 0;
	bool Paused = false;

	bool SetFixedStep(f32 step) noexcept;
	bool SetTimeScale(f32 scale) noexcept;
	// 고정 스텝 누적기를 진행하고 이번 프레임에 실행할 FixedUpdate 횟수를 반환한다.
	uint32 Advance(f32 unscaledDt, uint32 maxFixedSteps = 8) noexcept;
	void Reset() noexcept;
};

// 독립적인 Scene, GlobalRegistry, WorldTimeState, ISystem 파이프라인을 소유하는 격리 월드 컨테이너.
// 호스트(클라이언트·에디터·시뮬레이터)가 주입한 DefaultPhaseMask에 따라 실행 범위를 제어하며,
// 전역 싱글턴(SceneManager/SystemManager/TimeManager)이나 호스트 전용 상태 개념에 의존하지 않는다.
class ENGINE_API World final
{
public:
	explicit World(WorldCreateDesc desc = {});
	World(wstring name, uint8 defaultPhaseMask = static_cast<uint8>(ESystemPhase::All));
	~World();

	World(const World&) = delete;
	World& operator=(const World&) = delete;
	World(World&&) = delete;
	World& operator=(World&&) = delete;

	void Shutdown();

	[[nodiscard]] uint64 GetId() const noexcept { return m_WorldId; }
	[[nodiscard]] const wstring& GetName() const noexcept { return m_Name; }
	void SetName(wstring name) { m_Name = std::move(name); }
	[[nodiscard]] uint8 GetDefaultPhaseMask() const noexcept { return m_DefaultPhaseMask; }
	void SetDefaultPhaseMask(uint8 phaseMask) noexcept { m_DefaultPhaseMask = phaseMask; }
	[[nodiscard]] bool IsGameplayPhaseEnabled() const noexcept
	{
		return (m_DefaultPhaseMask & static_cast<uint8>(ESystemPhase::Gameplay)) != 0;
	}

	// ── Scene Ownership (isolated per World) ──
	Scene* CreateScene(const wstring& name = L"Scene", bool setAsCurrent = true);
	EResult AddScene(Scene* scene, bool setAsCurrent = false);
	EResult RemoveScene(Scene* scene);
	EResult SetCurrentScene(Scene* scene);
	[[nodiscard]] Scene* GetCurrentScene() const noexcept { return m_CurrentScene; }
	[[nodiscard]] const std::vector<Scene*>& GetScenes() const noexcept { return m_Scenes; }
	[[nodiscard]] std::vector<Scene*> GetActiveScenes() const;
	void ClearScenes();

	// ── Registry & World-Scoped Context ──
	[[nodiscard]] entt::registry& GetGlobalRegistry() noexcept { return m_GlobalRegistry; }
	[[nodiscard]] const entt::registry& GetGlobalRegistry() const noexcept { return m_GlobalRegistry; }
	[[nodiscard]] entt::registry::context& GetContext() noexcept { return m_GlobalRegistry.ctx(); }
	[[nodiscard]] const entt::registry::context& GetContext() const noexcept { return m_GlobalRegistry.ctx(); }

	// ── Isolated Time State ──
	[[nodiscard]] WorldTimeState& GetTime() noexcept { return m_Time; }
	[[nodiscard]] const WorldTimeState& GetTime() const noexcept { return m_Time; }
	bool SetTimeScale(f32 scale) noexcept { return m_Time.SetTimeScale(scale); }
	bool SetFixedStep(f32 step) noexcept { return m_Time.SetFixedStep(step); }
	void SetPaused(bool paused) noexcept { m_Time.Paused = paused; }
	[[nodiscard]] bool IsPaused() const noexcept { return m_Time.Paused; }

	// ── Isolated System Pipeline ──
	template<typename T, typename... Args>
	T* AddSystem(Args&&... args)
	{
		static_assert(std::is_base_of_v<ISystem, T>, "T must derive from ISystem");

		const entt::id_type typeId = entt::type_hash<T>::value();
		if (const auto it = m_SystemMap.find(typeId); it != m_SystemMap.end())
			return static_cast<T*>(it->second);

		T* system = T::Create(std::forward<Args>(args)...);
		if (!system)
			return nullptr;

		system->SetSystemTypeId(typeId);
		Detail::RegisterSystemTypeAlias(typeid(T), typeId);
		m_Systems.push_back(system);
		m_SystemMap.emplace(typeId, system);
		m_Scheduler.MarkDirty();
		return system;
	}

	template<typename T>
	void RemoveSystem()
	{
		const entt::id_type typeId = entt::type_hash<T>::value();
		const auto it = m_SystemMap.find(typeId);
		if (it == m_SystemMap.end())
			return;

		ISystem* system = it->second;
		m_Systems.erase(std::remove(m_Systems.begin(), m_Systems.end(), system), m_Systems.end());
		m_SystemMap.erase(it);
		m_Scheduler.MarkDirty();
		if (system)
			system->OnFree();
		Safe_Release(system);
	}

	template<typename T>
	[[nodiscard]] T* GetSystem() const
	{
		const entt::id_type typeId = entt::type_hash<T>::value();
		const auto it = m_SystemMap.find(typeId);
		return it != m_SystemMap.end() ? static_cast<T*>(it->second) : nullptr;
	}

	[[nodiscard]] const std::vector<ISystem*>& GetSystems() const noexcept { return m_Systems; }
	[[nodiscard]] const SystemScheduler& GetScheduler() const noexcept { return m_Scheduler; }
	void InitializeSystems();
	void ClearSystems();

	// ── Isolated Simulation Loop ──
	void Tick(f32 unscaledDt, uint32 maxFixedSteps = 8);
	void Tick(f32 unscaledDt, uint8 phaseMask, uint32 maxFixedSteps = 8);
	void FixedUpdate(f32 fixedDt);
	void Update(f32 dt, uint8 phaseMask);
	void LateUpdate(f32 dt);
	void Submit(f32 dt);

	[[nodiscard]] uint8 GetLastUpdatePhaseMask() const noexcept { return m_LastUpdatePhaseMask; }

private:
	uint64 m_WorldId = 0;
	wstring m_Name;
	uint8 m_DefaultPhaseMask = static_cast<uint8>(ESystemPhase::All);

	entt::registry m_GlobalRegistry;
	std::vector<Scene*> m_Scenes;
	Scene* m_CurrentScene = nullptr;

	WorldTimeState m_Time{};

	std::vector<ISystem*> m_Systems;
	std::unordered_map<entt::id_type, ISystem*> m_SystemMap;
	SystemScheduler m_Scheduler;
	uint8 m_LastUpdatePhaseMask = static_cast<uint8>(ESystemPhase::All);
};

END
