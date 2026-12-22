#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "RuntimePluginInterface.h"
#include "RuntimePluginManifest.h"

#include <entt/entity/fwd.hpp>

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

BEGIN(Engine)

struct LoadedRuntimePluginModule
{
    std::string ModuleId;
    std::filesystem::path BinaryPath;
    void* LibraryHandle = nullptr;
    IRuntimePlugin* Instance = nullptr;
    DestroyRuntimePluginFunc DestroyFunc = nullptr;
};

struct LoadedRuntimePlugin
{
    RuntimePluginManifest Manifest;
    RuntimePluginContext Context;
    std::vector<LoadedRuntimePluginModule> Modules;
};

struct RuntimePluginLoadSummary
{
    std::vector<std::string> LoadedPluginIds;
    std::vector<std::string> MissingPluginIds;
    std::vector<std::string> FailedPluginErrors;
};

// 엔진에 컴파일 내장되는 P2/P4 선택형 모듈 메타데이터.
struct BuiltinEngineModuleInfo
{
    std::string_view Id;
    std::string_view DisplayName;
    std::string_view Description;
    bool CompiledIn = false;
};

// Engine 런타임 플러그인 탐색·ABI 검증·동적 DLL 로드/언로드 관리자.
class ENGINE_API RuntimePluginManager final
{
public:
    static RuntimePluginManager& Get();

    RuntimePluginManager(const RuntimePluginManager&) = delete;
    RuntimePluginManager& operator=(const RuntimePluginManager&) = delete;

    // 엔진 내장 선택형 모듈(P4 장르 모듈 7종 + Simulation) 카탈로그 조회.
    [[nodiscard]] static std::span<const BuiltinEngineModuleInfo> GetBuiltinEngineModules();
    [[nodiscard]] static const BuiltinEngineModuleInfo* FindBuiltinEngineModule(std::string_view moduleId);
    [[nodiscard]] static bool IsBuiltinEngineModuleId(std::string_view moduleId);

    // 기본 플러그인 탐색 루트(프로젝트 Plugins, 실행 파일 옆 Plugins/BuiltinPlugins, 엔진 BuiltinPlugins/Plugins) 구성.
    [[nodiscard]] static std::vector<std::filesystem::path> BuildDefaultSearchRoots(
        const std::filesystem::path& projectRoot = {});

    // 지정된 루트 디렉터리들에서 plugin.json / *.bamplugin.json 매니페스트를 탐색한다.
    // 앞선 루트의 동일 plugin id가 뒤 루트보다 우선한다.
    static void DiscoverPlugins(
        const std::vector<std::filesystem::path>& searchRoots,
        std::vector<RuntimePluginManifest>& outManifests,
        std::vector<std::string>* outWarnings = nullptr);

    // 단일 매니페스트의 Runtime/Both 모듈을 ABI 검증 후 동적 로드한다.
    bool LoadPlugin(
        const RuntimePluginManifest& manifest,
        const std::filesystem::path& projectRoot = {},
        std::string* outError = nullptr);

    // 프로젝트의 EnabledPlugins 목록에 해당하는 런타임 플러그인들을 탐색·로드한다.
    RuntimePluginLoadSummary LoadEnabledPlugins(
        const std::filesystem::path& projectRoot,
        const std::vector<std::string>& enabledPlugins,
        const std::vector<std::filesystem::path>& extraSearchRoots = {});

    // 특정 플러그인을 역순 언로드하고 Reflection/RuntimeSystem/Localization/Console 레지스트리를 안전 정리한다.
    bool UnloadPlugin(std::string_view pluginId, entt::registry* activeWorld = nullptr);

    // 로드된 모든 런타임 플러그인을 로드 역순으로 안전 언로드한다.
    void UnloadAllPlugins(entt::registry* activeWorld = nullptr);

    [[nodiscard]] bool IsPluginLoaded(std::string_view pluginId) const;
    [[nodiscard]] const LoadedRuntimePlugin* FindLoadedPlugin(std::string_view pluginId) const;
    [[nodiscard]] std::vector<std::string> GetLoadedPluginIds() const;
    [[nodiscard]] std::size_t GetLoadedPluginCount() const noexcept { return m_LoadedPlugins.size(); }

private:
    RuntimePluginManager() = default;
    ~RuntimePluginManager();

    void CleanupPluginRegistries(std::string_view pluginId,
        const std::vector<LoadedRuntimePluginModule>& modules,
        entt::registry* activeWorld);

    void UnloadModuleListReverse(std::string_view pluginId,
        std::vector<LoadedRuntimePluginModule>& modules,
        entt::registry* activeWorld);

    std::vector<LoadedRuntimePlugin> m_LoadedPlugins;
};

END
