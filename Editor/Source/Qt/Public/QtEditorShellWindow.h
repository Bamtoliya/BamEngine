#pragma once

#ifdef BAM_ENABLE_QT_EDITOR

#include <QMainWindow>
#include <QString>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

class QAction;
class QCloseEvent;
class QMenu;
class QToolBar;
class QWidget;
class QWindow;

namespace Editor
{
    // Q3 하이브리드 셸 메인 창:
    // - 네이티브 메뉴바, 툴바, 상태줄, 도킹 프레임을 담당한다.
    // - 중앙 위젯에 기존 SDL/DX12/ImGui 호스트 창(HWND)을 임베드한다.
    // - 메뉴는 ShortcutManager(EditorActionRegistry)에서 동적 생성하며 QAction::setShortcut()을 사용하지 않는다.
    // - AUTOMOC OFF / Q_OBJECT 미사용 정책을 따른다.
    class QtEditorShellWindow final : public QMainWindow
    {
    public:
        using CloseRequestCallback = std::function<void()>;

        explicit QtEditorShellWindow(QWidget* parent = nullptr);
        ~QtEditorShellWindow() override;

        // 기존 SDL/DX12/ImGui 네이티브 창(HWND)을 중앙 위젯으로 임베드한다.
        bool EmbedNativeHostWindow(void* nativeHwnd);
        void DetachNativeHostWindow();

        // ShortcutManager에 등록된 액션들로 메뉴바와 툴바를 구성한다.
        void RebuildMenusFromShortcutManager();

        // 메뉴 열림/재바인딩 시 활성 상태(CanExecute)와 단축키 힌트 문자열을 최신화한다.
        void RefreshActionStates();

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

    protected:
        void closeEvent(QCloseEvent* event) override;
        void resizeEvent(QResizeEvent* event) override;
        void showEvent(QShowEvent* event) override;
        bool eventFilter(QObject* watched, QEvent* event) override;

    private:
        struct MenuCategorySpec
        {
            const char* CategoryKey;
            const char* FallbackTitle;
        };

        static QString ResolveLocalizedText(const std::string& key, const char* fallback = nullptr);
        static QString FormatActionLabel(const std::string& actionId, const std::string& displayNameKey);
        void BuildToolbar();

    private:
        void* m_NativeHostHwnd = nullptr;
        QWindow* m_ForeignHostWindow = nullptr;
        QWidget* m_HostContainer = nullptr;
        QToolBar* m_MainToolBar = nullptr;

        std::uint32_t m_LastHostPixelW = 0;
        std::uint32_t m_LastHostPixelH = 0;
        std::uint32_t m_PendingHostPixelW = 0;
        std::uint32_t m_PendingHostPixelH = 0;
        int m_PendingHostLogicalW = 0;
        int m_PendingHostLogicalH = 0;
        bool m_HostResizePending = false;

        std::vector<std::pair<std::string, QAction*>> m_BoundActions;
        std::vector<QMenu*> m_ManagedMenus;

        CloseRequestCallback m_CloseRequestCallback;
        bool m_AllowForceClose = false;
    };
}

#endif // BAM_ENABLE_QT_EDITOR
