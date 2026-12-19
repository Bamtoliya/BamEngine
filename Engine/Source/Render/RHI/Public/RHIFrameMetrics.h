#pragma once

#include "Types.h"
#include <map>
#include <string>
#include <vector>

namespace Engine
{
    // 렌더 패스별 CPU/GPU 실행 시간
    struct RHIPassMetric
    {
        std::wstring PassName;
        f32 CPUTimeMs = 0.0f;
        f32 GPUTimeMs = 0.0f;
        uint32 Depth = 0; // 0 = 최상위 패스. 중첩된 패스의 시간은 부모에 포함되므로 합계는 Depth 0만 더한다.
    };

    struct RHIFoliagePassMetric
    {
        uint64 CpuBatches = 0;
        uint64 CpuCommands = 0;
        uint64 GpuBatches = 0;
        f32 CpuBuildMs = 0.0f;
        f32 CpuQueueMs = 0.0f;
    };

    // 하드웨어 및 렌더 드라이버 기능 지원 여부
    struct RHICapabilities
    {
        bool SupportsCompute = false;
        bool SupportsIndirectDraw = false;
        bool SupportsMeshShaders = false;
        bool SupportsRaytracing = false;          // DXR Tier 1.0 이상
        bool SupportsInlineRaytracing = false;    // DXR Tier 1.1 이상 + Shader Model 6.5 이상 (RayQuery)
        bool SupportsDescriptorIndexing = false; // Bindless
        bool SupportsBindlessResources = false;       // 번호로 읽는 텍스처·버퍼 배열(RHI::GetBindlessIndex)
        bool SupportsInstancing = false;              // DrawInstanced / DrawIndexedInstanced / BindInstanceBuffer
        bool SupportsDynamicVertexBuffers = false;    // BindDynamicVertexBuffer 링 버퍼
        bool SupportsStorageTextures = false;         // Compute UAV 쓰기 텍스처(BindComputeStorageTexture)
        bool SupportsTextureReadback = false;         // ReadTexturePixel / ReadTexturePixels CPU 리드백
        bool SupportsAdvancedDeferredPasses = false;  // space0~3 다중 패스 바인딩(데칼·OIT·TAA·대기·IBL·수면)
        bool SupportsExternalUpscaler = false;        // DX12 전용 외부 업스케일러 SDK(FSR/DLSS) 연동 가능 여부
        bool SupportsAsyncCompute = false;            // 전용 또는 병렬 Async Compute 큐 지원 여부
        bool SupportsCopyQueue = false;               // 전용 Copy/Transfer 큐 지원 여부
        bool SupportsEnhancedBarriers = false;        // DX12 Enhanced Barriers / Vulkan 1.3 Sync2 지원 여부
        bool SupportsTimestampQueries = false;        // GPU 타임스탬프 쿼리 지원 여부
        bool SupportsMemoryBudgetQuery = false;       // DXGI QueryVideoMemoryInfo / VK_EXT_memory_budget 지원 여부
        bool SupportsPipelineCache = false;           // 파이프라인 디스크 캐시(DX12 PipelineLibrary / VkPipelineCache) 지원 여부
        bool SupportsTransientHeapAliasing = false;   // Placed/Aliased transient heap 메모리 재사용 지원 여부
        bool SupportsSM66DynamicResources = false;    // SM 6.6 ResourceDescriptorHeap / SamplerDescriptorHeap 직접 인덱싱 지원 여부
        uint32 MaxComputeWorkGroupInvocations = 0;
        uint32 RaytracingTier = 0;                // 10 = Tier 1.0, 11 = Tier 1.1, 0 = 미지원
        uint32 HighestShaderModel = 0;            // 0x65 = Shader Model 6.5, 0 = 조회 실패
        std::wstring AdapterName;                 // 장치를 생성한 그래픽 어댑터 이름
    };

    // GPU 비디오 메모리(VRAM) 및 디스크립터 통계
    struct RHIMemoryStats
    {
        uint64 DedicatedVRAMBudgetMB = 0;
        uint64 DedicatedVRAMUsageMB = 0;
        uint64 SharedSystemMemoryUsageMB = 0;
        uint32 AllocatedDescriptors = 0;
    };

    // Explicit RHI 2.0 GPU 메모리 예산·사용량 스냅샷 (바이트 및 MB 단위 병행 제공)
    struct RHIGpuMemoryStats
    {
        uint64 vramUsageBytes = 0;
        uint64 vramBudgetBytes = 0;
        uint64 sharedUsageBytes = 0;
        uint64 sharedBudgetBytes = 0;
        uint64 vramUsageMB = 0;
        uint64 vramBudgetMB = 0;
        uint64 sharedUsageMB = 0;
        uint32 allocatedDescriptors = 0;
        bool budgetQuerySupported = false;

        RHIMemoryStats ToLegacyMemoryStats() const noexcept
        {
            RHIMemoryStats legacy{};
            legacy.DedicatedVRAMBudgetMB = vramBudgetMB;
            legacy.DedicatedVRAMUsageMB = vramUsageMB;
            legacy.SharedSystemMemoryUsageMB = sharedUsageMB;
            legacy.AllocatedDescriptors = allocatedDescriptors;
            return legacy;
        }
    };

    // 시작부터 누적한 정적 버퍼 생성·업로드 비용. 로딩 구간은 두 시점의 차이로 구한다.
    struct RHIBufferUploadStats
    {
        uint64 CreateCount = 0;
        uint64 UploadCount = 0;
        uint64 UploadHeapCount = 0;
        uint64 GeometryHeapCount = 0;
        f64 CreateMilliseconds = 0.0;
        f64 UploadMilliseconds = 0.0;
    };

    struct RHIFrameMetrics
    {
        uint64 DrawCalls = 0;
        uint64 IndexedDrawCalls = 0;
        uint64 SubmittedVertices = 0;
        uint64 SubmittedIndices = 0;

        // 프레임 전체 CPU 제출 시간 및 GPU 실행 시간
        f32 TotalCPUTimeMs = 0.0f;
        f32 TotalGPUTimeMs = 0.0f;
        f32 TerrainSubmitCPUTimeMs = 0.0f;
        f32 FoliagePrepareCPUTimeMs = 0.0f;
        f32 FoliagePassSubmitCPUTimeMs = 0.0f;
        std::map<std::wstring, RHIFoliagePassMetric> FoliagePassMetrics;

        // 패스별 세부 메트릭 목록
        std::vector<RHIPassMetric> PassMetrics;

        // GPU 메모리 상태
        RHIMemoryStats MemoryStats;

        // 렌더 함수가 끝나 통계가 확정되었는지
        bool Available = false;

        // 해당 렌더 호출이 성공했는지
        bool RenderSucceeded = false;

        uint64 GetTotalDrawCalls() const
        {
            return DrawCalls + IndexedDrawCalls;
        }
    };
}