#include "MetricsPanel.h"
#include "TimeManager.h"
#include "MetricsCardUI.h"
#include "EditorUI.h"
#include <cfloat>
#include <cstring>

namespace
{
    struct MetricsPanelPluginState
    {
        std::uint8_t SelectedDomain;
        std::uint8_t Paused;
    };
}

std::vector<std::byte> MetricsPanel::CapturePluginState() const
{
    const MetricsPanelPluginState state{ static_cast<std::uint8_t>(m_SelectedDomain),
        static_cast<std::uint8_t>(m_Paused) };
    std::vector<std::byte> bytes(sizeof(state));
    std::memcpy(bytes.data(), &state, sizeof(state));
    return bytes;
}

bool MetricsPanel::RestorePluginState(const void* state, std::size_t stateSize)
{
    if (!state || stateSize != sizeof(MetricsPanelPluginState))
        return false;

    MetricsPanelPluginState snapshot{};
    std::memcpy(&snapshot, state, sizeof(snapshot));
    if (snapshot.SelectedDomain > static_cast<std::uint8_t>(EMetricsDomain::Network) || snapshot.Paused > 1)
        return false;

    m_SelectedDomain = static_cast<EMetricsDomain>(snapshot.SelectedDomain);
    m_Paused = snapshot.Paused != 0;
    return true;
}

void MetricsPanel::Update(float dt)
{
    if (m_Paused)
        return;

    m_ResourceMetrics.Update(dt);
    m_RenderMetrics.Update(dt);
    m_FrameMetrics.Update(dt, Engine::TimeManager::Get().GetTargetFPS());
    m_Capture.Sample(dt);
}

void MetricsPanel::Draw(const PanelHostServicesV2& host)
{
    m_RenderMetrics.SetHost(&host);
    if (!m_Paused)
        m_EngineTaskMetrics.Update(host);
    DrawToolbar(host);
    DrawCaptureControls();
    ImGui::Separator();
    DrawDashboardCards();

    if (m_SelectedDomain != EMetricsDomain::None)
    {
        ImGui::Spacing();
        ImGui::Separator();
        DrawDetailedInspectionView();
    }
}

void MetricsPanel::DrawToolbar(const PanelHostServicesV2& host)
{
    const auto pause = LOCAL("Metrics.PauseCapture");
    const auto reset = LOCAL("Metrics.ResetHistory");
    const auto& style = ImGui::GetStyle();
    const float available = ImGui::GetContentRegionAvail().x;
    const float pauseWidth = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(pause.c_str()).x;
    const bool pauseFits = pauseWidth <= available;
    ImGui::Checkbox((pauseFits ? pause + "###Metrics.PauseCapture" : "###Metrics.PauseCapture").c_str(), &m_Paused);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", LOCAL_CSTR("Metrics.PauseHint"));

    if (!pauseFits)
        ImGui::TextWrapped("%s", pause.c_str());
    else if (pauseWidth + style.ItemSpacing.x + MetricsCardUI::ButtonWidth(reset.c_str()) <= available)
        ImGui::SameLine();
    if (MetricsCardUI::Button("Metrics.ResetHistory", reset.c_str()))
    {
        m_FrameMetrics.ResetHistory();
        m_RenderMetrics.ResetHistory();
        m_EngineTaskMetrics.ResetReferenceHistory(host);
    }
}

void MetricsPanel::DrawCaptureControls()
{
    ImGui::Spacing();
    if (!ImGui::CollapsingHeader(LOCAL_LABEL("Metrics.CaptureSection").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        return;

    const bool recording = m_Capture.IsRecording();
    if (EditorUI::BeginPropertyTable("MetricsCaptureSettings", EditorUI::InspectorPropertyTableStyle()))
    {
        ImGui::BeginDisabled(recording);
        EditorUI::PropertyRow("Metrics.CaptureFrames");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputInt("##CaptureFrames", &m_CaptureFrames, 0, 0);
        m_CaptureFrames = std::clamp(m_CaptureFrames, 1, static_cast<int>(PerfCaptureRecorder::MaxFrames));

        EditorUI::PropertyRow("Metrics.CaptureLabel");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##CaptureLabel", LOCAL_CSTR("Metrics.CaptureLabelHint"), m_CaptureLabel, sizeof(m_CaptureLabel));
        ImGui::EndDisabled();

        EditorUI::PropertyRow("Metrics.CaptureStatus");
        if (recording)
        {
            const float target = static_cast<float>(std::max(1u, m_Capture.GetTargetCount()));
            const auto overlay = LOCAL_FMT("Metrics.CaptureProgress", m_Capture.GetRecordedCount(), m_Capture.GetTargetCount());
            ImGui::ProgressBar(static_cast<float>(m_Capture.GetRecordedCount()) / target, ImVec2(-FLT_MIN, 0.0f), overlay.c_str());
        }
        else if (!m_Capture.GetError().empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.5f, 0.2f, 1.0f));
            ImGui::TextWrapped("%s", LOCAL_FMT("Metrics.CaptureFailed", m_Capture.GetError()).c_str());
            ImGui::PopStyleColor();
        }
        else if (!m_Capture.GetResultPath().empty())
        {
            EditorUI::ReadOnlyTextField("##CaptureResultPath", m_Capture.GetResultPath().c_str());
        }
        else
        {
            ImGui::TextDisabled("%s", LOCAL_CSTR("Metrics.CaptureIdle"));
        }
        EditorUI::EndPropertyTable();
    }

    // 녹화 중에는 같은 자리의 버튼이 중지(저장) 버튼이 된다.
    EditorUI::TextButtonOptions button;
    button.FullWidth = true;
    button.TooltipKey = "Metrics.CaptureHint";
    if (recording)
    {
        if (EditorUI::TextButton("MetricsCaptureStop", "Metrics.CaptureStop", button))
            m_Capture.Stop();
    }
    else
    {
        button.Style = EditorUI::EButtonStyle::Primary;
        if (EditorUI::TextButton("MetricsCaptureStart", "Metrics.CaptureStart", button))
            m_Capture.Start(static_cast<std::uint32_t>(m_CaptureFrames), m_CaptureLabel);
    }

    // 마지막 기록의 요약. CSV 끝의 요약 주석과 같은 값이다.
    const auto& summary = m_Capture.GetSummary();
    if (recording || summary.empty())
        return;

    ImGui::Spacing();
    ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", LOCAL_CSTR("Metrics.CaptureResult"));
    if (EditorUI::BeginSettingsTable("MetricsCaptureSummary", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
    {
        const float valueWidth = ImGui::GetFontSize() * 5.0f;
        ImGui::TableSetupColumn(LOCAL_LABEL("Metrics.CaptureColMetric").c_str(), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(LOCAL_LABEL("Metrics.CaptureColMean").c_str(), ImGuiTableColumnFlags_WidthFixed, valueWidth);
        ImGui::TableSetupColumn(LOCAL_LABEL("Metrics.CaptureColP95").c_str(), ImGuiTableColumnFlags_WidthFixed, valueWidth);
        ImGui::TableSetupColumn(LOCAL_LABEL("Metrics.CaptureColMax").c_str(), ImGuiTableColumnFlags_WidthFixed, valueWidth);
        ImGui::TableHeadersRow();
        for (const auto& row : summary)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            EditorUI::TextEllipsis(LOCAL_CSTR(row.LabelKey));
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%.3f", row.Mean);
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%.3f", row.P95);
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%.3f", row.Max);
        }
        EditorUI::EndSettingsTable();
    }
}

void MetricsPanel::DrawDashboardCards()
{
    const float availableWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const auto& style = ImGui::GetStyle();
    const float spacing = style.ItemSpacing.x;
    const float actionWidth = std::max(MetricsCardUI::ButtonWidth(LOCAL_CSTR("Metrics.ViewDetails")),
        MetricsCardUI::ButtonWidth(LOCAL_CSTR("Metrics.CloseDetail")));
    const float minimumWidth = std::max(ImGui::GetFontSize() * 14.0f, actionWidth) + 2.0f * style.WindowPadding.x;
    const int columns = std::clamp(static_cast<int>((availableWidth + spacing) / (minimumWidth + spacing)), 1, 4);

    const float cardWidth = (availableWidth - spacing * (columns - 1)) / static_cast<float>(columns);

    int cardIndex = 0;
    const auto drawCard = [&](EMetricsDomain domain, const auto& widget)
        {
            if (cardIndex > 0 && cardIndex % columns != 0)
                ImGui::SameLine();
            ++cardIndex;

            const bool selected = m_SelectedDomain == domain;
            if (widget.DrawCard(cardWidth, selected))
                m_SelectedDomain = selected ? EMetricsDomain::None : domain;
        };

    drawCard(EMetricsDomain::Performance, m_FrameMetrics);
    drawCard(EMetricsDomain::Rendering, m_RenderMetrics);
    drawCard(EMetricsDomain::Memory, m_ResourceMetrics);
    drawCard(EMetricsDomain::EngineTasks, m_EngineTaskMetrics);
    drawCard(EMetricsDomain::Network, m_NetworkMetrics);
}

void MetricsPanel::DrawDetailedInspectionView()
{
    const auto drawDetails = [this](const char* titleKey, const auto& widget)
        {
            const auto title = ">> " + LOCAL(titleKey);
            const auto close = LOCAL("Metrics.CloseDetailX");
            const float start = ImGui::GetCursorPosX();
            const float available = ImGui::GetContentRegionAvail().x;
            const float closeWidth = MetricsCardUI::ButtonWidth(close.c_str());
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "%s", title.c_str());
            ImGui::PopTextWrapPos();
            const float titleWidth = ImGui::CalcTextSize(title.c_str()).x;
            if (titleWidth > available)
                MetricsCardUI::ShowFullTextOnHover(title.c_str());
            if (titleWidth + ImGui::GetStyle().ItemSpacing.x + closeWidth <= available)
                ImGui::SameLine(start + available - closeWidth);
            if (MetricsCardUI::Button("Metrics.CloseDetailX", close.c_str()))
            {
                m_SelectedDomain = EMetricsDomain::None;
                return;
            }

            ImGui::Separator();
            ImGui::Spacing();
            ImGui::PushTextWrapPos(0.0f);
            widget.DrawDetails();
            ImGui::PopTextWrapPos();
        };

    switch (m_SelectedDomain)
    {
    case EMetricsDomain::Performance:
        drawDetails("Metrics.DetailPerformance", m_FrameMetrics);
        break;
    case EMetricsDomain::Rendering:
        drawDetails("Metrics.DetailRendering", m_RenderMetrics);
        break;
    case EMetricsDomain::Memory:
        drawDetails("Metrics.DetailMemory", m_ResourceMetrics);
        break;
    case EMetricsDomain::EngineTasks:
        drawDetails("Metrics.DetailTasks", m_EngineTaskMetrics);
        break;
    case EMetricsDomain::Network:
        drawDetails("Metrics.DetailNetwork", m_NetworkMetrics);
        break;
    case EMetricsDomain::None:
        break;
    }
}
