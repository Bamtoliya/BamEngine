#include "AIBlackboard.h"
#include "Logger.h"

namespace Engine
{
	bool AIBlackboard::AddKey(const std::string& name, AIBlackboardValue initialValue)
	{
		if (name.empty() || m_Values.contains(name))
		{
			BAM_LOG(Warn, "Engine", "AI", "Blackboard key '{}' is empty or already exists.", name);
			return false;
		}
		m_Values.emplace(name, std::move(initialValue));
		return true;
	}

	bool AIBlackboard::Set(const std::string& name, const AIBlackboardValue& value)
	{
		const auto found = m_Values.find(name);
		if (found == m_Values.end() || found->second.index() != value.index())
		{
			BAM_LOG(Warn, "Engine", "AI", "Blackboard write rejected for key '{}' (missing key or type mismatch).", name);
			return false;
		}
		found->second = value;
		return true;
	}

	std::optional<EAIBlackboardType> AIBlackboard::GetKeyType(const std::string& name) const
	{
		const auto found = m_Values.find(name);
		if (found == m_Values.end())
		{
			return std::nullopt;
		}
		return TypeOf(found->second);
	}

	entt::entity AIBlackboard::GetValidEntity(const entt::registry& world, const std::string& name) const
	{
		const entt::entity* entity = Get<entt::entity>(name);
		if (!entity || *entity == entt::null || !world.valid(*entity))
		{
			return entt::null;
		}
		return *entity;
	}

	const AIBlackboardValue* AIBlackboard::Find(const std::string& name, EAIBlackboardType expected) const
	{
		const auto found = m_Values.find(name);
		if (found == m_Values.end() || TypeOf(found->second) != expected)
		{
			BAM_LOG(Warn, "Engine", "AI", "Blackboard read rejected for key '{}' (missing key or type mismatch).", name);
			return nullptr;
		}
		return &found->second;
	}
}
