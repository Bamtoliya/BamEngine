#include "ShaderNodeLibrary.h"

#include <algorithm>
#include <functional>

namespace Engine
{

namespace
{
	GraphDiagnostic InvalidDefinition(const std::string& type, const std::string& key)
	{
		return { EGraphError::InvalidDefinition, 0, key, 0, "GRAPH_ERROR_SHADER_NODE_DEFINITION_DETAIL: " + type };
	}

	const GraphPin* FindPin(const GraphNodeDefinition& node, const std::string& key, EGraphPinDirection direction)
	{
		const auto pin = std::find_if(node.Pins.begin(), node.Pins.end(),
			[&](const GraphPin& item) { return item.Key == key && item.Direction == direction; });
		return pin == node.Pins.end() ? nullptr : &*pin;
	}

	// 스키마가 있는 정의의 자리표시·슬롯 핀·기본 식이 모두 실제 입력 핀을 가리키는지 검사한다.
	GraphDiagnostic ValidateTemplates(const ShaderNodeDefinition& definition)
	{
		const auto& node = definition.Node;
		const auto& type = node.Type;
		if (std::find(node.Domains.begin(), node.Domains.end(), EGraphDomain::Shader) == node.Domains.end())
			return InvalidDefinition(type, {});
		const auto isSlotPin = [&](const std::string& key)
		{
			return std::find(definition.TextureSlotPins.begin(), definition.TextureSlotPins.end(), key) != definition.TextureSlotPins.end();
		};
		for (const auto& key : definition.TextureSlotPins)
		{
			const auto* pin = FindPin(node, key, EGraphPinDirection::Input);
			if (!pin || pin->Type != EGraphPinType::Int || !pin->LiteralOnly) return InvalidDefinition(type, key);
		}
		for (const auto& [key, expression] : definition.DefaultExpressions)
			if (!FindPin(node, key, EGraphPinDirection::Input) || expression.empty()) return InvalidDefinition(type, key);

		for (const auto& [pinKey, expression] : definition.Outputs)
		{
			if (!FindPin(node, pinKey, EGraphPinDirection::Output) || expression.empty()) return InvalidDefinition(type, pinKey);
			for (std::size_t open = expression.find('{'); open != std::string::npos; open = expression.find('{', open + 1))
			{
				const std::size_t close = expression.find('}', open);
				if (close == std::string::npos) return InvalidDefinition(type, pinKey);
				const std::string token = expression.substr(open + 1, close - open - 1);
				const std::size_t dot = token.find('.');
				const std::string key = token.substr(0, dot);
				if (!FindPin(node, key, EGraphPinDirection::Input)) return InvalidDefinition(type, token);
				if (dot == std::string::npos) continue;
				const std::string suffix = token.substr(dot + 1);
				if (!isSlotPin(key) || (suffix != "texture" && suffix != "sampler" && suffix != "bound" && suffix != "index"))
					return InvalidDefinition(type, token);
			}
		}
		return {};
	}

	// 비주얼 스크립트와 공용인 순수 노드의 HLSL 식. 스키마는 GraphRegistry 기본 등록에 있고 결과 핀은 "result" 하나다.
	// 불은 머티리얼 매개변수(uint)도 받으므로 bool()로 바꿔 쓴다. CPU 실행은 잘못된 입력(0으로 나누기, 음수 제곱근 등)에서 오류로 멈추지만
	// 셰이더는 HLSL 규칙대로 NaN·무한대·정의되지 않은 정수 값을 낸다.
	void RegisterBuiltinExpressions(const std::function<void(ShaderNodeDefinition)>& add)
	{
		const std::pair<const char*, const char*> expressions[] = {
			{ "Core.Bool", "{value}" }, { "Core.Int", "{value}" },
			{ "Logic.And", "bool({a}) && bool({b})" }, { "Logic.Or", "bool({a}) || bool({b})" },
			{ "Logic.Xor", "bool({a}) != bool({b})" }, { "Logic.Not", "!bool({value})" },
			{ "Logic.SelectFloat", "bool({condition}) ? {true} : {false}" },
			{ "Math.GreaterFloat", "{a} > {b}" }, { "Math.LessFloat", "{a} < {b}" },
			{ "Math.GreaterOrEqualFloat", "{a} >= {b}" }, { "Math.LessOrEqualFloat", "{a} <= {b}" },
			{ "Math.EqualFloat", "{a} == {b}" }, { "Math.NotEqualFloat", "{a} != {b}" },
			{ "Math.NearlyEqualFloat", "abs({a} - {b}) <= {tolerance}" },
			{ "Math.NegateFloat", "-{value}" }, { "Math.SqrtFloat", "sqrt({value})" }, { "Math.ExpFloat", "exp({value})" },
			{ "Math.LogFloat", "log({value})" }, { "Math.Log2Float", "log2({value})" }, { "Math.FloorFloat", "floor({value})" },
			{ "Math.CeilFloat", "ceil({value})" }, { "Math.TruncFloat", "trunc({value})" }, { "Math.FractFloat", "frac({value})" },
			{ "Math.RoundFloat", "sign({value}) * floor(abs({value}) + 0.5f)" }, // std::round처럼 0.5는 0에서 멀어지는 쪽
			{ "Math.SignFloat", "float(sign({value}))" },
			{ "Math.TanFloat", "tan({value})" }, { "Math.AtanFloat", "atan({value})" }, { "Math.AsinFloat", "asin({value})" },
			{ "Math.AcosFloat", "acos({value})" }, { "Math.Atan2Float", "atan2({y}, {x})" },
			{ "Math.RadiansFloat", "radians({degrees})" }, { "Math.DegreesFloat", "degrees({radians})" },
			{ "Math.SinDeg", "sin(radians({deg}))" }, { "Math.CosDeg", "cos(radians({deg}))" },
			{ "Math.RemainderFloat", "fmod({a}, {b})" }, { "Math.PiFloat", "3.14159265f" },
			{ "Math.InverseLerpFloat", "({value} - {a}) / ({b} - {a})" },
			{ "Math.RemapFloat", "lerp({outMin}, {outMax}, ({value} - {inMin}) / ({inMax} - {inMin}))" },
			{ "Math.AddInt", "{a} + {b}" }, { "Math.SubtractInt", "{a} - {b}" }, { "Math.MultiplyInt", "{a} * {b}" },
			{ "Math.DivideInt", "{a} / {b}" }, { "Math.RemainderInt", "{a} % {b}" },
			{ "Math.MinInt", "min({a}, {b})" }, { "Math.MaxInt", "max({a}, {b})" },
			{ "Math.ClampInt", "clamp({value}, {minimum}, {maximum})" }, { "Math.NegateInt", "-{value}" },
			{ "Math.AbsInt", "abs({value})" }, { "Math.IntToFloat", "float({value})" }, { "Math.FloatToInt", "int({value})" },
			{ "Math.EqualInt", "{a} == {b}" }, { "Math.NotEqualInt", "{a} != {b}" }, { "Math.GreaterInt", "{a} > {b}" },
			{ "Math.LessInt", "{a} < {b}" }, { "Math.GreaterOrEqualInt", "{a} >= {b}" }, { "Math.LessOrEqualInt", "{a} <= {b}" },
			{ "Math.MakeFloat2", "float2({x}, {y})" }, { "Math.ScaleFloat2", "{value} * {scale}" },
			{ "Math.LengthFloat2", "length({value})" }, { "Math.LengthFloat3", "length({value})" },
			{ "Math.LengthFloat4", "length({value})" }, { "Math.DistanceFloat2", "distance({a}, {b})" },
			{ "Math.DistanceFloat3", "distance({a}, {b})" }, { "Math.DistanceFloat4", "distance({a}, {b})" },
			{ "Math.XFloat2", "{value}.x" }, { "Math.YFloat2", "{value}.y" },
			{ "Math.XFloat3", "{value}.x" }, { "Math.YFloat3", "{value}.y" }, { "Math.ZFloat3", "{value}.z" },
			{ "Math.XFloat4", "{value}.x" }, { "Math.YFloat4", "{value}.y" }, { "Math.ZFloat4", "{value}.z" },
			{ "Math.WFloat4", "{value}.w" }, { "Math.CrossFloat3", "cross({a}, {b})" },
		};
		for (const auto& [type, expression] : expressions)
		{
			ShaderNodeDefinition definition;
			definition.Node.Type = type;
			definition.Outputs = { { "result", expression } };
			add(std::move(definition));
		}
	}

	// 시차 차폐(POM): 높이 맵을 따라 시선 방향으로 UV를 옮긴다. 결과 UV를 TextureSample uv에 연결해 쓴다.
	// 반복문이 들어 있어 Hoist로 한 번만 계산한다. ddx·ddy를 쓰므로 픽셀 단계 전용.
	ShaderNodeDefinition ParallaxUVNode()
	{
		using Direction = EGraphPinDirection;
		using Type = EGraphPinType;
		ShaderNodeDefinition definition;
		definition.Node = { "Shader.ParallaxUV", { EGraphDomain::Shader }, {
			{ "heightSlot", Direction::Input, Type::Int, std::int64_t{ 4 }, {}, "PIN_HEIGHT_SLOT", true },
			{ "uv", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_TEXTURE_UV" },
			{ "depth", Direction::Input, Type::Float, 0.05f, {}, "PIN_PARALLAX_DEPTH" },
			{ "result", Direction::Output, Type::Float2, {}, {}, "PIN_UV" }
		}, "NODE_SHADER_PARALLAX_UV", "CATEGORY_TEXTURE" };
		definition.Outputs = { { "result", "GraphParallaxUV({heightSlot.bound}, {heightSlot.texture}, {heightSlot.sampler}, {uv}, {depth}, "
			"input.WorldPos, input.Normal, input.Tangent, commonData.CameraPos)" } };
		definition.DefaultExpressions = { { "uv", "input.TexCoord" } };
		definition.TextureSlotPins = { "heightSlot" };
		definition.Includes = { "parallaxOcclusion.hlsli" };
		definition.PixelOnly = true;
		definition.Hoist = true;
		return definition;
	}

	// G3 기본 노드. 함수 본문은 shaderGraphNodes.hlsli에 있다. input.* 를 읽는 노드는 픽셀 단계 전용이다.
	void RegisterLibraryNodes(const std::function<void(ShaderNodeDefinition)>& add)
	{
		using Direction = EGraphPinDirection;
		using Type = EGraphPinType;
		const std::array<float, 3> flatNormal{ 0.0f, 0.0f, 1.0f };
		const auto node = [&](GraphNodeDefinition schema, std::vector<std::pair<std::string, std::string>> outputs, bool pixelOnly,
			std::vector<std::pair<std::string, std::string>> defaults = {}, std::vector<std::string> slots = {},
			const char* include = "shaderGraphNodes.hlsli", const char* textureType = "Texture2D")
		{
			ShaderNodeDefinition definition;
			definition.TextureType = textureType;
			definition.Node = std::move(schema);
			definition.Outputs = std::move(outputs);
			definition.DefaultExpressions = std::move(defaults);
			definition.TextureSlotPins = std::move(slots);
			definition.Includes = { include };
			definition.PixelOnly = pixelOnly;
			add(std::move(definition));
		};

		// 입력
		node({ "Shader.VertexColor", { EGraphDomain::Shader }, {
			{ "color", Direction::Output, Type::Float4, {}, {}, "PIN_COLOR" }
		}, "NODE_SHADER_VERTEX_COLOR", "CATEGORY_SHADER" }, { { "color", "input.Color" } }, true);
		node({ "Shader.WorldTangent", { EGraphDomain::Shader }, {
			{ "tangent", Direction::Output, Type::Float3, {}, {}, "PIN_TANGENT" }
		}, "NODE_SHADER_WORLD_TANGENT", "CATEGORY_SHADER" }, { { "tangent", "GraphWorldTangent(input.Normal, input.Tangent)" } }, true);
		node({ "Shader.WorldBitangent", { EGraphDomain::Shader }, {
			{ "bitangent", Direction::Output, Type::Float3, {}, {}, "PIN_BITANGENT" }
		}, "NODE_SHADER_WORLD_BITANGENT", "CATEGORY_SHADER" }, { { "bitangent", "GraphWorldBitangent(input.Normal, input.Tangent)" } }, true);
		node({ "Shader.CameraPosition", { EGraphDomain::Shader }, {
			{ "position", Direction::Output, Type::Float3, {}, {}, "PIN_POSITION" }
		}, "NODE_SHADER_CAMERA_POSITION", "CATEGORY_SHADER" }, { { "position", "commonData.CameraPos" } }, false);
		// space: 0 월드 → 뷰, 1 뷰 → 월드(MaterialEditor::GetEnumPinLabelKeys와 같은 순서)
		node({ "Shader.TransformVector", { EGraphDomain::Shader }, {
			{ "value", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 0.0f }, {}, "PIN_VALUE" },
			{ "space", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_TRANSFORM_SPACE", true },
			{ "isPosition", Direction::Input, Type::Bool, false, {}, "PIN_IS_POSITION", true },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_RESULT" }
		}, "NODE_SHADER_TRANSFORM_VECTOR", "CATEGORY_SHADER" },
			{ { "result", "GraphTransformVector({value}, {space} == 0 ? commonData.View : commonData.InvView, bool({isPosition}))" } }, false);
		node({ "Shader.CameraDistance", { EGraphDomain::Shader }, {
			{ "distance", Direction::Output, Type::Float, {}, {}, "PIN_DISTANCE" }
		}, "NODE_SHADER_CAMERA_DISTANCE", "CATEGORY_SHADER" }, { { "distance", "distance(commonData.CameraPos, input.WorldPos)" } }, true);

		// 노멀(탄젠트 공간). 디테일 노멀은 TextureSample 두 개 + NormalBlend로 만든다.
		node({ "Shader.NormalStrength", { EGraphDomain::Shader }, {
			{ "normal", Direction::Input, Type::Float3, flatNormal, {}, "PIN_NORMAL" },
			{ "strength", Direction::Input, Type::Float, 1.0f, {}, "PIN_STRENGTH" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_NORMAL" }
		}, "NODE_SHADER_NORMAL_STRENGTH", "CATEGORY_NORMAL" }, { { "result", "GraphNormalStrength({normal}, {strength})" } }, false);
		node({ "Shader.NormalBlend", { EGraphDomain::Shader }, {
			{ "base", Direction::Input, Type::Float3, flatNormal, {}, "PIN_BASE" },
			{ "detail", Direction::Input, Type::Float3, flatNormal, {}, "PIN_DETAIL" },
			{ "result", Direction::Output, Type::Float3, {}, {}, "PIN_NORMAL" }
		}, "NODE_SHADER_NORMAL_BLEND", "CATEGORY_NORMAL" }, { { "result", "GraphBlendNormalsRNM({base}, {detail})" } }, false);

		// 트라이플래너: 월드 좌표 투영이라 UV가 없는 메시·바위·절벽에 쓴다. 샘플러는 슬롯의 재질 샘플러.
		node({ "Shader.TriplanarSample", { EGraphDomain::Shader }, {
			{ "slot", Direction::Input, Type::Int, std::int64_t{ 0 }, {}, "PIN_TEXTURE_SLOT", true },
			{ "tiling", Direction::Input, Type::Float, 1.0f, {}, "PIN_TILING" },
			{ "sharpness", Direction::Input, Type::Float, 4.0f, {}, "PIN_SHARPNESS" },
			{ "rgba", Direction::Output, Type::Float4, {}, {}, "PIN_RGBA" }
		}, "NODE_SHADER_TRIPLANAR_SAMPLE", "CATEGORY_TEXTURE" },
			{ { "rgba", "GraphTriplanarSample({slot.texture}, {slot.sampler}, {slot.bound}, input.WorldPos, input.Normal, {tiling}, {sharpness})" } },
			true, {}, { "slot" }, "shaderGraphTriplanar.hlsli");
		node({ "Shader.TriplanarNormal", { EGraphDomain::Shader }, {
			{ "slot", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_TEXTURE_SLOT", true },
			{ "tiling", Direction::Input, Type::Float, 1.0f, {}, "PIN_TILING" },
			{ "sharpness", Direction::Input, Type::Float, 4.0f, {}, "PIN_SHARPNESS" },
			{ "normal", Direction::Output, Type::Float3, {}, {}, "PIN_NORMAL" }
		}, "NODE_SHADER_TRIPLANAR_NORMAL", "CATEGORY_TEXTURE" },
			{ { "normal", "GraphTriplanarNormal({slot.texture}, {slot.sampler}, {slot.bound}, "
				"IsBC5MaterialTexture(gMaterial.materialFlags, {slot.index}u), input.WorldPos, input.Normal, input.Tangent, {tiling}, {sharpness})" } },
			true, {}, { "slot" }, "shaderGraphTriplanar.hlsli");

		// G10: 큐브·3D 텍스처 샘플. 슬롯을 TextureCube·Texture3D로 선언하므로 같은 슬롯을 2D 샘플과 함께 쓸 수 없다.
		node({ "Shader.TextureSampleCube", { EGraphDomain::Shader }, {
			{ "slot", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_TEXTURE_SLOT", true },
			{ "direction", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 1.0f, 0.0f }, {}, "PIN_DIRECTION" },
			{ "rgba", Direction::Output, Type::Float4, {}, {}, "PIN_RGBA" }
		}, "NODE_SHADER_TEXTURE_SAMPLE_CUBE", "CATEGORY_TEXTURE" },
			{ { "rgba", "GraphSampleCube({slot.texture}, {slot.sampler}, {slot.bound}, {direction})" } }, true,
			{ { "direction", "reflect(normalize(input.WorldPos - commonData.CameraPos), normalize(input.Normal))" } }, { "slot" },
			"shaderGraphNodes.hlsli", "TextureCube");
		node({ "Shader.TextureSample3D", { EGraphDomain::Shader }, {
			{ "slot", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_TEXTURE_SLOT", true },
			{ "uvw", Direction::Input, Type::Float3, std::array<float, 3>{ 0.0f, 0.0f, 0.0f }, {}, "PIN_UVW" },
			{ "rgba", Direction::Output, Type::Float4, {}, {}, "PIN_RGBA" }
		}, "NODE_SHADER_TEXTURE_SAMPLE_3D", "CATEGORY_TEXTURE" },
			{ { "rgba", "GraphSample3D({slot.texture}, {slot.sampler}, {slot.bound}, {uvw})" } }, true,
			{ { "uvw", "input.WorldPos" } }, { "slot" }, "shaderGraphNodes.hlsli", "Texture3D");
		node({ "Shader.TextureSampleArray", { EGraphDomain::Shader }, {
			{ "slot", Direction::Input, Type::Int, std::int64_t{ 1 }, {}, "PIN_TEXTURE_SLOT", true },
			{ "uv", Direction::Input, Type::Float2, std::array<float, 2>{ 0.0f, 0.0f }, {}, "PIN_UV" },
			{ "layer", Direction::Input, Type::Float, 0.0f, {}, "PIN_TEXTURE_LAYER" },
			{ "rgba", Direction::Output, Type::Float4, {}, {}, "PIN_RGBA" }
		}, "NODE_SHADER_TEXTURE_SAMPLE_ARRAY", "CATEGORY_TEXTURE" },
			{ { "rgba", "GraphSampleArray({slot.texture}, {slot.sampler}, {slot.bound}, {uv}, {layer})" } }, true,
			{ { "uv", "input.TexCoord" } }, { "slot" }, "shaderGraphNodes.hlsli", "Texture2DArray");

		// 절차적 노이즈(2D). uv를 연결하지 않으면 TexCoord0을 쓴다.
		const auto noise = [&](const char* type, const char* function, const char* display)
		{
			node({ type, { EGraphDomain::Shader }, {
				{ "uv", Direction::Input, Type::Float2, std::array<float, 2>{}, {}, "PIN_TEXTURE_UV" },
				{ "scale", Direction::Input, Type::Float, 10.0f, {}, "PIN_SCALE" },
				{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" }
			}, display, "CATEGORY_NOISE" }, { { "result", std::string(function) + "({uv} * {scale})" } }, true, { { "uv", "input.TexCoord" } });
		};
		noise("Shader.ValueNoise", "GraphValueNoise", "NODE_SHADER_VALUE_NOISE");
		noise("Shader.GradientNoise", "GraphGradientNoise", "NODE_SHADER_GRADIENT_NOISE");
		noise("Shader.CellularNoise", "GraphCellularNoise", "NODE_SHADER_CELLULAR_NOISE");

		// 높이 블렌드: weight는 b 쪽 비율이라 거칠기·노멀 등 다른 채널도 같은 비율로 섞을 수 있다.
		const char* weight = "GraphHeightBlendWeight({heightA}, {heightB}, {blend}, {contrast})";
		node({ "Shader.HeightBlend", { EGraphDomain::Shader }, {
			{ "a", Direction::Input, Type::Float4, std::array<float, 4>{ 0.0f, 0.0f, 0.0f, 1.0f }, {}, "PIN_A" },
			{ "b", Direction::Input, Type::Float4, std::array<float, 4>{ 1.0f, 1.0f, 1.0f, 1.0f }, {}, "PIN_B" },
			{ "heightA", Direction::Input, Type::Float, 0.5f, {}, "PIN_HEIGHT_A" },
			{ "heightB", Direction::Input, Type::Float, 0.5f, {}, "PIN_HEIGHT_B" },
			{ "blend", Direction::Input, Type::Float, 0.5f, {}, "PIN_BLEND" },
			{ "contrast", Direction::Input, Type::Float, 0.2f, {}, "PIN_CONTRAST" },
			{ "result", Direction::Output, Type::Float4, {}, {}, "PIN_RESULT" },
			{ "weight", Direction::Output, Type::Float, {}, {}, "PIN_WEIGHT" }
		}, "NODE_SHADER_HEIGHT_BLEND", "CATEGORY_TEXTURE" },
			{ { "result", std::string("lerp({a}, {b}, ") + weight + ")" }, { "weight", weight } }, false);
	}

	void RegisterBuiltinShaderNodes(const std::function<void(ShaderNodeDefinition)>& add)
	{
		RegisterBuiltinExpressions(add);
		add(ParallaxUVNode());
		RegisterLibraryNodes(add);
	}
}

ShaderNodeLibrary& ShaderNodeLibrary::Get()
{
	static ShaderNodeLibrary library;
	return library;
}

ShaderNodeLibrary::ShaderNodeLibrary()
{
	// 기본 노드 정의는 코드 상수라 실패하면 개발 중 오류다. 검사(ShaderGraphCheck)가 결과를 확인한다.
	RegisterBuiltinShaderNodes([this](ShaderNodeDefinition definition) { (void)Register(std::move(definition)); });
}

GraphDiagnostic ShaderNodeLibrary::Register(ShaderNodeDefinition definition)
{
	const std::string type = definition.Node.Type;
	if (type.empty() || definition.Outputs.empty()) return InvalidDefinition(type, {});
	if (!definition.Node.Pins.empty())
		if (auto result = ValidateTemplates(definition); !result.Succeeded()) return result;

	std::scoped_lock lock(m_Mutex);
	if (m_Definitions.contains(type))
		return { EGraphError::DuplicateType, 0, {}, 0, "GRAPH_ERROR_NODE_TYPE_IS_ALREADY_REGISTERED_DETAIL: " + type };
	m_Definitions.emplace(type, std::move(definition));
	m_Order.push_back(type);
	return {};
}

const ShaderNodeDefinition* ShaderNodeLibrary::Find(const std::string& type) const
{
	std::scoped_lock lock(m_Mutex);
	const auto found = m_Definitions.find(type);
	return found == m_Definitions.end() ? nullptr : &found->second;
}

GraphDiagnostic ShaderNodeLibrary::RegisterSchemas(GraphRegistry& registry) const
{
	std::scoped_lock lock(m_Mutex);
	for (const auto& type : m_Order)
	{
		const auto& definition = m_Definitions.at(type);
		if (definition.Node.Pins.empty()) continue;
		if (auto result = registry.Register(definition.Node); !result.Succeeded()) return result;
	}
	return {};
}

}
