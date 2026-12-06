#pragma once

#include "GraphTypes.h"
#include <string>
#include <vector>
#include <reflection/Annotations.h>

namespace Engine
{

	STRUCT()
	struct GraphCustomFunctionInput
	{
		PROPERTY()
		std::string Name;

		PROPERTY()
		EGraphPinType Type = EGraphPinType::Float;
	};

	// 셰이더 그래프 문서 안의 커스텀 HLSL 함수(G4). 그래프에는 "Custom.<Name>" 노드로, 생성 HLSL에는 GraphCustom_<Name> 함수로 들어간다.
	// 그래프 한 장 안의 탈출구다. 여러 그래프·프로젝트가 재사용할 노드는 ShaderNodeLibrary 등록을 쓴다.
	STRUCT()
	struct GraphCustomFunction
	{
		PROPERTY()
		std::string Name;

		// 입력 이름이 HLSL 매개변수 이름이자 노드 핀 키다.
		PROPERTY()
		std::vector<GraphCustomFunctionInput> Inputs;

		PROPERTY()
		EGraphPinType OutputType = EGraphPinType::Float4;

		// 함수 본문. 입력 이름을 그대로 쓰고 return으로 OutputType 값을 돌려준다.
		PROPERTY()
		std::string Code;
	};

}
