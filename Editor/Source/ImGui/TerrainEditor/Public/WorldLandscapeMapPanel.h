#pragma once

#include "ImGuiInterface.h"
#include "Entity.h"

BEGIN(Editor)

// 터레인 청크 미니맵 & 원클릭 카메라 안내 패널 (L2-4 1단계; L4-3에서 멀티 타일·World Partition 통합 뷰로 확장).
class WorldLandscapeMapPanel : public IImGui
{
public:
	WorldLandscapeMapPanel();
	virtual ~WorldLandscapeMapPanel() override;

	virtual void Draw() override;
	EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::SceneEditing; }

	static WorldLandscapeMapPanel* Get() { return s_Instance; }

private:
	void DrawWorldTilePartitionView(Engine::Scene* scene, const std::vector<Engine::Entity*>& terrainEntities);

	static WorldLandscapeMapPanel* s_Instance;
	Engine::Entity* m_TargetEntity = nullptr;
	int m_ViewMode = 0; // 0 = Chunk Minimap, 1 = World Tiles & Partition
	bool m_ShowHeight = true;
	bool m_ShowChunkLod = true;
	bool m_ShowAttributes = true;
	bool m_ShowCamera = true;
};

END
