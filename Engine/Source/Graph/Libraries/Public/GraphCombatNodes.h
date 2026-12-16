#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "Scene.h"
#include "GraphGameplayApi.h"
#include "GameplayFeedbackService.h"
#include <cstdint>
#include <limits>
#include <span>

namespace Engine::GraphGameplay
{
	// ── 전투 피드백 노드 (Combat) ──
	FUNCTION(GRAPH_CALLABLE("Combat.TriggerHitstop"), DISPLAY_NAME("NODE_COMBAT_TRIGGER_HITSTOP"),
		CATEGORY("CATEGORY_COMBAT"),
		GRAPH_PIN_DEFAULT("duration", 0.08f), GRAPH_PIN_DEFAULT("timeScale", 0.0f),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"), GRAPH_PIN_NAME("timeScale", "PIN_TIME_SCALE"))
	inline void TriggerHitstop(float duration, float timeScale)
	{
		GraphGameplayLibrary::TriggerHitstop(duration, timeScale);
	}

	FUNCTION(GRAPH_PURE("Combat.IsHitstopActive"), DISPLAY_NAME("NODE_COMBAT_IS_HITSTOP_ACTIVE"),
		CATEGORY("CATEGORY_COMBAT"))
	inline bool IsHitstopActive()
	{
		return GraphGameplayLibrary::IsHitstopActive();
	}

	FUNCTION(GRAPH_CALLABLE("Combat.TriggerCameraShake"), DISPLAY_NAME("NODE_COMBAT_TRIGGER_CAMERA_SHAKE"),
		CATEGORY("CATEGORY_COMBAT"),
		GRAPH_PIN_DEFAULT("intensity", 0.5f), GRAPH_PIN_DEFAULT("duration", 0.25f), GRAPH_PIN_DEFAULT("frequency", 25.0f),
		GRAPH_PIN_NAME("intensity", "PIN_INTENSITY"), GRAPH_PIN_NAME("duration", "PIN_DURATION"),
		GRAPH_PIN_NAME("frequency", "PIN_FREQUENCY"))
	inline void TriggerCameraShake(float intensity, float duration, float frequency)
	{
		GraphGameplayLibrary::TriggerCameraShake(intensity, duration, frequency);
	}

	FUNCTION(GRAPH_PURE("Combat.IsCameraShakeActive"), DISPLAY_NAME("NODE_COMBAT_IS_CAMERA_SHAKE_ACTIVE"),
		CATEGORY("CATEGORY_COMBAT"))
	inline bool IsCameraShakeActive()
	{
		return GraphGameplayLibrary::IsCameraShakeActive();
	}

	// ── 엔티티별 히트스톱 노드: entityId 0은 현재 엔티티. 그 엔티티 계층의 Animator·타임라인만 느려진다 ──
	FUNCTION(GRAPH_CALLABLE("Combat.TriggerEntityHitstop"), DISPLAY_NAME("NODE_COMBAT_TRIGGER_ENTITY_HITSTOP"),
		CATEGORY("CATEGORY_COMBAT"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("duration", 0.08f), GRAPH_PIN_DEFAULT("timeScale", 0.0f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("duration", "PIN_DURATION"),
		GRAPH_PIN_NAME("timeScale", "PIN_TIME_SCALE"))
	inline void TriggerEntityHitstop(std::int64_t entityId, float duration, float timeScale)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene || entityId < 0 || entityId > static_cast<std::int64_t>(std::numeric_limits<uint32>::max())) return;
		const entt::entity target = entityId == 0 ? GraphSystem::GetCurrentEntity() : static_cast<entt::entity>(static_cast<uint32>(entityId));
		if (target == entt::null) return;
		CombatEffectService::TriggerEntityHitstop(scene->GetRegistry(), std::span<const entt::entity>(&target, 1), duration, timeScale);
	}
}
