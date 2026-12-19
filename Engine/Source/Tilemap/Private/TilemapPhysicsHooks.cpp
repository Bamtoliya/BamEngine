#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "PhysicsDomainHooks.h"
#include "TilemapComponent.h"
#include "WorldTransformComponent.h"
#include <algorithm>
#include <cmath>
#include <optional>

BEGIN(Engine)

namespace TilemapPhysicsHooksDetail
{
	bool ShouldCollideOneWayPlatform(f32 prevFootY, f32 currFootY, f32 velocityY, f32 platformTopY, f32 tolerance) noexcept
	{
		if (velocityY > 0.0f)
			return false;
		const f32 safeTolerance = std::max(0.0f, tolerance);
		return prevFootY >= platformTopY - safeTolerance && currFootY <= platformTopY + safeTolerance;
	}

	std::optional<f32> FindOneWayTileLandingImpl(
		entt::registry& world,
		entt::entity entity,
		const vec2& boundsMin,
		const vec2& boundsMax,
		const vec2& displacement)
	{
		auto tilemaps = world.view<TilemapComponent, WorldTransformComponent>();
		if (tilemaps.size_hint() == 0 || displacement.y >= 0.f || !IsFinite(displacement))
			return std::nullopt;

		constexpr f32 tolerance = 0.0001f;
		const f32 nextFoot = boundsMin.y + displacement.y;
		const f32 sweepLeft = boundsMin.x + std::min(displacement.x, 0.f);
		const f32 sweepRight = boundsMax.x + std::max(displacement.x, 0.f);
		if (!IsFinite(boundsMin) || !IsFinite(boundsMax) || !std::isfinite(nextFoot) ||
			!std::isfinite(sweepLeft) || !std::isfinite(sweepRight))
			return std::nullopt;

		std::optional<f32> landingTop;
		for (auto [tileEntity, tilemap, transform] : tilemaps.each())
		{
			if (tileEntity == entity || !tilemap.oneWayPlatforms || !IsComponentEnabled<TilemapComponent>(world, tileEntity) ||
				!IsFinite(tilemap.cellSize) || tilemap.cellSize.x <= 0.f || tilemap.cellSize.y <= 0.f)
				continue;
			const auto* flag = world.try_get<FlagComponent>(tileEntity);
			if (flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Paused) ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Dead)))
				continue;

			const mat4& matrix = transform.worldMatrix;
			if (matrix[0].x <= 0.f || matrix[1].y <= 0.f || std::abs(matrix[0].y) > tolerance ||
				std::abs(matrix[1].x) > tolerance || std::abs(matrix[0].z) > tolerance || std::abs(matrix[1].z) > tolerance)
				continue;
			const vec2 cellSize = tilemap.cellSize * vec2(matrix[0].x, matrix[1].y);
			const vec2 origin(matrix[3]);
			if (!IsFinite(cellSize) || !IsFinite(origin) || cellSize.x <= 0.f || cellSize.y <= 0.f)
				continue;

			if (tilemap.chunks.empty() && !tilemap.savedTiles.empty())
				tilemap.RestoreFromSavedTiles();
			for (const auto& [key, chunk] : tilemap.chunks)
			{
				if (!chunk.hasTiles)
					continue;
				const int32 chunkX = static_cast<int32>(key >> 32);
				const int32 chunkY = static_cast<int32>(key & 0xFFFFFFFF);
				const glm::dvec2 chunkMin = glm::dvec2(origin) + glm::dvec2(chunkX, chunkY) * double(CHUNK_SIZE) * glm::dvec2(cellSize);
				const glm::dvec2 chunkMax = chunkMin + glm::dvec2(cellSize) * double(CHUNK_SIZE);
				if (chunkMax.x <= sweepLeft || chunkMin.x >= sweepRight ||
					chunkMax.y < nextFoot - tolerance || chunkMin.y >= boundsMin.y + tolerance)
					continue;

				for (int32 y = 0; y < CHUNK_SIZE; ++y)
				{
					const double top = chunkMin.y + (y + 1) * double(cellSize.y);
					if (top < nextFoot - tolerance || top > boundsMin.y + tolerance)
						continue;
					const auto topY = static_cast<f32>(top);
					if ((landingTop && topY <= *landingTop) ||
						!ShouldCollideOneWayPlatform(boundsMin.y, nextFoot, displacement.y, topY, tolerance))
						continue;

					const f32 fraction = std::clamp((topY - boundsMin.y) / displacement.y, 0.f, 1.f);
					const f32 bodyLeft = boundsMin.x + displacement.x * fraction;
					const f32 bodyRight = boundsMax.x + displacement.x * fraction;
					for (int32 x = 0; x < CHUNK_SIZE; ++x)
					{
						const double left = chunkMin.x + x * double(cellSize.x);
						const auto& tile = chunk.tiles[y * CHUNK_SIZE + x];
						if (left < bodyRight && left + cellSize.x > bodyLeft && tilemap.ResolveTileSprite(tile).IsValid())
						{
							landingTop = topY;
							break;
						}
					}
				}
			}
		}

		if (!landingTop)
			return std::nullopt;
		return *landingTop - boundsMin.y;
	}

	struct PhysicsTilemapHooksAutoRegister
	{
		PhysicsTilemapHooksAutoRegister()
		{
			PhysicsTilemapHooks hooks{};
			hooks.FindOneWayTileLanding = &FindOneWayTileLandingImpl;
			PhysicsDomainHooks::SetTilemapHooks(hooks);
		}
	};
	PhysicsTilemapHooksAutoRegister g_PhysicsTilemapHooksAutoRegister;
}

END
