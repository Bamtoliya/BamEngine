#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "Scene.h"
#include "GraphGameplayTarget.h"
#include "EventBindingSystem.h"
#ifndef BAM_WITH_GAMEPLAY_PACK
#define BAM_WITH_GAMEPLAY_PACK 1
#endif
#if BAM_WITH_GAMEPLAY_PACK
#include "HealthComponent.h"
#endif
#include "ComponentEnable.h"
#include <array>
#include <cstdint>

namespace Engine::GraphGameplay
{
	// ── 이벤트 바인딩 값: EventBindingComponent의 Graph 대상(Event.OnCustomEvent)이 실행되는 동안만 유효하고, 밖에서는 0·-1이다 ──
	// Particle.Collision: 위치는 충돌 지점, 값은 충돌 속력, 상대는 레이캐스트로 맞은 엔티티(바닥 평면이면 -1). Collision.*: 값은 상대 속력.
	FUNCTION(GRAPH_PURE("EventBinding.GetPosition"), DISPLAY_NAME("NODE_EVENT_BINDING_GET_POSITION"), CATEGORY("CATEGORY_EVENT"))
		inline std::array<float, 3> GetEventBindingPosition()
	{
		const vec3 position = EventBindingSystem::GetCurrentPosition();
		return { position.x, position.y, position.z };
	}

	FUNCTION(GRAPH_PURE("EventBinding.GetValue"), DISPLAY_NAME("NODE_EVENT_BINDING_GET_VALUE"), CATEGORY("CATEGORY_EVENT"))
		inline float GetEventBindingValue()
	{
		return EventBindingSystem::GetCurrentValue();
	}

	FUNCTION(GRAPH_PURE("EventBinding.GetConstant"), DISPLAY_NAME("NODE_EVENT_BINDING_GET_CONSTANT"), CATEGORY("CATEGORY_EVENT"))
		inline float GetEventBindingConstant()
	{
		return EventBindingSystem::GetCurrentConstant();
	}

	FUNCTION(GRAPH_PURE("EventBinding.GetOther"), DISPLAY_NAME("NODE_EVENT_BINDING_GET_OTHER"), CATEGORY("CATEGORY_EVENT"))
		inline std::int64_t GetEventBindingOther()
	{
		const entt::entity other = EventBindingSystem::GetCurrentOther();
		return other == entt::null ? -1 : static_cast<std::int64_t>(static_cast<std::uint32_t>(other));
	}

	// ── 게임플레이 체력 노드 (Gameplay) ──
	FUNCTION(GRAPH_CALLABLE("Gameplay.ApplyDamage"), DISPLAY_NAME("NODE_GAMEPLAY_APPLY_DAMAGE"),
		CATEGORY("CATEGORY_GAMEPLAY"),
		GRAPH_PIN_DEFAULT("amount", 0.0f), GRAPH_PIN_DEFAULT("targetEntityId", -1), GRAPH_PIN_NAME("amount", "PIN_AMOUNT"),
		GRAPH_PIN_NAME("targetEntityId", "PIN_TARGET_ENTITY_ID"))
		inline float ApplyDamage(float amount, std::int64_t targetEntityId)
	{
#if BAM_WITH_GAMEPLAY_PACK
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return 0.0f;

		auto& reg = scene->GetRegistry();
		const entt::entity target = Detail::ResolveGameplayTargetEntity(reg, targetEntityId);
		if (target == entt::null) return 0.0f;

		auto* health = TryGetEnabledComponent<HealthComponent>(reg, target);
		if (!health) return 0.0f;
		return health->ApplyDamage(amount);
#else
		(void)amount; (void)targetEntityId;
		return 0.0f;
#endif
	}

	FUNCTION(GRAPH_CALLABLE("Gameplay.Heal"), DISPLAY_NAME("NODE_GAMEPLAY_HEAL"), CATEGORY("CATEGORY_GAMEPLAY"),
		GRAPH_PIN_DEFAULT("amount", 0.0f), GRAPH_PIN_DEFAULT("targetEntityId", -1), GRAPH_PIN_NAME("amount", "PIN_AMOUNT"),
		GRAPH_PIN_NAME("targetEntityId", "PIN_TARGET_ENTITY_ID"))
		inline float Heal(float amount, std::int64_t targetEntityId)
	{
#if BAM_WITH_GAMEPLAY_PACK
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return 0.0f;

		auto& reg = scene->GetRegistry();
		const entt::entity target = Detail::ResolveGameplayTargetEntity(reg, targetEntityId);
		if (target == entt::null) return 0.0f;

		auto* health = TryGetEnabledComponent<HealthComponent>(reg, target);
		if (!health) return 0.0f;
		return health->Heal(amount);
#else
		(void)amount; (void)targetEntityId;
		return 0.0f;
#endif
	}

	FUNCTION(GRAPH_PURE("Gameplay.GetHealth"), DISPLAY_NAME("NODE_GAMEPLAY_GET_HEALTH"), CATEGORY("CATEGORY_GAMEPLAY"),
		GRAPH_PIN_DEFAULT("targetEntityId", -1), GRAPH_PIN_NAME("targetEntityId", "PIN_TARGET_ENTITY_ID"))
		inline float GetHealth(std::int64_t targetEntityId)
	{
#if BAM_WITH_GAMEPLAY_PACK
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return 0.0f;

		const auto& reg = scene->GetRegistry();
		const entt::entity target = Detail::ResolveGameplayTargetEntity(reg, targetEntityId);
		if (target == entt::null) return 0.0f;

		const auto* health = TryGetEnabledComponent<HealthComponent>(reg, target);
		return health ? health->currentHealth : 0.0f;
#else
		(void)targetEntityId;
		return 0.0f;
#endif
	}
}
