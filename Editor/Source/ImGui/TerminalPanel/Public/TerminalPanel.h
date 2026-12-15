#pragma once

#include "ImGuiInterface.h"
#include "TerminalSession.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

BEGIN(Editor)

class TerminalPanel final : public IImGui
{
public:
    TerminalPanel();
    ~TerminalPanel() override;

    void Free() override;
    void Update(f32 dt) override;
    void Draw() override;
    void ProcessEvent(const SDL_Event* event) override;

    [[nodiscard]] bool ShouldUpdateWhenClosed() const override { return !m_Tabs.empty(); }
    [[nodiscard]] EShortcutContext GetShortcutContext() const override { return EShortcutContext::Terminal; }
    [[nodiscard]] EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::Diagnostics; }

    // 지정 작업 디렉터리(비어 있으면 활성 프로젝트 루트)와 셸 명령으로 새 터미널 탭을 연다.
    void OpenNewTab(const std::filesystem::path& workingDir = {}, const std::string& commandLine = {});
    void ClearActiveTab();
    void CloseAllTabs();

protected:
    EResult OnInitialize(void* arg) override;

private:
    struct CellCoord
    {
        std::size_t Row = 0;
        std::uint16_t Col = 0;
    };

    struct TerminalTab
    {
        std::uint32_t Id = 0;
        std::string Label;
        std::string CommandLine;
        std::filesystem::path WorkingDirectory;
        std::unique_ptr<TerminalSession> Session;

        std::size_t ScrollOffset = 0; // 0 = 최하단 고정, >0 = 스크롤백 위로 이동한 줄 수
        std::uint64_t LastDamageSerial = 0;

        bool HasSelection = false;
        bool IsSelecting = false;
        CellCoord SelectionAnchor{};
        CellCoord SelectionHead{};

        std::uint16_t PendingCols = 0;
        std::uint16_t PendingRows = 0;
        float ResizeDebounceSec = 0.0f;
    };

    void DrawToolbarAndTabs();
    void DrawTerminalCanvas(TerminalTab& tab);
    void HandleCanvasMouse(TerminalTab& tab, const ImVec2& gridOrigin, float cellW, float cellH,
        std::size_t firstVisibleRow, std::size_t totalLines, std::uint16_t cols, std::uint16_t rows);
    void CopySelectionToClipboard(TerminalTab& tab);
    void PasteClipboardToTab(TerminalTab& tab);
    void UpdateImeState(bool canvasFocused, const ImVec2& cursorScreenPos, float cellH);
    bool IsCellSelected(const TerminalTab& tab, std::size_t virtualRow, std::uint16_t col) const;

    TerminalTab* GetActiveTab();
    std::filesystem::path ResolveDefaultWorkingDir() const;

    std::vector<TerminalTab> m_Tabs;
    int m_ActiveTabIndex = -1;
    std::uint32_t m_NextTabId = 1;

    bool m_CanvasFocused = false;
    bool m_ImeOwnedByTerminal = false;
    bool m_RequestCanvasFocus = false;
    std::string m_ImeComposition;
    ImVec2 m_LastCursorScreenPos{ 0.0f, 0.0f };
    float m_LastCellHeight = 18.0f;
};

END
