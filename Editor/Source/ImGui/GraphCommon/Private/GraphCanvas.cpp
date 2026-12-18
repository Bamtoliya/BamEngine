#include "GraphCanvas.h"
#include "EditorUI.h"
#include "IconsFontAwesome7.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "ShortcutManager.h"
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <string>
#include <string_view>

namespace Editor::GraphCommon
{
	std::vector<ed::NodeId> GetSelectedNodeIds()
	{
		std::vector<ed::NodeId> nodes(static_cast<size_t>(ed::GetSelectedNodes(nullptr, 0)));
		if (!nodes.empty()) nodes.resize(static_cast<size_t>(ed::GetSelectedNodes(nodes.data(), static_cast<int>(nodes.size()))));
		return nodes;
	}

	std::vector<ed::LinkId> GetSelectedLinkIds()
	{
		std::vector<ed::LinkId> links(static_cast<size_t>(ed::GetSelectedLinks(nullptr, 0)));
		if (!links.empty()) links.resize(static_cast<size_t>(ed::GetSelectedLinks(links.data(), static_cast<int>(links.size()))));
		return links;
	}

	bool PreserveOrSelectNode(ed::NodeId node)
	{
		const auto selected = GetSelectedNodeIds();
		if (std::ranges::find(selected, node) != selected.end()) return false;
		ed::SelectNode(node, false);
		return true;
	}

	bool PreserveOrSelectLink(ed::LinkId link)
	{
		const auto selected = GetSelectedLinkIds();
		if (std::ranges::find(selected, link) != selected.end()) return false;
		ed::SelectLink(link, false);
		return true;
	}

	ELinkContextAction DrawLinkContextMenu(bool canEdit, bool showAddReroute)
	{
		ELinkContextAction action = ELinkContextAction::None;
		if (showAddReroute && ImGui::MenuItem(LOCAL_LABEL("GraphPanel.AddReroute").c_str(), nullptr, false, canEdit))
			action = ELinkContextAction::AddReroute;

		const std::string deleteLabel = ICON_FA_TRASH " " + LOCAL_LABEL("EditorCommon.Delete");
		const char* deleteHint = ShortcutManager::Get().GetShortcutHint("Graph.Delete");
		if (ImGui::MenuItem(deleteLabel.c_str(), deleteHint, false, canEdit))
			action = ELinkContextAction::Delete;
		return action;
	}

	bool DrawResetViewToolbarIcon(EditorUI::ToolbarLayout& toolbar, const char* tooltipKey)
	{
		EditorUI::IconButtonOptions options;
		options.ShortcutHint = ShortcutManager::Get().GetShortcutHint("Graph.ResetView");
		return toolbar.Icon("GraphResetView", ICON_FA_CROSSHAIRS, tooltipKey, options);
	}

	bool DrawWireStyleToolbarIcon(EditorUI::ToolbarLayout& toolbar, int& wireStyleIndex)
	{
		static constexpr const char* wireIcons[] = {
			ICON_FA_BEZIER_CURVE, ICON_FA_MICROCHIP, ICON_FA_ARROWS_LEFT_RIGHT
		};
		const int safeIndex = (wireStyleIndex >= 0 && wireStyleIndex < 3) ? wireStyleIndex : 0;
		if (!toolbar.Icon("GraphWireStyle", wireIcons[safeIndex], "GraphPanel.WireStyleTooltip"))
			return false;
		wireStyleIndex = (safeIndex + 1) % 3;
		return true;
	}

	bool TryGetNodeRect(ed::NodeId node, GraphNodeRect& rect)
	{
		const ImVec2 position = ed::GetNodePosition(node);
		const ImVec2 size = ed::GetNodeSize(node);
		if (position.x == FLT_MAX || position.y == FLT_MAX || size.x <= 0.0f || size.y <= 0.0f) return false;
		rect = { { position.x, position.y }, { size.x, size.y } };
		return true;
	}

	char DrawAlignmentMenu(size_t selectedNodeCount)
	{
		if (selectedNodeCount < 2 || !ImGui::BeginMenu(LOCAL_LABEL("GraphPanel.Alignment").c_str())) return 0;

		struct Item { char direction; const char* action; bool distribute; };
		static constexpr Item items[] = {
			{ 'W', "AlignTop", false }, { 'S', "AlignBottom", false }, { 'A', "AlignLeft", false }, { 'D', "AlignRight", false },
			{ 'H', "DistributeHoriz", true }, { 'V', "DistributeVert", true },
		};

		char picked = 0;
		auto& shortcuts = ShortcutManager::Get();
		for (const Item& item : items)
		{
			const std::string key = std::string("Action.Graph.") + item.action;
			const std::string label = LOCAL_LABEL(key.c_str());
			const char* hint = shortcuts.GetShortcutHint(std::string("Graph.") + item.action);
			if (ImGui::MenuItem(label.c_str(), hint, false, !item.distribute || selectedNodeCount >= 3)) picked = item.direction;
		}
		ImGui::EndMenu();
		return picked;
	}

	namespace
	{
		bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle)
		{
			if (needle.empty()) return true;
			const auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
				[](char a, char b) {
					return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
				});
			return it != haystack.end();
		}
	}

	bool DrawFindNodePopup(const char* popupId, bool& openRequested, char* searchBuffer, size_t searchBufferSize,
		std::span<const FindNodeEntry> entries, ed::NodeId* outSelectedNodeId)
	{
		if (openRequested)
		{
			if (searchBuffer && searchBufferSize > 0) searchBuffer[0] = '\0';
			ImGui::OpenPopup(popupId);
			openRequested = false;
		}

		ImGui::SetNextWindowSize(ImVec2(340.0f, 0.0f), ImGuiCond_Appearing);
		if (!ImGui::BeginPopup(popupId)) return false;

		if (Engine::InputManager::Get().IsKeyButtonDown(Engine::EKeyCode::Escape))
		{
			ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
			return false;
		}

		EditorUI::SearchBarOptions searchOptions;
		searchOptions.FocusOnDraw = ImGui::IsWindowAppearing();
		const auto searchResult = EditorUI::DrawSearchBar("##FindNodeSearch", searchBuffer, searchBufferSize,
			"GraphPanel.FindNodePlaceholder", searchOptions);

		const std::string_view query = searchBuffer ? std::string_view(searchBuffer) : std::string_view{};
		ed::NodeId chosenId = ed::NodeId::Invalid;
		bool anyMatched = false;

		if (ImGui::BeginChild("##FindNodeList", ImVec2(-FLT_MIN, 240.0f), ImGuiChildFlags_Borders))
		{
			for (size_t i = 0; i < entries.size(); ++i)
			{
				const auto& entry = entries[i];
				if (!ContainsCaseInsensitive(entry.Label, query) && !ContainsCaseInsensitive(entry.Subtitle, query))
					continue;

				const bool isFirstMatch = !anyMatched;
				anyMatched = true;
				ImGui::PushID(static_cast<int>(i));
				const bool clicked = ImGui::Selectable(entry.Label.c_str(), false);
				if (!entry.Subtitle.empty())
				{
					ImGui::SameLine();
					ImGui::TextDisabled("%s", entry.Subtitle.c_str());
				}
				ImGui::PopID();

				if (clicked || (searchResult.Submitted && isFirstMatch))
				{
					chosenId = entry.Id;
					break;
				}
			}

			if (!anyMatched) EditorUI::EmptyState("GraphPanel.FindNodeEmpty");
		}
		ImGui::EndChild();

		if (chosenId)
		{
			ed::SelectNode(chosenId, false);
			ed::NavigateToSelection(false);
			if (outSelectedNodeId) *outSelectedNodeId = chosenId;
			ImGui::CloseCurrentPopup();
		}

		ImGui::EndPopup();
		return static_cast<bool>(chosenId);
	}
}
