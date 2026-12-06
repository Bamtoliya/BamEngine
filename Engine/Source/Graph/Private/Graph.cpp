#include "Graph.h"
#include "GraphValue.h"
#include <cctype>
#include <unordered_set>
#include <utility>

const GraphNode* Graph::FindNode(GraphNodeId id) const
{
	const auto found = std::find_if(m_Nodes.begin(), m_Nodes.end(), [&](const GraphNode& node) { return node.Id == id; });
	return found == m_Nodes.end() ? nullptr : &*found;
}

GraphDiagnostic Graph::AddNode(const GraphRegistry& registry, const std::string& type)
{
	const auto* definition = registry.Find(type);
	if (!definition)
		return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_UNKNOWN_NODE_TYPE_DETAIL: " + type };
	if (std::find(definition->Domains.begin(), definition->Domains.end(), m_Domain) == definition->Domains.end())
		return { EGraphError::UnsupportedDomain, 0, {}, 0, "GRAPH_ERROR_NODE_TYPE_DOES_NOT_SUPPORT_THIS_GRAPH_DOMAIN_DETAIL: " + type };
	if (m_NextNodeId == 0)
		return { EGraphError::IdExhausted, 0, {}, 0, "GRAPH_ERROR_NODE_ID_SPACE_IS_EXHAUSTED" };
	const auto id = m_NextNodeId;
	m_Nodes.push_back({ id, type, {} });
	++m_NextNodeId;
	++m_Revision;
	return { EGraphError::None, id, {}, 0, {} };
}

GraphDiagnostic Graph::RemoveNode(GraphNodeId id)
{
	if (!FindNode(id))
		return { EGraphError::NodeNotFound, id, {}, 0, "GRAPH_ERROR_NODE_DOES_NOT_EXIST" };
	std::erase_if(m_Links, [&](const GraphLink& link) { return link.From.Node == id || link.To.Node == id; });
	std::erase_if(m_Nodes, [&](const GraphNode& node) { return node.Id == id; });
	++m_Revision;
	return {};
}

GraphDiagnostic Graph::ResolvePin(const GraphRegistry& registry, const GraphPinReference& ref, const GraphPin*& pin) const
{
	pin = nullptr;
	const auto* node = FindNode(ref.Node);
	if (!node)
		return { EGraphError::NodeNotFound, ref.Node, ref.Pin, 0, "GRAPH_ERROR_NODE_DOES_NOT_EXIST" };
	const auto* definition = registry.Find(node->Type);
	if (!definition)
		return { EGraphError::InvalidDefinition, ref.Node, ref.Pin, 0,
			"GRAPH_ERROR_NODE_TYPE_IS_NOT_REGISTERED_DETAIL: " + node->Type };
	if (std::find(definition->Domains.begin(), definition->Domains.end(), m_Domain) == definition->Domains.end())
		return { EGraphError::UnsupportedDomain, ref.Node, ref.Pin, 0, "GRAPH_ERROR_NODE_TYPE_DOES_NOT_SUPPORT_THIS_GRAPH_DOMAIN" };
	pin = registry.FindPin(node->Type, ref.Pin);
	if (!pin)
		return { EGraphError::PinNotFound, ref.Node, ref.Pin, 0, "GRAPH_ERROR_PIN_KEY_DOES_NOT_EXIST_IN_THE_NODE_DEFINITION" };
	return {};
}

bool Graph::HasDataPath(const GraphRegistry& registry, GraphNodeId from, GraphNodeId to) const
{
	std::vector<GraphNodeId> pending{ from };
	std::unordered_set<GraphNodeId> visited;
	while (!pending.empty())
	{
		const auto current = pending.back();
		pending.pop_back();
		if (current == to) return true;
		if (!visited.insert(current).second) continue;
		for (const auto& link : m_Links)
		{
			if (link.From.Node != current) continue;
			const GraphPin* pin = nullptr;
			if (ResolvePin(registry, link.From, pin).Succeeded() && pin->Type != EGraphPinType::Execution)
				pending.push_back(link.To.Node);
		}
	}
	return false;
}

GraphDiagnostic Graph::CheckConnection(const GraphRegistry& registry, const GraphPinReference& from,
	const GraphPinReference& to, GraphLinkId ignoredLink) const
{
	const GraphPin* output = nullptr;
	const GraphPin* input = nullptr;
	auto result = ResolvePin(registry, from, output);
	if (!result.Succeeded()) return result;
	result = ResolvePin(registry, to, input);
	if (!result.Succeeded()) return result;
	if (output->Direction != EGraphPinDirection::Output)
		return { EGraphError::InvalidDirection, from.Node, from.Pin, 0, "GRAPH_ERROR_CONNECTION_MUST_START_AT_AN_OUTPUT_PIN" };
	if (input->Direction != EGraphPinDirection::Input)
		return { EGraphError::InvalidDirection, to.Node, to.Pin, 0, "GRAPH_ERROR_CONNECTION_MUST_END_AT_AN_INPUT_PIN" };
	if (input->LiteralOnly)
		return { EGraphError::InvalidDirection, to.Node, to.Pin, 0, "GRAPH_ERROR_THIS_INPUT_ACCEPTS_ONLY_A_LITERAL_VALUE" };
	if (output->Type != input->Type || output->ObjectType != input->ObjectType)
		return { EGraphError::TypeMismatch, to.Node, to.Pin, 0, "GRAPH_ERROR_PIN_TYPES_MUST_MATCH_EXACTLY_CONVERSIONS_ARE_EXPLICIT" };
	const bool execution = output->Type == EGraphPinType::Execution;
	for (const auto& link : m_Links)
	{
		if (link.Id == ignoredLink) continue;
		if (link.From == from && link.To == to)
			return { EGraphError::DuplicateLink, to.Node, to.Pin, link.Id, "GRAPH_ERROR_THESE_PINS_ARE_ALREADY_CONNECTED" };
		if (!execution && link.To == to)
			return { EGraphError::InputAlreadyConnected, to.Node, to.Pin, link.Id, "GRAPH_ERROR_DATA_INPUTS_ACCEPT_ONE_SOURCE" };
		if (execution && link.From == from)
			return { EGraphError::ExecutionOutputAlreadyConnected, from.Node, from.Pin, link.Id,
				"GRAPH_ERROR_EXECUTION_OUTPUTS_ACCEPT_ONE_DESTINATION_USE_SEPARATE_FLOW_OUTPUTS_FOR_BRANCHING" };
	}
	if (!execution && HasDataPath(registry, to.Node, from.Node))
		return { EGraphError::DataCycle, to.Node, to.Pin, 0, "GRAPH_ERROR_DATA_CONNECTIONS_MUST_BE_ACYCLIC" };
	return {};
}

GraphDiagnostic Graph::CanConnect(const GraphRegistry& registry, const GraphPinReference& from,
	const GraphPinReference& to) const
{
	return CheckConnection(registry, from, to);
}

GraphDiagnostic Graph::Connect(const GraphRegistry& registry, GraphPinReference from, GraphPinReference to)
{
	auto result = CheckConnection(registry, from, to);
	if (!result.Succeeded()) return result;
	if (m_NextLinkId == 0)
		return { EGraphError::IdExhausted, to.Node, to.Pin, 0, "GRAPH_ERROR_LINK_ID_SPACE_IS_EXHAUSTED" };
	const auto id = m_NextLinkId;
	m_Links.push_back({ id, std::move(from), std::move(to) });
	++m_NextLinkId;
	++m_Revision;
	return { EGraphError::None, 0, {}, id, {} };
}

GraphDiagnostic Graph::Disconnect(GraphLinkId id)
{
	const auto count = std::erase_if(m_Links, [&](const GraphLink& link) { return link.Id == id; });
	if (count == 0)
		return { EGraphError::LinkNotFound, 0, {}, id, "GRAPH_ERROR_LINK_DOES_NOT_EXIST" };
	++m_Revision;
	return {};
}

GraphDiagnostic Graph::SetInputValue(const GraphRegistry& registry, GraphPinReference input, GraphValue value)
{
	const GraphPin* pin = nullptr;
	auto result = ResolvePin(registry, input, pin);
	if (!result.Succeeded()) return result;
	if (pin->Direction != EGraphPinDirection::Input || pin->Type == EGraphPinType::Execution)
		return { EGraphError::InvalidDirection, input.Node, input.Pin, 0, "GRAPH_ERROR_ONLY_DATA_INPUTS_ACCEPT_DEFAULT_VALUES" };
	if (!GraphValueMatchesType(value, pin->Type) || !IsFiniteGraphValue(value))
		return { EGraphError::InvalidDefault, input.Node, input.Pin, 0, "GRAPH_ERROR_DEFAULT_VALUE_MUST_BE_FINITE_AND_EXACTLY_TYPED" };
	for (auto& node : m_Nodes)
	{
		if (node.Id != input.Node) continue;
		// 같은 값을 다시 쓰는 것은 수정이 아니다. (주석 크기 동기화 등 반복 쓰기에서 미저장 표시가 켜지지 않도록)
		const auto found = node.InputValues.find(input.Pin);
		if (found == node.InputValues.end() || found->second != value)
		{
			node.InputValues.insert_or_assign(input.Pin, std::move(value));
			++m_Revision;
		}
		break;
	}
	return {};
}

GraphDiagnostic Graph::ResetInputValue(const GraphRegistry& registry, GraphPinReference input)
{
	const GraphPin* pin = nullptr;
	auto result = ResolvePin(registry, input, pin);
	if (!result.Succeeded()) return result;
	if (pin->Direction != EGraphPinDirection::Input || pin->Type == EGraphPinType::Execution)
		return { EGraphError::InvalidDirection, input.Node, input.Pin, 0, "GRAPH_ERROR_ONLY_DATA_INPUTS_HAVE_DEFAULT_VALUES" };
	std::size_t erased = 0;
	for (auto& node : m_Nodes)
		if (node.Id == input.Node) erased += node.InputValues.erase(input.Pin);
	if (erased > 0) ++m_Revision;
	return {};
}

GraphDiagnostic Graph::SetNodePosition(GraphNodeId id, float x, float y)
{
	if (!std::isfinite(x) || !std::isfinite(y))
		return { EGraphError::InvalidDocument, id, {}, 0, "GRAPH_ERROR_NODE_POSITION_MUST_BE_FINITE" };
	for (auto& node : m_Nodes)
	{
		if (node.Id != id) continue;
		constexpr float tolerance = 0.5f;
		if (!node.HasPosition || std::abs(node.PositionX - x) >= tolerance || std::abs(node.PositionY - y) >= tolerance)
		{
			node.PositionX = x;
			node.PositionY = y;
			node.HasPosition = true;
			++m_Revision;
		}
		return {};
	}
	return { EGraphError::NodeNotFound, id, {}, 0, "GRAPH_ERROR_NODE_DOES_NOT_EXIST" };
}

GraphDiagnostic Graph::SetNodeComment(GraphNodeId id, std::string comment)
{
	for (auto& node : m_Nodes)
	{
		if (node.Id != id) continue;
		if (node.Comment != comment)
		{
			node.Comment = std::move(comment);
			++m_Revision;
		}
		return {};
	}
	return { EGraphError::NodeNotFound, id, {}, 0, "GRAPH_ERROR_NODE_DOES_NOT_EXIST" };
}

std::vector<GraphDiagnostic> Graph::Validate(const GraphRegistry& registry) const
{
	std::vector<GraphDiagnostic> errors;
	if (m_Domain != EGraphDomain::Logic && m_Domain != EGraphDomain::Shader)
		errors.push_back({ EGraphError::UnsupportedDomain, 0, {}, 0, "GRAPH_ERROR_INVALID_GRAPH_DOMAIN" });
	for (const auto& node : m_Nodes)
	{
		const auto* definition = registry.Find(node.Type);
		if (!definition)
		{
			errors.push_back({ EGraphError::InvalidDefinition, node.Id, {}, 0,
				"GRAPH_ERROR_UNREGISTERED_NODE_TYPE_DETAIL: " + node.Type });
			continue;
		}
		if (std::find(definition->Domains.begin(), definition->Domains.end(), m_Domain) == definition->Domains.end())
			errors.push_back({ EGraphError::UnsupportedDomain, node.Id, {}, 0, "GRAPH_ERROR_UNSUPPORTED_NODE_DOMAIN_DETAIL: " + node.Type });
		for (const auto& [key, value] : node.InputValues)
		{
			const auto* pin = registry.FindPin(node.Type, key);
			if (!pin || pin->Direction != EGraphPinDirection::Input ||
				!GraphValueMatchesType(value, pin->Type) || !IsFiniteGraphValue(value))
				errors.push_back({ EGraphError::InvalidDefault, node.Id, key, 0, "GRAPH_ERROR_INVALID_INPUT_OVERRIDE" });
		}
		for (const auto& pin : definition->Pins)
		{
			if (pin.Direction != EGraphPinDirection::Input || pin.Type == EGraphPinType::Execution || pin.Optional ||
				!std::holds_alternative<std::monostate>(pin.DefaultValue) || node.InputValues.contains(pin.Key)) continue;
			const GraphPinReference ref{ node.Id, pin.Key };
			if (std::none_of(m_Links.begin(), m_Links.end(), [&](const GraphLink& link) { return link.To == ref; }))
				errors.push_back({ EGraphError::MissingRequiredInput, node.Id, pin.Key, 0, "GRAPH_ERROR_DATA_INPUT_REQUIRES_A_LINK_OR_VALUE" });
		}
	}
	for (const auto& link : m_Links)
	{
		auto result = CheckConnection(registry, link.From, link.To, link.Id);
		if (!result.Succeeded())
		{
			result.Link = link.Id;
			errors.push_back(std::move(result));
		}
	}
	return errors;
}

GraphData Graph::ExportData() const
{
	return { GraphData::CurrentVersion, m_Domain, m_NextNodeId, m_NextLinkId, m_Nodes, m_Links, m_Variables, m_CustomFunctions,
		m_SubgraphInputs, m_SubgraphOutputs, m_Subgraphs };
}

namespace
{
	bool IsHlslIdentifier(const std::string& name)
	{
		if (name.empty() || name.size() > 64 || std::isdigit(static_cast<unsigned char>(name.front()))) return false;
		return name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == std::string::npos;
	}

	bool IsCustomFunctionType(EGraphPinType type)
	{
		return type == EGraphPinType::Bool || type == EGraphPinType::Int || type == EGraphPinType::Float ||
			type == EGraphPinType::Float2 || type == EGraphPinType::Float3 || type == EGraphPinType::Float4;
	}

	GraphValue ZeroValue(EGraphPinType type)
	{
		switch (type)
		{
		case EGraphPinType::Bool: return false;
		case EGraphPinType::Int: return std::int64_t{ 0 };
		case EGraphPinType::Float2: return std::array<float, 2>{};
		case EGraphPinType::Float3: return std::array<float, 3>{};
		case EGraphPinType::Float4: return std::array<float, 4>{};
		default: return 0.0f;
		}
	}

	// 본문이 생성 함수의 중괄호 밖으로 나가지 않는지만 본다. HLSL 문법 오류는 셰이더 컴파일 진단으로 드러난다.
	// shortcut: 주석·문자열 안의 중괄호도 센다, 오탐 사례가 나오면 주석을 건너뛰도록 바꾼다.
	bool HasBalancedBraces(const std::string& code)
	{
		int depth = 0;
		for (const char ch : code)
		{
			if (ch == '{') ++depth;
			else if (ch == '}' && --depth < 0) return false;
		}
		return depth == 0;
	}

	GraphDiagnostic ValidateCustomFunction(const GraphCustomFunction& function)
	{
		if (!IsHlslIdentifier(function.Name))
			return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_NAME_INVALID: " + function.Name };
		if (!IsCustomFunctionType(function.OutputType))
			return { EGraphError::InvalidDefinition, 0, "result", 0, "GRAPH_ERROR_CUSTOM_FUNCTION_TYPE_INVALID: " + function.Name };
		if (function.Inputs.size() > 16)
			return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_INPUT_INVALID: " + function.Name };
		std::unordered_set<std::string> names;
		for (const auto& input : function.Inputs)
		{
			// "result"는 출력 핀 키다. 같은 키의 입력이 있으면 핀 조회가 모호해진다.
			if (!IsHlslIdentifier(input.Name) || input.Name == "result" || !names.insert(input.Name).second)
				return { EGraphError::InvalidDefinition, 0, input.Name, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_INPUT_INVALID: " + function.Name };
			if (!IsCustomFunctionType(input.Type))
				return { EGraphError::InvalidDefinition, 0, input.Name, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_TYPE_INVALID: " + function.Name };
		}
		if (!HasBalancedBraces(function.Code))
			return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_CODE_INVALID: " + function.Name };
		return {};
	}
}

namespace
{
	// 서브그래프 입력·출력 이름은 호출 노드에서 핀 키를 함께 쓰므로 두 목록 전체에서 고유해야 한다.
	GraphDiagnostic ValidateSubgraphPins(const std::vector<GraphSubgraphPin>& inputs, const std::vector<GraphSubgraphPin>& outputs,
		const std::string& owner)
	{
		if (inputs.size() > 16 || outputs.size() > 16)
			return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_SUBGRAPH_PIN_INVALID: " + owner };
		std::unordered_set<std::string> names;
		for (const auto* pins : { &inputs, &outputs })
			for (const auto& pin : *pins)
				if (!IsHlslIdentifier(pin.Name) || !names.insert(pin.Name).second || !IsCustomFunctionType(pin.Type) ||
					!GraphValueMatchesType(pin.DefaultValue, pin.Type) || !IsFiniteGraphValue(pin.DefaultValue))
					return { EGraphError::InvalidDefinition, 0, pin.Name, 0, "GRAPH_ERROR_SUBGRAPH_PIN_INVALID: " + owner + "." + pin.Name };
		return {};
	}

	GraphDiagnostic ValidateSubgraphReference(const GraphSubgraphReference& reference)
	{
		if (!IsHlslIdentifier(reference.Name) || reference.Path.empty() || reference.Outputs.empty())
			return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_SUBGRAPH_REFERENCE_INVALID: " + reference.Name };
		return ValidateSubgraphPins(reference.Inputs, reference.Outputs, reference.Name);
	}

	// 펼칠 때 참조 사본과 실제 문서가 같은 핀(이름·타입)을 가졌는지 본다. 기본값은 호출 쪽 사본을 쓰므로 비교하지 않는다.
	bool SamePins(const std::vector<GraphSubgraphPin>& a, const std::vector<GraphSubgraphPin>& b)
	{
		return std::equal(a.begin(), a.end(), b.begin(), b.end(),
			[](const GraphSubgraphPin& x, const GraphSubgraphPin& y) { return x.Name == y.Name && x.Type == y.Type; });
	}

	bool SameCustomFunction(const GraphCustomFunction& a, const GraphCustomFunction& b)
	{
		return a.Name == b.Name && a.OutputType == b.OutputType && a.Code == b.Code &&
			std::equal(a.Inputs.begin(), a.Inputs.end(), b.Inputs.begin(), b.Inputs.end(),
				[](const auto& x, const auto& y) { return x.Name == y.Name && x.Type == y.Type; });
	}

	const char* PinTypeName(EGraphPinType type)
	{
		switch (type)
		{
		case EGraphPinType::Bool: return "Bool";
		case EGraphPinType::Int: return "Int";
		case EGraphPinType::Float2: return "Float2";
		case EGraphPinType::Float3: return "Float3";
		case EGraphPinType::Float4: return "Float4";
		default: return "Float";
		}
	}

	bool IsSubgraphInputType(const std::string& type) { return type.rfind("Subgraph.Input.", 0) == 0; }
}

GraphDiagnostic Graph::ImportData(const GraphRegistry& registry, const GraphData& data)
{
	if (data.Version != GraphData::CurrentVersion)
		return { EGraphError::UnsupportedVersion, 0, {}, 0, "GRAPH_ERROR_UNSUPPORTED_GRAPH_DATA_VERSION" };

	std::unordered_set<GraphNodeId> nodeIds;
	for (const auto& node : data.Nodes)
	{
		if (node.Id == 0)
			return { EGraphError::InvalidDocument, node.Id, {}, 0, "GRAPH_ERROR_NODE_ID_MUST_BE_NON_ZERO" };

		if (!nodeIds.insert(node.Id).second)
			return { EGraphError::DuplicateNodeId, node.Id, {}, 0, "GRAPH_ERROR_DUPLICATE_NODE_ID" };

		if (data.NextNodeId != 0 && node.Id >= data.NextNodeId)
			return { EGraphError::InvalidDocument, node.Id, {}, 0, "GRAPH_ERROR_NEXT_NODE_ID_MUST_EXCEED_EXISTING_NODE_IDS" };
	}

	std::unordered_set<GraphLinkId> linkIds;
	for (const auto& link : data.Links)
	{
		if (link.Id == 0)
			return { EGraphError::InvalidDocument, 0, {}, link.Id, "GRAPH_ERROR_LINK_ID_MUST_BE_NON_ZERO" };

		if (!linkIds.insert(link.Id).second)
			return { EGraphError::DuplicateLinkId, 0, {}, link.Id, "GRAPH_ERROR_DUPLICATE_LINK_ID" };

		if (data.NextLinkId != 0 && link.Id >= data.NextLinkId)
			return { EGraphError::InvalidDocument, 0, {}, link.Id, "GRAPH_ERROR_NEXT_LINK_ID_MUST_EXCEED_EXISTING_LINK_IDS" };
	}

	for (const auto& variable : data.Variables)
		if (variable.Static && (data.Domain != EGraphDomain::Shader || variable.Type != EGraphPinType::Bool ||
			!std::holds_alternative<bool>(variable.DefaultValue)))
			return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_STATIC_VARIABLE_INVALID: " + variable.Name };

	if (!data.CustomFunctions.empty() && data.Domain != EGraphDomain::Shader)
		return { EGraphError::UnsupportedDomain, 0, {}, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_SHADER_ONLY" };
	std::unordered_set<std::string> functionNames;
	for (const auto& function : data.CustomFunctions)
	{
		if (auto result = ValidateCustomFunction(function); !result.Succeeded()) return result;
		if (!functionNames.insert(function.Name).second)
			return { EGraphError::DuplicateType, 0, {}, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_NAME_INVALID: " + function.Name };
	}

	const bool hasSubgraphData = !data.SubgraphInputs.empty() || !data.SubgraphOutputs.empty() || !data.Subgraphs.empty();
	if (hasSubgraphData && data.Domain != EGraphDomain::Shader)
		return { EGraphError::UnsupportedDomain, 0, {}, 0, "GRAPH_ERROR_SUBGRAPH_SHADER_ONLY" };
	if (auto result = ValidateSubgraphPins(data.SubgraphInputs, data.SubgraphOutputs, "Subgraph"); !result.Succeeded()) return result;
	std::unordered_set<std::string> subgraphNames;
	for (const auto& reference : data.Subgraphs)
	{
		if (auto result = ValidateSubgraphReference(reference); !result.Succeeded()) return result;
		if (!subgraphNames.insert(reference.Name).second)
			return { EGraphError::DuplicateType, 0, {}, 0, "GRAPH_ERROR_SUBGRAPH_REFERENCE_INVALID: " + reference.Name };
	}

	Graph candidate(data.Domain);
	candidate.m_NextNodeId = data.NextNodeId;
	candidate.m_NextLinkId = data.NextLinkId;
	candidate.m_Nodes = data.Nodes;
	candidate.m_Links = data.Links;
	candidate.m_Variables = data.Variables;
	candidate.m_CustomFunctions = data.CustomFunctions;
	candidate.m_SubgraphInputs = data.SubgraphInputs;
	candidate.m_SubgraphOutputs = data.SubgraphOutputs;
	candidate.m_Subgraphs = data.Subgraphs;

	const auto diagnostics = [&] {
		if (candidate.m_Variables.empty() && candidate.m_CustomFunctions.empty() && !hasSubgraphData) return candidate.Validate(registry);
		auto documentRegistry = registry;
		candidate.RegisterDocumentNodes(documentRegistry);
		return candidate.Validate(documentRegistry);
	}();
	for (const auto& diagnostic : diagnostics)
	{
		if (diagnostic.Code != EGraphError::MissingRequiredInput)
			return diagnostic;
	}

	m_Nodes.swap(candidate.m_Nodes);
	m_Links.swap(candidate.m_Links);
	m_Variables.swap(candidate.m_Variables);
	m_CustomFunctions.swap(candidate.m_CustomFunctions);
	m_SubgraphInputs.swap(candidate.m_SubgraphInputs);
	m_SubgraphOutputs.swap(candidate.m_SubgraphOutputs);
	m_Subgraphs.swap(candidate.m_Subgraphs);
	m_ResolvedSubgraphs.clear(); // 새 문서의 참조는 에디터가 다시 읽는다
	m_Domain = candidate.m_Domain;
	m_NextNodeId = candidate.m_NextNodeId;
	m_NextLinkId = candidate.m_NextLinkId;
	++m_Revision;
	return {};
}

const GraphVariable* Graph::FindVariable(const std::string& name) const
{
	for (const auto& var : m_Variables)
	{
		if (var.Name == name) return &var;
	}
	return nullptr;
}

void Graph::RegisterDocumentNodes(GraphRegistry& registry) const
{
	for (const auto& var : m_Variables)
	{
		const std::string getName = "Variable.Get." + var.Name;
		const std::string setName = "Variable.Set." + var.Name;

		// 1. Get 노드: 순수 데이터 노드, 출력 핀 (출력 핀의 DefaultValue는 반드시 {})
		GraphNodeDefinition getDef;
		getDef.Type = getName;
		getDef.Domains = { m_Domain };
		getDef.DisplayName = "NODE_VARIABLE_GET: " + var.Name;
		getDef.Category = "CATEGORY_VARIABLES";
		getDef.Pins.push_back({ "value", EGraphPinDirection::Output, var.Type, {}, {}, "PIN_VALUE" });
		(void)registry.RegisterOrUpdate(std::move(getDef));

		// 2. Set 노드: Logic 도메인 전용 실행 노드 (Shader 도메인은 Execution 핀 불가)
		if (m_Domain == EGraphDomain::Logic)
		{
			GraphNodeDefinition setDef;
			setDef.Type = setName;
			setDef.Domains = { m_Domain };
			setDef.DisplayName = "NODE_VARIABLE_SET: " + var.Name;
			setDef.Category = "CATEGORY_VARIABLES";
			setDef.Pins.push_back({ "exec", EGraphPinDirection::Input, EGraphPinType::Execution, {}, {}, "PIN_EXEC" });
			setDef.Pins.push_back({ "value", EGraphPinDirection::Input, var.Type, var.DefaultValue, {}, "PIN_VALUE" });
			setDef.Pins.push_back({ "then", EGraphPinDirection::Output, EGraphPinType::Execution, {}, {}, "PIN_THEN" });
			setDef.Pins.push_back({ "outValue", EGraphPinDirection::Output, var.Type, {}, {}, "PIN_OUT_VALUE" });
			(void)registry.RegisterOrUpdate(std::move(setDef));
		}
	}

	for (const auto& function : m_CustomFunctions)
	{
		GraphNodeDefinition definition;
		definition.Type = CustomFunctionNodeType(function.Name);
		definition.Domains = { m_Domain };
		definition.DisplayName = "NODE_CUSTOM_FUNCTION: " + function.Name;
		definition.Category = "CATEGORY_CUSTOM_FUNCTIONS";
		// 미연결 입력은 노드에 적은 값(기본 0)을 쓴다. 핀 이름은 사용자가 정한 HLSL 이름 그대로 보인다.
		for (const auto& input : function.Inputs)
			definition.Pins.push_back({ input.Name, EGraphPinDirection::Input, input.Type, ZeroValue(input.Type) });
		definition.Pins.push_back({ "result", EGraphPinDirection::Output, function.OutputType, {}, {}, "PIN_RESULT" });
		(void)registry.RegisterOrUpdate(std::move(definition));
	}

	// 서브그래프(G4c). 레지스트리는 여러 문서가 함께 쓰므로 Subgraph.Input·Output 정의는 마지막에 등록한 문서의 것이 남는다.
	// 에디터는 참조 문서를 먼저 등록하고 편집 중인 문서를 마지막에 다시 등록한다.
	for (const auto& input : m_SubgraphInputs)
	{
		GraphNodeDefinition definition;
		definition.Type = SubgraphInputNodeType(input.Name);
		definition.Domains = { m_Domain };
		definition.DisplayName = "NODE_SUBGRAPH_INPUT: " + input.Name;
		definition.Category = "CATEGORY_SUBGRAPHS";
		definition.Pins.push_back({ "value", EGraphPinDirection::Output, input.Type, {}, {}, "PIN_VALUE" });
		(void)registry.RegisterOrUpdate(std::move(definition));
	}
	if (!m_SubgraphOutputs.empty())
	{
		GraphNodeDefinition definition;
		definition.Type = SubgraphOutputNodeType;
		definition.Domains = { m_Domain };
		definition.DisplayName = "NODE_SUBGRAPH_OUTPUT";
		definition.Category = "CATEGORY_SUBGRAPHS";
		for (const auto& output : m_SubgraphOutputs)
			definition.Pins.push_back({ output.Name, EGraphPinDirection::Input, output.Type, output.DefaultValue });
		(void)registry.RegisterOrUpdate(std::move(definition));
	}
	for (const auto& reference : m_Subgraphs)
	{
		GraphNodeDefinition definition;
		definition.Type = SubgraphCallNodeType(reference.Name);
		definition.Domains = { m_Domain };
		definition.DisplayName = "NODE_SUBGRAPH_CALL: " + reference.Name;
		definition.Category = "CATEGORY_SUBGRAPHS";
		for (const auto& input : reference.Inputs)
			definition.Pins.push_back({ input.Name, EGraphPinDirection::Input, input.Type, input.DefaultValue });
		for (const auto& output : reference.Outputs)
			definition.Pins.push_back({ output.Name, EGraphPinDirection::Output, output.Type });
		(void)registry.RegisterOrUpdate(std::move(definition));
	}
}

const GraphCustomFunction* Graph::FindCustomFunction(const std::string& name) const
{
	const auto found = std::find_if(m_CustomFunctions.begin(), m_CustomFunctions.end(),
		[&](const GraphCustomFunction& function) { return function.Name == name; });
	return found == m_CustomFunctions.end() ? nullptr : &*found;
}

GraphDiagnostic Graph::SetCustomFunction(GraphRegistry& registry, GraphCustomFunction function)
{
	if (m_Domain != EGraphDomain::Shader)
		return { EGraphError::UnsupportedDomain, 0, {}, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_SHADER_ONLY" };
	if (auto result = ValidateCustomFunction(function); !result.Succeeded()) return result;

	const auto found = std::find_if(m_CustomFunctions.begin(), m_CustomFunctions.end(),
		[&](const GraphCustomFunction& item) { return item.Name == function.Name; });
	if (found != m_CustomFunctions.end()) *found = std::move(function);
	else m_CustomFunctions.push_back(std::move(function));
	RegisterDocumentNodes(registry);
	// 지운 입력 핀의 값·연결과 타입이 바뀐 핀의 연결을 정리한다.
	(void)Reconcile(registry);
	++m_Revision;
	return {};
}

GraphDiagnostic Graph::RemoveCustomFunction(const std::string& name)
{
	if (!FindCustomFunction(name))
		return { EGraphError::NodeNotFound, 0, {}, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_NOT_FOUND: " + name };
	const auto type = CustomFunctionNodeType(name);
	std::unordered_set<GraphNodeId> removed;
	for (const auto& node : m_Nodes)
		if (node.Type == type) removed.insert(node.Id);
	std::erase_if(m_Links, [&](const GraphLink& link) { return removed.contains(link.From.Node) || removed.contains(link.To.Node); });
	std::erase_if(m_Nodes, [&](const GraphNode& node) { return removed.contains(node.Id); });
	std::erase_if(m_CustomFunctions, [&](const GraphCustomFunction& function) { return function.Name == name; });
	++m_Revision;
	return {};
}

GraphDiagnostic Graph::AddVariable(GraphRegistry& registry, GraphVariable variable)
{
	if (variable.Name.empty())
		return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_VARIABLE_NAME_CANNOT_BE_EMPTY" };

	if (FindVariable(variable.Name))
		return { EGraphError::DuplicateType, 0, {}, 0, "GRAPH_ERROR_VARIABLE_WITH_THIS_NAME_ALREADY_EXISTS" };

	if (variable.Static && (m_Domain != EGraphDomain::Shader || variable.Type != EGraphPinType::Bool ||
		!std::holds_alternative<bool>(variable.DefaultValue)))
		return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_STATIC_VARIABLE_INVALID: " + variable.Name };

	m_Variables.push_back(std::move(variable));
	RegisterDocumentNodes(registry);
	++m_Revision;
	return {};
}

GraphDiagnostic Graph::RemoveVariable(GraphRegistry& registry, const std::string& name)
{
	auto it = std::remove_if(m_Variables.begin(), m_Variables.end(),
		[&name](const GraphVariable& var) { return var.Name == name; });

	if (it == m_Variables.end())
		return { EGraphError::PinNotFound, 0, {}, 0, "GRAPH_ERROR_VARIABLE_NOT_FOUND" };

	m_Variables.erase(it, m_Variables.end());
	RegisterDocumentNodes(registry);
	++m_Revision;
	return {};
}

GraphDiagnostic Graph::SetVariableDefault(const std::string& name, GraphValue value)
{
	const auto it = std::find_if(m_Variables.begin(), m_Variables.end(), [&](const GraphVariable& var) { return var.Name == name; });
	if (it == m_Variables.end())
		return { EGraphError::PinNotFound, 0, {}, 0, "GRAPH_ERROR_VARIABLE_NOT_FOUND" };
	if (!GraphValueMatchesType(value, it->Type) || !IsFiniteGraphValue(value))
		return { EGraphError::InvalidDefault, 0, {}, 0, "GRAPH_ERROR_PIN_TYPES_MUST_MATCH_EXACTLY_CONVERSIONS_ARE_EXPLICIT" };
	if (it->DefaultValue == value) return {};
	it->DefaultValue = std::move(value);
	++m_Revision;
	return {};
}

Graph::ReconciliationReport Graph::Reconcile(const GraphRegistry& registry)
{
	ReconciliationReport report;
	// 1. 노드별 입력값(InputValues) 동기화
	for (auto& node : m_Nodes)
	{
		const auto* definition = registry.Find(node.Type);
		if (!definition) continue;
		// 스키마에서 삭제된 핀의 입력값 정리
		std::erase_if(node.InputValues, [&](const auto& pair)
			{
				const bool exists = std::any_of(definition->Pins.begin(), definition->Pins.end(),
					[&](const GraphPin& pin) { return pin.Key == pair.first && pin.Direction == EGraphPinDirection::Input; });
				if (!exists) { ++report.RemovedValues; return true; }
				return false;
			});
		// 새로 추가된 입력 핀 중 기본값이 있는 경우 주입
		for (const auto& pin : definition->Pins)
		{
			if (pin.Direction == EGraphPinDirection::Input && !std::holds_alternative<std::monostate>(pin.DefaultValue))
			{
				if (!node.InputValues.contains(pin.Key))
				{
					node.InputValues[pin.Key] = pin.DefaultValue;
					++report.InjectedDefaults;
				}
			}
		}
	}
	// 2. 유효하지 않게 된 링크(삭제된 핀 또는 타입 불일치) 안전하게 제거
	std::erase_if(m_Links, [&](const GraphLink& link)
		{
			const GraphPin* fromPin = nullptr;
			const GraphPin* toPin = nullptr;
			if (!ResolvePin(registry, link.From, fromPin).Succeeded() ||
				!ResolvePin(registry, link.To, toPin).Succeeded() ||
				fromPin->Type != toPin->Type)
			{
				++report.RemovedLinks;
				return true;
			}
			return false;
		});
	if (report.RemovedLinks + report.RemovedValues + report.InjectedDefaults > 0) ++m_Revision;
	return report;
}

const GraphSubgraphReference* Graph::FindSubgraph(const std::string& name) const
{
	const auto found = std::find_if(m_Subgraphs.begin(), m_Subgraphs.end(),
		[&](const GraphSubgraphReference& reference) { return reference.Name == name; });
	return found == m_Subgraphs.end() ? nullptr : &*found;
}

GraphDiagnostic Graph::SetSubgraphInterface(GraphRegistry& registry, std::vector<GraphSubgraphPin> inputs,
	std::vector<GraphSubgraphPin> outputs)
{
	if (m_Domain != EGraphDomain::Shader)
		return { EGraphError::UnsupportedDomain, 0, {}, 0, "GRAPH_ERROR_SUBGRAPH_SHADER_ONLY" };
	if (auto result = ValidateSubgraphPins(inputs, outputs, "Subgraph"); !result.Succeeded()) return result;

	std::unordered_set<GraphNodeId> removed;
	for (const auto& node : m_Nodes)
	{
		const bool staleInput = IsSubgraphInputType(node.Type) && std::none_of(inputs.begin(), inputs.end(),
			[&](const GraphSubgraphPin& pin) { return node.Type == SubgraphInputNodeType(pin.Name); });
		if (staleInput || (node.Type == SubgraphOutputNodeType && outputs.empty())) removed.insert(node.Id);
	}
	std::erase_if(m_Links, [&](const GraphLink& link) { return removed.contains(link.From.Node) || removed.contains(link.To.Node); });
	std::erase_if(m_Nodes, [&](const GraphNode& node) { return removed.contains(node.Id); });
	m_SubgraphInputs = std::move(inputs);
	m_SubgraphOutputs = std::move(outputs);
	RegisterDocumentNodes(registry);
	(void)Reconcile(registry);
	++m_Revision;
	return {};
}

GraphDiagnostic Graph::SetSubgraphReference(GraphRegistry& registry, GraphSubgraphReference reference)
{
	if (m_Domain != EGraphDomain::Shader)
		return { EGraphError::UnsupportedDomain, 0, {}, 0, "GRAPH_ERROR_SUBGRAPH_SHADER_ONLY" };
	if (auto result = ValidateSubgraphReference(reference); !result.Succeeded()) return result;

	const auto found = std::find_if(m_Subgraphs.begin(), m_Subgraphs.end(),
		[&](const GraphSubgraphReference& item) { return item.Name == reference.Name; });
	if (found != m_Subgraphs.end()) *found = std::move(reference);
	else m_Subgraphs.push_back(std::move(reference));
	RegisterDocumentNodes(registry);
	// 인터페이스에서 빠진 핀의 값·연결과 타입이 바뀐 핀의 연결을 정리한다.
	(void)Reconcile(registry);
	++m_Revision;
	return {};
}

GraphDiagnostic Graph::RemoveSubgraphReference(const std::string& name)
{
	if (!FindSubgraph(name))
		return { EGraphError::NodeNotFound, 0, {}, 0, "GRAPH_ERROR_SUBGRAPH_REFERENCE_INVALID: " + name };
	const auto type = SubgraphCallNodeType(name);
	std::unordered_set<GraphNodeId> removed;
	for (const auto& node : m_Nodes)
		if (node.Type == type) removed.insert(node.Id);
	std::erase_if(m_Links, [&](const GraphLink& link) { return removed.contains(link.From.Node) || removed.contains(link.To.Node); });
	std::erase_if(m_Nodes, [&](const GraphNode& node) { return removed.contains(node.Id); });
	std::erase_if(m_Subgraphs, [&](const GraphSubgraphReference& reference) { return reference.Name == name; });
	m_ResolvedSubgraphs.erase(name);
	++m_Revision;
	return {};
}

void Graph::SetResolvedSubgraph(const std::string& name, std::shared_ptr<const Graph> graph)
{
	m_ResolvedSubgraphs[name] = std::move(graph);
}

const Graph* Graph::FindResolvedSubgraph(const std::string& name) const
{
	const auto found = m_ResolvedSubgraphs.find(name);
	return found == m_ResolvedSubgraphs.end() ? nullptr : found->second.get();
}

bool Graph::HasSubgraphCalls() const
{
	return std::any_of(m_Nodes.begin(), m_Nodes.end(), [](const GraphNode& node) { return node.Type.rfind("Subgraph.Call.", 0) == 0; });
}

GraphDiagnostic Graph::ExpandSubgraphs(Graph& out) const
{
	std::vector<std::string> pathStack;
	return ExpandSubgraphs(out, pathStack);
}

GraphDiagnostic Graph::ExpandSubgraphs(Graph& out, std::vector<std::string>& pathStack) const
{
	Graph result = *this;
	for (const auto& call : m_Nodes)
	{
		if (call.Type.rfind("Subgraph.Call.", 0) != 0) continue;
		const auto name = call.Type.substr(14);
		const auto* reference = FindSubgraph(name);
		const auto* inner = FindResolvedSubgraph(name);
		if (!reference || !inner)
			return { EGraphError::UnsupportedCompilation, call.Id, {}, 0, "GRAPH_ERROR_SUBGRAPH_NOT_LOADED: " + name };
		// 경로가 다르게 적힌 같은 파일의 순환은 깊이 제한으로 끊는다.
		if (std::find(pathStack.begin(), pathStack.end(), reference->Path) != pathStack.end() || pathStack.size() >= 16)
			return { EGraphError::DataCycle, call.Id, {}, 0, "GRAPH_ERROR_SUBGRAPH_CYCLE: " + reference->Path };

		pathStack.push_back(reference->Path);
		Graph expanded(EGraphDomain::Shader);
		const auto nested = inner->ExpandSubgraphs(expanded, pathStack);
		pathStack.pop_back();
		if (!nested.Succeeded())
		{
			// 안쪽 문서의 노드 ID는 이 문서에서 뜻이 없으므로 이 문서의 호출 노드를 가리킨다.
			auto error = nested;
			error.Node = call.Id;
			error.Pin.clear();
			return error;
		}
		if (auto inlined = result.InlineSubgraph(call.Id, *reference, expanded); !inlined.Succeeded()) return inlined;
	}
	out = std::move(result);
	return {};
}

GraphDiagnostic Graph::InlineSubgraph(GraphNodeId callId, const GraphSubgraphReference& reference, const Graph& inner)
{
	const auto fail = [&](const char* key) { return GraphDiagnostic{ EGraphError::UnsupportedCompilation, callId, {}, 0, std::string(key) + ": " + reference.Name }; };
	// 매개변수는 호출하는 머티리얼의 상수 버퍼에 속하므로 서브그래프에는 두지 않고 입력으로 받는다.
	if (!inner.m_Variables.empty()) return fail("GRAPH_ERROR_SUBGRAPH_VARIABLES_UNSUPPORTED");
	if (!SamePins(inner.m_SubgraphInputs, reference.Inputs) || !SamePins(inner.m_SubgraphOutputs, reference.Outputs))
		return fail("GRAPH_ERROR_SUBGRAPH_INTERFACE_CHANGED");
	const auto outputNodes = std::count_if(inner.m_Nodes.begin(), inner.m_Nodes.end(),
		[](const GraphNode& node) { return node.Type == SubgraphOutputNodeType; });
	if (outputNodes > 1) return fail("GRAPH_ERROR_SUBGRAPH_SINGLE_OUTPUT");
	for (const auto& function : inner.m_CustomFunctions)
	{
		const auto* existing = FindCustomFunction(function.Name);
		if (!existing) m_CustomFunctions.push_back(function);
		else if (!SameCustomFunction(*existing, function)) return fail("GRAPH_ERROR_SUBGRAPH_CUSTOM_FUNCTION_CONFLICT");
	}

	const auto* callNode = FindNode(callId);
	if (!callNode) return fail("GRAPH_ERROR_SUBGRAPH_NOT_LOADED");
	const GraphNode call = *callNode; // 아래에서 m_Nodes에 추가하므로 복사해 둔다
	const GraphNode* innerOutput = nullptr;
	for (const auto& node : inner.m_Nodes)
		if (node.Type == SubgraphOutputNodeType) innerOutput = &node;

	// 경계 리루트: 입력은 호출 노드의 연결·값을, 출력은 서브그래프 출력 노드의 연결·값을 받는다.
	const auto addReroute = [&](const GraphSubgraphPin& pin, const GraphValue& value)
	{
		const auto id = m_NextNodeId++;
		m_Nodes.push_back({ id, std::string("Core.Reroute.") + PinTypeName(pin.Type), { { "In", value } } });
		return id;
	};
	std::unordered_map<std::string, GraphNodeId> inputReroutes;
	for (const auto& pin : reference.Inputs)
	{
		const auto value = call.InputValues.find(pin.Name);
		inputReroutes[pin.Name] = addReroute(pin, value != call.InputValues.end() ? value->second : pin.DefaultValue);
	}
	std::unordered_map<std::string, GraphNodeId> outputReroutes;
	for (const auto& pin : inner.m_SubgraphOutputs)
	{
		const GraphValue* stored = nullptr;
		if (innerOutput)
			if (const auto value = innerOutput->InputValues.find(pin.Name); value != innerOutput->InputValues.end()) stored = &value->second;
		outputReroutes[pin.Name] = addReroute(pin, stored ? *stored : pin.DefaultValue);
	}

	std::unordered_map<GraphNodeId, GraphNodeId> ids;
	for (const auto& node : inner.m_Nodes)
	{
		if (IsSubgraphInputType(node.Type) || node.Type == SubgraphOutputNodeType) continue;
		auto copy = node;
		copy.Id = m_NextNodeId++;
		ids[node.Id] = copy.Id;
		m_Nodes.push_back(std::move(copy));
	}

	for (const auto& link : inner.m_Links)
	{
		GraphPinReference from;
		const auto* source = inner.FindNode(link.From.Node);
		if (source && IsSubgraphInputType(source->Type))
		{
			const auto reroute = inputReroutes.find(source->Type.substr(15));
			if (reroute == inputReroutes.end()) return fail("GRAPH_ERROR_SUBGRAPH_INTERFACE_CHANGED");
			from = { reroute->second, "Out" };
		}
		else if (const auto id = ids.find(link.From.Node); id != ids.end()) from = { id->second, link.From.Pin };
		else return fail("GRAPH_ERROR_SUBGRAPH_INTERFACE_CHANGED");

		GraphPinReference to;
		const auto* target = inner.FindNode(link.To.Node);
		if (target && target->Type == SubgraphOutputNodeType)
		{
			const auto reroute = outputReroutes.find(link.To.Pin);
			if (reroute == outputReroutes.end()) return fail("GRAPH_ERROR_SUBGRAPH_INTERFACE_CHANGED");
			to = { reroute->second, "In" };
		}
		else if (const auto id = ids.find(link.To.Node); id != ids.end()) to = { id->second, link.To.Pin };
		else return fail("GRAPH_ERROR_SUBGRAPH_INTERFACE_CHANGED");
		m_Links.push_back({ m_NextLinkId++, from, to });
	}

	// 호출 노드에 붙은 연결을 경계 리루트로 옮기고 호출 노드를 지운다.
	for (auto& link : m_Links)
	{
		if (link.To.Node == callId)
		{
			const auto reroute = inputReroutes.find(link.To.Pin);
			if (reroute == inputReroutes.end()) return fail("GRAPH_ERROR_SUBGRAPH_INTERFACE_CHANGED");
			link.To = { reroute->second, "In" };
		}
		if (link.From.Node == callId)
		{
			const auto reroute = outputReroutes.find(link.From.Pin);
			if (reroute == outputReroutes.end()) return fail("GRAPH_ERROR_SUBGRAPH_INTERFACE_CHANGED");
			link.From = { reroute->second, "Out" };
		}
	}
	std::erase_if(m_Nodes, [&](const GraphNode& node) { return node.Id == callId; });
	++m_Revision;
	return {};
}
