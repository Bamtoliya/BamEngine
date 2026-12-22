#include "SceneViewportPanel.h"
#include "SceneViewportCoordinates.h"
#include "Application.h"
#include "ComponentEnable.h"
#include "Entity.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "SceneEditHistory.h"
#include "InputManager.h"
#include "SplineCurve.h"
#include "IDComponent.h"
#include "TransformSystem.h"
#include "EditorSettingsService.h"
#include "ImViewGuizmoCompat.h"
#include "PIEManager.h"
#include "PrefabModeManager.h"
#if BAM_WITH_TERRAIN_MODULE
#include "TerrainEditor.h"
#endif
#include "TerrainUtility.h"
#include "WaterBodyComponent.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <glm/gtc/type_ptr.hpp>
#include <limits>
#include <string>
#include <vector>

static bool TryBuildSplineRollGizmo(const Engine::SplineComponent& spline, size_t index,
	const mat4& ownerWorld, const vec3& worldPosition, mat4& result)
{
	if (!spline.IsValid() || spline.Points.size() < 2 || index >= spline.Points.size())
		return false;

	std::array<vec3, Engine::SplineComponent::MaxControlPoints> positions{};
	for (size_t i = 0; i < spline.Points.size(); ++i)
		positions[i] = spline.Points[i].Position;

	const size_t segmentCount = spline.Closed ? spline.Points.size() : spline.Points.size() - 1;
	const double parameter = static_cast<double>(index) / static_cast<double>(segmentCount);

	Engine::SplineSample sample;
	if (!Engine::SplineCurve::Evaluate(
		std::span<const vec3>(positions.data(), spline.Points.size()), spline.Closed, parameter, sample))
		return false;

	glm::dvec3 forward = glm::dmat3(ownerWorld) * glm::dvec3(sample.Tangent);
	const double length = glm::length(forward);
	if (!std::isfinite(length) || length <= 0.0)
		return false;

	forward /= length;

	// 링의 평면을 구성합니다. 조작 축은 forward 하나만 사용합니다.
	const glm::dvec3 referenceUp = std::abs(forward.y) < 0.99 ?
		glm::dvec3(0.0, 1.0, 0.0) : glm::dvec3(1.0, 0.0, 0.0);
	const glm::dvec3 right = glm::normalize(glm::cross(referenceUp, forward));
	const glm::dvec3 up = glm::cross(forward, right);

	const double radians = glm::radians(std::remainder(static_cast<double>(spline.Points[index].RollDegrees), 360.0));
	const double cosine = std::cos(radians);
	const double sine = std::sin(radians);

	result = mat4(1.0f);
	result[0] = vec4(vec3(right * cosine + up * sine), 0.0f);
	result[1] = vec4(vec3(up * cosine - right * sine), 0.0f);
	result[2] = vec4(vec3(forward), 0.0f);
	result[3] = vec4(worldPosition, 1.0f);
	return true;
}

void SceneViewportPanel::DrawSelectedSpline(Engine::Scene* scene)
{
	const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (!scene || !selected || selected.GetScene() != scene)
		return;

	auto& world = scene->GetRegistry();
	const auto entity = selected.GetEntityHandle();
	if (!world.valid(entity))
		return;

	const auto* spline = TryGetEnabledComponent<Engine::SplineComponent>(world, entity);
	if (!spline || !spline->IsValid())
		return;

	mat4 worldMatrix;
	if (!Engine::TransformSystem::TryGetWorldMatrix(world, entity, worldMatrix))
		return;

	if (!m_SplinePreviewCached || m_SplinePreviewClosed != spline->Closed ||
		m_SplinePreviewSource != spline->Points)
	{
		m_SplinePreviewSource = spline->Points;
		m_SplinePreviewClosed = spline->Closed;
		m_SplinePreviewCached = true;
		m_SplinePreviewSamples.clear();

		std::vector<vec3> points;
		points.reserve(spline->Points.size());
		for (const auto& point : spline->Points)
			points.push_back(point.Position);

		if (points.size() == 1)
		{
			m_SplinePreviewSamples.push_back(points.front());
		}
		else
		{
			const size_t segmentCount = spline->Closed ? points.size() : points.size() - 1;
			const size_t samplesPerSegment = std::min(size_t{ 16 }, MaxSplinePreviewSegments / segmentCount);
			const size_t sampleCount = segmentCount * samplesPerSegment;

			std::vector<vec3> samples(sampleCount + 1);
			for (size_t i = 0; i <= sampleCount; ++i)
			{
				Engine::SplineSample sample;
				const f64 parameter = static_cast<f64>(i) / static_cast<f64>(sampleCount);
				if (!Engine::SplineCurve::Evaluate(points, spline->Closed, parameter, sample))
					return;

				samples[i] = sample.Position;
			}

			m_SplinePreviewSamples = std::move(samples);
		}
	}

	if (m_SplinePreviewSamples.empty())
		return;

	const glm::dmat4 transform(worldMatrix);
	const auto toWorld = [&transform](const vec3& local, vec3& result) -> bool
		{
			return TryTransformLocalPoint(transform, local, result);
		};

	std::array<vec3, MaxSplinePreviewSegments + 1> curvePositions{};
	std::array<vec3, Engine::SplineComponent::MaxControlPoints> controlPositions{};

	for (size_t i = 0; i < m_SplinePreviewSamples.size(); ++i)
	{
		if (!toWorld(m_SplinePreviewSamples[i], curvePositions[i]))
			return;
	}

	for (size_t i = 0; i < spline->Points.size(); ++i)
	{
		if (!toWorld(spline->Points[i].Position, controlPositions[i]))
			return;
	}

	const vec4 curveColor(0.1f, 0.9f, 1.0f, 1.0f);
	const vec4 pointColor(1.0f, 0.75f, 0.15f, 1.0f);

	for (size_t i = 1; i < m_SplinePreviewSamples.size(); ++i)
		m_DebugRenderer.DrawLine(curvePositions[i - 1], curvePositions[i], curveColor);

	constexpr float markerSize = 0.08f;
	for (size_t i = 0; i < spline->Points.size(); ++i)
	{
		const auto& position = controlPositions[i];
		m_DebugRenderer.DrawLine(position - vec3(markerSize, 0.0f, 0.0f), position + vec3(markerSize, 0.0f, 0.0f), pointColor);
		m_DebugRenderer.DrawLine(position - vec3(0.0f, markerSize, 0.0f), position + vec3(0.0f, markerSize, 0.0f), pointColor);
		m_DebugRenderer.DrawLine(position - vec3(0.0f, 0.0f, markerSize), position + vec3(0.0f, 0.0f, markerSize), pointColor);
	}
}

void SceneViewportPanel::StopSplinePointDrag()
{
	if (!m_SplinePointWasUsing)
		return;

	Application::Get().GetEditHistory().Flush();

	// 외부 편집으로 중단된 ImGuizmo 드래그 상태도 종료합니다.
	ImGuizmo::Enable(false);
	ImGuizmo::Enable(true);

	m_SplinePointWasUsing = false;
	m_SplinePointBlockUntilRelease = InputManager::Get().IsMouseButtonPressed(EMouseButton::Left);
}

void SceneViewportPanel::ResetSplinePointSelection()
{
	StopSplinePointDrag();

	m_SplinePointScene = nullptr;
	m_SplinePointEntity = entt::null;
	m_SplinePointOwnerId = 0;
	m_SplinePointRevision = 0;
	m_SplinePointIndex = -1;
	m_SplinePointExpected.clear();
}

void SceneViewportPanel::SelectSplinePoint(Engine::Scene* scene, entt::entity entity, int index)
{
	auto& history = Application::Get().GetEditHistory();
	const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();

	if (!PIEManager::Get().IsEditing() || !history.Enabled() || !scene || !selected ||
		selected.GetScene() != scene || selected.GetEntityHandle() != entity)
		return;

	auto& world = scene->GetRegistry();
	if (!world.valid(entity))
		return;

	const auto* spline = TryGetEnabledComponent<Engine::SplineComponent>(world, entity);
	const auto* identity = world.try_get<Engine::IDComponent>(entity);

	if (!spline || !identity || spline->Points.size() > Engine::SplineComponent::MaxControlPoints)
		return;

	StopSplinePointDrag();

	m_SplinePointScene = scene;
	m_SplinePointEntity = entity;
	m_SplinePointOwnerId = identity->id;
	m_SplinePointRevision = history.Revision();
	m_SplinePointExpected = spline->Points;
	m_SplinePointIndex = index >= 0 && static_cast<size_t>(index) < spline->Points.size() ? index : -1;

	if (m_SplinePointIndex >= 0 &&
		m_GizmoOperation != ImGuizmo::TRANSLATE && m_GizmoOperation != ImGuizmo::ROTATE)
		m_GizmoOperation = ImGuizmo::TRANSLATE;
}

bool SceneViewportPanel::DrawSplinePointEditor(bool imageHovered)
{
	auto& input = InputManager::Get();
	auto& history = Application::Get().GetEditHistory();

	if (!input.IsMouseButtonPressed(EMouseButton::Left))
		m_SplinePointBlockUntilRelease = false;

	auto* scene = SceneManager::Get().GetCurrentScene();
	const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();

	if (!PIEManager::Get().IsEditing() || !history.Enabled() ||
		!scene || !selected || selected.GetScene() != scene
#if BAM_WITH_TERRAIN_MODULE
		|| (TerrainEditor::Get() && TerrainEditor::Get()->IsSculptingActive())
#endif
		)
	{
		ResetSplinePointSelection();
		return m_SplinePointBlockUntilRelease;
	}

	auto& world = scene->GetRegistry();
	const auto entity = selected.GetEntityHandle();
	auto* spline = world.valid(entity) ? TryGetEnabledComponent<Engine::SplineComponent>(world, entity) : nullptr;
	const auto* identity = world.valid(entity) ? world.try_get<Engine::IDComponent>(entity) : nullptr;

	if (!spline || !identity || spline->Points.empty() ||
		spline->Points.size() > Engine::SplineComponent::MaxControlPoints)
	{
		ResetSplinePointSelection();
		return m_SplinePointBlockUntilRelease;
	}

	const bool ownerChanged = m_SplinePointScene != scene || m_SplinePointEntity != entity ||
		m_SplinePointOwnerId != identity->id;

	if (ownerChanged)
	{
		ResetSplinePointSelection();

		m_SplinePointScene = scene;
		m_SplinePointEntity = entity;
		m_SplinePointOwnerId = identity->id;
		m_SplinePointRevision = history.Revision();
		m_SplinePointExpected = spline->Points;
	}
	else if (m_SplinePointRevision != history.Revision() || m_SplinePointExpected != spline->Points)
	{
		StopSplinePointDrag();

		// 값 편집은 같은 인덱스를 유지하고, 추가·삭제는 선택을 해제합니다.
		if (m_SplinePointExpected.size() != spline->Points.size() ||
			(m_SplinePointIndex >= 0 && static_cast<size_t>(m_SplinePointIndex) >= spline->Points.size()))
			m_SplinePointIndex = -1;

		m_SplinePointRevision = history.Revision();
		m_SplinePointExpected = spline->Points;
	}

	if (m_SplinePointBlockUntilRelease)
		return true;

	const auto camera = GetActiveCameraBuffer();
	mat4 ownerWorld;
	if (!camera || !TransformSystem::TryGetWorldMatrix(world, entity, ownerWorld))
	{
		ResetSplinePointSelection();
		return m_SplinePointBlockUntilRelease;
	}

	const glm::dmat4 ownerMatrix(ownerWorld);
	std::array<vec3, Engine::SplineComponent::MaxControlPoints> worldPoints{};
	std::array<ImVec2, Engine::SplineComponent::MaxControlPoints> screenPoints{};
	std::array<bool, Engine::SplineComponent::MaxControlPoints> visible{};

	const auto mouse = input.GetScreenMousePosition();
	const float radius = std::max(5.0f, ImGui::GetFontSize() * 0.35f);
	float nearestDistance = radius * radius * 2.25f;
	double nearestDepth = (std::numeric_limits<double>::max)();
	int hoveredPoint = -1;

	for (size_t i = 0; i < spline->Points.size(); ++i)
	{
		if (!TryTransformLocalPoint(ownerMatrix, spline->Points[i].Position, worldPoints[i]))
		{
			ResetSplinePointSelection();
			return m_SplinePointBlockUntilRelease;
		}

		visible[i] = WorldToViewportScreen(
			worldPoints[i], camera->viewProjMatrix, m_ImageScreenPos, m_ImageSize, screenPoints[i]);

		if (!visible[i])
			continue;

		const float dx = mouse.x - screenPoints[i].x;
		const float dy = mouse.y - screenPoints[i].y;
		const float distance = dx * dx + dy * dy;
		const double depth = glm::length(glm::dvec3(worldPoints[i]) - glm::dvec3(camera->cameraPosition));

		if (distance < nearestDistance ||
			(std::abs(distance - nearestDistance) < 0.01f && depth < nearestDepth))
		{
			nearestDistance = distance;
			nearestDepth = depth;
			hoveredPoint = static_cast<int>(i);
		}
	}

	auto* drawList = ImGui::GetWindowDrawList();
	drawList->PushClipRect(m_ImageScreenPos,
		ImVec2(m_ImageScreenPos.x + m_ImageSize.x, m_ImageScreenPos.y + m_ImageSize.y), true);

	for (size_t i = 0; i < spline->Points.size(); ++i)
	{
		if (!visible[i])
			continue;

		const bool selectedPoint = static_cast<int>(i) == m_SplinePointIndex;
		const ImU32 color = selectedPoint ? IM_COL32(255, 180, 40, 255) : IM_COL32(60, 210, 240, 255);
		drawList->AddCircleFilled(screenPoints[i], radius, color);
		drawList->AddCircle(screenPoints[i], radius, IM_COL32(20, 25, 30, 255), 0, 1.5f);
	}

	drawList->PopClipRect();

	const bool navigating = input.IsAltPressed() || input.IsMouseButtonPressed(EMouseButton::Right) ||
		input.IsMouseButtonPressed(EMouseButton::Middle) || ImViewGuizmo::IsOver() || ImViewGuizmo::IsUsing();

	bool gizmoOver = false;
	bool usingNow = false;
	const double determinant = glm::determinant(ownerMatrix);
	const bool invertible = std::isfinite(determinant) && determinant != 0.0;

	const bool translating = m_GizmoOperation == ImGuizmo::TRANSLATE;
	const bool rotating = m_GizmoOperation == ImGuizmo::ROTATE;

	if (m_SplinePointWasUsing &&
		(m_SplinePointDragOperation != m_GizmoOperation || m_SplinePointDragOwnerWorld != ownerWorld ||
			navigating || ImGui::GetIO().WantTextInput))
		StopSplinePointDrag();

	if (m_SplinePointBlockUntilRelease)
		return true;

	if (m_SplinePointIndex >= 0 && (translating || rotating))
	{
		const size_t index = static_cast<size_t>(m_SplinePointIndex);
		mat4 pointWorld = ownerWorld;
		pointWorld[3] = vec4(worldPoints[index], 1.0f);

		const bool ready = rotating ?
			TryBuildSplineRollGizmo(*spline, index, ownerWorld, worldPoints[index], pointWorld) : invertible;

		if (ready)
		{
			ImGui::PushID(this);
			ImGui::PushID(static_cast<const void*>(scene));
			ImGui::PushID(std::to_string(identity->id).c_str());
			ImGui::PushID(m_SplinePointIndex);

			ImGuizmo::SetID(static_cast<int>(ImGui::GetID("SplinePointGizmo")));
			ImGuizmo::SetOrthographic(IsOrthographic());
			ImGuizmo::SetDrawlist();
			ImGuizmo::SetRect(m_ImageScreenPos.x, m_ImageScreenPos.y, m_ImageSize.x, m_ImageSize.y);

			// 다른 뷰포트나 다른 대상의 진행 중 드래그를 중단하지 않습니다.
			const bool anotherGizmoUsing = ImGuizmo::IsUsingAny() && !ImGuizmo::IsUsing();

			if (!anotherGizmoUsing)
			{
				const auto& preferences = EditorSettingsService::Get().GetPreferences();
				const float snapStep = rotating ? preferences.GizmoSnapRotation : preferences.GizmoSnapTranslation;
				const vec3 snap(snapStep);
				const bool useSnap = (m_GizmoUseSnap || input.IsCtrlPressed()) &&
					std::isfinite(snapStep) && snapStep > 0.0f;

				const bool allowInput = !navigating && !ImGui::GetIO().WantTextInput &&
					(imageHovered || m_SplinePointWasUsing);
				const mat4 beforeMatrix = pointWorld;

				// Inspector 편집 중에도 표시하되, 뷰포트 밖에서는 조작하지 않습니다.
				ImGuizmo::Enable(allowInput);
				const bool changed = ImGuizmo::Manipulate(
					glm::value_ptr(camera->viewMatrix), glm::value_ptr(camera->projMatrix),
					rotating ? ImGuizmo::ROTATE_Z : ImGuizmo::TRANSLATE,
					rotating ? ImGuizmo::LOCAL : m_GizmoMode, glm::value_ptr(pointWorld), nullptr,
					useSnap ? glm::value_ptr(snap) : nullptr);

				gizmoOver = allowInput && ImGuizmo::IsOver();
				usingNow = allowInput && ImGuizmo::IsUsing() &&
					input.IsMouseButtonPressed(EMouseButton::Left);
				ImGuizmo::Enable(true);

				if (usingNow && !m_SplinePointWasUsing)
				{
					history.Flush();
					m_SplinePointDragOperation = m_GizmoOperation;
					m_SplinePointDragOwnerWorld = ownerWorld;
				}

				if (changed)
				{
					const auto previous = spline->Points[index];
					auto candidate = previous;
					bool valid = true;

					if (rotating)
					{
						const glm::dvec3 beforeRight(beforeMatrix[0]);
						const glm::dvec3 afterRight(pointWorld[0]);
						const glm::dvec3 axis(beforeMatrix[2]);

						const double sine = glm::dot(axis, glm::cross(beforeRight, afterRight));
						const double cosine = glm::dot(beforeRight, afterRight);
						const double delta = glm::degrees(std::atan2(sine, cosine));
						const double roll = static_cast<double>(previous.RollDegrees) + delta;
						const double limit = static_cast<double>((std::numeric_limits<float>::max)());

						valid = std::isfinite(roll) && std::abs(roll) <= limit;
						if (valid)
							candidate.RollDegrees = static_cast<f32>(roll);
					}
					else
					{
						vec3 newWorldPos(pointWorld[3]);
						const bool autoTerrainSnap = m_SurfaceSnapEnabled
#if BAM_WITH_TERRAIN_MODULE
							|| (TerrainEditor::Get() && TerrainEditor::Get()->IsSplineSnapToTerrain() && !input.IsAltPressed())
#endif
							;
						if (autoTerrainSnap)
						{
							Engine::TerrainSurfaceSample surf{};
							if (Engine::TerrainUtility::SampleSceneHeightWorld(world, newWorldPos.x, newWorldPos.z, surf))
							{
								f32 snapOffset = 0.15f;
								if (const auto* wb = world.try_get<Engine::WaterBodyComponent>(entity);
									wb && wb->BodyType == Engine::EWaterBodyType::River)
								{
									snapOffset = wb->TerrainSurfaceOffset;
								}
#if BAM_WITH_TERRAIN_MODULE
								else if (TerrainEditor::Get())
								{
									snapOffset = TerrainEditor::Get()->GetRiverSurfaceOffset();
								}
#endif
								newWorldPos.y = surf.WorldY + snapOffset;
							}
						}
						valid = TryTransformLocalPoint(
							glm::inverse(ownerMatrix), newWorldPos, candidate.Position);
					}

					bool applied = false;
					if (valid && candidate != previous)
					{
						const std::array targets{ entity };
						auto before = SceneEditSnapshot::Capture(*scene, targets);

						if (before)
						{
							spline->Points[index] = candidate;
							auto after = spline->IsValid() ?
								SceneEditSnapshot::Capture(*scene, targets) : SceneEditSnapshot{};

							if (after)
							{
								const char* label = rotating ?
									"History.Command.RotateSplinePoint" : "History.Command.MoveSplinePoint";
								history.Record(std::move(before), std::move(after), label, true);
								m_SplinePointExpected = spline->Points;
								m_SplinePointRevision = history.Revision();
								applied = true;

								auto& prefab = PrefabModeManager::Get();
								if (prefab.IsInPrefabMode() && prefab.GetPrefabScene() == scene)
									prefab.MarkDirty();
							}
							else
							{
								spline->Points[index] = previous;
							}
						}
					}

					if (!valid || (candidate != previous && !applied))
						ImGui::SetTooltip("%s", LOCAL_CSTR("Spline.PointEditRejected"));
				}
			}

			ImGui::PopID();
			ImGui::PopID();
			ImGui::PopID();
			ImGui::PopID();
		}
		else if (rotating && imageHovered && hoveredPoint == m_SplinePointIndex)
		{
			ImGui::SetTooltip("%s", LOCAL_CSTR("Spline.RollUnavailable"));
		}
	}
	else if (m_SplinePointWasUsing)
	{
		StopSplinePointDrag();
	}

	if (m_SplinePointWasUsing && !usingNow)
		history.Flush();

	m_SplinePointWasUsing = usingNow;

	if (imageHovered && hoveredPoint >= 0 && !usingNow)
		ImGui::SetTooltip("%s", LOCAL_FMT("Spline.PointHint", hoveredPoint).c_str());

	// Alt+Shift+좌클릭으로 호버된 제어점 삭제 (최소 2개 유지)
	const bool canRemoveHovered = imageHovered && ImGui::IsWindowHovered() &&
		!ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput &&
		input.IsAltPressed() && input.IsShiftPressed() && hoveredPoint >= 0 &&
		spline->Points.size() > 2u && !usingNow && !gizmoOver;
	if (canRemoveHovered && input.IsMouseButtonDown(EMouseButton::Left))
	{
		const std::array targets{ entity };
		auto before = SceneEditSnapshot::Capture(*scene, targets);
		if (before)
		{
			spline->Points.erase(spline->Points.begin() + hoveredPoint);
			auto after = SceneEditSnapshot::Capture(*scene, targets);
			if (after)
			{
				history.Record(std::move(before), std::move(after), "History.Command.MoveSplinePoint");
				m_SplinePointIndex = std::min(hoveredPoint, static_cast<int>(spline->Points.size()) - 1);
				m_SplinePointExpected = spline->Points;
				m_SplinePointRevision = history.Revision();
				m_PickingRequest.pending = false;
				return true;
			}
		}
	}

	const bool canSelect = imageHovered && ImGui::IsWindowHovered() &&
		!ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput && !navigating &&
		!usingNow && !gizmoOver && !ImGuizmo::IsUsingAny();

	if (canSelect && input.IsMouseButtonDown(EMouseButton::Left))
	{
		// Shift+좌클릭: 클릭한 지형/표면 위치에 새 스플라인 제어점을 즉시 추가하고 선택한다.
		if (hoveredPoint < 0 && input.IsShiftPressed() && invertible &&
			spline->Points.size() < Engine::SplineComponent::MaxControlPoints)
		{
			if (const auto hitWorldOpt = PickWorldPoint(mouse))
			{
				vec3 placeWorld = *hitWorldOpt;
				Engine::TerrainSurfaceSample surf{};
				if (Engine::TerrainUtility::SampleSceneHeightWorld(world, placeWorld.x, placeWorld.z, surf))
				{
					f32 snapOffset = 0.15f;
					if (const auto* wb = world.try_get<Engine::WaterBodyComponent>(entity);
						wb && wb->BodyType == Engine::EWaterBodyType::River)
					{
						snapOffset = wb->TerrainSurfaceOffset;
					}
#if BAM_WITH_TERRAIN_MODULE
					else if (TerrainEditor::Get())
					{
						snapOffset = TerrainEditor::Get()->GetRiverSurfaceOffset();
					}
#endif
					placeWorld.y = surf.WorldY + snapOffset;
				}

				vec3 localPos{};
				if (TryTransformLocalPoint(glm::inverse(ownerMatrix), placeWorld, localPos))
				{
					const std::array targets{ entity };
					auto before = SceneEditSnapshot::Capture(*scene, targets);
					if (before)
					{
						Engine::SplinePoint newPt{};
						newPt.Position = localPos;
						const int insertIdx = (m_SplinePointIndex >= 0 && static_cast<size_t>(m_SplinePointIndex + 1) < spline->Points.size())
							? (m_SplinePointIndex + 1)
							: static_cast<int>(spline->Points.size());
						spline->Points.insert(spline->Points.begin() + insertIdx, newPt);
						auto after = SceneEditSnapshot::Capture(*scene, targets);
						if (after)
						{
							history.Record(std::move(before), std::move(after), "History.Command.MoveSplinePoint");
							m_SplinePointIndex = insertIdx;
							m_SplinePointExpected = spline->Points;
							m_SplinePointRevision = history.Revision();
							if (m_GizmoOperation != ImGuizmo::TRANSLATE && m_GizmoOperation != ImGuizmo::ROTATE)
								m_GizmoOperation = ImGuizmo::TRANSLATE;
							m_PickingRequest.pending = false;
							return true;
						}
					}
				}
			}
		}

		m_SplinePointIndex = hoveredPoint;
		if (hoveredPoint >= 0)
		{
			if (m_GizmoOperation != ImGuizmo::TRANSLATE && m_GizmoOperation != ImGuizmo::ROTATE)
				m_GizmoOperation = ImGuizmo::TRANSLATE;
			m_PickingRequest.pending = false;
		}
	}

	return m_SplinePointIndex >= 0;
}
