#pragma once

#include "GraphTypes.h"
#include <string>
#include <vector>
#include <reflection/Annotations.h>

namespace Engine
{

	// 서브그래프 입력·출력 하나(G4c). 이름이 호출 노드의 핀 키이며, 기본값은 연결 없는 입력과 단독 미리보기에 쓴다.
	STRUCT()
	struct GraphSubgraphPin
	{
		PROPERTY()
		std::string Name;

		PROPERTY()
		EGraphPinType Type = EGraphPinType::Float;

		PROPERTY()
		GraphValue DefaultValue = 0.0f;
	};

	// 다른 셰이더 그래프 문서를 서브그래프로 쓰는 참조. 그래프에는 "Subgraph.Call.<Name>" 노드로 들어간다.
	// 입력·출력은 참조 문서 인터페이스의 사본이라 파일을 읽지 않고도 노드를 등록할 수 있다. 에디터가 열 때 다시 맞춘다.
	STRUCT()
	struct GraphSubgraphReference
	{
		PROPERTY()
		std::string Name;

		// 프로젝트 기준 경로 또는 가상 URI(머티리얼의 셰이더 그래프 경로와 같은 형식)
		PROPERTY()
		std::string Path;

		PROPERTY()
		std::vector<GraphSubgraphPin> Inputs;

		PROPERTY()
		std::vector<GraphSubgraphPin> Outputs;
	};

}
