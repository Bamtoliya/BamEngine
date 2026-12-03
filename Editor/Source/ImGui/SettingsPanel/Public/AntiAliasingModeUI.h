#pragma once

#include "AntiAliasingMode.h"
#include "Editor_Includes.h"
#include "LocalizationManager.h"

BEGIN(Editor)

inline constexpr const char* AntiAliasingModeKeys[] = {
    "GraphicsSettings.AntiAliasingInherit",
    "GraphicsSettings.AntiAliasingTAA",
    "GraphicsSettings.AntiAliasingOff",
    "GraphicsSettings.AntiAliasingFXAA",
};

inline bool DrawAntiAliasingModeCombo(const char* id, int32& mode)
{
    const auto current = static_cast<int32>(Engine::ToAntiAliasingMode(mode));
    bool changed = false;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo(id, LOCAL_CSTR(AntiAliasingModeKeys[current])))
    {
        for (int32 index = 0; index < IM_ARRAYSIZE(AntiAliasingModeKeys); ++index)
        {
            if (ImGui::Selectable(LOCAL_LABEL(AntiAliasingModeKeys[index]).c_str(), current == index) && mode != index)
            {
                mode = index;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", LOCAL_CSTR("GraphicsSettings.AntiAliasingHint"));
    return changed;
}

END
