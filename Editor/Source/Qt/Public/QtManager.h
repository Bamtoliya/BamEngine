#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include "Base.h"
#include "QtShellTypes.h"

#ifdef BAM_ENABLE_QT_EDITOR

class QApplication;

BEGIN(Editor)

class QtEditorShellWindow;

struct QtManagerDesc
{
    int Width = 1280;
    int Height = 720;
    const char* Title = "BamEngine Editor";
    void* NativeHostWindow = nullptr;
    std::string InitialGeometry;
    std::string InitialState;
    QtShellCallbacks Callbacks;
};

class QtManager final : public Engine::Base
{
    DECLARE_SINGLETON(QtManager)

#pragma region Constructor&Destructor
private:
    QtManager();
    ~QtManager() override;
    Engine::EResult Initialize(void* arg = nullptr);
public:
    void Free() override;
#pragma endregion

public:
    void Show();
    void Hide();
    void ProcessEvents();
    void RefreshMenus();
    void RefreshFooterStatus();
    void FocusNativeHostWindow();
    void SetWindowTitle(std::string_view title);
    void SetStatusText(std::string_view text);
    void SaveLayoutState(std::string& outGeometryBase64, std::string& outStateBase64) const;
    void AllowForceClose(bool allow = true);
    bool ConsumePendingHostResize(std::uint32_t& outPixelW, std::uint32_t& outPixelH, int& outLogicalW, int& outLogicalH);

    [[nodiscard]] QtEditorShellWindow* GetShellWindow() const noexcept { return m_ShellWindow.get(); }
    [[nodiscard]] bool HasEmbeddedHost() const noexcept;

private:
    void EnsureApplication();

private:
    int m_OwnedArgc = 0;
    std::vector<std::string> m_OwnedArgStrings;
    std::vector<char*> m_OwnedArgv;
    std::unique_ptr<QApplication> m_OwnedApp;
    std::unique_ptr<QtEditorShellWindow> m_ShellWindow;
};

END

#endif // BAM_ENABLE_QT_EDITOR
