#include "PerfCaptureRecorder.h"
#include "Renderer.h"
#include "RHI.h"
#include "PlatformPath.h"
#include "Unicode.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>

namespace
{
    std::string SanitizeLabel(const std::string& label)
    {
        std::string result;
        for (const char c : label)
        {
            const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
            result.push_back(ok ? c : '_');
        }
        return result.empty() ? "capture" : result;
    }

    // 쉼표·따옴표가 있는 패스 이름이 열을 깨지 않게 감싼다.
    std::string CsvField(const std::string& text)
    {
        if (text.find_first_of(",\"\r\n") == std::string::npos)
            return text;
        std::string result = "\"";
        for (const char c : text)
        {
            if (c == '"')
                result.push_back('"');
            result.push_back(c);
        }
        result.push_back('"');
        return result;
    }

    struct Summary
    {
        double Mean = 0.0;
        double P95 = 0.0;
        double Max = 0.0;
    };

    Summary Summarize(std::vector<double> values)
    {
        Summary summary;
        if (values.empty())
            return summary;
        std::sort(values.begin(), values.end());
        double sum = 0.0;
        for (const double v : values)
            sum += v;
        summary.Mean = sum / static_cast<double>(values.size());
        summary.P95 = values[std::min(values.size() - 1, static_cast<std::size_t>(static_cast<double>(values.size()) * 0.95))];
        summary.Max = values.back();
        return summary;
    }
}

void PerfCaptureRecorder::Start(uint32 frameCount, const std::string& label)
{
    m_Rows.clear();
    m_ResultPath.clear();
    m_Error.clear();
    m_Target = std::clamp<uint32>(frameCount, 1u, MaxFrames);
    m_Label = label;
    m_Rows.reserve(m_Target);

    m_Adapter.clear();
    m_GpuDrivenEnabled = false;
    if (Engine::Renderer::IsCreated())
    {
        const auto& renderer = Engine::Renderer::Get();
        m_GpuDrivenEnabled = renderer.IsGpuDrivenGeometryEnabled();
        if (const auto* rhi = renderer.GetRHI())
            m_Adapter = Engine::Unicode::WideToUtf8(rhi->GetCapabilities().AdapterName);
    }
    m_Recording = true;
}

void PerfCaptureRecorder::Stop()
{
    if (!m_Recording)
        return;
    m_Recording = false;
    if (!m_Rows.empty())
        Save();
}

void PerfCaptureRecorder::Sample(f32 dt)
{
    if (!m_Recording || !Engine::Renderer::IsCreated())
        return;

    auto& renderer = Engine::Renderer::Get();
    const auto* rhi = renderer.GetRHI();
    if (!rhi)
        return;
    const auto& frame = rhi->GetLastFrameMetrics();
    // 드로우가 없는 프레임(마지막으로 그린 뷰가 UI 오버레이일 때)은 장면 통계가 아니므로 기록하지 않는다. 목표 프레임은 장면 프레임 기준이다.
    if (!frame.Available || frame.GetTotalDrawCalls() == 0)
        return;

    Row row;
    row.DeltaMs = std::isfinite(dt) ? dt * 1000.0f : 0.0f;
    row.CPUMs = frame.TotalCPUTimeMs;
    row.GPUMs = frame.TotalGPUTimeMs;
    row.DrawCalls = frame.DrawCalls;
    row.IndexedDrawCalls = frame.IndexedDrawCalls;
    row.Vertices = frame.SubmittedVertices;
    row.Indices = frame.SubmittedIndices;
    row.VRAMMB = frame.MemoryStats.DedicatedVRAMUsageMB;
    row.Descriptors = frame.MemoryStats.AllocatedDescriptors;
    row.RenderSucceeded = frame.RenderSucceeded;
    const auto& gd = renderer.GetGpuDrivenStats();
    row.GdCandidates = gd.candidateCount;
    row.GdBatches = gd.batchCount;
    row.GdCpuVisible = gd.comparedCpuVisible;
    row.GdGpuVisible = gd.comparedGpuVisible;
    row.GdRuns = gd.comparedRuns;
    row.GdMismatches = gd.mismatchedRuns;
    for (const auto& pass : frame.PassMetrics)
    {
        // 같은 이름의 패스가 한 프레임에 여러 번(뷰포트마다) 실행되면 시간을 합산한다.
        auto& sample = row.Passes[pass.PassName];
        sample.CPUTimeMs += pass.CPUTimeMs;
        sample.GPUTimeMs += pass.GPUTimeMs;
    }
    m_Rows.push_back(std::move(row));

    if (m_Rows.size() >= m_Target)
        Stop();
}

void PerfCaptureRecorder::Save()
{
    namespace fs = std::filesystem;

    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
    localtime_s(&local, &now);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);

    const fs::path directory = Engine::PlatformPath::GetProjectRoot() / "Saved" / "PerfCaptures";
    const fs::path path = directory / (SanitizeLabel(m_Label) + "_" + stamp + ".csv");

    std::error_code ec;
    fs::create_directories(directory, ec);
    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (ec || !out)
    {
        m_Error = path.string();
        return;
    }

    std::set<std::wstring> passNames;
    for (const auto& row : m_Rows)
        for (const auto& [name, sample] : row.Passes)
            passNames.insert(name);

    out << "# label=" << m_Label << "\n";
    out << "# time=" << stamp << "\n";
    out << "# adapter=" << m_Adapter << "\n";
#ifdef NDEBUG
    out << "# build=NDEBUG\n";
#else
    out << "# build=Debug\n";
#endif
    out << "# gpuDrivenGeometryAtStart=" << (m_GpuDrivenEnabled ? 1 : 0) << "\n";
    out << "# frames=" << m_Rows.size() << " (target " << m_Target << ")\n";
    out << "# note=RHI last-frame metrics sampled once per editor frame; frames with no draw calls are skipped; pass columns sum repeated passes\n";

    out << "Frame,DeltaMs,TotalCPUMs,TotalGPUMs,DrawCalls,IndexedDrawCalls,Vertices,Indices,VRAMMB,Descriptors,RenderOk,"
           "GdCandidates,GdBatches,GdCpuVisible,GdGpuVisible,GdRuns,GdMismatches";
    for (const auto& name : passNames)
    {
        const std::string utf8 = Engine::Unicode::WideToUtf8(name);
        out << "," << CsvField(utf8 + ".CPU") << "," << CsvField(utf8 + ".GPU");
    }
    out << "\n";

    char buffer[64];
    const auto number = [&](double value) { std::snprintf(buffer, sizeof(buffer), "%.4f", value); return std::string(buffer); };
    std::size_t index = 0;
    for (const auto& row : m_Rows)
    {
        out << index++ << "," << number(row.DeltaMs) << "," << number(row.CPUMs) << "," << number(row.GPUMs) << ","
            << row.DrawCalls << "," << row.IndexedDrawCalls << "," << row.Vertices << "," << row.Indices << ","
            << row.VRAMMB << "," << row.Descriptors << "," << (row.RenderSucceeded ? 1 : 0) << ","
            << row.GdCandidates << "," << row.GdBatches << "," << row.GdCpuVisible << "," << row.GdGpuVisible << ","
            << row.GdRuns << "," << row.GdMismatches;
        for (const auto& name : passNames)
        {
            const auto found = row.Passes.find(name);
            const PassSample sample = found != row.Passes.end() ? found->second : PassSample{};
            out << "," << number(sample.CPUTimeMs) << "," << number(sample.GPUTimeMs);
        }
        out << "\n";
    }

    // 표 도구 없이 바로 비교할 수 있게 주요 값의 요약을 끝에 남긴다.
    const auto column = [&](auto selector)
        {
            std::vector<double> values;
            values.reserve(m_Rows.size());
            for (const auto& row : m_Rows)
                values.push_back(static_cast<double>(selector(row)));
            return Summarize(std::move(values));
        };
    const auto writeSummary = [&](const char* name, const Summary& summary)
        {
            out << "# summary " << name << " mean=" << number(summary.Mean) << " p95=" << number(summary.P95)
                << " max=" << number(summary.Max) << "\n";
        };
    writeSummary("DeltaMs", column([](const Row& r) { return r.DeltaMs; }));
    writeSummary("TotalCPUMs", column([](const Row& r) { return r.CPUMs; }));
    writeSummary("TotalGPUMs", column([](const Row& r) { return r.GPUMs; }));
    writeSummary("DrawCalls", column([](const Row& r) { return r.DrawCalls + r.IndexedDrawCalls; }));

    out.flush();
    if (!out)
    {
        m_Error = path.string();
        return;
    }
    m_ResultPath = path.string();
}
