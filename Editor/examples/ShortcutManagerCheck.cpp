#include "ShortcutManager.h"
#include "InputManager.h"
#include <SDL3/SDL.h>
#include <iostream>
#include <string_view>

namespace
{
    void Tap(Engine::InputManager& input, SDL_Scancode key)
    {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.scancode = key;
        input.ProcessEvent(event);
        event.type = SDL_EVENT_KEY_UP;
        input.ProcessEvent(event);
        input.Update(0.016f);
    }

    bool Check(bool condition, const char* message)
    {
        if (!condition) std::cerr << message << '\n';
        return condition;
    }
}

int main()
{
    using namespace Editor;
    if (!SDL_Init(SDL_INIT_EVENTS) || !Engine::InputManager::Create()) return 1;
    ShortcutManagerDesc desc;
    if (!ShortcutManager::Create(&desc)) return 1;
    struct Scope
    {
        ~Scope() { ShortcutManager::Destroy(); Engine::InputManager::Destroy(); SDL_Quit(); }
    } scope;

    auto& manager = ShortcutManager::Get();
    auto& input = Engine::InputManager::Get();
    int globalCount = 0, graphCount = 0, timelineCount = 0;
    bool graphEnabled = true;
    const ShortcutChord deleteChord(Engine::EKeyCode::Delete);
    manager.RegisterAction({ .Id = "Test.Global", .Context = EShortcutContext::Global,
        .DefaultChord = deleteChord, .ExecuteHandler = [&]() { ++globalCount; } });
    manager.RegisterAction({ .Id = "Test.Graph", .Context = EShortcutContext::GraphEditor,
        .DefaultChord = deleteChord, .ExecuteHandler = [&]() { ++graphCount; },
        .CanExecute = [&]() { return graphEnabled; } });
    manager.RegisterAction({ .Id = "Test.Timeline", .Context = EShortcutContext::AnimationTimeline,
        .DefaultChord = deleteChord, .ExecuteHandler = [&]() { ++timelineCount; } });
    manager.RegisterAction({ .Id = "Test.OtherGraph", .Context = EShortcutContext::GraphEditor,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::B), .ExecuteHandler = []() {} });

    if (!Check(manager.FindConflict(deleteChord, EShortcutContext::GraphEditor, "Test.Graph").empty(),
        "Independent contexts and Global fallback must not be reported as conflicts.")) return 2;

    Tap(input, SDL_SCANCODE_DELETE);
    manager.ProcessShortcuts(EShortcutContext::GraphEditor);
    if (!Check(graphCount == 1 && globalCount == 0, "Local command must take precedence over Global.")) return 3;
    graphEnabled = false;
    manager.ProcessShortcuts(EShortcutContext::GraphEditor);
    if (!Check(graphCount == 1 && globalCount == 0, "Disabled local command must consume its matching chord.")) return 4;
    manager.ProcessShortcuts(EShortcutContext::AnimationTimeline);
    if (!Check(timelineCount == 1 && globalCount == 0, "Only the active local context may run.")) return 5;
    manager.ProcessShortcuts(EShortcutContext::Global);
    if (!Check(globalCount == 1, "Global command must run without a local context.")) return 6;

    manager.ProcessShortcuts(EShortcutContext::Global, true);
    manager.SetCapturing(true);
    manager.ProcessShortcuts();
    manager.SetCapturing(false);
    manager.SuppressNextProcess();
    manager.ProcessShortcuts();
    if (!Check(globalCount == 1, "UI suppression and key capture must block commands.")) return 7;
    input.Update(0.016f);
    manager.ProcessShortcuts();
    if (!Check(globalCount == 1, "A released key must not execute again in the next frame.")) return 8;

    manager.Rebind("Test.Graph", ShortcutChord(Engine::EKeyCode::B));
    const char* hint = manager.GetShortcutHint("Test.Graph");
    if (!Check(hint && std::string_view(hint) == "B" && !manager.GetShortcutHint("Test.OtherGraph"),
        "Rebinding must update the hint and remove only same-context conflicts.")) return 9;
    graphEnabled = true;
    Tap(input, SDL_SCANCODE_DELETE);
    manager.ProcessShortcuts(EShortcutContext::GraphEditor);
    if (!Check(globalCount == 2 && graphCount == 1, "Old local chord must stop executing after rebind.")) return 10;
    Tap(input, SDL_SCANCODE_B);
    manager.ProcessShortcuts(EShortcutContext::GraphEditor);
    if (!Check(graphCount == 2, "New local chord must execute through InputManager.")) return 11;
    manager.Rebind("Test.Graph", ShortcutChord());
    if (!Check(!manager.GetShortcutHint("Test.Graph"), "Unbound commands must not advertise a shortcut.")) return 12;
    manager.ResetAllBindings();
    if (!Check(manager.GetActiveChord("Test.Graph") == deleteChord, "Reset must restore the default chord.")) return 13;

    // 모달 프리뷰 경로는 AllowInModalPreview 액션만 실행하고, 키 캡처 중에는 실행하지 않는다
    int modalAllowedCount = 0, modalBlockedCount = 0;
    manager.RegisterAction({ .Id = "Test.ModalAllowed", .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::G), .ExecuteHandler = [&]() { ++modalAllowedCount; },
        .AllowInModalPreview = true });
    manager.RegisterAction({ .Id = "Test.ModalBlocked", .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(Engine::EKeyCode::H), .ExecuteHandler = [&]() { ++modalBlockedCount; } });
    Tap(input, SDL_SCANCODE_G);
    manager.SetCapturing(true);
    manager.ProcessModalPreviewShortcuts();
    manager.SetCapturing(false);
    if (!Check(modalAllowedCount == 0, "Key capture must block modal preview shortcuts.")) return 14;
    manager.ProcessModalPreviewShortcuts();
    if (!Check(modalAllowedCount == 1, "Actions allowed in modal previews must run through the central path.")) return 15;
    Tap(input, SDL_SCANCODE_H);
    manager.ProcessModalPreviewShortcuts();
    if (!Check(modalBlockedCount == 0, "Actions without modal permission must stay blocked while a popup is open.")) return 16;
    // 상위 문맥: 그래프 편집기 문맥들이 NodeGraph 액션을 공유하고, 지역 액션이 우선하며, 실행 불가여도 전역으로 넘어가지 않는다
    int parentCount = 0, parentGlobalCount = 0, materialLocalCount = 0;
    bool parentEnabled = true;
    const ShortcutChord parentChord(Engine::EKeyCode::N);
    manager.RegisterAction({ .Id = "Test.Parent", .Context = EShortcutContext::NodeGraph, .DefaultChord = parentChord,
        .ExecuteHandler = [&]() { ++parentCount; }, .CanExecute = [&]() { return parentEnabled; } });
    manager.RegisterAction({ .Id = "Test.ParentGlobal", .Context = EShortcutContext::Global, .DefaultChord = parentChord,
        .ExecuteHandler = [&]() { ++parentGlobalCount; } });
    if (!Check(GetParentContext(EShortcutContext::MaterialEditor) == EShortcutContext::NodeGraph &&
        GetParentContext(EShortcutContext::NodeGraph) == EShortcutContext::Global &&
        GetParentContext(EShortcutContext::ModelEditor) == EShortcutContext::Global, "Parent context chain mismatch.")) return 17;
    Tap(input, SDL_SCANCODE_N);
    manager.ProcessShortcuts(EShortcutContext::GraphEditor);
    manager.ProcessShortcuts(EShortcutContext::MaterialEditor);
    manager.ProcessShortcuts(EShortcutContext::AnimatorGraph);
    if (!Check(parentCount == 3 && parentGlobalCount == 0, "Graph contexts must run the shared parent action before Global.")) return 18;
    manager.ProcessShortcuts(EShortcutContext::AnimationTimeline);
    if (!Check(parentCount == 3 && parentGlobalCount == 1, "Contexts outside the parent must skip its actions.")) return 19;
    parentEnabled = false;
    manager.ProcessShortcuts(EShortcutContext::AnimatorGraph);
    if (!Check(parentCount == 3 && parentGlobalCount == 1, "A disabled parent action must consume its chord.")) return 20;
    parentEnabled = true;
    manager.RegisterAction({ .Id = "Test.MaterialLocal", .Context = EShortcutContext::MaterialEditor, .DefaultChord = parentChord,
        .ExecuteHandler = [&]() { ++materialLocalCount; } });
    if (!Check(manager.FindConflict(parentChord, EShortcutContext::NodeGraph, "Test.Parent").empty(),
        "A local override of a parent action is not a conflict.")) return 21;
    manager.ProcessShortcuts(EShortcutContext::MaterialEditor);
    manager.ProcessShortcuts(EShortcutContext::GraphEditor);
    if (!Check(materialLocalCount == 1 && parentCount == 4, "A local action must override the parent only in its own context.")) return 22;
    std::cout << "Shortcut context priority, parent context, disabled-local isolation, suppression, rebinding, hint and modal preview checks passed.\n";
    return 0;
}
