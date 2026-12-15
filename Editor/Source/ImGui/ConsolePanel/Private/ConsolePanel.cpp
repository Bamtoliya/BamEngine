#include "ConsolePanel.h"
#include "EditorUI.h"
#include "ImGuiSplitter.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace
{
    template <typename T>
    void AppendValue(std::vector<std::byte>& output, const T& value)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        const auto offset = output.size();
        output.resize(offset + sizeof(T));
        std::memcpy(output.data() + offset, &value, sizeof(T));
    }

    void AppendString(std::vector<std::byte>& output, const std::string& value)
    {
        const auto length = static_cast<std::uint32_t>(value.size());
        AppendValue(output, length);
        const auto offset = output.size();
        output.resize(offset + length);
        if (length > 0)
            std::memcpy(output.data() + offset, value.data(), length);
    }

    class StateReader
    {
    public:
        StateReader(const void* data, std::size_t size)
            : m_Data(static_cast<const std::byte*>(data)), m_Size(size)
        {
        }

        template <typename T>
        bool Read(T& value)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            if (m_Size - m_Offset < sizeof(T))
                return false;
            std::memcpy(&value, m_Data + m_Offset, sizeof(T));
            m_Offset += sizeof(T);
            return true;
        }

        bool ReadString(std::string& value)
        {
            std::uint32_t length = 0;
            if (!Read(length) || length > m_Size - m_Offset)
                return false;
            value.assign(reinterpret_cast<const char*>(m_Data + m_Offset), length);
            m_Offset += length;
            return true;
        }

        bool IsAtEnd() const { return m_Offset == m_Size; }

    private:
        const std::byte* m_Data;
        std::size_t m_Size;
        std::size_t m_Offset = 0;
    };
}

#pragma region Loop
void ConsolePanel::Draw(bool isRightMouseButtonDown)
{
    m_IsRightMouseButtonDown = isRightMouseButtonDown;  
    if (Engine::LocalizationManager::IsCreated())
    {
        const auto activeLang = Engine::LocalizationManager::Get().GetCurrentLanguage();
        if (!m_LanguageInitialized)
        {
            m_CurrentLanguage = activeLang;
            m_LanguageInitialized = true;
        }
        else if (m_CurrentLanguage != activeLang)
        {
            m_CurrentLanguage = activeLang;
            OnLanguageChanged(activeLang);
        }
    }
    DrawOptions();

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.4f);
    DrawSourceFilter();
    ImGui::SameLine();
    DrawSearch();

    RebuildVisibleRows();
    DrawStatus();

    ImGui::Separator();
    DrawLog();
    DrawCommandInputBar();
}

void ConsolePanel::Update(float /*dt*/)
{
    auto batch = Engine::Logger::DrainPendingEntries();
    m_DroppedCount += batch.DroppedCount;
    if (!batch.Entries.empty())
        m_HasNewEntries = true;
    for (auto& entry : batch.Entries)
    {
        ConsoleItem item;
        item.DisplayText = BuildDisplayText(entry);
        item.TimeString = FormatTime(entry.Timestamp);
        // 테이블 목록 행 높이 고정을 위해 줄바꿈/탭을 공백으로 치환 (클리퍼 튕김 원천 차단)
        item.SingleLineMessage = entry.Message;
        for (char& ch : item.SingleLineMessage)
        {
            if (ch == '\n' || ch == '\r' || ch == '\t')
                ch = ' ';
        }
        item.Entry = std::move(entry);
        m_Items.push_back(std::move(item));
        if (m_Items.size() > MAX_CONSOLE_ITEMS)
        {
            m_Items.pop_front();
            ++m_EvictedCount;
        }
    }
}
#pragma endregion

void ConsolePanel::ClearLog()
{
    m_Items.clear();
    m_VisibleRows.clear();
    m_SelectedRowIndex = -1;

    m_DroppedCount = 0;
    m_EvictedCount = 0;

    m_HasNewEntries = false;
    m_ScrollToBottom = false;
}

void ConsolePanel::DrawOptions()
{
    if (EditorUI::IconButton("ClearLog", ICON_FA_TRASH, "Console.ClearHistory"))
        ClearLog();

    EditorUI::IconButtonOptions options;
    options.Active = m_AutoScroll;
    options.SameLine = true;
    if (EditorUI::IconButton("AutoScroll", ICON_FA_ANGLES_DOWN,
        m_AutoScroll ? "Console.AutoScrollOn" : "Console.AutoScrollOff", options))
    {
        m_AutoScroll = !m_AutoScroll;
        if (m_AutoScroll)
            m_ScrollToBottom = true;
    }

    const float filterWidth = ImGui::GetFontSize() * 9.5f;
    EditorUI::SameLineIfFits(filterWidth);
    ImGui::SetNextItemWidth(std::min(filterWidth, std::max(1.0f, ImGui::GetContentRegionAvail().x)));
    DrawLevelFilter();
    const auto collapseLabel = LOCAL_LABEL("Console.CollapseDuplicates");
    const float checkboxWidth = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
        ImGui::CalcTextSize(collapseLabel.c_str(), nullptr, true).x;
    EditorUI::SameLineIfFits(checkboxWidth);
    ImGui::Checkbox(collapseLabel.c_str(), &m_CollapseDuplicates);
}

void ConsolePanel::DrawLevelFilter()
{
    int selectedCount = 0;

    for (bool enabled : m_ShowLevels)
    {
        if (enabled)
            ++selectedCount;
    }

    const auto preview = LOCAL_FMT("Console.Levels", selectedCount, m_ShowLevels.size());

    if (ImGui::BeginCombo("##LogLevels", preview.c_str()))
    {
        if (ImGui::Button(LOCAL_LABEL("EditorCommon.All").c_str()))
            m_ShowLevels.fill(true);

        ImGui::SameLine();

        if (ImGui::Button(LOCAL_LABEL("EditorCommon.None").c_str()))
            m_ShowLevels.fill(false);

        ImGui::Separator();

        for (std::size_t i = 0; i < m_ShowLevels.size(); ++i)
        {
            const auto level = static_cast<Engine::ELogLevel>(i);

            ImGui::PushStyleColor(ImGuiCol_Text, LevelColor(level));

            const std::string label = fmt::format("{} {}###Level_{}", LevelIcon(level), LOCAL("LogLevel." + std::string(LevelName(level))), static_cast<int>(level));
            ImGui::Checkbox(label.c_str(), &m_ShowLevels[i]);

            ImGui::PopStyleColor();
        }

        ImGui::EndCombo();
    }
}

void ConsolePanel::DrawSourceFilter()
{
    std::string preview = LOCAL("Console.AllSources");
    if (m_SourceFilter.has_value())
        preview = m_SourceFilter->empty() ? LOCAL("Console.EmptySource") : *m_SourceFilter;

    if (!ImGui::BeginCombo("##LogSources", preview.c_str()))
        return;

    if (ImGui::Selectable(LOCAL_LABEL("Console.AllSources").c_str(), !m_SourceFilter.has_value()))
        m_SourceFilter.reset();

    ImGui::Separator();

    std::set<std::string> sources;
    for (const auto& item : m_Items)
        sources.insert(item.Entry.Source);

    // 해당 주체의 로그가 기록에서 사라져도 현재 선택은 유지합니다.
    if (m_SourceFilter.has_value())
        sources.insert(*m_SourceFilter);

    for (const auto& source : sources)
    {
        const bool selected = m_SourceFilter.has_value() && *m_SourceFilter == source;
        const std::string displayName = source.empty() ? LOCAL("Console.EmptySource") : source;
        const std::string label = displayName + "###SourceOption";

        ImGui::PushID(source.c_str());
        if (ImGui::Selectable(label.c_str(), selected))
            m_SourceFilter = source;
        ImGui::PopID();
    }

    ImGui::EndCombo();
}

void ConsolePanel::DrawSearch()
{
    if (EditorUI::SearchBar("ConsoleSearch", m_Filter.InputBuf, IM_ARRAYSIZE(m_Filter.InputBuf)))
    {
        m_Filter.Build();
    }
}

void ConsolePanel::DrawStatus()
{
    const auto status = LOCAL_FMT("Console.Status", m_VisibleRows.size(), m_Items.size(), m_DroppedCount, m_EvictedCount);

    // 패널이 좁아지면 상태 텍스트는 줄바꿈합니다.
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(status.c_str());
    ImGui::PopTextWrapPos();
}

std::string ConsolePanel::FormatTime(const std::chrono::system_clock::time_point& timestamp)
{
    const auto seconds = std::chrono::time_point_cast<std::chrono::seconds>(timestamp);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(timestamp - seconds).count();
    const auto time = std::chrono::system_clock::to_time_t(seconds);
    std::tm localTime{};
    char timeText[16] = "??:??:??";
    if (::localtime_s(&localTime, &time) == 0)
        std::strftime(timeText, sizeof(timeText), "%H:%M:%S", &localTime);
    return fmt::format("{}.{:03}", timeText, milliseconds);
}
void ConsolePanel::DrawLevelBadge(Engine::ELogLevel level)
{
    const std::string name = LOCAL("LogLevel." + std::string(LevelName(level)));
    const char* icon = LevelIcon(level);
    const ImVec4 color = LevelColor(level);
    const float iconWidth = ImGui::CalcTextSize(icon).x;
    const float textWidth = ImGui::CalcTextSize(name.c_str()).x;
    const float padX = 6.0f;
    const float padY = 2.0f;
    const float spacing = 4.0f;
    const float totalWidth = padX * 2.0f + iconWidth + spacing + textWidth;
    const float badgeHeight = ImGui::GetTextLineHeight() + padY * 2.0f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 badgeMin = pos;
    const ImVec2 badgeMax = ImVec2(pos.x + totalWidth, pos.y + badgeHeight);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(badgeMin, badgeMax,
        ImGui::GetColorU32(ImVec4(color.x, color.y, color.z, 0.16f)), 4.0f);
    drawList->AddRect(badgeMin, badgeMax,
        ImGui::GetColorU32(ImVec4(color.x, color.y, color.z, 0.55f)), 4.0f, 0, 1.0f);
    drawList->AddText(ImVec2(badgeMin.x + padX, badgeMin.y + padY), ImGui::GetColorU32(color), icon);
    drawList->AddText(ImVec2(badgeMin.x + padX + iconWidth + spacing, badgeMin.y + padY),
        ImGui::GetColorU32(color), name.c_str());
    ImGui::Dummy(ImVec2(totalWidth, badgeHeight));
}
void ConsolePanel::DrawCategoryBadge(std::string_view category)
{
    if (category.empty()) return;
    const char* icon = CategoryIcon(category);
    const float iconWidth = ImGui::CalcTextSize(icon).x;
    const float textWidth = ImGui::CalcTextSize(category.data(), category.data() + category.size()).x;
    const float padX = 6.0f;
    const float padY = 2.0f;
    const float spacing = 4.0f;
    const float totalWidth = padX * 2.0f + iconWidth + spacing + textWidth;
    const float badgeHeight = ImGui::GetTextLineHeight() + padY * 2.0f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 badgeMin = pos;
    const ImVec2 badgeMax = ImVec2(pos.x + totalWidth, pos.y + badgeHeight);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(badgeMin, badgeMax,
        ImGui::GetColorU32(ImVec4(0.20f, 0.30f, 0.45f, 0.25f)), 4.0f);
    drawList->AddRect(badgeMin, badgeMax,
        ImGui::GetColorU32(ImVec4(0.40f, 0.60f, 0.85f, 0.45f)), 4.0f, 0, 1.0f);
    drawList->AddText(ImVec2(badgeMin.x + padX, badgeMin.y + padY),
        ImGui::GetColorU32(ImVec4(0.65f, 0.80f, 1.0f, 1.0f)), icon);
    drawList->AddText(ImVec2(badgeMin.x + padX + iconWidth + spacing, badgeMin.y + padY),
        ImGui::GetColorU32(ImVec4(0.82f, 0.90f, 1.0f, 1.0f)), category.data(), category.data() + category.size());
    ImGui::Dummy(ImVec2(totalWidth, badgeHeight));
}
void ConsolePanel::DrawRepeatBadge(std::uint32_t count, bool capped)
{
    const std::string text = fmt::format("×{}{}", count, capped ? "+" : "");
    const float textWidth = ImGui::CalcTextSize(text.c_str()).x;
    const float padX = 6.0f;
    const float padY = 2.0f;
    const float totalWidth = padX * 2.0f + textWidth;
    const float badgeHeight = ImGui::GetTextLineHeight() + padY * 2.0f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 badgeMin = pos;
    const ImVec2 badgeMax = ImVec2(pos.x + totalWidth, pos.y + badgeHeight);
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(badgeMin, badgeMax,
        ImGui::GetColorU32(ImVec4(0.95f, 0.50f, 0.10f, 0.28f)), 8.0f);
    drawList->AddRect(badgeMin, badgeMax,
        ImGui::GetColorU32(ImVec4(1.00f, 0.65f, 0.20f, 0.65f)), 8.0f, 0, 1.0f);
    drawList->AddText(ImVec2(badgeMin.x + padX, badgeMin.y + padY),
        ImGui::GetColorU32(ImVec4(1.0f, 0.85f, 0.35f, 1.0f)), text.c_str());
    ImGui::Dummy(ImVec2(totalWidth, badgeHeight));
}

void ConsolePanel::DrawLog()
{
    const float rowHeight = ImGui::GetTextLineHeight() + 8.0f;
    const bool hasSelection = (m_SelectedRowIndex >= 0 && m_SelectedRowIndex < static_cast<int>(m_Items.size()));
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 1.0f || avail.y < 1.0f)
        return;

    const float contentWidth = std::floor(avail.x);
    const float commandBarReserve = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y + 4.0f;
    const float totalAvailY = std::max(1.0f, avail.y - commandBarReserve);
    if (totalAvailY < 1.0f) return;

    const float minTableHeight = (std::max)(60.0f, rowHeight * 2.0f);
    const float minDetailHeight = 60.0f;
    const float detailOverhead = Editor::GetSplitterExtent();
    const float maxDetailHeight = totalAvailY - minTableHeight - detailOverhead;
    const bool showDetail = hasSelection && maxDetailHeight >= minDetailHeight;

    const float activeDetailHeight = showDetail
        ? std::clamp(m_DetailViewHeight, minDetailHeight, maxDetailHeight) : 0.0f;

    const float tableHeight = totalAvailY - activeDetailHeight - (showDetail ? detailOverhead : 0.0f);

    const ImGuiTableFlags tableFlags =
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_SizingFixedFit;
    const ImVec2 tableSize(contentWidth, tableHeight);

    if (ImGui::BeginTable("ConsoleLogTable", 4, tableFlags, tableSize))
    {
        const bool wasAtBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(LOCAL_CSTR("Console.ColTimeLevel"), ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableSetupColumn(LOCAL_CSTR("Console.ColCategory"), ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn(LOCAL_CSTR("Console.ColMessage"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(LOCAL_CSTR("Console.ColSource"), ImGuiTableColumnFlags_WidthFixed, 150.0f);
        ImGui::TableHeadersRow();

        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(m_VisibleRows.size()));
        while (clipper.Step())
        {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
                DrawLogItem(m_VisibleRows[row], rowHeight);
        }

        const bool followNewEntries = m_AutoScroll && m_HasNewEntries && wasAtBottom;
        if (m_ScrollToBottom || followNewEntries)
            ImGui::SetScrollHereY(1.0f);

        m_ScrollToBottom = false;
        m_HasNewEntries = false;
        ImGui::EndTable();
    }

    // ── 하단 로그 상세 보기 창 및 상하 인터랙티브 스플리터 ──
    if (showDetail)
    {
        float resizedTableHeight = tableHeight;
        float resizedDetailHeight = activeDetailHeight;
        const bool dragging = Editor::SplitterH("##ConsoleDetailSplitter", &resizedTableHeight, &resizedDetailHeight,
            minTableHeight, minDetailHeight, contentWidth);

        if (dragging && resizedDetailHeight != activeDetailHeight)
            m_DetailViewHeight = resizedDetailHeight;

        // 2. 상세 뷰 본문
        const auto& selected = m_Items[m_SelectedRowIndex];
        if (ImGui::BeginChild("LogDetailView", ImVec2(contentWidth, activeDetailHeight), true, ImGuiWindowFlags_None))
        {
            // 상단 메타 정보 헤더
            DrawLevelBadge(selected.Entry.Level);
            ImGui::SameLine(0.0f, 6.0f);
            if (!selected.Entry.Category.empty())
            {
                DrawCategoryBadge(selected.Entry.Category);
                ImGui::SameLine(0.0f, 6.0f);
            }
            if (!selected.Entry.FileName.empty())
            {
                ImGui::AlignTextToFramePadding();
                const auto meta = fmt::format("{} | {}:{}", selected.TimeString, selected.Entry.FileName, selected.Entry.Line);
                EditorUI::TextEllipsisDisabled(meta.c_str());
            }

            // 우측 상단 액션 버튼: [복사], [✕ 닫기]
            const auto& style = ImGui::GetStyle();
            EditorUI::TextButtonOptions copyOptions;
            copyOptions.Icon = ICON_FA_COPY;
            copyOptions.TooltipKey = "Console.CopyHint";
            EditorUI::IconButtonOptions closeOptions;
            closeOptions.Compact = true;
            closeOptions.NoWrap = true;

            const float copyWidth = EditorUI::GetTextButtonSize(LOCAL_CSTR("EditorCommon.Copy"), copyOptions).x;
            const float closeWidth = EditorUI::GetIconButtonSize(ICON_FA_XMARK, true).x;
            const float buttonsWidth = copyWidth + style.ItemSpacing.x + closeWidth;

            const float availableWidth = ImGui::GetContentRegionAvail().x;
            const float leftX = ImGui::GetCursorScreenPos().x;
            const float buttonsX = leftX + std::max(0.0f, availableWidth - buttonsWidth);
            const bool buttonsFit = buttonsWidth <= availableWidth;

            if (buttonsFit && ImGui::GetItemRectMax().x + style.ItemSpacing.x <= buttonsX)
                ImGui::SameLine();

            ImGui::SetCursorScreenPos(ImVec2(buttonsX, ImGui::GetCursorScreenPos().y));

            if (EditorUI::TextButton("CopyDetail", "EditorCommon.Copy", copyOptions))
                ImGui::SetClipboardText(selected.Entry.Message.c_str());

            if (buttonsFit)
                ImGui::SameLine();

            if (EditorUI::IconButton("CloseDetail", ICON_FA_XMARK, "EditorCommon.Close", closeOptions))
                m_SelectedRowIndex = -1;

            ImGui::Separator();

            // 메시지 전문 출력 (줄바꿈이 온전히 보존되며 가로/세로 스크롤 가능)
            ImGui::PushStyleColor(ImGuiCol_Text, LevelColor(selected.Entry.Level));
            ImGui::TextWrapped("%s", selected.Entry.Message.c_str());
            ImGui::PopStyleColor();

            if (ImGui::IsWindowHovered() && m_IsRightMouseButtonDown)
                ImGui::SetClipboardText(selected.Entry.Message.c_str());
        }
        ImGui::EndChild();
    }
}
void ConsolePanel::DrawLogItem(const ConsoleRow& row, float rowHeight)
{
    const auto& item = m_Items[row.ItemIndex];
    const auto& entry = item.Entry;
    const bool isSelected = (m_SelectedRowIndex == static_cast<int>(row.ItemIndex));
    ImGui::TableNextRow(ImGuiTableRowFlags_None, rowHeight);
    // 컬럼 0: 레벨 캡슐 배지 + 시간
    ImGui::TableNextColumn();
    const ImVec2 cellPos = ImGui::GetCursorScreenPos();
    ImGui::PushID(static_cast<int>(row.ItemIndex));
    if (ImGui::Selectable("##RowSelect", isSelected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, rowHeight)))
    {
        m_SelectedRowIndex = static_cast<int>(row.ItemIndex);
    }
    const bool isHovered = ImGui::IsItemHovered();
    ImGui::PopID();
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorScreenPos(ImVec2(cellPos.x + 4.0f, cellPos.y + 4.0f));
    DrawLevelBadge(entry.Level);
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", item.TimeString.c_str());
    // 컬럼 1: 카테고리 태그 배지
    ImGui::TableNextColumn();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 2.0f);
    DrawCategoryBadge(entry.Category);
    // 컬럼 2: 본문 메시지 (줄바꿈이 공백으로 치환된 1줄 요약본을 출력하여 행 높이 완벽 보장)
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    if (m_CollapseDuplicates && (row.RepeatCount > 1 || row.CountCapped))
    {
        DrawRepeatBadge(row.RepeatCount, row.CountCapped);
        ImGui::SameLine(0.0f, 6.0f);
    }
    ImGui::PushStyleColor(ImGuiCol_Text, LevelColor(entry.Level));
    const std::string displayMsg = EditorUI::EllipsizeText(item.SingleLineMessage.c_str(), std::max(1.0f, ImGui::GetContentRegionAvail().x));
    ImGui::TextUnformatted(displayMsg.c_str());
    ImGui::PopStyleColor();
    // 컬럼 3: 소스 코드 파일:라인
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    if (!entry.FileName.empty())
    {
        const auto source = fmt::format("{}:{}", entry.FileName, entry.Line);
        const std::string displaySource = EditorUI::EllipsizeText(source.c_str(), std::max(1.0f, ImGui::GetContentRegionAvail().x));
        ImGui::TextDisabled("%s", displaySource.c_str());
    }
    // 마우스 호버 시 툴팁 및 우클릭 복사
    if (isHovered)
    {
        if (m_IsRightMouseButtonDown)
            ImGui::SetClipboardText(entry.Message.c_str());
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 45.0f);
        ImGui::TextUnformatted(entry.Message.c_str());
        ImGui::Separator();
        const auto source = fmt::format("{}:{}", entry.FileName, entry.Line);
        ImGui::TextUnformatted(source.c_str());
        ImGui::TextUnformatted(LOCAL_CSTR("Console.CopyHint"));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void ConsolePanel::RefreshCommandCompletions()
{
    std::string_view raw(m_CommandInput);
    std::size_t i = 0;
    while (i < raw.size() && std::isspace(static_cast<unsigned char>(raw[i])))
        ++i;
    const std::size_t start = i;
    while (i < raw.size() && !std::isspace(static_cast<unsigned char>(raw[i])))
        ++i;

    m_CommandCompletions = Engine::ConsoleRegistry::Get().GetCompletions(raw.substr(start, i - start), 8);
    if (m_SelectedCompletion >= static_cast<int>(m_CommandCompletions.size()))
        m_SelectedCompletion = 0;
}

void ConsolePanel::ExecuteConsoleCommand(std::string_view rawLine)
{
    if (rawLine.empty())
        return;

    BAM_LOG(Info, "Console", "Command", "> {}", rawLine);
    const auto result = Engine::ConsoleRegistry::Get().ExecuteLine(rawLine, true);
    for (const auto& line : result.OutputLines)
    {
        if (result.Succeeded())
            BAM_LOG(Info, "Console", "Command", "{}", line);
        else
            BAM_LOG(Warn, "Console", "Command", "{}", line);
    }

    // 'clear' 명령 입력 시 현재 로그 뷰어도 함께 정리
    std::string_view trimmed = rawLine;
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) trimmed.remove_prefix(1);
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.back()))) trimmed.remove_suffix(1);
    if (trimmed == "clear")
        ClearLog();

    m_CommandHistoryCursor = -1;
    m_CommandHistoryDraft.clear();
    m_ScrollToBottom = true;
}

int ConsolePanel::CommandInputCallback(ImGuiInputTextCallbackData* data)
{
    auto* self = static_cast<ConsolePanel*>(data->UserData);
    if (!self)
        return 0;

    if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion)
    {
        self->RefreshCommandCompletions();
        if (!self->m_CommandCompletions.empty())
        {
            const int idx = std::clamp(self->m_SelectedCompletion, 0, static_cast<int>(self->m_CommandCompletions.size()) - 1);
            const std::string completed = self->m_CommandCompletions[static_cast<std::size_t>(idx)].Name + " ";
            data->DeleteChars(0, data->BufTextLen);
            data->InsertChars(0, completed.c_str());
            self->m_SelectedCompletion = (idx + 1) % static_cast<int>(self->m_CommandCompletions.size());
        }
    }
    else if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory)
    {
        const auto history = Engine::ConsoleRegistry::Get().GetHistory();
        if (history.empty())
            return 0;

        if (data->EventKey == ImGuiKey_UpArrow)
        {
            if (self->m_CommandHistoryCursor < 0)
            {
                self->m_CommandHistoryDraft.assign(data->Buf, static_cast<std::size_t>(data->BufTextLen));
                self->m_CommandHistoryCursor = static_cast<int>(history.size()) - 1;
            }
            else if (self->m_CommandHistoryCursor > 0)
            {
                --self->m_CommandHistoryCursor;
            }
        }
        else if (data->EventKey == ImGuiKey_DownArrow)
        {
            if (self->m_CommandHistoryCursor >= 0)
            {
                ++self->m_CommandHistoryCursor;
                if (self->m_CommandHistoryCursor >= static_cast<int>(history.size()))
                    self->m_CommandHistoryCursor = -1;
            }
        }

        const std::string& target = (self->m_CommandHistoryCursor >= 0)
            ? history[static_cast<std::size_t>(self->m_CommandHistoryCursor)]
            : self->m_CommandHistoryDraft;
        data->DeleteChars(0, data->BufTextLen);
        data->InsertChars(0, target.c_str());
    }
    return 0;
}

void ConsolePanel::DrawCommandInputBar()
{
    ImGui::Separator();

    const float runWidth = EditorUI::GetTextButtonSize(LOCAL_CSTR("Console.Run")).x;
    const float inputWidth = std::max(100.0f, ImGui::GetContentRegionAvail().x - runWidth - ImGui::GetStyle().ItemSpacing.x);

    if (m_FocusCommandInput)
    {
        ImGui::SetKeyboardFocusHere();
        m_FocusCommandInput = false;
    }

    ImGui::SetNextItemWidth(inputWidth);
    const ImGuiInputTextFlags inputFlags =
        ImGuiInputTextFlags_EnterReturnsTrue |
        ImGuiInputTextFlags_CallbackCompletion |
        ImGuiInputTextFlags_CallbackHistory;

    bool submitted = ImGui::InputTextWithHint("##ConsoleCommandInput", LOCAL_CSTR("Console.CommandHint"),
        m_CommandInput, sizeof(m_CommandInput), inputFlags, &ConsolePanel::CommandInputCallback, this);
    const bool inputActive = ImGui::IsItemActive();
    const ImVec2 inputMin = ImGui::GetItemRectMin();
    const ImVec2 inputMax = ImGui::GetItemRectMax();

    if (ImGui::IsItemEdited())
        RefreshCommandCompletions();

    ImGui::SameLine();
    if (EditorUI::TextButton("##ConsoleCommandRun", "Console.Run"))
        submitted = true;

    if (submitted && m_CommandInput[0] != '\0')
    {
        const std::string cmd(m_CommandInput);
        m_CommandInput[0] = '\0';
        ExecuteConsoleCommand(cmd);
        RefreshCommandCompletions();
        m_FocusCommandInput = true;
    }

    // 입력창이 활성화되어 있고 후보가 있을 때 위쪽으로 자동완성 툴팁 팝업 표시
    if (inputActive && m_CommandInput[0] != '\0' && !m_CommandCompletions.empty())
    {
        const float popupH = std::min(160.0f, static_cast<float>(m_CommandCompletions.size()) * ImGui::GetTextLineHeightWithSpacing() + 14.0f);
        ImGui::SetNextWindowPos(ImVec2(inputMin.x, std::max(0.0f, inputMin.y - popupH - 4.0f)), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(std::max(320.0f, inputMax.x - inputMin.x), popupH), ImGuiCond_Always);
        const ImGuiWindowFlags popupFlags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings;
        if (ImGui::Begin("##ConsolePanelCompletions", nullptr, popupFlags))
        {
            for (int i = 0; i < static_cast<int>(m_CommandCompletions.size()); ++i)
            {
                const auto& item = m_CommandCompletions[static_cast<std::size_t>(i)];
                const std::string rowLabel = item.Name +
                    (item.Summary.empty() ? "" : "  [" + item.Summary + "]") +
                    (item.Description.empty() ? "" : "  - " + item.Description);
                if (ImGui::Selectable((rowLabel + "##cp_comp_" + std::to_string(i)).c_str(), i == m_SelectedCompletion))
                {
                    const std::string completed = item.Name + " ";
                    const std::size_t copyLen = std::min(completed.size(), sizeof(m_CommandInput) - 1);
                    std::memcpy(m_CommandInput, completed.data(), copyLen);
                    m_CommandInput[copyLen] = '\0';
                    m_FocusCommandInput = true;
                    RefreshCommandCompletions();
                }
            }
        }
        ImGui::End();
    }
}

void ConsolePanel::OnLanguageChanged(ELocalizationLanguage newLang)
{
    if (!Engine::LocalizationManager::IsCreated())
        return;

    auto& loc = Engine::LocalizationManager::Get();
    for (auto& item : m_Items)
    {
        std::string translated = loc.TranslateLogMessage(item.Entry.Message, newLang);
        if (translated != item.Entry.Message)
        {
            item.Entry.Message = std::move(translated);
            item.SingleLineMessage = item.Entry.Message;
            for (char& ch : item.SingleLineMessage)
            {
                if (ch == '\n' || ch == '\r' || ch == '\t')
                    ch = ' ';
            }
        }
        item.DisplayText = BuildDisplayText(item.Entry);
    }
    RebuildVisibleRows();
}

void ConsolePanel::RebuildVisibleRows()
{
    m_VisibleRows.clear();
    m_VisibleRows.reserve(m_Items.size());

    using GroupKey = std::tuple<Engine::ELogLevel, std::string_view, std::string_view,
        std::string_view, std::string_view, std::uint_least32_t>;

    std::map<GroupKey, std::size_t> groups;

    // 최신 항목부터 순회하여 그룹의 대표 행이 마지막 발생 항목이 되도록 합니다.
    for (std::size_t i = m_Items.size(); i-- > 0;)
    {
        const auto& item = m_Items[i];
        const auto& entry = item.Entry;
        const auto levelIndex = static_cast<std::size_t>(entry.Level);

        if (levelIndex >= m_ShowLevels.size() || !m_ShowLevels[levelIndex])
            continue;

        if (m_SourceFilter.has_value() && entry.Source != *m_SourceFilter)
            continue;

        if (!m_Filter.PassFilter(item.DisplayText.c_str()))
            continue;

        if (!m_CollapseDuplicates)
        {
            m_VisibleRows.push_back({ i });
            continue;
        }

        GroupKey key{ entry.Level, entry.Source, entry.Category, entry.Message, entry.FileName, entry.Line };
        const auto [it, inserted] = groups.try_emplace(key, m_VisibleRows.size());

        if (inserted)
        {
            m_VisibleRows.push_back({ i });
            continue;
        }

        auto& row = m_VisibleRows[it->second];
        if (row.RepeatCount < MaxRepeatCount)
            ++row.RepeatCount;
        else
            row.CountCapped = true;
    }

    // 역순으로 쌓았으므로 시간 순서(오래된 것 → 최신)로 되돌립니다.
    std::reverse(m_VisibleRows.begin(), m_VisibleRows.end());
}

std::string ConsolePanel::BuildDisplayText(const Engine::LogEntry& entry)
{
    const auto seconds =
        std::chrono::time_point_cast<std::chrono::seconds>(
            entry.Timestamp);

    const auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            entry.Timestamp - seconds).count();

    const auto time =
        std::chrono::system_clock::to_time_t(seconds);

    std::tm localTime{};
    char timeText[16] = "??:??:??";

    if (::localtime_s(&localTime, &time) == 0)
    {
        std::strftime(
            timeText, sizeof(timeText), "%H:%M:%S", &localTime);
    }

    const std::string levelStr = LOCAL("LogLevel." + std::string(LevelName(entry.Level)));
    auto text = fmt::format("{} [{}.{:03}] [{}] [{}] [{}] [{} {}] {}",
        LevelIcon(entry.Level), timeText, milliseconds, LevelName(entry.Level), levelStr, entry.Source,
        CategoryIcon(entry.Category), entry.Category, entry.Message);

    // 리스트는 고정 높이 한 줄로 표시합니다.
    // 원본 메시지의 줄바꿈은 Entry에 그대로 남아 있습니다.
    for (char& ch : text)
    {
        if (ch == '\n' || ch == '\r' || ch == '\t')
            ch = ' ';
    }

    return text;
}

const char* ConsolePanel::LevelName(Engine::ELogLevel level)
{
    switch (level)
    {
    case Engine::ELogLevel::Trace: return "Trace";
    case Engine::ELogLevel::Info:  return "Info";
    case Engine::ELogLevel::Warn:  return "Warn";
    case Engine::ELogLevel::Error: return "Error";
    case Engine::ELogLevel::Fatal: return "Fatal";
    }

    return "Unknown";
}

const char* ConsolePanel::LevelIcon(Engine::ELogLevel level)
{
    switch (level)
    {
    case Engine::ELogLevel::Trace: return ICON_FA_CODE;
    case Engine::ELogLevel::Info:  return ICON_FA_CIRCLE_INFO;
    case Engine::ELogLevel::Warn:  return ICON_FA_TRIANGLE_EXCLAMATION;
    case Engine::ELogLevel::Error: return ICON_FA_CIRCLE_XMARK;
    case Engine::ELogLevel::Fatal: return ICON_FA_SKULL;
    }
    return ICON_FA_CIRCLE_INFO;
}

const char* ConsolePanel::CategoryIcon(std::string_view cat)
{
    if (cat == "Asset") return ICON_FA_FOLDER;
    if (cat == "Render" || cat == "Renderer" || cat == "RHI") return ICON_FA_IMAGE;
    if (cat == "Shader" || cat == "ShaderCompiler") return ICON_FA_FIRE;
    if (cat == "Audio" || cat == "AudioManager" || cat == "AudioSystem" || cat == "AudioClip") return ICON_FA_VOLUME_HIGH;
    if (cat == "Application" || cat == "Window" || cat == "Workspace" || cat == "Document") return ICON_FA_DESKTOP;
    if (cat == "HotReload") return ICON_FA_ARROWS_ROTATE;
    if (cat == "Graph" || cat == "GraphSystem" || cat == "BlueprintLog") return ICON_FA_DIAGRAM_PROJECT;
    if (cat == "Localization") return ICON_FA_LANGUAGE;
    if (cat == "Scene" || cat == "SceneManager") return ICON_FA_CUBES;
    if (cat == "Module" || cat == "ModuleManager") return ICON_FA_PUZZLE_PIECE;
    return ICON_FA_TAG;
}

ImVec4 ConsolePanel::LevelColor(Engine::ELogLevel level)
{
    switch (level)
    {
    case Engine::ELogLevel::Trace:
        return ImVec4(0.55f, 0.55f, 0.55f, 1.0f);

    case Engine::ELogLevel::Info:
        return ImVec4(0.40f, 0.85f, 0.50f, 1.0f); // Notification과 동일한 산뜻한 소프트 그린

    case Engine::ELogLevel::Warn:
        return ImVec4(1.00f, 0.80f, 0.25f, 1.0f); // 황색 경고

    case Engine::ELogLevel::Error:
        return ImVec4(1.00f, 0.40f, 0.40f, 1.0f); // 적색 오류

    case Engine::ELogLevel::Fatal:
        return ImVec4(1.00f, 0.25f, 0.65f, 1.0f); // 치명타 마젠타
    }

    return ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
}

std::vector<std::byte> ConsolePanel::CapturePluginState() const
{
    std::vector<std::byte> state;
    const auto itemCount = static_cast<std::uint32_t>(m_Items.size());
    const auto collapseDuplicates = static_cast<std::uint8_t>(m_CollapseDuplicates);
    const auto autoScroll = static_cast<std::uint8_t>(m_AutoScroll);
    const auto hasSourceFilter = static_cast<std::uint8_t>(m_SourceFilter.has_value());
    const auto selectedRowIndex = static_cast<std::int32_t>(m_SelectedRowIndex);
    const std::string filterText = m_Filter.InputBuf;

    AppendValue(state, itemCount);
    AppendValue(state, m_DroppedCount);
    AppendValue(state, m_EvictedCount);
    AppendValue(state, collapseDuplicates);
    AppendValue(state, autoScroll);
    for (const bool showLevel : m_ShowLevels)
        AppendValue(state, static_cast<std::uint8_t>(showLevel));
    AppendValue(state, hasSourceFilter);
    AppendString(state, m_SourceFilter.value_or(std::string{}));
    AppendValue(state, selectedRowIndex);
    AppendValue(state, m_DetailViewHeight);
    AppendString(state, filterText);

    for (const auto& item : m_Items)
    {
        const auto timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
            item.Entry.Timestamp.time_since_epoch()).count();
        const auto level = static_cast<std::uint8_t>(item.Entry.Level);
        const auto line = static_cast<std::uint32_t>(item.Entry.Line);
        AppendValue(state, timestamp);
        AppendValue(state, level);
        AppendValue(state, line);
        AppendString(state, item.Entry.Source);
        AppendString(state, item.Entry.Category);
        AppendString(state, item.Entry.Message);
        AppendString(state, item.Entry.FileName);
    }

    return state;
}

bool ConsolePanel::RestorePluginState(const void* state, std::size_t stateSize)
{
    if (!state || stateSize == 0)
        return false;

    StateReader reader(state, stateSize);
    std::uint32_t itemCount = 0;
    std::uint64_t droppedCount = 0;
    std::uint64_t evictedCount = 0;
    std::uint8_t collapseDuplicates = 0;
    std::uint8_t autoScroll = 0;
    std::array<std::uint8_t, 5> showLevels{};
    std::uint8_t hasSourceFilter = 0;
    std::string sourceFilter;
    std::int32_t selectedRowIndex = -1;
    float detailViewHeight = 160.0f;
    std::string filterText;

    if (!reader.Read(itemCount) || itemCount > MAX_CONSOLE_ITEMS || !reader.Read(droppedCount) ||
        !reader.Read(evictedCount) || !reader.Read(collapseDuplicates) || collapseDuplicates > 1 ||
        !reader.Read(autoScroll) || autoScroll > 1)
    {
        return false;
    }
    for (auto& showLevel : showLevels)
    {
        if (!reader.Read(showLevel) || showLevel > 1)
            return false;
    }
    if (!reader.Read(hasSourceFilter) || hasSourceFilter > 1 || !reader.ReadString(sourceFilter) ||
        !reader.Read(selectedRowIndex) || !reader.Read(detailViewHeight) || !std::isfinite(detailViewHeight) ||
        !reader.ReadString(filterText) || filterText.size() >= sizeof(m_Filter.InputBuf))
    {
        return false;
    }

    std::deque<ConsoleItem> items;
    for (std::uint32_t i = 0; i < itemCount; ++i)
    {
        std::int64_t timestamp = 0;
        std::uint8_t level = 0;
        std::uint32_t line = 0;
        ConsoleItem item;
        if (!reader.Read(timestamp) || !reader.Read(level) ||
            level > static_cast<std::uint8_t>(Engine::ELogLevel::Fatal) || !reader.Read(line) ||
            !reader.ReadString(item.Entry.Source) || !reader.ReadString(item.Entry.Category) ||
            !reader.ReadString(item.Entry.Message) || !reader.ReadString(item.Entry.FileName))
        {
            return false;
        }

        item.Entry.Timestamp = std::chrono::system_clock::time_point(std::chrono::duration_cast<
            std::chrono::system_clock::duration>(std::chrono::nanoseconds(timestamp)));
        item.Entry.Level = static_cast<Engine::ELogLevel>(level);
        item.Entry.Line = line;
        item.DisplayText = BuildDisplayText(item.Entry);
        item.SingleLineMessage = item.Entry.Message;
        for (char& ch : item.SingleLineMessage)
        {
            if (ch == '\n' || ch == '\r' || ch == '\t')
                ch = ' ';
        }
        item.TimeString = FormatTime(item.Entry.Timestamp);
        items.push_back(std::move(item));
    }

    if (!reader.IsAtEnd())
        return false;

    m_Items = std::move(items);
    m_DroppedCount = droppedCount;
    m_EvictedCount = evictedCount;
    m_CollapseDuplicates = collapseDuplicates != 0;
    m_AutoScroll = autoScroll != 0;
    for (std::size_t i = 0; i < showLevels.size(); ++i)
        m_ShowLevels[i] = showLevels[i] != 0;
    m_SourceFilter = hasSourceFilter ? std::optional<std::string>(std::move(sourceFilter)) : std::nullopt;
    m_SelectedRowIndex = selectedRowIndex >= 0 && selectedRowIndex < static_cast<std::int32_t>(m_Items.size())
        ? selectedRowIndex : -1;
    m_DetailViewHeight = detailViewHeight;
    std::memcpy(m_Filter.InputBuf, filterText.c_str(), filterText.size() + 1);
    m_Filter.Build();
    m_ScrollToBottom = false;
    m_HasNewEntries = false;
    if (Engine::LocalizationManager::IsCreated())
    {
        m_CurrentLanguage = Engine::LocalizationManager::Get().GetCurrentLanguage();
        m_LanguageInitialized = true;
    }
    RebuildVisibleRows();
    return true;
}
