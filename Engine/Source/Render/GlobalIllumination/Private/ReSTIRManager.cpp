#include "ReSTIRManager.h"

#include "Functions.h"
#include "PipelineManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RHIBuffer.h"
#include "RHIPipeline.h"
#include "RHITexture.h"
#include "RenderTargetTypes.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Shader.h"
#include "Unicode.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

namespace Engine
{
    namespace
    {
        std::atomic<bool> g_ReSTIRGlobalEnabled{ false };

        constexpr uint32 kReSTIRFormatRGBA16Float = 13u;

        constexpr uint32 kReSTIRLightTypeDirectional = 1u;
        constexpr uint32 kReSTIRLightTypeSpot = 2u;
        constexpr uint32 kReSTIRLightTypeSky = 3u;

        constexpr uint32 kReSTIRAttenInverseSquare = 1u;
        constexpr uint32 kReSTIRAttenDisabled = 2u;

        constexpr uint32 ReSTIRGetLightType(uint32 packedFlags) noexcept
        {
            return (packedFlags >> 24u) & 0x3u;
        }

        constexpr uint32 ReSTIRGetAttenuationMode(uint32 packedFlags) noexcept
        {
            return (packedFlags >> 26u) & 0x3u;
        }

        bool ReSTIRIsFiniteFloat(f32 v) noexcept
        {
            return std::isfinite(v);
        }

        bool ReSTIRIsFiniteVec3(const vec3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        vec3 ReSTIRSafeNormalize(const vec3& v, const vec3& fallback) noexcept
        {
            if (!ReSTIRIsFiniteVec3(v))
                return fallback;
            const f32 lenSq = glm::dot(v, v);
            if (!std::isfinite(lenSq) || lenSq <= 1.0e-12f)
                return fallback;
            return v / std::sqrt(lenSq);
        }

        f32 ReSTIRCalcLightAttenuation(const GPULight& light, f32 dist) noexcept
        {
            const uint32 mode = ReSTIRGetAttenuationMode(light.PackedFlags);
            if (mode == kReSTIRAttenDisabled)
                return 1.0f;

            const f32 safeRange = (std::max)(light.Range, 1.0e-4f);
            f32 rangeFade = 1.0f - std::clamp(dist / safeRange, 0.0f, 1.0f);
            rangeFade *= rangeFade;
            if (rangeFade <= 0.0f)
                return 0.0f;

            if (mode == kReSTIRAttenInverseSquare)
                return rangeFade / (std::max)(dist * dist, 1.0e-4f);

            const vec3 c = light.AttenuationCoeff;
            const f32 denom = c.x + c.y * dist + c.z * dist * dist;
            return rangeFade / (std::max)(denom, 1.0e-4f);
        }

        f32 ReSTIRCalcSpotFade(const GPULight& light, const vec3& toLightDir) noexcept
        {
            const vec3 lightDir = ReSTIRSafeNormalize(light.Direction, vec3(0.0f, -1.0f, 0.0f));
            const f32 cosTheta = glm::dot(-toLightDir, lightDir);
            const f32 denom = (std::max)(light.SpotInnerCos - light.SpotOuterCos, 1.0e-4f);
            const f32 t = std::clamp((cosTheta - light.SpotOuterCos) / denom, 0.0f, 1.0f);
            const f32 falloff = (std::max)(light.SpotFalloff, 1.0e-3f);
            return std::pow(t, falloff);
        }

        EResult ReSTIREnsureComputePipeline(const wchar_t* key, const wchar_t* file, RHIPipeline*& pipeline)
        {
            if (pipeline)
                return EResult::Success;

            auto& resources = ResourceManager::Get();
            auto handle = resources.GetResourceHandle<Shader>(key);
            if (!handle.Get())
            {
                const ERHIType rhiType = Renderer::IsCreated() ? Renderer::Get().GetRHIType() : DefaultHostRHIType();
                ShaderDesc desc{};
                desc.Key = key;
                PopulateShaderDescBinaryPaths(desc, PlatformPath::GetEngineResourceRoot() / "Shader" / "bin", file, rhiType);
                desc.shaderType = EShaderType::Compute;
                handle = resources.LoadResource<Shader>(&desc);
            }
            Shader* shader = handle.Get();
            if (!shader || !shader->GetRHIShader())
            {
                ENGINE_LOG_WARN("ReSTIR compute shader unavailable: {}", Unicode::WideToUtf8(key));
                return EResult::Fail;
            }

            RHIPipelineDesc desc{};
            desc.pipelineType = EPipelineType::Compute;
            desc.computeShader = shader->GetRHIShader();
            pipeline = PipelineManager::Get().GetOrCreatePipeline(desc);
            if (!pipeline)
            {
                ENGINE_LOG_WARN("ReSTIR compute pipeline creation failed: {}", Unicode::WideToUtf8(key));
                return EResult::Fail;
            }
            return EResult::Success;
        }

        const RGDebugPassInfo* ReSTIRFindPassInfo(const RGDebugSnapshot& snapshot, uint32 passIndex) noexcept
        {
            for (const RGDebugPassInfo& info : snapshot.Passes)
            {
                if (info.PassIndex == passIndex)
                    return &info;
            }
            return nullptr;
        }
    }

    // -------------------------------------------------------------------------
    // Radiance, Target PDF & Jacobian Helpers
    // -------------------------------------------------------------------------
    f32 ReSTIRLuminance(const vec3& rgb) noexcept
    {
        if (!ReSTIRIsFiniteVec3(rgb))
            return 0.0f;
        const vec3 clamped = glm::max(rgb, vec3(0.0f));
        return clamped.x * 0.2126f + clamped.y * 0.7152f + clamped.z * 0.0722f;
    }

    vec3 EvaluateDIRadiance(const GPULight& light, const ReSTIRSurfacePoint& surface) noexcept
    {
        if (!surface.Valid || !ReSTIRIsFiniteVec3(surface.Position) || !ReSTIRIsFiniteFloat(light.Intensity) || light.Intensity <= 0.0f)
            return vec3(0.0f);

        const uint32 lightType = ReSTIRGetLightType(light.PackedFlags);
        if (lightType == kReSTIRLightTypeSky)
            return vec3(0.0f);

        const vec3 N = ReSTIRSafeNormalize(surface.Normal, vec3(0.0f, 1.0f, 0.0f));
        vec3 L(0.0f, 1.0f, 0.0f);
        f32 attenuation = 1.0f;

        if (lightType == kReSTIRLightTypeDirectional)
        {
            L = ReSTIRSafeNormalize(-light.Direction, vec3(0.0f, 1.0f, 0.0f));
        }
        else
        {
            const vec3 toLight = light.Position - surface.Position;
            const f32 distSq = glm::dot(toLight, toLight);
            if (!std::isfinite(distSq) || distSq <= 1.0e-8f)
                return vec3(0.0f);

            const f32 dist = std::sqrt(distSq);
            if (light.Range > 0.0f && dist >= light.Range)
                return vec3(0.0f);

            L = toLight / dist;
            attenuation = ReSTIRCalcLightAttenuation(light, dist);
            if (lightType == kReSTIRLightTypeSpot)
                attenuation *= ReSTIRCalcSpotFade(light, L);
        }

        const f32 ndotl = (std::max)(glm::dot(N, L), 0.0f);
        if (ndotl <= 0.0f || attenuation <= 0.0f)
            return vec3(0.0f);

        const vec3 albedo = ReSTIRIsFiniteVec3(surface.Albedo) ? glm::max(surface.Albedo, vec3(0.0f)) : vec3(1.0f);
        const f32 metallic = std::clamp(ReSTIRIsFiniteFloat(surface.Metallic) ? surface.Metallic : 0.0f, 0.0f, 1.0f);
        const f32 roughness = std::clamp(ReSTIRIsFiniteFloat(surface.Roughness) ? surface.Roughness : 0.5f, 0.05f, 1.0f);
        const vec3 V = ReSTIRSafeNormalize(surface.ViewDir, N);
        const vec3 H = ReSTIRSafeNormalize(L + V, N);

        // Energy-conserving Lambert diffuse + normalized Blinn-Phong specular approximation
        const vec3 diffuseBrdf = albedo * ((1.0f - metallic) / RESTIR_PI);
        const f32 alpha = roughness * roughness;
        const f32 specExp = (std::max)(2.0f / (alpha * alpha) - 2.0f, 1.0f);
        const f32 ndoth = (std::max)(glm::dot(N, H), 0.0f);
        const f32 specNorm = (specExp + 2.0f) / (8.0f * RESTIR_PI);
        const vec3 f0 = glm::mix(vec3(0.04f), albedo, metallic);
        const vec3 specBrdf = f0 * (specNorm * std::pow(ndoth, specExp));

        const vec3 lightRadiance = glm::max(light.Color, vec3(0.0f)) * (light.Intensity * attenuation);
        const vec3 result = (diffuseBrdf + specBrdf) * lightRadiance * ndotl;
        return ReSTIRIsFiniteVec3(result) ? glm::max(result, vec3(0.0f)) : vec3(0.0f);
    }

    f32 EvaluateDITargetPdf(const GPULight& light, const ReSTIRSurfacePoint& surface) noexcept
    {
        return ReSTIRLuminance(EvaluateDIRadiance(light, surface));
    }

    f32 EvaluateGITargetPdf(
        const vec3& samplePosition,
        const vec3& sampleRadiance,
        const ReSTIRSurfacePoint& surface) noexcept
    {
        if (!surface.Valid || !ReSTIRIsFiniteVec3(samplePosition) || !ReSTIRIsFiniteVec3(sampleRadiance))
            return 0.0f;

        const vec3 toSample = samplePosition - surface.Position;
        const f32 distSq = glm::dot(toSample, toSample);
        if (!std::isfinite(distSq) || distSq <= 1.0e-6f)
            return 0.0f;

        const vec3 N = ReSTIRSafeNormalize(surface.Normal, vec3(0.0f, 1.0f, 0.0f));
        const vec3 wi = toSample / std::sqrt(distSq);
        const f32 ndotwi = (std::max)(glm::dot(N, wi), 0.0f);
        if (ndotwi <= 0.0f)
            return 0.0f;

        const vec3 albedo = ReSTIRIsFiniteVec3(surface.Albedo) ? glm::max(surface.Albedo, vec3(0.0f)) : vec3(1.0f);
        const vec3 contrib = (albedo / RESTIR_PI) * glm::max(sampleRadiance, vec3(0.0f)) * ndotwi;
        return ReSTIRLuminance(contrib);
    }

    f32 ComputeReSTIRGIJacobian(
        const vec3& receiverPos,
        const vec3& neighborPos,
        const vec3& samplePos,
        const vec3& sampleNormal) noexcept
    {
        if (!ReSTIRIsFiniteVec3(receiverPos) || !ReSTIRIsFiniteVec3(neighborPos) || !ReSTIRIsFiniteVec3(samplePos))
            return 0.0f;

        const vec3 dRecv = receiverPos - samplePos;
        const vec3 dNbr = neighborPos - samplePos;
        const f32 distRecvSq = glm::dot(dRecv, dRecv);
        const f32 distNbrSq = glm::dot(dNbr, dNbr);
        if (!std::isfinite(distRecvSq) || !std::isfinite(distNbrSq) || distRecvSq <= 1.0e-6f || distNbrSq <= 1.0e-6f)
            return 0.0f;

        const vec3 nS = ReSTIRSafeNormalize(sampleNormal, vec3(0.0f, 1.0f, 0.0f));
        const f32 cosRecv = std::abs(glm::dot(nS, dRecv / std::sqrt(distRecvSq)));
        const f32 cosNbr = std::abs(glm::dot(nS, dNbr / std::sqrt(distNbrSq)));
        if (cosRecv <= 1.0e-4f || cosNbr <= 1.0e-4f)
            return 0.0f;

        const f32 jacobian = (cosRecv * distNbrSq) / (cosNbr * distRecvSq);
        if (!std::isfinite(jacobian) || jacobian <= 0.0f)
            return 0.0f;
        return std::clamp(jacobian, 0.1f, 10.0f);
    }

    // -------------------------------------------------------------------------
    // Reservoir Sanitization, Streaming Update & Unbiased MIS Combination
    // -------------------------------------------------------------------------
    bool SanitizeReservoir(
        ReSTIRDIReservoir& reservoir,
        uint32 temporalHistoryLimit,
        f32 maxWeightClamp) noexcept
    {
        bool clean = true;
        const uint32 clampedLimit = std::clamp(temporalHistoryLimit, 1u, RESTIR_MAX_TEMPORAL_HISTORY);

        if (!ReSTIRIsFiniteFloat(reservoir.WeightSum) || reservoir.WeightSum < 0.0f)
        {
            reservoir.WeightSum = 0.0f;
            clean = false;
        }
        if (!ReSTIRIsFiniteFloat(reservoir.TargetPdf) || reservoir.TargetPdf < 0.0f)
        {
            reservoir.TargetPdf = 0.0f;
            clean = false;
        }
        if (!ReSTIRIsFiniteFloat(reservoir.FinalWeight) || reservoir.FinalWeight < 0.0f)
        {
            reservoir.FinalWeight = 0.0f;
            clean = false;
        }

        if (reservoir.SelectedLightIndex == RESTIR_INVALID_LIGHT_INDEX || reservoir.TargetPdf <= 0.0f || reservoir.M == 0u)
        {
            if (reservoir.WeightSum != 0.0f || reservoir.FinalWeight != 0.0f || reservoir.TargetPdf != 0.0f)
                clean = false;
            reservoir.SelectedLightIndex = RESTIR_INVALID_LIGHT_INDEX;
            reservoir.WeightSum = 0.0f;
            reservoir.TargetPdf = 0.0f;
            reservoir.FinalWeight = 0.0f;
            reservoir.M = (std::min)(reservoir.M, clampedLimit);
            reservoir.Flags &= ~RESTIR_FLAG_VALID;
            return clean;
        }

        if (reservoir.M > clampedLimit)
        {
            reservoir.M = clampedLimit;
            clean = false;
        }
        if (maxWeightClamp > 0.0f && reservoir.FinalWeight > maxWeightClamp)
        {
            reservoir.FinalWeight = maxWeightClamp;
            clean = false;
        }
        if (maxWeightClamp > 0.0f)
        {
            const f32 maxWeightSum = maxWeightClamp * (std::max)(reservoir.TargetPdf, 1.0e-6f) * static_cast<f32>((std::max)(reservoir.M, 1u));
            if (reservoir.WeightSum > maxWeightSum)
            {
                reservoir.WeightSum = maxWeightSum;
                clean = false;
            }
        }
        reservoir.Flags |= RESTIR_FLAG_VALID;
        return clean;
    }

    bool SanitizeReservoir(
        ReSTIRGIReservoir& reservoir,
        uint32 temporalHistoryLimit,
        f32 maxWeightClamp) noexcept
    {
        bool clean = true;
        const uint32 clampedLimit = std::clamp(temporalHistoryLimit, 1u, RESTIR_MAX_TEMPORAL_HISTORY);

        if (!ReSTIRIsFiniteVec3(reservoir.SamplePosition))
        {
            reservoir.SamplePosition = vec3(0.0f);
            clean = false;
        }
        if (!ReSTIRIsFiniteVec3(reservoir.SampleNormal) || glm::dot(reservoir.SampleNormal, reservoir.SampleNormal) <= 1.0e-12f)
        {
            reservoir.SampleNormal = vec3(0.0f, 1.0f, 0.0f);
            clean = false;
        }
        else
        {
            reservoir.SampleNormal = glm::normalize(reservoir.SampleNormal);
        }
        if (!ReSTIRIsFiniteVec3(reservoir.SampleRadiance))
        {
            reservoir.SampleRadiance = vec3(0.0f);
            clean = false;
        }
        else
        {
            if (reservoir.SampleRadiance.x < 0.0f || reservoir.SampleRadiance.y < 0.0f || reservoir.SampleRadiance.z < 0.0f)
                clean = false;
            reservoir.SampleRadiance = glm::max(reservoir.SampleRadiance, vec3(0.0f));
        }

        if (!ReSTIRIsFiniteFloat(reservoir.WeightSum) || reservoir.WeightSum < 0.0f)
        {
            reservoir.WeightSum = 0.0f;
            clean = false;
        }
        if (!ReSTIRIsFiniteFloat(reservoir.TargetPdf) || reservoir.TargetPdf < 0.0f)
        {
            reservoir.TargetPdf = 0.0f;
            clean = false;
        }
        if (!ReSTIRIsFiniteFloat(reservoir.FinalWeight) || reservoir.FinalWeight < 0.0f)
        {
            reservoir.FinalWeight = 0.0f;
            clean = false;
        }

        if (reservoir.TargetPdf <= 0.0f || reservoir.M == 0u)
        {
            if (reservoir.WeightSum != 0.0f || reservoir.FinalWeight != 0.0f || reservoir.TargetPdf != 0.0f)
                clean = false;
            reservoir.WeightSum = 0.0f;
            reservoir.TargetPdf = 0.0f;
            reservoir.FinalWeight = 0.0f;
            reservoir.M = (std::min)(reservoir.M, clampedLimit);
            reservoir.Flags &= ~RESTIR_FLAG_VALID;
            return clean;
        }

        if (reservoir.M > clampedLimit)
        {
            reservoir.M = clampedLimit;
            clean = false;
        }
        if (maxWeightClamp > 0.0f && reservoir.FinalWeight > maxWeightClamp)
        {
            reservoir.FinalWeight = maxWeightClamp;
            clean = false;
        }
        if (maxWeightClamp > 0.0f)
        {
            const f32 maxWeightSum = maxWeightClamp * (std::max)(reservoir.TargetPdf, 1.0e-6f) * static_cast<f32>((std::max)(reservoir.M, 1u));
            if (reservoir.WeightSum > maxWeightSum)
            {
                reservoir.WeightSum = maxWeightSum;
                clean = false;
            }
        }
        reservoir.Flags |= RESTIR_FLAG_VALID;
        return clean;
    }

    bool UpdateReservoir(
        ReSTIRDIReservoir& reservoir,
        uint32 lightIndex,
        f32 targetPdf,
        f32 weight,
        uint32 sampleSeed,
        uint32& rngState,
        uint32 candidateM) noexcept
    {
        reservoir.M += candidateM;
        if (lightIndex == RESTIR_INVALID_LIGHT_INDEX || !ReSTIRIsFiniteFloat(weight) || weight <= 0.0f || !ReSTIRIsFiniteFloat(targetPdf) || targetPdf <= 0.0f)
            return false;

        if (!ReSTIRIsFiniteFloat(reservoir.WeightSum) || reservoir.WeightSum < 0.0f)
            reservoir.WeightSum = 0.0f;

        reservoir.WeightSum += weight;
        const f32 r = ReSTIRNextRand(rngState);
        if (r * reservoir.WeightSum < weight)
        {
            reservoir.SelectedLightIndex = lightIndex;
            reservoir.TargetPdf = targetPdf;
            reservoir.SampleSeed = sampleSeed;
            reservoir.Flags |= RESTIR_FLAG_VALID;
            return true;
        }
        return false;
    }

    bool UpdateReservoir(
        ReSTIRGIReservoir& reservoir,
        const vec3& samplePosition,
        const vec3& sampleNormal,
        const vec3& sampleRadiance,
        f32 targetPdf,
        f32 weight,
        uint32 sampleSeed,
        uint32& rngState,
        uint32 candidateM) noexcept
    {
        reservoir.M += candidateM;
        if (!ReSTIRIsFiniteFloat(weight) || weight <= 0.0f || !ReSTIRIsFiniteFloat(targetPdf) || targetPdf <= 0.0f ||
            !ReSTIRIsFiniteVec3(samplePosition) || !ReSTIRIsFiniteVec3(sampleRadiance))
        {
            return false;
        }

        if (!ReSTIRIsFiniteFloat(reservoir.WeightSum) || reservoir.WeightSum < 0.0f)
            reservoir.WeightSum = 0.0f;

        reservoir.WeightSum += weight;
        const f32 r = ReSTIRNextRand(rngState);
        if (r * reservoir.WeightSum < weight)
        {
            reservoir.SamplePosition = samplePosition;
            reservoir.SampleNormal = ReSTIRSafeNormalize(sampleNormal, vec3(0.0f, 1.0f, 0.0f));
            reservoir.SampleRadiance = glm::max(sampleRadiance, vec3(0.0f));
            reservoir.TargetPdf = targetPdf;
            reservoir.SampleSeed = sampleSeed;
            reservoir.Flags |= RESTIR_FLAG_VALID;
            return true;
        }
        return false;
    }

    void FinalizeReservoir(
        ReSTIRDIReservoir& reservoir,
        bool misWeighted,
        uint32 temporalHistoryLimit,
        f32 maxWeightClamp) noexcept
    {
        if (reservoir.SelectedLightIndex == RESTIR_INVALID_LIGHT_INDEX ||
            !ReSTIRIsFiniteFloat(reservoir.TargetPdf) || reservoir.TargetPdf <= 0.0f ||
            !ReSTIRIsFiniteFloat(reservoir.WeightSum) || reservoir.WeightSum <= 0.0f ||
            reservoir.M == 0u)
        {
            reservoir.SelectedLightIndex = RESTIR_INVALID_LIGHT_INDEX;
            reservoir.WeightSum = 0.0f;
            reservoir.TargetPdf = 0.0f;
            reservoir.FinalWeight = 0.0f;
            reservoir.Flags &= ~RESTIR_FLAG_VALID;
            SanitizeReservoir(reservoir, temporalHistoryLimit, maxWeightClamp);
            return;
        }

        const f32 denom = misWeighted
            ? reservoir.TargetPdf
            : (static_cast<f32>(reservoir.M) * reservoir.TargetPdf);
        reservoir.FinalWeight = (denom > 0.0f) ? (reservoir.WeightSum / denom) : 0.0f;
        SanitizeReservoir(reservoir, temporalHistoryLimit, maxWeightClamp);
    }

    void FinalizeReservoir(
        ReSTIRGIReservoir& reservoir,
        bool misWeighted,
        uint32 temporalHistoryLimit,
        f32 maxWeightClamp) noexcept
    {
        if (!ReSTIRIsFiniteFloat(reservoir.TargetPdf) || reservoir.TargetPdf <= 0.0f ||
            !ReSTIRIsFiniteFloat(reservoir.WeightSum) || reservoir.WeightSum <= 0.0f ||
            reservoir.M == 0u)
        {
            reservoir.WeightSum = 0.0f;
            reservoir.TargetPdf = 0.0f;
            reservoir.FinalWeight = 0.0f;
            reservoir.Flags &= ~RESTIR_FLAG_VALID;
            SanitizeReservoir(reservoir, temporalHistoryLimit, maxWeightClamp);
            return;
        }

        const f32 denom = misWeighted
            ? reservoir.TargetPdf
            : (static_cast<f32>(reservoir.M) * reservoir.TargetPdf);
        reservoir.FinalWeight = (denom > 0.0f) ? (reservoir.WeightSum / denom) : 0.0f;
        SanitizeReservoir(reservoir, temporalHistoryLimit, maxWeightClamp);
    }

    ReSTIRDIReservoir CombineReservoirs(
        std::span<const ReSTIRDIReservoir> inputs,
        std::span<const ReSTIRSurfacePoint> inputSurfaces,
        const ReSTIRSurfacePoint& canonicalSurface,
        std::span<const GPULight> lights,
        EReSTIRBiasCorrectionMode biasMode,
        uint32 temporalHistoryLimit,
        f32 maxWeightClamp,
        uint32& rngState) noexcept
    {
        ReSTIRDIReservoir combined{};
        if (inputs.empty() || !canonicalSurface.Valid || lights.empty())
            return combined;

        const uint32 clampedLimit = std::clamp(temporalHistoryLimit, 1u, RESTIR_MAX_TEMPORAL_HISTORY);
        const sizet count = inputs.size();

        auto getSurface = [&](sizet idx) -> const ReSTIRSurfacePoint&
        {
            return (idx < inputSurfaces.size()) ? inputSurfaces[idx] : canonicalSurface;
        };

        auto evalLightPdf = [&](uint32 lightIndex, const ReSTIRSurfacePoint& surf) -> f32
        {
            if (lightIndex >= lights.size())
                return 0.0f;
            return EvaluateDITargetPdf(lights[lightIndex], surf);
        };

        // Sanitize local copies of inputs with clamped confidence M
        std::vector<ReSTIRDIReservoir> cleanInputs(count);
        for (sizet i = 0u; i < count; ++i)
        {
            cleanInputs[i] = inputs[i];
            SanitizeReservoir(cleanInputs[i], clampedLimit, maxWeightClamp);
        }

        if (biasMode == EReSTIRBiasCorrectionMode::Basic)
        {
            for (sizet i = 0u; i < count; ++i)
            {
                const ReSTIRDIReservoir& r = cleanInputs[i];
                if (r.M == 0u)
                    continue;

                const f32 pHatQ = evalLightPdf(r.SelectedLightIndex, canonicalSurface);
                const f32 w = pHatQ * r.FinalWeight * static_cast<f32>(r.M);
                if (UpdateReservoir(combined, r.SelectedLightIndex, pHatQ, w, r.SampleSeed, rngState, r.M))
                    combined.Age = r.Age;
            }
            FinalizeReservoir(combined, false, clampedLimit, maxWeightClamp);
            return combined;
        }

        if (biasMode == EReSTIRBiasCorrectionMode::TalbotMIS)
        {
            // Generalized Talbot balance-heuristic MIS across all participating input domains
            for (sizet i = 0u; i < count; ++i)
            {
                const ReSTIRDIReservoir& r = cleanInputs[i];
                if (r.M == 0u)
                    continue;

                if (r.SelectedLightIndex >= lights.size() || r.FinalWeight <= 0.0f)
                {
                    combined.M += r.M;
                    continue;
                }

                const f32 pHatQ = evalLightPdf(r.SelectedLightIndex, canonicalSurface);
                if (pHatQ <= 0.0f)
                {
                    combined.M += r.M;
                    continue;
                }

                const f32 pHatSelf = evalLightPdf(r.SelectedLightIndex, getSurface(i));
                f32 misDenom = 0.0f;
                for (sizet j = 0u; j < count; ++j)
                {
                    if (cleanInputs[j].M == 0u)
                        continue;
                    const ReSTIRSurfacePoint& sJ = getSurface(j);
                    if (!sJ.Valid)
                        continue;
                    const f32 pHatJ = evalLightPdf(r.SelectedLightIndex, sJ);
                    misDenom += static_cast<f32>(cleanInputs[j].M) * pHatJ;
                }

                const f32 misWeight = (misDenom > 0.0f)
                    ? ((static_cast<f32>(r.M) * pHatSelf) / misDenom)
                    : 0.0f;
                const f32 w = misWeight * pHatQ * r.FinalWeight;
                if (UpdateReservoir(combined, r.SelectedLightIndex, pHatQ, w, r.SampleSeed, rngState, r.M))
                    combined.Age = r.Age;
            }
            FinalizeReservoir(combined, true, clampedLimit, maxWeightClamp);
            return combined;
        }

        // Pairwise MIS (Bitterli 2022, O(K) unbiased partition of unity)
        const ReSTIRDIReservoir& canonical = cleanInputs[0];
        uint32 validNeighborCount = 0u;
        for (sizet k = 1u; k < count; ++k)
        {
            if (cleanInputs[k].M > 0u && getSurface(k).Valid)
                ++validNeighborCount;
        }

        if (validNeighborCount == 0u)
        {
            const f32 pHatQ = evalLightPdf(canonical.SelectedLightIndex, canonicalSurface);
            const f32 w = pHatQ * canonical.FinalWeight;
            if (UpdateReservoir(combined, canonical.SelectedLightIndex, pHatQ, w, canonical.SampleSeed, rngState, canonical.M))
                combined.Age = canonical.Age;
            FinalizeReservoir(combined, true, clampedLimit, maxWeightClamp);
            return combined;
        }

        const f32 invK = 1.0f / static_cast<f32>(validNeighborCount);
        const f32 c0Norm = static_cast<f32>(canonical.M) * invK;
        const bool canonicalHasSample = (canonical.SelectedLightIndex < lights.size()) && (canonical.FinalWeight > 0.0f);
        const f32 pHatQ_y0 = canonicalHasSample ? evalLightPdf(canonical.SelectedLightIndex, canonicalSurface) : 0.0f;
        f32 m0 = 0.0f;

        for (sizet k = 1u; k < count; ++k)
        {
            const ReSTIRDIReservoir& rk = cleanInputs[k];
            const ReSTIRSurfacePoint& sk = getSurface(k);
            if (rk.M == 0u || !sk.Valid)
                continue;

            const f32 ck = static_cast<f32>(rk.M);
            if (rk.SelectedLightIndex < lights.size() && rk.FinalWeight > 0.0f)
            {
                const f32 pHatQ_yk = evalLightPdf(rk.SelectedLightIndex, canonicalSurface);
                const f32 pHatK_yk = evalLightPdf(rk.SelectedLightIndex, sk);
                const f32 denomK = ck * pHatK_yk + c0Norm * pHatQ_yk;
                const f32 mk = (denomK > 0.0f) ? (invK * (ck * pHatK_yk) / denomK) : 0.0f;
                const f32 wk = mk * pHatQ_yk * rk.FinalWeight;
                if (UpdateReservoir(combined, rk.SelectedLightIndex, pHatQ_yk, wk, rk.SampleSeed, rngState, rk.M))
                    combined.Age = rk.Age;
            }
            else
            {
                combined.M += rk.M;
            }

            if (canonicalHasSample && pHatQ_y0 > 0.0f)
            {
                const f32 pHatK_y0 = evalLightPdf(canonical.SelectedLightIndex, sk);
                const f32 denom0 = ck * pHatK_y0 + c0Norm * pHatQ_y0;
                m0 += (denom0 > 0.0f) ? (invK * (c0Norm * pHatQ_y0) / denom0) : invK;
            }
        }

        if (canonicalHasSample && pHatQ_y0 > 0.0f)
        {
            const f32 w0 = m0 * pHatQ_y0 * canonical.FinalWeight;
            if (UpdateReservoir(combined, canonical.SelectedLightIndex, pHatQ_y0, w0, canonical.SampleSeed, rngState, canonical.M))
                combined.Age = canonical.Age;
        }
        else
        {
            combined.M += canonical.M;
        }

        FinalizeReservoir(combined, true, clampedLimit, maxWeightClamp);
        return combined;
    }

    ReSTIRGIReservoir CombineReservoirs(
        std::span<const ReSTIRGIReservoir> inputs,
        std::span<const ReSTIRSurfacePoint> inputSurfaces,
        const ReSTIRSurfacePoint& canonicalSurface,
        EReSTIRBiasCorrectionMode biasMode,
        uint32 temporalHistoryLimit,
        f32 maxWeightClamp,
        uint32& rngState) noexcept
    {
        ReSTIRGIReservoir combined{};
        if (inputs.empty() || !canonicalSurface.Valid)
            return combined;

        const uint32 clampedLimit = std::clamp(temporalHistoryLimit, 1u, RESTIR_MAX_TEMPORAL_HISTORY);
        const sizet count = inputs.size();

        auto getSurface = [&](sizet idx) -> const ReSTIRSurfacePoint&
        {
            return (idx < inputSurfaces.size()) ? inputSurfaces[idx] : canonicalSurface;
        };

        std::vector<ReSTIRGIReservoir> cleanInputs(count);
        for (sizet i = 0u; i < count; ++i)
        {
            cleanInputs[i] = inputs[i];
            SanitizeReservoir(cleanInputs[i], clampedLimit, maxWeightClamp);
        }

        auto evalShiftedPdf = [&](const ReSTIRGIReservoir& r, const ReSTIRSurfacePoint& srcSurf, const ReSTIRSurfacePoint& dstSurf) -> f32
        {
            if (r.TargetPdf <= 0.0f || r.FinalWeight <= 0.0f)
                return 0.0f;
            const f32 basePdf = EvaluateGITargetPdf(r.SamplePosition, r.SampleRadiance, dstSurf);
            if (basePdf <= 0.0f)
                return 0.0f;
            const f32 j = ComputeReSTIRGIJacobian(dstSurf.Position, srcSurf.Position, r.SamplePosition, r.SampleNormal);
            return basePdf * j;
        };

        if (biasMode == EReSTIRBiasCorrectionMode::Basic)
        {
            for (sizet i = 0u; i < count; ++i)
            {
                const ReSTIRGIReservoir& r = cleanInputs[i];
                if (r.M == 0u)
                    continue;
                const f32 pHatQ = EvaluateGITargetPdf(r.SamplePosition, r.SampleRadiance, canonicalSurface);
                const f32 jacobian = ComputeReSTIRGIJacobian(canonicalSurface.Position, getSurface(i).Position, r.SamplePosition, r.SampleNormal);
                const f32 w = pHatQ * jacobian * r.FinalWeight * static_cast<f32>(r.M);
                if (UpdateReservoir(combined, r.SamplePosition, r.SampleNormal, r.SampleRadiance, pHatQ, w, r.SampleSeed, rngState, r.M))
                    combined.Age = r.Age;
            }
            FinalizeReservoir(combined, false, clampedLimit, maxWeightClamp);
            return combined;
        }

        if (biasMode == EReSTIRBiasCorrectionMode::TalbotMIS)
        {
            for (sizet i = 0u; i < count; ++i)
            {
                const ReSTIRGIReservoir& r = cleanInputs[i];
                if (r.M == 0u)
                    continue;
                if (r.TargetPdf <= 0.0f || r.FinalWeight <= 0.0f)
                {
                    combined.M += r.M;
                    continue;
                }

                const ReSTIRSurfacePoint& srcSurf = getSurface(i);
                const f32 pHatQ = EvaluateGITargetPdf(r.SamplePosition, r.SampleRadiance, canonicalSurface);
                const f32 jacToQ = ComputeReSTIRGIJacobian(canonicalSurface.Position, srcSurf.Position, r.SamplePosition, r.SampleNormal);
                if (pHatQ <= 0.0f || jacToQ <= 0.0f)
                {
                    combined.M += r.M;
                    continue;
                }

                const f32 pHatSelf = EvaluateGITargetPdf(r.SamplePosition, r.SampleRadiance, srcSurf);
                f32 misDenom = 0.0f;
                for (sizet j = 0u; j < count; ++j)
                {
                    if (cleanInputs[j].M == 0u)
                        continue;
                    const ReSTIRSurfacePoint& sJ = getSurface(j);
                    if (!sJ.Valid)
                        continue;
                    const f32 pHatJ = (j == i) ? pHatSelf : evalShiftedPdf(r, srcSurf, sJ);
                    misDenom += static_cast<f32>(cleanInputs[j].M) * pHatJ;
                }

                const f32 misWeight = (misDenom > 0.0f)
                    ? ((static_cast<f32>(r.M) * pHatSelf) / misDenom)
                    : 0.0f;
                const f32 w = misWeight * pHatQ * jacToQ * r.FinalWeight;
                if (UpdateReservoir(combined, r.SamplePosition, r.SampleNormal, r.SampleRadiance, pHatQ, w, r.SampleSeed, rngState, r.M))
                    combined.Age = r.Age;
            }
            FinalizeReservoir(combined, true, clampedLimit, maxWeightClamp);
            return combined;
        }

        // Pairwise MIS for GI
        const ReSTIRGIReservoir& canonical = cleanInputs[0];
        uint32 validNeighborCount = 0u;
        for (sizet k = 1u; k < count; ++k)
        {
            if (cleanInputs[k].M > 0u && getSurface(k).Valid)
                ++validNeighborCount;
        }

        if (validNeighborCount == 0u)
        {
            const f32 pHatQ = EvaluateGITargetPdf(canonical.SamplePosition, canonical.SampleRadiance, canonicalSurface);
            const f32 w = pHatQ * canonical.FinalWeight;
            if (UpdateReservoir(combined, canonical.SamplePosition, canonical.SampleNormal, canonical.SampleRadiance, pHatQ, w, canonical.SampleSeed, rngState, canonical.M))
                combined.Age = canonical.Age;
            FinalizeReservoir(combined, true, clampedLimit, maxWeightClamp);
            return combined;
        }

        const f32 invK = 1.0f / static_cast<f32>(validNeighborCount);
        const f32 c0Norm = static_cast<f32>(canonical.M) * invK;
        const bool canonicalHasSample = (canonical.TargetPdf > 0.0f) && (canonical.FinalWeight > 0.0f);
        const f32 pHatQ_y0 = canonicalHasSample ? EvaluateGITargetPdf(canonical.SamplePosition, canonical.SampleRadiance, canonicalSurface) : 0.0f;
        f32 m0 = 0.0f;

        for (sizet k = 1u; k < count; ++k)
        {
            const ReSTIRGIReservoir& rk = cleanInputs[k];
            const ReSTIRSurfacePoint& sk = getSurface(k);
            if (rk.M == 0u || !sk.Valid)
                continue;

            const f32 ck = static_cast<f32>(rk.M);
            if (rk.TargetPdf > 0.0f && rk.FinalWeight > 0.0f)
            {
                const f32 pHatQ_yk = EvaluateGITargetPdf(rk.SamplePosition, rk.SampleRadiance, canonicalSurface);
                const f32 jacKToQ = ComputeReSTIRGIJacobian(canonicalSurface.Position, sk.Position, rk.SamplePosition, rk.SampleNormal);
                const f32 shiftedQ = pHatQ_yk * jacKToQ;
                const f32 pHatK_yk = EvaluateGITargetPdf(rk.SamplePosition, rk.SampleRadiance, sk);
                const f32 denomK = ck * pHatK_yk + c0Norm * shiftedQ;
                const f32 mk = (denomK > 0.0f) ? (invK * (ck * pHatK_yk) / denomK) : 0.0f;
                const f32 wk = mk * shiftedQ * rk.FinalWeight;
                if (UpdateReservoir(combined, rk.SamplePosition, rk.SampleNormal, rk.SampleRadiance, pHatQ_yk, wk, rk.SampleSeed, rngState, rk.M))
                    combined.Age = rk.Age;
            }
            else
            {
                combined.M += rk.M;
            }

            if (canonicalHasSample && pHatQ_y0 > 0.0f)
            {
                const f32 pHatK_y0 = evalShiftedPdf(canonical, canonicalSurface, sk);
                const f32 denom0 = ck * pHatK_y0 + c0Norm * pHatQ_y0;
                m0 += (denom0 > 0.0f) ? (invK * (c0Norm * pHatQ_y0) / denom0) : invK;
            }
        }

        if (canonicalHasSample && pHatQ_y0 > 0.0f)
        {
            const f32 w0 = m0 * pHatQ_y0 * canonical.FinalWeight;
            if (UpdateReservoir(combined, canonical.SamplePosition, canonical.SampleNormal, canonical.SampleRadiance, pHatQ_y0, w0, canonical.SampleSeed, rngState, canonical.M))
                combined.Age = canonical.Age;
        }
        else
        {
            combined.M += canonical.M;
        }

        FinalizeReservoir(combined, true, clampedLimit, maxWeightClamp);
        return combined;
    }

    // -------------------------------------------------------------------------
    // Temporal Disocclusion & Neighbor Rejection
    // -------------------------------------------------------------------------
    bool IsTemporalNeighborValid(
        const ReSTIRTemporalQuery& query,
        const ReSTIRParams& params,
        vec2* outPrevUV,
        glm::ivec2* outPrevPixel) noexcept
    {
        if (!ReSTIRIsFiniteFloat(query.CurrentUV.x) || !ReSTIRIsFiniteFloat(query.CurrentUV.y) ||
            !ReSTIRIsFiniteFloat(query.MotionVector.x) || !ReSTIRIsFiniteFloat(query.MotionVector.y) ||
            !ReSTIRIsFiniteFloat(query.CurrentLinearDepth) || !ReSTIRIsFiniteFloat(query.PrevLinearDepth))
        {
            return false;
        }

        if (params.MotionRejectionThreshold > 0.0f)
        {
            const f32 motionLen = glm::length(query.MotionVector);
            if (!std::isfinite(motionLen) || motionLen > params.MotionRejectionThreshold)
                return false;
        }

        const vec2 prevUV = query.CurrentUV - query.MotionVector;
        if (outPrevUV)
            *outPrevUV = prevUV;

        if (prevUV.x < 0.0f || prevUV.x >= 1.0f || prevUV.y < 0.0f || prevUV.y >= 1.0f)
            return false;

        const uint32 resW = (std::max)(query.Resolution.x, 1u);
        const uint32 resH = (std::max)(query.Resolution.y, 1u);
        const glm::ivec2 prevPixel(
            std::clamp(static_cast<int32>(std::floor(prevUV.x * static_cast<f32>(resW))), 0, static_cast<int32>(resW) - 1),
            std::clamp(static_cast<int32>(std::floor(prevUV.y * static_cast<f32>(resH))), 0, static_cast<int32>(resH) - 1));
        if (outPrevPixel)
            *outPrevPixel = prevPixel;

        if (query.CurrentLinearDepth <= 0.0f || query.PrevLinearDepth <= 0.0f)
            return false;

        const f32 relDepthDiff = std::abs(query.CurrentLinearDepth - query.PrevLinearDepth) /
            (std::max)(query.CurrentLinearDepth, 1.0e-4f);
        if (relDepthDiff > (std::max)(params.DepthRejectionThreshold, 0.0f))
            return false;

        const vec3 currN = ReSTIRSafeNormalize(query.CurrentNormal, vec3(0.0f));
        const vec3 prevN = ReSTIRSafeNormalize(query.PrevNormal, vec3(0.0f));
        if (glm::dot(currN, currN) <= 0.5f || glm::dot(prevN, prevN) <= 0.5f)
            return false;

        if (glm::dot(currN, prevN) < params.NormalRejectionCos)
            return false;

        if (query.PrevReservoirM == 0u)
            return false;

        if (params.MaxReservoirAge > 0u && query.PrevReservoirAge >= params.MaxReservoirAge)
            return false;

        return true;
    }

    // -------------------------------------------------------------------------
    // ReSTIRManager
    // -------------------------------------------------------------------------
    void ReSTIRManager::SetGlobalEnabled(bool enabled) noexcept
    {
        g_ReSTIRGlobalEnabled.store(enabled, std::memory_order_release);
    }

    bool ReSTIRManager::IsGlobalEnabled() noexcept
    {
        return g_ReSTIRGlobalEnabled.load(std::memory_order_acquire);
    }

    ReSTIRManager::~ReSTIRManager()
    {
        Free();
    }

    EResult ReSTIRManager::Initialize(const ReSTIRConfig& config, RHI* rhi)
    {
        Free();
        SetConfig(config);
        m_RHI = rhi;
        m_Initialized = true;
        m_HistoryValid = false;
        m_FrameIndex = 0u;
        m_Stats = {};
        return EResult::Success;
    }

    void ReSTIRManager::ShutdownGPU()
    {
        for (auto*& buf : m_DIReservoirBuffers)
            Safe_Release(buf);
        Safe_Release(m_DITemporalBuffer);
        for (auto*& buf : m_GIReservoirBuffers)
            Safe_Release(buf);
        Safe_Release(m_DirectLightingTex);
        Safe_Release(m_IndirectLightingTex);
        Safe_Release(m_PrevDepthTex);
        Safe_Release(m_PrevNormalTex);
        m_GpuWidth = 0u;
        m_GpuHeight = 0u;
        m_GpuAllocatedDI = false;
        m_GpuAllocatedGI = false;
        m_HistoryValid = false;
        m_FrameIndex = 0u;
        m_PingPongIndex = 0u;
    }

    void ReSTIRManager::Free()
    {
        ShutdownGPU();
        m_DiTemporalPipeline = nullptr;
        m_DiSpatialPipeline = nullptr;
        m_GiResamplePipeline = nullptr;
        m_CompositePipeline = nullptr;
        m_RHI = nullptr;
        m_PipelineFailed = false;
        m_Initialized = false;
        m_Stats = {};
    }

    void ReSTIRManager::ResetHistory() noexcept
    {
        m_HistoryValid = false;
        m_FrameIndex = 0u;
    }

    bool ReSTIRManager::CanUseGPU()
    {
        if (!m_Initialized || !m_RHI || m_PipelineFailed)
            return false;
        if (IsFailure(EnsureGPUPipelines()))
        {
            m_PipelineFailed = true;
            return false;
        }
        return true;
    }

    EResult ReSTIRManager::EnsureGPUPipelines()
    {
        if (!m_RHI)
            return EResult::Fail;
        if (IsFailure(ReSTIREnsureComputePipeline(L"Resources/Shader/restirDiTemporalCS", L"restirDiTemporalCS.cso", m_DiTemporalPipeline)))
            return EResult::Fail;
        if (IsFailure(ReSTIREnsureComputePipeline(L"Resources/Shader/restirDiSpatialCS", L"restirDiSpatialCS.cso", m_DiSpatialPipeline)))
            return EResult::Fail;
        if (IsFailure(ReSTIREnsureComputePipeline(L"Resources/Shader/restirGiResampleCS", L"restirGiResampleCS.cso", m_GiResamplePipeline)))
            return EResult::Fail;
        if (IsFailure(ReSTIREnsureComputePipeline(L"Resources/Shader/restirCompositeCS", L"restirCompositeCS.cso", m_CompositePipeline)))
            return EResult::Fail;
        return EResult::Success;
    }

    bool ReSTIRManager::EnsureGpuResources(RHI* rhi, uint32 width, uint32 height, RHITexture* depthTex, RHITexture* normalTex)
    {
        if (!rhi || width == 0u || height == 0u || !depthTex || !normalTex)
            return false;
        m_RHI = rhi;
        if (!CanUseGPU())
            return false;

        const bool wantDI = m_Config.EnableDI;
        const bool wantGI = m_Config.EnableGI;
        if (!wantDI && !wantGI)
            return false;

        if (m_GpuWidth != width || m_GpuHeight != height || m_GpuAllocatedDI != wantDI || m_GpuAllocatedGI != wantGI)
        {
            ShutdownGPU();
            const uint64 pixelCount = static_cast<uint64>(width) * static_cast<uint64>(height);
            if (pixelCount == 0u || pixelCount > (4096ull * 4096ull))
                return false;

            RHITextureDesc colorDesc{};
            colorDesc.width = width;
            colorDesc.height = height;
            colorDesc.format = ETextureFormat::R16G16B16A16_FLOAT;
            colorDesc.dimension = ETextureDimension::Texture2D;
            colorDesc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;

            RHITextureDesc prevDepthDesc{};
            prevDepthDesc.width = width;
            prevDepthDesc.height = height;
            prevDepthDesc.format = depthTex->GetFormat();
            prevDepthDesc.dimension = ETextureDimension::Texture2D;
            prevDepthDesc.usage = ETextureUsage::Sampler | ETextureUsage::DepthStencilTarget;

            RHITextureDesc prevNormalDesc{};
            prevNormalDesc.width = width;
            prevNormalDesc.height = height;
            prevNormalDesc.format = normalTex->GetFormat();
            prevNormalDesc.dimension = ETextureDimension::Texture2D;
            prevNormalDesc.usage = ETextureUsage::Sampler;

            m_PrevDepthTex = rhi->CreateTexture(prevDepthDesc);
            m_PrevNormalTex = rhi->CreateTexture(prevNormalDesc);
            if (!m_PrevDepthTex || !m_PrevNormalTex)
            {
                ShutdownGPU();
                return false;
            }

            if (wantDI)
            {
                const uint32 diBytes = static_cast<uint32>(pixelCount * sizeof(ReSTIRDIReservoir));
                m_DIReservoirBuffers[0] = rhi->CreateBuffer(nullptr, diBytes, sizeof(ReSTIRDIReservoir), ERHIBufferType::Storage);
                m_DIReservoirBuffers[1] = rhi->CreateBuffer(nullptr, diBytes, sizeof(ReSTIRDIReservoir), ERHIBufferType::Storage);
                m_DITemporalBuffer = rhi->CreateBuffer(nullptr, diBytes, sizeof(ReSTIRDIReservoir), ERHIBufferType::Storage);
                m_DirectLightingTex = rhi->CreateTexture(colorDesc);
                if (!m_DIReservoirBuffers[0] || !m_DIReservoirBuffers[1] || !m_DITemporalBuffer || !m_DirectLightingTex)
                {
                    ShutdownGPU();
                    return false;
                }
            }

            if (wantGI)
            {
                const uint32 giBytes = static_cast<uint32>(pixelCount * sizeof(ReSTIRGIReservoir));
                m_GIReservoirBuffers[0] = rhi->CreateBuffer(nullptr, giBytes, sizeof(ReSTIRGIReservoir), ERHIBufferType::Storage);
                m_GIReservoirBuffers[1] = rhi->CreateBuffer(nullptr, giBytes, sizeof(ReSTIRGIReservoir), ERHIBufferType::Storage);
                m_IndirectLightingTex = rhi->CreateTexture(colorDesc);
                if (!m_GIReservoirBuffers[0] || !m_GIReservoirBuffers[1] || !m_IndirectLightingTex)
                {
                    ShutdownGPU();
                    return false;
                }
            }

            m_GpuWidth = width;
            m_GpuHeight = height;
            m_GpuAllocatedDI = wantDI;
            m_GpuAllocatedGI = wantGI;
            m_HistoryValid = false;
            m_FrameIndex = 0u;
            m_PingPongIndex = 0u;
        }
        return true;
    }

    bool ReSTIRManager::DispatchGPU(RHI* rhi, const ReSTIRGpuInputs& inputs, ReSTIRGpuOutputs& outOutputs)
    {
        outOutputs = {};
        if (!rhi || !inputs.DepthTex || !inputs.NormalTex || !inputs.AlbedoTex)
            return false;
        if (!m_Initialized)
            Initialize(m_Config, rhi);
        if (!EnsureGpuResources(rhi, inputs.Width, inputs.Height, inputs.DepthTex, inputs.NormalTex))
            return false;

        const uint32 groupsX = (inputs.Width + 7u) / 8u;
        const uint32 groupsY = (inputs.Height + 7u) / 8u;
        const uint32 prevIdx = m_PingPongIndex ^ 1u;
        const uint32 currIdx = m_PingPongIndex;

        // FrameIndex == 0 when history is not yet populated so shaders never read uninitialized previous reservoirs.
        const uint32 effectiveFrameIndex = m_HistoryValid ? (m_FrameIndex + 1u) : 0u;
        const uint32 savedFrameIndex = m_FrameIndex;
        m_FrameIndex = effectiveFrameIndex;
        const ReSTIRParams params = BuildGPUParams(
            inputs.Width,
            inputs.Height,
            inputs.InvViewProj,
            inputs.PrevViewProj,
            inputs.CameraPos,
            inputs.LightCount,
            inputs.NearZ,
            inputs.FarZ,
            inputs.ProbeGridOrigin,
            inputs.ProbeGridBlend,
            inputs.ProbeGridSpacing);
        m_FrameIndex = savedFrameIndex;

        struct alignas(16) ReSTIRPrevCameraData
        {
            mat4 PrevInvViewProj{ 1.0f };
            vec4 PrevCameraPosAndPad{ 0.0f };
        };
        static_assert(sizeof(ReSTIRPrevCameraData) == 80u, "ReSTIRPrevCameraData must match HLSL b1, space3 layout.");
        ReSTIRPrevCameraData prevCamera{};
        prevCamera.PrevInvViewProj = inputs.PrevInvViewProj;
        prevCamera.PrevCameraPosAndPad = vec4(inputs.PrevCameraPos, 0.0f);

        bool anyExecuted = false;

        // 1. ReSTIR DI (Initial RIS + Temporal -> Spatial + Shading)
        if (m_Config.EnableDI && m_DIReservoirBuffers[currIdx] && m_DITemporalBuffer && m_DirectLightingTex)
        {
            const RHI::RHIResourceBarrier diTempPreBarriers[] = {
                { nullptr, m_DIReservoirBuffers[prevIdx], RHI::ERHIResourceState::ShaderResource },
                { nullptr, m_DITemporalBuffer, RHI::ERHIResourceState::UnorderedAccess }
            };
            rhi->BeginPassMetrics(L"ReSTIR_DI_Temporal");
            bool diOk = IsSuccess(rhi->ResourceBarriers(diTempPreBarriers, 2u)) &&
                IsSuccess(rhi->BindPipeline(m_DiTemporalPipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindConstantBuffer(&prevCamera, sizeof(prevCamera), 3)) &&
                IsSuccess(rhi->BindTexture(inputs.DepthTex, MAX_MATERIAL_TEXTURE_SLOTS + 0u)) &&
                IsSuccess(rhi->BindTexture(inputs.NormalTex, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                IsSuccess(rhi->BindTexture(inputs.AlbedoTex, MAX_MATERIAL_TEXTURE_SLOTS + 2u)) &&
                IsSuccess(rhi->BindTexture(inputs.MotionVectorsTex, MAX_MATERIAL_TEXTURE_SLOTS + 3u)) &&
                IsSuccess(rhi->BindTexture(m_HistoryValid ? m_PrevDepthTex : inputs.DepthTex, MAX_MATERIAL_TEXTURE_SLOTS + 4u)) &&
                IsSuccess(rhi->BindTexture(m_HistoryValid ? m_PrevNormalTex : inputs.NormalTex, MAX_MATERIAL_TEXTURE_SLOTS + 5u)) &&
                IsSuccess(rhi->BindStorageBuffer(m_DIReservoirBuffers[prevIdx], 1u)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(m_DITemporalBuffer, 0u)) &&
                IsSuccess(rhi->Dispatch(groupsX, groupsY, 1u));
            rhi->EndPassMetrics();

            (void)rhi->BindComputeStorageBuffer(nullptr, 0u);
            (void)rhi->BindStorageBuffer(nullptr, 1u);

            if (diOk)
            {
                const RHI::RHIResourceBarrier diSpatPreBarriers[] = {
                    { nullptr, m_DITemporalBuffer, RHI::ERHIResourceState::ShaderResource },
                    { nullptr, m_DIReservoirBuffers[currIdx], RHI::ERHIResourceState::UnorderedAccess }
                };
                const RHI::RHIResourceBarrier diSpatPostBarriers[] = {
                    { nullptr, m_DIReservoirBuffers[currIdx], RHI::ERHIResourceState::ShaderResource },
                    { m_DirectLightingTex, nullptr, RHI::ERHIResourceState::ShaderResource }
                };
                rhi->BeginPassMetrics(L"ReSTIR_DI_Spatial");
                diOk = IsSuccess(rhi->ResourceBarriers(diSpatPreBarriers, 2u)) &&
                    IsSuccess(rhi->BindPipeline(m_DiSpatialPipeline)) &&
                    IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                    IsSuccess(rhi->BindTexture(inputs.DepthTex, MAX_MATERIAL_TEXTURE_SLOTS + 0u)) &&
                    IsSuccess(rhi->BindTexture(inputs.NormalTex, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                    IsSuccess(rhi->BindTexture(inputs.AlbedoTex, MAX_MATERIAL_TEXTURE_SLOTS + 2u)) &&
                    IsSuccess(rhi->BindStorageBuffer(m_DITemporalBuffer, 1u)) &&
                    IsSuccess(rhi->BindComputeStorageBuffer(m_DIReservoirBuffers[currIdx], 0u)) &&
                    IsSuccess(rhi->BindComputeStorageTexture(m_DirectLightingTex, 0u)) &&
                    IsSuccess(rhi->Dispatch(groupsX, groupsY, 1u)) &&
                    IsSuccess(rhi->ResourceBarriers(diSpatPostBarriers, 2u));
                rhi->EndPassMetrics();
            }

            for (uint32 slot = 0u; slot <= 5u; ++slot)
                (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + slot);
            (void)rhi->BindStorageBuffer(nullptr, 1u);
            (void)rhi->BindComputeStorageBuffer(nullptr, 0u);
            (void)rhi->BindComputeStorageTexture(nullptr, 0u);

            if (diOk)
            {
                const uint32 idx = rhi->GetBindlessIndex(m_DirectLightingTex);
                if (idx != RHI::INVALID_BINDLESS_INDEX)
                {
                    outOutputs.DirectLightingTex = m_DirectLightingTex;
                    outOutputs.DirectBindlessIndex = idx;
                    anyExecuted = true;
                }
            }
        }

        // 2. ReSTIR GI (1-Bounce Screen-Space + Hemisphere Fallback + Spatiotemporal Resampling)
        // t12/t13, space3 are Texture2D null-safe slots (unlike t7/t10 which are TextureCube null slots in isLighting).
        if (m_Config.EnableGI && m_GIReservoirBuffers[currIdx] && m_IndirectLightingTex)
        {
            const RHI::RHIResourceBarrier giPreBarriers[] = {
                { nullptr, m_GIReservoirBuffers[prevIdx], RHI::ERHIResourceState::ShaderResource },
                { nullptr, m_GIReservoirBuffers[currIdx], RHI::ERHIResourceState::UnorderedAccess }
            };
            const RHI::RHIResourceBarrier giPostBarriers[] = {
                { nullptr, m_GIReservoirBuffers[currIdx], RHI::ERHIResourceState::ShaderResource },
                { m_IndirectLightingTex, nullptr, RHI::ERHIResourceState::ShaderResource }
            };
            rhi->BeginPassMetrics(L"ReSTIR_GI_Resample");
            const bool giOk = IsSuccess(rhi->ResourceBarriers(giPreBarriers, 2u)) &&
                IsSuccess(rhi->BindPipeline(m_GiResamplePipeline)) &&
                IsSuccess(rhi->BindConstantBuffer(&params, sizeof(params), 2)) &&
                IsSuccess(rhi->BindConstantBuffer(&prevCamera, sizeof(prevCamera), 3)) &&
                IsSuccess(rhi->BindTexture(inputs.DepthTex, MAX_MATERIAL_TEXTURE_SLOTS + 0u)) &&
                IsSuccess(rhi->BindTexture(inputs.NormalTex, MAX_MATERIAL_TEXTURE_SLOTS + 1u)) &&
                IsSuccess(rhi->BindTexture(inputs.AlbedoTex, MAX_MATERIAL_TEXTURE_SLOTS + 2u)) &&
                IsSuccess(rhi->BindTexture(inputs.MotionVectorsTex, MAX_MATERIAL_TEXTURE_SLOTS + 3u)) &&
                IsSuccess(rhi->BindTexture(m_HistoryValid ? m_PrevDepthTex : inputs.DepthTex, MAX_MATERIAL_TEXTURE_SLOTS + 4u)) &&
                IsSuccess(rhi->BindTexture(m_HistoryValid ? m_PrevNormalTex : inputs.NormalTex, MAX_MATERIAL_TEXTURE_SLOTS + 5u)) &&
                IsSuccess(rhi->BindTexture(inputs.PrevSceneColorTex, MAX_MATERIAL_TEXTURE_SLOTS + 12u)) &&
                IsSuccess(rhi->BindTexture(inputs.ProbeIrradianceTex, MAX_MATERIAL_TEXTURE_SLOTS + 13u)) &&
                IsSuccess(rhi->BindStorageBuffer(m_GIReservoirBuffers[prevIdx], 2u)) &&
                IsSuccess(rhi->BindComputeStorageBuffer(m_GIReservoirBuffers[currIdx], 0u)) &&
                IsSuccess(rhi->BindComputeStorageTexture(m_IndirectLightingTex, 0u)) &&
                IsSuccess(rhi->Dispatch(groupsX, groupsY, 1u)) &&
                IsSuccess(rhi->ResourceBarriers(giPostBarriers, 2u));
            rhi->EndPassMetrics();

            for (const uint32 slot : { 0u, 1u, 2u, 3u, 4u, 5u, 12u, 13u })
                (void)rhi->BindTexture(nullptr, MAX_MATERIAL_TEXTURE_SLOTS + slot);
            (void)rhi->BindStorageBuffer(nullptr, 2u);
            (void)rhi->BindComputeStorageBuffer(nullptr, 0u);
            (void)rhi->BindComputeStorageTexture(nullptr, 0u);

            if (giOk)
            {
                const uint32 idx = rhi->GetBindlessIndex(m_IndirectLightingTex);
                if (idx != RHI::INVALID_BINDLESS_INDEX)
                {
                    outOutputs.IndirectLightingTex = m_IndirectLightingTex;
                    outOutputs.IndirectBindlessIndex = idx;
                    anyExecuted = true;
                }
            }
        }

        if (anyExecuted)
        {
            (void)rhi->CopyTexture(inputs.DepthTex, m_PrevDepthTex);
            (void)rhi->CopyTexture(inputs.NormalTex, m_PrevNormalTex);
            m_PingPongIndex ^= 1u;
            m_HistoryValid = true;
            m_FrameIndex = effectiveFrameIndex + 1u;
        }
        return anyExecuted;
    }

    void ReSTIRManager::SetConfig(const ReSTIRConfig& config) noexcept
    {
        m_Config = config;
        m_Config.InitialCandidateCount = std::clamp(m_Config.InitialCandidateCount, 1u, RESTIR_MAX_INITIAL_CANDIDATES);
        m_Config.TemporalHistoryLimit = std::clamp(m_Config.TemporalHistoryLimit, 1u, RESTIR_MAX_TEMPORAL_HISTORY);
        m_Config.SpatialNeighborCount = std::clamp(m_Config.SpatialNeighborCount, 0u, RESTIR_MAX_SPATIAL_NEIGHBORS);
        m_Config.SpatialRadius = std::clamp(m_Config.SpatialRadius, 1.0f, 64.0f);
        m_Config.DepthRejectionThreshold = std::clamp(m_Config.DepthRejectionThreshold, 0.001f, 1.0f);
        m_Config.NormalRejectionCos = std::clamp(m_Config.NormalRejectionCos, -1.0f, 0.9999f);
        m_Config.MotionRejectionThreshold = std::clamp(m_Config.MotionRejectionThreshold, 0.0f, 2.0f);
        m_Config.MaxWeightClamp = (std::max)(m_Config.MaxWeightClamp, 0.0f);
    }

    void ReSTIRManager::BeginFrame(uint32 frameIndex) noexcept
    {
        m_FrameIndex = frameIndex;
        m_Stats = {};
        m_Stats.FrameIndex = frameIndex;
    }

    ReSTIRParams ReSTIRManager::BuildGPUParams(
        uint32 width,
        uint32 height,
        const mat4& invViewProj,
        const mat4& prevViewProj,
        const vec3& cameraWorldPos,
        uint32 lightCount,
        f32 nearZ,
        f32 farZ,
        const vec3& probeGridOrigin,
        f32 probeGridBlend,
        const vec3& probeGridSpacing) const noexcept
    {
        ReSTIRParams params{};
        const uint32 safeW = (std::max)(width, 1u);
        const uint32 safeH = (std::max)(height, 1u);

        params.InvViewProj = invViewProj;
        params.PrevViewProj = prevViewProj;
        params.CameraPosAndNear = vec4(cameraWorldPos, (std::max)(nearZ, 1.0e-4f));
        params.InvResolutionAndFar = vec4(
            1.0f / static_cast<f32>(safeW),
            1.0f / static_cast<f32>(safeH),
            (std::max)(farZ, nearZ + 1.0f),
            (std::max)(m_Config.GIIntensity, 0.0f));
        params.Resolution = glm::uvec2(safeW, safeH);
        params.FrameIndex = m_FrameIndex;
        params.InitialCandidateCount = m_Config.InitialCandidateCount;
        params.TemporalHistoryLimit = m_Config.TemporalHistoryLimit;
        params.SpatialNeighborCount = m_Config.SpatialNeighborCount;
        params.SpatialRadius = m_Config.SpatialRadius;
        params.DepthRejectionThreshold = m_Config.DepthRejectionThreshold;
        params.NormalRejectionCos = m_Config.NormalRejectionCos;
        params.BiasCorrectionMode = static_cast<uint32>(m_Config.BiasCorrectionMode);
        params.EnableDI = m_Config.EnableDI ? 1u : 0u;
        params.EnableGI = m_Config.EnableGI ? 1u : 0u;
        params.LightCount = lightCount;
        params.MaxReservoirAge = m_Config.MaxReservoirAge;
        params.MaxWeightClamp = m_Config.MaxWeightClamp;
        params.MotionRejectionThreshold = m_Config.MotionRejectionThreshold;
        params.ProbeGridOriginAndBlend = vec4(probeGridOrigin, std::clamp(probeGridBlend, 0.0f, 1.0f));
        params.ProbeGridSpacingAndScale = vec4(glm::max(probeGridSpacing, vec3(1.0e-3f)), (std::max)(m_Config.GIBounceScale, 0.0f));
        return params;
    }

    ReSTIRDIReservoir ReSTIRManager::SampleInitialDIReservoirCPU(
        const ReSTIRSurfacePoint& surface,
        std::span<const GPULight> lights,
        uint32 pixelX,
        uint32 pixelY,
        uint32 frameIndex) const noexcept
    {
        ReSTIRDIReservoir reservoir{};
        if (!surface.Valid || lights.empty())
            return reservoir;

        uint32 rng = ReSTIRInitRng(pixelX, pixelY, frameIndex, 1u);
        const uint32 lightCount = static_cast<uint32>(lights.size());
        const uint32 candidateCount = std::clamp(m_Config.InitialCandidateCount, 1u, RESTIR_MAX_INITIAL_CANDIDATES);
        const f32 invSourcePdf = static_cast<f32>(lightCount);

        for (uint32 c = 0u; c < candidateCount; ++c)
        {
            const uint32 rawIdx = static_cast<uint32>(ReSTIRNextRand(rng) * static_cast<f32>(lightCount));
            const uint32 lightIdx = (std::min)(rawIdx, lightCount - 1u);
            const f32 pHat = EvaluateDITargetPdf(lights[lightIdx], surface);
            const f32 risWeight = pHat * invSourcePdf;
            const uint32 sampleSeed = ReSTIRPcgNext(rng);
            UpdateReservoir(reservoir, lightIdx, pHat, risWeight, sampleSeed, rng, 1u);
        }

        // Initial RIS uses M = candidateCount uniform samples; clamp final M to TemporalHistoryLimit after computing W.
        const f32 denom = static_cast<f32>(reservoir.M) * reservoir.TargetPdf;
        reservoir.FinalWeight = (denom > 0.0f && reservoir.WeightSum > 0.0f) ? (reservoir.WeightSum / denom) : 0.0f;
        reservoir.Age = 0u;
        SanitizeReservoir(reservoir, m_Config.TemporalHistoryLimit, m_Config.MaxWeightClamp);
        return reservoir;
    }

    ReSTIRDIReservoir ReSTIRManager::ResampleTemporalDIReservoirCPU(
        const ReSTIRDIReservoir& currentReservoir,
        const ReSTIRSurfacePoint& currentSurface,
        const ReSTIRDIReservoir& prevReservoir,
        const ReSTIRSurfacePoint& prevSurface,
        const ReSTIRTemporalQuery& temporalQuery,
        std::span<const GPULight> lights,
        uint32 pixelX,
        uint32 pixelY,
        uint32 frameIndex) noexcept
    {
        m_Stats.ActiveLightCount = static_cast<uint32>(lights.size());
        ReSTIRParams params = BuildGPUParams(
            temporalQuery.Resolution.x,
            temporalQuery.Resolution.y,
            mat4(1.0f),
            mat4(1.0f),
            vec3(0.0f),
            static_cast<uint32>(lights.size()));

        ReSTIRDIReservoir currClean = currentReservoir;
        if (!SanitizeReservoir(currClean, m_Config.TemporalHistoryLimit, m_Config.MaxWeightClamp))
            ++m_Stats.SanitizedReservoirs;

        if (!IsTemporalNeighborValid(temporalQuery, params))
        {
            ++m_Stats.TemporalRejectedPixels;
            currClean.Flags |= RESTIR_FLAG_DISOCCLUDED;
            currClean.Age = 0u;
            m_Stats.MaxObservedWeight = (std::max)(m_Stats.MaxObservedWeight, currClean.FinalWeight);
            return currClean;
        }

        ++m_Stats.TemporalAcceptedPixels;
        ReSTIRDIReservoir prevClean = prevReservoir;
        if (!SanitizeReservoir(prevClean, m_Config.TemporalHistoryLimit, m_Config.MaxWeightClamp))
            ++m_Stats.SanitizedReservoirs;

        // Clamp historical M before combination so previous history never dominates fresh samples.
        prevClean.M = (std::min)(prevClean.M, m_Config.TemporalHistoryLimit);
        prevClean.Age = prevClean.Age + 1u;

        const ReSTIRDIReservoir pair[2] = { currClean, prevClean };
        const ReSTIRSurfacePoint surfs[2] = { currentSurface, prevSurface };
        uint32 rng = ReSTIRInitRng(pixelX, pixelY, frameIndex, 2u);
        ReSTIRDIReservoir out = CombineReservoirs(
            pair,
            surfs,
            currentSurface,
            lights,
            m_Config.BiasCorrectionMode,
            m_Config.TemporalHistoryLimit,
            m_Config.MaxWeightClamp,
            rng);

        m_HistoryValid = true;
        m_Stats.MaxObservedWeight = (std::max)(m_Stats.MaxObservedWeight, out.FinalWeight);
        return out;
    }

    ReSTIRDIReservoir ReSTIRManager::ResampleSpatialDIReservoirCPU(
        std::span<const ReSTIRDIReservoir> neighborhoodReservoirs,
        std::span<const ReSTIRSurfacePoint> neighborhoodSurfaces,
        const ReSTIRSurfacePoint& canonicalSurface,
        std::span<const GPULight> lights,
        uint32 pixelX,
        uint32 pixelY,
        uint32 frameIndex) noexcept
    {
        uint32 rng = ReSTIRInitRng(pixelX, pixelY, frameIndex, 3u);
        ReSTIRDIReservoir out = CombineReservoirs(
            neighborhoodReservoirs,
            neighborhoodSurfaces,
            canonicalSurface,
            lights,
            m_Config.BiasCorrectionMode,
            m_Config.TemporalHistoryLimit,
            m_Config.MaxWeightClamp,
            rng);
        m_Stats.MaxObservedWeight = (std::max)(m_Stats.MaxObservedWeight, out.FinalWeight);
        return out;
    }

    // -------------------------------------------------------------------------
    // RenderGraph 2.0 Integration
    // -------------------------------------------------------------------------
    ReSTIRGraphHandles ScheduleReSTIRPasses(RenderGraph& graph, const ReSTIRGraphDesc& desc)
    {
        ReSTIRGraphHandles handles{};
        const uint32 width = (std::max)(desc.ViewportWidth, 1u);
        const uint32 height = (std::max)(desc.ViewportHeight, 1u);
        const uint64 pixelCount = static_cast<uint64>(width) * static_cast<uint64>(height);

        handles.TemporalDIReservoirs = graph.CreateBuffer(
            "ReSTIR_TemporalDIReservoirs",
            RGBufferDesc{ pixelCount * sizeof(ReSTIRDIReservoir), sizeof(ReSTIRDIReservoir) });
        handles.SpatialDIReservoirs = graph.CreateBuffer(
            "ReSTIR_SpatialDIReservoirs",
            RGBufferDesc{ pixelCount * sizeof(ReSTIRDIReservoir), sizeof(ReSTIRDIReservoir) });
        handles.GIReservoirs = graph.CreateBuffer(
            "ReSTIR_GIReservoirs",
            RGBufferDesc{ pixelCount * sizeof(ReSTIRGIReservoir), sizeof(ReSTIRGIReservoir) });

        handles.DirectLightingOutput = graph.CreateTexture(
            "ReSTIR_DirectLighting",
            RGTextureDesc{ width, height, kReSTIRFormatRGBA16Float, 1u, 1u });
        handles.IndirectLightingOutput = graph.CreateTexture(
            "ReSTIR_IndirectLighting",
            RGTextureDesc{ width, height, kReSTIRFormatRGBA16Float, 1u, 1u });
        handles.CompositedLightingOutput = graph.CreateTexture(
            "ReSTIR_CompositedLighting",
            RGTextureDesc{ width, height, kReSTIRFormatRGBA16Float, 1u, 1u });

        // 1. ReSTIR_DI_InitialAndTemporal (Compute | PreferAsyncCompute)
        handles.DITemporalPassIndex = graph.AddPass(
            "ReSTIR_DI_InitialAndTemporal",
            ERGPassFlags::Compute | ERGPassFlags::PreferAsyncCompute,
            [&](RGPassBuilder& b)
            {
                if (desc.SceneDepth.IsValid())
                    b.Read(desc.SceneDepth, ERGResourceState::ShaderResource);
                if (desc.SceneNormal.IsValid())
                    b.Read(desc.SceneNormal, ERGResourceState::ShaderResource);
                if (desc.SceneAlbedo.IsValid())
                    b.Read(desc.SceneAlbedo, ERGResourceState::ShaderResource);
                if (desc.MotionVectors.IsValid())
                    b.Read(desc.MotionVectors, ERGResourceState::ShaderResource);
                if (desc.PrevSceneDepth.IsValid())
                    b.Read(desc.PrevSceneDepth, ERGResourceState::ShaderResource);
                if (desc.PrevSceneNormal.IsValid())
                    b.Read(desc.PrevSceneNormal, ERGResourceState::ShaderResource);
                if (desc.LightBuffer.IsValid())
                    b.Read(desc.LightBuffer, ERGResourceState::ShaderResource);
                if (desc.PrevDIReservoirs.IsValid())
                    b.Read(desc.PrevDIReservoirs, ERGResourceState::ShaderResource);

                handles.TemporalDIReservoirs = b.Write(handles.TemporalDIReservoirs, ERGResourceState::UnorderedAccess);
            },
            desc.OnDITemporal);

        // 2. ReSTIR_DI_Spatial (Compute on Direct queue)
        handles.DISpatialPassIndex = graph.AddPass(
            "ReSTIR_DI_Spatial",
            ERGPassFlags::Compute,
            [&](RGPassBuilder& b)
            {
                if (desc.SceneDepth.IsValid())
                    b.Read(desc.SceneDepth, ERGResourceState::ShaderResource);
                if (desc.SceneNormal.IsValid())
                    b.Read(desc.SceneNormal, ERGResourceState::ShaderResource);
                if (desc.SceneAlbedo.IsValid())
                    b.Read(desc.SceneAlbedo, ERGResourceState::ShaderResource);
                if (desc.LightBuffer.IsValid())
                    b.Read(desc.LightBuffer, ERGResourceState::ShaderResource);
                b.Read(handles.TemporalDIReservoirs, ERGResourceState::ShaderResource);

                handles.SpatialDIReservoirs = b.Write(handles.SpatialDIReservoirs, ERGResourceState::UnorderedAccess);
                handles.DirectLightingOutput = b.Write(handles.DirectLightingOutput, ERGResourceState::UnorderedAccess);
            },
            desc.OnDISpatial);

        // 3. ReSTIR_GI_TemporalAndSpatial (Compute | PreferAsyncCompute; can overlap with Direct ReSTIR_DI_Spatial)
        handles.GIResamplePassIndex = graph.AddPass(
            "ReSTIR_GI_TemporalAndSpatial",
            ERGPassFlags::Compute | ERGPassFlags::PreferAsyncCompute,
            [&](RGPassBuilder& b)
            {
                if (desc.SceneDepth.IsValid())
                    b.Read(desc.SceneDepth, ERGResourceState::ShaderResource);
                if (desc.SceneNormal.IsValid())
                    b.Read(desc.SceneNormal, ERGResourceState::ShaderResource);
                if (desc.SceneAlbedo.IsValid())
                    b.Read(desc.SceneAlbedo, ERGResourceState::ShaderResource);
                if (desc.MotionVectors.IsValid())
                    b.Read(desc.MotionVectors, ERGResourceState::ShaderResource);
                if (desc.PrevSceneDepth.IsValid())
                    b.Read(desc.PrevSceneDepth, ERGResourceState::ShaderResource);
                if (desc.PrevSceneNormal.IsValid())
                    b.Read(desc.PrevSceneNormal, ERGResourceState::ShaderResource);
                if (desc.PrevSceneColor.IsValid())
                    b.Read(desc.PrevSceneColor, ERGResourceState::ShaderResource);
                if (desc.ProbeIrradianceAtlas.IsValid())
                    b.Read(desc.ProbeIrradianceAtlas, ERGResourceState::ShaderResource);
                if (desc.PrevGIReservoirs.IsValid())
                    b.Read(desc.PrevGIReservoirs, ERGResourceState::ShaderResource);

                handles.GIReservoirs = b.Write(handles.GIReservoirs, ERGResourceState::UnorderedAccess);
                handles.IndirectLightingOutput = b.Write(handles.IndirectLightingOutput, ERGResourceState::UnorderedAccess);
            },
            desc.OnGIResample);

        // 4. ReSTIR_Composite (Compute on Direct queue; merges DI + GI into final HDR lighting)
        handles.CompositePassIndex = graph.AddPass(
            "ReSTIR_Composite",
            ERGPassFlags::Compute,
            [&](RGPassBuilder& b)
            {
                if (desc.SceneAlbedo.IsValid())
                    b.Read(desc.SceneAlbedo, ERGResourceState::ShaderResource);
                b.Read(handles.DirectLightingOutput, ERGResourceState::ShaderResource);
                b.Read(handles.IndirectLightingOutput, ERGResourceState::ShaderResource);

                handles.CompositedLightingOutput = b.Write(handles.CompositedLightingOutput, ERGResourceState::UnorderedAccess);
            },
            desc.OnComposite);

        return handles;
    }

    ReSTIROrderReport ValidateReSTIRPassOrder(
        const RGDebugSnapshot& snapshot,
        const ReSTIRGraphHandles& handles)
    {
        ReSTIROrderReport report{};
        const RGDebugPassInfo* pDiTemp = ReSTIRFindPassInfo(snapshot, handles.DITemporalPassIndex);
        const RGDebugPassInfo* pDiSpat = ReSTIRFindPassInfo(snapshot, handles.DISpatialPassIndex);
        const RGDebugPassInfo* pGi = ReSTIRFindPassInfo(snapshot, handles.GIResamplePassIndex);
        const RGDebugPassInfo* pComp = ReSTIRFindPassInfo(snapshot, handles.CompositePassIndex);

        if (!pDiTemp || !pDiSpat || !pGi || !pComp)
        {
            report.Diagnostics = "One or more ReSTIR passes were not found in the RenderGraph snapshot.";
            return report;
        }
        if (pDiTemp->Culled || pDiSpat->Culled || pGi->Culled || pComp->Culled)
        {
            report.Diagnostics = "One or more ReSTIR passes were unexpectedly culled.";
            return report;
        }

        report.DITemporalBeforeDISpatial = pDiTemp->ExecutionIndex >= 0 && pDiTemp->ExecutionIndex < pDiSpat->ExecutionIndex;
        report.DISpatialBeforeComposite = pDiSpat->ExecutionIndex < pComp->ExecutionIndex;
        report.GIResampleBeforeComposite = pGi->ExecutionIndex >= 0 && pGi->ExecutionIndex < pComp->ExecutionIndex;
        report.DITemporalOnAsyncCompute = (pDiTemp->Queue == ERGQueueType::AsyncCompute);
        report.GIResampleOnAsyncCompute = (pGi->Queue == ERGQueueType::AsyncCompute);

        report.Valid = report.DITemporalBeforeDISpatial &&
            report.DISpatialBeforeComposite &&
            report.GIResampleBeforeComposite;

        if (!report.Valid)
        {
            report.Diagnostics = "ReSTIR pass execution order violated: expected DI_InitialAndTemporal -> DI_Spatial -> Composite and GI_TemporalAndSpatial -> Composite.";
        }
        else
        {
            report.Diagnostics = "OK";
        }
        return report;
    }
}
