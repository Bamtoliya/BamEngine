#if defined(__EMSCRIPTEN__)

#include "WebGPUTexture.h"
#include "WebGPURHI.h"
#include <algorithm>

BEGIN(Engine)

namespace
{
	uint32 GetBytesPerPixel(ETextureFormat format)
	{
		switch (format)
		{
		case ETextureFormat::A8_UNORM:
		case ETextureFormat::R8_UNORM:
		case ETextureFormat::R8_SNORM:
		case ETextureFormat::R8_UINT:
		case ETextureFormat::R8_INT:
			return 1u;
		case ETextureFormat::R8G8_UNORM:
		case ETextureFormat::R8G8_SNORM:
		case ETextureFormat::R16_FLOAT:
		case ETextureFormat::R16_UNORM:
			return 2u;
		case ETextureFormat::R16G16B16A16_FLOAT:
		case ETextureFormat::R16G16B16A16_UNORM:
			return 8u;
		case ETextureFormat::R32G32B32A32_FLOAT:
		case ETextureFormat::R32G32B32A32_UINT:
		case ETextureFormat::R32G32B32A32_INT:
			return 16u;
		default:
			return 4u;
		}
	}

	WGPUTextureDimension ToWGPUDimension(ETextureDimension dimension)
	{
		switch (dimension)
		{
		case ETextureDimension::Texture1D:
			return WGPUTextureDimension_1D;
		case ETextureDimension::Texture3D:
			return WGPUTextureDimension_3D;
		default:
			return WGPUTextureDimension_2D;
		}
	}

	WGPUTextureUsage ToWGPUTextureUsage(ETextureUsage usage)
	{
		WGPUTextureUsage result = WGPUTextureUsage_CopyDst;
		if ((usage & ETextureUsage::Sampler) != ETextureUsage::None) result |= WGPUTextureUsage_TextureBinding;
		if ((usage & ETextureUsage::RenderTarget) != ETextureUsage::None) result |= WGPUTextureUsage_RenderAttachment;
		if ((usage & ETextureUsage::DepthStencilTarget) != ETextureUsage::None) result |= WGPUTextureUsage_RenderAttachment;
		if ((usage & ETextureUsage::ComputeReadWrite) != ETextureUsage::None) result |= WGPUTextureUsage_StorageBinding;
		return result;
	}
}

WGPUTextureFormat WebGPUTexture::ToWGPUFormat(ETextureFormat format)
{
	switch (format)
	{
	case ETextureFormat::R8_UNORM: return WGPUTextureFormat_R8Unorm;
	case ETextureFormat::R8G8_UNORM: return WGPUTextureFormat_RG8Unorm;
	case ETextureFormat::R8G8B8A8_UNORM: return WGPUTextureFormat_RGBA8Unorm;
	case ETextureFormat::R8G8B8A8_UNORM_SRGB: return WGPUTextureFormat_RGBA8UnormSrgb;
	case ETextureFormat::B8G8R8A8_UNORM: return WGPUTextureFormat_BGRA8Unorm;
	case ETextureFormat::B8G8R8A8_UNORM_SRGB: return WGPUTextureFormat_BGRA8UnormSrgb;
	case ETextureFormat::R16G16B16A16_FLOAT: return WGPUTextureFormat_RGBA16Float;
	case ETextureFormat::R32_FLOAT: return WGPUTextureFormat_R32Float;
	case ETextureFormat::R32G32_FLOAT: return WGPUTextureFormat_RG32Float;
	case ETextureFormat::R32G32B32A32_FLOAT: return WGPUTextureFormat_RGBA32Float;
	case ETextureFormat::D16_UNORM: return WGPUTextureFormat_Depth16Unorm;
	case ETextureFormat::D32_FLOAT: return WGPUTextureFormat_Depth32Float;
	case ETextureFormat::D24_UNORM_S8_UINT: return WGPUTextureFormat_Depth24PlusStencil8;
	case ETextureFormat::D32_FLOAT_S8_UINT: return WGPUTextureFormat_Depth32FloatStencil8;
	default: return WGPUTextureFormat_Undefined;
	}
}

ETextureFormat WebGPUTexture::FromWGPUFormat(WGPUTextureFormat format)
{
	switch (format)
	{
	case WGPUTextureFormat_R8Unorm: return ETextureFormat::R8_UNORM;
	case WGPUTextureFormat_RG8Unorm: return ETextureFormat::R8G8_UNORM;
	case WGPUTextureFormat_RGBA8Unorm: return ETextureFormat::R8G8B8A8_UNORM;
	case WGPUTextureFormat_RGBA8UnormSrgb: return ETextureFormat::R8G8B8A8_UNORM_SRGB;
	case WGPUTextureFormat_BGRA8Unorm: return ETextureFormat::B8G8R8A8_UNORM;
	case WGPUTextureFormat_BGRA8UnormSrgb: return ETextureFormat::B8G8R8A8_UNORM_SRGB;
	case WGPUTextureFormat_RGBA16Float: return ETextureFormat::R16G16B16A16_FLOAT;
	case WGPUTextureFormat_R32Float: return ETextureFormat::R32_FLOAT;
	case WGPUTextureFormat_RG32Float: return ETextureFormat::R32G32_FLOAT;
	case WGPUTextureFormat_RGBA32Float: return ETextureFormat::R32G32B32A32_FLOAT;
	case WGPUTextureFormat_Depth16Unorm: return ETextureFormat::D16_UNORM;
	case WGPUTextureFormat_Depth32Float: return ETextureFormat::D32_FLOAT;
	case WGPUTextureFormat_Depth24PlusStencil8: return ETextureFormat::D24_UNORM_S8_UINT;
	case WGPUTextureFormat_Depth32FloatStencil8: return ETextureFormat::D32_FLOAT_S8_UINT;
	default: return ETextureFormat::UNKNOWN;
	}
}

WebGPUTexture* WebGPUTexture::Create(RHI* rhi, const RHITextureDesc& desc)
{
	auto* instance = new WebGPUTexture(rhi);
	if (IsFailure(instance->Initialize(desc)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

WebGPUTexture* WebGPUTexture::CreateExternal(RHI* rhi, uint32 width, uint32 height, ETextureFormat format)
{
	auto* instance = new WebGPUTexture(rhi);
	if (IsFailure(instance->InitializeExternal(width, height, format)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

EResult WebGPUTexture::Initialize(const RHITextureDesc& desc)
{
	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetDevice()) return EResult::Fail;

	ApplyCommonTextureDesc(desc);
	m_ClearColor = desc.clearColor;
	m_ClearDepth = desc.clearDepth;
	m_ClearStencil = desc.clearStencil;
	m_IsExternal = false;

	m_NativeFormat = ToWGPUFormat(desc.format);
	if (m_NativeFormat == WGPUTextureFormat_Undefined) return EResult::InvalidArgument;

	WGPUTextureDescriptor textureDesc = WGPU_TEXTURE_DESCRIPTOR_INIT;
	textureDesc.usage = ToWGPUTextureUsage(desc.usage);
	textureDesc.dimension = ToWGPUDimension(desc.dimension);
	textureDesc.size = { std::max(1u, desc.width), std::max(1u, desc.height), std::max(1u, desc.depth) };
	textureDesc.format = m_NativeFormat;
	textureDesc.mipLevelCount = std::max(1u, desc.mipLevels);
	textureDesc.sampleCount = static_cast<uint32>(desc.sampleCount);

	m_Texture = wgpuDeviceCreateTexture(webgpuRHI->GetDevice(), &textureDesc);
	if (!m_Texture) return EResult::Fail;

	m_TextureView = wgpuTextureCreateView(m_Texture, nullptr);
	if (!m_TextureView) return EResult::Fail;

	if (desc.data)
	{
		return UploadData(desc, 0, 0);
	}
	return EResult::Success;
}

EResult WebGPUTexture::InitializeExternal(uint32 width, uint32 height, ETextureFormat format)
{
	m_Width = width;
	m_Height = height;
	m_Depth = 1;
	m_MipLevels = 1;
	m_ArraySize = 1;
	m_Format = format;
	m_NativeFormat = ToWGPUFormat(format);
	m_Usage = ETextureUsage::RenderTarget;
	m_IsExternal = true;
	return EResult::Success;
}

void WebGPUTexture::UpdateExternalTexture(WGPUTexture texture)
{
	ReleaseView();
	m_Texture = texture;
	if (m_Texture)
	{
		m_TextureView = wgpuTextureCreateView(m_Texture, nullptr);
	}
}

void WebGPUTexture::ResizeExternalMetadata(uint32 width, uint32 height, ETextureFormat format)
{
	m_Width = width;
	m_Height = height;
	m_Format = format;
	m_NativeFormat = ToWGPUFormat(format);
}

EResult WebGPUTexture::UploadData(const RHITextureDesc& desc, uint32 dstX, uint32 dstY)
{
	if (!m_Texture || !desc.data) return EResult::InvalidArgument;
	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetQueue()) return EResult::Fail;

	const uint32 width = std::max(1u, desc.width);
	const uint32 height = std::max(1u, desc.height);
	const uint32 bpp = GetBytesPerPixel(desc.format);
	const uint32 bytesPerRow = width * bpp;
	const uint32 dataSize = desc.dataSize > 0 ? desc.dataSize : bytesPerRow * height;

	WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	dst.texture = m_Texture;
	dst.mipLevel = 0;
	dst.origin = { dstX, dstY, 0 };
	dst.aspect = WGPUTextureAspect_All;

	WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
	layout.offset = 0;
	layout.bytesPerRow = bytesPerRow;
	layout.rowsPerImage = height;

	WGPUExtent3D extent = { width, height, 1 };
	wgpuQueueWriteTexture(webgpuRHI->GetQueue(), &dst, desc.data, dataSize, &layout, &extent);
	return EResult::Success;
}

void WebGPUTexture::ReleaseView()
{
	if (m_TextureView)
	{
		wgpuTextureViewRelease(m_TextureView);
		m_TextureView = nullptr;
	}
}

void WebGPUTexture::Free()
{
	ReleaseView();
	if (m_Texture && !m_IsExternal)
	{
		wgpuTextureDestroy(m_Texture);
		wgpuTextureRelease(m_Texture);
	}
	m_Texture = nullptr;
	RHIResource::Free();
}

END

#endif
