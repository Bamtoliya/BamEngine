#include "CameraManagerPanel.h"
#include "Application.h"
#include "CameraComponent.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "NameComponent.h"
#include "NotificationManager.h"
#include "PIEManager.h"
#include "PrefabModeManager.h"
#include "ReflectionPropertyDrawer.h"
#include "ReflectionRegistry.h"
#include "Scene.h"
#include "SceneEditHistory.h"
#include "SceneManager.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "Unicode.h"
#include "WorldTransformComponent.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace Engine;

BEGIN(Editor)

namespace
{
	struct SceneCameraEntry
	{
		entt::entity Entity;
		std::string Name;
		bool CanBeMain;
	};

	template<class Apply>
	bool RecordCameraEdit(Scene& scene, std::span<const entt::entity> targets, const char* label, bool merge, Apply apply)
	{
		auto& history = Application::Get().GetEditHistory();
		if (!history.CanFinalizeEditsFor(&scene))
			return false;

		auto before = SceneEditSnapshot::Capture(scene, targets);
		if (before)
		{
			if (apply(true))
			{
				if (auto after = SceneEditSnapshot::Capture(scene, targets); after)
				{
					history.Record(std::move(before), std::move(after), label, merge);
					return true;
				}
			}
			apply(false);
		}

		NotificationManager::Get().AddNotification(
			LOCAL("CameraManager.Title"), LOCAL("CameraManager.EditFailed"), ELogLevel::Error);
		return false;
	}

	bool SetSceneMainCamera(Scene& scene, entt::entity target)
	{
		auto& world = scene.GetRegistry();
		auto cameras = world.view<CameraComponent>();
		if (!cameras.contains(target))
			return false;

		std::vector<entt::entity> changedCameras;
		for (const auto entity : cameras)
		{
			if (cameras.get<CameraComponent>(entity).IsMainCamera != (entity == target))
				changedCameras.push_back(entity);
		}

		if (changedCameras.empty())
			return true;

		return RecordCameraEdit(scene, changedCameras, "CameraManager.SetMain", false, [&](bool apply)
			{
				for (const auto entity : changedCameras)
					cameras.get<CameraComponent>(entity).IsMainCamera = apply ? entity == target : entity != target;
				assert(!apply || std::count_if(cameras.begin(), cameras.end(), [&](entt::entity entity)
					{ return cameras.get<CameraComponent>(entity).IsMainCamera; }) == 1);
				return true;
			});
	}

	entt::entity DrawCameraCombo(const char* id, const std::string& preview, entt::entity selected,
		std::span<const SceneCameraEntry> cameras, bool mainChoicesOnly = false)
	{
		ImGui::SetNextItemWidth(-FLT_MIN);
		const float previewWidth = ImGui::CalcItemWidth() - ImGui::GetFrameHeight() - ImGui::GetStyle().FramePadding.x * 2.0f;
		bool clipped = false;
		const auto label = EditorUI::EllipsizeText(preview.c_str(), std::max(1.0f, previewWidth), &clipped);
		entt::entity requested = entt::null;

		if (ImGui::BeginCombo(id, label.c_str()))
		{
			for (const auto& camera : cameras)
			{
				ImGui::PushID(static_cast<int>(entt::to_integral(camera.Entity)));
				const bool isSelected = camera.Entity == selected;
				const auto flags = mainChoicesOnly && !camera.CanBeMain ? ImGuiSelectableFlags_Disabled : ImGuiSelectableFlags_None;
				const auto option = camera.Name + "###Camera";
				if (ImGui::Selectable(option.c_str(), isSelected, flags))
					requested = camera.Entity;
				if (isSelected)
					ImGui::SetItemDefaultFocus();
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		if (clipped && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", preview.c_str());

		return requested;
	}

	void DrawCameraProperties(Scene& scene, entt::entity entity, bool canEdit)
	{
		auto& world = scene.GetRegistry();
		auto& camera = world.get<CameraComponent>(entity);
		auto* transform = world.try_get<TransformComponent>(entity);
		const auto& catalog = ReflectionRegistry::Get();
		const auto& registry = catalog.GetRegistry();
		const auto* cameraType = registry.FindType<CameraComponent>();
		const auto* transformType = registry.FindType<TransformComponent>();
		if (!cameraType)
			return;

		auto cameraDraft = camera;
		std::optional<TransformComponent> transformDraft;
		std::optional<bool> requestedEnabled;
		bool transformChanged = false;
		const auto* cameraEntry = catalog.FindComponent(entt::type_hash<CameraComponent>::value());
		ComponentHeaderActions cameraActions;
		cameraActions.Enabled = IsComponentEnabled<CameraComponent>(world, entity);
		if (cameraEntry && cameraEntry->CanDisable() && canEdit)
			cameraActions.SetEnabled = [&](bool enabled) { requestedEnabled = enabled; };

		ImGui::PushID(static_cast<int>(entt::to_integral(entity)));
		ImGui::BeginDisabled(!canEdit);
		if (transform && transformType)
		{
			transformDraft = *transform;
			// Match the Inspector's Euler/quaternion synchronization before showing local rotation.
			(void)transformDraft->SynchronizeRotation();
			ImGui::PushID("CameraTransform");
			transformChanged = ReflectionPropertyDrawer::DrawObject(
				*transformType, reflection::ObjectView::From(*transformDraft), &registry);
			ImGui::PopID();
			if (transformChanged && !transformDraft->SynchronizeRotation())
			{
				transformChanged = false;
				EditorUI::TextWrappedDisabled(LOCAL_CSTR("CameraManager.RotationRejected"));
			}
		}
		ImGui::PushID("CameraProperties");
		const bool cameraChanged = ReflectionPropertyDrawer::DrawObject(
			*cameraType, reflection::ObjectView::From(cameraDraft), &registry, nullptr, &cameraActions);
		ImGui::PopID();
		ImGui::EndDisabled();
		ImGui::PopID();

		if (!canEdit || (!cameraChanged && !transformChanged && !requestedEnabled))
			return;

		const auto previousCamera = camera;
		const auto previousTransform = transformChanged ? std::optional<TransformComponent>(*transform) : std::nullopt;
		const std::array targets{ entity };
		RecordCameraEdit(scene, targets, "CameraManager.EditCamera", !requestedEnabled, [&](bool apply)
			{
				camera = apply ? cameraDraft : previousCamera;
				camera.InvalidateCache();
				const bool enabled = !requestedEnabled ||
					cameraEntry->SetEnabled(world, entity, apply ? *requestedEnabled : cameraActions.Enabled);
				if (transformChanged)
				{
					*transform = apply ? *transformDraft : *previousTransform;
					return TransformSystem::UpdateHierarchy(world) && enabled;
				}
				return enabled;
			});
	}
}

CameraManagerPanel::CameraManagerPanel()
{
	m_Name = L"Camera Manager";
	m_DisplayNameKey = "CameraManager.Title";
	m_Open = false;
}

void CameraManagerPanel::OnBeforeSceneUnload()
{
	m_SelectedScene = nullptr;
	m_SelectedCamera = entt::null;
}

void CameraManagerPanel::Draw()
{
	if (!m_Open)
		return;

	ImGui::SetNextWindowSize(ImVec2(420.0f, 480.0f), ImGuiCond_FirstUseEver);
	const auto title = GetDisplayName() + "###CameraManagerPanel";
	if (BeginPanelWindow(title.c_str(), m_Open))
	{
		auto* scene = SceneManager::Get().GetCurrentScene();
		if (!scene)
			EditorUI::EmptyState("EditorDocument.NoSceneLoaded");
		else if (PrefabModeManager::IsCreated() && PrefabModeManager::Get().IsInPrefabMode())
			EditorUI::EmptyState("CameraManager.PrefabMode");
		else
			DrawSceneCameras(*scene);
	}
	ImGui::End();
}

void CameraManagerPanel::DrawSceneCameras(Scene& scene)
{
	if (m_SelectedScene != &scene)
	{
		m_SelectedScene = &scene;
		m_SelectedCamera = entt::null;
	}

	auto& world = scene.GetRegistry();
	auto view = world.view<const CameraComponent>();
	if (view.empty())
	{
		m_SelectedCamera = entt::null;
		EditorUI::EmptyState("CameraManager.NoCameras");
		return;
	}

	scene.UpdateHierarchyFlags();
	std::vector<SceneCameraEntry> cameras;
	std::unordered_map<std::string, std::size_t> nameCounts;
	entt::entity mainCamera = entt::null;
	std::size_t mainCount = 0;
	for (const auto entity : view)
	{
		const auto* name = world.try_get<NameComponent>(entity);
		auto label = name && !name->name.empty() ? Unicode::WideToUtf8(name->name) : LOCAL("CameraManager.UnnamedCamera");
		++nameCounts[label];
		const auto* flag = world.try_get<FlagComponent>(entity);
		const bool eligible = flag && flag->IsActiveInHierarchy() && !HasFlag(flag->effectiveFlags, EEntityFlag::Dead) &&
			world.all_of<WorldTransformComponent>(entity) && IsComponentEnabled<CameraComponent>(world, entity);
		cameras.push_back({ entity, std::move(label), eligible });
		if (view.get<const CameraComponent>(entity).IsMainCamera)
		{
			++mainCount;
			mainCamera = entity;
		}
	}

	for (auto& camera : cameras)
		if (nameCounts.at(camera.Name) > 1)
			camera.Name += " #" + std::to_string(entt::to_integral(camera.Entity));
	std::ranges::sort(cameras, {}, &SceneCameraEntry::Name);

	auto main = std::ranges::find(cameras, mainCamera, &SceneCameraEntry::Entity);
	auto selected = std::ranges::find(cameras, m_SelectedCamera, &SceneCameraEntry::Entity);
	if (selected == cameras.end())
	{
		selected = mainCount == 1 ? main : cameras.begin();
		m_SelectedCamera = selected->Entity;
	}

	auto& history = Application::Get().GetEditHistory();
	const bool editing = PIEManager::Get().IsEditing();
	const bool canEdit = editing && history.CanFinalizeEditsFor(&scene);
	if (canEdit)
		history.AllowShortcuts(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows));
	if (!editing)
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("CameraManager.PlayMode"));

	entt::entity requestedMain = entt::null;
	if (EditorUI::BeginPropertyTable("CameraSelection", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("CameraManager.MainCamera");
		ImGui::BeginDisabled(!canEdit);
		const auto mainName = mainCount == 1
			? main->Name : LOCAL(mainCount == 0 ? "EditorCommon.None" : "CameraManager.MultipleMain");
		requestedMain = DrawCameraCombo("##MainCamera", mainName, mainCount == 1 ? mainCamera : entt::null, cameras, true);
		ImGui::EndDisabled();

		EditorUI::PropertyRow("CameraManager.EditTarget");
		if (const auto requested = DrawCameraCombo("##EditCamera", selected->Name, m_SelectedCamera, cameras);
			requested != entt::null)
		{
			m_SelectedCamera = requested;
			selected = std::ranges::find(cameras, requested, &SceneCameraEntry::Entity);
		}

		EditorUI::EndPropertyTable();
	}

	const bool alreadyMain = mainCount == 1 && selected->Entity == mainCamera;
	const EditorUI::TextButtonOptions setMainOptions{ .Enabled = canEdit && selected->CanBeMain && !alreadyMain };
	if (EditorUI::TextButton("SetMainCamera", "CameraManager.SetMain", setMainOptions))
		requestedMain = selected->Entity;

	if (canEdit && requestedMain != entt::null && SetSceneMainCamera(scene, requestedMain))
		m_SelectedCamera = requestedMain;
	else if (!selected->CanBeMain)
		EditorUI::TextWrappedDisabled(LOCAL_CSTR("CameraManager.InactiveCamera"));

	ImGui::Separator();
	DrawCameraProperties(scene, m_SelectedCamera, canEdit);
}

END
