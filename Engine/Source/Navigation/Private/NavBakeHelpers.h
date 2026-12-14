#pragma once

#include "entt/entt.hpp"
#include "RigidBodyComponent.h"
#include "RigidBody2DComponent.h"
#include "CharacterControllerComponent.h"
#include "NavAgentComponent.h"

namespace Engine
{
	inline bool IsMovingEntityForNavBake(const entt::registry& world, entt::entity entity)
	{
		if (const auto* rb = world.try_get<RigidBodyComponent>(entity))
		{
			if (rb->BodyType != ERigidBodyType::Static)
			{
				return true;
			}
		}

		if (const auto* rb2d = world.try_get<RigidBody2DComponent>(entity))
		{
			if (rb2d->BodyType != ERigidBodyType::Static)
			{
				return true;
			}
		}

		if (world.any_of<CharacterControllerComponent, NavAgentComponent>(entity))
		{
			return true;
		}

		return false;
	}
}
