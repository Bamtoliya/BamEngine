#include "MaterialEditor.h"
#include "NodeEditorUI.h"
#include "GraphCanvas.h"
#include "EditorUI.h"
#include "ShortcutManager.h"
#include "GraphMessageLocalization.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "IconsFontAwesome7.h"
#include "ShaderGraphCompiler.h"
#include "ShaderNodeLibrary.h"
#include "GraphNodePalette.h"
#include <imgui_node_editor.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <cmath>

namespace ed = ax::NodeEditor;


Engine::GraphPinReference MaterialEditor::ResolveCanvasPin(ed::PinId id, Engine::EGraphPinDirection* direction) const
{
	for (const auto& node : m_ShaderGraph.Data.GetNodes())
	{
		const auto* definition = m_GraphRegistry.Find(node.Type);
		if (!definition) continue;
		for (const auto& pin : definition->Pins)
		{
			if (pin.LiteralOnly || FindPinId({ node.Id, pin.Key }) != static_cast<int>(id.Get())) continue;
			if (direction) *direction = pin.Direction;
			return { node.Id, pin.Key };
		}
	}
	return {};
}

void MaterialEditor::HandleConnections()
{
	// 1. 새 링크 생성. EndCreate()는 BeginCreate()가 true일 때만 호출해야 한다(라이브러리 assert).
	if (ed::BeginCreate())
	{
		// QueryNewLink의 첫 핀은 입력 핀이 아니라 드래그를 시작한 핀이다. 방향은 핀 정의로 판정한다.
		ed::PinId startPinId, endPinId;
		if (ed::QueryNewLink(&startPinId, &endPinId) && startPinId && endPinId)
		{
			Engine::EGraphPinDirection startDirection{}, endDirection{};
			const auto start = ResolveCanvasPin(startPinId, &startDirection);
			const auto end = ResolveCanvasPin(endPinId, &endDirection);
			const bool startIsOutput = startDirection == Engine::EGraphPinDirection::Output;
			const auto& from = startIsOutput ? start : end;
			const auto& to = startIsOutput ? end : start;

			// 입력 핀에는 링크 하나만 둔다. 기존 연결을 끊고 새로 잇는 작업을 사본에서 먼저 확인해 실패하면 원본을 건드리지 않는다.
			Engine::Graph candidate = m_ShaderGraph.Data;
			bool valid = start.Node != 0 && end.Node != 0 && startDirection != endDirection && start.Node != end.Node;
			if (valid)
			{
				std::vector<Engine::GraphLinkId> replaced;
				for (const auto& link : candidate.GetLinks())
					if (link.To == to) replaced.push_back(link.Id);
				for (const auto linkId : replaced)
					valid = valid && candidate.Disconnect(linkId).Succeeded();
				valid = valid && candidate.Connect(m_GraphRegistry, from, to).Succeeded();
			}

			if (!valid)
			{
				ed::RejectNewItem(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), 2.0f);
			}
			else if (ed::AcceptNewItem())
			{
				m_ShaderGraph.Data = std::move(candidate);
				CommitShaderGraphEdit();
			}
		}

		// 핀을 빈 곳에 놓으면 그 핀을 기준으로 노드 메뉴를 연다. 팝업은 생성 트랜잭션이 끝난 뒤 캔버스에서 연다.
		ed::PinId droppedPinId;
		if (ed::QueryNewNode(&droppedPinId) && ed::AcceptNewItem())
		{
			m_MenuSourcePin = ResolveCanvasPin(droppedPinId);
			const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
			m_AddPosition = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
			PrepareNodeMenu(m_MenuSourcePin);
			m_OpenAddNodePopup = true;
		}

		ed::EndCreate();
	}

	// 2. 링크·노드 삭제. 삭제 트랜잭션 안에서는 대상만 모으고, EndDelete() 뒤에 한 번에 지운 다음 이력 한 건으로 기록한다.
	if (ed::BeginDelete())
	{
		std::vector<Engine::GraphLinkId> linksToDelete;
		std::vector<Engine::GraphNodeId> nodesToDelete;

		ed::LinkId linkId;
		while (ed::QueryDeletedLink(&linkId))
		{
			if (ed::AcceptDeletedItem())
				linksToDelete.push_back(static_cast<Engine::GraphLinkId>(linkId.Get()));
		}

		ed::NodeId nodeId;
		while (ed::QueryDeletedNode(&nodeId))
		{
			if (ed::AcceptDeletedItem())
				nodesToDelete.push_back(static_cast<Engine::GraphNodeId>(nodeId.Get()));
		}
		ed::EndDelete();

		bool changed = false;
		for (const auto id : linksToDelete)
			changed |= m_ShaderGraph.Data.Disconnect(id).Succeeded();
		for (const auto id : nodesToDelete)
			changed |= m_ShaderGraph.Data.RemoveNode(id).Succeeded();
		if (changed)
		{
			m_SelectedNode = 0;
			m_SelectedLink = 0;
			CommitShaderGraphEdit();
		}
	}
}

void MaterialEditor::ReadSelection()
{
	m_SelectedNodes.clear();
	for (const auto id : GraphCommon::GetSelectedNodeIds())
		m_SelectedNodes.push_back(static_cast<Engine::GraphNodeId>(id.Get()));

	m_SelectedLinks.clear();
	for (const auto id : GraphCommon::GetSelectedLinkIds())
		m_SelectedLinks.push_back(static_cast<Engine::GraphLinkId>(id.Get()));

	m_SelectedNode = m_SelectedNodes.empty() ? 0 : m_SelectedNodes.front();
	m_SelectedLink = m_SelectedLinks.empty() ? 0 : m_SelectedLinks.front();
}

void MaterialEditor::ReserveEditorIds()
{
	// 노드 위치 동기화
	for (const auto& node : m_ShaderGraph.Data.GetNodes())
	{
		const auto pos = ed::GetNodePosition(ed::NodeId(node.Id));
		if (pos.x != FLT_MAX && pos.y != FLT_MAX && (pos.x != 0.0f || pos.y != 0.0f))
		{
			(void)m_ShaderGraph.Data.SetNodePosition(node.Id, pos.x, pos.y);
		}
	}
}

int MaterialEditor::FindPinId(const Engine::GraphPinReference& reference) const
{
	if (reference.Node == 0 || reference.Pin.empty()) return 0;
	const uint32_t pinHash = std::hash<std::string>{}(reference.Pin) & 0x3FF;
	return static_cast<int>((reference.Node << 10) | pinHash);
}

std::pair<int, int> MaterialEditor::GetConnectionPins(const Engine::GraphLink& link) const
{
	return { FindPinId(link.From), FindPinId(link.To) };
}

ImU32 MaterialEditor::PinColor(Engine::EGraphPinType type) const
{
	switch (type)
	{
	case Engine::EGraphPinType::Bool:   return IM_COL32(230, 70, 70, 255);
	case Engine::EGraphPinType::Int:    return IM_COL32(70, 200, 230, 255);
	case Engine::EGraphPinType::Float:  return IM_COL32(150, 230, 70, 255);
	case Engine::EGraphPinType::Float2: return IM_COL32(230, 200, 70, 255);
	case Engine::EGraphPinType::Float3: return IM_COL32(230, 140, 70, 255);
	case Engine::EGraphPinType::Float4: return IM_COL32(200, 100, 230, 255);
	case Engine::EGraphPinType::String: return IM_COL32(230, 120, 180, 255);
	case Engine::EGraphPinType::Object: return IM_COL32(70, 120, 230, 255);
	default: return IM_COL32(180, 180, 180, 255);
	}
}


void MaterialEditor::DrawCommentNode(const Engine::GraphNode& node)
{
	ImVec2 groupSize(400.0f, 250.0f);
	const auto foundSize = node.InputValues.find("Size");
	if (foundSize != node.InputValues.end() && std::holds_alternative<std::array<float, 2>>(foundSize->second))
	{
		const auto size = std::get<std::array<float, 2>>(foundSize->second);
		groupSize = ImVec2(size[0], size[1]);
	}

	ed::PushStyleColor(ed::StyleColor_NodeBg, ImColor(255, 255, 255, 14));
	ed::PushStyleColor(ed::StyleColor_NodeBorder, ImColor(255, 255, 255, 40));
	ed::PushStyleColor(ed::StyleColor_HovNodeBorder, ImColor(255, 255, 255, 120));
	ed::PushStyleColor(ed::StyleColor_SelNodeBorder, ImColor(255, 220, 60, 220));
	ed::PushStyleVar(ed::StyleVar_NodeRounding, 6.0f);
	ed::PushStyleVar(ed::StyleVar_NodeBorderWidth, 1.2f);
	ed::PushStyleVar(ed::StyleVar_GroupRounding, 6.0f);
	ed::PushStyleVar(ed::StyleVar_GroupBorderWidth, 1.2f);

	ed::BeginNode(ed::NodeId(node.Id));
	ImGui::PushID(static_cast<int>(node.Id));
	ImGui::BeginGroup();
	if (m_EditingCommentNode == node.Id && CanEditShaderGraph())
	{
		if (m_FocusCommentTitle) ImGui::SetKeyboardFocusHere();
		m_FocusCommentTitle = false;
		ImGui::SetNextItemWidth((std::max)(120.0f, groupSize.x - 30.0f));
		const bool submitted = ImGui::InputText("##CommentTitle", &m_CommentDraft,
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
		if (Engine::InputManager::Get().IsKeyButtonDown(Engine::EKeyCode::Escape))
			m_EditingCommentNode = 0;
		else if (submitted || ImGui::IsItemDeactivated())
		{
			if (m_CommentDraft != node.Comment && m_ShaderGraph.Data.SetNodeComment(node.Id, m_CommentDraft).Succeeded())
				CommitShaderGraphEdit();
			m_EditingCommentNode = 0;
		}
	}
	else
	{
		ImGui::TextUnformatted(node.Comment.empty() ? LOCAL_CSTR("EditorCommon.Comment") : node.Comment.c_str());
		if (CanEditShaderGraph() && ImGui::IsItemHovered() &&
			Engine::InputManager::Get().IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
		{
			m_CommentDraft = node.Comment;
			m_EditingCommentNode = node.Id;
			m_FocusCommentTitle = true;
		}
	}
	ed::Group(groupSize);
	ImGui::EndGroup();
	ImGui::PopID();
	ed::EndNode();
	ed::PopStyleVar(4);
	ed::PopStyleColor(4);

	ed::NodeState state{};
	if (ed::GetNodeState(ed::NodeId(node.Id), &state) && state.GroupSize.x > 0.0f && state.GroupSize.y > 0.0f &&
		(std::abs(state.GroupSize.x - groupSize.x) > 0.5f || std::abs(state.GroupSize.y - groupSize.y) > 0.5f))
	{
		const auto result = m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { node.Id, "Size" },
			std::array<float, 2>{ state.GroupSize.x, state.GroupSize.y });
		if (result.Succeeded()) CommitShaderGraphEdit();
	}
}

void MaterialEditor::CreateCommentBoxFromSelection(const ImVec2* anchor)
{
	if (!CanEditShaderGraph() || !m_GraphReady || !m_ShaderGraph.Context) return;
	const GraphCommon::GraphCanvasScope restore;
	ed::SetCurrentEditor(m_ShaderGraph.Context);

	const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
	ImVec2 position = anchor ? *anchor : ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
	ImVec2 size(400.0f, 250.0f);
	if (const auto bounds = GraphCommon::CommentBoundsAround(CollectSelectedNodeRects(nullptr)))
	{
		position = ImVec2(bounds->position.x, bounds->position.y);
		size = ImVec2(bounds->size.x, bounds->size.y);
	}
	const auto added = m_ShaderGraph.Data.AddNode(m_GraphRegistry, "Core.Comment");
	if (!added.Succeeded()) return;
	(void)m_ShaderGraph.Data.SetInputValue(m_GraphRegistry, { added.Node, "Size" }, std::array<float, 2>{ size.x, size.y });
	(void)m_ShaderGraph.Data.SetNodePosition(added.Node, position.x, position.y);
	ed::SetNodePosition(ed::NodeId(added.Node), position);
	CommitShaderGraphEdit();
}

void MaterialEditor::DrawRerouteNode(const Engine::GraphNode& node)
{
	const auto* schema = m_GraphRegistry.Find(node.Type);
	if (!schema) return;

	const auto* inPin = m_GraphRegistry.FindPin(node.Type, "In");
	const auto* outPin = m_GraphRegistry.FindPin(node.Type, "Out");
	if (!inPin || !outPin) return;

	const ImU32 pinColor = PinColor(inPin->Type);
	const bool straight = m_WireStyle == EWireStyle::Straight;
	if (straight) ed::PushStyleVar(ed::StyleVar_LinkStrength, 0.0f);
	ed::PushStyleColor(ed::StyleColor_NodeBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	ed::PushStyleColor(ed::StyleColor_NodeBorder, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	ed::PushStyleColor(ed::StyleColor_HovNodeBorder, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	ed::PushStyleColor(ed::StyleColor_SelNodeBorder, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
	ed::PushStyleVar(ed::StyleVar_NodeBorderWidth, 0.0f);
	ed::PushStyleVar(ed::StyleVar_HoveredNodeBorderWidth, 0.0f);
	ed::PushStyleVar(ed::StyleVar_SelectedNodeBorderWidth, 0.0f);
	ed::PushStyleVar(ed::StyleVar_NodePadding, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));

	ed::BeginNode(ed::NodeId(node.Id));
	ImGui::PushID(static_cast<int>(node.Id));
	const ImVec4 dotColor = ed::IsNodeSelected(ed::NodeId(node.Id))
		? ImVec4(1.0f, 0.85f, 0.3f, 1.0f)
		: ImGui::ColorConvertU32ToFloat4(pinColor);
	ImGui::TextColored(dotColor, ICON_FA_CIRCLE);
	const ImVec2 dotMin = ImGui::GetItemRectMin();
	const ImVec2 dotMax = ImGui::GetItemRectMax();
	const ImVec2 dotCenter((dotMin.x + dotMax.x) * 0.5f, (dotMin.y + dotMax.y) * 0.5f);

	ed::BeginPin(ed::PinId(FindPinId({ node.Id, "In" })), ed::PinKind::Input);
	ed::PinRect(dotMin, ImVec2(dotCenter.x, dotMax.y));
	ed::PinPivotRect(dotCenter, dotCenter);
	ed::EndPin();
	ed::BeginPin(ed::PinId(FindPinId({ node.Id, "Out" })), ed::PinKind::Output);
	ed::PinRect(ImVec2(dotCenter.x, dotMin.y), dotMax);
	ed::PinPivotRect(dotCenter, dotCenter);
	ed::EndPin();
	ImGui::PopID();
	ed::EndNode();
	ed::PopStyleVar(4);
	ed::PopStyleColor(4);
	if (straight) ed::PopStyleVar();
}

void MaterialEditor::InsertRerouteNodeOnLink(Engine::GraphLinkId linkId)
{
	if (!CanEditShaderGraph() || !m_GraphReady || linkId == 0) return;

	const auto links = m_ShaderGraph.Data.GetLinks();
	const auto linkIt = std::find_if(links.begin(), links.end(),
		[linkId](const Engine::GraphLink& l) { return l.Id == linkId; });
	if (linkIt == links.end()) return;

	const auto originalFrom = linkIt->From;
	const auto originalTo = linkIt->To;
	const auto* fromNode = m_ShaderGraph.Data.FindNode(originalFrom.Node);
	const auto* fromPin = fromNode ? m_GraphRegistry.FindPin(fromNode->Type, originalFrom.Pin) : nullptr;
	if (!fromPin) return;

	std::string rerouteType;
	switch (fromPin->Type)
	{
	case Engine::EGraphPinType::Bool: rerouteType = "Core.Reroute.Bool"; break;
	case Engine::EGraphPinType::Int: rerouteType = "Core.Reroute.Int"; break;
	case Engine::EGraphPinType::Float: rerouteType = "Core.Reroute.Float"; break;
	case Engine::EGraphPinType::Float2: rerouteType = "Core.Reroute.Float2"; break;
	case Engine::EGraphPinType::Float3: rerouteType = "Core.Reroute.Float3"; break;
	case Engine::EGraphPinType::Float4: rerouteType = "Core.Reroute.Float4"; break;
	default: return;
	}

	if (!m_ShaderGraph.Data.Disconnect(linkId).Succeeded()) return;
	const auto added = m_ShaderGraph.Data.AddNode(m_GraphRegistry, rerouteType);
	if (!added.Succeeded() || added.Node == 0) return;

	(void)m_ShaderGraph.Data.SetNodePosition(added.Node, m_AddPosition.x, m_AddPosition.y);
	(void)m_ShaderGraph.Data.Connect(m_GraphRegistry, originalFrom, { added.Node, "In" });
	(void)m_ShaderGraph.Data.Connect(m_GraphRegistry, { added.Node, "Out" }, originalTo);
	if (m_ShaderGraph.Context)
	{
		const GraphCommon::GraphCanvasScope restore(m_ShaderGraph.Context);
		ed::SetNodePosition(ed::NodeId(added.Node), m_AddPosition);
	}
	m_SelectedNode = added.Node;
	m_SelectedNodes = { added.Node };
	m_SelectedLinks.clear();
	CommitShaderGraphEdit();
}

std::vector<GraphCommon::GraphNodeRect> MaterialEditor::CollectSelectedNodeRects(std::vector<Engine::GraphNodeId>* ids) const
{
	std::vector<GraphCommon::GraphNodeRect> rects;
	for (const auto id : m_SelectedNodes)
	{
		const auto* node = m_ShaderGraph.Data.FindNode(id);
		GraphCommon::GraphNodeRect rect;
		if (!node || node->Type == "Core.Comment" || node->Type == "System.Comment" || !GraphCommon::TryGetNodeRect(ed::NodeId(id), rect)) continue;
		rects.push_back(rect);
		if (ids) ids->push_back(id);
	}
	return rects;
}

void MaterialEditor::AlignSelectedNodes(char direction)
{
	if (!CanEditShaderGraph() || !m_ShaderGraph.Context) return;
	const GraphCommon::GraphCanvasScope restore(m_ShaderGraph.Context);
	std::vector<Engine::GraphNodeId> ids;
	const auto positions = GraphCommon::AlignNodeRects(direction, CollectSelectedNodeRects(&ids));
	for (size_t i = 0; i < ids.size(); ++i)
	{
		ed::SetNodePosition(ed::NodeId(ids[i]), ImVec2(positions[i].x, positions[i].y));
		// Undo 스냅샷이 새 위치를 담도록 문서에도 바로 반영한다.
		(void)m_ShaderGraph.Data.SetNodePosition(ids[i], positions[i].x, positions[i].y);
	}
	CommitShaderGraphEdit();
}

void MaterialEditor::DuplicateSelection()
{
	if (!m_GraphReady || !m_ShaderGraph.Context) return;
	const GraphCommon::GraphCanvasScope restore;
	ed::SetCurrentEditor(m_ShaderGraph.Context);

	std::vector<Engine::GraphNodeId> newNodes;
	for (auto id : m_SelectedNodes)
	{
		const auto* node = m_ShaderGraph.Data.FindNode(id);
		if (!node) continue;
		auto diag = m_ShaderGraph.Data.AddNode(m_GraphRegistry, node->Type);
		if (diag.Succeeded() && !m_ShaderGraph.Data.GetNodes().empty())
		{
			auto newId = m_ShaderGraph.Data.GetNodes().back().Id;
			const auto pos = ed::GetNodePosition(ed::NodeId(id));
			ed::SetNodePosition(ed::NodeId(newId), ImVec2(pos.x + 30.0f, pos.y + 30.0f));
			newNodes.push_back(newId);
		}
	}
	if (!newNodes.empty())
	{
		CommitShaderGraphEdit();
	}
}

void MaterialEditor::BreakAllNodeLinks(Engine::GraphNodeId nodeId)
{
	std::vector<Engine::GraphLinkId> linksToRemove;
	for (const auto& link : m_ShaderGraph.Data.GetLinks())
	{
		if (link.From.Node == nodeId || link.To.Node == nodeId)
			linksToRemove.push_back(link.Id);
	}
	for (auto lId : linksToRemove)
		(void)m_ShaderGraph.Data.Disconnect(lId);

	CommitShaderGraphEdit();
}

void MaterialEditor::PrepareNodeMenu(const Engine::GraphPinReference& sourcePin)
{
	m_NodeCandidates = FindGraphNodeCandidates(m_ShaderGraph.Data, m_GraphRegistry, sourcePin);
	std::erase_if(m_NodeCandidates, [this](const GraphNodeCandidate& candidate)
	{
		// 지운 커스텀 함수의 노드 정의는 레지스트리에 남으므로(GraphRegistry에 제거가 없음) 문서에 있는 함수만 보인다.
		if (candidate.Type.starts_with("Custom."))
			return !m_ShaderGraph.Data.FindCustomFunction(candidate.Type.substr(7));
		// 서브그래프 노드도 레지스트리에 다른 문서 것이 남으므로 이 문서의 인터페이스·참조에 있는 것만 보인다.
		const auto& graph = m_ShaderGraph.Data;
		if (candidate.Type.starts_with("Subgraph.Call."))
			return !graph.FindSubgraph(candidate.Type.substr(14));
		if (candidate.Type.starts_with("Subgraph.Input."))
			return std::ranges::none_of(graph.GetSubgraphInputs(), [&](const auto& pin) { return candidate.Type == Engine::Graph::SubgraphInputNodeType(pin.Name); });
		if (candidate.Type == Engine::Graph::SubgraphOutputNodeType)
			return graph.GetSubgraphOutputs().empty();
		return !Engine::ShaderGraphCompiler::SupportsNode(candidate.Type);
	});
	m_NodeSearch[0] = '\0';
	m_NewParameterName[0] = '\0';
}

void MaterialEditor::DrawNodeMenu()
{
	if (ImGui::BeginPopup("##MaterialAddNodePopup"))
	{
		EditorUI::SearchBarOptions searchOptions;
		searchOptions.Width = ImGui::GetFontSize() * 28.0f;
		searchOptions.FocusOnDraw = ImGui::IsWindowAppearing();
		EditorUI::DrawSearchBar("NodeSearch", m_NodeSearch, IM_ARRAYSIZE(m_NodeSearch),
			"GraphPanel.SearchNodes", searchOptions);
		if (m_MenuSourcePin.Node == 0 && ImGui::MenuItem(LOCAL_LABEL("GraphPanel.CreateCommentBox").c_str(),
			ShortcutManager::Get().GetShortcutHint("Graph.CreateComment"), false, CanEditShaderGraph()))
			CreateCommentBoxFromSelection(&m_AddPosition);
		if (m_MenuSourcePin.Node == 0 && ImGui::BeginMenu(LOCAL_LABEL("MaterialEditor.AddParameterNode").c_str(), CanEditShaderGraph()))
		{
			ImGui::InputTextWithHint("##ParameterName", LOCAL_CSTR("MaterialEditor.ParameterNodeName"),
				m_NewParameterName, IM_ARRAYSIZE(m_NewParameterName), ImGuiInputTextFlags_CharsNoBlank);
			const std::string name(m_NewParameterName);
			const bool valid = !name.empty() &&
				name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == std::string::npos &&
				!m_ShaderGraph.Data.FindVariable(name) && !m_Material->GetParameters().contains(name);
			using Type = Engine::EGraphPinType;
			const auto addParameter = [&](const char* label, Type type, Engine::GraphValue initial)
			{
				if (!ImGui::MenuItem(label, nullptr, false, valid)) return;
				if (!AddGraphParameter(name, type, std::move(initial), &m_AddPosition))
					NotificationManager::Get().AddNotification(GetDisplayName(),
						LOCAL("MaterialEditor.ParameterDeclarationInvalid"), ELogLevel::Warn);
			};
			addParameter("Float", Type::Float, 0.0f);
			addParameter("Float2", Type::Float2, std::array<float, 2>{});
			addParameter("Float3", Type::Float3, std::array<float, 3>{});
			addParameter("Float4", Type::Float4, std::array<float, 4>{});
			ImGui::EndMenu();
		}
		ImGui::Separator();

		NodeEditorUI::DrawNodePalette(m_GraphRegistry, m_NodeCandidates, m_NodeSearch,
			[this](const GraphNodeCandidate& candidate)
			{
				const auto result = AddGraphNodeCandidate(m_ShaderGraph.Data, m_GraphRegistry, candidate, m_MenuSourcePin);
				if (!result.Succeeded()) return false;
				ed::SetNodePosition(ed::NodeId(result.Node), m_AddPosition);
				CommitShaderGraphEdit();
				return true;
			});

		ImGui::EndPopup();
	}

	if (ImGui::BeginPopup("##MaterialNodePopup"))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("GraphPanel.CreateCommentBox").c_str(),
			ShortcutManager::Get().GetShortcutHint("Graph.CreateComment"), false, CanEditShaderGraph()))
			CreateCommentBoxFromSelection();
		if (ImGui::MenuItem(LOCAL_CSTR("GraphPanel.BreakAllPinLinks")))
		{
			BreakAllNodeLinks(m_SelectedNode);
		}
		if (CanEditShaderGraph() && m_SelectedNodes.size() >= 2)
		{
			ImGui::Separator();
			if (const char direction = GraphCommon::DrawAlignmentMenu(m_SelectedNodes.size())) AlignSelectedNodes(direction);
			ImGui::Separator();
		}
		if (ImGui::MenuItem(LOCAL_CSTR("EditorCommon.Delete")))
		{
			DeleteSelectedElements();
		}
		ImGui::EndPopup();
	}
}

void MaterialEditor::DrawLinkContextMenu()
{
	if (!ImGui::BeginPopup("##MaterialLinkMenu")) return;
	const auto action = GraphCommon::DrawLinkContextMenu(CanEditShaderGraph(), true);
	if (action == GraphCommon::ELinkContextAction::AddReroute)
	{
		InsertRerouteNodeOnLink(m_ContextLinkId);
		ImGui::CloseCurrentPopup();
	}
	else if (action == GraphCommon::ELinkContextAction::Delete)
	{
		DeleteSelectedElements();
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();
}

void MaterialEditor::DrawPinContextMenu()
{
	if (!ImGui::BeginPopup("##MaterialPinMenu")) return;

	const auto* node = m_ShaderGraph.Data.FindNode(m_ContextPin.Node);
	const auto* pin = node ? m_GraphRegistry.FindPin(node->Type, m_ContextPin.Pin) : nullptr;
	if (!pin)
	{
		ImGui::CloseCurrentPopup();
	}
	else
	{
		using Action = NodeEditorUI::PinMenuAction;
		const auto links = FindGraphPinLinks(m_ShaderGraph.Data, m_ContextPin);
		const bool isInput = pin->Direction == Engine::EGraphPinDirection::Input;
		const bool canAdd = !m_IsReadOnly && !pin->LiteralOnly && (!isInput || links.empty());
		const bool canReset = !m_IsReadOnly && isInput && links.empty() && node->InputValues.contains(m_ContextPin.Pin);
		const auto name = pin->DisplayName.empty() ? pin->Key : LOCAL(pin->DisplayName);
		const auto action = NodeEditorUI::DrawPinMenu(name.c_str(), LOCAL_CSTR(NodeEditorUI::PinTypeNameKey(pin->Type)),
			canAdd, !m_IsReadOnly && !links.empty(), canReset);
		if (action == Action::AddConnectedNode)
		{
			m_MenuSourcePin = m_ContextPin;
			m_AddPosition = m_PinMenuPosition;
			PrepareNodeMenu(m_MenuSourcePin);
			m_OpenAddNodePopup = true;
		}
		else if (action == Action::BreakLinks)
		{
			bool changed = false;
			for (auto id : links)
				changed |= m_ShaderGraph.Data.Disconnect(id).Succeeded();
			if (changed) CommitShaderGraphEdit();
		}
		else if (action == Action::ResetValue && m_ShaderGraph.Data.ResetInputValue(m_GraphRegistry, m_ContextPin).Succeeded())
		{
			CommitShaderGraphEdit();
		}
	}
	ImGui::EndPopup();
}

void MaterialEditor::DeleteSelectedElements()
{
	for (auto linkId : m_SelectedLinks)
		(void)m_ShaderGraph.Data.Disconnect(linkId);
	for (auto nodeId : m_SelectedNodes)
		(void)m_ShaderGraph.Data.RemoveNode(nodeId);

	m_SelectedLinks.clear();
	m_SelectedNodes.clear();
	m_SelectedNode = 0;
	m_SelectedLink = 0;
	CommitShaderGraphEdit();
}

void MaterialEditor::OpenAddNodeMenu()
{
	// 툴바·단축키는 캔버스(ed::Begin~End) 밖에서 호출된다. ed::Suspend()는 캔버스 안에서만 쓸 수 있고,
	// 팝업도 캔버스의 ID 스택에서 열어야 DrawNodeMenu()의 BeginPopup과 맞으므로 요청만 남기고 다음 캔버스 그리기에서 연다.
	if (!m_GraphReady) return;
	m_MenuSourcePin = {};
	PrepareNodeMenu(m_MenuSourcePin);
	m_AddNodeAtMouse = true;
	m_OpenAddNodePopup = true;
}

void MaterialEditor::ResetCanvasView()
{
	if (!m_ShaderGraph.Context) return;
	const GraphCommon::GraphCanvasScope restore;
	ed::SetCurrentEditor(m_ShaderGraph.Context);
	ed::NavigateToContent(0.5f);
}
