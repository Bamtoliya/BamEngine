#pragma once

#include "RHIResource.h"
#include "RHIShader.h"
#include "Functions.h"
#include "Vertex.h"
#include <cstddef>
#include <functional>
#include <vector>

struct RHIDepthStencilState
{
	bool depthTestEnable = true;
	bool depthWriteEnable = true;
	Engine::ECompareOp depthCompareOp = Engine::ECompareOp::Less;

	bool stencilTestEnable = false;
	Engine::uint8 stencilReadMask = 0xFF;
	Engine::uint8 stencilWriteMask = 0xFF;

	Engine::EStencilOp stencilFailOp = Engine::EStencilOp::Keep;
	Engine::EStencilOp stencilDepthFailOp = Engine::EStencilOp::Keep;
	Engine::EStencilOp stencilPassOp = Engine::EStencilOp::Keep;
	Engine::ECompareOp stencilCompareOp = Engine::ECompareOp::Always;
};

struct RHIPipelineDesc
{
	Engine::EPipelineType pipelineType = Engine::EPipelineType::Graphics;
	Engine::BlendState blendState = {};
	Engine::EFillMode fillMode =	Engine::EFillMode::Solid;
	Engine::ECullMode cullMode =	Engine::ECullMode::Back;
	Engine::EFrontFace frontFace =	Engine::EFrontFace::Clockwise;
	bool depthClipEnable = true;
	Engine::ETopology topology =	Engine::ETopology::TriangleList;
	Engine::RHIShader* vertexShader = nullptr;
	Engine::RHIShader* pixelShader = nullptr;
	Engine::RHIShader* computeShader = nullptr;
	Engine::RHIShader* geometryShader = nullptr;
	Engine::RHIShader* hullShader = nullptr;
	Engine::RHIShader* domainShader = nullptr;

	Engine::uint32 colorAttachmentCount = 1;
	Engine::ETextureFormat colorAttachmentFormats[MAX_RENDER_TARGET_COUNT] = { Engine::ETextureFormat::R8G8B8A8_UNORM, };
	Engine::ETextureFormat depthStencilAttachmentFormat = Engine::ETextureFormat::D32_FLOAT;

	RHIDepthStencilState depthStencilState;

	std::vector<Engine::InputLayoutDesc> inputLayouts;

	bool operator==(const RHIPipelineDesc& other) const
	{
		if (pipelineType != other.pipelineType) return false;
		if (blendState != other.blendState) return false;

		if (fillMode != other.fillMode) return false;
		if (cullMode != other.cullMode) return false;
		if (frontFace != other.frontFace) return false;
		if (depthClipEnable != other.depthClipEnable) return false;
		if (topology != other.topology) return false;

		if (vertexShader != other.vertexShader) return false;
		if (pixelShader != other.pixelShader) return false;
		if (computeShader != other.computeShader) return false;
		if (geometryShader != other.geometryShader) return false;
		if (hullShader != other.hullShader) return false;
		if (domainShader != other.domainShader) return false;

		if (colorAttachmentCount != other.colorAttachmentCount) return false;
		for (Engine::uint32 i = 0; i < colorAttachmentCount; ++i)
		{
			if (colorAttachmentFormats[i] != other.colorAttachmentFormats[i]) return false;
		}

		if (depthStencilAttachmentFormat != other.depthStencilAttachmentFormat) return false;

		if (depthStencilState.depthTestEnable != other.depthStencilState.depthTestEnable) return false;
		if (depthStencilState.depthWriteEnable != other.depthStencilState.depthWriteEnable) return false;
		if (depthStencilState.depthCompareOp != other.depthStencilState.depthCompareOp) return false;
		if (depthStencilState.stencilTestEnable != other.depthStencilState.stencilTestEnable) return false;
		if (depthStencilState.stencilReadMask != other.depthStencilState.stencilReadMask) return false;
		if (depthStencilState.stencilWriteMask != other.depthStencilState.stencilWriteMask) return false;
		if (depthStencilState.stencilFailOp != other.depthStencilState.stencilFailOp) return false;
		if (depthStencilState.stencilDepthFailOp != other.depthStencilState.stencilDepthFailOp) return false;
		if (depthStencilState.stencilPassOp != other.depthStencilState.stencilPassOp) return false;
		if (depthStencilState.stencilCompareOp != other.depthStencilState.stencilCompareOp) return false;

		if (inputLayouts.size() != other.inputLayouts.size()) return false;
		for (std::size_t i = 0; i < inputLayouts.size(); ++i)
		{
			if (!(inputLayouts[i] == other.inputLayouts[i])) return false;
		}

		return true;
	}
};

template<>
struct std::hash<RHIPipelineDesc>
{
	std::size_t operator()(const RHIPipelineDesc& desc) const
	{
		std::size_t seed = 0;
		HashCombine(seed, std::hash<int>()((int)desc.pipelineType));

		HashCombine(seed, std::hash<bool>()(desc.blendState.enable));
		HashCombine(seed, std::hash<bool>()(desc.blendState.enableColorWriteMask));
		HashCombine(seed, std::hash<int>()((int)desc.blendState.srcColor));
		HashCombine(seed, std::hash<int>()((int)desc.blendState.dstColor));
		HashCombine(seed, std::hash<int>()((int)desc.blendState.colorBlendOp));
		HashCombine(seed, std::hash<int>()((int)desc.blendState.srcAlpha));
		HashCombine(seed, std::hash<int>()((int)desc.blendState.dstAlpha));
		HashCombine(seed, std::hash<int>()((int)desc.blendState.alphaBlendOp));
		HashCombine(seed, std::hash<int>()((int)desc.blendState.colorWriteMask));

		HashCombine(seed, std::hash<int>()((int)desc.fillMode));
		HashCombine(seed, std::hash<int>()((int)desc.cullMode));
		HashCombine(seed, std::hash<int>()((int)desc.frontFace));
		HashCombine(seed, std::hash<bool>()(desc.depthClipEnable));
		HashCombine(seed, std::hash<int>()((int)desc.topology));
		HashCombine(seed, std::hash<void*>()(desc.vertexShader));
		HashCombine(seed, std::hash<void*>()(desc.pixelShader));

		HashCombine(seed, std::hash<int>()(desc.colorAttachmentCount));
		for (Engine::uint32 i = 0; i < desc.colorAttachmentCount; ++i)
		{
			HashCombine(seed, std::hash<int>()((int)desc.colorAttachmentFormats[i]));
		}
		HashCombine(seed, std::hash<int>()((int)desc.depthStencilAttachmentFormat));

		HashCombine(seed, std::hash<bool>()(desc.depthStencilState.depthTestEnable));
		HashCombine(seed, std::hash<bool>()(desc.depthStencilState.depthWriteEnable));
		HashCombine(seed, std::hash<int>()((int)desc.depthStencilState.depthCompareOp));
		HashCombine(seed, std::hash<bool>()(desc.depthStencilState.stencilTestEnable));

		HashCombine(seed, std::hash<std::size_t>()(desc.inputLayouts.size()));
		for (const auto& layout : desc.inputLayouts)
		{
			HashCombine(seed, std::hash<Engine::uint32>()(layout.stride));
			HashCombine(seed, std::hash<int>()((int)layout.inputRate));
			HashCombine(seed, std::hash<Engine::uint32>()(layout.instanceDataStepRate));
			for (const auto& attr : layout.elements)
			{
				HashCombine(seed, std::hash<Engine::uint32>()(attr.location));
				HashCombine(seed, std::hash<int>()((int)attr.format));
				HashCombine(seed, std::hash<Engine::uint32>()(attr.offset));
			}
		}

		return seed;
	}
};

BEGIN(Engine)
class ENGINE_API RHIPipeline : public RHIResource
{
protected:
	using DESC = RHIPipelineDesc;
	RHIPipeline(RHI* rhi) : RHIResource(rhi, ERHIResourceType::Pipeline) {}
	RHIPipeline(RHI* rhi, const DESC& desc) : RHIResource(rhi, ERHIResourceType::Pipeline), m_Desc(desc) {}
	virtual ~RHIPipeline() = default;
public:
	EPipelineType GetPipelineType() const { return m_Desc.pipelineType; }
	BlendState GetBlendState() const { return m_Desc.blendState; }
	EFillMode GetFillMode() const { return m_Desc.fillMode; }
	ECullMode GetCullMode() const { return m_Desc.cullMode; }
	EFrontFace GetFrontFace() const { return m_Desc.frontFace; }
	ETopology GetTopology() const { return m_Desc.topology; }

	void SetPipelineType(EPipelineType type) { m_Desc.pipelineType = type; }
	void SetBlendState(const BlendState& blendState) { m_Desc.blendState = blendState; }
	void SetFillMode(EFillMode mode) { m_Desc.fillMode = mode; }
	void SetCullMode(ECullMode mode) { m_Desc.cullMode = mode; }
	void SetFrontFace(EFrontFace face) { m_Desc.frontFace = face; }
	void SetTopology(ETopology topology) { m_Desc.topology = topology; }
public:
	virtual EResult Rebuild() { return EResult::NotImplemented; }
protected:
	DESC m_Desc;
};
END
