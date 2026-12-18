#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "RendererDesc.h"
#include "ShaderReflection.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

BEGIN(Engine)

struct ShaderCompileResult
{
    bool Success = false;
    std::vector<std::uint8_t> Bytecode;
    std::string ErrorMessage;
    std::filesystem::path OutputPath;
};

class ENGINE_API ShaderCompiler
{
public:
    // HLSL 파일을 DXIL, SPIR-V 또는 WebGPU용 WGSL로 컴파일합니다.
    static ShaderCompileResult Compile(
        const std::filesystem::path& hlslPath,
        EShaderType shaderType,
        ERHIType rhiType = ERHIType::DirectX12,
        const std::string& entryPoint = "main",
        bool forceRecompile = false);

    // dxc.exe 컴파일러 실행 파일 경로 탐색
    static std::filesystem::path FindDxcPath();
    static std::filesystem::path FindTintPath();
    static bool TranslateSpirvToWgsl(
        const std::filesystem::path& spirvPath,
        const std::filesystem::path& wgslPath,
        std::string& errorMessage);

    // 파일명 접미사(VS, PS 등)를 통해 셰이더 스테이지 자동 추론
    static EShaderType DeduceShaderTypeFromPath(const std::filesystem::path& hlslPath);

    // 파일명이 RTCS로 끝나는 셰이더는 인라인 RayQuery(cs_6_5) Compute 셰이더다.
    // DX12(DXIL)와 Vulkan 1.3(SPIR-V, VK_KHR_ray_query)에서 지원하며 SDLGPU/WebGPU는 제외된다.
    static bool IsRaytracingShader(const std::filesystem::path& hlslPath);
    static bool SupportsShaderForRHI(const std::filesystem::path& hlslPath, ERHIType rhiType);
    static bool IsDirectX12OnlyShader(const std::filesystem::path& hlslPath);

private:
    // 산출물이 소스(.hlsl) 및 인클루드 헤더(.hlsli)보다 최신인지 검사합니다.
    static bool IsUpToDate(const std::filesystem::path& hlslPath, const std::filesystem::path& outPath);
    // 컴파일된 바이너리 파일을 읽어 바이트코드 버퍼를 채웁니다.
    static bool ReadCompiledFile(const std::filesystem::path& path, std::vector<std::uint8_t>& outBytecode, std::string& outErrorMessage);
};

END