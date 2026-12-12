#pragma once

#include "GraphAnnotations.h"
#include "GraphGameplayApi.h"
#include <array>
#include <cstdint>

namespace Engine::GraphGameplay
{
	// ── 내비게이션 & AI 노드 (Navigation / AI) ──
	FUNCTION(GRAPH_CALLABLE("Nav.SetDestination"), DISPLAY_NAME("NODE_NAV_SET_DESTINATION"),
		CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f),
		GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("x", "PIN_X"),
		GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
	inline void SetDestination(std::int64_t entityId, float x, float y, float z)
	{
		GraphGameplayLibrary::SetNavDestination(entityId, x, y, z);
	}

	FUNCTION(GRAPH_CALLABLE("Nav.Stop"), DISPLAY_NAME("NODE_NAV_STOP"), CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline void StopNavigation(std::int64_t entityId)
	{
		GraphGameplayLibrary::StopNav(entityId);
	}

	FUNCTION(GRAPH_PURE("Nav.HasReachedDestination"), DISPLAY_NAME("NODE_NAV_HAS_REACHED_DESTINATION"),
		CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline bool HasReachedDestination(std::int64_t entityId)
	{
		return GraphGameplayLibrary::HasReachedNavDestination(entityId);
	}

	FUNCTION(GRAPH_PURE("AI.GetDetectedTarget"), DISPLAY_NAME("NODE_AI_GET_DETECTED_TARGET"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline std::int64_t GetDetectedTarget(std::int64_t entityId)
	{
		return GraphGameplayLibrary::GetAIDetectedTarget(entityId);
	}

	FUNCTION(GRAPH_PURE("AI.HasLineOfSight"), DISPLAY_NAME("NODE_AI_HAS_LINE_OF_SIGHT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline bool HasLineOfSight(std::int64_t entityId)
	{
		return GraphGameplayLibrary::HasAILineOfSight(entityId);
	}

	// ── 내비게이션 그리드 동적 장애물 노드 (NavGrid) ──
	FUNCTION(GRAPH_CALLABLE("NavGrid.SetObstacleBox"), DISPLAY_NAME("NODE_NAV_GRID_SET_OBSTACLE_BOX"),
		CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("addObstacle", true), GRAPH_PIN_NAME("minBounds", "PIN_MIN_BOUNDS"),
		GRAPH_PIN_NAME("maxBounds", "PIN_MAX_BOUNDS"), GRAPH_PIN_NAME("addObstacle", "PIN_ADD_OBSTACLE"))
	inline std::int64_t SetNavGridObstacleBox(std::array<float, 3> minBounds, std::array<float, 3> maxBounds, bool addObstacle)
	{
		return GraphGameplayLibrary::SetNavGridObstacleBox(
			vec3(minBounds[0], minBounds[1], minBounds[2]),
			vec3(maxBounds[0], maxBounds[1], maxBounds[2]),
			addObstacle);
	}

	FUNCTION(GRAPH_CALLABLE("NavGrid.SetObstacleCircle"), DISPLAY_NAME("NODE_NAV_GRID_SET_OBSTACLE_CIRCLE"),
		CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("radius", 1.0f), GRAPH_PIN_DEFAULT("addObstacle", true), GRAPH_PIN_NAME("center", "PIN_CENTER"),
		GRAPH_PIN_NAME("radius", "PIN_RADIUS"), GRAPH_PIN_NAME("addObstacle", "PIN_ADD_OBSTACLE"))
	inline std::int64_t SetNavGridObstacleCircle(std::array<float, 3> center, float radius, bool addObstacle)
	{
		return GraphGameplayLibrary::SetNavGridObstacleCircle(
			vec3(center[0], center[1], center[2]),
			radius,
			addObstacle);
	}

	FUNCTION(GRAPH_CALLABLE("NavGrid.ClearObstacles"), DISPLAY_NAME("NODE_NAV_GRID_CLEAR_OBSTACLES"),
		CATEGORY("CATEGORY_NAVIGATION"))
	inline void ClearNavGridObstacles()
	{
		GraphGameplayLibrary::ClearNavGridObstacles();
	}
}
