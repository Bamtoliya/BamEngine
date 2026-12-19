#include "LuaScript.h"
#include "LuaScriptSettings.h"
#include "Logger.h"
#include <archive/JsonArchive.h>
#include <utility>

bool Engine::LuaScriptValues::Read(const std::string& json)
{
    if (json.empty())
    {
        *this = {};
        return true;
    }
    archive::JsonArchive reader;
    LuaScriptValues loaded;
    if (!reader.Parse(json) || !reader.ReadMap("Numbers", loaded.numbers) || !reader.ReadMap("Entities", loaded.entities))
        return false;
    *this = std::move(loaded);
    return true;
}

bool Engine::LuaScriptValues::Write(std::string& json) const
{
    archive::JsonArchive writer;
    return writer.WriteMap("Numbers", numbers) && writer.WriteMap("Entities", entities) && writer.ToJson(json);
}

#if defined(BAMENGINE_HAS_LUA)
#include "NativeScriptComponent.h"
#include "PakArchive.h"
#include "Scene.h"
#include "Entity.h"
#include "Unicode.h"
#include "Functions.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string_view>
extern "C"
{
#include <lua.h>
#include <lauxlib.h>
}

namespace
{
    using LuaState = std::unique_ptr<lua_State, decltype(&lua_close)>;

    bool CallLua(lua_State* state, int arguments)
    {
        lua_sethook(state, [](lua_State* active, lua_Debug*) { luaL_error(active, "Lua instruction limit exceeded"); },
            LUA_MASKCOUNT, 100000);
        const int result = lua_pcall(state, arguments, 0, 0);
        lua_sethook(state, nullptr, 0, 0);
        return result == LUA_OK;
    }

    LuaState LoadLuaScript(const std::string& uri, bool inspect)
    {
        const std::filesystem::path path(Engine::Unicode::Utf8ToWide(uri));
        std::vector<uint8_t> bytes;
        if (!uri.starts_with("Project://") || Engine::ToLowerWStr(path.extension().wstring()) != L".lua" ||
            Engine::PakMountManager::Get().ReadBytesWithFallback(path, bytes) != Engine::EResult::Success)
        {
            if (!inspect) BAM_LOG(Error, "Engine", "LuaScript", "Could not read Lua asset {}", uri);
            return { nullptr, lua_close };
        }

        LuaState state(luaL_newstate(), lua_close);
        if (!state) return state;
        if (inspect)
            lua_pushcfunction(state.get(), [](lua_State*) -> int { return 0; });
        else
            lua_pushcfunction(state.get(), [](lua_State* active) -> int
            {
                const auto* message = luaL_checkstring(active, 1);
                BAM_LOG(Info, "Engine", "LuaScript", "{}", message);
                return 0;
            });
        lua_setglobal(state.get(), "Log");
        const char* source = bytes.empty() ? "" : reinterpret_cast<const char*>(bytes.data());
        if (luaL_loadbufferx(state.get(), source, bytes.size(), uri.c_str(), "t") == LUA_OK && CallLua(state.get(), 0))
            return state;
        if (!inspect)
        {
            const auto* error = lua_tostring(state.get(), -1);
            BAM_LOG(Error, "Engine", "LuaScript", "{}: {}", uri, error ? error : "Unknown Lua error");
        }
        return { nullptr, lua_close };
    }

    bool CollectLuaFields(lua_State* state, std::vector<Engine::LuaScriptField>& outFields)
    {
        using Field = Engine::LuaScriptField;
        const int top = lua_gettop(state);
        const int fieldsType = lua_getglobal(state, "Fields");
        if (fieldsType != LUA_TTABLE)
        {
            lua_settop(state, top);
            return fieldsType == LUA_TNIL;
        }

        std::vector<Field> fields;
        lua_pushnil(state);
        while (lua_next(state, -2))
        {
            if (fields.size() == 128 || lua_type(state, -2) != LUA_TSTRING || !lua_istable(state, -1)) break;
            size_t nameLength = 0;
            const char* name = lua_tolstring(state, -2, &nameLength);
            if (nameLength == 0 || nameLength > 128 || std::string_view(name, nameLength).find('\0') != std::string_view::npos)
                break;
            Field field{ std::string(name, nameLength), {}, Field::Kind::Float };
            lua_getfield(state, -1, "label");
            if (lua_type(state, -1) == LUA_TSTRING) field.displayNameKey = lua_tostring(state, -1);
            lua_pop(state, 1);
            lua_getfield(state, -1, "type");
            const auto* typeText = lua_tostring(state, -1);
            const std::string_view type = typeText ? typeText : "";
            if (type == "entity") field.kind = Field::Kind::Entity;
            else if (type != "float") break;
            lua_pop(state, 1);
            if (field.kind == Field::Kind::Float)
            {
                lua_getfield(state, -1, "default");
                const auto number = lua_tonumber(state, -1);
                if ((!lua_isnil(state, -1) && lua_type(state, -1) != LUA_TNUMBER) ||
                    !std::isfinite(number) || std::abs(number) > (std::numeric_limits<float>::max)())
                    break;
                field.defaultValue = static_cast<float>(number);
                lua_pop(state, 1);
            }
            fields.push_back(std::move(field));
            lua_pop(state, 1);
        }
        const bool complete = lua_gettop(state) == top + 1;
        lua_settop(state, top);
        if (!complete) return false;
        std::sort(fields.begin(), fields.end(), [](const Field& a, const Field& b) { return a.name < b.name; });
        outFields = std::move(fields);
        return true;
    }

    class LuaScript final : public Engine::ScriptableEntity
    {
    public:
        explicit LuaScript(const std::string& assetUri) : m_AssetUri(assetUri) {}

        void OnCreate() override
        {
            m_State = LoadLuaScript(m_AssetUri, false);
            if (!m_State) return;
            if (!ApplySettings())
            {
                BAM_LOG(Error, "Engine", "LuaScript", "Could not restore Lua settings for {}", m_AssetUri);
                m_State.reset();
                return;
            }
            if (PushCallback("OnCreate")) Call(0);
        }

        void OnUpdate(float dt) override
        {
            if (!PushCallback("OnUpdate")) return;
            lua_pushnumber(m_State.get(), dt);
            Call(1);
        }

        void OnTriggerEnter(entt::entity other) override { Trigger("OnTriggerEnter", other); }
        void OnTriggerStay(entt::entity other) override { Trigger("OnTriggerStay", other); }
        void OnTriggerExit(entt::entity other) override { Trigger("OnTriggerExit", other); }
        void OnDestroy() override { if (PushCallback("OnDestroy")) Call(0); }

    private:
        bool ApplySettings()
        {
            auto* state = m_State.get();
            std::vector<Engine::LuaScriptField> fields;
            if (!CollectLuaFields(state, fields)) return false;
            Engine::LuaScriptValues values;
            const auto& script = GetScene()->GetRegistry().get<Engine::NativeScriptComponent>(GetEntityHandle());
            const auto saved = script.settingsByType.find(m_AssetUri);
            if (saved != script.settingsByType.end() && !values.Read(saved->second)) return false;

            lua_createtable(state, 0, static_cast<int>(fields.size()));
            for (const auto& field : fields)
            {
                if (field.kind == Engine::LuaScriptField::Kind::Float)
                {
                    const auto value = values.numbers.find(field.name);
                    lua_pushnumber(state, value == values.numbers.end() ? field.defaultValue : value->second);
                }
                else
                {
                    const auto value = values.entities.find(field.name);
                    const Entity target = value == values.entities.end() ? Entity::Null() : GetScene()->FindEntityById(value->second);
                    if (target) lua_pushinteger(state, static_cast<lua_Integer>(entt::to_integral(target.GetEntityHandle())));
                    else lua_pushnil(state);
                }
                lua_setfield(state, -2, field.name.c_str());
            }
            lua_setglobal(state, "Settings");
            return true;
        }

        bool PushCallback(const char* name)
        {
            if (!m_State) return false;
            if (lua_getglobal(m_State.get(), name) == LUA_TFUNCTION) return true;
            lua_pop(m_State.get(), 1);
            return false;
        }

        void Trigger(const char* name, entt::entity other)
        {
            if (!PushCallback(name)) return;
            lua_pushinteger(m_State.get(), static_cast<lua_Integer>(entt::to_integral(other)));
            Call(1);
        }

        bool Call(int arguments)
        {
            if (CallLua(m_State.get(), arguments)) return true;
            ReportError();
            return false;
        }

        void ReportError()
        {
            const char* message = lua_tostring(m_State.get(), -1);
            BAM_LOG(Error, "Engine", "LuaScript", "{}: {}", m_AssetUri, message ? message : "Unknown Lua error");
            m_State.reset();
        }

        std::string m_AssetUri;
        std::unique_ptr<lua_State, decltype(&lua_close)> m_State{ nullptr, lua_close };
    };
}
#endif

bool Engine::ReadLuaScriptFields(const std::string& assetUri, std::vector<LuaScriptField>& fields)
{
    fields.clear();
#if defined(BAMENGINE_HAS_LUA)
    auto state = LoadLuaScript(assetUri, true);
    return state && CollectLuaFields(state.get(), fields);
#else
    return false;
#endif
}

std::shared_ptr<Engine::ScriptableEntity> Engine::CreateLuaScript(const std::string& assetUri)
{
#if defined(BAMENGINE_HAS_LUA)
    return std::make_shared<LuaScript>(assetUri);
#else
    BAM_LOG(Warn, "Engine", "LuaScript", "Lua is unavailable for this build: {}", assetUri);
    return std::make_shared<ScriptableEntity>();
#endif
}
