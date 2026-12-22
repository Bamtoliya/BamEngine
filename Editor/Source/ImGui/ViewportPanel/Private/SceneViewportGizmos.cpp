#include "SceneViewportPanel.h"
#include "SceneViewportCoordinates.h"
#include "Application.h"
#include "CameraBuffer.h"
#include "ComponentEnable.h"
#include "Entity.h"
#include "InputManager.h"
#include "Scene.h"
#include "SceneEditHistory.h"
#include "WorldTransformComponent.h"
#include "EditorCameraController.h"
#include "EditorSettingsService.h"
#include "ImViewGuizmoCompat.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "NavMeshLinkComponent.h"
#endif
#include "PIEManager.h"
#include "PrefabModeManager.h"
#include "SelectionManager.h"
#include "SkinnedMeshRendererComponent.h"
#include "StaticMeshRendererComponent.h"
#if BAM_WITH_TERRAIN_MODULE
#include "TerrainEditor.h"
#endif
#include "TerrainUtility.h"
#include "TransformComponent.h"
#include "TransformPropertyEditor.h"
#include "TransformSystem.h"
#include "Collision.h"
#include "Mesh.h"
#include "PickingManager.h"
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <utility>
#include <array>
#include <glm/gtc/type_ptr.hpp>
#include <string>

void SceneViewportPanel::DrawImGuizmo(bool imageHovered)
{
	const Engine::Entity selectedEntity = SelectionManager::Get().GetPrimarySelectedEntity();

	if (!selectedEntity || m_CameraController == nullptr ||
		m_ImageSize.x <= 0.0f || m_ImageSize.y <= 0.0f)
	{
		return;
	}

	Engine::Scene* scene = selectedEntity.GetScene();

	if (scene == nullptr)
	{
		return;
	}

	auto& world = scene->GetRegistry();
	const entt::entity entity = selectedEntity.GetEntityHandle();

	if (!world.valid(entity) ||
		!world.all_of<Engine::TransformComponent, Engine::WorldTransformComponent>(entity))
	{
		return;
	}

	TransformEditMode editMode;

	switch (m_GizmoOperation)
	{
	case ImGuizmo::TRANSLATE: editMode = TransformEditMode::Translation; break;
	case ImGuizmo::ROTATE: editMode = TransformEditMode::Rotation; break;
	case ImGuizmo::SCALE: editMode = TransformEditMode::Scale; break;
	default: return;
	}

	// 선택 엔티티와 조상 체인만으로 최신 월드 행렬을 계산한다(월드 전체 갱신 없이 계층 깊이만큼만 계산).
	// 실제 변경 적용은 TryCommitTransform 내부에서 계층을 갱신한다.
	glm::mat4 worldMatrix;
	if (!Engine::TransformSystem::TryGetWorldMatrix(world, entity, worldMatrix))
	{
		return;
	}
	const double determinant = glm::determinant(glm::dmat4(worldMatrix));

	if (!std::isfinite(determinant) || determinant == 0.0)
	{
		return;
	}

	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();

	if (!cameraBuffer)
	{
		return;
	}

	const glm::mat4 viewMatrix = cameraBuffer->viewMatrix;
	const glm::mat4 projectionMatrix = cameraBuffer->projMatrix;

	const auto& prefs = EditorSettingsService::Get().GetPreferences();
	bool useSnap = m_GizmoUseSnap || InputManager::Get().IsCtrlPressed();
	glm::vec3 snapValues = glm::vec3(prefs.GizmoSnapTranslation);
	if (editMode == TransformEditMode::Rotation)
	{
		snapValues = glm::vec3(prefs.GizmoSnapRotation);
	}
	else if (editMode == TransformEditMode::Scale)
	{
		snapValues = glm::vec3(prefs.GizmoSnapScale);
	}

	const auto* settings = TransformPropertyEditor::GetSettings(world, entity, editMode);

	if (settings != nullptr && settings->SnapEnabled)
	{
		useSnap = true;
		snapValues = glm::vec3(settings->SnapStep);
	}

	for (int axis = 0; axis < 3; ++axis)
	{
		if (!std::isfinite(snapValues[axis]) || snapValues[axis] <= 0.0f)
		{
			useSnap = false;
		}
	}

	float bounds[6]{ -0.5f, -0.5f, -0.5f, 0.5f, 0.5f, 0.5f };
	glm::vec3 meshCenterLocal(0.0f);
	bool hasMeshBounds = false;

	if (const auto* renderer = TryGetEnabledComponent<StaticMeshRendererComponent>(world, entity))
	{
		if (const auto* mesh = renderer->meshHandle.Get())
		{
			const glm::vec3 minimum = mesh->GetMin();
			const glm::vec3 maximum = mesh->GetMax();
			bounds[0] = minimum.x; bounds[1] = minimum.y; bounds[2] = minimum.z;
			bounds[3] = maximum.x; bounds[4] = maximum.y; bounds[5] = maximum.z;
			meshCenterLocal = (minimum + maximum) * 0.5f;
			hasMeshBounds = true;
		}
	}
	else if (const auto* renderer = TryGetEnabledComponent<SkinnedMeshRendererComponent>(world, entity))
	{
		if (const auto* mesh = renderer->meshHandle.Get())
		{
			const glm::vec3 minimum = mesh->GetMin();
			const glm::vec3 maximum = mesh->GetMax();
			bounds[0] = minimum.x; bounds[1] = minimum.y; bounds[2] = minimum.z;
			bounds[3] = maximum.x; bounds[4] = maximum.y; bounds[5] = maximum.z;
			meshCenterLocal = (minimum + maximum) * 0.5f;
			hasMeshBounds = true;
		}
	}

	const bool useCenterMode = (m_GizmoPivotMode == GizmoPivotMode::Center) && hasMeshBounds;
	glm::mat4 gizmoMatrix = useCenterMode ? (worldMatrix * glm::translate(glm::mat4(1.0f), meshCenterLocal)) : worldMatrix;

	const bool showBounds = m_GizmoShowBounds && editMode == TransformEditMode::Scale;
	const std::string entityId = std::to_string(entt::to_integral(entity));

	ImGui::PushID(this);
	ImGui::PushID(static_cast<const void*>(scene));
	ImGui::PushID(entityId.c_str());

	ImGuizmo::SetOrthographic(IsOrthographic());
	ImGuizmo::SetDrawlist();
	ImGuizmo::SetRect(m_ImageScreenPos.x, m_ImageScreenPos.y, m_ImageSize.x, m_ImageSize.y);

	if (editMode == TransformEditMode::Translation &&
		DrawNavMeshLandingGizmo(*scene, entity, worldMatrix, *cameraBuffer, imageHovered,
			useSnap ? glm::value_ptr(snapValues) : nullptr))
	{
		ImGui::PopID();
		ImGui::PopID();
		ImGui::PopID();
		return;
	}

	ImGuizmo::SetID(static_cast<int>(ImGui::GetID("EntityGizmo")));
	auto& history = Application::Get().GetEditHistory();
	const std::array targets{ entity };
	// 랜드스케이프 타일은 격자로 위치가 정해지므로 기즈모로 옮기지 않는다(R1-2).
	const bool operationLocked = TransformPropertyEditor::IsLocked(world, entity, editMode) || Engine::TerrainUtility::IsLandscapeTile(world, entity);
	const bool changed = !operationLocked && ImGuizmo::Manipulate(glm::value_ptr(viewMatrix), glm::value_ptr(projectionMatrix),
		m_GizmoOperation, m_GizmoMode, glm::value_ptr(gizmoMatrix), nullptr,
		useSnap ? glm::value_ptr(snapValues) : nullptr, showBounds ? bounds : nullptr,
		showBounds && useSnap ? glm::value_ptr(snapValues) : nullptr);

	if (changed)
	{
		worldMatrix = useCenterMode ? (gizmoMatrix * glm::translate(glm::mat4(1.0f), -meshCenterLocal)) : gizmoMatrix;
		const bool snapped = (editMode == TransformEditMode::Translation && (m_VertexSnapToggle || m_SurfaceSnapEnabled))
			? ApplySurfaceOrVertexSnap(*scene, entity, worldMatrix, *cameraBuffer) : false;
		if (history.Enabled())
		{
			auto before = SceneEditSnapshot::Capture(*scene, targets);
			bool applied = before && TransformPropertyEditor::ApplyWorldMatrix(world, entity, worldMatrix, editMode);
			if (applied && snapped && m_SurfaceSnapEnabled)
				applied = TransformPropertyEditor::ApplyWorldMatrix(world, entity, worldMatrix, TransformEditMode::Rotation);
			if (applied)
			{
				history.Record(std::move(before), SceneEditSnapshot::Capture(*scene, targets), "History.Command.Transform", true);
				if (PrefabModeManager::Get().IsInPrefabMode())
					PrefabModeManager::Get().MarkDirty();
			}
			else ImGui::SetTooltip("%s", LOCAL_CSTR("Viewport.TransformRejected"));
		}
	}

	ImGui::PopID();
	ImGui::PopID();
	ImGui::PopID();
}

bool SceneViewportPanel::ApplySurfaceOrVertexSnap(Engine::Scene& scene, entt::entity entity,
	glm::mat4& inOutWorldMatrix, const CameraBuffer& camera)
{
	const auto screenMouse = InputManager::Get().GetScreenMousePosition();
	Engine::Ray ray{};
	float maxDistance = 0.0f;
	if (!ScreenPosToRay(ImVec2(screenMouse.x, screenMouse.y), ray, maxDistance))
		return false;

	auto& registry = scene.GetRegistry();

	if (m_VertexSnapToggle)
	{
		const glm::vec3 curPos(inOutWorldMatrix[3]);
		float bestDistSq = 4.0f; // 2m vertex snap radius
		glm::vec3 bestVertex = curPos;
		bool found = false;

		auto view = registry.view<Engine::StaticMeshRendererComponent, Engine::WorldTransformComponent>();
		for (auto other : view)
		{
			if (other == entity) continue;
			const auto* mesh = view.get<Engine::StaticMeshRendererComponent>(other).meshHandle.Get();
			if (!mesh) continue;
			const auto& rawPos = mesh->GetRawStreamData(Engine::EMeshStream::Position);
			const uint32 stride = mesh->GetStreamStride(Engine::EMeshStream::Position);
			const uint32 count = mesh->GetStreamCount(Engine::EMeshStream::Position);
			if (rawPos.empty() || stride < sizeof(glm::vec3) || count == 0) continue;

			const glm::mat4& otherWorld = view.get<Engine::WorldTransformComponent>(other).worldMatrix;
			const uint32 step = std::max(1u, count / 1024u); // Bound per-frame cost on very dense meshes
			for (uint32 i = 0; i < count; i += step)
			{
				const std::size_t offset = static_cast<std::size_t>(i) * stride;
				if (offset + sizeof(glm::vec3) > rawPos.size()) break;
				glm::vec3 localV{};
				std::memcpy(&localV, rawPos.data() + offset, sizeof(glm::vec3));
				const glm::vec3 worldV(otherWorld * glm::vec4(localV, 1.0f));
				const glm::vec3 d = worldV - curPos;
				const float dSq = glm::dot(d, d);
				if (dSq < bestDistSq)
				{
					bestDistSq = dSq;
					bestVertex = worldV;
					found = true;
				}
			}
		}

		if (found)
		{
			inOutWorldMatrix[3] = glm::vec4(bestVertex, 1.0f);
			return true;
		}
	}

	if (m_SurfaceSnapEnabled)
	{
		Engine::HitResult bestHit{};
		float nearest = maxDistance;
		bool hitAny = false;

		auto view = registry.view<Engine::StaticMeshRendererComponent, Engine::WorldTransformComponent>();
		for (auto other : view)
		{
			if (other == entity) continue;
			const auto* mesh = view.get<Engine::StaticMeshRendererComponent>(other).meshHandle.Get();
			if (!mesh) continue;
			Engine::HitResult candidate{};
			if (Engine::Collision::Raycast(ray, *mesh, view.get<Engine::WorldTransformComponent>(other).worldMatrix,
				candidate, nearest) && candidate.distance < nearest)
			{
				nearest = candidate.distance;
				bestHit = candidate;
				hitAny = true;
			}
		}

		auto terrainView = registry.view<Engine::TerrainComponent, Engine::WorldTransformComponent>();
		for (auto other : terrainView)
		{
			if (other == entity) continue;
			Engine::HitResult candidate{};
			if (Engine::Collision::Raycast(ray, terrainView.get<Engine::TerrainComponent>(other),
				terrainView.get<Engine::WorldTransformComponent>(other).worldMatrix,
				candidate, nearest) && candidate.distance < nearest)
			{
				nearest = candidate.distance;
				bestHit = candidate;
				hitAny = true;
			}
		}

		if (hitAny && std::isfinite(bestHit.distance))
		{
			const glm::vec3 scale(
				glm::length(glm::vec3(inOutWorldMatrix[0])),
				glm::length(glm::vec3(inOutWorldMatrix[1])),
				glm::length(glm::vec3(inOutWorldMatrix[2])));
			const glm::vec3 n = glm::dot(bestHit.normal, bestHit.normal) > 1e-6f
				? glm::normalize(bestHit.normal) : glm::vec3(0.0f, 1.0f, 0.0f);
			const glm::vec3 refForward = std::abs(n.z) < 0.9f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
			const glm::vec3 right = glm::normalize(glm::cross(n, refForward));
			const glm::vec3 forward = glm::cross(right, n);

			inOutWorldMatrix[0] = glm::vec4(right * scale.x, 0.0f);
			inOutWorldMatrix[1] = glm::vec4(n * scale.y, 0.0f);
			inOutWorldMatrix[2] = glm::vec4(forward * scale.z, 0.0f);
			inOutWorldMatrix[3] = glm::vec4(bestHit.point, 1.0f);
			return true;
		}
	}

	return false;
}

bool SceneViewportPanel::DrawNavMeshLandingGizmo(Engine::Scene& scene, entt::entity entity, const mat4& ownerWorld,
	const CameraBuffer& camera, bool imageHovered, const float* snap)
{
#if BAM_WITH_NAVIGATION_MODULE
	auto& history = Application::Get().GetEditHistory();
	auto& world = scene.GetRegistry();
	auto* link = TryGetEnabledComponent<Engine::NavMeshLinkComponent>(world, entity);
	if (!link || !PIEManager::Get().IsEditing() || !history.Enabled()
#if BAM_WITH_TERRAIN_MODULE
		|| (TerrainEditor::Get() && TerrainEditor::Get()->IsSculptingActive())
#endif
		)
		return false;

	const glm::dmat4 owner(ownerWorld);
	vec3 landing;
	if (!TryTransformLocalPoint(owner, link->landingOffset, landing))
		return false;

	ImGuizmo::SetID(static_cast<int>(ImGui::GetID("NavMeshLandingGizmo")));
	const bool usingLanding = ImGuizmo::IsUsing();
	if (ImGuizmo::IsUsingAny() && !usingLanding)
		return false;

	auto& input = InputManager::Get();
	const bool navigating = input.IsAltPressed() || input.IsMouseButtonPressed(EMouseButton::Right) ||
		input.IsMouseButtonPressed(EMouseButton::Middle) || ImViewGuizmo::IsOver() || ImViewGuizmo::IsUsing();
	const bool allowInput = !navigating && (imageHovered || usingLanding);

	mat4 landingMatrix = ownerWorld;
	landingMatrix[3] = vec4(landing, 1.0f);
	ImGuizmo::Enable(allowInput);
	const bool changed = ImGuizmo::Manipulate(glm::value_ptr(camera.viewMatrix), glm::value_ptr(camera.projMatrix),
		ImGuizmo::TRANSLATE, m_GizmoMode, glm::value_ptr(landingMatrix), nullptr, snap);
	const bool overLanding = allowInput && ImGuizmo::IsOver();
	ImGuizmo::Enable(true);
	if (overLanding && !ImGuizmo::IsUsing())
		ImGui::SetTooltip("%s", LOCAL_CSTR("Viewport.NavMeshLandingGizmo"));

	vec3 offset;
	if (changed && TryTransformLocalPoint(glm::inverse(owner), vec3(landingMatrix[3]), offset) && offset != link->landingOffset)
	{
		if (!m_NavMeshLandingEdited)
			history.Flush();

		const std::array targets{ entity };
		auto before = SceneEditSnapshot::Capture(scene, targets);
		if (before)
		{
			const vec3 previousOffset = link->landingOffset;
			link->landingOffset = offset;
			auto after = SceneEditSnapshot::Capture(scene, targets);
			if (after)
			{
				history.Record(std::move(before), std::move(after), "History.Command.MoveNavMeshLanding", true);
				m_NavMeshLandingEdited = true;
				if (PrefabModeManager::Get().IsInPrefabMode())
					PrefabModeManager::Get().MarkDirty();
			}
			else
			{
				link->landingOffset = previousOffset;
			}
		}
	}

	return changed || overLanding || ImGuizmo::IsUsing();
#else
	(void)scene;
	(void)entity;
	(void)ownerWorld;
	(void)camera;
	(void)imageHovered;
	(void)snap;
	return false;
#endif
}

void SceneViewportPanel::DrawImViewGuizmo()
{
	if (IsOrthographic() || !m_CameraController || m_ImageSize.x <= 0.0f || m_ImageSize.y <= 0.0f)
		return;

	TransformComponent* cameraTransform = m_CameraController->GetTransformComponent();
	if (!cameraTransform)
		return;

	ImViewGuizmo::BeginFrame();

	auto& style = ImViewGuizmo::GetStyle();
	style.scale = glm::clamp(glm::min(m_ImageSize.x, m_ImageSize.y) / 320.0f, 0.35f, 0.75f);

	const float gizmoDiameter = 256.0f * style.scale;
	const float buttonDiameter = style.toolButtonRadius * 2.0f * style.scale;
	const float padding = 6.0f;
	const float buttonSpacing = 4.0f;

	const ImVec2 gizmoPos(m_ImageScreenPos.x + m_ImageSize.x - gizmoDiameter * 0.5f, m_ImageScreenPos.y + gizmoDiameter * 0.5f);
	const ImVec2 dollyPos(gizmoPos.x - gizmoDiameter * 0.5f - buttonDiameter * 0.5f - buttonSpacing, m_ImageScreenPos.y + buttonDiameter * 0.5f - padding);
	const ImVec2 panPos(dollyPos.x - buttonDiameter - buttonSpacing, dollyPos.y);

	vec3 cameraPos = cameraTransform->position;
	quat cameraRot = cameraTransform->rotation;
	vec3 pivot = cameraPos + (cameraRot * vec3(0.0f, 0.0f, 1.0f)) * 5.0f;

	if (const Entity selectedEntity = SelectionManager::Get().GetPrimarySelectedEntity())
	{
		if (Scene* scene = selectedEntity.GetScene())
		{
			auto& registry = scene->GetRegistry();
			const entt::entity handle = selectedEntity.GetEntityHandle();
			if (registry.valid(handle))
			{
				if (const auto* worldTransform = registry.try_get<WorldTransformComponent>(handle))
					pivot = vec3(worldTransform->worldMatrix[3]);
			}
		}
	}

	bool cameraChanged = false;
	cameraChanged |= ImViewGuizmo::Rotate(cameraPos, cameraRot, pivot, gizmoPos, 0.0125f);
	cameraChanged |= ImViewGuizmo::Dolly(cameraPos, cameraRot, dollyPos, 0.05f);
	cameraChanged |= ImViewGuizmo::Pan(cameraPos, cameraRot, panPos, 0.01f);

	if (cameraChanged)
	{
		static_cast<void>(cameraTransform->SetLocalPosition(cameraPos));
		static_cast<void>(cameraTransform->SetLocalRotation(cameraRot));
		m_CameraController->SyncControlRotationFromTransform();
		m_CameraController->RefreshMatrices();
	}
}
