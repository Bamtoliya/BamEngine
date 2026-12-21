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

        const char* argvRlDefault[] = { "Client.exe", "--rl" };
        if (!Check(Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlDefault)), argvRlDefault, parsed, cliErr) &&
                parsed.HeadlessRL && parsed.RLEnv == "cartpole" && parsed.RLPort == 9999 && parsed.RLNumEnvs == 1,
                "Default --rl options must resolve to cartpole on port 9999 with 1 env."))
            return 1;

        const char* argvRlSceneVec[] = { "Client.exe", "--rl", "--rl-env", "Scene_Nav", "--rl-port", "10001", "--rl-num-envs", "8" };
        if (!Check(Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlSceneVec)), argvRlSceneVec, parsed, cliErr) &&
                parsed.HeadlessRL && parsed.RLEnv == "scene_nav" && parsed.RLPort == 10001 && parsed.RLNumEnvs == 8,
                "Valid --rl-env/--rl-port/--rl-num-envs options must parse cleanly."))
            return 1;

        const char* argvRlArticulated[] = { "Client.exe", "--rl", "--rl-env", "Articulated_Track", "--rl-num-envs", "4" };
        if (!Check(Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlArticulated)), argvRlArticulated, parsed, cliErr) &&
                parsed.HeadlessRL && parsed.RLEnv == "articulated_track" && parsed.RLNumEnvs == 4,
                "Valid --rl-env articulated_track must parse cleanly."))
            return 1;

        const char* argvRlEval[] = { "Client.exe", "--rl", "--rl-env", "articulated_track", "--rl-eval-policy", "Saved/RL/policy.json", "--rl-seed", "9000", "--rl-steps", "120" };
        if (!Check(Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlEval)), argvRlEval, parsed, cliErr) &&
                parsed.HeadlessRL && parsed.RLEvalPolicyPath == "Saved/RL/policy.json" && parsed.RLSeed == 9000 && parsed.RLSteps == 120,
                "Valid --rl-eval-policy/--rl-seed/--rl-steps options must parse cleanly."))
            return 1;

        const char* argvRlEvalBadSteps[] = { "Client.exe", "--rl", "--rl-steps", "0" };
        if (!Check(!Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlEvalBadSteps)), argvRlEvalBadSteps, parsed, cliErr),
                "Providing --rl-steps 0 must be rejected."))
            return 1;

        const char* argvRlOptRig[] = { "Client.exe", "--rl", "--rl-env", "articulated_track", "--rl-optimize-rig", "Saved/RL/opt.bamrigopt.json", "--rl-opt-iters", "32" };
        if (!Check(Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlOptRig)), argvRlOptRig, parsed, cliErr) &&
                parsed.HeadlessRL && parsed.RLOptimizeRigOutPath == "Saved/RL/opt.bamrigopt.json" && parsed.RLOptIterations == 32,
                "Valid --rl-optimize-rig/--rl-opt-iters options must parse cleanly."))
            return 1;

        const char* argvBroadcast[] = { "Client.exe", "--transparent-bg", "--broadcast-spout", "BamEngineVTuber" };
        if (!Check(Client::ParseClientCliOptions(static_cast<int>(std::size(argvBroadcast)), argvBroadcast, parsed, cliErr) &&
                parsed.TransparentBackground && parsed.BroadcastSpoutSender == "BamEngineVTuber",
                "Valid --transparent-bg/--broadcast-spout options must parse cleanly."))
            return 1;

        const char* argvRlNoFlag[] = { "Client.exe", "--rl-env", "scene_nav" };
        if (!Check(!Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlNoFlag)), argvRlNoFlag, parsed, cliErr),
                "Providing --rl-env without --rl must be rejected."))
            return 1;

        const char* argvRlBadEnv[] = { "Client.exe", "--rl", "--rl-env", "unknown_env" };
        if (!Check(!Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlBadEnv)), argvRlBadEnv, parsed, cliErr),
                "Unsupported --rl-env value must be rejected."))
            return 1;

        const char* argvRlBadPort[] = { "Client.exe", "--rl", "--rl-port", "70000" };
        if (!Check(!Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlBadPort)), argvRlBadPort, parsed, cliErr),
                "Out-of-range --rl-port must be rejected."))
            return 1;

        const char* argvRlBadNumEnvs[] = { "Client.exe", "--rl", "--rl-num-envs", "300" };
        if (!Check(!Client::ParseClientCliOptions(static_cast<int>(std::size(argvRlBadNumEnvs)), argvRlBadNumEnvs, parsed, cliErr),
                "Out-of-range --rl-num-envs must be rejected."))
            return 1;

        const auto nullCapture = Engine::SaveTextureToPng(nullptr, nullptr, fs::path("unused.png"));
        if (!Check(!nullCapture.Succeeded() && nullCapture.Status == Engine::ETexturePngCaptureStatus::NoImage,
                "SaveTextureToPng must report NoImage for null RHI/texture."))
            return 1;
    }

    return 0;
}
