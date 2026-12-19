#if !defined(__EMSCRIPTEN__)

#include "VulkanPipeline.h"
#include "VulkanRHI.h"
#include "VulkanShader.h"
#include "Logger.h"
#include "Functions.h"
#include <cctype>
#include <unordered_set>

BEGIN(Engine)

namespace
{
	template<size_t N>
	void MergeImageDims(std::array<EVulkanImageDim, N>& dst, const std::array<EVulkanImageDim, N>& src)
	{
		for (size_t i = 0; i < N; ++i)
		{
			if (src[i] != EVulkanImageDim::Unknown)
				dst[i] = src[i];
		}
	}

	template<size_t N>
	void MergeArrayCounts(std::array<uint8, N>& dst, const std::array<uint8, N>& src)
	{
		for (size_t i = 0; i < N; ++i)
		{
			if (src[i] > dst[i])
				dst[i] = src[i];
		}
	}
}

EResult VulkanPipeline::Initialize(const DESC& desc)
{
	Safe_AddRef(desc.vertexShader);
	Safe_AddRef(desc.pixelShader);
	Safe_AddRef(desc.computeShader);
	return (desc.pipelineType == EPipelineType::Compute) ? CreateComputePipeline() : CreateGraphicsPipeline();
}

VulkanPipeline* VulkanPipeline::Create(RHI* rhi, const DESC& desc)
{
	auto* instance = new VulkanPipeline(rhi, desc);
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void VulkanPipeline::DestroyPipeline()
{
	if (m_Pipeline != VK_NULL_HANDLE && m_RHI)
	{
		auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
		vkRHI->InvalidatePipelineBinding(this);
		vkRHI->DeferDestroyPipeline(m_Pipeline);
		m_Pipeline = VK_NULL_HANDLE;
	}
	m_PipelineLayout = VK_NULL_HANDLE;
	m_Set1Layout = VK_NULL_HANDLE;
	m_Set3Layout = VK_NULL_HANDLE;
}

EResult VulkanPipeline::CreateComputePipeline()
{
	if (!m_RHI || !m_Desc.computeShader)
	{
		ENGINE_LOG_ERROR("VulkanPipeline: compute pipeline requires a valid computeShader.");
		return EResult::InvalidArgument;
	}

	auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
	VkDevice device = vkRHI->GetDevice();
	if (!device)
		return EResult::Fail;

	auto* cs = static_cast<VulkanShader*>(m_Desc.computeShader);
	if (cs->GetShaderModule() == VK_NULL_HANDLE)
		return EResult::InvalidArgument;

	VkPipelineShaderStageCreateInfo stage{};
	stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	stage.module = cs->GetShaderModule();
	stage.pName = cs->GetEntryPoint().empty() ? "main" : cs->GetEntryPoint().c_str();

	const bool usesRaytracing = cs->UsesAccelerationStructure();
	const uint32 ssboMask = cs->GetSet3StorageBufferMask();
	const auto& set1ArrayCounts = cs->GetSet1ArrayCounts();
	const auto& set3ArrayCounts = cs->GetSet3ArrayCounts();
	VkDescriptorSetLayout set1Layout = VK_NULL_HANDLE;
	VkDescriptorSetLayout set3Layout = VK_NULL_HANDLE;
	VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
	if (IsFailure(vkRHI->GetOrCreatePipelineLayout(set1ArrayCounts, ssboMask, set3ArrayCounts, true, usesRaytracing,
		set1Layout, set3Layout, pipelineLayout)) || pipelineLayout == VK_NULL_HANDLE)
	{
		ENGINE_LOG_ERROR("VulkanPipeline: required {} pipeline layout is unavailable on this device.",
			usesRaytracing ? "raytracing compute" : "compute");
		return EResult::NotImplemented;
	}

	VkComputePipelineCreateInfo info{};
	info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
	info.stage = stage;
	info.layout = pipelineLayout;

	VkPipeline newPipeline = VK_NULL_HANDLE;
	if (vkCreateComputePipelines(device, vkRHI->GetPipelineCache(), 1, &info, nullptr, &newPipeline) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanPipeline: vkCreateComputePipelines failed.");
		return EResult::Fail;
	}
	vkRHI->MarkPipelineCacheDirty();

	DestroyPipeline();
	m_Pipeline = newPipeline;
	m_PipelineLayout = pipelineLayout;
	m_Set1Layout = set1Layout;
	m_Set3Layout = set3Layout;
	m_Set3StorageBufferMask = ssboMask;
	m_UsesRaytracingLayout = usesRaytracing;
	m_Set1ImageDims = cs->GetSet1ImageDims();
	m_Set3ImageDims = cs->GetSet3ImageDims();
	m_Set1ArrayCounts = set1ArrayCounts;
	m_Set3ArrayCounts = set3ArrayCounts;
	return EResult::Success;
}

EResult VulkanPipeline::CreateGraphicsPipeline()
{
	if (!m_RHI)
		return EResult::InvalidArgument;

	if (m_Desc.pipelineType == EPipelineType::Compute)
		return CreateComputePipeline();

	auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
	VkDevice device = vkRHI->GetDevice();
	if (!device)
		return EResult::Fail;

	if (!m_Desc.vertexShader)
	{
		ENGINE_LOG_ERROR("VulkanPipeline: graphics pipeline requires a valid vertexShader.");
		return EResult::InvalidArgument;
	}

	auto* vs = static_cast<VulkanShader*>(m_Desc.vertexShader);
	auto* ps = m_Desc.pixelShader ? static_cast<VulkanShader*>(m_Desc.pixelShader) : nullptr;
	if (vs->GetShaderModule() == VK_NULL_HANDLE || (ps && ps->GetShaderModule() == VK_NULL_HANDLE))
		return EResult::InvalidArgument;

	VkPipelineShaderStageCreateInfo stages[2]{};
	uint32 stageCount = 1u;
	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vs->GetShaderModule();
	stages[0].pName = vs->GetEntryPoint().empty() ? "main" : vs->GetEntryPoint().c_str();

	if (ps)
	{
		stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		stages[1].module = ps->GetShaderModule();
		stages[1].pName = ps->GetEntryPoint().empty() ? "main" : ps->GetEntryPoint().c_str();
		stageCount = 2u;
	}

	std::vector<VkVertexInputBindingDescription> bindingDescs;
	std::vector<VkVertexInputAttributeDescription> attrDescs;
	const auto& reflectedInputs = vs->GetVertexInputs();

	// 1) DXC SPIR-V 시맨틱(in.var.POSITION 등)이 있으면 시맨틱·인덱스 매칭으로 정확한 SPIR-V Location을 배정한다.
	if (!reflectedInputs.empty())
	{
		std::unordered_set<uint32> usedLocations;
		for (uint32 slot = 0; slot < static_cast<uint32>(m_Desc.inputLayouts.size()); ++slot)
		{
			const InputLayoutDesc& layout = m_Desc.inputLayouts[slot];
			bool slotUsed = false;
			for (const auto& elem : layout.elements)
			{
				const std::string upperSem = ToUpperAscii(elem.semanticName);
				for (const auto& inputSlot : reflectedInputs)
				{
					if (inputSlot.SemanticName == upperSem && inputSlot.SemanticIndex == elem.semanticIndex)
					{
						if (usedLocations.insert(inputSlot.Location).second)
						{
							VkVertexInputAttributeDescription attr{};
							attr.location = inputSlot.Location;
							attr.binding = slot;
							attr.format = ToVkVertexFormat(elem.format);
							attr.offset = elem.offset;
							attrDescs.push_back(attr);
							slotUsed = true;
						}
						break;
					}
				}
			}
			if (slotUsed)
			{
				VkVertexInputBindingDescription binding{};
				binding.binding = slot;
				binding.stride = layout.stride;
				binding.inputRate = ToVkVertexInputRate(layout.inputRate);
				bindingDescs.push_back(binding);
			}
		}
	}

	// 2) 시맨틱 이름이 없는 수동 SPIR-V/GLSL 셰이더 폴백: 중복 location 방지하며 순차 배정한다.
	if (attrDescs.empty() && !m_Desc.inputLayouts.empty())
	{
		std::unordered_set<uint32> usedLocations;
		uint32 nextSequentialLocation = 0u;
		bindingDescs.reserve(m_Desc.inputLayouts.size());
		for (uint32 slot = 0; slot < static_cast<uint32>(m_Desc.inputLayouts.size()); ++slot)
		{
			const InputLayoutDesc& layout = m_Desc.inputLayouts[slot];
			if (layout.elements.empty())
				continue;
			VkVertexInputBindingDescription binding{};
			binding.binding = slot;
			binding.stride = layout.stride;
			binding.inputRate = ToVkVertexInputRate(layout.inputRate);
			bindingDescs.push_back(binding);

			for (const auto& elem : layout.elements)
			{
				uint32 loc = elem.location;
				if (!usedLocations.insert(loc).second)
				{
					while (!usedLocations.insert(nextSequentialLocation).second)
						++nextSequentialLocation;
					loc = nextSequentialLocation++;
				}
				VkVertexInputAttributeDescription attr{};
				attr.location = loc;
				attr.binding = slot;
				attr.format = ToVkVertexFormat(elem.format);
				attr.offset = elem.offset;
				attrDescs.push_back(attr);
			}
		}
	}

	VkPipelineVertexInputStateCreateInfo vertexInput{};
	vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
	vertexInput.vertexBindingDescriptionCount = static_cast<uint32>(bindingDescs.size());
	vertexInput.pVertexBindingDescriptions = bindingDescs.empty() ? nullptr : bindingDescs.data();
	vertexInput.vertexAttributeDescriptionCount = static_cast<uint32>(attrDescs.size());
	vertexInput.pVertexAttributeDescriptions = attrDescs.empty() ? nullptr : attrDescs.data();

	VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
	inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
	inputAssembly.topology = ToVkPrimitiveTopology(m_Desc.topology);
	inputAssembly.primitiveRestartEnable = VK_FALSE;

	VkPipelineViewportStateCreateInfo viewportState{};
	viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
	viewportState.viewportCount = 1;
	viewportState.scissorCount = 1;

	VkPipelineRasterizationStateCreateInfo rasterizer{};
	rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
	rasterizer.depthClampEnable = VK_FALSE;
	rasterizer.rasterizerDiscardEnable = VK_FALSE;
	rasterizer.polygonMode = ToVkPolygonMode(m_Desc.fillMode);
	rasterizer.cullMode = ToVkCullMode(m_Desc.cullMode);
	rasterizer.frontFace = ToVkFrontFace(m_Desc.frontFace);
	rasterizer.depthBiasEnable = VK_FALSE;
	rasterizer.lineWidth = 1.0f;

	VkPipelineMultisampleStateCreateInfo multisampling{};
	multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
	multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	multisampling.sampleShadingEnable = VK_FALSE;

	VkPipelineDepthStencilStateCreateInfo depthStencil{};
	depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
	depthStencil.depthTestEnable = m_Desc.depthStencilState.depthTestEnable ? VK_TRUE : VK_FALSE;
	depthStencil.depthWriteEnable = m_Desc.depthStencilState.depthWriteEnable ? VK_TRUE : VK_FALSE;
	depthStencil.depthCompareOp = ToVkCompareOp(m_Desc.depthStencilState.depthCompareOp);
	depthStencil.depthBoundsTestEnable = VK_FALSE;
	depthStencil.stencilTestEnable = m_Desc.depthStencilState.stencilTestEnable ? VK_TRUE : VK_FALSE;
	depthStencil.front.failOp = ToVkStencilOp(m_Desc.depthStencilState.stencilFailOp);
	depthStencil.front.depthFailOp = ToVkStencilOp(m_Desc.depthStencilState.stencilDepthFailOp);
	depthStencil.front.passOp = ToVkStencilOp(m_Desc.depthStencilState.stencilPassOp);
	depthStencil.front.compareOp = ToVkCompareOp(m_Desc.depthStencilState.stencilCompareOp);
	depthStencil.front.compareMask = m_Desc.depthStencilState.stencilReadMask;
	depthStencil.front.writeMask = m_Desc.depthStencilState.stencilWriteMask;
	depthStencil.back = depthStencil.front;

	const uint32 colorCount = (m_Desc.colorAttachmentCount <= MAX_RENDER_TARGET_COUNT)
		? m_Desc.colorAttachmentCount : MAX_RENDER_TARGET_COUNT;
	std::vector<VkFormat> colorFormats(colorCount, VK_FORMAT_R8G8B8A8_UNORM);
	std::vector<VkPipelineColorBlendAttachmentState> blendAttachments(colorCount);
	for (uint32 i = 0; i < colorCount; ++i)
	{
		colorFormats[i] = ToVkFormat(m_Desc.colorAttachmentFormats[i]);
		auto& att = blendAttachments[i];
		att.blendEnable = m_Desc.blendState.enable ? VK_TRUE : VK_FALSE;
		att.srcColorBlendFactor = ToVkBlendFactor(m_Desc.blendState.srcColor);
		att.dstColorBlendFactor = ToVkBlendFactor(m_Desc.blendState.dstColor);
		att.colorBlendOp = ToVkBlendOp(m_Desc.blendState.colorBlendOp);
		att.srcAlphaBlendFactor = ToVkBlendFactor(m_Desc.blendState.srcAlpha);
		att.dstAlphaBlendFactor = ToVkBlendFactor(m_Desc.blendState.dstAlpha);
		att.alphaBlendOp = ToVkBlendOp(m_Desc.blendState.alphaBlendOp);
		att.colorWriteMask = m_Desc.blendState.enableColorWriteMask
			? ToVkColorWriteMask(m_Desc.blendState.colorWriteMask)
			: (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT);
	}

	VkPipelineColorBlendStateCreateInfo colorBlending{};
	colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
	colorBlending.logicOpEnable = VK_FALSE;
	colorBlending.attachmentCount = colorCount;
	colorBlending.pAttachments = blendAttachments.empty() ? nullptr : blendAttachments.data();

	const VkDynamicState dynamicStates[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
	VkPipelineDynamicStateCreateInfo dynamicState{};
	dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
	dynamicState.dynamicStateCount = 2;
	dynamicState.pDynamicStates = dynamicStates;

	VkPipelineRenderingCreateInfo renderingInfo{};
	renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
	renderingInfo.colorAttachmentCount = colorCount;
	renderingInfo.pColorAttachmentFormats = colorFormats.empty() ? nullptr : colorFormats.data();
	if (m_Desc.depthStencilAttachmentFormat != ETextureFormat::UNKNOWN)
	{
		const VkFormat depthFmt = ToVkFormat(m_Desc.depthStencilAttachmentFormat);
		renderingInfo.depthAttachmentFormat = depthFmt;
		if (HasStencilVkFormat(depthFmt))
			renderingInfo.stencilAttachmentFormat = depthFmt;
	}

	const uint32 ssboMask = vs->GetSet3StorageBufferMask() | (ps ? ps->GetSet3StorageBufferMask() : 0u);
	std::array<uint8, VulkanShader::SET1_SRV_SLOTS> set1ArrayCounts = vs->GetSet1ArrayCounts();
	std::array<uint8, VulkanShader::SET3_SRV_SLOTS> set3ArrayCounts = vs->GetSet3ArrayCounts();
	if (ps)
	{
		MergeArrayCounts(set1ArrayCounts, ps->GetSet1ArrayCounts());
		MergeArrayCounts(set3ArrayCounts, ps->GetSet3ArrayCounts());
	}
	VkDescriptorSetLayout set1Layout = VK_NULL_HANDLE;
	VkDescriptorSetLayout set3Layout = VK_NULL_HANDLE;
	VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
	if (IsFailure(vkRHI->GetOrCreatePipelineLayout(set1ArrayCounts, ssboMask, set3ArrayCounts, false, false,
		set1Layout, set3Layout, pipelineLayout)) || pipelineLayout == VK_NULL_HANDLE)
	{
		ENGINE_LOG_ERROR("VulkanPipeline: failed to resolve graphics pipeline layout (ssboMask=0x{:X}).", ssboMask);
		return EResult::Fail;
	}

	VkGraphicsPipelineCreateInfo pipelineInfo{};
	pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	pipelineInfo.pNext = &renderingInfo;
	pipelineInfo.stageCount = stageCount;
	pipelineInfo.pStages = stages;
	pipelineInfo.pVertexInputState = &vertexInput;
	pipelineInfo.pInputAssemblyState = &inputAssembly;
	pipelineInfo.pViewportState = &viewportState;
	pipelineInfo.pRasterizationState = &rasterizer;
	pipelineInfo.pMultisampleState = &multisampling;
	pipelineInfo.pDepthStencilState = &depthStencil;
	pipelineInfo.pColorBlendState = &colorBlending;
	pipelineInfo.pDynamicState = &dynamicState;
	pipelineInfo.layout = pipelineLayout;
	pipelineInfo.renderPass = VK_NULL_HANDLE;
	pipelineInfo.subpass = 0;

	VkPipeline newPipeline = VK_NULL_HANDLE;
	if (vkCreateGraphicsPipelines(device, vkRHI->GetPipelineCache(), 1, &pipelineInfo, nullptr, &newPipeline) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanPipeline: vkCreateGraphicsPipelines failed.");
		return EResult::Fail;
	}
	vkRHI->MarkPipelineCacheDirty();

	std::array<EVulkanImageDim, VulkanShader::SET1_SRV_SLOTS> set1Dims = vs->GetSet1ImageDims();
	std::array<EVulkanImageDim, VulkanShader::SET3_SRV_SLOTS> set3Dims = vs->GetSet3ImageDims();
	if (ps)
	{
		MergeImageDims(set1Dims, ps->GetSet1ImageDims());
		MergeImageDims(set3Dims, ps->GetSet3ImageDims());
	}

	DestroyPipeline();
	m_Pipeline = newPipeline;
	m_PipelineLayout = pipelineLayout;
	m_Set1Layout = set1Layout;
	m_Set3Layout = set3Layout;
	m_Set3StorageBufferMask = ssboMask;
	m_UsesRaytracingLayout = false;
	m_Set1ImageDims = set1Dims;
	m_Set3ImageDims = set3Dims;
	m_Set1ArrayCounts = set1ArrayCounts;
	m_Set3ArrayCounts = set3ArrayCounts;
	return EResult::Success;
}

EResult VulkanPipeline::Rebuild()
{
	return (m_Desc.pipelineType == EPipelineType::Compute) ? CreateComputePipeline() : CreateGraphicsPipeline();
}

void VulkanPipeline::Free()
{
	DestroyPipeline();
	Safe_Release(m_Desc.vertexShader);
	Safe_Release(m_Desc.pixelShader);
	Safe_Release(m_Desc.computeShader);
	RHIResource::Free();
}

END

#endif
