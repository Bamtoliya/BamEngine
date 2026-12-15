#pragma once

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
        std::string ProjectRoot;
        std::string ScenePath;
        std::string ScreenshotPath;
        std::string LogJsonPath;
        std::uint32_t Frames = 0;
        std::uint32_t Width = 0;
        std::uint32_t Height = 0;
        bool ExitAfterFrames = false;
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
            else if (arg == "--project")
            {
                if (!requireValue(out.ProjectRoot, arg)) return false;
            }
            else if (arg == "--scene")
            {
                if (!requireValue(out.ScenePath, arg)) return false;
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

        return true;
    }
}
