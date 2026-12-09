#pragma once

#include "Engine_API.h"
#include "InstanceData.h"
#include "RenderCommands.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>

BEGIN(Engine)
class RHIBuffer;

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

inline bool IsFoliageFadeConfigurationValid(const FoliageDrawSource& source)
{
	if (source.shadowRange || source.modelOnlyRange)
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
		if (modelOnly && source.mode[lod + 1u] == -4.0f) break;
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
END
