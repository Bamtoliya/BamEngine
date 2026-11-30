#include "AnimationIK.h"

#include <cmath>
#include <iostream>
#include <string_view>

namespace
{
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

	bool Near(Engine::f32 a, Engine::f32 b, Engine::f32 eps = 1e-4f) { return std::abs(a - b) <= eps; }
}

int main()
{
	using namespace Engine;
	std::cout << "=== FootIK Check Starting ===" << '\n';

	bool ok = true;

	// SmoothToward: dt/speed가 0이면 즉시, 아니면 비율만큼 이동, 과도한 dt*speed는 목표를 넘지 않는다.
	ok &= Expect(Near(FootGroundIK::SmoothToward(0.0f, 1.0f, 10.0f, 0.0f), 1.0f), "SmoothToward snaps when dt is 0");
	ok &= Expect(Near(FootGroundIK::SmoothToward(0.0f, 1.0f, 0.0f, 0.1f), 1.0f), "SmoothToward snaps when speed is 0");
	ok &= Expect(Near(FootGroundIK::SmoothToward(0.0f, 1.0f, 10.0f, 0.05f), 0.5f), "SmoothToward moves dt*speed of the way");
	ok &= Expect(Near(FootGroundIK::SmoothToward(0.0f, 1.0f, 10.0f, 1.0f), 1.0f), "SmoothToward never overshoots");

	// FootDelta: 지면 0.2 + 오프셋 0.05 = 0.25가 목표 높이.
	ok &= Expect(Near(FootGroundIK::FootDelta(0.2f, 0.05f, 0.0f, 0.0f), 0.25f), "FootDelta raises a foot below the ground");
	ok &= Expect(Near(FootGroundIK::FootDelta(-0.1f, 0.05f, 0.0f, 0.0f), -0.05f), "FootDelta lowers a foot above lower ground");
	ok &= Expect(Near(FootGroundIK::FootDelta(0.0f, 0.05f, 0.30f, 0.0f), -0.25f), "FootDelta fully snaps a lifted foot when blend height is 0");
	ok &= Expect(Near(FootGroundIK::FootDelta(0.0f, 0.0f, 0.30f, 0.15f), 0.0f), "FootDelta is 0 when foot is above blend height");
	ok &= Expect(Near(FootGroundIK::FootDelta(0.0f, 0.0f, 0.075f, 0.15f), -0.075f * 0.5f), "FootDelta halves correction at half blend height");
	ok &= Expect(Near(FootGroundIK::FootDelta(0.2f, 0.0f, 0.0f, 0.15f), 0.2f), "FootDelta keeps full raise for a foot below the ground");

	// PelvisDrop: 가장 낮은 발 기준, 위로는 올리지 않고, 한계로 제한, 발 없음은 0.
	const f32 both[2] = { -0.1f, -0.3f };
	ok &= Expect(Near(FootGroundIK::PelvisDrop(both, 2, 0.4f), -0.3f), "PelvisDrop follows the lowest foot");
	ok &= Expect(Near(FootGroundIK::PelvisDrop(both, 2, 0.2f), -0.2f), "PelvisDrop is clamped by maxPelvisOffset");
	const f32 raised[2] = { 0.2f, 0.1f };
	ok &= Expect(Near(FootGroundIK::PelvisDrop(raised, 2, 0.4f), 0.0f), "PelvisDrop never raises the pelvis");
	ok &= Expect(Near(FootGroundIK::PelvisDrop(nullptr, 0, 0.4f), 0.0f), "PelvisDrop is 0 with no ground hits");

	std::cout << (ok ? "=== FootIK Check Passed ===" : "=== FootIK Check FAILED ===") << '\n';
	return ok ? 0 : 1;
}
