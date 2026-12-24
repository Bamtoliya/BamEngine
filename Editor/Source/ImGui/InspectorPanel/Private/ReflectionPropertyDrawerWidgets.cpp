#include "ReflectionPropertyDrawerInternal.h"
#include "CurveCanvasWidget.h"

namespace Editor::ReflectionDrawerDetail
{
#if defined(_WIN32)
    int CALLBACK CollectInstalledFont(const LOGFONTW* font, const TEXTMETRICW*, DWORD, LPARAM context)
    {
        if (font->lfFaceName[0] == L'@') return 1;
        auto& fonts = *reinterpret_cast<std::vector<std::string>*>(context);
        std::string name;
        if (Engine::Unicode::TryWideToUtf8(font->lfFaceName, name) && !name.empty() &&
            name.size() <= Engine::UITextComponent::MaxFontFamilyBytes)
            fonts.push_back(std::move(name));
        return 1;
    }
#endif

    std::vector<std::string> EnumerateInstalledFonts()
    {
        std::vector<std::string> fonts;
#if defined(_WIN32)
        if (HDC dc = CreateCompatibleDC(nullptr))
        {
            LOGFONTW query{};
            query.lfCharSet = DEFAULT_CHARSET;
            EnumFontFamiliesExW(dc, &query, CollectInstalledFont, reinterpret_cast<LPARAM>(&fonts), 0);
            DeleteDC(dc);
            std::ranges::sort(fonts);
            fonts.erase(std::unique(fonts.begin(), fonts.end()), fonts.end());
        }
#endif
        return fonts;
    }

    bool DrawInspectorFontFamily(std::string& value)
    {
        const auto preview = value.empty() ? LOCAL("Inspector.FontSystemDefault") : value;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (!ImGui::BeginCombo("##Value", preview.c_str(), ImGuiComboFlags_HeightLarge))
        {
            ImGui::SetItemTooltip("%s", LOCAL_CSTR("Inspector.FontCanvasPreview"));
            return false;
        }

        static char search[128]{};
        static std::vector<std::string> fonts;
        EditorUI::SearchBarOptions options;
        options.FocusOnDraw = ImGui::IsWindowAppearing();
        if (options.FocusOnDraw)
        {
            search[0] = '\0';
            fonts = EnumerateInstalledFonts();
        }
        EditorUI::DrawSearchBar("FontSearch", search, sizeof(search), "Inspector.SearchFont", options);
        ImGui::Separator();

        bool changed = false;
        if (ImGui::BeginChild("##FontFamilies", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 12.0f)))
        {
            if (ImGui::Selectable(LOCAL_LABEL("Inspector.FontSystemDefault").c_str(), value.empty()))
            {
                changed = !value.empty();
                value.clear();
                ImGui::CloseCurrentPopup();
            }

            const ImGuiTextFilter filter(search);
            for (const auto& name : fonts)
            {
                if (!filter.PassFilter(name.c_str())) continue;
                ImGui::PushID(name.c_str());
                if (ImGui::Selectable((name + "###Family").c_str(), name == value))
                {
                    changed = name != value;
                    value = name;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::EndCombo();
        return changed;
    }


    void DrawClippedStringTooltip(std::string_view text)
    {
        if (text.empty() || !ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) return;

        const float innerWidth = ImGui::GetItemRectSize().x - ImGui::GetStyle().FramePadding.x * 2.0f;
        if (ImGui::CalcTextSize(text.data(), text.data() + text.size()).x <= innerWidth) return;

        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }


    bool DrawFoliageVariantNodeCombo(std::wstring& value)
    {
        const auto* model = s_FoliageVariantModel;
        if (!model || !model->IsResident())
        {
            EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.FoliageNodeModelUnavailable"));
            return false;
        }

        const auto& nodes = model->GetNodes();
        const auto keyNode = std::ranges::find(nodes, value, &Engine::ModelNode::SourceNodeKey);
        const auto nameNode = std::ranges::find(nodes, value, &Engine::ModelNode::Name);
        const auto current = value.empty() ? nodes.end() : (keyNode != nodes.end() ? keyNode : nameNode);
        const std::string preview = current != nodes.end() && !current->Name.empty()
            ? Engine::Unicode::WideToUtf8(current->Name)
            : (value.empty() ? LOCAL("Inspector.FoliageNodeSelect") : Engine::Unicode::WideToUtf8(value));
        const float previewWidth = ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().FramePadding.x * 2.0f;
        const auto clippedPreview = EditorUI::EllipsizeText(preview.c_str(), (std::max)(0.0f, previewWidth));
        if (!ImGui::BeginCombo("##Value", clippedPreview.c_str(), ImGuiComboFlags_HeightLarge))
        {
            if (current == nodes.end() && !value.empty())
                ImGui::SetItemTooltip("%s", LOCAL_FMT("Inspector.FoliageNodeMissing", preview).c_str());
            else
                DrawClippedStringTooltip(preview);
            return false;
        }

        std::vector<Engine::ModelRenderPart> parts;
        if (model->BuildRenderParts(parts) != Engine::EResult::Success || parts.empty())
        {
            EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.FoliageNodeNoMatches"));
            ImGui::EndCombo();
            return false;
        }
        std::vector<bool> hasRenderableSubtree(nodes.size(), false);
        std::unordered_map<std::wstring_view, std::size_t> nameCounts;
        std::unordered_map<std::wstring_view, std::size_t> keyCounts;
        for (const auto& part : parts)
            hasRenderableSubtree[part.NodeIndex] = true;
        for (std::size_t i = nodes.size(); i-- > 0;)
        {
            const auto& node = nodes[i];
            if (!node.Name.empty()) ++nameCounts[node.Name];
            if (!node.SourceNodeKey.empty()) ++keyCounts[node.SourceNodeKey];
            if (hasRenderableSubtree[i] && node.ParentIndex >= 0)
                hasRenderableSubtree[static_cast<std::size_t>(node.ParentIndex)] = true;
        }

        static char search[128]{};
        const bool appearing = ImGui::IsWindowAppearing();
        if (appearing) search[0] = '\0';
        EditorUI::DrawSearchBar("FoliageNodeSearch", search, sizeof(search), "Inspector.FoliageNodeSearch", { 0.0f, appearing });
        const auto filter = Engine::ToLowerStr(search);
        bool changed = false;
        bool found = false;
        for (std::size_t i = 0; i < nodes.size(); ++i)
        {
            const auto& node = nodes[i];
            const bool uniqueKey = !node.SourceNodeKey.empty() && keyCounts[node.SourceNodeKey] == 1u;
            const bool uniqueName = !node.Name.empty() && nameCounts[node.Name] == 1u && !keyCounts.contains(node.Name);
            if (!hasRenderableSubtree[i] || (!uniqueKey && !uniqueName)) continue;

            const auto& key = uniqueKey ? node.SourceNodeKey : node.Name;
            std::wstring path = node.Name.empty() ? key : node.Name;
            for (auto parent = node.ParentIndex; parent >= 0; parent = nodes[static_cast<std::size_t>(parent)].ParentIndex)
                path = nodes[static_cast<std::size_t>(parent)].Name + L" / " + path;
            auto label = Engine::Unicode::WideToUtf8(path);
            if (!node.Name.empty() && nameCounts[node.Name] > 1u)
                label = fmt::format("{} [{}]", label, i);
            if (!filter.empty() && Engine::ToLowerStr(label).find(filter) == std::string::npos) continue;

            found = true;
            ImGui::PushID(static_cast<int>(i));
            const auto clippedLabel = EditorUI::EllipsizeText(label.c_str(), ImGui::GetContentRegionAvail().x) + "###Node";
            if (ImGui::Selectable(clippedLabel.c_str(), current != nodes.end() && &*current == &node) && value != key)
            {
                value = key;
                changed = true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", label.c_str());
            ImGui::PopID();
        }
        if (!found) EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.FoliageNodeNoMatches"));
        ImGui::EndCombo();
        return changed;
    }

    bool DrawInspectorText(std::string& value, bool readOnly)
    {
        if (readOnly) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        const ImGuiInputTextFlags flags = readOnly ? ImGuiInputTextFlags_ReadOnly : ImGuiInputTextFlags_None;
        const bool edited = ImGui::InputText("##Value", &value, flags);
        if (readOnly) ImGui::PopStyleColor();
        DrawClippedStringTooltip(value);
        return !readOnly && edited;
    }

    bool DrawInspectorText(std::wstring& value, bool readOnly)
    {
        std::string text;
        if (!Engine::Unicode::TryWideToUtf8(value, text)) return false;
        if (!DrawInspectorText(text, readOnly)) return false;
        return Engine::Unicode::TryUtf8ToWide(text, value);
    }

    bool DrawInspectorPath(std::filesystem::path& value, bool readOnly)
    {
        std::string text = Engine::PathToUtf8(value);
        if (!DrawInspectorText(text, readOnly)) return false;
        value = Engine::Utf8ToPath(text);
        return true;
    }


    bool DrawInspectorEnumValue(const reflection::Metadata& propMetadata, const reflection::EnumInfo& enumeration,
        const reflection::ValueView& current, bool canEdit,
        const std::function<bool(const reflection::EnumValue&)>& onCommit)
    {
        const auto value = enumeration.ReadValue(current);
        if (!value) return false;
        const auto bits = std::visit([](auto number) { return static_cast<std::uint64_t>(number); }, *value);
        auto candidate = bits;
        const auto* entry = enumeration.FindEntryByValue(*value);
		const auto enumText = [&](const std::string& name)
		{
			const auto key = enumeration.QualifiedName + "." + name;
			const auto localized = Editor::LocalizeInspectorText(key);
			// QualifiedName.Name 키가 등록되어 있으면 해당 번역을 쓰고, 없으면 C++ 식별자 이름(name)을 그대로 반환
			return localized == key ? name : localized;
		};
        // HiddenEntries에 '|'로 나열한 항목은 값은 유지하고 표시만 하지 않는다.
        const auto hiddenEntries = "|" + Editor::InspectorMetadataText(propMetadata, "HiddenEntries") + "|";
        const auto isHiddenEntry = [&](const std::string& name) { return hiddenEntries.find("|" + name + "|") != std::string::npos; };
        std::string label = entry ? enumText(entry->Name) : std::to_string(bits);
        const auto* metadata = enumeration.Metadata.Find("Bitmask");
        const auto* flag = metadata ? std::get_if<bool>(metadata) : nullptr;
        if (!entry && flag && *flag)
        {
            label.clear();
            std::uint64_t covered = 0;
            for (const auto& item : enumeration.Entries)
            {
                const auto mask = std::visit([](auto number) { return static_cast<std::uint64_t>(number); }, item.Value);
                if (!mask || (mask & (mask - 1)) || (bits & mask) != mask) continue;
                covered |= mask;
                if (isHiddenEntry(item.Name)) continue;
                if (!label.empty()) label += " | ";
                label += enumText(item.Name);
            }
            if (covered != bits || label.empty())
            {
                if (!label.empty()) label += " | ";
                label += std::to_string(bits & ~covered);
            }
        }
        bool changed = false;
        ImGui::BeginDisabled(!canEdit);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##Value", label.c_str()))
        {
            for (const auto& item : enumeration.Entries)
            {
                if (isHiddenEntry(item.Name)) continue;
                const auto mask = std::visit([](auto number) { return static_cast<std::uint64_t>(number); },
                    item.Value);
                bool selected = flag && *flag ? (mask == 0 ? candidate == 0 : (candidate & mask) == mask) :
                    candidate == mask;
                const auto text = enumText(item.Name);
                ImGui::PushID(item.Name.c_str());
                if (flag && *flag)
                {
                    if (ImGui::Checkbox(text.c_str(), &selected))
                    {
                        candidate = mask == 0 ? 0 : selected ? candidate | mask : candidate & ~mask;
                        changed = true;
                    }
                }
                else if (ImGui::Selectable(text.c_str(), selected)) { candidate = mask; changed = true; }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (!canEdit || !changed || bits == candidate) return false;
        const reflection::EnumValue edited = std::holds_alternative<std::int64_t>(*value) ?
            reflection::EnumValue(static_cast<std::int64_t>(candidate)) : reflection::EnumValue(candidate);
        return onCommit(edited);
    }

    bool DrawInspectorEnum(const reflection::PropertyInfo& property, const reflection::ObjectView& object,
        const reflection::EnumInfo& enumeration, const reflection::ValueView& current, bool canEdit)
    {
        return DrawInspectorEnumValue(property.Metadata, enumeration, current, canEdit,
            [&](const reflection::EnumValue& edited)
            {
                return property.TryWriteEnumValue(object, edited) == reflection::PropertyAccessError::None;
            });
    }


	// FloatCurve 전용 인스펙터 필드 편집기. 공용 CurveCanvasWidget에 위임한다.
	bool DrawFloatCurveField(Engine::FloatCurve& curve)
	{
		ImGuiStorage* storage = ImGui::GetStateStorage();
		const ImGuiID selectionId = ImGui::GetID("##CurveSelection");
		int selected = storage->GetInt(selectionId, -1);
		if (selected >= static_cast<int>(curve.keys.size())) selected = -1;

		EditorUI::CurveCanvasOptions options{};
		options.Compact = true;
		options.ShowFillSilhouette = false;
		options.ShowAxisLabels = false;
		options.ShowTangentHandles = false;
		const float width = std::max(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() + 8.0f);
		const float height = ImGui::GetFrameHeight() * 5.0f;
		bool changed = EditorUI::DrawCurveCanvas("##InspectorCurveGraph", curve, selected, ImVec2(width, height), options);
		changed |= EditorUI::DrawCurveKeyDetailEditor("##InspectorCurveKey", curve, selected);
		storage->SetInt(selectionId, selected);
		return changed;
	}


	bool DrawInspectorEntityPicker(entt::entity& value, bool canEdit, bool hasMissingReference)
	{
		bool changed = false;
		Engine::Scene* scene = Engine::SceneManager::Get().GetCurrentScene();
		if (!scene) return false;
		auto& world = scene->GetRegistry();
		// 1. 현재 할당된 엔티티 이름 결정
		std::string displayName = hasMissingReference ? LOCAL("Inspector.EntityUnavailable") : LOCAL("EditorCommon.None");
		if (value != entt::null && world.valid(value))
		{
			if (const auto* nameComp = world.try_get<Engine::NameComponent>(value))
				displayName = fmt::format("[Entity] {}", Engine::Unicode::WideToUtf8(nameComp->name));
			else
				displayName = fmt::format("[Entity] ID: {}", entt::to_integral(value));
		}
		// 우측 테두리 잘림 방지를 위한 여백 및 버튼 크기 계산
		const float itemSpacing = ImGui::GetStyle().ItemSpacing.x;
		const float clearBtnSize = ImGui::GetFrameHeight(); // 프레임 높이에 맞춘 정사각형 버튼
		const float rightPadding = 4.0f;                    // 테이블 셀 우측 경계선과의 안전 여백
		const float availWidth = ImGui::GetContentRegionAvail().x;

		const bool showClearBtn = (value != entt::null || hasMissingReference) && canEdit;
		const float buttonWidth = showClearBtn
			? std::max(20.0f, availWidth - clearBtnSize - itemSpacing - rightPadding)
			: std::max(20.0f, availWidth - rightPadding);

		EditorUI::TextButtonOptions entityBtnOptions;
		entityBtnOptions.FullWidth = true;
		entityBtnOptions.MaxWidth = buttonWidth;
		if (EditorUI::TextButtonRaw("SelectEntityBtn", displayName.c_str(), entityBtnOptions))
		{
			if (canEdit) ImGui::OpenPopup("SelectEntityPopup");
		}

		// 2. HierarchyPanel 드래그 앤 드롭 수신 ("BAM_HIERARCHY_ENTITY")
		if (canEdit && ImGui::BeginDragDropTarget())
		{
			if (const auto* payload = ImGui::AcceptDragDropPayload("BAM_HIERARCHY_ENTITY"))
			{
				struct EntityDragPayload
				{
					Engine::Scene* Scene = nullptr;
					entt::entity Entity = entt::null;
					std::uint64_t PersistentId = 0;
				};
				if (payload->DataSize == sizeof(EntityDragPayload))
				{
					EntityDragPayload source{};
					std::memcpy(&source, payload->Data, sizeof(source));
					if (source.Scene == scene && world.valid(source.Entity))
					{
						value = source.Entity;
						changed = true;
					}
				}
			}
			ImGui::EndDragDropTarget();
		}

		// 3. 할당 해제 (Clear 'X') 버튼
		if (showClearBtn)
		{
			ImGui::SameLine();
			EditorUI::IconButtonOptions clearOptions;
			clearOptions.Compact = true;
			clearOptions.NoWrap = true;
			clearOptions.Size = ImVec2(clearBtnSize, clearBtnSize);
			if (EditorUI::IconButton("ClearEntity", ICON_FA_XMARK, "EditorCommon.Clear", clearOptions))
			{
				value = entt::null;
				changed = true;
			}
		}
		// 4. 클릭 시 엔티티 검색 및 선택 팝업 (크기 제한 및 내부 스크롤 영역 확보)
		ImGui::SetNextWindowSizeConstraints(ImVec2(260.0f, 160.0f), ImVec2(400.0f, 360.0f));
		ImGui::SetNextWindowSize(ImVec2(280.0f, 260.0f), ImGuiCond_Appearing);
		if (ImGui::BeginPopup("SelectEntityPopup"))
		{
			static char searchBuffer[128] = "";
			EditorUI::SearchBarOptions searchOptions;
			searchOptions.FocusOnDraw = ImGui::IsWindowAppearing();
			if (searchOptions.FocusOnDraw)
				searchBuffer[0] = '\0';
			EditorUI::DrawSearchBar("EntitySearch", searchBuffer, sizeof(searchBuffer), "Inspector.SearchEntity", searchOptions);
			ImGui::Separator();

			// 상단 검색창은 고정하고, 하단 목록만 스크롤되도록 Child 윈도우 구성
			if (ImGui::BeginChild("##EntityScrollRegion", ImVec2(0.0f, 0.0f), false, ImGuiWindowFlags_None))
			{
				if (ImGui::Selectable(LOCAL_LABEL("EditorCommon.None").c_str(), value == entt::null))
				{
					value = entt::null;
					changed = true;
					searchBuffer[0] = '\0';
					ImGui::CloseCurrentPopup();
				}

				auto view = world.view<entt::entity>();
				for (auto entity : view)
				{
					std::string name = fmt::format("Entity [{}]", entt::to_integral(entity));
					if (const auto* nameComp = world.try_get<Engine::NameComponent>(entity))
						name = Engine::Unicode::WideToUtf8(nameComp->name);

					if (searchBuffer[0] != '\0')
					{
						std::string lowerName = name;
						std::string lowerSearch = searchBuffer;
						std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), ::tolower);
						std::transform(lowerSearch.begin(), lowerSearch.end(), lowerSearch.begin(), ::tolower);
						if (lowerName.find(lowerSearch) == std::string::npos)
							continue;
					}

					ImGui::PushID(static_cast<int>(entt::to_integral(entity)));
					if (ImGui::Selectable(name.c_str(), value == entity))
					{
						value = entity;
						changed = true;
						searchBuffer[0] = '\0';
						ImGui::CloseCurrentPopup();
					}
					if (ImGui::IsItemHovered())
					{
						std::string path = name;
						auto current = entity;
						for (size_t depth = 0; depth < 256; ++depth)
						{
							const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(current);
							if (!hierarchy || !world.valid(hierarchy->parent)) break;
							current = hierarchy->parent;
							if (const auto* parent = world.try_get<Engine::NameComponent>(current))
								path = Engine::Unicode::WideToUtf8(parent->name) + " / " + path;
						}
						ImGui::SetTooltip("%s [ID: %u]", path.c_str(), static_cast<unsigned>(entt::to_integral(entity)));
					}
					ImGui::PopID();
				}
				ImGui::EndChild();
			}
			ImGui::EndPopup();
		}
		return changed;
	}
}
