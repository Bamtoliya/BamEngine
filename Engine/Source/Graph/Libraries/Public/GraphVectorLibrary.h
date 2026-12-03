#pragma once

#include "GraphMathLibrary.h"
#include <array>

namespace Engine::GraphVector
{
using Float2 = std::array<float, 2>;
using Float3 = std::array<float, 3>;
using Float4 = std::array<float, 4>;

template<std::size_t N>
inline double LengthSquared(std::array<float, N> value)
{
	double result = 0.0;
	for (float item : value) result += static_cast<double>(item) * item;
	return result;
}

template<std::size_t N>
inline std::array<float, N> Normalize(std::array<float, N> value)
{
	const double length = std::sqrt(LengthSquared(value));
	if (length == 0.0) throw std::domain_error("GRAPH_ERROR_CANNOT_NORMALIZE_A_ZERO_LENGTH_VECTOR");
	for (float& item : value) item = GraphMath::Checked(item / length);
	return value;
}

FUNCTION(GRAPH_PURE("Math.MakeFloat2"), DISPLAY_NAME("NODE_MATH_MAKE_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"))
inline Float2 MakeFloat2(float x, float y)
{
	return { x, y };
}

FUNCTION(GRAPH_PURE("Math.AddFloat2"), DISPLAY_NAME("NODE_MATH_ADD_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float2 AddFloat2(Float2 a, Float2 b)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::AddFloat(a[i], b[i]);
	return a;
}

FUNCTION(GRAPH_PURE("Math.SubtractFloat2"), DISPLAY_NAME("NODE_MATH_SUBTRACT_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float2 SubtractFloat2(Float2 a, Float2 b)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::SubtractFloat(a[i], b[i]);
	return a;
}

// 성분별 곱(셰이더의 Float2 * Float2과 같다).
FUNCTION(GRAPH_PURE("Math.MultiplyFloat2"), DISPLAY_NAME("NODE_MATH_MULTIPLY_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float2 MultiplyFloat2(Float2 a, Float2 b)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::MultiplyFloat(a[i], b[i]);
	return a;
}

FUNCTION(GRAPH_PURE("Math.ScaleFloat2"), DISPLAY_NAME("NODE_MATH_SCALE_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_DEFAULT("scale", 1.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"), GRAPH_PIN_NAME("scale", "PIN_SCALE"))
inline Float2 ScaleFloat2(Float2 value, float scale)
{
	for (float& item : value) item = GraphMath::MultiplyFloat(item, scale);
	return value;
}

FUNCTION(GRAPH_PURE("Math.DotFloat2"), DISPLAY_NAME("NODE_MATH_DOT_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float DotFloat2(Float2 a, Float2 b)
{
	double result = 0.0;
	for (std::size_t i = 0; i < a.size(); ++i) result += static_cast<double>(a[i]) * b[i];
	return GraphMath::Checked(result);
}

FUNCTION(GRAPH_PURE("Math.LengthFloat2"), DISPLAY_NAME("NODE_MATH_LENGTH_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float LengthFloat2(Float2 value)
{
	return GraphMath::Checked(std::sqrt(LengthSquared(value)));
}

FUNCTION(GRAPH_PURE("Math.DistanceFloat2"), DISPLAY_NAME("NODE_MATH_DISTANCE_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float DistanceFloat2(Float2 a, Float2 b)
{
	double squared = 0.0;
	for (std::size_t i = 0; i < a.size(); ++i)
	{
		const double delta = static_cast<double>(a[i]) - b[i];
		squared += delta * delta;
	}
	return GraphMath::Checked(std::sqrt(squared));
}

FUNCTION(GRAPH_PURE("Math.NormalizeFloat2"), DISPLAY_NAME("NODE_MATH_NORMALIZE_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline Float2 NormalizeFloat2(Float2 value)
{
	return Normalize(value);
}

FUNCTION(GRAPH_PURE("Math.LerpFloat2"), DISPLAY_NAME("NODE_MATH_LERP_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_DEFAULT("t", 0.5f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"), GRAPH_PIN_NAME("t", "PIN_T"))
inline Float2 LerpFloat2(Float2 a, Float2 b, float t)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::LerpFloat(a[i], b[i], t);
	return a;
}

FUNCTION(GRAPH_PURE("Math.XFloat2"), DISPLAY_NAME("NODE_MATH_X_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float XFloat2(Float2 value)
{
	return value[0];
}

FUNCTION(GRAPH_PURE("Math.YFloat2"), DISPLAY_NAME("NODE_MATH_Y_FLOAT2"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR2"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float YFloat2(Float2 value)
{
	return value[1];
}

FUNCTION(GRAPH_PURE("Math.MakeFloat3"), DISPLAY_NAME("NODE_MATH_MAKE_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_NAME("x", "PIN_X"),
	GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
inline Float3 MakeFloat3(float x, float y, float z)
{
	return { x, y, z };
}

FUNCTION(GRAPH_PURE("Math.AddFloat3"), DISPLAY_NAME("NODE_MATH_ADD_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float3 AddFloat3(Float3 a, Float3 b)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::AddFloat(a[i], b[i]);
	return a;
}

FUNCTION(GRAPH_PURE("Math.SubtractFloat3"), DISPLAY_NAME("NODE_MATH_SUBTRACT_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float3 SubtractFloat3(Float3 a, Float3 b)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::SubtractFloat(a[i], b[i]);
	return a;
}

// 성분별 곱(셰이더의 Float3 * Float3과 같다).
FUNCTION(GRAPH_PURE("Math.MultiplyFloat3"), DISPLAY_NAME("NODE_MATH_MULTIPLY_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float3 MultiplyFloat3(Float3 a, Float3 b)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::MultiplyFloat(a[i], b[i]);
	return a;
}

FUNCTION(GRAPH_PURE("Math.ScaleFloat3"), DISPLAY_NAME("NODE_MATH_SCALE_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_DEFAULT("scale", 1.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"), GRAPH_PIN_NAME("scale", "PIN_SCALE"))
inline Float3 ScaleFloat3(Float3 value, float scale)
{
	for (float& item : value) item = GraphMath::MultiplyFloat(item, scale);
	return value;
}

FUNCTION(GRAPH_PURE("Math.DotFloat3"), DISPLAY_NAME("NODE_MATH_DOT_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float DotFloat3(Float3 a, Float3 b)
{
	double result = 0.0;
	for (std::size_t i = 0; i < a.size(); ++i) result += static_cast<double>(a[i]) * b[i];
	return GraphMath::Checked(result);
}

FUNCTION(GRAPH_PURE("Math.LengthFloat3"), DISPLAY_NAME("NODE_MATH_LENGTH_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float LengthFloat3(Float3 value)
{
	return GraphMath::Checked(std::sqrt(LengthSquared(value)));
}

FUNCTION(GRAPH_PURE("Math.DistanceFloat3"), DISPLAY_NAME("NODE_MATH_DISTANCE_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float DistanceFloat3(Float3 a, Float3 b)
{
	double squared = 0.0;
	for (std::size_t i = 0; i < a.size(); ++i)
	{
		const double delta = static_cast<double>(a[i]) - b[i];
		squared += delta * delta;
	}
	return GraphMath::Checked(std::sqrt(squared));
}

FUNCTION(GRAPH_PURE("Math.NormalizeFloat3"), DISPLAY_NAME("NODE_MATH_NORMALIZE_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline Float3 NormalizeFloat3(Float3 value)
{
	return Normalize(value);
}

FUNCTION(GRAPH_PURE("Math.LerpFloat3"), DISPLAY_NAME("NODE_MATH_LERP_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_DEFAULT("t", 0.5f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"), GRAPH_PIN_NAME("t", "PIN_T"))
inline Float3 LerpFloat3(Float3 a, Float3 b, float t)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::LerpFloat(a[i], b[i], t);
	return a;
}

FUNCTION(GRAPH_PURE("Math.XFloat3"), DISPLAY_NAME("NODE_MATH_X_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float XFloat3(Float3 value)
{
	return value[0];
}

FUNCTION(GRAPH_PURE("Math.YFloat3"), DISPLAY_NAME("NODE_MATH_Y_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float YFloat3(Float3 value)
{
	return value[1];
}

FUNCTION(GRAPH_PURE("Math.ZFloat3"), DISPLAY_NAME("NODE_MATH_Z_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float ZFloat3(Float3 value)
{
	return value[2];
}

FUNCTION(GRAPH_PURE("Math.CrossFloat3"), DISPLAY_NAME("NODE_MATH_CROSS_FLOAT3"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR3"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float3 CrossFloat3(Float3 a, Float3 b)
{
	return {
		GraphMath::Checked(static_cast<double>(a[1]) * b[2] - static_cast<double>(a[2]) * b[1]),
		GraphMath::Checked(static_cast<double>(a[2]) * b[0] - static_cast<double>(a[0]) * b[2]),
		GraphMath::Checked(static_cast<double>(a[0]) * b[1] - static_cast<double>(a[1]) * b[0]) };
}

FUNCTION(GRAPH_PURE("Math.MakeFloat4"), DISPLAY_NAME("NODE_MATH_MAKE_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_DEFAULT("w", 0.0f),
	GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"), GRAPH_PIN_NAME("w", "PIN_W"))
inline Float4 MakeFloat4(float x, float y, float z, float w)
{
	return { x, y, z, w };
}

FUNCTION(GRAPH_PURE("Math.AddFloat4"), DISPLAY_NAME("NODE_MATH_ADD_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float4 AddFloat4(Float4 a, Float4 b)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::AddFloat(a[i], b[i]);
	return a;
}

FUNCTION(GRAPH_PURE("Math.SubtractFloat4"), DISPLAY_NAME("NODE_MATH_SUBTRACT_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float4 SubtractFloat4(Float4 a, Float4 b)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::SubtractFloat(a[i], b[i]);
	return a;
}

// 성분별 곱(셰이더의 Float4 * Float4과 같다).
FUNCTION(GRAPH_PURE("Math.MultiplyFloat4"), DISPLAY_NAME("NODE_MATH_MULTIPLY_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline Float4 MultiplyFloat4(Float4 a, Float4 b)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::MultiplyFloat(a[i], b[i]);
	return a;
}

FUNCTION(GRAPH_PURE("Math.ScaleFloat4"), DISPLAY_NAME("NODE_MATH_SCALE_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_DEFAULT("scale", 1.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"), GRAPH_PIN_NAME("scale", "PIN_SCALE"))
inline Float4 ScaleFloat4(Float4 value, float scale)
{
	for (float& item : value) item = GraphMath::MultiplyFloat(item, scale);
	return value;
}

FUNCTION(GRAPH_PURE("Math.DotFloat4"), DISPLAY_NAME("NODE_MATH_DOT_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float DotFloat4(Float4 a, Float4 b)
{
	double result = 0.0;
	for (std::size_t i = 0; i < a.size(); ++i) result += static_cast<double>(a[i]) * b[i];
	return GraphMath::Checked(result);
}

FUNCTION(GRAPH_PURE("Math.LengthFloat4"), DISPLAY_NAME("NODE_MATH_LENGTH_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float LengthFloat4(Float4 value)
{
	return GraphMath::Checked(std::sqrt(LengthSquared(value)));
}

FUNCTION(GRAPH_PURE("Math.DistanceFloat4"), DISPLAY_NAME("NODE_MATH_DISTANCE_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"))
inline float DistanceFloat4(Float4 a, Float4 b)
{
	double squared = 0.0;
	for (std::size_t i = 0; i < a.size(); ++i)
	{
		const double delta = static_cast<double>(a[i]) - b[i];
		squared += delta * delta;
	}
	return GraphMath::Checked(std::sqrt(squared));
}

FUNCTION(GRAPH_PURE("Math.NormalizeFloat4"), DISPLAY_NAME("NODE_MATH_NORMALIZE_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline Float4 NormalizeFloat4(Float4 value)
{
	return Normalize(value);
}

FUNCTION(GRAPH_PURE("Math.LerpFloat4"), DISPLAY_NAME("NODE_MATH_LERP_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_DEFAULT("t", 0.5f), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("b", "PIN_B"), GRAPH_PIN_NAME("t", "PIN_T"))
inline Float4 LerpFloat4(Float4 a, Float4 b, float t)
{
	for (std::size_t i = 0; i < a.size(); ++i) a[i] = GraphMath::LerpFloat(a[i], b[i], t);
	return a;
}

FUNCTION(GRAPH_PURE("Math.XFloat4"), DISPLAY_NAME("NODE_MATH_X_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float XFloat4(Float4 value)
{
	return value[0];
}

FUNCTION(GRAPH_PURE("Math.YFloat4"), DISPLAY_NAME("NODE_MATH_Y_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float YFloat4(Float4 value)
{
	return value[1];
}

FUNCTION(GRAPH_PURE("Math.ZFloat4"), DISPLAY_NAME("NODE_MATH_Z_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float ZFloat4(Float4 value)
{
	return value[2];
}

FUNCTION(GRAPH_PURE("Math.WFloat4"), DISPLAY_NAME("NODE_MATH_W_FLOAT4"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_VECTOR4"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float WFloat4(Float4 value)
{
	return value[3];
}

}

