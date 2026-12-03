#pragma once

#include "GraphAnnotations.h"
#include "GraphMathLibrary.h"
#include "GraphVectorLibrary.h"
#include <cmath>

namespace Engine::GraphLogic
{

// These are ordinary functions. Reflection supplies their Logic node schemas.
FUNCTION(GRAPH_PURE("Math.AbsFloat"), DISPLAY_NAME("NODE_MATH_ABS_FLOAT"),
	CATEGORY("CATEGORY_MATH/CATEGORY_MATH_FLOAT"),
	GRAPH_PIN_DEFAULT("value", 0.0f), TOOLTIP("TOOLTIP_MATH_ABSOLUTE_VALUE"),
	GRAPH_PIN_NAME("value", "PIN_VALUE"))
inline float AbsFloat(float value)
{
	return std::abs(value);
}

FUNCTION(GRAPH_PURE("Logic.Xor"), DISPLAY_NAME("NODE_LOGIC_XOR"), CATEGORY("CATEGORY_LOGIC/CATEGORY_LOGIC_BOOL"),
	GRAPH_PIN_DEFAULT("a", false), GRAPH_PIN_DEFAULT("b", false), GRAPH_PIN_NAME("a", "PIN_A"),
	GRAPH_PIN_NAME("b", "PIN_B"))
inline bool Xor(bool a, bool b)
{
	return a != b;
}

}
