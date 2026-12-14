#include "InputMap.h"
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_mouse.h>
#include <algorithm>
#include <cctype>
#include <unordered_map>

BEGIN(Engine)

EKeyCode SDLKeyToEngineKeyCode(SDL_Scancode sdlScancode)
{
    switch (sdlScancode)
    {
        // 알파벳
    case SDL_SCANCODE_A: return EKeyCode::A;
    case SDL_SCANCODE_B: return EKeyCode::B;
    case SDL_SCANCODE_C: return EKeyCode::C;
    case SDL_SCANCODE_D: return EKeyCode::D;
    case SDL_SCANCODE_E: return EKeyCode::E;
    case SDL_SCANCODE_F: return EKeyCode::F;
    case SDL_SCANCODE_G: return EKeyCode::G;
    case SDL_SCANCODE_H: return EKeyCode::H;
    case SDL_SCANCODE_I: return EKeyCode::I;
    case SDL_SCANCODE_J: return EKeyCode::J;
    case SDL_SCANCODE_K: return EKeyCode::K;
    case SDL_SCANCODE_L: return EKeyCode::L;
    case SDL_SCANCODE_M: return EKeyCode::M;
    case SDL_SCANCODE_N: return EKeyCode::N;
    case SDL_SCANCODE_O: return EKeyCode::O;
    case SDL_SCANCODE_P: return EKeyCode::P;
    case SDL_SCANCODE_Q: return EKeyCode::Q;
    case SDL_SCANCODE_R: return EKeyCode::R;
    case SDL_SCANCODE_S: return EKeyCode::S;
    case SDL_SCANCODE_T: return EKeyCode::T;
    case SDL_SCANCODE_U: return EKeyCode::U;
    case SDL_SCANCODE_V: return EKeyCode::V;
    case SDL_SCANCODE_W: return EKeyCode::W;
    case SDL_SCANCODE_X: return EKeyCode::X;
    case SDL_SCANCODE_Y: return EKeyCode::Y;
    case SDL_SCANCODE_Z: return EKeyCode::Z;

        // 숫자 (상단 숫자키)
    case SDL_SCANCODE_0: return EKeyCode::Num0;
    case SDL_SCANCODE_1: return EKeyCode::Num1;
    case SDL_SCANCODE_2: return EKeyCode::Num2;
    case SDL_SCANCODE_3: return EKeyCode::Num3;
    case SDL_SCANCODE_4: return EKeyCode::Num4;
    case SDL_SCANCODE_5: return EKeyCode::Num5;
    case SDL_SCANCODE_6: return EKeyCode::Num6;
    case SDL_SCANCODE_7: return EKeyCode::Num7;
    case SDL_SCANCODE_8: return EKeyCode::Num8;
    case SDL_SCANCODE_9: return EKeyCode::Num9;

        // 넘패드
    case SDL_SCANCODE_KP_0: return EKeyCode::Numpad0;
    case SDL_SCANCODE_KP_1: return EKeyCode::Numpad1;
    case SDL_SCANCODE_KP_2: return EKeyCode::Numpad2;
    case SDL_SCANCODE_KP_3: return EKeyCode::Numpad3;
    case SDL_SCANCODE_KP_4: return EKeyCode::Numpad4;
    case SDL_SCANCODE_KP_5: return EKeyCode::Numpad5;
    case SDL_SCANCODE_KP_6: return EKeyCode::Numpad6;
    case SDL_SCANCODE_KP_7: return EKeyCode::Numpad7;
    case SDL_SCANCODE_KP_8: return EKeyCode::Numpad8;
    case SDL_SCANCODE_KP_9: return EKeyCode::Numpad9;
    case SDL_SCANCODE_KP_PLUS: return EKeyCode::NumpadAdd;
    case SDL_SCANCODE_KP_MINUS: return EKeyCode::NumpadSubtract;
    case SDL_SCANCODE_KP_MULTIPLY: return EKeyCode::NumpadMultiply;
    case SDL_SCANCODE_KP_DIVIDE: return EKeyCode::NumpadDivide;
    case SDL_SCANCODE_KP_ENTER: return EKeyCode::NumpadEnter;

        // 기능키
    case SDL_SCANCODE_F1: return EKeyCode::F1;
    case SDL_SCANCODE_F2: return EKeyCode::F2;
    case SDL_SCANCODE_F3: return EKeyCode::F3;
    case SDL_SCANCODE_F4: return EKeyCode::F4;
    case SDL_SCANCODE_F5: return EKeyCode::F5;
    case SDL_SCANCODE_F6: return EKeyCode::F6;
    case SDL_SCANCODE_F7: return EKeyCode::F7;
    case SDL_SCANCODE_F8: return EKeyCode::F8;
    case SDL_SCANCODE_F9: return EKeyCode::F9;
    case SDL_SCANCODE_F10: return EKeyCode::F10;
    case SDL_SCANCODE_F11: return EKeyCode::F11;
    case SDL_SCANCODE_F12: return EKeyCode::F12;

        // 특수키
    case SDL_SCANCODE_ESCAPE: return EKeyCode::Escape;
    case SDL_SCANCODE_RETURN: return EKeyCode::Enter;
    case SDL_SCANCODE_SPACE: return EKeyCode::Space;
    case SDL_SCANCODE_BACKSPACE: return EKeyCode::Backspace;
    case SDL_SCANCODE_TAB: return EKeyCode::Tab;
    case SDL_SCANCODE_CAPSLOCK: return EKeyCode::CapsLock;

        // 방향키
    case SDL_SCANCODE_UP: return EKeyCode::Up;
    case SDL_SCANCODE_DOWN: return EKeyCode::Down;
    case SDL_SCANCODE_LEFT: return EKeyCode::Left;
    case SDL_SCANCODE_RIGHT: return EKeyCode::Right;

        // 수식키
    case SDL_SCANCODE_LSHIFT: return EKeyCode::LShift;
    case SDL_SCANCODE_RSHIFT: return EKeyCode::RShift;
    case SDL_SCANCODE_LCTRL: return EKeyCode::LCtrl;
    case SDL_SCANCODE_RCTRL: return EKeyCode::RCtrl;
    case SDL_SCANCODE_LALT: return EKeyCode::LAlt;
    case SDL_SCANCODE_RALT: return EKeyCode::RAlt;

        // 네비게이션
    case SDL_SCANCODE_INSERT: return EKeyCode::Insert;
    case SDL_SCANCODE_DELETE: return EKeyCode::Delete;
    case SDL_SCANCODE_HOME: return EKeyCode::Home;
    case SDL_SCANCODE_END: return EKeyCode::End;
    case SDL_SCANCODE_PAGEUP: return EKeyCode::PageUp;
    case SDL_SCANCODE_PAGEDOWN: return EKeyCode::PageDown;
    case SDL_SCANCODE_PRINTSCREEN: return EKeyCode::PrintScreen;

        // 기호
	case SDL_SCANCODE_EQUALS: return EKeyCode::Equals;
	case SDL_SCANCODE_MINUS: return EKeyCode::Minus;
    case SDL_SCANCODE_SEMICOLON: return EKeyCode::Semicolon;
    case SDL_SCANCODE_APOSTROPHE: return EKeyCode::Apostrophe;
    case SDL_SCANCODE_COMMA: return EKeyCode::Comma;
    case SDL_SCANCODE_PERIOD: return EKeyCode::Period;
    case SDL_SCANCODE_SLASH: return EKeyCode::Slash;
    case SDL_SCANCODE_BACKSLASH: return EKeyCode::Backslash;
    case SDL_SCANCODE_GRAVE: return EKeyCode::GraveAccent;
    case SDL_SCANCODE_LEFTBRACKET: return EKeyCode::LeftBracket;
    case SDL_SCANCODE_RIGHTBRACKET: return EKeyCode::RightBracket;

    default: return EKeyCode::Unknown;
    }
}
EKeyCode StringToEngineKeyCode(const string& keyString)
{
    static const std::unordered_map<std::string, EKeyCode> StringToKeyMap =
    {
        // 알파벳
        {"a", EKeyCode::A}, {"b", EKeyCode::B}, {"c", EKeyCode::C}, {"d", EKeyCode::D},
        {"e", EKeyCode::E}, {"f", EKeyCode::F}, {"g", EKeyCode::G}, {"h", EKeyCode::H},
        {"i", EKeyCode::I}, {"j", EKeyCode::J}, {"k", EKeyCode::K}, {"l", EKeyCode::L},
        {"m", EKeyCode::M}, {"n", EKeyCode::N}, {"o", EKeyCode::O}, {"p", EKeyCode::P},
        {"q", EKeyCode::Q}, {"r", EKeyCode::R}, {"s", EKeyCode::S}, {"t", EKeyCode::T},
        {"u", EKeyCode::U}, {"v", EKeyCode::V}, {"w", EKeyCode::W}, {"x", EKeyCode::X},
        {"y", EKeyCode::Y}, {"z", EKeyCode::Z},

        // 숫자 (이름 및 실제 char 모두 매핑)
        {"num0", EKeyCode::Num0}, {"0", EKeyCode::Num0},
        {"num1", EKeyCode::Num1}, {"1", EKeyCode::Num1},
        {"num2", EKeyCode::Num2}, {"2", EKeyCode::Num2},
        {"num3", EKeyCode::Num3}, {"3", EKeyCode::Num3},
        {"num4", EKeyCode::Num4}, {"4", EKeyCode::Num4},
        {"num5", EKeyCode::Num5}, {"5", EKeyCode::Num5},
        {"num6", EKeyCode::Num6}, {"6", EKeyCode::Num6},
        {"num7", EKeyCode::Num7}, {"7", EKeyCode::Num7},
        {"num8", EKeyCode::Num8}, {"8", EKeyCode::Num8},
        {"num9", EKeyCode::Num9}, {"9", EKeyCode::Num9},

        // 넘패드 (이름 및 편의를 위한 연산자 기호 매핑)
        {"numpad0", EKeyCode::Numpad0}, {"numpad1", EKeyCode::Numpad1}, {"numpad2", EKeyCode::Numpad2},
        {"numpad3", EKeyCode::Numpad3}, {"numpad4", EKeyCode::Numpad4}, {"numpad5", EKeyCode::Numpad5},
        {"numpad6", EKeyCode::Numpad6}, {"numpad7", EKeyCode::Numpad7}, {"numpad8", EKeyCode::Numpad8},
        {"numpad9", EKeyCode::Numpad9}, {"numpadadd", EKeyCode::NumpadAdd},
        {"numpadsubtract", EKeyCode::NumpadSubtract},
        {"numpadmultiply", EKeyCode::NumpadMultiply}, {"*", EKeyCode::NumpadMultiply},
        {"numpaddivide", EKeyCode::NumpadDivide}, {"numpadenter", EKeyCode::NumpadEnter},

        {"numpad+", EKeyCode::NumpadAdd},
        {"numpad-", EKeyCode::NumpadSubtract},
        {"numpad*", EKeyCode::NumpadMultiply},
        {"numpad/", EKeyCode::NumpadDivide},

        // 기능키
        {"f1", EKeyCode::F1}, {"f2", EKeyCode::F2}, {"f3", EKeyCode::F3}, {"f4", EKeyCode::F4},
        {"f5", EKeyCode::F5}, {"f6", EKeyCode::F6}, {"f7", EKeyCode::F7}, {"f8", EKeyCode::F8},
        {"f9", EKeyCode::F9}, {"f10", EKeyCode::F10}, {"f11", EKeyCode::F11}, {"f12", EKeyCode::F12},

        // 특수키 (이름 및 스페이스바 기호 매핑)
        {"escape", EKeyCode::Escape}, {"enter", EKeyCode::Enter},
        {"space", EKeyCode::Space}, {" ", EKeyCode::Space},
        {"backspace", EKeyCode::Backspace}, {"tab", EKeyCode::Tab}, {"capslock", EKeyCode::CapsLock},

        // 방향키
        {"up", EKeyCode::Up}, {"down", EKeyCode::Down},
        {"left", EKeyCode::Left}, {"right", EKeyCode::Right},

        // 수식키
        {"lshift", EKeyCode::LShift}, {"rshift", EKeyCode::RShift},
        {"lctrl", EKeyCode::LCtrl}, {"rctrl", EKeyCode::RCtrl},
        {"lalt", EKeyCode::LAlt}, {"ralt", EKeyCode::RAlt},

        // 네비게이션
        {"insert", EKeyCode::Insert}, {"delete", EKeyCode::Delete},
        {"home", EKeyCode::Home}, {"end", EKeyCode::End},
        {"pageup", EKeyCode::PageUp}, {"pagedown", EKeyCode::PageDown},
        {"printscreen", EKeyCode::PrintScreen},

        // 기호 (이름 및 실제 char 모두 매핑)
        {"equals", EKeyCode::Equals}, {"=", EKeyCode::Equals},
        {"minus", EKeyCode::Minus}, {"-", EKeyCode::Minus},
        {"semicolon", EKeyCode::Semicolon}, {";", EKeyCode::Semicolon},
        {"apostrophe", EKeyCode::Apostrophe}, {"'", EKeyCode::Apostrophe},
        {"comma", EKeyCode::Comma}, {",", EKeyCode::Comma},
        {"period", EKeyCode::Period}, {".", EKeyCode::Period},
        {"slash", EKeyCode::Slash}, {"/", EKeyCode::Slash},
        {"backslash", EKeyCode::Backslash}, {"\\", EKeyCode::Backslash},
        {"graveaccent", EKeyCode::GraveAccent}, {"`", EKeyCode::GraveAccent},
        {"leftbracket", EKeyCode::LeftBracket}, {"[", EKeyCode::LeftBracket},
        {"rightbracket", EKeyCode::RightBracket}, {"]", EKeyCode::RightBracket}
    };

    // 대소문자 구분을 없애기 위해 입력 문자열을 모두 소문자로 변환
    std::string lowerStr = keyString;
    std::transform(lowerStr.begin(), lowerStr.end(), lowerStr.begin(),
        [](unsigned char c) { return std::tolower(c); });

    auto it = StringToKeyMap.find(lowerStr);
    if (it != StringToKeyMap.end())
    {
        return it->second;
    }

    return EKeyCode::Unknown;
}
const char* EngineKeyCodeToString(EKeyCode key)
{
    switch (key)
    {
    case EKeyCode::A: return "A"; case EKeyCode::B: return "B"; case EKeyCode::C: return "C";
    case EKeyCode::D: return "D"; case EKeyCode::E: return "E"; case EKeyCode::F: return "F";
    case EKeyCode::G: return "G"; case EKeyCode::H: return "H"; case EKeyCode::I: return "I";
    case EKeyCode::J: return "J"; case EKeyCode::K: return "K"; case EKeyCode::L: return "L";
    case EKeyCode::M: return "M"; case EKeyCode::N: return "N"; case EKeyCode::O: return "O";
    case EKeyCode::P: return "P"; case EKeyCode::Q: return "Q"; case EKeyCode::R: return "R";
    case EKeyCode::S: return "S"; case EKeyCode::T: return "T"; case EKeyCode::U: return "U";
    case EKeyCode::V: return "V"; case EKeyCode::W: return "W"; case EKeyCode::X: return "X";
    case EKeyCode::Y: return "Y"; case EKeyCode::Z: return "Z";

    case EKeyCode::Num0: return "0"; case EKeyCode::Num1: return "1"; case EKeyCode::Num2: return "2";
    case EKeyCode::Num3: return "3"; case EKeyCode::Num4: return "4"; case EKeyCode::Num5: return "5";
    case EKeyCode::Num6: return "6"; case EKeyCode::Num7: return "7"; case EKeyCode::Num8: return "8";
    case EKeyCode::Num9: return "9";

    case EKeyCode::Numpad0: return "Numpad0"; case EKeyCode::Numpad1: return "Numpad1";
    case EKeyCode::Numpad2: return "Numpad2"; case EKeyCode::Numpad3: return "Numpad3";
    case EKeyCode::Numpad4: return "Numpad4"; case EKeyCode::Numpad5: return "Numpad5";
    case EKeyCode::Numpad6: return "Numpad6"; case EKeyCode::Numpad7: return "Numpad7";
    case EKeyCode::Numpad8: return "Numpad8"; case EKeyCode::Numpad9: return "Numpad9";
    case EKeyCode::NumpadAdd: return "Numpad+"; case EKeyCode::NumpadSubtract: return "Numpad-";
    case EKeyCode::NumpadMultiply: return "Numpad*"; case EKeyCode::NumpadDivide: return "Numpad/";
    case EKeyCode::NumpadEnter: return "NumpadEnter";

    case EKeyCode::F1: return "F1"; case EKeyCode::F2: return "F2"; case EKeyCode::F3: return "F3";
    case EKeyCode::F4: return "F4"; case EKeyCode::F5: return "F5"; case EKeyCode::F6: return "F6";
    case EKeyCode::F7: return "F7"; case EKeyCode::F8: return "F8"; case EKeyCode::F9: return "F9";
    case EKeyCode::F10: return "F10"; case EKeyCode::F11: return "F11"; case EKeyCode::F12: return "F12";

    case EKeyCode::Escape: return "Escape"; case EKeyCode::Enter: return "Enter";
    case EKeyCode::Space: return "Space"; case EKeyCode::Backspace: return "Backspace";
    case EKeyCode::Tab: return "Tab"; case EKeyCode::CapsLock: return "CapsLock";

    case EKeyCode::Up: return "Up"; case EKeyCode::Down: return "Down";
    case EKeyCode::Left: return "Left"; case EKeyCode::Right: return "Right";

    case EKeyCode::Insert: return "Insert"; case EKeyCode::Delete: return "Delete";
    case EKeyCode::Home: return "Home"; case EKeyCode::End: return "End";
    case EKeyCode::PageUp: return "PageUp"; case EKeyCode::PageDown: return "PageDown";
    case EKeyCode::PrintScreen: return "PrintScreen";

    case EKeyCode::Equals: return "="; case EKeyCode::Minus: return "-";
    case EKeyCode::Semicolon: return ";"; case EKeyCode::Apostrophe: return "'";
    case EKeyCode::Comma: return ","; case EKeyCode::Period: return ".";
    case EKeyCode::Slash: return "/"; case EKeyCode::Backslash: return "\\";
    case EKeyCode::GraveAccent: return "`";
    case EKeyCode::LeftBracket: return "["; case EKeyCode::RightBracket: return "]";

    case EKeyCode::LShift: return "LShift"; case EKeyCode::RShift: return "RShift";
    case EKeyCode::LCtrl: return "LCtrl"; case EKeyCode::RCtrl: return "RCtrl";
    case EKeyCode::LAlt: return "LAlt"; case EKeyCode::RAlt: return "RAlt";

    default: return "Unknown";
    }
}
EMouseButton SDLButtonToEngineMouseButton(uint8 sdlButton)
{
    switch (sdlButton)
    {
    case SDL_BUTTON_LEFT: return EMouseButton::Left;
    case SDL_BUTTON_RIGHT: return EMouseButton::Right;
    case SDL_BUTTON_MIDDLE: return EMouseButton::Middle;
    case SDL_BUTTON_X1: return EMouseButton::X1;
    case SDL_BUTTON_X2: return EMouseButton::X2;
    default: return EMouseButton::Count; // 알 수 없는 버튼은 Count (최대 범위 초과 방지용)
    }
}
EMouseButton StringToEngineMouseButton(const string& buttonString)
{
    static const std::unordered_map<std::string, EMouseButton> StringToMouseMap =
    {
        {"Left", EMouseButton::Left},
        {"Right", EMouseButton::Right},
        {"Middle", EMouseButton::Middle},
        {"X1", EMouseButton::X1},
        {"X2", EMouseButton::X2}
    };

    auto it = StringToMouseMap.find(buttonString);
    if (it != StringToMouseMap.end())
    {
        return it->second;
    }

    return EMouseButton::Count;
}
EGamepadButton SDLButtonToEngineGamepadButton(uint8 sdlButton)
{
    switch (sdlButton)
    {
    case SDL_GAMEPAD_BUTTON_SOUTH: return EGamepadButton::South;
    case SDL_GAMEPAD_BUTTON_EAST: return EGamepadButton::East;
    case SDL_GAMEPAD_BUTTON_WEST: return EGamepadButton::West;
    case SDL_GAMEPAD_BUTTON_NORTH: return EGamepadButton::North;
    case SDL_GAMEPAD_BUTTON_BACK: return EGamepadButton::Back;
    case SDL_GAMEPAD_BUTTON_GUIDE: return EGamepadButton::Guide;
    case SDL_GAMEPAD_BUTTON_START: return EGamepadButton::Start;
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return EGamepadButton::LeftStick;
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return EGamepadButton::RightStick;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return EGamepadButton::LeftShoulder;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return EGamepadButton::RightShoulder;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return EGamepadButton::DPadUp;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return EGamepadButton::DPadDown;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return EGamepadButton::DPadLeft;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return EGamepadButton::DPadRight;
    default: return EGamepadButton::Count;
    }
}
EGamepadButton StringToEngineGamepadButton(const string& buttonString)
{
    static const std::unordered_map<std::string, EGamepadButton> StringToGamepadMap =
    {
        {"south", EGamepadButton::South}, {"a", EGamepadButton::South}, {"cross", EGamepadButton::South},
        {"east", EGamepadButton::East}, {"b", EGamepadButton::East}, {"circle", EGamepadButton::East},
        {"west", EGamepadButton::West}, {"x", EGamepadButton::West}, {"square", EGamepadButton::West},
        {"north", EGamepadButton::North}, {"y", EGamepadButton::North}, {"triangle", EGamepadButton::North},
        {"back", EGamepadButton::Back}, {"select", EGamepadButton::Back},
        {"guide", EGamepadButton::Guide}, {"home", EGamepadButton::Guide},
        {"start", EGamepadButton::Start}, {"menu", EGamepadButton::Start},
        {"leftstick", EGamepadButton::LeftStick}, {"l3", EGamepadButton::LeftStick},
        {"rightstick", EGamepadButton::RightStick}, {"r3", EGamepadButton::RightStick},
        {"leftshoulder", EGamepadButton::LeftShoulder}, {"lb", EGamepadButton::LeftShoulder}, {"l1", EGamepadButton::LeftShoulder},
        {"rightshoulder", EGamepadButton::RightShoulder}, {"rb", EGamepadButton::RightShoulder}, {"r1", EGamepadButton::RightShoulder},
        {"dpadup", EGamepadButton::DPadUp}, {"up", EGamepadButton::DPadUp},
        {"dpaddown", EGamepadButton::DPadDown}, {"down", EGamepadButton::DPadDown},
        {"dpadleft", EGamepadButton::DPadLeft}, {"left", EGamepadButton::DPadLeft},
        {"dpadright", EGamepadButton::DPadRight}, {"right", EGamepadButton::DPadRight}
    };

    std::string lowerStr = buttonString;
    std::transform(lowerStr.begin(), lowerStr.end(), lowerStr.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    auto it = StringToGamepadMap.find(lowerStr);
    if (it != StringToGamepadMap.end())
    {
        return it->second;
    }

    return EGamepadButton::Count;
}
const char* EngineGamepadButtonToString(EGamepadButton button)
{
    switch (button)
    {
    case EGamepadButton::South: return "South";
    case EGamepadButton::East: return "East";
    case EGamepadButton::West: return "West";
    case EGamepadButton::North: return "North";
    case EGamepadButton::Back: return "Back";
    case EGamepadButton::Guide: return "Guide";
    case EGamepadButton::Start: return "Start";
    case EGamepadButton::LeftStick: return "LeftStick";
    case EGamepadButton::RightStick: return "RightStick";
    case EGamepadButton::LeftShoulder: return "LeftShoulder";
    case EGamepadButton::RightShoulder: return "RightShoulder";
    case EGamepadButton::DPadUp: return "DPadUp";
    case EGamepadButton::DPadDown: return "DPadDown";
    case EGamepadButton::DPadLeft: return "DPadLeft";
    case EGamepadButton::DPadRight: return "DPadRight";
    default: return "Unknown";
    }
}
END