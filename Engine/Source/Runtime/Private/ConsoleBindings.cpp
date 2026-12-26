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
#include "VirtualShadowMapManager.h"
#include "VisibilityBufferRenderer.h"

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
            .Description = "Deferred lighting isolation: 0 normal, 1 diagnostic strips, 2 no CSM, 3 no translucent shadow, 4 no cloud shadow, 5 untiled lights, 6 no aerial, 7 no reflection, 8 no raster/RT shadows, 9 rebind base inputs, 10 no distance fog, 11 no IBL maps, 12 depth/world/matrix fingerprints, 13 constant output, 14 albedo/coverage, 15 normals, 16 depth, 17 no contact, 18 no RT shadow, 19 no spot shadow, 20 no point shadow, 21 hard CSM, 22 all shadow factors off, 23 direct only, 24 ambient only, 25 directional visibility, 26 light buffer header check, 27 rebind CSM atlas only, 28 rebind G-buffer only, 29 rebind light buffers only, 30 rebind fog only, 31 rebind sampler only, 32 sampled CSM depth/receiver depth/visibility RGB, 33 CSM atlas UV/cascade RGB, 34 compare legacy t5 vs independent material t6 atlas depth/visibility RGB, 35 constant output with explicit MRT rebind, 36 dual atlas with separate DX12 upload allocator, 37 normal lighting with separate DX12 upload allocator.",
            .DefaultValue = std::int32_t{0},
            .Flags = ECVarFlags::Cheat,
            .MinValue = 0.0,
            .MaxValue = 37.0,
            .Owner = owner
        });

#if !BAM_SHIPPING
        console.RegisterVariable({
            .Name = "r.LightingAltDXC",
            .Description = "Diagnostic: use separately compiled engine lighting DXIL when available (DX12 only).",
            .DefaultValue = false,
            .Flags = ECVarFlags::Cheat,
            .Owner = owner
        });
        console.RegisterVariable({
            .Name = "r.DX12LightingFullRebind",
            .Description = "Diagnostic: force fresh native root/PSO and descriptor tables before DX12 lighting Draw.",
            .DefaultValue = false,
            .Flags = ECVarFlags::Cheat,
            .Owner = owner
        });
        console.RegisterVariable({
            .Name = "r.DX12SerializeFrame",
            .Description = "Diagnostic: wait for the submitted DX12 frame fence at EndFrame (false = normal overlap).",
            .DefaultValue = false,
            .Flags = ECVarFlags::Cheat,
            .Owner = owner
        });
#endif

#if !BAM_SHIPPING
        console.RegisterCommand({
            .Name = "r.FlickerTraceStart",
            .Usage = "r.FlickerTraceStart [frames=4096] [x=0.55] [y=0.77] [captureLevel=0]",
            .Description = "Arm frame-tagged scene lighting ROI readback and CSM draw counters without waiting for GPU.",
            .Flags = ECVarFlags::Cheat,
            .Handler = [](const std::vector<std::string>& args) -> ConsoleCommandResult
            {
                try
                {
                    if (args.size() > 4 || !Renderer::IsCreated()) throw std::invalid_argument("args");
                    const auto frames = args.empty() ? 4096u : static_cast<uint32>(std::stoul(args[0]));
                    const float x = args.size() > 1 ? std::stof(args[1]) : 0.55f;
                    const float y = args.size() > 2 ? std::stof(args[2]) : 0.77f;
                    if (args.size() > 3 && args[3] != "0" && args[3] != "1" && args[3] != "2") throw std::invalid_argument("captureLevel");
                    const uint32 captureLevel = args.size() > 3 ? static_cast<uint32>(std::stoul(args[3])) : 0u;
                    if (!Renderer::Get().StartFlickerTrace(frames, x, y, captureLevel))
                        return ConsoleCommandResult::Fail(EConsoleResultCode::ExecutionFailed, "Trace requires DX12, r.RenderThread=false, 1..20000 frames, finite normalized ROI, and no pending trace.");
                    return ConsoleCommandResult::Ok(Renderer::Get().FlickerTraceStatus());
                }
                catch (const std::exception&)
                {
                    return ConsoleCommandResult::Fail(EConsoleResultCode::InvalidArguments, "Usage: r.FlickerTraceStart [frames=4096] [x=0.55] [y=0.77] [captureLevel=0]");
                }
            },
            .Owner = owner
        });
        console.RegisterCommand({
            .Name = "r.FlickerTraceStatus",
            .Usage = "r.FlickerTraceStatus",
            .Description = "Report trace progress without flushing the GPU.",
            .Handler = [](const std::vector<std::string>&) -> ConsoleCommandResult
            {
                return Renderer::IsCreated() ? ConsoleCommandResult::Ok(Renderer::Get().FlickerTraceStatus()) :
                    ConsoleCommandResult::Fail(EConsoleResultCode::ExecutionFailed, "Renderer unavailable.");
            },
            .Owner = owner
        });
        console.RegisterCommand({
            .Name = "r.FlickerTraceDump",
            .Usage = "r.FlickerTraceDump",
            .Description = "Save completed trace CSV to Saved/Captures after all samples are ready.",
            .Handler = [](const std::vector<std::string>&) -> ConsoleCommandResult
            {
                const auto result = Renderer::IsCreated() ? Renderer::Get().DumpFlickerTrace() : std::string{};
                return result.empty() ? ConsoleCommandResult::Fail(EConsoleResultCode::ExecutionFailed, "Trace not ready; query r.FlickerTraceStatus.") :
                    ConsoleCommandResult::Ok(result);
            },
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
            .Name = "r.ReSTIR.EnableDI",
            .Description = "Enable ReSTIR Direct Illumination (DI) spatiotemporal reservoir pass.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.ReSTIR.EnableGI",
            .Description = "Enable ReSTIR Global Illumination (GI) 1-bounce spatiotemporal reservoir pass.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.ReSTIR.GIBlend",
            .Description = "Blend weight of ReSTIR GI indirect diffuse lighting into DeferredLighting (0..1).",
            .DefaultValue = 0.75f,
            .MinValue = 0.0,
            .MaxValue = 1.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.ReSTIR.DIBlend",
            .Description = "Blend weight of ReSTIR DI direct lighting into DeferredLighting (0..1).",
            .DefaultValue = 0.0f,
            .MinValue = 0.0,
            .MaxValue = 1.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.ReSTIR.DebugView",
            .Description = "ReSTIR debug visualization (0=Off, 1=ReSTIR GI, 2=ReSTIR DI, 3=DI+GI Composite).",
            .DefaultValue = std::int32_t{ 0 },
            .MinValue = 0.0,
            .MaxValue = 3.0,
            .Owner = owner
        });

        // 7. r.VSM.*: Virtual Shadow Maps (16K 가상 그림자 맵 + 영속 물리 페이지 풀 + 정적 캐싱)
        console.RegisterVariable({
            .Name = "r.VSM.Enabled",
            .Description = "Enable Virtual Shadow Maps (16K clipmaps + local lights with persistent physical page pool).",
            .DefaultValue = VirtualShadowMapManager::IsGlobalEnabled(),
            .Flags = ECVarFlags::Archive,
            .OnChanged = [](const CVarValue& val)
            {
                VirtualShadowMapManager::SetGlobalEnabled(std::get<bool>(val));
            },
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.VSM.MaxPhysicalPages",
            .Description = "Maximum physical 128x128 shadow pages in the VSM atlas pool (256..4096).",
            .DefaultValue = std::int32_t{ 1024 },
            .MinValue = 256.0,
            .MaxValue = 4096.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.VSM.MaxDirtyPagesPerFrame",
            .Description = "Maximum dirty VSM physical pages rasterized per frame (4..256).",
            .DefaultValue = std::int32_t{ 16 },
            .MinValue = 4.0,
            .MaxValue = 256.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.VSM.PcfRadius",
            .Description = "VSM 9-tap PCF filter radius in virtual texels (0.5..4.0).",
            .DefaultValue = 1.5f,
            .MinValue = 0.5,
            .MaxValue = 4.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.VSM.DebugView",
            .Description = "VSM debug visualization (0=Off, 1=DirMask, 2=ClipmapHeatmap, 3=Dir/Local/Level RGB).",
            .DefaultValue = std::int32_t{ 0 },
            .MinValue = 0.0,
            .MaxValue = 3.0,
            .Owner = owner
        });

        // 8. r.VisibilityBuffer.*: Meshlet + GPU-Driven Culling + Visibility Buffer (Q6-A)
        console.RegisterVariable({
            .Name = "r.VisibilityBuffer.Enabled",
            .Description = "Enable GPU meshlet culling + indirect R32_UINT Visibility Buffer pipeline.",
            .DefaultValue = VisibilityBufferRenderer::IsGlobalEnabled(),
            .Flags = ECVarFlags::Archive,
            .OnChanged = [](const CVarValue& val)
            {
                VisibilityBufferRenderer::SetGlobalEnabled(std::get<bool>(val));
            },
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.VisibilityBuffer.DebugView",
            .Description = "Visibility Buffer debug view (0=Off, 1=Meshlets, 2=Triangles, 3=Instances, 4=ResolvedLit).",
            .DefaultValue = std::int32_t{ 0 },
            .MinValue = 0.0,
            .MaxValue = 4.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.VisibilityBuffer.ConeCulling",
            .Description = "Enable meshlet backface normal-cone culling in meshletCullCS.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.VisibilityBuffer.HiZCulling",
            .Description = "Enable previous-frame conservative Hi-Z occlusion culling in meshletCullCS.",
            .DefaultValue = true,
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

        console.RegisterVariable({
            .Name = "r.Water.OceanFFT",
            .Description = "Enable GPU FFT ocean spectrum and IFFT displacement blending.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.OceanFFTBlend",
            .Description = "Blend weight between Gerstner swell and GPU OceanFFT displacement/normal (0..1).",
            .DefaultValue = 0.65f,
            .MinValue = 0.0,
            .MaxValue = 1.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.OceanFFTResolution",
            .Description = "GPU OceanFFT grid resolution (power of two clamped to 64..256).",
            .DefaultValue = std::int32_t{ 128 },
            .MinValue = 64.0,
            .MaxValue = 256.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.ShallowWater2D",
            .Description = "Enable GPU 2D Shallow Water Equations (SWE) solver for ShallowWater bodies.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.OceanClipmap",
            .Description = "Use camera-following concentric LOD OceanClipmapMesh for large Ocean water bodies.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.OceanClipmapMinExtent",
            .Description = "Minimum Ocean WaterBody extent (m) to switch from uniform grid to OceanClipmapMesh.",
            .DefaultValue = 160.0f,
            .MinValue = 16.0,
            .MaxValue = 4096.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.LakeClipmap",
            .Description = "Enable AABB-clipped high-density clipmap LOD for small/medium lakes and waterfall plunge zones.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.LakeClipmapMinSpacing",
            .Description = "Target near-camera vertex spacing (m) for lake high-density clipmap LOD.",
            .DefaultValue = 0.20f,
            .MinValue = 0.05,
            .MaxValue = 2.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.RiverFlowField",
            .Description = "Enable baked 2D RG16F river flow velocity field for foam and wake advection.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.RiverFlowStrength",
            .Description = "Advection strength multiplier for the baked river flow velocity field.",
            .DefaultValue = 1.0f,
            .MinValue = 0.0,
            .MaxValue = 4.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.Splash",
            .Description = "Enable unified GPU splash and 8x8 optical-flow flipbook particle system.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.SplashMaxParticles",
            .Description = "Maximum GPU particle capacity for the unified water splash pool.",
            .DefaultValue = std::int32_t{ 4096 },
            .MinValue = 256.0,
            .MaxValue = 16384.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.WetnessFilm",
            .Description = "Enable U2-4 animated shoreline and waterfall rock water film in deferred lighting.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Water.WetnessFilmStrength",
            .Description = "Intensity multiplier for shoreline and waterfall rock animated water film.",
            .DefaultValue = 1.0f,
            .MinValue = 0.0,
            .MaxValue = 2.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Underwater.SnellsWindow",
            .Description = "Enable Snell's Window total internal reflection cone when looking up from underwater.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Underwater.Caustics",
            .Description = "Enable animated dual-layer seafloor caustics projection underwater.",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Underwater.GodRays",
            .Description = "Enable half-resolution temporal volumetric underwater god rays (zero-cost above water).",
            .DefaultValue = true,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Underwater.GodRaysIntensity",
            .Description = "Intensity multiplier for volumetric underwater god rays.",
            .DefaultValue = 1.0f,
            .MinValue = 0.0,
            .MaxValue = 4.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Fluid.HeroAnisotropicSsfr",
            .Description = "Opt-in U4-1 anisotropic ellipsoid SSFR splatting for hero particle fluid volumes (default OFF).",
            .DefaultValue = false,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Fluid.HeroLocalFlipApic",
            .Description = "Opt-in U4-2 local 3D APIC/FLIP hybrid solver for hero particle fluid volumes (default OFF).",
            .DefaultValue = false,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Fluid.HeroHighResSdf128",
            .Description = "Opt-in U4-3 128^3 local collision SDF for hero particle fluid volumes (default OFF).",
            .DefaultValue = false,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Fluid.HeroFlipRatio",
            .Description = "FLIP vs PIC velocity blend ratio when U4-2 local APIC/FLIP solver is active (0..1).",
            .DefaultValue = 0.95f,
            .MinValue = 0.0,
            .MaxValue = 1.0,
            .Owner = owner
        });

        console.RegisterVariable({
            .Name = "r.Raytracing.TerrainReflections",
            .Description = "Include baked-height TerrainComponent meshes in the DXR reflection/ProbeGI TLAS.",
            .DefaultValue = true,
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
