#include "GameTemplateService.h"
#include "ComponentPresetService.h"
#include "EditorLayoutPreset.h"
#include "PhysicsComponent.h"
#include "ProjectDescriptor.h"
#include "ReflectionRegistry.h"
#include "RenderComponents.h"
#include "Scene.h"
#include "WorldComponents.h"

#include <archive/JsonArchive.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>

namespace
{
    struct SceneDeleter { void operator()(Engine::Scene* scene) const { if (scene) scene->Release(); } };
    using ScenePtr = std::unique_ptr<Engine::Scene, SceneDeleter>;

    void Check(bool condition, const char* message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    struct ScopedTempDir
    {
        std::filesystem::path Path;
        ScopedTempDir()
        {
            Path = std::filesystem::temp_directory_path() / L"BamEngine_GameTemplateCheck";
            std::error_code ec;
            std::filesystem::remove_all(Path, ec);
            std::filesystem::create_directories(Path, ec);
        }
        ~ScopedTempDir()
        {
            std::error_code ec;
            std::filesystem::remove_all(Path, ec);
        }
    };

    ScenePtr LoadSceneFromJsonFile(const std::filesystem::path& scenePath)
    {
        std::ifstream ifs(scenePath, std::ios::binary);
        Check(ifs.is_open(), "Failed to open generated Main.bamscene.json");
        const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        archive::JsonArchive ar;
        Check(bool(ar.Parse(text)), "Failed to parse generated Main.bamscene.json");
        Engine::Scene* raw = nullptr;
        Check(bool(Engine::Scene::CreateFromArchive(ar, raw)) && raw != nullptr,
            "Failed to reconstruct Scene from generated Main.bamscene.json");
        return ScenePtr(raw);
    }

    void TestValidationAndDiagnostics(const std::filesystem::path& tempDir)
    {
        // 1. Catalog & manifest checks
        const auto templates = Editor::GameTemplateService::GetBuiltinTemplates();
        Check(templates.size() == 4, "Expected 4 builtin game templates");
        for (const auto& tpl : templates)
            Check(bool(Editor::GameTemplateService::ValidateManifest(tpl)), "Builtin template manifest must be valid");

        // Incompatible engine version diagnosis (41-V01)
        Editor::GameTemplateManifest futureManifest = templates.front();
        futureManifest.MinEngineVersion = "99.0.0";
        Check(Editor::GameTemplateService::ValidateManifest(futureManifest).Code ==
            Editor::EGameTemplateError::IncompatibleEngineVersion,
            "Future MinEngineVersion must be diagnosed as IncompatibleEngineVersion");

        // Invalid startup scene URI diagnosis (41-V01)
        Editor::GameTemplateManifest badUriManifest = templates.front();
        badUriManifest.StartupSceneUri = "C:/Hardcoded/Main.bamscene.json";
        Check(Editor::GameTemplateService::ValidateManifest(badUriManifest).Code ==
            Editor::EGameTemplateError::MissingDependency,
            "Non-Project:// StartupSceneUri must be rejected");

        // Invalid / reserved names (41-V01)
        Check(Editor::GameTemplateService::ValidateDestination(tempDir / L"Empty", "").Code ==
            Editor::EGameTemplateError::InvalidProjectName, "Empty name must be rejected");
        Check(Editor::GameTemplateService::ValidateDestination(tempDir / L"CON", "CON").Code ==
            Editor::EGameTemplateError::InvalidProjectName, "Windows reserved name CON must be rejected");
        Check(Editor::GameTemplateService::ValidateDestination(tempDir / L"Bad", "../Escape").Code ==
            Editor::EGameTemplateError::InvalidProjectName, "Path traversal name must be rejected");

        // Existing non-empty directory rejection without touching existing content (41-V01)
        const std::filesystem::path occupiedDir = tempDir / L"ExistingProject";
        std::filesystem::create_directories(occupiedDir);
        const std::filesystem::path sentinelFile = occupiedDir / L"keep.txt";
        {
            std::ofstream out(sentinelFile, std::ios::binary);
            out << "do-not-clobber";
        }
        Editor::GameTemplateCreateOptions occupiedOpts;
        occupiedOpts.TargetDirectory = occupiedDir;
        occupiedOpts.ProjectName = "ExistingProject";
        occupiedOpts.TemplateEnum = Engine::EProjectTemplate::Default3D;
        const auto occupiedRes = Editor::GameTemplateService::CreateProjectFromTemplate(occupiedOpts);
        Check(occupiedRes.Code == Editor::EGameTemplateError::DirectoryAlreadyExists,
            "Existing non-empty directory must be rejected");
        Check(std::filesystem::exists(sentinelFile), "Existing directory contents must remain intact");

        // Absolute path detector (41-V03)
        Check(Editor::GameTemplateService::ContainsAuthorAbsolutePath("path=C:/Users/dev/file.txt"),
            "Should detect Windows drive absolute path");
        Check(Editor::GameTemplateService::ContainsAuthorAbsolutePath("path=/Users/dev/file.txt"),
            "Should detect macOS /Users/ absolute path");
        Check(!Editor::GameTemplateService::ContainsAuthorAbsolutePath("Project://Scenes/Main.bamscene.json"),
            "Virtual Project:// URI must not be flagged as absolute machine path");
        Check(!Editor::GameTemplateService::ContainsAuthorAbsolutePath("Engine://RenderPipelines/Deferred.bamrenderpipeline.json"),
            "Virtual Engine:// URI must not be flagged as absolute machine path");
    }

    void TestKoreanPathAndTemplates(const std::filesystem::path& tempDir)
    {
        // 1. Korean + spaces path with ThirdPerson 3D + C++ Module (41-V01, 41-V02, 41-V03, 41-V04)
        const std::filesystem::path koreanParent = tempDir / L"한글 프로젝트 폴더";
        Editor::GameTemplateCreateOptions tpOpts;
        tpOpts.TargetDirectory = koreanParent / L"내 3D 게임";
        tpOpts.ProjectName = "내 3D 게임";
        tpOpts.TemplateEnum = Engine::EProjectTemplate::Default3D;
        tpOpts.CreateCppModule = true;

        const auto tpRes = Editor::GameTemplateService::CreateProjectFromTemplate(tpOpts);
        Check(bool(tpRes), "ThirdPerson3D creation on Korean/space path failed");
        Check(std::filesystem::exists(tpRes.ProjectFilePath), ".bamproject must exist");
        Check(std::filesystem::exists(tpRes.ProjectRoot / L"Config" / L"InputActions.json"),
            "Starter InputActions.json must exist for 3D template");
        Check(std::filesystem::exists(tpRes.ProjectRoot / L"Config" / L"TemplateManifest.json"),
            "TemplateManifest.json snapshot must exist");

        Engine::ProjectDescriptor tpDesc;
        Check(Engine::ProjectDescriptor::LoadFromFile(tpRes.ProjectFilePath, tpDesc),
            "Generated .bamproject must load cleanly");
        Check(tpDesc.Modules.size() == 1, "C++ module entry must be registered in .bamproject");
        const std::filesystem::path tpModuleDir =
            tpRes.ProjectRoot / L"Source" / Engine::Utf8ToPath(tpDesc.Modules.front().Name);
        Check(std::filesystem::exists(tpModuleDir / L"ThirdPersonSettings.h"),
            "ThirdPersonSettings.h sample header must exist");

        // Reload starter 3D scene and inspect real entities
        const ScenePtr tpScene = LoadSceneFromJsonFile(tpRes.ProjectRoot / L"Assets" / L"Scenes" / L"Main.bamscene.json");
        const auto& tpWorld = tpScene->GetRegistry();
        Check(!tpWorld.view<Engine::CameraComponent>().empty(), "3D starter scene must have CameraComponent");
        Check(!tpWorld.view<Engine::LightComponent>().empty(), "3D starter scene must have LightComponent");
        Check(!tpWorld.view<Engine::SkyAtmosphereComponent>().empty(), "3D starter scene must have SkyAtmosphereComponent");
        Check(!tpWorld.view<Engine::CharacterControllerComponent>().empty(), "3D starter scene must have KCC player");

        // Verify generated starter preset loads cleanly via FP-34 ComponentPresetService
        Editor::ComponentPresetAsset starterPreset;
        Check(bool(Editor::ComponentPresetService::LoadPresetFile(
            tpRes.ProjectRoot / L"Assets" / L"Presets" / L"StarterDirectionalLight.bampreset.json", starterPreset)),
            "Generated starter light preset must load via ComponentPresetService");
        Check(starterPreset.TargetType == "Engine::LightComponent", "Starter preset TargetType must be LightComponent");

        std::cout << "[GameTemplateCheck] third_person_3d: " << tpRes.DurationMs << " ms, "
                  << tpRes.TotalBytesWritten << " bytes\n";

        // 2. 2D Platformer template
        Editor::GameTemplateCreateOptions p2dOpts;
        p2dOpts.TargetDirectory = tempDir / L"Platformer2D Sample";
        p2dOpts.ProjectName = "Platformer2D Sample";
        p2dOpts.TemplateEnum = Engine::EProjectTemplate::Default2D;
        p2dOpts.CreateCppModule = true;
        const auto p2dRes = Editor::GameTemplateService::CreateProjectFromTemplate(p2dOpts);
        Check(bool(p2dRes), "Platformer2D template creation failed");
        const ScenePtr p2dScene = LoadSceneFromJsonFile(p2dRes.ProjectRoot / L"Assets" / L"Scenes" / L"Main.bamscene.json");
        const auto& p2dWorld = p2dScene->GetRegistry();
        bool foundOrtho = false;
        for (const auto entity : p2dWorld.view<Engine::CameraComponent>())
        {
            if (p2dWorld.get<Engine::CameraComponent>(entity).CameraType == Engine::ECameraType::Orthographic)
                foundOrtho = true;
        }
        Check(foundOrtho, "2D template must contain an Orthographic camera");
        Check(!p2dWorld.view<Engine::RigidBody2DComponent>().empty(), "2D template must contain RigidBody2DComponent");
        Check(!p2dWorld.view<Engine::Collider2DComponent>().empty(), "2D template must contain Collider2DComponent");
        std::cout << "[GameTemplateCheck] platformer_2d: " << p2dRes.DurationMs << " ms, "
                  << p2dRes.TotalBytesWritten << " bytes\n";

        // 3. FirstPerson 3D template
        Editor::GameTemplateCreateOptions fpsOpts;
        fpsOpts.TargetDirectory = tempDir / L"FPSArena";
        fpsOpts.ProjectName = "FPSArena";
        fpsOpts.TemplateEnum = Engine::EProjectTemplate::FirstPerson3D;
        fpsOpts.CreateCppModule = true;
        const auto fpsRes = Editor::GameTemplateService::CreateProjectFromTemplate(fpsOpts);
        Check(bool(fpsRes), "FirstPerson3D template creation failed");
        const ScenePtr fpsScene = LoadSceneFromJsonFile(fpsRes.ProjectRoot / L"Assets" / L"Scenes" / L"Main.bamscene.json");
        const auto& fpsWorld = fpsScene->GetRegistry();
        Check(fpsWorld.view<Engine::LightComponent>().size() >= 2, "FPS template must contain sun + fill lights");
        Check(!fpsWorld.view<Engine::CharacterControllerComponent>().empty(), "FPS template must contain KCC player");
        std::cout << "[GameTemplateCheck] first_person_3d: " << fpsRes.DurationMs << " ms, "
                  << fpsRes.TotalBytesWritten << " bytes\n";

        // 4. Empty template & independence check (41-V03)
        Editor::GameTemplateCreateOptions emptyOpts;
        emptyOpts.TargetDirectory = tempDir / L"BlankProject";
        emptyOpts.ProjectName = "BlankProject";
        emptyOpts.TemplateEnum = Engine::EProjectTemplate::Empty;
        const auto emptyRes = Editor::GameTemplateService::CreateProjectFromTemplate(emptyOpts);
        Check(bool(emptyRes), "Empty template creation failed");
        std::cout << "[GameTemplateCheck] empty: " << emptyRes.DurationMs << " ms, "
                  << emptyRes.TotalBytesWritten << " bytes\n";

        // Verify default layout preset selection matches generated project templates
        Check(Editor::EditorLayoutPresets::GetAll().size() == 4, "Expected 4 builtin editor layout presets");
        Check(Editor::EditorLayoutPresets::ResolveForProjectRoot(tpRes.ProjectRoot) == Editor::EEditorLayoutPreset::Default,
            "3D template project should resolve to Default layout preset");
        Check(Editor::EditorLayoutPresets::ResolveForProjectRoot(p2dRes.ProjectRoot) == Editor::EEditorLayoutPreset::TwoD,
            "2D template project should resolve to TwoD layout preset");
        Check(Editor::EditorLayoutPresets::IsPanelOpenInPreset(Editor::EEditorLayoutPreset::Default, L"Scene View"),
            "Default layout must open Scene View");
        Check(!Editor::EditorLayoutPresets::IsPanelOpenInPreset(Editor::EEditorLayoutPreset::Default, L"Terrain Editor"),
            "Default layout must keep specialized Terrain Editor closed");
        Check(Editor::EditorLayoutPresets::IsPanelOpenInPreset(Editor::EEditorLayoutPreset::TwoD, L"Tile Palette"),
            "TwoD layout must open Tile Palette");
        Check(Editor::EditorLayoutPresets::IsPanelOpenInPreset(Editor::EEditorLayoutPreset::ScriptingGraph, L"Graph"),
            "ScriptingGraph layout must open Graph panel");

        // Confirm zero leftover .bamstage_* directories
        for (const auto& entry : std::filesystem::directory_iterator(tempDir))
        {
            const std::wstring name = entry.path().filename().wstring();
            Check(name.find(L".bamstage_") == std::wstring::npos, "Staging directory must not remain after publish");
        }

        // Modify first project scene and verify a second project created from the same template is unaffected (41-V03)
        {
            std::ofstream mutate(tpRes.ProjectRoot / L"Assets" / L"Scenes" / L"Main.bamscene.json", std::ios::app);
            mutate << "\n";
        }
        Editor::GameTemplateCreateOptions tpOpts2;
        tpOpts2.TargetDirectory = tempDir / L"IndependentCopy3D";
        tpOpts2.ProjectName = "IndependentCopy3D";
        tpOpts2.TemplateEnum = Engine::EProjectTemplate::Default3D;
        const auto tpRes2 = Editor::GameTemplateService::CreateProjectFromTemplate(tpOpts2);
        Check(bool(tpRes2), "Second independent 3D template project failed");
        const ScenePtr tpScene2 = LoadSceneFromJsonFile(tpRes2.ProjectRoot / L"Assets" / L"Scenes" / L"Main.bamscene.json");
        Check(!tpScene2->GetRegistry().view<Engine::CameraComponent>().empty(),
            "Independent copy must remain clean and loadable");
    }
}

int main()
{
    try
    {
        Check(Engine::ReflectionRegistry::Create() != nullptr, "ReflectionRegistry init failed");
        ScopedTempDir tempDir;
        TestValidationAndDiagnostics(tempDir.Path);
        TestKoreanPathAndTemplates(tempDir.Path);
        Engine::ReflectionRegistry::Destroy();
        std::cout << "[GameTemplateCheck] All FP-41 game template tests passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "[GameTemplateCheck] FAILED: " << error.what() << '\n';
        Engine::ReflectionRegistry::Destroy();
        return 1;
    }
}
