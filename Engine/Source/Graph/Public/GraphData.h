#pragma once

#include "GraphNode.h"
#include "GraphLink.h"
#include "GraphVariable.h"
#include "GraphCustomFunction.h"
#include "GraphSubgraph.h"
#include <reflection/Annotations.h>
#include <vector>

namespace Engine
{

	STRUCT()
	struct GraphData
	{
		static constexpr std::uint32_t CurrentVersion = 1;

		PROPERTY()
		std::uint32_t Version = CurrentVersion;

		PROPERTY()
		EGraphDomain Domain = EGraphDomain::Logic;

		PROPERTY()
		GraphNodeId NextNodeId = 1;

		PROPERTY()
		GraphLinkId NextLinkId = 1;

		PROPERTY()
		std::vector<GraphNode> Nodes;

		PROPERTY()
		std::vector<GraphLink> Links;

		PROPERTY(ALLOW_MISSING)
		std::vector<GraphVariable> Variables;

		// 셰이더 그래프 전용. 필드가 없는 예전 파일은 빈 목록이다.
		PROPERTY(ALLOW_MISSING)
		std::vector<GraphCustomFunction> CustomFunctions;

		// 셰이더 그래프 전용(G4c). 이 문서를 서브그래프로 쓸 때의 입력·출력과, 이 문서가 호출하는 서브그래프 참조.
		PROPERTY(ALLOW_MISSING)
		std::vector<GraphSubgraphPin> SubgraphInputs;

		PROPERTY(ALLOW_MISSING)
		std::vector<GraphSubgraphPin> SubgraphOutputs;

		PROPERTY(ALLOW_MISSING)
		std::vector<GraphSubgraphReference> Subgraphs;
	};

}