#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"
#include "NavMesh.h"
#include <glm/glm.hpp>
#include <vector>
#include <cstddef>

namespace Engine
{
	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_NAV_AGENT"), CATEGORY("CATEGORY_NAVIGATION"))
	struct NavAgentComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"))
		bool enabled = true;

		static constexpr auto ComponentEnableMember = &NavAgentComponent::enabled;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MOVE_SPEED"), RANGE(0.0f, 100.0f), CATEGORY("CATEGORY_NAV_MOVEMENT"))
		f32 moveSpeed = 3.5f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_STOPPING_DISTANCE"), RANGE(0.01f, 10.0f), CATEGORY("CATEGORY_NAV_MOVEMENT"))
		f32 stoppingDistance = 0.25f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_AGENT_RADIUS"), RANGE(0.01f, 10.0f), CATEGORY("CATEGORY_NAV_MOVEMENT"))
		f32 agentRadius = 0.4f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_TARGET_POSITION"), CATEGORY("CATEGORY_NAV_PATH"))
		vec3 targetPosition = vec3(0.0f);

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_HAS_DESTINATION"), CATEGORY("CATEGORY_NAV_PATH"))
		bool hasDestination = false;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_AUTO_REPATH"), CATEGORY("CATEGORY_NAV_PATH"))
		bool autoRepath = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_NAV_CLICK_TO_MOVE"), CATEGORY("CATEGORY_NAV_PATH"))
		bool clickToMove = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_NAV_AVOID_AGENTS"), CATEGORY("CATEGORY_NAV_MOVEMENT"))
		bool avoidAgents = false;

		// 비직렬화 런타임 상태
		std::vector<vec3> path;
		std::vector<NavMeshPathTraversal> pathTraversals;
		std::vector<NavMeshMovementLink> excludedMovementLinks;
		f32 traversalElapsed = 0.0f;
		bool traversalWasAirborne = false;
		f32 stalledTime = 0.0f;
		f32 bestWaypointDistance = -1.0f;
		size_t currentWaypointIndex = 0;
		bool pathPending = false;
		bool reachedDestination = false;
		bool movementFailed = false;
		f32 clickRetargetCooldown = 0.0f;
		vec3 velocity = vec3(0.0f);

		void SetDestination(const vec3& dest)
		{
			if (!hasDestination || dest != targetPosition)
				excludedMovementLinks.clear();
			targetPosition = dest;
			hasDestination = true;
			pathPending = true;
			reachedDestination = false;
			movementFailed = false;
			if (traversalElapsed > 0.0f)
			{
				return;
			}
			ClearPath();
		}

		void Stop()
		{
			hasDestination = false;
			pathPending = false;
			reachedDestination = false;
			movementFailed = false;
			excludedMovementLinks.clear();
			ClearPath();
			velocity = vec3(0.0f);
		}

		void FailMovement()
		{
			Stop();
			movementFailed = true;
		}

		void ClearPath()
		{
			path.clear();
			pathTraversals.clear();
			traversalElapsed = 0.0f;
			traversalWasAirborne = false;
			stalledTime = 0.0f;
			bestWaypointDistance = -1.0f;
			currentWaypointIndex = 0;
		}

		[[nodiscard]] bool HasActivePath() const
		{
			return hasDestination && !reachedDestination && currentWaypointIndex < path.size();
		}
	};
}
