#pragma once

#include "GraphData.h"
#include "GraphLink.h"
#include "GraphRegistry.h"
#include "GraphVariable.h"
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>
#include <string>

namespace Engine
{
	// Owns document data. Node schemas belong to the registry supplied by the caller.
	class ENGINE_API Graph
	{
	public:
		explicit Graph(EGraphDomain domain = EGraphDomain::Logic) : m_Domain(domain) {}

		EGraphDomain GetDomain() const { return m_Domain; }
		std::span<const GraphNode> GetNodes() const { return m_Nodes; }
		std::span<const GraphLink> GetLinks() const { return m_Links; }
		std::span<const GraphVariable> GetVariables() const { return m_Variables; }
		std::uint64_t GetRevision() const { return m_Revision; }
		const GraphNode* FindNode(GraphNodeId id) const;
		const GraphVariable* FindVariable(const std::string& name) const;

		[[nodiscard]] GraphDiagnostic AddNode(const GraphRegistry& registry, const std::string& type);
		[[nodiscard]] GraphDiagnostic RemoveNode(GraphNodeId id);
		[[nodiscard]] GraphDiagnostic CanConnect(const GraphRegistry& registry, const GraphPinReference& from,
			const GraphPinReference& to) const;
		[[nodiscard]] GraphDiagnostic Connect(const GraphRegistry& registry, GraphPinReference from, GraphPinReference to);
		[[nodiscard]] GraphDiagnostic Disconnect(GraphLinkId id);
		[[nodiscard]] GraphDiagnostic SetInputValue(const GraphRegistry& registry, GraphPinReference input, GraphValue value);
		[[nodiscard]] GraphDiagnostic ResetInputValue(const GraphRegistry& registry, GraphPinReference input);
		// 에디터 캔버스 위치를 기록한다. 0.5px 이상 바뀔 때만 수정으로 센다.
		[[nodiscard]] GraphDiagnostic SetNodePosition(GraphNodeId id, float x, float y);
		// 노드 메모(주석 제목 등)를 기록한다. 실제로 바뀔 때만 수정으로 센다.
		[[nodiscard]] GraphDiagnostic SetNodeComment(GraphNodeId id, std::string comment);
		[[nodiscard]] std::vector<GraphDiagnostic> Validate(const GraphRegistry& registry) const;
		GraphData ExportData() const;
		[[nodiscard]] GraphDiagnostic ImportData(const GraphRegistry& registry, const GraphData& data);

		// ── 사용자 정의 변수 관리 및 노드 등록 ──
		[[nodiscard]] GraphDiagnostic AddVariable(GraphRegistry& registry, GraphVariable variable);
		[[nodiscard]] GraphDiagnostic RemoveVariable(GraphRegistry& registry, const std::string& name);
		// 변수 기본값을 바꾼다. 정적 변수는 이 값이 생성 셰이더에 상수로 들어간다(인스턴스 조합은 사본에 적용해 컴파일).
		[[nodiscard]] GraphDiagnostic SetVariableDefault(const std::string& name, GraphValue value);

		// ── 커스텀 HLSL 함수(셰이더 그래프 전용, G4) ──
		std::span<const GraphCustomFunction> GetCustomFunctions() const { return m_CustomFunctions; }
		const GraphCustomFunction* FindCustomFunction(const std::string& name) const;
		// 같은 이름이 있으면 바꾸고 없으면 추가한다. 핀이 바뀌어 맞지 않게 된 연결·입력값은 정리한다.
		[[nodiscard]] GraphDiagnostic SetCustomFunction(GraphRegistry& registry, GraphCustomFunction function);
		// 함수와 그 함수를 쓰는 노드(연결 포함)를 지운다. 레지스트리에 등록된 노드 정의는 남는다(GraphRegistry에 제거가 없음).
		[[nodiscard]] GraphDiagnostic RemoveCustomFunction(const std::string& name);
		static std::string CustomFunctionNodeType(const std::string& name) { return "Custom." + name; }

		// ── 서브그래프(셰이더 그래프 전용, G4c) ──
		// 이 문서를 서브그래프로 쓸 때의 입력·출력. 출력이 하나 이상이어야 다른 문서가 참조할 수 있다.
		std::span<const GraphSubgraphPin> GetSubgraphInputs() const { return m_SubgraphInputs; }
		std::span<const GraphSubgraphPin> GetSubgraphOutputs() const { return m_SubgraphOutputs; }
		// 입력·출력 목록을 바꾼다. 지운 입력의 입력 노드, 출력이 없어지면 출력 노드를 지우고 맞지 않게 된 연결·값을 정리한다.
		[[nodiscard]] GraphDiagnostic SetSubgraphInterface(GraphRegistry& registry, std::vector<GraphSubgraphPin> inputs,
			std::vector<GraphSubgraphPin> outputs);
		// 이 문서가 호출하는 서브그래프 참조. 같은 이름이 있으면 바꾸고(인터페이스 갱신) 없으면 추가한다.
		std::span<const GraphSubgraphReference> GetSubgraphs() const { return m_Subgraphs; }
		const GraphSubgraphReference* FindSubgraph(const std::string& name) const;
		[[nodiscard]] GraphDiagnostic SetSubgraphReference(GraphRegistry& registry, GraphSubgraphReference reference);
		// 참조와 그 호출 노드(연결 포함)를 지운다. 레지스트리에 등록된 노드 정의는 남는다.
		[[nodiscard]] GraphDiagnostic RemoveSubgraphReference(const std::string& name);
		// 에디터가 읽어 둔 참조 문서. 저장하지 않으며 그래프 사본은 같은 문서를 공유한다. 펼치기 전에 모든 호출의 문서가 있어야 한다.
		void SetResolvedSubgraph(const std::string& name, std::shared_ptr<const Graph> graph);
		const Graph* FindResolvedSubgraph(const std::string& name) const;
		bool HasSubgraphCalls() const;
		// 호출 노드를 서브그래프 노드(새 ID)로 펼친 그래프를 만든다. 입력·출력 경계는 리루트 노드다.
		// 읽지 않은 참조·순환 참조·인터페이스 불일치·변수가 있는 서브그래프·커스텀 함수 이름 충돌은 오류다.
		[[nodiscard]] GraphDiagnostic ExpandSubgraphs(Graph& out) const;
		static std::string SubgraphCallNodeType(const std::string& name) { return "Subgraph.Call." + name; }
		static std::string SubgraphInputNodeType(const std::string& name) { return "Subgraph.Input." + name; }
		static constexpr const char* SubgraphOutputNodeType = "Subgraph.Output";

		// 문서가 정의한 노드(변수 Get/Set, 커스텀 함수, 서브그래프 입력·출력·호출)를 레지스트리에 등록한다.
		void RegisterDocumentNodes(GraphRegistry& registry) const;
		struct ReconciliationReport
		{
			size_t RemovedLinks = 0;
			size_t RemovedValues = 0;
			size_t InjectedDefaults = 0;
		};
		ReconciliationReport Reconcile(const GraphRegistry& registry);

	private:
		GraphDiagnostic ResolvePin(const GraphRegistry& registry, const GraphPinReference& ref, const GraphPin*& pin) const;
		GraphDiagnostic CheckConnection(const GraphRegistry& registry, const GraphPinReference& from,
			const GraphPinReference& to, GraphLinkId ignoredLink = 0) const;
		bool HasDataPath(const GraphRegistry& registry, GraphNodeId from, GraphNodeId to) const;
		GraphDiagnostic ExpandSubgraphs(Graph& out, std::vector<std::string>& pathStack) const;
		GraphDiagnostic InlineSubgraph(GraphNodeId callId, const GraphSubgraphReference& reference, const Graph& inner);

		EGraphDomain m_Domain;
		GraphNodeId m_NextNodeId = 1;
		GraphLinkId m_NextLinkId = 1;
		std::uint64_t m_Revision = 0;
		std::vector<GraphNode> m_Nodes;
		std::vector<GraphLink> m_Links;
		std::vector<GraphVariable> m_Variables;
		std::vector<GraphCustomFunction> m_CustomFunctions;
		std::vector<GraphSubgraphPin> m_SubgraphInputs;
		std::vector<GraphSubgraphPin> m_SubgraphOutputs;
		std::vector<GraphSubgraphReference> m_Subgraphs;
		std::unordered_map<std::string, std::shared_ptr<const Graph>> m_ResolvedSubgraphs;
	};

}