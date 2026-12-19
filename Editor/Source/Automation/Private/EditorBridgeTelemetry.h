#pragma once

#include "EditorBridgeProtocol.h"
#include "PerfCaptureRecorder.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>

namespace Editor
{
    // EditorBridgeService에서 분리한 계측·진단·콘솔 RPC 전담 상태 및 핸들러.
    class EditorBridgeTelemetry final
    {
    public:
        EditorBridgeTelemetry() = default;
        ~EditorBridgeTelemetry() = default;

        EditorBridgeTelemetry(const EditorBridgeTelemetry&) = delete;
        EditorBridgeTelemetry& operator=(const EditorBridgeTelemetry&) = delete;

        // 프레임마다 EditorBridgeService::UpdateMainThread에서 호출한다.
        void TickFrame(float dt, bool isSceneLoading);
        void NotifySceneOpenRequested(const std::filesystem::path& scenePath);
        void Reset();

        [[nodiscard]] BridgeJsonObject BuildLastSceneLoadJson() const;

        BridgeRpcResponse HandleStartPerfCapture(const BridgeJsonObject& params);
        BridgeRpcResponse HandleGetPerfCapture(const BridgeJsonObject& params);
        BridgeRpcResponse HandleGetRuntimeInfo() const;
        BridgeRpcResponse HandleGetRenderGraphStats(const BridgeJsonObject& params) const;
        BridgeRpcResponse HandleExecConsole(const BridgeJsonObject& params) const;

    private:
        using Clock = std::chrono::steady_clock;

        PerfCaptureRecorder m_PerfCapture;

        bool m_TrackingSceneLoad = false;
        Clock::time_point m_SceneLoadStart{};
        double m_ActiveMaxFrameSpikeMs = 0.0;
        std::string m_PendingScenePath;

        bool m_HasCompletedSceneLoad = false;
        std::string m_LastScenePath;
        double m_LastSceneLoadMs = 0.0;
        double m_LastSceneMaxFrameSpikeMs = 0.0;
        std::uint64_t m_LastSceneEntityCount = 0;
    };
}
