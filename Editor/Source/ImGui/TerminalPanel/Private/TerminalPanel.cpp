#include "TerminalPanel.h"

#include "EditorSettingsService.h"
#include "EditorUI.h"
#include "IconsFontAwesome7.h"
#include "ImGuiManager.h"
#include "InputManager.h"
#include "PlatformPath.h"
#include "ProjectSessionManager.h"
#include "ShortcutManager.h"

#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_keyboard.h>
#include <algorithm>
#include <cmath>

BEGIN(Editor)

namespace
{
    ImU32 ToImU32(const TerminalColor& c)
    {
        return IM_COL32(c.R, c.G, c.B, c.A);
    }

    std::string ShortShellLabel(const std::string& commandLine)
    {
        std::string lower = commandLine;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch)
        {
            return static_cast<char>(std::tolower(ch));
        });
        if (lower.find("pwsh") != std::string::npos) return "pwsh";
        if (lower.find("powershell") != std::string::npos) return "powershell";
        if (lower.find("cmd") != std::string::npos) return "cmd";
        return "shell";
    }

    std::uint8_t SdlModToTerminalMod(SDL_Keymod mod)
    {
        std::uint8_t out = TerminalMod_None;
        if (mod & SDL_KMOD_SHIFT) out |= TerminalMod_Shift;
        if (mod & SDL_KMOD_ALT)   out |= TerminalMod_Alt;
        if (mod & SDL_KMOD_CTRL)  out |= TerminalMod_Ctrl;
        return out;
    }

    ETerminalKey SdlKeyToTerminalKey(SDL_Keycode key)
    {
        switch (key)
        {
        case SDLK_RETURN:
        case SDLK_KP_ENTER: return ETerminalKey::Enter;
        case SDLK_TAB:      return ETerminalKey::Tab;
        case SDLK_BACKSPACE:return ETerminalKey::Backspace;
        case SDLK_ESCAPE:   return ETerminalKey::Escape;
        case SDLK_UP:       return ETerminalKey::Up;
        case SDLK_DOWN:     return ETerminalKey::Down;
        case SDLK_LEFT:     return ETerminalKey::Left;
        case SDLK_RIGHT:    return ETerminalKey::Right;
        case SDLK_INSERT:   return ETerminalKey::Insert;
        case SDLK_DELETE:   return ETerminalKey::Delete;
        case SDLK_HOME:     return ETerminalKey::Home;
        case SDLK_END:      return ETerminalKey::End;
        case SDLK_PAGEUP:   return ETerminalKey::PageUp;
        case SDLK_PAGEDOWN: return ETerminalKey::PageDown;
        case SDLK_F1:       return ETerminalKey::F1;
        case SDLK_F2:       return ETerminalKey::F2;
        case SDLK_F3:       return ETerminalKey::F3;
        case SDLK_F4:       return ETerminalKey::F4;
        case SDLK_F5:       return ETerminalKey::F5;
        case SDLK_F6:       return ETerminalKey::F6;
        case SDLK_F7:       return ETerminalKey::F7;
        case SDLK_F8:       return ETerminalKey::F8;
        case SDLK_F9:       return ETerminalKey::F9;
        case SDLK_F10:      return ETerminalKey::F10;
        case SDLK_F11:      return ETerminalKey::F11;
        case SDLK_F12:      return ETerminalKey::F12;
        default:            return ETerminalKey::None;
        }
    }
}

TerminalPanel::TerminalPanel()
{
    m_Name = L"Terminal";
    m_DisplayNameKey = "Terminal.Title";
    m_Open = false; // 시작 시 유휴 셸 프로세스를 띄우지 않고 열릴 때 지연 생성
}

TerminalPanel::~TerminalPanel()
{
    CloseAllTabs();
}

EResult TerminalPanel::OnInitialize(void* /*arg*/)
{
    return EResult::Success;
}

void TerminalPanel::Free()
{
    UpdateImeState(false, ImVec2(0.0f, 0.0f), 18.0f);
    CloseAllTabs();
    IImGui::Free();
}

std::filesystem::path TerminalPanel::ResolveDefaultWorkingDir() const
{
    if (ProjectSessionManager::IsCreated())
    {
        const auto& activeRoot = ProjectSessionManager::Get().GetActiveProjectRoot();
        if (!activeRoot.empty())
            return activeRoot;
    }
    if (EditorSettingsService::IsCreated())
    {
        const auto& settingsRoot = EditorSettingsService::Get().GetProjectRoot();
        if (!settingsRoot.empty())
            return settingsRoot;
    }
    return Engine::PlatformPath::GetProjectRoot();
}

void TerminalPanel::OpenNewTab(const std::filesystem::path& workingDir, const std::string& commandLine)
{
    TerminalTab tab;
    tab.Id = m_NextTabId++;
    tab.CommandLine = commandLine.empty() ? DetectDefaultShellCommand() : commandLine;
    tab.WorkingDirectory = workingDir.empty() ? ResolveDefaultWorkingDir() : workingDir;
    tab.Label = ShortShellLabel(tab.CommandLine);
    tab.Session = std::make_unique<TerminalSession>(120, 30, TerminalBuffer::DefaultMaxScrollback);

    TerminalLaunchDesc desc;
    desc.CommandLine = tab.CommandLine;
    desc.WorkingDirectory = tab.WorkingDirectory;
    desc.Cols = 120;
    desc.Rows = 30;

    const auto started = tab.Session->Start(desc);
    if (!started.Succeeded)
    {
        EDITOR_LOG_WARN("[Terminal] Failed to start shell '{}': {}", tab.CommandLine, started.Error);
    }

    m_Tabs.push_back(std::move(tab));
    m_ActiveTabIndex = static_cast<int>(m_Tabs.size()) - 1;
    m_RequestCanvasFocus = true;
}

void TerminalPanel::ClearActiveTab()
{
    if (auto* tab = GetActiveTab(); tab && tab->Session)
    {
        tab->Session->GetBuffer().Clear();
        tab->ScrollOffset = 0;
        tab->HasSelection = false;
        tab->IsSelecting = false;
    }
}

void TerminalPanel::CloseAllTabs()
{
    for (auto& tab : m_Tabs)
    {
        if (tab.Session)
            tab.Session->Terminate();
    }
    m_Tabs.clear();
    m_ActiveTabIndex = -1;
    m_ImeComposition.clear();
}

TerminalPanel::TerminalTab* TerminalPanel::GetActiveTab()
{
    if (m_ActiveTabIndex < 0 || m_ActiveTabIndex >= static_cast<int>(m_Tabs.size()))
        return nullptr;
    return &m_Tabs[static_cast<std::size_t>(m_ActiveTabIndex)];
}

void TerminalPanel::Update(f32 dt)
{
    for (auto& tab : m_Tabs)
    {
        if (!tab.Session)
            continue;

        // 50ms 디바운스 후 실제 ConPTY/libvterm 리사이즈 실행
        if (tab.ResizeDebounceSec > 0.0f)
        {
            tab.ResizeDebounceSec -= dt;
            if (tab.ResizeDebounceSec <= 0.0f)
            {
                tab.ResizeDebounceSec = 0.0f;
                if (tab.PendingCols >= 2 && tab.PendingRows >= 1)
                {
                    tab.Session->Resize(tab.PendingCols, tab.PendingRows);
                }
            }
        }

        // 프레임당 최대 64 KiB 드레인으로 대량 출력 시 60FPS 보호
        const std::size_t drained = tab.Session->Update(TerminalSession::DefaultMaxBytesPerFrame);
        if (drained > 0)
        {
            const auto& buf = tab.Session->GetBuffer();
            const std::size_t maxScroll = buf.GetScrollbackCount();
            if (tab.ScrollOffset > maxScroll)
                tab.ScrollOffset = maxScroll;
            tab.LastDamageSerial = buf.GetDamageSerial();
        }
    }
}

void TerminalPanel::Draw()
{
    if (!m_Open)
    {
        m_Focused = false;
        m_CanvasFocused = false;
        UpdateImeState(false, m_LastCursorScreenPos, m_LastCellHeight);
        return;
    }

    // 패널을 처음 열었을 때 탭이 없으면 기본 셸 탭 1개를 자동 시작
    if (m_Tabs.empty())
    {
        OpenNewTab();
    }

    const bool hadFocusRequest = m_FocusRequested;
    const std::string title = GetDisplayName() + "###Terminal";
    const bool visible = BeginPanelWindow(title.c_str(), m_Open, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (!visible)
    {
        m_Focused = false;
        m_CanvasFocused = false;
        UpdateImeState(false, m_LastCursorScreenPos, m_LastCellHeight);
        ImGui::End();
        return;
    }

    m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (hadFocusRequest)
        m_RequestCanvasFocus = true;

    DrawToolbarAndTabs();

    if (auto* tab = GetActiveTab())
    {
        DrawTerminalCanvas(*tab);
    }
    else
    {
        m_CanvasFocused = false;
        EditorUI::EmptyState("Terminal.EmptyState");
    }

    const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    UpdateImeState(m_CanvasFocused && !popupOpen, m_LastCursorScreenPos, m_LastCellHeight);

    ImGui::End();
}

void TerminalPanel::DrawToolbarAndTabs()
{
    const auto& shortcuts = ShortcutManager::Get();

    // 상단 액션 툴바: [+ 새 탭] [셸 선택 ▼] [재시작] [지우기] [작업 디렉터리]
    if (EditorUI::IconButton("##TerminalNewTab", ICON_FA_PLUS, "Terminal.NewTab",
            { .ShortcutHint = shortcuts.GetShortcutHint("Terminal.NewTab") }))
    {
        OpenNewTab();
    }

    if (EditorUI::IconButton("##TerminalShellMenu", ICON_FA_CARET_DOWN, "Terminal.ShellDefault",
            { .SameLine = true }))
    {
        ImGui::OpenPopup("##TerminalShellSelectPopup");
    }

    if (ImGui::BeginPopup("##TerminalShellSelectPopup"))
    {
        if (ImGui::MenuItem(LOCAL_LABEL("Terminal.ShellPwsh").c_str()))
            OpenNewTab({}, "pwsh.exe -NoLogo");
        if (ImGui::MenuItem(LOCAL_LABEL("Terminal.ShellPowerShell").c_str()))
            OpenNewTab({}, "powershell.exe -NoLogo");
        if (ImGui::MenuItem(LOCAL_LABEL("Terminal.ShellCmd").c_str()))
            OpenNewTab({}, "cmd.exe");
        ImGui::EndPopup();
    }

    auto* activeTab = GetActiveTab();
    const bool hasTab = activeTab && activeTab->Session;

    if (EditorUI::IconButton("##TerminalRestart", ICON_FA_ROTATE_RIGHT, "Terminal.Restart",
            { .Enabled = hasTab, .SameLine = true }))
    {
        if (hasTab)
        {
            activeTab->Session->Restart();
            activeTab->ScrollOffset = 0;
            activeTab->HasSelection = false;
            m_RequestCanvasFocus = true;
        }
    }

    if (EditorUI::IconButton("##TerminalClear", ICON_FA_ERASER, "Terminal.Clear",
            { .Enabled = hasTab, .SameLine = true, .ShortcutHint = shortcuts.GetShortcutHint("Terminal.Clear") }))
    {
        ClearActiveTab();
        m_RequestCanvasFocus = true;
    }

    if (hasTab && !activeTab->WorkingDirectory.empty())
    {
        ImGui::SameLine();
        const std::string cwdUtf8 = Engine::Unicode::WideToUtf8(activeTab->WorkingDirectory.wstring());
        EditorUI::TextEllipsisDisabled(cwdUtf8.c_str(), ImGui::GetContentRegionAvail().x);
    }

    // 다중 탭 바
    int tabToClose = -1;
    if (ImGui::BeginTabBar("##TerminalTabBar", ImGuiTabBarFlags_AutoSelectNewTabs | ImGuiTabBarFlags_Reorderable))
    {
        for (int i = 0; i < static_cast<int>(m_Tabs.size()); ++i)
        {
            auto& tab = m_Tabs[static_cast<std::size_t>(i)];
            bool tabOpen = true;

            std::string tabTitle = tab.Label;
            if (tab.Session)
            {
                const std::string& oscTitle = tab.Session->GetBuffer().GetTitle();
                if (!oscTitle.empty())
                    tabTitle = oscTitle;
                if (!tab.Session->IsAlive())
                {
                    const auto code = tab.Session->GetExitCode();
                    tabTitle += " [" + LOCAL_FMT("Terminal.ExitedBadge", code.value_or(-1)) + "]";
                }
            }
            tabTitle += "###TermTab_" + std::to_string(tab.Id);

            if (ImGui::BeginTabItem(tabTitle.c_str(), &tabOpen))
            {
                m_ActiveTabIndex = i;
                ImGui::EndTabItem();
            }

            if (!tabOpen)
                tabToClose = i;
        }
        ImGui::EndTabBar();
    }

    if (tabToClose >= 0 && tabToClose < static_cast<int>(m_Tabs.size()))
    {
        auto& closing = m_Tabs[static_cast<std::size_t>(tabToClose)];
        if (closing.Session)
            closing.Session->Terminate();
        m_Tabs.erase(m_Tabs.begin() + tabToClose);
        if (m_Tabs.empty())
            m_ActiveTabIndex = -1;
        else if (m_ActiveTabIndex >= static_cast<int>(m_Tabs.size()))
            m_ActiveTabIndex = static_cast<int>(m_Tabs.size()) - 1;
    }
}

void TerminalPanel::DrawTerminalCanvas(TerminalTab& tab)
{
    if (!tab.Session)
        return;

    if (!tab.Session->GetLastError().empty() && !tab.Session->IsAlive())
    {
        const std::string errText = LOCAL_FMT("Terminal.StartFailed", tab.Session->GetLastError());
        EditorUI::TextWrappedColored(ImVec4(0.95f, 0.45f, 0.45f, 1.0f), errText.c_str());
    }

    ImFont* monoFont = ImGuiManager::IsCreated() ? ImGuiManager::Get().GetMonospaceFont() : nullptr;
    if (monoFont)
        ImGui::PushFont(monoFont);

    ImFont* activeFont = ImGui::GetFont();
    const float fontSize = ImGui::GetFontSize();
    const float cellW = std::max(4.0f, activeFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, "M").x);
    const float cellH = std::max(8.0f, std::ceil(fontSize * 1.25f));
    m_LastCellHeight = cellH;

    const TerminalBuffer& buf = tab.Session->GetBuffer();
    const TerminalColor defaultBg = buf.GetDefaultBackground();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(
        defaultBg.R / 255.0f, defaultBg.G / 255.0f, defaultBg.B / 255.0f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));

    if (m_RequestCanvasFocus)
    {
        ImGui::SetNextWindowFocus();
        m_RequestCanvasFocus = false;
    }

    const ImGuiWindowFlags canvasFlags =
        ImGuiWindowFlags_NoScrollbar |
        ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoNavInputs;

    if (ImGui::BeginChild("##TerminalCanvas", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders, canvasFlags))
    {
        const ImVec2 canvasPos = ImGui::GetCursorScreenPos();
        const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
        ImDrawList* drawList = ImGui::GetWindowDrawList();

        constexpr float padX = 6.0f;
        constexpr float padY = 4.0f;
        constexpr float scrollBarW = 10.0f;

        const float usableW = std::max(cellW * 10.0f, canvasSize.x - padX * 2.0f - scrollBarW);
        const float usableH = std::max(cellH * 4.0f, canvasSize.y - padY * 2.0f);

        const auto targetCols = static_cast<std::uint16_t>(
            std::clamp(static_cast<int>(std::floor(usableW / cellW)), 10, 400));
        const auto targetRows = static_cast<std::uint16_t>(
            std::clamp(static_cast<int>(std::floor(usableH / cellH)), 4, 200));

        if (targetCols != buf.GetCols() || targetRows != buf.GetRows())
        {
            if (targetCols != tab.PendingCols || targetRows != tab.PendingRows)
            {
                tab.PendingCols = targetCols;
                tab.PendingRows = targetRows;
                tab.ResizeDebounceSec = 0.05f; // 50ms 리사이즈 디바운스
            }
        }

        const bool canvasHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
        if (canvasHovered && Engine::InputManager::Get().IsMouseButtonDown(Engine::EMouseButton::Left))
        {
            ImGui::SetWindowFocus();
        }
        m_CanvasFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
        if (m_CanvasFocused)
        {
            ImGui::SetNextFrameWantCaptureKeyboard(true);
        }

        const std::uint16_t cols = buf.GetCols();
        const std::uint16_t rows = buf.GetRows();
        const std::size_t sbCount = buf.GetScrollbackCount();
        const std::size_t totalLines = buf.GetTotalLineCount();

        if (tab.ScrollOffset > sbCount)
            tab.ScrollOffset = sbCount;

        const std::size_t firstVisibleRow = sbCount - tab.ScrollOffset;
        const ImVec2 gridOrigin(canvasPos.x + padX, canvasPos.y + padY);

        HandleCanvasMouse(tab, gridOrigin, cellW, cellH, firstVisibleRow, totalLines, cols, rows);

        // 우클릭 컨텍스트 메뉴 (복사 / 붙여넣기 / 지우기 / 재시작)
        if (ImGui::BeginPopupContextWindow("##TerminalContextMenu", ImGuiPopupFlags_MouseButtonRight))
        {
            const auto& shortcuts = ShortcutManager::Get();
            if (ImGui::MenuItem(LOCAL_LABEL("Terminal.CopySelection").c_str(), shortcuts.GetShortcutHint("Edit.Copy"), false, tab.HasSelection))
                CopySelectionToClipboard(tab);
            if (ImGui::MenuItem(LOCAL_LABEL("Terminal.PasteClipboard").c_str(), shortcuts.GetShortcutHint("Edit.Paste")))
                PasteClipboardToTab(tab);
            ImGui::Separator();
            if (ImGui::MenuItem(LOCAL_LABEL("Terminal.Clear").c_str()))
                ClearActiveTab();
            if (ImGui::MenuItem(LOCAL_LABEL("Terminal.Restart").c_str()))
            {
                tab.Session->Restart();
                tab.ScrollOffset = 0;
                tab.HasSelection = false;
            }
            ImGui::EndPopup();
        }

        // 클리핑 영역 안에서 고정폭 셀 그리드 배칭 렌더링
        drawList->PushClipRect(canvasPos, ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y), true);

        const ImU32 selBgColor = IM_COL32(66, 133, 244, 140);
        std::string runUtf8;
        runUtf8.reserve(cols * 2);

        for (std::uint16_t r = 0; r < rows; ++r)
        {
            const std::size_t vRow = firstVisibleRow + r;
            if (vRow >= totalLines)
                break;

            const float rowY = gridOrigin.y + static_cast<float>(r) * cellH;

            // 1패스: 배경 및 선택 영역 사각형 배칭
            std::uint16_t bgRunStart = 0;
            bool bgRunActive = false;
            ImU32 bgRunColor = 0;

            auto flushBgRun = [&](std::uint16_t endCol)
            {
                if (!bgRunActive || endCol <= bgRunStart)
                    return;
                drawList->AddRectFilled(
                    ImVec2(gridOrigin.x + static_cast<float>(bgRunStart) * cellW, rowY),
                    ImVec2(gridOrigin.x + static_cast<float>(endCol) * cellW, rowY + cellH),
                    bgRunColor
                );
                bgRunActive = false;
            };

            // 2패스용 셀 캐시 (같은 행 1회 조회)
            std::vector<TerminalCell> rowCells;
            rowCells.reserve(cols);
            for (std::uint16_t c = 0; c < cols; ++c)
            {
                rowCells.push_back(buf.GetCell(vRow, c));
            }

            for (std::uint16_t c = 0; c < cols; ++c)
            {
                const TerminalCell& cell = rowCells[c];
                const bool selected = tab.HasSelection && IsCellSelected(tab, vRow, c);
                const bool hasCustomBg = (cell.Background != defaultBg);

                if (selected || hasCustomBg)
                {
                    const ImU32 colU32 = selected ? selBgColor : ToImU32(cell.Background);
                    if (bgRunActive && bgRunColor == colU32)
                    {
                        continue;
                    }
                    flushBgRun(c);
                    bgRunStart = c;
                    bgRunColor = colU32;
                    bgRunActive = true;
                }
                else
                {
                    flushBgRun(c);
                }
            }
            flushBgRun(cols);

            // 2패스: 반각 텍스트 런 배칭 + 전각(한글/CJK) 정확 열 정렬 렌더링
            std::uint16_t textRunStart = 0;
            ImU32 textRunColor = 0;
            std::uint8_t textRunStyle = 0;
            runUtf8.clear();

            auto flushTextRun = [&]()
            {
                if (runUtf8.empty())
                    return;
                const ImVec2 pos(gridOrigin.x + static_cast<float>(textRunStart) * cellW, rowY);
                drawList->AddText(activeFont, fontSize, pos, textRunColor, runUtf8.data(), runUtf8.data() + runUtf8.size());
                if (textRunStyle & TerminalCellStyle_Bold)
                {
                    drawList->AddText(activeFont, fontSize, ImVec2(pos.x + 0.6f, pos.y), textRunColor,
                        runUtf8.data(), runUtf8.data() + runUtf8.size());
                }
                runUtf8.clear();
            };

            for (std::uint16_t c = 0; c < cols; ++c)
            {
                const TerminalCell& cell = rowCells[c];
                if (cell.Width == 0)
                    continue;

                const ImU32 fgU32 = ToImU32(cell.Foreground);
                const float cellX = gridOrigin.x + static_cast<float>(c) * cellW;
                const float spanW = static_cast<float>(cell.Width) * cellW;

                if (cell.Style & TerminalCellStyle_Underline)
                {
                    drawList->AddLine(ImVec2(cellX, rowY + cellH - 2.0f), ImVec2(cellX + spanW, rowY + cellH - 2.0f), fgU32, 1.0f);
                }
                if (cell.Style & TerminalCellStyle_Strike)
                {
                    drawList->AddLine(ImVec2(cellX, rowY + cellH * 0.5f), ImVec2(cellX + spanW, rowY + cellH * 0.5f), fgU32, 1.0f);
                }

                if (cell.Utf8.empty())
                {
                    flushTextRun();
                    continue;
                }

                if (cell.Width >= 2)
                {
                    // 전각(한글/CJK)은 고정폭 그리드 열 오차를 막기 위해 해당 셀 좌표에 직접 배치
                    flushTextRun();
                    const ImVec2 pos(cellX, rowY);
                    drawList->AddText(activeFont, fontSize, pos, fgU32, cell.Utf8.data(), cell.Utf8.data() + cell.Utf8.size());
                    if (cell.Style & TerminalCellStyle_Bold)
                    {
                        drawList->AddText(activeFont, fontSize, ImVec2(pos.x + 0.6f, pos.y), fgU32,
                            cell.Utf8.data(), cell.Utf8.data() + cell.Utf8.size());
                    }
                    continue;
                }

                if (runUtf8.empty())
                {
                    textRunStart = c;
                    textRunColor = fgU32;
                    textRunStyle = cell.Style;
                    runUtf8.append(cell.Utf8);
                }
                else if (fgU32 == textRunColor &&
                    (cell.Style & TerminalCellStyle_Bold) == (textRunStyle & TerminalCellStyle_Bold))
                {
                    runUtf8.append(cell.Utf8);
                }
                else
                {
                    flushTextRun();
                    textRunStart = c;
                    textRunColor = fgU32;
                    textRunStyle = cell.Style;
                    runUtf8.append(cell.Utf8);
                }
            }
            flushTextRun();
        }

        // 3패스: 커서 및 한글 IME 조합 인라인 프리뷰
        const float cursorX = gridOrigin.x + static_cast<float>(buf.GetCursorCol()) * cellW;
        const float cursorY = gridOrigin.y + static_cast<float>(buf.GetCursorRow()) * cellH;
        m_LastCursorScreenPos = ImVec2(cursorX, cursorY);

        if (tab.ScrollOffset == 0 && buf.IsCursorVisible())
        {
            const ImU32 cursorFill = m_CanvasFocused ? IM_COL32(229, 233, 240, 175) : IM_COL32(229, 233, 240, 90);
            if (!m_CanvasFocused)
            {
                drawList->AddRect(ImVec2(cursorX, cursorY), ImVec2(cursorX + cellW, cursorY + cellH), cursorFill, 0.0f, 0, 1.0f);
            }
            else
            {
                switch (buf.GetCursorShape())
                {
                case ETerminalCursorShape::Underline:
                    drawList->AddRectFilled(ImVec2(cursorX, cursorY + cellH - 2.5f), ImVec2(cursorX + cellW, cursorY + cellH), cursorFill);
                    break;
                case ETerminalCursorShape::BarLeft:
                    drawList->AddRectFilled(ImVec2(cursorX, cursorY), ImVec2(cursorX + 2.0f, cursorY + cellH), cursorFill);
                    break;
                case ETerminalCursorShape::Block:
                default:
                    drawList->AddRectFilled(ImVec2(cursorX, cursorY), ImVec2(cursorX + cellW, cursorY + cellH), cursorFill);
                    break;
                }
            }
        }

        if (m_CanvasFocused && !m_ImeComposition.empty() && tab.ScrollOffset == 0)
        {
            const ImVec2 imeSize = activeFont->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, m_ImeComposition.c_str());
            const ImVec2 imeMin(cursorX, cursorY);
            const ImVec2 imeMax(cursorX + std::max(imeSize.x + 4.0f, cellW * 2.0f), cursorY + cellH);
            drawList->AddRectFilled(imeMin, imeMax, IM_COL32(45, 78, 128, 235), 2.0f);
            drawList->AddText(activeFont, fontSize, ImVec2(cursorX + 2.0f, cursorY),
                IM_COL32(255, 255, 255, 255), m_ImeComposition.data(), m_ImeComposition.data() + m_ImeComposition.size());
            drawList->AddLine(ImVec2(imeMin.x, imeMax.y - 1.5f), ImVec2(imeMax.x, imeMax.y - 1.5f),
                IM_COL32(130, 196, 250, 255), 1.5f);
        }

        // 우측 스크롤백 인디케이터
        if (sbCount > 0 && canvasSize.y > 24.0f)
        {
            const float trackX = canvasPos.x + canvasSize.x - scrollBarW + 2.0f;
            const float trackY0 = canvasPos.y + 4.0f;
            const float trackH = canvasSize.y - 8.0f;
            const float ratioVisible = static_cast<float>(rows) / static_cast<float>(totalLines);
            const float thumbH = std::max(20.0f, trackH * ratioVisible);
            const float scrollRatio = 1.0f - (static_cast<float>(tab.ScrollOffset) / static_cast<float>(sbCount));
            const float thumbY = trackY0 + (trackH - thumbH) * scrollRatio;
            drawList->AddRectFilled(
                ImVec2(trackX, thumbY),
                ImVec2(trackX + scrollBarW - 4.0f, thumbY + thumbH),
                IM_COL32(140, 150, 165, 130),
                3.0f
            );
        }

        drawList->PopClipRect();
    }
    ImGui::EndChild();

    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (monoFont)
        ImGui::PopFont();
}

void TerminalPanel::HandleCanvasMouse(TerminalTab& tab, const ImVec2& gridOrigin, float cellW, float cellH,
    std::size_t firstVisibleRow, std::size_t totalLines, std::uint16_t cols, std::uint16_t rows)
{
    const bool hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    auto& input = Engine::InputManager::Get();
    const float wheelDeltaY = input.GetMouseScrollDeltaY();

    if (hovered && wheelDeltaY != 0.0f)
    {
        const std::size_t sbCount = tab.Session->GetBuffer().GetScrollbackCount();
        if (sbCount > 0)
        {
            const int delta = static_cast<int>(std::round(wheelDeltaY * 3.0f));
            if (delta > 0)
                tab.ScrollOffset = std::min(sbCount, tab.ScrollOffset + static_cast<std::size_t>(delta));
            else if (delta < 0)
            {
                const std::size_t step = static_cast<std::size_t>(-delta);
                tab.ScrollOffset = (tab.ScrollOffset > step) ? (tab.ScrollOffset - step) : 0;
            }
        }
    }

    auto screenToCell = [&](const Engine::vec2& pos) -> CellCoord
    {
        const int relCol = static_cast<int>(std::floor((pos.x - gridOrigin.x) / cellW));
        const int relRow = static_cast<int>(std::floor((pos.y - gridOrigin.y) / cellH));
        const int clampedCol = std::clamp(relCol, 0, static_cast<int>(cols) - 1);
        const int clampedRow = std::clamp(relRow, 0, static_cast<int>(rows) - 1);
        const std::size_t vRow = std::min(firstVisibleRow + static_cast<std::size_t>(clampedRow),
            totalLines > 0 ? totalLines - 1 : 0);
        return { vRow, static_cast<std::uint16_t>(clampedCol) };
    };

    const Engine::vec2 mouseScreen = input.GetScreenMousePosition();

    if (hovered && input.IsMouseButtonDown(Engine::EMouseButton::Left))
    {
        const CellCoord hit = screenToCell(mouseScreen);
        tab.SelectionAnchor = hit;
        tab.SelectionHead = hit;
        tab.IsSelecting = true;
        tab.HasSelection = false;
    }

    if (tab.IsSelecting)
    {
        if (input.IsMouseButtonPressed(Engine::EMouseButton::Left))
        {
            const CellCoord head = screenToCell(mouseScreen);
            tab.SelectionHead = head;
            if (head.Row != tab.SelectionAnchor.Row || head.Col != tab.SelectionAnchor.Col)
                tab.HasSelection = true;
        }
        else
        {
            tab.IsSelecting = false;
        }
    }
}

bool TerminalPanel::IsCellSelected(const TerminalTab& tab, std::size_t virtualRow, std::uint16_t col) const
{
    if (!tab.HasSelection)
        return false;

    CellCoord a = tab.SelectionAnchor;
    CellCoord b = tab.SelectionHead;
    if (a.Row > b.Row || (a.Row == b.Row && a.Col > b.Col))
        std::swap(a, b);

    if (virtualRow < a.Row || virtualRow > b.Row)
        return false;
    if (virtualRow == a.Row && col < a.Col)
        return false;
    if (virtualRow == b.Row && col > b.Col)
        return false;
    return true;
}

void TerminalPanel::CopySelectionToClipboard(TerminalTab& tab)
{
    if (!tab.HasSelection || !tab.Session)
        return;

    const std::string text = tab.Session->GetBuffer().ExtractText(
        tab.SelectionAnchor.Row, tab.SelectionAnchor.Col,
        tab.SelectionHead.Row, tab.SelectionHead.Col);
    if (!text.empty())
    {
        SDL_SetClipboardText(text.c_str());
    }
    tab.HasSelection = false;
    tab.IsSelecting = false;
}

void TerminalPanel::PasteClipboardToTab(TerminalTab& tab)
{
    if (!tab.Session || !tab.Session->IsAlive())
        return;

    char* clip = SDL_GetClipboardText();
    if (!clip)
        return;

    const std::string_view text(clip);
    if (!text.empty())
    {
        tab.Session->SendPaste(text);
        tab.ScrollOffset = 0;
        tab.HasSelection = false;
    }
    SDL_free(clip);
}

void TerminalPanel::UpdateImeState(bool canvasFocused, const ImVec2& cursorScreenPos, float cellH)
{
    if (!ImGuiManager::IsCreated())
        return;

    SDL_Window* window = ImGuiManager::Get().GetMainWindow();
    if (!window)
        return;

    if (canvasFocused)
    {
        if (!SDL_TextInputActive(window))
        {
            SDL_StartTextInput(window);
        }
        m_ImeOwnedByTerminal = true;

        int winX = 0;
        int winY = 0;
        SDL_GetWindowPosition(window, &winX, &winY);
        SDL_Rect imeRect{};
        imeRect.x = static_cast<int>(cursorScreenPos.x) - winX;
        imeRect.y = static_cast<int>(cursorScreenPos.y) - winY;
        imeRect.w = 24;
        imeRect.h = static_cast<int>(std::ceil(cellH));
        SDL_SetTextInputArea(window, &imeRect, 0);
    }
    else if (m_ImeOwnedByTerminal)
    {
        m_ImeOwnedByTerminal = false;
        m_ImeComposition.clear();
        if (ImGui::GetCurrentContext() && !ImGui::GetIO().WantTextInput && SDL_TextInputActive(window))
        {
            SDL_StopTextInput(window);
        }
    }
}

void TerminalPanel::ProcessEvent(const SDL_Event* event)
{
    if (!event || !m_Open || !m_CanvasFocused)
        return;

    if (ImGui::GetCurrentContext() &&
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        return;

    auto* tab = GetActiveTab();
    if (!tab || !tab->Session)
        return;

    if (event->type == SDL_EVENT_TEXT_EDITING)
    {
        m_ImeComposition = (event->edit.text != nullptr) ? event->edit.text : "";
        return;
    }

    if (event->type == SDL_EVENT_TEXT_INPUT)
    {
        m_ImeComposition.clear();
        if (event->text.text && event->text.text[0] != '\0' && tab->Session->IsAlive())
        {
            tab->Session->WriteRawInput(event->text.text);
            tab->ScrollOffset = 0;
            tab->HasSelection = false;
        }
        return;
    }

    if (event->type != SDL_EVENT_KEY_DOWN)
        return;

    // 한글 IME 조합 중에는 키 입력을 OS IME가 처리하도록 양보
    if (!m_ImeComposition.empty())
        return;

    const SDL_Keycode key = event->key.key;
    const SDL_Keymod mod = event->key.mod;
    const bool ctrl = (mod & SDL_KMOD_CTRL) != 0;
    const bool shift = (mod & SDL_KMOD_SHIFT) != 0;
    const bool alt = (mod & SDL_KMOD_ALT) != 0;

    // 터미널 토글(Ctrl+`) 및 탭 관리(Ctrl+Shift+T / Ctrl+Shift+L)는 ShortcutManager에 위임
    if (ctrl && !alt && !shift && key == SDLK_GRAVE)
        return;
    if (ctrl && shift && !alt && (key == SDLK_T || key == SDLK_L))
        return;

    // Shift+PageUp / Shift+PageDown: 로컬 스크롤백 탐색
    if (shift && !ctrl && !alt && (key == SDLK_PAGEUP || key == SDLK_PAGEDOWN))
    {
        const std::size_t sbCount = tab->Session->GetBuffer().GetScrollbackCount();
        const std::size_t step = std::max<std::size_t>(1, tab->Session->GetBuffer().GetRows() / 2);
        if (key == SDLK_PAGEUP)
            tab->ScrollOffset = std::min(sbCount, tab->ScrollOffset + step);
        else
            tab->ScrollOffset = (tab->ScrollOffset > step) ? (tab->ScrollOffset - step) : 0;
        return;
    }

    // Ctrl+C 정책: 선택 텍스트가 있으면 복사 후 선택 해제, 없으면 SIGINT(0x03) 전송
    if (ctrl && !alt && !shift && key == SDLK_C)
    {
        if (tab->HasSelection)
        {
            CopySelectionToClipboard(*tab);
        }
        else if (tab->Session->IsAlive())
        {
            tab->Session->WriteRawInput("\x03");
            tab->ScrollOffset = 0;
        }
        return;
    }

    // Ctrl+V / Ctrl+Shift+V: 클립보드 UTF-8 붙여넣기 (Bracketed Paste 자동 래핑)
    if (ctrl && !alt && key == SDLK_V)
    {
        PasteClipboardToTab(*tab);
        return;
    }

    if (!tab->Session->IsAlive())
        return;

    // Ctrl+A .. Ctrl+Z 제어 문자 (0x01 .. 0x1A)
    if (ctrl && !alt && !shift && key >= SDLK_A && key <= SDLK_Z)
    {
        const char ctrlByte = static_cast<char>(1 + (key - SDLK_A));
        tab->Session->WriteRawInput(std::string_view(&ctrlByte, 1));
        tab->ScrollOffset = 0;
        tab->HasSelection = false;
        return;
    }

    const ETerminalKey termKey = SdlKeyToTerminalKey(key);
    if (termKey != ETerminalKey::None)
    {
        tab->Session->SendKey(termKey, SdlModToTerminalMod(mod));
        tab->ScrollOffset = 0;
        tab->HasSelection = false;
    }
}

END
