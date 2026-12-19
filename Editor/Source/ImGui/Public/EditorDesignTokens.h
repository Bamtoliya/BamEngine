#pragma once

#include <imgui.h>
#include <algorithm>
#include <cmath>

namespace EditorDesignTokens
{
    inline float NormalizeDpiScale(float rawScale)
    {
        if (!std::isfinite(rawScale) || rawScale <= 0.0f)
            return 1.0f;
        return std::clamp(rawScale, 0.5f, 4.0f);
    }

    inline float NormalizeUIScale(float rawScale)
    {
        if (!std::isfinite(rawScale) || rawScale <= 0.0f)
            return 1.0f;
        return std::clamp(rawScale, 0.5f, 3.0f);
    }

    inline float Scale(float px, float dpiScale)
    {
        return px * NormalizeDpiScale(dpiScale);
    }

    inline ImVec2 Scale(const ImVec2& value, float dpiScale)
    {
        const float s = NormalizeDpiScale(dpiScale);
        return ImVec2(value.x * s, value.y * s);
    }

    namespace FontSize
    {
        inline constexpr float Base = 18.0f;
        inline constexpr float Min = 10.0f;
        inline constexpr float Max = 48.0f;
        inline constexpr float IconRatio = 0.85f;
        inline constexpr float MonoRatio = 0.90f;
        inline constexpr float MonoMin = 12.0f;
        inline constexpr float MonoMax = 36.0f;
    }

    namespace Rounding
    {
        inline constexpr float Window = 5.0f;
        inline constexpr float Frame = 4.0f;
        inline constexpr float Popup = 4.0f;
        inline constexpr float Grab = 4.0f;
        inline constexpr float Tab = 4.0f;
        inline constexpr float Badge = 3.0f;
        inline constexpr float Overlay = 3.0f;
    }

    namespace Spacing
    {
        inline constexpr float WindowPaddingX = 8.0f;
        inline constexpr float WindowPaddingY = 8.0f;
        inline constexpr float FramePaddingX = 5.0f;
        inline constexpr float FramePaddingY = 3.0f;
        inline constexpr float ItemSpacingX = 8.0f;
        inline constexpr float ItemSpacingY = 4.0f;
        inline constexpr float ScrollbarSize = 12.0f;
        inline constexpr float PropertyLabelWidth = 180.0f;
        inline constexpr float OverrideBarWidth = 3.0f;
        inline constexpr float ImeOverlayPadX = 6.0f;
        inline constexpr float ImeOverlayPadY = 4.0f;
        inline constexpr float ImeOverlayMinWidth = 24.0f;
        inline constexpr float ImeUnderlineThickness = 1.5f;
    }

    namespace Colors
    {
        inline constexpr ImVec4 Text                 = ImVec4(0.95f, 0.96f, 0.98f, 1.00f);
        inline constexpr ImVec4 TextDisabled         = ImVec4(0.36f, 0.42f, 0.47f, 1.00f);
        inline constexpr ImVec4 WindowBg             = ImVec4(0.11f, 0.12f, 0.13f, 1.00f);
        inline constexpr ImVec4 ChildBg              = ImVec4(0.15f, 0.18f, 0.22f, 1.00f);
        inline constexpr ImVec4 PopupBg              = ImVec4(0.08f, 0.08f, 0.08f, 0.94f);
        inline constexpr ImVec4 Border               = ImVec4(0.08f, 0.10f, 0.12f, 1.00f);
        inline constexpr ImVec4 BorderShadow         = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        inline constexpr ImVec4 Header               = ImVec4(0.22f, 0.29f, 0.41f, 1.00f);
        inline constexpr ImVec4 HeaderHovered        = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
        inline constexpr ImVec4 HeaderActive         = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
        inline constexpr ImVec4 TitleBg              = ImVec4(0.09f, 0.10f, 0.11f, 1.00f);
        inline constexpr ImVec4 TitleBgActive        = ImVec4(0.13f, 0.14f, 0.16f, 1.00f);
        inline constexpr ImVec4 TitleBgCollapsed     = ImVec4(0.00f, 0.00f, 0.00f, 0.51f);
        inline constexpr ImVec4 MenuBarBg            = ImVec4(0.14f, 0.14f, 0.14f, 1.00f);
        inline constexpr ImVec4 Button               = ImVec4(0.20f, 0.25f, 0.29f, 1.00f);
        inline constexpr ImVec4 ButtonHovered        = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
        inline constexpr ImVec4 ButtonActive         = ImVec4(0.06f, 0.53f, 0.98f, 1.00f);
        inline constexpr ImVec4 FrameBg              = ImVec4(0.20f, 0.21f, 0.22f, 0.54f);
        inline constexpr ImVec4 FrameBgHovered       = ImVec4(0.26f, 0.59f, 0.98f, 0.40f);
        inline constexpr ImVec4 FrameBgActive        = ImVec4(0.26f, 0.59f, 0.98f, 0.67f);
        inline constexpr ImVec4 Tab                  = ImVec4(0.15f, 0.18f, 0.22f, 0.86f);
        inline constexpr ImVec4 TabHovered           = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
        inline constexpr ImVec4 TabActive            = ImVec4(0.20f, 0.25f, 0.29f, 1.00f);
        inline constexpr ImVec4 TabUnfocused         = ImVec4(0.15f, 0.18f, 0.22f, 0.97f);
        inline constexpr ImVec4 TabUnfocusedActive   = ImVec4(0.20f, 0.25f, 0.29f, 1.00f);
        inline constexpr ImVec4 CheckMark            = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
        inline constexpr ImVec4 SliderGrab           = ImVec4(0.24f, 0.52f, 0.88f, 1.00f);
        inline constexpr ImVec4 SliderGrabActive     = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
        inline constexpr ImVec4 Separator            = ImVec4(0.43f, 0.43f, 0.50f, 0.50f);
        inline constexpr ImVec4 SeparatorHovered     = ImVec4(0.10f, 0.40f, 0.75f, 0.78f);
        inline constexpr ImVec4 SeparatorActive      = ImVec4(0.10f, 0.40f, 0.75f, 1.00f);
        inline constexpr ImVec4 ResizeGrip           = ImVec4(0.26f, 0.59f, 0.98f, 0.20f);
        inline constexpr ImVec4 ResizeGripHovered    = ImVec4(0.26f, 0.59f, 0.98f, 0.67f);
        inline constexpr ImVec4 ResizeGripActive     = ImVec4(0.26f, 0.59f, 0.98f, 0.95f);

        // Semantic tokens
        inline constexpr ImVec4 Accent               = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
        inline constexpr ImVec4 Danger               = ImVec4(0.86f, 0.28f, 0.28f, 1.00f);
        inline constexpr ImVec4 Warning              = ImVec4(0.95f, 0.72f, 0.20f, 1.00f);
        inline constexpr ImVec4 Success              = ImVec4(0.32f, 0.78f, 0.44f, 1.00f);
        inline constexpr ImVec4 PrefabOverrideAccent = ImVec4(0.24f, 0.65f, 1.00f, 1.00f);

        // IME composition overlay tokens
        inline constexpr ImU32 ImeBg                 = IM_COL32(32, 34, 40, 240);
        inline constexpr ImU32 ImeBorder             = IM_COL32(100, 160, 255, 255);
        inline constexpr ImU32 ImeText               = IM_COL32(255, 255, 255, 255);
        inline constexpr ImU32 ImeUnderline          = IM_COL32(120, 190, 255, 255);
        inline constexpr ImU32 ImeActiveUnderline    = IM_COL32(255, 210, 100, 255);
    }

    struct ScaledMetrics
    {
        float EffectiveScale = 1.0f;
        float FontPixelSize = FontSize::Base;
        float IconFontPixelSize = 15.0f;
        float MonoFontPixelSize = 16.0f;
        ImVec2 WindowPadding = ImVec2(Spacing::WindowPaddingX, Spacing::WindowPaddingY);
        ImVec2 FramePadding = ImVec2(Spacing::FramePaddingX, Spacing::FramePaddingY);
        ImVec2 ItemSpacing = ImVec2(Spacing::ItemSpacingX, Spacing::ItemSpacingY);
        float ScrollbarSize = Spacing::ScrollbarSize;
    };

    inline ScaledMetrics ComputeMetrics(float baseFontSize, float uiScale, float dpiScale)
    {
        const float safeDpi = NormalizeDpiScale(dpiScale);
        const float safeUi = NormalizeUIScale(uiScale);
        const float safeBase = (baseFontSize >= FontSize::Min && baseFontSize <= FontSize::Max)
            ? baseFontSize : FontSize::Base;

        ScaledMetrics metrics{};
        metrics.EffectiveScale = safeUi * safeDpi;
        metrics.FontPixelSize = std::round(safeBase * safeDpi);
        metrics.IconFontPixelSize = std::round(metrics.FontPixelSize * FontSize::IconRatio);
        metrics.MonoFontPixelSize = std::clamp(
            std::round(safeBase * FontSize::MonoRatio), FontSize::MonoMin, FontSize::MonoMax) * safeDpi;
        metrics.WindowPadding = Scale(ImVec2(Spacing::WindowPaddingX, Spacing::WindowPaddingY), metrics.EffectiveScale);
        metrics.FramePadding = Scale(ImVec2(Spacing::FramePaddingX, Spacing::FramePaddingY), metrics.EffectiveScale);
        metrics.ItemSpacing = Scale(ImVec2(Spacing::ItemSpacingX, Spacing::ItemSpacingY), metrics.EffectiveScale);
        metrics.ScrollbarSize = Scale(Spacing::ScrollbarSize, metrics.EffectiveScale);
        return metrics;
    }

    inline void ApplyLayout(ImGuiStyle& style, float scale = 1.0f)
    {
        const float s = NormalizeDpiScale(scale);
        style.WindowRounding = Rounding::Window * s;
        style.FrameRounding = Rounding::Frame * s;
        style.PopupRounding = Rounding::Popup * s;
        style.WindowPadding = ImVec2(Spacing::WindowPaddingX * s, Spacing::WindowPaddingY * s);
        style.FramePadding = ImVec2(Spacing::FramePaddingX * s, Spacing::FramePaddingY * s);
        style.ItemSpacing = ImVec2(Spacing::ItemSpacingX * s, Spacing::ItemSpacingY * s);
    }

    inline void ApplyDarkColors(ImGuiStyle& style)
    {
        ImVec4* colors = style.Colors;
        colors[ImGuiCol_Text] = Colors::Text;
        colors[ImGuiCol_TextDisabled] = Colors::TextDisabled;
        colors[ImGuiCol_WindowBg] = Colors::WindowBg;
        colors[ImGuiCol_ChildBg] = Colors::ChildBg;
        colors[ImGuiCol_PopupBg] = Colors::PopupBg;
        colors[ImGuiCol_Border] = Colors::Border;
        colors[ImGuiCol_BorderShadow] = Colors::BorderShadow;
        colors[ImGuiCol_Header] = Colors::Header;
        colors[ImGuiCol_HeaderHovered] = Colors::HeaderHovered;
        colors[ImGuiCol_HeaderActive] = Colors::HeaderActive;
        colors[ImGuiCol_TitleBg] = Colors::TitleBg;
        colors[ImGuiCol_TitleBgActive] = Colors::TitleBgActive;
        colors[ImGuiCol_TitleBgCollapsed] = Colors::TitleBgCollapsed;
        colors[ImGuiCol_MenuBarBg] = Colors::MenuBarBg;
        colors[ImGuiCol_Button] = Colors::Button;
        colors[ImGuiCol_ButtonHovered] = Colors::ButtonHovered;
        colors[ImGuiCol_ButtonActive] = Colors::ButtonActive;
        colors[ImGuiCol_FrameBg] = Colors::FrameBg;
        colors[ImGuiCol_FrameBgHovered] = Colors::FrameBgHovered;
        colors[ImGuiCol_FrameBgActive] = Colors::FrameBgActive;
        colors[ImGuiCol_Tab] = Colors::Tab;
        colors[ImGuiCol_TabHovered] = Colors::TabHovered;
        colors[ImGuiCol_TabActive] = Colors::TabActive;
        colors[ImGuiCol_TabUnfocused] = Colors::TabUnfocused;
        colors[ImGuiCol_TabUnfocusedActive] = Colors::TabUnfocusedActive;
        colors[ImGuiCol_CheckMark] = Colors::CheckMark;
        colors[ImGuiCol_SliderGrab] = Colors::SliderGrab;
        colors[ImGuiCol_SliderGrabActive] = Colors::SliderGrabActive;
        colors[ImGuiCol_Separator] = Colors::Separator;
        colors[ImGuiCol_SeparatorHovered] = Colors::SeparatorHovered;
        colors[ImGuiCol_SeparatorActive] = Colors::SeparatorActive;
        colors[ImGuiCol_ResizeGrip] = Colors::ResizeGrip;
        colors[ImGuiCol_ResizeGripHovered] = Colors::ResizeGripHovered;
        colors[ImGuiCol_ResizeGripActive] = Colors::ResizeGripActive;
    }
}
