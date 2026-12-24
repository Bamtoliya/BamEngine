#pragma once

#include <array>
#include <span>
#include <string_view>

namespace Editor
{
    struct BuildTarget
    {
        std::string_view Id;
        std::string_view LocaleKey;
        std::string_view PlatformFolder;
        std::string_view CMakePreset;
        std::string_view CMakeArch;
        std::string_view BuildDirRelease;
        std::string_view BuildDirShipping;
        std::string_view DefaultPackageDir;
        std::string_view ExecutableBaseName;
        std::string_view ExecutableExtension;
        std::string_view ModuleExtension;
        std::string_view ShaderSubdir;
        const wchar_t* PackageMarker;
        const wchar_t* ClientBinaryName;
        std::span<const wchar_t* const> CoreRuntimeBinaries;
        std::span<const wchar_t* const> RequiredBuildOutputs;
        bool IsSupportedOnCurrentHost = false;
        bool IsWebPreview = false;
        bool IsWebWasm = false;

        constexpr bool IsWebTarget() const noexcept { return IsWebPreview || IsWebWasm; }
    };

    namespace BuildTargetDetail
    {
        inline constexpr const wchar_t* WindowsCoreBinaries[] = {
            L"Client.exe", L"Engine.dll", L"SDL3.dll", L"fmod.dll",
            L"fmt.dll", L"lz4.dll", L"lua.dll",
            L"Jolt.dll", L"box2d.dll", L"enkiTS.dll", L"meshoptimizer.dll"
        };

        inline constexpr const wchar_t* WindowsBuildOutputs[] = {
            L"Client.exe", L"Engine.dll", L"GameModule.dll"
        };

        inline constexpr const wchar_t* LinuxCoreBinaries[] = {
            L"Client", L"libEngine.so", L"libSDL3.so", L"libfmt.so", L"liblz4.so", L"liblua.so"
        };

        inline constexpr const wchar_t* LinuxBuildOutputs[] = {
            L"Client", L"libEngine.so", L"libGameModule.so"
        };

        inline constexpr std::array<BuildTarget, 5> AllTargets = {{
            {
                "windows-x64",
                "BuildProfile.TargetWindowsX64",
                "Win64",
                "x64-release",
                "x64",
                "x64-client-release",
                "x64-client-shipping",
                "BamEngine-Windows-x64",
                "Client",
                ".exe",
                ".dll",
                "dxil",
                L".bam-client-package",
                L"Client.exe",
                WindowsCoreBinaries,
                WindowsBuildOutputs,
#if defined(_WIN32)
                true,
#else
                false,
#endif
                false,
                false
            },
            {
                "web-preview",
                "BuildProfile.TargetWebPreview",
                "Web",
                "",
                "",
                "webgpu-client",
                "webgpu-client",
                "BamEngine-Web-Preview",
                "index",
                ".html",
                "",
                "wgsl",
                L".bam-web-preview",
                L"index.html",
                {},
                {},
                true,
                true,
                false
            },
            {
                "web-wasm",
                "BuildProfile.TargetWebWasm",
                "WebWasm",
                "wasm-emscripten-release",
                "",
                "wasm-emscripten-release",
                "wasm-emscripten-release",
                "BamEngine-Web-Wasm",
                "Client",
                ".html",
                "",
                "wgsl",
                L".bam-web-wasm",
                L"Client.html",
                {},
                {},
                true,
                false,
                true
            },
            {
                "linux-x64",
                "BuildProfile.TargetLinuxX64",
                "Linux",
                "linux-client-release",
                "",
                "linux-client-release",
                "linux-client-shipping",
                "BamEngine-Linux-x64",
                "Client",
                "",
                ".so",
                "spirv",
                L".bam-client-package",
                L"Client",
                LinuxCoreBinaries,
                LinuxBuildOutputs,
#if defined(__linux__)
                true,
#else
                false,
#endif
                false,
                false
            },
            {
                "macos-arm64",
                "BuildProfile.TargetMacOSArm64",
                "Mac",
                "macos-client-release",
                "",
                "macos-client-release",
                "macos-client-shipping",
                "BamEngine-macOS-arm64",
                "Client",
                "",
                ".dylib",
                "spirv",
                L".bam-client-package",
                L"Client",
                {},
                {},
                false,
                false,
                false
            }
        }};
    }

    inline constexpr std::span<const BuildTarget> GetAllBuildTargets() noexcept
    {
        return BuildTargetDetail::AllTargets;
    }

    inline constexpr const BuildTarget& GetDefaultBuildTarget() noexcept
    {
        return BuildTargetDetail::AllTargets[0];
    }

    inline constexpr const BuildTarget& FindBuildTarget(std::string_view id) noexcept
    {
        for (const auto& target : BuildTargetDetail::AllTargets)
        {
            if (target.Id == id)
                return target;
        }
        return GetDefaultBuildTarget();
    }
}
