#include "ClientBuildJob.h"
#include "BuildTarget.h"
#include "ClientPackage.h"
#include "Functions.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include "ProjectDescriptor.h"

#include <fmt/format.h>
#include <glaze/json.hpp>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_timer.h>
#include <SDL3/SDL_thread.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <chrono>
#include <exception>
#include <fstream>
#include <memory>
#include <queue>
#include <unordered_set>
#include <utility>

namespace Editor
{
    struct WebWasmManifest
    {
        std::string startupSceneUri;
        std::vector<std::string> paks;
    };
}

namespace
{

    std::string ToLowerAsciiStr(std::string_view text)
    {
        std::string out(text);
        for (char& ch : out)
        {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        return out;
    }

    bool IsSkippedWebShaderUri(std::string_view uri)
    {
        const std::string lower = ToLowerAsciiStr(uri);
        return lower.ends_with(".hlsl") || lower.ends_with(".hlsli") || lower.ends_with(".cso") || lower.ends_with(".spv");
    }

    bool IsScannableAssetUri(std::string_view uri)
    {
        const std::string lower = ToLowerAsciiStr(uri);
        return lower.ends_with(".json") || lower.ends_with(".bammat") || lower.ends_with(".bammatinst") ||
            lower.ends_with(".bammodel") || lower.ends_with(".bamscene") || lower.ends_with(".bamsprite") ||
            lower.ends_with(".bameffect") || lower.ends_with(".bamvfx") || lower.ends_with(".bamterrainlayer");
    }

    void ScanEmbeddedUris(const std::string& content, std::queue<std::string>& pending,
        std::unordered_set<std::string>& visited)
    {
        struct PrefixRule
        {
            std::string_view match;
            std::string_view replaceWith;
            bool requireExtension;
        };
        constexpr PrefixRule rules[] = {
            { "Project://", "Project://", false },
            { "Engine://", "Engine://", false },
            { "Assets/", "Project://", true },
            { "Resources/", "Engine://", true }
        };

        for (const auto& rule : rules)
        {
            std::size_t pos = 0;
            while ((pos = content.find(rule.match, pos)) != std::string::npos)
            {
                std::size_t end = pos + rule.match.size();
                while (end < content.size())
                {
                    const unsigned char uch = static_cast<unsigned char>(content[end]);
                    if (uch < 0x20 || uch == 0x7F || uch >= 0x80 ||
                        uch == '"' || uch == '\'' || uch == '\\' ||
                        uch == ',' || uch == '}' || uch == ']')
                    {
                        break;
                    }
                    ++end;
                }
                std::string suffix = content.substr(pos + rule.match.size(), end - (pos + rule.match.size()));
                std::replace(suffix.begin(), suffix.end(), '\\', '/');
                if (!suffix.empty() && suffix.back() != '/')
                {
                    const std::string uri = std::string(rule.replaceWith) + suffix;
                    const bool hasExt = suffix.find('.') != std::string::npos;
                    if ((!rule.requireExtension || hasExt) && !IsSkippedWebShaderUri(uri))
                    {
                        const std::string lower = ToLowerAsciiStr(uri);
                        if (visited.insert(lower).second)
                        {
                            pending.push(std::move(uri));
                        }
                    }
                }
                pos = end;
            }
        }
    }

    void BuildWebWasmPakArchives(const std::filesystem::path& projectRoot, const std::filesystem::path& engineRoot,
        const std::filesystem::path& startupScene, const std::filesystem::path& destinationDir,
        const Editor::ClientBuildJob::OutputCallback& onOutput)
    {
        std::error_code ec;
        const auto assetRoot = Engine::PlatformPath::GetProjectAssetRoot();
        const auto relScene = std::filesystem::relative(startupScene, assetRoot, ec);
        if (ec || relScene.empty()) return;

        const std::string startupSceneUri = "Project://" + Engine::Unicode::WideToUtf8(relScene.generic_wstring());
        const auto engineResRoot = engineRoot / "Engine" / "Resources";

        Engine::PakWriter projectWriter;
        Engine::PakWriter engineWriter;
        std::queue<std::string> pending;
        std::unordered_set<std::string> visited;

        visited.insert(ToLowerAsciiStr(startupSceneUri));
        pending.push(startupSceneUri);

        auto enqueueEngineFile = [&](const std::filesystem::path& filePath)
        {
            std::error_code relEc;
            const auto rel = std::filesystem::relative(filePath, engineResRoot, relEc);
            if (relEc || rel.empty()) return;
            const std::string uri = "Engine://" + Engine::Unicode::WideToUtf8(rel.generic_wstring());
            const std::string lower = ToLowerAsciiStr(uri);
            if (visited.insert(lower).second)
            {
                pending.push(uri);
            }
        };

        // WebGPU 공용 파이프라인용 WGSL 셰이더, Startup Config 및 필수 내장 머티리얼을 Engine.bampak에 포함
        const auto wgslDir = engineResRoot / "Shader" / "bin" / "wgsl";
        if (std::filesystem::is_directory(wgslDir, ec))
        {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(wgslDir, ec))
            {
                if (entry.is_regular_file(ec) && ToLowerAsciiStr(entry.path().extension().string()) == ".wgsl")
                {
                    enqueueEngineFile(entry.path());
                }
            }
        }
        const auto startupCfgDir = engineResRoot / "Config" / "Startup";
        if (std::filesystem::is_directory(startupCfgDir, ec))
        {
            for (const auto& entry : std::filesystem::directory_iterator(startupCfgDir, ec))
            {
                if (entry.is_regular_file(ec))
                {
                    enqueueEngineFile(entry.path());
                }
            }
        }
        for (const char* coreMat : {
            "Material/DefaultMaterial.bammat.json",
            "Material/UIMaterial.bammat.json",
            "Material/SkyMaterial.bammat.json",
            "Material/TerrainMaterial.bammat.json",
            "Material/WaterSurfaceMaterial.bammat.json" })
        {
            const auto matPath = engineResRoot / coreMat;
            if (std::filesystem::is_regular_file(matPath, ec))
            {
                enqueueEngineFile(matPath);
            }
        }

        while (!pending.empty())
        {
            const std::string uri = std::move(pending.front());
            pending.pop();

            bool isProject = false;
            std::filesystem::path physicalPath;
            if (uri.starts_with("Project://"))
            {
                isProject = true;
                physicalPath = assetRoot / std::filesystem::path(Engine::Unicode::Utf8ToWide(uri.substr(10)));
            }
            else if (uri.starts_with("Engine://"))
            {
                physicalPath = engineResRoot / std::filesystem::path(Engine::Unicode::Utf8ToWide(uri.substr(9)));
            }
            else
            {
                continue;
            }

            ec.clear();
            if (!std::filesystem::is_regular_file(physicalPath, ec) || ec) continue;

            Engine::PakWriter& writer = isProject ? projectWriter : engineWriter;
            (void)writer.AddFile(uri, physicalPath, Engine::EPakPayloadFormat::Raw, Engine::EPakCompression::None);

            if (IsScannableAssetUri(uri))
            {
                std::ifstream file(physicalPath, std::ios::binary);
                if (file.is_open())
                {
                    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
                    ScanEmbeddedUris(text, pending, visited);
                }
            }
        }

        const auto contentDir = destinationDir / "Content";
        const auto configDir = destinationDir / "Config";
        std::filesystem::create_directories(contentDir, ec);
        std::filesystem::create_directories(configDir, ec);

        Editor::WebWasmManifest manifest;
        manifest.startupSceneUri = startupSceneUri;

        if (engineWriter.GetEntryCount() > 0)
        {
            const auto enginePakPath = contentDir / "Engine.bampak";
            if (engineWriter.WriteToFile(enginePakPath) == Engine::EResult::Success)
            {
                manifest.paks.push_back("Content/Engine.bampak");
                if (onOutput)
                {
                    onOutput(fmt::format("[Web BamPak] Content/Engine.bampak ({} entries, {} bytes)\n",
                        engineWriter.GetEntryCount(), std::filesystem::file_size(enginePakPath, ec)));
                }
            }
        }

        if (projectWriter.GetEntryCount() > 0)
        {
            const auto projectPakPath = contentDir / "Project.bampak";
            if (projectWriter.WriteToFile(projectPakPath) == Engine::EResult::Success)
            {
                manifest.paks.push_back("Content/Project.bampak");
                if (onOutput)
                {
                    onOutput(fmt::format("[Web BamPak] Content/Project.bampak ({} entries, {} bytes)\n",
                        projectWriter.GetEntryCount(), std::filesystem::file_size(projectPakPath, ec)));
                }
            }
        }

        std::string manifestJson;
        if (!glz::write<glz::opts{ .prettify = true }>(manifest, manifestJson))
        {
            std::ofstream out(configDir / "WebManifest.json", std::ios::binary | std::ios::trunc);
            out << manifestJson;
        }
    }
}

namespace
{
    void AppendBuildOutput(std::string_view bytes, std::string& output)
    {
        if (bytes.starts_with("\xEF\xBB\xBF"))
            bytes.remove_prefix(3);

        while (!bytes.empty())
        {
            const auto newline = bytes.find('\n');
            const auto line = bytes.substr(0, newline);

            if (!line.empty() && std::in_range<int>(line.size()))
            {
                const int size = static_cast<int>(line.size());
                if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), size, nullptr, 0) > 0)
                {
                    output.append(line);
                }
                else
                {
                    const int length = MultiByteToWideChar(CP_OEMCP, 0, line.data(), size, nullptr, 0);
                    std::wstring decoded(length, L'\0');
                    if (length > 0 && MultiByteToWideChar(CP_OEMCP, 0, line.data(), size, decoded.data(), length) > 0)
                        output += Engine::Unicode::WideToUtf8(decoded);
                    else
                        output += "\xEF\xBF\xBD";
                }
            }

            if (newline == std::string_view::npos)
                break;

            output.push_back('\n');
            bytes.remove_prefix(newline + 1);
        }
    }

    bool RunCMake(const char** args, const std::string& workingDirectory,
        const Editor::ClientBuildJob::OutputCallback& onOutput,
        const std::filesystem::path& prependPath = {},
        const std::filesystem::path& emsdkRoot = {})
    {
        const auto properties = SDL_CreateProperties();
        if (!properties)
        {
            if (onOutput) onOutput(SDL_GetError());
            return false;
        }

        SDL_Environment* childEnv = nullptr;
        if (!prependPath.empty() || !emsdkRoot.empty())
        {
            childEnv = SDL_CreateEnvironment(true);
            if (childEnv)
            {
                if (!prependPath.empty())
                {
                    const std::string addPath = Engine::Unicode::WideToUtf8(prependPath.wstring());
                    const char* oldPath = SDL_GetEnvironmentVariable(childEnv, "PATH");
                    const std::string newPath = (oldPath && oldPath[0] != '\0')
                        ? (addPath + ";" + oldPath)
                        : addPath;
                    SDL_SetEnvironmentVariable(childEnv, "PATH", newPath.c_str(), true);
                }
                if (!emsdkRoot.empty())
                {
                    const std::string emsdkUtf8 = Engine::Unicode::WideToUtf8(emsdkRoot.wstring());
                    SDL_SetEnvironmentVariable(childEnv, "EMSDK", emsdkUtf8.c_str(), true);
                }
                SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, childEnv);
            }
        }

        const bool configured = SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args)
            && SDL_SetStringProperty(properties, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, workingDirectory.c_str())
            && SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP)
            && SDL_SetBooleanProperty(properties, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
        std::unique_ptr<SDL_Process, decltype(&SDL_DestroyProcess)> process(
            configured ? SDL_CreateProcessWithProperties(properties) : nullptr, &SDL_DestroyProcess);
        SDL_DestroyProperties(properties);
        if (childEnv) SDL_DestroyEnvironment(childEnv);

        if (!process)
        {
            if (onOutput) onOutput(SDL_GetError());
            return false;
        }

        SDL_IOStream* stream = SDL_GetProcessOutput(process.get());
        char buffer[4096];
        int exitCode = -1;
        bool exited = false;
        std::string rawResidual;

        while (!exited)
        {
            if (stream)
            {
                while (true)
                {
                    const size_t bytesRead = SDL_ReadIO(stream, buffer, sizeof(buffer));
                    if (bytesRead == 0)
                        break;

                    rawResidual.append(buffer, bytesRead);
                    const auto lastNewline = rawResidual.rfind('\n');
                    if (lastNewline != std::string::npos)
                    {
                        std::string decoded;
                        AppendBuildOutput(std::string_view(rawResidual.data(), lastNewline + 1), decoded);
                        if (!decoded.empty() && onOutput)
                            onOutput(decoded);
                        rawResidual.erase(0, lastNewline + 1);
                    }
                }
            }

            exited = SDL_WaitProcess(process.get(), false, &exitCode);
            if (!exited)
                SDL_Delay(10);
        }

        if (stream)
        {
            while (true)
            {
                const size_t bytesRead = SDL_ReadIO(stream, buffer, sizeof(buffer));
                if (bytesRead == 0)
                    break;
                rawResidual.append(buffer, bytesRead);
            }
        }

        if (!rawResidual.empty())
        {
            std::string decoded;
            AppendBuildOutput(rawResidual, decoded);
            if (!decoded.empty() && onOutput)
                onOutput(decoded);
            rawResidual.clear();
        }

        return exitCode == 0;
    }
}

namespace Editor
{
    WebToolchainStatus DetectWebToolchain(const std::filesystem::path& engineRoot)
    {
        WebToolchainStatus status;
        std::error_code ec;

        auto checkEmsdkRoot = [&](const std::filesystem::path& root)
        {
            if (root.empty()) return false;
            const auto toolchain = root / "upstream" / "emscripten" / "cmake" / "Modules" / "Platform" / "Emscripten.cmake";
            const auto emccBat = root / "upstream" / "emscripten" / "emcc.bat";
            const auto emccExe = root / "upstream" / "emscripten" / "emcc.exe";
            const auto emccBin = root / "upstream" / "emscripten" / "emcc";
            if (std::filesystem::is_regular_file(toolchain, ec) &&
                (std::filesystem::is_regular_file(emccBat, ec) ||
                 std::filesystem::is_regular_file(emccExe, ec) ||
                 std::filesystem::is_regular_file(emccBin, ec)))
            {
                status.HasEmscripten = true;
                status.EmsdkRoot = root;
                status.EmscriptenDir = root / "upstream" / "emscripten";
                status.EmscriptenToolchainFile = toolchain;
                return true;
            }
            return false;
        };

        if (const wchar_t* emsdkEnv = _wgetenv(L"EMSDK"))
        {
            (void)checkEmsdkRoot(std::filesystem::path(emsdkEnv));
        }
        if (!status.HasEmscripten && !engineRoot.empty())
        {
            (void)checkEmsdkRoot(engineRoot.parent_path() / "emsdk");
        }

        if (!engineRoot.empty())
        {
            const auto slangPath = engineRoot / "Tools" / "Slang" / "bin" / "slangc.exe";
            status.HasSlang = std::filesystem::is_regular_file(slangPath, ec);
            if (!status.HasSlang)
            {
                status.HasSlang = SearchPathW(nullptr, L"slangc.exe", nullptr, 0, nullptr, nullptr) > 0;
            }

            for (const char* preset : { "x64-ninja-debug", "x64-release", "x64-debug" })
            {
                const auto candidate = engineRoot / "out" / "build" / preset / "bin" / "ReflectionGenerator.exe";
                if (std::filesystem::is_regular_file(candidate, ec))
                {
                    status.HasReflectionGenerator = true;
                    status.ReflectionGeneratorPath = candidate;
                    break;
                }
            }
        }

        status.HasPython =
            SearchPathW(nullptr, L"python.exe", nullptr, 0, nullptr, nullptr) > 0 ||
            SearchPathW(nullptr, L"py.exe", nullptr, 0, nullptr, nullptr) > 0;
        return status;
    }

    ClientBuildJob::~ClientBuildJob()
    {
        if (m_WorkerThread.joinable())
            m_WorkerThread.join();
    }

    void ClientBuildJob::AppendOutput(std::string_view text)
    {
        std::lock_guard lock(m_OutputMutex);
        m_LiveOutput.append(text);
    }

    void ClientBuildJob::Start(const std::filesystem::path& projectRoot, std::optional<ClientPackageRequest> package,
        bool shipping, std::string targetId)
    {
        if (m_Status == Status::Running)
            return;

        if (m_WorkerThread.joinable())
            m_WorkerThread.join();

        {
            std::lock_guard lock(m_OutputMutex);
            m_LiveOutput.clear();
            m_Output.clear();
        }
        m_ExportedDirectory.clear();
        m_IsExport = package.has_value();
        m_IsFinished.store(false, std::memory_order_relaxed);

        if (package && !package->TargetId.empty())
            targetId = package->TargetId;

        try
        {
            const auto& target = FindBuildTarget(targetId);
            auto input = (package && !target.IsWebTarget()) ? PrepareClientPackageInput(projectRoot, *package) : ClientPackageInput{};
            m_WorkerThread = std::thread([this, projectRoot, shipping, targetId = std::move(targetId), package = std::move(package), input = std::move(input)] {
                Result res;
                try
                {
                    res = Build(projectRoot, package, input, shipping, targetId, [this](std::string_view text) { AppendOutput(text); });
                }
                catch (const std::exception& error)
                {
                    res.Success = false;
                    res.ErrorMessage = error.what();
                }
                {
                    std::lock_guard lock(m_ResultMutex);
                    m_Result = std::move(res);
                }
                m_IsFinished.store(true, std::memory_order_release);
                });
            m_Status = Status::Running;
        }
        catch (const std::exception& error)
        {
            m_Status = Status::Failed;
            m_Output = error.what();
        }
    }

    void ClientBuildJob::SetExportPreparationError(std::string output)
    {
        if (m_Status == Status::Running)
            return;
        m_Status = Status::Failed;
        m_IsExport = true;
        m_ExportedDirectory.clear();
        m_Output = std::move(output);
    }

    void ClientBuildJob::Update()
    {
        if (m_Status != Status::Running)
            return;

        {
            std::lock_guard lock(m_OutputMutex);
            if (m_Output.size() != m_LiveOutput.size())
                m_Output = m_LiveOutput;
        }

        if (!m_IsFinished.load(std::memory_order_acquire))
            return;

        if (m_WorkerThread.joinable())
            m_WorkerThread.join();

        Result res;
        {
            std::lock_guard lock(m_ResultMutex);
            res = std::move(m_Result);
        }

        m_Status = res.Success ? Status::Succeeded : Status::Failed;
        m_ExportedDirectory = std::move(res.ExportedDirectory);
        if (!res.ErrorMessage.empty())
            AppendOutput(std::string("\n[Build Error] ") + res.ErrorMessage);

        {
            std::lock_guard lock(m_OutputMutex);
            m_Output = m_LiveOutput;
        }

        m_IsFinished.store(false, std::memory_order_relaxed);
    }

    ClientBuildJob::Result ClientBuildJob::Build(const std::filesystem::path& projectRoot, const std::optional<ClientPackageRequest>& package, const ClientPackageInput& input, bool shipping, const std::string& targetId, OutputCallback onOutput)
    {
        struct SdlTlsCleanup
        {
            ~SdlTlsCleanup() { SDL_CleanupTLS(); }
        };
        const SdlTlsCleanup tlsCleanup{};

        Result result;
        const auto& target = FindBuildTarget(targetId);

        if (!target.IsSupportedOnCurrentHost)
        {
            result.ErrorMessage = fmt::format("Build target '{}' is not supported on this host OS.", target.Id);
            return result;
        }

        const auto engineRoot = Engine::PlatformPath::GetEngineRoot();

        if (engineRoot.empty())
        {
            result.ErrorMessage = "Engine root is unavailable.";
            return result;
        }

        const auto cmake = Engine::Unicode::WideToUtf8(BAM_EDITOR_CMAKE_COMMAND);

        const auto workingDirectory = Engine::Unicode::WideToUtf8(engineRoot.wstring());

        const std::string buildDirName(shipping ? target.BuildDirShipping : target.BuildDirRelease);
        const auto engineBuildPath = engineRoot / "out" / "build" / buildDirName;

        const auto buildDirectory = Engine::Unicode::WideToUtf8(engineBuildPath.wstring());

        if (target.IsWebPreview)
        {
            const auto webSourceDir = Engine::Unicode::WideToUtf8((engineRoot / "Client" / "Web").wstring());
            const auto projectRootArg = "-DBAM_WEB_PROJECT_ROOT=" + Engine::Unicode::WideToUtf8(projectRoot.wstring());
            std::string startupSceneArg;
            if (package && !package->StartupScene.empty())
            {
                std::error_code ec;
                const auto assetRoot = Engine::PlatformPath::GetProjectAssetRoot();
                const auto relScene = std::filesystem::relative(package->StartupScene, assetRoot, ec);
                if (!ec && !relScene.empty())
                    startupSceneArg = "-DBAM_WEB_STARTUP_SCENE=" + Engine::Unicode::WideToUtf8(relScene.generic_wstring());
            }

            std::vector<const char*> webArgs = {
                cmake.c_str(),
                "-S", webSourceDir.c_str(),
                "-B", buildDirectory.c_str(),
                projectRootArg.c_str()
            };
            if (!startupSceneArg.empty())
                webArgs.push_back(startupSceneArg.c_str());
            webArgs.push_back(nullptr);

            if (onOutput) onOutput("[Web Preview configure]\n");
            if (!RunCMake(webArgs.data(), workingDirectory, onOutput))
                return result;

            const auto siteDir = engineBuildPath / "site";
            std::error_code ec;
            if (!std::filesystem::is_regular_file(siteDir / "index.html", ec))
            {
                result.ErrorMessage = "Web Preview output (site/index.html) was not generated.";
                return result;
            }

            if (package)
            {
                try
                {
                    const auto destination = InspectClientPackageDestination(projectRoot, *package);
                    if (destination.Directory != package->Destination.Directory ||
                        destination.ExistingPackage != package->Destination.ExistingPackage)
                    {
                        if (onOutput) onOutput("Export destination changed after selection. Start the export again.\n");
                        return result;
                    }

                    std::filesystem::create_directories(destination.Directory, ec);
                    if (ec)
                    {
                        result.ErrorMessage = "Could not create Web Preview export directory: " + ec.message();
                        return result;
                    }

                    std::filesystem::copy(siteDir, destination.Directory,
                        std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, ec);
                    if (ec)
                    {
                        result.ErrorMessage = "Could not copy Web Preview files: " + ec.message();
                        return result;
                    }

                    std::ofstream marker(destination.Directory / target.PackageMarker, std::ios::binary | std::ios::trunc);
                    marker << "BamEngine Web Preview\n";
                    result.ExportedDirectory = destination.Directory;

                    if (onOutput)
                    {
                        const auto exportUtf8 = Engine::Unicode::WideToUtf8(destination.Directory.wstring());
                        onOutput("\n[Web Preview Exported]\nOutput: " + exportUtf8 + "\n");
                        onOutput("Run locally: py -m http.server 8765 --bind 127.0.0.1 --directory \"" + exportUtf8 + "\"\n");
                    }
                }
                catch (const std::exception& error)
                {
                    if (onOutput) onOutput(std::string(error.what()) + "\n");
                    return result;
                }
            }
            else if (onOutput)
            {
                const auto siteUtf8 = Engine::Unicode::WideToUtf8(siteDir.wstring());
                onOutput("\nWeb Preview site: " + siteUtf8 + "\n");
                onOutput("Run locally: py -m http.server 8765 --bind 127.0.0.1 --directory \"" + siteUtf8 + "\"\n");
            }

            result.Success = true;
            return result;
        }

        if (target.IsWebWasm)
        {
            const auto toolchain = DetectWebToolchain(engineRoot);
            if (!toolchain.IsReadyForWasmBuild())
            {
                result.ErrorMessage = "Web (Wasm) toolchain incomplete: ";
                if (!toolchain.HasEmscripten) result.ErrorMessage += "EMSDK/emcc missing; ";
                if (!toolchain.HasReflectionGenerator) result.ErrorMessage += "host ReflectionGenerator.exe missing.";
                return result;
            }

            const std::string presetStr(target.CMakePreset);
            const auto projectRootArg = "-DBAM_WEB_PROJECT_ROOT=" + Engine::Unicode::WideToUtf8(projectRoot.wstring());
            const auto toolchainArg = "-DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=" + Engine::Unicode::WideToUtf8(toolchain.EmscriptenToolchainFile.generic_wstring());
            const auto refGenArg = "-DREFLECTION_GENERATOR_EXECUTABLE=" + Engine::Unicode::WideToUtf8(toolchain.ReflectionGeneratorPath.generic_wstring());
            std::string startupSceneArg;
            if (package && !package->StartupScene.empty())
            {
                std::error_code ec;
                const auto assetRoot = Engine::PlatformPath::GetProjectAssetRoot();
                const auto relScene = std::filesystem::relative(package->StartupScene, assetRoot, ec);
                if (!ec && !relScene.empty())
                    startupSceneArg = "-DBAM_WEB_STARTUP_SCENE=" + Engine::Unicode::WideToUtf8(relScene.generic_wstring());
            }

            std::vector<const char*> wasmConfigArgs = {
                cmake.c_str(),
                "--preset", presetStr.c_str(),
                "-B", buildDirectory.c_str(),
                projectRootArg.c_str(),
                toolchainArg.c_str(),
                refGenArg.c_str()
            };
            if (!startupSceneArg.empty())
                wasmConfigArgs.push_back(startupSceneArg.c_str());
            wasmConfigArgs.push_back(nullptr);

            if (onOutput) onOutput("[Web (Wasm) configure]\n");
            if (!RunCMake(wasmConfigArgs.data(), workingDirectory, onOutput, toolchain.EmscriptenDir, toolchain.EmsdkRoot))
                return result;

            const char* wasmBuildArgs[] = {
                cmake.c_str(),
                "--build", buildDirectory.c_str(),
                "--target", "Client",
                nullptr
            };
            if (onOutput) onOutput("[Web (Wasm) build Client]\n");
            if (!RunCMake(wasmBuildArgs, workingDirectory, onOutput, toolchain.EmscriptenDir, toolchain.EmsdkRoot))
                return result;

            const auto siteDir = engineBuildPath / "site";
            std::error_code ec;
            if (!std::filesystem::is_regular_file(siteDir / "Client.html", ec))
            {
                result.ErrorMessage = "Web (Wasm) output (site/Client.html) was not generated.";
                return result;
            }

            if (package)
            {
                try
                {
                    const auto destination = InspectClientPackageDestination(projectRoot, *package);
                    if (destination.Directory != package->Destination.Directory ||
                        destination.ExistingPackage != package->Destination.ExistingPackage)
                    {
                        if (onOutput) onOutput("Export destination changed after selection. Start the export again.\n");
                        return result;
                    }

                    std::filesystem::create_directories(destination.Directory, ec);
                    if (ec)
                    {
                        result.ErrorMessage = "Could not create Web (Wasm) export directory: " + ec.message();
                        return result;
                    }

                    for (const char* fileName : { "Client.html", "Client.js", "Client.wasm", "Client.data" })
                    {
                        const auto srcFile = siteDir / fileName;
                        if (std::filesystem::is_regular_file(srcFile, ec))
                        {
                            std::filesystem::copy_file(srcFile, destination.Directory / fileName,
                                std::filesystem::copy_options::overwrite_existing, ec);
                            if (ec)
                            {
                                result.ErrorMessage = std::string("Could not copy ") + fileName + ": " + ec.message();
                                return result;
                            }
                        }
                    }

                    std::ofstream marker(destination.Directory / target.PackageMarker, std::ios::binary | std::ios::trunc);
                    marker << "BamEngine Web Wasm\n";

                    if (!package->StartupScene.empty())
                    {
                        BuildWebWasmPakArchives(projectRoot, engineRoot, package->StartupScene, destination.Directory, onOutput);
                    }

                    result.ExportedDirectory = destination.Directory;

                    if (onOutput)
                    {
                        const auto exportUtf8 = Engine::Unicode::WideToUtf8(destination.Directory.wstring());
                        onOutput("\n[Web (Wasm) Exported]\nOutput: " + exportUtf8 + "\n");
                        onOutput("Open locally: http://127.0.0.1:8765/Client.html\n");
                    }
                }
                catch (const std::exception& error)
                {
                    if (onOutput) onOutput(std::string(error.what()) + "\n");
                    return result;
                }
            }
            else if (onOutput)
            {
                const auto siteUtf8 = Engine::Unicode::WideToUtf8(siteDir.wstring());
                onOutput("\nWeb (Wasm) site: " + siteUtf8 + "\n");
                onOutput("Open locally: http://127.0.0.1:8765/Client.html\n");
            }

            result.Success = true;
            return result;
        }

        const std::string presetStr(target.CMakePreset);
        const std::string archStr(target.CMakeArch);

        const char* configureArgs[] =
        {
            cmake.c_str(),
            "--preset", presetStr.c_str(),
            "-B", buildDirectory.c_str(),
            "-A", archStr.c_str(),
            "-DBAMENGINE_WITH_EDITOR=OFF",
            shipping ? "-DBAMENGINE_SHIPPING=ON" : "-DBAMENGINE_SHIPPING=OFF",
            shipping ? "-DBAMENGINE_BUILD_REFLECTION_CHECK=OFF" : "-DBAMENGINE_BUILD_REFLECTION_CHECK=ON",
            nullptr
        };

        if (package)
        {
            try
            {
                const auto destination = InspectClientPackageDestination(projectRoot, *package);
                if (destination.Directory != package->Destination.Directory ||
                    destination.ExistingPackage != package->Destination.ExistingPackage)
                {
                    if (onOutput) onOutput("Export destination changed after selection. Start the export again.\n");
                    return result;
                }
            }
            catch (const std::exception& error)
            {
                if (onOutput) onOutput(std::string(error.what()) + "\n");
                return result;
            }
        }

        if (onOutput) onOutput("[CMake configure]\n");
        if (!RunCMake(configureArgs, workingDirectory, onOutput))
            return result;

        const char* buildArgs[] = { cmake.c_str(), "--build", buildDirectory.c_str(), "--config", "Release",
            "--target", "Client", "GameModule", "--parallel", nullptr };
        if (onOutput) onOutput("\n[CMake build]\n");
        if (!RunCMake(buildArgs, workingDirectory, onOutput))
            return result;

        const auto binDirectory = engineBuildPath / "bin" / "Release";
        for (const wchar_t* fileName : target.RequiredBuildOutputs)
        {
            const auto filePath = binDirectory / fileName;
            std::error_code error;
            if (!std::filesystem::is_regular_file(filePath, error))
            {
                if (onOutput)
                {
                    onOutput("\nExpected build output is unavailable: ");
                    onOutput(Engine::Unicode::WideToUtf8(filePath.wstring()) + "\n");
                }
                return result;
            }
        }

        if (onOutput)
        {
            onOutput("\nBuild output: ");
            onOutput(Engine::Unicode::WideToUtf8(binDirectory.wstring()) + "\n");
        }

        const auto normalizedProjectRoot = Engine::PlatformPath::Normalize(projectRoot);
        const auto normalizedEngineRoot = Engine::PlatformPath::Normalize(engineRoot);

        if (normalizedProjectRoot != normalizedEngineRoot)
        {
            const auto projectFile = Engine::ProjectDescriptor::FindProjectFile(projectRoot);

            Engine::ProjectDescriptor descriptor;

            if (!projectFile.empty())
            {
                if (!Engine::ProjectDescriptor::LoadFromFile(projectFile, descriptor))
                {
                    result.ErrorMessage = "Could not load the project descriptor.";
                    return result;
                }
            }

            Engine::ProjectModuleBuildVariant moduleVariant{};
            moduleVariant.Role = shipping ? Engine::EProjectModuleRole::Shipping : Engine::EProjectModuleRole::Client;
            moduleVariant.Debug = false;
            moduleVariant.Platform = std::string(target.PlatformFolder);
            moduleVariant.ModuleExtension = std::string(target.ModuleExtension);
            const auto modules = descriptor.ResolveModules(projectRoot, moduleVariant);

            bool configured = false;

            for (const auto& module : modules)
            {
                std::string lowerType = module.Type;

                std::transform(lowerType.begin(), lowerType.end(), lowerType.begin(),
                    [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

                if (!lowerType.empty() && lowerType != "runtime")
                    continue;

                const auto sourceDir = Engine::Unicode::WideToUtf8(module.CMakeSourceRoot.wstring());
                const auto moduleBuildDir = Engine::Unicode::WideToUtf8(module.BuildDirectory.wstring());

                const auto engineRootArg = "-DBAMENGINE_ROOT=" + workingDirectory;
                const auto engineBuildArg = "-DBAMENGINE_BUILD_DIR=" + buildDirectory;

                if (!configured)
                {
                    const char* moduleConfigureArgs[] =
                    {
                        cmake.c_str(),
                        "-S", sourceDir.c_str(),
                        "-B", moduleBuildDir.c_str(),
                        "-A", "x64",
                        "-DCMAKE_BUILD_TYPE=Release",
                        "-DCMAKE_CONFIGURATION_TYPES=Release",
                        engineRootArg.c_str(),
                        engineBuildArg.c_str(),
                        nullptr
                    };

                    if (onOutput)
                        onOutput("\n[Project module configure]\n");

                    if (!RunCMake(moduleConfigureArgs, workingDirectory, onOutput))
                    {
                        result.ErrorMessage = "External project module configuration failed.";
                        return result;
                    }

                    configured = true;
                }

                const char* moduleBuildArgs[] =
                {
                    cmake.c_str(),
                    "--build", moduleBuildDir.c_str(),
                    "--config", "Release",
                    "--target", module.Name.c_str(),
                    "--parallel",
                    nullptr
                };

                if (onOutput)
                    onOutput("\n[Project module build] " + module.Name + "\n");

                if (!RunCMake(moduleBuildArgs, workingDirectory, onOutput))
                {
                    result.ErrorMessage = "Project module build failed: " + module.Name;
                    return result;
                }

                std::error_code ec;

                if (!std::filesystem::is_regular_file(module.BinaryPath, ec))
                {
                    result.ErrorMessage = "Expected project module is missing: " + module.Name;
                    return result;
                }
            }
        }

        if (package)
        {
            if (onOutput)
            {
                const auto title = input.ProgressText.find("BuildProfile.PackageExportSection");
                const std::string_view label = title != input.ProgressText.end() ? std::string_view(title->second) : "Package export";
                onOutput(fmt::format("\n[{}]\n", label));
            }
            try
            {
                ExportClientPackage(projectRoot, binDirectory, *package, input, onOutput);
                result.ExportedDirectory = package->Destination.Directory;
            }
            catch (const std::exception& error)
            {
                if (onOutput) onOutput(std::string(error.what()) + "\n");
                return result;
            }
        }

        result.Success = true;
        return result;
    }
}
