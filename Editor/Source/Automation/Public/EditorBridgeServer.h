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
#include <string>
#include <thread>

namespace Editor
{
    // 로컬 루프백(127.0.0.1) HTTP JSON-RPC 수신 서버 및 메인 스레드 명령 큐.
    class EditorBridgeServer final
    {
    public:
        using RpcHandler = std::function<BridgeRpcResponse(const std::string& method, const BridgeJsonObject& params)>;

        EditorBridgeServer() = default;
        ~EditorBridgeServer();

        EditorBridgeServer(const EditorBridgeServer&) = delete;
        EditorBridgeServer& operator=(const EditorBridgeServer&) = delete;

        bool Start(const std::filesystem::path& projectRoot, std::string* outError = nullptr);
        void Stop();

        // 메인 스레드(Application::Run)에서 프레임당 호출해 대기 요청을 실행합니다.
        std::size_t ProcessMainThreadQueue(const RpcHandler& handler, std::size_t maxPerFrame = 8);

        [[nodiscard]] bool IsRunning() const noexcept { return m_Running.load(std::memory_order_acquire); }
        [[nodiscard]] std::uint16_t GetPort() const noexcept { return m_Port; }
        [[nodiscard]] const std::string& GetToken() const noexcept { return m_Token; }
        [[nodiscard]] const std::filesystem::path& GetProjectRoot() const noexcept { return m_ProjectRoot; }
        [[nodiscard]] const std::filesystem::path& GetDiscoveryFilePath() const noexcept { return m_DiscoveryPath; }

    private:
        struct PendingRequest
        {
            std::string Method;
            BridgeJsonObject Params;
            std::promise<BridgeRpcResponse> Promise;
        };

        void ListenerLoop();
        void HandleClientSocket(std::uintptr_t clientSocketHandle);
        void RemoveDiscoveryFile();

        std::atomic<bool> m_Running{ false };
        std::uintptr_t m_ListenSocket = static_cast<std::uintptr_t>(~0ULL);
        bool m_WsaInitialized = false;
        std::uint16_t m_Port = 0;
        std::string m_Token;
        std::filesystem::path m_ProjectRoot;
        std::filesystem::path m_DiscoveryPath;

        std::thread m_ListenerThread;
        std::mutex m_QueueMutex;
        std::deque<std::shared_ptr<PendingRequest>> m_Queue;
    };
}
