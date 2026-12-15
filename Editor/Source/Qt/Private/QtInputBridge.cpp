#ifdef BAM_ENABLE_QT_EDITOR

#include "QtInputBridge.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QWheelEvent>
#include <QWidget>

// Qt6 헤더 파싱 완료 후 엔진/에디터 헤더를 include해 Debug 매크로(#define new DBG_NEW) 충돌을 방지한다.
#include "InputManager.h"
#include "ShortcutManager.h"

namespace Editor
{
    namespace
    {
        // Windows Virtual-Key / ScanCode 상수 (<Windows.h> 직접 include 없이 사용)
        constexpr std::uint32_t kVkLShift = 0xA0;
        constexpr std::uint32_t kVkRShift = 0xA1;
        constexpr std::uint32_t kVkLControl = 0xA2;
        constexpr std::uint32_t kVkRControl = 0xA3;
        constexpr std::uint32_t kVkLMenu = 0xA4;
        constexpr std::uint32_t kVkRMenu = 0xA5;
        constexpr std::uint32_t kScanRShift = 0x36;
        constexpr std::uint32_t kScanRCtrl = 0x11D;
        constexpr std::uint32_t kScanRAlt = 0x138;

        Engine::EKeyCode TranslateWinVirtualKeyFallback(std::uint32_t vk) noexcept
        {
            if (vk >= 'A' && vk <= 'Z')
                return static_cast<Engine::EKeyCode>(static_cast<std::uint32_t>(Engine::EKeyCode::A) + (vk - 'A'));
            if (vk >= '0' && vk <= '9')
                return static_cast<Engine::EKeyCode>(static_cast<std::uint32_t>(Engine::EKeyCode::Num0) + (vk - '0'));
            return Engine::EKeyCode::Unknown;
        }

        bool IsDescendantOrSelf(const QWidget* widget, const QWidget* ancestor) noexcept
        {
            for (const QWidget* cur = widget; cur != nullptr; cur = cur->parentWidget())
            {
                if (cur == ancestor)
                    return true;
            }
            return false;
        }
    }

    Engine::EKeyCode TranslateQtKey(
        int qtKey,
        std::uint32_t nativeScanCode,
        std::uint32_t nativeVirtualKey,
        bool isKeypad) noexcept
    {
        using Engine::EKeyCode;

        if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z)
            return static_cast<EKeyCode>(static_cast<std::uint32_t>(EKeyCode::A) + (qtKey - Qt::Key_A));

        if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9)
        {
            const auto offset = static_cast<std::uint32_t>(qtKey - Qt::Key_0);
            const auto base = isKeypad ? static_cast<std::uint32_t>(EKeyCode::Numpad0) : static_cast<std::uint32_t>(EKeyCode::Num0);
            return static_cast<EKeyCode>(base + offset);
        }

        if (qtKey >= Qt::Key_F1 && qtKey <= Qt::Key_F12)
            return static_cast<EKeyCode>(static_cast<std::uint32_t>(EKeyCode::F1) + (qtKey - Qt::Key_F1));

        switch (qtKey)
        {
        case Qt::Key_Escape:    return EKeyCode::Escape;
        case Qt::Key_Return:    return EKeyCode::Enter;
        case Qt::Key_Enter:     return EKeyCode::NumpadEnter;
        case Qt::Key_Space:     return EKeyCode::Space;
        case Qt::Key_Backspace: return EKeyCode::Backspace;
        case Qt::Key_Tab:
        case Qt::Key_Backtab:   return EKeyCode::Tab;
        case Qt::Key_CapsLock:  return EKeyCode::CapsLock;

        case Qt::Key_Up:        return EKeyCode::Up;
        case Qt::Key_Down:      return EKeyCode::Down;
        case Qt::Key_Left:      return EKeyCode::Left;
        case Qt::Key_Right:     return EKeyCode::Right;

        case Qt::Key_Shift:
            if (nativeVirtualKey == kVkRShift || nativeScanCode == kScanRShift)
                return EKeyCode::RShift;
            return EKeyCode::LShift;

        case Qt::Key_Control:
            if (nativeVirtualKey == kVkRControl || nativeScanCode == kScanRCtrl)
                return EKeyCode::RCtrl;
            return EKeyCode::LCtrl;

        case Qt::Key_Alt:
            if (nativeVirtualKey == kVkRMenu || nativeScanCode == kScanRAlt)
                return EKeyCode::RAlt;
            return EKeyCode::LAlt;

        case Qt::Key_Insert:    return EKeyCode::Insert;
        case Qt::Key_Delete:    return EKeyCode::Delete;
        case Qt::Key_Home:      return EKeyCode::Home;
        case Qt::Key_End:       return EKeyCode::End;
        case Qt::Key_PageUp:    return EKeyCode::PageUp;
        case Qt::Key_PageDown:  return EKeyCode::PageDown;
        case Qt::Key_Print:     return EKeyCode::PrintScreen;

        case Qt::Key_Plus:      return isKeypad ? EKeyCode::NumpadAdd : EKeyCode::Equals;
        case Qt::Key_Equal:     return EKeyCode::Equals;
        case Qt::Key_Minus:     return isKeypad ? EKeyCode::NumpadSubtract : EKeyCode::Minus;
        case Qt::Key_Underscore: return EKeyCode::Minus;
        case Qt::Key_Asterisk:  return isKeypad ? EKeyCode::NumpadMultiply : EKeyCode::Num8;
        case Qt::Key_Slash:     return isKeypad ? EKeyCode::NumpadDivide : EKeyCode::Slash;
        case Qt::Key_Question:  return EKeyCode::Slash;
        case Qt::Key_Semicolon:
        case Qt::Key_Colon:     return EKeyCode::Semicolon;
        case Qt::Key_Apostrophe:
        case Qt::Key_QuoteDbl:  return EKeyCode::Apostrophe;
        case Qt::Key_Comma:
        case Qt::Key_Less:      return EKeyCode::Comma;
        case Qt::Key_Period:
        case Qt::Key_Greater:   return EKeyCode::Period;
        case Qt::Key_Backslash:
        case Qt::Key_Bar:       return EKeyCode::Backslash;
        case Qt::Key_QuoteLeft:
        case Qt::Key_AsciiTilde: return EKeyCode::GraveAccent;
        case Qt::Key_BracketLeft:
        case Qt::Key_BraceLeft: return EKeyCode::LeftBracket;
        case Qt::Key_BracketRight:
        case Qt::Key_BraceRight: return EKeyCode::RightBracket;
        default:
            break;
        }

        // 한글 IME 활성 상태에서 조합키(예: Ctrl+S)가 비라틴 Qt 키로 들어올 때 Win32 VK로 폴백
        return TranslateWinVirtualKeyFallback(nativeVirtualKey);
    }

    Engine::EMouseButton TranslateQtMouseButton(Qt::MouseButton button) noexcept
    {
        switch (button)
        {
        case Qt::LeftButton:   return Engine::EMouseButton::Left;
        case Qt::RightButton:  return Engine::EMouseButton::Right;
        case Qt::MiddleButton: return Engine::EMouseButton::Middle;
        case Qt::BackButton:   return Engine::EMouseButton::X1;
        case Qt::ForwardButton: return Engine::EMouseButton::X2;
        default:               return Engine::EMouseButton::Count;
        }
    }

    bool IsQtTextInputWidget(const QWidget* widget) noexcept
    {
        if (!widget)
            return false;

        if (const auto* lineEdit = qobject_cast<const QLineEdit*>(widget))
            return !lineEdit->isReadOnly();
        if (const auto* plainText = qobject_cast<const QPlainTextEdit*>(widget))
            return !plainText->isReadOnly();
        if (const auto* textEdit = qobject_cast<const QTextEdit*>(widget))
            return !textEdit->isReadOnly();
        if (const auto* spinBox = qobject_cast<const QAbstractSpinBox*>(widget))
            return !spinBox->isReadOnly();
        if (const auto* comboBox = qobject_cast<const QComboBox*>(widget))
            return comboBox->isEditable();

        return false;
    }

    QtInputBridge::QtInputBridge(QObject* parent)
        : QObject(parent)
    {
    }

    QtInputBridge::~QtInputBridge()
    {
        Uninstall();
    }

    void QtInputBridge::InstallOn(QObject* target)
    {
        if (m_InstalledTarget == target)
            return;

        Uninstall();
        m_InstalledTarget = target;
        if (m_InstalledTarget)
            m_InstalledTarget->installEventFilter(this);

        EnsureVirtualInputEnabled();
    }

    void QtInputBridge::Uninstall()
    {
        if (m_InstalledTarget)
        {
            m_InstalledTarget->removeEventFilter(this);
            m_InstalledTarget = nullptr;
        }
        ResetInputState();
    }

    void QtInputBridge::EnsureVirtualInputEnabled()
    {
        if (Engine::InputManager::IsCreated())
        {
            auto& input = Engine::InputManager::Get();
            if (!input.IsVirtualInputEnabled())
                input.SetVirtualInputEnabled(true);
        }
    }

    void QtInputBridge::HandleKeyPress(Engine::EKeyCode key, bool isAutoRepeat)
    {
        if (isAutoRepeat)
            return;

        const auto index = static_cast<std::size_t>(key);
        if (key == Engine::EKeyCode::Unknown || index >= m_PhysicalKeys.size())
            return;

        EnsureVirtualInputEnabled();
        m_PhysicalKeys[index] = true;
        m_LatchedDownKeys[index] = true;
        if (Engine::InputManager::IsCreated())
            Engine::InputManager::Get().SetVirtualKey(key, true);
    }

    void QtInputBridge::HandleKeyRelease(Engine::EKeyCode key, bool isAutoRepeat)
    {
        if (isAutoRepeat)
            return;

        const auto index = static_cast<std::size_t>(key);
        if (key == Engine::EKeyCode::Unknown || index >= m_PhysicalKeys.size())
            return;

        m_PhysicalKeys[index] = false;
        // 같은 프레임 안에 눌렀다 뗀 빠른 탭(예: Ctrl+S, F)이 UpdateVirtual에서 유실되지 않도록
        // 이번 프레임 FlushToInputManager() 직후 ReleaseLatchedTaps()에서 해제한다.
        if (!m_LatchedDownKeys[index] && Engine::InputManager::IsCreated())
            Engine::InputManager::Get().SetVirtualKey(key, false);
    }

    void QtInputBridge::HandleMousePress(Engine::EMouseButton button)
    {
        const auto index = static_cast<std::size_t>(button);
        if (index >= m_PhysicalMouseButtons.size())
            return;

        EnsureVirtualInputEnabled();
        m_PhysicalMouseButtons[index] = true;
        m_LatchedDownMouseButtons[index] = true;
        if (Engine::InputManager::IsCreated())
            Engine::InputManager::Get().SetVirtualMouseButton(button, true);
    }

    void QtInputBridge::HandleMouseRelease(Engine::EMouseButton button)
    {
        const auto index = static_cast<std::size_t>(button);
        if (index >= m_PhysicalMouseButtons.size())
            return;

        m_PhysicalMouseButtons[index] = false;
        if (!m_LatchedDownMouseButtons[index] && Engine::InputManager::IsCreated())
            Engine::InputManager::Get().SetVirtualMouseButton(button, false);
    }

    void QtInputBridge::AddMouseDelta(float dx, float dy)
    {
        if (!Engine::InputManager::IsCreated())
            return;
        EnsureVirtualInputEnabled();
        Engine::InputManager::Get().AddVirtualMouseDelta(Engine::vec2(dx, dy));
    }

    void QtInputBridge::AddMouseScroll(float dx, float dy)
    {
        if (!Engine::InputManager::IsCreated())
            return;
        EnsureVirtualInputEnabled();
        Engine::InputManager::Get().AddVirtualMouseScroll(Engine::vec2(dx, dy));
    }

    void QtInputBridge::ResetInputState()
    {
        m_PhysicalKeys.fill(false);
        m_LatchedDownKeys.fill(false);
        m_PhysicalMouseButtons.fill(false);
        m_LatchedDownMouseButtons.fill(false);
        m_ImeComposing = false;
        m_ViewportMousePosValid = false;

        if (Engine::InputManager::IsCreated())
            Engine::InputManager::Get().ClearVirtualInput();
    }

    QtInputFrameState QtInputBridge::QueryFrameState() const
    {
        QtInputFrameState state{};
        state.ImeComposing = m_ImeComposing;

        if (m_TextInputOverride.has_value())
        {
            state.TextInputFocused = *m_TextInputOverride;
        }
        else if (QApplication::instance() != nullptr)
        {
            state.TextInputFocused = IsQtTextInputWidget(QApplication::focusWidget());
        }

        if (m_ModalActiveOverride.has_value())
        {
            state.ModalOrPopupActive = *m_ModalActiveOverride;
        }
        else if (QApplication::instance() != nullptr)
        {
            state.ModalOrPopupActive =
                (QApplication::activeModalWidget() != nullptr) ||
                (QApplication::activePopupWidget() != nullptr);
        }

        return state;
    }

    bool QtInputBridge::IsViewportContextActive() const
    {
        if (!m_ViewportWidget || QApplication::instance() == nullptr)
            return false;

        const QWidget* focused = QApplication::focusWidget();
        return focused != nullptr && IsDescendantOrSelf(focused, m_ViewportWidget);
    }

    void QtInputBridge::ReleaseLatchedTaps()
    {
        const bool hasInput = Engine::InputManager::IsCreated();

        for (std::size_t i = 0; i < m_LatchedDownKeys.size(); ++i)
        {
            if (!m_LatchedDownKeys[i])
                continue;
            m_LatchedDownKeys[i] = false;
            if (!m_PhysicalKeys[i] && hasInput)
                Engine::InputManager::Get().SetVirtualKey(static_cast<Engine::EKeyCode>(i), false);
        }

        for (std::size_t i = 0; i < m_LatchedDownMouseButtons.size(); ++i)
        {
            if (!m_LatchedDownMouseButtons[i])
                continue;
            m_LatchedDownMouseButtons[i] = false;
            if (!m_PhysicalMouseButtons[i] && hasInput)
                Engine::InputManager::Get().SetVirtualMouseButton(static_cast<Engine::EMouseButton>(i), false);
        }
    }

    void QtInputBridge::FlushToInputManager(float dt)
    {
        if (!Engine::InputManager::IsCreated())
            return;

        EnsureVirtualInputEnabled();
        Engine::InputManager::Get().Update(dt);
        ReleaseLatchedTaps();
    }

    QtInputFrameState QtInputBridge::ProcessFrame(
        float dt,
        EShortcutContext activeContext,
        std::wstring_view activePanel,
        bool allowModalPreview)
    {
        FlushToInputManager(dt);
        const QtInputFrameState state = QueryFrameState();

        if (!ShortcutManager::IsCreated())
            return state;

        auto& shortcuts = ShortcutManager::Get();
        if (state.ModalOrPopupActive && allowModalPreview && !state.TextInputFocused && !state.ImeComposing)
        {
            shortcuts.ProcessModalPreviewShortcuts();
        }
        else
        {
            shortcuts.ProcessShortcuts(activeContext, state.IsShortcutSuppressed(), activePanel);
        }

        return state;
    }

    bool QtInputBridge::eventFilter(QObject* watched, QEvent* event)
    {
        if (!event)
            return false;

        switch (event->type())
        {
        case QEvent::KeyPress:
        {
            const auto* keyEvent = static_cast<const QKeyEvent*>(event);
            const bool isKeypad = (keyEvent->modifiers() & Qt::KeypadModifier) != 0;
            const auto key = TranslateQtKey(
                keyEvent->key(),
                keyEvent->nativeScanCode(),
                keyEvent->nativeVirtualKey(),
                isKeypad);
            HandleKeyPress(key, keyEvent->isAutoRepeat());
            break;
        }
        case QEvent::KeyRelease:
        {
            const auto* keyEvent = static_cast<const QKeyEvent*>(event);
            const bool isKeypad = (keyEvent->modifiers() & Qt::KeypadModifier) != 0;
            const auto key = TranslateQtKey(
                keyEvent->key(),
                keyEvent->nativeScanCode(),
                keyEvent->nativeVirtualKey(),
                isKeypad);
            HandleKeyRelease(key, keyEvent->isAutoRepeat());
            break;
        }
        case QEvent::InputMethod:
        {
            const auto* imEvent = static_cast<const QInputMethodEvent*>(event);
            m_ImeComposing = !imEvent->preeditString().isEmpty();
            break;
        }
        case QEvent::MouseButtonPress:
        {
            if (m_ViewportWidget && watched == m_ViewportWidget)
            {
                const auto* mouseEvent = static_cast<const QMouseEvent*>(event);
                m_LastViewportMouseGlobalPos = mouseEvent->globalPosition();
                m_ViewportMousePosValid = true;
                HandleMousePress(TranslateQtMouseButton(mouseEvent->button()));
            }
            break;
        }
        case QEvent::MouseButtonRelease:
        {
            const auto* mouseEvent = static_cast<const QMouseEvent*>(event);
            const auto button = TranslateQtMouseButton(mouseEvent->button());
            const auto index = static_cast<std::size_t>(button);
            if ((m_ViewportWidget && watched == m_ViewportWidget) ||
                (index < m_PhysicalMouseButtons.size() && m_PhysicalMouseButtons[index]))
            {
                HandleMouseRelease(button);
                if (m_ViewportWidget && watched == m_ViewportWidget)
                    m_ViewportMousePosValid = false;
            }
            break;
        }
        case QEvent::MouseMove:
        {
            if (m_ViewportWidget && watched == m_ViewportWidget)
            {
                const auto* mouseEvent = static_cast<const QMouseEvent*>(event);
                const QPointF globalPos = mouseEvent->globalPosition();
                if (m_ViewportMousePosValid)
                {
                    const QPointF delta = globalPos - m_LastViewportMouseGlobalPos;
                    if (delta.x() != 0.0 || delta.y() != 0.0)
                        AddMouseDelta(static_cast<float>(delta.x()), static_cast<float>(delta.y()));
                }
                m_LastViewportMouseGlobalPos = globalPos;
                m_ViewportMousePosValid = true;
            }
            break;
        }
        case QEvent::Wheel:
        {
            if (m_ViewportWidget && watched == m_ViewportWidget)
            {
                const auto* wheelEvent = static_cast<const QWheelEvent*>(event);
                const QPoint angleDelta = wheelEvent->angleDelta();
                AddMouseScroll(
                    static_cast<float>(angleDelta.x()) / 120.0f,
                    static_cast<float>(angleDelta.y()) / 120.0f);
            }
            break;
        }
        case QEvent::FocusOut:
        {
            if (m_ImeComposing)
                m_ImeComposing = false;
            break;
        }
        case QEvent::ApplicationDeactivate:
        {
            ResetInputState();
            break;
        }
        case QEvent::WindowDeactivate:
        {
            if (watched == m_InstalledTarget)
                ResetInputState();
            break;
        }
        default:
            break;
        }

        // Qt 위젯·Windows IME가 네이티브로 이벤트를 계속 소비하도록 항상 false를 반환한다.
        return false;
    }
}

#endif // BAM_ENABLE_QT_EDITOR
