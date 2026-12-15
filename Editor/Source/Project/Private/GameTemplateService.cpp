#include "GameTemplateService.h"

#include "ComponentPresetService.h"
#include "Entity.h"
#include "InputActionSettings.h"
#include "PhysicsComponent.h"
#include "PlatformPath.h"
#include "ReflectionRegistry.h"
#include "RenderComponents.h"
#include "Scene.h"
#include "TransformSystem.h"
#include "WorldComponents.h"

#include <archive/JsonArchive.h>
#include <reflection_archive/ReflectionArchiveAdapter.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <fstream>
#include <memory>
#include <sstream>
#include <utility>

namespace Editor
{
    namespace
    {
        struct SceneDeleter { void operator()(Engine::Scene* scene) const { if (scene) scene->Release(); } };
        using ScenePtr = std::unique_ptr<Engine::Scene, SceneDeleter>;

        struct ScopedReflectionGuard
        {
            bool CreatedHere = false;
            ScopedReflectionGuard()
            {
                if (!Engine::ReflectionRegistry::IsCreated())
                    CreatedHere = (Engine::ReflectionRegistry::Create() != nullptr);
            }
            ~ScopedReflectionGuard()
            {
                if (CreatedHere)
                    Engine::ReflectionRegistry::Destroy();
            }
        };

        std::string TrimWhitespace(std::string_view input)
        {
            std::size_t first = 0;
            while (first < input.size() && std::isspace(static_cast<unsigned char>(input[first])))
                ++first;
            std::size_t last = input.size();
            while (last > first && std::isspace(static_cast<unsigned char>(input[last - 1])))
                --last;
            return std::string(input.substr(first, last - first));
        }

        std::string ToUpperAscii(std::string_view input)
        {
            std::string out;
            out.reserve(input.size());
            for (const unsigned char ch : input)
                out.push_back(static_cast<char>(std::toupper(ch)));
            return out;
        }

        bool IsReservedWindowsName(std::string_view name)
        {
            std::string stem = TrimWhitespace(name);
            while (!stem.empty() && (stem.back() == '.' || stem.back() == ' '))
                stem.pop_back();
            if (const std::size_t dot = stem.find('.'); dot != std::string::npos)
                stem.resize(dot);

            const std::string upper = ToUpperAscii(stem);
            static constexpr std::string_view kReserved[] = {
                "CON", "PRN", "AUX", "NUL",
                "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
                "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"
            };
            for (const std::string_view reserved : kReserved)
            {
                if (upper == reserved)
                    return true;
            }
            return false;
        }

        bool IsValidProjectNameStem(std::string_view name)
        {
            if (name.empty() || name.size() > 120)
                return false;
            if (name == "." || name == ".." || name.find("..") != std::string_view::npos)
                return false;
            if (name.back() == '.' || name.back() == ' ')
                return false;

            constexpr std::string_view kIllegal = "<>:\"/\\|?*";
            for (const unsigned char ch : name)
            {
                if (ch < 0x20 || kIllegal.find(static_cast<char>(ch)) != std::string_view::npos)
                    return false;
            }
            return !IsReservedWindowsName(name);
        }

        bool ParseSemVer(std::string_view version, std::array<int, 3>& out)
        {
            out = { 0, 0, 0 };
            if (version.empty())
                return false;

            std::size_t part = 0;
            std::size_t pos = 0;
            while (pos < version.size() && part < 3)
            {
                if (!std::isdigit(static_cast<unsigned char>(version[pos])))
                    return false;
                int value = 0;
                while (pos < version.size() && std::isdigit(static_cast<unsigned char>(version[pos])))
                {
                    value = value * 10 + (version[pos] - '0');
                    ++pos;
                }
                out[part++] = value;
                if (pos < version.size())
                {
                    if (version[pos] == '.')
                        ++pos;
                    else if (version[pos] == '-' || version[pos] == '+')
                        break;
                    else
                        return false;
                }
            }
            return part >= 2;
        }

        bool IsEngineVersionAtLeast(std::string_view currentVersion, std::string_view requiredMinVersion)
        {
            std::array<int, 3> cur{};
            std::array<int, 3> req{};
            if (!ParseSemVer(currentVersion, cur) || !ParseSemVer(requiredMinVersion, req))
                return false;
            return cur >= req;
        }

        bool WriteUtf8File(const std::filesystem::path& filePath, std::string_view content, std::string& outError)
        {
            std::error_code ec;
            if (filePath.has_parent_path())
                std::filesystem::create_directories(filePath.parent_path(), ec);

            std::ofstream ofs(filePath, std::ios::binary | std::ios::trunc);
            if (!ofs.is_open())
            {
                outError = "Failed to open file for writing.";
                return false;
            }
            ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
            if (!ofs.good())
            {
                outError = "Failed while writing file.";
                return false;
            }
            return true;
        }

        bool ReadUtf8File(const std::filesystem::path& filePath, std::string& outContent)
        {
            std::ifstream ifs(filePath, std::ios::binary);
            if (!ifs.is_open())
                return false;
            outContent.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            return true;
        }

        Engine::Entity& CreateNamedEntity(Engine::Scene& scene, const std::wstring& name,
            const Engine::vec3& pos = Engine::vec3(0.0f), const Engine::vec3& eulerDeg = Engine::vec3(0.0f),
            const Engine::vec3& scale = Engine::vec3(1.0f))
        {
            auto& entity = scene.CreateEntity();
            auto& world = scene.GetRegistry();
            const entt::entity handle = entity.GetEntityHandle();

            if (auto* nameComp = world.try_get<Engine::NameComponent>(handle))
                nameComp->name = name;
            else
                world.emplace<Engine::NameComponent>(handle, name);

            auto& transform = world.get_or_emplace<Engine::TransformComponent>(handle);
            transform.position = pos;
            transform.scale = scale;
            static_cast<void>(transform.SetEulerRotation(eulerDeg));
            world.get_or_emplace<Engine::WorldTransformComponent>(handle);
            world.get_or_emplace<Engine::HierarchyComponent>(handle);
            return entity;
        }

        bool BuildTemplateSceneJson(Engine::EProjectTemplate templateEnum, std::string& outSceneJson,
            ComponentPresetAsset* outSampleLightPreset, std::string& outError)
        {
            if (templateEnum == Engine::EProjectTemplate::Empty)
                return true;

            ScopedReflectionGuard reflectionGuard;
            if (!Engine::ReflectionRegistry::IsCreated())
            {
                outError = "ReflectionRegistry could not be initialized for starter scene generation.";
                return false;
            }

            ScenePtr scene(Engine::Scene::Create());
            if (!scene)
            {
                outError = "Failed to allocate starter Scene.";
                return false;
            }
            scene->SetName(L"Main");

            auto& world = scene->GetRegistry();
            entt::entity sampleLightHandle = entt::null;

            if (templateEnum == Engine::EProjectTemplate::Default3D)
            {
                auto& cameraEntity = CreateNamedEntity(*scene, L"MainCamera", { 0.0f, 3.5f, -7.5f }, { -18.0f, 0.0f, 0.0f });
                auto& cam = world.emplace<Engine::CameraComponent>(cameraEntity.GetEntityHandle());
                cam.CameraType = Engine::ECameraType::Perspective;
                cam.FOV = 60.0f;
                cam.NearPlane = 0.1f;
                cam.FarPlane = 500.0f;

                auto& sunEntity = CreateNamedEntity(*scene, L"DirectionalLight", { 0.0f, 10.0f, 0.0f }, { -45.0f, 35.0f, 0.0f });
                sampleLightHandle = sunEntity.GetEntityHandle();
                auto& sun = world.emplace<Engine::LightComponent>(sampleLightHandle);
                sun.LightType = Engine::ELightType::Directional;
                sun.Color = Engine::vec3(1.0f, 0.96f, 0.90f);
                sun.Intensity = 2.5f;

                auto& skyEntity = CreateNamedEntity(*scene, L"SkyAtmosphere");
                world.emplace<Engine::SkyAtmosphereComponent>(skyEntity.GetEntityHandle());

                auto& groundEntity = CreateNamedEntity(*scene, L"Ground", { 0.0f, -0.5f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 24.0f, 1.0f, 24.0f });
                world.emplace<Engine::ColliderComponent>(groundEntity.GetEntityHandle());

                auto& playerEntity = CreateNamedEntity(*scene, L"Player", { 0.0f, 0.0f, 0.0f });
                auto& kcc = world.emplace<Engine::CharacterControllerComponent>(playerEntity.GetEntityHandle());
                kcc.WalkSpeed = 5.0f;
                kcc.RunSpeed = 8.5f;
                kcc.JumpForce = 7.5f;
            }
            else if (templateEnum == Engine::EProjectTemplate::Default2D)
            {
                auto& cameraEntity = CreateNamedEntity(*scene, L"MainCamera2D", { 0.0f, 1.0f, -10.0f });
                auto& cam = world.emplace<Engine::CameraComponent>(cameraEntity.GetEntityHandle());
                cam.CameraType = Engine::ECameraType::Orthographic;
                cam.OrthographicSize = 7.0f;
                cam.NearPlane = 0.1f;
                cam.FarPlane = 100.0f;

                auto& lightEntity = CreateNamedEntity(*scene, L"GlobalLight2D", { 0.0f, 5.0f, -5.0f });
                sampleLightHandle = lightEntity.GetEntityHandle();
                auto& light = world.emplace<Engine::LightComponent>(sampleLightHandle);
                light.LightType = Engine::ELightType::Directional;
                light.Intensity = 1.5f;

                auto& groundEntity = CreateNamedEntity(*scene, L"GroundPlatform", { 0.0f, -3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 18.0f, 1.0f, 1.0f });
                world.emplace<Engine::Collider2DComponent>(groundEntity.GetEntityHandle());

                auto& ledgeEntity = CreateNamedEntity(*scene, L"ElevatedPlatform", { 4.5f, -0.5f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 5.0f, 0.6f, 1.0f });
                world.emplace<Engine::Collider2DComponent>(ledgeEntity.GetEntityHandle());

                auto& playerEntity = CreateNamedEntity(*scene, L"Player2D", { 0.0f, 0.0f, 0.0f });
                auto& rb2d = world.emplace<Engine::RigidBody2DComponent>(playerEntity.GetEntityHandle());
                rb2d.BodyType = Engine::ERigidBodyType::Dynamic;
                rb2d.FreezeRotation = true;
                world.emplace<Engine::Collider2DComponent>(playerEntity.GetEntityHandle());
            }
            else if (templateEnum == Engine::EProjectTemplate::FirstPerson3D)
            {
                auto& playerEntity = CreateNamedEntity(*scene, L"FirstPersonPlayer", { 0.0f, 0.0f, -4.0f });
                auto& kcc = world.emplace<Engine::CharacterControllerComponent>(playerEntity.GetEntityHandle());
                kcc.Height = 1.8f;
                kcc.WalkSpeed = 5.5f;
                kcc.RunSpeed = 9.0f;

                auto& cameraEntity = CreateNamedEntity(*scene, L"FirstPersonCamera", { 0.0f, 1.65f, -4.0f });
                auto& cam = world.emplace<Engine::CameraComponent>(cameraEntity.GetEntityHandle());
                cam.CameraType = Engine::ECameraType::Perspective;
                cam.FOV = 75.0f;
                cam.NearPlane = 0.05f;
                cam.FarPlane = 500.0f;

                auto& sunEntity = CreateNamedEntity(*scene, L"SunLight", { 0.0f, 12.0f, 0.0f }, { -50.0f, 25.0f, 0.0f });
                sampleLightHandle = sunEntity.GetEntityHandle();
                auto& sun = world.emplace<Engine::LightComponent>(sampleLightHandle);
                sun.LightType = Engine::ELightType::Directional;
                sun.Color = Engine::vec3(1.0f, 0.98f, 0.94f);
                sun.Intensity = 2.8f;

                auto& fillEntity = CreateNamedEntity(*scene, L"FillPointLight", { 3.0f, 3.0f, 2.0f });
                auto& fill = world.emplace<Engine::LightComponent>(fillEntity.GetEntityHandle());
                fill.LightType = Engine::ELightType::Point;
                fill.Color = Engine::vec3(0.75f, 0.88f, 1.0f);
                fill.Intensity = 2.0f;
                fill.Range = 18.0f;

                auto& skyEntity = CreateNamedEntity(*scene, L"SkyAtmosphere");
                world.emplace<Engine::SkyAtmosphereComponent>(skyEntity.GetEntityHandle());

                auto& floorEntity = CreateNamedEntity(*scene, L"ArenaFloor", { 0.0f, -0.5f, 0.0f }, { 0.0f, 0.0f, 0.0f }, { 30.0f, 1.0f, 30.0f });
                world.emplace<Engine::ColliderComponent>(floorEntity.GetEntityHandle());

                auto& targetEntity = CreateNamedEntity(*scene, L"TargetProp", { 0.0f, 1.0f, 6.0f });
                world.emplace<Engine::ColliderComponent>(targetEntity.GetEntityHandle());
            }

            static_cast<void>(Engine::TransformSystem::UpdateHierarchy(world));

            archive::JsonArchive sceneArchive;
            const auto writeRes = scene->WriteArchive(sceneArchive);
            if (!writeRes)
            {
                outError = "Failed to serialize starter scene archive.";
                return false;
            }
            if (!sceneArchive.ToJson(outSceneJson))
            {
                outError = "Failed to encode starter scene JSON.";
                return false;
            }

            if (outSampleLightPreset != nullptr && sampleLightHandle != entt::null)
            {
                if (const auto* lightEntry = Engine::ReflectionRegistry::Get().FindComponent("Engine::LightComponent"))
                {
                    ComponentPresetAsset preset;
                    if (ComponentPresetService::CaptureFromComponent(world, sampleLightHandle, *lightEntry, preset))
                    {
                        preset.Description = "Starter lighting preset generated by BamEngine Game Template.";
                        *outSampleLightPreset = std::move(preset);
                    }
                }
            }

            return true;
        }

        std::string BuildStarterInputActionsJson(Engine::EProjectTemplate templateEnum)
        {
            Engine::InputActionSettings settings;
            Engine::InputActionMap gameplayMap;
            gameplayMap.Id = "Gameplay";

            const auto addAction = [&](const char* id, const char* key)
            {
                gameplayMap.Actions.push_back({ id, "Button" });
                gameplayMap.Bindings.push_back({ id, key });
            };

            if (templateEnum == Engine::EProjectTemplate::Default2D)
            {
                addAction("MoveLeft", "A");
                addAction("MoveRight", "D");
                addAction("Jump", "Space");
                addAction("Interact", "E");
            }
            else if (templateEnum == Engine::EProjectTemplate::FirstPerson3D)
            {
                addAction("MoveForward", "W");
                addAction("MoveBackward", "S");
                addAction("MoveLeft", "A");
                addAction("MoveRight", "D");
                addAction("Jump", "Space");
                addAction("Sprint", "LeftShift");
                addAction("PrimaryAction", "MouseLeft");
                addAction("Interact", "E");
            }
            else
            {
                addAction("MoveForward", "W");
                addAction("MoveBackward", "S");
                addAction("MoveLeft", "A");
                addAction("MoveRight", "D");
                addAction("Jump", "Space");
                addAction("Sprint", "LeftShift");
                addAction("Interact", "E");
            }

            settings.Maps.push_back(std::move(gameplayMap));

            ScopedReflectionGuard reflectionGuard;
            if (Engine::ReflectionRegistry::IsCreated())
            {
                const auto& reg = Engine::ReflectionRegistry::Get().GetRegistry();
                if (const auto* typeInfo = reg.FindType<Engine::InputActionSettings>())
                {
                    archive::JsonArchive ar;
                    if (archive_reflection::WriteObject(ar, "Settings", *typeInfo,
                            reflection::ObjectView::From(settings), &reg))
                    {
                        std::string json;
                        if (ar.ToJson(json))
                            return json;
                    }
                }
            }
            return "{\n    \"Settings\": {\n        \"Maps\": []\n    }\n}\n";
        }

        std::string BuildTemplateManifestSnapshotJson(const GameTemplateManifest& manifest, const std::string& projectName)
        {
            archive::JsonArchive ar;
            static_cast<void>(ar.Write("SchemaVersion", std::uint32_t{ 1 }));
            static_cast<void>(ar.Write("TemplateId", manifest.Id));
            static_cast<void>(ar.Write("ProjectName", projectName));
            static_cast<void>(ar.Write("EngineVersion", std::string(BAMEGINE_VERSION)));
            static_cast<void>(ar.Write("MinEngineVersion", manifest.MinEngineVersion));
            static_cast<void>(ar.Write("StartupScene", manifest.StartupSceneUri));
            static_cast<void>(ar.Write("License", manifest.LicenseId));
            static_cast<void>(ar.WriteArray("Tags", manifest.Tags));

            std::string json;
            static_cast<void>(ar.ToJson(json));
            return json;
        }

        bool WriteTemplateCppSampleFiles(const std::filesystem::path& moduleDir, const std::string& moduleName,
            Engine::EProjectTemplate templateEnum, std::string& outError)
        {
            if (templateEnum == Engine::EProjectTemplate::Empty)
                return true;

            std::string sampleStructName = "ThirdPersonSettings";
            std::string sampleFields =
                "    PROPERTY(EDITABLE)\n"
                "    float MoveSpeed = 5.0f;\n\n"
                "    PROPERTY(EDITABLE)\n"
                "    float SprintMultiplier = 1.6f;\n\n"
                "    PROPERTY(EDITABLE)\n"
                "    float JumpSpeed = 7.5f;\n";

            if (templateEnum == Engine::EProjectTemplate::Default2D)
            {
                sampleStructName = "PlatformerSettings";
                sampleFields =
                    "    PROPERTY(EDITABLE)\n"
                    "    float HorizontalSpeed = 6.0f;\n\n"
                    "    PROPERTY(EDITABLE)\n"
                    "    float JumpImpulse = 9.0f;\n\n"
                    "    PROPERTY(EDITABLE)\n"
                    "    float CoyoteTimeSeconds = 0.12f;\n";
            }
            else if (templateEnum == Engine::EProjectTemplate::FirstPerson3D)
            {
                sampleStructName = "FirstPersonSettings";
                sampleFields =
                    "    PROPERTY(EDITABLE)\n"
                    "    float MoveSpeed = 5.5f;\n\n"
                    "    PROPERTY(EDITABLE)\n"
                    "    float LookSensitivity = 0.15f;\n\n"
                    "    PROPERTY(EDITABLE)\n"
                    "    float FieldOfView = 75.0f;\n";
            }

            const std::string headerContent =
                "#pragma once\n\n"
                "#include <reflection/Annotations.h>\n\n"
                "namespace " + moduleName + "Namespace\n"
                "{\n"
                "    STRUCT(COMPONENT)\n"
                "    struct " + sampleStructName + "\n"
                "    {\n"
                "        REFLECT_BODY()\n\n"
                + sampleFields +
                "    };\n"
                "}\n";

            const std::string cppContent =
                "#include \"" + sampleStructName + ".h\"\n"
                "#include \"ModuleInterface.h\"\n"
                "#include \"Logger.h\"\n\n"
                "class " + moduleName + " final : public Engine::IModule\n"
                "{\n"
                "public:\n"
                "    void OnLoad() override\n"
                "    {\n"
                "        BAM_LOG(Info, \"" + moduleName + "\", \"Lifecycle\", \"[" + moduleName + "] Starter template module loaded.\");\n"
                "    }\n\n"
                "    void OnUnload() override\n"
                "    {\n"
                "        BAM_LOG(Info, \"" + moduleName + "\", \"Lifecycle\", \"[" + moduleName + "] Starter template module unloaded.\");\n"
                "    }\n"
                "};\n\n"
                "IMPLEMENT_MODULE(" + moduleName + ")\n";

            if (!WriteUtf8File(moduleDir / (Engine::Utf8ToPath(sampleStructName).wstring() + L".h"), headerContent, outError))
                return false;
            return WriteUtf8File(moduleDir / (Engine::Utf8ToPath(moduleName).wstring() + L".cpp"), cppContent, outError);
        }

        std::uint64_t ComputeDirectorySizeBytes(const std::filesystem::path& dir)
        {
            std::uint64_t total = 0;
            std::error_code ec;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec))
            {
                if (ec) break;
                if (entry.is_regular_file(ec) && !ec)
                    total += entry.file_size(ec);
            }
            return total;
        }

        bool VerifyNoAuthorAbsolutePathsInTree(const std::filesystem::path& dir, std::string& outOffendingFile)
        {
            std::error_code ec;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec))
            {
                if (ec) return false;
                if (!entry.is_regular_file(ec) || ec)
                    continue;
                std::string text;
                if (!ReadUtf8File(entry.path(), text))
                    continue;
                if (GameTemplateService::ContainsAuthorAbsolutePath(text))
                {
                    outOffendingFile = Engine::Unicode::WideToUtf8(entry.path().filename().wstring());
                    return false;
                }
            }
            return true;
        }
    }

    std::span<const GameTemplateManifest> GameTemplateService::GetBuiltinTemplates()
    {
        static const std::vector<GameTemplateManifest> s_Templates = {
            {
                "empty",
                Engine::EProjectTemplate::Empty,
                "ProjectHub.TemplateEmpty",
                "ProjectHub.TemplateEmptyDesc",
                "ProjectHub.CategoryCore",
                BAMEGINE_VERSION,
                "Project://Scenes/Main.bamscene.json",
                "MIT",
                { "Blank", "Minimal" },
                false
            },
            {
                "third_person_3d",
                Engine::EProjectTemplate::Default3D,
                "ProjectHub.Template3D",
                "ProjectHub.Template3DDesc",
                "ProjectHub.Category3D",
                BAMEGINE_VERSION,
                "Project://Scenes/Main.bamscene.json",
                "MIT",
                { "3D", "KCC", "Camera", "Sky", "Preset" },
                true
            },
            {
                "platformer_2d",
                Engine::EProjectTemplate::Default2D,
                "ProjectHub.Template2D",
                "ProjectHub.Template2DDesc",
                "ProjectHub.Category2D",
                BAMEGINE_VERSION,
                "Project://Scenes/Main.bamscene.json",
                "MIT",
                { "2D", "Ortho", "Physics2D" },
                true
            },
            {
                "first_person_3d",
                Engine::EProjectTemplate::FirstPerson3D,
                "ProjectHub.TemplateFPS",
                "ProjectHub.TemplateFPSDesc",
                "ProjectHub.Category3D",
                BAMEGINE_VERSION,
                "Project://Scenes/Main.bamscene.json",
                "MIT",
                { "3D", "FPS", "KCC", "Lighting" },
                true
            }
        };
        return s_Templates;
    }

    const GameTemplateManifest* GameTemplateService::FindTemplate(std::string_view id)
    {
        for (const auto& item : GetBuiltinTemplates())
        {
            if (item.Id == id)
                return &item;
        }
        return nullptr;
    }

    const GameTemplateManifest* GameTemplateService::FindTemplate(Engine::EProjectTemplate templateEnum)
    {
        for (const auto& item : GetBuiltinTemplates())
        {
            if (item.TemplateEnum == templateEnum)
                return &item;
        }
        return nullptr;
    }

    GameTemplateCreateResult GameTemplateService::ValidateManifest(const GameTemplateManifest& manifest)
    {
        if (manifest.Id.empty())
            return { EGameTemplateError::MissingDependency, "Template manifest ID is empty." };
        if (manifest.StartupSceneUri.empty() || !manifest.StartupSceneUri.starts_with("Project://"))
            return { EGameTemplateError::MissingDependency, "Template StartupSceneUri must use Project:// virtual path." };
        if (manifest.MinEngineVersion.empty())
            return { EGameTemplateError::IncompatibleEngineVersion, "Template MinEngineVersion is missing." };
        if (!IsEngineVersionAtLeast(BAMEGINE_VERSION, manifest.MinEngineVersion))
        {
            return { EGameTemplateError::IncompatibleEngineVersion,
                "Template requires engine version " + manifest.MinEngineVersion +
                    " or newer (current: " + std::string(BAMEGINE_VERSION) + ")." };
        }
        return {};
    }

    GameTemplateCreateResult GameTemplateService::ValidateDestination(
        const std::filesystem::path& targetDirectory, std::string_view projectName, bool rejectExistingNonEmpty)
    {
        const std::string trimmedName = TrimWhitespace(projectName);
        if (!IsValidProjectNameStem(trimmedName))
            return { EGameTemplateError::InvalidProjectName, "Project name contains invalid or reserved characters." };

        if (targetDirectory.empty())
            return { EGameTemplateError::InvalidTargetDirectory, "Target project directory is empty." };

        std::error_code ec;
        if (std::filesystem::exists(targetDirectory, ec))
        {
            if (!std::filesystem::is_directory(targetDirectory, ec))
                return { EGameTemplateError::DirectoryAlreadyExists, "A file already exists at the target project path." };

            if (rejectExistingNonEmpty && !std::filesystem::is_empty(targetDirectory, ec))
            {
                return { EGameTemplateError::DirectoryAlreadyExists,
                    "Target directory already exists and is not empty." };
            }
        }
        return {};
    }

    bool GameTemplateService::ContainsAuthorAbsolutePath(std::string_view content)
    {
        // Detect Windows drive-letter paths (e.g., C:/ or I:\) and POSIX home/user roots (/Users/, /home/).
        for (std::size_t i = 0; i + 2 < content.size(); ++i)
        {
            const unsigned char c0 = static_cast<unsigned char>(content[i]);
            if (std::isalpha(c0) && content[i + 1] == ':' && (content[i + 2] == '/' || content[i + 2] == '\\'))
            {
                // Ignore URI schemes like Project:// or Engine:// (preceded by letters).
                const bool precededByAlpha = (i > 0 && std::isalpha(static_cast<unsigned char>(content[i - 1])));
                if (!precededByAlpha)
                    return true;
            }
        }
        if (content.find("/Users/") != std::string_view::npos ||
            content.find("/home/") != std::string_view::npos ||
            content.find("\\\\?\\") != std::string_view::npos)
        {
            return true;
        }
        return false;
    }

    GameTemplateCreateResult GameTemplateService::CreateProjectFromTemplate(const GameTemplateCreateOptions& options)
    {
        const auto startTime = std::chrono::steady_clock::now();
        GameTemplateCreateResult result;

        const GameTemplateManifest* manifest = !options.TemplateId.empty()
            ? FindTemplate(options.TemplateId)
            : FindTemplate(options.TemplateEnum);
        if (manifest == nullptr)
        {
            result.Code = EGameTemplateError::UnknownTemplate;
            result.ErrorMessage = "Unknown project template.";
            return result;
        }
        result.TemplateId = manifest->Id;

        if (const auto manifestValid = ValidateManifest(*manifest); !manifestValid)
            return manifestValid;

        if (const auto destValid = ValidateDestination(
                options.TargetDirectory, options.ProjectName, options.RejectExistingNonEmptyDirectory); !destValid)
        {
            return destValid;
        }

        const std::string trimmedName = TrimWhitespace(options.ProjectName);
        const std::filesystem::path normTarget = Engine::PlatformPath::Normalize(options.TargetDirectory);
        const std::filesystem::path parentDir = normTarget.parent_path();

        std::error_code ec;
        if (!parentDir.empty())
        {
            std::filesystem::create_directories(parentDir, ec);
            if (ec)
            {
                result.Code = EGameTemplateError::InvalidTargetDirectory;
                result.ErrorMessage = "Could not create parent directory: " + ec.message();
                return result;
            }
        }

        // 스테이징 폴더에서 모든 파일을 조립한 뒤 검증 후 최종 경로로 원자적으로 게시한다.
        const auto uniqueTick = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path stagingDir = parentDir /
            (normTarget.filename().wstring() + L".bamstage_" + std::to_wstring(uniqueTick));

        struct StagingCleanup
        {
            std::filesystem::path Dir;
            bool Active = true;
            ~StagingCleanup()
            {
                if (Active && !Dir.empty())
                {
                    std::error_code rmEc;
                    std::filesystem::remove_all(Dir, rmEc);
                }
            }
        } cleanup{ stagingDir, true };

        std::filesystem::path stagedProjectFile;
        std::string scaffoldError;
        if (!Engine::ProjectDescriptor::ScaffoldNewProject(
                stagingDir, trimmedName, &stagedProjectFile, &scaffoldError, manifest->TemplateEnum, options.CreateCppModule))
        {
            result.Code = EGameTemplateError::StagingFailed;
            result.ErrorMessage = scaffoldError.empty() ? "Failed to scaffold project files in staging directory." : scaffoldError;
            return result;
        }

        // 1) 장르별 시작 씬 및 샘플 라이트 프리셋 생성
        std::string sceneJson;
        ComponentPresetAsset sampleLightPreset;
        std::string sceneError;
        if (!BuildTemplateSceneJson(manifest->TemplateEnum, sceneJson, &sampleLightPreset, sceneError))
        {
            result.Code = EGameTemplateError::SerializationFailed;
            result.ErrorMessage = sceneError;
            return result;
        }
        if (!sceneJson.empty())
        {
            if (!WriteUtf8File(stagingDir / L"Assets" / L"Scenes" / L"Main.bamscene.json", sceneJson, sceneError))
            {
                result.Code = EGameTemplateError::StagingFailed;
                result.ErrorMessage = sceneError;
                return result;
            }
        }
        if (!sampleLightPreset.TargetType.empty())
        {
            const std::filesystem::path presetFile =
                stagingDir / L"Assets" / L"Presets" / L"StarterDirectionalLight.bampreset.json";
            static_cast<void>(ComponentPresetService::SavePresetFile(presetFile, sampleLightPreset));
        }

        // 2) 장르별 입력 액션 설정 (Empty 제외)
        if (manifest->TemplateEnum != Engine::EProjectTemplate::Empty)
        {
            const std::string inputJson = BuildStarterInputActionsJson(manifest->TemplateEnum);
            std::string inputError;
            if (!WriteUtf8File(stagingDir / L"Config" / L"InputActions.json", inputJson, inputError))
            {
                result.Code = EGameTemplateError::StagingFailed;
                result.ErrorMessage = inputError;
                return result;
            }
        }

        // 3) 템플릿 출처·라이선스 매니페스트 스냅샷 기록 (라이브 링크 없음, 사후 변경 비전파)
        {
            const std::string manifestJson = BuildTemplateManifestSnapshotJson(*manifest, trimmedName);
            std::string manifestError;
            if (!WriteUtf8File(stagingDir / L"Config" / L"TemplateManifest.json", manifestJson, manifestError))
            {
                result.Code = EGameTemplateError::StagingFailed;
                result.ErrorMessage = manifestError;
                return result;
            }
        }

        // 4) 선택적 C++ 게임 모듈 샘플 보강 (장르별 리플렉션 샘플 컴포넌트 + IModule)
        if (options.CreateCppModule && manifest->TemplateEnum != Engine::EProjectTemplate::Empty)
        {
            Engine::ProjectDescriptor stagedDesc;
            if (Engine::ProjectDescriptor::LoadFromFile(stagedProjectFile, stagedDesc) && !stagedDesc.Modules.empty())
            {
                const std::string& moduleName = stagedDesc.Modules.front().Name;
                const std::filesystem::path moduleDir = stagingDir / L"Source" / Engine::Utf8ToPath(moduleName);
                std::string cppError;
                if (!WriteTemplateCppSampleFiles(moduleDir, moduleName, manifest->TemplateEnum, cppError))
                {
                    result.Code = EGameTemplateError::StagingFailed;
                    result.ErrorMessage = cppError;
                    return result;
                }
            }
        }

        // 5) 작성자 머신 절대 경로 혼입 검사 (41-V03)
        std::string offendingFile;
        if (!VerifyNoAuthorAbsolutePathsInTree(stagingDir, offendingFile))
        {
            result.Code = EGameTemplateError::AbsolutePathDetected;
            result.ErrorMessage = "Generated template file contains an absolute machine path: " + offendingFile;
            return result;
        }

        // 6) 빈 기존 대상 폴더가 있었다면 제거 후 원자적 이름 변경으로 게시
        if (std::filesystem::exists(normTarget, ec))
        {
            if (options.RejectExistingNonEmptyDirectory && !std::filesystem::is_empty(normTarget, ec))
            {
                result.Code = EGameTemplateError::DirectoryAlreadyExists;
                result.ErrorMessage = "Target directory became non-empty before publish.";
                return result;
            }
            std::filesystem::remove(normTarget, ec);
        }

        std::filesystem::rename(stagingDir, normTarget, ec);
        if (ec)
        {
            result.Code = EGameTemplateError::PublishFailed;
            result.ErrorMessage = "Failed to publish staged project directory: " + ec.message();
            return result;
        }
        cleanup.Active = false;

        const auto endTime = std::chrono::steady_clock::now();
        result.Code = EGameTemplateError::None;
        result.ProjectRoot = normTarget;
        result.ProjectFilePath = Engine::PlatformPath::Normalize(
            normTarget / (Engine::Utf8ToPath(trimmedName).wstring() + L".bamproject"));
        result.DurationMs = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(endTime - startTime).count());
        result.TotalBytesWritten = ComputeDirectorySizeBytes(normTarget);
        return result;
    }
}
