#include "ShaderGraphCompilerInternal.h"
#include <algorithm>
#include <sstream>

namespace Engine::ShaderGraphInternal
{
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
worldPosition.xyz += ComputeFoliageWindOffset(input.Position, worldPosition.xyz, g_Instances[instanceId], input.Color);

return mul(commonData.ViewProjection, worldPosition);
}
)";
	}
}

using namespace Engine::ShaderGraphInternal;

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
worldPosition.xyz += ComputeFoliageWindOffset(input.Position, worldPosition.xyz, g_Instances[instanceId], input.Color);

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
#include "surfaceAccumulation.hlsli"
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

const bool isGrass = input.GrassRoot.w > 0.0f;
const bool isTreeFoliage = !isGrass && dot(input.GrassRoot.xyz, input.GrassRoot.xyz) > 0.5f;
const bool isFoliageCard = isGrass || ((gMaterial.materialFlags >> MATERIAL_ALPHA_CUTOFF_SHIFT) != 0u);
uint defaultMeshFlags = FLAG_RECEIVE_SHADOWS | (isFoliageCard ? 0u : FLAG_APPLY_SSAO) | (input.NoDecals > 0.5f ? 0u : FLAG_RECEIVE_DECALS);
if (isGrass) defaultMeshFlags |= FLAG_FOLIAGE_TRANSMISSION;
if (isGrass || isTreeFoliage) defaultMeshFlags |= FLAG_FOLIAGE_WIND;

ApplyGrassClumpVariation(input.GrassRoot, input.GrassVariation, diffuse.rgb);
BlendGrassCardRoot(input.GrassRoot, input.CardHeight, diffuse.rgb, N, ao);
uint shadingModel = )" + std::string(aovPreview ? "SHADING_MODEL_UNLIT" : "GetMaterialShadingModel(gMaterial.materialFlags)") + R"(;
output.ShadingData = float4()" + shadingParams + R"(, saturate()" + specular + R"());
if (shadingModel != SHADING_MODEL_UNLIT)
{
    if (input.GrassRoot.w < 0.0f)
        ApplySkinnedSurfaceWetness(diffuse.rgb, roughness, metallic, input.GrassRoot, input.TexCoord, input.Color.a);
    else
        ApplySurfaceWetness(diffuse.rgb, roughness, metallic, input.WorldPos, normalize(input.Normal));

    const float foliageHeight = isGrass ? input.CardHeight : 1.0f;
    ApplySurfaceAccumulation(input.WorldPos, N, diffuse.rgb, roughness, metallic,
        emission, shadingModel, output.ShadingData.rgb, 1.0f, 0.0f, isFoliageCard, foliageHeight);
}
output.Diffuse = diffuse;
output.Normal = float4(N * 0.5f + 0.5f, PackShadingData(shadingModel, defaultMeshFlags));
output.PBR = float4(ApplySpecularAntiAliasing(roughness, N), metallic, cavity, ao);
output.Emission = float4(emission, 1.0f);
output.Picking = input.PickingId;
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
