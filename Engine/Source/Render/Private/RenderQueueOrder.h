#pragma once

#include "RenderCommands.h"
#include <algorithm>

namespace Engine::RenderQueueOrder
{
	// 거리 동률이면 이 카메라의 정렬 직전 순서를 유지한다.
	inline void SortStaticBackToFront(std::vector<StaticDrawCommand>& commands, const vec3& cameraPos)
	{
		const auto distanceSq = [&cameraPos](const StaticDrawCommand& command)
			{
				const vec3 center = command.worldBounds ? command.worldBounds->Center() : vec3(command.worldMatrix[3]);
				const vec3 offset = center - cameraPos;
				return glm::dot(offset, offset);
			};

		std::stable_sort(commands.begin(), commands.end(), [&distanceSq](const StaticDrawCommand& a, const StaticDrawCommand& b)
			{
				return distanceSq(a) > distanceSq(b);
			});
	}

	inline void SortGeometrySprites(std::vector<SpriteDrawCommand>& commands)
	{
		const auto higherPriorityFirst = [](const SpriteDrawCommand& a, const SpriteDrawCommand& b)
			{
				if (a.sortingLayerID != b.sortingLayerID)
					return a.sortingLayerID > b.sortingLayerID;
				return a.orderInLayer > b.orderInLayer;
			};

		if (!std::is_sorted(commands.begin(), commands.end(), higherPriorityFirst))
			std::stable_sort(commands.begin(), commands.end(), higherPriorityFirst);
	}
}
