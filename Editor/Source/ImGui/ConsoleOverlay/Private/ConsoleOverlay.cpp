#include "ConsoleOverlay.h"

#include "EditorUI.h"
#include "IconsFontAwesome7.h"
#include "InputManager.h"
#include "Logger.h"
#include "PIEManager.h"
#include "ShortcutManager.h"

#include <algorithm>
#include <cctype>
#include <cstring>

BEGIN(Editor)

namespace
{
    std::string ToLowerAscii(std::string_view text)
    {
        std::string out;
        out.reserve(text.size());
        for (const unsigned char ch : text)
            out.push_back(static_cast<char>(std::tolower(ch)));
        return out;
    }

    std::string ExtractLeadingToken(std::string_view text)
    {
        std::size_t i = 0;
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i])))
            ++i;
        std::size_t start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i])))
            ++i;
        return std::string(text.substr(start, i - start));
    }
}

ConsoleOverlay::~ConsoleOverlay()
{
    UnregisterEditorConsoleBindings();
}

void ConsoleOverlay::RegisterEditorConsoleBindings()
{
    if (m_BindingsRegistered)
        return;

    auto& console = Engine::ConsoleRegistry::Get();

    console.RegisterCommand({
        .Name = "editor.layout",
        .Usage = "editor.layout <default|2d_tilemap|wide_viewport|scripting_graph>",
        .Description = "Apply a built-in editor docking layout preset.",
        .Handler = [](const std::vector<std::string>& args) -> Engine::ConsoleCommandResult
        {
            if (args.empty())
                return Engine::ConsoleCommandResult::Fail(Engine::EConsoleResultCode::InvalidArguments,
                    "Usage: editor.layout <default|2d_tilemap|wide_viewport|scripting_graph>");
            if (!ShortcutManager::IsCreated())
                return Engine::ConsoleCommandResult::Fail(Engine::EConsoleResultCode::ExecutionFailed,
                    "ShortcutManager is not available.");

            const std::string preset = ToLowerAscii(args[0]);
            std::string actionId;
            if (preset == "default") actionId = "Layout.Preset.Default";
            else if (preset == "2d_tilemap" || preset == "2d" || preset == "twod") actionId = "Layout.Preset.TwoD";
            else if (preset == "wide_viewport" || preset == "wide") actionId = "Layout.Preset.WideViewport";
            else if (preset == "scripting_graph" || preset == "graph") actionId = "Layout.Preset.ScriptingGraph";
            else
                return Engine::ConsoleCommandResult::Fail(Engine::EConsoleResultCode::InvalidArguments,
                    "Unknown layout preset '" + args[0] + "'. Expected: default, 2d_tilemap, wide_viewport, scripting_graph.");

            if (!ShortcutManager::Get().ExecuteAction(actionId))
                return Engine::ConsoleCommandResult::Fail(Engine::EConsoleResultCode::ExecutionFailed,
                    "Layout preset action '" + actionId + "' is not registered or cannot execute right now.");

            return Engine::ConsoleCommandResult::Ok("Applied editor layout preset '" + preset + "'.");
        },
        .Owner = this
    });

    console.RegisterCommand({
        .Name = "pie.start",
        .Usage = "pie.start",
        .Description = "Start or resume Play In Editor.",
        .Handler = [](const std::vector<std::string>&) -> Engine::ConsoleCommandResult
        {
            if (!PIEManager::IsCreated())
                return Engine::ConsoleCommandResult::Fail(Engine::EConsoleResultCode::ExecutionFailed,
                    "PIEManager is not available.");
            auto& pie = PIEManager::Get();
            if (pie.IsEditing())
                pie.StartPlay();
            else if (pie.IsPaused())
                pie.Resume();
            return Engine::ConsoleCommandResult::Ok("PIE started.");
        },
        .Owner = this
    });

    console.RegisterCommand({
        .Name = "pie.stop",
        .Usage = "pie.stop",
        .Description = "Stop Play In Editor and return to Edit mode.",
        .Handler = [](const std::vector<std::string>&) -> Engine::ConsoleCommandResult
        {
            if (!PIEManager::IsCreated())
                return Engine::ConsoleCommandResult::Fail(Engine::EConsoleResultCode::ExecutionFailed,
                    "PIEManager is not available.");
            auto& pie = PIEManager::Get();
            if (!pie.IsEditing())
                pie.Stop();
            return Engine::ConsoleCommandResult::Ok("PIE stopped.");
        },
        .Owner = this
    });

    console.RegisterCommand({
        .Name = "editor.command",
        .Usage = "editor.command <actionId>",
        .Description = "Execute a registered ShortcutManager editor action by ID.",
        .Handler = [](const std::vector<std::string>& args) -> Engine::ConsoleCommandResult
        {
            if (args.empty())
                return Engine::ConsoleCommandResult::Fail(Engine::EConsoleResultCode::InvalidArguments,
                    "Usage: editor.command <actionId>");
            if (!ShortcutManager::IsCreated())
                return Engine::ConsoleCommandResult::Fail(Engine::EConsoleResultCode::ExecutionFailed,
                    "ShortcutManager is not available.");

            if (!ShortcutManager::Get().ExecuteAction(args[0]))
                return Engine::ConsoleCommandResult::Fail(Engine::EConsoleResultCode::ExecutionFailed,
                    "Editor action '" + args[0] + "' not found or cannot execute in current state.");
            return Engine::ConsoleCommandResult::Ok("Executed editor action '" + args[0] + "'.");
        },
        .Owner = this
    });

    console.SetClearHandler([this]() { m_Transcript.clear(); });
    m_BindingsRegistered = true;
}

void ConsoleOverlay::UnregisterEditorConsoleBindings()
{
    if (!m_BindingsRegistered)
        return;

    auto& console = Engine::ConsoleRegistry::Get();
    console.SetClearHandler({});
    console.UnregisterByOwner(this);
    m_BindingsRegistered = false;
}

void ConsoleOverlay::Toggle()
{
    if (m_Open)
        Close();
    else
        Open();
}

void ConsoleOverlay::Open()
{
    m_Open = true;
    m_RequestInputFocus = true;
    m_HistoryCursor = -1;
    RefreshCompletions();
}

void ConsoleOverlay::Close()
{
    m_Open = false;
    m_RequestInputFocus = false;
}

void ConsoleOverlay::RefreshCompletions()
{
    const std::string token = ExtractLeadingToken(m_InputBuf);
    m_Completions = Engine::ConsoleRegistry::Get().GetCompletions(token, 8);
    if (m_SelectedCompletion >= static_cast<int>(m_Completions.size()))
        m_SelectedCompletion = 0;
}

void ConsoleOverlay::ApplyCompletion(const Engine::ConsoleCompletionItem& item)
{
    const std::string completed = item.Name + " ";
    const std::size_t copyLen = std::min(completed.size(), sizeof(m_InputBuf) - 1);
    std::memcpy(m_InputBuf, completed.data(), copyLen);
    m_InputBuf[copyLen] = '\0';
    m_RequestInputFocus = true;
    RefreshCompletions();
}

void ConsoleOverlay::ExecuteInputLine(std::string_view rawLine)
{
    if (rawLine.empty())
        return;

    m_Transcript.push_back({ "> " + std::string(rawLine), true, false });
    const auto result = Engine::ConsoleRegistry::Get().ExecuteLine(rawLine, true);
    for (const auto& line : result.OutputLines)
    {
        m_Transcript.push_back({ line, false, !result.Succeeded() });
        if (result.Succeeded())
            BAM_LOG(Info, "Editor", "Console", "{}", line);
        else
            BAM_LOG(Warn, "Editor", "Console", "{}", line);
    }

    while (m_Transcript.size() > MaxTranscriptEntries)
        m_Transcript.pop_front();

    m_HistoryCursor = -1;
    m_HistoryDraft.clear();
    m_ScrollToBottom = true;
}

int ConsoleOverlay::InputTextCallback(ImGuiInputTextCallbackData* data)
{
    auto* self = static_cast<ConsoleOverlay*>(data->UserData);
    if (!self)
        return 0;

    if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion)
    {
        self->RefreshCompletions();
        if (!self->m_Completions.empty())
        {
            const int idx = std::clamp(self->m_SelectedCompletion, 0, static_cast<int>(self->m_Completions.size()) - 1);
            const std::string completed = self->m_Completions[static_cast<std::size_t>(idx)].Name + " ";
            data->DeleteChars(0, data->BufTextLen);
            data->InsertChars(0, completed.c_str());
            self->m_SelectedCompletion = (idx + 1) % static_cast<int>(self->m_Completions.size());
        }
    }
    else if (data->EventFlag == ImGuiInputTextFlags_CallbackHistory)
    {
        const auto history = Engine::ConsoleRegistry::Get().GetHistory();
        if (history.empty())
            return 0;

        if (data->EventKey == ImGuiKey_UpArrow)
        {
            if (self->m_HistoryCursor < 0)
            {
                self->m_HistoryDraft.assign(data->Buf, static_cast<std::size_t>(data->BufTextLen));
                self->m_HistoryCursor = static_cast<int>(history.size()) - 1;
            }
            else if (self->m_HistoryCursor > 0)
            {
                --self->m_HistoryCursor;
            }
        }
        else if (data->EventKey == ImGuiKey_DownArrow)
        {
            if (self->m_HistoryCursor >= 0)
            {
                ++self->m_HistoryCursor;
                if (self->m_HistoryCursor >= static_cast<int>(history.size()))
                    self->m_HistoryCursor = -1;
            }
        }

        const std::string& target = (self->m_HistoryCursor >= 0)
            ? history[static_cast<std::size_t>(self->m_HistoryCursor)]
            : self->m_HistoryDraft;
        data->DeleteChars(0, data->BufTextLen);
        data->InsertChars(0, target.c_str());
    }
    return 0;
}

void ConsoleOverlay::Draw()
{
    m_ClosedThisFrame = false;
    if (!m_Open)
        return;

    // InputManager 중앙 경로로 Esc / ` 닫기 처리 (원시 ImGui 입력 미사용)
    auto& input = Engine::InputManager::Get();
    if (!m_RequestInputFocus &&
        (input.IsKeyButtonDown(Engine::EKeyCode::Escape) ||
         (input.IsKeyButtonDown(Engine::EKeyCode::GraveAccent) && !input.IsCtrlPressed())))
    {
        Close();
        m_ClosedThisFrame = true;
        return;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float drawerWidth = std::max(360.0f, viewport->WorkSize.x);
    const float drawerHeight = std::clamp(viewport->WorkSize.y * 0.38f, 220.0f, 480.0f);

    ImGui::SetNextWindowPos(viewport->WorkPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(drawerWidth, drawerHeight), ImGuiCond_Always);
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowBgAlpha(0.94f);
    if (m_RequestInputFocus)
        ImGui::SetNextWindowFocus();

    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoTitleBar;

    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.09f, 0.11f, 0.96f));
    if (ImGui::Begin("##DeveloperConsoleOverlay", &m_Open, flags))
    {
        // 상단 헤더 바
        ImGui::AlignTextToFramePadding();
        const std::string headerTitle = std::string(ICON_FA_TERMINAL " ") + LOCAL("Console.OverlayTitle");
        ImGui::TextUnformatted(headerTitle.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("  %s", LOCAL_CSTR("Console.OverlayHint"));

        const float closeW = EditorUI::GetIconButtonSize(ICON_FA_XMARK, true).x;
        ImGui::SameLine(std::max(0.0f, ImGui::GetWindowContentRegionMax().x - closeW));
        if (EditorUI::SmallIconButton("##CloseConsoleOverlay", ICON_FA_XMARK, "EditorCommon.Close"))
        {
            Close();
        }
        ImGui::Separator();

        // 본문 출력 영역
        const bool showSuggestions = (m_InputBuf[0] != '\0') && !m_Completions.empty();
        const float suggestionHeight = showSuggestions
            ? std::min(150.0f, static_cast<float>(m_Completions.size()) * (ImGui::GetTextLineHeightWithSpacing()) + 12.0f)
            : 0.0f;
        const float inputReserve = ImGui::GetFrameHeightWithSpacing() + suggestionHeight + 10.0f;
        const float logHeight = std::max(60.0f, ImGui::GetContentRegionAvail().y - inputReserve);

        if (ImGui::BeginChild("##ConsoleOverlayTranscript", ImVec2(0.0f, logHeight), ImGuiChildFlags_Borders))
        {
            if (m_Transcript.empty())
            {
                EditorUI::EmptyState("Console.NoOutput");
            }
            else
            {
                for (const auto& entry : m_Transcript)
                {
                    if (entry.IsCommand)
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.78f, 1.00f, 1.0f));
                    else if (entry.IsError)
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.96f, 0.45f, 0.45f, 1.0f));
                    else
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.88f, 0.90f, 0.94f, 1.0f));

                    ImGui::TextWrapped("%s", entry.Text.c_str());
                    ImGui::PopStyleColor();
                }
            }
            if (m_ScrollToBottom)
            {
                ImGui::SetScrollHereY(1.0f);
                m_ScrollToBottom = false;
            }
        }
        ImGui::EndChild();

        // 하단 명령 입력 바
        const float runBtnW = EditorUI::GetTextButtonSize(LOCAL_CSTR("Console.Run")).x;
        const float inputW = std::max(120.0f, ImGui::GetContentRegionAvail().x - runBtnW - ImGui::GetStyle().ItemSpacing.x);

        if (m_RequestInputFocus)
        {
            ImGui::SetKeyboardFocusHere();
            m_RequestInputFocus = false;
        }

        ImGui::SetNextItemWidth(inputW);
        const ImGuiInputTextFlags inputFlags =
            ImGuiInputTextFlags_EnterReturnsTrue |
            ImGuiInputTextFlags_CallbackCompletion |
            ImGuiInputTextFlags_CallbackHistory;

        bool submitted = ImGui::InputTextWithHint("##ConsoleOverlayInput", LOCAL_CSTR("Console.CommandHint"),
            m_InputBuf, sizeof(m_InputBuf), inputFlags, &ConsoleOverlay::InputTextCallback, this);
        if (ImGui::IsItemEdited())
            RefreshCompletions();

        ImGui::SameLine();
        if (EditorUI::TextButton("##ConsoleOverlayRun", "Console.Run"))
            submitted = true;

        if (submitted && m_InputBuf[0] != '\0')
        {
            const std::string cmd(m_InputBuf);
            m_InputBuf[0] = '\0';
            ExecuteInputLine(cmd);
            RefreshCompletions();
            m_RequestInputFocus = true;
        }

        // 실시간 자동완성 목록
        if (showSuggestions)
        {
            if (ImGui::BeginChild("##ConsoleOverlaySuggestions", ImVec2(0.0f, suggestionHeight), ImGuiChildFlags_Borders))
            {
                for (int i = 0; i < static_cast<int>(m_Completions.size()); ++i)
                {
                    const auto& item = m_Completions[static_cast<std::size_t>(i)];
                    const std::string rowLabel = item.Name +
                        (item.Summary.empty() ? "" : "  [" + item.Summary + "]") +
                        (item.Description.empty() ? "" : "  - " + item.Description);
                    const bool selected = (i == m_SelectedCompletion);
                    if (ImGui::Selectable((rowLabel + "##ov_comp_" + std::to_string(i)).c_str(), selected))
                    {
                        ApplyCompletion(item);
                    }
                }
            }
            ImGui::EndChild();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

END
