#include "ModuleManager.h"
#include "ConsoleRegistry.h"
#include "Logger.h"
#include "Functions.h"
#include "Unicode.h"
#include <vector>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

#include "EngineServiceSlot.h"

namespace { Engine::EngineServiceSlot<ModuleManager> s_ModuleManagerSlot; }

ModuleManager* ModuleManager::CreateInstance(void* arg)
{
    auto* instance = new ModuleManager();
    if (IsFailure(instance->Initialize(arg)))
    {
        delete instance;
        return nullptr;
    }
    return instance;
}
void ModuleManager::BindActiveInstance(ModuleManager* instance) noexcept { s_ModuleManagerSlot.Bind(instance); }
void ModuleManager::UnbindActiveInstance(ModuleManager* instance) noexcept { s_ModuleManagerSlot.Unbind(instance); }
ModuleManager* ModuleManager::Create(void* arg) { return s_ModuleManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
ModuleManager& ModuleManager::Get() { return s_ModuleManagerSlot.GetRequired(); }
int32_t ModuleManager::Destroy() { return s_ModuleManagerSlot.DestroyActive(); }
bool ModuleManager::IsCreated() noexcept { return s_ModuleManagerSlot.IsBound(); }

EResult ModuleManager::Initialize(void* arg)
{
    BAM_LOG(Info, "Engine","ModuleManager", "ModuleManager initialized.");
    return EResult::Success;
}

void ModuleManager::Free()
{
    UnloadAllModules();
}

EResult ModuleManager::LoadModule(const std::wstring& moduleName, const std::filesystem::path& dllPath)
{
    if (moduleName.empty() || dllPath.empty())
        return EResult::InvalidArgument;

#if !defined(_WIN32)
    return EResult::NotImplemented;
#else
    if (m_Modules.find(moduleName) != m_Modules.end())
    {
        BAM_LOG(Warn, "Engine","ModuleManager", "Module already loaded: {}", Engine::Unicode::WideToUtf8(moduleName));
        return EResult::AlreadyInitialized;
    }

    std::error_code ec;
    if (!std::filesystem::exists(dllPath, ec))
    {
        BAM_LOG(Error, "Engine","ModuleManager", "DLL file not found: {}", dllPath.string());
        return EResult::FileNotFound;
    }

    std::error_code absEc;
    const std::filesystem::path absDllPath = std::filesystem::absolute(dllPath, absEc).lexically_normal();
    const std::filesystem::path& loadPath = absEc ? dllPath : absDllPath;
    HMODULE hModule = LoadLibraryExW(loadPath.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    const DWORD loadExErr = hModule ? ERROR_SUCCESS : GetLastError();
    DWORD fallbackErr = ERROR_SUCCESS;
    if (!hModule)
    {
        hModule = LoadLibraryW(loadPath.c_str());
        if (!hModule)
            fallbackErr = GetLastError();
    }
    if (!hModule)
    {
        BAM_LOG(Error, "Engine", "ModuleManager",
            "LoadLibraryExW (code={}) / LoadLibraryW (code={}) failed: {}",
            loadExErr, fallbackErr, dllPath.string());
        return EResult::Fail;
    }

    const auto getCompatibility = reinterpret_cast<GetRuntimeModuleCompatibilityFunc>(
        GetProcAddress(hModule, "BamGetRuntimeModuleCompatibility"));

    const char* compatibility = getCompatibility ? getCompatibility() : nullptr;

    if (!compatibility || std::string_view(compatibility) != RuntimeModuleCompatibility)
    {
        BAM_LOG(Error, "Engine", "ModuleManager",
            "Module ABI mismatch. Expected: {}, Actual: {}, Path: {}",
            RuntimeModuleCompatibility,
            compatibility ? compatibility : "(missing)",
            dllPath.string());

        FreeLibrary(hModule);

        return EResult::Fail;
    }
    auto createFunc = reinterpret_cast<CreateModuleFunc>(GetProcAddress(hModule, "CreateModule"));
    auto destroyFunc = reinterpret_cast<DestroyModuleFunc>(GetProcAddress(hModule, "DestroyModule"));

    if (!createFunc || !destroyFunc)
    {
        BAM_LOG(Error, "Engine","ModuleManager", "Entry point functions not found in: {}", dllPath.string());
        FreeLibrary(hModule);
        return EResult::Fail;
    }

    IModule* instance = createFunc();
    if (!instance)
    {
        BAM_LOG(Error, "Engine","ModuleManager", "CreateModule returned nullptr.");
        FreeLibrary(hModule);
        return EResult::Fail;
    }

    // 모듈 초기화 수명주기 훅 호출
    instance->OnLoad();

    LoadedModuleInfo info;
    info.Name = moduleName;
    info.DllPath = dllPath;
    info.Handle = hModule;
    info.Instance = instance;
    info.DestroyFunc = destroyFunc;

    m_Modules.emplace(moduleName, std::move(info));
    BAM_LOG(Info, "Engine","ModuleManager", "Module loaded: {} (from {})",
        Engine::Unicode::WideToUtf8(moduleName), dllPath.string());

    return EResult::Success;
#endif
}

EResult ModuleManager::UnloadModule(const std::wstring& moduleName)
{
    auto it = m_Modules.find(moduleName);
    if (it == m_Modules.end())
        return EResult::Fail;

    LoadedModuleInfo& info = it->second;

    if (info.Instance)
    {
        info.Instance->OnUnload();
        ConsoleRegistry::Get().UnregisterByOwner(info.Instance);
        if (info.DestroyFunc)
            info.DestroyFunc(info.Instance);
        info.Instance = nullptr;
    }

#if defined(_WIN32)
    if (info.Handle)
    {
        FreeLibrary(static_cast<HMODULE>(info.Handle));
        info.Handle = nullptr;
    }
#endif

    BAM_LOG(Info, "Engine","ModuleManager", "Module unloaded: {}", Engine::Unicode::WideToUtf8(moduleName));
    m_Modules.erase(it);

    return EResult::Success;
}

EResult ModuleManager::ReloadModule(const std::wstring& moduleName, const std::filesystem::path& newDllPath)
{
#if !defined(_WIN32)
    (void)moduleName;
    (void)newDllPath;
    return EResult::NotImplemented;
#else
    auto it = m_Modules.find(moduleName);
    if (it == m_Modules.end())
        return EResult::Fail;

    BAM_LOG(Info, "Engine","ModuleManager", "Reloading module: {}", Engine::Unicode::WideToUtf8(moduleName));

    // 1. 핫리로드 전처리 훅
    if (it->second.Instance)
        it->second.Instance->OnPreHotReload();

    // 2. 기존 모듈 언로드
    UnloadModule(moduleName);

    // 3. 새 DLL 로드
    const EResult loadResult = LoadModule(moduleName, newDllPath);
    if (loadResult != EResult::Success)
    {
        BAM_LOG(Error, "Engine","ModuleManager", "Failed to reload module: {}", ResultToString(loadResult));
        return loadResult;
    }

    // 4. 핫리로드 후처리 훅
    auto newIt = m_Modules.find(moduleName);
    if (newIt != m_Modules.end() && newIt->second.Instance)
        newIt->second.Instance->OnPostHotReload();
                
    BAM_LOG(Info, "Engine","ModuleManager", "Module reload completed: {}", Engine::Unicode::WideToUtf8(moduleName));
    return EResult::Success;
#endif
}

void ModuleManager::UnloadAllModules()
{
    std::vector<std::wstring> names;
    names.reserve(m_Modules.size());
    for (const auto& [name, _] : m_Modules)
        names.push_back(name);

    for (const auto& name : names)
        UnloadModule(name);

    m_Modules.clear();
}

IModule* ModuleManager::GetModule(const std::wstring& moduleName) const
{
    const auto it = m_Modules.find(moduleName);
    return (it != m_Modules.end()) ? it->second.Instance : nullptr;
}

bool ModuleManager::IsModuleLoaded(const std::wstring& moduleName) const
{
    return m_Modules.find(moduleName) != m_Modules.end();
}

const LoadedModuleInfo* ModuleManager::GetModuleInfo(const std::wstring& moduleName) const
{
    const auto it = m_Modules.find(moduleName);
    return (it != m_Modules.end()) ? &it->second : nullptr;
}

void* ModuleManager::GetSymbolAddress(const std::wstring& moduleName, const char* symbolName) const
{
#if defined(_WIN32)
    if (!symbolName || symbolName[0] == '\0')
        return nullptr;
    const auto it = m_Modules.find(moduleName);
    if (it == m_Modules.end() || !it->second.Handle)
        return nullptr;
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(it->second.Handle), symbolName));
#else
    (void)moduleName;
    (void)symbolName;
    return nullptr;
#endif
}