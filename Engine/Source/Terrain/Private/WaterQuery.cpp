#include "WaterQuery.h"
#include "WaterBodyComponent.h"
#include "ShallowWaterSolver.h"
#include "OceanFFTSolver.h"
#include "ShallowWater2DSolver.h"
#include "TerrainComponent.h"
#include "TerrainUtility.h"
#include "SplineComponent.h"
#include "SplineCurve.h"
#include "WaterSurface.h"
#include "WorldComponents.h"
#include "ComponentEnable.h"
#include "MaterialInterface.h"
#include "RenderDomainHooks.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

namespace Engine
{
	namespace
	{
		bool SampleTileWaterHeightWorld(const TerrainComponent& terrain, const mat4& worldMatrix, f32 worldX, f32 worldZ, f32& outWaterWorldY)
		{
			if (terrain.WaterHeightData.empty() || terrain.Resolution == 0 || terrain.Width <= 0.0f || terrain.Length <= 0.0f)
				return false;
			const uint32 axisCount = terrain.Resolution + 1u;
			if (terrain.WaterHeightData.size() != static_cast<std::size_t>(axisCount) * axisCount)
				return false;

			const vec3 localPos = vec3(glm::inverse(worldMatrix) * vec4(worldX, 0.0f, worldZ, 1.0f));
			const f32 u = (localPos.x + terrain.Width * 0.5f) / terrain.Width;
			const f32 v = (localPos.z + terrain.Length * 0.5f) / terrain.Length;
			if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
				return false;

			const f32 fx = u * static_cast<f32>(terrain.Resolution);
			const f32 fz = v * static_cast<f32>(terrain.Resolution);
			const uint32 x0 = (std::min)(static_cast<uint32>(fx), terrain.Resolution);
			const uint32 z0 = (std::min)(static_cast<uint32>(fz), terrain.Resolution);
			const uint32 x1 = (std::min)(x0 + 1u, terrain.Resolution);
			const uint32 z1 = (std::min)(z0 + 1u, terrain.Resolution);
			const f32 tx = fx - static_cast<f32>(x0);
			const f32 tz = fz - static_cast<f32>(z0);

			const auto at = [&](uint32 px, uint32 pz) { return terrain.WaterHeightData[static_cast<std::size_t>(pz) * axisCount + px]; };
			const f32 w00 = at(x0, z0);
			const f32 w10 = at(x1, z0);
			const f32 w01 = at(x0, z1);
			const f32 w11 = at(x1, z1);
			if (w00 < 0.0f && w10 < 0.0f && w01 < 0.0f && w11 < 0.0f)
				return false;

			const auto hAt = [&](uint32 px, uint32 pz, f32 w) -> f32
				{
					return (w >= 0.0f) ? w : terrain.HeightData[static_cast<std::size_t>(pz) * axisCount + px];
				};
			const f32 h0 = hAt(x0, z0, w00) * (1.0f - tx) + hAt(x1, z0, w10) * tx;
			const f32 h1 = hAt(x0, z1, w01) * (1.0f - tx) + hAt(x1, z1, w11) * tx;
			const f32 normWater = h0 * (1.0f - tz) + h1 * tz;
			const vec3 worldSurf = vec3(worldMatrix * vec4(localPos.x, normWater * terrain.MaxHeight, localPos.z, 1.0f));
			outWaterWorldY = worldSurf.y;
			return true;
		}

		bool SampleRiverSplineAt(const SplineComponent& spline, const mat4& splineWorld, f32 width, f32 flowSpeed,
			f32 worldX, f32 worldZ, f32& outWorldY, vec3& outVelocity)
		{
			if (!spline.IsValid() || width <= 0.01f) return false;
			std::vector<vec3> pts;
			pts.reserve(spline.Points.size());
			for (const auto& pt : spline.Points) pts.push_back(pt.Position);

			const f32 halfW = width * 0.5f;
			const f32 halfWSq = halfW * halfW;
			constexpr uint32 kSamples = 32u;

			bool hit = false;
			f32 bestDistSq = halfWSq;
			vec3 bestPos(0.0f);
			vec3 bestTangent(0.0f, 0.0f, 1.0f);

			SplineSample prev{};
			if (!SplineCurve::Evaluate(pts, spline.Closed, 0.0, prev)) return false;
			vec3 prevWorld = vec3(splineWorld * vec4(prev.Position, 1.0f));

			for (uint32 i = 1; i <= kSamples; ++i)
			{
				SplineSample cur{};
				if (!SplineCurve::Evaluate(pts, spline.Closed, static_cast<f64>(i) / static_cast<f64>(kSamples), cur))
					continue;
				const vec3 curWorld = vec3(splineWorld * vec4(cur.Position, 1.0f));
				const vec2 seg = vec2(curWorld.x - prevWorld.x, curWorld.z - prevWorld.z);
				const f32 lenSq = glm::dot(seg, seg);
				const f32 proj = (lenSq > 1e-6f)
					? std::clamp(glm::dot(vec2(worldX - prevWorld.x, worldZ - prevWorld.z), seg) / lenSq, 0.0f, 1.0f)
					: 0.0f;
				const vec3 closest = glm::mix(prevWorld, curWorld, proj);
				const f32 dx = worldX - closest.x;
				const f32 dz = worldZ - closest.z;
				const f32 dSq = dx * dx + dz * dz;
				if (dSq <= bestDistSq)
				{
					bestDistSq = dSq;
					bestPos = closest;
					const vec3 worldTan = mat3(splineWorld) * glm::mix(prev.Tangent, cur.Tangent, proj);
					bestTangent = (glm::length(worldTan) > 1e-5f) ? glm::normalize(worldTan) : vec3(0.0f, 0.0f, 1.0f);
					hit = true;
				}
				prev = cur;
				prevWorld = curWorld;
			}

			if (!hit) return false;
			outWorldY = bestPos.y;
			outVelocity = vec3(bestTangent.x, 0.0f, bestTangent.z) * flowSpeed;
			return true;
		}
	}

	bool WaterQuery::SampleAt(const entt::registry& registry, f32 worldX, f32 worldZ, f32 time, WaterQueryResult& outResult)
	{
		outResult = {};
		TerrainSurfaceSample terrainSample{};
		if (TerrainUtility::SampleSceneHeightWorld(registry, worldX, worldZ, terrainSample))
		{
			outResult.HasTerrain = true;
			outResult.TerrainHeight = terrainSample.WorldY;
			if (terrainSample.TileEntity != entt::null && registry.valid(terrainSample.TileEntity))
			{
				const auto& tile = registry.get<TerrainComponent>(terrainSample.TileEntity);
				const auto& tileTransform = registry.get<WorldTransformComponent>(terrainSample.TileEntity);
				f32 tileWaterY = 0.0f;
				if (SampleTileWaterHeightWorld(tile, tileTransform.worldMatrix, worldX, worldZ, tileWaterY) &&
					tileWaterY > terrainSample.WorldY + 1e-4f)
				{
					outResult.HasWater = true;
					outResult.WaterHeight = tileWaterY;
				}
			}
		}

		auto bodyView = registry.view<WaterBodyComponent, WorldTransformComponent, FlagComponent>();
		for (auto [entity, body, transform, flag] : bodyView.each())
		{
			if (!IsComponentEnabled<WaterBodyComponent>(registry, entity)) continue;
			if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() || HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;

			const vec3 center = vec3(transform.worldMatrix[3]);
			if (body.BodyType == EWaterBodyType::ShallowWater)
			{
				if (!body.FluidSolver) continue;
				f32 fluidY = 0.0f;
				f32 fluidTerrainY = 0.0f;
				vec3 fluidVel(0.0f);
				if (body.FluidSolver->SampleAt(worldX, worldZ, fluidY, fluidTerrainY, fluidVel))
				{
					if (!outResult.HasWater || fluidY > outResult.WaterHeight)
					{
						outResult.HasWater = true;
						outResult.WaterHeight = fluidY;
						outResult.Velocity = fluidVel;
						outResult.SurfaceNormal = vec3(0.0f, 1.0f, 0.0f);
					}
				}
			}
			else if (body.BodyType == EWaterBodyType::River)
			{
				const auto* spline = registry.try_get<SplineComponent>(entity);
				if (!spline) continue;
				f32 riverY = 0.0f;
				vec3 riverVel(0.0f);
				if (SampleRiverSplineAt(*spline, transform.worldMatrix, body.RiverWidth, body.FlowSpeed, worldX, worldZ, riverY, riverVel))
				{
					if (body.ConformToTerrain && outResult.HasTerrain)
						riverY = (std::max)(outResult.TerrainHeight + 0.05f, outResult.TerrainHeight + body.TerrainSurfaceOffset);
					if (!outResult.HasWater || riverY > outResult.WaterHeight)
					{
						outResult.HasWater = true;
						outResult.WaterHeight = riverY;
						outResult.Velocity = riverVel;
						outResult.SurfaceNormal = vec3(0.0f, 1.0f, 0.0f);
					}
				}
			}
			else
			{
				const vec3 local = vec3(glm::inverse(transform.worldMatrix) * vec4(worldX, 0.0f, worldZ, 1.0f));
				if (std::abs(local.x) > body.Extent.x * 0.5f || std::abs(local.z) > body.Extent.y * 0.5f)
					continue;
				const bool waves = body.BodyType == EWaterBodyType::Ocean && body.UseOceanWaves;
				const WaterSurface::OceanSpectrum spectrum = waves ? WaterSurface::ResolveOceanSpectrum(&registry) : WaterSurface::OceanSpectrum{};
				const f32 waveScale = waves ? BodyWaveScale(registry, body, spectrum, center.y, worldX, worldZ) : 1.0f;
				const WaterSurface::Sample surf = WaterSurface::SampleOcean(spectrum, worldX, worldZ, time, center.y, waves, waveScale);
				if (!outResult.HasWater || surf.Height > outResult.WaterHeight)
				{
					outResult.HasWater = true;
					outResult.WaterHeight = surf.Height;
					outResult.Velocity = surf.Velocity;
					outResult.SurfaceNormal = surf.Normal;
					outResult.RestOffset = surf.RestOffset;
				}
			}
		}

		if (!outResult.HasWater) return false;
		outResult.Depth = outResult.HasTerrain ? (std::max)(0.0f, outResult.WaterHeight - outResult.TerrainHeight) : 100.0f;
		return outResult.Depth > 0.0f;
	}

	f32 WaterQuery::BodyWaveScale(const entt::registry& registry, const WaterBodyComponent& body, const WaterSurface::OceanSpectrum& spectrum,
		f32 restLevel, f32 worldX, f32 worldZ)
	{
		const MaterialInterface* material = body.WaterMaterial.Get();
		TerrainSurfaceSample ground{};
		if (!material || !material->HasParameter("Absorption") || !TerrainUtility::SampleSceneHeightWorld(registry, worldX, worldZ, ground))
			return 1.0f;
		return WaterSurface::DepthWaveScale(spectrum, restLevel - ground.WorldY);
	}

	RenderWaterSample WaterQuery::ToRenderWaterSample(const WaterQueryResult& query) noexcept
	{
		RenderWaterSample sample{};
		sample.HasWater = query.HasWater;
		sample.WaterHeight = std::isfinite(query.WaterHeight) ? query.WaterHeight : 0.0f;
		sample.TerrainHeight = std::isfinite(query.TerrainHeight) ? query.TerrainHeight : 0.0f;
		sample.Depth = (std::isfinite(query.Depth) && query.Depth > 0.0f) ? query.Depth : 0.0f;
		sample.Velocity = (std::isfinite(query.Velocity.x) && std::isfinite(query.Velocity.y) && std::isfinite(query.Velocity.z))
			? query.Velocity : vec3(0.0f);
		const f32 nLen = glm::length(query.SurfaceNormal);
		sample.SurfaceNormal = (std::isfinite(nLen) && nLen > 1.0e-5f)
			? (query.SurfaceNormal / nLen) : vec3(0.0f, 1.0f, 0.0f);
		sample.RestOffset = (std::isfinite(query.RestOffset.x) && std::isfinite(query.RestOffset.y))
			? query.RestOffset : vec2(0.0f);
		return sample;
	}

	bool WaterQuery::SampleUnified(
		const entt::registry& registry,
		f32 worldX,
		f32 worldZ,
		f32 time,
		const OceanFFTSolver* oceanFft,
		const ShallowWater2DSolver* shallowWater2D,
		WaterQueryResult& outResult,
		f32* outJacobian,
		f32* outFoamHint)
	{
		if (outJacobian) *outJacobian = 1.0f;
		if (outFoamHint) *outFoamHint = 0.0f;

		if (!std::isfinite(worldX) || !std::isfinite(worldZ))
		{
			outResult = {};
			return false;
		}

		const f32 safeTime = std::isfinite(time) ? time : 0.0f;
		bool hasWater = SampleAt(registry, worldX, worldZ, safeTime, outResult);

		vec2 combinedSlope(0.0f);
		if (hasWater)
		{
			const f32 ny = (std::max)(outResult.SurfaceNormal.y, 0.05f);
			combinedSlope = vec2(-outResult.SurfaceNormal.x / ny, -outResult.SurfaceNormal.z / ny);
		}

		// U2: Couple AsyncCompute OceanFFTSolver displacement/normal/Jacobian directly into the unified water surface query.
		if (oceanFft && oceanFft->IsInitialized())
		{
			const OceanFFTSample fftSample = oceanFft->SampleAt(worldX, worldZ);
			if (hasWater)
			{
				outResult.WaterHeight += std::isfinite(fftSample.Displacement.y) ? fftSample.Displacement.y : 0.0f;
				outResult.RestOffset += vec2(
					std::isfinite(fftSample.Displacement.x) ? fftSample.Displacement.x : 0.0f,
					std::isfinite(fftSample.Displacement.z) ? fftSample.Displacement.z : 0.0f);
				const f32 ny = (std::max)(fftSample.Normal.y, 0.05f);
				combinedSlope += vec2(-fftSample.Normal.x / ny, -fftSample.Normal.z / ny);
			}
			if (outJacobian) *outJacobian = std::isfinite(fftSample.Jacobian) ? fftSample.Jacobian : 1.0f;
			if (outFoamHint) *outFoamHint = std::isfinite(fftSample.FoamMask) ? std::clamp(fftSample.FoamMask, 0.0f, 1.0f) : 0.0f;
		}

		// U3: Couple 2D SWE dynamic ripple height, velocity, and obstacle mask into the same unified result.
		if (shallowWater2D && shallowWater2D->IsInitialized())
		{
			ShallowWater2DSample swe{};
			if (shallowWater2D->SampleAt(worldX, worldZ, swe) && !swe.BlockedByObstacle)
			{
				if (!hasWater)
				{
					outResult.HasWater = true;
					outResult.WaterHeight = swe.SurfaceHeight;
					outResult.Depth = swe.Depth;
					outResult.Velocity = vec3(swe.VelocityXZ.x, 0.0f, swe.VelocityXZ.y);
					outResult.SurfaceNormal = swe.Normal;
					hasWater = swe.Depth > 0.0f;
				}
				else
				{
					outResult.WaterHeight += swe.HeightDelta;
					outResult.Velocity += vec3(swe.VelocityXZ.x, 0.0f, swe.VelocityXZ.y);
					const f32 ny = (std::max)(swe.Normal.y, 0.05f);
					combinedSlope += vec2(-swe.Normal.x / ny, -swe.Normal.z / ny);
				}
			}
		}

		if (!hasWater)
			return false;

		vec3 blendedNormal(-combinedSlope.x, 1.0f, -combinedSlope.y);
		const f32 nLen = glm::length(blendedNormal);
		outResult.SurfaceNormal = (std::isfinite(nLen) && nLen > 1.0e-5f) ? (blendedNormal / nLen) : vec3(0.0f, 1.0f, 0.0f);
		if (!std::isfinite(outResult.WaterHeight))
			outResult.WaterHeight = 0.0f;
		outResult.Depth = outResult.HasTerrain
			? (std::max)(0.0f, outResult.WaterHeight - outResult.TerrainHeight)
			: (std::max)(outResult.Depth, 0.01f);
		return outResult.Depth > 0.0f;
	}

	namespace
	{
		bool IsWaterEntityActive(const entt::registry& registry, entt::entity entity)
		{
			const auto* flag = registry.try_get<FlagComponent>(entity);
			return !flag || (flag->IsActiveInHierarchy() && !HasFlag(flag->effectiveFlags, EEntityFlag::Dead));
		}

		struct RenderTerrainWaterHooksAutoRegister
		{
			RenderTerrainWaterHooksAutoRegister()
			{
				RenderTerrainWaterHooks hooks{};
				hooks.SampleTerrainHeightWorld = [](const entt::registry& world, f32 worldX, f32 worldZ, f32& outWorldY) -> bool
				{
					TerrainSurfaceSample sample{};
					if (!TerrainUtility::SampleSceneHeightWorld(world, worldX, worldZ, sample))
						return false;
					outWorldY = sample.WorldY;
					return true;
				};
				hooks.SampleWaterAt = [](const entt::registry& world, f32 worldX, f32 worldZ, f32 time, RenderWaterSample& outSample) -> bool
				{
					WaterQueryResult query{};
					if (!WaterQuery::SampleAt(world, worldX, worldZ, time, query))
						return false;
					outSample = WaterQuery::ToRenderWaterSample(query);
					return true;
				};
				hooks.FindTerrainOrWaterBodyMaterial = [](const entt::registry& world) -> const MaterialInterface*
				{
					auto isWaterMat = [](const MaterialInterface* mat) -> bool
					{
						return mat && mat->HasParameter("Absorption") && mat->HasParameter("Backscattering");
					};
					for (auto [entity, body] : world.view<const WaterBodyComponent>().each())
					{
						if (IsComponentEnabled(world, entity, body) && isWaterMat(body.WaterMaterial.Get()))
							return body.WaterMaterial.Get();
					}
					for (auto [entity, terrain] : world.view<const TerrainComponent>().each())
					{
						if (IsComponentEnabled(world, entity, terrain) && isWaterMat(terrain.WaterMaterial.Get()))
							return terrain.WaterMaterial.Get();
					}
					return nullptr;
				};
				hooks.TryEvaluateTerrainOrWaterBodySurface = [](
					const entt::registry& registry,
					const vec3& cameraPosition,
					const WaterSurface::OceanSpectrum& spectrum,
					const std::function<bool(const MaterialInterface*, const Mesh*, const mat4&, bool, f32, f32, f32)>& tryWaterSurface) -> bool
				{
					std::optional<WaterQueryResult> slopedWater;
					for (auto [entity, body, transform] : registry.view<const WaterBodyComponent, const WorldTransformComponent>().each())
					{
						if (!body.CachedMesh || !IsComponentEnabled(registry, entity, body) || !IsWaterEntityActive(registry, entity))
							continue;
						const bool waves = body.BodyType == EWaterBodyType::Ocean && body.UseOceanWaves;
						f32 restLevel = transform.worldMatrix[3].y;
						if (body.BodyType == EWaterBodyType::River || body.BodyType == EWaterBodyType::ShallowWater)
						{
							if (!slopedWater)
							{
								WaterQueryResult query{};
								slopedWater = WaterQuery::SampleAt(registry, cameraPosition.x, cameraPosition.z, 0.0f, query) ? query : WaterQueryResult{};
							}
							if (!slopedWater->HasWater)
								continue;
							restLevel = slopedWater->WaterHeight;
						}
						BoundingBox skirtBounds;
						if (body.CachedSkirtMesh &&
							BoundingBox(body.CachedSkirtMesh->GetMin(), body.CachedSkirtMesh->GetMax()).TryTransformToAABB(transform.worldMatrix, skirtBounds) &&
							cameraPosition.y < skirtBounds.min.y)
							continue;
						const f32 waveScale = waves ? WaterQuery::BodyWaveScale(registry, body, spectrum, restLevel, cameraPosition.x, cameraPosition.z) : 1.0f;
						if (tryWaterSurface(body.WaterMaterial.Get(), body.CachedMesh.get(), transform.worldMatrix, waves, restLevel, 0.0f, waveScale))
							return true;
					}

					for (auto [entity, terrain, transform] : registry.view<const TerrainComponent, const WorldTransformComponent>().each())
					{
						const MaterialInterface* material = terrain.WaterMaterial.Get();
						if (!material || !material->HasParameter("Absorption") || !IsComponentEnabled(registry, entity, terrain) || !IsWaterEntityActive(registry, entity))
							continue;
						if (!slopedWater)
						{
							WaterQueryResult query{};
							slopedWater = WaterQuery::SampleAt(registry, cameraPosition.x, cameraPosition.z, 0.0f, query) ? query : WaterQueryResult{};
						}
						if (!slopedWater->HasWater)
							break;
						const auto tryPainted = [&](const Mesh* mesh)
						{
							return tryWaterSurface(material, mesh, transform.worldMatrix, false, slopedWater->WaterHeight, 0.0f, 1.0f);
						};
						if (terrain.SingleWaterMesh && tryPainted(terrain.SingleWaterMesh.get()))
							return true;
						for (const auto& chunk : terrain.Chunks)
							if (chunk.WaterMesh && tryPainted(chunk.WaterMesh.get()))
								return true;
					}
					return false;
				};
				hooks.CollectWaterContactWetness = [](
					const entt::registry& registry,
					const vec3& cameraPosition,
					f32& outStandingWaterLevel,
					f32& outStandingShoreWetSpan,
					std::span<RainWetnessPatch> outPatches,
					uint32& inoutPatchCount)
				{
					outStandingWaterLevel = 0.0f;
					outStandingShoreWetSpan = 0.0f;
					f32 bestStandingDistSq = std::numeric_limits<f32>::max();

					struct CandidateWetSphere
					{
						RainWetnessPatch Patch{};
						f32 CamDistSq = 0.0f;
					};
					std::vector<CandidateWetSphere> riverCandidates;

					for (auto [entity, body, transform] : registry.view<const WaterBodyComponent, const WorldTransformComponent>().each())
					{
						if (!IsComponentEnabled(registry, entity, body) || !IsWaterEntityActive(registry, entity))
							continue;

						if (body.BodyType == EWaterBodyType::Lake || body.BodyType == EWaterBodyType::Ocean)
						{
							const vec3 center = vec3(transform.worldMatrix[3]);
							const vec3 localCam = vec3(glm::inverse(transform.worldMatrix) * vec4(cameraPosition, 1.0f));
							const f32 dx = (std::max)(0.0f, std::abs(localCam.x) - body.Extent.x * 0.5f);
							const f32 dz = (std::max)(0.0f, std::abs(localCam.z) - body.Extent.y * 0.5f);
							const f32 boxDistSq = dx * dx + dz * dz;
							if (boxDistSq < bestStandingDistSq)
							{
								bestStandingDistSq = boxDistSq;
								outStandingWaterLevel = center.y;
								outStandingShoreWetSpan = (body.BodyType == EWaterBodyType::Ocean && body.UseOceanWaves) ? 1.15f : 0.85f;
							}
						}
						else if (body.BodyType == EWaterBodyType::River)
						{
							const auto* spline = registry.try_get<SplineComponent>(entity);
							if (!spline || !spline->IsValid())
								continue;
							std::vector<vec3> controlPts;
							controlPts.reserve(spline->Points.size());
							for (const auto& pt : spline->Points)
								controlPts.push_back(pt.Position);

							// 유로 길이에 비례해 강줄기 전체가 빈틈없이 젖도록 구형 습윤 볼륨을 겹쳐 배치
							f32 approxLength = 0.0f;
							for (std::size_t k = 1; k < controlPts.size(); ++k)
							{
								const vec3 a = vec3(transform.worldMatrix * vec4(controlPts[k - 1], 1.0f));
								const vec3 b = vec3(transform.worldMatrix * vec4(controlPts[k], 1.0f));
								approxLength += glm::length(b - a);
							}
							const f32 corridorRadius = (std::max)(body.RiverWidth * 0.5f + 1.85f, 2.2f);
							const uint32 sampleCount = std::clamp(
								static_cast<uint32>(std::ceil(approxLength / (std::max)(corridorRadius * 0.95f, 2.0f))) + 1u,
								4u, 12u);

							for (uint32 s = 0; s < sampleCount; ++s)
							{
								const f64 t = (sampleCount > 1u) ? (static_cast<f64>(s) / static_cast<f64>(sampleCount - 1u)) : 0.0;
								SplineSample splSample{};
								if (!SplineCurve::Evaluate(controlPts, spline->Closed, t, splSample))
									continue;
								vec3 worldPt = vec3(transform.worldMatrix * vec4(splSample.Position, 1.0f));
								if (body.ConformToTerrain)
								{
									TerrainSurfaceSample surf{};
									if (TerrainUtility::SampleSceneHeightWorld(registry, worldPt.x, worldPt.z, surf))
										worldPt.y = (std::max)(surf.WorldY + 0.05f, surf.WorldY + body.TerrainSurfaceOffset * 0.5f);
								}
								RainWetnessPatch patch{};
								patch.PositionAndStrength = vec4(worldPt, 0.95f);
								patch.NormalAndHold = vec4(0.0f, 0.0f, 0.0f, corridorRadius);
								const vec3 diff = worldPt - cameraPosition;
								riverCandidates.push_back({ patch, glm::dot(diff, diff) });
							}
						}
					}

					if (!riverCandidates.empty() && !outPatches.empty())
					{
						std::sort(riverCandidates.begin(), riverCandidates.end(),
							[](const CandidateWetSphere& a, const CandidateWetSphere& b) { return a.CamDistSq < b.CamDistSq; });
						const uint32 maxTotal = static_cast<uint32>(outPatches.size());
						const uint32 maxRiverSlots = (maxTotal > 8u) ? (maxTotal - 8u) : maxTotal;
						for (const auto& cand : riverCandidates)
						{
							if (inoutPatchCount >= maxTotal || inoutPatchCount >= maxRiverSlots)
								break;
							outPatches[inoutPatchCount++] = cand.Patch;
						}
					}
				};
				hooks.FindActiveShallowWaterDomain = [](const entt::registry& registry, const vec3& cameraPosition, RenderShallowWaterDomain& outDomain) -> bool
				{
					bool found = false;
					f32 bestDistSq = std::numeric_limits<f32>::max();
					for (auto [entity, body, transform] : registry.view<const WaterBodyComponent, const WorldTransformComponent>().each())
					{
						if (body.BodyType != EWaterBodyType::ShallowWater)
							continue;
						if (!IsComponentEnabled(registry, entity, body) || !IsWaterEntityActive(registry, entity))
							continue;

						const vec3 center = vec3(transform.worldMatrix[3]);
						const f32 scaleX = (std::max)(glm::length(vec3(transform.worldMatrix[0])), 0.01f);
						const f32 scaleZ = (std::max)(glm::length(vec3(transform.worldMatrix[2])), 0.01f);
						// 회전된 ShallowWater 수체도 월드 XZ AABB 안에 온전히 포함되도록 축 벡터로 범위를 산출한다.
						const vec2 halfAxisX = vec2(transform.worldMatrix[0].x, transform.worldMatrix[0].z) * (body.Extent.x * 0.5f);
						const vec2 halfAxisZ = vec2(transform.worldMatrix[2].x, transform.worldMatrix[2].z) * (body.Extent.y * 0.5f);
						const vec2 worldHalfExtent = glm::max(glm::abs(halfAxisX) + glm::abs(halfAxisZ), vec2(1.0f));
						const vec2 extent = worldHalfExtent * 2.0f;
						const vec3 localCam = vec3(glm::inverse(transform.worldMatrix) * vec4(cameraPosition, 1.0f));
						const f32 dx = (std::max)(0.0f, std::abs(localCam.x) - body.Extent.x * 0.5f) * scaleX;
						const f32 dz = (std::max)(0.0f, std::abs(localCam.z) - body.Extent.y * 0.5f) * scaleZ;
						const f32 boxDistSq = dx * dx + dz * dz;
						if (boxDistSq < bestDistSq)
						{
							bestDistSq = boxDistSq;
							outDomain.OriginXZ = vec2(center.x, center.z) - worldHalfExtent;
							outDomain.ExtentXZ = extent;
							outDomain.RestWaterY = center.y;
							outDomain.BaseDepth = (std::max)(body.InitialWaterDepth, 0.1f);
							outDomain.GridSize = std::clamp(body.Subdivisions, 32u, 256u);
							found = true;
						}
					}
					return found;
				};
				hooks.CollectRaytracedTerrainMeshes = [](const entt::registry& registry, std::vector<RenderRaytracedTerrainMesh>& outMeshes)
				{
					for (auto [entity, terrain, transform] : registry.view<const TerrainComponent, const WorldTransformComponent>().each())
					{
						if (!terrain.RaytracedMesh || terrain.TileStreamState != ETerrainTileStreamState::Loaded)
							continue;
						if (!IsComponentEnabled(registry, entity, terrain) || !IsWaterEntityActive(registry, entity))
							continue;
						outMeshes.push_back({ terrain.RaytracedMesh, transform.worldMatrix, 0.88f });
					}
				};
				RenderDomainHooks::SetTerrainWaterHooks(hooks);
			}
		};
		RenderTerrainWaterHooksAutoRegister g_RenderTerrainWaterHooksAutoRegister;
	}
}
