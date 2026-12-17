#include "WaterSurface.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "OceanWavesComponent.h"
#include "WindComponent.h"

#include <algorithm>

namespace Engine::WaterSurface
{
    namespace
    {
        f32 FiniteOr(f32 value, f32 fallback) { return std::isfinite(value) ? value : fallback; }
        f32 Fract(f32 value) { return value - std::floor(value); }
    }

    OceanSpectrum BuildOceanSpectrum(const OceanWavesComponent& settings)
    {
        constexpr f32 g = 9.81f;
        constexpr f32 pi = 3.14159265f;
        constexpr f32 gamma = 3.3f;                         // JONSWAP 피크 강조 계수
        constexpr f32 lowRatio = 0.7f, highRatio = 5.0f;    // 피크 각주파수 대비 표현할 대역
        const OceanWavesComponent defaults;

        const f32 wind = std::clamp(FiniteOr(settings.WindSpeed, defaults.WindSpeed), 0.5f, 30.f);
        const f32 fetch = std::clamp(FiniteOr(settings.FetchKm, defaults.FetchKm), 1.f, 1000.f) * 1000.f;
        const f32 spread = std::clamp(FiniteOr(settings.DirectionalSpread, defaults.DirectionalSpread), 0.f, 1.f);
        const f32 choppiness = std::clamp(FiniteOr(settings.Choppiness, defaults.Choppiness), 0.f, 0.9f);
        vec2 direction = settings.WindDirection;
        if (!std::isfinite(direction.x) || !std::isfinite(direction.y) || glm::length(direction) < 1.0e-4f)
            direction = defaults.WindDirection;
        const f32 windAngle = std::atan2(direction.y, direction.x);

        OceanSpectrum spectrum;
        spectrum.WindDirection = glm::normalize(direction);
        spectrum.Count = std::clamp(settings.WaveCount, 1u, kMaxOceanWaves);
        const f32 peak = 22.f * std::cbrt(g * g / (wind * fetch));
        const f32 alpha = 0.076f * std::pow(wind * wind / (fetch * g), 0.22f);
        auto density = [&](f32 w) {
            const f32 sigma = w <= peak ? 0.07f : 0.09f;
            const f32 peakShape = std::exp(-(w - peak) * (w - peak) / (2.f * sigma * sigma * peak * peak));
            return alpha * g * g / std::pow(w, 5.f) * std::exp(-1.25f * std::pow(peak / w, 4.f)) * std::pow(gamma, peakShape);
        };
        // 황금비 수열로 방향과 위상을 흩어 파도들이 같은 무늬로 겹치지 않게 한다. band(0~1)가 클수록(짧은 파도) 더 넓게 퍼진다.
        auto angleAt = [&](uint32 index, f32 band) {
            return windAngle + spread * 0.5f * pi * (2.f * Fract((index + 1) * 0.618034f) - 1.f) * (0.3f + 0.7f * band);
        };
        f32 resolvedSlopeVariance = 0.f;

        const f32 bandRatio = std::pow(highRatio / lowRatio, 1.f / static_cast<f32>(spectrum.Count));
        for (uint32 i = 0; i < spectrum.Count; ++i)
        {
            const f32 w0 = peak * lowRatio * std::pow(bandRatio, static_cast<f32>(i));
            const f32 w1 = w0 * bandRatio;
            const f32 w = std::sqrt(w0 * w1);
            const f32 angle = angleAt(i, spectrum.Count > 1 ? static_cast<f32>(i) / static_cast<f32>(spectrum.Count - 1) : 0.f);

            Wave& wave = spectrum.Waves[i];
            wave.DirX = std::cos(angle);
            wave.DirZ = std::sin(angle);
            wave.Wavelength = 2.f * pi * g / (w * w);
            wave.Amplitude = std::sqrt(2.f * density(w) * (w1 - w0));
            // 파도마다 q·k·a ≈ Steepness/4이므로 합이 choppiness가 되도록 나눈다.
            wave.Steepness = 4.f * choppiness / static_cast<f32>(spectrum.Count);
            wave.Phase = 2.f * pi * Fract((i + 1) * 0.754878f);
            const f32 slope = w * w / g * wave.Amplitude;
            resolvedSlopeVariance += 0.5f * slope * slope;
        }

        // 잔물결 대역: 정점 대역 위부터 파장 약 5cm(ω 35 rad/s)까지. 스펙트럼 꼬리가 ω^-5라 대역마다 기울기 분산이 비슷하다.
        const f32 detailLow = peak * highRatio;
        const f32 detailRatio = std::pow(std::max(35.f, detailLow * 2.f) / detailLow, 1.f / static_cast<f32>(kOceanDetailWaves));
        for (uint32 i = 0; i < kOceanDetailWaves; ++i)
        {
            const f32 w0 = detailLow * std::pow(detailRatio, static_cast<f32>(i));
            const f32 w1 = w0 * detailRatio;
            const f32 w = std::sqrt(w0 * w1);
            const f32 k = w * w / g;
            const f32 angle = angleAt(spectrum.Count + i, 1.f);

            DetailWave& wave = spectrum.Detail[i];
            wave.KX = k * std::cos(angle);
            wave.KZ = k * std::sin(angle);
            wave.Slope = k * std::sqrt(2.f * density(w) * (w1 - w0));
            wave.Phase = 2.f * pi * Fract((spectrum.Count + i + 1) * 0.754878f);
            resolvedSlopeVariance += 0.5f * wave.Slope * wave.Slope;
            spectrum.RippleSlopeVariance += 0.5f * wave.Slope * wave.Slope;
        }
        // 맵은 타일당 4주기보다 긴 파장을 잘라 구웠으므로, 타일을 정점 대역 끝 파장의 4배로 두면 두 대역이 이어진다.
        spectrum.RippleTileSize = std::clamp(4.f * 2.f * pi * g / (detailLow * detailLow), 4.f, 32.f);

        // Cox–Munk(1954) 깨끗한 해면의 평균 제곱 기울기 0.003 + 0.00512·U. 표현하지 못한 몫만 러프니스로 넘긴다.
        spectrum.UnresolvedSlopeVariance = std::max(0.f, 0.003f + 0.00512f * wind - resolvedSlopeVariance);
        return spectrum;
    }

    OceanSpectrum ResolveOceanSpectrum(const entt::registry* registry)
    {
        OceanWavesComponent resolved;
        if (registry)
        {
            for (auto [entity, settings] : registry->view<const OceanWavesComponent>().each())
            {
                const auto* flag = registry->try_get<FlagComponent>(entity);
                const bool active = !flag || (flag->IsActiveInHierarchy() && !HasFlag(flag->effectiveFlags, EEntityFlag::Dead));
                if (active && IsComponentEnabled(*registry, entity, settings))
                {
                    resolved = settings;
                    break;
                }
            }

            if (resolved.UseSceneWind)
            {
                for (auto [entity, wind] : registry->view<const WindComponent>().each())
                {
                    const auto* flag = registry->try_get<FlagComponent>(entity);
                    const bool active = !flag || (flag->IsActiveInHierarchy() && !HasFlag(flag->effectiveFlags, EEntityFlag::Dead));
                    if (!active || !IsComponentEnabled(*registry, entity, wind))
                        continue;

                    const f32 lenSq = glm::dot(wind.Direction, wind.Direction);
                    if (std::isfinite(lenSq) && lenSq > 1.0e-8f)
                        resolved.WindDirection = wind.Direction * glm::inversesqrt(lenSq);
                    break;
                }
            }
        }
        return BuildOceanSpectrum(resolved);
    }
}
