#include "Graph.h"
#include "GraphValue.h"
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
	return { GraphData::CurrentVersion, m_Domain, m_NextNodeId, m_NextLinkId, m_Nodes, m_Links, m_Variables };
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

	Graph candidate(data.Domain);
	candidate.m_NextNodeId = data.NextNodeId;
	candidate.m_NextLinkId = data.NextLinkId;
	candidate.m_Nodes = data.Nodes;
	candidate.m_Links = data.Links;
	candidate.m_Variables = data.Variables;

	const auto diagnostics = [&] {
		if (candidate.m_Variables.empty()) return candidate.Validate(registry);
		auto documentRegistry = registry;
		candidate.RegisterVariableNodes(documentRegistry);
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

void Graph::RegisterVariableNodes(GraphRegistry& registry) const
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
}

GraphDiagnostic Graph::AddVariable(GraphRegistry& registry, GraphVariable variable)
{
	if (variable.Name.empty())
		return { EGraphError::InvalidDefinition, 0, {}, 0, "GRAPH_ERROR_VARIABLE_NAME_CANNOT_BE_EMPTY" };

	if (FindVariable(variable.Name))
		return { EGraphError::DuplicateType, 0, {}, 0, "GRAPH_ERROR_VARIABLE_WITH_THIS_NAME_ALREADY_EXISTS" };

	m_Variables.push_back(std::move(variable));
	RegisterVariableNodes(registry);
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
	RegisterVariableNodes(registry);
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
