#include "GraphExecutor.h"

namespace
{
	bool IsGameplayEventEntry(const std::string& type)
	{
		return type == "Event.OnActionPressed" || type == "Event.OnActionReleased" || type == "Event.OnActionTimelineEvent" ||
			type == "Event.OnActionTimelineEnded" || type == "Event.OnCustomEvent";
	}

	bool SupportsBuiltin(const std::string& type)
	{
		if (IsGameplayEventEntry(type)) return true;
		if (type.rfind("Variable.Get.", 0) == 0 || type.rfind("Variable.Set.", 0) == 0) return true;
		if (type.rfind("Core.Reroute", 0) == 0) return true;
		if (type == "Core.Comment") return true;

		const char* types[]{ "Core.Bool", "Core.Int", "Core.Float", "Core.Float2", "Core.Float3", "Core.Float4",
			"Math.AddFloat", "Math.MultiplyFloat", "Math.GreaterFloat", "Math.LessFloat", "Logic.And", "Logic.Or",
			"Logic.Not", "Logic.SelectFloat", "Math.BreakFloat3", "Math.BreakFloat4",
			"Event.Start", "Event.Update", "Event.OnTriggerEnter", "Event.OnTriggerStay", "Event.OnTriggerExit",
			"Flow.Branch", "Flow.Sequence", "Flow.ForLoop", "Flow.WhileLoop", "Flow.DoOnce", "Flow.Gate", "Flow.FlipFlop",
			"Logic.FloatResult", "Logic.BoolResult", "Logic.IntResult", "Logic.Float2Result", "Logic.Float3Result", "Logic.Float4Result" };
		return std::find(std::begin(types), std::end(types), type) != std::end(types);
	}
}

void GraphExecutor::Clear()
{
	m_Variables.clear();
	m_Pending.clear();
	m_Active.clear();
	m_Evaluating.clear();
	m_Outputs.clear();
	m_NodeStates.clear();
	m_Functions.clear();
	m_Properties.clear();
	m_Trace.clear();
	m_Graph = Graph{};
	m_Registry = GraphRegistry{};
	m_Result = {};
	m_Diagnostic = {};
	m_State = EGraphExecutionState::Idle;
	m_Budget = 0;
	m_Sequence = 0;
	m_Loaded = false;
	m_Started = false;
}

GraphDiagnostic GraphExecutor::Load(const Graph& graph, const GraphRegistry& registry,
	const reflection::Registry* sourceRegistry)
{
	Clear();
	if (graph.GetDomain() != EGraphDomain::Logic)
		return Fail(0, {}, "GRAPH_ERROR_ONLY_LOGIC_GRAPHS_CAN_EXECUTE_ON_THIS_INTERPRETER", EGraphError::UnsupportedExecution);
	const auto errors = graph.Validate(registry);
	if (!errors.empty())
	{
		const auto& error = errors.front();
		return Fail(error.Node, error.Pin, error.Message, error.Code);
	}
	m_Graph = graph;
	m_Registry = registry;
	for (const auto& var : graph.GetVariables())
	{
		m_Variables[var.Name] = var.DefaultValue;
	}
	for (const auto& node : graph.GetNodes())
	{
		const auto& definition = *registry.Find(node.Type);
		const auto& source = definition.Reflection;
		if (source.Kind == EGraphReflectionKind::None)
		{
			if (!SupportsBuiltin(node.Type))
				return Fail(node.Id, {}, "GRAPH_ERROR_NO_EXECUTION_BINDING_FOR_NODE_TYPE_DETAIL: " + node.Type,
					EGraphError::UnsupportedExecution);
			continue;
		}
		if (!sourceRegistry)
			return Fail(node.Id, {}, "GRAPH_ERROR_THE_REFLECTED_EXECUTION_SOURCE_IS_UNAVAILABLE", EGraphError::UnsupportedExecution);
		if (source.Kind == EGraphReflectionKind::ObjectGet)
		{
			if (source.Owner.empty() || !sourceRegistry->FindType(source.Owner) ||
				node.Type != "Object.Get." + source.Owner)
				return Fail(node.Id, {}, "GRAPH_ERROR_THE_REFLECTED_EXECUTION_SOURCE_IS_UNAVAILABLE",
					EGraphError::UnsupportedExecution);
			continue;
		}
		if (source.Kind == EGraphReflectionKind::PropertyGet || source.Kind == EGraphReflectionKind::PropertySet)
		{
			const bool isSet = source.Kind == EGraphReflectionKind::PropertySet;
			const auto* owner = sourceRegistry->FindType(source.Owner);
			const auto* property = owner ? owner->FindProperty(source.Member) : nullptr;
			const auto* idValue = property ? property->Metadata.Find("Graph.Id") : nullptr;
			const auto* id = idValue ? std::get_if<std::string>(idValue) : nullptr;
			const auto* rwValue = property ? property->Metadata.Find("Graph.ReadWrite") : nullptr;
			const auto* readWrite = rwValue ? std::get_if<bool>(rwValue) : nullptr;
			const bool validPolicy = !isSet || (property->CanWrite() && readWrite && *readWrite);
			if (!owner || !property || !property->CanRead() || !id ||
				node.Type != (isSet ? (*id + ".Set") : (*id + ".Get")) || !validPolicy)
				return Fail(node.Id, {}, "GRAPH_ERROR_NO_MATCHING_REFLECTED_PROPERTY_BINDING",
					EGraphError::UnsupportedExecution);
			m_Properties.emplace(node.Type, BoundProperty{ *property, owner->GetCppType(), isSet });
			continue;
		}
		if (source.Kind != EGraphReflectionKind::Function)
			return Fail(node.Id, {}, "GRAPH_ERROR_THE_REFLECTED_EXECUTION_SOURCE_IS_UNAVAILABLE", EGraphError::UnsupportedExecution);
		const reflection::TypeInfo* owner = source.Owner.empty() ? nullptr : sourceRegistry->FindType(source.Owner);
		const reflection::FunctionInfo* function = source.Owner.empty()
			? sourceRegistry->FindFreeFunction(source.Member, source.Signature)
			: (owner ? owner->FindFunction(source.Member, source.Signature) : nullptr);
		const auto* idValue = function ? function->Metadata.Find("Graph.Id") : nullptr;
		const auto* id = idValue ? std::get_if<std::string>(idValue) : nullptr;
		const bool isInstanceMember = function && !source.Owner.empty() && !function->IsStaticMember;
		if (!function || !id || *id != node.Type)
			return Fail(node.Id, {}, "GRAPH_ERROR_NO_MATCHING_DYNAMIC_FUNCTION_BINDING", EGraphError::UnsupportedExecution);
		if (isInstanceMember)
		{
			if (!owner || !function->CanInvokeDynamic())
				return Fail(node.Id, {}, "GRAPH_ERROR_NO_MATCHING_DYNAMIC_FUNCTION_BINDING", EGraphError::UnsupportedExecution);
			m_Functions.emplace(node.Type, BoundFunction{ *function, owner->GetCppType(), true });
		}
		else
		{
			if (!function->CanInvokeDynamicWithoutObject())
				return Fail(node.Id, {}, "GRAPH_ERROR_NO_MATCHING_DYNAMIC_FREE_STATIC_FUNCTION_BINDING",
					EGraphError::UnsupportedExecution);
			m_Functions.emplace(node.Type, BoundFunction{ *function, std::type_index(typeid(void)), false });
		}
	}
	m_Loaded = true;
	return {};
}

GraphDiagnostic GraphExecutor::Begin(GraphNodeId entry, float delta, std::size_t budget)
{
	if (!m_Loaded || m_State == EGraphExecutionState::Running || m_State == EGraphExecutionState::Paused)
		return { EGraphError::InvalidExecutionState, entry, {}, 0,
			"GRAPH_ERROR_LOAD_A_GRAPH_AND_FINISH_OR_STOP_THE_CURRENT_EVENT_FIRST" };
	const auto* node = m_Graph.FindNode(entry);
	if (!node || (node->Type != "Event.Start" && node->Type != "Event.Update" && !IsGameplayEventEntry(node->Type)))
	{
		return { EGraphError::InvalidExecutionState, entry, {}, 0, "GRAPH_ERROR_SELECT_A_SUPPORTED_EVENT_ENTRY" };
	}
	if (node->Type == "Event.Start" && m_Started)
		return { EGraphError::InvalidExecutionState, entry, {}, 0, "GRAPH_ERROR_START_ALREADY_RAN_IN_THIS_INSTANCE_RELOAD_TO_RESTART" };
	if (!std::isfinite(delta) || delta < 0.0f || budget == 0)
		return { EGraphError::InvalidExecutionState, entry, {}, 0, "GRAPH_ERROR_DELTA_MUST_BE_FINITE_NON_NEGATIVE_AND_BUDGET_POSITIVE" };
	m_Pending.clear();
	m_Active.clear();
	m_Evaluating.clear();
	m_Outputs.clear();
	m_Result = {};
	m_Diagnostic = {};
	m_Budget = budget;
	m_State = EGraphExecutionState::Paused;
	if (node->Type == "Event.Start") m_Started = true;
	else if (node->Type == "Event.Update")
		Store(entry, "delta", delta);
	m_Pending.push_back({ TaskKind::Enter, entry });
	return {};
}

GraphDiagnostic GraphExecutor::BeginTrigger(GraphNodeId entry, int64_t otherEntity, std::size_t budget)
{
	if (!m_Loaded || m_State == EGraphExecutionState::Running || m_State == EGraphExecutionState::Paused)
		return { EGraphError::InvalidExecutionState, entry, {}, 0, "GRAPH_ERROR_LOAD_A_GRAPH_AND_FINISH_OR_STOP_CURRENT_EXECUTION_FIRST" };

	const auto* node = m_Graph.FindNode(entry);
	if (!node || (node->Type != "Event.OnTriggerEnter" && node->Type != "Event.OnTriggerStay" && node->Type != "Event.OnTriggerExit"))
		return { EGraphError::InvalidExecutionState, entry, {}, 0, "GRAPH_ERROR_SELECT_A_VALID_TRIGGER_EVENT_ENTRY" };

	m_Pending.clear();
	m_Active.clear();
	m_Evaluating.clear();
	m_Outputs.clear();
	m_Result = {};

	m_Budget = budget;
	m_State = EGraphExecutionState::Paused;

	Store(entry, "other", otherEntity);
	m_Pending.push_back({ TaskKind::Enter, entry });
	return {};
}

GraphDiagnostic GraphExecutor::BeginTimelineEnded(GraphNodeId entry, int64_t reason, std::size_t budget)
{
	const auto* node = m_Graph.FindNode(entry);
	if (!node || node->Type != "Event.OnActionTimelineEnded")
		return { EGraphError::InvalidExecutionState, entry, {}, 0, "GRAPH_ERROR_SELECT_A_VALID_TIMELINE_END_EVENT_ENTRY" };
	if (const auto diagnostic = Begin(entry, 0.0f, budget); !diagnostic.Succeeded()) return diagnostic;
	Store(entry, "reason", reason);
	Store(entry, "completed", reason == 0);
	return {};
}

void GraphExecutor::Resume()
{
	if (m_State == EGraphExecutionState::Paused) m_State = EGraphExecutionState::Running;
}

void GraphExecutor::Pause()
{
	if (m_State == EGraphExecutionState::Running) m_State = EGraphExecutionState::Paused;
}

void GraphExecutor::Stop()
{
	m_Pending.clear();
	m_Active.clear();
	m_Evaluating.clear();
	if (m_Loaded) m_State = EGraphExecutionState::Stopped;
}

GraphDiagnostic GraphExecutor::Fail(GraphNodeId node, std::string pin, std::string message, EGraphError code)
{
	m_Diagnostic = { code, node, pin, 0, message };
	m_State = EGraphExecutionState::Failed;
	Trace(EGraphTraceKind::Error, node, std::move(pin), 0, {}, std::move(message));
	m_Pending.clear();
	m_Active.clear();
	return m_Diagnostic;
}

bool GraphExecutor::Consume(GraphNodeId node)
{
	if (m_Budget > 0) { --m_Budget; return true; }
	Fail(node, {}, "GRAPH_ERROR_EXECUTION_BUDGET_EXHAUSTED", EGraphError::ExecutionLimit);
	return false;
}

void GraphExecutor::Trace(EGraphTraceKind kind, GraphNodeId node, std::string pin, GraphLinkId link,
	GraphValue value, std::string message)
{
	constexpr std::size_t capacity = 2048;
	if (m_Trace.size() == capacity) m_Trace.pop_front();
	m_Trace.push_back({ ++m_Sequence, kind, node, std::move(pin), link, std::move(value), std::move(message) });
}

void GraphExecutor::PushOutput(GraphNodeId node, const std::string& pin)
{
	for (const auto& link : m_Graph.GetLinks())
		if (link.From == GraphPinReference{ node, pin })
		{
			m_Pending.push_back({ TaskKind::Enter, link.To.Node, link.To.Pin, link.Id });
			return;
		}
}

void GraphExecutor::Step()
{
	if (m_State != EGraphExecutionState::Paused && m_State != EGraphExecutionState::Running) return;
	if (m_Pending.empty()) { m_State = EGraphExecutionState::Completed; return; }
	const auto task = m_Pending.back();
	m_Pending.pop_back();
	if (!Consume(task.Node)) return;
	try { Execute(task); }
	catch (const std::exception& error)
	{
		if (m_State != EGraphExecutionState::Failed) Fail(task.Node, task.Pin, error.what());
	}
	catch (...)
	{
		if (m_State != EGraphExecutionState::Failed) Fail(task.Node, task.Pin, "GRAPH_ERROR_UNKNOWN_EXECUTION_ERROR");
	}
	if (m_State != EGraphExecutionState::Failed && m_Pending.empty()) m_State = EGraphExecutionState::Completed;
}

void GraphExecutor::Tick(std::size_t maxTasks)
{
	for (std::size_t i = 0; i < maxTasks && m_State == EGraphExecutionState::Running; ++i) Step();
}

void GraphExecutor::Execute(const Task& task)
{
	const auto* node = m_Graph.FindNode(task.Node);
	if (!node) throw std::runtime_error("GRAPH_ERROR_EXECUTION_NODE_IS_MISSING");
	const auto id = node->Id;
	const auto& type = node->Type;

	if (task.Kind == TaskKind::Enter && m_NodeStepCallback)
	{
		m_NodeStepCallback(id);
	}

	if (task.Kind == TaskKind::Leave)
	{
		m_Active.erase(id);
		Trace(EGraphTraceKind::Leave, id);
		return;
	}
	if (task.Kind == TaskKind::ForNext)
	{
		m_Outputs[id].erase("index");
		if (task.Index >= task.Last) { PushOutput(id, "completed"); return; }
		Store(id, "index", task.Index);
		Trace(EGraphTraceKind::Iteration, id, "index", 0, task.Index);
		m_Pending.push_back({ TaskKind::ForNext, id, {}, 0, task.Index + 1, task.Last });
		PushOutput(id, "body");
		return;
	}
	if (task.Kind == TaskKind::WhileNext)
	{
		const bool condition = std::get<bool>(ReadInput(id, "condition"));
		Trace(EGraphTraceKind::Iteration, id, "condition", 0, condition);
		if (!condition) PushOutput(id, "completed");
		else { m_Pending.push_back(task); PushOutput(id, "body"); }
		return;
	}
	if (task.Link) Trace(EGraphTraceKind::Link, id, task.Pin, task.Link);
	Trace(EGraphTraceKind::Enter, id, task.Pin);
	if (!m_Active.insert(id).second) throw std::runtime_error("GRAPH_ERROR_RE_ENTRY_INTO_AN_ACTIVE_NODE_IS_NOT_SUPPORTED");
	m_Pending.push_back({ TaskKind::Leave, id });
	if (type.rfind("Core.Reroute", 0) == 0) PushOutput(id, "Out");
	else if (type == "Event.Start" || type == "Event.Update" || IsGameplayEventEntry(type) ||
		type == "Event.OnTriggerEnter" || type == "Event.OnTriggerStay" || type == "Event.OnTriggerExit")
	{
		PushOutput(id, "exec");
	}
	else if (type == "Flow.Branch") PushOutput(id, std::get<bool>(ReadInput(id, "condition")) ? "true" : "false");
	else if (type == "Flow.Sequence") { PushOutput(id, "then1"); PushOutput(id, "then0"); }
	else if (type == "Flow.ForLoop")
	{
		const auto first = std::get<std::int64_t>(ReadInput(id, "first"));
		const auto last = std::get<std::int64_t>(ReadInput(id, "last"));
		m_Pending.push_back({ TaskKind::ForNext, id, {}, 0, first, last });
	}
	else if (type == "Flow.WhileLoop") m_Pending.push_back({ TaskKind::WhileNext, id });
	else if (type == "Flow.DoOnce")
	{
		auto& state = m_NodeStates[id];
		if (!state.Initialized)
		{
			state.Open = !std::get<bool>(ReadInput(id, "startClosed"));
			state.Initialized = true;
		}
		if (task.Pin == "reset") state.Open = true;
		else if (state.Open) { state.Open = false; PushOutput(id, "then"); }
	}
	else if (type == "Flow.Gate")
	{
		auto& state = m_NodeStates[id];
		if (!state.Initialized)
		{
			state.Open = std::get<bool>(ReadInput(id, "startOpen"));
			state.Initialized = true;
		}
		if (task.Pin == "open") state.Open = true;
		else if (task.Pin == "close") state.Open = false;
		else if (task.Pin == "toggle") state.Open = !state.Open;
		else if (task.Pin == "enter" && state.Open) PushOutput(id, "exit");
	}
	else if (type == "Flow.FlipFlop")
	{
		auto& state = m_NodeStates[id];
		if (task.Pin == "reset") { state.NextA = true; Store(id, "isA", false); }
		else
		{
			Store(id, "isA", state.NextA);
			PushOutput(id, state.NextA ? "a" : "b");
			state.NextA = !state.NextA;
		}
	}
	else if (type == "Logic.FloatResult" || type == "Logic.BoolResult" || type == "Logic.IntResult" ||
		type == "Logic.Float2Result" || type == "Logic.Float3Result" || type == "Logic.Float4Result")
		m_Result = Store(id, "value", ReadInput(id, "value"));
	else if (type.rfind("Variable.Set.", 0) == 0)
	{
		const std::string varName = type.substr(13);
		const auto value = ReadInput(id, "value");
		m_Variables[varName] = value;
		Store(id, "outValue", value);
		Trace(EGraphTraceKind::Value, id, "value", 0, value, "Set " + varName);
		PushOutput(id, "then");
	}
	else if (m_Functions.contains(type) && m_Registry.FindPin(type, "exec") &&
		m_Registry.FindPin(type, "exec")->Type == EGraphPinType::Execution)
	{
		auto value = Invoke(id);
		if (m_Registry.FindPin(type, "result")) Store(id, "result", std::move(value));
		PushOutput(id, "then");
	}
	else if (const auto propIt = m_Properties.find(type); propIt != m_Properties.end() && propIt->second.CanWrite)
	{
		WriteReflectedProperty(id);
		PushOutput(id, "then");
	}
	else throw std::runtime_error("GRAPH_ERROR_EXECUTION_IS_NOT_IMPLEMENTED_FOR_NODE_TYPE_DETAIL: " + type);
}

const GraphValue* GraphExecutor::GetVariable(const std::string& name) const
{
	auto it = m_Variables.find(name);
	return it != m_Variables.end() ? &it->second : nullptr;
}

bool GraphExecutor::SetVariable(const std::string& name, GraphValue value)
{
	auto it = m_Variables.find(name);
	if (it == m_Variables.end()) return false;
	it->second = std::move(value);
	return true;
}
