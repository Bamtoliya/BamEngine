#include "IBLManager.h"
#include "Logger.h"
#include "RHI.h"
#include "RHITexture.h"
#include "Scene.h"
#include "SkyAtmosphereComponent.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <unordered_map>

namespace Engine
{
	namespace
	{
		constexpr uint32 FaceCount = 6;
		constexpr uint32 CaptureSize = 128;
		constexpr uint32 SkyTransmittanceSlot = MAX_MATERIAL_TEXTURE_SLOTS + 12;
		constexpr uint32 SkyMultipleScatteringSlot = MAX_MATERIAL_TEXTURE_SLOTS + 13;
		constexpr uint32 DiffuseSize = 16;
		constexpr uint32 SpecularSize = 64;
		constexpr uint32 SpecularMips = 6;
		constexpr uint32 StaticDiffuseSize = 32;
		constexpr uint32 StaticSpecularSize = 128;
		constexpr uint32 StaticSpecularMips = 7;
		constexpr double MovingCloudRefreshSeconds = 1.0;
		constexpr double BlendSeconds = 0.35;

		constexpr f32 BlendWeight(double elapsed, double dt)
		{
			return elapsed >= BlendSeconds ? 1.0f :
				static_cast<f32>(std::clamp(dt / (BlendSeconds - elapsed), 0.0, 1.0));
		}
		static_assert(BlendWeight(0.0, 0.0) == 0.0f && BlendWeight(0.0, -1.0) == 0.0f);
		static_assert(BlendWeight(0.0, BlendSeconds / 2.0) == 0.5f);
		static_assert(BlendWeight(BlendSeconds / 2.0, BlendSeconds / 2.0) == 1.0f);
		static_assert(BlendWeight(BlendSeconds, 0.0) == 1.0f && BlendWeight(0.0, 1.0) == 1.0f);

		using IblTexture = std::shared_ptr<RHITexture>;

		struct IblMaps
		{
			IblTexture Irradiance;
			IblTexture Prefiltered;
		};

		struct DynamicSkyState
		{
			IblTexture Capture;
			IblMaps Staging;
			IblMaps Published;
			IblMaps BlendOutput;
			double BlendElapsed = BlendSeconds;
			SkyAtmosphereData CapturedSky;
			double CapturedTime = 0.0;
			double LastFrameTime = -1.0;
			uint32 NextFace = 0;
			bool Failed = false;
		};

		struct CaptureParams
		{
			uint32 Face;
			f32 Time;
			uint32 Padding[2]{};
		};
		struct FilterParams
		{
			f32 Roughness;
			uint32 Diffuse;
			f32 Blend = 0.0f;
			uint32 Mip = 0;
		};
		static_assert(sizeof(CaptureParams) == 16 && offsetof(CaptureParams, Time) == 4 && sizeof(FilterParams) == 16);
		static_assert(offsetof(FilterParams, Blend) == 8 && offsetof(FilterParams, Mip) == 12);

		IblTexture CreateSkyCube(RHI& rhi, uint32 size, uint32 mips)
		{
			RHITextureDesc desc{};
			desc.width = desc.height = size;
			desc.arraySize = FaceCount;
			desc.mipLevels = mips;
			desc.format = ETextureFormat::R16G16B16A16_FLOAT;
			desc.dimension = ETextureDimension::TextureCube;
			desc.usage = ETextureUsage::Sampler | ETextureUsage::ComputeReadWrite;
			auto* texture = rhi.CreateTexture(desc);
			if (!texture) return {};
			return IblTexture(texture, [](RHITexture* value) { Safe_Release(value); });
		}

		bool SkyChanged(const SkyAtmosphereData& a, const SkyAtmosphereData& b, f32 thresholdDegrees)
		{
			const f32 threshold = std::isfinite(thresholdDegrees) ? std::clamp(thresholdDegrees, 0.1f, 45.0f) : 1.0f;
			const f32 cosineThreshold = std::cos(glm::radians(threshold));
			return glm::dot(a.SunDirection, b.SunDirection) < cosineThreshold ||
				glm::dot(a.MoonDirection, b.MoonDirection) < cosineThreshold ||
				glm::dot(a.MoonTangent, b.MoonTangent) < cosineThreshold ||
				a.SunColor != b.SunColor || a.SunIntensity != b.SunIntensity || a.SkyIntensity != b.SkyIntensity ||
				a.SunSize != b.SunSize || a.SkyRadianceScale != b.SkyRadianceScale || a.GroundColor != b.GroundColor ||
				a.MoonColor != b.MoonColor || a.MoonIntensity != b.MoonIntensity || a.MoonPhaseLight != b.MoonPhaseLight ||
				a.MoonAngularRadius != b.MoonAngularRadius || a.MoonDiscIntensity != b.MoonDiscIntensity ||
				a.MoonHaloRadius != b.MoonHaloRadius || a.MoonHaloIntensity != b.MoonHaloIntensity ||
				a.UseTransmittanceLut != b.UseTransmittanceLut || a.UseMultipleScatteringLut != b.UseMultipleScatteringLut ||
				a.Cloud.EnableClouds != b.Cloud.EnableClouds || (b.Cloud.EnableClouds != 0u && a.Cloud != b.Cloud);
		}

		bool CaptureSkyFace(RHI& rhi, RHIPipeline* pipeline, RHISampler* sampler, const DynamicSkyState& state,
			RHITexture* cloudShape, RHITexture* cloudWeather, RHITexture* transmittanceLut, RHITexture* multipleScatteringLut)
		{
			const bool useClouds = state.CapturedSky.Cloud.EnableClouds != 0u;
			assert(!useClouds || (cloudShape && cloudWeather));
			assert(state.CapturedSky.UseTransmittanceLut == 0u || transmittanceLut);
			assert(state.CapturedSky.UseMultipleScatteringLut == 0u || multipleScatteringLut);

			const CaptureParams params{ state.NextFace, static_cast<f32>(state.CapturedTime) };
			return IsSuccess(rhi.BindPipeline(pipeline)) &&
				IsSuccess(rhi.BindSampler(sampler)) &&
				IsSuccess(rhi.BindTexture(useClouds ? cloudShape : nullptr, 0)) &&
				IsSuccess(rhi.BindTexture(useClouds ? cloudWeather : nullptr, 1)) &&
				IsSuccess(rhi.BindTexture(state.CapturedSky.UseTransmittanceLut ? transmittanceLut : nullptr, SkyTransmittanceSlot)) &&
				IsSuccess(rhi.BindTexture(state.CapturedSky.UseMultipleScatteringLut ? multipleScatteringLut : nullptr, SkyMultipleScatteringSlot)) &&
				IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 2)) &&
				IsSuccess(rhi.BindConstantBuffer(&state.CapturedSky, sizeof(state.CapturedSky), 3)) &&
				IsSuccess(rhi.BindComputeStorageTexture(state.Capture.get(), 0)) &&
				IsSuccess(rhi.Dispatch(CaptureSize / 8, CaptureSize / 8, 1));
		}

		bool FilterSky(RHI& rhi, RHIPipeline* pipeline, RHISampler* sampler, const DynamicSkyState& state)
		{
			if (IsFailure(rhi.BindPipeline(pipeline)) ||
				IsFailure(rhi.BindTextureSampler(state.Capture.get(), sampler, 0)))
				return false;

			const auto filter = [&](RHITexture* output, uint32 mip, const FilterParams& params)
				{
					const uint32 side = output->GetWidth() >> mip;
					return IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 2)) &&
						IsSuccess(rhi.BindComputeStorageTexture(output, 0, mip)) &&
						IsSuccess(rhi.Dispatch((side + 7) / 8, (side + 7) / 8, FaceCount));
				};
			if (!filter(state.Staging.Irradiance.get(), 0, { 0.0f, 1u }))
				return false;

			for (uint32 mip = 0; mip < SpecularMips; ++mip)
			{
				const f32 roughness = static_cast<f32>(mip) / (SpecularMips - 1);
				if (!filter(state.Staging.Prefiltered.get(), mip, { roughness, 0u }))
					return false;
			}
			return true;
		}

		bool BlendSky(RHI& rhi, RHIPipeline* pipeline, RHISampler* sampler, DynamicSkyState& state, f32 weight)
		{
			if (!state.BlendOutput.Irradiance) state.BlendOutput.Irradiance = CreateSkyCube(rhi, DiffuseSize, 1);
			if (!state.BlendOutput.Prefiltered) state.BlendOutput.Prefiltered = CreateSkyCube(rhi, SpecularSize, SpecularMips);
			if (!state.BlendOutput.Irradiance || !state.BlendOutput.Prefiltered || IsFailure(rhi.BindPipeline(pipeline)))
				return false;
			const auto blend = [&](const IblTexture& previous, const IblTexture& target, const IblTexture& output, uint32 mips)
			{
				if (IsFailure(rhi.BindTextureSampler(previous.get(), sampler, 0)) ||
					IsFailure(rhi.BindTexture(target.get(), 1))) return false;
				for (uint32 mip = 0; mip < mips; ++mip)
				{
					const FilterParams params{ 0.0f, 2u, weight, mip };
					const uint32 side = output->GetWidth() >> mip;
					if (IsFailure(rhi.BindConstantBuffer(&params, sizeof(params), 2)) ||
						IsFailure(rhi.BindComputeStorageTexture(output.get(), 0, mip)) ||
						IsFailure(rhi.Dispatch((side + 7) / 8, (side + 7) / 8, FaceCount))) return false;
				}
				return true;
			};
			const bool ok = blend(state.Published.Irradiance, state.Staging.Irradiance, state.BlendOutput.Irradiance, 1) &&
				blend(state.Published.Prefiltered, state.Staging.Prefiltered, state.BlendOutput.Prefiltered, SpecularMips);
			(void)rhi.BindTexture(nullptr, 0);
			(void)rhi.BindTexture(nullptr, 1);
			(void)rhi.BindComputeStorageTexture(nullptr, 0);
			if (ok) std::swap(state.Published, state.BlendOutput);
			return ok;
		}
		struct StaticIblEntry
		{
			uint32 SourceWidth = 0;
			uint32 SourceHeight = 0;
			uint32 SourceMips = 0;
			IblMaps Maps;
			bool Failed = false;
		};

		std::unordered_map<const RHITexture*, StaticIblEntry>& StaticIblCache()
		{
			static std::unordered_map<const RHITexture*, StaticIblEntry> cache;
			return cache;
		}
	}

	void IBLManager::ClearStaticIblCache()
	{
		StaticIblCache().clear();
	}

	DynamicSkyIblMaps IBLManager::GetOrConvolveStaticIbl(RHI& rhi, RHITexture* sourceCube, RHIPipeline* filter, RHISampler* sampler)
	{
		if (!sourceCube || !filter || !sampler || sourceCube->GetDimension() != ETextureDimension::TextureCube)
			return {};

		auto& cache = StaticIblCache();
		const uint32 srcWidth = sourceCube->GetWidth();
		const uint32 srcHeight = sourceCube->GetHeight();
		const uint32 srcMips = sourceCube->GetMipLevels();
		if (auto it = cache.find(sourceCube); it != cache.end() &&
			it->second.SourceWidth == srcWidth && it->second.SourceHeight == srcHeight && it->second.SourceMips == srcMips)
		{
			if (it->second.Failed) return {};
			return { it->second.Maps.Irradiance.get(), it->second.Maps.Prefiltered.get() };
		}

		StaticIblEntry& entry = cache[sourceCube];
		entry.SourceWidth = srcWidth;
		entry.SourceHeight = srcHeight;
		entry.SourceMips = srcMips;
		entry.Failed = false;
		entry.Maps.Irradiance = CreateSkyCube(rhi, StaticDiffuseSize, 1);
		entry.Maps.Prefiltered = CreateSkyCube(rhi, StaticSpecularSize, StaticSpecularMips);
		if (!entry.Maps.Irradiance || !entry.Maps.Prefiltered)
		{
			entry.Failed = true;
			entry.Maps = {};
			ENGINE_LOG_ERROR("Static IBL textures could not be created.");
			return {};
		}

		rhi.BeginPassMetrics(L"StaticIblConvolve");
		bool ok = IsSuccess(rhi.BindPipeline(filter)) && IsSuccess(rhi.BindTextureSampler(sourceCube, sampler, 0));
		const auto filterCube = [&](RHITexture* output, uint32 mip, const FilterParams& params) -> bool
		{
			const uint32 side = std::max(1u, output->GetWidth() >> mip);
			return IsSuccess(rhi.BindConstantBuffer(&params, sizeof(params), 2)) &&
				IsSuccess(rhi.BindComputeStorageTexture(output, 0, mip)) &&
				IsSuccess(rhi.Dispatch((side + 7) / 8, (side + 7) / 8, FaceCount));
		};
		if (ok)
			ok = filterCube(entry.Maps.Irradiance.get(), 0, { 0.0f, 1u });
		for (uint32 mip = 0; ok && mip < StaticSpecularMips; ++mip)
		{
			const f32 roughness = static_cast<f32>(mip) / static_cast<f32>(StaticSpecularMips - 1);
			ok = filterCube(entry.Maps.Prefiltered.get(), mip, { roughness, 0u });
		}
		(void)rhi.BindTexture(nullptr, 0);
		(void)rhi.BindComputeStorageTexture(nullptr, 0);
		rhi.EndPassMetrics();

		if (!ok)
		{
			entry.Failed = true;
			entry.Maps = {};
			ENGINE_LOG_ERROR("Static IBL GPU convolution failed.");
			return {};
		}
		return { entry.Maps.Irradiance.get(), entry.Maps.Prefiltered.get() };
	}

	DynamicSkyIblMaps IBLManager::UpdateDynamicSky(RHI& rhi, Scene& scene, const SkyAtmosphereData& sky,
		f32 thresholdDegrees, double frameTime, RHIPipeline* capture, RHIPipeline* filter, RHISampler* sampler,
		RHITexture* cloudShape, RHITexture* cloudWeather, RHITexture* transmittanceLut, RHITexture* multipleScatteringLut)
	{
		if (!capture || !filter || !sampler || !std::isfinite(frameTime)) return {};
		auto& context = scene.GetRegistry().ctx();
		auto* existing = context.find<DynamicSkyState>();
		auto& state = existing ? *existing : context.emplace<DynamicSkyState>();
		const auto published = [&]() -> DynamicSkyIblMaps
			{
				return { state.Published.Irradiance.get(), state.Published.Prefiltered.get() };
			};
		if (state.Failed || state.LastFrameTime == frameTime) return published();
		const double dt = state.LastFrameTime >= 0.0 ? std::max(0.0, frameTime - state.LastFrameTime) : 0.0;
		state.LastFrameTime = frameTime;
		if (state.BlendElapsed < BlendSeconds && dt > 0.0)
		{
			const f32 weight = BlendWeight(state.BlendElapsed, dt);
			rhi.BeginPassMetrics(L"DynamicSkyIBLBlend");
			const bool ok = BlendSky(rhi, filter, sampler, state, weight);
			rhi.EndPassMetrics();
			if (!ok)
			{
				state.Failed = true;
				ENGINE_LOG_ERROR("Dynamic sky IBL blending failed; retaining the last published maps.");
				return published();
			}
			state.BlendElapsed = std::min(BlendSeconds, state.BlendElapsed + dt);
		}

		const bool cloudTexturesReady = cloudShape && cloudWeather;
		const uint32 useTransmittance = transmittanceLut ? sky.UseTransmittanceLut : 0u;
		const uint32 useMultipleScattering = useTransmittance && multipleScatteringLut ? sky.UseMultipleScatteringLut : 0u;
		if (state.NextFace != 0 &&
			((!cloudTexturesReady && state.CapturedSky.Cloud.EnableClouds != 0u) ||
			 state.CapturedSky.UseTransmittanceLut != useTransmittance ||
			 state.CapturedSky.UseMultipleScatteringLut != useMultipleScattering))
			state.NextFace = 0;

		if (state.NextFace == 0)
		{
			SkyAtmosphereData captureSky = sky;
			captureSky.UseTransmittanceLut = useTransmittance;
			captureSky.UseMultipleScatteringLut = useMultipleScattering;
			auto& cloud = captureSky.Cloud;
			cloud.CloudDebugView = 0;
			cloud.DebugViewStepMeters = 100.0f;
			cloud.DebugLightStepMeters = 100.0f;
			if (!cloudTexturesReady || cloud.CloudCoverage <= 0.0f || cloud.CloudDensity <= 0.0f ||
				cloud.LayerHeight <= 0.0f || cloud.TracingMaxDistance <= 0.0f || cloud.ExtinctionFactor <= 0.0f)
				cloud.EnableClouds = 0u;

			const bool movingClouds = cloud.EnableClouds != 0u &&
				(cloud.MorphSpeed != 0.0f || (cloud.WindSpeed != 0.0f && glm::length(cloud.WindDirection) > 0.0f));
			const bool refreshClouds = movingClouds &&
				(frameTime < state.CapturedTime || frameTime - state.CapturedTime >= MovingCloudRefreshSeconds);
			if (state.Published.Irradiance && !refreshClouds && !SkyChanged(state.CapturedSky, captureSky, thresholdDegrees))
				return published();

			if (!state.Capture) state.Capture = CreateSkyCube(rhi, CaptureSize, 1);
			if (!state.Staging.Irradiance) state.Staging.Irradiance = CreateSkyCube(rhi, DiffuseSize, 1);
			if (!state.Staging.Prefiltered) state.Staging.Prefiltered = CreateSkyCube(rhi, SpecularSize, SpecularMips);
			if (!state.Capture || !state.Staging.Irradiance || !state.Staging.Prefiltered)
			{
				state.Failed = true;
				ENGINE_LOG_ERROR("Dynamic sky IBL textures could not be created.");
				return published();
			}
			state.CapturedSky = captureSky;
			state.CapturedTime = frameTime;
		}

		rhi.BeginPassMetrics(L"DynamicSkyIBL");
		const uint32 face = state.NextFace;
		const bool captured = CaptureSkyFace(rhi, capture, sampler, state, cloudShape, cloudWeather, transmittanceLut, multipleScatteringLut);
		bool ok = captured;
		if (captured && ++state.NextFace == FaceCount)
		{
			ok = FilterSky(rhi, filter, sampler, state);
			if (ok)
			{
				if (!state.Published.Irradiance) std::swap(state.Published, state.Staging);
				else state.BlendElapsed = 0.0;
			}
			state.NextFace = 0;
		}
		(void)rhi.BindTexture(nullptr, 0);
		(void)rhi.BindTexture(nullptr, 1);
		(void)rhi.BindTexture(nullptr, SkyTransmittanceSlot);
		(void)rhi.BindTexture(nullptr, SkyMultipleScatteringSlot);
		(void)rhi.BindComputeStorageTexture(nullptr, 0);
		rhi.EndPassMetrics();
		if (!ok)
		{
			state.Failed = true;
			if (captured)
				ENGINE_LOG_ERROR("Dynamic sky IBL filtering failed after completing all faces.");
			else
				ENGINE_LOG_ERROR("Dynamic sky IBL capture failed on face {} of {}.", face + 1, FaceCount);
		}
		return published();
	}
}
