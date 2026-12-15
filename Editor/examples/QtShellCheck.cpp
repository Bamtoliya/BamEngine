#ifdef BAM_ENABLE_QT_EDITOR

#include "QtEditorShellWindow.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QMenuBar>
#include <QString>

// Qt6 헤더 파싱 완료 후 엔진/에디터 헤더를 include해 Debug 매크로(#define new DBG_NEW) 충돌을 방지한다.
#include "ShortcutManager.h"
#undef new

#include <iostream>
#include <string>

namespace
{
    bool Check(bool condition, const char* message)
    {
        if (!condition)
            std::cerr << "[QtShellCheck] FAILED: " << message << '\n';
        return condition;
    }

    QAction* FindMenuAction(const Editor::QtEditorShellWindow& shell, const std::string& actionId)
    {
        for (const auto& [id, action] : shell.GetBoundActions())
        {
            if (id == actionId && action && action->text().contains(QLatin1Char('\t')))
                return action;
        }
        return nullptr;
    }
}

int main(int argc, char* argv[])
{
    using Editor::EShortcutContext;
    using Editor::QtEditorShellWindow;
    using Editor::ShortcutChord;
    using Editor::ShortcutManager;
    using Editor::ShortcutManagerDesc;
    using Engine::EKeyCode;
    using Engine::EModifierKey;

    QApplication app(argc, argv);

    ShortcutManagerDesc desc{};
    if (!Check(ShortcutManager::Create(&desc) != nullptr, "ShortcutManager::Create() failed."))
        return 1;

    struct Scope
    {
        ~Scope() { ShortcutManager::Destroy(); }
    } scope;

    auto& shortcuts = ShortcutManager::Get();
    int saveCount = 0;
    int undoCount = 0;
    bool canUndo = true;

    shortcuts.RegisterAction({
        .Id = "File.SaveScene",
        .DisplayNameKey = "Scene.Save",
        .CategoryKey = "EditorMenu.File",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(EKeyCode::S, EModifierKey::Ctrl),
        .ExecuteHandler = [&]() { ++saveCount; }
    });
    shortcuts.RegisterAction({
        .Id = "Edit.Undo",
        .DisplayNameKey = "EditorCommon.Undo",
        .CategoryKey = "EditorMenu.Edit",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(EKeyCode::Z, EModifierKey::Ctrl),
        .ExecuteHandler = [&]() { ++undoCount; },
        .CanExecute = [&]() { return canUndo; }
    });
    shortcuts.RegisterAction({
        .Id = "Viewport.Focus",
        .DisplayNameKey = "Viewport.Focus",
        .CategoryKey = "Viewport.Scene",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(EKeyCode::F),
        .ExecuteHandler = []() {}
    });

    QtEditorShellWindow shell;
    shell.resize(1280, 720);
    shell.RebuildMenusFromShortcutManager();

    // 1. 5대 최상위 메뉴(File/Edit/Scene/Window/Help) 및 푸터 컨트롤 생성 검증
    if (!Check(shell.menuBar() && shell.menuBar()->actions().size() == 5,
               "Menu bar must populate 5 top-level menus (File, Edit, Scene, Window, Help)."))
        return 2;

    if (!Check(shell.HasFooterControls(),
               "QtEditorShellWindow must create native status bar footer controls."))
        return 2;

    // 2. 모든 QAction은 QAction::setShortcut()을 사용하지 않아야 함 (ShortcutManager 중앙 평가 원칙)
    for (const auto& [id, action] : shell.GetBoundActions())
    {
        if (!Check(action != nullptr && action->shortcut().isEmpty(),
                   "QAction must never bind Qt shortcut directly; ShortcutManager owns shortcut evaluation."))
            return 3;
    }

    // 3. 단축키 힌트가 메뉴 텍스트에 반영되고, Rebind 시 즉시 갱신되어야 함
    QAction* saveMenuAction = FindMenuAction(shell, "File.SaveScene");
    QAction* undoMenuAction = FindMenuAction(shell, "Edit.Undo");
    if (!Check(saveMenuAction != nullptr && undoMenuAction != nullptr,
               "Registered File.SaveScene and Edit.Undo must appear in menu bar."))
        return 4;

    if (!Check(saveMenuAction->text().contains(QStringLiteral("Ctrl+S")),
               "Menu item text must display ShortcutManager hint (Ctrl+S)."))
        return 5;

    shortcuts.Rebind("File.SaveScene", ShortcutChord(EKeyCode::K, EModifierKey::Ctrl));
    shell.RefreshActionStates();
    if (!Check(saveMenuAction->text().contains(QStringLiteral("Ctrl+K")),
               "RefreshActionStates must update menu shortcut hint after ShortcutManager::Rebind."))
        return 6;

    // 4. QAction::trigger()가 ShortcutManager::ExecuteAction 경로로 실행되고 CanExecute 상태를 반영해야 함
    saveMenuAction->trigger();
    undoMenuAction->trigger();
    if (!Check(saveCount == 1 && undoCount == 1,
               "Triggering QAction must invoke ShortcutManager::ExecuteAction."))
        return 7;

    canUndo = false;
    shell.RefreshActionStates();
    if (!Check(!undoMenuAction->isEnabled(),
               "RefreshActionStates must disable QAction when CanExecute returns false."))
        return 8;

    // 5. EditorWorkspace 영속화용 Geometry/State Base64 라운드트립
    std::string savedGeom;
    std::string savedState;
    shell.SaveLayoutState(savedGeom, savedState);
    if (!Check(!savedGeom.empty() && !savedState.empty(),
               "SaveLayoutState must produce non-empty Base64 geometry and state."))
        return 9;

    QtEditorShellWindow restoredShell;
    restoredShell.RebuildMenusFromShortcutManager();
    if (!Check(restoredShell.RestoreLayoutState(savedGeom, savedState),
               "RestoreLayoutState must succeed with previously saved Base64 layout."))
        return 10;

    // 6. 닫기 요청 콜백이 즉시 종료를 가로채고 AllowForceClose 이후에만 수락해야 함
    // (Qt의 close_helper는 숨겨진 위젯에서 closeEvent를 생략하므로 WA_DontShowOnScreen으로 화면 출력 없이 visible 상태로 검증)
    shell.setAttribute(Qt::WA_DontShowOnScreen, true);
    shell.show();

    int closeRequests = 0;
    shell.SetCloseRequestCallback([&]() { ++closeRequests; });
    const bool firstClosed = shell.close();
    if (!Check(!firstClosed && closeRequests == 1,
               "Close must invoke CloseRequestCallback and reject immediate close when force-close is off."))
        return 11;

    shell.AllowForceClose(true);
    const bool forcedClosed = shell.close();
    if (!Check(forcedClosed,
               "Close must succeed after AllowForceClose(true)."))
        return 12;

    // 7. QtShellCallbacks 푸터 스냅샷 및 UIScale/FontSize 동기화 검증
    int footerQueries = 0;
    Editor::QtShellCallbacks callbacks{};
    callbacks.QueryFooterSnapshot = [&]() -> Editor::QtShellFooterSnapshot
    {
        ++footerQueries;
        return { .StatusSummary = "FPS: 60", .NotificationCount = 3, .AutoCompileEnabled = true, .UIScale = 1.5f, .FontSize = 20.0f };
    };
    shell.SetCallbacks(std::move(callbacks));
    shell.RefreshFooterStatus();
    if (!Check(footerQueries == 1 && shell.font().pixelSize() >= 18,
               "RefreshFooterStatus must query QueryFooterSnapshot and apply UIScale/FontSize to Qt shell."))
        return 13;

    std::cout << "[QtShellCheck] All 13 checks passed.\n";
    return 0;
}

#endif // BAM_ENABLE_QT_EDITOR
