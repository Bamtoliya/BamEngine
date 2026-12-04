#pragma once

#include "ResourceEditorInterface.h"
#include "GraphCanvasCommands.h"
#include "AIStateMachineAsset.h"
#include "AIBehaviorTreeAsset.h"
#include <string>
#include <vector>

namespace ax::NodeEditor { struct EditorContext; }
BEGIN(Engine)
struct AIControllerComponent;
END

BEGIN(Editor)

// AI 상태 머신(.bamaifsm.json)·Behavior Tree(.bamaibt.json) 그래프 보기(E1). 편집·저장은 E2에서 추가한다.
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

	// 보기 전용이라 화면 맞춤만 지원한다.
	bool CanRunCanvasCommand(GraphCommon::EGraphCanvasCommand command) const override;
	void AlignNodes(char) override {}
	void DeleteSelectedElements() override {}
	void ResetCanvasView() override;

protected:
	void DrawCustomQuickAccess() override;
	void DrawCustomContent() override;
	void OnResourceWindowVisibility(bool visible) override;
	void ReleaseResourceDocument() override;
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

	bool LoadDocument();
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
	ax::NodeEditor::EditorContext* m_EditorContext = nullptr;
	bool m_NeedLayout = false;
	bool m_NeedNavigate = false;
	float m_DetailsWidth = 280.0f;
};

END
