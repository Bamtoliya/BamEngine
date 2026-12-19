#pragma once
#include "InputManager.h"
#include "EditorUI.h"

#include "HierarchyPanel.h"
#include "Application.h"
#include "TransformPropertyEditor.h"

#include "ImGuiManager.h"
#include "SelectionManager.h"
#include "ResourceManager.h"

#include "SceneManager.h"
#include "PrefabFile.h"
#include "Scene.h"

#include "EntityFactory.h"
#include "WorldComponents.h"
#include "ToolBar.h"

#include "FileDialogs.h"
#include <archive/JsonArchive.h>
#include "NotificationManager.h"
#include "EntityClipboard.h"
#include "HierarchyComponent.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "PrefabModeManager.h"
#include "PrefabInstanceComponent.h"
#include "SceneViewportPanel.h"
#include "InspectorPanel.h"
#include "UIViewportPanel.h"
#include "UIComponents.h"


static bool CanUseUIEditingTarget(Scene& scene, Entity target)
{
	const auto& prefab = PrefabModeManager::Get();
	if (!target || !prefab.IsInPrefabMode() || prefab.GetPrefabScene() != &scene)
		return true;
	const auto& world = scene.GetRegistry();
	const auto handle = target.GetEntityHandle();
	if (!world.any_of<CanvasComponent, RectTransformComponent>(handle))
		return true;
	const auto root = prefab.GetRootEntity();
	std::unordered_set<entt::entity> visited;
	for (auto current = handle; current != entt::null && visited.insert(current).second;)
	{
		if (root && current == root.GetEntityHandle()) return true;
		const auto* link = world.try_get<HierarchyComponent>(current);
		current = link ? link->parent : entt::null;
	}
	return false;
}

static bool CheckboxTristate(const char* label, bool* v, bool is_mixed)
{
	bool pressed = false;
	if (is_mixed)
	{
		ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
		pressed = ImGui::Checkbox(label, v);
		ImGui::PopItemFlag();
	}
	else
	{
		pressed = ImGui::Checkbox(label, v);
	}
	return pressed;
}

// 2. Scene은 메모리 주소를 ID로 사용
static uintptr_t GetNodeID(Scene* scene)
{
	return (uintptr_t)scene;
}

template<typename T>
bool HierarchyPanel::DrawRenameBox(T* target, ImGuiTreeNodeFlags flags, bool isSelected, function<void()> onDragDrop, function<void()> onContextMenu)
{
	void* targetId = (void*)GetNodeID(target);
	string name = Engine::Unicode::WideToUtf8(target->GetName());

	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, ImGui::GetStyle().FramePadding.y));
	ImGui::AlignTextToFramePadding();
	if (m_RenamingId == targetId)
	{
		ImGui::Bullet();
		ImGui::SameLine();

		
		if (ImGui::IsWindowFocused() && !ImGui::IsAnyItemActive() && !MOUSE_BUTTON_DOWN(EMouseButton::Left))
			ImGui::SetKeyboardFocusHere();

		if (ImGui::InputText("##Rename", m_RenameBuffer, sizeof(m_RenameBuffer), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll))
		{
			target->SetName(Engine::Unicode::Utf8ToWide(m_RenameBuffer));
			m_RenamingId = nullptr;
		}
		else if (KEY_DOWN(EKeyCode::Escape))
		{
			m_RenamingId = nullptr;
		}
		else if (ImGui::IsItemDeactivated())
		{
			target->SetName(Engine::Unicode::Utf8ToWide(m_RenameBuffer));
			m_RenamingId = nullptr;
		}
		ImGui::PopStyleVar();
		return false;
	}

	// 2. [일반 표시 모드]
	ImGui::SetNextItemAllowOverlap();

	// 가져온 ID(targetId)를 사용하여 TreeNode 생성
	bool opened = ImGui::TreeNodeEx(targetId, flags, "%s", name.c_str());


	if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
	{
		
	}

	// [선택 정리 로직] 마우스를 뗐을 때 나머지 선택 해제 (단순 클릭 시)
	if (ImGui::IsItemHovered() && MOUSE_BUTTON_UP(EMouseButton::Right))
	{
		
	}

	if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
	{
		
	}

	if (onContextMenu)
	{
		onContextMenu();
	}

	if (onDragDrop)
	{
		onDragDrop();
	}

	if (ImGui::IsItemHovered() && MOUSE_BUTTON_DOUBLE_CLICK(EMouseButton::Left))
	{
		m_RenamingId = targetId;                 // 리네임 대상 설정
		strcpy_s(m_RenameBuffer, name.c_str());  // 현재 이름 버퍼에 복사
	}


	ImGui::SameLine();

	// ---------------------------------------------------------------------
		// 수정 버튼 (펜 아이콘)
		// ---------------------------------------------------------------------
	ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 0.5f, 0.5f, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.1f));

#ifdef ICON_FA_PEN
	const char* editIcon = ICON_FA_PEN;
#else
	const char* editIcon = "(E)";
#endif
	EditorUI::IconButtonOptions editBtnOptions;
	editBtnOptions.Compact = true;
	editBtnOptions.NoWrap = true;
	editBtnOptions.Size = ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight());
	if (EditorUI::IconButton("RenameHeader", editIcon, "Hierarchy.RenameScene", editBtnOptions))
	{
		// [핵심] 리네임 시작 트리거
		m_RenamingId = targetId;                 // ID 등록
		strcpy_s(m_RenameBuffer, name.c_str()); // 이름 복사
	}

	ImGui::PopStyleColor(3);
	
	ImGui::PopStyleVar();
	return opened;
}

void HierarchyPanel::Draw()
{
    m_EntityTree.ReleaseFinishedDrag();
    m_Focused = false;
    m_Hovered = false;
    if (!m_Open) return;
    const string windowTitle = LOCAL("Hierarchy.Title") + "###HierarchyPanel";
    if (!BeginPanelWindow(windowTitle.c_str(), m_Open))
    {
        ImGui::End();
        return;
    }
    Scene* currentScene = SceneManager::IsCreated() ? SceneManager::Get().GetCurrentScene() : nullptr;
    m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    m_Hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
    Application::Get().GetEditHistory().AllowShortcuts(m_Focused);
    if (currentScene)
    {
        DrawSceneTitle(currentScene);


		EditorUI::SearchBar("HierarchySearch", m_SearchFilter, sizeof(m_SearchFilter));
		ImGui::Spacing();

		if (ImGui::BeginChild("HierarchyRows", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoMove))
		{
			DrawEntityHierarchy(currentScene);
			DrawSceneContextMenu(currentScene);
		}
		ImGui::EndChild();
    }
    else
    {
        m_LastHierarchyScene = nullptr;
        m_LastHierarchyPrimary = entt::null;
        m_HierarchyMessage.clear();
        ImGui::TextUnformatted(LOCAL_CSTR("EditorDocument.NoSceneLoaded"));
		if (SceneManager::IsCreated() && EditorUI::TextButton("CreateNewScene", "EditorDocument.CreateNewScene"))
		{
			ToolBar::NewScene();
		}
    }
    ImGui::End();
}

void HierarchyPanel::DrawSceneTitle(Scene* scene)
{
	if (!scene) return;

	// 1. 씬의 ID와 이름 가져오기
	// (아까 만든 GetNodeID 오버로딩 함수 사용, 혹은 (void*)scene 직접 캐스팅)
	void* sceneId = (void*)GetNodeID(scene);
	string sceneName = Engine::Unicode::WideToUtf8(scene->GetName());

	ImGui::Separator();

	// 2. [이름 변경 모드] 인가? (m_RenamingId 공유)
	if (m_RenamingId == sceneId)
	{
		// 텍스트 박스 너비 계산
		float w = ImGui::GetContentRegionAvail().x;

		// 아이콘/버튼 공간을 고려해 조금 줄일 수도 있음
		// float w = ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight(); 

		ImGui::SetNextItemWidth(w);

		// 포커스 자동 설정
		if (ImGui::IsWindowFocused() && !ImGui::IsAnyItemActive() && !MOUSE_BUTTON_DOWN(EMouseButton::Left))
		{
			ImGui::SetKeyboardFocusHere(0);
		}

		// InputText 그리기
		const bool accepted = ImGui::InputText("##RenameScene", m_RenameBuffer, sizeof(m_RenameBuffer),
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
		if (KEY_DOWN(EKeyCode::Escape))
		{
			m_RenamingId = nullptr;
		}
		else if (accepted || ImGui::IsItemDeactivated())
		{
			const auto name = Engine::Unicode::Utf8ToWide(m_RenameBuffer);
			if (scene->GetName() != name && Application::Get().GetEditHistory().Enabled())
			{
				SceneEditScope edit(Application::Get().GetEditHistory(), *scene, "History.Command.RenameScene");
				scene->SetName(name);
			}
			m_RenamingId = nullptr;
		}
	}
	else
	{
		// 3. [일반 모드] (타이틀바 형식)
		const float titleBtnSize = ImGui::GetFrameHeight();
		const float titleMaxW = std::max(1.0f, ImGui::GetContentRegionAvail().x - titleBtnSize * 2.0f - ImGui::GetStyle().ItemSpacing.x * 2.0f);
		ImGui::AlignTextToFramePadding();
		EditorUI::TextEllipsis(LOCAL_FMT("Hierarchy.SceneName", sceneName.c_str()).c_str(), titleMaxW);

		ImGui::SameLine();

		// ---------------------------------------------------------------------
		// 수정 버튼 (펜 아이콘)
		// ---------------------------------------------------------------------
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 0.5f, 0.5f, 1.0f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.1f));

#ifdef ICON_FA_PEN
		const char* editIcon = ICON_FA_PEN;
#else
		const char* editIcon = "(E)";
#endif
		EditorUI::IconButtonOptions titleBtnOptions;
		titleBtnOptions.Compact = true;
		titleBtnOptions.NoWrap = true;
		titleBtnOptions.Size = ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight());
		if (EditorUI::IconButton("RenameSceneBtn", editIcon, "Hierarchy.RenameScene", titleBtnOptions))
		{
			// [핵심] 리네임 시작 트리거
			m_RenamingId = sceneId;                 // ID 등록
			strcpy_s(m_RenameBuffer, sceneName.c_str()); // 이름 복사
		}

		// ---------------------------------------------------------------------
		// 엔티티 생성 버튼 (+) : 씬 이름 행 우측 끝에 배치
		// ---------------------------------------------------------------------
		const float buttonSize = ImGui::GetFrameHeight();
		const float rightX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - buttonSize;
		ImGui::SameLine(rightX);

		titleBtnOptions.Size = ImVec2(buttonSize, buttonSize);
		if (EditorUI::IconButton("AddEntityBtn", ICON_FA_PLUS, "Hierarchy.AddEntityTooltip", titleBtnOptions))
		{
			ImGui::OpenPopup("AddEntityPopup");
		}

		ImGui::PopStyleColor(3);

		if (ImGui::BeginPopup("AddEntityPopup"))
		{
			DrawEntityCreationMenu(scene);
			ImGui::EndPopup();
		}
	}

	ImGui::Separator();
}

namespace
{
	// 월드 좌표를 부모 기준 로컬 좌표로 바꿔 배치한다. 부모의 월드 행렬을 알 수 없으면 기존 위치(원점)를 유지한다.
	void PlaceAtWorldPoint(Scene& scene, Entity entity, const vec3& point)
	{
		auto& world = scene.GetRegistry();
		auto* transform = world.try_get<TransformComponent>(entity.GetEntityHandle());
		if (!transform) return;

		vec3 local = point;
		const auto* hierarchy = world.try_get<HierarchyComponent>(entity.GetEntityHandle());
		if (hierarchy && hierarchy->parent != entt::null)
		{
			const auto* parentWorld = world.try_get<WorldTransformComponent>(hierarchy->parent);
			if (!parentWorld) return;
			local = vec3(glm::inverse(parentWorld->worldMatrix) * vec4(point, 1.0f));
		}
		(void)transform->SetLocalPosition(local);
	}
}

void HierarchyPanel::DrawEntityCreationMenu(Scene* scene)
{
	DrawCreationMenu(scene, [this](Entity entity) { m_RevealEntity = entity.GetEntityHandle(); },
		[this] { m_HierarchyMessage = "Hierarchy.EditFailed"; });
}

void HierarchyPanel::DrawCreationMenu(Scene* scene, const std::function<void(Entity)>& onCreated, const std::function<void()>& onFailed,
	const std::optional<vec3>& spawnPosition)
{
	if (!scene) return;

	auto safeCreate = [&](auto&& func)
	{
		auto& history = Application::Get().GetEditHistory();
		auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
		try
		{
			const Entity entity = func();
			if (!entity) return;
			// 이력의 '후' 스냅샷에 위치가 들어가도록 기록 전에 배치한다(Redo가 원점으로 되돌아가지 않게).
			if (spawnPosition) PlaceAtWorldPoint(*scene, entity, *spawnPosition);
			if (before) history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.CreateEntity");
			SelectionManager::Get().SetSelectedEntity(entity);
			if (onCreated) onCreated(entity);
		}
		catch (const std::exception& error)
		{
			EDITOR_LOG_ERROR("Entity creation failed: {}", error.what());
			if (onFailed) onFailed();
		}
	};

	if (ImGui::MenuItem((ICON_FA_FILE " " + LOCAL_LABEL("Hierarchy.CreateEmpty")).c_str()))
		safeCreate([&] { return EntityFactory::CreateEmptyEntity(scene); });
	ImGui::Separator();

	if (ImGui::BeginMenu((ICON_FA_CUBES " " + LOCAL_LABEL("Hierarchy.3DObjects")).c_str()))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.Cube").c_str()))
			safeCreate([&] { return EntityFactory::CreateCubeEntity(scene); });
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.Sphere").c_str()))
			safeCreate([&] { return EntityFactory::CreateSphereEntity(scene); });
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.Cylinder").c_str()))
			safeCreate([&] { return EntityFactory::CreateCylinderEntity(scene); });
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.Capsule").c_str()))
			safeCreate([&] { return EntityFactory::CreateCapsuleEntity(scene); });
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.Plane").c_str()))
			safeCreate([&] { return EntityFactory::CreatePlaneEntity(scene); });
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.Quad").c_str()))
			safeCreate([&] { return EntityFactory::CreatePrimitiveEntity(scene, L"Quad", L"QuadMesh", L"Engine://Material/DefaultMaterial.bammat.json"); });
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.WaterSurface").c_str()))
			safeCreate([&] { return EntityFactory::CreatePrimitiveEntity(scene, L"Water Surface", L"WaterGridMesh", L"Engine://Material/WaveMaterial.bammat.json"); });
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu((ICON_FA_LIGHTBULB " " + LOCAL_LABEL("Hierarchy.Lights")).c_str()))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.AddDirectionalLight").c_str()))
			safeCreate([&] { return EntityFactory::CreateDirectionalLightEntity(scene); });
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.AddPointLight").c_str()))
			safeCreate([&] { return EntityFactory::CreatePointLightEntity(scene); });
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.AddSpotLight").c_str()))
			safeCreate([&] { return EntityFactory::CreateSpotLightEntity(scene); });
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.AddSkyLight").c_str()))
			safeCreate([&] { return EntityFactory::CreateSkyLightEntity(scene); });
		ImGui::EndMenu();
	}

	if (ImGui::MenuItem((ICON_FA_CAMERA " " + LOCAL_LABEL("Hierarchy.Camera")).c_str()))
		safeCreate([&] { return EntityFactory::CreateCameraEntity(scene); });

	if (ImGui::BeginMenu((ICON_FA_IMAGE " " + LOCAL_LABEL("Hierarchy.2DObjects")).c_str()))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.Sprite").c_str()))
			safeCreate([&] { return EntityFactory::CreateSpriteEntity(scene, L"Sprite", L"Resources/Material/SpriteMaterial.bammat.json"); });
		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu((ICON_FA_WINDOW_MAXIMIZE " " + LOCAL_LABEL("Hierarchy.UI")).c_str()))
	{
		const auto& prefab = PrefabModeManager::Get();
		const bool canCreateCanvas = !prefab.IsInPrefabMode() || prefab.GetPrefabScene() != scene;
		if (ImGui::MenuItem(LOCAL_LABEL("Hierarchy.AddCanvas").c_str(), nullptr, false, canCreateCanvas))
			safeCreate([&] { return EntityFactory::CreateCanvasEntity(scene); });
		ImGui::EndMenu();
	}

	if (ImGui::MenuItem((ICON_FA_MOUNTAIN " " + LOCAL_LABEL("Hierarchy.AddTerrain")).c_str()))
		safeCreate([&] { return EntityFactory::CreateTerrainEntity(scene); });
}

void HierarchyPanel::DrawSceneContextMenu(Scene* scene)
{
	if (ImGui::BeginPopupContextWindow("HierarchyContext", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
	{
		DrawEntityCreationMenu(scene);
		ImGui::Separator();

		const bool hasClipboard = EntityClipboard::HasData();
		if (ImGui::MenuItem((std::string(ICON_FA_PASTE " ") + LOCAL_LABEL("EditorCommon.Paste")).c_str(), ShortcutManager::Get().GetShortcutHint("Edit.Paste"), false, hasClipboard))
		{
			EntityClipboard::Paste(scene);
		}

		ImGui::EndPopup();
	}
}
void HierarchyPanel::DrawEntityHierarchy(Scene* scene)
{
    if (!scene) return;
    auto& selection = SelectionManager::Get();
    std::vector<entt::entity> selected;
    for (const auto entity : selection.GetSelectedEntities())
        if (entity && entity.GetScene() == scene) selected.push_back(entity.GetEntityHandle());
    const auto primary = selected.empty() ? entt::null : selected.back();
    const bool changedScene = m_LastHierarchyScene != scene;
    const auto reveal = m_RevealEntity != entt::null ? m_RevealEntity :
        changedScene || primary != m_LastHierarchyPrimary ? primary : entt::null;
	if (changedScene)
	{
		m_HierarchyMessage.clear();
	}
    m_LastHierarchyScene = scene;
    m_LastHierarchyPrimary = primary;
    m_RevealEntity = entt::null;
	auto action = m_EntityTree.Draw(*scene, selected, reveal, selection.IsPrimarySelectionLocked(), m_SearchFilter, true);
	if (action.Selection && !selection.IsPrimarySelectionLocked())
	{
		selection.ClearSelection();
		for (const auto handle : *action.Selection)
			selection.AddToEntitySelection(scene->FindEntity(handle));

		// Do not auto-scroll to rows selected by a box drag in this tree.
		m_LastHierarchyPrimary = action.Selection->empty() ? entt::null : action.Selection->back();
		if (!action.Selection->empty())
		{
			if (auto* inspector = ImGuiManager::Get().GetImGuiPanel(L"Inspector"))
				inspector->Open();
		}
	}
	if (!action.DeleteEntities.empty())
	{
		// 상위 부모가 이미 삭제 목록에 있으면 자식은 별도 Destroy에서 제외하여 충돌 방지
		std::unordered_set<entt::entity> deleteSet(action.DeleteEntities.begin(), action.DeleteEntities.end());
		std::vector<Engine::Entity> rootsToDelete;
		auto& registry = scene->GetRegistry();
		auto& prefabMode = PrefabModeManager::Get();
		if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
		{
			if (const auto root = prefabMode.GetRootEntity())
			{
				auto current = root.GetEntityHandle();
				std::unordered_set<entt::entity> visited;

				while (current != entt::null)
				{
					if (!visited.insert(current).second || deleteSet.contains(current))
					{
						m_HierarchyMessage = "Hierarchy.PrefabRootDeleteBlocked";
						action.DeleteEntities.clear();
						break;
					}

					const auto* hierarchy = registry.try_get<Engine::HierarchyComponent>(current);
					current = hierarchy ? hierarchy->parent : entt::null;
				}
			}
		}
		for (auto handle : action.DeleteEntities)
		{
			entt::entity current = handle;
			bool hasSelectedAncestor = false;
			while (true)
			{
				const auto* hier = registry.try_get<Engine::HierarchyComponent>(current);
				if (!hier || hier->parent == entt::null) break;
				if (deleteSet.contains(hier->parent))
				{
					hasSelectedAncestor = true;
					break;
				}
				current = hier->parent;
			}
			if (!hasSelectedAncestor)
			{
				if (const auto ent = scene->FindEntity(handle))
					rootsToDelete.push_back(ent);
			}
		}
		if (!rootsToDelete.empty())
		{
			auto& history = Application::Get().GetEditHistory();
			auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};

			if (before)
			{
				bool deleted = false;
				selection.ClearSelection();

				for (const auto ent : rootsToDelete)
				{
					if (scene->DestroyEntity(ent))
						deleted = true;
				}

				if (deleted)
				{
					history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.DeleteEntity");

					auto& prefabMode = PrefabModeManager::Get();
					if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
						prefabMode.MarkDirty();
				}
			}
		}
	}
	if (action.MoveUp != entt::null || action.MoveDown != entt::null)
	{
		const auto target = action.MoveUp != entt::null ? action.MoveUp : action.MoveDown;
		const int dir = action.MoveUp != entt::null ? -1 : 1;
		auto& history = Application::Get().GetEditHistory();
		auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
		if (scene->MoveSiblingOrder(target, dir))
		{
			if (before) history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.ReorderEntities");
			m_RevealEntity = target;
		}
	}
	if (action.ToggleVisible != entt::null)
	{
		auto* flagComp = scene->GetRegistry().try_get<Engine::FlagComponent>(action.ToggleVisible);
		if (flagComp)
		{
			auto& history = Application::Get().GetEditHistory();
			auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
			flagComp->ToggleVisible();
			scene->UpdateHierarchyFlags();
			if (before) history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.EditProperty");
		}
	}
	if (action.ToggleActive != entt::null)
	{
		auto* flagComp = scene->GetRegistry().try_get<Engine::FlagComponent>(action.ToggleActive);
		if (flagComp)
		{
			auto& history = Application::Get().GetEditHistory();
			auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
			flagComp->SetActive(!flagComp->IsActive());
			scene->UpdateHierarchyFlags();
			if (before) history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.EditProperty");
		}
	}
	if (action.SaveAsPrefab != entt::null)
	{
		const auto entity = scene->FindEntity(action.SaveAsPrefab);
		if (entity)
		{
			const auto* nameComp = scene->GetRegistry().try_get<Engine::NameComponent>(action.SaveAsPrefab);
			std::wstring defaultName = (nameComp && !nameComp->name.empty()) ? nameComp->name : L"NewPrefab";
			std::wstring outPath;
			std::vector<FileDialogFilter> filters = {
				{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.PrefabFiles")), L"*.bamprefab.json" },
				{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.JsonFiles")), L"*.json" }
			};
			if (FileDialogs::SaveFileDialog(outPath, filters, defaultName + L".bamprefab.json", L"bamprefab.json", EFileDialogContext::PrefabSave))
			{
				archive::JsonArchive ar;
				const Engine::EResult res = Engine::PrefabFile::Save(*scene, ar, outPath, entity);
				if (res == Engine::EResult::Success)
				{
					NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"), LOCAL_FMT("Notification.PrefabSaved", Engine::Unicode::WideToUtf8(std::filesystem::path(outPath).filename().wstring())), ELogLevel::Info, 3.0f);
				}
				else
				{
					NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"), LOCAL_FMT("Notification.PrefabSaveFailed", Engine::Unicode::WideToUtf8(std::filesystem::path(outPath).filename().wstring())), ELogLevel::Error, 3.0f);
				}
			}
		}
	}
	if (action.UnpackPrefab != entt::null)
	{
		auto& history = Application::Get().GetEditHistory();
		auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
		scene->GetRegistry().remove<Engine::PrefabInstanceComponent>(action.UnpackPrefab);
		if (before)
			history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.UnpackPrefab");
		NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"), LOCAL("Notification.PrefabUnpacked"), ELogLevel::Info, 3.0f);
	}
	if (action.FocusEntity != entt::null)
	{
		if (const auto ent = scene->FindEntity(action.FocusEntity))
			selection.SetSelectedEntity(ent);
		SceneViewportPanel* vp = SceneViewportPanel::GetActiveSceneViewport();
		if (!vp)
			vp = dynamic_cast<SceneViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Scene View"));
		if (vp)
			vp->FocusSelectedEntity();
	}
	if (action.OpenUIEditor != entt::null)
	{
		if (const auto ent = scene->FindEntity(action.OpenUIEditor))
			selection.SetSelectedEntity(ent);
		if (auto* ui = dynamic_cast<UIViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"UI View")))
		{
			ui->Focus();
			ui->SetTarget(scene, action.OpenUIEditor);
			ui->FocusCanvas();
		}
	}
	if (action.CreateChild != entt::null)
	{
		const auto parentEntity = scene->FindEntity(action.CreateChild);
		if (parentEntity)
		{
			try
			{
				const auto child = EntityFactory::CreateEmptyEntity(scene, L"ChildEntity");
				// ReparentEntity는 월드 변환을 보존하므로 원점에서 만든 자식의 로컬 값이 부모 위치의 음수가 된다.
				// 새 자식은 부모의 위치·회전·배율을 그대로 받도록 로컬 변환을 초기화한다.
				if (scene->ReparentEntity(child, parentEntity) == EntityReparentResult::Success)
				{
					if (auto* transform = scene->GetRegistry().try_get<TransformComponent>(child.GetEntityHandle()))
					{
						transform->position = vec3(0.0f);
						transform->rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
						transform->eulerRotation = vec3(0.0f);
						transform->scale = vec3(1.0f);
					}
				}
				selection.SetSelectedEntity(child);
				m_RevealEntity = child.GetEntityHandle();
			}
			catch (const std::exception& error)
			{
				EDITOR_LOG_ERROR("Child entity creation failed: {}", error.what());
			}
		}
	}
	if (action.Duplicate && EntityClipboard::CopySelected(scene))
		EntityClipboard::Paste(scene);
	if (action.Unparent != entt::null)
	{
		const auto child = scene->FindEntity(action.Unparent);
		if (child)
		{
			auto& history = Application::Get().GetEditHistory();
			auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
			const auto result = scene->ReparentEntity(child);
			if (result == EntityReparentResult::Success)
			{
				if (before) history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.Reparent");
				m_RevealEntity = action.Unparent;
			}
		}
	}
	if (!action.DropPrefabFile.empty())
	{
		const auto parentEntity = action.DropPrefabTarget != entt::null ? scene->FindEntity(action.DropPrefabTarget) : Engine::Entity::Null();
		archive::JsonArchive ar;
		Engine::Entity spawned{};
		auto& history = Application::Get().GetEditHistory();
		if (!history.Enabled()) return;

		if (action.DropPrefabTarget != entt::null && !parentEntity)
		{
			m_HierarchyMessage = "Hierarchy.StaleEntityDrop";
			return;
		}

		if (!CanUseUIEditingTarget(*scene, parentEntity))
		{
			m_HierarchyMessage = "Hierarchy.EditFailed";
			return;
		}

		auto before = SceneEditSnapshot::Capture(*scene);
		if (!before)
		{
			m_HierarchyMessage = "History.CaptureFailed";
			return;
		}

		if (Engine::PrefabFile::Instantiate(*scene, ar, action.DropPrefabFile, spawned, parentEntity) == Engine::EResult::Success && spawned)
		{
			if (before) history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.InstantiatePrefab");
			SelectionManager::Get().SetSelectedEntity(spawned);
			NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"), LOCAL_FMT("Notification.PrefabInstantiated", Engine::Unicode::WideToUtf8(std::filesystem::path(action.DropPrefabFile).stem().wstring())), ELogLevel::Info, 3.0f);
			m_RevealEntity = spawned.GetEntityHandle();
			m_HierarchyMessage.clear();
		}
		else
		{
			NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"),
				LOCAL_FMT("Notification.PrefabInstantiateFailed",
					Engine::Unicode::WideToUtf8(std::filesystem::path(action.DropPrefabFile).filename().wstring())),
				ELogLevel::Error, 3.0f);
		}
	}
    if (action.RejectedDrop)
        m_HierarchyMessage = "Hierarchy.StaleEntityDrop";
    if (action.Move && action.Move->Position != EntityDropPosition::Into)
    {
        const auto& move = *action.Move;
        auto& history = Application::Get().GetEditHistory();
        auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
        if (history.Enabled() && !before)
            m_HierarchyMessage = "History.CaptureFailed";
        else
        {
            const auto result = scene->ReorderSiblings(move.Children, move.Target, move.Position == EntityDropPosition::After);
            if (result == SiblingReorderResult::Success)
            {
                if (before)
                    history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.ReorderEntities");
                m_RevealEntity = move.Anchor;
                auto& prefabMode = PrefabModeManager::Get();
                if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
                    prefabMode.MarkDirty();
            }
            if (result == SiblingReorderResult::Invalid)
                m_HierarchyMessage = "Hierarchy.ReorderSameParent";
            else
                m_HierarchyMessage.clear();
        }
    }
    else if (action.Move)
    {
        auto& history = Application::Get().GetEditHistory();
        auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
        const auto& move = *action.Move;
        const auto parent = scene->FindEntity(move.Target);
        std::vector<Engine::Entity> children;
        children.reserve(move.Children.size());
        bool editLocked = false;
        for (const auto entity : move.Children)
        {
            const auto child = scene->FindEntity(entity);
            children.push_back(child);
            editLocked |= child && TransformPropertyEditor::HasAnyLock(scene->GetRegistry(), entity);
        }
        const bool canCapture = !history.Enabled() || before;
        const auto result = !editLocked && canCapture && CanUseUIEditingTarget(*scene, parent) &&
            (parent || move.Target == entt::null) ?
            scene->ReparentEntities(children, parent) : EntityReparentResult::InvalidEntity;
        switch (result)
        {
        case EntityReparentResult::Success:
            history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.Reparent");
            m_RevealEntity = move.Anchor;
            if (auto& prefabMode = PrefabModeManager::Get(); prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
                prefabMode.MarkDirty();
            [[fallthrough]];
        case EntityReparentResult::Unchanged: m_HierarchyMessage.clear(); break;
        case EntityReparentResult::Cycle:
            m_HierarchyMessage = "Hierarchy.CycleRejected";
            break;
        case EntityReparentResult::InvalidTransform:
            m_HierarchyMessage = "Hierarchy.PreserveTransformFailed";
            break;
        case EntityReparentResult::DepthLimit:
            m_HierarchyMessage = "Hierarchy.DepthLimitReached"; break;
        default:
            m_HierarchyMessage = "Hierarchy.EditFailed"; break;
        }
        if (editLocked) m_HierarchyMessage = "Inspector.TransformUnlockBeforeReparent";
    }
	if (action.Copy)
	{
		EntityClipboard::CopySelected(scene);
	}
	if (action.Paste)
	{
		EntityClipboard::Paste(scene);
	}
	if (action.PasteAsChild != entt::null)
	{
		const auto parentEntity = scene->FindEntity(action.PasteAsChild);
		if (CanUseUIEditingTarget(*scene, parentEntity))
			EntityClipboard::Paste(scene, parentEntity);
		else
			m_HierarchyMessage = "Hierarchy.EditFailed";
	}
    if (!m_HierarchyMessage.empty()) EditorUI::TextWrappedDisabled(LOCAL_CSTR(m_HierarchyMessage));
	if (action.StartRename != entt::null)
	{
		const auto* nameComp = scene->GetRegistry().try_get<Engine::NameComponent>(action.StartRename);
		std::string currentName = nameComp ? Engine::Unicode::WideToUtf8(nameComp->name) : "Entity";
		m_EntityTree.StartRename(action.StartRename, currentName);
	}
	if (action.RenameEntity != entt::null && !action.NewName.empty())
	{
		auto* nameComp = scene->GetRegistry().try_get<Engine::NameComponent>(action.RenameEntity);
		if (nameComp && nameComp->name != action.NewName)
		{
			auto& history = Application::Get().GetEditHistory();
			auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
			nameComp->name = action.NewName;
			if (before)
				history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.EditProperty");
			auto& prefabMode = PrefabModeManager::Get();
			if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
				prefabMode.MarkDirty();
		}
	}
}

void HierarchyPanel::DrawEntityName(const wstring& name, bool isSelected)
{
}

bool HierarchyPanel::DeleteSelectedEntities(Engine::Scene* scene)
{
	if (!scene) return false;
	auto& selection = SelectionManager::Get();
	if (selection.IsPrimarySelectionLocked()) return false;
	const auto selectedEntities = selection.GetSelectedEntities();
	if (selectedEntities.empty()) return false;

	std::vector<entt::entity> deleteList;
	for (const auto entity : selectedEntities)
	{
		if (entity && entity.GetScene() == scene)
			deleteList.push_back(entity.GetEntityHandle());
	}
	if (deleteList.empty()) return false;

	std::unordered_set<entt::entity> deleteSet(deleteList.begin(), deleteList.end());
	auto& registry = scene->GetRegistry();
	auto& prefabMode = PrefabModeManager::Get();
	if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
	{
		if (const auto root = prefabMode.GetRootEntity())
		{
			auto current = root.GetEntityHandle();
			std::unordered_set<entt::entity> visited;
			while (current != entt::null)
			{
				if (!visited.insert(current).second || deleteSet.contains(current))
					return false;
				const auto* hierarchy = registry.try_get<Engine::HierarchyComponent>(current);
				current = hierarchy ? hierarchy->parent : entt::null;
			}
		}
	}

	std::vector<Engine::Entity> rootsToDelete;
	for (auto handle : deleteList)
	{
		entt::entity current = handle;
		bool hasSelectedAncestor = false;
		while (true)
		{
			const auto* hier = registry.try_get<Engine::HierarchyComponent>(current);
			if (!hier || hier->parent == entt::null) break;
			if (deleteSet.contains(hier->parent)) { hasSelectedAncestor = true; break; }
			current = hier->parent;
		}
		if (!hasSelectedAncestor)
		{
			if (const auto ent = scene->FindEntity(handle))
				rootsToDelete.push_back(ent);
		}
	}
	if (rootsToDelete.empty()) return false;

	auto& history = Application::Get().GetEditHistory();
	auto before = history.Enabled() ? SceneEditSnapshot::Capture(*scene) : SceneEditSnapshot{};
	if (!before) return false;

	bool deleted = false;
	selection.ClearSelection();
	for (const auto ent : rootsToDelete)
	{
		if (scene->DestroyEntity(ent))
			deleted = true;
	}
	if (deleted)
	{
		history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.DeleteEntity");
		if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
			prefabMode.MarkDirty();
	}
	return deleted;
}

void HierarchyPanel::TriggerSelectedEntityRename()
{
	auto& selection = SelectionManager::Get();
	const auto primary = selection.GetPrimarySelectedEntity();
	auto* scene = SceneManager::IsCreated() ? SceneManager::Get().GetCurrentScene() : nullptr;
	if (primary && scene && primary.GetScene() == scene)
	{
		Focus(); // 계층 패널을 전면화하고 포커스를 획득하여 인라인 InputText 활성화 보장
		const auto handle = primary.GetEntityHandle();
		const auto* nameComp = scene->GetRegistry().try_get<Engine::NameComponent>(handle);
		std::string currentName = nameComp ? Engine::Unicode::WideToUtf8(nameComp->name) : "Entity";
		m_EntityTree.StartRename(handle, currentName);
	}
}