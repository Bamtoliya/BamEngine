#pragma once

#include "ResourceEditorInterface.h"
#include "GraphCanvasCommands.h"
#include "ResourceDocumentHistory.h"
#include "AIStateMachineAsset.h"
#include "AIBehaviorTreeAsset.h"
#include <string>
#include <vector>

namespace ax::NodeEditor { struct EditorContext; }
BEGIN(Engine)
struct AIControllerComponent;
END

BEGIN(Editor)

// AI 상태 머신(.bamaifsm.json)·Behavior Tree(.bamaibt.json) 그래프 편집기.
// E2 1~3단계: 노드 위치·속성(이름·Task·조건·Blackboard 키)·구조(추가·삭제·연결·자식 순서) 편집, Undo/Redo, 저장.
// PIE 중에는 이 에셋을 쓰는 AI 컨트롤러(선택한 엔티티 우선)의 현재 상태·실행 경로를 강조한다.
class AIGraphEditor final : public ResourceEditorInterface, public GraphCommon::GraphCanvasCommands
{
public:
	AIGraphEditor() { m_Name = L"AI Graph Editor"; m_DisplayNameKey = "ResourceEditor.AIGraphTitle"; }
	~AIGraphEditor() override;

	bool IsSupported(const std::filesystem::path& assetPath) const override;
	void SetTargetResource(const std::filesystem::path& assetPath) override;
	bool PrepareAssetPathRelocation(AssetPathRelocation& relocation) override { return PrepareTargetPathRelocation(relocation); }
	EShortcutContext GetShortcutContext() const override { return EShortcutContext::AIGraphEditor; }
	void CaptureState(EditorWorkspace& workspace) const override;
	void RestoreState(const EditorWorkspace& workspace) override;

	bool HasUnsavedResourceChanges() const override { return m_Kind != EKind::None && m_History.IsDirty(); }
	void SaveResource() override;
	bool CanSaveDocument() const;
	bool CanUndoDocument() const override;
	bool CanRedoDocument() const override;
	void UndoDocument() override;
	void RedoDocument() override;

	// 정렬·삭제·화면 맞춤을 지원한다. 상태 머신·트리에는 복제·주석이 없다.
	bool CanRunCanvasCommand(GraphCommon::EGraphCanvasCommand command) const override;
	void AlignNodes(char direction) override;
	void DeleteSelectedElements() override;
	void ResetCanvasView() override;
	void OpenFindNode() override { if (CanRunCanvasCommand(GraphCommon::EGraphCanvasCommand::FindNode)) m_OpenFindNodePopup = true; }

protected:
	void DrawCustomToolbar() override;
	void DrawCustomQuickAccess() override;
	void DrawCustomContent() override;
	void OnResourceWindowVisibility(bool visible) override;
	void ReleaseResourceDocument() override;
	bool RestoreSavedResource() override;
	const char* GetSaveActionId() const override { return "AIGraph.Save"; }
	ImGuiWindowFlags GetResourceWindowFlags() const override { return ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse; }
	ImVec2 GetInitialResourceWindowSize() const override { return ImVec2(1000.0f, 600.0f); }

private:
	enum class EKind { None, StateMachine, BehaviorTree };

	// PIE에서 관찰할 대상. 현재 상태·실행 경로 노드 이름을 담는다.
	struct DebugView
	{
		std::string entityName;
		std::vector<std::string> activeNodes;
		bool playing = false;
	};

	// Undo 단위. 열린 에셋 종류의 Desc만 의미가 있다.
	struct DocumentSnapshot
	{
		Engine::AIStateMachineAsset machine;
		Engine::AIBehaviorTreeAsset tree;
	};

	bool LoadDocument();
	void ReloadPlayingControllers();
	void RefreshValidation();
	DocumentSnapshot CaptureDocument() const;
	bool CommitDocumentEdit();
	bool ApplyDocumentSnapshot(const DocumentSnapshot& snapshot);
	size_t GetNodeCount() const;
	glm::vec2& NodePosition(size_t node);
	void AutoLayoutIfMissing();
	void SyncNodePositions();
	DebugView ReadDebugView() const;
	const Engine::AIControllerComponent* FindDebugController(std::string& entityName) const;
	void ApplyLayout();
	void DrawDetails(const DebugView& debug);
	std::vector<Engine::AIBlackboardKeyDesc>& BlackboardKeys();
	std::vector<std::string> GetBlackboardKeyNames();
	bool DrawNameField(size_t index, const std::string& name);
	bool RenameNode(size_t index, const std::string& newName);
	bool DrawStateDetails(size_t index);
	bool DrawTransitionDetails(size_t index);
	bool DrawConditionList(std::vector<Engine::AIConditionDesc>& conditions);
	bool DrawTreeNodeDetails(size_t index);
	bool DrawBlackboardKeys();
	bool DrawTreeNodeStructure(size_t index);
	void DrawCanvas(const DebugView& debug);
	void DrawCanvasContextMenu();
	void HandleNewLinks();
	const char* GetConnectRejectKey(uintptr_t outputPin, uintptr_t inputPin) const;
	void Connect(uintptr_t outputPin, uintptr_t inputPin);
	std::string AddNode(const ImVec2& position, Engine::EAIBTNodeType type, bool commitChange = true);
	std::string MakeUniqueName(const std::string& base) const;
	size_t FindTreeNode(const std::string& name) const;
	bool MoveTreeSibling(size_t index, int direction);
	void NormalizeTreeOrder();
	void OnStructureChanged(const std::string& selectName = {});
	void DrawStateMachineNodes(const DebugView& debug);
	void DrawBehaviorTreeNodes(const DebugView& debug);

	EKind m_Kind = EKind::None;
	Engine::AIStateMachineAsset m_Machine;
	Engine::AIBehaviorTreeAsset m_Tree;
	std::string m_InstantiateError;
	ResourceDocumentHistory<DocumentSnapshot> m_History;
	bool m_ReadOnly = false;
	bool m_AnyNodePlaced = false;
	std::string m_NameBuffer;
	bool m_NameEditing = false;
	// 구조 변경 후 다시 선택할 노드 이름(노드 ID가 목록 위치라 구조가 바뀌면 달라진다).
	std::string m_PendingSelectName;
	bool m_SelectionDirty = false;
	ImVec2 m_ContextMenuPosition = ImVec2(0.0f, 0.0f);
	uintptr_t m_PendingDropPin = 0;
	bool m_OpenCanvasMenuFromDrop = false;
	bool m_OpenFindNodePopup = false;
	char m_NodeSearch[128] = "";
	char m_FindNodeSearch[128] = {};
	ax::NodeEditor::EditorContext* m_EditorContext = nullptr;
	bool m_NeedLayout = false;
	bool m_NeedNavigate = false;
	float m_DetailsWidth = 280.0f;
};

END
