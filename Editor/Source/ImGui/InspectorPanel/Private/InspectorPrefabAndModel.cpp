#include "InspectorPanel.h"
#include "Application.h"
#include "EditorDesignTokens.h"
#include "EditorUI.h"
#include "Entity.h"
#include "ModelInstance.h"
#include "NotificationManager.h"
#include "PlatformPath.h"
#include "PrefabFile.h"
#include "PrefabInstanceComponent.h"
#include "PrefabModeManager.h"
#include "PrefabOverrideDiff.h"
#include "RenderComponents.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "WorldComponents.h"
#include <archive/JsonArchive.h>

void InspectorPanel::DrawPrefabHeaderBar(Engine::Entity entity)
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

	const Engine::Entity rootEntity = scene->FindEntity(rootHandle);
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

	auto& overrideCache = GetPrefabOverrideDiffCache();
	uint64 localPrefabEntityId = 1;
	entt::entity resolvedRoot = entt::null;
	std::wstring resolvedPrefabPath;
	if (!PrefabOverrideDiffCache::ResolvePrefabLocalId(*scene, handle, resolvedRoot, resolvedPrefabPath, localPrefabEntityId))
		localPrefabEntityId = isRoot ? 1 : 0;

	std::vector<PrefabPropertyOverride> overrides;
	if (localPrefabEntityId != 0)
		overrideCache.CollectEntityOverrides(*scene, handle, prefabComp->prefabAssetPath, overrides, localPrefabEntityId);

	if (ImGui::BeginPopup("PrefabOverridesPopup"))
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("Prefab.OverridesHeader"));
		ImGui::Separator();

		const bool canEditScene = Application::Get().GetEditHistory().Enabled();
		if (overrides.empty())
		{
			ImGui::TextDisabled("%s", LOCAL_CSTR("Prefab.NoOverrides"));
		}
		else
		{
			ImGui::TextColored(EditorDesignTokens::Colors::PrefabOverrideAccent,
				"%s", LOCAL_FMT("Prefab.OverrideCount", overrides.size()).c_str());
			for (std::size_t idx = 0; idx < overrides.size(); ++idx)
			{
				const auto& ov = overrides[idx];
				ImGui::PushID(static_cast<int>(idx));
				const ImVec2 rowMin = ImGui::GetCursorScreenPos();
				const float barW = EditorDesignTokens::Spacing::OverrideBarWidth;
				ImGui::Indent(barW + 4.0f);
				const std::string label = ov.ComponentName + "." + ov.PropertyPath;
				const ImVec2 labelPos = ImGui::GetCursorScreenPos();
				const ImU32 accentCol = ImGui::GetColorU32(EditorDesignTokens::Colors::PrefabOverrideAccent);
				ImGui::TextColored(EditorDesignTokens::Colors::PrefabOverrideAccent, "%s", label.c_str());
				// Faux-bold pass (0.5px horizontal offset) so overridden labels stand out without a separate bold atlas.
				ImGui::GetWindowDrawList()->AddText(ImVec2(labelPos.x + 0.5f, labelPos.y), accentCol, label.c_str());
				const ImVec2 rowMax = ImVec2(rowMin.x + barW, ImGui::GetItemRectMax().y);
				ImGui::GetWindowDrawList()->AddRectFilled(rowMin, rowMax, accentCol);
				if (ImGui::BeginPopupContextItem("OverrideItemMenu"))
				{
					if (ImGui::MenuItem(LOCAL_CSTR("Prefab.RevertProperty"), nullptr, false, canEditScene))
					{
						if (overrideCache.RevertProperty(*scene, handle, prefabComp->prefabAssetPath,
								ov.ComponentTypeId, ov.PropertyPath, &Application::Get().GetEditHistory(), localPrefabEntityId))
						{
							NotificationManager::Get().AddNotification(
								LOCAL("ResourceType.Prefab"), LOCAL_FMT("Prefab.PropertyReverted", ov.PropertyPath), ELogLevel::Info, 3.0f);
						}
					}
					if (ImGui::MenuItem(LOCAL_CSTR("Prefab.ApplyProperty")))
					{
						if (overrideCache.ApplyPropertyToPrefab(*scene, handle, prefabComp->prefabAssetPath,
								ov.ComponentTypeId, ov.PropertyPath, localPrefabEntityId))
						{
							NotificationManager::Get().AddNotification(
								LOCAL("ResourceType.Prefab"), LOCAL_FMT("Prefab.PropertyApplied", ov.PropertyPath), ELogLevel::Info, 3.0f);
						}
						else
						{
							NotificationManager::Get().AddNotification(
								LOCAL("ResourceType.Prefab"), LOCAL_FMT("Prefab.PropertyApplyFailed", ov.PropertyPath), ELogLevel::Error, 4.0f);
						}
					}
					ImGui::EndPopup();
				}
				ImGui::Unindent(barW + 4.0f);
				ImGui::PopID();
			}
		}
		ImGui::Separator();

		// 1. Apply All: 현재 인스턴스의 변경사항을 원본 .bamprefab.json에 덮어쓰기
		if (ImGui::MenuItem((std::string(ICON_FA_CHECK " ") + LOCAL("Prefab.ApplyAll")).c_str()))
		{
			archive::JsonArchive ar;
			const Engine::EResult res = Engine::PrefabFile::Save(*scene, ar, prefabComp->prefabAssetPath, rootEntity);

			if (res == Engine::EResult::Success)
			{
				overrideCache.Invalidate(prefabComp->prefabAssetPath);
				NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"), LOCAL_FMT("Notification.PrefabApplied", prefabFileName), ELogLevel::Info, 3.0f);
			}
			else
				NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"), LOCAL_FMT("Notification.PrefabSaveFailed", prefabFileName), ELogLevel::Error, 4.0f);
		}

		// 2. Revert All: 원본 파일에서 다시 인스턴스화하여 현재 인스턴스 복원.
		// 기존 트리를 삭제하면 이 프레임의 targetEntity가 무효가 되므로 여기서는 요청만 남긴다.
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

	const Engine::Entity root = scene->FindEntityById(request.RootId);
	auto& world = scene->GetRegistry();
	const auto* prefab = root ? world.try_get<Engine::PrefabInstanceComponent>(root.GetEntityHandle()) : nullptr;
	if (!prefab || prefab->prefabAssetPath.empty()) return;

	const std::wstring prefabPath = prefab->prefabAssetPath;
	const std::string prefabName = Engine::Unicode::WideToUtf8(std::filesystem::path(prefabPath).filename().wstring());
	const auto title = LOCAL("ResourceType.Prefab");
	const auto fail = [&]() { NotificationManager::Get().AddNotification(title, LOCAL_FMT("Notification.PrefabRevertFailed", prefabName), ELogLevel::Error, 4.0f); };

	// 교체는 기존 트리를 삭제하며, DestroyEntity는 트리 밖에서 트리 안을 가리키는 참조를 비운다.
	// 새 트리의 엔티티로 참조를 옮길 대응이 아직 없으므로 그런 참조가 있으면 교체하지 않는다.
	const auto references = scene->CountExternalEntityReferences(root);
	if (!references)
		return fail();
	if (*references > 0)
	{
		NotificationManager::Get().AddNotification(title, LOCAL_FMT("Notification.PrefabRevertBlockedByReferences", *references), ELogLevel::Warn, 5.0f);
		return;
	}

	const auto rootHandle = root.GetEntityHandle();
	const auto* link = world.try_get<Engine::HierarchyComponent>(rootHandle);
	const entt::entity parentHandle = link ? link->parent : entt::null;
	const Engine::Entity parent = parentHandle != entt::null ? scene->FindEntity(parentHandle) : Engine::Entity::Null();
	if (parentHandle != entt::null && !parent)
		return fail();

	auto before = SceneEditSnapshot::Capture(*scene);
	if (!before)
		return fail();

	// 원본이 없거나 손상되면 배치가 실패하고 기존 트리는 그대로 남는다.
	archive::JsonArchive ar;
	Engine::Entity newRoot{};
	if (Engine::PrefabFile::Instantiate(*scene, ar, prefabPath, newRoot, parent) != Engine::EResult::Success || !newRoot)
		return fail();

	// 인스턴스를 놓은 자리(위치·회전)만 유지한다. 스케일은 프리팹이 정한 값이므로 원본 값으로 되돌린다.
	const auto newHandle = newRoot.GetEntityHandle();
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

	if (!scene->DestroyEntity(root))
	{
		// 기존 트리를 지울 수 없으면 새 트리를 제거해 요청 전 상태로 돌린다.
		if (!scene->DestroyEntity(newRoot))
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

void InspectorPanel::DrawModelMaterialRefresh(Engine::Entity entity)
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

	using Command = Engine::EResult(*)(Engine::Scene&, Engine::Entity, bool&);
	Command command = nullptr;
	const char* actionKey = nullptr;

	auto& history = Application::Get().GetEditHistory();
	ImGui::BeginDisabled(!history.Enabled());

	if (isRoot && ImGui::Button(LOCAL_LABEL("Inspector.RefreshModelMaterials").c_str()))
	{
		command = &Engine::ModelInstance::RefreshLinkedParts;
		actionKey = "Inspector.RefreshModelMaterials";
	}
	if (canRestoreMaterial && ImGui::Button(LOCAL_LABEL("Inspector.UseModelMaterial").c_str()))
	{
		command = &Engine::ModelInstance::RestoreLinkedPartMaterial;
		actionKey = "Inspector.UseModelMaterial";
	}
	if (canRestoreMesh && ImGui::Button(LOCAL_LABEL("Inspector.UseModelMesh").c_str()))
	{
		command = &Engine::ModelInstance::RestoreLinkedPartMesh;
		actionKey = "Inspector.UseModelMesh";
	}

	ImGui::EndDisabled();
	if (!command || !history.Enabled())
		return;

	auto before = SceneEditSnapshot::Capture(*scene);
	if (!before)
		return;

	bool changed = false;
	const auto result = command(*scene, entity, changed);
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
