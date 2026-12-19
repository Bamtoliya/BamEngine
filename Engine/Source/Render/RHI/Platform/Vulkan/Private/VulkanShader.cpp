#if !defined(__EMSCRIPTEN__)

#include "VulkanShader.h"
#include "VulkanRHI.h"
#include "PakArchive.h"
#include "Unicode.h"
#include "Logger.h"
#include <spirv_cross_c.h>
#include <cctype>
#include <string_view>

BEGIN(Engine)

namespace
{
	EVulkanImageDim ClassifySpvImageDim(spvc_compiler compiler, spvc_type type)
	{
		if (!type)
			return EVulkanImageDim::Unknown;
		const SpvDim dim = spvc_type_get_image_dimension(type);
		const bool arrayed = (spvc_type_get_image_arrayed(type) != SPVC_FALSE);
		switch (dim)
		{
		case SpvDim2D:
		{
			if (arrayed)
				return EVulkanImageDim::Tex2DArray;
			if (compiler)
			{
				const spvc_type_id sampledId = spvc_type_get_image_sampled_type(type);
				spvc_type sampledType = sampledId ? spvc_compiler_get_type_handle(compiler, sampledId) : nullptr;
				if (sampledType && spvc_type_get_basetype(sampledType) == SPVC_BASETYPE_UINT32)
					return EVulkanImageDim::Tex2DUint;
			}
			return EVulkanImageDim::Tex2D;
		}
		case SpvDim3D:
			return EVulkanImageDim::Tex3D;
		case SpvDimCube:
			return EVulkanImageDim::TexCube;
		default:
			return EVulkanImageDim::Unknown;
		}
	}

	bool ParseHlslSemanticName(const char* rawName, std::string& outSemantic, uint32& outIndex)
	{
		if (!rawName || rawName[0] == '\0')
			return false;
		std::string_view view(rawName);
		if (view.starts_with("in.var."))
			view.remove_prefix(7);
		else if (view.starts_with("in_var_"))
			view.remove_prefix(7);
		else
			return false;

		if (view.empty())
			return false;

		size_t split = view.size();
		while (split > 0 && std::isdigit(static_cast<unsigned char>(view[split - 1])))
			--split;

		if (split == 0)
			return false;

		outSemantic.clear();
		outSemantic.reserve(split);
		for (size_t i = 0; i < split; ++i)
			outSemantic.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(view[i]))));

		outIndex = 0u;
		if (split < view.size())
		{
			uint32 val = 0u;
			for (size_t i = split; i < view.size(); ++i)
				val = val * 10u + static_cast<uint32>(view[i] - '0');
			outIndex = val;
		}
		return true;
	}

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
	ReflectSpirvMetadata(bytecode);
	return EResult::Success;
}

void VulkanShader::ReflectSpirvMetadata(const std::vector<uint8>& bytecode)
{
	m_Set3StorageBufferMask = 0u;
	m_Set1ImageDims.fill(EVulkanImageDim::Unknown);
	m_Set3ImageDims.fill(EVulkanImageDim::Unknown);
	m_Set1ArrayCounts.fill(1u);
	m_Set3ArrayCounts.fill(1u);
	m_VertexInputs.clear();

	if (bytecode.size() < 20u || (bytecode.size() % sizeof(uint32)) != 0u)
		return;

	spvc_context context = nullptr;
	spvc_parsed_ir ir = nullptr;
	spvc_compiler compiler = nullptr;
	spvc_resources resources = nullptr;

	if (spvc_context_create(&context) != SPVC_SUCCESS)
		return;

	const auto* spirvWords = reinterpret_cast<const SpvId*>(bytecode.data());
	const size_t wordCount = bytecode.size() / sizeof(uint32);

	if (spvc_context_parse_spirv(context, spirvWords, wordCount, &ir) != SPVC_SUCCESS ||
		spvc_context_create_compiler(context, SPVC_BACKEND_NONE, ir, SPVC_CAPTURE_MODE_TAKE_OWNERSHIP, &compiler) != SPVC_SUCCESS)
	{
		spvc_context_destroy(context);
		return;
	}

	const spvc_entry_point* entryPoints = nullptr;
	size_t numEntryPoints = 0;
	if (spvc_compiler_get_entry_points(compiler, &entryPoints, &numEntryPoints) == SPVC_SUCCESS && numEntryPoints > 0)
		spvc_compiler_set_entry_point(compiler, entryPoints[0].name, entryPoints[0].execution_model);

	if (spvc_compiler_create_shader_resources(compiler, &resources) != SPVC_SUCCESS)
	{
		spvc_context_destroy(context);
		return;
	}

	// Set 3 SRV 구간(binding 16..16+SET3_SRV_SLOTS-1) 중 StorageBuffer로 선언된 슬롯 비트마스크 수집
	{
		const spvc_reflected_resource* list = nullptr;
		size_t count = 0;
		if (spvc_resources_get_resource_list_for_type(resources, SPVC_RESOURCE_TYPE_STORAGE_BUFFER, &list, &count) == SPVC_SUCCESS)
		{
			for (size_t i = 0; i < count; ++i)
			{
				const spvc_reflected_resource& res = list[i];
				if (!spvc_compiler_has_decoration(compiler, res.id, SpvDecorationDescriptorSet) ||
					!spvc_compiler_has_decoration(compiler, res.id, SpvDecorationBinding))
					continue;
				const uint32 set = spvc_compiler_get_decoration(compiler, res.id, SpvDecorationDescriptorSet);
				const uint32 binding = spvc_compiler_get_decoration(compiler, res.id, SpvDecorationBinding);
				if (set == 3u && binding >= VulkanRHI::BINDING_SHIFT_SRV &&
					binding < VulkanRHI::BINDING_SHIFT_SRV + SET3_SRV_SLOTS)
				{
					m_Set3StorageBufferMask |= (1u << (binding - VulkanRHI::BINDING_SHIFT_SRV));
				}
			}
		}
	}

	// Set 1 / Set 3 Sampled/Separate Image의 기대 차원(2D/2DArray/3D/Cube) 및 배열 길이(예: terrainLayerAlbedo[8]) 수집
	auto collectImageDims = [&](spvc_resource_type resType)
	{
		const spvc_reflected_resource* list = nullptr;
		size_t count = 0;
		if (spvc_resources_get_resource_list_for_type(resources, resType, &list, &count) != SPVC_SUCCESS)
			return;
		for (size_t i = 0; i < count; ++i)
		{
			const spvc_reflected_resource& res = list[i];
			if (!spvc_compiler_has_decoration(compiler, res.id, SpvDecorationDescriptorSet) ||
				!spvc_compiler_has_decoration(compiler, res.id, SpvDecorationBinding))
				continue;
			const uint32 set = spvc_compiler_get_decoration(compiler, res.id, SpvDecorationDescriptorSet);
			const uint32 binding = spvc_compiler_get_decoration(compiler, res.id, SpvDecorationBinding);
			spvc_type type = spvc_compiler_get_type_handle(compiler, res.type_id);
			const EVulkanImageDim dim = ClassifySpvImageDim(compiler, type);

			uint32 arrCount = 1u;
			if (type && spvc_type_get_num_array_dimensions(type) > 0u && spvc_type_array_dimension_is_literal(type, 0u))
			{
				const uint32 literalDim = spvc_type_get_array_dimension(type, 0u);
				if (literalDim > 1u)
					arrCount = literalDim;
			}

			if (set == 1u && binding >= VulkanRHI::BINDING_SHIFT_SRV &&
				binding < VulkanRHI::BINDING_SHIFT_SRV + SET1_SRV_SLOTS)
			{
				const uint32 slot = binding - VulkanRHI::BINDING_SHIFT_SRV;
				const uint32 clamped = (std::min)(arrCount, SET1_SRV_SLOTS - slot);
				if (clamped > m_Set1ArrayCounts[slot])
					m_Set1ArrayCounts[slot] = static_cast<uint8>(clamped);
				if (dim != EVulkanImageDim::Unknown)
				{
					for (uint32 k = 0; k < clamped; ++k)
						m_Set1ImageDims[slot + k] = dim;
				}
			}
			else if (set == 3u && binding >= VulkanRHI::BINDING_SHIFT_SRV &&
				binding < VulkanRHI::BINDING_SHIFT_SRV + SET3_SRV_SLOTS)
			{
				const uint32 slot = binding - VulkanRHI::BINDING_SHIFT_SRV;
				const uint32 clamped = (std::min)(arrCount, SET3_SRV_SLOTS - slot);
				if (clamped > m_Set3ArrayCounts[slot])
					m_Set3ArrayCounts[slot] = static_cast<uint8>(clamped);
				if (dim != EVulkanImageDim::Unknown)
				{
					for (uint32 k = 0; k < clamped; ++k)
						m_Set3ImageDims[slot + k] = dim;
				}
			}
		}
	};
	collectImageDims(SPVC_RESOURCE_TYPE_SEPARATE_IMAGE);
	collectImageDims(SPVC_RESOURCE_TYPE_SAMPLED_IMAGE);

	// 정점 셰이더 입력 시맨틱 -> SPIR-V Location 매핑 수집
	if (m_ShaderType == EShaderType::Vertex)
	{
		const spvc_reflected_resource* list = nullptr;
		size_t count = 0;
		if (spvc_resources_get_resource_list_for_type(resources, SPVC_RESOURCE_TYPE_STAGE_INPUT, &list, &count) == SPVC_SUCCESS)
		{
			for (size_t i = 0; i < count; ++i)
			{
				const spvc_reflected_resource& res = list[i];
				if (!spvc_compiler_has_decoration(compiler, res.id, SpvDecorationLocation))
					continue;
				std::string semantic;
				uint32 semanticIdx = 0u;
				if (!ParseHlslSemanticName(res.name, semantic, semanticIdx))
					continue;
				const uint32 loc = spvc_compiler_get_decoration(compiler, res.id, SpvDecorationLocation);
				m_VertexInputs.push_back({ std::move(semantic), semanticIdx, loc });
			}
		}
	}

	spvc_context_destroy(context);
}

void VulkanShader::DestroyModule()
{
	if (m_ShaderModule != VK_NULL_HANDLE && m_RHI)
	{
		auto* vkRHI = static_cast<VulkanRHI*>(m_RHI);
		vkRHI->DeferDestroyShaderModule(m_ShaderModule);
		m_ShaderModule = VK_NULL_HANDLE;
	}
}

EResult VulkanShader::Initialize(const DESC& desc)
{
	m_ShaderType = desc.shaderType;
	m_EntryPoint = desc.entryPoint.empty() ? "main" : desc.entryPoint;
	if (!desc.shaderBytecode.empty())
		return CreateModuleFromBytecode(desc.shaderBytecode);

	if (!desc.filePath.empty())
	{
		std::vector<uint8> loadedBytecode;
		const EResult readRes = PakMountManager::Get().ReadBytesWithFallback(desc.filePath, loadedBytecode);
		if (readRes != EResult::Success)
		{
			ENGINE_LOG_ERROR("VulkanShader: failed to read SPIR-V file '{}'.", Engine::Unicode::WideToUtf8(desc.filePath));
			return readRes;
		}
		return CreateModuleFromBytecode(loadedBytecode);
	}

	ENGINE_LOG_ERROR("VulkanShader: neither shaderBytecode nor filePath was provided.");
	return EResult::InvalidArgument;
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
