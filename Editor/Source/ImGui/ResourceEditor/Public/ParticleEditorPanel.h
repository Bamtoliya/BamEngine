#pragma once

#include "ResourceEditorInterface.h"
#include "EffectTimelineView.h"
#include "ParticleEffect.h"
#include "ParticleEffectComponent.h"
#include "PreviewViewportWidget.h"
#include "SplinePointEditor.h"
#include "CommandHistory.h"

BEGIN(Engine)
class Entity;
END

BEGIN(Editor)

class ParticleEditorPanel final : public ResourceEditorInterface
{
public:
	bool PrepareAssetPathRelocation(AssetPathRelocation& relocation) override
	{
		return PrepareTargetPathRelocation(relocation);
	}
	ParticleEditorPanel();
	virtual ~ParticleEditorPanel() override;

public:
	bool IsSupported(const std::filesystem::path& assetPath) const override;
	bool HasUnsavedResourceChanges() const override
	{
		return (m_OwnsTemporaryEffect && m_TargetResourcePath.empty()) || m_HasPreEditSnapshot ||
			m_History.GetCurrentStateId() != m_SavedStateId;
	}
	void SetTargetResource(const std::filesystem::path& assetPath) override;
	EShortcutContext GetShortcutContext() const override { return EShortcutContext::ParticleTimeline; }
	bool CanExecuteTimelineAction(EditorUI::TimelineAction action) const;
	void ExecuteTimelineAction(EditorUI::TimelineAction action);
	virtual void Update(f32 dt) override;
	virtual void CaptureState(EditorWorkspace& workspace) const override;
	virtual void RestoreState(const EditorWorkspace& workspace) override;

private:
	void SetupPreview();
	void DrawCustomQuickAccess() override;
	void DrawCustomContent() override;
	ImVec2 GetInitialResourceWindowSize() const override { return ImVec2(1280.0f, 760.0f); }
	void DrawCustomToolbar() override;
	void ReleaseResourceDocument() override;
	bool RestoreSavedResource() override;
	const char* GetSaveActionId() const override { return "ParticleTimeline.Save"; }
	ImGuiWindowFlags GetResourceWindowFlags() const override { return ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse; }
	void OnResourceWindowVisibility(bool visible) override { if (!visible) { m_Timeline.Drag.reset(); m_SplineDragging = false; } }
	float GetTimelineDuration() const;
	void DrawEmitterList();
	void DrawViewport();
	void DrawEmitterInspector();
	void DrawTransportBar();
	void DrawSpawnShapeOverlay();
	void DrawTimeline();
	void ScrubTime(f32 targetTime);
	void DeleteSelectedEmitter();

	// 파일 관리
	void NewEffect();
	void OpenEffect();
	void SaveEffect();
	void SaveEffectAs();
	void SaveEffectTo(const std::filesystem::path& path);
	void RestartSimulation();
	void InvalidateTimelinePreview();

	// 실행 취소 / 다시 실행 (Undo / Redo)
	void Undo();
	void Redo();
	void PushSnapshot(const std::string& label);
	std::vector<Engine::ParticleEmitterData> CaptureSnapshot() const;
	void RestoreSnapshot(const std::vector<Engine::ParticleEmitterData>& snapshot);

private:
	Engine::ResourceHandle<Engine::ParticleEffect> m_EffectHandle;
	bool m_OwnsTemporaryEffect = false;
	uint64 m_SavedStateId = 0;
	string m_StatusMessage;
	int m_SelectedEmitterIndex = 0;
	char m_EmitterSearch[64] = {};

	// 재생 제어 상태
	bool m_IsPlaying = true;
	f32 m_PlayRate = 1.0f;
	f32 m_SimulatedTime = 0.0f;

	EditorUI::EffectTimelineState m_Timeline;
	std::optional<float> m_TimelineSeek;
	// 타임라인 행의 시작·끝 시간과 선택 행의 시작 시간(이전/다음 마커, 선택 항목으로 이동에 쓴다). 그릴 때마다 갱신한다.
	std::vector<float> m_TimelineMarks;
	std::optional<float> m_TimelineSelectedStart;
	bool m_FixedPreview = false;

	// 3D 프리뷰 뷰포트 & 프리뷰 엔티티
	PreviewViewportWidget m_PreviewWidget;
	Engine::Entity* m_PreviewEntity = nullptr;

	// 레이아웃 분할 너비
	float m_LeftPaneWidth = 260.0f;
	float m_RightPaneWidth = 380.0f;
	float m_TimelineHeight = 200.0f;
	bool m_IsLooping = false;
	// 생성 형상 오버레이: 스플라인 제어점 편집기와 드래그 중 여부(드래그 중에는 인스펙터가 이력을 확정하지 않는다)
	SplinePointEditor m_SplineEditor;
	bool m_SplineDragging = false;
	int m_SplineEditorEmitter = -1;

	// 편집 이력 관리
	CommandHistory m_History;
	std::vector<Engine::ParticleEmitterData> m_PreEditSnapshot;
	bool m_HasPreEditSnapshot = false;
};

END
