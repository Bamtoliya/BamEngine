#pragma once

#include "EditorUI.h"
#include "Functions.h"
#include "LocalizationManager.h"
#include "Skeleton.h"
#include <archive/Unicode.h>
#include <fmt/format.h>
#include <imgui.h>
#include <imgui_stdlib.h>
#include <string>

namespace Editor
{
    struct BoneNameComboOptions
    {
        const char* NoneKey = "EditorCommon.None";               // 빈 이름일 때 표시할 로캘 키
        const char* MissingTooltipKey = "Inspector.BoneNameMissing"; // 스켈레톤에 없는 이름의 툴팁. nullptr이면 호출자가 안내한다.
    };

    inline bool IsMissingBoneName(const Engine::Skeleton* skeleton, const std::string& name)
    {
        return skeleton != nullptr && !name.empty() && !skeleton->GetBoneMap().contains(Engine::Unicode::Utf8ToWide(name));
    }

    // 스켈레톤의 본 이름을 검색해서 고르는 콤보. 값은 인덱스가 아니라 이름으로 저장한다(스켈레톤이 바뀌어도 마스크와 IK 설정이 유지되도록).
    // 스켈레톤이 없으면 고를 수 없으므로 읽기 전용으로만 보여 준다. 호출자가 텍스트 입력으로 대체할 수 있다.
    inline bool DrawBoneNameCombo(const char* id, std::string& name, const Engine::Skeleton* skeleton,
        const BoneNameComboOptions& options = {})
    {
        auto& localization = Engine::LocalizationManager::Get();
        if (skeleton == nullptr)
        {
            ImGui::BeginDisabled();
            ImGui::InputText(id, &name, ImGuiInputTextFlags_ReadOnly);
            ImGui::EndDisabled();
            return false;
        }

        const bool missing = IsMissingBoneName(skeleton, name);
        const std::string noneText = localization.GetText(options.NoneKey);
        const std::string& preview = name.empty() ? noneText : name;
        if (missing) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.25f, 1.0f));
        const bool open = ImGui::BeginCombo(id, preview.c_str(), ImGuiComboFlags_HeightLarge);
        if (missing) ImGui::PopStyleColor();
        if (!open)
        {
            if (missing && options.MissingTooltipKey != nullptr && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", fmt::format(fmt::runtime(localization.GetText(options.MissingTooltipKey)), name).c_str());
            return false;
        }

        // 한 번에 하나의 콤보만 열리므로 검색 버퍼를 공유한다.
        static char search[128]{};
        const bool appearing = ImGui::IsWindowAppearing();
        if (appearing) search[0] = '\0';
        EditorUI::DrawSearchBar("BoneNameSearch", search, sizeof(search), "Timeline.SearchBones", EditorUI::SearchBarOptions{ 0.0f, appearing });

        bool changed = false;
        const std::string filter = Engine::ToLowerStr(search);
        if (filter.empty() && ImGui::Selectable((noneText + "###BoneNone").c_str(), name.empty()) && !name.empty())
        {
            name.clear();
            changed = true;
        }

        // 목록이 열려 있는 동안에만 이름을 변환한다. 본이 수백 개여도 열린 프레임의 비용이다.
        const auto& bones = skeleton->GetBones();
        for (size_t i = 0; i < bones.size(); ++i)
        {
            const std::string boneName = Engine::Unicode::WideToUtf8(bones[i].Name);
            if (!filter.empty() && Engine::ToLowerStr(boneName).find(filter) == std::string::npos) continue;

            const bool selected = boneName == name;
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(boneName.c_str(), selected) && !selected)
            {
                name = boneName;
                changed = true;
            }
            if (selected && appearing) ImGui::SetScrollHereY();
            ImGui::PopID();
        }
        ImGui::EndCombo();
        return changed;
    }
}
