#include "GraphRegistry.h"
#include "GraphValue.h"
#include "ShaderNodeLibrary.h"

namespace Engine
{
	namespace
	{
		GraphDiagnostic ValidateAndRegister(std::unordered_map<std::string, GraphNodeDefinition>& defs,
			GraphNodeDefinition definition, bool allowUpdate)
		{
			auto invalid = [](std::string pin, std::string message)
				{
					return GraphDiagnostic{ EGraphError::InvalidDefinition, 0, std::move(pin), 0, std::move(message) };
				};
			if (definition.Type.empty() || definition.Domains.empty())
				return invalid({}, "GRAPH_ERROR_NODE_TYPE_AND_AT_LEAST_ONE_DOMAIN_ARE_REQUIRED");

			if (!allowUpdate && defs.find(definition.Type) != defs.end())
				return { EGraphError::DuplicateType, 0, {}, 0, "GRAPH_ERROR_NODE_TYPE_IS_ALREADY_REGISTERED_DETAIL: " + definition.Type };

			std::unordered_set<int> domains;
			for (auto domain : definition.Domains)
			{
				if ((domain != EGraphDomain::Logic && domain != EGraphDomain::Shader) ||
					!domains.insert(static_cast<int>(domain)).second)
					return invalid({}, "GRAPH_ERROR_INVALID_OR_DUPLICATE_GRAPH_DOMAIN");
			}
			const bool shader = domains.contains(static_cast<int>(EGraphDomain::Shader));
			std::unordered_set<std::string> keys;
			for (const auto& pin : definition.Pins)
			{
				if (pin.Key.empty() || !keys.insert(pin.Key).second)
					return invalid(pin.Key, "GRAPH_ERROR_PIN_KEYS_MUST_BE_NON_EMPTY_AND_UNIQUE_WITHIN_A_NODE");
				if (pin.Direction != EGraphPinDirection::Input && pin.Direction != EGraphPinDirection::Output)
					return invalid(pin.Key, "GRAPH_ERROR_INVALID_PIN_DIRECTION");
				switch (pin.Type)
				{
				case EGraphPinType::Execution:
				case EGraphPinType::Bool:
				case EGraphPinType::Int:
				case EGraphPinType::Float:
				case EGraphPinType::Float2:
				case EGraphPinType::Float3:
				case EGraphPinType::Float4:
				case EGraphPinType::String: break;
				case EGraphPinType::Object:
					if (pin.ObjectType.empty()) return invalid(pin.Key, "GRAPH_ERROR_OBJECT_PINS_REQUIRE_A_REFLECTED_TYPE_NAME");
					break;
				default: return invalid(pin.Key, "GRAPH_ERROR_INVALID_PIN_TYPE");
				}
				if (pin.Type != EGraphPinType::Object && !pin.ObjectType.empty())
					return invalid(pin.Key, "GRAPH_ERROR_ONLY_OBJECT_PINS_CAN_SPECIFY_AN_OBJECT_TYPE");
				if (pin.Asset != EGraphPinAsset::None &&
					(pin.Type != EGraphPinType::String || pin.Direction != EGraphPinDirection::Input ||
						pin.Asset < EGraphPinAsset::Audio || pin.Asset > EGraphPinAsset::Csv))
					return invalid(pin.Key, "GRAPH_ERROR_INVALID_PIN_ASSET_DETAIL: " + pin.Key);
				// 연결할 수 없는 문자열 입력은 HLSL로 내보내지 않는 노드 설정값(텍스처 이름 등)이므로 허용한다.
				const bool literalString = pin.Type == EGraphPinType::String && pin.Direction == EGraphPinDirection::Input && pin.LiteralOnly;
				// Object 핀은 셰이더 샘플러 연결(ShaderSamplerObjectType)만 허용한다. HLSL 식이 아니라 컴파일러가 샘플러 레지스터로 바꾼다.
				const bool shaderSampler = pin.Type == EGraphPinType::Object && pin.ObjectType == ShaderSamplerObjectType;
				if (shader && (pin.Type == EGraphPinType::Execution || (pin.Type == EGraphPinType::Object && !shaderSampler) ||
					(pin.Type == EGraphPinType::String && !literalString)))
					return invalid(pin.Key, "GRAPH_ERROR_SHADER_NODES_CANNOT_DECLARE_EXECUTION_OBJECT_OR_CONNECTABLE_STRING_PINS");
				if (!std::holds_alternative<std::monostate>(pin.DefaultValue))
				{
					if (pin.Direction != EGraphPinDirection::Input ||
						!GraphValueMatchesType(pin.DefaultValue, pin.Type) || !IsFiniteGraphValue(pin.DefaultValue))
						return invalid(pin.Key, "GRAPH_ERROR_ONLY_DATA_INPUTS_CAN_HAVE_A_FINITE_EXACTLY_TYPED_DEFAULT_VALUE");
				}
			}

			const auto type = definition.Type;
			if (allowUpdate) defs.insert_or_assign(type, std::move(definition));
			else defs.emplace(type, std::move(definition));
			return {};
		}
	}

	GraphDiagnostic GraphRegistry::Register(GraphNodeDefinition definition)
	{
		return ValidateAndRegister(m_Definitions, std::move(definition), false);
	}

	GraphDiagnostic GraphRegistry::RegisterOrUpdate(GraphNodeDefinition definition)
	{
		return ValidateAndRegister(m_Definitions, std::move(definition), true);
	}

	void GraphRegistry::ClearReflectedNodes()
	{
		std::erase_if(m_Definitions, [](const auto& pair)
			{
				return pair.second.Reflection.Kind != EGraphReflectionKind::None;
			});
	}

const GraphNodeDefinition* GraphRegistry::Find(const std::string& type) const
{
	const auto found = m_Definitions.find(type);
	return found == m_Definitions.end() ? nullptr : &found->second;
}

const GraphPin* GraphRegistry::FindPin(const std::string& type, const std::string& key) const
{
	const auto* definition = Find(type);
	if (!definition) return nullptr;
	const auto found = std::find_if(definition->Pins.begin(), definition->Pins.end(),
		[&](const GraphPin& pin) { return pin.Key == key; });
	return found == definition->Pins.end() ? nullptr : &*found;
}

std::vector<std::string> GraphRegistry::GetTypes(EGraphDomain domain) const
{
	std::vector<std::string> types;
	for (const auto& [type, definition] : m_Definitions)
	{
		if (std::find(definition.Domains.begin(), definition.Domains.end(), domain) != definition.Domains.end())
			types.push_back(type);
	}
	std::sort(types.begin(), types.end());
	return types;
}

GraphDiagnostic GraphRegistry::RegisterBuiltins()
{
	using Direction = EGraphPinDirection;
	using Type = EGraphPinType;
	const std::vector<EGraphDomain> common{ EGraphDomain::Logic, EGraphDomain::Shader };
	const std::vector<EGraphDomain> logic{ EGraphDomain::Logic };
	const std::vector<EGraphDomain> shader{ EGraphDomain::Shader };
	std::vector<GraphNodeDefinition> definitions{
		{ "Core.Bool", common, {
			{ "value", Direction::Input, Type::Bool, false, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_CORE_BOOL", "CATEGORY_CORE" },
		{ "Core.Int", common, {
			{ "value", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_CORE_INT", "CATEGORY_CORE" },
		{ "Core.Float", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_CORE_FLOAT", "CATEGORY_CORE" },
		{ "Core.Float2", common, {
			{ "value", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_RESULT" }
		}, "NODE_CORE_FLOAT2", "CATEGORY_CORE" },
		{ "Core.Float3", common, {
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_CORE_FLOAT3", "CATEGORY_CORE" },
		{ "Core.Float4", common, {
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" }
		}, "NODE_CORE_FLOAT4", "CATEGORY_CORE" },
		{ "Core.Reroute", logic, {
			{ "In", Direction::Input, Type::Execution, {}, {}, "PIN_IN" },
			{ "Out", Direction::Output, Type::Execution, {}, {}, "PIN_OUT" }
		}, "NODE_CORE_REROUTE", "CATEGORY_ORGANIZATION/CATEGORY_REROUTE", "TOOLTIP_CORE_REROUTE" },
		{ "Core.Reroute.Bool", common, {
			{ "In", Direction::Input, Type::Bool, false, {}, "PIN_IN" },
			{ "Out", Direction::Output, Type::Bool, {}, {}, "PIN_OUT" }
		}, "NODE_CORE_REROUTE", "CATEGORY_ORGANIZATION/CATEGORY_REROUTE", "TOOLTIP_CORE_REROUTE" },
		{ "Core.Reroute.Int", common, {
			{ "In", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_IN" },
			{ "Out", Direction::Output, Type::Int, {}, {}, "PIN_OUT" }
		}, "NODE_CORE_REROUTE", "CATEGORY_ORGANIZATION/CATEGORY_REROUTE", "TOOLTIP_CORE_REROUTE" },
		{ "Core.Reroute.Float", common, {
			{ "In", Direction::Input, Type::Float, 0.0f, {}, "PIN_IN" },
			{ "Out", Direction::Output, Type::Float, {}, {}, "PIN_OUT" }
		}, "NODE_CORE_REROUTE", "CATEGORY_ORGANIZATION/CATEGORY_REROUTE", "TOOLTIP_CORE_REROUTE" },
		{ "Core.Reroute.Float2", common, {
			{ "In", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_IN" },
			{ "Out", Direction::Output, Type::Float2, {}, {}, "PIN_OUT" }
		}, "NODE_CORE_REROUTE", "CATEGORY_ORGANIZATION/CATEGORY_REROUTE", "TOOLTIP_CORE_REROUTE" },
		{ "Core.Reroute.Float3", common, {
			{ "In", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_IN" },
			{ "Out", Direction::Output, Type::Float3, {}, {}, "PIN_OUT" }
		}, "NODE_CORE_REROUTE", "CATEGORY_ORGANIZATION/CATEGORY_REROUTE", "TOOLTIP_CORE_REROUTE" },
		{ "Core.Reroute.Float4", common, {
			{ "In", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_IN" },
			{ "Out", Direction::Output, Type::Float4, {}, {}, "PIN_OUT" }
		}, "NODE_CORE_REROUTE", "CATEGORY_ORGANIZATION/CATEGORY_REROUTE", "TOOLTIP_CORE_REROUTE" },
		// 정리용 주석 박스: 실행·셰이더 생성 대상이 아니며 크기와 문구만 보관한다. 런타임 로드 검증을 위해 엔진 기본 노드로 둔다.
		{ "Core.Comment", common, {
			{ "Size", Direction::Input, Type::Float2, std::array<float, 2>{ 400.0f, 250.0f }, {}, "PIN_SIZE", true }
		}, "NODE_CORE_COMMENT", "CATEGORY_ORGANIZATION" },
		{ "Math.AddFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ADD_FLOAT", "CATEGORY_MATH" },
		{ "Math.MultiplyFloat", common, {
			{ "a", Direction::Input, Type::Float, 1.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 1.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MULTIPLY_FLOAT", "CATEGORY_MATH" },
		{ "Math.GreaterFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_GREATER_FLOAT", "CATEGORY_MATH" },
		{ "Math.LessFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LESS_FLOAT", "CATEGORY_MATH" },
		{ "Logic.And", common, {
			{ "a", Direction::Input, Type::Bool, false, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Bool, false, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_LOGIC_AND", "CATEGORY_LOGIC" },
		{ "Logic.Or", common, {
			{ "a", Direction::Input, Type::Bool, false, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Bool, false, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_LOGIC_OR", "CATEGORY_LOGIC" },
		{ "Logic.Not", common, {
			{ "value", Direction::Input, Type::Bool, false, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_LOGIC_NOT", "CATEGORY_LOGIC" },
		{ "Logic.SelectFloat", common, {
			{ "condition", Direction::Input, Type::Bool, false, {}, "PIN_CONDITION" },
			{ "true", Direction::Input, Type::Float, 0.0f, {}, "PIN_TRUE" },
			{ "false", Direction::Input, Type::Float, 0.0f, {}, "PIN_FALSE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_LOGIC_SELECT_FLOAT", "CATEGORY_LOGIC" },
		{ "Event.Start", logic, { { "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" }
		}, "NODE_EVENT_START", "CATEGORY_EVENT" },
		{ "Event.Update", logic, {
			{ "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "delta", Direction::Output, Type::Float, {}, {}, "PIN_DELTA" }
		}, "NODE_EVENT_UPDATE", "CATEGORY_EVENT" },
		{ "Event.OnActionPressed", logic, {
			{ "mapId", Direction::Input, Type::String, std::string{ "Gameplay" }, {}, "PIN_INPUT_MAP_ID", true },
			{ "actionId", Direction::Input, Type::String, std::string{}, {}, "PIN_INPUT_ACTION_ID", true },
			{ "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" }
		}, "NODE_EVENT_ON_ACTION_PRESSED", "CATEGORY_EVENT" },
		{ "Event.OnActionReleased", logic, {
			{ "mapId", Direction::Input, Type::String, std::string{ "Gameplay" }, {}, "PIN_INPUT_MAP_ID", true },
			{ "actionId", Direction::Input, Type::String, std::string{}, {}, "PIN_INPUT_ACTION_ID", true },
			{ "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" }
		}, "NODE_EVENT_ON_ACTION_RELEASED", "CATEGORY_EVENT" },
		{ "Event.OnActionTimelineEvent", logic, {
			{ "eventTag", Direction::Input, Type::String, std::string{}, {}, "PIN_ACTION_TIMELINE_EVENT_TAG", true },
			{ "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" }
		}, "NODE_EVENT_ON_ACTION_TIMELINE_EVENT", "CATEGORY_EVENT" },
		// 이벤트 바인딩(EventBindingComponent)의 Graph 대상이 같은 엔티티에 발행하는 태그를 받는다. EventBindingPlan.md 4단계.
		{ "Event.OnCustomEvent", logic, {
			{ "eventTag", Direction::Input, Type::String, std::string{}, {}, "PIN_CUSTOM_EVENT_TAG", true },
			{ "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" }
		}, "NODE_EVENT_ON_CUSTOM_EVENT", "CATEGORY_EVENT" },
		// reason: 0 끝까지 재생(Completed), 1 Stop, 2 재시작·교체·인계로 끊김(Interrupted). EActionTimelineEndReason 순서와 같다.
		{ "Event.OnActionTimelineEnded", logic, {
			{ "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "reason", Direction::Output, Type::Int, {}, {}, "PIN_ACTION_TIMELINE_END_REASON" },
			{ "completed", Direction::Output, Type::Bool, {}, {}, "PIN_ACTION_TIMELINE_COMPLETED" }
		}, "NODE_EVENT_ON_ACTION_TIMELINE_ENDED", "CATEGORY_EVENT" },
		{ "Flow.Branch", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "condition", Direction::Input, Type::Bool, false, {}, "PIN_CONDITION" },
			{ "true", Direction::Output, Type::Execution, {}, {}, "PIN_TRUE" },
			{ "false", Direction::Output, Type::Execution, {}, {}, "PIN_FALSE" }
		}, "NODE_FLOW_BRANCH", "CATEGORY_FLOW", "TOOLTIP_FLOW_BRANCH" },
		{ "Flow.Sequence", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "then0", Direction::Output, Type::Execution, {}, {}, "PIN_THEN0" },
			{ "then1", Direction::Output, Type::Execution, {}, {}, "PIN_THEN1" }
		}, "NODE_FLOW_SEQUENCE", "CATEGORY_FLOW", "TOOLTIP_FLOW_SEQUENCE" },
		{ "Flow.ForLoop", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "first", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_FIRST" },
			{ "last", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_LAST" },
			{ "body", Direction::Output, Type::Execution, {}, {}, "PIN_BODY" },
			{ "index", Direction::Output, Type::Int, {}, {}, "PIN_INDEX" },
			{ "completed", Direction::Output, Type::Execution, {}, {}, "PIN_COMPLETED" }
		}, "NODE_FLOW_FOR_LOOP", "CATEGORY_FLOW", "TOOLTIP_FLOW_FOR_LOOP" },
		{ "Flow.WhileLoop", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "condition", Direction::Input, Type::Bool, false, {}, "PIN_CONDITION" },
			{ "body", Direction::Output, Type::Execution, {}, {}, "PIN_BODY" },
			{ "completed", Direction::Output, Type::Execution, {}, {}, "PIN_COMPLETED" }
		}, "NODE_FLOW_WHILE_LOOP", "CATEGORY_FLOW", "TOOLTIP_FLOW_WHILE_LOOP" },
		{ "Flow.DoOnce", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "reset", Direction::Input, Type::Execution, {}, {}, "PIN_RESET" },
			{ "startClosed", Direction::Input, Type::Bool, false, {}, "PIN_START_CLOSED" },
			{ "then", Direction::Output, Type::Execution, {}, {}, "PIN_THEN" }
		}, "NODE_FLOW_DO_ONCE", "CATEGORY_FLOW", "TOOLTIP_FLOW_DO_ONCE" },
		{ "Flow.Gate", logic, {
			{ "enter", Direction::Input, Type::Execution, {}, {}, "PIN_ENTER" },
			{ "open", Direction::Input, Type::Execution, {}, {}, "PIN_OPEN" },
			{ "close", Direction::Input, Type::Execution, {}, {}, "PIN_CLOSE" },
			{ "toggle", Direction::Input, Type::Execution, {}, {}, "PIN_TOGGLE" },
			{ "startOpen", Direction::Input, Type::Bool, true, {}, "PIN_START_OPEN" },
			{ "exit", Direction::Output, Type::Execution, {}, {}, "PIN_EXIT" }
		}, "NODE_FLOW_GATE", "CATEGORY_FLOW", "TOOLTIP_FLOW_GATE" },
		{ "Flow.FlipFlop", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "reset", Direction::Input, Type::Execution, {}, {}, "PIN_RESET" },
			{ "a", Direction::Output, Type::Execution, {}, {}, "PIN_A" },
			{ "b", Direction::Output, Type::Execution, {}, {}, "PIN_B" },
			{ "isA", Direction::Output, Type::Bool, {}, {}, "PIN_IS_A" }
		}, "NODE_FLOW_FLIP_FLOP", "CATEGORY_FLOW", "TOOLTIP_FLOW_FLIP_FLOP" },
		{ "Logic.FloatResult", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "value", Direction::Input, Type::Float, {}, {}, "PIN_VALUE" }
		}, "NODE_LOGIC_FLOAT_RESULT", "CATEGORY_LOGIC" },
		{ "Logic.BoolResult", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "value", Direction::Input, Type::Bool, {}, {}, "PIN_VALUE" }
		}, "NODE_LOGIC_BOOL_RESULT", "CATEGORY_LOGIC" },
		{ "Logic.IntResult", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "value", Direction::Input, Type::Int, {}, {}, "PIN_VALUE" }
		}, "NODE_LOGIC_INT_RESULT", "CATEGORY_LOGIC" },
		{ "Logic.Float2Result", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "value", Direction::Input, Type::Float2, {}, {}, "PIN_VALUE" }
		}, "NODE_LOGIC_FLOAT2_RESULT", "CATEGORY_LOGIC" },
		{ "Logic.Float3Result", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "value", Direction::Input, Type::Float3, {}, {}, "PIN_VALUE" }
		}, "NODE_LOGIC_FLOAT3_RESULT", "CATEGORY_LOGIC" },
		{ "Logic.Float4Result", logic, {
			{ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "value", Direction::Input, Type::Float4, {}, {}, "PIN_VALUE" }
		}, "NODE_LOGIC_FLOAT4_RESULT", "CATEGORY_LOGIC" },
		{ "Shader.ColorOutput", { EGraphDomain::Shader }, {
			{ "color", Direction::Input, Type::Float4, std::array<float, 4>{ 1.0f, 1.0f, 1.0f, 1.0f }, {}, "PIN_COLOR" },
			{ "active", Direction::Input, Type::Bool, true, {}, "PIN_ACTIVE_OUTPUT", true }
		}, "NODE_SHADER_COLOR_OUTPUT", "CATEGORY_SHADER" },
		{ "Core.String", logic, {
			{ "value", Direction::Input, Type::String, std::string{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::String, {}, {}, "PIN_RESULT" }
		}, "NODE_CORE_STRING", "CATEGORY_CORE" },
		{ "Core.Reroute.String", logic, {
			{ "In", Direction::Input, Type::String, std::string{}, {}, "PIN_IN" },
			{ "Out", Direction::Output, Type::String, {}, {}, "PIN_OUT" }
		}, "NODE_CORE_REROUTE", "CATEGORY_ORGANIZATION/CATEGORY_REROUTE", "TOOLTIP_CORE_REROUTE" },
		{ "Math.MakeFloat3", common, {
			{ "x", Direction::Input, Type::Float, 0.0f, {}, "PIN_X" },
			{ "y", Direction::Input, Type::Float, 0.0f, {}, "PIN_Y" },
			{ "z", Direction::Input, Type::Float, 0.0f, {}, "PIN_Z" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MAKE_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.BreakFloat3", common, {
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_VALUE" },
			{ "x", Direction::Output, Type::Float, {}, {}, "PIN_X" },
			{ "y", Direction::Output, Type::Float, {}, {}, "PIN_Y" },
			{ "z", Direction::Output, Type::Float, {}, {}, "PIN_Z" }
		}, "NODE_MATH_BREAK_FLOAT3", "CATEGORY_MATH" },
		{ "Math.MakeFloat4", common, {
			{ "x", Direction::Input, Type::Float, 0.0f, {}, "PIN_X" },
			{ "y", Direction::Input, Type::Float, 0.0f, {}, "PIN_Y" },
			{ "z", Direction::Input, Type::Float, 0.0f, {}, "PIN_Z" },
			{ "w", Direction::Input, Type::Float, 0.0f, {}, "PIN_W" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MAKE_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.BreakFloat4", common, {
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_VALUE" },
			{ "x", Direction::Output, Type::Float, {}, {}, "PIN_X" },
			{ "y", Direction::Output, Type::Float, {}, {}, "PIN_Y" },
			{ "z", Direction::Output, Type::Float, {}, {}, "PIN_Z" },
			{ "w", Direction::Output, Type::Float, {}, {}, "PIN_W" }
		}, "NODE_MATH_BREAK_FLOAT4", "CATEGORY_MATH" },
		{ "Math.AddFloat2", common, {
			{ "a", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ADD_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.SubtractFloat2", common, {
			{ "a", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SUBTRACT_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.MultiplyFloat2", common, {
			{ "a", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MULTIPLY_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.DotFloat2", common, {
			{ "a", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_DOT_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.NormalizeFloat2", common, {
			{ "value", Direction::Input, Type::Float2, std::array<float, 2>{ 0.0f, 1.0f }, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_NORMALIZE_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.LerpFloat2", common, {
			{ "a", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float2, std::array<float, 2>{ 1.0f, 1.0f }, {}, "PIN_B" },
			{ "t", Direction::Input, Type::Float, 0.5f, {}, "PIN_T" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LERP_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.SubtractFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SUBTRACT_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.DivideFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 1.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_DIVIDE_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.LerpFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 1.0f, {}, "PIN_B" },
			{ "t", Direction::Input, Type::Float, 0.5f, {}, "PIN_T" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LERP_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.ClampFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "minimum", Direction::Input, Type::Float, 0.0f, {}, "PIN_MINIMUM" },
			{ "maximum", Direction::Input, Type::Float, 1.0f, {}, "PIN_MAXIMUM" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_CLAMP_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.SaturateFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SATURATE_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.PowFloat", common, {
			{ "base", Direction::Input, Type::Float, 1.0f, {}, "PIN_BASE" },
			{ "exponent", Direction::Input, Type::Float, 1.0f, {}, "PIN_EXPONENT" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_POW_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.AbsFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ABS_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.MinFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MIN_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.MaxFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MAX_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.SinFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SIN_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.CosFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_COS_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.StepFloat", common, {
			{ "edge", Direction::Input, Type::Float, 0.0f, {}, "PIN_EDGE" },
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_STEP_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.SmoothStepFloat", common, {
			{ "edge0", Direction::Input, Type::Float, 0.0f, {}, "PIN_EDGE0" },
			{ "edge1", Direction::Input, Type::Float, 1.0f, {}, "PIN_EDGE1" },
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SMOOTH_STEP_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.AddFloat3", common, {
			{ "a", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ADD_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.SubtractFloat3", common, {
			{ "a", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SUBTRACT_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.MultiplyFloat3", common, {
			{ "a", Direction::Input, Type::Float3, std::array<float, 3>{ 1.0f, 1.0f, 1.0f }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float3, std::array<float, 3>{ 1.0f, 1.0f, 1.0f }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MULTIPLY_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.ScaleFloat3", common, {
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_VALUE" },
			{ "scale", Direction::Input, Type::Float, 1.0f, {}, "PIN_SCALE" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SCALE_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.DotFloat3", common, {
			{ "a", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_DOT_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.NormalizeFloat3", common, {
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 1.0f }, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_NORMALIZE_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.LerpFloat3", common, {
			{ "a", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float3, std::array<float, 3>{ 1.0f, 1.0f, 1.0f }, {}, "PIN_B" },
			{ "t", Direction::Input, Type::Float, 0.5f, {}, "PIN_T" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LERP_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.AddFloat4", common, {
			{ "a", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ADD_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.SubtractFloat4", common, {
			{ "a", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SUBTRACT_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.MultiplyFloat4", common, {
			{ "a", Direction::Input, Type::Float4, std::array<float, 4>{ 1.0f, 1.0f, 1.0f, 1.0f }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float4, std::array<float, 4>{ 1.0f, 1.0f, 1.0f, 1.0f }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MULTIPLY_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.ScaleFloat4", common, {
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_VALUE" },
			{ "scale", Direction::Input, Type::Float, 1.0f, {}, "PIN_SCALE" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SCALE_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.DotFloat4", common, {
			{ "a", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_DOT_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.NormalizeFloat4", common, {
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{ 0.0f, 0.0f, 0.0f, 1.0f }, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_NORMALIZE_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.LerpFloat4", common, {
			{ "a", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float4, std::array<float, 4>{ 1.0f, 1.0f, 1.0f, 1.0f }, {}, "PIN_B" },
			{ "t", Direction::Input, Type::Float, 0.5f, {}, "PIN_T" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LERP_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		// 비주얼 스크립트(GraphMathLibrary·GraphVectorLibrary·GraphLogicLibrary)의 순수 노드를 셰이더 그래프에도 연다. 핀 키·종류·기본값은 같은 id의
		// 리플렉션 함수와 같아야 한다: 로직 레지스트리에서는 RegisterReflectedGraphNodes가 이 정의를 함수 바인딩으로 바꾸고 두 도메인을 유지한다.
		// 셰이더 식은 ShaderNodeLibrary.cpp의 기본 식 표에 있다.
		{ "Math.NegateFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_NEGATE_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.SqrtFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SQRT_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.ExpFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_EXP_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.LogFloat", common, {
			{ "value", Direction::Input, Type::Float, 1.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LOG_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.Log2Float", common, {
			{ "value", Direction::Input, Type::Float, 1.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LOG2_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.FloorFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_FLOOR_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.CeilFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_CEIL_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.RoundFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ROUND_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.TruncFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_TRUNC_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.TanFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_TAN_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.AtanFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ATAN_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.AsinFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ASIN_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.AcosFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ACOS_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.RadiansFloat", common, {
			{ "degrees", Direction::Input, Type::Float, 0.0f, {}, "PIN_DEGREES" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_RADIANS_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.DegreesFloat", common, {
			{ "radians", Direction::Input, Type::Float, 0.0f, {}, "PIN_RADIANS" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_DEGREES_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.SignFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SIGN_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.FractFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_FRACT_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.SinDeg", common, {
			{ "deg", Direction::Input, Type::Float, 0.0f, {}, "PIN_DEG" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SIN_DEG", "CATEGORY_MATH/CATEGORY_MATH_TRIG" },
		{ "Math.CosDeg", common, {
			{ "deg", Direction::Input, Type::Float, 0.0f, {}, "PIN_DEG" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_COS_DEG", "CATEGORY_MATH/CATEGORY_MATH_TRIG" },
		{ "Math.RemainderFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 1.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_REMAINDER_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.Atan2Float", common, {
			{ "y", Direction::Input, Type::Float, 0.0f, {}, "PIN_Y" },
			{ "x", Direction::Input, Type::Float, 1.0f, {}, "PIN_X" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ATAN2_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.InverseLerpFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 1.0f, {}, "PIN_B" },
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_INVERSE_LERP_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.RemapFloat", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "inMin", Direction::Input, Type::Float, 0.0f, {}, "PIN_IN_MIN" },
			{ "inMax", Direction::Input, Type::Float, 1.0f, {}, "PIN_IN_MAX" },
			{ "outMin", Direction::Input, Type::Float, 0.0f, {}, "PIN_OUT_MIN" },
			{ "outMax", Direction::Input, Type::Float, 1.0f, {}, "PIN_OUT_MAX" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_REMAP_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.PiFloat", common, {
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_PI_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.EqualFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_EQUAL_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.NotEqualFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_NOT_EQUAL_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.LessOrEqualFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LESS_OR_EQUAL_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.GreaterOrEqualFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_GREATER_OR_EQUAL_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.NearlyEqualFloat", common, {
			{ "a", Direction::Input, Type::Float, 0.0f, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float, 0.0f, {}, "PIN_B" },
			{ "tolerance", Direction::Input, Type::Float, 0.0001f, {}, "PIN_TOLERANCE" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_NEARLY_EQUAL_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_FLOAT" },
		{ "Math.AddInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ADD_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.SubtractInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SUBTRACT_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.MultiplyInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MULTIPLY_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.DivideInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_DIVIDE_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.RemainderInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_REMAINDER_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.MinInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MIN_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.MaxInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MAX_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.ClampInt", common, {
			{ "value", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_VALUE" },
			{ "minimum", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_MINIMUM" },
			{ "maximum", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_MAXIMUM" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_CLAMP_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.IntToFloat", common, {
			{ "value", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_INT_TO_FLOAT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.FloatToInt", common, {
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_FLOAT_TO_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.NegateInt", common, {
			{ "value", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_NEGATE_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.AbsInt", common, {
			{ "value", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Int, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_ABS_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.EqualInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_EQUAL_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.NotEqualInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_NOT_EQUAL_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.GreaterInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_GREATER_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.LessInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LESS_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.GreaterOrEqualInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_GREATER_OR_EQUAL_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.LessOrEqualInt", common, {
			{ "a", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LESS_OR_EQUAL_INT", "CATEGORY_MATH/CATEGORY_MATH_INT" },
		{ "Math.MakeFloat2", common, {
			{ "x", Direction::Input, Type::Float, 0.0f, {}, "PIN_X" },
			{ "y", Direction::Input, Type::Float, 0.0f, {}, "PIN_Y" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_MAKE_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.ScaleFloat2", common, {
			{ "value", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_VALUE" },
			{ "scale", Direction::Input, Type::Float, 1.0f, {}, "PIN_SCALE" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_SCALE_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.LengthFloat2", common, {
			{ "value", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LENGTH_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.LengthFloat3", common, {
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LENGTH_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.LengthFloat4", common, {
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_LENGTH_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.DistanceFloat2", common, {
			{ "a", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_DISTANCE_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.DistanceFloat3", common, {
			{ "a", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_DISTANCE_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.DistanceFloat4", common, {
			{ "a", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_DISTANCE_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.XFloat2", common, {
			{ "value", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_X_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.YFloat2", common, {
			{ "value", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_Y_FLOAT2", "CATEGORY_MATH/CATEGORY_MATH_VECTOR2" },
		{ "Math.XFloat3", common, {
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_X_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.YFloat3", common, {
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_Y_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.ZFloat3", common, {
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_Z_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Math.XFloat4", common, {
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_X_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.YFloat4", common, {
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_Y_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.ZFloat4", common, {
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_Z_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.WFloat4", common, {
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_VALUE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_W_FLOAT4", "CATEGORY_MATH/CATEGORY_MATH_VECTOR4" },
		{ "Math.CrossFloat3", common, {
			{ "a", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_MATH_CROSS_FLOAT3", "CATEGORY_MATH/CATEGORY_MATH_VECTOR3" },
		{ "Logic.Xor", common, {
			{ "a", Direction::Input, Type::Bool, false, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Bool, false, {}, "PIN_B" },
			{ "result", Direction::Output, Type::Bool, {}, {}, "PIN_RESULT" }
		}, "NODE_LOGIC_XOR", "CATEGORY_LOGIC/CATEGORY_LOGIC_BOOL" },
		{ "Shader.TexCoord0", shader, {
			{ "uv", Direction::Output, Type::Float2, {}, {}, "PIN_UV0" }
		}, "NODE_SHADER_TEX_COORD0", "CATEGORY_SHADER" },
		{ "Shader.TexCoord1", shader, {
			{ "uv", Direction::Output, Type::Float2, {}, {}, "PIN_UV1" }
		}, "NODE_SHADER_TEX_COORD1", "CATEGORY_SHADER" },
		{ "Shader.Time", shader, {
			{ "time", Direction::Output, Type::Float, {}, {}, "PIN_TIME" }
		}, "NODE_SHADER_TIME", "CATEGORY_SHADER" },
		// StaticMeshRendererComponent::customData (InstanceData.CustomData). 같은 머티리얼에서 인스턴스마다 다른 값을 준다.
		{ "Shader.InstanceCustomData", shader, {
			{ "data", Direction::Output, Type::Float4, {}, {}, "PIN_DATA" }
		}, "NODE_SHADER_INSTANCE_CUSTOM_DATA", "CATEGORY_SHADER" },
		{ "Shader.WorldPosition", shader, {
			{ "position", Direction::Output, Type::Float3, {}, {}, "PIN_POSITION" }
		}, "NODE_SHADER_WORLD_POSITION", "CATEGORY_SHADER" },
		{ "Shader.WorldNormal", shader, {
			{ "normal", Direction::Output, Type::Float3, {}, {}, "PIN_NORMAL" }
		}, "NODE_SHADER_WORLD_NORMAL", "CATEGORY_SHADER" },
		{ "Shader.ViewDirection", shader, {
			{ "direction", Direction::Output, Type::Float3, {}, {}, "PIN_DIRECTION" }
		}, "NODE_SHADER_VIEW_DIRECTION", "CATEGORY_SHADER" },
		// 정적 스위치(G4b): condition은 정적 Bool 변수·Core.Bool·Logic.Not·리루트 또는 상수여야 하고, 생성기는 고른 쪽 입력만 만든다.
		{ "Shader.StaticSwitchFloat", shader, {
			{ "condition", Direction::Input, Type::Bool, false, {}, "PIN_CONDITION" },
			{ "true", Direction::Input, Type::Float, 0.0f, {}, "PIN_TRUE" },
			{ "false", Direction::Input, Type::Float, 0.0f, {}, "PIN_FALSE" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_SHADER_STATIC_SWITCH_FLOAT", "CATEGORY_SHADER", "TOOLTIP_SHADER_STATIC_SWITCH" },
		{ "Shader.StaticSwitchFloat2", shader, {
			{ "condition", Direction::Input, Type::Bool, false, {}, "PIN_CONDITION" },
			{ "true", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_TRUE" },
			{ "false", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_FALSE" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_RESULT" }
		}, "NODE_SHADER_STATIC_SWITCH_FLOAT2", "CATEGORY_SHADER", "TOOLTIP_SHADER_STATIC_SWITCH" },
		{ "Shader.StaticSwitchFloat3", shader, {
			{ "condition", Direction::Input, Type::Bool, false, {}, "PIN_CONDITION" },
			{ "true", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_TRUE" },
			{ "false", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_FALSE" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_SHADER_STATIC_SWITCH_FLOAT3", "CATEGORY_SHADER", "TOOLTIP_SHADER_STATIC_SWITCH" },
		{ "Shader.StaticSwitchFloat4", shader, {
			{ "condition", Direction::Input, Type::Bool, false, {}, "PIN_CONDITION" },
			{ "true", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_TRUE" },
			{ "false", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_FALSE" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" }
		}, "NODE_SHADER_STATIC_SWITCH_FLOAT4", "CATEGORY_SHADER", "TOOLTIP_SHADER_STATIC_SWITCH" },
		{ "Shader.Fresnel", shader, {
			{ "normal", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 1.0f }, {}, "PIN_NORMAL" },
			{ "viewDir", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 1.0f }, {}, "PIN_VIEW_DIR" },
			{ "power", Direction::Input, Type::Float, 5.0f, {}, "PIN_POWER" },
			{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
		}, "NODE_SHADER_FRESNEL", "CATEGORY_SHADER" },
		// 지형 도메인 노드(ShaderGraphCompiler::GenerateTerrainMaterialHlsl에서만 컴파일된다). layer는 0~7 상수로만 받는다.
		{ "Terrain.LayerWeight", shader, {
			{ "layer", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_TERRAIN_LAYER", true },
			{ "weight", Direction::Output, Type::Float, {}, {}, "PIN_WEIGHT" }
		}, "NODE_TERRAIN_LAYER_WEIGHT", "CATEGORY_TERRAIN" },
		{ "Terrain.LayerSample", shader, {
			{ "layer", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_TERRAIN_LAYER", true },
			{ "rgba", Direction::Output, Type::Float4, {}, {}, "PIN_RGBA" },
			{ "rgb", Direction::Output, Type::Float3, {}, {}, "PIN_RGB" }
		}, "NODE_TERRAIN_LAYER_SAMPLE", "CATEGORY_TERRAIN" },
		{ "Terrain.LayerBlend", shader, {
			{ "rgba", Direction::Output, Type::Float4, {}, {}, "PIN_RGBA" },
			{ "rgb", Direction::Output, Type::Float3, {}, {}, "PIN_RGB" }
		}, "NODE_TERRAIN_LAYER_BLEND", "CATEGORY_TERRAIN" },
		{ "Terrain.Slope", shader, {
			{ "slope", Direction::Output, Type::Float, {}, {}, "PIN_SLOPE" }
		}, "NODE_TERRAIN_SLOPE", "CATEGORY_TERRAIN" },
		{ "Terrain.Height", shader, {
			{ "height", Direction::Output, Type::Float, {}, {}, "PIN_HEIGHT" }
		}, "NODE_TERRAIN_HEIGHT", "CATEGORY_TERRAIN" },
		{ "Terrain.CliffWeight", shader, {
			{ "weight", Direction::Output, Type::Float, {}, {}, "PIN_WEIGHT" }
		}, "NODE_TERRAIN_CLIFF_WEIGHT", "CATEGORY_TERRAIN" },
		{ "Terrain.CliffSample", shader, {
			{ "rgba", Direction::Output, Type::Float4, {}, {}, "PIN_RGBA" },
			{ "rgb", Direction::Output, Type::Float3, {}, {}, "PIN_RGB" }
		}, "NODE_TERRAIN_CLIFF_SAMPLE", "CATEGORY_TERRAIN" },
		{ "Shader.TextureSample", shader, {
			{ "slot", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_TEXTURE_SLOT", true },
			{ "uv", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_TEXTURE_UV" },
			{ "name", Direction::Input, Type::String, std::string{}, {}, "PIN_TEXTURE_NAME", true },
			{ "defaultTexture", Direction::Input, Type::String, std::string{}, {}, "PIN_TEXTURE_DEFAULT", true },
			// 샘플 방식: 0 Sample(화면 미분 자동), 1 SampleLevel(lod), 2 SampleGrad(ddx·ddy)
			{ "mode", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_TEXTURE_SAMPLE_MODE", true },
			{ "lod", Direction::Input, Type::Float, 0.0f, {}, "PIN_TEXTURE_LOD" },
			{ "ddx", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_TEXTURE_DDX" },
			{ "ddy", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_TEXTURE_DDY" },
			// 연결하지 않으면 슬롯의 재질 샘플러(인스턴스에서 바꿀 수 있음), Shader.Sampler를 연결하면 그 설정의 고정 샘플러
			{ "sampler", Direction::Input, Type::Object, {}, ShaderSamplerObjectType, "PIN_SAMPLER", false, EGraphPinAsset::None, true },
			{ "rgba", Direction::Output, Type::Float4, {}, {}, "PIN_RGBA" },
			{ "rgb", Direction::Output, Type::Float3, {}, {}, "PIN_RGB" },
			{ "normal", Direction::Output, Type::Float3, {}, {}, "PIN_NORMAL" },
			{ "r", Direction::Output, Type::Float, {}, {}, "PIN_R" },
			{ "g", Direction::Output, Type::Float, {}, {}, "PIN_G" },
			{ "b", Direction::Output, Type::Float, {}, {}, "PIN_B" },
			{ "a", Direction::Output, Type::Float, {}, {}, "PIN_A" }
		}, "NODE_SHADER_TEXTURE_SAMPLE", "CATEGORY_TEXTURE" },
		// 샘플러 상태. 값은 SamplerDesc enum 순서: filter 0 Point·1 Linear·2 Anisotropic, wrap 0 Wrap·1 Mirror·2 Clamp·3 Border·4 MirrorOnce
		{ "Shader.Sampler", shader, {
			{ "filter", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_SAMPLER_FILTER", true },
			{ "wrapU", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_SAMPLER_WRAP_U", true },
			{ "wrapV", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_SAMPLER_WRAP_V", true },
			{ "maxAnisotropy", Direction::Input, Type::Int, std::int64_t{ 8 }, {}, "PIN_SAMPLER_MAX_ANISOTROPY", true },
			{ "sampler", Direction::Output, Type::Object, {}, ShaderSamplerObjectType, "PIN_SAMPLER" }
		}, "NODE_SHADER_SAMPLER", "CATEGORY_TEXTURE" },
		{ "Shader.ScreenUV", shader, {
			{ "uv", Direction::Output, Type::Float2, {}, {}, "PIN_SCREEN_UV" }
		}, "NODE_SHADER_SCREEN_UV", "CATEGORY_COORDINATES", "TOOLTIP_SHADER_SCREEN_UV" },
		{ "Shader.SceneColor", shader, {
			{ "uv", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_SCREEN_UV" },
			{ "rgba", Direction::Output, Type::Float4, {}, {}, "PIN_RGBA" },
			{ "rgb", Direction::Output, Type::Float3, {}, {}, "PIN_RGB" },
			{ "r", Direction::Output, Type::Float, {}, {}, "PIN_R" },
			{ "g", Direction::Output, Type::Float, {}, {}, "PIN_G" },
			{ "b", Direction::Output, Type::Float, {}, {}, "PIN_B" },
			{ "a", Direction::Output, Type::Float, {}, {}, "PIN_A" }
		}, "NODE_SHADER_SCENE_COLOR", "CATEGORY_TEXTURE", "TOOLTIP_SHADER_SCENE_COLOR" },
		// G10: 불투명 장면의 선형 뷰 깊이(m)와 그 깊이까지의 페이드. ForwardTransparent 패스 전용(G-Buffer 위치를 읽는다).
		{ "Shader.SceneDepth", shader, {
			{ "uv", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_SCREEN_UV" },
			{ "depth", Direction::Output, Type::Float, {}, {}, "PIN_DEPTH" }
		}, "NODE_SHADER_SCENE_DEPTH", "CATEGORY_SHADER", "TOOLTIP_SHADER_SCENE_DEPTH" },
		{ "Shader.DepthFade", shader, {
			{ "distance", Direction::Input, Type::Float, 1.0f, {}, "PIN_FADE_DISTANCE" },
			{ "fade", Direction::Output, Type::Float, {}, {}, "PIN_FADE" }
		}, "NODE_SHADER_DEPTH_FADE", "CATEGORY_SHADER", "TOOLTIP_SHADER_DEPTH_FADE" },
		// E1: GPU 파티클 전용 입력 노드(Particle 도메인 PS에서 gbufferGpuParticleVS의 Color/ParticleData를 읽는다).
		{ "Shader.ParticleColor", shader, {
			{ "color", Direction::Output, Type::Float4, {}, {}, "PIN_COLOR" }
		}, "NODE_SHADER_PARTICLE_COLOR", "CATEGORY_SHADER", "TOOLTIP_SHADER_PARTICLE_COLOR" },
		{ "Shader.ParticleAge", shader, {
			{ "normalizedAge", Direction::Output, Type::Float, {}, {}, "PIN_NORMALIZED_AGE" },
			{ "age", Direction::Output, Type::Float, {}, {}, "PIN_AGE" },
			{ "lifetime", Direction::Output, Type::Float, {}, {}, "PIN_LIFETIME" }
		}, "NODE_SHADER_PARTICLE_AGE", "CATEGORY_SHADER", "TOOLTIP_SHADER_PARTICLE_AGE" },
		{ "Shader.ParticleRandom", shader, {
			{ "value", Direction::Output, Type::Float, {}, {}, "PIN_VALUE" }
		}, "NODE_SHADER_PARTICLE_RANDOM", "CATEGORY_SHADER", "TOOLTIP_SHADER_PARTICLE_RANDOM" },
		// E3: 씬 환경·전역 머티리얼 파라미터(MPC) 노드.
		{ "Shader.Weather", shader, {
			{ "accumulation", Direction::Output, Type::Float, {}, {}, "PIN_ACCUMULATION" },
			{ "accumulationType", Direction::Output, Type::Float, {}, {}, "PIN_ACCUMULATION_TYPE" },
			{ "rainIntensity", Direction::Output, Type::Float, {}, {}, "PIN_RAIN_INTENSITY" },
			{ "wetness", Direction::Output, Type::Float, {}, {}, "PIN_WETNESS" }
		}, "NODE_SHADER_WEATHER", "CATEGORY_SHADER", "TOOLTIP_SHADER_WEATHER" },
		{ "Shader.WeatherOcclusion", shader, {
			{ "worldPos", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 0.0f }, {}, "PIN_WORLD_POSITION" },
			{ "exposure", Direction::Output, Type::Float, {}, {}, "PIN_EXPOSURE" }
		}, "NODE_SHADER_WEATHER_OCCLUSION", "CATEGORY_SHADER", "TOOLTIP_SHADER_WEATHER_OCCLUSION" },
		{ "Shader.GlobalWind", shader, {
			{ "direction", Direction::Output, Type::Float3, {}, {}, "PIN_DIRECTION" },
			{ "speed", Direction::Output, Type::Float, {}, {}, "PIN_SPEED" },
			{ "strength", Direction::Output, Type::Float, {}, {}, "PIN_STRENGTH" }
		}, "NODE_SHADER_GLOBAL_WIND", "CATEGORY_SHADER", "TOOLTIP_SHADER_GLOBAL_WIND" },
		{ "Shader.GlobalParam", shader, {
			{ "index", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_INDEX", true },
			{ "value", Direction::Output, Type::Float4, {}, {}, "PIN_VALUE" },
			{ "x", Direction::Output, Type::Float, {}, {}, "PIN_X" },
			{ "y", Direction::Output, Type::Float, {}, {}, "PIN_Y" },
			{ "z", Direction::Output, Type::Float, {}, {}, "PIN_Z" },
			{ "w", Direction::Output, Type::Float, {}, {}, "PIN_W" }
		}, "NODE_SHADER_GLOBAL_PARAM", "CATEGORY_SHADER", "TOOLTIP_SHADER_GLOBAL_PARAM" },
		// E4: 범용 월드 스탬프 맵(발자국·바퀴 자국·크레이터 눌림·융기·법선).
		{ "Shader.WorldStamp", shader, {
			{ "worldPos", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 0.0f }, {}, "PIN_WORLD_POSITION" },
			{ "depth", Direction::Output, Type::Float, {}, {}, "PIN_DEPTH" },
			{ "rim", Direction::Output, Type::Float, {}, {}, "PIN_RIM" },
			{ "normal", Direction::Output, Type::Float3, {}, {}, "PIN_NORMAL" }
		}, "NODE_SHADER_WORLD_STAMP", "CATEGORY_SHADER", "TOOLTIP_SHADER_WORLD_STAMP" },
		// Phase B: GPU 입자 유체(SSFR) 표면 데이터를 커스텀 PostProcess 셰이더 그래프에서 직접 샘플링한다.
		{ "Shader.LiquidSurface", shader, {
			{ "hasLiquid", Direction::Output, Type::Float, {}, {}, "PIN_HAS_LIQUID" },
			{ "normal", Direction::Output, Type::Float3, {}, {}, "PIN_NORMAL" },
			{ "thickness", Direction::Output, Type::Float, {}, {}, "PIN_THICKNESS" },
			{ "foam", Direction::Output, Type::Float, {}, {}, "PIN_FOAM" },
			{ "surfaceGap", Direction::Output, Type::Float, {}, {}, "PIN_SURFACE_GAP" }
		}, "NODE_SHADER_LIQUID_SURFACE", "CATEGORY_SHADER", "TOOLTIP_SHADER_LIQUID_SURFACE" },
		// G10: 오브젝트 원점의 월드 위치. 정점 단계 전용(픽셀 단계로 넘기는 값이 없다).
		{ "Shader.ObjectPosition", shader, {
			{ "position", Direction::Output, Type::Float3, {}, {}, "PIN_POSITION" }
		}, "NODE_SHADER_OBJECT_POSITION", "CATEGORY_SHADER", "TOOLTIP_SHADER_OBJECT_POSITION" },
		// G10: 메시 로컬 경계(정점·픽셀)와 인스턴스 월드 경계(정점 전용). 렌더러가 드로우마다 b0, space2에 묶는다.
		{ "Shader.ObjectBounds", shader, {
			{ "localMin", Direction::Output, Type::Float3, {}, {}, "PIN_LOCAL_MIN" },
			{ "localMax", Direction::Output, Type::Float3, {}, {}, "PIN_LOCAL_MAX" },
			{ "localSize", Direction::Output, Type::Float3, {}, {}, "PIN_LOCAL_SIZE" },
			{ "worldCenter", Direction::Output, Type::Float3, {}, {}, "PIN_WORLD_CENTER" },
			{ "worldExtents", Direction::Output, Type::Float3, {}, {}, "PIN_WORLD_EXTENTS" }
		}, "NODE_SHADER_OBJECT_BOUNDS", "CATEGORY_SHADER", "TOOLTIP_SHADER_OBJECT_BOUNDS" },
		{ "Shader.MaterialOutput", { EGraphDomain::Shader }, {
			// [VS Stage Input]
			{ "worldPositionOffset", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 0.0f }, {}, "PIN_WORLD_POSITION_OFFSET" },
			{ "customUV0", Direction::Input, Type::Float2, std::array<float, 2>{ 0.0f, 0.0f }, {}, "PIN_CUSTOM_UV0" },
			{ "customUV1", Direction::Input, Type::Float2, std::array<float, 2>{ 0.0f, 0.0f }, {}, "PIN_CUSTOM_UV1" },
			// [PS Stage Inputs]
			{ "baseColor", Direction::Input, Type::Float4, std::array<float, 4>{ 1.0f, 1.0f, 1.0f, 1.0f }, {}, "PIN_BASE_COLOR" },
			{ "roughness", Direction::Input, Type::Float, 0.2f, {}, "PIN_ROUGHNESS" },
			{ "metallic", Direction::Input, Type::Float, 0.0f, {}, "PIN_METALLIC" },
			{ "cavity", Direction::Input, Type::Float, 0.5f, {}, "PIN_CAVITY" },
			{ "specular", Direction::Input, Type::Float, 0.5f, {}, "PIN_SPECULAR_LEVEL" },
			// 셰이딩 모델별 값(G-Buffer _ShadingData rgb). 재질의 셰이딩 모델이 쓰는 핀만 읽는다.
			{ "subsurfaceColor", Direction::Input, Type::Float3, std::array<float, 3>{ 1.0f, 0.55f, 0.40f }, {}, "PIN_SUBSURFACE_COLOR" },
			{ "clearCoat", Direction::Input, Type::Float, 1.0f, {}, "PIN_CLEAR_COAT" },
			{ "clearCoatRoughness", Direction::Input, Type::Float, 0.1f, {}, "PIN_CLEAR_COAT_ROUGHNESS" },
			{ "sheenColor", Direction::Input, Type::Float3, std::array<float, 3>{ 0.5f, 0.5f, 0.5f }, {}, "PIN_SHEEN_COLOR" },
			// Anisotropic 모델(G12): 세기(-1~1)와 접선 공간 결 방향(미연결이면 메시 접선).
			{ "anisotropy", Direction::Input, Type::Float, 0.0f, {}, "PIN_ANISOTROPY" },
			{ "anisotropyDirection", Direction::Input, Type::Float3, std::array<float, 3>{ 1.0f, 0.0f, 0.0f }, {}, "PIN_ANISOTROPY_DIRECTION" },
			{ "ao", Direction::Input, Type::Float, 1.0f, {}, "PIN_AO" },
			{ "emissive", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 0.0f }, {}, "PIN_EMISSIVE" },
			{ "normal", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 1.0f }, {}, "PIN_NORMAL" },
			{ "opacityMask", Direction::Input, Type::Float, 1.0f, {}, "PIN_OPACITY_MASK" },
			// 반투명 투과(G9). ForwardTransparent 생성기만 읽고, thickness를 연결해야 굴절·흡수를 만든다.
			{ "ior", Direction::Input, Type::Float, 1.5f, {}, "PIN_IOR" },
			{ "thickness", Direction::Input, Type::Float, 0.0f, {}, "PIN_THICKNESS" },
			{ "absorptionColor", Direction::Input, Type::Float3, std::array<float, 3>{ 1.0f, 1.0f, 1.0f }, {}, "PIN_ABSORPTION_COLOR" },
			// 같은 용도의 출력 노드가 여럿이면 active가 켜진 하나를 쓴다(ShaderGraphCompiler ValidateShaderGraph).
			{ "active", Direction::Input, Type::Bool, true, {}, "PIN_ACTIVE_OUTPUT", true },
			// 대상 패스(EShaderOutputTarget: 0 All, 1 GBuffer, 2 ForwardTransparent, 3 ShadowDepth, G5 O3)
			{ "target", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_OUTPUT_TARGET", true }
		}, "NODE_SHADER_MATERIAL_OUTPUT", "CATEGORY_SHADER" },
		// 용도별 출력: MaterialOutput의 픽셀 핀(Surface)과 정점 핀(Vertex)을 나눈 것과 형상 변위(Displacement). 핀 이름은 서로 겹치지 않는다.
		{ "Shader.SurfaceOutput", { EGraphDomain::Shader }, {
			{ "baseColor", Direction::Input, Type::Float4, std::array<float, 4>{ 1.0f, 1.0f, 1.0f, 1.0f }, {}, "PIN_BASE_COLOR" },
			{ "roughness", Direction::Input, Type::Float, 0.2f, {}, "PIN_ROUGHNESS" },
			{ "metallic", Direction::Input, Type::Float, 0.0f, {}, "PIN_METALLIC" },
			{ "cavity", Direction::Input, Type::Float, 0.5f, {}, "PIN_CAVITY" },
			{ "specular", Direction::Input, Type::Float, 0.5f, {}, "PIN_SPECULAR_LEVEL" },
			// 셰이딩 모델별 값(G-Buffer _ShadingData rgb). 재질의 셰이딩 모델이 쓰는 핀만 읽는다.
			{ "subsurfaceColor", Direction::Input, Type::Float3, std::array<float, 3>{ 1.0f, 0.55f, 0.40f }, {}, "PIN_SUBSURFACE_COLOR" },
			{ "clearCoat", Direction::Input, Type::Float, 1.0f, {}, "PIN_CLEAR_COAT" },
			{ "clearCoatRoughness", Direction::Input, Type::Float, 0.1f, {}, "PIN_CLEAR_COAT_ROUGHNESS" },
			{ "sheenColor", Direction::Input, Type::Float3, std::array<float, 3>{ 0.5f, 0.5f, 0.5f }, {}, "PIN_SHEEN_COLOR" },
			// Anisotropic 모델(G12): 세기(-1~1)와 접선 공간 결 방향(미연결이면 메시 접선).
			{ "anisotropy", Direction::Input, Type::Float, 0.0f, {}, "PIN_ANISOTROPY" },
			{ "anisotropyDirection", Direction::Input, Type::Float3, std::array<float, 3>{ 1.0f, 0.0f, 0.0f }, {}, "PIN_ANISOTROPY_DIRECTION" },
			{ "ao", Direction::Input, Type::Float, 1.0f, {}, "PIN_AO" },
			{ "emissive", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 0.0f }, {}, "PIN_EMISSIVE" },
			{ "normal", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 1.0f }, {}, "PIN_NORMAL" },
			{ "opacityMask", Direction::Input, Type::Float, 1.0f, {}, "PIN_OPACITY_MASK" },
			// 반투명 투과(G9). ForwardTransparent 생성기만 읽고, thickness를 연결해야 굴절·흡수를 만든다.
			{ "ior", Direction::Input, Type::Float, 1.5f, {}, "PIN_IOR" },
			{ "thickness", Direction::Input, Type::Float, 0.0f, {}, "PIN_THICKNESS" },
			{ "absorptionColor", Direction::Input, Type::Float3, std::array<float, 3>{ 1.0f, 1.0f, 1.0f }, {}, "PIN_ABSORPTION_COLOR" },
			{ "active", Direction::Input, Type::Bool, true, {}, "PIN_ACTIVE_OUTPUT", true },
			{ "target", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_OUTPUT_TARGET", true }
		}, "NODE_SHADER_SURFACE_OUTPUT", "CATEGORY_SHADER" },
		{ "Shader.VertexOutput", { EGraphDomain::Shader }, {
			{ "worldPositionOffset", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 0.0f }, {}, "PIN_WORLD_POSITION_OFFSET" },
			{ "customUV0", Direction::Input, Type::Float2, std::array<float, 2>{ 0.0f, 0.0f }, {}, "PIN_CUSTOM_UV0" },
			{ "customUV1", Direction::Input, Type::Float2, std::array<float, 2>{ 0.0f, 0.0f }, {}, "PIN_CUSTOM_UV1" },
			{ "active", Direction::Input, Type::Bool, true, {}, "PIN_ACTIVE_OUTPUT", true },
			{ "target", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_OUTPUT_TARGET", true }
		}, "NODE_SHADER_VERTEX_OUTPUT", "CATEGORY_SHADER" },
		// 테셀레이션 변위(m, 법선 방향). 지금은 읽는 생성기가 없다(G7 테셀레이션 실험에서 사용).
		{ "Shader.DisplacementOutput", { EGraphDomain::Shader }, {
			{ "displacement", Direction::Input, Type::Float, 0.0f, {}, "PIN_DISPLACEMENT" },
			{ "active", Direction::Input, Type::Bool, true, {}, "PIN_ACTIVE_OUTPUT", true },
			{ "target", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_OUTPUT_TARGET", true }
		}, "NODE_SHADER_DISPLACEMENT_OUTPUT", "CATEGORY_SHADER" },
		// 커스텀 출력(G5 O4): 이름 붙은 값. 지금은 에디터 AOV 미리보기만 읽는다(엔진 채널 연결은 G8 이후).
		{ "Shader.CustomOutputFloat", { EGraphDomain::Shader }, {
			{ "name", Direction::Input, Type::String, std::string{ "AOV" }, {}, "PIN_NAME", true },
			{ "value", Direction::Input, Type::Float, 0.0f, {}, "PIN_VALUE" }
		}, "NODE_SHADER_CUSTOM_OUTPUT_FLOAT", "CATEGORY_SHADER", "TOOLTIP_SHADER_CUSTOM_OUTPUT" },
		{ "Shader.CustomOutputFloat2", { EGraphDomain::Shader }, {
			{ "name", Direction::Input, Type::String, std::string{ "AOV" }, {}, "PIN_NAME", true },
			{ "value", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_VALUE" }
		}, "NODE_SHADER_CUSTOM_OUTPUT_FLOAT2", "CATEGORY_SHADER", "TOOLTIP_SHADER_CUSTOM_OUTPUT" },
		{ "Shader.CustomOutputFloat3", { EGraphDomain::Shader }, {
			{ "name", Direction::Input, Type::String, std::string{ "AOV" }, {}, "PIN_NAME", true },
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{}, {}, "PIN_VALUE" }
		}, "NODE_SHADER_CUSTOM_OUTPUT_FLOAT3", "CATEGORY_SHADER", "TOOLTIP_SHADER_CUSTOM_OUTPUT" },
		{ "Shader.CustomOutputFloat4", { EGraphDomain::Shader }, {
			{ "name", Direction::Input, Type::String, std::string{ "AOV" }, {}, "PIN_NAME", true },
			{ "value", Direction::Input, Type::Float4, std::array<float, 4>{}, {}, "PIN_VALUE" }
		}, "NODE_SHADER_CUSTOM_OUTPUT_FLOAT4", "CATEGORY_SHADER", "TOOLTIP_SHADER_CUSTOM_OUTPUT" },
		{ "Event.OnTriggerEnter", logic, {
			{ "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "other", Direction::Output, Type::Int, {}, {}, "PIN_OTHER" }
		}, "NODE_EVENT_ON_TRIGGER_ENTER", "CATEGORY_EVENT" },
		{ "Event.OnTriggerStay", logic, {
			{ "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "other", Direction::Output, Type::Int, {}, {}, "PIN_OTHER" }
		}, "NODE_EVENT_ON_TRIGGER_STAY", "CATEGORY_EVENT" },
		{ "Event.OnTriggerExit", logic, {
			{ "exec", Direction::Output, Type::Execution, {}, {}, "PIN_EXEC" },
			{ "other", Direction::Output, Type::Int, {}, {}, "PIN_OTHER" }
		}, "NODE_EVENT_ON_TRIGGER_EXIT", "CATEGORY_EVENT" },
	};
	// A collision leaves all existing registrations intact, without a partial builtin set.
	GraphRegistry candidate = *this;
	for (const auto& definition : definitions)
	{
		auto result = candidate.Register(definition);
		if (!result.Succeeded()) return result;
	}
	// 셰이더 노드 저장소(엔진 기본 + 플러그인)의 스키마. 모든 레지스트리 인스턴스가 같은 셰이더 노드를 보게 한다.
	if (auto result = ShaderNodeLibrary::Get().RegisterSchemas(candidate); !result.Succeeded()) return result;
	m_Definitions.swap(candidate.m_Definitions);
	return {};
}

}
