#pragma once

#include "Editor_Includes.h"
#include "ConsoleRegistry.h"

#include <deque>
#include <string>
#include <vector>

BEGIN(Editor)

// 상단 드롭다운 개발자 콘솔 오버레이 (` 키 토글) 및 에디터 콘솔 명령 바인딩 소유자.
class ConsoleOverlay final
{
public:
    ConsoleOverlay() = default;
    ~ConsoleOverlay();

    ConsoleOverlay(const ConsoleOverlay&) = delete;
    ConsoleOverlay& operator=(const ConsoleOverlay&) = delete;

    void RegisterEditorConsoleBindings();
    void UnregisterEditorConsoleBindings();

    void Toggle();
    void Open();
    void Close();
    [[nodiscard]] bool IsOpen() const noexcept { return m_Open; }
    [[nodiscard]] bool WasClosedThisFrame() const noexcept { return m_ClosedThisFrame; }

    void Draw();

private:
    struct TranscriptEntry
    {
        std::string Text;
        bool IsCommand = false;
        bool IsError = false;
    };

    void ExecuteInputLine(std::string_view rawLine);
    void RefreshCompletions();
    void ApplyCompletion(const Engine::ConsoleCompletionItem& item);
    static int InputTextCallback(ImGuiInputTextCallbackData* data);

    bool m_Open = false;
    bool m_ClosedThisFrame = false;
    bool m_RequestInputFocus = false;
    bool m_ScrollToBottom = false;
    bool m_BindingsRegistered = false;

    char m_InputBuf[512] = {};
    int m_HistoryCursor = -1;
    std::string m_HistoryDraft;

    std::vector<Engine::ConsoleCompletionItem> m_Completions;
    int m_SelectedCompletion = 0;

    static constexpr std::size_t MaxTranscriptEntries = 300;
    std::deque<TranscriptEntry> m_Transcript;
};

END
