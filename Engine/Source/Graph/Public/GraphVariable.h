#pragma once

#include "GraphTypes.h"
#include <string>
#include <reflection/Annotations.h>

namespace Engine
{

	STRUCT()
	struct GraphVariable
	{
		REFLECT_BODY()

		PROPERTY()
		std::string Name;

		PROPERTY()
		EGraphPinType Type = EGraphPinType::Float;

		PROPERTY()
		GraphValue DefaultValue = 0.0f;

		// 셰이더 그래프 Bool 전용(G4b 정적 스위치). 머티리얼 상수 버퍼 대신 컴파일 시 상수로 들어가며 StaticSwitch 조건에 쓴다.
		PROPERTY(ALLOW_MISSING)
		bool Static = false;
	};

}