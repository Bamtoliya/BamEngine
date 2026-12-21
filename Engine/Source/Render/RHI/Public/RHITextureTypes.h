#pragma once

#include "Base.h"
#include "ReflectionMacro.h"

BEGIN(Engine)

ENUM()
enum class ETextureFormat : uint8
{
	UNKNOWN = 0,
	/* Unsigned Normalized Float Color Formats */
	A8_UNORM,
	R8_UNORM,
	R8G8_UNORM,
	R8G8B8A8_UNORM,
	R16_UNORM,
	R16G16_UNORM,
	R16G16B16A16_UNORM,
	R10G10B10A2_UNORM,
	B5G6R5_UNORM,
	B5G5R5A1_UNORM,
	B4G4R4A4_UNORM,
	B8G8R8A8_UNORM,
	/* Compressed Unsigned Normalized Float Color Formats */
	BC1_RGBA_UNORM,
	BC2_RGBA_UNORM,
	BC3_RGBA_UNORM,
	BC4_R_UNORM,
	BC5_RG_UNORM,
	BC7_RGBA_UNORM,
	/* Compressed Signed Float Color Formats */
	BC6H_RGB_FLOAT,
	/* Compressed Unsigned Float Color Formats */
	BC6H_RGB_UFLOAT,
	/* Signed Normalized Float Color Formats  */
	R8_SNORM,
	R8G8_SNORM,
	R8G8B8A8_SNORM,
	R16_SNORM,
	R16G16_SNORM,
	R16G16B16A16_SNORM,
	/* Signed Float Color Formats */
	R16_FLOAT,
	R16G16_FLOAT,
	R16G16B16A16_FLOAT,
	R32_FLOAT,
	R32G32_FLOAT,
	R32G32B32A32_FLOAT,
	/* Unsigned Float Color Formats */
	R11G11B10_UFLOAT,
	/* Unsigned Integer Color Formats */
	R8_UINT,
	R8G8_UINT,
	R8G8B8A8_UINT,
	R16_UINT,
	R16G16_UINT,
	R16G16B16A16_UINT,
	R32_UINT,
	R32G32_UINT,
	R32G32B32A32_UINT,
	/* Signed Integer Color Formats */
	R8_INT,
	R8G8_INT,
	R8G8B8A8_INT,
	R16_INT,
	R16G16_INT,
	R16G16B16A16_INT,
	R32_INT,
	R32G32_INT,
	R32G32B32A32_INT,
	/* SRGB Unsigned Normalized Color Formats */
	R8G8B8A8_UNORM_SRGB,
	B8G8R8A8_UNORM_SRGB,
	/* Compressed SRGB Unsigned Normalized Color Formats */
	BC1_RGBA_UNORM_SRGB,
	BC2_RGBA_UNORM_SRGB,
	BC3_RGBA_UNORM_SRGB,
	BC7_RGBA_UNORM_SRGB,
	/* Depth Formats */
	D16_UNORM,
	D24_UNORM,
	D32_FLOAT,
	D24_UNORM_S8_UINT,
	D32_FLOAT_S8_UINT,
	/* Compressed ASTC Normalized Float Color Formats*/
	ASTC_4x4_UNORM,
	ASTC_5x4_UNORM,
	ASTC_5x5_UNORM,
	ASTC_6x5_UNORM,
	ASTC_6x6_UNORM,
	ASTC_8x5_UNORM,
	ASTC_8x6_UNORM,
	ASTC_8x8_UNORM,
	ASTC_10x5_UNORM,
	ASTC_10x6_UNORM,
	ASTC_10x8_UNORM,
	ASTC_10x10_UNORM,
	ASTC_12x10_UNORM,
	ASTC_12x12_UNORM,
	/* Compressed SRGB ASTC Normalized Float Color Formats*/
	ASTC_4x4_UNORM_SRGB,
	ASTC_5x4_UNORM_SRGB,
	ASTC_5x5_UNORM_SRGB,
	ASTC_6x5_UNORM_SRGB,
	ASTC_6x6_UNORM_SRGB,
	ASTC_8x5_UNORM_SRGB,
	ASTC_8x6_UNORM_SRGB,
	ASTC_8x8_UNORM_SRGB,
	ASTC_10x5_UNORM_SRGB,
	ASTC_10x6_UNORM_SRGB,
	ASTC_10x8_UNORM_SRGB,
	ASTC_10x10_UNORM_SRGB,
	ASTC_12x10_UNORM_SRGB,
	ASTC_12x12_UNORM_SRGB,
	/* Compressed ASTC Signed Float Color Formats*/
	ASTC_4x4_FLOAT,
	ASTC_5x4_FLOAT,
	ASTC_5x5_FLOAT,
	ASTC_6x5_FLOAT,
	ASTC_6x6_FLOAT,
	ASTC_8x5_FLOAT,
	ASTC_8x6_FLOAT,
	ASTC_8x8_FLOAT,
	ASTC_10x5_FLOAT,
	ASTC_10x6_FLOAT,
	ASTC_10x8_FLOAT,
	ASTC_10x10_FLOAT,
	ASTC_12x10_FLOAT,
	ASTC_12x12_FLOAT
};

ENUM()
enum class ETextureUsage : uint8
{
	None = 0,
	Sampler = 1 << 0,
	RenderTarget = 1 << 1,
	DepthStencilTarget = 1 << 2,
	ComputeReadWrite = 1 << 3,
};
ENABLE_BITMASK_OPERATORS(ETextureUsage)

ENUM()
enum class ETextureDimension : uint8
{
	Texture1D,
	Texture2D,
	Texture2DArray,
	Texture3D,
	TextureCube,
	TextureCubeArray,
};

ENUM()
enum class ETextureSampleCount : uint8
{
	TextureSampleCount1 = 1,
	TextureSampleCount2 = 2,
	TextureSampleCount4 = 4,
	TextureSampleCount8 = 8,
};

constexpr bool IsBlockCompressed(ETextureFormat format) noexcept
{
	switch (format)
	{
	case ETextureFormat::BC1_RGBA_UNORM:
	case ETextureFormat::BC1_RGBA_UNORM_SRGB:
	case ETextureFormat::BC2_RGBA_UNORM:
	case ETextureFormat::BC2_RGBA_UNORM_SRGB:
	case ETextureFormat::BC3_RGBA_UNORM:
	case ETextureFormat::BC3_RGBA_UNORM_SRGB:
	case ETextureFormat::BC4_R_UNORM:
	case ETextureFormat::BC5_RG_UNORM:
	case ETextureFormat::BC6H_RGB_FLOAT:
	case ETextureFormat::BC6H_RGB_UFLOAT:
	case ETextureFormat::BC7_RGBA_UNORM:
	case ETextureFormat::BC7_RGBA_UNORM_SRGB:
		return true;
	default:
		return false;
	}
}

constexpr uint32 GetBlockCompressedBlockSize(ETextureFormat format) noexcept
{
	switch (format)
	{
	case ETextureFormat::BC1_RGBA_UNORM:
	case ETextureFormat::BC1_RGBA_UNORM_SRGB:
	case ETextureFormat::BC4_R_UNORM:
		return 8;
	case ETextureFormat::BC2_RGBA_UNORM:
	case ETextureFormat::BC2_RGBA_UNORM_SRGB:
	case ETextureFormat::BC3_RGBA_UNORM:
	case ETextureFormat::BC3_RGBA_UNORM_SRGB:
	case ETextureFormat::BC5_RG_UNORM:
	case ETextureFormat::BC6H_RGB_FLOAT:
	case ETextureFormat::BC6H_RGB_UFLOAT:
	case ETextureFormat::BC7_RGBA_UNORM:
	case ETextureFormat::BC7_RGBA_UNORM_SRGB:
		return 16;
	default:
		return 0;
	}
}

constexpr uint32 GetUncompressedBytesPerPixel(ETextureFormat format) noexcept
{
	switch (format)
	{
	case ETextureFormat::R8_UNORM:
	case ETextureFormat::R8_UINT:
	case ETextureFormat::R8_SNORM:
	case ETextureFormat::R8_INT:
	case ETextureFormat::A8_UNORM:
		return 1;
	case ETextureFormat::R8G8_UNORM:
	case ETextureFormat::R8G8_UINT:
	case ETextureFormat::R8G8_SNORM:
	case ETextureFormat::R8G8_INT:
	case ETextureFormat::R16_UNORM:
	case ETextureFormat::R16_FLOAT:
	case ETextureFormat::R16_UINT:
	case ETextureFormat::R16_SNORM:
	case ETextureFormat::R16_INT:
	case ETextureFormat::D16_UNORM:
	case ETextureFormat::B5G6R5_UNORM:
	case ETextureFormat::B5G5R5A1_UNORM:
	case ETextureFormat::B4G4R4A4_UNORM:
		return 2;
	case ETextureFormat::R8G8B8A8_UNORM:
	case ETextureFormat::R8G8B8A8_UNORM_SRGB:
	case ETextureFormat::B8G8R8A8_UNORM:
	case ETextureFormat::B8G8R8A8_UNORM_SRGB:
	case ETextureFormat::R8G8B8A8_UINT:
	case ETextureFormat::R8G8B8A8_SNORM:
	case ETextureFormat::R8G8B8A8_INT:
	case ETextureFormat::R16G16_UNORM:
	case ETextureFormat::R16G16_FLOAT:
	case ETextureFormat::R16G16_UINT:
	case ETextureFormat::R16G16_SNORM:
	case ETextureFormat::R16G16_INT:
	case ETextureFormat::R32_FLOAT:
	case ETextureFormat::R32_UINT:
	case ETextureFormat::R32_INT:
	case ETextureFormat::D24_UNORM_S8_UINT:
	case ETextureFormat::D32_FLOAT:
	case ETextureFormat::R10G10B10A2_UNORM:
	case ETextureFormat::R11G11B10_UFLOAT:
		return 4;
	case ETextureFormat::R16G16B16A16_UNORM:
	case ETextureFormat::R16G16B16A16_FLOAT:
	case ETextureFormat::R16G16B16A16_UINT:
	case ETextureFormat::R16G16B16A16_SNORM:
	case ETextureFormat::R16G16B16A16_INT:
	case ETextureFormat::R32G32_FLOAT:
	case ETextureFormat::R32G32_UINT:
	case ETextureFormat::R32G32_INT:
	case ETextureFormat::D32_FLOAT_S8_UINT:
		return 8;
	case ETextureFormat::R32G32B32A32_FLOAT:
	case ETextureFormat::R32G32B32A32_UINT:
	case ETextureFormat::R32G32B32A32_INT:
		return 16;
	default:
		return 4;
	}
}

constexpr bool IsSRGBFormat(ETextureFormat format) noexcept
{
	switch (format)
	{
	case ETextureFormat::R8G8B8A8_UNORM_SRGB:
	case ETextureFormat::B8G8R8A8_UNORM_SRGB:
	case ETextureFormat::BC1_RGBA_UNORM_SRGB:
	case ETextureFormat::BC2_RGBA_UNORM_SRGB:
	case ETextureFormat::BC3_RGBA_UNORM_SRGB:
	case ETextureFormat::BC7_RGBA_UNORM_SRGB:
	case ETextureFormat::ASTC_4x4_UNORM_SRGB:
	case ETextureFormat::ASTC_5x4_UNORM_SRGB:
	case ETextureFormat::ASTC_5x5_UNORM_SRGB:
	case ETextureFormat::ASTC_6x5_UNORM_SRGB:
	case ETextureFormat::ASTC_6x6_UNORM_SRGB:
	case ETextureFormat::ASTC_8x5_UNORM_SRGB:
	case ETextureFormat::ASTC_8x6_UNORM_SRGB:
	case ETextureFormat::ASTC_8x8_UNORM_SRGB:
	case ETextureFormat::ASTC_10x5_UNORM_SRGB:
	case ETextureFormat::ASTC_10x6_UNORM_SRGB:
	case ETextureFormat::ASTC_10x8_UNORM_SRGB:
	case ETextureFormat::ASTC_10x10_UNORM_SRGB:
	case ETextureFormat::ASTC_12x10_UNORM_SRGB:
	case ETextureFormat::ASTC_12x12_UNORM_SRGB:
		return true;
	default:
		return false;
	}
}

END