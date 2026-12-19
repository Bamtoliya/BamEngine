#pragma once

#include "ImGuiInterface.h"
#include "TimelineProfilerModel.h"
#include "PerfCaptureRecorder.h"
#include <cstdint>
#include <string>

BEGIN(Editor)

class TimelineProfilerPanel final : public IImGui
{
public:
	TimelineProfilerPanel();
	void Draw() override;
	void Update(f32 dt) override;
	bool ShouldUpdateWhenClosed() const override { return false; }
	EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::Diagnostics; }

	[[nodiscard]] const Profiler::ProfilerRingBuffer& GetRingBuffer() const { return m_RingBuffer; }

private:
	void CaptureFrame(f32 dt);
	void DrawToolbar();
	void DrawStatsBar();
	void DrawFrameHistogram();
	void DrawTimelineCanvas();
	void DrawBreakdownTable();

	Profiler::ProfilerRingBuffer m_RingBuffer{ 240 };
	Profiler::TimelineViewState m_View;
	PerfCaptureRecorder m_CsvRecorder;

	bool m_CaptureEnabled = true;
	bool m_AutoFollowLatest = true;
	bool m_InspectSpikeMode = false;
	std::uint64_t m_FrameCounter = 0;
	std::int64_t m_SelectedFrameIndex = -1;
	std::int32_t m_SelectedSpikeIndex = -1;
	char m_FilterBuffer[128] = {};
	float m_SpikeThresholdMs = 33.33f;
	bool m_IsDraggingPan = false;
	ImVec2 m_LastDragPos{ 0.0f, 0.0f };
};

END
