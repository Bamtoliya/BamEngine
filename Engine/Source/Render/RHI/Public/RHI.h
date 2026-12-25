#pragma once
#include "Base.h"
#include "RHITypes.h"
#include "RenderTypes.h"
#include "ShaderReflection.h"
#include "RHIFrameMetrics.h"
#include "RHICommandList.h"
#include "RHITransientHeap.h"
#include <chrono>
#include <span>

enum class EGraphicsBackend : Engine::uint8
{
    Unknown = 0,
    DirectX12,
    Vulkan,
    Metal
};

struct RHIDesc
{
    void* windowHandle = { nullptr };
    Engine::uint32 width = { 0 };
    Engine::uint32 height = { 0 };
    bool isVSync = { true };
    EGraphicsBackend graphicsBackend = EGraphicsBackend::Unknown;
};

struct RHIBufferDesc;
struct RHIShaderDesc;
struct RHITextureDesc;

struct RHIPipelineDesc;

enum class ERHIBufferType;

BEGIN(Engine)
struct SamplerDesc;
class RHIBuffer;
class RHIShader;
class RHISampler;
class RHITexture;
class RHIPipeline;
class RHIAccelerationStructure;
class RHIResource;
struct RHIRaytracingGeometryDesc;
struct RHIRaytracingInstanceDesc;

class RenderPass;

// CBV 캐싱 상태를 기록하는 장부 구조체
struct ConstantBufferBinding
{
    RHIBuffer* buffer = nullptr;         // 1번 방식: RHIBuffer 객체가 들어왔을 때
    uint32     offset = 0;        // 2번 방식: 링 버퍼 내 복사된 데이터의 오프셋
    bool       isDynamic = false;        // true면 링 버퍼(임시 데이터), false면 객체
};

// 링 버퍼에 복사한 동적 정점 데이터의 구간 (정점 버퍼 슬롯별)
struct DynamicVertexBinding
{
    uint32 offset = 0;
    uint32 size = 0;
    uint32 stride = 0;
    bool   isActive = false;
};

struct RHIDx12ImGuiInteropInfo
{
    void* Device = nullptr;
    void* CommandQueue = nullptr;
    void* SrvDescriptorHeap = nullptr;
    uint32 SrvDescriptorSize = 0u;
    uint32 FramesInFlight = 0u;
};

struct RHIVulkanImGuiInteropInfo
{
    void* Instance = nullptr;
    void* PhysicalDevice = nullptr;
    void* Device = nullptr;
    void* GraphicsQueue = nullptr;
    uint32 GraphicsQueueFamilyIndex = 0u;
    uint32 SwapchainFormat = 0u;
    uint32 SwapchainImageCount = 0u;
};

class ENGINE_API RHI : public Base
{
protected:
	using DESC = RHIDesc;
    RHI()
    {
        for (auto& idx : m_BoundBindlessTextureIndices) idx = INVALID_BINDLESS_INDEX;
        for (auto& idx : m_BoundBindlessStorageBufferIndices) idx = INVALID_BINDLESS_INDEX;
        for (auto& idx : m_BindlessRootConstants) idx = INVALID_BINDLESS_INDEX;
    }
    virtual ~RHI() = default;
    virtual EResult Initialize(void* arg) BAM_PURE;
public:
    virtual void Free() override;
public:
    virtual EResult Resize(uint32 width, uint32 height) { m_SwapChainWidth = width; m_SwapChainHeight = height; return EResult::Success; }
public:
    virtual EResult BeginFrame() BAM_PURE;
    virtual EResult EndFrame() BAM_PURE;
    virtual EResult WaitForGPU() { return EResult::Success; }

#pragma region Presentation
public:
    virtual bool SupportsVSync(bool) const { return false; }
    virtual EResult SetVSync(bool) { return EResult::NotImplemented; }
    bool IsVSyncEnabled() const { return m_VSyncEnabled; }
#pragma endregion

#pragma region Create Resources
public:
	virtual RHIBuffer* CreateBuffer(void* data, uint32 size, uint32 stride, ERHIBufferType type) BAM_PURE;
	virtual RHIBuffer* CreateVertexBuffer(void* data, uint32 size, uint32 stride) BAM_PURE;
	virtual RHIBuffer* CreateIndexBuffer(void* data, uint32 size, uint32 stride) BAM_PURE;
public:
    virtual RHITexture* CreateTextureFromFile(const char* filename) BAM_PURE;
    virtual RHITexture* CreateTextureFromFile(const wchar* filename) BAM_PURE;
    virtual RHITexture* CreateTexture(const RHITextureDesc& desc) BAM_PURE;
	virtual RHITexture* CreateTextureFromNativeHandle(void* nativeHandle) BAM_PURE;
    virtual EResult UploadTextureData(RHITexture* texture, const RHITextureDesc& desc, uint32 dstX = 0, uint32 dstY = 0) { return EResult::NotImplemented; }
public:
    virtual RHIPipeline* CreatePipeline(const RHIPipelineDesc& desc) BAM_PURE;
public:
    virtual RHISampler* CreateSampler(const SamplerDesc& desc) BAM_PURE;
public:
	virtual RHIShader* CreateShader(const RHIShaderDesc& desc) BAM_PURE;
#pragma endregion

#pragma region Bind Resources
public:
    virtual EResult BindRenderTarget(RHITexture* renderTarget, RHITexture* depthStencil) BAM_PURE;
    virtual EResult BindDepthSlice(RHITexture* depthStencil, uint32 sliceIndex) { return EResult::NotImplemented; }
	virtual EResult BindTexture(RHITexture* texture, uint32 slot);
    virtual EResult BindTextureSampler(RHITexture* texture, RHISampler* sampler, uint32 slot) BAM_PURE;
    virtual EResult BindRenderTargets(uint32 count, RHITexture** renderTargets, RHITexture* depthStencil) BAM_PURE;
public:
    virtual EResult BindShader(RHIShader* shader) BAM_PURE;
public:
    virtual EResult BindPipeline(RHIPipeline* pipeline) BAM_PURE;
    virtual void InvalidatePipelineBinding(const RHIPipeline* pipeline) {}
public:
    virtual EResult BindSampler(RHISampler* sampler) BAM_PURE;
    // 재질 샘플러 표(s0-s7, space1)의 한 칸에 텍스처 없이 샘플러만 묶는다(셰이더 그래프 Shader.Sampler 노드).
    // 지원하지 않는 백엔드는 NotImplemented를 돌려주며, 그 칸은 슬롯 텍스처의 샘플러로 남는다.
    virtual EResult BindMaterialSampler(RHISampler* sampler, uint32 samplerRegister) { return EResult::NotImplemented; }
public:
    virtual EResult BindVertexBuffers(uint32 firstSlot, RHIBuffer** vertexBuffers, uint32 count);
    virtual EResult BindIndexBuffer(RHIBuffer* indexBuffer);
    virtual EResult BindConstantBuffer(RHIBuffer* buffer, uint32 slot);
    virtual EResult BindConstantBuffer(const void* data, uint32 size, uint32 slot);
    virtual EResult BindConstantRangeBuffer(void* arg, uint32 slot, uint32 offset, uint32 size);
	virtual EResult BindStorageBuffer(RHIBuffer* buffer, uint32 slot);
    virtual EResult BindInstanceBuffer(RHIBuffer* buffer, uint32 offset);
    // stride는 셰이더의 StructuredBuffer 원소 크기와 같아야 한다 (예: sizeof(InstanceData)). 기본값을 두지 않는다.
    virtual EResult BindInstanceBuffer(const void* data, uint32 instanceCount, uint32 stride);
    virtual EResult BindComputeStorageBuffer(RHIBuffer* buffer, uint32 slot = 0) { return EResult::NotImplemented; }
    // Compute 셰이더의 쓰기용 2D 텍스처(RWTexture2D, u2~u5 space3)를 slot 0~3에 묶는다.
    // 텍스처는 ETextureUsage::ComputeReadWrite로 생성해야 하며, 바인딩은 다음 Dispatch 한 번에만 적용된다.
    virtual EResult BindComputeStorageTexture(RHITexture* texture, uint32 slot, uint32 mip = 0) { return EResult::NotImplemented; }
    // 프레임마다 바뀌는 정점 데이터를 링 버퍼에 복사해 slot에 묶는다. 지원하지 않는 백엔드는 NotImplemented.
    virtual EResult BindDynamicVertexBuffer(uint32 slot, const void* data, uint32 vertexCount, uint32 stride) { return EResult::NotImplemented; }
    virtual bool SupportsDynamicVertexBuffers() const { return false; }
#pragma endregion

#pragma region RenderPass
public:
    virtual EResult BeginRenderPass(RenderPass* renderPass) { return EResult::NotImplemented; }
    virtual EResult EndRenderPass() { return EResult::NotImplemented; }
    virtual EResult ClearRenderPass() { return EResult::NotImplemented; }
#pragma endregion

#pragma region Clear Resources
    virtual EResult ClearRenderTarget(RHITexture* renderTarget, vec4 color) BAM_PURE;
	virtual EResult ClearDepthStencil(RHITexture* depthStencil, f32 depth, uint8 stencil) BAM_PURE;
    virtual EResult ClearDepthSlice(RHITexture* depthStencil, uint32 sliceIndex, f32 depth, uint8 stencil) { return EResult::NotImplemented; }
#pragma endregion

#pragma region Draw
public:
    virtual EResult Draw(uint32 count) BAM_PURE;
    virtual EResult DrawIndexed(uint32 count) BAM_PURE;
    virtual EResult DrawInstanced(uint32 vertexCountPerInstance, uint32 instanceCount, uint32 startVertexLocation = 0, uint32 startInstanceLocation = 0) BAM_PURE;
    virtual EResult DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount, uint32 startIndexLocation = 0, int32 baseVertexLocation = 0, uint32 startInstanceLocation = 0) BAM_PURE;
    // 간접 인자 버퍼(ERHIBufferType::IndirectArgs)의 DrawIndexedInstanced 인자(20바이트: 인덱스 수, 인스턴스 수, 시작 인덱스, 기준 정점, 시작 인스턴스)를
    // argumentOffset부터 drawCount개 실행한다. 버퍼는 먼저 TransitionBufferToIndirectArgument로 읽기 상태여야 하며 GetCapabilities().SupportsIndirectDraw가 true일 때만 호출한다.
    static constexpr uint32 INDIRECT_DRAW_INDEXED_ARGUMENT_STRIDE = 20;
    virtual EResult DrawIndexedInstancedIndirect(RHIBuffer* argumentBuffer, uint32 argumentOffset, uint32 drawCount = 1) { return EResult::NotImplemented; }
    virtual EResult DrawTexture(RHITexture* texture) BAM_PURE;
    virtual EResult BlitTexture(class RHITexture* src, class RHITexture* dst) { return EResult::NotImplemented; }
    virtual EResult CopyTexture(class RHITexture* src, class RHITexture* dst) { return EResult::NotImplemented; }
    // Synchronous single-pixel download from a submitted RGBA32F texture, outside frame recording.
    virtual EResult ReadTexturePixel(RHITexture* texture, uint32 x, uint32 y, vec4& pixel)
    {
        return EResult::NotImplemented;
    }
    // 텍스처 전체 픽셀을 CPU 버퍼로 읽어옵니다 (썸네일 디스크 캐시 및 스크린샷용)
    virtual EResult ReadTexturePixels(RHITexture* texture, void* dstBuffer, uint32 dstBufferSize)
    {
        return EResult::NotImplemented;
    }
#pragma endregion

#pragma region Compute
public:
    using ERHIResourceState = Engine::ERHIResourceState;

    struct RHIResourceBarrier
    {
        RHITexture* texture = nullptr;
        RHIBuffer* buffer = nullptr;
        ERHIResourceState targetState = ERHIResourceState::Common;
        bool isUAV = false;
    };

    virtual EResult ResourceBarriers(const RHIResourceBarrier* barriers, uint32 count) { return EResult::NotImplemented; }
    virtual EResult Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ) { return EResult::NotImplemented; }
    virtual EResult ResourceBarrierUAV(RHIBuffer* buffer) { return EResult::NotImplemented; }
    // 같은 텍스처를 연속된 Dispatch가 쓰고 읽을 때 사이에 기록한다. SRV로 읽기 전환은 바인딩 시 자동으로 처리된다.
    virtual EResult ResourceBarrierUAV(RHITexture* texture) { return EResult::NotImplemented; }
    // BindComputeStorageBuffer로 이번 프레임에 쓴 Storage 버퍼를 BLAS 빌드 입력과 번호 읽기(space5)가 읽을 수 있게 바꾼다.
    // 같은 프레임에 다시 쓰지 않는 버퍼에만 쓴다. 다음 프레임에는 버퍼가 COMMON으로 돌아가 다시 쓸 수 있다.
    virtual EResult TransitionStorageBufferToShaderRead(RHIBuffer* buffer) { return EResult::NotImplemented; }
    // BindComputeStorageBuffer로 이번 프레임에 쓴 ERHIBufferType::IndirectArgs 버퍼를 간접 인자와 복사 원본으로 읽을 수 있게 바꾼다.
    // TransitionStorageBufferToShaderRead와 같은 규칙이다: 같은 프레임에 다시 쓰지 않는 버퍼에만 쓰고, 다음 프레임에는 COMMON으로 돌아가 다시 쓸 수 있다.
    virtual EResult TransitionBufferToIndirectArgument(RHIBuffer* buffer) { return EResult::NotImplemented; }
    // BindComputeStorageBuffer로 이번 프레임에 쓴 ERHIBufferType::Storage 버퍼를 CopyBufferToReadback의 원본으로 바꾼다. 규칙은 위 두 함수와 같다.
    virtual EResult TransitionStorageBufferToCopySource(RHIBuffer* buffer) { return EResult::NotImplemented; }
    // 간접 인자 버퍼의 앞 size바이트를 ERHIBufferType::Readback 버퍼로 복사한다(TransitionBufferToIndirectArgument 뒤). 읽기는 GetMappedPointer로,
    // 이 커맨드 리스트의 GPU 실행이 끝난 뒤(같은 프레임 슬롯이 다시 기록될 때)에만 유효하다.
    virtual EResult CopyBufferToReadback(RHIBuffer* source, RHIBuffer* readback, uint32 size) { return EResult::NotImplemented; }
#pragma endregion

#pragma region Bindless
public:
    static constexpr uint32 INVALID_BINDLESS_INDEX = 0xFFFFFFFFu;
    static constexpr uint32 MAX_BINDLESS_ROOT_CONSTANTS = 8u;
    // Compute/Graphics 셰이더가 번호로 직접 읽는 SRV/UAV/Sampler 번호.
    // 2D 텍스처는 space4, 버퍼(ByteAddressBuffer)는 space5에서 읽는다. 지원하지 않거나 만들 수 없으면 INVALID_BINDLESS_INDEX.
    virtual uint32 GetBindlessIndex(RHITexture* texture) { return INVALID_BINDLESS_INDEX; }
    virtual uint32 PeekBindlessIndex(RHITexture* texture) const { return INVALID_BINDLESS_INDEX; }
    virtual uint32 GetBindlessIndex(RHIBuffer* buffer) { return INVALID_BINDLESS_INDEX; }
    virtual uint32 GetBindlessUAVIndex(RHITexture* texture, uint32 mip = 0) { (void)texture; (void)mip; return INVALID_BINDLESS_INDEX; }
    virtual uint32 GetBindlessSamplerIndex(RHISampler* sampler) { (void)sampler; return INVALID_BINDLESS_INDEX; }
    virtual uint32 GetBoundBindlessTextureIndex(uint32 slot) const
    {
        return (slot < MAX_TEXTURE_SLOTS) ? m_BoundBindlessTextureIndices[slot] : INVALID_BINDLESS_INDEX;
    }
    virtual uint32 GetBoundBindlessStorageBufferIndex(uint32 slot) const
    {
        return (slot < MAX_STORAGE_BUFFERS) ? m_BoundBindlessStorageBufferIndices[slot] : INVALID_BINDLESS_INDEX;
    }
    virtual EResult SetBindlessRootConstants(const uint32* constants, uint32 count, uint32 offset = 0);
#pragma endregion

#pragma region Transient Memory Aliasing
public:
    virtual bool SupportsTransientHeapAliasing() const { return m_Capabilities.SupportsTransientHeapAliasing; }
    virtual RHIResourceMemoryRequirements GetTextureMemoryRequirements(const RHITextureDesc& desc) const;
    virtual RHIResourceMemoryRequirements GetBufferMemoryRequirements(uint64 sizeBytes, uint32 stride, ERHIBufferType type) const;
    virtual RHITransientHeap* AllocateTransientHeap(const RHITransientHeapDesc& desc) { (void)desc; return nullptr; }
    virtual RHITexture* CreateAliasedTexture(RHITransientHeap* heap, uint64 heapOffset, const RHITextureDesc& desc)
    {
        (void)heap; (void)heapOffset; (void)desc; return nullptr;
    }
    virtual RHIBuffer* CreateAliasedBuffer(RHITransientHeap* heap, uint64 heapOffset, uint32 size, uint32 stride, ERHIBufferType type)
    {
        (void)heap; (void)heapOffset; (void)size; (void)stride; (void)type; return nullptr;
    }
    virtual EResult ResourceBarrierAliasing(RHIResource* beforeResource, RHIResource* afterResource)
    {
        (void)beforeResource; (void)afterResource; return EResult::Success;
    }
#pragma endregion

#pragma region Raytracing
public:
    // 정적 삼각형 기하로 BLAS를 만들고 현재 프레임 커맨드 리스트에 빌드를 기록한다.
    // 프레임 기록 중에만 호출할 수 있으며, 미지원 백엔드·장치는 nullptr를 반환한다.
    virtual RHIAccelerationStructure* CreateBottomLevelAS(const RHIRaytracingGeometryDesc& desc) { return nullptr; }
    // allowUpdate로 만든 BLAS를 같은 개수의 새 정점으로 제자리 갱신(refit)한다. 삼각형 구성은 처음 빌드를 따른다.
    // 정점·인덱스 수가 처음과 다르면 InvalidArgument이며, 호출자는 BLAS를 새로 만든다.
    virtual EResult UpdateBottomLevelAS(RHIAccelerationStructure* bottomLevel, const RHIRaytracingGeometryDesc& desc)
    {
        return EResult::NotImplemented;
    }
    // 인스턴스 목록으로 TLAS를 다시 빌드한다. topLevel이 nullptr이면 새로 만들고, 용량이 부족하면 내부 버퍼를 키운다.
    // 인스턴스가 0개여도 유효한 빈 TLAS를 만든다.
    virtual EResult BuildTopLevelAS(RHIAccelerationStructure*& topLevel, const RHIRaytracingInstanceDesc* instances, uint32 instanceCount)
    {
        return EResult::NotImplemented;
    }
    // TLAS를 Compute 셰이더의 RaytracingAccelerationStructure(pass 텍스처 slot = MAX_MATERIAL_TEXTURE_SLOTS + n)로 묶는다.
    // 바인딩은 다음 Dispatch 한 번에만 적용된다.
    virtual EResult BindAccelerationStructure(RHIAccelerationStructure* topLevel, uint32 slot) { return EResult::NotImplemented; }
#pragma endregion

#pragma region Setter
    virtual EResult SetClearColor(vec4 color) BAM_PURE;
    virtual EResult SetViewport(int32 x, int32 y, uint32 width, uint32 height) BAM_PURE;
    virtual EResult SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom) BAM_PURE;
    void SetSwapChainWidth(uint32 width) { m_SwapChainWidth = width; }
    void SetSwapChainHeight(uint32 height) { m_SwapChainHeight = height; }
#pragma endregion

#pragma region Getter
    virtual void* GetNativeRHI() const BAM_PURE;
    virtual void* GetNativeGraphicsQueue() const { return nullptr; }
    virtual void* GetNativeCommandList() const { return nullptr; }
    // Restores RHI-owned descriptor heaps and invalidates cached pipeline state after external SDK dispatches (e.g. FSR/DLSS).
    virtual void RestoreDescriptorHeaps() {}
    virtual void* GetWindowHandle() const BAM_PURE;
    virtual void* GetCurrentCommandBuffer() const { return nullptr; }
	virtual RHITexture* GetBackBuffer() const { return m_BackBuffer; }
    uint32 GetSwapChainWidth() { return m_SwapChainWidth; }
    uint32 GetSwapChainHeight() { return m_SwapChainHeight; }
	virtual RenderPass* GetCurrentRenderPass() const { return m_CurrentRenderPass; }
    uint32 GetFrameResourceCount() const { return m_SwapChainBufferCount > 0 ? m_SwapChainBufferCount : 1; }
    uint32 GetFrameResourceIndex() const { return m_CurrentBackBufferIndex; }
#pragma endregion

#pragma region UI Interop
public:
    virtual bool GetDX12ImGuiInteropInfo(RHIDx12ImGuiInteropInfo& outInfo) const { outInfo = {}; return false; }
    virtual bool AllocateImGuiSrvDescriptor(uint64& outCpuHandle, uint64& outGpuHandle) { outCpuHandle = 0ull; outGpuHandle = 0ull; return false; }
    virtual void FreeImGuiSrvDescriptor(uint64 cpuHandle) { (void)cpuHandle; }
    virtual bool GetVulkanImGuiInteropInfo(RHIVulkanImGuiInteropInfo& outInfo) const { outInfo = {}; return false; }
    virtual void* GetImGuiVulkanTextureView(RHITexture* texture) const { (void)texture; return nullptr; }
    virtual void* GetImGuiVulkanDefaultSampler() const { return nullptr; }
    virtual EResult BeginImGuiBackbufferPass(std::span<RHITexture* const> sampledTextures, const vec4& clearColor = vec4(0.11f, 0.11f, 0.12f, 1.0f))
    {
        (void)sampledTextures;
        (void)clearColor;
        return EResult::NotImplemented;
    }
    virtual void EndImGuiBackbufferPass() {}
#pragma endregion

#pragma region Explicit RHI 2.0
public:
    virtual RHIDevice* GetRHIDevice() const { return nullptr; }
    RHIDevice* GetDevice() const { return GetRHIDevice(); }
    virtual RHIQueue* GetQueue(ERHIQueueType type) const;
    virtual RHICommandList* CreateCommandList(ERHIQueueType type);
    virtual RHIFence* CreateFence(uint64 initialValue = 0ull);
    virtual RHICommandList* GetPrimaryCommandList() const { return nullptr; }
    virtual bool SupportsAsyncCompute() const { return m_Capabilities.SupportsAsyncCompute; }
    virtual bool SupportsEnhancedBarriers() const { return m_Capabilities.SupportsEnhancedBarriers; }
    virtual EResult GetGpuMemoryStats(RHIGpuMemoryStats& outStats) const { outStats = {}; return EResult::NotImplemented; }
#pragma endregion

#pragma region Frame Metrics
public:
    virtual void BeginMetricsFrame();
    virtual void EndMetricsFrame(bool renderSucceeded);
    const RHIFrameMetrics& GetFrameMetrics() const { return m_CurrentFrameMetrics; }
    const RHIFrameMetrics& GetLastFrameMetrics() const { return m_LastFrameMetrics; }
    void RecordTerrainSubmitCPUMs(f32 elapsedMs, f32 foliagePrepareMs, f32 foliagePassSubmitMs)
    {
        m_CurrentFrameMetrics.TerrainSubmitCPUTimeMs += elapsedMs;
        m_CurrentFrameMetrics.FoliagePrepareCPUTimeMs += foliagePrepareMs;
        m_CurrentFrameMetrics.FoliagePassSubmitCPUTimeMs += foliagePassSubmitMs;
    }
    void RecordFoliagePassMetric(const std::wstring& passName, const RHIFoliagePassMetric& metric);
    virtual void BeginPassMetrics(const std::wstring& passName);
    virtual void EndPassMetrics();
    virtual const RHICapabilities& GetCapabilities() const { return m_Capabilities; }
    virtual RHIMemoryStats QueryMemoryStats() { return {}; }
    const RHIBufferUploadStats& GetBufferUploadStats() const { return m_BufferUploadStats; }
protected:
    RHIBufferUploadStats m_BufferUploadStats{};
    void RecordDraw(uint32 vertexCount);
    void RecordIndexedDraw(uint32 indexCount);
#pragma endregion

#pragma region Initialization
protected:
    EResult InitializeConstantBuffers();
    EResult InitializeInstanceBuffers();
    // 동적 링 버퍼에 data를 복사하고 복사한 버퍼와 위치를 돌려준다. 공간이 부족하면 OutOfMemory.
    EResult CopyToDynamicRingBuffer(const void* data, uint32 size, RHIBuffer*& outBuffer, uint32& outOffset);
    // 이전 프레임의 링 버퍼 구간을 가리키는 동적 정점 슬롯을 비운다. 프레임 시작 시 호출한다.
    void ResetDynamicVertexBindings();
#pragma endregion

#pragma region Member Variable
protected:
    RHIBuffer* m_VertexBuffers[MAX_BUFFER_SLOTS] = {nullptr};
    uint32 m_NumVertexBuffersBound = { 0 };
    DynamicVertexBinding m_DynamicVertexBindings[MAX_BUFFER_SLOTS] = {};
    RHIBuffer* m_IndexBuffer = { nullptr };
protected:
    ConstantBufferBinding m_ConstantBuffers[MAX_CONSTANT_BUFFER_SLOTS];
	RHITexture* m_CurrentTextures[MAX_TEXTURE_SLOTS] = { nullptr };
	RHIBuffer*  m_StorageBuffers[MAX_STORAGE_BUFFERS] = { nullptr };
    uint32 m_BoundBindlessTextureIndices[MAX_TEXTURE_SLOTS] = {};
    uint32 m_BoundBindlessStorageBufferIndices[MAX_STORAGE_BUFFERS] = {};
    uint32 m_BindlessRootConstants[MAX_BINDLESS_ROOT_CONSTANTS] = {};
protected:
    static constexpr uint32 DYNAMIC_CONSTANT_BUFFER_SIZE = 1024 * 1024 * 4; // 4MB
    RHIBuffer* m_DynamicConstantBuffers[MAX_SWAPCHAIN_BUFFERS] = { nullptr };
    uint32     m_DynamicBufferCursor = 0;
    uint32     m_ConstantBufferAlignment = 256;

    // 동적 인스턴스와 본 데이터는 백버퍼별 업로드 페이지를 재사용한다.
    static constexpr uint32 DYNAMIC_INSTANCE_PAGE_SIZE = 20 * 1024 * 1024;
    std::vector<RHIBuffer*> m_DynamicInstancePages[MAX_SWAPCHAIN_BUFFERS];
    std::size_t m_DynamicInstancePageIndex = 0;
    uint32     m_DynamicInstanceBufferCursor = 0;
protected:
	RHIShader* m_CurrentShader = { nullptr };
protected:
    bool m_VSyncEnabled = true;
    uint32 m_SwapChainWidth = { 0 };
    uint32 m_SwapChainHeight = { 0 };

	RHITexture* m_SwapChainBuffers[MAX_SWAPCHAIN_BUFFERS] = { nullptr };
	uint32 m_SwapChainBufferCount = { 0 };
	uint32 m_CurrentBackBufferIndex = { 0 };

	RHITexture* m_BackBuffer = { nullptr };
protected:
	RHITexture* m_CurrentRenderTargets[MAX_RENDER_TARGET_COUNT] = {nullptr};
	uint32 m_CurrentRenderTargetCount = { 0 };
	RHITexture* m_CurrentDepthStencil = { nullptr };
protected:
	RHIPipeline* m_CurrentPipeline = { nullptr };
    RenderPass* m_CurrentRenderPass = { nullptr };
protected:
    RHICapabilities m_Capabilities{};
    RHIFrameMetrics m_CurrentFrameMetrics{};
    RHIFrameMetrics m_LastFrameMetrics{};

    std::chrono::high_resolution_clock::time_point m_FrameStartTime;
    // 패스 안의 세부 구간(예: 조명 패스 안의 그림자 마스크)을 따로 재기 위한 중첩 스택
    struct PassTimer
    {
        std::wstring Name;
        std::chrono::high_resolution_clock::time_point StartTime;
    };
    std::vector<PassTimer> m_PassTimers;
#pragma endregion
};

END
