#include "RenderGraphViewerPanel.h"

#include "DeferredProfilePasses.h"
#include "EditorPanelRegistry.h"
#include "EditorUI.h"
#include "Functions.h"
#include "LocalizationCatalogRegistry.h"
#include "LocalizationManager.h"
#include "PlatformPath.h"
#include "RHI.h"
#include "RenderGraph.h"
#include "RenderPipelineGraphAdapter.h"
#include "RenderPipelineProfile.h"
#include "Renderer.h"

#include <algorithm>
#include <imgui.h>

namespace
{
	const char* ResourceStateToString(Engine::ERGResourceState state) noexcept
	{
		switch (state)
		{
		case Engine::ERGResourceState::Common:           return "Common";
		case Engine::ERGResourceState::RenderTarget:     return "RenderTarget";
		case Engine::ERGResourceState::DepthWrite:       return "DepthWrite";
		case Engine::ERGResourceState::DepthRead:        return "DepthRead";
		case Engine::ERGResourceState::ShaderResource:   return "ShaderResource";
		case Engine::ERGResourceState::UnorderedAccess:  return "UnorderedAccess";
		case Engine::ERGResourceState::CopySource:       return "CopySource";
		case Engine::ERGResourceState::CopyDest:         return "CopyDest";
		case Engine::ERGResourceState::IndirectArgument: return "IndirectArgument";
		case Engine::ERGResourceState::Present:          return "Present";
		default:                                         return "Unknown";
		}
	}

	const Engine::RHIPassMetric* FindPassMetric(const Engine::RHIFrameMetrics& metrics, const std::string& passName)
	{
		const std::wstring wideName = Engine::Utf8ToPath(passName).wstring();
		const std::wstring suffix = L"_" + wideName;
		for (const auto& m : metrics.PassMetrics)
		{
			if (m.PassName == wideName)
				return &m;
			if (m.PassName.size() >= suffix.size() &&
				m.PassName.compare(m.PassName.size() - suffix.size(), suffix.size(), suffix) == 0)
				return &m;
		}
		return nullptr;
	}

	const Engine::ScopedLocalizationCatalogRegistrar s_RenderGraphViewerLocalizationRegistrar(
		"com.bam.devdiagnostics",
		L"Plugins://BamDevDiagnostics/Editor/Resources/Data/Localization/Editor.RenderGraphViewer.csv",
		10);

	const Editor::ScopedEditorPanelRegistrar s_RenderGraphViewerPanelRegistrar({
		L"Render Graph Viewer",
		Editor::EPanelMenuCategory::Diagnostics,
		10,
		false,
		[]() -> Editor::IImGui* { return new Editor::RenderGraphViewerPanel(); },
		"com.bam.devdiagnostics"
	});
}

Editor::RenderGraphViewerPanel::RenderGraphViewerPanel()
{
	m_Name = L"Render Graph Viewer";
	m_DisplayNameKey = "RenderGraphViewer.Title";
	m_Open = false;
}

void Editor::RenderGraphViewerPanel::SetSnapshot(Engine::RGDebugSnapshot snapshot)
{
	m_Snapshot = std::move(snapshot);
	m_PoolPlan = Engine::BuildTransientAllocationPlan(m_Snapshot);
	m_SmoothedTimings.clear();
	m_DisplayedTimings.clear();
	m_LastDisplayRefreshSec = -1.0;
	m_StatusMessage.clear();
	m_Initialized = true;
}

void Editor::RenderGraphViewerPanel::RefreshFromDefaultProfile()
{
	m_Initialized = true;
	const auto activeViews = Engine::DeferredProfilePasses::GetActiveViewNames();
	if (!activeViews.empty())
	{
		if (m_SelectedViewName.empty() ||
			std::find(activeViews.begin(), activeViews.end(), m_SelectedViewName) == activeViews.end())
		{
			m_SelectedViewName = activeViews.front();
		}
		if (const auto* liveSnapshot = Engine::DeferredProfilePasses::GetCompiledGraphSnapshotForView(m_SelectedViewName);
			liveSnapshot && !liveSnapshot->Passes.empty())
		{
			SetSnapshot(*liveSnapshot);
			return;
		}
	}

	Engine::RenderPipelineProfile profile;
	const auto resolvedPath = Engine::PlatformPath::ResolveUri(L"Engine://RenderPipelines/Deferred.bamrenderpipeline.json");
	const auto loaded = Engine::LoadRenderPipelineProfile(resolvedPath, profile);
	if (!loaded)
	{
		m_Snapshot = {};
		m_PoolPlan = {};
		m_StatusMessage = loaded.Message;
		return;
	}

	Engine::RenderGraph rg;
	const auto built = Engine::BuildRenderGraphFromProfile(profile, 1920, 1080, rg);
	if (!built)
	{
		m_Snapshot = {};
		m_PoolPlan = {};
		m_StatusMessage = built.ErrorMessage;
		return;
	}

	const auto compiled = rg.Compile();
	if (!compiled)
	{
		m_Snapshot = {};
		m_PoolPlan = {};
		m_StatusMessage = compiled.ErrorMessage;
		return;
	}

	SetSnapshot(rg.GetDebugSnapshot());
}

void Editor::RenderGraphViewerPanel::Draw()
{
	if (!m_Open)
		return;

	if (!m_Initialized)
		RefreshFromDefaultProfile();

	ImGui::SetNextWindowSize(ImVec2(760.0f, 520.0f), ImGuiCond_FirstUseEver);
	const auto title = GetDisplayName() + "###RenderGraphViewerPanel";
	if (BeginPanelWindow(title.c_str(), m_Open))
	{
		DrawSummaryBar();
		ImGui::Separator();

		if (!m_StatusMessage.empty())
		{
			ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "%s", m_StatusMessage.c_str());
		}
		else if (m_Snapshot.Passes.empty())
		{
			EditorUI::EmptyState("RenderGraphViewer.Empty");
		}
		else if (ImGui::BeginTabBar("##RenderGraphViewerTabs"))
		{
			if (ImGui::BeginTabItem(LOCAL_CSTR("RenderGraphViewer.Tab.Passes")))
			{
				DrawPassesTab();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem(LOCAL_CSTR("RenderGraphViewer.Tab.Resources")))
			{
				DrawResourcesTab();
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
	}
	ImGui::End();
}

void Editor::RenderGraphViewerPanel::DrawSummaryBar()
{
	if (ImGui::Button(LOCAL_CSTR("RenderGraphViewer.Refresh")))
		RefreshFromDefaultProfile();

	const auto activeViews = Engine::DeferredProfilePasses::GetActiveViewNames();
	if (!activeViews.empty())
	{
		if (std::find(activeViews.begin(), activeViews.end(), m_SelectedViewName) == activeViews.end())
			RefreshFromDefaultProfile();
		ImGui::SameLine();
		ImGui::SetNextItemWidth(140.0f);
		if (ImGui::BeginCombo("##RGViewSelector", m_SelectedViewName.c_str()))
		{
			for (const auto& view : activeViews)
			{
				const bool selected = (view == m_SelectedViewName);
				if (ImGui::Selectable(view.c_str(), selected))
				{
					m_SelectedViewName = view;
					RefreshFromDefaultProfile();
				}
				if (selected)
					ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
	}

	ImGui::SameLine();
	ImGui::Checkbox(LOCAL_CSTR("RenderGraphViewer.LiveTimings"), &m_LiveTimings);

	ImGui::SameLine();
	bool rgExec = Engine::DeferredProfilePasses::IsRenderGraphExecutionEnabled();
	if (ImGui::Checkbox(LOCAL_CSTR("RenderGraphViewer.AbToggle"), &rgExec))
		Engine::DeferredProfilePasses::SetRenderGraphExecutionEnabled(rgExec);

	ImGui::SameLine();
	const auto totalPasses = static_cast<int>(m_Snapshot.Passes.size());
	const auto activePasses = static_cast<int>(m_Snapshot.ExecutionOrder.size());
	const auto culledPasses = totalPasses - activePasses;
	const double logicalMb = static_cast<double>(m_PoolPlan.Stats.LogicalTextureBytes) / (1024.0 * 1024.0);
	const double physicalMb = static_cast<double>(m_PoolPlan.Stats.PhysicalTextureBytes) / (1024.0 * 1024.0);
	ImGui::Text("%s: %d / %d (%s: %d)  |  %s: %u -> %u (%s: %u)  |  ",
		LOCAL_CSTR("RenderGraphViewer.Summary.Passes"), activePasses, totalPasses,
		LOCAL_CSTR("RenderGraphViewer.Summary.Culled"), culledPasses,
		LOCAL_CSTR("RenderGraphViewer.Summary.Slots"),
		m_PoolPlan.Stats.LogicalTextureCount,
		m_PoolPlan.Stats.PhysicalTextureSlotCount,
		LOCAL_CSTR("RenderGraphViewer.Summary.Reused"),
		m_PoolPlan.Stats.ReusedTextureCount);
	ImGui::SameLine(0.0f, 0.0f);
	ImGui::Text(LOCAL_CSTR("RenderGraphViewer.Summary.VramFormat"),
		LOCAL_CSTR("RenderGraphViewer.Summary.Vram"), logicalMb, physicalMb);
	if (Engine::DeferredProfilePasses::IsRenderGraphExecutionEnabled())
	{
		ImGui::SameLine(0.0f, 0.0f);
		const std::size_t gpuPoolCount = m_SelectedViewName.empty()
			? Engine::DeferredProfilePasses::GetLatestGpuTransientCachedCount()
			: Engine::DeferredProfilePasses::GetGpuTransientCachedCountForView(m_SelectedViewName);
		const bool failed = Engine::DeferredProfilePasses::HasTransientAllocationFailure(m_SelectedViewName);
		const ImVec4 warning(0.9f, 0.6f, 0.2f, 1.0f);
		ImGui::TextColored(failed ? warning : ImVec4(0.4f, 0.9f, 0.55f, 1.0f),
			LOCAL_CSTR("RenderGraphViewer.Summary.LiveExecFormat"),
			Engine::DeferredProfilePasses::GetLastFrameSubmittedBarrierCount(),
			gpuPoolCount);
		if (failed)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, warning);
			ImGui::TextWrapped("%s", LOCAL_CSTR("RenderGraphViewer.Summary.PoolAllocationFailed"));
			ImGui::PopStyleColor();
		}
	}
}

void Editor::RenderGraphViewerPanel::UpdatePassTimings()
{
	if (!m_LiveTimings)
	{
		m_SmoothedTimings.clear();
		m_DisplayedTimings.clear();
		m_LastDisplayRefreshSec = -1.0;
		return;
	}

	if (!Engine::Renderer::IsCreated() || !Engine::Renderer::Get().GetRHI())
		return;

	const auto& last = Engine::Renderer::Get().GetRHI()->GetLastFrameMetrics();
	if (!last.Available)
		return;

	constexpr float kEmaAlpha = 0.15f;
	for (const auto& pass : m_Snapshot.Passes)
	{
		if (pass.Culled)
			continue;
		const Engine::RHIPassMetric* metric = FindPassMetric(last, pass.Name);
		if (!metric)
			continue;

		auto& entry = m_SmoothedTimings[pass.Name];
		if (!entry.Valid)
		{
			entry.CpuMs = metric->CPUTimeMs;
			entry.GpuMs = metric->GPUTimeMs;
			entry.Valid = true;
		}
		else
		{
			entry.CpuMs += kEmaAlpha * (metric->CPUTimeMs - entry.CpuMs);
			entry.GpuMs += kEmaAlpha * (metric->GPUTimeMs - entry.GpuMs);
		}
	}

	const double now = ImGui::GetTime();
	if (m_LastDisplayRefreshSec < 0.0 || (now - m_LastDisplayRefreshSec) >= 0.25)
	{
		m_DisplayedTimings = m_SmoothedTimings;
		m_LastDisplayRefreshSec = now;
	}
}

void Editor::RenderGraphViewerPanel::DrawPassesTab()
{
	UpdatePassTimings();

	constexpr ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
		ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;

	if (ImGui::BeginTable("##RGPassesTable", 6, flags))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 36.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.PassName"), ImGuiTableColumnFlags_WidthStretch, 0.28f);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.Status"), ImGuiTableColumnFlags_WidthFixed, 80.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.CpuMs"), ImGuiTableColumnFlags_WidthFixed, 76.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.GpuMs"), ImGuiTableColumnFlags_WidthFixed, 76.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.Barriers"), ImGuiTableColumnFlags_WidthStretch, 0.52f);
		ImGui::TableHeadersRow();

		for (const auto& pass : m_Snapshot.Passes)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			if (pass.ExecutionIndex >= 0)
				ImGui::Text("%d", pass.ExecutionIndex);
			else
				ImGui::TextDisabled("-");

			ImGui::TableNextColumn();
			ImGui::TextUnformatted(pass.Name.c_str());

			ImGui::TableNextColumn();
			if (pass.Culled)
			{
				ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.2f, 1.0f), "%s", LOCAL_CSTR("RenderGraphViewer.Status.Culled"));
				if (ImGui::IsItemHovered() && !pass.CulledReason.empty())
					ImGui::SetTooltip("%s", pass.CulledReason.c_str());
			}
			else
			{
				ImGui::TextColored(ImVec4(0.4f, 0.85f, 0.45f, 1.0f), "%s", LOCAL_CSTR("RenderGraphViewer.Status.Active"));
			}

			const SmoothedPassTiming* timing = nullptr;
			if (!pass.Culled && m_LiveTimings)
			{
				if (const auto it = m_DisplayedTimings.find(pass.Name); it != m_DisplayedTimings.end() && it->second.Valid)
					timing = &it->second;
			}

			ImGui::TableNextColumn();
			if (timing)
				ImGui::Text("%.2f", timing->CpuMs);
			else
				ImGui::TextDisabled("-");

			ImGui::TableNextColumn();
			if (timing)
			{
				if (timing->GpuMs >= 5.0f)
					ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%.2f", timing->GpuMs);
				else if (timing->GpuMs >= 2.0f)
					ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "%.2f", timing->GpuMs);
				else
					ImGui::Text("%.2f", timing->GpuMs);
			}
			else
			{
				ImGui::TextDisabled("-");
			}

			ImGui::TableNextColumn();
			if (pass.PreBarriers.empty())
			{
				ImGui::TextDisabled("-");
			}
			else
			{
				for (const auto& barrier : pass.PreBarriers)
				{
					const auto& pool = barrier.IsTexture ? m_Snapshot.Textures : m_Snapshot.Buffers;
					const char* resName = (barrier.ResourceIndex < pool.size()) ? pool[barrier.ResourceIndex].Name.c_str() : "?";
					if (barrier.IsUAV)
						ImGui::Text(LOCAL_CSTR("RenderGraphViewer.UavFormat"), resName);
					else
						ImGui::Text("%s: %s -> %s", resName, ResourceStateToString(barrier.Before), ResourceStateToString(barrier.After));
				}
			}
		}
		ImGui::EndTable();
	}
}

void Editor::RenderGraphViewerPanel::DrawResourcesTab()
{
	constexpr ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
		ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
	const int totalExec = static_cast<int>(m_Snapshot.ExecutionOrder.size());

	if (ImGui::BeginTable("##RGResourcesTable", 5, flags))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.Resource"), ImGuiTableColumnFlags_WidthStretch, 0.30f);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.Kind"), ImGuiTableColumnFlags_WidthFixed, 85.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.Slot"), ImGuiTableColumnFlags_WidthFixed, 75.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.Lifetime"), ImGuiTableColumnFlags_WidthFixed, 85.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("RenderGraphViewer.Col.Timeline"), ImGuiTableColumnFlags_WidthStretch, 0.70f);
		ImGui::TableHeadersRow();

		for (std::size_t i = 0; i < m_Snapshot.Textures.size(); ++i)
		{
			const auto& tex = m_Snapshot.Textures[i];
			ImGui::TableNextRow();

			ImGui::TableNextColumn();
			ImGui::Text(LOCAL_CSTR("RenderGraphViewer.TexSizeFormat"), tex.Name.c_str(), tex.TextureDesc.Width, tex.TextureDesc.Height);

			ImGui::TableNextColumn();
			ImGui::TextUnformatted(tex.Imported ? LOCAL_CSTR("RenderGraphViewer.Kind.Imported") : LOCAL_CSTR("RenderGraphViewer.Kind.Transient"));

			ImGui::TableNextColumn();
			const std::int32_t slot = (i < m_PoolPlan.TextureToSlot.size()) ? m_PoolPlan.TextureToSlot[i] : -1;
			if (slot >= 0)
				ImGui::Text(LOCAL_CSTR("RenderGraphViewer.SlotFormat"), slot);
			else
				ImGui::TextDisabled("-");

			ImGui::TableNextColumn();
			if (tex.FirstUseExecutionIndex >= 0)
				ImGui::Text("[%d .. %d]", tex.FirstUseExecutionIndex, tex.LastUseExecutionIndex);
			else
				ImGui::TextDisabled("-");

			ImGui::TableNextColumn();
			if (totalExec > 0 && tex.FirstUseExecutionIndex >= 0)
			{
				const ImVec2 pos = ImGui::GetCursorScreenPos();
				const float availW = ImGui::GetContentRegionAvail().x;
				const float barH = ImGui::GetTextLineHeight();
				const float x0 = pos.x + (availW * static_cast<float>(tex.FirstUseExecutionIndex) / static_cast<float>(totalExec));
				const float x1 = pos.x + (availW * static_cast<float>(tex.LastUseExecutionIndex + 1) / static_cast<float>(totalExec));
				const ImU32 color = tex.Imported ? IM_COL32(90, 160, 240, 220) : IM_COL32(80, 200, 130, 220);
				ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x0, pos.y + 2.0f), ImVec2(x1, pos.y + barH - 2.0f), color, 3.0f);
				ImGui::Dummy(ImVec2(availW, barH));
			}
			else
			{
				ImGui::TextDisabled("-");
			}
		}
		ImGui::EndTable();
	}
}
