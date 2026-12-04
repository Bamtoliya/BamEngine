#pragma once

#include "ImGuiInterface.h"
#include "RGTransientResourcePool.h"
#include "RenderGraphDebugSnapshot.h"
#include <string>
#include <unordered_map>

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
	struct SmoothedPassTiming
	{
		float CpuMs = 0.0f;
		float GpuMs = 0.0f;
		bool Valid = false;
	};

	void DrawSummaryBar();
	void DrawPassesTab();
	void DrawResourcesTab();
	void UpdatePassTimings();

	Engine::RGDebugSnapshot m_Snapshot;
	Engine::RGTransientAllocationPlan m_PoolPlan;
	std::unordered_map<std::string, SmoothedPassTiming> m_SmoothedTimings;
	std::unordered_map<std::string, SmoothedPassTiming> m_DisplayedTimings;
	double m_LastDisplayRefreshSec = -1.0;
	std::string m_SelectedViewName;
	std::string m_StatusMessage;
	bool m_Initialized = false;
	bool m_LiveTimings = true;
};

END
