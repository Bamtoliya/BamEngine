#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

BEGIN(Engine)

enum class EPluginEnvironment : uint8
{
    Unknown = 0,
    Runtime,
    Editor,
    Both
};

[[nodiscard]] ENGINE_API EPluginEnvironment ParsePluginEnvironment(std::string_view text);
[[nodiscard]] ENGINE_API const char* PluginEnvironmentToString(EPluginEnvironment env) noexcept;
[[nodiscard]] inline bool SupportsRuntimeEnvironment(EPluginEnvironment env) noexcept
{
    return env == EPluginEnvironment::Runtime || env == EPluginEnvironment::Both;
}
[[nodiscard]] inline bool SupportsEditorEnvironment(EPluginEnvironment env) noexcept
{
    return env == EPluginEnvironment::Editor || env == EPluginEnvironment::Both;
}

struct RuntimePluginModuleDesc
{
    std::string Id;
    EPluginEnvironment Environment = EPluginEnvironment::Unknown;
    std::string EnvironmentRaw;
    uint32 ApiVersion = 1;
    std::string SdkCompatibility;
    std::string Binary;
};

struct RuntimePluginProvidesDesc
{
    std::vector<std::string> Components;
    std::vector<std::string> Systems;
    std::vector<std::string> Panels;
    std::vector<std::string> McpCommands;

    [[nodiscard]] bool Empty() const noexcept
    {
        return Components.empty() && Systems.empty() && Panels.empty() && McpCommands.empty();
    }
};

struct ENGINE_API RuntimePluginManifest
{
    static constexpr uint32 CurrentManifestVersion = 1;

    uint32 ManifestVersion = CurrentManifestVersion;
    std::string Id;
    std::string Name;
    std::string Version;
    std::string ContentRoot;
    std::vector<RuntimePluginModuleDesc> Modules;
    RuntimePluginProvidesDesc Provides;

    // 로드 시 채워지는 경로 메타데이터
    std::filesystem::path ManifestPath;
    std::filesystem::path RootDirectory;

    [[nodiscard]] bool HasRuntimeModules() const noexcept;
    [[nodiscard]] bool HasEditorModules() const noexcept;
    [[nodiscard]] std::vector<const RuntimePluginModuleDesc*> FindRuntimeModules() const;
    [[nodiscard]] std::filesystem::path ResolveModuleBinaryPath(const RuntimePluginModuleDesc& module) const;
    [[nodiscard]] std::filesystem::path ResolveContentRootPath() const;

    static bool LoadFromFile(const std::filesystem::path& manifestPath,
        RuntimePluginManifest& outManifest, std::string* outError = nullptr);

    static bool ParseJson(std::string_view jsonText, const std::filesystem::path& rootDirectory,
        RuntimePluginManifest& outManifest, std::string* outError = nullptr);

    static bool IsSafeRelativePluginPath(std::string_view relativePath);
};

END
