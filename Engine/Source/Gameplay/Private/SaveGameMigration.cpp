#include "SaveGameManager.h"
#include "Logger.h"

#include <algorithm>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace Engine
{
    void SaveGameManager::RegisterMigration(uint32 fromVersion, uint32 toVersion, SaveMigrationFn fn)
    {
        if (fromVersion >= toVersion || !fn)
        {
            BAM_LOG(Warn, "Gameplay", "SaveGame",
                "Invalid save migration registration ({} -> {})", fromVersion, toVersion);
            return;
        }

        for (auto& entry : m_Migrations)
        {
            if (entry.fromVersion == fromVersion && entry.toVersion == toVersion)
            {
                entry.migrate = std::move(fn);
                return;
            }
        }

        m_Migrations.push_back({ fromVersion, toVersion, std::move(fn) });
    }

    void SaveGameManager::ClearMigrations()
    {
        m_Migrations.clear();
    }

    bool SaveGameManager::HasMigration(uint32 fromVersion, uint32 toVersion) const
    {
        for (const auto& entry : m_Migrations)
        {
            if (entry.fromVersion == fromVersion && entry.toVersion == toVersion)
            {
                return true;
            }
        }
        return false;
    }

    bool SaveGameManager::MigrateSaveData(SaveGameData& data, uint32 targetVersion) const
    {
        const uint32 startVersion = data.metadata.schemaVersion;
        if (startVersion == targetVersion)
        {
            return true;
        }

        if (startVersion > targetVersion)
        {
            BAM_LOG(Error, "Gameplay", "SaveGame",
                "Cannot downgrade save schema from {} to {}", startVersion, targetVersion);
            return false;
        }

        // BFS로 startVersion -> targetVersion까지의 단계적 마이그레이션 경로를 탐색합니다.
        struct StepEdge
        {
            uint32 toVersion = 0;
            const SaveMigrationEntry* entry = nullptr; // nullptr이면 레거시 0 -> 1 기본 폴백
        };

        std::unordered_map<uint32, std::pair<uint32, const SaveMigrationEntry*>> parentMap;
        std::unordered_set<uint32> visited;
        std::queue<uint32> frontier;

        visited.insert(startVersion);
        frontier.push(startVersion);

        bool foundPath = false;
        while (!frontier.empty() && !foundPath)
        {
            const uint32 current = frontier.front();
            frontier.pop();

            bool hasExplicitFromCurrent = false;
            std::vector<StepEdge> candidates;
            for (const auto& entry : m_Migrations)
            {
                if (entry.fromVersion == current && entry.toVersion <= targetVersion)
                {
                    hasExplicitFromCurrent = true;
                    candidates.push_back({ entry.toVersion, &entry });
                }
            }

            // 낮은 버전부터 우선 탐색해 단계적 마이그레이션(예: 1->2->3)을 자연스럽게 선호합니다.
            std::sort(candidates.begin(), candidates.end(), [](const StepEdge& a, const StepEdge& b) {
                return a.toVersion < b.toVersion;
            });

            // 구버전(0)에 대한 명시적 마이그레이션이 없으면 0 -> 1 기본 폴백을 허용합니다.
            if (current == 0 && !hasExplicitFromCurrent && targetVersion >= 1)
            {
                candidates.push_back({ 1u, nullptr });
            }

            for (const auto& edge : candidates)
            {
                if (visited.contains(edge.toVersion))
                {
                    continue;
                }
                visited.insert(edge.toVersion);
                parentMap[edge.toVersion] = { current, edge.entry };
                if (edge.toVersion == targetVersion)
                {
                    foundPath = true;
                    break;
                }
                frontier.push(edge.toVersion);
            }
        }

        if (!foundPath)
        {
            BAM_LOG(Error, "Gameplay", "SaveGame",
                "No migration path from schema version {} to {}", startVersion, targetVersion);
            return false;
        }

        // 콜백이 등록 목록을 교체하거나 비워도 실행 중인 경로는 유지한다.
        std::vector<SaveMigrationEntry> path;
        try
        {
            for (uint32 v = targetVersion; v != startVersion;)
            {
                const auto& [prev, entry] = parentMap.at(v);
                path.push_back(entry ? *entry : SaveMigrationEntry{ prev, v, {} });
                v = prev;
            }
        }
        catch (...)
        {
            BAM_LOG(Error, "Gameplay", "SaveGame", "Could not copy save migration callbacks");
            return false;
        }
        std::reverse(path.begin(), path.end());

        // 실패 시 원본 상태를 보존하기 위해 복사본 위에서 순차 마이그레이션을 수행합니다.
        SaveGameData working = data;
        for (const auto& step : path)
        {
            if (step.migrate)
            {
                bool ok = false;
                try
                {
                    ok = step.migrate(working);
                }
                catch (...)
                {
                    ok = false;
                }

                if (!ok)
                {
                    BAM_LOG(Error, "Gameplay", "SaveGame",
                        "Save migration failed at step {} -> {}; rolling back safely",
                        step.fromVersion, step.toVersion);
                    return false;
                }
            }

            working.metadata.schemaVersion = step.toVersion;
        }

        data = std::move(working);
        return true;
    }
}
