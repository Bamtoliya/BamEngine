#pragma once

#include "Editor_Includes.h"
#include "RHIFrameMetrics.h"

#include <map>
#include <string>
#include <vector>

BEGIN(Editor)

// 렌더 통계(RHI 마지막 프레임 값)를 지정한 프레임 수만큼 모아 CSV로 저장한다. 옵션 켬/끔·씬 간 성능 비교용이다.
// 저장 위치: <프로젝트 루트>/Saved/PerfCaptures/<라벨>_<날짜_시각>.csv
class PerfCaptureRecorder
{
public:
    static constexpr uint32 MaxFrames = 20000;

    void Start(uint32 frameCount, const std::string& label);
    // 지금까지 모은 프레임을 저장하고 끝낸다. 모은 프레임이 없으면 저장하지 않는다.
    void Stop();
    // 에디터 프레임마다 한 번 호출한다. 목표 프레임을 모으면 자동으로 저장한다.
    void Sample(f32 dt);

    [[nodiscard]] bool IsRecording() const { return m_Recording; }
    [[nodiscard]] uint32 GetRecordedCount() const { return static_cast<uint32>(m_Rows.size()); }
    [[nodiscard]] uint32 GetTargetCount() const { return m_Target; }
    [[nodiscard]] const std::string& GetResultPath() const { return m_ResultPath; }
    [[nodiscard]] const std::string& GetError() const { return m_Error; }

    // 마지막 기록의 주요 값 요약. UI 표와 CSV 끝의 요약 주석에 같은 값을 쓴다.
    struct SummaryRow
    {
        const char* CsvName = "";
        const char* LabelKey = "";
        double Mean = 0.0;
        double P50 = 0.0;
        double P95 = 0.0;
        double Max = 0.0;
    };
    [[nodiscard]] const std::vector<SummaryRow>& GetSummary() const { return m_Summary; }
    [[nodiscard]] const std::string& GetAdapterName() const { return m_Adapter; }
    [[nodiscard]] uint64 GetPeakVRAMMB() const { return m_PeakVRAMMB; }
    [[nodiscard]] double GetMeanVRAMMB() const { return m_MeanVRAMMB; }

private:
    struct PassSample
    {
        f32 CPUTimeMs = 0.0f;
        f32 GPUTimeMs = 0.0f;
    };

    struct Row
    {
        f32 DeltaMs = 0.0f;
        f32 CPUMs = 0.0f;
        f32 GPUMs = 0.0f;
        f32 TerrainSubmitCPUMs = 0.0f;
        f32 FoliagePrepareCPUMs = 0.0f;
        f32 FoliagePassSubmitCPUMs = 0.0f;
        uint64 DrawCalls = 0;
        uint64 IndexedDrawCalls = 0;
        uint64 Vertices = 0;
        uint64 Indices = 0;
        uint64 VRAMMB = 0;
        uint32 Descriptors = 0;
        bool RenderSucceeded = false;
        bool GdEnabled = false;  // 꺼져 있으면 아래 GPU 드리븐 값은 낡은 값이므로 기록하지 않는다
        bool GdCompare = false;
        f32 GdCullCpuMs = 0.0f;
        f32 GdTotalCpuMs = 0.0f;
        uint32 GdCandidates = 0;
        uint32 GdBatches = 0;
        uint32 GdCpuVisible = 0;
        uint32 GdGpuVisible = 0;
        uint64 GdRuns = 0;
        uint64 GdMismatches = 0;
        std::map<std::wstring, PassSample> Passes;
        std::map<std::wstring, Engine::RHIFoliagePassMetric> FoliagePasses;
    };

    void Save();
    void BuildSummary();

    bool m_Recording = false;
    uint32 m_Target = 0;
    std::string m_Label;
    std::string m_Adapter;
    bool m_GpuDrivenEnabled = false;
    std::vector<Row> m_Rows;
    std::vector<SummaryRow> m_Summary;
    uint64 m_PeakVRAMMB = 0;
    double m_MeanVRAMMB = 0.0;
    std::string m_ResultPath;
    std::string m_Error;
};

END
