#pragma once

#include "Engine_API.h"
#include <cstdint>
#include <string>
#include <vector>
#include <reflection/Annotations.h>

ENUM()
enum class EShaderType
{
	Vertex,
	Fragment,
	Compute,
	Geometry,
	Hull,
	Domain,
	Unknown,
};

enum class EShaderResourceKind : std::uint8_t
{
    Unknown = 0,
    UniformBuffer,
    StorageBuffer,
    SampledImage,
    StorageImage,
    SeparateImage,
    SeparateSampler,
    SubpassInput,
    PushConstant,
    StageInput,
    StageOutput,
};

struct ShaderEntryPointInfo
{
    std::string Name = {};
    EShaderType ShaderType = EShaderType::Unknown;
};

enum class EShaderMemberBaseType : std::uint8_t
{
    Unknown = 0,
    Float,
    Int,
    UInt,
    Bool,
};

struct ShaderUniformMemberInfo
{
    std::string Name;
    std::uint32_t Offset = 0;
    std::uint32_t Size = 0;
    EShaderMemberBaseType BaseType = EShaderMemberBaseType::Unknown;
    std::uint32_t VectorSize = 1;
    std::uint32_t Columns = 1;
};

struct ShaderResourceBindingInfo
{
    std::string Name = {};
    EShaderResourceKind Kind = EShaderResourceKind::Unknown;

    std::uint32_t Set = 0;
    std::uint32_t Binding = 0;
    std::uint32_t Location = 0;

    std::uint32_t ArraySize = 1;
    std::uint32_t StructSize = 0;

    bool bWritable = false;

    std::vector<ShaderUniformMemberInfo> Members;
};

struct ShaderInterfaceVariableInfo
{
    std::string Name = {};
    std::uint32_t Location = 0;

    std::uint32_t VectorSize = 1;
    std::uint32_t Columns = 1;
    std::uint32_t BitWidth = 32;
};

struct ShaderReflectionInfo
{
    std::vector<ShaderEntryPointInfo> EntryPoints = {};

    EShaderType DefaultShaderType = EShaderType::Unknown;
    std::string DefaultEntryPoint = {};

    std::uint32_t NumSamplers = 0;
    std::uint32_t NumStorageTextures = 0;
    std::uint32_t NumStorageBuffers = 0;
    std::uint32_t NumUniformBuffers = 0;

    std::uint32_t PushConstantSize = 0;

    std::uint32_t LocalSizeX = 0;
    std::uint32_t LocalSizeY = 0;
    std::uint32_t LocalSizeZ = 0;

    std::vector<ShaderResourceBindingInfo> Resources = {};
    std::vector<ShaderInterfaceVariableInfo> StageInputs = {};
    std::vector<ShaderInterfaceVariableInfo> StageOutputs = {};
};

ENGINE_API ShaderReflectionInfo ReflectSPIRV(const std::vector<std::uint8_t>& bytecode);
ENGINE_API ShaderReflectionInfo ReflectShaderFile(const std::wstring& spirvPath);
