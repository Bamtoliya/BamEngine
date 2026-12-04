#pragma once

#include "GraphLayout.h"
#include <imgui_node_editor.h>
#include <vector>

// 그래프 편집기 공용 캔버스 도구. 데이터 반영과 Undo 기록은 각 편집기가 한다.
namespace Editor::GraphCommon
{
	namespace ed = ax::NodeEditor;

	// 노드 편집기 컨텍스트를 바꾸고(null이면 그대로) 범위를 벗어날 때 이전 컨텍스트로 되돌린다.
	class GraphCanvasScope
	{
	public:
		explicit GraphCanvasScope(ed::EditorContext* context = nullptr) : m_Previous(ed::GetCurrentEditor())
		{
			if (context) ed::SetCurrentEditor(context);
		}
		~GraphCanvasScope() { ed::SetCurrentEditor(m_Previous); }
		GraphCanvasScope(const GraphCanvasScope&) = delete;
		GraphCanvasScope& operator=(const GraphCanvasScope&) = delete;

	private:
		ed::EditorContext* m_Previous;
	};

	std::vector<ed::NodeId> GetSelectedNodeIds();
	std::vector<ed::LinkId> GetSelectedLinkIds();

	// 아직 배치되지 않았거나(크기 0, 위치 FLT_MAX) 존재하지 않는 노드는 false.
	bool TryGetNodeRect(ed::NodeId node, GraphNodeRect& rect);

	// 맞춤·균등 배치 하위 메뉴. 고른 방향 문자('W','S','A','D','H','V')를 돌려주고, 고르지 않으면 0.
	// shortcutPrefix("Graph", "Animator" 등)가 있으면 "<prefix>.AlignTop" 같은 액션의 단축키 힌트를 표시한다.
	char DrawAlignmentMenu(size_t selectedNodeCount, const char* shortcutPrefix);
}
