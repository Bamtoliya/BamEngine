#pragma once

#include "Editor_Includes.h"
#include "CommandPaletteIndex.h"
#include "ShortcutTypes.h"
#include <optional>
#include <string>
#include <vector>

BEGIN(Editor)

class CommandPaletteModal
{
public:
    CommandPaletteModal() = default;
    ~CommandPaletteModal() = default;

    void Open(EShortcutContext activeContext = EShortcutContext::Global, std::wstring activePanel = {});
    void Close();
    [[nodiscard]] bool IsOpen() const { return m_IsOpen; }

    void Draw();
    // 팝업이 완전히 닫힌 다음 프레임에서 예약된 명령을 실행한다(모달 중첩·포커스 충돌 방지).
    void ProcessPendingExecution();

private:
    enum class ECommandKind : uint8
    {
        ShortcutAction,
        PanelFocus,
        ExternalCommand
    };

    struct ResolvedCommand
    {
        CommandPaletteEntry Entry;
        ECommandKind Kind = ECommandKind::ShortcutAction;
        std::wstring PanelName;
    };

    void RebuildCatalog();
    void RefreshMatches();
    void QueueExecution(const ResolvedCommand& command);

private:
    CommandPaletteIndex m_Index;
    bool m_OpenRequested = false;
    bool m_FocusSearchNextFrame = false;
    bool m_IsOpen = false;
    bool m_ScrollToSelection = false;

    EShortcutContext m_CapturedContext = EShortcutContext::Global;
    std::wstring m_CapturedPanelName;

    char m_SearchBuffer[256] = {};
    int m_SelectedIndex = 0;

    std::vector<ResolvedCommand> m_Catalog;
    std::vector<CommandPaletteEntry> m_Entries;
    std::vector<CommandPaletteMatch> m_Matches;

    struct PendingCommand
    {
        ECommandKind Kind = ECommandKind::ShortcutAction;
        std::string Id;
        std::wstring PanelName;
    };
    std::optional<PendingCommand> m_PendingExecution;
};

END
