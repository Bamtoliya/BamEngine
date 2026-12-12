#pragma once

#include "GraphAnnotations.h"
#include "GraphGameplayApi.h"
#include <array>
#include <cstdint>

namespace Engine::GraphGameplay
{
	// ── UI 트윈 & 투영 노드 (UI) ──
	FUNCTION(GRAPH_CALLABLE("UI.PunchScale"), DISPLAY_NAME("NODE_UI_PUNCH_SCALE"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("peakScale", 1.25f), GRAPH_PIN_DEFAULT("duration", 0.25f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("peakScale", "PIN_PEAK_SCALE"),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"))
	inline bool UIPunchScale(std::int64_t entityId, float peakScale, float duration)
	{
		return GraphGameplayLibrary::UIPunchScale(entityId, peakScale, duration);
	}

	FUNCTION(GRAPH_CALLABLE("UI.FadeAlpha"), DISPLAY_NAME("NODE_UI_FADE_ALPHA"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("fromAlpha", 0.0f), GRAPH_PIN_DEFAULT("toAlpha", 1.0f),
		GRAPH_PIN_DEFAULT("duration", 0.25f), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"),
		GRAPH_PIN_NAME("fromAlpha", "PIN_FROM_ALPHA"), GRAPH_PIN_NAME("toAlpha", "PIN_TO_ALPHA"),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"))
	inline bool UIFadeAlpha(std::int64_t entityId, float fromAlpha, float toAlpha, float duration)
	{
		return GraphGameplayLibrary::UIFadeAlpha(entityId, fromAlpha, toAlpha, duration);
	}

	FUNCTION(GRAPH_CALLABLE("UI.MoveOffset"), DISPLAY_NAME("NODE_UI_MOVE_OFFSET"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("duration", 0.25f), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"),
		GRAPH_PIN_NAME("fromOffset", "PIN_FROM_OFFSET"), GRAPH_PIN_NAME("toOffset", "PIN_TO_OFFSET"),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"))
	inline bool UIMoveOffset(std::int64_t entityId, std::array<float, 2> fromOffset, std::array<float, 2> toOffset, float duration)
	{
		return GraphGameplayLibrary::UIMoveOffset(
			entityId, vec2(fromOffset[0], fromOffset[1]), vec2(toOffset[0], toOffset[1]), duration);
	}

	FUNCTION(GRAPH_CALLABLE("UI.StopTweens"), DISPLAY_NAME("NODE_UI_STOP_TWEENS"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline void UIStopTweens(std::int64_t entityId)
	{
		GraphGameplayLibrary::UIStopTweens(entityId);
	}

	FUNCTION(GRAPH_PURE("UI.WorldToScreen"), DISPLAY_NAME("NODE_UI_WORLD_TO_SCREEN"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_NAME("worldPos", "PIN_WORLD_POS"), GRAPH_PIN_NAME("viewportSize", "PIN_VIEWPORT_SIZE"))
	inline std::array<float, 2> UIWorldToScreen(std::array<float, 3> worldPos, std::array<float, 2> viewportSize)
	{
		const vec2 screenPos = GraphGameplayLibrary::UIWorldToScreen(
			vec3(worldPos[0], worldPos[1], worldPos[2]),
			vec2(viewportSize[0], viewportSize[1]));
		return { screenPos.x, screenPos.y };
	}

	FUNCTION(GRAPH_PURE("UI.IsWorldPointInFront"), DISPLAY_NAME("NODE_UI_IS_WORLD_POINT_IN_FRONT"),
		CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_NAME("worldPos", "PIN_WORLD_POS"), GRAPH_PIN_NAME("viewportSize", "PIN_VIEWPORT_SIZE"))
	inline bool UIIsWorldPointInFront(std::array<float, 3> worldPos, std::array<float, 2> viewportSize)
	{
		return GraphGameplayLibrary::UIIsWorldPointInFront(
			vec3(worldPos[0], worldPos[1], worldPos[2]),
			vec2(viewportSize[0], viewportSize[1]));
	}
}
