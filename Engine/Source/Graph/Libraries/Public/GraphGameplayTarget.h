#pragma once

#include "GraphSystem.h"
#include <cstdint>
#include <limits>
#include <entt/entity/registry.hpp>

namespace Engine::GraphGameplay
{
	namespace Detail
	{
		inline entt::entity ResolveGameplayTargetEntity(const entt::registry& reg, std::int64_t targetEntityId)
		{
			if (targetEntityId < 0)
			{
				const entt::entity current = GraphSystem::GetCurrentEntity();
				return (current != entt::null && reg.valid(current)) ? current : entt::null;
			}
			if (targetEntityId > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()))
				return entt::null;
			const entt::entity target = static_cast<entt::entity>(static_cast<std::uint32_t>(targetEntityId));
			return reg.valid(target) ? target : entt::null;
		}
	}
}
