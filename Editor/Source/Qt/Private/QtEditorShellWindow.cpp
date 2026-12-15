#ifdef BAM_ENABLE_QT_EDITOR

#include "QtEditorShellWindow.h"

#include <QAction>
#include <QByteArray>
#include <QCloseEvent>
#include <QEvent>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStatusBar>
#include <QToolBar>
#include <QWidget>
#include <QWindow>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

// Qt6 헤더 파싱 완료 후 엔진/에디터 헤더를 include해 Debug 매크로(#define new DBG_NEW) 충돌을 방지한다.
#include "LocalizationManager.h"
#include "ShortcutManager.h"
#undef new

#include <algorithm>
#include <cmath>
#include <map>
#include <string_view>

namespace Editor
{
    namespace
    {
        // 메뉴바에 우선 배치할 주요 카테고리 순서
        constexpr const char* kPrimaryCategoryOrder[] = {
            "EditorMenu.File",
            "Viewport.Scene",
            "EditorMenu.Edit",
            "Shortcuts.CategoryEditor",
        };

        constexpr const char* kToolbarActionIds[] = {
            "File.NewScene",
            "File.SaveScene",
            "Edit.Undo",
            "Edit.Redo",
        };

        int GetCategorySortRank(const std::string& categoryKey)
        {
            for (int i = 0; i < static_cast<int>(std::size(kPrimaryCategoryOrder)); ++i)
            {
                if (categoryKey == kPrimaryCategoryOrder[i])
                    return i;
            }
            return 100;
        }
    }

    QtEditorShellWindow::QtEditorShellWindow(QWidget* parent)
        : QMainWindow(parent)
    {
        setObjectName(QStringLiteral("BamEditorShellMainWindow"));
        setDockNestingEnabled(true);
        setAttribute(Qt::WA_DeleteOnClose, false);
        setMinimumSize(640, 400);

        auto* placeholder = new QLabel(
            ResolveLocalizedText("QtEditor.ViewportPending", "BamEngine ImGui / DX12 Host"),
            this);
        placeholder->setAlignment(Qt::AlignCenter);
        setCentralWidget(placeholder);

        statusBar()->showMessage(ResolveLocalizedText("QtEditor.Ready", "BamEngine Qt6 Hybrid Shell Ready"));
    }

    QtEditorShellWindow::~QtEditorShellWindow()
    {
        DetachNativeHostWindow();
    }

    QString QtEditorShellWindow::ResolveLocalizedText(const std::string& key, const char* fallback)
    {
        if (!key.empty() && Engine::LocalizationManager::IsCreated())
        {
            const std::string localized = Engine::LocalizationManager::Get().GetText(key);
            if (!localized.empty())
                return QString::fromUtf8(localized.c_str(), static_cast<qsizetype>(localized.size()));
        }
        if (fallback && fallback[0] != '\0')
            return QString::fromUtf8(fallback);
        return QString::fromUtf8(key.c_str(), static_cast<qsizetype>(key.size()));
    }

    QString QtEditorShellWindow::FormatActionLabel(const std::string& actionId, const std::string& displayNameKey)
    {
        const QString baseLabel = ResolveLocalizedText(
            displayNameKey.empty() ? actionId : displayNameKey,
            actionId.c_str());

        if (!ShortcutManager::IsCreated())
            return baseLabel;

        const char* hint = ShortcutManager::Get().GetShortcutHint(actionId);
        if (!hint || hint[0] == '\0')
            return baseLabel;

        return QStringLiteral("%1\t%2").arg(baseLabel, QString::fromUtf8(hint));
    }

    bool QtEditorShellWindow::EmbedNativeHostWindow(void* nativeHwnd)
    {
        if (!nativeHwnd)
            return false;

        DetachNativeHostWindow();

#ifdef _WIN32
        // SDL 최상위 팝업/보더리스 스타일을 제거하고 Win32 자식 창 스타일로 정규화한다.
        HWND hwnd = static_cast<HWND>(nativeHwnd);
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        style &= ~(WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU);
        style |= (WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
        SetWindowLongPtrW(hwnd, GWL_STYLE, style);
#endif

        QWindow* foreign = QWindow::fromWinId(reinterpret_cast<WId>(nativeHwnd));
        if (!foreign)
            return false;

        QWidget* container = QWidget::createWindowContainer(foreign, this);
        if (!container)
            return false;

        container->setObjectName(QStringLiteral("BamImGuiHostContainer"));
        container->setFocusPolicy(Qt::StrongFocus);
        container->setMinimumSize(320, 200);
        container->installEventFilter(this);

        m_NativeHostHwnd = nativeHwnd;
        m_ForeignHostWindow = foreign;
        m_HostContainer = container;
        setCentralWidget(container);
        SyncEmbeddedHostGeometry();
        return true;
    }

    void QtEditorShellWindow::DetachNativeHostWindow()
    {
        if (m_HostContainer)
            m_HostContainer->removeEventFilter(this);

        if (m_ForeignHostWindow)
        {
            // SDL_Window가 자체 수명을 가지므로 컨테이너 제거 전에 부모만 분리해 이중 파괴를 방지한다.
            m_ForeignHostWindow->setParent(nullptr);
            m_ForeignHostWindow = nullptr;
        }
        m_HostContainer = nullptr;
        m_NativeHostHwnd = nullptr;
        m_HostResizePending = false;
    }

    void QtEditorShellWindow::SyncEmbeddedHostGeometry()
    {
        if (!m_HostContainer || !m_NativeHostHwnd)
            return;

        const int logicalW = std::max(1, m_HostContainer->width());
        const int logicalH = std::max(1, m_HostContainer->height());
        const double dpr = std::max(1.0, m_HostContainer->devicePixelRatioF());
        const auto pixelW = static_cast<std::uint32_t>(std::max<long>(1L, std::lround(logicalW * dpr)));
        const auto pixelH = static_cast<std::uint32_t>(std::max<long>(1L, std::lround(logicalH * dpr)));

#ifdef _WIN32
        HWND hwnd = static_cast<HWND>(m_NativeHostHwnd);
        MoveWindow(hwnd, 0, 0, static_cast<int>(pixelW), static_cast<int>(pixelH), TRUE);
#endif

        if (pixelW != m_LastHostPixelW || pixelH != m_LastHostPixelH)
        {
            m_PendingHostPixelW = pixelW;
            m_PendingHostPixelH = pixelH;
            m_PendingHostLogicalW = logicalW;
            m_PendingHostLogicalH = logicalH;
            m_HostResizePending = true;
        }
    }

    bool QtEditorShellWindow::ConsumePendingHostResize(
        std::uint32_t& outPixelW,
        std::uint32_t& outPixelH,
        int& outLogicalW,
        int& outLogicalH)
    {
        if (!m_HostResizePending)
            return false;

        m_HostResizePending = false;
        m_LastHostPixelW = m_PendingHostPixelW;
        m_LastHostPixelH = m_PendingHostPixelH;
        outPixelW = m_PendingHostPixelW;
        outPixelH = m_PendingHostPixelH;
        outLogicalW = m_PendingHostLogicalW;
        outLogicalH = m_PendingHostLogicalH;
        return outPixelW > 0 && outPixelH > 0;
    }

    void QtEditorShellWindow::RebuildMenusFromShortcutManager()
    {
        menuBar()->clear();
        m_BoundActions.clear();
        m_ManagedMenus.clear();

        if (!ShortcutManager::IsCreated())
            return;

        const auto& actions = ShortcutManager::Get().GetActions();

        // 카테고리별 액션 수집 (전역 + 주요 에디터 메뉴 중심)
        std::map<std::string, std::vector<const EditorAction*>> grouped;
        for (const auto& [id, action] : actions)
        {
            if (action.Context != EShortcutContext::Global && action.Context != EShortcutContext::Viewport)
                continue;

            const std::string categoryKey = action.CategoryKey.empty()
                ? std::string("Shortcuts.CategoryEditor")
                : action.CategoryKey;
            grouped[categoryKey].push_back(&action);
        }

        std::vector<std::string> sortedCategories;
        sortedCategories.reserve(grouped.size());
        for (const auto& [cat, _] : grouped)
            sortedCategories.push_back(cat);

        std::sort(sortedCategories.begin(), sortedCategories.end(), [](const std::string& a, const std::string& b)
        {
            const int rankA = GetCategorySortRank(a);
            const int rankB = GetCategorySortRank(b);
            if (rankA != rankB)
                return rankA < rankB;
            return a < b;
        });

        for (const std::string& categoryKey : sortedCategories)
        {
            auto& items = grouped[categoryKey];
            std::sort(items.begin(), items.end(), [](const EditorAction* a, const EditorAction* b)
            {
                return a->Id < b->Id;
            });

            QMenu* menu = menuBar()->addMenu(ResolveLocalizedText(categoryKey, categoryKey.c_str()));
            m_ManagedMenus.push_back(menu);

            QObject::connect(menu, &QMenu::aboutToShow, this, [this]() { RefreshActionStates(); });

            for (const EditorAction* action : items)
            {
                // QAction::setShortcut()은 절대 호출하지 않는다 (ShortcutManager 중앙 평가 원칙).
                QAction* qtAction = menu->addAction(FormatActionLabel(action->Id, action->DisplayNameKey));
                const std::string actionId = action->Id;
                QObject::connect(qtAction, &QAction::triggered, this, [actionId]()
                {
                    if (ShortcutManager::IsCreated())
                        ShortcutManager::Get().ExecuteAction(actionId);
                });
                m_BoundActions.emplace_back(actionId, qtAction);
            }
        }

        BuildToolbar();
        RefreshActionStates();
    }

    void QtEditorShellWindow::BuildToolbar()
    {
        if (m_MainToolBar)
        {
            removeToolBar(m_MainToolBar);
            m_MainToolBar->deleteLater();
            m_MainToolBar = nullptr;
        }

        if (!ShortcutManager::IsCreated())
            return;

        m_MainToolBar = addToolBar(ResolveLocalizedText("EditorMenu.Toolbar", "Toolbar"));
        m_MainToolBar->setObjectName(QStringLiteral("BamEditorMainToolBar"));
        m_MainToolBar->setMovable(true);

        auto& shortcuts = ShortcutManager::Get();
        for (const char* id : kToolbarActionIds)
        {
            const EditorAction* action = shortcuts.FindAction(id);
            if (!action)
                continue;

            QAction* toolAction = m_MainToolBar->addAction(
                ResolveLocalizedText(action->DisplayNameKey.empty() ? action->Id : action->DisplayNameKey, id));
            const char* hint = shortcuts.GetShortcutHint(id);
            if (hint && hint[0] != '\0')
                toolAction->setToolTip(QStringLiteral("%1 (%2)").arg(toolAction->text(), QString::fromUtf8(hint)));

            const std::string actionId = action->Id;
            QObject::connect(toolAction, &QAction::triggered, this, [actionId]()
            {
                if (ShortcutManager::IsCreated())
                    ShortcutManager::Get().ExecuteAction(actionId);
            });
            m_BoundActions.emplace_back(actionId, toolAction);
        }
    }

    void QtEditorShellWindow::RefreshActionStates()
    {
        if (!ShortcutManager::IsCreated())
            return;

        auto& shortcuts = ShortcutManager::Get();
        for (const auto& [actionId, qtAction] : m_BoundActions)
        {
            if (!qtAction)
                continue;

            const EditorAction* action = shortcuts.FindAction(actionId);
            if (!action)
            {
                qtAction->setEnabled(false);
                continue;
            }

            qtAction->setEnabled(shortcuts.CanExecuteAction(actionId));

            // 툴바 버튼은 순수 라벨+툴팁, 메뉴 항목은 라벨+\t힌트 유지
            if (m_MainToolBar && qtAction->associatedObjects().contains(m_MainToolBar))
            {
                const QString baseLabel = ResolveLocalizedText(
                    action->DisplayNameKey.empty() ? action->Id : action->DisplayNameKey,
                    action->Id.c_str());
                qtAction->setText(baseLabel);
                const char* hint = shortcuts.GetShortcutHint(actionId);
                qtAction->setToolTip(hint && hint[0] != '\0'
                    ? QStringLiteral("%1 (%2)").arg(baseLabel, QString::fromUtf8(hint))
                    : baseLabel);
            }
            else
            {
                qtAction->setText(FormatActionLabel(actionId, action->DisplayNameKey));
            }
        }
    }

    void QtEditorShellWindow::SetStatusText(const QString& text)
    {
        if (statusBar())
            statusBar()->showMessage(text);
    }

    void QtEditorShellWindow::SetCloseRequestCallback(CloseRequestCallback callback)
    {
        m_CloseRequestCallback = std::move(callback);
    }

    void QtEditorShellWindow::SaveLayoutState(std::string& outGeometryBase64, std::string& outStateBase64) const
    {
        const QByteArray geom = saveGeometry().toBase64();
        const QByteArray state = saveState().toBase64();
        outGeometryBase64.assign(geom.constData(), static_cast<std::size_t>(geom.size()));
        outStateBase64.assign(state.constData(), static_cast<std::size_t>(state.size()));
    }

    bool QtEditorShellWindow::RestoreLayoutState(const std::string& geometryBase64, const std::string& stateBase64)
    {
        bool restoredAny = false;
        if (!geometryBase64.empty())
        {
            const QByteArray rawGeom = QByteArray::fromBase64(
                QByteArray::fromRawData(geometryBase64.data(), static_cast<qsizetype>(geometryBase64.size())));
            if (!rawGeom.isEmpty() && restoreGeometry(rawGeom))
                restoredAny = true;
        }
        if (!stateBase64.empty())
        {
            const QByteArray rawState = QByteArray::fromBase64(
                QByteArray::fromRawData(stateBase64.data(), static_cast<qsizetype>(stateBase64.size())));
            if (!rawState.isEmpty() && restoreState(rawState))
                restoredAny = true;
        }
        return restoredAny;
    }

    void QtEditorShellWindow::closeEvent(QCloseEvent* event)
    {
        if (!m_AllowForceClose && m_CloseRequestCallback)
        {
            event->ignore();
            m_CloseRequestCallback();
            return;
        }

        DetachNativeHostWindow();
        QMainWindow::closeEvent(event);
    }

    void QtEditorShellWindow::resizeEvent(QResizeEvent* event)
    {
        QMainWindow::resizeEvent(event);
        SyncEmbeddedHostGeometry();
    }

    void QtEditorShellWindow::showEvent(QShowEvent* event)
    {
        QMainWindow::showEvent(event);
        SyncEmbeddedHostGeometry();
    }

    bool QtEditorShellWindow::eventFilter(QObject* watched, QEvent* event)
    {
        if (watched == m_HostContainer && event &&
            (event->type() == QEvent::Resize || event->type() == QEvent::Show))
        {
            SyncEmbeddedHostGeometry();
        }
        return QMainWindow::eventFilter(watched, event);
    }
}

#endif // BAM_ENABLE_QT_EDITOR
