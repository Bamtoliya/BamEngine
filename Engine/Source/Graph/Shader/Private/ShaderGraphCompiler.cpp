#include "ShaderGraphCompilerInternal.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace Engine::ShaderGraphInternal
{
	std::string FormatFloat(float value)
	{
		std::ostringstream literal;
		literal.exceptions(std::ios::badbit | std::ios::failbit);
		literal.imbue(std::locale::classic());
		literal << std::scientific << std::setprecision(std::numeric_limits<float>::max_digits10 - 1);
		literal << value << 'f';
		return literal.str();
	}

	std::string FormatFloat2(const std::array<float, 2>& value)
	{
		return "float2(" + FormatFloat(value[0]) + ", " + FormatFloat(value[1]) + ")";
	}

	std::string FormatFloat3(const std::array<float, 3>& value)
	{
		return "float3(" + FormatFloat(value[0]) + ", " + FormatFloat(value[1]) + ", " + FormatFloat(value[2]) + ")";
	}

	std::string FormatFloat4(const std::array<float, 4>& value)
	{
		return "float4(" + FormatFloat(value[0]) + ", " + FormatFloat(value[1]) + ", " +
			FormatFloat(value[2]) + ", " + FormatFloat(value[3]) + ")";
	}

	std::string SanitizeCustomMemberName(const std::string& rawName)
	{
		std::string out = "custom_";
		out.reserve(out.size() + rawName.size());
		for (unsigned char ch : rawName)
		{
			if (std::isalnum(ch) || ch == '_')
				out.push_back(static_cast<char>(ch));
			else
				out.push_back('_');
		}
		return out;
	}

	const char* HlslTypeForParameter(EMaterialParameterType type)
	{
		switch (type)
		{
		case EMaterialParameterType::Float: return "float";
		case EMaterialParameterType::Float2: return "float2";
		case EMaterialParameterType::Float3: return "float3";
		case EMaterialParameterType::Float4: return "float4";
		case EMaterialParameterType::Int: return "int";
		case EMaterialParameterType::Bool: return "uint";
		default: return "float";
		}
	}

	std::string BuildMaterialConstantsHlsl(const MaterialBufferLayout& layout)
	{
		std::ostringstream out;
		out << "// -- Material Constant Buffer (Space 3, b0 / RHI Slot 2) --\n";
		out << "struct MaterialConstants\n";
		out << "{\n";
		out << "uint   materialFlags;\n";
		out << "float  roughness;\n";
		out << "float  metallic;\n";
		out << "float  cavity;\n";
		out << "float4 baseColor;\n";
		out << "float3 emissiveColor;\n";
		out << "float  ao;\n";
		out << "float3 shadingParams;\n";
		out << "float  specularLevel;\n";

		uint32 cursor = sizeof(MaterialConstants);
		uint32 padIndex = 0;

		for (const auto& entry : layout.Entries)
		{
			// 명시적 4바이트 패딩 삽입으로 C++ 레이아웃 오프셋과 HLSL 실제 오프셋 100% 일치 보장
			while (cursor < entry.Offset)
			{
				out << "float  _pad" << padIndex++ << ";\n";
				cursor += 4u;
			}
			out << HlslTypeForParameter(entry.Type) << " " << SanitizeCustomMemberName(entry.Name) << ";\n";
			cursor = entry.Offset + entry.Size;
		}

		while (cursor < layout.TotalBufferSize)
		{
			out << "float  _pad" << padIndex++ << ";\n";
			cursor += 4u;
		}

		out << "};\n\n";
		out << "ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);\n";
		return out.str();
	}

	thread_local bool t_TerrainDomain = false;
	thread_local bool t_DecalDomain = false;
	thread_local bool t_PostProcessDomain = false;
	thread_local bool t_ForwardTransparentDomain = false;
	thread_local bool t_ParticleDomain = false;
	thread_local GraphNodeId t_AovPreviewNode = 0;
	thread_local std::vector<std::pair<std::string, std::string>>* t_HoistedLocals = nullptr;

	bool UsesWeatherOcclusion(const Graph& graph)
	{
		for (const auto& node : graph.GetNodes())
			if (node.Type == "Shader.WeatherOcclusion") return true;
		return false;
	}

	bool UsesWorldStamp(const Graph& graph)
	{
		for (const auto& node : graph.GetNodes())
			if (node.Type == "Shader.WorldStamp") return true;
		return false;
	}

	bool UsesLiquidSurface(const Graph& graph)
	{
		for (const auto& node : graph.GetNodes())
			if (node.Type == "Shader.LiquidSurface") return true;
		return false;
	}

	void InjectWeatherOcclusionInclude(const Graph& graph, std::string& source)
	{
		std::string includes;
		if (UsesWeatherOcclusion(graph))
			includes += "#include \"weatherOcclusion.hlsli\"\n";
		if (UsesWorldStamp(graph))
			includes += "#include \"worldStamp.hlsli\"\n";
		if (UsesLiquidSurface(graph))
			includes += "#include \"liquidSurfaceGraph.hlsli\"\n";
		if (includes.empty()) return;
		constexpr std::string_view anchor = "#include \"common.hlsli\"\n";
		if (const auto pos = source.find(anchor); pos != std::string::npos)
			source.insert(pos + anchor.size(), includes);
	}

	std::optional<EGraphPinType> CustomOutputType(const std::string& type)
	{
		if (type == "Shader.CustomOutputFloat") return EGraphPinType::Float;
		if (type == "Shader.CustomOutputFloat2") return EGraphPinType::Float2;
		if (type == "Shader.CustomOutputFloat3") return EGraphPinType::Float3;
		if (type == "Shader.CustomOutputFloat4") return EGraphPinType::Float4;
		return std::nullopt;
	}

	// Terrain.* 노드의 layer 상수(0~7). 범위 밖이면 -1.
	int TerrainLayerIndex(const GraphNode& node)
	{
		const auto value = node.InputValues.find("layer");
		if (value == node.InputValues.end()) return 0;
		const auto* layer = std::get_if<std::int64_t>(&value->second);
		return layer && *layer >= 0 && *layer < 8 ? static_cast<int>(*layer) : -1;
	}

	int GraphTextureSlot(const GraphNode& node)
	{
		const auto value = node.InputValues.find("slot");
		if (value == node.InputValues.end()) return 0;
		const auto* slot = std::get_if<std::int64_t>(&value->second);
		return slot && *slot >= 0 && *slot < GraphTextureSlotCount ? static_cast<int>(*slot) : -1;
	}

	// TextureSample 샘플 방식(0 Sample, 1 SampleLevel, 2 SampleGrad). 저장값이 없으면 0, 범위 밖이면 -1.
	int GraphTextureMode(const GraphNode& node)
	{
		const auto value = node.InputValues.find("mode");
		if (value == node.InputValues.end()) return 0;
		const auto* mode = std::get_if<std::int64_t>(&value->second);
		return mode && *mode >= 0 && *mode <= 2 ? static_cast<int>(*mode) : -1;
	}

	std::string GraphTextureName(int slot) { return slot == 0 ? "diffuseMap" : "graphTexture" + std::to_string(slot); }
	std::string GraphSamplerName(int slot) { return slot == 0 ? "materialSampler" : "graphSampler" + std::to_string(slot); }

	// 저장소 노드의 텍스처 슬롯 핀 값(0~7). 저장값이 없으면 스키마 기본값, 범위 밖이면 -1.
	int LibraryTextureSlot(const GraphNode& node, const ShaderNodeDefinition& definition, const std::string& key)
	{
		const GraphValue* value = nullptr;
		if (const auto stored = node.InputValues.find(key); stored != node.InputValues.end())
			value = &stored->second;
		else
			for (const auto& pin : definition.Node.Pins)
				if (pin.Key == key) value = &pin.DefaultValue;
		const auto* slot = value ? std::get_if<std::int64_t>(value) : nullptr;
		return slot && *slot >= 0 && *slot < GraphTextureSlotCount ? static_cast<int>(*slot) : -1;
	}

	// 슬롯을 읽는 노드들이 원하는 HLSL 텍스처 형식. 2D 사용(TextureSample·2D 저장소 노드)이 섞이거나 형식이 둘 이상이면 "".
	std::string GraphSlotTextureType(const Graph& graph, int slot)
	{
		std::string type;
		const auto use = [&](const std::string& used) { if (type.empty()) type = used; else if (type != used) type = "-"; };
		for (const auto& node : graph.GetNodes())
		{
			if (node.Type == "Shader.TextureSample" && GraphTextureSlot(node) == slot) use("Texture2D");
			if (const auto* definition = ShaderNodeLibrary::Get().Find(node.Type))
				for (const auto& key : definition->TextureSlotPins)
					if (LibraryTextureSlot(node, *definition, key) == slot) use(definition->TextureType);
		}
		return type == "-" ? std::string{} : type;
	}

	// 장면 색(t0, s0, space3)과 G-Buffer 위치(t{positionRegister}, space3)를 읽는 그래프 헬퍼. ForwardTransparent·후처리 생성기가 쓴다.
	std::string SceneSamplingHlsl(int positionRegister)
	{
		return R"(// Pass Texture: 장면 색 (Space 3, t0 / RHI Slot 16)
Texture2D g_SceneColor : register(t0, space3);
SamplerState g_SceneColorSampler : register(s0, space3);

float4 SampleSceneColor(float2 uv, float2 baseScreenUV)
{
	bool isOffScreen = any(uv < 0.0f) || any(uv > 1.0f);
	float2 finalUV = isOffScreen ? baseScreenUV : uv;
	finalUV = clamp(finalUV, float2(0.0001f, 0.0001f), float2(0.9999f, 0.9999f));
	return g_SceneColor.Sample(g_SceneColorSampler, finalUV);
}

// Pass Texture: G-Buffer 깊이 (Space 3, D32_FLOAT). 하늘은 1.0이다.
Texture2D<float> g_SceneDepth : register(t)" + std::to_string(positionRegister) + R"(, space3);

float3 ReconstructGraphWorldPos(float2 uv, float ndcDepth)
{
	const float4 clipPos = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, ndcDepth, 1.0f);
	const float4 worldH = mul(commonData.InvViewProjection, clipPos);
	return worldH.xyz / max(abs(worldH.w), 1e-6f);
}

// 불투명 장면의 선형 뷰 깊이(m). 하늘은 아주 먼 값이다.
float GraphSceneDepth(float2 uv)
{
	float width, height;
	g_SceneDepth.GetDimensions(width, height);
	const int2 pixel = int2(saturate(uv) * float2(max(width - 1.0f, 0.0f), max(height - 1.0f, 0.0f)) + 0.5f);
	const float ndcDepth = g_SceneDepth.Load(int3(pixel, 0));
	if (ndcDepth >= 0.99999f) return 1.0e6f;
	const float4 clipPos = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, ndcDepth, 1.0f);
	const float4 viewH = mul(commonData.InvProjection, clipPos);
	return viewH.z / max(abs(viewH.w), 1e-6f);
}
)";
	}

	void ReplaceAll(std::string& text, const std::string& from, const std::string& to)
	{
		for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
			text.replace(at, from.size(), to);
	}

	// 그래프가 선언하는 텍스처 슬롯(TextureSample 슬롯, 저장소 노드의 슬롯 핀). 슬롯 k는 graphSamplerK(s_k)도 차지한다.
	std::array<bool, GraphTextureSlotCount> GraphTextureSlotsInUse(const Graph& graph)
	{
		std::array<bool, GraphTextureSlotCount> slots{};
		for (const auto& node : graph.GetNodes())
		{
			if (const auto* definition = ShaderNodeLibrary::Get().Find(node.Type))
				for (const auto& key : definition->TextureSlotPins)
					if (const int slot = LibraryTextureSlot(node, *definition, key); slot >= 0) slots[slot] = true;
			if (node.Type != "Shader.TextureSample") continue;
			if (const int slot = GraphTextureSlot(node); slot >= 0) slots[slot] = true;
		}
		return slots;
	}

	// Shader.Sampler 노드 설정. 저장값이 없으면 스키마 기본값(GraphRegistry: filter 1, wrap 0, maxAnisotropy 8)을 쓴다. 범위 밖이면 nullopt.
	std::optional<SamplerDesc> GraphSamplerDesc(const GraphNode& node)
	{
		const auto read = [&](const char* key, std::int64_t fallback, std::int64_t minimum, std::int64_t maximum) -> std::optional<std::int64_t>
		{
			const auto value = node.InputValues.find(key);
			if (value == node.InputValues.end()) return fallback;
			const auto* number = std::get_if<std::int64_t>(&value->second);
			if (!number || *number < minimum || *number > maximum) return std::nullopt;
			return *number;
		};
		const auto filter = read("filter", 1, 0, 2);
		const auto wrapU = read("wrapU", 0, 0, 4);
		const auto wrapV = read("wrapV", 0, 0, 4);
		const auto anisotropy = read("maxAnisotropy", 8, 1, 16);
		if (!filter || !wrapU || !wrapV || !anisotropy) return std::nullopt;

		SamplerDesc desc;
		desc.MinFilter = desc.MagFilter = desc.MipFilter = static_cast<ESamplerFilter>(*filter);
		desc.AddressU = static_cast<ESamplerAddressMode>(*wrapU);
		desc.AddressV = static_cast<ESamplerAddressMode>(*wrapV);
		desc.AddressW = ESamplerAddressMode::Wrap;
		desc.MaxAnisotropy = desc.MinFilter == ESamplerFilter::Anisotropic ? static_cast<uint32>(*anisotropy) : 1u;
		return desc;
	}

	std::string GraphNodeSamplerName(uint32 reg) { return "graphNodeSampler" + std::to_string(reg); }

	GraphSamplerPlan BuildGraphSamplerPlan(const Graph& graph)
	{
		GraphSamplerPlan plan;
		auto taken = GraphTextureSlotsInUse(graph);
		taken[0] = true;
		const auto links = graph.GetLinks();
		for (const auto& node : graph.GetNodes())
		{
			if (node.Type != "Shader.Sampler") continue;
			const bool used = std::any_of(links.begin(), links.end(), [&](const GraphLink& link)
			{
				const auto* target = link.From.Node == node.Id ? graph.FindNode(link.To.Node) : nullptr;
				return target && target->Type == "Shader.TextureSample" && link.To.Pin == "sampler";
			});
			if (!used) continue;

			const auto desc = GraphSamplerDesc(node);
			if (!desc)
			{
				if (!plan.InvalidNode) plan.InvalidNode = node.Id;
				continue;
			}
			const auto same = std::find_if(plan.Samplers.begin(), plan.Samplers.end(),
				[&](const MaterialSamplerDescriptor& sampler) { return sampler.Desc == *desc; });
			if (same != plan.Samplers.end())
			{
				plan.NodeRegisters.emplace_back(node.Id, same->Register);
				continue;
			}
			const auto free = std::find(taken.begin(), taken.end(), false);
			if (free == taken.end())
			{
				if (!plan.OverflowNode) plan.OverflowNode = node.Id;
				continue;
			}
			*free = true;
			const uint32 reg = static_cast<uint32>(free - taken.begin());
			plan.Samplers.push_back({ reg, *desc, node.Id });
			plan.NodeRegisters.emplace_back(node.Id, reg);
		}
		return plan;
	}

	// TextureSample.sampler에 연결된 Shader.Sampler 노드(없으면 0: 슬롯의 재질 샘플러)
	GraphNodeId LinkedSamplerNode(const Graph& graph, GraphNodeId textureSample)
	{
		for (const auto& link : graph.GetLinks())
			if (link.To.Node == textureSample && link.To.Pin == "sampler") return link.From.Node;
		return 0;
	}

	// 식이 슬롯 0(diffuseMap)을 직접 샘플하는지. 그러면 머티리얼 기본 diffuse 곱을 생략한다.
	bool SamplesGraphTexture0(const std::string& expression)
	{
		for (const char* call : { "SampleGraphTexture0(", "SampleGraphTextureLevel0(", "SampleGraphTextureGrad0(",
			"SampleGraphTexture0S(", "SampleGraphTextureLevel0S(", "SampleGraphTextureGrad0S(" })
			if (expression.find(call) != std::string::npos) return true;
		return false;
	}

	std::string BuildGraphTextureHlsl(const Graph& graph, bool declareDiffuse)
	{
		std::array<bool, GraphTextureSlotCount> slots{};
		std::array<bool, GraphTextureSlotCount> normalSlots{};
		std::array<unsigned, GraphTextureSlotCount> modes{}; // 슬롯별로 쓰인 샘플 방식(1 << mode). 방식 0 함수는 늘 넣는다.
		std::array<unsigned, GraphTextureSlotCount> samplerModes{}; // Shader.Sampler를 연결한 샘플의 방식(샘플러를 인자로 받는 함수)
		const auto links = graph.GetLinks();
		for (const auto& node : graph.GetNodes())
		{
			// 저장소 노드가 텍스처 슬롯을 직접 읽으면(예: ParallaxUV 높이) 그 슬롯 텍스처를 선언한다.
			if (const auto* definition = ShaderNodeLibrary::Get().Find(node.Type))
				for (const auto& key : definition->TextureSlotPins)
					if (const int slot = LibraryTextureSlot(node, *definition, key); slot >= 0) slots[slot] = true;
			if (node.Type != "Shader.TextureSample") continue;
			const int slot = GraphTextureSlot(node);
			if (slot < 0) continue;
			slots[slot] = true;
			const int mode = GraphTextureMode(node);
			if (LinkedSamplerNode(graph, node.Id) != 0)
				samplerModes[slot] |= 1u << std::max(mode, 0);
			else if (mode > 0)
				modes[slot] |= 1u << mode;
			normalSlots[slot] |= std::any_of(links.begin(), links.end(), [&](const GraphLink& link)
			{
				return link.From.Node == node.Id && link.From.Pin == "normal";
			});
		}

		std::ostringstream out;
		if (std::any_of(normalSlots.begin(), normalSlots.end(), [](bool used) { return used; }))
			out << "#include \"shading_flags.hlsli\"\n#include \"normalMapDecode.hlsli\"\n";
		if (declareDiffuse || slots[0]) out << DiffuseTextureDeclaration;
		for (const auto& sampler : BuildGraphSamplerPlan(graph).Samplers)
			out << "SamplerState " << GraphNodeSamplerName(sampler.Register) << " : register(s" << sampler.Register << ", space1);\n";
		for (int slot = 0; slot < GraphTextureSlotCount; ++slot)
		{
			if (!slots[slot]) continue;
			const auto texture = GraphTextureName(slot);
			const auto sampler = GraphSamplerName(slot);
			// 충돌한 슬롯은 2D로 선언한다(큐브·3D 노드가 쓰이면 식 해석에서 오류가 난다).
			const std::string slotType = slot == 0 ? "Texture2D" : GraphSlotTextureType(graph, slot);
			const bool is2D = slotType.empty() || slotType == "Texture2D";
			if (slot != 0)
			{
				out << (is2D ? "Texture2D" : slotType) << " " << texture << " : register(t" << slot << ", space1);\n";
				out << "SamplerState " << sampler << " : register(s" << slot << ", space1);\n";
			}
			if (!is2D) continue; // SampleGraphTexture 함수는 float2 UV 샘플이다
			// 방식별 함수 이름 접미사·매개변수·샘플 호출. 방식 0의 출력은 방식 추가 전과 같다.
			// Shader.Sampler를 연결한 샘플은 이름 끝에 S를 붙이고 샘플러를 첫 인자로 받는 함수를 쓴다.
			const auto emit = [&](const char* suffix, const char* tail, const std::string& params, const std::string& call)
			{
				out << "float4 SampleGraphTexture" << suffix << slot << tail << "(" << params << ")\n{\n"
					<< "\tif ((gMaterial.materialFlags & " << MaterialTextureFlag(static_cast<uint32>(slot)) << "u) == 0u) return float4(1, 1, 1, 1);\n"
					<< "\treturn " << texture << call << ";\n}\n";
				if (normalSlots[slot])
				{
					out << "float3 SampleGraphTextureNormal" << suffix << slot << tail << "(" << params << ")\n{\n"
						<< "\tif ((gMaterial.materialFlags & " << MaterialTextureFlag(static_cast<uint32>(slot)) << "u) == 0u) return float3(0, 0, 1);\n"
						<< "\treturn DecodeTangentNormal(" << texture << call << ".xyz, "
						<< "IsBC5MaterialTexture(gMaterial.materialFlags, " << slot << "u));\n}\n";
				}
			};
			const struct { const char* Suffix; const char* Params; const char* Call; } variants[] = {
				{ "", "float2 uv", ".Sample({s}, uv)" },
				{ "Level", "float2 uv, float lod", ".SampleLevel({s}, uv, lod)" },
				{ "Grad", "float2 uv, float2 uvDx, float2 uvDy", ".SampleGrad({s}, uv, uvDx, uvDy)" } };
			for (unsigned mode = 0; mode < 3; ++mode)
			{
				const auto& variant = variants[mode];
				std::string call = variant.Call;
				if (mode == 0 || (modes[slot] & (1u << mode)) != 0)
				{
					std::string slotCall = call;
					ReplaceAll(slotCall, "{s}", sampler);
					emit(variant.Suffix, "", variant.Params, slotCall);
				}
				if ((samplerModes[slot] & (1u << mode)) != 0)
				{
					ReplaceAll(call, "{s}", "s");
					emit(variant.Suffix, "S", std::string("SamplerState s, ") + variant.Params, call);
				}
			}
		}
		return out.str();
	}

	// 그래프에 있는 저장소 노드의 #include와 함수 정의. 타입 이름 순으로 한 번씩 넣는다. 정점 단계에는 픽셀 전용 노드를 넣지 않는다.
	std::string BuildGraphNodeHlsl(const Graph& graph, EShaderStage stage)
	{
		std::vector<std::string> types;
		for (const auto& node : graph.GetNodes())
			if (std::find(types.begin(), types.end(), node.Type) == types.end()) types.push_back(node.Type);
		std::sort(types.begin(), types.end());

		std::string includes;
		std::string functions;
		std::vector<std::string> included;
		for (const auto& type : types)
		{
			const auto* definition = ShaderNodeLibrary::Get().Find(type);
			if (!definition || (definition->PixelOnly && stage == EShaderStage::Vertex)) continue;
			for (const auto& file : definition->Includes)
			{
				if (std::find(included.begin(), included.end(), file) != included.end()) continue;
				included.push_back(file);
				includes += "#include \"" + file + "\"\n";
			}
			if (!definition->Functions.empty()) functions += definition->Functions + "\n";
		}
		// 문서의 커스텀 HLSL 함수(G4): 노드가 있는 함수만 넣는다. 본문은 사용자가 쓴 그대로다.
		for (const auto& function : graph.GetCustomFunctions())
		{
			if (std::find(types.begin(), types.end(), Graph::CustomFunctionNodeType(function.Name)) == types.end()) continue;
			std::string parameters;
			for (const auto& input : function.Inputs)
				parameters += (parameters.empty() ? "" : ", ") + std::string(HlslTypeForPin(input.Type)) + " " + input.Name;
			functions += std::string(HlslTypeForPin(function.OutputType)) + " GraphCustom_" + function.Name + "(" + parameters + ")\n{\n" +
				function.Code + "\n}\n";
		}
		// Shader.ObjectBounds: 렌더러가 정적 메시 드로우마다 b0, space2에 묶는 메시 로컬 경계. 지형은 이 슬롯을 지형 상수로 쓴다.
		const bool usesObjectBounds = stage == EShaderStage::Pixel && !t_TerrainDomain && !t_DecalDomain && !t_PostProcessDomain && std::find(types.begin(), types.end(), "Shader.ObjectBounds") != types.end();
		const std::string objectBounds = usesObjectBounds
			? "cbuffer GraphObjectBounds : register(b0, space2) { float3 graphObjectBoundsMin; float graphObjectBoundsPad0; "
			  "float3 graphObjectBoundsMax; float graphObjectBoundsPad1; };\n"
			: "";
		return objectBounds + includes + functions;
	}

	std::string HoistedLocalsHlsl()
	{
		std::string out;
		if (t_HoistedLocals)
			for (const auto& [name, declaration] : *t_HoistedLocals) out += declaration;
		return out;
	}

	const char* HlslTypeForPin(EGraphPinType type)
	{
		switch (type)
		{
		case EGraphPinType::Bool: return "bool";
		case EGraphPinType::Int: return "int";
		case EGraphPinType::Float2: return "float2";
		case EGraphPinType::Float3: return "float3";
		case EGraphPinType::Float4: return "float4";
		default: return "float";
		}
	}

	bool HasInputLink(const Graph& graph, GraphNodeId nodeId, const std::string& pinName)
	{
		const auto links = graph.GetLinks();
		return std::any_of(links.begin(), links.end(), [&](const GraphLink& link)
		{
			return link.To.Node == nodeId && link.To.Pin == pinName;
		});
	}

	std::string BuildNormalCalculationHlsl(const std::string& normalExpr, bool hasNormalLink)
	{
		if (!hasNormalLink)
			return "float3 N = normalize(input.Normal);";

		return "float3 baseN = normalize(input.Normal);\n"
			"float3 tangentSpaceNormal = normalize(" + normalExpr + ");\n"
			"float3 orthoT = input.Tangent - dot(input.Tangent, baseN) * baseN;\n"
			"float3 T = dot(orthoT, orthoT) > 1e-6f ? normalize(orthoT) : float3(1.0f, 0.0f, 0.0f);\n"
			"float3 B = cross(baseN, T);\n"
			"float3x3 TBN = float3x3(T, B, baseN);\n"
			"float3 N = normalize(mul(tangentSpaceNormal, TBN));";
	}

	bool IsSupportedShaderNode(const std::string& type)
	{
		if (type.rfind("Variable.Get.", 0) == 0 && type.size() > 13)
			return true;
		if (type.rfind("Custom.", 0) == 0 && type.size() > 7)
			return true;
		// 서브그래프(G4c): 호출 노드는 생성 전에 펼친다. 입력·출력 노드는 서브그래프 문서를 단독으로 미리 볼 때 쓴다.
		if ((type.rfind("Subgraph.Input.", 0) == 0 && type.size() > 15) || type == Graph::SubgraphOutputNodeType ||
			(type.rfind("Subgraph.Call.", 0) == 0 && type.size() > 14))
			return true;
		if (ShaderNodeLibrary::Get().Find(type))
			return true;

		static const std::unordered_set<std::string> supported{
			"Shader.ColorOutput", "Shader.MaterialOutput", "Shader.SurfaceOutput", "Shader.VertexOutput", "Shader.DisplacementOutput",
			"Shader.CustomOutputFloat", "Shader.CustomOutputFloat2", "Shader.CustomOutputFloat3", "Shader.CustomOutputFloat4",
			"Shader.TextureSample", "Shader.Sampler",
			"Shader.ScreenUV", "Shader.SceneColor", "Shader.SceneDepth", "Shader.DepthFade", "Shader.ObjectPosition", "Shader.ObjectBounds",
			"Shader.ParticleColor", "Shader.ParticleAge", "Shader.ParticleRandom",
			"Shader.Weather", "Shader.WeatherOcclusion", "Shader.GlobalWind", "Shader.GlobalParam", "Shader.WorldStamp", "Shader.LiquidSurface",
			"Shader.TexCoord0", "Shader.TexCoord1",
			"Shader.StaticSwitchFloat", "Shader.StaticSwitchFloat2", "Shader.StaticSwitchFloat3", "Shader.StaticSwitchFloat4",
			"Shader.Time", "Shader.InstanceCustomData", "Shader.WorldPosition", "Shader.WorldNormal", "Shader.ViewDirection", "Shader.Fresnel",
			"Core.Float", "Core.Float2", "Core.Float3", "Core.Float4",
			"Core.Reroute.Bool", "Core.Reroute.Int", "Core.Reroute.Float", "Core.Reroute.Float2", "Core.Reroute.Float3", "Core.Reroute.Float4", "Core.Comment",
			"Math.AddFloat", "Math.SubtractFloat", "Math.MultiplyFloat", "Math.DivideFloat",
			"Math.LerpFloat", "Math.ClampFloat", "Math.SaturateFloat", "Math.PowFloat",
			"Math.AbsFloat", "Math.MinFloat", "Math.MaxFloat",
			"Math.SinFloat", "Math.CosFloat", "Math.StepFloat", "Math.SmoothStepFloat",
			"Math.AddFloat2", "Math.SubtractFloat2", "Math.MultiplyFloat2",
			"Math.DotFloat2", "Math.NormalizeFloat2", "Math.LerpFloat2",
			"Math.AddFloat3", "Math.SubtractFloat3", "Math.MultiplyFloat3", "Math.ScaleFloat3",
			"Math.DotFloat3", "Math.NormalizeFloat3", "Math.LerpFloat3",
			"Math.AddFloat4", "Math.SubtractFloat4", "Math.MultiplyFloat4", "Math.ScaleFloat4",
			"Math.DotFloat4", "Math.NormalizeFloat4", "Math.LerpFloat4",
			"Math.MakeFloat3", "Math.BreakFloat3",
			"Math.MakeFloat4", "Math.BreakFloat4",
			"Terrain.LayerWeight", "Terrain.LayerSample", "Terrain.LayerBlend", "Terrain.Slope", "Terrain.Height",
			"Terrain.CliffWeight", "Terrain.CliffSample"
		};
		return supported.contains(type);
	}

	// 출력 노드의 active 값(연결 불가 bool). 저장값이 없으면 켜진 것으로 본다(기존 그래프 호환).
	bool IsActiveOutput(const GraphNode& node)
	{
		const auto value = node.InputValues.find("active");
		const auto* active = value == node.InputValues.end() ? nullptr : std::get_if<bool>(&value->second);
		return !active || *active;
	}

	// 출력 노드의 target 값(연결 불가 Int, EShaderOutputTarget). 저장값이 없으면 All이다(기존 그래프 호환).
	std::int64_t OutputTarget(const GraphNode& node)
	{
		const auto value = node.InputValues.find("target");
		const auto* target = value == node.InputValues.end() ? nullptr : std::get_if<std::int64_t>(&value->second);
		return target ? *target : 0;
	}

	// pass: 출력을 고를 패스. 그 패스 대상의 활성 출력을 먼저, 없으면 All 대상의 활성 출력을 쓴다(O3).
	GraphDiagnostic ValidateShaderGraph(const Graph& graph, const GraphRegistry& registry, ShaderOutputs& outOutputs,
		EShaderOutputTarget pass)
	{
		outOutputs = {};
		if (graph.GetDomain() != EGraphDomain::Shader)
			return { EGraphError::UnsupportedDomain, 0, {}, 0, "GRAPH_ERROR_SHADER_DOMAIN_REQUIRED" };

		const auto diagnostics = graph.Validate(registry);
		if (!diagnostics.empty()) return diagnostics.front();

		struct OutputKind { const char* Type; const GraphNode** Slot; const GraphNode* Active[4] = {}; int Eligible = 0; const GraphNode* LastEligible = nullptr; };
		const auto passIndex = static_cast<std::int64_t>(pass);
		OutputKind kinds[] = {
			{ "Shader.ColorOutput", &outOutputs.Color }, { "Shader.MaterialOutput", &outOutputs.Material },
			{ "Shader.SurfaceOutput", &outOutputs.Surface }, { "Shader.VertexOutput", &outOutputs.Vertex },
			{ "Shader.DisplacementOutput", &outOutputs.Displacement } };
		for (const auto& node : graph.GetNodes())
		{
			if (!IsSupportedShaderNode(node.Type))
				return { EGraphError::UnsupportedCompilation, node.Id, {}, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			for (auto& kind : kinds)
			{
				if (node.Type != kind.Type) continue;
				const auto target = OutputTarget(node);
				if (target < 0 || target > 3)
					return { EGraphError::InvalidDefault, node.Id, "target", 0, "GRAPH_ERROR_SHADER_OUTPUT_TARGET" };
				if (target == 0 || target == passIndex)
				{
					++kind.Eligible;
					kind.LastEligible = &node;
				}
				if (!IsActiveOutput(node)) continue;
				// 같은 대상에 활성 출력이 둘이면 패스와 무관하게 오류다(생성기마다 결과가 같도록).
				if (kind.Active[target])
					return { EGraphError::InvalidDocument, node.Id, "active", 0, "GRAPH_ERROR_SHADER_MULTIPLE_ACTIVE_OUTPUTS" };
				kind.Active[target] = &node;
			}
		}
		// Shader.Sampler 설정 범위와 레지스터 수(s0-s7)
		if (const auto plan = BuildGraphSamplerPlan(graph); plan.InvalidNode)
			return { EGraphError::InvalidDefault, plan.InvalidNode, {}, 0, "GRAPH_ERROR_SHADER_SAMPLER_SETTING" };
		else if (plan.OverflowNode)
			return { EGraphError::InvalidDocument, plan.OverflowNode, {}, 0, "GRAPH_ERROR_SHADER_SAMPLER_LIMIT" };

		// 이 패스가 쓸 수 있는 같은 용도의 출력이 하나뿐이면 active를 꺼도 그 노드를 쓴다.
		for (auto& kind : kinds)
		{
			*kind.Slot = kind.Active[passIndex] ? kind.Active[passIndex] : kind.Active[0];
			if (!*kind.Slot && kind.Eligible == 1) *kind.Slot = kind.LastEligible;
		}

		const auto& out = outOutputs;
		const bool anyMaterial = out.Material || out.Surface || out.Vertex || out.Displacement;
		if (!out.Color && !anyMaterial)
			return { EGraphError::InvalidDocument, 0, {}, 0, "GRAPH_ERROR_SHADER_SINGLE_OUTPUT" };
		// 색상 출력은 머티리얼 출력과 함께 쓸 수 없고, MaterialOutput은 같은 핀을 가진 Surface·Vertex 출력과 함께 쓸 수 없다.
		if (out.Color && anyMaterial)
			return { EGraphError::InvalidDocument, out.Color->Id, {}, 0, "GRAPH_ERROR_SHADER_OUTPUT_CONFLICT" };
		if (out.Material && ((out.Surface && OutputTarget(*out.Surface) == OutputTarget(*out.Material)) ||
			(out.Vertex && OutputTarget(*out.Vertex) == OutputTarget(*out.Material))))
			return { EGraphError::InvalidDocument, out.Material->Id, {}, 0, "GRAPH_ERROR_SHADER_OUTPUT_CONFLICT" };
		return {};
	}
}

using namespace Engine::ShaderGraphInternal;

MaterialBufferLayout ShaderGraphCompiler::BuildMaterialBufferLayout(const Graph& graph)
{
	MaterialBufferLayout layout;
	layout.TotalBufferSize = sizeof(MaterialConstants);
	uint32 cursor = sizeof(MaterialConstants);

	for (const auto& var : graph.GetVariables())
	{
		if (var.Static) continue; // 컴파일 시 상수
		EMaterialParameterType paramType = EMaterialParameterType::Float;
		uint32 size = 0;

		switch (var.Type)
		{
		case EGraphPinType::Float:  paramType = EMaterialParameterType::Float;  size = 4u;  break;
		case EGraphPinType::Float2: paramType = EMaterialParameterType::Float2; size = 8u;  break;
		case EGraphPinType::Float3: paramType = EMaterialParameterType::Float3; size = 12u; break;
		case EGraphPinType::Float4: paramType = EMaterialParameterType::Float4; size = 16u; break;
		case EGraphPinType::Int:    paramType = EMaterialParameterType::Int;    size = 4u;  break;
		case EGraphPinType::Bool:   paramType = EMaterialParameterType::Bool;   size = 4u;  break;
		default: continue;
		}

		// HLSL cbuffer 패킹 규칙: 4바이트 정렬 후 16바이트 경계를 넘치면 다음 16바이트 경계로 점프
		uint32 offset = (cursor + 3u) & ~3u;
		if ((offset / 16u) != ((offset + size - 1u) / 16u))
			offset = (offset + 15u) & ~15u;

		layout.Entries.push_back({ var.Name, paramType, offset, size });
		cursor = offset + size;
	}

	layout.TotalBufferSize = (cursor + 15u) & ~15u;
	return layout;
}

std::vector<MaterialSamplerDescriptor> ShaderGraphCompiler::CollectSamplerDescriptors(const Graph& graph)
{
	if (graph.HasSubgraphCalls())
	{
		// 펼칠 수 없으면 생성기가 같은 오류를 알린다.
		Graph expanded(EGraphDomain::Shader);
		return graph.ExpandSubgraphs(expanded).Succeeded() ? CollectSamplerDescriptors(expanded) : std::vector<MaterialSamplerDescriptor>{};
	}
	return BuildGraphSamplerPlan(graph).Samplers;
}

std::vector<MaterialTextureDescriptor> ShaderGraphCompiler::CollectTextureDescriptors(const Graph& graph)
{
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		return graph.ExpandSubgraphs(expanded).Succeeded() ? CollectTextureDescriptors(expanded) : std::vector<MaterialTextureDescriptor>{};
	}
	std::vector<MaterialTextureDescriptor> descriptors;

	for (const auto& node : graph.GetNodes())
	{
		if (node.Type != "Shader.TextureSample") continue;

		const int slot = GraphTextureSlot(node);
		if (slot < 0 || slot >= GraphTextureSlotCount) continue;

		const uint32 uSlot = static_cast<uint32>(slot);

		std::string name;
		const auto itName = node.InputValues.find("name");
		if (itName != node.InputValues.end())
		{
			if (const auto* s = std::get_if<std::string>(&itName->second); s && !s->empty())
				name = *s;
		}
		if (name.empty())
		{
			const auto itSlotName = node.InputValues.find("slotName");
			if (itSlotName != node.InputValues.end())
			{
				if (const auto* s = std::get_if<std::string>(&itSlotName->second); s && !s->empty())
					name = *s;
			}
		}
		if (name.empty())
		{
			name = (uSlot == 0) ? "diffuseMap" : ("graphTexture" + std::to_string(uSlot));
		}

		std::string defaultTextureUri;
		const auto itDefaultTex = node.InputValues.find("defaultTexture");
		if (itDefaultTex != node.InputValues.end())
		{
			if (const auto* s = std::get_if<std::string>(&itDefaultTex->second); s && !s->empty())
				defaultTextureUri = *s;
		}

		auto existing = std::find_if(descriptors.begin(), descriptors.end(),
			[uSlot](const MaterialTextureDescriptor& d) { return d.Slot == uSlot; });

		if (existing != descriptors.end())
		{
			const std::string defaultName = (uSlot == 0) ? "diffuseMap" : ("graphTexture" + std::to_string(uSlot));
			if (existing->Name == defaultName && name != defaultName)
			{
				existing->Name = name;
				existing->NodeId = node.Id;
			}
			if (existing->DefaultTextureUri.empty() && !defaultTextureUri.empty())
				existing->DefaultTextureUri = defaultTextureUri;
		}
		else
		{
			descriptors.push_back({ uSlot, name, node.Id, defaultTextureUri });
		}
	}

	// 저장소 노드가 직접 읽는 슬롯(예: ParallaxUV 높이)도 바인딩 목록에 올린다. 이름은 텍스처 샘플 노드가 정한 것을 우선한다.
	for (const auto& node : graph.GetNodes())
	{
		const auto* definition = ShaderNodeLibrary::Get().Find(node.Type);
		if (!definition) continue;
		for (const auto& key : definition->TextureSlotPins)
		{
			const int slot = LibraryTextureSlot(node, *definition, key);
			if (slot < 0) continue;
			const uint32 uSlot = static_cast<uint32>(slot);
			if (std::none_of(descriptors.begin(), descriptors.end(), [uSlot](const MaterialTextureDescriptor& d) { return d.Slot == uSlot; }))
				descriptors.push_back({ uSlot, GraphTextureName(slot), node.Id });
		}
	}

	std::sort(descriptors.begin(), descriptors.end(),
		[](const MaterialTextureDescriptor& a, const MaterialTextureDescriptor& b)
		{
			return a.Slot < b.Slot;
		});

	return descriptors;
}

std::vector<MaterialTextureDescriptor> ShaderGraphCompiler::CollectTextureParameters(const Graph& graph)
{
	return CollectTextureDescriptors(graph);
}

bool ShaderGraphCompiler::HasWorldPositionOffset(const Graph& graph)
{
	// 레지스트리 없이 부르는 빠른 판정: 활성인 정점 출력(MaterialOutput·VertexOutput) 중 하나라도 WPO가 연결돼 있는지.
	for (const auto& node : graph.GetNodes())
	{
		if ((node.Type == "Shader.MaterialOutput" || node.Type == "Shader.VertexOutput") && IsActiveOutput(node) &&
			HasInputLink(graph, node.Id, "worldPositionOffset"))
			return true;
	}
	return false;
}

bool ShaderGraphCompiler::SupportsNode(const std::string& type)
{
	return IsSupportedShaderNode(type);
}

bool ShaderGraphCompiler::IsTextureSlotPin(const std::string& type, const std::string& pin)
{
	if (type == "Shader.TextureSample") return pin == "slot";
	const auto* definition = ShaderNodeLibrary::Get().Find(type);
	return definition && std::find(definition->TextureSlotPins.begin(), definition->TextureSlotPins.end(), pin) != definition->TextureSlotPins.end();
}

bool ShaderGraphCompiler::IsCustomOutputNode(const std::string& type)
{
	return CustomOutputType(type).has_value();
}

bool ShaderGraphCompiler::HasShadowVertexMismatch(const Graph& graph, const GraphRegistry& registry, EShaderOutputTarget pass)
{
	// 패스가 고른 출력의 worldPositionOffset에 연결된 핀. 연결이 없거나 그 패스의 출력이 없으면 빈 참조다.
	const auto wpoSource = [&](EShaderOutputTarget target)
	{
		ShaderOutputs outputs;
		if (!ValidateShaderGraph(graph, registry, outputs, target).Succeeded()) return GraphPinReference{};
		const auto* owner = outputs.Owner(registry, "worldPositionOffset");
		const auto links = graph.GetLinks();
		const auto link = owner ? std::find_if(links.begin(), links.end(),
			[&](const GraphLink& item) { return item.To == GraphPinReference{ owner->Id, "worldPositionOffset" }; }) : links.end();
		return link == links.end() ? GraphPinReference{} : link->From;
	};
	return wpoSource(EShaderOutputTarget::ShadowDepth) != wpoSource(pass);
}

GraphDiagnostic ShaderGraphCompiler::BuildDefaultTerrainGraph(const GraphRegistry& registry, Graph& outGraph)
{
	Graph graph(EGraphDomain::Shader);
	GraphDiagnostic failure;
	const auto add = [&](const char* type, float x, float y) -> GraphNodeId
		{
			if (!failure.Succeeded()) return 0;
			const auto result = graph.AddNode(registry, type);
			if (!result.Succeeded()) { failure = result; return 0; }
			(void)graph.SetNodePosition(result.Node, x, y);
			return result.Node;
		};
	const auto connect = [&](GraphNodeId from, const char* fromPin, GraphNodeId to, const char* toPin)
		{
			if (!failure.Succeeded()) return;
			if (auto result = graph.Connect(registry, { from, fromPin }, { to, toPin }); !result.Succeeded()) failure = result;
		};
	const auto set = [&](GraphNodeId node, const char* pin, GraphValue value)
		{
			if (!failure.Succeeded()) return;
			if (auto result = graph.SetInputValue(registry, { node, pin }, std::move(value)); !result.Succeeded()) failure = result;
		};
	const auto constant = [&](float value, float x, float y)
		{
			const auto node = add("Core.Float", x, y);
			set(node, "value", value);
			return node;
		};

	const auto output = add("Shader.MaterialOutput", 900.0f, 250.0f);

	// 절벽 가중치와 절벽 레이어는 랜드스케이프/지형 상수(terrainObject.TerrainShadingExtra)에서 읽는다(R4-1).
	const auto cliff = add("Terrain.CliffWeight", 200.0f, 420.0f);

	// 색 = lerp(칠한 레이어 합성, 절벽 레이어, 절벽 가중치)
	const auto blend = add("Terrain.LayerBlend", 200.0f, 100.0f);
	const auto rock = add("Terrain.CliffSample", 200.0f, 230.0f);
	const auto color = add("Math.LerpFloat4", 620.0f, 150.0f);
	connect(blend, "rgba", color, "a");
	connect(rock, "rgba", color, "b");
	connect(cliff, "weight", color, "t");
	connect(color, "result", output, "baseColor");

	// 거칠기 = lerp(0.85, 0.65, 절벽 가중치)
	const auto roughness = add("Math.LerpFloat", 620.0f, 420.0f);
	set(roughness, "a", 0.85f);
	set(roughness, "b", 0.65f);
	connect(cliff, "weight", roughness, "t");
	connect(roughness, "result", output, "roughness");

	// 연결하지 않은 핀은 머티리얼 상수를 읽으므로 terrainPS와 같은 값을 상수로 넣는다.
	connect(constant(0.0f, 620.0f, 560.0f), "result", output, "metallic");
	connect(constant(0.5f, 620.0f, 620.0f), "result", output, "cavity");
	connect(constant(1.0f, 620.0f, 680.0f), "result", output, "ao");

	if (!failure.Succeeded()) return failure;
	outGraph = std::move(graph);
	return {};
}
