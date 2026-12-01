#pragma once

#include "Types.h"

#include <array>
#include <cmath>
#include <glm/glm.hpp>

namespace Engine
{
    // 바다 수면의 CPU 평가. Engine/Resources/Shader/hlsl/oceanWaves.hlsli(GPU 정점 변위)와 같은 파도 표·같은 식이다.
    // 둘 중 하나를 바꾸면 다른 쪽도 같이 바꿔야 부력이 보이는 수면과 어긋나지 않는다.
    namespace WaterSurface
    {
        struct Wave
        {
            f32 DirX;
            f32 DirZ;
            f32 Wavelength; // m
            f32 Amplitude;  // m
            f32 Steepness;
            f32 SpeedScale;
        };

        inline constexpr std::array<Wave, 6> OceanWaves = { {
            { 0.80f, 0.60f, 96.0f, 1.40f, 0.55f, 1.0f },
            { 0.95f, -0.30f, 57.0f, 0.80f, 0.50f, 1.0f },
            { 0.50f, 0.85f, 31.0f, 0.42f, 0.50f, 1.0f },
            { -0.30f, 0.95f, 17.0f, 0.20f, 0.45f, 1.0f },
            { 0.70f, -0.70f, 8.5f, 0.09f, 0.40f, 1.0f },
            { -0.90f, 0.40f, 4.2f, 0.04f, 0.35f, 1.0f }
        } };

        struct Sample
        {
            f32 Height = 0.f;     // 수면의 월드 Y (정지 수면 높이 + 파도 변위)
            vec3 Normal{ 0.f, 1.f, 0.f };
            vec3 Velocity{ 0.f }; // 수면 점의 속도(m/s)
        };

        // 원래 격자 위치 origin(XZ)에서 파도가 밀어낸 변위와 속도. 셰이더의 EvaluateOcean과 같은 식이다.
        inline void EvaluateDisplacement(f32 originX, f32 originZ, f32 time, vec3& offset, vec3& normal, vec3& velocity)
        {
            offset = vec3(0.f);
            velocity = vec3(0.f);
            normal = vec3(0.f, 1.f, 0.f);
            for (const Wave& wave : OceanWaves)
            {
                const f32 dirLength = std::sqrt(wave.DirX * wave.DirX + wave.DirZ * wave.DirZ);
                const f32 dx = wave.DirX / dirLength;
                const f32 dz = wave.DirZ / dirLength;
                const f32 k = 2.f * 3.14159265f / wave.Wavelength;
                const f32 c = std::sqrt(9.81f / k) * wave.SpeedScale;
                const f32 f = k * (dx * originX + dz * originZ - c * time);
                const f32 q = wave.Steepness / (k * wave.Amplitude * 4.f + 0.001f);
                const f32 cosF = std::cos(f);
                const f32 sinF = std::sin(f);
                const f32 wa = k * wave.Amplitude;

                offset.x += q * wave.Amplitude * dx * cosF;
                offset.y += wave.Amplitude * sinF;
                offset.z += q * wave.Amplitude * dz * cosF;

                normal.x -= dx * wa * cosF;
                normal.z -= dz * wa * cosF;
                normal.y -= q * wa * sinF;

                // df/dt = -k c 이므로 d(offset)/dt는 위상 미분에 -k c를 곱한 값이다.
                const f32 phaseRate = -k * c;
                velocity.x += q * wave.Amplitude * dx * -sinF * phaseRate;
                velocity.y += wave.Amplitude * cosF * phaseRate;
                velocity.z += q * wave.Amplitude * dz * -sinF * phaseRate;
            }
            const f32 length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
            if (length > 1.0e-6f)
                normal /= length;
        }

        // 월드 위치 (x, z) 바로 위의 수면. 정점이 수평으로도 밀리므로 origin + offset(origin) = (x, z)가 되는 origin을
        // 고정점 반복으로 찾는다. 파도 표의 수평 변위 기울기 합이 1보다 작아 몇 번 안에 수렴한다.
        // waterLevel은 수면 평면의 월드 Y이고 waves가 거짓이면 평평한 수면을 돌려준다.
        inline Sample SampleOcean(f32 x, f32 z, f32 time, f32 waterLevel, bool waves = true)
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
                EvaluateDisplacement(originX, originZ, time, offset, normal, velocity);
                originX = x - offset.x;
                originZ = z - offset.z;
            }
            EvaluateDisplacement(originX, originZ, time, offset, normal, velocity);
            sample.Height = waterLevel + offset.y;
            sample.Normal = normal;
            sample.Velocity = velocity;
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
