#include "ShaderCompiler.h"
#include "PlatformPath.h"
#include "Unicode.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <regex>
#include <sstream>
#include <unordered_set>

BEGIN(Engine)

namespace
{
    int RunProcessCapture(const std::wstring& command, std::string& outOutput)
    {
        const std::wstring fullCmd = L"\"" + command + L"\"";
        FILE* pipe = _wpopen(fullCmd.c_str(), L"rt");
        if (!pipe)
            return -1;

        char buffer[512];
        while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
            outOutput += buffer;

        return _pclose(pipe);
    }

    bool IsUseLegacyDxcEnabled()
    {
        const char* env = std::getenv("BAM_SHADER_USE_LEGACY_DXC");
        return env && env[0] == '1' && env[1] == '\0';
    }

    bool IsAbnormalCrashExit(int exitCode)
    {
        return exitCode < 0 || static_cast<unsigned int>(exitCode) >= 0x80000000u;
    }

    int ClassifyWgslBindingOffset(const std::string& varDecl)
    {
        if (varDecl.find("var<uniform>") != std::string::npos ||
            std::regex_search(varDecl, std::regex(R"(\bvar\s*<\s*uniform\s*>)")))
            return 0;
        if (std::regex_search(varDecl, std::regex(R"(\bvar\s*<\s*storage\s*,\s*read_write\s*>)")))
            return 64;
        if (std::regex_search(varDecl, std::regex(R"(\bvar\s*<\s*storage\b)")))
            return 16;
        if (std::regex_search(varDecl, std::regex(R"(:\s*texture_storage_)")))
            return 64;
        if (std::regex_search(varDecl, std::regex(R"(:\s*texture_)")))
            return 16;
        if (std::regex_search(varDecl, std::regex(R"(:\s*sampler(?:_comparison)?\b)")))
            return 48;
        return 16;
    }

    bool NormalizeWgslFileBindings(const std::filesystem::path& wgslPath, std::string& outError)
    {
        std::ifstream inFile(wgslPath, std::ios::binary);
        if (!inFile.is_open())
        {
            outError = "WGSL output file could not be opened: " + wgslPath.string();
            return false;
        }
        std::ostringstream oss;
        oss << inFile.rdbuf();
        inFile.close();

        static const std::regex kBindingLineRe(
            R"(^(\s*)(?:@binding\((\d+)\)\s+@group\((\d+)\)|@group\((\d+)\)\s+@binding\((\d+)\))(\s+var\b.*)$)");

        std::istringstream iss(oss.str());
        std::ostringstream normalized;
        std::string line;
        while (std::getline(iss, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();

            std::smatch match;
            if (std::regex_match(line, match, kBindingLineRe))
            {
                const int rawBinding = match[2].matched ? std::stoi(match[2].str()) : std::stoi(match[5].str());
                const int group = match[3].matched ? std::stoi(match[3].str()) : std::stoi(match[4].str());
                const std::string rest = match[6].str();
                const int shifted = rawBinding + ClassifyWgslBindingOffset(rest);
                normalized << match[1].str() << "@group(" << group << ") @binding(" << shifted << ")" << rest << "\n";
            }
            else
            {
                normalized << line << "\n";
            }
        }

        std::ofstream outFile(wgslPath, std::ios::binary | std::ios::trunc);
        if (!outFile.is_open())
        {
            outError = "WGSL output file could not be written: " + wgslPath.string();
            return false;
        }
        const std::string text = normalized.str();
        outFile.write(text.data(), static_cast<std::streamsize>(text.size()));
        return outFile.good();
    }
}

std::filesystem::path ShaderCompiler::FindSlangcPath()
{
    static std::filesystem::path cachedPath;
    std::error_code ec;
    if (!cachedPath.empty() && std::filesystem::exists(cachedPath, ec))
        return cachedPath;

    if (const char* slangEnv = std::getenv("SLANGC_EXECUTABLE"))
    {
        std::filesystem::path candidate = slangEnv;
        if (std::filesystem::exists(candidate, ec))
            return cachedPath = candidate;
    }

    const std::filesystem::path engineRoot = Engine::PlatformPath::GetEngineRoot();
    if (!engineRoot.empty())
    {
        const std::filesystem::path bundled = engineRoot / L"Tools" / L"Slang" / L"bin" / L"slangc.exe";
        if (std::filesystem::exists(bundled, ec))
            return cachedPath = bundled;
    }

    if (const char* vulkanSdkEnv = std::getenv("VULKAN_SDK"))
    {
        const std::filesystem::path candidate = std::filesystem::path(vulkanSdkEnv) / "Bin" / "slangc.exe";
        if (std::filesystem::exists(candidate, ec))
            return cachedPath = candidate;
    }

    const std::filesystem::path defaultSdkRoot = "C:/VulkanSDK";
    if (std::filesystem::exists(defaultSdkRoot, ec))
    {
        for (const auto& entry : std::filesystem::directory_iterator(defaultSdkRoot, ec))
        {
            if (entry.is_directory())
            {
                const std::filesystem::path candidate = entry.path() / "Bin" / "slangc.exe";
                if (std::filesystem::exists(candidate, ec))
                    return cachedPath = candidate;
            }
        }
    }

    return cachedPath = "slangc.exe";
}

std::filesystem::path ShaderCompiler::FindDxcPath()
{
    static std::filesystem::path cachedPath;
    if (!cachedPath.empty() && std::filesystem::exists(cachedPath))
        return cachedPath;

    std::error_code ec;

    if (const char* vulkanSdkEnv = std::getenv("VULKAN_SDK"))
    {
        std::filesystem::path candidate = std::filesystem::path(vulkanSdkEnv) / "Bin" / "dxc.exe";
        if (std::filesystem::exists(candidate, ec))
            return cachedPath = candidate;
    }

    const std::filesystem::path defaultSdkRoot = "C:/VulkanSDK";
    if (std::filesystem::exists(defaultSdkRoot, ec))
    {
        for (const auto& entry : std::filesystem::directory_iterator(defaultSdkRoot, ec))
        {
            if (entry.is_directory())
            {
                std::filesystem::path candidate = entry.path() / "Bin" / "dxc.exe";
                if (std::filesystem::exists(candidate, ec))
                    return cachedPath = candidate;
            }
        }
    }

    return cachedPath = "dxc.exe";
}

std::filesystem::path ShaderCompiler::FindTintPath()
{
    static std::filesystem::path cachedPath;
    if (!cachedPath.empty() && std::filesystem::exists(cachedPath))
        return cachedPath;

    if (const char* tintEnv = std::getenv("TINT_EXECUTABLE"))
    {
        std::filesystem::path candidate = tintEnv;
        if (std::filesystem::exists(candidate))
            return cachedPath = candidate;
    }

    return cachedPath = "tint.exe";
}

bool ShaderCompiler::TranslateSpirvToWgsl(
    const std::filesystem::path& spirvPath,
    const std::filesystem::path& wgslPath,
    std::string& errorMessage)
{
    std::error_code ec;
    if (!std::filesystem::exists(spirvPath, ec))
    {
        errorMessage = "SPIR-V source file not found: " + spirvPath.string();
        return false;
    }

    if (!wgslPath.parent_path().empty())
        std::filesystem::create_directories(wgslPath.parent_path(), ec);
    if (ec)
    {
        errorMessage = "Could not create WGSL output directory: " + wgslPath.parent_path().string();
        return false;
    }

    const std::wstring tintCommand = L"\"" + FindTintPath().wstring() + L"\" --format wgsl \"" +
        spirvPath.wstring() + L"\" -o \"" + wgslPath.wstring() + L"\" 2>&1";
    const int tintExitCode = RunProcessCapture(tintCommand, errorMessage);
    if (tintExitCode != 0)
    {
        errorMessage += "Tint exited with code " + std::to_string(tintExitCode) + ".";
        return false;
    }

    if (!std::filesystem::exists(wgslPath, ec) || ec)
    {
        errorMessage += "WGSL output file was not created: " + wgslPath.string();
        return false;
    }

    const auto wgslSize = std::filesystem::file_size(wgslPath, ec);
    if (ec || wgslSize == 0)
    {
        errorMessage += "WGSL output file is empty or unreadable: " + wgslPath.string();
        return false;
    }

    return true;
}

EShaderType ShaderCompiler::DeduceShaderTypeFromPath(const std::filesystem::path& hlslPath)
{
    std::string stem = hlslPath.stem().string();
    for (char& c : stem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    if (stem.ends_with("VS") || stem.ends_with("_VS"))
        return EShaderType::Vertex;
    if (stem.ends_with("PS") || stem.ends_with("_PS"))
        return EShaderType::Fragment;
    if (stem.ends_with("CS") || stem.ends_with("_CS")) // RTCS도 Compute로 판정된다.
        return EShaderType::Compute;

    return EShaderType::Unknown;
}

bool ShaderCompiler::IsRaytracingShader(const std::filesystem::path& hlslPath)
{
    std::string stem = hlslPath.stem().string();
    for (char& c : stem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return stem.ends_with("RTCS");
}

bool ShaderCompiler::SupportsShaderForRHI(const std::filesystem::path& hlslPath, ERHIType rhiType)
{
    if (!IsRaytracingShader(hlslPath))
        return true;
    return rhiType == ERHIType::DirectX12 || rhiType == ERHIType::Vulkan;
}

bool ShaderCompiler::IsDirectX12OnlyShader(const std::filesystem::path& hlslPath)
{
    return IsRaytracingShader(hlslPath);
}

ShaderCompileResult ShaderCompiler::Compile(
    const std::filesystem::path& hlslPath,
    EShaderType shaderType,
    ERHIType rhiType,
    const std::string& entryPoint,
    bool forceRecompile)
{
    ShaderCompileResult result;
    std::error_code ec;
    if (!std::filesystem::exists(hlslPath, ec))
    {
        result.ErrorMessage = "Shader source file not found: " + hlslPath.string();
        return result;
    }

    const std::string stem = hlslPath.stem().string();
    const bool isRaytracing = IsRaytracingShader(hlslPath);
    if (!SupportsShaderForRHI(hlslPath, rhiType))
    {
        result.ErrorMessage = "Raytracing shader '" + hlslPath.filename().string() + "' requires DirectX12 or Vulkan backend.";
        return result;
    }

    std::string profile;
    std::string stageName;
    switch (shaderType)
    {
    case EShaderType::Vertex: profile = "vs_6_0"; stageName = "vertex"; break;
    case EShaderType::Fragment: profile = "ps_6_0"; stageName = "fragment"; break;
    case EShaderType::Compute: profile = isRaytracing ? "cs_6_5" : "cs_6_0"; stageName = "compute"; break;
    default:
        result.ErrorMessage = "Unsupported shader type for: " + hlslPath.string();
        return result;
    }

    const bool isDx12 = (rhiType == ERHIType::DirectX12);
    const bool isWebGpu = (rhiType == ERHIType::WebGPU);
    const std::filesystem::path binRoot = hlslPath.parent_path().parent_path() / "bin";
    const std::filesystem::path outDir = isDx12 ? (binRoot / "dxil") : (isWebGpu ? (binRoot / "wgsl") : (binRoot / "spirv"));
    std::filesystem::create_directories(outDir, ec);
    const std::filesystem::path finalTargetOutPath = outDir / (stem + (isDx12 ? ".cso" : (isWebGpu ? ".wgsl" : ".spv")));

    const bool useLegacyDxc = IsUseLegacyDxcEnabled();
    const std::filesystem::path compilerPath = useLegacyDxc ? FindDxcPath() : FindSlangcPath();

    // ── 타임스탬프 디스크 캐시 적중 검사 (소스, 헤더, 컴파일러 변경 없으면 재컴파일 생략) ──
    if (!forceRecompile && IsUpToDate(hlslPath, finalTargetOutPath, compilerPath))
    {
        if (ReadCompiledFile(finalTargetOutPath, result.Bytecode, result.ErrorMessage))
        {
            result.Success = true;
            result.OutputPath = finalTargetOutPath;
            return result;
        }
    }

    const std::filesystem::path engineHlslDir = Engine::PlatformPath::ResolveUri(L"Engine://Shader/hlsl");
    std::wstring includeArgs = L"-I \"" + hlslPath.parent_path().wstring() + L"\" ";
    if (!engineHlslDir.empty() && engineHlslDir != hlslPath.parent_path() && std::filesystem::exists(engineHlslDir, ec))
        includeArgs += L"-I \"" + engineHlslDir.wstring() + L"\" ";

    if (!useLegacyDxc)
    {
        // ── 기본 경로: Slang 단일 툴체인 (DXIL / SPIR-V / WGSL) ──
        std::wstring baseCmd = L"\"" + compilerPath.wstring() + L"\" \"" + hlslPath.wstring() + L"\" " + includeArgs;
        if (isWebGpu)
        {
            baseCmd += L"-target wgsl -stage " + Unicode::Utf8ToWide(stageName) +
                L" -entry " + Unicode::Utf8ToWide(entryPoint) + L" -D _WEBGPU_=1 -ignore-capabilities ";
            if (stem == "uiPS")
                baseCmd += L"-D BAM_UI_WGSL=1 ";
        }
        else if (isDx12)
        {
            baseCmd += L"-target dxil -profile " + Unicode::Utf8ToWide(profile) +
                L" -entry " + Unicode::Utf8ToWide(entryPoint) + L" -D _DX12_=1 ";
        }
        else
        {
            baseCmd += L"-target spirv -profile " + Unicode::Utf8ToWide(profile) +
                L" -entry " + Unicode::Utf8ToWide(entryPoint) +
                L" -D __spirv__=1 -fvk-use-dx-layout "
                L"-fvk-b-shift 0 all -fvk-t-shift 16 all -fvk-s-shift 48 all -fvk-u-shift 64 all ";
        }

        const std::wstring cmd = baseCmd + L"-o \"" + finalTargetOutPath.wstring() + L"\" 2>&1";
        int exitCode = RunProcessCapture(cmd, result.ErrorMessage);
        if (!isDx12 && !isWebGpu && IsAbnormalCrashExit(exitCode))
        {
            // Workaround: Slang 2025.23.2 direct SPIR-V emitter produces an undefined SSA ID on InterlockedExchange.
            result.ErrorMessage.clear();
            const std::wstring retryCmd = baseCmd + L"-emit-spirv-via-glsl -o \"" + finalTargetOutPath.wstring() + L"\" 2>&1";
            exitCode = RunProcessCapture(retryCmd, result.ErrorMessage);
        }
        if (exitCode != 0)
        {
            if (result.ErrorMessage.empty())
                result.ErrorMessage = "Slang compiler failed with exit code " + std::to_string(exitCode) + ".";
            result.Success = false;
            return result;
        }

        if (isWebGpu && !NormalizeWgslFileBindings(finalTargetOutPath, result.ErrorMessage))
        {
            result.Success = false;
            return result;
        }

        if (!ReadCompiledFile(finalTargetOutPath, result.Bytecode, result.ErrorMessage))
            return result;

        result.OutputPath = finalTargetOutPath;
        result.Success = true;
        return result;
    }

    // ── 레거시 롤백 경로 (BAM_SHADER_USE_LEGACY_DXC=1) ──
    const std::filesystem::path dxcOutDir = isDx12 ? (binRoot / "dxil") : (binRoot / "spirv");
    std::filesystem::create_directories(dxcOutDir, ec);
    const std::filesystem::path dxcOutPath = dxcOutDir / (stem + (isDx12 ? ".cso" : ".spv"));

    std::wstring cmd = L"\"" + compilerPath.wstring() + L"\" ";
    if (isDx12)
        cmd += L"-D _DX12_=1 ";
    else
    {
        cmd += L"-spirv ";
        if (isRaytracing)
            cmd += L"-fspv-target-env=vulkan1.3 ";
        cmd += L"-fvk-b-shift 0 all -fvk-t-shift 16 all -fvk-s-shift 48 all -fvk-u-shift 64 all ";
    }
    cmd += includeArgs;
    cmd += L"-T " + Unicode::Utf8ToWide(profile) + L" ";
    cmd += L"-E " + Unicode::Utf8ToWide(entryPoint) + L" ";
    cmd += L"-Fo \"" + dxcOutPath.wstring() + L"\" ";
    cmd += L"\"" + hlslPath.wstring() + L"\" 2>&1";

    const int exitCode = RunProcessCapture(cmd, result.ErrorMessage);
    if (exitCode != 0)
    {
        if (result.ErrorMessage.empty())
            result.ErrorMessage = "Failed to launch DXC compiler process.";
        result.Success = false;
        return result;
    }

    if (isWebGpu)
    {
        if (!TranslateSpirvToWgsl(dxcOutPath, finalTargetOutPath, result.ErrorMessage))
        {
            result.Bytecode.clear();
            return result;
        }
    }

    if (!ReadCompiledFile(finalTargetOutPath, result.Bytecode, result.ErrorMessage))
        return result;

    result.OutputPath = finalTargetOutPath;
    result.Success = true;
    return result;
}

bool ShaderCompiler::IsUpToDate(
    const std::filesystem::path& hlslPath,
    const std::filesystem::path& outPath,
    const std::filesystem::path& compilerPath)
{
    std::error_code ec;
    if (!std::filesystem::exists(outPath, ec)) return false;
    const auto outSize = std::filesystem::file_size(outPath, ec);
    if (ec || outSize == 0) return false;
    const auto outTime = std::filesystem::last_write_time(outPath, ec);
    if (ec) return false;
    const auto hlslTime = std::filesystem::last_write_time(hlslPath, ec);
    if (ec || outTime < hlslTime) return false;

    if (!compilerPath.empty() && std::filesystem::is_regular_file(compilerPath, ec))
    {
        const auto compilerTime = std::filesystem::last_write_time(compilerPath, ec);
        if (!ec && outTime < compilerTime) return false;
    }

    auto hasNewerHeader = [&](const std::filesystem::path& headerDir) -> bool
    {
        if (headerDir.empty() || !std::filesystem::exists(headerDir, ec)) return false;
        for (const auto& entry : std::filesystem::directory_iterator(headerDir, ec))
        {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".hlsli")
            {
                const auto headerTime = entry.last_write_time(ec);
                if (!ec && outTime < headerTime) return true;
            }
        }
        return false;
    };
    const std::filesystem::path dir = hlslPath.parent_path();
    if (hasNewerHeader(dir)) return false;
    const std::filesystem::path engineHlslDir = Engine::PlatformPath::ResolveUri(L"Engine://Shader/hlsl");
    if (!engineHlslDir.empty() && engineHlslDir != dir && hasNewerHeader(engineHlslDir)) return false;

    // #include "x.hlsl"처럼 .hlsli가 아닌 파일의 변경도 따라간다.
    std::vector<std::filesystem::path> pending = { hlslPath };
    std::unordered_set<std::wstring> visited = { hlslPath.lexically_normal().wstring() };
    while (!pending.empty())
    {
        const std::filesystem::path current = pending.back();
        pending.pop_back();
        std::ifstream stream(current);
        std::string line;
        while (std::getline(stream, line))
        {
            const size_t hash = line.find_first_not_of(" \t");
            if (hash == std::string::npos || line[hash] != '#') continue;
            const size_t inc = line.find("include", hash + 1);
            const size_t open = line.find('"', hash);
            const size_t close = open == std::string::npos ? open : line.find('"', open + 1);
            if (inc == std::string::npos || close == std::string::npos || open < inc) continue;

            const std::filesystem::path name = line.substr(open + 1, close - open - 1);
            for (const std::filesystem::path& base : { current.parent_path(), engineHlslDir })
            {
                if (base.empty()) continue;
                const std::filesystem::path candidate = (base / name).lexically_normal();
                if (!std::filesystem::is_regular_file(candidate, ec)) continue;
                const auto includeTime = std::filesystem::last_write_time(candidate, ec);
                if (!ec && outTime < includeTime) return false;
                if (visited.insert(candidate.wstring()).second) pending.push_back(candidate);
                break;
            }
        }
    }
    return true;
}

bool ShaderCompiler::ReadCompiledFile(const std::filesystem::path& path, std::vector<std::uint8_t>& outBytecode, std::string& outErrorMessage)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        outErrorMessage = "Compiled output file could not be opened: " + path.string();
        return false;
    }
    const auto length = static_cast<std::streamoff>(file.tellg());
    if (length <= 0)
    {
        outErrorMessage = "Compiled output file is empty or unreadable: " + path.string();
        return false;
    }
    const auto fileSize = static_cast<std::uintmax_t>(length);
    if (fileSize > outBytecode.max_size() ||
        fileSize > static_cast<std::uintmax_t>(std::numeric_limits<std::streamsize>::max()))
    {
        outErrorMessage = "Compiled output file is too large: " + path.string();
        return false;
    }
    outBytecode.resize(static_cast<std::size_t>(fileSize));
    file.seekg(0, std::ios::beg);
    file.read(reinterpret_cast<char*>(outBytecode.data()), static_cast<std::streamsize>(fileSize));
    if (!file || file.gcount() != static_cast<std::streamsize>(fileSize))
    {
        outBytecode.clear();
        outErrorMessage = "Compiled output file could not be read completely: " + path.string();
        return false;
    }
    return true;
}

END
