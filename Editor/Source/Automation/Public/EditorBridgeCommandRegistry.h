#pragma once

#include "EditorBridgeProtocol.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Editor
{
    using BridgeCommandHandle = std::uint64_t;
    inline constexpr BridgeCommandHandle InvalidBridgeCommandHandle = 0;

    enum class EBridgeCommandOrigin : std::uint8_t
    {
        Core = 0,
        BuiltinPlugin = 1,
        CustomPlugin = 2
    };

    struct EditorBridgeCommandContext
    {
        const std::filesystem::path& ProjectRoot;
        std::string_view Method;
        std::string_view OwnerPluginId;
    };

    using EditorBridgeCommandHandler = std::function<BridgeRpcResponse(
        const EditorBridgeCommandContext& context,
        const BridgeJsonObject& params)>;

    struct EditorBridgeCommandDescriptor
    {
        std::string Method;
        std::string Summary;
        std::string InputSchemaJson;
        std::string OwnerPluginId;
        std::wstring TargetPanelId;
        EBridgeCommandOrigin Origin = EBridgeCommandOrigin::Core;
        bool ReadOnly = false;
        bool SupportsUndo = false;
        EditorBridgeCommandHandler Handler;
    };

    // 에디터 내장 패널과 멀티모듈·외부 DLL 플러그인이 자신의 조작 명령을 동적으로 등록하는 세대 안전 레지스트리.
    class EditorBridgeCommandRegistry
    {
    public:
        static BridgeCommandHandle Register(EditorBridgeCommandDescriptor descriptor);
        static bool Unregister(BridgeCommandHandle handle);
        static void UnregisterAllByOwner(std::string_view ownerPluginId);

        [[nodiscard]] static std::vector<EditorBridgeCommandDescriptor> GetSnapshot(
            const std::function<bool(std::string_view ownerPluginId)>& isPluginEnabled = {},
            bool includeDisabled = false);

        [[nodiscard]] static bool TryDispatch(
            std::string_view method,
            const BridgeJsonObject& params,
            const std::filesystem::path& projectRoot,
            const std::function<bool(std::string_view ownerPluginId)>& isPluginEnabled,
            BridgeRpcResponse& outResponse);

        [[nodiscard]] static std::uint64_t GetCatalogRevision() noexcept;
        static void BumpCatalogRevision() noexcept;

        [[nodiscard]] static std::string ToMcpToolName(std::string_view method);
        [[nodiscard]] static bool IsReservedCoreMethod(std::string_view method) noexcept;
        [[nodiscard]] static bool IsReservedBuiltinDomainMethod(std::string_view method) noexcept;
    };

    class ScopedEditorBridgeCommandRegistrar final
    {
    public:
        explicit ScopedEditorBridgeCommandRegistrar(EditorBridgeCommandDescriptor descriptor);
        ~ScopedEditorBridgeCommandRegistrar();

        ScopedEditorBridgeCommandRegistrar(const ScopedEditorBridgeCommandRegistrar&) = delete;
        ScopedEditorBridgeCommandRegistrar& operator=(const ScopedEditorBridgeCommandRegistrar&) = delete;

        [[nodiscard]] BridgeCommandHandle GetHandle() const noexcept { return m_Handle; }

    private:
        BridgeCommandHandle m_Handle = InvalidBridgeCommandHandle;
    };
}
