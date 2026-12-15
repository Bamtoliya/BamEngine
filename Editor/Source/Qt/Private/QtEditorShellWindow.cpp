#ifdef BAM_ENABLE_QT_EDITOR

#include "QtEditorShellWindow.h"
#include "QtConsoleDockWidget.h"
#include "QtIconProvider.h"

#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QCloseEvent>
#include <QCursor>
#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QResizeEvent>
#include <QShowEvent>
#include <QStatusBar>
#include <QToolBar>
#include <QToolButton>
#include <QWidget>
#include <QWindow>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <windowsx.h>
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
        constexpr const char* kToolbarActionIds[] = {
            "File.NewScene",
            "File.SaveScene",
            "Edit.Undo",
            "Edit.Redo",
            "Editor.CommandPalette",
        };

        const char* GetToolbarFaGlyph(std::string_view actionId)
        {
            if (actionId == "File.NewScene")         return ICON_FA_FILE;
            if (actionId == "File.SaveScene")        return ICON_FA_FLOPPY_DISK;
            if (actionId == "Edit.Undo")             return ICON_FA_ROTATE_LEFT;
            if (actionId == "Edit.Redo")             return ICON_FA_ROTATE_RIGHT;
            if (actionId == "Editor.CommandPalette") return ICON_FA_MAGNIFYING_GLASS;
            return nullptr;
        }

        QToolButton* CreateFooterButton(QWidget* parent, const QString& fallbackText, const char* faGlyph, int iconPx, bool checkable = false)
        {
            auto* btn = new QToolButton(parent);
            btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
            btn->setCheckable(checkable);
            btn->setAutoRaise(true);
            btn->setFocusPolicy(Qt::NoFocus);
            btn->setMinimumSize(iconPx + 10, iconPx + 8);
            btn->setIconSize(QSize(iconPx + 2, iconPx + 2));
            btn->setStyleSheet(QStringLiteral(
                "QToolButton { padding: 2px 5px; border-radius: 3px; color: #F0F0F5; }"
                "QToolButton:hover { background-color: rgba(255, 255, 255, 28); }"
                "QToolButton:checked { background-color: rgba(56, 128, 214, 150); }"));

            const QIcon icon = QtIconProvider::MakeFaIcon(faGlyph, iconPx, QColor(242, 242, 248), QColor(110, 205, 255), QColor(120, 120, 128));
            if (!icon.isNull())
            {
                btn->setIcon(icon);
                btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
            }
            else
            {
                btn->setText(fallbackText);
                btn->setToolButtonStyle(Qt::ToolButtonTextOnly);
            }
            return btn;
        }
        QToolButton* CreateTitleBarButton(QWidget* parent, const char* faGlyph, int iconPx, bool isCloseButton = false)
        {
            auto* btn = new QToolButton(parent);
            btn->setAttribute(Qt::WA_AlwaysShowToolTips, true);
            btn->setAutoRaise(true);
            btn->setFocusPolicy(Qt::NoFocus);
            btn->setMinimumSize(iconPx + 18, iconPx + 10);
            btn->setIconSize(QSize(iconPx, iconPx));
            if (isCloseButton)
            {
                btn->setStyleSheet(QStringLiteral(
                    "QToolButton { border: none; padding: 3px 9px; border-radius: 0px; }"
                    "QToolButton:hover { background-color: #E81123; }"
                    "QToolButton:pressed { background-color: #B80D1B; }"));
            }
            else
            {
                btn->setStyleSheet(QStringLiteral(
                    "QToolButton { border: none; padding: 3px 9px; border-radius: 0px; }"
                    "QToolButton:hover { background-color: rgba(255, 255, 255, 28); }"
                    "QToolButton:pressed { background-color: rgba(255, 255, 255, 45); }"));
            }

            const QIcon icon = QtIconProvider::MakeFaIcon(faGlyph, iconPx, QColor(232, 232, 238), QColor(255, 255, 255), QColor(120, 120, 128));
            if (!icon.isNull())
                btn->setIcon(icon);
            return btn;
        }

        void EnableDwmFramelessShadow(void* hwndPtr)
        {
#ifdef _WIN32
            if (!hwndPtr)
                return;
            struct DwmMargins { int cxLeftWidth; int cxRightWidth; int cyTopHeight; int cyBottomHeight; };
            using DwmExtendFrameFn = HRESULT(WINAPI*)(HWND, const DwmMargins*);
            if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll"))
            {
                if (auto fn = reinterpret_cast<DwmExtendFrameFn>(GetProcAddress(dwm, "DwmExtendFrameIntoClientArea")))
                {
                    const DwmMargins margins{ 0, 0, 1, 0 };
                    fn(static_cast<HWND>(hwndPtr), &margins);
                }
            }
#else
            (void)hwndPtr;
#endif
        }
    }

    QtEditorShellWindow::QtEditorShellWindow(QWidget* parent)
        : QMainWindow(parent)
    {
        setObjectName(QStringLiteral("BamEditorShellMainWindow"));
        setDockNestingEnabled(true);
        setAttribute(Qt::WA_DeleteOnClose, false);
        setAttribute(Qt::WA_AlwaysShowToolTips, true);
        setMinimumSize(640, 400);

        auto* placeholder = new QLabel(
            ResolveLocalizedText("QtEditor.ViewportPending", "BamEngine ImGui / DX12 Host"),
            this);
        placeholder->setAlignment(Qt::AlignCenter);
        setCentralWidget(placeholder);

        BuildTitleBarCorners();
        BuildFooterControls();

        m_ConsoleDock = new QtConsoleDockWidget(this);
        addDockWidget(Qt::BottomDockWidgetArea, m_ConsoleDock);
    }

    QtEditorShellWindow::~QtEditorShellWindow()
    {
        m_IsDestroying = true;
        DetachNativeHostWindow();
    }

    void QtEditorShellWindow::SetCallbacks(QtShellCallbacks callbacks)
    {
        m_Callbacks = std::move(callbacks);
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

    void QtEditorShellWindow::FocusNativeHostWindow()
    {
        if (!m_NativeHostHwnd)
            return;

        // Qt 메뉴 팝업이나 모달 대화상자가 열려 있을 때는 포커스를 빼앗지 않는다.
        if (QApplication::activePopupWidget() != nullptr || QApplication::activeModalWidget() != nullptr)
            return;

#ifdef _WIN32
        HWND hwnd = static_cast<HWND>(m_NativeHostHwnd);
        if (IsWindow(hwnd) && GetFocus() != hwnd)
            SetFocus(hwnd);
#endif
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

    void QtEditorShellWindow::AddShortcutAction(QMenu* menu, const std::string& actionId, const std::string& fallbackLabelKey)
    {
        if (!menu || !ShortcutManager::IsCreated())
            return;

        const EditorAction* action = ShortcutManager::Get().FindAction(actionId);
        if (!action)
            return;

        const std::string& labelKey = action->DisplayNameKey.empty() ? fallbackLabelKey : action->DisplayNameKey;
        // QAction::setShortcut()은 절대 호출하지 않는다 (ShortcutManager 중앙 평가 원칙).
        QAction* qtAction = menu->addAction(FormatActionLabel(action->Id, labelKey));
        QObject::connect(qtAction, &QAction::triggered, this, [this, actionId]()
        {
            if (ShortcutManager::IsCreated())
                ShortcutManager::Get().ExecuteAction(actionId);
            FocusNativeHostWindow();
        });
        m_BoundActions.emplace_back(actionId, qtAction);
    }

    void QtEditorShellWindow::RebuildMenusFromShortcutManager()
    {
        menuBar()->clear();
        m_BoundActions.clear();
        m_ManagedMenus.clear();
        m_PanelsMenu = nullptr;
        m_LangKoreanAction = nullptr;
        m_LangEnglishAction = nullptr;

        auto registerMenu = [this](const char* locKey, const char* fallback) -> QMenu*
        {
            QMenu* menu = menuBar()->addMenu(ResolveLocalizedText(locKey, fallback));
            m_ManagedMenus.push_back(menu);
            QObject::connect(menu, &QMenu::aboutToShow, this, [this]() { RefreshActionStates(); });
            QObject::connect(menu, &QMenu::aboutToHide, this, [this]() { FocusNativeHostWindow(); });
            return menu;
        };

        // ── 1. File (파일) ──
        QMenu* fileMenu = registerMenu("EditorMenu.File", "File");
        AddShortcutAction(fileMenu, "Project.OpenHub", "ProjectHub.Title");
        if (m_Callbacks.OnImportAsset)
        {
            QAction* importAct = fileMenu->addAction(ResolveLocalizedText("Action.File.ImportAsset", "Import Asset..."));
            QObject::connect(importAct, &QAction::triggered, this, [this]()
            {
                if (m_Callbacks.OnImportAsset) m_Callbacks.OnImportAsset();
                FocusNativeHostWindow();
            });
        }
        if (m_Callbacks.OnLoadResourceFile)
        {
            QAction* loadResAct = fileMenu->addAction(ResolveLocalizedText("ResourceEditor.LoadResource", "Load Resource"));
            QObject::connect(loadResAct, &QAction::triggered, this, [this]()
            {
                if (m_Callbacks.OnLoadResourceFile) m_Callbacks.OnLoadResourceFile();
                FocusNativeHostWindow();
            });
        }
        fileMenu->addSeparator();
        AddShortcutAction(fileMenu, "File.NewScene", "Action.File.NewScene");
        AddShortcutAction(fileMenu, "File.SaveScene", "Action.File.SaveScene");
        AddShortcutAction(fileMenu, "File.SaveSceneAs", "EditorDocument.SaveAs");
        AddShortcutAction(fileMenu, "File.LoadScene", "Action.File.LoadScene");
        fileMenu->addSeparator();
        QAction* exitAct = fileMenu->addAction(ResolveLocalizedText("Action.File.Exit", "Exit"));
        QObject::connect(exitAct, &QAction::triggered, this, [this]() { close(); });

        // ── 2. Edit (편집) ──
        QMenu* editMenu = registerMenu("EditorMenu.Edit", "Edit");
        AddShortcutAction(editMenu, "Edit.Undo", "EditorCommon.Undo");
        AddShortcutAction(editMenu, "Edit.Redo", "EditorCommon.Redo");
        editMenu->addSeparator();
        AddShortcutAction(editMenu, "Edit.Copy", "EditorCommon.Copy");
        AddShortcutAction(editMenu, "Edit.Paste", "EditorCommon.Paste");
        AddShortcutAction(editMenu, "Edit.PasteAsChild", "Action.Edit.PasteAsChild");
        AddShortcutAction(editMenu, "Edit.Duplicate", "EditorCommon.Duplicate");
        AddShortcutAction(editMenu, "Edit.Delete", "EditorCommon.Delete");
        AddShortcutAction(editMenu, "Edit.Deselect", "Action.Edit.Deselect");
        editMenu->addSeparator();
        AddShortcutAction(editMenu, "Editor.CommandPalette", "Action.Editor.CommandPalette");
        if (m_Callbacks.OnOpenShortcutSettings)
        {
            QAction* shortcutAct = editMenu->addAction(ResolveLocalizedText("Settings.CategoryShortcuts", "Shortcuts"));
            QObject::connect(shortcutAct, &QAction::triggered, this, [this]()
            {
                if (m_Callbacks.OnOpenShortcutSettings) m_Callbacks.OnOpenShortcutSettings();
                FocusNativeHostWindow();
            });
        }
        if (m_Callbacks.OnOpenPluginManager)
        {
            QAction* pluginAct = editMenu->addAction(ResolveLocalizedText("EditorMenu.Plugins", "Plugins"));
            QObject::connect(pluginAct, &QAction::triggered, this, [this]()
            {
                if (m_Callbacks.OnOpenPluginManager) m_Callbacks.OnOpenPluginManager();
                FocusNativeHostWindow();
            });
        }

        // ── 3. Scene (씬) ──
        QMenu* sceneMenu = registerMenu("Viewport.Scene", "Scene");
        AddShortcutAction(sceneMenu, "File.NewScene", "Action.File.NewScene");
        AddShortcutAction(sceneMenu, "File.SaveScene", "Action.File.SaveScene");
        AddShortcutAction(sceneMenu, "File.SaveSceneAs", "EditorDocument.SaveAs");
        AddShortcutAction(sceneMenu, "File.LoadScene", "Action.File.LoadScene");
        sceneMenu->addSeparator();
        AddShortcutAction(sceneMenu, "File.CloseScene", "Action.File.CloseScene");

        // ── 4. Window (창: 그래픽 설정 + 레이아웃 프리셋 4종 + 패널 토글) ──
        QMenu* windowMenu = registerMenu("EditorMenu.Window", "Window");
        if (m_Callbacks.OnOpenGraphicSettings)
        {
            QAction* graphicAct = windowMenu->addAction(ResolveLocalizedText("Settings.CategoryGraphic", "Graphics Settings"));
            QObject::connect(graphicAct, &QAction::triggered, this, [this]()
            {
                if (m_Callbacks.OnOpenGraphicSettings) m_Callbacks.OnOpenGraphicSettings();
                FocusNativeHostWindow();
            });
            windowMenu->addSeparator();
        }

        QMenu* layoutMenu = windowMenu->addMenu(ResolveLocalizedText("ToolBar.Layouts", "Layouts"));
        AddShortcutAction(layoutMenu, "Layout.Preset.Default", "Action.Layout.Preset.Default");
        AddShortcutAction(layoutMenu, "Layout.Preset.TwoD", "Action.Layout.Preset.TwoD");
        AddShortcutAction(layoutMenu, "Layout.Preset.WideViewport", "Action.Layout.Preset.WideViewport");
        AddShortcutAction(layoutMenu, "Layout.Preset.ScriptingGraph", "Action.Layout.Preset.ScriptingGraph");

        m_PanelsMenu = windowMenu->addMenu(ResolveLocalizedText("ToolBar.Panels", "Panels"));
        QObject::connect(m_PanelsMenu, &QMenu::aboutToShow, this, [this]()
        {
            if (m_PanelsMenu)
                PopulatePanelsSubmenu(m_PanelsMenu);
        });

        // ── 5. Help (도움말: 언어 전환) ──
        QMenu* helpMenu = registerMenu("EditorMenu.Help", "Help");
        QMenu* langMenu = helpMenu->addMenu(ResolveLocalizedText("Settings.Language", "Language"));
        m_LangKoreanAction = langMenu->addAction(ResolveLocalizedText("Settings.LanguageKorean", "Korean"));
        m_LangKoreanAction->setCheckable(true);
        QObject::connect(m_LangKoreanAction, &QAction::triggered, this, [this]()
        {
            if (m_Callbacks.OnChangeLanguage) m_Callbacks.OnChangeLanguage("Korean");
            RebuildMenusFromShortcutManager();
            FocusNativeHostWindow();
        });
        m_LangEnglishAction = langMenu->addAction(ResolveLocalizedText("Settings.LanguageEnglish", "English"));
        m_LangEnglishAction->setCheckable(true);
        QObject::connect(m_LangEnglishAction, &QAction::triggered, this, [this]()
        {
            if (m_Callbacks.OnChangeLanguage) m_Callbacks.OnChangeLanguage("English");
            RebuildMenusFromShortcutManager();
            FocusNativeHostWindow();
        });

        BuildToolbar();
        RefreshTitleBarCorners();
        RefreshActionStates();
        RefreshFooterLabels();
        if (m_ConsoleDock)
            m_ConsoleDock->RefreshLocalizedTexts();
        RefreshFooterStatus();
    }

    void QtEditorShellWindow::BuildTitleBarCorners()
    {
        QMenuBar* mb = menuBar();
        if (!mb)
            return;

        mb->setStyleSheet(QStringLiteral(
            "QMenuBar { background-color: #242426; color: #EBEBF0; border-bottom: 1px solid #3A3A40; padding: 2px 0px; }"
            "QMenuBar::item { background: transparent; padding: 4px 10px; border-radius: 3px; }"
            "QMenuBar::item:selected { background-color: rgba(255, 255, 255, 24); }"
            "QMenuBar::item:pressed { background-color: rgba(56, 128, 214, 150); }"));

        // ── 좌측 코너: BamEngine 로고 ──
        m_BrandWidget = new QWidget(mb);
        m_BrandWidget->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        auto* brandLayout = new QHBoxLayout(m_BrandWidget);
        brandLayout->setContentsMargins(10, 0, 12, 0);
        brandLayout->setSpacing(6);

        m_BrandIconLabel = new QLabel(m_BrandWidget);
        m_BrandTextLabel = new QLabel(QStringLiteral("BamEngine"), m_BrandWidget);
        m_BrandTextLabel->setStyleSheet(QStringLiteral("color: #F2F2F7; font-weight: 600;"));
        brandLayout->addWidget(m_BrandIconLabel);
        brandLayout->addWidget(m_BrandTextLabel);
        mb->setCornerWidget(m_BrandWidget, Qt::TopLeftCorner);

        // ── 우측 코너: 최소화 / 최대화·복원 / 닫기 버튼 ──
        m_WindowControlsWidget = new QWidget(mb);
        auto* ctrlLayout = new QHBoxLayout(m_WindowControlsWidget);
        ctrlLayout->setContentsMargins(6, 0, 0, 0);
        ctrlLayout->setSpacing(0);

        m_MinimizeBtn = CreateTitleBarButton(m_WindowControlsWidget, ICON_FA_MINUS, 14, false);
        QObject::connect(m_MinimizeBtn, &QToolButton::clicked, this, [this]() { showMinimized(); });
        ctrlLayout->addWidget(m_MinimizeBtn);

        m_MaximizeBtn = CreateTitleBarButton(m_WindowControlsWidget, ICON_FA_WINDOW_MAXIMIZE, 14, false);
        QObject::connect(m_MaximizeBtn, &QToolButton::clicked, this, [this]()
        {
            if (isMaximized()) showNormal();
            else showMaximized();
        });
        ctrlLayout->addWidget(m_MaximizeBtn);

        m_CloseBtn = CreateTitleBarButton(m_WindowControlsWidget, ICON_FA_XMARK, 14, true);
        QObject::connect(m_CloseBtn, &QToolButton::clicked, this, [this]() { close(); });
        ctrlLayout->addWidget(m_CloseBtn);

        mb->setCornerWidget(m_WindowControlsWidget, Qt::TopRightCorner);
        RefreshTitleBarCorners();
    }

    void QtEditorShellWindow::RefreshTitleBarCorners()
    {
        const int iconPx = std::clamp(static_cast<int>(std::lround(14.0f * m_AppliedUIScale * (m_AppliedFontSize / 18.0f))), 11, 32);
        const int brandPx = std::clamp(iconPx + 3, 14, 36);

        if (m_BrandIconLabel)
        {
            const QIcon brandIcon = QtIconProvider::MakeFaIcon(ICON_FA_CUBES, brandPx, QColor(242, 242, 248), QColor(242, 242, 248));
            if (!brandIcon.isNull())
                m_BrandIconLabel->setPixmap(brandIcon.pixmap(QSize(brandPx, brandPx)));
        }
        if (m_BrandTextLabel)
        {
            QFont bf = font();
            bf.setBold(true);
            m_BrandTextLabel->setFont(bf);
        }

        const QSize btnMin(iconPx + 18, iconPx + 10);
        const QSize iconBox(iconPx, iconPx);
        const auto updateCtrl = [&](QToolButton* btn, const char* glyph)
        {
            if (!btn) return;
            btn->setMinimumSize(btnMin);
            btn->setIconSize(iconBox);
            const QIcon icon = QtIconProvider::MakeFaIcon(glyph, iconPx, QColor(232, 232, 238), QColor(255, 255, 255), QColor(120, 120, 128));
            if (!icon.isNull())
                btn->setIcon(icon);
        };

        updateCtrl(m_MinimizeBtn, ICON_FA_MINUS);
        updateCtrl(m_MaximizeBtn, isMaximized() ? ICON_FA_WINDOW_RESTORE : ICON_FA_WINDOW_MAXIMIZE);
        updateCtrl(m_CloseBtn, ICON_FA_XMARK);
    }

    void QtEditorShellWindow::PopulatePanelsSubmenu(QMenu* panelsMenu)
    {
        panelsMenu->clear();
        if (m_ConsoleDock)
        {
            panelsMenu->addAction(m_ConsoleDock->toggleViewAction());
            panelsMenu->addSeparator();
        }
        if (!m_Callbacks.QueryPanelEntries)
            return;

        const std::vector<QtShellPanelEntry> entries = m_Callbacks.QueryPanelEntries();
        std::map<std::string, std::vector<QtShellPanelEntry>> byCategory;
        for (const auto& entry : entries)
            byCategory[entry.CategoryKey].push_back(entry);

        constexpr const char* kCategoryOrder[] = {
            "EditorMenu.PanelViewports",
            "EditorMenu.PanelSceneEditing",
            "EditorMenu.PanelAssets",
            "EditorMenu.PanelGraphAnimation",
            "EditorMenu.PanelDiagnostics",
            "EditorCommon.Other",
        };

        for (const char* catKey : kCategoryOrder)
        {
            auto it = byCategory.find(catKey);
            if (it == byCategory.end() || it->second.empty())
                continue;

            QMenu* subMenu = panelsMenu->addMenu(ResolveLocalizedText(catKey, catKey));
            for (const auto& entry : it->second)
            {
                QAction* panelAct = subMenu->addAction(
                    QString::fromUtf8(entry.DisplayName.c_str(), static_cast<qsizetype>(entry.DisplayName.size())));
                panelAct->setCheckable(true);
                panelAct->setChecked(entry.IsOpen);
                auto setOpen = entry.SetOpen;
                QObject::connect(panelAct, &QAction::toggled, this, [this, setOpen](bool checked)
                {
                    if (setOpen) setOpen(checked);
                    FocusNativeHostWindow();
                });
            }
        }

        if (m_Callbacks.OnOpenNewContentBrowser)
        {
            panelsMenu->addSeparator();
            QAction* newCb = panelsMenu->addAction(ResolveLocalizedText("ToolBar.NewContentBrowser", "New Content Browser"));
            QObject::connect(newCb, &QAction::triggered, this, [this]()
            {
                if (m_Callbacks.OnOpenNewContentBrowser) m_Callbacks.OnOpenNewContentBrowser();
                FocusNativeHostWindow();
            });
        }
    }

    void QtEditorShellWindow::BuildToolbar()
    {
        m_ToolbarBoundActions.clear();

        if (!ShortcutManager::IsCreated())
            return;

        if (!m_MainToolBar)
        {
            m_MainToolBar = addToolBar(QStringLiteral("Toolbar"));
            m_MainToolBar->setObjectName(QStringLiteral("BamEditorMainToolBar"));
            m_MainToolBar->setAttribute(Qt::WA_AlwaysShowToolTips, true);
            m_MainToolBar->setMovable(true);
            m_MainToolBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        }
        else
        {
            m_MainToolBar->clear();
        }

        m_MainToolBar->setIconSize(QSize(m_ToolbarIconPx + 1, m_ToolbarIconPx + 1));

        auto& shortcuts = ShortcutManager::Get();
        for (const char* id : kToolbarActionIds)
        {
            const EditorAction* action = shortcuts.FindAction(id);
            if (!action)
                continue;

            QAction* toolAction = m_MainToolBar->addAction(
                ResolveLocalizedText(action->DisplayNameKey.empty() ? action->Id : action->DisplayNameKey, id));
            if (const char* glyph = GetToolbarFaGlyph(id))
            {
                const QIcon icon = QtIconProvider::MakeFaIcon(glyph, m_ToolbarIconPx, QColor(242, 242, 248), QColor(110, 205, 255), QColor(120, 120, 128));
                if (!icon.isNull())
                    toolAction->setIcon(icon);
            }
            const char* hint = shortcuts.GetShortcutHint(id);
            if (hint && hint[0] != '\0')
                toolAction->setToolTip(QStringLiteral("%1 (%2)").arg(toolAction->text(), QString::fromUtf8(hint)));

            const std::string actionId = action->Id;
            QObject::connect(toolAction, &QAction::triggered, this, [this, actionId]()
            {
                if (ShortcutManager::IsCreated())
                    ShortcutManager::Get().ExecuteAction(actionId);
                FocusNativeHostWindow();
            });
            m_ToolbarBoundActions.emplace_back(actionId, toolAction);
        }
    }

    void QtEditorShellWindow::BuildFooterControls()
    {
        QStatusBar* bar = statusBar();
        if (!bar)
            return;
        bar->setAttribute(Qt::WA_AlwaysShowToolTips, true);

        m_StatusSummaryLabel = new QLabel(
            ResolveLocalizedText("QtEditor.Ready", "BamEngine Qt6 Hybrid Shell Ready"),
            bar);
        bar->addWidget(m_StatusSummaryLabel, 1);

        m_NotificationBtn = CreateFooterButton(bar, ResolveLocalizedText("Notification.HistoryTitle", "Notifications"), ICON_FA_BELL, m_FooterIconPx, false);
        if (!m_NotificationBtn->icon().isNull())
            m_NotificationBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        QObject::connect(m_NotificationBtn, &QToolButton::clicked, this, [this]()
        {
            if (m_Callbacks.OnToggleNotificationHistory) m_Callbacks.OnToggleNotificationHistory();
            FocusNativeHostWindow();
        });
        bar->addPermanentWidget(m_NotificationBtn);

        m_CompileBtn = CreateFooterButton(bar, ResolveLocalizedText("ToolBar.ModuleCompile", "Compile"), ICON_FA_HAMMER, m_FooterIconPx, false);
        QObject::connect(m_CompileBtn, &QToolButton::clicked, this, [this]()
        {
            if (m_Callbacks.OnCompileModule) m_Callbacks.OnCompileModule();
            FocusNativeHostWindow();
        });
        bar->addPermanentWidget(m_CompileBtn);

        m_AutoCompileBtn = CreateFooterButton(bar, ResolveLocalizedText("ToolBar.AutoCompile", "Auto Compile"), ICON_FA_BOLT, m_FooterIconPx, true);
        QObject::connect(m_AutoCompileBtn, &QToolButton::toggled, this, [this](bool checked)
        {
            if (m_Callbacks.OnSetAutoCompile) m_Callbacks.OnSetAutoCompile(checked);
            FocusNativeHostWindow();
        });
        bar->addPermanentWidget(m_AutoCompileBtn);

        m_ReloadBtn = CreateFooterButton(bar, ResolveLocalizedText("ToolBar.ModuleReload", "Hot Reload"), ICON_FA_ARROWS_ROTATE, m_FooterIconPx, false);
        QObject::connect(m_ReloadBtn, &QToolButton::clicked, this, [this]()
        {
            if (m_Callbacks.OnReloadModule) m_Callbacks.OnReloadModule();
            FocusNativeHostWindow();
        });
        bar->addPermanentWidget(m_ReloadBtn);

        m_AutoReloadBtn = CreateFooterButton(bar, ResolveLocalizedText("ToolBar.AutoReload", "Auto Reload"), ICON_FA_LINK, m_FooterIconPx, true);
        QObject::connect(m_AutoReloadBtn, &QToolButton::toggled, this, [this](bool checked)
        {
            if (m_Callbacks.OnSetAutoReload) m_Callbacks.OnSetAutoReload(checked);
            FocusNativeHostWindow();
        });
        bar->addPermanentWidget(m_AutoReloadBtn);

        m_ShaderReloadBtn = CreateFooterButton(bar, ResolveLocalizedText("ToolBar.ShaderReload", "Shaders"), ICON_FA_FIRE, m_FooterIconPx, false);
        QObject::connect(m_ShaderReloadBtn, &QToolButton::clicked, this, [this]()
        {
            if (m_Callbacks.OnReloadShaders) m_Callbacks.OnReloadShaders();
            FocusNativeHostWindow();
        });
        bar->addPermanentWidget(m_ShaderReloadBtn);

        RefreshFooterLabels();
    }

    void QtEditorShellWindow::RefreshFooterLabels()
    {
        const bool hasIcons = QtIconProvider::IsFontLoaded();
        if (m_AutoCompileBtn)
        {
            if (!hasIcons) m_AutoCompileBtn->setText(ResolveLocalizedText("ToolBar.AutoCompile", "Auto Compile"));
            m_AutoCompileBtn->setToolTip(QStringLiteral("%1\n%2").arg(
                ResolveLocalizedText("ToolBar.AutoCompile", "Auto Compile"),
                ResolveLocalizedText("ToolBar.AutoCompileTooltip", "")));
        }
        if (m_ReloadBtn)
        {
            if (!hasIcons) m_ReloadBtn->setText(ResolveLocalizedText("ToolBar.ModuleReload", "Hot Reload"));
            m_ReloadBtn->setToolTip(ResolveLocalizedText("ToolBar.ModuleReload", "Hot Reload"));
        }
        if (m_AutoReloadBtn)
        {
            if (!hasIcons) m_AutoReloadBtn->setText(ResolveLocalizedText("ToolBar.AutoReload", "Auto Reload"));
            m_AutoReloadBtn->setToolTip(QStringLiteral("%1\n%2").arg(
                ResolveLocalizedText("ToolBar.AutoReload", "Auto Reload"),
                ResolveLocalizedText("ToolBar.AutoReloadTooltip", "")));
        }
        if (m_ShaderReloadBtn)
        {
            if (!hasIcons) m_ShaderReloadBtn->setText(ResolveLocalizedText("ToolBar.ShaderReload", "Shaders"));
            m_ShaderReloadBtn->setToolTip(QStringLiteral("%1\n%2").arg(
                ResolveLocalizedText("ToolBar.ShaderReload", "Reload Shaders"),
                ResolveLocalizedText("ToolBar.ShaderReloadTooltip", "")));
        }
    }

    void QtEditorShellWindow::RefreshFooterIcons(bool compilingModule)
    {
        const bool hasIcons = QtIconProvider::IsFontLoaded();
        const QSize iconBox(m_FooterIconPx + 2, m_FooterIconPx + 2);
        const QSize btnMin(m_FooterIconPx + 10, m_FooterIconPx + 8);
        const auto applyBtn = [&](QToolButton* btn, const char* glyph)
        {
            if (!btn) return;
            btn->setMinimumSize(btnMin);
            btn->setIconSize(iconBox);
            if (hasIcons)
                btn->setIcon(QtIconProvider::MakeFaIcon(glyph, m_FooterIconPx, QColor(242, 242, 248), QColor(110, 205, 255), QColor(120, 120, 128)));
        };

        applyBtn(m_NotificationBtn, ICON_FA_BELL);
        applyBtn(m_CompileBtn, compilingModule ? ICON_FA_SPINNER : ICON_FA_HAMMER);
        applyBtn(m_AutoCompileBtn, ICON_FA_BOLT);
        applyBtn(m_ReloadBtn, ICON_FA_ARROWS_ROTATE);
        applyBtn(m_AutoReloadBtn, ICON_FA_LINK);
        applyBtn(m_ShaderReloadBtn, ICON_FA_FIRE);
    }

    void QtEditorShellWindow::ApplyUIScale(float uiScale, float baseFontSize)
    {
        const float clampedScale = std::clamp(uiScale, 0.5f, 3.0f);
        const float clampedFont = std::clamp(baseFontSize, 10.0f, 36.0f);
        if (std::fabs(clampedScale - m_AppliedUIScale) < 0.01f && std::fabs(clampedFont - m_AppliedFontSize) < 0.1f)
            return;

        m_AppliedUIScale = clampedScale;
        m_AppliedFontSize = clampedFont;

        // UI 배율과 기본 폰트 크기(18px 기준)를 함께 반영해 Qt 메뉴·툴바·푸터·아이콘 크기를 일괄 조정한다.
        const float effectiveScale = clampedScale * (clampedFont / 18.0f);
        m_ToolbarIconPx = std::clamp(static_cast<int>(std::lround(17.0f * effectiveScale)), 12, 48);
        m_FooterIconPx = std::clamp(static_cast<int>(std::lround(18.0f * effectiveScale)), 12, 48);

        const int qtFontPx = std::clamp(static_cast<int>(std::lround(13.0f * effectiveScale)), 9, 32);
        QFont shellFont = font();
        shellFont.setPixelSize(qtFontPx);
        if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance()))
            app->setFont(shellFont);
        setFont(shellFont);

        // 이미 생성된 QMenuBar·QMenu·QStatusBar·QToolButton에도 폰트를 명시 적용해 배율 불일치를 방지한다.
        if (QMenuBar* mb = menuBar())
            mb->setFont(shellFont);
        for (QMenu* menu : m_ManagedMenus)
        {
            if (menu)
                menu->setFont(shellFont);
        }
        if (QStatusBar* sb = statusBar())
            sb->setFont(shellFont);
        if (m_StatusSummaryLabel)
            m_StatusSummaryLabel->setFont(shellFont);
        for (QToolButton* btn : { m_NotificationBtn, m_CompileBtn, m_AutoCompileBtn, m_ReloadBtn, m_AutoReloadBtn, m_ShaderReloadBtn })
        {
            if (btn)
                btn->setFont(shellFont);
        }

        BuildToolbar();
        if (m_MainToolBar)
            m_MainToolBar->setFont(shellFont);
        RefreshTitleBarCorners();
        RefreshActionStates();
        RefreshFooterIcons(m_LastCompilingState);
        if (m_ConsoleDock)
            m_ConsoleDock->ApplyUIScale(shellFont, m_FooterIconPx);
        SyncEmbeddedHostGeometry();
    }

    void QtEditorShellWindow::RefreshFooterStatus()
    {
        if (m_ConsoleDock)
            m_ConsoleDock->DrainLogger();

        if (!m_Callbacks.QueryFooterSnapshot)
            return;

        const QtShellFooterSnapshot snap = m_Callbacks.QueryFooterSnapshot();
        ApplyUIScale(snap.UIScale, snap.FontSize);

        const bool hasIcons = QtIconProvider::IsFontLoaded();
        if (snap.IsCompilingModule != m_LastCompilingState)
        {
            m_LastCompilingState = snap.IsCompilingModule;
            if (hasIcons && m_CompileBtn)
                m_CompileBtn->setIcon(QtIconProvider::MakeFaIcon(snap.IsCompilingModule ? ICON_FA_SPINNER : ICON_FA_HAMMER, m_FooterIconPx, QColor(242, 242, 248), QColor(110, 205, 255), QColor(120, 120, 128)));
        }

        if (m_StatusSummaryLabel && !snap.StatusSummary.empty())
            m_StatusSummaryLabel->setText(QString::fromUtf8(snap.StatusSummary.c_str(), static_cast<qsizetype>(snap.StatusSummary.size())));

        if (m_NotificationBtn)
        {
            if (hasIcons)
                m_NotificationBtn->setText(QString::number(static_cast<qulonglong>(snap.NotificationCount)));
            else
                m_NotificationBtn->setText(QStringLiteral("%1 (%2)").arg(
                    ResolveLocalizedText("Notification.HistoryTitle", "Notifications")).arg(static_cast<qulonglong>(snap.NotificationCount)));
            m_NotificationBtn->setToolTip(QStringLiteral("%1 (%2)").arg(
                ResolveLocalizedText("Notification.HistoryTooltip", "Notification History")).arg(static_cast<qulonglong>(snap.NotificationCount)));
            m_NotificationBtn->setDown(snap.NotificationHistoryOpen);
        }
        if (m_CompileBtn)
        {
            m_CompileBtn->setEnabled(!snap.IsCompilingModule);
            const QString label = ResolveLocalizedText(
                snap.IsCompilingModule ? "ToolBar.ModuleCompiling" : "ToolBar.ModuleCompile",
                snap.IsCompilingModule ? "Compiling..." : "Compile");
            if (!hasIcons)
                m_CompileBtn->setText(label);
            m_CompileBtn->setToolTip(QStringLiteral("%1\n%2").arg(
                label, ResolveLocalizedText("ToolBar.ModuleCompileTooltip", "")));
        }
        if (m_AutoCompileBtn)
        {
            const bool prev = m_AutoCompileBtn->blockSignals(true);
            m_AutoCompileBtn->setChecked(snap.AutoCompileEnabled);
            m_AutoCompileBtn->blockSignals(prev);
            m_AutoCompileBtn->setToolTip(QStringLiteral("%1: %2\n%3").arg(
                ResolveLocalizedText("ToolBar.AutoCompile", "Auto Compile"),
                ResolveLocalizedText(snap.AutoCompileEnabled ? "EditorCommon.On" : "EditorCommon.Off", snap.AutoCompileEnabled ? "On" : "Off"),
                ResolveLocalizedText("ToolBar.AutoCompileTooltip", "")));
        }
        if (m_ReloadBtn)
        {
            m_ReloadBtn->setToolTip(QStringLiteral("%1 (#%2)").arg(
                ResolveLocalizedText("ToolBar.ModuleReload", "Hot Reload")).arg(snap.ReloadIndex));
        }
        if (m_AutoReloadBtn)
        {
            const bool prev = m_AutoReloadBtn->blockSignals(true);
            m_AutoReloadBtn->setChecked(snap.AutoReloadEnabled);
            m_AutoReloadBtn->blockSignals(prev);
            m_AutoReloadBtn->setToolTip(QStringLiteral("%1: %2\n%3").arg(
                ResolveLocalizedText("ToolBar.AutoReload", "Auto Reload"),
                ResolveLocalizedText(snap.AutoReloadEnabled ? "EditorCommon.On" : "EditorCommon.Off", snap.AutoReloadEnabled ? "On" : "Off"),
                ResolveLocalizedText("ToolBar.AutoReloadTooltip", "")));
        }
        if (m_ShaderReloadBtn)
        {
            m_ShaderReloadBtn->setToolTip(QStringLiteral("%1\n%2").arg(
                ResolveLocalizedText("ToolBar.ShaderReload", "Reload Shaders"),
                ResolveLocalizedText("ToolBar.ShaderReloadTooltip", "")));
        }
    }

    void QtEditorShellWindow::RefreshActionStates()
    {
        if (m_Callbacks.QueryCurrentLanguage && m_LangKoreanAction && m_LangEnglishAction)
        {
            const std::string lang = m_Callbacks.QueryCurrentLanguage();
            m_LangKoreanAction->setChecked(lang == "Korean");
            m_LangEnglishAction->setChecked(lang == "English");
        }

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
            qtAction->setText(FormatActionLabel(actionId, action->DisplayNameKey));
        }

        for (const auto& [actionId, qtAction] : m_ToolbarBoundActions)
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
            const QString baseLabel = ResolveLocalizedText(
                action->DisplayNameKey.empty() ? action->Id : action->DisplayNameKey,
                action->Id.c_str());
            qtAction->setText(baseLabel);
            const char* hint = shortcuts.GetShortcutHint(actionId);
            qtAction->setToolTip(hint && hint[0] != '\0'
                ? QStringLiteral("%1 (%2)").arg(baseLabel, QString::fromUtf8(hint))
                : baseLabel);
        }
    }

    void QtEditorShellWindow::SetStatusText(const QString& text)
    {
        if (m_StatusSummaryLabel)
            m_StatusSummaryLabel->setText(text);
        else if (statusBar())
            statusBar()->showMessage(text);
    }

    void QtEditorShellWindow::SetCloseRequestCallback(CloseRequestCallback callback)
    {
        m_Callbacks.OnCloseRequested = std::move(callback);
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
        if (!m_AllowForceClose && m_Callbacks.OnCloseRequested)
        {
            event->ignore();
            m_Callbacks.OnCloseRequested();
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
#ifdef _WIN32
        if (!m_DwmFrameInitialized && !testAttribute(Qt::WA_DontShowOnScreen))
        {
            m_DwmFrameInitialized = true;
            HWND hwnd = reinterpret_cast<HWND>(winId());
            if (hwnd)
            {
                // OS 기본 캡션바는 WM_NCCALCSIZE로 제거하되, Aero 스냅·그림자·리사이즈 스타일은 유지한다.
                LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
                style |= (WS_THICKFRAME | WS_CAPTION | WS_MAXIMIZEBOX | WS_MINIMIZEBOX);
                SetWindowLongPtrW(hwnd, GWL_STYLE, style);
                EnableDwmFramelessShadow(hwnd);
                SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            }
        }
#endif
        RefreshTitleBarCorners();
        SyncEmbeddedHostGeometry();
        FocusNativeHostWindow();
    }

    void QtEditorShellWindow::changeEvent(QEvent* event)
    {
        QMainWindow::changeEvent(event);
        if (event && event->type() == QEvent::WindowStateChange)
        {
            RefreshTitleBarCorners();
            SyncEmbeddedHostGeometry();
        }
    }

    bool QtEditorShellWindow::nativeEvent(const QByteArray& eventType, void* message, qintptr* result)
    {
#ifdef _WIN32
        if (!m_IsDestroying && eventType == "windows_generic_MSG" && message && result && !testAttribute(Qt::WA_DontShowOnScreen))
        {
            MSG* msg = static_cast<MSG*>(message);
            if (msg->message == WM_NCCALCSIZE && msg->wParam == TRUE && msg->lParam != 0)
            {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(msg->lParam);
                if (IsZoomed(msg->hwnd))
                {
                    HMONITOR monitor = MonitorFromWindow(msg->hwnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO info{};
                    info.cbSize = sizeof(info);
                    if (monitor && GetMonitorInfoW(monitor, &info))
                        params->rgrc[0] = info.rcWork;
                }
                *result = 0;
                return true;
            }
            if (msg->message == WM_NCHITTEST && isVisible())
            {
                RECT winRect{};
                if (!GetWindowRect(msg->hwnd, &winRect))
                    return QMainWindow::nativeEvent(eventType, message, result);
                const int px = GET_X_LPARAM(msg->lParam);
                const int py = GET_Y_LPARAM(msg->lParam);
                const int border = static_cast<int>(std::lround(6.0 * std::max(1.0, devicePixelRatioF())));

                if (!IsZoomed(msg->hwnd))
                {
                    const bool left = px < winRect.left + border;
                    const bool right = px >= winRect.right - border;
                    const bool top = py < winRect.top + border;
                    const bool bottom = py >= winRect.bottom - border;

                    if (top && left)       { *result = HTTOPLEFT;     return true; }
                    if (top && right)      { *result = HTTOPRIGHT;    return true; }
                    if (bottom && left)    { *result = HTBOTTOMLEFT;  return true; }
                    if (bottom && right)   { *result = HTBOTTOMRIGHT; return true; }
                    if (left)              { *result = HTLEFT;        return true; }
                    if (right)             { *result = HTRIGHT;       return true; }
                    if (top)               { *result = HTTOP;         return true; }
                    if (bottom)            { *result = HTBOTTOM;      return true; }
                }

                if (QMenuBar* mb = findChild<QMenuBar*>(QString(), Qt::FindDirectChildrenOnly))
                {
                    const QPoint localInMenu = mb->mapFromGlobal(QCursor::pos());
                    if (mb->rect().contains(localInMenu))
                    {
                        if (mb->actionAt(localInMenu) != nullptr)
                            return false;
                        if (m_WindowControlsWidget && m_WindowControlsWidget->geometry().contains(localInMenu))
                            return false;
                        *result = HTCAPTION;
                        return true;
                    }
                }
            }
        }
#else
        (void)eventType;
        (void)message;
        (void)result;
#endif
        return QMainWindow::nativeEvent(eventType, message, result);
    }

    bool QtEditorShellWindow::eventFilter(QObject* watched, QEvent* event)
    {
        if (watched == m_HostContainer && event)
        {
            if (event->type() == QEvent::Resize || event->type() == QEvent::Show)
                SyncEmbeddedHostGeometry();
            else if (event->type() == QEvent::FocusIn || event->type() == QEvent::MouseButtonPress)
                FocusNativeHostWindow();
        }
        return QMainWindow::eventFilter(watched, event);
    }
}

#endif // BAM_ENABLE_QT_EDITOR
