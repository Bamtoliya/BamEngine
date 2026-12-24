#pragma once

#include "Editor_Includes.h"
#include <string>

struct ImGuiTextFilter;

BEGIN(Editor)

class RingMenuSettingsWidget
{
public:
    void Draw(const ImGuiTextFilter& searchFilter);

private:
    std::string m_SelectedRingId = "Viewport.Root";
    char m_PickerSearch[128] = {};
    int m_PickerOpenedSlot = -1;
};

END
