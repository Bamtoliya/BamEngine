#pragma once

#include "RHI.h"
#include "InstanceData.h"
#include "RenderCommands.h"
#include "FrustumCuller.h"
#include "FoliageRenderData.h"
#include <vector>

BEGIN(Engine)
class RHIBuffer;
class RHIPipeline;
class Mesh;
class MaterialInterface;

// 컬링 Compute가 읽는 후보 버퍼의 앞부분. gpuDriven.hlsli의 g_Candidates 헤더와 바이트 배치가 같아야 한다.
struct GpuDrivenHeader
{
	vec4 planes[6]; // FrustumCuller::ExtractFrustum 평면(xyz 법선, w 거리)
	uint32 candidateCount = 0;
	uint32 batchCount = 0;
	uint32 reserved[6] = {};
};
static_assert(sizeof(GpuDrivenHeader) == 128, "GpuDrivenHeader must match GPU_DRIVEN_HEADER_BYTES");

// 컬링 후보 하나. 인스턴스 96바이트 뒤에 월드 경계 상자와 배치 번호, 보이는 인스턴스를 쓸 위치(인스턴스 단위)가 붙는다.
struct GpuDrivenCandidate
{
	InstanceData instance;
	float boundsMin[3];
	uint32 batchIndex;
	float boundsMax[3];
	uint32 outputBase;
};
static_assert(sizeof(GpuDrivenCandidate) == 128, "GpuDrivenCandidate must match GPU_DRIVEN_CANDIDATE_BYTES");

// (메시, 재질, mirrored)가 같은 연속 구간. 후보는 배치 순서대로 놓이므로 보이는 인스턴스의 시작 위치도 firstCandidate다.
struct GpuDrivenBatch
{
	Mesh* mesh = nullptr;
	MaterialInterface* material = nullptr;
	bool mirrored = false;
	uint32 firstCandidate = 0;
	uint32 candidateCount = 0;
	const FoliageTreeSpace* treeSpace = nullptr;
};

// CPU 프러스텀 컬링과 GPU 컬링의 보이는 개수 비교 결과(디버그 지표). GPU 쪽은 같은 프레임 슬롯을 다시 쓸 때 읽으므로 몇 프레임 늦다.
struct GpuDrivenStats
{
	uint32 candidateCount = 0;  // 마지막으로 컬링한 후보 수
	uint32 batchCount = 0;
	uint32 comparedCpuVisible = 0;  // 마지막으로 비교한 실행의 CPU 가시 수
	uint32 comparedGpuVisible = 0;  // 같은 실행의 GPU 가시 수
	uint64 comparedRuns = 0;
	uint64 mismatchedRuns = 0;
	f32 cullCpuMs = 0.0f;   // 마지막 Cull 호출의 CPU 시간(후보 수집, 업로드, Compute 기록 포함)
	f32 totalCpuMs = 0.0f;  // 마지막 GPU 경로 Geometry 호출 전체의 CPU 시간(Cull + 드로우 기록 + 남은 CPU 경로)
};

struct GpuDrivenCullResult
{
	std::vector<GpuDrivenBatch> batches;
	std::vector<StaticDrawCommand> leftover; // GPU로 못 그리는 명령(지형, 인덱스 없는 메시 등). 기존 CPU 경로로 그린다.
	RHIBuffer* instanceBuffer = nullptr;     // 소유하지 않는다. 배치 b의 인스턴스는 firstCandidate * sizeof(InstanceData) 위치부터
	RHIBuffer* argumentBuffer = nullptr;     // 소유하지 않는다. 배치 b의 인자는 b * RHI::INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE 위치
};

// Geometry 패스의 정적 메시를 GPU에서 프러스텀 컬링하고 간접 드로우 인자와 압축한 인스턴스 버퍼로 만든다.
// 배치 구성·바인딩·그리기는 Renderer가 맡고, 여기서는 후보 수집, 컬링 Compute 기록, CPU 결과와의 비교만 한다.
class GpuDrivenGeometry final
{
public:
	EResult Initialize(RHI* rhi);
	void Free();
	// 프레임 시작 시 호출한다. 이번 프레임에 쓴 실행 버퍼를 처음부터 다시 배정한다.
	void BeginFrame();
	// DX12 Compute와 간접 드로우를 쓸 수 있는지(능력 플래그와 파이프라인 준비까지).
	bool CanUse();
	// commands는 Geometry 패스의 정렬된 목록이고 frustum은 그 패스 카메라의 평면이다. 성공하면 result로 간접 드로우를 낼 수 있다.
	// 실패하면 아무 드로우도 기록하지 않았으므로 호출자는 CPU 경로로 그릴 수 있다.
	EResult Cull(const std::vector<StaticDrawCommand>& commands, const Frustum& frustum, GpuDrivenCullResult& result);
	EResult CullFoliage(const FoliageDrawBatch& batch, const Frustum& frustum, const vec3& eye, GpuDrivenCullResult& result,
		bool isShadow = false, RHITexture* hizTexture = nullptr, const mat4* prevViewProj = nullptr);
	const GpuDrivenStats& GetStats() const { return m_Stats; }
	// 끄면 CPU 가시 수 계산과 인자 읽기 복사, 비교를 건너뛴다(기본 켜짐). 비교 기능이 비용에 미치는 영향을 가르는 측정용이다.
	void SetCompareEnabled(bool enabled) { m_CompareEnabled = enabled; }
	bool IsCompareEnabled() const { return m_CompareEnabled; }
	void RecordTotalCpuMs(f32 milliseconds) { m_Stats.totalCpuMs = milliseconds; }

private:
	// 프레임 슬롯·실행(카메라 뷰)마다 하나. 같은 프레임에서 컬링을 여러 번 하면 버퍼가 읽기 상태로 바뀐 뒤 다시 쓰이지 않게 따로 둔다.
	struct Run
	{
		RHIBuffer* candidates = nullptr; // Structured(업로드 힙): 헤더 + 후보
		RHIBuffer* batchIndexCounts = nullptr; // Structured(업로드 힙): 배치마다 인덱스 수
		RHIBuffer* visible = nullptr;    // Storage: 압축한 인스턴스
		RHIBuffer* arguments = nullptr;  // IndirectArgs
		RHIBuffer* readback = nullptr;   // Readback: arguments 복사본
		uint32 candidateCapacity = 0;
		uint32 batchCapacity = 0;
		bool compareArmed = false;       // readback에 비교할 결과가 있다
		std::vector<uint32> cpuVisiblePerBatch;
	};

	struct FoliageRun
	{
		RHIBuffer* visible = nullptr;
		RHIBuffer* arguments = nullptr;
		uint32 capacity = 0;
	};

	EResult EnsurePipelines();
	EResult EnsureRunBuffers(Run& run, uint32 candidateCount, uint32 batchCount);
	void ReleaseRun(Run& run);
	void ComparePreviousResult(Run& run);

private:
	RHI* m_RHI = nullptr;
	RHIPipeline* m_ArgsInitPipeline = nullptr;
	RHIPipeline* m_CullPipeline = nullptr;
	bool m_PipelineFailed = false;
	bool m_CompareEnabled = true;
	std::vector<Run> m_Runs[MAX_SWAPCHAIN_BUFFERS];
	uint32 m_RunCursor = 0;
	RHIPipeline* m_FoliageCullPipeline = nullptr;
	bool m_FoliagePipelineFailed = false;
	std::vector<FoliageRun> m_FoliageRuns[MAX_SWAPCHAIN_BUFFERS];
	uint32 m_FoliageRunCursor = 0;
	GpuDrivenStats m_Stats;
	// 매 실행 재사용하는 CPU 작업 공간
	std::vector<uint8> m_CandidateData;
	std::vector<uint32> m_BatchIndexCounts;
};
END
