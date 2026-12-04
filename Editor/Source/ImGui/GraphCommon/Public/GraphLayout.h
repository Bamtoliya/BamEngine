#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <vector>

// 그래프 편집기(GraphPanel·MaterialEditor·AnimatorGraphPanel) 공용 배치 계산. 노드 편집기 상태에 의존하지 않는다.
namespace Editor::GraphCommon
{
	struct GraphNodeRect
	{
		glm::vec2 position{ 0.0f };
		glm::vec2 size{ 0.0f };
	};

	// direction: 'W' 위, 'S' 아래, 'A' 왼쪽, 'D' 오른쪽 맞춤, 'H' 가로·'V' 세로 균등 배치(양 끝 노드는 고정).
	// 입력과 같은 순서의 새 위치를 돌려준다. 맞춤은 2개, 균등 배치는 3개 미만이거나 방향이 잘못되면 위치를 바꾸지 않는다.
	inline std::vector<glm::vec2> AlignNodeRects(char direction, std::span<const GraphNodeRect> rects)
	{
		std::vector<glm::vec2> result;
		result.reserve(rects.size());
		for (const auto& rect : rects) result.push_back(rect.position);

		const bool distribute = direction == 'H' || direction == 'V';
		if (rects.size() < (distribute ? 3u : 2u)) return result;

		constexpr float max = std::numeric_limits<float>::max();
		switch (direction)
		{
		case 'W':
		{
			float top = max;
			for (const auto& rect : rects) top = std::min(top, rect.position.y);
			for (auto& position : result) position.y = top;
			break;
		}
		case 'S':
		{
			float bottom = -max;
			for (const auto& rect : rects) bottom = std::max(bottom, rect.position.y + rect.size.y);
			for (size_t i = 0; i < rects.size(); ++i) result[i].y = bottom - rects[i].size.y;
			break;
		}
		case 'A':
		{
			float left = max;
			for (const auto& rect : rects) left = std::min(left, rect.position.x);
			for (auto& position : result) position.x = left;
			break;
		}
		case 'D':
		{
			float right = -max;
			for (const auto& rect : rects) right = std::max(right, rect.position.x + rect.size.x);
			for (size_t i = 0; i < rects.size(); ++i) result[i].x = right - rects[i].size.x;
			break;
		}
		case 'H':
		case 'V':
		{
			const int axis = direction == 'H' ? 0 : 1;
			std::vector<size_t> order(rects.size());
			std::iota(order.begin(), order.end(), size_t{ 0 });
			std::ranges::sort(order, {}, [&](size_t i) { return rects[i].position[axis]; });

			float total = 0.0f;
			for (const auto& rect : rects) total += rect.size[axis];
			const auto& first = rects[order.front()];
			const auto& last = rects[order.back()];
			const float span = last.position[axis] + last.size[axis] - first.position[axis];
			const float gap = (span - total) / static_cast<float>(rects.size() - 1);
			float cursor = first.position[axis];
			for (size_t k = 1; k + 1 < order.size(); ++k)
			{
				cursor += rects[order[k - 1]].size[axis] + gap;
				result[order[k]][axis] = cursor;
			}
			break;
		}
		default: break;
		}
		return result;
	}

	// 노드들을 감싸는 주석 박스. 머리글 높이만큼 위쪽 여백을 더 둔다. 노드가 없으면 nullopt.
	inline std::optional<GraphNodeRect> CommentBoundsAround(std::span<const GraphNodeRect> rects)
	{
		if (rects.empty()) return std::nullopt;
		glm::vec2 min(std::numeric_limits<float>::max());
		glm::vec2 max(-std::numeric_limits<float>::max());
		for (const auto& rect : rects)
		{
			min = glm::min(min, rect.position);
			max = glm::max(max, rect.position + rect.size);
		}
		constexpr glm::vec2 padding(35.0f, 25.0f);
		constexpr float headerHeight = 32.0f;
		return GraphNodeRect{ min - padding - glm::vec2(0.0f, headerHeight), max - min + padding * 2.0f + glm::vec2(0.0f, headerHeight) };
	}
}
