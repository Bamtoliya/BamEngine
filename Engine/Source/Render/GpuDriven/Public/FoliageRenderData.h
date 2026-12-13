#pragma once

#include "Engine_API.h"
#include "InstanceData.h"
#include "RenderCommands.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <optional>

BEGIN(Engine)
class RHIBuffer;
struct Frustum;

inline constexpr uint32 FoliageMotionFirstSubId = 0x10000u;
inline constexpr uint32 FoliageMotionLodSlots = 4u;
inline constexpr uint32 FoliageMaxExactInstanceCount = 1u << 24u;

// 동일 타일의 전역 인스턴스 인덱스와 파트 번호로 겹치지 않는 모션 ID 범위를 예약한다.
inline bool TryGetFoliageMotionBase(uint32 partIndex, uint32 instanceCount, uint32& outBase)
{
	if (instanceCount == 0u || instanceCount > FoliageMaxExactInstanceCount)
		return false;

	const uint64 first = static_cast<uint64>(partIndex) * instanceCount;
	constexpr uint64 available = (static_cast<uint64>((std::numeric_limits<uint32>::max)()) + 1u - FoliageMotionFirstSubId) / FoliageMotionLodSlots;
	if (first >= available || instanceCount > available - first)
		return false;

	outBase = FoliageMotionFirstSubId + static_cast<uint32>(first * FoliageMotionLodSlots);
	return true;
}

struct FoliageGpuInstance
{
	InstanceData instance;
	vec4 centerRadius{ 0.0f }; // 월드 원점과 보수적 경계 반경. 음수 반경은 WPO 경계 미정.
};
static_assert(sizeof(FoliageGpuInstance) == 112 && offsetof(FoliageGpuInstance, centerRadius) == 96);

struct FoliageTreeSpace
{
	mat4 partToModel{ 1.0f };
	mat4 normalToModel{ 1.0f };
	vec4 shape{ 0.0f };
};
static_assert(sizeof(FoliageTreeSpace) == 144 && offsetof(FoliageTreeSpace, normalToModel) == 64 &&
	offsetof(FoliageTreeSpace, shape) == 128);

struct FoliageDrawSource
{
	std::vector<FoliageGpuInstance> instances;
	std::shared_ptr<RHIBuffer> buffer;
	std::array<Mesh*, 3> meshes{};
	std::array<MaterialInterface*, 3> materials{};
	std::array<ResourceHandle<Mesh>, 3> meshOwners{};
	std::array<ResourceHandle<MaterialInterface>, 3> materialOwners{};
	std::array<vec4, 3> shape{};
	std::array<f32, 3> mode{}; // 음수의 절댓값 비트: 바람 1, 수관 2, 빌보드 4, 모델 공통 좌표 8.
	vec4 transition{ 0.0f }; // LOD1 시작/끝, Billboard 시작/끝. 활성 LOD는 앞에서부터 채운다.
	vec2 range{ 0.0f }; // 최대 거리, 거리 페이드 시작. 최대 거리 0은 무제한.
	f32 minDistance = 0.0f; // 포함되는 최소 거리(그림자 포함). 0은 제한 없음.
	f32 densityFalloffDistance = 0.0f; // 이 거리 밖에서 인스턴스를 솎고 남은 것을 키운다. 0은 비활성.
	f32 billboardFadeInEnd = 0.0f; // 빌보드 단독 소스의 페이드인 종료 거리. 0은 비활성.
	std::optional<vec2> shadowRange; // 별도 설정 시 그림자에서만 최대 거리와 페이드 시작을 대체한다.
	std::optional<vec2> modelOnlyRange; // 빌보드를 그리지 않는 비그림자 패스의 대체 거리.
	std::optional<FoliageTreeSpace> treeSpace;
	uint32 lodCount = 1u;
	uint32 motionIdBase = FoliageMotionFirstSubId;
	uint32 motionInstanceCount = FoliageMaxExactInstanceCount; // 타일 전체 인스턴스 수. 0이면 모션 이력 비활성.
	bool mirrored = false;
	bool individualPicking = false;
	std::optional<BoundingBox> bounds;
	bool authoredLod2 = false; // Fixed-orientation card in slot 2. Depth and shadow passes retain LOD1.
	bool castShadows = true;
};

struct FoliagePartInstanceTarget
{
	std::shared_ptr<FoliageDrawSource> source;
	mat4 modelLocalTransform{ 1.0f };
};

// GPU 버퍼 생성 전 사용한다. 실패하면 모든 소스의 인스턴스 목록을 원래대로 유지한다.
ENGINE_API bool AppendFoliagePartInstances(std::span<const FoliagePartInstanceTarget> targets, const FoliageGpuInstance& instance);

struct FoliageDrawBatch
{
	std::shared_ptr<FoliageDrawSource> source;
	RenderObjectId tile{};
	uint32 pickingId = 0u;
	bool allowGpu = false;
	uint32 pickingBase = 0u;
	uint32 pickingCount = 0u;

	// 거리 컬링과 LOD를 위한 기준 카메라.
	std::optional<vec3> lodEye;
};

inline bool IsFoliagePickingRangeValid(const FoliageDrawBatch& batch)
{
	if (batch.pickingBase == 0u) return batch.pickingCount == 0u;
	return batch.pickingBase <= 0x00ffffffu && batch.pickingCount > 0u &&
		batch.pickingCount <= 0x01000000u - batch.pickingBase;
}

struct FoliageLodChoice
{
	uint32 lod = 0u;
	f32 fade = 0.0f;
};

inline vec2 GetFoliageDistanceRange(const FoliageDrawSource& source, bool modelOnly, bool shadowPass)
{
	if (shadowPass && source.shadowRange) return *source.shadowRange;
	if (modelOnly && source.modelOnlyRange) return *source.modelOnlyRange;
	return source.range;
}

// shadowDistance 0은 기존 그림자 거리를 유지한다. 그림자를 표시 거리보다 멀리 늘리지 않는다.
inline void ApplyFoliageShadowPolicy(FoliageDrawSource& source, bool castShadows, f32 shadowDistance)
{
	source.castShadows = castShadows;
	if (!castShadows || !std::isfinite(shadowDistance) || shadowDistance <= 0.0f) return;
	const vec2 range = GetFoliageDistanceRange(source, false, true);
	const f32 maxDistance = range.x > 0.0f ? (std::min)(range.x, shadowDistance) : shadowDistance;
	source.shadowRange = vec2(maxDistance, range.x > 0.0f ? (std::min)(range.y, maxDistance) : maxDistance);
}

inline bool IsFoliageFadeConfigurationValid(const FoliageDrawSource& source)
{
	if (source.authoredLod2 && (source.lodCount != 3u || source.mode[2] == -4.0f || source.billboardFadeInEnd != 0.0f))
		return false;
	if (source.shadowRange || source.modelOnlyRange || source.authoredLod2)
	{
		const auto validRange = [](const std::optional<vec2>& range)
			{
				return !range || (std::isfinite(range->x) && std::isfinite(range->y) &&
					range->x >= 0.0f && range->y >= 0.0f && range->y <= range->x);
			};
		if (!validRange(source.shadowRange) || !validRange(source.modelOnlyRange))
			return false;
		if (!std::isfinite(source.range.x) || !std::isfinite(source.range.y) ||
			source.range.x < 0.0f || source.range.y < 0.0f || source.range.y > source.range.x ||
			source.lodCount == 0u || source.lodCount > static_cast<uint32>(source.meshes.size()))
			return false;
		for (uint32 lod = 0; lod + 1u < source.lodCount; ++lod)
		{
			const f32 start = source.transition[lod * 2u];
			const f32 end = source.transition[lod * 2u + 1u];
			if (!std::isfinite(start) || !std::isfinite(end) || start < 0.0f || end < start ||
				(source.range.x > 0.0f && end > source.range.y) ||
				(lod > 0u && start < source.transition[(lod - 1u) * 2u + 1u]))
				return false;
		}
	}
	if (source.billboardFadeInEnd == 0.0f)
		return true;
	if (!std::isfinite(source.billboardFadeInEnd) || !std::isfinite(source.minDistance) ||
		source.minDistance < 0.0f || source.billboardFadeInEnd < source.minDistance ||
		source.billboardFadeInEnd <= 0.0f || source.lodCount != 1u || source.mode[0] != -4.0f ||
		!std::isfinite(source.range.x) || source.range.x < 0.0f)
		return false;
	return source.range.x == 0.0f ||
		(std::isfinite(source.range.y) && source.billboardFadeInEnd <= source.range.y && source.range.y <= source.range.x);
}

inline constexpr f32 FoliageMinDensityFraction = 0.1f;

struct FoliageDensityThin
{
	f32 scale = 1.0f; // 남은 인스턴스의 균일 확대. 덮는 면적을 유지한다.
	f32 fade = 0.0f;  // 탈락 직전 인스턴스의 디더 페이드(0 보임, 1 사라짐).
};

// foliageCullCS의 ThinFoliage와 같은 규칙. 위치 비트 해시로 인스턴스마다 고정 난수를 정해 CPU·GPU 결과가 같다.
// 남는 비율은 falloff/거리(최소 FoliageMinDensityFraction)이고, 비율 끝 20% 구간의 인스턴스는 페이드로 사라진다.
inline bool ThinFoliageByDistance(f32 falloffDistance, const vec3& center, f32 distance, FoliageDensityThin& result)
{
	result = {};
	if (!(falloffDistance > 0.0f) || !(distance > falloffDistance)) return true;
	const f32 keep = (std::max)(falloffDistance / distance, FoliageMinDensityFraction);
	uint32 h = std::bit_cast<uint32>(center.x) * 0x9E3779B1u ^ std::bit_cast<uint32>(center.z) * 0x85EBCA77u;
	h ^= h >> 16u; h *= 0x7FEB352Du; h ^= h >> 15u; h *= 0x846CA68Bu; h ^= h >> 16u;
	const f32 random = static_cast<f32>(h >> 8u) * (1.0f / 16777216.0f);
	if (random >= keep) return false;
	result.scale = 1.0f / std::sqrt(keep);
	result.fade = std::clamp(5.0f * random / keep - 4.0f, 0.0f, 1.0f);
	return true;
}

// GPU의 foliageCullCS와 같은 규칙. 전환 구간 양쪽의 디더링 임계값은 서로 보완한다.
// 빌보드 페이드 설정은 호출 전에 IsFoliageFadeConfigurationValid로 검증한다.
inline uint32 SelectFoliageLods(const FoliageDrawSource& source, f32 distance, bool modelOnly,
	std::array<FoliageLodChoice, 2>& result, bool shadowPass = false)
{
	modelOnly |= shadowPass;
	if (modelOnly && source.mode[0] == -4.0f) return 0u;
	const vec2 range = GetFoliageDistanceRange(source, modelOnly, shadowPass);
	if (source.minDistance > 0.0f && distance < source.minDistance) return 0u;
	if (range.x > 0.0f && distance > range.x) return 0u;
	if (!modelOnly && source.billboardFadeInEnd > 0.0f)
	{
		const f32 width = source.billboardFadeInEnd - source.minDistance;
		if (width > 0.0f && distance < source.billboardFadeInEnd)
		{
			result[0] = { 0u, (distance - source.minDistance) / width - 1.0f };
			return 1u;
		}
		if (width == 0.0f && distance == source.minDistance)
		{
			result[0] = { 0u, -1.0f };
			return 1u;
		}
	}
	uint32 lod = 0u;
	for (; lod + 1u < source.lodCount; ++lod)
	{
		if (modelOnly && (source.mode[lod + 1u] == -4.0f || (source.authoredLod2 && lod + 1u == 2u))) break;
		const f32 start = source.transition[lod * 2u];
		const f32 end = source.transition[lod * 2u + 1u];
		if (distance < start) break;
		if (distance >= end) continue;

		const f32 fraction = (distance - start) / (end - start);
		if (modelOnly)
		{
			if (fraction >= 0.5f) ++lod;
			break;
		}
		result = { FoliageLodChoice{ lod, fraction }, FoliageLodChoice{ lod + 1u, fraction - 1.0f } };
		return 2u;
	}
	const f32 width = range.x - range.y;
	const f32 fade = width > 0.0f ? std::clamp((distance - range.y) / width, 0.0f, 1.0f) : 0.0f;
	result[0] = { lod, fade };
	return 1u;
}
ENGINE_API void AppendFoliageCpuDraws(const FoliageDrawBatch& batch, const vec3* eye, bool modelOnly, std::vector<StaticDrawCommand>& commands);
ENGINE_API void AppendFoliageCpuDraws(const FoliageDrawBatch& batch, const vec3* eye, bool modelOnly, std::vector<StaticDrawCommand>& commands, bool shadowPass);
ENGINE_API void AppendFoliageCpuDraws(const FoliageDrawBatch& batch, const vec3* eye, bool modelOnly, std::vector<StaticDrawCommand>& commands, bool shadowPass, const Frustum* frustum);
END
