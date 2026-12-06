#pragma once
// R2-2 회귀 기준: 브러시 핵심을 격자 공용 경로로 옮기기 전(커밋 5112e5df)의 TerrainUtility 구현을 그대로 복사했다.
// TerrainDataCheck가 새 구현과 비트 단위로 비교한다. 이 파일의 동작을 고치지 않는다. 엔진 코드에서 포함하지 않는다.
#include "TerrainUtility.h"
#include "TerrainComponent.h"
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace TerrainLegacy
{
	using namespace Engine;
	inline f32 EvaluateFalloff(f32 normalizedDist, f32 falloff, ETerrainFalloffCurve curve) { return TerrainUtility::EvaluateFalloff(normalizedDist, falloff, curve); }
	inline f32 SampleAlphaStamp(const TerrainAlphaStamp& stamp, f32 u, f32 v) { return TerrainUtility::SampleAlphaStamp(stamp, u, v); }
	inline bool EnsureLayerData(TerrainComponent& terrain) { return TerrainUtility::EnsureLayerData(terrain); }

	bool TryGetHeightmapSize(uint32 resolution, uint32& axisCount, std::size_t& sampleCount)
	{
		if (resolution == 0) return false;
		const uint64 axis = static_cast<uint64>(resolution) + 1;
		const uint64 maxSamples = (std::numeric_limits<uint32>::max)() / sizeof(f32);
		if (axis > maxSamples / axis) return false;
		axisCount = static_cast<uint32>(axis);
		sampleCount = static_cast<std::size_t>(axis * axis);
		return true;
	}
	bool TryGetHeightDataLayout(const Engine::TerrainComponent& terrain, uint32& axisCount, std::size_t& sampleCount)
	{
		return TryGetHeightmapSize(terrain.Resolution, axisCount, sampleCount) &&
			terrain.HeightData.size() == sampleCount;
	}
	uint32 Hash2D(int32 x, int32 z, uint32 seed)
	{
		uint32 h = static_cast<uint32>(x) * 374761393u + static_cast<uint32>(z) * 668265263u + seed * 1442695041u;
		h = (h ^ (h >> 13u)) * 1274126177u;
		return h ^ (h >> 16u);
	}

	float SampleValueNoise2D(float x, float z, uint32 seed)
	{
		const int32 ix = static_cast<int32>(std::floor(x));
		const int32 iz = static_cast<int32>(std::floor(z));
		const float fx = x - static_cast<float>(ix);
		const float fz = z - static_cast<float>(iz);
		const float ux = fx * fx * (3.0f - 2.0f * fx);
		const float uz = fz * fz * (3.0f - 2.0f * fz);
		const auto v = [seed](int32 gx, int32 gz) -> float
			{
				return static_cast<float>(Hash2D(gx, gz, seed) & 0xFFFFu) / 65535.0f;
			};
		const float a = glm::mix(v(ix, iz), v(ix + 1, iz), ux);
		const float b = glm::mix(v(ix, iz + 1), v(ix + 1, iz + 1), ux);
		return glm::mix(a, b, uz); // 0..1
	}

	float ComputeVertexSlopeDeg(const Engine::TerrainComponent& terrain, uint32 x, uint32 z, uint32 axisCount)
	{
		const uint32 last = terrain.Resolution;
		const uint32 xL = x > 0 ? x - 1 : 0;
		const uint32 xR = x < last ? x + 1 : last;
		const uint32 zD = z > 0 ? z - 1 : 0;
		const uint32 zU = z < last ? z + 1 : last;
		const float stepX = terrain.Width / static_cast<float>(last);
		const float stepZ = terrain.Length / static_cast<float>(last);
		const float hL = terrain.HeightData[static_cast<std::size_t>(z) * axisCount + xL] * terrain.MaxHeight;
		const float hR = terrain.HeightData[static_cast<std::size_t>(z) * axisCount + xR] * terrain.MaxHeight;
		const float hD = terrain.HeightData[static_cast<std::size_t>(zD) * axisCount + x] * terrain.MaxHeight;
		const float hU = terrain.HeightData[static_cast<std::size_t>(zU) * axisCount + x] * terrain.MaxHeight;
		const float dx = static_cast<float>((std::max)(1u, xR - xL)) * stepX;
		const float dz = static_cast<float>((std::max)(1u, zU - zD)) * stepZ;
		const float sx = (hR - hL) / dx;
		const float sz = (hU - hD) / dz;
		const float ny = 1.0f / std::sqrt(1.0f + sx * sx + sz * sz);
		return glm::degrees(std::acos(std::clamp(ny, 0.0f, 1.0f)));
	}
	// 브러시 반경 안의 정점을 돈다. visit(index, falloffFactor 0~1)가 값을 바꿨으면 true를 돌려준다.
	template <typename Visit>
	bool ForEachBrushVertex(const Engine::TerrainComponent& terrain, const glm::vec3& hitWorldPos, const glm::mat4& worldMatrix, float radius, float falloff, Visit&& visit, Engine::PixelRect* outDirtyRegion = nullptr)
	{
		uint32 axisCount = 0;
		std::size_t sampleCount = 0;
		if (!(radius > 0.0f) || !TryGetHeightmapSize(terrain.Resolution, axisCount, sampleCount) ||
			!(terrain.Width > 0.0f) || !(terrain.Length > 0.0f))
			return false;

		const glm::vec3 local = glm::vec3(glm::inverse(worldMatrix) * glm::vec4(hitWorldPos, 1.0f));
		if (!std::isfinite(local.x) || !std::isfinite(local.z)) return false;
		const float halfW = terrain.Width * 0.5f;
		const float halfL = terrain.Length * 0.5f;
		const float stepX = terrain.Width / static_cast<float>(terrain.Resolution);
		const float stepZ = terrain.Length / static_cast<float>(terrain.Resolution);
		const int32 maxIndex = static_cast<int32>(terrain.Resolution);
		const int32 minX = std::clamp(static_cast<int32>(std::floor((local.x + halfW - radius) / stepX)), 0, maxIndex);
		const int32 maxX = std::clamp(static_cast<int32>(std::ceil((local.x + halfW + radius) / stepX)), 0, maxIndex);
		const int32 minZ = std::clamp(static_cast<int32>(std::floor((local.z + halfL - radius) / stepZ)), 0, maxIndex);
		const int32 maxZ = std::clamp(static_cast<int32>(std::ceil((local.z + halfL + radius) / stepZ)), 0, maxIndex);

		bool modified = false;
		uint32 dirtyMinX = axisCount;
		uint32 dirtyMinZ = axisCount;
		uint32 dirtyMaxX = 0;
		uint32 dirtyMaxZ = 0;
		for (int32 z = minZ; z <= maxZ; ++z)
		{
			for (int32 x = minX; x <= maxX; ++x)
			{
				const float dx = static_cast<float>(x) * stepX - halfW - local.x;
				const float dz = static_cast<float>(z) * stepZ - halfL - local.z;
				const float dist = std::sqrt(dx * dx + dz * dz);
				if (dist > radius) continue;
				const float factor = std::pow(std::clamp(1.0f - dist / radius, 0.0f, 1.0f), std::max(0.01f, falloff));
				if (visit(static_cast<std::size_t>(z) * axisCount + static_cast<std::size_t>(x), factor))
				{
					modified = true;
					const uint32 ux = static_cast<uint32>(x);
					const uint32 uz = static_cast<uint32>(z);
					dirtyMinX = (std::min)(dirtyMinX, ux);
					dirtyMinZ = (std::min)(dirtyMinZ, uz);
					dirtyMaxX = (std::max)(dirtyMaxX, ux + 1u);
					dirtyMaxZ = (std::max)(dirtyMaxZ, uz + 1u);
				}
			}
		}
		if (modified && outDirtyRegion)
			*outDirtyRegion = Engine::PixelRect{ dirtyMinX, dirtyMinZ, dirtyMaxX, dirtyMaxZ };
		return modified;
	}

inline bool PasteTerrainRegion(TerrainComponent& terrain, const vec3& centerWorldPos, const glm::mat4& worldMatrix, const TerrainRegionStamp& stamp, f32 strength, f32 falloff, bool pasteSplat)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!stamp.IsValid() || !TryGetHeightDataLayout(terrain, axisCount, sampleCount) || strength <= 0.0f)
		return false;

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 localPos = vec3(invWorld * vec4(centerWorldPos, 1.0f));
	const f32 halfW = terrain.Width * 0.5f;
	const f32 halfL = terrain.Length * 0.5f;
	if (localPos.x < -halfW || localPos.x > halfW || localPos.z < -halfL || localPos.z > halfL)
		return false;

	const f32 radius = (std::max)(0.01f, stamp.Radius);
	const uint32 minX = static_cast<uint32>(glm::clamp((localPos.x - radius + halfW) / terrain.Width, 0.0f, 1.0f) * terrain.Resolution);
	const uint32 maxX = (std::min)(static_cast<uint32>(std::ceil(glm::clamp((localPos.x + radius + halfW) / terrain.Width, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
	const uint32 minZ = static_cast<uint32>(glm::clamp((localPos.z - radius + halfL) / terrain.Length, 0.0f, 1.0f) * terrain.Resolution);
	const uint32 maxZ = (std::min)(static_cast<uint32>(std::ceil(glm::clamp((localPos.z + radius + halfL) / terrain.Length, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);

	const uint32 cx = (std::min)(static_cast<uint32>(std::lround(glm::clamp((localPos.x + halfW) / terrain.Width, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
	const uint32 cz = (std::min)(static_cast<uint32>(std::lround(glm::clamp((localPos.z + halfL) / terrain.Length, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
	const f32 dstCenterH = terrain.HeightData[static_cast<std::size_t>(cz) * axisCount + cx];

	const bool doSplat = pasteSplat && stamp.HasSplat;
	if (doSplat) EnsureLayerData(terrain);

	bool heightMod = false;
	bool splatMod = false;
	const f32 clampedStr = std::clamp(strength, 0.0f, 1.0f);

	for (uint32 z = minZ; z <= maxZ; ++z)
	{
		const f32 vz = (static_cast<f32>(z) / static_cast<f32>(terrain.Resolution) - 0.5f) * terrain.Length;
		const f32 dz = vz - localPos.z;
		const f32 sv = (dz / (2.0f * radius)) + 0.5f;
		if (sv < 0.0f || sv > 1.0f) continue;
		const uint32 sz = (std::min)(static_cast<uint32>(sv * static_cast<f32>(stamp.Height - 1u)), stamp.Height - 1u);

		for (uint32 x = minX; x <= maxX; ++x)
		{
			const f32 vx = (static_cast<f32>(x) / static_cast<f32>(terrain.Resolution) - 0.5f) * terrain.Width;
			const f32 dx = vx - localPos.x;
			const f32 dist = std::sqrt(dx * dx + dz * dz);
			if (dist > radius) continue;
			const f32 su = (dx / (2.0f * radius)) + 0.5f;
			if (su < 0.0f || su > 1.0f) continue;
			const uint32 sx = (std::min)(static_cast<uint32>(su * static_cast<f32>(stamp.Width - 1u)), stamp.Width - 1u);

			const f32 w = EvaluateFalloff(dist / radius, falloff, ETerrainFalloffCurve::Smooth) * clampedStr;
			if (w <= 1e-5f) continue;

			const std::size_t srcIdx = static_cast<std::size_t>(sz) * stamp.Width + sx;
			const std::size_t dstIdx = static_cast<std::size_t>(z) * axisCount + x;
			const f32 targetH = std::clamp(dstCenterH + stamp.HeightOffsets[srcIdx], 0.0f, 1.0f);
			const f32 blendedH = std::clamp(glm::mix(terrain.HeightData[dstIdx], targetH, w), 0.0f, 1.0f);
			if (std::abs(blendedH - terrain.HeightData[dstIdx]) > 1e-5f)
			{
				terrain.HeightData[dstIdx] = blendedH;
				heightMod = true;
			}

			if (doSplat)
			{
				f32 weights[TerrainComponent::MaxLayers]{};
				f32 sum = 0.0f;
				for (uint32 c = 0; c < 4; ++c)
				{
					weights[c] = glm::mix(static_cast<f32>(terrain.SplatData[dstIdx * 4 + c]), static_cast<f32>(stamp.Splat0[srcIdx * 4 + c]), w);
					weights[c + 4] = glm::mix(static_cast<f32>(terrain.SplatDataExtra[dstIdx * 4 + c]), static_cast<f32>(stamp.Splat1[srcIdx * 4 + c]), w);
					sum += weights[c] + weights[c + 4];
				}
				if (sum > 0.0f)
				{
					for (uint32 c = 0; c < 4; ++c)
					{
						const uint8 v0 = static_cast<uint8>(std::lround(std::clamp(weights[c] / sum * 255.0f, 0.0f, 255.0f)));
						const uint8 v1 = static_cast<uint8>(std::lround(std::clamp(weights[c + 4] / sum * 255.0f, 0.0f, 255.0f)));
						splatMod |= (terrain.SplatData[dstIdx * 4 + c] != v0) || (terrain.SplatDataExtra[dstIdx * 4 + c] != v1);
						terrain.SplatData[dstIdx * 4 + c] = v0;
						terrain.SplatDataExtra[dstIdx * 4 + c] = v1;
					}
				}
			}
		}
	}

	if (heightMod)
	{
		terrain.MarkHeightDirty(PixelRect{ minX, minZ, maxX + 1u, maxZ + 1u });
		terrain.IsDataDirty = true;
	}
	if (splatMod)
	{
		terrain.MarkSplatDirty(PixelRect{ minX, minZ, maxX + 1u, maxZ + 1u });
		terrain.IsDataDirty = true;
	}
	return heightMod || splatMod;
}

inline bool ApplyBrush(TerrainComponent& terrain, const glm::vec3& hitWorldPos, const glm::mat4& worldMatrix, const TerrainBrushParams& params, float dt)
{
	uint32 vertexAxisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, vertexAxisCount, sampleCount) ||
		terrain.MaxHeight <= 0.0001f || params.Radius <= 0.0001f)
		return false;

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const glm::vec3 baseLocalPos = glm::vec3(invWorld * glm::vec4(hitWorldPos, 1.0f));
	const float halfWidth = terrain.Width * 0.5f;
	const float halfLength = terrain.Length * 0.5f;
	if (baseLocalPos.x < -halfWidth || baseLocalPos.x > halfWidth || baseLocalPos.z < -halfLength || baseLocalPos.z > halfLength)
		return false;

	// L7-1: 결정적 스탬프 지터(스케일·회전)
	const uint32 dabHash = (params.NoiseSeed * 2654435761u) ^ (params.DabIndex * 2246822519u + 374761393u);
	const f32 rand0 = static_cast<f32>(dabHash & 0xFFFFu) / 65535.0f;
	const f32 rand1 = static_cast<f32>((dabHash >> 16) & 0xFFFFu) / 65535.0f;
	const f32 scaleJitterFactor = 1.0f + (rand0 * 2.0f - 1.0f) * std::clamp(params.ScaleJitter, 0.0f, 0.75f);
	const f32 radius = (std::max)(0.05f, params.Radius * scaleJitterFactor);
	const f32 baseRotRad = glm::radians(params.StampRotationDeg) + (params.FollowStrokeDirection ? params.StrokeAngleRad : 0.0f)
		+ glm::radians((rand1 * 2.0f - 1.0f) * params.RotationJitterDeg);
	const f32 cosRot = std::cos(-baseRotRad);
	const f32 sinRot = std::sin(-baseRotRad);
	const bool hasAlphaStamp = params.AlphaStamp && params.AlphaStamp->IsValid();

	// L7-3: X/Z 대칭(Mirror) 중심점 목록 구성
	vec3 centers[4];
	uint32 centerCount = 0;
	centers[centerCount++] = baseLocalPos;
	if (params.MirrorX) centers[centerCount++] = vec3(-baseLocalPos.x, baseLocalPos.y, baseLocalPos.z);
	if (params.MirrorZ) centers[centerCount++] = vec3(baseLocalPos.x, baseLocalPos.y, -baseLocalPos.z);
	if (params.MirrorX && params.MirrorZ) centers[centerCount++] = vec3(-baseLocalPos.x, baseLocalPos.y, -baseLocalPos.z);

	const bool useEditLayer = terrain.ActiveEditLayerIndex >= 0
		&& static_cast<std::size_t>(terrain.ActiveEditLayerIndex) < terrain.EditLayers.size()
		&& terrain.BaseHeightData.size() == sampleCount
		&& terrain.EditLayers[static_cast<std::size_t>(terrain.ActiveEditLayerIndex)].HeightDelta.size() == sampleCount;

	bool modified = false;
	const float invMaxHeight = 1.0f / terrain.MaxHeight;
	const float heightDelta = (params.Strength * dt) * invMaxHeight;

	for (uint32 ci = 0; ci < centerCount; ++ci)
	{
		const vec3& localPos = centers[ci];
		const float uMin = glm::clamp((localPos.x - radius + halfWidth) / terrain.Width, 0.0f, 1.0f);
		const float uMax = glm::clamp((localPos.x + radius + halfWidth) / terrain.Width, 0.0f, 1.0f);
		const float vMin = glm::clamp((localPos.z - radius + halfLength) / terrain.Length, 0.0f, 1.0f);
		const float vMax = glm::clamp((localPos.z + radius + halfLength) / terrain.Length, 0.0f, 1.0f);
		const uint32 minX = static_cast<uint32>(uMin * static_cast<float>(terrain.Resolution));
		const uint32 maxX = glm::min(static_cast<uint32>(std::ceil(uMax * static_cast<float>(terrain.Resolution))), terrain.Resolution);
		const uint32 minZ = static_cast<uint32>(vMin * static_cast<float>(terrain.Resolution));
		const uint32 maxZ = glm::min(static_cast<uint32>(std::ceil(vMax * static_cast<float>(terrain.Resolution))), terrain.Resolution);

		// Clay 브러시용 영역 평균 높이 사전 계산
		f32 clayAvgHeight = 0.0f;
		if (params.Mode == ETerrainBrushMode::Clay)
		{
			f32 sumH = 0.0f;
			uint32 cnt = 0;
			for (uint32 z = minZ; z <= maxZ; ++z)
			{
				const float vz = (static_cast<float>(z) / static_cast<float>(terrain.Resolution) - 0.5f) * terrain.Length;
				const float dz = vz - localPos.z;
				for (uint32 x = minX; x <= maxX; ++x)
				{
					const float vx = (static_cast<float>(x) / static_cast<float>(terrain.Resolution) - 0.5f) * terrain.Width;
					const float dx = vx - localPos.x;
					if (dx * dx + dz * dz <= radius * radius)
					{
						sumH += terrain.HeightData[static_cast<std::size_t>(z) * vertexAxisCount + x];
						++cnt;
					}
				}
			}
			clayAvgHeight = (cnt > 0) ? (sumH / static_cast<f32>(cnt)) : 0.0f;
		}

		// Pinch / Erode / Smooth 안정성을 위해 영역 스냅샷 유지
		const bool needSnapshot = (params.Mode == ETerrainBrushMode::Pinch || params.Mode == ETerrainBrushMode::Erode);
		const uint32 snapW = maxX - minX + 1u;
		const uint32 snapH = maxZ - minZ + 1u;
		std::vector<f32> snapshot;
		if (needSnapshot)
		{
			snapshot.resize(static_cast<std::size_t>(snapW) * snapH);
			for (uint32 z = minZ; z <= maxZ; ++z)
				for (uint32 x = minX; x <= maxX; ++x)
					snapshot[static_cast<std::size_t>(z - minZ) * snapW + (x - minX)] = terrain.HeightData[static_cast<std::size_t>(z) * vertexAxisCount + x];
		}

		bool centerModified = false;
		for (uint32 z = minZ; z <= maxZ; ++z)
		{
			const float vz = (static_cast<float>(z) / static_cast<float>(terrain.Resolution) - 0.5f) * terrain.Length;
			const float dz = vz - localPos.z;
			for (uint32 x = minX; x <= maxX; ++x)
			{
				const float vx = (static_cast<float>(x) / static_cast<float>(terrain.Resolution) - 0.5f) * terrain.Width;
				const float dx = vx - localPos.x;
				const float dist = std::sqrt(dx * dx + dz * dz);
				if (dist > radius) continue;

				float weight = EvaluateFalloff(dist / radius, params.Falloff, params.FalloffCurve);
				if (hasAlphaStamp)
				{
					const f32 rx = (dx * cosRot - dz * sinRot) / radius;
					const f32 rz = (dx * sinRot + dz * cosRot) / radius;
					weight *= SampleAlphaStamp(*params.AlphaStamp, rx * 0.5f + 0.5f, rz * 0.5f + 0.5f);
				}
				if (weight <= 1e-5f) continue;

				const uint32 index = z * vertexAxisCount + x;
				const float oldHeight = terrain.HeightData[index];
				float currentHeight = oldHeight;
				switch (params.Mode)
				{
				case ETerrainBrushMode::Raise:
					currentHeight += heightDelta * weight;
					break;
				case ETerrainBrushMode::Lower:
					currentHeight -= heightDelta * weight;
					break;
				case ETerrainBrushMode::Flatten:
				{
					const float targetNorm = glm::clamp(params.TargetHeight * invMaxHeight, 0.0f, 1.0f);
					currentHeight = glm::mix(currentHeight, targetNorm, glm::clamp(params.Strength * dt * weight, 0.0f, 1.0f));
					break;
				}
				case ETerrainBrushMode::Smooth:
				{
					float sum = 0.0f;
					int count = 0;
					if (x > 0) { sum += terrain.HeightData[index - 1]; ++count; }
					if (x < terrain.Resolution) { sum += terrain.HeightData[index + 1]; ++count; }
					if (z > 0) { sum += terrain.HeightData[index - vertexAxisCount]; ++count; }
					if (z < terrain.Resolution) { sum += terrain.HeightData[index + vertexAxisCount]; ++count; }
					const float avg = (count > 0) ? (sum / static_cast<float>(count)) : currentHeight;
					currentHeight = glm::mix(currentHeight, avg, glm::clamp(params.Strength * dt * weight, 0.0f, 1.0f));
					break;
				}
				case ETerrainBrushMode::Noise:
				{
					const float scale = std::clamp(params.NoiseScale, 0.001f, 4.0f);
					const float n = SampleValueNoise2D(vx * scale, vz * scale, params.NoiseSeed) * 2.0f - 1.0f;
					currentHeight += heightDelta * weight * n;
					break;
				}
				case ETerrainBrushMode::Terrace:
				{
					const float steps = (std::max)(1.0f, params.TerraceSteps);
					const float snapped = std::round(currentHeight * steps) / steps;
					currentHeight = glm::mix(currentHeight, snapped, glm::clamp(params.Strength * dt * weight, 0.0f, 1.0f));
					break;
				}
				case ETerrainBrushMode::Erode:
				{
					// 국소 침식: 급경사·돌출부를 깎아 낮추고 완만한 저지대로 퇴적
					f32 minNbr = oldHeight;
					f32 sumNbr = 0.0f;
					int cnt = 0;
					const auto readSnap = [&](uint32 nx, uint32 nz) -> f32
						{
							if (nx >= minX && nx <= maxX && nz >= minZ && nz <= maxZ)
								return snapshot[static_cast<std::size_t>(nz - minZ) * snapW + (nx - minX)];
							return terrain.HeightData[static_cast<std::size_t>(nz) * vertexAxisCount + nx];
						};
					if (x > 0) { const f32 nh = readSnap(x - 1, z); minNbr = (std::min)(minNbr, nh); sumNbr += nh; ++cnt; }
					if (x < terrain.Resolution) { const f32 nh = readSnap(x + 1, z); minNbr = (std::min)(minNbr, nh); sumNbr += nh; ++cnt; }
					if (z > 0) { const f32 nh = readSnap(x, z - 1); minNbr = (std::min)(minNbr, nh); sumNbr += nh; ++cnt; }
					if (z < terrain.Resolution) { const f32 nh = readSnap(x, z + 1); minNbr = (std::min)(minNbr, nh); sumNbr += nh; ++cnt; }
					const f32 avgNbr = cnt > 0 ? sumNbr / static_cast<f32>(cnt) : oldHeight;
					const f32 slopeDrop = (std::max)(0.0f, oldHeight - minNbr);
					const f32 blend = glm::clamp(params.Strength * dt * weight * 0.5f, 0.0f, 1.0f);
					currentHeight = glm::mix(oldHeight, avgNbr, blend * 0.6f) - slopeDrop * blend * 0.45f;
					break;
				}
				case ETerrainBrushMode::Pinch:
				{
					// 핀치: 브러시 중심 쪽으로 지형 윤곽을 모아 능선을 날카롭게 만든다.
					const f32 pull = glm::clamp(params.Strength * dt * weight * 0.12f, 0.0f, 0.45f);
					const f32 sampleX = vx + dx * pull;
					const f32 sampleZ = vz + dz * pull;
					const f32 su = glm::clamp((sampleX + halfWidth) / terrain.Width, 0.0f, 1.0f) * static_cast<f32>(terrain.Resolution);
					const f32 sv = glm::clamp((sampleZ + halfLength) / terrain.Length, 0.0f, 1.0f) * static_cast<f32>(terrain.Resolution);
					const uint32 sx0 = (std::min)(static_cast<uint32>(su), terrain.Resolution);
					const uint32 sz0 = (std::min)(static_cast<uint32>(sv), terrain.Resolution);
					const uint32 sx1 = (std::min)(sx0 + 1u, terrain.Resolution);
					const uint32 sz1 = (std::min)(sz0 + 1u, terrain.Resolution);
					const f32 tx = su - static_cast<f32>(sx0);
					const f32 tz = sv - static_cast<f32>(sz0);
					const auto readSnap = [&](uint32 nx, uint32 nz) -> f32
						{
							if (nx >= minX && nx <= maxX && nz >= minZ && nz <= maxZ)
								return snapshot[static_cast<std::size_t>(nz - minZ) * snapW + (nx - minX)];
							return terrain.HeightData[static_cast<std::size_t>(nz) * vertexAxisCount + nx];
						};
					const f32 h0 = readSnap(sx0, sz0) * (1.0f - tx) + readSnap(sx1, sz0) * tx;
					const f32 h1 = readSnap(sx0, sz1) * (1.0f - tx) + readSnap(sx1, sz1) * tx;
					currentHeight = h0 * (1.0f - tz) + h1 * tz;
					break;
				}
				case ETerrainBrushMode::Clay:
				{
					// 클레이: 영역 평균 높이 위로 평탄하게 살을 쌓아 올린다.
					const f32 targetH = glm::clamp(clayAvgHeight + heightDelta * 0.65f, 0.0f, 1.0f);
					currentHeight = glm::mix(oldHeight, targetH, glm::clamp(weight * 0.65f, 0.0f, 1.0f));
					break;
				}
				case ETerrainBrushMode::Ramp:
					break;
				}
				currentHeight = glm::clamp(currentHeight, 0.0f, 1.0f);
				const f32 appliedDelta = currentHeight - oldHeight;
				if (std::abs(appliedDelta) > 0.00001f)
				{
					if (useEditLayer)
					{
						auto& activeLayer = terrain.EditLayers[static_cast<std::size_t>(terrain.ActiveEditLayerIndex)];
						const f32 invW = (std::abs(activeLayer.Weight) > 1e-4f) ? (1.0f / activeLayer.Weight) : 1.0f;
						activeLayer.HeightDelta[index] += appliedDelta * invW;
						f32 composed = terrain.BaseHeightData[index];
						for (const auto& layer : terrain.EditLayers)
						{
							if (layer.Visible && layer.HeightDelta.size() == sampleCount)
								composed += layer.HeightDelta[index] * layer.Weight;
						}
						terrain.HeightData[index] = std::clamp(composed, 0.0f, 1.0f);
					}
					else
					{
						terrain.HeightData[index] = currentHeight;
					}
					centerModified = true;
				}
			}
		}

		if (centerModified)
		{
			terrain.MarkHeightDirty(PixelRect{ minX, minZ, maxX + 1, maxZ + 1 });
			terrain.IsDataDirty = true;
			modified = true;
		}
	}

	return modified;
}

inline bool ApplyRamp(TerrainComponent& terrain, const vec3& startWorldPos, const vec3& endWorldPos, const glm::mat4& worldMatrix, f32 radius, f32 falloff)
{
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!TryGetHeightDataLayout(terrain, axisCount, sampleCount) ||
		terrain.MaxHeight <= 0.0001f || radius <= 0.0001f)
		return false;

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 localA = vec3(invWorld * vec4(startWorldPos, 1.0f));
	const vec3 localB = vec3(invWorld * vec4(endWorldPos, 1.0f));
	const vec2 segXZ(localB.x - localA.x, localB.z - localA.z);
	const f32 segLenSq = glm::dot(segXZ, segXZ);
	if (segLenSq < 1e-6f) return false;

	const f32 halfW = terrain.Width * 0.5f;
	const f32 halfL = terrain.Length * 0.5f;
	const f32 invMaxHeight = 1.0f / terrain.MaxHeight;
	const f32 hA = std::clamp(localA.y * invMaxHeight, 0.0f, 1.0f);
	const f32 hB = std::clamp(localB.y * invMaxHeight, 0.0f, 1.0f);

	const f32 minLocalX = (std::min)(localA.x, localB.x) - radius;
	const f32 maxLocalX = (std::max)(localA.x, localB.x) + radius;
	const f32 minLocalZ = (std::min)(localA.z, localB.z) - radius;
	const f32 maxLocalZ = (std::max)(localA.z, localB.z) + radius;

	const uint32 minX = static_cast<uint32>(glm::clamp((minLocalX + halfW) / terrain.Width, 0.0f, 1.0f) * terrain.Resolution);
	const uint32 maxX = (std::min)(static_cast<uint32>(std::ceil(glm::clamp((maxLocalX + halfW) / terrain.Width, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);
	const uint32 minZ = static_cast<uint32>(glm::clamp((minLocalZ + halfL) / terrain.Length, 0.0f, 1.0f) * terrain.Resolution);
	const uint32 maxZ = (std::min)(static_cast<uint32>(std::ceil(glm::clamp((maxLocalZ + halfL) / terrain.Length, 0.0f, 1.0f) * terrain.Resolution)), terrain.Resolution);

	bool modified = false;
	const f32 falloffExp = (std::max)(0.05f, falloff);
	for (uint32 z = minZ; z <= maxZ; ++z)
	{
		const f32 vz = (static_cast<f32>(z) / static_cast<f32>(terrain.Resolution) - 0.5f) * terrain.Length;
		for (uint32 x = minX; x <= maxX; ++x)
		{
			const f32 vx = (static_cast<f32>(x) / static_cast<f32>(terrain.Resolution) - 0.5f) * terrain.Width;
			const vec2 ap(vx - localA.x, vz - localA.z);
			const f32 t = std::clamp(glm::dot(ap, segXZ) / segLenSq, 0.0f, 1.0f);
			const vec2 closest = vec2(localA.x, localA.z) + segXZ * t;
			const f32 dist = glm::length(vec2(vx, vz) - closest);
			if (dist > radius) continue;

			const f32 w = std::pow(std::clamp(1.0f - dist / radius, 0.0f, 1.0f), falloffExp);
			const f32 targetH = glm::mix(hA, hB, t);
			const std::size_t idx = static_cast<std::size_t>(z) * axisCount + x;
			const f32 nextH = std::clamp(glm::mix(terrain.HeightData[idx], targetH, w), 0.0f, 1.0f);
			if (std::abs(nextH - terrain.HeightData[idx]) > 1e-5f)
			{
				terrain.HeightData[idx] = nextH;
				modified = true;
			}
		}
	}

	if (modified)
	{
		terrain.MarkHeightDirty(PixelRect{ minX, minZ, maxX + 1u, maxZ + 1u });
		terrain.IsDataDirty = true;
	}
	return modified;
}

inline bool ApplyPaint(TerrainComponent& terrain, const vec3& hitWorldPos, const glm::mat4& worldMatrix, uint32 targetLayer, f32 radius, f32 intensity, f32 falloff, const TerrainPaintMask& mask, bool mirrorX, bool mirrorZ)
{
	if (!(intensity > 0.0f) || targetLayer >= TerrainComponent::MaxLayers) return false;
	EnsureLayerData(terrain);

	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	const bool hasHeights = TryGetHeightDataLayout(terrain, axisCount, sampleCount);

	const glm::mat4 invWorld = glm::inverse(worldMatrix);
	const vec3 baseLocal = vec3(invWorld * vec4(hitWorldPos, 1.0f));
	vec3 worldHits[4];
	uint32 hitCount = 0;
	worldHits[hitCount++] = hitWorldPos;
	if (mirrorX) worldHits[hitCount++] = vec3(worldMatrix * vec4(-baseLocal.x, baseLocal.y, baseLocal.z, 1.0f));
	if (mirrorZ) worldHits[hitCount++] = vec3(worldMatrix * vec4(baseLocal.x, baseLocal.y, -baseLocal.z, 1.0f));
	if (mirrorX && mirrorZ) worldHits[hitCount++] = vec3(worldMatrix * vec4(-baseLocal.x, baseLocal.y, -baseLocal.z, 1.0f));

	bool anyModified = false;
	for (uint32 hi = 0; hi < hitCount; ++hi)
	{
		PixelRect dirtyRegion{};
		const bool modified = ForEachBrushVertex(terrain, worldHits[hi], worldMatrix, radius, falloff, [&](std::size_t index, float factor)
			{
				if (hasHeights && (mask.UseHeightMask || mask.UseSlopeMask))
				{
					if (mask.UseHeightMask)
					{
						const f32 h = terrain.HeightData[index];
						if (h < mask.MinHeight || h > mask.MaxHeight) return false;
					}
					if (mask.UseSlopeMask)
					{
						const uint32 vx = static_cast<uint32>(index % axisCount);
						const uint32 vz = static_cast<uint32>(index / axisCount);
						const f32 slopeDeg = ComputeVertexSlopeDeg(terrain, vx, vz, axisCount);
						if (slopeDeg < mask.MinSlopeDeg || slopeDeg > mask.MaxSlopeDeg) return false;
					}
				}

				uint8* planes[2] = { terrain.SplatData.data() + index * 4, terrain.SplatDataExtra.data() + index * 4 };
				float weights[TerrainComponent::MaxLayers];
				for (uint32 layer = 0; layer < TerrainComponent::MaxLayers; ++layer)
					weights[layer] = static_cast<float>(planes[layer / 4][layer % 4]);

				weights[targetLayer] = std::clamp(weights[targetLayer] + intensity * factor * 255.0f, 0.0f, 255.0f);
				float sum = 0.0f;
				for (const float weight : weights) sum += weight;
				if (!(sum > 0.0f)) return false;

				bool changed = false;
				for (uint32 layer = 0; layer < TerrainComponent::MaxLayers; ++layer)
				{
					const auto value = static_cast<uint8>(std::lround(std::clamp(weights[layer] / sum * 255.0f, 0.0f, 255.0f)));
					uint8& stored = planes[layer / 4][layer % 4];
					changed |= stored != value;
					stored = value;
				}
				return changed;
			}, &dirtyRegion);

		if (modified)
		{
			terrain.MarkSplatDirty(dirtyRegion);
			terrain.IsDataDirty = true;
			anyModified = true;
		}
	}
	return anyModified;
}

inline bool ApplyAttributePaint(TerrainComponent& terrain, const vec3& hitWorldPos, const glm::mat4& worldMatrix, uint8 attribute, f32 radius)
{
	EnsureLayerData(terrain);
	PixelRect dirtyRegion{};
	const bool modified = ForEachBrushVertex(terrain, hitWorldPos, worldMatrix, radius, 1.0f, [&](std::size_t index, float)
		{
			if (terrain.AttributeData[index] == attribute) return false;
			terrain.AttributeData[index] = attribute;
			return true;
		}, &dirtyRegion);
	if (modified)
	{
		terrain.MarkAttributeDirty(dirtyRegion);
		terrain.IsDataDirty = true;
	}
	return modified;
}
}
