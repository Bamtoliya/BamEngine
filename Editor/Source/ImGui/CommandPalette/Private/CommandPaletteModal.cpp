#include "CommandPaletteModal.h"
#include "EditorUI.h"
#include "ImGuiManager.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "ShortcutManager.h"
#include <algorithm>
#include <cstring>

BEGIN(Editor)

namespace
{
    bool PaletteContextMatches(EShortcutContext actionContext, EShortcutContext capturedContext) noexcept
    {
        if (actionContext == EShortcutContext::Global)
            return true;
        if (actionContext == capturedContext)
            return true;
        const EShortcutContext parent = GetParentContext(capturedContext);
        return parent != EShortcutContext::Global && actionContext == parent;
    }

    std::string PaletteTranslateKeyOrLiteral(const std::string& keyOrText)
    {
        if (keyOrText.empty())
            return {};
        return LOCAL(keyOrText);
    }
}

void CommandPaletteModal::Open(EShortcutContext activeContext, std::wstring activePanel)
{
    m_CapturedContext = activeContext;
    m_CapturedPanelName = std::move(activePanel);
    m_SearchBuffer[0] = '\0';
    m_SelectedIndex = 0;
    m_OpenRequested = true;
    m_FocusSearchNextFrame = true;
    m_ScrollToSelection = true;
    RebuildCatalog();
    RefreshMatches();
}

void CommandPaletteModal::Close()
{
    m_OpenRequested = false;
    m_FocusSearchNextFrame = false;
    m_IsOpen = false;
    m_Catalog.clear();
    m_Entries.clear();
    m_Matches.clear();
}

void CommandPaletteModal::RebuildCatalog()
{
    m_Catalog.clear();
    m_Entries.clear();

    if (ShortcutManager::IsCreated())
    {
        auto& sm = ShortcutManager::Get();
        for (const auto& [id, action] : sm.GetActions())
        {
            if (id == "Editor.CommandPalette" || !action.ExecuteHandler)
                continue;
            if (!PaletteContextMatches(action.Context, m_CapturedContext))
                continue;
            if (!action.PanelScope.empty() && action.PanelScope != m_CapturedPanelName)
                continue;

            ResolvedCommand resolved;
            resolved.Kind = ECommandKind::ShortcutAction;
            resolved.Entry.Id = action.Id;
            resolved.Entry.DisplayName = PaletteTranslateKeyOrLiteral(action.DisplayNameKey);
            resolved.Entry.Category = PaletteTranslateKeyOrLiteral(action.CategoryKey);
            const char* hint = sm.GetShortcutHint(action.Id);
            if (hint && hint[0] != '\0')
                resolved.Entry.ShortcutHint = hint;
            resolved.Entry.Enabled = sm.CanExecuteAction(action.Id);
            resolved.Entry.ContextLocal = (action.Context != EShortcutContext::Global);
            m_Catalog.push_back(std::move(resolved));
        }
    }

    if (ImGuiManager::IsCreated())
    {
        const std::string panelCategory = LOCAL("ToolBar.Panels");
        for (IImGui* panel : ImGuiManager::Get().GetImGuiPanels())
        {
            if (!panel)
                continue;
            const std::wstring& panelName = panel->GetName();
            if (panelName.empty())
                continue;

            const std::string utf8Name = Engine::Unicode::WideToUtf8(panelName);
            ResolvedCommand resolved;
            resolved.Kind = ECommandKind::PanelFocus;
            resolved.PanelName = panelName;
            resolved.Entry.Id = "Panel.Open." + utf8Name;
            resolved.Entry.DisplayName = panel->GetDisplayName();
            resolved.Entry.Category = panelCategory;
            resolved.Entry.Keywords = utf8Name;
            resolved.Entry.Enabled = true;
            m_Catalog.push_back(std::move(resolved));
        }
    }

    for (const auto& ext : CommandPaletteIndex::GetExternalCommands())
    {
        if (ext.Id.empty() || !ext.Execute)
            continue;

        ResolvedCommand resolved;
        resolved.Kind = ECommandKind::ExternalCommand;
        resolved.Entry.Id = ext.Id;
        resolved.Entry.DisplayName = PaletteTranslateKeyOrLiteral(ext.DisplayNameKey.empty() ? ext.Id : ext.DisplayNameKey);
        resolved.Entry.Category = PaletteTranslateKeyOrLiteral(ext.CategoryKey);
        resolved.Entry.Keywords = ext.Keywords;
        resolved.Entry.Enabled = ext.CanExecute ? ext.CanExecute() : true;
        m_Catalog.push_back(std::move(resolved));
    }

    m_Entries.reserve(m_Catalog.size());
    for (const auto& item : m_Catalog)
        m_Entries.push_back(item.Entry);
}

void CommandPaletteModal::RefreshMatches()
{
    m_Matches = m_Index.Search(m_SearchBuffer, m_Entries);
    if (m_Matches.empty())
    {
        m_SelectedIndex = 0;
        return;
    }

    if (m_SelectedIndex < 0 || m_SelectedIndex >= static_cast<int>(m_Matches.size()))
        m_SelectedIndex = 0;

    // 첫 선택이 비활성 명령이면 가능한 첫 활성 명령으로 맞춘다.
    if (!m_Catalog[m_Matches[static_cast<std::size_t>(m_SelectedIndex)].EntryIndex].Entry.Enabled)
    {
        for (std::size_t i = 0; i < m_Matches.size(); ++i)
        {
            if (m_Catalog[m_Matches[i].EntryIndex].Entry.Enabled)
            {
                m_SelectedIndex = static_cast<int>(i);
                break;
            }
        }
    }
}

void CommandPaletteModal::QueueExecution(const ResolvedCommand& command)
{
    if (!command.Entry.Enabled)
        return;

    m_PendingExecution = PendingCommand{ command.Kind, command.Entry.Id, command.PanelName };
    m_IsOpen = false;
    ImGui::CloseCurrentPopup();
}

void CommandPaletteModal::ProcessPendingExecution()
{
    if (m_IsOpen || !m_PendingExecution.has_value())
        return;

    const PendingCommand pending = std::move(*m_PendingExecution);
    m_PendingExecution.reset();

    bool executed = false;
    switch (pending.Kind)
    {
    case ECommandKind::ShortcutAction:
        if (ShortcutManager::IsCreated() && ShortcutManager::Get().CanExecuteAction(pending.Id))
            executed = ShortcutManager::Get().ExecuteAction(pending.Id);
        break;
    case ECommandKind::PanelFocus:
        if (ImGuiManager::IsCreated())
        {
            if (IImGui* panel = ImGuiManager::Get().GetImGuiPanel(pending.PanelName))
            {
                panel->Focus();
                executed = true;
            }
        }
        break;
    case ECommandKind::ExternalCommand:
        executed = CommandPaletteIndex::TryExecuteExternalCommand(pending.Id);
        break;
    }

    if (executed)
        m_Index.RecordExecution(pending.Id);
}

void CommandPaletteModal::Draw()
{
    constexpr const char* kPopupId = "CommandPaletteModalPopup";
    const std::string title = LOCAL("CommandPalette.Title") + "###" + kPopupId;

    if (m_OpenRequested)
    {
        ImGui::OpenPopup(title.c_str());
        m_OpenRequested = false;
        m_IsOpen = true;
    }

    if (!m_IsOpen && !ImGui::IsPopupOpen(title.c_str()))
        return;

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    if (!viewport)
        return;
    const float modalWidth = std::clamp(viewport->WorkSize.x * 0.46f, 460.0f, 720.0f);
    const float modalMaxHeight = std::clamp(viewport->WorkSize.y * 0.62f, 320.0f, 560.0f);
    const ImVec2 popupPos(viewport->WorkPos.x + (viewport->WorkSize.x - modalWidth) * 0.5f,
        viewport->WorkPos.y + std::max(36.0f, viewport->WorkSize.y * 0.12f));

    ImGui::SetNextWindowPos(popupPos, ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(modalWidth, modalMaxHeight), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(420.0f, 260.0f), ImVec2(820.0f, std::max(260.0f, viewport->WorkSize.y * 0.85f)));

    ImVec4 popupBg = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
    popupBg.w = 1.0f;
    ImGui::PushStyleColor(ImGuiCol_PopupBg, popupBg);

    bool open = true;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
    if (!ImGui::BeginPopupModal(title.c_str(), &open, flags))
    {
        ImGui::PopStyleColor();
        m_IsOpen = false;
        return;
    }

    m_IsOpen = true;
    auto& input = Engine::InputManager::Get();
    const bool hadQueryBeforeSearch = (m_SearchBuffer[0] != '\0');
    const bool escapePressed = input.IsKeyButtonDown(Engine::EKeyCode::Escape);

    EditorUI::SearchBarOptions searchOptions;
    searchOptions.FocusOnDraw = m_FocusSearchNextFrame;
    m_FocusSearchNextFrame = false;

    const auto search = EditorUI::DrawSearchBar("CommandPaletteSearch", m_SearchBuffer, sizeof(m_SearchBuffer),
        "CommandPalette.SearchHint", searchOptions);
    if (search.Changed || search.Cleared)
    {
        m_SelectedIndex = 0;
        m_ScrollToSelection = true;
        RefreshMatches();
    }

    if (escapePressed && !hadQueryBeforeSearch)
    {
        Close();
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        ImGui::PopStyleColor();
        return;
    }

    if (!m_Matches.empty())
    {
        const int matchCount = static_cast<int>(m_Matches.size());
        if (input.IsKeyButtonDown(Engine::EKeyCode::Down))
        {
            m_SelectedIndex = (m_SelectedIndex + 1) % matchCount;
            m_ScrollToSelection = true;
        }
        else if (input.IsKeyButtonDown(Engine::EKeyCode::Up))
        {
            m_SelectedIndex = (m_SelectedIndex - 1 + matchCount) % matchCount;
            m_ScrollToSelection = true;
        }

        const bool enterPressed = search.Submitted ||
            input.IsKeyButtonDown(Engine::EKeyCode::Enter) ||
            input.IsKeyButtonDown(Engine::EKeyCode::NumpadEnter);
        if (enterPressed && m_SelectedIndex >= 0 && m_SelectedIndex < matchCount)
        {
            const ResolvedCommand& selected = m_Catalog[m_Matches[static_cast<std::size_t>(m_SelectedIndex)].EntryIndex];
            if (selected.Entry.Enabled)
            {
                QueueExecution(selected);
                ImGui::EndPopup();
                ImGui::PopStyleColor();
                return;
            }
        }
    }

    ImGui::Separator();

    const float footerHeight = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    const float listHeight = std::max(100.0f, ImGui::GetContentRegionAvail().y - footerHeight);

    ImGui::BeginChild("##CommandPaletteList", ImVec2(0.0f, listHeight), ImGuiChildFlags_None);
    if (m_Matches.empty())
    {
        EditorUI::EmptyState("CommandPalette.Empty");
    }
    else
    {
        const std::string recentBadge = "[" + LOCAL("CommandPalette.RecentBadge") + "]";
        const ImVec4 disabledColor = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
        const ImVec4 accentColor = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
        const float rowHeight = ImGui::GetFrameHeight() + 4.0f;

        for (std::size_t i = 0; i < m_Matches.size(); ++i)
        {
            const CommandPaletteMatch& match = m_Matches[i];
            const ResolvedCommand& item = m_Catalog[match.EntryIndex];
            const bool isSelected = (static_cast<int>(i) == m_SelectedIndex);

            ImGui::PushID(static_cast<int>(i));
            const ImVec2 rowStart = ImGui::GetCursorPos();
            const float availWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);

            if (!item.Entry.Enabled)
                ImGui::BeginDisabled();

            const bool clicked = ImGui::Selectable("##PaletteRow", isSelected,
                ImGuiSelectableFlags_AllowOverlap, ImVec2(availWidth, rowHeight));
            if (isSelected && m_ScrollToSelection)
            {
                ImGui::SetScrollHereY(0.35f);
                m_ScrollToSelection = false;
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !item.Entry.Enabled)
                ImGui::SetTooltip("%s", LOCAL_CSTR("CommandPalette.DisabledHint"));

            if (!item.Entry.Enabled)
                ImGui::EndDisabled();

            // 우측 단축키 힌트 / 최근 배지 폭 예약
            float rightReserved = 8.0f;
            if (!item.Entry.ShortcutHint.empty())
                rightReserved += ImGui::CalcTextSize(item.Entry.ShortcutHint.c_str()).x + 12.0f;
            if (match.MruRank >= 0)
                rightReserved += ImGui::CalcTextSize(recentBadge.c_str()).x + 10.0f;

            const float textOffsetY = (rowHeight - ImGui::GetTextLineHeight()) * 0.5f;
            ImGui::SetCursorPos(ImVec2(rowStart.x + 8.0f, rowStart.y + textOffsetY));

            std::string label;
            if (!item.Entry.Category.empty())
                label = item.Entry.Category + ": " + item.Entry.DisplayName;
            else
                label = item.Entry.DisplayName;

            const float labelMaxWidth = std::max(60.0f, availWidth - rightReserved - 12.0f);
            if (item.Entry.Enabled)
                EditorUI::TextEllipsis(label.c_str(), labelMaxWidth, item.Entry.Id.c_str());
            else
                EditorUI::TextEllipsisDisabled(label.c_str(), labelMaxWidth, item.Entry.Id.c_str());

            float cursorRight = rowStart.x + availWidth - 8.0f;
            if (!item.Entry.ShortcutHint.empty())
            {
                const float hintW = ImGui::CalcTextSize(item.Entry.ShortcutHint.c_str()).x;
                cursorRight -= hintW;
                ImGui::SetCursorPos(ImVec2(cursorRight, rowStart.y + textOffsetY));
                ImGui::TextColored(disabledColor, "%s", item.Entry.ShortcutHint.c_str());
                cursorRight -= 10.0f;
            }
            if (match.MruRank >= 0)
            {
                const float badgeW = ImGui::CalcTextSize(recentBadge.c_str()).x;
                cursorRight -= badgeW;
                ImGui::SetCursorPos(ImVec2(cursorRight, rowStart.y + textOffsetY));
                ImGui::TextColored(accentColor, "%s", recentBadge.c_str());
            }

            // Dear ImGui 1.89+에서는 SetCursorPos 직후 아이템을 제출하지 않고 EndChild하면
            // ErrorCheckUsingSetCursorPosToExtendParentBoundaries() 단언이 발생하므로 Dummy(0,0)로 경계를 확정한다.
            ImGui::SetCursorPos(ImVec2(rowStart.x, rowStart.y + rowHeight));
            ImGui::Dummy(ImVec2(0.0f, 0.0f));

            if (clicked && item.Entry.Enabled)
            {
                QueueExecution(item);
                ImGui::PopID();
                ImGui::EndChild();
                ImGui::EndPopup();
                ImGui::PopStyleColor();
                return;
            }

            ImGui::PopID();
        }
    }
    ImGui::EndChild();

    ImGui::Separator();
    const std::string countText = LOCAL_FMT("CommandPalette.CountFmt", m_Matches.size());
    const float countWidth = ImGui::CalcTextSize(countText.c_str()).x;
    const float footerRightX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    EditorUI::TextEllipsisDisabled(LOCAL_CSTR("CommandPalette.FooterHint"),
        std::max(80.0f, ImGui::GetContentRegionAvail().x - countWidth - 16.0f));
    ImGui::SameLine(std::max(0.0f, footerRightX - countWidth));
    ImGui::TextDisabled("%s", countText.c_str());

    if (!open)
    {
        Close();
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
    ImGui::PopStyleColor();
}

END
