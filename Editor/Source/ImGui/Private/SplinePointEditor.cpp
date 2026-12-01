#include "SplinePointEditor.h"
#include "GizmoHelper.h"
#include "InputManager.h"
#include "SplineCurve.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>

BEGIN(Editor)

namespace
{
	// 비유한 값이 화면 계산으로 번지지 않게 막는다.
	bool IsFinitePoint(const Engine::vec3& value)
	{
		return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
	}
}

bool SampleSplinePolyline(std::span<const Engine::SplinePoint> points, bool closed, size_t maxSegments, std::vector<Engine::vec3>& out)
{
	out.clear();
	if (points.size() < 2 || maxSegments == 0) return false;

	std::vector<Engine::vec3> positions;
	positions.reserve(points.size());
	for (const auto& point : points) positions.push_back(point.Position);

	const size_t segmentCount = closed ? points.size() : points.size() - 1;
	const size_t perSegment = std::clamp<size_t>(maxSegments / segmentCount, 1, 16);
	const size_t sampleCount = segmentCount * perSegment;

	out.resize(sampleCount + 1);
	for (size_t i = 0; i <= sampleCount; ++i)
	{
		Engine::SplineSample sample;
		if (!Engine::SplineCurve::Evaluate(positions, closed, static_cast<double>(i) / static_cast<double>(sampleCount), sample))
		{
			out.clear();
			return false;
		}
		out[i] = sample.Position;
	}
	return true;
}

SplinePointEditResult SplinePointEditor::Draw(const char* gizmoId, std::vector<Engine::SplinePoint>& points, bool closed,
	const Engine::mat4& localToWorld, const CameraBuffer& camera, const ImVec2& screenOrigin, const ImVec2& size,
	bool orthographic, bool allowInput)
{
	SplinePointEditResult result;
	if (size.x <= 0.0f || size.y <= 0.0f || points.empty() || points.size() > Engine::SplineComponent::MaxControlPoints)
	{
		ResetSelection();
		return result;
	}
	if (m_SelectedIndex >= static_cast<int>(points.size())) m_SelectedIndex = -1;

	const auto toWorld = [&](const Engine::vec3& local) { return Engine::vec3(localToWorld * Engine::vec4(local, 1.0f)); };
	const auto& viewProj = camera.viewProjMatrix;
	auto* drawList = ImGui::GetWindowDrawList();
	drawList->PushClipRect(screenOrigin, ImVec2(screenOrigin.x + size.x, screenOrigin.y + size.y), true);

	// 곡선
	std::vector<Engine::vec3> samples;
	if (SampleSplinePolyline(points, closed, 512, samples))
	{
		ImVec2 previous{};
		bool hasPrevious = false;
		for (const auto& local : samples)
		{
			ImVec2 screen{};
			if (!GizmoHelper::WorldToScreen(toWorld(local), viewProj, screenOrigin, size, screen)) { hasPrevious = false; continue; }
			if (hasPrevious) drawList->AddLine(previous, screen, IM_COL32(25, 230, 255, 255), 1.5f);
			previous = screen;
			hasPrevious = true;
		}
	}

	// 제어점: 화면 위치와 가장 가까운 점을 고른다.
	auto& input = Engine::InputManager::Get();
	const auto mouse = input.GetScreenMousePosition();
	const float radius = std::max(5.0f, ImGui::GetFontSize() * 0.35f);
	float nearest = radius * radius * 2.25f;
	int hovered = -1;
	std::array<Engine::vec3, Engine::SplineComponent::MaxControlPoints> worldPoints{};
	for (size_t i = 0; i < points.size(); ++i)
	{
		worldPoints[i] = toWorld(points[i].Position);
		ImVec2 screen{};
		if (!IsFinitePoint(worldPoints[i]) || !GizmoHelper::WorldToScreen(worldPoints[i], viewProj, screenOrigin, size, screen)) continue;

		const bool selected = static_cast<int>(i) == m_SelectedIndex;
		drawList->AddCircleFilled(screen, radius, selected ? IM_COL32(255, 180, 40, 255) : IM_COL32(60, 210, 240, 255));
		drawList->AddCircle(screen, radius, IM_COL32(20, 25, 30, 255), 0, 1.5f);

		const float dx = mouse.x - screen.x;
		const float dy = mouse.y - screen.y;
		const float distance = dx * dx + dy * dy;
		if (distance < nearest) { nearest = distance; hovered = static_cast<int>(i); }
	}
	drawList->PopClipRect();

	// 선택: 카메라 조작(Alt, 우·중 버튼)이나 기즈모 조작과 겹치지 않을 때만 좌클릭으로 고른다.
	using Engine::EMouseButton;
	const bool navigating = input.IsAltPressed() || input.IsMouseButtonPressed(EMouseButton::Right) || input.IsMouseButtonPressed(EMouseButton::Middle);
	if (allowInput && !navigating && hovered >= 0 && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing() && input.IsMouseButtonDown(EMouseButton::Left))
		m_SelectedIndex = hovered;

	// 이동 기즈모: 월드 축 이동만 한다. 결과 월드 위치를 역행렬로 로컬로 되돌린다.
	const double determinant = glm::determinant(glm::dmat4(localToWorld));
	if (m_SelectedIndex < 0 || !IsFinitePoint(worldPoints[m_SelectedIndex]) || !std::isfinite(determinant) || determinant == 0.0)
	{
		m_WasUsing = false;
		return result;
	}

	GizmoHelper::BeginViewport(camera, screenOrigin, size, orthographic);
	Engine::mat4 gizmoWorld = glm::translate(Engine::mat4(1.0f), worldPoints[m_SelectedIndex]);
	GizmoParams params;
	params.Operation = ImGuizmo::TRANSLATE;
	params.Mode = ImGuizmo::WORLD;
	params.AllowInput = allowInput || m_WasUsing;
	const GizmoResult gizmo = GizmoHelper::Manipulate(gizmoId, gizmoWorld, params, m_WasUsing);

	result.Using = gizmo.IsUsing;
	result.DragStarted = gizmo.DragStarted;
	result.DragEnded = gizmo.DragEnded;
	if (gizmo.Changed)
	{
		const Engine::vec3 local = Engine::vec3(glm::inverse(localToWorld) * Engine::vec4(gizmo.Position, 1.0f));
		if (IsFinitePoint(local))
		{
			points[m_SelectedIndex].Position = local;
			result.Changed = true;
		}
	}
	return result;
}

END
