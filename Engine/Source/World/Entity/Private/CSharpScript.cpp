#include "CSharpScript.h"
#include "Logger.h"
#include "LuaScriptSettings.h"

#if defined(BAMENGINE_HAS_DOTNET)
#include "PlatformPath.h"
#include "Functions.h"
#include "NativeScriptComponent.h"
#include "Scene.h"
#include "Entity.h"
#include <cmath>
#include <filesystem>
#include <iterator>
#include <type_traits>
#include <Windows.h>
#include <coreclr_delegates.h>
#include <hostfxr.h>
#include <nethost.h>

namespace
{
    using DynamicLibrary = std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)>;
    using ManagedLog = void (__cdecl*)(const char*);
    using ManagedDispatch = int (__cdecl*)(int, void**, float, uint32_t, ManagedLog);
    using AddManagedField = int (__cdecl*)(void*, const char*, const char*, int, float);
    using DescribeManaged = int (__cdecl*)(void*, AddManagedField);
    using ReadManagedValue = double (__cdecl*)(void*, const char*, int, double);
    using CreateManaged = int (__cdecl*)(void**, void*, ReadManagedValue, ManagedLog);
    enum class ManagedScriptEvent { Create, Update, TriggerEnter, TriggerStay, TriggerExit, Destroy };

    HMODULE FindHostFxr()
    {
        static const int engineAddress = 0;
        HMODULE engineModule = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&engineAddress), &engineModule))
            return nullptr;

        std::wstring enginePath(32768, L'\0');
        const auto length = GetModuleFileNameW(engineModule, enginePath.data(), static_cast<DWORD>(enginePath.size()));
        if (!length || length >= enginePath.size()) return nullptr;
        enginePath.resize(length);

        const auto nethostPath = std::filesystem::path(enginePath).parent_path() / L"nethost.dll";
        const auto flags = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
        DynamicLibrary nethost(LoadLibraryExW(nethostPath.c_str(), nullptr, flags), FreeLibrary);
        if (!nethost) return nullptr;
        const auto getPath = reinterpret_cast<decltype(&get_hostfxr_path)>(GetProcAddress(nethost.get(), "get_hostfxr_path"));
        if (!getPath) return nullptr;

        wchar_t hostPath[32768]{};
        size_t size = std::size(hostPath);
        if (getPath(hostPath, &size, nullptr) != 0) return nullptr;
        return LoadLibraryExW(hostPath, nullptr, flags);
    }

    std::filesystem::path ResolveManagedAssembly(const std::string& uri)
    {
        if (!uri.starts_with("Project://")) return {};
        const auto path = Engine::PlatformPath::ResolveUri(uri);
        return path.is_absolute() && Engine::ToLowerWStr(path.extension().wstring()) == L".dll" ?
            path : std::filesystem::path{};
    }

    void* LoadManagedEntry(const std::filesystem::path& assembly, const wchar_t* method, bool required)
    {
        if (assembly.empty()) return nullptr;
        static const DynamicLibrary host(FindHostFxr(), FreeLibrary);
        if (!host) return nullptr;
        const auto initialize = reinterpret_cast<hostfxr_initialize_for_runtime_config_fn>(
            GetProcAddress(host.get(), "hostfxr_initialize_for_runtime_config"));
        const auto getDelegate = reinterpret_cast<hostfxr_get_runtime_delegate_fn>(
            GetProcAddress(host.get(), "hostfxr_get_runtime_delegate"));
        const auto close = reinterpret_cast<hostfxr_close_fn>(GetProcAddress(host.get(), "hostfxr_close"));
        if (!initialize || !getDelegate || !close) return nullptr;

        auto config = assembly;
        config.replace_extension(L".runtimeconfig.json");
        hostfxr_handle context = nullptr;
        const int initialized = initialize(config.c_str(), nullptr, &context);
        void* load = nullptr;
        const bool ready = initialized >= 0 && context &&
            getDelegate(context, hdt_load_assembly_and_get_function_pointer, &load) >= 0 && load;
        if (context) close(context);
        if (!ready)
        {
            BAM_LOG(Error, "Engine", "CSharp", "Could not initialize .NET (hostfxr result={})", initialized);
            return nullptr;
        }

        const auto entryType = L"BamEngine.Managed.ScriptEntry, " + assembly.stem().wstring();
        void* dispatch = nullptr;
        const auto loadAssembly = reinterpret_cast<load_assembly_and_get_function_pointer_fn>(load);
        const int loaded = loadAssembly(assembly.c_str(), entryType.c_str(), method,
            UNMANAGEDCALLERSONLY_METHOD, nullptr, &dispatch);
        if (loaded != 0)
        {
            if (required) BAM_LOG(Error, "Engine", "CSharp", "Could not bind managed entry point (result={})", loaded);
            return nullptr;
        }
        return dispatch;
    }

    struct ManagedSettings
    {
        Engine::Scene& scene;
        Engine::LuaScriptValues values;
    };

    double __cdecl ReadManagedSetting(void* context, const char* name, int kind, double fallback)
    {
        try
        {
            const auto& settings = *static_cast<ManagedSettings*>(context);
            if (kind == 0)
            {
                const auto found = settings.values.numbers.find(name);
                return found == settings.values.numbers.end() ? fallback : found->second;
            }
            const auto found = settings.values.entities.find(name);
            const Entity entity = found == settings.values.entities.end() ? Entity::Null() : settings.scene.FindEntityById(found->second);
            return entity ? static_cast<double>(entt::to_integral(entity.GetEntityHandle())) : fallback;
        }
        catch (...)
        {
            return fallback;
        }
    }

    class CSharpScript final : public Engine::ScriptableEntity
    {
    public:
        explicit CSharpScript(const std::string& assetUri) : m_AssetUri(assetUri) {}

        void OnCreate() override
        {
            const auto path = ResolveManagedAssembly(m_AssetUri);
            m_Dispatch = reinterpret_cast<ManagedDispatch>(LoadManagedEntry(path, L"Dispatch", true));
            if (!m_Dispatch)
            {
                BAM_LOG(Error, "Engine", "CSharp", "Could not load C# script {}", m_AssetUri);
                return;
            }
            const auto create = reinterpret_cast<CreateManaged>(LoadManagedEntry(path, L"CreateWithSettings", false));
            if (!create)
            {
                Invoke(ManagedScriptEvent::Create);
                return;
            }
            ManagedSettings settings{ *GetScene(), {} };
            const auto& script = settings.scene.GetRegistry().get<Engine::NativeScriptComponent>(GetEntityHandle());
            const auto saved = script.settingsByType.find(m_AssetUri);
            if ((saved != script.settingsByType.end() && !settings.values.Read(saved->second)) ||
                create(&m_Instance, &settings, &ReadManagedSetting, &Log) != 0)
            {
                m_Failed = true;
                BAM_LOG(Error, "Engine", "CSharp", "Could not apply C# script settings: {}", m_AssetUri);
            }
        }

        void OnUpdate(float dt) override { Invoke(ManagedScriptEvent::Update, dt); }
        void OnTriggerEnter(entt::entity other) override { Invoke(ManagedScriptEvent::TriggerEnter, 0.0f, other); }
        void OnTriggerStay(entt::entity other) override { Invoke(ManagedScriptEvent::TriggerStay, 0.0f, other); }
        void OnTriggerExit(entt::entity other) override { Invoke(ManagedScriptEvent::TriggerExit, 0.0f, other); }
        void OnDestroy() override { if (m_Instance) Invoke(ManagedScriptEvent::Destroy); }

    private:
        static void __cdecl Log(const char* message)
        {
            if (message) BAM_LOG(Info, "Engine", "CSharp", "{}", message);
        }

        void Invoke(ManagedScriptEvent event, float dt = 0.0f, entt::entity other = entt::null)
        {
            if (!m_Dispatch || (m_Failed && event != ManagedScriptEvent::Destroy)) return;
            if (m_Dispatch(static_cast<int>(event), &m_Instance, dt, entt::to_integral(other), &Log) != 0)
            {
                m_Failed = true;
                BAM_LOG(Error, "Engine", "CSharp", "C# script callback failed: {}", m_AssetUri);
            }
        }

        std::string m_AssetUri;
        ManagedDispatch m_Dispatch = nullptr;
        void* m_Instance = nullptr;
        bool m_Failed = false;
    };
}
#endif

bool Engine::ReadCSharpScriptFields(const std::string& assetUri, std::vector<LuaScriptField>& fields)
{
    fields.clear();
#if defined(BAMENGINE_HAS_DOTNET)
    const auto describe = reinterpret_cast<DescribeManaged>(LoadManagedEntry(ResolveManagedAssembly(assetUri), L"Describe", false));
    if (!describe) return false;
    const auto add = [](void* context, const char* name, const char* label, int kind, float defaultValue) -> int
    {
        try
        {
            auto& values = *static_cast<std::vector<LuaScriptField>*>(context);
            if (!name || !*name || !label || (kind != 0 && kind != 1) || !std::isfinite(defaultValue) ||
                values.size() >= 128) return -1;
            values.push_back({ name, label, kind == 0 ? LuaScriptField::Kind::Float : LuaScriptField::Kind::Entity, defaultValue });
            return 0;
        }
        catch (...)
        {
            return -1;
        }
    };
    return describe(&fields, add) == 0;
#else
    return false;
#endif
}

std::shared_ptr<Engine::ScriptableEntity> Engine::CreateCSharpScript(const std::string& assetUri)
{
#if defined(BAMENGINE_HAS_DOTNET)
    return std::make_shared<CSharpScript>(assetUri);
#else
    BAM_LOG(Warn, "Engine", "CSharp", "This build has no .NET host support: {}", assetUri);
    return std::make_shared<ScriptableEntity>();
#endif
}
