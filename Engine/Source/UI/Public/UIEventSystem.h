#pragma once

#include "Entity.h"
#include "UILayout.h"
#include "Delegate.h"
#include "Macro.h"
#include "UIAdvancedWidgetRuntime.h"
#include <optional>

BEGIN(Engine)
class Scene;

enum class EUIPointerEventType { Enter, Exit, Down, Up, Click, Cancel, ValueChanged };

struct UIPointerInput
{
    glm::vec2 position{ 0.0f }; // Canvas pixels, Y down. The caller maps its input surface to these coordinates.
    bool insideViewport = false;
    bool focused = true;
    bool held = false;
    bool down = false;
    bool up = false;
    // Optional press sample for the runtime output router.
    std::optional<glm::vec2> downPosition;
    bool downInsideViewport = false;
    float wheelDelta = 0.0f;
};

struct UIPointerEvent
{
    EUIPointerEventType type = EUIPointerEventType::Cancel;
    entt::entity target = entt::null;
    uint64 targetId = 0;
    entt::entity canvas = entt::null;
    uint64 canvasId = 0;
    glm::vec2 position{ 0.0f };
    glm::vec2 delta{ 0.0f };
    bool keyboard = false;
    float previousValue = 0.0f; // Toggle values are 0 (off) or 1 (on).
    float value = 0.0f;
};

// One owner per canvas/input surface. Keeps its scene alive and contains no Editor or SDL dependency.
class ENGINE_API UIEventSystem final
{
public:
    UIEventSystem(Scene& scene, entt::entity canvas);
    ~UIEventSystem();
    UIEventSystem(const UIEventSystem&) = delete;
    UIEventSystem& operator=(const UIEventSystem&) = delete;

    // Reentrant Update/Cancel calls from a listener are rejected. Do not destroy this object in a listener.
    bool Update(const UIPointerInput& input);
    // Returns false when this canvas has no eligible keyboard targets.
    bool Navigate(int direction, bool submit);
    bool AdjustFocusedSlider(int direction);
    bool Cancel();
    MulticastDelegate<const UIPointerEvent&>& OnPointerEvent() { return m_OnPointerEvent; }
    Entity ResolveTarget(const UIPointerEvent& event) const;
    bool IsPointerOverUI() const { return m_PointerOverUI; }
    bool HasPointerCapture() const { return m_Pressed.entity != entt::null || m_Scrollbar.entity != entt::null; }
    static glm::vec4 GetButtonTint(const entt::registry& world, entt::entity entity);

    bool HandleKeyInput(EUIKey key, UIKeyModifiers mods = {}, std::string* clipboardOut = nullptr, std::string_view clipboardIn = {});
    bool HandleTextInput(std::string_view utf8Text);
    bool HandleImeComposition(std::string_view composition, bool commit = false);
    bool HasFocusedTextInput() const;
    bool HasOpenDropdown() const;
    bool TryGetFocusedTextInputNormalizedRect(glm::vec4& outRect) const;

private:
    friend class RuntimeUIInput;
    struct Target
    {
        entt::entity entity = entt::null;
        uint64 id = 0;
        bool operator==(const Target&) const = default;
    };
    std::pair<entt::entity, UITextInputComponent*> GetFocusedTextInput(
        entt::registry& world, const std::vector<UIElementLayout>& layouts) const;
    bool Exists(Target target) const;
    bool CanInteract(Target target, const std::vector<UIElementLayout>& layouts) const;
    Target HitTest(const glm::vec2& point, const std::vector<UIElementLayout>& layouts, bool& blocked,
        Target* scrollbar = nullptr) const;
    bool UpdateScrollbar(const std::vector<UIElementLayout>& layouts, bool pressed);
    void SetState(Target target, bool hovered, bool pressed);
    void SetKeyboardFocus(Target target);
    void Queue(std::vector<UIPointerEvent>& events, EUIPointerEventType type, Target target) const;
    void QueueSliderValue(std::vector<UIPointerEvent>& events, const std::vector<UIElementLayout>& layouts) const;
    bool ApplyWidgetValue(UIPointerEvent& event);
    void Reset(std::vector<UIPointerEvent>* events);
    void Dispatch(const std::vector<UIPointerEvent>& events);

    Scene* m_Scene;
    Target m_Canvas;
    Target m_Hovered;
    Target m_Pressed;
    Target m_Scrollbar;
    float m_ScrollbarGrabFraction = 0.5f;
    Target m_KeyboardFocus;
    glm::vec2 m_Position{ 0.0f };
    glm::vec2 m_Delta{ 0.0f };
    bool m_HasPosition = false;
    bool m_SuppressUntilRelease = true;
    bool m_PointerOverUI = false;
    bool m_Processing = false;
    MulticastDelegate<const UIPointerEvent&> m_OnPointerEvent;
};
END
