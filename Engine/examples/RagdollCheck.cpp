#include "RagdollSystem.h"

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

	// y = 5 높이에서 x 방향으로 누운 6개 입자 체인(간격 1).
	RagdollComponent MakeChain()
	{
		RagdollComponent ragdoll;
		for (int32 i = 0; i < 6; ++i)
		{
			RagdollParticle p;
			p.Bone = i;
			p.Parent = i - 1;
			p.RestLength = i == 0 ? 0.f : 1.f;
			p.Pos = p.Prev = vec3(static_cast<f32>(i), 5.f, 0.f);
			ragdoll.Particles.push_back(p);
		}
		return ragdoll;
	}

	f32 MaxLengthError(const RagdollComponent& ragdoll)
	{
		f32 error = 0.f;
		for (const auto& p : ragdoll.Particles)
			if (p.Parent >= 0)
				error = std::max(error, std::abs(glm::length(p.Pos - ragdoll.Particles[p.Parent].Pos) - p.RestLength));
		return error;
	}
}

int main()
{
	bool ok = true;
	constexpr f32 dt = 1.0f / 60.0f;

	// 1. 바닥 없는 자유낙하: 1초 후 약 4.9m 낙하하고 거리가 유지된다.
	{
		auto ragdoll = MakeChain();
		ragdoll.Damping = 0.f;
		f32 worstError = 0.f;
		for (int i = 0; i < 60; ++i)
		{
			RagdollSystem::Step(ragdoll, dt, nullptr);
			worstError = std::max(worstError, MaxLengthError(ragdoll));
		}
		const f32 drop = 5.f - ragdoll.Particles[3].Pos.y;
		ok &= Expect(std::abs(drop - 4.9f) < 0.2f, "free fall drops about 4.9 m in 1 s");
		ok &= Expect(worstError < 0.02f, "parent-child distance holds while falling");
	}

	// 2. 바닥(y = 0): 떨어진 뒤 바닥 위에서 멈추고 거리가 유지된다.
	{
		auto ragdoll = MakeChain();
		const auto ground = [](const vec3&) { return 0.f; };
		f32 worstError = 0.f;
		bool finite = true;
		for (int i = 0; i < 600; ++i)
		{
			RagdollSystem::Step(ragdoll, dt, ground);
			worstError = std::max(worstError, MaxLengthError(ragdoll));
			for (const auto& p : ragdoll.Particles) finite &= std::isfinite(p.Pos.x + p.Pos.y + p.Pos.z);
		}
		bool onGround = true;
		bool settled = true;
		for (const auto& p : ragdoll.Particles)
		{
			onGround &= p.Pos.y >= ragdoll.Radius - 0.001f && p.Pos.y <= ragdoll.Radius + 0.02f;
			settled &= glm::length(p.Pos - p.Prev) < 0.001f;
		}
		ok &= Expect(finite, "positions stay finite");
		ok &= Expect(worstError < 0.05f, "parent-child distance holds through landing");
		ok &= Expect(onGround, "chain rests on the ground at Radius height");
		ok &= Expect(settled, "chain comes to rest");
	}

	return ok ? 0 : 1;
}
