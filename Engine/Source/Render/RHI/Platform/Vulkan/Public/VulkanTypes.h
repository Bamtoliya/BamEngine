#pragma once

#if !defined(__EMSCRIPTEN__)

#include <vulkan/vulkan.h>
#include <cstdint>
#include <type_traits>
#include "RHITypes.h"
#include "RenderTypes.h"
#include "SamplerDesc.h"
#include "Vertex.h"

BEGIN(Engine)

template<typename T>
inline void* ToNativeVkHandle(T handle)
{
	if constexpr (std::is_pointer_v<T>)
		return reinterpret_cast<void*>(handle);
	else
		return reinterpret_cast<void*>(static_cast<uintptr_t>(handle));
}

template<typename T>
inline T FromNativeVkHandle(void* handle)
{
	if constexpr (std::is_pointer_v<T>)
		return reinterpret_cast<T>(handle);
	else
		return static_cast<T>(reinterpret_cast<uintptr_t>(handle));
}

constexpr VkFormat ToVkFormat(ETextureFormat format)
{
	switch (format)
	{
	case ETextureFormat::R8_UNORM: return VK_FORMAT_R8_UNORM;
	case ETextureFormat::R8G8_UNORM: return VK_FORMAT_R8G8_UNORM;
	case ETextureFormat::R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
	case ETextureFormat::R16_UNORM: return VK_FORMAT_R16_UNORM;
	case ETextureFormat::R16G16_UNORM: return VK_FORMAT_R16G16_UNORM;
	case ETextureFormat::R16G16B16A16_UNORM: return VK_FORMAT_R16G16B16A16_UNORM;
	case ETextureFormat::R10G10B10A2_UNORM: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
	case ETextureFormat::B5G6R5_UNORM: return VK_FORMAT_B5G6R5_UNORM_PACK16;
	case ETextureFormat::B5G5R5A1_UNORM: return VK_FORMAT_A1R5G5B5_UNORM_PACK16;
	case ETextureFormat::B4G4R4A4_UNORM: return VK_FORMAT_B4G4R4A4_UNORM_PACK16;
	case ETextureFormat::B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
	case ETextureFormat::BC1_RGBA_UNORM: return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
	case ETextureFormat::BC2_RGBA_UNORM: return VK_FORMAT_BC2_UNORM_BLOCK;
	case ETextureFormat::BC3_RGBA_UNORM: return VK_FORMAT_BC3_UNORM_BLOCK;
	case ETextureFormat::BC4_R_UNORM: return VK_FORMAT_BC4_UNORM_BLOCK;
	case ETextureFormat::BC5_RG_UNORM: return VK_FORMAT_BC5_UNORM_BLOCK;
	case ETextureFormat::BC7_RGBA_UNORM: return VK_FORMAT_BC7_UNORM_BLOCK;
	case ETextureFormat::BC6H_RGB_FLOAT: return VK_FORMAT_BC6H_SFLOAT_BLOCK;
	case ETextureFormat::BC6H_RGB_UFLOAT: return VK_FORMAT_BC6H_UFLOAT_BLOCK;
	case ETextureFormat::R8_SNORM: return VK_FORMAT_R8_SNORM;
	case ETextureFormat::R8G8_SNORM: return VK_FORMAT_R8G8_SNORM;
	case ETextureFormat::R8G8B8A8_SNORM: return VK_FORMAT_R8G8B8A8_SNORM;
	case ETextureFormat::R16_SNORM: return VK_FORMAT_R16_SNORM;
	case ETextureFormat::R16G16_SNORM: return VK_FORMAT_R16G16_SNORM;
	case ETextureFormat::R16G16B16A16_SNORM: return VK_FORMAT_R16G16B16A16_SNORM;
	case ETextureFormat::R16_FLOAT: return VK_FORMAT_R16_SFLOAT;
	case ETextureFormat::R16G16_FLOAT: return VK_FORMAT_R16G16_SFLOAT;
	case ETextureFormat::R16G16B16A16_FLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
	case ETextureFormat::R32_FLOAT: return VK_FORMAT_R32_SFLOAT;
	case ETextureFormat::R32G32_FLOAT: return VK_FORMAT_R32G32_SFLOAT;
	case ETextureFormat::R32G32B32A32_FLOAT: return VK_FORMAT_R32G32B32A32_SFLOAT;
	case ETextureFormat::R11G11B10_UFLOAT: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
	case ETextureFormat::R8_UINT: return VK_FORMAT_R8_UINT;
	case ETextureFormat::R8G8_UINT: return VK_FORMAT_R8G8_UINT;
	case ETextureFormat::R8G8B8A8_UINT: return VK_FORMAT_R8G8B8A8_UINT;
	case ETextureFormat::R16_UINT: return VK_FORMAT_R16_UINT;
	case ETextureFormat::R16G16_UINT: return VK_FORMAT_R16G16_UINT;
	case ETextureFormat::R16G16B16A16_UINT: return VK_FORMAT_R16G16B16A16_UINT;
	case ETextureFormat::R32_UINT: return VK_FORMAT_R32_UINT;
	case ETextureFormat::R32G32_UINT: return VK_FORMAT_R32G32_UINT;
	case ETextureFormat::R32G32B32A32_UINT: return VK_FORMAT_R32G32B32A32_UINT;
	case ETextureFormat::R8_INT: return VK_FORMAT_R8_SINT;
	case ETextureFormat::R8G8_INT: return VK_FORMAT_R8G8_SINT;
	case ETextureFormat::R8G8B8A8_INT: return VK_FORMAT_R8G8B8A8_SINT;
	case ETextureFormat::R16_INT: return VK_FORMAT_R16_SINT;
	case ETextureFormat::R16G16_INT: return VK_FORMAT_R16G16_SINT;
	case ETextureFormat::R16G16B16A16_INT: return VK_FORMAT_R16G16B16A16_SINT;
	case ETextureFormat::R32_INT: return VK_FORMAT_R32_SINT;
	case ETextureFormat::R32G32_INT: return VK_FORMAT_R32G32_SINT;
	case ETextureFormat::R32G32B32A32_INT: return VK_FORMAT_R32G32B32A32_SINT;
	case ETextureFormat::R8G8B8A8_UNORM_SRGB: return VK_FORMAT_R8G8B8A8_SRGB;
	case ETextureFormat::B8G8R8A8_UNORM_SRGB: return VK_FORMAT_B8G8R8A8_SRGB;
	case ETextureFormat::BC1_RGBA_UNORM_SRGB: return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
	case ETextureFormat::BC2_RGBA_UNORM_SRGB: return VK_FORMAT_BC2_SRGB_BLOCK;
	case ETextureFormat::BC3_RGBA_UNORM_SRGB: return VK_FORMAT_BC3_SRGB_BLOCK;
	case ETextureFormat::BC7_RGBA_UNORM_SRGB: return VK_FORMAT_BC7_SRGB_BLOCK;
	case ETextureFormat::D16_UNORM: return VK_FORMAT_D16_UNORM;
	case ETextureFormat::D24_UNORM: return VK_FORMAT_D24_UNORM_S8_UINT;
	case ETextureFormat::D32_FLOAT: return VK_FORMAT_D32_SFLOAT;
	case ETextureFormat::D24_UNORM_S8_UINT: return VK_FORMAT_D24_UNORM_S8_UINT;
	case ETextureFormat::D32_FLOAT_S8_UINT: return VK_FORMAT_D32_SFLOAT_S8_UINT;
	default: return VK_FORMAT_UNDEFINED;
	}
}

constexpr ETextureFormat FromVkFormat(VkFormat format)
{
	switch (format)
	{
	case VK_FORMAT_R8G8B8A8_UNORM: return ETextureFormat::R8G8B8A8_UNORM;
	case VK_FORMAT_R8G8B8A8_SRGB: return ETextureFormat::R8G8B8A8_UNORM_SRGB;
	case VK_FORMAT_B8G8R8A8_UNORM: return ETextureFormat::B8G8R8A8_UNORM;
	case VK_FORMAT_B8G8R8A8_SRGB: return ETextureFormat::B8G8R8A8_UNORM_SRGB;
	case VK_FORMAT_R16G16B16A16_SFLOAT: return ETextureFormat::R16G16B16A16_FLOAT;
	case VK_FORMAT_R32G32B32A32_SFLOAT: return ETextureFormat::R32G32B32A32_FLOAT;
	case VK_FORMAT_D32_SFLOAT: return ETextureFormat::D32_FLOAT;
	case VK_FORMAT_D24_UNORM_S8_UINT: return ETextureFormat::D24_UNORM_S8_UINT;
	default: return ETextureFormat::UNKNOWN;
	}
}

constexpr bool IsDepthVkFormat(VkFormat format)
{
	return format == VK_FORMAT_D16_UNORM ||
		format == VK_FORMAT_D32_SFLOAT ||
		format == VK_FORMAT_D24_UNORM_S8_UINT ||
		format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

constexpr bool HasStencilVkFormat(VkFormat format)
{
	return format == VK_FORMAT_D24_UNORM_S8_UINT ||
		format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

constexpr VkImageAspectFlags GetVkImageAspectFlags(VkFormat format)
{
	if (!IsDepthVkFormat(format))
		return VK_IMAGE_ASPECT_COLOR_BIT;
	VkImageAspectFlags aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
	if (HasStencilVkFormat(format))
		aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
	return aspect;
}

constexpr VkFormat ToVkVertexFormat(EVertexElementFormat format)
{
	switch (format)
	{
	case EVertexElementFormat::Float: return VK_FORMAT_R32_SFLOAT;
	case EVertexElementFormat::Float2: return VK_FORMAT_R32G32_SFLOAT;
	case EVertexElementFormat::Float3: return VK_FORMAT_R32G32B32_SFLOAT;
	case EVertexElementFormat::Float4: return VK_FORMAT_R32G32B32A32_SFLOAT;
	case EVertexElementFormat::Int: return VK_FORMAT_R32_SINT;
	case EVertexElementFormat::Int2: return VK_FORMAT_R32G32_SINT;
	case EVertexElementFormat::Int3: return VK_FORMAT_R32G32B32_SINT;
	case EVertexElementFormat::Int4: return VK_FORMAT_R32G32B32A32_SINT;
	case EVertexElementFormat::UInt: return VK_FORMAT_R32_UINT;
	case EVertexElementFormat::UInt2: return VK_FORMAT_R32G32_UINT;
	case EVertexElementFormat::UInt3: return VK_FORMAT_R32G32B32_UINT;
	case EVertexElementFormat::UInt4: return VK_FORMAT_R32G32B32A32_UINT;
	case EVertexElementFormat::Byte2: return VK_FORMAT_R8G8_SINT;
	case EVertexElementFormat::Byte4: return VK_FORMAT_R8G8B8A8_SINT;
	case EVertexElementFormat::UByte2: return VK_FORMAT_R8G8_UINT;
	case EVertexElementFormat::UByte4: return VK_FORMAT_R8G8B8A8_UINT;
	case EVertexElementFormat::Byte2_Norm: return VK_FORMAT_R8G8_SNORM;
	case EVertexElementFormat::Byte4_Norm: return VK_FORMAT_R8G8B8A8_SNORM;
	case EVertexElementFormat::UByte2_Norm: return VK_FORMAT_R8G8_UNORM;
	case EVertexElementFormat::UByte4_Norm: return VK_FORMAT_R8G8B8A8_UNORM;
	case EVertexElementFormat::Short2: return VK_FORMAT_R16G16_SINT;
	case EVertexElementFormat::Short4: return VK_FORMAT_R16G16B16A16_SINT;
	case EVertexElementFormat::UShort2: return VK_FORMAT_R16G16_UINT;
	case EVertexElementFormat::UShort4: return VK_FORMAT_R16G16B16A16_UINT;
	case EVertexElementFormat::Short2_Norm: return VK_FORMAT_R16G16_SNORM;
	case EVertexElementFormat::Short4_Norm: return VK_FORMAT_R16G16B16A16_SNORM;
	case EVertexElementFormat::UShort2_Norm: return VK_FORMAT_R16G16_UNORM;
	case EVertexElementFormat::UShort4_Norm: return VK_FORMAT_R16G16B16A16_UNORM;
	case EVertexElementFormat::Half2: return VK_FORMAT_R16G16_SFLOAT;
	case EVertexElementFormat::Half4: return VK_FORMAT_R16G16B16A16_SFLOAT;
	default: return VK_FORMAT_UNDEFINED;
	}
}

constexpr VkVertexInputRate ToVkVertexInputRate(EVertexInputRate rate)
{
	return (rate == EVertexInputRate::PerInstance) ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
}

constexpr VkPolygonMode ToVkPolygonMode(EFillMode mode)
{
	return (mode == EFillMode::Wireframe) ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
}

constexpr VkCullModeFlags ToVkCullMode(ECullMode mode)
{
	switch (mode)
	{
	case ECullMode::None: return VK_CULL_MODE_NONE;
	case ECullMode::Front: return VK_CULL_MODE_FRONT_BIT;
	case ECullMode::Back: return VK_CULL_MODE_BACK_BIT;
	default: return VK_CULL_MODE_NONE;
	}
}

constexpr VkFrontFace ToVkFrontFace(EFrontFace face)
{
	// Vulkan 1.1+ 음수 viewport height로 D3D12와 동일한 프레임버퍼 좌표(+Y down)를 사용하므로
	// CW/CCW 방향이 D3D12와 1:1 일치한다.
	return (face == EFrontFace::CounterClockwise) ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
}

constexpr VkCompareOp ToVkCompareOp(ECompareOp op)
{
	switch (op)
	{
	case ECompareOp::Never: return VK_COMPARE_OP_NEVER;
	case ECompareOp::Less: return VK_COMPARE_OP_LESS;
	case ECompareOp::Equal: return VK_COMPARE_OP_EQUAL;
	case ECompareOp::LessOrEqual: return VK_COMPARE_OP_LESS_OR_EQUAL;
	case ECompareOp::Greater: return VK_COMPARE_OP_GREATER;
	case ECompareOp::NotEqual: return VK_COMPARE_OP_NOT_EQUAL;
	case ECompareOp::GreaterOrEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
	case ECompareOp::Always: return VK_COMPARE_OP_ALWAYS;
	default: return VK_COMPARE_OP_LESS;
	}
}

constexpr VkStencilOp ToVkStencilOp(EStencilOp op)
{
	switch (op)
	{
	case EStencilOp::Keep: return VK_STENCIL_OP_KEEP;
	case EStencilOp::Zero: return VK_STENCIL_OP_ZERO;
	case EStencilOp::Replace: return VK_STENCIL_OP_REPLACE;
	case EStencilOp::IncrementClamp: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
	case EStencilOp::DecrementClamp: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
	case EStencilOp::Invert: return VK_STENCIL_OP_INVERT;
	case EStencilOp::IncrementWrap: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
	case EStencilOp::DecrementWrap: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
	default: return VK_STENCIL_OP_KEEP;
	}
}

constexpr VkPrimitiveTopology ToVkPrimitiveTopology(ETopology topology)
{
	switch (topology)
	{
	case ETopology::TriangleList: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	case ETopology::TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
	case ETopology::LineList: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
	case ETopology::LineStrip: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
	case ETopology::PointList: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
	default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	}
}

constexpr VkBlendFactor ToVkBlendFactor(EBlendFactor factor)
{
	switch (factor)
	{
	case EBlendFactor::Zero: return VK_BLEND_FACTOR_ZERO;
	case EBlendFactor::One: return VK_BLEND_FACTOR_ONE;
	case EBlendFactor::SrcColor: return VK_BLEND_FACTOR_SRC_COLOR;
	case EBlendFactor::InvSrcColor: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
	case EBlendFactor::DstColor: return VK_BLEND_FACTOR_DST_COLOR;
	case EBlendFactor::InvDstColor: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
	case EBlendFactor::SrcAlpha: return VK_BLEND_FACTOR_SRC_ALPHA;
	case EBlendFactor::InvSrcAlpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	case EBlendFactor::DstAlpha: return VK_BLEND_FACTOR_DST_ALPHA;
	case EBlendFactor::InvDstAlpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
	default: return VK_BLEND_FACTOR_ONE;
	}
}

constexpr VkBlendOp ToVkBlendOp(EBlendOp op)
{
	switch (op)
	{
	case EBlendOp::Add: return VK_BLEND_OP_ADD;
	case EBlendOp::Subtract: return VK_BLEND_OP_SUBTRACT;
	case EBlendOp::RevSubtract: return VK_BLEND_OP_REVERSE_SUBTRACT;
	case EBlendOp::Min: return VK_BLEND_OP_MIN;
	case EBlendOp::Max: return VK_BLEND_OP_MAX;
	default: return VK_BLEND_OP_ADD;
	}
}

constexpr VkColorComponentFlags ToVkColorWriteMask(EColorChannel channel)
{
	VkColorComponentFlags flags = 0;
	if (HasFlag(channel, EColorChannel::R)) flags |= VK_COLOR_COMPONENT_R_BIT;
	if (HasFlag(channel, EColorChannel::G)) flags |= VK_COLOR_COMPONENT_G_BIT;
	if (HasFlag(channel, EColorChannel::B)) flags |= VK_COLOR_COMPONENT_B_BIT;
	if (HasFlag(channel, EColorChannel::A)) flags |= VK_COLOR_COMPONENT_A_BIT;
	return flags;
}

constexpr VkFilter ToVkFilter(ESamplerFilter filter)
{
	return (filter == ESamplerFilter::Point) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

constexpr VkSamplerMipmapMode ToVkMipmapMode(ESamplerFilter filter)
{
	return (filter == ESamplerFilter::Point) ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
}

constexpr VkSamplerAddressMode ToVkAddressMode(ESamplerAddressMode mode)
{
	switch (mode)
	{
	case ESamplerAddressMode::Wrap: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
	case ESamplerAddressMode::Mirror: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
	case ESamplerAddressMode::Clamp: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	case ESamplerAddressMode::Border: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	case ESamplerAddressMode::MirrorOnce: return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
	default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
	}
}

constexpr uint32 GetTextureFormatBytesPerPixel(ETextureFormat format)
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
	case ETextureFormat::R16_UNORM:
	case ETextureFormat::R16_SNORM:
	case ETextureFormat::R16_FLOAT:
	case ETextureFormat::R16_UINT:
	case ETextureFormat::R16_INT:
	case ETextureFormat::D16_UNORM:
		return 2u;
	case ETextureFormat::R8G8B8A8_UNORM:
	case ETextureFormat::R8G8B8A8_UNORM_SRGB:
	case ETextureFormat::R8G8B8A8_SNORM:
	case ETextureFormat::R8G8B8A8_UINT:
	case ETextureFormat::R8G8B8A8_INT:
	case ETextureFormat::B8G8R8A8_UNORM:
	case ETextureFormat::B8G8R8A8_UNORM_SRGB:
	case ETextureFormat::R10G10B10A2_UNORM:
	case ETextureFormat::R11G11B10_UFLOAT:
	case ETextureFormat::R16G16_UNORM:
	case ETextureFormat::R16G16_SNORM:
	case ETextureFormat::R16G16_FLOAT:
	case ETextureFormat::R16G16_UINT:
	case ETextureFormat::R16G16_INT:
	case ETextureFormat::R32_FLOAT:
	case ETextureFormat::R32_UINT:
	case ETextureFormat::R32_INT:
	case ETextureFormat::D32_FLOAT:
	case ETextureFormat::D24_UNORM_S8_UINT:
		return 4u;
	case ETextureFormat::R16G16B16A16_UNORM:
	case ETextureFormat::R16G16B16A16_SNORM:
	case ETextureFormat::R16G16B16A16_FLOAT:
	case ETextureFormat::R16G16B16A16_UINT:
	case ETextureFormat::R16G16B16A16_INT:
	case ETextureFormat::R32G32_FLOAT:
	case ETextureFormat::R32G32_UINT:
	case ETextureFormat::R32G32_INT:
		return 8u;
	case ETextureFormat::R32G32B32A32_FLOAT:
	case ETextureFormat::R32G32B32A32_UINT:
	case ETextureFormat::R32G32B32A32_INT:
		return 16u;
	default:
		return 0u;
	}
}

constexpr VkImageType ToVkImageType(ETextureDimension dim)
{
	switch (dim)
	{
	case ETextureDimension::Texture1D: return VK_IMAGE_TYPE_1D;
	case ETextureDimension::Texture3D: return VK_IMAGE_TYPE_3D;
	default: return VK_IMAGE_TYPE_2D;
	}
}

constexpr VkImageViewType ToVkImageViewType(ETextureDimension dim)
{
	switch (dim)
	{
	case ETextureDimension::Texture1D: return VK_IMAGE_VIEW_TYPE_1D;
	case ETextureDimension::Texture2D: return VK_IMAGE_VIEW_TYPE_2D;
	case ETextureDimension::Texture2DArray: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
	case ETextureDimension::Texture3D: return VK_IMAGE_VIEW_TYPE_3D;
	case ETextureDimension::TextureCube: return VK_IMAGE_VIEW_TYPE_CUBE;
	case ETextureDimension::TextureCubeArray: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
	default: return VK_IMAGE_VIEW_TYPE_2D;
	}
}

END

#endif
