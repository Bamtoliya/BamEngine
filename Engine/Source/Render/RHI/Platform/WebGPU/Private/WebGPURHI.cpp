#if defined(__EMSCRIPTEN__)

#include "WebGPURHI.h"
#include "WebGPUBuffer.h"
#include "WebGPUPipeline.h"
#include "WebGPUSampler.h"
#include "WebGPUShader.h"
#include "WebGPUTexture.h"
#include "RenderPass.h"
#include "RenderTarget.h"
#include "RenderTargetManager.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <stb_image.h>
#include <vector>

BEGIN(Engine)

namespace
{
	std::string WideToUtf8(const wchar* wide)
	{
		if (!wide) return {};
		return std::filesystem::path(wide).string();
	}

	void OnUncapturedError(WGPUDevice const*, WGPUErrorType type, WGPUStringView message, void*, void*)
	{
		std::printf("[WebGPU Error type=%d] %.*s\n",
			static_cast<int>(type),
			static_cast<int>(message.length),
			message.data ? message.data : "");
		std::fflush(stdout);
	}
}

WebGPURHI* WebGPURHI::Create(void* arg)
{
	auto* instance = new WebGPURHI();
	if (IsFailure(instance->Initialize(arg)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

EResult WebGPURHI::Initialize(void* arg)
{
	if (!arg) return EResult::InvalidArgument;
	CAST_DESC

	m_SwapChainWidth = desc->width > 0 ? desc->width : 800u;
	m_SwapChainHeight = desc->height > 0 ? desc->height : 600u;
	m_VSyncEnabled = desc->isVSync;
	m_ConstantBufferAlignment = 256u;

	if (desc->windowHandle)
	{
		const char* selector = static_cast<const char*>(desc->windowHandle);
		if (selector[0] != '\0') m_CanvasSelector = selector;
	}

	m_Instance = wgpuCreateInstance(nullptr);
	if (!m_Instance) return EResult::Fail;

	WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas = WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
	canvas.selector = { m_CanvasSelector.c_str(), m_CanvasSelector.size() };

	WGPUSurfaceDescriptor surfaceDesc = WGPU_SURFACE_DESCRIPTOR_INIT;
	surfaceDesc.nextInChain = &canvas.chain;
	m_Surface = wgpuInstanceCreateSurface(m_Instance, &surfaceDesc);
	if (!m_Surface) return EResult::Fail;

	WGPURequestAdapterCallbackInfo adapterCb = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
	adapterCb.mode = WGPUCallbackMode_AllowSpontaneous;
	adapterCb.callback = &WebGPURHI::OnAdapterReady;
	adapterCb.userdata1 = this;
	wgpuInstanceRequestAdapter(m_Instance, nullptr, adapterCb);

	return EResult::Success;
}

void WebGPURHI::SetOnDeviceReady(DeviceReadyCallback callback)
{
	m_OnDeviceReady = std::move(callback);
	if (m_OnDeviceReady)
	{
		if (m_DeviceReady) m_OnDeviceReady(true);
		else if (m_DeviceFailed) m_OnDeviceReady(false);
	}
}

void WebGPURHI::OnAdapterReady(WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView, void* userdata1, void*)
{
	auto* self = static_cast<WebGPURHI*>(userdata1);
	if (self) self->HandleAdapterReady(status, adapter);
}

void WebGPURHI::OnDeviceReady(WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView, void* userdata1, void*)
{
	auto* self = static_cast<WebGPURHI*>(userdata1);
	if (self) self->HandleDeviceReady(status, device);
}

void WebGPURHI::HandleAdapterReady(WGPURequestAdapterStatus status, WGPUAdapter adapter)
{
	if (status != WGPURequestAdapterStatus_Success || !adapter)
	{
		ENGINE_LOG_ERROR("WebGPURHI: RequestAdapter failed.");
		FailDeviceInit();
		return;
	}

	m_Adapter = adapter;
	m_SupportsTextureCompressionBC = (wgpuAdapterHasFeature(m_Adapter, WGPUFeatureName_TextureCompressionBC) != 0);
	m_SupportsFloat32Filterable = (wgpuAdapterHasFeature(m_Adapter, WGPUFeatureName_Float32Filterable) != 0);

	std::vector<WGPUFeatureName> requiredFeatures;
	if (m_SupportsTextureCompressionBC) requiredFeatures.push_back(WGPUFeatureName_TextureCompressionBC);
	if (m_SupportsFloat32Filterable) requiredFeatures.push_back(WGPUFeatureName_Float32Filterable);

	WGPULimits adapterLimits = WGPU_LIMITS_INIT;
	WGPULimits requiredLimits = WGPU_LIMITS_INIT;
	bool hasLimits = false;
	if (wgpuAdapterGetLimits(m_Adapter, &adapterLimits) == WGPUStatus_Success)
	{
		hasLimits = true;
		requiredLimits.maxBindGroups = std::min(adapterLimits.maxBindGroups, 4u);
		requiredLimits.maxSampledTexturesPerShaderStage = std::min(adapterLimits.maxSampledTexturesPerShaderStage, 32u);
		requiredLimits.maxSamplersPerShaderStage = std::min(adapterLimits.maxSamplersPerShaderStage, 16u);
		requiredLimits.maxStorageBuffersPerShaderStage = std::min(adapterLimits.maxStorageBuffersPerShaderStage, 10u);
		requiredLimits.maxStorageTexturesPerShaderStage = std::min(adapterLimits.maxStorageTexturesPerShaderStage, 8u);
		requiredLimits.maxUniformBuffersPerShaderStage = std::min(adapterLimits.maxUniformBuffersPerShaderStage, 12u);
		requiredLimits.maxColorAttachments = std::min(adapterLimits.maxColorAttachments, 8u);
		requiredLimits.maxColorAttachmentBytesPerSample = std::min(adapterLimits.maxColorAttachmentBytesPerSample, 128u);
		requiredLimits.maxComputeInvocationsPerWorkgroup = std::min(adapterLimits.maxComputeInvocationsPerWorkgroup, 256u);
	}

	WGPUDeviceDescriptor deviceDesc = WGPU_DEVICE_DESCRIPTOR_INIT;
	deviceDesc.uncapturedErrorCallbackInfo.callback = &OnUncapturedError;
	if (!requiredFeatures.empty())
	{
		deviceDesc.requiredFeatureCount = requiredFeatures.size();
		deviceDesc.requiredFeatures = requiredFeatures.data();
	}
	if (hasLimits)
	{
		deviceDesc.requiredLimits = &requiredLimits;
	}

	WGPURequestDeviceCallbackInfo deviceCb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
	deviceCb.mode = WGPUCallbackMode_AllowSpontaneous;
	deviceCb.callback = &WebGPURHI::OnDeviceReady;
	deviceCb.userdata1 = this;
	wgpuAdapterRequestDevice(m_Adapter, &deviceDesc, deviceCb);
}

void WebGPURHI::CreateFallbackResources()
{
	uint8 zeroCB[256] = {};
	m_FallbackConstantBuffer = static_cast<WebGPUBuffer*>(CreateBuffer(zeroCB, sizeof(zeroCB), 0, ERHIBufferType::Constant));
	m_FallbackStorageBuffer = static_cast<WebGPUBuffer*>(CreateBuffer(zeroCB, sizeof(zeroCB), 16, ERHIBufferType::Storage));
	m_DynamicConstantBuffers[0] = CreateBuffer(nullptr, DYNAMIC_CONSTANT_BUFFER_SIZE, 0, ERHIBufferType::Constant);
	m_DynamicVertexBuffer = static_cast<WebGPUBuffer*>(CreateBuffer(nullptr, DYNAMIC_VERTEX_BUFFER_SIZE, 4, ERHIBufferType::Vertex));
	m_DynamicInstanceRing = static_cast<WebGPUBuffer*>(CreateBuffer(nullptr, DYNAMIC_INSTANCE_RING_SIZE, 16, ERHIBufferType::Storage));

	uint32 whitePixel = 0xFFFFFFFFu;
	RHITextureDesc tex2dDesc{};
	tex2dDesc.width = 1;
	tex2dDesc.height = 1;
	tex2dDesc.format = ETextureFormat::R8G8B8A8_UNORM;
	tex2dDesc.usage = ETextureUsage::Sampler;
	tex2dDesc.data = &whitePixel;
	tex2dDesc.dataSize = sizeof(whitePixel);
	m_FallbackTexture = static_cast<WebGPUTexture*>(CreateTexture(tex2dDesc));

	RHITextureDesc tex3dDesc = tex2dDesc;
	tex3dDesc.dimension = ETextureDimension::Texture3D;
	tex3dDesc.depth = 1;
	m_FallbackTexture3D = static_cast<WebGPUTexture*>(CreateTexture(tex3dDesc));

	uint32 cubePixels[6] = { whitePixel, whitePixel, whitePixel, whitePixel, whitePixel, whitePixel };
	RHITextureDesc texCubeDesc{};
	texCubeDesc.width = 1;
	texCubeDesc.height = 1;
	texCubeDesc.arraySize = 6;
	texCubeDesc.dimension = ETextureDimension::TextureCube;
	texCubeDesc.format = ETextureFormat::R8G8B8A8_UNORM;
	texCubeDesc.usage = ETextureUsage::Sampler;
	texCubeDesc.data = cubePixels;
	texCubeDesc.dataSize = sizeof(cubePixels);
	m_FallbackTextureCube = static_cast<WebGPUTexture*>(CreateTexture(texCubeDesc));

	RHITextureDesc texArrDesc = tex2dDesc;
	texArrDesc.dimension = ETextureDimension::Texture2DArray;
	texArrDesc.arraySize = 1;
	m_FallbackTexture2DArray = static_cast<WebGPUTexture*>(CreateTexture(texArrDesc));

	uint32 zeroUint = 0u;
	RHITextureDesc texUintDesc{};
	texUintDesc.width = 1;
	texUintDesc.height = 1;
	texUintDesc.format = ETextureFormat::R32_UINT;
	texUintDesc.usage = ETextureUsage::Sampler;
	texUintDesc.data = &zeroUint;
	texUintDesc.dataSize = sizeof(zeroUint);
	m_FallbackTextureUint = static_cast<WebGPUTexture*>(CreateTexture(texUintDesc));

	RHITextureDesc texSintDesc = texUintDesc;
	texSintDesc.format = ETextureFormat::R32_INT;
	m_FallbackTextureSint = static_cast<WebGPUTexture*>(CreateTexture(texSintDesc));

	RHITextureDesc depthDesc{};
	depthDesc.width = 1;
	depthDesc.height = 1;
	depthDesc.format = ETextureFormat::D32_FLOAT;
	depthDesc.usage = ETextureUsage::DepthStencilTarget | ETextureUsage::Sampler;
	m_FallbackDepthTexture = static_cast<WebGPUTexture*>(CreateTexture(depthDesc));

	RHITextureDesc st2dDesc{};
	st2dDesc.width = 1;
	st2dDesc.height = 1;
	st2dDesc.format = ETextureFormat::R16G16B16A16_FLOAT;
	st2dDesc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
	m_FallbackStorageTexture2D = static_cast<WebGPUTexture*>(CreateTexture(st2dDesc));

	RHITextureDesc st3dDesc = st2dDesc;
	st3dDesc.dimension = ETextureDimension::Texture3D;
	st3dDesc.depth = 1;
	m_FallbackStorageTexture3D = static_cast<WebGPUTexture*>(CreateTexture(st3dDesc));

	SamplerDesc samplerDesc{};
	m_FallbackSampler = static_cast<WebGPUSampler*>(CreateSampler(samplerDesc));

	SamplerDesc nonFilterDesc{};
	nonFilterDesc.MinFilter = ESamplerFilter::Point;
	nonFilterDesc.MagFilter = ESamplerFilter::Point;
	nonFilterDesc.MipFilter = ESamplerFilter::Point;
	m_FallbackNonFilteringSampler = static_cast<WebGPUSampler*>(CreateSampler(nonFilterDesc));
}

void WebGPURHI::ReleaseFallbackResources()
{
	Safe_Release(m_FallbackNonFilteringSampler);
	Safe_Release(m_FallbackSampler);
	Safe_Release(m_FallbackStorageTexture3D);
	Safe_Release(m_FallbackStorageTexture2D);
	Safe_Release(m_FallbackDepthTexture);
	Safe_Release(m_FallbackTextureSint);
	Safe_Release(m_FallbackTextureUint);
	Safe_Release(m_FallbackTexture2DArray);
	Safe_Release(m_FallbackTextureCube);
	Safe_Release(m_FallbackTexture3D);
	Safe_Release(m_FallbackTexture);
	Safe_Release(m_DynamicInstanceRing);
	Safe_Release(m_DynamicVertexBuffer);
	Safe_Release(m_FallbackStorageBuffer);
	Safe_Release(m_FallbackConstantBuffer);
}

void WebGPURHI::HandleDeviceReady(WGPURequestDeviceStatus status, WGPUDevice device)
{
	if (status != WGPURequestDeviceStatus_Success || !device)
	{
		ENGINE_LOG_ERROR("WebGPURHI: RequestDevice failed.");
		FailDeviceInit();
		return;
	}

	m_Device = device;
	m_Queue = wgpuDeviceGetQueue(m_Device);

	WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
	if (wgpuSurfaceGetCapabilities(m_Surface, m_Adapter, &capabilities) != WGPUStatus_Success || capabilities.formatCount == 0)
	{
		wgpuSurfaceCapabilitiesFreeMembers(capabilities);
		ENGINE_LOG_ERROR("WebGPURHI: Surface capabilities unavailable.");
		FailDeviceInit();
		return;
	}

	m_NativeSwapChainFormat = capabilities.formats[0];
	m_SwapChainFormat = WebGPUTexture::FromWGPUFormat(m_NativeSwapChainFormat);
	if (m_SwapChainFormat == ETextureFormat::UNKNOWN)
	{
		m_SwapChainFormat = ETextureFormat::B8G8R8A8_UNORM;
	}
	wgpuSurfaceCapabilitiesFreeMembers(capabilities);

	WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
	config.device = m_Device;
	config.format = m_NativeSwapChainFormat;
	config.usage = WGPUTextureUsage_RenderAttachment;
	config.width = m_SwapChainWidth;
	config.height = m_SwapChainHeight;
	wgpuSurfaceConfigure(m_Surface, &config);

	WGPUBindGroupLayoutEntry entries[7] = {
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT,
		WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT
	};
	entries[0].binding = 0;
	entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
	entries[0].buffer.type = WGPUBufferBindingType_Uniform;
	entries[1].binding = 1;
	entries[1].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
	entries[1].buffer.type = WGPUBufferBindingType_Uniform;
	for (uint32 slot = 0; slot < 4u; ++slot)
	{
		entries[2 + slot].binding = 2 + slot;
		entries[2 + slot].visibility = WGPUShaderStage_Fragment;
		entries[2 + slot].texture.sampleType = WGPUTextureSampleType_Float;
		entries[2 + slot].texture.viewDimension = WGPUTextureViewDimension_2D;
	}
	entries[6].binding = 6;
	entries[6].visibility = WGPUShaderStage_Fragment;
	entries[6].sampler.type = WGPUSamplerBindingType_Filtering;

	WGPUBindGroupLayoutDescriptor bglDesc = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
	bglDesc.entryCount = 7;
	bglDesc.entries = entries;
	m_DefaultBindGroupLayout = wgpuDeviceCreateBindGroupLayout(m_Device, &bglDesc);

	WGPUPipelineLayoutDescriptor plDesc = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
	plDesc.bindGroupLayoutCount = 1;
	plDesc.bindGroupLayouts = &m_DefaultBindGroupLayout;
	m_DefaultPipelineLayout = wgpuDeviceCreatePipelineLayout(m_Device, &plDesc);

	if (!m_DefaultBindGroupLayout || !m_DefaultPipelineLayout)
	{
		FailDeviceInit();
		return;
	}

	m_SwapChainBufferCount = 1u;
	m_CurrentBackBufferIndex = 0u;

	CreateFallbackResources();

	m_BackBufferTexture = WebGPUTexture::CreateExternal(this, m_SwapChainWidth, m_SwapChainHeight, m_SwapChainFormat);
	m_BackBuffer = m_BackBufferTexture;
	if (m_BackBuffer) Safe_AddRef(m_BackBuffer);

	m_Capabilities = {};
	m_Capabilities.SupportsCompute = true;
	m_Capabilities.SupportsIndirectDraw = true;
	m_Capabilities.SupportsInstancing = true;
	m_Capabilities.SupportsDynamicVertexBuffers = true;
	m_Capabilities.SupportsStorageTextures = true;
	m_Capabilities.SupportsAdvancedDeferredPasses = true;
	m_Capabilities.SupportsDescriptorIndexing = false;
	m_Capabilities.SupportsBindlessResources = false;
	m_Capabilities.SupportsRaytracing = false;
	m_Capabilities.SupportsInlineRaytracing = false;
	m_Capabilities.MaxComputeWorkGroupInvocations = 256u;
	m_Capabilities.AdapterName = L"WebGPU";

	m_DeviceReady = true;
	if (m_OnDeviceReady) m_OnDeviceReady(true);
}

void WebGPURHI::FailDeviceInit()
{
	m_DeviceFailed = true;
	if (m_OnDeviceReady) m_OnDeviceReady(false);
}

EResult WebGPURHI::Resize(uint32 width, uint32 height)
{
	RHI::Resize(width, height);
	if (!m_DeviceReady || !m_Surface || !m_Device || width == 0 || height == 0) return EResult::Success;

	WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
	config.device = m_Device;
	config.format = m_NativeSwapChainFormat;
	config.usage = WGPUTextureUsage_RenderAttachment;
	config.width = width;
	config.height = height;
	wgpuSurfaceConfigure(m_Surface, &config);

	if (m_BackBufferTexture)
	{
		m_BackBufferTexture->ResizeExternalMetadata(width, height, m_SwapChainFormat);
	}
	return EResult::Success;
}

EResult WebGPURHI::BeginFrame()
{
	if (!m_DeviceReady || !m_Surface || !m_Device) return EResult::Fail;

	BeginMetricsFrame();
	m_DynamicBufferCursor = 0;
	m_DynamicVertexCursor = 0;
	m_DynamicInstanceCursor = 0;
	ResetDynamicVertexBindings();
	m_PendingColorClear = false;
	m_UsePerAttachmentClearColors = false;
	m_PendingDepthClear = false;
	m_CurrentDepthSlice = -1;

	WGPUSurfaceTexture surfaceTexture = WGPU_SURFACE_TEXTURE_INIT;
	wgpuSurfaceGetCurrentTexture(m_Surface, &surfaceTexture);
	if (!surfaceTexture.texture)
	{
		EndMetricsFrame(false);
		return EResult::Fail;
	}

	m_CurrentSurfaceTexture = surfaceTexture.texture;
	if (m_BackBufferTexture)
	{
		m_BackBufferTexture->UpdateExternalTexture(m_CurrentSurfaceTexture);
	}

	m_ActiveEncoder = wgpuDeviceCreateCommandEncoder(m_Device, nullptr);
	if (!m_ActiveEncoder)
	{
		wgpuTextureRelease(m_CurrentSurfaceTexture);
		m_CurrentSurfaceTexture = nullptr;
		EndMetricsFrame(false);
		return EResult::Fail;
	}
	return EResult::Success;
}

EResult WebGPURHI::EndFrame()
{
	if (!m_DeviceReady || !m_ActiveEncoder) return EResult::Fail;

	if ((m_PendingColorClear || m_PendingDepthClear) && !m_ActiveRenderPass)
	{
		(void)EnsureRenderPassOpen();
	}
	EndActiveRenderPass();

	const WGPUCommandBuffer commands = wgpuCommandEncoderFinish(m_ActiveEncoder, nullptr);
	wgpuQueueSubmit(m_Queue, 1, &commands);
	wgpuCommandBufferRelease(commands);
	wgpuCommandEncoderRelease(m_ActiveEncoder);
	m_ActiveEncoder = nullptr;

	ReleaseFrameBindGroups();

	if (m_BackBufferTexture)
	{
		m_BackBufferTexture->UpdateExternalTexture(nullptr);
	}
	if (m_CurrentSurfaceTexture)
	{
		wgpuTextureRelease(m_CurrentSurfaceTexture);
		m_CurrentSurfaceTexture = nullptr;
	}

	EndMetricsFrame(true);
	return EResult::Success;
}

RHIBuffer* WebGPURHI::CreateBuffer(void* data, uint32 size, uint32 stride, ERHIBufferType type)
{
	RHIBufferDesc desc{};
	desc.bufferType = type;
	desc.size = size;
	desc.stride = stride;
	desc.initialData = data;
	return WebGPUBuffer::Create(this, desc);
}

RHIBuffer* WebGPURHI::CreateVertexBuffer(void* data, uint32 size, uint32 stride)
{
	return CreateBuffer(data, size, stride, ERHIBufferType::Vertex);
}

RHIBuffer* WebGPURHI::CreateIndexBuffer(void* data, uint32 size, uint32 stride)
{
	return CreateBuffer(data, size, stride, ERHIBufferType::Index);
}

RHITexture* WebGPURHI::CreateTextureFromFile(const char* filename)
{
	if (!filename || filename[0] == '\0') return nullptr;
	int width = 0, height = 0, channels = 0;
	stbi_uc* pixels = stbi_load(filename, &width, &height, &channels, STBI_rgb_alpha);
	if (!pixels) return nullptr;

	RHITextureDesc desc{};
	desc.width = static_cast<uint32>(width);
	desc.height = static_cast<uint32>(height);
	desc.format = ETextureFormat::R8G8B8A8_UNORM;
	desc.usage = ETextureUsage::Sampler;
	desc.data = pixels;
	desc.dataSize = desc.width * desc.height * 4u;

	RHITexture* texture = CreateTexture(desc);
	stbi_image_free(pixels);
	return texture;
}

RHITexture* WebGPURHI::CreateTextureFromFile(const wchar* filename)
{
	const std::string utf8 = WideToUtf8(filename);
	return CreateTextureFromFile(utf8.c_str());
}

RHITexture* WebGPURHI::CreateTexture(const RHITextureDesc& desc)
{
	return WebGPUTexture::Create(this, desc);
}

RHITexture* WebGPURHI::CreateTextureFromNativeHandle(void* nativeHandle)
{
	auto* texture = WebGPUTexture::CreateExternal(this, m_SwapChainWidth, m_SwapChainHeight, m_SwapChainFormat);
	if (texture && nativeHandle)
	{
		texture->SetNativeHandle(nativeHandle);
	}
	return texture;
}

EResult WebGPURHI::UploadTextureData(RHITexture* texture, const RHITextureDesc& desc, uint32 dstX, uint32 dstY)
{
	auto* webgpuTexture = static_cast<WebGPUTexture*>(texture);
	if (!webgpuTexture) return EResult::InvalidArgument;
	return webgpuTexture->UploadData(desc, dstX, dstY);
}

RHIPipeline* WebGPURHI::CreatePipeline(const RHIPipelineDesc& desc)
{
	return WebGPUPipeline::Create(this, desc);
}

RHISampler* WebGPURHI::CreateSampler(const SamplerDesc& desc)
{
	return WebGPUSampler::Create(this, desc);
}

RHIShader* WebGPURHI::CreateShader(const RHIShaderDesc& desc)
{
	return WebGPUShader::Create(this, desc);
}

EResult WebGPURHI::BindRenderTarget(RHITexture* renderTarget, RHITexture* depthStencil)
{
	return BindRenderTargets(renderTarget ? 1u : 0u, renderTarget ? &renderTarget : nullptr, depthStencil);
}

EResult WebGPURHI::BindRenderTargets(uint32 count, RHITexture** renderTargets, RHITexture* depthStencil)
{
	EndActiveRenderPass();
	m_CurrentDepthSlice = -1;
	m_UsePerAttachmentClearColors = false;

	const uint32 newCount = std::min(count, static_cast<uint32>(MAX_RENDER_TARGET_COUNT));
	for (uint32 i = 0; i < newCount; ++i)
	{
		if (renderTargets && renderTargets[i]) Safe_AddRef(renderTargets[i]);
	}
	Safe_AddRef(depthStencil);

	for (uint32 i = 0; i < MAX_RENDER_TARGET_COUNT; ++i)
	{
		Safe_Release(m_CurrentRenderTargets[i]);
		m_CurrentRenderTargets[i] = nullptr;
	}
	m_CurrentRenderTargetCount = newCount;
	for (uint32 i = 0; i < newCount; ++i)
	{
		m_CurrentRenderTargets[i] = renderTargets ? renderTargets[i] : nullptr;
	}

	Safe_Release(m_CurrentDepthStencil);
	m_CurrentDepthStencil = depthStencil;
	return EResult::Success;
}

EResult WebGPURHI::BindDepthSlice(RHITexture* depthStencil, uint32 sliceIndex)
{
	if (IsFailure(BindRenderTargets(0u, nullptr, depthStencil))) return EResult::Fail;
	m_CurrentDepthSlice = static_cast<int32>(sliceIndex);
	return EResult::Success;
}

EResult WebGPURHI::BindTexture(RHITexture* texture, uint32 slot)
{
	return RHI::BindTexture(texture, slot);
}

EResult WebGPURHI::BindTextureSampler(RHITexture* texture, RHISampler* sampler, uint32 slot)
{
	if (slot >= MAX_TEXTURE_SLOTS) return EResult::Fail;
	if (IsFailure(RHI::BindTexture(texture, slot))) return EResult::Fail;

	if (m_SlotSamplers[slot] != sampler)
	{
		Safe_Release(m_SlotSamplers[slot]);
		m_SlotSamplers[slot] = sampler;
		Safe_AddRef(m_SlotSamplers[slot]);
	}

	if (slot < MATERIAL_SAMPLER_COUNT)
	{
		if (m_MaterialSamplers[slot] != sampler)
		{
			Safe_Release(m_MaterialSamplers[slot]);
			m_MaterialSamplers[slot] = sampler;
			Safe_AddRef(m_MaterialSamplers[slot]);
		}
	}
	else if (slot >= MAX_MATERIAL_TEXTURE_SLOTS)
	{
		if (m_PassSamplers[0] != sampler)
		{
			Safe_Release(m_PassSamplers[0]);
			m_PassSamplers[0] = sampler;
			Safe_AddRef(m_PassSamplers[0]);
		}
	}
	return EResult::Success;
}

EResult WebGPURHI::BindMaterialSampler(RHISampler* sampler, uint32 samplerRegister)
{
	if (samplerRegister >= MATERIAL_SAMPLER_COUNT) return EResult::InvalidArgument;
	if (m_MaterialSamplers[samplerRegister] == sampler) return EResult::Success;
	Safe_Release(m_MaterialSamplers[samplerRegister]);
	m_MaterialSamplers[samplerRegister] = sampler;
	Safe_AddRef(m_MaterialSamplers[samplerRegister]);
	return EResult::Success;
}

EResult WebGPURHI::BindShader(RHIShader* shader)
{
	if (m_CurrentShader == shader) return EResult::Success;
	Safe_Release(m_CurrentShader);
	m_CurrentShader = shader;
	Safe_AddRef(m_CurrentShader);
	return EResult::Success;
}

EResult WebGPURHI::BindPipeline(RHIPipeline* pipeline)
{
	m_CurrentPipeline = pipeline;
	return EResult::Success;
}

EResult WebGPURHI::BindSampler(RHISampler* sampler)
{
	if (m_CurrentSampler == sampler) return EResult::Success;
	Safe_Release(m_CurrentSampler);
	m_CurrentSampler = sampler;
	Safe_AddRef(m_CurrentSampler);
	return EResult::Success;
}

EResult WebGPURHI::BindConstantBuffer(RHIBuffer* buffer, uint32 slot)
{
	if (slot >= MAX_CONSTANT_BUFFER_SLOTS) return EResult::InvalidArgument;
	m_ConstantBufferSizes[slot] = 0;
	return RHI::BindConstantBuffer(buffer, slot);
}

EResult WebGPURHI::BindConstantBuffer(const void* data, uint32 size, uint32 slot)
{
	if (slot >= MAX_CONSTANT_BUFFER_SLOTS || !data || size == 0 || !m_Queue) return EResult::InvalidArgument;

	auto* ringBuffer = static_cast<WebGPUBuffer*>(m_DynamicConstantBuffers[0]);
	if (!ringBuffer || !ringBuffer->GetWGPUBuffer()) return EResult::Fail;

	const uint32 alignedSize = (size + (m_ConstantBufferAlignment - 1u)) & ~(m_ConstantBufferAlignment - 1u);
	if (m_DynamicBufferCursor + alignedSize > DYNAMIC_CONSTANT_BUFFER_SIZE) return EResult::OutOfMemory;

	if ((size % 4u) == 0u)
	{
		wgpuQueueWriteBuffer(m_Queue, ringBuffer->GetWGPUBuffer(), m_DynamicBufferCursor, data, size);
	}
	else
	{
		const uint32 paddedSize = (size + 3u) & ~3u;
		std::vector<uint8> padded(paddedSize, 0u);
		std::copy_n(static_cast<const uint8*>(data), size, padded.data());
		wgpuQueueWriteBuffer(m_Queue, ringBuffer->GetWGPUBuffer(), m_DynamicBufferCursor, padded.data(), paddedSize);
	}

	ConstantBufferBinding& state = m_ConstantBuffers[slot];
	if (!state.isDynamic && state.buffer)
	{
		Safe_Release(state.buffer);
	}
	state.buffer = ringBuffer;
	state.offset = m_DynamicBufferCursor;
	state.isDynamic = true;
	m_ConstantBufferSizes[slot] = alignedSize;
	m_DynamicBufferCursor += alignedSize;
	return EResult::Success;
}

EResult WebGPURHI::BindConstantRangeBuffer(void* arg, uint32 slot, uint32 offset, uint32 size)
{
	if (slot >= MAX_CONSTANT_BUFFER_SLOTS) return EResult::InvalidArgument;
	auto* buf = static_cast<RHIBuffer*>(arg);
	m_ConstantBufferSizes[slot] = size;
	return RHI::BindConstantRangeBuffer(buf, slot, offset, size);
}

EResult WebGPURHI::BindStorageBuffer(RHIBuffer* buffer, uint32 slot)
{
	return RHI::BindStorageBuffer(buffer, slot);
}

EResult WebGPURHI::BindInstanceBuffer(RHIBuffer* buffer, uint32 offset)
{
	if (!buffer) return EResult::InvalidArgument;
	m_BoundInstanceBuffer = buffer;
	m_BoundInstanceOffset = offset;
	m_BoundInstanceSize = 0;
	return EResult::Success;
}

EResult WebGPURHI::BindInstanceBuffer(const void* data, uint32 instanceCount, uint32 stride)
{
	if (!data || instanceCount == 0 || stride == 0 || !m_Queue || !m_DynamicInstanceRing) return EResult::InvalidArgument;

	const uint32 rawBytes = instanceCount * stride;
	const uint32 alignedBytes = (rawBytes + 255u) & ~255u;
	if (m_DynamicInstanceCursor + alignedBytes > DYNAMIC_INSTANCE_RING_SIZE) return EResult::OutOfMemory;

	const uint32 uploadSize = (rawBytes + 3u) & ~3u;
	if (uploadSize == rawBytes)
	{
		wgpuQueueWriteBuffer(m_Queue, m_DynamicInstanceRing->GetWGPUBuffer(), m_DynamicInstanceCursor, data, rawBytes);
	}
	else
	{
		std::vector<uint8> padded(uploadSize, 0u);
		std::copy_n(static_cast<const uint8*>(data), rawBytes, padded.data());
		wgpuQueueWriteBuffer(m_Queue, m_DynamicInstanceRing->GetWGPUBuffer(), m_DynamicInstanceCursor, padded.data(), uploadSize);
	}

	m_BoundInstanceBuffer = m_DynamicInstanceRing;
	m_BoundInstanceOffset = m_DynamicInstanceCursor;
	m_BoundInstanceSize = alignedBytes;
	m_DynamicInstanceCursor += alignedBytes;
	return EResult::Success;
}

EResult WebGPURHI::BindComputeStorageBuffer(RHIBuffer* buffer, uint32 slot)
{
	if (slot >= COMPUTE_UAV_BUFFER_COUNT) return EResult::InvalidArgument;
	m_ComputeStorageBuffers[slot] = buffer;
	return EResult::Success;
}

EResult WebGPURHI::BindComputeStorageTexture(RHITexture* texture, uint32 slot, uint32 mip)
{
	if (slot >= COMPUTE_UAV_TEXTURE_COUNT) return EResult::InvalidArgument;
	m_ComputeStorageTextures[slot] = texture;
	m_ComputeStorageTextureMips[slot] = mip;
	return EResult::Success;
}

EResult WebGPURHI::BindDynamicVertexBuffer(uint32 slot, const void* data, uint32 vertexCount, uint32 stride)
{
	if (slot >= MAX_BUFFER_SLOTS || !data || vertexCount == 0 || stride == 0 || !m_Queue || !m_DynamicVertexBuffer)
	{
		return EResult::InvalidArgument;
	}

	const uint32 rawBytes = vertexCount * stride;
	const uint32 alignedBytes = (rawBytes + 3u) & ~3u;
	if (m_DynamicVertexCursor + alignedBytes > DYNAMIC_VERTEX_BUFFER_SIZE) return EResult::OutOfMemory;

	if (alignedBytes == rawBytes)
	{
		wgpuQueueWriteBuffer(m_Queue, m_DynamicVertexBuffer->GetWGPUBuffer(), m_DynamicVertexCursor, data, rawBytes);
	}
	else
	{
		std::vector<uint8> padded(alignedBytes, 0u);
		std::copy_n(static_cast<const uint8*>(data), rawBytes, padded.data());
		wgpuQueueWriteBuffer(m_Queue, m_DynamicVertexBuffer->GetWGPUBuffer(), m_DynamicVertexCursor, padded.data(), alignedBytes);
	}

	m_DynamicVertexBindings[slot].offset = m_DynamicVertexCursor;
	m_DynamicVertexBindings[slot].size = alignedBytes;
	m_DynamicVertexBindings[slot].stride = stride;
	m_DynamicVertexBindings[slot].isActive = true;
	m_NumVertexBuffersBound = std::max(m_NumVertexBuffersBound, slot + 1u);
	m_DynamicVertexCursor += alignedBytes;
	return EResult::Success;
}

EResult WebGPURHI::BeginRenderPass(RenderPass* renderPass)
{
	if (!renderPass || !m_ActiveEncoder) return EResult::Fail;
	EndActiveRenderPass();

	std::vector<RHITexture*> colorTargets;
	RHITexture* depthTarget = nullptr;

	const uint32 requestedRtCount = renderPass->GetRenderTargetCount();
	if (requestedRtCount > MAX_RENDER_TARGET_COUNT) return EResult::InvalidArgument;

	if (requestedRtCount == 0 && renderPass->GetDepthStencilName().empty())
	{
		if (m_BackBuffer) colorTargets.push_back(m_BackBuffer);
	}
	else if (RenderTargetManager::IsCreated())
	{
		for (uint32 i = 0; i < requestedRtCount; ++i)
		{
			if (RenderTarget* rt = RenderTargetManager::Get().GetRenderTarget(renderPass->GetRenderTargetName(i)))
			{
				if (rt->GetTexture()) colorTargets.push_back(rt->GetTexture());
			}
		}
		if (!renderPass->GetDepthStencilName().empty())
		{
			if (RenderTarget* ds = RenderTargetManager::Get().GetRenderTarget(renderPass->GetDepthStencilName()))
			{
				depthTarget = ds->GetTexture();
			}
		}
	}

	if (colorTargets.empty() && !depthTarget) return EResult::Fail;

	if (IsFailure(BindRenderTargets(static_cast<uint32>(colorTargets.size()), colorTargets.empty() ? nullptr : colorTargets.data(), depthTarget)))
	{
		return EResult::Fail;
	}

	m_CurrentRenderPass = renderPass;

	const bool clearColorOp = (renderPass->GetLoadOperation() == ERenderPassLoadOperation::RPLO_Clear);
	m_PendingColorClear = clearColorOp;
	m_UsePerAttachmentClearColors = clearColorOp;
	for (uint32 i = 0; i < colorTargets.size(); ++i)
	{
		m_AttachmentClearColors[i] = renderPass->HasOverrideClearColor()
			? renderPass->GetOverrideClearColor()
			: colorTargets[i]->GetClearColor();
	}
	if (!colorTargets.empty()) m_ClearColor = m_AttachmentClearColors[0];

	if (depthTarget)
	{
		m_PendingDepthClear = (renderPass->GetStencilLoadOperation() == ERenderPassLoadOperation::RPLO_Clear);
		m_ClearDepth = depthTarget->GetClearDepth();
		m_ClearStencil = depthTarget->GetClearStencil();
	}

	const uint32 passW = !colorTargets.empty() ? colorTargets[0]->GetWidth() : depthTarget->GetWidth();
	const uint32 passH = !colorTargets.empty() ? colorTargets[0]->GetHeight() : depthTarget->GetHeight();
	SetViewport(0, 0, passW, passH);
	SetScissorRect(0, 0, 0, 0);

	// Open immediately so clear-only passes take effect even with 0 draws
	return EnsureRenderPassOpen() ? EResult::Success : EResult::Fail;
}

EResult WebGPURHI::EndRenderPass()
{
	EndActiveRenderPass();
	m_CurrentRenderPass = nullptr;
	return EResult::Success;
}

EResult WebGPURHI::ClearRenderPass()
{
	EndActiveRenderPass();
	m_PendingColorClear = true;
	m_PendingDepthClear = (m_CurrentDepthStencil != nullptr);
	return EnsureRenderPassOpen() ? EResult::Success : EResult::Fail;
}

EResult WebGPURHI::ClearRenderTarget(RHITexture*, vec4 color)
{
	EndActiveRenderPass();
	m_ClearColor = color;
	m_UsePerAttachmentClearColors = false;
	m_PendingColorClear = true;
	return EResult::Success;
}

EResult WebGPURHI::ClearDepthStencil(RHITexture*, f32 depth, uint8 stencil)
{
	EndActiveRenderPass();
	m_ClearDepth = depth;
	m_ClearStencil = stencil;
	m_PendingDepthClear = true;
	return EResult::Success;
}

EResult WebGPURHI::ClearDepthSlice(RHITexture* depthStencil, uint32 sliceIndex, f32 depth, uint8 stencil)
{
	if (IsFailure(BindDepthSlice(depthStencil, sliceIndex))) return EResult::Fail;
	m_ClearDepth = depth;
	m_ClearStencil = stencil;
	m_PendingDepthClear = true;
	return EnsureRenderPassOpen() ? EResult::Success : EResult::Fail;
}

bool WebGPURHI::IsTextureBoundAsActiveAttachment(RHITexture* tex) const
{
	if (!tex) return false;
	if (tex == m_CurrentDepthStencil) return true;
	if (m_CurrentRenderTargetCount > 0)
	{
		for (uint32 i = 0; i < m_CurrentRenderTargetCount; ++i)
		{
			if (tex == m_CurrentRenderTargets[i]) return true;
		}
	}
	else if (tex == m_BackBuffer)
	{
		return true;
	}
	return false;
}

bool WebGPURHI::EnsureRenderPassOpen()
{
	if (m_ActiveRenderPass) return true;
	if (!m_ActiveEncoder) return false;

	std::vector<WGPURenderPassColorAttachment> colorAttachments;
	if (m_CurrentRenderTargetCount > 0)
	{
		colorAttachments.reserve(m_CurrentRenderTargetCount);
		for (uint32 i = 0; i < m_CurrentRenderTargetCount; ++i)
		{
			auto* rt = static_cast<WebGPUTexture*>(m_CurrentRenderTargets[i]);
			if (!rt || !rt->GetWGPUTextureView()) return false;
			WGPURenderPassColorAttachment att = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
			att.view = rt->GetWGPUTextureView();
			att.loadOp = m_PendingColorClear ? WGPULoadOp_Clear : WGPULoadOp_Load;
			att.storeOp = WGPUStoreOp_Store;
			const vec4 cc = m_UsePerAttachmentClearColors ? m_AttachmentClearColors[i] : m_ClearColor;
			att.clearValue = { cc.r, cc.g, cc.b, cc.a };
			colorAttachments.push_back(att);
		}
	}
	else if (!m_CurrentDepthStencil)
	{
		auto* rt = static_cast<WebGPUTexture*>(m_BackBuffer);
		if (!rt || !rt->GetWGPUTextureView()) return false;
		WGPURenderPassColorAttachment att = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
		att.view = rt->GetWGPUTextureView();
		att.loadOp = m_PendingColorClear ? WGPULoadOp_Clear : WGPULoadOp_Load;
		att.storeOp = WGPUStoreOp_Store;
		att.clearValue = { m_ClearColor.r, m_ClearColor.g, m_ClearColor.b, m_ClearColor.a };
		colorAttachments.push_back(att);
	}

	WGPURenderPassDepthStencilAttachment depthAttachment = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
	auto* ds = static_cast<WebGPUTexture*>(m_CurrentDepthStencil);
	WGPUTextureView dsView = nullptr;
	if (ds)
	{
		dsView = (m_CurrentDepthSlice >= 0)
			? ds->GetSliceView(static_cast<uint32>(m_CurrentDepthSlice), 0)
			: ds->GetWGPUTextureView();
	}
	const bool hasDepth = (dsView != nullptr);
	if (hasDepth)
	{
		depthAttachment.view = dsView;
		depthAttachment.depthLoadOp = m_PendingDepthClear ? WGPULoadOp_Clear : WGPULoadOp_Load;
		depthAttachment.depthStoreOp = WGPUStoreOp_Store;
		depthAttachment.depthClearValue = m_ClearDepth;
		const ETextureFormat fmt = ds->GetFormat();
		if (fmt == ETextureFormat::D24_UNORM_S8_UINT || fmt == ETextureFormat::D32_FLOAT_S8_UINT)
		{
			depthAttachment.stencilLoadOp = m_PendingDepthClear ? WGPULoadOp_Clear : WGPULoadOp_Load;
			depthAttachment.stencilStoreOp = WGPUStoreOp_Store;
			depthAttachment.stencilClearValue = m_ClearStencil;
		}
	}

	WGPURenderPassDescriptor passDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
	passDesc.colorAttachmentCount = colorAttachments.size();
	passDesc.colorAttachments = colorAttachments.empty() ? nullptr : colorAttachments.data();
	passDesc.depthStencilAttachment = hasDepth ? &depthAttachment : nullptr;

	m_ActiveRenderPass = wgpuCommandEncoderBeginRenderPass(m_ActiveEncoder, &passDesc);
	if (!m_ActiveRenderPass) return false;

	m_PendingColorClear = false;
	m_PendingDepthClear = false;
	return true;
}

void WebGPURHI::EndActiveRenderPass()
{
	if (m_ActiveRenderPass)
	{
		wgpuRenderPassEncoderEnd(m_ActiveRenderPass);
		wgpuRenderPassEncoderRelease(m_ActiveRenderPass);
		m_ActiveRenderPass = nullptr;
	}
}

WGPUBindGroup WebGPURHI::BuildLegacyBindGroup()
{
	auto* cb0 = static_cast<WebGPUBuffer*>(m_ConstantBuffers[0].buffer ? m_ConstantBuffers[0].buffer : m_FallbackConstantBuffer);
	auto* cb1 = static_cast<WebGPUBuffer*>(m_ConstantBuffers[1].buffer ? m_ConstantBuffers[1].buffer : m_FallbackConstantBuffer);
	auto* samp0 = static_cast<WebGPUSampler*>(
		m_SlotSamplers[0] ? m_SlotSamplers[0] : (m_CurrentSampler ? m_CurrentSampler : m_FallbackSampler));

	WGPUBindGroupEntry entries[7] = {
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT,
		WGPU_BIND_GROUP_ENTRY_INIT
	};
	entries[0].binding = 0;
	entries[0].buffer = cb0->GetWGPUBuffer();
	entries[0].offset = m_ConstantBuffers[0].buffer ? m_ConstantBuffers[0].offset : 0;
	entries[0].size = (m_ConstantBuffers[0].buffer && m_ConstantBuffers[0].isDynamic && m_ConstantBufferSizes[0] > 0)
		? m_ConstantBufferSizes[0]
		: cb0->GetAlignedSize();

	entries[1].binding = 1;
	entries[1].buffer = cb1->GetWGPUBuffer();
	entries[1].offset = m_ConstantBuffers[1].buffer ? m_ConstantBuffers[1].offset : 0;
	entries[1].size = (m_ConstantBuffers[1].buffer && m_ConstantBuffers[1].isDynamic && m_ConstantBufferSizes[1] > 0)
		? m_ConstantBufferSizes[1]
		: cb1->GetAlignedSize();

	for (uint32 slot = 0; slot < 4u; ++slot)
	{
		RHITexture* boundTex = m_CurrentTextures[slot];
		if (IsTextureBoundAsActiveAttachment(boundTex)) boundTex = nullptr;
		auto* tex = static_cast<WebGPUTexture*>(boundTex ? boundTex : m_FallbackTexture);
		WGPUTextureView view = tex ? tex->GetWGPUTextureView() : nullptr;
		if (!view && m_FallbackTexture) view = m_FallbackTexture->GetWGPUTextureView();
		entries[2 + slot].binding = 2 + slot;
		entries[2 + slot].textureView = view;
	}

	entries[6].binding = 6;
	entries[6].sampler = samp0->GetWGPUSampler();

	WGPUBindGroupDescriptor bgDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
	bgDesc.layout = m_DefaultBindGroupLayout;
	bgDesc.entryCount = 7;
	bgDesc.entries = entries;
	return wgpuDeviceCreateBindGroup(m_Device, &bgDesc);
}

WGPUBindGroup WebGPURHI::BuildGroupBindGroup(const WebGPUPipeline* pipeline, uint32 group, bool isCompute)
{
	WGPUBindGroupLayout bgl = pipeline->GetBindGroupLayout(group);
	if (!bgl) return nullptr;

	const auto& bindings = pipeline->GetGroupBindings(group);
	std::vector<WGPUBindGroupEntry> entries;
	entries.reserve(bindings.size());

	auto resolveCbvSlot = [&](uint32 g, uint32 b) -> uint32
	{
		if (g == 0u) return 0u;
		if (g == 2u) return 1u;
		if (g == 3u) return (b == 1u) ? 3u : 2u;
		return (b < MAX_CONSTANT_BUFFER_SLOTS) ? b : 0u;
	};

	auto resolveFallbackTextureView = [&](EWebGPUBindingKind kind) -> WGPUTextureView
	{
		switch (kind)
		{
		case EWebGPUBindingKind::Texture3D: return m_FallbackTexture3D ? m_FallbackTexture3D->GetWGPUTextureView() : nullptr;
		case EWebGPUBindingKind::TextureCube:
		case EWebGPUBindingKind::TextureDepthCube: return m_FallbackTextureCube ? m_FallbackTextureCube->GetWGPUTextureView() : nullptr;
		case EWebGPUBindingKind::Texture2DArray: return m_FallbackTexture2DArray ? m_FallbackTexture2DArray->GetWGPUTextureView() : nullptr;
		case EWebGPUBindingKind::Texture2DUint: return m_FallbackTextureUint ? m_FallbackTextureUint->GetWGPUTextureView() : nullptr;
		case EWebGPUBindingKind::Texture2DSint: return m_FallbackTextureSint ? m_FallbackTextureSint->GetWGPUTextureView() : nullptr;
		case EWebGPUBindingKind::TextureDepth2D: return m_FallbackDepthTexture ? m_FallbackDepthTexture->GetDepthOnlyView() : nullptr;
		case EWebGPUBindingKind::StorageTexture2D: return m_FallbackStorageTexture2D ? m_FallbackStorageTexture2D->GetMipStorageView(0) : nullptr;
		case EWebGPUBindingKind::StorageTexture3D: return m_FallbackStorageTexture3D ? m_FallbackStorageTexture3D->GetMipStorageView(0) : nullptr;
		default: return m_FallbackTexture ? m_FallbackTexture->GetWGPUTextureView() : nullptr;
		}
	};

	for (const auto& b : bindings)
	{
		WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
		e.binding = b.binding;

		switch (b.kind)
		{
		case EWebGPUBindingKind::UniformBuffer:
		{
			const uint32 cbSlot = resolveCbvSlot(group, b.binding);
			const ConstantBufferBinding& cbState = m_ConstantBuffers[cbSlot];
			auto* buf = static_cast<WebGPUBuffer*>(cbState.buffer ? cbState.buffer : m_FallbackConstantBuffer);
			e.buffer = buf->GetWGPUBuffer();
			e.offset = cbState.buffer ? cbState.offset : 0;
			e.size = (cbState.buffer && m_ConstantBufferSizes[cbSlot] > 0)
				? m_ConstantBufferSizes[cbSlot]
				: buf->GetAlignedSize();
			break;
		}
		case EWebGPUBindingKind::ReadOnlyStorageBuffer:
		{
			RHIBuffer* rhiBuf = nullptr;
			uint32 offset = 0;
			uint32 size = 0;
			if (group == 2u)
			{
				rhiBuf = m_BoundInstanceBuffer;
				offset = m_BoundInstanceOffset;
				size = m_BoundInstanceSize;
			}
			else if (group == 3u && b.binding >= 16u)
			{
				const uint32 regT = b.binding - 16u;
				if (regT == 6u) rhiBuf = m_StorageBuffers[0];
				else if (regT == 8u) rhiBuf = m_StorageBuffers[1];
				else if (regT == 9u) rhiBuf = m_StorageBuffers[2];
				else if (regT < MAX_STORAGE_BUFFERS) rhiBuf = m_StorageBuffers[regT];
			}
			auto* buf = static_cast<WebGPUBuffer*>(rhiBuf ? rhiBuf : m_FallbackStorageBuffer);
			const uint64 safeOffset = (rhiBuf && offset < buf->GetAlignedSize()) ? offset : 0ull;
			e.buffer = buf->GetWGPUBuffer();
			e.offset = safeOffset;
			e.size = (rhiBuf && size > 0 && safeOffset + size <= buf->GetAlignedSize())
				? size
				: (buf->GetAlignedSize() - safeOffset);
			break;
		}
		case EWebGPUBindingKind::StorageBuffer:
		{
			RHIBuffer* rhiBuf = nullptr;
			if (group == 3u && b.binding >= 64u)
			{
				const uint32 uSlot = b.binding - 64u;
				if (uSlot < COMPUTE_UAV_BUFFER_COUNT) rhiBuf = m_ComputeStorageBuffers[uSlot];
			}
			auto* buf = static_cast<WebGPUBuffer*>(rhiBuf ? rhiBuf : m_FallbackStorageBuffer);
			e.buffer = buf->GetWGPUBuffer();
			e.offset = 0;
			e.size = buf->GetAlignedSize();
			break;
		}
		case EWebGPUBindingKind::StorageTexture2D:
		case EWebGPUBindingKind::StorageTexture3D:
		{
			WGPUTextureView view = nullptr;
			if (group == 3u && b.binding >= 66u)
			{
				const uint32 uTexSlot = b.binding - 66u;
				if (uTexSlot < COMPUTE_UAV_TEXTURE_COUNT && m_ComputeStorageTextures[uTexSlot])
				{
					auto* st = static_cast<WebGPUTexture*>(m_ComputeStorageTextures[uTexSlot]);
					const bool want3D = (b.kind == EWebGPUBindingKind::StorageTexture3D);
					const bool is3D = (st->GetDimension() == ETextureDimension::Texture3D);
					if (want3D == is3D)
					{
						view = st->GetMipStorageView(m_ComputeStorageTextureMips[uTexSlot]);
					}
				}
			}
			e.textureView = view ? view : resolveFallbackTextureView(b.kind);
			break;
		}
		case EWebGPUBindingKind::Sampler:
		case EWebGPUBindingKind::NonFilteringSampler:
		case EWebGPUBindingKind::ComparisonSampler:
		{
			RHISampler* rhiSamp = nullptr;
			if (b.binding >= 48u)
			{
				const uint32 sReg = b.binding - 48u;
				if (group == 1u && sReg < MATERIAL_SAMPLER_COUNT)
				{
					rhiSamp = m_MaterialSamplers[sReg] ? m_MaterialSamplers[sReg] : m_MaterialSamplers[0];
				}
				else if (group == 3u && sReg < PASS_SAMPLER_COUNT)
				{
					rhiSamp = m_PassSamplers[sReg] ? m_PassSamplers[sReg] : m_PassSamplers[0];
				}
			}
			if (!rhiSamp) rhiSamp = m_CurrentSampler;
			WebGPUSampler* samp = static_cast<WebGPUSampler*>(rhiSamp);
			if (!samp || b.kind == EWebGPUBindingKind::NonFilteringSampler)
			{
				samp = (b.kind == EWebGPUBindingKind::NonFilteringSampler) ? m_FallbackNonFilteringSampler : m_FallbackSampler;
			}
			e.sampler = samp->GetWGPUSampler();
			break;
		}
		default:
		{
			// Sampled texture (Texture2D, Texture2DUnfilterable, Texture3D, TextureCube, Texture2DArray, Depth, Uint, Sint)
			RHITexture* rhiTex = nullptr;
			if (b.binding >= 16u)
			{
				const uint32 tReg = b.binding - 16u;
				const uint32 texSlot = (group == 3u) ? (MAX_MATERIAL_TEXTURE_SLOTS + tReg) : tReg;
				if (texSlot < MAX_TEXTURE_SLOTS) rhiTex = m_CurrentTextures[texSlot];
			}
			if (!isCompute && IsTextureBoundAsActiveAttachment(rhiTex))
			{
				rhiTex = nullptr;
			}

			WGPUTextureView view = nullptr;
			if (auto* tex = static_cast<WebGPUTexture*>(rhiTex))
			{
				const ETextureDimension dim = tex->GetDimension();
				bool dimMatches = true;
				if (b.kind == EWebGPUBindingKind::Texture3D) dimMatches = (dim == ETextureDimension::Texture3D);
				else if (b.kind == EWebGPUBindingKind::TextureCube || b.kind == EWebGPUBindingKind::TextureDepthCube) dimMatches = (dim == ETextureDimension::TextureCube);
				else if (b.kind == EWebGPUBindingKind::Texture2DArray) dimMatches = (dim == ETextureDimension::Texture2DArray);
				else dimMatches = (dim == ETextureDimension::Texture2D);

				if (dimMatches)
				{
					if (WebGPUTexture::IsDepthFormat(tex->GetFormat()))
					{
						view = tex->GetDepthOnlyView();
					}
					else
					{
						view = tex->GetWGPUTextureView();
					}
				}
			}
			e.textureView = view ? view : resolveFallbackTextureView(b.kind);
			break;
		}
		}

		entries.push_back(e);
	}

	WGPUBindGroupDescriptor bgDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
	bgDesc.layout = bgl;
	bgDesc.entryCount = entries.size();
	bgDesc.entries = entries.empty() ? nullptr : entries.data();
	return wgpuDeviceCreateBindGroup(m_Device, &bgDesc);
}

bool WebGPURHI::PrepareDrawState()
{
	if (!EnsureRenderPassOpen()) return false;

	auto* pipeline = static_cast<WebGPUPipeline*>(m_CurrentPipeline);
	if (!pipeline || !pipeline->GetRenderPipeline()) return false;

	wgpuRenderPassEncoderSetPipeline(m_ActiveRenderPass, pipeline->GetRenderPipeline());

	if (pipeline->UsesLegacySingleGroupLayout())
	{
		const WGPUBindGroup bindGroup = BuildLegacyBindGroup();
		if (!bindGroup) return false;
		wgpuRenderPassEncoderSetBindGroup(m_ActiveRenderPass, 0, bindGroup, 0, nullptr);
		m_FrameBindGroups.push_back(bindGroup);
	}
	else
	{
		const uint32 groupCount = pipeline->GetBindGroupCount();
		for (uint32 g = 0; g < groupCount; ++g)
		{
			const WGPUBindGroup bg = BuildGroupBindGroup(pipeline, g, false);
			if (!bg) return false;
			wgpuRenderPassEncoderSetBindGroup(m_ActiveRenderPass, g, bg, 0, nullptr);
			m_FrameBindGroups.push_back(bg);
		}
	}

	for (uint32 i = 0; i < m_NumVertexBuffersBound; ++i)
	{
		if (m_DynamicVertexBindings[i].isActive && m_DynamicVertexBuffer && m_DynamicVertexBuffer->GetWGPUBuffer())
		{
			wgpuRenderPassEncoderSetVertexBuffer(
				m_ActiveRenderPass, i, m_DynamicVertexBuffer->GetWGPUBuffer(),
				m_DynamicVertexBindings[i].offset, m_DynamicVertexBindings[i].size);
		}
		else
		{
			auto* vb = static_cast<WebGPUBuffer*>(m_VertexBuffers[i]);
			if (vb && vb->GetWGPUBuffer())
			{
				wgpuRenderPassEncoderSetVertexBuffer(m_ActiveRenderPass, i, vb->GetWGPUBuffer(), 0, vb->GetAlignedSize());
			}
		}
	}

	if (m_HasViewport)
	{
		wgpuRenderPassEncoderSetViewport(
			m_ActiveRenderPass, static_cast<float>(m_ViewportX), static_cast<float>(m_ViewportY),
			static_cast<float>(m_ViewportWidth), static_cast<float>(m_ViewportHeight), 0.0f, 1.0f);
	}
	if (m_HasScissor)
	{
		wgpuRenderPassEncoderSetScissorRect(
			m_ActiveRenderPass, m_ScissorLeft, m_ScissorTop,
			m_ScissorRight - m_ScissorLeft, m_ScissorBottom - m_ScissorTop);
	}

	return true;
}

EResult WebGPURHI::Draw(uint32 count)
{
	if (!PrepareDrawState()) return EResult::Fail;
	wgpuRenderPassEncoderDraw(m_ActiveRenderPass, count, 1, 0, 0);
	RecordDraw(count);
	return EResult::Success;
}

EResult WebGPURHI::DrawIndexed(uint32 count)
{
	if (!PrepareDrawState()) return EResult::Fail;
	auto* ib = static_cast<WebGPUBuffer*>(m_IndexBuffer);
	if (!ib || !ib->GetWGPUBuffer()) return EResult::Fail;

	const WGPUIndexFormat indexFormat = (ib->GetStride() == 2u) ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32;
	wgpuRenderPassEncoderSetIndexBuffer(m_ActiveRenderPass, ib->GetWGPUBuffer(), indexFormat, 0, ib->GetAlignedSize());
	wgpuRenderPassEncoderDrawIndexed(m_ActiveRenderPass, count, 1, 0, 0, 0);
	RecordIndexedDraw(count);
	return EResult::Success;
}

EResult WebGPURHI::DrawInstanced(uint32 vertexCountPerInstance, uint32 instanceCount, uint32 startVertexLocation, uint32 startInstanceLocation)
{
	if (!PrepareDrawState()) return EResult::Fail;
	wgpuRenderPassEncoderDraw(m_ActiveRenderPass, vertexCountPerInstance, instanceCount, startVertexLocation, startInstanceLocation);
	RecordDraw(vertexCountPerInstance * instanceCount);
	return EResult::Success;
}

EResult WebGPURHI::DrawIndexedInstanced(uint32 indexCountPerInstance, uint32 instanceCount, uint32 startIndexLocation, int32 baseVertexLocation, uint32 startInstanceLocation)
{
	if (!PrepareDrawState()) return EResult::Fail;
	auto* ib = static_cast<WebGPUBuffer*>(m_IndexBuffer);
	if (!ib || !ib->GetWGPUBuffer()) return EResult::Fail;

	const WGPUIndexFormat indexFormat = (ib->GetStride() == 2u) ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32;
	wgpuRenderPassEncoderSetIndexBuffer(m_ActiveRenderPass, ib->GetWGPUBuffer(), indexFormat, 0, ib->GetAlignedSize());
	wgpuRenderPassEncoderDrawIndexed(m_ActiveRenderPass, indexCountPerInstance, instanceCount, startIndexLocation, baseVertexLocation, startInstanceLocation);
	RecordIndexedDraw(indexCountPerInstance * instanceCount);
	return EResult::Success;
}

EResult WebGPURHI::DrawIndexedInstancedIndirect(RHIBuffer* argumentBuffer, uint32 argumentOffset, uint32 drawCount)
{
	if (!argumentBuffer || drawCount == 0) return EResult::InvalidArgument;
	if (!PrepareDrawState()) return EResult::Fail;
	auto* ib = static_cast<WebGPUBuffer*>(m_IndexBuffer);
	auto* argBuf = static_cast<WebGPUBuffer*>(argumentBuffer);
	if (!ib || !ib->GetWGPUBuffer() || !argBuf || !argBuf->GetWGPUBuffer()) return EResult::Fail;

	const WGPUIndexFormat indexFormat = (ib->GetStride() == 2u) ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32;
	wgpuRenderPassEncoderSetIndexBuffer(m_ActiveRenderPass, ib->GetWGPUBuffer(), indexFormat, 0, ib->GetAlignedSize());
	for (uint32 i = 0; i < drawCount; ++i)
	{
		wgpuRenderPassEncoderDrawIndexedIndirect(m_ActiveRenderPass, argBuf->GetWGPUBuffer(), argumentOffset + i * 20u);
	}
	return EResult::Success;
}

EResult WebGPURHI::DrawTexture(RHITexture*)
{
	return EResult::NotImplemented;
}

EResult WebGPURHI::CopyTexture(RHITexture* src, RHITexture* dst)
{
	if (!src || !dst || !m_ActiveEncoder) return EResult::InvalidArgument;
	auto* srcTex = static_cast<WebGPUTexture*>(src);
	auto* dstTex = static_cast<WebGPUTexture*>(dst);
	if (!srcTex->GetWGPUTexture() || !dstTex->GetWGPUTexture()) return EResult::Fail;

	EndActiveRenderPass();

	WGPUTexelCopyTextureInfo srcInfo = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	srcInfo.texture = srcTex->GetWGPUTexture();
	srcInfo.mipLevel = 0;
	srcInfo.origin = { 0, 0, 0 };
	srcInfo.aspect = WGPUTextureAspect_All;

	WGPUTexelCopyTextureInfo dstInfo = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	dstInfo.texture = dstTex->GetWGPUTexture();
	dstInfo.mipLevel = 0;
	dstInfo.origin = { 0, 0, 0 };
	dstInfo.aspect = WGPUTextureAspect_All;

	WGPUExtent3D copySize = {
		std::min(srcTex->GetWidth(), dstTex->GetWidth()),
		std::min(srcTex->GetHeight(), dstTex->GetHeight()),
		1u
	};
	wgpuCommandEncoderCopyTextureToTexture(m_ActiveEncoder, &srcInfo, &dstInfo, &copySize);
	return EResult::Success;
}

EResult WebGPURHI::BlitTexture(RHITexture* src, RHITexture* dst)
{
	return CopyTexture(src, dst);
}

EResult WebGPURHI::Dispatch(uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ)
{
	if (!m_ActiveEncoder || threadGroupCountX == 0 || threadGroupCountY == 0 || threadGroupCountZ == 0)
	{
		return EResult::InvalidArgument;
	}
	auto* pipeline = static_cast<WebGPUPipeline*>(m_CurrentPipeline);
	if (!pipeline || !pipeline->GetComputePipeline()) return EResult::Fail;

	EndActiveRenderPass();

	WGPUComputePassEncoder computePass = wgpuCommandEncoderBeginComputePass(m_ActiveEncoder, nullptr);
	if (!computePass) return EResult::Fail;

	wgpuComputePassEncoderSetPipeline(computePass, pipeline->GetComputePipeline());
	const uint32 groupCount = pipeline->GetBindGroupCount();
	bool ok = true;
	for (uint32 g = 0; g < groupCount; ++g)
	{
		const WGPUBindGroup bg = BuildGroupBindGroup(pipeline, g, true);
		if (!bg)
		{
			ok = false;
			break;
		}
		wgpuComputePassEncoderSetBindGroup(computePass, g, bg, 0, nullptr);
		m_FrameBindGroups.push_back(bg);
	}

	if (ok)
	{
		wgpuComputePassEncoderDispatchWorkgroups(computePass, threadGroupCountX, threadGroupCountY, threadGroupCountZ);
	}
	wgpuComputePassEncoderEnd(computePass);
	wgpuComputePassEncoderRelease(computePass);

	// One-shot storage texture bindings match D3D12/Vulkan contract
	for (uint32 i = 0; i < COMPUTE_UAV_TEXTURE_COUNT; ++i)
	{
		m_ComputeStorageTextures[i] = nullptr;
		m_ComputeStorageTextureMips[i] = 0;
	}

	return ok ? EResult::Success : EResult::Fail;
}

EResult WebGPURHI::ResourceBarriers(const RHIResourceBarrier*, uint32)
{
	EndActiveRenderPass();
	return EResult::Success;
}

EResult WebGPURHI::ResourceBarrierUAV(RHIBuffer*)
{
	EndActiveRenderPass();
	return EResult::Success;
}

EResult WebGPURHI::ResourceBarrierUAV(RHITexture*)
{
	EndActiveRenderPass();
	return EResult::Success;
}

EResult WebGPURHI::TransitionStorageBufferToShaderRead(RHIBuffer*)
{
	EndActiveRenderPass();
	return EResult::Success;
}

EResult WebGPURHI::TransitionBufferToIndirectArgument(RHIBuffer*)
{
	EndActiveRenderPass();
	return EResult::Success;
}

EResult WebGPURHI::TransitionStorageBufferToCopySource(RHIBuffer*)
{
	EndActiveRenderPass();
	return EResult::Success;
}

EResult WebGPURHI::SetClearColor(vec4 color)
{
	m_ClearColor = color;
	return EResult::Success;
}

EResult WebGPURHI::SetViewport(int32 x, int32 y, uint32 width, uint32 height)
{
	m_HasViewport = true;
	m_ViewportX = x;
	m_ViewportY = y;
	m_ViewportWidth = width;
	m_ViewportHeight = height;
	return EResult::Success;
}

EResult WebGPURHI::SetScissorRect(uint32 left, uint32 top, uint32 right, uint32 bottom)
{
	m_HasScissor = (right > left && bottom > top);
	m_ScissorLeft = left;
	m_ScissorTop = top;
	m_ScissorRight = right;
	m_ScissorBottom = bottom;
	return EResult::Success;
}

void WebGPURHI::ReleaseFrameBindGroups()
{
	for (WGPUBindGroup bg : m_FrameBindGroups)
	{
		if (bg) wgpuBindGroupRelease(bg);
	}
	m_FrameBindGroups.clear();
}

void WebGPURHI::Free()
{
	EndActiveRenderPass();
	if (m_ActiveEncoder)
	{
		wgpuCommandEncoderRelease(m_ActiveEncoder);
		m_ActiveEncoder = nullptr;
	}
	ReleaseFrameBindGroups();

	if (m_CurrentSurfaceTexture)
	{
		wgpuTextureRelease(m_CurrentSurfaceTexture);
		m_CurrentSurfaceTexture = nullptr;
	}

	for (auto*& sampler : m_SlotSamplers) Safe_Release(sampler);
	for (auto*& sampler : m_MaterialSamplers) Safe_Release(sampler);
	for (auto*& sampler : m_PassSamplers) Safe_Release(sampler);
	Safe_Release(m_CurrentSampler);
	ReleaseFallbackResources();
	Safe_Release(m_BackBufferTexture);

	RHI::Free();

	if (m_DefaultPipelineLayout)
	{
		wgpuPipelineLayoutRelease(m_DefaultPipelineLayout);
		m_DefaultPipelineLayout = nullptr;
	}
	if (m_DefaultBindGroupLayout)
	{
		wgpuBindGroupLayoutRelease(m_DefaultBindGroupLayout);
		m_DefaultBindGroupLayout = nullptr;
	}
	if (m_Queue)
	{
		wgpuQueueRelease(m_Queue);
		m_Queue = nullptr;
	}
	if (m_Device)
	{
		wgpuDeviceRelease(m_Device);
		m_Device = nullptr;
	}
	if (m_Adapter)
	{
		wgpuAdapterRelease(m_Adapter);
		m_Adapter = nullptr;
	}
	if (m_Surface)
	{
		wgpuSurfaceRelease(m_Surface);
		m_Surface = nullptr;
	}
	if (m_Instance)
	{
		wgpuInstanceRelease(m_Instance);
		m_Instance = nullptr;
	}
}

END

#endif
