#include "PanelPluginGenerator.h"
#include "PluginDiscovery.h"
#include "RuntimePluginManifest.h"
#include "Plugin/Private/PluginBridgeSession.h"
#include "Plugin/Private/PluginLifecycleSession.h"

#include <windows.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace
{
    void Check(bool condition, const char* message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    void CheckLifecycleReplacement()
    {
        using Editor::PluginLifecycleApiV1;
        using Editor::PluginLifecycleSession;

        static std::string events;
        events.clear();
        const PluginLifecycleApiV1 first{ 1, [] { events += 'A'; return true; }, [] { events += 'a'; } };
        const PluginLifecycleApiV1 rejected{ 1, [] { events += 'X'; return false; }, [] { events += 'x'; } };
        const PluginLifecycleApiV1 second{ 1, [] { events += 'B'; return true; }, [] { events += 'b'; } };
        Editor::PluginModule candidate;
        std::shared_ptr<PluginLifecycleSession> active;
        Check(PluginLifecycleSession::Replace(active, candidate, first), "first startup failed");
        const std::weak_ptr<PluginLifecycleSession> original = active;
        Check(!PluginLifecycleSession::Replace(active, candidate, rejected), "failed startup accepted");
        Check(!original.expired() && events == "AX", "failed replacement shut down a generation");
        Check(PluginLifecycleSession::Replace(active, candidate, second), "second startup failed");
        Check(original.expired() && events == "AXBa", "replacement order or shutdown count");
        active.reset();
        Check(events == "AXBab", "unload missed shutdown");

        {
            std::shared_ptr<PluginLifecycleSession> scoped;
            const PluginLifecycleApiV1 optional{ 1, nullptr, [] { events += 'c'; } };
            Check(PluginLifecycleSession::Replace(scoped, candidate, optional), "optional startup rejected");
        }
        Check(events == "AXBabc", "scope exit missed shutdown");
    }

    struct TemporaryProject
    {
        std::filesystem::path Root;

        TemporaryProject()
        {
            Root = std::filesystem::temp_directory_path() /
                (L"BamPanelPluginCheck_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64()));
            Check(std::filesystem::create_directory(Root), "temporary directory already exists");
        }

        ~TemporaryProject()
        {
            std::error_code error;
            std::filesystem::remove_all(Root, error);
        }
    };

    std::string ReadFile(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        Check(file.is_open(), "cannot read generated file");
        return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    }

    void CheckManifestMcpCommands(const std::filesystem::path& tempRoot)
    {
        const std::string manifestJson = R"JSON({
            "manifestVersion": 1,
            "id": "com.bam.sample_bridge",
            "name": "Sample Bridge",
            "version": "1.2.0",
            "contentRoot": "Content",
            "modules": [
                {
                    "id": "SampleBridgeRuntime",
                    "environment": "Runtime",
                    "apiVersion": 1,
                    "sdkCompatibility": "",
                    "binary": "Binaries/SampleBridgeRuntime.dll"
                }
            ],
            "provides": {
                "components": ["SampleComponent"],
                "systems": ["SampleSystem"],
                "panels": ["Sample Panel"],
                "mcpCommands": [
                    "plugin.sample_bridge.get_state",
                    "plugin.sample_bridge.apply_filter"
                ]
            }
        })JSON";

        const auto manifestPath = tempRoot / "sample_bridge_plugin.json";
        {
            std::ofstream out(manifestPath, std::ios::binary);
            out << manifestJson;
        }

        Editor::PluginManifest editorManifest;
        Check(Editor::ReadPluginManifest(manifestPath, editorManifest) == Editor::EPluginManifestResult::Success,
            "ReadPluginManifest rejected provides.mcpCommands");
        Check(editorManifest.provides.mcpCommands.size() == 2 &&
            editorManifest.provides.mcpCommands[0] == "plugin.sample_bridge.get_state" &&
            editorManifest.provides.mcpCommands[1] == "plugin.sample_bridge.apply_filter",
            "Editor PluginManifestProvides.mcpCommands mismatch");

        Engine::RuntimePluginManifest runtimeManifest;
        std::string parseError;
        Check(Engine::RuntimePluginManifest::ParseJson(manifestJson, {}, runtimeManifest, &parseError),
            parseError.empty() ? "RuntimePluginManifest::ParseJson rejected provides.mcpCommands" : parseError.c_str());
        Check(runtimeManifest.Provides.McpCommands.size() == 2 &&
            runtimeManifest.Provides.McpCommands[0] == "plugin.sample_bridge.get_state" &&
            runtimeManifest.Provides.McpCommands[1] == "plugin.sample_bridge.apply_filter",
            "RuntimePluginProvidesDesc.McpCommands mismatch");
    }

#if BAM_WITH_EDITOR_AUTOMATION
    struct MockPluginPanelState
    {
        int FilterGain = 3;
    };

    void InvokeGenAStatus(const Editor::PluginBridgeInvokeV1* call)
    {
        const char* payload = R"({"generation":"A","ok":true})";
        call->WriteOk(call->ResponseContext, payload, std::strlen(payload));
    }

    void InvokeGenAPanelFilter(const Editor::PluginBridgeInvokeV1* call)
    {
        if (!call->PanelInstance)
        {
            call->WriteError(call->ResponseContext, "MISSING_INSTANCE", "PanelInstance was null", -32000);
            return;
        }
        auto* panel = static_cast<MockPluginPanelState*>(call->PanelInstance);
        panel->FilterGain += 10;
        const std::string payload = "{\"generation\":\"A\",\"filterGain\":" + std::to_string(panel->FilterGain) + "}";
        call->WriteOk(call->ResponseContext, payload.c_str(), payload.size());
    }

    void InvokeGenBStatus(const Editor::PluginBridgeInvokeV1* call)
    {
        const char* payload = R"({"generation":"B","ok":true})";
        call->WriteOk(call->ResponseContext, payload, std::strlen(payload));
    }

    void CheckPluginBridgeSessionLifecycle(const std::filesystem::path& projectRoot)
    {
        using namespace Editor;

        MockPluginPanelState panelState{};
        bool panelOpen = false;
        auto panelResolver = [&panelState, &panelOpen](std::wstring_view panelId, void*& outInstance) -> bool
        {
            if (panelId == L"Editor.User.TestBridge" && panelOpen)
            {
                outInstance = &panelState;
                return true;
            }
            outInstance = nullptr;
            return false;
        };

        const PluginBridgeCommandDescV1 genACommands[] = {
            {
                "plugin.user_bridge.get_status",
                "Read status from generation A",
                R"({"type":"object"})",
                nullptr,
                PluginBridgeFlagReadOnlyV1,
                &InvokeGenAStatus,
                nullptr
            },
            {
                "plugin.user_bridge.bump_filter",
                "Mutate open panel state",
                R"({"type":"object"})",
                L"Editor.User.TestBridge",
                PluginBridgeFlagSupportsUndoV1,
                &InvokeGenAPanelFilter,
                nullptr
            }
        };
        const PluginBridgeApiV1 genAApi{
            1,
            sizeof(PluginBridgeApiV1),
            sizeof(PluginBridgeCommandDescV1),
            2,
            genACommands
        };

        std::shared_ptr<PluginBridgeSession> activeSession;
        std::string err;
        Check(PluginBridgeSession::TryCreateFromApi(
            &genAApi, "user.panel.TestBridge", EBridgeCommandOrigin::CustomPlugin, panelResolver, activeSession, &err) &&
            activeSession && activeSession->GetCommandCount() == 2,
            err.empty() ? "Gen A PluginBridgeSession creation failed" : err.c_str());

        auto alwaysEnabled = [](std::string_view) { return true; };

        // 1) 모듈 전역 명령 호출 (Gen A)
        BridgeRpcResponse resp;
        Check(EditorBridgeCommandRegistry::TryDispatch(
            "plugin.user_bridge.get_status", BridgeJsonObject{}, projectRoot, alwaysEnabled, resp) && resp.Succeeded,
            "Gen A status dispatch failed");
        const auto* objA = resp.Result.get_if<BridgeJsonObject>();
        Check(objA && BridgeJson::GetString(*objA, "generation").value_or("") == "A", "Gen A response mismatch");

        // 2) TargetPanelId가 닫혀 있을 때 PANEL_NOT_OPEN 반환, 열렸을 때 PanelInstance 주입 검증
        Check(EditorBridgeCommandRegistry::TryDispatch(
            "plugin.user_bridge.bump_filter", BridgeJsonObject{}, projectRoot, alwaysEnabled, resp) &&
            !resp.Succeeded && resp.ErrorCode == "PANEL_NOT_OPEN",
            "Closed panel did not return PANEL_NOT_OPEN");

        panelOpen = true;
        Check(EditorBridgeCommandRegistry::TryDispatch(
            "plugin.user_bridge.bump_filter", BridgeJsonObject{}, projectRoot, alwaysEnabled, resp) &&
            resp.Succeeded && panelState.FilterGain == 13,
            "Open panel did not receive PanelInstance");

        // 3) 잘못된 후보 세대(예: 첫 명령은 덮어썼으나 두 번째 명령이 예약 코어 접두사 침범) -> 원자적 롤백 후 Gen A 보존 검증
        const PluginBridgeCommandDescV1 badCandidateCommands[] = {
            {
                "plugin.user_bridge.get_status",
                "Candidate status before failure",
                nullptr,
                nullptr,
                PluginBridgeFlagReadOnlyV1,
                &InvokeGenBStatus,
                nullptr
            },
            {
                "scene.hijack_core",
                "Illegal core prefix from custom plugin",
                nullptr,
                nullptr,
                0,
                &InvokeGenBStatus,
                nullptr
            }
        };
        const PluginBridgeApiV1 badCandidateApi{
            1,
            sizeof(PluginBridgeApiV1),
            sizeof(PluginBridgeCommandDescV1),
            2,
            badCandidateCommands
        };

        std::shared_ptr<PluginBridgeSession> failedSession;
        Check(!PluginBridgeSession::TryCreateFromApi(
            &badCandidateApi, "user.panel.TestBridge", EBridgeCommandOrigin::CustomPlugin, panelResolver, failedSession, &err) &&
            !failedSession,
            "Hijack candidate should have been rejected");

        Check(EditorBridgeCommandRegistry::TryDispatch(
            "plugin.user_bridge.get_status", BridgeJsonObject{}, projectRoot, alwaysEnabled, resp) && resp.Succeeded,
            "Gen A status missing after failed candidate rollback");
        objA = resp.Result.get_if<BridgeJsonObject>();
        Check(objA && BridgeJson::GetString(*objA, "generation").value_or("") == "A",
            "Rollback did not restore Gen A handler");

        // 4) 정상 핫리로드 세대 교체(Gen B 등록 성공 후 Gen A 세션 해제 -> Gen B 핸들러 유지 + 삭제된 bump_filter 제거)
        const PluginBridgeCommandDescV1 genBCommands[] = {
            {
                "plugin.user_bridge.get_status",
                "Read status from generation B",
                R"({"type":"object"})",
                nullptr,
                PluginBridgeFlagReadOnlyV1,
                &InvokeGenBStatus,
                nullptr
            }
        };
        const PluginBridgeApiV1 genBApi{
            1,
            sizeof(PluginBridgeApiV1),
            sizeof(PluginBridgeCommandDescV1),
            1,
            genBCommands
        };

        std::shared_ptr<PluginBridgeSession> nextSession;
        Check(PluginBridgeSession::TryCreateFromApi(
            &genBApi, "user.panel.TestBridge", EBridgeCommandOrigin::CustomPlugin, panelResolver, nextSession, &err) &&
            nextSession,
            "Gen B PluginBridgeSession creation failed");
        activeSession = std::move(nextSession); // 구세대(Gen A) 세션 소멸 -> PreviousGeneration 및 삭제된 명령 해제

        Check(EditorBridgeCommandRegistry::TryDispatch(
            "plugin.user_bridge.get_status", BridgeJsonObject{}, projectRoot, alwaysEnabled, resp) && resp.Succeeded,
            "Gen B status dispatch failed after Gen A unload");
        const auto* objB = resp.Result.get_if<BridgeJsonObject>();
        Check(objB && BridgeJson::GetString(*objB, "generation").value_or("") == "B",
            "Gen B handler was overwritten by Gen A destruction");

        Check(!EditorBridgeCommandRegistry::TryDispatch(
            "plugin.user_bridge.bump_filter", BridgeJsonObject{}, projectRoot, alwaysEnabled, resp),
            "Removed Gen A command remained registered in Gen B");

        // 5) 최종 언로드 시 등록 완전 정리 검증
        activeSession.reset();
        Check(!EditorBridgeCommandRegistry::TryDispatch(
            "plugin.user_bridge.get_status", BridgeJsonObject{}, projectRoot, alwaysEnabled, resp),
            "Unloaded plugin command remained in registry");
    }
#endif
}

int main()
{
    try
    {
        CheckLifecycleReplacement();
        TemporaryProject project;
        CheckManifestMcpCommands(project.Root);
#if BAM_WITH_EDITOR_AUTOMATION
        CheckPluginBridgeSessionLifecycle(project.Root);
#endif
        const auto editor = project.Root / "Editor" / "Source" / "HotReload" / "Public";
        const auto engine = project.Root / "Engine" / "Source" / "Core" / "Module" / "Public";
        std::filesystem::create_directories(editor);
        std::filesystem::create_directories(engine);
        std::ofstream(editor / "EditorPanelPluginApi.h").put('\n');
        std::ofstream(engine / "ModuleApiExport.h").put('\n');

        Editor::PanelPluginOptions options{"Example", "My \"Panel\" 한", "1.0.0", 640, 480};
        std::filesystem::path created;
        auto invalid = options;
        invalid.Identifier = "../outside";
        Check(Editor::CreatePanelPlugin(project.Root, invalid, created) ==
            Editor::EPanelPluginCreateResult::InvalidIdentifier && created.empty(), "invalid identifier accepted");
        invalid = options;
        invalid.DisplayName = "hidden##name";
        Check(Editor::CreatePanelPlugin(project.Root, invalid, created) ==
            Editor::EPanelPluginCreateResult::InvalidName, "invalid panel name accepted");
        invalid = options;
        invalid.Width = 239;
        Check(Editor::CreatePanelPlugin(project.Root, invalid, created) ==
            Editor::EPanelPluginCreateResult::InvalidSize, "invalid panel size accepted");
        invalid = options;
        invalid.Version = "1.0/0";
        Check(Editor::CreatePanelPlugin(project.Root, invalid, created) ==
            Editor::EPanelPluginCreateResult::InvalidVersion, "invalid version accepted");

        Check(Editor::CreatePanelPlugin(project.Root, options, created) ==
            Editor::EPanelPluginCreateResult::Success, "plugin generation failed");
        Editor::PluginManifest manifest;
        Check(Editor::ReadPluginManifest(created / "plugin.json", manifest) ==
            Editor::EPluginManifestResult::Success, "generated manifest is invalid");
        Check(manifest.name == options.DisplayName && manifest.id == "user.panel.Example" &&
            manifest.modules.size() == 1 && manifest.modules[0].binary == "Binaries/Win64/UserPanel_Example.dll",
            "generated manifest metadata differs");
        const auto source = ReadFile(created / "Panel.cpp");
        Check(source.find("My \\\"Panel\\\"") != std::string::npos, "display name was not escaped");
        Check(source.find("\\xED\"\"\\x95\"\"\\x9C") != std::string::npos, "UTF-8 name was not preserved");
        Check(source.find("640.0f, 480.0f") != std::string::npos, "panel dimensions differ");
        Check(source.find("BamPlugin_GetBridgeApiV1") != std::string::npos, "bridge API sample comment missing");
        Check(ReadFile(created / "CMakeLists.txt").find("UserPanel_Example") != std::string::npos,
            "build target is missing");
        Check(Editor::CreatePanelPlugin(project.Root, options, created) ==
            Editor::EPanelPluginCreateResult::DirectoryExists, "existing plugin was overwritten");
        Check(ReadFile(project.Root / "Plugins" / "UserPanel_Example" / "Panel.cpp") == source,
            "existing source changed");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
