#include "AtmosphereTransmittance.h"
#include "RHI.h"
#include "ResourceManager.h"
#include "Texture.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <numbers>
#include <glm/exponential.hpp>
#include <glm/gtc/packing.hpp>
#include <vector>

namespace
{
	using namespace Engine;
	using glm::dvec3;
	constexpr uint32 LutWidth = 256;
	constexpr uint32 LutHeight = 64;
	constexpr uint32 MultipleScatteringSize = 32;
	// Match the atmosphere parameters in atmosphereSkyRadiance.hlsli.
	constexpr double GroundRadius = 6360000.0;
	constexpr double TopRadius = 6420000.0;
	constexpr double RayleighHeight = 8000.0;
	constexpr double MieHeight = 1200.0;
	constexpr dvec3 RayleighScattering(5.8e-6, 13.5e-6, 33.1e-6);
	constexpr double MieScattering = 2.1e-5;
	constexpr double MieExtinction = MieScattering * 1.11;
	const double TangentDistance = std::sqrt((TopRadius - GroundRadius) * (TopRadius + GroundRadius));
	constexpr wchar_t TransmittanceKey[] = L"Engine://Texture/AtmosphereTransmittanceLut";
	constexpr wchar_t MultipleScatteringKey[] = L"Engine://Texture/AtmosphereMultipleScatteringLut";

	vec3 IntegrateTransmittance(double radius, double zenithCosine, double distance)
	{
		constexpr uint32 IntegrationSteps = 64;
		double rayleighDepth = 0.0;
		double mieDepth = 0.0;
		double previous = 0.0;
		for (uint32 i = 1; i <= IntegrationSteps; ++i)
		{
			const double u = static_cast<double>(i) / IntegrationSteps;
			const double end = distance * u * u;
			const double t = (previous + end) * 0.5;
			const double height = std::max(std::sqrt(radius * radius + t * (2.0 * radius * zenithCosine + t)) - GroundRadius, 0.0);
			rayleighDepth += (end - previous) * std::exp(-height / RayleighHeight);
			mieDepth += (end - previous) * std::exp(-height / MieHeight);
			previous = end;
		}
		return vec3(glm::exp(-RayleighScattering * rayleighDepth - MieExtinction * mieDepth));
	}

	std::vector<vec3> BakeTransmittance()
	{
		// Bruneton/Neyret parameterization puts more texels near the horizon.
		std::vector<vec3> samples(LutWidth * LutHeight);
		for (uint32 y = 0; y < LutHeight; ++y)
		{
			const double rho = TangentDistance * y / (LutHeight - 1);
			const double radius = std::sqrt(GroundRadius * GroundRadius + rho * rho);
			const double minDistance = TopRadius - radius;
			for (uint32 x = 0; x < LutWidth; ++x)
			{
				const double distance = std::lerp(minDistance, TangentDistance + rho, static_cast<double>(x) / (LutWidth - 1));
				const double zenithCosine = distance > 0.0
					? std::clamp(((TopRadius - radius) * (TopRadius + radius) - distance * distance) / (2.0 * radius * distance), -1.0, 1.0)
					: 1.0;
				samples[y * LutWidth + x] = IntegrateTransmittance(radius, zenithCosine, distance);
			}
		}
		return samples;
	}

	const std::vector<vec3>& TransmittanceSamples()
	{
		static const auto samples = BakeTransmittance();
		return samples;
	}

	double DistanceToTop(double radius, double alongRay)
	{
		return std::sqrt(alongRay * alongRay + (TopRadius - radius) * (TopRadius + radius)) - alongRay;
	}

	double DistanceToGround(double radius, double alongRay)
	{
		const double discriminant = alongRay * alongRay - (radius - GroundRadius) * (radius + GroundRadius);
		return alongRay < 0.0 && discriminant >= 0.0 ? std::max(-alongRay - std::sqrt(discriminant), 0.0) : -1.0;
	}

	vec3 SampleTransmittance(const std::vector<vec3>& samples, double radius, double alongRay)
	{
		const double rho = std::sqrt((radius - GroundRadius) * (radius + GroundRadius));
		const double minDistance = TopRadius - radius;
		const double u = (DistanceToTop(radius, alongRay) - minDistance) / (TangentDistance + rho - minDistance);
		const double x = std::clamp(u, 0.0, 1.0) * (LutWidth - 1);
		const double y = std::clamp(rho / TangentDistance, 0.0, 1.0) * (LutHeight - 1);
		const auto x0 = static_cast<uint32>(x);
		const auto y0 = static_cast<uint32>(y);
		const auto x1 = std::min(x0 + 1, LutWidth - 1);
		const auto y1 = std::min(y0 + 1, LutHeight - 1);
		const auto fx = static_cast<float>(x - x0);
		const auto fy = static_cast<float>(y - y0);
		return glm::mix(glm::mix(samples[y0 * LutWidth + x0], samples[y0 * LutWidth + x1], fx),
			glm::mix(samples[y1 * LutWidth + x0], samples[y1 * LutWidth + x1], fx), fy);
	}

	std::vector<vec3> BakeMultipleScattering()
	{
		constexpr uint32 DirectionCount = 32;
		constexpr uint32 StepCount = 24;
		constexpr double IsotropicPhase = 1.0 / (4.0 * std::numbers::pi);
		// shortcut: no ground bounce, include it when terrain albedo is a bake input.
		const auto& transmittance = TransmittanceSamples();
		std::vector<vec3> samples(MultipleScatteringSize * MultipleScatteringSize);
		for (uint32 y = 0; y < MultipleScatteringSize; ++y)
		{
			const double radius = std::lerp(GroundRadius, TopRadius, static_cast<double>(y) / (MultipleScatteringSize - 1));
			const dvec3 origin(0.0, radius, 0.0);
			for (uint32 x = 0; x < MultipleScatteringSize; ++x)
			{
				// Signed square puts more samples near the horizon.
				const double s = 2.0 * x / (MultipleScatteringSize - 1) - 1.0;
				const double sunCos = s * std::abs(s);
				const dvec3 sunDirection(std::sqrt(1.0 - sunCos * sunCos), sunCos, 0.0);
				dvec3 secondOrder(0.0);
				dvec3 response(0.0);
				for (uint32 i = 0; i < DirectionCount; ++i)
				{
					const double cosZenith = 1.0 - 2.0 * (i + 0.5) / DirectionCount;
					const double sinZenith = std::sqrt(1.0 - cosZenith * cosZenith);
					const double azimuth = i * 2.399963229728653;
					const dvec3 direction(sinZenith * std::cos(azimuth), cosZenith, sinZenith * std::sin(azimuth));
					const double ground = DistanceToGround(radius, radius * cosZenith);
					const double distance = ground >= 0.0 ? ground : DistanceToTop(radius, radius * cosZenith);
					if (distance <= 0.0) continue;
					dvec3 viewTransmittance(1.0);
					double previous = 0.0;
					for (uint32 step = 1; step <= StepCount; ++step)
					{
						const double u = static_cast<double>(step) / StepCount;
						const double end = distance * u * u;
						const dvec3 samplePosition = origin + direction * ((previous + end) * 0.5);
						const double sampleRadius = std::clamp(glm::length(samplePosition), GroundRadius, TopRadius);
						const double height = sampleRadius - GroundRadius;
						const double mieDensity = std::exp(-height / MieHeight);
						const dvec3 rayleigh = RayleighScattering * std::exp(-height / RayleighHeight);
						const dvec3 scattering = rayleigh + MieScattering * mieDensity;
						const dvec3 extinction = rayleigh + MieExtinction * mieDensity;
						const dvec3 segmentTransmittance = glm::exp(-extinction * (end - previous));
						const dvec3 segmentResponse = viewTransmittance * (scattering / extinction) * (1.0 - segmentTransmittance);
						response += segmentResponse;
						const double alongSun = glm::dot(samplePosition, sunDirection);
						if (DistanceToGround(sampleRadius, alongSun) < 0.0)
						{
							const dvec3 sunlight(SampleTransmittance(transmittance, sampleRadius, alongSun));
							secondOrder += segmentResponse * sunlight * IsotropicPhase;
						}
						viewTransmittance *= segmentTransmittance;
						previous = end;
					}
				}
				// Average over the sphere, then sum the higher orders as a geometric series.
				response /= static_cast<double>(DirectionCount);
				assert(glm::all(glm::lessThan(response, dvec3(1.0))));
				samples[y * MultipleScatteringSize + x] = vec3(secondOrder / static_cast<double>(DirectionCount) /
					glm::max(dvec3(1.0) - response, dvec3(1e-4)));
			}
		}
		return samples;
	}

	const std::vector<vec3>& MultipleScatteringSamples()
	{
		static const auto samples = BakeMultipleScattering();
		return samples;
	}

	RHITexture* GetLut(RHI& rhi, const wchar_t* key, uint32 width, uint32 height, const std::vector<vec3>& (*getSamples)())
	{
		if (!ResourceManager::IsCreated()) return nullptr;
		auto& resources = ResourceManager::Get();
		if (auto* cached = resources.GetResourceHandle<Texture>(key).Get())
			return cached->GetRHITexture();

		const auto& samples = getSamples();
		std::vector<uint32> pixels;
		pixels.reserve(samples.size() * 2);
		for (const vec3& sample : samples)
		{
			pixels.push_back(glm::packHalf2x16(vec2(sample.r, sample.g)));
			pixels.push_back(glm::packHalf2x16(vec2(sample.b, 1.0f)));
		}

		RHITextureDesc desc{};
		desc.width = width;
		desc.height = height;
		desc.format = ETextureFormat::R16G16B16A16_FLOAT;
		desc.dimension = ETextureDimension::Texture2D;
		desc.usage = ETextureUsage::Sampler;
		desc.data = pixels.data();
		desc.dataSize = static_cast<uint32>(pixels.size() * sizeof(uint32));
		auto* generated = rhi.CreateTexture(desc);
		if (!generated) return nullptr;
		const auto handle = resources.AddResource<Texture>(key, Texture::CreateFromRHITexture(generated, key));
		const auto* texture = handle.Get();
		return texture ? texture->GetRHITexture() : nullptr;
	}
}

Engine::RHITexture* Engine::GetAtmosphereTransmittanceLut(RHI& rhi)
{
	return GetLut(rhi, TransmittanceKey, LutWidth, LutHeight, TransmittanceSamples);
}

Engine::RHITexture* Engine::GetAtmosphereMultipleScatteringLut(RHI& rhi)
{
	return GetLut(rhi, MultipleScatteringKey, MultipleScatteringSize, MultipleScatteringSize, MultipleScatteringSamples);
}

Engine::vec3 Engine::SampleAtmosphereTransmittance(f32 sunCosZenith, f32 altitudeMeters)
{
	const double radius = std::clamp(GroundRadius + static_cast<double>(std::max(altitudeMeters, 0.0f)), GroundRadius, TopRadius - 1.0);
	const double alongRay = std::clamp(static_cast<double>(sunCosZenith), -1.0, 1.0);
	if (DistanceToGround(radius, alongRay) >= 0.0)
		return vec3(0.0f);
	return SampleTransmittance(TransmittanceSamples(), radius, alongRay);
}
