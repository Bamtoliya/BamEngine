#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "Scene.h"
#include "GraphGameplayTarget.h"
#include "AIControllerComponent.h"
#include "AIBlackboard.h"
#include "GraphAITask.h"
#include <array>
#include <cstdint>
#include <string>

namespace Engine::GraphGameplay
{
	// ── AI Blackboard·그래프 Task 노드 (AIDecisionPlan B5) ──
	// 대상 엔티티(-1이면 그래프 소유 엔티티)의 AIControllerComponent Blackboard를 읽고 쓴다.
	// 키가 없거나 타입이 다르면 읽기는 기본값, 쓰기는 무시된다(Blackboard가 진단 로그를 남긴다).
	namespace Detail
	{
		inline AIBlackboard* ResolveAIBlackboard(std::int64_t entityId)
		{
			Scene* scene = GraphSystem::GetCurrentScene();
			if (!scene) return nullptr;
			auto& reg = scene->GetRegistry();
			const entt::entity target = ResolveGameplayTargetEntity(reg, entityId);
			auto* controller = target != entt::null ? reg.try_get<AIControllerComponent>(target) : nullptr;
			return controller ? &controller->runtime.blackboard : nullptr;
		}

		template<typename T>
		T ReadAIBlackboard(std::int64_t entityId, const std::string& key, T fallback)
		{
			const AIBlackboard* blackboard = ResolveAIBlackboard(entityId);
			const T* value = blackboard ? blackboard->Get<T>(key) : nullptr;
			return value ? *value : fallback;
		}

		inline void WriteAIBlackboard(std::int64_t entityId, const std::string& key, const AIBlackboardValue& value)
		{
			if (AIBlackboard* blackboard = ResolveAIBlackboard(entityId)) (void)blackboard->Set(key, value);
		}
	}

	FUNCTION(GRAPH_PURE("AI.GetBlackboardBool"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_BOOL"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline bool GetBlackboardBool(std::int64_t entityId, std::string key)
	{
		return Detail::ReadAIBlackboard<bool>(entityId, key, false);
	}

	FUNCTION(GRAPH_PURE("AI.GetBlackboardInt"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_INT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline std::int64_t GetBlackboardInt(std::int64_t entityId, std::string key)
	{
		return Detail::ReadAIBlackboard<int32>(entityId, key, 0);
	}

	FUNCTION(GRAPH_PURE("AI.GetBlackboardFloat"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_FLOAT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline float GetBlackboardFloat(std::int64_t entityId, std::string key)
	{
		return Detail::ReadAIBlackboard<f32>(entityId, key, 0.0f);
	}

	FUNCTION(GRAPH_PURE("AI.GetBlackboardVector"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_VECTOR"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline std::array<float, 3> GetBlackboardVector(std::int64_t entityId, std::string key)
	{
		const vec3 value = Detail::ReadAIBlackboard<vec3>(entityId, key, vec3(0.0f));
		return { value.x, value.y, value.z };
	}

	// 값이 없거나 삭제된 엔티티면 -1.
	FUNCTION(GRAPH_PURE("AI.GetBlackboardEntity"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_ENTITY"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline std::int64_t GetBlackboardEntity(std::int64_t entityId, std::string key)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		const AIBlackboard* blackboard = Detail::ResolveAIBlackboard(entityId);
		if (!scene || !blackboard) return -1;
		const entt::entity value = blackboard->GetValidEntity(scene->GetRegistry(), key);
		return value == entt::null ? -1 : static_cast<std::int64_t>(entt::to_integral(value));
	}

	FUNCTION(GRAPH_CALLABLE("AI.SetBlackboardBool"), DISPLAY_NAME("NODE_AI_SET_BLACKBOARD_BOOL"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_DEFAULT("value", false), GRAPH_PIN_NAME("value", "PIN_VALUE"))
	inline void SetBlackboardBool(std::int64_t entityId, std::string key, bool value)
	{
		Detail::WriteAIBlackboard(entityId, key, value);
	}

	FUNCTION(GRAPH_CALLABLE("AI.SetBlackboardInt"), DISPLAY_NAME("NODE_AI_SET_BLACKBOARD_INT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_DEFAULT("value", 0), GRAPH_PIN_NAME("value", "PIN_VALUE"))
	inline void SetBlackboardInt(std::int64_t entityId, std::string key, std::int64_t value)
	{
		Detail::WriteAIBlackboard(entityId, key, static_cast<int32>(value));
	}

	FUNCTION(GRAPH_CALLABLE("AI.SetBlackboardFloat"), DISPLAY_NAME("NODE_AI_SET_BLACKBOARD_FLOAT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
	inline void SetBlackboardFloat(std::int64_t entityId, std::string key, float value)
	{
		Detail::WriteAIBlackboard(entityId, key, value);
	}

	FUNCTION(GRAPH_CALLABLE("AI.SetBlackboardVector"), DISPLAY_NAME("NODE_AI_SET_BLACKBOARD_VECTOR"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("value", "PIN_VALUE"))
	inline void SetBlackboardVector(std::int64_t entityId, std::string key, std::array<float, 3> value)
	{
		Detail::WriteAIBlackboard(entityId, key, vec3(value[0], value[1], value[2]));
	}

	// GraphEvent Task의 결과를 알린다. 그 Task의 다음 판정(같은 이벤트 안이면 같은 Tick)에 Success/Failure로 끝난다.
	FUNCTION(GRAPH_CALLABLE("AI.FinishTask"), DISPLAY_NAME("NODE_AI_FINISH_TASK"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("success", true), GRAPH_PIN_NAME("success", "PIN_SUCCESS"))
	inline void FinishTask(std::int64_t entityId, bool success)
	{
		const auto code = success ? GraphAITask::EResultCode::Success : GraphAITask::EResultCode::Failure;
		Detail::WriteAIBlackboard(entityId, GraphAITask::GraphTaskResultKey, static_cast<int32>(code));
	}
}
