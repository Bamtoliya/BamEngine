#if !defined(__EMSCRIPTEN__)

#include "VulkanShader.h"
#include "VulkanRHI.h"
#include "Logger.h"

BEGIN(Engine)

EResult VulkanShader::CreateModuleFromBytecode(const std::vector<uint8>& bytecode)
{
	if (!m_RHI || bytecode.empty() || (bytecode.size() % sizeof(uint32)) != 0)
	{
		ENGINE_LOG_ERROR("VulkanShader: SPIR-V bytecode is empty or not 4-byte aligned (bytes={}).", bytecode.size());
		return EResult::InvalidArgument;
	}

	auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
	VkDevice device = vkRHI->GetDevice();
	if (!device)
		return EResult::Fail;

	VkShaderModuleCreateInfo createInfo{};
	createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
	createInfo.codeSize = bytecode.size();
	createInfo.pCode = reinterpret_cast<const uint32*>(bytecode.data());

	VkShaderModule newModule = VK_NULL_HANDLE;
	if (vkCreateShaderModule(device, &createInfo, nullptr, &newModule) != VK_SUCCESS)
	{
		ENGINE_LOG_ERROR("VulkanShader: vkCreateShaderModule failed.");
		return EResult::Fail;
	}

	DestroyModule();
	m_ShaderModule = newModule;
	m_ShaderBytecode = bytecode;
	return EResult::Success;
}

void VulkanShader::DestroyModule()
{
	if (m_ShaderModule != VK_NULL_HANDLE && m_RHI)
	{
		auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
		if (VkDevice device = vkRHI->GetDevice())
			vkDestroyShaderModule(device, m_ShaderModule, nullptr);
		m_ShaderModule = VK_NULL_HANDLE;
	}
}

EResult VulkanShader::Initialize(const DESC& desc)
{
	m_ShaderType = desc.shaderType;
	m_EntryPoint = desc.entryPoint.empty() ? "main" : desc.entryPoint;
	return CreateModuleFromBytecode(desc.shaderBytecode);
}

VulkanShader* VulkanShader::Create(RHI* rhi, const DESC& desc)
{
	auto* instance = new VulkanShader(rhi);
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void VulkanShader::UpdateBytecode(const std::vector<uint8>& bytecode)
{
	(void)CreateModuleFromBytecode(bytecode);
}

void VulkanShader::Free()
{
	DestroyModule();
	m_ShaderBytecode.clear();
	RHIResource::Free();
}

END

#endif
