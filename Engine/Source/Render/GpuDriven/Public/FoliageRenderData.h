#pragma once

#include "InstanceData.h"
#include "RenderCommands.h"
#include <algorithm>
#include <cstddef>

BEGIN(Engine)
class RHIBuffer;

struct FoliageGpuInstance
{
	InstanceData instance;
	vec4 centerRadius{ 0.0f }; // 월드 원점과 보수적 경계 반경. 음수 반경은 WPO 경계 미정.
};
static_assert(sizeof(FoliageGpuInstance) == 112 && offsetof(FoliageGpuInstance, centerRadius) == 96);

struct FoliageDrawSource
{
	std::vector<FoliageGpuInstance> instances;
	std::shared_ptr<RHIBuffer> buffer;
	std::array<Mesh*, 3> meshes{};
	std::array<MaterialInterface*, 3> materials{};
	std::array<vec4, 3> shape{};
	std::array<f32, 3> mode{}; // 음수의 절댓값 비트: 바람 1, 수관 2, 빌보드 4.
	vec4 transition{ 0.0f }; // LOD1 시작/끝, Billboard 시작/끝. 활성 LOD는 앞에서부터 채운다.
	vec2 range{ 0.0f }; // 최대 거리, 거리 페이드 시작. 최대 거리 0은 무제한.
	uint32 lodCount = 1u;
	bool mirrored = false;
	std::optional<BoundingBox> bounds;
};

struct FoliageDrawBatch
{
	std::shared_ptr<FoliageDrawSource> source;
	RenderObjectId tile{};
	uint32 pickingId = 0u;
	bool allowGpu = false;
};

struct FoliageLodChoice
{
	uint32 lod = 0u;
	f32 fade = 0.0f;
};

// GPU의 foliageCullCS와 같은 규칙. 전환 구간 양쪽의 디더링 임계값은 서로 보완한다.
inline uint32 SelectFoliageLods(const FoliageDrawSource& source, f32 distance, bool shadow,
	std::array<FoliageLodChoice, 2>& result)
{
	if (source.range.x > 0.0f && distance > source.range.x) return 0u;
	uint32 lod = 0u;
	for (; lod + 1u < source.lodCount; ++lod)
	{
		if (shadow && source.mode[lod + 1u] == -4.0f) break;
		const f32 start = source.transition[lod * 2u];
		const f32 end = source.transition[lod * 2u + 1u];
		if (distance < start) break;
		if (distance >= end) continue;

		const f32 fraction = (distance - start) / (end - start);
		if (shadow)
		{
			if (fraction >= 0.5f) ++lod;
			break;
		}
		result = { FoliageLodChoice{ lod, fraction }, FoliageLodChoice{ lod + 1u, fraction - 1.0f } };
		return 2u;
	}
	const f32 width = source.range.x - source.range.y;
	const f32 fade = width > 0.0f ? std::clamp((distance - source.range.y) / width, 0.0f, 1.0f) : 0.0f;
	result[0] = { lod, fade };
	return 1u;
}
void AppendFoliageCpuDraws(const FoliageDrawBatch& batch, const vec3* eye, bool modelOnly, std::vector<StaticDrawCommand>& commands);
END
