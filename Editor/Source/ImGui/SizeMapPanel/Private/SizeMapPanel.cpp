#include "SizeMapPanel.h"
#include "EditorDesignTokens.h"
#include "EditorPanelRegistry.h"
#include "EditorUI.h"
#include "Functions.h"
#include "IconsFontAwesome7.h"
#include "InputManager.h"
#include "LocalizationCatalogRegistry.h"
#include "LocalizationManager.h"
#include "PlatformPath.h"
#include "Resource.h"
#include "ResourceManager.h"
#include "Unicode.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <imgui.h>
#include <unordered_map>

namespace
{
	ImU32 SizeMapCategoryColor(const std::string& category)
	{
		if (category == "Texture")  return IM_COL32(66, 135, 215, 235);
		if (category == "Mesh")     return IM_COL32(82, 178, 112, 235);
		if (category == "Material") return IM_COL32(215, 148, 56, 235);
		if (category == "Shader")   return IM_COL32(158, 102, 210, 235);
		if (category == "Audio")    return IM_COL32(64, 175, 185, 235);
		if (category == "Prefab")   return IM_COL32(210, 96, 128, 235);
		if (category == "Scene")    return IM_COL32(185, 180, 75, 235);
		return IM_COL32(115, 124, 138, 235);
	}

	std::string FormatByteSize(std::uint64_t bytes)
	{
		char buf[64];
		if (bytes >= 1024ull * 1024ull)
			std::snprintf(buf, sizeof(buf), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
		else if (bytes >= 1024ull)
			std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
		else
			std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
		return buf;
	}

	std::string ShortDisplayLabel(const std::string& key)
	{
		const std::size_t slash = key.find_last_of("/\\");
		return slash != std::string::npos ? key.substr(slash + 1) : key;
	}

	const Engine::ScopedLocalizationCatalogRegistrar s_SizeMapLocalizationRegistrar(
		"com.bam.devdiagnostics",
		L"Plugins://BamDevDiagnostics/Editor/Resources/Data/Localization/Editor.SizeMap.csv",
		10);

	const Editor::ScopedEditorPanelRegistrar s_SizeMapPanelRegistrar({
		L"Size Map",
		Editor::EPanelMenuCategory::Diagnostics,
		20,
		false,
		[]() -> Editor::IImGui* { return new Editor::SizeMapPanel(); },
		"com.bam.devdiagnostics"
	});
}

Editor::SizeMapPanel::SizeMapPanel()
{
	m_Name = L"Size Map";
	m_DisplayNameKey = "SizeMap.Title";
	m_Open = false;
}

void Editor::SizeMapPanel::RefreshSnapshot()
{
	m_Initialized = true;
	m_Nodes.clear();
	m_Rects.clear();
	m_DirtyLayout = true;

	if (!Engine::ResourceManager::IsCreated()) return;

	auto& rm = Engine::ResourceManager::Get();
	const auto snapshot = rm.GetDependencySnapshot();
	m_Nodes.reserve(snapshot.Nodes.size());

	for (const auto& src : snapshot.Nodes)
	{
		SizeMap::NodeEntry entry{};
		entry.id = src.Id.GetID();
		entry.key = Engine::Unicode::WideToUtf8(src.Key);
		entry.category = SizeMap::InferCategoryFromKey(entry.key);
		entry.trackingSupported = src.TrackingSupported;

		if (const auto* res = rm.GetResource(src.Id))
		{
			entry.selfBytes = static_cast<std::uint64_t>(res->GetUploadByteSize());
		}

		if (entry.selfBytes == 0 && !src.Key.empty())
		{
			std::error_code ec;
			const std::filesystem::path resolved = Engine::PlatformPath::IsVirtualUri(entry.key)
				? Engine::PlatformPath::ResolveUri(src.Key)
				: std::filesystem::path(src.Key);
			if (!resolved.empty() && std::filesystem::is_regular_file(resolved, ec))
			{
				const auto sz = std::filesystem::file_size(resolved, ec);
				if (!ec) entry.selfBytes = static_cast<std::uint64_t>(sz);
			}
		}

		entry.dependencies.reserve(src.Dependencies.size());
		for (const auto& dep : src.Dependencies)
			entry.dependencies.push_back(dep.GetID());

		m_Nodes.push_back(std::move(entry));
	}

	SizeMap::ComputeTransitiveSizes(m_Nodes);

	if (m_HasSelection)
	{
		const bool stillExists = std::any_of(m_Nodes.begin(), m_Nodes.end(),
			[this](const SizeMap::NodeEntry& n) { return n.id == m_SelectedId; });
		if (!stillExists)
		{
			m_HasSelection = false;
			m_SelectedId = 0;
		}
	}
}

void Editor::SizeMapPanel::Draw()
{
	if (!m_Open) return;
	if (!m_Initialized) RefreshSnapshot();

	ImGui::SetNextWindowSize(ImVec2(820.0f, 540.0f), ImGuiCond_FirstUseEver);
	const std::string title = GetDisplayName() + "###SizeMapPanel";
	if (BeginPanelWindow(title.c_str(), m_Open))
	{
		DrawToolbar();
		ImGui::Separator();

		const ImVec2 avail = ImGui::GetContentRegionAvail();
		const float inspectorH = m_HasSelection ? 150.0f : 0.0f;
		const float mapH = std::max(120.0f, avail.y - inspectorH - (m_HasSelection ? 12.0f : 0.0f));

		DrawTreemapCanvas(avail.x, mapH);
		if (m_HasSelection)
		{
			ImGui::Separator();
			DrawSelectionInspector();
		}
	}
	ImGui::End();
}

void Editor::SizeMapPanel::DrawToolbar()
{
	if (ImGui::Button((ICON_FA_ROTATE " " + LOCAL_LABEL("SizeMap.Refresh")).c_str()))
		RefreshSnapshot();

	ImGui::SameLine();
	if (ImGui::Checkbox(LOCAL_LABEL("SizeMap.TransitiveMode").c_str(), &m_UseTransitiveSize))
		m_DirtyLayout = true;

	ImGui::SameLine();
	ImGui::SetNextItemWidth(260.0f);
	EditorUI::DrawSearchBar("SizeMapSearch", m_SearchBuffer, sizeof(m_SearchBuffer), "SizeMap.SearchPlaceholder");

	if (m_LastFilter != m_SearchBuffer)
	{
		m_LastFilter = m_SearchBuffer;
		m_DirtyLayout = true;
	}

	std::uint64_t totalSelf = 0;
	for (const auto& n : m_Nodes) totalSelf += n.selfBytes;

	ImGui::SameLine();
	ImGui::TextDisabled("%s: %zu | %s: %s",
		LOCAL_CSTR("SizeMap.AssetCount"), m_Nodes.size(),
		LOCAL_CSTR("SizeMap.TotalSize"), FormatByteSize(totalSelf).c_str());
}

void Editor::SizeMapPanel::DrawTreemapCanvas(float width, float height)
{
	std::vector<SizeMap::NodeEntry> filtered;
	filtered.reserve(m_Nodes.size());
	for (const auto& node : m_Nodes)
	{
		if (!m_LastFilter.empty() &&
			!Engine::ContainsCaseInsensitiveAscii(node.key, m_LastFilter) &&
			!Engine::ContainsCaseInsensitiveAscii(node.category, m_LastFilter))
			continue;
		filtered.push_back(node);
	}

	if (filtered.empty())
	{
		EditorUI::EmptyState(m_Nodes.empty() ? "SizeMap.Empty" : "SizeMap.SearchEmpty");
		return;
	}

	if (m_DirtyLayout || m_Rects.empty())
	{
		m_Rects = SizeMap::ComputeSquarifiedTreemap(filtered, 0.0f, 0.0f, width, height, m_UseTransitiveSize);
		m_DirtyLayout = false;
	}
	else
	{
		m_Rects = SizeMap::ComputeSquarifiedTreemap(filtered, 0.0f, 0.0f, width, height, m_UseTransitiveSize);
	}

	if (m_Rects.empty())
	{
		EditorUI::EmptyState("SizeMap.ZeroBytes");
		return;
	}

	const ImVec2 origin = ImGui::GetCursorScreenPos();
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	drawList->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height),
		ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::WindowBg), EditorDesignTokens::Rounding::Frame);

	ImGui::InvisibleButton("##SizeMapCanvas", ImVec2(width, height));
	const bool canvasHovered = ImGui::IsItemHovered();
	auto& input = Engine::InputManager::Get();
	const Engine::vec2 mouse = input.GetScreenMousePosition();

	for (const auto& r : m_Rects)
	{
		const ImVec2 pMin(origin.x + r.x + 1.0f, origin.y + r.y + 1.0f);
		const ImVec2 pMax(origin.x + r.x + r.w - 1.0f, origin.y + r.y + r.h - 1.0f);
		if (pMax.x <= pMin.x || pMax.y <= pMin.y) continue;

		const bool isSelected = m_HasSelection && m_SelectedId == r.id;
		const bool isHovered = canvasHovered && mouse.x >= pMin.x && mouse.x <= pMax.x && mouse.y >= pMin.y && mouse.y <= pMax.y;
		const ImU32 fill = SizeMapCategoryColor(r.category);
		const ImU32 border = isSelected ? IM_COL32(255, 255, 255, 255)
			: (isHovered ? IM_COL32(255, 255, 255, 190) : IM_COL32(15, 18, 22, 220));

		drawList->AddRectFilled(pMin, pMax, fill, EditorDesignTokens::Rounding::Badge);
		drawList->AddRect(pMin, pMax, border, EditorDesignTokens::Rounding::Badge, 0, isSelected ? 2.0f : 1.0f);

		if (r.w > 70.0f && r.h > 28.0f)
		{
			const std::string shortLabel = ShortDisplayLabel(r.label);
			const std::string sizeText = FormatByteSize(r.bytes);
			drawList->PushClipRect(pMin, pMax, true);
			drawList->AddText(ImVec2(pMin.x + 5.0f, pMin.y + 3.0f), IM_COL32(255, 255, 255, 245), shortLabel.c_str());
			if (r.h > 44.0f)
				drawList->AddText(ImVec2(pMin.x + 5.0f, pMin.y + 21.0f), IM_COL32(235, 240, 248, 215), sizeText.c_str());
			drawList->PopClipRect();
		}

		if (isHovered)
		{
			ImGui::SetTooltip("%s\n[%s] %s (%.1f%%)", r.label.c_str(), r.category.c_str(),
				FormatByteSize(r.bytes).c_str(), r.share * 100.0f);
			if (input.IsMouseButtonDown(Engine::EMouseButton::Left))
			{
				m_HasSelection = true;
				m_SelectedId = r.id;
			}
		}
	}
}

void Editor::SizeMapPanel::DrawSelectionInspector()
{
	const auto it = std::find_if(m_Nodes.begin(), m_Nodes.end(),
		[this](const SizeMap::NodeEntry& n) { return n.id == m_SelectedId; });
	if (it == m_Nodes.end()) return;

	const auto& node = *it;
	std::unordered_map<std::uint64_t, const SizeMap::NodeEntry*> byId;
	byId.reserve(m_Nodes.size());
	for (const auto& n : m_Nodes) byId[n.id] = &n;

	const std::string summary = LOCAL_FMT("SizeMap.SelectionSummary",
		node.key, node.category,
		LOCAL("SizeMap.SelfSize"), FormatByteSize(node.selfBytes),
		LOCAL("SizeMap.TransitiveSize"), FormatByteSize(node.transitiveBytes),
		node.dependencies.size());
	ImGui::TextUnformatted(summary.c_str());

	if (node.dependencies.empty())
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("SizeMap.NoDependencies"));
		return;
	}

	constexpr ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
	if (!ImGui::BeginTable("##SizeMapDeps", 3, flags, ImVec2(0.0f, -FLT_MIN))) return;

	ImGui::TableSetupScrollFreeze(0, 1);
	ImGui::TableSetupColumn(LOCAL_CSTR("SizeMap.ColAsset"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
	ImGui::TableSetupColumn(LOCAL_CSTR("SizeMap.ColCategory"), ImGuiTableColumnFlags_WidthFixed, 95.0f);
	ImGui::TableSetupColumn(LOCAL_CSTR("SizeMap.ColSize"), ImGuiTableColumnFlags_WidthFixed, 100.0f);
	ImGui::TableHeadersRow();

	for (const std::uint64_t depId : node.dependencies)
	{
		const auto depIt = byId.find(depId);
		if (depIt == byId.end()) continue;
		const auto* dep = depIt->second;
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		if (ImGui::Selectable(dep->key.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
			m_SelectedId = dep->id;
		ImGui::TableSetColumnIndex(1);
		ImGui::TextUnformatted(dep->category.c_str());
		ImGui::TableSetColumnIndex(2);
		ImGui::TextUnformatted(FormatByteSize(dep->selfBytes).c_str());
	}
	ImGui::EndTable();
}
