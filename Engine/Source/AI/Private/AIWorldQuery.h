#pragma once

#include "AIBlackboard.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"

// AI Task·Condition이 공유하는 내부 위치 조회. Unity 빌드에서 중복 정의를 피하려고 한 곳에 둔다.
namespace Engine::AIDetail
{
	inline bool TryGetEntityWorldPosition(const entt::registry& world, entt::entity entity, vec3& outPosition)
	{
		if (entity == entt::null || !world.valid(entity))
		{
			return false;
		}
		if (const auto* worldTransform = world.try_get<WorldTransformComponent>(entity))
		{
			outPosition = vec3(worldTransform->worldMatrix[3]);
			return true;
		}
		if (const auto* transform = world.try_get<TransformComponent>(entity))
		{
			outPosition = transform->position;
			return true;
		}
		return false;
	}

	// Vec3 키는 그 값을, Entity 키는 살아 있는 대상의 월드 위치를 반환한다. 다른 타입·누락은 false.
	inline bool TryResolveKeyPosition(const entt::registry& world, const AIBlackboard& blackboard, const std::string& key, vec3& outPosition)
	{
		const auto keyType = blackboard.GetKeyType(key);
		if (keyType == EAIBlackboardType::Vec3)
		{
			outPosition = *blackboard.Get<vec3>(key);
			return true;
		}
		if (keyType == EAIBlackboardType::Entity)
		{
			return TryGetEntityWorldPosition(world, blackboard.GetValidEntity(world, key), outPosition);
		}
		return false;
	}
}
