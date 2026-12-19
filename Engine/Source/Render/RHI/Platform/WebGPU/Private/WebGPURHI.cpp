#if defined(__EMSCRIPTEN__)

#include "WebGPURHI.h"
#include "WebGPUBuffer.h"
#include "WebGPUPipeline.h"
#include "WebGPUSampler.h"
#include "WebGPUShader.h"
#include "WebGPUTexture.h"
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

	WGPUDeviceDescriptor deviceDesc = WGPU_DEVICE_DESCRIPTOR_INIT;
	deviceDesc.uncapturedErrorCallbackInfo.callback = &OnUncapturedError;
	WGPUFeatureName requiredFeatures[1] = { WGPUFeatureName_TextureCompressionBC };
	if (m_SupportsTextureCompressionBC)
	{
		deviceDesc.requiredFeatureCount = 1;
		deviceDesc.requiredFeatures = requiredFeatures;
	}

	WGPURequestDeviceCallbackInfo deviceCb = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
	deviceCb.mode = WGPUCallbackMode_AllowSpontaneous;
	deviceCb.callback = &WebGPURHI::OnDeviceReady;
	deviceCb.userdata1 = this;
	wgpuAdapterRequestDevice(m_Adapter, &deviceDesc, deviceCb);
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

	uint8 zeroCB[256] = {};
	m_FallbackConstantBuffer = static_cast<WebGPUBuffer*>(CreateBuffer(zeroCB, sizeof(zeroCB), 0, ERHIBufferType::Constant));
	m_DynamicConstantBuffers[0] = CreateBuffer(nullptr, DYNAMIC_CONSTANT_BUFFER_SIZE, 0, ERHIBufferType::Constant);

	uint32 whitePixel = 0xFFFFFFFFu;
	RHITextureDesc texDesc{};
	texDesc.width = 1;
	texDesc.height = 1;
	texDesc.format = ETextureFormat::R8G8B8A8_UNORM;
	texDesc.usage = ETextureUsage::Sampler;
	texDesc.data = &whitePixel;
	texDesc.dataSize = sizeof(whitePixel);
	m_FallbackTexture = static_cast<WebGPUTexture*>(CreateTexture(texDesc));

	SamplerDesc samplerDesc{};
	m_FallbackSampler = static_cast<WebGPUSampler*>(CreateSampler(samplerDesc));

	m_BackBufferTexture = WebGPUTexture::CreateExternal(this, m_SwapChainWidth, m_SwapChainHeight, m_SwapChainFormat);
	m_BackBuffer = m_BackBufferTexture;
	if (m_BackBuffer) Safe_AddRef(m_BackBuffer);

	m_Capabilities = {};
	m_Capabilities.SupportsInstancing = true;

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
	m_PendingColorClear = false;
	m_PendingDepthClear = false;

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

EResult WebGPURHI::ClearRenderTarget(RHITexture*, vec4 color)
{
	EndActiveRenderPass();
	m_ClearColor = color;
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
			att.clearValue = { m_ClearColor.r, m_ClearColor.g, m_ClearColor.b, m_ClearColor.a };
			colorAttachments.push_back(att);
		}
	}
	else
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
	const bool hasDepth = (ds && ds->GetWGPUTextureView() != nullptr);
	if (hasDepth)
	{
		depthAttachment.view = ds->GetWGPUTextureView();
		depthAttachment.depthLoadOp = m_PendingDepthClear ? WGPULoadOp_Clear : WGPULoadOp_Load;
		depthAttachment.depthStoreOp = WGPUStoreOp_Store;
		depthAttachment.depthClearValue = m_ClearDepth;
	}

	WGPURenderPassDescriptor passDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
	passDesc.colorAttachmentCount = colorAttachments.size();
	passDesc.colorAttachments = colorAttachments.data();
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

bool WebGPURHI::PrepareDrawState()
{
	if (!EnsureRenderPassOpen()) return false;

	auto* pipeline = static_cast<WebGPUPipeline*>(m_CurrentPipeline);
	if (!pipeline || !pipeline->GetRenderPipeline()) return false;

	wgpuRenderPassEncoderSetPipeline(m_ActiveRenderPass, pipeline->GetRenderPipeline());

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
		if (boundTex)
		{
			if (boundTex == m_CurrentDepthStencil)
			{
				boundTex = nullptr;
			}
			else if (m_CurrentRenderTargetCount > 0)
			{
				for (uint32 rtIdx = 0; rtIdx < m_CurrentRenderTargetCount; ++rtIdx)
				{
					if (boundTex == m_CurrentRenderTargets[rtIdx])
					{
						boundTex = nullptr;
						break;
					}
				}
			}
			else if (boundTex == m_BackBuffer)
			{
				boundTex = nullptr;
			}
		}

		auto* tex = static_cast<WebGPUTexture*>(boundTex ? boundTex : m_FallbackTexture);
		WGPUTextureView view = tex ? tex->GetWGPUTextureView() : nullptr;
		if (!view && m_FallbackTexture)
		{
			view = m_FallbackTexture->GetWGPUTextureView();
		}
		entries[2 + slot].binding = 2 + slot;
		entries[2 + slot].textureView = view;
	}

	entries[6].binding = 6;
	entries[6].sampler = samp0->GetWGPUSampler();

	WGPUBindGroupDescriptor bgDesc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
	bgDesc.layout = m_DefaultBindGroupLayout;
	bgDesc.entryCount = 7;
	bgDesc.entries = entries;

	const WGPUBindGroup bindGroup = wgpuDeviceCreateBindGroup(m_Device, &bgDesc);
	if (!bindGroup) return false;
	wgpuRenderPassEncoderSetBindGroup(m_ActiveRenderPass, 0, bindGroup, 0, nullptr);
	m_FrameBindGroups.push_back(bindGroup);

	for (uint32 i = 0; i < m_NumVertexBuffersBound; ++i)
	{
		auto* vb = static_cast<WebGPUBuffer*>(m_VertexBuffers[i]);
		if (vb && vb->GetWGPUBuffer())
		{
			wgpuRenderPassEncoderSetVertexBuffer(m_ActiveRenderPass, i, vb->GetWGPUBuffer(), 0, vb->GetAlignedSize());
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

EResult WebGPURHI::DrawTexture(RHITexture*)
{
	return EResult::NotImplemented;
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

	for (auto*& sampler : m_SlotSamplers)
	{
		Safe_Release(sampler);
	}
	Safe_Release(m_CurrentSampler);
	Safe_Release(m_FallbackSampler);
	Safe_Release(m_FallbackTexture);
	Safe_Release(m_FallbackConstantBuffer);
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
