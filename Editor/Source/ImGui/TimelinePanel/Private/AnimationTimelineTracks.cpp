#include "AnimationTimelineInternal.h"

void AnimationTimelinePanel::DrawTimelineTrackArea()
{
	DrawTransportBar();

	// 눈금자와 "트랙" 칸은 이 영역에 고정하고, 트랙 행만 아래 자식 창에서 세로로 스크롤한다 (이펙트 타임라인과 같은 구조).
	ImGui::BeginChild("##TimelineTracksArea", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const ImVec2 areaMin = ImGui::GetCursorScreenPos();
	const ImVec2 areaSize = ImGui::GetContentRegionAvail();
	m_TrackHeight = EditorUI::GetTimelineRowHeight();
	m_TrackAreaLeft = areaMin.x;
	auto& input = Engine::InputManager::Get();
	const auto mousePos = input.GetScreenMousePosition();
	const bool isMouseDown = input.IsMouseButtonPressed(Engine::EMouseButton::Left);
	const bool isMouseClicked = input.IsMouseButtonDown(Engine::EMouseButton::Left);

	// 행 영역은 세로 스크롤바를 항상 표시한다. 눈금자도 스크롤바를 뺀 폭을 써야 눈금과 행 그리드가 어긋나지 않는다.
	const float contentWidth = std::max(1.0f, areaSize.x - ImGui::GetStyle().ScrollbarSize);
	const float rulerHeight = std::min(areaSize.y, m_TrackHeight * 1.25f);
	const float rowsViewHeight = std::max(1.0f, areaSize.y - rulerHeight);
	const float headerWidth = std::clamp(m_TrackHeaderWidth, 1.0f, std::max(1.0f, contentWidth * 0.55f));
	const float timelineWidth = std::max(1.0f, contentWidth - headerWidth);
	const ImVec2 timelineMin(areaMin.x + headerWidth, areaMin.y);
	const ImVec2 timelineMax(timelineMin.x + timelineWidth, areaMin.y + areaSize.y);
	const ImVec2 rulerMin = timelineMin;
	const ImVec2 rulerMax(timelineMax.x, timelineMin.y + rulerHeight);

	// 고정 머리 배경과 "트랙" 칸(+ 버튼). 배경을 먼저 그리고, 버튼은 아래 히트박스들보다 먼저 제출한다.
	drawList->AddRectFilled(areaMin, ImVec2(areaMin.x + areaSize.x, rulerMax.y), EditorUI::TimelineRulerBackground);
	if (EditorUI::DrawTimelineCorner(*drawList, areaMin, ImVec2(timelineMin.x, rulerMax.y), "Timeline.AddTrack"))
	{
		m_AddTrackTime = m_CurrentTime;
		ImGui::OpenPopup("##MultiTrackContextMenu");
	}

	// 이름 칸 폭 스플리터: 눈금자부터 행 영역 끝까지 덮는다. 눈금자와 행 자식 창보다 먼저 제출해야 겹친 자리에서 우선 잡힌다.
	const float splitterHitWidth = Editor::GetSplitterHitExtent();
	const ImRect splitterRect(ImVec2(timelineMin.x - splitterHitWidth * 0.5f, areaMin.y), ImVec2(timelineMin.x + splitterHitWidth * 0.5f, timelineMax.y));
	const auto headerSplitter = Editor::SplitterHandle("##HeaderSplitterHitbox", splitterRect, ImGuiAxis_X);
	if (headerSplitter.Held)
	{
		m_TrackHeaderWidth += input.GetMouseDelta().x;
		const float maxHeader = std::max(1.0f, std::min(450.0f, contentWidth * 0.55f));
		m_TrackHeaderWidth = std::clamp(m_TrackHeaderWidth, std::min(90.0f, maxHeader), maxHeader);
	}

	ImGui::SetCursorScreenPos(rulerMin);
	ImGui::InvisibleButton("##TimelineRulerHitbox", ImVec2(timelineWidth, rulerHeight));
	const bool isRulerHovered = ImGui::IsItemHovered();

	// ChildWindows: 아래 행 자식 창 위에 있을 때도 타임라인 영역으로 본다.
	const bool isOverTimelineArea = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
		mousePos.x >= areaMin.x && mousePos.x <= timelineMax.x && mousePos.y >= areaMin.y && mousePos.y <= timelineMax.y;

	if (isOverTimelineArea && !m_IsScrubbing && !m_IsDraggingItem && !headerSplitter.Held && mousePos.x >= timelineMin.x)
	{
		const bool panning = input.IsMouseButtonDragging(Engine::EMouseButton::Middle) ||
			(input.IsAltPressed() && input.IsMouseButtonDragging(Engine::EMouseButton::Right));
		const auto wheel = EditorUI::SplitTimelineWheel(input.GetMouseScrollDeltaY(), input.IsShiftPressed(), input.IsAltPressed());
		const auto scale = EditorUI::MakeTimelineScale(timelineMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);
		EditorUI::NavigateTimeline(mousePos.x, wheel.Zoom, wheel.PanPixels + (panning ? input.GetMouseDelta().x : 0.0f),
			scale, std::max(m_Duration, EditorUI::MinimumTimelineDuration), m_TimelineZoom, m_ViewStartTime);
	}

	{
		const auto frameScale = EditorUI::MakeTimelineScale(timelineMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);
		if (frameScale.Width > 0.0f) m_SecondsPerPixel = frameScale.Span / frameScale.Width;
	}

	if (isRulerHovered && isMouseClicked && !m_IsDraggingItem)
	{
		ClearPreviewVFX();
		m_IsScrubbing = true;
		m_IsPlaying = false;
	}
	if (m_IsScrubbing)
	{
		if (isMouseDown)
		{
			m_CurrentTime = std::max(0.0f, SnapScrubTime(ScreenXToTime(mousePos.x, timelineMin.x, timelineWidth)));
			m_NotifyStartPending = m_CurrentTime == 0.0f;
		}
		else m_IsScrubbing = false;
	}

	// ── 트랙 행: 눈금자 아래에서만 세로로 스크롤한다 ──
	const float curX = TimeToScreenX(m_CurrentTime, timelineMin.x, timelineWidth);
	float rowsEndY = rulerMax.y;
	ImGui::SetCursorScreenPos(ImVec2(areaMin.x, rulerMax.y));
	if (ImGui::BeginChild("##TimelineTrackRows", ImVec2(0.0f, rowsViewHeight), ImGuiChildFlags_None,
		ImGuiWindowFlags_AlwaysVerticalScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		ImDrawList* rowsDraw = ImGui::GetWindowDrawList();
		// 휠: 막대 칸에서는 줌, 이름 칸이나 Alt를 누른 상태에서는 세로 스크롤 (이펙트 타임라인과 같은 규칙)
		const float wheel = input.GetMouseScrollDeltaY();
		if (wheel != 0.0f && ImGui::IsWindowHovered() && (mousePos.x < timelineMin.x || input.IsAltPressed()))
			ImGui::SetScrollY(ImGui::GetScrollY() - wheel * m_TrackHeight * 3.0f);

		float currentY = ImGui::GetCursorScreenPos().y; // 스크롤만큼 위로 밀린 첫 행의 y

		// 1. 베이스 애니메이션 클립 트랙 및 인라인 타이밍 커브
		DrawAnimPoseTrack(rowsDraw, ImVec2(timelineMin.x, currentY), ImVec2(timelineMax.x, currentY + m_TrackHeight), timelineWidth);
		currentY += m_TrackHeight;
		if (m_ShowPoseCurveInline)
			currentY += DrawAnimPoseInlineCurveRow(rowsDraw, ImVec2(timelineMin.x, currentY), timelineWidth);

		// 2. 다중 노티파이 트랙 목록
		for (size_t i = 0; i < m_NotifyTracks.size(); ++i)
		{
			DrawNotifyTrackRow(rowsDraw, static_cast<int>(i), m_NotifyTracks[i], ImVec2(timelineMin.x, currentY), ImVec2(timelineMax.x, currentY + m_TrackHeight), timelineWidth);
			currentY += m_TrackHeight;
		}

		// 2-B. 실수 커브 트랙 목록 (1:1 타임라인 눈금자 동기화)
		for (size_t i = 0; i < m_CurveTracks.size(); ++i)
		{
			currentY += DrawCurveTrackRow(rowsDraw, static_cast<int>(i), m_CurveTracks[i], ImVec2(timelineMin.x, currentY), timelineWidth);
		}

		// 3. 다중 카메라 연출 트랙 목록
		for (size_t i = 0; i < m_CameraTracks.size(); ++i)
		{
			DrawCameraTrackRow(rowsDraw, static_cast<int>(i), m_CameraTracks[i], ImVec2(timelineMin.x, currentY), ImVec2(timelineMax.x, currentY + m_TrackHeight), timelineWidth);
			currentY += m_TrackHeight;
		}

		// 4. 시네마틱 카메라 컷 트랙 목록
		for (size_t i = 0; i < m_CameraCutTracks.size(); ++i)
		{
			DrawCameraCutTrackRow(rowsDraw, static_cast<int>(i), m_CameraCutTracks[i], ImVec2(timelineMin.x, currentY), ImVec2(timelineMax.x, currentY + m_TrackHeight), timelineWidth);
			currentY += m_TrackHeight;
		}

		// 5. 시네마틱 카메라 스플라인 트랙 목록
		for (size_t i = 0; i < m_CameraSplineTracks.size(); ++i)
		{
			DrawCameraSplineTrackRow(rowsDraw, static_cast<int>(i), m_CameraSplineTracks[i], ImVec2(timelineMin.x, currentY), ImVec2(timelineMax.x, currentY + m_TrackHeight), timelineWidth);
			currentY += m_TrackHeight;
		}
		rowsEndY = currentY;

		// 행 영역의 이름 칸 경계선과 재생 헤드 선 (눈금자 높이 부분은 아래에서 고정 영역에 그린다)
		const float viewBottom = rulerMax.y + rowsViewHeight;
		Editor::DrawVerticalSplitterLine(*rowsDraw, headerSplitter, timelineMin.x, rulerMax.y, viewBottom);
		// 종료 정책으로 정한 재생 끝이 편집 범위 안에서 다르면 표시한다.
		const float playbackEnd = GetPlaybackDuration();
		if (m_EndPolicy != Engine::ETimelineEndPolicy::Fixed && playbackEnd < m_Duration)
		{
			const float endX = TimeToScreenX(playbackEnd, timelineMin.x, timelineWidth);
			if (endX >= timelineMin.x && endX <= timelineMax.x)
				rowsDraw->AddLine(ImVec2(endX, rulerMax.y), ImVec2(endX, std::min(rowsEndY, viewBottom)), EditorUI::TimelineEndMarkerColor, 1.5f);
		}
		if (curX >= timelineMin.x && curX <= timelineMax.x)
			rowsDraw->AddLine(ImVec2(curX, rulerMax.y), ImVec2(curX, std::min(rowsEndY, viewBottom)), EditorUI::TimelinePlayheadColor, 2.0f);
	}
	ImGui::EndChild();

	// ── 고정 머리: "트랙" 칸, 눈금자, 재생 헤드 삼각형 ──
	EditorUI::DrawTimelineRuler(*drawList, EditorUI::MakeTimelineScale(rulerMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime), rulerMin.y, rulerMax.y, m_FPS);
	drawList->AddLine(ImVec2(areaMin.x, rulerMax.y), ImVec2(areaMin.x + areaSize.x, rulerMax.y), EditorUI::TimelineRowSeparator);
	Editor::DrawVerticalSplitterLine(*drawList, headerSplitter, timelineMin.x, areaMin.y, rulerMax.y);
	EditorUI::DrawTimelinePlayhead(*drawList, rulerMin, rulerMax, curX);

	const bool isRulerRightClicked = (isRulerHovered && input.IsMouseButtonDown(Engine::EMouseButton::Right));
	const bool isEmptyAreaRightClicked = isOverTimelineArea && mousePos.y > rowsEndY && input.IsMouseButtonDown(Engine::EMouseButton::Right);

	if (isRulerRightClicked || isEmptyAreaRightClicked)
	{
		m_AddTrackTime = std::clamp(ScreenXToTime(mousePos.x, timelineMin.x, timelineWidth), 0.0f, m_Duration);
		ImGui::OpenPopup("##MultiTrackContextMenu");
	}
	if (ImGui::BeginPopup("##MultiTrackContextMenu"))
	{
		if (ImGui::MenuItem((ICON_FA_BURST " " + LOCAL_LABEL("Timeline.AddFXTrack")).c_str()))
		{
			Engine::TimelineNotifyTrack newTrack{};
			newTrack.TrackName = "FX_Track_" + std::to_string(m_NotifyTracks.size() + 1);
			newTrack.Kind = Engine::ETimelineNotifyTrackKind::Effect;   // FX 항목
			m_NotifyTracks.push_back(newTrack);
			m_IsDirty = true;
		}
		if (ImGui::MenuItem((ICON_FA_MUSIC " " + LOCAL_LABEL("Timeline.AddAudioTrack")).c_str()))
		{
			Engine::TimelineNotifyTrack newTrack{};
			newTrack.TrackName = "Audio_Track_" + std::to_string(m_NotifyTracks.size() + 1);
			newTrack.Kind = Engine::ETimelineNotifyTrackKind::Audio;    // 오디오 항목
			m_NotifyTracks.push_back(newTrack);
			m_IsDirty = true;
		}
		if (ImGui::MenuItem((ICON_FA_BELL " " + LOCAL_LABEL("Timeline.AddEventTrack")).c_str()))
		{
			Engine::TimelineNotifyTrack newTrack{};
			newTrack.TrackName = "Event_Track_" + std::to_string(m_NotifyTracks.size() + 1);
			newTrack.Kind = Engine::ETimelineNotifyTrackKind::Event;    // 이벤트 항목
			m_NotifyTracks.push_back(newTrack);
			m_IsDirty = true;
		}
		if (ImGui::MenuItem((ICON_FA_VIDEO " " + LOCAL_LABEL("Timeline.AddCameraShotTrack")).c_str()))
		{
			Engine::TimelineCameraTrack newCam{};
			newCam.TrackName = "Cam_Shot_" + std::to_string(m_CameraTracks.size() + 1);
			newCam.StartTime = m_AddTrackTime;
			newCam.Duration = 0.5f;
			newCam.TargetFOV = 35.0f;
			m_CameraTracks.push_back(newCam);
			m_IsDirty = true;
		}
		if (ImGui::MenuItem((ICON_FA_CLAPPERBOARD " " + LOCAL_LABEL("Timeline.AddCameraCutSection")).c_str()))
		{
			Engine::TimelineCameraCutSection newCut{};
			newCut.TrackName = "Camera_Cut_" + std::to_string(m_CameraCutTracks.size() + 1);
			newCut.StartTime = m_AddTrackTime;
			newCut.EndTime = std::min(m_Duration, m_AddTrackTime + 1.0f);
			newCut.BlendInDuration = 0.2f;
			m_CameraCutTracks.push_back(newCut);
			m_IsDirty = true;
		}
		if (ImGui::MenuItem((ICON_FA_ROUTE " " + LOCAL_LABEL("Timeline.AddCameraSplineSection")).c_str()))
		{
			Engine::TimelineCameraSplineSection newSpline{};
			newSpline.TrackName = "Camera_Spline_" + std::to_string(m_CameraSplineTracks.size() + 1);
			newSpline.StartTime = m_AddTrackTime;
			newSpline.EndTime = std::min(m_Duration, m_AddTrackTime + 1.0f);
			newSpline.BlendInDuration = 0.2f;
			m_CameraSplineTracks.push_back(newSpline);
			m_IsDirty = true;
		}
		if (ImGui::MenuItem((ICON_FA_BEZIER_CURVE " " + LOCAL_LABEL("Timeline.AddCurveTrack")).c_str()))
		{
			Engine::TimelineFloatCurveTrack newCurve{};
			newCurve.TrackName = "Curve_Track_" + std::to_string(m_CurveTracks.size() + 1);
			newCurve.Target = Engine::ETimelineCurveTarget::PlaybackRate;
			newCurve.Curve = Engine::FloatCurve::CreateConstant(1.0f);
			if (m_Duration > 0.01f) newCurve.Curve.AddKey(m_Duration, 1.0f);
			m_CurveTracks.push_back(std::move(newCurve));
			const int addedIdx = static_cast<int>(m_CurveTracks.size()) - 1;
			SetCurveTrackExpanded(addedIdx, true);
			m_Selection = { ETimelineSelectionType::CurveTrack, addedIdx, -1 };
			m_IsDirty = true;
		}

		ImGui::Separator();
		ACTION_MENU_ITEM((ICON_FA_MAXIMIZE " " + LOCAL_LABEL("Action.Timeline.ZoomReset")).c_str(), "Timeline.ZoomReset");
		ImGui::EndPopup();
	}

	ImGui::EndChild();
}

void AnimationTimelinePanel::DrawAnimPoseTrack(ImDrawList* drawList, const ImVec2& trackMin, const ImVec2& trackMax, float timelineWidth)
{
	const ImVec2 headerMin(m_TrackAreaLeft, trackMin.y);
	const ImVec2 headerMax(trackMin.x, trackMax.y);
	const auto scale = EditorUI::MakeTimelineScale(trackMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);
	const bool rowSelected = (m_Selection.Type == ETimelineSelectionType::ClipTiming);
	EditorUI::DrawTimelineRowBackground(*drawList, headerMin.x, scale, trackMin.y, trackMax.y, 0, rowSelected);

	std::string poseHeaderLabel = LOCAL("Timeline.Pose");
	if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::Sections)
		poseHeaderLabel += " [" + LOCAL("Engine::ETimelineWarpMode.Sections") + "]";
	else if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::CustomCurve)
		poseHeaderLabel += " [" + LOCAL("Engine::ETimelineWarpMode.CustomCurve") + "]";

	EditorUI::DrawTimelineRowLabel(*drawList, headerMin.x, headerMax.x, trackMin.y, trackMax.y,
		ICON_FA_PERSON_RUNNING, IM_COL32(200, 210, 225, 255), poseHeaderLabel,
		rowSelected ? EditorUI::TimelineLabelState::Selected : EditorUI::TimelineLabelState::Normal);

	auto& input = Engine::InputManager::Get();
	const auto mousePos = input.GetScreenMousePosition();
	const bool isMouseDown = input.IsMouseButtonPressed(Engine::EMouseButton::Left);
	const bool windowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_None);
	const bool isMouseClicked = windowHovered && input.IsMouseButtonDown(Engine::EMouseButton::Left);

	const bool isHeaderHovered = (mousePos.x >= headerMin.x && mousePos.x <= headerMax.x &&
		mousePos.y >= headerMin.y && mousePos.y <= headerMax.y && windowHovered);
	if (isHeaderHovered && isMouseClicked)
		m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
	if (isHeaderHovered && input.IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
		ToggleInlineCurveView();
	if (isHeaderHovered && input.IsMouseButtonDown(Engine::EMouseButton::Right))
		ImGui::OpenPopup("##PoseHeaderContextMenu");

	if (ImGui::BeginPopup("##PoseHeaderContextMenu"))
	{
		if (ImGui::MenuItem((ICON_FA_PLUS " " + LOCAL_LABEL("Action.Timeline.AddTimingPin")).c_str()))
			AddTimingPinAt(m_CurrentTime);
		if (ImGui::MenuItem((ICON_FA_BEZIER_CURVE " " + LOCAL_LABEL("Action.Timeline.ToggleCurveView")).c_str(), nullptr, m_ShowPoseCurveInline))
			ToggleInlineCurveView();
		if (ImGui::MenuItem((ICON_FA_BEZIER_CURVE " " + LOCAL_LABEL("Action.Timeline.BakeTimingToCurve")).c_str(), nullptr, false,
			m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::Sections && !m_ClipTimingWarp.Pins.empty()))
			BakeClipTimingToCurve();
		ImGui::Separator();
		if (ImGui::MenuItem((ICON_FA_ROTATE_LEFT " " + LOCAL_LABEL("Timeline.ResetClipTiming")).c_str(), nullptr, false,
			m_ClipTimingWarp.Mode != Engine::ETimelineWarpMode::None || !m_ClipTimingWarp.Pins.empty()))
		{
			m_ClipTimingWarp = {};
			m_ShowPoseCurveInline = false;
			m_SelectedPoseCurveKeyIndex = -1;
			m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
			m_IsDirty = true;
		}
		ImGui::EndPopup();
	}

	ImGui::SetCursorScreenPos(trackMin);
	ImGui::InvisibleButton("##AnimPoseTrackHitbox", ImVec2(timelineWidth, m_TrackHeight), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	const bool isTrackHovered = ImGui::IsItemHovered();

	drawList->PushClipRect(trackMin, trackMax, true);
	EditorUI::DrawTimelineGrid(*drawList, scale, trackMin.y, trackMax.y, m_FPS);
	const float inset = EditorUI::GetTimelineBarInset();
	const float playbackDur = std::max(GetPlaybackDuration(), 0.05f);
	const float rawClipLen = GetSelectedClipLength();
	const float clipLen = rawClipLen > 0.0f ? rawClipLen : playbackDur;
	const float barEndT = std::min(m_Duration, std::max(m_Duration, playbackDur));
	const ImVec2 clipMin(scale.ToX(0.0f), trackMin.y + inset);
	const ImVec2 clipMax(std::max(clipMin.x + 1.0f, scale.ToX(barEndT)), trackMax.y - inset);
	EditorUI::DrawTimelineBar(*drawList, clipMin, clipMax, IM_COL32(45, 95, 160, 220), rowSelected && m_Selection.ItemIndex < 0, false);

	// 속도 비율 히트맵 오버레이 (감속=청록, 가속=주황)
	const auto speedColor = [](float speedRatio) -> ImU32
	{
		if (speedRatio < 0.92f) return IM_COL32(35, 130, 215, 145);
		if (speedRatio > 1.08f) return IM_COL32(225, 110, 35, 155);
		return IM_COL32(45, 95, 160, 0);
	};

	if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::Sections && !m_ClipTimingWarp.Pins.empty())
	{
		std::vector<std::pair<float, float>> anchors;
		anchors.reserve(m_ClipTimingWarp.Pins.size() + 2);
		anchors.emplace_back(0.0f, 0.0f);
		for (const auto& pin : m_ClipTimingWarp.Pins)
		{
			if (pin.TimelineTime > anchors.back().first + 1e-4f)
				anchors.emplace_back(pin.TimelineTime, pin.ClipTime);
		}
		if (playbackDur > anchors.back().first + 1e-4f)
			anchors.emplace_back(playbackDur, clipLen);

		for (size_t seg = 0; seg + 1 < anchors.size(); ++seg)
		{
			const float t0 = anchors[seg].first;
			const float t1 = anchors[seg + 1].first;
			const float c0 = anchors[seg].second;
			const float c1 = anchors[seg + 1].second;
			const float dtSeg = std::max(t1 - t0, 1e-4f);
			const float normRate = ((c1 - c0) / std::max(clipLen, 1e-4f)) / (dtSeg / playbackDur);
			const ImU32 tint = speedColor(std::abs(normRate));
			const float sx0 = scale.ToX(t0);
			const float sx1 = scale.ToX(t1);
			if ((tint & IM_COL32_A_MASK) != 0 && sx1 > sx0 + 1.0f)
				drawList->AddRectFilled(ImVec2(sx0, clipMin.y + 1.0f), ImVec2(sx1, clipMax.y - 1.0f), tint, 2.0f);
			if (sx1 - sx0 > 46.0f && std::abs(normRate - 1.0f) > 0.06f)
			{
				char rateBuf[24];
				snprintf(rateBuf, sizeof(rateBuf), "%.2fx", normRate);
				const ImVec2 badgeSize = ImGui::CalcTextSize(rateBuf);
				drawList->AddText(ImVec2(0.5f * (sx0 + sx1 - badgeSize.x), clipMin.y + (clipMax.y - clipMin.y - badgeSize.y) * 0.5f),
					IM_COL32(255, 245, 210, 225), rateBuf);
			}
		}
	}
	else if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::CustomCurve && !m_ClipTimingWarp.CustomCurve.IsEmpty())
	{
		constexpr int kHeatSlices = 24;
		for (int s = 0; s < kHeatSlices; ++s)
		{
			const float t0 = playbackDur * (static_cast<float>(s) / static_cast<float>(kHeatSlices));
			const float t1 = playbackDur * (static_cast<float>(s + 1) / static_cast<float>(kHeatSlices));
			const float c0 = Engine::EvaluateClipSampleTime(m_ClipTimingWarp, t0, playbackDur, clipLen);
			const float c1 = Engine::EvaluateClipSampleTime(m_ClipTimingWarp, t1, playbackDur, clipLen);
			const float normRate = ((c1 - c0) / std::max(clipLen, 1e-4f)) / (std::max(t1 - t0, 1e-4f) / playbackDur);
			const ImU32 tint = speedColor(std::abs(normRate));
			if ((tint & IM_COL32_A_MASK) != 0)
				drawList->AddRectFilled(ImVec2(scale.ToX(t0), clipMin.y + 1.0f), ImVec2(scale.ToX(t1), clipMax.y - 1.0f), tint);
		}
	}

	const float textY = trackMin.y + (m_TrackHeight - ImGui::GetFontSize()) * 0.5f;
	const std::string clipLabel = !m_CurrentClipName.empty() ? m_CurrentClipName
		: LOCAL(m_TargetModel.Get() ? "Timeline.NoEmbeddedAnimation" : "Timeline.NoModel");
	drawList->AddText(ImVec2(std::max(trackMin.x + 8.0f, clipMin.x + 12.0f), textY), IM_COL32(255, 255, 255, 255), clipLabel.c_str());

	// 구간 타이밍 핀 렌더링 및 드래그 (노티파이 리플 연동 지원)
	int hoveredPinIdx = -1;
	if (m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::Sections)
	{
		const float pinHalf = EditorUI::GetTimelineMarkerHalfSize();
		const float centerY = (trackMin.y + trackMax.y) * 0.5f;
		for (int pIdx = 0; pIdx < static_cast<int>(m_ClipTimingWarp.Pins.size()); ++pIdx)
		{
			const auto& pin = m_ClipTimingWarp.Pins[pIdx];
			const float pinX = scale.ToX(pin.TimelineTime);
			if (pinX < trackMin.x - 12.0f || pinX > trackMax.x + 12.0f) continue;

			const bool isPinHovered = isTrackHovered && std::abs(mousePos.x - pinX) <= pinHalf + 3.0f &&
				mousePos.y >= trackMin.y && mousePos.y <= trackMax.y;
			if (isPinHovered) hoveredPinIdx = pIdx;
			const bool isPinSelected = (m_Selection.Type == ETimelineSelectionType::ClipTiming && m_Selection.ItemIndex == pIdx);

			if (isPinHovered && isMouseClicked)
			{
				m_Selection = { ETimelineSelectionType::ClipTiming, 0, pIdx };
				m_IsDraggingItem = true;
				m_ItemDragMode = ETimelineItemDrag::Move;
				m_DragTimeOffset = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth) - pin.TimelineTime;
			}
			if (m_IsDraggingItem && isPinSelected && isMouseDown)
			{
				const float rawTarget = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth) - m_DragTimeOffset;
				MoveTimingPinWithRipple(pIdx, SnapItemTime(rawTarget));
			}

			drawList->AddLine(ImVec2(pinX, clipMin.y), ImVec2(pinX, clipMax.y),
				isPinSelected ? IM_COL32(255, 240, 120, 255) : IM_COL32(140, 225, 255, 215), isPinSelected ? 2.2f : 1.5f);
			EditorUI::DrawTimelineMarker(*drawList, ImVec2(pinX, centerY),
				isPinSelected ? IM_COL32(255, 220, 75, 255) : IM_COL32(85, 205, 255, 245), isPinSelected);

			if (isPinHovered)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
				ImGui::BeginTooltip();
				ImGui::TextUnformatted(LOCAL_FMT("Timeline.TimingPinTooltip", pin.TimelineTime, pin.ClipTime).c_str());
				ImGui::EndTooltip();
			}
		}
	}

	drawList->PopClipRect();

	if (!isMouseDown && m_Selection.Type == ETimelineSelectionType::ClipTiming && m_IsDraggingItem)
	{
		m_IsDraggingItem = false;
		m_DragTimeOffset = 0.0f;
	}

	if (isTrackHovered && hoveredPinIdx < 0 && isMouseClicked)
	{
		m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
		m_IsDraggingItem = false;
	}
	if (isTrackHovered && hoveredPinIdx < 0 && input.IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
	{
		AddTimingPinAt(SnapItemTime(ScreenXToTime(mousePos.x, trackMin.x, timelineWidth)));
	}
	if (isTrackHovered && input.IsMouseButtonDown(Engine::EMouseButton::Right))
	{
		m_AddTrackTime = std::clamp(ScreenXToTime(mousePos.x, trackMin.x, timelineWidth), 0.0f, m_Duration);
		if (hoveredPinIdx >= 0) m_Selection = { ETimelineSelectionType::ClipTiming, 0, hoveredPinIdx };
		ImGui::OpenPopup("##PoseBodyContextMenu");
	}
	if (ImGui::BeginPopup("##PoseBodyContextMenu"))
	{
		if (ImGui::MenuItem((ICON_FA_PLUS " " + LOCAL_LABEL("Timeline.AddTimingPinHere")).c_str()))
			AddTimingPinAt(m_AddTrackTime);
		if (ImGui::MenuItem((ICON_FA_BEZIER_CURVE " " + LOCAL_LABEL("Action.Timeline.ToggleCurveView")).c_str(), nullptr, m_ShowPoseCurveInline))
			ToggleInlineCurveView();
		if (ImGui::MenuItem((ICON_FA_BEZIER_CURVE " " + LOCAL_LABEL("Action.Timeline.BakeTimingToCurve")).c_str(), nullptr, false,
			m_ClipTimingWarp.Mode == Engine::ETimelineWarpMode::Sections && !m_ClipTimingWarp.Pins.empty()))
			BakeClipTimingToCurve();
		if (m_Selection.Type == ETimelineSelectionType::ClipTiming && m_Selection.ItemIndex >= 0 &&
			m_Selection.ItemIndex < static_cast<int>(m_ClipTimingWarp.Pins.size()))
		{
			ImGui::Separator();
			if (ImGui::MenuItem((ICON_FA_TRASH " " + LOCAL_LABEL("Timeline.DeleteTimingPin")).c_str()))
				DeleteSelected();
		}
		ImGui::EndPopup();
	}
}

float AnimationTimelinePanel::DrawAnimPoseInlineCurveRow(ImDrawList* drawList, const ImVec2& trackMin, float timelineWidth)
{
	constexpr float kInlineCurveHeight = 124.0f;
	const ImVec2 trackMax(trackMin.x + timelineWidth, trackMin.y + kInlineCurveHeight);
	const ImVec2 headerMin(m_TrackAreaLeft, trackMin.y);
	const ImVec2 headerMax(trackMin.x, trackMax.y);
	const auto scale = EditorUI::MakeTimelineScale(trackMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);

	drawList->AddRectFilled(headerMin, headerMax, EditorUI::TimelineHeaderBackground);
	drawList->AddLine(ImVec2(headerMin.x, trackMax.y), ImVec2(trackMax.x, trackMax.y), EditorUI::TimelineRowSeparator);
	EditorUI::DrawTimelineRowLabel(*drawList, headerMin.x, headerMax.x, trackMin.y, trackMin.y + m_TrackHeight,
		ICON_FA_BEZIER_CURVE, IM_COL32(95, 205, 255, 255), LOCAL("Timeline.PoseTimingCurve"),
		m_Selection.Type == ETimelineSelectionType::ClipTiming ? EditorUI::TimelineLabelState::Selected : EditorUI::TimelineLabelState::Normal);

	if (m_ClipTimingWarp.CustomCurve.IsEmpty())
		m_ClipTimingWarp.CustomCurve = Engine::FloatCurve::CreateLinear(0.0f, 1.0f);

	EditorUI::CurveCanvasOptions opts{};
	opts.ExternalTimelineScale = scale;
	opts.KeyTimeScale = std::max(GetPlaybackDuration(), 0.05f);
	opts.TimelineFps = m_FPS;
	opts.PlayheadTimelineTime = m_CurrentTime;
	opts.ClampKeyTimeToDomain = true;
	opts.DomainTimeMin = 0.0f;
	opts.DomainTimeMax = 1.0f;
	opts.ClampKeyValue = !m_ClipTimingWarp.AllowReverse;
	opts.ClampValueMin = 0.0f;
	opts.ClampValueMax = 1.0f;
	opts.FixedRange = EditorUI::CurveCanvasAxisRange{
		0.0f, 1.0f,
		m_ClipTimingWarp.AllowReverse ? -0.25f : 0.0f,
		m_ClipTimingWarp.AllowReverse ? 1.25f : 1.0f
	};
	opts.LineColor = IM_COL32(95, 205, 255, 255);
	opts.FillColor = IM_COL32(75, 175, 235, 32);

	ImGui::SetCursorScreenPos(trackMin);
	if (EditorUI::DrawCurveCanvas("##PoseTimingInlineCurve", m_ClipTimingWarp.CustomCurve, m_SelectedPoseCurveKeyIndex,
		ImVec2(timelineWidth, kInlineCurveHeight), opts))
	{
		m_ClipTimingWarp.Mode = Engine::ETimelineWarpMode::CustomCurve;
		Engine::NormalizeClipTimingWarp(m_ClipTimingWarp, GetPlaybackDuration(), GetSelectedClipLength());
		m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
		m_IsDirty = true;
	}
	return kInlineCurveHeight;
}

void AnimationTimelinePanel::AddNotifyAt(int trackIdx, Engine::EAnimNotifyType type, float time)
{
	auto& notifies = m_NotifyTracks[trackIdx].Notifies;
	Engine::AnimNotifyData notify{};
	notify.TriggerTime = std::clamp(time, 0.0f, m_Duration);
	notify.Type = type;
	switch (type)
	{
	case Engine::EAnimNotifyType::Particle: notify.Name = "Particle"; notify.BurstCount = 0; break;
	case Engine::EAnimNotifyType::Sound: notify.Name = "Sound_Cue"; break;
	case Engine::EAnimNotifyType::CustomEvent: notify.Name = "Gameplay_Event"; break;
	case Engine::EAnimNotifyType::AnimatorLayer: notify.Name = "Layer_Play"; notify.Duration = std::min(1.0f, std::max(0.0f, m_Duration - notify.TriggerTime)); break;
	case Engine::EAnimNotifyType::Hitstop: notify.Name = "Hitstop"; notify.Duration = 0.08f; break;
	case Engine::EAnimNotifyType::CameraShake: notify.Name = "Camera_Shake"; notify.Duration = 0.25f; break;
	case Engine::EAnimNotifyType::MeshToParticles: notify.Name = "Mesh_To_Particles"; notify.Duration = std::min(1.0f, std::max(0.0f, m_Duration - notify.TriggerTime)); break;
	default: notify.Name = "VFX_Slash"; notify.AttachToSocket = true; break;
	}
	notifies.push_back(notify);
	m_Selection = { ETimelineSelectionType::NotifyMarker, trackIdx, static_cast<int>(notifies.size()) - 1 };
	m_IsDirty = true;
}

void AnimationTimelinePanel::DrawNotifyTrackRow(ImDrawList* drawList, int trackIdx, Engine::TimelineNotifyTrack& track, const ImVec2& trackMin, const ImVec2& trackMax, float timelineWidth)
{
	const ImVec2 headerMin(m_TrackAreaLeft, trackMin.y);
	const ImVec2 headerMax(trackMin.x, trackMax.y);
	const auto scale = EditorUI::MakeTimelineScale(trackMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);
	const bool rowSelected = m_Selection.Type == ETimelineSelectionType::NotifyMarker && m_Selection.TrackIndex == trackIdx;
	EditorUI::DrawTimelineRowBackground(*drawList, headerMin.x, scale, trackMin.y, trackMax.y, static_cast<std::size_t>(trackIdx) + 1, rowSelected);

	const float headerCenterY = (headerMin.y + headerMax.y) * 0.5f;
	auto& input = Engine::InputManager::Get();
	const auto mousePos = input.GetScreenMousePosition();
	const bool isMouseDown = input.IsMouseButtonPressed(Engine::EMouseButton::Left);
	const bool windowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_None);
	const bool isMouseClicked = windowHovered && input.IsMouseButtonDown(Engine::EMouseButton::Left);

	// 트랙 종류 아이콘 하나만 표시한다. 음소거는 우클릭 메뉴에서 바꾸고, 음소거 상태는 흐린 색으로 나타낸다.
	const auto trackVisual = GetNotifyTrackVisual(track);
	const auto labelState = rowSelected ? EditorUI::TimelineLabelState::Selected
		: (track.IsMuted ? EditorUI::TimelineLabelState::Disabled : EditorUI::TimelineLabelState::Normal);
	EditorUI::DrawTimelineRowLabel(*drawList, headerMin.x, headerMax.x, headerMin.y, headerMax.y, trackVisual.Icon, trackVisual.Color, track.TrackName, labelState);

	if (m_RenamingTrackIndex == trackIdx)
	{
		// 입력창 글자가 표시 중인 이름과 같은 위치에서 시작하도록 프레임 안쪽 여백만큼 당긴다.
		const float nameX = headerMin.x + EditorUI::GetTimelineLabelTextOffset() - ImGui::GetStyle().FramePadding.x;
		ImGui::SetCursorScreenPos(ImVec2(nameX, headerCenterY - ImGui::GetFrameHeight() * 0.5f));
		ImGui::SetNextItemWidth(std::max(40.0f, headerMax.x - nameX - 4.0f));
		if (ImGui::InputText("##RenameTrack", m_RenameBuf, sizeof(m_RenameBuf), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
		{
			track.TrackName = m_RenameBuf;
			m_RenamingTrackIndex = -1;
			m_IsDirty = true;
		}
		if (!ImGui::IsItemActive() && isMouseClicked) m_RenamingTrackIndex = -1;
	}

	const bool isHeaderHovered = (mousePos.x >= headerMin.x && mousePos.x <= headerMax.x && mousePos.y >= headerMin.y && mousePos.y <= headerMax.y && windowHovered);
	if (isHeaderHovered && input.IsMouseButtonDown(Engine::EMouseButton::Right))
	{
		ImGui::OpenPopup(("##HeaderPopup_" + std::to_string(trackIdx)).c_str());
	}
	if (ImGui::BeginPopup(("##HeaderPopup_" + std::to_string(trackIdx)).c_str()))
	{
		if (ImGui::MenuItem((ICON_FA_PEN " " + LOCAL_LABEL("EditorCommon.Rename")).c_str()))
		{
			m_RenamingTrackIndex = trackIdx;
			snprintf(m_RenameBuf, sizeof(m_RenameBuf), "%s", track.TrackName.c_str());
		}
		const char* muteMenuKey = track.IsMuted ? "Timeline.UnmuteTrack" : "Timeline.MuteTrack";
		const char* muteMenuIcon = track.IsMuted ? ICON_FA_VOLUME_HIGH : ICON_FA_VOLUME_XMARK;
		const std::string muteMenuLabel = std::string(muteMenuIcon) + " " + LOCAL(muteMenuKey) + "###ToggleTrackMute";
		if (ImGui::MenuItem(muteMenuLabel.c_str()))
		{
			track.IsMuted = !track.IsMuted;
			m_IsDirty = true;
		}
		if (ImGui::MenuItem((ICON_FA_COPY " " + LOCAL_LABEL("Timeline.DuplicateTrack")).c_str()))
		{
			Engine::TimelineNotifyTrack copyTrack = track;
			copyTrack.TrackName += "_Copy";
			m_NotifyTracks.push_back(copyTrack);
			m_IsDirty = true;
			ImGui::EndPopup();
			return;
		}
		ImGui::Separator();
		if (ImGui::MenuItem((ICON_FA_TRASH " " + LOCAL_LABEL("EditorCommon.Delete")).c_str()))
		{
			m_NotifyTracks.erase(m_NotifyTracks.begin() + trackIdx);
			m_Selection = {};
			m_IsDirty = true;
			ImGui::EndPopup();
			return;
		}
		ImGui::EndPopup();
	}

	ImGui::SetCursorScreenPos(trackMin);
	const std::string trackHitboxId = "##NotifyTrackHitbox_" + std::to_string(trackIdx);
	ImGui::InvisibleButton(trackHitboxId.c_str(), ImVec2(timelineWidth, m_TrackHeight), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	const bool isTrackHovered = ImGui::IsItemHovered();

	drawList->PushClipRect(trackMin, trackMax, true);
	EditorUI::DrawTimelineGrid(*drawList, scale, trackMin.y, trackMax.y, m_FPS);
	const float centerY = (trackMin.y + trackMax.y) * 0.5f;
	const float markerHalfSize = EditorUI::GetTimelineMarkerHalfSize(); // 마우스 판정과 그리기 크기를 일치시킨다
	if (!isMouseDown)
	{
		m_IsDraggingItem = false;
		m_DragTimeOffset = 0.0f;
		m_ItemDragMode = ETimelineItemDrag::Move;
	}

	bool anyMarkerHovered = false;
	int hoveredNotifyIndex = -1;
	const float edgeHalfWidth = ImGui::GetFontSize() * 0.4f; // 이펙트 타임라인의 끝점 판정 폭과 같다
	const float barInset = EditorUI::GetTimelineBarInset();
	for (size_t nIdx = 0; nIdx < track.Notifies.size(); ++nIdx)
	{
		auto& notify = track.Notifies[nIdx];
		const bool isStateNotify = (notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX || notify.Type == Engine::EAnimNotifyType::AnimatorLayer ||
			notify.Type == Engine::EAnimNotifyType::Hitstop || notify.Type == Engine::EAnimNotifyType::CameraShake ||
			notify.Type == Engine::EAnimNotifyType::MeshToParticles) && notify.Duration > 0.0f;
		const float markerX = TimeToScreenX(notify.TriggerTime, trackMin.x, timelineWidth);
		const float endX = isStateNotify ? TimeToScreenX(notify.TriggerTime + notify.Duration, trackMin.x, timelineWidth) : markerX;
		if (endX < trackMin.x - 15.0f || markerX > trackMin.x + timelineWidth + 15.0f) continue;

		// 판정 우선순위: 끝점(길이 조절) → 다이아몬드 → 막대 몸통. 몸통과 다이아몬드는 전체 이동이다.
		const bool inBarRows = isTrackHovered && mousePos.y >= trackMin.y + barInset && mousePos.y <= trackMax.y - barInset;
		const bool isEndHovered = isStateNotify && inBarRows && std::abs(mousePos.x - endX) <= edgeHalfWidth;
		const bool isDiamondHovered = isTrackHovered && std::abs(mousePos.x - markerX) <= markerHalfSize + 2.5f && std::abs(mousePos.y - centerY) <= markerHalfSize + 2.5f;
		const bool isBarHovered = isStateNotify && inBarRows && mousePos.x >= markerX && mousePos.x <= endX;
		const bool isMarkerHovered = isEndHovered || isDiamondHovered || isBarHovered;
		if (isMarkerHovered) { anyMarkerHovered = true; hoveredNotifyIndex = static_cast<int>(nIdx); }
		const bool isSelected = (m_Selection.Type == ETimelineSelectionType::NotifyMarker && m_Selection.TrackIndex == trackIdx && m_Selection.ItemIndex == static_cast<int>(nIdx));

		if (isMarkerHovered && input.IsMouseButtonDoubleClicked(Engine::EMouseButton::Left) && CanOpenNotifyEffectAsset(notify))
		{
			m_Selection = { ETimelineSelectionType::NotifyMarker, trackIdx, static_cast<int>(nIdx) };
			m_IsDraggingItem = false;
			(void)TryOpenNotifyEffectEditor(notify);
		}
		else if (isMarkerHovered && isMouseClicked)
		{
			m_Selection = { ETimelineSelectionType::NotifyMarker, trackIdx, static_cast<int>(nIdx) };
			m_IsDraggingItem = true;
			m_ItemDragMode = isEndHovered ? ETimelineItemDrag::ResizeEnd : ETimelineItemDrag::Move;
			const float clickTime = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth);
			m_DragTimeOffset = clickTime - (isEndHovered ? notify.TriggerTime + notify.Duration : notify.TriggerTime);
		}

		const bool isResizing = m_IsDraggingItem && isSelected && m_ItemDragMode == ETimelineItemDrag::ResizeEnd;
		if (m_IsDraggingItem && isSelected && isMouseDown)
		{
			const float target = SnapItemTime(ScreenXToTime(mousePos.x, trackMin.x, timelineWidth) - m_DragTimeOffset);
			if (isResizing && isStateNotify)
			{
				const float maxDuration = std::max(EditorUI::MinimumTimelineDuration, m_Duration - notify.TriggerTime);
				notify.Duration = std::clamp(target - notify.TriggerTime, EditorUI::MinimumTimelineDuration, maxDuration);
			}
			else
			{
				// 지속형은 끝이 클립 밖으로 나가지 않도록 길이만큼 이동 범위를 줄인다.
				const float occupied = isStateNotify ? notify.Duration : 0.0f;
				notify.TriggerTime = std::clamp(target, 0.0f, std::max(0.0f, m_Duration - occupied));
			}
			m_IsDirty = true;
		}
		if (isEndHovered || isResizing) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

		ImU32 markerColor = IM_COL32(255, 160, 40, 240);
		if (notify.Type == Engine::EAnimNotifyType::Sound) markerColor = IM_COL32(60, 200, 240, 240);
		else if (notify.Type == Engine::EAnimNotifyType::CustomEvent) markerColor = IM_COL32(190, 100, 255, 240);
		else if (notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX) markerColor = IM_COL32(255, 60, 140, 240);
		else if (notify.Type == Engine::EAnimNotifyType::AnimatorLayer) markerColor = IM_COL32(90, 220, 120, 240);
		else if (notify.Type == Engine::EAnimNotifyType::Hitstop) markerColor = IM_COL32(235, 70, 70, 240);
		else if (notify.Type == Engine::EAnimNotifyType::CameraShake) markerColor = IM_COL32(240, 220, 70, 240);
		else if (notify.Type == Engine::EAnimNotifyType::MeshToParticles) markerColor = IM_COL32(120, 210, 90, 240);

		if (isStateNotify)
		{
			// 유지 구간은 마커 색의 반투명 막대로 그리고, 조절 가능한 끝점에만 핸들을 표시한다.
			const ImVec2 barMin(markerX, trackMin.y + barInset);
			const ImVec2 barMax(std::max(markerX + 1.0f, endX), trackMax.y - barInset);
			const ImU32 barColor = (markerColor & ~IM_COL32_A_MASK) | (static_cast<ImU32>(isSelected ? 150 : 95) << IM_COL32_A_SHIFT);
			EditorUI::DrawTimelineBar(*drawList, barMin, barMax, barColor, isSelected, false);
			if (isSelected || isEndHovered)
				drawList->AddLine(ImVec2(barMax.x - 2.0f, barMin.y), ImVec2(barMax.x - 2.0f, barMax.y), IM_COL32_WHITE, 2.0f);
		}
		EditorUI::DrawTimelineMarker(*drawList, ImVec2(markerX, centerY), markerColor, isSelected);

		if (isMarkerHovered)
		{
			ImGui::BeginTooltip();
			ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "[%s]", notify.Name.c_str());
			ImGui::Text(LOCAL_CSTR("Timeline.MarkerTimeSocket"), notify.TriggerTime, notify.SocketBoneName.empty() ? LOCAL_CSTR("Timeline.Root") : notify.SocketBoneName.c_str());
			if (isStateNotify)
				ImGui::TextUnformatted(LOCAL_FMT("Timeline.MarkerDuration", notify.Duration).c_str());
			if (notify.Type == Engine::EAnimNotifyType::Sound && !notify.SoundPath.empty())
			{
				ImGui::TextDisabled(LOCAL_CSTR("Timeline.Sound"), Engine::Unicode::WideToUtf8(std::filesystem::path(Engine::Unicode::Utf8ToWide(notify.SoundPath)).filename().wstring()).c_str());
			}
			else if (notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX && !notify.VFXPath.empty())
			{
				const auto vfxPath = std::filesystem::path(Engine::Unicode::Utf8ToWide(notify.VFXPath));
				const auto vfxName = Engine::Unicode::WideToUtf8(vfxPath.filename().wstring());
				ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.7f, 1.0f), "%s", LOCAL_FMT("Timeline.VFXFile", vfxName).c_str());
			}
			else if ((notify.Type == Engine::EAnimNotifyType::Particle && !notify.ParticleEffectPath.empty()) ||
				(notify.Type == Engine::EAnimNotifyType::MeshToParticles && !notify.MeshParticleEffectPath.empty()))
			{
				const auto& fxRaw = notify.Type == Engine::EAnimNotifyType::Particle ? notify.ParticleEffectPath : notify.MeshParticleEffectPath;
				const auto fxName = Engine::Unicode::WideToUtf8(Engine::Utf8ToPath(fxRaw).filename().wstring());
				ImGui::TextColored(ImVec4(0.55f, 0.9f, 0.55f, 1.0f), "%s", fxName.c_str());
			}
			if (CanOpenNotifyEffectAsset(notify))
				ImGui::TextDisabled("%s", LOCAL_CSTR("Timeline.DoubleClickOpenEffect"));
			ImGui::EndTooltip();
		}
	}
	drawList->PopClipRect();

	if (isTrackHovered && !anyMarkerHovered && isMouseClicked)
	{
		m_IsDraggingItem = false;
		m_DragTimeOffset = 0.0f;
		m_Selection = {};
	}

	if (isTrackHovered && !anyMarkerHovered && input.IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
	{
		AddNotifyAt(trackIdx, GetNotifyTrackVisual(track).DefaultType, ScreenXToTime(mousePos.x, trackMin.x, timelineWidth));
	}

	// 19-5절: 우클릭은 컨텍스트 메뉴. 마커 위에서 열면 그 마커를 선택하고 항목 명령도 보여준다.
	const std::string bodyPopupId = "##BodyPopup_" + std::to_string(trackIdx);
	if (isTrackHovered && input.IsMouseButtonDown(Engine::EMouseButton::Right))
	{
		m_AddTrackTime = std::clamp(ScreenXToTime(mousePos.x, trackMin.x, timelineWidth), 0.0f, m_Duration);
		m_NotifyContextOnItem = hoveredNotifyIndex >= 0;
		if (m_NotifyContextOnItem) m_Selection = { ETimelineSelectionType::NotifyMarker, trackIdx, hoveredNotifyIndex };
		ImGui::OpenPopup(bodyPopupId.c_str());
	}
	if (ImGui::BeginPopup(bodyPopupId.c_str()))
	{
		if (ImGui::MenuItem((ICON_FA_WAND_MAGIC_SPARKLES " " + LOCAL_LABEL("Timeline.AddVFXNotify")).c_str())) AddNotifyAt(trackIdx, Engine::EAnimNotifyType::SpawnCompositeVFX, m_AddTrackTime);
		if (ImGui::MenuItem((ICON_FA_BURST " " + LOCAL_LABEL("Timeline.AddParticleNotify")).c_str())) AddNotifyAt(trackIdx, Engine::EAnimNotifyType::Particle, m_AddTrackTime);
		if (ImGui::MenuItem((ICON_FA_MUSIC " " + LOCAL_LABEL("Timeline.AddSoundNotify")).c_str())) AddNotifyAt(trackIdx, Engine::EAnimNotifyType::Sound, m_AddTrackTime);
		if (ImGui::MenuItem((ICON_FA_BELL " " + LOCAL_LABEL("Timeline.AddEventNotify")).c_str())) AddNotifyAt(trackIdx, Engine::EAnimNotifyType::CustomEvent, m_AddTrackTime);
		if (ImGui::MenuItem((ICON_FA_LAYER_GROUP " " + LOCAL_LABEL("Timeline.AddLayerNotify")).c_str())) AddNotifyAt(trackIdx, Engine::EAnimNotifyType::AnimatorLayer, m_AddTrackTime);
		if (ImGui::MenuItem((ICON_FA_HOURGLASS_HALF " " + LOCAL_LABEL("Timeline.AddHitstopNotify")).c_str())) AddNotifyAt(trackIdx, Engine::EAnimNotifyType::Hitstop, m_AddTrackTime);
		if (ImGui::MenuItem((ICON_FA_VIDEO " " + LOCAL_LABEL("Timeline.AddCameraShakeNotify")).c_str())) AddNotifyAt(trackIdx, Engine::EAnimNotifyType::CameraShake, m_AddTrackTime);
		if (ImGui::MenuItem((ICON_FA_CUBE " " + LOCAL_LABEL("Timeline.AddMeshToParticlesNotify")).c_str())) AddNotifyAt(trackIdx, Engine::EAnimNotifyType::MeshToParticles, m_AddTrackTime);
		if (m_NotifyContextOnItem)
		{
			auto* selected = GetSelectedNotify();
			ImGui::Separator();
			if (selected && (selected->Type == Engine::EAnimNotifyType::SpawnCompositeVFX ||
				selected->Type == Engine::EAnimNotifyType::Particle || selected->Type == Engine::EAnimNotifyType::MeshToParticles))
			{
				if (ImGui::MenuItem((ICON_FA_ARROW_UP_RIGHT_FROM_SQUARE " " + LOCAL_LABEL("Timeline.OpenEffectEditor")).c_str(),
					nullptr, false, CanOpenNotifyEffectAsset(*selected)))
					(void)TryOpenNotifyEffectEditor(*selected);
			}
			if (ImGui::MenuItem((ICON_FA_PLAY " " + LOCAL_LABEL("Timeline.TriggerTest")).c_str(), nullptr, false, selected != nullptr) && selected) TriggerNotify(*selected, true);
			if (ImGui::MenuItem((ICON_FA_TRASH " " + LOCAL_LABEL("Timeline.DeleteNotify")).c_str(), nullptr, false, CanDeleteSelected())) DeleteSelected();
		}
		ImGui::EndPopup();
	}
}

float AnimationTimelinePanel::DrawCurveTrackRow(ImDrawList* drawList, int curveIdx, Engine::TimelineFloatCurveTrack& curveTrack, const ImVec2& trackMin, float timelineWidth)
{
	const bool expanded = IsCurveTrackExpanded(curveIdx);
	const ImVec2 stripMax(trackMin.x + timelineWidth, trackMin.y + m_TrackHeight);
	const ImVec2 headerMin(m_TrackAreaLeft, trackMin.y);
	const ImVec2 headerMax(trackMin.x, stripMax.y);
	const auto scale = EditorUI::MakeTimelineScale(trackMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);
	const bool rowSelected = (m_Selection.Type == ETimelineSelectionType::CurveTrack && m_Selection.TrackIndex == curveIdx);
	const std::size_t rowOrder = m_NotifyTracks.size() + static_cast<std::size_t>(curveIdx) + 1;
	EditorUI::DrawTimelineRowBackground(*drawList, headerMin.x, scale, trackMin.y, stripMax.y, rowOrder, rowSelected);

	const auto labelState = rowSelected ? EditorUI::TimelineLabelState::Selected
		: (curveTrack.IsMuted ? EditorUI::TimelineLabelState::Disabled : EditorUI::TimelineLabelState::Normal);
	EditorUI::DrawTimelineRowLabel(*drawList, headerMin.x, headerMax.x, headerMin.y, headerMax.y,
		ICON_FA_BEZIER_CURVE, IM_COL32(255, 200, 85, 255), curveTrack.TrackName, labelState);

	auto& input = Engine::InputManager::Get();
	const auto mousePos = input.GetScreenMousePosition();
	const bool windowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_None);
	const bool isMouseClicked = windowHovered && input.IsMouseButtonDown(Engine::EMouseButton::Left);
	const float headerCenterY = (headerMin.y + headerMax.y) * 0.5f;

	if (m_RenamingCurveTrackIndex == curveIdx)
	{
		const float nameX = headerMin.x + EditorUI::GetTimelineLabelTextOffset() - ImGui::GetStyle().FramePadding.x;
		ImGui::SetCursorScreenPos(ImVec2(nameX, headerCenterY - ImGui::GetFrameHeight() * 0.5f));
		ImGui::SetNextItemWidth(std::max(40.0f, headerMax.x - nameX - 4.0f));
		if (ImGui::InputText(("##RenameCurveTrack_" + std::to_string(curveIdx)).c_str(), m_RenameBuf, sizeof(m_RenameBuf),
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
		{
			curveTrack.TrackName = m_RenameBuf;
			m_RenamingCurveTrackIndex = -1;
			m_IsDirty = true;
		}
		if (!ImGui::IsItemActive() && isMouseClicked) m_RenamingCurveTrackIndex = -1;
	}

	const bool isHeaderHovered = (mousePos.x >= headerMin.x && mousePos.x <= headerMax.x &&
		mousePos.y >= headerMin.y && mousePos.y <= headerMax.y && windowHovered);
	if (isHeaderHovered && isMouseClicked && m_RenamingCurveTrackIndex != curveIdx)
		m_Selection = { ETimelineSelectionType::CurveTrack, curveIdx, -1 };
	if (isHeaderHovered && input.IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
		SetCurveTrackExpanded(curveIdx, !expanded);
	if (isHeaderHovered && input.IsMouseButtonDown(Engine::EMouseButton::Right))
		ImGui::OpenPopup(("##CurveHeaderPopup_" + std::to_string(curveIdx)).c_str());

	if (ImGui::BeginPopup(("##CurveHeaderPopup_" + std::to_string(curveIdx)).c_str()))
	{
		if (ImGui::MenuItem((ICON_FA_BEZIER_CURVE " " + LOCAL_LABEL("Action.Timeline.ToggleCurveView")).c_str(), nullptr, expanded))
			SetCurveTrackExpanded(curveIdx, !expanded);
		if (ImGui::MenuItem((ICON_FA_PEN " " + LOCAL_LABEL("EditorCommon.Rename")).c_str()))
		{
			m_RenamingCurveTrackIndex = curveIdx;
			snprintf(m_RenameBuf, sizeof(m_RenameBuf), "%s", curveTrack.TrackName.c_str());
		}
		const char* muteKey = curveTrack.IsMuted ? "Timeline.UnmuteTrack" : "Timeline.MuteTrack";
		const char* muteIcon = curveTrack.IsMuted ? ICON_FA_VOLUME_HIGH : ICON_FA_VOLUME_XMARK;
		if (ImGui::MenuItem((std::string(muteIcon) + " " + LOCAL(muteKey) + "###ToggleCurveMute").c_str()))
		{
			curveTrack.IsMuted = !curveTrack.IsMuted;
			m_IsDirty = true;
		}
		if (ImGui::MenuItem((ICON_FA_COPY " " + LOCAL_LABEL("Timeline.DuplicateTrack")).c_str()))
		{
			Engine::TimelineFloatCurveTrack copyTrack = curveTrack;
			copyTrack.TrackName += "_Copy";
			m_CurveTracks.push_back(std::move(copyTrack));
			SetCurveTrackExpanded(static_cast<int>(m_CurveTracks.size()) - 1, expanded);
			m_IsDirty = true;
			ImGui::EndPopup();
			return m_TrackHeight;
		}
		ImGui::Separator();
		if (ImGui::MenuItem((ICON_FA_TRASH " " + LOCAL_LABEL("EditorCommon.Delete")).c_str()))
		{
			if (curveIdx < static_cast<int>(m_CurveTrackExpanded.size()))
				m_CurveTrackExpanded.erase(m_CurveTrackExpanded.begin() + curveIdx);
			m_CurveTracks.erase(m_CurveTracks.begin() + curveIdx);
			m_Selection = {};
			m_IsDirty = true;
			ImGui::EndPopup();
			return m_TrackHeight;
		}
		ImGui::EndPopup();
	}

	// 상단 요약 스트립: 축소 상태에서는 미니 커브 프리뷰와 키 점을 표시하고, 더블클릭 시 확장+키 추가
	ImGui::SetCursorScreenPos(trackMin);
	ImGui::InvisibleButton(("##CurveStripHitbox_" + std::to_string(curveIdx)).c_str(), ImVec2(timelineWidth, m_TrackHeight),
		ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	const bool isStripHovered = ImGui::IsItemHovered();

	drawList->PushClipRect(trackMin, stripMax, true);
	EditorUI::DrawTimelineGrid(*drawList, scale, trackMin.y, stripMax.y, m_FPS);
	const auto autoRange = EditorUI::ComputeAutoCurveAxisRange(curveTrack.Curve, 0.2f);
	const float vSpan = std::max(autoRange.ValueMax - autoRange.ValueMin, 1e-4f);
	const float stripTop = trackMin.y + 4.0f;
	const float stripH = std::max(m_TrackHeight - 8.0f, 6.0f);
	constexpr int kStripSamples = 48;
	ImVec2 stripPts[kStripSamples + 1];
	const float defVal = curveTrack.Curve.IsEmpty() ? 0.0f : curveTrack.Curve.keys.front().value;
	for (int s = 0; s <= kStripSamples; ++s)
	{
		const float t = m_Duration * (static_cast<float>(s) / static_cast<float>(kStripSamples));
		const float v = curveTrack.Curve.Evaluate(t, defVal);
		stripPts[s] = ImVec2(scale.ToX(t), stripTop + stripH * (1.0f - std::clamp((v - autoRange.ValueMin) / vSpan, 0.0f, 1.0f)));
	}
	drawList->AddPolyline(stripPts, kStripSamples + 1,
		curveTrack.IsMuted ? IM_COL32(130, 135, 145, 150) : IM_COL32(255, 195, 65, 220), ImDrawFlags_None, 1.5f);
	for (int k = 0; k < static_cast<int>(curveTrack.Curve.keys.size()); ++k)
	{
		const auto& key = curveTrack.Curve.keys[k];
		const float kx = scale.ToX(key.time);
		const float ky = stripTop + stripH * (1.0f - std::clamp((key.value - autoRange.ValueMin) / vSpan, 0.0f, 1.0f));
		const bool keySel = rowSelected && m_Selection.ItemIndex == k;
		drawList->AddCircleFilled(ImVec2(kx, ky), keySel ? 4.2f : 3.0f,
			keySel ? IM_COL32(255, 235, 95, 255) : IM_COL32(225, 220, 195, 220));
	}
	drawList->PopClipRect();

	if (isStripHovered && ImGui::IsItemClicked(ImGuiMouseButton_Left))
		m_Selection = { ETimelineSelectionType::CurveTrack, curveIdx, -1 };
	if (isStripHovered && input.IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
	{
		SetCurveTrackExpanded(curveIdx, true);
		const float addT = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth);
		const int newKey = curveTrack.Curve.AddKey(addT, curveTrack.Curve.Evaluate(addT, 1.0f),
			Engine::ECurveInterpMode::CubicBezier, Engine::ETangentMode::AutoClamped);
		m_Selection = { ETimelineSelectionType::CurveTrack, curveIdx, newKey };
		m_IsDirty = true;
	}

	if (!expanded) return m_TrackHeight;

	// 확장 인라인 캔버스: 눈금자 및 플레이헤드와 1:1 X축 픽셀 정렬
	constexpr float kExpandedCanvasHeight = 124.0f;
	const ImVec2 canvasMin(trackMin.x, stripMax.y);
	const ImVec2 subHeaderMin(m_TrackAreaLeft, stripMax.y);
	const ImVec2 subHeaderMax(trackMin.x, stripMax.y + kExpandedCanvasHeight);
	drawList->AddRectFilled(subHeaderMin, subHeaderMax, EditorUI::TimelineHeaderBackground);
	drawList->AddLine(ImVec2(subHeaderMin.x, subHeaderMax.y), ImVec2(trackMin.x + timelineWidth, subHeaderMax.y), EditorUI::TimelineRowSeparator);

	int selectedKey = rowSelected ? m_Selection.ItemIndex : -1;
	EditorUI::CurveCanvasOptions opts{};
	opts.ExternalTimelineScale = scale;
	opts.KeyTimeScale = 1.0f;
	opts.TimelineFps = m_FPS;
	opts.PlayheadTimelineTime = m_CurrentTime;
	opts.ClampKeyTimeToDomain = true;
	opts.DomainTimeMin = 0.0f;
	opts.DomainTimeMax = std::max(m_Duration, 0.05f);
	if (curveTrack.Target == Engine::ETimelineCurveTarget::PlaybackRate)
	{
		opts.ClampKeyValue = true;
		opts.ClampValueMin = Engine::MinTimelinePlaybackRate;
		opts.ClampValueMax = Engine::MaxTimelinePlaybackRate;
	}
	else if (curveTrack.Target == Engine::ETimelineCurveTarget::AnimatorLayerWeight ||
		curveTrack.Target == Engine::ETimelineCurveTarget::MorphTargetWeight)
	{
		opts.ClampKeyValue = true;
		opts.ClampValueMin = 0.0f;
		opts.ClampValueMax = 1.0f;
	}

	ImGui::SetCursorScreenPos(canvasMin);
	const std::string canvasId = "##InlineCurveTrack_" + std::to_string(curveIdx);
	const int prevSelectedKey = selectedKey;
	if (EditorUI::DrawCurveCanvas(canvasId.c_str(), curveTrack.Curve, selectedKey, ImVec2(timelineWidth, kExpandedCanvasHeight), opts))
	{
		m_Selection = { ETimelineSelectionType::CurveTrack, curveIdx, selectedKey };
		m_IsDirty = true;
	}
	else if (selectedKey != prevSelectedKey)
	{
		m_Selection = { ETimelineSelectionType::CurveTrack, curveIdx, selectedKey };
	}

	return m_TrackHeight + kExpandedCanvasHeight;
}

void AnimationTimelinePanel::DrawCameraTrackRow(ImDrawList* drawList, int camIdx, Engine::TimelineCameraTrack& camTrack, const ImVec2& trackMin, const ImVec2& trackMax, float timelineWidth)
{
	const ImVec2 headerMin(m_TrackAreaLeft, trackMin.y);
	const ImVec2 headerMax(trackMin.x, trackMax.y);
	const auto scale = EditorUI::MakeTimelineScale(trackMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);
	const bool rowSelected = m_Selection.Type == ETimelineSelectionType::CameraShot && m_Selection.TrackIndex == camIdx;
	EditorUI::DrawTimelineRowBackground(*drawList, headerMin.x, scale, trackMin.y, trackMax.y,
		m_NotifyTracks.size() + static_cast<std::size_t>(camIdx) + 1, rowSelected);

	const float headerCenterY = (headerMin.y + headerMax.y) * 0.5f;
	auto& input = Engine::InputManager::Get();
	const auto mousePos = input.GetScreenMousePosition();
	const bool isMouseDown = input.IsMouseButtonPressed(Engine::EMouseButton::Left);
	const bool windowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_None);
	const bool isMouseClicked = windowHovered && input.IsMouseButtonDown(Engine::EMouseButton::Left);

	// 카메라 아이콘 하나만 표시한다. 활성 여부는 우클릭 메뉴에서 바꾸고, 비활성 샷은 흐린 색으로 나타낸다.
	const auto labelState = rowSelected ? EditorUI::TimelineLabelState::Selected
		: (camTrack.IsActive ? EditorUI::TimelineLabelState::Normal : EditorUI::TimelineLabelState::Disabled);
	EditorUI::DrawTimelineRowLabel(*drawList, headerMin.x, headerMax.x, headerMin.y, headerMax.y, ICON_FA_VIDEO, IM_COL32(200, 130, 255, 255), camTrack.TrackName, labelState);

	const bool isHeaderHovered = (mousePos.x >= headerMin.x && mousePos.x <= headerMax.x && mousePos.y >= headerMin.y && mousePos.y <= headerMax.y && windowHovered);
	if (isHeaderHovered && input.IsMouseButtonDown(Engine::EMouseButton::Right))
	{
		ImGui::OpenPopup(("##CamHeaderPopup_" + std::to_string(camIdx)).c_str());
	}
	if (ImGui::BeginPopup(("##CamHeaderPopup_" + std::to_string(camIdx)).c_str()))
	{
		const char* activeMenuKey = camTrack.IsActive ? "Timeline.DeactivateShot" : "Timeline.ActivateShot";
		const char* activeMenuIcon = camTrack.IsActive ? ICON_FA_EYE_SLASH : ICON_FA_EYE;
		const std::string activeMenuLabel = std::string(activeMenuIcon) + " " + LOCAL(activeMenuKey) + "###ToggleShotActive";
		if (ImGui::MenuItem(activeMenuLabel.c_str()))
		{
			camTrack.IsActive = !camTrack.IsActive;
			m_IsDirty = true;
		}
		ImGui::Separator();
		if (ImGui::MenuItem((ICON_FA_TRASH " " + LOCAL_LABEL("EditorCommon.Delete")).c_str()))
		{
			m_CameraTracks.erase(m_CameraTracks.begin() + camIdx);
			m_Selection = {};
			m_IsDirty = true;
			ImGui::EndPopup();
			return;
		}
		ImGui::EndPopup();
	}

	ImGui::SetCursorScreenPos(trackMin);
	const std::string camHitboxId = "##CamTrackHitbox_" + std::to_string(camIdx);
	ImGui::InvisibleButton(camHitboxId.c_str(), ImVec2(timelineWidth, m_TrackHeight), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	const bool isTrackHovered = ImGui::IsItemHovered();

	drawList->PushClipRect(trackMin, trackMax, true);
	EditorUI::DrawTimelineGrid(*drawList, scale, trackMin.y, trackMax.y, m_FPS);

	const float shotStartX = TimeToScreenX(camTrack.StartTime, trackMin.x, timelineWidth);
	const float shotEndX = TimeToScreenX(camTrack.StartTime + camTrack.Duration, trackMin.x, timelineWidth);
	const float inset = EditorUI::GetTimelineBarInset();
	const ImVec2 shotMin(shotStartX, trackMin.y + inset);
	const ImVec2 shotMax(shotEndX, trackMax.y - inset);

	const bool isSelected = (m_Selection.Type == ETimelineSelectionType::CameraShot && m_Selection.TrackIndex == camIdx);
	const bool isShotHovered = isTrackHovered && (mousePos.x >= shotMin.x && mousePos.x <= shotMax.x && mousePos.y >= shotMin.y && mousePos.y <= shotMax.y);

	EditorUI::DrawTimelineBar(*drawList, shotMin, ImVec2(std::max(shotMin.x + 1.0f, shotMax.x), shotMax.y),
		isSelected ? IM_COL32(160, 70, 220, 230) : IM_COL32(110, 45, 160, 210), isSelected, isSelected);

	const std::string shotLabel = std::string(ICON_FA_VIDEO " ") + LOCAL("Timeline.Shot");
	const ImVec2 labelSize = ImGui::CalcTextSize(shotLabel.c_str());
	const float shotCenterY = (shotMin.y + shotMax.y) * 0.5f;
	const float labelPosY = shotCenterY - labelSize.y * 0.5f - 1.0f;

	if (shotMax.x - shotMin.x > labelSize.x + 12.0f)
	{
		drawList->AddText(ImVec2(shotMin.x + 8.0f, labelPosY), IM_COL32(255, 255, 255, 245), shotLabel.c_str());
	}
	drawList->PopClipRect();

	if (isShotHovered && isMouseClicked)
	{
		m_Selection = { ETimelineSelectionType::CameraShot, camIdx, 0 };
		m_IsDraggingItem = true;
		const float clickTime = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth);
		m_DragTimeOffset = clickTime - camTrack.StartTime;
	}

	if (m_IsDraggingItem && isSelected && isMouseDown)
	{
		const float curMouseTime = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth);
		camTrack.StartTime = std::clamp(SnapItemTime(curMouseTime - m_DragTimeOffset), 0.0f, std::max(0.0f, m_Duration - camTrack.Duration));
		m_IsDirty = true;
	}

	if (isTrackHovered && !isShotHovered && isMouseClicked)
	{
		m_IsDraggingItem = false;
		m_DragTimeOffset = 0.0f;
		m_Selection = {};
	}
}

void AnimationTimelinePanel::DrawCameraCutTrackRow(ImDrawList* drawList, int cutIdx, Engine::TimelineCameraCutSection& cutSection, const ImVec2& trackMin, const ImVec2& trackMax, float timelineWidth)
{
	const ImVec2 headerMin(m_TrackAreaLeft, trackMin.y);
	const ImVec2 headerMax(trackMin.x, trackMax.y);
	const auto scale = EditorUI::MakeTimelineScale(trackMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);
	const bool rowSelected = (m_Selection.Type == ETimelineSelectionType::CameraCut && m_Selection.TrackIndex == cutIdx);
	const size_t trackOrder = m_NotifyTracks.size() + m_CameraTracks.size() + static_cast<size_t>(cutIdx) + 1;
	EditorUI::DrawTimelineRowBackground(*drawList, headerMin.x, scale, trackMin.y, trackMax.y, trackOrder, rowSelected);

	auto& input = Engine::InputManager::Get();
	const auto mousePos = input.GetScreenMousePosition();
	const bool isMouseDown = input.IsMouseButtonPressed(Engine::EMouseButton::Left);
	const bool windowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_None);
	const bool isMouseClicked = windowHovered && input.IsMouseButtonDown(Engine::EMouseButton::Left);

	const auto labelState = rowSelected ? EditorUI::TimelineLabelState::Selected
		: (cutSection.IsActive ? EditorUI::TimelineLabelState::Normal : EditorUI::TimelineLabelState::Disabled);
	EditorUI::DrawTimelineRowLabel(*drawList, headerMin.x, headerMax.x, headerMin.y, headerMax.y,
		ICON_FA_CLAPPERBOARD, IM_COL32(140, 160, 255, 255), cutSection.TrackName, labelState);

	const bool isHeaderHovered = (mousePos.x >= headerMin.x && mousePos.x <= headerMax.x && mousePos.y >= headerMin.y && mousePos.y <= headerMax.y && windowHovered);
	if (isHeaderHovered && input.IsMouseButtonDown(Engine::EMouseButton::Right))
	{
		ImGui::OpenPopup(("##CutHeaderPopup_" + std::to_string(cutIdx)).c_str());
	}
	if (ImGui::BeginPopup(("##CutHeaderPopup_" + std::to_string(cutIdx)).c_str()))
	{
		const char* activeMenuKey = cutSection.IsActive ? "Timeline.DeactivateShot" : "Timeline.ActivateShot";
		const char* activeMenuIcon = cutSection.IsActive ? ICON_FA_EYE_SLASH : ICON_FA_EYE;
		const std::string activeMenuLabel = std::string(activeMenuIcon) + " " + LOCAL(activeMenuKey) + "###ToggleCutActive";
		if (ImGui::MenuItem(activeMenuLabel.c_str()))
		{
			cutSection.IsActive = !cutSection.IsActive;
			m_IsDirty = true;
		}
		ImGui::Separator();
		if (ImGui::MenuItem((ICON_FA_TRASH " " + LOCAL_LABEL("EditorCommon.Delete")).c_str()))
		{
			m_CameraCutTracks.erase(m_CameraCutTracks.begin() + cutIdx);
			m_Selection = {};
			m_IsDirty = true;
			ImGui::EndPopup();
			return;
		}
		ImGui::EndPopup();
	}

	ImGui::SetCursorScreenPos(trackMin);
	const std::string cutHitboxId = "##CutTrackHitbox_" + std::to_string(cutIdx);
	ImGui::InvisibleButton(cutHitboxId.c_str(), ImVec2(timelineWidth, m_TrackHeight), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	const bool isTrackHovered = ImGui::IsItemHovered();

	drawList->PushClipRect(trackMin, trackMax, true);
	EditorUI::DrawTimelineGrid(*drawList, scale, trackMin.y, trackMax.y, m_FPS);

	const float cutStartX = TimeToScreenX(cutSection.StartTime, trackMin.x, timelineWidth);
	const float cutEndX = TimeToScreenX(cutSection.EndTime, trackMin.x, timelineWidth);
	const float inset = EditorUI::GetTimelineBarInset();
	const ImVec2 barMin(cutStartX, trackMin.y + inset);
	const ImVec2 barMax(std::max(cutStartX + 2.0f, cutEndX), trackMax.y - inset);

	const bool isSelected = (m_Selection.Type == ETimelineSelectionType::CameraCut && m_Selection.TrackIndex == cutIdx);
	const bool isBarHovered = isTrackHovered && (mousePos.x >= barMin.x && mousePos.x <= barMax.x && mousePos.y >= barMin.y && mousePos.y <= barMax.y);

	// 청보라/남색 계열 색상 (선택/비선택/비활성)
	const ImU32 barColor = !cutSection.IsActive
		? IM_COL32(60, 65, 90, 150)
		: (isSelected ? IM_COL32(75, 95, 210, 240) : IM_COL32(45, 60, 150, 210));

	EditorUI::DrawTimelineBar(*drawList, barMin, barMax, barColor, isSelected, isSelected);

	// 블렌드 인(BlendInDuration) 사선/음영 표시
	if (cutSection.BlendInDuration > 0.0f)
	{
		const float blendTime = std::min(cutSection.EndTime, cutSection.StartTime + cutSection.BlendInDuration);
		const float blendEndX = TimeToScreenX(blendTime, trackMin.x, timelineWidth);
		if (blendEndX > barMin.x)
		{
			drawList->AddTriangleFilled(ImVec2(barMin.x, barMax.y), ImVec2(blendEndX, barMin.y), ImVec2(barMin.x, barMin.y), IM_COL32(255, 255, 255, 40));
			drawList->AddLine(ImVec2(barMin.x, barMax.y), ImVec2(blendEndX, barMin.y), IM_COL32(255, 255, 255, 140), 1.5f);
		}
	}

	// 바 내부 텍스트 표시
	std::string cutText = cutSection.TargetCameraName.empty() ? cutSection.TrackName : (cutSection.TrackName + " (" + cutSection.TargetCameraName + ")");
	std::string barLabel = std::string(ICON_FA_CLAPPERBOARD " ") + cutText;
	const ImVec2 labelSize = ImGui::CalcTextSize(barLabel.c_str());
	const float barCenterY = (barMin.y + barMax.y) * 0.5f;
	const float labelPosY = barCenterY - labelSize.y * 0.5f - 1.0f;
	if (barMax.x - barMin.x > labelSize.x + 12.0f)
	{
		drawList->AddText(ImVec2(barMin.x + 8.0f, labelPosY), IM_COL32(255, 255, 255, 245), barLabel.c_str());
	}
	else if (barMax.x - barMin.x > 24.0f)
	{
		drawList->AddText(ImVec2(barMin.x + 4.0f, labelPosY), IM_COL32(255, 255, 255, 245), ICON_FA_CLAPPERBOARD);
	}

	drawList->PopClipRect();

	constexpr float HandleWidth = 8.0f;
	const bool canResize = (barMax.x - barMin.x >= HandleWidth * 2.0f);
	const bool isHoverLeftHandle = canResize && isBarHovered && (mousePos.x <= barMin.x + HandleWidth);
	const bool isHoverRightHandle = canResize && isBarHovered && (mousePos.x >= barMax.x - HandleWidth);

	if (isBarHovered)
	{
		if (isHoverLeftHandle || isHoverRightHandle) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
		else ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
	}

	if (isBarHovered && isMouseClicked)
	{
		m_Selection = { ETimelineSelectionType::CameraCut, cutIdx, 0 };
		m_IsDraggingItem = true;
		const float clickTime = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth);
		m_DragItemDuration = cutSection.EndTime - cutSection.StartTime;

		if (isHoverLeftHandle)
		{
			m_ItemDragMode = ETimelineItemDrag::ResizeStart;
			m_DragTimeOffset = clickTime - cutSection.StartTime;
		}
		else if (isHoverRightHandle)
		{
			m_ItemDragMode = ETimelineItemDrag::ResizeEnd;
			m_DragTimeOffset = clickTime - cutSection.EndTime;
		}
		else
		{
			m_ItemDragMode = ETimelineItemDrag::Move;
			m_DragTimeOffset = clickTime - cutSection.StartTime;
		}
	}

	if (m_IsDraggingItem && isSelected && isMouseDown)
	{
		const float curMouseTime = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth);
		if (m_ItemDragMode == ETimelineItemDrag::Move)
		{
			const float length = m_DragItemDuration > 0.0f ? m_DragItemDuration : (cutSection.EndTime - cutSection.StartTime);
			const float maxStart = std::max(0.0f, m_Duration - length);
			const float newStart = std::clamp(SnapItemTime(curMouseTime - m_DragTimeOffset), 0.0f, maxStart);
			cutSection.StartTime = newStart;
			cutSection.EndTime = newStart + length;
			m_IsDirty = true;
		}
		else if (m_ItemDragMode == ETimelineItemDrag::ResizeStart)
		{
			const float newStart = std::clamp(SnapItemTime(curMouseTime - m_DragTimeOffset), 0.0f, cutSection.EndTime - 0.05f);
			cutSection.StartTime = newStart;
			m_IsDirty = true;
		}
		else if (m_ItemDragMode == ETimelineItemDrag::ResizeEnd)
		{
			const float newEnd = std::clamp(SnapItemTime(curMouseTime - m_DragTimeOffset), cutSection.StartTime + 0.05f, m_Duration);
			cutSection.EndTime = newEnd;
			m_IsDirty = true;
		}
	}

	if (isTrackHovered && !isBarHovered && isMouseClicked)
	{
		m_IsDraggingItem = false;
		m_DragTimeOffset = 0.0f;
		m_Selection = {};
	}
}

void AnimationTimelinePanel::DrawCameraSplineTrackRow(ImDrawList* drawList, int splineIdx, Engine::TimelineCameraSplineSection& splineSection, const ImVec2& trackMin, const ImVec2& trackMax, float timelineWidth)
{
	const ImVec2 headerMin(m_TrackAreaLeft, trackMin.y);
	const ImVec2 headerMax(trackMin.x, trackMax.y);
	const auto scale = EditorUI::MakeTimelineScale(trackMin.x, timelineWidth, m_Duration, m_TimelineZoom, m_ViewStartTime);
	const bool rowSelected = (m_Selection.Type == ETimelineSelectionType::CameraSpline && m_Selection.TrackIndex == splineIdx);
	const size_t trackOrder = m_NotifyTracks.size() + m_CameraTracks.size() + m_CameraCutTracks.size() + static_cast<size_t>(splineIdx) + 1;
	EditorUI::DrawTimelineRowBackground(*drawList, headerMin.x, scale, trackMin.y, trackMax.y, trackOrder, rowSelected);

	auto& input = Engine::InputManager::Get();
	const auto mousePos = input.GetScreenMousePosition();
	const bool isMouseDown = input.IsMouseButtonPressed(Engine::EMouseButton::Left);
	const bool windowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_None);
	const bool isMouseClicked = windowHovered && input.IsMouseButtonDown(Engine::EMouseButton::Left);

	const auto labelState = rowSelected ? EditorUI::TimelineLabelState::Selected
		: (splineSection.IsActive ? EditorUI::TimelineLabelState::Normal : EditorUI::TimelineLabelState::Disabled);
	EditorUI::DrawTimelineRowLabel(*drawList, headerMin.x, headerMax.x, headerMin.y, headerMax.y,
		ICON_FA_ROUTE, IM_COL32(50, 220, 170, 255), splineSection.TrackName, labelState);

	const bool isHeaderHovered = (mousePos.x >= headerMin.x && mousePos.x <= headerMax.x && mousePos.y >= headerMin.y && mousePos.y <= headerMax.y && windowHovered);
	if (isHeaderHovered && input.IsMouseButtonDown(Engine::EMouseButton::Right))
	{
		ImGui::OpenPopup(("##SplineHeaderPopup_" + std::to_string(splineIdx)).c_str());
	}
	if (ImGui::BeginPopup(("##SplineHeaderPopup_" + std::to_string(splineIdx)).c_str()))
	{
		const char* activeMenuKey = splineSection.IsActive ? "Timeline.DeactivateShot" : "Timeline.ActivateShot";
		const char* activeMenuIcon = splineSection.IsActive ? ICON_FA_EYE_SLASH : ICON_FA_EYE;
		const std::string activeMenuLabel = std::string(activeMenuIcon) + " " + LOCAL(activeMenuKey) + "###ToggleSplineActive";
		if (ImGui::MenuItem(activeMenuLabel.c_str()))
		{
			splineSection.IsActive = !splineSection.IsActive;
			m_IsDirty = true;
		}
		ImGui::Separator();
		if (ImGui::MenuItem((ICON_FA_TRASH " " + LOCAL_LABEL("EditorCommon.Delete")).c_str()))
		{
			m_CameraSplineTracks.erase(m_CameraSplineTracks.begin() + splineIdx);
			m_Selection = {};
			m_IsDirty = true;
			ImGui::EndPopup();
			return;
		}
		ImGui::EndPopup();
	}

	ImGui::SetCursorScreenPos(trackMin);
	const std::string splineHitboxId = "##SplineTrackHitbox_" + std::to_string(splineIdx);
	ImGui::InvisibleButton(splineHitboxId.c_str(), ImVec2(timelineWidth, m_TrackHeight), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	const bool isTrackHovered = ImGui::IsItemHovered();

	drawList->PushClipRect(trackMin, trackMax, true);
	EditorUI::DrawTimelineGrid(*drawList, scale, trackMin.y, trackMax.y, m_FPS);

	const float splineStartX = TimeToScreenX(splineSection.StartTime, trackMin.x, timelineWidth);
	const float splineEndX = TimeToScreenX(splineSection.EndTime, trackMin.x, timelineWidth);
	const float inset = EditorUI::GetTimelineBarInset();
	const ImVec2 barMin(splineStartX, trackMin.y + inset);
	const ImVec2 barMax(std::max(splineStartX + 2.0f, splineEndX), trackMax.y - inset);

	const bool isSelected = (m_Selection.Type == ETimelineSelectionType::CameraSpline && m_Selection.TrackIndex == splineIdx);
	const bool isBarHovered = isTrackHovered && (mousePos.x >= barMin.x && mousePos.x <= barMax.x && mousePos.y >= barMin.y && mousePos.y <= barMax.y);

	// 청록/에메랄드 계열 색상 (선택/비선택/비활성)
	const ImU32 barColor = !splineSection.IsActive
		? IM_COL32(50, 70, 65, 150)
		: (isSelected ? IM_COL32(25, 175, 140, 240) : IM_COL32(15, 115, 90, 210));

	EditorUI::DrawTimelineBar(*drawList, barMin, barMax, barColor, isSelected, isSelected);

	// 블렌드 인(BlendInDuration) 사선/음영 표시
	if (splineSection.BlendInDuration > 0.0f)
	{
		const float blendTime = std::min(splineSection.EndTime, splineSection.StartTime + splineSection.BlendInDuration);
		const float blendEndX = TimeToScreenX(blendTime, trackMin.x, timelineWidth);
		if (blendEndX > barMin.x)
		{
			drawList->AddTriangleFilled(ImVec2(barMin.x, barMax.y), ImVec2(blendEndX, barMin.y), ImVec2(barMin.x, barMin.y), IM_COL32(255, 255, 255, 40));
			drawList->AddLine(ImVec2(barMin.x, barMax.y), ImVec2(blendEndX, barMin.y), IM_COL32(255, 255, 255, 140), 1.5f);
		}
	}

	// 바 내부 텍스트 표시
	std::string splineText = splineSection.SplineEntityName.empty() ? splineSection.TrackName : (splineSection.TrackName + " (" + splineSection.SplineEntityName + ")");
	std::string barLabel = std::string(ICON_FA_ROUTE " ") + splineText;
	const ImVec2 labelSize = ImGui::CalcTextSize(barLabel.c_str());
	const float barCenterY = (barMin.y + barMax.y) * 0.5f;
	const float labelPosY = barCenterY - labelSize.y * 0.5f - 1.0f;
	if (barMax.x - barMin.x > labelSize.x + 12.0f)
	{
		drawList->AddText(ImVec2(barMin.x + 8.0f, labelPosY), IM_COL32(255, 255, 255, 245), barLabel.c_str());
	}
	else if (barMax.x - barMin.x > 24.0f)
	{
		drawList->AddText(ImVec2(barMin.x + 4.0f, labelPosY), IM_COL32(255, 255, 255, 245), ICON_FA_ROUTE);
	}

	drawList->PopClipRect();

	constexpr float HandleWidth = 8.0f;
	const bool canResize = (barMax.x - barMin.x >= HandleWidth * 2.0f);
	const bool isHoverLeftHandle = canResize && isBarHovered && (mousePos.x <= barMin.x + HandleWidth);
	const bool isHoverRightHandle = canResize && isBarHovered && (mousePos.x >= barMax.x - HandleWidth);

	if (isBarHovered)
	{
		if (isHoverLeftHandle || isHoverRightHandle) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
		else ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
	}

	if (isBarHovered && isMouseClicked)
	{
		m_Selection = { ETimelineSelectionType::CameraSpline, splineIdx, 0 };
		m_IsDraggingItem = true;
		const float clickTime = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth);
		m_DragItemDuration = splineSection.EndTime - splineSection.StartTime;

		if (isHoverLeftHandle)
		{
			m_ItemDragMode = ETimelineItemDrag::ResizeStart;
			m_DragTimeOffset = clickTime - splineSection.StartTime;
		}
		else if (isHoverRightHandle)
		{
			m_ItemDragMode = ETimelineItemDrag::ResizeEnd;
			m_DragTimeOffset = clickTime - splineSection.EndTime;
		}
		else
		{
			m_ItemDragMode = ETimelineItemDrag::Move;
			m_DragTimeOffset = clickTime - splineSection.StartTime;
		}
	}

	if (m_IsDraggingItem && isSelected && isMouseDown)
	{
		const float curMouseTime = ScreenXToTime(mousePos.x, trackMin.x, timelineWidth);
		if (m_ItemDragMode == ETimelineItemDrag::Move)
		{
			const float length = m_DragItemDuration > 0.0f ? m_DragItemDuration : (splineSection.EndTime - splineSection.StartTime);
			const float maxStart = std::max(0.0f, m_Duration - length);
			const float newStart = std::clamp(SnapItemTime(curMouseTime - m_DragTimeOffset), 0.0f, maxStart);
			splineSection.StartTime = newStart;
			splineSection.EndTime = newStart + length;
			m_IsDirty = true;
		}
		else if (m_ItemDragMode == ETimelineItemDrag::ResizeStart)
		{
			const float newStart = std::clamp(SnapItemTime(curMouseTime - m_DragTimeOffset), 0.0f, splineSection.EndTime - 0.05f);
			splineSection.StartTime = newStart;
			m_IsDirty = true;
		}
		else if (m_ItemDragMode == ETimelineItemDrag::ResizeEnd)
		{
			const float newEnd = std::clamp(SnapItemTime(curMouseTime - m_DragTimeOffset), splineSection.StartTime + 0.05f, m_Duration);
			splineSection.EndTime = newEnd;
			m_IsDirty = true;
		}
	}

	if (isTrackHovered && !isBarHovered && isMouseClicked)
	{
		m_IsDraggingItem = false;
		m_DragTimeOffset = 0.0f;
		m_Selection = {};
	}
}

void AnimationTimelinePanel::CaptureState(EditorWorkspace& workspace) const
{
	IImGui::CaptureState(workspace);
	workspace.SetSplitter("Timeline.LeftPanelWidth", m_LeftPanelWidth);
	workspace.SetSplitter("Timeline.InspectorWidth", m_InspectorWidth);
	workspace.SetSplitter("Timeline.TimelineHeight", m_TimelineHeight);
	workspace.SetSplitter("Timeline.TrackHeaderWidth", m_TrackHeaderWidth);
}

void AnimationTimelinePanel::RestoreState(const EditorWorkspace& workspace)
{
	IImGui::RestoreState(workspace);
	m_LeftPanelWidth = workspace.GetSplitter("Timeline.LeftPanelWidth", 220.0f);
	m_InspectorWidth = workspace.GetSplitter("Timeline.InspectorWidth", 280.0f);
	m_TimelineHeight = workspace.GetSplitter("Timeline.TimelineHeight", 220.0f);
	m_TrackHeaderWidth = workspace.GetSplitter("Timeline.TrackHeaderWidth", 180.0f);
}
