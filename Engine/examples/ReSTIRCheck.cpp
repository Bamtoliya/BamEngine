#include "Light.h"
#include "ReSTIRManager.h"
#include "RenderGraph.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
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

    GPULight MakePointLight(const vec3& pos, const vec3& color, f32 intensity, f32 range)
    {
        GPULight light{};
        light.Position = pos;
        light.Intensity = intensity;
        light.Direction = vec3(0.0f, -1.0f, 0.0f);
        light.Range = range;
        light.Color = color;
        // Type = 0 (Point), Attenuation = 1 (InverseSquare), Flags = Deferred | AffectDiffuse
        light.PackedFlags = PackLightFlags((1u << 2u) | (1u << 4u), 0u, 1u);
        light.AttenuationCoeff = vec3(1.0f, 0.0f, 1.0f);
        light.ShadowStrength = 1.0f;
        light.SpotInnerCos = 0.9f;
        light.SpotOuterCos = 0.8f;
        light.SpotFalloff = 1.0f;
        light.SourceSize = 0.1f;
        return light;
    }

    std::vector<GPULight> BuildTestLightScene()
    {
        std::vector<GPULight> lights;
        lights.reserve(16u);

        // Light 0: Bright close hero light directly overhead
        lights.push_back(MakePointLight(vec3(0.2f, 2.5f, 0.1f), vec3(1.0f, 0.92f, 0.80f), 32.0f, 30.0f));
        // Lights 1..4: Medium surrounding lights
        lights.push_back(MakePointLight(vec3(3.0f, 3.0f, 1.5f), vec3(0.4f, 0.7f, 1.0f), 14.0f, 30.0f));
        lights.push_back(MakePointLight(vec3(-3.5f, 2.8f, -1.0f), vec3(1.0f, 0.45f, 0.35f), 12.0f, 30.0f));
        lights.push_back(MakePointLight(vec3(1.0f, 4.0f, -3.5f), vec3(0.5f, 1.0f, 0.6f), 10.0f, 30.0f));
        lights.push_back(MakePointLight(vec3(-2.0f, 3.5f, 3.0f), vec3(0.9f, 0.8f, 1.0f), 9.0f, 30.0f));
        // Lights 5..14: Dim / distant fill lights
        for (uint32 i = 0u; i < 10u; ++i)
        {
            const f32 angle = static_cast<f32>(i) * 0.6283185f;
            lights.push_back(MakePointLight(
                vec3(std::cos(angle) * 7.5f, 2.0f + static_cast<f32>(i % 3u), std::sin(angle) * 7.5f),
                vec3(0.8f, 0.8f, 0.9f),
                3.0f + static_cast<f32>(i % 4u),
                30.0f));
        }
        // Light 15: Below surface (backfacing, target PDF == 0)
        lights.push_back(MakePointLight(vec3(0.0f, -3.0f, 0.0f), vec3(1.0f, 0.2f, 0.2f), 50.0f, 30.0f));
        return lights;
    }

    // -------------------------------------------------------------------------
    // Test 1: RIS Initial Candidate Sampling Converges Unbiased to Target PDF
    // -------------------------------------------------------------------------
    bool TestRISInitialSamplingConvergence()
    {
        bool ok = true;

        const std::vector<GPULight> lights = BuildTestLightScene();
        ReSTIRSurfacePoint surface{};
        surface.Position = vec3(0.0f, 0.0f, 0.0f);
        surface.Normal = vec3(0.0f, 1.0f, 0.0f);
        surface.Albedo = vec3(0.8f, 0.75f, 0.7f);
        surface.ViewDir = glm::normalize(vec3(0.0f, 2.0f, -4.0f));
        surface.Roughness = 0.5f;
        surface.Metallic = 0.0f;
        surface.Valid = true;

        // Exact analytical ground truth direct lighting and target PDF distribution
        vec3 exactRadiance(0.0f);
        std::vector<f32> exactPdfs(lights.size(), 0.0f);
        f64 sumPdf = 0.0;
        for (sizet i = 0u; i < lights.size(); ++i)
        {
            exactRadiance += EvaluateDIRadiance(lights[i], surface);
            exactPdfs[i] = EvaluateDITargetPdf(lights[i], surface);
            sumPdf += static_cast<f64>(exactPdfs[i]);
        }
        ok &= Expect(sumPdf > 0.0 && exactPdfs[15] == 0.0f,
            "Analytical light scene has positive total PDF and zero PDF for backfacing light");

        ReSTIRConfig cfg{};
        cfg.InitialCandidateCount = 32u;
        cfg.TemporalHistoryLimit = 20u;
        cfg.MaxWeightClamp = 1000.0f; // Unclamped for pure unbiased Monte Carlo convergence check

        ReSTIRManager mgr;
        ok &= Expect(IsSuccess(mgr.Initialize(cfg)), "ReSTIRManager initializes cleanly for RIS convergence test");

        constexpr uint32 kTrials = 8192u;
        glm::dvec3 accumRadiance(0.0);
        std::vector<uint32> selectionHistogram(lights.size(), 0u);
        bool allFinite = true;

        for (uint32 t = 0u; t < kTrials; ++t)
        {
            const ReSTIRDIReservoir res = mgr.SampleInitialDIReservoirCPU(surface, lights, t & 127u, t >> 7u, 1u);
            if (!std::isfinite(res.WeightSum) || !std::isfinite(res.TargetPdf) || !std::isfinite(res.FinalWeight) || res.FinalWeight < 0.0f)
            {
                allFinite = false;
                continue;
            }
            if (res.SelectedLightIndex < lights.size())
            {
                ++selectionHistogram[res.SelectedLightIndex];
                const vec3 sampleRad = EvaluateDIRadiance(lights[res.SelectedLightIndex], surface) * res.FinalWeight;
                accumRadiance += glm::dvec3(sampleRad);
            }
        }

        const vec3 estimatedRadiance = vec3(accumRadiance / static_cast<f64>(kTrials));
        const f32 exactLum = ReSTIRLuminance(exactRadiance);
        const f32 estLum = ReSTIRLuminance(estimatedRadiance);
        const f32 relErr = std::abs(estLum - exactLum) / (std::max)(exactLum, 1.0e-5f);

        ok &= Expect(allFinite, "All 8192 RIS trials produce finite non-negative reservoir weights");
        ok &= Expect(relErr < 0.03f,
            "RIS Monte Carlo estimate converges unbiased to analytical radiance (relErr=" + std::to_string(relErr) + ")");
        ok &= Expect(selectionHistogram[15] == 0u,
            "RIS never selects zero-PDF backfacing light (count=0)");

        // Check empirical selection frequency of hero light (index 0) closely matches the exact finite-M RIS expectation.
        // With M uniform draws with replacement from N lights, hero count K ~ Binomial(M, 1/N).
        const f64 asymptoticHeroProb = static_cast<f64>(exactPdfs[0]) / sumPdf;
        const f64 nLights = static_cast<f64>(lights.size());
        const f64 avgOtherPdf = (sumPdf - static_cast<f64>(exactPdfs[0])) / (nLights - 1.0);
        const uint32 M = cfg.InitialCandidateCount;
        f64 expectedFiniteMHeroProb = 0.0;
        f64 comb = 1.0;
        const f64 pDraw = 1.0 / nLights;
        for (uint32 k = 1u; k <= M; ++k)
        {
            comb *= static_cast<f64>(M - k + 1u) / static_cast<f64>(k);
            const f64 pk = comb * std::pow(pDraw, static_cast<f64>(k)) * std::pow(1.0 - pDraw, static_cast<f64>(M - k));
            const f64 wHero = static_cast<f64>(k) * static_cast<f64>(exactPdfs[0]);
            const f64 wOther = static_cast<f64>(M - k) * avgOtherPdf;
            expectedFiniteMHeroProb += pk * (wHero / (wHero + wOther));
        }
        const f64 empiricalHeroProb = static_cast<f64>(selectionHistogram[0]) / static_cast<f64>(kTrials);
        const f64 heroProbErr = std::abs(empiricalHeroProb - expectedFiniteMHeroProb);
        ok &= Expect(heroProbErr < 0.03 && empiricalHeroProb > 0.65 && asymptoticHeroProb > 0.80,
            "RIS selection probability tracks finite-M target PDF (expected=" +
            std::to_string(expectedFiniteMHeroProb) + ", observed=" + std::to_string(empiricalHeroProb) + ")");

        return ok;
    }

    // -------------------------------------------------------------------------
    // Test 2: Temporal + Spatial Combination, Unbiased Energy Bounds,
    //         M Clamping, GI Resampling & NaN/Inf Sanitization
    // -------------------------------------------------------------------------
    bool TestSpatiotemporalUnbiasedBoundsAndSanitization()
    {
        bool ok = true;

        const std::vector<GPULight> lights = BuildTestLightScene();
        ReSTIRSurfacePoint canonicalSurf{};
        canonicalSurf.Position = vec3(0.0f, 0.0f, 0.0f);
        canonicalSurf.Normal = vec3(0.0f, 1.0f, 0.0f);
        canonicalSurf.Albedo = vec3(0.75f, 0.75f, 0.75f);
        canonicalSurf.ViewDir = glm::normalize(vec3(0.0f, 2.0f, -4.0f));
        canonicalSurf.LinearDepth = 4.47f;
        canonicalSurf.Valid = true;

        vec3 exactRadiance(0.0f);
        for (const GPULight& l : lights)
            exactRadiance += EvaluateDIRadiance(l, canonicalSurf);
        const f32 exactLum = ReSTIRLuminance(exactRadiance);

        constexpr uint32 kHistoryLimit = 20u;

        // 2A. Verify Talbot MIS & Pairwise MIS preserve unbiased energy bounds across 35 frames + spatial reuse
        const std::array<EReSTIRBiasCorrectionMode, 2> misModes = {
            EReSTIRBiasCorrectionMode::TalbotMIS,
            EReSTIRBiasCorrectionMode::PairwiseMIS
        };

        for (EReSTIRBiasCorrectionMode mode : misModes)
        {
            const std::string modeName = (mode == EReSTIRBiasCorrectionMode::TalbotMIS) ? "TalbotMIS" : "PairwiseMIS";

            ReSTIRConfig cfg{};
            cfg.InitialCandidateCount = 16u;
            cfg.TemporalHistoryLimit = kHistoryLimit;
            cfg.SpatialNeighborCount = 4u;
            cfg.MaxWeightClamp = 128.0f;
            cfg.BiasCorrectionMode = mode;

            ReSTIRManager mgr;
            mgr.Initialize(cfg);

            constexpr uint32 kPixels = 256u;
            std::vector<ReSTIRDIReservoir> history(kPixels);
            bool mClampedAllFrames = true;
            bool finiteAllFrames = true;
            f64 finalFrameLumSum = 0.0;

            for (uint32 frame = 1u; frame <= 35u; ++frame)
            {
                mgr.BeginFrame(frame);
                std::vector<ReSTIRDIReservoir> temporalOut(kPixels);
                std::vector<ReSTIRDIReservoir> spatialOut(kPixels);

                for (uint32 p = 0u; p < kPixels; ++p)
                {
                    const ReSTIRDIReservoir init = mgr.SampleInitialDIReservoirCPU(canonicalSurf, lights, p, 0u, frame);
                    if (frame == 1u)
                    {
                        temporalOut[p] = init;
                    }
                    else
                    {
                        ReSTIRTemporalQuery tq{};
                        tq.CurrentUV = vec2(0.5f, 0.5f);
                        tq.MotionVector = vec2(0.0f, 0.0f);
                        tq.CurrentLinearDepth = canonicalSurf.LinearDepth;
                        tq.PrevLinearDepth = canonicalSurf.LinearDepth;
                        tq.CurrentNormal = canonicalSurf.Normal;
                        tq.PrevNormal = canonicalSurf.Normal;
                        tq.PrevReservoirM = history[p].M;
                        tq.PrevReservoirAge = 0u; // keep active for full 35-frame stability stress
                        tq.Resolution = glm::uvec2(256u, 1u);

                        ReSTIRDIReservoir prevCopy = history[p];
                        prevCopy.Age = 0u;
                        temporalOut[p] = mgr.ResampleTemporalDIReservoirCPU(
                            init, canonicalSurf, prevCopy, canonicalSurf, tq, lights, p, 0u, frame);
                    }
                }

                // Spatial reuse with 4 neighbors (including a tilted neighbor surface to stress MIS)
                ReSTIRSurfacePoint tiltedNeighbor = canonicalSurf;
                tiltedNeighbor.Position = vec3(0.35f, 0.0f, 0.15f);
                tiltedNeighbor.Normal = glm::normalize(vec3(0.25f, 0.96f, 0.10f));

                for (uint32 p = 0u; p < kPixels; ++p)
                {
                    const std::array<ReSTIRDIReservoir, 5> nbrRes = {
                        temporalOut[p],
                        temporalOut[(p + 1u) % kPixels],
                        temporalOut[(p + 2u) % kPixels],
                        temporalOut[(p + kPixels - 1u) % kPixels],
                        temporalOut[(p + kPixels - 2u) % kPixels]
                    };
                    const std::array<ReSTIRSurfacePoint, 5> nbrSurfs = {
                        canonicalSurf,
                        canonicalSurf,
                        tiltedNeighbor,
                        canonicalSurf,
                        tiltedNeighbor
                    };

                    spatialOut[p] = mgr.ResampleSpatialDIReservoirCPU(
                        nbrRes, nbrSurfs, canonicalSurf, lights, p, 0u, frame);

                    if (spatialOut[p].M > kHistoryLimit)
                        mClampedAllFrames = false;
                    if (!std::isfinite(spatialOut[p].WeightSum) || !std::isfinite(spatialOut[p].TargetPdf) ||
                        !std::isfinite(spatialOut[p].FinalWeight) || spatialOut[p].FinalWeight < 0.0f)
                    {
                        finiteAllFrames = false;
                    }
                }

                history = spatialOut;
                if (frame == 35u)
                {
                    for (uint32 p = 0u; p < kPixels; ++p)
                    {
                        if (history[p].SelectedLightIndex < lights.size())
                        {
                            const vec3 rad = EvaluateDIRadiance(lights[history[p].SelectedLightIndex], canonicalSurf) * history[p].FinalWeight;
                            finalFrameLumSum += static_cast<f64>(ReSTIRLuminance(rad));
                        }
                    }
                }
            }

            const f32 meanLum = static_cast<f32>(finalFrameLumSum / static_cast<f64>(kPixels));
            const f32 relErr = std::abs(meanLum - exactLum) / (std::max)(exactLum, 1.0e-5f);
            ok &= Expect(mClampedAllFrames, modeName + ": reservoir M remains strictly <= TemporalHistoryLimit (" + std::to_string(kHistoryLimit) + ") across 35 frames");
            ok &= Expect(finiteAllFrames, modeName + ": zero NaN/Inf across 35 frames of spatiotemporal resampling");
            ok &= Expect(relErr < 0.12f, modeName + ": unbiased energy preserved without boiling/explosion (meanLum=" +
                std::to_string(meanLum) + ", exactLum=" + std::to_string(exactLum) + ")");
        }

        // 2B. ReSTIR GI reservoir combination with Jacobian determinant & unbiased bounds
        {
            ReSTIRSurfacePoint s0 = canonicalSurf;
            ReSTIRSurfacePoint s1 = canonicalSurf;
            s1.Position = vec3(0.4f, 0.0f, 0.2f);

            ReSTIRGIReservoir gi0{};
            gi0.SamplePosition = vec3(1.0f, 3.0f, 0.5f);
            gi0.SampleNormal = vec3(0.0f, -1.0f, 0.0f);
            gi0.SampleRadiance = vec3(2.0f, 1.5f, 1.0f);
            gi0.TargetPdf = EvaluateGITargetPdf(gi0.SamplePosition, gi0.SampleRadiance, s0);
            gi0.M = 12u;
            gi0.FinalWeight = 1.0f;
            gi0.WeightSum = gi0.TargetPdf * static_cast<f32>(gi0.M);
            gi0.Flags = RESTIR_FLAG_VALID;

            ReSTIRGIReservoir gi1{};
            gi1.SamplePosition = vec3(-1.2f, 2.5f, 0.8f);
            gi1.SampleNormal = vec3(0.0f, -1.0f, 0.0f);
            gi1.SampleRadiance = vec3(1.2f, 1.8f, 2.4f);
            gi1.TargetPdf = EvaluateGITargetPdf(gi1.SamplePosition, gi1.SampleRadiance, s1);
            gi1.M = 15u;
            gi1.FinalWeight = 1.0f;
            gi1.WeightSum = gi1.TargetPdf * static_cast<f32>(gi1.M);
            gi1.Flags = RESTIR_FLAG_VALID;

            const std::array<ReSTIRGIReservoir, 2> giInputs = { gi0, gi1 };
            const std::array<ReSTIRSurfacePoint, 2> giSurfs = { s0, s1 };
            uint32 rng = ReSTIRInitRng(7u, 11u, 3u, 9u);

            const ReSTIRGIReservoir giMerged = CombineReservoirs(
                giInputs, giSurfs, s0, EReSTIRBiasCorrectionMode::TalbotMIS, kHistoryLimit, RESTIR_DEFAULT_WEIGHT_CLAMP, rng);
            const f32 jac = ComputeReSTIRGIJacobian(s0.Position, s1.Position, gi1.SamplePosition, gi1.SampleNormal);

            ok &= Expect(jac >= 0.1f && jac <= 10.0f && std::isfinite(jac),
                "ComputeReSTIRGIJacobian returns finite clamped solid-angle Jacobian (" + std::to_string(jac) + ")");
            ok &= Expect(giMerged.M <= kHistoryLimit && giMerged.M > 0u &&
                std::isfinite(giMerged.FinalWeight) && giMerged.FinalWeight > 0.0f &&
                giMerged.FinalWeight <= RESTIR_DEFAULT_WEIGHT_CLAMP,
                "ReSTIR GI TalbotMIS combination clamps M <= TemporalHistoryLimit and keeps FinalWeight finite/bounded");
        }

        // 2C. NaN / Inf / negative / oversized weight & M sanitization
        {
            const f32 nanVal = std::numeric_limits<f32>::quiet_NaN();
            const f32 infVal = std::numeric_limits<f32>::infinity();

            ReSTIRDIReservoir badDI{};
            badDI.SelectedLightIndex = 0u;
            badDI.WeightSum = nanVal;
            badDI.TargetPdf = infVal;
            badDI.FinalWeight = -5.0f;
            badDI.M = 9999u;

            const bool diWasClean = SanitizeReservoir(badDI, kHistoryLimit, RESTIR_DEFAULT_WEIGHT_CLAMP);
            ok &= Expect(!diWasClean &&
                std::isfinite(badDI.WeightSum) && std::isfinite(badDI.TargetPdf) && std::isfinite(badDI.FinalWeight) &&
                badDI.WeightSum == 0.0f && badDI.TargetPdf == 0.0f && badDI.FinalWeight == 0.0f &&
                badDI.M <= kHistoryLimit && badDI.SelectedLightIndex == RESTIR_INVALID_LIGHT_INDEX,
                "SanitizeReservoir(DI) repairs NaN/Inf/negative weights and clamps M cleanly");

            ReSTIRGIReservoir badGI{};
            badGI.SamplePosition = vec3(nanVal, 1.0f, 0.0f);
            badGI.SampleNormal = vec3(0.0f, 0.0f, 0.0f);
            badGI.SampleRadiance = vec3(-2.0f, infVal, 1.0f);
            badGI.WeightSum = infVal;
            badGI.TargetPdf = 2.0f;
            badGI.FinalWeight = 9999.0f;
            badGI.M = 500u;

            const bool giWasClean = SanitizeReservoir(badGI, kHistoryLimit, RESTIR_DEFAULT_WEIGHT_CLAMP);
            ok &= Expect(!giWasClean &&
                std::isfinite(badGI.SamplePosition.x) && std::isfinite(badGI.SampleRadiance.y) &&
                std::isfinite(badGI.WeightSum) && std::isfinite(badGI.FinalWeight) &&
                badGI.FinalWeight <= RESTIR_DEFAULT_WEIGHT_CLAMP && badGI.M <= kHistoryLimit &&
                std::abs(glm::length(badGI.SampleNormal) - 1.0f) < 1.0e-4f,
                "SanitizeReservoir(GI) repairs NaN/Inf positions/radiance/normals and clamps FinalWeight & M");
        }

        return ok;
    }

    // -------------------------------------------------------------------------
    // Test 3: Motion-Vector + Depth / Normal Disocclusion Rejection
    // -------------------------------------------------------------------------
    bool TestTemporalDisocclusionRejection()
    {
        bool ok = true;

        ReSTIRParams params{};
        params.Resolution = glm::uvec2(1280u, 720u);
        params.DepthRejectionThreshold = 0.10f;
        params.NormalRejectionCos = 0.90f;
        params.MotionRejectionThreshold = 0.25f;
        params.MaxReservoirAge = 30u;

        ReSTIRTemporalQuery baseQuery{};
        baseQuery.CurrentUV = vec2(0.50f, 0.50f);
        baseQuery.MotionVector = vec2(0.01f, -0.005f);
        baseQuery.CurrentLinearDepth = 10.0f;
        baseQuery.PrevLinearDepth = 10.4f; // 4% diff < 10% threshold
        baseQuery.CurrentNormal = glm::normalize(vec3(0.0f, 1.0f, 0.0f));
        baseQuery.PrevNormal = glm::normalize(vec3(0.10f, 0.995f, 0.0f)); // dot > 0.99
        baseQuery.PrevReservoirM = 10u;
        baseQuery.PrevReservoirAge = 5u;
        baseQuery.Resolution = glm::uvec2(1280u, 720u);

        vec2 prevUV(0.0f);
        glm::ivec2 prevPixel(0);
        ok &= Expect(IsTemporalNeighborValid(baseQuery, params, &prevUV, &prevPixel) &&
            std::abs(prevUV.x - 0.49f) < 1.0e-5f && std::abs(prevUV.y - 0.505f) < 1.0e-5f &&
            prevPixel.x == 627 && prevPixel.y == 363,
            "Valid temporal neighbor passes motion/depth/normal/age checks and reprojects exact pixel");

        // 3A. Depth discontinuity (disocclusion jump: 10m -> 15m = 50% > 10%)
        {
            ReSTIRTemporalQuery q = baseQuery;
            q.PrevLinearDepth = 15.0f;
            ok &= Expect(!IsTemporalNeighborValid(q, params),
                "Depth discontinuity (>10% relative error) rejects temporal neighbor");
        }

        // 3B. Normal discontinuity (45 deg corner: dot = 0.707 < 0.90)
        {
            ReSTIRTemporalQuery q = baseQuery;
            q.PrevNormal = glm::normalize(vec3(0.7071f, 0.7071f, 0.0f));
            ok &= Expect(!IsTemporalNeighborValid(q, params),
                "Normal discontinuity (dot < NormalRejectionCos) rejects temporal neighbor");
        }

        // 3C. Out-of-screen motion vector reprojection
        {
            ReSTIRTemporalQuery q = baseQuery;
            q.CurrentUV = vec2(0.02f, 0.50f);
            q.MotionVector = vec2(0.05f, 0.0f); // prevUV.x = -0.03 < 0
            ok &= Expect(!IsTemporalNeighborValid(q, params),
                "Out-of-bounds reprojected UV (<0) rejects temporal neighbor");
        }

        // 3D. Excessive motion jump & NaN motion vector
        {
            ReSTIRTemporalQuery q = baseQuery;
            q.MotionVector = vec2(0.40f, 0.0f); // > 0.25 threshold
            ok &= Expect(!IsTemporalNeighborValid(q, params),
                "Excessive motion vector (> MotionRejectionThreshold) rejects temporal neighbor");

            q.MotionVector = vec2(std::numeric_limits<f32>::quiet_NaN(), 0.0f);
            ok &= Expect(!IsTemporalNeighborValid(q, params),
                "NaN motion vector rejects temporal neighbor");
        }

        // 3E. Stale age & empty history rejection + ReSTIRManager disocclusion flag propagation
        {
            ReSTIRTemporalQuery q = baseQuery;
            q.PrevReservoirAge = 30u; // >= MaxReservoirAge
            ok &= Expect(!IsTemporalNeighborValid(q, params),
                "Expired reservoir age (>= MaxReservoirAge) rejects temporal neighbor");

            ReSTIRManager mgr;
            mgr.Initialize();
            mgr.BeginFrame(2u);
            const std::vector<GPULight> lights = BuildTestLightScene();
            ReSTIRSurfacePoint surf{};
            surf.Normal = baseQuery.CurrentNormal;
            surf.LinearDepth = baseQuery.CurrentLinearDepth;

            const ReSTIRDIReservoir curr = mgr.SampleInitialDIReservoirCPU(surf, lights, 10u, 10u, 2u);
            ReSTIRDIReservoir prev = curr;
            prev.M = 12u;
            prev.Age = 30u;

            const ReSTIRDIReservoir rejected = mgr.ResampleTemporalDIReservoirCPU(
                curr, surf, prev, surf, q, lights, 10u, 10u, 2u);
            ok &= Expect((rejected.Flags & RESTIR_FLAG_DISOCCLUDED) != 0u && rejected.Age == 0u &&
                mgr.GetFrameStats().TemporalRejectedPixels == 1u,
                "ResampleTemporalDIReservoirCPU flags disoccluded pixel, resets Age=0, and records rejection stats");
        }

        return ok;
    }

    // -------------------------------------------------------------------------
    // Test 4: RenderGraph 2.0 ScheduleReSTIRPasses Ordering & AsyncCompute
    // -------------------------------------------------------------------------
    bool TestRenderGraphReSTIRIntegration()
    {
        bool ok = true;

        // Global CVar toggle check (backed by r.ReSTIR.Enabled)
        const bool prevGlobal = ReSTIRManager::IsGlobalEnabled();
        ReSTIRManager::SetGlobalEnabled(true);
        ok &= Expect(ReSTIRManager::IsGlobalEnabled(), "ReSTIRManager::SetGlobalEnabled(true) updates global toggle");
        ReSTIRManager::SetGlobalEnabled(prevGlobal);

        RenderGraph rg;
        RGTextureHandle sceneDepth = rg.CreateTexture("SceneDepth", RGTextureDesc{ 1280u, 720u, 11u, 1u, 1u });
        RGTextureHandle sceneNormal = rg.CreateTexture("SceneNormal", RGTextureDesc{ 1280u, 720u, 13u, 1u, 1u });
        RGTextureHandle sceneAlbedo = rg.CreateTexture("SceneAlbedo", RGTextureDesc{ 1280u, 720u, 13u, 1u, 1u });
        RGTextureHandle motionVectors = rg.CreateTexture("MotionVectors", RGTextureDesc{ 1280u, 720u, 12u, 1u, 1u });
        RGTextureHandle prevDepth = rg.ImportTexture("PrevSceneDepth", RGTextureDesc{ 1280u, 720u, 11u, 1u, 1u },
            ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
        RGTextureHandle prevNormal = rg.ImportTexture("PrevSceneNormal", RGTextureDesc{ 1280u, 720u, 13u, 1u, 1u },
            ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
        RGTextureHandle prevColor = rg.ImportTexture("PrevSceneColor", RGTextureDesc{ 1280u, 720u, 13u, 1u, 1u },
            ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
        RGTextureHandle probeAtlas = rg.ImportTexture("ProbeIrradianceAtlas", RGTextureDesc{ 256u, 128u, 13u, 1u, 1u },
            ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
        RGBufferHandle lightBuffer = rg.ImportBuffer("SceneLights", RGBufferDesc{ 1024ull * 80ull, 80u },
            ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
        RGBufferHandle prevDI = rg.ImportBuffer("PrevDIReservoirs", RGBufferDesc{ 1280ull * 720ull * sizeof(ReSTIRDIReservoir), sizeof(ReSTIRDIReservoir) },
            ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
        RGBufferHandle prevGI = rg.ImportBuffer("PrevGIReservoirs", RGBufferDesc{ 1280ull * 720ull * sizeof(ReSTIRGIReservoir), sizeof(ReSTIRGIReservoir) },
            ERGResourceState::ShaderResource, ERGResourceState::ShaderResource);
        RGTextureHandle backbuffer = rg.ImportTexture("Backbuffer", RGTextureDesc{ 1280u, 720u, 4u, 1u, 1u },
            ERGResourceState::Common, ERGResourceState::Present);

        std::vector<std::string> execLog;

        // Upstream Direct G-Buffer Pass
        rg.AddPass("GBufferPass", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            sceneDepth = b.Write(sceneDepth, ERGResourceState::DepthWrite);
            sceneNormal = b.Write(sceneNormal, ERGResourceState::RenderTarget);
            sceneAlbedo = b.Write(sceneAlbedo, ERGResourceState::RenderTarget);
            motionVectors = b.Write(motionVectors, ERGResourceState::RenderTarget);
        }, [&](const RGPassContext&) { execLog.emplace_back("GBufferPass"); });

        ReSTIRGraphDesc restirDesc{};
        restirDesc.ViewportWidth = 1280u;
        restirDesc.ViewportHeight = 720u;
        restirDesc.SceneDepth = sceneDepth;
        restirDesc.SceneNormal = sceneNormal;
        restirDesc.SceneAlbedo = sceneAlbedo;
        restirDesc.MotionVectors = motionVectors;
        restirDesc.PrevSceneDepth = prevDepth;
        restirDesc.PrevSceneNormal = prevNormal;
        restirDesc.PrevSceneColor = prevColor;
        restirDesc.ProbeIrradianceAtlas = probeAtlas;
        restirDesc.LightBuffer = lightBuffer;
        restirDesc.PrevDIReservoirs = prevDI;
        restirDesc.PrevGIReservoirs = prevGI;
        restirDesc.OnDITemporal = [&](const RGPassContext&) { execLog.emplace_back("ReSTIR_DI_InitialAndTemporal"); };
        restirDesc.OnDISpatial = [&](const RGPassContext&) { execLog.emplace_back("ReSTIR_DI_Spatial"); };
        restirDesc.OnGIResample = [&](const RGPassContext&) { execLog.emplace_back("ReSTIR_GI_TemporalAndSpatial"); };
        restirDesc.OnComposite = [&](const RGPassContext&) { execLog.emplace_back("ReSTIR_Composite"); };

        const ReSTIRGraphHandles handles = ScheduleReSTIRPasses(rg, restirDesc);

        rg.AddPass("ToneMapPass", ERGPassFlags::Graphics, [&](RGPassBuilder& b)
        {
            b.Read(handles.CompositedLightingOutput, ERGResourceState::ShaderResource);
            backbuffer = b.Write(backbuffer, ERGResourceState::RenderTarget);
        }, [&](const RGPassContext&) { execLog.emplace_back("ToneMapPass"); });
        rg.MarkOutput(backbuffer);

        const RGCompileResult compiled = rg.Compile();
        ok &= Expect(static_cast<bool>(compiled), "ReSTIR RenderGraph compiles cleanly: " + compiled.ErrorMessage);
        if (!compiled)
            return false;

        const RGDebugSnapshot& snap = rg.GetDebugSnapshot();
        const ReSTIROrderReport report = ValidateReSTIRPassOrder(snap, handles);
        ok &= Expect(report.Valid, "ReSTIR pass ordering report valid: " + report.Diagnostics);
        ok &= Expect(report.DITemporalOnAsyncCompute && report.GIResampleOnAsyncCompute && snap.AsyncComputePassCount == 2u,
            "ReSTIR_DI_InitialAndTemporal and ReSTIR_GI_TemporalAndSpatial schedule onto AsyncCompute queue");
        ok &= Expect(snap.OverlappingAsyncPassCount >= 1u,
            "AsyncCompute ReSTIR_GI_TemporalAndSpatial overlaps with Direct ReSTIR_DI_Spatial");

        bool hasDirectToAsync = false;
        bool hasAsyncToDirect = false;
        for (const RGFenceSync& sync : snap.CrossQueueSyncs)
        {
            if (sync.SourceQueue == ERGQueueType::Direct && sync.TargetQueue == ERGQueueType::AsyncCompute)
                hasDirectToAsync = true;
            if (sync.SourceQueue == ERGQueueType::AsyncCompute && sync.TargetQueue == ERGQueueType::Direct)
                hasAsyncToDirect = true;
        }
        ok &= Expect(hasDirectToAsync && hasAsyncToDirect,
            "RenderGraph inserts both Direct->AsyncCompute and AsyncCompute->Direct fences around ReSTIR AsyncCompute passes");

        rg.Execute();
        auto idxOf = [&](std::string_view name) -> int32
        {
            for (sizet i = 0u; i < execLog.size(); ++i)
                if (execLog[i] == name)
                    return static_cast<int32>(i);
            return -1;
        };
        const int32 iGBuf = idxOf("GBufferPass");
        const int32 iDiTemp = idxOf("ReSTIR_DI_InitialAndTemporal");
        const int32 iDiSpat = idxOf("ReSTIR_DI_Spatial");
        const int32 iGi = idxOf("ReSTIR_GI_TemporalAndSpatial");
        const int32 iComp = idxOf("ReSTIR_Composite");
        const int32 iTone = idxOf("ToneMapPass");

        ok &= Expect(
            iGBuf >= 0 && iDiTemp > iGBuf && iDiSpat > iDiTemp &&
            iGi > iGBuf && iComp > iDiSpat && iComp > iGi && iTone > iComp,
            "Runtime Execute strictly respects GBuffer -> (DI_Temporal -> DI_Spatial, GI_Resample) -> Composite -> ToneMap");

        // Fallback test with AllowAsyncCompute = false
        const RGCompileResult fallback = rg.Compile(RGCompileOptions{ false });
        ok &= Expect(
            static_cast<bool>(fallback) &&
            rg.GetDebugSnapshot().AsyncComputePassCount == 0u &&
            rg.GetDebugSnapshot().CrossQueueSyncs.empty(),
            "AllowAsyncCompute=false cleanly falls back all ReSTIR passes to Direct queue with 0 cross-queue fences");

        return ok;
    }
}

int main()
{
    std::cout << "=== ReSTIRCheck (Stage 4 Step 3: Q6-C ReSTIR DI & ReSTIR GI) ===\n";
    bool allPassed = true;
    allPassed &= TestRISInitialSamplingConvergence();
    allPassed &= TestSpatiotemporalUnbiasedBoundsAndSanitization();
    allPassed &= TestTemporalDisocclusionRejection();
    allPassed &= TestRenderGraphReSTIRIntegration();

    if (!allPassed)
    {
        std::cerr << "ReSTIRCheck FAILED.\n";
        return 1;
    }

    std::cout << "ReSTIRCheck PASSED.\n";
    return 0;
}
