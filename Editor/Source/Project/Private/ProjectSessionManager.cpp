#include "ProjectSessionManager.h"
#include "GameTemplateService.h"
#include "PlatformPath.h"
#include "Functions.h"
#include "ProjectStartupScene.h"
#include "EditorSettingsService.h"
#include "Application.h"
#include "ImGuiManager.h"
#include "ContentBrowserPanel.h"
#include "PIEManager.h"
#include "RecoveryManager.h"
#include "HotReloadManager.h"
#include "SelectionManager.h"
#include "EntityClipboard.h"
#include "AssetCache.h"
#include "AssetManager.h"
#include "PrefabModeManager.h"
#include "PickingManager.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SceneTransitionManager.h"
#include "RuntimePluginManager.h"
#include "ReflectionRegistry.h"
#include "RuntimeSystemRegistry.h"
#include "EditorPanelRegistry.h"
#include "GraphGameplayApi.h"
#include "ResourceManager.h"
#include "AsyncResourceLoader.h"
#include "ResourceStreamer.h"
#include "Renderer.h"
#include "LocalizationManager.h"
#include "Unicode.h"
#include "Logger.h"
#if BAM_WITH_EDITOR_AUTOMATION
#include "EditorBridgeCommandRegistry.h"
#endif
#include <archive/JsonArchive.h>
#include <SDL3/SDL.h>
#include "ResourcePreloader.h"

#ifdef _WIN32
#include "DirectX12RHI.h"
#endif
#if !defined(__EMSCRIPTEN__)
#include "VulkanRHI.h"
#endif

#include <algorithm>
#include <chrono>
#include <thread>

namespace
{
    std::string FormatMountPathForDescriptor(const std::filesystem::path& projectRoot, const std::filesystem::path& folderPath)
    {
        const std::filesystem::path normalizedFolder = Engine::PlatformPath::Normalize(folderPath);
        if (!projectRoot.empty())
        {
            std::error_code ec;
            const std::filesystem::path rel = std::filesystem::relative(normalizedFolder, projectRoot, ec);
            if (!ec && !rel.empty() && !rel.is_absolute())
            {
                const std::string relStr = rel.generic_string();
                // Keep relative path only when it stays reasonably close (not crossing drives or deep parent chains).
                if (!relStr.starts_with("../../.."))
                    return relStr;
            }
        }
        return Engine::NormalizePath(Engine::PathToUtf8(normalizedFolder));
    }

    bool EqualsAsciiIgnoreCase(std::string_view lhs, std::string_view rhs)
    {
        if (lhs.size() != rhs.size())
            return false;
        for (size_t i = 0; i < lhs.size(); ++i)
        {
            char a = lhs[i];
            char b = rhs[i];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b)
                return false;
        }
        return true;
    }
}

IMPLEMENT_SINGLETON(ProjectSessionManager)

#pragma region Constructor&Destructor
EResult ProjectSessionManager::Initialize(void* arg)
{
    const auto* info = static_cast<const ProjectSessionCreateInfo*>(arg);
    SyncFromCurrentPlatformPath(info ? info->SelectedProjectFile : std::filesystem::path{});
    return EResult::Success;
}

void ProjectSessionManager::Free()
{
    m_ProjectMounts.Clear();
    m_ExplicitlyDisabledPlugins.clear();
    m_OnProjectSwitched = nullptr;
    m_Window = nullptr;
    m_IsSwitching = false;
    m_StartupScenePending = false;
    __super::Free();
}
#pragma endregion

void ProjectSessionManager::SyncFromCurrentPlatformPath(const std::filesystem::path& selectedFile)
{
    m_ExplicitlyDisabledPlugins.clear();
    const std::filesystem::path currentRoot = Engine::PlatformPath::GetProjectRoot();
    if (currentRoot.empty())
    {
        m_ProjectMounts.Clear();
        m_ActiveDescriptor = {};
        m_ActiveProjectRoot.clear();
        m_ActiveProjectFilePath.clear();
        return;
    }

    m_ActiveProjectRoot = Engine::PlatformPath::Normalize(currentRoot);
    const auto foundFile = Engine::ProjectDescriptor::FindProjectFile(selectedFile.empty() ? m_ActiveProjectRoot : selectedFile);
    if (!foundFile.empty())
    {
        Engine::ProjectDescriptor desc;
        if (Engine::ProjectDescriptor::LoadFromFile(foundFile, desc))
        {
            m_ActiveDescriptor = std::move(desc);
            m_ActiveProjectFilePath = foundFile;
            m_ProjectMounts.Replace(m_ActiveDescriptor.ResolveContentMounts(m_ActiveProjectRoot));
            SyncEnabledRuntimePlugins();
            return;
        }
    }

    m_ProjectMounts.Clear();
    m_ActiveProjectFilePath.clear();
    m_ActiveDescriptor = {};
    if (EditorSettingsService::IsCreated() && !EditorSettingsService::Get().GetProjectSettings().ProjectName.empty())
        m_ActiveDescriptor.ProjectName = EditorSettingsService::Get().GetProjectSettings().ProjectName;
    else
        m_ActiveDescriptor.ProjectName = m_ActiveProjectRoot.filename().string();
}

std::string ProjectSessionManager::GetActiveProjectName() const
{
    if (!m_ActiveDescriptor.ProjectName.empty())
        return m_ActiveDescriptor.ProjectName;
    if (!m_ActiveProjectRoot.empty())
        return m_ActiveProjectRoot.filename().string();
    return "Untitled";
}

static ProjectSwitchResult ScaffoldProjectFiles(const std::filesystem::path& targetDirectory,
    const std::string& projectName, Engine::EProjectTemplate projectTemplate, bool createCppModule)
{
    ProjectSwitchResult result;
    GameTemplateCreateOptions options;
    options.TargetDirectory = targetDirectory;
    options.ProjectName = projectName;
    options.TemplateEnum = projectTemplate;
    options.CreateCppModule = createCppModule;
    options.RejectExistingNonEmptyDirectory = true;

    const auto created = GameTemplateService::CreateProjectFromTemplate(options);
    if (!created)
    {
        result.ErrorMessage = created.ErrorMessage.empty() ? "Failed to scaffold new project." : created.ErrorMessage;
        return result;
    }

    result.Succeeded = true;
    result.ProjectFilePath = created.ProjectFilePath;
    result.ProjectRoot = created.ProjectRoot;
    return result;
}

ProjectSwitchResult ProjectSessionManager::CreateProjectFiles(const std::filesystem::path& targetDirectory,
    const std::string& projectName, Engine::EProjectTemplate projectTemplate, bool createCppModule)
{
    auto result = ScaffoldProjectFiles(targetDirectory, projectName, projectTemplate, createCppModule);
    if (result.Succeeded && EditorSettingsService::IsCreated())
        EditorSettingsService::Get().RecordRecentProject(projectName, result.ProjectFilePath);
    return result;
}

ProjectSwitchResult ProjectSessionManager::CreateProject(const std::filesystem::path& targetDirectory,
    const std::string& projectName, Engine::EProjectTemplate projectTemplate,
    bool switchImmediately, const ProjectSwitchOptions& options, bool createCppModule)
{
    if (!switchImmediately)
        return CreateProjectFiles(targetDirectory, projectName, projectTemplate, createCppModule);

    auto result = ScaffoldProjectFiles(targetDirectory, projectName, projectTemplate, createCppModule);
    if (!result.Succeeded)
        return result;
    return SwitchProject(result.ProjectFilePath, options);
}

static bool OpenEmptyProjectScene(bool rememberScene)
{
    if (!Engine::SceneManager::IsCreated() || (PIEManager::IsCreated() && !PIEManager::Get().IsEditing()))
        return false;
    if (Engine::SceneManager::Get().NewScene() != EResult::Success)
        return false;
    if (Application::IsCreated())
        Application::Get().AdoptSceneDocument({}, rememberScene);
    return true;
}

ProjectSwitchResult ProjectSessionManager::SwitchProject(const std::filesystem::path& bamProjectOrRoot, const ProjectSwitchOptions& options)
{
    ProjectSwitchResult result;
    if (IsSwitching() || (ImGuiManager::IsCreated() && ImGuiManager::Get().IsSceneLoading()))
    {
        result.ErrorMessage = "A project switch is already in progress.";
        return result;
    }

    // -------------------------------------------------------------------------
    // Step 1: Pre-validation & user confirmation (cancellable; touches no state)
    // -------------------------------------------------------------------------
    if (bamProjectOrRoot.empty())
    {
        result.ErrorMessage = "Project path is empty.";
        return result;
    }

    std::error_code ec;
    const std::filesystem::path normalizedInput = Engine::PlatformPath::Normalize(bamProjectOrRoot);
    const std::filesystem::path projectFile = Engine::ProjectDescriptor::FindProjectFile(normalizedInput);

    Engine::ProjectDescriptor candidateDescriptor;
    std::filesystem::path newProjectRoot;

    if (!projectFile.empty())
    {
        std::string loadError;
        if (!Engine::ProjectDescriptor::LoadFromFile(projectFile, candidateDescriptor, &loadError))
        {
            result.ErrorMessage = loadError.empty() ? "Failed to load .bamproject descriptor." : loadError;
            return result;
        }
        newProjectRoot = Engine::PlatformPath::Normalize(projectFile.parent_path());
    }
    else if (std::filesystem::is_directory(normalizedInput, ec) &&
             std::filesystem::exists(normalizedInput / "Config" / "Project.json", ec))
    {
        // Legacy single-root project directory fallback
        newProjectRoot = normalizedInput;
        candidateDescriptor.ProjectName = newProjectRoot.filename().string();
        candidateDescriptor.AssetDirectory = "Assets";
    }
    else
    {
        result.ErrorMessage = "Target path is neither a valid .bamproject file nor a project directory with Config/Project.json.";
        return result;
    }

    if (!std::filesystem::is_directory(newProjectRoot, ec))
    {
        result.ErrorMessage = "Target project root directory does not exist.";
        return result;
    }

    const std::filesystem::path newAssetRoot = candidateDescriptor.ResolveAssetRoot(newProjectRoot);
    if (!std::filesystem::exists(newAssetRoot, ec))
    {
        std::filesystem::create_directories(newAssetRoot, ec);
        if (ec)
        {
            result.ErrorMessage = "Target project AssetDirectory is not accessible: " + ec.message();
            return result;
        }
    }

    // 분리한 씬에 다른 소유자가 남은 상태에서는 PIE나 현재 문서를 정리하지 않는다.
    if (Application::IsCreated() && !Application::Get().GetSceneRetirement().TryRelease())
    {
        result.ErrorMessage = LOCAL("ProjectHub.SceneRetained");
        return result;
    }

    // 직접 호출이나 승인 후 재진입에도 씬 폐기 승인을 프리팹에 적용하지 않는다.
    if (PrefabModeManager::IsCreated() && PrefabModeManager::Get().IsInPrefabMode())
    {
        result.ErrorMessage = LOCAL("ProjectHub.ExitPrefabFirst");
        return result;
    }

    const bool pieActive = PIEManager::IsCreated() && !PIEManager::Get().IsEditing();
    const bool hasUnsaved = HasUnsavedEditorChanges();

    if (hasUnsaved || pieActive)
    {
        if (options.ConfirmCallback)
        {
            if (!options.ConfirmCallback(hasUnsaved, pieActive))
            {
                result.Cancelled = true;
                return result;
            }
        }
        else if (hasUnsaved && !options.AllowUnsavedDiscardWithoutPrompt)
        {
            result.Cancelled = true;
            result.ErrorMessage = "Unsaved changes must be confirmed before switching projects.";
            return result;
        }
    }

    if (pieActive)
    {
        if (options.StopPIEAutomatically)
        {
            PIEManager::Get().Stop();
            if (!PIEManager::Get().IsEditing())
            {
                result.Cancelled = true;
                result.ErrorMessage = LOCAL("ProjectHub.StopPlayFailed");
                return result;
            }
        }
        else
        {
            result.Cancelled = true;
            result.ErrorMessage = "Play-In-Editor must be stopped before switching projects.";
            return result;
        }
    }

    if (Application::IsCreated() && EditorSettingsService::IsCreated())
        Application::Get().CaptureAndSaveEditorWorkspace();

    m_IsSwitching = true;
    struct SwitchGuard { bool& Flag; ~SwitchGuard() { Flag = false; } } guard{ m_IsSwitching };

    BAM_LOG(Info, "Editor", "Project", "Switching active project to \"{}\" ({})",
        candidateDescriptor.ProjectName, Engine::NormalizePath(Engine::PathToUtf8(Engine::PlatformPath::Normalize(newProjectRoot))));

    // -------------------------------------------------------------------------
    // Step 2: Drain background work before closing the old project's documents.
    // -------------------------------------------------------------------------
    if (!QuiesceBackgroundWork())
    {
        result.ErrorMessage = LOCAL("ProjectHub.BackgroundBusy");
        return result;
    }
    if (ImGuiManager::IsCreated() && !ImGuiManager::Get().CloseProjectResourceDocuments())
    {
        result.ErrorMessage = LOCAL("ProjectHub.ResourceCloseFailed");
        return result;
    }

    // -------------------------------------------------------------------------
    // Step 3: Clear editor state, history, selection, clipboard, and caches
    // -------------------------------------------------------------------------
    ClearEditorStateAndPanels();

    // -------------------------------------------------------------------------
    // Step 4: Unload scene, wait for GPU idle, unload project/mount resources
    // -------------------------------------------------------------------------
    if (!UnloadSceneAndProjectResources(result.ErrorMessage))
        return result;

    Engine::GraphGameplayLibrary::ResetSessionState();

    // 기존 루트를 떠날 수 있을 때까지 감시와 복구 잠금을 유지한다.
    if (HotReloadManager::IsCreated())
        HotReloadManager::Get().QuiesceProjectHotReload();
    if (RecoveryManager::IsCreated())
        RecoveryManager::Get().OnShutdown();
    if (ImGuiManager::IsCreated())
        ImGuiManager::Get().GetPluginHost().Clear();

    // -------------------------------------------------------------------------
    // Step 5: Rebind PlatformPath roots, mounts, cache/Temp/Logs directories
    // -------------------------------------------------------------------------
    RebindPathsAndMounts(newProjectRoot, newAssetRoot, candidateDescriptor);
    if (AssetManager::IsCreated())
        AssetManager::Get().RebuildAssetIdentityIndex(newAssetRoot);

    // -------------------------------------------------------------------------
    // Step 6: Reload EditorSettingsService & project localization
    // -------------------------------------------------------------------------
    if (EditorSettingsService::IsCreated())
    {
        EditorSettingsService::Get().ReloadProjectSettings(newProjectRoot);
        if (ImGuiManager::IsCreated())
            ImGuiManager::Get().RestoreWorkspace(EditorSettingsService::Get().GetWorkspace());
    }
    if (Engine::LocalizationManager::IsCreated())
    {
        Engine::LocalizationManager::Get().ReloadProjectData();
    }

    // -------------------------------------------------------------------------
    // Step 7: Rebind C++ project module/hot-reload, restart recovery, refresh browser, load startup scene
    // -------------------------------------------------------------------------
    const bool moduleReady = !HotReloadManager::IsCreated() ||
        HotReloadManager::Get().RebindForProject(newProjectRoot, candidateDescriptor) == EResult::Success;

    if (RecoveryManager::IsCreated())
    {
        RecoveryManagerDesc recoveryDesc{ newProjectRoot };
        RecoveryManager::Get().Initialize(&recoveryDesc);
    }

    if (ImGuiManager::IsCreated())
    {
        const std::filesystem::path preferencesPath = EditorSettingsService::IsCreated()
            ? EditorSettingsService::Get().GetPreferencesPath() : std::filesystem::path{};
        ImGuiManager::Get().GetPluginHost().Initialize(
            Engine::PlatformPath::GetExecutableDirectory(), newProjectRoot, preferencesPath);
    }

    RefreshContentBrowser(newAssetRoot, true);

    // 새 루트가 적용된 뒤의 실패도 실제 활성 프로젝트를 표시한다.
    m_ActiveDescriptor = std::move(candidateDescriptor);
    m_ActiveProjectFilePath = projectFile;
    m_ActiveProjectRoot = newProjectRoot;

    UpdateWindowTitle();

    if (EditorSettingsService::IsCreated())
    {
        const std::filesystem::path recentTarget = !m_ActiveProjectFilePath.empty() ? m_ActiveProjectFilePath : m_ActiveProjectRoot;
        EditorSettingsService::Get().RecordRecentProject(m_ActiveDescriptor.ProjectName, recentTarget);
    }

    if (!moduleReady)
    {
        // 등록되지 않은 컴포넌트를 가진 시작 씬은 읽지 않고 마지막 편집 경로도 보존한다.
        result.StartupScene = EProjectStartupScene::Failed;
        result.ProjectFilePath = m_ActiveProjectFilePath;
        result.ProjectRoot = m_ActiveProjectRoot;
        result.ErrorMessage = LOCAL("ProjectHub.ModuleLoadFailed");
        result.FellBackToEmptyScene = OpenEmptyProjectScene(false);
        return result;
    }

    result.StartupScene = LoadStartupSceneOrFallback(newAssetRoot, options);
    if (result.StartupScene != EProjectStartupScene::Pending)
        return FinishProjectSwitch(result.StartupScene);

    m_StartupScenePending = true;
    result.ProjectFilePath = m_ActiveProjectFilePath;
    result.ProjectRoot = m_ActiveProjectRoot;
    return result;
}

ProjectSwitchResult ProjectSessionManager::FinishProjectSwitch(EProjectStartupScene scene)
{
    ProjectSwitchResult result;
    result.StartupScene = scene;
    result.FellBackToEmptyScene = scene == EProjectStartupScene::Empty || scene == EProjectStartupScene::Recovered;
    result.Succeeded = scene == EProjectStartupScene::Opened || result.FellBackToEmptyScene;
    result.ProjectFilePath = m_ActiveProjectFilePath;
    result.ProjectRoot = m_ActiveProjectRoot;
    if (!result.Succeeded)
    {
        BAM_LOG(Error, "Editor", "Project", "No editable scene available for project {}", m_ActiveDescriptor.ProjectName);
        return result;
    }

    if (m_OnProjectSwitched)
        m_OnProjectSwitched(m_ActiveDescriptor, m_ActiveProjectRoot);
    BAM_LOG(Info, "Editor", "Project", "Project switch complete: \"{}\" (fallbackEmptyScene={})",
        m_ActiveDescriptor.ProjectName, result.FellBackToEmptyScene ? "true" : "false");
    return result;
}

bool ProjectSessionManager::HasUnsavedEditorChanges() const
{
    if (Application::IsCreated())
    {
        auto& app = Application::Get();
        if (!app.GetDocuments().GetModifiedDocumentIds().empty())
            return true;
        if (app.GetEditHistory().HasUnsavedChanges())
            return true;
    }

    return ImGuiManager::IsCreated() && ImGuiManager::Get().HasUnsavedResourceChanges();
}

bool ProjectSessionManager::QuiesceBackgroundWork()
{
    if (ImGuiManager::IsCreated())
        ImGuiManager::Get().CancelResourceOpens();

    // Drain bounded pending async resource loads before unloading project resources.
    if (Engine::AsyncResourceLoader::IsCreated())
    {
        auto& loader = Engine::AsyncResourceLoader::Get();

        if (!loader.CancelAllAndWaitIdle(std::chrono::milliseconds(200)))
            return false;
    }

    if (Engine::ResourceStreamer::IsCreated())
    {
        auto& streamer = Engine::ResourceStreamer::Get();

        const auto deadline = std::chrono::steady_clock::now() +
            std::chrono::milliseconds(200);

        while (streamer.IsBusy() &&
            std::chrono::steady_clock::now() < deadline)
        {
            streamer.Update(16.0);

            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        if (streamer.IsBusy())
            return false;
    }

    return !Engine::ResourcePreloader::IsAnyActive();
}

void ProjectSessionManager::ClearEditorStateAndPanels()
{
    if (ImGuiManager::IsCreated())
        ImGuiManager::Get().NotifyBeforeSceneUnload();

    if (Application::IsCreated())
    {
        Application::Get().GetEditHistory().Clear();
    }

    EntityClipboard::Clear();

    if (SelectionManager::IsCreated())
    {
        auto& selection = SelectionManager::Get();
        selection.ClearSelection(true);
        selection.SetSelectedAsset({});
        selection.SetSelectedResource({});
    }

    if (Engine::PickingManager::IsCreated())
    {
        Engine::PickingManager::Get().ClearState();
    }

    if (AssetCache::IsCreated())
    {
        AssetCache::Get().ClearAll();
    }
}

bool ProjectSessionManager::UnloadSceneAndProjectResources(std::string& error)
{
    auto* retirement = Application::IsCreated() ? &Application::Get().GetSceneRetirement() : nullptr;
    if (Engine::SceneManager::IsCreated())
    {
        auto& sceneMgr = Engine::SceneManager::Get();
        if (retirement && !retirement->Begin(sceneMgr))
        {
            error = LOCAL("ProjectHub.SceneRetained");
            return false;
        }
        sceneMgr.CancelAsyncLoadScene();
        if (sceneMgr.UnloadAllAdditiveScenes() != EResult::Success || sceneMgr.CloseScene() != EResult::Success)
        {
            if (retirement)
                retirement->KeepDetachedOnly(sceneMgr);
            error = LOCAL("ProjectHub.SceneUnloadFailed");
            return false;
        }
    }

    Engine::SceneTransitionManager::Destroy();

    // SceneDocument가 쥔 이전 Scene* 참조를 GPU 대기 및 프로젝트 리소스 해제 전에 놓는다.
    if (Application::IsCreated())
    {
        Application::Get().AdoptSceneDocument({}, false);
    }

    if (Engine::Renderer::IsCreated())
    {
        Engine::Renderer::Get().ClearAllRenderQueues();
    }

    WaitForGPUIdle();

    if (retirement && !retirement->TryRelease())
    {
        error = LOCAL("ProjectHub.SceneRetained");
        return false;
    }

    if (Engine::ResourceManager::IsCreated())
    {
        auto& resources = Engine::ResourceManager::Get();

        resources.FlushDeferredDeletes();

        resources.UnloadProjectScopedResources();

        resources.FlushDeferredDeletes();
    }

    // Unload active project's C++ module DLL only after scene unload and GPU idle to avoid dangling pointers.
    if (HotReloadManager::IsCreated() && HotReloadManager::Get().UnloadProjectModule() != EResult::Success)
    {
        error = LOCAL("ProjectHub.ModuleUnloadFailed");
        return false;
    }
    return true;
}

void ProjectSessionManager::WaitForGPUIdle()
{
    if (!Engine::Renderer::IsCreated())
        return;

    auto& renderer = Engine::Renderer::Get();
    Engine::RHI* rhi = renderer.GetRHI();
    if (!rhi)
        return;

    switch (renderer.GetRHIType())
    {
#ifdef _WIN32
    case Engine::ERHIType::DirectX12:
        if (auto* dxRhi = dynamic_cast<Engine::DirectX12RHI*>(rhi))
            dxRhi->WaitForGPU();
        break;
#endif
    case Engine::ERHIType::SDLGPU:
        if (auto* device = reinterpret_cast<SDL_GPUDevice*>(rhi->GetNativeRHI()))
            SDL_WaitForGPUIdle(device);
        break;
#if !defined(__EMSCRIPTEN__)
    case Engine::ERHIType::Vulkan:
        if (auto* vkRhi = dynamic_cast<Engine::VulkanRHI*>(rhi))
            (void)vkRhi->WaitForGPU();
        break;
#endif
    default:
        break;
    }
}

void ProjectSessionManager::RebindPathsAndMounts(const std::filesystem::path& newProjectRoot,
    const std::filesystem::path& newAssetRoot, const Engine::ProjectDescriptor& descriptor)
{
    // Lock EngineRoot / EngineResourceRoot before rebinding ProjectRoot
    // so Engine:// and registered virtual schemes remain anchored to the engine installation.
    const std::filesystem::path engineRoot = Engine::PlatformPath::GetEngineRoot();
    if (!engineRoot.empty())
        Engine::PlatformPath::SetEngineRoot(engineRoot);

    const std::filesystem::path engineResRoot = Engine::PlatformPath::GetEngineResourceRoot();
    if (!engineResRoot.empty())
        Engine::PlatformPath::SetEngineResourceRoot(engineResRoot);

    Engine::PlatformPath::SetProjectRoot(newProjectRoot);
    Engine::PlatformPath::SetProjectAssetRoot(newAssetRoot);

    m_ProjectMounts.Replace(descriptor.ResolveContentMounts(newProjectRoot));
    m_ExplicitlyDisabledPlugins.clear();
    SyncEnabledRuntimePlugins();

    std::error_code ec;
    std::filesystem::create_directories(newProjectRoot / ".bam" / "cache", ec);
    std::filesystem::create_directories(newProjectRoot / "Temp", ec);
    std::filesystem::create_directories(newProjectRoot / "Logs", ec);
}

static EProjectStartupScene FallbackToEmptyScene(bool recovering)
{
    if (!OpenEmptyProjectScene(true))
        return EProjectStartupScene::Failed;
    return recovering ? EProjectStartupScene::Recovered : EProjectStartupScene::Empty;
}

EProjectStartupScene ProjectSessionManager::LoadStartupSceneOrFallback(
    const std::filesystem::path& newAssetRoot, const ProjectSwitchOptions& options)
{
    if (!Engine::SceneManager::IsCreated())
        return EProjectStartupScene::Failed;

    const auto* settings = EditorSettingsService::IsCreated() ? &EditorSettingsService::Get() : nullptr;
    const auto sceneToLoad = StartupScene::ForSwitch(
        settings ? settings->GetWorkspace().LastScenePath : "",
        settings ? settings->GetProjectSettings().StartupScenePath : "", m_ActiveProjectRoot, newAssetRoot);

    if (!sceneToLoad.empty())
    {
        // 에디터의 씬 열기 경로(누락 리소스 복구 모달, 로딩 창, 문서 등록 포함)를 우선 사용한다.
        if (ImGuiManager::IsCreated())
        {
            auto onFinished = [notify = options.OnSceneFinished](bool opened)
            {
                if (!ProjectSessionManager::IsCreated())
                    return;
                auto& session = ProjectSessionManager::Get();
                if (!session.m_StartupScenePending)
                    return;
                const auto scene = opened ? EProjectStartupScene::Opened : FallbackToEmptyScene(true);
                const auto result = session.FinishProjectSwitch(scene);
                session.m_StartupScenePending = false;
                if (notify)
                    notify(result);
            };
            if (ImGuiManager::Get().RestoreSceneOnStartup(sceneToLoad, std::move(onFinished)))
                return EProjectStartupScene::Pending;
        }

        archive::JsonArchive reader;
        if (reader.LoadFromFile(sceneToLoad) &&
            Engine::SceneManager::Get().LoadScene(reader, sceneToLoad.wstring()) == EResult::Success)
        {
            if (Application::IsCreated())
                Application::Get().AdoptSceneDocument(sceneToLoad);
            return EProjectStartupScene::Opened;
        }

        BAM_LOG(Warn, "Editor", "Project", "Failed to load startup scene ({}); falling back to empty scene.",
            Engine::NormalizePath(Engine::PathToUtf8(Engine::PlatformPath::Normalize(sceneToLoad))));
    }

    return FallbackToEmptyScene(!sceneToLoad.empty());
}

bool ProjectSessionManager::AddContentMount(const std::string& name, const std::filesystem::path& folderPath,
    bool readOnly, bool showUnderAssets, std::string* outError)
{
    if (!Engine::ProjectContentMounts::IsValidAlias(name))
    {
        if (outError) *outError = "Invalid mount alias name.";
        return false;
    }

    std::error_code ec;
    const std::filesystem::path normalizedFolder = Engine::PlatformPath::Normalize(folderPath);
    if (normalizedFolder.empty() || !std::filesystem::is_directory(normalizedFolder, ec))
    {
        if (outError) *outError = "Mount target folder does not exist.";
        return false;
    }

    for (const auto& existing : m_ActiveDescriptor.ContentMounts)
    {
        if (EqualsAsciiIgnoreCase(existing.Name, name))
        {
            if (outError) *outError = "A content mount with that name already exists.";
            return false;
        }
    }

    auto candidate = m_ActiveDescriptor;
    candidate.ContentMounts.push_back({ name, FormatMountPathForDescriptor(m_ActiveProjectRoot, normalizedFolder),
        readOnly, showUnderAssets });
    return CommitContentMounts(std::move(candidate), outError);
}

bool ProjectSessionManager::RemoveContentMount(std::string_view name, std::string* outError)
{
    auto candidate = m_ActiveDescriptor;
    const auto it = std::find_if(candidate.ContentMounts.begin(), candidate.ContentMounts.end(),
        [name](const Engine::ProjectMountEntry& entry) { return EqualsAsciiIgnoreCase(entry.Name, name); });
    if (it == candidate.ContentMounts.end())
    {
        if (outError) *outError = "Content mount not found.";
        return false;
    }

    candidate.ContentMounts.erase(it);
    return CommitContentMounts(std::move(candidate), outError);
}

bool ProjectSessionManager::UpdateContentMount(const std::string& name, const std::filesystem::path& folderPath,
    bool readOnly, bool showUnderAssets, std::string* outError)
{
    auto candidate = m_ActiveDescriptor;
    auto it = std::find_if(candidate.ContentMounts.begin(), candidate.ContentMounts.end(),
        [&name](const Engine::ProjectMountEntry& entry) { return EqualsAsciiIgnoreCase(entry.Name, name); });
    if (it == candidate.ContentMounts.end())
    {
        if (outError) *outError = "Content mount not found.";
        return false;
    }

    std::error_code ec;
    const std::filesystem::path normalizedFolder = Engine::PlatformPath::Normalize(folderPath);
    if (normalizedFolder.empty() || !std::filesystem::is_directory(normalizedFolder, ec))
    {
        if (outError) *outError = "Mount target folder does not exist.";
        return false;
    }

    if (!Engine::ProjectContentMounts::IsValidAlias(it->Name))
    {
        if (outError) *outError = "Invalid mount alias name.";
        return false;
    }
    it->Path = FormatMountPathForDescriptor(m_ActiveProjectRoot, normalizedFolder);
    it->ReadOnly = readOnly;
    it->ShowUnderAssets = showUnderAssets;
    return CommitContentMounts(std::move(candidate), outError);
}

bool ProjectSessionManager::SetContentMountFlags(std::string_view name, bool readOnly, bool showUnderAssets,
    std::string* outError)
{
    for (const auto& mount : m_ActiveDescriptor.ResolveContentMounts(m_ActiveProjectRoot))
    {
        if (EqualsAsciiIgnoreCase(mount.Name, name))
            return UpdateContentMount(mount.Name, mount.RootPath, readOnly, showUnderAssets, outError);
    }

    if (outError) *outError = "Content mount not found.";
    return false;
}

bool ProjectSessionManager::CommitContentMounts(Engine::ProjectDescriptor candidate, std::string* outError)
{
    auto file = m_ActiveProjectFilePath;
    if (file.empty())
    {
        if (m_ActiveProjectRoot.empty())
        {
            if (outError) *outError = "No active project root.";
            return false;
        }
        file = m_ActiveProjectRoot / (GetActiveProjectName() + ".bamproject");
    }

    // Publish only after persistence succeeds, preserving the active aliases on failure.
    if (!Engine::ProjectDescriptor::SaveToFile(file, candidate, outError))
        return false;

    m_ActiveDescriptor = std::move(candidate);
    m_ActiveProjectFilePath = std::move(file);
    m_ProjectMounts.Replace(m_ActiveDescriptor.ResolveContentMounts(m_ActiveProjectRoot));
    RefreshContentBrowser({}, false);
    return true;
}

namespace
{
    std::string StripComponentTypeQualifiers(std::string_view typeName)
    {
        constexpr std::string_view kStructPrefix = "struct ";
        constexpr std::string_view kClassPrefix = "class ";
        if (typeName.starts_with(kStructPrefix))
            typeName.remove_prefix(kStructPrefix.size());
        else if (typeName.starts_with(kClassPrefix))
            typeName.remove_prefix(kClassPrefix.size());
        if (const std::size_t sep = typeName.rfind("::"); sep != std::string_view::npos)
            typeName.remove_prefix(sep + 2);
        return std::string(typeName);
    }

    std::string FindOwningPluginIdForPanel(std::wstring_view panelName)
    {
        if (std::string owner = EditorPanelRegistry::FindPanelOwner(panelName); !owner.empty())
            return owner;
        return {};
    }

    std::vector<std::filesystem::path> BuildEditorRuntimePluginExtraRoots()
    {
        const auto exeDir = Engine::PlatformPath::GetExecutableDirectory();
        if (exeDir.empty())
            return {};
        return { exeDir / L"Plugins", exeDir / L"BuiltinPlugins" };
    }

    entt::registry* TryGetActiveSceneRegistry()
    {
        if (!Engine::SceneManager::IsCreated())
            return nullptr;
        if (auto* scene = Engine::SceneManager::Get().GetCurrentScene())
            return &scene->GetRegistry();
        return nullptr;
    }
}

std::string ProjectSessionManager::FindOwningPluginIdForComponent(
    std::string_view storageTypeName, std::string_view displayNameKey)
{
    // 1. ReflectionRegistry에 동적 등록된 소유자 메타데이터 우선 조회
    if (std::string owner = Engine::ReflectionRegistry::Get().FindComponentOwner(storageTypeName, displayNameKey); !owner.empty())
        return owner;

    // 2. 언로드된 패키지 플러그인의 매니페스트 provides.components 폴백 조회
    if (ImGuiManager::IsCreated() && !storageTypeName.empty())
    {
        const std::string shortName = StripComponentTypeQualifiers(storageTypeName);
        auto& host = ImGuiManager::Get().GetPluginHost();
        for (std::size_t i = 0; i < host.GetCount(); ++i)
        {
            const auto& entry = host.GetEntry(i);
            if (entry.Id.empty() || entry.Provides.components.empty())
                continue;
            for (const auto& provided : entry.Provides.components)
            { 
                if (provided == storageTypeName || provided == shortName)
                    return entry.Id;
            }
        }
    }

    // 3. 컴파일 OFF된 내장 선택형 모듈이나 미로드 씬(UnknownComponentsComponent)용 최소 폴백
    const auto matches = [&](std::string_view token, std::string_view key) {
        return (!storageTypeName.empty() && storageTypeName.find(token) != std::string_view::npos) ||
            (!displayNameKey.empty() && displayNameKey == key);
    };

    if (matches("AvatarControllerComponent", "STRUCT_AVATAR_CONTROLLER") ||
        matches("Avatar2DComponent", "STRUCT_AVATAR_2D"))
        return "com.bam.avatar";
    if (matches("HealthComponent", "STRUCT_HEALTH") ||
        matches("HitboxComponent", "STRUCT_HITBOX") ||
        matches("AttackChallengeComponent", "STRUCT_ATTACK_CHALLENGE") ||
        matches("InteractableComponent", "STRUCT_INTERACTABLE"))
        return "com.bam.gameplay";
    if (matches("TilemapComponent", "STRUCT_TILEMAP"))
        return "com.bam.tilemap";
    if (matches("ActionTimelineComponent", "STRUCT_ACTION_TIMELINE"))
        return "com.bam.timeline";
    if (matches("AIControllerComponent", "STRUCT_AI_CONTROLLER") ||
        matches("AIPerceptionComponent", "STRUCT_AI_PERCEPTION"))
        return "com.bam.ai";
    if (matches("NavAgentComponent", "STRUCT_NAV_AGENT") ||
        matches("NavMeshLinkComponent", "STRUCT_NAV_MESH_LINK"))
        return "com.bam.navigation";
    if (matches("NetworkIdentityComponent", "STRUCT_NETWORK_IDENTITY") ||
        matches("NetworkTransformComponent", "STRUCT_NETWORK_TRANSFORM"))
        return "com.bam.network";
    if (matches("SplineFollowerComponent", "STRUCT_SPLINE_FOLLOWER"))
        return "com.bam.spline";
    if (matches("TerrainComponent", "STRUCT_TERRAIN") ||
        matches("LandscapeComponent", "STRUCT_LANDSCAPE"))
        return "com.bam.terrain";
    return {};
}

std::vector<std::wstring> ProjectSessionManager::GetAssociatedEditorPanelNames(std::string_view pluginId)
{
    return EditorPanelRegistry::GetPanelIdsByOwner(pluginId);
}

std::vector<std::string> ProjectSessionManager::GetAssociatedComponentNames(std::string_view pluginId)
{
    const auto rawNames = Engine::ReflectionRegistry::Get().GetComponentNamesByOwner(pluginId);
    std::vector<std::string> result;
    result.reserve(rawNames.size());
    for (const auto& raw : rawNames)
    {
        std::string shortName = StripComponentTypeQualifiers(raw);
        if (!shortName.empty() && std::ranges::find(result, shortName) == result.end())
            result.push_back(std::move(shortName));
    }
    return result;
}

std::vector<std::string> ProjectSessionManager::GetAssociatedSystemNames(std::string_view pluginId)
{
    return Engine::RuntimeSystemRegistry::GetSystemNamesByOwner(pluginId);
}

bool ProjectSessionManager::IsPluginEnabled(std::string_view pluginId) const
{
    if (pluginId.empty())
        return false;
    return std::any_of(m_ActiveDescriptor.EnabledPlugins.begin(), m_ActiveDescriptor.EnabledPlugins.end(),
        [pluginId](const std::string& id) { return id == pluginId; });
}

bool ProjectSessionManager::IsEditorPanelEnabledByProject(std::wstring_view panelName) const
{
    const std::string ownerId = FindOwningPluginIdForPanel(panelName);
    if (ownerId.empty())
        return true;

    if (m_ExplicitlyDisabledPlugins.contains(ownerId))
        return false;

    return IsPluginEnabled(ownerId);
}

bool ProjectSessionManager::IsComponentEnabledByProject(std::string_view storageTypeName, std::string_view displayNameKey) const
{
    const std::string ownerId = FindOwningPluginIdForComponent(storageTypeName, displayNameKey);
    if (ownerId.empty())
        return true;

    if (m_ExplicitlyDisabledPlugins.contains(ownerId))
        return false;

    return IsPluginEnabled(ownerId);
}

void ProjectSessionManager::SyncEditorPanelsForActiveProject() const
{
    if (!ImGuiManager::IsCreated())
        return;

    for (IImGui* panel : ImGuiManager::Get().GetImGuiPanels())
    {
        if (!panel)
            continue;
        if (!IsEditorPanelEnabledByProject(panel->GetName()) && panel->IsOpen())
            panel->SetOpen(false);
    }
}

void ProjectSessionManager::SyncEnabledRuntimePlugins()
{
    auto& runtimeMgr = Engine::RuntimePluginManager::Get();
    entt::registry* activeWorld = TryGetActiveSceneRegistry();

    // 이전 프로젝트에서 로드되어 있었으나 현재 프로젝트 enabledPlugins에 없는 플러그인은 언로드한다.
    const auto loadedIds = runtimeMgr.GetLoadedPluginIds();
    for (const auto& loadedId : loadedIds)
    {
        if (!IsPluginEnabled(loadedId))
            runtimeMgr.UnloadPlugin(loadedId, activeWorld);
    }

    if (!m_ActiveDescriptor.EnabledPlugins.empty())
    {
        const auto summary = runtimeMgr.LoadEnabledPlugins(
            m_ActiveProjectRoot, m_ActiveDescriptor.EnabledPlugins, BuildEditorRuntimePluginExtraRoots());
        for (const auto& err : summary.FailedPluginErrors)
            BAM_LOG(Warn, "Editor", "Plugin", "Runtime plugin load error during project sync: {}", err);
    }

    if (ImGuiManager::IsCreated())
    {
        auto& host = ImGuiManager::Get().GetPluginHost();
        for (std::size_t i = 0; i < host.GetCount(); ++i)
        {
            const auto& entry = host.GetEntry(i);
            if (!entry.HasEditorModule || !entry.HasRuntimeModule || entry.Id.empty())
                continue;
            const bool enabled = IsPluginEnabled(entry.Id);
            const bool loaded = host.GetStatus(i).IsLoaded;
            if (enabled && !loaded && entry.Status == EPluginCatalogStatus::Ready)
                host.Request(i, EPluginHostAction::Load);
            else if (!enabled && loaded)
                host.Request(i, EPluginHostAction::Unload);
        }
    }

    SyncEditorPanelsForActiveProject();
}

bool ProjectSessionManager::SetPluginEnabled(std::string_view pluginId, bool enabled, std::string* outError)
{
    if (pluginId.empty())
    {
        if (outError) *outError = "Plugin identifier is empty.";
        return false;
    }

    Engine::ProjectDescriptor candidate = m_ActiveDescriptor;
    if (enabled)
    {
        const bool alreadyPresent = std::any_of(candidate.EnabledPlugins.begin(), candidate.EnabledPlugins.end(),
            [pluginId](const std::string& id) { return id == pluginId; });
        if (!alreadyPresent)
            candidate.EnabledPlugins.emplace_back(pluginId);
    }
    else
    {
        std::erase_if(candidate.EnabledPlugins, [pluginId](const std::string& id) { return id == pluginId; });
    }

    auto file = m_ActiveProjectFilePath;
    if (file.empty())
    {
        if (m_ActiveProjectRoot.empty())
        {
            if (outError) *outError = "No active project root.";
            return false;
        }
        file = m_ActiveProjectRoot / (GetActiveProjectName() + ".bamproject");
    }

    if (!Engine::ProjectDescriptor::SaveToFile(file, candidate, outError))
        return false;

    m_ActiveDescriptor = std::move(candidate);
    m_ActiveProjectFilePath = std::move(file);

    if (enabled)
        m_ExplicitlyDisabledPlugins.erase(std::string(pluginId));
    else
        m_ExplicitlyDisabledPlugins.insert(std::string(pluginId));

    auto& runtimeMgr = Engine::RuntimePluginManager::Get();
    if (enabled)
    {
        if (!runtimeMgr.IsPluginLoaded(pluginId))
        {
            std::vector<std::filesystem::path> roots = BuildEditorRuntimePluginExtraRoots();
            const auto defaults = Engine::RuntimePluginManager::BuildDefaultSearchRoots(m_ActiveProjectRoot);
            roots.insert(roots.end(), defaults.begin(), defaults.end());
            std::vector<Engine::RuntimePluginManifest> discovered;
            Engine::RuntimePluginManager::DiscoverPlugins(roots, discovered);
            for (const auto& manifest : discovered)
            {
                if (manifest.Id == pluginId && manifest.HasRuntimeModules())
                {
                    std::string loadErr;
                    if (!runtimeMgr.LoadPlugin(manifest, m_ActiveProjectRoot, &loadErr))
                    {
                        BAM_LOG(Warn, "Editor", "Plugin", "Failed to load runtime plugin '{}': {}", pluginId, loadErr);
                        if (outError) *outError = loadErr;
                    }
                    break;
                }
            }
        }
    }
    else
    {
        if (runtimeMgr.IsPluginLoaded(pluginId))
            runtimeMgr.UnloadPlugin(pluginId, TryGetActiveSceneRegistry());
    }

    // 동일 패키지에 Editor DLL 모듈이 함께 선언되어 있으면 통합 활성화/비활성화한다.
    if (ImGuiManager::IsCreated())
    {
        auto& host = ImGuiManager::Get().GetPluginHost();
        if (const auto editorIdx = host.FindEditorEntryIndexById(pluginId))
        {
            const auto& entry = host.GetEntry(*editorIdx);
            const bool isLoaded = host.GetStatus(*editorIdx).IsLoaded;
            if (enabled && !isLoaded && (entry.Status == EPluginCatalogStatus::Ready || entry.Status == EPluginCatalogStatus::NeedsApproval))
                host.Request(*editorIdx, EPluginHostAction::Load);
            else if (!enabled && isLoaded)
                host.Request(*editorIdx, EPluginHostAction::Unload);
        }
    }

    SyncEditorPanelsForActiveProject();
#if BAM_WITH_EDITOR_AUTOMATION
    EditorBridgeCommandRegistry::BumpCatalogRevision();
#endif
    return true;
}

void ProjectSessionManager::RefreshContentBrowser(const std::filesystem::path& newAssetRoot, bool navigateToRoot)
{
    if (!ImGuiManager::IsCreated())
        return;

    for (IImGui* panel : ImGuiManager::Get().GetImGuiPanels())
    {
        if (auto* cbPanel = dynamic_cast<ContentBrowserPanel*>(panel))
        {
            if (navigateToRoot && !newAssetRoot.empty())
                cbPanel->RebindProjectRoot(newAssetRoot);
            cbPanel->RequestRefresh();
        }
    }
}

void ProjectSessionManager::UpdateWindowTitle() const
{
    if (!m_Window)
        return;

    const std::string title = "BamEngine Editor - " + GetActiveProjectName();
    SDL_SetWindowTitle(m_Window, title.c_str());
}
