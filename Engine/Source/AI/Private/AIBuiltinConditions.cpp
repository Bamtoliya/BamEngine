#include "AIBuiltinConditions.h"
#include "AIWorldQuery.h"

namespace Engine
{
	AIHasEntityCondition::AIHasEntityCondition(std::string key, bool expected)
		: m_Key(std::move(key)), m_Expected(expected)
	{
	}

	bool AIHasEntityCondition::Evaluate(const AITaskContext& context) const
	{
		const bool hasEntity = context.blackboard.GetValidEntity(context.world, m_Key) != entt::null;
		return hasEntity == m_Expected;
	}

	AIBoolKeyCondition::AIBoolKeyCondition(std::string key, bool expected)
		: m_Key(std::move(key)), m_Expected(expected)
	{
	}

	bool AIBoolKeyCondition::Evaluate(const AITaskContext& context) const
	{
		const bool* value = context.blackboard.Get<bool>(m_Key);
		return value && *value == m_Expected;
	}

	AIDistanceToKeyCondition::AIDistanceToKeyCondition(std::string key, EAIDistanceCompare compare, f32 distance)
		: m_Key(std::move(key)), m_Compare(compare), m_Distance(distance)
	{
	}

	bool AIDistanceToKeyCondition::Evaluate(const AITaskContext& context) const
	{
		vec3 selfPosition(0.0f);
		vec3 keyPosition(0.0f);
		if (!AIDetail::TryGetEntityWorldPosition(context.world, context.self, selfPosition) ||
			!AIDetail::TryResolveKeyPosition(context.world, context.blackboard, m_Key, keyPosition))
		{
			return false;
		}
		const f32 distance = glm::distance(selfPosition, keyPosition);
		return m_Compare == EAIDistanceCompare::Less ? distance < m_Distance : distance > m_Distance;
	}
}
