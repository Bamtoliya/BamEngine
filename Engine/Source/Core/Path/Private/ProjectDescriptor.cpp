#include "ProjectDescriptor.h"
#include "Functions.h"
#include "Config.h"
#include <glaze/glaze.hpp>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <system_error>

namespace Engine
{
    namespace ProjectDescriptorDetail
    {
        struct MountEntryDto
        {
            std::string Name{};
            std::string Path{};
            bool ReadOnly = true;
            bool ShowUnderAssets = false;
        };

        struct ModuleDescDto
        {
            std::string Name{};
            std::string Type = "Runtime";
            std::vector<std::string> RuntimeLibraries;
        };

        struct ProjectDescriptorDto
        {
            uint32_t SchemaVersion = ProjectDescriptor::CurrentSchemaVersion;
            std::string ProjectName = "Untitled";
            std::string EngineVersion = BAMEGINE_VERSION;
            std::string AssetDirectory = "Assets";
            std::vector<MountEntryDto> ContentMounts{};
            std::vector<ModuleDescDto> Modules{};
            std::vector<std::string> EnabledPlugins{};
        };

        struct ProjectDescriptorLoadDto
        {
            uint32_t SchemaVersion = ProjectDescriptor::CurrentSchemaVersion;
            std::string ProjectName = "Untitled";
            std::string EngineVersion = BAMEGINE_VERSION;
            std::string AssetDirectory = "Assets";
            std::vector<MountEntryDto> ContentMounts{};
            std::vector<ModuleDescDto> Modules{};
            std::vector<std::string> EnabledPlugins{};
            std::vector<std::string> enabledPlugins{};
        };

        struct DefaultProjectSettingsInnerDto
        {
            std::string AssetDirectory = "Assets";
            std::string EngineResourceDirectory = "Engine/Resources";
            std::string ProjectName = "Untitled";
            std::string RenderPipelineProfilePath = "Engine://RenderPipelines/Deferred.bamrenderpipeline.json";
            int32_t ResourceStreamingBudgetMB = 512;
            uint32_t SchemaVersion = 1;
            std::string ShaderSourceDirectory = "Engine/Resources/Shader/hlsl";
            std::string StartupManifestPath = ProjectSettings::DefaultStartupManifestPath;
            std::string StartupScenePath = "Project://Scenes/Main.bamscene.json";
            std::string WindowTitle{};
        };

        struct DefaultProjectSettingsFileDto
        {
            DefaultProjectSettingsInnerDto Settings{};
        };

        void SetError(std::string* outError, const std::string& message)
        {
            if (outError) *outError = message;
        }

        bool IsValidProjectFileStem(std::string_view name)
        {
            if (name.empty() || name == "." || name == "..") return false;
            bool hasNonSpace = false;
            for (char ch : name)
            {
                if (ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|')
                    return false;
                if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n')
                    hasNonSpace = true;
            }
            return hasNonSpace;
        }

        std::string BuildDefaultModuleName(std::string_view projectName)
        {
            std::string sanitized;
            sanitized.reserve(projectName.size() + 8);
            for (unsigned char ch : projectName)
            {
                if (std::isalnum(ch) || ch == '_')
                    sanitized.push_back(static_cast<char>(ch));
            }
            if (sanitized.empty())
                sanitized = "Game";
            else if (std::isdigit(static_cast<unsigned char>(sanitized.front())))
                sanitized.insert(0, "Game");
            if (!sanitized.ends_with("Module"))
                sanitized += "Module";
            return sanitized;
        }

        std::string BuildGameProjectAgentsMd(std::string_view projectName, std::string_view moduleName)
        {
            std::string text;
            text.reserve(2400);
            text += "# ";
            text += projectName;
            text += " — AI Agent Project Guide\n\n";
            text += "This project runs on **BamEngine**. Follow these rules when authoring scenes, assets, or gameplay code.\n\n";
            text += "## 1. Project Layout & Virtual URIs\n";
            text += "- `Config/Project.json`: startup scene, render pipeline profile, and window settings.\n";
            text += "- `Config/engine-schema.json`: machine-readable catalog of reflected Engine enums, components, properties, and metadata.\n";
            text += "- `Assets/`: project content root mapped to `Project://` (for example, `Project://Scenes/Main.bamscene.json`).\n";
            text += "- `Engine/Resources/`: built-in engine assets mapped to `Engine://` (read-only).\n";
            if (!moduleName.empty())
            {
                text += "- `Source/";
                text += moduleName;
                text += "/`: C++ gameplay module built via `bamengine_add_game_module`.\n";
            }
            text += "- Never hardcode machine-local absolute paths in scenes, assets, or scripts. Always use `Project://` or `Engine://` URIs.\n\n";
            text += "## 2. Coordinate System & Units\n";
            text += "- Left-handed coordinate system: `+X` Right, `+Y` Up, `+Z` Forward.\n";
            text += "- `Engine::TransformComponent`: `position` in meters (`[x, y, z]`), `eulerRotation` in degrees (`[pitch, yaw, roll]`), `rotation` as quaternion `[x, y, z, w]`, `scale` as `[x, y, z]`.\n\n";
            text += "## 3. Schema-First Authoring (No Guessing)\n";
            text += "- Before adding or editing any component, look up its exact qualified name, property names, types, enum values, and metadata (`Editable`, `NoSerialize`, `RangeMin`, `RangeMax`, `Bitmask`) in `Config/engine-schema.json`.\n";
            text += "- Do not hand-edit `.bamscene.json` text directly when modifying hierarchy or components. Use `BamTool` so persistent IDs, hierarchy links, and `ResourceReferences` stay valid.\n\n";
            text += "## 4. Automated Verification Loop\n";
            text += "1. Inspect scene structure:\n";
            text += "   `BamTool inspect-scene --project . --scene Project://Scenes/Main.bamscene.json --components`\n";
            text += "2. Patch scene atomically (supports `--dry-run`):\n";
            text += "   `BamTool patch-scene --project . --scene Project://Scenes/Main.bamscene.json --ops ops.json`\n";
            text += "3. Validate scene integrity and resource references:\n";
            text += "   `BamTool validate-scene --project . --scene Project://Scenes/Main.bamscene.json`\n";
            text += "4. Capture rendered output and inspect logs:\n";
            text += "   `Client --project . --scene Project://Scenes/Main.bamscene.json --frames 15 --width 1280 --height 720 --screenshot Saved/Screenshots/verify.png --log-json Saved/Screenshots/verify.json --exit`\n\n";
            text += "## 5. C++ Gameplay API Boundaries\n";
            text += "- Include only public engine headers exposed by `BamEngine::Engine`. Do not reach into engine `Private/` headers or internal singletons.\n";
            text += "- See `Docs/GameQuickReference.md` for minimal verified C++ patterns.\n";
            return text;
        }

        std::string BuildGameQuickReferenceMd(std::string_view projectName, std::string_view moduleName)
        {
            std::string text;
            text.reserve(2800);
            text += "# ";
            text += projectName;
            text += " — BamEngine Quick Reference\n\n";
            text += "## 1. Create an Entity and Store a Safe Weak Reference\n";
            text += "```cpp\n";
            text += "#include \"Scene.h\"\n";
            text += "#include \"NameComponent.h\"\n";
            text += "#include \"TransformComponent.h\"\n\n";
            text += "Engine::EntityHandle SpawnMarker(Engine::Scene& scene)\n";
            text += "{\n";
            text += "    auto entity = scene.CreateEntity();\n";
            text += "    entity.AddComponent<Engine::NameComponent>(L\"Marker\");\n";
            text += "    auto& transform = entity.AddComponent<Engine::TransformComponent>();\n";
            text += "    transform.position = { 0.0f, 1.0f, 0.0f };\n";
            text += "    return entity;\n";
            text += "}\n";
            text += "```\n";
            text += "- `Engine::EntityHandle` (`Engine::Entity`) is a 12-byte trivially copyable value handle; check `entity.IsValid()` across frames.\n";
            text += "- Check `scene.HasComponent<T>(entity)` before `entity.GetComponent<T>()` when presence is not guaranteed.\n\n";
            text += "## 2. Load a Resource with a Typed Handle\n";
            text += "```cpp\n";
            text += "#include \"ResourceManager.h\"\n";
            text += "#include \"Material.h\"\n\n";
            text += "Engine::ResourceHandle<Engine::Material> LoadCardMaterial()\n";
            text += "{\n";
            text += "    return Engine::ResourceHandle<Engine::Material>(\n";
            text += "        Engine::ResourceManager::Get().LoadFile(L\"Project://Materials/Card.bammat.json\"));\n";
            text += "}\n";
            text += "```\n";
            text += "- Always verify `handle.Get() != nullptr` and store the `ResourceHandle<T>` (not a raw pointer) to retain ownership.\n\n";
            text += "## 3. Native Script Callback (`ScriptableEntity`)\n";
            text += "```cpp\n";
            text += "#include \"ScriptableEntity.h\"\n\n";
            text += "class GoalTrigger final : public Engine::ScriptableEntity\n";
            text += "{\n";
            text += "public:\n";
            text += "    void OnTriggerEnter(entt::entity other) override\n";
            text += "    {\n";
            text += "        m_LastEntered = other;\n";
            text += "    }\n\n";
            text += "private:\n";
            text += "    entt::entity m_LastEntered = entt::null;\n";
            text += "};\n";
            text += "```\n";
            text += "- Register script factories in your module's `OnLoad()` via `Engine::NativeScriptRegistry` and unregister them in `OnUnload()`.\n\n";
            text += "## 4. `BamTool patch-scene` Operation Example\n";
            text += "```json\n";
            text += "{\n";
            text += "  \"ops\": [\n";
            text += "    { \"op\": \"create_entity\", \"ref\": \"prop\", \"name\": \"Crate\", \"parentId\": 0 },\n";
            text += "    { \"op\": \"add_component\", \"entityRef\": \"prop\", \"type\": \"Engine::TransformComponent\",\n";
            text += "      \"data\": { \"position\": [0.0, 1.0, 4.0], \"scale\": [1.0, 1.0, 1.0] } }\n";
            text += "  ]\n";
            text += "}\n";
            text += "```\n";
            if (!moduleName.empty())
            {
                text += "\n## 5. C++ Module Build (`Source/";
                text += moduleName;
                text += "`)\n";
                text += "- Set `BAMENGINE_ROOT` to your BamEngine checkout and configure `Source/CMakeLists.txt`.\n";
                text += "- Headers with `CLASS(...)`, `STRUCT(...)`, `ENUM(...)`, `PROPERTY(...)`, or `FUNCTION(...)` are collected automatically by `bamengine_add_game_module`.\n";
            }
            return text;
        }

        bool WriteUtf8File(const std::filesystem::path& filePath, std::string_view content, std::string* outError)
        {
            std::error_code ec;
            const auto parent = filePath.parent_path();
            if (!parent.empty())
            {
                std::filesystem::create_directories(parent, ec);
                if (ec)
                {
                    SetError(outError, "Failed to create parent directory: " + ec.message());
                    return false;
                }
            }

            std::ofstream ofs(filePath, std::ios::binary | std::ios::trunc);
            if (!ofs.is_open())
            {
                SetError(outError, "Failed to open file for writing: " + Engine::Unicode::WideToUtf8(filePath.wstring()));
                return false;
            }

            ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
            if (!ofs.good())
            {
                SetError(outError, "Failed to write file: " + Engine::Unicode::WideToUtf8(filePath.wstring()));
                return false;
            }
            return true;
        }
    }

    std::filesystem::path ProjectDescriptor::ResolveAssetRoot(const std::filesystem::path& projectRoot) const
    {
        const std::filesystem::path assetRel = AssetDirectory.empty() ? std::filesystem::path("Assets") : Utf8ToPath(AssetDirectory);
        if (assetRel.is_absolute()) return PlatformPath::Normalize(assetRel);
        return PlatformPath::Normalize(projectRoot / assetRel);
    }

    std::vector<ContentMountDesc> ProjectDescriptor::ResolveContentMounts(const std::filesystem::path& projectRoot) const
    {
        std::vector<ContentMountDesc> result;
        result.reserve(ContentMounts.size());
        for (const auto& entry : ContentMounts)
        {
            if (entry.Name.empty() || entry.Path.empty()) continue;

            std::filesystem::path mountPath = Utf8ToPath(entry.Path);
            if (mountPath.is_relative())
            {
                mountPath = projectRoot / mountPath;
            }

            ContentMountDesc desc;
            desc.Name = entry.Name;
            desc.RootPath = PlatformPath::Normalize(mountPath);
            desc.ReadOnly = entry.ReadOnly;
            desc.ShowUnderAssets = entry.ShowUnderAssets;
            result.push_back(std::move(desc));
        }
        return result;
    }

    std::vector<ResolvedProjectModule> ProjectDescriptor::ResolveModules(
        const std::filesystem::path& projectRoot) const
    {
        ProjectModuleBuildVariant variant{};

#if BAM_SHIPPING
        variant.Role = EProjectModuleRole::Shipping;
#elif BAM_EDITOR
        variant.Role = EProjectModuleRole::Editor;
#else
        variant.Role = EProjectModuleRole::Client;
#endif

#ifdef _DEBUG
        variant.Debug = true;
#endif

        return ResolveModules(projectRoot, variant);
    }

    std::vector<ResolvedProjectModule> ProjectDescriptor::ResolveModules(
        const std::filesystem::path& projectRoot, ProjectModuleBuildVariant variant) const
    {
        std::vector<ResolvedProjectModule> result;

        if (projectRoot.empty() || Modules.empty())
            return result;

        const char* roleName = nullptr;

        switch (variant.Role)
        {
        case EProjectModuleRole::Editor:
            roleName = "Editor";
            break;

        case EProjectModuleRole::Client:
            roleName = "Client";
            break;

        case EProjectModuleRole::Shipping:
            roleName = "Shipping";
            break;

        default:
            return result;
        }

        const char* configName = variant.Debug ? "Debug" : "Release";

        const auto normRoot = PlatformPath::Normalize(projectRoot);
        const auto cmakeSourceRoot = PlatformPath::Normalize(normRoot / "Source");

        const std::string& platformFolder = variant.Platform.empty() ? std::string("Win64") : variant.Platform;
        const std::string& moduleExt = variant.ModuleExtension.empty() ? std::string(".dll") : variant.ModuleExtension;

        const auto binariesDir = PlatformPath::Normalize(
            normRoot / "Binaries" / Utf8ToPath(platformFolder) / roleName / configName);

        const auto buildDir = PlatformPath::Normalize(
            normRoot / "Build" / roleName / configName);

        std::error_code ec;

        result.reserve(Modules.size());

        for (const auto& entry : Modules)
        {
            if (entry.Name.empty())
                continue;

            ResolvedProjectModule resolved;

            resolved.Name = entry.Name;
            resolved.Type = entry.Type.empty() ? std::string("Runtime") : entry.Type;
            resolved.RuntimeLibraries = entry.RuntimeLibraries;
            resolved.CMakeSourceRoot = cmakeSourceRoot;
            resolved.BuildDirectory = buildDir;

            const auto moduleSubDir = PlatformPath::Normalize(
                cmakeSourceRoot / Utf8ToPath(entry.Name));

            if (std::filesystem::is_directory(moduleSubDir, ec) ||
                !std::filesystem::is_directory(cmakeSourceRoot, ec))
            {
                resolved.SourceDirectory = moduleSubDir;
            }
            else
            {
                resolved.SourceDirectory = cmakeSourceRoot;
            }

            resolved.BinaryPath = PlatformPath::Normalize(
                binariesDir / (Utf8ToPath(entry.Name).wstring() + Utf8ToPath(moduleExt).wstring()));

            result.push_back(std::move(resolved));
        }

        return result;
    }

    std::optional<ResolvedProjectModule> ProjectDescriptor::ResolvePrimaryRuntimeModule(const std::filesystem::path& projectRoot) const
    {
        const auto resolved = ResolveModules(projectRoot);
        for (const auto& mod : resolved)
        {
            const std::string lowerType = ToLowerAscii(mod.Type);
            if (lowerType.empty() || lowerType == "runtime")
                return mod;
        }
        return std::nullopt;
    }

    bool ProjectDescriptor::LoadFromFile(const std::filesystem::path& filePath, ProjectDescriptor& outDescriptor,
        std::string* outError)
    {
        std::error_code ec;
        if (filePath.empty() || !std::filesystem::is_regular_file(filePath, ec))
        {
            ProjectDescriptorDetail::SetError(outError, "Project descriptor file does not exist.");
            return false;
        }

        std::ifstream ifs(filePath, std::ios::binary);
        if (!ifs.is_open())
        {
            ProjectDescriptorDetail::SetError(outError, "Failed to open project descriptor file.");
            return false;
        }

        std::ostringstream buffer;
        buffer << ifs.rdbuf();
        const std::string json = buffer.str();
        if (json.empty())
        {
            ProjectDescriptorDetail::SetError(outError, "Project descriptor file is empty.");
            return false;
        }

        ProjectDescriptorDetail::ProjectDescriptorLoadDto dto;
        const auto parseEc = glz::read<glz::opts{ .error_on_unknown_keys = false }>(dto, json);
        if (parseEc)
        {
            ProjectDescriptorDetail::SetError(outError, glz::format_error(parseEc, json));
            return false;
        }

        if (dto.SchemaVersion == 0 || dto.SchemaVersion > CurrentSchemaVersion)
        {
            ProjectDescriptorDetail::SetError(outError, "Unsupported project descriptor SchemaVersion.");
            return false;
        }

        ProjectDescriptor loaded;
        loaded.SchemaVersion = dto.SchemaVersion;
        loaded.ProjectName = dto.ProjectName.empty() ? Engine::Unicode::WideToUtf8(filePath.stem().wstring()) : std::move(dto.ProjectName);
        loaded.EngineVersion = dto.EngineVersion.empty() ? std::string(BAMEGINE_VERSION) : std::move(dto.EngineVersion);
        loaded.AssetDirectory = dto.AssetDirectory.empty() ? std::string("Assets") : std::move(dto.AssetDirectory);

        loaded.ContentMounts.reserve(dto.ContentMounts.size());
        for (auto& mountDto : dto.ContentMounts)
        {
            if (mountDto.Name.empty() || mountDto.Path.empty()) continue;
            ProjectMountEntry entry;
            entry.Name = std::move(mountDto.Name);
            entry.Path = std::move(mountDto.Path);
            entry.ReadOnly = mountDto.ReadOnly;
            entry.ShowUnderAssets = mountDto.ShowUnderAssets;
            loaded.ContentMounts.push_back(std::move(entry));
        }

        loaded.Modules.reserve(dto.Modules.size());
        for (auto& modDto : dto.Modules)
        {
            if (modDto.Name.empty()) continue;
            ProjectModuleDesc mod;
            mod.Name = std::move(modDto.Name);
            mod.Type = modDto.Type.empty() ? std::string("Runtime") : std::move(modDto.Type);
            mod.RuntimeLibraries = std::move(modDto.RuntimeLibraries);
            loaded.Modules.push_back(std::move(mod));
        }

        auto appendEnabledPlugin = [&](std::string pluginId)
        {
            if (pluginId.empty()) return;
            if (std::find(loaded.EnabledPlugins.begin(), loaded.EnabledPlugins.end(), pluginId) == loaded.EnabledPlugins.end())
                loaded.EnabledPlugins.push_back(std::move(pluginId));
        };
        for (auto& pluginId : dto.EnabledPlugins)
            appendEnabledPlugin(std::move(pluginId));
        for (auto& pluginId : dto.enabledPlugins)
            appendEnabledPlugin(std::move(pluginId));

        outDescriptor = std::move(loaded);
        return true;
    }

    bool ProjectDescriptor::SaveToFile(const std::filesystem::path& filePath, const ProjectDescriptor& descriptor,
        std::string* outError)
    {
        if (filePath.empty())
        {
            ProjectDescriptorDetail::SetError(outError, "Project descriptor output path is empty.");
            return false;
        }

        ProjectDescriptorDetail::ProjectDescriptorDto dto;
        dto.SchemaVersion = descriptor.SchemaVersion == 0 ? CurrentSchemaVersion : descriptor.SchemaVersion;
        dto.ProjectName = descriptor.ProjectName.empty() ? std::string("Untitled") : descriptor.ProjectName;
        dto.EngineVersion = descriptor.EngineVersion.empty() ? std::string(BAMEGINE_VERSION) : descriptor.EngineVersion;
        dto.AssetDirectory = descriptor.AssetDirectory.empty() ? std::string("Assets") : descriptor.AssetDirectory;

        dto.ContentMounts.reserve(descriptor.ContentMounts.size());
        for (const auto& entry : descriptor.ContentMounts)
        {
            ProjectDescriptorDetail::MountEntryDto mountDto;
            mountDto.Name = entry.Name;
            mountDto.Path = entry.Path;
            mountDto.ReadOnly = entry.ReadOnly;
            mountDto.ShowUnderAssets = entry.ShowUnderAssets;
            dto.ContentMounts.push_back(std::move(mountDto));
        }

        dto.Modules.reserve(descriptor.Modules.size());
        for (const auto& mod : descriptor.Modules)
        {
            ProjectDescriptorDetail::ModuleDescDto modDto;
            modDto.Name = mod.Name;
            modDto.Type = mod.Type.empty() ? std::string("Runtime") : mod.Type;
            modDto.RuntimeLibraries = mod.RuntimeLibraries;
            dto.Modules.push_back(std::move(modDto));
        }

        dto.EnabledPlugins.reserve(descriptor.EnabledPlugins.size());
        for (const auto& pluginId : descriptor.EnabledPlugins)
        {
            if (pluginId.empty()) continue;
            if (std::find(dto.EnabledPlugins.begin(), dto.EnabledPlugins.end(), pluginId) == dto.EnabledPlugins.end())
                dto.EnabledPlugins.push_back(pluginId);
        }

        std::string outJson;
        const auto writeEc = glz::write<glz::opts{ .prettify = true, .indentation_width = 4 }>(dto, outJson);
        if (writeEc)
        {
            ProjectDescriptorDetail::SetError(outError, "Failed to serialize project descriptor to JSON.");
            return false;
        }

        return ProjectDescriptorDetail::WriteUtf8File(filePath, outJson, outError);
    }

    std::filesystem::path ProjectDescriptor::FindProjectFile(const std::filesystem::path& directoryOrFile)
    {
        if (directoryOrFile.empty()) return {};

        std::error_code ec;
        if (std::filesystem::is_regular_file(directoryOrFile, ec))
        {
            if (ToLowerWStr(directoryOrFile.extension().wstring()) == L".bamproject")
                return PlatformPath::Normalize(directoryOrFile);
            return {};
        }

        if (!std::filesystem::is_directory(directoryOrFile, ec))
            return {};

        std::vector<std::filesystem::path> matches;
        for (const auto& entry : std::filesystem::directory_iterator(directoryOrFile, ec))
        {
            if (!entry.is_regular_file(ec)) continue;
            if (ToLowerWStr(entry.path().extension().wstring()) == L".bamproject")
            {
                matches.push_back(PlatformPath::Normalize(entry.path()));
            }
        }

        if (matches.empty()) return {};
        std::sort(matches.begin(), matches.end());
        return matches.front();
    }

    bool ProjectDescriptor::ScaffoldNewProject(const std::filesystem::path& projectDir, const std::string& projectName,
        std::filesystem::path* outProjectFile, std::string* outError, EProjectTemplate projectTemplate, bool createCppModule)
    {
        if (projectDir.empty())
        {
            ProjectDescriptorDetail::SetError(outError, "Target project directory is empty.");
            return false;
        }

        const std::string trimmedName = TrimAsciiCopy(projectName);
        if (!ProjectDescriptorDetail::IsValidProjectFileStem(trimmedName))
        {
            ProjectDescriptorDetail::SetError(outError, "Invalid project name.");
            return false;
        }

        const std::filesystem::path normDir = PlatformPath::Normalize(projectDir);
        const std::filesystem::path configDir = normDir / "Config";
        const std::filesystem::path assetsDir = normDir / "Assets";
        const std::filesystem::path scenesDir = assetsDir / "Scenes";
        const std::filesystem::path savedDir = normDir / "Saved";

        std::error_code ec;
        std::filesystem::create_directories(configDir, ec);
        if (ec)
        {
            ProjectDescriptorDetail::SetError(outError, "Failed to create Config directory: " + ec.message());
            return false;
        }
        std::filesystem::create_directories(scenesDir, ec);
        std::filesystem::create_directories(assetsDir / "Materials", ec);
        std::filesystem::create_directories(assetsDir / "Models", ec);
        std::filesystem::create_directories(assetsDir / "Textures", ec);
        std::filesystem::create_directories(savedDir, ec);
        if (ec)
        {
            ProjectDescriptorDetail::SetError(outError, "Failed to create project asset directories: " + ec.message());
            return false;
        }

        const std::string moduleName = createCppModule ? ProjectDescriptorDetail::BuildDefaultModuleName(trimmedName) : std::string{};

        // 1. Write <ProjectName>.bamproject
        ProjectDescriptor desc;
        desc.SchemaVersion = CurrentSchemaVersion;
        desc.ProjectName = trimmedName;
        desc.EngineVersion = BAMEGINE_VERSION;
        desc.AssetDirectory = "Assets";
        if (createCppModule)
            desc.Modules.push_back({ moduleName, "Runtime" });

        const std::filesystem::path bamProjectPath = PlatformPath::Normalize(normDir / (Utf8ToPath(trimmedName).wstring() + L".bamproject"));
        if (!SaveToFile(bamProjectPath, desc, outError))
        {
            return false;
        }

        // 2. Write Config/Project.json
        (void)projectTemplate;
        ProjectDescriptorDetail::DefaultProjectSettingsFileDto settingsFile;
        settingsFile.Settings.ProjectName = trimmedName;
        settingsFile.Settings.WindowTitle = trimmedName;
        settingsFile.Settings.AssetDirectory = "Assets";
        settingsFile.Settings.EngineResourceDirectory = "Engine/Resources";
        settingsFile.Settings.StartupScenePath = "Project://Scenes/Main.bamscene.json";
        settingsFile.Settings.RenderPipelineProfilePath = "Engine://RenderPipelines/Deferred.bamrenderpipeline.json";

        std::string settingsJson;
        const auto settingsEc = glz::write<glz::opts{ .prettify = true, .indentation_width = 4 }>(settingsFile, settingsJson);
        if (settingsEc)
        {
            ProjectDescriptorDetail::SetError(outError, "Failed to serialize default Config/Project.json.");
            return false;
        }

        if (!ProjectDescriptorDetail::WriteUtf8File(configDir / "Project.json", settingsJson, outError))
        {
            return false;
        }

        // 3. Write Assets/Scenes/Main.bamscene.json
        constexpr std::string_view kEmptySceneJson = "{\n    \"Scene\": {\n        \"Active\": true,\n        \"Entities\": [],\n        \"Name\": \"Main\",\n        \"ResourceReferences\": [],\n        \"Version\": 1\n    }\n}\n";
        if (!ProjectDescriptorDetail::WriteUtf8File(scenesDir / "Main.bamscene.json", kEmptySceneJson, outError))
        {
            return false;
        }

        // 4. Optional Phase 5 C++ module scaffolding (Source/CMakeLists.txt + Source/CMakeSettings.json + Source/<ModuleName>/...)
        if (createCppModule)
        {
            const std::filesystem::path sourceDir = normDir / "Source";
            const std::filesystem::path moduleDir = sourceDir / Utf8ToPath(moduleName);

            const std::string rootCMake =
                "cmake_minimum_required(VERSION 3.24)\n"
                "project(" + moduleName + "Project LANGUAGES CXX)\n"
                "set(CMAKE_CXX_STANDARD 23)\n"
                "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n\n"
                "if(NOT DEFINED BAMENGINE_ROOT OR BAMENGINE_ROOT STREQUAL \"\")\n"
                "    if(DEFINED ENV{BAMENGINE_ROOT} AND NOT \"$ENV{BAMENGINE_ROOT}\" STREQUAL \"\")\n"
                "        set(BAMENGINE_ROOT \"$ENV{BAMENGINE_ROOT}\")\n"
                "    else()\n"
                "        get_filename_component(_sibling_engine \"${CMAKE_CURRENT_SOURCE_DIR}/../../../BamEngine\" ABSOLUTE)\n"
                "        if(EXISTS \"${_sibling_engine}/Engine/CMake/BamEngineConfig.cmake\")\n"
                "            set(BAMENGINE_ROOT \"${_sibling_engine}\")\n"
                "        endif()\n"
                "    endif()\n"
                "endif()\n"
                "if(DEFINED BAMENGINE_ROOT AND NOT BAMENGINE_ROOT STREQUAL \"\")\n"
                "    file(TO_CMAKE_PATH \"${BAMENGINE_ROOT}\" BAMENGINE_ROOT)\n"
                "endif()\n\n"
                "find_package(BamEngine REQUIRED PATHS \"${BAMENGINE_ROOT}/Engine/CMake\")\n"
                "add_subdirectory(" + moduleName + ")\n\n"
                "option(BAM_HOTRELOAD_BUILD \"Set by BamEngine Editor during hot-reload builds\" OFF)\n"
                "option(BAM_BUILD_ENGINE_FIRST \"Build the BamEngine Engine target before the game module\" ON)\n"
                "if(BAM_BUILD_ENGINE_FIRST AND NOT BAM_HOTRELOAD_BUILD AND _bam_engine_editor AND EXISTS \"${BAMENGINE_BUILD_DIR}/CMakeCache.txt\")\n"
                "    add_custom_target(" + moduleName + "BuildEngine\n"
                "        COMMAND \"${CMAKE_COMMAND}\" --build \"${BAMENGINE_BUILD_DIR}\" --config \"$<CONFIG>\" --target Engine\n"
                "        COMMENT \"Building BamEngine Engine target first\"\n"
                "        VERBATIM)\n"
                "    add_dependencies(" + moduleName + " " + moduleName + "BuildEngine)\n"
                "endif()\n";

            if (!ProjectDescriptorDetail::WriteUtf8File(sourceDir / "CMakeLists.txt", rootCMake, outError))
                return false;

            const std::string cmakeSettings =
                "{\n"
                "  \"configurations\": [\n"
                "    {\n"
                "      \"name\": \"x64-Debug\",\n"
                "      \"generator\": \"Ninja\",\n"
                "      \"configurationType\": \"Debug\",\n"
                "      \"inheritEnvironments\": [ \"msvc_x64_x64\" ],\n"
                "      \"buildRoot\": \"${projectDir}\\\\out\\\\build\\\\${name}\",\n"
                "      \"installRoot\": \"${projectDir}\\\\out\\\\install\\\\${name}\",\n"
                "      \"cmakeCommandArgs\": \"\",\n"
                "      \"buildCommandArgs\": \"\",\n"
                "      \"ctestCommandArgs\": \"\"\n"
                "    },\n"
                "    {\n"
                "      \"name\": \"x64-Release\",\n"
                "      \"generator\": \"Ninja\",\n"
                "      \"configurationType\": \"Release\",\n"
                "      \"inheritEnvironments\": [ \"msvc_x64_x64\" ],\n"
                "      \"buildRoot\": \"${projectDir}\\\\out\\\\build\\\\${name}\",\n"
                "      \"installRoot\": \"${projectDir}\\\\out\\\\install\\\\${name}\",\n"
                "      \"cmakeCommandArgs\": \"\",\n"
                "      \"buildCommandArgs\": \"\",\n"
                "      \"ctestCommandArgs\": \"\"\n"
                "    }\n"
                "  ]\n"
                "}\n";

            if (!ProjectDescriptorDetail::WriteUtf8File(sourceDir / "CMakeSettings.json", cmakeSettings, outError))
                return false;

            // 이 폴더 아래 .h/.cpp는 자동으로 모이고, 리플렉션 어노테이션(CLASS/STRUCT/ENUM/PROPERTY/FUNCTION)이 있는 헤더는 생성 대상이 된다.
            const std::string moduleCMake =
                "# Sources and reflection headers under this folder are collected automatically (see bamengine_add_game_module).\n"
                "bamengine_add_game_module(" + moduleName + " \"${CMAKE_CURRENT_SOURCE_DIR}/../..\")\n\n"
                "if(MSVC)\n"
                "    target_compile_options(" + moduleName + " PRIVATE /MP)\n"
                "endif()\n";

            if (!ProjectDescriptorDetail::WriteUtf8File(moduleDir / "CMakeLists.txt", moduleCMake, outError))
                return false;

            const std::string moduleCpp =
                "#include \"ModuleInterface.h\"\n"
                "#include \"Logger.h\"\n\n"
                "class " + moduleName + " final : public Engine::IModule\n"
                "{\n"
                "public:\n"
                "    void OnLoad() override\n"
                "    {\n"
                "        BAM_LOG(Info, \"" + moduleName + "\", \"Lifecycle\", \"[" + moduleName + "] Loaded.\");\n"
                "    }\n\n"
                "    void OnUnload() override\n"
                "    {\n"
                "        BAM_LOG(Info, \"" + moduleName + "\", \"Lifecycle\", \"[" + moduleName + "] Unloaded.\");\n"
                "    }\n"
                "};\n\n"
                "IMPLEMENT_MODULE(" + moduleName + ")\n";

            if (!ProjectDescriptorDetail::WriteUtf8File(moduleDir / (Utf8ToPath(moduleName).wstring() + L".cpp"), moduleCpp, outError))
                return false;
        }

        // 5. Default .gitignore for clean version control
        constexpr std::string_view kDefaultGitIgnore =
            "# BamEngine local cache and runtime outputs\n"
            ".bam/\n"
            "Logs/\n"
            "Saved/\n"
            "Temp/\n\n"
            "# Build outputs\n"
            "Build/\n"
            "build/\n"
            "out/\n"
            "Source/out/\n"
            "Binaries/\n"
            "Intermediate/\n"
            "*.obj\n"
            "*.pdb\n"
            "*.ilk\n"
            "*.exp\n"
            "*.lib\n"
            "*.dll\n"
            "*.exe\n\n"
            "# IDE / OS\n"
            ".vs/\n"
            ".vscode/\n"
            ".idea/\n"
            "*.user\n"
            "*.suo\n"
            ".DS_Store\n"
            "Thumbs.db\n";
        if (!ProjectDescriptorDetail::WriteUtf8File(normDir / ".gitignore", kDefaultGitIgnore, outError))
        {
            return false;
        }

        // 6. Game-project AI context package (AGENTS.md, Docs/GameQuickReference.md, optional Config/engine-schema.json)
        if (!ProjectDescriptorDetail::WriteUtf8File(
                normDir / "AGENTS.md",
                ProjectDescriptorDetail::BuildGameProjectAgentsMd(trimmedName, moduleName),
                outError))
        {
            return false;
        }

        if (!ProjectDescriptorDetail::WriteUtf8File(
                normDir / "Docs" / "GameQuickReference.md",
                ProjectDescriptorDetail::BuildGameQuickReferenceMd(trimmedName, moduleName),
                outError))
        {
            return false;
        }

        const std::filesystem::path engineRoot = PlatformPath::GetEngineRoot();
        if (!engineRoot.empty())
        {
            const std::filesystem::path sourceSchema = engineRoot / "Config" / "engine-schema.json";
            std::error_code schemaEc;
            if (std::filesystem::is_regular_file(sourceSchema, schemaEc) && !schemaEc)
            {
                std::filesystem::copy_file(
                    sourceSchema,
                    configDir / "engine-schema.json",
                    std::filesystem::copy_options::overwrite_existing,
                    schemaEc);
                if (schemaEc)
                {
                    ProjectDescriptorDetail::SetError(outError, "Failed to copy engine-schema.json: " + schemaEc.message());
                    return false;
                }
            }
        }

        if (outProjectFile) *outProjectFile = bamProjectPath;
        return true;
    }
}
