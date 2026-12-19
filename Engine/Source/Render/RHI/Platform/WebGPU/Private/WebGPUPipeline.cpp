#if defined(__EMSCRIPTEN__)

#include "WebGPUPipeline.h"
#include "WebGPURHI.h"
#include "WebGPUShader.h"
#include "WebGPUTexture.h"
#include <algorithm>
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

	WGPUBindGroupLayoutEntry ToBindGroupLayoutEntry(const WebGPUPipelineBinding& b)
	{
		WGPUBindGroupLayoutEntry e = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
		e.binding = b.binding;
		e.visibility = b.visibility;

		switch (b.kind)
		{
		case EWebGPUBindingKind::UniformBuffer:
			e.buffer.type = WGPUBufferBindingType_Uniform;
			break;
		case EWebGPUBindingKind::ReadOnlyStorageBuffer:
			e.buffer.type = WGPUBufferBindingType_ReadOnlyStorage;
			break;
		case EWebGPUBindingKind::StorageBuffer:
			e.buffer.type = WGPUBufferBindingType_Storage;
			break;
		case EWebGPUBindingKind::Texture2D:
			e.texture.sampleType = WGPUTextureSampleType_Float;
			e.texture.viewDimension = WGPUTextureViewDimension_2D;
			break;
		case EWebGPUBindingKind::Texture2DUnfilterable:
			e.texture.sampleType = WGPUTextureSampleType_UnfilterableFloat;
			e.texture.viewDimension = WGPUTextureViewDimension_2D;
			break;
		case EWebGPUBindingKind::Texture2DUint:
			e.texture.sampleType = WGPUTextureSampleType_Uint;
			e.texture.viewDimension = WGPUTextureViewDimension_2D;
			break;
		case EWebGPUBindingKind::Texture2DSint:
			e.texture.sampleType = WGPUTextureSampleType_Sint;
			e.texture.viewDimension = WGPUTextureViewDimension_2D;
			break;
		case EWebGPUBindingKind::Texture3D:
			e.texture.sampleType = WGPUTextureSampleType_Float;
			e.texture.viewDimension = WGPUTextureViewDimension_3D;
			break;
		case EWebGPUBindingKind::TextureCube:
			e.texture.sampleType = WGPUTextureSampleType_Float;
			e.texture.viewDimension = WGPUTextureViewDimension_Cube;
			break;
		case EWebGPUBindingKind::Texture2DArray:
			e.texture.sampleType = WGPUTextureSampleType_Float;
			e.texture.viewDimension = WGPUTextureViewDimension_2DArray;
			break;
		case EWebGPUBindingKind::TextureDepth2D:
			e.texture.sampleType = WGPUTextureSampleType_Depth;
			e.texture.viewDimension = WGPUTextureViewDimension_2D;
			break;
		case EWebGPUBindingKind::TextureDepthCube:
			e.texture.sampleType = WGPUTextureSampleType_Depth;
			e.texture.viewDimension = WGPUTextureViewDimension_Cube;
			break;
		case EWebGPUBindingKind::Sampler:
			e.sampler.type = WGPUSamplerBindingType_Filtering;
			break;
		case EWebGPUBindingKind::NonFilteringSampler:
			e.sampler.type = WGPUSamplerBindingType_NonFiltering;
			break;
		case EWebGPUBindingKind::ComparisonSampler:
			e.sampler.type = WGPUSamplerBindingType_Comparison;
			break;
		case EWebGPUBindingKind::StorageTexture2D:
			e.storageTexture.access = b.storageAccess;
			e.storageTexture.format = b.storageFormat != WGPUTextureFormat_Undefined ? b.storageFormat : WGPUTextureFormat_RGBA16Float;
			e.storageTexture.viewDimension = WGPUTextureViewDimension_2D;
			break;
		case EWebGPUBindingKind::StorageTexture3D:
			e.storageTexture.access = b.storageAccess;
			e.storageTexture.format = b.storageFormat != WGPUTextureFormat_Undefined ? b.storageFormat : WGPUTextureFormat_RGBA16Float;
			e.storageTexture.viewDimension = WGPUTextureViewDimension_3D;
			break;
		}
		return e;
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

bool WebGPUPipeline::BuildDynamicLayout(const WebGPUShader* vs, const WebGPUShader* ps, const WebGPUShader* cs)
{
	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetDevice()) return false;

	ReleaseLayout();

	const bool legacyVs = (vs && vs->UsesLegacySingleGroupLayout());
	const bool legacyPs = (ps && ps->UsesLegacySingleGroupLayout());
	if (!cs && (legacyVs || legacyPs))
	{
		m_UsesLegacyLayout = true;
		return true;
	}

	auto mergeShader = [&](const WebGPUShader* shader, WGPUShaderStage stage)
	{
		if (!shader) return;
		for (const auto& info : shader->GetBindings())
		{
			if (info.group >= MAX_BIND_GROUPS) continue;
			auto& list = m_GroupBindings[info.group];
			auto it = std::find_if(list.begin(), list.end(), [&](const WebGPUPipelineBinding& existing)
			{
				return existing.binding == info.binding;
			});
			if (it != list.end())
			{
				it->visibility |= stage;
				// If either stage samples a texture, promote from Unfilterable to Filterable Float
				if (it->kind == EWebGPUBindingKind::Texture2DUnfilterable && info.kind == EWebGPUBindingKind::Texture2D)
				{
					it->kind = EWebGPUBindingKind::Texture2D;
				}
			}
			else
			{
				WebGPUPipelineBinding b{};
				b.binding = info.binding;
				b.kind = info.kind;
				b.storageFormat = info.storageFormat;
				b.storageAccess = info.storageAccess;
				b.visibility = stage;
				list.push_back(b);
			}
			m_BindGroupCount = std::max(m_BindGroupCount, info.group + 1u);
		}
	};

	mergeShader(vs, WGPUShaderStage_Vertex);
	mergeShader(ps, WGPUShaderStage_Fragment);
	mergeShader(cs, WGPUShaderStage_Compute);

	if (m_BindGroupCount == 0u)
	{
		WGPUPipelineLayoutDescriptor plDesc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
		plDesc.bindGroupLayoutCount = 0;
		plDesc.bindGroupLayouts = nullptr;
		m_PipelineLayout = wgpuDeviceCreatePipelineLayout(webgpuRHI->GetDevice(), &plDesc);
		return m_PipelineLayout != nullptr;
	}

	for (uint32 g = 0; g < m_BindGroupCount; ++g)
	{
		std::sort(m_GroupBindings[g].begin(), m_GroupBindings[g].end(),
			[](const WebGPUPipelineBinding& a, const WebGPUPipelineBinding& b) { return a.binding < b.binding; });

		std::vector<WGPUBindGroupLayoutEntry> entries;
		entries.reserve(m_GroupBindings[g].size());
		for (const auto& b : m_GroupBindings[g])
		{
			entries.push_back(ToBindGroupLayoutEntry(b));
		}

		WGPUBindGroupLayoutDescriptor bglDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
		bglDesc.entryCount = entries.size();
		bglDesc.entries = entries.empty() ? nullptr : entries.data();
		m_BindGroupLayouts[g] = wgpuDeviceCreateBindGroupLayout(webgpuRHI->GetDevice(), &bglDesc);
		if (!m_BindGroupLayouts[g])
		{
			ReleaseLayout();
			return false;
		}
	}

	WGPUPipelineLayoutDescriptor plDesc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
	plDesc.bindGroupLayoutCount = m_BindGroupCount;
	plDesc.bindGroupLayouts = m_BindGroupLayouts.data();
	m_PipelineLayout = wgpuDeviceCreatePipelineLayout(webgpuRHI->GetDevice(), &plDesc);
	if (!m_PipelineLayout)
	{
		ReleaseLayout();
		return false;
	}
	return true;
}

void WebGPUPipeline::ReleaseLayout()
{
	if (m_PipelineLayout)
	{
		wgpuPipelineLayoutRelease(m_PipelineLayout);
		m_PipelineLayout = nullptr;
	}
	for (auto& bgl : m_BindGroupLayouts)
	{
		if (bgl)
		{
			wgpuBindGroupLayoutRelease(bgl);
			bgl = nullptr;
		}
	}
	for (auto& vec : m_GroupBindings) vec.clear();
	m_BindGroupCount = 0;
	m_UsesLegacyLayout = false;
}

EResult WebGPUPipeline::Initialize(const DESC& desc)
{
	if (desc.pipelineType == EPipelineType::Compute)
	{
		return InitializeCompute(desc);
	}
	return InitializeGraphics(desc);
}

EResult WebGPUPipeline::InitializeCompute(const DESC& desc)
{
	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetDevice()) return EResult::Fail;

	auto* cs = static_cast<WebGPUShader*>(desc.computeShader);
	if (!cs || !cs->GetShaderModule()) return EResult::InvalidArgument;

	if (!BuildDynamicLayout(nullptr, nullptr, cs)) return EResult::Fail;

	WGPUComputePipelineDescriptor computeDesc = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
	computeDesc.layout = m_PipelineLayout;
	computeDesc.compute.module = cs->GetShaderModule();
	computeDesc.compute.entryPoint = { cs->GetEntryPoint().c_str(), cs->GetEntryPoint().size() };

	m_ComputePipeline = wgpuDeviceCreateComputePipeline(webgpuRHI->GetDevice(), &computeDesc);
	return m_ComputePipeline ? EResult::Success : EResult::Fail;
}

EResult WebGPUPipeline::InitializeGraphics(const DESC& desc)
{
	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetDevice()) return EResult::Fail;

	auto* vs = static_cast<WebGPUShader*>(desc.vertexShader);
	auto* ps = static_cast<WebGPUShader*>(desc.pixelShader);
	if (!vs || !vs->GetShaderModule()) return EResult::InvalidArgument;
	if (desc.colorAttachmentCount > 0 && (!ps || !ps->GetShaderModule())) return EResult::InvalidArgument;

	if (!BuildDynamicLayout(vs, ps, nullptr)) return EResult::Fail;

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

	const uint32 targetCount = desc.colorAttachmentCount;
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
	bool hasFragment = false;
	if (ps && ps->GetShaderModule())
	{
		hasFragment = true;
		fragment.module = ps->GetShaderModule();
		fragment.entryPoint = { ps->GetEntryPoint().c_str(), ps->GetEntryPoint().size() };
		fragment.targetCount = colorTargets.size();
		fragment.targets = colorTargets.empty() ? nullptr : colorTargets.data();
	}

	WGPUDepthStencilState depthStencil = WGPU_DEPTH_STENCIL_STATE_INIT;
	bool useDepthStencil = false;
	const WGPUTextureFormat depthFormat = WebGPUTexture::ToWGPUFormat(desc.depthStencilAttachmentFormat);
	if (depthFormat != WGPUTextureFormat_Undefined)
	{
		useDepthStencil = true;
		depthStencil.format = depthFormat;
		depthStencil.depthWriteEnabled = desc.depthStencilState.depthWriteEnable ? WGPUOptionalBool_True : WGPUOptionalBool_False;
		depthStencil.depthCompare = desc.depthStencilState.depthTestEnable
			? ToWGPUCompareOp(desc.depthStencilState.depthCompareOp)
			: WGPUCompareFunction_Always;
	}

	WGPURenderPipelineDescriptor pipelineDesc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
	pipelineDesc.layout = m_UsesLegacyLayout ? webgpuRHI->GetDefaultPipelineLayout() : m_PipelineLayout;
	pipelineDesc.vertex.module = vs->GetShaderModule();
	pipelineDesc.vertex.entryPoint = { vs->GetEntryPoint().c_str(), vs->GetEntryPoint().size() };
	pipelineDesc.vertex.bufferCount = vertexBuffers.size();
	pipelineDesc.vertex.buffers = vertexBuffers.empty() ? nullptr : vertexBuffers.data();

	pipelineDesc.primitive.topology = ToWGPUTopology(desc.topology);
	pipelineDesc.primitive.cullMode = ToWGPUCullMode(desc.cullMode);
	pipelineDesc.primitive.frontFace = (desc.frontFace == EFrontFace::CounterClockwise)
		? WGPUFrontFace_CCW
		: WGPUFrontFace_CW;

	pipelineDesc.fragment = hasFragment ? &fragment : nullptr;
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
	if (m_ComputePipeline)
	{
		wgpuComputePipelineRelease(m_ComputePipeline);
		m_ComputePipeline = nullptr;
	}
	ReleaseLayout();
	RHIResource::Free();
}

END

#endif
