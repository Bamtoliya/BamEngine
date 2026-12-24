#include "EditorBridgeCommandRegistry.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace Editor
{
    namespace
    {
        struct CommandRecord
        {
            BridgeCommandHandle Handle = InvalidBridgeCommandHandle;
            EditorBridgeCommandDescriptor Descriptor;
        };

        struct CommandSlot
        {
            CommandRecord Active;
            std::optional<CommandRecord> PreviousGeneration;
        };

        struct BridgeCommandStorage
        {
            std::mutex Mutex;
            BridgeCommandHandle NextHandle = 1;
            std::atomic<std::uint64_t> CatalogRevision{ 1 };
            std::unordered_map<std::string, CommandSlot> Slots;
        };

        BridgeCommandStorage& GetBridgeCommandStorage()
        {
            static BridgeCommandStorage s_Storage;
            return s_Storage;
        }

        std::string ToLowerAsciiCopy(std::string_view text)
        {
            std::string out;
            out.reserve(text.size());
            for (const char ch : text)
                out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            return out;
        }

        bool StartsWithIgnoreCase(std::string_view text, std::string_view prefix) noexcept
        {
            if (text.size() < prefix.size())
                return false;
            for (std::size_t i = 0; i < prefix.size(); ++i)
            {
                const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(text[i])));
                const char b = static_cast<char>(std::tolower(static_cast<unsigned char>(prefix[i])));
                if (a != b)
                    return false;
            }
            return true;
        }

        bool IsValidMethodIdentifier(std::string_view method) noexcept
        {
            if (method.size() < 3 || method.front() == '.' || method.back() == '.')
                return false;

            bool hasDot = false;
            bool prevDot = false;
            for (const char ch : method)
            {
                if (ch == '.')
                {
                    if (prevDot)
                        return false;
                    hasDot = true;
                    prevDot = true;
                    continue;
                }
                prevDot = false;
                const unsigned char uch = static_cast<unsigned char>(ch);
                const bool validChar = std::isalnum(uch) != 0 || ch == '_' || ch == '-';
                if (!validChar)
                    return false;
            }
            return hasDot;
        }
    }

    bool EditorBridgeCommandRegistry::IsReservedCoreMethod(std::string_view method) noexcept
    {
        static constexpr std::string_view kCorePrefixes[] = {
            "bridge.", "editor.", "scene.", "viewport.", "pie.",
            "assets.", "schema.", "shader.", "terrain.", "telemetry.", "prefab."
        };
        for (const auto prefix : kCorePrefixes)
        {
            if (StartsWithIgnoreCase(method, prefix))
                return true;
        }
        return false;
    }

    bool EditorBridgeCommandRegistry::IsReservedBuiltinDomainMethod(std::string_view method) noexcept
    {
        static constexpr std::string_view kBuiltinPrefixes[] = {
            "timeline.", "avatar.", "gameplay.", "vfx.", "particle.", "animator."
        };
        for (const auto prefix : kBuiltinPrefixes)
        {
            if (StartsWithIgnoreCase(method, prefix))
                return true;
        }
        return false;
    }

    std::string EditorBridgeCommandRegistry::ToMcpToolName(std::string_view method)
    {
        std::string out;
        out.reserve(method.size());
        bool prevUnderscore = false;
        for (const char ch : method)
        {
            const unsigned char uch = static_cast<unsigned char>(ch);
            if (std::isalnum(uch) != 0)
            {
                out.push_back(static_cast<char>(std::tolower(uch)));
                prevUnderscore = false;
            }
            else if (!prevUnderscore && !out.empty())
            {
                out.push_back('_');
                prevUnderscore = true;
            }
        }
        while (!out.empty() && out.back() == '_')
            out.pop_back();
        return out;
    }

    BridgeCommandHandle EditorBridgeCommandRegistry::Register(EditorBridgeCommandDescriptor descriptor)
    {
        if (!IsValidMethodIdentifier(descriptor.Method) || !descriptor.Handler)
            return InvalidBridgeCommandHandle;
        if (!BridgeJson::ValidateInputSchemaJson(descriptor.InputSchemaJson))
            return InvalidBridgeCommandHandle;

        if (descriptor.Origin == EBridgeCommandOrigin::Core)
        {
            if (!descriptor.OwnerPluginId.empty())
                return InvalidBridgeCommandHandle;
        }
        else
        {
            if (descriptor.OwnerPluginId.empty())
                return InvalidBridgeCommandHandle;
            if (IsReservedCoreMethod(descriptor.Method))
                return InvalidBridgeCommandHandle;
            if (descriptor.Origin == EBridgeCommandOrigin::CustomPlugin && IsReservedBuiltinDomainMethod(descriptor.Method))
                return InvalidBridgeCommandHandle;
        }

        const std::string key = ToLowerAsciiCopy(descriptor.Method);
        auto& storage = GetBridgeCommandStorage();
        std::lock_guard<std::mutex> lock(storage.Mutex);

        const auto existing = storage.Slots.find(key);
        if (existing != storage.Slots.end())
        {
            // 코어 명령 중복 등록 및 서로 다른 플러그인 간 이름 충돌은 거부한다.
            if (descriptor.OwnerPluginId.empty() || existing->second.Active.Descriptor.OwnerPluginId != descriptor.OwnerPluginId)
                return InvalidBridgeCommandHandle;

            // 동일 플러그인의 핫리로드 재등록: 이전 세대를 1단 백업에 보관하고 새 세대로 교체한다.
            const BridgeCommandHandle handle = storage.NextHandle++;
            existing->second.PreviousGeneration = std::move(existing->second.Active);
            existing->second.Active = CommandRecord{ handle, std::move(descriptor) };
            storage.CatalogRevision.fetch_add(1, std::memory_order_relaxed);
            return handle;
        }

        const BridgeCommandHandle handle = storage.NextHandle++;
        CommandSlot slot;
        slot.Active = CommandRecord{ handle, std::move(descriptor) };
        storage.Slots.emplace(key, std::move(slot));
        storage.CatalogRevision.fetch_add(1, std::memory_order_relaxed);
        return handle;
    }

    bool EditorBridgeCommandRegistry::Unregister(BridgeCommandHandle handle)
    {
        if (handle == InvalidBridgeCommandHandle)
            return false;

        auto& storage = GetBridgeCommandStorage();
        std::lock_guard<std::mutex> lock(storage.Mutex);

        for (auto it = storage.Slots.begin(); it != storage.Slots.end(); ++it)
        {
            auto& slot = it->second;
            if (slot.PreviousGeneration && slot.PreviousGeneration->Handle == handle)
            {
                // 새 세대 등록이 성공한 뒤 구세대 DLL의 Shutdown이 호출된 정상 핫리로드 경로.
                slot.PreviousGeneration.reset();
                return true;
            }

            if (slot.Active.Handle == handle)
            {
                if (slot.PreviousGeneration)
                {
                    // 새 세대 후보가 Startup 중 실패해 롤백되는 경로: 직전 세대를 다시 활성화한다.
                    slot.Active = std::move(*slot.PreviousGeneration);
                    slot.PreviousGeneration.reset();
                }
                else
                {
                    storage.Slots.erase(it);
                }
                storage.CatalogRevision.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
        }
        return false;
    }

    void EditorBridgeCommandRegistry::UnregisterAllByOwner(std::string_view ownerPluginId)
    {
        if (ownerPluginId.empty())
            return;

        auto& storage = GetBridgeCommandStorage();
        std::lock_guard<std::mutex> lock(storage.Mutex);

        bool changed = false;
        for (auto it = storage.Slots.begin(); it != storage.Slots.end();)
        {
            auto& slot = it->second;
            if (slot.PreviousGeneration && slot.PreviousGeneration->Descriptor.OwnerPluginId == ownerPluginId)
                slot.PreviousGeneration.reset();

            if (slot.Active.Descriptor.OwnerPluginId == ownerPluginId)
            {
                it = storage.Slots.erase(it);
                changed = true;
            }
            else
            {
                ++it;
            }
        }

        if (changed)
            storage.CatalogRevision.fetch_add(1, std::memory_order_relaxed);
    }

    std::vector<EditorBridgeCommandDescriptor> EditorBridgeCommandRegistry::GetSnapshot(
        const std::function<bool(std::string_view ownerPluginId)>& isPluginEnabled,
        bool includeDisabled)
    {
        auto& storage = GetBridgeCommandStorage();
        std::vector<CommandRecord> records;
        {
            std::lock_guard<std::mutex> lock(storage.Mutex);
            records.reserve(storage.Slots.size());
            for (const auto& [_, slot] : storage.Slots)
                records.push_back(slot.Active);
        }

        std::sort(records.begin(), records.end(), [](const CommandRecord& a, const CommandRecord& b)
        {
            if (a.Descriptor.Method != b.Descriptor.Method)
                return a.Descriptor.Method < b.Descriptor.Method;
            return a.Handle < b.Handle;
        });

        std::vector<EditorBridgeCommandDescriptor> result;
        result.reserve(records.size());
        for (auto& rec : records)
        {
            if (!includeDisabled && !rec.Descriptor.OwnerPluginId.empty() && isPluginEnabled &&
                !isPluginEnabled(rec.Descriptor.OwnerPluginId))
            {
                continue;
            }
            result.push_back(std::move(rec.Descriptor));
        }
        return result;
    }

    bool EditorBridgeCommandRegistry::TryDispatch(
        std::string_view method,
        const BridgeJsonObject& params,
        const std::filesystem::path& projectRoot,
        const std::function<bool(std::string_view ownerPluginId)>& isPluginEnabled,
        BridgeRpcResponse& outResponse)
    {
        if (method.empty())
            return false;

        const std::string key = ToLowerAsciiCopy(method);
        EditorBridgeCommandDescriptor descriptor;
        {
            auto& storage = GetBridgeCommandStorage();
            std::lock_guard<std::mutex> lock(storage.Mutex);
            const auto it = storage.Slots.find(key);
            if (it == storage.Slots.end())
                return false;
            descriptor = it->second.Active.Descriptor;
        }

        if (!descriptor.OwnerPluginId.empty() && isPluginEnabled && !isPluginEnabled(descriptor.OwnerPluginId))
        {
            BridgeJsonObject extra;
            extra["ownerPluginId"] = BridgeJson::String(descriptor.OwnerPluginId);
            extra["method"] = BridgeJson::String(descriptor.Method);
            outResponse = BridgeRpcResponse::Fail(
                "PLUGIN_DISABLED",
                "Command '" + descriptor.Method + "' belongs to disabled plugin '" + descriptor.OwnerPluginId + "'.",
                -32000,
                std::move(extra));
            return true;
        }

        const EditorBridgeCommandContext ctx{ projectRoot, descriptor.Method, descriptor.OwnerPluginId };
        outResponse = descriptor.Handler(ctx, params);
        return true;
    }

    std::uint64_t EditorBridgeCommandRegistry::GetCatalogRevision() noexcept
    {
        return GetBridgeCommandStorage().CatalogRevision.load(std::memory_order_relaxed);
    }

    void EditorBridgeCommandRegistry::BumpCatalogRevision() noexcept
    {
        GetBridgeCommandStorage().CatalogRevision.fetch_add(1, std::memory_order_relaxed);
    }

    ScopedEditorBridgeCommandRegistrar::ScopedEditorBridgeCommandRegistrar(EditorBridgeCommandDescriptor descriptor)
        : m_Handle(EditorBridgeCommandRegistry::Register(std::move(descriptor)))
    {
    }

    ScopedEditorBridgeCommandRegistrar::~ScopedEditorBridgeCommandRegistrar()
    {
        if (m_Handle != InvalidBridgeCommandHandle)
            EditorBridgeCommandRegistry::Unregister(m_Handle);
    }
}
