#pragma once

#include "RHIResource.h"
#include "ShaderReflection.h"
#include "Types.h"
#include <reflection/Annotations.h>
#include <vector>

struct RHIShaderDesc
{
	EShaderType shaderType = EShaderType::Unknown;
	Engine::string entryPoint = { "main" };

	Engine::wstring filePath = { L"" };
	std::vector<Engine::uint8> shaderBytecode = {};

	Engine::uint32 numSamplers;
	Engine::uint32 numStorageTextures;
	Engine::uint32 numStorageBuffers;
	Engine::uint32 numUniformBuffers;
};

BEGIN(Engine)
CLASS()
class ENGINE_API RHIShader : public RHIResource
{
	REFLECT_BODY()
protected:
	RHIShader() : RHIResource(ERHIResourceType::Shader) {}
	RHIShader(RHI* rhi) : RHIResource(rhi, ERHIResourceType::Shader) {}
	RHIShader(RHI* rhi, EShaderType shaderType) : RHIResource(rhi, ERHIResourceType::Shader), m_ShaderType(shaderType) {}
public:
	virtual ~RHIShader() = default;
	EShaderType GetShaderType() const { return m_ShaderType; }
	const string& GetEntryPoint() const { return m_EntryPoint; }
	const std::vector<uint8>& GetRawShaderBytecode() const { return m_ShaderBytecode; }
	virtual void UpdateBytecode(const std::vector<uint8>& bytecode) { m_ShaderBytecode = bytecode; }
protected:
	PROPERTY()
	EShaderType m_ShaderType = { EShaderType::Unknown };
	PROPERTY()
	string m_EntryPoint = { "" };

	std::vector<uint8> m_ShaderBytecode = {};
};
END
