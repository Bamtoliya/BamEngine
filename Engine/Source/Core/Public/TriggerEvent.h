#pragma once
#include <cstdint>
#include <entt/entity/entity.hpp>
namespace Engine
{
	enum class ETriggerEventType : std::uint8_t
	{
		Enter,
		Stay,
		Exit
	};

	struct TriggerEvent
	{
		entt::entity entityA = entt::null;
		entt::entity entityB = entt::null;
		ETriggerEventType type = ETriggerEventType::Enter;
	};
}