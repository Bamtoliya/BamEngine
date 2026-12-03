#pragma once

#include "ComponentAnnotations.h"

namespace Engine
{
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_UI_SCROLL"), CATEGORY("CATEGORY_UI"))
    struct UIScrollComponent
    {
        REFLECT_BODY()

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_UI_SCROLL_WHEEL_STEP"), RANGE(1, 512, 1),
            CATEGORY("CATEGORY_INTERACTION"))
        float wheelStep = 40.0f;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_UI_SCROLL_SHOW_SCROLLBAR"),
            CATEGORY("CATEGORY_UI_APPEARANCE"))
        bool showScrollbar = true;

        float offset = 0.0f; // Transient canvas-local pixel position.
    };
}
