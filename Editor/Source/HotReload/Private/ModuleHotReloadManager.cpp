#include "ModuleHotReloadManager.h"
#include "ConsoleRegistry.h"
#include "PIEManager.h"
#include "Functions.h"
#include "Renderer.h"
#include "ResourcePreloader.h"
#include "PrefabModeManager.h"

namespace
{
    // 프리팹 모드는 메인 씬을 따로 보관하므로 언로드 전에 정리할 수 없다. 모드를 나간 뒤 리로드한다.
    bool IsPrefabModeOpen()
    {
        return PrefabModeManager::IsCreated() && PrefabModeManager::Get().IsInPrefabMode();
    }
}

// efsw 파일 이벤트 리스너
class ModuleHotReloadFileListener final : public efsw::FileWatchListener
{
public:
    explicit ModuleHotReloadFileListener(ModuleHotReloadManager* manager, std::string targetFilename)
        : m_Manager(manager), m_TargetFilename(std::move(targetFilename)) {
    }

    void handleFileAction(efsw::WatchID watchid, const std::string& dir, const std::string& filename,
        efsw::Action action, std::string oldFilename) override
    {
        if (filename == m_TargetFilename && (action == efsw::Action::Modified || action == efsw::Action::Add || action == efsw::Action::Moved))
        {
            try
            {
                const auto fullPath = Engine::Utf8ToPath(dir) / Engine::Utf8ToPath(filename);
                EDITOR_LOG_INFO("[HotReload] Detected module change: {} (action: {})", filename, static_cast<int>(action));
                if (m_Manager) 
                    m_Manager->NotifyFileModified(fullPath);
            }
            catch (const std::exception& error)
            {
                EDITOR_LOG_WARN("[HotReload] Ignored module file event: {}, {}", filename, error.what());
            }
            catch (...)
            {
                EDITOR_LOG_WARN("[HotReload] Ignored module file event: {}", filename);
            }
        }
    }

private:
    ModuleHotReloadManager* m_Manager = nullptr;
    std::string m_TargetFilename;
};

#pragma region Constructor&Destructor
EResult ModuleHotReloadManager::Initialize(void* arg)
{
    std::error_code ec;
    std::filesystem::create_directories(m_ShadowDirectory, ec);
    CleanupShadowCopies();
    return EResult::Success;
}

void ModuleHotReloadManager::Free()
{
    StopWatching();
    UnloadModule();
    CleanupShadowCopies();
    __super::Free();
}
ModuleHotReloadManager* ModuleHotReloadManager::Create(void* arg)
{
	ModuleHotReloadManager* instance = new ModuleHotReloadManager();
	if (instance->Initialize(arg) != EResult::Success)
	{
        instance->Free();
		delete instance;
		return nullptr;
	}
	return instance;
}
#pragma endregion

void ModuleHotReloadManager::Update()
{
    if (m_State == EHotReloadState::Reloading || m_OriginalDllPath.empty())
        return;
    if (m_UnloadRequested)
    {
        m_UnloadRequested = false;
        UnloadModule();
        return;
    }
    // 작업 스레드가 리플렉션 등록 정보를 읽는 동안에는 모듈을 바꾸지 않고 다음 프레임에 다시 확인한다.
    if (Engine::ResourcePreloader::IsAnyActive() || IsPrefabModeOpen() ||
        (PIEManager::IsCreated() && !PIEManager::Get().IsEditing()))
        return;

    if (!m_ReloadRequested)
    {
        if (CollectReadyFiles(std::chrono::milliseconds(250)).empty())
            return;
        EDITOR_LOG_INFO("[HotReload] Auto-reload triggered by file change!");
    }

    m_ReloadRequested = false;
    ReloadModule();
}


void ModuleHotReloadManager::RequestReload()
{
    m_UnloadRequested = false;
    m_ReloadRequested = !m_OriginalDllPath.empty();
}

void ModuleHotReloadManager::RequestUnload()
{
    m_ReloadRequested = false;
    m_UnloadRequested = IsLoaded();
}

void ModuleHotReloadManager::OnBuildFinished(bool success)
{
    ClearPendingFiles();
    m_ReloadRequested = success && !m_OriginalDllPath.empty();
}

void ModuleHotReloadManager::StartWatching(const std::filesystem::path& dllPath)
{
    StopWatching();

    m_WatchedFileName = dllPath.filename().string();
    const std::filesystem::path watchDir = dllPath.parent_path();
    std::error_code ec;
    if (watchDir.empty() || !std::filesystem::is_directory(watchDir, ec))
    {
        EDITOR_LOG_INFO("[HotReload] Skipping watch (directory not created yet): {}", watchDir.string());
        return;
    }

    m_FileWatcher = new efsw::FileWatcher();
    m_FileListener = new ModuleHotReloadFileListener(this, m_WatchedFileName);
    const auto watchStr = Engine::Unicode::WideToUtf8(watchDir.wstring());
    m_WatchID = m_FileWatcher->addWatch(watchStr, m_FileListener, false);
    m_FileWatcher->watch();

    EDITOR_LOG_INFO("[HotReload] Watching for changes: {}", watchStr);
}

void ModuleHotReloadManager::StopWatching()
{
    if (m_FileWatcher)
    {
        if (m_WatchID > 0) m_FileWatcher->removeWatch(m_WatchID);
        delete m_FileWatcher;
        m_FileWatcher = nullptr;
    }
    if (m_FileListener)
    {
        delete m_FileListener;
        m_FileListener = nullptr;
    }
    m_WatchID = 0;
}

std::filesystem::path ModuleHotReloadManager::CreateShadowCopy(const std::filesystem::path& srcDllPath)
{
    std::error_code ec;

    // 링커가 기존 파일을 지우고 새 파일을 완전히 쓸 때까지 최대 1.5초(50ms x 30회) 안전 대기
    bool fileReady = false;
    for (int retry = 0; retry < 30; ++retry)
    {
        if (std::filesystem::exists(srcDllPath, ec))
        {
            HANDLE hFile = CreateFileW(srcDllPath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile != INVALID_HANDLE_VALUE)
            {
                CloseHandle(hFile);
                fileReady = true;
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    if (!fileReady)
    {
        EDITOR_LOG_ERROR("[HotReload] Original module not ready or locked: {}", srcDllPath.string());
        return {};
    }

    std::filesystem::create_directories(m_ShadowDirectory, ec);
    m_ReloadIndex++;
    const std::wstring stem = srcDllPath.stem().wstring();
    const std::filesystem::path destDll = m_ShadowDirectory / (stem + L"_" + std::to_wstring(m_ReloadIndex) + L".dll");

    std::filesystem::copy_file(srcDllPath, destDll, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
        EDITOR_LOG_ERROR("[HotReload] Failed to copy shadow DLL: {}", ec.message());
        return {};
    }

    // PDB 파일도 있으면 복사하여 디버깅 심볼 유지
    const std::filesystem::path srcPdb = srcDllPath.parent_path() / (stem + L".pdb");
    if (std::filesystem::exists(srcPdb, ec))
    {
        const std::filesystem::path destPdb = m_ShadowDirectory / (stem + L"_" + std::to_wstring(m_ReloadIndex) + L".pdb");
        std::filesystem::copy_file(srcPdb, destPdb, std::filesystem::copy_options::overwrite_existing, ec);
    }

    return destDll;
}

EResult ModuleHotReloadManager::LoadModule(const std::filesystem::path& dllPath)
{
    if (m_CurrentModule != nullptr)
        return EResult::AlreadyInitialized;

    m_OriginalDllPath = dllPath;
    const auto shadowDllPath = CreateShadowCopy(m_OriginalDllPath);
    const auto result = shadowDllPath.empty() ? EResult::FileNotFound : LoadShadowCopy(shadowDllPath);
    m_State = result == EResult::Success ? EHotReloadState::Idle : EHotReloadState::Failed;
    if (result != EResult::Success)
        StartWatching(m_OriginalDllPath);
    return result;
}

EResult ModuleHotReloadManager::LoadShadowCopy(const std::filesystem::path& shadowDllPath)
{
    m_CurrentShadowDllPath = shadowDllPath;

    // 원본 DLL 디렉터리(Binaries/Win64/...)의 동반 런타임 DLL을 핫리로드 섀도우 DLL도 찾을 수 있게 검색 경로에 임시 추가한다.
    std::error_code pathEc;
    const auto absShadowPath = std::filesystem::absolute(m_CurrentShadowDllPath, pathEc).lexically_normal();
    const auto& loadPath = pathEc ? m_CurrentShadowDllPath : absShadowPath;

    DLL_DIRECTORY_COOKIE origDirCookie = nullptr;
    if (!m_OriginalDllPath.empty())
    {
        std::error_code origEc;
        const auto absOrigDir = std::filesystem::absolute(m_OriginalDllPath.parent_path(), origEc).lexically_normal();
        if (!origEc && !absOrigDir.empty())
            origDirCookie = AddDllDirectory(absOrigDir.c_str());
    }

    m_ModuleHandle = LoadLibraryExW(loadPath.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    const DWORD loadExErr = m_ModuleHandle ? ERROR_SUCCESS : GetLastError();
    DWORD fallbackErr = ERROR_SUCCESS;
    if (!m_ModuleHandle)
    {
        m_ModuleHandle = LoadLibraryW(loadPath.c_str());
        if (!m_ModuleHandle)
            fallbackErr = GetLastError();
    }

    if (origDirCookie)
        RemoveDllDirectory(origDirCookie);

    if (!m_ModuleHandle)
    {
        EDITOR_LOG_ERROR("[HotReload] LoadLibraryExW (code={}) / LoadLibraryW (code={}) failed: {}",
            loadExErr, fallbackErr, m_CurrentShadowDllPath.string());
        return EResult::Fail;
    }

    const auto getCompatibility = reinterpret_cast<GetRuntimeModuleCompatibilityFunc>(
        GetProcAddress(m_ModuleHandle, "BamGetRuntimeModuleCompatibility"));

    const char* compatibility = getCompatibility ? getCompatibility() : nullptr;

    if (!compatibility ||
        std::string_view(compatibility) != Engine::RuntimeModuleCompatibility)
    {
        EDITOR_LOG_ERROR(
            "[HotReload] Module ABI mismatch. Expected: {}, Actual: {}, Path: {}",
            Engine::RuntimeModuleCompatibility,
            compatibility ? compatibility : "(missing)",
            m_CurrentShadowDllPath.string());

        FreeLibrary(m_ModuleHandle);

        m_ModuleHandle = nullptr;
        m_DestroyFunc = nullptr;

        return EResult::Fail;
    }
    auto createFunc = reinterpret_cast<CreateModuleFunc>(GetProcAddress(m_ModuleHandle, "CreateModule"));
    m_DestroyFunc = reinterpret_cast<DestroyModuleFunc>(GetProcAddress(m_ModuleHandle, "DestroyModule"));

    if (!createFunc || !m_DestroyFunc)
    {
        EDITOR_LOG_ERROR("[HotReload] Failed to find module entry functions in: {}", m_CurrentShadowDllPath.string());
        FreeLibrary(m_ModuleHandle);
        m_ModuleHandle = nullptr;
        return EResult::Fail;
    }

    m_CurrentModule = createFunc();
    if (!m_CurrentModule)
    {
        EDITOR_LOG_ERROR("[HotReload] CreateModule returned nullptr.");
        FreeLibrary(m_ModuleHandle);
        m_ModuleHandle = nullptr;
        return EResult::Fail;
    }

    m_CurrentModule->OnLoad();
    EDITOR_LOG_INFO("[HotReload] Successfully loaded game module: {}", m_CurrentShadowDllPath.string());

    // 성공적으로 로드되면 해당 DLL 디렉터리 감시 시작
    StartWatching(m_OriginalDllPath);

    return EResult::Success;
}

EResult ModuleHotReloadManager::UnloadModule()
{
    if (!m_CurrentModule && !m_ModuleHandle)
        return EResult::Success;

    if (PIEManager::IsCreated() && !PIEManager::Get().IsEditing())
    {
        EDITOR_LOG_WARN("[HotReload] Stop PIE before unloading the game module.");
        return EResult::Fail;
    }

    if (Engine::ResourcePreloader::IsAnyActive())
    {
        EDITOR_LOG_WARN("[HotReload] Module unload is blocked while scene resources are loading.");
        return EResult::Fail;
    }
    if (IsPrefabModeOpen())
    {
        EDITOR_LOG_WARN("[HotReload] Module unload is blocked while Prefab Mode is open. Exit Prefab Mode to unload.");
        return EResult::Fail;
    }

    // DLL이 FreeLibrary로 언로드되기 전에 에디터가 들고 있는 동적 컴포넌트 스냅샷 등을 먼저 해제한다.
    for (const auto& cb : m_PreUnloadCallbacks)
    {
        if (cb && !cb())
        {
            EDITOR_LOG_ERROR("[HotReload] Scene cleanup blocked module unload.");
            return EResult::Fail;
        }
    }

    // 게임 모듈이 제출한 렌더 커맨드/외부 후처리 효과가 렌더 스레드에서 실행 중일 수 있으므로 언로드 전에 동기화한다.
    if (Engine::Renderer::IsCreated())
        Engine::Renderer::Get().FlushRenderThread();

    if (m_CurrentModule)
    {
        m_CurrentModule->OnUnload();
        Engine::ConsoleRegistry::Get().UnregisterByOwner(m_CurrentModule);
        if (m_DestroyFunc)
            m_DestroyFunc(m_CurrentModule);
        m_CurrentModule = nullptr;
        m_DestroyFunc = nullptr;
    }

    if (m_ModuleHandle)
    {
        FreeLibrary(m_ModuleHandle);
        m_ModuleHandle = nullptr;
    }

    std::error_code ec;
    if (!m_CurrentShadowDllPath.empty())
    {
        std::filesystem::remove(m_CurrentShadowDllPath, ec);
        m_CurrentShadowDllPath.clear();
    }

    return EResult::Success;
}

EResult ModuleHotReloadManager::UnloadAndStopWatching()
{
    const bool hadModule = (m_CurrentModule != nullptr || m_ModuleHandle != nullptr);
    const EResult res = UnloadModule();
    if (res != EResult::Success)
        return res;
    Quiesce();
    m_OriginalDllPath.clear();
    m_WatchedFileName.clear();
    m_State = EHotReloadState::Idle;
    if (hadModule)
        NotifyPostReloadCallbacks();
    return res;
}

void ModuleHotReloadManager::Quiesce()
{
    m_UnloadRequested = false;
    m_ReloadRequested = false;
    StopWatching();
    ClearPendingFiles();
}

void ModuleHotReloadManager::PrepareWatchForUnbuiltModule(const std::filesystem::path& dllPath)
{
    Quiesce();
    m_OriginalDllPath = dllPath;
    m_State = EHotReloadState::Idle;
    if (!m_OriginalDllPath.empty())
        StartWatching(m_OriginalDllPath);
}

void ModuleHotReloadManager::SetShadowDirectory(const std::filesystem::path& shadowDir)
{
    if (shadowDir.empty())
        return;
    m_ShadowDirectory = shadowDir;
    std::error_code ec;
    std::filesystem::create_directories(m_ShadowDirectory, ec);
}

void ModuleHotReloadManager::NotifyPostReloadCallbacks()
{
    for (const auto& callback : m_PostReloadCallbacks)
    {
        if (callback) callback();
    }
}

EResult ModuleHotReloadManager::ReloadModule()
{
    if (m_OriginalDllPath.empty())
        return EResult::AlreadyInitialized;
    if (Engine::ResourcePreloader::IsAnyActive())
    {
        EDITOR_LOG_WARN("[HotReload] Module reload is blocked while scene resources are loading.");
        return EResult::Fail;
    }
    if (IsPrefabModeOpen())
    {
        EDITOR_LOG_WARN("[HotReload] Module reload is blocked while Prefab Mode is open. Exit Prefab Mode to reload.");
        return EResult::Fail;
    }

    const auto shadowDllPath = CreateShadowCopy(m_OriginalDllPath);
    if (shadowDllPath.empty())
        return EResult::FileNotFound;

    if (m_CurrentModule && m_PrepareReload && !m_PrepareReload())
    {
        m_State = EHotReloadState::Failed;
        EDITOR_LOG_ERROR("[HotReload] Cannot preserve the edit scene. Keeping the current module loaded.");
        return EResult::Fail;
    }

    m_State = EHotReloadState::Reloading;
    EDITOR_LOG_INFO("[HotReload] Reloading module: {}", m_OriginalDllPath.string());

    if (m_CurrentModule)
        m_CurrentModule->OnPreHotReload();

    const auto unloaded = UnloadModule();
    if (unloaded != EResult::Success)
    {
        m_State = EHotReloadState::Failed;
        return unloaded;
    }

    const EResult result = LoadShadowCopy(shadowDllPath);
    if (result != EResult::Success)
    {
        m_State = EHotReloadState::Failed;
        EDITOR_LOG_ERROR("[HotReload] Reload failed: {}", ResultToString(result));
        if (PIEManager::IsCreated() && PIEManager::Get().IsPlaying())
        {
            PIEManager::Get().Pause();
            EDITOR_LOG_WARN("[HotReload] PIE execution paused automatically to prevent crash from unloaded module.");
        }
        return result;
    }

    if (m_CurrentModule)
        m_CurrentModule->OnPostHotReload();

    ClearPendingFiles();
    m_State = EHotReloadState::Idle;
    NotifyPostReloadCallbacks();

    EDITOR_LOG_INFO("[HotReload] Module reloaded successfully (Version: {})", m_ReloadIndex);
    return EResult::Success;
}

void ModuleHotReloadManager::CleanupShadowCopies()
{
    std::error_code ec;
    if (!std::filesystem::exists(m_ShadowDirectory, ec)) return;

    for (const auto& entry : std::filesystem::directory_iterator(m_ShadowDirectory, ec))
    {
        if (entry.is_regular_file())
            std::filesystem::remove(entry.path(), ec);
    }
}
