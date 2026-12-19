#if defined(__EMSCRIPTEN__)

#include "WebGPUShader.h"
#include "WebGPURHI.h"
#include "PakArchive.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <string>

BEGIN(Engine)

namespace
{
	bool ParseAttrUint(const std::string& line, const char* attrPrefix, uint32& outValue)
	{
		const std::size_t pos = line.find(attrPrefix);
		if (pos == std::string::npos) return false;
		std::size_t idx = pos + std::strlen(attrPrefix);
		while (idx < line.size() && std::isspace(static_cast<unsigned char>(line[idx]))) ++idx;
		if (idx >= line.size() || !std::isdigit(static_cast<unsigned char>(line[idx]))) return false;
		char* endPtr = nullptr;
		const unsigned long val = std::strtoul(line.c_str() + idx, &endPtr, 10);
		if (endPtr == line.c_str() + idx) return false;
		outValue = static_cast<uint32>(val);
		return true;
	}

	WGPUTextureFormat ParseWGSLStorageFormat(const std::string& fmt)
	{
		if (fmt == "rgba8unorm") return WGPUTextureFormat_RGBA8Unorm;
		if (fmt == "rgba8snorm") return WGPUTextureFormat_RGBA8Snorm;
		if (fmt == "rgba8uint") return WGPUTextureFormat_RGBA8Uint;
		if (fmt == "rgba8sint") return WGPUTextureFormat_RGBA8Sint;
		if (fmt == "rgba16uint") return WGPUTextureFormat_RGBA16Uint;
		if (fmt == "rgba16sint") return WGPUTextureFormat_RGBA16Sint;
		if (fmt == "rgba16float") return WGPUTextureFormat_RGBA16Float;
		if (fmt == "r32uint") return WGPUTextureFormat_R32Uint;
		if (fmt == "r32sint") return WGPUTextureFormat_R32Sint;
		if (fmt == "r32float") return WGPUTextureFormat_R32Float;
		if (fmt == "rg32uint") return WGPUTextureFormat_RG32Uint;
		if (fmt == "rg32sint") return WGPUTextureFormat_RG32Sint;
		if (fmt == "rg32float") return WGPUTextureFormat_RG32Float;
		if (fmt == "rgba32uint") return WGPUTextureFormat_RGBA32Uint;
		if (fmt == "rgba32sint") return WGPUTextureFormat_RGBA32Sint;
		if (fmt == "rgba32float") return WGPUTextureFormat_RGBA32Float;
		if (fmt == "bgra8unorm") return WGPUTextureFormat_BGRA8Unorm;
		if (fmt == "rg16float") return WGPUTextureFormat_RG16Float;
		if (fmt == "r16float") return WGPUTextureFormat_R16Float;
		return WGPUTextureFormat_RGBA16Float;
	}

	bool IsIdentifierChar(char c)
	{
		return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
	}

	bool SourceUsesSamplingOnVar(const std::string& source, const std::string& varName)
	{
		if (varName.empty()) return true;
		static const char* kSampleFns[] = {
			"textureSample(", "textureSampleLevel(", "textureSampleBias(",
			"textureSampleGrad(", "textureSampleCompare(", "textureSampleCompareLevel("
		};
		for (const char* fn : kSampleFns)
		{
			std::size_t pos = 0;
			const std::size_t fnLen = std::strlen(fn);
			while ((pos = source.find(fn, pos)) != std::string::npos)
			{
				const std::size_t argStart = pos + fnLen;
				const std::size_t comma = source.find(',', argStart);
				const std::size_t searchEnd = (comma != std::string::npos && comma - argStart < 80u) ? comma : std::min(source.size(), argStart + 80u);
				const std::size_t hit = source.find(varName, argStart);
				if (hit != std::string::npos && hit + varName.size() <= searchEnd)
				{
					const bool leftOk = (hit == argStart || !IsIdentifierChar(source[hit - 1]));
					const bool rightOk = (hit + varName.size() >= source.size() || !IsIdentifierChar(source[hit + varName.size()]));
					if (leftOk && rightOk) return true;
				}
				pos = argStart;
			}
		}
		return false;
	}
}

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

void WebGPUShader::ParseWGSLBindings(const std::string& source)
{
	m_Bindings.clear();
	m_UsesLegacySingleGroup = false;

	std::istringstream iss(source);
	std::string line;
	bool hasHigherGroup = false;
	bool hasShiftedBinding = false;
	bool hasLegacyGroup0NonZero = false;

	while (std::getline(iss, line))
	{
		if (line.find("@group(") == std::string::npos || line.find("@binding(") == std::string::npos) continue;
		const std::size_t varPos = line.find("var");
		if (varPos == std::string::npos) continue;

		uint32 group = 0;
		uint32 binding = 0;
		if (!ParseAttrUint(line, "@group(", group) || !ParseAttrUint(line, "@binding(", binding)) continue;

		WebGPUBindingInfo info{};
		info.group = group;
		info.binding = binding;

		const std::string rest = line.substr(varPos);
		const std::size_t colonPos = rest.find(':');
		if (colonPos != std::string::npos)
		{
			std::string lhs = rest.substr(0, colonPos);
			while (!lhs.empty() && std::isspace(static_cast<unsigned char>(lhs.back()))) lhs.pop_back();
			std::size_t nameStart = lhs.size();
			while (nameStart > 0 && IsIdentifierChar(lhs[nameStart - 1])) --nameStart;
			info.name = lhs.substr(nameStart);
		}

		if (rest.find("var<uniform>") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::UniformBuffer;
		}
		else if (rest.find("var<storage, read_write>") != std::string::npos ||
		         rest.find("var<storage,read_write>") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::StorageBuffer;
		}
		else if (rest.find("var<storage") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::ReadOnlyStorageBuffer;
		}
		else if (rest.find("texture_storage_2d<") != std::string::npos ||
		         rest.find("texture_storage_3d<") != std::string::npos)
		{
			const bool is3D = (rest.find("texture_storage_3d<") != std::string::npos);
			info.kind = is3D ? EWebGPUBindingKind::StorageTexture3D : EWebGPUBindingKind::StorageTexture2D;
			const std::size_t lt = rest.find('<');
			const std::size_t comma = (lt != std::string::npos) ? rest.find(',', lt) : std::string::npos;
			const std::size_t gt = (lt != std::string::npos) ? rest.find('>', lt) : std::string::npos;
			if (lt != std::string::npos && comma != std::string::npos && comma > lt + 1)
			{
				std::string fmt = rest.substr(lt + 1, comma - lt - 1);
				fmt.erase(std::remove_if(fmt.begin(), fmt.end(), [](unsigned char c) { return std::isspace(c); }), fmt.end());
				info.storageFormat = ParseWGSLStorageFormat(fmt);
			}
			else
			{
				info.storageFormat = WGPUTextureFormat_RGBA16Float;
			}
			if (comma != std::string::npos && gt != std::string::npos && gt > comma + 1)
			{
				const std::string acc = rest.substr(comma + 1, gt - comma - 1);
				if (acc.find("read_write") != std::string::npos) info.storageAccess = WGPUStorageTextureAccess_ReadWrite;
				else if (acc.find("read") != std::string::npos) info.storageAccess = WGPUStorageTextureAccess_ReadOnly;
				else info.storageAccess = WGPUStorageTextureAccess_WriteOnly;
			}
		}
		else if (rest.find("texture_depth_cube") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::TextureDepthCube;
		}
		else if (rest.find("texture_depth_2d") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::TextureDepth2D;
		}
		else if (rest.find("texture_cube<") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::TextureCube;
		}
		else if (rest.find("texture_3d<") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::Texture3D;
		}
		else if (rest.find("texture_2d_array<") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::Texture2DArray;
		}
		else if (rest.find("texture_2d<u32>") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::Texture2DUint;
		}
		else if (rest.find("texture_2d<i32>") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::Texture2DSint;
		}
		else if (rest.find("texture_2d<") != std::string::npos)
		{
			const bool usesSample = SourceUsesSamplingOnVar(source, info.name);
			info.kind = usesSample ? EWebGPUBindingKind::Texture2D : EWebGPUBindingKind::Texture2DUnfilterable;
		}
		else if (rest.find("sampler_comparison") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::ComparisonSampler;
		}
		else if (rest.find("sampler") != std::string::npos)
		{
			info.kind = EWebGPUBindingKind::Sampler;
		}
		else
		{
			continue;
		}

		if (group > 0u) hasHigherGroup = true;
		if (binding >= 16u) hasShiftedBinding = true;
		if (group == 0u && binding > 0u && binding < 16u) hasLegacyGroup0NonZero = true;

		m_Bindings.push_back(std::move(info));
	}

	// Legacy inline WebMain shaders pack CBV(0..1), Tex(2..5), Sampler(6) into @group(0)
	m_UsesLegacySingleGroup = (!hasHigherGroup && !hasShiftedBinding && hasLegacyGroup0NonZero);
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

	const std::string sourceStr(wgslCode, length);
	ParseWGSLBindings(sourceStr);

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
	m_Bindings.clear();
	m_ShaderBytecode.clear();
	RHIResource::Free();
}

END

#endif
