#include "GraphCanvas.h"
#include "LocalizationManager.h"
#include "ShortcutManager.h"
#include <cfloat>
#include <string>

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

	bool TryGetNodeRect(ed::NodeId node, GraphNodeRect& rect)
	{
		const ImVec2 position = ed::GetNodePosition(node);
		const ImVec2 size = ed::GetNodeSize(node);
		if (position.x == FLT_MAX || position.y == FLT_MAX || size.x <= 0.0f || size.y <= 0.0f) return false;
		rect = { { position.x, position.y }, { size.x, size.y } };
		return true;
	}

	char DrawAlignmentMenu(size_t selectedNodeCount, const char* shortcutPrefix)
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
			const char* hint = shortcutPrefix ? shortcuts.GetShortcutHint(std::string(shortcutPrefix) + "." + item.action) : nullptr;
			if (ImGui::MenuItem(label.c_str(), hint, false, !item.distribute || selectedNodeCount >= 3)) picked = item.direction;
		}
		ImGui::EndMenu();
		return picked;
	}
}
