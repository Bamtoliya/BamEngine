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
	// 기본값 없는 입력이라도 연결하지 않아도 된다(연결이 없으면 노드가 기본 동작을 한다. 예: TextureSample.sampler).
	bool Optional = false;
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
