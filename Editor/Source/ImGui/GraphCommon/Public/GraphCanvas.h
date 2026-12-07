#pragma once

#include "GraphLayout.h"
#include <imgui_node_editor.h>
#include <span>
#include <string>
#include <vector>

namespace EditorUI { class ToolbarLayout; }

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

	// 우클릭한 노드/링크가 현재 선택에 없으면 단일 선택으로 전환하고, 이미 선택돼 있으면 다중 선택을 유지한다.
	bool PreserveOrSelectNode(ed::NodeId node);
	bool PreserveOrSelectLink(ed::LinkId link);

	enum class ELinkContextAction { None, AddReroute, Delete };

	// 4개 그래프 편집기 공용 링크(와이어) 컨텍스트 메뉴 항목.
	ELinkContextAction DrawLinkContextMenu(bool canEdit, bool showAddReroute);

	// 툴바에 공통 화면 맞춤(F) 아이콘 및 단축키 힌트를 그린다.
	bool DrawResetViewToolbarIcon(EditorUI::ToolbarLayout& toolbar, const char* tooltipKey = "Action.Graph.ResetView");
	// 3단계 와이어 스타일(Curved=0, ElectronicHybrid=1, Straight=2) 순환 아이콘.
	bool DrawWireStyleToolbarIcon(EditorUI::ToolbarLayout& toolbar, int& wireStyleIndex);

	// 아직 배치되지 않았거나(크기 0, 위치 FLT_MAX) 존재하지 않는 노드는 false.
	bool TryGetNodeRect(ed::NodeId node, GraphNodeRect& rect);

	// 맞춤·균등 배치 하위 메뉴. 고른 방향 문자('W','S','A','D','H','V')를 돌려주고, 고르지 않으면 0.
	// 단축키 힌트는 그래프 공용 액션("Graph.AlignTop" 등)에서 읽는다.
	char DrawAlignmentMenu(size_t selectedNodeCount);

	struct FindNodeEntry
	{
		ed::NodeId Id;
		std::string Label;
		std::string Subtitle;
	};

	// Ctrl+F 노드 검색·점프 팝업을 그린다. 노드를 고르면 선택·이동 후 true를 반환한다.
	bool DrawFindNodePopup(const char* popupId, bool& openRequested, char* searchBuffer, size_t searchBufferSize,
		std::span<const FindNodeEntry> entries, ed::NodeId* outSelectedNodeId = nullptr);
}
