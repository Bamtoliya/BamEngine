#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

#include "EditorBridgeServer.h"
#include "Functions.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string_view>
#include <system_error>
#include <utility>

namespace Editor
{
    namespace
    {
        constexpr std::size_t kMaxHttpRequestBytes = 4 * 1024 * 1024; // 4 MiB
        constexpr std::uintptr_t kInvalidSocketHandle = static_cast<std::uintptr_t>(~0ULL);

        void CloseSocketAtomically(std::atomic<std::uintptr_t>& socketHandle) noexcept
        {
            const std::uintptr_t raw = socketHandle.exchange(kInvalidSocketHandle, std::memory_order_acq_rel);
            if (raw != kInvalidSocketHandle)
            {
#if defined(_WIN32)
                closesocket(static_cast<SOCKET>(raw));
#endif
            }
        }

#if defined(_WIN32)
        void SendAll(SOCKET sock, std::string_view data)
        {
            std::size_t totalSent = 0;
            while (totalSent < data.size())
            {
                const int sent = send(sock, data.data() + totalSent, static_cast<int>(data.size() - totalSent), 0);
                if (sent <= 0) break;
                totalSent += static_cast<std::size_t>(sent);
            }
        }
#endif

        std::string FormatUtcIso8601Now()
        {
            const auto now = std::chrono::system_clock::now();
            const std::time_t t = std::chrono::system_clock::to_time_t(now);
            std::tm utc{};
#if defined(_WIN32)
            gmtime_s(&utc, &t);
#else
            gmtime_r(&t, &utc);
#endif
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                utc.tm_hour, utc.tm_min, utc.tm_sec);
            return std::string(buf);
        }

        std::uint32_t CurrentProcessId()
        {
#if defined(_WIN32)
            return static_cast<std::uint32_t>(GetCurrentProcessId());
#else
            return 0;
#endif
        }

        std::filesystem::path ResolveGlobalBridgeDiscoveryPath(std::uint32_t pid)
        {
#if defined(_WIN32)
            const auto readEnvDir = [](const wchar_t* name) -> std::filesystem::path
            {
                const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
                if (needed <= 1) return {};
                std::wstring value(static_cast<std::size_t>(needed - 1), L'\0');
                const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
                if (written == 0 || written >= needed) return {};
                return std::filesystem::path(std::move(value));
            };

            std::filesystem::path baseDir = readEnvDir(L"LOCALAPPDATA");
            if (!baseDir.empty())
            {
                baseDir /= L"BamEngine";
            }
            else
            {
                baseDir = readEnvDir(L"USERPROFILE");
                if (baseDir.empty()) return {};
                baseDir /= L".bam";
            }

            return (baseDir / L"bridges" / (L"bridge-" + std::to_wstring(pid) + L".json")).lexically_normal();
#else
            (void)pid;
            return {};
#endif
        }

        bool WriteTextFileAtomically(const std::filesystem::path& targetPath, std::string_view content, std::string* outError = nullptr)
        {
            std::error_code ec;
            std::filesystem::create_directories(targetPath.parent_path(), ec);
            if (ec)
            {
                if (outError) *outError = "Failed to create directory: " + ec.message();
                return false;
            }

            const std::filesystem::path tmpPath = targetPath.wstring() + L".tmp";
            {
                std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
                if (!out || !(out << content))
                {
                    if (outError) *outError = "Failed to write temporary file.";
                    return false;
                }
            }

            std::filesystem::rename(tmpPath, targetPath, ec);
            if (ec)
            {
                ec.clear();
                std::filesystem::remove(targetPath, ec);
                ec.clear();
                std::filesystem::rename(tmpPath, targetPath, ec);
                if (ec)
                {
                    std::error_code cleanupEc;
                    std::filesystem::remove(tmpPath, cleanupEc);
                    if (outError) *outError = "Failed to publish file: " + ec.message();
                    return false;
                }
            }
            return true;
        }

        std::size_t ParseContentLength(std::string_view headers)
        {
            std::size_t pos = 0;
            while (pos < headers.size())
            {
                std::size_t end = headers.find("\r\n", pos);
                if (end == std::string_view::npos) end = headers.size();
                const std::string_view line = headers.substr(pos, end - pos);
                const std::size_t colon = line.find(':');
                if (colon != std::string_view::npos)
                {
                    std::string key;
                    key.reserve(colon);
                    for (std::size_t i = 0; i < colon; ++i)
                    {
                        const unsigned char ch = static_cast<unsigned char>(line[i]);
                        if (ch != ' ' && ch != '\t')
                            key.push_back(static_cast<char>(std::tolower(ch)));
                    }
                    if (key == "content-length")
                    {
                        std::string_view val = line.substr(colon + 1);
                        while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.remove_prefix(1);
                        std::size_t len = 0;
                        for (char ch : val)
                        {
                            if (ch < '0' || ch > '9') break;
                            len = len * 10 + static_cast<std::size_t>(ch - '0');
                            if (len > kMaxHttpRequestBytes) return kMaxHttpRequestBytes + 1;
                        }
                        return len;
                    }
                }
                pos = end + 2;
            }
            return 0;
        }
    }

    EditorBridgeServer::~EditorBridgeServer()
    {
        Stop();
    }

    bool EditorBridgeServer::Start(const std::filesystem::path& projectRoot, std::string* outError)
    {
        Stop();

#if !defined(_WIN32)
        if (outError) *outError = "EditorBridgeServer is currently supported on Windows only.";
        return false;
#else
        if (projectRoot.empty())
        {
            if (outError) *outError = "Project root is empty.";
            return false;
        }

        WSADATA wsaData{};
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
        {
            if (outError) *outError = "WSAStartup failed.";
            return false;
        }
        m_WsaInitialized = true;

        SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listenSock == INVALID_SOCKET)
        {
            if (outError) *outError = "Failed to create TCP listen socket.";
            Stop();
            return false;
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(0); // OS 에페메랄 포트
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

        if (bind(listenSock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR)
        {
            closesocket(listenSock);
            if (outError) *outError = "Failed to bind 127.0.0.1 ephemeral port.";
            Stop();
            return false;
        }

        sockaddr_in boundAddr{};
        int boundLen = sizeof(boundAddr);
        if (getsockname(listenSock, reinterpret_cast<sockaddr*>(&boundAddr), &boundLen) == SOCKET_ERROR)
        {
            closesocket(listenSock);
            if (outError) *outError = "Failed to query bound port.";
            Stop();
            return false;
        }

        if (listen(listenSock, SOMAXCONN) == SOCKET_ERROR)
        {
            closesocket(listenSock);
            if (outError) *outError = "Failed to listen on loopback socket.";
            Stop();
            return false;
        }

        m_ListenSocket.store(static_cast<std::uintptr_t>(listenSock), std::memory_order_release);
        m_Port = ntohs(boundAddr.sin_port);
        m_Token = GenerateBridgeSessionToken();
        m_ProjectRoot = projectRoot.lexically_normal();
        m_DiscoveryPath = m_ProjectRoot / ".bam" / "editor-bridge.json";

        const std::uint32_t pid = CurrentProcessId();
        const std::string discoveryJson = BuildBridgeDiscoveryJson(
            pid, m_Port, m_Token, Engine::PathToUtf8(m_ProjectRoot), FormatUtcIso8601Now());

        std::string writeError;
        if (!WriteTextFileAtomically(m_DiscoveryPath, discoveryJson, &writeError))
        {
            if (outError) *outError = "Failed to publish .bam/editor-bridge.json: " + writeError;
            Stop();
            return false;
        }

        // 프로젝트 전환·다중 프로젝트 환경에서도 MCP가 실행 중인 에디터를 자동 탐색할 수 있도록
        // 사용자 로컬 레지스트리(%LOCALAPPDATA%\BamEngine\bridges\bridge-<pid>.json)에도 게시합니다.
        m_GlobalDiscoveryPath = ResolveGlobalBridgeDiscoveryPath(pid);
        if (!m_GlobalDiscoveryPath.empty() && !WriteTextFileAtomically(m_GlobalDiscoveryPath, discoveryJson))
        {
            m_GlobalDiscoveryPath.clear();
        }

        m_Running.store(true, std::memory_order_release);
        m_ListenerThread = std::thread(&EditorBridgeServer::ListenerLoop, this);
        return true;
#endif
    }

    void EditorBridgeServer::Stop()
    {
        m_Running.store(false, std::memory_order_release);
        CloseSocketAtomically(m_ListenSocket);

        // 리스너 스레드를 먼저 종료해 새 워커 스레드 생성과 큐 추가를 차단합니다.
        if (m_ListenerThread.joinable())
        {
            m_ListenerThread.join();
        }

        // 메인 스레드 대기 중인 요청들이 즉시 깨어나도록 종료 오류를 전달합니다.
        std::deque<std::shared_ptr<PendingRequest>> pendingToCancel;
        std::vector<DeferredTask> deferredToCancel;
        {
            std::lock_guard<std::mutex> lock(m_QueueMutex);
            pendingToCancel.swap(m_Queue);
            deferredToCancel.swap(m_DeferredTasks);
        }
        for (const auto& item : pendingToCancel)
        {
            item->Cancelled.store(true, std::memory_order_release);
            try
            {
                item->Promise.set_value(BridgeRpcResponse::Fail(
                    "BRIDGE_SHUTTING_DOWN", "Editor AI bridge is shutting down.", -32000));
            }
            catch (...) {}
        }
        for (const auto& task : deferredToCancel)
        {
            if (!task.Request) continue;
            task.Request->Cancelled.store(true, std::memory_order_release);
            try
            {
                task.Request->Promise.set_value(BridgeRpcResponse::Fail(
                    "BRIDGE_SHUTTING_DOWN", "Editor AI bridge is shutting down.", -32000));
            }
            catch (...) {}
        }

        // 활성 클라이언트 소켓을 닫아 블로킹 I/O를 깨운 뒤 모든 워커 스레드를 안전하게 join합니다.
        std::vector<std::shared_ptr<ClientConnection>> clientsToJoin;
        {
            std::lock_guard<std::mutex> lock(m_ClientsMutex);
            clientsToJoin.swap(m_ActiveClients);
        }
        for (const auto& client : clientsToJoin)
        {
            CloseSocketAtomically(client->Socket);
        }
        for (const auto& client : clientsToJoin)
        {
            if (client->Thread.joinable())
            {
                client->Thread.join();
            }
        }

        RemoveDiscoveryFile();
        m_Port = 0;
        m_Token.clear();
        m_ProjectRoot.clear();

#if defined(_WIN32)
        if (m_WsaInitialized)
        {
            WSACleanup();
            m_WsaInitialized = false;
        }
#endif
    }

    void EditorBridgeServer::RemoveDiscoveryFile()
    {
        if (!m_DiscoveryPath.empty())
        {
            std::error_code ec;
            std::filesystem::remove(m_DiscoveryPath, ec);
            m_DiscoveryPath.clear();
        }
        if (!m_GlobalDiscoveryPath.empty())
        {
            std::error_code ec;
            std::filesystem::remove(m_GlobalDiscoveryPath, ec);
            m_GlobalDiscoveryPath.clear();
        }
    }

    std::size_t EditorBridgeServer::ProcessMainThreadQueue(const RpcHandler& handler, std::size_t maxPerFrame)
    {
        return ProcessMainThreadQueueAsync(
            [&handler](const std::string& method, const BridgeJsonObject& params) -> AsyncRpcResult
            {
                if (!handler)
                    return BridgeRpcResponse::Fail("HANDLER_UNAVAILABLE", "No RPC handler bound.", -32603);
                return handler(method, params);
            },
            maxPerFrame);
    }

    std::size_t EditorBridgeServer::ProcessMainThreadQueueAsync(const AsyncRpcHandler& handler, std::size_t maxPerFrame)
    {
        if (!m_Running.load(std::memory_order_acquire))
            return 0;

        // 1. 이전 프레임에서 대기 중인 다중 프레임 요청을 한 프레임씩 전진시킨다.
        std::vector<DeferredTask> activeDeferred;
        {
            std::lock_guard<std::mutex> lock(m_QueueMutex);
            activeDeferred.swap(m_DeferredTasks);
        }

        std::vector<DeferredTask> stillPending;
        stillPending.reserve(activeDeferred.size());
        for (auto& task : activeDeferred)
        {
            if (!task.Request || task.Request->Cancelled.load(std::memory_order_acquire))
                continue;

            std::optional<BridgeRpcResponse> completed;
            try
            {
                completed = task.Step ? task.Step() : BridgeRpcResponse::Fail("HANDLER_UNAVAILABLE", "Empty deferred step.", -32603);
            }
            catch (const std::exception& ex)
            {
                completed = BridgeRpcResponse::Fail("INTERNAL_EXCEPTION", ex.what(), -32603);
            }
            catch (...)
            {
                completed = BridgeRpcResponse::Fail("INTERNAL_EXCEPTION", "Unhandled exception in deferred bridge step.", -32603);
            }

            if (completed.has_value())
            {
                try
                {
                    task.Request->Promise.set_value(std::move(*completed));
                }
                catch (...) {}
            }
            else
            {
                stillPending.push_back(std::move(task));
            }
        }

        if (!stillPending.empty())
        {
            std::lock_guard<std::mutex> lock(m_QueueMutex);
            if (!m_Running.load(std::memory_order_acquire))
            {
                for (auto& task : stillPending)
                {
                    try
                    {
                        task.Request->Promise.set_value(BridgeRpcResponse::Fail(
                            "BRIDGE_SHUTTING_DOWN", "Editor AI bridge is shutting down.", -32000));
                    }
                    catch (...) {}
                }
            }
            else
            {
                for (auto& task : stillPending)
                    m_DeferredTasks.push_back(std::move(task));
            }
        }

        // 2. 신규 수신 요청 처리
        std::size_t processed = 0;
        while (processed < maxPerFrame)
        {
            std::shared_ptr<PendingRequest> req;
            {
                std::lock_guard<std::mutex> lock(m_QueueMutex);
                if (m_Queue.empty()) break;
                req = std::move(m_Queue.front());
                m_Queue.pop_front();
            }

            if (req->Cancelled.load(std::memory_order_acquire))
                continue;

            AsyncRpcResult result = BridgeRpcResponse::Fail("HANDLER_UNAVAILABLE", "No RPC handler bound.", -32603);
            try
            {
                if (handler)
                    result = handler(req->Method, req->Params);
            }
            catch (const std::exception& ex)
            {
                result = BridgeRpcResponse::Fail("INTERNAL_EXCEPTION", ex.what(), -32603);
            }
            catch (...)
            {
                result = BridgeRpcResponse::Fail("INTERNAL_EXCEPTION", "Unhandled exception in bridge handler.", -32603);
            }

            if (auto* immediate = std::get_if<BridgeRpcResponse>(&result))
            {
                try
                {
                    req->Promise.set_value(std::move(*immediate));
                }
                catch (...) {}
            }
            else if (auto* deferred = std::get_if<DeferredRpcStep>(&result))
            {
                std::lock_guard<std::mutex> lock(m_QueueMutex);
                if (!m_Running.load(std::memory_order_acquire))
                {
                    try
                    {
                        req->Promise.set_value(BridgeRpcResponse::Fail(
                            "BRIDGE_SHUTTING_DOWN", "Editor AI bridge is shutting down.", -32000));
                    }
                    catch (...) {}
                }
                else
                {
                    m_DeferredTasks.push_back(DeferredTask{ std::move(req), std::move(*deferred) });
                }
            }

            ++processed;
        }
        return processed;
    }

    void EditorBridgeServer::ReapFinishedClients()
    {
        std::vector<std::shared_ptr<ClientConnection>> finished;
        {
            std::lock_guard<std::mutex> lock(m_ClientsMutex);
            for (auto it = m_ActiveClients.begin(); it != m_ActiveClients.end();)
            {
                if ((*it)->Completed.load(std::memory_order_acquire))
                {
                    finished.push_back(std::move(*it));
                    it = m_ActiveClients.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        for (const auto& client : finished)
        {
            if (client->Thread.joinable())
            {
                client->Thread.join();
            }
        }
    }

    void EditorBridgeServer::ListenerLoop()
    {
#if defined(_WIN32)
        while (m_Running.load(std::memory_order_acquire))
        {
            ReapFinishedClients();

            const std::uintptr_t rawListen = m_ListenSocket.load(std::memory_order_acquire);
            if (rawListen == kInvalidSocketHandle) break;
            const SOCKET listenSock = static_cast<SOCKET>(rawListen);

            fd_set readSet;
            FD_ZERO(&readSet);
            FD_SET(listenSock, &readSet);

            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 50000; // 50ms
            const int ready = select(0, &readSet, nullptr, nullptr, &tv);
            if (ready <= 0) continue;
            if (!m_Running.load(std::memory_order_acquire)) break;

            SOCKET clientSock = accept(listenSock, nullptr, nullptr);
            if (clientSock == INVALID_SOCKET) continue;
            if (!m_Running.load(std::memory_order_acquire))
            {
                closesocket(clientSock);
                break;
            }

            ReapFinishedClients();

            auto conn = std::make_shared<ClientConnection>();
            conn->Socket.store(static_cast<std::uintptr_t>(clientSock), std::memory_order_release);

            bool atCapacity = false;
            {
                std::lock_guard<std::mutex> lock(m_ClientsMutex);
                if (m_ActiveClients.size() >= kMaxConcurrentClients)
                    atCapacity = true;
                else
                    m_ActiveClients.push_back(conn);
            }

            if (atCapacity)
            {
                const DWORD rejectTimeoutMs = 200;
                setsockopt(clientSock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&rejectTimeoutMs), sizeof(rejectTimeoutMs));
                const std::string body = BuildJsonRpcErrorBody(
                    {}, -32000, "Too many concurrent bridge connections.", "TOO_MANY_CONNECTIONS");
                const std::string resp = BuildHttpJsonResponse(503, "Service Unavailable", body);
                SendAll(clientSock, resp);
                closesocket(clientSock);
                continue;
            }

            try
            {
                conn->Thread = std::thread([this, conn]()
                {
                    try
                    {
                        HandleClientSocket(conn);
                    }
                    catch (...) {}
                    CloseSocketAtomically(conn->Socket);
                    conn->Completed.store(true, std::memory_order_release);
                });
            }
            catch (...)
            {
                {
                    std::lock_guard<std::mutex> lock(m_ClientsMutex);
                    std::erase(m_ActiveClients, conn);
                }
                CloseSocketAtomically(conn->Socket);
            }
        }
#endif
    }

    void EditorBridgeServer::HandleClientSocket(const std::shared_ptr<ClientConnection>& connection)
    {
#if defined(_WIN32)
        if (!connection) return;
        const std::uintptr_t rawSocket = connection->Socket.load(std::memory_order_acquire);
        if (rawSocket == kInvalidSocketHandle) return;
        const SOCKET sock = static_cast<SOCKET>(rawSocket);

        const DWORD timeoutMs = 5000;
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
        setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

        std::string raw;
        char chunk[4096];
        std::size_t headerEnd = std::string::npos;
        std::size_t expectedTotal = 0;

        while (raw.size() < kMaxHttpRequestBytes && m_Running.load(std::memory_order_acquire))
        {
            const int received = recv(sock, chunk, static_cast<int>(sizeof(chunk)), 0);
            if (received <= 0) break;
            raw.append(chunk, static_cast<std::size_t>(received));

            if (headerEnd == std::string::npos)
            {
                headerEnd = raw.find("\r\n\r\n");
                if (headerEnd != std::string::npos)
                {
                    const std::size_t contentLen = ParseContentLength(std::string_view(raw).substr(0, headerEnd));
                    if (contentLen > kMaxHttpRequestBytes)
                    {
                        const std::string body = BuildJsonRpcErrorBody({}, -32600, "Payload too large.", "PAYLOAD_TOO_LARGE");
                        const std::string resp = BuildHttpJsonResponse(413, "Payload Too Large", body);
                        SendAll(sock, resp);
                        return;
                    }
                    expectedTotal = headerEnd + 4 + contentLen;
                }
            }

            if (headerEnd != std::string::npos && raw.size() >= expectedTotal)
            {
                raw.resize(expectedTotal);
                break;
            }
        }

        if (!m_Running.load(std::memory_order_acquire) || raw.empty()) return;

        const ParsedBridgeRpcRequest parsed = ParseHttpJsonRpcRequest(raw, m_Token);
        if (!parsed.Valid)
        {
            const std::string body = BuildJsonRpcErrorBody(
                parsed.Id, parsed.JsonRpcErrorCode, parsed.ErrorMessage, parsed.ErrorCode);
            const std::string resp = BuildHttpJsonResponse(parsed.HttpStatus, parsed.HttpStatusText, body);
            SendAll(sock, resp);
            return;
        }

        auto pending = std::make_shared<PendingRequest>();
        pending->Method = parsed.Method;
        pending->Params = parsed.Params;
        auto future = pending->Promise.get_future();

        {
            std::lock_guard<std::mutex> lock(m_QueueMutex);
            if (!m_Running.load(std::memory_order_acquire))
            {
                const std::string body = BuildJsonRpcErrorBody(
                    parsed.Id, -32000, "Editor AI bridge is shutting down.", "BRIDGE_SHUTTING_DOWN");
                const std::string resp = BuildHttpJsonResponse(503, "Service Unavailable", body);
                SendAll(sock, resp);
                return;
            }
            m_Queue.push_back(pending);
        }

        std::string responseBody;
        int httpStatus = 200;
        std::string_view statusText = "OK";

        if (future.wait_for(std::chrono::seconds(15)) == std::future_status::ready)
        {
            BridgeRpcResponse rpcResp = future.get();
            if (rpcResp.Succeeded)
            {
                responseBody = BuildJsonRpcSuccessBody(parsed.Id, std::move(rpcResp.Result));
            }
            else
            {
                responseBody = BuildJsonRpcErrorBody(
                    parsed.Id, rpcResp.JsonRpcErrorCode, rpcResp.ErrorMessage,
                    rpcResp.ErrorCode, std::move(rpcResp.ErrorData));
            }
        }
        else
        {
            pending->Cancelled.store(true, std::memory_order_release);
            httpStatus = 504;
            statusText = "Gateway Timeout";
            responseBody = BuildJsonRpcErrorBody(
                parsed.Id, -32002, "Timed out waiting for Editor main thread.", "MAIN_THREAD_TIMEOUT");
        }

        const std::string httpResp = BuildHttpJsonResponse(httpStatus, statusText, responseBody);
        SendAll(sock, httpResp);
#else
        (void)connection;
#endif
    }
}
