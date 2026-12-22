#include "ShaderGraphCompiler.h"
#include "ShaderNodeLibrary.h"
#include "MaterialInterface.h"
#include "Vertex.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <locale>
#include <stdexcept>
#include <initializer_list>
#include <source_location>
#include <vector>

namespace
{
	using namespace Engine;

	void Expect(bool condition, const char* message,
		const std::source_location& location = std::source_location::current())
	{
		if (!condition)
		{
			std::cerr << "[EXPECT] Line " << location.line() << ": " << message << '\n';
			throw std::runtime_error(message);
		}
	}

	void Accept(const GraphDiagnostic& result,
		const std::source_location& location = std::source_location::current())
	{
		if (!result.Succeeded())
		{
			std::cerr << "[ACCEPT] Line " << location.line() << ": " << result.Message << '\n';
			throw std::runtime_error(result.Message);
		}
	}

	GraphNodeId Add(Graph& graph, const GraphRegistry& registry, const char* type)
	{
		const auto result = graph.AddNode(registry, type);
		Accept(result);
		return result.Node;
	}

	void Reject(const Graph& graph, const GraphRegistry& registry, std::string& source, EGraphError code)
	{
		const auto previous = source;
		const auto generators = {
			&ShaderGraphCompiler::GenerateColorHlsl,
			&ShaderGraphCompiler::GenerateUnlitMaterialHlsl,
			&ShaderGraphCompiler::GenerateGBufferMaterialHlsl
		};

		for (const auto generate : generators)
		{
			const auto result = generate(graph, registry, source);
			Expect(!result.Succeeded() && result.Code == code, "Unexpected shader generation result.");
			Expect(source == previous, "Failed generation replaced the previous source.");
		}
	}

	struct CommaPunctuation final : std::numpunct<char>
	{
		char do_decimal_point() const override { return ','; }
	};

	struct LocaleScope
	{
		std::locale Previous;

#pragma push_macro("new")
#undef new
		LocaleScope()
			: Previous(std::locale::global(std::locale(std::locale::classic(), new CommaPunctuation))) {
		}
#pragma pop_macro("new")

		~LocaleScope() { std::locale::global(Previous); }
	};
}

int main()
{
	try
	{
		using namespace Engine;

		GraphRegistry registry;
		Accept(registry.RegisterBuiltins());

		// ── 1. ColorOutput 및 기존 Float4 연동 검증 ──
		Graph graph{ EGraphDomain::Shader };
		const auto output = Add(graph, registry, "Shader.ColorOutput");
		std::string source;

		Accept(ShaderGraphCompiler::GenerateColorHlsl(graph, registry, source));
		Expect(source.find("float4 main() : SV_Target0") != std::string::npos, "Missing pixel shader entry.");
		Expect(source.find(
			"return float4(1.00000000e+00f, 1.00000000e+00f, "
			"1.00000000e+00f, 1.00000000e+00f);") != std::string::npos, "Default color was incorrect.");

		const auto first = Add(graph, registry, "Core.Float4");
		const auto second = Add(graph, registry, "Core.Float4");

		Accept(graph.SetInputValue(registry, { first, "value" }, std::array<float, 4>{ 0.25f, -0.5f, 2.0f, 1.0f }));
		Accept(graph.SetInputValue(registry, { second, "value" }, std::array<float, 4>{ 7, 7, 7, 7 }));
		Accept(graph.SetInputValue(registry, { output, "color" }, std::array<float, 4>{ 9, 9, 9, 9 }));
		Accept(graph.Connect(registry, { first, "result" }, { second, "value" }));
		Accept(graph.Connect(registry, { second, "result" }, { output, "color" }));

		{
			LocaleScope locale;
			Accept(ShaderGraphCompiler::GenerateColorHlsl(graph, registry, source));
		}

		Expect(source.find(
			"return float4(2.50000000e-01f, -5.00000000e-01f, "
			"2.00000000e+00f, 1.00000000e+00f);") != std::string::npos,
			"Connection priority, color channels or decimal formatting was incorrect.");

		std::string materialSource;
		{
			LocaleScope locale;
			Accept(ShaderGraphCompiler::GenerateUnlitMaterialHlsl(graph, registry, materialSource));
		}

		Expect(materialSource.find(
			"float4(2.50000000e-01f, -5.00000000e-01f, 2.00000000e+00f, 1.00000000e+00f)") != std::string::npos,
			"Material generation changed the resolved color or decimal formatting.");

		// ── 2. 미지원 노드 및 다중 출력 노드 거부 검증 ──
		Accept(registry.Register({ "Test.UnsupportedShaderNode", { EGraphDomain::Shader }, {}, "Unsupported shader test node" }));
		const auto unsupported = Add(graph, registry, "Test.UnsupportedShaderNode");
		Reject(graph, registry, source, EGraphError::UnsupportedCompilation);
		Accept(graph.RemoveNode(unsupported));

		const auto extraOutput = Add(graph, registry, "Shader.ColorOutput");
		Reject(graph, registry, source, EGraphError::InvalidDocument);
		Accept(graph.RemoveNode(extraOutput));

		const auto extraMatOutput = Add(graph, registry, "Shader.MaterialOutput");
		Reject(graph, registry, source, EGraphError::InvalidDocument);
		Accept(graph.RemoveNode(extraMatOutput));

		Graph empty{ EGraphDomain::Shader };
		Reject(empty, registry, source, EGraphError::InvalidDocument);

		Graph logic{ EGraphDomain::Logic };
		Reject(logic, registry, source, EGraphError::UnsupportedDomain);

		// ── 3. MaterialOutput 및 채널 분리/결합 PBR G-Buffer 검증 ──
		Graph matGraph{ EGraphDomain::Shader };
		const auto matOutput = Add(matGraph, registry, "Shader.MaterialOutput");
		std::string gbufferSource;
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(matGraph, registry, gbufferSource));
		Expect(gbufferSource.find("GetMaterialShadingModel(gMaterial.materialFlags)") != std::string::npos,
			"G-Buffer must select the shading model from the material constants.");
		Expect(gbufferSource.find("SV_IsFrontFace") != std::string::npos &&
			gbufferSource.find("GrassCardFacingNormal(input.Normal, input.GrassRoot, isFrontFace)") != std::string::npos,
			"Surface graph must flip its shading normal on back faces.");
		Expect(gbufferSource.find("IsDistanceFadeDiscarded(fade, input.Position.xy)") != std::string::npos,
			"Surface graph must apply distance fade before writing the G-Buffer.");
		Expect(gbufferSource.find("BlendGrassCardRoot(input.GrassRoot, input.CardHeight, diffuse.rgb, N, ao)") != std::string::npos,
			"Surface graph must apply the grass root blend after evaluating material inputs.");
		Expect(gbufferSource.find("ApplyGrassClumpVariation(input.GrassRoot, input.GrassVariation, diffuse.rgb)") != std::string::npos,
			"Surface graph must vary grass albedo per clump.");
		Expect(gbufferSource.find("defaultMeshFlags |= FLAG_FOLIAGE_TRANSMISSION") != std::string::npos,
			"Surface graph must mark grass cards for foliage transmission.");
		Expect(gbufferSource.find("(isFoliageCard ? 0u : FLAG_APPLY_SSAO)") != std::string::npos,
			"Surface graph must exclude foliage cards from SSAO/RTAO.");
		Expect(gbufferSource.find("ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);") != std::string::npos,
			"Missing gMaterial ConstantBuffer declaration.");
		Expect(gbufferSource.find("gMaterial.baseColor") != std::string::npos, "Default baseColor Fast-Path was incorrect.");
		Expect(gbufferSource.find("gMaterial.roughness") != std::string::npos, "Default roughness Fast-Path was incorrect.");
		Expect(gbufferSource.find("gMaterial.metallic") != std::string::npos, "Default metallic Fast-Path was incorrect.");
		Expect(gbufferSource.find("gMaterial.cavity") != std::string::npos, "Default cavity Fast-Path was incorrect.");
		Expect(gbufferSource.find("gMaterial.ao") != std::string::npos, "Default ao Fast-Path was incorrect.");
		const auto makeEmissive = Add(matGraph, registry, "Math.MakeFloat3");
		const auto floatX = Add(matGraph, registry, "Core.Float");
		const auto floatY = Add(matGraph, registry, "Core.Float");
		const auto floatZ = Add(matGraph, registry, "Core.Float");
		Accept(matGraph.SetInputValue(registry, { floatX, "value" }, 0.125f));
		Accept(matGraph.SetInputValue(registry, { floatY, "value" }, 0.25f));
		Accept(matGraph.SetInputValue(registry, { floatZ, "value" }, 0.5f));
		Accept(matGraph.Connect(registry, { floatX, "result" }, { makeEmissive, "x" }));
		Accept(matGraph.Connect(registry, { floatY, "result" }, { makeEmissive, "y" }));
		Accept(matGraph.Connect(registry, { floatZ, "result" }, { makeEmissive, "z" }));
		Accept(matGraph.Connect(registry, { makeEmissive, "result" }, { matOutput, "emissive" }));
		const auto pbrConst = Add(matGraph, registry, "Core.Float4");
		const auto breakPbr = Add(matGraph, registry, "Math.BreakFloat4");
		Accept(matGraph.SetInputValue(registry, { pbrConst, "value" }, std::array<float, 4>{ 0.25f, 0.75f, 0.5f, 1.0f }));
		Accept(matGraph.Connect(registry, { pbrConst, "result" }, { breakPbr, "value" }));
		Accept(matGraph.Connect(registry, { breakPbr, "x" }, { matOutput, "roughness" }));
		Accept(matGraph.Connect(registry, { breakPbr, "y" }, { matOutput, "metallic" }));
		{
			LocaleScope locale;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(matGraph, registry, gbufferSource));
		}
		Expect(gbufferSource.find("float3(1.25000000e-01f, 2.50000000e-01f, 5.00000000e-01f)") != std::string::npos,
			"MakeFloat3 emissive connection failed.");
		Expect(gbufferSource.find("2.50000000e-01f") != std::string::npos, "BreakFloat4 x roughness failed.");
		Expect(gbufferSource.find("7.50000000e-01f") != std::string::npos, "BreakFloat4 y metallic failed.");

		// ── 3-1. 비주얼 스크립트와 공용인 노드: 셰이더 팔레트의 공용 노드는 모두 컴파일되고, 표의 식으로 내보낸다 ──
		for (const auto& type : registry.GetTypes(EGraphDomain::Shader))
		{
			const auto& domains = registry.Find(type)->Domains;
			if (std::find(domains.begin(), domains.end(), EGraphDomain::Logic) != domains.end() && !ShaderGraphCompiler::SupportsNode(type))
				throw std::runtime_error("Common node is not compiled by shader graphs: " + type);
		}
		{
			Graph commonGraph(EGraphDomain::Shader);
			const auto commonOutput = Add(commonGraph, registry, "Shader.MaterialOutput");
			const auto vector = Add(commonGraph, registry, "Core.Float3");
			const auto z = Add(commonGraph, registry, "Math.ZFloat3");
			const auto floor = Add(commonGraph, registry, "Math.FloorFloat");
			const auto greater = Add(commonGraph, registry, "Math.GreaterFloat");
			const auto select = Add(commonGraph, registry, "Logic.SelectFloat");
			Accept(commonGraph.SetInputValue(registry, { vector, "value" }, std::array<float, 3>{ 0.0f, 0.0f, 1.5f }));
			Accept(commonGraph.SetInputValue(registry, { select, "true" }, 0.75f));
			Accept(commonGraph.Connect(registry, { vector, "result" }, { z, "value" }));
			Accept(commonGraph.Connect(registry, { z, "result" }, { floor, "value" }));
			Accept(commonGraph.Connect(registry, { floor, "result" }, { greater, "a" }));
			Accept(commonGraph.Connect(registry, { greater, "result" }, { select, "condition" }));
			Accept(commonGraph.Connect(registry, { select, "result" }, { commonOutput, "roughness" }));
			std::string commonSource;
			{
				LocaleScope locale;
				Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(commonGraph, registry, commonSource));
			}
			const std::string roughnessPrefix = "float roughness = ";
			const auto roughnessStart = commonSource.find(roughnessPrefix);
			Expect(roughnessStart != std::string::npos, "Common logic nodes did not emit a roughness expression.");
			const auto roughnessEnd = commonSource.find('\n', roughnessStart);
			const auto roughnessLine = commonSource.substr(roughnessStart, roughnessEnd - roughnessStart);
			const std::string expectedRoughness =
				"float roughness = clamp((bool(((((floor((((float3(0.00000000e+00f, 0.00000000e+00f, 1.50000000e+00f)).z)))))"
				" > (0.00000000e+00f)))) ? (7.50000000e-01f) : (0.00000000e+00f)), 0.04f, 1.0f);";
			if (roughnessLine != expectedRoughness)
				std::cerr << "Expected: " << expectedRoughness << "\nActual:   " << roughnessLine << '\n';
			Expect(roughnessLine == expectedRoughness, "Common logic nodes were not emitted as the expected HLSL expression.");
		}

		// ── 4. MaterialOutput VS (WorldPositionOffset) 검증 ──
		std::string vsSource;
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(matGraph, registry, vsSource));
		Expect(vsSource.find("output.DistanceFade = g_Instances[instanceId].PickingData.z;") != std::string::npos,
			"Surface graph must forward the per-instance distance fade.");
		Expect(vsSource.find("output.CardHeight = GrassHeight(input.Position.y, instance.CustomData, input.TexCoord.y);") != std::string::npos,
			"Surface graph must use the authored card height (or the model grass height) independently of custom UV outputs.");
		Expect(vsSource.find("output.GrassVariation = BuildGrassClumpVariation(world, instance.CustomData);") != std::string::npos,
			"Surface graph must forward the per-clump variation.");
		Expect(vsSource.find("GetFoliageWorldMatrix(instance)") != std::string::npos &&
			vsSource.find("GetFoliageLocalNormal(input.Position, input.Normal, instance)") != std::string::npos,
			"Surface graph vertex shaders must use the shared foliage billboard and canopy transformations.");
		Expect(vsSource.find("float3 worldPosOffset = float3(0.0f, 0.0f, 0.0f);") != std::string::npos &&
			vsSource.find("worldPosition.xyz += worldPosOffset;") != std::string::npos,
			"Default worldPositionOffset expression was incorrect.");
		Graph uvFallbackGraph{ EGraphDomain::Shader };
		Add(uvFallbackGraph, registry, "Shader.MaterialOutput");
		const auto fallbackReconciliation = uvFallbackGraph.Reconcile(registry);
		Expect(fallbackReconciliation.InjectedDefaults > 0, "Graph schema defaults were not reconciled.");
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(uvFallbackGraph, registry, vsSource));
		Expect(vsSource.find("output.TexCoord = input.TexCoord;") != std::string::npos,
			"Unconnected customUV0 must preserve the mesh UV after schema defaults are reconciled.");
		Expect(vsSource.find("output.TexCoord1 = input.TexCoord1;") != std::string::npos,
			"Unconnected customUV1 must preserve mesh UV1 after schema defaults are reconciled.");
		const auto& vertexElements = VertexMaterial::Layout.elements;
		Expect(std::any_of(vertexElements.begin(), vertexElements.end(), [](const auto& element) {
			return element.semanticName == "TEXCOORD" && element.semanticIndex == 1 &&
				element.offset == offsetof(VertexMaterial, texCoord1);
		}), "Material vertex layout must expose a distinct mesh UV1.");

		const auto wpoConst = Add(matGraph, registry, "Core.Float3");
		Accept(matGraph.SetInputValue(registry, { wpoConst, "value" }, std::array<float, 3>{ 0.0f, 1.0f, 0.0f }));
		Accept(matGraph.Connect(registry, { wpoConst, "result" }, { matOutput, "worldPositionOffset" }));
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(matGraph, registry, vsSource));
		std::string shadowWindSource;
		Accept(ShaderGraphCompiler::GenerateShadowDepthMaterialVS(matGraph, registry, shadowWindSource));
		const std::string windOffsetCall = "ComputeFoliageWindOffset(input.Position, worldPosition.xyz, g_Instances[instanceId], input.Color)";
		Expect(vsSource.find(windOffsetCall) != std::string::npos && shadowWindSource.find(windOffsetCall) != std::string::npos,
			"Geometry and graph WPO shadow shaders must apply the same engine foliage displacement.");
		Expect(vsSource.find("float3(0.00000000e+00f, 1.00000000e+00f, 0.00000000e+00f)") != std::string::npos,
			"Connected worldPositionOffset expression was incorrect.");

		const auto meshUv = Add(matGraph, registry, "Shader.TexCoord0");
		const auto uvScale = Add(matGraph, registry, "Math.MultiplyFloat2");
		const auto uvOffset = Add(matGraph, registry, "Math.AddFloat2");
		Accept(matGraph.SetInputValue(registry, { uvScale, "b" }, std::array<float, 2>{ 2.0f, 3.0f }));
		Accept(matGraph.SetInputValue(registry, { uvOffset, "b" }, std::array<float, 2>{ 0.25f, 0.5f }));
		Accept(matGraph.Connect(registry, { meshUv, "uv" }, { uvScale, "a" }));
		Accept(matGraph.Connect(registry, { uvScale, "result" }, { uvOffset, "a" }));
		Accept(matGraph.Connect(registry, { uvOffset, "result" }, { matOutput, "customUV0" }));
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(matGraph, registry, vsSource));
		Expect(vsSource.find(
			"output.TexCoord = ((input.TexCoord * float2(2.00000000e+00f, 3.00000000e+00f)) + "
			"float2(2.50000000e-01f, 5.00000000e-01f));") != std::string::npos,
			"Vertex-stage UV scale and offset were not forwarded through TEXCOORD0.");

		std::string matPsSource;
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(matGraph, registry, matPsSource));
		Expect(matPsSource.find("Texture2D diffuseMap : register(t0, space1);") != std::string::npos &&
			matPsSource.find("diffuseMap.Sample(materialSampler, input.TexCoord)") != std::string::npos,
			"Generated GBuffer PS must sample the material diffuse texture using interpolated UV0.");
		Expect(matPsSource.find("ApplySurfaceWetness(diffuse.rgb, roughness, metallic, input.WorldPos, normalize(input.Normal))") != std::string::npos,
			"Generated mesh GBuffer shaders must apply scene surface wetness.");
		const auto litGuard = matPsSource.find("if (shadingModel != SHADING_MODEL_UNLIT)");
		const auto wetness = matPsSource.find("ApplySurfaceWetness(");
		const auto accumulation = matPsSource.find("ApplySurfaceAccumulation(input.WorldPos, N, diffuse.rgb, roughness, metallic,");
		const auto normalOutput = matPsSource.find("PackShadingData(shadingModel, defaultMeshFlags)");
		Expect(matPsSource.find("#include \"surfaceAccumulation.hlsli\"") != std::string::npos &&
			litGuard < wetness && wetness < accumulation && accumulation < normalOutput && normalOutput != std::string::npos,
			"Lit mesh shaders must accumulate snow and ash after wetness and before packing the shading model.");
		Expect(matPsSource.find("output.ShadingData = float4(") < accumulation &&
			matPsSource.find("output.ShadingData = float4(", accumulation) == std::string::npos &&
			matPsSource.find("emission, shadingModel, output.ShadingData.rgb, 1.0f, 0.0f, isFoliageCard, foliageHeight)") != std::string::npos,
			"Accumulation must update emission and RT5 RGB without overwriting the graph specular level.");
		Expect(matPsSource.find("isGrass || ((gMaterial.materialFlags >> MATERIAL_ALPHA_CUTOFF_SHIFT) != 0u)") != std::string::npos &&
			matPsSource.find("isGrass ? input.CardHeight : 1.0f") != std::string::npos,
			"Generated shaders must use the same grass and foliage accumulation inputs as the mesh GBuffer.");
		std::string transparentPsSource;
		Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(matGraph, registry, transparentPsSource));
		Expect(transparentPsSource.find("diffuseMap.Sample(materialSampler, input.TexCoord)") != std::string::npos,
			"Generated ForwardTransparent PS must sample the material diffuse texture using interpolated UV0.");
		const auto meshUv1 = Add(matGraph, registry, "Shader.TexCoord1");
		const auto uv1Scale = Add(matGraph, registry, "Math.MultiplyFloat2");
		Accept(matGraph.SetInputValue(registry, { uv1Scale, "b" }, std::array<float, 2>{ 4.0f, 5.0f }));
		Accept(matGraph.Connect(registry, { meshUv1, "uv" }, { uv1Scale, "a" }));
		Accept(matGraph.Connect(registry, { uv1Scale, "result" }, { matOutput, "customUV1" }));
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(matGraph, registry, vsSource));
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(matGraph, registry, matPsSource));
		Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(matGraph, registry, transparentPsSource));
		Expect(vsSource.find("output.TexCoord1 = (input.TexCoord1 * float2(4.00000000e+00f, 5.00000000e+00f));") != std::string::npos,
			"Connected customUV1 must transform mesh UV1.");
		Expect(vsSource.find("output.TexCoord = ((input.TexCoord *") != std::string::npos,
			"Custom UV1 must not replace the custom UV0 expression.");
		for (const auto* shader : { &vsSource, &matPsSource, &transparentPsSource })
			Expect(shader->find("float2 TexCoord1 : TEXCOORD1;") != std::string::npos,
				"Generated material stages must declare the TEXCOORD1 interface.");
		const auto firstUv1 = vsSource.find("float2 TexCoord1 : TEXCOORD1;");
		Expect(vsSource.find("float2 TexCoord1 : TEXCOORD1;", firstUv1 + 1) != std::string::npos,
			"Generated vertex shader must expose UV1 in both input and output.");

		Graph textureGraph{ EGraphDomain::Shader };
		const auto textureOutput = Add(textureGraph, registry, "Shader.MaterialOutput");
		const auto sample = Add(textureGraph, registry, "Shader.TextureSample");
		Accept(textureGraph.Connect(registry, { sample, "rgba" }, { textureOutput, "baseColor" }));
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(textureGraph, registry, matPsSource));
		Expect(matPsSource.find("SampleGraphTexture0(input.TexCoord)") != std::string::npos &&
			matPsSource.find("diffuse *= diffuseMap.Sample") == std::string::npos,
			"Explicit diffuse sampling must default to UV0 and must not multiply by slot 0 twice.");

		const auto textureUv1 = Add(textureGraph, registry, "Shader.TexCoord1");
		Accept(textureGraph.Connect(registry, { textureUv1, "uv" }, { sample, "uv" }));
		Accept(textureGraph.SetInputValue(registry, { sample, "slot" }, std::int64_t{ 2 }));
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(textureGraph, registry, matPsSource));
		Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(textureGraph, registry, transparentPsSource));
		for (const auto* shader : { &matPsSource, &transparentPsSource })
			Expect(shader->find("register(t2, space1)") != std::string::npos &&
				shader->find("register(s2, space1)") != std::string::npos &&
				shader->find("SampleGraphTexture2(input.TexCoord1)") != std::string::npos,
				"Texture sample must use the selected material slot and connected UV in both pixel shaders.");
		Accept(textureGraph.Connect(registry, { sample, "normal" }, { textureOutput, "normal" }));
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(textureGraph, registry, matPsSource));
		Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(textureGraph, registry, transparentPsSource));
		for (const auto* shader : { &matPsSource, &transparentPsSource })
			Expect(shader->find("SampleGraphTextureNormal2(input.TexCoord1)") != std::string::npos &&
				shader->find("IsBC5MaterialTexture(gMaterial.materialFlags, 2u)") != std::string::npos &&
				shader->find("SampleGraphTexture2(input.TexCoord1)") != std::string::npos,
				"Texture Sample Normal must decode the selected slot without changing raw color sampling.");
		// 슬롯 7: 존재 비트는 1<<4(HasRoughnessMap 자리), BC5 판정은 슬롯 번호로 한다.
		Accept(textureGraph.SetInputValue(registry, { sample, "slot" }, std::int64_t{ 7 }));
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(textureGraph, registry, matPsSource));
		Expect(matPsSource.find("register(t7, space1)") != std::string::npos &&
			matPsSource.find("register(s7, space1)") != std::string::npos &&
			matPsSource.find("materialFlags & " + std::to_string(MaterialTextureFlag(7)) + "u") != std::string::npos &&
			matPsSource.find("IsBC5MaterialTexture(gMaterial.materialFlags, 7u)") != std::string::npos,
			"Texture slot 7 must bind t7/s7 and test the slot 7 availability bit.");
		Accept(textureGraph.SetInputValue(registry, { sample, "slot" }, std::int64_t{ 8 }));
		Expect(!ShaderGraphCompiler::GenerateGBufferMaterialHlsl(textureGraph, registry, matPsSource).Succeeded(),
			"Texture sample accepted a slot outside the supported material flags.");
		Accept(textureGraph.SetInputValue(registry, { sample, "slot" }, std::int64_t{ 0 }));
		const auto sampleChannels = Add(textureGraph, registry, "Math.BreakFloat4");
		const auto position = Add(textureGraph, registry, "Math.MakeFloat3");
		Accept(textureGraph.Connect(registry, { sample, "rgba" }, { sampleChannels, "value" }));
		Accept(textureGraph.Connect(registry, { sampleChannels, "x" }, { position, "x" }));
		Accept(textureGraph.Connect(registry, { position, "result" }, { textureOutput, "worldPositionOffset" }));
		Expect(!ShaderGraphCompiler::GenerateGBufferMaterialVS(textureGraph, registry, vsSource).Succeeded(),
			"Pixel-only texture sampling must be rejected through vertex-stage intermediate nodes.");

		// ── 5. 동적 MaterialBufferLayout (16바이트 패킹) 및 커스텀 파라미터(Variable.Get.*) 검증 ──
		Graph dynGraph{ EGraphDomain::Shader };
		const auto dynOutput = Add(dynGraph, registry, "Shader.MaterialOutput");
		Accept(dynGraph.AddVariable(registry, { "DissolveProgress", EGraphPinType::Float, 0.35f }));
		Accept(dynGraph.AddVariable(registry, { "UVTiling", EGraphPinType::Float2, std::array<float, 2>{ 2.0f, 3.0f } }));
		Accept(dynGraph.AddVariable(registry, { "TintRgb", EGraphPinType::Float3, std::array<float, 3>{ 0.2f, 0.4f, 0.8f } }));

		const MaterialBufferLayout dynLayout = ShaderGraphCompiler::BuildMaterialBufferLayout(dynGraph);
		Expect(dynLayout.Entries.size() == 3, "Dynamic layout entry count mismatch.");
		Expect(dynLayout.TotalBufferSize == 96, "Dynamic layout total size must be 96 bytes (64-byte MaterialConstants, 16-byte aligned).");
		const auto* eDissolve = dynLayout.Find("dissolveprogress");
		const auto* eTiling = dynLayout.Find("UVTiling");
		const auto* eTint = dynLayout.Find("TintRgb");
		Expect(eDissolve && eDissolve->Offset == 64 && eDissolve->Size == 4, "DissolveProgress offset/size mismatch.");
		Expect(eTiling && eTiling->Offset == 68 && eTiling->Size == 8, "UVTiling offset/size mismatch.");
		Expect(eTint && eTint->Offset == 80 && eTint->Size == 12, "TintRgb 16-byte boundary jump offset mismatch.");

		const auto getDissolve = Add(dynGraph, registry, "Variable.Get.DissolveProgress");
		const auto getTiling = Add(dynGraph, registry, "Variable.Get.UVTiling");
		const auto getTint = Add(dynGraph, registry, "Variable.Get.TintRgb");
		const auto dynMeshUv = Add(dynGraph, registry, "Shader.TexCoord0");
		const auto dynUvScale = Add(dynGraph, registry, "Math.MultiplyFloat2");
		Accept(dynGraph.Connect(registry, { getDissolve, "value" }, { dynOutput, "roughness" }));
		Accept(dynGraph.Connect(registry, { dynMeshUv, "uv" }, { dynUvScale, "a" }));
		Accept(dynGraph.Connect(registry, { getTiling, "value" }, { dynUvScale, "b" }));
		Accept(dynGraph.Connect(registry, { dynUvScale, "result" }, { dynOutput, "customUV0" }));
		Accept(dynGraph.Connect(registry, { getTint, "value" }, { dynOutput, "worldPositionOffset" }));

		std::string dynPsSource;
		std::string dynVsSource;
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(dynGraph, registry, dynPsSource));
		Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(dynGraph, registry, dynVsSource));
		Expect(dynPsSource.find("float custom_DissolveProgress;") != std::string::npos, "Missing custom_DissolveProgress in PS cbuffer.");
		Expect(dynPsSource.find("float2 custom_UVTiling;") != std::string::npos, "Missing custom_UVTiling in PS cbuffer.");
		Expect(dynPsSource.find("float3 custom_TintRgb;") != std::string::npos, "Missing custom_TintRgb in PS cbuffer.");
		Expect(dynPsSource.find("float  _pad0;") != std::string::npos, "Missing explicit 16-byte alignment padding in PS cbuffer.");
		Expect(dynPsSource.find("float3 shadingParams;\nfloat  specularLevel;\nfloat custom_DissolveProgress;") != std::string::npos,
			"Graph cbuffer must declare the 64-byte MaterialConstants before custom parameters.");
		Expect(dynPsSource.find("float4 ShadingData : SV_TARGET5;") != std::string::npos &&
			dynPsSource.find("output.ShadingData = float4(gMaterial.shadingParams, saturate(gMaterial.specularLevel));") != std::string::npos,
			"G-Buffer graph PS must write RT5 shading data from the material constants.");
		Expect(dynPsSource.find("gMaterial.custom_DissolveProgress") != std::string::npos, "Variable.Get.DissolveProgress PS reference missing.");
		Expect(dynVsSource.find("gMaterial.custom_TintRgb") != std::string::npos, "Variable.Get.TintRgb VS reference missing.");
		Expect(dynVsSource.find("output.TexCoord = (input.TexCoord * gMaterial.custom_UVTiling);") != std::string::npos,
			"Variable.Get.UVTiling must be available to the custom UV vertex stage.");

		// G8 2단계: specular 핀이 G-Buffer RT5.a(Specular Level)로 간다.
		{
			Graph specGraph{ EGraphDomain::Shader };
			const auto specOutput = Add(specGraph, registry, "Shader.SurfaceOutput");
			Accept(specGraph.AddVariable(registry, { "Spec", EGraphPinType::Float, 0.25f }));
			const auto getSpec = Add(specGraph, registry, "Variable.Get.Spec");
			Accept(specGraph.Connect(registry, { getSpec, "value" }, { specOutput, "specular" }));
			std::string specPs;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(specGraph, registry, specPs));
			const auto line = specPs.find("output.ShadingData = float4(gMaterial.shadingParams, saturate(");
			Expect(line != std::string::npos && specPs.find("custom_Spec", line) < specPs.find('\n', line),
				"A linked specular pin must drive the RT5 Specular Level.");
			Expect(specPs.find("output.ShadingData = float4(gMaterial.shadingParams,") != std::string::npos,
				"Without linked shading model pins the RT5 rgb must come from the material constants.");

			// 3단계: 모델별 핀은 셰이딩 모델에 따라 RT5 rgb를 고른다.
			Accept(specGraph.Connect(registry, { getSpec, "value" }, { specOutput, "clearCoat" }));
			std::string coatPs;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(specGraph, registry, coatPs));
			const auto coatLine = coatPs.find("output.ShadingData = float4((shadingModel == SHADING_MODEL_SUBSURFACE ?");
			Expect(coatLine != std::string::npos && coatPs.find("SHADING_MODEL_CLEAR_COAT ? float3(saturate(", coatLine) != std::string::npos,
				"A linked clear coat pin must select RT5 rgb by shading model.");
		}

		// G12: 이방성. 세기 핀은 Anisotropic 모델의 RT5 r, 결 방향은 접선 회전각(RT5 g)으로 간다.
		{
			Graph anisoGraph{ EGraphDomain::Shader };
			const auto out = Add(anisoGraph, registry, "Shader.SurfaceOutput");
			std::string ps;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(anisoGraph, registry, ps));
			Expect(ps.find("#include \"anisotropy.hlsli\"") != std::string::npos &&
				ps.find("output.ShadingData.g = EncodeAnisotropyAngle(N, input.Tangent);") != std::string::npos &&
				ps.find("output.ShadingData = float4(gMaterial.shadingParams,") != std::string::npos,
				"Without anisotropy links the Anisotropic model must use the material strength and the mesh tangent.");

			const auto strength = Add(anisoGraph, registry, "Core.Float");
			const auto direction = Add(anisoGraph, registry, "Math.MakeFloat3");
			Accept(anisoGraph.SetInputValue(registry, { strength, "value" }, 0.8f));
			Accept(anisoGraph.Connect(registry, { strength, "result" }, { out, "anisotropy" }));
			Accept(anisoGraph.Connect(registry, { direction, "result" }, { out, "anisotropyDirection" }));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(anisoGraph, registry, ps));
			Expect(ps.find("SHADING_MODEL_ANISOTROPIC ? float3(clamp(") != std::string::npos &&
				ps.find("EncodeAnisotropyAngle(N, AnisotropyTangentToWorld(") != std::string::npos,
				"Linked anisotropy pins must drive RT5 r and the tangent-space grain direction.");
		}

		// G10a: 그래프 입력 노드(카메라 위치, 벡터 변환, 오브젝트 위치, 씬 깊이·깊이 페이드)
		{
			Graph inputGraph{ EGraphDomain::Shader };
			const auto out = Add(inputGraph, registry, "Shader.MaterialOutput");
			const auto camera = Add(inputGraph, registry, "Shader.CameraPosition");
			const auto transform = Add(inputGraph, registry, "Shader.TransformVector");
			Accept(inputGraph.SetInputValue(registry, { transform, "space" }, std::int64_t{ 1 }));
			Accept(inputGraph.SetInputValue(registry, { transform, "isPosition" }, true));
			Accept(inputGraph.Connect(registry, { camera, "position" }, { transform, "value" }));
			Accept(inputGraph.Connect(registry, { transform, "result" }, { out, "emissive" }));
			std::string ps;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(inputGraph, registry, ps));
			const auto call = ps.find("GraphTransformVector(");
			const auto callEnd = ps.find(';', call);
			Expect(call != std::string::npos && ps.find("commonData.CameraPos", call) < callEnd &&
				ps.find("== 0 ? commonData.View : commonData.InvView, bool(", call) < callEnd && ps.find("1u", call) < callEnd,
				"Transform Vector must pass the view or inverse view matrix and the position flag.");

			const auto object = Add(inputGraph, registry, "Shader.ObjectPosition");
			Accept(inputGraph.Connect(registry, { object, "position" }, { out, "worldPositionOffset" }));
			std::string vs;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(inputGraph, registry, vs));
			Expect(vs.find("float3(world[0][3], world[1][3], world[2][3])") != std::string::npos,
				"Object Position must read the instance world matrix translation in the vertex shader.");
			Accept(inputGraph.RemoveNode(transform)); // emissive 입력을 비운다(데이터 입력은 연결 하나)
			Accept(inputGraph.Connect(registry, { object, "position" }, { out, "emissive" }));
			const auto objectInPixel = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(inputGraph, registry, ps);
			Expect(!objectInPixel.Succeeded() && objectInPixel.Message == "GRAPH_ERROR_SHADER_NODE_VERTEX_ONLY",
				"Object Position must be rejected in the pixel stage.");

			Graph depthGraph{ EGraphDomain::Shader };
			const auto depthOut = Add(depthGraph, registry, "Shader.MaterialOutput");
			const auto fade = Add(depthGraph, registry, "Shader.DepthFade");
			Accept(depthGraph.Connect(registry, { fade, "fade" }, { depthOut, "ao" }));
			const auto fadeInGBuffer = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(depthGraph, registry, ps);
			Expect(!fadeInGBuffer.Succeeded() && fadeInGBuffer.Message == "GRAPH_ERROR_SHADER_FORWARD_TRANSPARENT_ONLY",
				"Depth Fade must be rejected outside the ForwardTransparent pass.");
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(depthGraph, registry, ps));
			Expect(ps.find("GraphDepthFade(screenUV, input.WorldPos, ") != std::string::npos &&
				ps.find("Texture2D<float> g_SceneDepth : register(t4, space3);") != std::string::npos,
				"Depth Fade must read the G-Buffer position pass texture in the ForwardTransparent PS.");
			const auto sceneDepth = Add(depthGraph, registry, "Shader.SceneDepth");
			Accept(depthGraph.RemoveNode(fade));
			Accept(depthGraph.Connect(registry, { sceneDepth, "depth" }, { depthOut, "ao" }));
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(depthGraph, registry, ps));
			Expect(ps.find("GraphSceneDepth(screenUV)") != std::string::npos, "Scene Depth must default to the pixel's screen UV.");
		}

		// G10b: 큐브·3D 텍스처 샘플은 슬롯을 그 형식으로 선언하고 2D 샘플과 슬롯을 나누지 않는다.
		{
			Graph kindGraph{ EGraphDomain::Shader };
			const auto out = Add(kindGraph, registry, "Shader.MaterialOutput");
			const auto cube = Add(kindGraph, registry, "Shader.TextureSampleCube");
			const auto volume = Add(kindGraph, registry, "Shader.TextureSample3D");
			Accept(kindGraph.SetInputValue(registry, { volume, "slot" }, std::int64_t{ 2 }));
			const auto multiply = Add(kindGraph, registry, "Math.MultiplyFloat4");
			Accept(kindGraph.Connect(registry, { cube, "rgba" }, { multiply, "a" }));
			Accept(kindGraph.Connect(registry, { volume, "rgba" }, { multiply, "b" }));
			Accept(kindGraph.Connect(registry, { multiply, "result" }, { out, "baseColor" }));
			std::string ps;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(kindGraph, registry, ps));
			Expect(ps.find("TextureCube graphTexture1 : register(t1, space1);") != std::string::npos &&
				ps.find("Texture3D graphTexture2 : register(t2, space1);") != std::string::npos &&
				ps.find("SampleGraphTexture1(") == std::string::npos && ps.find("GraphSampleCube(graphTexture1") != std::string::npos,
				"Cube and 3D samples must declare their slot type and skip the 2D sample helpers.");
			const auto descriptors = ShaderGraphCompiler::CollectTextureDescriptors(kindGraph);
			Expect(descriptors.size() == 2 && descriptors[0].Slot == 1 && descriptors[1].Slot == 2,
				"Cube and 3D slots must be collected as material texture bindings.");

			const auto flat = Add(kindGraph, registry, "Shader.TextureSample");
			Accept(kindGraph.SetInputValue(registry, { flat, "slot" }, std::int64_t{ 1 }));
			Accept(kindGraph.RemoveNode(volume));
			Accept(kindGraph.Connect(registry, { flat, "rgba" }, { multiply, "b" }));
			const auto shared = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(kindGraph, registry, ps);
			Expect(!shared.Succeeded() && shared.Message == "GRAPH_ERROR_SHADER_TEXTURE_SLOT_TYPE_CONFLICT",
				"A cube slot shared with a 2D Texture Sample must be rejected.");

			Graph arrayGraph{ EGraphDomain::Shader };
			const auto arrayOut = Add(arrayGraph, registry, "Shader.MaterialOutput");
			const auto layered = Add(arrayGraph, registry, "Shader.TextureSampleArray");
			Accept(arrayGraph.SetInputValue(registry, { layered, "slot" }, std::int64_t{ 3 }));
			Accept(arrayGraph.SetInputValue(registry, { layered, "layer" }, 2.0f));
			Accept(arrayGraph.Connect(registry, { layered, "rgba" }, { arrayOut, "baseColor" }));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(arrayGraph, registry, ps));
			Expect(ps.find("Texture2DArray graphTexture3 : register(t3, space1);") != std::string::npos &&
				ps.find("GraphSampleArray(graphTexture3, graphSampler3, ") != std::string::npos,
				"Texture Sample Array must declare a Texture2DArray slot and pass uv and layer.");
		}

		// G11: 데칼 도메인. 연결한 출력의 타깃만 섞고, 인스턴스 값을 읽는 노드는 오류.
		{
			Graph decalGraph{ EGraphDomain::Shader };
			const auto out = Add(decalGraph, registry, "Shader.MaterialOutput");
			const auto sample = Add(decalGraph, registry, "Shader.TextureSample");
			Accept(decalGraph.Connect(registry, { sample, "rgba" }, { out, "baseColor" }));
			std::string ps;
			Accept(ShaderGraphCompiler::GenerateDecalMaterialHlsl(decalGraph, registry, ps));
			Expect(ps.find("#include \"decalProjection.hlsli\"") != std::string::npos &&
				ps.find("ProjectDecalPixel(int2(svInput.Position.xy), gDepth, gNormalCopy)") != std::string::npos &&
				ps.find("input.TexCoord = decal.UV;") != std::string::npos,
				"The decal PS must project the G-Buffer surface and feed the decal UV to graph nodes.");
			Expect(ps.find("output.Diffuse = float4(graphBaseColor.rgb * gDecal.BaseColor.rgb, opacity);") != std::string::npos &&
				ps.find("output.Normal = float4(decalNormal * 0.5f + 0.5f, 0.0f);") != std::string::npos &&
				ps.find("SV_TARGET5") == std::string::npos,
				"A decal must blend only the targets whose outputs are linked and never write shading data.");

			const auto custom = Add(decalGraph, registry, "Shader.InstanceCustomData");
			const auto split = Add(decalGraph, registry, "Math.BreakFloat4");
			Accept(decalGraph.Connect(registry, { custom, "data" }, { split, "value" }));
			Accept(decalGraph.Connect(registry, { split, "x" }, { out, "roughness" }));
			const auto instance = ShaderGraphCompiler::GenerateDecalMaterialHlsl(decalGraph, registry, ps);
			Expect(!instance.Succeeded() && instance.Message == "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE",
				"A decal has no instance data, so Instance Custom Data must be rejected.");
		}

		// G9: 반투명 투과. 두께를 연결해야 굴절·흡수를 만들고, 연결이 없으면 생성 HLSL은 그대로다.
		{
			Graph glassGraph{ EGraphDomain::Shader };
			const auto out = Add(glassGraph, registry, "Shader.MaterialOutput");
			std::string ps;
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(glassGraph, registry, ps));
			Expect(ps.find("transmission.hlsli") == std::string::npos && ps.find("g_SceneColorMips") == std::string::npos &&
				ps.find("if (alpha < 0.001f) discard;") != std::string::npos &&
				ps.find("return float4(litColor, alpha);") != std::string::npos,
				"A transparent graph without a thickness link must keep the pre-G9 alpha output.");

			const auto thickness = Add(glassGraph, registry, "Core.Float");
			const auto tint = Add(glassGraph, registry, "Math.MakeFloat3");
			Accept(glassGraph.SetInputValue(registry, { thickness, "value" }, 0.02f));
			Accept(glassGraph.Connect(registry, { thickness, "result" }, { out, "thickness" }));
			Accept(glassGraph.Connect(registry, { tint, "result" }, { out, "absorptionColor" }));
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(glassGraph, registry, ps));
			Expect(ps.find("#include \"transmission.hlsli\"") != std::string::npos &&
				ps.find("#include \"aerialPerspective.hlsli\"") != std::string::npos &&
				ps.find("RefractedScreenUV(input.WorldPos, refractNormal, viewDir, 1.5f, graphThickness, commonData.ViewProjection, screenUV)") != std::string::npos &&
				ps.find("BeerTransmittance(") != std::string::npos &&
				ps.find("float3 finalColor = lerp(transmitted, litColor, alpha);") != std::string::npos &&
				ps.find("ApplyAerialPerspective(finalColor, input.WorldPos, commonData.CameraPos, gTranslucentAtmosphere.Aerial, g_SceneColorSampler, transmitted, alpha)") != std::string::npos &&
				ps.find("return float4(finalColor, 1.0f);") != std::string::npos &&
				ps.find("if (alpha < 0.001f) discard;") == std::string::npos,
				"A linked thickness must refract with the default IOR, absorb with the linked color and keep fully transparent pixels.");
			Expect(ps.find("Texture2D g_SceneColorMips : register(t18, space3);") != std::string::npos &&
				ps.find("SampleSceneColorRough(refractedUV, screenUV, gMaterial.roughness)") != std::string::npos,
				"Transmission must blur the refracted scene color through the t18 mip pyramid using the material roughness.");
		}

		// G11b: 후처리 도메인. 출력이 없으면 장면 색을 넘기고, 장면 색·화면 UV·장면 깊이는 쓰고 인스턴스 값·깊이 페이드는 오류.
		{
			Graph postGraph{ EGraphDomain::Shader };
			const auto out = Add(postGraph, registry, "Shader.ColorOutput");
			std::string ps;
			Accept(ShaderGraphCompiler::GeneratePostProcessMaterialHlsl(postGraph, registry, ps));
			Expect(ps.find("const float4 graphColor = SampleSceneColor(screenUV, screenUV);") != std::string::npos &&
				ps.find("Texture2D<float> g_SceneDepth : register(t1, space3);") != std::string::npos &&
				ps.find("Texture2D g_SceneNormal : register(t2, space3);") != std::string::npos,
				"An unlinked post-process graph must pass the scene color through and declare the scene inputs at t1/t2 space3.");

			// 장면 색 × (장면 깊이, 1, 1, 1)
			const auto scene = Add(postGraph, registry, "Shader.SceneColor");
			const auto depth = Add(postGraph, registry, "Shader.SceneDepth");
			const auto uv = Add(postGraph, registry, "Shader.ScreenUV");
			const auto make = Add(postGraph, registry, "Math.MakeFloat4");
			const auto multiply = Add(postGraph, registry, "Math.MultiplyFloat4");
			Accept(postGraph.Connect(registry, { uv, "uv" }, { depth, "uv" }));
			Accept(postGraph.Connect(registry, { depth, "depth" }, { make, "x" }));
			Accept(postGraph.Connect(registry, { scene, "rgba" }, { multiply, "a" }));
			Accept(postGraph.Connect(registry, { make, "result" }, { multiply, "b" }));
			Accept(postGraph.Connect(registry, { multiply, "result" }, { out, "color" }));
			Accept(ShaderGraphCompiler::GeneratePostProcessMaterialHlsl(postGraph, registry, ps));
			Expect(ps.find("SampleSceneColor(screenUV, screenUV)") != std::string::npos && ps.find("GraphSceneDepth(screenUV)") != std::string::npos &&
				ps.find("float4 main(PS_INPUT svInput) : SV_TARGET0") != std::string::npos,
				"Scene Color, Screen UV and Scene Depth must compile in the fullscreen post-process PS.");

			Accept(postGraph.RemoveNode(depth));
			const auto fade = Add(postGraph, registry, "Shader.DepthFade");
			Accept(postGraph.Connect(registry, { fade, "fade" }, { make, "x" }));
			const auto fadeResult = ShaderGraphCompiler::GeneratePostProcessMaterialHlsl(postGraph, registry, ps);
			Expect(!fadeResult.Succeeded() && fadeResult.Message == "GRAPH_ERROR_SHADER_FORWARD_TRANSPARENT_ONLY",
				"Depth Fade has no surface in a post-process pass and must be rejected.");

			Accept(postGraph.RemoveNode(make));
			Accept(postGraph.RemoveNode(fade));
			const auto custom = Add(postGraph, registry, "Shader.InstanceCustomData");
			Accept(postGraph.Connect(registry, { custom, "data" }, { multiply, "b" }));
			const auto instance = ShaderGraphCompiler::GeneratePostProcessMaterialHlsl(postGraph, registry, ps);
			Expect(!instance.Succeeded() && instance.Message == "GRAPH_ERROR_SHADER_UNSUPPORTED_NODE",
				"A post-process pass has no instance data, so Instance Custom Data must be rejected.");
		}

		// G10: 오브젝트 경계. 로컬 값은 두 단계 모두, 월드 값은 정점 전용. 지형에서는 오류.
		{
			Graph boundsGraph{ EGraphDomain::Shader };
			const auto out = Add(boundsGraph, registry, "Shader.MaterialOutput");
			const auto bounds = Add(boundsGraph, registry, "Shader.ObjectBounds");
			Accept(boundsGraph.Connect(registry, { bounds, "localSize" }, { out, "emissive" }));
			Accept(boundsGraph.Connect(registry, { bounds, "worldExtents" }, { out, "worldPositionOffset" }));
			std::string ps, vs;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(boundsGraph, registry, ps));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(boundsGraph, registry, vs));
			const char* declaration = "cbuffer GraphObjectBounds : register(b0, space2)";
			Expect(ps.find(declaration) != std::string::npos && ps.find("(graphObjectBoundsMax - graphObjectBoundsMin)") != std::string::npos,
				"Object Bounds local size must read the per-draw bounds constant buffer in the pixel shader.");
			Expect(vs.find("#include \"foliageWind.hlsli\"") != std::string::npos &&
				vs.find(declaration) == std::string::npos && vs.find("mul(abs((float3x3)world), ") != std::string::npos,
				"Object Bounds world extents must transform the local bounds by the instance matrix in the vertex shader.");

			Accept(boundsGraph.RemoveNode(bounds));
			const auto pixelBounds = Add(boundsGraph, registry, "Shader.ObjectBounds");
			Accept(boundsGraph.Connect(registry, { pixelBounds, "worldCenter" }, { out, "emissive" }));
			const auto worldInPixel = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(boundsGraph, registry, ps);
			Expect(!worldInPixel.Succeeded() && worldInPixel.Message == "GRAPH_ERROR_SHADER_NODE_VERTEX_ONLY",
				"Object Bounds world outputs must be rejected in the pixel stage.");
		}

		// ── 6. ForwardTransparent 단일 렌더 타깃 PS 생성 검증 ──
		Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(dynGraph, registry, transparentPsSource));
		Expect(transparentPsSource.find("float4 main(PS_INPUT input) : SV_TARGET0") != std::string::npos,
			"ForwardTransparent PS must output single SV_TARGET0.");
		Expect(transparentPsSource.find("SHADING_MODEL_DEFAULT_LIT") == std::string::npos,
			"ForwardTransparent PS must not emit GBuffer shading model.");
		Expect(transparentPsSource.find("ConstantBuffer<MaterialConstants> gMaterial : register(b0, space3);") != std::string::npos,
			"ForwardTransparent PS missing dynamic gMaterial cbuffer.");

		// ── 7. MaterialInterface PrimaryPassType Fallback 정합성 및 동적 바이트 블롭 검증 ──
		class TestMaterial final : public MaterialInterface
		{
		public:
			TestMaterial() : MaterialInterface() {}
		};

		std::cerr << "[RUN] TestMaterial construction" << std::endl;

		TestMaterial testMat;

		std::cerr << "[PASS] TestMaterial construction" << std::endl;
		Expect(testMat.GetPrimaryPassType() == ERenderPassType::Geometry, "Default PrimaryPassType must be Geometry.");
		testMat.SetPrimaryPassType(ERenderPassType::ForwardTransparent);
		Expect(testMat.GetPrimaryPassType() == ERenderPassType::ForwardTransparent, "SetPrimaryPassType failed.");
		Expect(testMat.GetPixelShader(ERenderPassType::Geometry) == nullptr, "Non-primary pass without override must return nullptr.");

		testMat.SetBufferLayout(dynLayout);
		testMat.SetFloat("DissolveProgress", 0.75f);
		testMat.SetFloat2("UVTiling", vec2(4.0f, 5.0f));
		testMat.SetFloat3("TintRgb", vec3(0.1f, 0.2f, 0.3f));

		std::vector<uint8> blob;

		std::cerr << "[RUN] BuildConstantBufferBlob" << std::endl;

		testMat.BuildConstantBufferBlob(blob);

		std::cerr << "[PASS] BuildConstantBufferBlob" << std::endl;
		Expect(blob.size() == 96, "Constant buffer blob size must match dynamic layout (96 bytes).");

		float readDissolve = 0.0f;
		vec2 readTiling(0.0f);
		vec3 readTint(0.0f);
		std::memcpy(&readDissolve, blob.data() + 64, sizeof(float));
		std::memcpy(&readTiling, blob.data() + 68, sizeof(vec2));
		std::memcpy(&readTint, blob.data() + 80, sizeof(vec3));
		Expect(readDissolve == 0.75f, "Blob DissolveProgress value mismatch.");
		Expect(readTiling.x == 4.0f && readTiling.y == 5.0f, "Blob UVTiling value mismatch.");
		Expect(readTint.x == 0.1f && readTint.y == 0.2f && readTint.z == 0.3f, "Blob TintRgb value mismatch.");
		float readSpecular = 0.0f;
		std::memcpy(&readSpecular, blob.data() + 60, sizeof(float));
		Expect(readSpecular == 0.5f, "MaterialConstants.specularLevel must default to 0.5 at offset 60.");

		// 2026-12 이전 레이아웃(매개변수 오프셋 48)은 이전 셰이더가 읽도록 그대로 기록한다.
		MaterialBufferLayout legacyLayout;
		legacyLayout.Entries.push_back({ "DissolveProgress", EMaterialParameterType::Float, 48, 4 });
		legacyLayout.TotalBufferSize = 64;
		testMat.SetBufferLayout(legacyLayout);
		testMat.BuildConstantBufferBlob(blob);
		std::memcpy(&readDissolve, blob.data() + 48, sizeof(float));
		Expect(blob.size() == 64 && readDissolve == 0.75f, "Legacy layouts with parameters at offset 48 must still be written.");

		// ── 8. 확장 Math / Shader 입력 노드(Time, WorldPosition, WorldNormal, ViewDirection, Fresnel) 검증 ──
		{
			Graph mathGraph{ EGraphDomain::Shader };
			const auto out = Add(mathGraph, registry, "Shader.MaterialOutput");
			const auto timeNode = Add(mathGraph, registry, "Shader.Time");
			const auto sinNode = Add(mathGraph, registry, "Math.SinFloat");
			const auto cosNode = Add(mathGraph, registry, "Math.CosFloat");
			const auto absNode = Add(mathGraph, registry, "Math.AbsFloat");
			const auto subNode = Add(mathGraph, registry, "Math.SubtractFloat");
			const auto divNode = Add(mathGraph, registry, "Math.DivideFloat");
			const auto powNode = Add(mathGraph, registry, "Math.PowFloat");
			const auto minNode = Add(mathGraph, registry, "Math.MinFloat");
			const auto maxNode = Add(mathGraph, registry, "Math.MaxFloat");
			const auto clampNode = Add(mathGraph, registry, "Math.ClampFloat");
			const auto satNode = Add(mathGraph, registry, "Math.SaturateFloat");
			const auto lerpNode = Add(mathGraph, registry, "Math.LerpFloat");
			const auto stepNode = Add(mathGraph, registry, "Math.StepFloat");
			const auto smoothNode = Add(mathGraph, registry, "Math.SmoothStepFloat");

			Accept(mathGraph.Connect(registry, { timeNode, "time" }, { sinNode, "value" }));
			Accept(mathGraph.Connect(registry, { timeNode, "time" }, { cosNode, "value" }));
			Accept(mathGraph.Connect(registry, { sinNode, "result" }, { absNode, "value" }));
			Accept(mathGraph.Connect(registry, { absNode, "result" }, { subNode, "a" }));
			Accept(mathGraph.Connect(registry, { cosNode, "result" }, { subNode, "b" }));
			Accept(mathGraph.Connect(registry, { subNode, "result" }, { divNode, "a" }));
			Accept(mathGraph.SetInputValue(registry, { divNode, "b" }, 2.0f));
			Accept(mathGraph.Connect(registry, { divNode, "result" }, { powNode, "base" }));
			Accept(mathGraph.SetInputValue(registry, { powNode, "exponent" }, 3.0f));
			Accept(mathGraph.Connect(registry, { powNode, "result" }, { minNode, "a" }));
			Accept(mathGraph.SetInputValue(registry, { minNode, "b" }, 0.9f));
			Accept(mathGraph.Connect(registry, { minNode, "result" }, { maxNode, "a" }));
			Accept(mathGraph.SetInputValue(registry, { maxNode, "b" }, 0.1f));
			Accept(mathGraph.Connect(registry, { maxNode, "result" }, { clampNode, "value" }));
			Accept(mathGraph.Connect(registry, { clampNode, "result" }, { satNode, "value" }));
			Accept(mathGraph.Connect(registry, { satNode, "result" }, { out, "roughness" }));

			Accept(mathGraph.Connect(registry, { timeNode, "time" }, { stepNode, "value" }));
			Accept(mathGraph.SetInputValue(registry, { stepNode, "edge" }, 0.5f));
			Accept(mathGraph.Connect(registry, { stepNode, "result" }, { lerpNode, "a" }));
			Accept(mathGraph.Connect(registry, { timeNode, "time" }, { smoothNode, "value" }));
			Accept(mathGraph.Connect(registry, { smoothNode, "result" }, { lerpNode, "b" }));
			Accept(mathGraph.Connect(registry, { lerpNode, "result" }, { out, "metallic" }));

			const auto worldPos = Add(mathGraph, registry, "Shader.WorldPosition");
			const auto worldNrm = Add(mathGraph, registry, "Shader.WorldNormal");
			const auto viewDir = Add(mathGraph, registry, "Shader.ViewDirection");
			const auto normPos = Add(mathGraph, registry, "Math.NormalizeFloat3");
			const auto dotNode = Add(mathGraph, registry, "Math.DotFloat3");
			const auto fresnelNode = Add(mathGraph, registry, "Shader.Fresnel");
			const auto scaleEmissive = Add(mathGraph, registry, "Math.ScaleFloat3");

			Accept(mathGraph.Connect(registry, { worldPos, "position" }, { normPos, "value" }));
			Accept(mathGraph.Connect(registry, { normPos, "result" }, { dotNode, "a" }));
			Accept(mathGraph.Connect(registry, { worldNrm, "normal" }, { dotNode, "b" }));
			Accept(mathGraph.Connect(registry, { dotNode, "result" }, { out, "ao" }));

			Accept(mathGraph.Connect(registry, { worldNrm, "normal" }, { fresnelNode, "normal" }));
			Accept(mathGraph.Connect(registry, { viewDir, "direction" }, { fresnelNode, "viewDir" }));
			Accept(mathGraph.SetInputValue(registry, { fresnelNode, "power" }, 4.0f));
			Accept(mathGraph.Connect(registry, { worldNrm, "normal" }, { scaleEmissive, "value" }));
			Accept(mathGraph.Connect(registry, { fresnelNode, "result" }, { scaleEmissive, "scale" }));
			Accept(mathGraph.Connect(registry, { scaleEmissive, "result" }, { out, "emissive" }));

			// VS 스테이지에서 WorldNormal / Time / ScaleFloat3 사용 검증
			const auto vsScale = Add(mathGraph, registry, "Math.ScaleFloat3");
			Accept(mathGraph.Connect(registry, { worldNrm, "normal" }, { vsScale, "value" }));
			Accept(mathGraph.Connect(registry, { sinNode, "result" }, { vsScale, "scale" }));
			Accept(mathGraph.Connect(registry, { vsScale, "result" }, { out, "worldPositionOffset" }));

			std::string mathPs;
			std::string mathVs;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(mathGraph, registry, mathPs));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(mathGraph, registry, mathVs));

			Expect(mathPs.find("#include \"common.hlsli\"") != std::string::npos, "GBuffer PS must include common.hlsli.");
			Expect(mathPs.find("commonData.Time") != std::string::npos, "Shader.Time failed to emit commonData.Time.");
			Expect(mathPs.find("sin(commonData.Time)") != std::string::npos, "Math.SinFloat HLSL mismatch.");
			Expect(mathPs.find("cos(commonData.Time)") != std::string::npos, "Math.CosFloat HLSL mismatch.");
			Expect(mathPs.find("abs(sin(commonData.Time))") != std::string::npos, "Math.AbsFloat HLSL mismatch.");
			Expect(mathPs.find("pow(") != std::string::npos, "Math.PowFloat HLSL mismatch.");
			Expect(mathPs.find("min(") != std::string::npos && mathPs.find("max(") != std::string::npos,
				"Math.MinFloat / MaxFloat HLSL mismatch.");
			Expect(mathPs.find("clamp(") != std::string::npos && mathPs.find("saturate(") != std::string::npos,
				"Math.ClampFloat / SaturateFloat HLSL mismatch.");
			Expect(mathPs.find("step(") != std::string::npos && mathPs.find("smoothstep(") != std::string::npos &&
				mathPs.find("lerp(") != std::string::npos, "Step / SmoothStep / Lerp HLSL mismatch.");
			Expect(mathPs.find("dot(normalize(input.WorldPos), normalize(input.Normal))") != std::string::npos,
				"Dot / Normalize / WorldPosition / WorldNormal HLSL mismatch.");
			Expect(mathPs.find("normalize(commonData.CameraPos - input.WorldPos)") != std::string::npos,
				"Shader.ViewDirection PS HLSL mismatch.");
			Expect(mathPs.find("pow(1.0f - saturate(dot(") != std::string::npos,
				"Shader.Fresnel HLSL mismatch.");
			Expect(mathVs.find("float3 worldNormal = normalize(normalWorld * determinantSign);") != std::string::npos &&
				mathVs.find("(worldNormal * sin(commonData.Time))") != std::string::npos,
				"VS stage WorldNormal + Time WPO HLSL mismatch.");
		}

		// ── 9. MaterialOutput Normal(TBN) 및 OpacityMask(clip) 핀 검증 ──
		{
			Graph masterPinGraph{ EGraphDomain::Shader };
			const auto out = Add(masterPinGraph, registry, "Shader.MaterialOutput");

			// 미연결 시 기본 Fallback 유지 확인
			std::string fallbackGb;
			std::string fallbackFt;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(masterPinGraph, registry, fallbackGb));
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(masterPinGraph, registry, fallbackFt));
			for (const auto* shader : { &fallbackGb, &fallbackFt })
			{
				Expect(shader->find("float3 N = normalize(input.Normal);") != std::string::npos,
					"Unconnected normal pin must preserve normalize(input.Normal) fallback.");
				Expect(shader->find("float3x3 TBN") == std::string::npos,
					"Unconnected normal pin must not emit TBN matrix.");
				Expect(shader->find("clip(") == std::string::npos,
					"Unconnected opacityMask pin must not emit clip().");
			}

			// Normal + OpacityMask 연결 시 TBN 변환 및 clip(opacityMask - 0.5f) 생성 확인
			const auto normalConst = Add(masterPinGraph, registry, "Core.Float3");
			const auto maskConst = Add(masterPinGraph, registry, "Core.Float");
			Accept(masterPinGraph.SetInputValue(registry, { normalConst, "value" }, std::array<float, 3>{ 0.0f, 0.25f, 1.0f }));
			Accept(masterPinGraph.SetInputValue(registry, { maskConst, "value" }, 0.75f));
			Accept(masterPinGraph.Connect(registry, { normalConst, "result" }, { out, "normal" }));
			Accept(masterPinGraph.Connect(registry, { maskConst, "result" }, { out, "opacityMask" }));

			std::string connectedGb;
			std::string connectedFt;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(masterPinGraph, registry, connectedGb));
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(masterPinGraph, registry, connectedFt));
			for (const auto* shader : { &connectedGb, &connectedFt })
			{
				Expect(shader->find("float3 tangentSpaceNormal = normalize(float3(") != std::string::npos &&
					shader->find("float3x3 TBN = float3x3(T, B, baseN);") != std::string::npos &&
					shader->find("float3 N = normalize(mul(tangentSpaceNormal, TBN));") != std::string::npos,
					"Connected normal pin must emit TBN tangent-space normal perturbation.");
				Expect(shader->find("float opacityMask = 7.50000000e-01f;") != std::string::npos &&
					shader->find("clip(opacityMask - 0.5f);") != std::string::npos,
					"Connected opacityMask pin must emit clip(opacityMask - 0.5f).");
			}
		}

		// ── 10. Shader.TextureSample 다중 노드, 채널 분리(RGBA/RGB/R/G/B/A), 커스텀 UV 및 메타데이터 수집/동기화 검증 ──
		{
			Graph multiTexGraph{ EGraphDomain::Shader };
			const auto out = Add(multiTexGraph, registry, "Shader.MaterialOutput");

			// 1) Albedo (Slot 0, Default UV0, RGBA 출력)
			const auto albedoSample = Add(multiTexGraph, registry, "Shader.TextureSample");
			Accept(multiTexGraph.SetInputValue(registry, { albedoSample, "slot" }, std::int64_t{ 0 }));
			Accept(multiTexGraph.SetInputValue(registry, { albedoSample, "name" }, std::string("BaseAlbedo")));
			Accept(multiTexGraph.Connect(registry, { albedoSample, "rgba" }, { out, "baseColor" }));

			// 2) Normal (Slot 1, Connected Custom Scaled UV, RGB 출력)
			const auto normalSample = Add(multiTexGraph, registry, "Shader.TextureSample");
			Accept(multiTexGraph.SetInputValue(registry, { normalSample, "slot" }, std::int64_t{ 1 }));
			Accept(multiTexGraph.SetInputValue(registry, { normalSample, "name" }, std::string("NormalTexture")));
			const auto uv0Node = Add(multiTexGraph, registry, "Shader.TexCoord0");
			const auto uvScaleNode = Add(multiTexGraph, registry, "Math.MultiplyFloat2");
			Accept(multiTexGraph.SetInputValue(registry, { uvScaleNode, "b" }, std::array<float, 2>{ 2.0f, 2.0f }));
			Accept(multiTexGraph.Connect(registry, { uv0Node, "uv" }, { uvScaleNode, "a" }));
			Accept(multiTexGraph.Connect(registry, { uvScaleNode, "result" }, { normalSample, "uv" }));
			Accept(multiTexGraph.Connect(registry, { normalSample, "rgb" }, { out, "normal" }));

			// 3) PBR (Slot 2, Connected UV1, R/G/B/A 개별 채널 분리 출력)
			const auto pbrSample = Add(multiTexGraph, registry, "Shader.TextureSample");
			Accept(multiTexGraph.SetInputValue(registry, { pbrSample, "slot" }, std::int64_t{ 2 }));
			Accept(multiTexGraph.SetInputValue(registry, { pbrSample, "name" }, std::string("PbrPacked")));
			const auto uv1Node = Add(multiTexGraph, registry, "Shader.TexCoord1");
			Accept(multiTexGraph.Connect(registry, { uv1Node, "uv" }, { pbrSample, "uv" }));
			Accept(multiTexGraph.Connect(registry, { pbrSample, "r" }, { out, "roughness" }));
			Accept(multiTexGraph.Connect(registry, { pbrSample, "g" }, { out, "metallic" }));
			Accept(multiTexGraph.Connect(registry, { pbrSample, "b" }, { out, "cavity" }));
			Accept(multiTexGraph.Connect(registry, { pbrSample, "a" }, { out, "opacityMask" }));

			// 4) Emissive (Slot 3, Default UV0, RGB 출력)
			const auto emissiveSample = Add(multiTexGraph, registry, "Shader.TextureSample");
			Accept(multiTexGraph.SetInputValue(registry, { emissiveSample, "slot" }, std::int64_t{ 3 }));
			Accept(multiTexGraph.SetInputValue(registry, { emissiveSample, "name" }, std::string("EmissiveMap")));
			Accept(multiTexGraph.Connect(registry, { emissiveSample, "rgb" }, { out, "emissive" }));

			// 5) 동일 슬롯(Slot 0) 다중 노드 참조 검증용 Detail Albedo 노드
			const auto detailAlbedoSample = Add(multiTexGraph, registry, "Shader.TextureSample");
			Accept(multiTexGraph.SetInputValue(registry, { detailAlbedoSample, "slot" }, std::int64_t{ 0 }));
			Accept(multiTexGraph.SetInputValue(registry, { detailAlbedoSample, "name" }, std::string("DetailAlbedo")));

			// HLSL 코드 생성 검증
			std::string multiPs;
			std::string multiFt;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(multiTexGraph, registry, multiPs));
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(multiTexGraph, registry, multiFt));

			// Space 1 및 t0~t3, s0~s3 바인딩 레지스터 검증
			for (const auto* shader : { &multiPs, &multiFt })
			{
				Expect(shader->find("register(t0, space1)") != std::string::npos &&
					shader->find("register(s0, space1)") != std::string::npos, "Slot 0 binding mismatch.");
				Expect(shader->find("register(t1, space1)") != std::string::npos &&
					shader->find("register(s1, space1)") != std::string::npos, "Slot 1 binding mismatch.");
				Expect(shader->find("register(t2, space1)") != std::string::npos &&
					shader->find("register(s2, space1)") != std::string::npos, "Slot 2 binding mismatch.");
				Expect(shader->find("register(t3, space1)") != std::string::npos &&
					shader->find("register(s3, space1)") != std::string::npos, "Slot 3 binding mismatch.");

				Expect(shader->find("SampleGraphTexture0(float2 uv)") != std::string::npos, "Missing SampleGraphTexture0 helper.");
				Expect(shader->find("SampleGraphTexture1(float2 uv)") != std::string::npos, "Missing SampleGraphTexture1 helper.");
				Expect(shader->find("SampleGraphTexture2(float2 uv)") != std::string::npos, "Missing SampleGraphTexture2 helper.");
				Expect(shader->find("SampleGraphTexture3(float2 uv)") != std::string::npos, "Missing SampleGraphTexture3 helper.");
			}

			// GBuffer PS 표현식 검증
			Expect(multiPs.find("SampleGraphTexture0(input.TexCoord)") != std::string::npos,
				"Albedo sample must default to input.TexCoord (UV0).");
			Expect(multiPs.find("(SampleGraphTexture1((input.TexCoord * float2(2.00000000e+00f, 2.00000000e+00f)))).rgb") != std::string::npos,
				"Normal sample must use connected custom scaled UV and .rgb swizzle.");
			Expect(multiPs.find("(SampleGraphTexture2(input.TexCoord1)).r") != std::string::npos,
				"Roughness must use SampleGraphTexture2(input.TexCoord1).r.");
			Expect(multiPs.find("(SampleGraphTexture2(input.TexCoord1)).g") != std::string::npos,
				"Metallic must use SampleGraphTexture2(input.TexCoord1).g.");
			Expect(multiPs.find("(SampleGraphTexture2(input.TexCoord1)).b") != std::string::npos,
				"Cavity must use SampleGraphTexture2(input.TexCoord1).b.");
			Expect(multiPs.find("float opacityMask = (SampleGraphTexture2(input.TexCoord1)).a;") != std::string::npos &&
				multiPs.find("clip(opacityMask - 0.5f);") != std::string::npos,
				"OpacityMask must use SampleGraphTexture2(input.TexCoord1).a in clip expression.");
			Expect(multiPs.find("(SampleGraphTexture3(input.TexCoord)).rgb") != std::string::npos,
				"Emissive must use SampleGraphTexture3(input.TexCoord).rgb.");

			// 텍스처 파라미터 / 슬롯 메타데이터 수집(CollectTextureDescriptors / CollectTextureParameters) 검증
			const auto descriptors = ShaderGraphCompiler::CollectTextureDescriptors(multiTexGraph);
			const auto params = ShaderGraphCompiler::CollectTextureParameters(multiTexGraph);
			Expect(descriptors.size() == 4, "Must collect exactly 4 deduplicated texture slot descriptors.");
			Expect(descriptors == params, "CollectTextureDescriptors and CollectTextureParameters must match.");

			Expect(descriptors[0].Slot == 0 && descriptors[0].Name == "BaseAlbedo", "Slot 0 descriptor mismatch.");
			Expect(descriptors[1].Slot == 1 && descriptors[1].Name == "NormalTexture", "Slot 1 descriptor mismatch.");
			Expect(descriptors[2].Slot == 2 && descriptors[2].Name == "PbrPacked", "Slot 2 descriptor mismatch.");
			Expect(descriptors[3].Slot == 3 && descriptors[3].Name == "EmissiveMap", "Slot 3 descriptor mismatch.");

			// MaterialInterface 동기화 검증
			TestMaterial syncMat;
			syncMat.SyncTextureBindings(descriptors);
			Expect(syncMat.GetTextureBindings().size() == 4, "Material must contain 4 texture bindings.");
			Expect(syncMat.HasTextureBindingBySlot(0), "Material missing slot 0 binding.");
			Expect(syncMat.HasTextureBindingBySlot(1), "Material missing slot 1 binding.");
			Expect(syncMat.HasTextureBindingBySlot(2), "Material missing slot 2 binding.");
			Expect(syncMat.HasTextureBindingBySlot(3), "Material missing slot 3 binding.");
			Expect(syncMat.HasTextureBinding("BaseAlbedo"), "Material missing BaseAlbedo binding by name.");
			Expect(syncMat.HasTextureBinding("NormalTexture"), "Material missing NormalTexture binding by name.");
			Expect(syncMat.HasTextureBinding("PbrPacked"), "Material missing PbrPacked binding by name.");
			Expect(syncMat.HasTextureBinding("EmissiveMap"), "Material missing EmissiveMap binding by name.");
			Expect(syncMat.GetTextureDescriptors().size() == 4, "GetTextureDescriptors mismatch.");
		}

		// ── 11. MaterialInterface 단일 순회 상수 해석 우선순위 및 상수 버퍼 캐시 무효화 검증 ──
		{
			TestMaterial cachedMat;
			cachedMat.SetFloat4("color", Engine::vec4(0.1f, 0.2f, 0.3f, 1.0f));
			cachedMat.SetFloat4("BaseColor", Engine::vec4(0.8f, 0.6f, 0.4f, 1.0f));
			cachedMat.SetFloat3("emissive", Engine::vec3(0.1f, 0.1f, 0.1f));
			cachedMat.SetFloat3("EmissiveColor", Engine::vec3(1.0f, 0.5f, 0.25f));
			cachedMat.SetFloat("roughness", 0.35f);
			cachedMat.SetFloat("METALLIC", 0.75f);
			cachedMat.SetFloat("Cavity", 0.6f);
			cachedMat.SetFloat("ao", 0.9f);

			const auto& blob1 = cachedMat.GetOrBuildConstantBufferBlob(0u);
			Expect(blob1.size() >= sizeof(Engine::MaterialConstants), "Constant buffer blob must hold MaterialConstants.");
			Engine::MaterialConstants mc1{};
			std::memcpy(&mc1, blob1.data(), sizeof(mc1));
			Expect(std::abs(mc1.baseColor.r - 0.8f) < 1e-5f, "BaseColor must take precedence over Color.");
			Expect(std::abs(mc1.emissiveColor.r - 1.0f) < 1e-5f && std::abs(mc1.emissiveColor.g - 0.5f) < 1e-5f,
				"EmissiveColor must take precedence over Emissive.");
			Expect(std::abs(mc1.roughness - 0.35f) < 1e-5f && std::abs(mc1.metallic - 0.75f) < 1e-5f &&
				std::abs(mc1.cavity - 0.6f) < 1e-5f && std::abs(mc1.ao - 0.9f) < 1e-5f,
				"Single-pass case-insensitive scalar parameters must populate MaterialConstants accurately.");

			// 동일 버전/마스크 재호출 시 캐시된 버퍼를 그대로 반환해야 함
			const uint8_t* cachedPtr = blob1.data();
			const auto& blobHit = cachedMat.GetOrBuildConstantBufferBlob(0u);
			Expect(blobHit.data() == cachedPtr, "Cache hit must reuse the same constant buffer allocation.");

			// 파라미터 및 블렌드 모드 변경 시 캐시 무효화 및 재반영 검증
			cachedMat.SetFloat("roughness", 0.85f);
			cachedMat.SetBlendMode(Engine::EBlendMode::Masked);
			cachedMat.SetAlphaCutoff(0.4f);
			const auto& blob2 = cachedMat.GetOrBuildConstantBufferBlob(0u);
			Engine::MaterialConstants mc2{};
			std::memcpy(&mc2, blob2.data(), sizeof(mc2));
			Expect(std::abs(mc2.roughness - 0.85f) < 1e-5f, "Parameter update must invalidate constant buffer cache.");
			Expect((mc2.materialFlags >> Engine::MATERIAL_ALPHA_CUTOFF_SHIFT) > 0u,
				"Masked blend mode and alpha cutoff update must invalidate constant buffer cache.");

			cachedMat.SetShadingModel(Engine::EShadingModel::Subsurface);
			Engine::MaterialConstants mc3{};
			std::memcpy(&mc3, cachedMat.GetOrBuildConstantBufferBlob(0u).data(), sizeof(mc3));
			Expect(mc1.materialFlags == 0u && mc3.materialFlags == (mc2.materialFlags | (3u << 16u)),
				"Shading model must invalidate the cache, preserve alpha cutoff and default to DefaultLit.");
		}

		// ── 지형 도메인(T3-b): 지형 노드·기본 레이어 합성·정점 셰이더 입력 일치·다른 생성기에서의 거부 ──
		{
			// 출력만 있는 지형 그래프: baseColor 기본값이 레이어 합성이고 공용 헤더를 포함한다.
			Graph terrainGraph{ EGraphDomain::Shader };
			const auto terrainOutput = Add(terrainGraph, registry, "Shader.MaterialOutput");
			std::string terrainSource;
			Accept(ShaderGraphCompiler::GenerateTerrainMaterialHlsl(terrainGraph, registry, terrainSource));
			Expect(terrainSource.find("#include \"terrainLayers.hlsli\"") != std::string::npos, "Terrain shader must include the shared terrain header.");
			Expect(terrainSource.find("#include \"terrainPuddles.hlsli\"") != std::string::npos &&
				terrainSource.find("ApplyWetTerrainSurface(terrainPixel, input.TexCoord, metallic, diffuse.rgb, roughness, N)") != std::string::npos,
				"Generated terrain GBuffer shaders must share wetness and puddle shading with built-in terrain.");
			Expect(terrainSource.find("if (TerrainIsHole(terrainPixel)) clip(-1);") != std::string::npos,
				"Generated terrain must discard holes before shading puddles.");
			Expect(terrainSource.find("TerrainBlendLayers(terrainPixel)") != std::string::npos, "Unlinked terrain baseColor must blend painted layers.");
			Expect(terrainSource.find("TexCoord1") == std::string::npos, "Terrain pixel input must match terrainVS (no second UV).");
			Expect(terrainSource.find("#define TERRAIN_SAMPLER") == std::string::npos, "Terrain shader must not alias the sampler without a graph texture.");

			// 레이어 3 샘플을 baseColor로, 경사로 거칠기를 정한다.
			const auto layerSample = Add(terrainGraph, registry, "Terrain.LayerSample");
			Accept(terrainGraph.SetInputValue(registry, { layerSample, "layer" }, std::int64_t{ 3 }));
			Accept(terrainGraph.Connect(registry, { layerSample, "rgba" }, { terrainOutput, "baseColor" }));
			const auto slope = Add(terrainGraph, registry, "Terrain.Slope");
			Accept(terrainGraph.Connect(registry, { slope, "slope" }, { terrainOutput, "roughness" }));
			Accept(ShaderGraphCompiler::GenerateTerrainMaterialHlsl(terrainGraph, registry, terrainSource));
			Expect(terrainSource.find("TerrainSampleLayer(terrainPixel, 3u)") != std::string::npos, "LayerSample must sample the chosen layer.");
			Expect(terrainSource.find("terrainPixel.Slope") != std::string::npos, "Slope node must read the terrain pixel slope.");

			// 지형 노드는 일반 G-Buffer 생성기에서 컴파일하지 않는다(terrainPixel이 없다).
			std::string gbufferWithTerrain = "previous";
			const auto rejected = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(terrainGraph, registry, gbufferWithTerrain);
			Expect(!rejected.Succeeded() && rejected.Code == EGraphError::UnsupportedCompilation && gbufferWithTerrain == "previous",
				"Terrain nodes must be rejected outside the terrain domain without replacing the source.");

			// 범위 밖 레이어 번호는 거부한다.
			Accept(terrainGraph.SetInputValue(registry, { layerSample, "layer" }, std::int64_t{ 9 }));
			const auto badLayer = ShaderGraphCompiler::GenerateTerrainMaterialHlsl(terrainGraph, registry, terrainSource);
			Expect(!badLayer.Succeeded() && badLayer.Code == EGraphError::InvalidDefault, "Terrain layer outside 0-7 must be rejected.");
			Accept(terrainGraph.SetInputValue(registry, { layerSample, "layer" }, std::int64_t{ 7 }));

			// 두 번째 UV는 지형 정점 셰이더가 내지 않으므로 거부한다.
			Graph uv1Graph{ EGraphDomain::Shader };
			const auto uv1Output = Add(uv1Graph, registry, "Shader.MaterialOutput");
			const auto uv1 = Add(uv1Graph, registry, "Shader.TexCoord1");
			const auto uv1Sample = Add(uv1Graph, registry, "Shader.TextureSample");
			Accept(uv1Graph.Connect(registry, { uv1, "uv" }, { uv1Sample, "uv" }));
			Accept(uv1Graph.Connect(registry, { uv1Sample, "rgba" }, { uv1Output, "baseColor" }));
			std::string uv1Source;
			const auto uv1Result = ShaderGraphCompiler::GenerateTerrainMaterialHlsl(uv1Graph, registry, uv1Source);
			Expect(!uv1Result.Succeeded() && uv1Result.Code == EGraphError::UnsupportedCompilation, "Terrain domain must reject the second UV set.");

			// 그래프가 텍스처 슬롯 0(materialSampler)을 쓰면 지형 헤더가 같은 샘플러를 쓴다.
			Graph samplerGraph{ EGraphDomain::Shader };
			const auto samplerOutput = Add(samplerGraph, registry, "Shader.MaterialOutput");
			const auto slot0 = Add(samplerGraph, registry, "Shader.TextureSample");
			Accept(samplerGraph.Connect(registry, { slot0, "rgba" }, { samplerOutput, "baseColor" }));
			std::string samplerSource;
			Accept(ShaderGraphCompiler::GenerateTerrainMaterialHlsl(samplerGraph, registry, samplerSource));
			const auto aliasPos = samplerSource.find("#define TERRAIN_SAMPLER materialSampler");
			const auto includePos = samplerSource.find("#include \"terrainLayers.hlsli\"");
			Expect(aliasPos != std::string::npos && includePos != std::string::npos && aliasPos < includePos,
				"Terrain header must reuse materialSampler when the graph declares slot 0.");
		}

		// ── 기본 지형 그래프(T3-c): terrainPS.hlsl과 같은 식을 만든다 ──
		{
			Graph defaultTerrain;
			Accept(ShaderGraphCompiler::BuildDefaultTerrainGraph(registry, defaultTerrain));
			Expect(defaultTerrain.GetDomain() == EGraphDomain::Shader, "Default terrain graph must be a shader graph.");
			std::string defaultSource;
			Accept(ShaderGraphCompiler::GenerateTerrainMaterialHlsl(defaultTerrain, registry, defaultSource));
			const auto contains = [&](const char* text) { return defaultSource.find(text) != std::string::npos; };
			Expect(contains("TerrainBlendLayers(terrainPixel)"), "Default terrain graph must blend painted layers.");
			Expect(contains("TerrainCliffWeight(terrainPixel)"), "Default terrain graph must evaluate shared cliff weight.");
			Expect(contains("TerrainSampleCliffLayer(terrainPixel)"), "Default terrain graph must sample the shared cliff layer.");
			Expect(!contains("gMaterial.metallic") && !contains("gMaterial.cavity") && !contains("gMaterial.ao") && !contains("gMaterial.roughness"),
				"Default terrain graph must fix PBR values like terrainPS instead of reading material constants.");

			// 같은 그래프는 일반 G-Buffer 머티리얼로는 컴파일되지 않는다(지형 노드 사용).
			std::string notTerrain;
			const auto rejected = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(defaultTerrain, registry, notTerrain);
			Expect(!rejected.Succeeded() && rejected.Code == EGraphError::UnsupportedCompilation,
				"Default terrain graph must not compile as a surface material.");
		}

		// ── 11. 디스토션 V1 (Shader.ScreenUV 및 Shader.SceneColor) 검증 ──
		{
			// (1) ScreenUV 및 SceneColor 기본 연결 (강도 0: 왜곡 없음)
			Graph distortGraph{ EGraphDomain::Shader };
			const auto matOut = Add(distortGraph, registry, "Shader.MaterialOutput");
			const auto screenUv = Add(distortGraph, registry, "Shader.ScreenUV");
			const auto sceneColor = Add(distortGraph, registry, "Shader.SceneColor");

			const auto directUvLink = distortGraph.Connect(registry, { screenUv, "uv" }, { sceneColor, "uv" });
			Accept(directUvLink);
			Accept(distortGraph.Connect(registry, { sceneColor, "rgba" }, { matOut, "baseColor" }));

			std::string ftSource;
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(distortGraph, registry, ftSource));

			// SceneColorCopy 바인딩 선언 및 안전 샘플러 함수 검증
			Expect(ftSource.find("Texture2D g_SceneColor : register(t0, space3);") != std::string::npos,
				"ForwardTransparent PS must declare g_SceneColor on t0, space3.");
			Expect(ftSource.find("SamplerState g_SceneColorSampler : register(s0, space3);") != std::string::npos,
				"ForwardTransparent PS must declare g_SceneColorSampler on s0, space3.");
			Expect(ftSource.find("float4 SampleSceneColor(float2 uv, float2 baseScreenUV)") != std::string::npos,
				"ForwardTransparent PS must define SampleSceneColor helper.");
			Expect(ftSource.find("bool isOffScreen = any(uv < 0.0f) || any(uv > 1.0f);") != std::string::npos &&
				ftSource.find("float2 finalUV = isOffScreen ? baseScreenUV : uv;") != std::string::npos &&
				ftSource.find("clamp(finalUV, float2(0.0001f, 0.0001f), float2(0.9999f, 0.9999f))") != std::string::npos,
				"SampleSceneColor must fall back to baseScreenUV when off-screen and clamp finalUV.");
			Expect(ftSource.find("float2 screenUV = input.Position.xy / float2(max(_sceneWidth, 1.0f), max(_sceneHeight, 1.0f));") != std::string::npos,
				"ForwardTransparent PS must compute screenUV from SV_Position and g_SceneColor dimensions.");

			// 강도 0 연결식: SampleSceneColor(screenUV, screenUV)
			Expect(ftSource.find("SampleSceneColor(screenUV, screenUV)") != std::string::npos,
				"Direct connection from ScreenUV to SceneColor must generate SampleSceneColor(screenUV, screenUV).");

			// (2) 왜곡 오프셋 적용 검증 (uv = screenUV + offset)
			const auto addNode = Add(distortGraph, registry, "Math.AddFloat2");
			const auto offsetConst = Add(distortGraph, registry, "Core.Float2");
			Accept(distortGraph.SetInputValue(registry, { offsetConst, "value" }, std::array<float, 2>{ 0.0625f, -0.125f })); // 2진수로 정확히 표현되는 값(0.05f는 출력이 5.00000007e-02f가 되어 문자열 비교가 깨진다)
			Accept(distortGraph.Connect(registry, { screenUv, "uv" }, { addNode, "a" }));
			Accept(distortGraph.Connect(registry, { offsetConst, "result" }, { addNode, "b" }));
			// 데이터 입력은 연결을 하나만 받으므로 (1)의 직접 연결을 먼저 끊고 오프셋 결과로 바꾼다.
			Accept(distortGraph.Disconnect(directUvLink.Link));
			Accept(distortGraph.Connect(registry, { addNode, "result" }, { sceneColor, "uv" }));

			std::string offsetFtSource;
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(distortGraph, registry, offsetFtSource));
			Expect(offsetFtSource.find("SampleSceneColor((screenUV + float2(6.25000000e-02f, -1.25000000e-01f)), screenUV)") != std::string::npos,
				"Distorted UV must pass perturbed UV as first arg and clean screenUV as second arg.");

			// (3) 미연결 uv 입력 시 기본 screenUV 폴백 검증
			Graph fallbackGraph{ EGraphDomain::Shader };
			const auto fbMatOut = Add(fallbackGraph, registry, "Shader.MaterialOutput");
			const auto fbSceneColor = Add(fallbackGraph, registry, "Shader.SceneColor");
			Accept(fallbackGraph.Connect(registry, { fbSceneColor, "rgb" }, { fbMatOut, "emissive" }));

			std::string fbFtSource;
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(fallbackGraph, registry, fbFtSource));
			Expect(fbFtSource.find("(SampleSceneColor(screenUV, screenUV)).rgb") != std::string::npos,
				"Unconnected uv input on SceneColor must fall back to screenUV and support rgb swizzle.");

			// (4) GBuffer 셰이더 생성기 및 정점 단계에서의 사용 거부 검증
			std::string rejectedGbSource;
			const auto gbReject = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(distortGraph, registry, rejectedGbSource);
			Expect(!gbReject.Succeeded() && gbReject.Code == EGraphError::UnsupportedCompilation,
				"Distortion nodes must be rejected when compiling GBuffer material PS.");

			// 정점 생성기는 worldPositionOffset·customUV에 연결된 노드만 읽으므로, 거부되는지 보려면 거기에 연결해야 한다.
			Accept(distortGraph.Connect(registry, { sceneColor, "rgb" }, { matOut, "worldPositionOffset" }));
			std::string rejectedVsSource;
			const auto vsReject = ShaderGraphCompiler::GenerateGBufferMaterialVS(distortGraph, registry, rejectedVsSource);
			Expect(!vsReject.Succeeded() && vsReject.Code == EGraphError::UnsupportedCompilation,
				"Distortion nodes must be rejected when compiling vertex shader stages.");
		}

		// ── G0. 셰이더 노드 저장소: 엔진 밖에서 등록한 노드를 컴파일한다 ──
		{
			using Direction = EGraphPinDirection;
			using Type = EGraphPinType;
			ShaderNodeDefinition plugin;
			plugin.Node = { "Test.PluginScale", { EGraphDomain::Shader }, {
				{ "value", Direction::Input, Type::Float, 1.0f, {}, "PIN_VALUE" },
				{ "factor", Direction::Input, Type::Float, 2.0f, {}, "PIN_VALUE" },
				{ "result", Direction::Output, Type::Float, {}, {}, "PIN_RESULT" } }, "Test Plugin Scale", "CATEGORY_SHADER" };
			plugin.Outputs = { { "result", "TestPluginScale({value}, {factor})" } };
			plugin.Functions = "float TestPluginScale(float v, float f) { return v * f; }";
			Accept(ShaderNodeLibrary::Get().Register(plugin));
			Expect(ShaderNodeLibrary::Get().Register(plugin).Code == EGraphError::DuplicateType, "Duplicate shader node type was accepted.");

			ShaderNodeDefinition broken = plugin;
			broken.Node.Type = "Test.BrokenTemplate";
			broken.Outputs = { { "result", "{missing} * 2.0f" } };
			Expect(ShaderNodeLibrary::Get().Register(broken).Code == EGraphError::InvalidDefinition,
				"A template naming a missing pin was accepted.");
			Expect(!ShaderNodeLibrary::Get().Find("Test.BrokenTemplate"), "A rejected definition was stored.");

			// 플러그인 등록 뒤에 만든 레지스트리만 스키마를 갖는다.
			GraphRegistry pluginRegistry;
			Accept(pluginRegistry.RegisterBuiltins());
			Graph pluginGraph{ EGraphDomain::Shader };
			const auto out = Add(pluginGraph, pluginRegistry, "Shader.MaterialOutput");
			const auto scale = Add(pluginGraph, pluginRegistry, "Test.PluginScale");
			Accept(pluginGraph.SetInputValue(pluginRegistry, { scale, "value" }, 0.25f));
			Accept(pluginGraph.Connect(pluginRegistry, { scale, "result" }, { out, "roughness" }));
			std::string pluginSource;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(pluginGraph, pluginRegistry, pluginSource));
			Expect(pluginSource.find("float TestPluginScale(float v, float f)") < pluginSource.find("PS_OUTPUT main("),
				"Plugin node functions must precede main.");
			Expect(pluginSource.find("TestPluginScale((2.50000000e-01f), (2.00000000e+00f))") != std::string::npos,
				"Plugin node template was not expanded.");
		}

		// ── G1. 활성 출력과 용도별 출력 ──
		{
			const auto buildPair = [&](bool split, Graph& graph)
			{
				const auto roughness = Add(graph, registry, "Core.Float");
				const auto offset = Add(graph, registry, "Core.Float3");
				Accept(graph.SetInputValue(registry, { roughness, "value" }, 0.7f));
				if (split)
				{
					const auto surface = Add(graph, registry, "Shader.SurfaceOutput");
					const auto vertex = Add(graph, registry, "Shader.VertexOutput");
					Accept(graph.Connect(registry, { roughness, "result" }, { surface, "roughness" }));
					Accept(graph.Connect(registry, { offset, "result" }, { vertex, "worldPositionOffset" }));
				}
				else
				{
					const auto material = Add(graph, registry, "Shader.MaterialOutput");
					Accept(graph.Connect(registry, { roughness, "result" }, { material, "roughness" }));
					Accept(graph.Connect(registry, { offset, "result" }, { material, "worldPositionOffset" }));
				}
			};
			Graph combined{ EGraphDomain::Shader };
			Graph split{ EGraphDomain::Shader };
			buildPair(false, combined);
			buildPair(true, split);
			std::string combinedPs, splitPs;
			ShaderGraphCompiledVS combinedVs, splitVs;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(combined, registry, combinedPs));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(split, registry, splitPs));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(combined, registry, combinedVs));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(split, registry, splitVs));
			Expect(combinedPs == splitPs, "Surface Output must generate the same pixel shader as Material Output.");
			Expect(combinedVs.VertexShaderSource == splitVs.VertexShaderSource &&
				combinedVs.ShadowVertexShaderSource == splitVs.ShadowVertexShaderSource && !splitVs.ShadowVertexShaderSource.empty(),
				"Vertex Output must generate the same vertex shaders as Material Output.");
			Expect(ShaderGraphCompiler::HasWorldPositionOffset(split), "Vertex Output WPO was not detected.");

			// 같은 종류의 출력이 둘이면 active가 켜진 하나만 쓴다.
			Graph twoOutputs{ EGraphDomain::Shader };
			const auto first = Add(twoOutputs, registry, "Shader.MaterialOutput");
			const auto second = Add(twoOutputs, registry, "Shader.MaterialOutput");
			const auto value = Add(twoOutputs, registry, "Core.Float");
			Accept(twoOutputs.SetInputValue(registry, { value, "value" }, 0.375f)); // float로 정확히 표현되는 값(0.3f는 3.00000012e-01f로 나온다)
			Accept(twoOutputs.Connect(registry, { value, "result" }, { second, "roughness" }));
			std::string twoSource = "unchanged";
			const auto bothActive = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(twoOutputs, registry, twoSource);
			Expect(!bothActive.Succeeded() && bothActive.Code == EGraphError::InvalidDocument && twoSource == "unchanged",
				"Two active outputs of one kind must be rejected.");
			Accept(twoOutputs.SetInputValue(registry, { first, "active" }, false));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(twoOutputs, registry, twoSource));
			Expect(twoSource.find("3.75000000e-01f") != std::string::npos, "The active output was not compiled.");

			Graph conflict{ EGraphDomain::Shader };
			Add(conflict, registry, "Shader.MaterialOutput");
			Add(conflict, registry, "Shader.SurfaceOutput");
			std::string conflictSource;
			Expect(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(conflict, registry, conflictSource).Code == EGraphError::InvalidDocument,
				"Material Output with Surface Output must be rejected.");
		}

		// ── G2. ParallaxUV와 샘플 방식 ──
		{
			Graph pom{ EGraphDomain::Shader };
			const auto out = Add(pom, registry, "Shader.MaterialOutput");
			const auto parallax = Add(pom, registry, "Shader.ParallaxUV");
			const auto color = Add(pom, registry, "Shader.TextureSample");
			const auto rough = Add(pom, registry, "Shader.TextureSample");
			Accept(pom.SetInputValue(registry, { rough, "slot" }, std::int64_t{ 2 }));
			Accept(pom.Connect(registry, { parallax, "result" }, { color, "uv" }));
			Accept(pom.Connect(registry, { parallax, "result" }, { rough, "uv" }));
			Accept(pom.Connect(registry, { color, "rgba" }, { out, "baseColor" }));
			Accept(pom.Connect(registry, { rough, "r" }, { out, "roughness" }));
			std::string pomSource;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(pom, registry, pomSource));
			const auto count = [&](const std::string& text)
			{
				std::size_t n = 0;
				for (auto at = pomSource.find(text); at != std::string::npos; at = pomSource.find(text, at + 1)) ++n;
				return n;
			};
			Expect(count("#include \"parallaxOcclusion.hlsli\"") == 1, "ParallaxUV include missing or repeated.");
			Expect(count("GraphParallaxUV(") == 1, "ParallaxUV must be hoisted and traced once.");
			Expect(pomSource.find("Texture2D graphTexture4") != std::string::npos, "ParallaxUV height slot was not declared.");
			const std::string local = "graphNode" + std::to_string(parallax) + "_result";
			Expect(pomSource.find("float2 " + local + " = ") < pomSource.find("SampleGraphTexture0(" + local + ")"),
				"Hoisted UV must be declared before it is sampled.");
			const auto descriptors = ShaderGraphCompiler::CollectTextureDescriptors(pom);
			Expect(std::any_of(descriptors.begin(), descriptors.end(), [](const MaterialTextureDescriptor& d) { return d.Slot == 4; }),
				"ParallaxUV height slot is missing from texture descriptors.");

			Accept(pom.Connect(registry, { parallax, "result" }, { out, "customUV0" }));
			ShaderGraphCompiledVS pomVs;
			Expect(ShaderGraphCompiler::GenerateGBufferMaterialVS(pom, registry, pomVs).Code == EGraphError::UnsupportedCompilation,
				"ParallaxUV must be rejected in the vertex stage.");

			Graph level{ EGraphDomain::Shader };
			const auto levelOut = Add(level, registry, "Shader.MaterialOutput");
			const auto levelSample = Add(level, registry, "Shader.TextureSample");
			Accept(level.Connect(registry, { levelSample, "rgba" }, { levelOut, "baseColor" }));
			std::string modeZero;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(level, registry, modeZero));
			Expect(modeZero.find("SampleGraphTextureLevel") == std::string::npos, "Mode 0 must not emit level helpers.");
			Accept(level.SetInputValue(registry, { levelSample, "mode" }, std::int64_t{ 1 }));
			Accept(level.SetInputValue(registry, { levelSample, "lod" }, 2.0f));
			std::string levelSource;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(level, registry, levelSource));
			Expect(levelSource.find("float4 SampleGraphTextureLevel0(float2 uv, float lod)") != std::string::npos &&
				levelSource.find("SampleGraphTextureLevel0(input.TexCoord, 2.00000000e+00f)") != std::string::npos,
				"Texture Sample level mode was not generated.");
			Expect(levelSource.find("diffuse *= diffuseMap.Sample") == std::string::npos, "Level sample of slot 0 applied the diffuse map twice.");
			Accept(level.SetInputValue(registry, { levelSample, "mode" }, std::int64_t{ 3 }));
			Expect(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(level, registry, levelSource).Code == EGraphError::InvalidDefault,
				"Out-of-range sample mode must be rejected.");
		}

		// ── G6b. Shader.Sampler 노드 ──
		{
			Graph samplerGraph{ EGraphDomain::Shader };
			const auto out = Add(samplerGraph, registry, "Shader.MaterialOutput");
			const auto sample = Add(samplerGraph, registry, "Shader.TextureSample");
			const auto sampler = Add(samplerGraph, registry, "Shader.Sampler");
			Accept(samplerGraph.SetInputValue(registry, { sample, "slot" }, std::int64_t{ 1 }));
			Accept(samplerGraph.SetInputValue(registry, { sampler, "filter" }, std::int64_t{ 0 }));
			Accept(samplerGraph.SetInputValue(registry, { sampler, "wrapU" }, std::int64_t{ 2 }));
			Accept(samplerGraph.Connect(registry, { sample, "rgba" }, { out, "baseColor" }));
			Expect(!samplerGraph.Connect(registry, { sampler, "sampler" }, { out, "roughness" }).Succeeded(),
				"A sampler output must not connect to a data input.");

			std::string plain;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(samplerGraph, registry, plain));
			Expect(plain.find("graphNodeSampler") == std::string::npos && plain.find("SampleGraphTexture1(input.TexCoord)") != std::string::npos,
				"An unlinked Sampler node must not change the generated HLSL.");
			Expect(ShaderGraphCompiler::CollectSamplerDescriptors(samplerGraph).empty(), "An unlinked Sampler node was collected.");

			Accept(samplerGraph.Connect(registry, { sampler, "sampler" }, { sample, "sampler" }));
			std::string linked;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(samplerGraph, registry, linked));
			// s0(재질 기본)·s1(슬롯 1)은 비워 두고 s2를 배정한다.
			Expect(linked.find("SamplerState graphNodeSampler2 : register(s2, space1);") != std::string::npos &&
				linked.find("float4 SampleGraphTexture1S(SamplerState s, float2 uv)") != std::string::npos &&
				linked.find("SampleGraphTexture1S(graphNodeSampler2, input.TexCoord)") != std::string::npos,
				"A linked Sampler node must sample through its own register.");
			const auto descriptors = ShaderGraphCompiler::CollectSamplerDescriptors(samplerGraph);
			Expect(descriptors.size() == 1 && descriptors[0].Register == 2 && descriptors[0].Desc.MinFilter == ESamplerFilter::Point &&
				descriptors[0].Desc.AddressU == ESamplerAddressMode::Clamp && descriptors[0].Desc.AddressV == ESamplerAddressMode::Wrap,
				"Sampler descriptor register or settings were wrong.");

			// 설정이 같은 Sampler 노드는 한 레지스터를 같이 쓴다.
			const auto twin = Add(samplerGraph, registry, "Shader.Sampler");
			const auto second = Add(samplerGraph, registry, "Shader.TextureSample");
			Accept(samplerGraph.SetInputValue(registry, { twin, "filter" }, std::int64_t{ 0 }));
			Accept(samplerGraph.SetInputValue(registry, { twin, "wrapU" }, std::int64_t{ 2 }));
			Accept(samplerGraph.SetInputValue(registry, { second, "slot" }, std::int64_t{ 1 }));
			Accept(samplerGraph.Connect(registry, { twin, "sampler" }, { second, "sampler" }));
			Accept(samplerGraph.Connect(registry, { second, "r" }, { out, "roughness" }));
			Expect(ShaderGraphCompiler::CollectSamplerDescriptors(samplerGraph).size() == 1, "Identical Sampler nodes were not merged.");

			Accept(samplerGraph.SetInputValue(registry, { twin, "filter" }, std::int64_t{ 5 }));
			Expect(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(samplerGraph, registry, linked).Code == EGraphError::InvalidDefault,
				"An out-of-range Sampler setting must be rejected.");

			// 슬롯 1~7을 모두 쓰면 Sampler 노드에 줄 레지스터가 없다.
			Graph fullGraph{ EGraphDomain::Shader };
			Add(fullGraph, registry, "Shader.MaterialOutput");
			const auto fullSampler = Add(fullGraph, registry, "Shader.Sampler");
			for (std::int64_t slot = 1; slot < 8; ++slot)
			{
				const auto node = Add(fullGraph, registry, "Shader.TextureSample");
				Accept(fullGraph.SetInputValue(registry, { node, "slot" }, slot));
				if (slot == 1) Accept(fullGraph.Connect(registry, { fullSampler, "sampler" }, { node, "sampler" }));
			}
			std::string fullSource;
			Expect(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(fullGraph, registry, fullSource).Code == EGraphError::InvalidDocument,
				"Running out of sampler registers must be rejected.");
		}

		// ── G3. 기본 노드 라이브러리 ──
		{
			// 노드 하나의 출력을 MaterialOutput 핀에 연결해 G-Buffer PS를 만든다.
			const auto generate = [&](const char* type, const char* output, const char* target, std::string& source)
			{
				Graph graph{ EGraphDomain::Shader };
				const auto out = Add(graph, registry, "Shader.MaterialOutput");
				const auto node = Add(graph, registry, type);
				Accept(graph.Connect(registry, { node, output }, { out, target }));
				Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(graph, registry, source));
			};
			const struct { const char* Type; const char* Output; const char* Target; const char* Expected; } cases[] = {
				{ "Shader.VertexColor", "color", "baseColor", "(input.Color)" },
				{ "Shader.WorldTangent", "tangent", "emissive", "GraphWorldTangent(input.Normal, input.Tangent)" },
				{ "Shader.WorldBitangent", "bitangent", "emissive", "GraphWorldBitangent(input.Normal, input.Tangent)" },
				{ "Shader.CameraDistance", "distance", "roughness", "distance(commonData.CameraPos, input.WorldPos)" },
				{ "Shader.NormalStrength", "result", "normal", "GraphNormalStrength(" },
				{ "Shader.NormalBlend", "result", "normal", "GraphBlendNormalsRNM(" },
				{ "Shader.TriplanarSample", "rgba", "baseColor", "GraphTriplanarSample(diffuseMap, materialSampler, " },
				{ "Shader.TriplanarNormal", "normal", "normal", "IsBC5MaterialTexture(gMaterial.materialFlags, 1u)" },
				{ "Shader.ValueNoise", "result", "roughness", "GraphValueNoise((input.TexCoord) * (" },
				{ "Shader.GradientNoise", "result", "roughness", "GraphGradientNoise(" },
				{ "Shader.CellularNoise", "result", "roughness", "GraphCellularNoise(" },
				{ "Shader.HeightBlend", "result", "baseColor", "lerp(" },
				{ "Shader.HeightBlend", "weight", "roughness", "GraphHeightBlendWeight(" },
			};
			for (const auto& item : cases)
			{
				Expect(registry.Find(item.Type) != nullptr, (std::string("G3 node was not registered: ") + item.Type).c_str());
				std::string source;
				generate(item.Type, item.Output, item.Target, source);
				Expect(source.find(item.Expected) != std::string::npos, (std::string("G3 node HLSL is missing for ") + item.Type).c_str());
				Expect(source.find("#include \"shaderGraphNodes.hlsli\"") != std::string::npos ||
					source.find("#include \"shaderGraphTriplanar.hlsli\"") != std::string::npos, (std::string("G3 include is missing for ") + item.Type).c_str());
			}

			// 트라이플래너 노멀은 슬롯 텍스처를 선언하고, 그 슬롯을 텍스처 설명자로 내보낸다.
			std::string triplanar;
			generate("Shader.TriplanarNormal", "normal", "normal", triplanar);
			Expect(triplanar.find("Texture2D graphTexture1") != std::string::npos, "Triplanar normal slot was not declared.");

			// 텍스처를 읽지 않는 노드는 정점 단계에서도 쓸 수 있고, 정점 셰이더에는 픽셀 전용 include가 들어가지 않는다.
			Graph vertex{ EGraphDomain::Shader };
			const auto vertexOut = Add(vertex, registry, "Shader.MaterialOutput");
			const auto strength = Add(vertex, registry, "Shader.NormalStrength");
			Add(vertex, registry, "Shader.TriplanarSample");
			Accept(vertex.Connect(registry, { strength, "result" }, { vertexOut, "worldPositionOffset" }));
			ShaderGraphCompiledVS vertexVs;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(vertex, registry, vertexVs));
			Expect(vertexVs.VertexShaderSource.find("GraphNormalStrength(") != std::string::npos &&
				vertexVs.VertexShaderSource.find("shaderGraphTriplanar.hlsli") == std::string::npos,
				"Vertex stage must include only the sample-free G3 functions.");

			// 색상 미리보기 생성기도 정점 색·탄젠트를 읽을 수 있다.
			Graph colorGraph{ EGraphDomain::Shader };
			const auto colorOut = Add(colorGraph, registry, "Shader.MaterialOutput");
			const auto vertexColor = Add(colorGraph, registry, "Shader.VertexColor");
			Accept(colorGraph.Connect(registry, { vertexColor, "color" }, { colorOut, "baseColor" }));
			std::string colorSource;
			Accept(ShaderGraphCompiler::GenerateColorHlsl(colorGraph, registry, colorSource));
			Expect(colorSource.find("float4 Color : COLOR0;") != std::string::npos, "Color preview input lacks vertex color.");
		}
		// ── G4a. 커스텀 HLSL 함수(문서 정의) ──
		{
			GraphRegistry documentRegistry = registry;
			Graph customGraph{ EGraphDomain::Shader };
			GraphCustomFunction tint{ "Tint", { { "color", EGraphPinType::Float4 }, { "amount", EGraphPinType::Float } },
				EGraphPinType::Float4, "return color * amount;" };
			Accept(customGraph.SetCustomFunction(documentRegistry, tint));
			Accept(customGraph.SetCustomFunction(documentRegistry, { "Unused", {}, EGraphPinType::Float, "return 0.0f;" }));
			const auto out = Add(customGraph, documentRegistry, "Shader.MaterialOutput");
			const auto custom = Add(customGraph, documentRegistry, "Custom.Tint");
			const auto constant = Add(customGraph, documentRegistry, "Core.Float4");
			Accept(customGraph.SetInputValue(documentRegistry, { constant, "value" }, std::array<float, 4>{ 1.0f, 0.5f, 0.25f, 1.0f }));
			Accept(customGraph.Connect(documentRegistry, { constant, "result" }, { custom, "color" }));
			Accept(customGraph.SetInputValue(documentRegistry, { custom, "amount" }, 2.0f));
			Accept(customGraph.Connect(documentRegistry, { custom, "result" }, { out, "baseColor" }));

			std::string customSource;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(customGraph, documentRegistry, customSource));
			const auto definition = customSource.find("float4 GraphCustom_Tint(float4 color, float amount)\n{\nreturn color * amount;\n}\n");
			Expect(definition != std::string::npos && customSource.find("GraphCustom_Tint(", definition + 1) != std::string::npos,
				"A custom function must be defined once and called from the output expression.");
			Expect(customSource.find("GraphCustom_Unused") == std::string::npos, "A custom function without nodes must not be emitted.");

			// 잘못된 정의는 문서를 바꾸지 않고 거부한다.
			const auto rejects = [&](GraphCustomFunction function, const char* message)
			{
				const auto before = customGraph.GetRevision();
				Expect(!customGraph.SetCustomFunction(documentRegistry, std::move(function)).Succeeded() && customGraph.GetRevision() == before, message);
			};
			rejects({ "1Bad", {}, EGraphPinType::Float, "return 0.0f;" }, "A function name must be an HLSL identifier.");
			rejects({ "Dup", { { "a", EGraphPinType::Float }, { "a", EGraphPinType::Float } }, EGraphPinType::Float, "return a;" },
				"Duplicate input names must be rejected.");
			rejects({ "Res", { { "result", EGraphPinType::Float } }, EGraphPinType::Float, "return result;" },
				"An input named result would clash with the output pin.");
			rejects({ "Exec", {}, EGraphPinType::Execution, "return 0;" }, "Execution output must be rejected.");
			rejects({ "Brace", {}, EGraphPinType::Float, "return 0.0f; } float Escape() { return 1.0f;" }, "Unbalanced braces must be rejected.");
			Graph logicGraph{ EGraphDomain::Logic };
			Expect(!logicGraph.SetCustomFunction(documentRegistry, tint).Succeeded(), "Custom HLSL functions are shader-only.");

			// 저장·불러오기: 기본 레지스트리만으로 문서 노드를 복원한다.
			Graph reloaded{ EGraphDomain::Shader };
			Accept(reloaded.ImportData(registry, customGraph.ExportData()));
			Expect(reloaded.FindCustomFunction("Tint") && reloaded.FindCustomFunction("Tint")->Code == tint.Code &&
				reloaded.FindCustomFunction("Tint")->Inputs.size() == 2, "Custom functions must survive export/import.");

			// 입력을 지우면 그 핀의 연결이 정리되고 새 서명으로 생성된다.
			tint.Inputs.erase(tint.Inputs.begin());
			tint.Code = "return float4(amount, amount, amount, 1.0f);";
			Accept(customGraph.SetCustomFunction(documentRegistry, tint));
			const auto links = customGraph.GetLinks();
			Expect(std::none_of(links.begin(), links.end(), [&](const GraphLink& link) { return link.To.Node == custom && link.To.Pin == "color"; }),
				"Links to a removed custom input must be dropped.");
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(customGraph, documentRegistry, customSource));
			Expect(customSource.find("float4 GraphCustom_Tint(float amount)") != std::string::npos, "An updated custom function must use its new signature.");

			// 함수를 지우면 그 노드와 연결도 지운다.
			Accept(customGraph.RemoveCustomFunction("Tint"));
			Expect(!customGraph.FindNode(custom) && !customGraph.FindCustomFunction("Tint"), "Removing a custom function must remove its nodes.");
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(customGraph, documentRegistry, customSource));
		}

		// ── G4b. 정적 스위치(정적 Bool 매개변수) ──
		{
			GraphRegistry documentRegistry = registry;
			Graph staticGraph{ EGraphDomain::Shader };
			Accept(staticGraph.AddVariable(documentRegistry, { "UseTint", EGraphPinType::Bool, true, true }));
			Accept(staticGraph.AddVariable(documentRegistry, { "Gloss", EGraphPinType::Float, 0.5f }));
			const auto out = Add(staticGraph, documentRegistry, "Shader.MaterialOutput");
			const auto staticSwitch = Add(staticGraph, documentRegistry, "Shader.StaticSwitchFloat4");
			const auto useTint = Add(staticGraph, documentRegistry, "Variable.Get.UseTint");
			Accept(staticGraph.Connect(documentRegistry, { useTint, "value" }, { staticSwitch, "condition" }));
			Accept(staticGraph.SetInputValue(documentRegistry, { staticSwitch, "true" }, std::array<float, 4>{ 0.25f, 0.25f, 0.25f, 1.0f }));
			Accept(staticGraph.SetInputValue(documentRegistry, { staticSwitch, "false" }, std::array<float, 4>{ 0.75f, 0.75f, 0.75f, 1.0f }));
			Accept(staticGraph.Connect(documentRegistry, { staticSwitch, "result" }, { out, "baseColor" }));

			std::string staticSource;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(staticGraph, documentRegistry, staticSource));
			// 상수는 FormatFloat 표기(2.50000000e-01f)로 생성된다.
			Expect(staticSource.find("2.50000000e-01f") != std::string::npos && staticSource.find("7.50000000e-01f") == std::string::npos,
				"A static switch must emit only the chosen input.");
			const auto layout = ShaderGraphCompiler::BuildMaterialBufferLayout(staticGraph);
			Expect(std::none_of(layout.Entries.begin(), layout.Entries.end(), [](const auto& entry) { return entry.Name == "UseTint"; }) &&
				std::any_of(layout.Entries.begin(), layout.Entries.end(), [](const auto& entry) { return entry.Name == "Gloss"; }),
				"Static parameters must not occupy the material constant buffer.");

			// 값을 바꾸면 다른 조합이 생성된다(인스턴스 조합도 사본에 같은 방식으로 적용).
			Accept(staticGraph.SetVariableDefault("UseTint", false));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(staticGraph, documentRegistry, staticSource));
			Expect(staticSource.find("7.50000000e-01f") != std::string::npos && staticSource.find("2.50000000e-01f") == std::string::npos,
				"Changing a static value must switch the generated input.");
			Expect(!staticGraph.SetVariableDefault("UseTint", 1.0f).Succeeded(), "A static value must keep its Bool type.");

			// 저장·불러오기에서 Static이 유지된다.
			Graph reloaded{ EGraphDomain::Shader };
			Accept(reloaded.ImportData(registry, staticGraph.ExportData()));
			Expect(reloaded.FindVariable("UseTint") && reloaded.FindVariable("UseTint")->Static && !reloaded.FindVariable("Gloss")->Static,
				"Static flags must survive export/import.");

			// 정적 변수는 셰이더 그래프의 Bool만 허용한다.
			Expect(!staticGraph.AddVariable(documentRegistry, { "StaticFloat", EGraphPinType::Float, 0.0f, true }).Succeeded(),
				"A static Float parameter must be rejected.");
			Graph logicGraph{ EGraphDomain::Logic };
			Expect(!logicGraph.AddVariable(documentRegistry, { "LogicStatic", EGraphPinType::Bool, false, true }).Succeeded(),
				"Static parameters are shader-only.");

			// 동적 Bool 조건은 컴파일 시 값을 알 수 없으므로 거부한다.
			Graph dynamicGraph{ EGraphDomain::Shader };
			Accept(dynamicGraph.AddVariable(documentRegistry, { "Dynamic", EGraphPinType::Bool, true }));
			const auto dynamicOut = Add(dynamicGraph, documentRegistry, "Shader.MaterialOutput");
			const auto dynamicSwitch = Add(dynamicGraph, documentRegistry, "Shader.StaticSwitchFloat4");
			const auto dynamicGet = Add(dynamicGraph, documentRegistry, "Variable.Get.Dynamic");
			const auto dynamicLink = dynamicGraph.Connect(documentRegistry, { dynamicGet, "value" }, { dynamicSwitch, "condition" });
			Accept(dynamicLink);
			Accept(dynamicGraph.Connect(documentRegistry, { dynamicSwitch, "result" }, { dynamicOut, "baseColor" }));
			const auto dynamicResult = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(dynamicGraph, documentRegistry, staticSource);
			Expect(!dynamicResult.Succeeded() && dynamicResult.Message == "GRAPH_ERROR_STATIC_SWITCH_NOT_CONSTANT",
				"A non-static switch condition must be rejected.");

			// Logic.Not을 거친 정적 조건은 반전된다.
			const auto notNode = Add(dynamicGraph, documentRegistry, "Logic.Not");
			const auto constant = Add(dynamicGraph, documentRegistry, "Core.Bool");
			Accept(dynamicGraph.Disconnect(dynamicLink.Link));
			Accept(dynamicGraph.Connect(documentRegistry, { constant, "result" }, { notNode, "value" }));
			Accept(dynamicGraph.Connect(documentRegistry, { notNode, "result" }, { dynamicSwitch, "condition" }));
			Accept(dynamicGraph.SetInputValue(documentRegistry, { dynamicSwitch, "true" }, std::array<float, 4>{ 0.25f, 0.25f, 0.25f, 1.0f }));
			Accept(dynamicGraph.SetInputValue(documentRegistry, { dynamicSwitch, "false" }, std::array<float, 4>{ 0.75f, 0.75f, 0.75f, 1.0f }));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(dynamicGraph, documentRegistry, staticSource));
			Expect(staticSource.find("2.50000000e-01f") != std::string::npos && staticSource.find("7.50000000e-01f") == std::string::npos,
				"Not(false) must choose the true input.");
		}

		// ── G4c. 서브그래프(문서 인터페이스·인라인 펼침) ──
		{
			GraphRegistry documentRegistry = registry;
			const auto float4 = [](float v) { return std::array<float, 4>{ v, v, v, 1.0f }; };

			// 서브그래프: color = tint * 0.4375, 그리고 슬롯 3 텍스처를 곱한다.
			Graph sub{ EGraphDomain::Shader };
			Accept(sub.SetSubgraphInterface(documentRegistry, { { "tint", EGraphPinType::Float4, float4(0.1875f) } },
				{ { "color", EGraphPinType::Float4, float4(0.0f) } }));
			const auto subInput = Add(sub, documentRegistry, "Subgraph.Input.tint");
			const auto subMul = Add(sub, documentRegistry, "Math.MultiplyFloat4");
			const auto subMul2 = Add(sub, documentRegistry, "Math.MultiplyFloat4");
			const auto subConst = Add(sub, documentRegistry, "Core.Float4");
			const auto subTexture = Add(sub, documentRegistry, "Shader.TextureSample");
			const auto subOutput = Add(sub, documentRegistry, "Subgraph.Output");
			Accept(sub.SetInputValue(documentRegistry, { subConst, "value" }, float4(0.4375f)));
			Accept(sub.SetInputValue(documentRegistry, { subTexture, "slot" }, std::int64_t{ 3 }));
			Accept(sub.Connect(documentRegistry, { subInput, "value" }, { subMul, "a" }));
			Accept(sub.Connect(documentRegistry, { subConst, "result" }, { subMul, "b" }));
			Accept(sub.Connect(documentRegistry, { subMul, "result" }, { subMul2, "a" }));
			Accept(sub.Connect(documentRegistry, { subTexture, "rgba" }, { subMul2, "b" }));
			Accept(sub.Connect(documentRegistry, { subMul2, "result" }, { subOutput, "color" }));

			// 호출하는 그래프: Tinted(tint = 0.3125) → baseColor
			Graph parent{ EGraphDomain::Shader };
			const GraphSubgraphReference reference{ "Tinted", "Graphs/Tinted.bamgraph.json",
				{ sub.GetSubgraphInputs().begin(), sub.GetSubgraphInputs().end() }, { sub.GetSubgraphOutputs().begin(), sub.GetSubgraphOutputs().end() } };
			Accept(parent.SetSubgraphReference(documentRegistry, reference));
			const auto out = Add(parent, documentRegistry, "Shader.MaterialOutput");
			const auto call = Add(parent, documentRegistry, "Subgraph.Call.Tinted");
			const auto tint = Add(parent, documentRegistry, "Core.Float4");
			Accept(parent.SetInputValue(documentRegistry, { tint, "value" }, float4(0.3125f)));
			Accept(parent.Connect(documentRegistry, { tint, "result" }, { call, "tint" }));
			Accept(parent.Connect(documentRegistry, { call, "color" }, { out, "baseColor" }));

			std::string subgraphSource;
			const auto notLoaded = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(parent, documentRegistry, subgraphSource);
			Expect(!notLoaded.Succeeded() && notLoaded.Message.starts_with("GRAPH_ERROR_SUBGRAPH_NOT_LOADED"),
				"A call without a loaded subgraph must be rejected.");

			parent.SetResolvedSubgraph("Tinted", std::make_shared<const Graph>(sub));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(parent, documentRegistry, subgraphSource));
			Expect(subgraphSource.find("3.12500000e-01f") != std::string::npos && subgraphSource.find("4.37500000e-01f") != std::string::npos &&
				subgraphSource.find("1.87500000e-01f") == std::string::npos && subgraphSource.find("SampleGraphTexture3(") != std::string::npos,
				"A subgraph call must inline the subgraph with the caller's input.");
			const auto descriptors = ShaderGraphCompiler::CollectTextureDescriptors(parent);
			Expect(std::any_of(descriptors.begin(), descriptors.end(), [](const auto& descriptor) { return descriptor.Slot == 3; }),
				"Texture slots used inside a subgraph must be collected for the caller.");
			Expect(parent.FindNode(call) != nullptr, "Expanding must not change the caller document.");

			// 연결 없는 호출 입력은 호출 노드 값(없으면 참조 기본값)을 쓴다.
			Accept(parent.Disconnect(parent.GetLinks().front().Id));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(parent, documentRegistry, subgraphSource));
			Expect(subgraphSource.find("1.87500000e-01f") != std::string::npos, "An unlinked call input must use the reference default.");

			// 서브그래프 단독 미리보기: 입력은 기본값이다.
			Graph preview = sub;
			const auto previewOut = Add(preview, documentRegistry, "Shader.MaterialOutput");
			Accept(preview.Connect(documentRegistry, { subInput, "value" }, { previewOut, "baseColor" }));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(preview, documentRegistry, subgraphSource));
			Expect(subgraphSource.find("1.87500000e-01f") != std::string::npos, "A standalone subgraph must use its input defaults.");

			// 인터페이스가 바뀌면 참조를 새로 고칠 때까지 펼치지 않는다.
			Graph changed = sub;
			Accept(changed.SetSubgraphInterface(documentRegistry, { { "tint", EGraphPinType::Float4, float4(0.1875f) } },
				{ { "color", EGraphPinType::Float4, float4(0.0f) }, { "alpha", EGraphPinType::Float, 1.0f } }));
			parent.SetResolvedSubgraph("Tinted", std::make_shared<const Graph>(changed));
			const auto stale = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(parent, documentRegistry, subgraphSource);
			Expect(!stale.Succeeded() && stale.Message.starts_with("GRAPH_ERROR_SUBGRAPH_INTERFACE_CHANGED"),
				"A changed subgraph interface must be rejected until the reference is refreshed.");
			parent.SetResolvedSubgraph("Tinted", std::make_shared<const Graph>(sub));

			// 서브그래프의 매개변수는 거부한다.
			Graph withVariable = sub;
			Accept(withVariable.AddVariable(documentRegistry, { "Gloss", EGraphPinType::Float, 0.5f }));
			parent.SetResolvedSubgraph("Tinted", std::make_shared<const Graph>(withVariable));
			const auto variableResult = ShaderGraphCompiler::GenerateGBufferMaterialHlsl(parent, documentRegistry, subgraphSource);
			Expect(!variableResult.Succeeded() && variableResult.Message.starts_with("GRAPH_ERROR_SUBGRAPH_VARIABLES_UNSUPPORTED"),
				"Subgraph parameters must be rejected.");
			parent.SetResolvedSubgraph("Tinted", std::make_shared<const Graph>(sub));

			// 순환 참조: A → B → A
			const GraphSubgraphPin value{ "v", EGraphPinType::Float, 0.0f };
			const auto makeCycleGraph = [&](const char* callee, const char* path)
			{
				auto graph = std::make_shared<Graph>(EGraphDomain::Shader);
				Accept(graph->SetSubgraphInterface(documentRegistry, {}, { value }));
				Accept(graph->SetSubgraphReference(documentRegistry, { callee, path, {}, { value } }));
				const auto calleeNode = Add(*graph, documentRegistry, ("Subgraph.Call." + std::string(callee)).c_str());
				const auto output = Add(*graph, documentRegistry, "Subgraph.Output");
				Accept(graph->Connect(documentRegistry, { calleeNode, "v" }, { output, "v" }));
				return graph;
			};
			const auto cycleA = makeCycleGraph("B", "Graphs/B.bamgraph.json");
			const auto cycleB = makeCycleGraph("A", "Graphs/A.bamgraph.json");
			cycleA->SetResolvedSubgraph("B", cycleB);
			cycleB->SetResolvedSubgraph("A", cycleA);
			Graph cycleParent{ EGraphDomain::Shader };
			Accept(cycleParent.SetSubgraphReference(documentRegistry, { "A", "Graphs/A.bamgraph.json", {}, { value } }));
			cycleParent.SetResolvedSubgraph("A", cycleA);
			const auto cycleCall = Add(cycleParent, documentRegistry, "Subgraph.Call.A");
			Graph cycleExpanded{ EGraphDomain::Shader };
			const auto cycle = cycleParent.ExpandSubgraphs(cycleExpanded);
			Expect(!cycle.Succeeded() && cycle.Node == cycleCall && cycle.Message.starts_with("GRAPH_ERROR_SUBGRAPH_CYCLE"),
				"Cyclic subgraph references must be rejected.");
			cycleA->SetResolvedSubgraph("B", nullptr); // 테스트 끝에 shared_ptr 순환을 끊는다

			// 저장·불러오기: 인터페이스와 참조가 남고, 읽어 둔 문서는 저장하지 않는다.
			Graph reloaded{ EGraphDomain::Shader };
			Accept(reloaded.ImportData(registry, parent.ExportData()));
			Expect(reloaded.FindSubgraph("Tinted") && reloaded.FindSubgraph("Tinted")->Path == reference.Path &&
				!reloaded.FindResolvedSubgraph("Tinted"), "Subgraph references must survive export/import without the loaded document.");
			Graph reloadedSub{ EGraphDomain::Shader };
			Accept(reloadedSub.ImportData(registry, sub.ExportData()));
			Expect(reloadedSub.GetSubgraphInputs().size() == 1 && reloadedSub.GetSubgraphOutputs().size() == 1,
				"A subgraph interface must survive export/import.");

			// 입력을 지우면 그 입력 노드도 지운다. 로직 그래프는 서브그래프를 쓰지 않는다.
			Accept(sub.SetSubgraphInterface(documentRegistry, {}, { { "color", EGraphPinType::Float4, float4(0.0f) } }));
			Expect(!sub.FindNode(subInput), "Removing a subgraph input must remove its input node.");
			Expect(!sub.SetSubgraphInterface(documentRegistry, { { "color", EGraphPinType::Float, 0.0f } },
				{ { "color", EGraphPinType::Float4, float4(0.0f) } }).Succeeded(), "Input and output names must be unique together.");
			Graph logicGraph{ EGraphDomain::Logic };
			Expect(!logicGraph.SetSubgraphReference(documentRegistry, reference).Succeeded(), "Subgraphs are shader-only.");

			// 참조를 지우면 호출 노드도 지운다.
			Accept(parent.RemoveSubgraphReference("Tinted"));
			Expect(!parent.FindNode(call) && !parent.HasSubgraphCalls(), "Removing a subgraph reference must remove its call nodes.");
		}

		// ── G5. 패스별 출력(O3)·커스텀 출력(O4) ──
		{
			// 패스별 출력: 반투명 대상 출력은 반투명 패스만, All 출력은 나머지 패스가 쓴다.
			Graph passGraph{ EGraphDomain::Shader };
			const auto allOut = Add(passGraph, registry, "Shader.MaterialOutput");
			const auto transparentOut = Add(passGraph, registry, "Shader.MaterialOutput");
			Accept(passGraph.SetInputValue(registry, { transparentOut, "target" }, std::int64_t{ 2 }));
			const auto allColor = Add(passGraph, registry, "Core.Float4");
			const auto transparentColor = Add(passGraph, registry, "Core.Float4");
			Accept(passGraph.SetInputValue(registry, { allColor, "value" }, std::array<float, 4>{ 0.5625f, 0.0f, 0.0f, 1.0f }));
			Accept(passGraph.SetInputValue(registry, { transparentColor, "value" }, std::array<float, 4>{ 0.6875f, 0.0f, 0.0f, 1.0f }));
			Accept(passGraph.Connect(registry, { allColor, "result" }, { allOut, "baseColor" }));
			Accept(passGraph.Connect(registry, { transparentColor, "result" }, { transparentOut, "baseColor" }));
			std::string gbufferPass, transparentPass;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(passGraph, registry, gbufferPass));
			Accept(ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(passGraph, registry, transparentPass));
			Expect(gbufferPass.find("5.62500000e-01f") != std::string::npos && gbufferPass.find("6.87500000e-01f") == std::string::npos,
				"The G-Buffer pass must use the All output.");
			Expect(transparentPass.find("6.87500000e-01f") != std::string::npos && transparentPass.find("5.62500000e-01f") == std::string::npos,
				"The forward transparent pass must prefer its own target output.");
			Accept(passGraph.SetInputValue(registry, { transparentOut, "target" }, std::int64_t{ 0 }));
			Expect(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(passGraph, registry, gbufferPass).Code == EGraphError::InvalidDocument,
				"Two active outputs for the same target must be rejected.");
			Accept(passGraph.SetInputValue(registry, { transparentOut, "target" }, std::int64_t{ 7 }));
			Expect(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(passGraph, registry, gbufferPass).Code == EGraphError::InvalidDefault,
				"An out-of-range output target must be rejected.");

			// 그림자 대상 정점 출력: 그림자 정점 셰이더만 그 WPO를 쓰고, 연결이 다르면 경고 대상이다.
			Graph shadowGraph{ EGraphDomain::Shader };
			Add(shadowGraph, registry, "Shader.SurfaceOutput");
			const auto mainVertex = Add(shadowGraph, registry, "Shader.VertexOutput");
			const auto shadowVertex = Add(shadowGraph, registry, "Shader.VertexOutput");
			Accept(shadowGraph.SetInputValue(registry, { shadowVertex, "target" }, std::int64_t{ 3 }));
			const auto mainOffset = Add(shadowGraph, registry, "Core.Float3");
			const auto shadowOffset = Add(shadowGraph, registry, "Core.Float3");
			Accept(shadowGraph.SetInputValue(registry, { mainOffset, "value" }, std::array<float, 3>{ 0.0f, 0.5625f, 0.0f }));
			Accept(shadowGraph.SetInputValue(registry, { shadowOffset, "value" }, std::array<float, 3>{ 0.0f, 0.8125f, 0.0f }));
			Accept(shadowGraph.Connect(registry, { mainOffset, "result" }, { mainVertex, "worldPositionOffset" }));
			ShaderGraphCompiledVS shadowVs;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(shadowGraph, registry, shadowVs));
			Expect(shadowVs.VertexShaderSource.find("5.62500000e-01f") != std::string::npos && shadowVs.ShadowVertexShaderSource.empty(),
				"An unlinked shadow-only vertex output must leave the shadow pass without WPO.");
			Expect(ShaderGraphCompiler::HasShadowVertexMismatch(shadowGraph, registry, EShaderOutputTarget::GBuffer),
				"Different WPO links for the shadow pass must be reported.");
			Accept(shadowGraph.Connect(registry, { shadowOffset, "result" }, { shadowVertex, "worldPositionOffset" }));
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialVS(shadowGraph, registry, shadowVs));
			Expect(shadowVs.ShadowVertexShaderSource.find("8.12500000e-01f") != std::string::npos &&
				shadowVs.ShadowVertexShaderSource.find("5.62500000e-01f") == std::string::npos &&
				shadowVs.VertexShaderSource.find("8.12500000e-01f") == std::string::npos, "The shadow vertex shader must use the shadow target output.");
			Accept(shadowGraph.SetInputValue(registry, { shadowVertex, "active" }, false));
			Expect(!ShaderGraphCompiler::HasShadowVertexMismatch(shadowGraph, registry, EShaderOutputTarget::GBuffer),
				"Shared WPO must not be reported as a mismatch.");

			// 커스텀 출력: 일반 셰이더는 바뀌지 않고, AOV 미리보기는 그 값을 Unlit 색으로 낸다.
			Graph aovGraph{ EGraphDomain::Shader };
			Add(aovGraph, registry, "Shader.MaterialOutput");
			const auto custom = Add(aovGraph, registry, "Shader.CustomOutputFloat");
			const auto customValue = Add(aovGraph, registry, "Core.Float");
			Accept(aovGraph.SetInputValue(registry, { customValue, "value" }, 0.8125f));
			Accept(aovGraph.Connect(registry, { customValue, "result" }, { custom, "value" }));
			std::string plainSource, aovSource;
			Accept(ShaderGraphCompiler::GenerateGBufferMaterialHlsl(aovGraph, registry, plainSource));
			Expect(plainSource.find("8.12500000e-01f") == std::string::npos, "Custom outputs must not change the normal shader.");
			Accept(ShaderGraphCompiler::GenerateAovPreviewHlsl(aovGraph, registry, custom, aovSource));
			Expect(aovSource.find("float4((8.12500000e-01f).xxx, 1.0f)") != std::string::npos &&
				aovSource.find("uint shadingModel = SHADING_MODEL_UNLIT;") != std::string::npos, "AOV preview must output the custom value unlit.");
			Expect(ShaderGraphCompiler::GenerateAovPreviewHlsl(aovGraph, registry, customValue, aovSource).Code == EGraphError::NodeNotFound,
				"AOV preview must reject a node that is not a custom output.");
			Expect(ShaderGraphCompiler::IsCustomOutputNode("Shader.CustomOutputFloat4") && !ShaderGraphCompiler::IsCustomOutputNode("Shader.MaterialOutput"),
				"Custom output node detection is wrong.");
		}

		std::cout << "Shader graph checks passed.\n";
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
