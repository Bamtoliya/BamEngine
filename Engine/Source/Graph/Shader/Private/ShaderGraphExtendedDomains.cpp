#include "ShaderGraphCompilerInternal.h"
#include <algorithm>
#include <sstream>

using namespace Engine::ShaderGraphInternal;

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
