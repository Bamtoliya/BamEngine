#pragma once

#include <archive/ArchiveValue.h>
#include <glaze/json.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace bamtool
{
    using JsonValue = archive::detail::ArchiveValue;
    using JsonObject = JsonValue::object_t;
    using JsonArray = JsonValue::array_t;

    inline JsonValue MakeString(std::string value)
    {
        JsonValue out;
        out.data = std::move(value);
        return out;
    }

    inline JsonValue MakeBool(bool value)
    {
        JsonValue out;
        out.data = value;
        return out;
    }

    inline JsonValue MakeInt(std::int64_t value)
    {
        JsonValue out;
        out.data = value;
        return out;
    }

    inline JsonValue MakeUint(std::uint64_t value)
    {
        JsonValue out;
        out.data = value;
        return out;
    }

    inline JsonValue MakeObject(JsonObject object = {})
    {
        JsonValue out;
        out.data = std::move(object);
        return out;
    }

    inline JsonValue MakeArray(JsonArray array = {})
    {
        JsonValue out;
        out.data = std::move(array);
        return out;
    }

    inline const JsonValue* FindField(const JsonObject& object, std::string_view key)
    {
        const auto iter = object.find(key);
        return iter != object.end() ? &iter->second : nullptr;
    }

    inline std::optional<std::string> TryGetString(const JsonObject& object, std::string_view key)
    {
        const JsonValue* value = FindField(object, key);
        if (!value) return std::nullopt;
        if (const auto* str = value->get_if<std::string>()) return *str;
        return std::nullopt;
    }

    inline std::optional<bool> TryGetBool(const JsonObject& object, std::string_view key)
    {
        const JsonValue* value = FindField(object, key);
        if (!value) return std::nullopt;
        if (const auto* flag = value->get_if<bool>()) return *flag;
        return std::nullopt;
    }

    inline std::optional<std::uint64_t> TryGetUint64(const JsonObject& object, std::string_view key)
    {
        const JsonValue* value = FindField(object, key);
        if (!value) return std::nullopt;
        if (const auto* u = value->get_if<std::uint64_t>()) return *u;
        if (const auto* i = value->get_if<std::int64_t>(); i && *i >= 0) return static_cast<std::uint64_t>(*i);
        if (const auto* d = value->get_if<double>(); d && *d >= 0.0 &&
            *d <= static_cast<double>(std::numeric_limits<std::uint64_t>::max()))
        {
            const auto candidate = static_cast<std::uint64_t>(*d);
            if (static_cast<double>(candidate) == *d) return candidate;
        }
        return std::nullopt;
    }

    inline bool ParseJson(std::string_view text, JsonValue& outValue)
    {
        constexpr std::string_view utf8Bom{ "\xEF\xBB\xBF", 3 };
        if (text.starts_with(utf8Bom)) text.remove_prefix(utf8Bom.size());

        std::string copy(text);
        if (glz::validate_json(copy)) return false;

        JsonValue parsed;
        if (glz::read_json(parsed, copy)) return false;
        outValue = std::move(parsed);
        return true;
    }

    inline std::string DumpJson(const JsonValue& value, bool pretty = true)
    {
        std::string encoded;
        if (pretty)
        {
            constexpr auto options = glz::opts{ .prettify = true, .indentation_width = 2 };
            if (glz::write<options>(value, encoded)) return "{}";
        }
        else
        {
            if (glz::write_json(value, encoded)) return "{}";
        }
        return encoded;
    }
}
