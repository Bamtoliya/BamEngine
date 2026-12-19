#if defined(__EMSCRIPTEN__)

#include "WebGPUPipeline.h"
#include "WebGPURHI.h"
#include "WebGPUShader.h"
#include "WebGPUTexture.h"
#include <vector>

BEGIN(Engine)

namespace
{
	WGPUVertexFormat ToWGPUVertexFormat(EVertexElementFormat format)
	{
		switch (format)
		{
		case EVertexElementFormat::Float: return WGPUVertexFormat_Float32;
		case EVertexElementFormat::Float2: return WGPUVertexFormat_Float32x2;
		case EVertexElementFormat::Float3: return WGPUVertexFormat_Float32x3;
		case EVertexElementFormat::Float4: return WGPUVertexFormat_Float32x4;
		case EVertexElementFormat::Int: return WGPUVertexFormat_Sint32;
		case EVertexElementFormat::Int2: return WGPUVertexFormat_Sint32x2;
		case EVertexElementFormat::Int3: return WGPUVertexFormat_Sint32x3;
		case EVertexElementFormat::Int4: return WGPUVertexFormat_Sint32x4;
		case EVertexElementFormat::UInt: return WGPUVertexFormat_Uint32;
		case EVertexElementFormat::UInt2: return WGPUVertexFormat_Uint32x2;
		case EVertexElementFormat::UInt3: return WGPUVertexFormat_Uint32x3;
		case EVertexElementFormat::UInt4: return WGPUVertexFormat_Uint32x4;
		case EVertexElementFormat::UByte4_Norm: return WGPUVertexFormat_Unorm8x4;
		case EVertexElementFormat::Byte4_Norm: return WGPUVertexFormat_Snorm8x4;
		default: return WGPUVertexFormat_Float32x3;
		}
	}

	WGPUPrimitiveTopology ToWGPUTopology(ETopology topology)
	{
		switch (topology)
		{
		case ETopology::TriangleStrip: return WGPUPrimitiveTopology_TriangleStrip;
		case ETopology::LineList: return WGPUPrimitiveTopology_LineList;
		case ETopology::LineStrip: return WGPUPrimitiveTopology_LineStrip;
		case ETopology::PointList: return WGPUPrimitiveTopology_PointList;
		default: return WGPUPrimitiveTopology_TriangleList;
		}
	}

	WGPUCullMode ToWGPUCullMode(ECullMode cullMode)
	{
		switch (cullMode)
		{
		case ECullMode::Front: return WGPUCullMode_Front;
		case ECullMode::Back: return WGPUCullMode_Back;
		default: return WGPUCullMode_None;
		}
	}

	WGPUCompareFunction ToWGPUCompareOp(ECompareOp op)
	{
		switch (op)
		{
		case ECompareOp::Never: return WGPUCompareFunction_Never;
		case ECompareOp::Less: return WGPUCompareFunction_Less;
		case ECompareOp::Equal: return WGPUCompareFunction_Equal;
		case ECompareOp::LessOrEqual: return WGPUCompareFunction_LessEqual;
		case ECompareOp::Greater: return WGPUCompareFunction_Greater;
		case ECompareOp::NotEqual: return WGPUCompareFunction_NotEqual;
		case ECompareOp::GreaterOrEqual: return WGPUCompareFunction_GreaterEqual;
		default: return WGPUCompareFunction_Always;
		}
	}

	WGPUBlendFactor ToWGPUBlendFactor(EBlendFactor factor)
	{
		switch (factor)
		{
		case EBlendFactor::Zero: return WGPUBlendFactor_Zero;
		case EBlendFactor::One: return WGPUBlendFactor_One;
		case EBlendFactor::SrcColor: return WGPUBlendFactor_Src;
		case EBlendFactor::InvSrcColor: return WGPUBlendFactor_OneMinusSrc;
		case EBlendFactor::SrcAlpha: return WGPUBlendFactor_SrcAlpha;
		case EBlendFactor::InvSrcAlpha: return WGPUBlendFactor_OneMinusSrcAlpha;
		case EBlendFactor::DstColor: return WGPUBlendFactor_Dst;
		case EBlendFactor::InvDstColor: return WGPUBlendFactor_OneMinusDst;
		case EBlendFactor::DstAlpha: return WGPUBlendFactor_DstAlpha;
		case EBlendFactor::InvDstAlpha: return WGPUBlendFactor_OneMinusDstAlpha;
		case EBlendFactor::SrcAlphaSaturate: return WGPUBlendFactor_SrcAlphaSaturated;
		default: return WGPUBlendFactor_One;
		}
	}

	WGPUBlendOperation ToWGPUBlendOp(EBlendOp op)
	{
		switch (op)
		{
		case EBlendOp::Subtract: return WGPUBlendOperation_Subtract;
		case EBlendOp::RevSubtract: return WGPUBlendOperation_ReverseSubtract;
		case EBlendOp::Min: return WGPUBlendOperation_Min;
		case EBlendOp::Max: return WGPUBlendOperation_Max;
		default: return WGPUBlendOperation_Add;
		}
	}

	WGPUColorWriteMask ToWGPUWriteMask(const BlendState& blend)
	{
		if (!blend.enableColorWriteMask) return WGPUColorWriteMask_All;
		WGPUColorWriteMask mask = WGPUColorWriteMask_None;
		if ((blend.colorWriteMask & EColorChannel::R) != EColorChannel::NONE) mask |= WGPUColorWriteMask_Red;
		if ((blend.colorWriteMask & EColorChannel::G) != EColorChannel::NONE) mask |= WGPUColorWriteMask_Green;
		if ((blend.colorWriteMask & EColorChannel::B) != EColorChannel::NONE) mask |= WGPUColorWriteMask_Blue;
		if ((blend.colorWriteMask & EColorChannel::A) != EColorChannel::NONE) mask |= WGPUColorWriteMask_Alpha;
		return mask;
	}
}

WebGPUPipeline* WebGPUPipeline::Create(RHI* rhi, const DESC& desc)
{
	auto* instance = new WebGPUPipeline(rhi, desc);
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

EResult WebGPUPipeline::Initialize(const DESC& desc)
{
	if (desc.pipelineType != EPipelineType::Graphics) return EResult::NotImplemented;

	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetDevice()) return EResult::Fail;

	auto* vs = static_cast<WebGPUShader*>(desc.vertexShader);
	auto* ps = static_cast<WebGPUShader*>(desc.pixelShader);
	if (!vs || !vs->GetShaderModule() || !ps || !ps->GetShaderModule()) return EResult::InvalidArgument;

	std::vector<std::vector<WGPUVertexAttribute>> attributeStorage(desc.inputLayouts.size());
	std::vector<WGPUVertexBufferLayout> vertexBuffers;
	vertexBuffers.reserve(desc.inputLayouts.size());

	for (std::size_t i = 0; i < desc.inputLayouts.size(); ++i)
	{
		const auto& layout = desc.inputLayouts[i];
		auto& attrs = attributeStorage[i];
		attrs.reserve(layout.elements.size());

		for (const auto& elem : layout.elements)
		{
			WGPUVertexAttribute attr = WGPU_VERTEX_ATTRIBUTE_INIT;
			attr.format = ToWGPUVertexFormat(elem.format);
			attr.offset = elem.offset;
			attr.shaderLocation = elem.location;
			attrs.push_back(attr);
		}

		WGPUVertexBufferLayout vbLayout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
		vbLayout.stepMode = (layout.inputRate == EVertexInputRate::PerInstance)
			? WGPUVertexStepMode_Instance
			: WGPUVertexStepMode_Vertex;
		vbLayout.arrayStride = layout.stride;
		vbLayout.attributeCount = attrs.size();
		vbLayout.attributes = attrs.data();
		vertexBuffers.push_back(vbLayout);
	}

	WGPUBlendState blendState = WGPU_BLEND_STATE_INIT;
	blendState.color.operation = ToWGPUBlendOp(desc.blendState.colorBlendOp);
	blendState.color.srcFactor = ToWGPUBlendFactor(desc.blendState.srcColor);
	blendState.color.dstFactor = ToWGPUBlendFactor(desc.blendState.dstColor);
	blendState.alpha.operation = ToWGPUBlendOp(desc.blendState.alphaBlendOp);
	blendState.alpha.srcFactor = ToWGPUBlendFactor(desc.blendState.srcAlpha);
	blendState.alpha.dstFactor = ToWGPUBlendFactor(desc.blendState.dstAlpha);

	const uint32 targetCount = desc.colorAttachmentCount > 0 ? desc.colorAttachmentCount : 1u;
	std::vector<WGPUColorTargetState> colorTargets(targetCount, WGPU_COLOR_TARGET_STATE_INIT);
	for (uint32 i = 0; i < targetCount; ++i)
	{
		WGPUTextureFormat fmt = WebGPUTexture::ToWGPUFormat(desc.colorAttachmentFormats[i]);
		if (fmt == WGPUTextureFormat_Undefined) fmt = webgpuRHI->GetNativeSwapChainFormat();
		colorTargets[i].format = fmt;
		colorTargets[i].writeMask = ToWGPUWriteMask(desc.blendState);
		if (desc.blendState.enable)
		{
			colorTargets[i].blend = &blendState;
		}
	}

	WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
	fragment.module = ps->GetShaderModule();
	fragment.entryPoint = { ps->GetEntryPoint().c_str(), ps->GetEntryPoint().size() };
	fragment.targetCount = colorTargets.size();
	fragment.targets = colorTargets.data();

	WGPUDepthStencilState depthStencil = WGPU_DEPTH_STENCIL_STATE_INIT;
	bool useDepthStencil = false;
	const WGPUTextureFormat depthFormat = WebGPUTexture::ToWGPUFormat(desc.depthStencilAttachmentFormat);
	if (depthFormat != WGPUTextureFormat_Undefined &&
		(desc.depthStencilState.depthTestEnable || desc.depthStencilState.depthWriteEnable))
	{
		useDepthStencil = true;
		depthStencil.format = depthFormat;
		depthStencil.depthWriteEnabled = desc.depthStencilState.depthWriteEnable ? WGPUOptionalBool_True : WGPUOptionalBool_False;
		depthStencil.depthCompare = desc.depthStencilState.depthTestEnable
			? ToWGPUCompareOp(desc.depthStencilState.depthCompareOp)
			: WGPUCompareFunction_Always;
	}

	WGPURenderPipelineDescriptor pipelineDesc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
	pipelineDesc.layout = webgpuRHI->GetDefaultPipelineLayout();
	pipelineDesc.vertex.module = vs->GetShaderModule();
	pipelineDesc.vertex.entryPoint = { vs->GetEntryPoint().c_str(), vs->GetEntryPoint().size() };
	pipelineDesc.vertex.bufferCount = vertexBuffers.size();
	pipelineDesc.vertex.buffers = vertexBuffers.data();

	pipelineDesc.primitive.topology = ToWGPUTopology(desc.topology);
	pipelineDesc.primitive.cullMode = ToWGPUCullMode(desc.cullMode);
	pipelineDesc.primitive.frontFace = (desc.frontFace == EFrontFace::CounterClockwise)
		? WGPUFrontFace_CCW
		: WGPUFrontFace_CW;

	pipelineDesc.fragment = &fragment;
	pipelineDesc.depthStencil = useDepthStencil ? &depthStencil : nullptr;

	m_RenderPipeline = wgpuDeviceCreateRenderPipeline(webgpuRHI->GetDevice(), &pipelineDesc);
	return m_RenderPipeline ? EResult::Success : EResult::Fail;
}

void WebGPUPipeline::Free()
{
	if (m_RenderPipeline)
	{
		wgpuRenderPipelineRelease(m_RenderPipeline);
		m_RenderPipeline = nullptr;
	}
	RHIResource::Free();
}

END

#endif
