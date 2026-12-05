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
// E2 1단계: 노드 위치 편집·Undo/Redo·저장. 속성·구조 편집은 이후 단계에서 추가한다.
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

	bool HasUnsavedResourceChanges() const override { return m_Kind != EKind::None && m_History.IsDirty(); }
	void SaveResource() override;
	bool CanSaveDocument() const;
	bool CanUndoDocument() const override;
	bool CanRedoDocument() const override;
	void UndoDocument() override;
	void RedoDocument() override;

	// 정렬·삭제 등은 구조 편집 단계에서 추가한다. 지금은 화면 맞춤만 지원한다.
	bool CanRunCanvasCommand(GraphCommon::EGraphCanvasCommand command) const override;
	void AlignNodes(char) override {}
	void DeleteSelectedElements() override {}
	void ResetCanvasView() override;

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
	void DrawCanvas(const DebugView& debug);
	void DrawStateMachineNodes(const DebugView& debug);
	void DrawBehaviorTreeNodes(const DebugView& debug);

	EKind m_Kind = EKind::None;
	Engine::AIStateMachineAsset m_Machine;
	Engine::AIBehaviorTreeAsset m_Tree;
	std::string m_InstantiateError;
	ResourceDocumentHistory<DocumentSnapshot> m_History;
	bool m_ReadOnly = false;
	bool m_AnyNodePlaced = false;
	ax::NodeEditor::EditorContext* m_EditorContext = nullptr;
	bool m_NeedLayout = false;
	bool m_NeedNavigate = false;
	float m_DetailsWidth = 280.0f;
};

END
