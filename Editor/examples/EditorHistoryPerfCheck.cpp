#include "SceneEditHistory.h"
#include "PropertyDiffTransaction.h"
#include "EditorTransactionManager.h"
#include "PrefabOverrideDiff.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "PrefabInstanceComponent.h"
#include "ReflectionRegistry.h"
#include <archive/JsonArchive.h>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
    void Check(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    struct SceneDeleter { void operator()(Engine::Scene* s) const { if (s) s->Release(); } };
    using ScenePtr = std::unique_ptr<Engine::Scene, SceneDeleter>;

    double Percentile95(std::vector<double> values)
    {
        if (values.empty()) return 0.0;
        std::sort(values.begin(), values.end());
        const std::size_t idx = (values.size() * 95 + 99) / 100 - 1;
        return values[std::min(idx, values.size() - 1)];
    }

    void RunPropertyDiffPerfCheck()
    {
        using Clock = std::chrono::steady_clock;
        using Ms = std::chrono::duration<double, std::milli>;

        constexpr std::size_t kEntityCount = 10000;
        constexpr std::size_t kEditCount = 100;

        ScenePtr scene(Engine::Scene::Create());
        Check(scene != nullptr, "Failed to create scene");

        auto& world = scene->GetRegistry();
        Engine::Entity targetEntity{};
        uint64 targetId = 0;

        for (std::size_t i = 0; i < kEntityCount; ++i)
        {
            const auto e = scene->CreateEntity();
            auto& transform = world.get_or_emplace<Engine::TransformComponent>(e.GetEntityHandle());
            transform.position = vec3(static_cast<float>(i), 0.0f, 0.0f);
            if (i == kEntityCount / 2)
            {
                targetEntity = e;
                targetId = world.get<Engine::IDComponent>(e.GetEntityHandle()).id;
            }
        }
        Check(targetEntity && targetId != 0, "Target entity missing");

        const auto transformTypeId = entt::type_hash<Engine::TransformComponent>::value();
        Editor::SceneEditHistory history;
        history.Synchronize(scene.get(), true);

        Editor::EditorTransactionManager txManager;
        Editor::SceneTransactionTarget sceneTarget(history);
        txManager.RegisterDomain(Editor::EEditorTransactionDomain::Scene, &sceneTarget);
        txManager.SetActiveDomain(Editor::EEditorTransactionDomain::Scene);

        // Verify drag merge collapses 3 updates into 1 undo step (before filling the 100-command ring limit).
        {
            const uint32 undoBefore = history.Commands().GetUndoCount();
            Check(history.RecordPropertyDiff(*scene, targetId, transformTypeId, "scale",
                "[1,1,1]", "[2,2,2]", "DragScale", true), "Merge step 1 failed");
            Check(history.RecordPropertyDiff(*scene, targetId, transformTypeId, "scale",
                "[2,2,2]", "[3,3,3]", "DragScale", true), "Merge step 2 failed");
            Check(history.RecordPropertyDiff(*scene, targetId, transformTypeId, "scale",
                "[3,3,3]", "[4,4,4]", "DragScale", true), "Merge step 3 failed");
            history.Flush();
            Check(history.Commands().GetUndoCount() == undoBefore + 1, "Drag merge did not collapse");
            Check(txManager.Undo(), "Undo merged drag failed");
        }

        std::vector<double> recordMs, undoMs, redoMs;
        recordMs.reserve(kEditCount);
        undoMs.reserve(kEditCount);
        redoMs.reserve(kEditCount);

        for (std::size_t i = 0; i < kEditCount; ++i)
        {
            std::string beforeJson;
            Check(Editor::PropertyDiffCommand::CapturePropertyJson(
                *scene, targetEntity.GetEntityHandle(), transformTypeId, "position", beforeJson),
                "CapturePropertyJson before failed");

            world.get<Engine::TransformComponent>(targetEntity.GetEntityHandle()).position.x =
                static_cast<float>(1000 + i);

            std::string afterJson;
            Check(Editor::PropertyDiffCommand::CapturePropertyJson(
                *scene, targetEntity.GetEntityHandle(), transformTypeId, "position", afterJson),
                "CapturePropertyJson after failed");

            const auto t0 = Clock::now();
            Check(history.RecordPropertyDiff(*scene, targetId, transformTypeId, "position",
                std::move(beforeJson), std::move(afterJson), "History.Command.EditProperty", false),
                "RecordPropertyDiff failed");
            recordMs.push_back(Ms(Clock::now() - t0).count());
        }

        for (std::size_t i = 0; i < kEditCount; ++i)
        {
            const auto t0 = Clock::now();
            Check(txManager.Undo(), "PropertyDiff Undo failed");
            undoMs.push_back(Ms(Clock::now() - t0).count());
        }

        for (std::size_t i = 0; i < kEditCount; ++i)
        {
            const auto t0 = Clock::now();
            Check(txManager.Redo(), "PropertyDiff Redo failed");
            redoMs.push_back(Ms(Clock::now() - t0).count());
        }

        const double p95Record = Percentile95(recordMs);
        const double p95Undo = Percentile95(undoMs);
        const double p95Redo = Percentile95(redoMs);
        const std::size_t diffBytes = history.EstimatePropertyDiffMemoryBytes();
        const std::size_t estimatedSnapshotBytes = kEntityCount * (sizeof(Engine::TransformComponent) +
            sizeof(Engine::NameComponent) + sizeof(Engine::IDComponent) + 64) * 2 * kEditCount;
        const double reductionPct = (1.0 - static_cast<double>(diffBytes) / static_cast<double>(estimatedSnapshotBytes)) * 100.0;

        std::cout << "PropertyDiff p95: record=" << p95Record << "ms, undo=" << p95Undo
                  << "ms, redo=" << p95Redo << "ms, diffBytes=" << diffBytes
                  << ", estimatedSnapshotBytes=" << estimatedSnapshotBytes
                  << ", reduction=" << reductionPct << "%\n";

        Check(p95Record < 1.0, "RecordPropertyDiff p95 exceeded 1.0ms");
        Check(p95Undo < 1.0, "PropertyDiff Undo p95 exceeded 1.0ms");
        Check(p95Redo < 1.0, "PropertyDiff Redo p95 exceeded 1.0ms");
        Check(reductionPct >= 80.0, "Memory reduction below 80% target");
    }

    void RunPrefabOverrideDiffCheck()
    {
        ScenePtr scene(Engine::Scene::Create());
        Check(scene != nullptr, "Failed to create prefab test scene");

        auto root = scene->CreateEntity();
        auto& world = scene->GetRegistry();
        auto& transform = world.get_or_emplace<Engine::TransformComponent>(root.GetEntityHandle());
        transform.scale = vec3(1.0f, 1.0f, 1.0f);

        const auto tempPath = std::filesystem::temp_directory_path() / "bam_prefab_override_check.bamprefab.json";
        archive::JsonArchive writer;
        Check(static_cast<bool>(scene->WritePrefabArchive(writer, root)), "WritePrefabArchive failed");
        Check(static_cast<bool>(writer.SaveToFile(tempPath)), "SaveToFile failed");

        auto& prefabComp = world.emplace_or_replace<Engine::PrefabInstanceComponent>(root.GetEntityHandle());
        prefabComp.prefabAssetPath = tempPath.wstring();

        // Override scale on the live instance
        transform.scale = vec3(3.0f, 2.0f, 1.0f);

        Editor::PrefabOverrideDiffCache cache;
        const auto transformTypeId = entt::type_hash<Engine::TransformComponent>::value();
        Check(cache.IsPropertyOverridden(*scene, root.GetEntityHandle(), tempPath.wstring(),
            transformTypeId, "scale", nullptr, 1), "Override not detected");

        Editor::SceneEditHistory history;
        history.Synchronize(scene.get(), true);
        Check(cache.RevertProperty(*scene, root.GetEntityHandle(), tempPath.wstring(),
            transformTypeId, "scale", &history, 1), "RevertProperty failed");

        Check(!cache.IsPropertyOverridden(*scene, root.GetEntityHandle(), tempPath.wstring(),
            transformTypeId, "scale", nullptr, 1), "Override still present after revert");

        std::error_code ec;
        std::filesystem::remove(tempPath, ec);
    }
}

int main()
{
    try
    {
        Check(Engine::ReflectionRegistry::Create() != nullptr, "Failed to initialize ReflectionRegistry");
        RunPropertyDiffPerfCheck();
        RunPrefabOverrideDiffCheck();
        Engine::ReflectionRegistry::Destroy();
        std::cout << "EditorHistoryPerfCheck PASSED\n";
        return 0;
    }
    catch (const std::exception& ex)
    {
        std::cerr << "EditorHistoryPerfCheck FAILED: " << ex.what() << "\n";
        Engine::ReflectionRegistry::Destroy();
        return 1;
    }
}
