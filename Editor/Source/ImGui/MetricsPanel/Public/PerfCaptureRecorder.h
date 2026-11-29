#pragma once

#include "Editor_Includes.h"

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
        uint64 DrawCalls = 0;
        uint64 IndexedDrawCalls = 0;
        uint64 Vertices = 0;
        uint64 Indices = 0;
        uint64 VRAMMB = 0;
        uint32 Descriptors = 0;
        bool RenderSucceeded = false;
        uint32 GdCandidates = 0;
        uint32 GdBatches = 0;
        uint32 GdCpuVisible = 0;
        uint32 GdGpuVisible = 0;
        uint64 GdRuns = 0;
        uint64 GdMismatches = 0;
        std::map<std::wstring, PassSample> Passes;
    };

    void Save();

    bool m_Recording = false;
    uint32 m_Target = 0;
    std::string m_Label;
    std::string m_Adapter;
    bool m_GpuDrivenEnabled = false;
    std::vector<Row> m_Rows;
    std::string m_ResultPath;
    std::string m_Error;
};

END
