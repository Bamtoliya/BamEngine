#ifdef BAM_ENABLE_QT_EDITOR

#include "QtInputBridge.h"

// Qt6 헤더 파싱 완료 후 엔진/에디터 헤더를 include해 Debug 매크로(#define new DBG_NEW) 충돌을 방지한다.
#include "InputManager.h"
#include "ShortcutManager.h"
#undef new

#include <cmath>
#include <iostream>
#include <string_view>

namespace
{
    bool Check(bool condition, const char* message)
    {
        if (!condition)
            std::cerr << "[QtInputBridgeCheck] FAILED: " << message << '\n';
        return condition;
    }

    void TapKey(Editor::QtInputBridge& bridge, Engine::EKeyCode key)
    {
        bridge.HandleKeyPress(key);
        bridge.HandleKeyRelease(key);
    }

    void TapChord(Editor::QtInputBridge& bridge, Engine::EKeyCode modifier, Engine::EKeyCode key)
    {
        bridge.HandleKeyPress(modifier);
        bridge.HandleKeyPress(key);
        bridge.HandleKeyRelease(key);
        bridge.HandleKeyRelease(modifier);
    }
}

int main()
{
    using Editor::EShortcutContext;
    using Editor::QtInputBridge;
    using Editor::ShortcutChord;
    using Editor::ShortcutManager;
    using Editor::ShortcutManagerDesc;
    using Engine::EKeyCode;
    using Engine::EModifierKey;
    using Engine::EMouseButton;
    using Engine::InputManager;

    // 1. 순수 키/마우스 변환 검증 (QApplication 불필요)
    if (!Check(Editor::TranslateQtKey(Qt::Key_A) == EKeyCode::A &&
               Editor::TranslateQtKey(Qt::Key_Z) == EKeyCode::Z,
               "Alphabet Qt keys must map to EKeyCode::A..Z."))
        return 1;

    if (!Check(Editor::TranslateQtKey(Qt::Key_0) == EKeyCode::Num0 &&
               Editor::TranslateQtKey(Qt::Key_9) == EKeyCode::Num9 &&
               Editor::TranslateQtKey(Qt::Key_0, 0, 0, true) == EKeyCode::Numpad0 &&
               Editor::TranslateQtKey(Qt::Key_9, 0, 0, true) == EKeyCode::Numpad9,
               "Top-row digits and Keypad digits must map distinctly."))
        return 2;

    if (!Check(Editor::TranslateQtKey(Qt::Key_F1) == EKeyCode::F1 &&
               Editor::TranslateQtKey(Qt::Key_F12) == EKeyCode::F12 &&
               Editor::TranslateQtKey(Qt::Key_Return) == EKeyCode::Enter &&
               Editor::TranslateQtKey(Qt::Key_Enter) == EKeyCode::NumpadEnter &&
               Editor::TranslateQtKey(Qt::Key_Escape) == EKeyCode::Escape &&
               Editor::TranslateQtKey(Qt::Key_Delete) == EKeyCode::Delete,
               "Function and special keys must map accurately."))
        return 3;

    if (!Check(Editor::TranslateQtKey(Qt::Key_Control) == EKeyCode::LCtrl &&
               Editor::TranslateQtKey(Qt::Key_Control, 0x11D, 0xA3) == EKeyCode::RCtrl &&
               Editor::TranslateQtKey(Qt::Key_Shift) == EKeyCode::LShift &&
               Editor::TranslateQtKey(Qt::Key_Shift, 0x36, 0xA1) == EKeyCode::RShift &&
               Editor::TranslateQtKey(Qt::Key_Alt) == EKeyCode::LAlt &&
               Editor::TranslateQtKey(Qt::Key_Alt, 0x138, 0xA5) == EKeyCode::RAlt,
               "Left/Right modifier keys must distinguish via native scan/virtual key."))
        return 4;

    if (!Check(Editor::TranslateQtKey(0xAC00, 0, 'S') == EKeyCode::S,
               "Non-Latin IME keycode with Win32 VK 'S' must fall back to EKeyCode::S."))
        return 5;

    if (!Check(Editor::TranslateQtMouseButton(Qt::LeftButton) == EMouseButton::Left &&
               Editor::TranslateQtMouseButton(Qt::RightButton) == EMouseButton::Right &&
               Editor::TranslateQtMouseButton(Qt::MiddleButton) == EMouseButton::Middle &&
               Editor::TranslateQtMouseButton(Qt::BackButton) == EMouseButton::X1 &&
               Editor::TranslateQtMouseButton(Qt::ForwardButton) == EMouseButton::X2 &&
               Editor::TranslateQtMouseButton(Qt::NoButton) == EMouseButton::Count,
               "Qt mouse buttons must map to Engine::EMouseButton."))
        return 6;

    // 2. InputManager + ShortcutManager 종단간 헤드리스 연동
    if (!Check(InputManager::Create() != nullptr, "InputManager::Create() failed."))
        return 7;
    ShortcutManagerDesc desc{};
    if (!Check(ShortcutManager::Create(&desc) != nullptr, "ShortcutManager::Create() failed."))
    {
        InputManager::Destroy();
        return 8;
    }

    struct Scope
    {
        ~Scope()
        {
            ShortcutManager::Destroy();
            InputManager::Destroy();
        }
    } scope;

    auto& input = InputManager::Get();
    auto& shortcuts = ShortcutManager::Get();
    QtInputBridge bridge;

    int saveCount = 0;
    int focusCount = 0;
    int modalPreviewCount = 0;

    shortcuts.RegisterAction({
        .Id = "File.SaveScene",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(EKeyCode::S, EModifierKey::Ctrl),
        .ExecuteHandler = [&]() { ++saveCount; }
    });
    shortcuts.RegisterAction({
        .Id = "Viewport.Focus",
        .Context = EShortcutContext::Viewport,
        .DefaultChord = ShortcutChord(EKeyCode::F),
        .ExecuteHandler = [&]() { ++focusCount; }
    });
    shortcuts.RegisterAction({
        .Id = "Preview.Reset",
        .Context = EShortcutContext::Global,
        .DefaultChord = ShortcutChord(EKeyCode::G),
        .ExecuteHandler = [&]() { ++modalPreviewCount; },
        .AllowInModalPreview = true
    });

    // 2-1. 1프레임 내 빠른 Ctrl+S 탭이 정확히 1회 실행되고 다음 프레임에 뗌 상태로 전이되어야 함
    TapChord(bridge, EKeyCode::LCtrl, EKeyCode::S);
    bridge.ProcessFrame(0.016f, EShortcutContext::Global);
    if (!Check(saveCount == 1, "Fast single-frame Ctrl+S tap must trigger File.SaveScene once."))
        return 9;

    bridge.ProcessFrame(0.016f, EShortcutContext::Global);
    if (!Check(saveCount == 1 && input.IsKeyButtonUp(EKeyCode::S),
               "Released Ctrl+S tap must transition to Up without re-triggering on the next frame."))
        return 10;

    // 2-2. 지역 문맥(Viewport) 격리: Global에서는 F 미실행, 다음 뗌 프레임 이후 Viewport에서는 실행
    TapKey(bridge, EKeyCode::F);
    bridge.ProcessFrame(0.016f, EShortcutContext::Global);
    if (!Check(focusCount == 0, "Viewport.Focus must not fire in Global context."))
        return 11;
    bridge.ProcessFrame(0.016f, EShortcutContext::Global);

    TapKey(bridge, EKeyCode::F);
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);
    if (!Check(focusCount == 1, "Viewport.Focus must fire in Viewport context."))
        return 12;
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);

    // 2-3. 텍스트 입력 포커스 시 단일키 및 조합키 모두 억제
    bridge.SetTextInputOverride(true);
    TapKey(bridge, EKeyCode::F);
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);
    TapChord(bridge, EKeyCode::LCtrl, EKeyCode::S);
    bridge.ProcessFrame(0.016f, EShortcutContext::Global);
    bridge.ProcessFrame(0.016f, EShortcutContext::Global);
    if (!Check(focusCount == 1 && saveCount == 1,
               "Focused text input must suppress both single-key and chord shortcuts."))
        return 13;
    bridge.SetTextInputOverride(std::nullopt);

    // 2-4. 한글 IME 조합 중 단축키 억제 및 조합 종료 후 복구
    bridge.SetImeComposing(true);
    TapKey(bridge, EKeyCode::F);
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);
    if (!Check(focusCount == 1, "Active IME composition must suppress shortcuts."))
        return 14;

    bridge.SetImeComposing(false);
    TapKey(bridge, EKeyCode::F);
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);
    if (!Check(focusCount == 2, "Shortcuts must resume after IME composition ends."))
        return 15;

    // 2-5. 모달 활성 시 일반 단축키 차단, AllowInModalPreview 액션은 허용 옵션 시에만 실행
    bridge.SetModalActiveOverride(true);
    TapChord(bridge, EKeyCode::LCtrl, EKeyCode::S);
    bridge.ProcessFrame(0.016f, EShortcutContext::Global, {}, true);
    bridge.ProcessFrame(0.016f, EShortcutContext::Global, {}, true);
    if (!Check(saveCount == 1, "Modal dialog must block regular shortcuts."))
        return 16;

    TapKey(bridge, EKeyCode::G);
    bridge.ProcessFrame(0.016f, EShortcutContext::Global, {}, true);
    bridge.ProcessFrame(0.016f, EShortcutContext::Global, {}, true);
    if (!Check(modalPreviewCount == 1, "AllowInModalPreview shortcut must run when modal preview is enabled."))
        return 17;
    bridge.SetModalActiveOverride(std::nullopt);

    // 2-6. 마우스 델타·휠 및 포커스 상실(ResetInputState) stuck-key 방지
    bridge.HandleKeyPress(EKeyCode::W);
    bridge.HandleMousePress(EMouseButton::Right);
    bridge.AddMouseDelta(12.5f, -4.0f);
    bridge.AddMouseScroll(0.0f, 1.0f);
    bridge.FlushToInputManager(0.016f);
    if (!Check(input.IsKeyButtonPressed(EKeyCode::W) &&
               input.IsMouseButtonPressed(EMouseButton::Right) &&
               std::fabs(input.GetMouseDelta().x - 12.5f) < 0.001f &&
               std::fabs(input.GetMouseScrollDelta().y - 1.0f) < 0.001f,
               "Held key/mouse and delta/scroll must propagate to InputManager."))
        return 18;

    bridge.ResetInputState();
    bridge.FlushToInputManager(0.016f);
    if (!Check(!input.IsKeyButtonPressed(EKeyCode::W) &&
               !input.IsMouseButtonPressed(EMouseButton::Right),
               "ResetInputState must clear stuck keys and mouse buttons on focus loss."))
        return 19;

    // 2-7. ShortcutManager 재바인딩이 QtInputBridge 경로에 즉시 반영
    shortcuts.Rebind("Viewport.Focus", ShortcutChord(EKeyCode::K));
    TapKey(bridge, EKeyCode::F);
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);
    if (!Check(focusCount == 2, "Old chord must stop firing after ShortcutManager::Rebind."))
        return 20;

    TapKey(bridge, EKeyCode::K);
    bridge.ProcessFrame(0.016f, EShortcutContext::Viewport);
    if (!Check(focusCount == 3, "Rebound chord must immediately fire through QtInputBridge."))
        return 21;

    std::cout << "[QtInputBridgeCheck] All 21 checks passed.\n";
    return 0;
}

#endif // BAM_ENABLE_QT_EDITOR
