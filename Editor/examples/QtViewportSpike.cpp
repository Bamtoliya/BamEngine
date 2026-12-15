#ifdef BAM_ENABLE_QT_EDITOR

#include "QtDx12ViewportWidget.h"
#include "QtInputBridge.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenuBar>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStatusBar>
#include <QStyleFactory>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWidget>

// Qt6 헤더 파싱 완료 후 엔진/에디터 헤더를 include해 Debug 매크로(#define new DBG_NEW) 충돌을 방지한다.
#include "InputManager.h"
#include "ShortcutManager.h"
#undef new

#include <string>

namespace
{
    void ApplyEditorDarkPalette(QApplication& app)
    {
        app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
        QPalette dark;
        dark.setColor(QPalette::Window, QColor(37, 37, 38));
        dark.setColor(QPalette::WindowText, QColor(230, 230, 230));
        dark.setColor(QPalette::Base, QColor(28, 28, 30));
        dark.setColor(QPalette::AlternateBase, QColor(42, 42, 46));
        dark.setColor(QPalette::Text, QColor(235, 235, 235));
        dark.setColor(QPalette::Button, QColor(50, 50, 54));
        dark.setColor(QPalette::ButtonText, QColor(235, 235, 235));
        dark.setColor(QPalette::Highlight, QColor(56, 128, 214));
        dark.setColor(QPalette::HighlightedText, Qt::white);
        app.setPalette(dark);
    }

    QString FormatMenuLabelWithHint(const QString& label, const std::string& actionId)
    {
        if (!Editor::ShortcutManager::IsCreated())
            return label;
        const char* hint = Editor::ShortcutManager::Get().GetShortcutHint(actionId);
        if (!hint || hint[0] == '\0')
            return label;
        return QStringLiteral("%1\t%2").arg(label, QString::fromUtf8(hint));
    }

    QString FormatSuppressionState(const Editor::QtInputFrameState& state)
    {
        if (!state.IsShortcutSuppressed())
            return QStringLiteral("Active (단축키 허용)");

        QStringList reasons;
        if (state.TextInputFocused)
            reasons.append(QStringLiteral("TextInput"));
        if (state.ImeComposing)
            reasons.append(QStringLiteral("IME 조합"));
        if (state.ModalOrPopupActive)
            reasons.append(QStringLiteral("Modal/Popup"));
        return QStringLiteral("Suppressed (%1)").arg(reasons.join(QStringLiteral(", ")));
    }

    QString FormatInputManagerWasd()
    {
        if (!Engine::InputManager::IsCreated())
            return QStringLiteral("-");

        auto& input = Engine::InputManager::Get();
        QStringList pressed;
        if (input.IsKeyButtonPressed(Engine::EKeyCode::W)) pressed.append(QStringLiteral("W"));
        if (input.IsKeyButtonPressed(Engine::EKeyCode::A)) pressed.append(QStringLiteral("A"));
        if (input.IsKeyButtonPressed(Engine::EKeyCode::S)) pressed.append(QStringLiteral("S"));
        if (input.IsKeyButtonPressed(Engine::EKeyCode::D)) pressed.append(QStringLiteral("D"));
        if (input.IsCtrlPressed()) pressed.append(QStringLiteral("Ctrl"));
        if (input.IsShiftPressed()) pressed.append(QStringLiteral("Shift"));
        if (input.IsAltPressed()) pressed.append(QStringLiteral("Alt"));
        return pressed.isEmpty() ? QStringLiteral("-") : pressed.join(QStringLiteral(" + "));
    }

    class QtSpikeMainWindow final : public QMainWindow
    {
    public:
        explicit QtSpikeMainWindow(Editor::QtDx12ViewportWidget* viewport)
            : m_Viewport(viewport)
        {
        }

    protected:
        void closeEvent(QCloseEvent* event) override
        {
            if (m_Viewport)
                m_Viewport->ShutdownRenderer();
            QMainWindow::closeEvent(event);
        }

    private:
        Editor::QtDx12ViewportWidget* m_Viewport = nullptr;
    };
}

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("BamEngine Qt6 Q1/Q2 Viewport Spike"));
    ApplyEditorDarkPalette(app);

    if (!Engine::InputManager::Create())
        return 1;
    Editor::ShortcutManagerDesc shortcutDesc{};
    if (!Editor::ShortcutManager::Create(&shortcutDesc))
    {
        Engine::InputManager::Destroy();
        return 1;
    }

    struct EngineScope
    {
        ~EngineScope()
        {
            Editor::ShortcutManager::Destroy();
            Engine::InputManager::Destroy();
        }
    } engineScope;

    auto* viewport = new Editor::QtDx12ViewportWidget();
    QtSpikeMainWindow mainWindow(viewport);
    mainWindow.setWindowTitle(QStringLiteral("BamEngine — Qt6 Q1/Q2 Spike (DX12 + InputBridge + ShortcutManager)"));
    mainWindow.resize(1380, 860);
    mainWindow.setDockNestingEnabled(true);
    mainWindow.setCentralWidget(viewport);

    // ── Q2: QtInputBridge 설치 (QApplication 전체 이벤트 → InputManager + ShortcutManager) ──
    Editor::QtInputBridge inputBridge(&mainWindow);
    inputBridge.SetViewportWidget(viewport);
    inputBridge.InstallOn(&app);

    // ── Left Dock: Hierarchy + Search (Korean IME test) ──
    auto* hierarchyDock = new QDockWidget(QStringLiteral("계층 구조 (Hierarchy)"), &mainWindow);
    hierarchyDock->setObjectName(QStringLiteral("HierarchyDock"));
    auto* hierarchyContainer = new QWidget(hierarchyDock);
    auto* hierarchyLayout = new QVBoxLayout(hierarchyContainer);
    hierarchyLayout->setContentsMargins(6, 6, 6, 6);

    auto* searchEdit = new QLineEdit(hierarchyContainer);
    searchEdit->setPlaceholderText(QStringLiteral("엔티티 검색 (한글 IME 조합 시 단축키 자동 억제)..."));
    searchEdit->setClearButtonEnabled(true);
    hierarchyLayout->addWidget(searchEdit);

    auto* tree = new QTreeWidget(hierarchyContainer);
    tree->setHeaderLabel(QStringLiteral("Main Scene"));
    auto* rootItem = new QTreeWidgetItem(tree, { QStringLiteral("Scene Root") });
    new QTreeWidgetItem(rootItem, { QStringLiteral("MainCamera") });
    new QTreeWidgetItem(rootItem, { QStringLiteral("DirectionalLight") });
    new QTreeWidgetItem(rootItem, { QStringLiteral("Player (한글 테스트)") });
    rootItem->setExpanded(true);
    hierarchyLayout->addWidget(tree);
    hierarchyDock->setWidget(hierarchyContainer);
    mainWindow.addDockWidget(Qt::LeftDockWidgetArea, hierarchyDock);

    // ── Right Dock: Inspector Form + Korean IME + Live Q1/Q2 Telemetry ──
    auto* inspectorDock = new QDockWidget(QStringLiteral("인스펙터 (Inspector · IME/Q2 테스트)"), &mainWindow);
    inspectorDock->setObjectName(QStringLiteral("InspectorDock"));
    auto* inspectorContainer = new QWidget(inspectorDock);
    auto* formLayout = new QFormLayout(inspectorContainer);

    auto* entityNameEdit = new QLineEdit(QStringLiteral("플레이어 캐릭터"), inspectorContainer);
    entityNameEdit->setPlaceholderText(QStringLiteral("한글 조합 중 F/R/Ctrl+S가 억제되는지 확인"));
    formLayout->addRow(QStringLiteral("엔티티 이름"), entityNameEdit);

    auto* noteEdit = new QPlainTextEdit(inspectorContainer);
    noteEdit->setPlaceholderText(QStringLiteral("여러 줄 한글 IME 입력 및 복사/붙여넣기 테스트..."));
    noteEdit->setMaximumHeight(96);
    formLayout->addRow(QStringLiteral("메모"), noteEdit);

    auto* posRow = new QWidget(inspectorContainer);
    auto* posLayout = new QHBoxLayout(posRow);
    posLayout->setContentsMargins(0, 0, 0, 0);
    for (const char* axis : { "X", "Y", "Z" })
    {
        auto* spin = new QDoubleSpinBox(posRow);
        spin->setRange(-10000.0, 10000.0);
        spin->setSingleStep(0.25);
        spin->setPrefix(QString::fromLatin1(axis) + QStringLiteral(": "));
        posLayout->addWidget(spin);
    }
    formLayout->addRow(QStringLiteral("위치 (Position)"), posRow);

    auto* rhiLabel = new QLabel(QStringLiteral("초기화 대기..."), inspectorContainer);
    auto* camLabel = new QLabel(QStringLiteral("Yaw 0.0 / Pitch 0.0"), inspectorContainer);
    auto* inputMgrLabel = new QLabel(QStringLiteral("-"), inspectorContainer);
    auto* contextLabel = new QLabel(QStringLiteral("Global"), inspectorContainer);
    auto* suppressionLabel = new QLabel(QStringLiteral("Active"), inspectorContainer);
    auto* lastActionLabel = new QLabel(QStringLiteral("(없음)"), inspectorContainer);
    formLayout->addRow(QStringLiteral("DX12 상태"), rhiLabel);
    formLayout->addRow(QStringLiteral("우클릭 드래그"), camLabel);
    formLayout->addRow(QStringLiteral("InputManager 키"), inputMgrLabel);
    formLayout->addRow(QStringLiteral("활성 문맥"), contextLabel);
    formLayout->addRow(QStringLiteral("단축키 억제"), suppressionLabel);
    formLayout->addRow(QStringLiteral("마지막 액션"), lastActionLabel);

    auto* modalTestBtn = new QPushButton(QStringLiteral("모달 다이얼로그 열기 (단축키 억제 테스트)"), inspectorContainer);
    formLayout->addRow(modalTestBtn);

    auto* guideLabel = new QLabel(
        QStringLiteral("1) 중앙 뷰포트 클릭 후 F(포커스)·R(리셋)·Ctrl+S(저장)·Ctrl+Z(실행 취소) 확인\n"
                       "2) 왼쪽 트리 클릭 시 Global(Ctrl+S)만 동작하고 Viewport(F/R)는 차단되는지 확인\n"
                       "3) 이름·메모 입력창 클릭 후 한글 입력/F/R/Ctrl+S 시 단축키가 억제되는지 확인\n"
                       "4) 모달 열기 후 단축키가 억제되는지 확인"),
        inspectorContainer);
    guideLabel->setWordWrap(true);
    formLayout->addRow(guideLabel);

    inspectorDock->setWidget(inspectorContainer);
    mainWindow.addDockWidget(Qt::RightDockWidgetArea, inspectorDock);

    // ── Q2: ShortcutManager 중앙 액션 등록 (QAction::setShortcut 사용 금지) ──
    int saveCount = 0;
    int undoCount = 0;
    int focusCount = 0;
    int resetCount = 0;
    auto& shortcuts = Editor::ShortcutManager::Get();

    shortcuts.RegisterAction({
        .Id = "File.SaveScene",
        .Context = Editor::EShortcutContext::Global,
        .DefaultChord = Editor::ShortcutChord(Engine::EKeyCode::S, Engine::EModifierKey::Ctrl),
        .ExecuteHandler = [&]()
        {
            ++saveCount;
            lastActionLabel->setText(QStringLiteral("File.SaveScene (Ctrl+S) #%1").arg(saveCount));
        }
    });
    shortcuts.RegisterAction({
        .Id = "Edit.Undo",
        .Context = Editor::EShortcutContext::Global,
        .DefaultChord = Editor::ShortcutChord(Engine::EKeyCode::Z, Engine::EModifierKey::Ctrl),
        .ExecuteHandler = [&]()
        {
            ++undoCount;
            lastActionLabel->setText(QStringLiteral("Edit.Undo (Ctrl+Z) #%1").arg(undoCount));
        }
    });
    shortcuts.RegisterAction({
        .Id = "Viewport.Focus",
        .Context = Editor::EShortcutContext::Viewport,
        .DefaultChord = Editor::ShortcutChord(Engine::EKeyCode::F),
        .ExecuteHandler = [&]()
        {
            ++focusCount;
            viewport->FocusCamera();
            lastActionLabel->setText(QStringLiteral("Viewport.Focus (F) #%1").arg(focusCount));
        }
    });
    shortcuts.RegisterAction({
        .Id = "Viewport.ResetCamera",
        .Context = Editor::EShortcutContext::Viewport,
        .DefaultChord = Editor::ShortcutChord(Engine::EKeyCode::R),
        .ExecuteHandler = [&]()
        {
            ++resetCount;
            viewport->ResetCamera();
            lastActionLabel->setText(QStringLiteral("Viewport.ResetCamera (R) #%1").arg(resetCount));
        }
    });

    // ── Menu Bar (힌트 문자열만 ShortcutManager에서 조회, 실행은 ExecuteAction 단일 경로) ──
    auto* fileMenu = mainWindow.menuBar()->addMenu(QStringLiteral("파일 (&File)"));
    auto* saveAction = fileMenu->addAction(FormatMenuLabelWithHint(QStringLiteral("씬 저장"), "File.SaveScene"));
    QObject::connect(saveAction, &QAction::triggered, &mainWindow, []()
    {
        Editor::ShortcutManager::Get().ExecuteAction("File.SaveScene");
    });
    auto* undoAction = fileMenu->addAction(FormatMenuLabelWithHint(QStringLiteral("실행 취소"), "Edit.Undo"));
    QObject::connect(undoAction, &QAction::triggered, &mainWindow, []()
    {
        Editor::ShortcutManager::Get().ExecuteAction("Edit.Undo");
    });
    fileMenu->addSeparator();
    auto* exitAction = fileMenu->addAction(QStringLiteral("종료 (&Exit)"));
    QObject::connect(exitAction, &QAction::triggered, &mainWindow, [&mainWindow]() { mainWindow.close(); });

    auto* viewportMenu = mainWindow.menuBar()->addMenu(QStringLiteral("뷰포트 (&Viewport)"));
    auto* focusAction = viewportMenu->addAction(FormatMenuLabelWithHint(QStringLiteral("카메라 포커스"), "Viewport.Focus"));
    QObject::connect(focusAction, &QAction::triggered, &mainWindow, []()
    {
        Editor::ShortcutManager::Get().ExecuteAction("Viewport.Focus");
    });
    auto* resetAction = viewportMenu->addAction(FormatMenuLabelWithHint(QStringLiteral("카메라 리셋"), "Viewport.ResetCamera"));
    QObject::connect(resetAction, &QAction::triggered, &mainWindow, []()
    {
        Editor::ShortcutManager::Get().ExecuteAction("Viewport.ResetCamera");
    });

    auto* viewMenu = mainWindow.menuBar()->addMenu(QStringLiteral("보기 (&View)"));
    viewMenu->addAction(hierarchyDock->toggleViewAction());
    viewMenu->addAction(inspectorDock->toggleViewAction());

    QObject::connect(modalTestBtn, &QPushButton::clicked, &mainWindow, [&mainWindow]()
    {
        QDialog dialog(&mainWindow);
        dialog.setWindowTitle(QStringLiteral("모달 단축키 억제 테스트"));
        auto* layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(
            QStringLiteral("이 모달이 열려 있는 동안 Ctrl+S / Ctrl+Z / F / R 단축키가 억제됩니다."),
            &dialog));
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        layout->addWidget(buttons);
        dialog.exec();
    });

    // ── Status Bar & Frame-boundary Q2 Input/Shortcut Evaluation ──
    auto* statusBar = mainWindow.statusBar();
    statusBar->showMessage(QStringLiteral("Q1/Q2 Spike 시작 중..."));

    viewport->SetFrameTickCallback([&](float dt)
    {
        const Editor::EShortcutContext activeContext = inputBridge.IsViewportContextActive()
            ? Editor::EShortcutContext::Viewport
            : Editor::EShortcutContext::Global;

        const Editor::QtInputFrameState frameState = inputBridge.ProcessFrame(dt, activeContext);

        contextLabel->setText(activeContext == Editor::EShortcutContext::Viewport
            ? QStringLiteral("Viewport")
            : QStringLiteral("Global"));
        suppressionLabel->setText(FormatSuppressionState(frameState));
        inputMgrLabel->setText(FormatInputManagerWasd());
    });

    viewport->SetStatsCallback([rhiLabel, camLabel, statusBar](const Editor::QtViewportStats& stats)
    {
        rhiLabel->setText(QStringLiteral("%1 (%2x%3, DPI %4)")
                              .arg(stats.RendererActive ? QStringLiteral("Active") : QStringLiteral("Inactive"))
                              .arg(stats.PixelWidth)
                              .arg(stats.PixelHeight)
                              .arg(stats.DpiScale, 0, 'f', 2));
        camLabel->setText(QStringLiteral("Yaw %1° / Pitch %2° %3")
                              .arg(stats.CameraYawDeg, 0, 'f', 1)
                              .arg(stats.CameraPitchDeg, 0, 'f', 1)
                              .arg(stats.RightMouseCaptured ? QStringLiteral("[Captured]") : QString()));
        statusBar->showMessage(QStringLiteral("%1 | %2x%3 (DPI %4) | %5 FPS")
                                   .arg(stats.StatusNote)
                                   .arg(stats.PixelWidth)
                                   .arg(stats.PixelHeight)
                                   .arg(stats.DpiScale, 0, 'f', 2)
                                   .arg(stats.Fps, 0, 'f', 1));
    });

    mainWindow.show();
    return app.exec();
}

#endif // BAM_ENABLE_QT_EDITOR
