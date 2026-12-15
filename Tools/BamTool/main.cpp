#include "JsonHelpers.h"
#include "SceneCommands.h"

#include "AudioManager.h"
#include "PlatformPath.h"
#include "ReflectionRegistry.h"
#include "ResourceManager.h"
#include "SceneManager.h"
#include "Unicode.h"

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

namespace
{
    struct EngineScope
    {
        ~EngineScope()
        {
            if (Engine::SceneManager::IsCreated()) Engine::SceneManager::Destroy();
            if (Engine::ResourceManager::IsCreated()) Engine::ResourceManager::Destroy();
            if (Engine::AudioManager::IsCreated()) Engine::AudioManager::Destroy();
            if (Engine::ReflectionRegistry::IsCreated()) Engine::ReflectionRegistry::Destroy();
        }
    };

    std::filesystem::path FindUpwardsWithMarker(const std::filesystem::path& start,
        const std::filesystem::path& markerA, const std::filesystem::path& markerB)
    {
        std::error_code ec;
        std::filesystem::path current = std::filesystem::is_directory(start, ec) ? start : start.parent_path();
        for (int depth = 0; depth < 10 && !current.empty(); ++depth)
        {
            ec.clear();
            if (!markerA.empty() && std::filesystem::exists(current / markerA, ec) && !ec)
                return current;
            ec.clear();
            if (!markerB.empty() && std::filesystem::exists(current / markerB, ec) && !ec)
                return current;
            if (!current.has_parent_path() || current.parent_path() == current)
                break;
            current = current.parent_path();
        }
        return {};
    }

    std::filesystem::path ResolveProjectRoot(const std::string& projectArg, const std::string& sceneArg)
    {
        if (!projectArg.empty())
        {
            return Engine::PlatformPath::Normalize(std::filesystem::path(Engine::Unicode::Utf8ToWide(projectArg)));
        }

        if (!sceneArg.empty())
        {
            const std::wstring wideScene = Engine::Unicode::Utf8ToWide(sceneArg);
            if (!Engine::PlatformPath::IsVirtualUri(wideScene))
            {
                std::filesystem::path scenePath(wideScene);
                if (!scenePath.is_absolute()) scenePath = std::filesystem::current_path() / scenePath;
                if (auto found = FindUpwardsWithMarker(scenePath, "Config/Project.json", "BamEngine.bamproject"); !found.empty())
                    return Engine::PlatformPath::Normalize(found);
            }
        }

        if (auto found = FindUpwardsWithMarker(std::filesystem::current_path(), "Config/Project.json", "BamEngine.bamproject"); !found.empty())
            return Engine::PlatformPath::Normalize(found);

        return Engine::PlatformPath::Normalize(std::filesystem::current_path());
    }

    std::filesystem::path ResolveEngineRoot(const std::string& engineArg, const std::filesystem::path& projectRoot)
    {
        if (!engineArg.empty())
        {
            return Engine::PlatformPath::Normalize(std::filesystem::path(Engine::Unicode::Utf8ToWide(engineArg)));
        }

        if (auto found = FindUpwardsWithMarker(projectRoot, "Engine/Resources", ""); !found.empty())
            return Engine::PlatformPath::Normalize(found);

        if (auto found = FindUpwardsWithMarker(Engine::PlatformPath::GetExecutableDirectory(), "Engine/Resources", ""); !found.empty())
            return Engine::PlatformPath::Normalize(found);

        return projectRoot;
    }

    bool ParseUint64Arg(std::string_view text, std::uint64_t& outValue)
    {
        if (text.empty()) return false;
        const char* begin = text.data();
        const char* end = begin + text.size();
        const auto result = std::from_chars(begin, end, outValue);
        return result.ec == std::errc{} && result.ptr == end;
    }

    int EmitCliError(std::string_view command, std::string code, std::string message, bool pretty)
    {
        bamtool::JsonObject diag;
        diag["severity"] = bamtool::MakeString("error");
        diag["code"] = bamtool::MakeString(std::move(code));
        diag["message"] = bamtool::MakeString(std::move(message));

        bamtool::JsonArray diagnostics;
        diagnostics.push_back(bamtool::MakeObject(std::move(diag)));

        bamtool::JsonObject root;
        root["ok"] = bamtool::MakeBool(false);
        root["command"] = bamtool::MakeString(std::string(command));
        root["diagnostics"] = bamtool::MakeArray(std::move(diagnostics));
        std::cout << bamtool::DumpJson(bamtool::MakeObject(std::move(root)), pretty) << '\n';
        return 1;
    }

    void PrintUsage()
    {
        std::cout
            << "Usage:\n"
            << "  BamTool validate-scene --scene <path|uri> [--project <dir>] [--engine-root <dir>] [--strict] [--compact]\n"
            << "  BamTool inspect-scene  --scene <path|uri> [--project <dir>] [--engine-root <dir>] [--entity <id>] [--components] [--compact]\n"
            << "  BamTool patch-scene    --scene <path|uri> --ops <ops.json|-> [--project <dir>] [--engine-root <dir>] [--dry-run] [--compact]\n";
    }
}

int main(int argc, char* argv[])
{
    if (argc < 2)
    {
        PrintUsage();
        return 1;
    }

    const std::string_view command(argv[1]);
    if (command == "--help" || command == "-h" || command == "help")
    {
        PrintUsage();
        return 0;
    }

    std::string projectArg;
    std::string engineRootArg;
    std::string sceneArg;
    std::string opsArg;
    std::optional<std::uint64_t> entityId;
    bool strict = false;
    bool includeComponents = false;
    bool dryRun = false;
    bool prettyJson = true;

    for (int i = 2; i < argc; ++i)
    {
        const std::string_view arg(argv[i]);
        auto requireValue = [&](std::string& target) -> bool
        {
            if (i + 1 >= argc) return false;
            target = argv[++i];
            return true;
        };

        if (arg == "--project")
        {
            if (!requireValue(projectArg))
                return EmitCliError(command, "INVALID_ARGUMENTS", "--project requires a directory path.", prettyJson);
        }
        else if (arg == "--engine-root")
        {
            if (!requireValue(engineRootArg))
                return EmitCliError(command, "INVALID_ARGUMENTS", "--engine-root requires a directory path.", prettyJson);
        }
        else if (arg == "--scene")
        {
            if (!requireValue(sceneArg))
                return EmitCliError(command, "INVALID_ARGUMENTS", "--scene requires a file path or URI.", prettyJson);
        }
        else if (arg == "--ops")
        {
            if (!requireValue(opsArg))
                return EmitCliError(command, "INVALID_ARGUMENTS", "--ops requires a JSON file path or '-'.", prettyJson);
        }
        else if (arg == "--entity")
        {
            std::string rawId;
            std::uint64_t parsed = 0;
            if (!requireValue(rawId) || !ParseUint64Arg(rawId, parsed))
                return EmitCliError(command, "INVALID_ARGUMENTS", "--entity requires an unsigned 64-bit integer ID.", prettyJson);
            entityId = parsed;
        }
        else if (arg == "--strict")
        {
            strict = true;
        }
        else if (arg == "--components")
        {
            includeComponents = true;
        }
        else if (arg == "--dry-run")
        {
            dryRun = true;
        }
        else if (arg == "--json")
        {
            prettyJson = true;
        }
        else if (arg == "--compact")
        {
            prettyJson = false;
        }
        else if (arg == "--help" || arg == "-h")
        {
            PrintUsage();
            return 0;
        }
        else
        {
            return EmitCliError(command, "UNKNOWN_ARGUMENT", "Unknown CLI argument: " + std::string(arg), prettyJson);
        }
    }

    if (command != "validate-scene" && command != "inspect-scene" && command != "patch-scene")
    {
        return EmitCliError(command, "UNKNOWN_COMMAND", "Unsupported command: " + std::string(command), prettyJson);
    }

    if (sceneArg.empty())
    {
        return EmitCliError(command, "MISSING_ARGUMENT", "Required argument --scene was not provided.", prettyJson);
    }

    if (command == "patch-scene" && opsArg.empty())
    {
        return EmitCliError(command, "MISSING_ARGUMENT", "patch-scene requires --ops <ops.json|->.", prettyJson);
    }

    const std::filesystem::path projectRoot = ResolveProjectRoot(projectArg, sceneArg);
    const std::filesystem::path engineRoot = ResolveEngineRoot(engineRootArg, projectRoot);
    Engine::PlatformPath::SetEngineRoot(engineRoot);
    Engine::PlatformPath::SetProjectRoot(projectRoot);

    EngineScope engineScope;
    if (Engine::ReflectionRegistry::Create() == nullptr ||
        Engine::AudioManager::Create() == nullptr ||
        Engine::ResourceManager::Create() == nullptr ||
        Engine::SceneManager::Create() == nullptr)
    {
        return EmitCliError(command, "ENGINE_INIT_FAILED",
            "Failed to initialize headless ReflectionRegistry, AudioManager, ResourceManager, or SceneManager.", prettyJson);
    }

    if (command == "validate-scene")
    {
        return bamtool::RunValidateScene({ sceneArg, strict, prettyJson });
    }
    if (command == "inspect-scene")
    {
        return bamtool::RunInspectScene({ sceneArg, entityId, includeComponents, prettyJson });
    }
    return bamtool::RunPatchScene({ sceneArg, opsArg, dryRun, prettyJson });
}
