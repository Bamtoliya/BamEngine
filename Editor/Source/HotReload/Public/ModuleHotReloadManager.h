#pragma once

#include "HotReloaderInterface.h"
#include "ModuleInterface.h"
#include <efsw/efsw.hpp>

BEGIN(Editor)

enum class EHotReloadState : uint8 { Idle, Reloading, Failed };

class ModuleHotReloadManager final : public IHotReloader
{
#pragma region Constructor&Destructor
private:
    ModuleHotReloadManager() = default;
    virtual ~ModuleHotReloadManager() = default;
    EResult Initialize(void* arg = nullptr);
public:
    static ModuleHotReloadManager* Create(void* arg = nullptr);
    void Free() override;
#pragma endregion

public:
    void Update() override;

    EResult LoadModule(const std::filesystem::path& dllPath);
    EResult UnloadModule();
    EResult UnloadAndStopWatching();
    void RequestReload();
    void RequestUnload();
    void OnBuildFinished(bool success);
    void Quiesce();
    void PrepareWatchForUnbuiltModule(const std::filesystem::path& dllPath);
    void SetShadowDirectory(const std::filesystem::path& shadowDir);
    void NotifyPostReloadCallbacks();

    [[nodiscard]] bool IsLoaded() const { return m_CurrentModule != nullptr; }
    [[nodiscard]] EHotReloadState GetState() const { return m_State; }
    [[nodiscard]] Engine::IModule* GetModule() const { return m_CurrentModule; }
    [[nodiscard]] uint32 GetReloadIndex() const { return m_ReloadIndex; }
    [[nodiscard]] const std::filesystem::path& GetOriginalDllPath() const { return m_OriginalDllPath; }
    [[nodiscard]] const std::filesystem::path& GetCurrentShadowDllPath() const { return m_CurrentShadowDllPath; }

public:
    // 실제 재로드 직전에만 실행한다. 편집 상태 보관이 실패하면 기존 DLL을 유지한다.
    void SetPrepareReloadCallback(std::function<bool()> callback) { m_PrepareReload = std::move(callback); }
    using PreUnloadCallback = std::function<bool()>;
    void RegisterPreUnloadCallback(PreUnloadCallback callback)
    {
        if (callback) m_PreUnloadCallbacks.push_back(std::move(callback));
    }

    using PostReloadCallback = std::function<void()>;
    void RegisterPostReloadCallback(PostReloadCallback callback)
    {
        if (callback) m_PostReloadCallbacks.push_back(std::move(callback));
    }
private:
    EResult ReloadModule();
    EResult LoadShadowCopy(const std::filesystem::path& shadowDllPath);
    std::filesystem::path CreateShadowCopy(const std::filesystem::path& srcDllPath);
    void CleanupShadowCopies();
    void StartWatching(const std::filesystem::path& dllPath);
    void StopWatching();    
private:
    EHotReloadState m_State = EHotReloadState::Idle;
    bool m_ReloadRequested = false;
    bool m_UnloadRequested = false;
    std::filesystem::path m_OriginalDllPath;
    std::filesystem::path m_CurrentShadowDllPath;
    std::filesystem::path m_ShadowDirectory = L"Temp/HotReload";

    HMODULE m_ModuleHandle = nullptr;
    Engine::IModule* m_CurrentModule = nullptr;
    DestroyModuleFunc m_DestroyFunc = nullptr;
    uint32 m_ReloadIndex = 0;
    std::function<bool()> m_PrepareReload;
    std::vector<PreUnloadCallback> m_PreUnloadCallbacks;
    std::vector<PostReloadCallback> m_PostReloadCallbacks;
    // efsw 자동 감지 관련
    efsw::FileWatcher* m_FileWatcher = nullptr;
    efsw::FileWatchListener* m_FileListener = nullptr;
    efsw::WatchID m_WatchID = 0;
    std::string m_WatchedFileName;
};

END
