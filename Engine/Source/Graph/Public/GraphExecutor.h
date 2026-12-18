#pragma once

#include "Graph.h"
#include <reflection/Registry.h>
#include <deque>
#include <typeindex>
#include <unordered_set>

namespace Engine
{
enum class EGraphExecutionState { Idle, Paused, Running, Completed, Stopped, Failed };
enum class EGraphTraceKind { Enter, Leave, Link, Value, Iteration, Error };

struct GraphTraceEvent
{
	std::uint64_t Sequence = 0;
	EGraphTraceKind Kind = EGraphTraceKind::Enter;
	GraphNodeId Node = 0;
	std::string Pin;
	GraphLinkId Link = 0;
	GraphValue Value;
	std::string Message;
};

struct GraphObjectRef
{
	std::string TypeName;
	std::int64_t EntityId = -1;

	bool IsValid() const noexcept { return !TypeName.empty(); }
};

struct GraphResolvedObject
{
	reflection::ObjectView Object;
	std::function<void()> OnModified;
};

using GraphObjectResolver = std::function<GraphResolvedObject(const GraphObjectRef& ref, bool requireMutable)>;

// Owns an execution snapshot and per-instance state. No Editor or scene pointers.
class ENGINE_API GraphExecutor
{
public:
	[[nodiscard]] GraphDiagnostic Load(const Graph& graph, const GraphRegistry& registry,
		const reflection::Registry* sourceRegistry = nullptr);
	[[nodiscard]] GraphDiagnostic Begin(GraphNodeId entry, float delta = 0.0f, std::size_t budget = 10000);
	[[nodiscard]] GraphDiagnostic BeginTrigger(GraphNodeId entry, int64_t otherEntity, std::size_t budget = 10000);
	// Event.OnActionTimelineEnded 전용. reason은 EActionTimelineEndReason의 정수값이며 0(Completed)이면 completed 출력이 true다.
	[[nodiscard]] GraphDiagnostic BeginTimelineEnded(GraphNodeId entry, int64_t reason, std::size_t budget = 10000);
	void Resume();
	void Pause();
	void Stop();
	void Clear();
	void Step();
	void Tick(std::size_t maxTasks = 64);

	using NodeStepCallback = std::function<void(GraphNodeId nodeId)>;
	void SetNodeStepCallback(NodeStepCallback cb) { m_NodeStepCallback = std::move(cb); }
	void SetObjectResolver(GraphObjectResolver resolver) { m_ObjectResolver = std::move(resolver); }
	EGraphExecutionState GetState() const { return m_State; }
	const GraphDiagnostic& GetDiagnostic() const { return m_Diagnostic; }
	const std::deque<GraphTraceEvent>& GetTrace() const { return m_Trace; }
	const GraphValue& GetResult() const { return m_Result; }
	std::size_t GetRemainingBudget() const { return m_Budget; }
	// ── 사용자 정의 변수 런타임 접근 ──
	const GraphValue* GetVariable(const std::string& name) const;
	bool SetVariable(const std::string& name, GraphValue value);
	const std::unordered_map<std::string, GraphValue>& GetVariables() const { return m_Variables; }

private:
	enum class TaskKind { Enter, Leave, ForNext, WhileNext };
	struct Task
	{
		TaskKind Kind = TaskKind::Enter;
		GraphNodeId Node = 0;
		std::string Pin;
		GraphLinkId Link = 0;
		std::int64_t Index = 0;
		std::int64_t Last = 0;
	};
	struct NodeState
	{
		bool Initialized = false;
		bool Open = false;
		bool NextA = true;
	};

	struct BoundFunction
	{
		reflection::FunctionInfo Function;
		std::type_index OwnerCppType{ typeid(void) };
		bool IsInstanceMember = false;
	};
	struct BoundProperty
	{
		reflection::PropertyInfo Property;
		std::type_index OwnerCppType{ typeid(void) };
		bool CanWrite = false;
	};

	bool Consume(GraphNodeId node);
	GraphDiagnostic Fail(GraphNodeId node, std::string pin, std::string message,
		EGraphError code = EGraphError::ExecutionFailed);
	void Trace(EGraphTraceKind kind, GraphNodeId node, std::string pin = {}, GraphLinkId link = 0,
		GraphValue value = {}, std::string message = {});
	void PushOutput(GraphNodeId node, const std::string& pin);
	void Execute(const Task& task);
	GraphValue ReadInput(GraphNodeId node, const std::string& pin);
	GraphValue Evaluate(GraphNodeId node, const std::string& pin);
	GraphValue Invoke(GraphNodeId node);
	GraphValue Store(GraphNodeId node, const std::string& pin, GraphValue value);
	GraphObjectRef ReadObjectInput(GraphNodeId node, const std::string& pin);
	GraphObjectRef EvaluateObject(GraphNodeId node, const std::string& pin);
	GraphResolvedObject ResolveTargetObject(GraphNodeId node, const std::string& expectedOwner,
		std::type_index expectedCppType, bool requireMutable);
	GraphValue ReadReflectedProperty(GraphNodeId node);
	void WriteReflectedProperty(GraphNodeId node);

	Graph m_Graph;
	GraphRegistry m_Registry;
	std::unordered_map<std::string, BoundFunction> m_Functions;
	std::unordered_map<std::string, BoundProperty> m_Properties;
	GraphObjectResolver m_ObjectResolver = nullptr;
	std::unordered_map<GraphNodeId, NodeState> m_NodeStates;
	std::unordered_map<GraphNodeId, std::unordered_map<std::string, GraphValue>> m_Outputs;
	std::unordered_set<GraphNodeId> m_Active;
	std::unordered_set<GraphNodeId> m_Evaluating;
	std::unordered_map<std::string, GraphValue> m_Variables;
	std::vector<Task> m_Pending;
	std::deque<GraphTraceEvent> m_Trace;
	GraphValue m_Result;
	GraphDiagnostic m_Diagnostic;
	EGraphExecutionState m_State = EGraphExecutionState::Idle;
	std::size_t m_Budget = 0;
	std::uint64_t m_Sequence = 0;
	bool m_Loaded = false;
	bool m_Started = false;
	NodeStepCallback m_NodeStepCallback = nullptr;
};
}
