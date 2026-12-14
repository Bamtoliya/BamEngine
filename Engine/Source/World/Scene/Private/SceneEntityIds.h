#pragma once

#include "Types.h"
#include <limits>

namespace Engine::SceneEntityIds
{
	// 0은 비어 있는 영속 참조에 사용한다.
	constexpr uint64 Next(uint64 id)
	{
		return id == (std::numeric_limits<uint64>::max)() ? 1 : id + 1;
	}
	static_assert(Next((std::numeric_limits<uint64>::max)()) == 1);

	template<typename OccupiedIds>
	uint64 FirstAvailable(uint64 candidate, const OccupiedIds& occupied)
	{
		while (occupied.contains(candidate))
			candidate = Next(candidate);
		return candidate;
	}
}
