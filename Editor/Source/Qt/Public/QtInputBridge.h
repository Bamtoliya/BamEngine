#pragma once

#ifdef BAM_ENABLE_QT_EDITOR

#include <QObject>
#include <QPointF>
#include <Qt>

#include "InputMap.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

class QEvent;
class QWidget;

namespace Editor
{
    enum class EShortcutContext : std::uint8_t;

    // Qt 키/마우스 이벤트를 엔진 입력 코드로 변환하는 순수 함수 (QApplication 없이 헤드리스 테스트 가능)
    [[nodiscard]] Engine::EKeyCode TranslateQtKey(
        int qtKey,
        std::uint32_t nativeScanCode = 0,
        std::uint32_t nativeVirtualKey = 0,
        bool isKeypad = false) noexcept;

    [[nodiscard]] Engine::EMouseButton TranslateQtMouseButton(Qt::MouseButton button) noexcept;

    // 텍스트 편집 위젯(한글 IME 입력 대상) 여부 판별
    [[nodiscard]] bool IsQtTextInputWidget(const QWidget* widget) noexcept;

    struct QtInputFrameState
    {
        bool TextInputFocused = false;
        bool ImeComposing = false;
        bool ModalOrPopupActive = false;

        [[nodiscard]] bool IsShortcutSuppressed() const noexcept
        {
            return TextInputFocused || ImeComposing || ModalOrPopupActive;
        }
    };

    // Qt 이벤트 루프의 키·마우스·휠·포커스·IME 상태를 Engine::InputManager 및 Editor::ShortcutManager로 중계한다.
    // AUTOMOC OFF / Q_OBJECT 미사용 정책을 따른다.
    class QtInputBridge final : public QObject
    {
    public:
        explicit QtInputBridge(QObject* parent = nullptr);
        ~QtInputBridge() override;

        void InstallOn(QObject* target);
        void Uninstall();

        void SetViewportWidget(QWidget* viewportWidget) noexcept { m_ViewportWidget = viewportWidget; }
        [[nodiscard]] QWidget* GetViewportWidget() const noexcept { return m_ViewportWidget; }

        void HandleKeyPress(Engine::EKeyCode key, bool isAutoRepeat = false);
        void HandleKeyRelease(Engine::EKeyCode key, bool isAutoRepeat = false);
        void HandleMousePress(Engine::EMouseButton button);
        void HandleMouseRelease(Engine::EMouseButton button);
        void AddMouseDelta(float dx, float dy);
        void AddMouseScroll(float dx, float dy);
        void SetImeComposing(bool composing) noexcept { m_ImeComposing = composing; }

        // 포커스 상실·창 비활성화 시 눌려 있던 가상 키/마우스 상태를 모두 해제한다.
        void ResetInputState();

        [[nodiscard]] QtInputFrameState QueryFrameState() const;
        [[nodiscard]] bool IsViewportContextActive() const;

        // 프레임 경계: InputManager::Update(dt)를 수행하고 한 프레임 내 빠른 탭의 지연 해제를 반영한다.
        void FlushToInputManager(float dt);

        // 프레임 경계 통합 실행: InputManager 갱신 후 ShortcutManager 중앙 평가까지 수행한다.
        QtInputFrameState ProcessFrame(
            float dt,
            EShortcutContext activeContext,
            std::wstring_view activePanel = {},
            bool allowModalPreview = false);

        // 헤드리스 테스트용 UI 억제 상태 오버라이드
        void SetTextInputOverride(std::optional<bool> overrideValue) noexcept { m_TextInputOverride = overrideValue; }
        void SetModalActiveOverride(std::optional<bool> overrideValue) noexcept { m_ModalActiveOverride = overrideValue; }

    protected:
        bool eventFilter(QObject* watched, QEvent* event) override;

    private:
        void EnsureVirtualInputEnabled();
        void ReleaseLatchedTaps();

    private:
        QObject* m_InstalledTarget = nullptr;
        QWidget* m_ViewportWidget = nullptr;

        std::array<bool, static_cast<std::size_t>(Engine::EKeyCode::Count)> m_PhysicalKeys{};
        std::array<bool, static_cast<std::size_t>(Engine::EKeyCode::Count)> m_LatchedDownKeys{};
        std::array<bool, static_cast<std::size_t>(Engine::EMouseButton::Count)> m_PhysicalMouseButtons{};
        std::array<bool, static_cast<std::size_t>(Engine::EMouseButton::Count)> m_LatchedDownMouseButtons{};

        bool m_ImeComposing = false;
        bool m_ViewportMousePosValid = false;
        QPointF m_LastViewportMouseGlobalPos;

        std::optional<bool> m_TextInputOverride;
        std::optional<bool> m_ModalActiveOverride;
    };
}

#endif // BAM_ENABLE_QT_EDITOR
