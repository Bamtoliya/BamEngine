#include "RingMenuSettingsWidget.h"
#include "EditorUI.h"
#include "IconsFontAwesome7.h"
#include "ImGuiManager.h"
#include "LocalizationManager.h"
#include "RingMenuConfig.h"
#include "RingMenuOverlay.h"
#include "ShortcutManager.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

BEGIN(Editor)

namespace
{
    struct RingMenuCommandOption
    {
        std::string CommandId;
        std::string DisplayLabel;
        std::string SearchText;
    };

    std::string RingMenuFormatSlotClockLabel(std::size_t index, std::size_t total)
    {
        if (total == 0)
            return "#1";
        const int totalMinutes = static_cast<int>(std::lround((static_cast<double>(index) * 720.0) / static_cast<double>(total))) % 720;
        int hour = totalMinutes / 60;
        const int minute = totalMinutes % 60;
        if (hour == 0)
            hour = 12;

        char buf[32];
        std::snprintf(buf, sizeof(buf), "#%zu (%02d:%02d)", index + 1, hour, minute);
        return buf;
    }

    std::string RingMenuDescribeCommand(const RingMenuConfig& config, const std::string& commandId)
    {
        if (commandId.empty())
            return LOCAL("RingMenu.EmptySlot");

        if (RingMenuConfig::IsSubRingCommand(commandId))
        {
            const std::string subId = RingMenuConfig::ExtractSubRingId(commandId);
            const auto* def = config.FindDefinition(subId);
            const std::string title = def ? LOCAL(def->TitleKey) : subId;
            return std::string("[") + LOCAL("RingMenu.SubRingTag") + "] " + title;
        }

        for (const auto& info : RingMenuOverlay::GetBuiltInCommands())
        {
            if (commandId == info.Id)
                return LOCAL(info.LabelKey);
        }

        if (ShortcutManager::IsCreated())
        {
            if (const auto* action = ShortcutManager::Get().FindAction(commandId))
            {
                const std::string name = action->DisplayNameKey.empty() ? action->Id : LOCAL(action->DisplayNameKey);
                if (!action->CategoryKey.empty())
                    return LOCAL(action->CategoryKey) + " : " + name;
                return name;
            }
        }
        return commandId;
    }

    std::vector<RingMenuCommandOption> RingMenuBuildCommandOptions(const RingMenuConfig& config, std::string_view editingRingId)
    {
        std::vector<RingMenuCommandOption> options;

        // 1. 빈 슬롯
        {
            const std::string emptyLabel = LOCAL("RingMenu.EmptySlot");
            options.push_back({ "", emptyLabel, emptyLabel + " empty none" });
        }

        // 2. 서브링 항목 (자기 자신 제외해 순환 방지)
        const std::string subTag = LOCAL("RingMenu.SubRingTag");
        for (const auto& def : config.GetDefinitions())
        {
            if (def.Id == editingRingId || !def.IsSubRing)
                continue;
            const std::string cmdId = RingMenuConfig::MakeSubRingCommand(def.Id);
            const std::string title = LOCAL(def.TitleKey);
            const std::string label = "[" + subTag + "] " + title;
            options.push_back({ cmdId, label, label + " " + def.Id });
        }

        // 3. 내장 시각화 명령
        for (const auto& info : RingMenuOverlay::GetBuiltInCommands())
        {
            const std::string cat = LOCAL(info.CategoryKey);
            const std::string name = LOCAL(info.LabelKey);
            const std::string label = cat + " : " + name;
            options.push_back({ info.Id, label, label + " " + info.Id });
        }

        // 4. ShortcutManager 정식 액션 (링메뉴 호출 자체는 제외)
        if (ShortcutManager::IsCreated())
        {
            std::vector<RingMenuCommandOption> actionOpts;
            for (const auto& [id, action] : ShortcutManager::Get().GetActions())
            {
                if (id == "Editor.RingMenu")
                    continue;
                const std::string cat = action.CategoryKey.empty() ? LOCAL("EditorCommon.General") : LOCAL(action.CategoryKey);
                const std::string name = action.DisplayNameKey.empty() ? id : LOCAL(action.DisplayNameKey);
                const std::string label = cat + " : " + name;
                actionOpts.push_back({ id, label, label + " " + id });
            }
            std::sort(actionOpts.begin(), actionOpts.end(),
                [](const RingMenuCommandOption& a, const RingMenuCommandOption& b) { return a.DisplayLabel < b.DisplayLabel; });
            options.insert(options.end(),
                std::make_move_iterator(actionOpts.begin()), std::make_move_iterator(actionOpts.end()));
        }

        return options;
    }

    bool RingMenuContainsCaseInsensitive(std::string_view haystack, std::string_view needle)
    {
        if (needle.empty())
            return true;
        auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
            [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            });
        return it != haystack.end();
    }
}

void RingMenuSettingsWidget::Draw(const ImGuiTextFilter& searchFilter)
{
    ImGui::TextUnformatted(LOCAL_CSTR("Settings.CategoryRingMenu"));
    ImGui::Separator();
    ImGui::Spacing();

    if (!ImGuiManager::IsCreated())
        return;

    auto& config = ImGuiManager::Get().GetRingMenuConfig();
    const auto& defs = config.GetDefinitions();
    if (defs.empty())
        return;

    if (!config.FindDefinition(m_SelectedRingId))
        m_SelectedRingId = defs.front().Id;

    // 1. 호출 단축키 안내 및 초기화 버튼
    const char* shortcutHint = ShortcutManager::IsCreated() ? ShortcutManager::Get().GetShortcutHint("Editor.RingMenu") : nullptr;
    const std::string hintText = (shortcutHint && shortcutHint[0] != '\0') ? shortcutHint : LOCAL("EditorCommon.None");
    EditorUI::TextWrappedDisabled(LOCAL_FMT("RingMenu.SettingsHint", hintText).c_str());
    ImGui::Spacing();

    const bool currentModified = config.IsModified(m_SelectedRingId);
    EditorUI::TextButtonOptions resetCurrentOpt;
    resetCurrentOpt.Enabled = currentModified;
    if (EditorUI::TextButton("ResetCurrentRingBtn", "RingMenu.ResetCurrent", resetCurrentOpt))
    {
        config.ResetRing(m_SelectedRingId);
        config.SaveToFile();
    }

    EditorUI::TextButtonOptions resetAllOpt;
    resetAllOpt.SameLine = true;
    if (EditorUI::TextButton("ResetAllRingsBtn", "RingMenu.ResetAll", resetAllOpt))
    {
        config.ResetAll();
        config.SaveToFile();
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // 2. 편집할 링 선택 + 슬롯 추가
    const auto* selectedDef = config.FindDefinition(m_SelectedRingId);
    const std::string currentRingLabel = selectedDef
        ? (LOCAL(selectedDef->TitleKey) + (currentModified ? " *" : ""))
        : m_SelectedRingId;

    std::vector<std::string> slots = config.GetSlots(m_SelectedRingId);
    const bool canAddSlot = slots.size() < RingMenuConfig::MaxSlots;

    EditorUI::TextButtonOptions addSlotOpt;
    addSlotOpt.Icon = ICON_FA_PLUS;
    addSlotOpt.Enabled = canAddSlot;
    const float addBtnWidth = EditorUI::GetTextButtonSize(LOCAL_CSTR("RingMenu.AddSlot"), addSlotOpt).x;
    const float labelWidth = ImGui::CalcTextSize(LOCAL_CSTR("RingMenu.SelectRing")).x;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    const float comboWidth = std::max(ImGui::GetFontSize() * 10.0f,
        ImGui::GetContentRegionAvail().x - labelWidth - addBtnWidth - spacing * 2.0f);

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(LOCAL_CSTR("RingMenu.SelectRing"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(comboWidth);
    if (ImGui::BeginCombo("##RingMenuSelectCombo", currentRingLabel.c_str()))
    {
        for (const auto& def : defs)
        {
            const bool isSelected = (def.Id == m_SelectedRingId);
            const std::string itemLabel = LOCAL(def.TitleKey) + (config.IsModified(def.Id) ? " *" : "");
            if (ImGui::Selectable(itemLabel.c_str(), isSelected))
            {
                m_SelectedRingId = def.Id;
                m_PickerOpenedSlot = -1;
                m_PickerSearch[0] = '\0';
            }
            if (isSelected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine();
    if (EditorUI::TextButton("RingMenuAddSlotBtn", "RingMenu.AddSlot", addSlotOpt))
    {
        slots.emplace_back();
        config.SetSlots(m_SelectedRingId, slots);
        config.SaveToFile();
        return;
    }

    ImGui::Spacing();

    // 3. 슬롯 목록 편집 테이블
    const auto commandOptions = RingMenuBuildCommandOptions(config, m_SelectedRingId);
    constexpr ImGuiTableFlags tableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    const float fontSize = ImGui::GetFontSize();
    const float actionBtnW = EditorUI::GetIconButtonSize(ICON_FA_ARROW_UP, true).x;
    const float orderColWidth = actionBtnW * 3.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f + fontSize * 0.8f;

    bool dirty = false;
    if (EditorUI::BeginSettingsTable("RingMenuSlotsTable", 3, tableFlags))
    {
        ImGui::TableSetupColumn(LOCAL_CSTR("RingMenu.ColSlot"), ImGuiTableColumnFlags_WidthFixed, fontSize * 7.2f);
        ImGui::TableSetupColumn(LOCAL_CSTR("RingMenu.ColCommand"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(LOCAL_CSTR("RingMenu.ColOrder"), ImGuiTableColumnFlags_WidthFixed, orderColWidth);
        ImGui::TableHeadersRow();

        int moveUpIndex = -1;
        int moveDownIndex = -1;
        int removeIndex = -1;

        for (std::size_t i = 0; i < slots.size(); ++i)
        {
            const std::string slotPosLabel = RingMenuFormatSlotClockLabel(i, slots.size());
            const std::string cmdDisplay = RingMenuDescribeCommand(config, slots[i]);

            if (!searchFilter.PassFilter(cmdDisplay.c_str()) &&
                !searchFilter.PassFilter(slots[i].c_str()) &&
                !searchFilter.PassFilter(slotPosLabel.c_str()))
            {
                continue;
            }

            ImGui::TableNextRow();
            ImGui::PushID(static_cast<int>(i));

            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(slotPosLabel.c_str());

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##SlotCommandCombo", cmdDisplay.c_str(), ImGuiComboFlags_HeightLarge))
            {
                if (m_PickerOpenedSlot != static_cast<int>(i))
                {
                    m_PickerOpenedSlot = static_cast<int>(i);
                    m_PickerSearch[0] = '\0';
                }

                EditorUI::SearchBarOptions searchOpt;
                searchOpt.FocusOnDraw = ImGui::IsWindowAppearing();
                EditorUI::DrawSearchBar("SlotCommandSearch", m_PickerSearch, sizeof(m_PickerSearch), "EditorCommon.Search", searchOpt);
                ImGui::Separator();

                const std::string_view query(m_PickerSearch);
                bool anyMatched = false;
                for (const auto& opt : commandOptions)
                {
                    if (!RingMenuContainsCaseInsensitive(opt.SearchText, query))
                        continue;

                    anyMatched = true;
                    const bool selected = (slots[i] == opt.CommandId);
                    ImGui::PushID(opt.CommandId.c_str());
                    if (ImGui::Selectable(opt.DisplayLabel.c_str(), selected))
                    {
                        slots[i] = opt.CommandId;
                        dirty = true;
                    }
                    if (selected)
                        ImGui::SetItemDefaultFocus();
                    ImGui::PopID();
                }

                if (!anyMatched)
                    EditorUI::TextWrappedDisabled(LOCAL_CSTR("RingMenu.NoSearchResults"));

                ImGui::EndCombo();
            }

            ImGui::TableNextColumn();
            const bool canMoveUp = (i > 0);
            const bool canMoveDown = (i + 1 < slots.size());
            const bool canRemove = (slots.size() > RingMenuConfig::MinSlots);

            if (EditorUI::SmallIconButton("SlotUp", ICON_FA_ARROW_UP, "EditorCommon.MoveUp", canMoveUp))
                moveUpIndex = static_cast<int>(i);
            ImGui::SameLine();
            if (EditorUI::SmallIconButton("SlotDown", ICON_FA_ARROW_DOWN, "EditorCommon.MoveDown", canMoveDown))
                moveDownIndex = static_cast<int>(i);
            ImGui::SameLine();
            if (EditorUI::SmallIconButton("SlotDelete", ICON_FA_TRASH, "EditorCommon.Delete", canRemove))
                removeIndex = static_cast<int>(i);

            ImGui::PopID();
        }

        EditorUI::EndSettingsTable();

        if (moveUpIndex > 0)
        {
            std::swap(slots[static_cast<std::size_t>(moveUpIndex)], slots[static_cast<std::size_t>(moveUpIndex - 1)]);
            dirty = true;
        }
        else if (moveDownIndex >= 0 && static_cast<std::size_t>(moveDownIndex + 1) < slots.size())
        {
            std::swap(slots[static_cast<std::size_t>(moveDownIndex)], slots[static_cast<std::size_t>(moveDownIndex + 1)]);
            dirty = true;
        }
        else if (removeIndex >= 0 && slots.size() > RingMenuConfig::MinSlots)
        {
            slots.erase(slots.begin() + removeIndex);
            dirty = true;
        }
    }

    if (dirty)
    {
        config.SetSlots(m_SelectedRingId, std::move(slots));
        config.SaveToFile();
    }
}

END
