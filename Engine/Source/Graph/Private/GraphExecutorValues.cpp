#include "GraphExecutor.h"
#include "GraphMathLibrary.h"
#include "GraphValue.h"

namespace
{
using namespace Engine;

std::any NativeValue(const GraphValue& value, std::type_index type)
{
	if (type == typeid(std::int32_t))
	{
		const auto* integer = std::get_if<std::int64_t>(&value);
		if (!integer || *integer < std::numeric_limits<std::int32_t>::min() ||
			*integer > std::numeric_limits<std::int32_t>::max())
			throw std::runtime_error("GRAPH_ERROR_VALUE_IS_OUTSIDE_THE_NATIVE_INT32_RANGE");
		return static_cast<std::int32_t>(*integer);
	}
	if (type == typeid(std::string))
	{
		if (const auto* str = std::get_if<std::string>(&value)) return *str;
		throw std::runtime_error("GRAPH_ERROR_VALUE_IS_NOT_A_STRING");
	}
	return std::visit([&](const auto& item) -> std::any
		{
			using T = std::decay_t<decltype(item)>;
			if constexpr (!std::is_same_v<T, std::monostate>)
				if (type == typeid(T)) return item;
			throw std::runtime_error("GRAPH_ERROR_NATIVE_ARGUMENT_TYPE_MISMATCH");
		}, value);
}

GraphValue ReturnedValue(const std::any& value)
{
	if (!value.has_value()) return {};
	if (const auto* item = std::any_cast<bool>(&value)) return *item;
	if (const auto* item = std::any_cast<float>(&value)) return *item;
	if (const auto* item = std::any_cast<std::int64_t>(&value)) return *item;
	if (const auto* item = std::any_cast<std::int32_t>(&value)) return static_cast<std::int64_t>(*item);
	if (const auto* item = std::any_cast<std::string>(&value)) return *item;
	if (const auto* item = std::any_cast<std::array<float, 2>>(&value)) return *item;
	if (const auto* item = std::any_cast<std::array<float, 3>>(&value)) return *item;
	if (const auto* item = std::any_cast<std::array<float, 4>>(&value)) return *item;
	throw std::runtime_error("GRAPH_ERROR_UNSUPPORTED_NATIVE_RETURN_VALUE");
}

GraphValue FromValueView(const reflection::ValueView& view)
{
	if (!view.IsValid()) throw std::runtime_error("GRAPH_ERROR_PROPERTY_READ_FAILED");
	if (const auto* item = view.Get<bool>()) return *item;
	if (const auto* item = view.Get<float>()) return *item;
	if (const auto* item = view.Get<std::int64_t>()) return *item;
	if (const auto* item = view.Get<std::int32_t>()) return static_cast<std::int64_t>(*item);
	if (const auto* item = view.Get<std::string>()) return *item;
	if (const auto* item = view.Get<std::array<float, 2>>()) return *item;
	if (const auto* item = view.Get<std::array<float, 3>>()) return *item;
	if (const auto* item = view.Get<std::array<float, 4>>()) return *item;
	throw std::runtime_error("GRAPH_ERROR_UNSUPPORTED_NATIVE_RETURN_VALUE");
}

reflection::PropertyAccessError WritePropertyValue(const reflection::PropertyInfo& property,
	const reflection::ObjectView& object, const GraphValue& value)
{
	const auto targetType = property.GetValueCppType();
	if (targetType == typeid(bool))
	{
		const auto* v = std::get_if<bool>(&value);
		return v ? property.TryWriteValue(object, reflection::ValueView::From(*v)) : reflection::PropertyAccessError::ValueTypeMismatch;
	}
	if (targetType == typeid(float))
	{
		const auto* v = std::get_if<float>(&value);
		return v ? property.TryWriteValue(object, reflection::ValueView::From(*v)) : reflection::PropertyAccessError::ValueTypeMismatch;
	}
	if (targetType == typeid(std::int64_t))
	{
		const auto* v = std::get_if<std::int64_t>(&value);
		return v ? property.TryWriteValue(object, reflection::ValueView::From(*v)) : reflection::PropertyAccessError::ValueTypeMismatch;
	}
	if (targetType == typeid(std::int32_t))
	{
		const auto* v = std::get_if<std::int64_t>(&value);
		if (!v) return reflection::PropertyAccessError::ValueTypeMismatch;
		if (*v < std::numeric_limits<std::int32_t>::min() || *v > std::numeric_limits<std::int32_t>::max())
			throw std::runtime_error("GRAPH_ERROR_VALUE_IS_OUTSIDE_THE_NATIVE_INT32_RANGE");
		const auto narrowed = static_cast<std::int32_t>(*v);
		return property.TryWriteValue(object, reflection::ValueView::From(narrowed));
	}
	if (targetType == typeid(std::string))
	{
		const auto* v = std::get_if<std::string>(&value);
		return v ? property.TryWriteValue(object, reflection::ValueView::From(*v)) : reflection::PropertyAccessError::ValueTypeMismatch;
	}
	if (targetType == typeid(std::array<float, 2>))
	{
		const auto* v = std::get_if<std::array<float, 2>>(&value);
		return v ? property.TryWriteValue(object, reflection::ValueView::From(*v)) : reflection::PropertyAccessError::ValueTypeMismatch;
	}
	if (targetType == typeid(std::array<float, 3>))
	{
		const auto* v = std::get_if<std::array<float, 3>>(&value);
		return v ? property.TryWriteValue(object, reflection::ValueView::From(*v)) : reflection::PropertyAccessError::ValueTypeMismatch;
	}
	if (targetType == typeid(std::array<float, 4>))
	{
		const auto* v = std::get_if<std::array<float, 4>>(&value);
		return v ? property.TryWriteValue(object, reflection::ValueView::From(*v)) : reflection::PropertyAccessError::ValueTypeMismatch;
	}
	return reflection::PropertyAccessError::ValueTypeMismatch;
}
}

namespace Engine
{

GraphValue GraphExecutor::Store(GraphNodeId node, const std::string& pin, GraphValue value)
{
	const auto* instance = m_Graph.FindNode(node);
	const auto* schema = instance ? m_Registry.FindPin(instance->Type, pin) : nullptr;
	if (!schema || !GraphValueMatchesType(value, schema->Type) || !IsFiniteGraphValue(value))
		throw std::runtime_error("GRAPH_ERROR_NODE_PRODUCED_A_NON_FINITE_OR_INCORRECTLY_TYPED_VALUE");
	m_Outputs[node].insert_or_assign(pin, value);
	Trace(EGraphTraceKind::Value, node, pin, 0, value);
	return value;
}

GraphValue GraphExecutor::ReadInput(GraphNodeId node, const std::string& pin)
{
	try
	{
		for (const auto& link : m_Graph.GetLinks())
			if (link.To == GraphPinReference{ node, pin })
			{
				Trace(EGraphTraceKind::Link, node, pin, link.Id);
				auto value = Evaluate(link.From.Node, link.From.Pin);
				Trace(EGraphTraceKind::Value, node, pin, 0, value);
				return value;
			}
		const auto* instance = m_Graph.FindNode(node);
		const auto* schema = instance ? m_Registry.FindPin(instance->Type, pin) : nullptr;
		if (!schema) throw std::runtime_error("GRAPH_ERROR_INPUT_PIN_IS_MISSING");
		const auto found = instance->InputValues.find(pin);
		auto value = found != instance->InputValues.end() ? found->second : schema->DefaultValue;
		if (!GraphValueMatchesType(value, schema->Type) || !IsFiniteGraphValue(value))
			throw std::runtime_error("GRAPH_ERROR_INPUT_REQUIRES_A_FINITE_VALUE_OR_CONNECTION");
		Trace(EGraphTraceKind::Value, node, pin, 0, value);
		return value;
	}
	catch (const std::exception& error)
	{
		if (m_State != EGraphExecutionState::Failed) Fail(node, pin, error.what());
		throw;
	}
}

GraphObjectRef GraphExecutor::ReadObjectInput(GraphNodeId node, const std::string& pin)
{
	try
	{
		for (const auto& link : m_Graph.GetLinks())
			if (link.To == GraphPinReference{ node, pin })
			{
				Trace(EGraphTraceKind::Link, node, pin, link.Id);
				return EvaluateObject(link.From.Node, link.From.Pin);
			}
		throw std::runtime_error("GRAPH_ERROR_OBJECT_INSTANCE_NOT_FOUND");
	}
	catch (const std::exception& error)
	{
		if (m_State != EGraphExecutionState::Failed) Fail(node, pin, error.what());
		throw;
	}
}

GraphObjectRef GraphExecutor::EvaluateObject(GraphNodeId node, const std::string& pin)
{
	if (!Consume(node)) throw std::runtime_error("GRAPH_ERROR_EXECUTION_BUDGET_EXHAUSTED");
	if (m_Evaluating.size() >= 128 || !m_Evaluating.insert(node).second)
	{
		Fail(node, pin, "GRAPH_ERROR_DATA_RECURSION_DEPTH_EXCEEDED_OR_A_CYCLE_WAS_ENCOUNTERED", EGraphError::ExecutionLimit);
		throw std::runtime_error("GRAPH_ERROR_DATA_RECURSION_LIMIT");
	}
	try
	{
		const auto& instance = *m_Graph.FindNode(node);
		const auto& definition = *m_Registry.Find(instance.Type);
		GraphObjectRef ref;
		if (definition.Reflection.Kind == EGraphReflectionKind::ObjectGet)
		{
			const auto entityId = std::get<std::int64_t>(ReadInput(node, "entityId"));
			ref = GraphObjectRef{ definition.Reflection.Owner, entityId };
		}
		else if (instance.Type.rfind("Core.Reroute", 0) == 0)
		{
			ref = ReadObjectInput(node, "In");
		}
		else
		{
			throw std::runtime_error("GRAPH_ERROR_OUTPUT_IS_NOT_AVAILABLE_IN_THIS_EXECUTION_CONTEXT_DETAIL: " +
				instance.Type + "." + pin);
		}
		m_Evaluating.erase(node);
		return ref;
	}
	catch (const std::exception& error)
	{
		m_Evaluating.erase(node);
		if (m_State != EGraphExecutionState::Failed) Fail(node, pin, error.what());
		throw;
	}
}

GraphResolvedObject GraphExecutor::ResolveTargetObject(GraphNodeId node, const std::string& expectedOwner,
	std::type_index expectedCppType, bool requireMutable)
{
	try
	{
		const GraphObjectRef ref = ReadObjectInput(node, "target");
		if (!m_ObjectResolver) throw std::runtime_error("GRAPH_ERROR_OBJECT_RESOLVER_IS_NOT_BOUND");
		if (!ref.IsValid() || ref.TypeName != expectedOwner)
			throw std::runtime_error("GRAPH_ERROR_OBJECT_TYPE_MISMATCH");

		GraphResolvedObject resolved = m_ObjectResolver(ref, requireMutable);
		if (!resolved.Object.IsValid()) throw std::runtime_error("GRAPH_ERROR_OBJECT_INSTANCE_NOT_FOUND");
		if (resolved.Object.GetCppType() != expectedCppType)
			throw std::runtime_error("GRAPH_ERROR_OBJECT_TYPE_MISMATCH");
		if (requireMutable && (resolved.Object.IsReadOnly() || !resolved.Object.GetMutableAddress()))
			throw std::runtime_error("GRAPH_ERROR_OBJECT_IS_READ_ONLY");
		return resolved;
	}
	catch (const std::exception& error)
	{
		if (m_State != EGraphExecutionState::Failed) Fail(node, "target", error.what());
		throw;
	}
}

GraphValue GraphExecutor::Invoke(GraphNodeId node)
{
	const auto& instance = *m_Graph.FindNode(node);
	const auto& definition = *m_Registry.Find(instance.Type);
	const auto& bound = m_Functions.at(instance.Type);
	const auto& function = bound.Function;
	const auto& types = function.GetParameterCppTypes();
	std::vector<std::any> args;
	for (const auto& pin : definition.Pins)
	{
		if (pin.Direction != EGraphPinDirection::Input || pin.Type == EGraphPinType::Execution ||
			pin.Type == EGraphPinType::Object) continue;
		if (args.size() >= types.size()) throw std::runtime_error("GRAPH_ERROR_FUNCTION_SCHEMA_HAS_TOO_MANY_ARGUMENT_PINS");
		try { args.push_back(NativeValue(ReadInput(node, pin.Key), types[args.size()])); }
		catch (const std::exception& error)
		{
			if (m_State != EGraphExecutionState::Failed) Fail(node, pin.Key, error.what());
			throw;
		}
	}
	if (bound.IsInstanceMember)
	{
		const bool requireMutable = !function.IsConstMember;
		auto resolved = ResolveTargetObject(node, definition.Reflection.Owner, bound.OwnerCppType, requireMutable);
		void* targetPtr = requireMutable ? resolved.Object.GetMutableAddress() : const_cast<void*>(resolved.Object.GetReadAddress());
		const auto result = function.InvokeDynamic(targetPtr, args);
		if (!result.Succeeded()) throw std::runtime_error(result.Message);
		if (requireMutable && resolved.OnModified) resolved.OnModified();
		return ReturnedValue(result.Value);
	}
	const auto result = function.InvokeDynamicWithoutObject(args);
	if (!result.Succeeded()) throw std::runtime_error(result.Message);
	return ReturnedValue(result.Value);
}

GraphValue GraphExecutor::ReadReflectedProperty(GraphNodeId node)
{
	const auto& instance = *m_Graph.FindNode(node);
	const auto& definition = *m_Registry.Find(instance.Type);
	const auto& bound = m_Properties.at(instance.Type);
	auto resolved = ResolveTargetObject(node, definition.Reflection.Owner, bound.OwnerCppType, false);
	const auto readResult = bound.Property.TryReadValue(resolved.Object);
	if (!readResult) throw std::runtime_error("GRAPH_ERROR_PROPERTY_READ_FAILED");
	return FromValueView(readResult.Value);
}

void GraphExecutor::WriteReflectedProperty(GraphNodeId node)
{
	const auto& instance = *m_Graph.FindNode(node);
	const auto& definition = *m_Registry.Find(instance.Type);
	const auto& bound = m_Properties.at(instance.Type);
	const auto inputValue = ReadInput(node, "value");
	auto resolved = ResolveTargetObject(node, definition.Reflection.Owner, bound.OwnerCppType, true);
	if (WritePropertyValue(bound.Property, resolved.Object, inputValue) != reflection::PropertyAccessError::None)
	{
		Fail(node, "value", "GRAPH_ERROR_PROPERTY_WRITE_FAILED");
		throw std::runtime_error("GRAPH_ERROR_PROPERTY_WRITE_FAILED");
	}
	if (resolved.OnModified) resolved.OnModified();
	Trace(EGraphTraceKind::Value, node, "value", 0, inputValue);
}

GraphValue GraphExecutor::Evaluate(GraphNodeId node, const std::string& pin)
{
	if (!Consume(node)) throw std::runtime_error("GRAPH_ERROR_EXECUTION_BUDGET_EXHAUSTED");
	if (m_Evaluating.size() >= 128 || !m_Evaluating.insert(node).second)
	{
		Fail(node, pin, "GRAPH_ERROR_DATA_RECURSION_DEPTH_EXCEEDED_OR_A_CYCLE_WAS_ENCOUNTERED", EGraphError::ExecutionLimit);
		throw std::runtime_error("GRAPH_ERROR_DATA_RECURSION_LIMIT");
	}
	try
	{
		const auto& instance = *m_Graph.FindNode(node);
		const auto& type = instance.Type;
		GraphValue value;
		if (type.rfind("Core.Reroute", 0) == 0) value = ReadInput(node, "In");
		else if (type == "Core.Bool" || type == "Core.Int" || type == "Core.Float" || type == "Core.Float2" ||
			type == "Core.Float3" || type == "Core.Float4") value = ReadInput(node, "value");
		else if (type == "Math.AddFloat" || type == "Math.MultiplyFloat" ||
			type == "Math.GreaterFloat" || type == "Math.LessFloat")
		{
			const float a = std::get<float>(ReadInput(node, "a"));
			const float b = std::get<float>(ReadInput(node, "b"));
			if (type == "Math.AddFloat") value = GraphMath::AddFloat(a, b);
			else if (type == "Math.MultiplyFloat") value = GraphMath::MultiplyFloat(a, b);
			else if (type == "Math.GreaterFloat") value = a > b;
			else value = a < b;
		}
		else if (type == "Logic.And" || type == "Logic.Or")
		{
			const bool a = std::get<bool>(ReadInput(node, "a"));
			const bool b = std::get<bool>(ReadInput(node, "b"));
			value = type == "Logic.And" ? a && b : a || b;
		}
		else if (type == "Logic.Not") value = !std::get<bool>(ReadInput(node, "value"));
		else if (type == "Logic.SelectFloat")
			value = ReadInput(node, std::get<bool>(ReadInput(node, "condition")) ? "true" : "false");
		// 출력이 여러 개라 리플렉션 함수(결과 하나)로 만들 수 없는 공용 노드. 셰이더는 (value).x처럼 같은 성분을 고른다.
		else if (type == "Math.BreakFloat3" || type == "Math.BreakFloat4")
		{
			const GraphValue input = ReadInput(node, "value");
			const std::size_t index = pin == "x" ? 0u : pin == "y" ? 1u : pin == "z" ? 2u : 3u;
			if (type == "Math.BreakFloat3" && index < 3u) value = std::get<std::array<float, 3>>(input)[index];
			else if (type == "Math.BreakFloat4" && (index < 3u || pin == "w")) value = std::get<std::array<float, 4>>(input)[index];
			else throw std::runtime_error("GRAPH_ERROR_OUTPUT_IS_NOT_AVAILABLE_IN_THIS_EXECUTION_CONTEXT_DETAIL: " + type + "." + pin);
		}
		else if (m_Functions.contains(type) && (!m_Registry.FindPin(type, "exec") ||
			m_Registry.FindPin(type, "exec")->Type != EGraphPinType::Execution)) value = Invoke(node);
		else if (const auto propIt = m_Properties.find(type); propIt != m_Properties.end() && !propIt->second.CanWrite)
			value = ReadReflectedProperty(node);
		else if (type == "Flow.FlipFlop" && pin == "isA")
			value = !m_NodeStates[node].NextA;
		else if (type.rfind("Variable.Get.", 0) == 0)
		{
			const std::string varName = type.substr(13);
			auto it = m_Variables.find(varName);
			if (it != m_Variables.end()) value = it->second;
			else throw std::runtime_error("GRAPH_ERROR_VARIABLE_NOT_FOUND_IN_EXECUTOR_DETAIL: " + varName);
		}
		else
		{
			const auto outputs = m_Outputs.find(node);
			if (outputs == m_Outputs.end() || !outputs->second.contains(pin))
				throw std::runtime_error("GRAPH_ERROR_OUTPUT_IS_NOT_AVAILABLE_IN_THIS_EXECUTION_CONTEXT_DETAIL: " + type + "." + pin);
			value = outputs->second.at(pin);
		}
		m_Evaluating.erase(node);
		return Store(node, pin, std::move(value));
	}
	catch (const std::exception& error)
	{
		m_Evaluating.erase(node);
		if (m_State != EGraphExecutionState::Failed) Fail(node, pin, error.what());
		throw;
	}
}

}
