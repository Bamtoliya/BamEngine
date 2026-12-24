#include "ConsoleRegistry.h"
#include "Functions.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace Engine
{
    namespace
    {
        bool IsValidConsoleIdentifier(std::string_view name)
        {
            if (name.empty())
                return false;
            for (const unsigned char ch : name)
            {
                const bool ok = std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-';
                if (!ok)
                    return false;
            }
            return true;
        }

        std::string FormatFloatCompact(float value)
        {
            std::ostringstream oss;
            oss << std::setprecision(6) << value;
            return oss.str();
        }

        bool TryParseBoolToken(std::string_view raw, bool& out)
        {
            const std::string lower = ToLowerAscii(TrimAscii(raw));
            if (lower == "1" || lower == "true" || lower == "on" || lower == "yes")
            {
                out = true;
                return true;
            }
            if (lower == "0" || lower == "false" || lower == "off" || lower == "no")
            {
                out = false;
                return true;
            }
            return false;
        }

        bool TryParseIntToken(std::string_view raw, std::int32_t& out)
        {
            const std::string_view trimmed = TrimAscii(raw);
            if (trimmed.empty())
                return false;
            std::int32_t value = 0;
            const char* begin = trimmed.data();
            const char* end = begin + trimmed.size();
            const auto res = std::from_chars(begin, end, value);
            if (res.ec != std::errc{} || res.ptr != end)
                return false;
            out = value;
            return true;
        }

        bool TryParseFloatToken(std::string_view raw, float& out)
        {
            const std::string_view trimmed = TrimAscii(raw);
            if (trimmed.empty())
                return false;
            try
            {
                std::size_t idx = 0;
                const std::string copy(trimmed);
                const float value = std::stof(copy, &idx);
                if (idx != copy.size() || !std::isfinite(value))
                    return false;
                out = value;
                return true;
            }
            catch (...)
            {
                return false;
            }
        }

        std::string FormatFlagsBadge(ECVarFlags flags)
        {
            std::vector<std::string_view> parts;
            if (HasCVarFlag(flags, ECVarFlags::ReadOnly)) parts.push_back("ReadOnly");
            if (HasCVarFlag(flags, ECVarFlags::Cheat))    parts.push_back("Cheat");
            if (HasCVarFlag(flags, ECVarFlags::Archive))  parts.push_back("Archive");
            if (HasCVarFlag(flags, ECVarFlags::Latched))  parts.push_back("Latched");
            if (parts.empty())
                return {};
            std::string out = " [";
            for (std::size_t i = 0; i < parts.size(); ++i)
            {
                if (i > 0) out += ",";
                out.append(parts[i]);
            }
            out += "]";
            return out;
        }

        int ComputeMatchRank(std::string_view candidateLower, std::string_view queryLower)
        {
            if (queryLower.empty())
                return 0;
            if (candidateLower == queryLower)
                return 0; // 완전 일치
            if (candidateLower.starts_with(queryLower))
                return 1; // 접두사 일치
            if (candidateLower.find(queryLower) != std::string_view::npos)
                return 2; // 부분 문자열 일치
            return -1;
        }
    }

    const char* GetCVarValueTypeName(const CVarValue& value) noexcept
    {
        if (std::holds_alternative<bool>(value)) return "bool";
        if (std::holds_alternative<std::int32_t>(value)) return "int";
        if (std::holds_alternative<float>(value)) return "float";
        if (std::holds_alternative<std::string>(value)) return "string";
        return "unknown";
    }

    std::string FormatCVarValue(const CVarValue& value)
    {
        if (const auto* b = std::get_if<bool>(&value))
            return *b ? "true" : "false";
        if (const auto* i = std::get_if<std::int32_t>(&value))
            return std::to_string(*i);
        if (const auto* f = std::get_if<float>(&value))
            return FormatFloatCompact(*f);
        if (const auto* s = std::get_if<std::string>(&value))
            return *s;
        return {};
    }

    std::vector<std::vector<std::string>> ParseConsoleCommandSegments(std::string_view line)
    {
        std::vector<std::vector<std::string>> segments;
        std::vector<std::string> currentTokens;
        std::string current;
        bool inQuotes = false;
        bool tokenStarted = false;

        auto flushToken = [&]()
        {
            if (tokenStarted)
            {
                currentTokens.push_back(std::move(current));
                current.clear();
                tokenStarted = false;
            }
        };

        auto flushSegment = [&]()
        {
            flushToken();
            if (!currentTokens.empty())
            {
                segments.push_back(std::move(currentTokens));
                currentTokens.clear();
            }
        };

        for (std::size_t i = 0; i < line.size(); ++i)
        {
            const char ch = line[i];

            if (inQuotes)
            {
                if (ch == '\\' && i + 1 < line.size())
                {
                    const char next = line[i + 1];
                    if (next == '"' || next == '\\')
                    {
                        current.push_back(next);
                        ++i;
                        continue;
                    }
                }
                if (ch == '"')
                {
                    inQuotes = false;
                    continue;
                }
                current.push_back(ch);
                continue;
            }

            // 주석 시작(// 또는 줄/토큰 시작의 #)
            if (ch == '/' && i + 1 < line.size() && line[i + 1] == '/')
            {
                break;
            }
            if (ch == '#' && !tokenStarted)
            {
                break;
            }

            if (ch == '"')
            {
                inQuotes = true;
                tokenStarted = true;
                continue;
            }

            if (ch == ';')
            {
                flushSegment();
                continue;
            }

            if (std::isspace(static_cast<unsigned char>(ch)))
            {
                flushToken();
                continue;
            }

            tokenStarted = true;
            current.push_back(ch);
        }

        flushSegment();
        return segments;
    }

    ConsoleRegistry::ConsoleRegistry()
    {
#if defined(BAM_SHIPPING) && BAM_SHIPPING
        m_ShippingMode = true;
#else
        m_ShippingMode = false;
#endif
        RegisterBuiltins();
    }

    ConsoleRegistry& ConsoleRegistry::Get()
    {
        static ConsoleRegistry s_Instance;
        return s_Instance;
    }

    void ConsoleRegistry::RegisterBuiltins()
    {
        RegisterCommand({
            .Name = "help",
            .Usage = "help [name]",
            .Description = "List available commands/CVars or display detailed help for a specific entry.",
            .Handler = [this](const std::vector<std::string>& args) -> ConsoleCommandResult
            {
                std::lock_guard lock(m_Mutex);
                if (!args.empty())
                {
                    const std::string key = ToLowerAscii(args[0]);
                    if (const auto cmdIt = m_Commands.find(key); cmdIt != m_Commands.end())
                    {
                        ConsoleCommandResult res;
                        res.OutputLines.push_back(cmdIt->second.CanonicalName + FormatFlagsBadge(cmdIt->second.Flags));
                        if (!cmdIt->second.Usage.empty())
                            res.OutputLines.push_back("  Usage: " + cmdIt->second.Usage);
                        if (!cmdIt->second.Description.empty())
                            res.OutputLines.push_back("  " + cmdIt->second.Description);
                        return res;
                    }
                    if (const auto varIt = m_Variables.find(key); varIt != m_Variables.end())
                    {
                        const auto& v = varIt->second;
                        ConsoleCommandResult res;
                        res.OutputLines.push_back(v.CanonicalName + " = " + FormatCVarValue(v.CurrentValue) +
                            " (default: " + FormatCVarValue(v.DefaultValue) + ")" + FormatFlagsBadge(v.Flags));
                        if (v.MinValue.has_value() || v.MaxValue.has_value())
                        {
                            std::ostringstream range;
                            range << "  Range: [";
                            if (v.MinValue) range << *v.MinValue; else range << "-inf";
                            range << ", ";
                            if (v.MaxValue) range << *v.MaxValue; else range << "+inf";
                            range << "]";
                            res.OutputLines.push_back(range.str());
                        }
                        if (!v.Description.empty())
                            res.OutputLines.push_back("  " + v.Description);
                        return res;
                    }
                    auto res = ConsoleCommandResult::Fail(EConsoleResultCode::UnknownCommand,
                        "Unknown command or CVar: '" + args[0] + "'");
                    res.Suggestions = CollectSimilarNames(args[0], 5);
                    return res;
                }

                ConsoleCommandResult res;
                const auto items = GetCompletions("", 256);
                for (const auto& item : items)
                {
                    std::string line = item.Name;
                    if (!item.Summary.empty())
                        line += "  [" + item.Summary + "]";
                    if (!item.Description.empty())
                        line += " - " + item.Description;
                    res.OutputLines.push_back(std::move(line));
                }
                return res;
            }
        });

        RegisterCommand({
            .Name = "find",
            .Usage = "find <query>",
            .Description = "Search registered commands and CVars by name or description.",
            .Handler = [this](const std::vector<std::string>& args) -> ConsoleCommandResult
            {
                if (args.empty())
                    return ConsoleCommandResult::Fail(EConsoleResultCode::InvalidArguments, "Usage: find <query>");

                const std::string needle = ToLowerAscii(args[0]);
                std::lock_guard lock(m_Mutex);
                std::vector<std::string> lines;

                for (const auto& [key, cmd] : m_Commands)
                {
                    if (key.find(needle) != std::string::npos ||
                        ToLowerAscii(cmd.Description).find(needle) != std::string::npos)
                    {
                        lines.push_back(cmd.CanonicalName + " (cmd) - " + cmd.Description);
                    }
                }
                for (const auto& [key, var] : m_Variables)
                {
                    if (key.find(needle) != std::string::npos ||
                        ToLowerAscii(var.Description).find(needle) != std::string::npos)
                    {
                        lines.push_back(var.CanonicalName + " = " + FormatCVarValue(var.CurrentValue) +
                            " - " + var.Description);
                    }
                }
                std::sort(lines.begin(), lines.end());
                ConsoleCommandResult res;
                res.OutputLines = std::move(lines);
                if (res.OutputLines.empty())
                    res.OutputLines.push_back("No matching commands or CVars for '" + args[0] + "'.");
                return res;
            }
        });

        RegisterCommand({
            .Name = "cvar.list",
            .Usage = "cvar.list [prefix]",
            .Description = "List registered console variables optionally filtered by prefix.",
            .Handler = [this](const std::vector<std::string>& args) -> ConsoleCommandResult
            {
                const std::string prefix = args.empty() ? std::string{} : ToLowerAscii(args[0]);
                std::lock_guard lock(m_Mutex);
                std::vector<std::string> lines;
                for (const auto& [key, var] : m_Variables)
                {
                    if (!prefix.empty() && !key.starts_with(prefix))
                        continue;
                    lines.push_back(var.CanonicalName + " = " + FormatCVarValue(var.CurrentValue) +
                        " (default: " + FormatCVarValue(var.DefaultValue) + ")" + FormatFlagsBadge(var.Flags));
                }
                std::sort(lines.begin(), lines.end());
                ConsoleCommandResult res;
                res.OutputLines = std::move(lines);
                return res;
            }
        });

        RegisterCommand({
            .Name = "cvar.reset",
            .Usage = "cvar.reset <name>",
            .Description = "Reset a console variable back to its default value.",
            .Handler = [this](const std::vector<std::string>& args) -> ConsoleCommandResult
            {
                if (args.empty())
                    return ConsoleCommandResult::Fail(EConsoleResultCode::InvalidArguments, "Usage: cvar.reset <name>");
                return ResetVariable(args[0]);
            }
        });

        RegisterCommand({
            .Name = "exec",
            .Usage = "exec <path>",
            .Description = "Execute console commands from a .cfg file.",
            .Handler = [this](const std::vector<std::string>& args) -> ConsoleCommandResult
            {
                if (args.empty())
                    return ConsoleCommandResult::Fail(EConsoleResultCode::InvalidArguments, "Usage: exec <path>");
                const auto u8 = std::u8string(reinterpret_cast<const char8_t*>(args[0].data()), args[0].size());
                return ExecuteFileInternal(std::filesystem::path(u8), false, 1);
            }
        });

        RegisterCommand({
            .Name = "clear",
            .Usage = "clear",
            .Description = "Clear console output view.",
            .Handler = [this](const std::vector<std::string>&) -> ConsoleCommandResult
            {
                std::function<void()> handler;
                {
                    std::lock_guard lock(m_Mutex);
                    handler = m_ClearHandler;
                }
                if (handler)
                    handler();
                return ConsoleCommandResult::Ok();
            }
        });
    }

    bool ConsoleRegistry::RegisterVariable(ConsoleVariableDesc desc)
    {
        const std::string key = ToLowerAscii(TrimAscii(desc.Name));
        if (!IsValidConsoleIdentifier(key))
            return false;

        std::lock_guard lock(m_Mutex);
        if (m_Variables.contains(key) || m_Commands.contains(key))
            return false;

        VariableEntry entry;
        entry.CanonicalName = key;
        entry.Description = std::move(desc.Description);
        entry.DefaultValue = desc.DefaultValue;
        entry.CurrentValue = std::move(desc.DefaultValue);
        entry.Flags = desc.Flags;
        entry.MinValue = desc.MinValue;
        entry.MaxValue = desc.MaxValue;
        entry.OnChanged = std::move(desc.OnChanged);
        entry.Owner = desc.Owner;

        m_Variables.emplace(key, std::move(entry));
        return true;
    }

    bool ConsoleRegistry::RegisterCommand(ConsoleCommandDesc desc)
    {
        const std::string key = ToLowerAscii(TrimAscii(desc.Name));
        if (!IsValidConsoleIdentifier(key) || !desc.Handler)
            return false;

        std::lock_guard lock(m_Mutex);
        if (m_Commands.contains(key) || m_Variables.contains(key))
            return false;

        CommandEntry entry;
        entry.CanonicalName = key;
        entry.Usage = std::move(desc.Usage);
        entry.Description = std::move(desc.Description);
        entry.Flags = desc.Flags;
        entry.Handler = std::move(desc.Handler);
        entry.Owner = desc.Owner;

        m_Commands.emplace(key, std::move(entry));
        return true;
    }

    std::size_t ConsoleRegistry::UnregisterByOwner(const void* owner)
    {
        if (owner == nullptr)
            return 0;

        std::lock_guard lock(m_Mutex);
        std::size_t removed = 0;

        for (auto it = m_Variables.begin(); it != m_Variables.end(); )
        {
            if (it->second.Owner == owner)
            {
                it = m_Variables.erase(it);
                ++removed;
            }
            else
            {
                ++it;
            }
        }

        for (auto it = m_Commands.begin(); it != m_Commands.end(); )
        {
            if (it->second.Owner == owner)
            {
                it = m_Commands.erase(it);
                ++removed;
            }
            else
            {
                ++it;
            }
        }

        return removed;
    }

    bool ConsoleRegistry::HasVariable(std::string_view name) const
    {
        std::lock_guard lock(m_Mutex);
        return m_Variables.contains(ToLowerAscii(name));
    }

    bool ConsoleRegistry::HasCommand(std::string_view name) const
    {
        std::lock_guard lock(m_Mutex);
        return m_Commands.contains(ToLowerAscii(name));
    }

    std::optional<CVarValue> ConsoleRegistry::GetValue(std::string_view name) const
    {
        std::lock_guard lock(m_Mutex);
        const auto it = m_Variables.find(ToLowerAscii(name));
        if (it == m_Variables.end())
            return std::nullopt;
        return it->second.CurrentValue;
    }

    bool ConsoleRegistry::GetBool(std::string_view name, bool fallback) const
    {
        const auto val = GetValue(name);
        if (val && std::holds_alternative<bool>(*val))
            return std::get<bool>(*val);
        return fallback;
    }

    std::int32_t ConsoleRegistry::GetInt(std::string_view name, std::int32_t fallback) const
    {
        const auto val = GetValue(name);
        if (val && std::holds_alternative<std::int32_t>(*val))
            return std::get<std::int32_t>(*val);
        return fallback;
    }

    float ConsoleRegistry::GetFloat(std::string_view name, float fallback) const
    {
        const auto val = GetValue(name);
        if (val && std::holds_alternative<float>(*val))
            return std::get<float>(*val);
        return fallback;
    }

    std::string ConsoleRegistry::GetString(std::string_view name, std::string_view fallback) const
    {
        const auto val = GetValue(name);
        if (val && std::holds_alternative<std::string>(*val))
            return std::get<std::string>(*val);
        return std::string(fallback);
    }

    ConsoleCommandResult ConsoleRegistry::SetValue(std::string_view name, const CVarValue& value)
    {
        std::function<void(const CVarValue&)> callback;
        std::string canonicalName;

        {
            std::lock_guard lock(m_Mutex);
            const auto it = m_Variables.find(ToLowerAscii(name));
            if (it == m_Variables.end())
            {
                auto res = ConsoleCommandResult::Fail(EConsoleResultCode::UnknownCommand,
                    "Unknown CVar: '" + std::string(name) + "'");
                res.Suggestions = CollectSimilarNames(name, 5);
                return res;
            }

            VariableEntry& entry = it->second;
            if (HasCVarFlag(entry.Flags, ECVarFlags::ReadOnly))
            {
                return ConsoleCommandResult::Fail(EConsoleResultCode::ReadOnly,
                    "CVar '" + entry.CanonicalName + "' is read-only.");
            }
            if (m_ShippingMode && HasCVarFlag(entry.Flags, ECVarFlags::Cheat))
            {
                return ConsoleCommandResult::Fail(EConsoleResultCode::CheatBlocked,
                    "CVar '" + entry.CanonicalName + "' is marked Cheat and blocked in Shipping builds.");
            }
            if (entry.CurrentValue.index() != value.index())
            {
                return ConsoleCommandResult::Fail(EConsoleResultCode::TypeMismatch,
                    "Type mismatch for CVar '" + entry.CanonicalName + "'.");
            }

            if (const auto* i = std::get_if<std::int32_t>(&value))
            {
                const double numeric = static_cast<double>(*i);
                if ((entry.MinValue && numeric < *entry.MinValue) || (entry.MaxValue && numeric > *entry.MaxValue))
                {
                    return ConsoleCommandResult::Fail(EConsoleResultCode::OutOfRange,
                        "Value " + std::to_string(*i) + " is out of range for '" + entry.CanonicalName + "'.");
                }
            }
            else if (const auto* f = std::get_if<float>(&value))
            {
                if (!std::isfinite(*f))
                {
                    return ConsoleCommandResult::Fail(EConsoleResultCode::OutOfRange,
                        "Non-finite float value is not allowed for '" + entry.CanonicalName + "'.");
                }
                const double numeric = static_cast<double>(*f);
                if ((entry.MinValue && numeric < *entry.MinValue) || (entry.MaxValue && numeric > *entry.MaxValue))
                {
                    return ConsoleCommandResult::Fail(EConsoleResultCode::OutOfRange,
                        "Value " + FormatFloatCompact(*f) + " is out of range for '" + entry.CanonicalName + "'.");
                }
            }

            entry.CurrentValue = value;
            canonicalName = entry.CanonicalName;
            callback = entry.OnChanged;
        }

        if (callback)
            callback(value);

        return ConsoleCommandResult::Ok(canonicalName + " = " + FormatCVarValue(value));
    }

    ConsoleCommandResult ConsoleRegistry::SetValueFromString(std::string_view name, std::string_view rawValue)
    {
        CVarValue parsed;
        {
            std::lock_guard lock(m_Mutex);
            const auto it = m_Variables.find(ToLowerAscii(name));
            if (it == m_Variables.end())
            {
                auto res = ConsoleCommandResult::Fail(EConsoleResultCode::UnknownCommand,
                    "Unknown CVar: '" + std::string(name) + "'");
                res.Suggestions = CollectSimilarNames(name, 5);
                return res;
            }

            const VariableEntry& entry = it->second;
            if (HasCVarFlag(entry.Flags, ECVarFlags::ReadOnly))
            {
                return ConsoleCommandResult::Fail(EConsoleResultCode::ReadOnly,
                    "CVar '" + entry.CanonicalName + "' is read-only.");
            }
            if (m_ShippingMode && HasCVarFlag(entry.Flags, ECVarFlags::Cheat))
            {
                return ConsoleCommandResult::Fail(EConsoleResultCode::CheatBlocked,
                    "CVar '" + entry.CanonicalName + "' is marked Cheat and blocked in Shipping builds.");
            }

            if (std::holds_alternative<bool>(entry.CurrentValue))
            {
                bool b = false;
                if (!TryParseBoolToken(rawValue, b))
                    return ConsoleCommandResult::Fail(EConsoleResultCode::TypeMismatch,
                        "Expected boolean (true/false/1/0/on/off) for '" + entry.CanonicalName + "'.");
                parsed = b;
            }
            else if (std::holds_alternative<std::int32_t>(entry.CurrentValue))
            {
                std::int32_t i = 0;
                if (!TryParseIntToken(rawValue, i))
                    return ConsoleCommandResult::Fail(EConsoleResultCode::TypeMismatch,
                        "Expected integer for '" + entry.CanonicalName + "'.");
                parsed = i;
            }
            else if (std::holds_alternative<float>(entry.CurrentValue))
            {
                float f = 0.0f;
                if (!TryParseFloatToken(rawValue, f))
                    return ConsoleCommandResult::Fail(EConsoleResultCode::TypeMismatch,
                        "Expected float for '" + entry.CanonicalName + "'.");
                parsed = f;
            }
            else
            {
                parsed = std::string(rawValue);
            }
        }

        return SetValue(name, parsed);
    }

    ConsoleCommandResult ConsoleRegistry::ResetVariable(std::string_view name)
    {
        CVarValue defaultVal;
        {
            std::lock_guard lock(m_Mutex);
            const auto it = m_Variables.find(ToLowerAscii(name));
            if (it == m_Variables.end())
            {
                auto res = ConsoleCommandResult::Fail(EConsoleResultCode::UnknownCommand,
                    "Unknown CVar: '" + std::string(name) + "'");
                res.Suggestions = CollectSimilarNames(name, 5);
                return res;
            }
            defaultVal = it->second.DefaultValue;
        }
        return SetValue(name, defaultVal);
    }

    ConsoleCommandResult ConsoleRegistry::ExecuteTokens(const std::vector<std::string>& tokens)
    {
        if (tokens.empty())
            return { EConsoleResultCode::Empty, {}, {} };

        const std::string key = ToLowerAscii(tokens[0]);
        std::vector<std::string> args(tokens.begin() + 1, tokens.end());

        // 1. 등록된 ConsoleCommand 우선 실행
        std::function<ConsoleCommandResult(const std::vector<std::string>&)> cmdHandler;
        bool isCmd = false;
        {
            std::lock_guard lock(m_Mutex);
            if (const auto cmdIt = m_Commands.find(key); cmdIt != m_Commands.end())
            {
                isCmd = true;
                if (m_ShippingMode && HasCVarFlag(cmdIt->second.Flags, ECVarFlags::Cheat))
                {
                    return ConsoleCommandResult::Fail(EConsoleResultCode::CheatBlocked,
                        "Command '" + cmdIt->second.CanonicalName + "' is marked Cheat and blocked in Shipping builds.");
                }
                cmdHandler = cmdIt->second.Handler;
            }
        }
        if (isCmd)
        {
            return cmdHandler(args);
        }

        // 2. 등록된 ConsoleVariable 조회 또는 변경
        {
            std::lock_guard lock(m_Mutex);
            if (const auto varIt = m_Variables.find(key); varIt != m_Variables.end())
            {
                if (args.empty())
                {
                    const auto& v = varIt->second;
                    std::string line = v.CanonicalName + " = " + FormatCVarValue(v.CurrentValue) +
                        " (default: " + FormatCVarValue(v.DefaultValue) + ")" + FormatFlagsBadge(v.Flags);
                    if (!v.Description.empty())
                        line += " - " + v.Description;
                    return ConsoleCommandResult::Ok(std::move(line));
                }
                // 인자가 있으면 첫 인자로 값 반영 (문자열 타입은 공백 결합 없이 따옴표 토큰 사용)
                return SetValueFromString(key, args[0]);
            }
        }

        // 3. 미등록 이름 -> 유사 후보 제안
        auto res = ConsoleCommandResult::Fail(EConsoleResultCode::UnknownCommand,
            "Unknown command or CVar: '" + tokens[0] + "'");
        res.Suggestions = CollectSimilarNames(tokens[0], 5);
        if (!res.Suggestions.empty())
        {
            std::string hint = "Did you mean: ";
            for (std::size_t i = 0; i < res.Suggestions.size(); ++i)
            {
                if (i > 0) hint += ", ";
                hint += res.Suggestions[i];
            }
            res.OutputLines.push_back(std::move(hint));
        }
        return res;
    }

    ConsoleCommandResult ConsoleRegistry::ExecuteLine(std::string_view line, bool recordHistory)
    {
        const std::string_view trimmed = TrimAscii(line);
        if (trimmed.empty() || trimmed.starts_with("//") || trimmed.starts_with('#'))
            return { EConsoleResultCode::Empty, {}, {} };

        if (recordHistory)
            RecordHistory(trimmed);

        const auto segments = ParseConsoleCommandSegments(trimmed);
        if (segments.empty())
            return { EConsoleResultCode::Empty, {}, {} };

        ConsoleCommandResult combined;
        combined.Code = EConsoleResultCode::Ok;
        for (const auto& tokens : segments)
        {
            ConsoleCommandResult part = ExecuteTokens(tokens);
            for (auto& outLine : part.OutputLines)
                combined.OutputLines.push_back(std::move(outLine));
            if (!part.Succeeded())
            {
                combined.Code = part.Code;
                combined.Suggestions = std::move(part.Suggestions);
                return combined;
            }
        }
        return combined;
    }

    ConsoleCommandResult ConsoleRegistry::ExecuteFile(const std::filesystem::path& path, bool ignoreMissing)
    {
        return ExecuteFileInternal(path, ignoreMissing, 0);
    }

    ConsoleCommandResult ConsoleRegistry::ExecuteFileInternal(const std::filesystem::path& path, bool ignoreMissing, int depth)
    {
        constexpr int kMaxExecDepth = 8;
        if (depth > kMaxExecDepth)
        {
            return ConsoleCommandResult::Fail(EConsoleResultCode::ExecutionFailed,
                "Exceeded maximum nested exec depth (" + std::to_string(kMaxExecDepth) + ").");
        }

        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec)
        {
            if (ignoreMissing)
                return { EConsoleResultCode::Empty, {}, {} };
            return ConsoleCommandResult::Fail(EConsoleResultCode::FileNotFound,
                "Config file not found: " + path.string());
        }

        std::ifstream input(path, std::ios::binary);
        if (!input.is_open())
        {
            return ConsoleCommandResult::Fail(EConsoleResultCode::FileNotFound,
                "Could not open config file: " + path.string());
        }

        ConsoleCommandResult combined;
        combined.Code = EConsoleResultCode::Ok;

        std::string line;
        bool firstLine = true;
        int lineNumber = 0;
        while (std::getline(input, line))
        {
            ++lineNumber;
            if (firstLine)
            {
                firstLine = false;
                if (line.size() >= 3 &&
                    static_cast<unsigned char>(line[0]) == 0xEF &&
                    static_cast<unsigned char>(line[1]) == 0xBB &&
                    static_cast<unsigned char>(line[2]) == 0xBF)
                {
                    line.erase(0, 3);
                }
            }

            if (!line.empty() && line.back() == '\r')
                line.pop_back();

            const auto segments = ParseConsoleCommandSegments(line);
            for (const auto& tokens : segments)
            {
                // 중첩 exec의 depth 추적을 유지하기 위해 exec 명령을 직접 분기
                ConsoleCommandResult part;
                if (tokens.size() >= 2 && ToLowerAscii(tokens[0]) == "exec")
                {
                    const auto u8 = std::u8string(reinterpret_cast<const char8_t*>(tokens[1].data()), tokens[1].size());
                    part = ExecuteFileInternal(std::filesystem::path(u8), false, depth + 1);
                }
                else
                {
                    part = ExecuteTokens(tokens);
                }

                for (auto& outLine : part.OutputLines)
                    combined.OutputLines.push_back(std::move(outLine));

                if (!part.Succeeded() && combined.Code == EConsoleResultCode::Ok)
                {
                    combined.Code = part.Code;
                    combined.OutputLines.push_back("  (at line " + std::to_string(lineNumber) + ")");
                }
            }
        }
        return combined;
    }

    std::vector<ConsoleCompletionItem> ConsoleRegistry::GetCompletions(
        std::string_view query, std::size_t maxResults) const
    {
        if (maxResults == 0)
            return {};

        const std::string queryLower = ToLowerAscii(TrimAscii(query));
        struct RankedItem
        {
            int Rank = 0;
            ConsoleCompletionItem Item;
        };

        std::vector<RankedItem> ranked;
        {
            std::lock_guard lock(m_Mutex);
            ranked.reserve(m_Variables.size() + m_Commands.size());

            for (const auto& [key, var] : m_Variables)
            {
                const int rank = ComputeMatchRank(key, queryLower);
                if (rank < 0)
                    continue;
                ConsoleCompletionItem item;
                item.Name = var.CanonicalName;
                item.Summary = FormatCVarValue(var.CurrentValue);
                item.Description = var.Description;
                item.IsVariable = true;
                item.IsReadOnly = HasCVarFlag(var.Flags, ECVarFlags::ReadOnly);
                item.IsCheat = HasCVarFlag(var.Flags, ECVarFlags::Cheat);
                ranked.push_back({ rank, std::move(item) });
            }

            for (const auto& [key, cmd] : m_Commands)
            {
                const int rank = ComputeMatchRank(key, queryLower);
                if (rank < 0)
                    continue;
                ConsoleCompletionItem item;
                item.Name = cmd.CanonicalName;
                item.Summary = cmd.Usage;
                item.Description = cmd.Description;
                item.IsVariable = false;
                item.IsReadOnly = false;
                item.IsCheat = HasCVarFlag(cmd.Flags, ECVarFlags::Cheat);
                ranked.push_back({ rank, std::move(item) });
            }
        }

        std::sort(ranked.begin(), ranked.end(), [](const RankedItem& a, const RankedItem& b)
        {
            if (a.Rank != b.Rank)
                return a.Rank < b.Rank;
            return a.Item.Name < b.Item.Name;
        });

        const std::size_t count = std::min(maxResults, ranked.size());
        std::vector<ConsoleCompletionItem> out;
        out.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
            out.push_back(std::move(ranked[i].Item));
        return out;
    }

    std::vector<std::string> ConsoleRegistry::CollectSimilarNames(std::string_view query, std::size_t maxCount) const
    {
        const auto items = GetCompletions(query, maxCount);
        std::vector<std::string> names;
        names.reserve(items.size());
        for (const auto& item : items)
            names.push_back(item.Name);

        // 부분 문자열 일치가 없으면 접두사(점 앞 그룹)로 재검색
        if (names.empty())
        {
            const auto dotPos = query.find('.');
            if (dotPos != std::string_view::npos && dotPos > 0)
            {
                const auto groupItems = GetCompletions(query.substr(0, dotPos + 1), maxCount);
                for (const auto& item : groupItems)
                    names.push_back(item.Name);
            }
        }
        return names;
    }

    void ConsoleRegistry::RecordHistory(std::string_view line)
    {
        std::lock_guard lock(m_Mutex);
        if (!m_History.empty() && m_History.back() == line)
            return; // 직전과 동일한 명령 연속 중복 억제
        m_History.emplace_back(line);
        while (m_History.size() > MaxHistoryEntries)
            m_History.pop_front();
    }

    std::vector<std::string> ConsoleRegistry::GetHistory() const
    {
        std::lock_guard lock(m_Mutex);
        return { m_History.begin(), m_History.end() };
    }

    void ConsoleRegistry::ClearHistory()
    {
        std::lock_guard lock(m_Mutex);
        m_History.clear();
    }

    void ConsoleRegistry::SetClearHandler(std::function<void()> handler)
    {
        std::lock_guard lock(m_Mutex);
        m_ClearHandler = std::move(handler);
    }

    void ConsoleRegistry::SetShippingModeForTesting(bool shipping)
    {
        std::lock_guard lock(m_Mutex);
        m_ShippingMode = shipping;
    }

    std::vector<ConsoleVariableSnapshot> ConsoleRegistry::ListVariables(std::string_view prefix,
        std::string_view contains, std::size_t maxResults, std::size_t* outTotalMatched) const
    {
        const std::string prefixLower = ToLowerAscii(TrimAscii(prefix));
        const std::string containsLower = ToLowerAscii(TrimAscii(contains));

        std::vector<ConsoleVariableSnapshot> matched;
        {
            std::lock_guard lock(m_Mutex);
            matched.reserve(m_Variables.size());
            for (const auto& [key, var] : m_Variables)
            {
                if (!prefixLower.empty() && !key.starts_with(prefixLower))
                    continue;
                if (!containsLower.empty() && key.find(containsLower) == std::string::npos &&
                    ToLowerAscii(var.Description).find(containsLower) == std::string::npos)
                {
                    continue;
                }

                ConsoleVariableSnapshot snap;
                snap.Name = var.CanonicalName;
                snap.Type = GetCVarValueTypeName(var.CurrentValue);
                snap.Value = FormatCVarValue(var.CurrentValue);
                snap.DefaultValue = FormatCVarValue(var.DefaultValue);
                snap.Description = var.Description;
                snap.Flags = var.Flags;
                snap.MinValue = var.MinValue;
                snap.MaxValue = var.MaxValue;
                matched.push_back(std::move(snap));
            }
        }

        std::sort(matched.begin(), matched.end(), [](const ConsoleVariableSnapshot& a, const ConsoleVariableSnapshot& b)
        {
            return a.Name < b.Name;
        });

        if (outTotalMatched != nullptr)
            *outTotalMatched = matched.size();
        if (matched.size() > maxResults)
            matched.resize(maxResults);
        return matched;
    }

    bool ConsoleRegistry::IsShippingMode() const noexcept
    {
        std::lock_guard lock(m_Mutex);
        return m_ShippingMode;
    }
}
