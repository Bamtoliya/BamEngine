#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHI.h"
#include "VulkanTypes.h"
#include <array>
#include <unordered_map>
#include <vector>

BEGIN(Engine)

enum class EVulkanImageDim : uint8;
class VulkanAccelerationStructure;
class VulkanBuffer;
class VulkanCommandList;
class VulkanDevice;
class VulkanPipeline;
class VulkanQueue;
class VulkanSampler;
class VulkanTexture;

class ENGINE_API VulkanRHI final : public RHI
{
public:
	static constexpr uint32 MAX_FRAMES_IN_FLIGHT = 2;
	static constexpr uint32 DESCRIPTOR_SET_COUNT = 4;
	static constexpr uint32 BINDLESS_DESCRIPTOR_SET_COUNT = 6;
	static constexpr uint32 MATERIAL_SRV_COUNT = 16;
	static constexpr uint32 MATERIAL_SAMPLER_COUNT = 8;
	static constexpr uint32 PASS_SRV_COUNT = MAX_PASS_TEXTURE_SLOTS;
	static constexpr uint32 PASS_SAMPLER_COUNT = 8;
	static constexpr uint32 COMPUTE_UAV_BUFFER_COUNT = 2;
	static constexpr uint32 COMPUTE_UAV_TEXTURE_COUNT = 4;
	static constexpr uint32 MAX_BINDLESS_CAP = 16384u;
	static constexpr uint32 MAX_BINDLESS_SAMPLERS_CAP = 1024u;

	struct RaytracingFunctions
	{
		PFN_vkCreateAccelerationStructureKHR CreateAS = nullptr;
		PFN_vkDestroyAccelerationStructureKHR DestroyAS = nullptr;
		PFN_vkGetAccelerationStructureBuildSizesKHR GetBuildSizes = nullptr;
		PFN_vkCmdBuildAccelerationStructuresKHR CmdBuildAS = nullptr;
		PFN_vkGetAccelerationStructureDeviceAddressKHR GetASDeviceAddress = nullptr;
	};

	// DXC SPIR-V 레지스터 시프트 계약 (-fvk-b-shift 0, -fvk-t-shift 16, -fvk-s-shift 48, -fvk-u-shift 64)
	static constexpr uint32 BINDING_SHIFT_CBV = 0;
	static constexpr uint32 BINDING_SHIFT_SRV = 16;
	static constexpr uint32 BINDING_SHIFT_SAMPLER = 48;
	static constexpr uint32 BINDING_SHIFT_UAV = 64;

private:
	VulkanRHI() = default;
	virtual ~VulkanRHI() = default;
	virtual EResult Initialize(void* arg) override;

public:
	static VulkanRHI* Create(void* arg);
	virtual void Free() override;

public:
	virtual EResult Resize(uint32 width, uint32 height) override;
	virtual EResult BeginFrame() override;
	virtual EResult EndFrame() override;

	virtual bool SupportsVSync(bool enabled) const override;
	virtual EResult SetVSync(bool enabled) override;

public:
	virtual RHIBuffer* CreateBuffer(void* data, uint32 size, uint32 stride, ERHIBufferType type) override;
	virtual RHIBuffer* CreateVertexBuffer(void* data, uint32 size, uint32 stride) override;
	virtual RHIBuffer* CreateIndexBuffer(void* data, uint32 size, uint32 stride) override;
	virtual RHITexture* CreateTextureFromFile(const char* filename) override;
	virtual RHITexture* CreateTextureFromFile(const wchar_t* filename) override;
	virtual RHITexture* CreateTexture(const RHITextureDesc& desc) override;
	virtual RHITexture* CreateTextureFromNativeHandle(void* nativeHandle) override;
	virtual EResult UploadTextureData(RHITexture* texture, const RHITextureDesc& desc, uint32 dstX = 0, uint32 dstY = 0) override;
	virtual RHIPipeline* CreatePipeline(const RHIPipelineDesc& desc) override;
	virtual RHISampler* CreateSampler(const SamplerDesc& desc) override;
	virtual RHIShader* CreateShader(const RHIShaderDesc& desc) override;

public:
	virtual EResult BindRenderTarget(RHITexture* renderTarget, RHITexture* depthStencil) override;
	virtual EResult BindTexture(RHITexture* texture, uint32 slot) override;
	virtual EResult BindTextureSampler(RHITexture* texture, RHISampler* sampler, uint32 slot) override;
	virtual EResult BindRenderTargets(uint32 count, RHITexture** renderTargets, RHITexture* depthStencil) override;
	virtual EResult BindDepthSlice(RHITexture* depthStencil, uint32 sliceIndex) override;
	virtual EResult BindShader(RHIShader* shader) override;
	virtual EResult BindPipeline(RHIPipeline* pipeline) override;
	virtual void InvalidatePipelineBinding(const RHIPipeline* pipeline) override;
	virtual EResult BindSampler(RHISampler* sampler) override;
	virtual EResult BindMaterialSampler(RHISampler* sampler, uint32 samplerRegister) override;
	virtual EResult BindConstantBuffer(RHIBuffer* buffer, uint32 slot) override;
	virtual EResult BindConstantBuffer(const void* data, uint32 size, uint32 slot) override;
	virtual EResult BindStorageBuffer(RHIBuffer* buffer, uint32 slot) override;
	virtual EResult BindInstanceBuffer(RHIBuffer* buffer, uint32 offset) override;
	virtual EResult BindComputeStorageBuffer(RHIBuffer* buffer, uint32 slot = 0) override;
	virtual EResult BindComputeStorageTexture(RHITexture* texture, uint32 slot, uint32 mip = 0) override;
	virtual EResult BindDynamicVertexBuffer(uint32 slot, const void* data, uint32 vertexCount, uint32 stride) override;
	virtual bool SupportsDynamicVertexBuffers() const override { return true; }

public:
	virtual EResult BeginRenderPass(RenderPass* renderPass) override;
	virtual EResult EndRenderPass() override;
	virtual EResult ClearRenderPass() override;

public:
	virtual EResult ClearRenderTarget(RHITexture* renderTarget, vec4 color) override;
	virtual EResult ClearDepthStencil(RHITexture* depthStencil, f32 depth, uint8 stencil) override;
	virtual EResult ClearDepthSlice(RHITexture* depthStencil, uint32 sliceIndex, f32 depth, uint8 stencil) override;

public:
	virtual EResult Draw(uint32 count) override;
	virtual EResult DrawIndexed(uint32 count) override;
	virtual EResult DrawInstanced(uint32 vertexCountPerInstance, uint32 instanceCount, uint32 startVertexLocation = 0, uint32 startInstanceLocation = 0) override;
	virtual EResult DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount, uint32 startIndexLocation = 0, int32 baseVertexLocation = 0, uint32 startInstanceLocation = 0) override;
	virtual EResult DrawIndexedInstancedIndirect(RHIBuffer* argumentBuffer, uint32 argumentOffset = 0, uint32 drawCount = 1) override;
	virtual EResult DrawTexture(RHITexture* texture) override;
	virtual EResult BlitTexture(RHITexture* src, RHITexture* dst) override;
	virtual EResult CopyTexture(RHITexture* src, RHITexture* dst) override;
	virtual EResult ReadTexturePixel(RHITexture* texture, uint32 x, uint32 y, vec4& pixel) override;
	virtual EResult ReadTexturePixels(RHITexture* texture, void* dstBuffer, uint32 dstBufferSize) override;
	virtual EResult ResourceBarriers(const RHIResourceBarrier* barriers, uint32 count) override;
	virtual EResult Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ) override;
	virtual EResult ResourceBarrierUAV(RHIBuffer* buffer) override;
	virtual EResult ResourceBarrierUAV(RHITexture* texture) override;
	virtual EResult TransitionStorageBufferToShaderRead(RHIBuffer* buffer) override;
	virtual EResult TransitionStorageBufferToCopySource(RHIBuffer* buffer) override;
	virtual EResult TransitionBufferToIndirectArgument(RHIBuffer* buffer) override;
	virtual EResult CopyBufferToReadback(RHIBuffer* source, RHIBuffer* readback, uint32 size) override;

public:
	virtual uint32 GetBindlessIndex(RHITexture* texture) override;
	virtual uint32 PeekBindlessIndex(RHITexture* texture) const override;
	virtual uint32 GetBindlessIndex(RHIBuffer* buffer) override;
	virtual uint32 GetBindlessUAVIndex(RHITexture* texture, uint32 mip = 0) override;
	virtual uint32 GetBindlessSamplerIndex(RHISampler* sampler) override;
	virtual EResult SetBindlessRootConstants(const uint32* constants, uint32 count, uint32 offset = 0) override;

public:
	virtual bool SupportsTransientHeapAliasing() const override { return m_Device != VK_NULL_HANDLE; }
	virtual RHIResourceMemoryRequirements GetTextureMemoryRequirements(const RHITextureDesc& desc) const override;
	virtual RHIResourceMemoryRequirements GetBufferMemoryRequirements(uint64 sizeBytes, uint32 stride, ERHIBufferType type) const override;
	virtual RHITransientHeap* AllocateTransientHeap(const RHITransientHeapDesc& desc) override;
	virtual RHITexture* CreateAliasedTexture(RHITransientHeap* heap, uint64 heapOffset, const RHITextureDesc& desc) override;
	virtual RHIBuffer* CreateAliasedBuffer(RHITransientHeap* heap, uint64 heapOffset, uint32 size, uint32 stride, ERHIBufferType type) override;
	virtual EResult ResourceBarrierAliasing(RHIResource* beforeResource, RHIResource* afterResource) override;

public:
	virtual RHIAccelerationStructure* CreateBottomLevelAS(const RHIRaytracingGeometryDesc& desc) override;
	virtual EResult UpdateBottomLevelAS(RHIAccelerationStructure* bottomLevel, const RHIRaytracingGeometryDesc& desc) override;
	virtual EResult BuildTopLevelAS(RHIAccelerationStructure*& topLevel, const RHIRaytracingInstanceDesc* instances, uint32 instanceCount) override;
	virtual EResult BindAccelerationStructure(RHIAccelerationStructure* topLevel, uint32 slot) override;

public:
	virtual EResult SetClearColor(vec4 color) override;
	virtual EResult SetViewport(int32 x, int32 y, uint32 width, uint32 height) override;
	virtual EResult SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom) override;

public:
	virtual void* GetNativeRHI() const override { return m_Device; }
	virtual void* GetNativeGraphicsQueue() const override { return m_GraphicsQueue; }
	virtual void* GetNativeCommandList() const override { return m_ActiveCommandBuffer; }
	virtual void* GetWindowHandle() const override { return m_WindowHandle; }
	virtual void* GetCurrentCommandBuffer() const override { return m_ActiveCommandBuffer; }
	virtual bool GetVulkanImGuiInteropInfo(RHIVulkanImGuiInteropInfo& outInfo) const override;
	virtual void* GetImGuiVulkanTextureView(RHITexture* texture) const override;
	virtual void* GetImGuiVulkanDefaultSampler() const override;
	virtual EResult BeginImGuiBackbufferPass(std::span<RHITexture* const> sampledTextures, const vec4& clearColor = vec4(0.11f, 0.11f, 0.12f, 1.0f)) override;
	virtual void EndImGuiBackbufferPass() override;

public:
	virtual RHIDevice* GetRHIDevice() const override;
	virtual RHIQueue* GetQueue(ERHIQueueType type) const override;
	virtual RHICommandList* CreateCommandList(ERHIQueueType type) override;
	virtual RHIFence* CreateFence(uint64 initialValue = 0ull) override;
	virtual RHICommandList* GetPrimaryCommandList() const override;
	virtual bool SupportsAsyncCompute() const override { return m_HasDedicatedComputeQueue; }
	virtual bool SupportsEnhancedBarriers() const override { return true; }
	virtual EResult GetGpuMemoryStats(RHIGpuMemoryStats& outStats) const override;

public:
	virtual void BeginPassMetrics(const std::wstring& passName) override;
	virtual void EndPassMetrics() override;
	virtual void EndMetricsFrame(bool renderSucceeded) override;
	virtual RHIMemoryStats QueryMemoryStats() override;

public:
	VkInstance GetInstance() const { return m_Instance; }
	VkPhysicalDevice GetPhysicalDevice() const { return m_PhysicalDevice; }
	VkDevice GetDevice() const { return m_Device; }
	VkQueue GetGraphicsQueue() const { return m_GraphicsQueue; }
	VkQueue GetComputeQueue() const { return m_ComputeQueue; }
	VkQueue GetTransferQueue() const { return m_TransferQueue; }
	uint32 GetGraphicsQueueFamilyIndex() const { return m_GraphicsQueueFamilyIndex; }
	uint32 GetComputeQueueFamilyIndex() const { return m_ComputeQueueFamilyIndex; }
	uint32 GetTransferQueueFamilyIndex() const { return m_TransferQueueFamilyIndex; }
	VkPipelineCache GetPipelineCache() const { return m_PipelineCache; }
	void MarkPipelineCacheDirty() { m_PipelineCacheDirty = true; }
	VkQueryPool GetCurrentTimestampQueryPool() const
	{
		return (m_CurrentFrameSlot < MAX_FRAMES_IN_FLIGHT) ? m_Frames[m_CurrentFrameSlot].TimestampQueryPool : VK_NULL_HANDLE;
	}
	uint32 GetMaxTimestampQueries() const { return MAX_TIMESTAMP_QUERIES; }
	VkPipelineLayout GetDefaultPipelineLayout() const { return m_DefaultPipelineLayout; }
	VkPipelineLayout GetComputePipelineLayout() const { return m_ComputePipelineLayout; }
	VkPipelineLayout GetRaytracingPipelineLayout() const { return m_RaytracingPipelineLayout; }
	EResult GetOrCreatePipelineLayout(
		const std::array<uint8, MATERIAL_SRV_COUNT>& set1ArrayCounts,
		uint32 set3StorageBufferMask,
		const std::array<uint8, PASS_SRV_COUNT>& set3ArrayCounts,
		bool isCompute,
		bool hasTlas,
		VkDescriptorSetLayout& outSet1Layout,
		VkDescriptorSetLayout& outSet3Layout,
		VkPipelineLayout& outPipelineLayout);
	VkCommandBuffer GetActiveCommandBuffer() const { return m_ActiveCommandBuffer; }
	VkCommandPool GetImmediateCommandPool() const { return m_ImmediateCommandPool; }
	VkFormat GetSwapchainFormat() const { return m_SwapchainFormat; }
	uint32 GetSwapchainImageCount() const { return static_cast<uint32>(m_SwapchainTextures.size()); }
	VkSampler GetDefaultImGuiSampler() const;
	VkImageView GetTextureVkImageView(RHITexture* texture) const;
	void TransitionTextureForShaderRead(RHITexture* texture);
	bool IsFrameRecording() const { return m_FrameRecording; }
	bool IsBindlessSupported() const { return m_BindlessSupported; }
	bool IsRayQuerySupported() const { return m_RayQuerySupported; }
	bool IsSamplerAnisotropySupported() const { return m_SamplerAnisotropySupported; }
	float GetMaxSamplerAnisotropy() const { return m_MaxSamplerAnisotropy; }
	uint64 GetMinAccelerationStructureScratchAlignment() const { return m_MinASScratchAlignment; }
	const RaytracingFunctions& GetRaytracingFunctions() const { return m_RaytracingFn; }
	uint32 RegisterBindlessTexture(VulkanTexture* texture);
	void ReleaseBindlessTexture(uint32 index);
	void ReleaseBindlessBuffer(uint32 index);
	void ReleaseBindlessStorageImage(uint32 index);
	void ReleaseBindlessSampler(uint32 index);
	void DeferDestroyBuffer(VkBuffer buffer, VkDeviceMemory memory);
	void DeferDestroyImage(VkImage image, VkDeviceMemory memory, std::vector<VkImageView> views);
	void DeferDestroyPipeline(VkPipeline pipeline);
	void DeferDestroySampler(VkSampler sampler);
	void DeferDestroyShaderModule(VkShaderModule shaderModule);
	void DeferDestroyAccelerationStructure(VkAccelerationStructureKHR handle, VkBuffer buffer, VkDeviceMemory memory);
	void InvalidateTextureBinding(const RHITexture* texture);
	void InvalidateBufferBinding(const RHIBuffer* buffer);
	void InvalidateSamplerBinding(const RHISampler* sampler);
	void SuspendDynamicRenderingForComputeOrRT();
	bool FindMemoryType(uint32 typeFilter, VkMemoryPropertyFlags properties, uint32& outIndex) const;
	EResult WaitForGPU() override;

private:
	struct DeferredBufferRelease
	{
		VkBuffer Buffer = VK_NULL_HANDLE;
		VkDeviceMemory Memory = VK_NULL_HANDLE;
	};
	struct DeferredImageRelease
	{
		VkImage Image = VK_NULL_HANDLE;
		VkDeviceMemory Memory = VK_NULL_HANDLE;
		std::vector<VkImageView> Views;
	};
	struct DeferredASRelease
	{
		VkAccelerationStructureKHR Handle = VK_NULL_HANDLE;
		VkBuffer Buffer = VK_NULL_HANDLE;
		VkDeviceMemory Memory = VK_NULL_HANDLE;
	};
	struct Set3LayoutCacheEntry
	{
		VkDescriptorSetLayout Set3Layout = VK_NULL_HANDLE;
		VkPipelineLayout PipelineLayout = VK_NULL_HANDLE;
	};
	struct PassQueryRange
	{
		std::wstring passName;
		uint32 startIndex = 0u;
		uint32 endIndex = 0u;
		uint32 depth = 0u;
	};
	struct FrameSync
	{
		VkCommandPool CommandPool = VK_NULL_HANDLE;
		VkCommandBuffer CommandBuffer = VK_NULL_HANDLE;
		VkDescriptorPool DescriptorPool = VK_NULL_HANDLE;
		VkSemaphore ImageAvailable = VK_NULL_HANDLE;
		VkFence InFlightFence = VK_NULL_HANDLE;
		VkQueryPool TimestampQueryPool = VK_NULL_HANDLE;
		uint32 RecordedQueryCount = 0u;
		std::vector<PassQueryRange> CompletedPassQueries;
		std::vector<DeferredBufferRelease> DeferredBuffers;
		std::vector<DeferredImageRelease> DeferredImages;
		std::vector<VkPipeline> DeferredPipelines;
		std::vector<VkSampler> DeferredSamplers;
		std::vector<VkShaderModule> DeferredShaderModules;
		std::vector<DeferredASRelease> DeferredAS;
		std::vector<uint32> DeferredFreeBindlessTextures;
		std::vector<uint32> DeferredFreeBindlessBuffers;
		std::vector<uint32> DeferredFreeBindlessStorageImages;
		std::vector<uint32> DeferredFreeBindlessSamplers;
	};

	uint32 GetDeferredReleaseFrameSlot() const;
	VulkanTexture* GetFallbackTextureForDim(EVulkanImageDim dim) const;
	void FlushDeferredReleases(FrameSync& frame);

	EResult CreateInstance();
	EResult CreateSurface();
	EResult PickPhysicalDevice();
	EResult CreateLogicalDevice();
	EResult CreateDescriptorSetLayouts();
	void DestroyDescriptorSetLayouts();
	EResult CreateFallbackResources();
	void DestroyFallbackResources();
	EResult CreateSwapchain(uint32 width, uint32 height);
	void DestroySwapchain();
	EResult CreateFrameSyncObjects();
	void DestroyFrameSyncObjects();
	void InitializePipelineCache();
	void SavePipelineCache();
	void InitializeExplicitRHI();
	void DestroyExplicitRHI();
	EResult RecreateSwapchain(uint32 width, uint32 height);
	void InitializeCapabilities();
	void BindActiveVertexBuffers();
	void SuspendDynamicRendering();
	void ResumeDynamicRendering(bool clearDepth = false, f32 clearDepthValue = 1.0f, uint8 clearStencilValue = 0u);
	void EnsureSampledTexturesReady();
	EResult ApplyGraphicsDescriptors();
	EResult ApplyComputeDescriptors();
	void BindUnifiedBindlessSets(VkPipelineBindPoint bindPoint, VkPipelineLayout layout, bool& boundFlag);

private:
	void* m_WindowHandle = nullptr;
	VkInstance m_Instance = VK_NULL_HANDLE;
	VkDebugUtilsMessengerEXT m_DebugMessenger = VK_NULL_HANDLE;
	VkSurfaceKHR m_Surface = VK_NULL_HANDLE;
	VkPhysicalDevice m_PhysicalDevice = VK_NULL_HANDLE;
	VkDevice m_Device = VK_NULL_HANDLE;
	VkQueue m_GraphicsQueue = VK_NULL_HANDLE;
	VkQueue m_ComputeQueue = VK_NULL_HANDLE;
	VkQueue m_TransferQueue = VK_NULL_HANDLE;
	uint32 m_GraphicsQueueFamilyIndex = UINT32_MAX;
	uint32 m_ComputeQueueFamilyIndex = UINT32_MAX;
	uint32 m_TransferQueueFamilyIndex = UINT32_MAX;
	uint32 m_ComputeQueueIndex = 0u;
	uint32 m_TransferQueueIndex = 0u;
	bool m_HasDedicatedComputeQueue = false;
	bool m_HasDedicatedTransferQueue = false;
	bool m_MemoryBudgetSupported = false;
	bool m_TimelineSemaphoreSupported = false;
	bool m_TimestampQueriesSupported = false;
	f32 m_TimestampPeriodNs = 0.0f;
	VkPipelineCache m_PipelineCache = VK_NULL_HANDLE;
	bool m_PipelineCacheDirty = false;
	VulkanDevice* m_ExplicitDevice = nullptr;
	VulkanQueue* m_DirectQueue = nullptr;
	VulkanQueue* m_AsyncComputeQueue = nullptr;
	VulkanQueue* m_CopyQueue = nullptr;
	VulkanCommandList* m_PrimaryCommandList = nullptr;

	static constexpr uint32 MAX_TIMESTAMP_QUERIES = 512u;
	uint32 m_TimestampQueryCount = 0u;
	std::vector<PassQueryRange> m_ActivePassQueries;
	std::vector<uint32> m_OpenPassQueries;
	uint32 m_OpenTimestampCount = 0u;
	struct GPUTimestampResult { f32 TimeMs = 0.0f; uint64 ReadbackIndex = 0ull; };
	static constexpr uint64 TIMESTAMP_RESULT_RETENTION = 600ull;
	std::unordered_map<std::wstring, GPUTimestampResult> m_LastGPUTimestampResults;
	uint64 m_TimestampReadbackIndex = 0ull;
	uint32 m_MaxUniformBufferRange = 65536u;
	uint32 m_DynamicUboBindRange = 65536u;

	VkSwapchainKHR m_Swapchain = VK_NULL_HANDLE;
	VkFormat m_SwapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;
	VkExtent2D m_SwapchainExtent = {};
	std::vector<VulkanTexture*> m_SwapchainTextures;
	std::vector<VkSemaphore> m_RenderFinishedSemaphores;
	uint32 m_AcquiredImageIndex = 0;

	std::array<FrameSync, MAX_FRAMES_IN_FLIGHT> m_Frames{};
	uint32 m_CurrentFrameSlot = 0;
	VkCommandBuffer m_ActiveCommandBuffer = VK_NULL_HANDLE;
	VkCommandPool m_ImmediateCommandPool = VK_NULL_HANDLE;
	std::array<VkDescriptorSetLayout, DESCRIPTOR_SET_COUNT> m_DescriptorSetLayouts{};
	VkDescriptorSetLayout m_ComputeSet3Layout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_RaytracingSet3Layout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_BindlessTextureSetLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_BindlessBufferSetLayout = VK_NULL_HANDLE;
	VkDescriptorPool m_BindlessDescriptorPool = VK_NULL_HANDLE;
	VkDescriptorSet m_BindlessTextureSet = VK_NULL_HANDLE;
	VkDescriptorSet m_BindlessBufferSet = VK_NULL_HANDLE;
	VkPipelineLayout m_DefaultPipelineLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_ComputePipelineLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_RaytracingPipelineLayout = VK_NULL_HANDLE;
	std::unordered_map<uint64, VkDescriptorSetLayout> m_Set1LayoutCache;
	std::unordered_map<uint64, VkDescriptorSetLayout> m_Set3LayoutCache;
	std::unordered_map<uint64, VkPipelineLayout> m_PipelineLayoutCache;

	// 4d + Q3-B: Bindless (space4/space5 + StorageImage + Sampler + PushConstants) & RayQuery
	bool m_BindlessSupported = false;
	bool m_BindlessStorageImagesSupported = false;
	bool m_BindlessSamplersSupported = false;
	bool m_BindlessConstantsDirty = true;
	bool m_ExplicitBindlessConstants = false;
	bool m_RayQuerySupported = false;
	bool m_BufferDeviceAddressSupported = false;
	bool m_SamplerAnisotropySupported = false;
	float m_MaxSamplerAnisotropy = 1.0f;
	bool m_ShuttingDown = false;
	uint32 m_MaxBindlessTextures = 0u;
	uint32 m_MaxBindlessBuffers = 0u;
	uint32 m_MaxBindlessStorageImages = 0u;
	uint32 m_MaxBindlessSamplers = 0u;
	uint32 m_NextBindlessTextureSlot = 0u;
	uint32 m_NextBindlessBufferSlot = 0u;
	uint32 m_NextBindlessStorageImageSlot = 0u;
	uint32 m_NextBindlessSamplerSlot = 0u;
	std::vector<uint32> m_FreeBindlessTextureSlots;
	std::vector<uint32> m_FreeBindlessBufferSlots;
	std::vector<uint32> m_FreeBindlessStorageImageSlots;
	std::vector<uint32> m_FreeBindlessSamplerSlots;
	uint64 m_MinASScratchAlignment = 256u;
	RaytracingFunctions m_RaytracingFn{};

	// 미바인딩 슬롯에 채워 넣는 기본 리소스(Vulkan Validation 안전 보장)
	VulkanTexture* m_FallbackWhiteTexture = nullptr;
	VulkanTexture* m_FallbackUint2DTexture = nullptr;
	VulkanTexture* m_Fallback2DArrayTexture = nullptr;
	VulkanTexture* m_Fallback3DTexture = nullptr;
	VulkanTexture* m_FallbackCubeTexture = nullptr;
	VulkanTexture* m_FallbackStorageTexture = nullptr;
	VulkanBuffer* m_FallbackBuffer = nullptr;
	VulkanSampler* m_FallbackSampler = nullptr;
	VulkanAccelerationStructure* m_FallbackTLAS = nullptr;

	// 슬롯별 바인딩 상태 (space0~5 디스크립터 갱신용)
	std::array<uint32, MAX_CONSTANT_BUFFER_SLOTS> m_ConstantBufferSizes{};
	std::array<RHISampler*, MATERIAL_SAMPLER_COUNT> m_MaterialSamplers{};
	std::array<RHISampler*, PASS_SAMPLER_COUNT> m_PassSamplers{};
	RHIBuffer* m_BoundInstanceBuffer = nullptr;
	uint32 m_BoundInstanceOffset = 0;
	std::array<RHIBuffer*, COMPUTE_UAV_BUFFER_COUNT> m_ComputeStorageBuffers{};
	std::array<RHITexture*, COMPUTE_UAV_TEXTURE_COUNT> m_ComputeStorageTextures{};
	std::array<uint32, COMPUTE_UAV_TEXTURE_COUNT> m_ComputeStorageTextureMips{};
	RHIAccelerationStructure* m_ComputeAccelerationStructure = nullptr;
	uint32 m_ComputeAccelerationStructureSlot = UINT32_MAX;
	VkPipelineLayout m_LastBoundGraphicsLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_LastBoundComputeLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_LastBoundGraphicsSet1Layout = VK_NULL_HANDLE;
	VkDescriptorSetLayout m_LastBoundComputeSet1Layout = VK_NULL_HANDLE;
	const VulkanPipeline* m_LastGraphicsDescriptorPipeline = nullptr;
	const VulkanPipeline* m_LastComputeDescriptorPipeline = nullptr;
	bool m_BindlessGraphicsBound = false;
	bool m_BindlessComputeBound = false;
	uint32 m_DirtySetMask = 0xFu;
	uint32 m_DirtyComputeSetMask = 0xFu;
	uint32 m_DirtyOffsetMask = 0xFu;
	uint32 m_DirtyComputeOffsetMask = 0xFu;
	std::array<VkDescriptorSet, DESCRIPTOR_SET_COUNT> m_CachedGraphicsSets{};
	std::array<VkDescriptorSet, DESCRIPTOR_SET_COUNT> m_CachedComputeSets{};
	std::array<const RHIBuffer*, MAX_CONSTANT_BUFFER_SLOTS> m_CachedGraphicsCbvBufs{};
	std::array<const RHIBuffer*, MAX_CONSTANT_BUFFER_SLOTS> m_CachedComputeCbvBufs{};
	bool m_SampledTexturesDirty = true;
	VkBuffer m_LastBoundIndexBuffer = VK_NULL_HANDLE;
	VkIndexType m_LastBoundIndexType = VK_INDEX_TYPE_UINT32;

	bool m_FrameRecording = false;
	bool m_DynamicRenderingActive = false;
	bool m_DynamicRenderingSuspended = false;
	bool m_SwapchainOutOfDate = false;
	bool m_ValidationEnabled = false;
	vec4 m_ClearColor = vec4(0.0f, 0.0f, 0.0f, 1.0f);
	VkViewport m_CurrentViewport = {};
	VkRect2D m_CurrentScissor = {};
	std::vector<VulkanTexture*> m_ActivePassColorTargets;
	VulkanTexture* m_ActivePassDepthTarget = nullptr;
	uint32 m_ActivePassDepthSlice = 0u;
};

END

#endif
