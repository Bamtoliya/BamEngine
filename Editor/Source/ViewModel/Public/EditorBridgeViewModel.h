#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Editor
{
    struct BridgeDispatchResult
    {
        bool Success = false;
        std::string PayloadJson;
        std::string ErrorCode;
        std::string ErrorMessage;
    };

    // Pure C++ headless command/query dispatcher extracted from EditorBridgeService (zero ImGui dependency).
    class EditorBridgeViewModel final
    {
    public:
        using CommandHandler = std::function<BridgeDispatchResult(std::string_view argsJson)>;

        void RegisterHandler(std::string commandName, CommandHandler handler);
        void UnregisterHandler(std::string_view commandName);
        bool HasHandler(std::string_view commandName) const;
        std::vector<std::string> GetRegisteredCommands() const;

        BridgeDispatchResult Dispatch(std::string_view commandName, std::string_view argsJson = {});

        std::uint64_t GetTotalDispatched() const { return m_TotalDispatched; }
        std::uint64_t GetTotalFailed() const { return m_TotalFailed; }
        const std::string& GetLastCommand() const { return m_LastCommand; }
        void ResetStats();

        static std::string NormalizeSlashes(std::string_view text);
        static std::string ClassifyAssetKindFromFilename(std::string_view filenameUtf8);
        static bool IsValidJsonObjectSyntax(std::string_view json);

    private:
        std::unordered_map<std::string, CommandHandler> m_Handlers;
        std::uint64_t m_TotalDispatched = 0;
        std::uint64_t m_TotalFailed = 0;
        std::string m_LastCommand;
    };
}
