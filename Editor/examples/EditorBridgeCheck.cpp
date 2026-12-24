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

#include "EditorBridgeCommandRegistry.h"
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

    void TestCommandRegistry(const std::filesystem::path& projectRoot)
    {
        using namespace Editor;

        Check(EditorBridgeCommandRegistry::ToMcpToolName("timeline.move_timing_pin") == "timeline_move_timing_pin",
            "ToMcpToolName must normalize dots to underscores");
        Check(EditorBridgeCommandRegistry::ToMcpToolName("plugin.user.panel-test.apply") == "plugin_user_panel_test_apply",
            "ToMcpToolName must normalize hyphens and dots");

        const std::uint64_t revBefore = EditorBridgeCommandRegistry::GetCatalogRevision();

        // 1. Core command registration & dispatch
        EditorBridgeCommandDescriptor coreDesc;
        coreDesc.Method = "editor.test_unit.echo";
        coreDesc.Summary = "Unit test echo command";
        coreDesc.Origin = EBridgeCommandOrigin::Core;
        coreDesc.ReadOnly = true;
        coreDesc.Handler = [](const EditorBridgeCommandContext& ctx, const BridgeJsonObject& params)
        {
            BridgeJsonObject out;
            out["method"] = BridgeJson::String(std::string(ctx.Method));
            out["tag"] = BridgeJson::String(BridgeJson::GetString(params, "tag").value_or("none"));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
        };

        const BridgeCommandHandle coreHandle = EditorBridgeCommandRegistry::Register(std::move(coreDesc));
        Check(coreHandle != InvalidBridgeCommandHandle, "Core command registration must succeed");
        Check(EditorBridgeCommandRegistry::GetCatalogRevision() > revBefore, "CatalogRevision must advance on Register");

        {
            BridgeJsonObject params;
            params["tag"] = BridgeJson::String("alpha");
            BridgeRpcResponse resp;
            Check(EditorBridgeCommandRegistry::TryDispatch("editor.test_unit.echo", params, projectRoot, {}, resp),
                "Registered core command must dispatch");
            Check(resp.Succeeded && resp.Result.is_object() &&
                BridgeJson::GetString(resp.Result.get_object(), "tag").value_or("") == "alpha",
                "Dispatched core command must return handler payload");
        }

        // 2. Duplicate core registration must be rejected
        {
            EditorBridgeCommandDescriptor dupCore;
            dupCore.Method = "editor.test_unit.echo";
            dupCore.Origin = EBridgeCommandOrigin::Core;
            dupCore.Handler = [](const EditorBridgeCommandContext&, const BridgeJsonObject&)
            {
                return BridgeRpcResponse::Ok(BridgeJson::Object({}));
            };
            Check(EditorBridgeCommandRegistry::Register(std::move(dupCore)) == InvalidBridgeCommandHandle,
                "Duplicate core command registration must fail");
        }

        // 3. Reserved core & builtin prefix protection against plugins
        {
            EditorBridgeCommandDescriptor badCoreHijack;
            badCoreHijack.Method = "scene.hijack_attempt";
            badCoreHijack.OwnerPluginId = "user.malicious";
            badCoreHijack.Origin = EBridgeCommandOrigin::CustomPlugin;
            badCoreHijack.Handler = [](const EditorBridgeCommandContext&, const BridgeJsonObject&)
            {
                return BridgeRpcResponse::Ok(BridgeJson::Object({}));
            };
            Check(EditorBridgeCommandRegistry::Register(std::move(badCoreHijack)) == InvalidBridgeCommandHandle,
                "Plugin must not register reserved core prefix");

            EditorBridgeCommandDescriptor badDomainHijack;
            badDomainHijack.Method = "timeline.hijack_attempt";
            badDomainHijack.OwnerPluginId = "user.malicious";
            badDomainHijack.Origin = EBridgeCommandOrigin::CustomPlugin;
            badDomainHijack.Handler = [](const EditorBridgeCommandContext&, const BridgeJsonObject&)
            {
                return BridgeRpcResponse::Ok(BridgeJson::Object({}));
            };
            Check(EditorBridgeCommandRegistry::Register(std::move(badDomainHijack)) == InvalidBridgeCommandHandle,
                "Custom plugin must not register reserved builtin domain prefix");
        }

        // 4. Two-generation hot-reload overlap (Register Gen B -> Unregister Gen A) & plugin gating
        auto makePluginCmd = [](const char* owner, const char* genLabel)
        {
            EditorBridgeCommandDescriptor desc;
            desc.Method = "avatar.test_unit_hot_reload";
            desc.OwnerPluginId = owner;
            desc.Origin = EBridgeCommandOrigin::BuiltinPlugin;
            desc.Handler = [label = std::string(genLabel)](const EditorBridgeCommandContext&, const BridgeJsonObject&)
            {
                BridgeJsonObject out;
                out["generation"] = BridgeJson::String(label);
                return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
            };
            return desc;
        };

        const BridgeCommandHandle genA = EditorBridgeCommandRegistry::Register(makePluginCmd("com.bam.avatar", "A"));
        Check(genA != InvalidBridgeCommandHandle, "Builtin plugin Gen A registration must succeed");

        // Cross-owner conflict must fail
        Check(EditorBridgeCommandRegistry::Register(makePluginCmd("com.other.plugin", "X")) == InvalidBridgeCommandHandle,
            "Different plugin owner must not overwrite active command");

        // Disabled plugin gating check
        {
            BridgeRpcResponse gatedResp;
            const bool matched = EditorBridgeCommandRegistry::TryDispatch(
                "avatar.test_unit_hot_reload",
                {},
                projectRoot,
                [](std::string_view id) { return id != "com.bam.avatar"; },
                gatedResp);
            Check(matched && !gatedResp.Succeeded && gatedResp.ErrorCode == "PLUGIN_DISABLED",
                "Disabled plugin command must be gated with PLUGIN_DISABLED");
        }

        // Hot-reload overlap: Gen B registers BEFORE Gen A unregisters
        const BridgeCommandHandle genB = EditorBridgeCommandRegistry::Register(makePluginCmd("com.bam.avatar", "B"));
        Check(genB != InvalidBridgeCommandHandle && genB != genA, "Same-owner hot-reload Gen B registration must succeed");
        Check(EditorBridgeCommandRegistry::Unregister(genA), "Old generation Unregister(genA) must succeed cleanly");

        {
            BridgeRpcResponse respB;
            Check(EditorBridgeCommandRegistry::TryDispatch(
                    "avatar.test_unit_hot_reload", {}, projectRoot, [](std::string_view) { return true; }, respB) &&
                respB.Succeeded &&
                BridgeJson::GetString(respB.Result.get_object(), "generation").value_or("") == "B",
                "Gen B must remain active after Gen A unregisters");
        }

        // 5. Failed candidate rollback: Gen C registers, then fails startup and unregisters -> Gen B must be restored
        const BridgeCommandHandle genC = EditorBridgeCommandRegistry::Register(makePluginCmd("com.bam.avatar", "C"));
        Check(genC != InvalidBridgeCommandHandle, "Candidate Gen C registration must succeed");
        Check(EditorBridgeCommandRegistry::Unregister(genC), "Failed candidate Unregister(genC) must succeed");

        {
            BridgeRpcResponse restoredResp;
            Check(EditorBridgeCommandRegistry::TryDispatch(
                    "avatar.test_unit_hot_reload", {}, projectRoot, [](std::string_view) { return true; }, restoredResp) &&
                restoredResp.Succeeded &&
                BridgeJson::GetString(restoredResp.Result.get_object(), "generation").value_or("") == "B",
                "Rolling back failed candidate Gen C must restore previous active Gen B");
        }

        Check(EditorBridgeCommandRegistry::Unregister(genB), "Final Unregister(genB) must succeed");
        Check(EditorBridgeCommandRegistry::Unregister(coreHandle), "Unregister(coreHandle) must succeed");
    }

    void TestDeferredMultiFrameRpc(const std::filesystem::path& projectRoot)
    {
        Editor::EditorBridgeServer server;
        std::string startError;
        Check(server.Start(projectRoot, &startError), "Deferred test EditorBridgeServer::Start must succeed");

        std::atomic<bool> clientDone{ false };
        std::string clientResp;
        const std::uint16_t port = server.GetPort();
        const std::string token = server.GetToken();

        std::thread clientThread([&]()
        {
            const std::string body = R"({"jsonrpc":"2.0","id":77,"method":"viewport.capture","params":{"waitForFrames":3}})";
            const std::string req =
                "POST /rpc HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer " + token +
                "\r\nContent-Type: application/json\r\nContent-Length: " +
                std::to_string(body.size()) + "\r\n\r\n" + body;
            clientResp = SendLoopbackHttpRequest(port, req);
            clientDone.store(true, std::memory_order_release);
        });

        int ticksObserved = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!clientDone.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
        {
            ++ticksObserved;
            server.ProcessMainThreadQueueAsync([](const std::string& method, const Editor::BridgeJsonObject& params)
                -> Editor::EditorBridgeServer::AsyncRpcResult
            {
                const auto waitCount = Editor::BridgeJson::GetUint64(params, "waitForFrames").value_or(0);
                auto remaining = std::make_shared<std::uint64_t>(waitCount);
                return Editor::EditorBridgeServer::DeferredRpcStep(
                    [method, remaining]() -> std::optional<Editor::BridgeRpcResponse>
                    {
                        if (*remaining > 1)
                        {
                            --(*remaining);
                            return std::nullopt;
                        }
                        Editor::BridgeJsonObject out;
                        out["ok"] = Editor::BridgeJson::Bool(true);
                        out["method"] = Editor::BridgeJson::String(method);
                        out["deferredCompleted"] = Editor::BridgeJson::Bool(true);
                        return Editor::BridgeRpcResponse::Ok(Editor::BridgeJson::Object(std::move(out)));
                    });
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }

        clientThread.join();
        server.Stop();
        Check(ticksObserved >= 4, "Deferred multi-frame RPC must span 1 enqueue frame + 3 deferred frames");
        Check(clientResp.find("\"deferredCompleted\":true") != std::string::npos,
            "Deferred multi-frame RPC must resolve HTTP 200 JSON-RPC response on final frame");
    }

    void TestSharedJsonHelpersAndSchemaValidation()
    {
        using namespace Editor;

        BridgeJsonObject obj;
        obj["f"] = BridgeJson::Double(3.5);
        obj["i"] = BridgeJson::Int(-12);
        obj["vec"] = BridgeJson::DoubleArray({ 1.0, 2.5, 4.0 });
        obj["bad"] = BridgeJson::String("not-a-number");

        bool invalid = false;
        const auto fVal = BridgeJson::GetFiniteDouble(obj, "f", &invalid);
        Check(fVal.has_value() && std::abs(*fVal - 3.5) < 1e-6 && !invalid, "GetFiniteDouble parses finite double");

        const auto iVal = BridgeJson::GetInt64(obj, "i", &invalid);
        Check(iVal.has_value() && *iVal == -12 && !invalid, "GetInt64 parses signed integer");

        double vec[3] = {};
        Check(BridgeJson::GetFixedDoubleArray(obj, "vec", vec, 3, &invalid) && !invalid &&
            std::abs(vec[0] - 1.0) < 1e-6 && std::abs(vec[1] - 2.5) < 1e-6 && std::abs(vec[2] - 4.0) < 1e-6,
            "GetFixedDoubleArray parses fixed-length numeric array");

        bool badInvalid = false;
        Check(!BridgeJson::GetFiniteDouble(obj, "bad", &badInvalid).has_value() && badInvalid,
            "GetFiniteDouble flags invalid non-numeric value");

        std::string schemaErr;
        Check(BridgeJson::ValidateInputSchemaJson(R"({"type":"object","properties":{"x":{"type":"number"}}})", &schemaErr),
            "ValidateInputSchemaJson accepts valid object schema");
        Check(!BridgeJson::ValidateInputSchemaJson(R"({"type":"array"})", &schemaErr),
            "ValidateInputSchemaJson rejects non-object root schema");
        Check(!BridgeJson::ValidateInputSchemaJson(R"({broken-json)", &schemaErr),
            "ValidateInputSchemaJson rejects malformed JSON");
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
    TestCommandRegistry(tempRoot);
    TestDeferredMultiFrameRpc(tempRoot);
    TestSharedJsonHelpersAndSchemaValidation();

    std::filesystem::remove_all(tempRoot, ec);

    if (g_Failures != 0)
    {
        std::cerr << "EditorBridgeCheck FAILED with " << g_Failures << " failure(s).\n";
        return 1;
    }

    std::cout << "EditorBridgeCheck PASSED.\n";
    return 0;
}
