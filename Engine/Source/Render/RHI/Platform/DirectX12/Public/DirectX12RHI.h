#pragma once 
#include "RHI.h"
#include "DirectX12Types.h"
#include "DirectX12DescriptorAllocator.h"
#include "GpuHeapPageAllocator.h"
#include <dxgi1_6.h>
#include <directx/d3d12sdklayers.h>
#include <wrl/client.h>
#include <vector>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <cstddef>
#include <cstring>
#include <string_view>

using DirectX12RHIDesc = RHIDesc;

BEGIN(Engine)
class DX12Device;
class DX12Queue;
class DX12CommandList;

class DirectX12RHI : public RHI
{
private:
	using DESC = RHIDesc;
#pragma region Constructor&Destructor
private:
	DirectX12RHI() = default;
	virtual ~DirectX12RHI() = default;
	EResult Initialize(void* arg) override;
public:
	static DirectX12RHI* Create(void* arg = nullptr);
	virtual void Free() override;
#pragma endregion

public:
	virtual EResult Resize(uint32 width, uint32 height) override;
public:
	EResult BeginFrame() override;
	EResult EndFrame() override;
#pragma region Presentation
public:
	bool SupportsVSync(bool enabled) const override;
	EResult SetVSync(bool enabled) override;
#pragma endregion

#pragma region Create Resources
public:
	RHIBuffer* CreateBuffer(void* data, uint32 size, uint32 stride, ERHIBufferType type) override;
	RHIBuffer* CreateVertexBuffer(void* data, uint32 size, uint32 stride) override;
	RHIBuffer* CreateIndexBuffer(void* data, uint32 size, uint32 stride) override;
	EResult UploadBufferData(RHIBuffer* buffer, const void* data, uint32 size, uint32 offset = 0);
public:
	RHITexture* CreateTextureFromFile(const char* filename) override;
	RHITexture* CreateTextureFromFile(const wchar* filename) override;
	RHITexture* CreateTexture(const RHITextureDesc& desc) override;
	RHITexture* CreateTextureFromNativeHandle(void* nativeHandle) override;
	EResult UploadTextureData(RHITexture* texture, const RHITextureDesc& desc, uint32 dstX = 0, uint32 dstY = 0) override;
public:
	RHIPipeline* CreatePipeline(const RHIPipelineDesc& desc) override;
	RHISampler* CreateSampler(const SamplerDesc& desc) override;
	RHIShader* CreateShader(const RHIShaderDesc& desc) override;
#pragma endregion

#pragma region Bind Resources
public:
	EResult BindRenderTarget(RHITexture* renderTarget, RHITexture* depthStencil) override;
	EResult BindDepthSlice(RHITexture* depthStencil, uint32 sliceIndex) override;
	EResult BindTexture(RHITexture* texture, uint32 slot) override;
	EResult BindTextureSampler(RHITexture* texture, RHISampler* sampler, uint32 slot) override;
	EResult BindStorageBuffer(RHIBuffer* buffer, uint32 slot) override;
	EResult BindRenderTargets(uint32 count, RHITexture** renderTargets, RHITexture* depthStencil) override;
	EResult BindShader(RHIShader* shader) override;
	EResult BindPipeline(RHIPipeline* pipeline) override;
	void InvalidatePipelineBinding(const RHIPipeline* pipeline) override
	{
		if (m_CurrentPipeline == pipeline)
			m_CurrentPipeline = nullptr;
	}
	EResult BindSampler(RHISampler* sampler) override;
	EResult BindMaterialSampler(RHISampler* sampler, uint32 samplerRegister) override;
	EResult BindConstantRangeBuffer(void* arg, uint32 slot, uint32 offset, uint32 size) override;
	EResult BindInstanceBuffer(RHIBuffer* buffer, uint32 offset = 0) override;
	EResult BindComputeStorageBuffer(RHIBuffer* buffer, uint32 slot = 0) override;
	EResult BindComputeStorageTexture(RHITexture* texture, uint32 slot, uint32 mip = 0) override;
	EResult BindDynamicVertexBuffer(uint32 slot, const void* data, uint32 vertexCount, uint32 stride) override;
	bool SupportsDynamicVertexBuffers() const override { return true; }
#pragma endregion

#pragma region RenderPass
public:
	EResult BeginRenderPass(RenderPass* renderPass) override;
	EResult EndRenderPass() override;
	EResult ClearRenderPass() override;
#pragma endregion

#pragma region Clear Resources
public:
	EResult ClearRenderTarget(RHITexture* renderTarget, vec4 color) override;
	EResult ClearDepthStencil(RHITexture* depthStencil, f32 depth, uint8 stencil) override;
	EResult ClearDepthSlice(RHITexture* depthStencil, uint32 sliceIndex, f32 depth, uint8 stencil) override;
#pragma endregion

#pragma region MyRegion
public:
	// heapAllocation이 있으면 객체를 놓은 뒤 그 페이지도 돌려준다.
	void DeferRelease(ID3D12Object* object, const GpuHeapAllocation& heapAllocation = {});
	// 정적 지오메트리 힙에 버퍼를 만든다. 큰 버퍼거나 만들 수 없으면 false이며 호출자가 독립 메모리를 쓴다.
	bool CreatePlacedGeometryBuffer(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES initialState,
		Microsoft::WRL::ComPtr<ID3D12Resource>& outResource, GpuHeapAllocation& outAllocation);
	ENGINE_API void DeferDescriptorFree(DirectX12DescriptorAllocator* allocator, uint32 index);
	ENGINE_API EResult WaitForGPU() override;
private:
	EResult SignalFence(uint64& fenceValue);
	EResult WaitForFence(uint64 fenceValue);
	void CollectDeferredReleases();
#pragma endregion

#pragma region Pipeline Library
public:
	ID3D12PipelineLibrary* GetPipelineLibrary() const { return m_PipelineLibrary.Get(); }
	void MarkPipelineLibraryDirty() { m_PipelineLibraryDirty = true; }

	bool ContainsPipeline(const std::wstring& name) const
	{
		return m_PipelineNames.contains(name);
	}
	void RegisterPipelineName(const std::wstring& name)
	{
		m_PipelineNames.insert(name);
		m_PipelineLibraryDirty = true;
	}
private:
	void InitializePipelineLibrary();
	void SavePipelineLibrary();
#pragma endregion


#pragma region Draw
private:
	EResult ApplyShaderResources();
	// 영속 전역 Bindless 힙 테이블([12]/[13]) 및 루트 상수([14])를 Graphics/Compute에 통합 바인딩한다.
	void EnsureBindlessRootTablesBound(bool isCompute);
	// 슬롯별로 기록한 샘플러 설정으로 재질·패스 샘플러 표를 찾거나 만들어 루트 파라미터 2·8에 묶는다.
	EResult BindSamplerTables(bool isCompute);
	D3D12_VERTEX_BUFFER_VIEW GetBoundVertexBufferView(uint32 slot) const;
public:
	EResult Draw(uint32 count) override;
	EResult DrawIndexed(uint32 count) override;
	virtual EResult DrawInstanced(uint32 vertexCountPerInstance, uint32 instanceCount, uint32 startVertexLocation = 0, uint32 startInstanceLocation = 0) override;
	virtual EResult DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount, uint32 startIndexLocation = 0, int32 baseVertexLocation = 0, uint32 startInstanceLocation = 0) override;
	EResult DrawIndexedInstancedIndirect(RHIBuffer* argumentBuffer, uint32 argumentOffset, uint32 drawCount = 1) override;
	EResult DrawTexture(RHITexture* texture) override;
	EResult ReadTexturePixel(RHITexture* texture, uint32 x, uint32 y, vec4& pixel) override;	
	EResult ReadTexturePixels(RHITexture* texture, void* dstBuffer, uint32 dstBufferSize) override;
	EResult BlitTexture(RHITexture* src, RHITexture* dst) override;
	EResult CopyTexture(RHITexture* src, RHITexture* dst) override;
#pragma endregion

#pragma region Compute
public:
	EResult ResourceBarriers(const RHIResourceBarrier* barriers, uint32 count) override;
	EResult Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ) override;
	EResult ResourceBarrierUAV(RHIBuffer* buffer) override;
	EResult ResourceBarrierUAV(RHITexture* texture) override;
	EResult TransitionStorageBufferToShaderRead(RHIBuffer* buffer) override;
	EResult TransitionBufferToIndirectArgument(RHIBuffer* buffer) override;
	EResult TransitionStorageBufferToCopySource(RHIBuffer* buffer) override;
	EResult CopyBufferToReadback(RHIBuffer* source, RHIBuffer* readback, uint32 size) override;
	EResult CopyDiagnosticColorRoi(RHITexture* texture, RHIBuffer* readback, uint32 x, uint32 y, uint32 readbackOffset = 0, bool allowUnboundLightingPass = false);
    RHITexture* GetDiagnosticBoundTexture(uint32 slot) const noexcept
    {
        return slot < MAX_TEXTURE_SLOTS ? m_CurrentTextures[slot] : nullptr;
    }
    EResult CopyDiagnosticMappedBuffer(bool storage, uint32 slot, uint32 size, RHIBuffer* readback, uint32 destinationOffset, uint64& cpuHash);
    // Nonvirtual diagnostics: no RHI ABI/vtable changes.
    void GetDiagnosticShadowBinding(uint64& boundAtlas, uint64& tableAtlas, uint32& tableIndex, uint32& resourceState) const;
    void ReadDiagnosticConstantBinding(uint32 slot, uint32 byteOffset, uint32& value, uint64& address, uint64& pipelineId) const;
    // Diagnostic-only CBV allocation using the independent fenced instance upload pages.
    EResult BindDiagnosticConstantFromInstanceRing(const void* data, uint32 size, uint32 slot);
    void GetDiagnosticColorBindings(uint64& color, uint64& scatter) const
    {
        color = m_DiagnosticBoundColors[0]; scatter = m_DiagnosticBoundColors[1];
    }
#pragma endregion

#pragma region Raytracing
public:
	RHIAccelerationStructure* CreateBottomLevelAS(const RHIRaytracingGeometryDesc& desc) override;
	EResult UpdateBottomLevelAS(RHIAccelerationStructure* bottomLevel, const RHIRaytracingGeometryDesc& desc) override;
	EResult BuildTopLevelAS(RHIAccelerationStructure*& topLevel, const RHIRaytracingInstanceDesc* instances, uint32 instanceCount) override;
	EResult BindAccelerationStructure(RHIAccelerationStructure* topLevel, uint32 slot) override;
#pragma endregion

#pragma region Setter
public:
	EResult SetClearColor(vec4 color) override;
	EResult SetViewport(int32 x, int32 y, uint32 width, uint32 height) override;
	EResult SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom) override;
#pragma endregion

#pragma region Getter
public:
	virtual void* GetNativeRHI() const override { return m_Device.Get(); }
	virtual void* GetNativeGraphicsQueue() const override { return m_CommandQueue.Get(); }
	virtual void* GetNativeCommandList() const override { return m_CommandList.Get(); }
	void RestoreDescriptorHeaps() override;
	virtual void* GetWindowHandle() const override { return m_WindowHandle; }
	bool GetDX12ImGuiInteropInfo(RHIDx12ImGuiInteropInfo& outInfo) const override;
	bool AllocateImGuiSrvDescriptor(uint64& outCpuHandle, uint64& outGpuHandle) override;
	void FreeImGuiSrvDescriptor(uint64 cpuHandle) override;
	EResult BeginImGuiBackbufferPass(std::span<RHITexture* const> sampledTextures, const vec4& clearColor = vec4(0.11f, 0.11f, 0.12f, 1.0f)) override;
public:
	ID3D12CommandQueue* GetCommandQueue() const { return m_CommandQueue.Get(); }
	ID3D12GraphicsCommandList* GetCommandList() const { return m_CommandList.Get(); }
	// 런타임이 인터페이스를 제공하지 않으면 nullptr를 반환한다.
	// DXR 사용 가능 여부는 인터페이스 존재가 아니라 GetCapabilities()의 SupportsInlineRaytracing으로 판정한다.
	ID3D12Device5* GetDevice5() const { return m_Device5.Get(); }
	ID3D12GraphicsCommandList4* GetCommandList4() const { return m_CommandList4.Get(); }
	ID3D12GraphicsCommandList7* GetCommandList7() const { return m_CommandList7.Get(); }
	ID3D12QueryHeap* GetTimestampQueryHeap() const { return m_TimestampQueryHeap.Get(); }
	ID3D12Resource* GetCurrentTimestampReadbackBuffer() const
	{
		return (m_CurrentBackBufferIndex < MAX_SWAPCHAIN_BUFFERS) ? m_TimestampReadbackBuffers[m_CurrentBackBufferIndex].Get() : nullptr;
	}
	uint32 GetMaxTimestampQueries() const { return MAX_TIMESTAMP_QUERIES; }
	bool IsFrameRecording() const { return m_FrameRecording; }
	// 버퍼는 커맨드 리스트 제출이 끝나면 COMMON으로 감쇠한다. 추적 상태가 실제 상태와 같은 것은
	// 이번 프레임 커맨드 리스트에서 전환을 기록한 버퍼뿐이다(현재는 프레임 내 업로드).
	bool IsBufferStateRecordedThisFrame(const RHIBuffer* buffer) const { return m_BuffersTransitionedThisFrame.contains(buffer); }
	void MarkBufferStateRecordedThisFrame(const RHIBuffer* buffer) { m_BuffersTransitionedThisFrame.insert(buffer); }
public:
	DirectX12DescriptorAllocator* GetRTVAllocator() const { return m_RtvAllocator; }
	DirectX12DescriptorAllocator* GetDSVAllocator() const { return m_DsvAllocator; }
	DirectX12DescriptorAllocator* GetSRVAllocator() const { return m_SrvAllocator; }
	DirectX12DescriptorAllocator* GetSamplerAllocator() const { return m_SamplerAllocator; }
public:
	ID3D12RootSignature* GetGlobalRootSignature() const { return m_GlobalRootSignature.Get(); }
	// 전역 루트 시그니처 구성이 바뀔 때마다 올린다. PSO 디스크 캐시 키에 섞여 이전 구성의 PSO를 불러오지 않게 한다.
	// 2: [11] Compute Storage Texture UAV Table(u2-u5, space3) 추가
	// 3: [12]-[13] Bindless Texture/Buffer Table(space4/space5) 추가
	// 4: SM 6.6 Direct Heap Indexing 플래그 + [14] Bindless Root Constants(b0, space4) + Graphics/Compute 통합 바인딩
	static constexpr uint32 GLOBAL_ROOT_SIGNATURE_LAYOUT_VERSION = 4;
#pragma endregion


#pragma region Bindless
public:
	virtual uint32 GetBindlessIndex(RHITexture* texture) override;
	virtual uint32 PeekBindlessIndex(RHITexture* texture) const override;
	virtual uint32 GetBindlessIndex(RHIBuffer* buffer) override;
	virtual uint32 GetBindlessUAVIndex(RHITexture* texture, uint32 mip = 0) override;
	virtual uint32 GetBindlessSamplerIndex(RHISampler* sampler) override;
	virtual EResult SetBindlessRootConstants(const uint32* constants, uint32 count, uint32 offset = 0) override;
	// 버퍼가 해제될 때 번호를 지연 반환한다.
	void ReleaseBindlessBuffer(uint32 descriptorIndex);
#pragma endregion

#pragma region Transient Memory Aliasing
public:
	virtual bool SupportsTransientHeapAliasing() const override { return m_Device != nullptr; }
	virtual RHIResourceMemoryRequirements GetTextureMemoryRequirements(const RHITextureDesc& desc) const override;
	virtual RHIResourceMemoryRequirements GetBufferMemoryRequirements(uint64 sizeBytes, uint32 stride, ERHIBufferType type) const override;
	virtual RHITransientHeap* AllocateTransientHeap(const RHITransientHeapDesc& desc) override;
	virtual RHITexture* CreateAliasedTexture(RHITransientHeap* heap, uint64 heapOffset, const RHITextureDesc& desc) override;
	virtual RHIBuffer* CreateAliasedBuffer(RHITransientHeap* heap, uint64 heapOffset, uint32 size, uint32 stride, ERHIBufferType type) override;
	virtual EResult ResourceBarrierAliasing(RHIResource* beforeResource, RHIResource* afterResource) override;
#pragma endregion

#pragma region Explicit RHI 2.0
public:
	virtual RHIDevice* GetRHIDevice() const override;
	virtual RHIQueue* GetQueue(ERHIQueueType type) const override;
	virtual RHICommandList* CreateCommandList(ERHIQueueType type) override;
	virtual RHIFence* CreateFence(uint64 initialValue = 0ull) override;
	virtual RHICommandList* GetPrimaryCommandList() const override;
	virtual bool SupportsAsyncCompute() const override { return m_AsyncComputeSupported; }
	virtual bool SupportsEnhancedBarriers() const override { return m_EnhancedBarriersSupported; }
	virtual EResult GetGpuMemoryStats(RHIGpuMemoryStats& outStats) const override;
private:
	void InitializeExplicitRHI();
	void DestroyExplicitRHI();
#pragma endregion

#pragma region Frame Metrics
public:
	virtual void BeginPassMetrics(const std::wstring& passName) override;
	virtual void EndPassMetrics() override;
	virtual void EndMetricsFrame(bool renderSucceeded) override;
	virtual RHIMemoryStats QueryMemoryStats() override;
private:
	void InitializeCapabilities();
	void InitializeTimestampQueries();
#pragma endregion

private:
	EResult CreateDeviceOnHighPerformanceAdapter();



	
private:
	Microsoft::WRL::ComPtr<ID3D12Resource> CreateTextureUploadBuffer(UINT64 size);

	// 프레임 안에서 올리는 버퍼 데이터는 업로드 힙을 새로 만들지 않고 구역을 나눠 쓴다.
	struct FrameUploadChunk
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> Buffer;
		uint8* Memory = nullptr;
		UINT64 Used = 0;
	};
	static constexpr UINT64 FRAME_UPLOAD_CHUNK_SIZE = 8ull * 1024 * 1024;
	std::vector<FrameUploadChunk> m_FrameUploadArenas[MAX_SWAPCHAIN_BUFFERS];
	void ResetFrameUploadArena();
	bool AllocateFrameUpload(UINT64 size, Microsoft::WRL::ComPtr<ID3D12Resource>& outBuffer, UINT64& outOffset, uint8*& outMemory);

	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_TextureUploadBuffers[MAX_SWAPCHAIN_BUFFERS];
	std::size_t m_TextureUploadCursors[MAX_SWAPCHAIN_BUFFERS] = {};
private:

	//DirectX 12 Core
	Microsoft::WRL::ComPtr<IDXGIFactory4> m_DXGIFactory;
	Microsoft::WRL::ComPtr<IDXGIAdapter1> m_Adapter; // 장치를 생성한 어댑터 (메모리 통계 조회에도 사용)
	Microsoft::WRL::ComPtr<ID3D12Device> m_Device;
	Microsoft::WRL::ComPtr<ID3D12InfoQueue1> m_ValidationInfoQueue;
	DWORD m_ValidationCallbackCookie = 0;
	Microsoft::WRL::ComPtr<ID3D12Device5> m_Device5; // DXR 가속 구조 생성용, 미지원 시 nullptr

	Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_CommandQueue;
	Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_ComputeCommandQueue;
	Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_CopyCommandQueue;
	Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_CommandAllocators[MAX_SWAPCHAIN_BUFFERS];
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_CommandList;
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> m_CommandList4; // 같은 커맨드 리스트의 DXR 인터페이스, 미지원 시 nullptr
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList7> m_CommandList7; // Enhanced Barriers 인터페이스, 미지원 시 nullptr

	bool m_EnhancedBarriersSupported = false;
	bool m_AsyncComputeSupported = false;
	bool m_CopyQueueSupported = false;
	DX12Device* m_ExplicitDevice = nullptr;
	DX12Queue* m_DirectQueue = nullptr;
	DX12Queue* m_AsyncComputeQueue = nullptr;
	DX12Queue* m_CopyQueue = nullptr;
	DX12CommandList* m_PrimaryCommandList = nullptr;

	Microsoft::WRL::ComPtr<IDXGISwapChain3> m_SwapChain;

	Microsoft::WRL::ComPtr<ID3D12CommandSignature> m_DrawIndexedIndirectSignature; // DrawIndexedInstancedIndirect용, 생성 실패 시 nullptr

	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_DynamicHeaps[MAX_SWAPCHAIN_BUFFERS];
	uint32 m_DynamicHeapCursor = 0;

	Microsoft::WRL::ComPtr<ID3D12Fence> m_Fence;
	uint64 m_CurrentFenceValue = 0;
	uint64 m_FrameFenceValues[MAX_SWAPCHAIN_BUFFERS] = {};
	bool m_FrameRecording = false;
	bool m_FrameFailed = false;
	// 렌더 패스 안에서 업로드를 거부한 텍스처. 같은 텍스처의 오류 로그는 한 번만 남긴다.
	std::unordered_set<const RHITexture*> m_PassUploadRejectedLogged;
	HANDLE m_FenceEvent = nullptr;

	HWND m_WindowHandle = nullptr;
	vec4 m_ClearColor = { 0.3f, 0.3f, 0.3f, 1.0f };

	static constexpr uint32 SRV_TABLE_SIZE = MAX_TEXTURE_SLOTS;
	static constexpr uint32 UAV_TABLE_SIZE = MAX_COMPUTE_STORAGE_TEXTURE_SLOTS; // Root Param [11]: u2-u5, space3
	static constexpr uint32 COMPUTE_UAV_TABLE_ROOT_INDEX = 11;
	// 다음 Dispatch 한 번에만 적용되는 쓰기 텍스처. Dispatch와 프레임 시작 시 비운다(참조를 보유하지 않음).
	RHITexture* m_ComputeStorageTextures[UAV_TABLE_SIZE] = {};
	uint32 m_ComputeStorageTextureMips[UAV_TABLE_SIZE] = {};
	// 다음 Dispatch 한 번에만 적용되는 TLAS SRV(참조를 보유하지 않음). Dispatch와 프레임 시작 시 비운다.
	RHIAccelerationStructure* m_ComputeAccelerationStructure = nullptr;
	uint32 m_ComputeAccelerationStructureSlot = UINT32_MAX;
	// 이번 프레임 커맨드 리스트에서 상태 전환을 기록한 버퍼(주소 비교만 하며 역참조하지 않는다). BeginFrame에서 비운다.
	std::unordered_set<const RHIBuffer*> m_BuffersTransitionedThisFrame;
	static constexpr uint32 FRAME_SRV_DESCRIPTOR_COUNT = SRV_TABLE_SIZE * 1024;
	// 재질(s0-s7, space1)·패스(s0-s7, space3) 샘플러 표. 루트 테이블은 연속 8칸을 읽으므로 샘플러 하나의 핸들을 표 시작으로 주면
	// s1 이후가 힙에서 우연히 뒤에 있는 샘플러가 된다. 그래서 BindTextureSampler는 슬롯별 설정만 기록하고, 드로우 직전에
	// 같은 설정 조합의 연속 표를 찾거나 만들어 묶는다(묶는 순서와 무관). 표는 설정 내용으로 찾으므로 샘플러 수명과 무관해 지우지 않는다.
	static constexpr uint32 SAMPLER_TABLE_SIZE = 8;
	static constexpr uint32 SAMPLER_HEAP_CAPACITY = 2048; // 셰이더가 보는 샘플러 힙의 D3D12 상한
	using SamplerTableKey = std::array<D3D12_SAMPLER_DESC, SAMPLER_TABLE_SIZE>;
	struct SamplerTableKeyHash
	{
		size_t operator()(const SamplerTableKey& key) const
		{
			return std::hash<std::string_view>()(std::string_view(reinterpret_cast<const char*>(key.data()), sizeof(SamplerTableKey)));
		}
	};
	struct SamplerTableKeyEqual
	{
		bool operator()(const SamplerTableKey& a, const SamplerTableKey& b) const { return std::memcmp(a.data(), b.data(), sizeof(SamplerTableKey)) == 0; }
	};
	std::unordered_map<SamplerTableKey, uint32, SamplerTableKeyHash, SamplerTableKeyEqual> m_SamplerTables; // 값은 샘플러 힙 안의 표 시작 번호
	SamplerTableKey m_BoundSamplers[2] = {}; // [0] 재질 s0-s7(space1), [1] 패스 s0-s7(space3). 묶지 않은 칸은 기본 샘플러 설정
	uint32 m_BoundSamplerTables[2] = { UINT32_MAX, UINT32_MAX }; // m_BoundSamplers에 맞는 표 번호. 설정이 바뀌면 UINT32_MAX
	bool m_SamplerHeapFullReported = false;
	// 번호로 읽는 배열은 SRV 힙 전체를 가리킨다. 텍스처는 자기 SRV 번호를, 버퍼는 처음 요청할 때 만든 원시 SRV 번호를 쓴다.
	static constexpr uint32 BINDLESS_TEXTURE_ROOT_INDEX = 12;
	static constexpr uint32 BINDLESS_BUFFER_ROOT_INDEX = 13;
	static constexpr uint32 BINDLESS_CONSTANTS_ROOT_INDEX = 14;
	static constexpr uint32 MAX_BINDLESS_BUFFERS = 16384;
	bool m_BindlessSupported = false;
	bool m_SM66DynamicResourcesSupported = false;
	D3D12_RESOURCE_HEAP_TIER m_ResourceHeapTier = D3D12_RESOURCE_HEAP_TIER_1;
	uint32 m_BindlessBufferCount = 0;
	bool m_BindlessGraphicsTablesBound = false;
	bool m_BindlessComputeTablesBound = false;
	bool m_BindlessGraphicsConstantsDirty = true;
	bool m_BindlessComputeConstantsDirty = true;
	bool m_ExplicitBindlessConstants = false;
	// 빈 슬롯(Null SRV/UAV)을 매번 40~44회 CreateShaderResourceView/UAV로 만들지 않고
	// Non-Shader-Visible CPU-only 템플릿 힙에서 CopyDescriptorsSimple 1회로 일괄 복사한다.
	static constexpr uint32 NULL_TEMPLATE_STRIDE = SRV_TABLE_SIZE + UAV_TABLE_SIZE;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_NullDescriptorTemplateHeap;
	bool m_MaterialSrvDirty = true;
	bool m_PassSrvDirty = true;
	bool m_ComputeUavDirty = true;
	bool m_LastMaterialTableWasLighting = false;
	bool m_LastPassTableWasLighting = false;
	uint32 m_LastAppliedMaterialTableIndex = UINT32_MAX;
	uint32 m_LastAppliedPassTableIndex = UINT32_MAX;
	uint32 m_LastAppliedComputeUavTableIndex = UINT32_MAX;
	bool m_LastAppliedWasCompute = false;
	RHITexture* m_CurrentPassOutputTextures[MAX_RENDER_TARGET_COUNT + 1] = {};
	uint32 m_CurrentPassOutputCount = 0;

	uint32 m_SRVTableStartIndices[MAX_SWAPCHAIN_BUFFERS] = {};
	// 레거시 space1/space3 슬롯 호환용 고정 크기 직접 매핑 캐시(힙 할당·해시맵 없음).
	static constexpr uint32 LEGACY_TABLE_CACHE_SIZE = 128u;
	struct LegacyTableCacheEntry
	{
		uint64 HashA = 0ull;
		uint64 HashB = 0ull;
		uint32 TableIndex = UINT32_MAX;
		uint32 FrameId = 0u;
	};
	uint32 m_LegacyTableCacheFrameId = 1u;
	std::array<LegacyTableCacheEntry, LEGACY_TABLE_CACHE_SIZE> m_MaterialTableCache{};
	std::array<LegacyTableCacheEntry, LEGACY_TABLE_CACHE_SIZE> m_PassTableCache{};

	DirectX12DescriptorAllocator* m_RtvAllocator = nullptr; // 렌더타겟용 주차장
	DirectX12DescriptorAllocator* m_DsvAllocator = nullptr; // 뎁스용 주차장
	DirectX12DescriptorAllocator* m_SrvAllocator = nullptr; // 일반 텍스처(셰이더 리소스)용 주차장
	DirectX12DescriptorAllocator* m_SamplerAllocator = nullptr; // 샘플러용 주차장
	std::vector<D3D12_RESOURCE_BARRIER> m_ImGuiBarrierScratch;

	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_GlobalRootSignature = nullptr;

	Microsoft::WRL::ComPtr<ID3D12PipelineLibrary> m_PipelineLibrary;
	std::vector<uint8_t> m_PipelineLibraryData;
	std::unordered_set<std::wstring> m_PipelineNames;
	bool m_PipelineLibraryDirty = false;

	// 배치된 버퍼보다 나중에 파괴되도록 지연 해제 목록보다 먼저 선언한다.
	static constexpr UINT64 GEOMETRY_HEAP_PAGE_SIZE = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT; // 64KB
	static constexpr UINT64 GEOMETRY_HEAP_SIZE = 32ull * 1024 * 1024;
	static constexpr UINT64 MAX_PLACED_GEOMETRY_SIZE = 8ull * 1024 * 1024;
	std::vector<Microsoft::WRL::ComPtr<ID3D12Heap>> m_GeometryHeaps;
	GpuHeapPageAllocator m_GeometryPages{ static_cast<uint32>(GEOMETRY_HEAP_SIZE / GEOMETRY_HEAP_PAGE_SIZE) };

	struct DeferredReleaseEntry
	{
		uint64 fenceValue = 0;
		Microsoft::WRL::ComPtr<ID3D12Object> object;
		GpuHeapAllocation heapAllocation;
		DirectX12DescriptorAllocator* descriptorAllocator = nullptr;
		uint32 descriptorIndex = UINT32_MAX;
	};
	std::vector<DeferredReleaseEntry> m_DeferredReleases;

#pragma region Frame Metrics
	static constexpr uint32 MAX_TIMESTAMP_QUERIES = 512;
	Microsoft::WRL::ComPtr<ID3D12QueryHeap> m_TimestampQueryHeap;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_TimestampReadbackBuffers[MAX_SWAPCHAIN_BUFFERS];
	uint64 m_TimestampFrequency = 0;
	uint32 m_TimestampQueryCount = 0;
	uint32 m_ResolvedQueryCounts[MAX_SWAPCHAIN_BUFFERS] = {};
	// depth 0은 최상위 패스, 1 이상은 바깥 패스 시간에 이미 포함된 세부 구간이다.
	struct PassQueryRange { std::wstring passName; uint32 startIndex = 0; uint32 endIndex = 0; uint32 depth = 0; };
	std::vector<PassQueryRange> m_ActivePassQueries;
	// 열린 구간의 m_ActivePassQueries 인덱스. 쿼리를 배정받지 못한 구간은 UINT32_MAX다.
	std::vector<uint32> m_OpenPassQueries;
	uint32 m_OpenTimestampCount = 0;
	std::vector<PassQueryRange> m_CompletedPassQueries[MAX_SWAPCHAIN_BUFFERS];
	// 프레임 제한 뷰포트는 매 프레임 제출하지 않으므로 패스별 마지막 결과를 유지하고, 오래 갱신되지 않은 항목만 지운다.
	struct GPUTimestampResult { f32 TimeMs = 0.0f; uint64 ReadbackIndex = 0; };
	static constexpr uint64 TIMESTAMP_RESULT_RETENTION = 600;
	std::unordered_map<std::wstring, GPUTimestampResult> m_LastGPUTimestampResults;
	uint64 m_TimestampReadbackIndex = 0;
    uint64 m_DiagnosticLastShadowTableResource = 0;
    uint64 m_DiagnosticBoundColors[2]{};
#pragma endregion

};
END
