#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "ResourceHandle.h"
#include "Texture.h"
#include <array>
#include <filesystem>
#include <memory>

BEGIN(Engine)

class RHI;
class RHIPipeline;
class RHISampler;
class RHITexture;
class Scene;
struct SkyAtmosphereData;

struct DynamicSkyIblMaps
{
	RHITexture* Irradiance = nullptr;
	RHITexture* Prefiltered = nullptr;
};

CLASS()
class ENGINE_API IBLManager final
{
public:
	static IBLManager& Get();

	// Split-Sum PBR용 256x256 2D BRDF LUT 텍스처 반환 (최초 호출 시 프로시저럴 생성 및 캐싱)
	Texture* GetDefaultBRDFLUT();

	// 절차적 BRDF 적분 계산 함수 (Karis 2013 중요도 샘플링, 단위 테스트 및 생성기 공용)
	static vec2 IntegrateBRDF(float NdotV, float roughness, uint32 numSamples = 1024);

	// Equirectangular HDR(RGB32F) 이미지를 DirectX LH 6면 R16G16B16A16_FLOAT 큐브맵(밉체인 포함)으로 변환한다.
	static bool ConvertEquirectangularToCubemap(const float* srcRGB, uint32 srcWidth, uint32 srcHeight,
		uint32 faceSize, bool generateMips, TextureBinaryHeader& outHeader, std::vector<uint8>& outPixels);

	// DirectX LH 6면(+X,-X,+Y,-Y,+Z,-Z) R16G16B16A16_FLOAT 선형 HDR 이미지를 Equirectangular RGB32F로 역투영 변환한다.
	static bool ConvertCubemapFacesToEquirectangular(const std::array<const uint8*, 6>& faceRGBA16F,
		uint32 faceSize, uint32 outWidth, uint32 outHeight, std::vector<float>& outRGB);

	// DirectX LH 6면(+X,-X,+Y,-Y,+Z,-Z) RGB32F 선형 HDR 이미지를 Equirectangular RGB32F로 역투영 변환한다.
	static bool ConvertCubemapFacesToEquirectangular(const std::array<const float*, 6>& faceRGB32F,
		uint32 faceSize, uint32 outWidth, uint32 outHeight, std::vector<float>& outRGB);

	// Equirectangular RGB32F 선형 HDR 데이터를 UTF-8/한글 경로에 안전하게 Radiance .hdr 파일로 저장한다.
	static bool SaveEquirectangularHDR(const std::filesystem::path& outputPath, const float* rgb32f,
		uint32 width, uint32 height);

	// Captures at most one face per scene per frame. Returns the last complete pair.
	DynamicSkyIblMaps UpdateDynamicSky(RHI& rhi, Scene& scene, const SkyAtmosphereData& sky, f32 thresholdDegrees,
		double frameTime, RHIPipeline* capture, RHIPipeline* filter, RHISampler* sampler,
		RHITexture* cloudShape, RHITexture* cloudWeather, RHITexture* transmittanceLut, RHITexture* multipleScatteringLut);

	// 정적 환경 큐브맵(.hdr 등)에서 Irradiance(32^2) + GGX Prefiltered(128^2, 7 mips)를 GPU로 1회 컨볼루션해 캐싱한다.
	DynamicSkyIblMaps GetOrConvolveStaticIbl(RHI& rhi, RHITexture* sourceCube, RHIPipeline* filter, RHISampler* sampler);

	// 리소스 해제
	void Free();

private:
	IBLManager() = default;
	~IBLManager() { Free(); }

	Texture* GenerateBRDFLUT(uint32 size, RHI* rhi);
	void ClearStaticIblCache();

private:
	ResourceHandle<Texture> m_DefaultBRDFLUTHandle;
	std::unique_ptr<Texture> m_HeadlessBRDFLUT;
};

END
