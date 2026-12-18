#include "GraphExecutor.h"
#include "GraphReflection.h"
#include "GraphExecutionCheck.gen.h"
#include "ShaderGraphCompiler.h"
#include "Functions.h"
#include <any>
#include <array>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include "TransformSystem.h"
#include "TransformComponent.h"
#include "GraphSystem.h"
#include "AnimationSystem.h"
#include "SystemManager.h"
#include "Macro.h"
#include "ReflectionRegistry.h"
#include "Scene.h"
#include "HealthComponent.h"
#include "HitboxComponent.h"
#include "InteractableComponent.h"
#include <memory>

namespace
{
using namespace Engine;

void Expect(bool condition, const std::string& message)
{
	if (!condition) throw std::runtime_error(message);
}

void Accept(const GraphDiagnostic& result) { Expect(result.Succeeded(), result.Message); }

template<typename Function>
void RejectMath(Function function)
{
	bool rejected = false;
	try { function(); }
	catch (const std::exception&) { rejected = true; }
	Expect(rejected, "Invalid math input was accepted.");
}

GraphNodeId Add(Graph& graph, const GraphRegistry& registry, const std::string& type)
{
	const auto result = graph.AddNode(registry, type);
	Accept(result);
	return result.Node;
}

void Link(Graph& graph, const GraphRegistry& registry, GraphNodeId from, const std::string& output,
	GraphNodeId to, const std::string& input)
{
	Accept(graph.Connect(registry, { from, output }, { to, input }));
}

void Drain(GraphExecutor& executor)
{
	executor.Resume();
	for (int i = 0; i < 1000 && executor.GetState() == EGraphExecutionState::Running; ++i) executor.Tick(64);
	Expect(executor.GetState() != EGraphExecutionState::Running, "Interpreter did not yield or exhaust its budget.");
}

void Dispatch(GraphExecutor& executor, GraphNodeId entry)
{
	Accept(executor.Begin(entry));
	Drain(executor);
	Expect(executor.GetState() == EGraphExecutionState::Completed, executor.GetDiagnostic().Message);
}

void CheckMath()
{
	using namespace Engine::GraphMath;
	Expect(LerpFloat(2.0f, 6.0f, 0.25f) == 3.0f && LerpFloat(2.0f, 6.0f, 2.0f) == 10.0f,
		"Lerp or extrapolation failed.");
	Expect(ClampFloat(4.0f, 0.0f, 1.0f) == 1.0f && RemapFloat(5, 0, 10, -1, 1) == 0,
		"Clamp or Remap failed.");
	Expect(SmoothStepFloat(0, 1, 0.5f) == 0.5f && std::abs(SinFloat(RadiansFloat(90)) - 1.0f) < 0.00001f,
		"SmoothStep or angle conversion failed.");
	RejectMath([] { DivideFloat(1, 0); });
	RejectMath([] { SqrtFloat(-1); });
	RejectMath([] { LogFloat(0); });
	RejectMath([] { ClampFloat(0, 2, 1); });
	RejectMath([] { InverseLerpFloat(1, 1, 0); });
	RejectMath([] { PowFloat(-1, 0.5f); });
	RejectMath([] { AddInt(std::numeric_limits<std::int64_t>::max(), 1); });
	RejectMath([] { SubtractInt(std::numeric_limits<std::int64_t>::min(), 1); });
	RejectMath([] { MultiplyInt(std::numeric_limits<std::int64_t>::min(), -1); });
	RejectMath([] { DivideInt(std::numeric_limits<std::int64_t>::min(), -1); });
	RejectMath([] { FloatToInt(9223372036854775808.0f); });
	Expect(RemainderInt(std::numeric_limits<std::int64_t>::min(), -1) == 0 && MultiplyInt(-3, -4) == 12,
		"Defined Int boundary arithmetic failed.");
	Expect(FloatToInt(-1.75f) == -1 && FloatToInt(-9223372036854775808.0f) ==
		std::numeric_limits<std::int64_t>::min(), "Float-to-Int bounds or truncation failed.");
	using namespace Engine::GraphVector;
	Expect(CrossFloat3({ 1, 0, 0 }, { 0, 1, 0 }) == Float3{ 0, 0, 1 }, "Cross product failed.");
	Expect(DotFloat3({ 1, 2, 3 }, { 4, 5, 6 }) == 32, "Dot product failed.");
	Expect(NormalizeFloat3({ std::numeric_limits<float>::max(), 0, 0 }) == Float3{ 1, 0, 0 },
		"Normalization overflowed before division.");
	Expect(NormalizeFloat3({ std::numeric_limits<float>::denorm_min(), 0, 0 }) == Float3{ 1, 0, 0 },
		"Normalization underflowed before division.");
	RejectMath([] { NormalizeFloat3({ 0, 0, 0 }); });
}

void CheckNativeInvocation(const reflection::Registry& reflection)
{
	const reflection::FunctionInfo* divide = nullptr;
	const reflection::FunctionInfo* vector = nullptr;
	for (const auto& entry : reflection.GetFreeFunctions())
	{
		if (entry.Function->Name == "DivideFloat") divide = entry.Function;
		if (entry.Function->Name == "MakeFloat3") vector = entry.Function;
	}
	Expect(divide && vector && vector->CanInvokeDynamicWithoutObject(), "Array return was not bound by the generator.");
	std::vector<std::any> args{ 6.0f, 2.0f };
	const auto quotient = divide->InvokeDynamicWithoutObject(args);
	Expect(quotient.Succeeded() && std::any_cast<float>(quotient.Value) == 3.0f, "Dynamic invocation failed.");
	args[1] = 0.0f;
	Expect(divide->InvokeDynamicWithoutObject(args).Error == reflection::DynamicInvocationError::Exception,
		"Native math exception escaped the invocation result.");
	args[1] = true;
	Expect(divide->InvokeDynamicWithoutObject(args).Error == reflection::DynamicInvocationError::ArgumentType,
		"Dynamic invocation silently converted an argument.");
	args.pop_back();
	Expect(divide->InvokeDynamicWithoutObject(args).Error == reflection::DynamicInvocationError::ArgumentCount,
		"Dynamic invocation ignored argument count.");
	args = { 1.0f, 2.0f, 3.0f };
	const auto made = vector->InvokeDynamicWithoutObject(args);
	Expect(made.Succeeded() && std::any_cast<GraphVector::Float3>(made.Value) == GraphVector::Float3{ 1, 2, 3 },
		"Array result did not preserve ownership and type.");
}

void CheckMathGraph(const GraphRegistry& registry, const reflection::Registry& reflection)
{
	Graph graph;
	const auto start = Add(graph, registry, "Event.Start");
	const auto math = Add(graph, registry, "Math.LerpFloat");
	const auto branch = Add(graph, registry, "Flow.Branch");
	const auto compare = Add(graph, registry, "Math.GreaterFloat");
	const auto yes = Add(graph, registry, "Logic.FloatResult");
	const auto no = Add(graph, registry, "Logic.FloatResult");
	Accept(graph.SetInputValue(registry, { math, "a" }, 2.0f));
	Accept(graph.SetInputValue(registry, { math, "b" }, 6.0f));
	Accept(graph.SetInputValue(registry, { math, "t" }, 0.25f));
	Accept(graph.SetInputValue(registry, { no, "value" }, -1.0f));
	Link(graph, registry, start, "exec", branch, "exec");
	Link(graph, registry, math, "result", compare, "a");
	Link(graph, registry, compare, "result", branch, "condition");
	Link(graph, registry, branch, "true", yes, "exec");
	Link(graph, registry, branch, "false", no, "exec");
	Link(graph, registry, math, "result", yes, "value");
	GraphExecutor executor;
	Accept(executor.Load(graph, registry, &reflection));
	Accept(executor.Begin(start));
	executor.Step();
	Expect(executor.GetState() == EGraphExecutionState::Paused, "Step did not preserve the pause.");
	const auto traceSize = executor.GetTrace().size();
	executor.Tick(100);
	Expect(executor.GetTrace().size() == traceSize, "Tick advanced a paused interpreter.");
	Accept(graph.SetInputValue(registry, { math, "a" }, 100.0f));
	Drain(executor);
	Expect(executor.GetState() == EGraphExecutionState::Completed && std::get<float>(executor.GetResult()) == 3.0f,
		"Math graph, branch or snapshot isolation failed.");
	Expect(!executor.Begin(start).Succeeded(), "Start ran twice in one instance.");
	bool enteredYes = false, enteredNo = false, sawLink = false;
	std::uint64_t sequence = 0;
	for (const auto& event : executor.GetTrace())
	{
		Expect(event.Sequence > sequence, "Trace sequence was not monotonic.");
		sequence = event.Sequence;
		if (event.Kind == EGraphTraceKind::Enter && event.Node == yes) enteredYes = true;
		if (event.Kind == EGraphTraceKind::Enter && event.Node == no) enteredNo = true;
		if (event.Kind == EGraphTraceKind::Link && event.Link != 0) sawLink = true;
	}
	Expect(enteredYes && !enteredNo && sawLink, "Trace did not reflect the chosen execution path.");
}

void CheckActionEventEntry(const GraphRegistry& registry, const std::string& type)
{
	Graph graph;
	const auto entry = Add(graph, registry, type);
	const auto result = Add(graph, registry, "Logic.IntResult");
	Accept(graph.SetInputValue(registry, { entry, "actionId" }, std::string{ "Jump" }));
	Accept(graph.SetInputValue(registry, { result, "value" }, std::int64_t{ 1 }));
	Link(graph, registry, entry, "exec", result, "exec");

	GraphExecutor executor;
	Accept(executor.Load(graph, registry));

	for (int attempt = 0; attempt < 2; ++attempt)
	{
		Dispatch(executor, entry);
		const auto* value = std::get_if<std::int64_t>(&executor.GetResult());
		Expect(value && *value == 1, "Action event did not execute its connected output.");
	}
}

void CheckUpdateMovement(const GraphRegistry& registry)
{
	Graph graph(EGraphDomain::Logic);
	const auto update = Add(graph, registry, "Event.Update");
	const auto multiply = Add(graph, registry, "Math.MultiplyFloat");
	const auto result = Add(graph, registry, "Logic.FloatResult");

	Accept(graph.SetInputValue(registry, { multiply, "b" }, 2.0f));
	Link(graph, registry, update, "exec", result, "exec");
	Link(graph, registry, update, "delta", multiply, "a");
	Link(graph, registry, multiply, "result", result, "value");

	GraphExecutor executor;
	Accept(executor.Load(graph, registry));

	entt::registry entities;
	const auto entity = entities.create();
	entities.emplace<TransformComponent>(entity);

	auto move = [&](float delta)
		{
			Accept(executor.Begin(update, delta));
			Drain(executor);
			Expect(executor.GetState() == EGraphExecutionState::Completed, executor.GetDiagnostic().Message);

			const auto* distance = std::get_if<float>(&executor.GetResult());
			Expect(distance != nullptr, "Movement graph did not produce a float.");

			auto candidate = entities.get<TransformComponent>(entity);
			const auto position = candidate.position + glm::vec3(*distance, 0.0f, 0.0f);
			Expect(candidate.SetLocalPosition(position), "Movement produced an invalid position.");
			Expect(TransformSystem::TryCommitTransform(entities, entity, candidate), "Transform commit failed.");
		};

	move(0.5f);
	Expect(entities.get<TransformComponent>(entity).position.x == 1.0f, "First movement was incorrect.");

	move(0.25f);
	Expect(entities.get<TransformComponent>(entity).position.x == 1.5f, "Movement did not accumulate.");

	move(0.0f);
	Expect(entities.get<TransformComponent>(entity).position.x == 1.5f, "Zero delta changed the position.");
}

void CheckLoops(const GraphRegistry& registry, const reflection::Registry& reflection)
{
	Graph graph;
	const auto start = Add(graph, registry, "Event.Start");
	const auto loop = Add(graph, registry, "Flow.ForLoop");
	const auto result = Add(graph, registry, "Logic.IntResult");
	Accept(graph.SetInputValue(registry, { loop, "last" }, std::int64_t{ 3 }));
	Link(graph, registry, start, "exec", loop, "exec");
	Link(graph, registry, loop, "body", result, "exec");
	Link(graph, registry, loop, "index", result, "value");
	GraphExecutor executor;
	Accept(executor.Load(graph, registry, &reflection));
	Dispatch(executor, start);
	std::vector<std::int64_t> indices;
	for (const auto& event : executor.GetTrace())
		if (event.Kind == EGraphTraceKind::Iteration && event.Node == loop)
			indices.push_back(std::get<std::int64_t>(event.Value));
	Expect(indices == std::vector<std::int64_t>{ 0, 1, 2 }, "ForLoop was not [first, last).");
	Expect(std::get<std::int64_t>(executor.GetResult()) == 2, "ForLoop body did not receive index.");
	const auto completed = Add(graph, registry, "Logic.IntResult");
	Link(graph, registry, loop, "completed", completed, "exec");
	Link(graph, registry, loop, "index", completed, "value");
	Accept(executor.Load(graph, registry, &reflection));
	Accept(executor.Begin(start));
	Drain(executor);
	Expect(executor.GetState() == EGraphExecutionState::Failed && executor.GetDiagnostic().Node == loop,
		"ForLoop index escaped its body context.");

	Graph whileGraph;
	const auto entry = Add(whileGraph, registry, "Event.Start");
	const auto repeat = Add(whileGraph, registry, "Flow.WhileLoop");
	const auto condition = Add(whileGraph, registry, "Check.HasWork");
	const auto pulse = Add(whileGraph, registry, "Check.Pulse");
	const auto count = Add(whileGraph, registry, "Check.ReadPulses");
	const auto output = Add(whileGraph, registry, "Logic.FloatResult");
	Link(whileGraph, registry, entry, "exec", repeat, "exec");
	Link(whileGraph, registry, condition, "result", repeat, "condition");
	Link(whileGraph, registry, repeat, "body", pulse, "exec");
	Link(whileGraph, registry, repeat, "completed", output, "exec");
	Link(whileGraph, registry, count, "result", output, "value");
	graph_checks::Pulses = 0;
	Accept(executor.Load(whileGraph, registry, &reflection));
	Dispatch(executor, entry);
	Expect(graph_checks::Pulses == 3 && std::get<float>(executor.GetResult()) == 3,
		"While condition was cached or callable body was not executed.");

	Graph infinite;
	const auto root = Add(infinite, registry, "Event.Start");
	const auto forever = Add(infinite, registry, "Flow.WhileLoop");
	Link(infinite, registry, root, "exec", forever, "exec");
	Accept(infinite.SetInputValue(registry, { forever, "condition" }, true));
	Accept(executor.Load(infinite, registry));
	Accept(executor.Begin(root, 0, 5000));
	Drain(executor);
	Expect(executor.GetDiagnostic().Code == EGraphError::ExecutionLimit && executor.GetTrace().size() == 2048 &&
		executor.GetTrace().front().Sequence > 1, "Budget or bounded trace retention failed.");
	const auto size = executor.GetTrace().size();
	executor.Tick();
	Expect(executor.GetTrace().size() == size, "Failed interpreter continued running.");
}

void CheckStateAndSequence(const GraphRegistry& registry)
{
	Graph graph;
	const auto entry = Add(graph, registry, "Event.Update");
	const auto reset = Add(graph, registry, "Event.Update");
	const auto once = Add(graph, registry, "Flow.DoOnce");
	const auto result = Add(graph, registry, "Logic.FloatResult");
	Link(graph, registry, entry, "exec", once, "exec");
	Link(graph, registry, reset, "exec", once, "reset");
	Link(graph, registry, once, "then", result, "exec");
	Accept(graph.SetInputValue(registry, { result, "value" }, 42.0f));
	GraphExecutor first, second;
	Accept(first.Load(graph, registry));
	Accept(second.Load(graph, registry));
	Dispatch(first, entry);
	Expect(std::get<float>(first.GetResult()) == 42, "DoOnce did not pass initially.");
	Dispatch(first, entry);
	Expect(std::holds_alternative<std::monostate>(first.GetResult()), "DoOnce state was lost between Update events.");
	Dispatch(second, entry);
	Expect(std::get<float>(second.GetResult()) == 42, "Instances shared DoOnce state.");
	Dispatch(first, reset);
	Dispatch(first, entry);
	Expect(std::get<float>(first.GetResult()) == 42, "DoOnce reset failed.");

	Graph sequence;
	const auto start = Add(sequence, registry, "Event.Start");
	const auto split = Add(sequence, registry, "Flow.Sequence");
	const auto a = Add(sequence, registry, "Logic.FloatResult");
	const auto b = Add(sequence, registry, "Logic.FloatResult");
	Link(sequence, registry, start, "exec", split, "exec");
	Link(sequence, registry, split, "then0", a, "exec");
	Link(sequence, registry, split, "then1", b, "exec");
	Accept(sequence.SetInputValue(registry, { a, "value" }, 1.0f));
	Accept(sequence.SetInputValue(registry, { b, "value" }, 2.0f));
	Accept(first.Load(sequence, registry));
	Dispatch(first, start);
	std::vector<GraphNodeId> order;
	for (const auto& event : first.GetTrace())
		if (event.Kind == EGraphTraceKind::Enter && (event.Node == a || event.Node == b)) order.push_back(event.Node);
	Expect(order == std::vector<GraphNodeId>{ a, b } && std::get<float>(first.GetResult()) == 2,
		"Sequence did not finish then0 before then1.");
}

void CheckGateFlipFlopAndStop(const GraphRegistry& registry)
{
	Graph gateGraph;
	const auto enter = Add(gateGraph, registry, "Event.Update");
	const auto close = Add(gateGraph, registry, "Event.Update");
	const auto toggle = Add(gateGraph, registry, "Event.Update");
	const auto gate = Add(gateGraph, registry, "Flow.Gate");
	const auto value = Add(gateGraph, registry, "Logic.FloatResult");
	Link(gateGraph, registry, enter, "exec", gate, "enter");
	Link(gateGraph, registry, close, "exec", gate, "close");
	Link(gateGraph, registry, toggle, "exec", gate, "toggle");
	Link(gateGraph, registry, gate, "exit", value, "exec");
	Accept(gateGraph.SetInputValue(registry, { value, "value" }, 1.0f));
	GraphExecutor executor;
	Accept(executor.Load(gateGraph, registry));
	Dispatch(executor, enter);
	Expect(std::get<float>(executor.GetResult()) == 1, "Gate was not initially open.");
	Dispatch(executor, close);
	Dispatch(executor, enter);
	Expect(std::holds_alternative<std::monostate>(executor.GetResult()), "Closed Gate passed execution.");
	Dispatch(executor, toggle);
	Dispatch(executor, enter);
	Expect(std::get<float>(executor.GetResult()) == 1, "Gate toggle did not reopen the gate.");

	Graph flipGraph;
	const auto entry = Add(flipGraph, registry, "Event.Update");
	const auto reset = Add(flipGraph, registry, "Event.Update");
	const auto flip = Add(flipGraph, registry, "Flow.FlipFlop");
	const auto a = Add(flipGraph, registry, "Logic.FloatResult");
	const auto b = Add(flipGraph, registry, "Logic.FloatResult");
	Link(flipGraph, registry, entry, "exec", flip, "exec");
	Link(flipGraph, registry, reset, "exec", flip, "reset");
	Link(flipGraph, registry, flip, "a", a, "exec");
	Link(flipGraph, registry, flip, "b", b, "exec");
	Accept(flipGraph.SetInputValue(registry, { a, "value" }, 1.0f));
	Accept(flipGraph.SetInputValue(registry, { b, "value" }, 2.0f));
	Accept(executor.Load(flipGraph, registry));
	Dispatch(executor, entry);
	Expect(std::get<float>(executor.GetResult()) == 1, "FlipFlop did not start at a.");
	Dispatch(executor, entry);
	Expect(std::get<float>(executor.GetResult()) == 2, "FlipFlop did not alternate to b.");
	Dispatch(executor, reset);
	Dispatch(executor, entry);
	Expect(std::get<float>(executor.GetResult()) == 1, "FlipFlop reset failed.");
	Accept(executor.Begin(entry));
	executor.Resume();
	executor.Stop();
	const auto size = executor.GetTrace().size();
	executor.Tick(100);
	Expect(executor.GetState() == EGraphExecutionState::Stopped && executor.GetTrace().size() == size,
		"Stop did not discard pending execution.");

	Graph recursive;
	const auto root = Add(recursive, registry, "Event.Start");
	const auto branch = Add(recursive, registry, "Flow.Branch");
	Accept(recursive.SetInputValue(registry, { branch, "condition" }, true));
	Link(recursive, registry, root, "exec", branch, "exec");
	Link(recursive, registry, branch, "true", branch, "exec");
	Accept(executor.Load(recursive, registry));
	Accept(executor.Begin(root));
	Drain(executor);
	Expect(executor.GetState() == EGraphExecutionState::Failed && executor.GetDiagnostic().Node == branch,
		"Re-entry into an active node was accepted.");
}

// 공용(로직·셰이더) 노드는 비주얼 스크립트에서도 실행 바인딩이 있어야 한다(팔레트에 보이는데 로드에서 실패하지 않게).
void CheckCommonNodes(const GraphRegistry& registry, const reflection::Registry& reflection)
{
	for (const auto& type : registry.GetTypes(EGraphDomain::Shader))
	{
		const auto& domains = registry.Find(type)->Domains;
		if (std::find(domains.begin(), domains.end(), EGraphDomain::Logic) == domains.end()) continue;
		Graph graph(EGraphDomain::Logic);
		(void)Add(graph, registry, type);
		GraphExecutor executor;
		const auto loaded = executor.Load(graph, registry, &reflection);
		Expect(loaded.Succeeded(), "Common node has no logic execution binding: " + type + " (" + loaded.Message + ")");
		Expect(ShaderGraphCompiler::SupportsNode(type), "Common node is not compiled by shader graphs: " + type);
	}

	// 출력이 여러 개인 분해 노드는 실행기가 출력 핀마다 성분을 고른다.
	Graph graph(EGraphDomain::Logic);
	const auto start = Add(graph, registry, "Event.Start");
	const auto breaker = Add(graph, registry, "Math.BreakFloat4");
	const auto result = Add(graph, registry, "Logic.FloatResult");
	Accept(graph.SetInputValue(registry, { breaker, "value" }, std::array<float, 4>{ 1.0f, 2.0f, 3.0f, 4.0f }));
	Link(graph, registry, start, "exec", result, "exec");
	Link(graph, registry, breaker, "w", result, "value");
	GraphExecutor executor;
	Accept(executor.Load(graph, registry, &reflection));
	Accept(executor.Begin(start));
	Drain(executor);
	const auto* w = std::get_if<float>(&executor.GetResult());
	Expect(executor.GetState() == EGraphExecutionState::Completed && w && *w == 4.0f, "BreakFloat4 did not return the w component.");
}

void CheckFailuresAndVectors(const GraphRegistry& registry, const reflection::Registry& reflection)
{
	Graph graph;
	const auto start = Add(graph, registry, "Event.Start");
	const auto math = Add(graph, registry, "Math.DivideFloat");
	const auto output = Add(graph, registry, "Logic.FloatResult");
	Link(graph, registry, start, "exec", output, "exec");
	Link(graph, registry, math, "result", output, "value");
	Accept(graph.SetInputValue(registry, { math, "b" }, 0.0f));
	GraphExecutor executor;
	Accept(executor.Load(graph, registry, &reflection));
	Accept(executor.Begin(start));
	Drain(executor);
	Expect(executor.GetState() == EGraphExecutionState::Failed && executor.GetDiagnostic().Node == math &&
		executor.GetDiagnostic().Pin == "result", "Native error lost the producing node and pin.");
	Expect(!executor.GetTrace().empty() && executor.GetTrace().back().Kind == EGraphTraceKind::Error,
		"Native error was absent from trace.");

	Graph vector;
	const auto root = Add(vector, registry, "Event.Start");
	const auto make = Add(vector, registry, "Math.MakeFloat3");
	const auto normalize = Add(vector, registry, "Math.NormalizeFloat3");
	const auto result = Add(vector, registry, "Logic.Float3Result");
	Accept(vector.SetInputValue(registry, { make, "x" }, 3.0f));
	Accept(vector.SetInputValue(registry, { make, "y" }, 4.0f));
	Link(vector, registry, root, "exec", result, "exec");
	Link(vector, registry, make, "result", normalize, "value");
	Link(vector, registry, normalize, "result", result, "value");
	Accept(executor.Load(vector, registry, &reflection));
	Dispatch(executor, root);
	const auto value = std::get<GraphVector::Float3>(executor.GetResult());
	Expect(std::abs(value[0] - 0.6f) < 0.00001f && std::abs(value[1] - 0.8f) < 0.00001f,
		"Reflected vector graph did not evaluate.");

	Graph nativeRange;
	const auto event = Add(nativeRange, registry, "Event.Start");
	const auto narrow = Add(nativeRange, registry, "Check.Int32");
	const auto sink = Add(nativeRange, registry, "Logic.IntResult");
	Accept(nativeRange.SetInputValue(registry, { narrow, "value" }, std::int64_t{ 1 } << 40));
	Link(nativeRange, registry, event, "exec", sink, "exec");
	Link(nativeRange, registry, narrow, "result", sink, "value");
	Accept(executor.Load(nativeRange, registry, &reflection));
	Accept(executor.Begin(event));
	Drain(executor);
	Expect(executor.GetState() == EGraphExecutionState::Failed && executor.GetDiagnostic().Node == narrow &&
		executor.GetDiagnostic().Pin == "value", "Native int32 range was not checked at the input pin.");
}

void CheckGameplayComponents()
{
	HealthComponent health;
	Expect(health.maxHealth == 100.0f && health.currentHealth == 100.0f && !health.invulnerable && !health.isDead,
		"HealthComponent defaults were unexpected.");

	Expect(health.ApplyDamage(30.0f) == 30.0f && health.currentHealth == 70.0f && !health.isDead,
		"HealthComponent ApplyDamage failed.");
	Expect(health.ApplyDamage(0.0f) == 0.0f && health.ApplyDamage(-10.0f) == 0.0f &&
		health.ApplyDamage(std::numeric_limits<float>::quiet_NaN()) == 0.0f && health.currentHealth == 70.0f,
		"HealthComponent accepted invalid damage input.");

	health.invulnerable = true;
	Expect(health.ApplyDamage(50.0f) == 0.0f && health.currentHealth == 70.0f && !health.isDead,
		"Invulnerable HealthComponent took damage.");
	health.invulnerable = false;

	Expect(health.Heal(50.0f) == 30.0f && health.currentHealth == 100.0f,
		"HealthComponent Heal did not clamp to maxHealth.");
	Expect(health.Heal(-5.0f) == 0.0f && health.currentHealth == 100.0f,
		"HealthComponent accepted negative heal.");

	Expect(health.ApplyDamage(150.0f) == 100.0f && health.currentHealth == 0.0f && health.isDead,
		"HealthComponent did not clamp to zero or set isDead.");
	Expect(health.Heal(25.0f) == 0.0f && health.currentHealth == 0.0f && health.isDead,
		"Dead HealthComponent was healed.");
	Expect(health.ApplyDamage(10.0f) == 0.0f && health.currentHealth == 0.0f,
		"Dead HealthComponent took additional damage.");

	health.ResetHealth();
	Expect(health.currentHealth == 100.0f && !health.isDead, "HealthComponent ResetHealth failed.");

	HitboxComponent hitbox;
	Expect(hitbox.damage == 10.0f && hitbox.knockbackForce == 0.0f && !hitbox.destroyOnHit && hitbox.active,
		"HitboxComponent defaults were unexpected.");

	InteractableComponent interactable;
	interactable.oneShot = true;
	Expect(interactable.CanInteract() && interactable.TryConsume() && interactable.consumed && !interactable.CanInteract(),
		"InteractableComponent oneShot consumption failed.");
	Expect(!interactable.TryConsume(), "Consumed oneShot InteractableComponent was consumed twice.");
}

void CheckGameplayGraphNodes()
{
	struct ReflectionScope
	{
		bool created = false;
		ReflectionScope()
		{
			if (!ReflectionRegistry::IsCreated())
			{
				Expect(ReflectionRegistry::Create() != nullptr, "Failed to create ReflectionRegistry.");
				created = true;
			}
		}
		~ReflectionScope()
		{
			if (created) ReflectionRegistry::Destroy();
		}
	} reflectionScope;

	const auto& engineReflection = ReflectionRegistry::Get().GetRegistry();
	Expect(engineReflection.FindType<HealthComponent>() != nullptr, "HealthComponent was not reflected.");
	Expect(engineReflection.FindType<HitboxComponent>() != nullptr, "HitboxComponent was not reflected.");
	Expect(engineReflection.FindType<InteractableComponent>() != nullptr, "InteractableComponent was not reflected.");

	GraphRegistry engineRegistry;
	Accept(engineRegistry.RegisterBuiltins());
	Accept(RegisterReflectedGraphNodes(engineRegistry, engineReflection));

	for (const char* nodeType : {
		"Entity.SpawnPrefab",
		"Entity.DestroyEntity",
		"Audio.PlayOneShot",
		"VFX.SpawnCompositeVFX",
		"VFX.SpawnParticleEffect",
		"VFX.AttachToSocket",
		"VFX.StopVFX",
		"VFX.SetPlayRate",
		"VFX.SetParameters",
		"EventBinding.GetPosition",
		"EventBinding.GetValue",
		"EventBinding.GetOther",
		"Gameplay.ApplyDamage",
		"Gameplay.Heal",
		"Gameplay.GetHealth" })
	{
		Expect(engineRegistry.Find(nodeType) != nullptr,
			std::string("Missing reflected gameplay graph node: ") + nodeType);
	}

	struct SceneDeleter { void operator()(Scene* s) const { Safe_Release(s); } };
	std::unique_ptr<Scene, SceneDeleter> scene(Scene::Create());
	Expect(scene != nullptr, "Failed to create test Scene.");

	Entity& actor = scene->CreateEntity();
	const entt::entity actorHandle = actor.GetEntityHandle();
	scene->AddComponent<HealthComponent>(actor);

	Entity& victim = scene->CreateEntity();
	const entt::entity victimHandle = victim.GetEntityHandle();
	const std::int64_t victimId = static_cast<std::int64_t>(static_cast<std::uint32_t>(victimHandle));

	struct ContextScope
	{
		ContextScope(Scene* s, entt::entity e) { GraphSystem::SetCurrentContext(s, e, 0.016f); }
		~ContextScope() { GraphSystem::ClearCurrentContext(); }
	} contextScope(scene.get(), actorHandle);

	// 1. Gameplay.ApplyDamage -> Gameplay.Heal -> Gameplay.GetHealth
	Graph healthGraph;
	const auto start = Add(healthGraph, engineRegistry, "Event.Start");
	const auto damage = Add(healthGraph, engineRegistry, "Gameplay.ApplyDamage");
	const auto heal = Add(healthGraph, engineRegistry, "Gameplay.Heal");
	const auto getHealth = Add(healthGraph, engineRegistry, "Gameplay.GetHealth");
	const auto out = Add(healthGraph, engineRegistry, "Logic.FloatResult");
	Accept(healthGraph.SetInputValue(engineRegistry, { damage, "amount" }, 25.0f));
	Accept(healthGraph.SetInputValue(engineRegistry, { heal, "amount" }, 10.0f));
	Link(healthGraph, engineRegistry, start, "exec", damage, "exec");
	Link(healthGraph, engineRegistry, damage, "then", heal, "exec");
	Link(healthGraph, engineRegistry, heal, "then", out, "exec");
	Link(healthGraph, engineRegistry, getHealth, "result", out, "value");

	GraphExecutor executor;
	Accept(executor.Load(healthGraph, engineRegistry, &engineReflection));
	Dispatch(executor, start);
	Expect(std::get<float>(executor.GetResult()) == 85.0f, "Gameplay health graph produced wrong result.");
	Expect(scene->GetComponent<HealthComponent>(actor).currentHealth == 85.0f,
		"Gameplay health graph did not update HealthComponent.");

	// 2. Entity.DestroyEntity destroys target entity safely
	Graph destroyGraph;
	const auto destroyStart = Add(destroyGraph, engineRegistry, "Event.Start");
	const auto destroyNode = Add(destroyGraph, engineRegistry, "Entity.DestroyEntity");
	const auto destroyOut = Add(destroyGraph, engineRegistry, "Logic.BoolResult");
	Accept(destroyGraph.SetInputValue(engineRegistry, { destroyNode, "entityId" }, victimId));
	Link(destroyGraph, engineRegistry, destroyStart, "exec", destroyNode, "exec");
	Link(destroyGraph, engineRegistry, destroyNode, "then", destroyOut, "exec");
	Link(destroyGraph, engineRegistry, destroyNode, "result", destroyOut, "value");

	Accept(executor.Load(destroyGraph, engineRegistry, &engineReflection));
	Dispatch(executor, destroyStart);
	Expect(std::get<bool>(executor.GetResult()) == true && scene->FindEntity(victimHandle) == nullptr,
		"Entity.DestroyEntity did not destroy target entity.");

	// 3. Safe fallback when AudioManager / ResourceManager / Prefab file is absent
	Graph safetyGraph;
	const auto safeStart = Add(safetyGraph, engineRegistry, "Event.Start");
	const auto audioNode = Add(safetyGraph, engineRegistry, "Audio.PlayOneShot");
	const auto vfxNode = Add(safetyGraph, engineRegistry, "VFX.SpawnCompositeVFX");
	const auto prefabNode = Add(safetyGraph, engineRegistry, "Entity.SpawnPrefab");
	const auto safeOut = Add(safetyGraph, engineRegistry, "Logic.IntResult");
	Accept(safetyGraph.SetInputValue(engineRegistry, { audioNode, "clipPath" }, std::string{ "missing.wav" }));
	Accept(safetyGraph.SetInputValue(engineRegistry, { vfxNode, "vfxPath" }, std::string{ "missing.bamvfx.json" }));
	Accept(safetyGraph.SetInputValue(engineRegistry, { prefabNode, "prefabPath" }, std::string{ "missing.bamprefab.json" }));
	Link(safetyGraph, engineRegistry, safeStart, "exec", audioNode, "exec");
	Link(safetyGraph, engineRegistry, audioNode, "then", vfxNode, "exec");
	Link(safetyGraph, engineRegistry, vfxNode, "then", prefabNode, "exec");
	Link(safetyGraph, engineRegistry, prefabNode, "then", safeOut, "exec");
	Link(safetyGraph, engineRegistry, prefabNode, "result", safeOut, "value");

	Accept(executor.Load(safetyGraph, engineRegistry, &engineReflection));
	Dispatch(executor, safeStart);
	Expect(std::get<std::int64_t>(executor.GetResult()) == -1,
		"Missing prefab/VFX/audio nodes did not fail safely.");
}

void CheckEditorStripContracts()
{
	static_assert(BAM_EDITOR == 0 || BAM_EDITOR == 1);
	static_assert(BAM_SHIPPING == 0 || BAM_SHIPPING == 1);
	Expect(GraphSystem::GetDebugExecutor(nullptr, entt::null) == nullptr,
		"GetDebugExecutor null-safety contract violated.");
	GraphSystem::SetNodeExecuteHook(nullptr);
	GraphSystem::TriggerNodeExecuteHook(L"", 0);
	int verifyCounter = 0;
	BAM_VERIFY(++verifyCounter == 1);
	Expect(verifyCounter == 1, "BAM_VERIFY must evaluate expression.");
	BAM_NON_SHIPPING(verifyCounter += 0);
	BAM_EDITOR_ONLY(verifyCounter += 0);
}

void CheckReflectedObjectAccess(const GraphRegistry& registry, const reflection::Registry& reflection)
{
	// 1. Object.Get -> PropertySet -> Member Function (Assign) -> PropertyGet round-trip
	Graph graph;
	const auto start = Add(graph, registry, "Event.Start");
	const auto getter = Add(graph, registry, "Object.Get.graph_checks::Counter");
	const auto setValue = Add(graph, registry, "Check.Counter.Value.Set");
	const auto assign = Add(graph, registry, "Check.Counter.Assign");
	const auto getValue = Add(graph, registry, "Check.Counter.Value.Get");
	const auto out = Add(graph, registry, "Logic.IntResult");

	Accept(graph.SetInputValue(registry, { getter, "entityId" }, std::int64_t{ 7 }));
	Accept(graph.SetInputValue(registry, { setValue, "value" }, std::int64_t{ 15 }));
	Accept(graph.SetInputValue(registry, { assign, "amount" }, std::int64_t{ 42 }));
	Link(graph, registry, getter, "result", setValue, "target");
	Link(graph, registry, getter, "result", assign, "target");
	Link(graph, registry, getter, "result", getValue, "target");
	Link(graph, registry, start, "exec", setValue, "exec");
	Link(graph, registry, setValue, "then", assign, "exec");
	Link(graph, registry, assign, "then", out, "exec");
	Link(graph, registry, getValue, "result", out, "value");

	graph_checks::Counter counter;
	int onModifiedCount = 0;
	GraphExecutor executor;
	executor.SetObjectResolver([&](const GraphObjectRef& ref, bool requireMutable) -> GraphResolvedObject
		{
			if (ref.TypeName != "graph_checks::Counter" || ref.EntityId != 7) return {};
			GraphResolvedObject resolved;
			resolved.Object = reflection::ObjectView::From(counter);
			if (requireMutable) resolved.OnModified = [&]() { ++onModifiedCount; };
			return resolved;
		});
	Accept(executor.Load(graph, registry, &reflection));
	Dispatch(executor, start);
	Expect(counter.Value == 42 && std::get<std::int64_t>(executor.GetResult()) == 42,
		"Reflected PropertySet/Assign/PropertyGet did not update or read back Value.");
	Expect(onModifiedCount == 2, "OnModified should be invoked once for PropertySet and once for non-const Assign.");

	// 2. Const member function & read-only property work with read-only ObjectView
	Graph readOnlyGraph;
	const auto roStart = Add(readOnlyGraph, registry, "Event.Start");
	const auto roGetter = Add(readOnlyGraph, registry, "Object.Get.graph_checks::Counter");
	const auto isPositive = Add(readOnlyGraph, registry, "Check.Counter.Positive");
	const auto roEnabled = Add(readOnlyGraph, registry, "Check.Counter.Enabled.Get");
	const auto roAnd = Add(readOnlyGraph, registry, "Logic.And");
	const auto roOut = Add(readOnlyGraph, registry, "Logic.BoolResult");
	Accept(readOnlyGraph.SetInputValue(registry, { roGetter, "entityId" }, std::int64_t{ 7 }));
	Link(readOnlyGraph, registry, roGetter, "result", isPositive, "target");
	Link(readOnlyGraph, registry, roGetter, "result", roEnabled, "target");
	Link(readOnlyGraph, registry, isPositive, "result", roAnd, "a");
	Link(readOnlyGraph, registry, roEnabled, "result", roAnd, "b");
	Link(readOnlyGraph, registry, roStart, "exec", roOut, "exec");
	Link(readOnlyGraph, registry, roAnd, "result", roOut, "value");

	executor.SetObjectResolver([&](const GraphObjectRef& ref, bool) -> GraphResolvedObject
		{
			if (ref.TypeName != "graph_checks::Counter" || ref.EntityId != 7) return {};
			return { reflection::ObjectView::From(std::as_const(counter)), nullptr };
		});
	Accept(executor.Load(readOnlyGraph, registry, &reflection));
	Dispatch(executor, roStart);
	Expect(std::get<bool>(executor.GetResult()) == true && onModifiedCount == 2,
		"Const member function / ReadOnly property failed on read-only ObjectView.");

	// 3. Failure safety: read-only ObjectView on mutating PropertySet fails cleanly
	Accept(executor.Load(graph, registry, &reflection));
	Accept(executor.Begin(start));
	Drain(executor);
	Expect(executor.GetState() == EGraphExecutionState::Failed && executor.GetDiagnostic().Pin == "target",
		"Mutating PropertySet on read-only ObjectView did not fail on target pin.");

	// 4. Failure safety: missing/destroyed target fails cleanly
	executor.SetObjectResolver([](const GraphObjectRef&, bool) -> GraphResolvedObject { return {}; });
	Accept(executor.Load(graph, registry, &reflection));
	Accept(executor.Begin(start));
	Drain(executor);
	Expect(executor.GetState() == EGraphExecutionState::Failed && executor.GetDiagnostic().Pin == "target",
		"Missing target object did not fail cleanly.");

	// 5. Failure safety: unbound resolver fails cleanly
	executor.SetObjectResolver(nullptr);
	Accept(executor.Load(graph, registry, &reflection));
	Accept(executor.Begin(start));
	Drain(executor);
	Expect(executor.GetState() == EGraphExecutionState::Failed && executor.GetDiagnostic().Pin == "target",
		"Unbound object resolver did not fail cleanly.");

	// 6. Scene resolver without active scene returns invalid ObjectView safely
	const auto sceneResolver = GraphSystem::CreateSceneObjectResolver();
	Expect(!sceneResolver({ "Engine::TransformComponent", -1 }, false).Object.IsValid(),
		"Scene object resolver returned valid object without an active scene.");
}
}

int main()
{
	try
	{
		reflection::Registry reflection;
		Expect(reflection_generated::Register_GraphExecutionCheck(reflection), "Generated reflection failed.");
		GraphRegistry registry;
		Accept(registry.RegisterBuiltins());
		Accept(RegisterReflectedGraphNodes(registry, reflection));
		CheckMath();
		CheckNativeInvocation(reflection);
		CheckMathGraph(registry, reflection);
		CheckUpdateMovement(registry);
		CheckActionEventEntry(registry, "Event.OnActionPressed");
		CheckActionEventEntry(registry, "Event.OnActionReleased");
		CheckLoops(registry, reflection);
		CheckStateAndSequence(registry);
		CheckGateFlipFlopAndStop(registry);
		CheckFailuresAndVectors(registry, reflection);
		CheckCommonNodes(registry, reflection);
		CheckGameplayComponents();
		CheckGameplayGraphNodes();
		CheckReflectedObjectAccess(registry, reflection);
		CheckEditorStripContracts();
		std::cout << "Graph math, execution and trace checks passed.\n";
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
