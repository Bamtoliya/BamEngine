#pragma once

#include "Engine_API.h"
#include "Macro.h"

#include <source_location>
#include <utility>
#include <string_view>
#include <filesystem>
#include <vector>
#include <fmt/format.h>

#include "LogEntry.h"

BEGIN(Engine)
class Logger final
{
public:
	Logger() = delete;
public:
	ENGINE_API static bool Initialize(const std::filesystem::path& filePath);
	ENGINE_API static void Shutdown();
	ENGINE_API static void Flush();

	ENGINE_API static void SetMinLevel(ELogLevel level);
	ENGINE_API static bool IsEnabled(ELogLevel level);
	ENGINE_API static LogBatch DrainPendingEntries();
	ENGINE_API static std::vector<LogEntry> SnapshotRecentEntries(std::size_t maxCount = 200, ELogLevel minLevel = ELogLevel::Trace);

	template<typename... Args>
	static void Log(ELogLevel level, std::string_view source, std::string_view category, std::source_location location, fmt::format_string<Args...> format, Args&&... args)
	{
		if (!IsEnabled(level))
			return;

		const auto message = fmt::format(format, std::forward<Args>(args)...);
		Write(level, source, category, message, location);
	}

private:
	ENGINE_API static void Write(ELogLevel, std::string_view, std::string_view, std::string_view, std::source_location);
};
END

/*****************************************************************************/

#if BAM_SHIPPING
#define BAM_LOG(Level, Source, Category, Format, ...)                                      \
    do                                                                                    \
    {                                                                                     \
        if constexpr (::Engine::ELogLevel::Level >= ::Engine::ELogLevel::Warn)            \
        {                                                                                 \
            if (::Engine::Logger::IsEnabled(::Engine::ELogLevel::Level))                   \
            {                                                                             \
                ::Engine::Logger::Log(::Engine::ELogLevel::Level, Source, Category,         \
                    std::source_location{}, Format __VA_OPT__(,) __VA_ARGS__);            \
            }                                                                             \
        }                                                                                 \
    } while (false)

#define ENGINE_LOG_TRACE(Format, ...) ((void)0)
#define ENGINE_LOG_INFO(Format, ...) ((void)0)
#else
#define BAM_LOG(Level, Source, Category, Format, ...)                                      \
    do                                                                                    \
    {                                                                                     \
        if (::Engine::Logger::IsEnabled(::Engine::ELogLevel::Level))                       \
        {                                                                                 \
            ::Engine::Logger::Log(::Engine::ELogLevel::Level, Source, Category,             \
                std::source_location::current(), Format __VA_OPT__(,) __VA_ARGS__);        \
        }                                                                                 \
    } while (false)

#define ENGINE_LOG_TRACE(Format, ...) BAM_LOG(Trace, "Engine", "General", Format __VA_OPT__(,) __VA_ARGS__)
#define ENGINE_LOG_INFO(Format, ...) BAM_LOG(Info, "Engine", "General", Format __VA_OPT__(,) __VA_ARGS__)
#endif

#define ENGINE_LOG_WARN(Format, ...) BAM_LOG(Warn, "Engine", "General", Format __VA_OPT__(,) __VA_ARGS__)
#define ENGINE_LOG_ERROR(Format, ...) BAM_LOG(Error, "Engine", "General", Format __VA_OPT__(,) __VA_ARGS__)
#define ENGINE_LOG_FATAL(Format, ...) BAM_LOG(Fatal, "Engine", "General", Format __VA_OPT__(,) __VA_ARGS__)

/*****************************************************************************/