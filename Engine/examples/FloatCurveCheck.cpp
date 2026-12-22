#include "FloatCurve.h"
#include "Easing.h"
#include "ReflectionRegistry.h"
#include <archive/JsonArchive.h>
#include <reflection_archive/ReflectionArchiveAdapter.h>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>

namespace
{
	bool NearlyEqual(float a, float b, float eps = 1e-4f) { return std::abs(a - b) <= eps; }

	int Fail(const char* message, int code = 1)
	{
		std::cerr << "FloatCurveCheck failed: " << message << '\n';
		return code;
	}
}

int main()
{
	using namespace Engine;

	// 1. 31종 GLM 이징 경계값(0, 1) 및 범위 밖/NaN 안전성 검사 (Debug assert 미발생 확인)
	for (uint8 i = 0; i <= static_cast<uint8>(EEasingType::BounceInOut); ++i)
	{
		const auto type = static_cast<EEasingType>(i);
		if (!NearlyEqual(EvaluateEasing(type, 0.0f), 0.0f) || !NearlyEqual(EvaluateEasing(type, 1.0f), 1.0f))
			return Fail("Easing endpoint boundary [0, 1] mismatch.", 1);
		if (!NearlyEqual(EvaluateEasing(type, -0.25f), 0.0f) || !NearlyEqual(EvaluateEasing(type, 1.25f), 1.0f))
			return Fail("Easing out-of-range clamp failed.", 2);
		if (!NearlyEqual(EvaluateEasing(type, std::numeric_limits<float>::quiet_NaN()), 0.0f))
			return Fail("Easing NaN guard failed.", 3);

		const float midClamped = EvaluateEasingClamped01(type, 0.15f);
		if (midClamped < 0.0f || midClamped > 1.0f)
			return Fail("EvaluateEasingClamped01 exceeded [0, 1].", 4);
	}
	if (!(EvaluateEasing(EEasingType::BackIn, 0.2f) < 0.0f))
		return Fail("BackIn expected negative overshoot.", 5);
	if (!(EvaluateEasing(EEasingType::BackOut, 0.8f) > 1.0f))
		return Fail("BackOut expected > 1.0 overshoot.", 6);

	// 2. 극단적 비균등 키 간격(0.0 -> 0.05 급상승 후 0.05 -> 1.00 완만 상승)에서 AutoClamped 단조성(역행·오버슈트 0) 검증
	FloatCurve curve;
	curve.AddKey(0.0f, 0.0f, 0.0f, 0.0f, ECurveInterpMode::CubicBezier, ETangentMode::AutoClamped);
	curve.AddKey(0.05f, 0.90f, 0.0f, 0.0f, ECurveInterpMode::CubicBezier, ETangentMode::AutoClamped);
	curve.AddKey(1.0f, 1.0f, 0.0f, 0.0f, ECurveInterpMode::CubicBezier, ETangentMode::AutoClamped);

	float prev = curve.Evaluate(0.0f);
	for (int s = 1; s <= 500; ++s)
	{
		const float t = static_cast<float>(s) / 500.0f;
		const float cur = curve.Evaluate(t);
		if (cur + 1e-6f < prev || cur < -1e-6f || cur > 1.0f + 1e-6f)
			return Fail("AutoClamped non-uniform spacing violated monotonicity or overshoot.", 7);
		prev = cur;
	}

	// 3. Aligned 모드 좌우 탄젠트 동기화 확인
	FloatCurve alignedCurve;
	alignedCurve.AddKey(0.0f, 0.0f, 0.0f, 0.0f, ECurveInterpMode::CubicBezier, ETangentMode::Free);
	alignedCurve.AddKey(0.5f, 0.5f, 1.75f, -0.5f, ECurveInterpMode::CubicBezier, ETangentMode::Aligned);
	alignedCurve.AddKey(1.0f, 1.0f, 0.0f, 0.0f, ECurveInterpMode::CubicBezier, ETangentMode::Free);
	if (!NearlyEqual(alignedCurve.keys[1].outTangent, 1.75f))
		return Fail("Aligned tangent mode did not synchronize outTangent with inTangent.", 8);

	// 4. 구버전 JSON(tangentMode 필드 누락) 역직렬화 및 신규 필드 왕복 직렬화 호환 검증
	{
		const auto* engineRegistry = ReflectionRegistry::Create();
		if (!engineRegistry) return Fail("ReflectionRegistry::Create failed.", 9);
		struct ReflectionScope { ~ReflectionScope() { ReflectionRegistry::Destroy(); } } scope;

		const auto& types = engineRegistry->GetRegistry();
		const auto& codecs = engineRegistry->GetPropertyCodecs();
		const auto* curveType = types.FindType<FloatCurve>();
		if (!curveType) return Fail("FloatCurve reflection type missing.", 10);

		constexpr auto legacyJson = R"({"Curve":{"keys":[{"time":0.0,"value":0.0,"inTangent":0.0,"outTangent":2.5,"interpMode":2},{"time":1.0,"value":1.0,"inTangent":0.0,"outTangent":0.0,"interpMode":2}]}})";
		archive::JsonArchive legacyReader;
		FloatCurve loaded;
		if (!legacyReader.Decode(legacyJson) ||
			!archive_reflection::ReadObject(legacyReader, "Curve", *curveType, loaded, &types, &codecs) ||
			loaded.GetKeyCount() != 2)
		{
			return Fail("Legacy FloatCurve JSON decode failed.", 11);
		}
		if (loaded.keys[0].tangentMode != ETangentMode::Free || !NearlyEqual(loaded.keys[0].outTangent, 2.5f))
			return Fail("Legacy FloatCurve did not default to ETangentMode::Free or lost outTangent.", 12);

		archive::JsonArchive writer;
		std::string serialized;
		if (!archive_reflection::WriteObject(writer, "Curve", *curveType, reflection::ObjectView::From(curve), &types, &codecs) ||
			!writer.Encode(serialized))
		{
			return Fail("AutoClamped FloatCurve encode failed.", 13);
		}

		archive::JsonArchive reader;
		FloatCurve roundTripped;
		if (!reader.Decode(serialized) ||
			!archive_reflection::ReadObject(reader, "Curve", *curveType, roundTripped, &types, &codecs) ||
			!(roundTripped == curve))
		{
			return Fail("AutoClamped FloatCurve round-trip mismatch.", 14);
		}
	}

	// 5. BakeFromEasing(clamp01=true) 단조 범위 보존 검증
	const FloatCurve baked = FloatCurve::BakeFromEasing(EEasingType::BackOut, 0.0f, 1.0f, 0.0f, 1.0f, 11, true);
	for (int s = 0; s <= 200; ++s)
	{
		const float v = baked.Evaluate(static_cast<float>(s) / 200.0f);
		if (v < -1e-5f || v > 1.0f + 1e-5f)
			return Fail("BakeFromEasing with clamp01=true exceeded [0, 1].", 15);
	}

	std::cout << "FloatCurveCheck passed.\n";
	return 0;
}
