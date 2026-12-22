#include "RuntimePluginInterface.h"
#include "RuntimePluginManifest.h"
#include "RuntimePluginManager.h"
#include "ProjectDescriptor.h"
#include "ReflectionRegistry.h"
#include "RuntimeSystemRegistry.h"
#include "LocalizationCatalogRegistry.h"
#include "Scene.h"
#include "Entity.h"
#include "UnknownComponentsComponent.h"
#include "WorldComponents.h"

#include <archive/JsonArchive.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace
{
    int Fail(const std::string& message)
    {
        std::cerr << "[RuntimePluginSdkCheck] FAIL: " << message << std::endl;
        return 1;
    }

    bool WriteTextFile(const std::filesystem::path& path, const std::string& content)
    {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open())
            return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        return ofs.good();
    }

    struct TempDirGuard
    {
        std::filesystem::path Path;
        ~TempDirGuard()
        {
            std::error_code ec;
            if (!Path.empty())
                std::filesystem::remove_all(Path, ec);
        }
    };

    bool CheckManifestParsingAndSecurity(const std::filesystem::path& tempRoot)
    {
        // 1. Runtime / Editor / Both 다중 모듈 파싱 확인
        const std::string validJson = R"({
            "manifestVersion": 1,
            "id": "com.bam.multi_env",
            "name": "Multi Env Plugin",
            "version": "1.2.3",
            "contentRoot": "Content",
            "modules": [
                {
                    "id": "MultiRuntime",
                    "environment": "Runtime",
                    "apiVersion": 1,
                    "sdkCompatibility": "",
                    "binary": "Binaries/MultiRuntime.dll"
                },
                {
                    "id": "MultiEditor",
                    "environment": "Editor",
                    "apiVersion": 1,
                    "sdkCompatibility": "",
                    "binary": "Binaries/MultiEditor.dll"
                },
                {
                    "id": "MultiBoth",
                    "environment": "Both",
                    "apiVersion": 1,
                    "sdkCompatibility": "",
                    "binary": "Binaries/MultiBoth.dll"
                }
            ]
        })";

        Engine::RuntimePluginManifest manifest;
        std::string err;
        if (!Engine::RuntimePluginManifest::ParseJson(validJson, tempRoot / "MultiEnv", manifest, &err))
            return false;

        if (manifest.Id != "com.bam.multi_env" || manifest.Modules.size() != 3)
            return false;
        if (!manifest.HasRuntimeModules() || !manifest.HasEditorModules())
            return false;
        if (manifest.FindRuntimeModules().size() != 2) // Runtime + Both
            return false;

        // 2. 경로 탈출("../evil.dll") 거부 확인
        const std::string traversalJson = R"({
            "manifestVersion": 1,
            "id": "com.bam.evil",
            "modules": [
                {
                    "id": "EvilMod",
                    "environment": "Runtime",
                    "apiVersion": 1,
                    "binary": "../evil.dll"
                }
            ]
        })";

        Engine::RuntimePluginManifest badManifest;
        if (Engine::RuntimePluginManifest::ParseJson(traversalJson, tempRoot / "Evil", badManifest, &err))
            return false;

        // 3. 미지원 environment 거부 확인
        const std::string badEnvJson = R"({
            "manifestVersion": 1,
            "id": "com.bam.bad_env",
            "modules": [
                {
                    "id": "BadEnvMod",
                    "environment": "ServerOnly",
                    "apiVersion": 1,
                    "binary": "Binaries/Mod.dll"
                }
            ]
        })";
        if (Engine::RuntimePluginManifest::ParseJson(badEnvJson, tempRoot / "BadEnv", badManifest, &err))
            return false;

        return true;
    }

    bool CheckProjectDescriptorEnabledPlugins(const std::filesystem::path& tempRoot)
    {
        // 1. EnabledPlugins 저장/로드 왕복 확인
        Engine::ProjectDescriptor desc;
        desc.ProjectName = "PluginTestProject";
        desc.EnabledPlugins = { "com.bam.test.runtime_plugin", "com.bam.avatar" };

        const auto projFile = tempRoot / "PluginTestProject.bamproject";
        std::string err;
        if (!Engine::ProjectDescriptor::SaveToFile(projFile, desc, &err))
            return false;

        Engine::ProjectDescriptor loaded;
        if (!Engine::ProjectDescriptor::LoadFromFile(projFile, loaded, &err))
            return false;

        if (loaded.EnabledPlugins.size() != 2 ||
            loaded.EnabledPlugins[0] != "com.bam.test.runtime_plugin" ||
            loaded.EnabledPlugins[1] != "com.bam.avatar")
            return false;

        // 2. 기존 .bamproject (EnabledPlugins 없음) 하위 호환 + camelCase enabledPlugins 호환
        const auto legacyFile = tempRoot / "Legacy.bamproject";
        if (!WriteTextFile(legacyFile, R"({ "SchemaVersion": 1, "ProjectName": "Legacy" })"))
            return false;
        Engine::ProjectDescriptor legacyLoaded;
        if (!Engine::ProjectDescriptor::LoadFromFile(legacyFile, legacyLoaded, &err))
            return false;
        if (!legacyLoaded.EnabledPlugins.empty())
            return false;

        const auto camelFile = tempRoot / "Camel.bamproject";
        if (!WriteTextFile(camelFile, R"({ "SchemaVersion": 1, "ProjectName": "Camel", "enabledPlugins": ["com.bam.camel"] })"))
            return false;
        Engine::ProjectDescriptor camelLoaded;
        if (!Engine::ProjectDescriptor::LoadFromFile(camelFile, camelLoaded, &err))
            return false;
        if (camelLoaded.EnabledPlugins.size() != 1 || camelLoaded.EnabledPlugins[0] != "com.bam.camel")
            return false;

        return true;
    }

    bool CheckDynamicDllLifecycleAndUnknownComponentRoundTrip(
        const std::filesystem::path& tempRoot,
        const std::filesystem::path& fixtureDllPath)
    {
        const auto projectRoot = tempRoot / "SampleProject";
        const auto pluginDir = projectRoot / "Plugins" / "com.bam.test.runtime_plugin";
        const auto stagedDll = pluginDir / "Binaries" / fixtureDllPath.filename();

        std::error_code ec;
        std::filesystem::create_directories(stagedDll.parent_path(), ec);
        std::filesystem::copy_file(fixtureDllPath, stagedDll, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec)
            return false;

        const std::string binaryRel = "Binaries/" + fixtureDllPath.filename().string();

        // 1. 잘못된 SDK 호환성 토큰은 로드 전 거부되어야 한다
        const std::string badSdkManifestJson = std::string(R"({
            "manifestVersion": 1,
            "id": "com.bam.test.bad_sdk",
            "name": "Bad SDK Plugin",
            "version": "1.0.0",
            "modules": [
                {
                    "id": "BadSdkRuntime",
                    "environment": "Runtime",
                    "apiVersion": 1,
                    "sdkCompatibility": "bam-runtime-plugin-v1-incompatible-token",
                    "binary": ")") + binaryRel + R"("
                }
            ]
        })";
        Engine::RuntimePluginManifest badSdkManifest;
        std::string err;
        if (!Engine::RuntimePluginManifest::ParseJson(badSdkManifestJson, pluginDir, badSdkManifest, &err))
            return false;
        if (Engine::RuntimePluginManager::Get().LoadPlugin(badSdkManifest, projectRoot, &err))
            return false;

        // 2. 정상 매니페스트(Both 환경 포함) 작성 후 LoadEnabledPlugins로 동적 DLL 로드
        const std::string goodManifestJson = std::string(R"({
            "manifestVersion": 1,
            "id": "com.bam.test.runtime_plugin",
            "name": "Test Runtime Plugin",
            "version": "1.0.0",
            "modules": [
                {
                    "id": "TestRuntimeModule",
                    "environment": "Both",
                    "apiVersion": 1,
                    "sdkCompatibility": ")") + Engine::RuntimePluginSdkCompatibility + R"(",
                    "binary": ")" + binaryRel + R"("
                }
            ]
        })";
        if (!WriteTextFile(pluginDir / "plugin.json", goodManifestJson))
            return false;

        auto& pluginManager = Engine::RuntimePluginManager::Get();
        const auto summary = pluginManager.LoadEnabledPlugins(projectRoot, { "com.bam.test.runtime_plugin" });
        if (summary.LoadedPluginIds.size() != 1 || !summary.FailedPluginErrors.empty() || !summary.MissingPluginIds.empty())
            return false;
        if (!pluginManager.IsPluginLoaded("com.bam.test.runtime_plugin"))
            return false;

        // 3. 플러그인이 등록한 컴포넌트/시스템/번역 카탈로그가 모두 활성화되었는지 검증
        auto& reflReg = Engine::ReflectionRegistry::Get();
        const auto* compEntry = reflReg.FindComponent("TestPlugin::SamplePluginComponent");
        if (compEntry == nullptr || compEntry->Owner != "com.bam.test.runtime_plugin")
            return false;
        if (!Engine::RuntimeSystemRegistry::IsRegistered("TestPlugin::SampleRuntimeSystem"))
            return false;
        if (!Engine::LocalizationCatalogRegistry::IsRegistered(L"Plugin://TestPlugin/Localization/ko.json"))
            return false;

        // 4. 플러그인 컴포넌트를 가진 엔티티를 씬에 구성하고 JSON으로 직렬화
        struct ScopedScene
        {
            Engine::Scene* Ptr = nullptr;
            ~ScopedScene() { Engine::Safe_Release(Ptr); }
        };

        ScopedScene scene1{ Engine::Scene::Create() };
        if (!scene1.Ptr)
            return false;
        scene1.Ptr->SetName(L"PluginRoundTripScene");

        auto entity1 = scene1.Ptr->CreateEntity();
        if (!compEntry->TryAdd(scene1.Ptr->GetRegistry(), entity1.GetEntityHandle()))
            return false;

        // 리플렉션 프로퍼티로 커스텀 값 설정
        auto objView = compEntry->Edit(scene1.Ptr->GetRegistry(), entity1.GetEntityHandle());
        if (!objView.IsValid())
            return false;
        if (const auto* propLabel = compEntry->ReflectionType->FindProperty("Label"))
            (void)propLabel->WriteTo<std::string>(objView, std::string("DragonSword"));
        if (const auto* propPower = compEntry->ReflectionType->FindProperty("Power"))
            (void)propPower->WriteTo<Engine::int32>(objView, 9001);

        archive::JsonArchive writer1;
        if (!scene1.Ptr->WriteArchive(writer1))
            return false;
        std::string sceneJson1;
        if (!writer1.Encode(sceneJson1))
            return false;
        if (sceneJson1.find("TestPlugin::SamplePluginComponent") == std::string::npos ||
            sceneJson1.find("DragonSword") == std::string::npos ||
            sceneJson1.find("9001") == std::string::npos)
            return false;

        // 5. 플러그인 DLL 안전 언로드 -> 월드 스토리지·리플렉션·시스템·번역 카탈로그 일괄 정리 검증
        if (!pluginManager.UnloadPlugin("com.bam.test.runtime_plugin", &scene1.Ptr->GetRegistry()))
            return false;
        if (pluginManager.IsPluginLoaded("com.bam.test.runtime_plugin"))
            return false;
        if (reflReg.FindComponent("TestPlugin::SamplePluginComponent") != nullptr)
            return false;
        if (Engine::RuntimeSystemRegistry::IsRegistered("TestPlugin::SampleRuntimeSystem"))
            return false;
        if (Engine::LocalizationCatalogRegistry::IsRegistered(L"Plugin://TestPlugin/Localization/ko.json"))
            return false;

        // 6. 플러그인이 언로드된 상태에서 씬을 열 때 Unknown Component가 경고와 함께 무손실 보존되는지 검증
        archive::JsonArchive reader2;
        if (!reader2.Decode(sceneJson1))
            return false;
        ScopedScene scene2{};
        if (!Engine::Scene::CreateFromArchive(reader2, scene2.Ptr) || !scene2.Ptr)
            return false;

        auto& world2 = scene2.Ptr->GetRegistry();
        auto unknownView = world2.view<Engine::UnknownComponentsComponent>();
        std::size_t unknownEntityCount = 0;
        for (auto entityHandle : unknownView)
        {
            ++unknownEntityCount;
            const auto& unknown = unknownView.get<Engine::UnknownComponentsComponent>(entityHandle);
            if (unknown.Components.size() != 1)
                return false;
            if (unknown.Components[0].Type != "TestPlugin::SamplePluginComponent")
                return false;
            if (unknown.Components[0].RawDataJson.find("DragonSword") == std::string::npos ||
                unknown.Components[0].RawDataJson.find("9001") == std::string::npos)
                return false;
        }
        if (unknownEntityCount != 1)
            return false;

        // 7. Unknown Component를 품은 씬을 재저장해도 데이터가 무손실 유지되는지 검증
        archive::JsonArchive writer2;
        if (!scene2.Ptr->WriteArchive(writer2))
            return false;
        std::string sceneJson2;
        if (!writer2.Encode(sceneJson2))
            return false;
        if (sceneJson2.find("TestPlugin::SamplePluginComponent") == std::string::npos ||
            sceneJson2.find("DragonSword") == std::string::npos ||
            sceneJson2.find("9001") == std::string::npos)
            return false;

        // 8. 플러그인 DLL을 다시 로드한 뒤 재저장된 JSON을 읽으면 원래 컴포넌트로 완벽 복원되는지 검증
        const auto reloadSummary = pluginManager.LoadEnabledPlugins(projectRoot, { "com.bam.test.runtime_plugin" });
        if (reloadSummary.LoadedPluginIds.size() != 1)
            return false;

        const auto* reloadedEntry = reflReg.FindComponent("TestPlugin::SamplePluginComponent");
        if (reloadedEntry == nullptr)
            return false;

        archive::JsonArchive reader3;
        if (!reader3.Decode(sceneJson2))
            return false;
        ScopedScene scene3{};
        if (!Engine::Scene::CreateFromArchive(reader3, scene3.Ptr) || !scene3.Ptr)
            return false;

        auto& world3 = scene3.Ptr->GetRegistry();
        if (!world3.view<Engine::UnknownComponentsComponent>().empty())
            return false;

        bool foundRestored = false;
        for (auto entityHandle : world3.view<Engine::IDComponent>())
        {
            if (!reloadedEntry->Has(world3, entityHandle))
                continue;
            const auto view = reloadedEntry->View(world3, entityHandle);
            const auto* propLabel = reloadedEntry->ReflectionType->FindProperty("Label");
            const auto* propPower = reloadedEntry->ReflectionType->FindProperty("Power");
            const auto* labelVal = propLabel ? propLabel->ReadFrom<std::string>(view) : nullptr;
            const auto* powerVal = propPower ? propPower->ReadFrom<Engine::int32>(view) : nullptr;
            if (labelVal && *labelVal == "DragonSword" && powerVal && *powerVal == 9001)
                foundRestored = true;
        }

        pluginManager.UnloadAllPlugins(&world3);
        return foundRestored;
    }
}

int main(int argc, char** argv)
{
    struct ReflectionScope
    {
        ~ReflectionScope()
        {
            Engine::RuntimePluginManager::Get().UnloadAllPlugins(nullptr);
            Engine::ReflectionRegistry::Destroy();
        }
    } reflectionScope;

    if (Engine::ReflectionRegistry::Create() == nullptr)
        return Fail("Failed to initialize ReflectionRegistry.");

    TempDirGuard temp{ std::filesystem::temp_directory_path() / "bamengine_runtime_plugin_sdk_check" };
    std::error_code ec;
    std::filesystem::remove_all(temp.Path, ec);
    std::filesystem::create_directories(temp.Path, ec);

    if (!CheckManifestParsingAndSecurity(temp.Path))
        return Fail("Manifest multi-environment parsing or path traversal security check failed.");

    if (!CheckProjectDescriptorEnabledPlugins(temp.Path))
        return Fail("ProjectDescriptor EnabledPlugins round-trip or legacy compatibility check failed.");

    std::filesystem::path fixtureDll;
    if (argc >= 2 && argv[1] != nullptr && argv[1][0] != '\0')
        fixtureDll = argv[1];
    else
        fixtureDll = std::filesystem::current_path() / "RuntimePluginTestFixture.dll";

    if (!std::filesystem::is_regular_file(fixtureDll, ec))
        return Fail("RuntimePluginTestFixture DLL not found at: " + fixtureDll.string());

    if (!CheckDynamicDllLifecycleAndUnknownComponentRoundTrip(temp.Path, fixtureDll))
        return Fail("Dynamic runtime plugin DLL lifecycle or Unknown Component lossless round-trip check failed.");

    std::cout << "[RuntimePluginSdkCheck] PASS: manifest, EnabledPlugins, dynamic DLL ABI/unload, and Unknown Component round-trip verified." << std::endl;
    return 0;
}
