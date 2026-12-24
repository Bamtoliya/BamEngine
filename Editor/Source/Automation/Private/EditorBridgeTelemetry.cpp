#include "EditorBridgeTelemetry.h"

#include "Application.h"
#include "BaseViewportPanel.h"
#include "ConsoleRegistry.h"
#include "DeferredProfilePasses.h"
#include "Functions.h"
#include "IDComponent.h"
#include "ImGuiManager.h"
#include "LightManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RGTransientHeapAllocator.h"
#include "RGTransientResourcePool.h"
#include "RenderTarget.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "SceneEditHistory.h"
#include "SceneManager.h"
#include "SceneViewportPanel.h"
#include "TextureReadbackPng.h"
#include "TimeManager.h"
#include "Unicode.h"

#include <algorithm>
#include <cmath>
#include <string_view>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace Editor
{
    namespace
    {
        BridgeJsonValue MakeDouble(double value)
        {
            BridgeJsonValue number;
            number.data = std::isfinite(value) ? value : 0.0;
            return number;
        }

        const char* ConsoleResultCodeToString(Engine::EConsoleResultCode code) noexcept
        {
            switch (code)
            {
            case Engine::EConsoleResultCode::Ok:               return "Ok";
            case Engine::EConsoleResultCode::Empty:            return "Empty";
            case Engine::EConsoleResultCode::UnknownCommand:   return "UnknownCommand";
            case Engine::EConsoleResultCode::InvalidArguments: return "InvalidArguments";
            case Engine::EConsoleResultCode::TypeMismatch:     return "TypeMismatch";
            case Engine::EConsoleResultCode::OutOfRange:       return "OutOfRange";
            case Engine::EConsoleResultCode::ReadOnly:         return "ReadOnly";
            case Engine::EConsoleResultCode::CheatBlocked:     return "CheatBlocked";
            case Engine::EConsoleResultCode::FileNotFound:     return "FileNotFound";
            case Engine::EConsoleResultCode::ExecutionFailed:  return "ExecutionFailed";
            default:                                           return "Unknown";
            }
        }

        bool IsBlockedConsoleCommand(std::string_view lowerCmd) noexcept
        {
            return lowerCmd == "quit" || lowerCmd == "exit" || lowerCmd == "shutdown" ||
                lowerCmd == "crash" || lowerCmd == "trigger_crash" || lowerCmd == "abort" ||
                lowerCmd == "terminate";
        }

        std::uint64_t CountCurrentSceneEntities()
        {
            if (!Engine::SceneManager::IsCreated())
                return 0;
            auto* scene = Engine::SceneManager::Get().GetCurrentScene();
            if (!scene)
                return 0;
            std::uint64_t count = 0;
            const auto view = scene->GetRegistry().view<Engine::IDComponent>();
            for (const auto entity : view)
            {
                (void)entity;
                ++count;
            }
            return count;
        }

        bool MatchesPassNameOrSuffix(std::wstring_view actualName, std::wstring_view targetName) noexcept
        {
            if (actualName == targetName)
                return true;
            if (actualName.size() > targetName.size() &&
                actualName[actualName.size() - targetName.size() - 1] == L'_' &&
                actualName.substr(actualName.size() - targetName.size()) == targetName)
            {
                return true;
            }
            return false;
        }

        const Engine::RHIPassMetric* FindPassMetricByName(const Engine::RHIFrameMetrics& metrics, const std::string& passName)
        {
            const std::wstring wideName = Engine::Utf8ToPath(passName).wstring();
            for (const auto& metric : metrics.PassMetrics)
            {
                if (MatchesPassNameOrSuffix(metric.PassName, wideName))
                    return &metric;
            }
            return nullptr;
        }

        void AccumulatePassMetricByName(const Engine::RHIFrameMetrics& metrics, std::wstring_view targetName,
            double& outCpuMs, double& outGpuMs) noexcept
        {
            for (const auto& metric : metrics.PassMetrics)
            {
                if (MatchesPassNameOrSuffix(metric.PassName, targetName))
                {
                    outCpuMs += static_cast<double>(metric.CPUTimeMs);
                    outGpuMs += static_cast<double>(metric.GPUTimeMs);
                }
            }
        }

        bool IsSceneRenderFrame(const Engine::RHIFrameMetrics& metrics) noexcept
        {
            if (!metrics.Available)
                return false;
            if (metrics.GetTotalDrawCalls() > 0)
                return true;
            static constexpr std::wstring_view kScenePasses[] = {
                L"Shadow", L"PointShadow", L"Geometry", L"Lighting",
                L"Opaque", L"Forward", L"Transparent", L"PostProcess"
            };
            for (const auto& pass : metrics.PassMetrics)
            {
                for (const std::wstring_view scenePass : kScenePasses)
                {
                    if (MatchesPassNameOrSuffix(pass.PassName, scenePass))
                        return true;
                }
            }
            return false;
        }

        const char* RGResourceStateToName(Engine::ERGResourceState state) noexcept
        {
            switch (state)
            {
            case Engine::ERGResourceState::Common:           return "Common";
            case Engine::ERGResourceState::RenderTarget:     return "RenderTarget";
            case Engine::ERGResourceState::DepthWrite:       return "DepthWrite";
            case Engine::ERGResourceState::DepthRead:        return "DepthRead";
            case Engine::ERGResourceState::ShaderResource:   return "ShaderResource";
            case Engine::ERGResourceState::UnorderedAccess:  return "UnorderedAccess";
            case Engine::ERGResourceState::CopySource:       return "CopySource";
            case Engine::ERGResourceState::CopyDest:         return "CopyDest";
            case Engine::ERGResourceState::IndirectArgument: return "IndirectArgument";
            case Engine::ERGResourceState::Present:          return "Present";
            default:                                         return "Common";
            }
        }

        const char* RGResourceStateToDX12Name(Engine::ERGResourceState state) noexcept
        {
            switch (state)
            {
            case Engine::ERGResourceState::Common:           return "COMMON";
            case Engine::ERGResourceState::RenderTarget:     return "RENDER_TARGET";
            case Engine::ERGResourceState::DepthWrite:       return "DEPTH_WRITE";
            case Engine::ERGResourceState::DepthRead:        return "DEPTH_READ";
            case Engine::ERGResourceState::ShaderResource:   return "PIXEL_SHADER_RESOURCE|NON_PIXEL_SHADER_RESOURCE";
            case Engine::ERGResourceState::UnorderedAccess:  return "UNORDERED_ACCESS";
            case Engine::ERGResourceState::CopySource:       return "COPY_SOURCE";
            case Engine::ERGResourceState::CopyDest:         return "COPY_DEST";
            case Engine::ERGResourceState::IndirectArgument: return "INDIRECT_ARGUMENT";
            case Engine::ERGResourceState::Present:          return "PRESENT";
            default:                                         return "COMMON";
            }
        }

        const char* RGTextureFormatCodeToName(std::uint32_t formatCode) noexcept
        {
            switch (formatCode)
            {
            case 1u: return "D32_FLOAT";
            case 2u: return "R8G8B8A8_UNORM";
            case 3u: return "R16G16B16A16_FLOAT";
            default: return "UNKNOWN";
            }
        }

        const char* RGAliasingGroupToName(Engine::ERGAliasingGroup group) noexcept
        {
            switch (group)
            {
            case Engine::ERGAliasingGroup::RenderTargetDepth: return "RenderTargetDepth";
            case Engine::ERGAliasingGroup::NonRTDSTexture:    return "NonRTDSTexture";
            case Engine::ERGAliasingGroup::Buffer:            return "Buffer";
            case Engine::ERGAliasingGroup::Unified:
            default:                                          return "Unified";
            }
        }

        void QueryProcessMemoryMB(double& outPrivateMB, double& outWorkingSetMB)
        {
            outPrivateMB = 0.0;
            outWorkingSetMB = 0.0;
#if defined(_WIN32)
            PROCESS_MEMORY_COUNTERS_EX pmc{};
            if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
            {
                constexpr double MiB = 1024.0 * 1024.0;
                outPrivateMB = static_cast<double>(pmc.PrivateUsage) / MiB;
                outWorkingSetMB = static_cast<double>(pmc.WorkingSetSize) / MiB;
            }
#endif
        }
    }

    void EditorBridgeTelemetry::TickFrame(float dt, bool isSceneLoading)
    {
        ++m_ObservedFrameIndex;

        if (!isSceneLoading && Engine::Renderer::IsCreated())
        {
            if (const auto* rhi = Engine::Renderer::Get().GetRHI())
            {
                const auto& frame = rhi->GetLastFrameMetrics();
                m_LatestFrameWasScene = IsSceneRenderFrame(frame);
                if (m_LatestFrameWasScene)
                {
                    m_LastSceneFrame = {};
                    m_LastSceneFrame.Valid = true;
                    m_LastSceneFrame.FrameIndex = m_ObservedFrameIndex;
                    m_LastSceneFrame.Metrics = frame;
                    AccumulatePassMetricByName(frame, L"Shadow", m_LastSceneFrame.ShadowCpuMs, m_LastSceneFrame.ShadowGpuMs);
                    AccumulatePassMetricByName(frame, L"PointShadow", m_LastSceneFrame.ShadowCpuMs, m_LastSceneFrame.ShadowGpuMs);
                    AccumulatePassMetricByName(frame, L"Geometry", m_LastSceneFrame.GeometryCpuMs, m_LastSceneFrame.GeometryGpuMs);
                    AccumulatePassMetricByName(frame, L"Lighting", m_LastSceneFrame.LightingCpuMs, m_LastSceneFrame.LightingGpuMs);
                    AccumulatePassMetricByName(frame, L"PostProcess", m_LastSceneFrame.PostProcessCpuMs, m_LastSceneFrame.PostProcessGpuMs);
                }
            }
        }
        else
        {
            m_LatestFrameWasScene = false;
        }

        if (m_PerfCapture.IsRecording())
            m_PerfCapture.Sample(dt);

        if (m_TrackingSceneLoad)
        {
            const double frameMs = std::isfinite(dt) ? static_cast<double>(dt) * 1000.0 : 0.0;
            if (frameMs > m_ActiveMaxFrameSpikeMs)
                m_ActiveMaxFrameSpikeMs = frameMs;

            if (!isSceneLoading)
            {
                m_LastSceneLoadMs = std::chrono::duration<double, std::milli>(Clock::now() - m_SceneLoadStart).count();
                m_LastSceneMaxFrameSpikeMs = m_ActiveMaxFrameSpikeMs;
                m_LastScenePath = m_PendingScenePath;
                m_LastSceneEntityCount = CountCurrentSceneEntities();
                m_HasCompletedSceneLoad = true;
                m_TrackingSceneLoad = false;
            }
        }
    }

    void EditorBridgeTelemetry::NotifySceneOpenRequested(const std::filesystem::path& scenePath)
    {
        m_PendingScenePath = Engine::Unicode::WideToUtf8(scenePath.wstring());
        m_SceneLoadStart = Clock::now();
        m_ActiveMaxFrameSpikeMs = 0.0;
        m_TrackingSceneLoad = true;
        m_LatestFrameWasScene = false;
        m_LastSceneFrame = {};
    }

    void EditorBridgeTelemetry::Reset()
    {
        if (m_PerfCapture.IsRecording())
            m_PerfCapture.Stop();
        m_TrackingSceneLoad = false;
        m_PendingScenePath.clear();
        m_ActiveMaxFrameSpikeMs = 0.0;
        m_ObservedFrameIndex = 0;
        m_LatestFrameWasScene = false;
        m_LastSceneFrame = {};
    }

    void EditorBridgeTelemetry::PopulateEditorSceneFrameStats(BridgeJsonObject& outResult) const
    {
        const Engine::RHI* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
        if (rhi == nullptr)
        {
            outResult["editorUiOnly"] = BridgeJson::Bool(false);
            outResult["immediateFrameEditorUiOnly"] = BridgeJson::Bool(false);
            outResult["hasSceneFrame"] = BridgeJson::Bool(false);
            outResult["frameSource"] = BridgeJson::String("unavailable");
            return;
        }

        const Engine::RHIFrameMetrics& live = rhi->GetLastFrameMetrics();
        const bool liveIsScene = IsSceneRenderFrame(live);

        CachedSceneFrame activeScene{};
        if (liveIsScene)
        {
            activeScene.Valid = true;
            activeScene.FrameIndex = m_ObservedFrameIndex;
            activeScene.Metrics = live;
            AccumulatePassMetricByName(live, L"Shadow", activeScene.ShadowCpuMs, activeScene.ShadowGpuMs);
            AccumulatePassMetricByName(live, L"PointShadow", activeScene.ShadowCpuMs, activeScene.ShadowGpuMs);
            AccumulatePassMetricByName(live, L"Geometry", activeScene.GeometryCpuMs, activeScene.GeometryGpuMs);
            AccumulatePassMetricByName(live, L"Lighting", activeScene.LightingCpuMs, activeScene.LightingGpuMs);
            AccumulatePassMetricByName(live, L"PostProcess", activeScene.PostProcessCpuMs, activeScene.PostProcessGpuMs);
        }
        else if (m_LastSceneFrame.Valid)
        {
            activeScene = m_LastSceneFrame;
        }

        if (!liveIsScene && live.Available)
        {
            BridgeJsonObject uiObj;
            uiObj["drawCalls"] = BridgeJson::Uint(live.DrawCalls);
            uiObj["indexedDrawCalls"] = BridgeJson::Uint(live.IndexedDrawCalls);
            uiObj["totalDrawCalls"] = BridgeJson::Uint(live.GetTotalDrawCalls());
            uiObj["totalCpuTimeMs"] = MakeDouble(live.TotalCPUTimeMs);
            uiObj["totalGpuTimeMs"] = MakeDouble(live.TotalGPUTimeMs);
            outResult["editorUiFrame"] = BridgeJson::Object(std::move(uiObj));
        }

        outResult["immediateFrameEditorUiOnly"] = BridgeJson::Bool(!liveIsScene);
        if (!activeScene.Valid)
        {
            outResult["editorUiOnly"] = BridgeJson::Bool(true);
            outResult["hasSceneFrame"] = BridgeJson::Bool(false);
            outResult["frameSource"] = BridgeJson::String("editorUiOnly");
            return;
        }

        outResult["editorUiOnly"] = BridgeJson::Bool(false);
        outResult["hasSceneFrame"] = BridgeJson::Bool(true);
        outResult["frameSource"] = BridgeJson::String(liveIsScene ? "liveSceneFrame" : "lastCachedSceneFrame");

        const auto& sm = activeScene.Metrics;
        outResult["metricsAvailable"] = BridgeJson::Bool(sm.Available);
        outResult["renderSucceeded"] = BridgeJson::Bool(sm.RenderSucceeded);
        outResult["drawCalls"] = BridgeJson::Uint(sm.DrawCalls);
        outResult["indexedDrawCalls"] = BridgeJson::Uint(sm.IndexedDrawCalls);
        outResult["totalDrawCalls"] = BridgeJson::Uint(sm.GetTotalDrawCalls());
        outResult["submittedVertices"] = BridgeJson::Uint(sm.SubmittedVertices);
        outResult["submittedIndices"] = BridgeJson::Uint(sm.SubmittedIndices);
        outResult["totalCpuTimeMs"] = MakeDouble(sm.TotalCPUTimeMs);
        outResult["totalGpuTimeMs"] = MakeDouble(sm.TotalGPUTimeMs);
        if (live.MemoryStats.DedicatedVRAMBudgetMB == 0 && live.MemoryStats.DedicatedVRAMUsageMB == 0)
        {
            outResult["vramBudgetMB"] = BridgeJson::Uint(sm.MemoryStats.DedicatedVRAMBudgetMB);
            outResult["vramUsageMB"] = BridgeJson::Uint(sm.MemoryStats.DedicatedVRAMUsageMB);
            outResult["sharedSystemMemoryUsageMB"] = BridgeJson::Uint(sm.MemoryStats.SharedSystemMemoryUsageMB);
            outResult["allocatedDescriptors"] = BridgeJson::Uint(sm.MemoryStats.AllocatedDescriptors);
        }

        const std::uint64_t framesAgo = (m_ObservedFrameIndex >= activeScene.FrameIndex)
            ? (m_ObservedFrameIndex - activeScene.FrameIndex) : 0ULL;

        BridgeJsonObject sceneObj;
        sceneObj["frameIndex"] = BridgeJson::Uint(activeScene.FrameIndex);
        sceneObj["framesAgo"] = BridgeJson::Uint(framesAgo);
        sceneObj["renderSucceeded"] = BridgeJson::Bool(sm.RenderSucceeded);
        sceneObj["drawCalls"] = BridgeJson::Uint(sm.GetTotalDrawCalls());
        sceneObj["nonIndexedDrawCalls"] = BridgeJson::Uint(sm.DrawCalls);
        sceneObj["indexedDrawCalls"] = BridgeJson::Uint(sm.IndexedDrawCalls);
        sceneObj["totalDrawCalls"] = BridgeJson::Uint(sm.GetTotalDrawCalls());
        sceneObj["submittedVertices"] = BridgeJson::Uint(sm.SubmittedVertices);
        sceneObj["submittedIndices"] = BridgeJson::Uint(sm.SubmittedIndices);
        sceneObj["totalCpuTimeMs"] = MakeDouble(sm.TotalCPUTimeMs);
        sceneObj["totalGpuTimeMs"] = MakeDouble(sm.TotalGPUTimeMs);
        sceneObj["shadowCpuMs"] = MakeDouble(activeScene.ShadowCpuMs);
        sceneObj["shadowGpuMs"] = MakeDouble(activeScene.ShadowGpuMs);
        sceneObj["geometryCpuMs"] = MakeDouble(activeScene.GeometryCpuMs);
        sceneObj["geometryGpuMs"] = MakeDouble(activeScene.GeometryGpuMs);
        sceneObj["lightingCpuMs"] = MakeDouble(activeScene.LightingCpuMs);
        sceneObj["lightingGpuMs"] = MakeDouble(activeScene.LightingGpuMs);
        sceneObj["postProcessCpuMs"] = MakeDouble(activeScene.PostProcessCpuMs);
        sceneObj["postProcessGpuMs"] = MakeDouble(activeScene.PostProcessGpuMs);
        outResult["lastSceneFrame"] = BridgeJson::Object(std::move(sceneObj));
    }

    BridgeJsonObject EditorBridgeTelemetry::BuildLastSceneLoadJson() const
    {
        BridgeJsonObject obj;
        obj["inProgress"] = BridgeJson::Bool(m_TrackingSceneLoad);
        obj["hasResult"] = BridgeJson::Bool(m_HasCompletedSceneLoad);
        obj["path"] = BridgeJson::String(m_TrackingSceneLoad ? m_PendingScenePath : m_LastScenePath);
        obj["loadTimeMs"] = MakeDouble(m_TrackingSceneLoad
            ? std::chrono::duration<double, std::milli>(Clock::now() - m_SceneLoadStart).count()
            : m_LastSceneLoadMs);
        obj["maxFrameSpikeMs"] = MakeDouble(m_TrackingSceneLoad ? m_ActiveMaxFrameSpikeMs : m_LastSceneMaxFrameSpikeMs);
        obj["entityCount"] = BridgeJson::Uint(m_TrackingSceneLoad ? CountCurrentSceneEntities() : m_LastSceneEntityCount);
        return obj;
    }

    BridgeRpcResponse EditorBridgeTelemetry::HandleStartPerfCapture(const BridgeJsonObject& params)
    {
        if (!Engine::Renderer::IsCreated() || Engine::Renderer::Get().GetRHI() == nullptr)
            return BridgeRpcResponse::Fail("RENDERER_UNAVAILABLE", "Renderer/RHI is not initialized.");

        const std::uint64_t rawFrames = BridgeJson::GetUint64(params, "targetFrames").value_or(300);
        if (rawFrames == 0 || rawFrames > PerfCaptureRecorder::MaxFrames)
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE",
                "telemetry.start_perf_capture 'targetFrames' must be between 1 and " + std::to_string(PerfCaptureRecorder::MaxFrames) + ".");
        }

        const std::string label = BridgeJson::GetString(params, "label").value_or("mcp_capture");
        const bool stopIfRunning = BridgeJson::GetBool(params, "stopIfRunning").value_or(true);
        if (m_PerfCapture.IsRecording())
        {
            if (!stopIfRunning)
                return BridgeRpcResponse::Fail("CAPTURE_ALREADY_RUNNING", "A performance capture is already in progress.");
            m_PerfCapture.Stop();
        }

        m_PerfCapture.Start(static_cast<Engine::uint32>(rawFrames), label);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["recording"] = BridgeJson::Bool(m_PerfCapture.IsRecording());
        result["targetFrames"] = BridgeJson::Uint(m_PerfCapture.GetTargetCount());
        result["label"] = BridgeJson::String(label);
        result["adapter"] = BridgeJson::String(m_PerfCapture.GetAdapterName());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeTelemetry::HandleGetPerfCapture(const BridgeJsonObject& params)
    {
        const bool stopNow = BridgeJson::GetBool(params, "stop").value_or(false);
        if (stopNow && m_PerfCapture.IsRecording())
            m_PerfCapture.Stop();

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["recording"] = BridgeJson::Bool(m_PerfCapture.IsRecording());
        result["recordedFrames"] = BridgeJson::Uint(m_PerfCapture.GetRecordedCount());
        result["targetFrames"] = BridgeJson::Uint(m_PerfCapture.GetTargetCount());
        result["adapter"] = BridgeJson::String(m_PerfCapture.GetAdapterName());
        result["vramPeakMB"] = BridgeJson::Uint(m_PerfCapture.GetPeakVRAMMB());
        result["vramMeanMB"] = MakeDouble(m_PerfCapture.GetMeanVRAMMB());
        result["csvPath"] = BridgeJson::String(m_PerfCapture.GetResultPath());
        result["error"] = BridgeJson::String(m_PerfCapture.GetError());

        BridgeJsonArray summaryArray;
        for (const auto& row : m_PerfCapture.GetSummary())
        {
            BridgeJsonObject item;
            item["name"] = BridgeJson::String(row.CsvName ? row.CsvName : "");
            item["mean"] = MakeDouble(row.Mean);
            item["p50"] = MakeDouble(row.P50);
            item["p95"] = MakeDouble(row.P95);
            item["max"] = MakeDouble(row.Max);
            summaryArray.push_back(BridgeJson::Object(std::move(item)));
        }
        result["summary"] = BridgeJson::Array(std::move(summaryArray));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeTelemetry::HandleGetRuntimeInfo() const
    {
        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);

#if defined(_DEBUG)
        result["buildConfig"] = BridgeJson::String("Debug");
#else
        result["buildConfig"] = BridgeJson::String("Release");
#endif

        std::string rhiName = "Unknown";
        std::string adapterName;
        bool gpuDrivenEnabled = false;
        bool gpuDrivenSupported = false;
        BridgeJsonObject capsObj;
        BridgeJsonObject memObj;

        if (Engine::Renderer::IsCreated())
        {
            const auto& renderer = Engine::Renderer::Get();
            rhiName = Engine::RHITypeToString(renderer.GetRHIType());
            gpuDrivenEnabled = renderer.IsGpuDrivenGeometryEnabled();

            if (const auto* rhi = renderer.GetRHI())
            {
                const auto& caps = rhi->GetCapabilities();
                gpuDrivenSupported = caps.SupportsCompute && caps.SupportsIndirectDraw;
                adapterName = Engine::Unicode::WideToUtf8(caps.AdapterName);
                capsObj["supportsCompute"] = BridgeJson::Bool(caps.SupportsCompute);
                capsObj["supportsIndirectDraw"] = BridgeJson::Bool(caps.SupportsIndirectDraw);
                capsObj["supportsMeshShaders"] = BridgeJson::Bool(caps.SupportsMeshShaders);
                capsObj["supportsRaytracing"] = BridgeJson::Bool(caps.SupportsRaytracing);
                capsObj["supportsInlineRaytracing"] = BridgeJson::Bool(caps.SupportsInlineRaytracing);
                capsObj["supportsDescriptorIndexing"] = BridgeJson::Bool(caps.SupportsDescriptorIndexing);
                capsObj["supportsBindlessResources"] = BridgeJson::Bool(caps.SupportsBindlessResources);
                capsObj["supportsExternalUpscaler"] = BridgeJson::Bool(caps.SupportsExternalUpscaler);
                capsObj["supportsAsyncCompute"] = BridgeJson::Bool(caps.SupportsAsyncCompute);
                capsObj["supportsCopyQueue"] = BridgeJson::Bool(caps.SupportsCopyQueue);
                capsObj["supportsEnhancedBarriers"] = BridgeJson::Bool(caps.SupportsEnhancedBarriers);
                capsObj["supportsTimestampQueries"] = BridgeJson::Bool(caps.SupportsTimestampQueries);
                capsObj["supportsMemoryBudgetQuery"] = BridgeJson::Bool(caps.SupportsMemoryBudgetQuery);
                capsObj["supportsPipelineCache"] = BridgeJson::Bool(caps.SupportsPipelineCache);
                capsObj["raytracingTier"] = BridgeJson::Uint(caps.RaytracingTier);
                capsObj["highestShaderModel"] = BridgeJson::Uint(caps.HighestShaderModel);

                Engine::RHIMemoryStats frameMem = rhi->GetLastFrameMetrics().MemoryStats;
                if (frameMem.DedicatedVRAMBudgetMB == 0 && frameMem.DedicatedVRAMUsageMB == 0)
                {
                    Engine::RHIGpuMemoryStats liveStats{};
                    if (Engine::IsSuccess(rhi->GetGpuMemoryStats(liveStats)) || liveStats.vramBudgetMB > 0)
                        frameMem = liveStats.ToLegacyMemoryStats();
                }
                memObj["vramBudgetMB"] = BridgeJson::Uint(frameMem.DedicatedVRAMBudgetMB);
                memObj["vramUsageMB"] = BridgeJson::Uint(frameMem.DedicatedVRAMUsageMB);
                memObj["sharedSystemMemoryUsageMB"] = BridgeJson::Uint(frameMem.SharedSystemMemoryUsageMB);
                memObj["allocatedDescriptors"] = BridgeJson::Uint(frameMem.AllocatedDescriptors);
            }
        }

        const bool gpuDrivenCvar = Engine::ConsoleRegistry::Get().GetBool("r.gpudriven", false);
        const bool gpuDrivenActive = gpuDrivenSupported && gpuDrivenEnabled;

        double privateMB = 0.0;
        double workingSetMB = 0.0;
        QueryProcessMemoryMB(privateMB, workingSetMB);
        memObj["processPrivateMB"] = MakeDouble(privateMB);
        memObj["processWorkingSetMB"] = MakeDouble(workingSetMB);

        result["rhi"] = BridgeJson::String(rhiName);
        result["adapter"] = BridgeJson::String(adapterName);
        result["gpuDrivenEnabled"] = BridgeJson::Bool(gpuDrivenEnabled);
        result["gpuDrivenSupported"] = BridgeJson::Bool(gpuDrivenSupported);
        result["gpuDrivenCvar"] = BridgeJson::Bool(gpuDrivenCvar);
        result["gpuDrivenActive"] = BridgeJson::Bool(gpuDrivenActive);
        result["capabilities"] = BridgeJson::Object(std::move(capsObj));
        result["memory"] = BridgeJson::Object(std::move(memObj));

        BridgeJsonObject editorObj;
        editorObj["uiScale"] = MakeDouble(ImGuiManager::IsCreated() ? ImGuiManager::Get().GetUIScale() : 1.0);
        std::uint64_t viewportWidth = 0;
        std::uint64_t viewportHeight = 0;
        if (auto* sceneVp = SceneViewportPanel::GetActiveSceneViewport())
        {
            viewportWidth = sceneVp->GetRenderWidth();
            viewportHeight = sceneVp->GetRenderHeight();
        }
        editorObj["viewportWidth"] = BridgeJson::Uint(viewportWidth);
        editorObj["viewportHeight"] = BridgeJson::Uint(viewportHeight);
        editorObj["entityCount"] = BridgeJson::Uint(CountCurrentSceneEntities());
        editorObj["loadedResourceCount"] = BridgeJson::Uint(Engine::ResourceManager::IsCreated()
            ? static_cast<std::uint64_t>(Engine::ResourceManager::Get().GetDebugSnapshot().size()) : 0ULL);

        if (Application::IsCreated())
        {
            const auto& cmds = Application::Get().GetEditHistory().Commands();
            editorObj["undoCount"] = BridgeJson::Uint(cmds.GetUndoCount());
            editorObj["redoCount"] = BridgeJson::Uint(cmds.GetRedoCount());
        }
        else
        {
            editorObj["undoCount"] = BridgeJson::Uint(0);
            editorObj["redoCount"] = BridgeJson::Uint(0);
        }

        result["editor"] = BridgeJson::Object(std::move(editorObj));
        result["lastSceneLoad"] = BridgeJson::Object(BuildLastSceneLoadJson());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeTelemetry::HandleGetRenderGraphStats(const BridgeJsonObject& params) const
    {
        bool detailed = false;
        if (BridgeJson::Find(params, "detailed") != nullptr)
        {
            const auto detailedOpt = BridgeJson::GetBool(params, "detailed");
            if (!detailedOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "telemetry.get_render_graph_stats 'detailed' must be a boolean.");
            detailed = *detailedOpt;
        }

        std::size_t maxBarriers = 256;
        if (BridgeJson::Find(params, "maxBarriers") != nullptr)
        {
            const auto maxOpt = BridgeJson::GetUint64(params, "maxBarriers");
            if (!maxOpt || *maxOpt == 0)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "telemetry.get_render_graph_stats 'maxBarriers' must be a positive integer.");
            maxBarriers = static_cast<std::size_t>(std::min<std::uint64_t>(*maxOpt, 4096ULL));
        }

        const auto activeViews = Engine::DeferredProfilePasses::GetActiveViewNames();
        std::string selectedView = BridgeJson::GetString(params, "view").value_or("");
        if (selectedView.empty() && !activeViews.empty())
            selectedView = activeViews.front();

        const Engine::RGDebugSnapshot* snapshot = !selectedView.empty()
            ? Engine::DeferredProfilePasses::GetCompiledGraphSnapshotForView(selectedView)
            : Engine::DeferredProfilePasses::GetLatestCompiledGraphSnapshot();
        const std::vector<std::wstring>* logicalTargets = !selectedView.empty()
            ? Engine::DeferredProfilePasses::GetLogicalTextureTargetsForView(selectedView)
            : Engine::DeferredProfilePasses::GetLogicalTextureTargetsForView({});

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["detailed"] = BridgeJson::Bool(detailed);
        result["renderGraphExecutionEnabled"] = BridgeJson::Bool(Engine::DeferredProfilePasses::IsRenderGraphExecutionEnabled());
        result["lastFrameSubmittedBarriers"] = BridgeJson::Uint(Engine::DeferredProfilePasses::GetLastFrameSubmittedBarrierCount());
        result["selectedView"] = BridgeJson::String(selectedView);

        BridgeJsonArray viewsArray;
        for (const auto& viewName : activeViews)
            viewsArray.push_back(BridgeJson::String(viewName));
        result["activeViews"] = BridgeJson::Array(std::move(viewsArray));

        const Engine::RHIFrameMetrics* frameMetrics = nullptr;
        if (Engine::Renderer::IsCreated())
        {
            if (const auto* rhi = Engine::Renderer::Get().GetRHI())
                frameMetrics = &rhi->GetLastFrameMetrics();
        }
        if ((frameMetrics == nullptr || !IsSceneRenderFrame(*frameMetrics)) && m_LastSceneFrame.Valid)
            frameMetrics = &m_LastSceneFrame.Metrics;

        if (snapshot != nullptr)
        {
            const Engine::RGTransientAllocationPlan plan = Engine::BuildTransientAllocationPlan(*snapshot);
            std::uint64_t executedCount = 0;
            std::uint64_t culledCount = 0;
            std::uint64_t totalPreBarriers = 0;
            std::size_t emittedBarriers = 0;
            bool barriersTruncated = false;

            const auto resolveResourceName = [&](bool isTexture, std::uint16_t index) -> std::string
            {
                if (isTexture && index < snapshot->Textures.size())
                    return snapshot->Textures[index].Name;
                if (!isTexture && index < snapshot->Buffers.size())
                    return snapshot->Buffers[index].Name;
                return isTexture ? ("Texture#" + std::to_string(index)) : ("Buffer#" + std::to_string(index));
            };

            const auto resolveBoundTarget = [&](bool isTexture, std::uint16_t index) -> std::string
            {
                if (isTexture && logicalTargets != nullptr && index < logicalTargets->size() && !(*logicalTargets)[index].empty())
                    return Engine::Unicode::WideToUtf8((*logicalTargets)[index]);
                return {};
            };

            const auto serializeBarrier = [&](const Engine::RGResourceBarrier& b) -> BridgeJsonObject
            {
                BridgeJsonObject bObj;
                bObj["resource"] = BridgeJson::String(resolveResourceName(b.IsTexture, b.ResourceIndex));
                const std::string boundTarget = resolveBoundTarget(b.IsTexture, b.ResourceIndex);
                if (!boundTarget.empty())
                    bObj["boundRenderTarget"] = BridgeJson::String(boundTarget);
                bObj["kind"] = BridgeJson::String(b.IsTexture ? "texture" : "buffer");
                bObj["before"] = BridgeJson::String(RGResourceStateToDX12Name(b.Before));
                bObj["after"] = BridgeJson::String(RGResourceStateToDX12Name(b.After));
                bObj["rgBefore"] = BridgeJson::String(RGResourceStateToName(b.Before));
                bObj["rgAfter"] = BridgeJson::String(RGResourceStateToName(b.After));
                bObj["subresource"] = BridgeJson::String("all");
                bObj["isUav"] = BridgeJson::Bool(b.IsUAV);
                return bObj;
            };

            BridgeJsonArray passesArray;
            for (const auto& pass : snapshot->Passes)
            {
                if (pass.Culled) ++culledCount;
                else ++executedCount;
                totalPreBarriers += pass.PreBarriers.size();

                BridgeJsonObject passObj;
                passObj["name"] = BridgeJson::String(pass.Name);
                passObj["executionIndex"] = BridgeJson::Int(pass.ExecutionIndex);
                passObj["culled"] = BridgeJson::Bool(pass.Culled);
                if (!pass.CulledReason.empty())
                    passObj["culledReason"] = BridgeJson::String(pass.CulledReason);
                passObj["preBarrierCount"] = BridgeJson::Uint(pass.PreBarriers.size());
                const char* queueName = (pass.Queue == Engine::ERGQueueType::AsyncCompute)
                    ? "AsyncCompute"
                    : ((pass.Queue == Engine::ERGQueueType::Copy) ? "Copy" : "Direct");
                passObj["queue"] = BridgeJson::String(queueName);
                passObj["overlapsWithDirect"] = BridgeJson::Bool(pass.OverlapsWithDirect);
                passObj["preFenceWaitCount"] = BridgeJson::Uint(pass.PreFenceWaits.size());
                passObj["postFenceSignalCount"] = BridgeJson::Uint(pass.PostFenceSignals.size());

                if (frameMetrics != nullptr)
                {
                    if (const auto* metric = FindPassMetricByName(*frameMetrics, pass.Name))
                    {
                        passObj["cpuTimeMs"] = MakeDouble(metric->CPUTimeMs);
                        passObj["gpuTimeMs"] = MakeDouble(metric->GPUTimeMs);
                    }
                }

                if (detailed)
                {
                    BridgeJsonArray passBarriers;
                    for (const auto& b : pass.PreBarriers)
                    {
                        if (emittedBarriers >= maxBarriers)
                        {
                            barriersTruncated = true;
                            break;
                        }
                        passBarriers.push_back(BridgeJson::Object(serializeBarrier(b)));
                        ++emittedBarriers;
                    }
                    passObj["barriers"] = BridgeJson::Array(std::move(passBarriers));
                }

                passesArray.push_back(BridgeJson::Object(std::move(passObj)));
            }

            result["snapshotAvailable"] = BridgeJson::Bool(true);
            result["passCount"] = BridgeJson::Uint(snapshot->Passes.size());
            result["executedPassCount"] = BridgeJson::Uint(executedCount);
            result["culledPassCount"] = BridgeJson::Uint(culledCount);
            result["totalPreBarriers"] = BridgeJson::Uint(totalPreBarriers);
            result["epilogueBarriers"] = BridgeJson::Uint(snapshot->EpilogueBarriers.size());
            result["asyncComputePassCount"] = BridgeJson::Uint(snapshot->AsyncComputePassCount);
            result["overlappingAsyncPassCount"] = BridgeJson::Uint(snapshot->OverlappingAsyncPassCount);
            result["crossQueueFenceCount"] = BridgeJson::Uint(snapshot->CrossQueueSyncs.size());
            result["gpuTransientCachedCount"] = BridgeJson::Uint(!selectedView.empty()
                ? Engine::DeferredProfilePasses::GetGpuTransientCachedCountForView(selectedView)
                : Engine::DeferredProfilePasses::GetLatestGpuTransientCachedCount());
            result["transientAllocationFailed"] = BridgeJson::Bool(!selectedView.empty() &&
                Engine::DeferredProfilePasses::HasTransientAllocationFailure(selectedView));

            const auto& heapStats = snapshot->TransientHeapStats;
            BridgeJsonObject transientObj;
            transientObj["logicalTextureCount"] = BridgeJson::Uint(plan.Stats.LogicalTextureCount);
            transientObj["physicalTextureSlotCount"] = BridgeJson::Uint(plan.Stats.PhysicalTextureSlotCount);
            transientObj["reusedTextureCount"] = BridgeJson::Uint(plan.Stats.ReusedTextureCount);
            transientObj["logicalTextureBytes"] = BridgeJson::Uint(plan.Stats.LogicalTextureBytes);
            transientObj["physicalTextureBytes"] = BridgeJson::Uint(plan.Stats.PhysicalTextureBytes);
            transientObj["savedTextureBytes"] = BridgeJson::Uint(plan.Stats.SavedTextureBytes);
            transientObj["logicalBufferCount"] = BridgeJson::Uint(plan.Stats.LogicalBufferCount);
            transientObj["physicalBufferSlotCount"] = BridgeJson::Uint(plan.Stats.PhysicalBufferSlotCount);
            transientObj["reusedBufferCount"] = BridgeJson::Uint(plan.Stats.ReusedBufferCount);
            transientObj["unaliasedBytes"] = BridgeJson::Uint(heapStats.UnaliasedBytes);
            transientObj["peakAliasedBytes"] = BridgeJson::Uint(heapStats.PeakAliasedBytes);
            transientObj["savedAliasedBytes"] = BridgeJson::Uint(heapStats.SavedBytes);
            transientObj["aliasingReductionPercent"] = MakeDouble(static_cast<float>(heapStats.ReductionPercent));
            transientObj["aliasedResourceCount"] = BridgeJson::Uint(heapStats.AliasedResourceCount);
            transientObj["transientHeapCount"] = BridgeJson::Uint(heapStats.HeapCount);
            transientObj["unaliasedTextureBytes"] = BridgeJson::Uint(heapStats.UnaliasedTextureBytes);
            transientObj["peakAliasedTextureBytes"] = BridgeJson::Uint(heapStats.PeakAliasedTextureBytes);
            transientObj["unaliasedBufferBytes"] = BridgeJson::Uint(heapStats.UnaliasedBufferBytes);
            transientObj["peakAliasedBufferBytes"] = BridgeJson::Uint(heapStats.PeakAliasedBufferBytes);
            result["transient"] = BridgeJson::Object(std::move(transientObj));
            result["passes"] = BridgeJson::Array(std::move(passesArray));

            if (detailed)
            {
                BridgeJsonArray epilogueArr;
                for (const auto& b : snapshot->EpilogueBarriers)
                {
                    if (emittedBarriers >= maxBarriers)
                    {
                        barriersTruncated = true;
                        break;
                    }
                    epilogueArr.push_back(BridgeJson::Object(serializeBarrier(b)));
                    ++emittedBarriers;
                }
                result["epilogueBarriersDetail"] = BridgeJson::Array(std::move(epilogueArr));
                result["maxBarriers"] = BridgeJson::Uint(maxBarriers);
                result["emittedBarrierCount"] = BridgeJson::Uint(emittedBarriers);
                result["barriersTruncated"] = BridgeJson::Bool(barriersTruncated);
                result["physicalTransientAliasingActive"] = BridgeJson::Bool(false);

                const Engine::RGTransientHeapPlan heapPlan = Engine::RGTransientHeapAllocator::BuildPlan(*snapshot);
                std::vector<Engine::RGAliasedAllocation> aliasedAllocs;
                for (const auto& alloc : heapPlan.Allocations)
                {
                    if (alloc.ReusesMemory)
                        aliasedAllocs.push_back(alloc);
                }
                std::sort(aliasedAllocs.begin(), aliasedAllocs.end(),
                    [](const Engine::RGAliasedAllocation& a, const Engine::RGAliasedAllocation& b)
                    {
                        if (a.HeapIndex != b.HeapIndex) return a.HeapIndex < b.HeapIndex;
                        if (a.HeapOffset != b.HeapOffset) return a.HeapOffset < b.HeapOffset;
                        return a.FirstPass < b.FirstPass;
                    });

                const auto serializeAliasedResource = [&](const Engine::RGAliasedAllocation& alloc) -> BridgeJsonObject
                {
                    BridgeJsonObject rObj;
                    rObj["name"] = BridgeJson::String(resolveResourceName(alloc.IsTexture, alloc.ResourceIndex));
                    const std::string boundTarget = resolveBoundTarget(alloc.IsTexture, alloc.ResourceIndex);
                    if (!boundTarget.empty())
                        rObj["boundRenderTarget"] = BridgeJson::String(boundTarget);
                    rObj["kind"] = BridgeJson::String(alloc.IsTexture ? "texture" : "buffer");
                    if (alloc.IsTexture && alloc.ResourceIndex < snapshot->Textures.size())
                    {
                        const auto& td = snapshot->Textures[alloc.ResourceIndex].TextureDesc;
                        rObj["format"] = BridgeJson::String(RGTextureFormatCodeToName(td.Format));
                        rObj["width"] = BridgeJson::Uint(td.Width);
                        rObj["height"] = BridgeJson::Uint(td.Height);
                    }
                    else if (!alloc.IsTexture && alloc.ResourceIndex < snapshot->Buffers.size())
                    {
                        const auto& bd = snapshot->Buffers[alloc.ResourceIndex].BufferDesc;
                        rObj["format"] = BridgeJson::String("StructuredBuffer");
                        rObj["width"] = BridgeJson::Uint(bd.SizeBytes);
                        rObj["height"] = BridgeJson::Uint(1);
                    }
                    rObj["offsetBytes"] = BridgeJson::Uint(alloc.HeapOffset);
                    rObj["sizeBytes"] = BridgeJson::Uint(alloc.SizeBytes);
                    rObj["firstPass"] = BridgeJson::Int(alloc.FirstPass);
                    rObj["lastPass"] = BridgeJson::Int(alloc.LastPass);
                    return rObj;
                };

                BridgeJsonArray aliasedGroupsArr;
                std::size_t idx = 0;
                while (idx < aliasedAllocs.size())
                {
                    const std::uint32_t heapIndex = aliasedAllocs[idx].HeapIndex;
                    const Engine::ERGAliasingGroup groupKind = aliasedAllocs[idx].Group;
                    const std::uint64_t groupStart = aliasedAllocs[idx].HeapOffset;
                    std::uint64_t groupEnd = groupStart + aliasedAllocs[idx].SizeBytes;
                    BridgeJsonArray groupResources;
                    groupResources.push_back(BridgeJson::Object(serializeAliasedResource(aliasedAllocs[idx])));
                    ++idx;

                    while (idx < aliasedAllocs.size() && aliasedAllocs[idx].HeapIndex == heapIndex &&
                        aliasedAllocs[idx].HeapOffset < groupEnd)
                    {
                        groupEnd = std::max(groupEnd, aliasedAllocs[idx].HeapOffset + aliasedAllocs[idx].SizeBytes);
                        groupResources.push_back(BridgeJson::Object(serializeAliasedResource(aliasedAllocs[idx])));
                        ++idx;
                    }

                    BridgeJsonObject gObj;
                    gObj["heapIndex"] = BridgeJson::Uint(heapIndex);
                    gObj["heapGroup"] = BridgeJson::String(RGAliasingGroupToName(groupKind));
                    gObj["offsetBytes"] = BridgeJson::Uint(groupStart);
                    gObj["sizeBytes"] = BridgeJson::Uint(groupEnd - groupStart);
                    gObj["resources"] = BridgeJson::Array(std::move(groupResources));
                    aliasedGroupsArr.push_back(BridgeJson::Object(std::move(gObj)));
                }
                result["aliasedGroups"] = BridgeJson::Array(std::move(aliasedGroupsArr));

                BridgeJsonArray aliasingBarriersArr;
                for (const auto& ab : heapPlan.AliasingBarriers)
                {
                    BridgeJsonObject abObj;
                    abObj["beforeResource"] = BridgeJson::String(resolveResourceName(ab.BeforeIsTexture, ab.BeforeResourceIndex));
                    abObj["afterResource"] = BridgeJson::String(resolveResourceName(ab.AfterIsTexture, ab.AfterResourceIndex));
                    abObj["beforeLastPass"] = BridgeJson::Int(ab.BeforeLastPass);
                    abObj["afterFirstPass"] = BridgeJson::Int(ab.AfterFirstPass);
                    aliasingBarriersArr.push_back(BridgeJson::Object(std::move(abObj)));
                }
                result["aliasingBarriers"] = BridgeJson::Array(std::move(aliasingBarriersArr));
            }
        }
        else
        {
            result["snapshotAvailable"] = BridgeJson::Bool(false);
            result["passes"] = BridgeJson::Array({});
            if (detailed)
            {
                result["aliasedGroups"] = BridgeJson::Array({});
                result["aliasingBarriers"] = BridgeJson::Array({});
                result["epilogueBarriersDetail"] = BridgeJson::Array({});
                result["maxBarriers"] = BridgeJson::Uint(maxBarriers);
                result["emittedBarrierCount"] = BridgeJson::Uint(0);
                result["barriersTruncated"] = BridgeJson::Bool(false);
                result["physicalTransientAliasingActive"] = BridgeJson::Bool(false);
            }
        }

        BridgeJsonArray framePassesArray;
        if (frameMetrics != nullptr)
        {
            for (const auto& metric : frameMetrics->PassMetrics)
            {
                BridgeJsonObject mObj;
                mObj["name"] = BridgeJson::String(Engine::Unicode::WideToUtf8(metric.PassName));
                mObj["depth"] = BridgeJson::Uint(metric.Depth);
                mObj["cpuTimeMs"] = MakeDouble(metric.CPUTimeMs);
                mObj["gpuTimeMs"] = MakeDouble(metric.GPUTimeMs);
                framePassesArray.push_back(BridgeJson::Object(std::move(mObj)));
            }
        }
        result["framePassMetrics"] = BridgeJson::Array(std::move(framePassesArray));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeTelemetry::HandleExecConsole(const BridgeJsonObject& params) const
    {
        const auto commandOpt = BridgeJson::GetString(params, "command");
        if (!commandOpt || commandOpt->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "telemetry.exec_console requires non-empty string field 'command'.");

        const auto segments = Engine::ParseConsoleCommandSegments(*commandOpt);
        for (const auto& tokens : segments)
        {
            if (tokens.empty())
                continue;
            const std::string lowerCmd = Engine::ToLowerAscii(tokens.front());
            if (IsBlockedConsoleCommand(lowerCmd))
            {
                return BridgeRpcResponse::Fail("COMMAND_BLOCKED",
                    "Console command '" + tokens.front() + "' is blocked over AI Agent Bridge for safety.");
            }
        }

        const bool recordHistory = BridgeJson::GetBool(params, "recordHistory").value_or(false);
        const auto execResult = Engine::ConsoleRegistry::Get().ExecuteLine(*commandOpt, recordHistory);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(execResult.Succeeded());
        result["resultCode"] = BridgeJson::String(ConsoleResultCodeToString(execResult.Code));

        BridgeJsonArray linesArray;
        for (const auto& line : execResult.OutputLines)
            linesArray.push_back(BridgeJson::String(line));
        result["outputLines"] = BridgeJson::Array(std::move(linesArray));

        BridgeJsonArray suggestionsArray;
        for (const auto& suggestion : execResult.Suggestions)
            suggestionsArray.push_back(BridgeJson::String(suggestion));
        result["suggestions"] = BridgeJson::Array(std::move(suggestionsArray));

        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeTelemetry::HandleListCVars(const BridgeJsonObject& params) const
    {
        std::string prefix;
        if (BridgeJson::Find(params, "prefix") != nullptr)
        {
            const auto prefixOpt = BridgeJson::GetString(params, "prefix");
            if (!prefixOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "telemetry.list_cvars 'prefix' must be a string.");
            prefix = *prefixOpt;
        }

        std::string contains;
        if (BridgeJson::Find(params, "contains") != nullptr)
        {
            const auto containsOpt = BridgeJson::GetString(params, "contains");
            if (!containsOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "telemetry.list_cvars 'contains' must be a string.");
            contains = *containsOpt;
        }

        std::size_t limit = 200;
        if (BridgeJson::Find(params, "limit") != nullptr)
        {
            const auto limitOpt = BridgeJson::GetUint64(params, "limit");
            if (!limitOpt || *limitOpt == 0)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "telemetry.list_cvars 'limit' must be an integer between 1 and 500.");
            limit = static_cast<std::size_t>(std::min<std::uint64_t>(*limitOpt, 500ULL));
        }

        std::size_t totalMatched = 0;
        const auto snapshots = Engine::ConsoleRegistry::Get().ListVariables(prefix, contains, limit, &totalMatched);

        BridgeJsonArray cvarsArr;
        cvarsArr.reserve(snapshots.size());
        for (const auto& snap : snapshots)
        {
            BridgeJsonObject item;
            item["name"] = BridgeJson::String(snap.Name);
            item["value"] = BridgeJson::String(snap.Value);
            item["defaultValue"] = BridgeJson::String(snap.DefaultValue);
            item["type"] = BridgeJson::String(snap.Type);

            BridgeJsonArray flagsArr;
            if (Engine::HasCVarFlag(snap.Flags, Engine::ECVarFlags::ReadOnly)) flagsArr.push_back(BridgeJson::String("ReadOnly"));
            if (Engine::HasCVarFlag(snap.Flags, Engine::ECVarFlags::Cheat))    flagsArr.push_back(BridgeJson::String("Cheat"));
            if (Engine::HasCVarFlag(snap.Flags, Engine::ECVarFlags::Archive))  flagsArr.push_back(BridgeJson::String("Archive"));
            if (Engine::HasCVarFlag(snap.Flags, Engine::ECVarFlags::Latched))  flagsArr.push_back(BridgeJson::String("Latched"));
            item["flags"] = BridgeJson::Array(std::move(flagsArr));
            item["help"] = BridgeJson::String(snap.Description);
            if (snap.MinValue.has_value())
                item["minValue"] = MakeDouble(*snap.MinValue);
            if (snap.MaxValue.has_value())
                item["maxValue"] = MakeDouble(*snap.MaxValue);
            cvarsArr.push_back(BridgeJson::Object(std::move(item)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["prefix"] = BridgeJson::String(prefix);
        result["contains"] = BridgeJson::String(contains);
        result["limit"] = BridgeJson::Uint(limit);
        result["totalMatched"] = BridgeJson::Uint(totalMatched);
        result["returnedCount"] = BridgeJson::Uint(snapshots.size());
        result["truncated"] = BridgeJson::Bool(totalMatched > snapshots.size());
        result["cvars"] = BridgeJson::Array(std::move(cvarsArr));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    EditorBridgeServer::AsyncRpcResult EditorBridgeTelemetry::HandleReadbackRenderTargetAsync(const BridgeJsonObject& params) const
    {
        if (!Engine::Renderer::IsCreated() || Engine::Renderer::Get().GetRHI() == nullptr || !Engine::RenderTargetManager::IsCreated())
            return BridgeRpcResponse::Fail("RENDERER_UNAVAILABLE", "Renderer/RenderTargetManager is not initialized.");

        Engine::uint32 frames = 1;
        if (BridgeJson::Find(params, "frames") != nullptr)
        {
            const auto framesOpt = BridgeJson::GetUint64(params, "frames");
            if (!framesOpt || *framesOpt < 1 || *framesOpt > 16)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "telemetry.readback_render_target 'frames' must be an integer in [1, 16].");
            frames = static_cast<Engine::uint32>(*framesOpt);
        }

        std::string requestedRt = BridgeJson::GetString(params, "renderTarget").value_or("");
        std::wstring targetRtWide;
        auto& rtMgr = Engine::RenderTargetManager::Get();
        Engine::RenderTarget* rt = nullptr;

        if (!requestedRt.empty())
        {
            targetRtWide = Engine::Utf8ToPath(requestedRt).wstring();
            rt = rtMgr.GetRenderTarget(targetRtWide);
            if (!rt)
            {
                const std::string lowerReq = Engine::ToLowerAscii(requestedRt);
                BridgeJsonArray availableArr;
                for (const auto& name : rtMgr.GetAllRenderTargetNames())
                {
                    const std::string utf8Name = Engine::Unicode::WideToUtf8(name);
                    if (availableArr.size() < 64)
                        availableArr.push_back(BridgeJson::String(utf8Name));
                    if (!rt && Engine::ToLowerAscii(utf8Name) == lowerReq)
                    {
                        rt = rtMgr.GetRenderTarget(name);
                        targetRtWide = name;
                    }
                }
                if (!rt)
                {
                    BridgeJsonObject extra;
                    extra["availableRenderTargets"] = BridgeJson::Array(std::move(availableArr));
                    return BridgeRpcResponse::Fail("RENDER_TARGET_NOT_FOUND",
                        "Render target '" + requestedRt + "' was not found.", -32000, std::move(extra));
                }
            }
        }
        else if (const auto* sceneVp = SceneViewportPanel::GetActiveSceneViewport())
        {
            targetRtWide = sceneVp->GetDisplayRenderTargetName();
            rt = rtMgr.GetRenderTarget(targetRtWide);
        }

        if (!rt || !rt->GetTexture())
            return BridgeRpcResponse::Fail("RENDER_TARGET_NOT_FOUND", "Target render target texture is not available.");

        const Engine::uint32 texW = rt->GetTexture()->GetWidth();
        const Engine::uint32 texH = rt->GetTexture()->GetHeight();
        if (texW == 0 || texH == 0)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Target render target dimensions are zero.");

        Engine::uint32 roiW = std::min<Engine::uint32>(32u, texW);
        Engine::uint32 roiH = std::min<Engine::uint32>(32u, texH);
        Engine::uint32 roiX = (texW - roiW) / 2u;
        Engine::uint32 roiY = (texH - roiH) / 2u;

        if (const auto* roiVal = BridgeJson::Find(params, "roi"))
        {
            if (!roiVal->is_object())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "telemetry.readback_render_target 'roi' must be an object { x, y, w, h }.");
            const auto& roiObj = roiVal->get_object();
            const auto xOpt = BridgeJson::GetUint64(roiObj, "x");
            const auto yOpt = BridgeJson::GetUint64(roiObj, "y");
            const auto wOpt = BridgeJson::GetUint64(roiObj, "w");
            const auto hOpt = BridgeJson::GetUint64(roiObj, "h");
            if ((BridgeJson::Find(roiObj, "x") && !xOpt) || (BridgeJson::Find(roiObj, "y") && !yOpt) ||
                (BridgeJson::Find(roiObj, "w") && (!wOpt || *wOpt < 1 || *wOpt > 64)) ||
                (BridgeJson::Find(roiObj, "h") && (!hOpt || *hOpt < 1 || *hOpt > 64)))
            {
                return BridgeRpcResponse::Fail("INVALID_VALUE", "ROI 'x'/'y' must be >= 0 and 'w'/'h' must be in [1, 64].");
            }
            if (wOpt) roiW = static_cast<Engine::uint32>(*wOpt);
            if (hOpt) roiH = static_cast<Engine::uint32>(*hOpt);
            if (xOpt) roiX = static_cast<Engine::uint32>(*xOpt);
            if (yOpt) roiY = static_cast<Engine::uint32>(*yOpt);
        }

        if (roiX >= texW || roiY >= texH || roiW > texW - roiX || roiH > texH - roiY)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "ROI rectangle exceeds render target dimensions.");

        constexpr std::uint64_t kMaxTotalRoiBytes = 1024ULL * 1024ULL; // 1 MB
        const std::uint64_t estimatedRoiBytes = static_cast<std::uint64_t>(roiW) * roiH * 16ULL * frames;
        if (estimatedRoiBytes > kMaxTotalRoiBytes)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Total ROI sample budget exceeds 1 MB limit.");

        struct MultiFrameRoiState
        {
            std::wstring TargetRtWide;
            Engine::uint32 RoiX = 0;
            Engine::uint32 RoiY = 0;
            Engine::uint32 RoiW = 0;
            Engine::uint32 RoiH = 0;
            Engine::uint32 TargetFrames = 1;
            BridgeJsonArray Samples;
            double PrevLuma = 0.0;
            double PrevBlueRatio = 0.0;
            bool HasPrev = false;
            double MaxLumaSpike = 0.0;
            double MaxBlueRatioDelta = 0.0;
            std::uint64_t TotalNanInfCount = 0;
            Engine::uint32 TexWidth = 0;
            Engine::uint32 TexHeight = 0;
            std::string FormatName;
        };

        auto state = std::make_shared<MultiFrameRoiState>();
        state->TargetRtWide = targetRtWide;
        state->RoiX = roiX;
        state->RoiY = roiY;
        state->RoiW = roiW;
        state->RoiH = roiH;
        state->TargetFrames = frames;

        const auto sampleOneFrame = [this, state]() -> std::optional<BridgeRpcResponse>
        {
            Engine::RHI* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
            if (!rhi || !Engine::RenderTargetManager::IsCreated())
                return BridgeRpcResponse::Fail("RENDERER_UNAVAILABLE", "Renderer/RHI became unavailable during ROI readback.");

            auto* curRt = Engine::RenderTargetManager::Get().GetRenderTarget(state->TargetRtWide);
            if (!curRt || !curRt->GetTexture())
                return BridgeRpcResponse::Fail("RENDER_TARGET_NOT_FOUND", "Render target became unavailable during ROI readback.");

            Engine::TextureRoiSampleStats stats{};
            std::string err;
            if (!Engine::SampleTextureRoiStats(rhi, curRt->GetTexture(), state->RoiX, state->RoiY, state->RoiW, state->RoiH, stats, err))
                return BridgeRpcResponse::Fail("READBACK_FAILED", err.empty() ? "Texture ROI readback failed." : err);

            state->TexWidth = stats.TextureWidth;
            state->TexHeight = stats.TextureHeight;
            state->FormatName = Engine::GetTextureFormatName(stats.Format);

            const double deltaLuma = state->HasPrev ? (stats.MeanLuma - state->PrevLuma) : 0.0;
            const double deltaBlue = state->HasPrev ? (stats.BlueRatio - state->PrevBlueRatio) : 0.0;
            if (state->HasPrev)
            {
                state->MaxLumaSpike = std::max(state->MaxLumaSpike, std::abs(deltaLuma));
                state->MaxBlueRatioDelta = std::max(state->MaxBlueRatioDelta, std::abs(deltaBlue));
            }
            state->PrevLuma = stats.MeanLuma;
            state->PrevBlueRatio = stats.BlueRatio;
            state->HasPrev = true;
            state->TotalNanInfCount += stats.NanInfCount;

            auto makeRgbArr = [](const std::array<double, 3>& rgb)
            {
                BridgeJsonArray arr;
                arr.push_back(MakeDouble(rgb[0]));
                arr.push_back(MakeDouble(rgb[1]));
                arr.push_back(MakeDouble(rgb[2]));
                return BridgeJson::Array(std::move(arr));
            };

            BridgeJsonObject sampleObj;
            sampleObj["sampleIndex"] = BridgeJson::Uint(state->Samples.size());
            sampleObj["frameIndex"] = BridgeJson::Uint(m_ObservedFrameIndex);
            sampleObj["rhiSlotIndex"] = BridgeJson::Uint(rhi->GetFrameResourceIndex());
            sampleObj["minRgb"] = makeRgbArr(stats.MinRgb);
            sampleObj["maxRgb"] = makeRgbArr(stats.MaxRgb);
            sampleObj["meanRgb"] = makeRgbArr(stats.MeanRgb);
            sampleObj["minLuma"] = MakeDouble(stats.MinLuma);
            sampleObj["maxLuma"] = MakeDouble(stats.MaxLuma);
            sampleObj["meanLuma"] = MakeDouble(stats.MeanLuma);
            sampleObj["blueRatio"] = MakeDouble(stats.BlueRatio);
            sampleObj["deltaFromPrevLuma"] = MakeDouble(deltaLuma);
            sampleObj["blueRatioDeltaFromPrev"] = MakeDouble(deltaBlue);
            sampleObj["nanInfCount"] = BridgeJson::Uint(stats.NanInfCount);
            state->Samples.push_back(BridgeJson::Object(std::move(sampleObj)));

            if (state->Samples.size() < state->TargetFrames)
            {
                if (auto* sceneVp = SceneViewportPanel::GetActiveSceneViewport())
                    sceneVp->RequestUnthrottledFrames(state->TargetFrames - static_cast<Engine::uint32>(state->Samples.size()) + 1u);
                return std::nullopt;
            }

            BridgeJsonObject roiOut;
            roiOut["x"] = BridgeJson::Uint(state->RoiX);
            roiOut["y"] = BridgeJson::Uint(state->RoiY);
            roiOut["w"] = BridgeJson::Uint(state->RoiW);
            roiOut["h"] = BridgeJson::Uint(state->RoiH);

            BridgeJsonObject out;
            out["ok"] = BridgeJson::Bool(true);
            out["renderTarget"] = BridgeJson::String(Engine::Unicode::WideToUtf8(state->TargetRtWide));
            out["textureWidth"] = BridgeJson::Uint(state->TexWidth);
            out["textureHeight"] = BridgeJson::Uint(state->TexHeight);
            out["format"] = BridgeJson::String(state->FormatName);
            out["roi"] = BridgeJson::Object(std::move(roiOut));
            out["frames"] = BridgeJson::Uint(state->Samples.size());
            out["samples"] = BridgeJson::Array(std::move(state->Samples));
            out["maxLumaSpike"] = MakeDouble(state->MaxLumaSpike);
            out["maxBlueRatioDelta"] = MakeDouble(state->MaxBlueRatioDelta);
            out["totalNanInfCount"] = BridgeJson::Uint(state->TotalNanInfCount);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
        };

        auto first = sampleOneFrame();
        if (first.has_value())
            return std::move(*first);
        return EditorBridgeServer::DeferredRpcStep(sampleOneFrame);
    }

    BridgeRpcResponse EditorBridgeTelemetry::HandleInspectLightingBuffer(const BridgeJsonObject& params) const
    {
        if (!Engine::LightManager::IsCreated() || !Engine::Renderer::IsCreated() || Engine::Renderer::Get().GetRHI() == nullptr)
            return BridgeRpcResponse::Fail("RENDERER_UNAVAILABLE", "LightManager/RHI is not initialized.");

        Engine::uint32 maxLights = 16;
        if (BridgeJson::Find(params, "maxLights") != nullptr)
        {
            const auto mlOpt = BridgeJson::GetUint64(params, "maxLights");
            if (!mlOpt || *mlOpt < 1 || *mlOpt > 128)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "telemetry.inspect_lighting_buffer 'maxLights' must be an integer in [1, 128].");
            maxLights = static_cast<Engine::uint32>(*mlOpt);
        }

        const Engine::Scene* activeScene = Engine::SceneManager::IsCreated() ? Engine::SceneManager::Get().GetCurrentScene() : nullptr;
        const auto snap = Engine::LightManager::Get().InspectLightingBuffer(activeScene, maxLights);

        const auto lightTypeToName = [](Engine::uint32 code) -> const char*
        {
            switch (code)
            {
            case 0u: return "Point";
            case 1u: return "Directional";
            case 2u: return "Spot";
            default: return "Other";
            }
        };

        const auto makeVec3Json = [](const Engine::vec3& v)
        {
            BridgeJsonArray arr;
            arr.push_back(MakeDouble(v.x));
            arr.push_back(MakeDouble(v.y));
            arr.push_back(MakeDouble(v.z));
            return BridgeJson::Array(std::move(arr));
        };

        BridgeJsonArray shadowOwners;
        if (snap.DirectionalShadowOwner != Engine::INVALID_SHADOW_LIGHT)
            shadowOwners.push_back(BridgeJson::Uint(snap.DirectionalShadowOwner));
        if (snap.SpotShadowOwner != Engine::INVALID_SHADOW_LIGHT)
            shadowOwners.push_back(BridgeJson::Uint(snap.SpotShadowOwner));
        if (snap.PointShadowOwner != Engine::INVALID_SHADOW_LIGHT)
            shadowOwners.push_back(BridgeJson::Uint(snap.PointShadowOwner));

        BridgeJsonArray rtShadowArr;
        for (const Engine::uint32 idx : snap.RaytracedShadowCandidates)
            rtShadowArr.push_back(BridgeJson::Uint(idx));

        BridgeJsonArray slotsArr;
        for (const auto& s : snap.Slots)
        {
            BridgeJsonObject sObj;
            sObj["slotIndex"] = BridgeJson::Uint(s.SlotIndex);
            sObj["bufferAllocated"] = BridgeJson::Bool(s.BufferAllocated);
            sObj["mappedReadable"] = BridgeJson::Bool(s.MappedReadable);
            sObj["dirty"] = BridgeJson::Bool(s.Dirty);
            sObj["numLights"] = BridgeJson::Uint(s.NumLights);
            BridgeJsonArray padArr;
            padArr.push_back(BridgeJson::Uint(s.Padding[0]));
            padArr.push_back(BridgeJson::Uint(s.Padding[1]));
            padArr.push_back(BridgeJson::Uint(s.Padding[2]));
            sObj["padding"] = BridgeJson::Array(std::move(padArr));
            sObj["allLightsFinite"] = BridgeJson::Bool(s.AllLightsFinite);
            sObj["headerValid"] = BridgeJson::Bool(s.HeaderValid);
            slotsArr.push_back(BridgeJson::Object(std::move(sObj)));
        }

        BridgeJsonArray lightsArr;
        for (const auto& l : snap.ActiveLights)
        {
            BridgeJsonObject lObj;
            lObj["index"] = BridgeJson::Uint(l.Index);
            lObj["type"] = BridgeJson::String(lightTypeToName(l.TypeCode));
            lObj["intensity"] = MakeDouble(l.Intensity);
            lObj["range"] = MakeDouble(l.Range);
            lObj["position"] = makeVec3Json(l.Position);
            lObj["direction"] = makeVec3Json(l.Direction);
            lObj["color"] = makeVec3Json(l.Color);
            lObj["castShadow"] = BridgeJson::Bool(l.CastShadow);
            lObj["useInDeferred"] = BridgeJson::Bool(l.UseInDeferred);
            lightsArr.push_back(BridgeJson::Object(std::move(lObj)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["frameIndex"] = BridgeJson::Uint(m_ObservedFrameIndex);
        result["slotIndex"] = BridgeJson::Uint(snap.ActiveSlotIndex);
        result["frameResourceCount"] = BridgeJson::Uint(snap.FrameResourceCount);
        result["lightCount"] = BridgeJson::Uint(snap.ActiveLightCount);
        result["directionalLightIndex"] = (snap.DirectionalShadowOwner != Engine::INVALID_SHADOW_LIGHT)
            ? BridgeJson::Int(static_cast<std::int64_t>(snap.DirectionalShadowOwner)) : BridgeJson::Int(-1);
        result["spotShadowLightIndex"] = (snap.SpotShadowOwner != Engine::INVALID_SHADOW_LIGHT)
            ? BridgeJson::Int(static_cast<std::int64_t>(snap.SpotShadowOwner)) : BridgeJson::Int(-1);
        result["pointShadowLightIndex"] = (snap.PointShadowOwner != Engine::INVALID_SHADOW_LIGHT)
            ? BridgeJson::Int(static_cast<std::int64_t>(snap.PointShadowOwner)) : BridgeJson::Int(-1);
        result["atmosphereSunIndex"] = (snap.AtmosphereSunIndex != Engine::INVALID_SHADOW_LIGHT)
            ? BridgeJson::Int(static_cast<std::int64_t>(snap.AtmosphereSunIndex)) : BridgeJson::Int(-1);
        result["shadowOwnerIndices"] = BridgeJson::Array(std::move(shadowOwners));
        result["raytracedShadowLightIndices"] = BridgeJson::Array(std::move(rtShadowArr));
        result["hasSkyLight"] = BridgeJson::Bool(snap.HasSkyLight);
        result["paddingZero"] = BridgeJson::Bool(snap.ActivePaddingZero);
        result["headerValid"] = BridgeJson::Bool(snap.ActiveHeaderValid);
        result["slots"] = BridgeJson::Array(std::move(slotsArr));
        result["lights"] = BridgeJson::Array(std::move(lightsArr));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }
}
