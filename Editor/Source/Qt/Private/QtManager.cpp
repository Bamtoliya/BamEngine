#ifdef BAM_ENABLE_QT_EDITOR

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QPalette>
#include <QProxyStyle>
#include <QString>
#include <QStyleFactory>

#include "QtEditorShellWindow.h"
#include "QtManager.h"

namespace
{
    // Fusion 기본 툴팁 대기(700ms)는 ImGui DelayNormal(0.4s)보다 느려 체감 지연이 크므로 맞춘다.
    class HybridShellStyle final : public QProxyStyle
    {
    public:
        using QProxyStyle::QProxyStyle;
        int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget, QStyleHintReturn* returnData) const override
        {
            if (hint == SH_ToolTip_WakeUpDelay)
                return 400;
            return QProxyStyle::styleHint(hint, option, widget, returnData);
        }
    };

    void ApplyHybridShellDarkPalette(QApplication& app)
    {
        app.setStyle(new HybridShellStyle(QStyleFactory::create(QStringLiteral("Fusion"))));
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
        dark.setColor(QPalette::ToolTipBase, QColor(42, 42, 48));
        dark.setColor(QPalette::ToolTipText, QColor(240, 240, 245));
        app.setPalette(dark);
        app.setStyleSheet(QStringLiteral(
            "QToolTip { background-color: #2A2A30; color: #F0F0F5; border: 1px solid #555560; padding: 4px 6px; }"));
    }
}

using namespace Editor;

IMPLEMENT_SINGLETON(QtManager)

QtManager::QtManager() = default;
QtManager::~QtManager() = default;

void QtManager::EnsureApplication()
{
    if (QCoreApplication::instance() != nullptr)
        return;

    m_OwnedArgStrings = { "BamEngineEditor" };
    m_OwnedArgv.clear();
    m_OwnedArgv.push_back(m_OwnedArgStrings[0].data());
    m_OwnedArgv.push_back(nullptr);
    m_OwnedArgc = 1;

    // createWindowContainer(SDL HWND)가 형제 위젯(도킹 패널·메뉴바)까지 네이티브 HWND로 만들면 리사이즈 때 흰 배경이 깜빡이므로 막는다.
    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    m_OwnedApp = std::make_unique<QApplication>(m_OwnedArgc, m_OwnedArgv.data());
    m_OwnedApp->setApplicationName(QStringLiteral("BamEngine Editor"));
    ApplyHybridShellDarkPalette(*m_OwnedApp);
}

Engine::EResult QtManager::Initialize(void* arg)
{
    if (!arg)
        return Engine::EResult::InvalidArgument;

    const auto& desc = *static_cast<const QtManagerDesc*>(arg);
    if (desc.Width <= 0 || desc.Height <= 0 || !desc.Title)
        return Engine::EResult::InvalidArgument;

    EnsureApplication();
    if (!qobject_cast<QApplication*>(QCoreApplication::instance()))
        return Engine::EResult::Fail;

    m_ShellWindow = std::make_unique<QtEditorShellWindow>();
    m_ShellWindow->setWindowTitle(QString::fromUtf8(desc.Title));
    m_ShellWindow->resize(desc.Width, desc.Height);
    m_ShellWindow->SetCallbacks(desc.Callbacks);

    if (desc.NativeHostWindow)
        m_ShellWindow->EmbedNativeHostWindow(desc.NativeHostWindow);

    m_ShellWindow->RebuildMenusFromShortcutManager();
    m_ShellWindow->RestoreLayoutState(desc.InitialGeometry, desc.InitialState);

    return Engine::EResult::Success;
}

void QtManager::Show()
{
    if (m_ShellWindow)
        m_ShellWindow->show();
}

void QtManager::Hide()
{
    if (m_ShellWindow)
        m_ShellWindow->hide();
}

void QtManager::ProcessEvents()
{
    if (QCoreApplication::instance() != nullptr)
        QCoreApplication::processEvents();
}

void QtManager::RefreshMenus()
{
    if (m_ShellWindow)
        m_ShellWindow->RefreshActionStates();
}

void QtManager::RefreshFooterStatus()
{
    if (m_ShellWindow)
        m_ShellWindow->RefreshFooterStatus();
}

void QtManager::FocusNativeHostWindow()
{
    if (m_ShellWindow)
        m_ShellWindow->FocusNativeHostWindow();
}

void QtManager::SetWindowTitle(std::string_view title)
{
    if (m_ShellWindow)
        m_ShellWindow->setWindowTitle(QString::fromUtf8(title.data(), static_cast<qsizetype>(title.size())));
}

void QtManager::SetStatusText(std::string_view text)
{
    if (m_ShellWindow)
        m_ShellWindow->SetStatusText(QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())));
}

void QtManager::SaveLayoutState(std::string& outGeometryBase64, std::string& outStateBase64) const
{
    if (m_ShellWindow)
        m_ShellWindow->SaveLayoutState(outGeometryBase64, outStateBase64);
}

void QtManager::AllowForceClose(bool allow)
{
    if (m_ShellWindow)
        m_ShellWindow->AllowForceClose(allow);
}

bool QtManager::ConsumePendingHostResize(
    std::uint32_t& outPixelW,
    std::uint32_t& outPixelH,
    int& outLogicalW,
    int& outLogicalH)
{
    return m_ShellWindow && m_ShellWindow->ConsumePendingHostResize(outPixelW, outPixelH, outLogicalW, outLogicalH);
}

bool QtManager::HasEmbeddedHost() const noexcept
{
    return m_ShellWindow && m_ShellWindow->HasEmbeddedHost();
}

void QtManager::Free()
{
    if (m_ShellWindow)
    {
        m_ShellWindow->AllowForceClose(true);
        m_ShellWindow->DetachNativeHostWindow();
        m_ShellWindow->close();
        m_ShellWindow.reset();
    }
    m_OwnedApp.reset();
    m_OwnedArgv.clear();
    m_OwnedArgStrings.clear();
    m_OwnedArgc = 0;
}

#endif // BAM_ENABLE_QT_EDITOR
