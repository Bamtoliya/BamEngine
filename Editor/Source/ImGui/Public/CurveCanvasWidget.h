#pragma once

#include "FloatCurve.h"
#include "TimelineView.h"
#include <imgui.h>
#include <optional>

namespace EditorUI
{
	struct CurveCanvasAxisRange
	{
		float TimeMin = 0.0f;
		float TimeMax = 1.0f;
		float ValueMin = 0.0f;
		float ValueMax = 1.0f;
	};

	struct CurveCanvasOptions
	{
		float PaddingX = 24.0f;
		float PaddingY = 18.0f;
		bool Compact = false;
		bool ShowFillSilhouette = true;
		bool ShowAxisLabels = true;
		bool ShowTangentHandles = true;
		bool ClampKeyTimeToDomain = false;
		float DomainTimeMin = 0.0f;
		float DomainTimeMax = 1.0f;
		bool ClampKeyValue = false;
		float ClampValueMin = 0.0f;
		float ClampValueMax = 1.0f;
		// 외부 타임라인 X축 주입 시 눈금자·플레이헤드와 1:1 픽셀 정렬된다.
		// KeyTimeScale: 정규화 [0, 1] 커브를 [0, Duration]초 타임라인에 겹칠 때 Duration을 전달한다.
		std::optional<TimelineScale> ExternalTimelineScale;
		float KeyTimeScale = 1.0f;
		float TimelineFps = 30.0f;
		std::optional<float> PlayheadTimelineTime;
		std::optional<CurveCanvasAxisRange> FixedRange;
		ImU32 LineColor = IM_COL32(255, 195, 65, 255);
		ImU32 FillColor = IM_COL32(230, 160, 40, 35);
	};

	CurveCanvasAxisRange ComputeAutoCurveAxisRange(const Engine::FloatCurve& curve, float minSpan = 0.2f);
	bool DrawCurveCanvas(const char* id, Engine::FloatCurve& curve, int& selectedKeyIndex, ImVec2 size, const CurveCanvasOptions& options = {});
	bool DrawCurveKeyDetailEditor(const char* id, Engine::FloatCurve& curve, int& selectedKeyIndex, float minTimeBound = -1.0e6f, float maxTimeBound = 1.0e6f);
	bool DrawEasingTypeCombo(const char* id, Engine::EEasingType& easingType);
}
