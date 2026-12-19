#pragma once

#if defined(__EMSCRIPTEN__)

#include "RHI.h"
#include <array>
#include <functional>
#include <string>
#include <vector>
#include <webgpu/webgpu.h>

BEGIN(Engine)

class WebGPUBuffer;
class WebGPUPipeline;
class WebGPUSampler;
class WebGPUShader;
class WebGPUTexture;

class ENGINE_API WebGPURHI final : public RHI
{
public:
	using DeviceReadyCallback = std::function<void(bool)>;
	static constexpr uint32 MATERIAL_SAMPLER_COUNT = 8u;
	static constexpr uint32 PASS_SAMPLER_COUNT = 8u;
	static constexpr uint32 COMPUTE_UAV_BUFFER_COUNT = 2u;
	static constexpr uint32 COMPUTE_UAV_TEXTURE_COUNT = 4u;
	static constexpr uint32 DYNAMIC_VERTEX_BUFFER_SIZE = 1024u * 1024u * 4u;   // 4MB
	static constexpr uint32 DYNAMIC_INSTANCE_RING_SIZE = 1024u * 1024u * 16u; // 16MB

private:
	WebGPURHI() = default;
	virtual ~WebGPURHI() = default;
	virtual EResult Initialize(void* arg) override;

public:
	static WebGPURHI* Create(void* arg);
	virtual void Free() override;

public:
	void SetOnDeviceReady(DeviceReadyCallback callback);
	bool IsDeviceReady() const { return m_DeviceReady; }
	bool HasDeviceFailed() const { return m_DeviceFailed; }
	bool SupportsTextureCompressionBC() const { return m_SupportsTextureCompressionBC; }
	bool SupportsFloat32Filterable() const { return m_SupportsFloat32Filterable; }

	WGPUInstance GetInstance() const { return m_Instance; }
	WGPUSurface GetSurface() const { return m_Surface; }
	WGPUAdapter GetAdapter() const { return m_Adapter; }
	WGPUDevice GetDevice() const { return m_Device; }
	using RHI::GetQueue;
	WGPUQueue GetQueue() const { return m_Queue; }
	WGPUBindGroupLayout GetDefaultBindGroupLayout() const { return m_DefaultBindGroupLayout; }
	WGPUPipelineLayout GetDefaultPipelineLayout() const { return m_DefaultPipelineLayout; }
	ETextureFormat GetSwapChainFormat() const { return m_SwapChainFormat; }
	WGPUTextureFormat GetNativeSwapChainFormat() const { return m_NativeSwapChainFormat; }

public:
	virtual EResult Resize(uint32 width, uint32 height) override;
	virtual EResult BeginFrame() override;
	virtual EResult EndFrame() override;

public:
	virtual RHIBuffer* CreateBuffer(void* data, uint32 size, uint32 stride, ERHIBufferType type) override;
	virtual RHIBuffer* CreateVertexBuffer(void* data, uint32 size, uint32 stride) override;
	virtual RHIBuffer* CreateIndexBuffer(void* data, uint32 size, uint32 stride) override;

	virtual RHITexture* CreateTextureFromFile(const char* filename) override;
	virtual RHITexture* CreateTextureFromFile(const wchar* filename) override;
	virtual RHITexture* CreateTexture(const RHITextureDesc& desc) override;
	virtual RHITexture* CreateTextureFromNativeHandle(void* nativeHandle) override;
	virtual EResult UploadTextureData(RHITexture* texture, const RHITextureDesc& desc, uint32 dstX = 0, uint32 dstY = 0) override;

	virtual RHIPipeline* CreatePipeline(const RHIPipelineDesc& desc) override;
	virtual RHISampler* CreateSampler(const SamplerDesc& desc) override;
	virtual RHIShader* CreateShader(const RHIShaderDesc& desc) override;

public:
	virtual EResult BindRenderTarget(RHITexture* renderTarget, RHITexture* depthStencil) override;
	virtual EResult BindRenderTargets(uint32 count, RHITexture** renderTargets, RHITexture* depthStencil) override;
	virtual EResult BindDepthSlice(RHITexture* depthStencil, uint32 sliceIndex) override;
	virtual EResult BindTexture(RHITexture* texture, uint32 slot) override;
	virtual EResult BindTextureSampler(RHITexture* texture, RHISampler* sampler, uint32 slot) override;
	virtual EResult BindShader(RHIShader* shader) override;
	virtual EResult BindPipeline(RHIPipeline* pipeline) override;
	virtual EResult BindSampler(RHISampler* sampler) override;
	virtual EResult BindMaterialSampler(RHISampler* sampler, uint32 samplerRegister) override;
	virtual EResult BindConstantBuffer(RHIBuffer* buffer, uint32 slot) override;
	virtual EResult BindConstantBuffer(const void* data, uint32 size, uint32 slot) override;
	virtual EResult BindConstantRangeBuffer(void* arg, uint32 slot, uint32 offset, uint32 size) override;
	virtual EResult BindStorageBuffer(RHIBuffer* buffer, uint32 slot) override;
	virtual EResult BindInstanceBuffer(RHIBuffer* buffer, uint32 offset) override;
	virtual EResult BindInstanceBuffer(const void* data, uint32 instanceCount, uint32 stride) override;
	virtual EResult BindComputeStorageBuffer(RHIBuffer* buffer, uint32 slot = 0) override;
	virtual EResult BindComputeStorageTexture(RHITexture* texture, uint32 slot, uint32 mip = 0) override;
	virtual EResult BindDynamicVertexBuffer(uint32 slot, const void* data, uint32 vertexCount, uint32 stride) override;

	virtual EResult BeginRenderPass(RenderPass* renderPass) override;
	virtual EResult EndRenderPass() override;
	virtual EResult ClearRenderPass() override;
	virtual EResult ClearRenderTarget(RHITexture* renderTarget, vec4 color) override;
	virtual EResult ClearDepthStencil(RHITexture* depthStencil, f32 depth, uint8 stencil) override;
	virtual EResult ClearDepthSlice(RHITexture* depthStencil, uint32 sliceIndex, f32 depth, uint8 stencil) override;

	virtual EResult Draw(uint32 count) override;
	virtual EResult DrawIndexed(uint32 count) override;
	virtual EResult DrawInstanced(uint32 vertexCountPerInstance, uint32 instanceCount, uint32 startVertexLocation = 0, uint32 startInstanceLocation = 0) override;
	virtual EResult DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount, uint32 startIndexLocation = 0, int32 baseVertexLocation = 0, uint32 startInstanceLocation = 0) override;
	virtual EResult DrawIndexedInstancedIndirect(RHIBuffer* argumentBuffer, uint32 argumentOffset, uint32 drawCount = 1) override;
	virtual EResult DrawTexture(RHITexture* texture) override;
	virtual EResult BlitTexture(RHITexture* src, RHITexture* dst) override;
	virtual EResult CopyTexture(RHITexture* src, RHITexture* dst) override;

	virtual EResult ResourceBarriers(const RHIResourceBarrier* barriers, uint32 count) override;
	virtual EResult Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ) override;
	virtual EResult ResourceBarrierUAV(RHIBuffer* buffer) override;
	virtual EResult ResourceBarrierUAV(RHITexture* texture) override;
	virtual EResult TransitionStorageBufferToShaderRead(RHIBuffer* buffer) override;
	virtual EResult TransitionBufferToIndirectArgument(RHIBuffer* buffer) override;
	virtual EResult TransitionStorageBufferToCopySource(RHIBuffer* buffer) override;

public:
	virtual EResult SetClearColor(vec4 color) override;
	virtual EResult SetViewport(int32 x, int32 y, uint32 width, uint32 height) override;
	virtual EResult SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom) override;
	virtual void* GetNativeRHI() const override { return m_Device; }
	virtual void* GetWindowHandle() const override { return const_cast<char*>(m_CanvasSelector.c_str()); }

private:
	static void OnAdapterReady(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void* userdata1, void* userdata2);
	static void OnDeviceReady(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void* userdata1, void* userdata2);
	void HandleAdapterReady(WGPURequestAdapterStatus status, WGPUAdapter adapter);
	void HandleDeviceReady(WGPURequestDeviceStatus status, WGPUDevice device);
	void FailDeviceInit();

	bool EnsureRenderPassOpen();
	void EndActiveRenderPass();
	bool PrepareDrawState();
	WGPUBindGroup BuildLegacyBindGroup();
	WGPUBindGroup BuildGroupBindGroup(const WebGPUPipeline* pipeline, uint32 group, bool isCompute);
	bool IsTextureBoundAsActiveAttachment(RHITexture* tex) const;
	void ReleaseFrameBindGroups();
	void CreateFallbackResources();
	void ReleaseFallbackResources();

private:
	std::string m_CanvasSelector = "#canvas";
	WGPUInstance m_Instance = nullptr;
	WGPUSurface m_Surface = nullptr;
	WGPUAdapter m_Adapter = nullptr;
	WGPUDevice m_Device = nullptr;
	WGPUQueue m_Queue = nullptr;

	WGPUBindGroupLayout m_DefaultBindGroupLayout = nullptr;
	WGPUPipelineLayout m_DefaultPipelineLayout = nullptr;

	ETextureFormat m_SwapChainFormat = ETextureFormat::B8G8R8A8_UNORM;
	WGPUTextureFormat m_NativeSwapChainFormat = WGPUTextureFormat_BGRA8Unorm;
	WebGPUTexture* m_BackBufferTexture = nullptr;

	WebGPUBuffer* m_FallbackConstantBuffer = nullptr;
	WebGPUBuffer* m_FallbackStorageBuffer = nullptr;
	WebGPUBuffer* m_DynamicVertexBuffer = nullptr;
	uint32 m_DynamicVertexCursor = 0;
	WebGPUBuffer* m_DynamicInstanceRing = nullptr;
	uint32 m_DynamicInstanceCursor = 0;

	WebGPUTexture* m_FallbackTexture = nullptr;
	WebGPUTexture* m_FallbackTexture3D = nullptr;
	WebGPUTexture* m_FallbackTextureCube = nullptr;
	WebGPUTexture* m_FallbackTexture2DArray = nullptr;
	WebGPUTexture* m_FallbackTextureUint = nullptr;
	WebGPUTexture* m_FallbackTextureSint = nullptr;
	WebGPUTexture* m_FallbackDepthTexture = nullptr;
	WebGPUTexture* m_FallbackStorageTexture2D = nullptr;
	WebGPUTexture* m_FallbackStorageTexture3D = nullptr;

	WebGPUSampler* m_FallbackSampler = nullptr;
	WebGPUSampler* m_FallbackNonFilteringSampler = nullptr;
	RHISampler* m_CurrentSampler = nullptr;
	RHISampler* m_SlotSamplers[MAX_TEXTURE_SLOTS] = { nullptr };
	RHISampler* m_MaterialSamplers[MATERIAL_SAMPLER_COUNT] = { nullptr };
	RHISampler* m_PassSamplers[PASS_SAMPLER_COUNT] = { nullptr };
	uint32 m_ConstantBufferSizes[MAX_CONSTANT_BUFFER_SLOTS] = { 0 };

	RHIBuffer* m_BoundInstanceBuffer = nullptr;
	uint32 m_BoundInstanceOffset = 0;
	uint32 m_BoundInstanceSize = 0;

	RHIBuffer* m_ComputeStorageBuffers[COMPUTE_UAV_BUFFER_COUNT] = { nullptr };
	RHITexture* m_ComputeStorageTextures[COMPUTE_UAV_TEXTURE_COUNT] = { nullptr };
	uint32 m_ComputeStorageTextureMips[COMPUTE_UAV_TEXTURE_COUNT] = { 0 };

	WGPUCommandEncoder m_ActiveEncoder = nullptr;
	WGPURenderPassEncoder m_ActiveRenderPass = nullptr;
	WGPUTexture m_CurrentSurfaceTexture = nullptr;
	std::vector<WGPUBindGroup> m_FrameBindGroups;

	bool m_PendingColorClear = false;
	vec4 m_ClearColor = { 0.0f, 0.0f, 0.0f, 1.0f };
	std::array<vec4, MAX_RENDER_TARGET_COUNT> m_AttachmentClearColors = {};
	bool m_UsePerAttachmentClearColors = false;
	bool m_PendingDepthClear = false;
	f32 m_ClearDepth = 1.0f;
	uint8 m_ClearStencil = 0;
	int32 m_CurrentDepthSlice = -1;

	bool m_HasViewport = false;
	int32 m_ViewportX = 0;
	int32 m_ViewportY = 0;
	uint32 m_ViewportWidth = 0;
	uint32 m_ViewportHeight = 0;

	bool m_HasScissor = false;
	uint32 m_ScissorLeft = 0;
	uint32 m_ScissorTop = 0;
	uint32 m_ScissorRight = 0;
	uint32 m_ScissorBottom = 0;

	bool m_DeviceReady = false;
	bool m_DeviceFailed = false;
	bool m_SupportsTextureCompressionBC = false;
	bool m_SupportsFloat32Filterable = false;
	DeviceReadyCallback m_OnDeviceReady;
};

END

#endif
