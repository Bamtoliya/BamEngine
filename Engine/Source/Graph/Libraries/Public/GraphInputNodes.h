#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "GraphGameplayApi.h"
#include "Logger.h"
#include "InputManager.h"
#include <array>
#include <cstdint>
#include <limits>
#include <string>

namespace Engine::GraphGameplay
{
	// ── 디버그 출력 노드 (Debug) ──
	FUNCTION(GRAPH_CALLABLE("Debug.PrintFloat"), DISPLAY_NAME("NODE_DEBUG_PRINT_FLOAT"), CATEGORY("CATEGORY_DEBUG"),
		GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
		inline void PrintFloat(float value)
	{
		BAM_LOG(Info, "Engine", "BlueprintLog", "Float: {}", value);
	}

	FUNCTION(GRAPH_CALLABLE("Debug.PrintInt"), DISPLAY_NAME("NODE_DEBUG_PRINT_INT"), CATEGORY("CATEGORY_DEBUG"),
		GRAPH_PIN_DEFAULT("value", 0), GRAPH_PIN_NAME("value", "PIN_VALUE"))
		inline void PrintInt(std::int64_t value)
	{
		BAM_LOG(Info, "Engine", "BlueprintLog", "Int: {}", value);
	}

	FUNCTION(GRAPH_CALLABLE("Debug.PrintVector"), DISPLAY_NAME("NODE_DEBUG_PRINT_VECTOR"), CATEGORY("CATEGORY_DEBUG"),
		GRAPH_PIN_NAME("value", "PIN_VALUE"))
		inline void PrintVector(std::array<float, 3> value)
	{
		BAM_LOG(Info, "Engine", "BlueprintLog", "Vector: ({}, {}, {})", value[0], value[1], value[2]);
	}

	// ── 시간 노드 (Time) ──
	FUNCTION(GRAPH_PURE("Time.GetDeltaSeconds"), DISPLAY_NAME("NODE_TIME_GET_DELTA_SECONDS"), CATEGORY("CATEGORY_TIME"))
		inline float GetDeltaSeconds()
	{
		return GraphSystem::GetCurrentDeltaTime();
	}

	// ── 입력 노드 (Input) ──
	FUNCTION(GRAPH_PURE("Input.GetAxisHorizontal"), DISPLAY_NAME("NODE_INPUT_GET_AXIS_HORIZONTAL"),
		CATEGORY("CATEGORY_INPUT"))
		inline float GetAxisHorizontal()
	{
		auto& input = InputManager::Get();
		float axis = 0.0f;
		if (input.IsKeyButtonPressed(EKeyCode::D) || input.IsKeyButtonPressed(EKeyCode::Right)) axis += 1.0f;
		if (input.IsKeyButtonPressed(EKeyCode::A) || input.IsKeyButtonPressed(EKeyCode::Left)) axis -= 1.0f;
		return axis;
	}

	FUNCTION(GRAPH_PURE("Input.GetAxisVertical"), DISPLAY_NAME("NODE_INPUT_GET_AXIS_VERTICAL"), CATEGORY("CATEGORY_INPUT"))
		inline float GetAxisVertical()
	{
		auto& input = InputManager::Get();
		float axis = 0.0f;
		if (input.IsKeyButtonPressed(EKeyCode::W) || input.IsKeyButtonPressed(EKeyCode::Up)) axis += 1.0f;
		if (input.IsKeyButtonPressed(EKeyCode::S) || input.IsKeyButtonPressed(EKeyCode::Down)) axis -= 1.0f;
		return axis;
	}

	FUNCTION(GRAPH_PURE("Input.IsSpacePressed"), DISPLAY_NAME("NODE_INPUT_IS_SPACE_PRESSED"), CATEGORY("CATEGORY_INPUT"))
		inline bool IsSpacePressed()
	{
		return InputManager::Get().IsKeyButtonPressed(EKeyCode::Space);
	}

	FUNCTION(GRAPH_PURE("Input.WasActionPressed"), DISPLAY_NAME("NODE_INPUT_WAS_ACTION_PRESSED"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_NAME("actionId", "PIN_INPUT_ACTION_ID"), GRAPH_PIN_DEFAULT("actionId", ""))
		inline bool WasActionPressed(std::string mapId, std::string actionId)
	{
		return InputManager::Get().WasActionPressed(mapId, actionId);
	}

	FUNCTION(GRAPH_PURE("Input.WasActionReleased"), DISPLAY_NAME("NODE_INPUT_WAS_ACTION_RELEASED"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_NAME("actionId", "PIN_INPUT_ACTION_ID"), GRAPH_PIN_DEFAULT("actionId", ""))
		inline bool WasActionReleased(std::string mapId, std::string actionId)
	{
		return InputManager::Get().WasActionReleased(mapId, actionId);
	}

	FUNCTION(GRAPH_PURE("Input.IsActionHeld"), DISPLAY_NAME("NODE_INPUT_IS_ACTION_HELD"), CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_NAME("actionId", "PIN_INPUT_ACTION_ID"), GRAPH_PIN_DEFAULT("actionId", ""))
		inline bool IsActionHeld(std::string mapId, std::string actionId)
	{
		return InputManager::Get().IsActionHeld(mapId, actionId);
	}

	FUNCTION(GRAPH_PURE("Input.GetActionAxis"), DISPLAY_NAME("NODE_INPUT_GET_ACTION_AXIS"), CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_NAME("positiveActionId", "PIN_INPUT_POSITIVE_ACTION_ID"), GRAPH_PIN_DEFAULT("positiveActionId", ""),
		GRAPH_PIN_NAME("negativeActionId", "PIN_INPUT_NEGATIVE_ACTION_ID"), GRAPH_PIN_DEFAULT("negativeActionId", ""))
		inline float GetActionAxis(std::string mapId, std::string positiveActionId, std::string negativeActionId)
	{
		const auto& input = InputManager::Get();
		const bool positiveHeld = input.IsActionHeld(mapId, positiveActionId);
		const bool negativeHeld = input.IsActionHeld(mapId, negativeActionId);
		return static_cast<float>(positiveHeld) - static_cast<float>(negativeHeld);
	}

	FUNCTION(GRAPH_PURE("Input.IsKeyPressed"), DISPLAY_NAME("NODE_INPUT_IS_KEY_PRESSED"), CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_DEFAULT("keyCode", 0), GRAPH_PIN_NAME("keyCode", "PIN_KEY_CODE"))
		inline bool IsKeyPressed(std::int64_t keyCode)
	{
		if (keyCode <= 0 || keyCode >= static_cast<std::int64_t>(EKeyCode::Count)) return false;
		return InputManager::Get().IsKeyButtonPressed(static_cast<EKeyCode>(keyCode));
	}

	// ── 게임패드 진동 노드 (Input) ──
	FUNCTION(GRAPH_CALLABLE("Input.SetGamepadRumble"), DISPLAY_NAME("NODE_INPUT_SET_GAMEPAD_RUMBLE"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_DEFAULT("lowFreq", 0.5f), GRAPH_PIN_DEFAULT("highFreq", 0.5f), GRAPH_PIN_DEFAULT("durationMs", 200),
		GRAPH_PIN_DEFAULT("gamepadIndex", 0), GRAPH_PIN_NAME("lowFreq", "PIN_LOW_FREQ"),
		GRAPH_PIN_NAME("highFreq", "PIN_HIGH_FREQ"), GRAPH_PIN_NAME("durationMs", "PIN_DURATION_MS"),
		GRAPH_PIN_NAME("gamepadIndex", "PIN_GAMEPAD_INDEX"))
	inline bool SetGamepadRumble(float lowFreq, float highFreq, std::int64_t durationMs, std::int64_t gamepadIndex)
	{
		if (durationMs < 0 || durationMs > std::numeric_limits<int32>::max() ||
			gamepadIndex < 0 || gamepadIndex > std::numeric_limits<int32>::max())
		{
			return false;
		}
		return GraphGameplayLibrary::SetGamepadRumble(
			lowFreq, highFreq, static_cast<int32>(durationMs), static_cast<int32>(gamepadIndex));
	}

	// 액션 맵이 꺼져 있으면 {0, 0}. 위쪽이 +y가 되도록 SDL의 y 부호를 뒤집는다.
	FUNCTION(GRAPH_PURE("Input.GetGamepadStick"), DISPLAY_NAME("NODE_INPUT_GET_GAMEPAD_STICK"), CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_DEFAULT("rightStick", false), GRAPH_PIN_NAME("rightStick", "PIN_RIGHT_STICK"))
		inline std::array<float, 2> GetGamepadStick(std::string mapId, bool rightStick)
	{
		const vec2 stick = InputManager::Get().GetActionMapGamepadStick(mapId, rightStick);
		return { stick.x, -stick.y };
	}

	// 트리거는 액션 맵과 무관한 원시 값(0~1)이다. 연결되지 않은 패드는 0.
	FUNCTION(GRAPH_PURE("Input.GetGamepadTrigger"), DISPLAY_NAME("NODE_INPUT_GET_GAMEPAD_TRIGGER"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_DEFAULT("rightTrigger", false), GRAPH_PIN_DEFAULT("gamepadIndex", 0),
		GRAPH_PIN_NAME("rightTrigger", "PIN_RIGHT_TRIGGER"), GRAPH_PIN_NAME("gamepadIndex", "PIN_GAMEPAD_INDEX"))
		inline float GetGamepadTrigger(bool rightTrigger, std::int64_t gamepadIndex)
	{
		if (gamepadIndex < 0 || gamepadIndex >= static_cast<std::int64_t>(InputManager::MaxGamepads)) return 0.0f;
		const auto& input = InputManager::Get();
		const auto index = static_cast<uint32>(gamepadIndex);
		return rightTrigger ? input.GetGamepadRightTrigger(index) : input.GetGamepadLeftTrigger(index);
	}

	FUNCTION(GRAPH_PURE("Input.IsGamepadConnected"), DISPLAY_NAME("NODE_INPUT_IS_GAMEPAD_CONNECTED"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_DEFAULT("gamepadIndex", 0), GRAPH_PIN_NAME("gamepadIndex", "PIN_GAMEPAD_INDEX"))
		inline bool IsGamepadConnected(std::int64_t gamepadIndex)
	{
		if (gamepadIndex < 0 || gamepadIndex >= static_cast<std::int64_t>(InputManager::MaxGamepads)) return false;
		return InputManager::Get().IsGamepadConnected(static_cast<uint32>(gamepadIndex));
	}
}
