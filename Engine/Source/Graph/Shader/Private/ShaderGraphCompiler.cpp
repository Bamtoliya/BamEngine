#include "ShaderGraphCompiler.h"
#include "GraphValue.h"
#include "ShaderNodeLibrary.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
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

	// 슬롯마다 샘플러 s<slot>을 선언하므로 재질 샘플러 표(s0~s7) 크기가 상한이다.
	constexpr int GraphTextureSlotCount = 8;
	constexpr std::string_view DiffuseTextureDeclaration =
		"Texture2D diffuseMap : register(t0, space1);\nSamplerState materialSampler : register(s0, space1);\n";

	// 지형 도메인 생성 중인지. Terrain.* 노드는 terrainPixel(TerrainBeginPixel 결과)을 읽으므로 그 생성기 밖에서는 컴파일하지 않는다.
	thread_local bool t_TerrainDomain = false;

	struct TerrainDomainScope
	{
		TerrainDomainScope() { t_TerrainDomain = true; }
		~TerrainDomainScope() { t_TerrainDomain = false; }
	};

	// ForwardTransparent 패스 생성 중인지. Shader.ScreenUV / Shader.SceneColor 노드는 SceneColorCopy 버퍼를 읽으므로 그 생성기 밖에서는 컴파일하지 않는다.
	// 데칼 도메인(G11): 픽셀 입력은 G-Buffer 표면에서 만들고 인스턴스 데이터가 없다.
	thread_local bool t_DecalDomain = false;

	struct DecalDomainScope
	{
		DecalDomainScope() { t_DecalDomain = true; }
		~DecalDomainScope() { t_DecalDomain = false; }
	};

	// 후처리 도메인(G11): 전체 화면 PS. 장면 색·G-Buffer를 읽고 인스턴스 데이터가 없다.
	thread_local bool t_PostProcessDomain = false;

	struct PostProcessDomainScope
	{
		PostProcessDomainScope() { t_PostProcessDomain = true; }
		~PostProcessDomainScope() { t_PostProcessDomain = false; }
	};

	thread_local bool t_ForwardTransparentDomain = false;

	struct ForwardTransparentScope
	{
		ForwardTransparentScope() { t_ForwardTransparentDomain = true; }
		~ForwardTransparentScope() { t_ForwardTransparentDomain = false; }
	};

	thread_local bool t_ParticleDomain = false;

	struct ParticleDomainScope
	{
		ParticleDomainScope() { t_ParticleDomain = true; }
		~ParticleDomainScope() { t_ParticleDomain = false; }
	};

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

	// AOV 미리보기 생성 중이면 그 커스텀 출력 노드(GenerateAovPreviewHlsl). 0이면 일반 생성이다.
	thread_local GraphNodeId t_AovPreviewNode = 0;

	struct AovPreviewScope
	{
		explicit AovPreviewScope(GraphNodeId node) { t_AovPreviewNode = node; }
		~AovPreviewScope() { t_AovPreviewNode = 0; }
	};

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

	// TextureSample에 연결된 Shader.Sampler 노드의 레지스터 배정. s0(재질 기본·지형 샘플러)과 그래프가 쓰는 슬롯 k의 s_k는 비워 두고
	// 남은 번호를 작은 것부터 쓴다. 그래서 Sampler 노드가 없는 그래프의 HLSL·바인딩은 바뀌지 않는다.
	struct GraphSamplerPlan
	{
		std::vector<std::pair<GraphNodeId, uint32>> NodeRegisters;
		std::vector<MaterialSamplerDescriptor> Samplers; // 레지스터마다 하나
		GraphNodeId InvalidNode = 0;  // 설정 값이 범위 밖
		GraphNodeId OverflowNode = 0; // 남은 레지스터가 없음

		std::optional<uint32> Find(GraphNodeId node) const
		{
			for (const auto& [id, reg] : NodeRegisters)
				if (id == node) return reg;
			return std::nullopt;
		}
	};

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

	std::string BuildGraphTextureHlsl(const Graph& graph, bool declareDiffuse = false)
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

	enum class EShaderStage
	{
		Vertex,
		Pixel
	};

	const char* HlslTypeForPin(EGraphPinType type);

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

	// Hoist 노드 출력을 main 앞부분에서 한 번 계산하는 지역 변수(이름, 선언문). 같은 출력을 여러 곳에서 써도 반복문을 한 번만 돈다.
	thread_local std::vector<std::pair<std::string, std::string>>* t_HoistedLocals = nullptr;

	struct HoistScope
	{
		std::vector<std::pair<std::string, std::string>> Locals;
		std::vector<std::pair<std::string, std::string>>* Previous = nullptr;
		HoistScope() : Previous(t_HoistedLocals) { t_HoistedLocals = &Locals; }
		~HoistScope() { t_HoistedLocals = Previous; }
	};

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

	// 용도별 활성 출력. 용도별 출력(Surface·Vertex·Displacement)의 핀 이름은 서로 겹치지 않고, MaterialOutput은 Surface+Vertex를 합친 것이다.
	struct ShaderOutputs
	{
		const GraphNode* Color = nullptr;
		const GraphNode* Material = nullptr;
		const GraphNode* Surface = nullptr;
		const GraphNode* Vertex = nullptr;
		const GraphNode* Displacement = nullptr;

		bool IsMaterial() const { return Color == nullptr; }

		// 핀을 가진 활성 출력 노드. 없으면 nullptr(그 용도의 출력이 없음).
		const GraphNode* Owner(const GraphRegistry& registry, const std::string& pin) const
		{
			for (const auto* node : { Color, Surface, Vertex, Displacement, Material })
				if (node && registry.FindPin(node->Type, pin)) return node;
			return nullptr;
		}

		bool Linked(const Graph& graph, const GraphRegistry& registry, const std::string& pin) const
		{
			const auto* owner = Owner(registry, pin);
			return owner && HasInputLink(graph, owner->Id, pin);
		}
	};

	// pass: 출력을 고를 패스. 그 패스 대상의 활성 출력을 먼저, 없으면 All 대상의 활성 출력을 쓴다(O3).
	GraphDiagnostic ValidateShaderGraph(const Graph& graph, const GraphRegistry& registry, ShaderOutputs& outOutputs,
		EShaderOutputTarget pass = EShaderOutputTarget::GBuffer)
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

	GraphDiagnostic ResolveInputExpression(
		const Graph& graph, const GraphRegistry& registry,
		GraphPinReference inputPin, EGraphPinType expectedType, EShaderStage stage,
		std::vector<GraphPinReference>& callStack, std::string& outExpression);

	// 출력 핀이 연결돼 있으면 그 식으로 바꾼다. 연결이 없으면 expression(기본 식)을 그대로 둔다.
	GraphDiagnostic ResolveLinkedOutput(const Graph& graph, const GraphRegistry& registry, const ShaderOutputs& outputs,
		const char* pin, EGraphPinType type, EShaderStage stage, std::vector<GraphPinReference>& callStack, std::string& expression,
		bool* outLinked = nullptr)
	{
		if (!outputs.Linked(graph, registry, pin)) return {};
		if (outLinked) *outLinked = true;
		return ResolveInputExpression(graph, registry, { outputs.Owner(registry, pin)->Id, pin }, type, stage, callStack, expression);
	}

	GraphDiagnostic ResolveProducerOutput(
		const Graph& graph, const GraphRegistry& registry,
		GraphPinReference outputPin, EGraphPinType expectedType, EShaderStage stage,
		std::vector<GraphPinReference>& callStack, std::string& outExpression);

	// 상수 값을 HLSL 식으로 쓴다. 불은 머티리얼 매개변수와 같은 uint 표기다.
	GraphDiagnostic LiteralExpression(const GraphValue& value, EGraphPinType expectedType, const GraphPinReference& inputPin,
		std::string& outExpression)
	{
		if (!IsFiniteGraphValue(value) || !GraphValueMatchesType(value, expectedType))
			return { EGraphError::InvalidDefault, inputPin.Node, inputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_COLOR" };

		if (expectedType == EGraphPinType::Float)
		{
			outExpression = FormatFloat(std::get<float>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Float2)
		{
			outExpression = FormatFloat2(std::get<std::array<float, 2>>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Float3)
		{
			outExpression = FormatFloat3(std::get<std::array<float, 3>>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Float4)
		{
			outExpression = FormatFloat4(std::get<std::array<float, 4>>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Int)
		{
			outExpression = std::to_string(std::get<std::int64_t>(value));
			return {};
		}
		if (expectedType == EGraphPinType::Bool)
		{
			outExpression = std::get<bool>(value) ? "1u" : "0u";
			return {};
		}

		return { EGraphError::UnsupportedCompilation, inputPin.Node, inputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
	}

	// StaticSwitch 조건을 컴파일 시 값으로 구한다. 정적 변수·Core.Bool·Logic.Not·리루트·연결 없는 상수만 따라간다.
	// 그래프는 데이터 순환을 허용하지 않으므로(Graph::CheckConnection) 반복은 끝난다.
	GraphDiagnostic EvaluateStaticCondition(const Graph& graph, const GraphRegistry& registry, GraphPinReference input, bool& outValue)
	{
		const GraphNodeId switchNode = input.Node;
		bool invert = false;
		const auto links = graph.GetLinks();
		while (true)
		{
			const auto link = std::find_if(links.begin(), links.end(), [&](const GraphLink& item) { return item.To == input; });
			if (link == links.end())
			{
				const auto* node = graph.FindNode(input.Node);
				if (!node) break;
				const auto* pin = registry.FindPin(node->Type, input.Pin);
				const auto value = node->InputValues.find(input.Pin);
				const GraphValue* literal = value != node->InputValues.end() ? &value->second : (pin ? &pin->DefaultValue : nullptr);
				if (!literal || !std::holds_alternative<bool>(*literal)) break;
				outValue = std::get<bool>(*literal) != invert;
				return {};
			}
			const auto* producer = graph.FindNode(link->From.Node);
			if (!producer) break;
			const auto& type = producer->Type;
			if (type.rfind("Variable.Get.", 0) == 0)
			{
				const auto* variable = graph.FindVariable(type.substr(13));
				if (!variable || !variable->Static || !std::holds_alternative<bool>(variable->DefaultValue)) break;
				outValue = std::get<bool>(variable->DefaultValue) != invert;
				return {};
			}
			if (type == "Core.Bool") input = { producer->Id, "value" };
			else if (type == "Core.Reroute.Bool") input = { producer->Id, "In" };
			else if (type == "Logic.Not") { input = { producer->Id, "value" }; invert = !invert; }
			else break;
		}
		return { EGraphError::UnsupportedCompilation, switchNode, "condition", 0, "GRAPH_ERROR_STATIC_SWITCH_NOT_CONSTANT" };
	}

	GraphDiagnostic ResolveInputExpression(
		const Graph& graph, const GraphRegistry& registry,
		GraphPinReference inputPin, EGraphPinType expectedType, EShaderStage stage,
		std::vector<GraphPinReference>& callStack, std::string& outExpression)
	{
		if (std::find(callStack.begin(), callStack.end(), inputPin) != callStack.end() ||
			callStack.size() > graph.GetNodes().size() * 8)
		{
			return { EGraphError::DataCycle, inputPin.Node, inputPin.Pin, 0, "GRAPH_ERROR_SHADER_CYCLE" };
		}

		const auto* node = graph.FindNode(inputPin.Node);
		const auto* pin = node ? registry.FindPin(node->Type, inputPin.Pin) : nullptr;
		if (!pin || pin->Direction != EGraphPinDirection::Input || pin->Type != expectedType)
			return { EGraphError::PinNotFound, inputPin.Node, inputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };

		const auto links = graph.GetLinks();
		const auto link = std::find_if(links.begin(), links.end(),
			[&](const GraphLink& item) { return item.To == inputPin; });

		if (link != links.end())
		{
			callStack.push_back(inputPin);
			const auto result = ResolveProducerOutput(
				graph, registry, link->From, expectedType, stage, callStack, outExpression);
			callStack.pop_back();
			return result;
		}

		const auto overrideValue = node->InputValues.find(inputPin.Pin);
		const auto& value = overrideValue != node->InputValues.end() ? overrideValue->second : pin->DefaultValue;
		return LiteralExpression(value, expectedType, inputPin, outExpression);
	}

	GraphDiagnostic ResolveProducerOutput(
		const Graph& graph, const GraphRegistry& registry,
		GraphPinReference outputPin, EGraphPinType expectedType, EShaderStage stage,
		std::vector<GraphPinReference>& callStack, std::string& outExpression)
	{
		const auto* producer = graph.FindNode(outputPin.Node);
		if (!producer)
			return { EGraphError::PinNotFound, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };

		const auto* outPinSchema = registry.FindPin(producer->Type, outputPin.Pin);
		if (!outPinSchema || outPinSchema->Direction != EGraphPinDirection::Output || outPinSchema->Type != expectedType)
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

		const auto& type = producer->Type;
		const auto resolvePin = [&](const char* pinKey, EGraphPinType pinType, std::string& dst)
		{
			return ResolveInputExpression(graph, registry, { outputPin.Node, pinKey }, pinType, stage, callStack, dst);
		};

		if (type.rfind("Variable.Get.", 0) == 0 && type.size() > 13)
		{
			if (outputPin.Pin != "value")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			const std::string varName = type.substr(13);
			const auto* variable = graph.FindVariable(varName);
			if (!variable)
				return { EGraphError::PinNotFound, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };
			// 정적 변수는 상수 버퍼에 없고 값 그대로 들어간다(머티리얼 Bool 매개변수와 같은 uint 표기).
			if (variable->Static && std::holds_alternative<bool>(variable->DefaultValue))
			{
				outExpression = std::get<bool>(variable->DefaultValue) ? "1u" : "0u";
				return {};
			}
			outExpression = "gMaterial." + SanitizeCustomMemberName(varName);
			return {};
		}

		// 서브그래프 문서를 단독으로 컴파일(미리보기)할 때 입력은 기본값이다. 호출될 때는 펼치기가 이 노드를 리루트로 바꾼다.
		if (type.rfind("Subgraph.Input.", 0) == 0)
		{
			const auto inputs = graph.GetSubgraphInputs();
			const auto input = std::find_if(inputs.begin(), inputs.end(), [&](const GraphSubgraphPin& pin) { return type == Graph::SubgraphInputNodeType(pin.Name); });
			if (outputPin.Pin != "value" || input == inputs.end())
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			return LiteralExpression(input->DefaultValue, expectedType, outputPin, outExpression);
		}
		if (type.rfind("Subgraph.Call.", 0) == 0)
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SUBGRAPH_NOT_LOADED: " + type.substr(14) };

		if (type.rfind("Shader.StaticSwitch", 0) == 0)
		{
			if (outputPin.Pin != "result")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			bool condition = false;
			if (const auto result = EvaluateStaticCondition(graph, registry, { outputPin.Node, "condition" }, condition); !result.Succeeded())
				return result;
			// 고르지 않은 쪽은 식을 만들지 않으므로 그 노드는 생성 코드에 들어가지 않는다.
			return resolvePin(condition ? "true" : "false", expectedType, outExpression);
		}

		if (type.rfind("Custom.", 0) == 0)
		{
			const auto* function = graph.FindCustomFunction(type.substr(7));
			if (!function)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_CUSTOM_FUNCTION_NOT_FOUND: " + type.substr(7) };
			if (outputPin.Pin != "result")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			std::string arguments;
			for (const auto& input : function->Inputs)
			{
				std::string argument;
				if (const auto result = resolvePin(input.Name.c_str(), input.Type, argument); !result.Succeeded()) return result;
				arguments += (arguments.empty() ? "" : ", ") + argument;
			}
			outExpression = "GraphCustom_" + function->Name + "(" + arguments + ")";
			return {};
		}

		if (type == "Core.Float" || type == "Core.Float2" || type == "Core.Float3" || type == "Core.Float4")
		{
			if (outputPin.Pin != "result")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			return resolvePin("value", expectedType, outExpression);
		}

		if (type.rfind("Core.Reroute.", 0) == 0)
		{
			if (outputPin.Pin != "Out")
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			return resolvePin("In", expectedType, outExpression);
		}

		if (type.rfind("Terrain.", 0) == 0)
		{
			if (!t_TerrainDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_TERRAIN_DOMAIN_ONLY" };
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_TERRAIN_PIXEL_ONLY" };

			if (type == "Terrain.Slope") { outExpression = "terrainPixel.Slope"; return {}; }
			if (type == "Terrain.Height") { outExpression = "terrainPixel.Height"; return {}; }
			if (type == "Terrain.CliffWeight") { outExpression = "TerrainCliffWeight(terrainPixel)"; return {}; }

			std::string color;
			if (type == "Terrain.LayerBlend")
				color = "TerrainBlendLayers(terrainPixel)";
			else if (type == "Terrain.CliffSample")
				color = "TerrainSampleCliffLayer(terrainPixel)";
			else
			{
				const int layer = TerrainLayerIndex(*producer);
				if (layer < 0)
					return { EGraphError::InvalidDefault, producer->Id, "layer", 0, "GRAPH_ERROR_SHADER_TERRAIN_LAYER_RANGE" };
				if (type == "Terrain.LayerWeight")
				{
					outExpression = "TerrainLayerWeight(terrainPixel, " + std::to_string(layer) + "u)";
					return {};
				}
				color = "TerrainSampleLayer(terrainPixel, " + std::to_string(layer) + "u)";
			}
			outExpression = outputPin.Pin == "rgb" ? "(" + color + ").rgb" : color;
			return {};
		}

		if (type == "Shader.TexCoord0" || type == "Shader.TexCoord1")
		{
			// 지형 정점 셰이더는 두 번째 UV를 내지 않는다.
			if (t_TerrainDomain && type == "Shader.TexCoord1")
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_TERRAIN_NO_UV1" };
			if (outputPin.Pin != "uv" || expectedType != EGraphPinType::Float2)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = type == "Shader.TexCoord0" ? "input.TexCoord" : "input.TexCoord1";
			return {};
		}

		if (type == "Shader.Time")
		{
			if (outputPin.Pin != "time" || expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = "commonData.Time";
			return {};
		}

		if (type == "Shader.InstanceCustomData")
		{
			// 지형 정점 셰이더(terrainVS)는 인스턴스 버퍼를 쓰지 않으므로 값을 넘기지 않는다.
			if (t_TerrainDomain || t_DecalDomain || t_PostProcessDomain || outputPin.Pin != "data" || expectedType != EGraphPinType::Float4)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = stage == EShaderStage::Vertex ? "GetInstanceMaterialCustomData(g_Instances[instanceId])" : "input.CustomData";
			return {};
		}

		if (type == "Shader.ParticleColor")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };
			if (outputPin.Pin != "color" || expectedType != EGraphPinType::Float4)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = t_ParticleDomain ? "input.Color" : "float4(1.0f, 1.0f, 1.0f, 1.0f)";
			return {};
		}

		if (type == "Shader.ParticleAge")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };
			if (expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (!t_ParticleDomain)
			{
				if (outputPin.Pin != "normalizedAge" && outputPin.Pin != "age" && outputPin.Pin != "lifetime")
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = outputPin.Pin == "lifetime" ? "1.0f" : "0.0f";
				return {};
			}
			if (outputPin.Pin == "normalizedAge") { outExpression = "input.ParticleData.x"; return {}; }
			if (outputPin.Pin == "age") { outExpression = "input.ParticleData.y"; return {}; }
			if (outputPin.Pin == "lifetime") { outExpression = "input.ParticleData.z"; return {}; }
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.ParticleRandom")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };
			if (outputPin.Pin != "value" || expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = t_ParticleDomain ? "input.ParticleData.w" : "0.0f";
			return {};
		}

		if (type == "Shader.Weather")
		{
			if (expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (outputPin.Pin == "accumulation") { outExpression = "commonData.WeatherParams.x"; return {}; }
			if (outputPin.Pin == "accumulationType") { outExpression = "commonData.WeatherParams.y"; return {}; }
			if (outputPin.Pin == "rainIntensity") { outExpression = "commonData.WeatherParams.z"; return {}; }
			if (outputPin.Pin == "wetness") { outExpression = "commonData.SurfaceWetness"; return {}; }
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.WeatherOcclusion")
		{
			if (outputPin.Pin != "exposure" || expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			std::string worldPosExpr = stage == EShaderStage::Vertex ? "worldPosition.xyz" : "input.WorldPos";
			if (HasInputLink(graph, producer->Id, "worldPos"))
				if (auto result = resolvePin("worldPos", EGraphPinType::Float3, worldPosExpr); !result.Succeeded()) return result;
			outExpression = "SampleWeatherOcclusion(" + worldPosExpr + ")";
			return {};
		}

		if (type == "Shader.WorldStamp")
		{
			std::string worldPosExpr = stage == EShaderStage::Vertex ? "worldPosition.xyz" : "input.WorldPos";
			if (HasInputLink(graph, producer->Id, "worldPos"))
				if (auto result = resolvePin("worldPos", EGraphPinType::Float3, worldPosExpr); !result.Succeeded()) return result;
			if (outputPin.Pin == "depth" && expectedType == EGraphPinType::Float)
			{
				outExpression = "SampleWorldStamp(" + worldPosExpr + ").x";
				return {};
			}
			if (outputPin.Pin == "rim" && expectedType == EGraphPinType::Float)
			{
				outExpression = "SampleWorldStamp(" + worldPosExpr + ").y";
				return {};
			}
			if (outputPin.Pin == "normal" && expectedType == EGraphPinType::Float3)
			{
				outExpression = "SampleWorldStampNormal(" + worldPosExpr + ")";
				return {};
			}
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.LiquidSurface")
		{
			if (!t_PostProcessDomain || stage != EShaderStage::Pixel)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (outputPin.Pin == "hasLiquid" && expectedType == EGraphPinType::Float)
			{
				outExpression = "graphLiquid.HasLiquid";
				return {};
			}
			if (outputPin.Pin == "normal" && expectedType == EGraphPinType::Float3)
			{
				outExpression = "graphLiquid.WorldNormal";
				return {};
			}
			if (outputPin.Pin == "thickness" && expectedType == EGraphPinType::Float)
			{
				outExpression = "graphLiquid.Thickness";
				return {};
			}
			if (outputPin.Pin == "foam" && expectedType == EGraphPinType::Float)
			{
				outExpression = "graphLiquid.Foam";
				return {};
			}
			if (outputPin.Pin == "surfaceGap" && expectedType == EGraphPinType::Float)
			{
				outExpression = "graphLiquid.SurfaceGap";
				return {};
			}
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.GlobalWind")
		{
			if (outputPin.Pin == "direction" && expectedType == EGraphPinType::Float3)
			{
				outExpression = "float3(commonData.FoliageWind.DirectionSpeedStrength.x, 0.0f, commonData.FoliageWind.DirectionSpeedStrength.y)";
				return {};
			}
			if (expectedType == EGraphPinType::Float)
			{
				if (outputPin.Pin == "speed") { outExpression = "commonData.FoliageWind.DirectionSpeedStrength.z"; return {}; }
				if (outputPin.Pin == "strength") { outExpression = "commonData.FoliageWind.DirectionSpeedStrength.w"; return {}; }
			}
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.GlobalParam")
		{
			int paramIndex = 0;
			if (const auto it = producer->InputValues.find("index"); it != producer->InputValues.end())
				if (const auto* val = std::get_if<std::int64_t>(&it->second))
					paramIndex = std::clamp<int>(static_cast<int>(*val), 0, 15);
			const std::string slotExpr = "commonData.GlobalMaterialParams[" + std::to_string(paramIndex) + "]";
			if (outputPin.Pin == "value" && expectedType == EGraphPinType::Float4) { outExpression = slotExpr; return {}; }
			if (expectedType == EGraphPinType::Float &&
				(outputPin.Pin == "x" || outputPin.Pin == "y" || outputPin.Pin == "z" || outputPin.Pin == "w"))
			{
				outExpression = slotExpr + "." + outputPin.Pin;
				return {};
			}
			return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
		}

		if (type == "Shader.WorldPosition")
		{
			if (outputPin.Pin != "position" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = stage == EShaderStage::Vertex ? "worldPosition.xyz" : "input.WorldPos";
			return {};
		}

		if (type == "Shader.WorldNormal")
		{
			if (outputPin.Pin != "normal" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = stage == EShaderStage::Vertex ? "worldNormal" : "normalize(input.Normal)";
			return {};
		}

		if (type == "Shader.ViewDirection")
		{
			if (outputPin.Pin != "direction" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = stage == EShaderStage::Vertex
				? "normalize(commonData.CameraPos - worldPosition.xyz)"
				: "normalize(commonData.CameraPos - input.WorldPos)";
			return {};
		}

		if (type == "Shader.Fresnel")
		{
			if (outputPin.Pin != "result" || expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string normalExpr = stage == EShaderStage::Vertex ? "worldNormal" : "normalize(input.Normal)";
			if (HasInputLink(graph, producer->Id, "normal"))
			{
				auto res = resolvePin("normal", EGraphPinType::Float3, normalExpr);
				if (!res.Succeeded()) return res;
			}

			std::string viewExpr = stage == EShaderStage::Vertex
				? "normalize(commonData.CameraPos - worldPosition.xyz)"
				: "normalize(commonData.CameraPos - input.WorldPos)";
			if (HasInputLink(graph, producer->Id, "viewDir"))
			{
				auto res = resolvePin("viewDir", EGraphPinType::Float3, viewExpr);
				if (!res.Succeeded()) return res;
			}

			std::string powerExpr;
			auto res = resolvePin("power", EGraphPinType::Float, powerExpr);
			if (!res.Succeeded()) return res;

			outExpression = "pow(1.0f - saturate(dot(normalize(" + normalExpr + "), normalize(" + viewExpr + "))), " + powerExpr + ")";
			return {};
		}

		if (type == "Shader.TextureSample")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_TEXTURE_SAMPLE_PIXEL_ONLY" };

			const int slot = GraphTextureSlot(*producer);
			if (slot < 0)
				return { EGraphError::InvalidDefault, producer->Id, "slot", 0, "GRAPH_ERROR_SHADER_TEXTURE_SLOT_RANGE" };

			std::string uv = "input.TexCoord";
			if (HasInputLink(graph, producer->Id, "uv"))
			{
				auto result = resolvePin("uv", EGraphPinType::Float2, uv);
				if (!result.Succeeded()) return result;
			}

			const int mode = GraphTextureMode(*producer);
			if (mode < 0)
				return { EGraphError::InvalidDefault, producer->Id, "mode", 0, "GRAPH_ERROR_SHADER_TEXTURE_SAMPLE_MODE" };
			// 방식 1·2는 LOD 또는 UV 미분을 직접 받는다(POM으로 바뀐 UV, 화면 미분이 없는 반복문 안).
			std::string arguments = uv;
			if (mode == 1)
			{
				std::string lod;
				if (auto result = resolvePin("lod", EGraphPinType::Float, lod); !result.Succeeded()) return result;
				arguments += ", " + lod;
			}
			else if (mode == 2)
			{
				std::string uvDx, uvDy;
				if (auto result = resolvePin("ddx", EGraphPinType::Float2, uvDx); !result.Succeeded()) return result;
				if (auto result = resolvePin("ddy", EGraphPinType::Float2, uvDy); !result.Succeeded()) return result;
				arguments += ", " + uvDx + ", " + uvDy;
			}
			const char* modeSuffix = mode == 1 ? "Level" : mode == 2 ? "Grad" : "";
			// Shader.Sampler가 연결되면 그 노드에 배정한 레지스터의 샘플러를 첫 인자로 넘기는 S 함수를 부른다.
			std::string samplerSuffix;
			if (const GraphNodeId samplerNode = LinkedSamplerNode(graph, producer->Id); samplerNode != 0)
			{
				const auto reg = BuildGraphSamplerPlan(graph).Find(samplerNode);
				if (!reg)
					return { EGraphError::InvalidDocument, samplerNode, "sampler", 0, "GRAPH_ERROR_SHADER_SAMPLER_LIMIT" };
				samplerSuffix = "S";
				arguments = GraphNodeSamplerName(*reg) + ", " + arguments;
			}
			const std::string sampleCall = "SampleGraphTexture" + std::string(modeSuffix) + std::to_string(slot) + samplerSuffix + "(" + arguments + ")";
			if (outputPin.Pin == "rgba")
			{
				if (expectedType != EGraphPinType::Float4)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = sampleCall;
			}
			else if (outputPin.Pin == "rgb")
			{
				if (expectedType != EGraphPinType::Float3)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").rgb";
			}
			else if (outputPin.Pin == "normal")
			{
				if (expectedType != EGraphPinType::Float3)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "SampleGraphTextureNormal" + std::string(modeSuffix) + std::to_string(slot) + samplerSuffix + "(" + arguments + ")";
			}
			else if (outputPin.Pin == "r")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").r";
			}
			else if (outputPin.Pin == "g")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").g";
			}
			else if (outputPin.Pin == "b")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").b";
			}
			else if (outputPin.Pin == "a")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").a";
			}
			else
			{
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			}
			return {};
		}

		if (type == "Shader.ObjectPosition")
		{
			if (outputPin.Pin != "position" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			// 지형 정점 셰이더(terrainVS)는 인스턴스 행렬을 쓰지 않는다.
			if (stage != EShaderStage::Vertex || t_TerrainDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_VERTEX_ONLY" };
			outExpression = "float3(world[0][3], world[1][3], world[2][3])"; // 생성 VS의 mul(world, v) 열 벡터 규칙
			return {};
		}

		if (type == "Shader.ObjectBounds")
		{
			if (t_TerrainDomain || t_DecalDomain || t_PostProcessDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_DOMAIN_UNSUPPORTED" };
			if (expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			const std::string boundsMin = "graphObjectBoundsMin", boundsMax = "graphObjectBoundsMax";
			const std::string& pin = outputPin.Pin;
			if (pin == "localMin") outExpression = boundsMin;
			else if (pin == "localMax") outExpression = boundsMax;
			else if (pin == "localSize") outExpression = "(" + boundsMax + " - " + boundsMin + ")";
			else if (pin == "worldCenter" || pin == "worldExtents")
			{
				// 인스턴스 월드 행렬은 정점 단계에만 있다(생성 VS의 world, mul(world, v) 열 벡터 규칙).
				if (stage != EShaderStage::Vertex)
					return { EGraphError::UnsupportedCompilation, producer->Id, pin, 0, "GRAPH_ERROR_SHADER_NODE_VERTEX_ONLY" };
				outExpression = pin == "worldCenter"
					? "mul(world, float4((" + boundsMin + " + " + boundsMax + ") * 0.5f, 1.0f)).xyz"
					: "mul(abs((float3x3)world), (" + boundsMax + " - " + boundsMin + ") * 0.5f)";
			}
			else
				return { EGraphError::UnsupportedCompilation, outputPin.Node, pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			return {};
		}

		if (type == "Shader.SceneDepth" || type == "Shader.DepthFade")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };
			// 후처리는 장면 깊이만 읽는다(깊이 페이드는 그릴 표면이 없다).
			if (!t_ForwardTransparentDomain && !(t_PostProcessDomain && type == "Shader.SceneDepth"))
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_FORWARD_TRANSPARENT_ONLY" };
			if (expectedType != EGraphPinType::Float || outputPin.Pin != (type == "Shader.SceneDepth" ? "depth" : "fade"))
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (type == "Shader.SceneDepth")
			{
				std::string uv = "screenUV";
				if (HasInputLink(graph, producer->Id, "uv"))
					if (auto result = resolvePin("uv", EGraphPinType::Float2, uv); !result.Succeeded()) return result;
				outExpression = "GraphSceneDepth(" + uv + ")";
				return {};
			}
			std::string distance;
			if (auto result = resolvePin("distance", EGraphPinType::Float, distance); !result.Succeeded()) return result;
			outExpression = "GraphDepthFade(screenUV, input.WorldPos, " + distance + ")";
			return {};
		}

		if (type == "Shader.ScreenUV")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_SCREEN_UV_PIXEL_ONLY" };
			if (!t_ForwardTransparentDomain && !t_PostProcessDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_FORWARD_TRANSPARENT_ONLY" };
			if (outputPin.Pin != "uv" || expectedType != EGraphPinType::Float2)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			outExpression = "screenUV";
			return {};
		}

		if (type == "Shader.SceneColor")
		{
			if (stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_SCENE_COLOR_PIXEL_ONLY" };
			if (!t_ForwardTransparentDomain && !t_PostProcessDomain)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_FORWARD_TRANSPARENT_ONLY" };

			std::string uv = "screenUV";
			if (HasInputLink(graph, producer->Id, "uv"))
			{
				auto result = resolvePin("uv", EGraphPinType::Float2, uv);
				if (!result.Succeeded()) return result;
			}

			const std::string sampleCall = "SampleSceneColor(" + uv + ", screenUV)";
			if (outputPin.Pin == "rgba")
			{
				if (expectedType != EGraphPinType::Float4)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = sampleCall;
			}
			else if (outputPin.Pin == "rgb")
			{
				if (expectedType != EGraphPinType::Float3)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").rgb";
			}
			else if (outputPin.Pin == "r")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").r";
			}
			else if (outputPin.Pin == "g")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").g";
			}
			else if (outputPin.Pin == "b")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").b";
			}
			else if (outputPin.Pin == "a")
			{
				if (expectedType != EGraphPinType::Float)
					return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
				outExpression = "(" + sampleCall + ").a";
			}
			else
			{
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			}
			return {};
		}

		// 셰이더 노드 저장소(엔진 기본 식·플러그인 노드): 출력 핀의 식 템플릿에 입력 식을 끼워 넣는다.
		if (const auto* definition = ShaderNodeLibrary::Get().Find(type))
		{
			const auto output = std::find_if(definition->Outputs.begin(), definition->Outputs.end(),
				[&](const auto& item) { return item.first == outputPin.Pin; });
			const auto* schema = registry.Find(type);
			if (output == definition->Outputs.end() || !schema)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			if (definition->PixelOnly && stage == EShaderStage::Vertex)
				return { EGraphError::UnsupportedCompilation, producer->Id, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_NODE_PIXEL_ONLY" };

			const std::string hoistName = "graphNode" + std::to_string(producer->Id) + "_" + outputPin.Pin;
			if (definition->Hoist && t_HoistedLocals && std::any_of(t_HoistedLocals->begin(), t_HoistedLocals->end(),
				[&](const auto& local) { return local.first == hoistName; }))
			{
				outExpression = hoistName;
				return {};
			}

			std::string text = output->second;
			for (const auto& key : definition->TextureSlotPins)
			{
				const int slot = LibraryTextureSlot(*producer, *definition, key);
				if (slot < 0)
					return { EGraphError::InvalidDefault, producer->Id, key, 0, "GRAPH_ERROR_SHADER_TEXTURE_SLOT_RANGE" };
				if (definition->TextureType != "Texture2D" && (slot == 0 || GraphSlotTextureType(graph, slot) != definition->TextureType))
					return { EGraphError::InvalidDefault, producer->Id, key, 0, "GRAPH_ERROR_SHADER_TEXTURE_SLOT_TYPE_CONFLICT" };
				ReplaceAll(text, "{" + key + ".texture}", GraphTextureName(slot));
				ReplaceAll(text, "{" + key + ".sampler}", GraphSamplerName(slot));
				ReplaceAll(text, "{" + key + ".index}", std::to_string(slot));
				ReplaceAll(text, "{" + key + ".bound}",
					"((gMaterial.materialFlags & " + std::to_string(MaterialTextureFlag(static_cast<uint32>(slot))) + "u) != 0u)");
			}
			for (const auto& pin : schema->Pins)
			{
				if (pin.Direction != EGraphPinDirection::Input) continue;
				const std::string placeholder = "{" + pin.Key + "}";
				if (text.find(placeholder) == std::string::npos) continue;
				std::string input;
				const auto fallback = std::find_if(definition->DefaultExpressions.begin(), definition->DefaultExpressions.end(),
					[&](const auto& item) { return item.first == pin.Key; });
				if (fallback != definition->DefaultExpressions.end() && !HasInputLink(graph, producer->Id, pin.Key))
					input = fallback->second;
				else if (const auto res = ResolveInputExpression(graph, registry, { outputPin.Node, pin.Key }, pin.Type, stage, callStack, input);
					!res.Succeeded())
					return res;
				ReplaceAll(text, placeholder, "(" + input + ")");
			}
			// 템플릿의 핀 키가 스키마와 다르면 자리표시가 남는다(HLSL 식에는 중괄호가 없다).
			if (text.find('{') != std::string::npos)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
			outExpression = "(" + text + ")";
			if (definition->Hoist && t_HoistedLocals)
			{
				t_HoistedLocals->emplace_back(hoistName, std::string(HlslTypeForPin(outPinSchema->Type)) + " " + hoistName + " = " + outExpression + ";\n");
				outExpression = hoistName;
			}
			return {};
		}

		// 이항 산술 연산 (+, -, *, /)
		auto tryBinaryOp = [&](const char* op, EGraphPinType operandType) -> std::optional<GraphDiagnostic>
		{
			if (outputPin.Pin != "result" || expectedType != operandType)
				return GraphDiagnostic{ EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string a, b;
			auto res = resolvePin("a", operandType, a);
			if (!res.Succeeded()) return res;
			res = resolvePin("b", operandType, b);
			if (!res.Succeeded()) return res;

			outExpression = "(" + a + op + b + ")";
			return GraphDiagnostic{};
		};

		if (type == "Math.AddFloat")      return *tryBinaryOp(" + ", EGraphPinType::Float);
		if (type == "Math.SubtractFloat") return *tryBinaryOp(" - ", EGraphPinType::Float);
		if (type == "Math.MultiplyFloat") return *tryBinaryOp(" * ", EGraphPinType::Float);
		if (type == "Math.DivideFloat")   return *tryBinaryOp(" / ", EGraphPinType::Float);
		if (type == "Math.AddFloat2")      return *tryBinaryOp(" + ", EGraphPinType::Float2);
		if (type == "Math.SubtractFloat2") return *tryBinaryOp(" - ", EGraphPinType::Float2);
		if (type == "Math.MultiplyFloat2") return *tryBinaryOp(" * ", EGraphPinType::Float2);
		if (type == "Math.AddFloat3")      return *tryBinaryOp(" + ", EGraphPinType::Float3);
		if (type == "Math.SubtractFloat3") return *tryBinaryOp(" - ", EGraphPinType::Float3);
		if (type == "Math.MultiplyFloat3") return *tryBinaryOp(" * ", EGraphPinType::Float3);
		if (type == "Math.AddFloat4")      return *tryBinaryOp(" + ", EGraphPinType::Float4);
		if (type == "Math.SubtractFloat4") return *tryBinaryOp(" - ", EGraphPinType::Float4);
		if (type == "Math.MultiplyFloat4") return *tryBinaryOp(" * ", EGraphPinType::Float4);

		if (type == "Math.ScaleFloat3" || type == "Math.ScaleFloat4")
		{
			const auto vecType = (type == "Math.ScaleFloat3") ? EGraphPinType::Float3 : EGraphPinType::Float4;
			if (outputPin.Pin != "result" || expectedType != vecType)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string value, scale;
			auto res = resolvePin("value", vecType, value);
			if (!res.Succeeded()) return res;
			res = resolvePin("scale", EGraphPinType::Float, scale);
			if (!res.Succeeded()) return res;

			outExpression = "(" + value + " * " + scale + ")";
			return {};
		}

		// 단항 HLSL 내장 함수
		auto tryUnaryFn = [&](const char* fn, EGraphPinType pinType) -> GraphDiagnostic
		{
			if (outputPin.Pin != "result" || expectedType != pinType)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string val;
			auto res = resolvePin("value", pinType, val);
			if (!res.Succeeded()) return res;

			outExpression = std::string(fn) + "(" + val + ")";
			return {};
		};

		if (type == "Math.SaturateFloat")   return tryUnaryFn("saturate", EGraphPinType::Float);
		if (type == "Math.AbsFloat")        return tryUnaryFn("abs", EGraphPinType::Float);
		if (type == "Math.SinFloat")        return tryUnaryFn("sin", EGraphPinType::Float);
		if (type == "Math.CosFloat")        return tryUnaryFn("cos", EGraphPinType::Float);
		if (type == "Math.NormalizeFloat2") return tryUnaryFn("normalize", EGraphPinType::Float2);
		if (type == "Math.NormalizeFloat3") return tryUnaryFn("normalize", EGraphPinType::Float3);
		if (type == "Math.NormalizeFloat4") return tryUnaryFn("normalize", EGraphPinType::Float4);

		// 이항 HLSL 내장 함수
		auto tryBinaryFn = [&](const char* fn, const char* pin0, const char* pin1,
			EGraphPinType argType, EGraphPinType retType) -> GraphDiagnostic
		{
			if (outputPin.Pin != "result" || expectedType != retType)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string p0, p1;
			auto res = resolvePin(pin0, argType, p0);
			if (!res.Succeeded()) return res;
			res = resolvePin(pin1, argType, p1);
			if (!res.Succeeded()) return res;

			outExpression = std::string(fn) + "(" + p0 + ", " + p1 + ")";
			return {};
		};

		if (type == "Math.MinFloat")  return tryBinaryFn("min", "a", "b", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.MaxFloat")  return tryBinaryFn("max", "a", "b", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.PowFloat")  return tryBinaryFn("pow", "base", "exponent", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.StepFloat") return tryBinaryFn("step", "edge", "value", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.DotFloat2") return tryBinaryFn("dot", "a", "b", EGraphPinType::Float2, EGraphPinType::Float);
		if (type == "Math.DotFloat3") return tryBinaryFn("dot", "a", "b", EGraphPinType::Float3, EGraphPinType::Float);
		if (type == "Math.DotFloat4") return tryBinaryFn("dot", "a", "b", EGraphPinType::Float4, EGraphPinType::Float);

		// 삼항 HLSL 내장 함수
		auto tryTernaryFn = [&](const char* fn, const char* pin0, EGraphPinType type0,
			const char* pin1, EGraphPinType type1, const char* pin2, EGraphPinType type2,
			EGraphPinType retType) -> GraphDiagnostic
		{
			if (outputPin.Pin != "result" || expectedType != retType)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string p0, p1, p2;
			auto res = resolvePin(pin0, type0, p0);
			if (!res.Succeeded()) return res;
			res = resolvePin(pin1, type1, p1);
			if (!res.Succeeded()) return res;
			res = resolvePin(pin2, type2, p2);
			if (!res.Succeeded()) return res;

			outExpression = std::string(fn) + "(" + p0 + ", " + p1 + ", " + p2 + ")";
			return {};
		};

		if (type == "Math.LerpFloat")
			return tryTernaryFn("lerp", "a", EGraphPinType::Float, "b", EGraphPinType::Float, "t", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.LerpFloat2")
			return tryTernaryFn("lerp", "a", EGraphPinType::Float2, "b", EGraphPinType::Float2, "t", EGraphPinType::Float, EGraphPinType::Float2);
		if (type == "Math.LerpFloat3")
			return tryTernaryFn("lerp", "a", EGraphPinType::Float3, "b", EGraphPinType::Float3, "t", EGraphPinType::Float, EGraphPinType::Float3);
		if (type == "Math.LerpFloat4")
			return tryTernaryFn("lerp", "a", EGraphPinType::Float4, "b", EGraphPinType::Float4, "t", EGraphPinType::Float, EGraphPinType::Float4);
		if (type == "Math.ClampFloat")
			return tryTernaryFn("clamp", "value", EGraphPinType::Float, "minimum", EGraphPinType::Float, "maximum", EGraphPinType::Float, EGraphPinType::Float);
		if (type == "Math.SmoothStepFloat")
			return tryTernaryFn("smoothstep", "edge0", EGraphPinType::Float, "edge1", EGraphPinType::Float, "value", EGraphPinType::Float, EGraphPinType::Float);

		if (type == "Math.MakeFloat3")
		{
			if (outputPin.Pin != "result" || expectedType != EGraphPinType::Float3)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string x, y, z;
			auto res = resolvePin("x", EGraphPinType::Float, x);
			if (!res.Succeeded()) return res;
			res = resolvePin("y", EGraphPinType::Float, y);
			if (!res.Succeeded()) return res;
			res = resolvePin("z", EGraphPinType::Float, z);
			if (!res.Succeeded()) return res;

			outExpression = "float3(" + x + ", " + y + ", " + z + ")";
			return {};
		}

		if (type == "Math.MakeFloat4")
		{
			if (outputPin.Pin != "result" || expectedType != EGraphPinType::Float4)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			std::string x, y, z, w;
			auto res = resolvePin("x", EGraphPinType::Float, x);
			if (!res.Succeeded()) return res;
			res = resolvePin("y", EGraphPinType::Float, y);
			if (!res.Succeeded()) return res;
			res = resolvePin("z", EGraphPinType::Float, z);
			if (!res.Succeeded()) return res;
			res = resolvePin("w", EGraphPinType::Float, w);
			if (!res.Succeeded()) return res;

			outExpression = "float4(" + x + ", " + y + ", " + z + ", " + w + ")";
			return {};
		}

		if (type == "Math.BreakFloat3")
		{
			if (expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			if (!HasInputLink(graph, outputPin.Node, "value"))
			{
				const auto overrideValue = producer->InputValues.find("value");
				const auto* pin = registry.FindPin(type, "value");
				const auto& val = overrideValue != producer->InputValues.end() ? overrideValue->second : pin->DefaultValue;
				if (!IsFiniteGraphValue(val) || !GraphValueMatchesType(val, EGraphPinType::Float3))
					return { EGraphError::InvalidDefault, outputPin.Node, "value", 0, "GRAPH_ERROR_SHADER_INVALID_COLOR" };

				const auto& arr = std::get<std::array<float, 3>>(val);
				float ch = 0.0f;
				if (outputPin.Pin == "x") ch = arr[0];
				else if (outputPin.Pin == "y") ch = arr[1];
				else if (outputPin.Pin == "z") ch = arr[2];
				else return { EGraphError::PinNotFound, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };

				outExpression = FormatFloat(ch);
				return {};
			}

			std::string vecExpr;
			const auto res = resolvePin("value", EGraphPinType::Float3, vecExpr);
			if (!res.Succeeded()) return res;

			outExpression = "(" + vecExpr + ")." + outputPin.Pin;
			return {};
		}

		if (type == "Math.BreakFloat4")
		{
			if (expectedType != EGraphPinType::Float)
				return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };

			if (!HasInputLink(graph, outputPin.Node, "value"))
			{
				const auto overrideValue = producer->InputValues.find("value");
				const auto* pin = registry.FindPin(type, "value");
				const auto& val = overrideValue != producer->InputValues.end() ? overrideValue->second : pin->DefaultValue;
				if (!IsFiniteGraphValue(val) || !GraphValueMatchesType(val, EGraphPinType::Float4))
					return { EGraphError::InvalidDefault, outputPin.Node, "value", 0, "GRAPH_ERROR_SHADER_INVALID_COLOR" };

				const auto& arr = std::get<std::array<float, 4>>(val);
				float ch = 0.0f;
				if (outputPin.Pin == "x") ch = arr[0];
				else if (outputPin.Pin == "y") ch = arr[1];
				else if (outputPin.Pin == "z") ch = arr[2];
				else if (outputPin.Pin == "w") ch = arr[3];
				else return { EGraphError::PinNotFound, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_INVALID_INPUT" };

				outExpression = FormatFloat(ch);
				return {};
			}

			std::string vecExpr;
			const auto res = resolvePin("value", EGraphPinType::Float4, vecExpr);
			if (!res.Succeeded()) return res;

			outExpression = "(" + vecExpr + ")." + outputPin.Pin;
			return {};
		}

		return { EGraphError::UnsupportedCompilation, outputPin.Node, outputPin.Pin, 0, "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE" };
	}

	GraphDiagnostic ResolveShaderOutputColor(const Graph& graph, const GraphRegistry& registry,
		ShaderOutputs& outputs, std::vector<GraphPinReference>& callStack, std::string& outColor)
	{
		const auto diagnostic = ValidateShaderGraph(graph, registry, outputs);
		if (!diagnostic.Succeeded()) return diagnostic;

		// 연결이 없으면 핀 기본값. 표면 출력이 없는 머티리얼(Vertex·Displacement만)은 흰색.
		const char* colorPin = outputs.Color ? "color" : "baseColor";
		const auto* owner = outputs.Owner(registry, colorPin);
		if (!owner)
		{
			outColor = FormatFloat4({ 1.0f, 1.0f, 1.0f, 1.0f });
			return {};
		}
		return ResolveInputExpression(graph, registry, { owner->Id, colorPin },
			EGraphPinType::Float4, EShaderStage::Pixel, callStack, outColor);
	}

	std::string BuildShadowDepthMaterialVSHlsl(const std::string& materialConstantsBlock, const std::string& wpoExpression,
		const std::string& nodeHlsl, const std::string& locals)
	{
		return R"(#include "common.hlsli"

)" + materialConstantsBlock + R"(
struct VS_INPUT
{
float3 Position : POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float3 Tangent : TANGENT;
float3 Binormal : BINORMAL;
float4 Color : COLOR;
float2 TexCoord1 : TEXCOORD1;
};

#include "instanceData.hlsli"
#include "foliageWind.hlsli"
#include "foliageTree.hlsli"
)" + nodeHlsl + R"(
float4 main(VS_INPUT input, uint instanceId : SV_InstanceID) : SV_POSITION
{
const InstanceData instance = g_Instances[instanceId];
const float4x4 world = GetFoliageWorldMatrix(instance);
float4 worldPosition = mul(world, float4(input.Position, 1.0f));

float3 axisX = float3(world[0][0], world[1][0], world[2][0]);
float3 axisY = float3(world[0][1], world[1][1], world[2][1]);
float3 axisZ = float3(world[0][2], world[1][2], world[2][2]);

const float3 localNormal = GetFoliageLocalNormal(input.Position, input.Normal, instance);
float3 normalWorld = localNormal.x * cross(axisY, axisZ) +
                    localNormal.y * cross(axisZ, axisX) +
                    localNormal.z * cross(axisX, axisY);

float determinantSign = dot(axisX, cross(axisY, axisZ)) < 0.0f ? -1.0f : 1.0f;
float3 worldNormal = normalize(normalWorld * determinantSign);
)" + locals + R"(
// [World Position Offset (WPO) 그래프 표현식 주입]
float3 worldPosOffset = )" + wpoExpression + R"(;
worldPosition.xyz += worldPosOffset;
worldPosition.xyz += ComputeFoliageWindOffset(input.Position, worldPosition.xyz, g_Instances[instanceId]);

return mul(commonData.ViewProjection, worldPosition);
}
)";
	}
}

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

GraphDiagnostic ShaderGraphCompiler::GenerateGBufferMaterialVS(const Graph& graph, const GraphRegistry& registry, std::string& outSource,
	EShaderOutputTarget target)
{
	ShaderGraphCompiledVS compiled;
	const auto diagnostic = GenerateGBufferMaterialVS(graph, registry, compiled, target);
	if (!diagnostic.Succeeded()) return diagnostic;

	outSource.swap(compiled.VertexShaderSource);
	return {};
}

GraphDiagnostic ShaderGraphCompiler::GenerateParticleMaterialVS(
	const Graph& graph, const GraphRegistry& registry, std::string& outSource)
{
	(void)graph;
	(void)registry;
	outSource = R"(#include "common.hlsli"

struct VS_INPUT
{
float3 Position : POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float3 Tangent : TANGENT;
float3 Binormal : BINORMAL;
float4 Color : COLOR;
float2 TexCoord1 : TEXCOORD1;
};

#include "instanceData.hlsli"

struct VS_OUTPUT
{
float4 Position : SV_POSITION;
float3 WorldPos : WORLD_POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float3 Tangent : TANGENT;
float4 Color : COLOR0;
nointerpolation float PickingId : TEXCOORD5;
float4 ParticleData : TEXCOORD1;
};

VS_OUTPUT main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
VS_OUTPUT output;
const InstanceData instance = g_Instances[instanceId];
const float4 worldPosition = mul(instance.WorldMatrix, float4(input.Position, 1.0f));
output.Position = mul(commonData.ViewProjection, worldPosition);
output.WorldPos = worldPosition.xyz;
output.Normal = normalize(mul((float3x3)instance.WorldMatrix, input.Normal));
output.TexCoord = input.TexCoord;
output.Tangent = normalize(mul((float3x3)instance.WorldMatrix, input.Tangent));
output.Color = input.Color;
output.PickingId = instance.PickingData.x;
const float previewPhase = frac(commonData.Time * 0.25f);
output.ParticleData = float4(previewPhase, previewPhase, 1.0f, 0.5f);
return output;
}
)";
	return {};
}

GraphDiagnostic ShaderGraphCompiler::GenerateGBufferMaterialVS(const Graph& graph, const GraphRegistry& registry,
	ShaderGraphCompiledVS& outCompiled, EShaderOutputTarget target)
{
	// 서브그래프 호출(G4c)은 펼친 그래프로 다시 부른다. 펼친 그래프에는 호출이 없다.
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GenerateGBufferMaterialVS(expanded, registry, outCompiled, target);
	}
	const HoistScope hoistScope;
	ShaderOutputs outputs;
	const auto diagnostic = ValidateShaderGraph(graph, registry, outputs, target);
	if (!diagnostic.Succeeded()) return diagnostic;

	const MaterialBufferLayout layout = BuildMaterialBufferLayout(graph);
	const std::string materialConstantsBlock = BuildMaterialConstantsHlsl(layout);

	std::vector<GraphPinReference> callStack;
	std::string wpoExpression = "float3(0.0f, 0.0f, 0.0f)";
	std::string uv0Expression = "input.TexCoord";
	std::string uv1Expression = "input.TexCoord1";
	const struct { const char* Pin; EGraphPinType Type; std::string* Expression; bool* Linked; } vertexPins[] = {
		{ "worldPositionOffset", EGraphPinType::Float3, &wpoExpression, nullptr },
		{ "customUV0", EGraphPinType::Float2, &uv0Expression, nullptr },
		{ "customUV1", EGraphPinType::Float2, &uv1Expression, nullptr } };
	for (const auto& pin : vertexPins)
	{
		const auto result = ResolveLinkedOutput(graph, registry, outputs, pin.Pin, pin.Type, EShaderStage::Vertex, callStack,
			*pin.Expression, pin.Linked);
		if (!result.Succeeded()) return result;
	}

	const std::string vertexNodeHlsl = BuildGraphNodeHlsl(graph, EShaderStage::Vertex);
	const std::string vertexLocals = HoistedLocalsHlsl();
	std::string source = R"(#include "common.hlsli"

)" + materialConstantsBlock + R"(
struct VS_INPUT
{
float3 Position : POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float3 Tangent : TANGENT;
float3 Binormal : BINORMAL;
float4 Color : COLOR;
float2 TexCoord1 : TEXCOORD1;
};

struct VS_OUTPUT
{
float4 Position : SV_POSITION;
float3 WorldPos : WORLD_POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float2 TexCoord1 : TEXCOORD1;
float3 Tangent : TANGENT;
float4 Color : COLOR0;
nointerpolation float PickingId : TEXCOORD5;
nointerpolation float NoDecals : TEXCOORD6;
nointerpolation float4 CustomData : TEXCOORD7;
nointerpolation float DistanceFade : TEXCOORD8;
nointerpolation float4 GrassRoot : TEXCOORD9;
float CardHeight : TEXCOORD10;
nointerpolation float3 GrassVariation : TEXCOORD11;
};

#include "instanceData.hlsli"
#include "foliageWind.hlsli"
#include "foliageTree.hlsli"
#include "foliageCard.hlsli"
)" + vertexNodeHlsl + R"(
VS_OUTPUT main(VS_INPUT input, uint instanceId : SV_InstanceID)
{
VS_OUTPUT output;
const InstanceData instance = g_Instances[instanceId];
const float4x4 world = GetFoliageWorldMatrix(instance);
float4 worldPosition = mul(world, float4(input.Position, 1.0f));

float3 axisX = float3(world[0][0], world[1][0], world[2][0]);
float3 axisY = float3(world[0][1], world[1][1], world[2][1]);
float3 axisZ = float3(world[0][2], world[1][2], world[2][2]);

const float3 localNormal = GetFoliageLocalNormal(input.Position, input.Normal, instance);
float3 normalWorld = localNormal.x * cross(axisY, axisZ) +
                    localNormal.y * cross(axisZ, axisX) +
                    localNormal.z * cross(axisX, axisY);

float determinantSign = dot(axisX, cross(axisY, axisZ)) < 0.0f ? -1.0f : 1.0f;
float3 worldNormal = normalize(normalWorld * determinantSign);
)" + vertexLocals + R"(
// [World Position Offset (WPO) 그래프 표현식 주입]
float3 worldPosOffset = )" + wpoExpression + R"(;
worldPosition.xyz += worldPosOffset;
worldPosition.xyz += ComputeFoliageWindOffset(input.Position, worldPosition.xyz, g_Instances[instanceId]);

output.Position = mul(commonData.ViewProjection, worldPosition);
output.WorldPos = worldPosition.xyz;
output.Normal = worldNormal;
output.TexCoord = )" + uv0Expression + R"(;
output.TexCoord1 = )" + uv1Expression + R"(;
const float3 tangent = instance.PickingData.w == -4.0f ? float3(1.0f, 0.0f, 0.0f) : input.Tangent;
output.Tangent = normalize(mul(world, float4(tangent, 0.0f)).xyz);
output.Color = input.Color;
output.PickingId = g_Instances[instanceId].PickingData.x;
output.NoDecals = g_Instances[instanceId].PickingData.y;
output.CustomData = GetInstanceMaterialCustomData(g_Instances[instanceId]);
output.DistanceFade = g_Instances[instanceId].PickingData.z;
output.GrassRoot = BuildGrassCardRoot(cross(axisZ, axisX) * determinantSign, g_Instances[instanceId].PickingData.w);
output.CardHeight = GrassHeight(input.Position.y, instance.CustomData, input.TexCoord.y);
output.GrassVariation = BuildGrassClumpVariation(world, instance.CustomData);

return output;
}
)";

	InjectWeatherOcclusionInclude(graph, source);
	outCompiled.VertexShaderSource.swap(source);
	// 그림자 정점 셰이더는 ShadowDepth 대상 출력으로 따로 만든다(O3). 그 WPO가 연결되지 않았으면 빈 문자열이다.
	// 그림자가 쓸 출력이 없으면(다른 패스 전용 출력만 있음) 그림자 WPO 없이 둔다.
	const auto shadow = GenerateShadowDepthMaterialVS(graph, registry, outCompiled.ShadowVertexShaderSource);
	if (!shadow.Succeeded() && shadow.Message == "GRAPH_ERROR_SHADER_SINGLE_OUTPUT")
	{
		outCompiled.ShadowVertexShaderSource.clear();
		return {};
	}
	return shadow;
}

GraphDiagnostic ShaderGraphCompiler::GenerateShadowDepthMaterialVS(
	const Graph& graph, const GraphRegistry& registry, std::string& outShadowVertexShaderSource)
{
	// 서브그래프 호출(G4c)은 펼친 그래프로 다시 부른다. 펼친 그래프에는 호출이 없다.
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GenerateShadowDepthMaterialVS(expanded, registry, outShadowVertexShaderSource);
	}
	const HoistScope hoistScope;
	ShaderOutputs outputs;
	const auto diagnostic = ValidateShaderGraph(graph, registry, outputs, EShaderOutputTarget::ShadowDepth);
	if (!diagnostic.Succeeded()) return diagnostic;

	if (!outputs.Linked(graph, registry, "worldPositionOffset"))
	{
		outShadowVertexShaderSource.clear();
		return {};
	}

	std::vector<GraphPinReference> callStack;
	std::string wpoExpression;
	const auto result = ResolveLinkedOutput(
		graph, registry, outputs, "worldPositionOffset", EGraphPinType::Float3, EShaderStage::Vertex, callStack, wpoExpression);
	if (!result.Succeeded()) return result;

	const MaterialBufferLayout layout = BuildMaterialBufferLayout(graph);
	const std::string materialConstantsBlock = BuildMaterialConstantsHlsl(layout);
	outShadowVertexShaderSource = BuildShadowDepthMaterialVSHlsl(materialConstantsBlock, wpoExpression,
		BuildGraphNodeHlsl(graph, EShaderStage::Vertex), HoistedLocalsHlsl());
	return {};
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

GraphDiagnostic ShaderGraphCompiler::GenerateColorHlsl(
	const Graph& graph, const GraphRegistry& registry, std::string& outSource)
{
	// 서브그래프 호출(G4c)은 펼친 그래프로 다시 부른다. 펼친 그래프에는 호출이 없다.
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GenerateColorHlsl(expanded, registry, outSource);
	}
	const HoistScope hoistScope;
	ShaderOutputs outputs;
	std::string colorLiteral;
	std::vector<GraphPinReference> callStack;

	const auto diagnostic = ResolveShaderOutputColor(graph, registry, outputs, callStack, colorLiteral);
	if (!diagnostic.Succeeded()) return diagnostic;

	// 지역 변수로 뺀 식도 같은 선언이 필요하므로 함께 본다.
	const std::string locals = HoistedLocalsHlsl();
	const std::string usedText = colorLiteral + locals;
	std::string source;
	if (usedText.find("commonData.") != std::string::npos)
	{
		source += "#include \"common.hlsli\"\n";
	}
	if (usedText.find("gMaterial.") != std::string::npos ||
		usedText.find("SampleGraphTexture") != std::string::npos)
	{
		source += BuildMaterialConstantsHlsl(BuildMaterialBufferLayout(graph));
		source += BuildGraphTextureHlsl(graph);
	}
	source += BuildGraphNodeHlsl(graph, EShaderStage::Pixel);
	const bool needsInput = usedText.find("input.") != std::string::npos;
	if (needsInput)
	{
		// 정점 셰이더와 연결하지 않는 미리보기·단독 컴파일용이다. 저장소 노드가 읽는 입력(Tangent·Color)도 둔다.
		source += "struct PS_INPUT { float3 WorldPos : WORLD_POSITION; float3 Normal : NORMAL; "
			"float2 TexCoord : TEXCOORD0; float2 TexCoord1 : TEXCOORD1; float3 Tangent : TANGENT; float4 Color : COLOR0; "
			"nointerpolation float4 CustomData : TEXCOORD7; };\n";
	}
	source += needsInput ? "float4 main(PS_INPUT input)" : "float4 main()";
	source += " : SV_Target0\n{\n" + locals + "\treturn " + colorLiteral + ";\n}\n";
	outSource.swap(source);
	return {};
}

GraphDiagnostic ShaderGraphCompiler::GenerateUnlitMaterialHlsl(
	const Graph& graph, const GraphRegistry& registry, std::string& outSource)
{
	// 서브그래프 호출(G4c)은 펼친 그래프로 다시 부른다. 펼친 그래프에는 호출이 없다.
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GenerateUnlitMaterialHlsl(expanded, registry, outSource);
	}
	const HoistScope hoistScope;
	ShaderOutputs outputs;
	std::string colorLiteral;
	std::vector<GraphPinReference> callStack;

	const auto diagnostic = ResolveShaderOutputColor(graph, registry, outputs, callStack, colorLiteral);
	if (!diagnostic.Succeeded()) return diagnostic;

	std::string source = R"(#include "common.hlsli"
#include "shading_flags.hlsli"

struct PS_INPUT
{
float4 Position : SV_POSITION;
float3 WorldPos : WORLD_POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float2 TexCoord1 : TEXCOORD1;
float3 Tangent : TANGENT;
float4 Color : COLOR0;
nointerpolation float PickingId : TEXCOORD5;
nointerpolation float NoDecals : TEXCOORD6;
nointerpolation float4 CustomData : TEXCOORD7;
};

struct PS_OUTPUT
{
float4 Diffuse : SV_TARGET0;
float4 Normal : SV_TARGET1;
float4 PBR : SV_TARGET2;
float4 Emission : SV_TARGET3;
float Picking : SV_TARGET4;
float4 ShadingData : SV_TARGET5;
};

)" + BuildMaterialConstantsHlsl(BuildMaterialBufferLayout(graph)) + BuildGraphTextureHlsl(graph) +
		BuildGraphNodeHlsl(graph, EShaderStage::Pixel) + R"(
PS_OUTPUT main(PS_INPUT input)
{
PS_OUTPUT output;
)" + HoistedLocalsHlsl() + R"(output.Diffuse = )";

	source += colorLiteral;
	source += R"(;
output.Normal = float4(0.5f, 0.5f, 1.0f, PackShadingData(SHADING_MODEL_UNLIT, 0u));
output.PBR = float4(1.0f, 0.0f, 0.0f, 1.0f);
output.Emission = float4(0.0f, 0.0f, 0.0f, 0.0f);
output.Picking = input.PickingId;
output.ShadingData = float4(gMaterial.shadingParams, gMaterial.specularLevel);
return output;
}
)";

	InjectWeatherOcclusionInclude(graph, source);
	outSource.swap(source);
	return {};
}

GraphDiagnostic ShaderGraphCompiler::GenerateGBufferMaterialHlsl(
	const Graph& graph, const GraphRegistry& registry, std::string& outSource)
{
	// 서브그래프 호출(G4c)은 펼친 그래프로 다시 부른다. 펼친 그래프에는 호출이 없다.
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GenerateGBufferMaterialHlsl(expanded, registry, outSource);
	}
	const HoistScope hoistScope;
	ShaderOutputs outputs;
	std::string baseColor = "gMaterial.baseColor";
	std::vector<GraphPinReference> callStack;

	const auto diagnostic = ValidateShaderGraph(graph, registry, outputs);
	if (!diagnostic.Succeeded()) return diagnostic;

	// 1. BaseColor: 링크가 있으면 노드 표현식 해결, 없으면 Fast-Path GPU 상수버퍼(gMaterial.baseColor) 참조
	if (auto result = ResolveLinkedOutput(graph, registry, outputs, "baseColor", EGraphPinType::Float4, EShaderStage::Pixel, callStack, baseColor);
		!result.Succeeded())
		return result;

	// 2. PBR 파라미터: 링크가 있으면 노드 표현식 해결, 없으면 gMaterial 상수버퍼 참조 (Fast-Path)
	std::string roughness = "gMaterial.roughness";
	std::string metallic = "gMaterial.metallic";
	std::string cavity = "gMaterial.cavity";
	std::string specular = "gMaterial.specularLevel";
	std::string subsurfaceColor = "gMaterial.shadingParams";
	std::string clearCoat = "gMaterial.shadingParams.x";
	std::string clearCoatRoughness = "gMaterial.shadingParams.y";
	std::string sheenColor = "gMaterial.shadingParams";
	std::string anisotropy = "gMaterial.shadingParams.x";
	std::string anisotropyDirection;
	bool subsurfaceLinked = false, clearCoatLinked = false, clearCoatRoughnessLinked = false, sheenLinked = false;
	bool anisotropyLinked = false, anisotropyDirectionLinked = false;
	std::string ao = "gMaterial.ao";
	std::string emissive = "gMaterial.emissiveColor";
	std::string normalExpr;
	std::string opacityMaskExpr;
	bool hasNormalLink = false;
	bool hasOpacityMaskLink = false;

	const struct { const char* Pin; EGraphPinType Type; std::string* Expression; bool* Linked; } surfacePins[] = {
		{ "roughness", EGraphPinType::Float, &roughness, nullptr }, { "metallic", EGraphPinType::Float, &metallic, nullptr },
		{ "cavity", EGraphPinType::Float, &cavity, nullptr }, { "ao", EGraphPinType::Float, &ao, nullptr },
		{ "specular", EGraphPinType::Float, &specular, nullptr },
		{ "subsurfaceColor", EGraphPinType::Float3, &subsurfaceColor, &subsurfaceLinked }, { "sheenColor", EGraphPinType::Float3, &sheenColor, &sheenLinked },
		{ "clearCoat", EGraphPinType::Float, &clearCoat, &clearCoatLinked }, { "clearCoatRoughness", EGraphPinType::Float, &clearCoatRoughness, &clearCoatRoughnessLinked },
		{ "anisotropy", EGraphPinType::Float, &anisotropy, &anisotropyLinked },
		{ "anisotropyDirection", EGraphPinType::Float3, &anisotropyDirection, &anisotropyDirectionLinked },
		{ "emissive", EGraphPinType::Float3, &emissive, nullptr }, { "normal", EGraphPinType::Float3, &normalExpr, &hasNormalLink },
		{ "opacityMask", EGraphPinType::Float, &opacityMaskExpr, &hasOpacityMaskLink } };
	for (const auto& pin : surfacePins)
	{
		const auto result = ResolveLinkedOutput(graph, registry, outputs, pin.Pin, pin.Type, EShaderStage::Pixel, callStack,
			*pin.Expression, pin.Linked);
		if (!result.Succeeded()) return result;
	}

	// 연결된 모델별 핀이 없으면 재질 상수(C++가 모델별 기본값과 재질 매개변수로 채움)를 그대로 쓴다.
	std::string shadingParams = "gMaterial.shadingParams";
	if (subsurfaceLinked || sheenLinked || clearCoatLinked || clearCoatRoughnessLinked || anisotropyLinked)
		shadingParams = "(shadingModel == SHADING_MODEL_SUBSURFACE ? saturate(" + subsurfaceColor + ") : shadingModel == SHADING_MODEL_CLOTH ? saturate(" +
			sheenColor + ") : shadingModel == SHADING_MODEL_CLEAR_COAT ? float3(saturate(" + clearCoat + "), saturate(" + clearCoatRoughness +
			"), 0.0f) : shadingModel == SHADING_MODEL_ANISOTROPIC ? float3(clamp(" + anisotropy + ", -1.0f, 1.0f), 0.0f, 0.0f) : gMaterial.shadingParams)";
	// 이방성(G12): 결 방향 = 접선 공간 anisotropyDirection(미연결이면 메시 접선). RT5 g에 법선 기준 틀의 회전각으로 쓴다.
	const std::string anisotropyTangent = anisotropyDirectionLinked
		? "AnisotropyTangentToWorld(" + anisotropyDirection + ", N, input.Tangent)"
		: "input.Tangent";

	// AOV 미리보기(O4): 고른 커스텀 출력 값을 기본 색으로, 셰이딩 모델은 Unlit으로 써서 조명 없이 보인다(라이팅 패스가 albedo+emission을 낸다).
	const bool aovPreview = t_AovPreviewNode != 0;
	if (aovPreview)
	{
		const auto* node = graph.FindNode(t_AovPreviewNode);
		const auto type = node ? CustomOutputType(node->Type) : std::nullopt;
		if (!type) return { EGraphError::NodeNotFound, t_AovPreviewNode, {}, 0, "GRAPH_ERROR_SHADER_AOV_OUTPUT" };
		std::string value;
		if (auto result = ResolveInputExpression(graph, registry, { node->Id, "value" }, *type, EShaderStage::Pixel, callStack, value);
			!result.Succeeded())
			return result;
		baseColor = *type == EGraphPinType::Float ? "float4((" + value + ").xxx, 1.0f)"
			: *type == EGraphPinType::Float2 ? "float4(" + value + ", 0.0f, 1.0f)"
			: *type == EGraphPinType::Float3 ? "float4(" + value + ", 1.0f)" : "float4((" + value + ").rgb, 1.0f)";
		emissive = "float3(0.0f, 0.0f, 0.0f)";
	}

	const MaterialBufferLayout layout = BuildMaterialBufferLayout(graph);
	const std::string materialConstantsBlock = BuildMaterialConstantsHlsl(layout);
	const bool useMaterialTexture = outputs.IsMaterial() && !aovPreview && !SamplesGraphTexture0(baseColor);
	const char* materialDiffuseSample = useMaterialTexture
		? "if ((gMaterial.materialFlags & FLAG_HAS_DIFFUSE_MAP) != 0u)\n{\n\tdiffuse *= diffuseMap.Sample(materialSampler, input.TexCoord);\n}\n"
		: "";
	const std::string opacityMaskClip = hasOpacityMaskLink
		? "float opacityMask = " + opacityMaskExpr + ";\nclip(opacityMask - 0.5f);\n"
		: "";
	const std::string normalCalcBlock = BuildNormalCalculationHlsl(normalExpr, hasNormalLink);

	std::string source = R"(#include "common.hlsli"
#include "shading_flags.hlsli"
#include "specularAA.hlsli"
#include "foliageCard.hlsli"
#include "surfaceWetness.hlsli"
#include "anisotropy.hlsli"

struct PS_INPUT
{
float4 Position : SV_POSITION;
float3 WorldPos : WORLD_POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float2 TexCoord1 : TEXCOORD1;
float3 Tangent : TANGENT;
float4 Color : COLOR0;
nointerpolation float PickingId : TEXCOORD5;
nointerpolation float NoDecals : TEXCOORD6;
nointerpolation float4 CustomData : TEXCOORD7;
nointerpolation float DistanceFade : TEXCOORD8;
nointerpolation float4 GrassRoot : TEXCOORD9;
float CardHeight : TEXCOORD10;
nointerpolation float3 GrassVariation : TEXCOORD11;
};

struct PS_OUTPUT
{
float4 Diffuse : SV_TARGET0;
float4 Normal : SV_TARGET1;
float4 PBR : SV_TARGET2;
float4 Emission : SV_TARGET3;
float Picking : SV_TARGET4;
float4 ShadingData : SV_TARGET5;
};

)" + materialConstantsBlock + BuildGraphTextureHlsl(graph, useMaterialTexture) + BuildGraphNodeHlsl(graph, EShaderStage::Pixel) + R"(
PS_OUTPUT main(PS_INPUT input, bool isFrontFace : SV_IsFrontFace)
{
const float fade = GrassCardCombinedFade(input.DistanceFade, input.WorldPos, input.GrassRoot);
if (IsDistanceFadeDiscarded(fade, input.Position.xy)) discard;
input.Normal = GrassCardFacingNormal(input.Normal, input.GrassRoot, isFrontFace);
)" + HoistedLocalsHlsl() + R"(PS_OUTPUT output;
float4 diffuse = ()" + baseColor + R"() * GrassCardMaterialColor(input.Color, input.GrassRoot.w);
)" + materialDiffuseSample + opacityMaskClip + R"(
const float alphaThreshold = input.GrassRoot.w > 0.0f ? GetAlphaDiscardThreshold(gMaterial.materialFlags) : MIN_ALPHA_DISCARD;
if (diffuse.a < alphaThreshold) discard;

)" + normalCalcBlock + R"(
float roughness = clamp()" + roughness + R"(, 0.04f, 1.0f);
float metallic = saturate()" + metallic + R"();
float cavity = clamp()" + cavity + R"(, 0.0f, 1.0f);
float ao = clamp()" + ao + R"(, 0.0f, 1.0f);
float3 emission = )" + emissive + R"(;

uint defaultMeshFlags = FLAG_RECEIVE_SHADOWS | FLAG_APPLY_SSAO | (input.NoDecals > 0.5f ? 0u : FLAG_RECEIVE_DECALS);
if (input.GrassRoot.w > 0.0f) defaultMeshFlags |= FLAG_FOLIAGE_TRANSMISSION;

ApplyGrassClumpVariation(input.GrassRoot, input.GrassVariation, diffuse.rgb);
BlendGrassCardRoot(input.GrassRoot, input.CardHeight, diffuse.rgb, N, ao);
const uint shadingModel = )" + std::string(aovPreview ? "SHADING_MODEL_UNLIT" : "GetMaterialShadingModel(gMaterial.materialFlags)") + R"(;
if (shadingModel != SHADING_MODEL_UNLIT)
{
    if (input.GrassRoot.w < 0.0f)
        ApplySkinnedSurfaceWetness(diffuse.rgb, roughness, metallic, input.GrassRoot, input.TexCoord, input.Color.a);
    else
        ApplySurfaceWetness(diffuse.rgb, roughness, metallic, input.WorldPos, normalize(input.Normal));
}
output.Diffuse = diffuse;
output.Normal = float4(N * 0.5f + 0.5f, PackShadingData(shadingModel, defaultMeshFlags));
output.PBR = float4(ApplySpecularAntiAliasing(roughness, N), metallic, cavity, ao);
output.Emission = float4(emission, 1.0f);
output.Picking = input.PickingId;
output.ShadingData = float4()" + shadingParams + R"(, saturate()" + specular + R"());
if (shadingModel == SHADING_MODEL_ANISOTROPIC)
    output.ShadingData.g = EncodeAnisotropyAngle(N, )" + anisotropyTangent + R"();
return output;
}
)";

	InjectWeatherOcclusionInclude(graph, source);
	outSource.swap(source);
	return {};
}

GraphDiagnostic ShaderGraphCompiler::GenerateAovPreviewHlsl(const Graph& graph, const GraphRegistry& registry,
	GraphNodeId customOutputNode, std::string& outSource)
{
	const AovPreviewScope aovScope(customOutputNode);
	return GenerateGBufferMaterialHlsl(graph, registry, outSource);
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

GraphDiagnostic ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(
	const Graph& graph, const GraphRegistry& registry, std::string& outSource)
{
	// 서브그래프 호출(G4c)은 펼친 그래프로 다시 부른다. 펼친 그래프에는 호출이 없다.
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GenerateForwardTransparentMaterialHlsl(expanded, registry, outSource);
	}
	const HoistScope hoistScope;
	const ForwardTransparentScope transparentScope;
	ShaderOutputs outputs;
	std::string baseColor = "gMaterial.baseColor";
	std::vector<GraphPinReference> callStack;

	const auto diagnostic = ValidateShaderGraph(graph, registry, outputs, EShaderOutputTarget::ForwardTransparent);
	if (!diagnostic.Succeeded()) return diagnostic;

	const char* colorPin = outputs.Color ? "color" : "baseColor";
	if (auto result = ResolveLinkedOutput(graph, registry, outputs, colorPin, EGraphPinType::Float4, EShaderStage::Pixel, callStack, baseColor);
		!result.Succeeded())
		return result;

	std::string emissive = "gMaterial.emissiveColor";
	std::string ao = "gMaterial.ao";
	std::string normalExpr;
	std::string opacityMaskExpr;
	std::string ior = "1.5f";
	std::string thickness;
	std::string absorptionColor = "float3(1.0f, 1.0f, 1.0f)";
	std::string transmissionRoughness = "gMaterial.roughness";
	bool hasNormalLink = false;
	bool hasOpacityMaskLink = false;
	bool hasThicknessLink = false;
	const struct { const char* Pin; EGraphPinType Type; std::string* Expression; bool* Linked; } surfacePins[] = {
		{ "emissive", EGraphPinType::Float3, &emissive, nullptr }, { "ao", EGraphPinType::Float, &ao, nullptr },
		{ "normal", EGraphPinType::Float3, &normalExpr, &hasNormalLink },
		{ "opacityMask", EGraphPinType::Float, &opacityMaskExpr, &hasOpacityMaskLink },
		{ "thickness", EGraphPinType::Float, &thickness, &hasThicknessLink } };
	for (const auto& pin : surfacePins)
	{
		const auto result = ResolveLinkedOutput(graph, registry, outputs, pin.Pin, pin.Type, EShaderStage::Pixel, callStack,
			*pin.Expression, pin.Linked);
		if (!result.Succeeded()) return result;
	}
	// 투과(G9): 두께를 연결한 그래프만 굴절·흡수를 만든다. 연결이 없으면 생성 HLSL은 G9 전과 같다.
	if (hasThicknessLink)
	{
		for (const auto& [pin, type, expression] : { std::tuple{ "ior", EGraphPinType::Float, &ior },
			std::tuple{ "absorptionColor", EGraphPinType::Float3, &absorptionColor }, std::tuple{ "roughness", EGraphPinType::Float, &transmissionRoughness } })
		{
			const auto result = ResolveLinkedOutput(graph, registry, outputs, pin, type, EShaderStage::Pixel, callStack, *expression);
			if (!result.Succeeded()) return result;
		}
	}

	const MaterialBufferLayout layout = BuildMaterialBufferLayout(graph);
	const std::string materialConstantsBlock = BuildMaterialConstantsHlsl(layout);
	const bool useMaterialTexture = outputs.IsMaterial() && !SamplesGraphTexture0(baseColor);
	const char* materialDiffuseSample = useMaterialTexture
		? "if ((gMaterial.materialFlags & FLAG_HAS_DIFFUSE_MAP) != 0u)\n{\n\tdiffuse *= diffuseMap.Sample(materialSampler, input.TexCoord);\n}\n"
		: "";
	const std::string opacityMaskClip = hasOpacityMaskLink
		? "float opacityMask = " + opacityMaskExpr + ";\nclip(opacityMask - 0.5f);\n"
		: "";
	const std::string normalCalcBlock = BuildNormalCalculationHlsl(normalExpr, hasNormalLink);
	// 투과 표면은 알파 0이어도 굴절한 배경을 그리므로 버리지 않고, 표면색을 굴절·흡수한 배경 위에 알파로 섞어 불투명하게 낸다.
	const std::string discardBlock = hasThicknessLink ? "" : "if (alpha < 0.001f) discard;\n";
	const std::string outputBlock = hasThicknessLink
		? "const float graphThickness = max(" + thickness + ", 0.0f);\n"
		  "const float3 viewDir = normalize(commonData.CameraPos - input.WorldPos);\n"
		  "const float3 refractNormal = dot(N, viewDir) < 0.0f ? -N : N;\n"
		  "const float2 refractedUV = RefractedScreenUV(input.WorldPos, refractNormal, viewDir, " + ior + ", graphThickness, commonData.ViewProjection, screenUV);\n"
		  "const float3 transmitted = SampleSceneColorRough(refractedUV, screenUV, " + transmissionRoughness + ").rgb * BeerTransmittance(" + absorptionColor + ", graphThickness);\n"
		  "float3 finalColor = lerp(transmitted, litColor, alpha);\n"
		  "finalColor = ApplyAerialPerspective(finalColor, input.WorldPos, commonData.CameraPos, gTranslucentAtmosphere.Aerial, g_SceneColorSampler, transmitted, alpha);\n"
		  "return float4(finalColor, 1.0f);\n"
		: "litColor = ApplyAerialPerspective(litColor, input.WorldPos, commonData.CameraPos, gTranslucentAtmosphere.Aerial, g_SceneColorSampler, 0.0f, 1.0f);\n"
		  "return float4(litColor, alpha);\n";

	// 흐린 굴절: 장면 색 밉 피라미드(t18, space3, 1/2~1/16)를 거칠기로 고른다. 피라미드가 없으면(밉 수 < 2) 원본만 쓴다.
	const std::string roughSamplingBlock = hasThicknessLink ? R"(
// Pass Texture: 장면 색 밉 피라미드 (Space 3, t18 / RHI Slot 34). sceneColorMipsCS가 반투명 패스 직전에 만든다.
Texture2D g_SceneColorMips : register(t18, space3);

float4 SampleSceneColorRough(float2 uv, float2 baseScreenUV, float roughness)
{
	const float4 sharp = SampleSceneColor(uv, baseScreenUV);
	uint width, height, levels;
	g_SceneColorMips.GetDimensions(0, width, height, levels);
	const float lod = saturate(roughness) * levels; // 0 = 원본, levels = 가장 작은 밉
	if (levels < 2 || lod <= 0.0f) return sharp;
	const bool isOffScreen = any(uv < 0.0f) || any(uv > 1.0f);
	const float2 finalUV = clamp(isOffScreen ? baseScreenUV : uv, float2(0.0001f, 0.0001f), float2(0.9999f, 0.9999f));
	const float4 blurred = g_SceneColorMips.SampleLevel(g_SceneColorSampler, finalUV, max(lod - 1.0f, 0.0f));
	return lerp(sharp, blurred, saturate(lod));
}
)" : "";

	std::string source = R"(#include "common.hlsli"
#include "shading_flags.hlsli"
#include "aerialPerspective.hlsli"
)" + std::string(hasThicknessLink ? "#include \"transmission.hlsli\"\n" : "") + R"(
// ForwardTransparent/OIT 패스 상수 버퍼(WaterLightingData)의 offset 144B(9 * float4) Aerial 필드와 레이아웃 일치
struct TranslucentAtmospherePassData
{
float4 _PreAerial[9];
AerialPerspectiveData Aerial;
};
ConstantBuffer<TranslucentAtmospherePassData> gTranslucentAtmosphere : register(b1, space3);

struct PS_INPUT
{
float4 Position : SV_POSITION;
float3 WorldPos : WORLD_POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float2 TexCoord1 : TEXCOORD1;
float3 Tangent : TANGENT;
float4 Color : COLOR0;
nointerpolation float PickingId : TEXCOORD5;
nointerpolation float NoDecals : TEXCOORD6;
nointerpolation float4 CustomData : TEXCOORD7;
};

)" + SceneSamplingHlsl(4) + R"(
// 이 표면에서 뒤쪽 불투명 표면까지 뷰 깊이 차이를 distance(m)로 나눈 비율. 0 = 맞닿음, 1 = distance 이상 떨어짐.
float GraphDepthFade(float2 screenUV, float3 worldPosition, float distance)
{
	const float surfaceDepth = mul(commonData.View, float4(worldPosition, 1.0f)).z;
	return saturate((GraphSceneDepth(screenUV) - surfaceDepth) / max(distance, 1e-4f));
}

)" + roughSamplingBlock + materialConstantsBlock + BuildGraphTextureHlsl(graph, useMaterialTexture) + BuildGraphNodeHlsl(graph, EShaderStage::Pixel) + R"(
float4 main(PS_INPUT input) : SV_TARGET0
{
float _sceneWidth, _sceneHeight;
g_SceneColor.GetDimensions(_sceneWidth, _sceneHeight);
float2 screenUV = input.Position.xy / float2(max(_sceneWidth, 1.0f), max(_sceneHeight, 1.0f));
)" + HoistedLocalsHlsl() + R"(
float4 diffuse = ()" + baseColor + R"() * input.Color;
)" + materialDiffuseSample + opacityMaskClip + R"(
float alpha = saturate(diffuse.a);
)" + discardBlock + R"(
)" + normalCalcBlock + R"(
float3 L = normalize(float3(0.45f, 0.80f, 0.38f));
float ndl = saturate(dot(N, L));
float hemi = 0.35f + 0.65f * (N.y * 0.5f + 0.5f);
float aoVal = clamp()" + ao + R"(, 0.0f, 1.0f);
float3 litColor = diffuse.rgb * ((0.35f * hemi + 0.75f * ndl) * aoVal) + ()" + emissive + R"();
)" + outputBlock + R"(}
)";

	InjectWeatherOcclusionInclude(graph, source);
	outSource.swap(source);
	return {};
}

GraphDiagnostic ShaderGraphCompiler::GenerateParticleMaterialHlsl(
	const Graph& graph, const GraphRegistry& registry, std::string& outSource)
{
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GenerateParticleMaterialHlsl(expanded, registry, outSource);
	}
	const HoistScope hoistScope;
	const ForwardTransparentScope transparentScope;
	const ParticleDomainScope particleScope;
	ShaderOutputs outputs;
	std::string baseColor = "gMaterial.baseColor";
	std::vector<GraphPinReference> callStack;

	const auto diagnostic = ValidateShaderGraph(graph, registry, outputs, EShaderOutputTarget::ForwardTransparent);
	if (!diagnostic.Succeeded()) return diagnostic;

	const char* colorPin = outputs.Color ? "color" : "baseColor";
	if (auto result = ResolveLinkedOutput(graph, registry, outputs, colorPin, EGraphPinType::Float4, EShaderStage::Pixel, callStack, baseColor);
		!result.Succeeded())
		return result;

	std::string emissive = "gMaterial.emissiveColor";
	std::string opacityMaskExpr;
	bool hasOpacityMaskLink = false;
	const struct { const char* Pin; EGraphPinType Type; std::string* Expression; bool* Linked; } surfacePins[] = {
		{ "emissive", EGraphPinType::Float3, &emissive, nullptr },
		{ "opacityMask", EGraphPinType::Float, &opacityMaskExpr, &hasOpacityMaskLink } };
	for (const auto& pin : surfacePins)
	{
		const auto result = ResolveLinkedOutput(graph, registry, outputs, pin.Pin, pin.Type, EShaderStage::Pixel, callStack,
			*pin.Expression, pin.Linked);
		if (!result.Succeeded()) return result;
	}

	const MaterialBufferLayout layout = BuildMaterialBufferLayout(graph);
	const std::string materialConstantsBlock = BuildMaterialConstantsHlsl(layout);
	const bool useMaterialTexture = outputs.IsMaterial() && !SamplesGraphTexture0(baseColor);
	const char* materialDiffuseSample = useMaterialTexture
		? "if ((gMaterial.materialFlags & FLAG_HAS_DIFFUSE_MAP) != 0u)\n{\n\tdiffuse *= diffuseMap.Sample(materialSampler, input.TexCoord);\n}\n"
		: "";
	const std::string opacityMaskClip = hasOpacityMaskLink
		? "float opacityMask = " + opacityMaskExpr + ";\nclip(opacityMask - 0.5f);\n"
		: "";

	std::string source = R"(#include "common.hlsli"
#include "shading_flags.hlsli"
#include "aerialPerspective.hlsli"

// ForwardTransparent/OIT 패스 상수 버퍼(WaterLightingData)의 offset 144B(9 * float4) Aerial 필드와 레이아웃 일치
struct TranslucentAtmospherePassData
{
float4 _PreAerial[9];
AerialPerspectiveData Aerial;
};
ConstantBuffer<TranslucentAtmospherePassData> gTranslucentAtmosphere : register(b1, space3);

struct PS_INPUT
{
float4 Position : SV_POSITION;
float3 WorldPos : WORLD_POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float3 Tangent : TANGENT;
float4 Color : COLOR0;
nointerpolation float PickingId : TEXCOORD5;
float4 ParticleData : TEXCOORD1;
};

)" + SceneSamplingHlsl(4) + R"(
// 이 표면에서 뒤쪽 불투명 표면까지 뷰 깊이 차이를 distance(m)로 나눈 비율. 0 = 맞닿음, 1 = distance 이상 떨어짐.
float GraphDepthFade(float2 screenUV, float3 worldPosition, float distance)
{
	const float surfaceDepth = mul(commonData.View, float4(worldPosition, 1.0f)).z;
	return saturate((GraphSceneDepth(screenUV) - surfaceDepth) / max(distance, 1e-4f));
}

)" + materialConstantsBlock + BuildGraphTextureHlsl(graph, useMaterialTexture) + BuildGraphNodeHlsl(graph, EShaderStage::Pixel) + R"(
float4 main(PS_INPUT input) : SV_TARGET0
{
float _sceneWidth, _sceneHeight;
g_SceneColor.GetDimensions(_sceneWidth, _sceneHeight);
float2 screenUV = input.Position.xy / float2(max(_sceneWidth, 1.0f), max(_sceneHeight, 1.0f));
)" + HoistedLocalsHlsl() + R"(
float4 diffuse = ()" + baseColor + R"() * input.Color;
)" + materialDiffuseSample + opacityMaskClip + R"(
float alpha = saturate(diffuse.a);
if (alpha < 0.005f) discard;
float3 finalColor = diffuse.rgb + ()" + emissive + R"();
finalColor = ApplyAerialPerspective(finalColor, input.WorldPos, commonData.CameraPos, gTranslucentAtmosphere.Aerial, g_SceneColorSampler, 0.0f, 1.0f);
return float4(finalColor, alpha);
}
)";

	InjectWeatherOcclusionInclude(graph, source);
	outSource.swap(source);
	return {};
}
GraphDiagnostic ShaderGraphCompiler::GeneratePostProcessMaterialHlsl(
	const Graph& graph, const GraphRegistry& registry, std::string& outSource)
{
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GeneratePostProcessMaterialHlsl(expanded, registry, outSource);
	}
	const HoistScope hoistScope;
	const PostProcessDomainScope postProcessDomain;
	ShaderOutputs outputs;
	std::vector<GraphPinReference> callStack;

	const auto diagnostic = ValidateShaderGraph(graph, registry, outputs);
	if (!diagnostic.Succeeded()) return diagnostic;

	// 출력이 연결되지 않으면 장면 색을 그대로 넘긴다.
	std::string color = "SampleSceneColor(screenUV, screenUV)";
	if (auto result = ResolveLinkedOutput(graph, registry, outputs, outputs.Color ? "color" : "baseColor", EGraphPinType::Float4,
		EShaderStage::Pixel, callStack, color); !result.Succeeded())
		return result;

	std::string source = R"(#include "common.hlsli"

struct PS_INPUT
{
float4 Position : SV_POSITION;
float2 TexCoord : TEXCOORD0;
};

// 그래프 노드가 읽는 픽셀 입력. 화면 UV와 G-Buffer(위치·법선)로 채우며 정점 색·인스턴스 값은 없다.
struct GraphPostProcessInput
{
float4 Position;
float3 WorldPos;
float3 Normal;
float2 TexCoord;
float2 TexCoord1;
float3 Tangent;
float4 Color;
float PickingId;
float NoDecals;
float4 CustomData;
};

)" + SceneSamplingHlsl(1) + R"(
// Pass Texture: G-Buffer 법선 (Space 3, t2 / RHI Slot 18). 0~1로 인코딩된 월드 법선이며 없으면 0이다.
Texture2D g_SceneNormal : register(t2, space3);

)" + BuildMaterialConstantsHlsl(BuildMaterialBufferLayout(graph)) + BuildGraphTextureHlsl(graph) + BuildGraphNodeHlsl(graph, EShaderStage::Pixel) + R"(
float4 main(PS_INPUT svInput) : SV_TARGET0
{
const float2 screenUV = svInput.TexCoord;
const int3 pixel = int3(svInput.Position.xy, 0);
const float3 encodedNormal = g_SceneNormal.Load(pixel).xyz * 2.0f - 1.0f;
GraphPostProcessInput input;
input.Position = svInput.Position;
const float sceneNdcDepth = g_SceneDepth.Load(pixel);
input.WorldPos = sceneNdcDepth < 0.99999f ? ReconstructGraphWorldPos(screenUV, sceneNdcDepth) : float3(0.0f, 0.0f, 0.0f);
input.Normal = dot(encodedNormal, encodedNormal) > 1e-6f ? normalize(encodedNormal) : float3(0.0f, 1.0f, 0.0f);
input.TexCoord = screenUV;
input.TexCoord1 = screenUV;
input.Tangent = float3(1.0f, 0.0f, 0.0f);
input.Color = float4(1.0f, 1.0f, 1.0f, 1.0f);
input.PickingId = 0.0f;
input.NoDecals = 0.0f;
input.CustomData = float4(0.0f, 0.0f, 0.0f, 0.0f);
)" + std::string(UsesLiquidSurface(graph) ? "const GraphLiquidSurface graphLiquid = SampleGraphLiquidSurface(screenUV, sceneNdcDepth);\n" : "") + HoistedLocalsHlsl() + R"(
const float4 graphColor = )" + color + R"(;
return float4(max(graphColor.rgb, 0.0f), )" + std::string(UsesLiquidSurface(graph) ? "saturate(graphColor.a)" : "1.0f") + R"();
}
)";
	InjectWeatherOcclusionInclude(graph, source);
	outSource.swap(source);
	return {};
}

GraphDiagnostic ShaderGraphCompiler::GenerateDecalMaterialHlsl(
	const Graph& graph, const GraphRegistry& registry, std::string& outSource)
{
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GenerateDecalMaterialHlsl(expanded, registry, outSource);
	}
	const HoistScope hoistScope;
	const DecalDomainScope decalDomain;
	ShaderOutputs outputs;
	std::vector<GraphPinReference> callStack;

	const auto diagnostic = ValidateShaderGraph(graph, registry, outputs);
	if (!diagnostic.Succeeded()) return diagnostic;

	std::string baseColor = "float4(1.0f, 1.0f, 1.0f, 1.0f)";
	std::string normal = "float3(0.0f, 0.0f, 1.0f)";
	std::string roughness = "gMaterial.roughness", metallic = "gMaterial.metallic", cavity = "gMaterial.cavity", opacityMask = "1.0f";
	bool baseColorLinked = false, normalLinked = false, roughnessLinked = false, metallicLinked = false, cavityLinked = false, maskLinked = false;
	const struct { const char* Pin; EGraphPinType Type; std::string* Expression; bool* Linked; } pins[] = {
		{ "baseColor", EGraphPinType::Float4, &baseColor, &baseColorLinked }, { "normal", EGraphPinType::Float3, &normal, &normalLinked },
		{ "roughness", EGraphPinType::Float, &roughness, &roughnessLinked }, { "metallic", EGraphPinType::Float, &metallic, &metallicLinked },
		{ "cavity", EGraphPinType::Float, &cavity, &cavityLinked }, { "opacityMask", EGraphPinType::Float, &opacityMask, &maskLinked } };
	for (const auto& pin : pins)
		if (auto result = ResolveLinkedOutput(graph, registry, outputs, pin.Pin, pin.Type, EShaderStage::Pixel, callStack, *pin.Expression, pin.Linked);
			!result.Succeeded())
			return result;
	const bool pbrLinked = roughnessLinked || metallicLinked || cavityLinked;

	std::string source = R"(#include "common.hlsli"
#include "decalProjection.hlsli"

Texture2D<float> gDepth : register(t0, space3); // G-Buffer 깊이(D32_FLOAT)
Texture2D gNormalCopy : register(t1, space3); // 데칼을 그리기 전 G-Buffer 법선

struct PS_INPUT
{
float4 Position : SV_POSITION;
};

// 그래프 노드가 읽는 픽셀 입력. 데칼 픽셀의 G-Buffer 표면으로 채우며 정점 색·인스턴스 값은 없다.
struct GraphDecalInput
{
float4 Position;
float3 WorldPos;
float3 Normal;
float2 TexCoord;
float2 TexCoord1;
float3 Tangent;
float4 Color;
float PickingId;
float NoDecals;
float4 CustomData;
};

struct PS_OUTPUT
{
float4 Diffuse : SV_TARGET0;
float4 Normal : SV_TARGET1;
float4 PBR : SV_TARGET2;
};

)" + BuildMaterialConstantsHlsl(BuildMaterialBufferLayout(graph)) + BuildGraphTextureHlsl(graph) + BuildGraphNodeHlsl(graph, EShaderStage::Pixel) + R"(
PS_OUTPUT main(PS_INPUT svInput)
{
const DecalPixel decal = ProjectDecalPixel(int2(svInput.Position.xy), gDepth, gNormalCopy);
GraphDecalInput input;
input.Position = svInput.Position;
input.WorldPos = decal.WorldPos;
input.Normal = decal.SurfaceNormal;
input.TexCoord = decal.UV;
input.TexCoord1 = decal.UV;
input.Tangent = decal.Tangent;
input.Color = float4(1.0f, 1.0f, 1.0f, 1.0f);
input.PickingId = 0.0f;
input.NoDecals = 0.0f;
input.CustomData = float4(0.0f, 0.0f, 0.0f, 0.0f);
)" + HoistedLocalsHlsl() + R"(
const float4 graphBaseColor = )" + baseColor + R"(;
const float opacity = saturate()" + (baseColorLinked ? "graphBaseColor.a" : "1.0f") + R"( * saturate()" + opacityMask +
		R"() * gDecal.BaseColor.a * decal.Fade);

PS_OUTPUT output;
output.Diffuse = float4(graphBaseColor.rgb * gDecal.BaseColor.rgb, )" + (baseColorLinked ? "opacity" : "0.0f") + R"();
bool normalValid;
const float3 decalNormal = DecalTangentToWorld(decal, )" + normal + R"(, normalValid);
output.Normal = float4(decalNormal * 0.5f + 0.5f, )" + (normalLinked ? "normalValid ? opacity : 0.0f" : "0.0f") + R"();
const float3 surface = float3()" + roughness + ", " + metallic + ", " + cavity + R"();
output.PBR = float4(clamp(surface, float3(0.04f, 0.0f, 0.0f), float3(1.0f, 1.0f, 1.0f)), )" + (pbrLinked ? "opacity" : "0.0f") + R"();
return output;
}
)";
	InjectWeatherOcclusionInclude(graph, source);
	outSource.swap(source);
	return {};
}

GraphDiagnostic ShaderGraphCompiler::GenerateTerrainMaterialHlsl(
	const Graph& graph, const GraphRegistry& registry, std::string& outSource)
{
	// 서브그래프 호출(G4c)은 펼친 그래프로 다시 부른다. 펼친 그래프에는 호출이 없다.
	if (graph.HasSubgraphCalls())
	{
		Graph expanded(EGraphDomain::Shader);
		if (const auto result = graph.ExpandSubgraphs(expanded); !result.Succeeded()) return result;
		return GenerateTerrainMaterialHlsl(expanded, registry, outSource);
	}
	const HoistScope hoistScope;
	const TerrainDomainScope terrainDomain;
	ShaderOutputs outputs;
	std::vector<GraphPinReference> callStack;

	const auto diagnostic = ValidateShaderGraph(graph, registry, outputs);
	if (!diagnostic.Succeeded()) return diagnostic;

	// 연결된 출력 핀만 그래프 식으로 바꾸고, 나머지는 기본값을 쓴다. 정점 입력 핀은 지형 정점 셰이더가 고정이라 읽지 않는다.
	const auto resolveIfLinked = [&](const char* pin, EGraphPinType type, std::string& expression, bool* linked = nullptr)
		{
			return ResolveLinkedOutput(graph, registry, outputs, pin, type, EShaderStage::Pixel, callStack, expression, linked);
		};

	// baseColor가 없으면 칠한 레이어 합성(지형의 기본 표면)
	std::string baseColor = "TerrainBlendLayers(terrainPixel)";
	if (auto result = resolveIfLinked(outputs.Color ? "color" : "baseColor", EGraphPinType::Float4, baseColor); !result.Succeeded())
		return result;

	std::string roughness = "gMaterial.roughness";
	std::string metallic = "gMaterial.metallic";
	std::string cavity = "gMaterial.cavity";
	std::string specular = "gMaterial.specularLevel";
	std::string ao = "gMaterial.ao";
	std::string emissive = "gMaterial.emissiveColor";
	std::string normalExpr;
	bool hasNormalLink = false;
	const struct { const char* Pin; EGraphPinType Type; std::string* Expression; bool* Linked; } pins[] = {
		{ "roughness", EGraphPinType::Float, &roughness, nullptr }, { "metallic", EGraphPinType::Float, &metallic, nullptr },
		{ "cavity", EGraphPinType::Float, &cavity, nullptr }, { "ao", EGraphPinType::Float, &ao, nullptr },
		{ "specular", EGraphPinType::Float, &specular, nullptr },
		{ "emissive", EGraphPinType::Float3, &emissive, nullptr }, { "normal", EGraphPinType::Float3, &normalExpr, &hasNormalLink } };
	for (const auto& pin : pins)
		if (auto result = resolveIfLinked(pin.Pin, pin.Type, *pin.Expression, pin.Linked); !result.Succeeded()) return result;

	const MaterialBufferLayout layout = BuildMaterialBufferLayout(graph);
	const std::string textureBlock = BuildGraphTextureHlsl(graph, false);
	// 그래프가 슬롯 0(materialSampler, s0 space1)을 쓰면 지형 공용 헤더가 같은 샘플러를 쓰게 한다(같은 레지스터 중복 선언 방지).
	const std::string samplerAlias = textureBlock.find("materialSampler") != std::string::npos
		? "#define TERRAIN_SAMPLER materialSampler\n" : "";

	std::string source = R"(#include "common.hlsli"
#include "shading_flags.hlsli"
#include "specularAA.hlsli"

// 지형 정점 셰이더(terrainVS)의 출력과 같아야 한다.
struct PS_INPUT
{
float4 Position : SV_POSITION;
float3 WorldPos : WORLD_POSITION;
float3 Normal : NORMAL;
float2 TexCoord : TEXCOORD0;
float3 Tangent : TANGENT;
float4 Color : COLOR0;
nointerpolation float PickingId : TEXCOORD5;
};

struct PS_OUTPUT
{
float4 Diffuse : SV_TARGET0;
float4 Normal : SV_TARGET1;
float4 PBR : SV_TARGET2;
float4 Emission : SV_TARGET3;
float Picking : SV_TARGET4;
float4 ShadingData : SV_TARGET5;
};

)" + BuildMaterialConstantsHlsl(layout) + textureBlock + samplerAlias + R"(#include "terrainLayers.hlsli"
#include "terrainPuddles.hlsli"
#include "surfaceAccumulation.hlsli"
)" + BuildGraphNodeHlsl(graph, EShaderStage::Pixel) + R"(
PS_OUTPUT main(PS_INPUT input)
{
PS_OUTPUT output;
const TerrainPixel terrainPixel = TerrainBeginPixel(input.WorldPos, normalize(input.Normal), input.TexCoord);
if (TerrainIsHole(terrainPixel)) clip(-1);
)" + HoistedLocalsHlsl() + R"(float4 diffuse = ()" + baseColor + R"() * input.Color;

)" + BuildNormalCalculationHlsl(normalExpr, hasNormalLink) + R"(
float roughness = clamp()" + roughness + R"(, 0.04f, 1.0f);
float metallic = saturate()" + metallic + R"();
float cavity = clamp()" + cavity + R"(, 0.0f, 1.0f);
float ao = clamp()" + ao + R"(, 0.0f, 1.0f);
float3 emission = )" + emissive + R"(;

uint defaultMeshFlags = FLAG_RECEIVE_SHADOWS | FLAG_RECEIVE_DECALS | FLAG_APPLY_SSAO;

ApplyWetTerrainSurface(terrainPixel, input.TexCoord, metallic, diffuse.rgb, roughness, N);
uint terrainShadingModel = SHADING_MODEL_DEFAULT_LIT;
float3 terrainShadingParams = gMaterial.shadingParams;
const float waterDryMask = 1.0f - SampleTerrainWaterAttribute(input.TexCoord);
ApplySurfaceAccumulation(input.WorldPos, N, diffuse.rgb, roughness, metallic,
	emission, terrainShadingModel, terrainShadingParams, waterDryMask);
output.Diffuse = diffuse;
output.Normal = float4(N * 0.5f + 0.5f, PackShadingData(terrainShadingModel, defaultMeshFlags));
output.PBR = float4(ApplySpecularAntiAliasing(roughness, N), metallic, cavity, ao);
output.Emission = float4(emission, 1.0f);
output.Picking = input.PickingId;
output.ShadingData = float4(terrainShadingParams, saturate()" + specular + R"());
return output;
}
)";

	InjectWeatherOcclusionInclude(graph, source);
	outSource.swap(source);
	return {};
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
