#include "AIGraphEditor.h"
#include "AIControllerComponent.h"
#include "EditorUI.h"
#include "Entity.h"
#include "Functions.h"
#include "GraphCanvas.h"
#include "HierarchyComponent.h"
#include "IconsFontAwesome7.h"
#include "ImGuiSplitter.h"
#include "LocalizationManager.h"
#include "NameComponent.h"
#include "NodeEditorUI.h"
#include "NotificationManager.h"
#include "PIEManager.h"
#include "PlatformPath.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "ShortcutManager.h"
#include <imgui_node_editor.h>
#include <algorithm>
#include <cmath>
#include <functional>

namespace ed = ax::NodeEditor;

namespace
{
	namespace AIGraphColors = Editor::NodeEditorUI::Colors;

	// FSM: Any 노드 1(출력 핀 2), 상태 i는 노드 100+i·입력 핀 1000+2i·출력 핀 1001+2i, 전환 k는 링크 100+k.
	// BT: 노드 i는 같은 규칙의 노드·핀 ID를 쓰고, 부모 → 노드 i 연결은 링크 100+i다.
	constexpr uintptr_t AIGraphAnyNode = 1;
	constexpr uintptr_t AIGraphAnyOutputPin = 2;
	uintptr_t AIGraphNodeId(size_t i) { return 100 + i; }
	uintptr_t AIGraphInputPin(size_t i) { return 1000 + i * 2; }
	uintptr_t AIGraphOutputPin(size_t i) { return 1001 + i * 2; }
	uintptr_t AIGraphLinkId(size_t i) { return 100 + i; }
	const ImVec4 AIGraphActiveColor(0.0f, 1.0f, 0.8f, 1.0f);
	constexpr size_t AIGraphNoIndex = static_cast<size_t>(-1);

	bool IsAIStateMachineAssetFile(const std::filesystem::path& path)
	{
		return Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring())).ends_with(".bamaifsm.json");
	}

	std::wstring NormalizeAIGraphPathKey(const std::filesystem::path& path)
	{
		return Engine::ToLowerWStr(path.lexically_normal().generic_wstring());
	}

	// AIControllerComponent::decisionAssetPath를 디스크 경로로 바꾼다(가상 URI 또는 프로젝트 상대 경로).
	std::filesystem::path ResolveAIDecisionPath(const std::string& reference)
	{
		const auto path = Engine::Utf8ToPath(reference);
		return Engine::PlatformPath::IsVirtualUri(reference) ? Engine::PlatformPath::ResolveUri(path) : Engine::PlatformPath::ResolveProjectRelative(path);
	}

	std::string FormatAITask(const Engine::AITaskDesc& task)
	{
		if (task.type.empty()) return LOCAL("AIGraph.NoTask");
		std::string text = task.type;
		if (!task.key.empty()) text += fmt::format(" ({})", task.key);
		if (task.duration > 0.0f) text += fmt::format(" {:.2f}s", task.duration);
		if (!task.waypoints.empty()) text += " " + LOCAL_FMT("AIGraph.WaypointCount", task.waypoints.size());
		return text;
	}

	std::string FormatAICondition(const Engine::AIConditionDesc& condition, bool invert = false)
	{
		const std::string text = condition.type == "DistanceToKey"
			? fmt::format("{} {} {} {:.2f}", condition.type, condition.key, condition.compare == Engine::EAIDistanceCompare::Less ? "<" : ">", condition.distance)
			: fmt::format("{} {} == {}", condition.type, condition.key, condition.expected ? "true" : "false");
		return invert ? "NOT " + text : text;
	}

	const char* AIBTNodeTypeKey(Engine::EAIBTNodeType type)
	{
		switch (type)
		{
		case Engine::EAIBTNodeType::Selector: return "AIGraph.Selector";
		case Engine::EAIBTNodeType::Sequence: return "AIGraph.Sequence";
		case Engine::EAIBTNodeType::Decorator: return "AIGraph.Decorator";
		case Engine::EAIBTNodeType::Task: break;
		}
		return "AIGraph.Task";
	}

	ImU32 AIBTNodeTypeColor(Engine::EAIBTNodeType type)
	{
		switch (type)
		{
		case Engine::EAIBTNodeType::Selector: return AIGraphColors::HeaderDefault;
		case Engine::EAIBTNodeType::Sequence: return AIGraphColors::HeaderFunction;
		case Engine::EAIBTNodeType::Decorator: return AIGraphColors::HeaderAnyState;
		case Engine::EAIBTNodeType::Task: break;
		}
		return AIGraphColors::HeaderState;
	}

	const char* AITransitionResultKey(Engine::EAITransitionResult result)
	{
		switch (result)
		{
		case Engine::EAITransitionResult::Success: return "AIGraph.ResultSuccess";
		case Engine::EAITransitionResult::Failure: return "AIGraph.ResultFailure";
		case Engine::EAITransitionResult::Any: break;
		}
		return "AIGraph.ResultAny";
	}

	size_t FindAIStateIndex(const Engine::AIStateMachineAsset& asset, const std::string& name)
	{
		const auto found = std::ranges::find(asset.states, name, &Engine::AIStateDesc::name);
		return found != asset.states.end() ? static_cast<size_t>(found - asset.states.begin()) : AIGraphNoIndex;
	}

	// 부모는 목록에서 자식보다 앞에 있어야 하므로 앞쪽만 찾는다(잘못된 에셋도 그릴 수 있도록 실패는 AIGraphNoIndex).
	size_t FindAITreeParent(const Engine::AIBehaviorTreeAsset& asset, size_t node)
	{
		for (size_t i = 0; i < node; ++i)
		{
			if (asset.nodes[i].name == asset.nodes[node].parent) return i;
		}
		return AIGraphNoIndex;
	}

	// 헤더·본문 줄·좌우 핀을 가진 노드. 핀 ID가 0이면 그쪽 핀은 그리지 않는다.
	void DrawAIGraphNode(uintptr_t nodeId, const char* title, const char* badge, const std::vector<std::string>& lines, uintptr_t inputPin, uintptr_t outputPin, ImU32 headerColor, bool active)
	{
		ed::BeginNode(nodeId);
		ImGui::PushID(static_cast<int>(nodeId));
		ImGui::BeginGroup();
		const float headerBottom = Editor::NodeEditorUI::BeginNodeHeader(title, 160.0f, badge, ImVec4(1.0f, 0.85f, 0.4f, 1.0f));
		ImGui::Spacing();
		for (const std::string& line : lines) ImGui::TextUnformatted(line.c_str());
		if (active) ImGui::TextColored(AIGraphActiveColor, "%s", LOCAL_CSTR("AIGraph.Active"));
		const float pinY = (headerBottom + ImGui::GetCursorScreenPos().y) * 0.5f;
		ImGui::EndGroup();

		std::vector<Editor::NodeEditorUI::BorderPin> pins;
		if (inputPin) pins.emplace_back(inputPin, ed::PinKind::Input, pinY, AIGraphColors::PinInput);
		if (outputPin) pins.emplace_back(outputPin, ed::PinKind::Output, pinY, AIGraphColors::PinOutput);
		Editor::NodeEditorUI::DrawNodeBorderPins(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), pins);
		ImGui::PopID();
		ed::EndNode();
		Editor::NodeEditorUI::DrawNodeHeader(nodeId, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), headerBottom, active ? AIGraphColors::HeaderStateActive : headerColor);
	}

	void AIGraphDetailRow(const char* labelKey, const std::string& value)
	{
		EditorUI::PropertyRow(labelKey);
		EditorUI::TextEllipsis(value.c_str());
	}
}

AIGraphEditor::~AIGraphEditor()
{
	if (m_EditorContext)
	{
		ed::DestroyEditor(m_EditorContext);
		m_EditorContext = nullptr;
	}
}

bool AIGraphEditor::IsSupported(const std::filesystem::path& assetPath) const
{
	return IsAIStateMachineAssetFile(assetPath) || Engine::IsAIBehaviorTreeAssetPath(Engine::Unicode::WideToUtf8(assetPath.filename().wstring()));
}

void AIGraphEditor::SetTargetResource(const std::filesystem::path& assetPath)
{
	ResourceEditorInterface::SetTargetResource(assetPath);
	if (!LoadDocument())
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.AIGraphTitle"),
			LOCAL_FMT("AIGraph.LoadFailed", Engine::Unicode::WideToUtf8(assetPath.filename().wstring())), ELogLevel::Warn);
	}
}

bool AIGraphEditor::LoadDocument()
{
	m_Kind = EKind::None;
	m_InstantiateError.clear();
	m_History.Clear();
	if (m_TargetResourcePath.empty()) return false;

	const std::string path = Engine::Unicode::WideToUtf8(m_TargetResourcePath.wstring());
	if (Engine::IsAIBehaviorTreeAssetPath(path))
	{
		if (!m_Tree.LoadFromFile(path)) return false;
		m_Kind = EKind::BehaviorTree;
	}
	else
	{
		if (!m_Machine.LoadFromFile(path)) return false;
		m_Kind = EKind::StateMachine;
	}
	AutoLayoutIfMissing();
	RefreshValidation();
	m_History.Reset(CaptureDocument());
	m_ReadOnly = Engine::PlatformPath::IsReadOnlyTarget(m_TargetResourcePath);
	m_AnyNodePlaced = false;
	m_NeedLayout = true;
	m_NeedNavigate = true;
	return true;
}

// 실행할 수 없는 에셋도 구조를 보여주고, 원인은 세부 정보 창에 표시한다.
void AIGraphEditor::RefreshValidation()
{
	m_InstantiateError.clear();
	Engine::AIBlackboard blackboard;
	if (m_Kind == EKind::BehaviorTree)
		(void)m_Tree.Instantiate(blackboard, m_InstantiateError);
	else if (m_Kind == EKind::StateMachine)
		(void)m_Machine.Instantiate(blackboard, m_InstantiateError);
}

AIGraphEditor::DocumentSnapshot AIGraphEditor::CaptureDocument() const
{
	return { m_Machine, m_Tree };
}

bool AIGraphEditor::CommitDocumentEdit()
{
	if (!m_History.HasPendingEdit()) return true;
	const bool recorded = m_History.Record(CaptureDocument(), [this](const DocumentSnapshot& snapshot) { return ApplyDocumentSnapshot(snapshot); },
		LOCAL("History.Command.EditProperty"));
	RefreshValidation();
	return recorded;
}

// Undo/Redo로 되돌린 위치는 캔버스에도 적용해야 한다(캔버스 위치가 다시 문서로 동기화되므로).
bool AIGraphEditor::ApplyDocumentSnapshot(const DocumentSnapshot& snapshot)
{
	m_Machine = snapshot.machine;
	m_Tree = snapshot.tree;
	RefreshValidation();
	m_NeedLayout = true;
	return true;
}

bool AIGraphEditor::CanSaveDocument() const
{
	return m_Open && m_Kind != EKind::None && !m_ReadOnly;
}

// shortcut: 실행할 수 없는 에셋도 그대로 저장한다. 저장 전 검증 정책은 E2 4단계에서 정한다.
void AIGraphEditor::SaveResource()
{
	if (!CanSaveDocument() || !CommitDocumentEdit()) return;
	const std::string path = Engine::Unicode::WideToUtf8(m_TargetResourcePath.wstring());
	const bool saved = m_Kind == EKind::BehaviorTree ? m_Tree.SaveToFile(path) : m_Machine.SaveToFile(path);
	if (!saved)
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.AIGraphTitle"),
			LOCAL_FMT("AIGraph.SaveFailed", Engine::Unicode::WideToUtf8(m_TargetResourcePath.filename().wstring())), ELogLevel::Warn);
		return;
	}
	m_History.MarkSaved();
}

bool AIGraphEditor::CanUndoDocument() const
{
	return m_Kind != EKind::None && m_History.CanUndo() && (!m_History.HasPendingEdit() || !IsHistoryGestureActive());
}

bool AIGraphEditor::CanRedoDocument() const
{
	return m_Kind != EKind::None && m_History.CanRedo();
}

void AIGraphEditor::UndoDocument()
{
	if (CanUndoDocument() && CommitDocumentEdit()) m_History.Undo();
}

void AIGraphEditor::RedoDocument()
{
	if (CanRedoDocument()) m_History.Redo();
}

bool AIGraphEditor::RestoreSavedResource()
{
	return LoadDocument();
}

void AIGraphEditor::ReleaseResourceDocument()
{
	m_Kind = EKind::None;
	m_Machine = {};
	m_Tree = {};
	m_InstantiateError.clear();
	m_History.Clear();
}

void AIGraphEditor::OnResourceWindowVisibility(bool visible)
{
	if (visible && m_Focused) MarkActiveCanvas();
}

bool AIGraphEditor::CanRunCanvasCommand(GraphCommon::EGraphCanvasCommand command) const
{
	return command == GraphCommon::EGraphCanvasCommand::ResetView && m_Open && m_Kind != EKind::None;
}

void AIGraphEditor::ResetCanvasView()
{
	if (!m_EditorContext) return;
	const GraphCommon::GraphCanvasScope scope(m_EditorContext);
	ed::NavigateToContent(0.5f);
}

void AIGraphEditor::DrawCustomToolbar()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Edit").c_str()))
	{
		DrawHistoryMenuItems("AIGraph");
		ImGui::EndMenu();
	}
}

void AIGraphEditor::DrawCustomQuickAccess()
{
	EditorUI::ToolbarLayout toolbar;
	DrawCopyResourcePath(toolbar);
	DrawSaveButton(toolbar);
	DrawHistoryButtons(toolbar, "AIGraph");
	EditorUI::IconButtonOptions resetViewOptions;
	resetViewOptions.ShortcutHint = ShortcutManager::Get().GetShortcutHint("Graph.ResetView");
	if (toolbar.Icon("AIGraph.ResetView", ICON_FA_CROSSHAIRS, "AIGraph.ResetView", resetViewOptions)) ResetCanvasView();
}

void AIGraphEditor::DrawCustomContent()
{
	if (m_Kind == EKind::None)
	{
		EditorUI::EmptyState("ResourceEditor.NoResource");
		return;
	}

	const DebugView debug = ReadDebugView();
	Editor::DrawSidebarLayout("AIGraphDetails", "##AIGraphSplitter", "AIGraphCanvas", m_DetailsWidth, ImGui::GetContentRegionAvail().y, 200.0f, 300.0f,
		[&] { DrawDetails(debug); }, [&] { DrawCanvas(debug); }, ImGuiWindowFlags_HorizontalScrollbar, false);

	// 드래그·입력이 끝난 프레임에 한 건으로 기록한다(다른 리소스 편집기와 같은 규칙).
	if (!IsHistoryGestureActive()) CommitDocumentEdit();
}

AIGraphEditor::DebugView AIGraphEditor::ReadDebugView() const
{
	DebugView view;
	view.playing = PIEManager::IsCreated() && (PIEManager::Get().IsPlaying() || PIEManager::Get().IsPaused());
	if (!view.playing) return view;

	const auto* controller = FindDebugController(view.entityName);
	if (!controller || !controller->runtime.started) return view;
	const auto& runtime = controller->runtime;
	if (m_Kind == EKind::StateMachine && runtime.machine)
	{
		const auto state = runtime.machine->GetStateName(runtime.machine->GetCurrentState());
		if (!state.empty()) view.activeNodes.emplace_back(state);
	}
	else if (m_Kind == EKind::BehaviorTree && runtime.tree)
	{
		for (auto node = runtime.tree->GetRunningTask(); node != Engine::AIInvalidBTNode; node = runtime.tree->GetParent(node))
		{
			view.activeNodes.emplace_back(runtime.tree->GetNodeName(node));
		}
	}
	return view;
}

// 선택한 엔티티(또는 그 부모)의 컨트롤러가 이 에셋을 쓰면 그것을, 아니면 씬에서 이 에셋을 쓰는 첫 컨트롤러를 관찰한다.
const Engine::AIControllerComponent* AIGraphEditor::FindDebugController(std::string& entityName) const
{
	auto* scene = Engine::SceneManager::Get().GetCurrentScene();
	if (!scene) return nullptr;

	auto& world = scene->GetRegistry();
	const std::wstring target = NormalizeAIGraphPathKey(m_TargetResourcePath);
	const auto usesAsset = [&](const Engine::AIControllerComponent& controller)
	{
		return !controller.decisionAssetPath.empty() && NormalizeAIGraphPathKey(ResolveAIDecisionPath(controller.decisionAssetPath)) == target;
	};
	const auto found = [&](entt::entity entity, const Engine::AIControllerComponent& controller) -> const Engine::AIControllerComponent*
	{
		const auto* name = world.try_get<Engine::NameComponent>(entity);
		entityName = name ? Engine::Unicode::WideToUtf8(name->name) : fmt::format("#{}", entt::to_integral(entity));
		return &controller;
	};

	const auto* selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (selected && selected->GetScene() == scene)
	{
		for (entt::entity entity = selected->GetEntityHandle(); entity != entt::null && world.valid(entity);)
		{
			if (const auto* controller = world.try_get<Engine::AIControllerComponent>(entity); controller && usesAsset(*controller))
				return found(entity, *controller);
			const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(entity);
			entity = hierarchy ? hierarchy->parent : entt::null;
		}
	}

	// shortcut: 매 프레임 컨트롤러마다 경로를 정규화한다. 컨트롤러가 많아 비용이 보이면 경로 키를 캐시한다.
	for (auto [entity, controller] : world.view<const Engine::AIControllerComponent>().each())
	{
		if (usesAsset(controller)) return found(entity, controller);
	}
	return nullptr;
}

size_t AIGraphEditor::GetNodeCount() const
{
	return m_Kind == EKind::StateMachine ? m_Machine.states.size() : m_Tree.nodes.size();
}

glm::vec2& AIGraphEditor::NodePosition(size_t node)
{
	return m_Kind == EKind::StateMachine ? m_Machine.states[node].editorPosition : m_Tree.nodes[node].editorPosition;
}

// 저장된 editorPosition이 하나도 없으면 자동 배치해 문서에 쓴다(FSM 격자, BT 왼쪽→오른쪽 트리).
// 캔버스가 정수 위치로 내리므로(ed::SetNodePosition) 정수로 계산해 열자마자 수정됨으로 보이지 않게 한다.
void AIGraphEditor::AutoLayoutIfMissing()
{
	for (size_t i = 0; i < GetNodeCount(); ++i)
	{
		if (NodePosition(i) != glm::vec2(0.0f)) return;
	}

	if (m_Kind == EKind::StateMachine)
	{
		for (size_t i = 0; i < m_Machine.states.size(); ++i)
		{
			m_Machine.states[i].editorPosition = glm::vec2(260.0f * static_cast<float>(i % 4), 180.0f * static_cast<float>(i / 4));
		}
		return;
	}

	const auto& nodes = m_Tree.nodes;
	std::vector<std::vector<size_t>> children(nodes.size());
	std::vector<float> depth(nodes.size(), 0.0f);
	for (size_t i = 1; i < nodes.size(); ++i)
	{
		if (const size_t parent = FindAITreeParent(m_Tree, i); parent != AIGraphNoIndex)
		{
			children[parent].push_back(i);
			depth[i] = depth[parent] + 1.0f;
		}
	}
	// 잎 노드를 위에서부터 차례로 놓고, 부모는 첫·마지막 자식의 가운데에 둔다.
	std::vector<float> y(nodes.size(), 0.0f);
	float nextLeafY = 0.0f;
	const std::function<void(size_t)> place = [&](size_t node)
	{
		if (children[node].empty())
		{
			y[node] = nextLeafY;
			nextLeafY += 130.0f;
			return;
		}
		for (const size_t child : children[node]) place(child);
		y[node] = std::floor((y[children[node].front()] + y[children[node].back()]) * 0.5f);
	};
	if (!nodes.empty()) place(0);
	for (size_t i = 0; i < nodes.size(); ++i)
	{
		m_Tree.nodes[i].editorPosition = glm::vec2(280.0f * depth[i], y[i]);
	}
}

// 문서의 위치를 캔버스에 적용한다. FSM Any 노드 위치는 저장하지 않으므로 상태들의 왼쪽 위에 둔다.
void AIGraphEditor::ApplyLayout()
{
	ImVec2 minPosition(0.0f, 0.0f);
	for (size_t i = 0; i < GetNodeCount(); ++i)
	{
		const glm::vec2& position = NodePosition(i);
		minPosition = i == 0 ? ImVec2(position.x, position.y) : ImVec2((std::min)(minPosition.x, position.x), (std::min)(minPosition.y, position.y));
		ed::SetNodePosition(AIGraphNodeId(i), ImVec2(position.x, position.y));
	}
	if (m_Kind == EKind::StateMachine && !m_AnyNodePlaced)
	{
		ed::SetNodePosition(AIGraphAnyNode, ImVec2(minPosition.x - 300.0f, minPosition.y));
		m_AnyNodePlaced = true;
	}
}

// 끌어 옮긴 노드 위치를 문서에 반영한다. 기록은 드래그가 끝난 프레임에 한 번 한다(CommitDocumentEdit).
void AIGraphEditor::SyncNodePositions()
{
	if (m_ReadOnly) return;
	for (size_t i = 0; i < GetNodeCount(); ++i)
	{
		const ImVec2 canvas = ed::GetNodePosition(AIGraphNodeId(i));
		glm::vec2& position = NodePosition(i);
		if (canvas.x == FLT_MAX || (std::floor(position.x) == canvas.x && std::floor(position.y) == canvas.y)) continue;
		position = glm::vec2(canvas.x, canvas.y);
		m_History.MarkEdited();
	}
}

void AIGraphEditor::DrawCanvas(const DebugView& debug)
{
	if (!m_EditorContext) m_EditorContext = NodeEditorUI::CreateDefaultEditor();
	const GraphCommon::GraphCanvasScope scope(m_EditorContext);
	ed::EnableShortcuts(false);

	ed::Begin("##AIGraphCanvas", ImVec2(0.0f, 0.0f));
	// 노드 크기는 그린 다음 프레임에 확정되므로 화면 맞춤은 배치 다음 프레임에 한다.
	const bool laidOut = m_NeedLayout;
	if (m_NeedLayout)
	{
		ApplyLayout();
		m_NeedLayout = false;
	}
	if (m_Kind == EKind::StateMachine)
		DrawStateMachineNodes(debug);
	else
		DrawBehaviorTreeNodes(debug);
	if (!laidOut) SyncNodePositions();
	if (m_NeedNavigate && !laidOut)
	{
		ed::NavigateToContent(0.0f);
		m_NeedNavigate = false;
	}
	// 연결 생성·삭제 요청(BeginCreate·BeginDelete)은 E2 3단계에서 처리한다.
	ed::End();
}

void AIGraphEditor::DrawStateMachineNodes(const DebugView& debug)
{
	const auto isActive = [&](const std::string& name) { return std::ranges::find(debug.activeNodes, name) != debug.activeNodes.end(); };
	DrawAIGraphNode(AIGraphAnyNode, LOCAL_CSTR("AIGraph.AnyState"), nullptr, { LOCAL("AIGraph.AnyStateHint") }, 0, AIGraphAnyOutputPin, AIGraphColors::HeaderAnyState, false);

	const std::string startBadge = LOCAL("AIGraph.InitialBadge");
	const auto& states = m_Machine.states;
	for (size_t i = 0; i < states.size(); ++i)
	{
		const bool initial = m_Machine.initialState.empty() ? i == 0 : states[i].name == m_Machine.initialState;
		DrawAIGraphNode(AIGraphNodeId(i), states[i].name.c_str(), initial ? startBadge.c_str() : nullptr, { FormatAITask(states[i].task) },
			AIGraphInputPin(i), AIGraphOutputPin(i), initial ? AIGraphColors::HeaderDefaultState : AIGraphColors::HeaderState, isActive(states[i].name));
	}

	for (size_t k = 0; k < m_Machine.transitions.size(); ++k)
	{
		const auto& transition = m_Machine.transitions[k];
		const bool fromAny = transition.from == Engine::AIStateMachineAsset::AnyStateName;
		const size_t from = fromAny ? AIGraphNoIndex : FindAIStateIndex(m_Machine, transition.from);
		const size_t to = FindAIStateIndex(m_Machine, transition.to);
		if (to == AIGraphNoIndex || (!fromAny && from == AIGraphNoIndex)) continue;
		NodeEditorUI::DrawLink(AIGraphLinkId(k), fromAny ? AIGraphAnyOutputPin : AIGraphOutputPin(from), AIGraphInputPin(to), fromAny ? AIGraphColors::WireAnyState : AIGraphColors::WireDefault, 2.0f);
	}
}

void AIGraphEditor::DrawBehaviorTreeNodes(const DebugView& debug)
{
	const auto& nodes = m_Tree.nodes;
	std::vector<bool> active(nodes.size(), false);
	for (size_t i = 0; i < nodes.size(); ++i)
	{
		active[i] = std::ranges::find(debug.activeNodes, nodes[i].name) != debug.activeNodes.end();
	}

	std::vector<size_t> siblingOrder(nodes.size(), 0);
	for (size_t i = 0; i < nodes.size(); ++i)
	{
		const auto& node = nodes[i];
		const size_t parent = FindAITreeParent(m_Tree, i);
		std::vector<std::string> lines{ LOCAL(AIBTNodeTypeKey(node.type)) };
		if (node.type == Engine::EAIBTNodeType::Decorator) lines.push_back(FormatAICondition(node.condition, node.invert));
		if (node.type == Engine::EAIBTNodeType::Task) lines.push_back(FormatAITask(node.task));

		// 같은 부모 아래 자식 순서(우선순위)를 배지로 보인다.
		std::string badge;
		if (parent != AIGraphNoIndex) badge = fmt::format("#{}", ++siblingOrder[parent]);
		const bool hasChildren = node.type != Engine::EAIBTNodeType::Task;
		DrawAIGraphNode(AIGraphNodeId(i), node.name.c_str(), badge.empty() ? nullptr : badge.c_str(), lines, i == 0 ? 0 : AIGraphInputPin(i), hasChildren ? AIGraphOutputPin(i) : 0, AIBTNodeTypeColor(node.type), active[i]);
	}

	for (size_t i = 1; i < nodes.size(); ++i)
	{
		const size_t parent = FindAITreeParent(m_Tree, i);
		if (parent == AIGraphNoIndex) continue;
		NodeEditorUI::DrawLink(AIGraphLinkId(i), AIGraphOutputPin(parent), AIGraphInputPin(i), active[i] ? AIGraphActiveColor : AIGraphColors::WireExec, active[i] ? 3.0f : 2.0f, active[i]);
	}
}

void AIGraphEditor::DrawDetails(const DebugView& debug)
{
	ImGui::TextDisabled("%s", LOCAL_CSTR("AIGraph.DebugTarget"));
	if (!debug.playing)
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("AIGraph.DebugNotPlaying"));
	else if (debug.entityName.empty())
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("AIGraph.DebugNoController"));
	else
		EditorUI::TextEllipsis(debug.entityName.c_str());

	if (!m_InstantiateError.empty())
	{
		ImGui::Spacing();
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.7f, 0.3f, 1.0f));
		ImGui::TextWrapped("%s", LOCAL_FMT("AIGraph.InvalidAsset", m_InstantiateError).c_str());
		ImGui::PopStyleColor();
	}
	ImGui::Separator();
	if (!m_EditorContext) return;

	std::vector<ed::NodeId> selectedNodes;
	std::vector<ed::LinkId> selectedLinks;
	{
		const GraphCommon::GraphCanvasScope scope(m_EditorContext);
		selectedNodes = GraphCommon::GetSelectedNodeIds();
		selectedLinks = GraphCommon::GetSelectedLinkIds();
	}
	// BT 링크는 자식 노드를 가리키므로 자식 노드의 세부 정보로 보인다.
	size_t index = AIGraphNoIndex;
	bool isLink = false;
	if (selectedNodes.size() == 1 && selectedLinks.empty())
	{
		if (selectedNodes[0] == ed::NodeId(AIGraphAnyNode))
		{
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("AIGraph.AnyStateHint"));
			return;
		}
		index = static_cast<size_t>(selectedNodes[0].Get()) - 100;
	}
	else if (selectedLinks.size() == 1 && selectedNodes.empty())
	{
		index = static_cast<size_t>(selectedLinks[0].Get()) - 100;
		isLink = true;
	}

	const bool validIndex = m_Kind == EKind::StateMachine
		? index < (isLink ? m_Machine.transitions.size() : m_Machine.states.size())
		: index < m_Tree.nodes.size();
	if (!validIndex)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("AIGraph.SelectHint"));
		return;
	}
	if (!EditorUI::BeginPropertyTable("AIGraphDetailsTable", EditorUI::InspectorPropertyTableStyle())) return;

	if (m_Kind == EKind::StateMachine && !isLink)
	{
		AIGraphDetailRow("AIGraph.Name", m_Machine.states[index].name);
		AIGraphDetailRow("AIGraph.Task", FormatAITask(m_Machine.states[index].task));
	}
	else if (m_Kind == EKind::StateMachine)
	{
		const auto& transition = m_Machine.transitions[index];
		AIGraphDetailRow("AIGraph.From", transition.from == Engine::AIStateMachineAsset::AnyStateName ? LOCAL("AIGraph.AnyState") : transition.from);
		AIGraphDetailRow("AIGraph.To", transition.to);
		AIGraphDetailRow("AIGraph.Priority", std::to_string(transition.priority));
		AIGraphDetailRow("AIGraph.RequiredResult", LOCAL(AITransitionResultKey(transition.requiredResult)));
		EditorUI::PropertyRow("AIGraph.Conditions");
		if (transition.conditions.empty()) EditorUI::TextEllipsisDisabled(LOCAL_CSTR("AIGraph.NoConditions"));
		for (const auto& condition : transition.conditions) EditorUI::TextEllipsis(FormatAICondition(condition).c_str());
	}
	else
	{
		const auto& node = m_Tree.nodes[index];
		AIGraphDetailRow("AIGraph.Name", node.name);
		AIGraphDetailRow("AIGraph.Type", LOCAL(AIBTNodeTypeKey(node.type)));
		if (node.type == Engine::EAIBTNodeType::Decorator) AIGraphDetailRow("AIGraph.Condition", FormatAICondition(node.condition, node.invert));
		if (node.type == Engine::EAIBTNodeType::Task) AIGraphDetailRow("AIGraph.Task", FormatAITask(node.task));
	}
	EditorUI::EndPropertyTable();
}
