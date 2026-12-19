#pragma once

#include "GraphLayout.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#if !defined(BAM_GRAPH_COMMON_HEADLESS) && __has_include(<imgui.h>) && __has_include(<imgui_node_editor.h>)
#include <imgui.h>
#include <imgui_node_editor.h>
#define BAM_GRAPH_EDITOR_COMMON_HAS_IMGUI 1
#else
#define BAM_GRAPH_EDITOR_COMMON_HAS_IMGUI 0
#endif

// Shared node graph canvas math, marquee selection, grid layout, and pin color conventions.
// Pure math types/functions remain usable in headless CTests when BAM_GRAPH_COMMON_HEADLESS is defined.
namespace Editor::GraphCommon
{
	struct CanvasViewportState
	{
		glm::vec2 pan{ 0.0f, 0.0f };
		float zoom = 1.0f;
		float minZoom = 0.25f;
		float maxZoom = 2.5f;
	};

	struct GridLineLayout
	{
		float minorStepPx = 32.0f;
		float majorStepPx = 128.0f;
		glm::vec2 minorOffsetPx{ 0.0f, 0.0f };
		glm::vec2 majorOffsetPx{ 0.0f, 0.0f };
		int majorInterval = 4;
	};

	struct MarqueeSelectionState
	{
		bool active = false;
		glm::vec2 start{ 0.0f, 0.0f };
		glm::vec2 end{ 0.0f, 0.0f };
	};

	struct NormalizedRect
	{
		glm::vec2 min{ 0.0f, 0.0f };
		glm::vec2 max{ 0.0f, 0.0f };
	};

	enum class EStandardPinKind : std::uint8_t
	{
		Exec,
		Bool,
		Int,
		Float,
		Vector2,
		Vector3,
		Vector4,
		Color,
		String,
		Object,
		Input,
		Output,
		Entry,
		AnyState,
	};

	struct PinColorRGBA
	{
		std::uint8_t r = 220;
		std::uint8_t g = 220;
		std::uint8_t b = 220;
		std::uint8_t a = 255;
	};

	inline float ClampCanvasZoom(float zoom, float minZoom = 0.25f, float maxZoom = 2.5f)
	{
		if (!std::isfinite(zoom)) return 1.0f;
		const float safeMin = std::max(0.05f, minZoom);
		const float safeMax = std::max(safeMin, maxZoom);
		return std::clamp(zoom, safeMin, safeMax);
	}

	inline glm::vec2 ScreenToCanvas(const CanvasViewportState& state, const glm::vec2& screenPos, const glm::vec2& origin)
	{
		const float z = ClampCanvasZoom(state.zoom, state.minZoom, state.maxZoom);
		return (screenPos - origin - state.pan) / z;
	}

	inline glm::vec2 CanvasToScreen(const CanvasViewportState& state, const glm::vec2& canvasPos, const glm::vec2& origin)
	{
		const float z = ClampCanvasZoom(state.zoom, state.minZoom, state.maxZoom);
		return origin + state.pan + canvasPos * z;
	}

	inline void PanCanvas(CanvasViewportState& state, const glm::vec2& screenDelta)
	{
		if (!std::isfinite(screenDelta.x) || !std::isfinite(screenDelta.y)) return;
		state.pan += screenDelta;
	}

	// Zooms around localPivot (relative to canvas origin) so the canvas point under the pivot stays stationary.
	inline void ZoomCanvasAt(CanvasViewportState& state, float zoomFactor, const glm::vec2& localPivot)
	{
		if (!std::isfinite(zoomFactor) || zoomFactor <= 0.0f) return;
		const float oldZoom = ClampCanvasZoom(state.zoom, state.minZoom, state.maxZoom);
		const float newZoom = ClampCanvasZoom(oldZoom * zoomFactor, state.minZoom, state.maxZoom);
		const glm::vec2 canvasPivot = (localPivot - state.pan) / oldZoom;
		state.zoom = newZoom;
		state.pan = localPivot - canvasPivot * newZoom;
	}

	inline GridLineLayout ComputeGridLines(const CanvasViewportState& state, float baseGridStep = 32.0f, int majorInterval = 4)
	{
		GridLineLayout layout{};
		const float safeBase = (std::isfinite(baseGridStep) && baseGridStep > 1.0f) ? baseGridStep : 32.0f;
		const int safeInterval = std::max(2, majorInterval);
		const float zoom = ClampCanvasZoom(state.zoom, state.minZoom, state.maxZoom);

		float minorStep = safeBase * zoom;
		while (minorStep < 12.0f) minorStep *= static_cast<float>(safeInterval);
		while (minorStep > 160.0f) minorStep /= static_cast<float>(safeInterval);

		const float majorStep = minorStep * static_cast<float>(safeInterval);
		const auto positiveMod = [](float v, float m) -> float
		{
			const float r = std::fmod(v, m);
			return r < 0.0f ? r + m : r;
		};

		layout.minorStepPx = minorStep;
		layout.majorStepPx = majorStep;
		layout.majorInterval = safeInterval;
		layout.minorOffsetPx = { positiveMod(state.pan.x, minorStep), positiveMod(state.pan.y, minorStep) };
		layout.majorOffsetPx = { positiveMod(state.pan.x, majorStep), positiveMod(state.pan.y, majorStep) };
		return layout;
	}

	inline void BeginMarquee(MarqueeSelectionState& state, const glm::vec2& startPos)
	{
		state.active = true;
		state.start = startPos;
		state.end = startPos;
	}

	inline void UpdateMarquee(MarqueeSelectionState& state, const glm::vec2& currentPos)
	{
		if (state.active) state.end = currentPos;
	}

	inline NormalizedRect EndMarquee(MarqueeSelectionState& state)
	{
		const NormalizedRect rect{ glm::min(state.start, state.end), glm::max(state.start, state.end) };
		state.active = false;
		return rect;
	}

	inline NormalizedRect GetNormalizedMarqueeRect(const MarqueeSelectionState& state)
	{
		return { glm::min(state.start, state.end), glm::max(state.start, state.end) };
	}

	inline bool RectIntersects(const glm::vec2& aMin, const glm::vec2& aMax, const glm::vec2& bMin, const glm::vec2& bMax)
	{
		return aMin.x <= bMax.x && aMax.x >= bMin.x && aMin.y <= bMax.y && aMax.y >= bMin.y;
	}

	inline std::vector<std::size_t> CollectMarqueeNodeIndices(const MarqueeSelectionState& marquee,
		std::span<const GraphNodeRect> nodeRects)
	{
		std::vector<std::size_t> hits;
		const NormalizedRect box = GetNormalizedMarqueeRect(marquee);
		for (std::size_t i = 0; i < nodeRects.size(); ++i)
		{
			const auto& rect = nodeRects[i];
			if (RectIntersects(box.min, box.max, rect.position, rect.position + rect.size))
				hits.push_back(i);
		}
		return hits;
	}

	inline constexpr PinColorRGBA GetStandardPinColorRGBA(EStandardPinKind kind) noexcept
	{
		switch (kind)
		{
		case EStandardPinKind::Exec:     return { 245, 245, 245, 255 };
		case EStandardPinKind::Bool:     return { 220,  65,  65, 255 };
		case EStandardPinKind::Int:      return {  45, 200, 175, 255 };
		case EStandardPinKind::Float:    return { 145, 225,  80, 255 };
		case EStandardPinKind::Vector2:  return { 245, 195,  65, 255 };
		case EStandardPinKind::Vector3:  return { 245, 195,  65, 255 };
		case EStandardPinKind::Vector4:  return { 245, 195,  65, 255 };
		case EStandardPinKind::Color:    return { 240, 120, 210, 255 };
		case EStandardPinKind::String:   return { 225, 115, 205, 255 };
		case EStandardPinKind::Object:   return {  75, 165, 245, 255 };
		case EStandardPinKind::Input:    return { 100, 180, 245, 255 };
		case EStandardPinKind::Output:   return { 245, 175,  65, 255 };
		case EStandardPinKind::Entry:    return {  75, 215, 115, 255 };
		case EStandardPinKind::AnyState: return { 195, 130, 245, 255 };
		}
		return { 220, 220, 220, 255 };
	}

#if BAM_GRAPH_EDITOR_COMMON_HAS_IMGUI
	struct FindNodeEntry;

	inline ImU32 GetStandardPinColor(EStandardPinKind kind) noexcept
	{
		const PinColorRGBA c = GetStandardPinColorRGBA(kind);
		return IM_COL32(c.r, c.g, c.b, c.a);
	}

	inline ImVec4 GetStandardPinColorVec4(EStandardPinKind kind) noexcept
	{
		const PinColorRGBA c = GetStandardPinColorRGBA(kind);
		constexpr float inv = 1.0f / 255.0f;
		return ImVec4(c.r * inv, c.g * inv, c.b * inv, c.a * inv);
	}

	// Shared canvas grid renderer using EditorDesignTokens styling.
	void DrawCanvasGrid(ImDrawList* drawList, const ImVec2& origin, const ImVec2& size,
		const CanvasViewportState& state, float baseGridStep = 32.0f, int majorInterval = 4);

	// Shared marquee / box-select rectangle overlay.
	void DrawMarqueeOverlay(ImDrawList* drawList, const MarqueeSelectionState& state);

	// Unified Ctrl+F node search popup wrapper shared by Material/Animator/AI graph editors.
	bool DrawSharedFindNodePopup(const char* popupId, bool& openRequested, char* searchBuffer, std::size_t searchBufferSize,
		std::span<const FindNodeEntry> entries, ax::NodeEditor::NodeId* outSelectedNodeId = nullptr);
#endif
}
