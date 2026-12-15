#include "CommandPaletteIndex.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <string>
#include <vector>

namespace
{
    using namespace Editor;

    bool Expect(bool condition, const char* message)
    {
        if (!condition)
        {
            std::cerr << "[CommandPaletteCheck] FAILED: " << message << "\n";
            return false;
        }
        return true;
    }

    bool CheckDeterministicRankingAndBilingualSearch()
    {
        CommandPaletteIndex index;
        const std::vector<CommandPaletteEntry> entries = {
            { "File.SaveScene", "씬 저장하기", "씬", "save", "Ctrl+S", true, false },
            { "File.SaveSceneAs", "다른 이름으로 씬 저장...", "씬", "save as", "Ctrl+Shift+S", true, false },
            { "File.NewScene", "새 씬", "씬", "new", "Ctrl+N", true, false },
            { "Edit.Undo", "실행 취소", "편집", "undo", "Ctrl+Z", false, false },
            { "Panel.Open.Inspector", "인스펙터", "패널", "Inspector", "", true, false },
            { "Graph.SaveAs", "Save Graph As...", "Graph", "", "Ctrl+Shift+S", true, true },
            { "Demo.Save", "Save", "File", "", "", true, false }
        };

        // 1. Exact > Prefix > Substring > Subsequence 결정성 검증 (31-V01)
        const auto saveMatches = index.Search("save", entries);
        if (!Expect(saveMatches.size() >= 3, "save query should match at least 3 entries"))
            return false;
        if (!Expect(entries[saveMatches[0].EntryIndex].Id == "Demo.Save", "exact DisplayName match must rank first"))
            return false;

        // 동일 질의 반복 시 결과가 100% 결정적이어야 함
        const auto saveMatchesRepeat = index.Search("save", entries);
        if (!Expect(saveMatches.size() == saveMatchesRepeat.size(), "repeat search size mismatch"))
            return false;
        for (std::size_t i = 0; i < saveMatches.size(); ++i)
        {
            if (!Expect(saveMatches[i].EntryIndex == saveMatchesRepeat[i].EntryIndex &&
                        saveMatches[i].Score == saveMatchesRepeat[i].Score, "non-deterministic search order"))
                return false;
        }

        // 2. 한국어 다중 토큰 검색 + 영문 ID/키워드 검색 (31-03)
        const auto koreanMatches = index.Search("씬 저장", entries);
        if (!Expect(koreanMatches.size() == 2, "Korean multi-token query should match both save scene entries"))
            return false;
        if (!Expect(entries[koreanMatches[0].EntryIndex].Id == "File.SaveScene", "prefix Korean match should rank first"))
            return false;

        const auto inspectorMatches = index.Search("inspector", entries);
        if (!Expect(inspectorMatches.size() == 1 && entries[inspectorMatches[0].EntryIndex].Id == "Panel.Open.Inspector",
                    "English keyword should find Korean panel entry"))
            return false;

        // 3. 영문 부분수열(subsequence) 검색
        const auto subseqMatches = index.Search("fss", entries);
        if (!Expect(!subseqMatches.empty() && entries[subseqMatches[0].EntryIndex].Id == "File.SaveScene",
                    "subsequence 'fss' should match File.SaveScene"))
            return false;

        // 4. MRU 기록 및 빈 검색어 최상단 정렬
        index.RecordExecution("File.NewScene");
        index.RecordExecution("Panel.Open.Inspector");
        index.RecordExecution("File.NewScene"); // 중복 제거 후 최신으로 승격
        if (!Expect(index.GetMruRank("File.NewScene") == 0 && index.GetMruRank("Panel.Open.Inspector") == 1,
                    "MRU order should deduplicate and move latest to rank 0"))
            return false;

        const auto emptyMatches = index.Search("", entries);
        if (!Expect(emptyMatches.size() == entries.size(), "empty query must return all entries"))
            return false;
        if (!Expect(entries[emptyMatches[0].EntryIndex].Id == "File.NewScene" &&
                    entries[emptyMatches[1].EntryIndex].Id == "Panel.Open.Inspector",
                    "empty query must rank MRU entries first"))
            return false;

        // MRU 상한(MaxMruEntries) 검증
        for (std::size_t i = 0; i < CommandPaletteIndex::MaxMruEntries + 10; ++i)
            index.RecordExecution("Synthetic.Cmd." + std::to_string(i));
        if (!Expect(index.GetRecentIds().size() == CommandPaletteIndex::MaxMruEntries, "MRU must respect MaxMruEntries"))
            return false;

        return true;
    }

    bool CheckExternalCommandsAndDisableGuard()
    {
        CommandPaletteIndex::ClearExternalCommands();

        int pluginA = 1;
        int pluginB = 2;
        bool canRun = false;
        int runCount = 0;

        if (!Expect(CommandPaletteIndex::RegisterExternalCommand({
                .Owner = &pluginA,
                .Id = "PluginA.Sample",
                .DisplayNameKey = "Plugin Sample",
                .CategoryKey = "Plugin",
                .CanExecute = [&canRun]() { return canRun; },
                .Execute = [&runCount]() { ++runCount; }
            }), "RegisterExternalCommand should succeed"))
            return false;

        // 타 소유자의 동일 ID 덮어쓰기 금지
        if (!Expect(!CommandPaletteIndex::RegisterExternalCommand({
                .Owner = &pluginB,
                .Id = "PluginA.Sample",
                .DisplayNameKey = "Hijack",
                .Execute = [&runCount]() { runCount += 100; }
            }), "different owner must not overwrite existing command ID"))
            return false;

        // 비활성 명령 실행 금지 (31-V02)
        if (!Expect(!CommandPaletteIndex::CanExecuteExternalCommand("PluginA.Sample"), "disabled command must report false"))
            return false;
        if (!Expect(!CommandPaletteIndex::TryExecuteExternalCommand("PluginA.Sample") && runCount == 0,
                    "disabled command must not execute"))
            return false;

        // 실행 가능 전환 후 실행
        canRun = true;
        if (!Expect(CommandPaletteIndex::TryExecuteExternalCommand("PluginA.Sample") && runCount == 1,
                    "enabled command must execute"))
            return false;

        // 플러그인 언로드 시 Owner 토큰으로 일괄 해제 — stale 콜백 호출 불가 (31-V02)
        const std::size_t removed = CommandPaletteIndex::UnregisterExternalCommands(&pluginA);
        if (!Expect(removed == 1, "UnregisterExternalCommands should remove owner's command"))
            return false;
        if (!Expect(!CommandPaletteIndex::TryExecuteExternalCommand("PluginA.Sample") && runCount == 1,
                    "unregistered command must never invoke stale callback"))
            return false;

        CommandPaletteIndex::ClearExternalCommands();
        return true;
    }

    bool CheckThousandCommandSearchBudget()
    {
        CommandPaletteIndex index;
        std::vector<CommandPaletteEntry> entries;
        entries.reserve(1000);
        for (int i = 0; i < 1000; ++i)
        {
            entries.push_back({
                "Category" + std::to_string(i % 10) + ".Action_" + std::to_string(i),
                "Action Command Item " + std::to_string(i),
                "Category " + std::to_string(i % 10),
                "keyword_" + std::to_string(i % 25),
                (i % 4 == 0) ? "Ctrl+Alt+K" : "",
                (i % 5 != 0),
                (i % 7 == 0)
            });
        }

        const char* queries[] = { "", "action", "cat 3 99", "ac99", "keyword_12", "Action Command Item 500" };
        std::vector<double> durationsMs;
        durationsMs.reserve(24);
        for (int iter = 0; iter < 4; ++iter)
        {
            for (const char* q : queries)
            {
                const auto t0 = std::chrono::steady_clock::now();
                const auto results = index.Search(q, entries);
                const auto t1 = std::chrono::steady_clock::now();
                durationsMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
                if (!Expect(!results.empty(), "benchmark query should return results"))
                    return false;
            }
        }

        std::sort(durationsMs.begin(), durationsMs.end());
        const double p95Ms = durationsMs[static_cast<std::size_t>(durationsMs.size() * 95 / 100)];
        std::cout << "[CommandPaletteCheck] 1000-command search p95 = " << p95Ms << " ms\n";
        return Expect(p95Ms < 100.0, "1000-command search p95 exceeded safety threshold (100 ms in Debug)");
    }
}

int main()
{
    if (!CheckDeterministicRankingAndBilingualSearch())
        return 1;
    if (!CheckExternalCommandsAndDisableGuard())
        return 1;
    if (!CheckThousandCommandSearchBudget())
        return 1;
    return 0;
}
