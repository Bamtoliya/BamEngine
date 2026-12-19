#include "LandscapeConversion.h"
#include "LandscapeComponent.h"
#include "TerrainUtility.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "TransformSystem.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace
{
	using namespace Engine;

	constexpr f32 GridTolerance = 0.001f; // 1mm

	struct Candidate
	{
		entt::entity Entity = entt::null;
		entt::entity Parent = entt::null;
	};

	struct Group
	{
		std::vector<Candidate> Tiles;
		vec3 Origin{ 0.0f }; // 부모 공간 기준 TileX=TileZ=0 위치
		const char* LastRejectReason = nullptr;
	};

	bool SameLayers(const TerrainComponent& a, const TerrainComponent& b)
	{
		return a.TerrainMaterial == b.TerrainMaterial && a.WaterMaterial == b.WaterMaterial &&
			std::ranges::equal(a.Layers, b.Layers, [](const TerrainLayerSlot& l, const TerrainLayerSlot& r) { return l.Layer == r.Layer; });
	}

	vec3 GridOffset(const TerrainComponent& terrain)
	{
		return vec3(static_cast<f32>(terrain.TileX) * terrain.Width, 0.0f, static_cast<f32>(terrain.TileZ) * terrain.Length);
	}

	// 랜드스케이프 Transform(부모 공간)에서 격자 오프셋만큼 떨어진 타일의 부모 공간 위치.
	vec3 TilePosition(const TransformComponent& landscape, const vec3& origin, const vec3& offset)
	{
		return origin + landscape.rotation * (landscape.scale * offset);
	}

	// 대표 타일(그룹의 첫 타일)과 같은 랜드스케이프로 묶을 수 없으면 이유를 돌려준다(5절 규칙 3).
	const char* RejectReason(const entt::registry& world, const Group& group, const Candidate& candidate)
	{
		const auto& head = group.Tiles.front();
		if (head.Parent != candidate.Parent) return "different parent";
		const auto& a = world.get<TerrainComponent>(head.Entity);
		const auto& b = world.get<TerrainComponent>(candidate.Entity);
		if (a.Width != b.Width || a.Length != b.Length || a.Resolution != b.Resolution || a.MaxHeight != b.MaxHeight)
			return "different Width/Length/Resolution/MaxHeight";
		if (!SameLayers(a, b)) return "different material or layers";
		const auto& ta = world.get<TransformComponent>(head.Entity);
		const auto& tb = world.get<TransformComponent>(candidate.Entity);
		if (ta.absolute != ETransformAbsolute::None || tb.absolute != ETransformAbsolute::None) return "absolute transform channels";
		if (std::abs(glm::dot(ta.rotation, tb.rotation)) < 1.0f - 1.0e-6f || glm::any(glm::greaterThan(glm::abs(ta.scale - tb.scale), vec3(1.0e-5f))))
			return "different rotation or scale";
		for (const auto& tile : group.Tiles)
		{
			const auto& other = world.get<TerrainComponent>(tile.Entity);
			if (other.TileX == b.TileX && other.TileZ == b.TileZ) return "duplicate TileX/TileZ";
		}
		// 위치가 격자와 맞으면 높이(Y)도 같다.
		if (glm::length(TilePosition(ta, group.Origin, GridOffset(b)) - tb.position) > GridTolerance) return "position off the TileX/TileZ grid";
		return nullptr;
	}

	// LOD·스트리밍·셰이딩·식생 설정이 같은가(5절 규칙 5).
	bool SameSecondarySettings(const TerrainComponent& a, const TerrainComponent& b)
	{
		return a.EnableChunkLOD == b.EnableChunkLOD && a.ChunkCountPerAxis == b.ChunkCountPerAxis &&
			a.LOD0Distance == b.LOD0Distance && a.LOD1Distance == b.LOD1Distance && a.LOD2Distance == b.LOD2Distance &&
			a.LODHysteresis == b.LODHysteresis && a.StreamingLoadDistance == b.StreamingLoadDistance &&
			a.TileStreamingDistance == b.TileStreamingDistance && a.ProxyLodDistance == b.ProxyLodDistance &&
			a.HeightBlendContrast == b.HeightBlendContrast && a.MacroTilingScale == b.MacroTilingScale &&
			a.MacroBlendStartDistance == b.MacroBlendStartDistance && a.MacroBlendEndDistance == b.MacroBlendEndDistance &&
			a.MacroBlendStrength == b.MacroBlendStrength &&
			a.ApplyCliffLayer == b.ApplyCliffLayer &&
			a.CliffLayerIndex == b.CliffLayerIndex &&
			a.CliffStartSlopeDeg == b.CliffStartSlopeDeg &&
			a.CliffEndSlopeDeg == b.CliffEndSlopeDeg &&
			a.WalkableMaxSlopeDeg == b.WalkableMaxSlopeDeg &&
			a.EnableGpuFoliage == b.EnableGpuFoliage &&
			std::ranges::equal(a.FoliageLayers, b.FoliageLayers, [](const auto& left, const auto& right)
				{
					return left.UseFoliageType == right.UseFoliageType && left.TypeHandle == right.TypeHandle;
				});
	}

	LandscapeComponent MakeLandscape(const TerrainComponent& tile)
	{
		LandscapeComponent landscape;
		landscape.TileWidth = tile.Width;
		landscape.TileLength = tile.Length;
		landscape.MaxHeight = tile.MaxHeight;
		landscape.TileResolution = tile.Resolution;
		landscape.ChunkCountPerAxis = tile.ChunkCountPerAxis;
		landscape.EnableChunkLOD = tile.EnableChunkLOD;
		landscape.LOD0Distance = tile.LOD0Distance;
		landscape.LOD1Distance = tile.LOD1Distance;
		landscape.LOD2Distance = tile.LOD2Distance;
		landscape.LODHysteresis = tile.LODHysteresis;
		landscape.StreamingLoadDistance = tile.StreamingLoadDistance;
		landscape.TileStreamingDistance = tile.TileStreamingDistance;
		landscape.ProxyLodDistance = tile.ProxyLodDistance;
		landscape.TerrainMaterial = tile.TerrainMaterial;
		landscape.WaterMaterial = tile.WaterMaterial;
		landscape.Layers = tile.Layers;
		landscape.HeightBlendContrast = tile.HeightBlendContrast;
		landscape.MacroTilingScale = tile.MacroTilingScale;
		landscape.MacroBlendStartDistance = tile.MacroBlendStartDistance;
		landscape.MacroBlendEndDistance = tile.MacroBlendEndDistance;
		landscape.MacroBlendStrength = tile.MacroBlendStrength;
		landscape.ApplyCliffLayer = tile.ApplyCliffLayer;
		landscape.CliffLayerIndex = tile.CliffLayerIndex;
		landscape.CliffStartSlopeDeg = tile.CliffStartSlopeDeg;
		landscape.CliffEndSlopeDeg = tile.CliffEndSlopeDeg;
		landscape.WalkableMaxSlopeDeg = tile.WalkableMaxSlopeDeg;
		landscape.FoliageLayers = tile.FoliageLayers;
		landscape.EnableGpuFoliage = tile.EnableGpuFoliage;
		return landscape;
	}
}

Engine::LandscapeConversionResult Engine::ConvertLegacyTerrainsToLandscapes(Scene& scene)
{
	LandscapeConversionResult result;
	auto& world = scene.GetRegistry();

	std::vector<Candidate> candidates;
	for (auto [entity, terrain] : world.view<TerrainComponent>().each())
	{
		// 이미 랜드스케이프 타일이거나 Transform이 없는 지형은 건드리지 않는다(규칙 7).
		if (TerrainUtility::IsLandscapeTile(world, entity) || world.all_of<LandscapeComponent>(entity) ||
			!world.all_of<TransformComponent, WorldTransformComponent>(entity) || !scene.FindEntity(entity)) continue;
		const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
		candidates.push_back({ entity, hierarchy ? hierarchy->parent : entt::null });
	}
	if (candidates.empty()) return result;

	// 대표 타일이 그룹의 첫 타일이 되도록 TileZ, TileX 순으로 정렬한다(규칙 5).
	std::ranges::sort(candidates, [&](const Candidate& l, const Candidate& r)
	{
		const auto& a = world.get<TerrainComponent>(l.Entity);
		const auto& b = world.get<TerrainComponent>(r.Entity);
		return a.TileZ != b.TileZ ? a.TileZ < b.TileZ : a.TileX < b.TileX;
	});

	std::vector<Group> groups;
	for (const auto& candidate : candidates)
	{
		const char* reason = nullptr;
		auto joined = std::ranges::find_if(groups, [&](const Group& group)
		{
			reason = RejectReason(world, group, candidate);
			return reason == nullptr;
		});
		if (joined != groups.end())
		{
			joined->Tiles.push_back(candidate);
			continue;
		}
		auto& transform = world.get<TransformComponent>(candidate.Entity);
		static_cast<void>(transform.SynchronizeRotation());
		const auto& terrain = world.get<TerrainComponent>(candidate.Entity);
		Group group;
		group.Tiles.push_back(candidate);
		group.Origin = transform.position - transform.rotation * (transform.scale * GridOffset(terrain));
		group.LastRejectReason = groups.empty() ? nullptr : reason;
		groups.push_back(std::move(group));
	}

	for (auto& group : groups)
	{
		const auto head = group.Tiles.front();
		auto& headTerrain = world.get<TerrainComponent>(head.Entity);
		auto landscapeTransform = world.get<TransformComponent>(head.Entity);
		if (group.Tiles.size() == 1)
		{
			// 묶이지 않은 지형은 타일 1개짜리 랜드스케이프가 된다. 랜드스케이프 Transform = 기존 지형 Transform(규칙 4).
			if (group.LastRejectReason)
				ENGINE_LOG_WARN("Landscape conversion: terrain {} kept as a single-tile landscape ({}).",
					entt::to_integral(head.Entity), group.LastRejectReason);
			headTerrain.TileX = 0;
			headTerrain.TileZ = 0;
		}
		else
		{
			landscapeTransform.position = group.Origin;
			for (const auto& tile : group.Tiles)
				result.UsedRepresentativeSettings |= !SameSecondarySettings(headTerrain, world.get<TerrainComponent>(tile.Entity));
		}

		// 랜드스케이프는 원래 부모 아래에 둔다(규칙 6). 위치는 부모 공간 값이므로 계층만 직접 잇는다.
		const Entity landscape = scene.CreateEntity();
		const auto handle = landscape.GetEntityHandle();
		world.emplace<NameComponent>(handle, L"Landscape");
		world.emplace<FlagComponent>(handle, EEntityFlag::Default);
		world.emplace<TransformComponent>(handle, landscapeTransform);
		world.emplace<WorldTransformComponent>(handle);
		world.emplace<LandscapeComponent>(handle, MakeLandscape(headTerrain));
		auto& link = world.emplace<HierarchyComponent>(handle);
		if (head.Parent != entt::null)
		{
			link.parent = head.Parent;
			world.get<HierarchyComponent>(head.Parent).children.push_back(handle);
		}

		// 월드 행렬을 보존하며 타일을 옮긴 뒤 격자 값으로 정확히 맞춘다(규칙 2).
		std::vector<Entity> tiles;
		for (const auto& tile : group.Tiles) tiles.push_back(scene.FindEntity(tile.Entity));
		const auto reparent = scene.ReparentEntities(tiles, landscape);
		if (reparent != EntityReparentResult::Success)
		{
			ENGINE_LOG_WARN("Landscape conversion: could not attach terrain {} to its landscape (result {}).",
				entt::to_integral(head.Entity), static_cast<int32>(reparent));
			static_cast<void>(scene.DestroyEntity(landscape));
			continue;
		}
		result.TerrainCount += static_cast<uint32>(group.Tiles.size());
		++result.LandscapeCount;
	}

	TerrainUtility::SyncLandscapeTiles(world);
	if (!TransformSystem::UpdateHierarchy(world)) ENGINE_LOG_WARN("Landscape conversion: transform update rejected.");
	return result;
}
