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

#include "EditorBridgeProtocol.h"
#include "EditorBridgeServer.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace
{
    int g_Failures = 0;

    void Check(bool condition, const char* message)
    {
        if (!condition)
        {
            std::cerr << "[FAIL] " << message << "\n";
            ++g_Failures;
        }
    }

    std::string SendLoopbackHttpRequest(std::uint16_t port, const std::string& rawRequest)
    {
        SOCKET sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock == INVALID_SOCKET)
            return {};

        DWORD timeoutMs = 5000;
        ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
        ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

        if (::connect(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0)
        {
            ::closesocket(sock);
            return {};
        }

        std::size_t totalSent = 0;
        while (totalSent < rawRequest.size())
        {
            const int sent = ::send(sock, rawRequest.data() + totalSent,
                static_cast<int>(rawRequest.size() - totalSent), 0);
            if (sent <= 0)
                break;
            totalSent += static_cast<std::size_t>(sent);
        }

        std::string response;
        char buffer[2048];
        for (;;)
        {
            const int received = ::recv(sock, buffer, sizeof(buffer), 0);
            if (received <= 0)
                break;
            response.append(buffer, static_cast<std::size_t>(received));
        }

        ::closesocket(sock);
        return response;
    }

    void TestTokenAndValidation()
    {
        const std::string t1 = Editor::GenerateBridgeSessionToken();
        const std::string t2 = Editor::GenerateBridgeSessionToken();
        Check(t1.size() == 64, "Session token must be 64 hex chars");
        Check(t2.size() == 64, "Second session token must be 64 hex chars");
        Check(t1 != t2, "Two generated session tokens must differ");
        Check(Editor::ValidateBridgeToken(t1, t1), "Exact token must validate");
        Check(!Editor::ValidateBridgeToken(t1, t2), "Different token must fail validation");
        Check(!Editor::ValidateBridgeToken(t1, t1.substr(0, 63)), "Truncated token must fail validation");
    }

    void TestSafePathResolution(const std::filesystem::path& projectRoot)
    {
        std::filesystem::path resolved;
        Check(Editor::ResolveProjectSafePath(projectRoot, "Saved/Screenshots/shot.png", resolved),
            "Relative path inside project must succeed");
        Check(Editor::ResolveProjectSafePath(projectRoot, "Assets/Scenes/Test.bamscene.json", resolved),
            "Nested Assets path inside project must succeed");
        Check(!Editor::ResolveProjectSafePath(projectRoot, "../escape.png", resolved),
            "Parent traversal must be rejected");
        Check(!Editor::ResolveProjectSafePath(projectRoot, "Saved/../../escape.png", resolved),
            "Nested parent traversal must be rejected");

        const std::filesystem::path outsideAbs = projectRoot.parent_path() / L"outside_secret.txt";
        const auto outsideU8 = outsideAbs.u8string();
        const std::string outsideUtf8(reinterpret_cast<const char*>(outsideU8.data()), outsideU8.size());
        Check(!Editor::ResolveProjectSafePath(projectRoot, outsideUtf8, resolved),
            "Absolute path outside project root must be rejected");
    }

    void TestHttpJsonRpcParser()
    {
        const std::string token = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
        const std::string validBody = R"({"jsonrpc":"2.0","id":7,"method":"bridge.ping","params":{"echo":true}})";

        const std::string noAuthReq =
            "POST /rpc HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Content-Length: " + std::to_string(validBody.size()) + "\r\n\r\n" + validBody;
        const auto noAuth = Editor::ParseHttpJsonRpcRequest(noAuthReq, token);
        Check(!noAuth.Valid && noAuth.HttpStatus == 401, "Missing auth header must return 401");

        const std::string badAuthReq =
            "POST /rpc HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Authorization: Bearer wrongtoken\r\n"
            "Content-Length: " + std::to_string(validBody.size()) + "\r\n\r\n" + validBody;
        const auto badAuth = Editor::ParseHttpJsonRpcRequest(badAuthReq, token);
        Check(!badAuth.Valid && badAuth.HttpStatus == 401, "Wrong Bearer token must return 401");

        const std::string goodReq =
            "POST /rpc HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Authorization: Bearer " + token + "\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: " + std::to_string(validBody.size()) + "\r\n\r\n" + validBody;
        const auto parsed = Editor::ParseHttpJsonRpcRequest(goodReq, token);
        Check(parsed.Valid, "Valid authorized JSON-RPC request must parse");
        Check(parsed.Method == "bridge.ping", "Parsed method must match bridge.ping");
        Check(Editor::BridgeJson::GetBool(parsed.Params, "echo").value_or(false), "Parsed params must preserve fields");
    }

    void TestLiveLoopbackServer(const std::filesystem::path& projectRoot)
    {
        Editor::EditorBridgeServer server;
        std::string startError;
        Check(server.Start(projectRoot, &startError), "EditorBridgeServer::Start must succeed");
        Check(server.IsRunning(), "Server must report IsRunning()");
        Check(server.GetPort() != 0, "Server must bind a non-zero ephemeral port");

        const std::filesystem::path discoveryPath = server.GetDiscoveryFilePath();
        Check(std::filesystem::exists(discoveryPath), "Discovery file .bam/editor-bridge.json must exist");

        // Verify discovery JSON parses cleanly and matches server state.
        {
            std::ifstream in(discoveryPath, std::ios::binary);
            std::ostringstream ss;
            ss << in.rdbuf();
            Editor::BridgeJsonValue discVal;
            Check(Editor::BridgeJson::Parse(ss.str(), discVal) && discVal.is_object(),
                "Discovery JSON must be valid JSON object");
            if (discVal.is_object())
            {
                const auto& obj = discVal.get_object();
                Check(Editor::BridgeJson::GetUint64(obj, "port").value_or(0) == server.GetPort(),
                    "Discovery JSON port must match bound port");
                Check(Editor::BridgeJson::GetString(obj, "token").value_or("") == server.GetToken(),
                    "Discovery JSON token must match server token");
            }
        }

        // 1. Unauthorized request must be rejected immediately with 401 (no main-thread dispatch needed).
        {
            const std::string body = R"({"jsonrpc":"2.0","id":1,"method":"bridge.ping","params":{}})";
            const std::string req =
                "POST /rpc HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: " +
                std::to_string(body.size()) + "\r\n\r\n" + body;
            const std::string resp = SendLoopbackHttpRequest(server.GetPort(), req);
            Check(resp.find("HTTP/1.1 401") != std::string::npos, "Unauthorized loopback request must return HTTP 401");
            Check(resp.find("UNAUTHORIZED") != std::string::npos, "Unauthorized response body must include UNAUTHORIZED");
        }

        // 2. Authorized request must dispatch onto main thread and return 200 OK.
        {
            std::atomic<bool> clientDone{ false };
            std::string clientResp;
            const std::uint16_t port = server.GetPort();
            const std::string token = server.GetToken();

            std::thread clientThread([&]()
            {
                const std::string body = R"({"jsonrpc":"2.0","id":42,"method":"bridge.ping","params":{}})";
                const std::string req =
                    "POST /rpc HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer " + token +
                    "\r\nContent-Type: application/json\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\n\r\n" + body;
                clientResp = SendLoopbackHttpRequest(port, req);
                clientDone.store(true, std::memory_order_release);
            });

            std::size_t dispatchedCount = 0;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!clientDone.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
            {
                dispatchedCount += server.ProcessMainThreadQueue([](const std::string& method, const Editor::BridgeJsonObject&)
                {
                    Editor::BridgeJsonObject out;
                    out["pong"] = Editor::BridgeJson::Bool(method == "bridge.ping");
                    return Editor::BridgeRpcResponse::Ok(Editor::BridgeJson::Object(std::move(out)));
                });
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }

            clientThread.join();
            Check(dispatchedCount == 1, "Main thread queue must dispatch exactly 1 RPC request");
            Check(clientResp.find("HTTP/1.1 200") != std::string::npos, "Authorized request must return HTTP 200");
            Check(clientResp.find("\"pong\":true") != std::string::npos, "Authorized response must contain pong:true");
        }

        server.Stop();
        Check(!server.IsRunning(), "Server must stop cleanly");
        Check(!std::filesystem::exists(discoveryPath), "Discovery file must be removed after Stop()");
    }
}

int main()
{
    const std::filesystem::path tempRoot =
        std::filesystem::temp_directory_path() / L"bam_editor_bridge_check";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);
    std::filesystem::create_directories(tempRoot, ec);

    TestTokenAndValidation();
    TestSafePathResolution(tempRoot);
    TestHttpJsonRpcParser();
    TestLiveLoopbackServer(tempRoot);

    std::filesystem::remove_all(tempRoot, ec);

    if (g_Failures != 0)
    {
        std::cerr << "EditorBridgeCheck FAILED with " << g_Failures << " failure(s).\n";
        return 1;
    }

    std::cout << "EditorBridgeCheck PASSED.\n";
    return 0;
}
