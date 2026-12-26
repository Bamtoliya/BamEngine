#include "RiverFlowFieldBaker.h"

#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "Functions.h"
#include "RHI.h"
#include "RHITexture.h"
#include "RenderDomainHooks.h"
#include "Scene.h"
#include "SplineComponent.h"
#include "SplineCurve.h"
#include "WaterBodyComponent.h"
#include "WorldTransformComponent.h"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace Engine
{
	namespace RiverFlowDetail
	{
		constexpr uint32 kMinResolution = 32u;
		constexpr uint32 kMaxResolution = 512u;
		constexpr f32 kMinSpanMeters = 8.0f;
		constexpr f32 kMaxSpanMeters = 1024.0f;
		constexpr f32 kMaxBakedSpeed = 32.0f;
		constexpr uint64 kFnvOffset = 14695981039346656037ull;
		constexpr uint64 kFnvPrime = 1099511628211ull;

		inline void HashMix(uint64& sig, uint64 v) noexcept
		{
			sig ^= v;
			sig *= kFnvPrime;
		}

		inline void HashFloat(uint64& sig, f32 f) noexcept
		{
			uint32 bits = 0u;
			std::memcpy(&bits, &f, sizeof(bits));
			HashMix(sig, static_cast<uint64>(bits));
		}

		inline f32 ExtractHorizontalScale(const mat4& worldMatrix) noexcept
		{
			const f32 sx = glm::length(vec2(worldMatrix[0].x, worldMatrix[0].z));
			const f32 sz = glm::length(vec2(worldMatrix[2].x, worldMatrix[2].z));
			const f32 avg = 0.5f * (sx + sz);
			return (std::isfinite(avg) && avg > 1.0e-3f) ? avg : 1.0f;
		}

		struct BakedSegment
		{
			vec2 A{ 0.0f };
			vec2 B{ 0.0f };
			vec2 DirXZ{ 0.0f, 1.0f };
			f32 Speed = 0.0f;
			f32 HalfWidth = 4.0f;
		};

		inline uint64 ComputePathsSignature(std::span<const RiverFlowPathDesc> paths, const RiverFlowFieldConfig& cfg) noexcept
		{
			uint64 sig = kFnvOffset;
			HashMix(sig, static_cast<uint64>(cfg.Resolution));
			HashFloat(sig, cfg.MaxDomainSpan);
			HashFloat(sig, cfg.PaddingMeters);
			HashMix(sig, static_cast<uint64>(paths.size()));
			for (const RiverFlowPathDesc& path : paths)
			{
				HashFloat(sig, path.Width);
				HashFloat(sig, path.FlowSpeed);
				HashFloat(sig, path.SlopeFlowBoost);
				HashMix(sig, static_cast<uint64>(path.Subdivisions));
				HashMix(sig, path.Closed ? 1ull : 0ull);
				HashMix(sig, path.ConformToTerrain ? 1ull : 0ull);
				HashMix(sig, static_cast<uint64>(path.ControlPoints.size()));
				for (int c = 0; c < 4; ++c)
					for (int r = 0; r < 4; ++r)
						HashFloat(sig, path.WorldMatrix[c][r]);
				for (const vec3& pt : path.ControlPoints)
				{
					HashFloat(sig, pt.x);
					HashFloat(sig, pt.y);
					HashFloat(sig, pt.z);
				}
			}
			return sig;
		}
	}

	RiverFlowFieldBaker::~RiverFlowFieldBaker()
	{
		Shutdown();
	}

	RiverFlowFieldConfig RiverFlowFieldBaker::SanitizeConfig(const RiverFlowFieldConfig& config) noexcept
	{
		using namespace RiverFlowDetail;
		RiverFlowFieldConfig out = config;
		out.Resolution = std::clamp(config.Resolution, kMinResolution, kMaxResolution);
		out.MaxDomainSpan = (std::isfinite(config.MaxDomainSpan) && config.MaxDomainSpan >= kMinSpanMeters)
			? std::clamp(config.MaxDomainSpan, kMinSpanMeters, kMaxSpanMeters) : 256.0f;
		out.PaddingMeters = (std::isfinite(config.PaddingMeters) && config.PaddingMeters >= 0.0f)
			? std::clamp(config.PaddingMeters, 0.0f, 64.0f) : 8.0f;
		out.RecenterFraction = (std::isfinite(config.RecenterFraction))
			? std::clamp(config.RecenterFraction, 0.05f, 0.45f) : 0.20f;
		return out;
	}

	void RiverFlowFieldBaker::SetConfig(const RiverFlowFieldConfig& config) noexcept
	{
		const RiverFlowFieldConfig sanitized = SanitizeConfig(config);
		if (sanitized.Resolution != m_Config.Resolution ||
			sanitized.MaxDomainSpan != m_Config.MaxDomainSpan ||
			sanitized.PaddingMeters != m_Config.PaddingMeters ||
			sanitized.RecenterFraction != m_Config.RecenterFraction)
		{
			m_Config = sanitized;
			m_Signature = 0ull;
		}
	}

	void RiverFlowFieldBaker::Shutdown()
	{
		Safe_Release(m_Texture);
		m_GpuResolution = 0u;
		m_VelocityGrid.clear();
		m_VelocityGrid.shrink_to_fit();
		m_Domain = vec4(0.0f);
		m_Signature = 0ull;
		m_LastRegistry = nullptr;
		m_UsesCameraWindow = false;
		m_Active = false;
		m_Stats = {};
	}

	void RiverFlowFieldBaker::ShutdownWithFlush(const std::function<void()>& beforeGpuMutate)
	{
		if (m_Texture && beforeGpuMutate)
			beforeGpuMutate();
		Shutdown();
	}

	uint32 RiverFlowFieldBaker::GetBindlessIndex(RHI* rhi) const noexcept
	{
		if (!m_Active || !m_Texture || !rhi)
			return RHI::INVALID_BINDLESS_INDEX;
		return rhi->GetBindlessIndex(m_Texture);
	}

	bool RiverFlowFieldBaker::Update(
		RHI* rhi,
		const Scene* scene,
		const vec3& cameraWorldPos,
		bool enabled,
		const std::function<void()>& beforeGpuMutate)
	{
		if (!enabled || !scene)
		{
			if (m_Active || m_Texture || !m_VelocityGrid.empty())
				ShutdownWithFlush(beforeGpuMutate);
			return false;
		}
		return UpdateFromRegistry(rhi, scene->GetRegistry(), cameraWorldPos, enabled, beforeGpuMutate);
	}

	bool RiverFlowFieldBaker::UpdateFromRegistry(
		RHI* rhi,
		const entt::registry& registry,
		const vec3& cameraWorldPos,
		bool enabled,
		const std::function<void()>& beforeGpuMutate)
	{
		using namespace RiverFlowDetail;
		if (!enabled)
		{
			if (m_Active || m_Texture || !m_VelocityGrid.empty())
				ShutdownWithFlush(beforeGpuMutate);
			return false;
		}

		const RiverFlowFieldConfig cfg = SanitizeConfig(m_Config);
		uint64 sig = kFnvOffset;
		HashMix(sig, static_cast<uint64>(cfg.Resolution));
		HashFloat(sig, cfg.MaxDomainSpan);
		HashFloat(sig, cfg.PaddingMeters);

		std::vector<RiverFlowPathDesc> paths;
		auto view = registry.view<const WaterBodyComponent, const SplineComponent, const WorldTransformComponent>();
		for (auto [entity, body, spline, xf] : view.each())
		{
			if (body.BodyType != EWaterBodyType::River)
				continue;
			if (!IsComponentEnabled(registry, entity, body))
				continue;
			if (const auto* flag = registry.try_get<const FlagComponent>(entity))
			{
				if (!flag->IsActiveInHierarchy() || !flag->IsVisibleInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead))
					continue;
			}
			if (!spline.IsValid() || spline.Points.size() < 2u)
				continue;
			if (!std::isfinite(body.RiverWidth) || body.RiverWidth <= 0.01f || !std::isfinite(body.FlowSpeed) || body.FlowSpeed <= 1.0e-4f)
				continue;

			HashMix(sig, static_cast<uint64>(entt::to_integral(entity)));
			HashFloat(sig, body.RiverWidth);
			HashFloat(sig, body.FlowSpeed);
			HashFloat(sig, body.SlopeFlowBoost);
			HashMix(sig, static_cast<uint64>(body.Subdivisions));
			HashMix(sig, body.ConformToTerrain ? 1ull : 0ull);
			HashMix(sig, spline.Closed ? 1ull : 0ull);
			HashMix(sig, static_cast<uint64>(spline.Points.size()));
			for (int c = 0; c < 4; ++c)
				for (int r = 0; r < 4; ++r)
					HashFloat(sig, xf.worldMatrix[c][r]);

			RiverFlowPathDesc desc{};
			desc.WorldMatrix = xf.worldMatrix;
			desc.Width = body.RiverWidth;
			desc.FlowSpeed = body.FlowSpeed;
			desc.SlopeFlowBoost = body.SlopeFlowBoost;
			desc.Subdivisions = body.Subdivisions;
			desc.Closed = spline.Closed;
			desc.ConformToTerrain = body.ConformToTerrain;
			desc.ControlPoints.reserve(spline.Points.size());
			for (const SplinePoint& pt : spline.Points)
			{
				HashFloat(sig, pt.Position.x);
				HashFloat(sig, pt.Position.y);
				HashFloat(sig, pt.Position.z);
				desc.ControlPoints.push_back(pt.Position);
			}
			paths.push_back(std::move(desc));
		}

		// Zero-Cost OFF: 활성 강 수체가 없으면 GPU/CPU 자원 할당 없이 즉시 반환한다.
		if (paths.empty())
		{
			if (m_Active || m_Texture || !m_VelocityGrid.empty())
				ShutdownWithFlush(beforeGpuMutate);
			return false;
		}

		return BakeInternal(paths, sig, cameraWorldPos, rhi, &registry, beforeGpuMutate);
	}

	bool RiverFlowFieldBaker::BakeFromPaths(
		std::span<const RiverFlowPathDesc> paths,
		const vec3& cameraWorldPos,
		RHI* rhi,
		const entt::registry* terrainRegistry,
		const std::function<void()>& beforeGpuMutate)
	{
		if (paths.empty())
		{
			if (m_Active || m_Texture || !m_VelocityGrid.empty())
				ShutdownWithFlush(beforeGpuMutate);
			return false;
		}
		const RiverFlowFieldConfig cfg = SanitizeConfig(m_Config);
		const uint64 sig = RiverFlowDetail::ComputePathsSignature(paths, cfg);
		return BakeInternal(paths, sig, cameraWorldPos, rhi, terrainRegistry, beforeGpuMutate);
	}

	bool RiverFlowFieldBaker::BakeInternal(
		std::span<const RiverFlowPathDesc> paths,
		uint64 signature,
		const vec3& cameraWorldPos,
		RHI* rhi,
		const entt::registry* terrainRegistry,
		const std::function<void()>& beforeGpuMutate)
	{
		using namespace RiverFlowDetail;
		const RiverFlowFieldConfig cfg = SanitizeConfig(m_Config);
		const vec2 camXZ(
			std::isfinite(cameraWorldPos.x) ? cameraWorldPos.x : 0.0f,
			std::isfinite(cameraWorldPos.z) ? cameraWorldPos.z : 0.0f);

		// 서명이 같고 카메라 추종 재중심 조건도 충족하지 않으면 기존 베이크·GPU 텍스처를 그대로 재사용한다.
		if (m_Active && m_Signature == signature && m_LastRegistry == terrainRegistry && m_Stats.Resolution == cfg.Resolution)
		{
			bool needsRecenter = false;
			if (m_UsesCameraWindow && m_Domain.z > 0.0f)
			{
				const vec2 domainCenter = vec2(m_Domain.x, m_Domain.y) + vec2(m_Domain.z * 0.5f);
				needsRecenter = glm::length(camXZ - domainCenter) > (m_Domain.z * cfg.RecenterFraction);
			}
			if (!needsRecenter)
			{
				if (rhi && (!m_Texture || m_GpuResolution != cfg.Resolution))
				{
					if (!UploadToGpu(rhi, cfg.Resolution, beforeGpuMutate))
					{
						m_Active = false;
						m_Domain = vec4(0.0f);
						return false;
					}
				}
				return true;
			}
		}

		const auto& terrainHooks = RenderDomainHooks::GetTerrainWaterHooks();
		const bool canSampleTerrain = (terrainRegistry != nullptr && terrainHooks.SampleTerrainHeightWorld != nullptr);

		std::vector<BakedSegment> segments;
		vec2 boundsMin(FLT_MAX);
		vec2 boundsMax(-FLT_MAX);
		uint32 validRiverCount = 0u;

		for (const RiverFlowPathDesc& path : paths)
		{
			if (path.ControlPoints.size() < 2u || (path.Closed && path.ControlPoints.size() < 3u))
				continue;
			if (!std::isfinite(path.Width) || path.Width <= 0.01f || !std::isfinite(path.FlowSpeed) || path.FlowSpeed <= 1.0e-4f)
				continue;

			const uint32 segCount = std::clamp(path.Subdivisions, 16u, 256u);
			const f32 worldScale = ExtractHorizontalScale(path.WorldMatrix);
			const f32 halfWidth = (std::max)(0.25f, 0.5f * path.Width * worldScale);
			const f32 baseSpeed = std::clamp(path.FlowSpeed, 0.0f, kMaxBakedSpeed);
			const f32 slopeBoost = std::isfinite(path.SlopeFlowBoost) ? std::clamp(path.SlopeFlowBoost, 0.0f, 5.0f) : 0.0f;

			std::vector<vec3> worldPts;
			worldPts.reserve(static_cast<std::size_t>(segCount) + 1u);
			bool curveOk = true;
			for (uint32 i = 0u; i <= segCount; ++i)
			{
				const f64 t = static_cast<f64>(i) / static_cast<f64>(segCount);
				SplineSample sample{};
				if (!SplineCurve::Evaluate(path.ControlPoints, path.Closed, t, sample))
				{
					curveOk = false;
					break;
				}
				vec3 wp = vec3(path.WorldMatrix * vec4(sample.Position, 1.0f));
				if (path.ConformToTerrain && canSampleTerrain)
				{
					f32 groundY = 0.0f;
					if (terrainHooks.SampleTerrainHeightWorld(*terrainRegistry, wp.x, wp.z, groundY) && std::isfinite(groundY))
						wp.y = groundY;
				}
				if (!std::isfinite(wp.x) || !std::isfinite(wp.y) || !std::isfinite(wp.z))
				{
					curveOk = false;
					break;
				}
				worldPts.push_back(wp);
			}
			if (!curveOk || worldPts.size() < 2u)
				continue;

			bool emittedAny = false;
			const f32 expand = halfWidth + cfg.PaddingMeters;
			for (std::size_t i = 0; i + 1u < worldPts.size(); ++i)
			{
				const vec3& p0 = worldPts[i];
				const vec3& p1 = worldPts[i + 1u];
				const vec2 deltaXZ(p1.x - p0.x, p1.z - p0.z);
				const f32 segLen = glm::length(deltaXZ);
				if (segLen <= 1.0e-4f)
					continue;

				const f32 downhillSlope = std::clamp(-(p1.y - p0.y) / segLen, 0.0f, 4.0f);
				const f32 speed = std::clamp(baseSpeed * (1.0f + slopeBoost * downhillSlope), 0.0f, kMaxBakedSpeed);

				BakedSegment seg{};
				seg.A = vec2(p0.x, p0.z);
				seg.B = vec2(p1.x, p1.z);
				seg.DirXZ = deltaXZ / segLen;
				seg.Speed = speed;
				seg.HalfWidth = halfWidth;
				segments.push_back(seg);
				emittedAny = true;

				boundsMin.x = (std::min)(boundsMin.x, (std::min)(seg.A.x, seg.B.x) - expand);
				boundsMin.y = (std::min)(boundsMin.y, (std::min)(seg.A.y, seg.B.y) - expand);
				boundsMax.x = (std::max)(boundsMax.x, (std::max)(seg.A.x, seg.B.x) + expand);
				boundsMax.y = (std::max)(boundsMax.y, (std::max)(seg.A.y, seg.B.y) + expand);
			}
			if (emittedAny)
				++validRiverCount;
		}

		if (segments.empty() || validRiverCount == 0u)
		{
			if (m_Active || m_Texture || !m_VelocityGrid.empty())
				ShutdownWithFlush(beforeGpuMutate);
			return false;
		}

		const uint32 res = cfg.Resolution;
		const f32 requiredSpan = (std::max)(boundsMax.x - boundsMin.x, boundsMax.y - boundsMin.y);
		const bool useCameraWindow = requiredSpan > cfg.MaxDomainSpan;
		const f32 span = useCameraWindow ? cfg.MaxDomainSpan : (std::max)(requiredSpan, kMinSpanMeters);
		const f32 cellSize = span / static_cast<f32>(res);
		const vec2 domainCenter = useCameraWindow ? camXZ : ((boundsMin + boundsMax) * 0.5f);
		const vec2 originXZ = glm::floor((domainCenter - vec2(span * 0.5f)) / cellSize) * cellSize;

		const std::size_t cellCount = static_cast<std::size_t>(res) * static_cast<std::size_t>(res);
		std::vector<vec2> velSum(cellCount, vec2(0.0f));
		std::vector<f32> weightSum(cellCount, 0.0f);

		const int32 maxCoord = static_cast<int32>(res) - 1;
		for (const BakedSegment& seg : segments)
		{
			const vec2 ab = seg.B - seg.A;
			const f32 abLenSq = glm::dot(ab, ab);
			if (abLenSq <= 1.0e-8f)
				continue;

			const f32 bankMargin = (std::max)(cellSize * 1.5f, seg.HalfWidth * 0.25f);
			const f32 influenceRadius = seg.HalfWidth + bankMargin;
			const f32 segMinX = (std::min)(seg.A.x, seg.B.x) - influenceRadius;
			const f32 segMaxX = (std::max)(seg.A.x, seg.B.x) + influenceRadius;
			const f32 segMinZ = (std::min)(seg.A.y, seg.B.y) - influenceRadius;
			const f32 segMaxZ = (std::max)(seg.A.y, seg.B.y) + influenceRadius;

			if (segMaxX < originXZ.x || segMinX > originXZ.x + span ||
				segMaxZ < originXZ.y || segMinZ > originXZ.y + span)
				continue;

			const int32 minGx = std::clamp(static_cast<int32>(std::floor((segMinX - originXZ.x) / cellSize)), 0, maxCoord);
			const int32 maxGx = std::clamp(static_cast<int32>(std::floor((segMaxX - originXZ.x) / cellSize)), 0, maxCoord);
			const int32 minGz = std::clamp(static_cast<int32>(std::floor((segMinZ - originXZ.y) / cellSize)), 0, maxCoord);
			const int32 maxGz = std::clamp(static_cast<int32>(std::floor((segMaxZ - originXZ.y) / cellSize)), 0, maxCoord);

			for (int32 gz = minGz; gz <= maxGz; ++gz)
			{
				const f32 wz = originXZ.y + (static_cast<f32>(gz) + 0.5f) * cellSize;
				const std::size_t rowOffset = static_cast<std::size_t>(gz) * res;
				for (int32 gx = minGx; gx <= maxGx; ++gx)
				{
					const f32 wx = originXZ.x + (static_cast<f32>(gx) + 0.5f) * cellSize;
					const vec2 ap(wx - seg.A.x, wz - seg.A.y);
					const f32 u = std::clamp(glm::dot(ap, ab) / abLenSq, 0.0f, 1.0f);
					const vec2 closest = seg.A + ab * u;
					const f32 dist = glm::length(vec2(wx, wz) - closest);
					if (dist >= influenceRadius)
						continue;

					// 유로 중앙이 가장 빠르고 둑으로 갈수록 매끄럽게 감속(Poiseuille 유사 프로파일 + 외곽 스무스스텝 감쇠).
					f32 profile = 0.0f;
					if (dist <= seg.HalfWidth)
					{
						const f32 r = dist / seg.HalfWidth;
						profile = 1.0f - 0.35f * r * r;
					}
					else
					{
						const f32 t = std::clamp((dist - seg.HalfWidth) / bankMargin, 0.0f, 1.0f);
						const f32 fade = (1.0f - t) * (1.0f - t) * (1.0f + 2.0f * t);
						profile = 0.65f * fade;
					}

					const f32 wNorm = 1.0f - (dist / influenceRadius);
					const f32 blendWeight = (std::max)(1.0e-4f, wNorm * wNorm);
					const vec2 sampleVel = seg.DirXZ * (seg.Speed * profile);

					const std::size_t idx = rowOffset + static_cast<std::size_t>(gx);
					velSum[idx] += sampleVel * blendWeight;
					weightSum[idx] += blendWeight;
				}
			}
		}

		m_VelocityGrid.assign(cellCount, vec2(0.0f));
		uint32 activeCells = 0u;
		f32 maxSpeed = 0.0f;
		bool allFinite = true;
		for (std::size_t i = 0; i < cellCount; ++i)
		{
			if (weightSum[i] <= 0.0f)
				continue;
			vec2 v = velSum[i] / weightSum[i];
			if (!std::isfinite(v.x) || !std::isfinite(v.y))
			{
				allFinite = false;
				v = vec2(0.0f);
			}
			const f32 spd = glm::length(v);
			if (spd > kMaxBakedSpeed)
				v *= (kMaxBakedSpeed / spd);
			m_VelocityGrid[i] = v;
			if (spd > 1.0e-4f)
			{
				++activeCells;
				maxSpeed = (std::max)(maxSpeed, (std::min)(spd, kMaxBakedSpeed));
			}
		}

		m_Domain = vec4(originXZ.x, originXZ.y, span, maxSpeed);
		m_Signature = signature;
		m_LastRegistry = terrainRegistry;
		m_UsesCameraWindow = useCameraWindow;
		m_Active = (activeCells > 0u && allFinite);
		m_Stats.RiverCount = validRiverCount;
		m_Stats.ActiveCellCount = activeCells;
		m_Stats.Resolution = res;
		m_Stats.MaxSpeed = maxSpeed;
		m_Stats.HasFiniteValues = allFinite;

		if (!m_Active)
		{
			ShutdownWithFlush(beforeGpuMutate);
			return false;
		}

		if (rhi != nullptr)
		{
			if (!UploadToGpu(rhi, res, beforeGpuMutate))
			{
				m_Active = false;
				m_Domain = vec4(0.0f);
				return false;
			}
			return true;
		}

		m_Stats.HasGpuTexture = (m_Texture != nullptr);
		return true;
	}

	bool RiverFlowFieldBaker::UploadToGpu(RHI* rhi, uint32 resolution, const std::function<void()>& beforeGpuMutate)
	{
		if (!rhi || !m_Active || m_VelocityGrid.size() != static_cast<std::size_t>(resolution) * resolution)
			return false;

		if (beforeGpuMutate)
			beforeGpuMutate();

		if (!m_Texture || m_GpuResolution != resolution)
		{
			Safe_Release(m_Texture);
			m_GpuResolution = 0u;

			RHITextureDesc desc{};
			desc.width = resolution;
			desc.height = resolution;
			desc.format = ETextureFormat::R16G16_FLOAT;
			desc.dimension = ETextureDimension::Texture2D;
			desc.usage = ETextureUsage::Sampler;
			m_Texture = rhi->CreateTexture(desc);
			if (!m_Texture)
			{
				m_Stats.HasGpuTexture = false;
				return false;
			}
			m_GpuResolution = resolution;
		}

		std::vector<uint32> packedHalf2(m_VelocityGrid.size());
		for (std::size_t i = 0; i < m_VelocityGrid.size(); ++i)
			packedHalf2[i] = glm::packHalf2x16(m_VelocityGrid[i]);

		RHITextureDesc uploadDesc{};
		uploadDesc.width = resolution;
		uploadDesc.height = resolution;
		uploadDesc.format = ETextureFormat::R16G16_FLOAT;
		uploadDesc.dimension = ETextureDimension::Texture2D;
		uploadDesc.usage = ETextureUsage::Sampler;
		uploadDesc.data = packedHalf2.data();
		uploadDesc.dataSize = static_cast<uint32>(packedHalf2.size() * sizeof(uint32));
		if (IsFailure(rhi->UploadTextureData(m_Texture, uploadDesc)))
		{
			Safe_Release(m_Texture);
			m_GpuResolution = 0u;
			m_Stats.HasGpuTexture = false;
			return false;
		}

		m_Stats.HasGpuTexture = true;
		return true;
	}

	vec2 RiverFlowFieldBaker::SampleVelocityAt(f32 worldX, f32 worldZ) const noexcept
	{
		if (!m_Active || m_Domain.z <= 0.0f || m_Stats.Resolution == 0u || m_VelocityGrid.empty())
			return vec2(0.0f);
		if (!std::isfinite(worldX) || !std::isfinite(worldZ))
			return vec2(0.0f);

		const f32 u = (worldX - m_Domain.x) / m_Domain.z;
		const f32 v = (worldZ - m_Domain.y) / m_Domain.z;
		if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
			return vec2(0.0f);

		const uint32 res = m_Stats.Resolution;
		const f32 fx = std::clamp(u * static_cast<f32>(res) - 0.5f, 0.0f, static_cast<f32>(res - 1u));
		const f32 fz = std::clamp(v * static_cast<f32>(res) - 0.5f, 0.0f, static_cast<f32>(res - 1u));
		const uint32 x0 = static_cast<uint32>(std::floor(fx));
		const uint32 z0 = static_cast<uint32>(std::floor(fz));
		const uint32 x1 = (std::min)(x0 + 1u, res - 1u);
		const uint32 z1 = (std::min)(z0 + 1u, res - 1u);
		const f32 tx = fx - static_cast<f32>(x0);
		const f32 tz = fz - static_cast<f32>(z0);

		const vec2 v00 = m_VelocityGrid[static_cast<std::size_t>(z0) * res + x0];
		const vec2 v10 = m_VelocityGrid[static_cast<std::size_t>(z0) * res + x1];
		const vec2 v01 = m_VelocityGrid[static_cast<std::size_t>(z1) * res + x0];
		const vec2 v11 = m_VelocityGrid[static_cast<std::size_t>(z1) * res + x1];
		return (v00 * (1.0f - tx) + v10 * tx) * (1.0f - tz) + (v01 * (1.0f - tx) + v11 * tx) * tz;
	}
}
