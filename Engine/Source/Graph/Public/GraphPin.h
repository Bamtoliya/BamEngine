#pragma once

#include "GraphTypes.h"
#include <reflection/Annotations.h>

namespace Engine
{

enum class EGraphPinAsset
{
	None, Audio, ParticleEffect, CompositeEffect, Prefab, Scene, Csv,
};

struct GraphPin
{
	std::string Key;
	EGraphPinDirection Direction = EGraphPinDirection::Input;
	EGraphPinType Type = EGraphPinType::Float;
	GraphValue DefaultValue;
	// Object pins require an exact reflected owner name; they accept links, never literal values.
	std::string ObjectType;
	std::string DisplayName;
	bool LiteralOnly = false;
	EGraphPinAsset Asset = EGraphPinAsset::None;
};

STRUCT()
struct GraphPinReference
{
	PROPERTY()
	GraphNodeId Node = 0;

	PROPERTY()
	std::string Pin;

	bool operator==(const GraphPinReference&) const = default;
};

}
