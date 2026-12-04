#include "GraphLayout.h"
#include <iostream>

namespace
{
	using Editor::GraphCommon::GraphNodeRect;

	bool Near(const glm::vec2& a, const glm::vec2& b) { return glm::length(a - b) < 1e-4f; }

	bool Expect(bool condition, const char* message)
	{
		if (!condition) std::cerr << "[GraphLayoutCheck] " << message << "\n";
		return condition;
	}
}

int main()
{
	using Editor::GraphCommon::AlignNodeRects;
	using Editor::GraphCommon::CommentBoundsAround;

	// 크기가 다른 두 노드
	const std::vector<GraphNodeRect> pair = { { { 10.0f, 40.0f }, { 100.0f, 50.0f } }, { { 200.0f, 20.0f }, { 60.0f, 80.0f } } };
	const auto top = AlignNodeRects('W', pair);
	const auto bottom = AlignNodeRects('S', pair);
	const auto left = AlignNodeRects('A', pair);
	const auto right = AlignNodeRects('D', pair);
	const bool aligned =
		Expect(Near(top[0], { 10.0f, 20.0f }) && Near(top[1], { 200.0f, 20.0f }), "Top must use the smallest Y.") &&
		Expect(Near(bottom[0], { 10.0f, 50.0f }) && Near(bottom[1], { 200.0f, 20.0f }), "Bottom must align bottom edges.") &&
		Expect(Near(left[0], { 10.0f, 40.0f }) && Near(left[1], { 10.0f, 20.0f }), "Left must use the smallest X.") &&
		Expect(Near(right[0], { 160.0f, 40.0f }) && Near(right[1], { 200.0f, 20.0f }), "Right must align right edges.");
	if (!aligned) return 1;

	// 정렬되지 않은 입력 순서에서도 양 끝을 고정하고 가운데 노드의 간격을 같게 둔다. 결과는 입력 순서를 유지한다.
	const std::vector<GraphNodeRect> three = { { { 300.0f, 0.0f }, { 50.0f, 10.0f } }, { { 0.0f, 5.0f }, { 50.0f, 10.0f } }, { { 40.0f, 9.0f }, { 100.0f, 10.0f } } };
	const auto horizontal = AlignNodeRects('H', three);
	// 전체 폭 350, 노드 폭 합 200 → 간격 75. 가운데 노드 x = 0 + 50 + 75.
	if (!Expect(Near(horizontal[0], { 300.0f, 0.0f }) && Near(horizontal[1], { 0.0f, 5.0f }) && Near(horizontal[2], { 125.0f, 9.0f }), "Horizontal distribution mismatch."))
		return 2;
	const auto vertical = AlignNodeRects('V', three);
	// 세로: y 0(10) · 5(10) · 9(10), 전체 19, 합 30 → 간격 -5.5. 가운데 y = 0 + 10 - 5.5.
	if (!Expect(Near(vertical[1], { 0.0f, 4.5f }) && Near(vertical[0], { 300.0f, 0.0f }) && Near(vertical[2], { 40.0f, 9.0f }), "Vertical distribution mismatch."))
		return 3;

	// 개수가 모자라거나 방향이 잘못되면 그대로 둔다.
	const std::vector<GraphNodeRect> one = { pair[0] };
	if (!Expect(Near(AlignNodeRects('W', one)[0], pair[0].position), "Single node must not move.") ||
		!Expect(Near(AlignNodeRects('H', pair)[1], pair[1].position), "Distribution needs three nodes.") ||
		!Expect(Near(AlignNodeRects('X', pair)[0], pair[0].position), "Unknown direction must not move nodes.") ||
		!Expect(AlignNodeRects('W', {}).empty(), "Empty input must give empty output."))
		return 4;

	// 주석 박스: 좌우 35, 아래 25, 위 25 + 머리글 32 여백. 기존 GraphPanel·MaterialEditor 수치와 같다.
	const auto bounds = CommentBoundsAround(pair);
	if (!Expect(bounds && Near(bounds->position, { -25.0f, -37.0f }) && Near(bounds->size, { 320.0f, 162.0f }), "Comment bounds mismatch.") ||
		!Expect(!CommentBoundsAround({}), "Comment bounds of nothing must be empty."))
		return 5;

	std::cout << "[GraphLayoutCheck] All tests passed.\n";
	return 0;
}
