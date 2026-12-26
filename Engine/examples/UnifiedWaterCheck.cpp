#include "FlagComponent.h"
#include "OceanClipmapMesh.h"
#include "OceanFFTSolver.h"
#include "RenderGraph.h"
#include "RenderPipelineGraphAdapter.h"
#include "RenderPipelineProfile.h"
#include "RiverFlowFieldBaker.h"
#include "ShallowWater2DSolver.h"
#include "SplineComponent.h"
#include "UnifiedWaterPipeline.h"
#include "WaterBodyComponent.h"
#include "WaterQuery.h"
#include "WorldTransformComponent.h"

#include <entt/entity/registry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace
{
    using namespace Engine;

    bool Expect(bool condition, std::string_view description)
    {
        if (!condition)
        {
            std::cerr << "[FAIL] " << description << '\n';
            return false;
        }
        std::cout << "[PASS] " << description << '\n';
        return true;
    }

    bool Near(f32 a, f32 b, f32 eps = 1.0e-4f)
    {
        return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= eps;
    }

    bool TestTerrainAwareWaterfallImpact()
    {
        entt::registry world;
        RenderTerrainWaterHooks hooks{};
        hooks.SampleTerrainHeightWorld = [](const entt::registry&, f32, f32 z, f32& y)
        {
            y = (std::max)(0.0f, 4.0f - z);
            return true;
        };
        hooks.SampleWaterAt = [](const entt::registry&, f32, f32 z, f32, RenderWaterSample& sample)
        {
            if (z <= 3.0f) return false;
            sample.HasWater = true;
            sample.WaterHeight = 1.0f;
            sample.Depth = 1.0f - (std::max)(0.0f, 4.0f - z);
            return sample.Depth > 0.0f;
        };
        const vec3 source(0.0f, 6.0f, 0.0f), velocity(0.0f, -2.0f, 1.0f), gravity(0.0f, -9.81f, 0.0f);
        const auto runoff = PredictWaterfallImpact(world, hooks, source, velocity, gravity, true);
        const auto direct = PredictWaterfallImpact(world, hooks, vec3(0.0f, 6.0f, 5.0f), vec3(0.0f, -2.0f, 0.0f), gravity, true);
        hooks.SampleTerrainHeightWorld = [](const entt::registry&, f32, f32, f32& y) { y = 4.0f; return true; };
        const auto blocked = PredictWaterfallImpact(world, hooks, source, velocity, gravity, true);
        bool ok = true;
        ok &= Expect(runoff.HitWater && runoff.HitTerrain && runoff.World.z > 3.0f && runoff.World.z <= 3.6f,
            "Waterfall: ground collision follows the slope to the first wet shore sample");
        ok &= Expect(direct.HitWater && !direct.HitTerrain && Near(direct.World.y, 1.0f),
            "Waterfall: unobstructed drop lands directly on water");
        ok &= Expect(!blocked.HitWater && blocked.HitTerrain,
            "Waterfall: dry terrain cannot produce a remote underwater splash");
        return ok;
    }

    // 1) U0 RenderGraph pass ordering (Pre-TAA velocity/refraction copy -> TAA -> Water/Underwater composite)
    //    & U2 AsyncCompute FFT pass scheduling.
    bool TestU0AndU2RenderGraphOrdering()
    {
        bool ok = true;

        // 1A. Direct ScheduleUnifiedWaterPasses DAG validation
        {
            RenderGraph rg;
            RGTextureHandle gbuf = rg.CreateTexture("GBuffer", RGTextureDesc{ 1280, 720, 2 });
            RGTextureHandle depth = rg.CreateTexture("OpaqueDepth", RGTextureDesc{ 1280, 720, 1 });
            RGTextureHandle shadow = rg.CreateTexture("ShadowMap", RGTextureDesc{ 2048, 2048, 1 });
            RGTextureHandle hdr = rg.CreateTexture("OpaqueHdr", RGTextureDesc{ 1280, 720, 3 });
            RGTextureHandle backbuffer = rg.ImportTexture("Backbuffer", RGTextureDesc{ 1280, 720, 4 },
                ERGResourceState::Common, ERGResourceState::Present);

            rg.AddPass("ShadowMap", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
            {
                shadow = b.Write(shadow, ERGResourceState::DepthWrite);
            });
            rg.AddPass("GBuffer", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
            {
                gbuf = b.Write(gbuf, ERGResourceState::RenderTarget);
                depth = b.Write(depth, ERGResourceState::DepthWrite);
            });
            rg.AddPass("DeferredLighting", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
            {
                b.Read(gbuf, ERGResourceState::ShaderResource);
                b.Read(depth, ERGResourceState::DepthRead);
                b.Read(shadow, ERGResourceState::ShaderResource);
                hdr = b.Write(hdr, ERGResourceState::RenderTarget);
            });

            std::vector<std::string> executionLog;
            UnifiedWaterGraphDesc waterDesc{};
            waterDesc.ViewportWidth = 1280u;
            waterDesc.ViewportHeight = 720u;
            waterDesc.OpaqueColor = hdr;
            waterDesc.OpaqueDepth = depth;
            waterDesc.EnableOceanFFT = true;
            waterDesc.EnableShallowWater = true;
            waterDesc.EnableUnderwaterComposite = true;
            waterDesc.OnOceanSpectrum = [&](const RGPassContext&) { executionLog.emplace_back("OceanFFT_Spectrum"); };
            waterDesc.OnOceanIFFT = [&](const RGPassContext&) { executionLog.emplace_back("OceanFFT_IFFT"); };
            waterDesc.OnShallowWaterStep = [&](const RGPassContext&) { executionLog.emplace_back("ShallowWater2D_Step"); };
            waterDesc.OnFoamHistory = [&](const RGPassContext&) { executionLog.emplace_back("WaterFoamHistory_Advect"); };
            waterDesc.OnWaterPreTAARefractionCopy = [&](const RGPassContext&) { executionLog.emplace_back("WaterPreTAA_RefractionCopy"); };
            waterDesc.OnWaterPreTAAVelocity = [&](const RGPassContext&) { executionLog.emplace_back("WaterPreTAA_VelocityReactive"); };
            waterDesc.OnTemporalAA = [&](const RGPassContext&) { executionLog.emplace_back("TemporalAA_Resolve"); };
            waterDesc.OnWaterSurfaceComposite = [&](const RGPassContext&) { executionLog.emplace_back("WaterSurface_Composite"); };
            waterDesc.OnUnderwaterComposite = [&](const RGPassContext&) { executionLog.emplace_back("Underwater_Composite"); };

            const UnifiedWaterGraphHandles handles = ScheduleUnifiedWaterPasses(rg, waterDesc);

            rg.AddPass("FinalToneMap", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
            {
                b.Read(handles.FinalColor, ERGResourceState::ShaderResource);
                backbuffer = b.Write(backbuffer, ERGResourceState::RenderTarget);
            });
            rg.MarkOutput(backbuffer);

            const RGCompileResult compiled = rg.Compile();
            ok &= Expect(static_cast<bool>(compiled), "U0/U2 unified water RenderGraph compiles cleanly");
            if (!compiled)
                return false;

            const RGDebugSnapshot& snap = rg.GetDebugSnapshot();
            const UnifiedWaterOrderReport report = ValidateUnifiedWaterPassOrder(snap, handles);
            ok &= Expect(report.Valid, "U0/U2 pass order report valid: " + report.Diagnostics);
            ok &= Expect(report.PreTAABeforeTAA, "U0: WaterPreTAA refraction copy & velocity execute strictly before TAA");
            ok &= Expect(report.TAABeforeWaterComposite, "U0: TAA resolves strictly before WaterSurface_Composite");
            ok &= Expect(report.WaterBeforeUnderwater, "U0: WaterSurface_Composite executes strictly before Underwater_Composite");
            ok &= Expect(report.OceanFFTOnAsyncCompute && snap.AsyncComputePassCount == 2u,
                "U2: OceanFFT_Spectrum and OceanFFT_IFFT are scheduled on AsyncCompute queue");
            ok &= Expect(snap.OverlappingAsyncPassCount >= 1u,
                "U2: AsyncCompute OceanFFT passes overlap with Direct geometry/shadow passes");

            // Cross-queue fence synchronization check
            bool hasAsyncToDirectSync = false;
            for (const auto& sync : snap.CrossQueueSyncs)
            {
                if (sync.SourceQueue == ERGQueueType::AsyncCompute && sync.TargetQueue == ERGQueueType::Direct)
                    hasAsyncToDirectSync = true;
            }
            ok &= Expect(hasAsyncToDirectSync, "U2: AsyncCompute -> Direct cross-queue fence synchronizes FFT output before water composite");

            // Execute and confirm runtime callback order
            rg.Execute();
            auto indexInLog = [&](std::string_view name) -> int
            {
                for (std::size_t i = 0; i < executionLog.size(); ++i)
                {
                    if (executionLog[i] == name)
                        return static_cast<int>(i);
                }
                return -1;
            };
            const int iCopy = indexInLog("WaterPreTAA_RefractionCopy");
            const int iVel = indexInLog("WaterPreTAA_VelocityReactive");
            const int iTaa = indexInLog("TemporalAA_Resolve");
            const int iWater = indexInLog("WaterSurface_Composite");
            const int iUnder = indexInLog("Underwater_Composite");
            ok &= Expect(iCopy >= 0 && iVel >= 0 && iTaa >= 0 && iWater >= 0 && iUnder >= 0 &&
                iCopy < iTaa && iVel < iTaa && iTaa < iWater && iWater < iUnder,
                "U0: Runtime Execute order strictly follows Pre-TAA -> TAA -> WaterSurface -> Underwater");

            // Fallback when AsyncCompute is disabled
            const RGCompileResult fallback = rg.Compile(RGCompileOptions{ false });
            ok &= Expect(static_cast<bool>(fallback) && rg.GetDebugSnapshot().AsyncComputePassCount == 0u &&
                rg.GetDebugSnapshot().CrossQueueSyncs.empty(),
                "U2: AllowAsyncCompute=false cleanly falls back to Direct queue with zero cross-queue fences");
        }

        // 1B. RenderPipelineProfile + RenderPipelineGraphAdapter integration for unified water passes
        {
            RenderPipelineProfile profile{};
            profile.Passes = {
                { "Shadow", "DirectionalShadow", {}, 4096u },
                { "PointShadow", "PointShadow", {}, 1024u },
                { "GBuffer", "GBuffer", {}, std::nullopt },
                { "OceanFFT", "OceanFFT", {}, std::nullopt },
                { "ShallowWater", "ShallowWater2D", {}, std::nullopt },
                { "Lighting", "DeferredLighting", {
                    { "GBuffer", "GBuffer.GBuffer" },
                    { "DirectionalShadow", "Shadow.Depth" },
                    { "PointShadow", "PointShadow.Depth" }
                }, std::nullopt },
                { "WaterPreTAA", "WaterPreTAA", {
                    { "Color", "Lighting.HdrColor" },
                    { "Depth", "GBuffer.Depth" }
                }, std::nullopt },
                { "TAA", "TemporalAA", {
                    { "Color", "WaterPreTAA.Color" },
                    { "Depth", "GBuffer.Depth" },
                    { "Velocity", "WaterPreTAA.Velocity" },
                    { "ReactiveMask", "WaterPreTAA.ReactiveMask" }
                }, std::nullopt },
                { "WaterComposite", "WaterComposite", {
                    { "Color", "TAA.Color" },
                    { "Depth", "GBuffer.Depth" },
                    { "RefractionColor", "WaterPreTAA.RefractionColor" },
                    { "RefractionDepth", "WaterPreTAA.RefractionDepth" },
                    { "OceanDisplacement", "OceanFFT.Displacement" },
                    { "OceanNormalJacobian", "OceanFFT.NormalJacobian" },
                    { "ShallowWater", "ShallowWater.HeightVelocity" }
                }, std::nullopt },
                { "Underwater", "UnderwaterComposite", {
                    { "Color", "WaterComposite.Color" },
                    { "Depth", "GBuffer.Depth" }
                }, std::nullopt },
                { "PostProcess", "ScenePostProcess", {
                    { "Color", "Underwater.Color" }
                }, std::nullopt }
            };
            profile.Output = "PostProcess.Color";

            RenderGraph profileGraph;
            const RGProfileBuildResult built = BuildRenderGraphFromProfile(profile, 1280u, 720u, profileGraph);
            ok &= Expect(static_cast<bool>(built), "U0/U2 RenderPipelineProfile with WaterPreTAA/TAA/WaterComposite/OceanFFT builds cleanly: " + built.ErrorMessage);
            if (built)
            {
                const RGCompileResult compiled = profileGraph.Compile();
                ok &= Expect(static_cast<bool>(compiled), "Profile-built unified water RenderGraph compiles cleanly");
                if (compiled)
                {
                    const auto& snap = profileGraph.GetDebugSnapshot();
                    ok &= Expect(snap.AsyncComputePassCount == 1u, "Profile OceanFFT pass runs on AsyncCompute queue");
                }
            }
        }

        return ok;
    }

    // 2) U1 Beer-Lambert / Fresnel / Caustics / Multi-channel Foam & parameter validation
    bool TestU1OpticsAndFoam()
    {
        bool ok = true;

        UnifiedWaterParams params{};
        params.ValidateAndSanitize();

        // Beer-Lambert transmittance
        const vec3 t0 = EvaluateBeerLambertTransmittance(params.Absorption, params.Backscattering, 0.0f);
        const vec3 t2 = EvaluateBeerLambertTransmittance(params.Absorption, params.Backscattering, 2.0f);
        const vec3 t20 = EvaluateBeerLambertTransmittance(params.Absorption, params.Backscattering, 20.0f);
        ok &= Expect(Near(t0.x, 1.0f) && Near(t0.y, 1.0f) && Near(t0.z, 1.0f),
            "U1: Beer-Lambert transmittance at depth 0 is (1, 1, 1)");
        ok &= Expect(t2.x < t2.y && t2.y < t2.z && t2.z < 1.0f && t2.x > 0.0f,
            "U1: Beer-Lambert absorbs red faster than green and blue in seawater");
        ok &= Expect(t20.x < t2.x && t20.y < t2.y && t20.z < t2.z,
            "U1: Beer-Lambert transmittance decays monotonically with path length");

        // Schlick Fresnel
        const f32 fNormal = EvaluateWaterFresnel(1.0f, params.WaterF0);
        const f32 fGrazing = EvaluateWaterFresnel(0.0f, params.WaterF0);
        const f32 fMid = EvaluateWaterFresnel(0.5f, params.WaterF0);
        ok &= Expect(Near(fNormal, 0.02f) && Near(fGrazing, 1.0f) && fMid > fNormal && fMid < fGrazing,
            "U1: Schlick Fresnel satisfies F(1)=0.02, F(0)=1.0, and monotonic grazing increase");

        // Snell refraction offset
        const vec2 flatRefr = EvaluateSnellRefractionOffset(vec3(0.0f, 1.0f, 0.0f), glm::normalize(vec3(0.0f, 1.0f, 1.0f)), 2.0f, 1.0f);
        const vec2 tiltedRefr = EvaluateSnellRefractionOffset(glm::normalize(vec3(0.25f, 1.0f, -0.15f)), glm::normalize(vec3(0.0f, 1.0f, 1.0f)), 2.0f, 1.0f);
        ok &= Expect(glm::length(flatRefr) < 1.0e-5f && glm::length(tiltedRefr) > 0.05f,
            "U1: Screen-space Snell refraction offset is zero on flat water and non-zero on wave slopes");

        // Multi-channel foam masks
        const vec4 calmDeep = EvaluateMultiChannelFoam(1.0f, 10.0f, 0.0f, 0.0f, 0.0f, params);
        const vec4 crestBreaking = EvaluateMultiChannelFoam(0.35f, 10.0f, 0.0f, 0.0f, 0.0f, params);
        const vec4 shoreline = EvaluateMultiChannelFoam(1.0f, 0.05f, 0.0f, 0.0f, 0.0f, params);
        const vec4 wakeSplash = EvaluateMultiChannelFoam(1.0f, 5.0f, 0.0f, 0.6f, 0.8f, params);
        ok &= Expect(calmDeep.w == 0.0f, "U1: Calm deep water produces zero foam");
        ok &= Expect(crestBreaking.x > 0.5f && crestBreaking.w > 0.5f, "U1: Low Jacobian activates crest foam channel");
        ok &= Expect(shoreline.y > 0.8f && shoreline.w > 0.8f, "U1: Shallow depth activates shoreline foam channel");
        ok &= Expect(wakeSplash.z >= 0.8f && wakeSplash.w >= 0.8f, "U1: Wake/splash foam activates wake-splash channel");

        // Animated caustics & Wave Crest SSS
        const vec3 sunDay = glm::normalize(vec3(0.3f, 0.8f, -0.5f));
        const vec3 sunNight = glm::normalize(vec3(0.3f, -0.4f, -0.5f));
        const vec3 causticNight = EvaluateAnimatedCaustics(vec3(3.0f, -1.5f, 4.0f), 1.5f, 2.0f, sunNight, params);
        const vec3 causticDayA = EvaluateAnimatedCaustics(vec3(3.0f, -1.5f, 4.0f), 1.5f, 2.0f, sunDay, params);
        const vec3 causticDayB = EvaluateAnimatedCaustics(vec3(3.0f, -1.5f, 4.0f), 1.5f, 4.5f, sunDay, params);
        ok &= Expect(Near(causticNight.x, 1.0f) && Near(causticNight.y, 1.0f) && Near(causticNight.z, 1.0f),
            "U1: Caustics return neutral 1.0 when sun is below horizon");
        ok &= Expect(std::isfinite(causticDayA.x) && causticDayA.x > 0.0f && causticDayA.y > 0.0f && causticDayA.z > 0.0f &&
            glm::length(causticDayA - causticDayB) > 1.0e-3f &&
            (std::abs(causticDayA.x - causticDayA.z) > 1.0e-5f || std::abs(causticDayB.x - causticDayB.z) > 1.0e-5f),
            "U1: Daytime animated caustics are positive, time-varying, and chromatically dispersed");

        const vec3 sssDay = EvaluateWaveCrestSSS(0.8f, glm::normalize(vec3(0.2f, 0.95f, 0.2f)),
            glm::normalize(-sunDay), sunDay, vec3(1.0f), 5.0f, params);
        const vec3 sssNight = EvaluateWaveCrestSSS(0.8f, vec3(0.0f, 1.0f, 0.0f),
            vec3(0.0f, 0.2f, 1.0f), sunNight, vec3(1.0f), 5.0f, params);
        ok &= Expect(sssDay.y > sssDay.x && sssDay.y > 0.0f && glm::length(sssNight) == 0.0f,
            "U1: Wave-crest SSS produces backlit emerald scattering in daylight and zero at night");

        // Parameter sanitization with NaN / Inf / negative values
        UnifiedWaterParams broken{};
        broken.Absorption = vec3(std::numeric_limits<f32>::quiet_NaN(), -5.0f, std::numeric_limits<f32>::infinity());
        broken.Backscattering = -1.0f;
        broken.RefractionStrength = std::numeric_limits<f32>::quiet_NaN();
        broken.CrestFoamThreshold = -0.5f;
        broken.WaterF0 = 99.0f;
        broken.ValidateAndSanitize();
        ok &= Expect(std::isfinite(broken.Absorption.x) && broken.Absorption.y >= 0.0f && std::isfinite(broken.Absorption.z) &&
            broken.Backscattering >= 0.0f && std::isfinite(broken.RefractionStrength) &&
            broken.CrestFoamThreshold >= 0.05f && broken.WaterF0 <= 0.25f,
            "U1: UnifiedWaterParams::ValidateAndSanitize clamps NaN/Inf/out-of-range fields cleanly");

        return ok;
    }

    // 3) U2 FFT spectrum & U3 2D SWE stability (120 steps, energy bounded, zero NaN/Inf, ripple propagation & obstacle reflection)
    bool TestU2FftAndU3SweStability()
    {
        bool ok = true;

        // 3A. U2 OceanFFTSolver spectrum & multi-step stability
        {
            OceanFFTConfig cfg{};
            cfg.GridResolution = 32u;
            cfg.PatchSizeMeters = 64.0f;
            cfg.WindSpeed = 12.0f;
            cfg.WindDirection = vec2(0.8f, 0.6f);
            cfg.Choppiness = 1.1f;

            OceanFFTSolver fft;
            fft.Initialize(cfg);
            const f64 initialEnergy = fft.ComputeTotalSpectralEnergy();
            bool allFinite = true;
            bool nonZeroWaves = false;
            bool normalsUp = true;
            f32 heightDiffAcrossTime = 0.0f;

            const OceanFFTSample s0 = fft.SampleAt(12.5f, -7.25f);
            for (int step = 1; step <= 20; ++step)
            {
                fft.StepCPU(static_cast<f32>(step) * 0.25f);
                const OceanFFTStats stats = fft.ComputeStats();
                allFinite &= stats.HasFiniteValues;
                if (stats.MaxHeight - stats.MinHeight > 0.05f)
                    nonZeroWaves = true;
                const OceanFFTSample s = fft.SampleAt(12.5f, -7.25f);
                normalsUp &= (std::isfinite(s.Normal.y) && s.Normal.y > 0.1f);
                heightDiffAcrossTime = (std::max)(heightDiffAcrossTime, std::abs(s.Displacement.y - s0.Displacement.y));
            }
            const f64 finalEnergy = fft.ComputeTotalSpectralEnergy();

            ok &= Expect(allFinite, "U2: OceanFFTSolver produces zero NaN/Inf across time evolution");
            ok &= Expect(nonZeroWaves && heightDiffAcrossTime > 1.0e-3f,
                "U2: OceanFFTSolver produces non-zero time-evolving wave displacement");
            ok &= Expect(normalsUp, "U2: OceanFFTSolver sampled surface normals point upward");
            ok &= Expect(initialEnergy > 0.0 && std::abs(finalEnergy - initialEnergy) < 1.0e-6,
                "U2: OceanFFTSolver preserves bounded spectral energy");
        }

        // 3B. U3 ShallowWater2DSolver 120-step stability, ripple propagation, and obstacle reflection
        {
            ShallowWater2DConfig sweCfg{};
            sweCfg.GridWidth = 48u;
            sweCfg.GridHeight = 48u;
            sweCfg.WorldOriginXZ = vec2(-12.0f, -12.0f);
            sweCfg.WorldExtentXZ = vec2(24.0f, 24.0f);
            sweCfg.RestWaterHeight = 0.0f;
            sweCfg.BaseDepth = 1.5f;
            sweCfg.WaveSpeed = 4.5f;
            sweCfg.Damping = 0.992f;
            sweCfg.ObstacleReflectivity = 0.96f;

            ShallowWater2DSolver swe;
            swe.Initialize(sweCfg);
            // Solid obstacle wall on +X side of ripple source
            swe.SetObstacleBox(vec2(2.5f, -3.5f), vec2(4.5f, 3.5f), true);
            // Inject central ripple at (-1.0, 0.0)
            swe.InjectRipple(vec2(-1.0f, 0.0f), 1.4f, 0.45f);

            const f64 initialEnergy = swe.ComputeTotalEnergy();
            f64 maxEnergy = initialEnergy;
            f32 maxPropagatedWest = 0.0f;
            f32 maxBeforeWall = 0.0f;
            bool finiteEveryStep = true;
            bool obstacleAlwaysBlocked = true;

            constexpr f32 dt = 1.0f / 60.0f;
            for (int step = 0; step < 120; ++step)
            {
                swe.StepCPU(dt);
                const ShallowWater2DStats stats = swe.ComputeStats();
                finiteEveryStep &= stats.HasFiniteValues;
                maxEnergy = (std::max)(maxEnergy, stats.TotalEnergy);

                ShallowWater2DSample westProbe{};
                if (swe.SampleAt(-4.5f, 0.0f, westProbe) && !westProbe.BlockedByObstacle)
                    maxPropagatedWest = (std::max)(maxPropagatedWest, std::abs(westProbe.HeightDelta));

                ShallowWater2DSample wallFrontProbe{};
                if (swe.SampleAt(2.1f, 0.0f, wallFrontProbe) && !wallFrontProbe.BlockedByObstacle)
                    maxBeforeWall = (std::max)(maxBeforeWall, std::abs(wallFrontProbe.HeightDelta));

                ShallowWater2DSample insideObs{};
                if (swe.SampleAt(3.5f, 0.0f, insideObs))
                    obstacleAlwaysBlocked &= (insideObs.BlockedByObstacle && insideObs.Depth == 0.0f);
            }

            const f64 finalEnergy = swe.ComputeTotalEnergy();
            ok &= Expect(finiteEveryStep && swe.HasFiniteState(),
                "U3: ShallowWater2DSolver has zero NaN/Inf across 120 consecutive steps");
            ok &= Expect(initialEnergy > 0.0 && std::isfinite(maxEnergy) && finalEnergy < initialEnergy && maxEnergy < initialEnergy * 4.0,
                "U3: ShallowWater2DSolver energy remains strictly bounded and dissipates cleanly over 120 steps");
            ok &= Expect(maxPropagatedWest > 0.01f,
                "U3: Ripple propagates radially outward across water surface");
            ok &= Expect(obstacleAlwaysBlocked && maxBeforeWall > 0.01f,
                "U3: Solid obstacle remains dry/masked and reflects incoming ripple at boundary");

            // Reflection delta check: compare wave amplitude near wall vs identical solver without obstacle
            ShallowWater2DSolver sweNoObs;
            sweNoObs.Initialize(sweCfg);
            sweNoObs.InjectRipple(vec2(-1.0f, 0.0f), 1.4f, 0.45f);
            ShallowWater2DSolver sweWithObs;
            sweWithObs.Initialize(sweCfg);
            sweWithObs.SetObstacleBox(vec2(2.5f, -3.5f), vec2(4.5f, 3.5f), true);
            sweWithObs.InjectRipple(vec2(-1.0f, 0.0f), 1.4f, 0.45f);

            f32 maxReflectionDiff = 0.0f;
            for (int step = 0; step < 80; ++step)
            {
                sweNoObs.StepCPU(dt);
                sweWithObs.StepCPU(dt);
                ShallowWater2DSample a{}, b{};
                if (sweNoObs.SampleAt(1.8f, 0.0f, a) && sweWithObs.SampleAt(1.8f, 0.0f, b))
                    maxReflectionDiff = (std::max)(maxReflectionDiff, std::abs(b.HeightDelta - a.HeightDelta));
            }
            ok &= Expect(maxReflectionDiff > 0.005f,
                "U3: Obstacle Neumann reflection produces measurable reflected wave difference in front of wall");
        }

        return ok;
    }

    // 4) U4 WaterQuery unified height + splash coupling into U1 foam & U3 SWE without NaN
    bool TestU4UnifiedWaterQueryAndSplashCoupling()
    {
        bool ok = true;

        entt::registry registry;
        const entt::entity lakeEntity = registry.create();
        auto& body = registry.emplace<WaterBodyComponent>(lakeEntity);
        body.IsEnabled = true;
        body.BodyType = EWaterBodyType::Lake;
        body.Extent = vec2(64.0f, 64.0f);
        auto& transform = registry.emplace<WorldTransformComponent>(lakeEntity);
        transform.worldMatrix = mat4(1.0f);
        transform.worldMatrix[3] = vec4(0.0f, 2.0f, 0.0f, 1.0f);
        auto& flag = registry.emplace<FlagComponent>(lakeEntity);
        flag.flags = EEntityFlag::Default;
        flag.effectiveFlags = EEntityFlag::Default;

        OceanFFTConfig fftCfg{};
        fftCfg.GridResolution = 32u;
        fftCfg.PatchSizeMeters = 48.0f;
        fftCfg.WindSpeed = 10.0f;
        OceanFFTSolver fft;
        fft.Initialize(fftCfg);
        fft.StepCPU(1.25f);

        ShallowWater2DConfig sweCfg{};
        sweCfg.GridWidth = 48u;
        sweCfg.GridHeight = 48u;
        sweCfg.WorldOriginXZ = vec2(-16.0f, -16.0f);
        sweCfg.WorldExtentXZ = vec2(32.0f, 32.0f);
        sweCfg.RestWaterHeight = 2.0f;
        sweCfg.BaseDepth = 2.0f;
        ShallowWater2DSolver swe;
        swe.Initialize(sweCfg);
        swe.InjectRipple(vec2(1.0f, 1.0f), 1.5f, 0.30f);

        WaterFoamHistoryState foamHistory;
        foamHistory.Initialize(48u, vec2(-16.0f, -16.0f), vec2(32.0f, 32.0f));

        // Unified query combines base lake height (2.0) + U2 FFT displacement + U3 SWE height delta
        WaterQueryResult unified{};
        f32 jacobian = 1.0f;
        f32 foamHint = 0.0f;
        const bool hit = WaterQuery::SampleUnified(registry, 1.0f, 1.0f, 1.25f, &fft, &swe, unified, &jacobian, &foamHint);
        const OceanFFTSample expectedFft = fft.SampleAt(1.0f, 1.0f);
        ShallowWater2DSample expectedSwe{};
        (void)swe.SampleAt(1.0f, 1.0f, expectedSwe);
        const f32 expectedHeight = 2.0f + expectedFft.Displacement.y + expectedSwe.HeightDelta;

        ok &= Expect(hit && unified.HasWater, "U4: WaterQuery::SampleUnified hits unified lake + FFT + SWE surface");
        ok &= Expect(Near(unified.WaterHeight, expectedHeight, 1.0e-3f) &&
            std::isfinite(unified.SurfaceNormal.y) && unified.SurfaceNormal.y > 0.2f &&
            std::isfinite(jacobian) && std::isfinite(foamHint),
            "U4: Unified height matches base + FFT + SWE with finite upward normal and Jacobian");

        // Splash coupling: feed valid waterfall plunge + malformed NaN contact into U1 foam & U3 SWE
        const RenderWaterSample waterSample = WaterQuery::ToRenderWaterSample(unified);
        const std::array<ParticleSplashContact, 3> contacts{
            ParticleSplashContact{ vec3(1.0f, waterSample.WaterHeight + 0.02f, 1.0f), vec3(0.4f, -6.5f, -0.2f), 0.12f, 1.2f },
            ParticleSplashContact{ vec3(1.5f, waterSample.WaterHeight + 5.0f, 1.0f), vec3(0.0f, -4.0f, 0.0f), 0.10f, 1.0f }, // Too high above surface
            ParticleSplashContact{ vec3(std::numeric_limits<f32>::quiet_NaN(), 0.0f, 0.0f), vec3(0.0f, -10.0f, 0.0f), 0.10f, 1.0f } // Malformed NaN
        };

        std::vector<WaterSplashEvent> events;
        const uint32 emitted = CoupleParticleSplashToWater(contacts, waterSample, &swe, &foamHistory, &events);
        ok &= Expect(emitted == 1u && events.size() == 1u,
            "U4: CoupleParticleSplashToWater emits exactly 1 splash (ignoring high airborne & NaN contacts)");
        if (!events.empty())
        {
            const auto& e = events[0];
            ok &= Expect(std::isfinite(e.ImpactSpeed) && e.ImpactSpeed > 5.0f &&
                std::isfinite(e.FoamIntensity) && e.FoamIntensity > 0.1f &&
                std::isfinite(e.SplashVelocity.y) && e.SplashVelocity.y > 0.0f,
                "U4: Emitted splash event has valid upward velocity and foam intensity");
        }

        // Advance U3 SWE & U1 foam history after splash injection and verify zero NaN & active ripple/foam
        for (int i = 0; i < 10; ++i)
        {
            swe.StepCPU(1.0f / 60.0f);
            foamHistory.StepAdvectAndDecay(1.0f / 60.0f, vec2(0.5f, 0.25f), 0.96f);
        }
        const vec4 foamAtImpact = foamHistory.SampleAt(1.0f, 1.0f);
        ok &= Expect(swe.HasFiniteState() && foamHistory.HasFiniteState(),
            "U4: Coupled SWE and FoamHistory remain strictly finite (zero NaN/Inf) after splash coupling");
        ok &= Expect(foamAtImpact.z > 0.05f && foamHistory.GetMaxFoamCoverage() > 0.05f,
            "U4: Splash coupling injects persistent foam into U1 WaterFoamHistoryState");
        ok &= Expect(swe.ComputeTotalEnergy() > 0.0,
            "U4: Splash coupling injects wave energy into U3 ShallowWater2DSolver");

        return ok;
    }

    // 5) U3-2 OceanClipmapMesh: concentric LOD coverage, upward winding, zero T-junction manifold seams,
    //    bounded extent clamping, snap stability, and depth baking.
    bool TestU3OceanClipmapMesh()
    {
        bool ok = true;

        // 5A. Multi-ring watertight manifold check (every interior edge shared by exactly 2 triangles -> 0 T-junctions)
        {
            OceanClipmapConfig cfg{};
            cfg.Extent = vec2(2048.0f, 2048.0f);
            cfg.RingResolution = 32u;
            cfg.BaseCellSize = 0.5f;
            cfg.RingCount = 3u;
            cfg.BakeDepth = true;

            const OceanClipmapMeshData mesh = OceanClipmapMesh::BuildGeometry(
                cfg, vec2(0.0f, 0.0f), [](f32 x, f32 z) { return 4.0f + 0.01f * std::abs(x + z); });

            ok &= Expect(!mesh.Positions.empty() && mesh.Stats.TriangleCount > 0u && (mesh.Indices.size() % 3u) == 0u,
                "U3-2: OceanClipmapMesh generates non-empty indexed triangle mesh");

            const f32 outerHalf = static_cast<f32>(mesh.Stats.RingResolution / 2u) * mesh.Stats.MaxCellSize;
            bool allWindingUp = true;
            bool allIndicesValid = true;
            bool allDepthsValid = true;

            std::unordered_map<uint64, uint32> edgeCounts;
            edgeCounts.reserve(mesh.Indices.size());

            for (const auto& mat : mesh.Materials)
                allDepthsValid &= (std::isfinite(mat.color.a) && mat.color.a >= 3.99f);

            for (std::size_t t = 0; t + 2u < mesh.Indices.size(); t += 3u)
            {
                const uint32 i0 = mesh.Indices[t];
                const uint32 i1 = mesh.Indices[t + 1u];
                const uint32 i2 = mesh.Indices[t + 2u];
                if (i0 >= mesh.Positions.size() || i1 >= mesh.Positions.size() || i2 >= mesh.Positions.size())
                {
                    allIndicesValid = false;
                    continue;
                }
                const vec3& p0 = mesh.Positions[i0].position;
                const vec3& p1 = mesh.Positions[i1].position;
                const vec3& p2 = mesh.Positions[i2].position;
                const f32 crossY = (p1.z - p0.z) * (p2.x - p0.x) - (p1.x - p0.x) * (p2.z - p0.z);
                if (!(crossY > 1.0e-6f))
                    allWindingUp = false;

                const std::array<std::pair<uint32, uint32>, 3> triEdges{ { { i0, i1 }, { i1, i2 }, { i2, i0 } } };
                for (const auto& [a, b] : triEdges)
                {
                    const uint32 lo = (std::min)(a, b);
                    const uint32 hi = (std::max)(a, b);
                    const uint64 key = (static_cast<uint64>(lo) << 32u) | static_cast<uint64>(hi);
                    ++edgeCounts[key];
                }
            }

            uint32 badInteriorEdges = 0u;
            uint32 badBoundaryEdges = 0u;
            for (const auto& [key, count] : edgeCounts)
            {
                const uint32 a = static_cast<uint32>(key >> 32u);
                const uint32 b = static_cast<uint32>(key & 0xFFFFFFFFu);
                const vec3& pa = mesh.Positions[a].position;
                const vec3& pb = mesh.Positions[b].position;
                const bool onOuterBorder =
                    (std::abs(std::abs(pa.x) - outerHalf) < 1.0e-3f && std::abs(std::abs(pb.x) - outerHalf) < 1.0e-3f && (pa.x * pb.x > 0.0f)) ||
                    (std::abs(std::abs(pa.z) - outerHalf) < 1.0e-3f && std::abs(std::abs(pb.z) - outerHalf) < 1.0e-3f && (pa.z * pb.z > 0.0f));
                if (onOuterBorder)
                {
                    if (count != 1u) ++badBoundaryEdges;
                }
                else
                {
                    if (count != 2u) ++badInteriorEdges;
                }
            }

            ok &= Expect(allIndicesValid && allWindingUp,
                "U3-2: Every OceanClipmapMesh triangle has valid indices and upward +Y winding");
            ok &= Expect(badInteriorEdges == 0u && badBoundaryEdges == 0u,
                "U3-2: Multi-ring OceanClipmapMesh is 100% watertight manifold (0 T-junctions across all ring seams & corners)");
            ok &= Expect(allDepthsValid,
                "U3-2: OceanClipmapMesh bakes finite rest water depth into vertex color alpha");
        }

        // 5B. Large ocean auto-ring coverage, bounded clamping, and camera snap stability
        {
            OceanClipmapConfig largeCfg{};
            largeCfg.Extent = vec2(2000.0f, 2000.0f);
            largeCfg.RingResolution = 48u;
            largeCfg.BaseCellSize = 0.40f;
            largeCfg.RingCount = 0u; // auto

            const OceanClipmapConfig sanitized = OceanClipmapMesh::SanitizeConfig(largeCfg);
            const f32 snapStep = OceanClipmapMesh::ComputeSnapStep(sanitized);
            const vec2 cA = OceanClipmapMesh::SnapCenterXZ(vec2(12.1f, -8.2f), sanitized);
            const vec2 cB = OceanClipmapMesh::SnapCenterXZ(vec2(12.1f + snapStep * 0.2f, -8.2f - snapStep * 0.2f), sanitized);

            const OceanClipmapMeshData cornerMesh = OceanClipmapMesh::BuildGeometry(sanitized, vec2(1500.0f, -1500.0f));
            bool strictlyWithinBounds = true;
            for (const auto& vp : cornerMesh.Positions)
            {
                if (std::abs(vp.position.x) > 1000.001f || std::abs(vp.position.z) > 1000.001f)
                {
                    strictlyWithinBounds = false;
                    break;
                }
            }

            ok &= Expect(sanitized.RingCount >= 6u && cornerMesh.Stats.MinCellSize <= 0.41f && cornerMesh.Stats.TriangleCount < 60000u,
                "U3-2: 2000m ocean clipmap auto-selects concentric LOD rings with <=0.4m near detail under 60k triangles");
            ok &= Expect(Near(cA.x, cB.x) && Near(cA.y, cB.y),
                "U3-2: OceanClipmapMesh snaps camera center cleanly to prevent vertex swimming");
            ok &= Expect(strictlyWithinBounds && !cornerMesh.Positions.empty(),
                "U3-2: Off-edge camera clamps all clipmap vertices strictly inside bounded WaterBody extent");
        }

        return ok;
    }

    // 6) Feature (1): Local High-Density Lake / Plunge-Zone Clipmap with AABB clipping,
    //    watertight manifold seams (0 T-junctions), zero orphaned vertices, and focus override.
    bool TestLakeClipmapAABBManifold()
    {
        bool ok = true;

        auto verifyClippedManifold = [&](const OceanClipmapConfig& cfg, const vec2& camXZ, std::string_view label) -> bool
        {
            const OceanClipmapMeshData mesh = OceanClipmapMesh::BuildGeometry(cfg, camXZ);
            vec2 clipMin{};
            vec2 clipMax{};
            OceanClipmapMesh::ResolveClipBounds(cfg, clipMin, clipMax);

            bool caseOk = Expect(!mesh.Positions.empty() && mesh.Stats.TriangleCount > 0u && (mesh.Indices.size() % 3u) == 0u,
                std::string(label) + ": generates non-empty AABB-clipped clipmap");

            std::vector<uint32> vertexRefCount(mesh.Positions.size(), 0u);
            std::unordered_map<uint64, uint32> edgeCounts;
            edgeCounts.reserve(mesh.Indices.size());

            bool allIndicesValid = true;
            bool allWindingUp = true;
            bool allWithinClip = true;
            for (const auto& vp : mesh.Positions)
            {
                if (vp.position.x < clipMin.x - 1.0e-3f || vp.position.x > clipMax.x + 1.0e-3f ||
                    vp.position.z < clipMin.y - 1.0e-3f || vp.position.z > clipMax.y + 1.0e-3f)
                {
                    allWithinClip = false;
                    break;
                }
            }

            for (std::size_t t = 0; t + 2u < mesh.Indices.size(); t += 3u)
            {
                const uint32 i0 = mesh.Indices[t];
                const uint32 i1 = mesh.Indices[t + 1u];
                const uint32 i2 = mesh.Indices[t + 2u];
                if (i0 >= mesh.Positions.size() || i1 >= mesh.Positions.size() || i2 >= mesh.Positions.size())
                {
                    allIndicesValid = false;
                    continue;
                }
                ++vertexRefCount[i0];
                ++vertexRefCount[i1];
                ++vertexRefCount[i2];

                const vec3& p0 = mesh.Positions[i0].position;
                const vec3& p1 = mesh.Positions[i1].position;
                const vec3& p2 = mesh.Positions[i2].position;
                const f32 crossY = (p1.z - p0.z) * (p2.x - p0.x) - (p1.x - p0.x) * (p2.z - p0.z);
                if (!(crossY > 1.0e-6f))
                    allWindingUp = false;

                const std::array<std::pair<uint32, uint32>, 3> triEdges{ { { i0, i1 }, { i1, i2 }, { i2, i0 } } };
                for (const auto& [a, b] : triEdges)
                {
                    const uint32 lo = (std::min)(a, b);
                    const uint32 hi = (std::max)(a, b);
                    const uint64 key = (static_cast<uint64>(lo) << 32u) | static_cast<uint64>(hi);
                    ++edgeCounts[key];
                }
            }

            uint32 orphanedVerts = 0u;
            for (uint32 refs : vertexRefCount)
                if (refs == 0u) ++orphanedVerts;

            uint32 badInteriorEdges = 0u;
            uint32 badBoundaryEdges = 0u;
            for (const auto& [key, count] : edgeCounts)
            {
                const uint32 a = static_cast<uint32>(key >> 32u);
                const uint32 b = static_cast<uint32>(key & 0xFFFFFFFFu);
                const vec3& pa = mesh.Positions[a].position;
                const vec3& pb = mesh.Positions[b].position;
                const bool onClipBorder =
                    (std::abs(pa.x - mesh.Stats.BoundsMin.x) < 1.0e-3f && std::abs(pb.x - mesh.Stats.BoundsMin.x) < 1.0e-3f) ||
                    (std::abs(pa.x - mesh.Stats.BoundsMax.x) < 1.0e-3f && std::abs(pb.x - mesh.Stats.BoundsMax.x) < 1.0e-3f) ||
                    (std::abs(pa.z - mesh.Stats.BoundsMin.z) < 1.0e-3f && std::abs(pb.z - mesh.Stats.BoundsMin.z) < 1.0e-3f) ||
                    (std::abs(pa.z - mesh.Stats.BoundsMax.z) < 1.0e-3f && std::abs(pb.z - mesh.Stats.BoundsMax.z) < 1.0e-3f);
                if (onClipBorder)
                {
                    if (count != 1u) ++badBoundaryEdges;
                }
                else
                {
                    if (count != 2u) ++badInteriorEdges;
                }
            }

            caseOk &= Expect(allWithinClip && allIndicesValid && allWindingUp,
                std::string(label) + ": strictly inside clip AABB with valid indices and +Y winding");
            caseOk &= Expect(orphanedVerts == 0u,
                std::string(label) + ": zero orphaned vertices outside clip AABB");
            caseOk &= Expect(badInteriorEdges == 0u && badBoundaryEdges == 0u,
                std::string(label) + ": 100% watertight AABB-clipped manifold (0 T-junctions)");
            caseOk &= Expect(mesh.OuterOutline.size() >= 4u,
                std::string(label) + ": extracts non-empty outer perimeter outline for closed-volume skirts");
            return caseOk;
        };

        // 6A. 40m x 40m lake with 0.20m near spacing and off-center camera near corner
        {
            const OceanClipmapConfig lakeCfg = OceanClipmapMesh::MakeLakeConfig(vec2(40.0f, 40.0f), 0.20f, 32u, false);
            ok &= Expect(Near(lakeCfg.BaseCellSize, 0.20f) && lakeCfg.RingCount >= 4u,
                "LakeClipmap 40m: MakeLakeConfig selects 0.20m near spacing and full-extent ring coverage");
            ok &= verifyClippedManifold(lakeCfg, vec2(14.7f, -13.3f), "LakeClipmap 40m corner");
        }

        // 6B. Narrow 60m x 12m canal/pond where inner rings get clipped along Z while outer rings extend along X
        {
            const OceanClipmapConfig narrowCfg = OceanClipmapMesh::MakeLakeConfig(vec2(60.0f, 12.0f), 0.20f, 32u, false);
            ok &= verifyClippedManifold(narrowCfg, vec2(-18.5f, 4.9f), "LakeClipmap 60x12 narrow");
        }

        // 6C. Waterfall plunge-zone focus override + custom clip bounds
        {
            OceanClipmapConfig plungeCfg = OceanClipmapMesh::MakeLakeConfig(vec2(80.0f, 80.0f), 0.15f, 32u, false);
            plungeCfg.UseCustomClipBounds = true;
            plungeCfg.ClipBoundsMinXZ = vec2(-24.0f, -18.0f);
            plungeCfg.ClipBoundsMaxXZ = vec2(24.0f, 18.0f);
            plungeCfg.HasFocusOverride = true;
            plungeCfg.FocusLocalXZ = vec2(-6.0f, 4.5f);

            const OceanClipmapMeshData plungeMesh = OceanClipmapMesh::BuildGeometry(plungeCfg, vec2(38.0f, -38.0f));
            ok &= Expect(glm::length(plungeMesh.Stats.SnappedCenterXZ - plungeCfg.FocusLocalXZ) <= 0.20f,
                "LakeClipmap plunge override: focuses Ring 0 directly on waterfall plunge point despite distant camera");
            ok &= verifyClippedManifold(plungeCfg, vec2(38.0f, -38.0f), "LakeClipmap plunge custom AABB");
        }

        return ok;
    }

    // 7) Feature (4): RiverFlowFieldBaker zero-cost OFF, curved spline velocity alignment,
    //    downhill slope boost, bank profile falloff, and runtime disable cleanup.
    bool TestRiverFlowFieldBaker()
    {
        bool ok = true;

        RiverFlowFieldBaker baker;
        RiverFlowFieldConfig cfg{};
        cfg.Resolution = 128u;
        cfg.MaxDomainSpan = 128.0f;
        cfg.PaddingMeters = 6.0f;
        baker.SetConfig(cfg);

        // 7A. Zero-Cost OFF when no river entities exist
        entt::registry registry;
        const bool emptyRes = baker.UpdateFromRegistry(nullptr, registry, vec3(0.0f), true);
        ok &= Expect(!emptyRes && !baker.IsActive() && baker.GetTexture() == nullptr &&
            baker.GetBindlessIndex(nullptr) == 0xFFFFFFFFu && baker.GetDomain().z == 0.0f &&
            baker.GetStats().ActiveCellCount == 0u,
            "RiverFlowFieldBaker: empty scene stays Zero-Cost OFF (no domain, no texture, 0 active cells)");

        // 7B. Curved L-shaped river (+X upstream flat -> +Z downstream downhill)
        const entt::entity riverEntity = registry.create();
        auto& body = registry.emplace<WaterBodyComponent>(riverEntity);
        body.IsEnabled = true;
        body.BodyType = EWaterBodyType::River;
        body.RiverWidth = 8.0f;
        body.FlowSpeed = 2.0f;
        body.SlopeFlowBoost = 1.5f;
        body.Subdivisions = 48u;
        body.ConformToTerrain = false;

        auto& spline = registry.emplace<SplineComponent>(riverEntity);
        spline.Closed = false;
        spline.Points = {
            SplinePoint{ vec3(-20.0f, 6.0f, 0.0f) },
            SplinePoint{ vec3(-6.0f, 6.0f, 0.0f) },
            SplinePoint{ vec3(8.0f, 5.5f, 2.0f) },
            SplinePoint{ vec3(12.0f, 2.0f, 14.0f) },
            SplinePoint{ vec3(12.0f, -4.0f, 28.0f) }
        };

        auto& xf = registry.emplace<WorldTransformComponent>(riverEntity);
        xf.worldMatrix = mat4(1.0f);
        auto& flag = registry.emplace<FlagComponent>(riverEntity);
        flag.flags = EEntityFlag::Default;
        flag.effectiveFlags = EEntityFlag::Default;

        const bool baked = baker.UpdateFromRegistry(nullptr, registry, vec3(0.0f), true);
        const RiverFlowFieldStats& stats = baker.GetStats();
        ok &= Expect(baked && baker.IsActive() && baker.GetDomain().z > 0.0f && baker.GetDomain().w >= 2.0f &&
            stats.RiverCount == 1u && stats.ActiveCellCount > 50u && stats.HasFiniteValues,
            "RiverFlowFieldBaker: bakes curved ECS River spline into finite 2D flow velocity field");

        // Upstream flat section near (-12, 0) should flow along +X at ~2.0 m/s
        const vec2 vUpCenter = baker.SampleVelocityAt(-12.0f, 0.0f);
        const f32 spdUpCenter = glm::length(vUpCenter);
        const vec2 dirUp = (spdUpCenter > 1.0e-4f) ? (vUpCenter / spdUpCenter) : vec2(0.0f);
        ok &= Expect(spdUpCenter > 1.6f && spdUpCenter < 2.6f && glm::dot(dirUp, vec2(1.0f, 0.0f)) > 0.90f,
            "RiverFlowFieldBaker: upstream straight channel aligns with +X spline tangent");

        // Bank friction profile: bank edge (-12, 3.6) slower than centerline (-12, 0), and far outside (-12, 30) is zero
        const f32 spdBank = glm::length(baker.SampleVelocityAt(-12.0f, 3.6f));
        const vec2 vFar = baker.SampleVelocityAt(-12.0f, 30.0f);
        ok &= Expect(spdBank > 0.3f && spdBank < spdUpCenter && glm::length(vFar) < 1.0e-5f,
            "RiverFlowFieldBaker: cross-channel velocity decays toward banks and is zero outside river");

        // Downstream steep section near (12, 22) should turn toward +Z and accelerate via SlopeFlowBoost
        const vec2 vDown = baker.SampleVelocityAt(12.0f, 22.0f);
        const f32 spdDown = glm::length(vDown);
        const vec2 dirDown = (spdDown > 1.0e-4f) ? (vDown / spdDown) : vec2(0.0f);
        ok &= Expect(glm::dot(dirDown, vec2(0.0f, 1.0f)) > 0.85f && spdDown > spdUpCenter * 1.15f,
            "RiverFlowFieldBaker: curved downhill channel rotates velocity to +Z and boosts speed on steep slopes");

        // 7C. Runtime OFF toggle releases buffers and returns to Zero-Cost OFF
        const bool disabledRes = baker.UpdateFromRegistry(nullptr, registry, vec3(0.0f), false);
        ok &= Expect(!disabledRes && !baker.IsActive() && baker.GetDomain().z == 0.0f &&
            baker.GetStats().ActiveCellCount == 0u && glm::length(baker.SampleVelocityAt(-12.0f, 0.0f)) == 0.0f,
            "RiverFlowFieldBaker: disabling at runtime cleans up state and restores Zero-Cost OFF");

        return ok;
    }
}

int main()
{
    bool ok = true;
    ok &= TestTerrainAwareWaterfallImpact();
    ok &= TestU0AndU2RenderGraphOrdering();
    ok &= TestU1OpticsAndFoam();
    ok &= TestU2FftAndU3SweStability();
    ok &= TestU4UnifiedWaterQueryAndSplashCoupling();
    ok &= TestU3OceanClipmapMesh();
    ok &= TestLakeClipmapAABBManifold();
    ok &= TestRiverFlowFieldBaker();

    if (!ok)
    {
        std::cerr << "UnifiedWaterCheck FAILED.\n";
        return 1;
    }
    std::cout << "UnifiedWaterCheck passed.\n";
    return 0;
}
