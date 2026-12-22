#include "RuntimePluginManager.h"
#include "ConsoleRegistry.h"
#include "LocalizationCatalogRegistry.h"
#include "Logger.h"
#include "PlatformPath.h"
#include "ReflectionRegistry.h"
#include "RuntimeSystemRegistry.h"
#include "Unicode.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cwctype>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace
{
    void SetPluginManagerError(std::string* outError, std::string_view message)
    {
        if (outError)
            *outError = std::string(message);
    }

    std::wstring ToLowerW(std::wstring_view text)
    {
        std::wstring result;
        result.reserve(text.size());
        for (wchar_t ch : text)
            result.push_back(static_cast<wchar_t>(std::towlower(ch)));
        return result;
    }

    bool IsPluginManifestFile(const std::filesystem::path& path)
    {
        const std::wstring filename = ToLowerW(path.filename().wstring());
        if (filename == L"plugin.json")
            return true;
        constexpr std::wstring_view suffix = L".bamplugin.json";
        return filename.size() > suffix.size() && filename.ends_with(suffix);
    }

    void AppendUniqueExistingDir(std::vector<std::filesystem::path>& roots,
        std::unordered_set<std::wstring>& seen,
        const std::filesystem::path& candidate)
    {
        if (candidate.empty())
            return;

        std::error_code ec;
        if (!std::filesystem::is_directory(candidate, ec))
            return;

        const auto norm = Engine::PlatformPath::Normalize(candidate);
        const std::wstring key = ToLowerW(norm.wstring());
        if (seen.insert(key).second)
            roots.push_back(norm);
    }

    std::filesystem::path GetExecutableDirectory()
    {
#if defined(_WIN32)
        wchar_t buffer[MAX_PATH] = {};
        const DWORD len = ::GetModuleFileNameW(nullptr, buffer, MAX_PATH);
        if (len > 0 && len < MAX_PATH)
            return Engine::PlatformPath::Normalize(std::filesystem::path(buffer).parent_path());
#endif
        return {};
    }
}

BEGIN(Engine)

RuntimePluginManager& RuntimePluginManager::Get()
{
    static RuntimePluginManager s_Instance;
    return s_Instance;
}

std::span<const BuiltinEngineModuleInfo> RuntimePluginManager::GetBuiltinEngineModules()
{
    static constexpr std::array<BuiltinEngineModuleInfo, 8> kModules = {{
        {
            "com.bam.tilemap",
            "BamTilemap",
            "2D tilemap rendering, tile palette editor, and grid painting tools.",
            BAM_WITH_TILEMAP_MODULE != 0
        },
        {
            "com.bam.timeline",
            "BamTimeline",
            "Cutscene and animation timeline sequencer runtime and editor panel.",
            BAM_WITH_TIMELINE_MODULE != 0
        },
        {
            "com.bam.ai",
            "BamAI",
            "Behavior tree, decision graph runtime, and AI Graph Editor.",
            BAM_WITH_AI_MODULE != 0
        },
        {
            "com.bam.navigation",
            "BamNavigation",
            "NavMesh generation, pathfinding queries, and NavigationSystem.",
            BAM_WITH_NAVIGATION_MODULE != 0
        },
        {
            "com.bam.network",
            "BamNetwork",
            "Multiplayer networking, replication, and Network Profiler.",
            BAM_WITH_NETWORK_MODULE != 0
        },
        {
            "com.bam.spline",
            "BamSpline",
            "Spline follower runtime, frame tables, placement, and spline mesh tools.",
            BAM_WITH_SPLINE_MODULE != 0
        },
        {
            "com.bam.terrain",
            "BamTerrain",
            "Landscape sculpting, terrain physics collision, layers, and foliage editors.",
            BAM_WITH_TERRAIN_MODULE != 0
        },
        {
            "com.bam.simulation",
            "BamSimulation",
            "Reinforcement learning policy inference and rig parameter optimization.",
            BAM_WITH_SIMULATION_MODULE != 0
        }
    }};
    return kModules;
}

const BuiltinEngineModuleInfo* RuntimePluginManager::FindBuiltinEngineModule(std::string_view moduleId)
{
    for (const auto& info : GetBuiltinEngineModules())
    {
        if (info.Id == moduleId)
            return &info;
    }
    return nullptr;
}

bool RuntimePluginManager::IsBuiltinEngineModuleId(std::string_view moduleId)
{
    return FindBuiltinEngineModule(moduleId) != nullptr;
}

RuntimePluginManager::~RuntimePluginManager()
{
    UnloadAllPlugins(nullptr);
}

std::vector<std::filesystem::path> RuntimePluginManager::BuildDefaultSearchRoots(
    const std::filesystem::path& projectRoot)
{
    std::vector<std::filesystem::path> roots;
    std::unordered_set<std::wstring> seen;

    if (!projectRoot.empty())
    {
        const auto normProj = PlatformPath::Normalize(projectRoot);
        AppendUniqueExistingDir(roots, seen, normProj / "Plugins");
    }

    // 사용자 공용 서드파티 플러그인 디렉터리 (%APPDATA%/BamEngine/Plugins 또는 ~/.config/BamEngine/Plugins)
#ifdef _WIN32
    {
        char* appData = nullptr;
        std::size_t len = 0;
        if (_dupenv_s(&appData, &len, "APPDATA") == 0 && appData != nullptr)
        {
            if (appData[0] != '\0')
                AppendUniqueExistingDir(roots, seen, std::filesystem::u8path(appData) / "BamEngine" / "Plugins");
            std::free(appData);
        }
    }
#else
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0')
        AppendUniqueExistingDir(roots, seen, std::filesystem::u8path(home) / ".config" / "BamEngine" / "Plugins");
#endif

    const auto exeDir = GetExecutableDirectory();
    if (!exeDir.empty())
    {
        AppendUniqueExistingDir(roots, seen, exeDir / "Plugins");
        AppendUniqueExistingDir(roots, seen, exeDir / "BuiltinPlugins");
    }

    const auto engineRoot = PlatformPath::GetEngineRoot();
    if (!engineRoot.empty())
    {
        AppendUniqueExistingDir(roots, seen, engineRoot / "BuiltinPlugins");
        AppendUniqueExistingDir(roots, seen, engineRoot / "Plugins");
        AppendUniqueExistingDir(roots, seen, engineRoot / "Projects" / "Plugins");
    }

    return roots;
}

void RuntimePluginManager::DiscoverPlugins(
    const std::vector<std::filesystem::path>& searchRoots,
    std::vector<RuntimePluginManifest>& outManifests,
    std::vector<std::string>* outWarnings)
{
    outManifests.clear();
    std::unordered_set<std::string> seenIds;

    for (const auto& root : searchRoots)
    {
        if (root.empty())
            continue;

        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec))
            continue;

        std::vector<std::filesystem::path> pluginDirs;
        for (const auto& entry : std::filesystem::directory_iterator(root, ec))
        {
            if (entry.is_directory(ec))
                pluginDirs.push_back(entry.path());
        }
        std::sort(pluginDirs.begin(), pluginDirs.end());

        for (const auto& dir : pluginDirs)
        {
            std::filesystem::path manifestFile;
            const auto direct = dir / "plugin.json";
            if (std::filesystem::is_regular_file(direct, ec))
            {
                manifestFile = direct;
            }
            else
            {
                std::vector<std::filesystem::path> candidates;
                for (const auto& fileEntry : std::filesystem::directory_iterator(dir, ec))
                {
                    if (fileEntry.is_regular_file(ec) && IsPluginManifestFile(fileEntry.path()))
                        candidates.push_back(fileEntry.path());
                }
                if (!candidates.empty())
                {
                    std::sort(candidates.begin(), candidates.end());
                    manifestFile = candidates.front();
                }
            }

            if (manifestFile.empty())
                continue;

            RuntimePluginManifest manifest;
            std::string parseError;
            if (!RuntimePluginManifest::LoadFromFile(manifestFile, manifest, &parseError))
            {
                const std::string warning = "Failed to parse plugin manifest '" +
                    Unicode::WideToUtf8(manifestFile.wstring()) + "': " + parseError;
                BAM_LOG(Warn, "Plugin", "Discovery", "[RuntimePluginManager] {}", warning);
                if (outWarnings)
                    outWarnings->push_back(warning);
                continue;
            }

            if (!seenIds.insert(manifest.Id).second)
                continue;

            outManifests.push_back(std::move(manifest));
        }
    }
}

void RuntimePluginManager::CleanupPluginRegistries(std::string_view pluginId,
    const std::vector<LoadedRuntimePluginModule>& modules,
    entt::registry* activeWorld)
{
    const std::size_t removedComponents = ReflectionRegistry::IsCreated()
        ? ReflectionRegistry::Get().UnregisterComponentsByOwner(pluginId, activeWorld)
        : 0;
    const std::size_t removedSystems =
        RuntimeSystemRegistry::UnregisterByOwner(pluginId);
    const std::size_t removedCatalogs =
        LocalizationCatalogRegistry::UnregisterByModule(pluginId);

    for (const auto& mod : modules)
    {
        if (mod.Instance != nullptr)
            ConsoleRegistry::Get().UnregisterByOwner(mod.Instance);
    }

    if (removedComponents > 0 || removedSystems > 0 || removedCatalogs > 0)
    {
        BAM_LOG(Info, "Plugin", "Unload",
            "[RuntimePluginManager] Cleaned up registries for '{}': components={}, systems={}, localizationCatalogs={}.",
            pluginId, removedComponents, removedSystems, removedCatalogs);
    }
}

void RuntimePluginManager::UnloadModuleListReverse(std::string_view pluginId,
    std::vector<LoadedRuntimePluginModule>& modules,
    entt::registry* activeWorld)
{
    // 1. 각 모듈의 OnUnload()를 로드 역순으로 호출
    for (auto it = modules.rbegin(); it != modules.rend(); ++it)
    {
        if (it->Instance != nullptr)
            it->Instance->OnUnload();
    }

    // 2. DLL 언로드 전 레지스트리(Reflection/RuntimeSystem/Localization/Console) 안전 정리
    CleanupPluginRegistries(pluginId, modules, activeWorld);

    // 3. 인스턴스 파괴 및 OS 라이브러리 핸들 해제
    for (auto it = modules.rbegin(); it != modules.rend(); ++it)
    {
        if (it->Instance != nullptr && it->DestroyFunc != nullptr)
            it->DestroyFunc(it->Instance);
        it->Instance = nullptr;
        it->DestroyFunc = nullptr;

#if defined(_WIN32)
        if (it->LibraryHandle != nullptr)
            ::FreeLibrary(static_cast<HMODULE>(it->LibraryHandle));
#endif
        it->LibraryHandle = nullptr;
    }

    modules.clear();
}

bool RuntimePluginManager::LoadPlugin(
    const RuntimePluginManifest& manifest,
    const std::filesystem::path& projectRoot,
    std::string* outError)
{
    if (manifest.Id.empty())
    {
        SetPluginManagerError(outError, "Plugin manifest id is empty.");
        return false;
    }

    if (IsPluginLoaded(manifest.Id))
    {
        SetPluginManagerError(outError, "Plugin is already loaded: " + manifest.Id);
        return false;
    }

    const auto runtimeModules = manifest.FindRuntimeModules();
    if (runtimeModules.empty())
    {
        // Editor 전용 플러그인은 런타임 로드 대상이 아니므로 오류 없이 통과하지 않고 명확히 안내한다.
        SetPluginManagerError(outError, "Plugin has no Runtime or Both modules: " + manifest.Id);
        return false;
    }

    RuntimePluginContext context;
    context.PluginId = manifest.Id;
    context.PluginRoot = manifest.RootDirectory;
    context.ContentRoot = manifest.ResolveContentRootPath();
    context.ProjectRoot = projectRoot.empty() ? std::filesystem::path{} : PlatformPath::Normalize(projectRoot);
    context.IsEditorHost = (BAM_EDITOR != 0);

    std::vector<LoadedRuntimePluginModule> loadedModules;
    loadedModules.reserve(runtimeModules.size());

#if !defined(_WIN32)
    SetPluginManagerError(outError, "Dynamic runtime plugin loading is currently implemented for Windows.");
    return false;
#else
    for (const auto* modDesc : runtimeModules)
    {
        if (modDesc->ApiVersion != RuntimePluginApiVersion)
        {
            const std::string err = "Manifest API version mismatch for plugin '" + manifest.Id +
                "' module '" + modDesc->Id + "' (expected " + std::to_string(RuntimePluginApiVersion) +
                ", got " + std::to_string(modDesc->ApiVersion) + ").";
            UnloadModuleListReverse(manifest.Id, loadedModules, nullptr);
            SetPluginManagerError(outError, err);
            return false;
        }

        if (!modDesc->SdkCompatibility.empty() &&
            modDesc->SdkCompatibility != RuntimePluginSdkCompatibility)
        {
            const std::string err = "Manifest SDK compatibility mismatch for plugin '" + manifest.Id +
                "' module '" + modDesc->Id + "' (expected '" + std::string(RuntimePluginSdkCompatibility) +
                "', got '" + modDesc->SdkCompatibility + "').";
            UnloadModuleListReverse(manifest.Id, loadedModules, nullptr);
            SetPluginManagerError(outError, err);
            return false;
        }

        const std::filesystem::path binaryPath = manifest.ResolveModuleBinaryPath(*modDesc);
        std::error_code ec;
        if (binaryPath.empty() || !std::filesystem::is_regular_file(binaryPath, ec))
        {
            const std::string err = "Runtime plugin binary not found for '" + manifest.Id +
                "' module '" + modDesc->Id + "': " + modDesc->Binary;
            UnloadModuleListReverse(manifest.Id, loadedModules, nullptr);
            SetPluginManagerError(outError, err);
            return false;
        }

        HMODULE handle = ::LoadLibraryW(binaryPath.c_str());
        if (handle == nullptr)
        {
            const DWORD winErr = ::GetLastError();
            const std::string err = "LoadLibraryW failed for '" +
                Unicode::WideToUtf8(binaryPath.wstring()) + "' (Win32 error " + std::to_string(winErr) + ").";
            UnloadModuleListReverse(manifest.Id, loadedModules, nullptr);
            SetPluginManagerError(outError, err);
            return false;
        }

        const auto getApiVersion = reinterpret_cast<GetRuntimePluginApiVersionFunc>(
            ::GetProcAddress(handle, "BamGetRuntimePluginApiVersion"));
        const auto getSdkCompat = reinterpret_cast<GetRuntimePluginSdkCompatibilityFunc>(
            ::GetProcAddress(handle, "BamGetRuntimePluginSdkCompatibility"));
        const auto createFunc = reinterpret_cast<CreateRuntimePluginFunc>(
            ::GetProcAddress(handle, "BamCreateRuntimePlugin"));
        const auto destroyFunc = reinterpret_cast<DestroyRuntimePluginFunc>(
            ::GetProcAddress(handle, "BamDestroyRuntimePlugin"));

        if (!getApiVersion || !getSdkCompat || !createFunc || !destroyFunc)
        {
            ::FreeLibrary(handle);
            UnloadModuleListReverse(manifest.Id, loadedModules, nullptr);
            SetPluginManagerError(outError, "Runtime plugin DLL missing required IMPLEMENT_RUNTIME_PLUGIN exports: " + modDesc->Id);
            return false;
        }

        const uint32 dllApiVersion = getApiVersion();
        if (dllApiVersion != RuntimePluginApiVersion)
        {
            ::FreeLibrary(handle);
            UnloadModuleListReverse(manifest.Id, loadedModules, nullptr);
            SetPluginManagerError(outError, "DLL API version mismatch for '" + modDesc->Id + "'.");
            return false;
        }

        const char* dllSdkCompat = getSdkCompat();
        if (!dllSdkCompat || std::string_view(dllSdkCompat) != RuntimePluginSdkCompatibility)
        {
            const std::string got = dllSdkCompat ? std::string(dllSdkCompat) : std::string("<null>");
            ::FreeLibrary(handle);
            UnloadModuleListReverse(manifest.Id, loadedModules, nullptr);
            SetPluginManagerError(outError, "DLL SDK compatibility mismatch for '" + modDesc->Id +
                "' (expected '" + std::string(RuntimePluginSdkCompatibility) + "', got '" + got + "').");
            return false;
        }

        IRuntimePlugin* instance = nullptr;
        bool loadOk = false;
        {
            std::optional<ReflectionRegistry::ScopedRegistrationOwner> ownerScope;
            if (ReflectionRegistry::IsCreated())
                ownerScope.emplace(ReflectionRegistry::Get(), manifest.Id);
            instance = createFunc();
            if (instance != nullptr)
                loadOk = instance->OnLoad(context);
        }

        if (instance == nullptr || !loadOk)
        {
            if (instance != nullptr)
            {
                ConsoleRegistry::Get().UnregisterByOwner(instance);
                destroyFunc(instance);
            }
            CleanupPluginRegistries(manifest.Id, loadedModules, nullptr);
            ::FreeLibrary(handle);
            UnloadModuleListReverse(manifest.Id, loadedModules, nullptr);
            SetPluginManagerError(outError, "Runtime plugin OnLoad() failed for '" + manifest.Id + "' module '" + modDesc->Id + "'.");
            return false;
        }

        LoadedRuntimePluginModule loadedMod;
        loadedMod.ModuleId = modDesc->Id;
        loadedMod.BinaryPath = binaryPath;
        loadedMod.LibraryHandle = handle;
        loadedMod.Instance = instance;
        loadedMod.DestroyFunc = destroyFunc;
        loadedModules.push_back(std::move(loadedMod));
    }

    LoadedRuntimePlugin entry;
    entry.Manifest = manifest;
    entry.Context = std::move(context);
    entry.Modules = std::move(loadedModules);
    m_LoadedPlugins.push_back(std::move(entry));

    BAM_LOG(Info, "Plugin", "Load",
        "[RuntimePluginManager] Loaded runtime plugin '{}' ({} module(s)).",
        manifest.Id, m_LoadedPlugins.back().Modules.size());
    return true;
#endif
}

RuntimePluginLoadSummary RuntimePluginManager::LoadEnabledPlugins(
    const std::filesystem::path& projectRoot,
    const std::vector<std::string>& enabledPlugins,
    const std::vector<std::filesystem::path>& extraSearchRoots)
{
    RuntimePluginLoadSummary summary;
    if (enabledPlugins.empty())
        return summary;

    std::vector<std::filesystem::path> searchRoots = extraSearchRoots;
    const auto defaults = BuildDefaultSearchRoots(projectRoot);
    searchRoots.insert(searchRoots.end(), defaults.begin(), defaults.end());

    std::vector<RuntimePluginManifest> discovered;
    DiscoverPlugins(searchRoots, discovered, nullptr);

    std::unordered_map<std::string, const RuntimePluginManifest*> byId;
    byId.reserve(discovered.size());
    for (const auto& manifest : discovered)
        byId.emplace(manifest.Id, &manifest);

    std::unordered_set<std::string> requestedSeen;
    for (const auto& pluginId : enabledPlugins)
    {
        if (pluginId.empty() || !requestedSeen.insert(pluginId).second)
            continue;

        if (IsPluginLoaded(pluginId))
        {
            summary.LoadedPluginIds.push_back(pluginId);
            continue;
        }

        const auto it = byId.find(pluginId);
        if (it == byId.end())
        {
            if (const auto* builtinMod = FindBuiltinEngineModule(pluginId))
            {
                if (builtinMod->CompiledIn)
                    continue;
                BAM_LOG(Warn, "Plugin", "Load",
                    "[RuntimePluginManager] Built-in engine module '{}' is enabled in project but not compiled into this build.", pluginId);
                summary.MissingPluginIds.push_back(pluginId);
                continue;
            }
            BAM_LOG(Warn, "Plugin", "Load",
                "[RuntimePluginManager] Enabled plugin '{}' not found in search roots.", pluginId);
            summary.MissingPluginIds.push_back(pluginId);
            continue;
        }

        const RuntimePluginManifest& manifest = *it->second;
        if (!manifest.HasRuntimeModules())
        {
            // Editor 전용 플러그인은 클라이언트/런타임에서는 조용히 건너뛴다.
            continue;
        }

        std::string loadErr;
        if (LoadPlugin(manifest, projectRoot, &loadErr))
        {
            summary.LoadedPluginIds.push_back(pluginId);
        }
        else
        {
            BAM_LOG(Error, "Plugin", "Load",
                "[RuntimePluginManager] Failed to load enabled plugin '{}': {}", pluginId, loadErr);
            summary.FailedPluginErrors.push_back(pluginId + ": " + loadErr);
        }
    }

    return summary;
}

bool RuntimePluginManager::UnloadPlugin(std::string_view pluginId, entt::registry* activeWorld)
{
    const auto it = std::find_if(m_LoadedPlugins.begin(), m_LoadedPlugins.end(),
        [pluginId](const LoadedRuntimePlugin& plugin) { return plugin.Manifest.Id == pluginId; });
    if (it == m_LoadedPlugins.end())
        return false;

    const std::string idCopy = it->Manifest.Id;
    UnloadModuleListReverse(idCopy, it->Modules, activeWorld);
    m_LoadedPlugins.erase(it);

    BAM_LOG(Info, "Plugin", "Unload", "[RuntimePluginManager] Unloaded runtime plugin '{}'.", idCopy);
    return true;
}

void RuntimePluginManager::UnloadAllPlugins(entt::registry* activeWorld)
{
    while (!m_LoadedPlugins.empty())
    {
        auto& back = m_LoadedPlugins.back();
        const std::string idCopy = back.Manifest.Id;
        UnloadModuleListReverse(idCopy, back.Modules, activeWorld);
        m_LoadedPlugins.pop_back();
    }
}

bool RuntimePluginManager::IsPluginLoaded(std::string_view pluginId) const
{
    return FindLoadedPlugin(pluginId) != nullptr;
}

const LoadedRuntimePlugin* RuntimePluginManager::FindLoadedPlugin(std::string_view pluginId) const
{
    const auto it = std::find_if(m_LoadedPlugins.begin(), m_LoadedPlugins.end(),
        [pluginId](const LoadedRuntimePlugin& plugin) { return plugin.Manifest.Id == pluginId; });
    return it != m_LoadedPlugins.end() ? &(*it) : nullptr;
}

std::vector<std::string> RuntimePluginManager::GetLoadedPluginIds() const
{
    std::vector<std::string> ids;
    ids.reserve(m_LoadedPlugins.size());
    for (const auto& plugin : m_LoadedPlugins)
        ids.push_back(plugin.Manifest.Id);
    return ids;
}

END
