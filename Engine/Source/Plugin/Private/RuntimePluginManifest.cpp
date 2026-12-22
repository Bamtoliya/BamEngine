#include "RuntimePluginManifest.h"
#include "PlatformPath.h"
#include "Unicode.h"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace
{
    void SetManifestError(std::string* outError, std::string_view message)
    {
        if (outError)
            *outError = std::string(message);
    }

    std::string ToLowerAscii(std::string_view text)
    {
        std::string result;
        result.reserve(text.size());
        for (unsigned char ch : text)
            result.push_back(static_cast<char>(std::tolower(ch)));
        return result;
    }

    bool IsValidPluginId(std::string_view id)
    {
        if (id.empty() || id.size() > 128)
            return false;
        if (id.find("..") != std::string_view::npos)
            return false;
        for (unsigned char ch : id)
        {
            const bool allowed = std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-';
            if (!allowed)
                return false;
        }
        return true;
    }

    bool IsPathWithinRoot(const std::filesystem::path& candidate, const std::filesystem::path& root)
    {
        if (root.empty() || candidate.empty())
            return false;

        std::error_code ec;
        const auto normRoot = Engine::PlatformPath::Normalize(std::filesystem::weakly_canonical(root, ec));
        ec.clear();
        const auto normCandidate = Engine::PlatformPath::Normalize(std::filesystem::weakly_canonical(candidate, ec));

        auto rootIt = normRoot.begin();
        auto candIt = normCandidate.begin();
        for (; rootIt != normRoot.end(); ++rootIt, ++candIt)
        {
            if (candIt == normCandidate.end())
                return false;

#if defined(_WIN32)
            std::wstring lhs = rootIt->wstring();
            std::wstring rhs = candIt->wstring();
            std::transform(lhs.begin(), lhs.end(), lhs.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
            std::transform(rhs.begin(), rhs.end(), rhs.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
            if (lhs != rhs)
                return false;
#else
            if (*rootIt != *candIt)
                return false;
#endif
        }
        return true;
    }

    struct ModuleManifestDto
    {
        std::string id;
        std::string environment;
        Engine::uint32 apiVersion = 1;
        std::string sdkCompatibility;
        std::string binary;
    };

    struct ProvidesManifestDto
    {
        std::vector<std::string> components;
        std::vector<std::string> systems;
        std::vector<std::string> panels;
        std::vector<std::string> mcpCommands;
    };

    struct PluginManifestDto
    {
        Engine::uint32 manifestVersion = 0;
        std::string id;
        std::string name;
        std::string version;
        std::string contentRoot;
        std::vector<ModuleManifestDto> modules;
        ProvidesManifestDto provides;
    };

    std::vector<std::string> SanitizeProvidesList(std::vector<std::string> values)
    {
        std::vector<std::string> result;
        std::unordered_set<std::string> seen;
        result.reserve(values.size());
        for (auto& value : values)
        {
            if (value.empty())
                continue;
            if (seen.insert(value).second)
                result.push_back(std::move(value));
        }
        return result;
    }
}

template <>
struct glz::meta<ModuleManifestDto>
{
    using T = ModuleManifestDto;
    static constexpr auto value = glz::object(
        "id", &T::id,
        "environment", &T::environment,
        "apiVersion", &T::apiVersion,
        "sdkCompatibility", &T::sdkCompatibility,
        "binary", &T::binary
    );
};

template <>
struct glz::meta<ProvidesManifestDto>
{
    using T = ProvidesManifestDto;
    static constexpr auto value = glz::object(
        "components", &T::components,
        "systems", &T::systems,
        "panels", &T::panels,
        "mcpCommands", &T::mcpCommands
    );
};

template <>
struct glz::meta<PluginManifestDto>
{
    using T = PluginManifestDto;
    static constexpr auto value = glz::object(
        "manifestVersion", &T::manifestVersion,
        "id", &T::id,
        "name", &T::name,
        "version", &T::version,
        "contentRoot", &T::contentRoot,
        "modules", &T::modules,
        "provides", &T::provides
    );
};

BEGIN(Engine)

EPluginEnvironment ParsePluginEnvironment(std::string_view text)
{
    const std::string lower = ToLowerAscii(text);
    if (lower == "runtime")
        return EPluginEnvironment::Runtime;
    if (lower == "editor")
        return EPluginEnvironment::Editor;
    if (lower == "both")
        return EPluginEnvironment::Both;
    return EPluginEnvironment::Unknown;
}

const char* PluginEnvironmentToString(EPluginEnvironment env) noexcept
{
    switch (env)
    {
    case EPluginEnvironment::Runtime: return "Runtime";
    case EPluginEnvironment::Editor:  return "Editor";
    case EPluginEnvironment::Both:    return "Both";
    default:                          return "Unknown";
    }
}

bool RuntimePluginManifest::IsSafeRelativePluginPath(std::string_view relativePath)
{
    if (relativePath.empty())
        return false;

    const std::filesystem::path rawPath(Engine::Unicode::Utf8ToWide(relativePath));
    if (rawPath.is_absolute() || rawPath.has_root_name() || rawPath.has_root_directory())
        return false;

    for (const auto& part : rawPath)
    {
        if (part == L".." || part == L"")
            return false;
    }
    return true;
}

bool RuntimePluginManifest::HasRuntimeModules() const noexcept
{
    return std::any_of(Modules.begin(), Modules.end(),
        [](const RuntimePluginModuleDesc& mod) { return SupportsRuntimeEnvironment(mod.Environment); });
}

bool RuntimePluginManifest::HasEditorModules() const noexcept
{
    return std::any_of(Modules.begin(), Modules.end(),
        [](const RuntimePluginModuleDesc& mod) { return SupportsEditorEnvironment(mod.Environment); });
}

std::vector<const RuntimePluginModuleDesc*> RuntimePluginManifest::FindRuntimeModules() const
{
    std::vector<const RuntimePluginModuleDesc*> result;
    for (const auto& mod : Modules)
    {
        if (SupportsRuntimeEnvironment(mod.Environment))
            result.push_back(&mod);
    }
    return result;
}

std::filesystem::path RuntimePluginManifest::ResolveModuleBinaryPath(const RuntimePluginModuleDesc& module) const
{
    if (RootDirectory.empty() || !IsSafeRelativePluginPath(module.Binary))
        return {};

    const auto candidate = PlatformPath::Normalize(RootDirectory / std::filesystem::path(Unicode::Utf8ToWide(module.Binary)));
    if (!IsPathWithinRoot(candidate, RootDirectory))
        return {};

    return candidate;
}

std::filesystem::path RuntimePluginManifest::ResolveContentRootPath() const
{
    if (RootDirectory.empty() || ContentRoot.empty() || !IsSafeRelativePluginPath(ContentRoot))
        return {};

    const auto candidate = PlatformPath::Normalize(RootDirectory / std::filesystem::path(Unicode::Utf8ToWide(ContentRoot)));
    if (!IsPathWithinRoot(candidate, RootDirectory))
        return {};

    return candidate;
}

bool RuntimePluginManifest::ParseJson(std::string_view jsonText, const std::filesystem::path& rootDirectory,
    RuntimePluginManifest& outManifest, std::string* outError)
{
    if (jsonText.empty())
    {
        SetManifestError(outError, "Plugin manifest JSON is empty.");
        return false;
    }

    // UTF-8 BOM 제거
    if (jsonText.size() >= 3 &&
        static_cast<unsigned char>(jsonText[0]) == 0xEF &&
        static_cast<unsigned char>(jsonText[1]) == 0xBB &&
        static_cast<unsigned char>(jsonText[2]) == 0xBF)
    {
        jsonText.remove_prefix(3);
    }

    PluginManifestDto dto;
    const std::string owned(jsonText);
    const auto ec = glz::read<glz::opts{ .error_on_unknown_keys = false }>(dto, owned);
    if (ec)
    {
        SetManifestError(outError, glz::format_error(ec, owned));
        return false;
    }

    if (dto.manifestVersion != CurrentManifestVersion)
    {
        SetManifestError(outError, "Unsupported plugin manifestVersion (expected 1).");
        return false;
    }

    if (!IsValidPluginId(dto.id))
    {
        SetManifestError(outError, "Invalid or missing plugin id in manifest.");
        return false;
    }

    if (!dto.contentRoot.empty() && !IsSafeRelativePluginPath(dto.contentRoot))
    {
        SetManifestError(outError, "Unsafe contentRoot path in plugin manifest.");
        return false;
    }

    RuntimePluginManifest parsed;
    parsed.ManifestVersion = dto.manifestVersion;
    parsed.Id = std::move(dto.id);
    parsed.Name = dto.name.empty() ? parsed.Id : std::move(dto.name);
    parsed.Version = std::move(dto.version);
    parsed.ContentRoot = std::move(dto.contentRoot);
    parsed.Provides.Components = SanitizeProvidesList(std::move(dto.provides.components));
    parsed.Provides.Systems = SanitizeProvidesList(std::move(dto.provides.systems));
    parsed.Provides.Panels = SanitizeProvidesList(std::move(dto.provides.panels));
    parsed.Provides.McpCommands = SanitizeProvidesList(std::move(dto.provides.mcpCommands));
    parsed.RootDirectory = rootDirectory.empty() ? std::filesystem::path{} : PlatformPath::Normalize(rootDirectory);

    if (!parsed.RootDirectory.empty() && !parsed.ContentRoot.empty())
    {
        if (parsed.ResolveContentRootPath().empty())
        {
            SetManifestError(outError, "Plugin contentRoot escapes plugin root directory.");
            return false;
        }
    }

    std::unordered_set<std::string> seenModuleIds;
    parsed.Modules.reserve(dto.modules.size());
    for (auto& modDto : dto.modules)
    {
        if (!IsValidPluginId(modDto.id))
        {
            SetManifestError(outError, "Invalid or missing module id in plugin manifest.");
            return false;
        }
        if (!seenModuleIds.insert(modDto.id).second)
        {
            SetManifestError(outError, "Duplicate module id in plugin manifest: " + modDto.id);
            return false;
        }

        const EPluginEnvironment env = ParsePluginEnvironment(modDto.environment);
        if (env == EPluginEnvironment::Unknown)
        {
            SetManifestError(outError, "Unsupported module environment in plugin manifest: " + modDto.environment);
            return false;
        }

        if (modDto.binary.empty() || !IsSafeRelativePluginPath(modDto.binary))
        {
            SetManifestError(outError, "Unsafe or missing module binary path in plugin manifest: " + modDto.id);
            return false;
        }

        RuntimePluginModuleDesc mod;
        mod.Id = std::move(modDto.id);
        mod.Environment = env;
        mod.EnvironmentRaw = std::move(modDto.environment);
        mod.ApiVersion = modDto.apiVersion == 0 ? 1 : modDto.apiVersion;
        mod.SdkCompatibility = std::move(modDto.sdkCompatibility);
        mod.Binary = std::move(modDto.binary);

        if (!parsed.RootDirectory.empty() && parsed.ResolveModuleBinaryPath(mod).empty())
        {
            SetManifestError(outError, "Plugin module binary escapes plugin root directory: " + mod.Id);
            return false;
        }

        parsed.Modules.push_back(std::move(mod));
    }

    outManifest = std::move(parsed);
    return true;
}

bool RuntimePluginManifest::LoadFromFile(const std::filesystem::path& manifestPath,
    RuntimePluginManifest& outManifest, std::string* outError)
{
    std::error_code ec;
    if (manifestPath.empty() || !std::filesystem::is_regular_file(manifestPath, ec))
    {
        SetManifestError(outError, "Plugin manifest file does not exist.");
        return false;
    }

    std::ifstream ifs(manifestPath, std::ios::binary);
    if (!ifs.is_open())
    {
        SetManifestError(outError, "Failed to open plugin manifest file.");
        return false;
    }

    std::ostringstream buffer;
    buffer << ifs.rdbuf();
    const std::string content = buffer.str();

    const std::filesystem::path normManifestPath = PlatformPath::Normalize(manifestPath);
    const std::filesystem::path rootDir = normManifestPath.parent_path();

    RuntimePluginManifest loaded;
    if (!ParseJson(content, rootDir, loaded, outError))
        return false;

    loaded.ManifestPath = normManifestPath;
    outManifest = std::move(loaded);
    return true;
}

END
