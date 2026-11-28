#pragma once

#include "Engine_API.h"
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace Engine
{
    struct LuaScriptField
    {
        enum class Kind { Float, Entity };
        std::string name;
        std::string displayNameKey;
        Kind kind;
        float defaultValue = 0.0f;
    };

    struct LuaScriptValues
    {
        std::unordered_map<std::string, float> numbers;
        std::unordered_map<std::string, std::uint64_t> entities;

        ENGINE_API bool Read(const std::string& json);
        ENGINE_API bool Write(std::string& json) const;
    };

    ENGINE_API bool ReadLuaScriptFields(const std::string& assetUri, std::vector<LuaScriptField>& fields);
    ENGINE_API bool ReadCSharpScriptFields(const std::string& assetUri, std::vector<LuaScriptField>& fields);
}
