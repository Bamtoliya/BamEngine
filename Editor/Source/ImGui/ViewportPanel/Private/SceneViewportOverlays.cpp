#include "SceneViewportPanel.h"
#include "SceneViewportCoordinates.h"
#include "ViewportImage.h"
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
#include "RenderTargetManager.h"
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

	void CopyCameraEnvironment(CameraBuffer& dst, const CameraBuffer& src)
	{
		dst.foliageWind = src.foliageWind;
		dst.surfaceWetness = src.surfaceWetness;
		dst.rainWetnessCount = src.rainWetnessCount;
		dst.rainWetnessPatches = src.rainWetnessPatches;
		dst.groundWetnessCenterAndWidth = src.groundWetnessCenterAndWidth;
		dst.groundWetnessTextureIndex = src.groundWetnessTextureIndex;
		dst.weatherParams = src.weatherParams;
		dst.weatherMapParams = src.weatherMapParams;
		dst.weatherOcclusionBounds = src.weatherOcclusionBounds;
		dst.weatherOcclusionTextureIndex = src.weatherOcclusionTextureIndex;
		dst.globalMaterialParams = src.globalMaterialParams;
		dst.worldStampBounds = src.worldStampBounds;
		dst.worldStampTextureIndex = src.worldStampTextureIndex;
	}

	entt::entity ResolvePiPCameraEntity(Engine::Scene& scene)
	{
		auto& registry = scene.GetRegistry();
		const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
		if (selected && selected.GetScene() == &scene && registry.valid(selected.GetEntityHandle()) &&
			registry.all_of<Engine::CameraComponent>(selected.GetEntityHandle()))
		{
			return selected.GetEntityHandle();
		}
		entt::entity fallback = entt::null;
		auto view = registry.view<Engine::CameraComponent>();
		for (auto entity : view)
		{
			if (view.get<Engine::CameraComponent>(entity).IsMainCamera) return entity;
			if (fallback == entt::null) fallback = entity;
		}
		return fallback;
	}

	bool BuildCameraBufferFromEntity(Engine::Scene& scene, entt::entity entity, float fallbackAspect,
		const CameraBuffer& envSource, CameraBuffer& outBuffer, std::string& outName, std::string& outDetails)
	{
		auto& registry = scene.GetRegistry();
		if (!registry.valid(entity)) return false;
		const auto* cam = registry.try_get<Engine::CameraComponent>(entity);
		const auto* world = registry.try_get<Engine::WorldTransformComponent>(entity);
		if (!cam || !world) return false;

		if (const auto cached = cam->GetCameraBuffer())
		{
			outBuffer = *cached;
			outBuffer.time = envSource.time;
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
			outBuffer = CameraBuffer::FromMatrices(view, proj, glm::vec3(world->worldMatrix[3]), envSource.time);
		}
		CopyCameraEnvironment(outBuffer, envSource);

		if (const auto* name = registry.try_get<Engine::NameComponent>(entity))
			outName = Engine::Unicode::WideToUtf8(name->name);
		else
			outName = "Camera";

		char buf[64];
		if (cam->CameraType == Engine::ECameraType::Perspective)
			std::snprintf(buf, sizeof(buf), "FOV %.0f", cam->FOV);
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

	const char* SplitPaneViewLabelKey(Editor::ESplitPaneViewType viewType)
	{
		switch (viewType)
		{
		case Editor::ESplitPaneViewType::Top: return "Viewport.PaneTop";
		case Editor::ESplitPaneViewType::Front: return "Viewport.PaneFront";
		case Editor::ESplitPaneViewType::Side: return "Viewport.PaneSide";
		case Editor::ESplitPaneViewType::Back: return "Viewport.PaneBack";
		case Editor::ESplitPaneViewType::Left: return "Viewport.PaneLeft";
		case Editor::ESplitPaneViewType::Bottom: return "Viewport.PaneBottom";
		case Editor::ESplitPaneViewType::Perspective: return "Viewport.PanePerspective";
		case Editor::ESplitPaneViewType::SceneCamera: return "Viewport.PaneSceneCamera";
		default: return "Viewport.PaneTop";
		}
	}

	CameraBuffer BuildSplitPaneCameraBuffer(Editor::ESplitPaneViewType viewType, Engine::Scene* scene,
		entt::entity cameraEntity, const glm::vec3& pivot, float orthoSize, float aspect,
		const CameraBuffer& primaryCamera)
	{
		if (viewType == Editor::ESplitPaneViewType::SceneCamera && scene)
		{
			entt::entity target = cameraEntity;
			if (target == entt::null || !scene->GetRegistry().valid(target) ||
				!scene->GetRegistry().all_of<Engine::CameraComponent>(target))
			{
				target = ResolvePiPCameraEntity(*scene);
			}
			CameraBuffer camBuf{};
			std::string unusedName, unusedDetails;
			if (target != entt::null && BuildCameraBufferFromEntity(*scene, target, aspect, primaryCamera, camBuf, unusedName, unusedDetails))
				return camBuf;
		}

		const float safeAspect = std::max(0.25f, aspect);
		const float dist = std::max(25.0f, orthoSize * 2.5f);
		if (viewType == Editor::ESplitPaneViewType::Perspective)
		{
			const glm::vec3 eye = pivot + glm::vec3(dist * 0.6f, dist * 0.45f, -dist * 0.7f);
			const glm::mat4 view = glm::lookAtLH(eye, pivot, glm::vec3(0.0f, 1.0f, 0.0f));
			const glm::mat4 proj = glm::perspectiveLH_ZO(glm::radians(55.0f), safeAspect, 0.1f, std::max(500.0f, dist * 10.0f));
			CameraBuffer camBuf = CameraBuffer::FromMatrices(view, proj, eye, primaryCamera.time);
			CopyCameraEnvironment(camBuf, primaryCamera);
			return camBuf;
		}

		const float halfH = std::max(1.0f, orthoSize * 0.5f);
		const float halfW = halfH * safeAspect;
		glm::vec3 eye = pivot;
		glm::vec3 up(0.0f, 1.0f, 0.0f);
		switch (viewType)
		{
		case Editor::ESplitPaneViewType::Top:
			eye = pivot + glm::vec3(0.0f, dist, 0.0f);
			up = glm::vec3(0.0f, 0.0f, 1.0f);
			break;
		case Editor::ESplitPaneViewType::Bottom:
			eye = pivot + glm::vec3(0.0f, -dist, 0.0f);
			up = glm::vec3(0.0f, 0.0f, -1.0f);
			break;
		case Editor::ESplitPaneViewType::Front:
			eye = pivot + glm::vec3(0.0f, 0.0f, -dist);
			break;
		case Editor::ESplitPaneViewType::Back:
			eye = pivot + glm::vec3(0.0f, 0.0f, dist);
			break;
		case Editor::ESplitPaneViewType::Left:
			eye = pivot + glm::vec3(-dist, 0.0f, 0.0f);
			break;
		case Editor::ESplitPaneViewType::Side:
		default:
			eye = pivot + glm::vec3(dist, 0.0f, 0.0f);
			break;
		}
		const glm::mat4 view = glm::lookAtLH(eye, pivot, up);
		const glm::mat4 proj = glm::orthoLH_ZO(-halfW, halfW, -halfH, halfH, 0.1f, dist * 4.0f);
		CameraBuffer camBuf = CameraBuffer::FromMatrices(view, proj, eye, primaryCamera.time);
		CopyCameraEnvironment(camBuf, primaryCamera);
		return camBuf;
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
	m_RTGridMode = ERenderTargetGridMode::Off;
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

void SceneViewportPanel::SubmitSecondaryViewports(Engine::Scene* activeScene, const CameraBuffer& primaryCamera)
{
	if (!activeScene) return;

	// 1. 카메라 PiP 오버레이: 실제 Deferred 파이프라인 제출
	if (m_CameraPiPEnabled)
	{
		const entt::entity targetCam = ResolvePiPCameraEntity(*activeScene);
		if (targetCam != entt::null)
		{
			const uint32 pipW = std::clamp(m_CameraPiPWidth > 0 ? m_CameraPiPWidth : 480u, 256u, 640u);
			const uint32 pipH = std::clamp(m_CameraPiPHeight > 0 ? m_CameraPiPHeight : 270u, 144u, 360u);
			if (!m_CameraPiPPipeline)
			{
				m_CameraPiPPipeline = std::make_unique<ViewportDeferredPipeline>();
				if (!m_CameraPiPPipeline->Initialize(m_Name + L"_PiP", pipW, pipH))
					m_CameraPiPPipeline.reset();
			}
			else if (m_CameraPiPPipeline->GetWidth() != pipW || m_CameraPiPPipeline->GetHeight() != pipH)
			{
				m_CameraPiPPipeline->Resize(pipW, pipH);
			}

			if (m_CameraPiPPipeline)
			{
				CameraBuffer pipCam{};
				std::string unusedName, unusedDetails;
				const float aspect = static_cast<float>(pipW) / static_cast<float>(std::max(1u, pipH));
				if (BuildCameraBufferFromEntity(*activeScene, targetCam, aspect, primaryCamera, pipCam, unusedName, unusedDetails))
					m_CameraPiPPipeline->Submit(pipCam, activeScene);
			}
		}
	}

	// 2. 분할 레이아웃 보조 뷰포트: 활성화된 각 분할 창마다 실제 Deferred 파이프라인 제출
	if (m_LayoutMode == EViewportLayoutMode::Single) return;
	const int activeSecondaryCount = (m_LayoutMode == EViewportLayoutMode::Split4Quad) ? 3 : 1;
	const glm::vec3 pivot = m_CameraController ? m_CameraController->GetPivotPoint() : glm::vec3(0.0f);

	for (int i = 0; i < activeSecondaryCount; ++i)
	{
		auto& pane = m_SplitPanes[i];
		const uint32 targetW = std::clamp(pane.Width > 0 ? pane.Width : 512u, 256u, 960u);
		const uint32 targetH = std::clamp(pane.Height > 0 ? pane.Height : 384u, 192u, 720u);
		if (!pane.Pipeline)
		{
			pane.Pipeline = std::make_unique<ViewportDeferredPipeline>();
			const std::wstring prefix = m_Name + L"_Split" + std::to_wstring(i + 1);
			if (!pane.Pipeline->Initialize(prefix, targetW, targetH))
				pane.Pipeline.reset();
		}
		else if (pane.Pipeline->GetWidth() != targetW || pane.Pipeline->GetHeight() != targetH)
		{
			pane.Pipeline->Resize(targetW, targetH);
		}

		if (pane.Pipeline)
		{
			const float aspect = static_cast<float>(targetW) / static_cast<float>(std::max(1u, targetH));
			const CameraBuffer paneCam = BuildSplitPaneCameraBuffer(
				pane.ViewType, activeScene, pane.CameraEntity, pivot, pane.OrthoSize, aspect, primaryCamera);
			pane.Pipeline->Submit(paneCam, activeScene);
		}
	}
}

void SceneViewportPanel::DrawCameraPiPOverlay()
{
	if (!m_CameraPiPEnabled) return;
	Scene* scene = SceneManager::Get().GetCurrentScene();
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	if (!scene || !drawList || m_ImageSize.x < 160.0f || m_ImageSize.y < 120.0f) return;

	const entt::entity targetCam = ResolvePiPCameraEntity(*scene);
	if (targetCam == entt::null) return;

	const auto primaryCamOpt = GetActiveCameraBuffer();
	CameraBuffer dummyEnv{};
	CameraBuffer pipCam{};
	std::string camName;
	std::string camDetails;
	if (!BuildCameraBufferFromEntity(*scene, targetCam, 16.0f / 9.0f,
		primaryCamOpt ? *primaryCamOpt : dummyEnv, pipCam, camName, camDetails))
		return;

	// 타이틀바의 카메라 이름과 렌즈 정보가 잘리지 않도록 폭을 넉넉히 확보한다.
	const std::string titleLeft = std::string(ICON_FA_VIDEO " ") + camName;
	const float titleNeededW = ImGui::CalcTextSize(titleLeft.c_str()).x +
		ImGui::CalcTextSize(camDetails.c_str()).x + 28.0f;
	const float maxAllowedW = std::max(220.0f, std::min(m_ImageSize.x * 0.38f, 440.0f));
	const float pipW = std::clamp(std::max(m_ImageSize.x * 0.26f, titleNeededW), 220.0f, maxAllowedW);
	const float headerH = std::max(24.0f, ImGui::GetTextLineHeight() + 8.0f);
	const float viewH = pipW * (9.0f / 16.0f);
	const float pipH = headerH + viewH + 3.0f;
	const float pad = 12.0f;
	const ImVec2 pipMin(m_ImageScreenPos.x + m_ImageSize.x - pipW - pad,
		m_ImageScreenPos.y + m_ImageSize.y - pipH - pad);
	const ImVec2 pipMax(pipMin.x + pipW, pipMin.y + pipH);

	m_CameraPiPWidth = static_cast<uint32>(std::max(256.0f, pipW));
	m_CameraPiPHeight = static_cast<uint32>(std::max(144.0f, viewH));

	drawList->AddRectFilled(pipMin, pipMax, IM_COL32(18, 22, 28, 240), EditorDesignTokens::Rounding::Frame);
	drawList->AddRectFilled(pipMin, ImVec2(pipMax.x, pipMin.y + headerH),
		ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::TitleBgActive), EditorDesignTokens::Rounding::Frame,
		ImDrawFlags_RoundCornersTop);

	const float textY = pipMin.y + (headerH - ImGui::GetTextLineHeight()) * 0.5f;
	const float detailsW = ImGui::CalcTextSize(camDetails.c_str()).x;
	const float detailsX = pipMax.x - detailsW - 8.0f;
	drawList->PushClipRect(pipMin, ImVec2(std::max(pipMin.x + 8.0f, detailsX - 6.0f), pipMin.y + headerH), true);
	drawList->AddText(ImVec2(pipMin.x + 8.0f, textY), IM_COL32(235, 242, 250, 255), titleLeft.c_str());
	drawList->PopClipRect();
	drawList->AddText(ImVec2(detailsX, textY), IM_COL32(170, 188, 210, 255), camDetails.c_str());

	const ImVec2 viewOrigin(pipMin.x + 2.0f, pipMin.y + headerH + 1.0f);
	const ImVec2 viewSize(pipW - 4.0f, viewH);
	const ImVec2 viewMax(viewOrigin.x + viewSize.x, viewOrigin.y + viewSize.y);

	bool renderedDeferred = false;
	if (m_CameraPiPPipeline)
	{
		const auto image = ResolveViewportImage(m_CameraPiPPipeline->GetFinalColorRTName());
		if (image.Status == EViewportImageStatus::Ready)
		{
			drawList->AddImage(image.TextureID, viewOrigin, viewMax);
			renderedDeferred = true;
		}
	}
	if (!renderedDeferred)
		DrawSceneWireframeIntoPane(drawList, scene, pipCam.viewProjMatrix, viewOrigin, viewSize, 1, pipCam.cameraPosition, 24.0f);

	drawList->AddRect(pipMin, pipMax,
		ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::Accent), EditorDesignTokens::Rounding::Frame, 0, 1.5f);
}

void SceneViewportPanel::DrawSplitPane(int paneIndex, const ImVec2& paneMin, const ImVec2& paneMax)
{
	const int slot = paneIndex - 1;
	if (slot < 0 || slot >= static_cast<int>(m_SplitPanes.size())) return;

	const ImVec2 paneSize(paneMax.x - paneMin.x, paneMax.y - paneMin.y);
	if (paneSize.x < 32.0f || paneSize.y < 32.0f) return;

	auto& pane = m_SplitPanes[slot];
	Scene* scene = SceneManager::Get().GetCurrentScene();
	const float headerH = ImGui::GetFrameHeight() + 4.0f;
	const float viewH = std::max(16.0f, paneSize.y - headerH);
	pane.Width = static_cast<uint32>(paneSize.x);
	pane.Height = static_cast<uint32>(viewH);

	ImGui::SetCursorScreenPos(paneMin);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	char childId[32];
	std::snprintf(childId, sizeof(childId), "##SplitViewportPane_%d", paneIndex);
	if (ImGui::BeginChild(childId, paneSize, false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImVec2 wMin = ImGui::GetWindowPos();
		const ImVec2 wMax(wMin.x + paneSize.x, wMin.y + paneSize.y);
		drawList->AddRectFilled(wMin, wMax, ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::WindowBg));
		drawList->AddRectFilled(wMin, ImVec2(wMax.x, wMin.y + headerH),
			ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::TitleBgActive));

		// 타이틀바: 현재 분할 뷰포트의 시점/카메라를 직접 선택할 수 있는 드롭다운
		std::string currentLabel = LOCAL(SplitPaneViewLabelKey(pane.ViewType));
		if (pane.ViewType == ESplitPaneViewType::SceneCamera && scene)
		{
			auto& reg = scene->GetRegistry();
			entt::entity camEnt = pane.CameraEntity;
			if (camEnt == entt::null || !reg.valid(camEnt) || !reg.all_of<Engine::CameraComponent>(camEnt))
				camEnt = ResolvePiPCameraEntity(*scene);
			if (camEnt != entt::null)
			{
				if (const auto* nc = reg.try_get<Engine::NameComponent>(camEnt))
					currentLabel = std::string(ICON_FA_VIDEO " ") + Engine::Unicode::WideToUtf8(nc->name);
				else
					currentLabel = std::string(ICON_FA_VIDEO " Camera");
			}
		}

		ImGui::SetCursorPos(ImVec2(4.0f, 2.0f));
		ImGui::SetNextItemWidth(std::max(120.0f, std::min(paneSize.x - 12.0f, 240.0f)));
		char comboId[32];
		std::snprintf(comboId, sizeof(comboId), "##SplitViewSelect_%d", paneIndex);
		if (ImGui::BeginCombo(comboId, currentLabel.c_str()))
		{
			static constexpr ESplitPaneViewType kPresets[] = {
				ESplitPaneViewType::Top,
				ESplitPaneViewType::Front,
				ESplitPaneViewType::Side,
				ESplitPaneViewType::Back,
				ESplitPaneViewType::Left,
				ESplitPaneViewType::Bottom,
				ESplitPaneViewType::Perspective,
			};
			for (auto preset : kPresets)
			{
				const bool selected = (pane.ViewType == preset);
				if (ImGui::Selectable(LOCAL_CSTR(SplitPaneViewLabelKey(preset)), selected))
				{
					pane.ViewType = preset;
					pane.CameraEntity = entt::null;
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			if (scene)
			{
				auto& reg = scene->GetRegistry();
				auto camView = reg.view<Engine::CameraComponent>();
				bool addedSep = false;
				for (auto camEnt : camView)
				{
					if (!addedSep) { ImGui::Separator(); addedSep = true; }
					std::string camLabel = ICON_FA_VIDEO " ";
					if (const auto* nc = reg.try_get<Engine::NameComponent>(camEnt))
						camLabel += Engine::Unicode::WideToUtf8(nc->name);
					else
						camLabel += "Camera";
					ImGui::PushID(static_cast<int>(entt::to_integral(camEnt)));
					const bool selected = (pane.ViewType == ESplitPaneViewType::SceneCamera && pane.CameraEntity == camEnt);
					if (ImGui::Selectable(camLabel.c_str(), selected))
					{
						pane.ViewType = ESplitPaneViewType::SceneCamera;
						pane.CameraEntity = camEnt;
					}
					if (selected) ImGui::SetItemDefaultFocus();
					ImGui::PopID();
				}
			}
			ImGui::EndCombo();
		}

		// 뷰포트 영역: 실제 Deferred 렌더링 결과 출력
		const ImVec2 viewMin(wMin.x, wMin.y + headerH);
		const ImVec2 viewMax(wMax.x, wMax.y);
		bool renderedDeferred = false;
		if (pane.Pipeline)
		{
			const auto image = ResolveViewportImage(pane.Pipeline->GetFinalColorRTName());
			if (image.Status == EViewportImageStatus::Ready)
			{
				drawList->AddImage(image.TextureID, viewMin, viewMax);
				renderedDeferred = true;
			}
		}
		if (!renderedDeferred)
		{
			const glm::vec3 pivot = m_CameraController ? m_CameraController->GetPivotPoint() : glm::vec3(0.0f);
			CameraBuffer dummyEnv{};
			const CameraBuffer fallbackCam = BuildSplitPaneCameraBuffer(
				pane.ViewType, scene, pane.CameraEntity, pivot, pane.OrthoSize,
				paneSize.x / std::max(1.0f, viewH), dummyEnv);
			DrawSceneWireframeIntoPane(drawList, scene, fallbackCam.viewProjMatrix, viewMin,
				ImVec2(paneSize.x, viewH), paneIndex, pivot, pane.OrthoSize);
		}

		if (ImGui::IsWindowHovered() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
		{
			const float wheel = Engine::InputManager::Get().GetMouseScrollDeltaY();
			if (std::abs(wheel) > 0.001f)
				pane.OrthoSize = std::clamp(pane.OrthoSize * (wheel > 0.0f ? 0.88f : 1.12f), 2.0f, 500.0f);
			if (Engine::InputManager::Get().IsMouseButtonDown(Engine::EMouseButton::Left))
				m_ActivePaneIndex = paneIndex;
		}

		const bool isActive = (m_ActivePaneIndex == paneIndex);
		const ImU32 borderCol = ImGui::ColorConvertFloat4ToU32(
			isActive ? EditorDesignTokens::Colors::Accent : EditorDesignTokens::Colors::Border);
		drawList->AddRect(wMin, wMax, borderCol, 0.0f, 0, isActive ? 2.0f : 1.0f);
	}
	ImGui::EndChild();
	ImGui::PopStyleVar();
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
		DrawSplitPane(1, ImVec2(origin.x, origin.y + halfH), end);
		break;
	case EViewportLayoutMode::Split2Vertical:
		DrawSplitPane(1, ImVec2(origin.x + halfW, origin.y), end);
		break;
	case EViewportLayoutMode::Split4Quad:
		DrawSplitPane(1, ImVec2(origin.x + halfW, origin.y), ImVec2(end.x, origin.y + halfH));
		DrawSplitPane(2, ImVec2(origin.x, origin.y + halfH), ImVec2(origin.x + halfW, end.y));
		DrawSplitPane(3, ImVec2(origin.x + halfW, origin.y + halfH), end);
		break;
	default:
		break;
	}
}

void SceneViewportPanel::InitializeDefaultRTGridSlots()
{
	m_RTGridSlots[0].clear(); // Final Output
	m_RTGridSlots[1] = m_Pipeline.GetDiffuseRTName();
	m_RTGridSlots[2] = m_Pipeline.GetNormalRTName();
	m_RTGridSlots[3] = m_Pipeline.GetPBRRTName();
	m_RTGridSlots[4] = m_Pipeline.GetEmissionRTName();
	m_RTGridSlots[5] = m_Pipeline.GetPositionRTName();
	m_RTGridSlots[6] = m_Pipeline.GetLightingColorRTName();
	m_RTGridSlots[7] = m_Pipeline.GetDepthRTName();
	m_RTGridSlots[8] = m_Pipeline.GetShadowDepthRTName();
	m_RTGridInitialized = true;
}

void SceneViewportPanel::SetRenderTargetGridMode(ERenderTargetGridMode mode)
{
	m_RTGridMode = mode;
	if (mode != ERenderTargetGridMode::Off)
	{
		if (!m_RTGridInitialized)
			InitializeDefaultRTGridSlots();
		m_ShowFinalComposed = true;
	}
}

void SceneViewportPanel::DrawRenderTargetGrid(const ImVec2& origin, const ImVec2& totalSize)
{
	if (!m_RTGridInitialized)
		InitializeDefaultRTGridSlots();

	const ImVec2 clampedSize(std::max(totalSize.x, 1.0f), std::max(totalSize.y, 1.0f));
	m_PanelWidth = static_cast<uint32>(clampedSize.x);
	m_PanelHeight = static_cast<uint32>(clampedSize.y);
	m_ImageScreenPos = origin;
	m_ImageSize = clampedSize;

	if (!m_RenderTargetsValid)
	{
		ImGui::TextWrapped("%s", LOCAL_CSTR("Viewport.RenderTargetsUnavailable"));
		return;
	}

	const int cols = (m_RTGridMode == ERenderTargetGridMode::Grid3x3) ? 3 : 2;
	const int rows = cols;
	const float cellW = clampedSize.x / static_cast<float>(cols);
	const float cellH = clampedSize.y / static_cast<float>(rows);
	const float headerH = ImGui::GetFrameHeight() + 4.0f;
	const std::wstring prefix = m_Name + L"_";

	auto formatShortLabel = [&](const std::wstring& rtName) -> std::string
	{
		if (rtName.empty())
			return LOCAL("Viewport.FinalOutput");
		std::wstring shortW = rtName;
		if (shortW.rfind(prefix, 0) == 0)
			shortW = shortW.substr(prefix.size());
		return Engine::Unicode::WideToUtf8(shortW);
	};

	auto expandSlotToSingleView = [&](const std::wstring& slotRT)
	{
		m_RTGridMode = ERenderTargetGridMode::Off;
		if (slotRT.empty())
		{
			SetVisualizationMode(EViewportVisualizationMode::Lit);
		}
		else
		{
			m_ShowFinalComposed = false;
			m_SelectedRTName = slotRT;
			m_Grid.Hide();
		}
	};

	for (int row = 0; row < rows; ++row)
	{
		for (int col = 0; col < cols; ++col)
		{
			const int slotIdx = row * cols + col;
			const ImVec2 cellMin(origin.x + static_cast<float>(col) * cellW, origin.y + static_cast<float>(row) * cellH);
			const ImVec2 cellSize(cellW, cellH);

			ImGui::SetCursorScreenPos(cellMin);
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
			char childId[32];
			std::snprintf(childId, sizeof(childId), "##RTGridCell_%d", slotIdx);

			if (ImGui::BeginChild(childId, cellSize, false,
				ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
			{
				const ImVec2 wMin = ImGui::GetWindowPos();
				const ImVec2 wMax(wMin.x + cellSize.x, wMin.y + cellSize.y);
				ImDrawList* dl = ImGui::GetWindowDrawList();

				// 헤더 바
				dl->AddRectFilled(wMin, ImVec2(wMax.x, wMin.y + headerH),
					ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::TitleBgActive));

				const float expandBtnW = ImGui::GetFrameHeight();
				const float comboW = std::max(60.0f, cellSize.x - expandBtnW - 12.0f);
				const std::string slotLabel = formatShortLabel(m_RTGridSlots[slotIdx]);

				ImGui::SetCursorPos(ImVec2(4.0f, 2.0f));
				char popupId[32];
				std::snprintf(popupId, sizeof(popupId), "##RTGridPopup_%d", slotIdx);
				char btnLabel[160];
				std::snprintf(btnLabel, sizeof(btnLabel), "%s##RTGridBtn_%d", slotLabel.c_str(), slotIdx);
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.12f));
				ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 1.0f, 1.0f, 0.2f));
				ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
				if (ImGui::Button(btnLabel, ImVec2(comboW, ImGui::GetFrameHeight())))
					ImGui::OpenPopup(popupId);
				ImGui::PopStyleVar();

				ImGui::SameLine(0.0f, 2.0f);
				char expandId[32];
				std::snprintf(expandId, sizeof(expandId), ICON_FA_EXPAND "##RTGridExp_%d", slotIdx);
				if (ImGui::Button(expandId, ImVec2(expandBtnW, ImGui::GetFrameHeight())))
					expandSlotToSingleView(m_RTGridSlots[slotIdx]);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", LOCAL_CSTR("Viewport.RTGridExpandTooltip"));
				ImGui::PopStyleColor(3);

				if (ImGui::BeginPopup(popupId))
				{
					if (ImGui::MenuItem(LOCAL_LABEL("Viewport.FinalOutput").c_str(), nullptr, m_RTGridSlots[slotIdx].empty()))
						m_RTGridSlots[slotIdx].clear();

					ImGui::Separator();
					for (const auto& ownedRT : m_OwnedRTNames)
					{
						const std::string itemLabel = formatShortLabel(ownedRT);
						if (ImGui::MenuItem(itemLabel.c_str(), nullptr, m_RTGridSlots[slotIdx] == ownedRT))
							m_RTGridSlots[slotIdx] = ownedRT;
					}

					ImGui::Separator();
					const float minMenuWidth = ImGui::GetFontSize() * 18.0f;
					ImGui::SetNextWindowSizeConstraints(ImVec2(minMenuWidth, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
					if (ImGui::BeginMenu(LOCAL_LABEL("Viewport.AllRenderTargets").c_str()))
					{
						EditorUI::DrawSearchBar("RTGridSearch", m_RTGridSearch, sizeof(m_RTGridSearch));
						ImGui::Separator();
						const std::string filter = Engine::ToLowerStr(m_RTGridSearch);
						const auto allNames = Engine::RenderTargetManager::Get().GetAllRenderTargetNames();
						for (const auto& name : allNames)
						{
							const std::string fullLabel = Engine::Unicode::WideToUtf8(name);
							if (!filter.empty() && Engine::ToLowerStr(fullLabel).find(filter) == std::string::npos)
								continue;
							if (ImGui::MenuItem(fullLabel.c_str(), nullptr, m_RTGridSlots[slotIdx] == name))
								m_RTGridSlots[slotIdx] = name;
						}
						ImGui::EndMenu();
					}
					ImGui::EndPopup();
				}

				// 렌더타겟 이미지 영역
				const ImVec2 viewAvail(cellSize.x, std::max(1.0f, cellSize.y - headerH));
				const std::wstring targetRT = m_RTGridSlots[slotIdx].empty()
					? (m_FinalComposedRTName.empty() ? m_DisplayRTName : m_FinalComposedRTName)
					: m_RTGridSlots[slotIdx];
				const auto image = ResolveViewportImage(targetRT);

				dl->AddRectFilled(ImVec2(wMin.x, wMin.y + headerH), wMax, IM_COL32(24, 24, 28, 255));

				if (image.Status == EViewportImageStatus::Ready)
				{
					const float panelRatio = viewAvail.x / viewAvail.y;
					const float imageRatio = image.SourceSize.x / std::max(1.0f, image.SourceSize.y);
					ImVec2 finalSize = viewAvail;
					if (panelRatio > imageRatio)
						finalSize.x = finalSize.y * imageRatio;
					else
						finalSize.y = finalSize.x / imageRatio;

					const float x = (viewAvail.x - finalSize.x) * 0.5f;
					const float y = headerH + (viewAvail.y - finalSize.y) * 0.5f;
					ImGui::SetCursorPos(ImVec2(std::floor(x), std::floor(y)));
					DrawViewportImage(image, finalSize, IM_COL32(36, 36, 40, 255));
					if (ImGui::IsItemHovered() && Engine::InputManager::Get().IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
						expandSlotToSingleView(m_RTGridSlots[slotIdx]);
				}
				else
				{
					const char* msg = (image.Status == EViewportImageStatus::Unsupported)
						? LOCAL_CSTR("Viewport.RenderTargetPreviewUnsupported")
						: LOCAL_CSTR("Viewport.RTGridUnavailable");
					const ImVec2 textSize = ImGui::CalcTextSize(msg);
					ImGui::SetCursorPos(ImVec2(
						std::max(6.0f, (viewAvail.x - textSize.x) * 0.5f),
						headerH + std::max(6.0f, (viewAvail.y - textSize.y) * 0.5f)));
					ImGui::TextDisabled("%s", msg);
				}

				const bool cellHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
				const ImU32 borderCol = ImGui::ColorConvertFloat4ToU32(
					cellHovered ? EditorDesignTokens::Colors::Accent : EditorDesignTokens::Colors::Border);
				dl->AddRect(wMin, wMax, borderCol, 0.0f, 0, cellHovered ? 1.5f : 1.0f);
			}
			ImGui::EndChild();
			ImGui::PopStyleVar();
		}
	}
}
