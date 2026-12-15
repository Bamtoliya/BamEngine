#pragma once
#include "Application.h"
#include <SDL3/SDL.h>
#include "EditorSceneSnapshot.h"
#include "Runtime.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "SDLGPURHI.h"
#include "DirectX12RHI.h"
#include "ResourceManager.h"
#include "SceneManager.h"
#include "SceneTransitionManager.h"
#include "SystemManager.h"

#include "SelectionManager.h"

#include "AssetManager.h"

#include "RuntimeSystemManifest.h"
#include "NavigationSystem.h"
#include "PIEManager.h"

#include "ImGuiManager.h"
#include <imgui_internal.h> 

#include "ShortcutManager.h"
#include "ConfigManager.h"
#include "ReflectionRegistry.h"
#include "BamEditorSettings.gen.h"
#include <SDL3/SDL_filesystem.h>
#include "TimeManager.h"
#include "Logger.h"


#include "StartupResourceLoader.h"
#include "HotReloadManager.h"
#include "InspectorPanel.h"
#include "ModuleHotReloadManager.h"
#include "PickingManager.h"
#include "ProjectSessionManager.h"
#include "ProjectStartupScene.h"
#include "TerrainComponent.h"
#include "NotificationManager.h"
#include "CrashHandler.h"
#include "RecoveryManager.h"
#include "IDComponent.h"
#include "TerrainUtility.h"

#include "SceneDocument.h"
#include "EditorSettingsService.h"
#include "PrefabModeManager.h"
#include "SceneViewportPanel.h"
#include "ThumbnailRenderer.h"
#include "BuiltInPrimitiveMeshes.h"
#include "GameViewportPanel.h"
#include "PlatformPath.h"
#include "EditorSplashScreen.h"
#include "StartupProjectHub.h"
#ifdef BAM_ENABLE_QT_EDITOR
#include "QtManager.h"
#include "ToolBar.h"
#include "UnifiedSettingsPanel.h"
#include "ContentBrowserPanel.h"
#include "ModuleBuildManager.h"
#include "ShaderHotReloadManager.h"
#include "AssetWorkerHost.h"
#endif
#include <chrono>

IMPLEMENT_SINGLETON(Application)

#pragma region Constructor&Destructor
EResult Application::Initialize(void* arg)
{
    if (!arg) return EResult::InvalidArgument;
    CAST_DESC;
    m_EnableQtShell = desc->EnableQtShell;

    // 0. 스플래시 화면 전에 엔진 루트를 고정하고 경량 프로젝트 허브를 먼저 실행해 대상 프로젝트를 확정한다.
    const auto initialEngineRoot = Engine::PlatformPath::GetEngineRoot();
    if (!initialEngineRoot.empty())
        Engine::PlatformPath::SetEngineRoot(initialEngineRoot);
    Engine::PlatformPath::RegisterVirtualScheme({ L"Editor", Engine::PlatformPath::GetEngineRoot() / "Editor/Resources", true, true });
    // 허브와 스플래시도 로캘 키를 쓰므로 엔진·에디터 카탈로그를 먼저 로드하고 저장된 언어를 적용한다. 프로젝트 카탈로그는 프로젝트 확정 뒤에 로드한다.
    struct StartupLocalizationScope
    {
        const bool WasAlreadyCreated = LocalizationManager::IsCreated();

        ~StartupLocalizationScope()
        {
            if (!WasAlreadyCreated && !Runtime::IsCreated() && LocalizationManager::IsCreated())
                LocalizationManager::Destroy();
        }
    } startupLocalization;
    if (!InitializeLocalization())
        return EResult::Fail;
    LocalizationManager::Get().SetCurrentLanguage(EditorSettingsService::PeekSavedLanguage());
    const bool hadEditorSettings = EditorSettingsService::IsCreated();
    std::filesystem::path selectedProjectFile;
    SelectStartupProject(selectedProjectFile);
    if (m_ExitBeforeLaunch)
        return EResult::Success;

    // 1. 프로젝트 경로가 확정된 뒤 로그를 연다.
    EditorSplashScreen::Show("BamEngine Editor", 520, 280);
    EditorSplashScreen::UpdateProgress(0.05f, LOCAL("Startup.InitLogger"));

    const auto projectRoot = Engine::PlatformPath::GetProjectRoot();
    if (!InitializeLogger())
    {
        EditorSplashScreen::Hide();
        if (!hadEditorSettings)
            EditorSettingsService::Destroy();
        if (m_SDLInitialized)
        {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            m_SDLInitialized = false;
        }
        return EResult::Fail;
    }

    m_LoggerInitialized = true;
    Engine::CrashHandler::Initialize(projectRoot / L"Logs" / L"Crashes");
    Engine::CrashHandler::SetCustomContext("Host", "Editor");

    const auto fail = [this](const char* stage, EResult result)
        {
            EditorSplashScreen::Hide(); // 실패 시 스플래시 창 닫기
            BAM_LOG(Error, "Editor", "Application", "{} failed: {}", stage, ResultToString(result));
            Free();
            return result;
        };

    if (!NotificationManager::Create())
        return fail("NotificationManager", EResult::Fail);

    // 2. 메인 윈도우 생성 (숨김 상태로 생성됨)
    EditorSplashScreen::UpdateProgress(0.15f, LOCAL("Startup.CreateWindow"));
    if (!InitializeWindow(*desc))
        return fail("InitializeWindow", EResult::Fail);

    if (!InitializeProjectSession(selectedProjectFile))
        return fail("ProjectSessionManager", EResult::Fail);

    // 3. 런타임 및 그래픽 RHI 초기화
    EditorSplashScreen::UpdateProgress(0.30f, LOCAL("Startup.InitGraphics"));
    if (!InitializeRuntime())
        return fail("InitializeRuntime", EResult::Fail);

    if (!InitializeShortcuts())
        return fail("ShortcutManager", EResult::Fail);

    // 4. 렌더러 및 기본 파이프라인/리소스 로딩 (StartupResourceLoader)
    EditorSplashScreen::UpdateProgress(0.50f, LOCAL("Startup.LoadShaders"));
    if (!InitializeRenderer())
        return fail("InitializeRenderer", EResult::Fail);
    if (!InitializeResources())
        return fail("InitializeResources", EResult::Fail);

    if (!ThumbnailRenderer::Create())
        BAM_LOG(Warn, "Editor", "Asset", "Thumbnail renderer is unavailable; asset icons will be used.");

    // 5. ImGui 및 시스템 서브시스템 구성
    EditorSplashScreen::UpdateProgress(0.70f, LOCAL("Startup.InitUI"));
    if (!InitializeImGui())
        return fail("InitializeImGui", EResult::Fail);

    if (IsFailure(LocalizationManager::Get().ReloadProjectData()))
        EDITOR_LOG_WARN("[Localization] Project catalogs could not be loaded. See the localization log for details.");

    auto* rhi = Renderer::Get().GetRHI();
    if (!rhi)
        return fail("BindRuntime", EResult::Fail);

    EditorSettingsService::Get().BindRuntime(*m_ImGuiManager, TimeManager::Get(), LocalizationManager::Get(), *rhi);
    if (!EditorSettingsService::Get().RestoreEditorState())
        return fail("RestoreEditorState", EResult::Fail);

    if (!InitializeSystem())
        return fail("InitializeSystem", EResult::Fail);

    // 6. 모듈을 로드한 뒤 단축키 설정을 적용한다.
    if (!InitializeHotReload())
        return fail("HotReloadManager", EResult::Fail);
    const auto& session = ProjectSessionManager::Get();
    const auto moduleResult = HotReloadManager::Get().RebindForProject(
        session.GetActiveProjectRoot(), session.GetActiveDescriptor());
    ShortcutManager::Get().LoadFromFile();

    // 7. 마지막 작업 씬 복원 (프로젝트는 스플래시 전 StartupProjectHub에서 이미 확정됨)
    EditorSplashScreen::UpdateProgress(0.88f, LOCAL("Startup.RestoreScene"));
    OpenStartupScene(moduleResult == EResult::Success);

    // 8. 초기화 완료: 스플래시 창을 닫고 메인 에디터 창 표시
    EditorSplashScreen::UpdateProgress(1.0f, LOCAL("Startup.Done"));
    EditorSplashScreen::Hide();
#ifdef BAM_ENABLE_QT_EDITOR
    bool launchedQtShell = false;
    if (m_EnableQtShell && m_Window)
    {
        void* nativeHwnd = nullptr;
        if (SDL_PropertiesID props = SDL_GetWindowProperties(m_Window))
            nativeHwnd = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);

        const auto& workspace = EditorSettingsService::Get().GetWorkspace();
        QtManagerDesc qtDesc{};
        qtDesc.Width = workspace.HasValidWindowSize() ? workspace.WindowWidth : static_cast<int>(desc->width);
        qtDesc.Height = workspace.HasValidWindowSize() ? workspace.WindowHeight : static_cast<int>(desc->height);
        qtDesc.Title = desc->AppName;
        qtDesc.NativeHostWindow = nativeHwnd;
        qtDesc.InitialGeometry = workspace.QtShellGeometry;
        qtDesc.InitialState = workspace.QtShellState;

        auto& cb = qtDesc.Callbacks;
        cb.OnCloseRequested = []()
        {
            if (ImGuiManager::IsCreated())
                ImGuiManager::Get().RequestQuit();
        };
        cb.OnImportAsset = []() { ToolBar::ImportAsset(); };
        cb.OnLoadResourceFile = []() { ToolBar::LoadResourceFile(); };
        cb.OnOpenShortcutSettings = []()
        {
            if (ImGuiManager::IsCreated())
            {
                if (auto* panel = dynamic_cast<UnifiedSettingsPanel*>(ImGuiManager::Get().GetImGuiPanel(L"UnifiedSettings")))
                    panel->OpenWithCategory(EUnifiedSettingsCategory::Shortcuts);
            }
        };
        cb.OnOpenGraphicSettings = []()
        {
            if (ImGuiManager::IsCreated())
            {
                if (auto* panel = dynamic_cast<UnifiedSettingsPanel*>(ImGuiManager::Get().GetImGuiPanel(L"UnifiedSettings")))
                    panel->OpenWithCategory(EUnifiedSettingsCategory::Graphic);
            }
        };
        cb.OnOpenPluginManager = []()
        {
            if (ImGuiManager::IsCreated())
            {
                if (auto* panel = ImGuiManager::Get().GetImGuiPanel(L"PluginManager"))
                    panel->Focus();
            }
        };
        cb.OnOpenNewContentBrowser = []() { ContentBrowserPanel::OpenAdditional(); };
        cb.QueryPanelEntries = []() -> std::vector<QtShellPanelEntry>
        {
            std::vector<QtShellPanelEntry> result;
            if (!ImGuiManager::IsCreated())
                return result;
            const auto categoryKeyFor = [](EPanelMenuCategory cat) -> const char*
            {
                switch (cat)
                {
                case EPanelMenuCategory::Viewport:       return "EditorMenu.PanelViewports";
                case EPanelMenuCategory::SceneEditing:   return "EditorMenu.PanelSceneEditing";
                case EPanelMenuCategory::Assets:         return "EditorMenu.PanelAssets";
                case EPanelMenuCategory::GraphAnimation: return "EditorMenu.PanelGraphAnimation";
                case EPanelMenuCategory::Diagnostics:    return "EditorMenu.PanelDiagnostics";
                default:                                 return "EditorCommon.Other";
                }
            };
            for (auto* panel : ImGuiManager::Get().GetImGuiPanels())
            {
                if (!panel) continue;
                QtShellPanelEntry entry;
                entry.CategoryKey = categoryKeyFor(panel->GetPanelMenuCategory());
                entry.DisplayName = panel->GetDisplayName();
                entry.IsOpen = panel->IsOpen();
                entry.SetOpen = [panel](bool open) { panel->SetOpen(open); };
                result.push_back(std::move(entry));
            }
            return result;
        };
        cb.QueryCurrentLanguage = []() -> std::string
        {
            if (!LocalizationManager::IsCreated())
                return "Korean";
            return LocalizationManager::Get().GetCurrentLanguage() == ELocalizationLanguage::English ? "English" : "Korean";
        };
        cb.OnChangeLanguage = [](const std::string& lang)
        {
            if (!EditorSettingsService::IsCreated() || !ImGuiManager::IsCreated())
                return;
            const auto target = (lang == "English") ? ELocalizationLanguage::English : ELocalizationLanguage::Korean;
            const auto result = EditorSettingsService::Get().SetEditorLanguage(target);
            ImGuiManager::Get().NotifySettingsChange(result);
        };
        cb.QueryFooterSnapshot = []() -> QtShellFooterSnapshot
        {
            QtShellFooterSnapshot snap;
            const uint32 fps = TimeManager::IsCreated() ? TimeManager::Get().GetFPS() : 0;
            snap.StatusSummary = fmt::format("BamEngine Editor | FPS: {}", fps);

            AssetWorkerHost::ActiveImportStatus workerStatus;
            if (AssetWorkerHost::IsCreated() && AssetWorkerHost::Get().GetActiveImportStatus(workerStatus))
                snap.StatusSummary += fmt::format(" | Importing: {} ({:.0f}%)", workerStatus.AssetName, workerStatus.Progress * 100.0f);
            else if (AssetManager::IsCreated() && AssetManager::Get().GetActiveTaskCount() > 0)
                snap.StatusSummary += fmt::format(" | {}", LOCAL_FMT("ContentBrowser.Importing", static_cast<int>(AssetManager::Get().GetActiveTaskCount())));
            if (SceneViewportPanel::IsNavMeshBakeInProgress())
                snap.StatusSummary += fmt::format(" | {}", LOCAL("Viewport.NavMeshBakingStatus"));

            if (NotificationManager::IsCreated())
            {
                snap.NotificationCount = NotificationManager::Get().GetHistoryCount();
                snap.NotificationHistoryOpen = NotificationManager::Get().IsHistoryPopupOpen();
            }
            if (HotReloadManager::IsCreated())
            {
                auto& builder = HotReloadManager::Get().GetModuleBuilder();
                auto& reloader = HotReloadManager::Get().GetModuleReloader();
                snap.IsCompilingModule = builder.IsCompiling();
                snap.AutoCompileEnabled = builder.IsAutoCompileEnabled();
                snap.AutoReloadEnabled = reloader.IsAutoReloadEnabled();
                snap.ReloadIndex = reloader.GetReloadIndex();
            }
            if (EditorSettingsService::IsCreated())
            {
                const auto& prefs = EditorSettingsService::Get().GetPreferences();
                snap.UIScale = prefs.UIScale;
                snap.FontSize = prefs.FontSize;
            }
            return snap;
        };
        cb.OnToggleNotificationHistory = []()
        {
            if (NotificationManager::IsCreated())
                NotificationManager::Get().ToggleHistoryPopup();
        };
        cb.OnCompileModule = []()
        {
            if (HotReloadManager::IsCreated())
                HotReloadManager::Get().GetModuleBuilder().RequestBuild();
        };
        cb.OnSetAutoCompile = [](bool enabled)
        {
            if (HotReloadManager::IsCreated())
                HotReloadManager::Get().GetModuleBuilder().SetAutoCompileEnabled(enabled);
        };
        cb.OnReloadModule = []()
        {
            if (HotReloadManager::IsCreated())
                HotReloadManager::Get().GetModuleReloader().RequestReload();
        };
        cb.OnSetAutoReload = [](bool enabled)
        {
            if (HotReloadManager::IsCreated())
                HotReloadManager::Get().GetModuleReloader().SetAutoReload(enabled);
        };
        cb.OnReloadShaders = []()
        {
            if (HotReloadManager::IsCreated())
                HotReloadManager::Get().GetShaderReloader().RequestRecompileAll();
        };

        if (QtManager::Create(&qtDesc) != nullptr)
        {
            if (m_ImGuiManager)
            {
                m_ImGuiManager->SetExternalShellChrome(true);
                // Q4-1: Qt Console 도킹 패널이 Logger::DrainPendingEntries()를 단독 수신하도록 ImGui Console 중복 표시를 닫는다.
                if (IImGui* legacyConsole = m_ImGuiManager->GetImGuiPanel(L"Console"))
                    legacyConsole->SetOpen(false);
            }
            QtManager::Get().Show();
            SDL_ShowWindow(m_Window);
            QtManager::Get().FocusNativeHostWindow();
            launchedQtShell = true;
        }
    }
    if (!launchedQtShell)
        SDL_ShowWindow(m_Window);
#else
    SDL_ShowWindow(m_Window);
#endif

    m_InitializationCompleted = true;
    return EResult::Success;
}

void Application::SelectStartupProject(std::filesystem::path& selectedProjectFile)
{
    // 허브, 스플래시와 메인 창이 같은 SDL 비디오 참조를 사용한다.
    m_SDLInitialized = SDL_InitSubSystem(SDL_INIT_VIDEO);
    if (!m_SDLInitialized)
        return; // InitializeWindow에서 SDL 초기화를 다시 시도한다.

    const auto hubResult = StartupProjectHub::Run();
    if (hubResult.Cancelled)
    {
        m_ExitBeforeLaunch = true;
        return;
    }

    auto selectedRoot = hubResult.SelectedProjectFileOrRoot;
    if (selectedRoot.empty())
        return;

    std::error_code ec;
    if (std::filesystem::is_regular_file(selectedRoot, ec))
    {
        selectedProjectFile = Engine::ProjectDescriptor::FindProjectFile(selectedRoot);
        selectedRoot = selectedRoot.parent_path();
    }

    if (selectedRoot.empty())
        return;

    Engine::PlatformPath::SetProjectRoot(selectedRoot);
    if (EditorSettingsService::IsCreated())
    {
        const auto projectName = Engine::Unicode::WideToUtf8(selectedRoot.filename().wstring());
        EditorSettingsService::Get().RecordRecentProject(projectName, hubResult.SelectedProjectFileOrRoot);
    }
}

EResult Application::InitializeProjectSession(const std::filesystem::path& selectedProjectFile)
{
    const bool existing = ProjectSessionManager::IsCreated();
    ProjectSessionCreateInfo info{ selectedProjectFile };
    auto* session = ProjectSessionManager::Create(&info);
    if (!session)
        return EResult::Fail;
    if (existing)
        session->SyncFromCurrentPlatformPath(selectedProjectFile);
    session->SetWindow(m_Window);
    return EResult::Success;
}

EResult Application::InitializeShortcuts()
{
    ShortcutManagerDesc shortcutDesc;
    EditorSettingsService& editorService = EditorSettingsService::Get();
    const auto& preferencesPath = editorService.GetPreferencesPath();
    if (!preferencesPath.empty())
        shortcutDesc.ConfigPath = preferencesPath.parent_path() / "EditorShortcuts.json";
    shortcutDesc.LegacyPath = Engine::PlatformPath::ResolveUri("Config/EditorShortcuts.json");
    return ShortcutManager::Create(&shortcutDesc) ? EResult::Success : EResult::Fail;
}

EResult Application::InitializeHotReload()
{
    auto* hotReload = HotReloadManager::Create();
    if (!hotReload)
        return EResult::Fail;

    hotReload->GetModuleReloader().SetPrepareReloadCallback([this]() { return PrepareSceneForModuleReload(); });
    hotReload->GetModuleReloader().RegisterPreUnloadCallback([this]()
        {
            return ReleaseSceneForModuleUnload();
        });

    // 시작·프로젝트 전환의 모듈 로드도 이 콜백을 부른다. 씬은 실제 핫 리로드에서 보관한 스냅샷이 있을 때만 복원한다.
    hotReload->GetModuleReloader().RegisterPostReloadCallback([this]()
        {
            RestoreSceneAfterModuleReload();
            if (auto* graphSystem = SystemManager::Get().GetSystem<GraphSystem>())
            {
                graphSystem->ReloadReflectedNodes(SceneManager::Get().GetActiveScenes());
            }
        });

    return EResult::Success;
}

void Application::OpenStartupScene(bool moduleReady)
{
    if (moduleReady)
        RestoreLastEditedScene();
    else
        m_ImGuiManager->ShowProjectStartupError(LOCAL("ProjectHub.ModuleLoadFailed"));

    if (!SceneManager::Get().GetCurrentScene() && SceneManager::Get().NewScene() != EResult::Success)
    {
        BAM_LOG(Error, "Editor", "Workspace", "Could not prepare the initial empty scene.");
        if (moduleReady && !m_ImGuiManager->IsSceneLoading())
            m_ImGuiManager->ShowProjectStartupError(LOCAL("ProjectHub.StartupSceneFailed"));
    }
    if (GetSceneDocumentId() == InvalidEditorDocumentId && SceneManager::Get().GetCurrentScene())
        AdoptSceneDocument({}, false);

    RecoveryManagerDesc recoveryDesc{ EditorSettingsService::Get().GetProjectRoot() };
    RecoveryManager::Create(&recoveryDesc);
}

void Application::Free()
{
    EditorSplashScreen::Hide();
    ShutdownEditorServices();
    ShutdownProjectModules();
    if (ShortcutManager::IsCreated())
    {
        ShortcutManager::Get().SaveToFile();
        ShortcutManager::Destroy();
    }
    ShutdownRuntimeAndHost();
}

void Application::ShutdownEditorServices()
{
    if (m_InitializationCompleted)
    {
        m_InitializationCompleted = false;

        if (RecoveryManager::IsCreated())
        {
            RecoveryManager::Get().Free();
            RecoveryManager::Destroy();
        }

        if (EditorSettingsService::IsCreated())
            CaptureAndSaveEditorWorkspace();
    }

    if (EditorSettingsService::IsCreated())
        EditorSettingsService::Get().UnbindRuntime();

    if (PrefabModeManager::IsCreated())
        PrefabModeManager::Destroy();

    m_Documents.Clear();
    m_EditContext.Shutdown();

    if (m_ImGuiManager)
    {
        ImGuiManager::Destroy();
        m_ImGuiManager = nullptr;
    }

    AssetManager::Destroy();

    if (m_SelectionManager)
    {
        SelectionManager::Destroy();
        m_SelectionManager = nullptr;
    }

    if (m_PIEManager)
    {
        PIEManager::Destroy();
        m_PIEManager = nullptr;
    }
}

void Application::ShutdownProjectModules()
{
    // 게임 모듈 DLL 언로드(HotReloadManager::Destroy) 전에 PickingManager/SceneManager를 먼저 정리해
    // entt::registry 내부의 동적 컴포넌트 스토리지(storage<T>) 소멸자가 DLL이 살아있을 때 실행되도록 보장한다.
    if (PickingManager::IsCreated())
        PickingManager::Get().ClearState();
    if (SceneManager::IsCreated())
    {
        m_RetiredScenes.TrackRegistered(SceneManager::Get());
        SceneManager::Destroy();
    }

    HotReloadManager::Destroy();
    m_RetiredScenes = {};
}

void Application::ShutdownRuntimeAndHost()
{
    if (m_Runtime)
    {
        Runtime::Destroy();
        m_Runtime = nullptr;
    }

    ProjectSessionManager::Destroy();

#ifdef BAM_ENABLE_QT_EDITOR
    if (QtManager::IsCreated())
    {
        QtManager::Get().AllowForceClose(true);
        QtManager::Destroy();
    }
#endif

    if (m_Window)
    {
        SDL_DestroyWindow(m_Window);
        m_Window = nullptr;
    }

    EditorSettingsService::Destroy();

    if (m_SDLInitialized)
    {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        m_SDLInitialized = false;
    }

    NotificationManager::Destroy();

    if (m_LoggerInitialized)
    {
        BAM_LOG(Info, "Editor", "Application", "Application cleanup finished");
        Engine::CrashHandler::Shutdown();
        Engine::Logger::Shutdown();
        m_LoggerInitialized = false;
    }
}
#pragma endregion

#pragma region Initialize
EResult Application::InitializeWindow(const ApplicationCreateInfo& createInfo)
{
    if (!m_SDLInitialized && !SDL_InitSubSystem(SDL_INIT_VIDEO))
    {
        fmt::print(stderr, "SDL video initialization failed: {}\n", SDL_GetError());
        return EResult::Fail;
    }

    m_SDLInitialized = true;

#pragma region EditorSettingsServiceInitialization
    if (!EditorSettingsService::Create())
        return EResult::Fail;

    auto& settings = EditorSettingsService::Get();

    if (!settings.LoadForStartup(createInfo.width, createInfo.height))
        return EResult::Fail;

    const auto& workspace = settings.GetWorkspace();
#pragma endregion

    SDL_WindowFlags windowFlags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_BORDERLESS |
        SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN;

    if (!m_EnableQtShell)
    {
        if (workspace.WindowFullscreen)
            windowFlags |= SDL_WINDOW_FULLSCREEN;
        else if (workspace.WindowMaximized)
            windowFlags |= SDL_WINDOW_MAXIMIZED;
    }

    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "1");

    m_Window = SDL_CreateWindow(
        createInfo.AppName, workspace.WindowWidth, workspace.WindowHeight, windowFlags);

    if (!m_Window)
    {
        BAM_LOG(Error, "Editor", "Application", "Window creation failed: {}", SDL_GetError());
        return EResult::Fail;
    }

    SDL_SetWindowMinimumSize(m_Window, 320, 240);

    if (m_Window && !m_EnableQtShell)
    {
        SDL_SetWindowHitTest(m_Window, [](SDL_Window* win, const SDL_Point* area, void* data) -> SDL_HitTestResult {
            int winWidth, winHeight;
            SDL_GetWindowSize(win, &winWidth, &winHeight);

            // [핵심 디테일 1] 창이 최대화(Maximized) 상태일 때는 크기 조절을 막아야 합니다.
            bool isMaximized = (SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) != 0;

            // 크기 조절을 인식할 테두리 두께 (일반적으로 6~8픽셀이 적당합니다)
            const int resizeBorder = 6;

            // --- 1. 크기 조절 영역 판정 (최대화 상태가 아닐 때만) ---
            if (!isMaximized)
            {
                // 1-1. 모서리 4방향 (우선순위가 가장 높아야 함)
                if (area->x < resizeBorder && area->y < resizeBorder) return SDL_HITTEST_RESIZE_TOPLEFT;
                if (area->x > winWidth - resizeBorder && area->y < resizeBorder) return SDL_HITTEST_RESIZE_TOPRIGHT;
                if (area->x < resizeBorder && area->y > winHeight - resizeBorder) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
                if (area->x > winWidth - resizeBorder && area->y > winHeight - resizeBorder) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;

                // 1-2. 상/하/좌/우 테두리
                if (area->x < resizeBorder) return SDL_HITTEST_RESIZE_LEFT;
                if (area->x > winWidth - resizeBorder) return SDL_HITTEST_RESIZE_RIGHT;
                if (area->y > winHeight - resizeBorder) return SDL_HITTEST_RESIZE_BOTTOM;
                if (area->y < resizeBorder) return SDL_HITTEST_RESIZE_TOP; // 상단 테두리
            }

            // --- 2. 타이틀 바 (드래그) 판정 ---
            if (ImGui::GetCurrentContext() && ImGuiManager::IsCreated() &&
                ImGuiManager::Get().IsMainWindowDragArea(*area))
            {
                // [개선] 상단 영역 위에 다른 ImGui 패널 창(플로팅 창/팝업 등)이 올라와 있다면,
                // 패널 조작이 최우선이므로 메인 윈도우 드래그를 양보합니다.
                if (ImGui::GetCurrentContext())
                {
                    ImGuiContext& g = *ImGui::GetCurrentContext();
                    if (g.HoveredWindow != nullptr)
                    {
                        const std::string_view winName = g.HoveredWindow->Name;
                        // 메인 메뉴바(##MainMenuBar)나 최상위 도킹 뷰포트 배경이 아닌 패널 창이 마우스 아래에 있다면 조작 양보
                        const bool isMainWindowChrome = (winName == "##MainMenuBar" || winName.starts_with("DockSpaceViewport_"));
                        if (!isMainWindowChrome)
                        {
                            return SDL_HITTEST_NORMAL; // ImGui 패널에 입력 전달
                        }
                    }
                }
                // ToolBar measures the actual menu/button boundaries each frame, including locale and scale changes.
                return SDL_HITTEST_DRAGGABLE;
            }
            return SDL_HITTEST_NORMAL;
            }, nullptr);

        const auto iconPath = Engine::PlatformPath::ResolveUri("Icon.bmp").u8string();
        SDL_Surface* iconSurface = SDL_LoadBMP(reinterpret_cast<const char*>(iconPath.c_str()));

        if (iconSurface)
        {
            SDL_SetWindowIcon(m_Window, iconSurface);
            SDL_DestroySurface(iconSurface);
        }
    }

    if (!SDL_SyncWindow(m_Window))
    {
        BAM_LOG(Error, "Editor", "Window", "Initial window synchronization failed: {}", SDL_GetError());
        return EResult::Fail;
    }

    return EResult::Success;
}
EResult Application::InitializeRuntime()
{
    if (!m_Window) return EResult::InvalidArgument;

    RUNTIMEDESC runtimeDesc = {};

	if (GRAPHICS_BACKEND == EGraphicsBackend::DirectX12)
		runtimeDesc.RendererDesc.rhiType = ERHIType::DirectX12;
	else if (GRAPHICS_BACKEND == EGraphicsBackend::Vulkan)
		runtimeDesc.RendererDesc.rhiType = ERHIType::SDLGPU;
	else
		return EResult::NotImplemented;
    SDLGPURHIDesc sdlgpuDesc = {};
    DirectX12RHIDesc directX12Desc = {};

    runtimeDesc.RendererDesc.rhiType = RHI_TYPE;

    // EditorSettingsService가 파악한 프로젝트 루트와 설정을 주입
    runtimeDesc.ProjectRoot = EditorSettingsService::Get().GetProjectRoot();
    runtimeDesc.AssetRoot = EditorSettingsService::Get().GetProjectSettings().AssetDirectory;
    runtimeDesc.EngineResourceRoot = EditorSettingsService::Get().GetProjectSettings().EngineResourceDirectory;

    switch (runtimeDesc.RendererDesc.rhiType)
    {
    case ERHIType::SDLGPU:
    {
        sdlgpuDesc.backendType = GRAPHICS_BACKEND;
        sdlgpuDesc.windowHandle = m_Window;
        runtimeDesc.RendererDesc.rhiDesc = &sdlgpuDesc;
        break;
    }
    case ERHIType::DirectX12:
    {
        SDL_PropertiesID propertiesID = SDL_GetWindowProperties(m_Window);
        if (!propertiesID)
            return EResult::Fail;

        HWND hwnd = static_cast<HWND>(
            SDL_GetPointerProperty(propertiesID, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
        if (!hwnd)
            return EResult::Fail;

        directX12Desc.windowHandle = hwnd;
        runtimeDesc.RendererDesc.rhiDesc = &directX12Desc;
        break;
    }
    default:
        return EResult::NotImplemented;
    }

    int pixelWidth = 0;
    int pixelHeight = 0;
    if (!SDL_GetWindowSizeInPixels(m_Window, &pixelWidth, &pixelHeight) || pixelWidth <= 0 || pixelHeight <= 0)
        return EResult::Fail;

    runtimeDesc.RendererDesc.rhiDesc->width = static_cast<uint32>(pixelWidth);
    runtimeDesc.RendererDesc.rhiDesc->height = static_cast<uint32>(pixelHeight);
    runtimeDesc.RendererDesc.rhiDesc->isVSync = true;

    m_Runtime = Runtime::Create(&runtimeDesc);
    if (!m_Runtime)
        return EResult::Fail;

    auto* rhi = Renderer::Get().GetRHI();
    if (!rhi)
        return EResult::Fail;

    EditorSettingsService::Get().RestoreStartupVSync(*rhi);

    if(!AssetManager::Create())
        return EResult::Fail;

    return EResult::Success;
}
EResult Application::InitializeSystem()
{
    return Engine::RuntimeSystemManifest::RegisterEditor(SystemManager::Get()) ? EResult::Success : EResult::Fail;
}
EResult Application::InitializeRenderer()
{
    auto& rtMgr = RenderTargetManager::Get();
    auto* rhi = Renderer::Get().GetRHI();
    uint32 w = rhi->GetSwapChainWidth();
    uint32 h = rhi->GetSwapChainHeight();
    // ── 에디터 최종 출력용 RT (ImGui가 여기에 렌더) ──
    RenderTargetDesc finalDesc = {};
    finalDesc.textureDesc.format = ETextureFormat::R8G8B8A8_UNORM;
    finalDesc.name = L"FinalColor";
    finalDesc.textureDesc.width = w;
    finalDesc.textureDesc.height = h;
    finalDesc.textureDesc.usage = ETextureUsage::RenderTarget | ETextureUsage::Sampler;
    rtMgr.CreateRenderTarget(&finalDesc);

    return EResult::Success;
}
EResult Application::InitializeImGui()
{
    ImGuiManagerDesc imguiDesc = {};
    imguiDesc.Window = m_Window;
    imguiDesc.RHI = Renderer::Get().GetRHI();

    m_ImGuiManager = ImGuiManager::Create(&imguiDesc);
    if (!m_ImGuiManager)
    {
        fmt::print(stderr, "ImGuiManager Creation Failed\n");
        return EResult::Fail;
    }

    m_SelectionManager = SelectionManager::Create();
    m_PIEManager = PIEManager::Create();
    if (!m_SelectionManager)
    {
        fmt::print(stderr, "SelectionManager Creation Failed\n");
        return EResult::Fail;
    }

    const auto editResult = m_EditContext.Initialize(*m_SelectionManager);
    if (editResult != EResult::Success)
        return editResult;

    RenderPassID uiPassID = RenderPassManager::Get().RegisterRenderPass(
        L"Editor UI",
        { L"FinalColor" },
        L"",
        ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
        ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
        vec4(0.0f, 0.0f, 0.0f, -1.0f),
        1000,
        ERenderSortType::None);
    DelegateHandle uiHandle = Renderer::Get().GetRenderPassDelegate(uiPassID).AddLambda([](f32 dt) {
        ImGuiManager::Get().Begin();
        ImGuiManager::Get().Draw();
        ImGuiManager::Get().End();
        });

    return EResult::Success;
}
EResult Application::InitializeLogger()
{
    const auto projectRoot = Engine::PlatformPath::GetProjectRoot();
    const auto logPath = projectRoot / L"Logs" / L"Editor.log";
    if (!Engine::Logger::Initialize(logPath))
    {
        fmt::print(stderr, "Logger Initialization Failed\n");
        return EResult::Fail;
    }
    BAM_LOG(Info, "Editor", "Application", "Logger initialization finished");
    return EResult::Success;
}
EResult Application::InitializeLocalization()
{
	LocalizationManager* localizationManager = LocalizationManager::IsCreated() ? &LocalizationManager::Get() : LocalizationManager::Create();

    // 1. Engine 코어 로캘 카탈로그 등록
    const auto engEngine = Engine::PlatformPath::ResolveUri(L"Engine://Data/Localization/English.json");
    if (IsFailure(localizationManager->RegisterLocalizationData(engEngine.wstring())))
    {
        BAM_LOG(Error, "Editor", "Application", "Failed to register Engine English localization data: {}", engEngine.string());
        return EResult::Fail;
    }
    const auto korEngine = Engine::PlatformPath::ResolveUri(L"Engine://Data/Localization/Korean.json");
    if (IsFailure(localizationManager->RegisterLocalizationData(korEngine.wstring())))
    {
        BAM_LOG(Error, "Editor", "Application", "Failed to register Engine Korean localization data: {}", korEngine.string());
        return EResult::Fail;
    }

    // 2. Editor 전용 로캘 카탈로그 등록
    const auto engEditor = Engine::PlatformPath::ResolveUri(L"Editor://Data/Localization/English.json");
    if (std::filesystem::exists(engEditor))
    {
        if (IsFailure(localizationManager->RegisterLocalizationData(engEditor.wstring())))
        {
            BAM_LOG(Error, "Editor", "Application", "Failed to register Editor English localization data: {}", engEditor.string());
            return EResult::Fail;
        }
    }
    const auto korEditor = Engine::PlatformPath::ResolveUri(L"Editor://Data/Localization/Korean.json");
    if (std::filesystem::exists(korEditor))
    {
        if (IsFailure(localizationManager->RegisterLocalizationData(korEditor.wstring())))
        {
            BAM_LOG(Error, "Editor", "Application", "Failed to register Editor Korean localization data: {}", korEditor.string());
            return EResult::Fail;
        }
    }

    if(IsFailure(localizationManager->LoadData()))
    {
        BAM_LOG(Error, "Editor", "Application", "Failed to load localization data");
        return EResult::Fail;
    }
    return EResult::Success;
}
#pragma endregion

#pragma region Resource
bool Application::InitializeResources()
{
    if (!EditorSettingsService::Get().LoadProjectSettings(ReflectionRegistry::Get().GetRegistry()))
        return false;

    const auto& projectSettings = EditorSettingsService::Get().GetProjectSettings();
    const auto& projectRoot = EditorSettingsService::Get().GetProjectRoot();
    if (!projectSettings.AssetDirectory.empty())
    {
        Engine::PlatformPath::SetProjectAssetRoot(
            std::filesystem::path(projectSettings.AssetDirectory).is_absolute()
                ? projectSettings.AssetDirectory
                : projectRoot / projectSettings.AssetDirectory);
    }
    if (!projectSettings.EngineResourceDirectory.empty())
    {
        const std::filesystem::path configuredEngineRes = projectSettings.EngineResourceDirectory;
        std::error_code ec;
        std::filesystem::path resolvedEngineRes = configuredEngineRes.is_absolute()
            ? configuredEngineRes
            : (projectRoot / configuredEngineRes);
        if (!configuredEngineRes.is_absolute() && !std::filesystem::exists(resolvedEngineRes, ec))
        {
            const std::filesystem::path engineFallback = Engine::PlatformPath::GetEngineRoot() / configuredEngineRes;
            if (std::filesystem::exists(engineFallback, ec))
                resolvedEngineRes = engineFallback;
        }
        Engine::PlatformPath::SetEngineResourceRoot(resolvedEngineRes);
    }

    const auto& assetRoot = Engine::PlatformPath::GetProjectAssetRoot();
    if (!AssetManager::Get().IsAssetIdentityIndexReadyFor(assetRoot))
        AssetManager::Get().RebuildAssetIdentityIndex(assetRoot);

    InitializeMeshes();

    const auto& manifest = EditorSettingsService::Get().GetProjectSettings().StartupManifestPath;
    return Engine::StartupResourceLoader::LoadPipeline(Engine::Utf8ToPath(manifest));
}
void Application::InitializeMeshes()
{
    auto& resourceManager = Engine::ResourceManager::Get();
    Engine::RegisterBuiltInPrimitiveMeshes(resourceManager);

    Mesh* gridMesh = TerrainUtility::CreateGridMesh(128.0f, 128.0f, 128);
    resourceManager.AddResource<Mesh>(L"TerrainGridMesh", gridMesh);

    if (Mesh* strip = TerrainUtility::CreateGridMesh(0.25f, 4.0f, 1, 128, /*reverseWinding=*/true))
    {
        resourceManager.AddResource<Mesh>(L"SplineTestStrip", strip);
    }
}
#pragma endregion

#pragma region Loop
void Application::Run(int argc, char* argv[])
{
    if (m_ExitBeforeLaunch)
        return;

    bool bIsRunning = true;
    m_QuitApproved = false;
    SDL_Event event;
    auto& timeManager = Engine::TimeManager::Get();

    bool wasPointerOverGameImage = false;
    bool measuredFirstPIEFrame = false;
    while (bIsRunning)
    {
#ifdef BAM_ENABLE_QT_EDITOR
        if (QtManager::IsCreated())
        {
            QtManager::Get().ProcessEvents();
            std::uint32_t hostPixelW = 0;
            std::uint32_t hostPixelH = 0;
            int hostLogicalW = 0;
            int hostLogicalH = 0;
            if (QtManager::Get().ConsumePendingHostResize(hostPixelW, hostPixelH, hostLogicalW, hostLogicalH))
            {
                if (m_Window && hostLogicalW > 0 && hostLogicalH > 0)
                    SDL_SetWindowSize(m_Window, hostLogicalW, hostLogicalH);
                if (RHI* rhi = Renderer::Get().GetRHI())
                    rhi->Resize(hostPixelW, hostPixelH);
            }
        }
#endif

        auto& settings = EditorSettingsService::Get();
        settings.ProcessPendingVSyncChange();

        if (settings.IsWindowChangePending())
        {
            settings.ProcessPendingWindowChange(CaptureApplicationState(), [this](const EditorWindowRequest& request)
                {
                    return SubmitWindowRequest(request);
                });
        }

        while (SDL_PollEvent(&event)) {
#ifdef BAM_ENABLE_QT_EDITOR
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && m_EnableQtShell && QtManager::IsCreated())
                QtManager::Get().FocusNativeHostWindow();
#endif
            ImGuiManager::Get().ProcessEvent(&event);
            InputManager::Get().ProcessEvent(event);
            if (event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_MAXIMIZED ||
                event.type == SDL_EVENT_WINDOW_RESTORED || event.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN ||
                event.type == SDL_EVENT_WINDOW_LEAVE_FULLSCREEN)
            {
                if (event.window.windowID == SDL_GetWindowID(m_Window))
                    CaptureEditorWindowState();
            }
            if (event.type == SDL_EVENT_TEXT_EDITING || event.type == SDL_EVENT_TEXT_EDITING_CANDIDATES)
            {
                int a = 10;

            }
            if (event.type == SDL_EVENT_QUIT ||
                (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                    event.window.windowID == SDL_GetWindowID(m_Window)))
            {
                ImGuiManager::Get().RequestQuit();
            }
            else if (event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
            {
                if (event.window.windowID != SDL_GetWindowID(m_Window))
                    continue;

                int pixelWidth = 0;
                int pixelHeight = 0;
                if (!SDL_GetWindowSizeInPixels(m_Window, &pixelWidth, &pixelHeight))
                    continue;

                if (pixelWidth <= 0 || pixelHeight <= 0)
                    continue;

                RHI* rhi = Renderer::Get().GetRHI();
                const EResult result = rhi->Resize(static_cast<uint32>(pixelWidth), static_cast<uint32>(pixelHeight));

                if (result != EResult::Success)
                {
                    EDITOR_LOG_ERROR("Window back buffer resize failed.");
                    bIsRunning = false;
                    break;
                }
            }
        }

        if (!bIsRunning)
            break;

        timeManager.Update();

        if (settings.IsWindowChangePending())
        {
            int pixelWidth = 0;
            int pixelHeight = 0;

            const bool hasPixelSize = SDL_GetWindowSizeInPixels(m_Window, &pixelWidth, &pixelHeight);
            auto* rhi = Renderer::Get().GetRHI();

            const bool outputReady = hasPixelSize && pixelWidth > 0 && pixelHeight > 0 && rhi &&
                rhi->GetSwapChainWidth() == static_cast<uint32>(pixelWidth) &&
                rhi->GetSwapChainHeight() == static_cast<uint32>(pixelHeight);

            settings.ObserveWindowChange(CaptureApplicationState(), outputReady);
        }

        f32 dt = timeManager.GetDeltaTime();
        UpdateTitle(dt);
        InputManager::Get().Update(dt);
        AssetManager::Get().Update(dt);
        // 씬 복원과 전환 완료 통지 사이에도 게임 모듈을 언로드하지 않는다.
        if ((!PIEManager::IsCreated() || PIEManager::Get().IsEditing()) && !ImGuiManager::Get().IsSceneLoading())
            HotReloadManager::Get().Update();
        ImGuiManager::Get().Update(dt);
        NotificationManager::Get().Update(dt);
        if (RecoveryManager::IsCreated())
            RecoveryManager::Get().Update(dt);

        auto& input = InputManager::Get();
        auto& imgui = ImGuiManager::Get();
        auto* gameView = dynamic_cast<GameViewportPanel*>(imgui.GetImGuiPanel(L"Game View"));
        const auto leftClickPosition = input.GetMouseButtonDownScreenPosition(EMouseButton::Left);
        const bool gameplayMouseCaptured = input.HasRelativeMouseCapture(Engine::EMouseCaptureContext::Gameplay);
        const bool leftClickOutsideGame = !gameplayMouseCaptured && input.IsMouseButtonDown(EMouseButton::Left) &&
            (!gameView || !leftClickPosition || !gameView->HitTestGameplayImage(*leftClickPosition));
        const bool activeEditorItemBlocksGameplay = ImGui::IsAnyItemActive() &&
            (!gameView || !gameView->HasPassiveBackgroundDrag());

        const bool allowGameplay = PIEManager::Get().IsPlaying() &&
            gameView && gameView->IsOpen() && gameView->IsFocused() &&
            input.HasKeyboardFocus() && !leftClickOutsideGame &&
            !ImGui::GetIO().WantTextInput && !activeEditorItemBlocksGameplay &&
            !imgui.GetDocumentController().HasPendingAction() &&
            !imgui.GetDocumentController().HasResourceConfirmation() &&
            !settings.IsWindowChangePending() && !ShortcutManager::Get().IsCapturing() &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

        f32 gameScrollDeltaY = 0.0f;
        if (allowGameplay)
        {
            for (const auto& sample : input.GetMouseWheelSamples())
            {
                if (gameplayMouseCaptured || gameView->HitTestGameplayImage(sample.ScreenPosition))
                    gameScrollDeltaY += sample.DeltaY;
            }
        }

        bool wheelConsumed = false;
        const bool pointerBlockedByUI = gameView &&
            gameView->UpdateRuntimeUI(input, allowGameplay && !gameplayMouseCaptured, gameScrollDeltaY, wheelConsumed);
        uint32 mouseButtons = gameView ? gameView->UpdateGameplayMouseButtons(input, allowGameplay) : 0;
        if (allowGameplay && gameplayMouseCaptured)
            mouseButtons = ~uint32{ 0 };
        if (pointerBlockedByUI)
            mouseButtons &= ~(uint32{ 1 } << static_cast<uint32>(EMouseButton::Left));

        const bool pointerOverGameImage =
            allowGameplay && gameView->HitTestGameplayImage(input.GetScreenMousePosition());

        Engine::InputActionMapMouseInput mouseInput;
        mouseInput.AllowedButtons = mouseButtons;
        mouseInput.ScrollDeltaY = wheelConsumed ? 0.0f : gameScrollDeltaY;
        if ((allowGameplay && gameplayMouseCaptured) || (pointerOverGameImage && wasPointerOverGameImage))
            mouseInput.MotionDelta = input.GetMouseDelta();

        wasPointerOverGameImage = pointerOverGameImage;
        input.EvaluateActionMap("Gameplay", allowGameplay, mouseInput);
        if (gameView)
            gameView->HandleClickToMove(input, allowGameplay, pointerBlockedByUI);

        if (PIEManager::Get().IsEditing())
            measuredFirstPIEFrame = false;
        const bool measurePIE = PIEManager::Get().IsPlaying() && !measuredFirstPIEFrame;
        using Clock = std::chrono::steady_clock;
        const auto gameplayStart = measurePIE ? Clock::now() : Clock::time_point{};
        auto fixedEnd = gameplayStart;
        auto updateEnd = gameplayStart;
        int firstPIESubSteps = 0;
        if (PIEManager::Get().IsPlaying())
        {
            constexpr int maxSubSteps = 2;
            int subStepsRan = 0;
            while (timeManager.IsFixedUpdateReady() && subStepsRan < maxSubSteps)
            {
                m_Runtime->FixedUpdate(timeManager.GetFixedStep());
                subStepsRan++;
            }
            if (subStepsRan >= maxSubSteps)
            {
                while (timeManager.IsFixedUpdateReady()) {}
            }

            if (measurePIE)
            {
                fixedEnd = Clock::now();
                SystemManager::Get().RequestUpdateTiming();
            }
            m_Runtime->Update(dt, false);
            if (measurePIE) updateEnd = Clock::now();
            m_Runtime->LateUpdate(dt);
            if (measurePIE) firstPIESubSteps = subStepsRan;
        }
        else if (PIEManager::Get().IsPaused() && PIEManager::Get().ConsumeSingleStepRequest())
        {
            while (timeManager.IsFixedUpdateReady())
            {
            }
            const f32 fixedStep = timeManager.GetFixedStep();
            m_Runtime->FixedUpdate(fixedStep);
            m_Runtime->Update(fixedStep, false);
            m_Runtime->LateUpdate(fixedStep);
        }
        else
        {
            while (timeManager.IsFixedUpdateReady())
            {
            }

            // [하이브리드 프리뷰] 뷰포트의 Realtime 토글이 켜져 있을 때만 시각 효과(Presentation) 시스템을 선별 틱
            bool shouldSimulate = false;
            if (auto* viewport = SceneViewportPanel::GetActiveSceneViewport())
            {
                shouldSimulate = viewport->IsRealtime();
            }

            if (shouldSimulate)
            {
                m_Runtime->Update(dt, false, static_cast<uint8>(Engine::ESystemPhase::Presentation));
            }

            m_Runtime->LateUpdate(dt);
        }
        const auto renderStart = measurePIE ? Clock::now() : Clock::time_point{};
        imgui.SubmitSceneAndGameViews(dt);
        m_Runtime->Render(dt);
        if (measurePIE)
        {
            const auto renderEnd = Clock::now();
            using Milliseconds = std::chrono::duration<double, std::milli>;
            EDITOR_LOG_INFO("[PIE] First game frame: gameplay={:.2f} ms (fixed={:.2f}, update={:.2f}, late={:.2f} ms), "
                "render call={:.2f} ms, fixed steps={}, dt={:.2f} ms",
                Milliseconds(renderStart - gameplayStart).count(), Milliseconds(fixedEnd - gameplayStart).count(),
                Milliseconds(updateEnd - fixedEnd).count(), Milliseconds(renderStart - updateEnd).count(),
                Milliseconds(renderEnd - renderStart).count(), firstPIESubSteps, static_cast<double>(dt) * 1000.0);
            measuredFirstPIEFrame = true;
        }

        if (m_QuitApproved)
            bIsRunning = false;
    }
}
void Application::UpdateTitle(f32 dt)
{
    static uint32 lastFPS = 0;

    uint32 currentFPS = Engine::TimeManager::Get().GetFPS();

    if (lastFPS != currentFPS)
    {
        lastFPS = currentFPS;
        std::string title = fmt::format("BamEngine Editor - FPS: {}", currentFPS);
        SDL_SetWindowTitle(m_Window, title.c_str());
#ifdef BAM_ENABLE_QT_EDITOR
        if (QtManager::IsCreated())
        {
            QtManager::Get().SetWindowTitle(title);
            QtManager::Get().RefreshFooterStatus();
        }
#endif
    }
}
#pragma endregion

#pragma region Settings
EditorApplicationState Application::CaptureApplicationState() const
{
    EditorApplicationState state;

    if (TimeManager::IsCreated())
    {
        state.HasTargetFPS = true;
        state.TargetFPS = TimeManager::Get().GetTargetFPS();
    }

    if (!m_Window)
        return state;

    state.HasWindow = true;

    const auto flags = SDL_GetWindowFlags(m_Window);
    state.WindowMinimized = (flags & SDL_WINDOW_MINIMIZED) != 0;
    state.WindowMaximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
    state.WindowFullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;

    int width = 0;
    int height = 0;

    if (SDL_GetWindowSize(m_Window, &width, &height))
    {
        state.HasWindowSize = true;
        state.WindowWidth = width;
        state.WindowHeight = height;
    }

    return state;
}

void Application::CaptureAndSaveEditorWorkspace()
{
    EditorSettingsService::Get().CaptureWindowState(CaptureApplicationState());

    if (m_ImGuiManager)
        EditorSettingsService::Get().CaptureWorkspace(*m_ImGuiManager);

#ifdef BAM_ENABLE_QT_EDITOR
    if (QtManager::IsCreated())
    {
        std::string qtGeometry;
        std::string qtState;
        QtManager::Get().SaveLayoutState(qtGeometry, qtState);
        EditorSettingsService::Get().CaptureQtShellLayout(qtGeometry, qtState);
    }
#endif

    EditorSettingsService::Get().SaveWorkspace();
}

void Application::RestoreLastEditedScene()
{
    const auto& workspace = EditorSettingsService::Get().GetWorkspace();
    const auto& project = EditorSettingsService::Get().GetProjectSettings();
    if (workspace.LastScenePath.empty() && project.StartupScenePath.empty())
        return;

    try
    {
        const auto path = StartupScene::ForLaunch(workspace.LastScenePath, project.StartupScenePath);
        if (path.empty() || !m_ImGuiManager || !m_ImGuiManager->RestoreSceneOnStartup(path))
            BAM_LOG(Warn, "Editor", "Workspace", "Cannot restore scene (last='{}', startup='{}')",
                workspace.LastScenePath, project.StartupScenePath);
    }
    catch (const std::filesystem::filesystem_error& error)
    {
        BAM_LOG(Warn, "Editor", "Workspace", "Invalid startup scene path: {}", error.what());
    }
}

EResult Application::SubmitWindowRequest(const EditorWindowRequest& request)
{
    if (!m_Window)
        return EResult::AccessDenied;

    if (!EditorWorkspace::HasValidWindowSize(request.Width, request.Height))
        return EResult::InvalidArgument;

    const auto fail = [](const char* operation)
        {
            BAM_LOG(Error, "Editor", "Window", "{} failed: {}", operation, SDL_GetError());
            return EResult::Fail;
        };

    if (!SDL_SetWindowFullscreen(m_Window, false))
        return fail("SDL_SetWindowFullscreen");

    if (!SDL_SyncWindow(m_Window))
        return fail("SDL_SyncWindow");

    if (SDL_GetWindowFlags(m_Window) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED))
    {
        if (!SDL_RestoreWindow(m_Window))
            return fail("SDL_RestoreWindow");

        if (!SDL_SyncWindow(m_Window))
            return fail("SDL_SyncWindow");
    }

    if (!SDL_SetWindowSize(m_Window, request.Width, request.Height))
        return fail("SDL_SetWindowSize");

    if (!SDL_SetWindowPosition(m_Window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED))
        return fail("SDL_SetWindowPosition");

    if (!SDL_SyncWindow(m_Window))
        return fail("SDL_SyncWindow");

    int width = 0;
    int height = 0;

    if (!SDL_GetWindowSize(m_Window, &width, &height))
        return fail("SDL_GetWindowSize");

    if (width != request.Width || height != request.Height)
    {
        BAM_LOG(Error, "Editor", "Window", "Requested windowed size was not accepted");
        return EResult::Fail;
    }

    if (request.Maximized)
    {
        if (!SDL_MaximizeWindow(m_Window))
            return fail("SDL_MaximizeWindow");

        if (!SDL_SyncWindow(m_Window))
            return fail("SDL_SyncWindow");
    }

    if (request.Fullscreen)
    {
        if (!SDL_SetWindowFullscreen(m_Window, true))
            return fail("SDL_SetWindowFullscreen");

        if (!SDL_SyncWindow(m_Window))
            return fail("SDL_SyncWindow");
    }

    return EResult::Success;
}

void Application::CaptureEditorWindowState()
{
    EditorSettingsService::Get().CaptureWindowState(CaptureApplicationState());
}
#pragma endregion
