#pragma once

#include "EditorBridgeProtocol.h"
#include "EditorBridgeServer.h"
#include "PerfCaptureRecorder.h"
#include "RHIFrameMetrics.h"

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

        [[nodiscard]] std::uint64_t GetObservedFrameIndex() const noexcept { return m_ObservedFrameIndex; }
        [[nodiscard]] BridgeJsonObject BuildLastSceneLoadJson() const;
        void PopulateEditorSceneFrameStats(BridgeJsonObject& outResult) const;

        BridgeRpcResponse HandleStartPerfCapture(const BridgeJsonObject& params);
        BridgeRpcResponse HandleGetPerfCapture(const BridgeJsonObject& params);
        BridgeRpcResponse HandleGetRuntimeInfo() const;
        BridgeRpcResponse HandleGetRenderGraphStats(const BridgeJsonObject& params) const;
        BridgeRpcResponse HandleExecConsole(const BridgeJsonObject& params) const;
        BridgeRpcResponse HandleListCVars(const BridgeJsonObject& params) const;
        EditorBridgeServer::AsyncRpcResult HandleReadbackRenderTargetAsync(const BridgeJsonObject& params) const;
        BridgeRpcResponse HandleInspectLightingBuffer(const BridgeJsonObject& params) const;

    private:
        using Clock = std::chrono::steady_clock;

        struct CachedSceneFrame
        {
            bool Valid = false;
            std::uint64_t FrameIndex = 0;
            Engine::RHIFrameMetrics Metrics{};
            double ShadowCpuMs = 0.0;
            double ShadowGpuMs = 0.0;
            double GeometryCpuMs = 0.0;
            double GeometryGpuMs = 0.0;
            double LightingCpuMs = 0.0;
            double LightingGpuMs = 0.0;
            double PostProcessCpuMs = 0.0;
            double PostProcessGpuMs = 0.0;
        };

        PerfCaptureRecorder m_PerfCapture;
        std::uint64_t m_ObservedFrameIndex = 0;
        bool m_LatestFrameWasScene = false;
        CachedSceneFrame m_LastSceneFrame{};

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
