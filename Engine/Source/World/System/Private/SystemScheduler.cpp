#include "SystemScheduler.h"
#include "JobSystem.h"
#include "Logger.h"

#include <algorithm>
#include <array>
#include <mutex>
#include <queue>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

BEGIN(Engine)

namespace
{
	std::mutex& GetTypeAliasMutex()
	{
		static std::mutex mutex;
		return mutex;
	}

	std::unordered_map<std::string, entt::id_type>& GetTypeAliasMap()
	{
		static std::unordered_map<std::string, entt::id_type> map;
		return map;
	}

	entt::id_type ResolveSystemTypeId(const ISystem* system)
	{
		if (!system)
			return 0;
		if (const entt::id_type explicitId = system->GetSystemTypeId(); explicitId != 0)
			return explicitId;
		const std::type_info& ti = typeid(*system);
		if (const entt::id_type aliased = Detail::ResolveSystemTypeAlias(ti); aliased != 0)
			return aliased;
		return static_cast<entt::id_type>(ti.hash_code());
	}

	bool HasIntersection(const std::unordered_set<entt::id_type>& a, const std::unordered_set<entt::id_type>& b)
	{
		if (a.empty() || b.empty())
			return false;
		const auto& smaller = (a.size() <= b.size()) ? a : b;
		const auto& larger = (a.size() <= b.size()) ? b : a;
		for (entt::id_type id : smaller)
		{
			if (larger.find(id) != larger.end())
				return true;
		}
		return false;
	}

	bool CanReach(std::size_t start, std::size_t target, const std::vector<std::vector<std::size_t>>& adj)
	{
		if (start == target)
			return true;
		std::vector<uint8> visited(adj.size(), 0);
		std::queue<std::size_t> q;
		visited[start] = 1;
		q.push(start);
		while (!q.empty())
		{
			const std::size_t cur = q.front();
			q.pop();
			for (std::size_t next : adj[cur])
			{
				if (next == target)
					return true;
				if (!visited[next])
				{
					visited[next] = 1;
					q.push(next);
				}
			}
		}
		return false;
	}
}

namespace Detail
{
	void RegisterSystemTypeAlias(const std::type_info& typeInfo, entt::id_type typeHash)
	{
		if (typeHash == 0)
			return;
		std::lock_guard<std::mutex> lock(GetTypeAliasMutex());
		GetTypeAliasMap()[typeInfo.name()] = typeHash;
	}

	entt::id_type ResolveSystemTypeAlias(const std::type_info& typeInfo)
	{
		std::lock_guard<std::mutex> lock(GetTypeAliasMutex());
		const auto& map = GetTypeAliasMap();
		const auto it = map.find(typeInfo.name());
		return (it != map.end()) ? it->second : 0;
	}
}

bool SystemScheduler::MatchesCache(std::span<ISystem* const> systems) const noexcept
{
	if (m_CachedSystems.size() != systems.size())
		return false;
	for (std::size_t i = 0; i < systems.size(); ++i)
	{
		if (m_CachedSystems[i] != systems[i])
			return false;
	}
	return true;
}

void SystemScheduler::EnsureCompiled(std::span<ISystem* const> systems)
{
	if (m_Dirty || !MatchesCache(systems))
	{
		Compile(systems);
	}
}

void SystemScheduler::Compile(std::span<ISystem* const> systems)
{
	m_CachedSystems.assign(systems.begin(), systems.end());
	m_Waves.clear();
	m_HasCycle = false;
	m_CycleDiagnostic.clear();
	m_Dirty = false;

	struct Node
	{
		ISystem* System = nullptr;
		entt::id_type TypeId = 0;
		ComponentAccessDesc Access;
		std::unordered_set<entt::id_type> Reads;
		std::unordered_set<entt::id_type> Writes;
	};

	std::vector<Node> nodes;
	nodes.reserve(systems.size());
	for (ISystem* sys : systems)
	{
		if (!sys)
			continue;
		Node node;
		node.System = sys;
		node.Access = sys->GetAccessDesc();
		for (entt::id_type id : node.Access.WriteComponents)
			node.Writes.insert(id);
		for (entt::id_type id : node.Access.ReadComponents)
		{
			if (node.Writes.find(id) == node.Writes.end())
				node.Reads.insert(id);
		}
		nodes.push_back(std::move(node));
	}
	// Resolve system TypeIds in a second pass after all GetAccessDesc() calls have registered type aliases.
	for (Node& node : nodes)
	{
		node.TypeId = ResolveSystemTypeId(node.System);
	}

	const std::size_t n = nodes.size();
	if (n == 0)
		return;

	std::unordered_map<entt::id_type, std::vector<std::size_t>> typeToIndices;
	typeToIndices.reserve(n);
	for (std::size_t i = 0; i < n; ++i)
	{
		if (nodes[i].TypeId != 0)
			typeToIndices[nodes[i].TypeId].push_back(i);
	}

	std::vector<std::vector<std::size_t>> explicitAdj(n);
	std::vector<std::vector<std::size_t>> adj(n);
	std::vector<std::size_t> inDegree(n, 0);

	auto addEdge = [&](std::size_t u, std::size_t v, bool isExplicit)
	{
		if (u == v)
			return;
		if (isExplicit)
		{
			auto& eList = explicitAdj[u];
			if (std::find(eList.begin(), eList.end(), v) == eList.end())
				eList.push_back(v);
		}
		auto& list = adj[u];
		if (std::find(list.begin(), list.end(), v) == list.end())
		{
			list.push_back(v);
			++inDegree[v];
		}
	};

	// 1. 명시적 RunAfter / RunBefore 제약 추가
	for (std::size_t i = 0; i < n; ++i)
	{
		for (entt::id_type depType : nodes[i].Access.RunAfter)
		{
			const auto it = typeToIndices.find(depType);
			if (it == typeToIndices.end())
				continue;
			for (std::size_t depIdx : it->second)
				addEdge(depIdx, i, true);
		}
		for (entt::id_type nextType : nodes[i].Access.RunBefore)
		{
			const auto it = typeToIndices.find(nextType);
			if (it == typeToIndices.end())
				continue;
			for (std::size_t nextIdx : it->second)
				addEdge(i, nextIdx, true);
		}
	}

	// 2. Write-Write, Write-Read, Read-Write 충돌 및 미선언 레거시 시스템에 대해 등록 순서(i < j) 보존 엣지 추가.
	//    미선언 시스템(MainThreadOnly && 컴포넌트·순서 선언 없음)은 알 수 없는 컴포넌트 접근을 가질 수 있으므로
	//    보수적 배리어로 취급하여 등록 순서를 보존한다.
	//    이미 명시적 제약이 j -> i 방향을 지정한 경우 거짓 사이클을 만들지 않는다.
	auto isUndeclaredBarrier = [](const Node& node) -> bool
	{
		return node.Access.MainThreadOnly &&
			node.Reads.empty() &&
			node.Writes.empty() &&
			node.Access.RunAfter.empty() &&
			node.Access.RunBefore.empty();
	};

	for (std::size_t i = 0; i < n; ++i)
	{
		const bool undeclaredI = isUndeclaredBarrier(nodes[i]);
		for (std::size_t j = i + 1; j < n; ++j)
		{
			const bool hasConflict =
				undeclaredI ||
				isUndeclaredBarrier(nodes[j]) ||
				HasIntersection(nodes[i].Writes, nodes[j].Writes) ||
				HasIntersection(nodes[i].Writes, nodes[j].Reads) ||
				HasIntersection(nodes[i].Reads, nodes[j].Writes);
			if (!hasConflict)
				continue;

			if (CanReach(j, i, explicitAdj))
				continue;

			addEdge(i, j, false);
		}
	}

	// 3. Kahn 알고리즘으로 레벨(웨이브) 단위 위상 정렬 수행
	std::vector<std::size_t> currentWave;
	currentWave.reserve(n);
	for (std::size_t i = 0; i < n; ++i)
	{
		if (inDegree[i] == 0)
			currentWave.push_back(i);
	}

	std::size_t scheduledCount = 0;
	std::vector<std::size_t> nextWave;
	while (!currentWave.empty())
	{
		Wave wave;
		for (std::size_t idx : currentWave)
		{
			if (nodes[idx].Access.MainThreadOnly)
				wave.MainThreadSystems.push_back(nodes[idx].System);
			else
				wave.ParallelSystems.push_back(nodes[idx].System);
		}
		m_Waves.push_back(std::move(wave));
		scheduledCount += currentWave.size();

		nextWave.clear();
		for (std::size_t u : currentWave)
		{
			for (std::size_t v : adj[u])
			{
				if (--inDegree[v] == 0)
					nextWave.push_back(v);
			}
		}
		std::sort(nextWave.begin(), nextWave.end());
		currentWave.swap(nextWave);
	}

	// 4. 사이클 감지 시 등록 순서대로 결정론적 순차 폴백
	if (scheduledCount < n)
	{
		m_HasCycle = true;
		std::ostringstream oss;
		oss << "SystemScheduler detected cyclic dependency among systems: ";
		bool first = true;
		for (std::size_t i = 0; i < n; ++i)
		{
			if (inDegree[i] == 0)
				continue;
			if (!first)
				oss << ", ";
			first = false;
			oss << typeid(*nodes[i].System).name();
		}
		m_CycleDiagnostic = oss.str();
		ENGINE_LOG_WARN("{}", m_CycleDiagnostic);

		m_Waves.clear();
		m_Waves.reserve(n);
		for (const auto& node : nodes)
		{
			Wave fallbackWave;
			fallbackWave.MainThreadSystems.push_back(node.System);
			m_Waves.push_back(std::move(fallbackWave));
		}
	}
}

void SystemScheduler::Execute(
	std::span<ISystem* const> systems,
	const std::function<void(ISystem*)>& invoke,
	uint8 phaseMask,
	bool filterByExecutionPhase)
{
	if (systems.empty() || !invoke)
		return;

	EnsureCompiled(systems);

	auto isEligible = [phaseMask, filterByExecutionPhase](const ISystem* sys) -> bool
	{
		if (!sys || !sys->IsActive())
			return false;
		if (filterByExecutionPhase && ((sys->GetExecutionPhases() & phaseMask) == 0))
			return false;
		return true;
	};

	if (m_HasCycle)
	{
		for (ISystem* sys : m_CachedSystems)
		{
			if (isEligible(sys))
				invoke(sys);
		}
		return;
	}

	const bool canUseJobSystem = JobSystem::Get().IsInitialized();
	for (const Wave& wave : m_Waves)
	{
		// 1. Parallelizable systems in this wave
		const std::size_t rawParallelCount = wave.ParallelSystems.size();
		if (rawParallelCount > 0)
		{
			if (rawParallelCount <= 64)
			{
				std::array<ISystem*, 64> stackBatch{};
				std::size_t batchCount = 0;
				for (ISystem* sys : wave.ParallelSystems)
				{
					if (isEligible(sys))
						stackBatch[batchCount++] = sys;
				}

				if (batchCount >= 2 && canUseJobSystem)
				{
					JobSystem::Get().ParallelFor(static_cast<uint32>(batchCount), 1u,
						[&](uint32 idx)
						{
							invoke(stackBatch[idx]);
						});
				}
				else
				{
					for (std::size_t i = 0; i < batchCount; ++i)
						invoke(stackBatch[i]);
				}
			}
			else
			{
				std::vector<ISystem*> heapBatch;
				heapBatch.reserve(rawParallelCount);
				for (ISystem* sys : wave.ParallelSystems)
				{
					if (isEligible(sys))
						heapBatch.push_back(sys);
				}

				if (heapBatch.size() >= 2 && canUseJobSystem)
				{
					JobSystem::Get().ParallelFor(static_cast<uint32>(heapBatch.size()), 1u,
						[&](uint32 idx)
						{
							invoke(heapBatch[idx]);
						});
				}
				else
				{
					for (ISystem* sys : heapBatch)
						invoke(sys);
				}
			}
		}

		// 2. Main-thread-only systems in this wave
		for (ISystem* sys : wave.MainThreadSystems)
		{
			if (isEligible(sys))
				invoke(sys);
		}
	}
}

END
