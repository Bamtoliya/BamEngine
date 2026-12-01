#include "BuoyancySystem.h"
#include "WaterSurface.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string_view>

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

	// 상자 하나(질량 500kg, 부피 1m³, 밀도 1000 → 평형에서 절반 잠김)를 수직으로만 적분한다.
	// 회전은 막고(각속도 0 유지) 부력·항력·중력만 본다.
	f32 SimulateVertical(f32 startY, f32 seconds, bool waves, f32& outMaxAbsVelocity)
	{
		RigidBodyComponent body;
		body.BodyType = ERigidBodyType::Dynamic;
		body.Mass = 500.f;
		BuoyancyComponent buoyancy;
		buoyancy.UseOceanWaves = waves;
		buoyancy.LinearDrag = 800.f;

		constexpr f32 dt = 1.0f / 120.0f;
		const vec3 gravity(0.f, -9.81f, 0.f);
		f32 y = startY;
		outMaxAbsVelocity = 0.f;
		for (f32 time = 0.f; time < seconds; time += dt)
		{
			mat4 world(1.f);
			world[3] = vec4(0.f, y, 0.f, 1.f);
			body.AccumulatedForce = vec3(0.f);
			body.AccumulatedTorque = vec3(0.f);
			BuoyancySystem::Apply(buoyancy, body, world, time, gravity);

			const vec3 force = body.AccumulatedForce + gravity * body.Mass;
			body.LinearVelocity.y += force.y / body.Mass * dt;
			body.LinearVelocity.x = body.LinearVelocity.z = 0.f;
			body.AngularVelocity = vec3(0.f);
			y += body.LinearVelocity.y * dt;
			outMaxAbsVelocity = std::max(outMaxAbsVelocity, std::abs(body.LinearVelocity.y));
		}
		return y;
	}
}

int main()
{
	bool ok = true;

	// 1. 평평한 수면은 정확히 수면 높이를 돌려준다.
	{
		const auto sample = WaterSurface::SampleOcean(12.f, -7.f, 3.f, 2.5f, false);
		ok &= Expect(sample.Height == 2.5f && sample.Normal.y == 1.f, "flat water returns the water level and an up normal");
	}

	// 2. 역변환: 찾은 원점에 변위를 다시 적용하면 질의한 (x, z)로 돌아온다.
	{
		f32 worst = 0.f;
		for (int i = 0; i < 200; ++i)
		{
			const f32 x = -300.f + 3.1f * static_cast<f32>(i);
			const f32 z = 150.f - 2.3f * static_cast<f32>(i);
			const f32 time = 0.37f * static_cast<f32>(i);
			f32 originX = x;
			f32 originZ = z;
			vec3 offset(0.f), normal(0.f), velocity(0.f);
			for (int k = 0; k < 4; ++k)
			{
				WaterSurface::EvaluateDisplacement(originX, originZ, time, offset, normal, velocity);
				originX = x - offset.x;
				originZ = z - offset.z;
			}
			WaterSurface::EvaluateDisplacement(originX, originZ, time, offset, normal, velocity);
			worst = std::max(worst, std::abs(originX + offset.x - x) + std::abs(originZ + offset.z - z));
		}
		ok &= Expect(worst < 0.05f, "inverse horizontal displacement lands on the queried position");
	}

	// 3. 파도 높이는 진폭 합을 넘지 않고 법선은 위를 향한다.
	{
		f32 amplitudeSum = 0.f;
		for (const auto& wave : WaterSurface::OceanWaves) amplitudeSum += wave.Amplitude;
		bool inRange = true;
		bool normalUp = true;
		for (int i = 0; i < 400; ++i)
		{
			const auto sample = WaterSurface::SampleOcean(0.9f * static_cast<f32>(i), 0.4f * static_cast<f32>(i), 0.13f * static_cast<f32>(i), 0.f);
			inRange &= std::abs(sample.Height) <= amplitudeSum + 1.0e-3f;
			normalUp &= sample.Normal.y > 0.2f;
		}
		ok &= Expect(inRange, "wave height stays within the summed amplitudes");
		ok &= Expect(normalUp, "surface normal points upward");
	}

	// 4. 같은 물 입자(고정 원점)의 속도는 변위의 시간 미분과 같다(작은 시간 차분).
	{
		const f32 originX = 20.f, originZ = -35.f, time = 4.f, h = 1.0e-3f;
		vec3 before(0.f), after(0.f), center(0.f), normal(0.f), velocity(0.f), unused(0.f);
		WaterSurface::EvaluateDisplacement(originX, originZ, time - h, before, normal, unused);
		WaterSurface::EvaluateDisplacement(originX, originZ, time + h, after, normal, unused);
		WaterSurface::EvaluateDisplacement(originX, originZ, time, center, normal, velocity);
		const vec3 numeric = (after - before) / (2.f * h);
		ok &= Expect(glm::length(numeric - velocity) < 0.05f, "water particle velocity matches the numeric derivative of displacement");
	}

	// 5. 평평한 물에서 상자가 평형(중심 높이 0)에 가라앉고 멈춘다.
	{
		f32 maxVelocity = 0.f;
		const f32 y = SimulateVertical(1.2f, 20.f, false, maxVelocity);
		ok &= Expect(std::abs(y) < 0.06f, "a half-density box settles at the water level");
	}

	// 6. 물 밖에서는 힘이 0이다.
	{
		RigidBodyComponent body;
		body.BodyType = ERigidBodyType::Dynamic;
		body.Mass = 500.f;
		BuoyancyComponent buoyancy;
		mat4 world(1.f);
		world[3] = vec4(0.f, 50.f, 0.f, 1.f);
		BuoyancySystem::Apply(buoyancy, body, world, 1.f, vec3(0.f, -9.81f, 0.f));
		ok &= Expect(body.AccumulatedForce == vec3(0.f) && body.AccumulatedTorque == vec3(0.f) && buoyancy.SubmergedRatio == 0.f,
			"no force above the water");
	}

	// 7. 파도 위에서도 발산하지 않는다(위치 유한, 평균 높이는 수면 근처).
	{
		f32 maxVelocity = 0.f;
		const f32 y = SimulateVertical(0.f, 30.f, true, maxVelocity);
		ok &= Expect(std::isfinite(y) && std::abs(y) < 3.5f && maxVelocity < 10.f, "box on ocean waves stays near the surface");
	}

	return ok ? 0 : 1;
}
