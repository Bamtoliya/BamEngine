#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace Editor
{
    struct QtShellPanelEntry
    {
        std::string CategoryKey;
        std::string DisplayName;
        bool IsOpen = false;
        std::function<void(bool)> SetOpen;
    };

    struct QtShellFooterSnapshot
    {
        std::string StatusSummary;
        std::size_t NotificationCount = 0;
        bool NotificationHistoryOpen = false;
        bool IsCompilingModule = false;
        bool AutoCompileEnabled = false;
        bool AutoReloadEnabled = false;
        int ReloadIndex = 0;
        float UIScale = 1.0f;
        float FontSize = 18.0f;
    };

    // QtEditorShellWindow가 무거운 ImGui/HotReload 싱글턴에 직접 의존하지 않도록 주입하는 순수 C++ 콜백 묶음.
    struct QtShellCallbacks
    {
        std::function<void()> OnCloseRequested;
        std::function<void()> OnImportAsset;
        std::function<void()> OnLoadResourceFile;
        std::function<void()> OnOpenShortcutSettings;
        std::function<void()> OnOpenGraphicSettings;
        std::function<void()> OnOpenPluginManager;
        std::function<void()> OnOpenNewContentBrowser;
        std::function<std::vector<QtShellPanelEntry>()> QueryPanelEntries;
        std::function<std::string()> QueryCurrentLanguage;
        std::function<void(const std::string&)> OnChangeLanguage;
        std::function<QtShellFooterSnapshot()> QueryFooterSnapshot;
        std::function<void()> OnToggleNotificationHistory;
        std::function<void()> OnCompileModule;
        std::function<void(bool)> OnSetAutoCompile;
        std::function<void()> OnReloadModule;
        std::function<void(bool)> OnSetAutoReload;
        std::function<void()> OnReloadShaders;
    };
}
