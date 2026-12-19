#include "EditorBridgeTelemetry.h"

#include "Application.h"
#include "BaseViewportPanel.h"
#include "ConsoleRegistry.h"
#include "DeferredProfilePasses.h"
#include "Functions.h"
#include "IDComponent.h"
#include "ImGuiManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RGTransientResourcePool.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "SceneEditHistory.h"
#include "SceneManager.h"
#include "SceneViewportPanel.h"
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

        const Engine::RHIPassMetric* FindPassMetricByName(const Engine::RHIFrameMetrics& metrics, const std::string& passName)
        {
            const std::wstring wideName = Engine::Utf8ToPath(passName).wstring();
            const std::wstring suffix = L"_" + wideName;
            for (const auto& metric : metrics.PassMetrics)
            {
                if (metric.PassName == wideName)
                    return &metric;
                if (metric.PassName.size() >= suffix.size() &&
                    metric.PassName.compare(metric.PassName.size() - suffix.size(), suffix.size(), suffix) == 0)
                    return &metric;
            }
            return nullptr;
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
    }

    void EditorBridgeTelemetry::Reset()
    {
        if (m_PerfCapture.IsRecording())
            m_PerfCapture.Stop();
        m_TrackingSceneLoad = false;
        m_PendingScenePath.clear();
        m_ActiveMaxFrameSpikeMs = 0.0;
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

        double privateMB = 0.0;
        double workingSetMB = 0.0;
        QueryProcessMemoryMB(privateMB, workingSetMB);
        memObj["processPrivateMB"] = MakeDouble(privateMB);
        memObj["processWorkingSetMB"] = MakeDouble(workingSetMB);

        result["rhi"] = BridgeJson::String(rhiName);
        result["adapter"] = BridgeJson::String(adapterName);
        result["gpuDrivenEnabled"] = BridgeJson::Bool(gpuDrivenEnabled);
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
        const auto activeViews = Engine::DeferredProfilePasses::GetActiveViewNames();
        std::string selectedView = BridgeJson::GetString(params, "view").value_or("");
        if (selectedView.empty() && !activeViews.empty())
            selectedView = activeViews.front();

        const Engine::RGDebugSnapshot* snapshot = !selectedView.empty()
            ? Engine::DeferredProfilePasses::GetCompiledGraphSnapshotForView(selectedView)
            : Engine::DeferredProfilePasses::GetLatestCompiledGraphSnapshot();

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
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

        if (snapshot != nullptr)
        {
            const Engine::RGTransientAllocationPlan plan = Engine::BuildTransientAllocationPlan(*snapshot);
            std::uint64_t executedCount = 0;
            std::uint64_t culledCount = 0;
            std::uint64_t totalPreBarriers = 0;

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
        }
        else
        {
            result["snapshotAvailable"] = BridgeJson::Bool(false);
            result["passes"] = BridgeJson::Array({});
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
}
