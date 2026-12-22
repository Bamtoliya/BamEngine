#include "SceneEditHistory.h"
#include "ResourceDocumentHistory.h"
#include "SceneLoadCompletion.h"
#include "ImGui/Private/ResourceEditorTarget.h"
#include "EditorSceneSnapshot.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "NavigationSystem.h"
#endif
#include "Recovery/Private/RecoveryFiles.h"
#include "EditorSceneRetirement.h"
#include "TerrainComponent.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "RenderComponents.h"
#include "PhysicsComponent.h"
#include "UIComponents.h"
#include "UILayout.h"
#include <fstream>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <iomanip>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif
#include "EditorDocumentManager.h"
#include "SceneDocument.h"
#include "AssetPathRelocation.h"
#include "AnimatorComponent.h"
#include "ActionTimelineAsset.h"
#include "ActionTimelineComponent.h"
#include "GraphBindingComponent.h"
#include "PrefabInstanceComponent.h"
#include "SceneManager.h"
#include "EditorDocumentController.h"
#include "SplineComponent.h"
#if BAM_WITH_SPLINE_MODULE
#include "SplineMeshComponent.h"
#endif

namespace
{
    void Check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }

    std::filesystem::path LookupEditorTestPath(const std::filesystem::path& key)
    {
        if (key.filename() == "document-key")
            return key.parent_path() / "document.scene.json";
        if (key.filename() == "cycle-a")
            return key.parent_path() / "cycle-b";
        if (key.filename() == "cycle-b")
            return key.parent_path() / "cycle-a";
        throw std::runtime_error("unexpected resource key lookup");
    }

    void ResourceEditorTargets(const std::filesystem::path& savedPath)
    {
        using Editor::Detail::ResolveEditorTarget;
        const auto directory = savedPath.parent_path();
        Check(ResolveEditorTarget({}, LookupEditorTestPath).empty(), "empty editor target");
        Check(ResolveEditorTarget(savedPath, LookupEditorTestPath) == savedPath, "direct editor target");
        Check(ResolveEditorTarget(directory / "document.scene", LookupEditorTestPath) == savedPath, "implicit json extension");
        Check(ResolveEditorTarget(directory / "document-key", LookupEditorTestPath) == savedPath, "registered editor target");
        Check(ResolveEditorTarget(directory / "cycle-a", LookupEditorTestPath).empty(), "cyclic resource keys");
    }

    void SceneLoadCompletionOrder()
    {
        Editor::Detail::SceneLoadCompletion completion;
        int calls = 0;
        completion.Defer({}, false);
        Check(!completion.IsPending(), "ordinary scene load scheduled a project callback");
        completion.Defer([&](bool opened)
        {
            Check(!opened && !completion.IsPending(), "failure result or dispatch order");
            ++calls;
            completion.Defer([&](bool nextOpened)
            {
                Check(nextOpened, "next scene load lost its result");
                ++calls;
            }, true);
        }, false);
        Check(calls == 0 && completion.IsPending(), "scene callback ran during Draw");
        completion.Dispatch();
        Check(calls == 1 && completion.IsPending(), "reentrant request lost its callback");
        completion.Dispatch();
        completion.Dispatch();
        Check(calls == 2 && !completion.IsPending(), "scene result must be delivered once");
        completion.Defer([&](bool) { ++calls; }, true);
        completion.Reset();
        completion.Dispatch();
        Check(calls == 2 && !completion.IsPending(), "shutdown delivered a stale scene callback");
    }
    struct SceneDeleter { void operator()(Engine::Scene* scene) const { if (scene) scene->Release(); } };
    using ScenePtr = std::unique_ptr<Engine::Scene, SceneDeleter>;
    struct TestCommand final : Editor::EditorCommand
    {
        int& Value;
        int& Alive;
        bool& Fail;
        TestCommand(int& value, int& alive, bool& fail) : EditorCommand("test"), Value(value), Alive(alive), Fail(fail)
        { ++Alive; }
        ~TestCommand() override { --Alive; }
        bool Execute() override { if (Fail) return false; ++Value; return true; }
        bool Undo() override { if (Fail) return false; --Value; return true; }
    };
    void ResourceHistoryPreservesSavePoint()
    {
        Editor::ResourceDocumentHistory<int> history;
        int value = 10;
        bool canApply = true;
        const auto apply = [&](int next) {
            if (!canApply) return false;
            value = next;
            return true;
        };

        history.Reset(value);
        Check(!history.IsDirty() && !history.CanUndo(), "resource load baseline");
        value = 20;
        history.MarkEdited();
        value = 30;
        history.MarkEdited();
        Check(history.IsDirty() && history.CanUndo() && !history.CanRedo(), "resource pending edit");
        Check(history.Record(value, apply), "resource commit gesture");
        Check(history.Undo() && value == 10 && !history.IsDirty(), "resource undo to initial baseline");
        Check(history.Redo() && value == 30 && history.IsDirty(), "resource redo gesture");
        history.MarkSaved();
        canApply = false;
        Check(!history.Undo() && value == 30 && !history.IsDirty(), "resource failed restore preserves save point");
        canApply = true;
        Check(history.Undo() && value == 10 && history.IsDirty(), "resource undo after save");
        Check(history.Redo() && value == 30 && !history.IsDirty(), "resource redo returns to save point");
        Check(history.Undo(), "resource undo before branch");
        value = 40;
        history.MarkEdited();
        Check(history.Record(value, apply) && history.IsDirty() && !history.CanRedo(), "resource branch");
        history.Reset(100);
        Check(!history.IsDirty() && !history.CanUndo() && !history.CanRedo(), "resource switches document");
    }

    void HistoryOwnership()
    {
        int value = 0, alive = 0;
        bool fail = false;
        {
            Editor::CommandHistory history(2);
            Check(history.Execute(std::make_unique<TestCommand>(value, alive, fail)), "execute");
            fail = true;
            Check(!history.Undo() && value == 1 && history.GetUndoCount() == 1, "failed undo cursor");
            fail = false;
            Check(history.Undo() && value == 0 && history.CanRedo(), "undo");
            fail = true;
            Check(!history.Redo() && value == 0 && history.GetRedoCount() == 1, "failed redo cursor");
            Check(!history.Execute(std::make_unique<TestCommand>(value, alive, fail)) && alive == 1, "failed ownership");
            fail = false;
            Check(history.Execute(std::make_unique<TestCommand>(value, alive, fail)) &&
                !history.CanRedo() && alive == 1, "redo truncation");
            history.Execute(std::make_unique<TestCommand>(value, alive, fail));
            history.Execute(std::make_unique<TestCommand>(value, alive, fail));
            Check(alive == 2 && history.GetUndoCount() == 2, "history limit");
            history.Clear();
            Check(alive == 0 && !history.CanUndo(), "clear ownership");
            history.Execute(std::make_unique<TestCommand>(value, alive, fail));
        }
        Check(alive == 0, "destructor ownership");
    }
    void HistoryStateIdentity()
    {
        int value = 0, alive = 0;
        bool fail = false;
        Editor::CommandHistory history(2);

        const auto execute = [&]()
            {
                return history.Execute(std::make_unique<TestCommand>(value, alive, fail));
            };

        const auto initial = history.GetCurrentStateId();
        Check(execute(), "first state");
        const auto saved = history.GetCurrentStateId();

        Check(execute(), "second state");
        const auto latest = history.GetCurrentStateId();

        fail = true;
        Check(!history.Undo() && history.GetCurrentStateId() == latest, "failed undo changed state");
        fail = false;

        Check(history.Undo() && history.GetCurrentStateId() == saved, "undo state");
        Check(history.Redo() && history.GetCurrentStateId() == latest, "redo state");
        Check(history.Undo() && history.Undo(), "return to initial");
        Check(history.GetCurrentStateId() == initial, "initial state lost");

        fail = true;
        Check(!history.Redo() && history.GetCurrentStateId() == initial, "failed redo changed state");
        Check(!execute() && history.GetCurrentStateId() == initial, "failed execute changed state");
        fail = false;

        Check(execute() && history.GetCurrentStateId() != saved, "branch reused saved state");
        const auto branch = history.GetCurrentStateId();

        Check(execute() && execute(), "history limit setup");
        Check(history.GetInitialStateId() == branch, "eviction lost the first reachable state");
        Check(history.Undo() && history.Undo(), "history limit undo");
        Check(history.GetCurrentStateId() == branch && !history.CanUndo(), "history limit changed state");

        history.Clear();
        Check(history.GetCurrentStateId() == branch, "clear changed document state");
        Check(history.GetInitialStateId() == branch, "empty history must start at the current state");

        ++value;
        Check(history.Record(std::make_unique<TestCommand>(value, alive, fail)), "record state");
        const auto recorded = history.GetCurrentStateId();
        Check(recorded != branch && recorded != saved, "record reused state");
        Check(history.Undo() && history.GetCurrentStateId() == branch, "record undo state");
        Check(history.Redo() && history.GetCurrentStateId() == recorded, "record redo state");
    }
    Engine::Entity Add(Engine::Scene& scene, const wchar_t* name)
    {
        auto entity = scene.CreateEntity();
        auto& world = scene.GetRegistry();
        const auto handle = entity.GetEntityHandle();
        world.emplace<Engine::NameComponent>(handle, name);
        world.emplace<Engine::TransformComponent>(handle);
        world.emplace<Engine::WorldTransformComponent>(handle);
        world.emplace<Engine::HierarchyComponent>(handle);
        return entity;
    }
    void SceneHistoryNavigation()
    {
        ScenePtr scene(Engine::Scene::Create());
        Check(bool(scene), "navigation scene");
        int value = 0, alive = 0, before = 0, after = 0;
        bool failFirst = false, failSecond = false;
        Editor::SceneEditHistory history;
        history.ResetDocument(scene.get(), true);
        history.BeforeReplay = [&] { ++before; };
        history.AfterReplay = [&] { ++after; };
        auto& commands = history.Commands();
        Check(commands.Execute(std::make_unique<TestCommand>(value, alive, failFirst)), "navigation first");
        Check(history.MarkSaved(), "navigation baseline");
        Check(commands.Execute(std::make_unique<TestCommand>(value, alive, failSecond)), "navigation second");

        const auto revision = history.Revision();
        Check(history.MoveTo(2) && history.Revision() == revision && before == 0 && after == 0, "current row replayed");
        Check(history.MoveTo(0) && value == 0 && before == 1 && after == 1, "batch undo replay callbacks");
        Check(history.Revision() == revision + 1 && history.HasUnsavedChanges(), "batch undo revision");
        Check(!history.MoveTo(3) && !commands.UndoTo(3) && value == 0, "invalid row replayed available commands");
        Check(history.MoveTo(2) && value == 2 && before == 2 && after == 2, "batch redo replay callbacks");

        failFirst = true;
        Check(!history.MoveTo(0) && value == 1 && commands.GetCursor() == 1, "failed step moved cursor");
        Check(!history.HasUnsavedChanges() && history.Error() == "History.ReplayFailed" &&
            before == 3 && after == 3, "partial replay lost saved state or cleanup");
        failFirst = false;
        Check(history.Undo() && history.Error().empty() && history.Redo(), "single step recovery");
        Check(value == 1 && before == 5 && after == 5, "single step replay callbacks");
    }

    void SceneDocumentState()
    {
        ScenePtr scene(Engine::Scene::Create());
        Check(bool(scene), "document scene");

        auto entity = Add(*scene, L"before");
        auto& world = scene->GetRegistry();
        const auto handle = entity.GetEntityHandle();
        const std::array targets{ handle };

        Editor::SceneEditHistory history;
        history.ResetDocument(scene.get(), true);
        Check(!history.HasUnsavedChanges(), "initial document dirty");

        const auto changeName = [&](const wchar_t* name)
            {
                auto before = Editor::SceneEditSnapshot::Capture(*scene, targets);
                world.get<Engine::NameComponent>(handle).name = name;
                history.Record(before, Editor::SceneEditSnapshot::Capture(*scene, targets), "name", true);
            };

        changeName(L"first");
        Check(history.HasUnsavedChanges() && history.Commands().GetUndoCount() == 0, "pending edit ignored");
        Check(!history.MoveTo(0) && !history.CanNavigate(), "row navigation accepted a pending gesture");

        const auto revision = history.Revision();
        Check(history.MarkSaved() && !history.HasUnsavedChanges(), "save baseline");
        Check(history.Revision() != revision, "save gesture boundary");

        const auto approvedRevision = history.Revision();
        const auto approvedState = history.Commands().GetCurrentStateId();
        Check(history.IsUnchangedSince(approvedRevision, approvedState), "unchanged switch approval rejected");
        changeName(L"second");
        Check(!history.IsUnchangedSince(approvedRevision, approvedState), "pending edit kept switch approval");
        history.Flush();
        Check(!history.IsUnchangedSince(approvedRevision, approvedState), "recorded edit kept switch approval");
        Check(history.HasUnsavedChanges(), "second edit ignored");
        Check(history.Undo() && !history.HasUnsavedChanges(), "undo to saved state");
        Check(!history.IsUnchangedSince(approvedRevision, approvedState), "undo revived stale switch approval");
        Check(world.get<Engine::NameComponent>(handle).name == L"first", "saved value not restored");
        Check(history.Redo() && history.HasUnsavedChanges(), "redo dirty state");
        Check(history.MoveTo(0) && world.get<Engine::NameComponent>(handle).name == L"before", "initial row");
        Check(history.MoveTo(1) && !history.HasUnsavedChanges(), "saved row");
        Check(history.MoveTo(2) && world.get<Engine::NameComponent>(handle).name == L"second", "latest row");

        history.Clear();
        Check(history.HasUnsavedChanges() && !history.CanUndo(), "clear marked document saved");
        Check(history.MarkSaved(), "save after clear");

        changeName(L"third");
        history.Clear();
        Check(history.HasUnsavedChanges(), "discarded pending edit lost dirty state");
        Check(history.MarkSaved() && !history.HasUnsavedChanges(), "save pending result");

        world.get<Engine::NameComponent>(handle).name = L"external";
        history.NotifyUntrackedChange();
        history.Synchronize(scene.get(), false);
        Check(history.HasUnsavedChanges() && !history.MarkSaved(), "play transition lost dirty state");

        ScenePtr restored(Engine::Scene::Create());
        Check(bool(restored), "restored scene");
        history.Synchronize(restored.get(), true);
        Check(history.HasUnsavedChanges(), "scene pointer change marked document saved");

        history.ResetDocument(restored.get(), true);
        Check(!history.HasUnsavedChanges(), "new document baseline");
        history.Record({}, {}, "invalid");
        Check(history.HasUnsavedChanges(), "capture failure lost dirty state");
        Check(!history.IsSavedState(history.Commands().GetInitialStateId()), "untracked change marked saved");

        history.ResetDocument(restored.get(), true);
        bool rejectedSave = false;
        try
        {
            Editor::SceneEditScope edit(history, *restored, "exception");
            rejectedSave = !history.MarkSaved();
            throw std::runtime_error("expected");
        }
        catch (const std::runtime_error&)
        {
        }

        Check(rejectedSave && history.HasUnsavedChanges(), "failed scope lost dirty state");
    }
    void ComponentAndGesture()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto entity = Add(*scene, L"before");
        auto& world = scene->GetRegistry();
        const auto handle = entity.GetEntityHandle();
        const std::array targets{ handle };
        Editor::SceneEditHistory history;
        history.Synchronize(scene.get(), true);
        for (int i = 1; i <= 3; ++i)
        {
            auto before = Editor::SceneEditSnapshot::Capture(*scene, targets);
            world.get<Engine::NameComponent>(handle).name = L"after";
            Check(world.get<Engine::TransformComponent>(handle).SetLocalPosition(glm::vec3(float(i))), "position");
            history.Record(before, Editor::SceneEditSnapshot::Capture(*scene, targets), "properties", true);
        }
        history.Flush();
        Check(history.Commands().GetUndoCount() == 1, "gesture split");
        Check(history.Undo() && world.get<Engine::NameComponent>(handle).name == L"before" &&
            world.get<Engine::TransformComponent>(handle).position == glm::vec3(0), "component undo");
        Check(history.Redo() && world.get<Engine::TransformComponent>(handle).position == glm::vec3(3), "redo");
        auto before = Editor::SceneEditSnapshot::Capture(*scene, targets);
        world.emplace<Engine::CameraComponent>(handle);
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene, targets), "add");
        Check(history.Undo() && !world.all_of<Engine::CameraComponent>(handle), "add undo");
        Check(history.Redo() && world.all_of<Engine::CameraComponent>(handle), "add redo");
        const auto* camera = Engine::ReflectionRegistry::Get().FindComponent(typeid(Engine::CameraComponent));
        world.get<Engine::CameraComponent>(handle).FOV = 73.0f;
        auto beforeToggle = Editor::SceneEditSnapshot::Capture(*scene, targets);
        Check(camera && camera->SetEnabled(world, handle, false), "disable camera");
        history.Record(beforeToggle, Editor::SceneEditSnapshot::Capture(*scene, targets), "toggle");
        Check(history.Undo() && camera->IsEnabled(world, handle) &&
            world.get<Engine::CameraComponent>(handle).FOV == 73.0f, "enable undo");
        Check(history.Redo() && !camera->IsEnabled(world, handle) &&
            world.get<Engine::CameraComponent>(handle).FOV == 73.0f, "enable redo");
        history.Synchronize(scene.get(), false);
        Check(!history.CanUndo() && !history.CanRedo(), "play state");
        history.Synchronize(scene.get(), true);
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene, targets), "edit");
        ScenePtr other(Engine::Scene::Create());
        history.Synchronize(other.get(), true);
        Check(!history.CanUndo(), "scene switch");
    }
    void SplinePointHistory()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto& world = scene->GetRegistry();
        const auto handle = Add(*scene, L"spline").GetEntityHandle();
        const std::array targets{ handle };

        auto& spline = world.emplace<Engine::SplineComponent>(handle);
        spline.Points = {
            Engine::SplinePoint{ glm::vec3(0.0f) },
            Engine::SplinePoint{ glm::vec3(0.0f, 0.0f, 4.0f) }
        };
        world.emplace<Engine::StaticMeshRendererComponent>(handle);
#if BAM_WITH_SPLINE_MODULE
        world.emplace<Engine::SplineMeshComponent>(handle);
#endif

        Editor::SceneEditHistory history;
        history.ResetDocument(scene.get(), true);

        const auto buildMatrices = [&]()
            {
                std::vector<glm::mat4> matrices;
#if BAM_WITH_SPLINE_MODULE
                const auto& path = world.get<Engine::SplineComponent>(handle);
                const auto& settings = world.get<Engine::SplineMeshComponent>(handle);
                Check(settings.BuildMatrices(path, glm::mat4(1.0f), matrices), "spline placement failed");
#endif
                return matrices;
            };

        const auto originalPoints = spline.Points;
        const auto originalMatrices = buildMatrices();
        for (float z : { 5.0f, 6.0f, 7.0f })
        {
            auto before = Editor::SceneEditSnapshot::Capture(*scene, targets);
            spline.Points.back().Position.z = z;
            history.Record(std::move(before), Editor::SceneEditSnapshot::Capture(*scene, targets),
                "History.Command.MoveSplinePoint", true);
        }
        history.Flush();
        Check(history.Commands().GetUndoCount() == 1, "spline drag split into multiple commands");

        const auto movedPoints = spline.Points;
        const auto movedMatrices = buildMatrices();
#if BAM_WITH_SPLINE_MODULE
        Check(movedMatrices.size() > originalMatrices.size(), "spline move did not extend placement");
#endif

        auto beforeRoll = Editor::SceneEditSnapshot::Capture(*scene, targets);
        spline.Points.front().RollDegrees = 90.0f;
        history.Record(std::move(beforeRoll), Editor::SceneEditSnapshot::Capture(*scene, targets),
            "History.Command.RotateSplinePoint");
        const auto rolledPoints = spline.Points;
        const auto rolledMatrices = buildMatrices();
#if BAM_WITH_SPLINE_MODULE
        Check(rolledMatrices != movedMatrices, "spline roll did not change placement");
#endif

        const auto checkState = [&](const auto& points, const auto& matrices, const char* message)
            {
                Check(world.get<Engine::SplineComponent>(handle).Points == points && buildMatrices() == matrices, message);
            };

        Check(history.Undo(), "spline roll undo failed");
        checkState(movedPoints, movedMatrices, "spline roll undo restored the wrong state");
        Check(history.Undo(), "spline move undo failed");
        checkState(originalPoints, originalMatrices, "spline move undo restored the wrong state");
        Check(history.Redo(), "spline move redo failed");
        checkState(movedPoints, movedMatrices, "spline move redo restored the wrong state");
        Check(history.Redo(), "spline roll redo failed");
        checkState(rolledPoints, rolledMatrices, "spline roll redo restored the wrong state");
    }
    void StructureAndIdentity()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto parent = Add(*scene, L"parent");
        auto child = Add(*scene, L"child");
        auto sibling = Add(*scene, L"sibling");
        auto& world = scene->GetRegistry();
        const auto parentId = world.get<Engine::IDComponent>(parent.GetEntityHandle()).id;
        const auto childId = world.get<Engine::IDComponent>(child.GetEntityHandle()).id;
        const auto siblingId = world.get<Engine::IDComponent>(sibling.GetEntityHandle()).id;
        Check(scene->ReparentEntity(child, parent) == Engine::EntityReparentResult::Success, "parent");
        Check(scene->ReparentEntity(sibling, parent) == Engine::EntityReparentResult::Success, "sibling");
        Editor::SceneEditHistory history;
        history.Synchronize(scene.get(), true);
        auto before = Editor::SceneEditSnapshot::Capture(*scene);
        Check(scene->ReparentEntity(child) == Engine::EntityReparentResult::Success, "detach");
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene), "parent");
        Check(history.Undo(), "parent undo");
        auto p = scene->FindEntityById(parentId).GetEntityHandle();
        auto c = scene->FindEntityById(childId).GetEntityHandle();
        auto s = scene->FindEntityById(siblingId).GetEntityHandle();
        Check(world.get<Engine::HierarchyComponent>(p).children == std::vector{ c, s }, "sibling order");
        Check(history.Redo() && world.get<Engine::HierarchyComponent>(c).parent == entt::null, "detach redo");
        before = Editor::SceneEditSnapshot::Capture(*scene);
        const auto oldHandle = s;
        Check(scene->DestroyEntity(scene->FindEntityById(siblingId)), "delete");
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene), "delete");
        Check(history.Undo(), "delete undo");
        s = scene->FindEntityById(siblingId).GetEntityHandle();
        Check(s != oldHandle && world.get<Engine::HierarchyComponent>(p).children == std::vector{ s }, "ID remap");
        Check(history.Redo() && !scene->FindEntityById(siblingId), "delete redo");
        Check(history.Undo() && history.Undo(), "undo after recreation");
        p = scene->FindEntityById(parentId).GetEntityHandle();
        c = scene->FindEntityById(childId).GetEntityHandle();
        s = scene->FindEntityById(siblingId).GetEntityHandle();
        Check(world.get<Engine::HierarchyComponent>(p).children == std::vector{ c, s }, "restored order");
        before = Editor::SceneEditSnapshot::Capture(*scene);
        auto created = Add(*scene, L"created");
        const auto createdId = world.get<Engine::IDComponent>(created.GetEntityHandle()).id;
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene), "create");
        Check(!history.CanRedo() && history.Undo() && !scene->FindEntityById(createdId), "create undo");
        Check(history.Redo() && scene->FindEntityById(createdId), "create redo");
        before = Editor::SceneEditSnapshot::Capture(*scene);
        Check(scene->DestroyEntity(scene->FindEntityById(parentId)), "subtree delete");
        Check(!scene->FindEntityById(childId) && !scene->FindEntityById(siblingId), "descendants");
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene), "delete subtree");
        Check(history.Undo() && scene->FindEntityById(parentId) && scene->FindEntityById(childId), "subtree undo");
        const auto previousName = scene->GetName();
        {
            Editor::SceneEditScope edit(history, *scene, "rename");
            scene->SetName(L"renamed");
        }
        Check(history.Undo() && scene->GetName() == previousName, "scene rename undo");
        Check(history.Redo() && scene->GetName() == L"renamed", "scene rename redo");
    }
    void FailureAndLifetime()
    {
        struct Unknown { int Value = 7; };
        ScenePtr scene(Engine::Scene::Create());
        auto entity = Add(*scene, L"target");
        auto& world = scene->GetRegistry();
        const auto handle = entity.GetEntityHandle();
        const std::array targets{ handle };
        auto snapshot = Editor::SceneEditSnapshot::Capture(*scene, targets);
        world.emplace<Unknown>(handle);
        Check(!Editor::SceneEditSnapshot::Capture(*scene), "unknown component dropped");
        Check(snapshot.Restore() && world.get<Unknown>(handle).Value == 7, "unknown component overwritten");
        world.remove<Unknown>(handle);
        Editor::SceneEditHistory history;
        history.Synchronize(scene.get(), true);
        const auto before = Editor::SceneEditSnapshot::Capture(*scene, targets);
        world.get<Engine::NameComponent>(handle).name = L"new";
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene, targets), "edit");
        Check(scene->DestroyEntity(entity), "external delete");
        auto replacement = Add(*scene, L"replacement");
        Check(!history.Undo() && history.Commands().GetUndoCount() == 1 &&
            world.get<Engine::NameComponent>(replacement.GetEntityHandle()).name == L"replacement", "stale target");
        history.Clear();
        const auto wholeBefore = Editor::SceneEditSnapshot::Capture(*scene);
        world.get<Engine::NameComponent>(replacement.GetEntityHandle()).name = L"edited";
        history.Record(wholeBefore, Editor::SceneEditSnapshot::Capture(*scene), "whole");
        const auto outsideId = world.get<Engine::IDComponent>(Add(*scene, L"outside").GetEntityHandle()).id;
        Check(!history.Undo() && scene->FindEntityById(outsideId) && history.Commands().GetUndoCount() == 1,
            "unrecorded entity was deleted by whole restore");
        history.Clear();
        auto retained = Editor::SceneEditSnapshot::Capture(*scene);
        auto* raw = scene.release();
        Check(raw->Release() > 0 && retained.Restore(), "scene lifetime");
    }
    void ReferencesAndUI()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto owner = Add(*scene, L"joint");
        auto target = Add(*scene, L"connected");
        auto& world = scene->GetRegistry();
        const auto ownerHandle = owner.GetEntityHandle();
        const auto targetId = world.get<Engine::IDComponent>(target.GetEntityHandle()).id;
        world.emplace<Engine::JointComponent>(ownerHandle).ConnectedEntity = target.GetEntityHandle();
        world.emplace<Engine::Joint2DComponent>(ownerHandle).ConnectedEntity = target.GetEntityHandle();
        Editor::SceneEditHistory history;
        history.Synchronize(scene.get(), true);
        auto before = Editor::SceneEditSnapshot::Capture(*scene);
        Check(bool(before) && scene->DestroyEntity(target), "joint delete");
        Check(world.get<Engine::JointComponent>(ownerHandle).ConnectedEntity == entt::null, "dangling joint");
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene), "delete");
        Check(history.Undo(), "joint undo");
        const auto recreated = scene->FindEntityById(targetId).GetEntityHandle();
        Check(world.get<Engine::JointComponent>(ownerHandle).ConnectedEntity == recreated &&
            world.get<Engine::Joint2DComponent>(ownerHandle).ConnectedEntity == recreated, "joint ID remap");
        auto canvas = scene->CreateEntity();
        const auto canvasHandle = canvas.GetEntityHandle();
        world.emplace<Engine::CanvasComponent>(canvasHandle);
        world.emplace<Engine::HierarchyComponent>(canvasHandle);
        auto image = scene->CreateEntity();
        const auto imageHandle = image.GetEntityHandle();
        world.emplace<Engine::RectTransformComponent>(imageHandle);
        world.emplace<Engine::UIImageComponent>(imageHandle);
        world.emplace<Engine::HierarchyComponent>(imageHandle).parent = canvasHandle;
        world.get<Engine::HierarchyComponent>(canvasHandle).children.push_back(imageHandle);
        const std::array uiTargets{ canvasHandle, imageHandle };
        before = Editor::SceneEditSnapshot::Capture(*scene, uiTargets);
        world.get<Engine::RectTransformComponent>(imageHandle).anchoredPosition = glm::vec2(55, 80);
        world.get<Engine::CanvasComponent>(canvasHandle).referenceResolution = glm::vec2(800, 600);
        const auto after = Editor::SceneEditSnapshot::Capture(*scene, uiTargets);
        history.Record(before, after, "UI");
        Check(history.Undo() &&
            world.get<Engine::RectTransformComponent>(imageHandle).anchoredPosition == glm::vec2(0), "UI undo");
        Check(history.Redo() &&
            world.get<Engine::CanvasComponent>(canvasHandle).referenceResolution == glm::vec2(800, 600), "UI redo");
        std::vector<Engine::UIElementLayout> layouts;
        Check(Engine::UILayout::Build(world, canvasHandle, layouts), "UI layout after redo");
        const std::array orderTargets{ imageHandle };
        before = Editor::SceneEditSnapshot::Capture(*scene, orderTargets);
        world.emplace<Engine::UIRenderOrderComponent>(imageHandle).zIndex = 42;
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene, orderTargets), "order");
        Check(history.Undo() && !world.all_of<Engine::UIRenderOrderComponent>(imageHandle) &&
            Engine::UILayout::GetZIndex(world, imageHandle) == 0, "order addition undo");
        Check(history.Redo() && Engine::UILayout::GetZIndex(world, imageHandle) == 42, "order addition redo");
        before = Editor::SceneEditSnapshot::Capture(*scene, orderTargets);
        world.get<Engine::UIRenderOrderComponent>(imageHandle).zIndex = -15;
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene, orderTargets), "order");
        Check(history.Undo() && Engine::UILayout::GetZIndex(world, imageHandle) == 42, "order value undo");
        Check(history.Redo() && Engine::UILayout::GetZIndex(world, imageHandle) == -15, "order value redo");
        auto bare = scene->CreateEntity();
        const auto bareHandle = bare.GetEntityHandle();
        const std::array bareTargets{ bareHandle };
        before = Editor::SceneEditSnapshot::Capture(*scene, bareTargets);
        const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(typeid(Engine::CameraComponent));
        Check(entry && entry->TryAdd(world, bareHandle), "camera dependencies");
        history.Record(before, Editor::SceneEditSnapshot::Capture(*scene, bareTargets), "add");
        Check(history.Undo() && !world.any_of<Engine::CameraComponent, Engine::TransformComponent,
            Engine::WorldTransformComponent, Engine::FlagComponent>(bareHandle), "added dependencies survived undo");
        history.Clear();
        Engine::uint64 buttonId = 0;
        {
            Editor::SceneEditScope buttonEdit(history, *scene, "button");
            auto button = scene->CreateEntity();
            const auto buttonHandle = button.GetEntityHandle();
            buttonId = world.get<Engine::IDComponent>(buttonHandle).id;
            {
                Editor::SceneEditScope imageEdit(history, *scene, "image");
                world.emplace<Engine::RectTransformComponent>(buttonHandle);
                world.emplace<Engine::UIImageComponent>(buttonHandle);
                world.emplace<Engine::HierarchyComponent>(buttonHandle).parent = canvasHandle;
                world.get<Engine::HierarchyComponent>(canvasHandle).children.push_back(buttonHandle);
            }
            world.emplace<Engine::UIButtonComponent>(buttonHandle);
        }
        Check(history.Commands().GetUndoCount() == 1, "nested factory split history");
        Check(history.Undo() && !scene->FindEntityById(buttonId), "button undo");
        Check(history.Redo() && world.all_of<Engine::UIButtonComponent>(
            scene->FindEntityById(buttonId).GetEntityHandle()), "button redo");
    }
    void GroupReparentHistory()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto first = Add(*scene, L"first");
        auto second = Add(*scene, L"second");
        auto descendant = Add(*scene, L"descendant");
        auto parent = Add(*scene, L"destination");
        const auto a = first.GetEntityHandle(), b = second.GetEntityHandle(), c = descendant.GetEntityHandle();
        const auto p = parent.GetEntityHandle();
        auto& world = scene->GetRegistry();
        const auto parentOf = [&](entt::entity entity) { return world.get<Engine::HierarchyComponent>(entity).parent; };
        Check(scene->ReparentEntity(descendant, first) == Engine::EntityReparentResult::Success, "group hierarchy setup");

        Editor::SceneEditHistory history;
        history.Synchronize(scene.get(), true);
        auto before = Editor::SceneEditSnapshot::Capture(*scene);
        Check(static_cast<bool>(before), "group reparent capture");
        Engine::Entity group[] = { first, descendant, second };
        Check(scene->ReparentEntities(group, parent) == Engine::EntityReparentResult::Success, "group reparent");
        history.Record(std::move(before), Editor::SceneEditSnapshot::Capture(*scene), "History.Command.Reparent");
        Check(history.Commands().GetUndoCount() == 1 && history.Undo(), "group reparent undo");
        Check(parentOf(a) == entt::null && parentOf(b) == entt::null && parentOf(c) == a, "group roots restored");
        Check(!history.CanUndo() && history.Redo(), "group reparent redo");
        Check(parentOf(a) == p && parentOf(b) == p && parentOf(c) == a &&
            world.get<Engine::HierarchyComponent>(p).children == std::vector{ a, b }, "group order restored");

        before = Editor::SceneEditSnapshot::Capture(*scene);
        const entt::entity selected[] = { b };
        Check(scene->ReorderSiblings(selected, a, false) == Engine::SiblingReorderResult::Success, "sibling reorder");
        history.Record(std::move(before), Editor::SceneEditSnapshot::Capture(*scene), "History.Command.ReorderEntities");
        const auto orderIs = [&](const std::vector<entt::entity>& order)
        {
            return world.get<Engine::HierarchyComponent>(p).children == order && parentOf(c) == a;
        };
        Check(orderIs({ b, a }) && history.Commands().GetUndoCount() == 2, "one sibling reorder command");
        Check(history.Undo() && orderIs({ a, b }), "sibling order undo");
        Check(history.Redo() && orderIs({ b, a }), "sibling order redo");
    }

    void DuplicateHierarchyRejection()
    {
        ScenePtr scene(Engine::Scene::Create());
        auto parent = Add(*scene, L"parent");
        auto child = Add(*scene, L"child");
        auto other = Add(*scene, L"other");
        auto& world = scene->GetRegistry();
        const auto p = parent.GetEntityHandle(), c = child.GetEntityHandle(), o = other.GetEntityHandle();

        Check(scene->ReparentEntity(child, parent) == Engine::EntityReparentResult::Success, "parent setup");

        const std::array targets{ o };
        const auto snapshot = Editor::SceneEditSnapshot::Capture(*scene, targets);
        Check(bool(snapshot), "snapshot setup");

        world.get<Engine::NameComponent>(o).name = L"edited";
        world.get<Engine::HierarchyComponent>(p).children.push_back(c);

        Check(!Editor::SceneEditSnapshot::Capture(*scene), "duplicate child accepted during capture");
        Check(!snapshot.Restore() && world.get<Engine::NameComponent>(o).name == L"edited" &&
            world.get<Engine::HierarchyComponent>(p).children == std::vector{ c, c },
            "rejected restore changed the scene");

        world.get<Engine::HierarchyComponent>(p).children.pop_back();
        Check(snapshot.Restore() && world.get<Engine::NameComponent>(o).name == L"other",
            "valid hierarchy restore failed");
    }

    struct TestDocument final : Editor::IEditorDocument
    {
        int& Alive;
        std::filesystem::path Path;
        bool Dirty = false;
        bool Writable = false;

        explicit TestDocument(int& alive) : Alive(alive) { ++Alive; }
        ~TestDocument() override { --Alive; }

        const std::filesystem::path& GetPath() const override { return Path; }
        bool HasUnsavedChanges() const override { return Dirty; }
        bool CanSave() const override { return Writable; }

        Engine::EResult SaveTo(const std::filesystem::path&) override
        {
            return Engine::EResult::NotImplemented;
        }

        Engine::EResult DiscardChanges() override
        {
            return Engine::EResult::NotImplemented;
        }
        Editor::EditorDocumentSaveInfo GetSaveInfo() const override { return {}; }
    };

    void DocumentOwnership()
    {
        using namespace Editor;

        int alive = 0;
        {
            EditorDocumentManager documents;
            Check(documents.Add(nullptr) == InvalidEditorDocumentId, "null document accepted");

            const auto first = documents.Add(std::make_unique<TestDocument>(alive));
            auto modified = std::make_unique<TestDocument>(alive);
            modified->Dirty = true;
            const auto second = documents.Add(std::move(modified));

            Check(first != InvalidEditorDocumentId && second != first && alive == 2, "document registration");
            Check(documents.GetActiveId() == first, "initial active document");
            Check(documents.GetDocumentIds() == std::vector<EditorDocumentId>{ first, second }, "document order");
            Check(documents.GetModifiedDocumentIds() == std::vector<EditorDocumentId>{ second },
                "modified document collection");

            Check(documents.SetActive(second), "activate document");
            Check(!documents.SetActive(second + 1) && documents.GetActiveId() == second,
                "invalid activation changed active document");

            Check(documents.Remove(second) && alive == 1, "removed document not destroyed");
            Check(!documents.Find(second) && documents.GetActiveId() == InvalidEditorDocumentId,
                "removed document still accessible");
            Check(!documents.Remove(second) && alive == 1, "repeated removal changed ownership");

            documents.Clear();
            Check(alive == 0 && !documents.Find(first), "clear retained documents");

            const auto third = documents.Add(std::make_unique<TestDocument>(alive));
            Check(third > second && !documents.Find(first) && !documents.Find(second), "stale document ID reused");
        }

        Check(alive == 0, "manager destruction retained documents");
    }
    void SceneSnapshotRoundTrip(Engine::SceneManager& scenes)
    {
        using Engine::EResult;
        Editor::EditorSceneSnapshot snapshot;
        Check(snapshot.Restore(scenes) == EResult::Fail, "empty snapshot accepted");
        ScenePtr source(Engine::Scene::Create());
        Check(bool(source), "snapshot source");
        source->SetName(L"before reload");
        const auto handle = Add(*source, L"terrain").GetEntityHandle();
        auto& terrain = source->GetRegistry().emplace<Engine::TerrainComponent>(handle);
        terrain.Resolution = 1;
        terrain.HeightData.assign(4, 0.75f);
        terrain.SplatData.assign(16, 7);
        terrain.IsDataDirty = true;
#if BAM_WITH_NAVIGATION_MODULE
        // 저장하지 않은 NavGrid·NavMesh도 복원되어야 한다.
        const auto makeNavMesh = [](int triangles)
        {
            Engine::NavMeshBuildInput input;
            for (int i = 0; i < triangles; ++i)
                input.AddTriangle(glm::vec3(2.f * i, 0.f, 0.f), glm::vec3(2.f * i, 0.f, 1.f), glm::vec3(2.f * i + 1.f, 0.f, 0.f));
            auto mesh = std::make_shared<Engine::NavMesh>();
            Check(mesh->Build(input), "snapshot navmesh build");
            return mesh;
        };
        Engine::NavigationSystem::SetSceneNavGrid(source.get(), std::make_shared<Engine::NavGrid>(4, 4, 1.f));
        Engine::NavigationSystem::SetSceneNavMesh(source.get(), makeNavMesh(1));
#endif
        Check(snapshot.Capture(*source) == EResult::Success, "capture editor snapshot");
#if BAM_WITH_NAVIGATION_MODULE
        // 플레이 중 완료된 편집 베이크가 캡처 사본을 대체한다.
        snapshot.SetNavMesh(*makeNavMesh(2));
#endif
        source.reset();

        ScenePtr invalid(Engine::Scene::Create());
        Check(bool(invalid), "invalid snapshot source");
        (void)invalid->GetRegistry().create(); // No Scene entity wrapper or persistent ID.
        Check(snapshot.Capture(*invalid) == EResult::Fail, "invalid capture replaced pending snapshot");
        Check(snapshot.Restore(scenes) == EResult::Success, "restore previous snapshot after failed capture");
        auto* restored = scenes.GetCurrentScene();
        Check(restored && restored->GetName() == L"before reload", "snapshot scene name");
        auto terrains = restored->GetRegistry().view<Engine::TerrainComponent>();
        Check(!terrains.empty(), "snapshot terrain missing");
        const auto& edited = restored->GetRegistry().get<Engine::TerrainComponent>(*terrains.begin());
        Check(edited.IsDataDirty && edited.HeightData.size() == 4 && edited.HeightData.front() == 0.75f,
            "unsaved terrain data lost");
        Check(edited.SplatData.size() == 16 && edited.SplatData.front() == 7, "unsaved splat data lost");
#if BAM_WITH_NAVIGATION_MODULE
        const auto restoredGrid = Engine::NavigationSystem::GetSceneNavGrid(restored);
        const auto restoredMesh = Engine::NavigationSystem::GetSceneNavMesh(restored);
        Check(restoredGrid && restoredGrid->GetWidth() == 4, "unsaved navgrid lost");
        Check(restoredMesh && restoredMesh->GetPolygonCount() == 2, "late navmesh bake lost");
#endif
        Check(snapshot.Restore(scenes) == EResult::Fail && scenes.GetCurrentScene() == restored, "snapshot replay");
    }

    void SceneRetirementOrder(Engine::SceneManager& scenes)
    {
        using Engine::EResult;
        Editor::EditorSceneRetirement retirement;
        Check(scenes.NewScene() == EResult::Success, "retirement main scene");
        auto* mainScene = scenes.GetCurrentScene();
        const auto initialRefs = mainScene->GetRefCount();
        ScenePtr additive(Engine::Scene::Create());
        Check(additive && scenes.RegisterAdditiveScene("retirement", additive.get()) == EResult::Success,
            "retirement additive scene");
        Check(retirement.Begin(scenes) && mainScene->GetRefCount() == initialRefs + 1, "track registered scenes");

        // 부분 실패를 재현한다. 추가 씬만 분리되고 메인 씬은 아직 등록되어 있다.
        Check(scenes.UnloadAllAdditiveScenes() == EResult::Success, "detach additive scene");
        retirement.KeepDetachedOnly(scenes);
        Check(mainScene->GetRefCount() == initialRefs, "registered scene blocks retry");
        Check(!retirement.TryRelease() && !retirement.Begin(scenes), "external additive reference ignored");
        additive.reset();
        Check(retirement.Begin(scenes), "retry after additive reference released");

        mainScene->AddRef();
        ScenePtr retained(mainScene);
        Check(scenes.CloseScene() == EResult::Success && scenes.GetAllScenes().empty(), "detach main scene");
        Check(!retirement.TryRelease(), "external main reference ignored after scene list cleared");
        Check(scenes.NewScene() == EResult::Success, "shutdown scene");
        retirement.TrackRegistered(scenes);
        Check(scenes.CloseScene() == EResult::Success && !retirement.TryRelease(), "shutdown lost previous reference");
        retained.reset();
        Check(retirement.TryRelease() && retirement.TryRelease(), "retry after main reference released");
    }

    void SceneDocumentOwnership(Engine::SceneManager& scenes)
    {
        using namespace Editor;
        Check(scenes.NewScene() == Engine::EResult::Success, "document ownership scene");
        int alive = 0;
        SceneEditHistory history;
        EditorDocumentManager documents;
        const auto other = documents.Add(std::make_unique<TestDocument>(alive));
        documents.AdoptCurrentScene(scenes, history, {});
        const auto first = documents.GetSceneDocumentId();
        Check(first != InvalidEditorDocumentId && documents.GetActiveId() == first, "scene not active");
        Check(documents.GetSceneDocument() && documents.GetSceneDocument()->CanSave(), "scene not editable");
        history.NotifyUntrackedChange();
        Check(documents.GetSceneDocument()->HasUnsavedChanges(), "scene edit not tracked");

        Check(scenes.NewScene() == Engine::EResult::Success, "replace scene");
        documents.AdoptCurrentScene(scenes, history, "next.bamscene.json");
        const auto next = documents.GetSceneDocumentId();
        Check(next != first && !documents.Find(first) && documents.GetActiveId() == next, "old scene retained");
        const auto* current = documents.GetSceneDocument();
        Check(current && current->GetScene() == scenes.GetCurrentScene() && !current->HasUnsavedChanges() &&
            current->GetPath().filename() == "next.bamscene.json", "replacement scene state");

        history.NotifyUntrackedChange();
        Check(documents.GetModifiedDocumentIds() == std::vector<EditorDocumentId>{ next } &&
            history.MarkSaved() && !current->HasUnsavedChanges(), "recovered document save baseline");

        Check(documents.SetActive(other) && scenes.CloseScene() == Engine::EResult::Success, "close scene");
        documents.AdoptCurrentScene(scenes, history, {});
        Check(documents.GetSceneDocumentId() == InvalidEditorDocumentId && !documents.Find(next) &&
            documents.GetActiveId() == other && alive == 1, "close removed unrelated document");

        Check(scenes.NewScene() == Engine::EResult::Success, "reopen scene");
        documents.AdoptCurrentScene(scenes, history, {});
        Check(documents.Remove(documents.GetSceneDocumentId()) &&
            documents.GetSceneDocumentId() == InvalidEditorDocumentId, "removed scene id retained");
        documents.AdoptCurrentScene(scenes, history, {});
        documents.Clear();
        Check(documents.GetSceneDocumentId() == InvalidEditorDocumentId && !documents.GetSceneDocument() &&
            documents.GetActiveId() == InvalidEditorDocumentId && alive == 0, "clear retained scene state");
    }

    void RecoverySessionSwitch(const std::filesystem::path& directory)
    {
        namespace fs = std::filesystem;
        namespace files = Editor::RecoveryFiles;
        const auto first = directory / "project-a" / "Temp" / "Session.lock";
        const auto second = directory / "project-b" / "Temp" / "Session.lock";
        const auto start = [](const fs::path& path)
        {
            fs::create_directories(path.parent_path());
            std::ofstream session(path);
            Check(bool(session << "Running"), "create session lock");
        };

        start(first);
        Check(files::ShouldCheck(first), "interrupted session not detected");
        Check(!files::EndSession(first, true) && !fs::exists(first) && files::ShouldCheck(first),
            "project switch lost pending recovery");
        start(second);
        Check(!files::EndSession(second, false) && !files::ShouldCheck(second) && files::ShouldCheck(first),
            "second project changed first project recovery");
        start(first);
        Check(!files::EndSession(first, true) && files::ShouldCheck(first), "repeated deferral lost recovery");
        start(first);
        Check(!files::EndSession(first, false) && !files::ShouldCheck(first), "resolved recovery offered again");
    }

    void RecoverySnapshotFiles(const std::filesystem::path& directory)
    {
        const auto metadata = directory / "RecoveryMetadata.json";
        Editor::RecoverySnapshotInfo info;
        info.SnapshotFilePath = directory / "AutoSave_Test.bamscene.json";
        info.SceneName = "Test";
        archive::JsonArchive writer;
        Check(bool(writer.Write("Revision", 1)), "recovery fixture");
        Check(Editor::RecoveryFiles::Save(writer, info, metadata), "save recovery files");

        // A directory cannot be replaced by a regular file.
        const auto snapshot = info.SnapshotFilePath;
        info.SnapshotFilePath = directory;
        Check(!Editor::RecoveryFiles::Save(writer, info, metadata), "snapshot failure reported success");
        archive::JsonArchive reader;
        std::string savedPath;
        Check(reader.LoadFromFile(metadata) && reader.Read("SnapshotFilePath", savedPath) &&
            savedPath == snapshot.generic_string(), "failed snapshot replaced recovery metadata");

        info.SnapshotFilePath = snapshot;
        Check(!Editor::RecoveryFiles::Save(writer, info, directory), "metadata failure reported success");
        std::filesystem::remove(metadata);
        std::filesystem::remove(snapshot);
    }

    void SceneDocumentPersistence()
    {
        using Engine::EResult;

        struct ManagerScope
        {
            ManagerScope()
            {
                Check(!Engine::SceneManager::IsCreated(), "scene manager already exists");
                Check(Engine::SceneManager::Create() != nullptr, "scene manager creation");
            }

            ~ManagerScope()
            {
                Engine::SceneManager::Destroy();
            }
        } managerScope;

        auto& scenes = Engine::SceneManager::Get();
        SceneSnapshotRoundTrip(scenes);
        SceneRetirementOrder(scenes);
        SceneDocumentOwnership(scenes);
        Check(scenes.NewScene() == EResult::Success, "document scene creation");

        Editor::SceneEditHistory history;
        history.ResetDocument(scenes.GetCurrentScene(), true);

        Editor::SceneDocument document(scenes, history);
        Check(!document.CanSave(), "document unexpectedly writable");
        document.SetReadOnly(false);

        const auto directory = std::filesystem::current_path() / "scene-document-check";
        std::filesystem::create_directories(directory);
        RecoverySessionSwitch(directory);
        RecoverySnapshotFiles(directory);
        const auto path = directory / "document.scene.json";

        {
            Editor::SceneEditScope edit(history, *document.GetScene(), "saved name");
            document.GetScene()->SetName(L"saved");
        }

        Check(document.SaveTo(path) == EResult::Success, "document save");
        const auto savedPath = document.GetPath();
        Check(savedPath.is_absolute() && !document.HasUnsavedChanges(), "saved document state");
        ResourceEditorTargets(savedPath);

        const auto renamed = directory / "renamed.scene.json";
        auto* liveScene = document.GetScene();
        Editor::AssetPathRelocation relocation({ { savedPath, renamed } }, {});
        Check(document.PrepareAssetPathRelocation(relocation), "clean document relocation rejected");
        Check(document.GetPath() == savedPath && history.CanUndo(), "preparation changed document or history");
        relocation.Apply();
        Check(Engine::PlatformPath::IsSamePath(document.GetPath(), renamed) && document.GetScene() == liveScene &&
            history.CanUndo() && !document.HasUnsavedChanges(), "relocation replaced scene or discarded history");
        Editor::AssetPathRelocation reverse({ { renamed, savedPath } }, {});
        Check(document.PrepareAssetPathRelocation(reverse), "reverse document relocation rejected");
        reverse.Apply();

        {
            Editor::SceneEditScope edit(history, *document.GetScene(), "draft name");
            document.GetScene()->SetName(L"draft");
        }

        Check(document.HasUnsavedChanges(), "document edit not tracked");
        Editor::AssetPathRelocation dirtyMove({ { savedPath, renamed } }, {});
        Check(!document.PrepareAssetPathRelocation(dirtyMove), "dirty document relocation accepted");
        Check(history.Undo() && !document.HasUnsavedChanges(), "undo did not return to saved state");
        Check(history.Redo() && document.HasUnsavedChanges(), "redo did not restore dirty state");

        Check(document.SaveTo(directory) != EResult::Success, "directory accepted as save file");
        Check(document.GetPath() == savedPath && document.HasUnsavedChanges(), "failed save changed document state");
        Check(document.GetScene()->GetName() == L"draft", "failed save changed draft");

        Check(document.DiscardChanges() == EResult::Success, "document discard");
        Check(document.GetScene() == scenes.GetCurrentScene(), "document and manager scene mismatch");
        Check(document.GetScene()->GetName() == L"saved" && !document.HasUnsavedChanges(),
            "discard did not restore saved content");

        {
            Editor::SceneEditScope edit(history, *document.GetScene(), "retained draft");
            document.GetScene()->SetName(L"retained");
        }

        auto* retainedScene = document.GetScene();
        const auto retainedRevision = history.Revision();

        {
            std::ofstream damaged(savedPath, std::ios::binary | std::ios::trunc);
            damaged << "{";
            damaged.close();
            Check(bool(damaged), "test file corruption failed");
        }

        Check(document.DiscardChanges() != EResult::Success, "corrupt document restored");
        Check(document.GetScene() == retainedScene && scenes.GetCurrentScene() == retainedScene,
            "failed discard replaced scene");
        Check(document.GetScene()->GetName() == L"retained" && document.HasUnsavedChanges(),
            "failed discard lost draft");
        Check(history.Revision() == retainedRevision, "failed discard changed history");

        document.SetReadOnly(true);
        Check(document.SaveTo(path) == EResult::AccessDenied, "read-only document saved");
        Check(document.DiscardChanges() == EResult::AccessDenied, "read-only document discarded");
        document.SetReadOnly(false);

        {
            Editor::SceneEditScope edit(history, *document.GetScene(), "active edit");
            Check(document.SaveTo(path) == EResult::AccessDenied, "save accepted during active edit");
        }

        Check(scenes.NewScene() == EResult::Success, "external scene replacement");
        auto* replacement = scenes.GetCurrentScene();
        const auto revisionBeforeStaleRequest = history.Revision();
        Check(!document.CanSave(), "stale scene document writable");
        Check(document.SaveTo(path) == EResult::AccessDenied, "stale scene document saved");
        Check(document.DiscardChanges() == EResult::AccessDenied, "stale scene document discarded");
        Check(scenes.GetCurrentScene() == replacement && document.GetScene() == retainedScene &&
            document.GetPath() == savedPath && document.HasUnsavedChanges() &&
            history.Revision() == revisionBeforeStaleRequest, "stale request changed scene or document state");

        const auto dirtyBeforeRebind = document.HasUnsavedChanges();
        const auto pathBeforeRebind = document.GetPath();

        Check(document.RebindRestoredScene() == EResult::Success, "restored scene rebind");
        Check(document.GetScene() == scenes.GetCurrentScene() && document.CanSave(), "rebound document unavailable");
        Check(document.GetPath() == pathBeforeRebind &&
            document.HasUnsavedChanges() == dirtyBeforeRebind, "rebind changed document save state");

        history.ResetDocument(document.GetScene(), true);
        auto animated = Add(*document.GetScene(), L"animated");
        auto& animator = document.GetScene()->GetRegistry().emplace<Engine::AnimatorComponent>(animated.GetEntityHandle());
        const auto animatedHandle = animated.GetEntityHandle();
        const auto controller = directory / "before.bamanimator";
        const auto renamedController = directory / "after.bamanimator";
        const auto timelinePath = directory / L"이전.bamtimeline.json";
        const auto movedTimelinePath = directory / L"이동.bamtimeline.json";
        auto& timelineComponent = document.GetScene()->GetRegistry().emplace<Engine::ActionTimelineComponent>(animatedHandle);
        timelineComponent.timelinePath = Engine::Unicode::WideToUtf8(timelinePath.wstring());
        timelineComponent.loadedTimelinePath = timelineComponent.timelinePath;
        timelineComponent.currentTime = 0.5f;
        const auto prefabPath = directory / L"이전.bamprefab.json";
        const auto movedPrefabPath = directory / L"이동.bamprefab.json";
        const auto graphPath = directory / L"이전.bamgraph.json";
        const auto movedGraphPath = directory / L"이동.bamgraph.json";
        auto& world = document.GetScene()->GetRegistry();
        auto& prefab = world.emplace<Engine::PrefabInstanceComponent>(animatedHandle);
        prefab.prefabAssetPath = prefabPath.wstring();
        auto& graph = world.emplace<Engine::GraphBindingComponent>(animatedHandle);
        graph.graphFile = graphPath.wstring();
        {
            std::ofstream file(graphPath, std::ios::trunc);
            Check(bool(file), "graph path fixture creation");
        }
        animator.controllerPath = Engine::Unicode::WideToUtf8(controller.wstring());
        animator.loadedControllerPath = animator.controllerPath;
        animator.stateMachineAsset = std::make_shared<Engine::AnimatorStateMachine>();
        const auto stateMachine = animator.stateMachineAsset;
        animator.currentTime = 0.75f;
        {
            Editor::SceneEditScope edit(history, *document.GetScene(), "controller history");
            document.GetScene()->SetName(L"controller history");
        }
        Check(history.MarkSaved() && history.CanUndo(), "controller history setup");
        Editor::AssetPathRelocation controllerMove({ { controller, renamedController }, { timelinePath, movedTimelinePath },
            { prefabPath, movedPrefabPath }, { graphPath, movedGraphPath } }, { document.GetPath() });
        Check(document.PrepareAssetPathRelocation(controllerMove), "loaded controller relocation rejected");
        Check(animator.controllerPath == Engine::Unicode::WideToUtf8(controller.wstring()), "controller changed during preparation");
        Check(timelineComponent.timelinePath == Engine::Unicode::WideToUtf8(timelinePath.wstring()), "timeline changed during preparation");
        std::filesystem::rename(graphPath, movedGraphPath);
        controllerMove.Apply();
        Check(animator.controllerPath == Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(renamedController)) &&
            animator.loadedControllerPath == animator.controllerPath && animator.stateMachineAsset == stateMachine &&
            animator.currentTime == 0.75f, "controller relocation reloaded playback or retained old paths");
        const auto movedTimelineUri = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(movedTimelinePath));
        Check(timelineComponent.timelinePath == movedTimelineUri && timelineComponent.loadedTimelinePath == movedTimelineUri &&
            timelineComponent.currentTime == 0.5f, "timeline relocation changed playback or retained an old path");
        Check(history.Undo(), "controller relocation lost scene undo");
        const auto& restoredAnimator = document.GetScene()->GetRegistry().get<Engine::AnimatorComponent>(
            animatedHandle);
        Check(restoredAnimator.controllerPath == Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(renamedController)),
            "scene undo restored a stale controller path");
        Check(document.GetScene()->GetRegistry().get<Engine::ActionTimelineComponent>(animatedHandle).timelinePath ==
            movedTimelineUri, "scene undo restored a stale timeline path");
        Check(world.get<Engine::PrefabInstanceComponent>(animatedHandle).prefabAssetPath ==
            Engine::PlatformPath::ToVirtualUri(movedPrefabPath), "scene undo restored a stale prefab path");
        Check(world.get<Engine::GraphBindingComponent>(animatedHandle).graphFile ==
            Engine::PlatformPath::ToVirtualUri(movedGraphPath), "scene undo restored a stale graph path");
        Check(history.MarkSaved(), "controller reverse baseline");
        Editor::AssetPathRelocation controllerReverse({ { renamedController, controller }, { movedPrefabPath, prefabPath },
            { movedGraphPath, graphPath } }, { document.GetPath() });
        Check(document.PrepareAssetPathRelocation(controllerReverse), "controller reverse preparation");
        std::filesystem::rename(movedGraphPath, graphPath);
        controllerReverse.Apply();
        Check(history.Redo(), "controller relocation lost scene redo");
        Check(document.GetScene()->GetRegistry().get<Engine::AnimatorComponent>(animatedHandle).controllerPath ==
            Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(controller)), "scene redo restored a stale controller path");
        Check(world.get<Engine::PrefabInstanceComponent>(animatedHandle).prefabAssetPath ==
            Engine::PlatformPath::ToVirtualUri(prefabPath) && world.get<Engine::GraphBindingComponent>(animatedHandle).graphFile ==
            Engine::PlatformPath::ToVirtualUri(graphPath), "scene redo restored a stale prefab or graph path");

        const auto unicodeController = directory / L"컨트롤러 이동.bamanimator.json";
        const auto unicodeTimeline = directory / L"타임라인 이동.bamtimeline.json";
        Check(stateMachine->SaveToFile(Engine::Unicode::WideToUtf8(unicodeController.wstring())) &&
            std::filesystem::is_regular_file(unicodeController), "UTF-8 controller save path");
        Engine::AnimatorStateMachine reloadedController;
        Check(reloadedController.LoadFromFile(Engine::Unicode::WideToUtf8(unicodeController.wstring())), "UTF-8 controller load path");
        std::unique_ptr<Engine::Resource> timeline(Engine::ActionTimelineAsset::CreateEmpty());
        auto& timelineAsset = *static_cast<Engine::ActionTimelineAsset*>(timeline.get());
        Check(timelineAsset.SaveToFile(Engine::Unicode::WideToUtf8(unicodeTimeline.wstring())) &&
            std::filesystem::is_regular_file(unicodeTimeline), "UTF-8 timeline save path");
        Check(timelineAsset.LoadFromFile(Engine::Unicode::WideToUtf8(unicodeTimeline.wstring())), "UTF-8 timeline load path");
    }
    void DocumentActionProtection()
    {
        using namespace Editor;
        using Engine::EResult;

        int alive = 0;
        EditorDocumentManager documents;
        EditorDocumentController controller(documents);

        auto owned = std::make_unique<TestDocument>(alive);
        auto* document = owned.get();
        document->Dirty = true;
        document->Writable = true;
        const auto id = documents.Add(std::move(owned));

        int executions = 0;
        const auto successAction = [&](const std::vector<EditorDocumentId>& discarded) -> EResult
            {
                Check(discarded.empty(), "unexpected discard approval");
                ++executions;
                return EResult::Success;
            };

        Check(!controller.RequestResourceConfirmation({}), "empty resource confirmation accepted");
        Check(controller.RequestResourceConfirmation([&] { ++executions; }), "request resource confirmation");
        controller.ResolveResourceConfirmation(false);
        controller.ResolveResourceConfirmation(true);
        Check(!controller.IsBusy() && executions == 0, "cancelled resource action survived");

        Check(controller.RequestResourceConfirmation([&]
            {
                Check(!controller.IsBusy(), "resource approval still busy");
                Check(controller.RequestAction({ id }, successAction), "resource approval did not reach scene guard");
            }), "request project switch");
        Check(controller.HasResourceConfirmation() && controller.IsBusy(), "resource guard not active");
        Check(!controller.RequestResourceConfirmation([&] { ++executions; }), "quit replaced pending project switch");
        Check(!controller.RequestSave(id) && !controller.RequestAction({ id }, successAction),
            "document action bypassed resource guard");
        controller.ResolveResourceConfirmation(true);
        controller.ResolveResourceConfirmation(true);
        Check(!controller.HasResourceConfirmation() && controller.HasPendingAction() && executions == 0,
            "resource confirmation bypassed scene confirmation");
        Check(!controller.ProcessPendingAction() && controller.GetConfirmationDocumentId() == id,
            "dirty document did not require confirmation");
        Check(!controller.RequestSave(id), "independent save accepted during confirmation");
        Check(!controller.RequestResourceConfirmation([&] { ++executions; }), "resource guard replaced scene confirmation");
        Check(controller.ResolveConfirmation(EDocumentActionChoice::Cancel), "cancel confirmation");
        Check(!controller.HasPendingAction() && executions == 0 && document->Dirty, "cancel changed document");

        Check(controller.RequestAction({ id }, [&](const std::vector<EditorDocumentId>& discarded) -> EResult
            {
                Check(discarded == std::vector<EditorDocumentId>{ id }, "discard approval missing");
                Check(document->Dirty, "draft discarded before replacement");
                ++executions;
                return EResult::Fail;
            }), "request failing replacement");

        controller.ProcessPendingAction();
        Check(controller.ResolveConfirmation(EDocumentActionChoice::Discard), "approve discard");
        const auto failed = controller.ProcessPendingAction();
        Check(failed && *failed == EResult::Fail && document->Dirty && documents.Find(id),
            "failed replacement lost document");

        for (const auto status : { EDocumentSaveStatus::NotSelected,
            EDocumentSaveStatus::Failed, EDocumentSaveStatus::Unavailable })
        {
            Check(controller.RequestAction({ id }, successAction), "request action before failed save");
            controller.ProcessPendingAction();
            Check(controller.ResolveConfirmation(EDocumentActionChoice::Save), "choose save");
            controller.NotifySaveResult({ id, status });
            Check(!controller.HasPendingAction() && executions == 1 && document->Dirty,
                "incomplete save allowed replacement");
        }

        Check(controller.RequestAction({ id }, successAction), "request action before successful save");
        controller.ProcessPendingAction();
        Check(controller.ResolveConfirmation(EDocumentActionChoice::Save), "choose successful save");

        // 실제 파일 저장은 SceneDocumentPersistence에서 검사한다.
        document->Dirty = false;
        controller.NotifySaveResult({ id, EDocumentSaveStatus::Saved });

        const auto saved = controller.ProcessPendingAction();
        Check(saved && *saved == EResult::Success && executions == 2, "saved document did not allow action");

        document->Dirty = true;
        Check(controller.RequestAction({ id }, successAction), "request action before removal");
        controller.ProcessPendingAction();
        documents.Remove(id);

        const auto missing = controller.ProcessPendingAction();
        Check(missing && *missing == EResult::Fail && executions == 2, "missing document action executed");
    }

    double QueryProcessPrivateMb()
    {
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
            return static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
#endif
        return -1.0;
    }

    struct BenchStats
    {
        double P50Ms = 0.0;
        double P95Ms = 0.0;
        double MaxMs = 0.0;
        double TotalMs = 0.0;
    };

    BenchStats ComputeStats(std::vector<double> samples)
    {
        BenchStats stats{};
        if (samples.empty()) return stats;
        for (double v : samples) stats.TotalMs += v;
        std::sort(samples.begin(), samples.end());
        const auto pick = [&](double q)
        {
            const std::size_t idx = std::min(samples.size() - 1, static_cast<std::size_t>(q * static_cast<double>(samples.size() - 1)));
            return samples[idx];
        };
        stats.P50Ms = pick(0.50);
        stats.P95Ms = pick(0.95);
        stats.MaxMs = samples.back();
        return stats;
    }

    void PrintBenchRow(const char* label, const BenchStats& stats, double memDeltaMb)
    {
        std::cout << std::fixed << std::setprecision(3)
            << "[Bench10K] " << label
            << " | p50=" << stats.P50Ms << " ms"
            << " | p95=" << stats.P95Ms << " ms"
            << " | max=" << stats.MaxMs << " ms"
            << " | total=" << stats.TotalMs << " ms";
        if (memDeltaMb >= 0.0)
            std::cout << " | memDelta=" << memDeltaMb << " MB";
        std::cout << '\n';
    }

    void RunTenThousandEntityBenchmark()
    {
        using Clock = std::chrono::steady_clock;
        constexpr std::size_t EntityCount = 10000;
        constexpr std::size_t TargetIterations = 100;
        constexpr std::size_t WholeSceneIterations = 20;

        ScenePtr scene(Engine::Scene::Create());
        Check(bool(scene), "bench10k scene");
        const auto buildStart = Clock::now();
        entt::entity targetHandle = entt::null;
        for (std::size_t i = 0; i < EntityCount; ++i)
        {
            const std::wstring name = L"BenchEntity_" + std::to_wstring(i);
            auto entity = Add(*scene, name.c_str());
            if (i == EntityCount / 2) targetHandle = entity.GetEntityHandle();
        }
        const double buildMs = std::chrono::duration<double, std::milli>(Clock::now() - buildStart).count();
        std::cout << std::fixed << std::setprecision(2)
            << "[Bench10K] Created " << EntityCount << " entities in " << buildMs << " ms\n";

        auto& world = scene->GetRegistry();
        const std::array targets{ targetHandle };
        Editor::SceneEditHistory history;
        history.ResetDocument(scene.get(), true);

        // 1. 단일 엔티티 타깃 스냅샷 (속성 수정 100회 + Undo 100회 + Redo 100회)
        const double memBeforeTarget = QueryProcessPrivateMb();
        std::vector<double> targetRecordMs, targetUndoMs, targetRedoMs;
        targetRecordMs.reserve(TargetIterations);
        targetUndoMs.reserve(TargetIterations);
        targetRedoMs.reserve(TargetIterations);

        for (std::size_t i = 0; i < TargetIterations; ++i)
        {
            const auto t0 = Clock::now();
            auto before = Editor::SceneEditSnapshot::Capture(*scene, targets);
            Check(world.get<Engine::TransformComponent>(targetHandle).SetLocalPosition(glm::vec3(static_cast<float>(i + 1), 0.0f, 0.0f)), "bench10k set pos");
            history.Record(before, Editor::SceneEditSnapshot::Capture(*scene, targets), "bench-prop", false);
            targetRecordMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        }
        const double memAfterTarget = QueryProcessPrivateMb();
        for (std::size_t i = 0; i < TargetIterations; ++i)
        {
            const auto t0 = Clock::now();
            Check(history.Undo(), "bench10k target undo");
            targetUndoMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        }
        for (std::size_t i = 0; i < TargetIterations; ++i)
        {
            const auto t0 = Clock::now();
            Check(history.Redo(), "bench10k target redo");
            targetRedoMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        }
        const double targetMemDelta = (memBeforeTarget >= 0.0 && memAfterTarget >= 0.0) ? std::max(0.0, memAfterTarget - memBeforeTarget) : -1.0;
        PrintBenchRow("TargetSnapshot Record x100", ComputeStats(targetRecordMs), targetMemDelta);
        PrintBenchRow("TargetSnapshot Undo   x100", ComputeStats(targetUndoMs), -1.0);
        PrintBenchRow("TargetSnapshot Redo   x100", ComputeStats(targetRedoMs), -1.0);

        history.Clear();

        // 2. 전체 씬 스냅샷 (SceneEditScope 구조 편집 경로 20회 + Undo 20회 + Redo 20회)
        const double memBeforeWhole = QueryProcessPrivateMb();
        std::vector<double> wholeRecordMs, wholeUndoMs, wholeRedoMs;
        wholeRecordMs.reserve(WholeSceneIterations);
        wholeUndoMs.reserve(WholeSceneIterations);
        wholeRedoMs.reserve(WholeSceneIterations);

        for (std::size_t i = 0; i < WholeSceneIterations; ++i)
        {
            const auto t0 = Clock::now();
            {
                Editor::SceneEditScope scope(history, *scene, "bench-whole");
                Check(world.get<Engine::TransformComponent>(targetHandle).SetLocalPosition(glm::vec3(0.0f, static_cast<float>(i + 1), 0.0f)), "bench10k whole pos");
            }
            wholeRecordMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        }
        const double memAfterWhole = QueryProcessPrivateMb();
        for (std::size_t i = 0; i < WholeSceneIterations; ++i)
        {
            const auto t0 = Clock::now();
            Check(history.Undo(), "bench10k whole undo");
            wholeUndoMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        }
        for (std::size_t i = 0; i < WholeSceneIterations; ++i)
        {
            const auto t0 = Clock::now();
            Check(history.Redo(), "bench10k whole redo");
            wholeRedoMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        }
        const double wholeMemDelta = (memBeforeWhole >= 0.0 && memAfterWhole >= 0.0) ? std::max(0.0, memAfterWhole - memBeforeWhole) : -1.0;
        PrintBenchRow("WholeSceneScope Record x20", ComputeStats(wholeRecordMs), wholeMemDelta);
        PrintBenchRow("WholeSceneScope Undo   x20", ComputeStats(wholeUndoMs), -1.0);
        PrintBenchRow("WholeSceneScope Redo   x20", ComputeStats(wholeRedoMs), -1.0);
    }
}
int main(int argc, char** argv)
{
    try
    {
        bool runBench10k = false;
        for (int i = 1; i < argc; ++i)
        {
            if (std::string_view(argv[i]) == "--bench-10k")
                runBench10k = true;
        }
        Check(Engine::ReflectionRegistry::Create() != nullptr, "reflection init");
        if (runBench10k)
        {
            RunTenThousandEntityBenchmark();
            Engine::ReflectionRegistry::Destroy();
            return 0;
        }
        HistoryOwnership();
        ResourceHistoryPreservesSavePoint();
        DocumentOwnership();
        HistoryStateIdentity();
        SceneHistoryNavigation();
        SceneDocumentState();
        ComponentAndGesture();
        SplinePointHistory();
        StructureAndIdentity();
        GroupReparentHistory();
        DuplicateHierarchyRejection();
        FailureAndLifetime();
        ReferencesAndUI();
        SceneDocumentPersistence();
        DocumentActionProtection();
        SceneLoadCompletionOrder();
        Engine::ReflectionRegistry::Destroy();
        std::cout << "Editor history checks passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        Engine::ReflectionRegistry::Destroy();
        return 1;
    }
}
