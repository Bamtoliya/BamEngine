#pragma once
#include "Editor_Includes.h"
#include <imgui_internal.h>

namespace Editor
{
    // 선, 배치 여백, 마우스 판정 여유는 각각의 규격을 사용한다.
    inline constexpr float SplitterThickness = 2.0f;
    inline constexpr float SplitterPadding = 4.0f;
    inline constexpr float SplitterHoverExtend = 2.0f;

    inline constexpr float GetSplitterExtent() { return SplitterThickness + SplitterPadding * 2.0f; }
    inline constexpr float GetSplitterHitExtent() { return SplitterThickness + SplitterHoverExtend * 2.0f; }

    namespace Detail
    {
        inline bool DrawLayoutSplitter(const char* id, ImGuiAxis axis, float length,
            float* before, float* after, float minBefore, float minAfter)
        {
            ImGuiWindow* window = ImGui::GetCurrentWindow();
            if (window->SkipItems) return false;

            if (axis == ImGuiAxis_X)
                ImGui::SameLine(0.0f, 0.0f);
            else
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y);

            const ImVec2 avail = ImGui::GetContentRegionAvail();
            if (length <= 0.0f) length = (axis == ImGuiAxis_X) ? avail.y : avail.x;
            length = std::max(1.0f, length);
            const ImVec2 pos = window->DC.CursorPos;
            const ImRect layout = axis == ImGuiAxis_X
                ? ImRect(pos, ImVec2(pos.x + GetSplitterExtent(), pos.y + length))
                : ImRect(pos, ImVec2(pos.x + length, pos.y + GetSplitterExtent()));
            ImRect line = layout;
            line.Min[axis] += SplitterPadding;
            line.Max[axis] -= SplitterPadding;
            if (axis == ImGuiAxis_Y)
            {
                // 앞 항목의 간격은 위에서 제거했다. 이 항목 뒤에도 기본 간격을 더하지 않는다.
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
                ImGui::ItemSize(layout);
                ImGui::PopStyleVar();
            }
            else
            {
                ImGui::ItemSize(layout);
            }

            const bool active = ImGui::SplitterBehavior(line, window->GetID(id), axis,
                before, after, minBefore, minAfter, SplitterHoverExtend);
            const bool hovered = ImGui::IsItemHovered();
            const ImU32 color = ImGui::GetColorU32(active ? ImGuiCol_SeparatorActive :
                (hovered ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator));
            window->DrawList->AddRectFilled(line.Min, line.Max, color);

            if (axis == ImGuiAxis_X)
                ImGui::SameLine(0.0f, 0.0f);
            return active;
        }
    }

    // 두 패널 사이에 배치하고 드래그 거리만 반환한다. 패널 크기는 호출부에서 제한한다.
    inline float SplitterBar(const char* id, ImGuiAxis axis, float length = 0.0f)
    {
        // 넉넉한 가상 크기 두 개를 넘겨 끈 거리만 얻는다. 실제 패널 크기의 제한은 호출자가 한다.
        constexpr float virtualSize = 10000.0f;
        float before = virtualSize, after = virtualSize;
        return Detail::DrawLayoutSplitter(id, axis, length, &before, &after, 0.0f, 0.0f)
            ? before - virtualSize : 0.0f;
    }

    // 다른 자식 창 위에 겹쳐 놓는 스플리터 손잡이. 판정만 하고 그리기는 호출자가 한다.
    // SplitterBar(SplitterBehavior)는 겹침 허용이라 뒤에 제출된 항목에 호버를 빼앗긴다. 이 손잡이는 겹침 허용을 쓰지 않으므로
    // 같은 자리의 다른 항목보다 먼저 제출하면 호버를 우선 가져간다. ItemSize를 호출하지 않아 배치에 영향이 없다.
    struct SplitterHandleState { bool Hovered = false; bool Held = false; };
    inline SplitterHandleState SplitterHandle(const char* str_id, const ImRect& bb, ImGuiAxis axis)
    {
        SplitterHandleState state;
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        if (window->SkipItems) return state;
        const ImGuiID id = window->GetID(str_id);
        if (!ImGui::ItemAdd(bb, id, nullptr, ImGuiItemFlags_NoNav)) return state;
        // FlattenChildren: 마우스가 이 창의 자식 창 위에 있어도 이 창의 항목처럼 판정한다.
        ImGui::ButtonBehavior(bb, id, &state.Hovered, &state.Held, ImGuiButtonFlags_FlattenChildren);
        if (state.Hovered || state.Held) ImGui::SetMouseCursor(axis == ImGuiAxis_X ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
        return state;
    }

    // SplitterHandle로 만든 세로 스플리터 막대를 그린다 (SplitterBar와 같은 두께·색 규칙).
    // 손잡이가 여러 창에 걸쳐 있으면 창마다 자기 그리기 목록으로 호출한다.
    inline void DrawVerticalSplitterLine(ImDrawList& draw, const SplitterHandleState& state, float x, float top, float bottom)
    {
        const ImU32 color = ImGui::GetColorU32(state.Held ? ImGuiCol_SeparatorActive : (state.Hovered ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator));
        const float half = SplitterThickness * 0.5f;
        draw.AddRectFilled(ImVec2(x - half, top), ImVec2(x + half, bottom), color);
    }

    // 두 영역의 크기를 직접 갱신하고 드래그 중이면 true를 반환한다.
    inline bool SplitterV(const char* id, float* left, float* right, float minLeft, float minRight, float height = 0.0f)
    {
        return Detail::DrawLayoutSplitter(id, ImGuiAxis_X, height, left, right, minLeft, minRight);
    }

    inline bool SplitterH(const char* id, float* top, float* bottom, float minTop, float minBottom, float width = 0.0f)
    {
        return Detail::DrawLayoutSplitter(id, ImGuiAxis_Y, width, top, bottom, minTop, minBottom);
    }

    template<typename DrawSidebar, typename DrawContent>
    inline void DrawSidebarLayout(const char* sidebarId, const char* splitterId, const char* contentId,
        float& preferredSidebarWidth, float height, float minSidebarWidth, float minContentWidth,
        DrawSidebar&& drawSidebar, DrawContent&& drawContent,
        ImGuiWindowFlags sidebarWindowFlags = ImGuiWindowFlags_HorizontalScrollbar,
        bool reserveHalfForContent = true)
    {
        const float availableWidth = ImGui::GetContentRegionAvail().x;
        const float paneWidth = std::max(1.0f, availableWidth - GetSplitterExtent());
        const float halfWidth = paneWidth * 0.5f;

        const float minSidebar = std::min(minSidebarWidth, halfWidth);
        const float minContent = std::clamp(minContentWidth, reserveHalfForContent ? halfWidth : 0.0f, paneWidth - minSidebar);
        float sidebarWidth = std::clamp(preferredSidebarWidth, minSidebar, paneWidth - minContent);
        float contentWidth = paneWidth - sidebarWidth;
        const float previousSidebarWidth = sidebarWidth;

        if (ImGui::BeginChild(sidebarId, ImVec2(sidebarWidth, height), ImGuiChildFlags_Borders, sidebarWindowFlags))
        {
            drawSidebar();
        }
        ImGui::EndChild();

        if (SplitterV(splitterId, &sidebarWidth, &contentWidth, minSidebar, minContent, height) &&
            sidebarWidth != previousSidebarWidth)
        {
            preferredSidebarWidth = sidebarWidth;
        }

        if (ImGui::BeginChild(contentId, ImVec2(0.0f, height), ImGuiChildFlags_Borders))
            drawContent();
        ImGui::EndChild();
    }

    template<typename DrawTop, typename DrawBottom>
    inline void DrawStackedLayout(const char* topId, const char* splitterId, const char* bottomId,
        float& preferredTopHeight, float minTopHeight, float minBottomHeight, DrawTop&& drawTop, DrawBottom&& drawBottom)
    {
        const float paneHeight = std::max(minTopHeight + minBottomHeight,
            ImGui::GetContentRegionAvail().y - GetSplitterExtent());
        const float maxTopHeight = paneHeight - minBottomHeight;
        const float topHeight = std::clamp(preferredTopHeight, minTopHeight, maxTopHeight);

        if (ImGui::BeginChild(topId, ImVec2(0.0f, topHeight), ImGuiChildFlags_Borders))
            drawTop();
        ImGui::EndChild();

        if (const float drag = SplitterBar(splitterId, ImGuiAxis_Y); drag != 0.0f)
            preferredTopHeight = std::clamp(topHeight + drag, minTopHeight, maxTopHeight);

        if (ImGui::BeginChild(bottomId, ImVec2(0.0f, paneHeight - topHeight), ImGuiChildFlags_Borders))
            drawBottom();
        ImGui::EndChild();
    }
}
