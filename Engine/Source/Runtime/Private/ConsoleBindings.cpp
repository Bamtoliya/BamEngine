#include "Runtime/Private/ConsoleBindings.h"

#include "ConsoleRegistry.h"
#include "Functions.h"
#include "IDComponent.h"
#include "Logger.h"
#include "NameComponent.h"
#include "RHI.h"
#include "ReSTIRManager.h"
#include "Renderer.h"
#include "RuntimeLifecycleHooks.h"
#include "Scene.h"
#include "SceneManager.h"
#include "TimeManager.h"
#include "Unicode.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace Engine
{
    namespace
    {
        bool TryParseLogLevel(std::string_view token, ELogLevel& outLevel)
        {
            const std::string lower = ToLowerAscii(token);
            if (lower == "trace") { outLevel = ELogLevel::Trace; return true; }
            if (lower == "info")  { outLevel = ELogLevel::Info;  return true; }
            if (lower == "warn" || lower == "warning") { outLevel = ELogLevel::Warn; return true; }
            if (lower == "error") { outLevel = ELogLevel::Error; return true; }
            if (lower == "fatal") { outLevel = ELogLevel::Fatal; return true; }
            return false;
        }
    }

    void RegisterRuntimeConsoleBindings(const void* owner, RuntimeLifecycleHooks& hooks)
    {
        auto& console = ConsoleRegistry::Get();

        // 1. time.scale: 전역 시뮬레이션 시간 배율 (PreUpdate 훅에서 scaledDt에 반영)
        console.RegisterVariable({
            .Name = "time.scale",
            .Description = "Global simulation time scale multiplier (0.0 to 10.0).",
            .DefaultValue = 1.0f,
            .Flags = ECVarFlags::Cheat,
            .MinValue = 0.0,
            .MaxValue = 10.0,
            .Owner = owner
        });

        hooks.RegisterPreUpdate([](const std::vector<Scene*>&, f32 /*rawDt*/, uint8 /*phaseMask*/, f32& inOutScaledDt)
        {
            const float scale = std::clamp(ConsoleRegistry::Get().GetFloat("time.scale", 1.0f), 0.0f, 10.0f);
            inOutScaledDt *= scale;
        });

        // 2. r.vsync: RHI VSync 토글
        bool initialVSync = true;
        if (Renderer::IsCreated() && Renderer::Get().GetRHI())
            initialVSync = Renderer::Get().GetRHI()->IsVSyncEnabled();

        console.RegisterVariable({
            .Name = "r.vsync",
            .Description = "Enable or disable swapchain vertical synchronization.",
            .DefaultValue = initialVSync,
            .Flags = ECVarFlags::Archive,
            .OnChanged = [](const CVarValue& val)
            {
                if (Renderer::IsCreated() && Renderer::Get().GetRHI())
                    Renderer::Get().GetRHI()->SetVSync(std::get<bool>(val));
            },
            .Owner = owner
        });

        // 3. r.fps.limit: 목표 FPS 상한 (0 = 제한 없음)
        std::int32_t initialFpsLimit = 60;
        if (TimeManager::IsCreated())
            initialFpsLimit = static_cast<std::int32_t>(TimeManager::Get().GetTargetFPS());

        console.RegisterVariable({
            .Name = "r.fps.limit",
            .Description = "Target frame rate cap in FPS (0 = unlimited).",
            .DefaultValue = initialFpsLimit,
            .Flags = ECVarFlags::Archive,
            .MinValue = 0.0,
            .MaxValue = 1000.0,
            .OnChanged = [](const CVarValue& val)
            {
                if (TimeManager::IsCreated())
                    TimeManager::Get().SetTargetFPS(static_cast<uint32>(std::max<std::int32_t>(0, std::get<std::int32_t>(val))));
            },
            .Owner = owner
        });

        // 4. r.gpudriven: GPU 프러스텀 컬링 + 간접 드로우 토글
        bool initialGpuDriven = false;
        if (Renderer::IsCreated())
            initialGpuDriven = Renderer::Get().IsGpuDrivenGeometryEnabled();

        console.RegisterVariable({
            .Name = "r.gpudriven",
            .Description = "Enable GPU-driven static mesh culling and indirect draw.",
            .DefaultValue = initialGpuDriven,
            .OnChanged = [](const CVarValue& val)
            {
                if (Renderer::IsCreated())
                    Renderer::Get().SetGpuDrivenGeometryEnabled(std::get<bool>(val));
            },
            .Owner = owner
        });

        // 5. r.RenderThread: Game Thread <-> Render Thread 1프레임 파이프라이닝 토글
        console.RegisterVariable({
            .Name = "r.LightingDebug",
            .Description = "Deferred lighting isolation: 0 normal, 1 diagnostic strips, 2 no CSM, 3 no translucent shadow, 4 no cloud shadow, 5 untiled lights, 6 no aerial, 7 no reflection, 8 no raster/RT shadows, 9 rebind base inputs, 10 no distance fog, 11 no IBL maps, 12 depth/world/matrix fingerprints, 13 constant output, 14 albedo/coverage, 15 normals, 16 depth, 17 no contact, 18 no RT shadow, 19 no spot shadow, 20 no point shadow, 21 hard CSM, 22 all shadow factors off, 23 direct only, 24 ambient only, 25 directional visibility, 26 light buffer header check.",
            .DefaultValue = std::int32_t{0},
            .Flags = ECVarFlags::Cheat,
            .MinValue = 0.0,
            .MaxValue = 26.0,
            .Owner = owner
        });

#if !BAM_SHIPPING
        console.RegisterVariable({
            .Name = "r.DX12SerializeFrame",
            .Description = "Diagnostic: wait for the submitted DX12 frame fence at EndFrame (false = normal overlap).",
            .DefaultValue = false,
            .Flags = ECVarFlags::Cheat,
            .Owner = owner
        });
#endif

        bool initialRenderThread = false;
        if (Renderer::IsCreated())
            initialRenderThread = Renderer::Get().IsRenderThreadEnabled();

        console.RegisterVariable({
            .Name = "r.RenderThread",
            .Description = "Enable 1-frame pipelined dedicated Render Thread (false = synchronous fallback).",
            .DefaultValue = initialRenderThread,
            .OnChanged = [](const CVarValue& val)
            {
                if (Renderer::IsCreated())
                    Renderer::Get().SetRenderThreadEnabled(std::get<bool>(val));
            },
            .Owner = owner
        });

        // 6. r.ReSTIR.Enabled: ReSTIR DI / ReSTIR GI Spatiotemporal Reservoir Resampling 토글
        console.RegisterVariable({
            .Name = "r.ReSTIR.Enabled",
            .Description = "Enable ReSTIR DI and ReSTIR GI spatiotemporal reservoir resampling.",
            .DefaultValue = ReSTIRManager::IsGlobalEnabled(),
            .Flags = ECVarFlags::Archive,
            .OnChanged = [](const CVarValue& val)
            {
                ReSTIRManager::SetGlobalEnabled(std::get<bool>(val));
            },
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.SsfrScale",
            .Description = "Screen-space fluid render scale (0.5 half, 0.75 balanced, 1.0 full; capped at 1080p pixels).",
            .DefaultValue = 0.75f,
            .MinValue = 0.5,
            .MaxValue = 1.0,
            .Owner = owner
        });

        // 5. log.level [category] <trace|info|warn|error|fatal>
        console.RegisterCommand({
            .Name = "log.level",
            .Usage = "log.level [category] <trace|info|warn|error|fatal>",
            .Description = "Set minimum runtime log level.",
            .Handler = [](const std::vector<std::string>& args) -> ConsoleCommandResult
            {
                if (args.empty())
                    return ConsoleCommandResult::Fail(EConsoleResultCode::InvalidArguments,
                        "Usage: log.level [category] <trace|info|warn|error|fatal>");

                const std::string& levelToken = (args.size() >= 2) ? args[1] : args[0];
                ELogLevel level = ELogLevel::Info;
                if (!TryParseLogLevel(levelToken, level))
                    return ConsoleCommandResult::Fail(EConsoleResultCode::InvalidArguments,
                        "Unknown log level '" + levelToken + "'. Expected: trace, info, warn, error, fatal.");

                Logger::SetMinLevel(level);
                return ConsoleCommandResult::Ok("Global minimum log level set to '" + ToLowerAscii(levelToken) + "'.");
            },
            .Owner = owner
        });

        // 6. scene.entities [filter]
        console.RegisterCommand({
            .Name = "scene.entities",
            .Usage = "scene.entities [filter]",
            .Description = "List entities in active scenes with persistent ID and name.",
            .Handler = [](const std::vector<std::string>& args) -> ConsoleCommandResult
            {
                if (!SceneManager::IsCreated())
                    return ConsoleCommandResult::Fail(EConsoleResultCode::ExecutionFailed, "SceneManager is not active.");

                const std::string needle = args.empty() ? std::string{} : ToLowerAscii(args[0]);
                ConsoleCommandResult res;
                std::size_t totalMatched = 0;

                for (Scene* scene : SceneManager::Get().GetActiveScenes())
                {
                    if (!scene) continue;
                    const std::string sceneName = Unicode::WideToUtf8(scene->GetName());
                    const auto& reg = scene->GetRegistry();
                    std::vector<std::pair<uint64, std::string>> rows;
                    for (auto [entity, idComp] : reg.view<const IDComponent>().each())
                    {
                        std::string entityName;
                        if (const auto* nameComp = reg.try_get<NameComponent>(entity))
                            entityName = Unicode::WideToUtf8(nameComp->name);
                        if (!needle.empty() && ToLowerAscii(entityName).find(needle) == std::string::npos)
                            continue;
                        rows.emplace_back(idComp.id, std::move(entityName));
                    }
                    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                    res.OutputLines.push_back("Scene '" + sceneName + "' (" + std::to_string(rows.size()) + " entities):");
                    constexpr std::size_t kMaxPrintPerScene = 100;
                    for (std::size_t i = 0; i < std::min(rows.size(), kMaxPrintPerScene); ++i)
                    {
                        res.OutputLines.push_back("  [" + std::to_string(rows[i].first) + "] " + rows[i].second);
                    }
                    if (rows.size() > kMaxPrintPerScene)
                        res.OutputLines.push_back("  ... (" + std::to_string(rows.size() - kMaxPrintPerScene) + " more)");
                    totalMatched += rows.size();
                }

                if (res.OutputLines.empty())
                    res.OutputLines.push_back("No active scenes.");
                else
                    res.OutputLines.push_back("Total matched entities: " + std::to_string(totalMatched));
                return res;
            },
            .Owner = owner
        });
    }

    void UnregisterRuntimeConsoleBindings(const void* owner)
    {
        ConsoleRegistry::Get().UnregisterByOwner(owner);
    }
}
