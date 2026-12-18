#include "Engine_Includes.h"
#include "ClientCliOptions.h"
#include "ClientGameRuntime.h"
#include "ReflectionRegistry.h"
#include "RuntimeSettingsManager.h"
#include "TextureReadbackPng.h"

#include <filesystem>
#include <initializer_list>
#include <iostream>

namespace
{
    bool Check(bool passed, const char* message)
    {
        if (!passed)
            std::cerr << message << '\n';
        return passed;
    }
}

int main()
{
    namespace fs = std::filesystem;
    using Engine::EResult;
    using Engine::ReflectionRegistry;
    using Engine::RuntimeSettingsManager;

    const auto projectA = fs::absolute("ClientStartupCheck-MissingProject-A");
    const auto projectB = fs::absolute("ClientStartupCheck-MissingProject-B");
    if (!Check(!fs::exists(projectA) && !fs::exists(projectB), "The test project paths must be absent."))
        return 1;

    {
        Client::ClientGameRuntime client;
        client.Free();
        client.Free();
        if (!Check(!ReflectionRegistry::IsCreated() && !RuntimeSettingsManager::IsCreated(),
                "Free before LoadProject must leave startup services absent."))
            return 1;

        for (const auto& project : { projectA, projectB })
        {
            if (!Check(client.LoadProject(project) == EResult::Success, "LoadProject must accept a missing config."))
                return 1;
            if (!Check(ReflectionRegistry::IsCreated() && RuntimeSettingsManager::IsCreated(),
                    "LoadProject must prepare both startup services."))
                return 1;
            if (!Check(client.GetRuntimeSettingsPath() == project / "Config" / "RuntimeSettings.json",
                    "LoadProject must bind the requested project."))
                return 1;

            client.Free();
            client.Free();
            if (!Check(!ReflectionRegistry::IsCreated() && !RuntimeSettingsManager::IsCreated(),
                    "Repeated early Free must release services created by the client."))
                return 1;
        }
    }

    auto* reflection = ReflectionRegistry::Create();
    auto* settings = RuntimeSettingsManager::Create();
    if (!Check(reflection && settings, "Could not prepare externally owned startup services."))
        return 1;

    {
        Client::ClientGameRuntime client;
        client.Free();
        client.Free();
        if (!Check(ReflectionRegistry::IsCreated() && RuntimeSettingsManager::IsCreated(),
                "Free before LoadProject must preserve externally owned startup services."))
            return 1;

        if (!Check(client.LoadProject(projectA) == EResult::Success, "Could not load with existing startup services."))
            return 1;
        client.Free();
        client.Free();
        if (!Check(ReflectionRegistry::IsCreated() && RuntimeSettingsManager::IsCreated(),
                "Free must preserve externally owned startup services."))
            return 1;
    }

    if (!Check(ReflectionRegistry::IsCreated() && RuntimeSettingsManager::IsCreated() &&
            &ReflectionRegistry::Get() == reflection && &RuntimeSettingsManager::Get() == settings,
            "Client destruction must preserve the original startup services."))
        return 1;

    RuntimeSettingsManager::Destroy();
    ReflectionRegistry::Destroy();

    // CLI 옵션 파서 및 공용 PNG 캡처 방어 경계 검증
    {
        Client::ClientCliOptions parsed;
        std::string cliErr;
        const char* argvOk[] = {
            "Client.exe", "--project", "I:/MyGame", "--scene", "Project://Scenes/Stage01.bamscene.json",
            "--rhi", "vulkan",
            "--frames", "12", "--width", "1280", "--height", "720",
            "--screenshot", "Saved/cap.png", "--log-json", "Saved/log.json",
            "--exec", "r.vsync 0", "--exec", "time.scale 0.5", "--exit"
        };
        if (!Check(Client::ParseClientCliOptions(static_cast<int>(std::size(argvOk)), argvOk, parsed, cliErr),
                "Valid Client CLI arguments must parse cleanly."))
            return 1;
        if (!Check(parsed.IsAutomationMode() && parsed.EffectiveFrameCount() == 12 &&
                parsed.Width == 1280 && parsed.Height == 720 && parsed.ExitAfterFrames &&
                parsed.RhiBackend == "vulkan" &&
                parsed.ScenePath == "Project://Scenes/Stage01.bamscene.json" &&
                parsed.ExecCommands.size() == 2 &&
                parsed.ExecCommands[0] == "r.vsync 0" && parsed.ExecCommands[1] == "time.scale 0.5",
                "Parsed Client CLI fields must match input arguments."))
            return 1;

        const char* argvBadRhi[] = { "Client.exe", "--rhi", "opengl" };
        if (!Check(!Client::ParseClientCliOptions(static_cast<int>(std::size(argvBadRhi)), argvBadRhi, parsed, cliErr),
                "Unsupported --rhi value must be rejected."))
            return 1;

        const char* argvBadWidthOnly[] = { "Client.exe", "--width", "800" };
        if (!Check(!Client::ParseClientCliOptions(static_cast<int>(std::size(argvBadWidthOnly)), argvBadWidthOnly, parsed, cliErr),
                "Providing --width without --height must be rejected."))
            return 1;

        const char* argvBadFrames[] = { "Client.exe", "--frames", "0" };
        if (!Check(!Client::ParseClientCliOptions(static_cast<int>(std::size(argvBadFrames)), argvBadFrames, parsed, cliErr),
                "Providing --frames 0 must be rejected."))
            return 1;

        const char* argvUnknown[] = { "Client.exe", "--does-not-exist" };
        if (!Check(!Client::ParseClientCliOptions(static_cast<int>(std::size(argvUnknown)), argvUnknown, parsed, cliErr),
                "Unknown CLI flag must be rejected."))
            return 1;

        const auto nullCapture = Engine::SaveTextureToPng(nullptr, nullptr, fs::path("unused.png"));
        if (!Check(!nullCapture.Succeeded() && nullCapture.Status == Engine::ETexturePngCaptureStatus::NoImage,
                "SaveTextureToPng must report NoImage for null RHI/texture."))
            return 1;
    }

    return 0;
}
