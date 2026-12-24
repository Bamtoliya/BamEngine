#pragma once

#include "EditorBridgeProtocol.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace Editor
{
    // 로컬 루프백(127.0.0.1) HTTP JSON-RPC 수신 서버 및 메인 스레드 명령 큐.
    class EditorBridgeServer final
    {
    public:
        using RpcHandler = std::function<BridgeRpcResponse(const std::string& method, const BridgeJsonObject& params)>;
        using DeferredRpcStep = std::function<std::optional<BridgeRpcResponse>()>;
        using AsyncRpcResult = std::variant<BridgeRpcResponse, DeferredRpcStep>;
        using AsyncRpcHandler = std::function<AsyncRpcResult(const std::string& method, const BridgeJsonObject& params)>;

        EditorBridgeServer() = default;
        ~EditorBridgeServer();

        EditorBridgeServer(const EditorBridgeServer&) = delete;
        EditorBridgeServer& operator=(const EditorBridgeServer&) = delete;

        bool Start(const std::filesystem::path& projectRoot, std::string* outError = nullptr);
        void Stop();

        // 메인 스레드(Application::Run)에서 프레임당 호출해 대기 요청을 실행합니다.
        std::size_t ProcessMainThreadQueue(const RpcHandler& handler, std::size_t maxPerFrame = 8);
        std::size_t ProcessMainThreadQueueAsync(const AsyncRpcHandler& handler, std::size_t maxPerFrame = 8);

        [[nodiscard]] bool IsRunning() const noexcept { return m_Running.load(std::memory_order_acquire); }
        [[nodiscard]] std::uint16_t GetPort() const noexcept { return m_Port; }
        [[nodiscard]] const std::string& GetToken() const noexcept { return m_Token; }
        [[nodiscard]] const std::filesystem::path& GetProjectRoot() const noexcept { return m_ProjectRoot; }
        [[nodiscard]] const std::filesystem::path& GetDiscoveryFilePath() const noexcept { return m_DiscoveryPath; }

    private:
        static constexpr std::size_t kMaxConcurrentClients = 16;

        struct PendingRequest
        {
            std::string Method;
            BridgeJsonObject Params;
            std::promise<BridgeRpcResponse> Promise;
            std::atomic<bool> Cancelled{ false };
        };

        struct DeferredTask
        {
            std::shared_ptr<PendingRequest> Request;
            DeferredRpcStep Step;
        };

        struct ClientConnection
        {
            std::atomic<std::uintptr_t> Socket{ static_cast<std::uintptr_t>(~0ULL) };
            std::thread Thread;
            std::atomic<bool> Completed{ false };
        };

        void ListenerLoop();
        void HandleClientSocket(const std::shared_ptr<ClientConnection>& connection);
        void ReapFinishedClients();
        void RemoveDiscoveryFile();

        std::atomic<bool> m_Running{ false };
        std::atomic<std::uintptr_t> m_ListenSocket{ static_cast<std::uintptr_t>(~0ULL) };
        bool m_WsaInitialized = false;
        std::uint16_t m_Port = 0;
        std::string m_Token;
        std::filesystem::path m_ProjectRoot;
        std::filesystem::path m_DiscoveryPath;
        std::filesystem::path m_GlobalDiscoveryPath;

        std::thread m_ListenerThread;
        std::mutex m_ClientsMutex;
        std::vector<std::shared_ptr<ClientConnection>> m_ActiveClients;
        std::mutex m_QueueMutex;
        std::deque<std::shared_ptr<PendingRequest>> m_Queue;
        std::vector<DeferredTask> m_DeferredTasks;
    };
}
