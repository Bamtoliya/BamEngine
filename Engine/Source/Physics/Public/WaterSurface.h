#pragma once

#include "Engine_API.h"
#include "Types.h"

#include <array>
#include <cmath>
#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

namespace Engine
{
    struct OceanWavesComponent;

    // 바다 수면의 CPU 평가. 파도 표는 BuildOceanSpectrum이 한 번 만들고, 렌더러가 같은 표를 상수 버퍼(WaterLightingData)로
    // GPU에 올린다. EvaluateDisplacement의 식은 Engine/Resources/Shader/hlsl/oceanWaves.hlsli의 EvaluateOcean과 같아야
    // 부력이 보이는 수면과 어긋나지 않는다.
    namespace WaterSurface
    {
        inline constexpr uint32 kMaxOceanWaves = 16;
        inline constexpr uint32 kOceanDetailWaves = 16;

        struct Wave
        {
            f32 DirX = 1.f; // 진행 방향(정규화됨)
            f32 DirZ = 0.f;
            f32 Wavelength = 1.f; // m
            f32 Amplitude = 0.f;  // m
            f32 Steepness = 0.f;
            f32 Phase = 0.f;      // rad
        };

        // 잔물결 대역(정점 대역보다 짧은 파도)의 사인파 근사. GPU는 이 표 대신 구운 기울기 맵을 쓰고(계획 3.5절),
        // 여기서는 잔물결 기울기 분산의 합과 A안(노이즈 층)의 층 정의로 쓴다. 부력에는 들어가지 않는다.
        struct DetailWave
        {
            f32 KX = 0.f;    // 파수 벡터(rad/m) = 2π/파장 × 진행 방향
            f32 KZ = 0.f;
            f32 Slope = 0.f; // 기울기 진폭 k·a
            f32 Phase = 0.f; // rad
        };

        struct OceanSpectrum
        {
            std::array<Wave, kMaxOceanWaves> Waves{};
            uint32 Count = 0;
            std::array<DetailWave, kOceanDetailWaves> Detail{};
            vec2 WindDirection{ 1.f, 0.f };   // 정규화된 풍향(XZ). 잔물결 맵의 +u 축이다.
            f32 RippleSlopeVariance = 0.f;    // 잔물결 대역의 평균 제곱 기울기(Detail 합). 기울기 맵 진폭을 정한다.
            f32 RippleTileSize = 8.f;         // 잔물결 맵 첫 층의 타일 크기(m). 정점 대역이 끝나는 파장의 4배다.
            // 표현한 파도보다 작은 물결(표면장력 물결 등)의 평균 제곱 기울기. Cox–Munk 관측값에서 표현한 몫을 뺀 값으로, 러프니스로 옮긴다.
            f32 UnresolvedSlopeVariance = 0.f;
        };

        // 바람 설정의 JONSWAP 스펙트럼을 WaveCount개의 거스트너 파도(정점·부력)와 그보다 짧은 잔물결 대역으로 나눈다.
        // 비정상 입력은 기본값으로 바꾼다.
        ENGINE_API OceanSpectrum BuildOceanSpectrum(const OceanWavesComponent& settings);
        // 씬의 첫 활성 OceanWavesComponent로 만든 스펙트럼. registry가 null이거나 컴포넌트가 없으면 기본값으로 만든다.
        ENGINE_API OceanSpectrum ResolveOceanSpectrum(const entt::registry* registry);

        struct Sample
        {
            f32 Height = 0.f;     // 수면의 월드 Y (정지 수면 높이 + 파도 변위)
            vec3 Normal{ 0.f, 1.f, 0.f };
            vec3 Velocity{ 0.f }; // 수면 점의 속도(m/s)
            vec2 RestOffset{ 0.f }; // 이 수면 점이 정지 위치에서 수평으로 밀린 양(월드 XZ − 정지 XZ). 항적 버퍼는 정지 XZ로 그린다
        };

        // 정지 수심 depth(m)에서의 파도 진폭 배율(R6c-3). 쇄파 한계 H ≤ 0.78·d(H = 마루~골 ≈ 2 × 진폭 합)를 넘지 않게 줄인다.
        // 셰이더 OceanDepthWaveScale과 같은 식이다. 진폭 합이 0이면 1.
        inline f32 DepthWaveScale(const OceanSpectrum& spectrum, f32 depth)
        {
            f32 amplitudeSum = 0.f;
            for (uint32 i = 0; i < spectrum.Count && i < kMaxOceanWaves; ++i)
                amplitudeSum += spectrum.Waves[i].Amplitude;
            if (!(amplitudeSum > 0.f))
                return 1.f;
            const f32 scale = 0.39f * (depth > 0.f ? depth : 0.f) / amplitudeSum;
            return scale < 1.f ? scale : 1.f;
        }

        // 원래 격자 위치 origin(XZ)에서 파도가 밀어낸 변위와 속도. 셰이더의 EvaluateOcean과 같은 식이다.
        // amplitudeScale: 모든 파도의 진폭 배율(R6c-3). 뾰족함 비 q는 원래 진폭으로 정해 변위·기울기·속도가 배율에 비례한다.
        inline void EvaluateDisplacement(const OceanSpectrum& spectrum, f32 originX, f32 originZ, f32 time, vec3& offset, vec3& normal, vec3& velocity,
            f32 amplitudeScale = 1.f)
        {
            offset = vec3(0.f);
            velocity = vec3(0.f);
            normal = vec3(0.f, 1.f, 0.f);
            for (uint32 i = 0; i < spectrum.Count && i < kMaxOceanWaves; ++i)
            {
                const Wave& wave = spectrum.Waves[i];
                const f32 dirLength = std::sqrt(wave.DirX * wave.DirX + wave.DirZ * wave.DirZ);
                const f32 dx = wave.DirX / dirLength;
                const f32 dz = wave.DirZ / dirLength;
                const f32 k = 2.f * 3.14159265f / wave.Wavelength;
                const f32 c = std::sqrt(9.81f / k);
                const f32 f = k * (dx * originX + dz * originZ - c * time) + wave.Phase;
                const f32 q = wave.Steepness / (k * wave.Amplitude * 4.f + 0.001f);
                const f32 a = wave.Amplitude * amplitudeScale;
                const f32 cosF = std::cos(f);
                const f32 sinF = std::sin(f);
                const f32 wa = k * a;

                offset.x += q * a * dx * cosF;
                offset.y += a * sinF;
                offset.z += q * a * dz * cosF;

                normal.x -= dx * wa * cosF;
                normal.z -= dz * wa * cosF;
                normal.y -= q * wa * sinF;

                // df/dt = -k c 이므로 d(offset)/dt는 위상 미분에 -k c를 곱한 값이다.
                const f32 phaseRate = -k * c;
                velocity.x += q * a * dx * -sinF * phaseRate;
                velocity.y += a * cosF * phaseRate;
                velocity.z += q * a * dz * -sinF * phaseRate;
            }
            const f32 length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
            if (length > 1.0e-6f)
                normal /= length;
        }

        // 월드 위치 (x, z) 바로 위의 수면. 정점이 수평으로도 밀리므로 origin + offset(origin) = (x, z)가 되는 origin을
        // 고정점 반복으로 찾는다. 수평 변위 기울기 합(Choppiness)이 1보다 작아 몇 번 안에 수렴한다.
        // waterLevel은 수면 평면의 월드 Y이고 waves가 거짓이면 평평한 수면을 돌려준다. amplitudeScale은 DepthWaveScale 배율이다.
        // shortcut: 배율은 질의 지점 수심 하나로 고정한다(GPU는 정지 격자 정점의 수심을 보간), 해안에서 부력 오차가 보이면 origin마다 수심을 구한다.
        inline Sample SampleOcean(const OceanSpectrum& spectrum, f32 x, f32 z, f32 time, f32 waterLevel, bool waves = true, f32 amplitudeScale = 1.f)
        {
            Sample sample;
            sample.Height = waterLevel;
            if (!waves)
                return sample;

            f32 originX = x;
            f32 originZ = z;
            vec3 offset(0.f);
            vec3 velocity(0.f);
            vec3 normal(0.f, 1.f, 0.f);
            constexpr int kIterations = 4; // shortcut: 고정 4회. 야코비안이 0 근처인 마루 끝에서는 오차가 남는다.
            for (int i = 0; i < kIterations; ++i)
            {
                EvaluateDisplacement(spectrum, originX, originZ, time, offset, normal, velocity, amplitudeScale);
                originX = x - offset.x;
                originZ = z - offset.z;
            }
            EvaluateDisplacement(spectrum, originX, originZ, time, offset, normal, velocity, amplitudeScale);
            sample.Height = waterLevel + offset.y;
            sample.Normal = normal;
            sample.Velocity = velocity;
            sample.RestOffset = vec2(offset.x, offset.z);
            return sample;
        }

        // 위치 y의 점이 수면 아래로 잠긴 정도. 반지름 radius인 구가 수면을 가를 때 부피 비율을 선형으로 근사한다(0~1).
        inline f32 SubmergedFraction(f32 pointY, f32 surfaceHeight, f32 radius)
        {
            if (radius <= 1.0e-5f)
                return pointY < surfaceHeight ? 1.f : 0.f;
            const f32 fraction = (surfaceHeight - pointY + radius) / (2.f * radius);
            return fraction < 0.f ? 0.f : (fraction > 1.f ? 1.f : fraction);
        }
    }
}
