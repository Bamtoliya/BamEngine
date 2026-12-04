#pragma once

#include "ImGuiInterface.h"
#include "RGTransientResourcePool.h"
#include "RenderGraphDebugSnapshot.h"
#include <string>

BEGIN(Editor)

class RenderGraphViewerPanel final : public IImGui
{
public:
	RenderGraphViewerPanel();
	void Draw() override;
	EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::Diagnostics; }

	void SetSnapshot(Engine::RGDebugSnapshot snapshot);
	void RefreshFromDefaultProfile();

private:
	void DrawSummaryBar();
	void DrawPassesTab();
	void DrawResourcesTab();

	Engine::RGDebugSnapshot m_Snapshot;
	Engine::RGTransientAllocationPlan m_PoolPlan;
	std::string m_StatusMessage;
	bool m_Initialized = false;
	bool m_LiveTimings = true;
};

END
