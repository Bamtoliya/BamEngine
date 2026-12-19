#include "SceneViewportPanel.h"
#include "SceneViewportCoordinates.h"
#include "EditorCameraController.h"
#include "EditorDesignTokens.h"
#include "EditorUI.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "Scene.h"
#include "ComponentEnable.h"
#include "CameraComponent.h"
#include "NameComponent.h"
#include "WorldTransformComponent.h"
#include "StaticMeshRendererComponent.h"
#include "SkinnedMeshRendererComponent.h"
#include "FlagComponent.h"
#include "Mesh.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "Unicode.h"
#include "IconsFontAwesome7.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>

namespace
{
	void DrawWireBoxProjected(ImDrawList* drawList, const glm::vec3& localMin, const glm::vec3& localMax,
		const glm::mat4& model, const glm::mat4& viewProj, const ImVec2& origin, const ImVec2& size,
		ImU32 color, float thickness)
	{
		const glm::vec3 corners[8] = {
			glm::vec3(model * glm::vec4(localMin.x, localMin.y, localMin.z, 1.0f)),
			glm::vec3(model * glm::vec4(localMax.x, localMin.y, localMin.z, 1.0f)),
			glm::vec3(model * glm::vec4(localMax.x, localMax.y, localMin.z, 1.0f)),
			glm::vec3(model * glm::vec4(localMin.x, localMax.y, localMin.z, 1.0f)),
			glm::vec3(model * glm::vec4(localMin.x, localMin.y, localMax.z, 1.0f)),
			glm::vec3(model * glm::vec4(localMax.x, localMin.y, localMax.z, 1.0f)),
			glm::vec3(model * glm::vec4(localMax.x, localMax.y, localMax.z, 1.0f)),
			glm::vec3(model * glm::vec4(localMin.x, localMax.y, localMax.z, 1.0f)),
		};
		static constexpr int kEdges[12][2] = {
			{0,1},{1,2},{2,3},{3,0},{4,5},{5,6},{6,7},{7,4},{0,4},{1,5},{2,6},{3,7}
		};
		for (int i = 0; i < 12; ++i)
		{
			ImVec2 a, b;
			if (Editor::WorldToViewportScreen(corners[kEdges[i][0]], viewProj, origin, size, a) &&
				Editor::WorldToViewportScreen(corners[kEdges[i][1]], viewProj, origin, size, b))
			{
				drawList->AddLine(a, b, color, thickness);
			}
		}
	}

	bool BuildCameraMatrixFromEntity(Engine::Scene& scene, entt::entity entity, float fallbackAspect,
		glm::mat4& outViewProj, glm::vec3& outPos, std::string& outName, std::string& outDetails)
	{
		auto& registry = scene.GetRegistry();
		if (!registry.valid(entity)) return false;
		const auto* cam = registry.try_get<Engine::CameraComponent>(entity);
		const auto* world = registry.try_get<Engine::WorldTransformComponent>(entity);
		if (!cam || !world) return false;

		if (const auto cached = cam->GetCameraBuffer())
		{
			outViewProj = cached->viewProjMatrix;
			outPos = cached->cameraPosition;
		}
		else
		{
			const float det = glm::determinant(world->worldMatrix);
			if (!std::isfinite(det) || std::abs(det) < 1e-6f) return false;
			const glm::mat4 view = glm::inverse(world->worldMatrix);
			const float aspect = (std::isfinite(cam->AspectRatio) && cam->AspectRatio > 0.0f) ? cam->AspectRatio : fallbackAspect;
			const float nearP = std::max(0.05f, cam->NearPlane);
			const float farP = std::max(nearP + 1.0f, cam->FarPlane);
			glm::mat4 proj(1.0f);
			if (cam->CameraType == Engine::ECameraType::Perspective)
				proj = glm::perspectiveLH_ZO(glm::radians(std::clamp(cam->FOV, 5.0f, 170.0f)), aspect, nearP, farP);
			else
			{
				const float hh = std::max(0.1f, cam->OrthographicSize * 0.5f);
				const float hw = hh * aspect;
				proj = glm::orthoLH_ZO(-hw, hw, -hh, hh, nearP, farP);
			}
			outViewProj = proj * view;
			outPos = glm::vec3(world->worldMatrix[3]);
		}

		if (const auto* name = registry.try_get<Engine::NameComponent>(entity))
			outName = Engine::Unicode::WideToUtf8(name->name);
		else
			outName = "Camera";

		char buf[96];
		if (cam->CameraType == Engine::ECameraType::Perspective)
			std::snprintf(buf, sizeof(buf), "Persp FOV %.0f", cam->FOV);
		else
			std::snprintf(buf, sizeof(buf), "Ortho %.1f", cam->OrthographicSize);
		outDetails = buf;
		return true;
	}

	ImU32 OverdrawHeatColor(int overlapCount)
	{
		if (overlapCount <= 0) return IM_COL32(0, 0, 0, 0);
		if (overlapCount == 1) return IM_COL32(40, 110, 230, 85);
		if (overlapCount == 2) return IM_COL32(45, 200, 165, 105);
		if (overlapCount == 3) return IM_COL32(120, 220, 75, 120);
		if (overlapCount <= 5) return IM_COL32(245, 195, 50, 140);
		return IM_COL32(235, 65, 55, 165);
	}

	const char* ViewportPaneLabelKey(int paneIndex)
	{
		switch (paneIndex)
		{
		case 1: return "Viewport.PaneTop";
		case 2: return "Viewport.PaneFront";
		case 3: return "Viewport.PaneSide";
		default: return "Viewport.PanePerspective";
		}
	}

	glm::mat4 BuildOrthoPaneViewProj(int paneIndex, const glm::vec3& pivot, float orthoSize, float aspect)
	{
		const float halfH = std::max(1.0f, orthoSize * 0.5f);
		const float halfW = halfH * std::max(0.25f, aspect);
		const float dist = std::max(25.0f, orthoSize * 2.5f);
		glm::vec3 eye = pivot;
		glm::vec3 up(0.0f, 1.0f, 0.0f);
		switch (paneIndex)
		{
		case 1: // Top
			eye = pivot + glm::vec3(0.0f, dist, 0.0f);
			up = glm::vec3(0.0f, 0.0f, 1.0f);
			break;
		case 2: // Front
			eye = pivot + glm::vec3(0.0f, 0.0f, -dist);
			break;
		case 3: // Side (Right)
		default:
			eye = pivot + glm::vec3(dist, 0.0f, 0.0f);
			break;
		}
		const glm::mat4 view = glm::lookAtLH(eye, pivot, up);
		const glm::mat4 proj = glm::orthoLH_ZO(-halfW, halfW, -halfH, halfH, 0.1f, dist * 4.0f);
		return proj * view;
	}

	void DrawSceneWireframeIntoPane(ImDrawList* drawList, Engine::Scene* scene, const glm::mat4& viewProj,
		const ImVec2& origin, const ImVec2& size, int paneIndex, const glm::vec3& pivot, float orthoSize)
	{
		if (!drawList || size.x <= 4.0f || size.y <= 4.0f) return;
		const ImVec2 paneMax(origin.x + size.x, origin.y + size.y);
		drawList->PushClipRect(origin, paneMax, true);

		// Draw world grid lines matching the orthographic plane.
		const float step = (orthoSize > 60.0f) ? 10.0f : (orthoSize > 20.0f ? 2.0f : 1.0f);
		const int halfLines = 16;
		const ImU32 gridColor = IM_COL32(255, 255, 255, 28);
		const ImU32 axisColorA = (paneIndex == 1) ? IM_COL32(220, 80, 80, 170) : IM_COL32(80, 200, 100, 170);
		const ImU32 axisColorB = (paneIndex == 3) ? IM_COL32(80, 140, 235, 170) : IM_COL32(220, 80, 80, 170);
		const glm::vec3 snapPivot(std::floor(pivot.x / step) * step, std::floor(pivot.y / step) * step, std::floor(pivot.z / step) * step);

		for (int i = -halfLines; i <= halfLines; ++i)
		{
			const float offset = static_cast<float>(i) * step;
			const float extent = static_cast<float>(halfLines) * step;
			glm::vec3 a0, a1, b0, b1;
			if (paneIndex == 1) // XZ plane (Top)
			{
				a0 = { snapPivot.x - extent, 0.0f, snapPivot.z + offset };
				a1 = { snapPivot.x + extent, 0.0f, snapPivot.z + offset };
				b0 = { snapPivot.x + offset, 0.0f, snapPivot.z - extent };
				b1 = { snapPivot.x + offset, 0.0f, snapPivot.z + extent };
			}
			else if (paneIndex == 2) // XY plane (Front)
			{
				a0 = { snapPivot.x - extent, snapPivot.y + offset, 0.0f };
				a1 = { snapPivot.x + extent, snapPivot.y + offset, 0.0f };
				b0 = { snapPivot.x + offset, snapPivot.y - extent, 0.0f };
				b1 = { snapPivot.x + offset, snapPivot.y + extent, 0.0f };
			}
			else // YZ plane (Side)
			{
				a0 = { 0.0f, snapPivot.y + offset, snapPivot.z - extent };
				a1 = { 0.0f, snapPivot.y + offset, snapPivot.z + extent };
				b0 = { 0.0f, snapPivot.y - extent, snapPivot.z + offset };
				b1 = { 0.0f, snapPivot.y + extent, snapPivot.z + offset };
			}
			ImVec2 sa, sb;
			if (Editor::WorldToViewportScreen(a0, viewProj, origin, size, sa) &&
				Editor::WorldToViewportScreen(a1, viewProj, origin, size, sb))
				drawList->AddLine(sa, sb, i == 0 ? axisColorA : gridColor, i == 0 ? 1.5f : 1.0f);
			if (Editor::WorldToViewportScreen(b0, viewProj, origin, size, sa) &&
				Editor::WorldToViewportScreen(b1, viewProj, origin, size, sb))
				drawList->AddLine(sa, sb, i == 0 ? axisColorB : gridColor, i == 0 ? 1.5f : 1.0f);
		}

		if (scene)
		{
			auto& registry = scene->GetRegistry();
			const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
			const entt::entity selectedHandle = (selected && selected.GetScene() == scene) ? selected.GetEntityHandle() : entt::null;
			const ImU32 meshColor = IM_COL32(150, 200, 245, 200);
			const ImU32 selColor = IM_COL32(255, 205, 65, 255);

			auto staticView = registry.view<Engine::StaticMeshRendererComponent, Engine::WorldTransformComponent>();
			for (auto entity : staticView)
			{
				const auto& renderer = staticView.get<Engine::StaticMeshRendererComponent>(entity);
				const auto* mesh = renderer.meshHandle.Get();
				if (!mesh) continue;
				const bool isSel = (entity == selectedHandle);
				DrawWireBoxProjected(drawList, mesh->GetMin(), mesh->GetMax(),
					staticView.get<Engine::WorldTransformComponent>(entity).worldMatrix,
					viewProj, origin, size, isSel ? selColor : meshColor, isSel ? 2.0f : 1.0f);
			}

			auto skinnedView = registry.view<Engine::SkinnedMeshRendererComponent, Engine::WorldTransformComponent>();
			for (auto entity : skinnedView)
			{
				const auto& renderer = skinnedView.get<Engine::SkinnedMeshRendererComponent>(entity);
				const auto* mesh = renderer.meshHandle.Get();
				if (!mesh) continue;
				const bool isSel = (entity == selectedHandle);
				DrawWireBoxProjected(drawList, mesh->GetMin(), mesh->GetMax(),
					skinnedView.get<Engine::WorldTransformComponent>(entity).worldMatrix,
					viewProj, origin, size, isSel ? selColor : IM_COL32(180, 235, 160, 200), isSel ? 2.0f : 1.0f);
			}
		}

		drawList->PopClipRect();
	}
}

void SceneViewportPanel::CycleLayoutMode()
{
	const int next = (static_cast<int>(m_LayoutMode) + 1) % 4;
	m_LayoutMode = static_cast<EViewportLayoutMode>(next);
}

void SceneViewportPanel::SetVisualizationMode(EViewportVisualizationMode mode)
{
	m_VisualizationMode = mode;
	switch (mode)
	{
	case EViewportVisualizationMode::Lit:
	case EViewportVisualizationMode::Wireframe:
	case EViewportVisualizationMode::Overdraw:
		m_ShowFinalComposed = true;
		m_ChannelFilter.SetChannelView(EViewportChannelView::RGBA);
		m_Grid.Show();
		break;
	case EViewportVisualizationMode::Unlit:
	case EViewportVisualizationMode::Albedo:
		m_SelectedRTName = m_Pipeline.GetDiffuseRTName();
		m_ShowFinalComposed = false;
		m_ChannelFilter.SetChannelView(EViewportChannelView::RGB);
		break;
	case EViewportVisualizationMode::Normal:
		m_SelectedRTName = m_Pipeline.GetNormalRTName();
		m_ShowFinalComposed = false;
		m_ChannelFilter.SetChannelView(EViewportChannelView::RGB);
		break;
	case EViewportVisualizationMode::Roughness:
		m_SelectedRTName = m_Pipeline.GetPBRRTName();
		m_ShowFinalComposed = false;
		m_ChannelFilter.SetChannelView(EViewportChannelView::R);
		break;
	case EViewportVisualizationMode::Metallic:
		m_SelectedRTName = m_Pipeline.GetPBRRTName();
		m_ShowFinalComposed = false;
		m_ChannelFilter.SetChannelView(EViewportChannelView::G);
		break;
	case EViewportVisualizationMode::Depth:
		m_SelectedRTName = m_Pipeline.GetDepthRTName();
		m_ShowFinalComposed = false;
		m_ChannelFilter.SetChannelView(EViewportChannelView::R);
		break;
	case EViewportVisualizationMode::LightingOnly:
		m_SelectedRTName = m_Pipeline.GetLightingColorRTName();
		m_ShowFinalComposed = false;
		m_ChannelFilter.SetChannelView(EViewportChannelView::RGB);
		break;
	}
}

void SceneViewportPanel::DrawLayoutMenu()
{
	if (!ImGui::BeginMenu(LOCAL_CSTR("Viewport.LayoutMenu"))) return;
	if (ImGui::MenuItem(LOCAL_LABEL("Viewport.LayoutSingle").c_str(), nullptr, m_LayoutMode == EViewportLayoutMode::Single))
		m_LayoutMode = EViewportLayoutMode::Single;
	if (ImGui::MenuItem(LOCAL_LABEL("Viewport.LayoutSplit2H").c_str(), nullptr, m_LayoutMode == EViewportLayoutMode::Split2Horizontal))
		m_LayoutMode = EViewportLayoutMode::Split2Horizontal;
	if (ImGui::MenuItem(LOCAL_LABEL("Viewport.LayoutSplit2V").c_str(), nullptr, m_LayoutMode == EViewportLayoutMode::Split2Vertical))
		m_LayoutMode = EViewportLayoutMode::Split2Vertical;
	if (ImGui::MenuItem(LOCAL_LABEL("Viewport.LayoutSplit4").c_str(), nullptr, m_LayoutMode == EViewportLayoutMode::Split4Quad))
		m_LayoutMode = EViewportLayoutMode::Split4Quad;
	ImGui::EndMenu();
}

void SceneViewportPanel::DrawVisualizationCombo()
{
	static constexpr const char* kVisKeys[] = {
		"Viewport.VisLit",
		"Viewport.VisUnlit",
		"Viewport.VisWireframe",
		"Viewport.VisAlbedo",
		"Viewport.VisNormal",
		"Viewport.VisRoughness",
		"Viewport.VisMetallic",
		"Viewport.VisDepth",
		"Viewport.VisOverdraw",
		"Viewport.VisLightingOnly",
	};
	const int idx = std::clamp(static_cast<int>(m_VisualizationMode), 0, static_cast<int>(IM_ARRAYSIZE(kVisKeys)) - 1);
	ImGui::SetNextItemWidth(116.0f);
	if (ImGui::BeginCombo("##ViewportVisMode", LOCAL_CSTR(kVisKeys[idx])))
	{
		for (int i = 0; i < IM_ARRAYSIZE(kVisKeys); ++i)
		{
			const auto mode = static_cast<EViewportVisualizationMode>(i);
			const bool selected = (m_VisualizationMode == mode);
			if (ImGui::Selectable(LOCAL_CSTR(kVisKeys[i]), selected))
				SetVisualizationMode(mode);
			if (selected) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}
}

void SceneViewportPanel::DrawVisualizationOverlay()
{
	if (m_VisualizationMode != EViewportVisualizationMode::Wireframe &&
		m_VisualizationMode != EViewportVisualizationMode::Overdraw)
		return;

	const auto cameraBuffer = GetActiveCameraBuffer();
	Scene* scene = SceneManager::Get().GetCurrentScene();
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	if (!cameraBuffer || !scene || !drawList || m_ImageSize.x <= 4.0f || m_ImageSize.y <= 4.0f) return;

	auto& registry = scene->GetRegistry();
	drawList->PushClipRect(m_ImageScreenPos,
		ImVec2(m_ImageScreenPos.x + m_ImageSize.x, m_ImageScreenPos.y + m_ImageSize.y), true);

	if (m_VisualizationMode == EViewportVisualizationMode::Wireframe)
	{
		const ImU32 wireColor = IM_COL32(115, 225, 255, 210);
		auto staticView = registry.view<Engine::StaticMeshRendererComponent, Engine::WorldTransformComponent>();
		for (auto entity : staticView)
		{
			const auto* mesh = staticView.get<Engine::StaticMeshRendererComponent>(entity).meshHandle.Get();
			if (!mesh) continue;
			DrawWireBoxProjected(drawList, mesh->GetMin(), mesh->GetMax(),
				staticView.get<Engine::WorldTransformComponent>(entity).worldMatrix,
				cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, wireColor, 1.0f);
		}
	}
	else if (m_VisualizationMode == EViewportVisualizationMode::Overdraw)
	{
		constexpr int kGridX = 32;
		constexpr int kGridY = 18;
		std::array<int, kGridX * kGridY> heat{};
		const auto stampBox = [&](const glm::vec3& localMin, const glm::vec3& localMax, const glm::mat4& model)
		{
			float minX = m_ImageScreenPos.x + m_ImageSize.x;
			float minY = m_ImageScreenPos.y + m_ImageSize.y;
			float maxX = m_ImageScreenPos.x;
			float maxY = m_ImageScreenPos.y;
			bool anyVisible = false;
			for (int corner = 0; corner < 8; ++corner)
			{
				const glm::vec3 p(
					(corner & 1) ? localMax.x : localMin.x,
					(corner & 2) ? localMax.y : localMin.y,
					(corner & 4) ? localMax.z : localMin.z);
				ImVec2 sp;
				if (WorldToViewportScreen(glm::vec3(model * glm::vec4(p, 1.0f)),
					cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, sp))
				{
					anyVisible = true;
					minX = std::min(minX, sp.x);
					minY = std::min(minY, sp.y);
					maxX = std::max(maxX, sp.x);
					maxY = std::max(maxY, sp.y);
				}
			}
			if (!anyVisible) return;
			const int x0 = std::clamp(static_cast<int>(((minX - m_ImageScreenPos.x) / m_ImageSize.x) * kGridX), 0, kGridX - 1);
			const int x1 = std::clamp(static_cast<int>(((maxX - m_ImageScreenPos.x) / m_ImageSize.x) * kGridX), 0, kGridX - 1);
			const int y0 = std::clamp(static_cast<int>(((minY - m_ImageScreenPos.y) / m_ImageSize.y) * kGridY), 0, kGridY - 1);
			const int y1 = std::clamp(static_cast<int>(((maxY - m_ImageScreenPos.y) / m_ImageSize.y) * kGridY), 0, kGridY - 1);
			for (int y = y0; y <= y1; ++y)
				for (int x = x0; x <= x1; ++x)
					heat[y * kGridX + x] += 1;
		};

		auto staticView = registry.view<Engine::StaticMeshRendererComponent, Engine::WorldTransformComponent>();
		for (auto entity : staticView)
		{
			const auto* mesh = staticView.get<Engine::StaticMeshRendererComponent>(entity).meshHandle.Get();
			if (mesh) stampBox(mesh->GetMin(), mesh->GetMax(), staticView.get<Engine::WorldTransformComponent>(entity).worldMatrix);
		}

		const float tileW = m_ImageSize.x / static_cast<float>(kGridX);
		const float tileH = m_ImageSize.y / static_cast<float>(kGridY);
		for (int y = 0; y < kGridY; ++y)
		{
			for (int x = 0; x < kGridX; ++x)
			{
				const int c = heat[y * kGridX + x];
				if (c <= 0) continue;
				const ImVec2 p0(m_ImageScreenPos.x + x * tileW, m_ImageScreenPos.y + y * tileH);
				drawList->AddRectFilled(p0, ImVec2(p0.x + tileW, p0.y + tileH), OverdrawHeatColor(c));
			}
		}
	}

	drawList->PopClipRect();
}

void SceneViewportPanel::DrawCameraPiPOverlay()
{
	if (!m_CameraPiPEnabled) return;
	Scene* scene = SceneManager::Get().GetCurrentScene();
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	if (!scene || !drawList || m_ImageSize.x < 160.0f || m_ImageSize.y < 120.0f) return;

	auto& registry = scene->GetRegistry();
	entt::entity targetCam = entt::null;
	const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (selected && selected.GetScene() == scene && registry.valid(selected.GetEntityHandle()) &&
		registry.all_of<Engine::CameraComponent>(selected.GetEntityHandle()))
	{
		targetCam = selected.GetEntityHandle();
	}
	else
	{
		auto view = registry.view<Engine::CameraComponent>();
		for (auto entity : view)
		{
			if (view.get<Engine::CameraComponent>(entity).IsMainCamera) { targetCam = entity; break; }
			if (targetCam == entt::null) targetCam = entity;
		}
	}
	if (targetCam == entt::null) return;

	const float pipW = std::clamp(m_ImageSize.x * 0.24f, 180.0f, 320.0f);
	const float pipH = pipW * (9.0f / 16.0f);
	const float pad = 12.0f;
	const ImVec2 pipMin(m_ImageScreenPos.x + m_ImageSize.x - pipW - pad,
		m_ImageScreenPos.y + m_ImageSize.y - pipH - pad);
	const ImVec2 pipMax(pipMin.x + pipW, pipMin.y + pipH);
	const float headerH = 22.0f;

	glm::mat4 viewProj(1.0f);
	glm::vec3 camPos(0.0f);
	std::string camName;
	std::string camDetails;
	if (!BuildCameraMatrixFromEntity(*scene, targetCam, pipW / pipH, viewProj, camPos, camName, camDetails))
		return;

	drawList->AddRectFilled(pipMin, pipMax, IM_COL32(18, 22, 28, 232), EditorDesignTokens::Rounding::Frame);
	drawList->AddRectFilled(pipMin, ImVec2(pipMax.x, pipMin.y + headerH),
		ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::TitleBgActive), EditorDesignTokens::Rounding::Frame);
	drawList->AddRect(pipMin, pipMax,
		ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::Accent), EditorDesignTokens::Rounding::Frame, 0, 1.5f);

	const std::string title = std::string(ICON_FA_VIDEO " ") + camName + " (" + camDetails + ")";
	drawList->PushClipRect(pipMin, ImVec2(pipMax.x, pipMin.y + headerH), true);
	drawList->AddText(ImVec2(pipMin.x + 6.0f, pipMin.y + 3.0f), IM_COL32(235, 242, 250, 255), title.c_str());
	drawList->PopClipRect();

	const ImVec2 viewOrigin(pipMin.x + 2.0f, pipMin.y + headerH + 1.0f);
	const ImVec2 viewSize(pipW - 4.0f, pipH - headerH - 3.0f);
	DrawSceneWireframeIntoPane(drawList, scene, viewProj, viewOrigin, viewSize, 1, camPos, 24.0f);
}

void SceneViewportPanel::DrawOrthoWireframePane(int paneIndex, const ImVec2& paneMin, const ImVec2& paneMax)
{
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	if (!drawList) return;

	const ImVec2 paneSize(paneMax.x - paneMin.x, paneMax.y - paneMin.y);
	if (paneSize.x < 16.0f || paneSize.y < 16.0f) return;

	const bool isActive = (m_ActivePaneIndex == paneIndex);
	drawList->AddRectFilled(paneMin, paneMax, ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::WindowBg));

	const glm::vec3 pivot = m_CameraController ? m_CameraController->GetPivotPoint() : glm::vec3(0.0f);
	const glm::mat4 viewProj = BuildOrthoPaneViewProj(paneIndex, pivot, m_SplitOrthoSize, paneSize.x / paneSize.y);
	DrawSceneWireframeIntoPane(drawList, SceneManager::Get().GetCurrentScene(), viewProj, paneMin, paneSize,
		paneIndex, pivot, m_SplitOrthoSize);

	auto& input = Engine::InputManager::Get();
	const Engine::vec2 mouse = input.GetScreenMousePosition();
	const bool hovered = mouse.x >= paneMin.x && mouse.x <= paneMax.x && mouse.y >= paneMin.y && mouse.y <= paneMax.y;
	if (hovered)
	{
		const float wheel = input.GetMouseScrollDeltaY();
		if (std::abs(wheel) > 0.001f)
			m_SplitOrthoSize = std::clamp(m_SplitOrthoSize * (wheel > 0.0f ? 0.88f : 1.12f), 2.0f, 500.0f);
		if (input.IsMouseButtonDown(Engine::EMouseButton::Left))
			m_ActivePaneIndex = paneIndex;
	}

	const ImU32 borderCol = ImGui::ColorConvertFloat4ToU32(
		isActive ? EditorDesignTokens::Colors::Accent : EditorDesignTokens::Colors::Border);
	drawList->AddRect(paneMin, paneMax, borderCol, 0.0f, 0, isActive ? 2.0f : 1.0f);

	const char* label = LOCAL_CSTR(ViewportPaneLabelKey(paneIndex));
	const ImVec2 badgeSize = ImGui::CalcTextSize(label);
	drawList->AddRectFilled(ImVec2(paneMin.x + 6.0f, paneMin.y + 6.0f),
		ImVec2(paneMin.x + 14.0f + badgeSize.x, paneMin.y + 10.0f + badgeSize.y), IM_COL32(0, 0, 0, 175), 3.0f);
	drawList->AddText(ImVec2(paneMin.x + 10.0f, paneMin.y + 8.0f), IM_COL32(235, 240, 248, 255), label);
}

void SceneViewportPanel::DrawSplitSecondaryPanes(const ImVec2& origin, const ImVec2& totalSize)
{
	if (m_LayoutMode == EViewportLayoutMode::Single) return;

	const float halfW = totalSize.x * 0.5f;
	const float halfH = totalSize.y * 0.5f;
	const ImVec2 end(origin.x + totalSize.x, origin.y + totalSize.y);

	switch (m_LayoutMode)
	{
	case EViewportLayoutMode::Split2Horizontal:
		DrawOrthoWireframePane(1, ImVec2(origin.x, origin.y + halfH), end);
		break;
	case EViewportLayoutMode::Split2Vertical:
		DrawOrthoWireframePane(1, ImVec2(origin.x + halfW, origin.y), end);
		break;
	case EViewportLayoutMode::Split4Quad:
		DrawOrthoWireframePane(1, ImVec2(origin.x + halfW, origin.y), ImVec2(end.x, origin.y + halfH));
		DrawOrthoWireframePane(2, ImVec2(origin.x, origin.y + halfH), ImVec2(origin.x + halfW, end.y));
		DrawOrthoWireframePane(3, ImVec2(origin.x + halfW, origin.y + halfH), end);
		break;
	default:
		break;
	}
}
