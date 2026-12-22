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
class Mesh;
class MaterialInterface;
class Skeleton;
class Animation;
END

BEGIN(Editor)

class ParticleEditorPanel final : public ResourceEditorInterface
{
	friend struct ParticleBridgeAccess;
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
	bool CanUndoDocument() const override { return CanExecuteTimelineAction(EditorUI::TimelineAction::Undo); }
	bool CanRedoDocument() const override { return CanExecuteTimelineAction(EditorUI::TimelineAction::Redo); }
	void UndoDocument() override { ExecuteTimelineAction(EditorUI::TimelineAction::Undo); }
	void RedoDocument() override { ExecuteTimelineAction(EditorUI::TimelineAction::Redo); }
	PreviewViewportWidget* GetPreviewViewportWidget() override { return &m_PreviewWidget; }
	bool CanRenameSelectedEmitter() const;
	void BeginRenameSelectedEmitter();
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
	void DrawSpawnShapeOverlay();
	void DrawEmitterInspector();
	void DrawTransportBar();
	void DrawTimeline();
	// 메시→파티클 미리보기: 디졸브 소스 메시를 프리뷰 씬에 두고 타임라인 시간으로 진행도를 정한다(ParticleSystem 공용 함수 사용).
	void DrawMeshToParticlesPreview();
	void SetupMeshToParticlesPreview();
	void ApplyMeshToParticlesPreview(float time);
	bool IsMeshToParticlesSkinned() const;
	void ScrubTime(f32 targetTime);
	void DeleteSelectedEmitter();
	void RenameEmitter(int index, const std::string& newName);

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
	int m_RenamingEmitterIndex = -1;
	bool m_FocusRenameInput = false;
	std::string m_RenameDraft;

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
	Engine::Entity m_PreviewEntity{};
	// 생성 형상 오버레이: 스플라인 제어점 편집기와 드래그 중 여부(드래그 중에는 인스펙터가 이력을 확정하지 않는다)
	SplinePointEditor m_SplineEditor;
	bool m_SplineDragging = false;
	int m_SplineEditorEmitter = -1;
	// 메시→파티클(즉시 교체) 미리보기 설정. 실험용이라 이펙트 파일에 저장하지 않는다.
	// 교체 시점에 메시를 숨기고 표면 입자를 멈춰 둔다 → 유지 시간 뒤부터 흩어지는 시간 동안 노이즈 순서로 날린다.
	bool m_MeshToParticlesEnabled = false;
	Engine::ResourceHandle<Engine::Mesh> m_MeshToParticlesMesh;
	Engine::ResourceHandle<Engine::MaterialInterface> m_MeshToParticlesMaterial;
	// 스킨드 메시일 때만: 스켈레톤과 애니메이션이 있으면 타임라인 시간으로 재생하고 교체 순간 포즈로 표면을 굳힌다.
	Engine::ResourceHandle<Engine::Skeleton> m_MeshToParticlesSkeleton;
	Engine::ResourceHandle<Engine::Animation> m_MeshToParticlesAnimation;
	float m_MeshToParticlesStart = 0.5f;
	float m_MeshToParticlesHoldTime = 0.0f;
	float m_MeshToParticlesDuration = 2.0f;
	float m_MeshToParticlesColorBlend = 0.5f; // 풀린 뒤 표면 색에서 이미터 색으로 넘어가는 시간
	float m_MeshToParticlesAutoSize = 1.5f; // 입자 크기 = √(표면적 ÷ 입자 수) × 이 값. 0이면 이미터 크기 그대로
	Engine::Entity m_MeshToParticlesSource{};
	bool m_MeshToParticlesHasNoise = false;

	// 레이아웃 분할 너비
	float m_LeftPaneWidth = 260.0f;
	float m_RightPaneWidth = 380.0f;
	float m_TimelineHeight = 200.0f;
	bool m_IsLooping = false;

	// 편집 이력 관리
	CommandHistory m_History;
	std::vector<Engine::ParticleEmitterData> m_PreEditSnapshot;
	bool m_HasPreEditSnapshot = false;
};

END
