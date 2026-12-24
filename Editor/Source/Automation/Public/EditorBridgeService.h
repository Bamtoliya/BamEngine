#pragma once

#include "EditorBridgeServer.h"
#include "EditorBridgeViewModel.h"

#include <filesystem>
#include <memory>
#include <string>

namespace Editor
{
    class EditorBridgeTelemetry;
    class EditorBridgeAssetImport;

    // 에디터 메인 스레드에서 로컬 JSON-RPC 요청을 디스패치하는 브릿지 서비스.
    class EditorBridgeService final
    {
    public:
        EditorBridgeService();
        ~EditorBridgeService();

        EditorBridgeService(const EditorBridgeService&) = delete;
        EditorBridgeService& operator=(const EditorBridgeService&) = delete;

        // 설정 토글 및 프로젝트 루트 변경에 맞춰 서버 시작/중지/재시작을 동기화합니다.
        void SyncEnabledState(bool desiredEnabled, const std::filesystem::path& projectRoot);

        // Application::Run 프레임 루프(렌더 기록 밖)에서 대기 중인 RPC 요청을 처리합니다.
        void UpdateMainThread(std::size_t maxPerFrame = 8);

        void Stop();

        [[nodiscard]] bool IsRunning() const noexcept { return m_Server.IsRunning(); }
        [[nodiscard]] std::uint16_t GetPort() const noexcept { return m_Server.GetPort(); }

    private:
        EditorBridgeServer::AsyncRpcResult DispatchRpcAsync(const std::string& method, const BridgeJsonObject& params);
        BridgeRpcResponse DispatchRpc(const std::string& method, const BridgeJsonObject& params);

        BridgeRpcResponse HandleBridgePing();
        BridgeRpcResponse HandleBridgeListCommands(const BridgeJsonObject& params);
        BridgeRpcResponse HandleBridgeInvoke(const BridgeJsonObject& params);
        BridgeRpcResponse HandleEditorGetState();
        BridgeRpcResponse HandleEditorGetLogs(const BridgeJsonObject& params);
        BridgeRpcResponse HandleEditorGetStats();
        BridgeRpcResponse HandleSchemaGet(const BridgeJsonObject& params);
        BridgeRpcResponse HandleAssetsList(const BridgeJsonObject& params);
        BridgeRpcResponse HandleAssetsReload(const BridgeJsonObject& params);
        BridgeRpcResponse HandleAssetsReimport(const BridgeJsonObject& params);
        BridgeRpcResponse HandleAssetsValidate(const BridgeJsonObject& params);
        BridgeRpcResponse HandleShaderCheck(const BridgeJsonObject& params);
        BridgeRpcResponse HandleShaderCompileGraph(const BridgeJsonObject& params);

        BridgeRpcResponse HandleSceneGetHierarchy(const BridgeJsonObject& params);
        BridgeRpcResponse HandleSceneInspectEntity(const BridgeJsonObject& params);
        BridgeRpcResponse HandleSceneValidate();
        BridgeRpcResponse HandleSceneMutationSingle(const std::string& opName, const BridgeJsonObject& params);
        BridgeRpcResponse HandleSceneBatch(const BridgeJsonObject& params);
        BridgeRpcResponse HandleSceneSave(const BridgeJsonObject& params);
        BridgeRpcResponse HandleSceneOpen(const BridgeJsonObject& params);
        BridgeRpcResponse HandlePrefabCreate(const BridgeJsonObject& params);
        BridgeRpcResponse HandleSceneDuplicateEntity(const BridgeJsonObject& params);
        BridgeRpcResponse HandleSceneRaycast(const BridgeJsonObject& params);
        BridgeRpcResponse HandleSceneGetBounds(const BridgeJsonObject& params);
        BridgeRpcResponse HandleEditorSelectEntities(const BridgeJsonObject& params);
        BridgeRpcResponse HandleEditorUndoRedo(const BridgeJsonObject& params);

        EditorBridgeServer::AsyncRpcResult HandleViewportCaptureAsync(const BridgeJsonObject& params);
        BridgeRpcResponse HandleViewportCapture(const BridgeJsonObject& params);
        BridgeRpcResponse HandleViewportGetCamera();
        BridgeRpcResponse HandleViewportSetCamera(const BridgeJsonObject& params);
        BridgeRpcResponse HandleViewportGetDebugOptions();
        BridgeRpcResponse HandleViewportSetDebugOptions(const BridgeJsonObject& params);
        BridgeRpcResponse HandleViewportGetRenderSettings();
        BridgeRpcResponse HandleViewportSetRenderSettings(const BridgeJsonObject& params);
        BridgeRpcResponse HandleViewportGetPostProcess();
        BridgeRpcResponse HandleViewportSetPostProcess(const BridgeJsonObject& params);
        BridgeRpcResponse HandleViewportGetScreenEffects();
        BridgeRpcResponse HandleViewportControlScreenEffect(const BridgeJsonObject& params);
        BridgeRpcResponse HandlePieControl(const BridgeJsonObject& params);
        BridgeRpcResponse HandlePieInjectInput(const BridgeJsonObject& params);
        BridgeRpcResponse HandlePieSetTimeScale(const BridgeJsonObject& params);

        BridgeRpcResponse HandleTerrainGetInfo(const BridgeJsonObject& params);
        BridgeRpcResponse HandleTerrainSampleHeight(const BridgeJsonObject& params);
        BridgeRpcResponse HandleTerrainSculpt(const BridgeJsonObject& params);
        BridgeRpcResponse HandleTerrainPaintLayer(const BridgeJsonObject& params);

        EditorBridgeServer m_Server;
        EditorBridgeViewModel m_ViewModel;
        std::unique_ptr<EditorBridgeTelemetry> m_Telemetry;
        std::unique_ptr<EditorBridgeAssetImport> m_AssetImport;
        std::filesystem::path m_ActiveProjectRoot;
        std::uint64_t m_LastOpenPanelsSignature = 0;
        bool m_HasOpenPanelsSignature = false;
        bool m_StartFailedForCurrentConfig = false;
    };
}
