#pragma once
#include "System.h"
#include "SystemScheduler.h"
#include "Functions.h"
#include <entt/core/type_info.hpp>
#include <unordered_map>
#include <utility>

BEGIN(Engine)
class ENGINE_API SystemManager : public Base
{
	NO_COPY(SystemManager)
private:
	friend class Runtime;
	static SystemManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(SystemManager* instance) noexcept;
	static void UnbindActiveInstance(SystemManager* instance) noexcept;
public:
	static SystemManager* Create(void* arg = nullptr);
	static SystemManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
protected:
	SystemManager() {}
	virtual ~SystemManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free();
public:
	void FixedUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt);
	void Update(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt,
		uint8 phaseMask = static_cast<uint8>(ESystemPhase::All));
	void LateUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt);
	void Submit(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt);

	// 현재 스레드에서 실행 중인 World / SystemManager의 Update 페이즈 마스크를 스코프 단위로 격리한다.
	class ENGINE_API ScopedUpdatePhaseMask final
	{
	public:
		explicit ScopedUpdatePhaseMask(uint8 phaseMask) noexcept;
		~ScopedUpdatePhaseMask() noexcept;
		ScopedUpdatePhaseMask(const ScopedUpdatePhaseMask&) = delete;
		ScopedUpdatePhaseMask& operator=(const ScopedUpdatePhaseMask&) = delete;
	private:
		bool m_HadPrevious = false;
		uint8 m_PreviousMask = static_cast<uint8>(ESystemPhase::All);
	};

	// 마지막 Update의 페이즈 마스크. 에디터 실시간 프리뷰(Presentation만)와 게임 실행(Gameplay 포함)을 구분할 때 쓴다.
	uint8 GetUpdatePhaseMask() const { return m_UpdatePhaseMask; }

	// OnUpdate를 직접 호출할 때도 마지막 Update의 실행 범위를 지킨다.
	// 다중 World 병렬 틱 중에는 현재 스레드의 ScopedUpdatePhaseMask가 우선한다.
	[[nodiscard]] static bool IsGameplayUpdateAllowed() noexcept;

#if BAM_EDITOR
	void RequestUpdateTiming() { m_UpdateTimingRequested = true; }
	bool IsUpdateTimingRequested() const { return m_UpdateTimingRequested; }
#else
	void RequestUpdateTiming() {}
	bool IsUpdateTimingRequested() const { return false; }
#endif
public:
	template<typename T, typename... Args>
	T* AddSystem(Args&&... args);

	template<typename T>
	void RemoveSystem();

	template<typename T>
	T* GetSystem();
public:
	void InitializeSystems();
	void ClearSystems();
	[[nodiscard]] const SystemScheduler& GetScheduler() const noexcept { return m_Scheduler; }
private:
	std::vector<ISystem*> m_Systems;
	std::unordered_map<entt::id_type, ISystem*> m_SystemMap;
	SystemScheduler m_Scheduler;
	uint8 m_UpdatePhaseMask = static_cast<uint8>(ESystemPhase::All);
	bool m_UpdateTimingRequested = false;
};

#include "SystemManager.inl"
END
