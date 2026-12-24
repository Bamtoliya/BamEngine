#pragma once

#include <imgui.h>
#include <cfloat>

namespace Editor
{
    // Keep long repeated lists compact without clipping ordinary properties.
    // Only one scrolling region may be active along a nested inspector path.
    class ScopedInspectorListRegion
    {
    public:
        static float MaxHeight()
        {
            return ImGui::GetFrameHeightWithSpacing() * 12.f + ImGui::GetStyle().WindowPadding.y * 2.f;
        }

        ScopedInspectorListRegion(const char* id, bool enabled)
            : m_Active(enabled && s_ActiveDepth == 0)
        {
            if (!m_Active) return;
            ++s_ActiveDepth;
            ImGui::SetNextWindowSizeConstraints(ImVec2(0.f, ImGui::GetFrameHeight()),
                ImVec2(FLT_MAX, MaxHeight()));
            m_Visible = ImGui::BeginChild(id, ImVec2(0.f, 0.f),
                ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
        }

        ~ScopedInspectorListRegion()
        {
            if (!m_Active) return;
            ImGui::EndChild();
            --s_ActiveDepth;
        }

        ScopedInspectorListRegion(const ScopedInspectorListRegion&) = delete;
        ScopedInspectorListRegion& operator=(const ScopedInspectorListRegion&) = delete;
        explicit operator bool() const { return m_Visible; }
        bool IsActive() const { return m_Active; }

    private:
        inline static thread_local unsigned s_ActiveDepth = 0;
        bool m_Active = false;
        bool m_Visible = true;
    };
}
