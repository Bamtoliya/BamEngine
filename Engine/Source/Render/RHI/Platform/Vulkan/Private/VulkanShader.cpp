#if !defined(__EMSCRIPTEN__)

#include "VulkanShader.h"
#include "VulkanRHI.h"
#include "Logger.h"

BEGIN(Engine)

namespace
{
	// SPIR-V 바이너리에서 RayQueryKHR 기능(OpCapability 4472) 또는 OpTypeAccelerationStructureKHR(5341)를 탐지한다.
	bool DetectSpirvAccelerationStructure(const std::vector<uint8>& bytecode)
	{
		if (bytecode.size() < 20u || (bytecode.size() % sizeof(uint32)) != 0u)
			return false;
		const auto* words = reinterpret_cast<const uint32*>(bytecode.data());
		const size_t wordCount = bytecode.size() / sizeof(uint32);
		constexpr uint32 kSpirvMagic = 0x07230203u;
		if (words[0] != kSpirvMagic)
			return false;

		constexpr uint32 kOpCapability = 17u;
		constexpr uint32 kCapabilityRayQueryKHR = 4472u;
		constexpr uint32 kOpTypeAccelerationStructureKHR = 5341u;
		constexpr uint32 kOpFunction = 54u;

		size_t idx = 5u;
		while (idx < wordCount)
		{
			const uint32 inst = words[idx];
			const uint32 len = inst >> 16u;
			const uint32 op = inst & 0xFFFFu;
			if (len == 0u || idx + len > wordCount)
				break;
			if (op == kOpFunction)
				break; // 타입·Capability 선언은 함수 본문 이전에 모두 끝난다.
			if (op == kOpTypeAccelerationStructureKHR)
				return true;
			if (op == kOpCapability && len >= 2u && words[idx + 1u] == kCapabilityRayQueryKHR)
				return true;
			idx += len;
		}
		return false;
	}
}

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
	m_UsesAccelerationStructure = DetectSpirvAccelerationStructure(bytecode);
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
