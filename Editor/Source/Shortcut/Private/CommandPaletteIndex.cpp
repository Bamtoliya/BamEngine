#include "CommandPaletteIndex.h"

#include <algorithm>
#include <cctype>

namespace Editor
{
    namespace
    {
        std::string ToLowerAscii(std::string_view input)
        {
            std::string out;
            out.reserve(input.size());
            for (const unsigned char ch : input)
            {
                if (ch >= 'A' && ch <= 'Z')
                    out.push_back(static_cast<char>(ch - 'A' + 'a'));
                else
                    out.push_back(static_cast<char>(ch));
            }
            return out;
        }

        bool IsWordSeparator(char ch) noexcept
        {
            return ch == ' ' || ch == '\t' || ch == '.' || ch == '_' || ch == '-' || ch == '/' || ch == ':' || ch == '(' || ch == ')';
        }

        std::vector<std::string> TokenizeQuery(std::string_view query)
        {
            std::vector<std::string> tokens;
            std::size_t i = 0;
            while (i < query.size())
            {
                while (i < query.size() && std::isspace(static_cast<unsigned char>(query[i])))
                    ++i;
                const std::size_t start = i;
                while (i < query.size() && !std::isspace(static_cast<unsigned char>(query[i])))
                    ++i;
                if (i > start)
                    tokens.push_back(ToLowerAscii(query.substr(start, i - start)));
            }
            return tokens;
        }

        std::vector<ExternalPaletteCommand>& ExternalCommandStorage()
        {
            static std::vector<ExternalPaletteCommand> s_Commands;
            return s_Commands;
        }
    }

    int CommandPaletteIndex::ScoreTokenAgainstField(std::string_view lowerToken, std::string_view lowerField, bool allowSubsequence)
    {
        if (lowerToken.empty() || lowerField.empty())
            return -1;

        if (lowerField == lowerToken)
            return 1200;

        if (lowerField.starts_with(lowerToken))
            return 900 - static_cast<int>((std::min)(lowerField.size() - lowerToken.size(), std::size_t{ 120 }));

        const std::size_t pos = lowerField.find(lowerToken);
        if (pos != std::string_view::npos)
        {
            const bool wordBoundary = (pos == 0) || IsWordSeparator(lowerField[pos - 1]);
            const int base = wordBoundary ? 700 : 500;
            const int lengthPenalty = static_cast<int>((std::min)(lowerField.size() - lowerToken.size(), std::size_t{ 60 }));
            return base - static_cast<int>((std::min)(pos, std::size_t{ 150 })) - lengthPenalty;
        }

        if (!allowSubsequence)
            return -1;

        // 비ASCII(UTF-8 멀티바이트, 예: 한글) 시퀀스는 바이트 단위 부분수열 매칭 시 오탐을 막기 위해 연속 부분문자열만 허용한다.
        for (const unsigned char ch : lowerToken)
        {
            if (ch >= 0x80u)
                return -1;
        }

        std::size_t tokenIdx = 0;
        std::size_t lastMatch = 0;
        int score = 180;
        for (std::size_t fieldIdx = 0; fieldIdx < lowerField.size() && tokenIdx < lowerToken.size(); ++fieldIdx)
        {
            if (lowerField[fieldIdx] != lowerToken[tokenIdx])
                continue;

            if (tokenIdx == 0)
            {
                if (fieldIdx == 0 || IsWordSeparator(lowerField[fieldIdx - 1]))
                    score += 30;
            }
            else
            {
                if (fieldIdx == lastMatch + 1)
                    score += 18;
                else
                {
                    if (IsWordSeparator(lowerField[fieldIdx - 1]))
                        score += 24;
                    score -= static_cast<int>((std::min)(fieldIdx - lastMatch - 1, std::size_t{ 12 }));
                }
            }
            lastMatch = fieldIdx;
            ++tokenIdx;
        }

        if (tokenIdx != lowerToken.size())
            return -1;

        const int lengthPenalty = static_cast<int>((std::min)(lowerField.size() - lowerToken.size(), std::size_t{ 40 })) * 2;
        return (std::max)(score - lengthPenalty, 1);
    }

    std::vector<CommandPaletteMatch> CommandPaletteIndex::Search(
        std::string_view query,
        const std::vector<CommandPaletteEntry>& entries) const
    {
        const std::vector<std::string> tokens = TokenizeQuery(query);
        std::vector<CommandPaletteMatch> matches;
        matches.reserve(entries.size());

        for (std::size_t index = 0; index < entries.size(); ++index)
        {
            const CommandPaletteEntry& entry = entries[index];
            const int mruRank = GetMruRank(entry.Id);
            const int mruBonus = (mruRank >= 0) ? static_cast<int>((MaxMruEntries - static_cast<std::size_t>(mruRank)) * 20) : 0;
            const int stateBonus = (entry.Enabled ? 120 : 0) + (entry.ContextLocal ? 40 : 0);

            if (tokens.empty())
            {
                matches.push_back({ index, mruBonus + stateBonus, mruRank });
                continue;
            }

            const std::string lowerName = ToLowerAscii(entry.DisplayName);
            const std::string lowerCategory = ToLowerAscii(entry.Category);
            const std::string lowerId = ToLowerAscii(entry.Id);
            const std::string lowerKeywords = ToLowerAscii(entry.Keywords);

            int totalScore = 0;
            bool allMatched = true;
            for (const std::string& token : tokens)
            {
                int bestTokenScore = ScoreTokenAgainstField(token, lowerName, true);

                const int idScore = ScoreTokenAgainstField(token, lowerId, true);
                if (idScore >= 0)
                    bestTokenScore = (std::max)(bestTokenScore, (idScore * 8) / 10);

                const int categoryScore = ScoreTokenAgainstField(token, lowerCategory, false);
                if (categoryScore >= 0)
                    bestTokenScore = (std::max)(bestTokenScore, (categoryScore * 7) / 10);

                const int keywordScore = ScoreTokenAgainstField(token, lowerKeywords, false);
                if (keywordScore >= 0)
                    bestTokenScore = (std::max)(bestTokenScore, (keywordScore * 75) / 100);

                if (bestTokenScore < 0)
                {
                    allMatched = false;
                    break;
                }
                totalScore += bestTokenScore;
            }

            if (allMatched)
                matches.push_back({ index, totalScore + mruBonus + stateBonus, mruRank });
        }

        std::stable_sort(matches.begin(), matches.end(), [&](const CommandPaletteMatch& lhs, const CommandPaletteMatch& rhs)
        {
            if (lhs.Score != rhs.Score)
                return lhs.Score > rhs.Score;
            const auto& a = entries[lhs.EntryIndex];
            const auto& b = entries[rhs.EntryIndex];
            if (a.Enabled != b.Enabled)
                return a.Enabled && !b.Enabled;
            if ((lhs.MruRank >= 0) != (rhs.MruRank >= 0))
                return lhs.MruRank >= 0;
            if (lhs.MruRank != rhs.MruRank)
                return lhs.MruRank < rhs.MruRank;
            if (a.Category != b.Category)
                return a.Category < b.Category;
            if (a.DisplayName != b.DisplayName)
                return a.DisplayName < b.DisplayName;
            return a.Id < b.Id;
        });

        return matches;
    }

    void CommandPaletteIndex::RecordExecution(std::string_view commandId)
    {
        if (commandId.empty())
            return;

        std::erase_if(m_RecentIds, [commandId](const std::string& existing) { return existing == commandId; });
        m_RecentIds.insert(m_RecentIds.begin(), std::string(commandId));
        if (m_RecentIds.size() > MaxMruEntries)
            m_RecentIds.resize(MaxMruEntries);
    }

    int CommandPaletteIndex::GetMruRank(std::string_view commandId) const
    {
        for (std::size_t i = 0; i < m_RecentIds.size(); ++i)
        {
            if (m_RecentIds[i] == commandId)
                return static_cast<int>(i);
        }
        return -1;
    }

    bool CommandPaletteIndex::RegisterExternalCommand(ExternalPaletteCommand command)
    {
        if (!command.Owner || command.Id.empty() || !command.Execute)
            return false;

        auto& storage = ExternalCommandStorage();
        for (auto& existing : storage)
        {
            if (existing.Id == command.Id)
            {
                if (existing.Owner != command.Owner)
                    return false;
                existing = std::move(command);
                return true;
            }
        }
        storage.push_back(std::move(command));
        return true;
    }

    std::size_t CommandPaletteIndex::UnregisterExternalCommands(const void* owner)
    {
        if (!owner)
            return 0;
        auto& storage = ExternalCommandStorage();
        return std::erase_if(storage, [owner](const ExternalPaletteCommand& cmd) { return cmd.Owner == owner; });
    }

    bool CommandPaletteIndex::UnregisterExternalCommand(const void* owner, std::string_view id)
    {
        if (!owner || id.empty())
            return false;
        auto& storage = ExternalCommandStorage();
        return std::erase_if(storage, [owner, id](const ExternalPaletteCommand& cmd) {
            return cmd.Owner == owner && cmd.Id == id;
        }) > 0;
    }

    void CommandPaletteIndex::ClearExternalCommands()
    {
        ExternalCommandStorage().clear();
    }

    const std::vector<ExternalPaletteCommand>& CommandPaletteIndex::GetExternalCommands()
    {
        return ExternalCommandStorage();
    }

    bool CommandPaletteIndex::CanExecuteExternalCommand(std::string_view id)
    {
        for (const auto& cmd : ExternalCommandStorage())
        {
            if (cmd.Id == id)
                return cmd.CanExecute ? cmd.CanExecute() : true;
        }
        return false;
    }

    bool CommandPaletteIndex::TryExecuteExternalCommand(std::string_view id)
    {
        std::function<void()> handler;
        for (const auto& cmd : ExternalCommandStorage())
        {
            if (cmd.Id != id)
                continue;
            if (cmd.CanExecute && !cmd.CanExecute())
                return false;
            handler = cmd.Execute;
            break;
        }
        if (!handler)
            return false;
        handler();
        return true;
    }
}
