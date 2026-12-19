#pragma once

#include "ShaderGraphCompiler.h"
#include "GraphValue.h"
#include "ShaderNodeLibrary.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine::ShaderGraphInternal
{
	inline constexpr int GraphTextureSlotCount = 8;
	inline constexpr std::string_view DiffuseTextureDeclaration =
		"Texture2D diffuseMap : register(t0, space1);\nSamplerState materialSampler : register(s0, space1);\n";

	enum class EShaderStage
	{
		Vertex,
		Pixel
	};

	extern thread_local bool t_TerrainDomain;
	extern thread_local bool t_DecalDomain;
	extern thread_local bool t_PostProcessDomain;
	extern thread_local bool t_ForwardTransparentDomain;
	extern thread_local bool t_ParticleDomain;
	extern thread_local GraphNodeId t_AovPreviewNode;
	extern thread_local std::vector<std::pair<std::string, std::string>>* t_HoistedLocals;

	struct TerrainDomainScope
	{
		TerrainDomainScope() { t_TerrainDomain = true; }
		~TerrainDomainScope() { t_TerrainDomain = false; }
	};

	struct DecalDomainScope
	{
		DecalDomainScope() { t_DecalDomain = true; }
		~DecalDomainScope() { t_DecalDomain = false; }
	};

	struct PostProcessDomainScope
	{
		PostProcessDomainScope() { t_PostProcessDomain = true; }
		~PostProcessDomainScope() { t_PostProcessDomain = false; }
	};

	struct ForwardTransparentScope
	{
		ForwardTransparentScope() { t_ForwardTransparentDomain = true; }
		~ForwardTransparentScope() { t_ForwardTransparentDomain = false; }
	};

	struct ParticleDomainScope
	{
		ParticleDomainScope() { t_ParticleDomain = true; }
		~ParticleDomainScope() { t_ParticleDomain = false; }
	};

	struct AovPreviewScope
	{
		explicit AovPreviewScope(GraphNodeId node) { t_AovPreviewNode = node; }
		~AovPreviewScope() { t_AovPreviewNode = 0; }
	};

	struct HoistScope
	{
		std::vector<std::pair<std::string, std::string>> Locals;
		std::vector<std::pair<std::string, std::string>>* Previous = nullptr;
		HoistScope() : Previous(t_HoistedLocals) { t_HoistedLocals = &Locals; }
		~HoistScope() { t_HoistedLocals = Previous; }
	};

	struct GraphSamplerPlan
	{
		std::vector<std::pair<GraphNodeId, uint32>> NodeRegisters;
		std::vector<MaterialSamplerDescriptor> Samplers;
		GraphNodeId InvalidNode = 0;
		GraphNodeId OverflowNode = 0;

		std::optional<uint32> Find(GraphNodeId node) const
		{
			for (const auto& [id, reg] : NodeRegisters)
				if (id == node) return reg;
			return std::nullopt;
		}
	};

	bool HasInputLink(const Graph& graph, GraphNodeId nodeId, const std::string& pinName);

	struct ShaderOutputs
	{
		const GraphNode* Color = nullptr;
		const GraphNode* Material = nullptr;
		const GraphNode* Surface = nullptr;
		const GraphNode* Vertex = nullptr;
		const GraphNode* Displacement = nullptr;

		bool IsMaterial() const { return Color == nullptr; }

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

	// Shared formatting, layout & codegen helpers (ShaderGraphCompiler.cpp)
	std::string FormatFloat(float value);
	std::string FormatFloat2(const std::array<float, 2>& value);
	std::string FormatFloat3(const std::array<float, 3>& value);
	std::string FormatFloat4(const std::array<float, 4>& value);
	std::string SanitizeCustomMemberName(const std::string& rawName);
	const char* HlslTypeForParameter(EMaterialParameterType type);
	std::string BuildMaterialConstantsHlsl(const MaterialBufferLayout& layout);
	bool UsesWeatherOcclusion(const Graph& graph);
	bool UsesWorldStamp(const Graph& graph);
	bool UsesLiquidSurface(const Graph& graph);
	void InjectWeatherOcclusionInclude(const Graph& graph, std::string& source);
	std::optional<EGraphPinType> CustomOutputType(const std::string& type);
	int TerrainLayerIndex(const GraphNode& node);
	int GraphTextureSlot(const GraphNode& node);
	int GraphTextureMode(const GraphNode& node);
	std::string GraphTextureName(int slot);
	std::string GraphSamplerName(int slot);
	int LibraryTextureSlot(const GraphNode& node, const ShaderNodeDefinition& definition, const std::string& key);
	std::string GraphSlotTextureType(const Graph& graph, int slot);
	std::string SceneSamplingHlsl(int positionRegister);
	void ReplaceAll(std::string& text, const std::string& from, const std::string& to);
	std::array<bool, GraphTextureSlotCount> GraphTextureSlotsInUse(const Graph& graph);
	std::string GraphNodeSamplerName(uint32 reg);
	GraphSamplerPlan BuildGraphSamplerPlan(const Graph& graph);
	GraphNodeId LinkedSamplerNode(const Graph& graph, GraphNodeId textureSample);
	bool SamplesGraphTexture0(const std::string& expression);
	std::string BuildGraphTextureHlsl(const Graph& graph, bool declareDiffuse = false);
	std::string BuildGraphNodeHlsl(const Graph& graph, EShaderStage stage);
	std::string HoistedLocalsHlsl();
	const char* HlslTypeForPin(EGraphPinType type);
	std::string BuildNormalCalculationHlsl(const std::string& normalExpr, bool hasNormalLink);
	bool IsSupportedShaderNode(const std::string& type);
	bool IsActiveOutput(const GraphNode& node);
	std::int64_t OutputTarget(const GraphNode& node);
	GraphDiagnostic ValidateShaderGraph(const Graph& graph, const GraphRegistry& registry, ShaderOutputs& outOutputs,
		EShaderOutputTarget pass = EShaderOutputTarget::GBuffer);

	// Expression & node emitter (ShaderGraphExpressions.cpp)
	GraphDiagnostic ResolveInputExpression(
		const Graph& graph, const GraphRegistry& registry,
		GraphPinReference inputPin, EGraphPinType expectedType, EShaderStage stage,
		std::vector<GraphPinReference>& callStack, std::string& outExpression);
	GraphDiagnostic ResolveLinkedOutput(
		const Graph& graph, const GraphRegistry& registry, const ShaderOutputs& outputs,
		const char* pin, EGraphPinType type, EShaderStage stage,
		std::vector<GraphPinReference>& callStack, std::string& expression, bool* outLinked = nullptr);
	GraphDiagnostic ResolveProducerOutput(
		const Graph& graph, const GraphRegistry& registry,
		GraphPinReference outputPin, EGraphPinType expectedType, EShaderStage stage,
		std::vector<GraphPinReference>& callStack, std::string& outExpression);
	GraphDiagnostic ResolveShaderOutputColor(
		const Graph& graph, const GraphRegistry& registry,
		ShaderOutputs& outputs, std::vector<GraphPinReference>& callStack, std::string& outColor);

	// Shadow VS helper (ShaderGraphSurfaceDomains.cpp)
	std::string BuildShadowDepthMaterialVSHlsl(
		const std::string& materialConstantsBlock, const std::string& wpoExpression,
		const std::string& nodeHlsl, const std::string& locals);
}
