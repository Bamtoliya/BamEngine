#pragma once

#if !defined(__EMSCRIPTEN__)

#include "RHI.h"
#include "VulkanTypes.h"
#include <array>
#include <vector>

BEGIN(Engine)

class VulkanBuffer;
class VulkanSampler;
class VulkanTexture;

class ENGINE_API VulkanRHI final : public RHI
{
public:
	static constexpr uint32 MAX_FRAMES_IN_FLIGHT = 2;
	static constexpr uint32 DESCRIPTOR_SET_COUNT = 4;
	static constexpr uint32 MATERIAL_SRV_COUNT = 16;
	static constexpr uint32 MATERIAL_SAMPLER_COUNT = 8;
	static constexpr uint32 PASS_SRV_COUNT = MAX_PASS_TEXTURE_SLOTS;
	static constexpr uint32 PASS_SAMPLER_COUNT = 8;
	static constexpr uint32 COMPUTE_UAV_BUFFER_COUNT = 2;
	static constexpr uint32 COMPUTE_UAV_TEXTURE_COUNT = 4;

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

public:
	virtual EResult Draw(uint32 count) override;
	virtual EResult DrawIndexed(uint32 count) override;
	virtual EResult DrawInstanced(uint32 vertexCountPerInstance, uint32 instanceCount, uint32 startVertexLocation = 0, uint32 startInstanceLocation = 0) override;
	virtual EResult DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount, uint32 startIndexLocation = 0, int32 baseVertexLocation = 0, uint32 startInstanceLocation = 0) override;
	virtual EResult DrawTexture(RHITexture* texture) override;
	virtual EResult ReadTexturePixel(RHITexture* texture, uint32 x, uint32 y, vec4& pixel) override;
	virtual EResult ResourceBarriers(const RHIResourceBarrier* barriers, uint32 count) override;
	virtual EResult Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ) override;
	virtual EResult ResourceBarrierUAV(RHIBuffer* buffer) override;
	virtual EResult ResourceBarrierUAV(RHITexture* texture) override;
	virtual EResult TransitionStorageBufferToShaderRead(RHIBuffer* buffer) override;
	virtual EResult TransitionStorageBufferToCopySource(RHIBuffer* buffer) override;
	virtual EResult TransitionBufferToIndirectArgument(RHIBuffer* buffer) override;
	virtual EResult CopyBufferToReadback(RHIBuffer* source, RHIBuffer* readback, uint32 size) override;

public:
	virtual EResult SetClearColor(vec4 color) override;
	virtual EResult SetViewport(int32 x, int32 y, uint32 width, uint32 height) override;
	virtual EResult SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom) override;

public:
	virtual void* GetNativeRHI() const override { return m_Device; }
	virtual void* GetNativeCommandList() const override { return m_ActiveCommandBuffer; }
	virtual void* GetWindowHandle() const override { return m_WindowHandle; }
	virtual void* GetCurrentCommandBuffer() const override { return m_ActiveCommandBuffer; }

public:
	VkInstance GetInstance() const { return m_Instance; }
	VkPhysicalDevice GetPhysicalDevice() const { return m_PhysicalDevice; }
	VkDevice GetDevice() const { return m_Device; }
	VkQueue GetGraphicsQueue() const { return m_GraphicsQueue; }
	uint32 GetGraphicsQueueFamilyIndex() const { return m_GraphicsQueueFamilyIndex; }
	VkPipelineLayout GetDefaultPipelineLayout() const { return m_DefaultPipelineLayout; }
	VkPipelineLayout GetComputePipelineLayout() const { return m_ComputePipelineLayout; }
	bool FindMemoryType(uint32 typeFilter, VkMemoryPropertyFlags properties, uint32& outIndex) const;
	EResult WaitForGPU();

private:
	struct FrameSync
	{
		VkCommandPool CommandPool = VK_NULL_HANDLE;
		VkCommandBuffer CommandBuffer = VK_NULL_HANDLE;
		VkDescriptorPool DescriptorPool = VK_NULL_HANDLE;
		VkSemaphore ImageAvailable = VK_NULL_HANDLE;
		VkFence InFlightFence = VK_NULL_HANDLE;
	};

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
	EResult RecreateSwapchain(uint32 width, uint32 height);
	void InitializeCapabilities();
	void BindActiveVertexBuffers();
	void SuspendDynamicRendering();
	void ResumeDynamicRendering();
	void EnsureSampledTexturesReady();
	EResult ApplyGraphicsDescriptors();
	EResult ApplyComputeDescriptors();

private:
	void* m_WindowHandle = nullptr;
	VkInstance m_Instance = VK_NULL_HANDLE;
	VkDebugUtilsMessengerEXT m_DebugMessenger = VK_NULL_HANDLE;
	VkSurfaceKHR m_Surface = VK_NULL_HANDLE;
	VkPhysicalDevice m_PhysicalDevice = VK_NULL_HANDLE;
	VkDevice m_Device = VK_NULL_HANDLE;
	VkQueue m_GraphicsQueue = VK_NULL_HANDLE;
	uint32 m_GraphicsQueueFamilyIndex = UINT32_MAX;
	uint32 m_MaxUniformBufferRange = 65536u;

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
	VkPipelineLayout m_DefaultPipelineLayout = VK_NULL_HANDLE;
	VkPipelineLayout m_ComputePipelineLayout = VK_NULL_HANDLE;

	// 미바인딩 슬롯에 채워 넣는 기본 리소스(Vulkan Validation 안전 보장)
	VulkanTexture* m_FallbackWhiteTexture = nullptr;
	VulkanTexture* m_FallbackStorageTexture = nullptr;
	VulkanBuffer* m_FallbackBuffer = nullptr;
	VulkanSampler* m_FallbackSampler = nullptr;

	// 슬롯별 바인딩 상태 (space0~3 디스크립터 갱신용)
	std::array<uint32, MAX_CONSTANT_BUFFER_SLOTS> m_ConstantBufferSizes{};
	std::array<RHISampler*, MATERIAL_SAMPLER_COUNT> m_MaterialSamplers{};
	std::array<RHISampler*, PASS_SAMPLER_COUNT> m_PassSamplers{};
	RHIBuffer* m_BoundInstanceBuffer = nullptr;
	uint32 m_BoundInstanceOffset = 0;
	std::array<RHIBuffer*, COMPUTE_UAV_BUFFER_COUNT> m_ComputeStorageBuffers{};
	std::array<RHITexture*, COMPUTE_UAV_TEXTURE_COUNT> m_ComputeStorageTextures{};
	std::array<uint32, COMPUTE_UAV_TEXTURE_COUNT> m_ComputeStorageTextureMips{};
	uint32 m_DirtySetMask = 0xFu;
	uint32 m_DirtyComputeSetMask = 0xFu;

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
};

END

#endif
