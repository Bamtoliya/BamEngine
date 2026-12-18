#if !defined(__EMSCRIPTEN__)

#include "VulkanPipeline.h"
#include "VulkanRHI.h"
#include "VulkanShader.h"
#include "Logger.h"

BEGIN(Engine)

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
		if (VkDevice device = vkRHI->GetDevice())
			vkDestroyPipeline(device, m_Pipeline, nullptr);
		m_Pipeline = VK_NULL_HANDLE;
	}
	m_PipelineLayout = VK_NULL_HANDLE;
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
	VkPipelineLayout pipelineLayout = usesRaytracing
		? vkRHI->GetRaytracingPipelineLayout()
		: vkRHI->GetComputePipelineLayout();
	if (pipelineLayout == VK_NULL_HANDLE)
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
	if (vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &newPipeline) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanPipeline: vkCreateComputePipelines failed.");
		return EResult::Fail;
	}

	DestroyPipeline();
	m_Pipeline = newPipeline;
	m_PipelineLayout = pipelineLayout;
	m_UsesRaytracingLayout = usesRaytracing;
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

	if (!m_Desc.vertexShader || !m_Desc.pixelShader)
	{
		ENGINE_LOG_ERROR("VulkanPipeline: graphics pipeline requires both vertex and pixel shaders.");
		return EResult::InvalidArgument;
	}

	auto* vs = static_cast<VulkanShader*>(m_Desc.vertexShader);
	auto* ps = static_cast<VulkanShader*>(m_Desc.pixelShader);
	if (vs->GetShaderModule() == VK_NULL_HANDLE || ps->GetShaderModule() == VK_NULL_HANDLE)
		return EResult::InvalidArgument;

	VkPipelineShaderStageCreateInfo stages[2]{};
	stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
	stages[0].module = vs->GetShaderModule();
	stages[0].pName = vs->GetEntryPoint().empty() ? "main" : vs->GetEntryPoint().c_str();

	stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
	stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
	stages[1].module = ps->GetShaderModule();
	stages[1].pName = ps->GetEntryPoint().empty() ? "main" : ps->GetEntryPoint().c_str();

	std::vector<VkVertexInputBindingDescription> bindingDescs;
	std::vector<VkVertexInputAttributeDescription> attrDescs;
	bindingDescs.reserve(m_Desc.inputLayouts.size());
	for (uint32 slot = 0; slot < static_cast<uint32>(m_Desc.inputLayouts.size()); ++slot)
	{
		const InputLayoutDesc& layout = m_Desc.inputLayouts[slot];
		VkVertexInputBindingDescription binding{};
		binding.binding = slot;
		binding.stride = layout.stride;
		binding.inputRate = ToVkVertexInputRate(layout.inputRate);
		bindingDescs.push_back(binding);

		for (const auto& elem : layout.elements)
		{
			VkVertexInputAttributeDescription attr{};
			attr.location = elem.location;
			attr.binding = slot;
			attr.format = ToVkVertexFormat(elem.format);
			attr.offset = elem.offset;
			attrDescs.push_back(attr);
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

	VkPipelineLayout pipelineLayout = vkRHI->GetDefaultPipelineLayout();

	VkGraphicsPipelineCreateInfo pipelineInfo{};
	pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
	pipelineInfo.pNext = &renderingInfo;
	pipelineInfo.stageCount = 2;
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
	if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &newPipeline) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanPipeline: vkCreateGraphicsPipelines failed.");
		return EResult::Fail;
	}

	DestroyPipeline();
	m_Pipeline = newPipeline;
	m_PipelineLayout = pipelineLayout;
	m_UsesRaytracingLayout = false;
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
