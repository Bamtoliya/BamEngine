#include "InputManager.h"
#include <SDL3/SDL.h>
#include <iostream>
#include "InputActionSettings.h"

int main()
{
    using namespace Engine;
    if (!SDL_Init(SDL_INIT_EVENTS) || !InputManager::Create()) return 1;
    struct Scope { ~Scope() { InputManager::Destroy(); SDL_Quit(); } } scope;
    auto& input = InputManager::Get();
    input.Update(0.016f);
    if (input.IsKeyButtonPressed(EKeyCode::A) || input.IsMouseButtonPressed(EMouseButton::X2)) return 2;

    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.scancode = SDL_SCANCODE_Z;
    input.ProcessEvent(event);
    event.type = SDL_EVENT_KEY_UP;
    input.ProcessEvent(event);
    input.Update(0.016f);
    if (!input.IsKeyButtonDown(EKeyCode::Z) || !input.IsKeyButtonUp("Z")) return 3;
    input.Update(0.016f);
    if (input.IsKeyButtonDown(EKeyCode::Z) || input.IsKeyButtonUp(EKeyCode::Z)) return 4;

    event = {};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.scancode = SDL_SCANCODE_Z;
    event.key.repeat = true;
    input.ProcessEvent(event);
    input.Update(0.016f);
    if (input.IsKeyButtonDown(EKeyCode::Z)) return 5;

    for (uint8 button = SDL_BUTTON_LEFT; button <= SDL_BUTTON_X2; ++button)
    {
        event = {};
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.button = button;
        input.ProcessEvent(event);
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        input.ProcessEvent(event);
        input.Update(0.016f);
        constexpr EMouseButton buttons[]{ EMouseButton::Left, EMouseButton::Middle, EMouseButton::Right,
            EMouseButton::X1, EMouseButton::X2 };
        const auto mapped = buttons[button - SDL_BUTTON_LEFT];
        if (!input.IsMouseButtonDown(mapped) || !input.IsMouseButtonUp(mapped)) return 6;
        input.Update(0.016f);
        if (input.IsMouseButtonDown(mapped) || input.IsMouseButtonUp(mapped)) return 7;
    }

    event = {};
    event.type = SDL_EVENT_MOUSE_WHEEL;
    event.wheel.x = -0.5f;
    event.wheel.y = 1.25f;
    input.ProcessEvent(event);
    input.ProcessEvent(event);
    input.Update(0.016f);
    if (input.GetMouseScrollDelta() != vec2(-1.0f, 2.5f)) return 8;
    input.Update(0.016f);
    if (input.GetMouseScrollDelta() != vec2(0.0f)) return 9;
    if (input.IsMouseButtonDown(EMouseButton::Count) || input.IsMouseButtonDragging(EMouseButton::Count) ||
        input.IsKeyButtonPressed(static_cast<EKeyCode>(SDL_SCANCODE_COUNT))) return 10;

    InputActionSettings settings;
    settings.Maps.push_back({
        "Gameplay",
        { { "Jump", "Button" }, { "ModifiedJump", "Button" } },
        { { "Jump", "J" }, { "Jump", "K" }, { "Jump", "Mouse:Right" }, { "ModifiedJump", "Ctrl+J" } }
        });

    if (!input.SetInputActionSettings(settings)) return 11;
    input.EvaluateActionMap("Gameplay", true);

    auto invalidSettings = settings;
    invalidSettings.Maps.front().Bindings.push_back({ "MissingAction", "L" });
    if (input.SetInputActionSettings(invalidSettings)) return 12;

    const auto tapKey = [&input](SDL_Scancode scancode, SDL_Keymod modifiers = SDL_KMOD_NONE)
        {
            SDL_Event keyEvent{};
            keyEvent.type = SDL_EVENT_KEY_DOWN;
            keyEvent.key.scancode = scancode;
            keyEvent.key.mod = modifiers;
            input.ProcessEvent(keyEvent);

            keyEvent.type = SDL_EVENT_KEY_UP;
            input.ProcessEvent(keyEvent);
            input.Update(0.016f);
        };

    tapKey(SDL_SCANCODE_J);
    input.EvaluateActionMap("Gameplay", true);
    if (!input.WasActionPressed("Gameplay", "Jump") ||
        input.WasActionPressed("Gameplay", "ModifiedJump")) return 13;

    tapKey(SDL_SCANCODE_K);
    input.EvaluateActionMap("Gameplay", true);
    if (!input.WasActionPressed("Gameplay", "Jump")) return 14;

    tapKey(SDL_SCANCODE_J, SDL_KMOD_LCTRL);
    input.EvaluateActionMap("Gameplay", true);
    if (input.WasActionPressed("Gameplay", "Jump") ||
        !input.WasActionPressed("Gameplay", "ModifiedJump")) return 15;

    tapKey(SDL_SCANCODE_J);
    input.EvaluateActionMap("Gameplay", false);
    if (input.WasActionPressed("Gameplay", "Jump") ||
        input.IsActionHeld("Gameplay", "Jump")) return 16;

    input.Update(0.016f);
    input.EvaluateActionMap("Gameplay", true);

    SDL_Event mouseTap{};
    mouseTap.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    mouseTap.button.button = SDL_BUTTON_RIGHT;
    input.ProcessEvent(mouseTap);

    mouseTap.type = SDL_EVENT_MOUSE_BUTTON_UP;
    input.ProcessEvent(mouseTap);
    input.Update(0.016f);

    input.EvaluateActionMap("Gameplay", true);
    if (!input.WasActionPressed("Gameplay", "Jump") ||
        input.IsActionHeld("Gameplay", "Jump")) return 17;

    constexpr uint32 leftMouseOnly = uint32{ 1 } << static_cast<uint32>(EMouseButton::Left);

    mouseTap.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    input.ProcessEvent(mouseTap);
    mouseTap.type = SDL_EVENT_MOUSE_BUTTON_UP;
    input.ProcessEvent(mouseTap);
    input.Update(0.016f);

    input.EvaluateActionMap("Gameplay", true, { .AllowedButtons = leftMouseOnly });
    if (input.WasActionPressed("Gameplay", "Jump") ||
        input.IsActionHeld("Gameplay", "Jump")) return 18;

    tapKey(SDL_SCANCODE_J);
    input.EvaluateActionMap("Gameplay", true, { .AllowedButtons = leftMouseOnly });
    if (!input.WasActionPressed("Gameplay", "Jump")) return 19;

    if (!input.WasActionReleased("Gameplay", "Jump")) return 20;

    input.Update(0.016f);
    input.EvaluateActionMap("Gameplay", true);
    if (input.WasActionReleased("Gameplay", "Jump")) return 21;

    tapKey(SDL_SCANCODE_J);
    input.EvaluateActionMap("Gameplay", false);
    if (input.WasActionReleased("Gameplay", "Jump")) return 22;

    input.EvaluateActionMap("Gameplay", true);
    mouseTap.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    input.ProcessEvent(mouseTap);
    input.Update(0.016f);
    input.EvaluateActionMap("Gameplay", true);
    if (input.GetActionMouseButtonDown("Gameplay", "Jump") != EMouseButton::Right ||
        input.GetActionMouseButtonHeld("Gameplay", "Jump") != EMouseButton::Right) return 23;

    input.Update(0.016f);
    input.EvaluateActionMap("Gameplay", true);
    if (input.GetActionMouseButtonDown("Gameplay", "Jump") ||
        input.GetActionMouseButtonHeld("Gameplay", "Jump") != EMouseButton::Right) return 24;

    input.EvaluateActionMap("Gameplay", true, { .AllowedButtons = leftMouseOnly });
    input.Update(0.016f);
    input.EvaluateActionMap("Gameplay", true);
    if (input.GetActionMouseButtonHeld("Gameplay", "Jump")) return 25;

    mouseTap.type = SDL_EVENT_MOUSE_BUTTON_UP;
    input.ProcessEvent(mouseTap);
    input.Update(0.016f);
    input.EvaluateActionMap("Gameplay", true);
    if (input.GetActionMouseButtonHeld("Gameplay", "Jump")) return 26;

    input.EvaluateActionMap("Gameplay", false);
    mouseTap.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    input.ProcessEvent(mouseTap);
    input.Update(0.016f);
    input.EvaluateActionMap("Gameplay", true);
    if (input.GetActionMouseButtonHeld("Gameplay", "Jump") != EMouseButton::Right) return 27;

    // 가상 입력: 창·장치 없이 SDL을 읽지 않고 눌림·마우스 이동량·상대 마우스 캡처를 지정한다.
    input.EvaluateActionMap("Gameplay", false);
    input.SetVirtualInputEnabled(true);
    if (!input.IsVirtualInputEnabled()) return 28;
    input.Update(0.016f);
    if (input.IsKeyButtonPressed(EKeyCode::W) || input.IsMouseButtonPressed(EMouseButton::Left)) return 29;

    input.SetVirtualKey(EKeyCode::W, true);
    input.SetVirtualMouseButton(EMouseButton::Left, true);
    input.AddVirtualMouseDelta(vec2(3.0f, -2.0f));
    input.AddVirtualMouseDelta(vec2(1.0f, 0.5f));
    input.AddVirtualMouseScroll(vec2(0.0f, 1.0f));
    input.Update(0.016f);
    if (!input.IsKeyButtonDown(EKeyCode::W) || !input.IsKeyButtonPressed(EKeyCode::W) || input.IsKeyButtonUp(EKeyCode::W)) return 30;
    if (!input.IsMouseButtonDown(EMouseButton::Left) || !input.IsMouseButtonPressed(EMouseButton::Left)) return 31;
    if (input.GetMouseDelta() != vec2(4.0f, -1.5f) || input.GetMouseScrollDelta() != vec2(0.0f, 1.0f)) return 32;

    input.Update(0.016f);
    if (input.IsKeyButtonDown(EKeyCode::W) || !input.IsKeyButtonPressed(EKeyCode::W)) return 33;
    if (input.GetMouseDelta() != vec2(0.0f) || input.GetMouseScrollDelta() != vec2(0.0f)) return 34;

    input.SetVirtualKey(EKeyCode::W, false);
    input.Update(0.016f);
    if (!input.IsKeyButtonUp(EKeyCode::W) || input.IsKeyButtonPressed(EKeyCode::W)) return 35;

    // 실제 장치 이벤트는 가상 입력 상태를 바꾸지 않는다.
    event = {};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.scancode = SDL_SCANCODE_A;
    input.ProcessEvent(event);
    input.Update(0.016f);
    if (input.IsKeyButtonDown(EKeyCode::A) || input.IsKeyButtonPressed(EKeyCode::A)) return 36;

    // 상대 마우스 캡처는 창 없이 문맥만 기록하고, 실제 캡처와 같은 규칙을 따른다.
    if (input.SetRelativeMouseCapture(EMouseCaptureContext::Gameplay, true)) return 37;
    input.SetVirtualGameplayInput(true);
    if (!input.IsGameplayInputEnabled() || !input.SetRelativeMouseCapture(EMouseCaptureContext::Gameplay, true) ||
        !input.HasRelativeMouseCapture(EMouseCaptureContext::Gameplay)) return 38;
    if (input.HasRelativeMouseCapture(EMouseCaptureContext::Editor) || input.SetRelativeMouseCapture(EMouseCaptureContext::Editor, true)) return 39;
    input.SetVirtualGameplayInput(false);
    if (input.HasRelativeMouseCapture(EMouseCaptureContext::Gameplay)) return 40;

    // 끄면 눌린 상태가 남지 않는다.
    input.SetVirtualKey(EKeyCode::D, true);
    input.Update(0.016f);
    if (!input.IsKeyButtonPressed(EKeyCode::D)) return 41;
    input.SetVirtualInputEnabled(false);
    if (input.IsVirtualInputEnabled() || input.IsKeyButtonPressed(EKeyCode::D)) return 42;

    std::cout << "Virtual input (keys, mouse buttons, delta, scroll, relative capture, device isolation) checks passed.\n";

    std::cout << "Input action validation, multiple bindings, chord priority and disabled map checks passed.\n";

    std::cout << "Input frame edges, short taps, repeat filtering, all mouse buttons and wheel checks passed.\n";
    return 0;
}
