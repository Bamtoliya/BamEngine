#pragma once
#include "InspectorPanel.h"
#include "EditorUI.h"
#include "Application.h"
#include "SelectionManager.h"
#include "LocalizationManager.h"
#include "Entity.h"
#include "Scene.h"
#include "ReflectionPropertyDrawer.h"
#include "ReflectionInspectorSupport.h"
#include "TransformSystem.h"
#include "TransformPropertyEditor.h"
#include "WorldComponents.h"
#include "RenderComponents.h"
#include "PhysicsComponent.h"
#include "AudioComponents.h"
#include "ResourceManager.h"
#include "Texture.h"
#include "UILayout.h"
#include "ReflectionRegistry.h"
#include "PrefabInstanceComponent.h"
#include "PlatformPath.h"
#include "PrefabModeManager.h"
#include "AnimationEvaluator.h"
#include "NotificationManager.h"
#include "SceneManager.h"
#include "PrefabFile.h"
#include "Archive/JsonArchive.h"
#include <imgui_internal.h>
#include "FileDialogs.h"
#include "ActionTimelineComponent.h"
#include "BoneNamePicker.h"
#include "AnimationSceneQuery.h"
#include "AnimationTimelinePanel.h"
#include "PIEManager.h"
#include "SplineComponent.h"
#include "SceneViewportPanel.h"
#include "SplineCurve.h"
#include "AssetPathPicker.h"
#include "GraphBindingComponent.h"
#include "TerrainComponent.h"
#include "TerrainUtility.h"
#include "AIControllerComponent.h"
#include "AIStateMachineAsset.h"
#include "AIBehaviorTreeAsset.h"
#include "EventBindingSystem.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <unordered_map>
#include <cfloat>

namespace
{
	bool IsAnimatorControllerFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".animator") || name.ends_with(".animator.json") || name.ends_with(".bamanimator") || name.ends_with(".bamanimator.json");
	}

	// 엔티티와 자손에서 처음 만나는 스키닝 렌더러의 스켈레톤. 본 이름 프로퍼티를 목록에서 고를 때 쓴다.
	// 애니메이터가 모델 루트가 아닌 노드에 붙어 있어도 찾도록, 자손에서 못 찾으면 조상으로 올라가며 그 하위를 찾는다.
	const Engine::Skeleton* FindEntitySkeleton(entt::registry& world, entt::entity entity)
	{
		while (entity != entt::null && world.valid(entity))
		{
			if (const auto* skeleton = Engine::FindSkeletonInHierarchy(world, entity)) return skeleton;
			const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(entity);
			entity = hierarchy ? hierarchy->parent : entt::null;
		}
		return nullptr;
	}

	bool IsActionTimelineFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".bamtimeline.json") || name.ends_with(".actiontimeline.json") || name.ends_with(".bamtimeline") || name.ends_with(".actiontimeline");
	}

	// 로직 그래프만 받는다. 셰이더 그래프도 같은 .bamgraph.json 확장자를 쓰므로 파일의 최상위 "Domain" 값을 읽는다.
	// 피커가 목록의 파일마다 매 프레임 물어볼 수 있어 수정 시각 기준으로 결과를 보관한다. 읽지 못한 파일은 받지 않는다.
	bool IsLogicGraphFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		if (!name.ends_with(".bamgraph.json") && !name.ends_with(".bamgraph")) return false;

		struct CachedDomain { std::filesystem::file_time_type WriteTime; bool IsLogic = false; };
		static std::unordered_map<std::wstring, CachedDomain> cache;

		const auto resolved = Engine::PlatformPath::ResolveUri(path);
		std::error_code ec;
		const auto writeTime = std::filesystem::last_write_time(resolved, ec);
		if (ec) return false;
		const auto key = resolved.generic_wstring();
		if (const auto found = cache.find(key); found != cache.end() && found->second.WriteTime == writeTime)
			return found->second.IsLogic;

		bool isLogic = false;
		if (std::ifstream file(resolved, std::ios::binary); file)
		{
			const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
			if (const auto keyPos = text.find("\"Domain\""); keyPos != std::string::npos)
			{
				const auto valuePos = text.find_first_not_of(" \t\r\n:", keyPos + 8);
				isLogic = valuePos != std::string::npos && text[valuePos] == '0' &&
					(valuePos + 1 >= text.size() || !std::isdigit(static_cast<unsigned char>(text[valuePos + 1])));
			}
		}
		cache[key] = { writeTime, isLogic };
		return isLogic;
	}

	bool IsAIDecisionFile(const std::filesystem::path& path)
	{
		const std::string name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".bamaifsm.json") || Engine::IsAIBehaviorTreeAssetPath(name);
	}

	// 고른 에셋(상태 머신·Behavior Tree)이 실제로 읽히고 런타임 인스턴스를 만들 수 있을 때만 받는다. 거부 사유는 로그에 남긴다.
	bool CanInstantiateAIDecisionAsset(const std::string& path)
	{
		const auto check = [&](auto asset)
		{
			if (!asset.LoadFromFile(path)) return false;
			Engine::AIBlackboard blackboard;
			std::string error;
			if (asset.Instantiate(blackboard, error)) return true;
			BAM_LOG(Warn, "Editor", "AI", "AI decision asset '{}' rejected: {}", path, error);
			return false;
		};
		return Engine::IsAIBehaviorTreeAssetPath(path) ? check(Engine::AIBehaviorTreeAsset()) : check(Engine::AIStateMachineAsset());
	}

	// 루트부터 실행 중 Task까지의 노드 이름. 실행 중 Task가 없으면 빈 문자열.
	std::string FormatAIBehaviorTreePath(const Engine::AIBehaviorTree& tree)
	{
		std::string path;
		for (Engine::AIBTNodeIndex node = tree.GetRunningTask(); node != Engine::AIInvalidBTNode; node = tree.GetParent(node))
		{
			path = path.empty() ? std::string(tree.GetNodeName(node)) : fmt::format("{} > {}", tree.GetNodeName(node), path);
		}
		return path;
	}

	std::string FormatAIBlackboardValue(const Engine::AIBlackboardValue& value)
	{
		return std::visit([](const auto& v) -> std::string
		{
			using T = std::decay_t<decltype(v)>;
			if constexpr (std::is_same_v<T, bool>) return v ? "true" : "false";
			else if constexpr (std::is_same_v<T, Engine::int32>) return std::to_string(v);
			else if constexpr (std::is_same_v<T, Engine::f32>) return fmt::format("{:.2f}", v);
			else if constexpr (std::is_same_v<T, Engine::vec3>) return fmt::format("({:.2f}, {:.2f}, {:.2f})", v.x, v.y, v.z);
			else return v == entt::null ? LOCAL("AIController.NoEntity") : fmt::format("#{}", entt::to_integral(v));
		}, value);
	}

	// PIE 중 실행 상태를 읽기 전용으로 표시한다. 편집 모드에서는 시스템이 돌지 않으므로 안내 문구만 보인다.
	void DrawAIControllerRuntime(const Engine::AIControllerRuntime& runtime)
	{
		ImGui::Spacing();
		ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", LOCAL_CSTR("AIController.Runtime"));
		const Engine::AIStateIndex state = runtime.machine ? runtime.machine->GetCurrentState() : Engine::AIInvalidState;
		if (!runtime.started || (!runtime.tree && state == Engine::AIInvalidState))
		{
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("AIController.NotRunning"));
			return;
		}

		if (runtime.tree)
		{
			const std::string path = FormatAIBehaviorTreePath(*runtime.tree);
			const std::string pathText = fmt::format("{}: {}", LOCAL("AIController.ExecutionPath"), path.empty() ? LOCAL("AIController.NoEntity") : path);
			EditorUI::TextEllipsis(pathText.c_str());
		}
		else
		{
			const std::string stateText = fmt::format("{}: {}", LOCAL("AIController.CurrentState"), runtime.machine->GetStateName(state));
			EditorUI::TextEllipsis(stateText.c_str());
		}

		std::vector<const std::pair<const std::string, Engine::AIBlackboardValue>*> entries;
		for (const auto& entry : runtime.blackboard.GetValues()) entries.push_back(&entry);
		std::ranges::sort(entries, {}, [](const auto* entry) { return entry->first; });

		ImGui::TextDisabled("%s", LOCAL_CSTR("AIController.Blackboard"));
		if (EditorUI::BeginPropertyTable("AIControllerBlackboard", EditorUI::InspectorPropertyTableStyle()))
		{
			for (const auto* entry : entries)
			{
				ImGui::PushID(entry->first.c_str());
				EditorUI::PropertyLabel(entry->first.c_str());
				EditorUI::PropertyValue();
				EditorUI::TextEllipsis(FormatAIBlackboardValue(entry->second).c_str());
				ImGui::PopID();
			}
			EditorUI::EndPropertyTable();
		}
	}

	// 아이콘과 색은 콘텐츠 브라우저의 Animator·Timeline 표시와 맞춘다.
	const Editor::AssetPathPickerDesc AnimatorControllerPicker{ { ICON_FA_DIAGRAM_PROJECT, ImVec4(0.95f, 0.50f, 0.85f, 1.0f), "ANIMATOR" }, IsAnimatorControllerFile };
	const Editor::AssetPathPickerDesc ActionTimelinePicker{ { ICON_FA_STOPWATCH, ImVec4(1.00f, 0.82f, 0.25f, 1.0f), "TIMELINE" }, IsActionTimelineFile };
	const Editor::AssetPathPickerDesc LogicGraphPicker{ { ICON_FA_CIRCLE_NODES, ImVec4(0.60f, 0.55f, 1.00f, 1.0f), "GRAPH" }, IsLogicGraphFile };
	const Editor::AssetPathPickerDesc AIDecisionPicker{ { ICON_FA_BRAIN, ImVec4(0.45f, 0.85f, 0.95f, 1.0f), "AI" }, IsAIDecisionFile };
}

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
		Engine::Entity* targetEntity = nullptr;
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
			for (auto* entity : SelectionManager::Get().GetSelectedEntities())
			{
				if (!entity || entity->GetScene() != currentScene) continue;

				const auto handle = entity->GetEntityHandle();
				if (!world.valid(handle) || currentScene->FindEntity(handle) != entity) continue;
				if (std::find(targets.begin(), targets.end(), handle) == targets.end())
					targets.push_back(handle);
			}
		}

		if (!m_IsLocked)
			targetEntity = targets.empty() ? nullptr : currentScene->FindEntity(targets.back());

		DrawHeaderBar(targetEntity, targets.size());

		if (targetEntity != nullptr && targets.size() <= 1)
		{
			DrawPrefabHeaderBar(*targetEntity);
			DrawModelMaterialRefresh(*targetEntity);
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
			else if (targetEntity != nullptr)
			{
				const uint64 entityHandleId = static_cast<uint64>(targetEntity->GetEntityHandle());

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

				DrawEntityProperties(*targetEntity);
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
}

void InspectorPanel::DrawHeaderBar(Engine::Entity* currentEntity, std::size_t selectionCount)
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
	else if (currentEntity != nullptr && currentEntity->GetScene() != nullptr)
	{
		auto& world = currentEntity->GetScene()->GetRegistry();
		const auto handle = currentEntity->GetEntityHandle();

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
		if (m_IsLocked && currentEntity && currentEntity->GetScene())
		{
			if (const auto* id = currentEntity->GetScene()->GetRegistry().try_get<Engine::IDComponent>(currentEntity->GetEntityHandle()))
				m_LockedEntityId = id->id;
		}
		else
		{
			m_LockedEntityId = 0;
		}
	}

	if (wasLocked) ImGui::PopStyleColor();

	ImGui::Separator();
}

void InspectorPanel::DrawPrefabHeaderBar(Engine::Entity& entity)
{
	auto* scene = entity.GetScene();
	if (!scene) return;

	auto& world = scene->GetRegistry();
	const auto handle = entity.GetEntityHandle();

	// 부모를 거슬러 올라가 PrefabInstanceComponent를 가진 루트 탐색
	entt::entity cur = handle;
	entt::entity rootHandle = entt::null;
	while (cur != entt::null)
	{
		if (world.all_of<Engine::PrefabInstanceComponent>(cur))
		{
			rootHandle = cur;
			break;
		}
		const auto* link = world.try_get<Engine::HierarchyComponent>(cur);
		cur = link ? link->parent : entt::null;
	}

	if (rootHandle == entt::null) return; // 프리팹 소속이 아님

	auto* prefabComp = world.try_get<Engine::PrefabInstanceComponent>(rootHandle);
	if (!prefabComp) return;

	Engine::Entity* rootEntity = scene->FindEntity(rootHandle);
	if (!rootEntity) return;

	const bool isRoot = (rootHandle == handle);
	std::filesystem::path prefabPath(prefabComp->prefabAssetPath);
	std::string prefabFileName = Engine::Unicode::WideToUtf8(prefabPath.filename().wstring());
	if (prefabFileName.empty()) prefabFileName = LOCAL("Prefab.MissingAsset");

	ImGui::Spacing();
	ImGui::AlignTextToFramePadding();

	// 루트 엔티티는 "Prefab: 에셋명", 자식 엔티티는 "(Child of Prefab: 에셋명)"으로 명확히 구분
	const std::string prefabAssetPathUtf8 = Engine::Unicode::WideToUtf8(prefabComp->prefabAssetPath);
	const std::string prefabHeaderText = isRoot
		? (std::string(ICON_FA_CUBES " ") + prefabFileName)
		: (std::string(ICON_FA_CUBE " ") + LOCAL_FMT("Prefab.ChildOf", prefabFileName));
	EditorUI::TextEllipsisColored(
		ImVec4(0.35f, 0.78f, 1.0f, isRoot ? 1.0f : 0.75f),
		prefabHeaderText.c_str(), 0.0f, prefabAssetPathUtf8.c_str());
	EditorUI::ToolbarLayout toolbar;
	if (toolbar.Button("OpenPrefab", ICON_FA_FOLDER_OPEN, "Prefab.Open"))
		PrefabModeManager::Get().EnterPrefabMode(prefabComp->prefabAssetPath);
	if (toolbar.Button("SelectPrefab", ICON_FA_LOCATION_ARROW, "Prefab.Select"))
		SelectionManager::Get().SetSelectedAsset(Engine::PlatformPath::ResolveUri(prefabPath));
	if (toolbar.Button("PrefabOverrides", ICON_FA_CARET_DOWN, "Prefab.Overrides"))
		ImGui::OpenPopup("PrefabOverridesPopup");

	if (ImGui::BeginPopup("PrefabOverridesPopup"))
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("Prefab.OverridesHeader"));
		ImGui::Separator();

		// 1. Apply All: 현재 인스턴스의 변경사항을 원본 .bamprefab.json에 덮어쓰기
		if (ImGui::MenuItem((std::string(ICON_FA_CHECK " ") + LOCAL("Prefab.ApplyAll")).c_str()))
		{
			archive::JsonArchive ar;
			const Engine::EResult res = Engine::PrefabFile::Save(*scene, ar, prefabComp->prefabAssetPath, *rootEntity);

			if (res == Engine::EResult::Success)
				NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"), LOCAL_FMT("Notification.PrefabApplied", prefabFileName), ELogLevel::Info, 3.0f);
			else
				NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"), LOCAL_FMT("Notification.PrefabSaveFailed", prefabFileName), ELogLevel::Error, 4.0f);
		}

		// 2. Revert All: 원본 파일에서 다시 인스턴스화하여 현재 인스턴스 복원.
		// 기존 트리를 삭제하면 이 프레임의 targetEntity가 무효가 되므로 여기서는 요청만 남긴다.
		const bool canEditScene = Application::Get().GetEditHistory().Enabled();
		if (ImGui::MenuItem((std::string(ICON_FA_ROTATE_LEFT " ") + LOCAL("Prefab.RevertAll")).c_str(), nullptr, false, canEditScene))
		{
			if (const auto* id = world.try_get<Engine::IDComponent>(rootHandle))
				m_PendingPrefabRevert = PrefabRevertRequest{ scene, id->id };
		}

		ImGui::Separator();

		// 3. Unpack: 프리팹 연결 해제 (루트의 컴포넌트 1개만 제거)
		if (ImGui::MenuItem((std::string(ICON_FA_LINK_SLASH " ") + LOCAL("Prefab.Unpack")).c_str()))
		{
			world.remove<Engine::PrefabInstanceComponent>(rootHandle);
			NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"), LOCAL("Notification.PrefabUnpacked"), ELogLevel::Info, 3.0f);
		}

		ImGui::EndPopup();
	}

	ImGui::Spacing();
	ImGui::Separator();
}

void InspectorPanel::ExecutePendingPrefabRevert()
{
	if (!m_PendingPrefabRevert) return;
	const auto request = *m_PendingPrefabRevert;
	m_PendingPrefabRevert.reset();

	// 요청 이후 씬이 바뀌었거나 편집할 수 없는 상태(PIE 등)면 아무것도 바꾸지 않는다.
	auto* scene = SceneManager::Get().GetCurrentScene();
	auto& history = Application::Get().GetEditHistory();
	if (!scene || scene != request.Scene || !history.Enabled()) return;

	auto* root = scene->FindEntityById(request.RootId);
	auto& world = scene->GetRegistry();
	const auto* prefab = root ? world.try_get<Engine::PrefabInstanceComponent>(root->GetEntityHandle()) : nullptr;
	if (!prefab || prefab->prefabAssetPath.empty()) return;

	const std::wstring prefabPath = prefab->prefabAssetPath;
	const std::string prefabName = Engine::Unicode::WideToUtf8(std::filesystem::path(prefabPath).filename().wstring());
	const auto title = LOCAL("ResourceType.Prefab");
	const auto fail = [&]() { NotificationManager::Get().AddNotification(title, LOCAL_FMT("Notification.PrefabRevertFailed", prefabName), ELogLevel::Error, 4.0f); };

	// 교체는 기존 트리를 삭제하며, DestroyEntity는 트리 밖에서 트리 안을 가리키는 참조를 비운다.
	// 새 트리의 엔티티로 참조를 옮길 대응이 아직 없으므로 그런 참조가 있으면 교체하지 않는다.
	const auto references = scene->CountExternalEntityReferences(*root);
	if (!references)
		return fail();
	if (*references > 0)
	{
		NotificationManager::Get().AddNotification(title, LOCAL_FMT("Notification.PrefabRevertBlockedByReferences", *references), ELogLevel::Warn, 5.0f);
		return;
	}

	const auto rootHandle = root->GetEntityHandle();
	const auto* link = world.try_get<Engine::HierarchyComponent>(rootHandle);
	const entt::entity parentHandle = link ? link->parent : entt::null;
	Engine::Entity* parent = parentHandle != entt::null ? scene->FindEntity(parentHandle) : nullptr;
	if (parentHandle != entt::null && !parent)
		return fail();

	auto before = SceneEditSnapshot::Capture(*scene);
	if (!before)
		return fail();

	// 원본이 없거나 손상되면 배치가 실패하고 기존 트리는 그대로 남는다.
	archive::JsonArchive ar;
	Engine::Entity* newRoot = nullptr;
	if (Engine::PrefabFile::Instantiate(*scene, ar, prefabPath, newRoot, parent) != Engine::EResult::Success || !newRoot)
		return fail();

	// 인스턴스를 놓은 자리(위치·회전)만 유지한다. 스케일은 프리팹이 정한 값이므로 원본 값으로 되돌린다.
	const auto newHandle = newRoot->GetEntityHandle();
	const auto* oldTransform = world.try_get<Engine::TransformComponent>(rootHandle);
	if (auto* newTransform = world.try_get<Engine::TransformComponent>(newHandle); oldTransform && newTransform)
	{
		newTransform->position = oldTransform->position;
		newTransform->eulerRotation = oldTransform->eulerRotation;
		(void)newTransform->SynchronizeRotation();
	}

	// 부모 아래 형제 순서를 유지하도록 새 루트를 기존 루트 바로 앞에 둔다(최상위 엔티티는 별도 순서가 없다).
	if (parent)
		(void)scene->ReorderSiblings(std::span<const entt::entity>(&newHandle, 1), rootHandle, false);

	if (!scene->DestroyEntity(*root))
	{
		// 기존 트리를 지울 수 없으면 새 트리를 제거해 요청 전 상태로 돌린다.
		if (!scene->DestroyEntity(*newRoot))
		{
			BAM_LOG(Error, "Editor", "Asset", "Revert All rollback failed; restoring the scene snapshot: {}", prefabName);
			SelectionManager::Get().ClearSelection();
			(void)before.Restore();
		}
		return fail();
	}

	SelectionManager::Get().SetSelectedEntity(newRoot);
	if (m_IsLocked)
	{
		if (const auto* id = world.try_get<Engine::IDComponent>(newHandle); id && !scene->FindEntityById(m_LockedEntityId))
			m_LockedEntityId = id->id;
	}

	history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "Prefab.RevertAll");
	auto& prefabMode = PrefabModeManager::Get();
	if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
		prefabMode.MarkDirty();

	NotificationManager::Get().AddNotification(title, LOCAL("Notification.PrefabReverted"), ELogLevel::Info, 3.0f);
}

void InspectorPanel::DrawModelMaterialRefresh(Engine::Entity& entity)
{
	auto* scene = entity.GetScene();
	if (!scene)
		return;

	const auto& world = scene->GetRegistry();
	const auto handle = entity.GetEntityHandle();
	if (!world.valid(handle))
		return;

	const bool isRoot = world.all_of<Engine::ModelInstanceComponent>(handle);
	const auto* source = world.try_get<Engine::ModelSourceComponent>(handle);
	const bool isPart = !isRoot && source && source->isMeshAttachment;
	const bool canRestoreMaterial = isPart && !source->useModelMaterial;
	const bool canRestoreMesh = isPart && !source->useModelMesh &&
		world.all_of<Engine::SkinnedMeshRendererComponent>(handle);

	if (!isRoot && !canRestoreMaterial && !canRestoreMesh)
		return;

	using Command = Engine::EResult(Engine::Scene::*)(const Engine::Entity&, bool&);
	Command command = nullptr;
	const char* actionKey = nullptr;

	auto& history = Application::Get().GetEditHistory();
	ImGui::BeginDisabled(!history.Enabled());

	if (isRoot && ImGui::Button(LOCAL_LABEL("Inspector.RefreshModelMaterials").c_str()))
	{
		command = &Engine::Scene::RefreshLinkedModelParts;
		actionKey = "Inspector.RefreshModelMaterials";
	}
	if (canRestoreMaterial && ImGui::Button(LOCAL_LABEL("Inspector.UseModelMaterial").c_str()))
	{
		command = &Engine::Scene::RestoreLinkedModelPartMaterial;
		actionKey = "Inspector.UseModelMaterial";
	}
	if (canRestoreMesh && ImGui::Button(LOCAL_LABEL("Inspector.UseModelMesh").c_str()))
	{
		command = &Engine::Scene::RestoreLinkedModelPartMesh;
		actionKey = "Inspector.UseModelMesh";
	}

	ImGui::EndDisabled();
	if (!command || !history.Enabled())
		return;

	auto before = SceneEditSnapshot::Capture(*scene);
	if (!before)
		return;

	bool changed = false;
	const auto result = (scene->*command)(entity, changed);
	if (result != Engine::EResult::Success)
	{
		const auto message = result == Engine::EResult::NotImplemented
			? LOCAL("Inspector.ModelMaterialRefreshConflict")
			: LOCAL("Inspector.ModelMaterialRefreshFailed");
		NotificationManager::Get().AddNotification(LOCAL(actionKey), message, ELogLevel::Warn);
		return;
	}

	if (!changed)
		return;

	history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), actionKey);
	auto& prefabMode = PrefabModeManager::Get();
	if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
		prefabMode.MarkDirty();
}

void InspectorPanel::DrawCommonComponents(Engine::Scene& scene, std::span<const entt::entity> entities)
{
	ImGui::TextUnformatted(LOCAL_CSTR("Inspector.CommonComponents"));
	ImGui::Separator();

	if (!Engine::ReflectionRegistry::IsCreated())
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.ReflectionUnavailable"));
		return;
	}

	const auto& world = scene.GetRegistry();
	const auto entries = Engine::ReflectionRegistry::Get().GetComponentEntries();
	std::size_t commonCount = 0;

	for (const auto& entry : entries)
	{
		if (!entry.ReflectionType || !entry.Has) continue;
		if (!ReflectionPropertyDrawer::IsVisible(*entry.ReflectionType)) continue;

		if (entry.Type == std::type_index(typeid(Engine::NameComponent)) ||
			entry.Type == std::type_index(typeid(Engine::IDComponent))) continue;

		const bool common = std::all_of(entities.begin(), entities.end(), [&](entt::entity entity)
			{
				return entry.Has(world, entity);
			});
		if (!common) continue;

		const auto label = LocalizeInspectorText(entry.Name);
		ImGui::BulletText("%s", label.c_str());

		if (entry.Type == std::type_index(typeid(Engine::FlagComponent)))
		{
			ImGui::PushID(entry.ReflectionType->QualifiedName.c_str());
			DrawCommonFlags(scene, entities);
			ImGui::PopID();
		}
		else if (entry.Type == std::type_index(typeid(Engine::TransformComponent)))
		{
			ImGui::PushID(entry.ReflectionType->QualifiedName.c_str());
			DrawCommonTransformVector(scene, entities, TransformEditMode::Translation);
			DrawCommonTransformVector(scene, entities, TransformEditMode::Rotation);
			DrawCommonTransformVector(scene, entities, TransformEditMode::Scale);
			ImGui::PopID();
		}
		else
		{
			DrawCommonReflectedProperties(scene, entities, entry);
		}

		++commonCount;
	}

	if (commonCount == 0)
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.NoCommonComponents"));
}
void InspectorPanel::DrawCommonTransformVector(Engine::Scene& scene, std::span<const entt::entity> entities, TransformEditMode mode)
{
	using Transform = Engine::TransformComponent;
	if (entities.empty()) return;

	glm::vec3 Transform::* member = nullptr;
	const char* labelKey = nullptr;
	const char* hintKey = nullptr;

	switch (mode)
	{
	case TransformEditMode::Translation:
		member = &Transform::position;
		labelKey = "PROP_POSITION";
		hintKey = "Inspector.MultiPositionHint";
		break;
	case TransformEditMode::Rotation:
		member = &Transform::eulerRotation;
		labelKey = "PROP_EULER_ROTATION";
		hintKey = "Inspector.MultiRotationHint";
		break;
	case TransformEditMode::Scale:
		member = &Transform::scale;
		labelKey = "PROP_SCALE";
		hintKey = "Inspector.MultiScaleHint";
		break;
	default:
		return;
	}

	auto& world = scene.GetRegistry();
	auto& history = Application::Get().GetEditHistory();
	std::string selectionId = std::to_string(history.Revision());

	for (const auto entity : entities)
	{
		const auto* identity = world.try_get<Engine::IDComponent>(entity);
		if (!identity || identity->id == 0)
		{
			EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.MultiEditUnavailable"));
			return;
		}
		selectionId += "/" + std::to_string(identity->id);
	}

	ImGui::PushID(static_cast<const void*>(&scene));
	ImGui::PushID(selectionId.c_str());
	ImGui::PushID(static_cast<int>(mode));
	ImGui::TextUnformatted(LOCAL_CSTR(labelKey));
	ImGui::TextWrapped("%s", LOCAL_CSTR(hintKey));

	constexpr const char* axes[] = { "X", "Y", "Z" };
	for (int axis = 0; axis < 3; ++axis)
	{
		ImGui::PushID(axis);

		const float first = (world.get<Transform>(entities.front()).*member)[axis];
		const bool mixed = std::any_of(entities.begin(), entities.end(), [&](entt::entity entity)
			{
				return (world.get<Transform>(entity).*member)[axis] != first;
			});

		char buffer[64]{};
		if (!mixed)
		{
			const auto text = fmt::format("{:.9g}", first);
			std::copy(text.begin(), text.end(), buffer);
		}

		const auto settings = TransformPropertyEditor::GetCommonAxisSettings(world, entities, mode, axis);
		const bool canEdit = history.Enabled() && settings.has_value();
		auto* storage = ImGui::GetStateStorage();
		const ImGuiID errorId = ImGui::GetID("Error");

		ImGui::TextUnformatted(axes[axis]);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::BeginDisabled(!canEdit);

		const auto flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll |
			ImGuiInputTextFlags_CharsScientific;
		const bool requested = ImGui::InputTextWithHint("##Value", LOCAL_CSTR("Inspector.MixedValues"),
			buffer, sizeof(buffer), flags);

		if (!settings && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("Inspector.MultiTransformPolicyHint"));

		ImGui::EndDisabled();

		if (canEdit && requested)
		{
			storage->SetInt(errorId, 0);
			const char* begin = buffer;
			const char* end = buffer + std::strlen(buffer);
			if (begin != end && *begin == '+') ++begin;

			float value = 0.0f;
			const auto parsed = std::from_chars(begin, end, value);

			if (parsed.ec != std::errc{} || parsed.ptr != end)
			{
				storage->SetInt(errorId, 1);
			}
			else
			{
				auto before = SceneEditSnapshot::Capture(scene, entities);
				if (!before)
				{
					storage->SetInt(errorId, 2);
				}
				else
				{
					const auto result = TransformPropertyEditor::SetVectorAxis(world, entities, mode, axis, value);
					if (result == TransformBatchResult::Rejected)
						storage->SetInt(errorId, 1);
					else if (result == TransformBatchResult::Changed)
					{
						history.Record(std::move(before), SceneEditSnapshot::Capture(scene, entities), "History.Command.Transform");

						auto& prefabMode = PrefabModeManager::Get();
						if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == &scene)
							prefabMode.MarkDirty();
					}
				}
			}
		}

		const int error = storage->GetInt(errorId, 0);
		if (error == 1) EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.MultiTransformRejected"));
		if (error == 2) EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.MultiEditUnavailable"));

		ImGui::PopID();
	}

	ImGui::PopID();
	ImGui::PopID();
	ImGui::PopID();
}
void InspectorPanel::DrawCommonFlags(Engine::Scene& scene, std::span<const entt::entity> entities)
{
	using Flag = Engine::FlagComponent;
	if (entities.empty()) return;

	auto& world = scene.GetRegistry();
	const auto* type = Engine::ReflectionRegistry::Get().GetRegistry().FindType<Flag>();
	const auto* property = type ? type->FindProperty("flags") : nullptr;
	if (!property) return;

	const auto metadataBool = [&](const char* key, bool fallback)
		{
			const auto* metadata = property->Metadata.Find(key);
			const auto* value = metadata ? std::get_if<bool>(metadata) : nullptr;
			return value ? *value : fallback;
		};

	const bool editable = property->CanWrite() && metadataBool("Editable", false) &&
		!metadataBool("ReadOnly", false);

	const bool locked = std::any_of(entities.begin(), entities.end(), [&](entt::entity entity)
		{
			const auto& settings = GetReflectionEntityEditState(world, entity).Components[type->QualifiedName];
			const auto vector = settings.Vectors.find(property->Name);
			return settings.ReadOnlyProperties.contains(property->Name) ||
				(vector != settings.Vectors.end() && vector->second.Locked);
		});

	auto& history = Application::Get().GetEditHistory();
	auto before = history.Enabled() ? SceneEditSnapshot::Capture(scene, entities) : SceneEditSnapshot{};

	ImGui::TextWrapped("%s", LOCAL_CSTR("Inspector.LocalFlagsHint"));

	const auto drawFlag = [&](const char* labelKey, const char* widgetId, auto getter, auto setter)
		{
			const bool first = (world.get<Flag>(entities.front()).*getter)();
			const bool mixed = std::any_of(entities.begin(), entities.end(), [&](entt::entity entity)
				{
					return (world.get<Flag>(entity).*getter)() != first;
				});

			bool value = mixed ? false : first;
			const bool canEdit = history.Enabled() && before && editable && !locked;

			ImGui::PushID(widgetId);
			ImGui::BeginDisabled(!canEdit);
			ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
			const bool requested = ImGui::Checkbox(LOCAL_LABEL(labelKey).c_str(), &value);
			ImGui::PopItemFlag();

			if (mixed && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", LOCAL_CSTR("Inspector.MixedFlagsHint"));

			ImGui::EndDisabled();
			ImGui::PopID();

			if (!canEdit || !requested) return;

			for (const auto entity : entities)
			{
				auto& flag = world.get<Flag>(entity);
				(flag.*setter)(value);
			}

			scene.UpdateHierarchyFlags();

			auto after = SceneEditSnapshot::Capture(scene, entities);
			history.Record(before, after, "History.Command.EditProperty");
			before = std::move(after);

			auto& prefabMode = PrefabModeManager::Get();
			if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == &scene)
				prefabMode.MarkDirty();
		};

	drawFlag("Hierarchy.Active", "Active", &Flag::IsActive, &Flag::SetActive);
	drawFlag("Hierarchy.Visible", "Visible", &Flag::IsVisible, &Flag::SetVisible);

	if (history.Enabled() && !before)
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.MultiEditUnavailable"));
}

static bool IsInvalidSplineClose(const Engine::SplineComponent& spline, bool wasClosed)
{
	return !wasClosed && spline.Closed && !spline.IsValid();
}

void InspectorPanel::DrawCommonReflectedProperties(Engine::Scene& scene, std::span<const entt::entity> entities, const Engine::ComponentReflectionEntry& entry)
{
	if (entities.empty() || !entry.ReflectionType || !entry.Edit || !entry.Has) return;
	const auto& type = *entry.ReflectionType;

	const bool allowFloats =
		entry.Type != std::type_index(typeid(Engine::CanvasComponent)) &&
		entry.Type != std::type_index(typeid(Engine::RectTransformComponent)) &&
		entry.Type != std::type_index(typeid(Engine::UIImageComponent)) &&
		entry.Type != std::type_index(typeid(Engine::UIButtonComponent)) &&
		entry.Type != std::type_index(typeid(Engine::ColliderComponent)) &&
		entry.Type != std::type_index(typeid(Engine::Collider2DComponent));

	const bool hasFloats = std::any_of(type.Properties.begin(), type.Properties.end(), [](const auto& property)
		{
			return property.template IsValueType<float>();
		});
	if (!allowFloats && hasFloats)
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.MultiFloatValidationRequired"));

	if (std::none_of(type.Properties.begin(), type.Properties.end(), [&](const auto& property)
		{
			return property.template IsValueType<bool>() || (allowFloats && property.template IsValueType<float>());
		})) return;

	auto& world = scene.GetRegistry();
	if (!entry.MatchesStorage(world)) return;

	auto& history = Application::Get().GetEditHistory();
	std::string selectionId = std::to_string(history.Revision());
	std::vector<reflection::ObjectView> objects;
	std::vector<const ReflectionObjectEditSettings*> settings;
	const bool isSpline = entry.Type == std::type_index(typeid(Engine::SplineComponent));
	std::vector<std::pair<Engine::SplineComponent*, bool>> splineStates;

	for (const auto entity : entities)
	{
		if (!world.valid(entity) || !entry.Has(world, entity)) return;
		const auto* identity = world.try_get<Engine::IDComponent>(entity);
		if (!identity || identity->id == 0) return;

		if (isSpline)
		{
			auto& spline = world.get<Engine::SplineComponent>(entity);
			splineStates.emplace_back(&spline, spline.Closed);
		}
		objects.push_back(entry.Edit(world, entity));
		settings.push_back(&GetReflectionEntityEditState(world, entity).Components[type.QualifiedName]);
		selectionId += "/" + std::to_string(identity->id);
	}

	auto before = history.Enabled() ? SceneEditSnapshot::Capture(scene, entities) : SceneEditSnapshot{};

	ImGui::PushID(static_cast<const void*>(&scene));
	ImGui::PushID(selectionId.c_str());
	ImGui::PushID(type.QualifiedName.c_str());
	ImGui::BeginDisabled(!history.Enabled() || !before);

	bool changed = ReflectionPropertyDrawer::DrawCommonBoolProperties(type, objects,
		&Engine::ReflectionRegistry::Get().GetRegistry(), settings);

	if (allowFloats)
	{
		changed |= ReflectionPropertyDrawer::DrawCommonFloatProperties(type, objects,
			&Engine::ReflectionRegistry::Get().GetRegistry(), settings);
	}

	ImGui::EndDisabled();
	ImGui::PopID();
	ImGui::PopID();
	ImGui::PopID();

	if (history.Enabled() && !before)
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.MultiEditUnavailable"));

	if (!changed) return;

	const bool rejectedSplineClose = std::any_of(splineStates.begin(), splineStates.end(), [](const auto& state)
		{
			return IsInvalidSplineClose(*state.first, state.second);
		});

	if (rejectedSplineClose)
	{
		for (const auto& [spline, wasClosed] : splineStates)
			spline->Closed = wasClosed;

		NotificationManager::Get().AddNotification(
			LOCAL("STRUCT_SPLINE"), LOCAL("Spline.InvalidData"), ELogLevel::Warn);
		return;
	}

	for (const auto entity : entities)
	{
		if (entry.Type == std::type_index(typeid(Engine::CameraComponent)))
			world.get<Engine::CameraComponent>(entity).InvalidateCache();
		if (entry.Type == std::type_index(typeid(Engine::LightComponent)))
			world.get<Engine::LightComponent>(entity).InvalidateCache();
	}

	history.Record(std::move(before), SceneEditSnapshot::Capture(scene, entities), "History.Command.EditProperty");

	auto& prefabMode = PrefabModeManager::Get();
	if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == &scene)
		prefabMode.MarkDirty();
}

EResult InspectorPanel::SetSelectedEntity(Engine::Entity* entity)
{
	SelectionManager::Get().SetSelectedEntity(entity);
	return EResult::Success;
}

static bool TryInitializeAppendedSplinePoint(Engine::SplineComponent& spline)
{
	auto& points = spline.Points;
	if (points.empty() || points.size() > Engine::SplineComponent::MaxControlPoints)
		return false;

	const size_t oldCount = points.size() - 1;
	if (oldCount == 0)
		return true;

	auto& added = points.back();
	const auto& last = points[oldCount - 1];

	if (spline.Closed && oldCount >= 3)
	{
		std::array<glm::vec3, Engine::SplineComponent::MaxControlPoints> positions{};
		for (size_t i = 0; i < oldCount; ++i)
			positions[i] = points[i].Position;

		const double parameter = 1.0 - 0.5 / static_cast<double>(oldCount);
		const auto previousPositions = std::span<const glm::vec3>(positions.data(), oldCount);
		Engine::SplineSample sample;
		if (!Engine::SplineCurve::Evaluate(previousPositions, true, parameter, sample))
			return false;

		added.Position = sample.Position;
		added.RollDegrees = std::lerp(last.RollDegrees, points.front().RollDegrees, 0.5f);
		return std::isfinite(added.RollDegrees);
	}

	glm::dvec3 step(0.0, 0.0, 1.0);
	if (oldCount >= 2 && last.Position != points[oldCount - 2].Position)
		step = glm::dvec3(last.Position) - glm::dvec3(points[oldCount - 2].Position);

	const glm::dvec3 position = glm::dvec3(last.Position) + step;
	const double limit = (std::numeric_limits<float>::max)();
	for (int axis = 0; axis < 3; ++axis)
	{
		if (!std::isfinite(position[axis]) || std::abs(position[axis]) > limit)
			return false;
	}

	added.Position = glm::vec3(position);
	added.RollDegrees = last.RollDegrees;
	return added.Position != last.Position && std::isfinite(added.RollDegrees);
}

void InspectorPanel::DrawEntityProperties(Engine::Entity& entity)
{
	Engine::Scene* scene = entity.GetScene();

	if (scene == nullptr)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.NoScene"));
		return;
	}

	auto& world = scene->GetRegistry();
	const entt::entity handle = entity.GetEntityHandle();

	if (!world.valid(handle))
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.EntityUnavailable"));
		return;
	}

	auto& entityEditState = GetReflectionEntityEditState(world, handle);

	const auto* registry = Engine::ReflectionRegistry::IsCreated() ?
		&Engine::ReflectionRegistry::Get().GetRegistry() : nullptr;

	ImGui::TextUnformatted(LOCAL_CSTR("Inspector.Components"));
	ImGui::Separator();
	const std::string entityId = std::to_string(entt::to_integral(entity.GetEntityHandle()));

	ImGui::PushID(static_cast<const void*>(scene));
	ImGui::PushID(entityId.c_str());

	std::size_t componentCount = 0;
	bool refreshWorldMatrices = false;
	bool anyChanged = false;
	bool componentEnableChanged = false;
	const std::array targets{ handle };
	auto& history = Application::Get().GetEditHistory();

	const bool cacheValid = m_CachedSnapshot && m_CachedEntity == handle &&
		m_CachedScene == scene && m_CachedRevision == history.Revision();

	if (!cacheValid && history.Enabled())
	{
		m_CachedSnapshot = SceneEditSnapshot::Capture(*scene, targets);
		m_CachedEntity = handle;
		m_CachedScene = scene;
		m_CachedRevision = history.Revision();
	}
	else if (!history.Enabled())
	{
		m_CachedSnapshot = {};
		m_CachedEntity = entt::null;
		m_CachedScene = nullptr;
		m_CachedRevision = 0;
	}

	SceneEditSnapshot before = m_CachedSnapshot;
	ImGui::BeginDisabled(!history.Enabled() || !before);

	struct ReflectedItem
	{
		const reflection::TypeInfo* type = nullptr;
		reflection::ObjectView object;
	};
	std::vector<ReflectedItem> items;

	const auto result = scene->ForEachReflectedComponent(entity,
		[&](const reflection::TypeInfo& type, const reflection::ObjectView& object)
		{
			if (!ReflectionPropertyDrawer::IsVisible(type)) return true;
			if (object.Is<Engine::NameComponent>() || object.Is<Engine::IDComponent>()) return true;
			items.push_back({ &type, object });
			return true;
		});

	// 엔티티의 컴포넌트 표시 순서(ComponentOrder) 동기화 및 정렬
	auto& order = entityEditState.ComponentOrder;
	std::erase_if(order, [&](const std::string& name)
		{
			return std::ranges::none_of(items, [&](const auto& item) { return item.type->QualifiedName == name; });
		});
	for (const auto& item : items)
	{
		if (std::ranges::find(order, item.type->QualifiedName) == order.end())
			order.push_back(item.type->QualifiedName);
	}
	std::ranges::sort(items, [&](const auto& a, const auto& b)
		{
			const auto itA = std::ranges::find(order, a.type->QualifiedName);
			const auto itB = std::ranges::find(order, b.type->QualifiedName);
			return itA < itB;
		});

	std::string componentToRemove;
	for (std::size_t i = 0; i < items.size(); ++i)
	{
		const auto& [typePtr, object] = items[i];
		const auto& type = *typePtr;
		++componentCount;

		// 헤더바에서만 띄울 컨텍스트 메뉴 람다 정의
		auto drawHeaderMenu = [&]()
			{
				const bool isRemovable = !object.Is<Engine::TransformComponent>();
				if (ImGui::MenuItem(LOCAL_LABEL("Inspector.MoveUp").c_str(), nullptr, false, i > 0))
				{
					std::swap(order[i], order[i - 1]);
				}
				if (ImGui::MenuItem(LOCAL_LABEL("Inspector.MoveDown").c_str(), nullptr, false, i + 1 < items.size()))
				{
					std::swap(order[i], order[i + 1]);
				}
				ImGui::Separator();
				if (ImGui::MenuItem(LOCAL_LABEL("Inspector.RemoveComponent").c_str(), nullptr, false, isRemovable))
				{
					componentToRemove = type.QualifiedName;
				}
			};

		Engine::TransformComponent* transform = nullptr;
		if (object.Is<Engine::TransformComponent>() && !object.IsReadOnly())
			transform = scene->GetRegistry().try_get<Engine::TransformComponent>(handle);

		if (transform != nullptr)
		{
			const glm::quat previousRotation = transform->rotation;
			const glm::vec3 previousEuler = transform->eulerRotation;
			if (!transform->SynchronizeRotation())
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.RotationRestored"));
			refreshWorldMatrices |= transform->rotation != previousRotation || transform->eulerRotation != previousEuler;
		}

		auto& componentSettings = entityEditState.Components[type.QualifiedName];
		bool changed = false;
		std::optional<bool> requestedEnable;
		const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(std::string_view(type.QualifiedName));
		ComponentHeaderActions headerActions;
		headerActions.DrawMenu = drawHeaderMenu;

		// 본 이름 프로퍼티는 이 컴포넌트가 묶인 모델의 스켈레톤에서 고른다. 소켓 부착은 대상 엔티티의 스켈레톤을 쓴다.
		const Engine::Skeleton* boneSkeleton = nullptr;
		if (object.Is<Engine::AnimatorComponent>() || type.QualifiedName == "Engine::AnimationIKComponent")
			boneSkeleton = FindEntitySkeleton(world, handle);
		else if (const auto* socket = world.try_get<Engine::SocketAttachmentComponent>(handle); socket && object.Is<Engine::SocketAttachmentComponent>())
			boneSkeleton = FindEntitySkeleton(world, socket->targetEntity);
		const BoneNameSkeletonScope boneNameScope(boneSkeleton);
		// 이벤트 바인딩의 Graph·Script 대상 후보는 대상 엔티티(targetEntity, 0이면 이 엔티티)의 그래프·스크립트에서 고른다.
		std::function<std::vector<std::string>(Engine::EEventBindingKind, std::uint64_t)> eventGraphTags;
		if (object.Is<Engine::EventBindingComponent>())
			eventGraphTags = [scene, &world, handle](Engine::EEventBindingKind kind, std::uint64_t targetId)
			{
				const auto* target = targetId != 0 ? scene->FindEntityById(targetId) : nullptr;
				const auto entity = targetId == 0 ? handle : target ? target->GetEntityHandle() : entt::null;
				return Engine::EventBindingSystem::GetTargetCandidates(kind, &world, entity);
			};
		const EventBindingGraphTagsScope eventGraphTagsScope(eventGraphTags ? &eventGraphTags : nullptr);
		if (entry)
		{
			headerActions.Enabled = entry->IsEnabled(world, handle);
			if (!entry->CanDisable()) headerActions.EnableTooltipKey = "Inspector.ComponentAlwaysEnabled";
			headerActions.EnableProperty = entry->FindEnableProperty();
			if (entry->CanDisable() && !object.IsReadOnly() &&
				(!headerActions.EnableProperty ||
					!componentSettings.ReadOnlyProperties.contains(headerActions.EnableProperty->Name)))
				headerActions.SetEnabled = [&](bool enabled) { requestedEnable = enabled; };
		}

		const auto drawCollider = [&]<typename T>()
		{
			auto& current = world.get<T>(handle);
			T candidate = current;
			if (!ReflectionPropertyDrawer::DrawObject(type, reflection::ObjectView::From(candidate),
				registry, &componentSettings, &headerActions)) return false;
			if (!TryCommitInspectorCollider(current, std::move(candidate)))
			{
				EditorUI::TextWrappedDisabled(LocalizeInspectorText("Inspector.InvalidValue").c_str());
				return false;
			}
			return true;
		};
		const auto drawUI = [&]<typename T>()
		{
			auto& current = world.get<T>(handle);
			T candidate = current;
			if (!ReflectionPropertyDrawer::DrawObject(type, reflection::ObjectView::From(candidate),
				registry, &componentSettings, &headerActions)) return false;
			if (!Engine::UILayout::IsValid(candidate))
			{
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.LayoutRejected"));
				return false;
			}
			const T previous = current;
			current = candidate;
			const auto canvas = Engine::UILayout::FindCanvas(world, handle);
			std::vector<Engine::UIElementLayout> layouts;
			if (canvas != entt::null && !Engine::UILayout::Build(world, canvas, layouts))
			{
				current = previous;
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.CanvasInvalidated"));
				return false;
			}
			return true;
		};

		if (transform)
		{
			auto candidate = *transform;
			// 랜드스케이프 타일 Transform은 격자에서 계산되므로 읽기 전용으로 보인다(R1-2). 저장되는 편집 상태는 건드리지 않는다.
			auto tileSettings = componentSettings;
			const bool landscapeTile = Engine::TerrainUtility::IsLandscapeTile(world, handle);
			if (landscapeTile) tileSettings.ReadOnlyProperties.insert({ "position", "eulerRotation", "scale", "absolute" });
			if (ReflectionPropertyDrawer::DrawObject(type, reflection::ObjectView::From(candidate),
				registry, landscapeTile ? &tileSettings : &componentSettings, &headerActions))
			{
				changed = TransformPropertyEditor::ApplyCandidate(world, handle, candidate);
				if (!changed) EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.TransformRejected"));
			}
		}
		else if (object.Is<Engine::CanvasComponent>()) changed = drawUI.operator() < Engine::CanvasComponent > ();
		else if (object.Is<Engine::RectTransformComponent>()) changed = drawUI.operator() < Engine::RectTransformComponent > ();
		else if (object.Is<Engine::UIImageComponent>()) changed = drawUI.operator() < Engine::UIImageComponent > ();
		else if (object.Is<Engine::UIButtonComponent>()) changed = drawUI.operator() < Engine::UIButtonComponent > ();
		else if (object.Is<Engine::UITextComponent>()) changed = drawUI.operator() < Engine::UITextComponent > ();
		else if (object.Is<Engine::ColliderComponent>()) changed = drawCollider.operator() < Engine::ColliderComponent > ();
		else if (object.Is<Engine::Collider2DComponent>()) changed = drawCollider.operator() < Engine::Collider2DComponent > ();
		else if (object.Is<Engine::AudioSourceComponent>())
		{
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
				auto& audioSource = world.get<Engine::AudioSourceComponent>(handle);
				ImGui::Spacing();
				if (audioSource.IsPlaying())
				{
					ImGui::TextColored(ImVec4(0.2f, 0.9f, 0.2f, 1.f), "%s", LOCAL_CSTR("AudioPreview.Playing"));
					ImGui::SameLine();
					if (ImGui::Button(LOCAL_LABEL("EditorCommon.Stop").c_str())) audioSource.Stop();
					ImGui::SameLine();
					if (ImGui::Button(LOCAL_LABEL("EditorCommon.Pause").c_str())) audioSource.Pause();
				}
				else
				{
					ImGui::TextDisabled("%s", LOCAL_CSTR("AudioPreview.Stopped"));
					ImGui::SameLine();
					if (ImGui::Button(LOCAL_LABEL("EditorCommon.Play").c_str())) audioSource.Play();
				}
			}
		}
		else if (object.Is<Engine::SpriteAnimationComponent>())
		{
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
			auto& anim = world.get<Engine::SpriteAnimationComponent>(handle);
			auto* renderer = world.try_get<Engine::SpriteRendererComponent>(handle);
			ImGui::Spacing();
			ImGui::Separator();
			const int frameCount = static_cast<int>(anim.frames.size());
			if (frameCount <= 0)
			{
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("SpriteAnimation.NoFrames"));
			}
			else
			{
				// 1. 타임라인 프레임 슬라이더
				int currentFrame = anim.currentFrameIndex;
				ImGui::AlignTextToFramePadding();
				ImGui::Text("%s", LOCAL_CSTR("SpriteAnimation.Timeline"));
				ImGui::SameLine();
				ImGui::SetNextItemWidth(-FLT_MIN); // 남은 가용 폭을 100% 꽉 채움
				const std::string sliderLabel = fmt::format("{} / {}", currentFrame + 1, frameCount);
				if (ImGui::SliderInt("##AnimTimelineSlider", &currentFrame, 0, frameCount - 1, sliderLabel.c_str()))
				{
					anim.SetFrame(currentFrame);
					if (renderer&& currentFrame >= 0 && currentFrame < frameCount)
						renderer->spriteHandle = anim.frames[currentFrame];
					changed = true;
				}
				// 2. 에디터 뷰포트 실시간 미리보기 재생 컨트롤
				static bool s_EditorPreviewActive = false;
				static entt::entity s_PreviewEntity = entt::null;
				const bool isPreviewing = (s_EditorPreviewActive && s_PreviewEntity == handle);
				EditorUI::ToolbarLayout playbackToolbar;
				if (isPreviewing)
				{
					const float dt = ImGui::GetIO().DeltaTime;
					const float fps = anim.framesPerSecond > 0.0f ? anim.framesPerSecond : 12.0f;
					const float frameDuration = std::max(1.0f / fps, 0.001f);
					anim.elapsedTime += dt * std::abs(anim.playRate);
					while (anim.elapsedTime >= frameDuration)
					{
						anim.elapsedTime -= frameDuration;
						anim.currentFrameIndex = (anim.currentFrameIndex + 1) % frameCount;
						if (renderer) renderer->spriteHandle = anim.frames[anim.currentFrameIndex];
					}
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.2f, 0.9f, 0.2f, 1.0f));
					playbackToolbar.Text(LOCAL_CSTR("SpriteAnimation.Previewing"), false);
					ImGui::PopStyleColor();

					if (playbackToolbar.Button("SpriteAnimation.Pause", ICON_FA_PAUSE, "SpriteAnimation.Pause"))
						s_EditorPreviewActive = false;

					if (playbackToolbar.Button("SpriteAnimation.Stop", ICON_FA_STOP, "SpriteAnimation.Stop"))
					{
						s_EditorPreviewActive = false;
						anim.SetFrame(0);
						if (renderer && !anim.frames.empty()) renderer->spriteHandle = anim.frames[0];
					}
				}
				else
				{
					playbackToolbar.Text(LOCAL_CSTR("SpriteAnimation.Stopped"));

					if (playbackToolbar.Button("SpriteAnimation.Preview", ICON_FA_PLAY, "SpriteAnimation.Preview"))
					{
						s_EditorPreviewActive = true;
						s_PreviewEntity = handle;
					}

					if (playbackToolbar.Button("SpriteAnimation.Reset", ICON_FA_ROTATE_LEFT, "SpriteAnimation.Reset"))
					{
						anim.SetFrame(0);
						if (renderer && !anim.frames.empty()) renderer->spriteHandle = anim.frames[0];
					}
				}
				if (!renderer)
				{
					ImGui::Spacing();
					EditorUI::TextWrappedColored(ImVec4(1.0f, 0.7f, 0.2f, 1.0f), LOCAL_CSTR("SpriteAnimation.MissingRendererWarning"));
				}
			}
			}
		}
		else if (object.Is<Engine::AnimatorComponent>())
		{
			componentSettings.HiddenProperties.insert("controllerPath");
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
			auto& animator = world.get<Engine::AnimatorComponent>(handle);
			auto findSkinnedRenderer = [&](auto& self, entt::entity cur) -> Engine::SkinnedMeshRendererComponent*
				{
					if (auto* sr = world.try_get<Engine::SkinnedMeshRendererComponent>(cur)) return sr;
					const auto* hier = world.try_get<Engine::HierarchyComponent>(cur);
					if (!hier) return nullptr;
					for (entt::entity child : hier->children)
					{
						if (!world.valid(child)) continue;
						if (auto* sr = self(self, child)) return sr;
					}
					return nullptr;
				};
			auto* skinnedRenderer = findSkinnedRenderer(findSkinnedRenderer, handle);
			auto* clip = animator.currentClip.Get();
			auto* skeleton = skinnedRenderer ? skinnedRenderer->skeletonHandle.Get() : nullptr;
			ImGui::Spacing();
			ImGui::Separator();

			// ── Animator Controller 에셋 선택 UI ──
			ImGui::Text("%s", LOCAL_CSTR("Animator.ControllerPath"));
			std::string pickedController;
			if (Editor::DrawInspectorAssetPathPicker(animator.controllerPath, pickedController, AnimatorControllerPicker))
			{
				if (pickedController.empty())
				{
					animator.ClearController();
					changed = true;
				}
				else if (animator.LoadController(pickedController))
				{
					changed = true;
				}
				else
				{
					NotificationManager::Get().AddNotification(LOCAL("Animator.ControllerPath"), LOCAL("ResourcePicker.Rejected"), ELogLevel::Warn);
				}
			}
			ImGui::Spacing();

			// ▼▼▼ 여기에 삽입 (1004번 라인) ▼▼▼
			if (animator.runtimeState.HasStateMachine())
			{
				ImGui::Spacing();
				ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", LOCAL_CSTR("Animator.StateMachine"));
				const std::string curStateText = std::string(LOCAL_CSTR("Animator.CurrentState")) + ": " + animator.runtimeState.GetCurrentStateName();
				EditorUI::TextEllipsis(curStateText.c_str());

				if (animator.runtimeState.IsTransitioning())
				{
					const float progress = animator.runtimeState.GetTransitionProgress();
					ImGui::ProgressBar(progress, ImVec2(-1.0f, 0.0f), fmt::format("{:.1f}%", progress * 100.0f).c_str());
				}

				ImGui::Spacing();
				ImGui::TextDisabled("%s", LOCAL_CSTR("Animator.Parameters"));
				auto& params = animator.runtimeState.GetParameters().GetAll();
				if (EditorUI::BeginPropertyTable("AnimatorRuntimeParameterFields", EditorUI::InspectorPropertyTableStyle()))
				{
					for (auto& [paramName, paramData] : params)
					{
						ImGui::PushID(paramName.c_str());
						EditorUI::PropertyLabel(paramName.c_str());
						EditorUI::PropertyValue();
						ImGui::SetNextItemWidth(-FLT_MIN);
						switch (paramData.type)
						{
						case Engine::EAnimatorParamType::Float:
							if (ImGui::DragFloat("##Value", &paramData.floatValue, 0.05f)) changed = true;
							break;
						case Engine::EAnimatorParamType::Int:
							if (ImGui::DragInt("##Value", &paramData.intValue)) changed = true;
							break;
						case Engine::EAnimatorParamType::Bool:
							if (ImGui::Checkbox("##Value", &paramData.boolValue)) changed = true;
							break;
						case Engine::EAnimatorParamType::Trigger:
						{
							EditorUI::TextButtonOptions triggerOptions;
							triggerOptions.FullWidth = true;
							if (EditorUI::TextButton("AnimatorTrigger", "Animator.Trigger", triggerOptions))
							{
								animator.SetTrigger(paramName);
								changed = true;
							}
							break;
						}
						}
						ImGui::PopID();
					}
					EditorUI::EndPropertyTable();
				}
				ImGui::Separator();
			}

			if (!clip)
			{
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("Animator.NoClipAssigned"));
			}
			else
			{
				const float tps = clip->GetTicksPerSecond() > 0.0 ? static_cast<float>(clip->GetTicksPerSecond()) : 25.0f;
				const float durationSec = static_cast<float>(clip->GetDuration() / tps);
				// 1. 타임라인 시간 슬라이더
				float currentTime = animator.currentTime;
				ImGui::AlignTextToFramePadding();
				ImGui::Text("%s", LOCAL_CSTR("Animator.Timeline"));
				ImGui::SameLine();
				ImGui::SetNextItemWidth(-FLT_MIN); // 남은 가용 폭을 100% 꽉 채움
				const std::string sliderLabel = fmt::format("{:.2f}s / {:.2f}s", currentTime, durationSec);
				if (ImGui::SliderFloat("##AnimTimeSlider", &currentTime, 0.0f, durationSec, sliderLabel.c_str()))
				{
					animator.currentTime = currentTime;
					if (skeleton)
					{
						Engine::AnimationEvaluator::EvaluateSkinningMatrices(*clip, *skeleton,
							animator.currentTime, animator.finalBoneMatrices);
					}
					changed = true;
				}
				// 2. 에디터 뷰포트 실시간 미리보기 재생 컨트롤
				static bool s_AnimatorPreviewActive = false;
				static entt::entity s_AnimatorPreviewEntity = entt::null;
				const bool isPreviewing = (s_AnimatorPreviewActive && s_AnimatorPreviewEntity == handle);
				EditorUI::ToolbarLayout playbackToolbar;
				if (isPreviewing)
				{
					const float dt = ImGui::GetIO().DeltaTime;
					animator.currentTime += dt * animator.playRate;
					if (durationSec > 0.0f && animator.isLooping)
						animator.currentTime = std::fmod(animator.currentTime, durationSec);
					if (skeleton)
					{
						Engine::AnimationEvaluator::EvaluateSkinningMatrices(*clip, *skeleton,
							animator.currentTime, animator.finalBoneMatrices);
					}
					ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.2f, 0.9f, 0.2f, 1.0f));
					playbackToolbar.Text(LOCAL_CSTR("Animator.Previewing"), false);
					ImGui::PopStyleColor();

					if (playbackToolbar.Button("Animator.Pause", ICON_FA_PAUSE, "Animator.Pause"))
						s_AnimatorPreviewActive = false;

					if (playbackToolbar.Button("Animator.Stop", ICON_FA_STOP, "Animator.Stop"))
					{
						s_AnimatorPreviewActive = false;
						animator.currentTime = 0.0f;
						if (skeleton)
						{
							Engine::AnimationEvaluator::EvaluateSkinningMatrices(*clip, *skeleton,
								0.0f, animator.finalBoneMatrices);
						}
					}
				}
				else
				{
					playbackToolbar.Text(LOCAL_CSTR("Animator.Stopped"));

					if (playbackToolbar.Button("Animator.Preview", ICON_FA_PLAY, "Animator.Preview"))
					{
						s_AnimatorPreviewActive = true;
						s_AnimatorPreviewEntity = handle;
					}

					if (playbackToolbar.Button("Animator.Reset", ICON_FA_ROTATE_LEFT, "Animator.Reset"))
					{
						animator.currentTime = 0.0f;
						if (skeleton)
						{
							Engine::AnimationEvaluator::EvaluateSkinningMatrices(*clip, *skeleton,
								0.0f, animator.finalBoneMatrices);
						}
					}
				}
				if (!skinnedRenderer || !skeleton)
				{
					ImGui::Spacing();
					EditorUI::TextWrappedColored(ImVec4(1.0f, 0.7f, 0.2f, 1.0f), LOCAL_CSTR("Animator.MissingRendererWarning"));
				}
			}
			}
		}
		else if (object.Is<Engine::ParticleEmitterComponent>())
		{
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
			auto& emitter = world.get<Engine::ParticleEmitterComponent>(handle);
			ImGui::Spacing();
			ImGui::Separator();

			// 실시간 활성 파티클 수 표시
			ImGui::Text("%s: %zu / %u", LOCAL_CSTR("Particle.ActiveCount"), emitter.particles.size(), emitter.maxParticles);

			// 재생 제어 툴바
			EditorUI::ToolbarLayout playbackToolbar;
			if (playbackToolbar.Button("Particle.Play", ICON_FA_PLAY, "Particle.Play"))
			{
				emitter.Play();
			}

			if (playbackToolbar.Button("Particle.Pause", ICON_FA_PAUSE, "Particle.Pause"))
			{
				emitter.Pause();
			}

			if (playbackToolbar.Button("Particle.Stop", ICON_FA_STOP, "Particle.Stop"))
			{
				emitter.Stop();
			}

			if (playbackToolbar.Button("Particle.Reset", ICON_FA_ROTATE_LEFT, "Particle.Reset"))
			{
				emitter.Reset();
			}
			}
		}
		else if (object.Is<Engine::ActionTimelineComponent>())
		{
			componentSettings.HiddenProperties.insert("timelineAsset");
			componentSettings.HiddenProperties.insert("timelinePath");
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
			auto& timeline = world.get<Engine::ActionTimelineComponent>(handle);
			ImGui::Spacing();
			ImGui::Separator();

			// 1. 에셋 파일 브라우저 UI
			ImGui::Text("%s", LOCAL_CSTR("Timeline.AssetFile"));
			std::string pickedTimeline;
			if (Editor::DrawInspectorAssetPathPicker(timeline.timelinePath, pickedTimeline, ActionTimelinePicker))
			{
				timeline.timelinePath = std::move(pickedTimeline);
				changed = true;
			}

			// 2. 재생 / 프리뷰 제어 툴바
			ImGui::Spacing();
			EditorUI::ToolbarLayout playbackToolbar;
			const bool isEditing = !PIEManager::IsCreated() || PIEManager::Get().IsEditing();
			if (isEditing)
			{
				const bool canPreview = !timeline.timelinePath.empty() && AnimationTimelinePanel::GetActivePanel() != nullptr;
				ImGui::BeginDisabled(!canPreview);
				if (playbackToolbar.Button("Timeline.PreviewPlay", ICON_FA_PLAY, "Timeline.PreviewPlay"))
				{
					if (auto* panel = AnimationTimelinePanel::GetActivePanel())
						panel->RequestPreviewPlayback(Engine::Utf8ToPath(timeline.timelinePath));
				}
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("%s", LOCAL_CSTR(canPreview ? "Timeline.PreviewPlayTooltip" : "Timeline.PreviewNoAssetTooltip"));
			}
			else
			{
				if (playbackToolbar.Button("Particle.Play", ICON_FA_PLAY, "Particle.Play"))
				{
					timeline.Play();
				}

				if (playbackToolbar.Button("Particle.Pause", ICON_FA_PAUSE, "Particle.Pause"))
				{
					timeline.Pause();
				}

				// 끝까지 재생한 세션은 이어서 재생할 구간이 없다. 길이는 종료 정책에 따라 달라지므로 시간 대신 완료 표시로 판정한다.
				const bool canResume = !timeline.isPlaying && (timeline.isLooping || !timeline.playbackCompleted);
				ImGui::BeginDisabled(!canResume);
				if (playbackToolbar.Button("Timeline.Resume", ICON_FA_PLAY, "EditorCommon.Resume"))
				{
					timeline.Resume();
				}
				ImGui::EndDisabled();

				if (playbackToolbar.Button("Particle.Stop", ICON_FA_STOP, "Particle.Stop"))
				{
					timeline.Stop();
				}

				ImGuiTextBuffer elapsedText;
				elapsedText.appendf(LOCAL_CSTR("Inspector.ElapsedSeconds"), timeline.currentTime);
				playbackToolbar.Text(elapsedText.c_str());
			}

			// 타임라인 편집기는 경로 필드 더블클릭으로 연다(미저장 확인을 거치는 공용 리소스 편집기 경로).
			}
		}
		else if (object.Is<Engine::GraphBindingComponent>())
		{
			// 경로 문자열 입력 대신 로직 그래프만 보여주는 피커를 쓴다. 고른 경로는 가상 URI로 저장되어 이동·이름 변경 시 참조 갱신 대상이 된다.
			componentSettings.HiddenProperties.insert("graphFile");
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
				auto& binding = world.get<Engine::GraphBindingComponent>(handle);
				ImGui::Text("%s", LOCAL_CSTR("PROP_GRAPH_FILE"));
				std::string pickedGraph;
				if (Editor::DrawInspectorAssetPathPicker(Engine::Unicode::WideToUtf8(binding.graphFile), pickedGraph, LogicGraphPicker))
				{
					binding.graphFile = Engine::Unicode::Utf8ToWide(pickedGraph);
					changed = true;
				}
			}
		}
		else if (object.Is<Engine::AIControllerComponent>())
		{
			// 경로 문자열 대신 상태 머신·Behavior Tree 에셋만 보여주는 피커를 쓴다. 인스턴스를 만들 수 없는 에셋은 받지 않는다.
			componentSettings.HiddenProperties.insert("decisionAssetPath");
			bool isOpen = false;
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions, &isOpen);
			if (isOpen)
			{
				auto& controller = world.get<Engine::AIControllerComponent>(handle);
				ImGui::Text("%s", LOCAL_CSTR("PROP_AI_DECISION_ASSET"));
				std::string pickedAsset;
				if (Editor::DrawInspectorAssetPathPicker(controller.decisionAssetPath, pickedAsset, AIDecisionPicker))
				{
					if (pickedAsset.empty() || CanInstantiateAIDecisionAsset(pickedAsset))
					{
						controller.decisionAssetPath = pickedAsset;
						changed = true;
					}
					else
					{
						NotificationManager::Get().AddNotification(LOCAL("PROP_AI_DECISION_ASSET"), LOCAL("ResourcePicker.Rejected"), ELogLevel::Warn);
					}
				}
				DrawAIControllerRuntime(controller.runtime);
			}
		}
		else if (object.Is<Engine::SplineComponent>())
		{
			auto& spline = world.get<Engine::SplineComponent>(handle);
			const auto previousPoints = spline.Points;
			const bool previousClosed = spline.Closed;
			const bool wasValid = spline.IsValid();

			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions);

			int addedIndex = -1;
			if (spline.Points.size() == previousPoints.size() + 1)
			{
				if (TryInitializeAppendedSplinePoint(spline))
				{
					addedIndex = static_cast<int>(spline.Points.size() - 1);
				}
				else
				{
					spline.Points.pop_back();
					changed = spline.Points != previousPoints || spline.Closed != previousClosed;
					NotificationManager::Get().AddNotification(
						LOCAL("STRUCT_SPLINE"), LOCAL("Spline.PointEditRejected"), ELogLevel::Warn);
				}
			}
			if (IsInvalidSplineClose(spline, previousClosed))
			{
				spline.Closed = previousClosed;
				changed = spline.Points != previousPoints;
				NotificationManager::Get().AddNotification(
					LOCAL("STRUCT_SPLINE"), LOCAL("Spline.InvalidData"), ELogLevel::Warn);
			}
			if (wasValid && spline.Points.size() < previousPoints.size() && !spline.IsValid())
			{
				spline.Points = previousPoints;
				changed = spline.Closed != previousClosed;
				NotificationManager::Get().AddNotification(
					LOCAL("STRUCT_SPLINE"), LOCAL("Spline.InvalidData"), ELogLevel::Warn);
			}
			if (changed)
			{
				int editedIndex = -1;
				bool structureChanged = previousPoints.size() != spline.Points.size();

				if (!structureChanged)
				{
					for (size_t i = 0; i < spline.Points.size(); ++i)
					{
						if (previousPoints[i] == spline.Points[i])
							continue;

						if (editedIndex >= 0)
						{
							structureChanged = true;
							break;
						}

						editedIndex = static_cast<int>(i);
					}
				}

				if (auto* viewport = SceneViewportPanel::GetActiveSceneViewport())
				{
					if (addedIndex >= 0)
						viewport->SelectSplinePoint(scene, handle, addedIndex);
					else if (structureChanged)
						viewport->SelectSplinePoint(scene, handle, -1);
					else if (editedIndex >= 0)
						viewport->SelectSplinePoint(scene, handle, editedIndex);
				}
			}

			if (!spline.IsValid())
				ImGui::TextWrapped("%s", LOCAL_CSTR("Spline.InvalidData"));
		}
		else if (auto* source = world.try_get<Engine::ModelSourceComponent>(handle);
			source && source->isMeshAttachment && object.Is<Engine::SkinnedMeshRendererComponent>())
		{
			auto& current = world.get<Engine::SkinnedMeshRendererComponent>(handle);
			auto candidate = current;
			auto settings = componentSettings;
			settings.ReadOnlyProperties.insert("skeletonHandle");

			if (ReflectionPropertyDrawer::DrawObject(type, reflection::ObjectView::From(candidate),
				registry, &settings, &headerActions))
			{
				if (candidate.meshHandle != current.meshHandle &&
					scene->ReplaceLinkedSkinnedPartMesh(entity, candidate.meshHandle) != Engine::EResult::Success)
				{
					EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.SkinnedPartMeshRejected"));
				}
				else
				{
					if (candidate.materialHandle != current.materialHandle)
						source->useModelMaterial = false;
					current.materialHandle = std::move(candidate.materialHandle);
					current.castShadow = candidate.castShadow;
					changed = true;
				}
			}
		}
		else if (auto* source = world.try_get<Engine::ModelSourceComponent>(handle);
			source && source->isMeshAttachment &&
			(object.Is<Engine::SkinnedMeshRendererComponent>() || object.Is<Engine::StaticMeshRendererComponent>()))
			{
				auto& material = object.Is<Engine::SkinnedMeshRendererComponent>()
					? world.get<Engine::SkinnedMeshRendererComponent>(handle).materialHandle
					: world.get<Engine::StaticMeshRendererComponent>(handle).materialHandle;

				const auto previousMaterial = material;
				changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions);
				if (changed && material != previousMaterial)
					source->useModelMaterial = false;
}
		else if (object.Is<Engine::TerrainComponent>() && Engine::TerrainUtility::IsLandscapeTile(world, handle))
		{
			// 공유 설정은 부모 랜드스케이프가 소유한다. 타일에서는 TileX·TileZ 등 타일 고유 값만 편집한다(R1-2).
			auto settings = componentSettings;
			for (const char* name : Engine::TerrainUtility::GetLandscapeOwnedTerrainProperties()) settings.ReadOnlyProperties.insert(name);
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &settings, &headerActions);
		}
		else
			changed = ReflectionPropertyDrawer::DrawObject(type, object, registry, &componentSettings, &headerActions);

		if (requestedEnable && entry->SetEnabled(world, handle, *requestedEnable))
		{
			componentEnableChanged = true;
			changed = true;
		}
		if (changed && object.Is<Engine::CameraComponent>()) world.get<Engine::CameraComponent>(handle).InvalidateCache();
		if (changed && object.Is<Engine::LightComponent>()) world.get<Engine::LightComponent>(handle).InvalidateCache();
		anyChanged |= changed;

		if (changed && transform != nullptr)
		{
			if (!transform->SynchronizeRotation()) EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.RotationRejected"));
			refreshWorldMatrices = true;
		}
	}

	// 컴포넌트 삭제 실행 (Undo/Redo 지원)
	if (!componentToRemove.empty())
	{
		const auto* entry = Engine::ReflectionRegistry::Get().FindComponent(componentToRemove);
		if (entry && entry->Remove)
		{
			entry->Remove(world, handle);
			anyChanged = true;
		}
	}
	DrawAddComponentButton(entity);
	ImGui::EndDisabled();

	ImGui::PopID();
	ImGui::PopID();

	if (refreshWorldMatrices)
	{
		Engine::TransformSystem::UpdateHierarchy(scene->GetRegistry());
	}
	if (anyChanged)
	{
		auto after = SceneEditSnapshot::Capture(*scene, targets);
		history.Record(std::move(before), after, "History.Command.EditProperties", !componentEnableChanged);

		m_CachedSnapshot = std::move(after);
		m_CachedRevision = history.Revision();

		auto& prefabMode = PrefabModeManager::Get();
		if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == scene)
			prefabMode.MarkDirty();
	}

	if (result == Engine::ComponentVisitResult::InvalidEntity)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.EntityUnavailable"));
	}
	else if (result == Engine::ComponentVisitResult::NotInitialized)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.ReflectionUnavailable"));
	}
	else if (componentCount == 0)
	{
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("Inspector.NoReflectedComponents"));
	}
}

#pragma region Add Component
void InspectorPanel::DrawAddComponentButton(Engine::Entity& entity)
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

void InspectorPanel::DrawAddComponentPopup(Engine::Entity& entity)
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
		return entry.UserAddable && (!entry.ReflectionType || ReflectionPropertyDrawer::IsVisible(*entry.ReflectionType));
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
