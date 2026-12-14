#include "Editor_Includes.h"
#include "EditorUI.h"
#include "InputManager.h"
#include <cmath>
#include <imgui.h>
#include <imgui_internal.h>

namespace
{
    struct DialogLayout
    {
        std::vector<std::string> Labels;
        std::vector<float> Widths;
        std::vector<float> Heights;
        float TotalWidth = 0.0f;
        float Height = 0.0f;
        bool OneRow = true;
    };

    DialogLayout MeasureDialog(const EditorUI::DialogAction* actions, int count, float available)
    {
        DialogLayout layout;
        if (!actions || count <= 0) return layout;
        const auto& style = ImGui::GetStyle();
        layout.TotalWidth = style.ItemSpacing.x * (count - 1);
        for (int i = 0; i < count; ++i)
        {
            layout.Labels.push_back(LOCAL(actions[i].LabelKey));
            const float width = std::max(ImGui::GetFontSize() * 5.0f,
                ImGui::CalcTextSize(layout.Labels.back().c_str()).x + style.FramePadding.x * 2.0f);
            layout.Widths.push_back(std::min(width, available));
            layout.TotalWidth += width;
            const float inset = std::min(style.FramePadding.x, layout.Widths.back() * 0.2f);
            const float wrapWidth = std::max(1.0f, layout.Widths.back() - inset * 2.0f);
            const auto textSize = ImGui::CalcTextSize(layout.Labels.back().c_str(), nullptr, false, wrapWidth);
            layout.Heights.push_back(std::max(ImGui::GetFrameHeight(), textSize.y + style.FramePadding.y * 2.0f));
        }
        layout.OneRow = layout.TotalWidth <= available;
        for (const float height : layout.Heights)
            layout.Height = layout.OneRow ? std::max(layout.Height, height) : layout.Height + height;
        if (!layout.OneRow) layout.Height += style.ItemSpacing.y * (count - 1);
        return layout;
    }
}

float EditorUI::GetDialogButtonBarHeight(const DialogAction* actions, int count)
{
    return MeasureDialog(actions, count, std::max(1.0f, ImGui::GetContentRegionAvail().x)).Height;
}

int EditorUI::DialogButtonBar(const char* id, const DialogAction* actions, int count, const DialogButtonBarOptions& options)
{
    if (!actions || count <= 0)
        return -1;

    const float available = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float left = ImGui::GetCursorPosX();
    const auto padding = ImGui::GetStyle().FramePadding;
    const auto layout = MeasureDialog(actions, count, available);
    const auto& labels = layout.Labels;
    const auto& widths = layout.Widths;
    const float totalWidth = layout.TotalWidth;
    const bool oneRow = layout.OneRow;
    const bool keyboardAllowed = ImGui::IsWindowFocused() && !ImGui::IsWindowAppearing() &&
        !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive();
    int selected = -1;
    int focused = -1;
    ImGui::PushID(id);
    for (int i = 0; i < count; ++i)
    {
        const float width = std::min(widths[i], available);
        if (oneRow && i > 0)
            ImGui::SameLine();
        else
            ImGui::SetCursorPosX(left + available - (oneRow ? totalWidth : width));

        const float inset = std::min(padding.x, width * 0.2f);
        const float wrapWidth = std::max(1.0f, width - inset * 2.0f);
        const auto textSize = ImGui::CalcTextSize(labels[i].c_str(), nullptr, false, wrapWidth);
        const float height = layout.Heights[i];

        ImGui::PushID(i);
        ImGui::BeginDisabled(!actions[i].Enabled);
        if (actions[i].Destructive)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.2f, 0.2f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.9f, 0.3f, 0.3f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.65f, 0.15f, 0.15f, 1.0f));
        }
        if (ImGui::Button("##Action", ImVec2(width, height)))
            selected = i;
        if (ImGui::IsItemFocused())
            focused = i;
        const auto start = ImGui::GetItemRectMin();
        const ImVec2 textPos(start.x + std::max(inset, (width - textSize.x) * 0.5f),
            start.y + (height - textSize.y) * 0.5f);
        ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), textPos,
            ImGui::GetColorU32(ImGuiCol_Text), labels[i].c_str(), nullptr, wrapWidth);
        if (actions[i].Destructive)
            ImGui::PopStyleColor(3);
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::PopID();
    if (selected < 0 && keyboardAllowed)
    {
        auto& input = Engine::InputManager::Get();
        if (input.IsKeyButtonDown(Engine::EKeyCode::Escape) && options.CancelIndex >= 0 &&
            options.CancelIndex < count && actions[options.CancelIndex].Enabled)
            selected = options.CancelIndex;
        else if (input.IsKeyButtonDown(Engine::EKeyCode::Enter) ||
            input.IsKeyButtonDown(Engine::EKeyCode::NumpadEnter))
        {
            const int target = focused >= 0 ? focused : count - 1;
            if (actions[target].Enabled)
                selected = target;
        }
    }
    return selected;
}

namespace
{
    ImVec2 IconPadding()
    {
        const float minimum = ImGui::GetFontSize() * 0.2f;
        const auto& padding = ImGui::GetStyle().FramePadding;
        return ImVec2(std::max(padding.x, minimum), std::max(padding.y, minimum));
    }

    std::string BuildTextButtonDisplay(const char* text, const char* icon)
    {
        std::string display;
        if (icon && icon[0] != '\0')
        {
            display += icon;
            if (text && text[0] != '\0')
                display += ' ';
        }
        if (text)
            display += text;
        return display;
    }

    ImVec2 TextButtonPadding()
    {
        const float fontSize = ImGui::GetFontSize();
        const auto& padding = ImGui::GetStyle().FramePadding;
        return ImVec2(std::max(padding.x, fontSize * 0.45f), std::max(padding.y, fontSize * 0.2f));
    }

    bool MeasureVisualInkBounds(const char* text, float fontSize, ImVec2& outMin, ImVec2& outMax)
    {
        if (!text || text[0] == '\0')
            return false;
        ImFont* font = ImGui::GetFont();
        ImFontBaked* baked = font->GetFontBaked(fontSize);
        if (!baked)
            return false;

        const float scale = (baked->Size > 0.0f) ? (fontSize / baked->Size) : 1.0f;
        float penX = 0.0f;
        float minX = FLT_MAX, minY = FLT_MAX;
        float maxX = -FLT_MAX, maxY = -FLT_MAX;
        bool hasVisible = false;

        const char* p = text;
        const char* end = text + std::strlen(text);
        while (p < end)
        {
            unsigned int codepoint = 0;
            const int bytes = ImTextCharFromUtf8(&codepoint, p, end);
            if (bytes <= 0) break;
            p += bytes;

            if (const ImFontGlyph* glyph = baked->FindGlyph(static_cast<ImWchar>(codepoint)))
            {
                if (glyph->Visible)
                {
                    minX = std::min(minX, penX + glyph->X0 * scale);
                    minY = std::min(minY, glyph->Y0 * scale);
                    maxX = std::max(maxX, penX + glyph->X1 * scale);
                    maxY = std::max(maxY, glyph->Y1 * scale);
                    hasVisible = true;
                }
                penX += glyph->AdvanceX * scale;
            }
        }
        if (!hasVisible)
            return false;
        outMin = ImVec2(minX, minY);
        outMax = ImVec2(maxX, maxY);
        return true;
    }
}

void EditorUI::DrawCenteredGlyph(ImDrawList* drawList, const ImVec2& rectMin, const ImVec2& rectMax,
    const char* text, ImU32 color, float fontSize)
{
    if (!drawList || !text || text[0] == '\0')
        return;
    ImFont* font = ImGui::GetFont();
    const float actualSize = (fontSize > 0.0f) ? fontSize : ImGui::GetFontSize();
    const ImVec2 boxCenter((rectMin.x + rectMax.x) * 0.5f, (rectMin.y + rectMax.y) * 0.5f);

    ImVec2 inkMin, inkMax;
    ImVec2 drawPos;
    if (MeasureVisualInkBounds(text, actualSize, inkMin, inkMax))
    {
        const ImVec2 inkCenter((inkMin.x + inkMax.x) * 0.5f, (inkMin.y + inkMax.y) * 0.5f);
        drawPos = ImVec2(std::floor(boxCenter.x - inkCenter.x + 0.5f), std::floor(boxCenter.y - inkCenter.y + 0.5f));
    }
    else
    {
        const ImVec2 textSize = font->CalcTextSizeA(actualSize, FLT_MAX, 0.0f, text);
        drawPos = ImVec2(std::floor(boxCenter.x - textSize.x * 0.5f + 0.5f), std::floor(boxCenter.y - textSize.y * 0.5f + 0.5f));
    }

    const ImVec4 clipRect(rectMin.x, rectMin.y, rectMax.x, rectMax.y);
    drawList->AddText(font, actualSize, drawPos, color, text, nullptr, 0.0f, &clipRect);
}

ImVec2 EditorUI::GetIconButtonSize(const char* icon, bool compact)
{
    if (compact)
    {
        const auto text = ImGui::CalcTextSize(icon);
        const float padding = std::min(ImGui::GetStyle().FramePadding.y, ImGui::GetFontSize() * 0.15f);
        return ImVec2(std::max(text.x, text.y) + padding * 2.0f, text.y + padding * 2.0f);
    }
    const auto text = ImGui::CalcTextSize(icon);
    const auto padding = IconPadding();
    const float side = std::max(ImGui::GetFrameHeight(),
        std::max(text.x + padding.x * 2.0f, text.y + padding.y * 2.0f));
    return ImVec2(side, side);
}

ImVec2 EditorUI::MeasureIconGrid(ImVec2 buttonSize, int count, float availableWidth)
{
    if (count <= 0) return ImVec2(0.0f, 0.0f);
    const auto spacing = ImGui::GetStyle().ItemSpacing;
    const int columns = std::clamp(static_cast<int>((std::max(0.0f, availableWidth) + spacing.x) /
        (buttonSize.x + spacing.x)), 1, count);
    const int rows = (count + columns - 1) / columns;
    return ImVec2(std::min(std::max(1.0f, availableWidth), columns * buttonSize.x + (columns - 1) * spacing.x),
        rows * buttonSize.y + (rows - 1) * spacing.y);
}

bool EditorUI::SmallIconButton(const char* id, const char* icon, const char* tooltipKey, bool enabled)
{
    IconButtonOptions options;
    options.Compact = true;
    options.Enabled = enabled;
    return IconButton(id, icon, tooltipKey, options);
}

void EditorUI::SameLineIfFits(float width)
{
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    const float next = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x;
    if (next + width <= right)
        ImGui::SameLine();
}

float EditorUI::GetLeadingItemWidth(float reservedWidth)
{
    const float availableWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float inlineWidth = availableWidth - reservedWidth;
    return inlineWidth >= ImGui::GetFrameHeight() * 4.0f ? inlineWidth : availableWidth;
}

bool EditorUI::IconButton(const char* id, const char* icon, const char* tooltipKey, const IconButtonOptions& options)
{
    const auto minimum = GetIconButtonSize(icon, options.Compact);
    const ImVec2 size(
        options.Size.x > 0.0f ? options.Size.x : minimum.x,
        options.Size.y > 0.0f ? options.Size.y : minimum.y);
    if (options.SameLine)
        SameLineIfFits(size.x);
    if (!options.NoWrap && ImGui::GetContentRegionAvail().x < size.x)
        ImGui::NewLine();
    // 버튼 하나의 최소 크기도 확보할 수 없으면 잘린 버튼이나 가로 스크롤 영역을 만들지 않는다.
    if (!options.NoWrap && ImGui::GetContentRegionAvail().x < size.x)
        return false;

    const std::string buttonId = std::string("###") + id;
    const float compactPadding = ImGui::GetFontSize() * 0.15f;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, options.Compact ? ImVec2(compactPadding, compactPadding) : IconPadding());
    ImGui::BeginDisabled(!options.Enabled);
    if (options.Active)
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button(buttonId.c_str(), size);
    if (options.Active)
        ImGui::PopStyleColor();

    EditorUI::DrawCenteredGlyph(ImGui::GetWindowDrawList(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
        icon, ImGui::GetColorU32(ImGuiCol_Text));

    if (tooltipKey && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        const auto tooltip = LOCAL(tooltipKey);
        if (options.ShortcutHint && options.ShortcutHint[0] != '\0')
            ImGui::SetTooltip("%s (%s)", tooltip.c_str(), options.ShortcutHint);
        else
            ImGui::SetTooltip("%s", tooltip.c_str());
    }
    ImGui::EndDisabled();
    ImGui::PopStyleVar();
    return pressed;
}

ImVec2 EditorUI::GetTextButtonSize(const char* text, const TextButtonOptions& options)
{
    const std::string display = BuildTextButtonDisplay(text, options.Icon);
    const ImVec2 textSize = ImGui::CalcTextSize(display.c_str());
    const ImVec2 padding = TextButtonPadding();
    const float naturalWidth = textSize.x + padding.x * 2.0f;
    const float width = std::max(naturalWidth, options.MinWidth);
    const float baseHeight = std::max(ImGui::GetFrameHeight(), textSize.y + padding.y * 2.0f);
    const float height = options.Height > 0.0f ? std::max(baseHeight, options.Height) : baseHeight;
    return ImVec2(width, height);
}

bool EditorUI::TextButtonRaw(const char* id, const char* text, const TextButtonOptions& options)
{
    const std::string display = BuildTextButtonDisplay(text, options.Icon);
    const ImVec2 fullTextSize = ImGui::CalcTextSize(display.c_str());
    const ImVec2 padding = TextButtonPadding();
    const float naturalWidth = fullTextSize.x + padding.x * 2.0f;
    const float baseHeight = std::max(ImGui::GetFrameHeight(), fullTextSize.y + padding.y * 2.0f);
    const float height = options.Height > 0.0f ? std::max(baseHeight, options.Height) : baseHeight;

    float width = std::max(naturalWidth, options.MinWidth);
    if (!options.FullWidth && options.SameLine)
        SameLineIfFits(width);

    const float availWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float limitWidth = (options.MaxWidth > 0.0f) ? std::min(availWidth, options.MaxWidth) : availWidth;
    if (options.FullWidth)
        width = limitWidth;
    else
        width = std::min(width, limitWidth);

    const float innerWidth = std::max(1.0f, width - padding.x * 2.0f);
    bool textClipped = false;
    const std::string rendered = EditorUI::EllipsizeText(display.c_str(), innerWidth, &textClipped);
    const ImVec2 renderedSize = ImGui::CalcTextSize(rendered.c_str());

    const std::string buttonId = (id && id[0] != '\0') ? (std::string("###") + id) : (std::string("##") + display);
    ImGui::BeginDisabled(!options.Enabled);

    int pushedColors = 0;
    if (options.Style == EButtonStyle::Danger)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.2f, 0.2f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.9f, 0.3f, 0.3f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.65f, 0.15f, 0.15f, 1.0f));
        pushedColors = 3;
    }
    else if (options.Style == EButtonStyle::Primary)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.48f, 0.82f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.59f, 0.98f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.06f, 0.53f, 0.98f, 1.0f));
        pushedColors = 3;
    }
    else if (options.Active)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        pushedColors = 1;
    }

    const bool pressed = ImGui::Button(buttonId.c_str(), ImVec2(width, height));

    if (pushedColors > 0)
        ImGui::PopStyleColor(pushedColors);

    const ImVec2 rectMin = ImGui::GetItemRectMin();
    const ImVec2 rectMax = ImGui::GetItemRectMax();
    const ImVec2 textPos(
        std::floor((rectMin.x + rectMax.x - renderedSize.x) * 0.5f + 0.5f),
        std::floor((rectMin.y + rectMax.y - renderedSize.y) * 0.5f + 0.5f));
    const ImVec4 clipRect(rectMin.x + padding.x * 0.5f, rectMin.y, rectMax.x - padding.x * 0.5f, rectMax.y);
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), textPos,
        ImGui::GetColorU32(ImGuiCol_Text), rendered.c_str(), nullptr, 0.0f, &clipRect);

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        std::string tooltip;
        if (options.TooltipText && options.TooltipText[0] != '\0')
            tooltip = options.TooltipText;
        else if (options.TooltipKey && options.TooltipKey[0] != '\0')
            tooltip = LOCAL(options.TooltipKey);
        else if (textClipped && !display.empty())
            tooltip = display;

        if (textClipped && !display.empty() && !tooltip.empty() && tooltip != display)
            tooltip = display + "\n" + tooltip;

        if (!tooltip.empty())
        {
            if (options.ShortcutHint && options.ShortcutHint[0] != '\0')
                ImGui::SetTooltip("%s (%s)", tooltip.c_str(), options.ShortcutHint);
            else
                ImGui::SetTooltip("%s", tooltip.c_str());
        }
        else if (options.ShortcutHint && options.ShortcutHint[0] != '\0')
        {
            ImGui::SetTooltip("%s", options.ShortcutHint);
        }
    }

    ImGui::EndDisabled();
    return pressed;
}

bool EditorUI::TextButton(const char* id, const char* labelKey, const TextButtonOptions& options)
{
    const std::string translated = (labelKey && labelKey[0] != '\0') ? LOCAL(labelKey) : std::string();
    return TextButtonRaw(id, translated.c_str(), options);
}

bool EditorUI::ToolbarLayout::Icon(const char* id, const char* icon, const char* tooltipKey, const IconButtonOptions& options)
{
    auto buttonOptions = options;
    buttonOptions.SameLine = m_HasItem;
    const bool pressed = EditorUI::IconButton(id, icon, tooltipKey, buttonOptions);
    m_HasItem = true;
    return pressed;
}

bool EditorUI::ToolbarLayout::Button(const char* id, const char* icon, const char* labelKey)
{
    TextButtonOptions options;
    options.Icon = icon;
    options.TooltipKey = labelKey;
    const std::string text = LOCAL(labelKey);
    const float width = EditorUI::GetTextButtonSize(text.c_str(), options).x;
    if (width > ImGui::GetContentRegionAvail().x)
        return Icon(id, icon, labelKey);
    options.SameLine = m_HasItem;
    m_HasItem = true;
    return EditorUI::TextButtonRaw(id, text.c_str(), options);
}

void EditorUI::ToolbarLayout::SetNextItemWidth(float preferredWidth)
{
    const float width = std::min(preferredWidth, std::max(1.0f, ImGui::GetContentRegionAvail().x));
    if (m_HasItem)
        EditorUI::SameLineIfFits(width);
    ImGui::SetNextItemWidth(width);
    m_HasItem = true;
}

void EditorUI::ToolbarLayout::Text(const char* text, bool disabled)
{
    const float width = ImGui::CalcTextSize(text).x;
    if (m_HasItem)
        EditorUI::SameLineIfFits(width);
    if (disabled)
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    if (disabled)
        ImGui::PopStyleColor();
    m_HasItem = true;
}

void EditorUI::EmptyState(const char* messageKey)
{
    const auto message = LOCAL(messageKey);
    const auto available = ImGui::GetContentRegionAvail();
    const float wrapWidth = std::max(1.0f, std::min(available.x, ImGui::GetFontSize() * 32.0f));
    const auto size = ImGui::CalcTextSize(message.c_str(), nullptr, false, wrapWidth);
    auto cursor = ImGui::GetCursorPos();
    cursor.x += std::max(0.0f, (available.x - size.x) * 0.5f);
    cursor.y += std::max(0.0f, (available.y - size.y) * 0.5f);
    ImGui::SetCursorPos(cursor);
    ImGui::PushTextWrapPos(cursor.x + wrapWidth);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextUnformatted(message.c_str());
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}

bool EditorUI::SearchBar(const char* id, char* buffer, size_t bufferSize, const char* hintKey)
{
    return EditorUI::DrawSearchBar(id, buffer, bufferSize, hintKey).Changed;
}

EditorUI::SearchBarResult EditorUI::DrawSearchBar(const char* id, char* buffer, size_t bufferSize,
    const char* hintKey, const SearchBarOptions& options)
{
    EditorUI::SearchBarResult result;
    if (!buffer || bufferSize == 0)
        return result;

    const std::string previousText(buffer);
    const float availableWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float width = options.Width > 0.0f ? std::min(options.Width, availableWidth) : availableWidth;

    const float frameHeight = ImGui::GetFrameHeight();
    const float buttonSize = frameHeight;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float iconWidth = ImGui::CalcTextSize(ICON_FA_MAGNIFYING_GLASS).x;
    const bool showIcon = width >= buttonSize * 3.0f + iconWidth + spacing * 2.0f;
    const bool showClear = width >= buttonSize + spacing + ImGui::GetFontSize();

    // 4.0px 안전 마진을 두어 DPI 스케일링/픽셀 스냅 오차 발생 시에도 버튼 폭이 보장되도록 설정
    const float reservedForClear = showClear ? (buttonSize + spacing + 4.0f) : 0.0f;
    const float reservedForIcon = showIcon ? (iconWidth + spacing) : 0.0f;
    const float inputWidth = std::max(1.0f, width - reservedForClear - reservedForIcon);
    ImGui::PushID(id);
    ImGui::BeginGroup();
    if (showIcon)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(ICON_FA_MAGNIFYING_GLASS);
        ImGui::SameLine();
    }
    const ImGuiID inputId = ImGui::GetID("##SearchInput");
    const bool clearOnEscape = ImGui::GetActiveID() == inputId &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
        Engine::InputManager::Get().IsKeyButtonDown(Engine::EKeyCode::Escape);
    if (options.FocusOnDraw)
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(inputWidth);
    result.Submitted = ImGui::InputTextWithHint("##SearchInput", LOCAL_CSTR(hintKey), buffer, bufferSize,
        ImGuiInputTextFlags_EscapeClearsAll | ImGuiInputTextFlags_EnterReturnsTrue);
    if (clearOnEscape)
    {
        buffer[0] = '\0';
        result.Cleared = true;
        result.Submitted = false;
        if (ImGui::GetActiveID() == inputId)
            ImGui::ClearActiveID();
    }
    if (showClear)
    {
        ImGui::SameLine(0.0f, spacing);
        IconButtonOptions clearOptions;
        clearOptions.Enabled = (buffer[0] != '\0');
        clearOptions.SameLine = false; // 수동으로 SameLine을 불렀으므로 내부 SameLineIfFits 비활성화
        clearOptions.NoWrap = true;   // [핵심] 검색바 내 인라인 요소이므로 강제 개행 원천 차단
        clearOptions.Compact = true;
        clearOptions.Size = ImVec2(buttonSize, buttonSize);
        if (IconButton("ClearSearch", ICON_FA_XMARK, "EditorCommon.Clear", clearOptions))
        {
            buffer[0] = '\0';
            result.Cleared = true;
        }
    }
    ImGui::EndGroup();
    ImGui::PopID();
    result.Changed = (previousText != buffer);
    return result;
}

bool EditorUI::BeginSettingsTable(const char* id, int columns, ImGuiTableFlags flags, const TableStyle& style)
{
    if (style.Resizable)
        flags |= ImGuiTableFlags_Resizable;

    const float fontSize = ImGui::GetFontSize();
    const ImVec2 padding(fontSize * style.PaddingXInFontUnits, fontSize * style.PaddingYInFontUnits);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, padding);

    if (!ImGui::BeginTable(id, columns, flags))
    {
        ImGui::PopStyleVar();
        return false;
    }

    return true;
}

void EditorUI::EndSettingsTable()
{
    ImGui::EndTable();
    ImGui::PopStyleVar();
}

bool EditorUI::BeginPropertyTable(const char* id, const PropertyTableStyle& style)
{
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_SizingStretchProp;
    if (!EditorUI::BeginSettingsTable(id, 2, flags, style))
        return false;

    ImGuiTable* table = ImGui::GetCurrentTable();
    const float usableWidth = table->WorkRect.GetWidth() - table->OuterPaddingX * 2.0f -
        table->CellPaddingX * 4.0f - table->CellSpacingX1 - table->CellSpacingX2;
    const float minValueWidth = std::min(ImGui::GetFrameHeight() * 4.0f, usableWidth * 0.5f);
    const float maxLabelWidth = std::max(1.0f, usableWidth - minValueWidth);
    const float labelWidth = style.Resizable ? style.LabelWidth : std::min(style.LabelWidth, maxLabelWidth);
    ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
    ImGui::TableSetupColumn("##Widget", ImGuiTableColumnFlags_WidthStretch);

    auto& label = table->Columns[0];
    const float requestedWidth = label.WidthRequest;
    if (requestedWidth > maxLabelWidth)
    {
        // Clamp this layout without losing the user's preferred width when the panel grows again.
        label.WidthRequest = maxLabelWidth;
        ImGui::TableUpdateLayout(table);
        label.WidthRequest = requestedWidth;
    }
    return true;
}

void EditorUI::EndPropertyTable()
{
    EditorUI::EndSettingsTable();
}

namespace
{
    std::string TruncateTextWithEllipsis(const char* text, float maxWidth, bool& outClipped)
    {
        outClipped = false;
        if (!text || text[0] == '\0')
            return {};
        if (maxWidth <= 0.0f || ImGui::CalcTextSize(text).x <= maxWidth + 0.5f)
            return text;

        outClipped = true;
        constexpr const char* kEllipsis = "...";
        const float ellipsisWidth = ImGui::CalcTextSize(kEllipsis).x;
        if (maxWidth <= ellipsisWidth)
            return kEllipsis;

        const float targetWidth = maxWidth - ellipsisWidth;
        const size_t len = std::strlen(text);
        size_t bestEnd = 0;
        size_t pos = 0;
        while (pos < len)
        {
            const unsigned char c = static_cast<unsigned char>(text[pos]);
            size_t charLen = 1;
            if ((c & 0x80u) == 0u) charLen = 1;
            else if ((c & 0xE0u) == 0xC0u) charLen = 2;
            else if ((c & 0xF0u) == 0xE0u) charLen = 3;
            else if ((c & 0xF8u) == 0xF0u) charLen = 4;

            const size_t nextPos = std::min(pos + charLen, len);
            if (ImGui::CalcTextSize(text, text + nextPos).x > targetWidth)
                break;
            bestEnd = nextPos;
            pos = nextPos;
        }

        std::string result(text, bestEnd);
        result += kEllipsis;
        return result;
    }
}

std::string EditorUI::EllipsizeText(const char* text, float maxWidth, bool* outClipped)
{
    bool clipped = false;
    std::string result = TruncateTextWithEllipsis(text, maxWidth, clipped);
    if (outClipped)
        *outClipped = clipped;
    return result;
}

void EditorUI::TextEllipsis(const char* text, float maxWidth, const char* tooltipDetail)
{
    if (!text) text = "";
    const float availWidth = (maxWidth > 0.0f) ? maxWidth : ImGui::GetContentRegionAvail().x;
    bool isClipped = false;
    const std::string display = TruncateTextWithEllipsis(text, availWidth, isClipped);
    const bool hasDetail = tooltipDetail != nullptr && tooltipDetail[0] != '\0';

    ImGui::TextUnformatted(display.c_str());
    if ((isClipped || hasDetail) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);
        if (isClipped) ImGui::TextUnformatted(text);
        if (isClipped && hasDetail) ImGui::Separator();
        if (hasDetail) ImGui::TextDisabled("%s", tooltipDetail);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void EditorUI::TextEllipsisDisabled(const char* text, float maxWidth, const char* tooltipDetail)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    TextEllipsis(text, maxWidth, tooltipDetail);
    ImGui::PopStyleColor();
}

void EditorUI::TextEllipsisColored(const ImVec4& color, const char* text, float maxWidth, const char* tooltipDetail)
{
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    TextEllipsis(text, maxWidth, tooltipDetail);
    ImGui::PopStyleColor();
}

void EditorUI::TextWrappedDisabled(const char* text)
{
    if (!text) text = "";
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void EditorUI::TextWrappedColored(const ImVec4& color, const char* text)
{
    if (!text) text = "";
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void EditorUI::ReadOnlyTextField(const char* id, const char* text, float width)
{
    if (!text) text = "";
    const float availWidth = (width > 0.0f) ? width : ImGui::GetContentRegionAvail().x;
    const float framePaddingX = ImGui::GetStyle().FramePadding.x * 2.0f;
    const bool isClipped = ImGui::CalcTextSize(text).x > std::max(1.0f, availWidth - framePaddingX);

    std::string buffer(text);
    ImGui::SetNextItemWidth(width);
    ImGui::InputText(id, buffer.data(), buffer.size() + 1, ImGuiInputTextFlags_ReadOnly);

    if (isClipped && ImGui::IsItemHovered() && !ImGui::IsItemActive())
    {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void EditorUI::PropertyLabel(const char* text, const char* detail, float reservedRightWidth)
{
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);

    const float availWidth = std::max(1.0f, ImGui::GetContentRegionAvail().x - reservedRightWidth);
    ImGui::AlignTextToFramePadding();
    EditorUI::TextEllipsis(text, availWidth, detail);
}

void EditorUI::PropertyValue()
{
    ImGui::TableSetColumnIndex(1);
}

void EditorUI::PropertyRow(const char* labelKey)
{
    EditorUI::PropertyLabel(LOCAL_CSTR(labelKey));
    EditorUI::PropertyValue();
}

EditorUI::PropertyTableStyle EditorUI::InspectorPropertyTableStyle()
{
    EditorUI::PropertyTableStyle style;
    style.LabelWidth = ImGui::GetFontSize() * 9.0f;
    style.PaddingXInFontUnits = 0.3f;
    style.PaddingYInFontUnits = 0.15f;
    return style;
}

void EditorUI::LoadingSpinner(const char* id, float radius, float thickness, ImU32 color)
{
    ImGui::PushID(id);
    const float diameter = radius * 2.0f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(diameter, diameter));

    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec2 center(pos.x + radius, pos.y + radius);
    const float drawRadius = std::max(1.0f, radius - thickness * 0.5f);

    const ImU32 arcColor = color != 0 ? color : ImGui::GetColorU32(ImGuiCol_PlotHistogram);
    const ImU32 trackColor = ImGui::GetColorU32(ImGuiCol_FrameBgActive, 0.55f);

    drawList->AddCircle(center, drawRadius, trackColor, 24, thickness);

    const float t = static_cast<float>(ImGui::GetTime());
    const float startAngle = t * 5.0f;
    const float sweep = 1.6f + 1.2f * (0.5f + 0.5f * std::sin(t * 2.5f));
    drawList->PathClear();
    drawList->PathArcTo(center, drawRadius, startAngle, startAngle + sweep, 20);
    drawList->PathStroke(arcColor, 0, thickness);
    ImGui::PopID();
}