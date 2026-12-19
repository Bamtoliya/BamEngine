#include "TimelineProfilerPanel.h"
#include "EditorDesignTokens.h"
#include "EditorUI.h"
#include "Functions.h"
#include "IconsFontAwesome7.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "RHI.h"
#include "Renderer.h"
#include "Unicode.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <imgui.h>
#include <string>
#include <vector>

namespace
{
	ImU32 TimelineColorForPass(const Editor::Profiler::PassSpan& span, bool isSpike)
	{
		if (isSpike) return ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::Danger);
		if (span.isGpu)
		{
			if (span.name.find("Shadow") != std::string::npos) return IM_COL32(180, 125, 220, 235);
			if (span.name.find("Geometry") != std::string::npos || span.name.find("GBuffer") != std::string::npos)
				return IM_COL32(72, 168, 225, 235);
			if (span.name.find("Light") != std::string::npos) return IM_COL32(238, 178, 68, 235);
			if (span.name.find("Forward") != std::string::npos) return IM_COL32(82, 198, 130, 235);
			return IM_COL32(95, 145, 225, 235);
		}
		if (span.lane.find("Terrain") != std::string::npos) return IM_COL32(145, 195, 90, 235);
		if (span.lane.find("Foliage") != std::string::npos) return IM_COL32(70, 185, 140, 235);
		return IM_COL32(85, 140, 210, 235);
	}

	const Editor::Profiler::FrameSample* ResolveInspectedFrame(
		const Editor::Profiler::ProfilerRingBuffer& buffer,
		bool inspectSpikeMode,
		std::int32_t selectedSpikeIndex,
		std::int64_t selectedFrameIndex)
	{
		if (inspectSpikeMode)
		{
			const auto& spikes = buffer.GetSpikes();
			if (selectedSpikeIndex >= 0 && static_cast<std::size_t>(selectedSpikeIndex) < spikes.size())
				return &spikes[static_cast<std::size_t>(selectedSpikeIndex)];
			if (!spikes.empty()) return &spikes.back();
		}
		if (selectedFrameIndex >= 0)
		{
			for (std::size_t i = 0; i < buffer.Size(); ++i)
			{
				const auto* f = buffer.GetOrderedFrame(i);
				if (f && static_cast<std::int64_t>(f->frameIndex) == selectedFrameIndex)
					return f;
			}
		}
		return buffer.GetLatestFrame();
	}
}

Editor::TimelineProfilerPanel::TimelineProfilerPanel()
{
	m_Name = L"Timeline Profiler";
	m_DisplayNameKey = "TimelineProfiler.Title";
	m_Open = false;
	m_RingBuffer.SetSpikeThresholdMs(m_SpikeThresholdMs);
}

void Editor::TimelineProfilerPanel::Update(f32 dt)
{
	if (!m_Open) return;
	if (m_CsvRecorder.IsRecording()) m_CsvRecorder.Sample(dt);
	if (m_CaptureEnabled) CaptureFrame(dt);
}

void Editor::TimelineProfilerPanel::CaptureFrame(f32 dt)
{
	Profiler::FrameSample sample{};
	sample.frameIndex = ++m_FrameCounter;
	sample.deltaMs = std::isfinite(dt) ? std::max(0.0f, dt * 1000.0f) : 0.0f;

	if (!Engine::Renderer::IsCreated() || !Engine::Renderer::Get().GetRHI())
	{
		m_RingBuffer.PushFrame(std::move(sample));
		return;
	}

	const auto& metrics = Engine::Renderer::Get().GetRHI()->GetLastFrameMetrics();
	if (!metrics.Available)
	{
		m_RingBuffer.PushFrame(std::move(sample));
		return;
	}

	sample.totalCpuMs = metrics.TotalCPUTimeMs;
	sample.totalGpuMs = metrics.TotalGPUTimeMs;
	sample.drawCalls = metrics.GetTotalDrawCalls();

	float cpuCursorMs = 0.0f;
	float gpuCursorMs = 0.0f;

	// CPU worker/submit breakdown lanes from RHI frame metrics.
	if (metrics.TerrainSubmitCPUTimeMs > 0.0f)
	{
		sample.spans.push_back({ "TerrainSubmit", "CPU: Workers", cpuCursorMs, metrics.TerrainSubmitCPUTimeMs, false, 0 });
		cpuCursorMs += metrics.TerrainSubmitCPUTimeMs;
	}
	if (metrics.FoliagePrepareCPUTimeMs > 0.0f)
	{
		sample.spans.push_back({ "FoliagePrepare", "CPU: Workers", cpuCursorMs, metrics.FoliagePrepareCPUTimeMs, false, 0 });
		cpuCursorMs += metrics.FoliagePrepareCPUTimeMs;
	}
	if (metrics.FoliagePassSubmitCPUTimeMs > 0.0f)
	{
		sample.spans.push_back({ "FoliageSubmit", "CPU: Workers", cpuCursorMs, metrics.FoliagePassSubmitCPUTimeMs, false, 0 });
		cpuCursorMs += metrics.FoliagePassSubmitCPUTimeMs;
	}

	float mainCpuCursorMs = 0.0f;
	for (const auto& pass : metrics.PassMetrics)
	{
		const std::string passName = Engine::Unicode::WideToUtf8(pass.PassName);
		if (pass.CPUTimeMs > 0.0f)
		{
			sample.spans.push_back({ passName, "CPU: Main/Render", mainCpuCursorMs, pass.CPUTimeMs, false, pass.Depth });
			if (pass.Depth == 0) mainCpuCursorMs += pass.CPUTimeMs;
		}
		if (pass.GPUTimeMs > 0.0f)
		{
			sample.spans.push_back({ passName, "GPU: RenderGraph", gpuCursorMs, pass.GPUTimeMs, true, pass.Depth });
			if (pass.Depth == 0) gpuCursorMs += pass.GPUTimeMs;
		}
	}

	m_RingBuffer.PushFrame(std::move(sample));
	if (m_AutoFollowLatest)
	{
		m_InspectSpikeMode = false;
		m_SelectedFrameIndex = -1;
	}
}

void Editor::TimelineProfilerPanel::Draw()
{
	if (!m_Open) return;

	ImGui::SetNextWindowSize(ImVec2(880.0f, 560.0f), ImGuiCond_FirstUseEver);
	const std::string title = GetDisplayName() + "###TimelineProfilerPanel";
	if (BeginPanelWindow(title.c_str(), m_Open))
	{
		DrawToolbar();
		ImGui::Separator();
		DrawStatsBar();
		ImGui::Separator();

		if (m_RingBuffer.Size() == 0)
		{
			EditorUI::EmptyState("TimelineProfiler.Empty");
		}
		else
		{
			DrawFrameHistogram();
			ImGui::Spacing();
			DrawTimelineCanvas();
			ImGui::Spacing();
			DrawBreakdownTable();
		}
	}
	ImGui::End();
}

void Editor::TimelineProfilerPanel::DrawToolbar()
{
	if (ImGui::Button(m_CaptureEnabled
		? (ICON_FA_PAUSE " " + LOCAL_LABEL("TimelineProfiler.Pause")).c_str()
		: (ICON_FA_PLAY " " + LOCAL_LABEL("TimelineProfiler.Resume")).c_str()))
	{
		m_CaptureEnabled = !m_CaptureEnabled;
	}
	ImGui::SameLine();
	if (ImGui::Button((ICON_FA_TRASH " " + LOCAL_LABEL("TimelineProfiler.Clear")).c_str()))
	{
		m_RingBuffer.Clear();
		m_SelectedFrameIndex = -1;
		m_SelectedSpikeIndex = -1;
		m_InspectSpikeMode = false;
	}
	ImGui::SameLine();
	if (ImGui::Button(LOCAL_CSTR("TimelineProfiler.ResetView")))
		m_View.Reset();

	ImGui::SameLine();
	ImGui::SetNextItemWidth(130.0f);
	if (ImGui::SliderFloat(LOCAL_LABEL("TimelineProfiler.SpikeThreshold").c_str(), &m_SpikeThresholdMs, 8.0f, 100.0f, "%.1f ms"))
		m_RingBuffer.SetSpikeThresholdMs(m_SpikeThresholdMs);

	ImGui::SameLine();
	ImGui::Checkbox(LOCAL_LABEL("TimelineProfiler.FollowLatest").c_str(), &m_AutoFollowLatest);

	ImGui::SameLine();
	const auto& spikes = m_RingBuffer.GetSpikes();
	ImGui::BeginDisabled(spikes.empty());
	if (ImGui::Button((ICON_FA_BOLT " " + LOCAL_LABEL("TimelineProfiler.JumpLatestSpike")).c_str()))
	{
		m_AutoFollowLatest = false;
		m_InspectSpikeMode = true;
		m_SelectedSpikeIndex = static_cast<std::int32_t>(spikes.size()) - 1;
	}
	ImGui::EndDisabled();

	ImGui::SameLine();
	if (m_CsvRecorder.IsRecording())
	{
		if (ImGui::Button(LOCAL_CSTR("TimelineProfiler.StopCsv")))
			m_CsvRecorder.Stop();
	}
	else if (ImGui::Button(LOCAL_CSTR("TimelineProfiler.CaptureCsv")))
	{
		m_CsvRecorder.Start(300, "timeline_profiler");
	}
}

void Editor::TimelineProfilerPanel::DrawStatsBar()
{
	const auto stats = m_RingBuffer.ComputeStats();
	const ImVec4 spikeColor = stats.spikeCount > 0 ? EditorDesignTokens::Colors::Warning : EditorDesignTokens::Colors::Success;

	const std::string statsText = LOCAL_FMT("TimelineProfiler.StatsSummary",
		LOCAL("TimelineProfiler.Mean"), stats.meanMs, stats.p95Ms,
		LOCAL("TimelineProfiler.Max"), stats.maxMs);
	ImGui::TextUnformatted(statsText.c_str());
	ImGui::SameLine(0.0f, 0.0f);
	ImGui::TextColored(spikeColor, "%s: %zu", LOCAL_CSTR("TimelineProfiler.Spikes"), stats.spikeCount);

	if (m_CsvRecorder.IsRecording())
	{
		ImGui::SameLine();
		const std::string recText = LOCAL_FMT("TimelineProfiler.CsvRecording",
			m_CsvRecorder.GetRecordedCount(), m_CsvRecorder.GetTargetCount());
		ImGui::TextColored(EditorDesignTokens::Colors::Accent, "%s", recText.c_str());
	}
	else if (!m_CsvRecorder.GetResultPath().empty())
	{
		ImGui::SameLine();
		const std::string csvText = LOCAL_FMT("TimelineProfiler.CsvSaved", m_CsvRecorder.GetResultPath());
		ImGui::TextDisabled("%s", csvText.c_str());
	}
}

void Editor::TimelineProfilerPanel::DrawFrameHistogram()
{
	const float height = 74.0f;
	const ImVec2 avail = ImGui::GetContentRegionAvail();
	if (avail.x < 64.0f) return;

	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 size(avail.x, height);
	ImDrawList* drawList = ImGui::GetWindowDrawList();

	drawList->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y),
		ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::ChildBg), EditorDesignTokens::Rounding::Frame);

	const std::size_t count = m_RingBuffer.Size();
	const float maxGraphMs = std::max(m_SpikeThresholdMs * 1.5f, 40.0f);
	const float barW = size.x / static_cast<float>(std::max<std::size_t>(1, m_RingBuffer.Capacity()));

	// Threshold line
	const float thresholdY = origin.y + size.y - std::clamp(m_SpikeThresholdMs / maxGraphMs, 0.0f, 1.0f) * size.y;
	drawList->AddLine(ImVec2(origin.x, thresholdY), ImVec2(origin.x + size.x, thresholdY),
		ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::Warning), 1.0f);

	auto& input = Engine::InputManager::Get();
	const Engine::vec2 mouse = input.GetScreenMousePosition();
	const bool hovered = ImGui::IsWindowHovered() &&
		mouse.x >= origin.x && mouse.x <= origin.x + size.x && mouse.y >= origin.y && mouse.y <= origin.y + size.y;

	for (std::size_t i = 0; i < count; ++i)
	{
		const auto* f = m_RingBuffer.GetOrderedFrame(i);
		if (!f) continue;
		const float ms = std::max({ f->deltaMs, f->totalCpuMs, f->totalGpuMs });
		const float h = std::max(2.0f, std::clamp(ms / maxGraphMs, 0.0f, 1.0f) * size.y);
		const float x0 = origin.x + static_cast<float>(i) * barW;
		const float x1 = x0 + std::max(1.0f, barW - 0.5f);
		const float y0 = origin.y + size.y - h;
		const bool selected = (!m_InspectSpikeMode && static_cast<std::int64_t>(f->frameIndex) == m_SelectedFrameIndex);

		ImU32 color = f->isSpike
			? ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::Danger)
			: ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::Accent);
		if (selected) color = IM_COL32(255, 255, 255, 255);
		drawList->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, origin.y + size.y), color);

		if (hovered && mouse.x >= x0 && mouse.x < x0 + std::max(barW, 1.0f))
		{
			const std::string tip = LOCAL_FMT("TimelineProfiler.HistogramTooltip",
				f->frameIndex, f->totalCpuMs, f->totalGpuMs, f->deltaMs);
			ImGui::SetTooltip("%s", tip.c_str());
			if (input.IsMouseButtonDown(Engine::EMouseButton::Left))
			{
				m_AutoFollowLatest = false;
				m_InspectSpikeMode = false;
				m_SelectedFrameIndex = static_cast<std::int64_t>(f->frameIndex);
			}
		}
	}

	ImGui::Dummy(size);
}

void Editor::TimelineProfilerPanel::DrawTimelineCanvas()
{
	const auto* frame = ResolveInspectedFrame(m_RingBuffer, m_InspectSpikeMode, m_SelectedSpikeIndex, m_SelectedFrameIndex);
	if (!frame) return;

	const float labelColW = 140.0f;
	const float rulerH = 22.0f;
	const float laneH = 26.0f;
	const float laneGap = 4.0f;
	const std::vector<std::string> lanes = { "CPU: Main/Render", "CPU: Workers", "GPU: RenderGraph" };
	const float canvasH = rulerH + static_cast<float>(lanes.size()) * (laneH + laneGap) + 12.0f;

	const std::string frameSummary = LOCAL_FMT("TimelineProfiler.FrameSummary",
		LOCAL("TimelineProfiler.FrameLabel"), frame->frameIndex,
		frame->totalCpuMs, frame->totalGpuMs, frame->drawCalls,
		frame->isSpike ? " [SPIKE]" : "");
	ImGui::TextUnformatted(frameSummary.c_str());

	const ImVec2 avail = ImGui::GetContentRegionAvail();
	if (avail.x <= labelColW + 40.0f) return;

	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 totalSize(avail.x, canvasH);
	const float timelineX = origin.x + labelColW;
	const float timelineW = totalSize.x - labelColW;

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	drawList->AddRectFilled(origin, ImVec2(origin.x + totalSize.x, origin.y + totalSize.y),
		ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::WindowBg), EditorDesignTokens::Rounding::Frame);

	// Zoom / Pan interaction inside the canvas.
	auto& input = Engine::InputManager::Get();
	const Engine::vec2 mouse = input.GetScreenMousePosition();
	ImGui::InvisibleButton("##TimelineInteraction", totalSize);
	const bool hovered = ImGui::IsItemHovered();
	if (hovered)
	{
		const float wheel = input.GetMouseScrollDeltaY();
		if (std::abs(wheel) > 0.001f)
		{
			const float pivotMs = m_View.offsetMs + std::max(0.0f, mouse.x - timelineX) / m_View.pixelsPerMs;
			m_View.ZoomAt(wheel > 0.0f ? 1.18f : (1.0f / 1.18f), pivotMs);
		}
		if (input.IsMouseButtonDown(Engine::EMouseButton::Middle) || input.IsMouseButtonDown(Engine::EMouseButton::Right))
		{
			m_IsDraggingPan = true;
			m_LastDragPos = ImVec2(mouse.x, mouse.y);
		}
	}
	if (m_IsDraggingPan)
	{
		if (input.IsMouseButtonPressed(Engine::EMouseButton::Middle) || input.IsMouseButtonPressed(Engine::EMouseButton::Right))
		{
			const ImVec2 now(mouse.x, mouse.y);
			m_View.PanByPixels(now.x - m_LastDragPos.x);
			m_LastDragPos = now;
		}
		else
		{
			m_IsDraggingPan = false;
		}
	}

	// Millisecond ruler
	drawList->PushClipRect(ImVec2(timelineX, origin.y), ImVec2(timelineX + timelineW, origin.y + totalSize.y), true);
	const float visibleMs = timelineW / m_View.pixelsPerMs;
	float tickStepMs = 1.0f;
	if (visibleMs > 80.0f) tickStepMs = 10.0f;
	else if (visibleMs > 40.0f) tickStepMs = 5.0f;
	else if (visibleMs > 16.0f) tickStepMs = 2.0f;
	else if (visibleMs < 4.0f) tickStepMs = 0.25f;

	const float firstTick = std::floor(m_View.offsetMs / tickStepMs) * tickStepMs;
	for (float ms = firstTick; ms <= m_View.offsetMs + visibleMs + tickStepMs; ms += tickStepMs)
	{
		const float sx = timelineX + (ms - m_View.offsetMs) * m_View.pixelsPerMs;
		drawList->AddLine(ImVec2(sx, origin.y), ImVec2(sx, origin.y + totalSize.y), IM_COL32(255, 255, 255, 24), 1.0f);
		char buf[32];
		std::snprintf(buf, sizeof(buf), "%.2fms", ms);
		drawList->AddText(ImVec2(sx + 3.0f, origin.y + 3.0f), IM_COL32(190, 198, 210, 220), buf);
	}
	drawList->PopClipRect();

	// Swimlane backgrounds & labels
	for (std::size_t li = 0; li < lanes.size(); ++li)
	{
		const float ly = origin.y + rulerH + static_cast<float>(li) * (laneH + laneGap);
		drawList->AddRectFilled(ImVec2(origin.x, ly), ImVec2(origin.x + totalSize.x, ly + laneH),
			li % 2 == 0 ? IM_COL32(255, 255, 255, 10) : IM_COL32(255, 255, 255, 18));
		drawList->AddText(ImVec2(origin.x + 8.0f, ly + 5.0f), IM_COL32(220, 226, 235, 255), lanes[li].c_str());
	}

	// Spans
	drawList->PushClipRect(ImVec2(timelineX, origin.y + rulerH), ImVec2(timelineX + timelineW, origin.y + totalSize.y), true);
	for (const auto& span : frame->spans)
	{
		const auto found = std::find(lanes.begin(), lanes.end(), span.lane);
		if (found == lanes.end()) continue;
		const std::size_t li = static_cast<std::size_t>(found - lanes.begin());
		const float ly = origin.y + rulerH + static_cast<float>(li) * (laneH + laneGap) + 2.0f;
		const float x0 = timelineX + (span.startMs - m_View.offsetMs) * m_View.pixelsPerMs;
		const float x1 = x0 + std::max(2.0f, span.durationMs * m_View.pixelsPerMs);
		if (x1 < timelineX || x0 > timelineX + timelineW) continue;

		const ImVec2 bMin(x0, ly);
		const ImVec2 bMax(x1, ly + laneH - 4.0f);
		drawList->AddRectFilled(bMin, bMax, TimelineColorForPass(span, frame->isSpike), EditorDesignTokens::Rounding::Badge);
		drawList->AddRect(bMin, bMax, IM_COL32(0, 0, 0, 120), EditorDesignTokens::Rounding::Badge);

		if (x1 - x0 > 38.0f)
		{
			drawList->PushClipRect(bMin, bMax, true);
			drawList->AddText(ImVec2(x0 + 4.0f, ly + 3.0f), IM_COL32(255, 255, 255, 245), span.name.c_str());
			drawList->PopClipRect();
		}

		if (hovered && mouse.x >= bMin.x && mouse.x <= bMax.x && mouse.y >= bMin.y && mouse.y <= bMax.y)
		{
			const std::string spanTip = LOCAL_FMT("TimelineProfiler.SpanTooltip", span.name, span.lane, span.durationMs, span.startMs);
			ImGui::SetTooltip("%s", spanTip.c_str());
		}
	}
	drawList->PopClipRect();
}

void Editor::TimelineProfilerPanel::DrawBreakdownTable()
{
	const auto* frame = ResolveInspectedFrame(m_RingBuffer, m_InspectSpikeMode, m_SelectedSpikeIndex, m_SelectedFrameIndex);
	if (!frame) return;

	EditorUI::DrawSearchBar("TimelinePassFilter", m_FilterBuffer, sizeof(m_FilterBuffer), "TimelineProfiler.SearchPlaceholder");
	const std::string query = m_FilterBuffer;

	constexpr ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
		ImGuiTableFlags_Resizable | ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY;
	if (!ImGui::BeginTable("##TimelineBreakdown", 4, flags, ImVec2(0.0f, -FLT_MIN))) return;

	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn(LOCAL_CSTR("TimelineProfiler.ColPass"), ImGuiTableColumnFlags_WidthStretch, 0.45f);
	ImGui::TableSetupColumn(LOCAL_CSTR("TimelineProfiler.ColLane"), ImGuiTableColumnFlags_WidthFixed, 140.0f);
	ImGui::TableSetupColumn(LOCAL_CSTR("TimelineProfiler.ColStartMs"), ImGuiTableColumnFlags_WidthFixed, 86.0f);
	ImGui::TableSetupColumn(LOCAL_CSTR("TimelineProfiler.ColDurationMs"), ImGuiTableColumnFlags_WidthFixed, 96.0f);
	ImGui::TableHeadersRow();

	std::size_t shown = 0;
	for (const auto& span : frame->spans)
	{
		if (!query.empty() && !Engine::ContainsCaseInsensitiveAscii(span.name, query) &&
			!Engine::ContainsCaseInsensitiveAscii(span.lane, query))
			continue;
		++shown;
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::TextUnformatted(span.name.c_str());
		ImGui::TableSetColumnIndex(1);
		ImGui::TextUnformatted(span.lane.c_str());
		ImGui::TableSetColumnIndex(2);
		ImGui::Text("%.3f", span.startMs);
		ImGui::TableSetColumnIndex(3);
		ImGui::Text("%.3f", span.durationMs);
	}
	ImGui::EndTable();

	if (shown == 0)
		EditorUI::EmptyState("TimelineProfiler.SearchEmpty");
}
