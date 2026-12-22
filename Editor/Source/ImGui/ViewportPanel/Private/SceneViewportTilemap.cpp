#include "SceneViewportPanel.h"
#include "SceneViewportCoordinates.h"
#include "Application.h"
#include "ComponentEnable.h"
#include "Entity.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "SceneEditHistory.h"
#include "InputManager.h"
#include "ImGuiManager.h"
#if BAM_WITH_TILEMAP_MODULE
#include "TilePalettePanel.h"
#include "TilemapComponent.h"
#endif
#include "FlagComponent.h"
#include "WorldTransformComponent.h"
#include "Ray.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#if BAM_WITH_TILEMAP_MODULE
static void DrawTilemapCellGrid(const Engine::TilemapComponent& tilemap, const mat4& localToClip,
	const ImVec2& imagePos, const ImVec2& imageSize)
{
	const vec2 cellSize = tilemap.cellSize;
	const float w = localToClip[3].w;
	if (!(cellSize.x > 0.0f && cellSize.y > 0.0f && w > 0.0f) || !std::isfinite(w))
		return;

	const vec3 origin = vec3(localToClip[3]) / w;
	const vec3 stepX = vec3(localToClip[0]) * (cellSize.x / w);
	const vec3 stepY = vec3(localToClip[1]) * (cellSize.y / w);
	const glm::mat2 cellToNdc{ vec2(stepX), vec2(stepY) };
	const float determinant = glm::determinant(cellToNdc);
	if (!std::isfinite(determinant) || determinant == 0.0f)
		return;

	const glm::mat2 ndcToCell = glm::inverse(cellToNdc);
	const vec2 center = ndcToCell * -vec2(origin);
	const vec2 halfExtent = glm::abs(ndcToCell[0]) + glm::abs(ndcToCell[1]);
	const vec2 first = glm::floor(center - halfExtent);
	const vec2 last = glm::ceil(center + halfExtent);
	const vec2 span = last - first;

	constexpr float maxVisibleCells = 128.0f;
	if (!(span.x >= 0.0f && span.y >= 0.0f && span.x <= maxVisibleCells && span.y <= maxVisibleCells))
		return;

	const vec2 depthPerCell(stepX.z, stepY.z);
	const float centerDepth = origin.z + glm::dot(depthPerCell, center);
	const float depthExtent = std::abs(glm::dot(depthPerCell, ndcToCell[0])) +
		std::abs(glm::dot(depthPerCell, ndcToCell[1]));
	if (!(centerDepth - depthExtent >= 0.0f && centerDepth + depthExtent <= 1.0f))
		return;

	const auto toScreen = [&](float x, float y)
		{
			const vec2 ndc = vec2(origin) + cellToNdc * vec2(x, y);
			return ImVec2(imagePos.x + (ndc.x * 0.5f + 0.5f) * imageSize.x,
				imagePos.y + (0.5f - ndc.y * 0.5f) * imageSize.y);
		};

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	drawList->PushClipRect(imagePos, ImVec2(imagePos.x + imageSize.x, imagePos.y + imageSize.y), true);
	constexpr ImU32 color = IM_COL32(150, 190, 230, 105);

	for (int i = 0; i <= static_cast<int>(span.x); ++i)
	{
		const float x = first.x + static_cast<float>(i);
		drawList->AddLine(toScreen(x, first.y), toScreen(x, last.y), color);
	}
	for (int i = 0; i <= static_cast<int>(span.y); ++i)
	{
		const float y = first.y + static_cast<float>(i);
		drawList->AddLine(toScreen(first.x, y), toScreen(last.x, y), color);
	}

	drawList->PopClipRect();
}

#endif

bool SceneViewportPanel::HandleTilemapPainting(bool imageHovered)
{
#if !BAM_WITH_TILEMAP_MODULE
	(void)imageHovered;
	m_IsTilemapPaintingActive = false;
	m_IsTileBoxFillDragging = false;
	return false;
#else
	auto* palette = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
	if (!palette || !palette->IsOpen())
	{
		m_IsTilemapPaintingActive = false;
		m_IsTileBoxFillDragging = false;
		return false;
	}

	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	if (!activeScene) return false;

	const Entity targetEntity = SelectionManager::Get().GetPrimarySelectedEntity();
	auto& registry = activeScene->GetRegistry();

	entt::entity tilemapEntity = entt::null;
	Engine::TilemapComponent* tilemap = nullptr;
	Engine::WorldTransformComponent* worldTransform = nullptr;

	if (targetEntity && targetEntity.GetScene() == activeScene)
	{
		tilemapEntity = targetEntity.GetEntityHandle();
		tilemap = registry.try_get<Engine::TilemapComponent>(tilemapEntity);
		if (tilemap && !IsComponentEnabled(registry, tilemapEntity, *tilemap))
		{
			m_IsTilemapPaintingActive = false;
			m_IsTileBoxFillDragging = false;
			return false;
		}
		worldTransform = registry.try_get<Engine::WorldTransformComponent>(tilemapEntity);
	}

	const bool hasSelectedTilemap = tilemap != nullptr && worldTransform != nullptr;
	if (!hasSelectedTilemap)
	{
		auto view = registry.view<Engine::TilemapComponent, Engine::WorldTransformComponent, Engine::FlagComponent>();
		for (auto [ent, tm, wt, flag] : view.each())
		{
			if (IsComponentEnabled(registry, ent, tm) && flag.IsActiveInHierarchy() &&
				!HasFlag(flag.effectiveFlags, Engine::EEntityFlag::Dead))
			{
				tilemapEntity = ent;
				tilemap = &tm;
				worldTransform = &wt;
				break;
			}
		}
	}

	if (!tilemap || !worldTransform)
	{
		m_IsTilemapPaintingActive = false;
		m_IsTileBoxFillDragging = false;
		return false;
	}

	const mat4& worldMatrix = worldTransform->worldMatrix;
	const auto cameraBuffer = GetActiveCameraBuffer();
	if (!cameraBuffer.has_value())
		return false;

	if (IsOrthographic() && hasSelectedTilemap)
	{
		DrawTilemapCellGrid(*tilemap, cameraBuffer->viewProjMatrix * worldMatrix,
			m_ImageScreenPos, m_ImageSize);
	}
	Engine::Ray ray;
	float maxDist = 2000.0f;
	const auto screenMouse = InputManager::Get().GetScreenMousePosition();
	const ImVec2 mousePos(screenMouse.x, screenMouse.y);
	if (!ScreenPosToRay(mousePos, ray, maxDist)) return false;

	const vec3 planeNormal = glm::normalize(vec3(worldMatrix[2]));
	const vec3 planePoint = vec3(worldMatrix[3]);

	const float denom = glm::dot(ray.direction, planeNormal);
	if (std::abs(denom) < 1e-5f) return false;

	const float t = glm::dot(planePoint - ray.origin, planeNormal) / denom;
	if (t < 0.0f || t > maxDist) return false;

	const vec3 hitWorldPos = ray.origin + ray.direction * t;
	const mat4 invWorld = glm::inverse(worldMatrix);
	const vec4 localHit = invWorld * vec4(hitWorldPos, 1.0f);

	const vec2 cellCoord = tilemap->WorldToCell(vec2(localHit.x, localHit.y));
	const int32 cellX = static_cast<int32>(cellCoord.x);
	const int32 cellY = static_cast<int32>(cellCoord.y);

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const ETileBrushMode brushMode = palette->GetBrushMode();
	const auto selectedSprite = palette->GetSelectedSprite();

	auto getCellScreenQuad = [&](int32 cx, int32 cy, ImVec2 outScreen[4]) -> bool
	{
		const vec2 cellSize = tilemap->cellSize;
		const vec2 minLocal = tilemap->CellToWorld(cx, cy);
		const vec2 maxLocal = minLocal + cellSize;

		const vec3 corners[4] = {
			vec3(worldMatrix * vec4(minLocal.x, minLocal.y, 0.0f, 1.0f)),
			vec3(worldMatrix * vec4(maxLocal.x, minLocal.y, 0.0f, 1.0f)),
			vec3(worldMatrix * vec4(maxLocal.x, maxLocal.y, 0.0f, 1.0f)),
			vec3(worldMatrix * vec4(minLocal.x, maxLocal.y, 0.0f, 1.0f))
		};

		for (int i = 0; i < 4; ++i)
		{
			if (!WorldToViewportScreen(corners[i], cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, outScreen[i]))
				return false;
		}
		return true;
	};

	if (imageHovered)
	{
		ImU32 highlightColor = IM_COL32(255, 220, 50, 220);
		if (brushMode == ETileBrushMode::Erase) highlightColor = IM_COL32(255, 60, 60, 220);
		else if (brushMode == ETileBrushMode::BoxFill) highlightColor = IM_COL32(50, 220, 255, 220);
		else if (brushMode == ETileBrushMode::Picker) highlightColor = IM_COL32(200, 100, 255, 220);

		if (m_IsTileBoxFillDragging && brushMode == ETileBrushMode::BoxFill)
		{
			const int32 startX = static_cast<int32>(m_TileBoxFillStartCell.x);
			const int32 startY = static_cast<int32>(m_TileBoxFillStartCell.y);
			const int32 x0 = std::min(startX, cellX);
			const int32 x1 = std::max(startX, cellX);
			const int32 y0 = std::min(startY, cellY);
			const int32 y1 = std::max(startY, cellY);

			for (int32 y = y0; y <= y1; ++y)
			{
				for (int32 x = x0; x <= x1; ++x)
				{
					ImVec2 quad[4];
					if (getCellScreenQuad(x, y, quad))
					{
						drawList->AddPolyline(quad, 4, highlightColor, ImDrawFlags_Closed, 1.5f);
					}
				}
			}
		}
		else
		{
			ImVec2 quad[4];
			if (getCellScreenQuad(cellX, cellY, quad))
			{
				if (brushMode == ETileBrushMode::Paint && selectedSprite.IsValid() && selectedSprite.Get())
				{
					auto* sp = selectedSprite.Get();
					if (auto* tex = sp->GetTexture(); tex && tex->GetRHITexture())
					{
						const ImTextureID texID = ImGuiManager::Get().GetImGuiTextureID(tex->GetRHITexture());
						const vec4 uv = sp->GetUVTransform();
						drawList->AddImageQuad(texID, quad[0], quad[1], quad[2], quad[3],
							ImVec2(uv.x, uv.y + uv.w), ImVec2(uv.x + uv.z, uv.y + uv.w),
							ImVec2(uv.x + uv.z, uv.y), ImVec2(uv.x, uv.y),
							IM_COL32(255, 255, 255, 140));
					}
				}
				drawList->AddPolyline(quad, 4, highlightColor, ImDrawFlags_Closed, 2.0f);
			}
		}
	}

	auto& history = Application::Get().GetEditHistory();
	auto& input = InputManager::Get();
	const bool leftDown = input.IsMouseButtonDown(EMouseButton::Left);
	const bool leftHeld = input.IsMouseButtonPressed(EMouseButton::Left);
	const bool hasAutotileRule = !tilemap->autotileSprites.empty() && tilemap->autotileSprites.front().IsValid();

	const bool canUseBrush = brushMode == ETileBrushMode::Autotile ? hasSelectedTilemap && hasAutotileRule :
		brushMode == ETileBrushMode::Erase || brushMode == ETileBrushMode::Picker || selectedSprite.IsValid();

	const bool sameStrokeTarget = m_TilemapStrokeEntity == tilemapEntity &&
		m_TilemapStrokeRevision == history.Revision();
	if (m_IsTilemapPaintingActive && !sameStrokeTarget)
	{
		m_IsTilemapPaintingActive = false;
		m_IsTileBoxFillDragging = false;
	}

	if (input.IsMouseButtonPressed(EMouseButton::Right)) return false;

	if (imageHovered && leftDown && canUseBrush)
	{
		history.Flush();
		m_IsTilemapPaintingActive = true;
		m_TilemapStrokeEntity = tilemapEntity;
		m_TilemapStrokeRevision = history.Revision();
		m_IsTileBoxFillDragging = brushMode == ETileBrushMode::BoxFill;
		m_TileBoxFillStartCell = cellCoord;
	}

	if (!m_IsTilemapPaintingActive) return imageHovered && canUseBrush;

	const auto recordEdit = [&](auto edit, bool merge)
		{
			const std::array targets{ tilemapEntity };
			auto before = SceneEditSnapshot::Capture(*activeScene, targets);
			if (!before || !edit()) return;

			tilemap->SyncSavedTiles();
			history.Record(std::move(before), SceneEditSnapshot::Capture(*activeScene, targets),
				"History.Command.PaintTilemap", merge);
		};

	if (leftHeld && imageHovered && canUseBrush && !m_IsTileBoxFillDragging)
	{
		const auto* cell = tilemap->GetTile(cellX, cellY);
		switch (brushMode)
		{
		case ETileBrushMode::Autotile:
			if (!cell || !cell->isAutotile)
				recordEdit([&] { return tilemap->SetAutotile(cellX, cellY); }, true);
			break;
		case ETileBrushMode::Paint:
			if (!cell || cell->isAutotile || cell->sprite != selectedSprite || cell->color != vec4(1.0f))
				recordEdit([&] { return tilemap->SetTile(cellX, cellY, selectedSprite); }, true);
			break;
		case ETileBrushMode::Erase:
			if (cell) recordEdit([&] { return tilemap->ClearTile(cellX, cellY); }, true);
			break;
		case ETileBrushMode::Picker:
			if (leftDown && cell && tilemap->ResolveTileSprite(*cell).IsValid())
			{
				palette->SetSelectedSprite(tilemap->ResolveTileSprite(*cell));
				palette->SetBrushMode(ETileBrushMode::Paint);
			}
			break;
		case ETileBrushMode::BoxFill:
			break;
		}
	}

	if (!leftHeld)
	{
		if (m_IsTileBoxFillDragging && brushMode == ETileBrushMode::BoxFill && selectedSprite.IsValid())
		{
			recordEdit([&]
				{
					const int32 startX = static_cast<int32>(m_TileBoxFillStartCell.x);
					const int32 startY = static_cast<int32>(m_TileBoxFillStartCell.y);
					bool changed = false;
					for (int32 y = std::min(startY, cellY); y <= std::max(startY, cellY); ++y)
					{
						for (int32 x = std::min(startX, cellX); x <= std::max(startX, cellX); ++x)
							changed |= tilemap->SetTile(x, y, selectedSprite);
					}
					return changed;
				}, false);
		}

		history.Flush();
		m_IsTilemapPaintingActive = false;
		m_IsTileBoxFillDragging = false;
	}

	return imageHovered && (canUseBrush || m_IsTilemapPaintingActive);
#endif
}
