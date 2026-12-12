#pragma once

#include "GraphAnnotations.h"
#include "GraphGameplayApi.h"
#include <cstdint>

namespace Engine::GraphGameplay
{
	// ── Animation IK 제어 노드 ──
	FUNCTION(GRAPH_CALLABLE("AnimationIK.SetEnabled"), DISPLAY_NAME("NODE_ANIMATION_IK_SET_ENABLED"),
		CATEGORY("CATEGORY_ANIMATION/CATEGORY_ANIMATION_IK"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("enabled", true), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"),
		GRAPH_PIN_NAME("enabled", "PIN_ENABLED"))
	inline void SetAnimationIKEnabled(std::int64_t entityId, bool enabled)
	{
		if (entityId >= 0) GraphGameplayLibrary::SetAnimationIKEnabled(static_cast<uint64>(entityId), enabled);
	}

	FUNCTION(GRAPH_CALLABLE("AnimationIK.SetTwoBoneIKTarget"), DISPLAY_NAME("NODE_ANIMATION_IK_SET_TWO_BONE_IK_TARGET"),
		CATEGORY("CATEGORY_ANIMATION/CATEGORY_ANIMATION_IK"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("chainIndex", 0), GRAPH_PIN_DEFAULT("targetX", 0.0f),
		GRAPH_PIN_DEFAULT("targetY", 0.0f), GRAPH_PIN_DEFAULT("targetZ", 0.0f), GRAPH_PIN_DEFAULT("weight", 1.0f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("chainIndex", "PIN_CHAIN_INDEX"),
		GRAPH_PIN_NAME("targetX", "PIN_TARGET_X"), GRAPH_PIN_NAME("targetY", "PIN_TARGET_Y"),
		GRAPH_PIN_NAME("targetZ", "PIN_TARGET_Z"), GRAPH_PIN_NAME("weight", "PIN_WEIGHT"))
	inline void SetTwoBoneIKTarget(std::int64_t entityId, std::int64_t chainIndex, float targetX, float targetY, float targetZ, float weight = 1.0f)
	{
		if (entityId >= 0) GraphGameplayLibrary::SetTwoBoneIKTarget(static_cast<uint64>(entityId), static_cast<int32>(chainIndex), vec3(targetX, targetY, targetZ), weight);
	}

	FUNCTION(GRAPH_CALLABLE("AnimationIK.SetLookAtIKTarget"), DISPLAY_NAME("NODE_ANIMATION_IK_SET_LOOK_AT_IK_TARGET"),
		CATEGORY("CATEGORY_ANIMATION/CATEGORY_ANIMATION_IK"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("targetIndex", 0), GRAPH_PIN_DEFAULT("targetX", 0.0f),
		GRAPH_PIN_DEFAULT("targetY", 0.0f), GRAPH_PIN_DEFAULT("targetZ", 0.0f), GRAPH_PIN_DEFAULT("weight", 1.0f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("targetIndex", "PIN_TARGET_INDEX"),
		GRAPH_PIN_NAME("targetX", "PIN_TARGET_X"), GRAPH_PIN_NAME("targetY", "PIN_TARGET_Y"),
		GRAPH_PIN_NAME("targetZ", "PIN_TARGET_Z"), GRAPH_PIN_NAME("weight", "PIN_WEIGHT"))
	inline void SetLookAtIKTarget(std::int64_t entityId, std::int64_t targetIndex, float targetX, float targetY, float targetZ, float weight = 1.0f)
	{
		if (entityId >= 0) GraphGameplayLibrary::SetLookAtIKTarget(static_cast<uint64>(entityId), static_cast<int32>(targetIndex), vec3(targetX, targetY, targetZ), weight);
	}

	FUNCTION(GRAPH_CALLABLE("AnimationIK.SetFootGroundIKEnabled"),
		DISPLAY_NAME("NODE_ANIMATION_IK_SET_FOOT_GROUND_IK_ENABLED"), CATEGORY("CATEGORY_ANIMATION/CATEGORY_ANIMATION_IK"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("enabled", true), GRAPH_PIN_DEFAULT("footHeightOffset", 0.05f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("enabled", "PIN_ENABLED"),
		GRAPH_PIN_NAME("footHeightOffset", "PIN_FOOT_HEIGHT_OFFSET"))
	inline void SetFootGroundIKEnabled(std::int64_t entityId, bool enabled, float footHeightOffset = 0.05f)
	{
		if (entityId >= 0) GraphGameplayLibrary::SetFootGroundIKEnabled(static_cast<uint64>(entityId), enabled, footHeightOffset);
	}
}
