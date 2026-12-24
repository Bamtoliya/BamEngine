#pragma once

#include "Engine_API.h"
#include "EnumBit.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace Engine
{
    enum class ECVarFlags : std::uint32_t
    {
        None     = 0,
        ReadOnly = 1u << 0,
        Cheat    = 1u << 1, // BAM_SHIPPING == 1에서 변경/실행 차단
        Archive  = 1u << 2, // 사용자 설정 저장 대상
        Latched  = 1u << 3, // 다음 프레임/리로드 경계에서 반영
    };

    ENABLE_BITMASK_OPERATORS(ECVarFlags)

    inline constexpr bool HasCVarFlag(ECVarFlags flags, ECVarFlags flag) noexcept
    {
        return (static_cast<std::uint32_t>(flags) & static_cast<std::uint32_t>(flag)) != 0;
    }

    using CVarValue = std::variant<bool, std::int32_t, float, std::string>;

    enum class EConsoleResultCode : std::uint8_t
    {
        Ok = 0,
        Empty,
        UnknownCommand,
        InvalidArguments,
        TypeMismatch,
        OutOfRange,
        ReadOnly,
        CheatBlocked,
        FileNotFound,
        ExecutionFailed,
    };

    struct ConsoleCommandResult
    {
        EConsoleResultCode Code = EConsoleResultCode::Ok;
        std::vector<std::string> OutputLines;
        std::vector<std::string> Suggestions;

        [[nodiscard]] bool Succeeded() const noexcept
        {
            return Code == EConsoleResultCode::Ok || Code == EConsoleResultCode::Empty;
        }

        static ConsoleCommandResult Ok(std::string line = {})
        {
            ConsoleCommandResult res;
            res.Code = EConsoleResultCode::Ok;
            if (!line.empty())
                res.OutputLines.push_back(std::move(line));
            return res;
        }

        static ConsoleCommandResult Fail(EConsoleResultCode code, std::string message)
        {
            ConsoleCommandResult res;
            res.Code = code;
            if (!message.empty())
                res.OutputLines.push_back(std::move(message));
            return res;
        }
    };

    struct ConsoleCompletionItem
    {
        std::string Name;
        std::string Summary;
        std::string Description;
        bool IsVariable = false;
        bool IsReadOnly = false;
        bool IsCheat = false;
    };

    struct ConsoleVariableDesc
    {
        std::string Name;
        std::string Description;
        CVarValue DefaultValue = false;
        ECVarFlags Flags = ECVarFlags::None;
        std::optional<double> MinValue;
        std::optional<double> MaxValue;
        std::function<void(const CVarValue&)> OnChanged;
        const void* Owner = nullptr;
    };

    struct ConsoleCommandDesc
    {
        std::string Name;
        std::string Usage;
        std::string Description;
        ECVarFlags Flags = ECVarFlags::None;
        std::function<ConsoleCommandResult(const std::vector<std::string>& args)> Handler;
        const void* Owner = nullptr;
    };

    struct ConsoleVariableSnapshot
    {
        std::string Name;
        std::string Type;
        std::string Value;
        std::string DefaultValue;
        std::string Description;
        ECVarFlags Flags = ECVarFlags::None;
        std::optional<double> MinValue;
        std::optional<double> MaxValue;
    };

    // 명령줄 파싱·포맷 공용 유틸리티
    ENGINE_API const char* GetCVarValueTypeName(const CVarValue& value) noexcept;
    ENGINE_API std::string FormatCVarValue(const CVarValue& value);
    ENGINE_API std::vector<std::vector<std::string>> ParseConsoleCommandSegments(std::string_view line);
}
