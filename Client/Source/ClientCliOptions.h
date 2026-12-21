#pragma once

#include <cctype>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Client
{
    struct ClientCliOptions
    {
        bool HeadlessRL = false;
        std::string RLEnv;
        std::uint16_t RLPort = 9999;
        std::uint32_t RLNumEnvs = 1;
        std::string RLEvalPolicyPath;
        std::string RLOptimizeRigOutPath;
        std::uint64_t RLSeed = 9000;
        std::uint32_t RLSteps = 120;
        std::uint32_t RLOptIterations = 24;
        bool HasRLOption = false;
        std::string ProjectRoot;
        std::string ScenePath;
        std::string RhiBackend;
        std::string ScreenshotPath;
        std::string LogJsonPath;
        std::uint32_t Frames = 0;
        std::uint32_t Width = 0;
        std::uint32_t Height = 0;
        bool ExitAfterFrames = false;
        bool TransparentBackground = false;
        std::string BroadcastSpoutSender;
        std::vector<std::string> ExecCommands;

        [[nodiscard]] bool IsAutomationMode() const noexcept
        {
            return !ScreenshotPath.empty() || ExitAfterFrames || Frames > 0;
        }

        [[nodiscard]] std::uint32_t EffectiveFrameCount() const noexcept
        {
            return Frames > 0 ? Frames : 5u;
        }
    };

    inline bool ParsePositiveUint32(std::string_view text, std::uint32_t& outValue)
    {
        if (text.empty()) return false;
        std::uint32_t parsed = 0;
        const char* begin = text.data();
        const char* end = begin + text.size();
        const auto res = std::from_chars(begin, end, parsed);
        if (res.ec != std::errc{} || res.ptr != end || parsed == 0) return false;
        outValue = parsed;
        return true;
    }

    inline bool IsSupportedRhiBackendName(std::string_view text)
    {
        auto equalsIgnoreCase = [](std::string_view a, std::string_view b) -> bool
        {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                    return false;
            }
            return true;
        };
        return equalsIgnoreCase(text, "dx12") || equalsIgnoreCase(text, "directx12") || equalsIgnoreCase(text, "d3d12") ||
            equalsIgnoreCase(text, "vulkan") || equalsIgnoreCase(text, "vk") ||
            equalsIgnoreCase(text, "sdlgpu") || equalsIgnoreCase(text, "sdl") ||
            equalsIgnoreCase(text, "webgpu") || equalsIgnoreCase(text, "metal");
    }

    inline bool IsSupportedRLEnvName(std::string_view text)
    {
        auto equalsIgnoreCase = [](std::string_view a, std::string_view b) -> bool
        {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i)
            {
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                    return false;
            }
            return true;
        };
        return equalsIgnoreCase(text, "cartpole") || equalsIgnoreCase(text, "scene_nav") ||
            equalsIgnoreCase(text, "articulated_track") || equalsIgnoreCase(text, "articulated_balance");
    }

    inline bool ParseClientCliOptions(int argc, const char* const* argv, ClientCliOptions& out, std::string& outError)
    {
        out = {};
        outError.clear();

        for (int i = 1; i < argc; ++i)
        {
            const std::string_view arg(argv[i]);
            auto requireValue = [&](std::string& target, std::string_view flag) -> bool
            {
                if (i + 1 >= argc)
                {
                    outError = std::string(flag) + " requires a value.";
                    return false;
                }
                target = argv[++i];
                return true;
            };

            if (arg == "--rl" || arg == "--headless-rl")
            {
                out.HeadlessRL = true;
            }
            else if (arg == "--rl-env")
            {
                if (!requireValue(out.RLEnv, arg)) return false;
                if (!IsSupportedRLEnvName(out.RLEnv))
                {
                    outError = "--rl-env must be one of cartpole, scene_nav, articulated_track, or articulated_balance.";
                    return false;
                }
                for (char& ch : out.RLEnv) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                out.HasRLOption = true;
            }
            else if (arg == "--rl-port")
            {
                std::string raw;
                if (!requireValue(raw, arg)) return false;
                std::uint32_t parsedPort = 0;
                if (!ParsePositiveUint32(raw, parsedPort) || parsedPort > 65535u)
                {
                    outError = "--rl-port must be an integer in [1, 65535].";
                    return false;
                }
                out.RLPort = static_cast<std::uint16_t>(parsedPort);
                out.HasRLOption = true;
            }
            else if (arg == "--rl-num-envs")
            {
                std::string raw;
                if (!requireValue(raw, arg)) return false;
                if (!ParsePositiveUint32(raw, out.RLNumEnvs) || out.RLNumEnvs > 256u)
                {
                    outError = "--rl-num-envs must be an integer in [1, 256].";
                    return false;
                }
                out.HasRLOption = true;
            }
            else if (arg == "--rl-eval-policy")
            {
                if (!requireValue(out.RLEvalPolicyPath, arg)) return false;
                out.HasRLOption = true;
            }
            else if (arg == "--rl-seed")
            {
                std::string raw;
                if (!requireValue(raw, arg)) return false;
                std::uint64_t parsedSeed = 0;
                const char* begin = raw.data();
                const char* end = begin + raw.size();
                const auto res = std::from_chars(begin, end, parsedSeed);
                if (raw.empty() || res.ec != std::errc{} || res.ptr != end)
                {
                    outError = "--rl-seed must be a non-negative integer.";
                    return false;
                }
                out.RLSeed = parsedSeed;
                out.HasRLOption = true;
            }
            else if (arg == "--rl-steps")
            {
                std::string raw;
                if (!requireValue(raw, arg)) return false;
                if (!ParsePositiveUint32(raw, out.RLSteps) || out.RLSteps > 100000u)
                {
                    outError = "--rl-steps must be an integer in [1, 100000].";
                    return false;
                }
                out.HasRLOption = true;
            }
            else if (arg == "--rl-optimize-rig")
            {
                if (!requireValue(out.RLOptimizeRigOutPath, arg)) return false;
                out.HasRLOption = true;
            }
            else if (arg == "--rl-opt-iters")
            {
                std::string raw;
                if (!requireValue(raw, arg)) return false;
                if (!ParsePositiveUint32(raw, out.RLOptIterations) || out.RLOptIterations > 5000u)
                {
                    outError = "--rl-opt-iters must be an integer in [1, 5000].";
                    return false;
                }
                out.HasRLOption = true;
            }
            else if (arg == "--project")
            {
                if (!requireValue(out.ProjectRoot, arg)) return false;
            }
            else if (arg == "--scene")
            {
                if (!requireValue(out.ScenePath, arg)) return false;
            }
            else if (arg == "--rhi")
            {
                if (!requireValue(out.RhiBackend, arg)) return false;
                if (!IsSupportedRhiBackendName(out.RhiBackend))
                {
                    outError = "--rhi must be one of dx12, vulkan, sdlgpu, webgpu, or metal.";
                    return false;
                }
            }
            else if (arg == "--screenshot")
            {
                if (!requireValue(out.ScreenshotPath, arg)) return false;
            }
            else if (arg == "--log-json")
            {
                if (!requireValue(out.LogJsonPath, arg)) return false;
            }
            else if (arg == "--frames")
            {
                std::string raw;
                if (!requireValue(raw, arg)) return false;
                if (!ParsePositiveUint32(raw, out.Frames))
                {
                    outError = "--frames must be a positive integer.";
                    return false;
                }
            }
            else if (arg == "--width")
            {
                std::string raw;
                if (!requireValue(raw, arg)) return false;
                if (!ParsePositiveUint32(raw, out.Width))
                {
                    outError = "--width must be a positive integer.";
                    return false;
                }
            }
            else if (arg == "--height")
            {
                std::string raw;
                if (!requireValue(raw, arg)) return false;
                if (!ParsePositiveUint32(raw, out.Height))
                {
                    outError = "--height must be a positive integer.";
                    return false;
                }
            }
            else if (arg == "--exit")
            {
                out.ExitAfterFrames = true;
            }
            else if (arg == "--transparent-bg")
            {
                out.TransparentBackground = true;
            }
            else if (arg == "--broadcast-spout")
            {
                if (!requireValue(out.BroadcastSpoutSender, arg)) return false;
            }
            else if (arg == "--exec")
            {
                std::string cmd;
                if (!requireValue(cmd, arg)) return false;
                out.ExecCommands.push_back(std::move(cmd));
            }
            else
            {
                outError = "Unknown Client CLI argument: " + std::string(arg);
                return false;
            }
        }

        if ((out.Width > 0) != (out.Height > 0))
        {
            outError = "--width and --height must be specified together.";
            return false;
        }

        if (out.HasRLOption && !out.HeadlessRL)
        {
            outError = "--rl-env, --rl-port, and --rl-num-envs require --rl.";
            return false;
        }

        if (out.HeadlessRL && out.RLEnv.empty())
        {
            out.RLEnv = "cartpole";
        }

        return true;
    }
}
