#include "BuoyancySystem.h"
#include "OceanWavesComponent.h"
#include "WaterSurface.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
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
	f32 SimulateVertical(f32 startY, f32 seconds, bool waves, f32& outMaxAbsVelocity, f32 mass = 500.f)
	{
		RigidBodyComponent body;
		body.BodyType = ERigidBodyType::Dynamic;
		body.Mass = mass;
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
	const WaterSurface::OceanSpectrum spectrum = WaterSurface::ResolveOceanSpectrum(nullptr);

	// 1. 평평한 수면은 정확히 수면 높이를 돌려준다.
	{
		const auto sample = WaterSurface::SampleOcean(spectrum, 12.f, -7.f, 3.f, 2.5f, false);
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
				WaterSurface::EvaluateDisplacement(spectrum, originX, originZ, time, offset, normal, velocity);
				originX = x - offset.x;
				originZ = z - offset.z;
			}
			WaterSurface::EvaluateDisplacement(spectrum, originX, originZ, time, offset, normal, velocity);
			worst = std::max(worst, std::abs(originX + offset.x - x) + std::abs(originZ + offset.z - z));
		}
		ok &= Expect(worst < 0.05f, "inverse horizontal displacement lands on the queried position");
	}

	// 3. 파도 높이는 진폭 합을 넘지 않고 법선은 위를 향한다.
	{
		f32 amplitudeSum = 0.f;
		for (uint32 i = 0; i < spectrum.Count; ++i) amplitudeSum += spectrum.Waves[i].Amplitude;
		bool inRange = true;
		bool normalUp = true;
		for (int i = 0; i < 400; ++i)
		{
			const auto sample = WaterSurface::SampleOcean(spectrum, 0.9f * static_cast<f32>(i), 0.4f * static_cast<f32>(i), 0.13f * static_cast<f32>(i), 0.f);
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
		WaterSurface::EvaluateDisplacement(spectrum, originX, originZ, time - h, before, normal, unused);
		WaterSurface::EvaluateDisplacement(spectrum, originX, originZ, time + h, after, normal, unused);
		WaterSurface::EvaluateDisplacement(spectrum, originX, originZ, time, center, normal, velocity);
		const vec3 numeric = (after - before) / (2.f * h);
		ok &= Expect(glm::length(numeric - velocity) < 0.05f, "water particle velocity matches the numeric derivative of displacement");
	}

	// 4b. 수심 감쇠(R6c-3): 깊은 물은 배율 1, 물가(수심 0)는 0, 쇄파 한계(2 × 진폭 합 ≤ 0.78 × 수심)를 넘지 않는다.
	//     배율 s를 주면 같은 원점의 변위·속도가 정확히 s배다(뾰족함 비는 원래 진폭 기준).
	{
		f32 amplitudeSum = 0.f;
		for (uint32 i = 0; i < spectrum.Count; ++i) amplitudeSum += spectrum.Waves[i].Amplitude;
		const f32 shallow = amplitudeSum; // 진폭 합과 같은 수심
		const f32 scale = WaterSurface::DepthWaveScale(spectrum, shallow);
		ok &= Expect(WaterSurface::DepthWaveScale(spectrum, 1.0e4f) == 1.f && WaterSurface::DepthWaveScale(spectrum, 0.f) == 0.f &&
			WaterSurface::DepthWaveScale(spectrum, -3.f) == 0.f && std::abs(2.f * amplitudeSum * scale - 0.78f * shallow) < 1.0e-3f,
			"depth scale is 1 in deep water, 0 at the shore and keeps wave height at the breaking limit");
		vec3 full(0.f), scaled(0.f), normal(0.f), fullVelocity(0.f), scaledVelocity(0.f);
		WaterSurface::EvaluateDisplacement(spectrum, 20.f, -35.f, 4.f, full, normal, fullVelocity);
		WaterSurface::EvaluateDisplacement(spectrum, 20.f, -35.f, 4.f, scaled, normal, scaledVelocity, 0.25f);
		ok &= Expect(glm::length(scaled - 0.25f * full) < 1.0e-4f && glm::length(scaledVelocity - 0.25f * fullVelocity) < 1.0e-4f,
			"amplitude scale scales displacement and velocity linearly");
		const auto calm = WaterSurface::SampleOcean(spectrum, 20.f, -35.f, 4.f, 1.5f, true, 0.f);
		ok &= Expect(calm.Height == 1.5f, "zero amplitude scale returns the rest water level");
	}

	// 5. 평평한 물에서 상자가 평형(중심 높이 0)에 가라앉고 멈춘다.
	{
		f32 maxVelocity = 0.f;
		const f32 y = SimulateVertical(1.2f, 20.f, false, maxVelocity);
		ok &= Expect(std::abs(y) < 0.06f, "a half-density box settles at the water level");
		// 1 m 상자의 잠김 깊이 = 질량 / (1000 × 부피): 25%면 중심 +0.25, 80%면 -0.30
		const f32 light = SimulateVertical(1.2f, 20.f, false, maxVelocity, 250.f);
		const f32 heavy = SimulateVertical(1.2f, 20.f, false, maxVelocity, 800.f);
		ok &= Expect(std::abs(light - 0.25f) < 0.03f && std::abs(heavy + 0.30f) < 0.03f, "light and heavy boxes sink to their density depth");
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

	// 8. 기본 바람(10 m/s, 취송 거리 100 km)의 JONSWAP 유의파고는 약 2.1 m이고, 마루가 접히지 않는다.
	{
		auto significantHeight = [](const WaterSurface::OceanSpectrum& s) {
			f32 energy = 0.f;
			for (uint32 i = 0; i < s.Count; ++i) energy += 0.5f * s.Waves[i].Amplitude * s.Waves[i].Amplitude;
			return 4.f * std::sqrt(energy);
		};
		f32 steepnessSum = 0.f;
		bool finite = spectrum.Count == OceanWavesComponent{}.WaveCount;
		for (uint32 i = 0; i < spectrum.Count; ++i)
		{
			const auto& wave = spectrum.Waves[i];
			steepnessSum += wave.Steepness * 0.25f;
			finite &= std::isfinite(wave.Amplitude) && wave.Wavelength > 0.f && std::abs(wave.DirX * wave.DirX + wave.DirZ * wave.DirZ - 1.f) < 1.0e-4f;
		}
		const f32 hs = significantHeight(spectrum);
		ok &= Expect(finite && hs > 1.6f && hs < 2.6f, "default ocean spectrum has a JONSWAP significant height near 2.1 m");
		ok &= Expect(steepnessSum < 1.f, "summed horizontal steepness stays below crest folding");

		// 9. 바람이 세고 취송 거리가 길면 파고가 높아진다.
		OceanWavesComponent storm;
		storm.WindSpeed = 15.f;
		storm.FetchKm = 300.f;
		ok &= Expect(significantHeight(WaterSurface::BuildOceanSpectrum(storm)) > hs * 2.f, "stronger wind and longer fetch raise the waves");

		// 10. 비정상 설정(NaN 풍속, 0 풍향, 범위 밖 파도 수)도 유한한 표를 만든다.
		OceanWavesComponent broken;
		broken.WindSpeed = std::numeric_limits<f32>::quiet_NaN();
		broken.WindDirection = vec2(0.f);
		broken.WaveCount = 99u;
		const auto repaired = WaterSurface::BuildOceanSpectrum(broken);
		bool repairedFinite = repaired.Count == WaterSurface::kMaxOceanWaves;
		for (uint32 i = 0; i < repaired.Count; ++i)
			repairedFinite &= std::isfinite(repaired.Waves[i].Amplitude) && std::isfinite(repaired.Waves[i].DirX);
		ok &= Expect(repairedFinite, "invalid ocean settings fall back to a finite spectrum");
	}

	// 11. 잔물결 대역은 정점 대역보다 짧고(약 5cm까지), 표현한 몫과 러프니스 몫을 합친 평균 제곱 기울기가 Cox–Munk 관측값과 같다.
	{
		const OceanWavesComponent defaults;
		f32 shortestVertex = 1.0e9f;
		f32 resolved = 0.f;
		for (uint32 i = 0; i < spectrum.Count; ++i)
		{
			const auto& wave = spectrum.Waves[i];
			shortestVertex = std::min(shortestVertex, wave.Wavelength);
			const f32 slope = 2.f * 3.14159265f / wave.Wavelength * wave.Amplitude;
			resolved += 0.5f * slope * slope;
		}
		bool detailOrdered = true;
		f32 shortestDetail = 1.0e9f;
		f32 rippleVariance = 0.f;
		for (const auto& wave : spectrum.Detail)
		{
			const f32 wavelength = 2.f * 3.14159265f / std::sqrt(wave.KX * wave.KX + wave.KZ * wave.KZ);
			detailOrdered &= std::isfinite(wave.Slope) && wave.Slope > 0.f && wavelength < shortestVertex;
			shortestDetail = std::min(shortestDetail, wavelength);
			rippleVariance += 0.5f * wave.Slope * wave.Slope;
		}
		resolved += rippleVariance;
		// GPU 잔물결 맵의 진폭(√분산)과 타일 크기(가장 긴 맵 파장 = T/4가 정점 대역 끝과 이어짐)
		ok &= Expect(std::abs(spectrum.RippleSlopeVariance - rippleVariance) < 1.0e-6f && spectrum.RippleTileSize >= 4.f
			&& spectrum.RippleTileSize <= 32.f && spectrum.RippleTileSize * 0.25f <= shortestVertex * 1.05f, "ripple map tile and variance follow the detail band");
		const f32 coxMunk = 0.003f + 0.00512f * defaults.WindSpeed;
		ok &= Expect(detailOrdered && shortestDetail < 0.08f, "detail ripples continue the spectrum down to centimetre waves");
		ok &= Expect(spectrum.UnresolvedSlopeVariance > 0.f && std::abs(resolved + spectrum.UnresolvedSlopeVariance - coxMunk) < 1.0e-4f,
			"resolved plus unresolved slope variance matches Cox-Munk");
	}

	return ok ? 0 : 1;
}
