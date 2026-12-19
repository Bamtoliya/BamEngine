#include "WorldPartitionManager.h"

#include "FlagComponent.h"
#include "SceneManager.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace Engine
{
	namespace WorldPartitionDetail
	{
		[[nodiscard]] inline WorldPartitionConfig SanitizeConfig(const WorldPartitionConfig& input) noexcept
		{
			WorldPartitionConfig out = input;
			if (!std::isfinite(out.CellSize) || out.CellSize < 1.0)
				out.CellSize = 256.0;
			if (!std::isfinite(out.LoadRadius) || out.LoadRadius < 0.0)
				out.LoadRadius = 0.0;
			if (!std::isfinite(out.UnloadRadius) || out.UnloadRadius < out.LoadRadius)
				out.UnloadRadius = out.LoadRadius;
			if (!std::isfinite(out.HLODRadius) || out.HLODRadius < 0.0)
				out.HLODRadius = 0.0;
			if (out.MaxConcurrentLoads == 0u)
				out.MaxConcurrentLoads = 1u;
			return out;
		}
	}

	WorldPartitionManager::WorldPartitionManager(const WorldPartitionConfig& config)
		: m_Config(WorldPartitionDetail::SanitizeConfig(config))
	{
	}

	void WorldPartitionManager::SetConfig(const WorldPartitionConfig& config) noexcept
	{
		m_Config = WorldPartitionDetail::SanitizeConfig(config);
	}

	bool WorldPartitionManager::RegisterCell(const WorldCellDesc& desc)
	{
		WorldCellDesc sanitized = desc;
		if (!sanitized.Bounds.IsValid() || sanitized.Bounds.IsEmpty())
		{
			sanitized.Bounds = ComputeDefaultCellBounds(sanitized.Coord);
		}

		auto [it, inserted] = m_Cells.try_emplace(sanitized.Coord);
		if (!inserted)
		{
			it->second.Desc = std::move(sanitized);
			return true;
		}

		WorldCellRuntimeState& runtime = it->second;
		runtime.Desc = std::move(sanitized);
		runtime.SubSceneName = MakeCellSubSceneName(runtime.Desc.Coord);
		runtime.State = EWorldCellState::Unloaded;
		runtime.HLODActive = false;
		runtime.UsesSceneManagerStream = false;
		runtime.LastDistance = (std::numeric_limits<f64>::max)();
		runtime.LastTransitionTick = m_UpdateTick;

		// Ensure newly registered HLOD entity starts hidden until entering HLODProxy range.
		if (m_HLODRegistry != nullptr && runtime.Desc.HLODEntity != entt::null &&
			m_HLODRegistry->valid(runtime.Desc.HLODEntity))
		{
			if (auto* flags = m_HLODRegistry->try_get<FlagComponent>(runtime.Desc.HLODEntity))
				flags->SetVisible(false);
		}

		return true;
	}

	bool WorldPartitionManager::RegisterCell(
		WorldCellCoord coord,
		std::string sceneUri,
		const WorldCellBounds& bounds,
		entt::entity hlodEntity,
		std::string hlodAssetUri)
	{
		WorldCellDesc desc{};
		desc.Coord = coord;
		desc.SceneUri = std::move(sceneUri);
		desc.Bounds = bounds;
		desc.HLODEntity = hlodEntity;
		desc.HLODAssetUri = std::move(hlodAssetUri);
		return RegisterCell(desc);
	}

	bool WorldPartitionManager::UnregisterCell(WorldCellCoord coord, SceneManager* optionalSceneManager)
	{
		const auto it = m_Cells.find(coord);
		if (it == m_Cells.end())
			return false;

		WorldCellRuntimeState& cell = it->second;
		if (cell.HLODActive)
			SetHLODActive(cell, false);

		if (optionalSceneManager != nullptr && !cell.SubSceneName.empty() &&
			optionalSceneManager->GetAdditiveScene(cell.SubSceneName) != nullptr)
		{
			static_cast<void>(optionalSceneManager->UnloadAdditiveScene(cell.SubSceneName));
		}

		m_Cells.erase(it);
		return true;
	}

	void WorldPartitionManager::Clear(SceneManager* optionalSceneManager)
	{
		for (auto& [coord, cell] : m_Cells)
		{
			(void)coord;
			if (cell.HLODActive)
				SetHLODActive(cell, false);

			if (optionalSceneManager != nullptr && !cell.SubSceneName.empty() &&
				optionalSceneManager->GetAdditiveScene(cell.SubSceneName) != nullptr)
			{
				static_cast<void>(optionalSceneManager->UnloadAdditiveScene(cell.SubSceneName));
			}
		}

		m_Cells.clear();
		m_UpdateTick = 0u;
		m_TotalLoadStarts = 0u;
		m_TotalLoadCompletions = 0u;
		m_TotalLoadFailures = 0u;
		m_TotalUnloads = 0u;
		m_TotalHLODActivations = 0u;
		m_TotalHLODDeactivations = 0u;
	}

	void WorldPartitionManager::UpdateStreaming(
		const glm::dvec3& sourceWorldPos,
		SceneManager* optionalSceneManager)
	{
		const glm::dvec3 singleSource[1] = { sourceWorldPos };
		UpdateStreaming(std::span<const glm::dvec3>(singleSource, 1u), optionalSceneManager);
	}

	void WorldPartitionManager::UpdateStreaming(
		std::span<const glm::dvec3> sourcesWorldPos,
		SceneManager* optionalSceneManager)
	{
		if (sourcesWorldPos.empty() || m_Cells.empty())
			return;

		++m_UpdateTick;

		if (optionalSceneManager != nullptr)
		{
			static_cast<void>(optionalSceneManager->StepAdditiveSceneStreaming());
		}

		// Collect deterministic coordinate order so tie-breaking & callbacks are repeatable across runs.
		std::vector<WorldCellCoord> coords;
		coords.reserve(m_Cells.size());
		for (const auto& [coord, cell] : m_Cells)
		{
			(void)cell;
			coords.push_back(coord);
		}
		std::sort(coords.begin(), coords.end());

		// Compute minimum distance from any streaming source to each cell footprint.
		for (const WorldCellCoord& coord : coords)
		{
			auto& cell = m_Cells.at(coord);
			cell.LastDistance = ComputeMinDistanceXZ(cell.Desc.Bounds, sourcesWorldPos);
		}

		// Phase 1: Advance in-flight Loading & Unloading transitions.
		for (const WorldCellCoord& coord : coords)
		{
			auto& cell = m_Cells.at(coord);
			const f64 dist = cell.LastDistance;

			if (cell.State == EWorldCellState::Loading)
			{
				bool loadFinished = false;
				if (cell.UsesSceneManagerStream && optionalSceneManager != nullptr)
				{
					loadFinished = (optionalSceneManager->GetAdditiveScene(cell.SubSceneName) != nullptr);
				}
				else
				{
					// Headless / synchronous cell completes on the following update tick.
					loadFinished = true;
				}

				if (loadFinished)
				{
					cell.UsesSceneManagerStream = false;
					if (dist <= m_Config.UnloadRadius)
					{
						if (cell.HLODActive)
							SetHLODActive(cell, false);
						TransitionState(cell, EWorldCellState::Loaded);
						++m_TotalLoadCompletions;
					}
					else
					{
						// Source moved outside UnloadRadius while the cell was loading; unload immediately.
						if (optionalSceneManager != nullptr && !cell.SubSceneName.empty() &&
							optionalSceneManager->GetAdditiveScene(cell.SubSceneName) != nullptr)
						{
							static_cast<void>(optionalSceneManager->UnloadAdditiveScene(cell.SubSceneName));
						}
						TransitionState(cell, EWorldCellState::Unloading);
					}
				}
			}
			else if (cell.State == EWorldCellState::Unloading)
			{
				if (optionalSceneManager != nullptr && !cell.SubSceneName.empty() &&
					optionalSceneManager->GetAdditiveScene(cell.SubSceneName) != nullptr)
				{
					static_cast<void>(optionalSceneManager->UnloadAdditiveScene(cell.SubSceneName));
				}

				const bool shouldShowHLOD =
					cell.Desc.HasHLOD() &&
					m_Config.HLODRadius > m_Config.LoadRadius &&
					dist > m_Config.LoadRadius &&
					dist <= m_Config.HLODRadius;

				if (shouldShowHLOD)
				{
					TransitionState(cell, EWorldCellState::HLODProxy);
					SetHLODActive(cell, true);
				}
				else
				{
					if (cell.HLODActive)
						SetHLODActive(cell, false);
					TransitionState(cell, EWorldCellState::Unloaded);
				}
				++m_TotalUnloads;
			}
		}

		// Phase 2: Evaluate hysteresis unload, HLOD activation/deactivation, and gather load candidates.
		struct LoadCandidate
		{
			WorldCellCoord Coord{};
			f64 Distance = 0.0;
		};
		std::vector<LoadCandidate> loadCandidates;

		uint32 activeLoads = 0u;
		for (const WorldCellCoord& coord : coords)
		{
			auto& cell = m_Cells.at(coord);
			const f64 dist = cell.LastDistance;
			const bool hasHLOD = cell.Desc.HasHLOD();
			const bool withinHLODRange = hasHLOD && (m_Config.HLODRadius > 0.0) && (dist <= m_Config.HLODRadius);

			switch (cell.State)
			{
			case EWorldCellState::Loading:
				++activeLoads;
				break;

			case EWorldCellState::Loaded:
				// Hysteresis: remain Loaded while dist <= UnloadRadius even if dist > LoadRadius.
				if (dist > m_Config.UnloadRadius)
				{
					if (optionalSceneManager != nullptr && !cell.SubSceneName.empty() &&
						optionalSceneManager->GetAdditiveScene(cell.SubSceneName) != nullptr)
					{
						static_cast<void>(optionalSceneManager->UnloadAdditiveScene(cell.SubSceneName));
					}
					TransitionState(cell, EWorldCellState::Unloading);
				}
				break;

			case EWorldCellState::HLODProxy:
				if (dist <= m_Config.LoadRadius)
				{
					// Queue full-detail load; keep HLOD proxy active until Loaded to prevent pop-out holes.
					loadCandidates.push_back({ coord, dist });
				}
				else if (!withinHLODRange)
				{
					if (cell.HLODActive)
						SetHLODActive(cell, false);
					TransitionState(cell, EWorldCellState::Unloading);
				}
				break;

			case EWorldCellState::Unloaded:
				if (dist <= m_Config.LoadRadius)
				{
					loadCandidates.push_back({ coord, dist });
				}
				else if (withinHLODRange)
				{
					TransitionState(cell, EWorldCellState::HLODProxy);
					SetHLODActive(cell, true);
				}
				break;

			case EWorldCellState::Unloading:
				break;
			}
		}

		// Phase 3: Dispatch new cell loads closest-first, bounded by MaxConcurrentLoads.
		if (!loadCandidates.empty() && activeLoads < m_Config.MaxConcurrentLoads)
		{
			std::sort(loadCandidates.begin(), loadCandidates.end(),
				[](const LoadCandidate& a, const LoadCandidate& b)
				{
					if (a.Distance != b.Distance)
						return a.Distance < b.Distance;
					return a.Coord < b.Coord;
				});

			for (const LoadCandidate& candidate : loadCandidates)
			{
				if (activeLoads >= m_Config.MaxConcurrentLoads)
					break;

				auto& cell = m_Cells.at(candidate.Coord);
				if (cell.State != EWorldCellState::Unloaded && cell.State != EWorldCellState::HLODProxy)
					continue;

				if (optionalSceneManager != nullptr && !cell.Desc.SceneUri.empty())
				{
					if (optionalSceneManager->GetAdditiveScene(cell.SubSceneName) != nullptr)
					{
						if (cell.HLODActive)
							SetHLODActive(cell, false);
						TransitionState(cell, EWorldCellState::Loaded);
						++m_TotalLoadCompletions;
						continue;
					}

					const EResult beginRes = optionalSceneManager->BeginLoadSceneAdditive(
						cell.Desc.SceneUri, cell.SubSceneName);
					if (IsFailure(beginRes))
					{
						++m_TotalLoadFailures;
						continue;
					}
					cell.UsesSceneManagerStream = true;
				}
				else
				{
					cell.UsesSceneManagerStream = false;
				}

				TransitionState(cell, EWorldCellState::Loading);
				++m_TotalLoadStarts;
				++activeLoads;
			}
		}
	}

	uint32 WorldPartitionManager::FlushStreaming(
		const glm::dvec3& sourceWorldPos,
		SceneManager* optionalSceneManager,
		uint32 maxSteps)
	{
		uint32 steps = 0u;
		while (steps < maxSteps)
		{
			UpdateStreaming(sourceWorldPos, optionalSceneManager);
			++steps;

			const uint32 inFlight = CountCellsInState(EWorldCellState::Loading) +
				CountCellsInState(EWorldCellState::Unloading);
			if (inFlight == 0u)
				break;
		}
		return steps;
	}

	bool WorldPartitionManager::NotifyCellLoaded(WorldCellCoord coord)
	{
		const auto it = m_Cells.find(coord);
		if (it == m_Cells.end() || it->second.State != EWorldCellState::Loading)
			return false;

		WorldCellRuntimeState& cell = it->second;
		cell.UsesSceneManagerStream = false;
		if (cell.HLODActive)
			SetHLODActive(cell, false);
		TransitionState(cell, EWorldCellState::Loaded);
		++m_TotalLoadCompletions;
		return true;
	}

	bool WorldPartitionManager::NotifyCellUnloaded(WorldCellCoord coord)
	{
		const auto it = m_Cells.find(coord);
		if (it == m_Cells.end() || it->second.State != EWorldCellState::Unloading)
			return false;

		WorldCellRuntimeState& cell = it->second;
		const bool shouldShowHLOD =
			cell.Desc.HasHLOD() &&
			m_Config.HLODRadius > m_Config.LoadRadius &&
			cell.LastDistance > m_Config.LoadRadius &&
			cell.LastDistance <= m_Config.HLODRadius;

		if (shouldShowHLOD)
		{
			TransitionState(cell, EWorldCellState::HLODProxy);
			SetHLODActive(cell, true);
		}
		else
		{
			if (cell.HLODActive)
				SetHLODActive(cell, false);
			TransitionState(cell, EWorldCellState::Unloaded);
		}
		++m_TotalUnloads;
		return true;
	}

	EWorldCellState WorldPartitionManager::GetCellState(WorldCellCoord coord) const noexcept
	{
		const auto it = m_Cells.find(coord);
		return (it != m_Cells.end()) ? it->second.State : EWorldCellState::Unloaded;
	}

	bool WorldPartitionManager::IsCellHLODActive(WorldCellCoord coord) const noexcept
	{
		const auto it = m_Cells.find(coord);
		return (it != m_Cells.end()) ? it->second.HLODActive : false;
	}

	bool WorldPartitionManager::HasCell(WorldCellCoord coord) const noexcept
	{
		return m_Cells.find(coord) != m_Cells.end();
	}

	bool WorldPartitionManager::TryGetCellRuntime(WorldCellCoord coord, WorldCellRuntimeState& outState) const
	{
		const auto it = m_Cells.find(coord);
		if (it == m_Cells.end())
			return false;
		outState = it->second;
		return true;
	}

	WorldPartitionStats WorldPartitionManager::GetStats() const noexcept
	{
		WorldPartitionStats stats{};
		stats.RegisteredCells = static_cast<uint32>(m_Cells.size());
		stats.TotalLoadStarts = m_TotalLoadStarts;
		stats.TotalLoadCompletions = m_TotalLoadCompletions;
		stats.TotalLoadFailures = m_TotalLoadFailures;
		stats.TotalUnloads = m_TotalUnloads;
		stats.TotalHLODActivations = m_TotalHLODActivations;
		stats.TotalHLODDeactivations = m_TotalHLODDeactivations;

		for (const auto& [coord, cell] : m_Cells)
		{
			(void)coord;
			if (cell.HLODActive)
				++stats.ActiveHLODProxies;

			switch (cell.State)
			{
			case EWorldCellState::Unloaded:  ++stats.UnloadedCells; break;
			case EWorldCellState::Loading:   ++stats.LoadingCells; break;
			case EWorldCellState::Loaded:    ++stats.LoadedCells; break;
			case EWorldCellState::HLODProxy: ++stats.HLODProxyCells; break;
			case EWorldCellState::Unloading: ++stats.UnloadingCells; break;
			}
		}

		return stats;
	}

	WorldCellCoord WorldPartitionManager::WorldToCellCoord(const glm::dvec3& worldPos) const noexcept
	{
		const f64 invCellSize = 1.0 / m_Config.CellSize;
		return WorldCellCoord{
			static_cast<int32>(std::floor(worldPos.x * invCellSize)),
			static_cast<int32>(std::floor(worldPos.z * invCellSize))
		};
	}

	WorldCellBounds WorldPartitionManager::ComputeDefaultCellBounds(WorldCellCoord coord) const noexcept
	{
		constexpr f64 kDefaultVerticalExtent = 1.0e6;
		const f64 minX = static_cast<f64>(coord.X) * m_Config.CellSize;
		const f64 minZ = static_cast<f64>(coord.Z) * m_Config.CellSize;
		return WorldCellBounds{
			glm::dvec3(minX, -kDefaultVerticalExtent, minZ),
			glm::dvec3(minX + m_Config.CellSize, kDefaultVerticalExtent, minZ + m_Config.CellSize)
		};
	}

	glm::dvec3 WorldPartitionManager::GetCellCenterWorld(WorldCellCoord coord) const noexcept
	{
		return glm::dvec3(
			(static_cast<f64>(coord.X) + 0.5) * m_Config.CellSize,
			0.0,
			(static_cast<f64>(coord.Z) + 0.5) * m_Config.CellSize);
	}

	std::string WorldPartitionManager::MakeCellSubSceneName(WorldCellCoord coord)
	{
		return "WP_Cell_" + std::to_string(coord.X) + "_" + std::to_string(coord.Z);
	}

	void WorldPartitionManager::TransitionState(WorldCellRuntimeState& cell, EWorldCellState nextState)
	{
		const EWorldCellState prevState = cell.State;
		if (prevState == nextState)
			return;

		cell.State = nextState;
		cell.LastTransitionTick = m_UpdateTick;

		if (m_OnCellStateChanged)
			m_OnCellStateChanged(cell.Desc.Coord, prevState, nextState);
	}

	void WorldPartitionManager::SetHLODActive(WorldCellRuntimeState& cell, bool active)
	{
		if (cell.HLODActive == active)
			return;

		cell.HLODActive = active;
		if (active)
			++m_TotalHLODActivations;
		else
			++m_TotalHLODDeactivations;

		if (m_HLODRegistry != nullptr && cell.Desc.HLODEntity != entt::null &&
			m_HLODRegistry->valid(cell.Desc.HLODEntity))
		{
			if (auto* flags = m_HLODRegistry->try_get<FlagComponent>(cell.Desc.HLODEntity))
				flags->SetVisible(active);
		}

		if (m_OnHLODStateChanged)
			m_OnHLODStateChanged(cell.Desc.Coord, active);
	}

	f64 WorldPartitionManager::ComputeMinDistanceXZ(
		const WorldCellBounds& bounds,
		std::span<const glm::dvec3> sourcesWorldPos) const noexcept
	{
		f64 minDist = (std::numeric_limits<f64>::max)();
		for (const glm::dvec3& src : sourcesWorldPos)
		{
			if (!std::isfinite(src.x) || !std::isfinite(src.z))
				continue;
			const f64 dist = bounds.DistanceXZ(src);
			if (dist < minDist)
				minDist = dist;
		}
		return minDist;
	}

	uint32 WorldPartitionManager::CountCellsInState(EWorldCellState state) const noexcept
	{
		uint32 count = 0u;
		for (const auto& [coord, cell] : m_Cells)
		{
			(void)coord;
			if (cell.State == state)
				++count;
		}
		return count;
	}
}
