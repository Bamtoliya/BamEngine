#include "GraphReflection.h"
#include "GraphValue.h"
#include <reflection/Registry.h>
#include <utility>

namespace
{
using namespace Engine;
using Direction = EGraphPinDirection;
using Type = EGraphPinType;
using Metadata = reflection::Metadata;

std::string WithDiagnosticLocation(const std::string& source, const std::string& message)
{
	if (message.starts_with("GRAPH_ERROR_")) return message + ": " + source;
	return source + ": " + message;
}

GraphDiagnostic Invalid(const std::string& source, const std::string& message)
{
	return { EGraphError::InvalidDefinition, 0, {}, 0, WithDiagnosticLocation(source, message) };
}

bool HasGraphMetadata(const Metadata& metadata)
{
	for (const auto& entry : metadata.GetEntries())
		if (entry.Key.starts_with("Graph.")) return true;
	return false;
}

bool IsTrue(const Metadata& metadata, const std::string& key)
{
	const auto* value = metadata.Find(key);
	const auto* enabled = value ? std::get_if<bool>(value) : nullptr;
	return enabled && *enabled;
}

bool ReadText(const Metadata& metadata, const std::string& key, std::string& text, bool allowEmpty = false)
{
	const auto* value = metadata.Find(key);
	if (!value) return true;
	const auto* string = std::get_if<std::string>(value);
	if (!string || (!allowEmpty && string->empty())) return false;
	text = *string;
	return true;
}

std::optional<Type> ReflectedPinType(std::string name)
{
	std::erase_if(name, [](unsigned char ch) { return std::isspace(ch) != 0; });
	if (name == "bool") return Type::Bool;
	if (name == "float") return Type::Float;
	if (name == "int" || name == "signedint" || name == "int32_t" || name == "std::int32_t" ||
		name == "longlong" || name == "longlongint" || name == "signedlonglong" ||
		name == "signedlonglongint" || name == "int64_t" || name == "std::int64_t") return Type::Int;
	if (name == "string" || name == "std::string" || name.find("basic_string<char") != std::string::npos) return Type::String;
	if constexpr (sizeof(long) == sizeof(std::int64_t))
		if (name == "long" || name == "longint" || name == "signedlong" || name == "signedlongint") return Type::Int;
	return std::nullopt;
}

std::optional<Type> ReflectedPinType(std::type_index type)
{
	if (type == typeid(bool)) return Type::Bool;
	if (type == typeid(float)) return Type::Float;
	if (type == typeid(std::int32_t) || type == typeid(std::int64_t)) return Type::Int;
	if (type == typeid(std::string)) return Type::String;
	if (type == typeid(std::array<float, 2>)) return Type::Float2;
	if (type == typeid(std::array<float, 3>)) return Type::Float3;
	if (type == typeid(std::array<float, 4>)) return Type::Float4;
	return std::nullopt;
}

bool ReadDefault(const reflection::MetadataValue& value, Type type, GraphValue& result)
{
	if (type == Type::Bool)
	{
		if (const auto* item = std::get_if<bool>(&value)) { result = *item; return true; }
	}
	if (type == Type::Int)
	{
		if (const auto* item = std::get_if<std::int64_t>(&value)) { result = *item; return true; }
		if (const auto* item = std::get_if<std::uint64_t>(&value))
		{
			if (*item <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
			{
				result = static_cast<std::int64_t>(*item);
				return true;
			}
		}
	}
	if (type == Type::Float)
	{
		if (const auto* item = std::get_if<double>(&value))
		{
			if (std::isfinite(*item) && std::abs(*item) <= std::numeric_limits<float>::max())
			{
				result = static_cast<float>(*item);
				return true;
			}
		}
	}
	if (type == Type::String)
	{
		if (const auto* item = std::get_if<std::string>(&value)) { result = *item; return true; }
	}
	return false;
}

bool ReadPresentation(const Metadata& metadata, GraphNodeDefinition& node)
{
	return ReadText(metadata, "DisplayName", node.DisplayName, true) &&
		ReadText(metadata, "Category", node.Category, true) && ReadText(metadata, "Tooltip", node.Tooltip, true);
}

GraphPin TargetPin(const std::string& owner)
{
	return { "target", Direction::Input, Type::Object, {}, owner, "PIN_TARGET" };
}

GraphDiagnostic RegisterFunction(GraphRegistry& graph, const reflection::FunctionInfo& function,
	const std::string& owner, const std::string& member, bool updateExisting)
{
	const auto& metadata = function.Metadata;
	if (!HasGraphMetadata(metadata)) return {};
	const auto source = owner.empty() ? member : owner + "::" + member;
	const auto location = source + " " + function.Signature;
	const bool pure = IsTrue(metadata, "Graph.Pure");
	const bool callable = IsTrue(metadata, "Graph.Callable");
	if (pure == callable || (metadata.Find("Graph.Pure") && !pure) ||
		(metadata.Find("Graph.Callable") && !callable))
		return Invalid(location, "GRAPH_ERROR_SPECIFY_EXACTLY_ONE_OF_GRAPH_PURE_ID_AND_GRAPH_CALLABLE_ID");
	if (!function.CanInvoke())
		return Invalid(location, "GRAPH_ERROR_REFLECTION_FUNCTION_BINDING_IS_UNAVAILABLE_DETAIL: " +
			std::string(reflection::ToString(function.GetBindingStatus())));

	std::unordered_set<std::string> parameters;
	for (const auto& parameter : function.Parameters)
		if (parameter.Name.empty() || !parameters.insert(parameter.Name).second)
			return Invalid(location, "GRAPH_ERROR_GRAPH_PARAMETERS_REQUIRE_UNIQUE_NON_EMPTY_NAMES");
	for (const auto& entry : metadata.GetEntries())
	{
		if (!entry.Key.starts_with("Graph.")) continue;
		if (entry.Key == "Graph.Pure" || entry.Key == "Graph.Callable" || entry.Key == "Graph.Id") continue;
		bool recognized = false;
		for (const std::string prefix : { "Graph.PinKey.", "Graph.PinName.", "Graph.PinDefault.", "Graph.PinAsset." })
		{
			if (!entry.Key.starts_with(prefix)) continue;
			recognized = parameters.contains(entry.Key.substr(prefix.size()));
			break;
		}
		if (!recognized) return Invalid(location, "GRAPH_ERROR_UNKNOWN_GRAPH_METADATA_OR_PARAMETER_DETAIL: " + entry.Key);
	}

	GraphNodeDefinition node;
	if (!ReadText(metadata, "Graph.Id", node.Type) || node.Type.empty())
		return Invalid(location, "GRAPH_ERROR_A_NON_EMPTY_STABLE_GRAPH_ID_IS_REQUIRED");
	node.Domains = { EGraphDomain::Logic };
	node.DisplayName = function.Name;
	node.Category = "CATEGORY_REFLECTION/CATEGORY_REFLECTION_FUNCTIONS";
	if (!ReadPresentation(metadata, node)) return Invalid(location, "GRAPH_ERROR_INVALID_DISPLAY_METADATA");
	node.Reflection = { EGraphReflectionKind::Function, owner, member, function.Signature };
	if (callable) node.Pins.push_back({ "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" });
	if (!owner.empty() && !function.IsStaticMember) node.Pins.push_back(TargetPin(owner));
	std::size_t parameterIndex = 0;
	for (const auto& parameter : function.Parameters)
	{
		if (parameter.TypeName.find_first_of("*&") != std::string::npos)
			return Invalid(location, "GRAPH_ERROR_POINTER_REFERENCE_PARAMETERS_ARE_NOT_SUPPORTED_BY_GRAPHS");
		const auto& nativeTypes = function.GetParameterCppTypes();
		const auto type = nativeTypes.size() == function.Parameters.size() ?
			ReflectedPinType(nativeTypes[parameterIndex]) : ReflectedPinType(parameter.TypeName);
		++parameterIndex;
		if (!type) return Invalid(location, "GRAPH_ERROR_UNSUPPORTED_BY_VALUE_PARAMETER_DETAIL: " + parameter.TypeName);
		GraphPin pin{ parameter.Name, Direction::Input, *type, {} };
		pin.DisplayName = parameter.Name;
		if (!ReadText(metadata, "Graph.PinKey." + parameter.Name, pin.Key) ||
			!ReadText(metadata, "Graph.PinName." + parameter.Name, pin.DisplayName))
			return Invalid(location, "GRAPH_ERROR_INVALID_PIN_KEY_OR_DISPLAY_NAME_DETAIL: " + parameter.Name);
		const auto assetKey = "Graph.PinAsset." + parameter.Name;
		if (metadata.Find(assetKey))
		{
			using Asset = EGraphPinAsset;
			constexpr std::pair<std::string_view, Asset> kinds[] = {
				{ "Audio", Asset::Audio }, { "ParticleEffect", Asset::ParticleEffect },
				{ "CompositeEffect", Asset::CompositeEffect }, { "Prefab", Asset::Prefab },
				{ "Scene", Asset::Scene }, { "Csv", Asset::Csv },
			};
			std::string name;
			if (*type == Type::String && ReadText(metadata, assetKey, name))
			{
				for (const auto& [kind, asset] : kinds)
					if (name == kind) pin.Asset = asset;
			}
			if (pin.Asset == Asset::None)
				return Invalid(location, "GRAPH_ERROR_INVALID_PIN_ASSET_DETAIL: " + parameter.Name);
		}
		if (const auto* value = metadata.Find("Graph.PinDefault." + parameter.Name))
		{
			if (!ReadDefault(*value, *type, pin.DefaultValue))
				return Invalid(location, "GRAPH_ERROR_PIN_DEFAULT_MUST_BE_FINITE_AND_MATCH_THE_PARAMETER_TYPE_DETAIL: " + parameter.Name);
			if (*type == Type::Int)
			{
				// Graph Int is int64; a reflected int32 input still has its native range.
				std::string name = parameter.TypeName;
				std::erase_if(name, [](unsigned char ch) { return std::isspace(ch) != 0; });
				if (name == "int" || name == "signedint" || name == "int32_t" || name == "std::int32_t")
				{
					const auto integer = std::get<std::int64_t>(pin.DefaultValue);
					if (integer < std::numeric_limits<std::int32_t>::min() ||
						integer > std::numeric_limits<std::int32_t>::max())
						return Invalid(location, "GRAPH_ERROR_PIN_DEFAULT_EXCEEDS_INT32_RANGE_DETAIL: " + parameter.Name);
				}
			}
		}
		node.Pins.push_back(std::move(pin));
	}
	const auto& resultName = function.CanonicalReturnType.empty() ? function.ReturnType : function.CanonicalReturnType;
	if (resultName != "void")
	{
		if (resultName.find_first_of("*&") != std::string::npos)
			return Invalid(location, "GRAPH_ERROR_POINTER_REFERENCE_RESULTS_ARE_NOT_SUPPORTED_BY_GRAPHS");
		const auto type = (function.CanInvokeDynamicWithoutObject() || function.CanInvokeDynamic()) ?
			ReflectedPinType(function.GetReturnCppType()) : ReflectedPinType(resultName);
		if (!type) return Invalid(location, "GRAPH_ERROR_UNSUPPORTED_RETURN_TYPE_DETAIL: " + resultName);
		node.Pins.push_back({ "result", Direction::Output, *type, {}, {}, "PIN_RESULT" });
	}
	else if (pure)
		return Invalid(location, "GRAPH_ERROR_A_PURE_NODE_MUST_RETURN_A_VALUE");
	if (callable) node.Pins.push_back({ "then", Direction::Output, Type::Execution, {}, {}, "PIN_THEN" });

	const auto* existing = graph.Find(node.Type);
	const bool hasShaderDomain = existing && std::find(existing->Domains.begin(), existing->Domains.end(),
		EGraphDomain::Shader) != existing->Domains.end();
	GraphDiagnostic result;
	if (updateExisting || (hasShaderDomain && existing->Reflection.Kind == EGraphReflectionKind::None))
	{
		if (existing)
		{
			node.Domains = existing->Domains;
		}
		if (hasShaderDomain)
		{
			// 공용 노드의 리플렉션에 생략된 기본값은 셰이더 정의에서 가져온다.
			for (auto& pin : node.Pins)
			{
				if (pin.Direction != Direction::Input || !std::holds_alternative<std::monostate>(pin.DefaultValue))
					continue;

				const auto* previous = graph.FindPin(node.Type, pin.Key);
				if (previous && previous->Direction == Direction::Input && previous->Type == pin.Type)
					pin.DefaultValue = previous->DefaultValue;
			}
		}
		result = graph.RegisterOrUpdate(std::move(node));
	}
	else
	{
		result = graph.Register(std::move(node));
	}

	if (!result.Succeeded()) result.Message = WithDiagnosticLocation(location, result.Message);
	return result;
}

GraphDiagnostic RegisterProperty(GraphRegistry& graph, const reflection::TypeInfo& owner,
	const reflection::PropertyInfo& property, bool updateExisting)
{
	const auto& metadata = property.Metadata;
	if (!HasGraphMetadata(metadata)) return {};
	const auto location = owner.QualifiedName + "::" + property.Name;
	const bool readOnly = IsTrue(metadata, "Graph.ReadOnly");
	const bool readWrite = IsTrue(metadata, "Graph.ReadWrite");
	if (readOnly == readWrite || (metadata.Find("Graph.ReadOnly") && !readOnly) ||
		(metadata.Find("Graph.ReadWrite") && !readWrite))
		return Invalid(location, "GRAPH_ERROR_SPECIFY_EXACTLY_ONE_OF_GRAPH_READONLY_AND_GRAPH_READWRITE");
	for (const auto& entry : metadata.GetEntries())
		if (entry.Key.starts_with("Graph.") && entry.Key != "Graph.Id" &&
			entry.Key != "Graph.ReadOnly" && entry.Key != "Graph.ReadWrite")
			return Invalid(location, "GRAPH_ERROR_UNKNOWN_PROPERTY_GRAPH_METADATA_DETAIL: " + entry.Key);
	if (!property.CanRead() || (readWrite && !property.CanWrite()))
		return Invalid(location, "GRAPH_ERROR_PROPERTY_ACCESS_BINDING_DOES_NOT_SUPPORT_THE_REQUESTED_GRAPH_POLICY");
	const auto type = ReflectedPinType(property.GetValueCppType());
	if (!type) return Invalid(location, "GRAPH_ERROR_UNSUPPORTED_PROPERTY_TYPE_DETAIL: " + property.TypeName);

	GraphNodeDefinition node;
	std::string id;
	if (!ReadText(metadata, "Graph.Id", id) || id.empty())
		return Invalid(location, "GRAPH_ERROR_PROPERTY_EXPOSURE_REQUIRES_A_STABLE_GRAPH_ID");
	node.Domains = { EGraphDomain::Logic };
	node.DisplayName = property.Name;
	node.Category = "CATEGORY_REFLECTION/CATEGORY_REFLECTION_PROPERTIES";
	if (!ReadPresentation(metadata, node)) return Invalid(location, "GRAPH_ERROR_INVALID_DISPLAY_METADATA");
	const auto displayName = node.DisplayName;
	node.Type = id + ".Get";
	node.DisplayName = "NODE_REFLECTED_PROPERTY_GET: " + displayName;
	node.Reflection = { EGraphReflectionKind::PropertyGet, owner.QualifiedName, property.Name, {} };
	node.Pins = { TargetPin(owner.QualifiedName), { "result", Direction::Output, *type, {}, {}, "PIN_RESULT" } };
	auto result = updateExisting ? graph.RegisterOrUpdate(node) : graph.Register(node);
	if (!result.Succeeded()) { result.Message = WithDiagnosticLocation(location, result.Message); return result; }
	if (!readWrite) return {};
	node.Type = id + ".Set";
	node.DisplayName = "NODE_REFLECTED_PROPERTY_SET: " + displayName;
	node.Reflection.Kind = EGraphReflectionKind::PropertySet;
	node.Pins = { { "exec", Direction::Input, Type::Execution, {}, {}, "PIN_EXEC" }, TargetPin(owner.QualifiedName),
		{ "value", Direction::Input, *type, {}, {}, "PIN_VALUE" },
		{ "then", Direction::Output, Type::Execution, {}, {}, "PIN_THEN" } };
	result = updateExisting ? graph.RegisterOrUpdate(std::move(node)) : graph.Register(std::move(node));
	if (!result.Succeeded()) result.Message = WithDiagnosticLocation(location, result.Message);
	return result;
}

GraphDiagnostic RegisterObjectGetter(GraphRegistry& graph, const reflection::TypeInfo& owner, bool updateExisting)
{
	GraphNodeDefinition node;
	node.Type = "Object.Get." + owner.QualifiedName;
	node.Domains = { EGraphDomain::Logic };
	std::string displayName = owner.QualifiedName;
	if (!ReadText(owner.Metadata, "DisplayName", displayName, true))
		return Invalid(owner.QualifiedName, "GRAPH_ERROR_INVALID_DISPLAY_METADATA");
	if (displayName.empty()) displayName = owner.QualifiedName;
	node.DisplayName = "NODE_REFLECTED_OBJECT_GET: " + displayName;
	node.Category = "CATEGORY_REFLECTION/CATEGORY_REFLECTION_OBJECTS";
	node.Reflection = { EGraphReflectionKind::ObjectGet, owner.QualifiedName, {}, {} };
	node.Pins = {
		{ "entityId", Direction::Input, Type::Int, std::int64_t{ -1 }, {}, "PIN_ENTITY_ID" },
		{ "result", Direction::Output, Type::Object, {}, owner.QualifiedName, "PIN_RESULT" }
	};
	auto result = updateExisting ? graph.RegisterOrUpdate(std::move(node)) : graph.Register(std::move(node));
	if (!result.Succeeded()) result.Message = WithDiagnosticLocation(owner.QualifiedName, result.Message);
	return result;
}
}

namespace Engine
{
GraphDiagnostic RegisterReflectedGraphNodes(GraphRegistry& graph, const reflection::Registry& reflection, bool updateExisting)
{
	GraphRegistry candidate = graph;
	for (const auto& entry : reflection.GetFreeFunctions())
	{
		auto result = RegisterFunction(candidate, *entry.Function, {}, std::string(entry.QualifiedName), updateExisting);
		if (!result.Succeeded()) return result;
	}
	for (const auto* type : reflection.GetTypes())
	{
		if (HasGraphMetadata(type->Metadata))
			return Invalid(type->QualifiedName, "GRAPH_ERROR_GRAPH_ANNOTATIONS_BELONG_ON_FUNCTION_OR_PROPERTY_DECLARATIONS");
		bool needsObjectGetter = false;
		for (const auto& function : type->Functions)
		{
			if (!function.IsStaticMember && HasGraphMetadata(function.Metadata)) needsObjectGetter = true;
			auto result = RegisterFunction(candidate, function, type->QualifiedName, function.Name, updateExisting);
			if (!result.Succeeded()) return result;
		}
		for (const auto& property : type->Properties)
		{
			if (HasGraphMetadata(property.Metadata)) needsObjectGetter = true;
			auto result = RegisterProperty(candidate, *type, property, updateExisting);
			if (!result.Succeeded()) return result;
		}
		if (needsObjectGetter)
		{
			auto result = RegisterObjectGetter(candidate, *type, updateExisting);
			if (!result.Succeeded()) return result;
		}
	}
	graph = std::move(candidate);
	return {};
}
}
