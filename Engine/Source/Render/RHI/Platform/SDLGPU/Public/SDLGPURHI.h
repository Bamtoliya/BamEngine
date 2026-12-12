#pragma once

#include "RHI.h"
#include "SDLGPUTypes.h"

enum class EGraphicsBackend : Engine::uint8
{
	Unknown = 0,
	DirectX12,
	Vulkan,
	Metal
};

struct SDLGPURHIDesc : public RHIDesc
{
	EGraphicsBackend backendType = EGraphicsBackend::Unknown;
};

BEGIN(Engine)
class ENGINE_API SDLGPURHI final : public RHI
{
#pragma region Constructor&Destructor
private:
	using DESC = SDLGPURHIDesc;
	SDLGPURHI() {}
	virtual ~SDLGPURHI() = default;
	virtual EResult Initialize(void* arg = nullptr) override;
public:
	static RHI* Create(void* arg = nullptr);
	virtual void Free() override;
#pragma endregion

	virtual EResult Resize(uint32 width, uint32 height) override;
public:
	virtual EResult BeginFrame() override;
	virtual EResult EndFrame() override;

#pragma region Presentation
public:
	bool SupportsVSync(bool enabled) const override;
	EResult SetVSync(bool enabled) override;
#pragma endregion


#pragma region Create Resources
public:
	virtual RHIBuffer* CreateBuffer(void* data, uint32 size, uint32 stride, ERHIBufferType type) override;
	virtual RHIBuffer* CreateVertexBuffer(void* data, uint32 size, uint32 stride) override;
	virtual RHIBuffer* CreateIndexBuffer(void* data, uint32 size, uint32 stride) override;
public:
	virtual RHITexture* CreateTextureFromFile(const char* filename) override;
	virtual RHITexture* CreateTextureFromFile(const wchar* filename) override;
	virtual RHITexture* CreateTexture(const RHITextureDesc& desc) override;
	virtual RHITexture* CreateTextureFromNativeHandle(void* nativeHandle) override;
public:
	virtual RHIPipeline* CreatePipeline(const RHIPipelineDesc& desc) override;
public:
	virtual RHISampler* CreateSampler(const SamplerDesc& desc) override;
public:
	virtual RHIShader* CreateShader(const RHIShaderDesc& desc) override;
public:
	EResult UploadTextureData(SDL_GPUTexture* texture, void* data, uint32 dataSize, uint32 width, uint32 height, uint32 depthOrArraySize = 1, uint32 mipLevels = 1);
	EResult UploadBufferData(SDL_GPUBuffer* buffer, void* data, uint32 size);
	EResult UploadBufferRange(SDL_GPUBuffer* buffer, const void* data, uint32 size, uint32 offset, SDL_GPUFence*& outFence);
#pragma endregion

#pragma region Bind Resources
public:
	virtual EResult BindRenderTarget(RHITexture* renderTarget, RHITexture* depthStencil)  override;
	virtual EResult BindTextureSampler(RHITexture* texture, RHISampler* sampler, uint32 slot) override;
	virtual EResult BindRenderTargets(uint32 count, RHITexture** renderTargets, RHITexture* depthStencil) override;
	
public:
	virtual EResult BindShader(RHIShader* shader) override;
public:
	virtual EResult BindPipeline(RHIPipeline* pipeline) override;
public:
	virtual EResult BindSampler(RHISampler* sampler) override { return EResult::NotImplemented; }
	virtual EResult BindConstantRangeBuffer(void* arg, uint32 slot, uint32 offset, uint32 size) override;
#pragma endregion


#pragma region RenderPass
	virtual EResult BeginRenderPass(class RenderPass* renderPass) override;
	virtual EResult EndRenderPass() override;
	virtual EResult ClearRenderPass() override;
#pragma endregion


#pragma region Clear Resources
public:
	
	virtual EResult ClearRenderTarget(RHITexture* renderTarget, vec4 color) override;
	virtual EResult ClearDepthStencil(RHITexture* depthStencil, f32 depth, uint8 stencil) override;
	
#pragma endregion

#pragma region Draw
	virtual EResult Draw(uint32 count) override;
	virtual EResult DrawIndexed(uint32 count) override;
	virtual EResult DrawInstanced(uint32 vertexCountPerInstance, uint32 instanceCount, uint32 startVertexLocation = 0, uint32 startInstanceLocation = 0) override { return EResult::NotImplemented; }
	virtual EResult DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount, uint32 startIndexLocation = 0, int32 baseVertexLocation = 0, uint32 startInstanceLocation = 0) override { return EResult::NotImplemented; }
	virtual EResult DrawTexture(RHITexture* texture) override;
	virtual EResult BlitTexture(class RHITexture* src, class RHITexture* dst) override;
	virtual EResult CopyTexture(class RHITexture* src, class RHITexture* dst) override;
	virtual EResult ReadTexturePixel(RHITexture* texture, uint32 x, uint32 y, vec4& pixel) override;
#pragma endregion

#pragma region Setter
	virtual EResult SetClearColor(vec4 color) override;
	virtual EResult SetViewport(int32 x, int32 y, uint32 width, uint32 height) override;
	EResult SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom) override;
#pragma endregion

#pragma region Getter
	virtual void* GetNativeRHI() const override { return m_Device; }
	virtual void* GetWindowHandle() const override { return m_Window; }
	virtual void* GetCurrentCommandBuffer() const override { return m_CurrentCommandBuffer; }
#pragma endregion

private:
	EResult BindDrawBuffers();

#pragma region Variables
private:
	SDL_Window* m_Window = { nullptr };
	SDL_GPUDevice* m_Device = { nullptr };
	SDL_GPUCommandBuffer* m_CurrentCommandBuffer = { nullptr };
	SDL_GPURenderPass* m_CurrentRenderPass = { nullptr };
private:
	mat4 m_WorldMatrix = glm::identity<mat4>();
	vec4 m_MaterialColor = vec4(1.0f);
	vec4 m_ClearColor = vec4(0.1f, 0.1f, 0.1f, 1.0f);
#pragma endregion
};
END
