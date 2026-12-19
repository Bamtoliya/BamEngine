#include "GraphEditorCommon.h"
#include "GraphCanvas.h"
#include "EditorDesignTokens.h"

namespace Editor::GraphCommon
{
	void DrawCanvasGrid(ImDrawList* drawList, const ImVec2& origin, const ImVec2& size,
		const CanvasViewportState& state, float baseGridStep, int majorInterval)
	{
		if (!drawList || size.x <= 0.0f || size.y <= 0.0f) return;

		const GridLineLayout grid = ComputeGridLines(state, baseGridStep, majorInterval);
		const ImU32 bgColor = ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::WindowBg);
		const ImU32 minorColor = IM_COL32(255, 255, 255, 16);
		const ImU32 majorColor = IM_COL32(255, 255, 255, 34);
		const ImVec2 end(origin.x + size.x, origin.y + size.y);

		drawList->AddRectFilled(origin, end, bgColor);
		drawList->PushClipRect(origin, end, true);

		for (float x = grid.minorOffsetPx.x; x < size.x; x += grid.minorStepPx)
			drawList->AddLine(ImVec2(origin.x + x, origin.y), ImVec2(origin.x + x, end.y), minorColor, 1.0f);
		for (float y = grid.minorOffsetPx.y; y < size.y; y += grid.minorStepPx)
			drawList->AddLine(ImVec2(origin.x, origin.y + y), ImVec2(end.x, origin.y + y), minorColor, 1.0f);

		for (float x = grid.majorOffsetPx.x; x < size.x; x += grid.majorStepPx)
			drawList->AddLine(ImVec2(origin.x + x, origin.y), ImVec2(origin.x + x, end.y), majorColor, 1.0f);
		for (float y = grid.majorOffsetPx.y; y < size.y; y += grid.majorStepPx)
			drawList->AddLine(ImVec2(origin.x, origin.y + y), ImVec2(end.x, origin.y + y), majorColor, 1.0f);

		drawList->PopClipRect();
	}

	void DrawMarqueeOverlay(ImDrawList* drawList, const MarqueeSelectionState& state)
	{
		if (!drawList || !state.active) return;
		const NormalizedRect rect = GetNormalizedMarqueeRect(state);
		const ImVec2 pMin(rect.min.x, rect.min.y);
		const ImVec2 pMax(rect.max.x, rect.max.y);
		const ImVec4 accent = EditorDesignTokens::Colors::Accent;
		const ImU32 fillColor = ImGui::ColorConvertFloat4ToU32(ImVec4(accent.x, accent.y, accent.z, 0.18f));
		const ImU32 borderColor = ImGui::ColorConvertFloat4ToU32(ImVec4(accent.x, accent.y, accent.z, 0.90f));
		drawList->AddRectFilled(pMin, pMax, fillColor, EditorDesignTokens::Rounding::Badge);
		drawList->AddRect(pMin, pMax, borderColor, EditorDesignTokens::Rounding::Badge, 0, 1.5f);
	}

	bool DrawSharedFindNodePopup(const char* popupId, bool& openRequested, char* searchBuffer, std::size_t searchBufferSize,
		std::span<const FindNodeEntry> entries, ax::NodeEditor::NodeId* outSelectedNodeId)
	{
		return DrawFindNodePopup(popupId, openRequested, searchBuffer, searchBufferSize, entries, outSelectedNodeId);
	}
}
