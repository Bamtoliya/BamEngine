#include "SceneViewportPanel.h"
#include "SceneViewportCoordinates.h"
#include "Application.h"
#include "CameraBuffer.h"
#include "ComponentEnable.h"
#include "Entity.h"
#include "InputManager.h"
#include "Scene.h"
#include "SceneEditHistory.h"
#include "WorldTransformComponent.h"
#include "Collision.h"
#include "HierarchyComponent.h"
#include "HitResult.h"
#include "LandscapeComponent.h"
#include "Mesh.h"
#include "Ray.h"
#include "SceneManager.h"
#include "TerrainComponent.h"
#if BAM_WITH_TERRAIN_MODULE
#include "TerrainEditor.h"
#endif
#include "TerrainUtility.h"
#include "TimeManager.h"
#include "WaterQuery.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <limits>
#include <vector>

void SceneViewportPanel::DrawTerrainAttributeOverlay(const Engine::TerrainComponent& terrain, const glm::mat4& worldMatrix)
{
	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!cameraBuffer || !Engine::TerrainUtility::TryGetGridLayout(terrain.Resolution, axisCount, sampleCount) ||
		terrain.AttributeData.size() != sampleCount || terrain.HeightData.size() != sampleCount)
		return;

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const float stepX = terrain.Width / static_cast<float>(terrain.Resolution);
	const float stepZ = terrain.Length / static_cast<float>(terrain.Resolution);
	const float halfW = terrain.Width * 0.5f;
	const float halfL = terrain.Length * 0.5f;
	for (std::size_t index = 0; index < sampleCount; ++index)
	{
		const uint8 attribute = terrain.AttributeData[index];
		if (attribute == static_cast<uint8>(Engine::ETerrainAttribute::None)) continue;
		const float x = static_cast<float>(index % axisCount) * stepX - halfW;
		const float z = static_cast<float>(index / axisCount) * stepZ - halfL;
		// 높이는 셰이더와 같이 0~1 값에 MaxHeight를 곱한다. 지면에 가려지지 않게 살짝 띄운다.
		const glm::vec3 world = glm::vec3(worldMatrix * glm::vec4(x, terrain.HeightData[index] * terrain.MaxHeight + 0.05f, z, 1.0f));
		ImVec2 screen{};
		if (!WorldToViewportScreen(world, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, screen)) continue;
		ImU32 color = IM_COL32(255, 70, 60, 220);
		if (attribute == static_cast<uint8>(Engine::ETerrainAttribute::Water)) color = IM_COL32(60, 140, 255, 220);
		else if (attribute == static_cast<uint8>(Engine::ETerrainAttribute::Hole)) color = IM_COL32(180, 70, 255, 220);
		drawList->AddCircleFilled(screen, 3.0f, color);
	}
}

namespace
{
	using TerrainTileBefore = std::vector<std::pair<entt::entity, Engine::TerrainComponent>>;

	// 스트로크에서 처음 바뀌기 전의 타일 지형을 Undo용으로 복사해 둔다.
	void RememberTileBefore(const entt::registry& registry, entt::entity tile, TerrainTileBefore& before)
	{
		if (std::ranges::none_of(before, [tile](const auto& entry) { return entry.first == tile; }))
			before.emplace_back(tile, registry.get<Engine::TerrainComponent>(tile));
	}

	struct TerrainBrushTargets
	{
		std::vector<entt::entity> Tiles;      // 레이캐스트할 지형(랜드스케이프면 켜진 타일 전부)
		entt::entity Landscape = entt::null;  // 영역 경로로 편집할 랜드스케이프. null이면 맞은 지형 하나만 편집한다
		glm::mat4 LandscapeWorld{ 1.0f };
		glm::mat4 ToLandscapeLocal{ 1.0f };
		glm::vec3 LandscapeCenterLocal{ 0.0f };
	};

	// R2-3: 대상이 랜드스케이프 타일이면 같은 랜드스케이프의 타일 전체를 브러시 대상으로 삼는다.
	TerrainBrushTargets CollectTerrainBrushTargets(entt::registry& registry, entt::entity target)
	{
		TerrainBrushTargets out;
		const entt::entity landscape = Engine::TerrainUtility::FindOwningLandscape(registry, target);
		const auto* hierarchy = landscape != entt::null ? registry.try_get<Engine::HierarchyComponent>(landscape) : nullptr;
		if (!hierarchy)
		{
			out.Tiles.push_back(target);
			return out;
		}
		for (const entt::entity child : hierarchy->children)
			if (registry.valid(child) && TryGetEnabledComponent<Engine::TerrainComponent>(registry, child) && registry.all_of<Engine::WorldTransformComponent>(child))
				out.Tiles.push_back(child);

		// R5-2: ScatterLandscapeRegion이 활성 편집 레이어 델타를 지원하므로 랜드스케이프 영역 경로를 그대로 사용한다.
		const auto* transform = registry.try_get<Engine::WorldTransformComponent>(landscape);
		const auto* settings = registry.try_get<Engine::LandscapeComponent>(landscape);
		if (transform && settings && !out.Tiles.empty())
		{
			out.Landscape = landscape;
			out.LandscapeWorld = transform->worldMatrix;
			out.ToLandscapeLocal = glm::inverse(transform->worldMatrix);
			// R2-4: 랜드스케이프 타일 격자 범위의 정중앙을 대칭 중심으로 쓴다.
			int32 minTX = (std::numeric_limits<int32>::max)(), maxTX = std::numeric_limits<int32>::lowest();
			int32 minTZ = (std::numeric_limits<int32>::max)(), maxTZ = std::numeric_limits<int32>::lowest();
			for (const entt::entity tile : out.Tiles)
			{
				const auto& t = registry.get<Engine::TerrainComponent>(tile);
				minTX = (std::min)(minTX, t.TileX);
				maxTX = (std::max)(maxTX, t.TileX);
				minTZ = (std::min)(minTZ, t.TileZ);
				maxTZ = (std::max)(maxTZ, t.TileZ);
			}
			out.LandscapeCenterLocal = glm::vec3(
				static_cast<float>(minTX + maxTX) * 0.5f * settings->TileWidth,
				0.0f,
				static_cast<float>(minTZ + maxTZ) * 0.5f * settings->TileLength);
		}
		return out;
	}

	// 랜드스케이프 로컬 범위 [minLocal, maxLocal]에 reach와 이웃 한 칸을 더한 정점 영역을 모아 op를 적용하고 타일에 나눠 쓴다.
	template <typename Op>
	bool ApplyLandscapeDab(entt::registry& registry, entt::entity landscape, const glm::vec3& minLocal, const glm::vec3& maxLocal,
		float reach, Engine::ETerrainRegionChannels channels, TerrainTileBefore& before, Op&& op)
	{
		const auto& settings = registry.get<Engine::LandscapeComponent>(landscape);
		if (!(settings.TileWidth > 0.0f) || !(settings.TileLength > 0.0f) || settings.TileResolution == 0) return false;
		const float resolution = static_cast<float>(settings.TileResolution);
		const float x0 = ((minLocal.x - reach) / settings.TileWidth + 0.5f) * resolution;
		const float x1 = ((maxLocal.x + reach) / settings.TileWidth + 0.5f) * resolution;
		const float z0 = ((minLocal.z - reach) / settings.TileLength + 0.5f) * resolution;
		const float z1 = ((maxLocal.z + reach) / settings.TileLength + 0.5f) * resolution;
		// 정수 변환 전에 비정상 좌표를 거른다. 실제 크기 제한은 GatherLandscapeRegion이 한다.
		for (const float v : { x0, x1, z0, z1 })
			if (!(std::abs(v) < 1.0e8f)) return false;

		static Engine::TerrainRegionBuffer regionBuffer;
		if (!Engine::TerrainUtility::GatherLandscapeRegion(registry, landscape, static_cast<int32>(std::floor(x0)) - 1, static_cast<int32>(std::floor(z0)) - 1,
			static_cast<int32>(std::ceil(x1)) + 1, static_cast<int32>(std::ceil(z1)) + 1, regionBuffer, channels) || !op(regionBuffer))
			return false;
		for (const entt::entity tile : regionBuffer.Tiles)
			RememberTileBefore(registry, tile, before);
		return Engine::TerrainUtility::ScatterLandscapeRegion(registry, regionBuffer) > 0;
	}
}

void SceneViewportPanel::HandleTerrainSculpting(bool imageHovered)
{
#if BAM_WITH_TERRAIN_MODULE
	auto* terrainEditor = TerrainEditor::Get();
	const bool canSculpt = terrainEditor && terrainEditor->IsSculptingActive() && imageHovered;

	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	const Entity targetEntity = terrainEditor ? terrainEditor->GetTargetTerrainEntity() : Entity::Null();

	// 1. 마우스 좌클릭을 떼었을 때 (Stroke 종료): Undo/Redo 히스토리에 단일 작업으로 등록
	if (m_IsSculptStrokeActive && !InputManager::Get().IsMouseButtonPressed(EMouseButton::Left))
	{
		if (m_IsRampDragging && activeScene && targetEntity && targetEntity.GetScene() == activeScene && terrainEditor)
		{
			auto& reg = activeScene->GetRegistry();
			const entt::entity rampEntity = targetEntity.GetEntityHandle();
			auto* rampTerrain = TryGetEnabledComponent<Engine::TerrainComponent>(reg, rampEntity);
			auto* rampTransform = reg.try_get<Engine::WorldTransformComponent>(rampEntity);
			const auto& brush = terrainEditor->GetBrushParams();
			const TerrainBrushTargets brushTargets = rampTerrain ? CollectTerrainBrushTargets(reg, rampEntity) : TerrainBrushTargets{};
			if (brushTargets.Landscape != entt::null)
			{
				const glm::vec3 a = glm::vec3(brushTargets.ToLandscapeLocal * glm::vec4(m_RampStartWorldPos, 1.0f));
				const glm::vec3 b = glm::vec3(brushTargets.ToLandscapeLocal * glm::vec4(m_RampEndWorldPos, 1.0f));
				// shortcut: 경사로 영역이 타일 16개 분량을 넘으면 GatherLandscapeRegion이 거부해 적용되지 않는다. 긴 경사로가 필요해지면 구간을 나눠 적용한다.
				if (ApplyLandscapeDab(reg, brushTargets.Landscape, glm::min(a, b), glm::max(a, b), brush.Radius, Engine::ETerrainRegionChannels::Heights, m_SculptTileBefore,
					[&](Engine::TerrainRegionBuffer& region) { return Engine::TerrainUtility::ApplyRamp(region, a, b, brush.Radius, brush.Falloff); }))
					m_SculptModified = true;
			}
			else if (rampTerrain && rampTransform)
			{
				RememberTileBefore(reg, rampEntity, m_SculptTileBefore);
				if (Engine::TerrainUtility::ApplyRamp(*rampTerrain, m_RampStartWorldPos, m_RampEndWorldPos, rampTransform->worldMatrix, brush.Radius, brush.Falloff))
					m_SculptModified = true;
			}
		}
		m_IsRampDragging = false;

		if (m_SculptModified && activeScene && targetEntity && targetEntity.GetScene() == activeScene)
		{
			auto& reg = activeScene->GetRegistry();
			std::erase_if(m_SculptTileBefore, [&](const auto& entry) { return !reg.valid(entry.first) || !reg.all_of<Engine::TerrainComponent>(entry.first); });
			std::vector<entt::entity> targets;
			for (const auto& entry : m_SculptTileBefore) targets.push_back(entry.first);
			// L4-1: 인접 타일 심 동기화는 안전장치로 유지한다(R2-5).
			for (const entt::entity tile : targets)
			{
				Engine::TerrainUtility::SyncSceneTerrainSeams(reg, tile);
				// 드래그 중 지연시킨 식생 재스냅을 스트로크 종료 시 한 번만 실행한다.
				if (auto* t = reg.try_get<Engine::TerrainComponent>(tile)) t->IsFoliageDirty = true;
			}
			// 건드린 타일에 처음 값을 잠시 넣어 before를 찍고, 다시 바꿔 현재 값으로 after를 찍는다.
			const auto swapBefore = [&]
				{
					for (auto& [tile, terrain] : m_SculptTileBefore)
						std::swap(reg.get<Engine::TerrainComponent>(tile), terrain);
				};
			swapBefore();
			SceneEditSnapshot before = SceneEditSnapshot::Capture(*activeScene, targets);
			swapBefore();
			SceneEditSnapshot after = SceneEditSnapshot::Capture(*activeScene, targets);
			const char* labelKey = "TerrainEditor.Sculpt";
			if (terrainEditor && terrainEditor->GetTool() == ETerrainTool::Paint) labelKey = "TerrainEditor.PaintTool";
			else if (terrainEditor && terrainEditor->GetTool() == ETerrainTool::Attribute) labelKey = "TerrainEditor.AttributeTool";
			else if (terrainEditor && terrainEditor->GetTool() == ETerrainTool::Water) labelKey = "TerrainEditor.WaterTool";
			Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL(labelKey));
		}
		m_IsSculptStrokeActive = false;
		m_SculptModified = false;
		m_HasLastSculptDab = false;
		m_SculptTileBefore.clear();
	}

	if (!canSculpt || !activeScene || !targetEntity || targetEntity.GetScene() != activeScene)
	{
		return;
	}

	auto& registry = activeScene->GetRegistry();
	const entt::entity targetHandle = targetEntity.GetEntityHandle();
	auto* targetTransform = registry.try_get<Engine::WorldTransformComponent>(targetHandle);
	if (!TryGetEnabledComponent<Engine::TerrainComponent>(registry, targetHandle) || !targetTransform) return;
	const TerrainBrushTargets brushTargets = CollectTerrainBrushTargets(registry, targetHandle);

	// 속성 페인트 중에는 보이지 않는 속성 맵을 정점 점으로 보여준다(이동 불가 빨강, 물 파랑). 커서 위치와 무관하게 그린다.
	if (terrainEditor->GetTool() == ETerrainTool::Attribute)
		for (const entt::entity tile : brushTargets.Tiles)
			DrawTerrainAttributeOverlay(registry.get<Engine::TerrainComponent>(tile), registry.get<Engine::WorldTransformComponent>(tile).worldMatrix);

	Engine::Ray ray;
	float maxDist = 1000.0f;
	const auto screenMouse = InputManager::Get().GetScreenMousePosition();
	const ImVec2 mousePos(screenMouse.x, screenMouse.y);
	if (!ScreenPosToRay(mousePos, ray, maxDist)) return;

	// R2-3: 랜드스케이프의 모든 타일에 레이캐스트해 가장 가까운 면을 쓴다.
	Engine::HitResult hitResult;
	entt::entity hitTile = entt::null;
	float hitDistance = 0.0f;
	for (const entt::entity tile : brushTargets.Tiles)
	{
		const auto& tileComp = registry.get<Engine::TerrainComponent>(tile);
		const auto& tileWorld = registry.get<Engine::WorldTransformComponent>(tile).worldMatrix;
		Engine::HitResult tileHit;
		if (Engine::Collision::Raycast(ray, tileComp, tileWorld, tileHit, maxDist))
		{
			const float distance = glm::length(tileHit.point - ray.origin);
			if (hitTile == entt::null || distance < hitDistance)
			{
				hitResult = tileHit;
				hitTile = tile;
				hitDistance = distance;
			}
		}
		// 수면 페인트 도구일 때는 이미 차오른 물 표면도 함께 레이캐스트해 커서와 브러시 중심을 맞춘다.
		if (terrainEditor->GetTool() == ETerrainTool::Water)
		{
			const auto checkWaterMesh = [&](const Engine::Mesh* waterMesh)
				{
					if (!waterMesh) return;
					Engine::HitResult waterHit;
					if (!Engine::Collision::Raycast(ray, *waterMesh, tileWorld, waterHit, maxDist)) return;
					const float distance = glm::length(waterHit.point - ray.origin);
					if (hitTile == entt::null || distance < hitDistance)
					{
						hitResult = waterHit;
						hitTile = tile;
						hitDistance = distance;
					}
				};
			checkWaterMesh(tileComp.SingleWaterMesh.get());
			for (const auto& chunk : tileComp.Chunks)
				if (chunk.IsLoaded) checkWaterMesh(chunk.WaterMesh.get());
		}
	}
	if (hitTile == entt::null) return;
	auto* terrain = &registry.get<Engine::TerrainComponent>(hitTile);
	auto* transform = &registry.get<Engine::WorldTransformComponent>(hitTile);

	// 랜드스케이프면 맞은 위치(와 랜드스케이프 중심 대칭 위치)마다 영역을 모아 적용하고, 아니면 맞은 지형 하나에 적용한다.
	const auto applyDab = [&](float reach, Engine::ETerrainRegionChannels channels, bool mirrorX, bool mirrorZ, const auto& regionOp, const auto& terrainOp) -> bool
		{
			if (brushTargets.Landscape == entt::null)
			{
				RememberTileBefore(registry, hitTile, m_SculptTileBefore);
				return terrainOp(*terrain, transform->worldMatrix);
			}
			const glm::vec3 local = glm::vec3(brushTargets.ToLandscapeLocal * glm::vec4(hitResult.point, 1.0f));
			const glm::vec3 pivot = brushTargets.LandscapeCenterLocal;
			glm::vec3 centers[4];
			uint32 centerCount = 0;
			centers[centerCount++] = local;
			if (mirrorX) centers[centerCount++] = glm::vec3(2.0f * pivot.x - local.x, local.y, local.z);
			if (mirrorZ) centers[centerCount++] = glm::vec3(local.x, local.y, 2.0f * pivot.z - local.z);
			if (mirrorX && mirrorZ) centers[centerCount++] = glm::vec3(2.0f * pivot.x - local.x, local.y, 2.0f * pivot.z - local.z);
			bool modified = false;
			for (uint32 i = 0; i < centerCount; ++i)
			{
				const glm::vec3 center = centers[i];
				modified |= ApplyLandscapeDab(registry, brushTargets.Landscape, center, center, reach, channels, m_SculptTileBefore,
					[&](Engine::TerrainRegionBuffer& region) { return regionOp(region, center); });
			}
			return modified;
		};

	auto& input = InputManager::Get();
	const bool altHeld = input.IsAltPressed();
	const bool shiftHeld = input.IsShiftPressed();
	const bool ctrlHeld = input.IsCtrlPressed();

	// 2. 표면 투영 3D 브러시 데칼 그리기 (L7-2: 지형 기복 밀착 투영 + 회전 방향 표시 + 대칭 미러 프리뷰)
	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	if (cameraBuffer.has_value())
	{
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const auto& brushParams = terrainEditor->GetBrushParams();
		const float radius = (terrainEditor->GetTool() == ETerrainTool::CopyPaste && terrainEditor->GetRegionStamp().IsValid())
			? terrainEditor->GetRegionStamp().Radius : brushParams.Radius;
		const int segments = 48;

		ImU32 ringColor = IM_COL32(50, 220, 100, 255);
		ImU32 innerRingColor = IM_COL32(50, 220, 100, 130);
		if (altHeld)
		{
			ringColor = IM_COL32(255, 230, 80, 255); // 스포이드 / 영역 복사 모드
			innerRingColor = IM_COL32(255, 230, 80, 130);
		}
		else if (terrainEditor->GetTool() == ETerrainTool::Paint)
		{
			ringColor = IM_COL32(80, 160, 255, 255);
			innerRingColor = IM_COL32(80, 160, 255, 130);
		}
		else if (terrainEditor->GetTool() == ETerrainTool::Attribute)
		{
			ringColor = IM_COL32(255, 160, 50, 255);
			innerRingColor = IM_COL32(255, 160, 50, 130);
		}
		else if (terrainEditor->GetTool() == ETerrainTool::Water)
		{
			ringColor = IM_COL32(40, 200, 235, 255);
			innerRingColor = IM_COL32(40, 200, 235, 130);
		}
		else if (terrainEditor->GetTool() == ETerrainTool::CopyPaste)
		{
			ringColor = IM_COL32(200, 110, 255, 255);
			innerRingColor = IM_COL32(200, 110, 255, 130);
		}
		else if (shiftHeld)
		{
			ringColor = IM_COL32(100, 235, 235, 255); // Shift 임시 Smooth
			innerRingColor = IM_COL32(100, 235, 235, 130);
		}
		else if (ctrlHeld)
		{
			ringColor = IM_COL32(255, 95, 95, 255); // Ctrl 반전(Raise↔Lower)
			innerRingColor = IM_COL32(255, 95, 95, 130);
		}

		const auto projectToTerrain = [&](float wx, float wz, float fallbackY) -> glm::vec3
			{
				float surfY = fallbackY;
				bool found = false;
				if (Engine::TerrainUtility::SampleHeightWorld(*terrain, transform->worldMatrix, wx, wz, surfY))
				{
					found = true;
				}
				else
				{
					// 데칼이 이웃 타일로 넘어가면 그 타일 표면에 붙인다.
					for (const entt::entity tile : brushTargets.Tiles)
						if (tile != hitTile && Engine::TerrainUtility::SampleHeightWorld(registry.get<Engine::TerrainComponent>(tile),
							registry.get<Engine::WorldTransformComponent>(tile).worldMatrix, wx, wz, surfY))
						{
							found = true;
							break;
						}
				}
				if (terrainEditor->GetTool() == ETerrainTool::Water)
				{
					Engine::WaterQueryResult waterSample{};
					if (Engine::WaterQuery::SampleAt(registry, wx, wz, 0.0f, waterSample))
					{
						surfY = found ? (std::max)(surfY, waterSample.WaterHeight) : waterSample.WaterHeight;
						found = true;
					}
				}
				return glm::vec3(wx, (found ? surfY : fallbackY) + 0.08f, wz);
			};

		const auto drawProjectedRing = [&](const glm::vec3& center, float r, ImU32 color, float thickness)
			{
				ImVec2 prevScreenPos{};
				bool hasPrev = false;
				for (int i = 0; i <= segments; ++i)
				{
					const float angle = (static_cast<float>(i) / static_cast<float>(segments)) * 6.2831853f;
					const glm::vec3 worldPt = projectToTerrain(center.x + std::cos(angle) * r, center.z + std::sin(angle) * r, center.y);
					ImVec2 screenPos{};
					if (WorldToViewportScreen(worldPt, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, screenPos))
					{
						if (hasPrev) drawList->AddLine(prevScreenPos, screenPos, color, thickness);
						prevScreenPos = screenPos;
						hasPrev = true;
					}
					else hasPrev = false;
				}
			};

		// 주 브러시 투영 데칼 + 내부 폴오프 링 + 알파 스탬프 회전 방향 지시선
		drawProjectedRing(hitResult.point, radius, ringColor, 2.0f);
		if (terrainEditor->GetTool() != ETerrainTool::Attribute)
		{
			const float innerRadius = radius * std::clamp(1.0f - brushParams.Falloff, 0.1f, 0.92f);
			drawProjectedRing(hitResult.point, innerRadius, innerRingColor, 1.25f);
		}
		if (brushParams.AlphaStamp && brushParams.AlphaStamp->IsValid())
		{
			const float rotRad = glm::radians(brushParams.StampRotationDeg);
			const glm::vec3 tipWorld = projectToTerrain(hitResult.point.x + std::cos(rotRad) * radius, hitResult.point.z + std::sin(rotRad) * radius, hitResult.point.y);
			ImVec2 cScr{}, tipScr{};
			if (WorldToViewportScreen(hitResult.point + glm::vec3(0.0f, 0.08f, 0.0f), cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, cScr) &&
				WorldToViewportScreen(tipWorld, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, tipScr))
			{
				drawList->AddLine(cScr, tipScr, IM_COL32(255, 255, 160, 220), 2.0f);
				drawList->AddCircleFilled(tipScr, 3.5f, IM_COL32(255, 255, 160, 255));
			}
		}

		// 대칭(Mirror X/Z) 프리뷰 링
		if ((brushParams.MirrorX || brushParams.MirrorZ) &&
			(terrainEditor->GetTool() == ETerrainTool::Sculpt || terrainEditor->GetTool() == ETerrainTool::Paint))
		{
			// 대칭 중심: 랜드스케이프면 전체 타일 격자 중심, 아니면 맞은 지형 원점(applyDab과 같다).
			const glm::mat4& mirrorWorld = brushTargets.Landscape != entt::null ? brushTargets.LandscapeWorld : transform->worldMatrix;
			const glm::mat4 invWorld = brushTargets.Landscape != entt::null ? brushTargets.ToLandscapeLocal : glm::inverse(mirrorWorld);
			const glm::vec3 pivot = brushTargets.Landscape != entt::null ? brushTargets.LandscapeCenterLocal : glm::vec3(0.0f);
			const glm::vec3 localHit = glm::vec3(invWorld * glm::vec4(hitResult.point, 1.0f));
			const auto drawMirrorAt = [&](float lx, float lz)
				{
					const glm::vec3 mw = glm::vec3(mirrorWorld * glm::vec4(lx, localHit.y, lz, 1.0f));
					drawProjectedRing(mw, radius, innerRingColor, 1.4f);
				};
			if (brushParams.MirrorX) drawMirrorAt(2.0f * pivot.x - localHit.x, localHit.z);
			if (brushParams.MirrorZ) drawMirrorAt(localHit.x, 2.0f * pivot.z - localHit.z);
			if (brushParams.MirrorX && brushParams.MirrorZ) drawMirrorAt(2.0f * pivot.x - localHit.x, 2.0f * pivot.z - localHit.z);
		}

		if (m_IsRampDragging)
		{
			ImVec2 startScr{}, endScr{};
			if (WorldToViewportScreen(m_RampStartWorldPos, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, startScr) &&
				WorldToViewportScreen(hitResult.point, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, endScr))
			{
				drawList->AddLine(startScr, endScr, IM_COL32(255, 220, 70, 240), 2.5f);
				drawList->AddCircleFilled(startScr, 5.0f, IM_COL32(255, 220, 70, 255));
				drawList->AddCircleFilled(endScr, 5.0f, IM_COL32(255, 130, 50, 255));
			}
		}
	}

	// 3. 마우스 좌클릭 시작: Alt 스포이드 / CopyPaste 복사 / 일반 스트로크 스냅샷 캡처
	if (InputManager::Get().IsMouseButtonDown(EMouseButton::Left) && !ImGuizmo::IsUsing() && !InputManager::Get().IsMouseButtonPressed(EMouseButton::Right))
	{
		if (altHeld && terrainEditor->GetTool() == ETerrainTool::Sculpt)
		{
			// L7-2: Alt+클릭 높이 스포이드 (Flatten 목표 높이 자동 샘플링)
			float surfY = 0.0f;
			float normH = 0.0f;
			if (Engine::TerrainUtility::SampleHeightWorld(*terrain, transform->worldMatrix, hitResult.point.x, hitResult.point.z, surfY, &normH))
				terrainEditor->SetFlattenTargetHeight(normH * terrain->MaxHeight);
			return;
		}
		if (altHeld && terrainEditor->GetTool() == ETerrainTool::CopyPaste)
		{
			// L7-3: Alt+클릭 지형 영역 복사
			Engine::TerrainUtility::CopyTerrainRegion(*terrain, hitResult.point, transform->worldMatrix,
				terrainEditor->GetBrushParams().Radius, terrainEditor->GetRegionStamp(), terrainEditor->GetPasteSplat());
			return;
		}

		m_SculptTileBefore.clear();
		m_IsSculptStrokeActive = true;
		m_SculptModified = false;
		m_HasLastSculptDab = false;
		if (terrainEditor->GetTool() == ETerrainTool::Sculpt && terrainEditor->GetBrushParams().Mode == Engine::ETerrainBrushMode::Ramp)
		{
			m_IsRampDragging = true;
			m_RampStartWorldPos = hitResult.point;
			m_RampEndWorldPos = hitResult.point;
		}
		else if (terrainEditor->GetTool() == ETerrainTool::CopyPaste && terrainEditor->GetRegionStamp().IsValid())
		{
			const auto& stamp = terrainEditor->GetRegionStamp();
			const float strength = terrainEditor->GetPasteStrength();
			const float falloff = terrainEditor->GetBrushParams().Falloff;
			const bool pasteSplat = terrainEditor->GetPasteSplat();
			const Engine::ETerrainRegionChannels pasteChannels = pasteSplat
				? Engine::ETerrainRegionChannels::HeightsAndSplat
				: Engine::ETerrainRegionChannels::Heights;
			if (applyDab((std::max)(0.01f, stamp.Radius), pasteChannels, false, false,
				[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::PasteTerrainRegion(region, center, stamp, strength, falloff, pasteSplat); },
				[&](Engine::TerrainComponent& t, const glm::mat4& world) { return Engine::TerrainUtility::PasteTerrainRegion(t, hitResult.point, world, stamp, strength, falloff, pasteSplat); }))
			{
				m_SculptModified = true;
			}
		}
	}

	// 4. 마우스 좌클릭 드래그 중: 실시간 지형 변형 (Shift 임시 Smooth, Ctrl 반전, 스페이싱·방향 추종)
	if (m_IsSculptStrokeActive && InputManager::Get().IsMouseButtonPressed(EMouseButton::Left) && !ImGuizmo::IsUsing())
	{
		if (terrainEditor->GetTool() == ETerrainTool::CopyPaste)
			return;

		const float dt = TimeManager::Get().GetDeltaTime();
		Engine::TerrainBrushParams brush = terrainEditor->GetBrushParams();

		// L7-1: 스페이싱 및 스트로크 방향 추종 (수면 올리기/내리기는 제자리에서도 계속 차오르게 스페이싱 제한 제외)
		if (m_HasLastSculptDab)
		{
			const glm::vec2 deltaXZ(hitResult.point.x - m_LastSculptDabWorldPos.x, hitResult.point.z - m_LastSculptDabWorldPos.z);
			const float movedDist = glm::length(deltaXZ);
			if (terrainEditor->GetTool() != ETerrainTool::Water && brush.Spacing > 0.001f && movedDist < brush.Radius * brush.Spacing)
				return;
			if (movedDist > 0.001f)
				brush.StrokeAngleRad = std::atan2(deltaXZ.y, deltaXZ.x);
		}
		brush.DabIndex = m_SculptDabIndex++;
		m_LastSculptDabWorldPos = hitResult.point;
		m_HasLastSculptDab = true;

		// L7-2: Shift 임시 Smooth / Ctrl 반전(Raise↔Lower)
		if (terrainEditor->GetTool() == ETerrainTool::Sculpt)
		{
			if (shiftHeld)
				brush.Mode = Engine::ETerrainBrushMode::Smooth;
			else if (ctrlHeld)
			{
				if (brush.Mode == Engine::ETerrainBrushMode::Raise) brush.Mode = Engine::ETerrainBrushMode::Lower;
				else if (brush.Mode == Engine::ETerrainBrushMode::Lower) brush.Mode = Engine::ETerrainBrushMode::Raise;
			}
		}

		// 계단 브러시의 목표 기준인 스트로크 시작 높이. Undo용 타일 복사본(스트로크에서 처음 바뀌기 전)에서 읽고,
		// 아직 복사본이 없는 타일은 이번 스트로크에서 바뀐 적이 없으므로 지금 높이를 쓴다(false).
		const std::function<bool(int32, int32, float&)> strokeStartHeight = [&](int32 x, int32 z, float& outHeight)
			{
				const bool landscapeGrid = brushTargets.Landscape != entt::null;
				for (const auto& [tile, before] : m_SculptTileBefore)
				{
					if (!landscapeGrid && tile != hitTile) continue;
					const int32 res = static_cast<int32>(before.Resolution);
					const int32 lx = landscapeGrid ? x - before.TileX * res : x;
					const int32 lz = landscapeGrid ? z - before.TileZ * res : z;
					const std::size_t index = static_cast<std::size_t>(lz) * static_cast<std::size_t>(res + 1) + static_cast<std::size_t>(lx);
					if (lx < 0 || lz < 0 || lx > res || lz > res || index >= before.HeightData.size()) continue;
					outHeight = before.HeightData[index];
					return true;
				}
				return false;
			};
		if (brush.Mode == Engine::ETerrainBrushMode::Terrace)
			brush.StrokeStartHeight = &strokeStartHeight;

		bool modified = false;
		switch (terrainEditor->GetTool())
		{
		case ETerrainTool::Sculpt:
			if (brush.Mode == Engine::ETerrainBrushMode::Ramp)
				m_RampEndWorldPos = hitResult.point;
			else
				// ScaleJitter(최대 0.75)가 반경을 키울 수 있어 영역을 1.75배로 모은다.
				modified = applyDab(brush.Radius * 1.75f, Engine::ETerrainRegionChannels::Heights, brush.MirrorX, brush.MirrorZ,
					[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::ApplyBrush(region, center, brush, dt); },
					[&](Engine::TerrainComponent& t, const glm::mat4& world) { return Engine::TerrainUtility::ApplyBrush(t, hitResult.point, world, brush, dt); });
			break;
		case ETerrainTool::Paint:
		{
			const uint32 layer = terrainEditor->GetPaintLayer();
			const float intensity = terrainEditor->GetPaintStrength() * dt;
			const auto& mask = terrainEditor->GetPaintMask();
			const Engine::ETerrainRegionChannels paintChannels = (mask.UseHeightMask || mask.UseSlopeMask)
				? Engine::ETerrainRegionChannels::HeightsAndSplat
				: Engine::ETerrainRegionChannels::Splat;
			modified = applyDab(brush.Radius, paintChannels, brush.MirrorX, brush.MirrorZ,
				[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::ApplyPaint(region, center, layer, brush.Radius, intensity, brush.Falloff, mask); },
				[&](Engine::TerrainComponent& t, const glm::mat4& world)
				{
					return Engine::TerrainUtility::ApplyPaint(t, hitResult.point, world, layer, brush.Radius, intensity, brush.Falloff, mask, brush.MirrorX, brush.MirrorZ);
				});
			break;
		}
		case ETerrainTool::Attribute:
		{
			const uint8 attribute = terrainEditor->GetPaintAttribute();
			modified = applyDab(brush.Radius, Engine::ETerrainRegionChannels::Attributes, false, false,
				[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::ApplyAttributePaint(region, center, attribute, brush.Radius); },
				[&](Engine::TerrainComponent& t, const glm::mat4& world) { return Engine::TerrainUtility::ApplyAttributePaint(t, hitResult.point, world, attribute, brush.Radius); });
			break;
		}
		case ETerrainTool::Water:
		{
			const Engine::ETerrainWaterBrushMode waterMode = terrainEditor->GetWaterBrushMode();
			const float waterStrength = terrainEditor->GetWaterStrength();
			// 분지 채우기가 브러시 반경 밖까지 퍼지므로 영역을 채우기 반경만큼 모은다.
			const float reach = waterMode == Engine::ETerrainWaterBrushMode::EraseWater ? brush.Radius : brush.Radius * Engine::TerrainUtility::WaterFillRadiusScale;
			modified = applyDab(reach, Engine::ETerrainRegionChannels::HeightsWaterAndAttributes, false, false,
				[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::ApplyWaterBrush(region, center, waterMode, brush.Radius, waterStrength, brush.Falloff, dt); },
				[&](Engine::TerrainComponent& t, const glm::mat4& world) { return Engine::TerrainUtility::ApplyWaterBrush(t, hitResult.point, world, waterMode, brush.Radius, waterStrength, brush.Falloff, dt); });
			break;
		}
		case ETerrainTool::CopyPaste:
			break;
		}
		if (modified)
		{
			m_SculptModified = true;
			// 드래그 중에는 매 프레임 식생을 다시 뿌리지 않고 스트로크 종료 시 한 번만 갱신한다.
			for (const auto& entry : m_SculptTileBefore)
			{
				if (auto* t = registry.valid(entry.first) ? registry.try_get<Engine::TerrainComponent>(entry.first) : nullptr)
					t->IsFoliageDirty = false;
			}
		}
	}
#else
	(void)imageHovered;
#endif
}
