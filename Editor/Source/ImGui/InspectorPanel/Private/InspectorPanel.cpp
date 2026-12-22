#include "InspectorPanelInternal.h"
#include "ProjectSessionManager.h"

InspectorPanel::InspectorPanel(uint32 panelId) : m_PanelId(panelId)
{
	m_Name = panelId == 0 ? L"Inspector" : L"Inspector " + std::to_wstring(panelId + 1);
	m_DisplayNameKey = "Inspector.Title";
}

void InspectorPanel::Draw()
{
	if (!m_Open) return;
	if (m_FocusRequested)
		ImGui::SetNextWindowFocus();
	const string windowTitle = m_PanelId == 0 ?
		LOCAL("Inspector.Title") + "###InspectorPanel" :
		fmt::format("{} #{}###InspectorPanel_{}", LOCAL("Inspector.Title"), m_PanelId + 1, m_PanelId);
	if (BeginPanelWindow(windowTitle.c_str(), m_Open))
	{
		if (m_FocusRequested)
		{
			ImGui::SetWindowFocus();
			m_FocusRequested = false;
		}
		Application::Get().GetEditHistory().AllowShortcuts(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows));

		// 1. 타깃 엔티티 결정
		Engine::Entity targetEntity{};
		Engine::Scene* currentScene = SceneManager::Get().GetCurrentScene();

		if (m_IsLocked && currentScene && m_LockedEntityId != 0)
		{
			targetEntity = currentScene->FindEntityById(m_LockedEntityId);
			if (!targetEntity)
			{
				m_IsLocked = false;
				m_LockedEntityId = 0;
			}
		}
		std::vector<entt::entity> targets;
		if (!m_IsLocked && currentScene)
		{
			const auto& world = currentScene->GetRegistry();
			for (const auto entity : SelectionManager::Get().GetSelectedEntities())
			{
				if (!entity || entity.GetScene() != currentScene) continue;

				const auto handle = entity.GetEntityHandle();
				if (!world.valid(handle) || currentScene->FindEntity(handle) != entity) continue;
				if (std::find(targets.begin(), targets.end(), handle) == targets.end())
					targets.push_back(handle);
			}
		}

		if (!m_IsLocked)
			targetEntity = targets.empty() ? Engine::Entity::Null() : currentScene->FindEntity(targets.back());

		DrawHeaderBar(targetEntity, targets.size());

		if (targetEntity && targets.size() <= 1)
		{
			DrawPrefabHeaderBar(targetEntity);
			DrawModelMaterialRefresh(targetEntity);
		}
			

		// 3. 스크롤 가능한 본문 영역 (ImGui::BeginChild)
		if (ImGui::BeginChild("InspectorPropertiesScrollArea", ImVec2(0, 0), false, ImGuiWindowFlags_None))
		{
			if (targets.size() > 1)
			{
				if (m_CurrentDisplayId != 0)
					m_EntityScrollMap[m_CurrentDisplayId] = ImGui::GetScrollY();

				m_CurrentDisplayId = 0;
				DrawCommonComponents(*currentScene, targets);
			}
			else if (targetEntity)
			{
				const uint64 entityHandleId = static_cast<uint64>(targetEntity.GetEntityHandle());

				// 엔티티가 바뀔 때 스크롤 복원
				if (m_CurrentDisplayId != entityHandleId)
				{
					if (m_CurrentDisplayId != 0)
						m_EntityScrollMap[m_CurrentDisplayId] = ImGui::GetScrollY();

					if (auto it = m_EntityScrollMap.find(entityHandleId); it != m_EntityScrollMap.end())
						ImGui::SetScrollY(it->second);
					else
						ImGui::SetScrollY(m_LastScrollY);

					m_CurrentDisplayId = entityHandleId;
				}

				DrawEntityProperties(targetEntity);
				m_LastScrollY = ImGui::GetScrollY();
			}
			else
			{
				m_CurrentDisplayId = 0;
			}
		}
		ImGui::EndChild();
	}

	ImGui::End();

	// 이번 프레임에 targetEntity를 쓰는 그리기가 모두 끝난 뒤에 실행한다.
	ExecutePendingPrefabRevert();
	DrawComponentPresetModal();
}

void InspectorPanel::DrawHeaderBar(Engine::Entity currentEntity, std::size_t selectionCount)
{
	const char* lockIcon = m_IsLocked ? ICON_FA_LOCK : ICON_FA_LOCK_OPEN;
	const float btnSize = ImGui::GetFrameHeight();
	const float spacing = ImGui::GetStyle().ItemSpacing.x;

	if (selectionCount > 1)
	{
		ImGui::AlignTextToFramePadding();
		EditorUI::TextEllipsis(LOCAL_FMT("Inspector.MultipleSelection", selectionCount).c_str(),
			std::max(1.0f, ImGui::GetContentRegionAvail().x - btnSize - spacing));
	}
	else if (currentEntity && currentEntity.GetScene() != nullptr)
	{
		auto& world = currentEntity.GetScene()->GetRegistry();
		const auto handle = currentEntity.GetEntityHandle();

		// 1. 활성/비활성 체크박스 (FlagComponent)
		if (auto* flag = world.try_get<Engine::FlagComponent>(handle))
		{
			bool active = flag->IsActive();
			if (ImGui::Checkbox("##EntityActive", &active))
				flag->SetActive(active);
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOCAL_CSTR("Inspector.ActiveStateTooltip"));
			ImGui::SameLine();
		}

		// 2. 우측 자물쇠 및 ID 영역 크기 미리 계산
		uint64 entityIdNum = 0;
		if (const auto* idComp = world.try_get<Engine::IDComponent>(handle))
			entityIdNum = idComp->id;

		const std::string idText = fmt::format("ID: {}", entityIdNum);
		const float idTextWidth = ImGui::CalcTextSize(idText.c_str()).x;
		const float rightReservedWidth = btnSize + spacing + idTextWidth + spacing;
		const float nameInputWidth = EditorUI::GetLeadingItemWidth(rightReservedWidth);

		// 3. 엔티티 이름 입력 필드 (NameComponent)
		if (auto* nameComp = world.try_get<Engine::NameComponent>(handle))
		{
			std::string nameStr = Engine::Unicode::WideToUtf8(nameComp->name);
			char nameBuf[128];
			strncpy_s(nameBuf, nameStr.c_str(), sizeof(nameBuf));

			ImGui::SetNextItemWidth(nameInputWidth);
			if (ImGui::InputText("##EntityName", nameBuf, sizeof(nameBuf)))
				nameComp->name = Engine::Unicode::Utf8ToWide(nameBuf);
			EditorUI::SameLineIfFits(rightReservedWidth - spacing);
		}

		// 4. ID 표시
		ImGui::AlignTextToFramePadding();
		EditorUI::TextEllipsisDisabled(idText.c_str(), std::max(1.0f, ImGui::GetContentRegionAvail().x - btnSize - spacing));
	}
	else
	{
		ImGui::AlignTextToFramePadding();
		EditorUI::TextEllipsisDisabled(LOCAL_CSTR("Inspector.NoSelection"),
			std::max(1.0f, ImGui::GetContentRegionAvail().x - btnSize - spacing));
	}

	// 5. 우측 끝 자물쇠 버튼
	EditorUI::SameLineIfFits(btnSize);
	const float finalAvail = ImGui::GetContentRegionAvail().x;
	if (finalAvail > btnSize)
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + finalAvail - btnSize);

	const bool wasLocked = m_IsLocked;
	if (wasLocked) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.4f, 0.1f, 0.8f));

	EditorUI::IconButtonOptions lockOptions;
	lockOptions.Compact = true;
	lockOptions.NoWrap = true;
	lockOptions.Size = ImVec2(btnSize, btnSize);
	if (EditorUI::IconButton("InspectorLockBtn", lockIcon, m_IsLocked ? "Inspector.LockedTooltip" : "Inspector.UnlockedTooltip", lockOptions))
	{
		m_IsLocked = !m_IsLocked;
		if (m_IsLocked && currentEntity && currentEntity.GetScene())
		{
			if (const auto* id = currentEntity.GetScene()->GetRegistry().try_get<Engine::IDComponent>(currentEntity.GetEntityHandle()))
				m_LockedEntityId = id->id;
		}
		else
		{
			m_LockedEntityId = 0;
		}
		m_ViewModel.SetLocked(m_IsLocked, m_LockedEntityId);
	}

	if (wasLocked) ImGui::PopStyleColor();

	ImGui::Separator();
}

EResult InspectorPanel::SetSelectedEntity(Engine::Entity entity)
{
	SelectionManager::Get().SetSelectedEntity(entity);
	return EResult::Success;
}

void InspectorPanel::DrawAddComponentButton(Engine::Entity entity)
{
	Engine::Scene* scene = entity.GetScene();

	if (scene == nullptr || !scene->GetRegistry().valid(entity.GetEntityHandle()))
		return;

	EditorUI::TextButtonOptions addCompOptions;
	addCompOptions.FullWidth = true;
	if (EditorUI::TextButton("InspectorAddComponent", "Inspector.AddComponent", addCompOptions))
	{
		m_AddComponentSearch[0] = '\0';
		ImGui::OpenPopup("EntityAddComponentPopup");
	}

	DrawAddComponentPopup(entity);
}

void InspectorPanel::DrawAddComponentPopup(Engine::Entity entity)
{
	auto* scene = entity.GetScene();
	const auto handle = entity.GetEntityHandle();

	if (!scene || !scene->GetRegistry().valid(handle))
		return;

	const float popupWidth = ImGui::GetFontSize() * 24.0f;
	ImGui::SetNextWindowSizeConstraints(ImVec2(popupWidth, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
	if (!ImGui::BeginPopup("EntityAddComponentPopup"))
		return;

	if (!Engine::ReflectionRegistry::IsCreated())
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.RegistrationUnavailable"));
		ImGui::EndPopup();
		return;
	}

	EditorUI::SearchBarOptions searchOptions;
	searchOptions.FocusOnDraw = ImGui::IsWindowAppearing();
	EditorUI::DrawSearchBar("ComponentSearch", m_AddComponentSearch, sizeof(m_AddComponentSearch),
		"Inspector.SearchComponents", searchOptions);
	ImGui::Separator();

	auto& world = scene->GetRegistry();
	const auto entries = Engine::ReflectionRegistry::Get().GetComponentEntries();
	const auto isVisible = [](const Engine::ComponentReflectionEntry& entry) {
		if (!entry.UserAddable)
			return false;
		if (entry.ReflectionType && !ReflectionPropertyDrawer::IsVisible(*entry.ReflectionType))
			return false;
		if (ProjectSessionManager::IsCreated() &&
			!ProjectSessionManager::Get().IsComponentEnabledByProject(entry.StorageTypeName, entry.Name))
			return false;
		return true;
	};
	const auto drawEntry = [&](const Engine::ComponentReflectionEntry& entry) {
		const bool exists = entry.Has(world, handle);
		const auto label = LocalizeInspectorText(entry.Name) + "###Component";
		ImGui::PushID(std::string(entry.StorageTypeName).c_str());
		if (ImGui::MenuItem(label.c_str(), nullptr, exists, !exists))
		{
			auto& history = Application::Get().GetEditHistory();
			const std::array targets{ handle };
			auto before = SceneEditSnapshot::Capture(*scene, targets);
			if (before && entry.TryAdd(world, handle))
			{
				if (entry.Type == typeid(Engine::UITextComponent))
					world.get<Engine::UITextComponent>(handle).useLocalization = false;

				history.Record(std::move(before), SceneEditSnapshot::Capture(*scene, targets),
					"History.Command.AddComponent");

				auto& prefabMode = PrefabModeManager::Get();
				if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
					prefabMode.MarkDirty();

				ImGui::CloseCurrentPopup();
			}
		}
		ImGui::PopID();
	};

	const auto query = Engine::ToLowerStr(m_AddComponentSearch);
	if (!query.empty())
	{
		std::vector<const Engine::ComponentReflectionEntry*> matches;
		for (const auto& entry : entries)
		{
			if (!isVisible(entry))
				continue;
			const auto name = Engine::ToLowerStr(LocalizeInspectorText(entry.Name));
			const auto type = Engine::ToLowerStr(std::string(entry.StorageTypeName));
			if (name.find(query) != std::string::npos || type.find(query) != std::string::npos)
				matches.push_back(&entry);
		}

		const float rows = std::clamp(static_cast<float>(matches.size()), 3.0f, 12.0f);
		const float height = rows * ImGui::GetTextLineHeightWithSpacing();
		if (ImGui::BeginChild("ComponentSearchResults", ImVec2(0.0f, height)))
		{
			if (matches.empty())
				EditorUI::EmptyState("Inspector.NoMatchingComponents");
			for (const auto* entry : matches)
				drawEntry(*entry);
		}
		ImGui::EndChild();
	}
	else
	{
		std::vector<std::string_view> categories;
		for (const auto& entry : entries)
		{
			if (isVisible(entry) && std::ranges::find(categories, entry.Category) == categories.end())
				categories.push_back(entry.Category);
		}

		for (const auto category : categories)
		{
			ImGui::PushID(std::string(category).c_str());
			const auto label = LocalizeInspectorText(std::string(category)) + "###Category";
			if (ImGui::BeginMenu(label.c_str()))
			{
				for (const auto& entry : entries)
				{
					if (isVisible(entry) && entry.Category == category)
						drawEntry(entry);
				}
				ImGui::EndMenu();
			}
			ImGui::PopID();
		}
	}

	ImGui::EndPopup();
}
#pragma endregion
