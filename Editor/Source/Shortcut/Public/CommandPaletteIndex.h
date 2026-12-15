#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
    struct CommandPaletteEntry
    {
        std::string Id;
        std::string DisplayName;
        std::string Category;
        std::string Keywords;
        std::string ShortcutHint;
        bool Enabled = true;
        bool ContextLocal = false;
    };

    struct CommandPaletteMatch
    {
        std::size_t EntryIndex = 0;
        int Score = 0;
        int MruRank = -1;
    };

    struct ExternalPaletteCommand
    {
        const void* Owner = nullptr;
        std::string Id;
        std::string DisplayNameKey;
        std::string CategoryKey;
        std::string Keywords;
        std::function<bool()> CanExecute;
        std::function<void()> Execute;
    };

    // ImGui 비의존 순수 검색·랭킹·MRU·외부 명령 레지스트리 코어.
    class CommandPaletteIndex
    {
    public:
        static constexpr std::size_t MaxMruEntries = 24;

        [[nodiscard]] std::vector<CommandPaletteMatch> Search(
            std::string_view query,
            const std::vector<CommandPaletteEntry>& entries) const;

        void RecordExecution(std::string_view commandId);
        [[nodiscard]] int GetMruRank(std::string_view commandId) const;
        [[nodiscard]] const std::vector<std::string>& GetRecentIds() const { return m_RecentIds; }
        void ClearRecent() { m_RecentIds.clear(); }

        // 단일 토큰의 텍스트 일치 점수(미일치 시 -1).
        [[nodiscard]] static int ScoreTokenAgainstField(std::string_view lowerToken, std::string_view lowerField, bool allowSubsequence);

        // 외부(플러그인 등) 명령 등록/해제 — Owner 토큰 기반 일괄 해제로 언로드 후 stale 콜백을 차단한다.
        static bool RegisterExternalCommand(ExternalPaletteCommand command);
        static std::size_t UnregisterExternalCommands(const void* owner);
        static bool UnregisterExternalCommand(const void* owner, std::string_view id);
        static void ClearExternalCommands();
        [[nodiscard]] static const std::vector<ExternalPaletteCommand>& GetExternalCommands();
        [[nodiscard]] static bool CanExecuteExternalCommand(std::string_view id);
        static bool TryExecuteExternalCommand(std::string_view id);

    private:
        std::vector<std::string> m_RecentIds;
    };
}
