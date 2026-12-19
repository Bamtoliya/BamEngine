#pragma once

#include "System.h"
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <vector>

BEGIN(Engine)

// ISystem::GetAccessDesc() 선언을 바탕으로 DAG와 토폴로지 웨이브를 구성하고,
// 충돌 없는 병렬 가능 시스템을 JobSystem::ParallelFor로 실행하는 스케줄러.
class ENGINE_API SystemScheduler final
{
public:
	struct Wave
	{
		std::vector<ISystem*> ParallelSystems;
		std::vector<ISystem*> MainThreadSystems;
	};

	void MarkDirty() noexcept { m_Dirty = true; }
	[[nodiscard]] bool IsDirty() const noexcept { return m_Dirty; }

	// 주어진 시스템 목록으로부터 DAG와 실행 웨이브를 컴파일한다.
	void Compile(std::span<ISystem* const> systems);

	// 컴파일된 스케줄이 최신인지 확인하고(목록 변경 또는 dirty 시 재컴파일), 웨이브 순서대로 실행한다.
	void Execute(
		std::span<ISystem* const> systems,
		const std::function<void(ISystem*)>& invoke,
		uint8 phaseMask = static_cast<uint8>(ESystemPhase::All),
		bool filterByExecutionPhase = true);

	[[nodiscard]] bool HasCycle() const noexcept { return m_HasCycle; }
	[[nodiscard]] const std::string& GetCycleDiagnostic() const noexcept { return m_CycleDiagnostic; }
	[[nodiscard]] const std::vector<Wave>& GetWaves() const noexcept { return m_Waves; }
	[[nodiscard]] std::size_t GetWaveCount() const noexcept { return m_Waves.size(); }

private:
	void EnsureCompiled(std::span<ISystem* const> systems);
	[[nodiscard]] bool MatchesCache(std::span<ISystem* const> systems) const noexcept;

	std::vector<ISystem*> m_CachedSystems;
	std::vector<Wave> m_Waves;
	bool m_Dirty = true;
	bool m_HasCycle = false;
	std::string m_CycleDiagnostic;
};

END
