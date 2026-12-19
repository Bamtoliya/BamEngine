#if defined(__EMSCRIPTEN__)

#include "WebGPUShader.h"
#include "WebGPURHI.h"
#include "PakArchive.h"
#include <filesystem>
#include <string>

BEGIN(Engine)

WebGPUShader* WebGPUShader::Create(RHI* rhi, const DESC& desc)
{
	auto* instance = new WebGPUShader(rhi);
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

EResult WebGPUShader::Initialize(const DESC& desc)
{
	m_ShaderType = desc.shaderType;
	m_EntryPoint = desc.entryPoint.empty() ? "main" : desc.entryPoint;

	if (!desc.shaderBytecode.empty())
	{
		m_ShaderBytecode = desc.shaderBytecode;
		return CreateModuleFromSource(reinterpret_cast<const char*>(m_ShaderBytecode.data()), m_ShaderBytecode.size());
	}

	if (desc.filePath.empty()) return EResult::InvalidArgument;

	if (IsFailure(PakMountManager::Get().ReadBytesWithFallback(desc.filePath, m_ShaderBytecode)) || m_ShaderBytecode.empty())
	{
		ENGINE_LOG_WARN("WebGPUShader: shader file unavailable in pak/disk '{}'; keeping empty module.",
			std::filesystem::path(desc.filePath).string());
		return EResult::Success;
	}

	return CreateModuleFromSource(reinterpret_cast<const char*>(m_ShaderBytecode.data()), m_ShaderBytecode.size());
}

void WebGPUShader::UpdateBytecode(const std::vector<uint8>& bytecode)
{
	m_ShaderBytecode = bytecode;
	if (!m_ShaderBytecode.empty())
	{
		(void)CreateModuleFromSource(reinterpret_cast<const char*>(m_ShaderBytecode.data()), m_ShaderBytecode.size());
	}
}

EResult WebGPUShader::CreateModuleFromSource(const char* wgslCode, std::size_t length)
{
	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetDevice() || !wgslCode || length == 0) return EResult::Fail;

	if (m_ShaderModule)
	{
		wgpuShaderModuleRelease(m_ShaderModule);
		m_ShaderModule = nullptr;
	}

	WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
	source.code = { wgslCode, length };

	WGPUShaderModuleDescriptor moduleDesc = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
	moduleDesc.nextInChain = &source.chain;

	m_ShaderModule = wgpuDeviceCreateShaderModule(webgpuRHI->GetDevice(), &moduleDesc);
	return m_ShaderModule ? EResult::Success : EResult::Fail;
}

void WebGPUShader::Free()
{
	if (m_ShaderModule)
	{
		wgpuShaderModuleRelease(m_ShaderModule);
		m_ShaderModule = nullptr;
	}
	m_ShaderBytecode.clear();
	RHIResource::Free();
}

END

#endif
