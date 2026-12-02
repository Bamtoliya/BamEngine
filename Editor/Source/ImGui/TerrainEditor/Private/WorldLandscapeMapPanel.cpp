#include "WorldLandscapeMapPanel.h"
#include "EditorUI.h"
#include "ImGuiManager.h"
#include "SceneViewportPanel.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "Scene.h"
#include "TerrainComponent.h"
#include "WorldComponents.h"
#include "LocalizationManager.h"
#include "Functions.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

WorldLandscapeMapPanel* WorldLandscapeMapPanel::s_Instance = nullptr;

namespace
{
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
	std::vector<Engine::Entity*> terrainEntities;
	auto view = registry.view<Engine::TerrainComponent>();
	for (auto entityHandle : view)
	{
		if (Engine::Entity* ent = scene->FindEntity(entityHandle))
			terrainEntities.push_back(ent);
	}

	if (terrainEntities.empty())
	{
		m_TargetEntity = nullptr;
		EditorUI::EmptyState("TerrainMap.NoTerrain");
		ImGui::End();
		return;
	}

	// 선택된 엔티티가 지형이면 자동 추적, 아니면 유효한 기존 대상 또는 첫 번째 지형 선택.
	Engine::Entity* selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (selected && selected->GetScene() == scene && registry.try_get<Engine::TerrainComponent>(selected->GetEntityHandle()))
		m_TargetEntity = selected;

	const bool targetValid = m_TargetEntity && m_TargetEntity->GetScene() == scene &&
		registry.try_get<Engine::TerrainComponent>(m_TargetEntity->GetEntityHandle()) != nullptr;
	if (!targetValid)
		m_TargetEntity = terrainEntities.front();

	const auto getEntityLabel = [&](Engine::Entity* ent) -> std::string
		{
			const auto* nameComp = registry.try_get<Engine::NameComponent>(ent->GetEntityHandle());
			return nameComp ? Engine::Unicode::WideToUtf8(nameComp->name) : LOCAL("TerrainEditor.DefaultName");
		};

	// 대상 지형 선택 콤보
	if (terrainEntities.size() > 1)
	{
		const std::string currentLabel = getEntityLabel(m_TargetEntity);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::BeginCombo("##TerrainMapTarget", currentLabel.c_str()))
		{
			for (Engine::Entity* ent : terrainEntities)
			{
				const bool isSelected = ent == m_TargetEntity;
				if (ImGui::Selectable(getEntityLabel(ent).c_str(), isSelected))
					m_TargetEntity = ent;
				if (isSelected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
	}

	const auto* terrain = registry.try_get<Engine::TerrainComponent>(m_TargetEntity->GetEntityHandle());
	const auto* worldTransform = registry.try_get<Engine::WorldTransformComponent>(m_TargetEntity->GetEntityHandle());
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

				const ImVec2 p0(origin.x + gx * cellPx, origin.y + gz * cellPx);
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
			const ImVec2 cMin(origin.x + chunk.UVOffset.x * mapSize, origin.y + chunk.UVOffset.y * mapSize);
			const ImVec2 cMax(origin.x + (chunk.UVOffset.x + chunk.UVScale.x) * mapSize, origin.y + (chunk.UVOffset.y + chunk.UVScale.y) * mapSize);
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
			const ImVec2 camScr(origin.x + std::clamp(u, 0.0f, 1.0f) * mapSize, origin.y + std::clamp(v, 0.0f, 1.0f) * mapSize);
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
					const ImVec2 tip(camScr.x + nDir.x * 16.0f, camScr.y + nDir.y * 16.0f);
					drawList->AddLine(camScr, tip, IM_COL32(255, 235, 70, 240), 2.0f);
				}
			}
		}
	}

	drawList->AddRect(origin, mapMax, IM_COL32(120, 130, 145, 200), 4.0f);

	// 4. 호버 툴팁 & 원클릭 카메라 안내(FocusWorldPoint)
	if (hovered)
	{
		const ImVec2 mouse = ImGui::GetMousePos();
		const float u = std::clamp((mouse.x - origin.x) / mapSize, 0.0f, 1.0f);
		const float v = std::clamp((mouse.y - origin.y) / mapSize, 0.0f, 1.0f);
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
