#if defined(__EMSCRIPTEN__)

#include "WebGPUTexture.h"
#include "WebGPURHI.h"
#include <algorithm>

BEGIN(Engine)

namespace
{
	bool IsBlockCompressedFormat(ETextureFormat format, uint32& outBlockBytes)
	{
		switch (format)
		{
		case ETextureFormat::BC1_RGBA_UNORM:
		case ETextureFormat::BC1_RGBA_UNORM_SRGB:
		case ETextureFormat::BC4_R_UNORM:
			outBlockBytes = 8u;
			return true;
		case ETextureFormat::BC2_RGBA_UNORM:
		case ETextureFormat::BC2_RGBA_UNORM_SRGB:
		case ETextureFormat::BC3_RGBA_UNORM:
		case ETextureFormat::BC3_RGBA_UNORM_SRGB:
		case ETextureFormat::BC5_RG_UNORM:
		case ETextureFormat::BC6H_RGB_UFLOAT:
		case ETextureFormat::BC6H_RGB_FLOAT:
		case ETextureFormat::BC7_RGBA_UNORM:
		case ETextureFormat::BC7_RGBA_UNORM_SRGB:
			outBlockBytes = 16u;
			return true;
		default:
			outBlockBytes = 0u;
			return false;
		}
	}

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
		case ETextureFormat::R8G8_UINT:
		case ETextureFormat::R8G8_INT:
		case ETextureFormat::R16_FLOAT:
		case ETextureFormat::R16_UNORM:
		case ETextureFormat::R16_SNORM:
		case ETextureFormat::R16_UINT:
		case ETextureFormat::R16_INT:
		case ETextureFormat::D16_UNORM:
			return 2u;
		case ETextureFormat::R16G16_FLOAT:
		case ETextureFormat::R16G16_UNORM:
		case ETextureFormat::R16G16_SNORM:
		case ETextureFormat::R16G16_UINT:
		case ETextureFormat::R16G16_INT:
		case ETextureFormat::R11G11B10_UFLOAT:
		case ETextureFormat::R10G10B10A2_UNORM:
		case ETextureFormat::R32_FLOAT:
		case ETextureFormat::R32_UINT:
		case ETextureFormat::R32_INT:
		case ETextureFormat::D32_FLOAT:
		case ETextureFormat::D24_UNORM_S8_UINT:
			return 4u;
		case ETextureFormat::R16G16B16A16_FLOAT:
		case ETextureFormat::R16G16B16A16_UNORM:
		case ETextureFormat::R16G16B16A16_SNORM:
		case ETextureFormat::R16G16B16A16_UINT:
		case ETextureFormat::R16G16B16A16_INT:
		case ETextureFormat::R32G32_FLOAT:
		case ETextureFormat::R32G32_UINT:
		case ETextureFormat::R32G32_INT:
		case ETextureFormat::D32_FLOAT_S8_UINT:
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

	WGPUTextureViewDimension ToWGPUViewDimension(ETextureDimension dimension)
	{
		switch (dimension)
		{
		case ETextureDimension::Texture1D:
			return WGPUTextureViewDimension_1D;
		case ETextureDimension::Texture3D:
			return WGPUTextureViewDimension_3D;
		case ETextureDimension::TextureCube:
			return WGPUTextureViewDimension_Cube;
		case ETextureDimension::TextureCubeArray:
			return WGPUTextureViewDimension_CubeArray;
		case ETextureDimension::Texture2DArray:
			return WGPUTextureViewDimension_2DArray;
		default:
			return WGPUTextureViewDimension_2D;
		}
	}

	WGPUTextureUsage ToWGPUTextureUsage(ETextureUsage usage)
	{
		WGPUTextureUsage result = WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc;
		if ((usage & ETextureUsage::Sampler) != ETextureUsage::None) result |= WGPUTextureUsage_TextureBinding;
		if ((usage & ETextureUsage::RenderTarget) != ETextureUsage::None) result |= WGPUTextureUsage_RenderAttachment;
		if ((usage & ETextureUsage::DepthStencilTarget) != ETextureUsage::None) result |= WGPUTextureUsage_RenderAttachment;
		if ((usage & ETextureUsage::ComputeReadWrite) != ETextureUsage::None) result |= WGPUTextureUsage_StorageBinding;
		return result;
	}
}

bool WebGPUTexture::IsDepthFormat(ETextureFormat format)
{
	switch (format)
	{
	case ETextureFormat::D16_UNORM:
	case ETextureFormat::D24_UNORM:
	case ETextureFormat::D32_FLOAT:
	case ETextureFormat::D24_UNORM_S8_UINT:
	case ETextureFormat::D32_FLOAT_S8_UINT:
		return true;
	default:
		return false;
	}
}

WGPUTextureFormat WebGPUTexture::ToWGPUFormat(ETextureFormat format)
{
	switch (format)
	{
	case ETextureFormat::A8_UNORM:
	case ETextureFormat::R8_UNORM: return WGPUTextureFormat_R8Unorm;
	case ETextureFormat::R8_SNORM: return WGPUTextureFormat_R8Snorm;
	case ETextureFormat::R8_UINT: return WGPUTextureFormat_R8Uint;
	case ETextureFormat::R8_INT: return WGPUTextureFormat_R8Sint;
	case ETextureFormat::R8G8_UNORM: return WGPUTextureFormat_RG8Unorm;
	case ETextureFormat::R8G8_SNORM: return WGPUTextureFormat_RG8Snorm;
	case ETextureFormat::R8G8_UINT: return WGPUTextureFormat_RG8Uint;
	case ETextureFormat::R8G8_INT: return WGPUTextureFormat_RG8Sint;
	case ETextureFormat::R8G8B8A8_UNORM: return WGPUTextureFormat_RGBA8Unorm;
	case ETextureFormat::R8G8B8A8_UNORM_SRGB: return WGPUTextureFormat_RGBA8UnormSrgb;
	case ETextureFormat::R8G8B8A8_SNORM: return WGPUTextureFormat_RGBA8Snorm;
	case ETextureFormat::R8G8B8A8_UINT: return WGPUTextureFormat_RGBA8Uint;
	case ETextureFormat::R8G8B8A8_INT: return WGPUTextureFormat_RGBA8Sint;
	case ETextureFormat::B8G8R8A8_UNORM: return WGPUTextureFormat_BGRA8Unorm;
	case ETextureFormat::B8G8R8A8_UNORM_SRGB: return WGPUTextureFormat_BGRA8UnormSrgb;
	case ETextureFormat::R10G10B10A2_UNORM: return WGPUTextureFormat_RGB10A2Unorm;
	case ETextureFormat::R11G11B10_UFLOAT: return WGPUTextureFormat_RG11B10Ufloat;
	case ETextureFormat::R16_UNORM:
	case ETextureFormat::R16_FLOAT: return WGPUTextureFormat_R16Float;
	case ETextureFormat::R16_UINT: return WGPUTextureFormat_R16Uint;
	case ETextureFormat::R16_INT: return WGPUTextureFormat_R16Sint;
	case ETextureFormat::R16G16_UNORM:
	case ETextureFormat::R16G16_FLOAT: return WGPUTextureFormat_RG16Float;
	case ETextureFormat::R16G16_UINT: return WGPUTextureFormat_RG16Uint;
	case ETextureFormat::R16G16_INT: return WGPUTextureFormat_RG16Sint;
	case ETextureFormat::R16G16B16A16_UNORM:
	case ETextureFormat::R16G16B16A16_FLOAT: return WGPUTextureFormat_RGBA16Float;
	case ETextureFormat::R16G16B16A16_UINT: return WGPUTextureFormat_RGBA16Uint;
	case ETextureFormat::R16G16B16A16_INT: return WGPUTextureFormat_RGBA16Sint;
	case ETextureFormat::R32_FLOAT: return WGPUTextureFormat_R32Float;
	case ETextureFormat::R32_UINT: return WGPUTextureFormat_R32Uint;
	case ETextureFormat::R32_INT: return WGPUTextureFormat_R32Sint;
	case ETextureFormat::R32G32_FLOAT: return WGPUTextureFormat_RG32Float;
	case ETextureFormat::R32G32_UINT: return WGPUTextureFormat_RG32Uint;
	case ETextureFormat::R32G32_INT: return WGPUTextureFormat_RG32Sint;
	case ETextureFormat::R32G32B32A32_FLOAT: return WGPUTextureFormat_RGBA32Float;
	case ETextureFormat::R32G32B32A32_UINT: return WGPUTextureFormat_RGBA32Uint;
	case ETextureFormat::R32G32B32A32_INT: return WGPUTextureFormat_RGBA32Sint;
	case ETextureFormat::BC1_RGBA_UNORM: return WGPUTextureFormat_BC1RGBAUnorm;
	case ETextureFormat::BC1_RGBA_UNORM_SRGB: return WGPUTextureFormat_BC1RGBAUnormSrgb;
	case ETextureFormat::BC2_RGBA_UNORM: return WGPUTextureFormat_BC2RGBAUnorm;
	case ETextureFormat::BC2_RGBA_UNORM_SRGB: return WGPUTextureFormat_BC2RGBAUnormSrgb;
	case ETextureFormat::BC3_RGBA_UNORM: return WGPUTextureFormat_BC3RGBAUnorm;
	case ETextureFormat::BC3_RGBA_UNORM_SRGB: return WGPUTextureFormat_BC3RGBAUnormSrgb;
	case ETextureFormat::BC4_R_UNORM: return WGPUTextureFormat_BC4RUnorm;
	case ETextureFormat::BC5_RG_UNORM: return WGPUTextureFormat_BC5RGUnorm;
	case ETextureFormat::BC6H_RGB_UFLOAT: return WGPUTextureFormat_BC6HRGBUfloat;
	case ETextureFormat::BC6H_RGB_FLOAT: return WGPUTextureFormat_BC6HRGBFloat;
	case ETextureFormat::BC7_RGBA_UNORM: return WGPUTextureFormat_BC7RGBAUnorm;
	case ETextureFormat::BC7_RGBA_UNORM_SRGB: return WGPUTextureFormat_BC7RGBAUnormSrgb;
	case ETextureFormat::D16_UNORM: return WGPUTextureFormat_Depth16Unorm;
	case ETextureFormat::D24_UNORM: return WGPUTextureFormat_Depth24Plus;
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
	case WGPUTextureFormat_R8Snorm: return ETextureFormat::R8_SNORM;
	case WGPUTextureFormat_R8Uint: return ETextureFormat::R8_UINT;
	case WGPUTextureFormat_R8Sint: return ETextureFormat::R8_INT;
	case WGPUTextureFormat_RG8Unorm: return ETextureFormat::R8G8_UNORM;
	case WGPUTextureFormat_RG8Snorm: return ETextureFormat::R8G8_SNORM;
	case WGPUTextureFormat_RGBA8Unorm: return ETextureFormat::R8G8B8A8_UNORM;
	case WGPUTextureFormat_RGBA8UnormSrgb: return ETextureFormat::R8G8B8A8_UNORM_SRGB;
	case WGPUTextureFormat_RGBA8Snorm: return ETextureFormat::R8G8B8A8_SNORM;
	case WGPUTextureFormat_BGRA8Unorm: return ETextureFormat::B8G8R8A8_UNORM;
	case WGPUTextureFormat_BGRA8UnormSrgb: return ETextureFormat::B8G8R8A8_UNORM_SRGB;
	case WGPUTextureFormat_RGB10A2Unorm: return ETextureFormat::R10G10B10A2_UNORM;
	case WGPUTextureFormat_RG11B10Ufloat: return ETextureFormat::R11G11B10_UFLOAT;
	case WGPUTextureFormat_R16Float: return ETextureFormat::R16_FLOAT;
	case WGPUTextureFormat_RG16Float: return ETextureFormat::R16G16_FLOAT;
	case WGPUTextureFormat_RGBA16Float: return ETextureFormat::R16G16B16A16_FLOAT;
	case WGPUTextureFormat_R32Float: return ETextureFormat::R32_FLOAT;
	case WGPUTextureFormat_R32Uint: return ETextureFormat::R32_UINT;
	case WGPUTextureFormat_R32Sint: return ETextureFormat::R32_INT;
	case WGPUTextureFormat_RG32Float: return ETextureFormat::R32G32_FLOAT;
	case WGPUTextureFormat_RGBA32Float: return ETextureFormat::R32G32B32A32_FLOAT;
	case WGPUTextureFormat_BC1RGBAUnorm: return ETextureFormat::BC1_RGBA_UNORM;
	case WGPUTextureFormat_BC1RGBAUnormSrgb: return ETextureFormat::BC1_RGBA_UNORM_SRGB;
	case WGPUTextureFormat_BC2RGBAUnorm: return ETextureFormat::BC2_RGBA_UNORM;
	case WGPUTextureFormat_BC2RGBAUnormSrgb: return ETextureFormat::BC2_RGBA_UNORM_SRGB;
	case WGPUTextureFormat_BC3RGBAUnorm: return ETextureFormat::BC3_RGBA_UNORM;
	case WGPUTextureFormat_BC3RGBAUnormSrgb: return ETextureFormat::BC3_RGBA_UNORM_SRGB;
	case WGPUTextureFormat_BC4RUnorm: return ETextureFormat::BC4_R_UNORM;
	case WGPUTextureFormat_BC5RGUnorm: return ETextureFormat::BC5_RG_UNORM;
	case WGPUTextureFormat_BC6HRGBUfloat: return ETextureFormat::BC6H_RGB_UFLOAT;
	case WGPUTextureFormat_BC6HRGBFloat: return ETextureFormat::BC6H_RGB_FLOAT;
	case WGPUTextureFormat_BC7RGBAUnorm: return ETextureFormat::BC7_RGBA_UNORM;
	case WGPUTextureFormat_BC7RGBAUnormSrgb: return ETextureFormat::BC7_RGBA_UNORM_SRGB;
	case WGPUTextureFormat_Depth16Unorm: return ETextureFormat::D16_UNORM;
	case WGPUTextureFormat_Depth24Plus: return ETextureFormat::D24_UNORM;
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
	if ((desc.usage & ETextureUsage::ComputeReadWrite) != ETextureUsage::None)
	{
		if (m_NativeFormat == WGPUTextureFormat_RG16Float || m_NativeFormat == WGPUTextureFormat_R16Float)
		{
			m_NativeFormat = WGPUTextureFormat_RGBA16Float;
		}
	}

	uint32 blockBytes = 0;
	const bool isBC = IsBlockCompressedFormat(desc.format, blockBytes);
	if (isBC && !webgpuRHI->SupportsTextureCompressionBC()) return EResult::NotImplemented;

	const uint32 width = isBC ? std::max(4u, (desc.width + 3u) & ~3u) : std::max(1u, desc.width);
	const uint32 height = isBC ? std::max(4u, (desc.height + 3u) & ~3u) : std::max(1u, desc.height);

	uint32 depthOrArrayLayers = 1u;
	if (desc.dimension == ETextureDimension::Texture3D)
	{
		depthOrArrayLayers = std::max(1u, desc.depth);
	}
	else if (desc.dimension == ETextureDimension::TextureCube)
	{
		depthOrArrayLayers = 6u;
		m_ArraySize = 6u;
	}
	else if (desc.dimension == ETextureDimension::TextureCubeArray)
	{
		depthOrArrayLayers = std::max(6u, desc.arraySize);
	}
	else
	{
		depthOrArrayLayers = std::max(1u, desc.arraySize);
	}

	WGPUTextureDescriptor textureDesc = WGPU_TEXTURE_DESCRIPTOR_INIT;
	textureDesc.usage = ToWGPUTextureUsage(desc.usage);
	textureDesc.dimension = ToWGPUDimension(desc.dimension);
	textureDesc.size = { width, height, depthOrArrayLayers };
	textureDesc.format = m_NativeFormat;
	textureDesc.mipLevelCount = std::max(1u, desc.mipLevels);
	textureDesc.sampleCount = static_cast<uint32>(desc.sampleCount);

	m_Texture = wgpuDeviceCreateTexture(webgpuRHI->GetDevice(), &textureDesc);
	if (!m_Texture) return EResult::Fail;

	WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
	viewDesc.format = m_NativeFormat;
	viewDesc.dimension = ToWGPUViewDimension(desc.dimension);
	viewDesc.baseMipLevel = 0;
	viewDesc.mipLevelCount = textureDesc.mipLevelCount;
	viewDesc.baseArrayLayer = 0;
	viewDesc.arrayLayerCount = (desc.dimension == ETextureDimension::Texture3D) ? 1u : depthOrArrayLayers;
	viewDesc.aspect = WGPUTextureAspect_All;

	m_TextureView = wgpuTextureCreateView(m_Texture, &viewDesc);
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

WGPUTextureView WebGPUTexture::GetDepthOnlyView()
{
	if (!m_Texture) return nullptr;
	if (!IsDepthFormat(m_Format)) return m_TextureView;
	if (m_DepthOnlyView) return m_DepthOnlyView;

	WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
	viewDesc.format = m_NativeFormat;
	viewDesc.dimension = ToWGPUViewDimension(m_Dimension);
	viewDesc.baseMipLevel = 0;
	viewDesc.mipLevelCount = std::max(1u, m_MipLevels);
	viewDesc.baseArrayLayer = 0;
	viewDesc.arrayLayerCount = (m_Dimension == ETextureDimension::Texture3D) ? 1u : std::max(1u, m_ArraySize);
	viewDesc.aspect = WGPUTextureAspect_DepthOnly;

	m_DepthOnlyView = wgpuTextureCreateView(m_Texture, &viewDesc);
	return m_DepthOnlyView ? m_DepthOnlyView : m_TextureView;
}

WGPUTextureView WebGPUTexture::GetSliceView(uint32 slice, uint32 mip)
{
	if (!m_Texture) return nullptr;
	const uint64 key = (1ull << 62) | (static_cast<uint64>(slice) << 16) | static_cast<uint64>(mip);
	auto it = m_SubViews.find(key);
	if (it != m_SubViews.end()) return it->second;

	WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
	viewDesc.format = m_NativeFormat;
	viewDesc.dimension = WGPUTextureViewDimension_2D;
	viewDesc.baseMipLevel = std::min(mip, std::max(1u, m_MipLevels) - 1u);
	viewDesc.mipLevelCount = 1u;
	viewDesc.baseArrayLayer = std::min(slice, std::max(1u, m_ArraySize) - 1u);
	viewDesc.arrayLayerCount = 1u;
	viewDesc.aspect = WGPUTextureAspect_All;

	WGPUTextureView view = wgpuTextureCreateView(m_Texture, &viewDesc);
	if (view) m_SubViews.emplace(key, view);
	return view;
}

WGPUTextureView WebGPUTexture::GetMipStorageView(uint32 mip)
{
	if (!m_Texture) return nullptr;
	const uint64 key = (2ull << 62) | static_cast<uint64>(mip);
	auto it = m_SubViews.find(key);
	if (it != m_SubViews.end()) return it->second;

	WGPUTextureViewDescriptor viewDesc = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
	viewDesc.format = m_NativeFormat;
	viewDesc.dimension = (m_Dimension == ETextureDimension::Texture3D)
		? WGPUTextureViewDimension_3D
		: ((m_ArraySize > 1u) ? WGPUTextureViewDimension_2DArray : WGPUTextureViewDimension_2D);
	viewDesc.baseMipLevel = std::min(mip, std::max(1u, m_MipLevels) - 1u);
	viewDesc.mipLevelCount = 1u;
	viewDesc.baseArrayLayer = 0u;
	viewDesc.arrayLayerCount = (m_Dimension == ETextureDimension::Texture3D) ? 1u : std::max(1u, m_ArraySize);
	viewDesc.aspect = WGPUTextureAspect_All;

	WGPUTextureView view = wgpuTextureCreateView(m_Texture, &viewDesc);
	if (view) m_SubViews.emplace(key, view);
	return view;
}

EResult WebGPUTexture::UploadData(const RHITextureDesc& desc, uint32 dstX, uint32 dstY)
{
	if (!m_Texture || !desc.data) return EResult::InvalidArgument;
	auto* webgpuRHI = static_cast<WebGPURHI*>(m_RHI);
	if (!webgpuRHI || !webgpuRHI->GetQueue()) return EResult::Fail;

	const uint32 rawWidth = std::max(1u, desc.width);
	const uint32 rawHeight = std::max(1u, desc.height);
	const uint32 rawDepth = (m_Dimension == ETextureDimension::Texture3D)
		? std::max(1u, desc.depth)
		: std::max(1u, desc.arraySize);
	uint32 blockBytes = 0;
	const bool isBC = IsBlockCompressedFormat(desc.format, blockBytes);
	const uint32 bpp = isBC ? 0u : GetBytesPerPixel(desc.format);
	const uint32 mipCount = (dstX == 0 && dstY == 0) ? std::max(1u, desc.mipLevels) : 1u;

	const uint8* srcBytes = static_cast<const uint8*>(desc.data);
	std::size_t offset = 0;

	for (uint32 mip = 0; mip < mipCount; ++mip)
	{
		const uint32 curW = std::max(1u, rawWidth >> mip);
		const uint32 curH = std::max(1u, rawHeight >> mip);
		const uint32 curD = (m_Dimension == ETextureDimension::Texture3D)
			? std::max(1u, rawDepth >> mip)
			: rawDepth;
		uint32 bytesPerRow = 0;
		uint32 rowsPerImage = curH;
		uint32 mipBytes = 0;
		WGPUExtent3D extent = { curW, curH, curD };

		if (isBC)
		{
			const uint32 blocksX = (curW + 3u) / 4u;
			const uint32 blocksY = (curH + 3u) / 4u;
			bytesPerRow = blocksX * blockBytes;
			rowsPerImage = blocksY;
			mipBytes = bytesPerRow * blocksY * curD;
			extent = { blocksX * 4u, blocksY * 4u, curD };
		}
		else
		{
			bytesPerRow = curW * bpp;
			mipBytes = bytesPerRow * curH * curD;
		}

		if (desc.dataSize > 0 && offset + mipBytes > desc.dataSize) break;

		WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
		dst.texture = m_Texture;
		dst.mipLevel = mip;
		dst.origin = { dstX, dstY, 0 };
		dst.aspect = WGPUTextureAspect_All;

		WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
		layout.offset = 0;
		layout.bytesPerRow = bytesPerRow;
		layout.rowsPerImage = rowsPerImage;

		wgpuQueueWriteTexture(webgpuRHI->GetQueue(), &dst, srcBytes + offset, mipBytes, &layout, &extent);
		offset += mipBytes;
	}
	return EResult::Success;
}

void WebGPUTexture::ReleaseView()
{
	if (m_TextureView)
	{
		wgpuTextureViewRelease(m_TextureView);
		m_TextureView = nullptr;
	}
	if (m_DepthOnlyView)
	{
		wgpuTextureViewRelease(m_DepthOnlyView);
		m_DepthOnlyView = nullptr;
	}
	for (auto& [k, v] : m_SubViews)
	{
		if (v) wgpuTextureViewRelease(v);
	}
	m_SubViews.clear();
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
