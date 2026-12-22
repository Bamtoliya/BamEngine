#include "AnimationTimelineInternal.h"
#include "EditorPanelRegistry.h"
#include "LocalizationCatalogRegistry.h"

namespace
{
	const Engine::ScopedLocalizationCatalogRegistrar s_TimelineLocalizationRegistrar(
		"com.bam.timeline",
		L"Plugins://BamTimeline/Editor/Resources/Data/Localization/Editor.Timeline.csv",
		10);

	const Editor::ScopedEditorPanelRegistrar s_AnimationTimelinePanelRegistrar({
		L"AnimationTimelinePanel",
		Editor::EPanelMenuCategory::GraphAnimation,
		0,
		false,
		[]() -> IImGui* { return new AnimationTimelinePanel(); },
		"com.bam.timeline"
	});
}

AnimationTimelinePanel::AnimationTimelinePanel()
{
	s_ActivePanel = this;
	m_Name = L"AnimationTimelinePanel";
	m_DisplayNameKey = "Timeline.Title";
	IImGui::SetOpen(false);

	// 엔진 표준 뷰포트 위젯 초기화 (그리드, 스튜디오 조명, 카메라 컨트롤러 내장)
	m_PreviewWidget.Initialize(L"TimelinePreview", 512, 512, true);
	m_PreviewWidget.SetHostPoseControl(true);
	m_PreviewWidget.SetBackdropControlsVisible(true);
	m_PreviewWidget.FocusTarget(vec3(0.0f, 0.9f, 0.0f), 3.2f);

	// 기본 다중 트랙 프리셋 구성 (FX 트랙 1개 + 카메라 샷 트랙 1개)
	Engine::TimelineNotifyTrack fxTrack{};
	fxTrack.TrackName = "FX_Weapon";
	fxTrack.Kind = Engine::ETimelineNotifyTrackKind::Effect;
	Engine::AnimNotifyData defaultNotify{};
	defaultNotify.Name = "Slash_Burst";
	defaultNotify.TriggerTime = 0.40f;
	defaultNotify.Type = Engine::EAnimNotifyType::SpawnCompositeVFX;
	defaultNotify.AttachToSocket = true; // 소켓 본은 모델을 고른 뒤 지정한다(기본값은 루트)
	defaultNotify.VFXScale = vec3(1.0f);
	fxTrack.Notifies.push_back(defaultNotify);
	m_NotifyTracks.push_back(fxTrack);

	Engine::TimelineCameraTrack camTrack{};
	camTrack.TrackName = "Cam_ActionZoom";
	camTrack.StartTime = 0.35f;
	camTrack.Duration = 0.45f;
	camTrack.TargetFOV = 32.0f;
	camTrack.ShakeIntensity = 0.4f;
	m_CameraTracks.push_back(camTrack);

	ResetEditHistory();
	MarkDocumentSaved();
}

AnimationTimelinePanel::~AnimationTimelinePanel()
{
	if (s_ActivePanel == this) s_ActivePanel = nullptr;
	ClearPreviewVFX();
	if (m_PreviewModelEntity && m_PreviewWidget.GetScene())
	{
		(void)m_PreviewWidget.GetScene()->DestroyEntity(m_PreviewModelEntity);
		m_PreviewModelEntity = Engine::Entity::Null();
	}
	m_PreviewWidget.Free();
}

void AnimationTimelinePanel::StepFrame(int step)
{
	const float frameStep = 1.0f / m_FPS;
	ClearPreviewVFX();
	m_CurrentTime = std::clamp(m_CurrentTime + static_cast<float>(step) * frameStep, 0.0f, std::max(m_Duration, GetPlaybackDuration()));
	m_NotifyStartPending = m_CurrentTime == 0.0f;
}

void AnimationTimelinePanel::MoveCurrentTime(float time)
{
	ClearPreviewVFX();
	m_CurrentTime = std::clamp(time, 0.0f, std::max(m_Duration, GetPlaybackDuration()));
	m_NotifyStartPending = m_CurrentTime == 0.0f;
}

std::vector<float> AnimationTimelinePanel::CollectMarkTimes(bool laneOnly, bool excludeSelected) const
{
	std::vector<float> times;
	const bool valid = IsSelectionValid();
	const auto add = [&](float start, float end) { times.push_back(start); if (end > start) times.push_back(end); };
	const auto wants = [&](ETimelineSelectionType type, int track)
	{
		if (!laneOnly || !valid) return true;
		if (m_Selection.Type != type) return false;
		if (type == ETimelineSelectionType::NotifyMarker || type == ETimelineSelectionType::CurveTrack) return m_Selection.TrackIndex == track;
		return true;
	};
	const auto skips = [&](ETimelineSelectionType type, int track, int item)
	{
		if (!excludeSelected || !valid || m_Selection.Type != type || m_Selection.TrackIndex != track) return false;
		if (type == ETimelineSelectionType::NotifyMarker || type == ETimelineSelectionType::ClipTiming || type == ETimelineSelectionType::CurveTrack)
			return m_Selection.ItemIndex == item;
		return true;
	};
	if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::Sections && wants(ETimelineSelectionType::ClipTiming, 0))
	{
		for (int i = 0; i < static_cast<int>(m_ClipTimingWarp.Pins.size()); ++i)
			if (!skips(ETimelineSelectionType::ClipTiming, 0, i)) times.push_back(m_ClipTimingWarp.Pins[i].TimelineTime);
	}
	for (int t = 0; t < static_cast<int>(m_NotifyTracks.size()); ++t)
	{
		if (!wants(ETimelineSelectionType::NotifyMarker, t)) continue;
		const auto& notifies = m_NotifyTracks[t].Notifies;
		for (int i = 0; i < static_cast<int>(notifies.size()); ++i)
			if (!skips(ETimelineSelectionType::NotifyMarker, t, i)) add(notifies[i].TriggerTime, notifies[i].Duration > 0.0f ? notifies[i].TriggerTime + notifies[i].Duration : 0.0f);
	}
	for (int c = 0; c < static_cast<int>(m_CurveTracks.size()); ++c)
	{
		if (!wants(ETimelineSelectionType::CurveTrack, c)) continue;
		const auto& keys = m_CurveTracks[c].Curve.keys;
		for (int k = 0; k < static_cast<int>(keys.size()); ++k)
			if (!skips(ETimelineSelectionType::CurveTrack, c, k)) times.push_back(keys[k].time);
	}
	if (wants(ETimelineSelectionType::CameraShot, 0))
		for (int i = 0; i < static_cast<int>(m_CameraTracks.size()); ++i)
			if (!skips(ETimelineSelectionType::CameraShot, i, 0)) add(m_CameraTracks[i].StartTime, m_CameraTracks[i].StartTime + m_CameraTracks[i].Duration);
	if (wants(ETimelineSelectionType::CameraCut, 0))
		for (int i = 0; i < static_cast<int>(m_CameraCutTracks.size()); ++i)
			if (!skips(ETimelineSelectionType::CameraCut, i, 0)) add(m_CameraCutTracks[i].StartTime, m_CameraCutTracks[i].EndTime);
	if (wants(ETimelineSelectionType::CameraSpline, 0))
		for (int i = 0; i < static_cast<int>(m_CameraSplineTracks.size()); ++i)
			if (!skips(ETimelineSelectionType::CameraSpline, i, 0)) add(m_CameraSplineTracks[i].StartTime, m_CameraSplineTracks[i].EndTime);
	return times;
}

std::optional<float> AnimationTimelinePanel::GetSelectedItemStart() const
{
	if (!IsSelectionValid()) return std::nullopt;
	switch (m_Selection.Type)
	{
	case ETimelineSelectionType::NotifyMarker: return m_NotifyTracks[m_Selection.TrackIndex].Notifies[m_Selection.ItemIndex].TriggerTime;
	case ETimelineSelectionType::CameraShot: return m_CameraTracks[m_Selection.TrackIndex].StartTime;
	case ETimelineSelectionType::CameraCut: return m_CameraCutTracks[m_Selection.TrackIndex].StartTime;
	case ETimelineSelectionType::CameraSpline: return m_CameraSplineTracks[m_Selection.TrackIndex].StartTime;
	case ETimelineSelectionType::ClipTiming:
		if (m_Selection.ItemIndex >= 0 && m_Selection.ItemIndex < static_cast<int>(m_ClipTimingWarp.Pins.size()))
			return m_ClipTimingWarp.Pins[m_Selection.ItemIndex].TimelineTime;
		return 0.0f;
	case ETimelineSelectionType::CurveTrack:
	{
		const auto& keys = m_CurveTracks[m_Selection.TrackIndex].Curve.keys;
		if (m_Selection.ItemIndex >= 0 && m_Selection.ItemIndex < static_cast<int>(keys.size()))
			return keys[m_Selection.ItemIndex].time;
		return 0.0f;
	}
	default: return std::nullopt;
	}
}

float AnimationTimelinePanel::SnapItemTime(float time) const
{
	// 끌고 있는 항목 자신은 빼고, 재생 헤드와 다른 항목의 경계에 붙인다.
	auto marks = CollectMarkTimes(false, true);
	marks.push_back(m_CurrentTime);
	return EditorUI::SnapTimelineTime(time, m_FPS, marks, m_SecondsPerPixel);
}

float AnimationTimelinePanel::SnapScrubTime(float time) const
{
	return EditorUI::SnapTimelineTime(time, m_FPS, CollectMarkTimes(true, false), m_SecondsPerPixel);
}

void AnimationTimelinePanel::JumpToMarker(int direction)
{
	const auto times = CollectMarkTimes(true, false);
	if (const auto target = EditorUI::FindAdjacentTimelineTime(times, m_CurrentTime, direction)) MoveCurrentTime(*target);
}

void AnimationTimelinePanel::GoToSelection()
{
	if (const auto start = GetSelectedItemStart()) MoveCurrentTime(*start);
}

bool AnimationTimelinePanel::CanGoToSelection() const
{
	return IsSelectionValid();
}

void AnimationTimelinePanel::TogglePlayPause()
{
	if (m_IsPlaying)
	{
		m_IsPlaying = false;
		return;
	}
	if (!m_IsLooping && m_CurrentTime >= GetPlaybackDuration())
	{
		StartPreviewFromBeginning();
		return;
	}
	m_IsPlaying = true;
}

bool AnimationTimelinePanel::IsSelectionValid() const
{
	if (m_Selection.Type == ETimelineSelectionType::NotifyMarker)
	{
		if (m_Selection.TrackIndex < 0 || m_Selection.TrackIndex >= static_cast<int>(m_NotifyTracks.size())) return false;
		const auto& notifies = m_NotifyTracks[m_Selection.TrackIndex].Notifies;
		return m_Selection.ItemIndex >= 0 && m_Selection.ItemIndex < static_cast<int>(notifies.size());
	}
	if (m_Selection.Type == ETimelineSelectionType::CameraShot)
		return m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CameraTracks.size());
	if (m_Selection.Type == ETimelineSelectionType::CameraCut)
		return m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CameraCutTracks.size());
	if (m_Selection.Type == ETimelineSelectionType::CameraSpline)
		return m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CameraSplineTracks.size());
	if (m_Selection.Type == ETimelineSelectionType::ClipTiming)
		return m_Selection.ItemIndex < 0 || m_Selection.ItemIndex < static_cast<int>(m_ClipTimingWarp.Pins.size());
	if (m_Selection.Type == ETimelineSelectionType::CurveTrack)
	{
		if (m_Selection.TrackIndex < 0 || m_Selection.TrackIndex >= static_cast<int>(m_CurveTracks.size())) return false;
		return m_Selection.ItemIndex < 0 || m_Selection.ItemIndex < static_cast<int>(m_CurveTracks[m_Selection.TrackIndex].Curve.keys.size());
	}
	return false;
}

bool AnimationTimelinePanel::CanDeleteSelected() const
{
	if (!m_Open || m_IsDraggingItem || m_IsScrubbing || !IsSelectionValid()) return false;
	if (m_Selection.Type == ETimelineSelectionType::ClipTiming)
		return m_Selection.ItemIndex >= 0 && m_Selection.ItemIndex < static_cast<int>(m_ClipTimingWarp.Pins.size());
	return true;
}

void AnimationTimelinePanel::DeleteSelected()
{
	if (!CanDeleteSelected()) return;

	if (m_Selection.Type == ETimelineSelectionType::NotifyMarker)
	{
		auto& notifies = m_NotifyTracks[m_Selection.TrackIndex].Notifies;
		notifies.erase(notifies.begin() + m_Selection.ItemIndex);
		m_Selection = {};
	}
	else if (m_Selection.Type == ETimelineSelectionType::CameraShot)
	{
		m_CameraTracks.erase(m_CameraTracks.begin() + m_Selection.TrackIndex);
		m_Selection = {};
	}
	else if (m_Selection.Type == ETimelineSelectionType::CameraCut)
	{
		m_CameraCutTracks.erase(m_CameraCutTracks.begin() + m_Selection.TrackIndex);
		m_Selection = {};
	}
	else if (m_Selection.Type == ETimelineSelectionType::CameraSpline)
	{
		m_CameraSplineTracks.erase(m_CameraSplineTracks.begin() + m_Selection.TrackIndex);
		m_Selection = {};
	}
	else if (m_Selection.Type == ETimelineSelectionType::ClipTiming && m_Selection.ItemIndex >= 0)
	{
		m_ClipTimingWarp.Pins.erase(m_ClipTimingWarp.Pins.begin() + m_Selection.ItemIndex);
		if (m_ClipTimingWarp.Pins.empty() && m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::Sections)
			m_ClipTimingWarp.Mode = Engine::ETimelineWarpMode::None;
		m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
	}
	else if (m_Selection.Type == ETimelineSelectionType::CurveTrack)
	{
		auto& curveTrack = m_CurveTracks[m_Selection.TrackIndex];
		if (m_Selection.ItemIndex >= 0 && curveTrack.Curve.RemoveKey(static_cast<std::size_t>(m_Selection.ItemIndex)))
		{
			m_Selection.ItemIndex = -1;
		}
		else
		{
			if (m_Selection.TrackIndex < static_cast<int>(m_CurveTrackExpanded.size()))
				m_CurveTrackExpanded.erase(m_CurveTrackExpanded.begin() + m_Selection.TrackIndex);
			m_CurveTracks.erase(m_CurveTracks.begin() + m_Selection.TrackIndex);
			m_Selection = {};
		}
	}

	m_IsDirty = true;
}

AnimationTimelinePanel::DocumentSnapshot AnimationTimelinePanel::CaptureDocument() const
{
	return { m_NotifyTracks, m_CameraTracks, m_CameraCutTracks, m_CameraSplineTracks, m_ClipTimingWarp, m_CurveTracks, m_ModelAssetPath, m_CurrentClipName, m_Duration, m_BlendOutTime, m_EndPolicy };
}

bool AnimationTimelinePanel::HasUncommittedEdit() const
{
	// 매 프레임 호출되므로 문서를 복사하지 않고 필드별로 비교한다.
	const auto& committed = m_CommittedDocument;
	return m_NotifyTracks != committed.NotifyTracks || m_CameraTracks != committed.CameraTracks ||
		m_CameraCutTracks != committed.CameraCutTracks || m_CameraSplineTracks != committed.CameraSplineTracks ||
		m_ClipTimingWarp != committed.ClipTimingWarp || m_CurveTracks != committed.CurveTracks ||
		m_ModelAssetPath != committed.ModelPath || m_CurrentClipName != committed.ClipName || m_Duration != committed.Duration ||
		m_BlendOutTime != committed.BlendOutTime || m_EndPolicy != committed.EndPolicy;
}

bool AnimationTimelinePanel::IsEditInProgress() const
{
	// 드래그·스크러빙·입력 중인 위젯이 있으면 조작이 끝난 뒤 한 건으로 묶는다.
	return m_IsDraggingItem || m_IsScrubbing || ImGui::IsAnyItemActive() ||
		Engine::InputManager::Get().IsMouseButtonPressed(Engine::EMouseButton::Left);
}

void AnimationTimelinePanel::CommitDocumentEdit()
{
	// 편집 지점마다 명령을 만들지 않고, 입력이 끝난 프레임에 마지막 확정 상태와 비교해 바뀐 만큼을 기록한다.
	if (IsEditInProgress() || !HasUncommittedEdit()) return;

	DocumentSnapshot before = std::move(m_CommittedDocument);
	m_CommittedDocument = CaptureDocument();
	DocumentSnapshot after = m_CommittedDocument;
	m_History.Record(std::make_unique<CallbackEditorCommand>(LOCAL("Timeline.HistoryEditTracks"),
		[this, after = std::move(after)] { ApplyDocumentSnapshot(after); return true; },
		[this, before = std::move(before)] { ApplyDocumentSnapshot(before); return true; }));
	m_IsDirty = !(m_CommittedDocument == m_SavedDocument);
}

void AnimationTimelinePanel::ApplyDocumentSnapshot(const DocumentSnapshot& snapshot)
{
	// 작성 모델이 다르면 다시 불러온다. SetTargetModel이 클립·길이를 초기화하므로 그 뒤에 저장된 값을 되돌린다.
	if (snapshot.ModelPath != m_ModelAssetPath)
	{
		Engine::ResourceHandle<Engine::Model> model;
		if (!snapshot.ModelPath.empty())
			model = Engine::ResourceHandle<Engine::Model>(Engine::ResourceManager::Get().LoadFile(Engine::Unicode::Utf8ToWide(snapshot.ModelPath)));
		SetTargetModel(model);
	}
	m_ModelAssetPath = snapshot.ModelPath;

	const int clipIndex = FindClipIndex(snapshot.ClipName);
	if (clipIndex >= 0) SelectClip(clipIndex);
	else m_SelectedClipIndex = -1;
	m_CurrentClipName = snapshot.ClipName;
	m_Duration = snapshot.Duration;
	m_BlendOutTime = snapshot.BlendOutTime;
	m_EndPolicy = snapshot.EndPolicy;
	m_CurrentTime = std::clamp(m_CurrentTime, 0.0f, m_Duration);

	m_NotifyTracks = snapshot.NotifyTracks;
	m_CameraTracks = snapshot.CameraTracks;
	m_CameraCutTracks = snapshot.CameraCutTracks;
	m_CameraSplineTracks = snapshot.CameraSplineTracks;
	m_ClipTimingWarp = snapshot.ClipTimingWarp;
	m_CurveTracks = snapshot.CurveTracks;
	m_CommittedDocument = snapshot;

	// 되돌린 상태에 없는 항목을 가리키지 않도록 선택·이름 변경을 정리하고, 이전 상태로 만든 프리뷰 VFX를 지운다.
	if (!IsSelectionValid()) m_Selection = {};
	m_RenamingTrackIndex = -1;
	m_RenamingCurveTrackIndex = -1;
	m_IsDraggingItem = false;
	ClearPreviewVFX();
	m_IsDirty = !(snapshot == m_SavedDocument);
}

void AnimationTimelinePanel::ResetEditHistory()
{
	m_History.Clear();
	m_CommittedDocument = CaptureDocument();
}

void AnimationTimelinePanel::MarkDocumentSaved()
{
	m_SavedDocument = CaptureDocument();
	m_IsDirty = false;
}

bool AnimationTimelinePanel::CanUndo() const
{
	return m_Open && !IsEditInProgress() && (HasUncommittedEdit() || m_History.CanUndo());
}

bool AnimationTimelinePanel::CanRedo() const
{
	// 아직 기록하지 않은 편집이 있으면 그 편집이 다시 실행 목록을 지우므로 다시 실행할 수 없다.
	return m_Open && !IsEditInProgress() && !HasUncommittedEdit() && m_History.CanRedo();
}

void AnimationTimelinePanel::Undo()
{
	if (!CanUndo()) return;
	CommitDocumentEdit(); // 아직 기록하지 않은 편집이 있으면 먼저 한 건으로 넣어 그것부터 되돌린다.
	(void)m_History.Undo();
}

void AnimationTimelinePanel::Redo()
{
	if (!CanRedo()) return;
	(void)m_History.Redo();
}

void AnimationTimelinePanel::OnResourceWindowVisibility(bool visible)
{
	if (visible) return;
	m_IsPlaying = false;
	m_IsScrubbing = false;
	m_IsDraggingItem = false;
	ClearPreviewVFX();
}

void AnimationTimelinePanel::ReleaseResourceDocument()
{
	SetTargetModel({});
	m_NotifyTracks.clear();
	m_CameraTracks.clear();
	m_CameraCutTracks.clear();
	m_CameraSplineTracks.clear();
	m_ClipTimingWarp = {};
	m_CurveTracks.clear();
	m_CurveTrackExpanded.clear();
	m_ShowPoseCurveInline = false;
	m_SelectedPoseCurveKeyIndex = -1;
	m_RenamingCurveTrackIndex = -1;
	m_CurrentClipName.clear();
	m_CurrentAssetPath.clear();
	m_Selection = {};
	m_IsDraggingItem = false;
	m_IsScrubbing = false;
	m_IsPlaying = false;
	m_CurrentTime = 0.0f;
	m_NotifyStartPending = true;
	m_Duration = 2.0f;
	m_BlendOutTime = Engine::ActionTimelineAsset::DefaultBlendOutTime;
	m_EndPolicy = Engine::ETimelineEndPolicy::Fixed;
	ClearPreviewVFX();
	ResetZoom();
	ResetEditHistory();
	MarkDocumentSaved();
}

Engine::AnimatorComponent* AnimationTimelinePanel::GetPreviewAnimator()
{
	if (!m_PreviewModelEntity || !m_PreviewWidget.GetScene()) return nullptr;
	return Engine::TryGetEnabledComponent<Engine::AnimatorComponent>(m_PreviewWidget.GetRegistry(), m_PreviewModelEntity.GetEntityHandle());
}

// 미리보기 재생이 처음으로 돌아가거나 멈추면 노티파이로 시작한 레이어를 모두 멈춘다.
void AnimationTimelinePanel::ClearPreviewLayers()
{
	m_PreviewLayerStops.clear();
	if (auto* animator = GetPreviewAnimator())
		for (auto& layer : animator->layers) { layer.isPlaying = false; layer.currentTime = 0.0f; }
}

void AnimationTimelinePanel::ClearPreviewVFX()
{
	ClearPreviewLayers();
	auto* scene = m_PreviewWidget.GetScene();
	if (!scene)
	{
		m_PreviewVFXEntities.clear();
		m_PreviewHeldVFX.clear();
		return;
	}
	auto& reg = scene->GetRegistry();
	for (const auto& preview : m_PreviewVFXEntities)
	{
		if (!reg.valid(preview.Entity)) continue;
		if (const auto owned = scene->FindEntity(preview.Entity)) (void)scene->DestroyEntity(owned);
		else reg.destroy(preview.Entity);
	}
	for (const auto& held : m_PreviewHeldVFX)
	{
		if (reg.valid(held.Entity)) reg.destroy(held.Entity);
	}
	const entt::entity modelEntity = m_PreviewModelEntity ? m_PreviewModelEntity.GetEntityHandle() : entt::null;
	std::vector<entt::entity> strayVFX;
	for (auto e : reg.view<Engine::CompositeVFXComponent>())
	{
		if (e != modelEntity) strayVFX.push_back(e);
	}
	for (auto e : reg.view<Engine::SocketAttachmentComponent>())
	{
		if (e != modelEntity) strayVFX.push_back(e);
	}
	for (auto e : strayVFX)
	{
		if (reg.valid(e)) reg.destroy(e);
	}
	m_PreviewVFXEntities.clear();
	m_PreviewHeldVFX.clear();
}

void AnimationTimelinePanel::UpdatePreviewHeldVFX(f32 dt)
{
	auto* scene = m_PreviewWidget.GetScene();
	if (!scene)
	{
		m_PreviewHeldVFX.clear();
		return;
	}

	auto& reg = scene->GetRegistry();
	for (std::size_t i = 0; i < m_PreviewHeldVFX.size();)
	{
		auto& held = m_PreviewHeldVFX[i];
		auto* vfx = reg.valid(held.Entity) ? reg.try_get<Engine::CompositeVFXComponent>(held.Entity) : nullptr;
		bool expired = vfx == nullptr;
		if (vfx)
		{
			const bool isTestHold = held.TestRemaining > -0.5f; // 테스트 발동은 0 이상에서 시작한다
			if (isTestHold) held.TestRemaining -= dt;
			expired = isTestHold ? held.TestRemaining <= 0.0f : m_CurrentTime >= held.ReleaseTime;
			if (expired) vfx->Release();
		}
		if (expired) m_PreviewHeldVFX.erase(m_PreviewHeldVFX.begin() + static_cast<std::ptrdiff_t>(i));
		else ++i;
	}
}

void AnimationTimelinePanel::SetupPreviewModel()
{
	auto* scene = m_PreviewWidget.GetScene();
	if (!scene) return;

	if (m_PreviewModelEntity)
	{
		(void)scene->DestroyEntity(m_PreviewModelEntity);
		m_PreviewModelEntity = Engine::Entity::Null();
	}

	auto* model = m_TargetModel.Get();
	if (!model) return;

	Engine::ResourceHandle<Engine::MaterialInterface> matHandle{};
	if (!model->GetMaterials().empty()) matHandle = model->GetMaterials()[0];

	if (Engine::ModelInstance::Instantiate(*scene, *model, matHandle, m_PreviewModelEntity) == Engine::EResult::Success)
	{
		m_PreviewWidget.SetModelFocusTarget(m_PreviewModelEntity);
	}
}

void AnimationTimelinePanel::SetTargetModel(const Engine::ResourceHandle<Engine::Model>& model)
{
	m_TargetModel = model;
	auto* target = m_TargetModel.Get();
	m_ModelAssetPath = target ? NormalizeModelAssetPath(Engine::Unicode::WideToUtf8(target->GetPath())) : std::string{};
	ClearPreviewVFX();
	SetupPreviewModel();

	// 모델을 불러오지 못한 경우에는 저장된 클립 이름을 지우지 않는다(파일의 바인딩을 보존).
	if (!target)
	{
		m_SelectedClipIndex = -1;
		return;
	}

	SelectClip(0); // 클립이 없는 모델이면 클립 없음으로 둔다

	m_CurrentTime = 0.0f;
	m_TimelineZoom = 1.0f;
	m_ViewStartTime = 0.0f;
	m_IsPlaying = false;
	m_NotifyStartPending = true;
}

void AnimationTimelinePanel::SelectClip(int index)
{
	auto* model = m_TargetModel.Get();
	const auto anims = model ? model->GetAnimations() : std::vector<Engine::ResourceHandle<Engine::Animation>>{};
	auto* clip = (index >= 0 && index < static_cast<int>(anims.size())) ? anims[index].Get() : nullptr;
	if (!clip)
	{
		// 클립 없음: 저장값은 비우고 길이는 수동 입력값을 유지한다. 화면에는 안내 문구를 표시한다.
		m_SelectedClipIndex = -1;
		m_CurrentClipName.clear();
		if (m_Duration <= 0.0f) m_Duration = 2.0f;
		return;
	}

	m_SelectedClipIndex = index;
	m_CurrentClipName = Engine::Unicode::WideToUtf8(clip->GetName());
	const f64 tps = clip->GetTicksPerSecond() > 0.0 ? clip->GetTicksPerSecond() : 25.0;
	m_Duration = std::max(0.1f, clip->GetDuration() > 0.0 ? static_cast<f32>(clip->GetDuration() / tps) : 1.0f);
}

float AnimationTimelinePanel::GetSelectedClipLength() const
{
	auto* model = m_TargetModel.Get();
	if (!model || m_SelectedClipIndex < 0) return 0.0f;
	const auto anims = model->GetAnimations();
	const auto* clip = m_SelectedClipIndex < static_cast<int>(anims.size()) ? anims[m_SelectedClipIndex].Get() : nullptr;
	if (!clip || clip->GetDuration() <= 0.0) return 0.0f;
	const f64 tps = clip->GetTicksPerSecond() > 0.0 ? clip->GetTicksPerSecond() : 25.0;
	return static_cast<float>(clip->GetDuration() / tps);
}

float AnimationTimelinePanel::GetPlaybackDuration() const
{
	const float effectiveClip = Engine::ActionTimelineAsset::ResolveEffectiveClipDuration(GetSelectedClipLength(), m_ClipTimingWarp);
	const float lastTrackEnd = m_EndPolicy == Engine::ETimelineEndPolicy::LastTrackEnd
		? Engine::ActionTimelineAsset::ComputeLastTrackEnd(m_NotifyTracks, m_CameraTracks, m_CameraCutTracks, m_CameraSplineTracks, m_ClipTimingWarp, m_CurveTracks) : 0.0f;
	return Engine::ActionTimelineAsset::ResolvePlaybackDuration(m_EndPolicy, m_Duration, effectiveClip, lastTrackEnd);
}

void AnimationTimelinePanel::DrawEndPolicyControls(EditorUI::ToolbarLayout& toolbar)
{
	// 종료 정책은 저장되는 문서 값이다. 편집 이력·미저장 표시는 문서 스냅샷 비교로 처리된다.
	struct PolicyOption { Engine::ETimelineEndPolicy Policy; const char* LabelKey; };
	static constexpr PolicyOption options[] = {
		{ Engine::ETimelineEndPolicy::Fixed, "Timeline.EndPolicyFixed" },
		{ Engine::ETimelineEndPolicy::ClipLength, "Timeline.EndPolicyClipLength" },
		{ Engine::ETimelineEndPolicy::LastTrackEnd, "Timeline.EndPolicyLastTrackEnd" } };

	toolbar.Text(LOCAL_CSTR("Timeline.EndPolicy"), false);
	toolbar.SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
	const char* previewKey = options[0].LabelKey;
	for (const auto& option : options)
		if (option.Policy == m_EndPolicy) previewKey = option.LabelKey;
	if (ImGui::BeginCombo("##EndPolicy", LOCAL_CSTR(previewKey)))
	{
		for (const auto& option : options)
		{
			const bool selected = option.Policy == m_EndPolicy;
			if (ImGui::Selectable(LOCAL_CSTR(option.LabelKey), selected) && !selected)
			{
				m_EndPolicy = option.Policy;
				m_IsDirty = true;
			}
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOCAL_CSTR("Timeline.EndPolicyTooltip"));

	// 재생 길이가 편집 범위와 다르면 실제로 끝나는 시점을 보여준다.
	if (m_EndPolicy != Engine::ETimelineEndPolicy::Fixed)
	{
		const std::string endLabel = LOCAL_FMT("Timeline.PlaybackEnd", GetPlaybackDuration());
		toolbar.Text(endLabel.c_str(), false);
	}
}

int AnimationTimelinePanel::FindClipIndex(const std::string& clipName) const
{
	auto* model = m_TargetModel.Get();
	if (!model || clipName.empty()) return -1;
	const auto anims = model->GetAnimations();
	for (int i = 0; i < static_cast<int>(anims.size()); ++i)
	{
		if (anims[i].IsValid() && Engine::Unicode::WideToUtf8(anims[i]->GetName()) == clipName) return i;
	}
	return -1;
}

bool AnimationTimelinePanel::IsMissingSocketBone(const std::string& boneName) const
{
	// 스켈레톤이 없으면 확인할 수 없으므로 누락으로 보지 않는다(모델 없음 안내가 따로 표시된다).
	return !boneName.empty() && !m_BoneNames.empty() &&
		std::find(m_BoneNames.begin(), m_BoneNames.end(), boneName) == m_BoneNames.end();
}

void AnimationTimelinePanel::NotifySaveWarnings() const
{
	// 저장은 막지 않고, 런타임에서 클립·소켓이 연결되지 않는 경우를 알린다.
	int socketNotifies = 0;
	int missingSockets = 0;
	int outOfRangeNotifies = 0;
	const Engine::Animation* selectedClip = nullptr;
	auto* model = m_TargetModel.Get();
	const auto skeletonHandle = model ? model->GetSkeleton() : Engine::ResourceHandle<Engine::Skeleton>();
	const auto* skeleton = skeletonHandle.Get();
	if (model && m_SelectedClipIndex >= 0)
	{
		const auto animations = model->GetAnimations();
		if (m_SelectedClipIndex < static_cast<int>(animations.size()) && animations[m_SelectedClipIndex].IsValid())
			selectedClip = animations[m_SelectedClipIndex].Get();
	}

	float clipDuration = 0.0f;
	if (selectedClip)
	{
		const double ticksPerSecond = selectedClip->GetTicksPerSecond() > 0.0 ? selectedClip->GetTicksPerSecond() : 25.0;
		clipDuration = selectedClip->GetDuration() > 0.0
			? static_cast<float>(selectedClip->GetDuration() / ticksPerSecond) : 0.0f;
	}
	const float markerLimit = clipDuration > 0.0f ? std::min(m_Duration, clipDuration) : m_Duration;
	for (const auto& track : m_NotifyTracks)
	{
		for (const auto& notify : track.Notifies)
		{
			if (!notify.SocketBoneName.empty())
			{
				++socketNotifies;
				if (skeleton && !skeleton->GetBoneMap().contains(Engine::Unicode::Utf8ToWide(notify.SocketBoneName)))
					++missingSockets;
			}
			if (!std::isfinite(notify.TriggerTime) || notify.TriggerTime < 0.0f || notify.TriggerTime > markerLimit ||
				!std::isfinite(notify.Duration) || notify.Duration < 0.0f ||
				(notify.Duration > 0.0f && notify.TriggerTime + notify.Duration > markerLimit))
				++outOfRangeNotifies;
		}
	}

	std::vector<std::string> warnings;
	if (m_ModelAssetPath.empty())
		warnings.push_back(socketNotifies > 0 ? LOCAL_FMT("Timeline.SaveWarnSocketsNoModel", socketNotifies) : LOCAL("Timeline.SaveWarnNoModel"));
	else if (!Engine::PlatformPath::IsVirtualUri(m_ModelAssetPath))
		warnings.push_back(LOCAL_FMT("Timeline.SaveWarnNonPortableModelPath", m_ModelAssetPath));
	if (!m_ModelAssetPath.empty() && !model)
		warnings.push_back(LOCAL_FMT("Timeline.SaveWarnModelNotFound", m_ModelAssetPath));
	else if (model && m_CurrentClipName.empty())
		warnings.push_back(LOCAL("Timeline.SaveWarnNoClip"));
	else if (model && !m_CurrentClipName.empty() && !selectedClip)
		warnings.push_back(LOCAL_FMT("Timeline.SaveWarnClipNotFound", m_CurrentClipName));
	if (!m_ModelAssetPath.empty() && !skeleton && socketNotifies > 0)
		warnings.push_back(LOCAL_FMT("Timeline.SaveWarnMissingSockets", socketNotifies));
	else if (missingSockets > 0)
		warnings.push_back(LOCAL_FMT("Timeline.SaveWarnMissingSockets", missingSockets));
	if (outOfRangeNotifies > 0)
		warnings.push_back(LOCAL_FMT("Timeline.SaveWarnOutOfRangeNotifies", outOfRangeNotifies));

	if (selectedClip && model)
	{
		int sameNameClips = 0;
		for (const auto& clip : model->GetAnimations())
			if (clip.IsValid() && clip->GetName() == selectedClip->GetName()) ++sameNameClips;
		if (sameNameClips > 1)
			warnings.push_back(LOCAL_FMT("Timeline.SaveWarnDuplicateClipName", m_CurrentClipName));
	}

	for (const auto& warning : warnings)
		NotificationManager::Get().AddNotification(LOCAL("Timeline.Title"), warning, ELogLevel::Warn);
}

void AnimationTimelinePanel::DrawNoModelHint() const
{
	// 모델이 없으면 소켓과 클립 타이밍을 확인할 수 없으므로 뷰포트 가운데에 안내를 띄운다(19-6절 빈 상태).
	const std::string hint = LOCAL("Timeline.NoModelHint");
	const ImVec2 origin = m_PreviewWidget.GetViewportScreenPos();
	const ImVec2 size = m_PreviewWidget.GetViewportSize();
	const float wrapWidth = std::max(ImGui::GetFontSize() * 8.0f, size.x * 0.7f);
	const ImVec2 textSize = ImGui::CalcTextSize(hint.c_str(), nullptr, false, wrapWidth);
	const ImVec2 textPos(origin.x + (size.x - textSize.x) * 0.5f, origin.y + (size.y - textSize.y) * 0.5f);
	const float pad = ImGui::GetFontSize() * 0.6f;
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	drawList->AddRectFilled(ImVec2(textPos.x - pad, textPos.y - pad), ImVec2(textPos.x + textSize.x + pad, textPos.y + textSize.y + pad), IM_COL32(0, 0, 0, 150), 4.0f);
	drawList->AddText(nullptr, 0.0f, textPos, ImGui::GetColorU32(ImGuiCol_TextDisabled), hint.c_str(), nullptr, wrapWidth);
}

void AnimationTimelinePanel::SyncFromSelectedEntity()
{
	const auto selectedEntity = SelectionManager::Get().GetPrimarySelectedEntity();
	if (!selectedEntity) return;

	auto* scene = selectedEntity.GetScene();
	const entt::entity handle = selectedEntity.GetEntityHandle();
	if (!scene || handle == entt::null || !scene->GetRegistry().valid(handle)) return;

	auto& registry = scene->GetRegistry();

	if (auto* timelineComp = registry.try_get<Engine::ActionTimelineComponent>(handle))
	{
		if (!timelineComp->timelinePath.empty())
		{
			std::string path = timelineComp->timelinePath;
			RunWithDiscardConfirmation([this, path = std::move(path)] { (void)LoadFromFile(path); });
			return;
		}
	}

	if (auto* nameComp = registry.try_get<Engine::NameComponent>(handle))
	{
		const std::filesystem::path candidate = std::filesystem::path(L"Resources/Model") / (nameComp->name + L".bammodel");
		if (std::filesystem::exists(candidate))
		{
			auto modelHandle = Engine::ResourceManager::Get().LoadFile(candidate.wstring());
			if (auto* model = dynamic_cast<Engine::Model*>(Engine::ResourceManager::Get().GetResource(modelHandle)))
			{
				SetTargetModel(Engine::ResourceHandle<Engine::Model>(modelHandle));
			}
		}
	}
}

float AnimationTimelinePanel::TimeToScreenX(float time, float timelineMinX, float timelineWidth) const
{
	return EditorUI::MakeTimelineScale(timelineMinX, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime).ToX(time);
}

float AnimationTimelinePanel::ScreenXToTime(float screenX, float timelineMinX, float timelineWidth) const
{
	const auto scale = EditorUI::MakeTimelineScale(timelineMinX, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);
	return std::clamp(scale.ToTime(screenX), 0.0f, m_Duration);
}

bool AnimationTimelinePanel::PrepareAssetPathRelocation(AssetPathRelocation& relocation)
{
	if (!PrepareTargetPathRelocation(relocation)) return false;
	const bool modelChanged = relocation.AddUtf8(m_ModelAssetPath, true);
	const bool notifiesChanged = relocation.AddTimelineNotifyPaths(m_NotifyTracks);
	if ((modelChanged || notifiesChanged) && !m_CurrentAssetPath.empty() &&
		!Engine::ActionTimelineAsset::IsProjectJsonDocument(Engine::Utf8ToPath(m_CurrentAssetPath))) return false;
	relocation.AddUtf8(m_CurrentAssetPath);
	// 파일 이동으로 바뀐 모델·노티파이 경로는 편집이 아니다. 이전 스냅샷에는 옮기기 전 경로가 남으므로 이력 기준점을 새로 잡고,
	// 저장 기준점의 경로도 같이 옮겨 이동만으로 미저장 표시가 켜지지 않게 한다(파일 내용도 함께 갱신된다).
	if (modelChanged || notifiesChanged)
	{
		relocation.AfterCommit([this, wasDirty = m_IsDirty]
			{
				ResetEditHistory();
				if (!wasDirty) MarkDocumentSaved();
			});
	}
	return true;
}

bool AnimationTimelinePanel::SaveToFile(const std::string& filePath)
{
	auto* asset = Engine::ActionTimelineAsset::CreateEmpty();
	if (!asset) return false;

	// m_ModelAssetPath는 저장할 때 프로젝트·엔진 가상 URI로 정규화한다.
	// 저장 기준점과 같은 문자열을 써야 저장 직후 미저장 판정이 어긋나지 않는다.
	const std::string modelPath = NormalizeModelAssetPath(m_ModelAssetPath);
	asset->SetModelPath(modelPath);
	asset->SetClipName(m_CurrentClipName);
	asset->SetDuration(m_Duration);
	asset->SetBlendOutTime(m_BlendOutTime);
	asset->SetEndPolicy(m_EndPolicy);
	asset->GetNotifyTracks() = m_NotifyTracks;
	asset->GetCameraTracks() = m_CameraTracks;
	asset->GetCameraCutTracks() = m_CameraCutTracks;
	asset->GetCameraSplineTracks() = m_CameraSplineTracks;
	Engine::TimelineClipTimingWarp normalizedWarp = m_ClipTimingWarp;
	Engine::NormalizeClipTimingWarp(normalizedWarp, GetPlaybackDuration(), GetSelectedClipLength());
	asset->SetClipTimingWarp(normalizedWarp);
	asset->GetCurveTracks() = m_CurveTracks;

	const bool success = asset->SaveToFile(filePath);
	Engine::ResourceManager::DestroyUnregisteredResource(asset);

	if (success)
	{
		m_ModelAssetPath = modelPath;
		m_CurrentAssetPath = filePath;
		m_TargetResourcePath = Engine::Utf8ToPath(filePath);
		MarkDocumentSaved();
		NotifySaveWarnings();
	}
	return success;
}

bool AnimationTimelinePanel::LoadFromFile(const std::string& filePath)
{
	auto* asset = Engine::ActionTimelineAsset::CreateEmpty();
	if (!asset) return false;

	if (!asset->LoadFromFile(filePath))
	{
		Engine::ResourceManager::DestroyUnregisteredResource(asset);
		return false;
	}

	Engine::ResourceHandle<Engine::Model> model;
	if (!asset->GetModelPath().empty())
	{
		auto& rm = Engine::ResourceManager::Get();
		model = Engine::ResourceHandle<Engine::Model>(rm.LoadFile(NormalizeModelAssetPath(asset->GetModelPath())));
	}
	SetTargetModel(model);
	m_ModelAssetPath = NormalizeModelAssetPath(asset->GetModelPath());

	// 저장된 클립을 고르되, 모델에서 찾지 못해도 파일의 클립 이름과 길이는 그대로 보존한다.
	const int clipIndex = FindClipIndex(asset->GetClipName());
	if (clipIndex >= 0) SelectClip(clipIndex);
	else m_SelectedClipIndex = -1;
	m_CurrentClipName = asset->GetClipName();
	m_Duration = std::max(0.1f, asset->GetDuration());
	m_BlendOutTime = asset->GetBlendOutTime();
	m_EndPolicy = asset->GetEndPolicy();
	m_NotifyTracks = asset->GetNotifyTracks();
	m_CameraTracks = asset->GetCameraTracks();
	m_CameraCutTracks = asset->GetCameraCutTracks();
	m_CameraSplineTracks = asset->GetCameraSplineTracks();
	m_ClipTimingWarp = asset->GetClipTimingWarp();
	m_CurveTracks = asset->GetCurveTracks();
	m_CurveTrackExpanded.assign(m_CurveTracks.size(), 0);
	m_ShowPoseCurveInline = (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::CustomCurve);
	m_SelectedPoseCurveKeyIndex = -1;

	Engine::ResourceManager::DestroyUnregisteredResource(asset);
	m_CurrentAssetPath = filePath;
	m_TargetResourcePath = Engine::Utf8ToPath(filePath);
	m_Selection = {};
	m_RenamingTrackIndex = -1;
	m_RenamingCurveTrackIndex = -1;
	m_CurrentTime = 0.0f;
	m_IsPlaying = false;
	m_NotifyStartPending = true;
	ClearPreviewVFX();
	ResetEditHistory();
	MarkDocumentSaved();
	NotifySaveWarnings();
	return true;
}

void AnimationTimelinePanel::RequestPreviewPlayback(const std::filesystem::path& assetPath)
{
	if (assetPath.empty())
	{
		NotificationManager::Get().AddNotification(LOCAL("Timeline.Title"), LOCAL("Timeline.PreviewNoAssetTooltip"), ELogLevel::Warn);
		return;
	}

	SetOpen(true);
	if (!m_CurrentAssetPath.empty() &&
		Engine::PlatformPath::IsSamePath(Engine::PlatformPath::ResolveUri(Engine::Utf8ToPath(m_CurrentAssetPath)),
			Engine::PlatformPath::ResolveUri(assetPath)))
	{
		StartPreviewFromBeginning();
		return;
	}

	RunWithDiscardConfirmation([this, assetPath]
		{
			const std::string path = Engine::Unicode::WideToUtf8(assetPath.wstring());
			if (!LoadFromFile(path))
			{
				NotificationManager::Get().AddNotification(LOCAL("Timeline.Title"),
					LOCAL_FMT("Notification.ResourceLoadFailed", path), ELogLevel::Error);
				return;
			}
			StartPreviewFromBeginning();
		});
}

void AnimationTimelinePanel::StartPreviewFromBeginning()
{
	ClearPreviewVFX();
	m_CurrentTime = 0.0f;
	m_NotifyStartPending = true;
	m_IsScrubbing = false;
	m_IsPlaying = true;
}

TimelineSocketTransform AnimationTimelinePanel::GetSocketWorldTransform(const std::string& boneName, const vec3& offsetPos, const vec3& offsetRot) const
{
	TimelineSocketTransform result;
	mat4 entityWorldMat = mat4(1.0f);
	if (m_PreviewModelEntity && m_PreviewWidget.GetScene())
	{
		const auto& reg = m_PreviewWidget.GetScene()->GetRegistry();
		if (const auto* wt = reg.try_get<Engine::WorldTransformComponent>(m_PreviewModelEntity.GetEntityHandle()))
		{
			entityWorldMat = wt->worldMatrix;
		}
		else if (const auto* trans = reg.try_get<Engine::TransformComponent>(m_PreviewModelEntity.GetEntityHandle()))
		{
			entityWorldMat = trans->GetLocalMatrix();
		}
	}

	const mat4 rotMat = glm::mat4_cast(glm::quat(glm::radians(offsetRot)));
	const mat4 offsetMat = glm::translate(mat4(1.0f), offsetPos) * rotMat;

	auto* model = m_TargetModel.Get();
	if (!model || boneName.empty() || m_BoneMatrices.empty())
	{
		const mat4 finalMat = entityWorldMat * offsetMat;
		result.position = vec3(finalMat[3]);
		result.rotation = glm::quat_cast(finalMat);
		return result;
	}

	auto skeleton = model->GetSkeleton();
	if (!skeleton.IsValid())
	{
		const mat4 finalMat = entityWorldMat * offsetMat;
		result.position = vec3(finalMat[3]);
		result.rotation = glm::quat_cast(finalMat);
		return result;
	}

	const std::wstring boneNameW = Engine::Unicode::Utf8ToWide(boneName);
	const auto& boneMap = skeleton->GetBoneMap();
	const auto& bones = skeleton->GetBones();
	auto it = boneMap.find(boneNameW);
	if (it != boneMap.end())
	{
		uint32 boneIdx = it->second;
		if (boneIdx < m_BoneMatrices.size() && boneIdx < bones.size())
		{
			mat4 invOffset = glm::inverse(bones[boneIdx].OffsetMatrix);
			mat4 combined = m_BoneMatrices[boneIdx] * invOffset;
			mat4 finalMat = entityWorldMat * combined * offsetMat;
			result.position = vec3(finalMat[3]);
			result.rotation = glm::quat_cast(finalMat);
			return result;
		}
	}

	const mat4 finalMat = entityWorldMat * offsetMat;
	result.position = vec3(finalMat[3]);
	result.rotation = glm::quat_cast(finalMat);
	return result;
}

vec3 AnimationTimelinePanel::GetSocketWorldPosition(const std::string& boneName, const vec3& offset) const
{
	return GetSocketWorldTransform(boneName, offset, vec3(0.0f)).position;
}

void AnimationTimelinePanel::TriggerNotify(const Engine::AnimNotifyData& notify, bool isTest)
{
	m_LastTriggeredNotifyName = notify.Name;
	m_TriggerToastTimer = 1.4f;
	m_LastTriggeredWorldPos = GetSocketWorldPosition(notify.SocketBoneName, notify.OffsetPosition);

	if (notify.Type == Engine::EAnimNotifyType::Sound && !notify.SoundPath.empty())
	{
		auto& rm = Engine::ResourceManager::Get();
		auto handle = rm.LoadFile(Engine::Unicode::Utf8ToWide(notify.SoundPath));
		if (auto* clip = dynamic_cast<Engine::AudioClip*>(rm.GetResource(handle)))
		{
			if (clip->GetFMODSound()) Engine::AudioManager::Get().PlayOneShot(clip->GetFMODSound(), notify.SoundVolume);
		}
	}
	else if (notify.Type == Engine::EAnimNotifyType::AnimatorLayer)
	{
		auto* animator = GetPreviewAnimator();
		Engine::ResourceHandle<Engine::Animation> layerClip;
		if (const auto* model = m_TargetModel.Get(); model && !notify.LayerClipName.empty())
		{
			const std::wstring wanted = Engine::Unicode::Utf8ToWide(notify.LayerClipName);
			for (const auto& anim : model->GetAnimations())
				if (anim.IsValid() && anim->GetName() == wanted) { layerClip = anim; break; }
		}
		if (animator && Engine::StartAnimatorLayerNotify(*animator, notify, layerClip))
		{
			std::erase_if(m_PreviewLayerStops, [&](const PreviewLayerStop& s) { return s.Layer == notify.LayerName; });
			if (notify.Duration > 0.0f)
				m_PreviewLayerStops.push_back({ notify.LayerName, Engine::AnimatorLayerNotifyReleaseTime(notify), isTest ? Engine::AnimatorLayerNotifyReleaseTime(notify) - notify.TriggerTime : -1.0f, notify });
		}
	}
	else if (notify.Type == Engine::EAnimNotifyType::Particle && !notify.ParticleEffectPath.empty())
	{
		if (auto* scene = m_PreviewWidget.GetScene())
		{
			const Engine::ResourceHandle<Engine::ParticleEffect> effect(Engine::ResourceManager::Get().LoadFile(notify.ParticleEffectPath));
			const auto xform = GetSocketWorldTransform(notify.SocketBoneName, notify.OffsetPosition, vec3(0.0f));
			const auto entity = Engine::SpawnActionTimelineParticle(*scene, effect, xform.position, xform.rotation,
				Engine::Unicode::Utf8ToWide(notify.Name));
			if (entity != entt::null)
				m_PreviewVFXEntities.push_back({ entity, isTest });
			else
				NotificationManager::Get().AddNotification(LOCAL("Timeline.Title"),
					LOCAL_FMT("Timeline.ParticleEffectUnavailable", notify.ParticleEffectPath), ELogLevel::Warn);
		}
	}
	else if (notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX && !notify.VFXPath.empty())
	{
		if (auto* scene = m_PreviewWidget.GetScene())
		{
			auto& rm = Engine::ResourceManager::Get();
			auto handle = rm.LoadFile(Engine::Unicode::Utf8ToWide(notify.VFXPath));
			if (handle.IsValid())
			{
				auto& reg = scene->GetRegistry();
				entt::entity e = reg.create();
				const auto xform = GetSocketWorldTransform(notify.SocketBoneName, notify.OffsetPosition, notify.OffsetRotation);

				auto& trans = reg.emplace<Engine::TransformComponent>(e);
				(void)trans.SetLocalPosition(xform.position);
				trans.rotation = xform.rotation;
				(void)trans.SetEulerRotation(glm::degrees(glm::eulerAngles(xform.rotation)));
				(void)trans.SetLocalScale(notify.VFXScale);

				auto& worldTrans = reg.emplace<Engine::WorldTransformComponent>(e);
				Engine::TransformSystem::UpdateRootWorld(trans, worldTrans);
				auto& flag = reg.emplace<Engine::FlagComponent>(e);
				flag.flags = Engine::EEntityFlag::Active | Engine::EEntityFlag::Visible;

				auto& vfxComp = reg.emplace<Engine::CompositeVFXComponent>(e);
				vfxComp.effectHandle = Engine::ResourceHandle<Engine::CompositeEffect>(handle);
				vfxComp.isPlaying = true;
				vfxComp.isLooping = false;
				vfxComp.playOnce = true;
				vfxComp.holdUntilRelease = notify.Duration > 0.0f;
				vfxComp.playRate = notify.VFXPlayRate;
				vfxComp.Restart();

				if (notify.AttachToSocket)
				{
					auto& attach = reg.emplace<Engine::SocketAttachmentComponent>(e);
					attach.targetEntity = m_PreviewModelEntity ? m_PreviewModelEntity.GetEntityHandle() : entt::null;
					attach.boneName = notify.SocketBoneName;
					attach.offsetPosition = notify.OffsetPosition;
					attach.offsetRotation = notify.OffsetRotation;
					attach.scale = notify.VFXScale;
				}

				m_PreviewVFXEntities.push_back({ e, isTest });
				if (vfxComp.holdUntilRelease)
					m_PreviewHeldVFX.push_back({ e, notify.TriggerTime + notify.Duration, isTest ? notify.Duration : -1.0f });
			}
		}
	}
}

bool AnimationTimelinePanel::IsCurveTrackExpanded(int curveIdx) const
{
	return curveIdx >= 0 && curveIdx < static_cast<int>(m_CurveTrackExpanded.size()) && m_CurveTrackExpanded[curveIdx] != 0;
}

void AnimationTimelinePanel::SetCurveTrackExpanded(int curveIdx, bool expanded)
{
	if (curveIdx < 0 || curveIdx >= static_cast<int>(m_CurveTracks.size())) return;
	if (m_CurveTrackExpanded.size() < m_CurveTracks.size())
		m_CurveTrackExpanded.resize(m_CurveTracks.size(), 0);
	m_CurveTrackExpanded[curveIdx] = expanded ? 1 : 0;
}

void AnimationTimelinePanel::AddTimingPinAt(float timelineTime)
{
	const float maxT = std::max(m_Duration, GetPlaybackDuration());
	const float clampedT = std::clamp(timelineTime, 0.0f, maxT);
	const float rawClipLen = GetSelectedClipLength();
	const float clipLen = rawClipLen > 0.0f ? rawClipLen : maxT;
	const float sampledClipTime = Engine::EvaluateClipSampleTime(m_ClipTimingWarp, clampedT, std::max(maxT, 0.05f), clipLen);

	if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::None)
		m_ClipTimingWarp.Mode = Engine::ETimelineWarpMode::Sections;

	for (int i = 0; i < static_cast<int>(m_ClipTimingWarp.Pins.size()); ++i)
	{
		if (std::abs(m_ClipTimingWarp.Pins[i].TimelineTime - clampedT) <= 0.005f)
		{
			m_Selection = { ETimelineSelectionType::ClipTiming, 0, i };
			return;
		}
	}

	Engine::TimelineTimingPin pin{};
	pin.TimelineTime = clampedT;
	pin.ClipTime = std::clamp(sampledClipTime, 0.0f, clipLen);
	pin.EaseToNext = Engine::EEasingType::Linear;
	m_ClipTimingWarp.Pins.push_back(pin);
	Engine::NormalizeClipTimingWarp(m_ClipTimingWarp, maxT, clipLen);

	int selectedIdx = static_cast<int>(m_ClipTimingWarp.Pins.size()) - 1;
	float bestDiff = 1.0e9f;
	for (int i = 0; i < static_cast<int>(m_ClipTimingWarp.Pins.size()); ++i)
	{
		const float diff = std::abs(m_ClipTimingWarp.Pins[i].TimelineTime - clampedT);
		if (diff < bestDiff) { bestDiff = diff; selectedIdx = i; }
	}
	m_Selection = { ETimelineSelectionType::ClipTiming, 0, selectedIdx };
	m_IsDirty = true;
}

void AnimationTimelinePanel::MoveTimingPinWithRipple(int pinIdx, float newTimelineTime)
{
	if (pinIdx < 0 || pinIdx >= static_cast<int>(m_ClipTimingWarp.Pins.size())) return;
	const float maxT = std::max(m_Duration, GetPlaybackDuration());
	const float leftBound = (pinIdx > 0) ? m_ClipTimingWarp.Pins[pinIdx - 1].TimelineTime : 0.0f;
	const float rightBound = (pinIdx + 1 < static_cast<int>(m_ClipTimingWarp.Pins.size()))
		? m_ClipTimingWarp.Pins[pinIdx + 1].TimelineTime : maxT;
	const float minPinT = (pinIdx > 0) ? std::min(rightBound, leftBound + 0.01f) : 0.0f;
	const float maxPinT = (pinIdx + 1 < static_cast<int>(m_ClipTimingWarp.Pins.size())) ? std::max(minPinT, rightBound - 0.01f) : maxT;
	const float clampedNew = std::clamp(newTimelineTime, minPinT, maxPinT);
	const float oldPinTime = m_ClipTimingWarp.Pins[pinIdx].TimelineTime;
	if (std::abs(clampedNew - oldPinTime) <= 1.0e-5f) return;

	m_ClipTimingWarp.Pins[pinIdx].TimelineTime = clampedNew;
	if (m_LinkNotifiesOnRetime)
	{
		for (auto& track : m_NotifyTracks)
		{
			if (track.IsMuted) continue;
			for (auto& notify : track.Notifies)
			{
				const float remapped = Engine::RemapNotifyTimeForTimingPinMove(notify.TriggerTime, oldPinTime, clampedNew, leftBound, rightBound);
				notify.TriggerTime = std::clamp(remapped, 0.0f, m_Duration);
			}
		}
	}
	m_IsDirty = true;
}

void AnimationTimelinePanel::ToggleInlineCurveView()
{
	if (m_Selection.Type == ETimelineSelectionType::CurveTrack &&
		m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CurveTracks.size()))
	{
		SetCurveTrackExpanded(m_Selection.TrackIndex, !IsCurveTrackExpanded(m_Selection.TrackIndex));
		return;
	}
	m_ShowPoseCurveInline = !m_ShowPoseCurveInline;
	if (m_ShowPoseCurveInline && m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::None)
	{
		m_ClipTimingWarp.Mode = Engine::ETimelineWarpMode::CustomCurve;
		if (m_ClipTimingWarp.CustomCurve.IsEmpty())
			m_ClipTimingWarp.CustomCurve = Engine::FloatCurve::CreateLinear(0.0f, 1.0f);
		m_IsDirty = true;
	}
}

void AnimationTimelinePanel::AddTimingPinOrKeyAtPlayhead()
{
	if (m_Selection.Type == ETimelineSelectionType::CurveTrack &&
		m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CurveTracks.size()))
	{
		auto& curve = m_CurveTracks[m_Selection.TrackIndex].Curve;
		const float val = curve.Evaluate(m_CurrentTime, 1.0f);
		m_Selection.ItemIndex = curve.AddKey(m_CurrentTime, val, Engine::ECurveInterpMode::CubicBezier, Engine::ETangentMode::AutoClamped);
		SetCurveTrackExpanded(m_Selection.TrackIndex, true);
		m_IsDirty = true;
		return;
	}
	if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::CustomCurve)
	{
		const float dur = std::max(GetPlaybackDuration(), 0.05f);
		const float normT = std::clamp(m_CurrentTime / dur, 0.0f, 1.0f);
		const float normV = m_ClipTimingWarp.CustomCurve.Evaluate(normT, normT);
		m_SelectedPoseCurveKeyIndex = m_ClipTimingWarp.CustomCurve.AddKey(normT, normV,
			Engine::ECurveInterpMode::CubicBezier, Engine::ETangentMode::AutoClamped);
		m_ShowPoseCurveInline = true;
		m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
		m_IsDirty = true;
		return;
	}
	AddTimingPinAt(m_CurrentTime);
}

void AnimationTimelinePanel::BakeClipTimingToCurve()
{
	const float dur = std::max(GetPlaybackDuration(), 0.05f);
	const float clipLen = GetSelectedClipLength() > 0.0f ? GetSelectedClipLength() : dur;
	m_ClipTimingWarp.CustomCurve = Engine::BakeSectionsToCustomCurve(m_ClipTimingWarp, dur, clipLen, 7);
	m_ClipTimingWarp.Mode = Engine::ETimelineWarpMode::CustomCurve;
	m_ShowPoseCurveInline = true;
	m_SelectedPoseCurveKeyIndex = m_ClipTimingWarp.CustomCurve.IsEmpty() ? -1 : 0;
	m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
	m_IsDirty = true;
}

bool AnimationTimelinePanel::CanCycleSelectedKeyTangentMode() const
{
	if (!m_Open) return false;
	if (m_Selection.Type == ETimelineSelectionType::CurveTrack &&
		m_Selection.TrackIndex >= 0 && m_Selection.TrackIndex < static_cast<int>(m_CurveTracks.size()))
	{
		const auto& keys = m_CurveTracks[m_Selection.TrackIndex].Curve.keys;
		return m_Selection.ItemIndex >= 0 && m_Selection.ItemIndex < static_cast<int>(keys.size());
	}
	if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::CustomCurve && m_ShowPoseCurveInline)
	{
		return m_SelectedPoseCurveKeyIndex >= 0 && m_SelectedPoseCurveKeyIndex < static_cast<int>(m_ClipTimingWarp.CustomCurve.keys.size());
	}
	return false;
}

void AnimationTimelinePanel::CycleSelectedKeyTangentMode()
{
	if (!CanCycleSelectedKeyTangentMode()) return;
	Engine::FloatCurve* targetCurve = nullptr;
	int keyIndex = -1;
	if (m_Selection.Type == ETimelineSelectionType::CurveTrack)
	{
		targetCurve = &m_CurveTracks[m_Selection.TrackIndex].Curve;
		keyIndex = m_Selection.ItemIndex;
	}
	else
	{
		targetCurve = &m_ClipTimingWarp.CustomCurve;
		keyIndex = m_SelectedPoseCurveKeyIndex;
	}
	if (!targetCurve || keyIndex < 0 || keyIndex >= static_cast<int>(targetCurve->keys.size())) return;

	auto& key = targetCurve->keys[keyIndex];
	key.interpMode = Engine::ECurveInterpMode::CubicBezier;
	switch (key.tangentMode)
	{
	case Engine::ETangentMode::AutoClamped:
		key.tangentMode = Engine::ETangentMode::Aligned;
		key.outTangent = key.inTangent;
		break;
	case Engine::ETangentMode::Aligned:
		key.tangentMode = Engine::ETangentMode::Broken;
		break;
	case Engine::ETangentMode::Broken:
		key.tangentMode = Engine::ETangentMode::Free;
		break;
	default:
		key.tangentMode = Engine::ETangentMode::AutoClamped;
		break;
	}
	targetCurve->RecomputeAutoTangents();
	m_IsDirty = true;
}

bool AnimationTimelinePanel::CanOpenNotifyEffectAsset(const Engine::AnimNotifyData& notify) const
{
	std::string rawPath;
	if (notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX) rawPath = notify.VFXPath;
	else if (notify.Type == Engine::EAnimNotifyType::Particle) rawPath = notify.ParticleEffectPath;
	else if (notify.Type == Engine::EAnimNotifyType::MeshToParticles) rawPath = notify.MeshParticleEffectPath;
	if (rawPath.empty()) return false;

	std::filesystem::path resolved = Engine::PlatformPath::ResolveUri(Engine::Utf8ToPath(rawPath));
	std::error_code ec;
	if (!std::filesystem::exists(resolved, ec) || ec)
		resolved = Engine::PlatformPath::ResolveProjectRelative(Engine::Utf8ToPath(rawPath));
	if (!std::filesystem::exists(resolved, ec) || ec) return false;
	return ImGuiManager::Get().CanOpenResourceEditor(resolved);
}

bool AnimationTimelinePanel::TryOpenNotifyEffectEditor(const Engine::AnimNotifyData& notify) const
{
	std::string rawPath;
	if (notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX) rawPath = notify.VFXPath;
	else if (notify.Type == Engine::EAnimNotifyType::Particle) rawPath = notify.ParticleEffectPath;
	else if (notify.Type == Engine::EAnimNotifyType::MeshToParticles) rawPath = notify.MeshParticleEffectPath;
	if (rawPath.empty()) return false;

	std::filesystem::path resolved = Engine::PlatformPath::ResolveUri(Engine::Utf8ToPath(rawPath));
	std::error_code ec;
	if (!std::filesystem::exists(resolved, ec) || ec)
		resolved = Engine::PlatformPath::ResolveProjectRelative(Engine::Utf8ToPath(rawPath));
	if (!std::filesystem::exists(resolved, ec) || ec) return false;
	return ImGuiManager::Get().RequestOpenResourceEditor(resolved);
}

