#pragma once

#include "GraphAnnotations.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <random>

namespace Engine::GraphMath
{

inline float Checked(double value)
{
	if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
		throw std::domain_error("GRAPH_ERROR_MATH_RESULT_IS_NOT_A_FINITE_FLOAT");
	return static_cast<float>(value);
}

inline float AddFloat(float a, float b)
{
	return Checked(static_cast<double>(a) + b);
}

inline float MultiplyFloat(float a, float b)
{
	return Checked(static_cast<double>(a) * b);
}

FUNCTION(GRAPH_PURE("Math.SubtractFloat"), DISPLAY_NAME("NODE_MATH_SUBTRACT_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 0.0f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float SubtractFloat(float a, float b)
{
	return Checked(static_cast<double>(a) - b);
}

FUNCTION(GRAPH_PURE("Math.DivideFloat"), DISPLAY_NAME("NODE_MATH_DIVIDE_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 1.0f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float DivideFloat(float a, float b)
{
	if (b == 0.0f) throw std::domain_error("GRAPH_ERROR_DIVISION_BY_ZERO");
	return Checked(static_cast<double>(a) / b);
}

FUNCTION(GRAPH_PURE("Math.RemainderFloat"), DISPLAY_NAME("NODE_MATH_REMAINDER_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 1.0f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float RemainderFloat(float a, float b)
{
	if (b == 0.0f) throw std::domain_error("GRAPH_ERROR_REMAINDER_BY_ZERO");
	return Checked(std::fmod(a, b));
}

FUNCTION(GRAPH_PURE("Math.NegateFloat"), DISPLAY_NAME("NODE_MATH_NEGATE_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float NegateFloat(float value)
{
	return -value;
}

FUNCTION(GRAPH_PURE("Math.MinFloat"), DISPLAY_NAME("NODE_MATH_MIN_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 0.0f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float MinFloat(float a, float b)
{
	return std::min(a, b);
}

FUNCTION(GRAPH_PURE("Math.MaxFloat"), DISPLAY_NAME("NODE_MATH_MAX_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 0.0f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float MaxFloat(float a, float b)
{
	return std::max(a, b);
}

FUNCTION(GRAPH_PURE("Math.ClampFloat"), DISPLAY_NAME("NODE_MATH_CLAMP_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_DEFAULT("minimum", 0.0f), GRAPH_PIN_DEFAULT("maximum", 1.0f),
	GRAPH_PIN_NAME("value", "PIN_VALUE"), GRAPH_PIN_NAME("minimum", "PIN_MINIMUM"),
	GRAPH_PIN_NAME("maximum", "PIN_MAXIMUM"))
inline float ClampFloat(float value, float minimum, float maximum)
{
	if (minimum > maximum) throw std::domain_error("GRAPH_ERROR_CLAMP_MINIMUM_EXCEEDS_MAXIMUM");
	return std::clamp(value, minimum, maximum);
}

FUNCTION(GRAPH_PURE("Math.SaturateFloat"), DISPLAY_NAME("NODE_MATH_SATURATE_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float SaturateFloat(float value)
{
	return std::clamp(value, 0.0f, 1.0f);
}

FUNCTION(GRAPH_PURE("Math.LerpFloat"), DISPLAY_NAME("NODE_MATH_LERP_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 1.0f), GRAPH_PIN_DEFAULT("t", 0.5f), GRAPH_PIN_NAME("a", "PIN_A"),
	GRAPH_PIN_NAME("b", "PIN_B"), GRAPH_PIN_NAME("t", "PIN_T"))
inline float LerpFloat(float a, float b, float t)
{
	return Checked(std::lerp(static_cast<double>(a), static_cast<double>(b), static_cast<double>(t)));
}

FUNCTION(GRAPH_PURE("Math.InverseLerpFloat"), DISPLAY_NAME("NODE_MATH_INVERSE_LERP_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 1.0f), GRAPH_PIN_DEFAULT("value", 0.0f),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float InverseLerpFloat(float a, float b, float value)
{
	if (a == b) throw std::domain_error("GRAPH_ERROR_INVERSELERP_INTERVAL_HAS_ZERO_WIDTH");
	return Checked((static_cast<double>(value) - a) / (static_cast<double>(b) - a));
}

FUNCTION(GRAPH_PURE("Math.RemapFloat"), DISPLAY_NAME("NODE_MATH_REMAP_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_DEFAULT("inMin", 0.0f), GRAPH_PIN_DEFAULT("inMax", 1.0f),
	GRAPH_PIN_DEFAULT("outMin", 0.0f), GRAPH_PIN_DEFAULT("outMax", 1.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"),
	GRAPH_PIN_NAME("inMin", "PIN_IN_MIN"), GRAPH_PIN_NAME("inMax", "PIN_IN_MAX"), GRAPH_PIN_NAME("outMin", "PIN_OUT_MIN"),
	GRAPH_PIN_NAME("outMax", "PIN_OUT_MAX"))
inline float RemapFloat(float value, float inMin, float inMax, float outMin, float outMax)
{
	if (inMin == inMax) throw std::domain_error("GRAPH_ERROR_REMAP_INPUT_INTERVAL_HAS_ZERO_WIDTH");
	const double t = (static_cast<double>(value) - inMin) / (static_cast<double>(inMax) - inMin);
	return Checked(std::lerp(static_cast<double>(outMin), static_cast<double>(outMax), t));
}

FUNCTION(GRAPH_PURE("Math.SmoothStepFloat"), DISPLAY_NAME("NODE_MATH_SMOOTH_STEP_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("edge0", 0.0f), GRAPH_PIN_DEFAULT("edge1", 1.0f), GRAPH_PIN_DEFAULT("value", 0.0f),
	GRAPH_PIN_NAME("edge0", "PIN_EDGE0"), GRAPH_PIN_NAME("edge1", "PIN_EDGE1"), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float SmoothStepFloat(float edge0, float edge1, float value)
{
	if (edge0 >= edge1) throw std::domain_error("GRAPH_ERROR_SMOOTHSTEP_REQUIRES_EDGE0_EDGE1");
	const double t = std::clamp((static_cast<double>(value) - edge0) / (static_cast<double>(edge1) - edge0), 0.0, 1.0);
	return static_cast<float>(t * t * (3.0 - 2.0 * t));
}

FUNCTION(GRAPH_PURE("Math.SqrtFloat"), DISPLAY_NAME("NODE_MATH_SQRT_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float SqrtFloat(float value)
{
	if (value < 0.0f) throw std::domain_error("GRAPH_ERROR_SQRT_REQUIRES_A_NON_NEGATIVE_INPUT");
	return std::sqrt(value);
}

FUNCTION(GRAPH_PURE("Math.PowFloat"), DISPLAY_NAME("NODE_MATH_POW_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("base", 1.0f), GRAPH_PIN_DEFAULT("exponent", 1.0f), GRAPH_PIN_NAME("base", "PIN_BASE"),
	GRAPH_PIN_NAME("exponent", "PIN_EXPONENT"))
inline float PowFloat(float base, float exponent)
{
	return Checked(std::pow(static_cast<double>(base), static_cast<double>(exponent)));
}

FUNCTION(GRAPH_PURE("Math.ExpFloat"), DISPLAY_NAME("NODE_MATH_EXP_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float ExpFloat(float value)
{
	return Checked(std::exp(static_cast<double>(value)));
}

FUNCTION(GRAPH_PURE("Math.LogFloat"), DISPLAY_NAME("NODE_MATH_LOG_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 1.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float LogFloat(float value)
{
	if (value <= 0.0f) throw std::domain_error("GRAPH_ERROR_LOG_REQUIRES_A_POSITIVE_INPUT");
	return std::log(value);
}

FUNCTION(GRAPH_PURE("Math.Log2Float"), DISPLAY_NAME("NODE_MATH_LOG2_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 1.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float Log2Float(float value)
{
	if (value <= 0.0f) throw std::domain_error("GRAPH_ERROR_LOG2_REQUIRES_A_POSITIVE_INPUT");
	return std::log2(value);
}

FUNCTION(GRAPH_PURE("Math.FloorFloat"), DISPLAY_NAME("NODE_MATH_FLOOR_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float FloorFloat(float value)
{
	return Checked(std::floor(static_cast<double>(value)));
}

FUNCTION(GRAPH_PURE("Math.CeilFloat"), DISPLAY_NAME("NODE_MATH_CEIL_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float CeilFloat(float value)
{
	return Checked(std::ceil(static_cast<double>(value)));
}

FUNCTION(GRAPH_PURE("Math.RoundFloat"), DISPLAY_NAME("NODE_MATH_ROUND_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float RoundFloat(float value)
{
	return Checked(std::round(static_cast<double>(value)));
}

FUNCTION(GRAPH_PURE("Math.TruncFloat"), DISPLAY_NAME("NODE_MATH_TRUNC_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float TruncFloat(float value)
{
	return Checked(std::trunc(static_cast<double>(value)));
}

FUNCTION(GRAPH_PURE("Math.SinFloat"), DISPLAY_NAME("NODE_MATH_SIN_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"), TOOLTIP("TOOLTIP_MATH_ANGLES_IN_RADIANS"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float SinFloat(float value)
{
	return Checked(std::sin(static_cast<double>(value)));
}

FUNCTION(GRAPH_PURE("Math.CosFloat"), DISPLAY_NAME("NODE_MATH_COS_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"), TOOLTIP("TOOLTIP_MATH_ANGLES_IN_RADIANS"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float CosFloat(float value)
{
	return Checked(std::cos(static_cast<double>(value)));
}

FUNCTION(GRAPH_PURE("Math.TanFloat"), DISPLAY_NAME("NODE_MATH_TAN_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"), TOOLTIP("TOOLTIP_MATH_ANGLES_IN_RADIANS"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float TanFloat(float value)
{
	return Checked(std::tan(static_cast<double>(value)));
}

FUNCTION(GRAPH_PURE("Math.AtanFloat"), DISPLAY_NAME("NODE_MATH_ATAN_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"), TOOLTIP("TOOLTIP_MATH_ANGLES_IN_RADIANS"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float AtanFloat(float value)
{
	return Checked(std::atan(static_cast<double>(value)));
}

FUNCTION(GRAPH_PURE("Math.AsinFloat"), DISPLAY_NAME("NODE_MATH_ASIN_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"), TOOLTIP("TOOLTIP_MATH_ANGLES_IN_RADIANS"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float AsinFloat(float value)
{
	if (value < -1.0f || value > 1.0f) throw std::domain_error("GRAPH_ERROR_ASIN_INPUT_MUST_BE_IN_1_1");
	return std::asin(value);
}

FUNCTION(GRAPH_PURE("Math.AcosFloat"), DISPLAY_NAME("NODE_MATH_ACOS_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"), TOOLTIP("TOOLTIP_MATH_ANGLES_IN_RADIANS"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float AcosFloat(float value)
{
	if (value < -1.0f || value > 1.0f) throw std::domain_error("GRAPH_ERROR_ACOS_INPUT_MUST_BE_IN_1_1");
	return std::acos(value);
}

FUNCTION(GRAPH_PURE("Math.Atan2Float"), DISPLAY_NAME("NODE_MATH_ATAN2_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"), TOOLTIP("TOOLTIP_MATH_ANGLES_IN_RADIANS"),
	GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("x", 1.0f), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("x", "PIN_X"))
inline float Atan2Float(float y, float x)
{
	if (x == 0.0f && y == 0.0f) throw std::domain_error("GRAPH_ERROR_ATAN2_DIRECTION_HAS_ZERO_LENGTH");
	return std::atan2(y, x);
}

FUNCTION(GRAPH_PURE("Math.RadiansFloat"), DISPLAY_NAME("NODE_MATH_RADIANS_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("degrees", 0.0f), GRAPH_PIN_NAME("degrees", "PIN_DEGREES"))
inline float RadiansFloat(float degrees)
{
	return Checked(static_cast<double>(degrees) * std::numbers::pi / 180.0);
}

FUNCTION(GRAPH_PURE("Math.DegreesFloat"), DISPLAY_NAME("NODE_MATH_DEGREES_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("radians", 0.0f), GRAPH_PIN_NAME("radians", "PIN_RADIANS"))
inline float DegreesFloat(float radians)
{
	return Checked(static_cast<double>(radians) * 180.0 / std::numbers::pi);
}

FUNCTION(GRAPH_PURE("Math.PiFloat"), DISPLAY_NAME("NODE_MATH_PI_FLOAT"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"))
inline float PiFloat()
{
	return std::numbers::pi_v<float>;
}

FUNCTION(GRAPH_PURE("Math.EqualFloat"), DISPLAY_NAME("NODE_MATH_EQUAL_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 0.0f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool EqualFloat(float a, float b)
{
	return a == b;
}

FUNCTION(GRAPH_PURE("Math.NotEqualFloat"), DISPLAY_NAME("NODE_MATH_NOT_EQUAL_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 0.0f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool NotEqualFloat(float a, float b)
{
	return a != b;
}

FUNCTION(GRAPH_PURE("Math.LessOrEqualFloat"), DISPLAY_NAME("NODE_MATH_LESS_OR_EQUAL_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 0.0f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool LessOrEqualFloat(float a, float b)
{
	return a <= b;
}

FUNCTION(GRAPH_PURE("Math.GreaterOrEqualFloat"), DISPLAY_NAME("NODE_MATH_GREATER_OR_EQUAL_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 0.0f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool GreaterOrEqualFloat(float a, float b)
{
	return a >= b;
}

FUNCTION(GRAPH_PURE("Math.NearlyEqualFloat"), DISPLAY_NAME("NODE_MATH_NEARLY_EQUAL_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("a", 0.0f), GRAPH_PIN_DEFAULT("b", 0.0f), GRAPH_PIN_DEFAULT("tolerance", 0.0001f),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"), GRAPH_PIN_NAME("tolerance", "PIN_TOLERANCE"))
inline bool NearlyEqualFloat(float a, float b, float tolerance)
{
	if (tolerance < 0.0f) throw std::domain_error("GRAPH_ERROR_TOLERANCE_MUST_BE_NON_NEGATIVE");
	return std::abs(static_cast<double>(a) - b) <= tolerance;
}

FUNCTION(GRAPH_PURE("Math.AddInt"), DISPLAY_NAME("NODE_MATH_ADD_INT"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline std::int64_t AddInt(std::int64_t a, std::int64_t b)
{
	const auto min = std::numeric_limits<std::int64_t>::min();
	const auto max = std::numeric_limits<std::int64_t>::max();
	if ((b > 0 && a > max - b) || (b < 0 && a < min - b)) throw std::overflow_error("GRAPH_ERROR_INT_ADDITION_OVERFLOW");
	return a + b;
}

FUNCTION(GRAPH_PURE("Math.SubtractInt"), DISPLAY_NAME("NODE_MATH_SUBTRACT_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline std::int64_t SubtractInt(std::int64_t a, std::int64_t b)
{
	const auto min = std::numeric_limits<std::int64_t>::min();
	const auto max = std::numeric_limits<std::int64_t>::max();
	if ((b > 0 && a < min + b) || (b < 0 && a > max + b)) throw std::overflow_error("GRAPH_ERROR_INT_SUBTRACTION_OVERFLOW");
	return a - b;
}

FUNCTION(GRAPH_PURE("Math.MultiplyInt"), DISPLAY_NAME("NODE_MATH_MULTIPLY_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 1), GRAPH_PIN_DEFAULT("b", 1), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline std::int64_t MultiplyInt(std::int64_t a, std::int64_t b)
{
	const auto min = std::numeric_limits<std::int64_t>::min();
	const auto max = std::numeric_limits<std::int64_t>::max();
	if ((a > 0 && ((b > 0 && a > max / b) || (b < 0 && b < min / a))) ||
		(a < 0 && ((b > 0 && a < min / b) || (b < 0 && a < max / b))))
		throw std::overflow_error("GRAPH_ERROR_INT_MULTIPLICATION_OVERFLOW");
	return a * b;
}

FUNCTION(GRAPH_PURE("Math.DivideInt"), DISPLAY_NAME("NODE_MATH_DIVIDE_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 1), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline std::int64_t DivideInt(std::int64_t a, std::int64_t b)
{
	if (b == 0) throw std::domain_error("GRAPH_ERROR_INT_DIVISION_BY_ZERO");
	if (a == std::numeric_limits<std::int64_t>::min() && b == -1) throw std::overflow_error("GRAPH_ERROR_INT_DIVISION_OVERFLOW");
	return a / b;
}

FUNCTION(GRAPH_PURE("Math.RemainderInt"), DISPLAY_NAME("NODE_MATH_REMAINDER_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 1), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline std::int64_t RemainderInt(std::int64_t a, std::int64_t b)
{
	if (b == 0) throw std::domain_error("GRAPH_ERROR_INT_REMAINDER_BY_ZERO");
	if (a == std::numeric_limits<std::int64_t>::min() && b == -1) return 0;
	return a % b;
}

FUNCTION(GRAPH_PURE("Math.MinInt"), DISPLAY_NAME("NODE_MATH_MIN_INT"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline std::int64_t MinInt(std::int64_t a, std::int64_t b)
{
	return std::min(a, b);
}

FUNCTION(GRAPH_PURE("Math.MaxInt"), DISPLAY_NAME("NODE_MATH_MAX_INT"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline std::int64_t MaxInt(std::int64_t a, std::int64_t b)
{
	return std::max(a, b);
}

FUNCTION(GRAPH_PURE("Math.ClampInt"), DISPLAY_NAME("NODE_MATH_CLAMP_INT"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("value", 0), GRAPH_PIN_DEFAULT("minimum", 0), GRAPH_PIN_DEFAULT("maximum", 1),
	GRAPH_PIN_NAME("value", "PIN_VALUE"), GRAPH_PIN_NAME("minimum", "PIN_MINIMUM"),
	GRAPH_PIN_NAME("maximum", "PIN_MAXIMUM"))
inline std::int64_t ClampInt(std::int64_t value, std::int64_t minimum, std::int64_t maximum)
{
	if (minimum > maximum) throw std::domain_error("GRAPH_ERROR_CLAMP_MINIMUM_EXCEEDS_MAXIMUM");
	return std::clamp(value, minimum, maximum);
}

FUNCTION(GRAPH_PURE("Math.IntToFloat"), DISPLAY_NAME("NODE_MATH_INT_TO_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("value", 0), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float IntToFloat(std::int64_t value)
{
	return static_cast<float>(value);
}

FUNCTION(GRAPH_PURE("Math.FloatToInt"), DISPLAY_NAME("NODE_MATH_FLOAT_TO_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline std::int64_t FloatToInt(float value)
{
	const double number = std::trunc(static_cast<double>(value));
	if (!std::isfinite(number) || number < -9223372036854775808.0 || number >= 9223372036854775808.0)
		throw std::overflow_error("GRAPH_ERROR_FLOAT_IS_OUTSIDE_THE_INT_RANGE");
	return static_cast<std::int64_t>(number);
}

FUNCTION(GRAPH_PURE("Math.NegateInt"), DISPLAY_NAME("NODE_MATH_NEGATE_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("value", 0), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline std::int64_t NegateInt(std::int64_t value)
{
	if (value == std::numeric_limits<std::int64_t>::min()) throw std::overflow_error("GRAPH_ERROR_INT_NEGATION_OVERFLOW");
	return -value;
}

FUNCTION(GRAPH_PURE("Math.AbsInt"), DISPLAY_NAME("NODE_MATH_ABS_INT"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("value", 0), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline std::int64_t AbsInt(std::int64_t value)
{
	return value < 0 ? NegateInt(value) : value;
}

FUNCTION(GRAPH_PURE("Math.EqualInt"), DISPLAY_NAME("NODE_MATH_EQUAL_INT"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool EqualInt(std::int64_t a, std::int64_t b)
{
	return a == b;
}

FUNCTION(GRAPH_PURE("Math.NotEqualInt"), DISPLAY_NAME("NODE_MATH_NOT_EQUAL_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool NotEqualInt(std::int64_t a, std::int64_t b)
{
	return a != b;
}

FUNCTION(GRAPH_PURE("Math.GreaterInt"), DISPLAY_NAME("NODE_MATH_GREATER_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool GreaterInt(std::int64_t a, std::int64_t b)
{
	return a > b;
}

FUNCTION(GRAPH_PURE("Math.LessInt"), DISPLAY_NAME("NODE_MATH_LESS_INT"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool LessInt(std::int64_t a, std::int64_t b)
{
	return a < b;
}

FUNCTION(GRAPH_PURE("Math.GreaterOrEqualInt"), DISPLAY_NAME("NODE_MATH_GREATER_OR_EQUAL_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool GreaterOrEqualInt(std::int64_t a, std::int64_t b)
{
	return a >= b;
}

FUNCTION(GRAPH_PURE("Math.LessOrEqualInt"), DISPLAY_NAME("NODE_MATH_LESS_OR_EQUAL_INT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_INT"),
	GRAPH_PIN_DEFAULT("a", 0), GRAPH_PIN_DEFAULT("b", 0), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline bool LessOrEqualInt(std::int64_t a, std::int64_t b)
{
	return a <= b;
}

FUNCTION(GRAPH_PURE("Math.SignFloat"), DISPLAY_NAME("NODE_MATH_SIGN_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float SignFloat(float value)
{
	return value > 0.0f ? 1.0f : (value < 0.0f ? -1.0f : 0.0f);
}

FUNCTION(GRAPH_PURE("Math.FractFloat"), DISPLAY_NAME("NODE_MATH_FRACT_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float FractFloat(float value)
{
	return value - std::floor(value);
}

FUNCTION(GRAPH_PURE("Math.StepFloat"), DISPLAY_NAME("NODE_MATH_STEP_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("edge", 0.0f), GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("edge", "PIN_EDGE"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float StepFloat(float edge, float value)
{
	return value < edge ? 0.0f : 1.0f;
}

FUNCTION(GRAPH_PURE("Math.RandomFloatInRange"), DISPLAY_NAME("NODE_MATH_RANDOM_FLOAT_IN_RANGE"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_RANDOM"),
	GRAPH_PIN_DEFAULT("min", 0.0f), GRAPH_PIN_DEFAULT("max", 1.0f), GRAPH_PIN_NAME("min", "PIN_MIN"),
	GRAPH_PIN_NAME("max", "PIN_MAX"))
	inline float RandomFloatInRange(float min, float max)
{
	static thread_local std::mt19937 gen{ std::random_device{}() };
	std::uniform_real_distribution<float> dist(min, max);
	return dist(gen);
}

FUNCTION(GRAPH_PURE("Math.SinDeg"), DISPLAY_NAME("NODE_MATH_SIN_DEG"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_TRIG"),
	GRAPH_PIN_DEFAULT("deg", 0.0f), GRAPH_PIN_NAME("deg", "PIN_DEG"))
	inline float SinDeg(float deg)
{
	constexpr float toRad = static_cast<float>(std::numbers::pi / 180.0);
	return std::sin(deg * toRad);
}

FUNCTION(GRAPH_PURE("Math.CosDeg"), DISPLAY_NAME("NODE_MATH_COS_DEG"), CATEGORY("CATEGORY_MATH/CATEGORY_MATH_TRIG"),
	GRAPH_PIN_DEFAULT("deg", 0.0f), GRAPH_PIN_NAME("deg", "PIN_DEG"))
	inline float CosDeg(float deg)
{
	constexpr float toRad = static_cast<float>(std::numbers::pi / 180.0);
	return std::cos(deg * toRad);
}
}