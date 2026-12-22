#include "AIGraphEditor.h"
#include "EditorPanelRegistry.h"
#include "LocalizationCatalogRegistry.h"
#include "AIControllerComponent.h"
#include "EditorUI.h"
#include "EditorSettings.h"
#include "Entity.h"
#include "Functions.h"
#include "GraphAITask.h"
#include "GraphCanvas.h"
#include "GraphEditorCommon.h"
#include "GraphLayout.h"
#include "HierarchyComponent.h"
#include "IconsFontAwesome7.h"
#include "ImGuiSplitter.h"
#include "InputManager.h"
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
#include <imgui_stdlib.h>
#include <algorithm>
#include <cmath>
#include <functional>

namespace ed = ax::NodeEditor;

namespace
{
	const Engine::ScopedLocalizationCatalogRegistrar s_AIGraphLocalizationRegistrar(
		"com.bam.ai",
		L"Plugins://BamAI/Editor/Resources/Data/Localization/Editor.AIGraph.csv",
		10);

	const Engine::ScopedLocalizationCatalogRegistrar s_AIControllerLocalizationRegistrar(
		"com.bam.ai",
		L"Plugins://BamAI/Editor/Resources/Data/Localization/Editor.AIController.csv",
		10);

	const Editor::ScopedEditorPanelRegistrar s_AIGraphEditorRegistrar({
		L"AI Graph Editor",
		Editor::EPanelMenuCategory::Assets,
		0,
		false,
		[]() -> IImGui* { return new AIGraphEditor(); },
		"com.bam.ai"
	});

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
		if (inputPin) pins.emplace_back(inputPin, ed::PinKind::Input, pinY, Editor::GraphCommon::GetStandardPinColor(Editor::GraphCommon::EStandardPinKind::Input));
		if (outputPin) pins.emplace_back(outputPin, ed::PinKind::Output, pinY, Editor::GraphCommon::GetStandardPinColor(Editor::GraphCommon::EStandardPinKind::Output));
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

	// 문자열 선택 목록. noneKey가 있으면 빈 값을 고르는 항목을 맨 앞에 둔다. 목록에 없는 현재 값도 그대로 보인다.
	bool AIGraphStringCombo(const char* id, std::string& value, const std::vector<std::string>& options, const char* noneKey)
	{
		const std::string preview = value.empty() && noneKey ? LOCAL(noneKey) : value;
		bool changed = false;
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::BeginCombo(id, preview.c_str()))
		{
			if (noneKey && ImGui::Selectable(LOCAL_CSTR(noneKey), value.empty()))
			{
				value.clear();
				changed = true;
			}
			for (const std::string& option : options)
			{
				if (ImGui::Selectable(option.c_str(), option == value))
				{
					value = option;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
		return changed;
	}

	// 내장 Task는 쓰는 매개변수만, 게임 모듈 Task는 모든 매개변수를 보인다(AITaskDesc 주석의 대응표).
	bool DrawAITaskFields(Engine::AITaskDesc& task, const std::vector<std::string>& keys, bool allowNone)
	{
		bool changed = false;
		EditorUI::PropertyRow("AIGraph.TaskType");
		changed |= AIGraphStringCombo("##TaskType", task.type, Engine::AIDecisionTypeRegistry::GetTaskTypes(), allowNone ? "AIGraph.NoTask" : nullptr);
		// GraphEvent는 key를 Blackboard 키가 아닌 그래프 사용자 이벤트 이름으로 쓴다.
		if (task.type == Engine::GraphAITask::TypeId)
		{
			EditorUI::PropertyRow("AIGraph.GraphEventName");
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::InputText("##GraphEventName", &task.key);
			changed |= ImGui::IsItemDeactivatedAfterEdit();
			EditorUI::PropertyRow("AIGraph.GraphEventEvents");
			EditorUI::TextEllipsisDisabled(fmt::format("{0}.Enter / {0}.Tick / {0}.Abort", task.key.empty() ? "?" : task.key).c_str());
			return changed;
		}
		const bool custom = !task.type.empty() && task.type != "MoveTo" && task.type != "Wait" && task.type != "Patrol";
		if (task.type == "MoveTo" || custom)
		{
			EditorUI::PropertyRow("AIGraph.Key");
			changed |= AIGraphStringCombo("##TaskKey", task.key, keys, nullptr);
			EditorUI::PropertyRow("AIGraph.RepathDistance");
			ImGui::SetNextItemWidth(-FLT_MIN);
			changed |= ImGui::DragFloat("##RepathDistance", &task.repathDistance, 0.05f, 0.0f, 100.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		}
		if (task.type == "Wait" || custom)
		{
			EditorUI::PropertyRow("AIGraph.Duration");
			ImGui::SetNextItemWidth(-FLT_MIN);
			changed |= ImGui::DragFloat("##Duration", &task.duration, 0.05f, 0.0f, 3600.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
		}
		if (task.type == "Patrol" || custom)
		{
			EditorUI::PropertyRow("AIGraph.Waypoints");
			const float removeWidth = EditorUI::GetIconButtonSize(ICON_FA_TRASH, true).x + ImGui::GetStyle().ItemSpacing.x;
			for (size_t i = 0; i < task.waypoints.size(); ++i)
			{
				ImGui::PushID(static_cast<int>(i));
				ImGui::SetNextItemWidth(EditorUI::GetLeadingItemWidth(removeWidth));
				changed |= ImGui::DragFloat3("##Waypoint", &task.waypoints[i].position.x, 0.1f);
				ImGui::SameLine();
				const bool remove = EditorUI::SmallIconButton("RemoveWaypoint", ICON_FA_TRASH, "AIGraph.RemoveWaypoint");
				ImGui::PopID();
				if (remove)
				{
					task.waypoints.erase(task.waypoints.begin() + static_cast<std::ptrdiff_t>(i));
					changed = true;
					break;
				}
			}
			if (EditorUI::SmallIconButton("AddWaypoint", ICON_FA_PLUS, "AIGraph.AddWaypoint"))
			{
				// 새 점은 마지막 점에서 시작해 옮기기 쉽게 한다.
				Engine::AIWaypointDesc waypoint;
				if (!task.waypoints.empty()) waypoint = task.waypoints.back();
				task.waypoints.push_back(waypoint);
				changed = true;
			}
		}
		return changed;
	}

	bool DrawAIConditionFields(Engine::AIConditionDesc& condition, const std::vector<std::string>& keys)
	{
		bool changed = false;
		EditorUI::PropertyRow("AIGraph.ConditionType");
		changed |= AIGraphStringCombo("##ConditionType", condition.type, Engine::AIDecisionTypeRegistry::GetConditionTypes(), nullptr);
		EditorUI::PropertyRow("AIGraph.Key");
		changed |= AIGraphStringCombo("##ConditionKey", condition.key, keys, nullptr);
		const bool distance = condition.type == "DistanceToKey";
		const bool custom = !distance && condition.type != "HasEntity" && condition.type != "BoolKey";
		if (!distance || custom)
		{
			EditorUI::PropertyRow("AIGraph.Expected");
			changed |= ImGui::Checkbox("##Expected", &condition.expected);
		}
		if (distance || custom)
		{
			static constexpr const char* compareKeys[] = { "AIGraph.CompareLess", "AIGraph.CompareGreater" };
			const size_t current = condition.compare == Engine::EAIDistanceCompare::Less ? 0 : 1;
			EditorUI::PropertyRow("AIGraph.Compare");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::BeginCombo("##Compare", LOCAL_CSTR(compareKeys[current])))
			{
				for (size_t i = 0; i < std::size(compareKeys); ++i)
				{
					if (ImGui::Selectable(LOCAL_LABEL(compareKeys[i]).c_str(), i == current))
					{
						condition.compare = i == 0 ? Engine::EAIDistanceCompare::Less : Engine::EAIDistanceCompare::Greater;
						changed = true;
					}
				}
				ImGui::EndCombo();
			}
			EditorUI::PropertyRow("AIGraph.Distance");
			ImGui::SetNextItemWidth(-FLT_MIN);
			changed |= ImGui::DragFloat("##Distance", &condition.distance, 0.05f, 0.0f, 1000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		}
		return changed;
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
	// 노드 ID는 목록 위치라 구조가 되돌려지면 달라진다. 선택한 노드를 이름으로 기억했다가 다시 고른다.
	std::string selected;
	if (m_EditorContext)
	{
		const GraphCommon::GraphCanvasScope scope(m_EditorContext);
		const auto nodes = GraphCommon::GetSelectedNodeIds();
		const size_t index = nodes.size() == 1 ? static_cast<size_t>(nodes[0].Get()) - 100 : AIGraphNoIndex;
		if (index < GetNodeCount()) selected = m_Kind == EKind::StateMachine ? m_Machine.states[index].name : m_Tree.nodes[index].name;
	}
	m_PendingSelectName = selected;
	m_SelectionDirty = true;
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

// 실행할 수 없는 에셋도 저장한다(연결 중인 작업을 잃지 않도록). 대신 원인을 경고 알림으로 보인다(E2 4단계 결정 A).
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
	if (!m_InstantiateError.empty())
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.AIGraphTitle"), LOCAL_FMT("AIGraph.SavedInvalid", m_InstantiateError), ELogLevel::Warn);
	ReloadPlayingControllers();
}

// PIE 중 저장하면 이 에셋을 쓰는 컨트롤러가 다음 Tick에 다시 읽는다(SyncDecisionAsset이 경로 변경으로 본다).
// 다시 읽으면 시작 상태·빈 Blackboard에서 다시 시작하고, 실행할 수 없는 에셋이면 그 AI는 멈춘다(E2 4단계 결정 A).
void AIGraphEditor::ReloadPlayingControllers()
{
	if (!PIEManager::IsCreated() || !(PIEManager::Get().IsPlaying() || PIEManager::Get().IsPaused())) return;
	auto* scene = Engine::SceneManager::Get().GetCurrentScene();
	if (!scene) return;
	const std::wstring target = NormalizeAIGraphPathKey(m_TargetResourcePath);
	for (auto [entity, controller] : scene->GetRegistry().view<Engine::AIControllerComponent>().each())
	{
		if (!controller.decisionAssetPath.empty() && NormalizeAIGraphPathKey(ResolveAIDecisionPath(controller.decisionAssetPath)) == target)
			controller.runtime.loadedAssetPath.clear();
	}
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
	if (!m_Open || m_Kind == EKind::None) return false;
	switch (command)
	{
	case GraphCommon::EGraphCanvasCommand::ResetView:
	case GraphCommon::EGraphCanvasCommand::FindNode: return true;
	case GraphCommon::EGraphCanvasCommand::Align:
	case GraphCommon::EGraphCanvasCommand::Delete: return !m_ReadOnly;
	default: return false;
	}
}

// 캔버스 위치만 옮긴다. 문서 위치는 다음 프레임 SyncNodePositions가 반영해 한 건으로 기록된다.
void AIGraphEditor::AlignNodes(char direction)
{
	if (!CanRunCanvasCommand(GraphCommon::EGraphCanvasCommand::Align) || !m_EditorContext) return;
	const GraphCommon::GraphCanvasScope scope(m_EditorContext);
	std::vector<ed::NodeId> nodes;
	std::vector<GraphCommon::GraphNodeRect> rects;
	for (const ed::NodeId node : GraphCommon::GetSelectedNodeIds())
	{
		GraphCommon::GraphNodeRect rect;
		if (!GraphCommon::TryGetNodeRect(node, rect)) continue;
		nodes.push_back(node);
		rects.push_back(rect);
	}
	const auto positions = GraphCommon::AlignNodeRects(direction, rects);
	for (size_t i = 0; i < nodes.size(); ++i)
	{
		if (positions[i] != rects[i].position) ed::SetNodePosition(nodes[i], ImVec2(positions[i].x, positions[i].y));
	}
}

// 선택한 상태·전환 또는 BT 노드·연결을 지운다. 지운 상태를 잇는 전환도 지우고, 지운 BT 노드의 자식은 부모 없는 노드로 남긴다.
void AIGraphEditor::DeleteSelectedElements()
{
	if (!CanRunCanvasCommand(GraphCommon::EGraphCanvasCommand::Delete) || !m_EditorContext) return;
	std::vector<ed::NodeId> nodes;
	std::vector<ed::LinkId> links;
	{
		const GraphCommon::GraphCanvasScope scope(m_EditorContext);
		nodes = GraphCommon::GetSelectedNodeIds();
		links = GraphCommon::GetSelectedLinkIds();
	}

	std::vector<std::string> removedNames;
	for (const ed::NodeId node : nodes)
	{
		const size_t index = static_cast<size_t>(node.Get()) - 100;
		if (node != ed::NodeId(AIGraphAnyNode) && index < GetNodeCount())
			removedNames.push_back(m_Kind == EKind::StateMachine ? m_Machine.states[index].name : m_Tree.nodes[index].name);
	}
	const auto removed = [&](const std::string& name) { return std::ranges::find(removedNames, name) != removedNames.end(); };

	bool changed = !removedNames.empty();
	if (m_Kind == EKind::StateMachine)
	{
		std::vector<bool> removeTransition(m_Machine.transitions.size(), false);
		for (const ed::LinkId link : links)
		{
			if (const size_t index = static_cast<size_t>(link.Get()) - 100; index < removeTransition.size()) removeTransition[index] = true;
		}
		std::vector<Engine::AITransitionDesc> kept;
		for (size_t i = 0; i < m_Machine.transitions.size(); ++i)
		{
			const auto& transition = m_Machine.transitions[i];
			if (removeTransition[i] || removed(transition.from) || removed(transition.to)) changed = true;
			else kept.push_back(transition);
		}
		m_Machine.transitions = std::move(kept);
		std::erase_if(m_Machine.states, [&](const Engine::AIStateDesc& state) { return removed(state.name); });
		if (removed(m_Machine.initialState)) m_Machine.initialState.clear();
	}
	else
	{
		// BT 링크 ID는 자식 노드 위치다. 링크를 지우면 자식을 부모에서 떼어 낸다.
		std::vector<std::string> detached;
		for (const ed::LinkId link : links)
		{
			if (const size_t index = static_cast<size_t>(link.Get()) - 100; index < m_Tree.nodes.size()) detached.push_back(m_Tree.nodes[index].name);
		}
		for (auto& node : m_Tree.nodes)
		{
			if ((removed(node.parent) || std::ranges::find(detached, node.name) != detached.end()) && !node.parent.empty())
			{
				node.parent.clear();
				changed = true;
			}
		}
		std::erase_if(m_Tree.nodes, [&](const Engine::AIBTNodeDesc& node) { return removed(node.name); });
		NormalizeTreeOrder();
	}
	if (changed) OnStructureChanged();
}

// 구조가 바뀌면 노드 ID(목록 위치)가 달라지므로 문서 위치를 다시 적용하고 선택을 이름으로 다시 고른다.
void AIGraphEditor::OnStructureChanged(const std::string& selectName)
{
	m_PendingSelectName = selectName;
	m_SelectionDirty = true;
	m_NeedLayout = true;
	m_History.MarkEdited();
}

std::string AIGraphEditor::MakeUniqueName(const std::string& base) const
{
	const auto taken = [&](const std::string& name)
	{
		return m_Kind == EKind::StateMachine ? FindAIStateIndex(m_Machine, name) != AIGraphNoIndex : FindTreeNode(name) != AIGraphNoIndex;
	};
	std::string name = base;
	for (int suffix = 1; taken(name); ++suffix) name = fmt::format("{}{}", base, suffix);
	return name;
}

size_t AIGraphEditor::FindTreeNode(const std::string& name) const
{
	const auto found = std::ranges::find(m_Tree.nodes, name, &Engine::AIBTNodeDesc::name);
	return found != m_Tree.nodes.end() ? static_cast<size_t>(found - m_Tree.nodes.begin()) : AIGraphNoIndex;
}

// 새 상태·노드는 바로 실행 가능한 기본값으로 만든다. 트리가 비어 있지 않으면 새 BT 노드는 부모 없이 추가되어 연결 전까지 검증 경고가 보인다.
std::string AIGraphEditor::AddNode(const ImVec2& position, Engine::EAIBTNodeType type, bool commitChange)
{
	const glm::vec2 placed(std::floor(position.x), std::floor(position.y));
	std::string name;
	if (m_Kind == EKind::StateMachine)
	{
		Engine::AIStateDesc state;
		state.name = name = MakeUniqueName("State");
		state.editorPosition = placed;
		m_Machine.states.push_back(state);
	}
	else
	{
		static constexpr const char* baseNames[] = { "Selector", "Sequence", "Decorator", "Task" };
		Engine::AIBTNodeDesc node;
		node.name = name = MakeUniqueName(baseNames[static_cast<size_t>(type)]);
		node.type = type;
		node.editorPosition = placed;
		node.condition.type = "HasEntity";
		node.condition.key = Engine::AIBlackboardKeys::TargetEntity;
		node.task.type = "Wait";
		node.task.duration = 1.0f;
		m_Tree.nodes.push_back(node);
	}
	if (commitChange)
		OnStructureChanged(name);
	return name;
}

// 부모를 자식보다 앞에 두는 전위 순회 순서로 다시 놓는다. 같은 부모의 자식은 지금 목록 순서(우선순위)를 지킨다.
// 부모가 없거나 찾을 수 없는 노드는 뿌리로 보며, 목록의 첫 뿌리가 실제 루트다.
void AIGraphEditor::NormalizeTreeOrder()
{
	const auto& nodes = m_Tree.nodes;
	std::vector<Engine::AIBTNodeDesc> ordered;
	ordered.reserve(nodes.size());
	std::vector<bool> placed(nodes.size(), false);
	const std::function<void(size_t)> visit = [&](size_t index)
	{
		placed[index] = true;
		ordered.push_back(nodes[index]);
		for (size_t child = 0; child < nodes.size(); ++child)
		{
			if (!placed[child] && !nodes[child].parent.empty() && nodes[child].parent == nodes[index].name) visit(child);
		}
	};
	for (size_t i = 0; i < nodes.size(); ++i)
	{
		if (!placed[i] && FindTreeNode(nodes[i].parent) == AIGraphNoIndex) visit(i);
	}
	// 손으로 고친 파일의 순환 참조처럼 뿌리에서 닿지 않는 노드도 잃지 않는다.
	for (size_t i = 0; i < nodes.size(); ++i)
	{
		if (!placed[i]) visit(i);
	}
	m_Tree.nodes = std::move(ordered);
}

// 같은 부모의 앞(-1)·뒤(+1) 형제와 자리를 바꾼다. 형제 순서가 실행 우선순위다.
bool AIGraphEditor::MoveTreeSibling(size_t index, int direction)
{
	auto& nodes = m_Tree.nodes;
	const std::string& parent = nodes[index].parent;
	for (size_t i = index; direction < 0 ? i-- > 0 : ++i < nodes.size();)
	{
		if (nodes[i].parent != parent) continue;
		std::swap(nodes[index], nodes[i]);
		const std::string name = nodes[i].name;
		NormalizeTreeOrder();
		OnStructureChanged(name);
		return true;
	}
	return false;
}

// 연결 규칙: FSM은 같은 방향 전환을 두 번 만들지 않는다(겹친 링크는 고를 수 없다).
// BT는 자기 자신·자손을 부모로 둘 수 없고, Decorator는 자식이 하나다. 이미 부모가 있으면 새 부모로 옮긴다.
const char* AIGraphEditor::GetConnectRejectKey(uintptr_t outputPin, uintptr_t inputPin) const
{
	const size_t to = static_cast<size_t>(inputPin - 1000) / 2;
	if (to >= GetNodeCount()) return "AIGraph.ConnectInvalid";
	if (m_Kind == EKind::StateMachine)
	{
		const std::string from = outputPin == AIGraphAnyOutputPin ? Engine::AIStateMachineAsset::AnyStateName : m_Machine.states[(outputPin - 1001) / 2].name;
		const bool exists = std::ranges::any_of(m_Machine.transitions, [&](const Engine::AITransitionDesc& transition)
		{
			return transition.from == from && transition.to == m_Machine.states[to].name;
		});
		return exists ? "AIGraph.ConnectDuplicate" : nullptr;
	}

	const auto& nodes = m_Tree.nodes;
	const size_t parent = static_cast<size_t>(outputPin - 1001) / 2;
	if (nodes[to].parent == nodes[parent].name) return "AIGraph.ConnectDuplicate";
	for (size_t ancestor = parent, steps = 0; ancestor != AIGraphNoIndex && steps <= nodes.size(); ancestor = FindTreeNode(nodes[ancestor].parent), ++steps)
	{
		if (ancestor == to) return "AIGraph.ConnectCycle";
	}
	if (nodes[parent].type == Engine::EAIBTNodeType::Decorator && std::ranges::any_of(nodes, [&](const auto& node) { return node.parent == nodes[parent].name; }))
		return "AIGraph.ConnectDecoratorChild";
	return nullptr;
}

void AIGraphEditor::Connect(uintptr_t outputPin, uintptr_t inputPin)
{
	const size_t to = static_cast<size_t>(inputPin - 1000) / 2;
	if (m_Kind == EKind::StateMachine)
	{
		Engine::AITransitionDesc transition;
		transition.from = outputPin == AIGraphAnyOutputPin ? Engine::AIStateMachineAsset::AnyStateName : m_Machine.states[(outputPin - 1001) / 2].name;
		transition.to = m_Machine.states[to].name;
		m_Machine.transitions.push_back(transition);
		OnStructureChanged();
		return;
	}

	// 새 자식은 부모의 마지막(가장 낮은 우선순위) 자식이 되도록 목록 끝으로 옮긴 뒤 순서를 정리한다.
	auto& nodes = m_Tree.nodes;
	nodes[to].parent = nodes[(outputPin - 1001) / 2].name;
	const std::string name = nodes[to].name;
	std::rotate(nodes.begin() + static_cast<std::ptrdiff_t>(to), nodes.begin() + static_cast<std::ptrdiff_t>(to) + 1, nodes.end());
	NormalizeTreeOrder();
	OnStructureChanged(name);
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
	if (GraphCommon::DrawResetViewToolbarIcon(toolbar, "AIGraph.ResetView"))
		ResetCanvasView();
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

void AIGraphEditor::CaptureState(EditorWorkspace& workspace) const
{
	IImGui::CaptureState(workspace);
	workspace.SetSplitter("AIGraph.DetailsWidth", m_DetailsWidth);
}

void AIGraphEditor::RestoreState(const EditorWorkspace& workspace)
{
	IImGui::RestoreState(workspace);
	m_DetailsWidth = workspace.GetSplitter("AIGraph.DetailsWidth", 280.0f);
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

	const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (selected && selected.GetScene() == scene)
	{
		for (entt::entity entity = selected.GetEntityHandle(); entity != entt::null && world.valid(entity);)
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
	if (m_SelectionDirty)
	{
		ed::ClearSelection();
		const size_t index = m_Kind == EKind::StateMachine ? FindAIStateIndex(m_Machine, m_PendingSelectName) : FindTreeNode(m_PendingSelectName);
		if (!m_PendingSelectName.empty() && index != AIGraphNoIndex) ed::SelectNode(AIGraphNodeId(index));
		m_PendingSelectName.clear();
		m_SelectionDirty = false;
	}
	HandleNewLinks();
	DrawCanvasContextMenu();
	ed::End();
}

// 출력 핀(FSM 출발 상태·Any, BT 부모)에서 입력 핀(도착 상태, BT 자식)으로 끌어 연결한다. 거부 사유는 툴팁으로 보인다.
void AIGraphEditor::HandleNewLinks()
{
	if (m_ReadOnly || !ed::BeginCreate()) return;
	ed::PinId first;
	ed::PinId second;
	if (ed::QueryNewLink(&first, &second) && first && second)
	{
		const auto isOutput = [](uintptr_t pin) { return pin == AIGraphAnyOutputPin || (pin >= 1001 && pin % 2 == 1); };
		const bool firstIsOutput = isOutput(first.Get());
		const uintptr_t output = firstIsOutput ? first.Get() : second.Get();
		const uintptr_t input = firstIsOutput ? second.Get() : first.Get();
		const char* rejectKey = !isOutput(output) || isOutput(input) ? "AIGraph.ConnectInvalid" : GetConnectRejectKey(output, input);
		if (rejectKey)
		{
			ed::RejectNewItem(ImVec4(1.0f, 0.2f, 0.2f, 1.0f), 2.0f);
			ed::Suspend();
			ImGui::SetTooltip("%s", LOCAL_CSTR(rejectKey));
			ed::Resume();
		}
		else if (ed::AcceptNewItem(ImVec4(0.3f, 0.85f, 0.4f, 1.0f), 2.5f))
		{
			Connect(output, input);
		}
	}
	ed::PinId droppedPin;
	if (ed::QueryNewNode(&droppedPin) && droppedPin && ed::AcceptNewItem(ImVec4(0.3f, 0.85f, 0.4f, 1.0f), 2.5f))
	{
		m_PendingDropPin = droppedPin.Get();
		const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
		m_ContextMenuPosition = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
		m_OpenCanvasMenuFromDrop = true;
	}
	ed::EndCreate();
}

void AIGraphEditor::DrawCanvasContextMenu()
{
	// 메뉴를 연 곳에 새 노드를 놓도록 캔버스 좌표를 먼저 구한다(Suspend 중에는 화면 좌표계다).
	const auto mouse = Engine::InputManager::Get().GetScreenMousePosition();
	const ImVec2 mouseCanvas = ed::ScreenToCanvas(ImVec2(mouse.x, mouse.y));
	ed::Suspend();
	ed::NodeId contextNode;
	ed::LinkId contextLink;
	if (ed::ShowNodeContextMenu(&contextNode))
	{
		GraphCommon::PreserveOrSelectNode(contextNode);
		ImGui::OpenPopup("##AIGraphNodeMenu");
	}
	else if (ed::ShowLinkContextMenu(&contextLink))
	{
		GraphCommon::PreserveOrSelectLink(contextLink);
		ImGui::OpenPopup("##AIGraphLinkMenu");
	}
	else if (ed::ShowBackgroundContextMenu())
	{
		m_PendingDropPin = 0;
		m_NodeSearch[0] = '\0';
		m_ContextMenuPosition = mouseCanvas;
		ImGui::OpenPopup("##AIGraphCanvasMenu");
	}
	if (m_OpenCanvasMenuFromDrop)
	{
		m_OpenCanvasMenuFromDrop = false;
		m_NodeSearch[0] = '\0';
		ImGui::OpenPopup("##AIGraphCanvasMenu");
	}

	const std::string deleteLabel = ICON_FA_TRASH " " + LOCAL_LABEL("EditorCommon.Delete");
	if (ImGui::BeginPopup("##AIGraphNodeMenu"))
	{
		const size_t selectedCount = GraphCommon::GetSelectedNodeIds().size();
		if (selectedCount >= 2 && !m_ReadOnly)
		{
			if (const char direction = GraphCommon::DrawAlignmentMenu(selectedCount)) AlignNodes(direction);
			ImGui::Separator();
		}
		ACTION_MENU_ITEM(deleteLabel.c_str(), "Graph.Delete");
		ImGui::EndPopup();
	}
	if (ImGui::BeginPopup("##AIGraphLinkMenu"))
	{
		if (GraphCommon::DrawLinkContextMenu(!m_ReadOnly, false) == GraphCommon::ELinkContextAction::Delete)
		{
			DeleteSelectedElements();
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
	if (ImGui::BeginPopup("##AIGraphCanvasMenu"))
	{
		const auto createAndMaybeConnect = [&](Engine::EAIBTNodeType type)
		{
			if (m_PendingDropPin == 0)
			{
				AddNode(m_ContextMenuPosition, type);
				return;
			}
			const std::string createdName = AddNode(m_ContextMenuPosition, type, false);
			const size_t newIndex = m_Kind == EKind::StateMachine ?
				FindAIStateIndex(m_Machine, createdName) : FindTreeNode(createdName);
			if (newIndex != AIGraphNoIndex)
			{
				const auto isOutput = [](uintptr_t pin) { return pin == AIGraphAnyOutputPin || (pin >= 1001 && pin % 2 == 1); };
				const uintptr_t outPin = isOutput(m_PendingDropPin) ? m_PendingDropPin : AIGraphOutputPin(newIndex);
				const uintptr_t inPin = isOutput(m_PendingDropPin) ? AIGraphInputPin(newIndex) : m_PendingDropPin;
				if (!GetConnectRejectKey(outPin, inPin))
					Connect(outPin, inPin);
				else
					OnStructureChanged(createdName);
			}
			else
			{
				OnStructureChanged(createdName);
			}
			m_PendingDropPin = 0;
		};

		ImGui::BeginDisabled(m_ReadOnly);
		if (m_Kind == EKind::StateMachine)
		{
			if (ImGui::MenuItem((ICON_FA_PLUS " " + LOCAL_LABEL("AIGraph.AddState")).c_str()))
				createAndMaybeConnect(Engine::EAIBTNodeType::Task);
		}
		else
		{
			EditorUI::SearchBarOptions searchOptions;
			searchOptions.Width = ImGui::GetFontSize() * 16.0f;
			searchOptions.FocusOnDraw = ImGui::IsWindowAppearing();
			EditorUI::DrawSearchBar("AINodeSearch", m_NodeSearch, IM_ARRAYSIZE(m_NodeSearch),
				"GraphPanel.SearchNodes", searchOptions);
			const std::string filter = Engine::ToLowerStr(m_NodeSearch);
			const bool dropIsInput = m_PendingDropPin != 0 &&
				!(m_PendingDropPin == AIGraphAnyOutputPin || (m_PendingDropPin >= 1001 && m_PendingDropPin % 2 == 1));
			static constexpr Engine::EAIBTNodeType types[] = {
				Engine::EAIBTNodeType::Selector, Engine::EAIBTNodeType::Sequence,
				Engine::EAIBTNodeType::Decorator, Engine::EAIBTNodeType::Task
			};
			for (const auto type : types)
			{
				if (dropIsInput && type == Engine::EAIBTNodeType::Task)
					continue;
				const std::string typeLabel = LOCAL(AIBTNodeTypeKey(type));
				const std::string menuLabel = ICON_FA_PLUS " " + LOCAL_FMT("AIGraph.AddNode", typeLabel);
				if (!filter.empty() && Engine::ToLowerStr(menuLabel).find(filter) == std::string::npos &&
					Engine::ToLowerStr(typeLabel).find(filter) == std::string::npos)
					continue;
				if (ImGui::MenuItem(menuLabel.c_str()))
					createAndMaybeConnect(type);
			}
		}
		ImGui::EndDisabled();
		ImGui::Separator();
		ACTION_MENU_ITEM((ICON_FA_CROSSHAIRS " " + LOCAL_LABEL("AIGraph.ResetView")).c_str(), "Graph.ResetView");
		ImGui::EndPopup();
	}
	if (m_OpenFindNodePopup || ImGui::IsPopupOpen("##AIGraphFindNode"))
	{
		std::vector<GraphCommon::FindNodeEntry> entries;
		if (m_Kind == EKind::StateMachine)
		{
			entries.reserve(m_Machine.states.size() + 1);
			entries.push_back({ ed::NodeId(AIGraphAnyNode), LOCAL("AIGraph.AnyState"), {} });
			for (size_t i = 0; i < m_Machine.states.size(); ++i)
				entries.push_back({ ed::NodeId(AIGraphNodeId(i)), m_Machine.states[i].name, {} });
		}
		else if (m_Kind == EKind::BehaviorTree)
		{
			entries.reserve(m_Tree.nodes.size());
			for (size_t i = 0; i < m_Tree.nodes.size(); ++i)
				entries.push_back({ ed::NodeId(AIGraphNodeId(i)), m_Tree.nodes[i].name, LOCAL(AIBTNodeTypeKey(m_Tree.nodes[i].type)) });
		}
		if (GraphCommon::DrawSharedFindNodePopup("##AIGraphFindNode", m_OpenFindNodePopup, m_FindNodeSearch, sizeof(m_FindNodeSearch), entries))
			m_SelectionDirty = true;
	}
	ed::Resume();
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
		DrawAIGraphNode(AIGraphNodeId(i), node.name.c_str(), badge.empty() ? nullptr : badge.c_str(), lines, AIGraphInputPin(i), hasChildren ? AIGraphOutputPin(i) : 0, AIBTNodeTypeColor(node.type), active[i]);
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
	if (!m_EditorContext || m_SelectionDirty) return;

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
	// 읽기 전용 대상은 편집 위젯을 막는다. 편집은 드래그·입력이 끝난 프레임에 한 건으로 기록된다.
	ImGui::BeginDisabled(m_ReadOnly);
	bool edited = false;
	if (!validIndex)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("AIGraph.SelectHint"));
		edited = DrawBlackboardKeys();
	}
	else if (m_Kind == EKind::BehaviorTree)
		edited = DrawTreeNodeDetails(index);
	else
		edited = isLink ? DrawTransitionDetails(index) : DrawStateDetails(index);
	ImGui::EndDisabled();
	if (edited) m_History.MarkEdited();
}

std::vector<Engine::AIBlackboardKeyDesc>& AIGraphEditor::BlackboardKeys()
{
	return m_Kind == EKind::StateMachine ? m_Machine.blackboardKeys : m_Tree.blackboardKeys;
}

// 예약 키(인지 결과)와 에셋에 정의한 키. Task·Condition의 키 선택 목록이다.
std::vector<std::string> AIGraphEditor::GetBlackboardKeyNames()
{
	std::vector<std::string> names{ Engine::AIBlackboardKeys::TargetEntity, Engine::AIBlackboardKeys::TargetLastKnownPos,
		Engine::AIBlackboardKeys::HasLineOfSight, Engine::AIBlackboardKeys::TimeSinceLastSeen };
	for (const auto& key : BlackboardKeys())
	{
		if (!key.name.empty()) names.push_back(key.name);
	}
	return names;
}

// 이름은 입력을 마칠 때 한 번 바꾸고, 그 이름을 참조하는 전환·시작 상태·자식의 부모를 함께 고친다.
bool AIGraphEditor::DrawNameField(size_t index, const std::string& name)
{
	EditorUI::PropertyRow("AIGraph.Name");
	if (!m_NameEditing) m_NameBuffer = name;
	ImGui::SetNextItemWidth(-FLT_MIN);
	ImGui::InputText("##Name", &m_NameBuffer);
	m_NameEditing = ImGui::IsItemActive();
	return ImGui::IsItemDeactivatedAfterEdit() && m_NameBuffer != name && RenameNode(index, m_NameBuffer);
}

bool AIGraphEditor::RenameNode(size_t index, const std::string& newName)
{
	const bool taken = m_Kind == EKind::StateMachine
		? newName == Engine::AIStateMachineAsset::AnyStateName || FindAIStateIndex(m_Machine, newName) != AIGraphNoIndex
		: std::ranges::any_of(m_Tree.nodes, [&](const Engine::AIBTNodeDesc& node) { return node.name == newName; });
	if (newName.empty() || taken)
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.AIGraphTitle"), LOCAL_FMT("AIGraph.NameRejected", newName), ELogLevel::Warn);
		return false;
	}

	if (m_Kind == EKind::StateMachine)
	{
		const std::string oldName = m_Machine.states[index].name;
		if (m_Machine.initialState == oldName) m_Machine.initialState = newName;
		for (auto& transition : m_Machine.transitions)
		{
			if (transition.from == oldName) transition.from = newName;
			if (transition.to == oldName) transition.to = newName;
		}
		m_Machine.states[index].name = newName;
		return true;
	}

	const std::string oldName = m_Tree.nodes[index].name;
	for (auto& node : m_Tree.nodes)
	{
		if (node.parent == oldName) node.parent = newName;
	}
	m_Tree.nodes[index].name = newName;
	return true;
}

bool AIGraphEditor::DrawStateDetails(size_t index)
{
	if (!EditorUI::BeginPropertyTable("AIGraphStateTable", EditorUI::InspectorPropertyTableStyle())) return false;
	bool edited = DrawNameField(index, m_Machine.states[index].name);
	auto& state = m_Machine.states[index];

	// 시작 상태는 다른 상태를 시작 상태로 지정해서 바꾼다(해제만 하면 시작 상태가 없어지므로).
	const bool initial = m_Machine.initialState.empty() ? index == 0 : state.name == m_Machine.initialState;
	bool initialValue = initial;
	EditorUI::PropertyRow("AIGraph.InitialState");
	ImGui::BeginDisabled(initial);
	if (ImGui::Checkbox("##InitialState", &initialValue) && initialValue)
	{
		m_Machine.initialState = state.name;
		edited = true;
	}
	ImGui::EndDisabled();

	edited |= DrawAITaskFields(state.task, GetBlackboardKeyNames(), true);
	EditorUI::EndPropertyTable();
	return edited;
}

bool AIGraphEditor::DrawTransitionDetails(size_t index)
{
	auto& transition = m_Machine.transitions[index];
	bool edited = false;
	if (EditorUI::BeginPropertyTable("AIGraphTransitionTable", EditorUI::InspectorPropertyTableStyle()))
	{
		AIGraphDetailRow("AIGraph.From", transition.from == Engine::AIStateMachineAsset::AnyStateName ? LOCAL("AIGraph.AnyState") : transition.from);
		AIGraphDetailRow("AIGraph.To", transition.to);
		EditorUI::PropertyRow("AIGraph.Priority");
		ImGui::SetNextItemWidth(-FLT_MIN);
		edited |= ImGui::InputInt("##Priority", &transition.priority);

		static constexpr Engine::EAITransitionResult results[] = { Engine::EAITransitionResult::Any, Engine::EAITransitionResult::Success, Engine::EAITransitionResult::Failure };
		EditorUI::PropertyRow("AIGraph.RequiredResult");
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::BeginCombo("##RequiredResult", LOCAL_CSTR(AITransitionResultKey(transition.requiredResult))))
		{
			for (const auto result : results)
			{
				if (ImGui::Selectable(LOCAL_LABEL(AITransitionResultKey(result)).c_str(), result == transition.requiredResult))
				{
					transition.requiredResult = result;
					edited = true;
				}
			}
			ImGui::EndCombo();
		}
		EditorUI::EndPropertyTable();
	}
	return DrawConditionList(transition.conditions) || edited;
}

bool AIGraphEditor::DrawConditionList(std::vector<Engine::AIConditionDesc>& conditions)
{
	ImGui::SeparatorText(LOCAL_CSTR("AIGraph.Conditions"));
	if (conditions.empty()) EditorUI::TextWrappedDisabled(LOCAL_CSTR("AIGraph.NoConditionsHint"));

	bool edited = false;
	const auto keys = GetBlackboardKeyNames();
	for (size_t i = 0; i < conditions.size(); ++i)
	{
		ImGui::PushID(static_cast<int>(i));
		const bool remove = EditorUI::SmallIconButton("RemoveCondition", ICON_FA_TRASH, "AIGraph.RemoveCondition");
		ImGui::SameLine();
		EditorUI::TextEllipsis(FormatAICondition(conditions[i]).c_str());
		if (EditorUI::BeginPropertyTable("AIGraphConditionTable", EditorUI::InspectorPropertyTableStyle()))
		{
			edited |= DrawAIConditionFields(conditions[i], keys);
			EditorUI::EndPropertyTable();
		}
		ImGui::PopID();
		if (remove)
		{
			conditions.erase(conditions.begin() + static_cast<std::ptrdiff_t>(i));
			edited = true;
			break;
		}
	}

	EditorUI::TextButtonOptions addOptions;
	addOptions.Icon = ICON_FA_PLUS;
	if (EditorUI::TextButton("AddCondition", "AIGraph.AddCondition", addOptions))
	{
		Engine::AIConditionDesc condition;
		condition.type = "HasEntity";
		condition.key = Engine::AIBlackboardKeys::TargetEntity;
		conditions.push_back(condition);
		edited = true;
	}
	return edited;
}

bool AIGraphEditor::DrawTreeNodeDetails(size_t index)
{
	if (!EditorUI::BeginPropertyTable("AIGraphTreeNodeTable", EditorUI::InspectorPropertyTableStyle())) return false;
	bool edited = DrawNameField(index, m_Tree.nodes[index].name);
	auto& node = m_Tree.nodes[index];
	// 자식이 있는 노드를 Task로, 자식이 둘 이상인 노드를 Decorator로 바꾸면 트리가 깨지므로 막는다.
	const auto childCount = std::ranges::count(m_Tree.nodes, node.name, &Engine::AIBTNodeDesc::parent);
	static constexpr Engine::EAIBTNodeType types[] = { Engine::EAIBTNodeType::Selector, Engine::EAIBTNodeType::Sequence, Engine::EAIBTNodeType::Decorator, Engine::EAIBTNodeType::Task };
	EditorUI::PropertyRow("AIGraph.Type");
	ImGui::SetNextItemWidth(-FLT_MIN);
	if (ImGui::BeginCombo("##NodeType", LOCAL_CSTR(AIBTNodeTypeKey(node.type))))
	{
		for (const auto type : types)
		{
			const bool allowed = (type != Engine::EAIBTNodeType::Task || childCount == 0) && (type != Engine::EAIBTNodeType::Decorator || childCount <= 1);
			if (ImGui::Selectable(LOCAL_LABEL(AIBTNodeTypeKey(type)).c_str(), type == node.type, allowed ? 0 : ImGuiSelectableFlags_Disabled) && type != node.type)
			{
				node.type = type;
				edited = true;
			}
		}
		ImGui::EndCombo();
	}
	if (node.type == Engine::EAIBTNodeType::Decorator)
	{
		EditorUI::PropertyRow("AIGraph.Invert");
		edited |= ImGui::Checkbox("##Invert", &node.invert);
		edited |= DrawAIConditionFields(node.condition, GetBlackboardKeyNames());
	}
	if (node.type == Engine::EAIBTNodeType::Task) edited |= DrawAITaskFields(node.task, GetBlackboardKeyNames(), false);
	// 형제 순서를 바꾸면 목록이 다시 정렬되므로 node 참조를 쓰는 편집 뒤에 둔다.
	edited |= DrawTreeNodeStructure(index);
	EditorUI::EndPropertyTable();
	return edited;
}

bool AIGraphEditor::DrawTreeNodeStructure(size_t index)
{
	const std::string parent = m_Tree.nodes[index].parent;
	if (parent.empty()) return false;
	const auto isSibling = [&](const Engine::AIBTNodeDesc& node) { return node.parent == parent; };
	const bool hasPrevious = std::any_of(m_Tree.nodes.begin(), m_Tree.nodes.begin() + static_cast<std::ptrdiff_t>(index), isSibling);
	const bool hasNext = std::any_of(m_Tree.nodes.begin() + static_cast<std::ptrdiff_t>(index) + 1, m_Tree.nodes.end(), isSibling);
	EditorUI::PropertyRow("AIGraph.ChildOrder");
	bool moved = false;
	if (EditorUI::SmallIconButton("MoveUp", ICON_FA_ARROW_UP, "AIGraph.MoveEarlier", hasPrevious)) moved = MoveTreeSibling(index, -1);
	ImGui::SameLine();
	if (EditorUI::SmallIconButton("MoveDown", ICON_FA_ARROW_DOWN, "AIGraph.MoveLater", hasNext) && !moved) moved = MoveTreeSibling(index, 1);
	// 이동은 OnStructureChanged가 이미 편집으로 표시한다.
	return false;
}

// 선택이 없을 때 보이는 Blackboard 키 목록. 키 이름을 바꿔도 Task·Condition의 참조는 바뀌지 않는다(검증 경고로 드러난다).
bool AIGraphEditor::DrawBlackboardKeys()
{
	static constexpr const char* typeNames[] = { "Bool", "Int", "Float", "Vec3", "Entity" };
	auto& keys = BlackboardKeys();
	ImGui::SeparatorText(LOCAL_CSTR("AIGraph.BlackboardKeys"));
	EditorUI::TextWrappedDisabled(LOCAL_CSTR("AIGraph.BlackboardHint"));

	bool edited = false;
	const float removeWidth = EditorUI::GetIconButtonSize(ICON_FA_TRASH, true).x + ImGui::GetStyle().ItemSpacing.x;
	for (size_t i = 0; i < keys.size(); ++i)
	{
		auto& key = keys[i];
		ImGui::PushID(static_cast<int>(i));
		ImGui::SetNextItemWidth(EditorUI::GetLeadingItemWidth(removeWidth));
		edited |= ImGui::InputText("##KeyName", &key.name);
		ImGui::SameLine();
		const bool remove = EditorUI::SmallIconButton("RemoveKey", ICON_FA_TRASH, "AIGraph.RemoveKey");
		if (EditorUI::BeginPropertyTable("AIGraphKeyTable", EditorUI::InspectorPropertyTableStyle()))
		{
			const size_t current = (std::min)(static_cast<size_t>(key.type), std::size(typeNames) - 1);
			EditorUI::PropertyRow("AIGraph.Type");
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (ImGui::BeginCombo("##KeyType", typeNames[current]))
			{
				for (size_t type = 0; type < std::size(typeNames); ++type)
				{
					if (ImGui::Selectable(typeNames[type], type == current))
					{
						key.type = static_cast<Engine::EAIBlackboardType>(type);
						edited = true;
					}
				}
				ImGui::EndCombo();
			}
			EditorUI::PropertyRow("AIGraph.DefaultValue");
			ImGui::SetNextItemWidth(-FLT_MIN);
			switch (key.type)
			{
			case Engine::EAIBlackboardType::Bool: edited |= ImGui::Checkbox("##Default", &key.boolValue); break;
			case Engine::EAIBlackboardType::Int: edited |= ImGui::InputInt("##Default", &key.intValue); break;
			case Engine::EAIBlackboardType::Float: edited |= ImGui::DragFloat("##Default", &key.floatValue, 0.05f); break;
			case Engine::EAIBlackboardType::Vec3: edited |= ImGui::DragFloat3("##Default", &key.vec3Value.x, 0.1f); break;
			case Engine::EAIBlackboardType::Entity: EditorUI::TextEllipsisDisabled(LOCAL_CSTR("AIGraph.EntityDefault")); break;
			}
			EditorUI::EndPropertyTable();
		}
		ImGui::PopID();
		if (remove)
		{
			keys.erase(keys.begin() + static_cast<std::ptrdiff_t>(i));
			edited = true;
			break;
		}
	}

	EditorUI::TextButtonOptions addOptions;
	addOptions.Icon = ICON_FA_PLUS;
	if (EditorUI::TextButton("AddKey", "AIGraph.AddKey", addOptions))
	{
		// 겹치지 않는 기본 이름을 만든다.
		Engine::AIBlackboardKeyDesc key;
		key.name = "NewKey";
		for (int suffix = 1; std::ranges::any_of(keys, [&](const auto& existing) { return existing.name == key.name; }); ++suffix)
		{
			key.name = fmt::format("NewKey{}", suffix);
		}
		keys.push_back(key);
		edited = true;
	}
	return edited;
}
