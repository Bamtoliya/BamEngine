#pragma once

#include "Editor_Includes.h"
#include "ProjectDescriptor.h"
#include "ProjectContentMounts.h"
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

struct SDL_Window;

BEGIN(Editor)

struct ProjectSessionCreateInfo
{
    std::filesystem::path SelectedProjectFile;
};

enum class EProjectStartupScene { None, Pending, Opened, Empty, Recovered, Failed };

struct ProjectSwitchResult
{
    bool Succeeded = false;
    bool Cancelled = false;
    bool FellBackToEmptyScene = false;
    EProjectStartupScene StartupScene = EProjectStartupScene::None;
    std::string ErrorMessage;
    std::filesystem::path ProjectFilePath;
    std::filesystem::path ProjectRoot;
};

// Return true to proceed (discard unsaved edits / stop PIE), false to cancel switching.
using ConfirmProjectSwitchCallback = std::function<bool(bool hasUnsavedChanges, bool pieActive)>;

struct ProjectSwitchOptions
{
    bool StopPIEAutomatically = true;
    bool AllowUnsavedDiscardWithoutPrompt = false;
    ConfirmProjectSwitchCallback ConfirmCallback;
    // SwitchProject가 Pending을 반환한 경우에만 호출한다.
    std::function<void(const ProjectSwitchResult&)> OnSceneFinished;
};

class ProjectSessionManager final : public Base
{
    DECLARE_SINGLETON(ProjectSessionManager)

#pragma region Constructor&Destructor
private:
    ProjectSessionManager() = default;
    ~ProjectSessionManager() override = default;
    EResult Initialize(void* arg = nullptr);
public:
    void Free() override;
#pragma endregion

#pragma region Project Lifecycle
public:
    // 시작 허브에서도 활성 세션이나 마운트를 만들지 않고 프로젝트를 생성한다.
    static ProjectSwitchResult CreateProjectFiles(const std::filesystem::path& targetDirectory,
        const std::string& projectName, Engine::EProjectTemplate projectTemplate, bool createCppModule);

    ProjectSwitchResult CreateProject(const std::filesystem::path& targetDirectory, const std::string& projectName,
        Engine::EProjectTemplate projectTemplate = Engine::EProjectTemplate::Empty,
        bool switchImmediately = true, const ProjectSwitchOptions& options = {}, bool createCppModule = false);

    ProjectSwitchResult SwitchProject(const std::filesystem::path& bamProjectOrRoot,
        const ProjectSwitchOptions& options = {});

    void SyncFromCurrentPlatformPath(const std::filesystem::path& selectedFile = {});
#pragma endregion

#pragma region External Content Mounts
public:
    bool AddContentMount(const std::string& name, const std::filesystem::path& folderPath,
        bool readOnly = true, bool showUnderAssets = false, std::string* outError = nullptr);
    bool RemoveContentMount(std::string_view name, std::string* outError = nullptr);
    bool UpdateContentMount(const std::string& name, const std::filesystem::path& folderPath,
        bool readOnly, bool showUnderAssets, std::string* outError = nullptr);
    bool SetContentMountFlags(std::string_view name, bool readOnly, bool showUnderAssets,
        std::string* outError = nullptr);
#pragma endregion

#pragma region Runtime Plugins & Engine Modules
public:
    [[nodiscard]] bool IsPluginEnabled(std::string_view pluginId) const;
    bool SetPluginEnabled(std::string_view pluginId, bool enabled, std::string* outError = nullptr);
    void SyncEnabledRuntimePlugins();
    [[nodiscard]] bool IsEditorPanelEnabledByProject(std::wstring_view panelName) const;
    [[nodiscard]] bool IsComponentEnabledByProject(std::string_view storageTypeName, std::string_view displayNameKey = {}) const;
    [[nodiscard]] static std::string FindOwningPluginIdForComponent(std::string_view storageTypeName, std::string_view displayNameKey = {});
    [[nodiscard]] static std::vector<std::wstring> GetAssociatedEditorPanelNames(std::string_view pluginId);
    [[nodiscard]] static std::vector<std::string> GetAssociatedComponentNames(std::string_view pluginId);
    [[nodiscard]] static std::vector<std::string> GetAssociatedSystemNames(std::string_view pluginId);
#pragma endregion

#pragma region Queries & Hooks
public:
    using ProjectSwitchedCallback = std::function<void(const Engine::ProjectDescriptor&, const std::filesystem::path&)>;

    [[nodiscard]] const Engine::ProjectDescriptor& GetActiveDescriptor() const { return m_ActiveDescriptor; }
    [[nodiscard]] const std::filesystem::path& GetActiveProjectFilePath() const { return m_ActiveProjectFilePath; }
    [[nodiscard]] const std::filesystem::path& GetActiveProjectRoot() const { return m_ActiveProjectRoot; }
    [[nodiscard]] bool HasActiveProjectFile() const { return !m_ActiveProjectFilePath.empty(); }
    [[nodiscard]] bool IsSwitching() const { return m_IsSwitching || m_StartupScenePending; }
    [[nodiscard]] std::string GetActiveProjectName() const;

    void SetWindow(SDL_Window* window) { m_Window = window; }
    void SetOnProjectSwitched(ProjectSwitchedCallback callback) { m_OnProjectSwitched = std::move(callback); }
#pragma endregion

private:
    bool HasUnsavedEditorChanges() const;
    bool QuiesceBackgroundWork();
    void ClearEditorStateAndPanels();
    bool UnloadSceneAndProjectResources(std::string& error);
    void WaitForGPUIdle();
    void RebindPathsAndMounts(const std::filesystem::path& newProjectRoot,
        const std::filesystem::path& newAssetRoot, const Engine::ProjectDescriptor& descriptor);
    EProjectStartupScene LoadStartupSceneOrFallback(const std::filesystem::path& newAssetRoot,
        const ProjectSwitchOptions& options);
    ProjectSwitchResult FinishProjectSwitch(EProjectStartupScene scene);
    bool CommitContentMounts(Engine::ProjectDescriptor candidate, std::string* outError);
    void SyncEditorPanelsForActiveProject() const;
    void RefreshContentBrowser(const std::filesystem::path& newAssetRoot, bool navigateToRoot);
    void UpdateWindowTitle() const;

private:
    Engine::ProjectDescriptor m_ActiveDescriptor;
    Engine::ProjectContentMounts m_ProjectMounts;
    std::filesystem::path m_ActiveProjectFilePath;
    std::filesystem::path m_ActiveProjectRoot;
    std::unordered_set<std::string> m_ExplicitlyDisabledPlugins;
    SDL_Window* m_Window = nullptr;
    ProjectSwitchedCallback m_OnProjectSwitched;
    bool m_IsSwitching = false;
    bool m_StartupScenePending = false;
};

END
