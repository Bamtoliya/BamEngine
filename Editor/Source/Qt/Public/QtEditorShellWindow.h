#pragma once

#ifdef BAM_ENABLE_QT_EDITOR

#include <QMainWindow>
#include <QString>

#include "QtShellTypes.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class QAction;
class QCloseEvent;
class QEvent;
class QLabel;
class QMenu;
class QResizeEvent;
class QShowEvent;
class QToolBar;
class QToolButton;
class QWidget;
class QWindow;

namespace Editor
{
    class QtConsoleDockWidget;

    // Q3 하이브리드 셸 메인 창:
    // - 네이티브 메뉴바(File/Edit/Scene/Window/Help), 툴바, 상태줄(알림·빌드·핫리로드)을 담당한다.
    // - 중앙 위젯에 기존 SDL/DX12/ImGui 호스트 창(HWND)을 임베드하고 Win32 포커스/리사이즈를 동기화한다.
    // - 메뉴는 ShortcutManager(EditorActionRegistry)에서 동적 생성하며 QAction::setShortcut()을 사용하지 않는다.
    // - AUTOMOC OFF / Q_OBJECT 미사용 정책을 따른다.
    class QtEditorShellWindow final : public QMainWindow
    {
    public:
        using CloseRequestCallback = std::function<void()>;

        explicit QtEditorShellWindow(QWidget* parent = nullptr);
        ~QtEditorShellWindow() override;

        void SetCallbacks(QtShellCallbacks callbacks);

        // 기존 SDL/DX12/ImGui 네이티브 창(HWND)을 중앙 위젯으로 임베드한다.
        bool EmbedNativeHostWindow(void* nativeHwnd);
        void DetachNativeHostWindow();

        // 임베드된 Win32 자식 HWND에 OS 키보드 포커스를 명시적으로 전달한다 (SDL WASD/단축키 수신 보장).
        void FocusNativeHostWindow();

        // ShortcutManager + QtShellCallbacks 기반으로 메뉴바·툴바·푸터를 구성한다.
        void RebuildMenusFromShortcutManager();

        // 메뉴 열림/재바인딩 시 활성 상태(CanExecute)와 단축키 힌트 문자열을 최신화한다.
        void RefreshActionStates();

        // 상태줄 좌측 텍스트 및 우측 푸터 컨트롤(알림·컴파일·핫리로드·셰이더) 상태를 갱신한다.
        void RefreshFooterStatus();

        // EditorPreferences의 UIScale·FontSize 변경에 맞춰 Qt 셸 폰트와 툴바·푸터 아이콘 크기를 일괄 조정한다.
        void ApplyUIScale(float uiScale, float baseFontSize);

        void SetStatusText(const QString& text);
        void SetCloseRequestCallback(CloseRequestCallback callback);
        void AllowForceClose(bool allow = true) noexcept { m_AllowForceClose = allow; }

        // 중앙 임베드 호스트 컨테이너의 리사이즈를 프레임 경계에서 1회 소비한다.
        bool ConsumePendingHostResize(std::uint32_t& outPixelW, std::uint32_t& outPixelH, int& outLogicalW, int& outLogicalH);
        void SyncEmbeddedHostGeometry();

        // EditorWorkspace 영속화용 Base64 직렬화/복원
        void SaveLayoutState(std::string& outGeometryBase64, std::string& outStateBase64) const;
        bool RestoreLayoutState(const std::string& geometryBase64, const std::string& stateBase64);

        [[nodiscard]] const std::vector<std::pair<std::string, QAction*>>& GetBoundActions() const noexcept
        {
            return m_BoundActions;
        }
        [[nodiscard]] bool HasEmbeddedHost() const noexcept { return m_HostContainer != nullptr; }
        [[nodiscard]] bool HasFooterControls() const noexcept { return m_NotificationBtn != nullptr; }
        [[nodiscard]] QtConsoleDockWidget* GetConsoleDock() const noexcept { return m_ConsoleDock; }

    protected:
        void closeEvent(QCloseEvent* event) override;
        void resizeEvent(QResizeEvent* event) override;
        void showEvent(QShowEvent* event) override;
        void changeEvent(QEvent* event) override;
        bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override;
        bool eventFilter(QObject* watched, QEvent* event) override;

    private:
        static QString ResolveLocalizedText(const std::string& key, const char* fallback = nullptr);
        static QString FormatActionLabel(const std::string& actionId, const std::string& displayNameKey);
        void AddShortcutAction(QMenu* menu, const std::string& actionId, const std::string& fallbackLabelKey = {});
        void BuildToolbar();
        void BuildTitleBarCorners();
        void RefreshTitleBarCorners();
        void BuildFooterControls();
        void RefreshFooterLabels();
        void RefreshFooterIcons(bool compilingModule);
        void PopulatePanelsSubmenu(QMenu* panelsMenu);

    private:
        QtShellCallbacks m_Callbacks;

        void* m_NativeHostHwnd = nullptr;
        QWindow* m_ForeignHostWindow = nullptr;
        QWidget* m_HostContainer = nullptr;
        QToolBar* m_MainToolBar = nullptr;
        QtConsoleDockWidget* m_ConsoleDock = nullptr;

        QWidget* m_BrandWidget = nullptr;
        QLabel* m_BrandIconLabel = nullptr;
        QLabel* m_BrandTextLabel = nullptr;
        QWidget* m_WindowControlsWidget = nullptr;
        QToolButton* m_MinimizeBtn = nullptr;
        QToolButton* m_MaximizeBtn = nullptr;
        QToolButton* m_CloseBtn = nullptr;
        bool m_DwmFrameInitialized = false;
        bool m_IsDestroying = false;

        QLabel* m_StatusSummaryLabel = nullptr;
        QToolButton* m_NotificationBtn = nullptr;
        QToolButton* m_CompileBtn = nullptr;
        QToolButton* m_AutoCompileBtn = nullptr;
        QToolButton* m_ReloadBtn = nullptr;
        QToolButton* m_AutoReloadBtn = nullptr;
        QToolButton* m_ShaderReloadBtn = nullptr;

        QMenu* m_PanelsMenu = nullptr;
        QAction* m_LangKoreanAction = nullptr;
        QAction* m_LangEnglishAction = nullptr;

        std::uint32_t m_LastHostPixelW = 0;
        std::uint32_t m_LastHostPixelH = 0;
        std::uint32_t m_PendingHostPixelW = 0;
        std::uint32_t m_PendingHostPixelH = 0;
        int m_PendingHostLogicalW = 0;
        int m_PendingHostLogicalH = 0;
        bool m_HostResizePending = false;

        float m_AppliedUIScale = 1.0f;
        float m_AppliedFontSize = 18.0f;
        int m_ToolbarIconPx = 17;
        int m_FooterIconPx = 18;
        bool m_LastCompilingState = false;

        std::vector<std::pair<std::string, QAction*>> m_BoundActions;
        std::vector<std::pair<std::string, QAction*>> m_ToolbarBoundActions;
        std::vector<QMenu*> m_ManagedMenus;

        bool m_AllowForceClose = false;
    };
}

#endif // BAM_ENABLE_QT_EDITOR
