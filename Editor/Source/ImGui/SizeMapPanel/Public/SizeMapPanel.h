#pragma once

#include "ImGuiInterface.h"
#include "SizeMapLayout.h"
#include <cstdint>
#include <string>
#include <vector>

BEGIN(Editor)

class SizeMapPanel final : public IImGui
{
public:
	SizeMapPanel();
	void Draw() override;
	EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::Diagnostics; }

	void RefreshSnapshot();

private:
	void DrawToolbar();
	void DrawTreemapCanvas(float width, float height);
	void DrawSelectionInspector();

	std::vector<SizeMap::NodeEntry> m_Nodes;
	std::vector<SizeMap::TreemapRect> m_Rects;
	bool m_Initialized = false;
	bool m_UseTransitiveSize = true;
	bool m_HasSelection = false;
	std::uint64_t m_SelectedId = 0;
	char m_SearchBuffer[256] = {};
	std::string m_LastFilter;
	bool m_DirtyLayout = true;
};

END
