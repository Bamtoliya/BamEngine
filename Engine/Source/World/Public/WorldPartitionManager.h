#pragma once

#include "BoundingBox.h"
#include "Engine_API.h"
#include "Result.h"
#include "Types.h"

#include <entt/entity/entity.hpp>
#include <entt/entity/registry.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Engine
{
	class SceneManager;

	struct WorldCellCoord
	{
		int32 X = 0;
		int32 Z = 0;

		constexpr bool operator==(const WorldCellCoord& other) const noexcept = default;
		constexpr auto operator<=>(const WorldCellCoord& other) const noexcept = default;
	};

	struct WorldCellCoordHash
	{
		std::size_t operator()(const WorldCellCoord& coord) const noexcept
		{
			const uint64 ux = static_cast<uint64>(static_cast<uint32>(coord.X));
			const uint64 uz = static_cast<uint64>(static_cast<uint32>(coord.Z));
			return std::hash<uint64>{}((ux << 32u) | uz);
		}
	};

	// Double-precision AABB for LWC World Partition grid cells (50km+ without float quantization).
	struct WorldCellBounds
	{
		glm::dvec3 Min{ 0.0, 0.0, 0.0 };
		glm::dvec3 Max{ 0.0, 0.0, 0.0 };

		constexpr WorldCellBounds() noexcept = default;
		constexpr WorldCellBounds(const glm::dvec3& minVal, const glm::dvec3& maxVal) noexcept
			: Min(minVal), Max(maxVal)
		{
		}
		explicit WorldCellBounds(const BoundingBox& box) noexcept
			: Min(box.min), Max(box.max)
		{
		}

		[[nodiscard]] bool IsValid() const noexcept
		{
			return std::isfinite(Min.x) && std::isfinite(Min.y) && std::isfinite(Min.z) &&
				std::isfinite(Max.x) && std::isfinite(Max.y) && std::isfinite(Max.z) &&
				Min.x <= Max.x && Min.y <= Max.y && Min.z <= Max.z;
		}

		[[nodiscard]] bool IsEmpty() const noexcept
		{
			return Min.x == Max.x && Min.y == Max.y && Min.z == Max.z;
		}

		[[nodiscard]] glm::dvec3 Center() const noexcept { return (Min + Max) * 0.5; }
		[[nodiscard]] glm::dvec3 Extent() const noexcept { return (Max - Min) * 0.5; }

		// Horizontal XZ distance from a world-space double point to this cell's XZ footprint (0 when inside).
		[[nodiscard]] f64 DistanceXZ(const glm::dvec3& point) const noexcept
		{
			const f64 dx = (std::max)(0.0, (std::max)(Min.x - point.x, point.x - Max.x));
			const f64 dz = (std::max)(0.0, (std::max)(Min.z - point.z, point.z - Max.z));
			return std::sqrt(dx * dx + dz * dz);
		}
	};

	struct WorldPartitionConfig
	{
		f64 CellSize = 256.0;
		f64 LoadRadius = 512.0;
		f64 UnloadRadius = 640.0;
		f64 HLODRadius = 1024.0;
		uint32 MaxConcurrentLoads = 4u;
	};

	enum class EWorldCellState : uint8
	{
		Unloaded = 0,
		Loading = 1,
		Loaded = 2,
		HLODProxy = 3,
		Unloading = 4
	};

	struct WorldCellDesc
	{
		WorldCellCoord Coord{};
		std::string SceneUri;
		WorldCellBounds Bounds{};
		entt::entity HLODEntity = entt::null;
		std::string HLODAssetUri;

		[[nodiscard]] bool HasHLOD() const noexcept
		{
			return HLODEntity != entt::null || !HLODAssetUri.empty();
		}
	};

	struct WorldCellRuntimeState
	{
		WorldCellDesc Desc{};
		std::string SubSceneName;
		EWorldCellState State = EWorldCellState::Unloaded;
		bool HLODActive = false;
		bool UsesSceneManagerStream = false;
		f64 LastDistance = 0.0;
		uint64 LastTransitionTick = 0u;
	};

	struct WorldPartitionStats
	{
		uint32 RegisteredCells = 0u;
		uint32 UnloadedCells = 0u;
		uint32 LoadingCells = 0u;
		uint32 LoadedCells = 0u;
		uint32 HLODProxyCells = 0u;
		uint32 UnloadingCells = 0u;
		uint32 ActiveHLODProxies = 0u;
		uint64 TotalLoadStarts = 0u;
		uint64 TotalLoadCompletions = 0u;
		uint64 TotalLoadFailures = 0u;
		uint64 TotalUnloads = 0u;
		uint64 TotalHLODActivations = 0u;
		uint64 TotalHLODDeactivations = 0u;
	};

	// Spatial grid streaming & HLOD proxy state-machine manager for Large World Coordinates.
	// Lives strictly in Engine/World with zero Render dependency.
	class ENGINE_API WorldPartitionManager
	{
	public:
		using CellStateChangedCallback = std::function<void(const WorldCellCoord&, EWorldCellState, EWorldCellState)>;
		using HLODStateChangedCallback = std::function<void(const WorldCellCoord&, bool)>;

		explicit WorldPartitionManager(const WorldPartitionConfig& config = {});
		~WorldPartitionManager() = default;

		void SetConfig(const WorldPartitionConfig& config) noexcept;
		[[nodiscard]] const WorldPartitionConfig& GetConfig() const noexcept { return m_Config; }

		// Optional ECS registry that owns HLOD proxy entities (toggles FlagComponent visibility on HLOD transitions).
		void SetHLODRegistry(entt::registry* registry) noexcept { m_HLODRegistry = registry; }
		[[nodiscard]] entt::registry* GetHLODRegistry() const noexcept { return m_HLODRegistry; }

		void SetCellStateChangedCallback(CellStateChangedCallback callback) { m_OnCellStateChanged = std::move(callback); }
		void SetHLODStateChangedCallback(HLODStateChangedCallback callback) { m_OnHLODStateChanged = std::move(callback); }

		bool RegisterCell(const WorldCellDesc& desc);
		bool RegisterCell(
			WorldCellCoord coord,
			std::string sceneUri,
			const WorldCellBounds& bounds = {},
			entt::entity hlodEntity = entt::null,
			std::string hlodAssetUri = {});
		bool UnregisterCell(WorldCellCoord coord, SceneManager* optionalSceneManager = nullptr);
		void Clear(SceneManager* optionalSceneManager = nullptr);

		// Evaluates streaming hysteresis, MaxConcurrentLoads throttling, and HLOD activation against streaming sources.
		void UpdateStreaming(const glm::dvec3& sourceWorldPos, SceneManager* optionalSceneManager = nullptr);
		void UpdateStreaming(std::span<const glm::dvec3> sourcesWorldPos, SceneManager* optionalSceneManager = nullptr);

		// Advances streaming repeatedly until no cells remain in Loading/Unloading or maxSteps is reached.
		uint32 FlushStreaming(
			const glm::dvec3& sourceWorldPos,
			SceneManager* optionalSceneManager = nullptr,
			uint32 maxSteps = 16u);

		// Explicit hooks for custom async loaders when optionalSceneManager is not used.
		bool NotifyCellLoaded(WorldCellCoord coord);
		bool NotifyCellUnloaded(WorldCellCoord coord);

		[[nodiscard]] EWorldCellState GetCellState(WorldCellCoord coord) const noexcept;
		[[nodiscard]] bool IsCellHLODActive(WorldCellCoord coord) const noexcept;
		[[nodiscard]] bool HasCell(WorldCellCoord coord) const noexcept;
		[[nodiscard]] bool TryGetCellRuntime(WorldCellCoord coord, WorldCellRuntimeState& outState) const;
		[[nodiscard]] std::size_t GetRegisteredCellCount() const noexcept { return m_Cells.size(); }
		[[nodiscard]] WorldPartitionStats GetStats() const noexcept;
		[[nodiscard]] uint64 GetUpdateTick() const noexcept { return m_UpdateTick; }

		[[nodiscard]] WorldCellCoord WorldToCellCoord(const glm::dvec3& worldPos) const noexcept;
		[[nodiscard]] WorldCellBounds ComputeDefaultCellBounds(WorldCellCoord coord) const noexcept;
		[[nodiscard]] glm::dvec3 GetCellCenterWorld(WorldCellCoord coord) const noexcept;
		[[nodiscard]] static std::string MakeCellSubSceneName(WorldCellCoord coord);

	private:
		void TransitionState(WorldCellRuntimeState& cell, EWorldCellState nextState);
		void SetHLODActive(WorldCellRuntimeState& cell, bool active);
		[[nodiscard]] f64 ComputeMinDistanceXZ(
			const WorldCellBounds& bounds,
			std::span<const glm::dvec3> sourcesWorldPos) const noexcept;
		[[nodiscard]] uint32 CountCellsInState(EWorldCellState state) const noexcept;

	private:
		WorldPartitionConfig m_Config{};
		entt::registry* m_HLODRegistry = nullptr;
		std::unordered_map<WorldCellCoord, WorldCellRuntimeState, WorldCellCoordHash> m_Cells;
		CellStateChangedCallback m_OnCellStateChanged;
		HLODStateChangedCallback m_OnHLODStateChanged;
		uint64 m_UpdateTick = 0u;
		uint64 m_TotalLoadStarts = 0u;
		uint64 m_TotalLoadCompletions = 0u;
		uint64 m_TotalLoadFailures = 0u;
		uint64 m_TotalUnloads = 0u;
		uint64 m_TotalHLODActivations = 0u;
		uint64 m_TotalHLODDeactivations = 0u;
	};
}
