#pragma once

#include "Base.h"
#include "InputActionSettings.h"
#include "InputMap.h"
#include "KeyChord.h"
#include <SDL3/SDL_events.h>
#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <utility>

#define KEY_DOWN(key) ::Engine::InputManager::Get().IsKeyButtonDown(key)
#define KEY_UP(key) ::Engine::InputManager::Get().IsKeyButtonUp(key)
#define KEY_PRESSED(key) ::Engine::InputManager::Get().IsKeyButtonPressed(key)

#define MOUSE_BUTTON_DOWN(button) ::Engine::InputManager::Get().IsMouseButtonDown(button)
#define MOUSE_BUTTON_UP(button) ::Engine::InputManager::Get().IsMouseButtonUp(button)
#define MOUSE_BUTTON_PRESSED(button) ::Engine::InputManager::Get().IsMouseButtonPressed(button)

#define MOUSE_BUTTON_DOUBLE_CLICK(button) ::Engine::InputManager::Get().IsMouseButtonDoubleClicked(button)
#define MOUSE_BUTTON_DRAGGING(button) ::Engine::InputManager::Get().IsMouseButtonDragging(button)

#define MOUSE_POSITION ::Engine::InputManager::Get().GetMousePosition()

#define MOUSE_SCROLL ::Engine::InputManager::Get().GetMouseScrollDelta()

struct MouseStateData
{
	Engine::f32 LastDownTime = -1.0f;
	Engine::vec2 DownPosition = Engine::vec2(0.f);
	bool IsDragging = false;
	Engine::f32 MaxDragDistance = 0.0f;
};

BEGIN(Engine)
struct InputActionSettings;

struct InputActionMapMouseInput
{
	uint32 AllowedButtons = ~uint32{ 0 };
	f32 ScrollDeltaY = 0.0f;
	vec2 MotionDelta = vec2(0.0f);
};

enum class EMouseCaptureContext
{
	Editor,
	Gameplay
};

class ENGINE_API InputManager : public Base
{
	NO_COPY(InputManager)
private:
	friend class Runtime;
	static InputManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(InputManager* instance) noexcept;
	static void UnbindActiveInstance(InputManager* instance) noexcept;
public:
	static InputManager* Create(void* arg = nullptr);
	static InputManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
#pragma region Constructor&Destructor
	private:
	InputManager() {}
	virtual ~InputManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region Loop
public:
	void Update(f32 dt);
#pragma endregion

#pragma region Keyboard
public:	
	bool IsKeyButtonDown(EKeyCode key);
	bool IsKeyButtonUp(EKeyCode key);
	bool IsKeyButtonPressed(EKeyCode key);
	bool IsKeyButtonRepeated(EKeyCode key) const;
public:
	bool IsKeyButtonDown(const string& key);
	bool IsKeyButtonUp(const string& key);
	bool IsKeyButtonPressed(const string& key);
	bool IsKeyButtonRepeated(const string& key) const;
	bool IsCtrlPressed() { return IsKeyButtonPressed(EKeyCode::LCtrl) || IsKeyButtonPressed(EKeyCode::RCtrl); }
	bool IsShiftPressed() { return IsKeyButtonPressed(EKeyCode::LShift) || IsKeyButtonPressed(EKeyCode::RShift); }
	bool IsAltPressed() { return IsKeyButtonPressed(EKeyCode::LAlt) || IsKeyButtonPressed(EKeyCode::RAlt); }
#pragma endregion

#pragma region Mouse
public:
	struct MouseWheelSample
	{
		vec2 ScreenPosition;
		f32 DeltaY;
	};

	const std::vector<MouseWheelSample>& GetMouseWheelSamples() const { return m_MouseWheelSamples; }
public:
	bool IsMouseButtonDown(EMouseButton button);
	bool IsMouseButtonUp(EMouseButton button);	
	bool IsMouseButtonPressed(EMouseButton button);

	bool IsMouseButtonDoubleClicked(EMouseButton button);
	bool IsMouseButtonDragging(EMouseButton button, f32 threshold = 3.0f);
public:
	bool IsMouseButtonDown(const string& key);
	bool IsMouseButtonUp(const string& key);
	bool IsMouseButtonPressed(const string& key);

	bool IsMouseButtonDoubleClicked(const string& key);
	bool IsMouseButtonDragging(const string& key);
public:
	// Window-local coordinates for runtime viewports; desktop coordinates for detached editor panels.
	vec2 GetMousePosition() const { return m_MousePosition; }
	vec2 GetScreenMousePosition() const { return m_ScreenMousePosition; }
	vec2 GetPointerScreenPosition() const { return m_MouseMotionScreenPosition.value_or(m_ScreenMousePosition); }
	vec2 GetMouseDelta() const { return m_MouseDelta; }
	// The active context owns capture until it releases it or loses focus.
	bool SetRelativeMouseCapture(EMouseCaptureContext context, bool enabled);
	bool HasRelativeMouseCapture(EMouseCaptureContext context) const;
	bool IsGameplayInputEnabled() const { return m_GameplayInputEnabled; }
	vec2 GetMouseScrollDelta() const { return m_MouseScrollDelta; }
	f32 GetMouseScrollDeltaX() const { return m_MouseScrollDelta.x; }
	f32 GetMouseScrollDeltaY() const { return m_MouseScrollDelta.y; }
public:
	vec2 GetLogicalMousePosition() const
	{
		if (m_ViewportRect.z > 0.0f && m_ViewportRect.w > 0.0f &&
			m_TargetResolution.x > 0.0f && m_TargetResolution.y > 0.0f)
		{
			f32 u = (m_MousePosition.x - m_ViewportRect.x) / m_ViewportRect.z;
			f32 v = (m_MousePosition.y - m_ViewportRect.y) / m_ViewportRect.w;
			return vec2(u * m_TargetResolution.x, v * m_TargetResolution.y);
		}
		return m_MousePosition;
	}
	void SetViewportRect(const vec4& viewportRect) { m_ViewportRect = viewportRect; }
	vec4 GetViewportRect() const { return m_ViewportRect; }
	void SetTargetResolution(const vec2& targetResolution) { m_TargetResolution = targetResolution; }
	vec2 GetTargetResolution() const { return m_TargetResolution; }
public:
	void ProcessEvent(const SDL_Event& event);
#pragma endregion

#pragma region Virtual Input
public:
	// 창·장치 없이 입력을 직접 지정한다(강화학습, 입력 재생, 자동 시험용). 기본은 꺼짐이다.
	// 켜면 Update()가 SDL 키보드·마우스·게임패드를 읽지 않고 아래 값만 쓴다. 눌림·뗌 판정은 Update() 호출 사이의 변화로 계산한다.
	// 게임플레이 입력 활성(EvaluateActionMap("Gameplay", ...) 또는 SetVirtualGameplayInput)과 상대 마우스 캡처는 호출자가 켠다.
	void SetVirtualInputEnabled(bool enabled);
	bool IsVirtualInputEnabled() const { return m_VirtualInputEnabled; }
	void SetVirtualKey(EKeyCode key, bool pressed);
	void SetVirtualMouseButton(EMouseButton button, bool pressed);
	// 다음 Update() 한 번에 적용되는 마우스 이동량·휠 값이다. 여러 번 호출하면 더해진다.
	void AddVirtualMouseDelta(const vec2& delta) { m_VirtualMouseDelta += delta; }
	void AddVirtualMouseScroll(const vec2& delta) { m_VirtualMouseScroll += delta; }
	void SetVirtualGameplayInput(bool enabled);
	// 눌린 키·버튼, 쌓인 이동량·휠 값을 모두 비운다.
	void ClearVirtualInput();
private:
	void UpdateVirtual(f32 dt);
#pragma endregion

#pragma region Input Actions
public:
	bool SetInputActionSettings(const InputActionSettings& settings);
	bool RebindAction(std::string_view mapId, std::string_view actionId, std::string_view newBindingKey);
	bool RebindAction(std::string_view mapId, std::string_view actionId, std::size_t bindingIndex, std::string_view newBindingKey);
	bool ResetActionBindingsToDefault(std::string_view mapId, std::string_view actionId);
	void ResetAllBindingsToDefault();
	bool SaveBindingsToFile(const std::filesystem::path& filePath) const;
	bool LoadBindingsFromFile(const std::filesystem::path& filePath);
	std::vector<std::string> GetActionBindings(std::string_view mapId, std::string_view actionId) const;
	const InputActionSettings& GetCurrentInputActionSettings() const { return m_CurrentActionSettings; }
	const InputActionSettings& GetDefaultInputActionSettings() const { return m_DefaultActionSettings; }
	std::optional<vec2> GetMouseButtonDownScreenPosition(EMouseButton button) const;
	std::optional<vec2> GetMouseButtonDownPosition(EMouseButton button) const;
	void EvaluateActionMap(std::string_view mapId, bool enabled, const InputActionMapMouseInput& mouse = {});
	vec2 GetActionMapMouseDelta(std::string_view mapId) const;
	// 액션 맵이 켜져 있을 때 연결된 게임패드 중 가장 크게 기울인 스틱 값(데드존 적용, 위쪽이 -y)을 돌려준다. 꺼져 있으면 0.
	vec2 GetActionMapGamepadStick(std::string_view mapId, bool rightStick) const;
	f32 GetActionMapMouseScrollDeltaY(std::string_view mapId) const;
	bool WasActionPressed(std::string_view mapId, std::string_view actionId) const;
	std::optional<EMouseButton> GetActionMouseButtonDown(std::string_view mapId, std::string_view actionId) const;
	std::optional<EMouseButton> GetActionMouseButtonHeld(std::string_view mapId, std::string_view actionId) const;
	bool WasActionReleased(std::string_view mapId, std::string_view actionId) const;
	bool WasActionPressedInFixedUpdate(std::string_view mapId, std::string_view actionId) const;
	bool WasActionReleasedInFixedUpdate(std::string_view mapId, std::string_view actionId) const;
	void ConsumeFixedStepActions();
	bool IsActionHeld(std::string_view mapId, std::string_view actionId) const;
	bool HasKeyboardFocus() const;
	static bool ValidateInputActionSettings(const InputActionSettings& settings);
#pragma endregion

#pragma region Gamepad
public:
	static constexpr uint32 MaxGamepads = 4;

	bool IsGamepadConnected(uint32 gamepadIndex = 0) const;
	uint32 GetConnectedGamepadCount() const;

	bool IsGamepadButtonDown(EGamepadButton button, uint32 gamepadIndex = 0) const;
	bool IsGamepadButtonUp(EGamepadButton button, uint32 gamepadIndex = 0) const;
	bool IsGamepadButtonPressed(EGamepadButton button, uint32 gamepadIndex = 0) const;

	vec2 GetGamepadLeftStick(uint32 gamepadIndex = 0) const;
	vec2 GetGamepadRightStick(uint32 gamepadIndex = 0) const;
	f32 GetGamepadLeftTrigger(uint32 gamepadIndex = 0) const;
	f32 GetGamepadRightTrigger(uint32 gamepadIndex = 0) const;

	void SetGamepadDeadzone(f32 stickDeadzone, f32 triggerDeadzone = 0.05f);
	f32 GetGamepadStickDeadzone() const { return m_GamepadStickDeadzone; }
	f32 GetGamepadTriggerDeadzone() const { return m_GamepadTriggerDeadzone; }

	bool SetGamepadRumble(f32 lowFreq, f32 highFreq, uint32 durationMs, uint32 gamepadIndex = 0);
#pragma endregion

#pragma region KeyChord
public:
	uint8 GetKeyDownModifiers(EKeyCode key);
private:
	uint8 GetKeyboardModifiers();
#pragma endregion


#pragma region Member Variables
private:
	std::array<uint8, SDL_SCANCODE_COUNT> m_CurrentKeyStates{}, m_PreviousKeyStates{};
	std::array<bool, SDL_SCANCODE_COUNT> m_KeyDownEvents{}, m_KeyUpEvents{}, m_KeyRepeatEvents{};
	std::array<bool, SDL_SCANCODE_COUNT> m_PendingKeyDown{}, m_PendingKeyUp{}, m_PendingKeyRepeat{};
	std::array<uint8, SDL_SCANCODE_COUNT> m_KeyDownModifiers{}, m_PendingKeyDownModifiers{};

	std::array<uint8, static_cast<uint32>(EMouseButton::Count)> m_CurrentMouseButtonStates{};
	std::array<uint8, static_cast<uint32>(EMouseButton::Count)> m_PreviousMouseButtonStates{};
	std::array<bool, static_cast<uint32>(EMouseButton::Count)> m_MouseDownEvents{}, m_MouseUpEvents{};
	std::array<bool, static_cast<uint32>(EMouseButton::Count)> m_PendingMouseDown{}, m_PendingMouseUp{};
	std::vector<MouseWheelSample> m_MouseWheelSamples, m_PendingMouseWheelSamples;
	std::array<std::optional<vec2>, static_cast<std::size_t>(EMouseButton::Count)> m_MouseDownScreenPositions{};
	std::array<vec2, static_cast<std::size_t>(EMouseButton::Count)> m_MouseDownPositions{};
	std::optional<vec2> m_PendingMouseMotionScreenPosition;
	std::optional<vec2> m_MouseMotionScreenPosition;


	vec2 m_MousePosition = vec2(0.f);
	vec2 m_ScreenMousePosition = vec2(0.f);
	vec2 m_MouseDelta = vec2(0.f);
	std::optional<EMouseCaptureContext> m_MouseCaptureContext;
	uint32 m_MouseCaptureWindowId = 0;
	vec2 m_MouseCaptureStartPosition = vec2(0.f);
	bool m_GameplayInputEnabled = false;

	bool m_VirtualInputEnabled = false;
	std::array<uint8, SDL_SCANCODE_COUNT> m_VirtualKeyStates{};
	std::array<uint8, static_cast<uint32>(EMouseButton::Count)> m_VirtualMouseButtonStates{};
	vec2 m_VirtualMouseDelta = vec2(0.f);
	vec2 m_VirtualMouseScroll = vec2(0.f);
	std::optional<EMouseCaptureContext> m_VirtualCaptureContext;

	vec2 m_AccmulatedMouseScrollDelta = vec2(0.f);
	vec2 m_MouseScrollDelta = vec2(0.f);

	f32 m_CurrentTime = 0.0f;
	f32 m_DoubleClickThreshold = 0.3f;
	f32 m_DragThreshold = 3.0f;

	vec4 m_ViewportRect = vec4(0.f); // 뷰포트 영역 (x, y, width, height)
	vec2 m_TargetResolution = vec2(1920.f, 1080.f); // 타겟 해상도 (논리적 좌표계 기준)

	std::array<MouseStateData, static_cast<uint32>(EMouseButton::Count)> m_MouseButtonStatesData = {};
	std::array<bool, static_cast<uint32>(EMouseButton::Count)> m_CurrentDoubleClicks = {false,};
private:// Input Action Maps
	struct ButtonActionState
	{
		std::vector<KeyChord> Chords;
		std::vector<EMouseButton> MouseButtons;
		std::vector<EGamepadButton> GamepadButtons;
		std::optional<EMouseButton> HeldMouseButton;
		bool Held = false;
		bool Pressed = false;
		bool Released = false;
		bool FixedPressed = false;
		bool FixedReleased = false;
	};

	struct ActionMapState
	{
		std::map<std::string, ButtonActionState, std::less<>> Actions;
		std::set<std::pair<EKeyCode, uint8>> ModifiedChords;
		bool Enabled = false;
		InputActionMapMouseInput MouseInput;
	};

	using ActionMaps = std::map<std::string, ActionMapState, std::less<>>;
	static std::optional<ActionMaps> BuildActionMaps(const InputActionSettings& settings);
	bool ApplyActionSettingsPreservingRuntimeState(InputActionSettings settings);
	ActionMaps m_ActionMaps;
	InputActionSettings m_DefaultActionSettings;
	InputActionSettings m_CurrentActionSettings;

private:// Gamepad
	struct GamepadState
	{
		SDL_Gamepad* Handle = nullptr;
		SDL_JoystickID InstanceId = 0;
		bool Connected = false;
		std::array<uint8, static_cast<std::size_t>(EGamepadButton::Count)> CurrentButtons{};
		std::array<uint8, static_cast<std::size_t>(EGamepadButton::Count)> PreviousButtons{};
		std::array<bool, static_cast<std::size_t>(EGamepadButton::Count)> DownEvents{};
		std::array<bool, static_cast<std::size_t>(EGamepadButton::Count)> UpEvents{};
		std::array<bool, static_cast<std::size_t>(EGamepadButton::Count)> PendingDown{};
		std::array<bool, static_cast<std::size_t>(EGamepadButton::Count)> PendingUp{};
		vec2 RawLeftStick = vec2(0.0f);
		vec2 RawRightStick = vec2(0.0f);
		vec2 LeftStick = vec2(0.0f);
		vec2 RightStick = vec2(0.0f);
		f32 RawLeftTrigger = 0.0f;
		f32 RawRightTrigger = 0.0f;
		f32 LeftTrigger = 0.0f;
		f32 RightTrigger = 0.0f;
	};

	int32 FindGamepadSlot(SDL_JoystickID instanceId) const;
	void OpenGamepadById(SDL_JoystickID instanceId);
	void CloseGamepadSlot(uint32 slotIndex);
	void UpdateGamepads();

	std::array<GamepadState, MaxGamepads> m_Gamepads{};
	f32 m_GamepadStickDeadzone = 0.15f;
	f32 m_GamepadTriggerDeadzone = 0.05f;
	bool m_GamepadSubsystemInitialized = false;
#pragma endregion
};
END
