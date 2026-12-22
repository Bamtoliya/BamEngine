#include "WorldLandscapeMapPanel.h"
#include "EditorUI.h"
#include "EditorPanelRegistry.h"
#include "LocalizationCatalogRegistry.h"
#include "ImGuiManager.h"
#include "SceneViewportPanel.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "Scene.h"
#include "TerrainComponent.h"
#include "TerrainUtility.h"
#include "EntityFactory.h"
#include "Application.h"
#include "WorldComponents.h"
#include "LocalizationManager.h"
#include "InputManager.h"
#include "NotificationManager.h"
#include "Functions.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

WorldLandscapeMapPanel* WorldLandscapeMapPanel::s_Instance = nullptr;

namespace
{
	const Engine::ScopedLocalizationCatalogRegistrar s_TerrainMapLocalizationRegistrar(
		"com.bam.terrain",
		L"Plugins://BamTerrain/Editor/Resources/Data/Localization/Editor.TerrainMap.csv",
		10);

	const Editor::ScopedEditorPanelRegistrar s_WorldLandscapeMapPanelRegistrar([]()
	{
		Editor::EditorPanelRegistration reg;
		reg.Id = L"World Landscape Map";
		reg.Category = Editor::EPanelMenuCategory::SceneEditing;
		reg.DefaultOpen = false;
		reg.Factory = []() -> Editor::IImGui* { return new WorldLandscapeMapPanel(); };
		reg.OwnerPluginId = "com.bam.terrain";
		return reg;
	}());

	SceneViewportPanel* FindPrimarySceneViewport()
	{
		for (IImGui* panel : ImGuiManager::Get().GetImGuiPanels())
		{
			if (auto* viewport = dynamic_cast<SceneViewportPanel*>(panel))
				return viewport;
		}
		return nullptr;
	}

	ImU32 GetLodColor(uint32 lod, uint8 alpha)
	{
		switch (lod)
		{
		case 0: return IM_COL32(60, 210, 100, alpha);
		case 1: return IM_COL32(70, 175, 245, alpha);
		case 2: return IM_COL32(245, 175, 65, alpha);
		default: return IM_COL32(230, 85, 85, alpha);
		}
	}
}

WorldLandscapeMapPanel::WorldLandscapeMapPanel()
{
	s_Instance = this;
	m_Name = L"World Landscape Map";
	m_DisplayNameKey = "TerrainMap.Title";
	m_Open = false;
}

WorldLandscapeMapPanel::~WorldLandscapeMapPanel()
{
	if (s_Instance == this) s_Instance = nullptr;
}

void WorldLandscapeMapPanel::Draw()
{
	if (!m_Open) return;

	if (!BeginPanelWindow(LOCAL_LABEL("TerrainMap.Title").c_str(), m_Open))
	{
		ImGui::End();
		return;
	}

	Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene)
	{
		EditorUI::EmptyState("TerrainEditor.NoScene");
		ImGui::End();
		return;
	}

	auto& registry = scene->GetRegistry();
	std::vector<Engine::Entity> terrainEntities;
	auto view = registry.view<Engine::TerrainComponent>();
	for (auto entityHandle : view)
	{
		if (Engine::Entity ent = scene->FindEntity(entityHandle))
			terrainEntities.push_back(ent);
	}

	if (terrainEntities.empty())
	{
		m_TargetEntity = Engine::Entity::Null();
		EditorUI::EmptyState("TerrainMap.NoTerrain");
		ImGui::End();
		return;
	}

	// 선택된 엔티티가 지형이면 자동 추적, 아니면 유효한 기존 대상 또는 첫 번째 지형 선택.
	const Engine::Entity selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (selected && selected.GetScene() == scene && registry.try_get<Engine::TerrainComponent>(selected.GetEntityHandle()))
		m_TargetEntity = selected;

	const bool targetValid = m_TargetEntity && m_TargetEntity.GetScene() == scene &&
		registry.try_get<Engine::TerrainComponent>(m_TargetEntity.GetEntityHandle()) != nullptr;
	if (!targetValid)
		m_TargetEntity = terrainEntities.front();

	const auto getEntityLabel = [&](Engine::Entity ent) -> std::string
		{
			const auto* nameComp = registry.try_get<Engine::NameComponent>(ent.GetEntityHandle());
			return nameComp ? Engine::Unicode::WideToUtf8(nameComp->name) : LOCAL("TerrainEditor.DefaultName");
		};

	// 뷰 모드 전환: 청크 미니맵(1단계) / 월드 타일·파티션(2단계)
	{
		EditorUI::TextButtonOptions chunkTabOpt;
		chunkTabOpt.Active = (m_ViewMode == 0);
		if (EditorUI::TextButton("MapViewChunks", "TerrainMap.ViewChunks", chunkTabOpt))
			m_ViewMode = 0;

		EditorUI::TextButtonOptions tileTabOpt;
		tileTabOpt.Active = (m_ViewMode == 1);
		tileTabOpt.SameLine = true;
		if (EditorUI::TextButton("MapViewTiles", "TerrainMap.ViewWorldTiles", tileTabOpt))
			m_ViewMode = 1;
	}
	ImGui::Separator();

	if (m_ViewMode == 1)
	{
		// 대상 지형이 속한 랜드스케이프의 타일만 보인다(R1-4).
		const entt::entity targetLandscape = Engine::TerrainUtility::FindOwningLandscape(registry, m_TargetEntity.GetEntityHandle());
		std::vector<Engine::Entity> landscapeTiles;
		for (const Engine::Entity ent : terrainEntities)
			if (Engine::TerrainUtility::FindOwningLandscape(registry, ent.GetEntityHandle()) == targetLandscape) landscapeTiles.push_back(ent);
		DrawWorldTilePartitionView(scene, landscapeTiles);
		ImGui::End();
		return;
	}

	// 대상 지형 선택 콤보
	if (terrainEntities.size() > 1)
	{
		const std::string currentLabel = getEntityLabel(m_TargetEntity);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::BeginCombo("##TerrainMapTarget", currentLabel.c_str()))
		{
			for (const Engine::Entity ent : terrainEntities)
			{
				const bool isSelected = ent == m_TargetEntity;
				if (ImGui::Selectable(getEntityLabel(ent).c_str(), isSelected))
					m_TargetEntity = ent;
				if (isSelected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
	}

	const auto* terrain = registry.try_get<Engine::TerrainComponent>(m_TargetEntity.GetEntityHandle());
	const auto* worldTransform = registry.try_get<Engine::WorldTransformComponent>(m_TargetEntity.GetEntityHandle());
	if (!terrain || !worldTransform)
	{
		ImGui::End();
		return;
	}

	// 상단 통계 요약
	const auto& stats = terrain->ChunkStats;
	ImGui::PushTextWrapPos(0.0f);
	ImGui::Text("%s", LOCAL_FMT("TerrainMap.StatsSummary",
		stats.TotalChunks, stats.LoadedChunks, stats.VisibleChunks, stats.CulledChunks, stats.UnloadedChunks).c_str());
	ImGui::TextDisabled("%s", LOCAL_FMT("TerrainMap.LodSummary",
		stats.LodChunkCounts[0], stats.LodChunkCounts[1], stats.LodChunkCounts[2], stats.LodChunkCounts[3]).c_str());
	ImGui::PopTextWrapPos();

	// 표시 옵션 토글
	ImGui::Checkbox(LOCAL_LABEL("TerrainMap.ShowHeight").c_str(), &m_ShowHeight); ImGui::SameLine();
	ImGui::Checkbox(LOCAL_LABEL("TerrainMap.ShowChunkLod").c_str(), &m_ShowChunkLod); ImGui::SameLine();
	ImGui::Checkbox(LOCAL_LABEL("TerrainMap.ShowAttributes").c_str(), &m_ShowAttributes); ImGui::SameLine();
	ImGui::Checkbox(LOCAL_LABEL("TerrainMap.ShowCamera").c_str(), &m_ShowCamera);

	ImGui::Separator();
	ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainMap.ClickHint"));

	// 정사각형 미니맵 영역 확보
	const ImVec2 avail = ImGui::GetContentRegionAvail();
	const float mapSize = std::max(120.0f, std::min(avail.x, avail.y - 24.0f));
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 mapMax(origin.x + mapSize, origin.y + mapSize);
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	// 엔진은 왼손 좌표계(+X 오른쪽, +Z 앞)다. 위에서 내려다본 모습과 맞추려면 +Z를 화면 위쪽에 둔다.
	const auto toScreen = [&](float u, float v) { return ImVec2(origin.x + u * mapSize, origin.y + (1.0f - v) * mapSize); };

	ImGui::InvisibleButton("##TerrainMinimapCanvas", ImVec2(mapSize, mapSize));
	const bool hovered = ImGui::IsItemHovered();
	const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);

	drawList->AddRectFilled(origin, mapMax, IM_COL32(22, 24, 28, 255), 4.0f);

	const uint32 axisCount = terrain->Resolution + 1u;
	const std::size_t expectedSamples = static_cast<std::size_t>(axisCount) * axisCount;
	const bool hasHeights = terrain->HeightData.size() == expectedSamples;
	const bool hasAttrs = terrain->AttributeData.size() == expectedSamples;

	// 1. 높이맵 & 속성 탑다운 음영 (최대 48x48 셀 다운샘플로 60fps 유지)
	if (m_ShowHeight && hasHeights)
	{
		const uint32 cells = std::min<uint32>(48u, std::max<uint32>(1u, terrain->Resolution));
		const float cellPx = mapSize / static_cast<float>(cells);
		for (uint32 gz = 0; gz < cells; ++gz)
		{
			const uint32 vz = static_cast<uint32>((static_cast<uint64>(gz) * terrain->Resolution) / cells);
			for (uint32 gx = 0; gx < cells; ++gx)
			{
				const uint32 vx = static_cast<uint32>((static_cast<uint64>(gx) * terrain->Resolution) / cells);
				const std::size_t idx = static_cast<std::size_t>(vz) * axisCount + vx;
				const float h = std::clamp(terrain->HeightData[idx], 0.0f, 1.0f);
				const uint8 gray = static_cast<uint8>(36.0f + h * 195.0f);
				ImU32 color = IM_COL32(gray, static_cast<uint8>(std::min(255, gray + 10)), gray, 255);

				if (m_ShowAttributes && hasAttrs)
				{
					const uint8 attr = terrain->AttributeData[idx];
					if (attr == static_cast<uint8>(Engine::ETerrainAttribute::Hole))
						color = IM_COL32(160, 60, 220, 255);
					else if (attr == static_cast<uint8>(Engine::ETerrainAttribute::Blocked))
						color = IM_COL32(205, 65, 65, 255);
					else if (attr == static_cast<uint8>(Engine::ETerrainAttribute::Water))
						color = IM_COL32(55, 130, 225, 255);
				}

				const ImVec2 p0 = toScreen(static_cast<float>(gx) / cells, static_cast<float>(gz + 1u) / cells);
				const ImVec2 p1(p0.x + cellPx + 0.5f, p0.y + cellPx + 0.5f);
				drawList->AddRectFilled(p0, p1, color);
			}
		}
	}

	// 2. 청크 격자 & LOD/로드 상태 오버레이
	if (m_ShowChunkLod && !terrain->Chunks.empty())
	{
		for (const auto& chunk : terrain->Chunks)
		{
			const ImVec2 cMin = toScreen(chunk.UVOffset.x, chunk.UVOffset.y + chunk.UVScale.y);
			const ImVec2 cMax = toScreen(chunk.UVOffset.x + chunk.UVScale.x, chunk.UVOffset.y);
			const ImU32 fillCol = chunk.IsLoaded ? GetLodColor(chunk.CurrentLOD, 55) : IM_COL32(15, 15, 20, 170);
			const ImU32 borderCol = chunk.IsLoaded ? GetLodColor(chunk.CurrentLOD, 210) : IM_COL32(110, 110, 120, 180);
			drawList->AddRectFilled(cMin, cMax, fillCol);
			drawList->AddRect(cMin, cMax, borderCol, 0.0f, 0, 1.2f);

			const float cw = cMax.x - cMin.x;
			const float ch = cMax.y - cMin.y;
			if (cw >= 26.0f && ch >= 16.0f)
			{
				const std::string tag = chunk.IsLoaded
					? ("L" + std::to_string(std::min(chunk.CurrentLOD, Engine::TerrainComponent::MaxLODLevels - 1u)))
					: "OFF";
				const ImVec2 textSize = ImGui::CalcTextSize(tag.c_str());
				drawList->AddText(ImVec2(cMin.x + (cw - textSize.x) * 0.5f, cMin.y + (ch - textSize.y) * 0.5f),
					chunk.IsLoaded ? IM_COL32(245, 250, 255, 235) : IM_COL32(170, 175, 185, 210), tag.c_str());
			}
		}
	}

	// 3. 에디터 카메라 위치 & 시야 방향 화살표
	SceneViewportPanel* viewport = FindPrimarySceneViewport();
	if (m_ShowCamera && viewport)
	{
		if (const auto camPos = viewport->GetEditorCameraPosition())
		{
			const glm::mat4 invWorld = glm::inverse(worldTransform->worldMatrix);
			const glm::vec3 localCam = glm::vec3(invWorld * glm::vec4(*camPos, 1.0f));
			const float u = (localCam.x + terrain->Width * 0.5f) / std::max(terrain->Width, 1e-4f);
			const float v = (localCam.z + terrain->Length * 0.5f) / std::max(terrain->Length, 1e-4f);
			const ImVec2 camScr = toScreen(std::clamp(u, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f));
			drawList->AddCircleFilled(camScr, 5.0f, IM_COL32(255, 235, 70, 255));
			drawList->AddCircle(camScr, 6.0f, IM_COL32(20, 20, 20, 255), 16, 1.5f);

			if (const auto camFwd = viewport->GetEditorCameraForward())
			{
				const glm::vec3 localFwd = glm::vec3(invWorld * glm::vec4(*camFwd, 0.0f));
				const glm::vec2 dirXZ(localFwd.x, localFwd.z);
				const float len = glm::length(dirXZ);
				if (len > 1e-4f)
				{
					const glm::vec2 nDir = dirXZ / len;
					const ImVec2 tip(camScr.x + nDir.x * 16.0f, camScr.y - nDir.y * 16.0f);
					drawList->AddLine(camScr, tip, IM_COL32(255, 235, 70, 240), 2.0f);
				}
			}
		}
	}

	drawList->AddRect(origin, mapMax, IM_COL32(120, 130, 145, 200), 4.0f);

	// 4. 호버 툴팁 & 원클릭 카메라 안내(FocusWorldPoint)
	if (hovered)
	{
		const auto& input = InputManager::Get();
		const bool useScreenCoordinates = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0;
		const auto mouse = useScreenCoordinates ? input.GetPointerScreenPosition() : input.GetMousePosition();
		const float u = std::clamp((mouse.x - origin.x) / mapSize, 0.0f, 1.0f);
		const float v = std::clamp(1.0f - (mouse.y - origin.y) / mapSize, 0.0f, 1.0f);
		const float localX = (u - 0.5f) * terrain->Width;
		const float localZ = (v - 0.5f) * terrain->Length;
		float localY = 0.0f;
		if (hasHeights)
		{
			const uint32 vx = std::min(static_cast<uint32>(std::lround(u * terrain->Resolution)), terrain->Resolution);
			const uint32 vz = std::min(static_cast<uint32>(std::lround(v * terrain->Resolution)), terrain->Resolution);
			localY = terrain->HeightData[static_cast<std::size_t>(vz) * axisCount + vx] * terrain->MaxHeight;
		}
		const glm::vec3 worldTarget = glm::vec3(worldTransform->worldMatrix * glm::vec4(localX, localY, localZ, 1.0f));

		const Engine::TerrainChunkRuntime* hoveredChunk = nullptr;
		for (const auto& chunk : terrain->Chunks)
		{
			if (u >= chunk.UVOffset.x && u <= chunk.UVOffset.x + chunk.UVScale.x &&
				v >= chunk.UVOffset.y && v <= chunk.UVOffset.y + chunk.UVScale.y)
			{
				hoveredChunk = &chunk;
				break;
			}
		}

		if (hoveredChunk)
		{
			ImGui::SetTooltip("%s", LOCAL_FMT("TerrainMap.ChunkTooltip",
				hoveredChunk->ChunkX, hoveredChunk->ChunkZ,
				hoveredChunk->IsLoaded ? LOCAL_FMT("TerrainMap.LodTag", hoveredChunk->CurrentLOD) : LOCAL("TerrainMap.Unloaded"),
				localY).c_str());
		}
		else
		{
			ImGui::SetTooltip("X: %.1f, Y: %.1f, Z: %.1f", worldTarget.x, worldTarget.y, worldTarget.z);
		}

		if (clicked && viewport)
		{
			const float chunkSpan = std::max(terrain->Width, terrain->Length) / static_cast<float>(std::max(1u, terrain->BuiltChunkCountPerAxis));
			viewport->FocusWorldPoint(worldTarget, std::clamp(chunkSpan * 1.15f, 16.0f, 120.0f));
		}
	}

	ImGui::End();
}

void WorldLandscapeMapPanel::DrawWorldTilePartitionView(Engine::Scene* scene, const std::vector<Engine::Entity>& terrainEntities)
{
	auto& registry = scene->GetRegistry();

	// (TileX, TileZ) -> Entity 맵 구성 및 경계 산출
	std::map<std::pair<int32, int32>, Engine::Entity> tileGrid;
	int32 minTX = 0, maxTX = 0, minTZ = 0, maxTZ = 0;
	bool first = true;
	uint32 loadedCount = 0, proxyCount = 0, unloadedCount = 0, pinnedCount = 0;

	for (const Engine::Entity ent : terrainEntities)
	{
		const auto* tc = registry.try_get<Engine::TerrainComponent>(ent.GetEntityHandle());
		if (!tc) continue;
		tileGrid[{ tc->TileX, tc->TileZ }] = ent;
		if (first)
		{
			minTX = maxTX = tc->TileX;
			minTZ = maxTZ = tc->TileZ;
			first = false;
		}
		else
		{
			minTX = std::min(minTX, tc->TileX);
			maxTX = std::max(maxTX, tc->TileX);
			minTZ = std::min(minTZ, tc->TileZ);
			maxTZ = std::max(maxTZ, tc->TileZ);
		}
		if (tc->TileStreamState == Engine::ETerrainTileStreamState::Unloaded) ++unloadedCount;
		else if (tc->IsUsingProxyLod) ++proxyCount;
		else ++loadedCount;
		if (tc->IsTilePinned) ++pinnedCount;
	}

	ImGui::PushTextWrapPos(0.0f);
	ImGui::Text("%s", LOCAL_FMT("TerrainMap.TileStatsSummary",
		static_cast<uint32>(terrainEntities.size()), loadedCount, proxyCount, unloadedCount, pinnedCount).c_str());
	ImGui::PopTextWrapPos();

	// 선택 타일 제어 버튼 (Load / Unload / Pin / Sync All Seams)
	auto* selectedTerrain = (m_TargetEntity && m_TargetEntity.GetScene() == scene)
		? registry.try_get<Engine::TerrainComponent>(m_TargetEntity.GetEntityHandle())
		: nullptr;

	if (selectedTerrain)
	{
		EditorUI::TextButtonOptions btnOpt;
		if (selectedTerrain->IsTileManuallyUnloaded)
		{
			if (EditorUI::TextButton("TileLoad", "TerrainMap.TileLoad", btnOpt))
				selectedTerrain->IsTileManuallyUnloaded = false;
		}
		else
		{
			if (EditorUI::TextButton("TileUnload", "TerrainMap.TileUnload", btnOpt))
				selectedTerrain->IsTileManuallyUnloaded = true;
		}

		btnOpt.SameLine = true;
		btnOpt.Active = selectedTerrain->IsTilePinned;
		if (EditorUI::TextButton("TilePin", selectedTerrain->IsTilePinned ? "TerrainMap.TileUnpin" : "TerrainMap.TilePin", btnOpt))
			selectedTerrain->IsTilePinned = !selectedTerrain->IsTilePinned;

		btnOpt.Active = false;
		if (EditorUI::TextButton("SyncAllSeams", "TerrainMap.SyncAllSeams", btnOpt))
		{
			uint32 synced = 0;
			for (const Engine::Entity ent : terrainEntities)
				synced += Engine::TerrainUtility::SyncSceneTerrainSeams(registry, ent.GetEntityHandle());
			NotificationManager::Get().AddNotification(LOCAL("TerrainMap.Title"),
				LOCAL_FMT("TerrainMap.SyncSeamsDone", synced), ELogLevel::Info, 2.5f);
		}
	}

	ImGui::TextDisabled("%s", LOCAL_CSTR("TerrainMap.TileGridHint"));

	// 인접 빈 칸(+)을 포함해 ±1칸 여유로 격자 표시
	const int32 gridMinX = minTX - 1;
	const int32 gridMaxX = maxTX + 1;
	const int32 gridMinZ = minTZ - 1;
	const int32 gridMaxZ = maxTZ + 1;
	const int32 cols = gridMaxX - gridMinX + 1;
	const int32 rows = gridMaxZ - gridMinZ + 1;

	const ImVec2 avail = ImGui::GetContentRegionAvail();
	const float cellSize = std::clamp(std::min(avail.x / std::max(1, cols), (avail.y - 12.0f) / std::max(1, rows)), 44.0f, 96.0f);
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	SceneViewportPanel* viewport = FindPrimarySceneViewport();

	// 새 타일은 랜드스케이프 격자에만 만든다. 랜드스케이프가 없는 지형은 + 칸을 보이지 않는다.
	const Engine::Entity landscapeEntity = terrainEntities.empty() ? Engine::Entity::Null() :
		scene->FindEntity(Engine::TerrainUtility::FindOwningLandscape(registry, terrainEntities.front().GetEntityHandle()));
	const auto hasAdjacentTile = [&](int32 tx, int32 tz) -> Engine::Entity
		{
			static constexpr int32 dx[4] = { -1, 1, 0, 0 };
			static constexpr int32 dz[4] = { 0, 0, -1, 1 };
			for (int i = 0; i < 4; ++i)
			{
				auto it = tileGrid.find({ tx + dx[i], tz + dz[i] });
				if (it != tileGrid.end()) return it->second;
			}
			return Engine::Entity::Null();
		};

	for (int32 gz = gridMinZ; gz <= gridMaxZ; ++gz)
	{
		for (int32 gx = gridMinX; gx <= gridMaxX; ++gx)
		{
			const int32 col = gx - gridMinX;
			const int32 row = gridMaxZ - gz;
			const ImVec2 p0(origin.x + col * cellSize + 2.0f, origin.y + row * cellSize + 2.0f);
			const ImVec2 p1(p0.x + cellSize - 4.0f, p0.y + cellSize - 4.0f);

			ImGui::SetCursorScreenPos(p0);
			ImGui::PushID(row * 1024 + col);
			auto it = tileGrid.find({ gx, gz });
			if (it != tileGrid.end())
			{
				const Engine::Entity tileEnt = it->second;
				auto* tc = registry.try_get<Engine::TerrainComponent>(tileEnt.GetEntityHandle());
				const bool isSelected = (tileEnt == m_TargetEntity);

				ImU32 fillCol = IM_COL32(60, 185, 95, 165);
				const char* stateKey = "TerrainMap.StateLoaded";
				if (tc)
				{
					if (tc->TileStreamState == Engine::ETerrainTileStreamState::Unloaded)
					{
						fillCol = IM_COL32(75, 80, 90, 165);
						stateKey = "TerrainMap.StateUnloaded";
					}
					else if (tc->TileStreamState == Engine::ETerrainTileStreamState::LoadingAsync)
					{
						fillCol = IM_COL32(230, 195, 55, 185);
						stateKey = "TerrainMap.StateLoading";
					}
					else if (tc->IsUsingProxyLod)
					{
						fillCol = IM_COL32(65, 165, 235, 175);
						stateKey = "TerrainMap.StateProxy";
					}
				}

				if (ImGui::InvisibleButton("##TileCell", ImVec2(cellSize - 4.0f, cellSize - 4.0f)))
				{
					m_TargetEntity = tileEnt;
					SelectionManager::Get().SetSelectedEntity(tileEnt);
				}
				const bool hovered = ImGui::IsItemHovered();
				if (hovered && InputManager::Get().IsMouseButtonDoubleClicked(EMouseButton::Left) && viewport)
				{
					if (const auto* wt = registry.try_get<Engine::WorldTransformComponent>(tileEnt.GetEntityHandle()))
					{
						const float span = tc ? std::max(tc->Width, tc->Length) : 64.0f;
						viewport->FocusWorldPoint(Engine::vec3(wt->worldMatrix[3]), std::clamp(span * 0.8f, 24.0f, 180.0f));
					}
				}

				drawList->AddRectFilled(p0, p1, fillCol, 4.0f);
				const ImU32 borderCol = (tc && tc->IsTilePinned) ? IM_COL32(255, 215, 70, 255)
					: (isSelected ? IM_COL32(255, 255, 255, 255) : IM_COL32(150, 160, 175, 180));
				drawList->AddRect(p0, p1, borderCol, 4.0f, 0, (isSelected || (tc && tc->IsTilePinned)) ? 2.5f : 1.0f);

				const std::string coordText = "(" + std::to_string(gx) + "," + std::to_string(gz) + ")";
				const ImVec2 ts = ImGui::CalcTextSize(coordText.c_str());
				drawList->AddText(ImVec2(p0.x + (cellSize - 4.0f - ts.x) * 0.5f, p0.y + (cellSize - 4.0f - ts.y) * 0.5f),
					IM_COL32(250, 252, 255, 255), coordText.c_str());

				if (hovered)
				{
					const auto* nc = registry.try_get<Engine::NameComponent>(tileEnt.GetEntityHandle());
					const std::string nameStr = nc ? Engine::Unicode::WideToUtf8(nc->name) : LOCAL("TerrainEditor.DefaultName");
					ImGui::SetTooltip("%s (%d, %d)\n%s", nameStr.c_str(), gx, gz, LOCAL_CSTR(stateKey));
				}
			}
			else if (landscapeEntity && hasAdjacentTile(gx, gz))
			{
				if (ImGui::InvisibleButton("##AddTileCell", ImVec2(cellSize - 4.0f, cellSize - 4.0f)))
				{
					try
					{
						SceneEditScope edit(Application::Get().GetEditHistory(), *scene, "History.Command.CreateEntity");
						const Engine::Entity created = EntityFactory::CreateLandscapeTileEntity(scene, landscapeEntity, gx, gz);
						auto& newTc = registry.get<Engine::TerrainComponent>(created.GetEntityHandle());
						const std::size_t samples = static_cast<std::size_t>(newTc.Resolution + 1u) * (newTc.Resolution + 1u);
						newTc.HeightData.assign(samples, 0.25f);
						Engine::TerrainUtility::EnsureLayerData(newTc);
						newTc.MarkHeightDirty();
						newTc.IsDataDirty = true;
						Engine::TerrainUtility::SyncSceneTerrainSeams(registry, created.GetEntityHandle());
						m_TargetEntity = created;
						SelectionManager::Get().SetSelectedEntity(created);
					}
					catch (const std::exception& error)
					{
						EDITOR_LOG_ERROR("Landscape tile creation failed: {}", error.what());
					}
				}
				const bool hovered = ImGui::IsItemHovered();
				drawList->AddRectFilled(p0, p1, hovered ? IM_COL32(60, 85, 110, 120) : IM_COL32(34, 38, 46, 110), 4.0f);
				drawList->AddRect(p0, p1, IM_COL32(100, 120, 145, 150), 4.0f);
				const ImVec2 ts = ImGui::CalcTextSize("+");
				drawList->AddText(ImVec2(p0.x + (cellSize - 4.0f - ts.x) * 0.5f, p0.y + (cellSize - 4.0f - ts.y) * 0.5f),
					IM_COL32(190, 210, 235, 220), "+");
				if (hovered)
					ImGui::SetTooltip("%s", LOCAL_FMT("TerrainMap.AddTileTooltip", gx, gz).c_str());
			}
			ImGui::PopID();
		}
	}

	ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + rows * cellSize + 4.0f));
	ImGui::Dummy(ImVec2(cols * cellSize, 1.0f));
}
