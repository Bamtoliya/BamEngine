#pragma once

#include "SceneViewportPanel.h"
#include "UpscalerFactory.h"
#include "EntityFactory.h"
#include "ComponentEnable.h"
#include "EditorUI.h"
#include "ShortcutManager.h"
#include "EditorCameraController.h"
#include "Application.h"
#include "RenderTargetManager.h"
#include "SelectionManager.h"
#include "EditorSettingsService.h"
#include "InputManager.h"
#include "ImViewGuizmoCompat.h"
#include "SceneManager.h"

#include "Entity.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "RenderComponents.h"
#include "Camera2DRoomComponent.h"
#include "DecalProjection.h"
#include "ProbeGrid.h"
#include "Light.h"
#include "TimeManager.h"
#include "SkyAtmosphereComponent.h"
#include "VolumetricCloudComponent.h"
#include "TransformSystem.h"
#include "TransformPropertyEditor.h"
#include "PickingManager.h"
#include "PIEManager.h"
#include "DebugDraw.h"

#include <glm/gtc/type_ptr.hpp>

#include "TerrainEditor.h"
#include "TerrainComponent.h"
#include "TerrainUtility.h"
#include "WaterQuery.h"
#include "LandscapeComponent.h"
#include "HierarchyComponent.h"
#include "Collision.h"
#include <algorithm>
#include "SceneEditHistory.h"
#include "EditorSettings.h"
#include "PostProcessComponent.h"
#include "NotificationManager.h"
#include "NavGrid.h"
#include "NavMesh.h"
#include "NavigationSystem.h"
#include <archive/JsonArchive.h>
#include "PrefabModeManager.h"
#include "Model.h"
#include "ResourceManager.h"
#include "TilePalettePanel.h"
#include "SplineCurve.h"
#include "ImGuiManager.h"
#include "ContentBrowserDragPayload.h"
#include "HierarchyPanel.h"
#include "EntityClipboard.h"
#include "RaytracedShadowModeUI.h"
#include "AmbientOcclusionModeUI.h"
#include "AntiAliasingModeUI.h"
#include "RHI.h"
#include "FileDialogs.h"
#include "IBLManager.h"
#include "PlatformPath.h"
#include <chrono>
#include <filesystem>

#pragma region Helper
struct LightingPassData
{
	LightShadowData Shadow{};
	VolumetricCloudData Cloud{};
	vec3 SunDirection{ 0.0f, 1.0f, 0.0f };
	f32 PlanetRadius = 6360000.0f;
	uint32 HasIBLMaps = 0u;
	f32 IBLIntensity = 1.0f;
	uint32 UseTiledCulling = 1u;
	f32 ShadowAmbientFloor = 0.15f;
	vec3 SkyZenithColor{ 0.18f, 0.42f, 0.85f };
	f32 SkyIntensity = 1.0f;
};
static_assert(sizeof(LightingPassData) == 512);
static_assert(offsetof(LightingPassData, Shadow) == 0);
static_assert(offsetof(LightingPassData, Cloud) == 336);
static_assert(offsetof(LightingPassData, SunDirection) == 464);
static_assert(offsetof(LightingPassData, PlanetRadius) == 476);

static bool WorldToViewportScreen(const vec3& worldPos, const mat4& viewProj,
	const ImVec2& imageScreenPos, const ImVec2& imageSize, ImVec2& outScreenPos)
{
	if (!std::isfinite(imageSize.x) || !std::isfinite(imageSize.y) ||
		imageSize.x <= 0.0f || imageSize.y <= 0.0f)
		return false;

	const vec4 clip = viewProj * vec4(worldPos, 1.0f);
	if (!std::isfinite(clip.x) || !std::isfinite(clip.y) ||
		!std::isfinite(clip.z) || !std::isfinite(clip.w) || clip.w <= 0.000001f)
		return false;

	const vec3 ndc = vec3(clip) / clip.w;
	if (ndc.z < 0.0f || ndc.z > 1.0f ||
		ndc.x < -1.0f || ndc.x > 1.0f || ndc.y < -1.0f || ndc.y > 1.0f)
		return false;

	const ImVec2 candidate(
		imageScreenPos.x + (ndc.x * 0.5f + 0.5f) * imageSize.x,
		imageScreenPos.y + (0.5f - ndc.y * 0.5f) * imageSize.y);

	if (!std::isfinite(candidate.x) || !std::isfinite(candidate.y))
		return false;

	outScreenPos = candidate;
	return true;
}

static bool UnprojectFrustumCorner(
	const mat4& invViewProj,
	const vec3& ndcPos,
	vec3& outWorldPos)
{
	vec4 worldPos = invViewProj * vec4(ndcPos, 1.0f);
	if (glm::abs(worldPos.w) < 0.000001f)
		return false;

	outWorldPos = vec3(worldPos) / worldPos.w;
	return true;
}

static void DrawViewportLineIfVisible(
	ImDrawList* drawList,
	const vec3& worldStart,
	const vec3& worldEnd,
	const mat4& viewProj,
	const ImVec2& imageScreenPos,
	const ImVec2& imageSize,
	ImU32 color,
	float thickness)
{
	ImVec2 screenStart;
	ImVec2 screenEnd;

	if (!WorldToViewportScreen(worldStart, viewProj, imageScreenPos, imageSize, screenStart))
		return;
	if (!WorldToViewportScreen(worldEnd, viewProj, imageScreenPos, imageSize, screenEnd))
		return;

	drawList->AddLine(screenStart, screenEnd, color, thickness);
}

static bool IsSceneOverlayVisible(const Engine::FlagComponent& flag)
{
	return flag.IsActiveInHierarchy() && flag.IsVisibleInHierarchy() &&
		!HasFlag(flag.effectiveFlags, Engine::EEntityFlag::Dead);
}

static bool TryTransformLocalPoint(const glm::dmat4& matrix, const vec3& position, vec3& result)
{
	const glm::dvec4 transformed = matrix * glm::dvec4(position, 1.0);
	const double limit = static_cast<double>((std::numeric_limits<float>::max)());

	if (!std::isfinite(transformed.x) || !std::isfinite(transformed.y) || !std::isfinite(transformed.z) ||
		std::abs(transformed.x) > limit || std::abs(transformed.y) > limit || std::abs(transformed.z) > limit)
		return false;

	result = vec3(transformed);
	return true;
}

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
#pragma endregion

#pragma region Contructor&Destructor
EResult SceneViewportPanel::OnInitialize(void* arg)
{
	CAST_DESC
	const EResult result = CameraViewportPanel::OnInitialize(static_cast<CameraViewportPanelDesc*>(desc));
	if (result != EResult::Success)
		return result;

	m_RenderWidth = desc->RenderTargetWidth;
	m_RenderHeight = desc->RenderTargetHeight;
#pragma region Prepare RenderPass And Pipelines
	m_Pipeline.Initialize(m_Name, m_RenderWidth, m_RenderHeight, true);
	m_PostProcessChain.Initialize(m_Name);
	PrepareRenderTargetsAndPasses(m_RenderWidth, m_RenderHeight);
#pragma endregion
	m_Grid.Initialize(m_Name);
	m_DebugRenderer.Initialize(m_Name);
	if (!m_PostProcessChain.GetPipeline().SaveToString(m_DefaultPostProcessSettings))
		EDITOR_LOG_ERROR("Default post-process settings could not be captured: {}", Engine::Unicode::WideToUtf8(m_Name));
	m_SelectedRTName = m_LightingColorName;
	return EResult::Success;
}
void SceneViewportPanel::PrepareRenderTargetsAndPasses(uint32 width, uint32 height)
{
	wstring prefix = m_Name + L"_";
	auto& rpMgr = RenderPassManager::Get();

	m_OwnedRTNames = m_Pipeline.GetOwnedRTNames();
	m_ShadowDepthName = m_Pipeline.GetShadowDepthRTName();
	m_PointShadowDepthName = m_Pipeline.GetPointShadowDepthRTName();
	m_LightingColorName = m_Pipeline.GetFinalColorRTName();

	m_ShadowPassID = m_Pipeline.GetShadowPassID();
	m_PointShadowPassID = m_Pipeline.GetPointShadowPassID();
	m_GeometryPassID = m_Pipeline.GetGeometryPassID();
	m_LightingPassID = m_Pipeline.GetLightingPassID();
	m_ForwardPassID = m_Pipeline.GetForwardPassID();
	m_ForwardTransparentPassID = m_Pipeline.GetForwardTransparentPassID();

	// UIOverlayPass (UI 전용 풀스크린 합성 패스)
	m_UIOverlayPassID = rpMgr.RegisterRenderPass(
		prefix + L"UIOverlayPass", {}, L"",
		ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
		ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
		vec4(0.f, 0.f, 0.f, -1.f), 200, ERenderSortType::FrontToBack, ERenderPassType::UI,
		EBlendMode::Opaque | EBlendMode::Masked | EBlendMode::AlphaBlend | EBlendMode::Additive | EBlendMode::PureAdditive | EBlendMode::NonPremultiplied);

	m_PostProcessChain.PrepareResources(width, height);

	m_ChannelPreviewPassID = rpMgr.RegisterRenderPass(
		prefix + L"ChannelPreviewPass", { m_LightingColorName }, L"",
		ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
		ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
		vec4(0.0f, 0.0f, 0.0f, -1.0f), 400, ERenderSortType::None, ERenderPassType::Custom, EBlendMode::None);

	m_PassOptions = {
		{ L"Shadow",             m_ShadowPassID,             true },
		{ L"PointShadow",        m_PointShadowPassID,        true },
		{ L"Geometry",           m_GeometryPassID,           true },
		{ L"Lighting",           m_LightingPassID,           true },
		{ L"Forward",            m_ForwardPassID,            true },
		{ L"ForwardTransparent", m_ForwardTransparentPassID, true },
		{ L"UIOverlay",          m_UIOverlayPassID,          true },
	};
}
void SceneViewportPanel::PreparePipelines()
{
	// 조명 합성 파이프라인은 m_Pipeline 내부에서 생성·관리됨
}

SceneViewportPanel::~SceneViewportPanel()
{
	CancelNavMeshBake();
}

void SceneViewportPanel::Free()
{
	CancelNavMeshBake();
	CancelHDRCapture();
	ResetSplinePointSelection();
	if (s_ActiveSceneViewport == this)
		s_ActiveSceneViewport = nullptr;
	if (GizmoHelper::GetActiveHost() == this)
		GizmoHelper::SetActiveHost(nullptr);
	__super::Free();
	m_Grid.Free();
	m_DebugRenderer.Free();
	m_PostProcessChain.Free();
	m_Pipeline.Free();
}
#pragma endregion

#pragma region Workspace Settings
void SceneViewportPanel::RestoreViewportState(const ViewportWorkspace& state)
{
	CameraViewportPanel::RestoreViewportState(state);

	auto& passManager = RenderPassManager::Get();

	for (auto& option : m_PassOptions)
	{
		auto* renderPass = passManager.GetRenderPassByID(option.PassID);

		if (!renderPass)
			continue;

		const auto found = state.RenderPassStates.find(option.Name);
		const bool enabled = found != state.RenderPassStates.end() ? found->second : true;

		option.Enabled = enabled;
		renderPass->SetEnabled(enabled);
	}

	m_Pipeline.SetRaytracedShadowMode(Engine::ToRaytracedShadowMode(state.RaytracedShadowMode));
	m_Pipeline.SetRaytracedReflectionMode(Engine::ToRaytracedShadowMode(state.RaytracedReflectionMode));
	m_Pipeline.SetAntiAliasingMode(Engine::ToAntiAliasingMode(state.TemporalAAMode));
	m_Pipeline.SetAmbientOcclusionMode(Engine::ToAmbientOcclusionMode(state.AmbientOcclusionMode));
	m_Pipeline.SetProbeGIMode(Engine::ToRaytracedShadowMode(state.ProbeGIMode));
}

ViewportWorkspace SceneViewportPanel::CaptureViewportState() const
{
	auto state = CameraViewportPanel::CaptureViewportState();
	auto& passManager = RenderPassManager::Get();

	for (const auto& option : m_PassOptions)
	{
		const auto* renderPass = passManager.GetRenderPassByID(option.PassID);

		if (renderPass)
			state.RenderPassStates[option.Name] = renderPass->IsEnabled();
	}

	state.RaytracedShadowMode = static_cast<int32>(m_Pipeline.GetRaytracedShadowMode());
	state.RaytracedReflectionMode = static_cast<int32>(m_Pipeline.GetRaytracedReflectionMode());
	state.TemporalAAMode = static_cast<int32>(m_Pipeline.GetAntiAliasingMode());
	state.AmbientOcclusionMode = static_cast<int32>(m_Pipeline.GetAmbientOcclusionMode());
	state.ProbeGIMode = static_cast<int32>(m_Pipeline.GetProbeGIMode());
	return state;
}
#pragma endregion

#pragma region Loop
void SceneViewportPanel::Update(f32 dt)
{
	PollNavMeshBake();
}

void SceneViewportPanel::SubmitFrame(f32 dt)
{
	// 1. 창이 닫혔거나 다른 탭 뒤에 숨겨진 경우 렌더링 100% 차단 (0 FPS)
	if (!m_Open || !m_IsVisibleOnScreen)
		return;
	// 2. 적응형 프레임 쓰로틀링 판정 (HDR 캡처 진행 중에는 6면 연속 수집을 위해 쓰로틀링 우회)
	const bool isHighPriority = m_Focused || m_Hovered || PIEManager::Get().IsPlaying() || m_HDRCapture.Active;
	const float targetInterval = isHighPriority ? 0.0f : (1.0f / 15.0f); // 비포커스 시 15 FPS
	m_TimeSinceLastRender += dt;
	if (m_TimeSinceLastRender < targetInterval)
	{
		// 이번 프레임은 GPU 렌더링 제출 생략 (이전 프레임의 RT 이미지를 그대로 표시)
		return;
	}
	m_TimeSinceLastRender = 0.0f;
	// Download the clicked frame before resizing/replacing its render targets.
	ProcessPickingRequest();
	if (m_HDRCapture.Active)
		ProcessHDRCapture(SceneManager::Get().GetCurrentScene());
	if (!CalculateRenderResolution(m_PanelWidth, m_PanelHeight))
		return;

	// 1. 에디터 카메라 입력: PIE 실행 중에는 에디터 카메라 이동을 차단
	if (m_Open && m_CameraController && m_Focused && m_Hovered)
	{
		if (!IsOrthographic())
		{
			m_CameraController->HandleInput(dt);
		}
		else
		{
			const vec2 mouse = InputManager::Get().GetScreenMousePosition();
			vec2 uv;
			const bool imageHovered = PickingManager::TryGetViewportUV(
				mouse, vec2(m_ImageScreenPos.x, m_ImageScreenPos.y), vec2(m_ImageSize.x, m_ImageSize.y), uv);
			const bool popupOpen = ImGui::IsPopupOpen(
				nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

			if (imageHovered && !popupOpen && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
				!ShortcutManager::Get().IsCapturing())
			{
				m_CameraController->HandleInput(dt, true, m_ImageSize.y);
			}
		}
	}

	if (m_CameraController)
	{
		if (m_RenderHeight > 0)
			m_CameraController->SetAspectRatio(static_cast<f32>(m_RenderWidth) / static_cast<f32>(m_RenderHeight));
		m_CameraController->RefreshMatrices();
	}

	// 2. 카메라 버퍼 결정: PIE 중이면 씬 카메라 우선, 없으면 에디터 카메라로 폴백
	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	m_Pipeline.SetTranslucentDepthEnabled(m_PostProcessChain.GetPipeline().UsesTranslucentDepth());
	if (cameraBuffer.has_value())
		m_Pipeline.Submit(*cameraBuffer, activeScene);
	RenderPassManager& rpMgr = RenderPassManager::Get();
	Renderer& renderer = Renderer::Get();
	auto isPassEnabled = [this](RenderPassID passID) -> bool {
		for (const auto& opt : m_PassOptions)
		{
			if (opt.PassID == passID) return opt.Enabled;
		}
		return true;
		};
	if (isPassEnabled(m_UIOverlayPassID))
	{
		if (cameraBuffer.has_value())
			renderer.RegisterUIPass(rpMgr.GetRenderPassByID(m_UIOverlayPassID), *cameraBuffer);
		else
			renderer.RegisterViewportCamera(rpMgr.GetRenderPassByID(m_UIOverlayPassID));
	}
	uint32 ppSlot = 0;
	wstring currentRT = m_LightingColorName;
	// Lighting이 꺼진 경우 디버깅 화면으로 GBuffer_Diffuse(0번 인덱스)를 우회 표시
	if (!isPassEnabled(m_LightingPassID) && !m_OwnedRTNames.empty())
		currentRT = m_OwnedRTNames[0];
	// 피사계 심도·아웃라인 등이 읽는 장면 입력. 씬 뷰는 카메라 덮어쓰기를 쓰지 않고 후처리 값만 쓴다.
	if (cameraBuffer.has_value())
		m_PostProcessChain.GetPipeline().SetSceneInputs({ m_Pipeline.GetPositionRTName(), m_Pipeline.GetDiffuseRTName(), *cameraBuffer,
			std::nullopt, m_Pipeline.GetNormalRTName(), m_Pipeline.GetTranslucentDepthRTName(),
			isPassEnabled(m_LightingPassID) && isPassEnabled(m_Pipeline.GetShadowPassID()) ?
				m_Pipeline.GetShadowDepthRTName() : wstring{}, isPassEnabled(m_LightingPassID) ? activeScene : nullptr });
	SubmitPostProcessPass(dt, ppSlot, currentRT);
	if (isPassEnabled(m_UIOverlayPassID))
		SubmitUIOverlayPass(currentRT);
	if (m_ShowFinalComposed)
		m_DisplayRTName = currentRT;
	else
		m_DisplayRTName = m_SelectedRTName;

	// 채널 프리뷰를 제출하기 직전에 추가
	const auto* displayRT = RenderTargetManager::Get().GetRenderTarget(m_DisplayRTName);
	const auto* displayTexture = displayRT ? displayRT->GetTexture() : nullptr;
	const bool canDrawSceneOverlays = displayTexture &&
		HasFlag(displayTexture->GetUsage(), Engine::ETextureUsage::RenderTarget);

	m_ChannelFilter.SubmitChannelPreviewPass(m_DisplayRTName, m_DisplayRTName);

	// 기존 격자·디버그 선 제출 블록을 교체
	if (cameraBuffer.has_value() && canDrawSceneOverlays)
	{
		if (*m_Grid.GetVisible())
			m_Grid.SubmitGrid(*cameraBuffer, IsOrthographic(), m_DisplayRTName, m_OwnedRTNames[6], m_Pipeline.GetTemporalJitterNDC());

		DrawSelectedSpline(activeScene);
		DrawSelectedDecal(activeScene);
		DrawSelectedProbeVolume(activeScene);
		for (const auto& selected : SelectionManager::Get().GetSelectedFoliage())
		{
			if (selected.terrain->GetScene() != activeScene) continue;
			const auto& world = activeScene->GetRegistry();
			const auto handle = selected.terrain->GetEntityHandle();
			const auto* transform = world.try_get<WorldTransformComponent>(handle);
			const auto* terrain = world.try_get<TerrainComponent>(handle);
			if (!transform || !terrain || selected.index >= terrain->FoliageInstances.size()) continue;
			const vec3 origin = vec3(transform->worldMatrix * vec4(terrain->FoliageInstances[selected.index].LocalPosition, 1.0f));
			if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) continue;
			m_DebugRenderer.DrawBox(origin, vec3(0.3f), vec4(1.0f, 0.85f, 0.1f, 1.0f));
		}
		extern void DrawSelectedCamera2DRoom(Engine::Scene* scene, DebugRenderer& debugRenderer);
		DrawSelectedCamera2DRoom(activeScene, m_DebugRenderer);

		std::vector<Engine::DebugDrawCommand> debugCommands;
		Engine::DebugDraw::ConsumeCommands(dt, debugCommands);
		for (const auto& cmd : debugCommands)
		{
			switch (cmd.Shape)
			{
			case Engine::EDebugDrawShape::Line:
				m_DebugRenderer.DrawLine(cmd.Start, cmd.End, cmd.Color);
				break;
			case Engine::EDebugDrawShape::Box:
				m_DebugRenderer.DrawBox(cmd.Start, cmd.End, cmd.Color, cmd.Transform);
				break;
			case Engine::EDebugDrawShape::Sphere:
				m_DebugRenderer.DrawSphere(cmd.Start, cmd.Radius, cmd.Color);
				break;
			case Engine::EDebugDrawShape::Arrow:
			{
				m_DebugRenderer.DrawLine(cmd.Start, cmd.End, cmd.Color);
				const vec3 delta = cmd.End - cmd.Start;
				const f32 len = glm::length(delta);
				if (len > 1e-5f)
				{
					const vec3 dir = delta / len;
					const vec3 refUp = std::abs(dir.y) < 0.99f ? vec3(0.0f, 1.0f, 0.0f) : vec3(1.0f, 0.0f, 0.0f);
					const vec3 right = glm::normalize(glm::cross(refUp, dir));
					const vec3 up = glm::cross(dir, right);
					const f32 headLen = std::min(cmd.Radius > 0.0f ? cmd.Radius : 0.25f, len * 0.5f);
					const f32 headWidth = headLen * 0.4f;
					const vec3 base = cmd.End - dir * headLen;
					m_DebugRenderer.DrawLine(cmd.End, base + right * headWidth, cmd.Color);
					m_DebugRenderer.DrawLine(cmd.End, base - right * headWidth, cmd.Color);
					m_DebugRenderer.DrawLine(cmd.End, base + up * headWidth, cmd.Color);
					m_DebugRenderer.DrawLine(cmd.End, base - up * headWidth, cmd.Color);
				}
				break;
			}
			}
		}

		m_DebugRenderer.SubmitDebugDraw(*cameraBuffer, m_DisplayRTName);
	}

}

void SceneViewportPanel::Draw()
{
	__super::Draw();
}
#pragma endregion

#pragma region Custom Draws
float SceneViewportPanel::GetCustomOptionsWidth() const
{
	const auto& prefabMode = PrefabModeManager::Get();
	if (prefabMode.IsInPrefabMode())
	{
		const std::string title = std::string(ICON_FA_CUBES " ") + LOCAL("PrefabMode.Title") + ": " +
			prefabMode.GetPrefabPath().filename().string() + (prefabMode.HasUnsavedChanges() ? " *" : "");
		const std::string backLabel = std::string(ICON_FA_ARROW_LEFT " ") + LOCAL("PrefabMode.BackToScene");
		const std::string cameraLabel = std::string(ICON_FA_CAMERA " ") + LOCAL("Viewport.CameraMenu");
		return MeasureOptionLabels({ backLabel.c_str(), title.c_str(), cameraLabel.c_str(),
			LOCAL_CSTR("Viewport.GizmoMenu") }) + EditorUI::GetIconButtonSize(ICON_FA_FLOPPY_DISK, true).x +
			ImGui::GetStyle().ItemSpacing.x;
	}
	return CameraViewportPanel::GetCustomOptionsWidth() + MeasureOptionLabels({
		LOCAL_CSTR("Viewport.GizmoMenu"), LOCAL_CSTR("Viewport.DebugMenu"), LOCAL_CSTR("PostProcess.MenuTitle"),
		LOCAL_CSTR("Viewport.RenderPassesMenu"), LOCAL_CSTR("Viewport.Picking") }) +
		EditorUI::GetIconButtonSize(ICON_FA_CLOCK, true).x +
		EditorUI::GetIconButtonSize(ICON_FA_MAP, true).x +
		EditorUI::GetIconButtonSize(ICON_FA_HAMMER, true).x +
		ImGui::GetStyle().ItemSpacing.x * 3.0f;
}

void SceneViewportPanel::DrawCustomOptions()
{
	auto& prefabMode = PrefabModeManager::Get();
	if (prefabMode.IsInPrefabMode())
	{
		// 1. 좌측: [<- 씬으로 복귀] | 프리팹: 에셋명 * |
		prefabMode.DrawMenuBarUI();

		// 2. 중앙: 프리팹 편집에 필수적인 기즈모 및 카메라 메뉴
		DrawGizmoMenu();
		DrawCameraMenu();

		if (EditorUI::SmallIconButton("SavePrefab", ICON_FA_FLOPPY_DISK, "PrefabEditor.Save"))
			prefabMode.SavePrefab();


		return;
	}

	EditorUI::IconButtonOptions options;
	options.Compact = true;
	options.Active = m_IsRealtime;
	options.ShortcutHint = ShortcutManager::Get().GetShortcutHint("Viewport.ToggleRealtime");
	if (EditorUI::IconButton("Realtime", ICON_FA_CLOCK, "Viewport.RealtimeTooltip", options)) ToggleRealtime();

	EditorUI::IconButtonOptions navOverlayOpt;
	navOverlayOpt.Compact = true;
	navOverlayOpt.Active = m_DebugRenderer.GetShowNavGridOverlay();
	if (EditorUI::IconButton("NavGridOverlay", ICON_FA_MAP, "Viewport.NavGridOverlayTooltip", navOverlayOpt))
	{
		m_DebugRenderer.ToggleShowNavGridOverlay();
	}

	EditorUI::IconButtonOptions bakeOpt;
	bakeOpt.Compact = true;
	if (EditorUI::IconButton("BakeNavGrid", ICON_FA_HAMMER, "Viewport.BakeNavGridTooltip", bakeOpt))
	{
		BakeSceneNavGrid();
	}

	// 일반 씬 뷰포트 헤더바
	DrawResolutionMenu();
	DrawSceneRenderTargetMenu();
	DrawCameraMenu();
	DrawGizmoMenu();
	DrawDebugMenu();
	DrawPostProcessMenu();
	DrawRenderPassMenu();
	DrawPickingMenu();
}

static Engine::Entity* InstantiateDroppedModel(Engine::Scene& scene, const std::wstring& path)
{
	auto& resources = Engine::ResourceManager::Get();
	const Engine::ResourceHandle<Engine::Model> model(resources.LoadFile(path));
	return Editor::EntityFactory::InstantiateModelEntity(&scene, model);
}

static void PlaceDroppedAssets(const ImGuiPayload& payload, bool multiple)
{
	const auto paths = ContentBrowser::DecodeDragPaths(payload.Data, payload.DataSize);
	if (multiple ? paths.size() < 2 : paths.size() != 1)
		return;

	auto& sceneManager = SceneManager::Get();
	auto* scene = sceneManager.GetCurrentScene();
	if (!scene)
		return;

	auto& history = Application::Get().GetEditHistory();
	SceneEditSnapshot before;
	const char* historyLabel = "History.Command.PlaceAssets";
	std::vector<Engine::Entity*> spawnedRoots;
	bool attemptedPlacement = false;
	for (const auto& path : paths)
	{
		const std::filesystem::path file(path);
		const auto filename = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(file.filename().wstring()));
		const bool isModel = filename.ends_with(".bammodel") || filename.ends_with(".bammodel.json");
		const bool isPrefab = !isModel && (filename.ends_with(".bamprefab") || filename.ends_with(".prefab") ||
			(multiple ? filename.ends_with(".bamprefab.json") || filename.ends_with(".prefab.json") : filename.ends_with(".json")));
		if (!isModel && !isPrefab)
			continue;

		if (!attemptedPlacement && history.Enabled())
			before = SceneEditSnapshot::Capture(*scene);
		attemptedPlacement = true;

		Engine::Entity* root = nullptr;
		if (isModel)
			root = InstantiateDroppedModel(*scene, path);
		else
		{
			archive::JsonArchive ar;
			if (sceneManager.InstantiatePrefab(ar, path, root, nullptr) != Engine::EResult::Success)
				root = nullptr;
		}
		if (!root)
		{
			if (multiple)
				EDITOR_LOG_WARN("Failed to place dropped asset: {}", Engine::Unicode::WideToUtf8(path));
			continue;
		}

		spawnedRoots.push_back(root);
		if (!multiple)
		{
			historyLabel = isModel ? "History.Command.CreateEntity" : "History.Command.InstantiatePrefab";
			if (isPrefab)
				NotificationManager::Get().AddNotification(LOCAL("ResourceType.Prefab"),
					LOCAL_FMT("Notification.PrefabInstantiated", Engine::Unicode::WideToUtf8(file.stem().wstring())), ELogLevel::Info, 3.0f);
		}
	}

	if (!spawnedRoots.empty())
	{
		if (before)
			history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), historyLabel);

		auto& selection = SelectionManager::Get();
		if (!selection.IsPrimarySelectionLocked())
		{
			selection.ClearSelection();
			for (auto* root : spawnedRoots)
				selection.AddToSelection(root);
		}
	}

	if (multiple && spawnedRoots.size() != paths.size())
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"),
			LOCAL_FMT("ContentBrowser.PlaceAssetsResult", spawnedRoots.size(), paths.size()), ELogLevel::Warn);
}

void SceneViewportPanel::DrawCustomViewport()
{

	m_Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	m_Hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
	if (m_Focused || !s_ActiveSceneViewport)
	{
		s_ActiveSceneViewport = this;
		GizmoHelper::SetActiveHost(this);
	}
	else if (m_Hovered && !GizmoHelper::GetActiveHost())
	{
		GizmoHelper::SetActiveHost(this);
	}
	Application::Get().GetEditHistory().AllowShortcuts(m_Focused);
	BaseViewportPanel::DrawCustomViewport();
	if (m_ImageSize.x <= 0.f || m_ImageSize.y <= 0.f)
		return;
	const bool imageHovered = ImGui::IsItemHovered();

	if (ImGui::BeginDragDropTarget())
	{
		if (const auto* payload = ImGui::AcceptDragDropPayload(ContentBrowser::MultipleItemsPayload))
			PlaceDroppedAssets(*payload, true);
		else if (const auto* single = ImGui::AcceptDragDropPayload(ContentBrowser::SingleItemPayload))
			PlaceDroppedAssets(*single, false);
		ImGui::EndDragDropTarget();
	}
	DrawImViewGuizmo();
	const bool splineOwnsInput = DrawSplinePointEditor(imageHovered);
	const bool tilemapOwnsInput = HandleTilemapPainting(imageHovered);
	if (m_NavMeshLandingEdited && !InputManager::Get().IsMouseButtonPressed(EMouseButton::Left))
	{
		Application::Get().GetEditHistory().Flush();
		m_NavMeshLandingEdited = false;
	}
	if (!splineOwnsInput && !tilemapOwnsInput)
		DrawImGuizmo(imageHovered);
	// UIOverlay 패스가 켜져 있을 때만 에디터 뷰포트 아이콘 오버레이를 표시!
	if (auto* uiPass = RenderPassManager::Get().GetRenderPassByID(m_UIOverlayPassID); !uiPass || uiPass->IsEnabled())
	{
		DrawLightOverlay();
		DrawCameraOverlay();
		DrawVolumeOverlay();
	}
	DrawSelectionLocked();

	GizmoHelper::DrawGizmoToolbar(this, m_ImageScreenPos, m_ImageSize, true);

	if (!splineOwnsInput && !tilemapOwnsInput)
	{
		CapturePickingRequest(imageHovered);
		HandleTerrainSculpting(imageHovered);
		DrawSceneContextMenu(imageHovered);
	}
}

std::optional<vec3> SceneViewportPanel::PickWorldPoint(const vec2& screenPosition)
{
	Engine::Ray ray;
	float maxDistance = 0.0f;
	if (!ScreenPosToRay(ImVec2(screenPosition.x, screenPosition.y), ray, maxDistance))
		return std::nullopt;

	Engine::HitResult meshHit;
	float nearest = maxDistance;
	bool hit = false;
	if (PickingManager::Get().PickEntityByRay(ray, maxDistance, &meshHit))
	{
		nearest = meshHit.distance;
		hit = true;
	}

	// PickEntityByRay는 지형을 검사하지 않으므로 따로 검사한다.
	if (auto* scene = SceneManager::Get().GetCurrentScene())
	{
		for (auto [entity, terrain, world] : scene->GetRegistry().view<Engine::TerrainComponent, Engine::WorldTransformComponent>().each())
		{
			Engine::HitResult terrainHit;
			if (Engine::Collision::Raycast(ray, terrain, world.worldMatrix, terrainHit, nearest) && terrainHit.distance <= nearest)
			{
				nearest = terrainHit.distance;
				hit = true;
			}
		}
	}
	if (!hit || !std::isfinite(nearest))
		return std::nullopt;
	return ray.origin + ray.direction * nearest;
}

void SceneViewportPanel::DrawSceneContextMenu(bool imageHovered)
{
	static constexpr const char* PopupId = "##SceneViewportContext";
	static constexpr float ClickTolerance = 4.0f;

	auto& input = InputManager::Get();
	const bool blocked = input.IsAltPressed() || ImGuizmo::IsUsing() || ImGuizmo::IsOver() || ImViewGuizmo::IsOver() ||
		ImViewGuizmo::IsUsing();
	if (imageHovered && !blocked && input.IsMouseButtonDown(EMouseButton::Right))
	{
		m_ContextMenuArmed = true;
		m_ContextMenuPressPos = input.GetScreenMousePosition();
	}

	if (m_ContextMenuArmed && input.IsMouseButtonUp(EMouseButton::Right))
	{
		m_ContextMenuArmed = false;
		if (imageHovered && !blocked && glm::distance(m_ContextMenuPressPos, input.GetScreenMousePosition()) <= ClickTolerance)
		{
			m_ContextMenuWorldPoint = PickWorldPoint(m_ContextMenuPressPos);
			ImGui::OpenPopup(PopupId);
		}
	}

	if (!ImGui::BeginPopup(PopupId))
		return;

	auto* scene = SceneManager::Get().GetCurrentScene();
	auto& selection = SelectionManager::Get();
	const bool editing = scene && PIEManager::Get().IsEditing();
	const bool hasSelection = editing && !selection.GetSelectedEntities().empty();
	auto& shortcuts = ShortcutManager::Get();

	if (ImGui::BeginMenu((ICON_FA_PLUS " " + LOCAL_LABEL("Hierarchy.AddEntityTooltip")).c_str(), editing))
	{
		HierarchyPanel::DrawCreationMenu(scene, nullptr, [] {
			NotificationManager::Get().AddNotification(LOCAL("Hierarchy.Title"), LOCAL("Hierarchy.EditFailed"), ELogLevel::Error, 3.0f);
		}, m_ContextMenuWorldPoint);
		ImGui::EndMenu();
	}
	ImGui::Separator();

	if (ImGui::MenuItem((ICON_FA_CROSSHAIRS " " + LOCAL_LABEL("Hierarchy.FocusSelected")).c_str(),
		shortcuts.GetShortcutHint("Viewport.Focus"), false, hasSelection))
		FocusSelectedEntity();
	ImGui::Separator();

	if (ImGui::MenuItem((ICON_FA_COPY " " + LOCAL_LABEL("EditorCommon.Copy")).c_str(), shortcuts.GetShortcutHint("Edit.Copy"), false, hasSelection))
		EntityClipboard::CopySelected(scene);
	if (ImGui::MenuItem((ICON_FA_CLONE " " + LOCAL_LABEL("Hierarchy.Duplicate")).c_str(), shortcuts.GetShortcutHint("Edit.Duplicate"), false, hasSelection) &&
		EntityClipboard::CopySelected(scene))
		EntityClipboard::Paste(scene, nullptr);
	if (ImGui::MenuItem((ICON_FA_PASTE " " + LOCAL_LABEL("EditorCommon.Paste")).c_str(), shortcuts.GetShortcutHint("Edit.Paste"), false,
		editing && EntityClipboard::HasData()))
		EntityClipboard::Paste(scene, nullptr);
	ImGui::Separator();

	if (ImGui::MenuItem((ICON_FA_TRASH " " + LOCAL_LABEL("EditorCommon.Delete")).c_str(), shortcuts.GetShortcutHint("Edit.Delete"), false,
		hasSelection && !selection.IsPrimarySelectionLocked()))
		HierarchyPanel::DeleteSelectedEntities(scene);

	ImGui::EndPopup();
}

void SceneViewportPanel::DrawPickingMenu()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("Viewport.Picking").c_str()))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.GPUId").c_str(), nullptr, m_PickingMode == EScenePickingMode::GPUId))
			m_PickingMode = EScenePickingMode::GPUId;
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.RayBounds").c_str(), nullptr,
			m_PickingMode == EScenePickingMode::RayBounds))
			m_PickingMode = EScenePickingMode::RayBounds;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", LOCAL_CSTR("Viewport.RayBoundsHint"));
		ImGui::EndMenu();
	}
}
#pragma endregion

#pragma region Options Bar
void SceneViewportPanel::DrawSceneRenderTargetMenu()
{
	if (ImGui::BeginMenu(LOCAL_CSTR("Viewport.RenderTargetsMenu")))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.FinalOutput").c_str(), nullptr, m_ShowFinalComposed))
		{
			m_ShowFinalComposed = true;
			m_Grid.Show();
		}


		ImGui::Separator();

		// ── 1. 콤보박스: 이 뷰포트의 RT (짧은 이름) ──
		wstring prefix = m_Name + L"_";
		int currentIdx = 0;
		vector<string> shortLabels;
		for (int i = 0; i < m_OwnedRTNames.size(); ++i)
		{
			wstring shortW = m_OwnedRTNames[i];
			if (shortW.find(prefix) == 0)
				shortW = shortW.substr(prefix.size());
			shortLabels.push_back(Engine::Unicode::WideToUtf8(shortW));
			if (m_OwnedRTNames[i] == m_SelectedRTName)
				currentIdx = i;
		}
		// 현재 선택이 OwnedRT가 아니면 "Other" 표시
		const string preview = currentIdx < shortLabels.size()
			? shortLabels[currentIdx] : LOCAL("EditorCommon.Other");
		if (ImGui::BeginCombo("##RTSelect", preview.c_str()))
		{
			for (int i = 0; i < shortLabels.size(); ++i)
			{
				bool selected = !m_ShowFinalComposed && (m_OwnedRTNames[i] == m_SelectedRTName);
				if (ImGui::Selectable(shortLabels[i].c_str(), selected))
				{
					m_ShowFinalComposed = false;
					m_SelectedRTName = m_OwnedRTNames[i];
					m_Grid.Hide();
				}
				DrawRTItemContextMenu(m_OwnedRTNames[i]);
				if (selected)
					ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		// ── 2. 접힌 메뉴: 전체 RT (풀 이름) ──
		if (ImGui::BeginMenu(LOCAL_LABEL("Viewport.AllRenderTargets").c_str()))
		{
			auto allNames = RenderTargetManager::Get().GetAllRenderTargetNames();
			for (const auto& name : allNames)
			{
				string label = Engine::Unicode::WideToUtf8(name);
				bool selected = !m_ShowFinalComposed && (name == m_SelectedRTName);
				if (ImGui::MenuItem(label.c_str(), nullptr, selected))
				{
					m_ShowFinalComposed = false;
					m_SelectedRTName = name;
					m_Grid.Hide();
				}
				DrawRTItemContextMenu(name);
			}
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}
}
void SceneViewportPanel::DrawGizmoMenu()
{
	if (ImGui::BeginMenu(LOCAL_CSTR("Viewport.GizmoMenu")))
	{
		auto& sm = ShortcutManager::Get();
		if (ImGui::MenuItem(LOCAL_LABEL("Action.Viewport.GizmoSelect").c_str(), sm.GetShortcutHint("Viewport.GizmoSelect"), m_GizmoOperation == static_cast<ImGuizmo::OPERATION>(0)))
			m_GizmoOperation = static_cast<ImGuizmo::OPERATION>(0);
		if (ImGui::MenuItem(LOCAL_LABEL("Action.Viewport.GizmoTranslate").c_str(), sm.GetShortcutHint("Viewport.GizmoTranslate"), m_GizmoOperation == ImGuizmo::TRANSLATE))
			m_GizmoOperation = ImGuizmo::TRANSLATE;
		if (ImGui::MenuItem(LOCAL_LABEL("Action.Viewport.GizmoRotate").c_str(), sm.GetShortcutHint("Viewport.GizmoRotate"), m_GizmoOperation == ImGuizmo::ROTATE))
			m_GizmoOperation = ImGuizmo::ROTATE;
		if (ImGui::MenuItem(LOCAL_LABEL("Action.Viewport.GizmoScale").c_str(), sm.GetShortcutHint("Viewport.GizmoScale"), m_GizmoOperation == ImGuizmo::SCALE))
			m_GizmoOperation = ImGuizmo::SCALE;
		ImGui::Separator();
		ImGui::Separator();
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.Local").c_str(), nullptr, m_GizmoMode == ImGuizmo::LOCAL))
			m_GizmoMode = ImGuizmo::LOCAL;
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.World").c_str(), nullptr, m_GizmoMode == ImGuizmo::WORLD))
			m_GizmoMode = ImGuizmo::WORLD;

		ImGui::Separator();
		const char* pivotShortcutHint = sm.GetShortcutHint("Viewport.TogglePivot");
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.Pivot").c_str(), pivotShortcutHint, m_GizmoPivotMode == GizmoPivotMode::Pivot))
			m_GizmoPivotMode = GizmoPivotMode::Pivot;
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.Center").c_str(), pivotShortcutHint, m_GizmoPivotMode == GizmoPivotMode::Center))
			m_GizmoPivotMode = GizmoPivotMode::Center;

		ImGui::Separator();
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.SnapToGrid").c_str(), nullptr, m_GizmoUseSnap))
			m_GizmoUseSnap = !m_GizmoUseSnap;
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.ShowBounds").c_str(), nullptr, m_GizmoShowBounds))
			m_GizmoShowBounds = !m_GizmoShowBounds;
		if (m_GizmoUseSnap)
		{
			auto& settings = EditorSettingsService::Get();
			const auto& prefs = settings.GetPreferences();
			float snapT = prefs.GizmoSnapTranslation;
			float snapR = prefs.GizmoSnapRotation;
			float snapS = prefs.GizmoSnapScale;

			bool changed = false;
			constexpr ImGuiTableFlags GizmoSnapFieldsFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
			if (EditorUI::BeginSettingsTable("GizmoSnapFields", 2, GizmoSnapFieldsFlags))
			{
				ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 7.0f);
				ImGui::TableSetupColumn("##Widget", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 10.0f);
				EditorUI::PropertyRow("Viewport.SnapTranslation");
				ImGui::SetNextItemWidth(-FLT_MIN);
				changed |= ImGui::DragFloat("##SnapTranslation", &snapT, 0.1f, 0.01f, 100.0f, "%.2f");
				EditorUI::PropertyRow("Viewport.SnapRotation");
				ImGui::SetNextItemWidth(-FLT_MIN);
				changed |= ImGui::DragFloat("##SnapRotation", &snapR, 1.0f, 1.0f, 180.0f, "%.1f deg");
				EditorUI::PropertyRow("Viewport.SnapScale");
				ImGui::SetNextItemWidth(-FLT_MIN);
				changed |= ImGui::DragFloat("##SnapScale", &snapS, 0.05f, 0.01f, 10.0f, "%.2f");
				EditorUI::EndSettingsTable();
			}

			if (changed)
			{
				const auto result = settings.SetGizmoSnapping(snapT, snapR, snapS);
				if (!result.Applied || result.SaveStatus != EEditorSettingsSaveStatus::Saved)
					ImGuiManager::Get().NotifySettingsChange(result);
			}
		}
		ImGui::EndMenu(); // 1번만 호출되도록 정리
	}
}
void SceneViewportPanel::DrawDebugMenu()
{
	if (ImGui::BeginMenu(LOCAL_CSTR("Viewport.DebugMenu")))
	{
		ImGui::MenuItem(LOCAL_LABEL("Viewport.ShowGrid").c_str(), nullptr, m_Grid.GetVisible());
		ImGui::MenuItem(LOCAL_LABEL("Viewport.ShowCollider").c_str(), nullptr, m_DebugRenderer.GetDrawCollidersPtr());
		ImGui::MenuItem(LOCAL_LABEL("Viewport.ShowGameplayGizmos").c_str(), nullptr, m_DebugRenderer.GetDrawGameplayGizmosPtr());
		ImGui::Separator();
		ImGui::MenuItem(LOCAL_LABEL("Viewport.ShowNavGridOverlay").c_str(), nullptr, m_DebugRenderer.GetShowNavGridOverlayPtr());
		if (ImGui::MenuItem((std::string(ICON_FA_HAMMER " ") + LOCAL("Viewport.BakeNavGridMenu")).c_str()))
		{
			BakeSceneNavGrid();
		}
		ImGui::Separator();
		ImGui::MenuItem(LOCAL_LABEL("Viewport.ShowNavMeshOverlay").c_str(), nullptr, m_DebugRenderer.GetShowNavMeshOverlayPtr());
		ImGui::BeginDisabled(IsNavMeshBakeInProgress());
		if (ImGui::MenuItem((std::string(ICON_FA_HAMMER " ") + LOCAL("Viewport.BakeNavMeshMenu")).c_str()))
		{
			BakeSceneNavMesh();
		}
		ImGui::EndDisabled();
		ImGui::Separator();
		ImGui::BeginDisabled(m_HDRCapture.Active);
		if (ImGui::MenuItem((std::string(ICON_FA_CAMERA " ") + LOCAL("Viewport.CaptureHDRMenu")).c_str()))
		{
			RequestHDRCaptureFromCurrentLocation();
		}
		ImGui::EndDisabled();
		ImGui::EndMenu();
	}
}
void SceneViewportPanel::DrawPostProcessMenu()
{
	m_PostProcessChain.DrawImGuiMenu();
}
void SceneViewportPanel::DrawRenderPassMenu()
{
	if (ImGui::BeginMenu(LOCAL_CSTR("Viewport.RenderPassesMenu")))
	{
		auto& rpMgr = RenderPassManager::Get();
		for (auto& pass : m_PassOptions)
		{
			string label = Engine::Unicode::WideToUtf8(pass.Name);
			if (ImGui::MenuItem(label.c_str(), nullptr, &pass.Enabled))
			{
				if (auto* renderPass = rpMgr.GetRenderPassByID(pass.PassID))
					renderPass->SetEnabled(pass.Enabled);
			}
		}

		ImGui::Separator();
		const auto* rhi = Renderer::Get().GetRHI();
		const bool supportsRaytracing = rhi && rhi->GetCapabilities().SupportsInlineRaytracing;
		if (ImGui::BeginMenu(LOCAL_LABEL("GraphicsSettings.RaytracedShadow").c_str(), supportsRaytracing))
		{
			const auto current = m_Pipeline.GetRaytracedShadowMode();
			for (int32 index = 0; index < IM_ARRAYSIZE(RaytracedShadowModeKeys); ++index)
			{
				const auto mode = Engine::ToRaytracedShadowMode(index);
				if (ImGui::MenuItem(LOCAL_LABEL(RaytracedShadowModeKeys[index]).c_str(), nullptr, current == mode))
					m_Pipeline.SetRaytracedShadowMode(mode);
			}
			ImGui::Separator();
			if (m_Pipeline.IsRaytracedShadowActive())
				ImGui::TextDisabled("%s", LOCAL_CSTR("GraphicsSettings.RaytracedShadowActive"));
			else
				ImGui::TextDisabled("%s", LOCAL_CSTR("GraphicsSettings.RaytracedShadowInactive"));
			ImGui::EndMenu();
		}
		if (!supportsRaytracing && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("GraphicsSettings.RaytracedShadowUnsupported"));
		const bool supportsReflection = supportsRaytracing && rhi->GetCapabilities().SupportsBindlessResources;
		if (ImGui::BeginMenu(LOCAL_LABEL("GraphicsSettings.RaytracedReflection").c_str(), supportsReflection))
		{
			const auto current = m_Pipeline.GetRaytracedReflectionMode();
			for (int32 index = 0; index < IM_ARRAYSIZE(RaytracedShadowModeKeys); ++index)
			{
				const auto mode = Engine::ToRaytracedShadowMode(index);
				if (ImGui::MenuItem(LOCAL_LABEL(RaytracedShadowModeKeys[index]).c_str(), nullptr, current == mode))
					m_Pipeline.SetRaytracedReflectionMode(mode);
			}
			ImGui::Separator();
			ImGui::TextDisabled("%s", LOCAL_CSTR(m_Pipeline.IsRaytracedReflectionActive() ?
				"GraphicsSettings.RaytracedReflectionActive" : "GraphicsSettings.RaytracedReflectionInactive"));
			ImGui::EndMenu();
		}
		if (!supportsReflection && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("GraphicsSettings.RaytracedReflectionUnsupported"));
		// 프로브 GI는 반사와 같은 광선 조회(TLAS·번호로 읽는 리소스)를 쓴다.
		if (ImGui::BeginMenu(LOCAL_LABEL("GraphicsSettings.ProbeGI").c_str(), supportsReflection))
		{
			const auto current = m_Pipeline.GetProbeGIMode();
			for (int32 index = 0; index < IM_ARRAYSIZE(RaytracedShadowModeKeys); ++index)
			{
				const auto mode = Engine::ToRaytracedShadowMode(index);
				if (ImGui::MenuItem(LOCAL_LABEL(RaytracedShadowModeKeys[index]).c_str(), nullptr, current == mode))
					m_Pipeline.SetProbeGIMode(mode);
			}
			ImGui::Separator();
			// 확인용 화면이라 저장하지 않는다. GI를 쓰지 않는 동안은 효과가 없다.
			if (ImGui::MenuItem(LOCAL_LABEL("GraphicsSettings.ProbeGIDebugView").c_str(), nullptr, m_Pipeline.IsProbeGIDebugView()))
				m_Pipeline.SetProbeGIDebugView(!m_Pipeline.IsProbeGIDebugView());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", LOCAL_CSTR("GraphicsSettings.ProbeGIDebugViewHint"));
			ImGui::TextDisabled("%s", LOCAL_CSTR(m_Pipeline.IsProbeGIActive() ?
				"GraphicsSettings.ProbeGIActive" : "GraphicsSettings.ProbeGIInactive"));
			ImGui::EndMenu();
		}
		if (!supportsReflection && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("GraphicsSettings.RaytracedReflectionUnsupported"));
		if (ImGui::BeginMenu(LOCAL_LABEL("GraphicsSettings.AntiAliasing").c_str()))
		{
			const auto current = m_Pipeline.GetAntiAliasingMode();
			for (int32 index = 0; index < IM_ARRAYSIZE(AntiAliasingModeKeys); ++index)
			{
				const auto mode = Engine::ToAntiAliasingMode(index);
				if (ImGui::MenuItem(LOCAL_LABEL(AntiAliasingModeKeys[index]).c_str(), nullptr, current == mode))
					m_Pipeline.SetAntiAliasingMode(mode);
			}
			if (!m_Pipeline.UsesFXAA())
			{
				ImGui::Separator();
				ImGui::TextDisabled("%s", LOCAL_CSTR(m_Pipeline.IsTemporalAAActive() ?
					"GraphicsSettings.TemporalAAActive" : "GraphicsSettings.TemporalAAInactive"));
			}
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu(LOCAL_LABEL("GraphicsSettings.TemporalUpscaling").c_str()))
		{
			const auto support = Engine::QueryUpscalerSupport(
				Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr);
			const auto currentBackend = m_Pipeline.GetUpscalerBackend();
			if (ImGui::MenuItem(LOCAL_LABEL("GraphicsSettings.UpscalerNativeTSR").c_str(), nullptr,
				currentBackend == Engine::EUpscalerBackend::NativeTSR))
			{
				m_Pipeline.SetUpscalerBackend(Engine::EUpscalerBackend::NativeTSR);
			}
			if (ImGui::MenuItem(LOCAL_LABEL("GraphicsSettings.UpscalerFSR").c_str(), nullptr,
				currentBackend == Engine::EUpscalerBackend::FSR, support.FSRSupported))
			{
				m_Pipeline.SetUpscalerBackend(Engine::EUpscalerBackend::FSR);
			}
			ImGui::Separator();
			static constexpr const char* UpscalingQualityKeys[] = {
				"GraphicsSettings.UpscalingNative",
				"GraphicsSettings.UpscalingQuality",
				"GraphicsSettings.UpscalingBalanced",
				"GraphicsSettings.UpscalingPerformance",
				"GraphicsSettings.UpscalingUltraPerformance"
			};
			const auto current = m_Pipeline.GetUpscalingQuality();
			for (int32 index = 0; index < IM_ARRAYSIZE(UpscalingQualityKeys); ++index)
			{
				const auto quality = static_cast<Engine::EUpscalingQuality>(index);
				if (ImGui::MenuItem(LOCAL_LABEL(UpscalingQualityKeys[index]).c_str(), nullptr, current == quality))
					m_Pipeline.SetUpscalingQuality(quality);
			}
			ImGui::Separator();
			bool dynRes = m_Pipeline.IsDynamicResolutionEnabled();
			if (ImGui::MenuItem(LOCAL_LABEL("GraphicsSettings.DynamicResolution").c_str(), nullptr, dynRes))
				m_Pipeline.SetDynamicResolutionEnabled(!dynRes);
			if (m_Pipeline.IsDynamicResolutionEnabled())
			{
				const float currentTarget = m_Pipeline.GetDynamicResolutionTargetFPS();
				if (ImGui::MenuItem(LOCAL_LABEL("GraphicsSettings.DynamicRes60").c_str(), nullptr, currentTarget < 75.0f))
					m_Pipeline.SetDynamicResolutionTargetFPS(60.0f);
				if (ImGui::MenuItem(LOCAL_LABEL("GraphicsSettings.DynamicRes90").c_str(), nullptr, currentTarget >= 75.0f && currentTarget < 105.0f))
					m_Pipeline.SetDynamicResolutionTargetFPS(90.0f);
				if (ImGui::MenuItem(LOCAL_LABEL("GraphicsSettings.DynamicRes120").c_str(), nullptr, currentTarget >= 105.0f))
					m_Pipeline.SetDynamicResolutionTargetFPS(120.0f);
			}
			ImGui::Separator();
			float sharpness = m_Pipeline.GetUpscalingSharpness();
			ImGui::SetNextItemWidth(160.0f);
			if (ImGui::SliderFloat(LOCAL_LABEL("GraphicsSettings.UpscalingSharpness").c_str(), &sharpness, 0.0f, 1.0f, "%.2f"))
				m_Pipeline.SetUpscalingSharpness(sharpness);
			ImGui::TextDisabled(LOCAL_CSTR("GraphicsSettings.UpscalingResolutionFormat"),
				m_Pipeline.GetWidth(), m_Pipeline.GetHeight(),
				m_Pipeline.GetDisplayWidth(), m_Pipeline.GetDisplayHeight());
			ImGui::EndMenu();
		}
		// 확인용 화면이라 저장하지 않는다. 켜면 알파 반투명 메시를 정렬 없이 평균으로 합성한다.
		if (ImGui::MenuItem(LOCAL_LABEL("GraphicsSettings.OrderIndependentTransparency").c_str(), nullptr, m_Pipeline.IsOrderIndependentTransparency()))
			m_Pipeline.SetOrderIndependentTransparency(!m_Pipeline.IsOrderIndependentTransparency());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", LOCAL_CSTR("GraphicsSettings.OrderIndependentTransparencyHint"));
		ImGui::TextDisabled("%s", LOCAL_CSTR(m_Pipeline.IsOrderIndependentTransparencyActive() ?
			"GraphicsSettings.OrderIndependentTransparencyActive" : "GraphicsSettings.OrderIndependentTransparencyInactive"));
		// 확인용 화면이라 저장하지 않는다. 끄면 Subsurface 재질의 확산광이 번지지 않는다(켬/끔 비교용).
		if (ImGui::BeginMenu(LOCAL_LABEL("GraphicsSettings.SubsurfaceScattering").c_str()))
		{
			bool enabled = m_Pipeline.IsSubsurfaceScattering();
			float width = m_Pipeline.GetSubsurfaceWidth();
			bool changed = ImGui::MenuItem(LOCAL_LABEL("GraphicsSettings.SubsurfaceScatteringEnable").c_str(), nullptr, &enabled);
			ImGui::SetNextItemWidth(160.0f);
			changed |= ImGui::SliderFloat(LOCAL_LABEL("GraphicsSettings.SubsurfaceScatteringWidth").c_str(), &width, 0.0f, 0.1f, "%.3f m");
			if (changed)
				m_Pipeline.SetSubsurfaceScattering(enabled, width);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", LOCAL_CSTR("GraphicsSettings.SubsurfaceScatteringHint"));
			ImGui::TextDisabled("%s", LOCAL_CSTR(m_Pipeline.IsSubsurfaceScatteringActive() ?
				"GraphicsSettings.SubsurfaceScatteringActive" : "GraphicsSettings.SubsurfaceScatteringInactive"));
			ImGui::EndMenu();
		}
		{
			// 환경광은 IBL 맵(동적 IBL 포함) > Sky Light > 하늘색 반구 중 하나만 쓰인다. 값을 바꿔도 반응이 없을 때 어느 경로인지 확인한다.
			using Source = Engine::DeferredSceneRenderer::EAmbientSource;
			const char* key = "GraphicsSettings.AmbientSourceUnknown";
			switch (m_Pipeline.GetAmbientSource())
			{
			case Source::StaticIBL: key = "GraphicsSettings.AmbientSourceStaticIBL"; break;
			case Source::DynamicIBL: key = "GraphicsSettings.AmbientSourceDynamicIBL"; break;
			case Source::SkyLight: key = "GraphicsSettings.AmbientSourceSkyLight"; break;
			case Source::SkyColor: key = "GraphicsSettings.AmbientSourceSkyColor"; break;
			default: break;
			}
			ImGui::TextDisabled("%s %s", LOCAL_CSTR("GraphicsSettings.AmbientSource"), LOCAL_CSTR(key));
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", LOCAL_CSTR("GraphicsSettings.AmbientSourceHint"));
		}
		if (ImGui::BeginMenu(LOCAL_LABEL("GraphicsSettings.AmbientOcclusion").c_str()))
		{
			const auto current = m_Pipeline.GetAmbientOcclusionMode();
			for (int32 index = 0; index < IM_ARRAYSIZE(AmbientOcclusionModeKeys); ++index)
			{
				const auto mode = Engine::ToAmbientOcclusionMode(index);
				// 레이트레이싱을 지원하지 않아도 고를 수 있다. 실행 시 화면 공간으로 되돌리고 아래 현재 상태에 표시한다.
				if (ImGui::MenuItem(LOCAL_LABEL(AmbientOcclusionModeKeys[index]).c_str(), nullptr, current == mode))
					m_Pipeline.SetAmbientOcclusionMode(mode);
			}
			ImGui::Separator();
			ImGui::TextDisabled("%s", LOCAL_CSTR(GetAmbientOcclusionActiveKey(m_Pipeline.GetActiveAmbientOcclusion())));
			ImGui::EndMenu();
		}
		ImGui::EndMenu();
	}
}
EResult SceneViewportPanel::ResizeRenderTargets(uint32 width, uint32 height)
{
	if (width == 0 || height == 0)
		return EResult::InvalidArgument;

	bool succeeded = true;
	if (m_Pipeline.Resize(width, height) != EResult::Success)
		succeeded = false;

	m_OwnedRTNames = m_Pipeline.GetOwnedRTNames();

	if (m_PostProcessChain.Resize(width, height) != EResult::Success)
		succeeded = false;

	if (BaseViewportPanel::ResizeRenderTargets(width, height) != EResult::Success)
		succeeded = false;

	if (!succeeded)
		return EResult::Fail;

	if (m_CameraController)
	{
		m_CameraController->SetAspectRatio(static_cast<f32>(width) / static_cast<f32>(height));
		m_CameraController->RefreshMatrices();
	}

	return EResult::Success;
}
#pragma endregion

#pragma region Overlay
void SceneViewportPanel::DrawImGuizmo(bool imageHovered)
{
	Engine::Entity* selectedEntity = SelectionManager::Get().GetPrimarySelectedEntity();

	if (selectedEntity == nullptr || m_CameraController == nullptr ||
		m_ImageSize.x <= 0.0f || m_ImageSize.y <= 0.0f)
	{
		return;
	}

	Engine::Scene* scene = selectedEntity->GetScene();

	if (scene == nullptr)
	{
		return;
	}

	auto& world = scene->GetRegistry();
	const entt::entity entity = selectedEntity->GetEntityHandle();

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
		if (history.Enabled())
		{
			auto before = SceneEditSnapshot::Capture(*scene, targets);
			if (before && TransformPropertyEditor::ApplyWorldMatrix(world, entity, worldMatrix, editMode))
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

bool SceneViewportPanel::DrawNavMeshLandingGizmo(Engine::Scene& scene, entt::entity entity, const mat4& ownerWorld,
	const CameraBuffer& camera, bool imageHovered, const float* snap)
{
	auto& history = Application::Get().GetEditHistory();
	auto& world = scene.GetRegistry();
	auto* link = TryGetEnabledComponent<Engine::NavMeshLinkComponent>(world, entity);
	if (!link || !PIEManager::Get().IsEditing() || !history.Enabled() ||
		(TerrainEditor::Get() && TerrainEditor::Get()->IsSculptingActive()))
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

	if (Entity* selectedEntity = SelectionManager::Get().GetPrimarySelectedEntity())
	{
		if (Scene* scene = selectedEntity->GetScene())
		{
			auto& registry = scene->GetRegistry();
			const entt::entity handle = selectedEntity->GetEntityHandle();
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

void SceneViewportPanel::DrawLightOverlay()
{
	if (!m_ShowLightOverlay || !m_CameraController)
		return;

	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	if (!cameraBuffer.has_value())
		return;

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	if (!drawList)
		return;

	const mat4 viewProj = cameraBuffer->viewProjMatrix;
	const vec3 cameraPos = cameraBuffer->cameraPosition;

	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	if (!activeScene)
		return;

	auto view = activeScene->GetRegistry().view<LightComponent, WorldTransformComponent, FlagComponent>();
	for (auto entity : view)
	{
		const auto& light = view.get<LightComponent>(entity);
		const auto& tr = view.get<WorldTransformComponent>(entity);
		const auto& flag = view.get<FlagComponent>(entity);
		if (!IsComponentEnabled<LightComponent>(activeScene->GetRegistry(), entity) || !IsSceneOverlayVisible(flag))
			continue;

		vec3 worldPos = vec3(tr.worldMatrix[3]);
		vec3 forward = vec3(tr.worldMatrix[2]);
		if (glm::dot(forward, forward) < 0.000001f)
			forward = vec3(0.0f, 0.0f, 1.0f);
		else
			forward = glm::normalize(forward);

		ImVec2 screenPos;
		if (!WorldToViewportScreen(worldPos, viewProj, m_ImageScreenPos, m_ImageSize, screenPos))
			continue;

		ImU32 color = IM_COL32(255, 220, 80, 255);
		const char* lightIcon = ICON_FA_LIGHTBULB;
		bool drawDir = false;
		float dirLen = 1.5f;

		switch (light.LightType)
		{
		case ELightType::Directional:
			color = IM_COL32(255, 180, 0, 255);
			lightIcon = ICON_FA_SUN;
			drawDir = true;
			dirLen = 3.0f;
			break;
		case ELightType::Spot:
			color = IM_COL32(80, 220, 255, 255);
			lightIcon = ICON_FA_LOCATION_DOT;
			drawDir = true;
			dirLen = 1.8f;
			break;
		case ELightType::Sky:
			color = IM_COL32(255, 180, 0, 255);
			lightIcon = ICON_FA_CLOUD_SUN;
			drawDir = true;
			dirLen = 3.0f;
			// 하늘(엔티티의 위)에서 내려오는 빛의 방향을 표시한다.
			forward = vec3(tr.worldMatrix[1]);
			forward = glm::dot(forward, forward) < 0.000001f ? vec3(0.0f, -1.0f, 0.0f) : -glm::normalize(forward);
			break;
		case ELightType::Point:
		default:
			color = IM_COL32(255, 220, 80, 255);
			lightIcon = ICON_FA_LIGHTBULB;
			drawDir = false;
			dirLen = 1.5f;
			break;
		}

		const float dist = glm::length(worldPos - cameraPos);
		const float nearDist = 2.0f;
		const float farDist = 40.0f;
		const float nearScale = 1.9f;
		const float farScale = 0.75f;

		const float t = glm::clamp((dist - nearDist) / (farDist - nearDist), 0.0f, 1.0f);
		const float distanceScale = glm::mix(nearScale, farScale, t);

		ImFont* font = ImGui::GetFont();
		const float iconFontSize = ImGui::GetFontSize() * 1.8f * distanceScale;
		const ImVec2 iconSize = font->CalcTextSizeA(iconFontSize, FLT_MAX, 0.0f, lightIcon);

		const float fillRadius = (glm::max(iconSize.x, iconSize.y) * 0.5f + 4.0f);
		const float strokeRadius = fillRadius + 2.0f;
		const float ringThickness = glm::max(1.5f, 2.0f * distanceScale);

		drawList->AddCircleFilled(screenPos, fillRadius, IM_COL32(0, 0, 0, 140));
		drawList->AddCircle(screenPos, strokeRadius, color, 0, ringThickness);
		EditorUI::DrawCenteredGlyph(drawList, ImVec2(screenPos.x - fillRadius, screenPos.y - fillRadius),
			ImVec2(screenPos.x + fillRadius, screenPos.y + fillRadius), lightIcon, color, iconFontSize);

		if (!drawDir)
			continue;

		const float dirLenScaled = dirLen * glm::mix(0.9f, 1.35f, distanceScale);
		ImVec2 tipScreen;
		vec3 tipWorld = worldPos + forward * dirLenScaled;
		if (!WorldToViewportScreen(tipWorld, viewProj, m_ImageScreenPos, m_ImageSize, tipScreen))
			continue;

		const float lineThickness = glm::max(1.5f, 2.0f * distanceScale);
		drawList->AddLine(screenPos, tipScreen, color, lineThickness);

		ImVec2 d(tipScreen.x - screenPos.x, tipScreen.y - screenPos.y);
		float len = sqrtf(d.x * d.x + d.y * d.y);
		if (len > 0.0001f)
		{
			d.x /= len;
			d.y /= len;
			ImVec2 n(-d.y, d.x);

			const float headLen = 10.0f * distanceScale;
			const float headW = 4.0f * distanceScale;

			ImVec2 a = tipScreen;
			ImVec2 b(tipScreen.x - d.x * headLen + n.x * headW, tipScreen.y - d.y * headLen + n.y * headW);
			ImVec2 c(tipScreen.x - d.x * headLen - n.x * headW, tipScreen.y - d.y * headLen - n.y * headW);

			drawList->AddTriangleFilled(a, b, c, color);
		}
	}
}

void SceneViewportPanel::DrawCameraOverlay()
{
	if (!m_ShowCameraOverlay || !m_CameraController)
		return;

	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	if (!cameraBuffer.has_value())
		return;

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	if (!drawList)
		return;

	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	if (!activeScene)
		return;

	const mat4 editorViewProj = cameraBuffer->viewProjMatrix;
	const vec3 editorCameraPos = cameraBuffer->cameraPosition;

	const ImU32 cameraColor = IM_COL32(90, 210, 255, 255);
	const ImU32 frustumColor = IM_COL32(90, 210, 255, 200);
	const char* cameraIcon = ICON_FA_CAMERA;

	auto view = activeScene->GetRegistry().view<CameraComponent, WorldTransformComponent, FlagComponent>();
	for (auto entity : view)
	{
		if (!IsComponentEnabled<CameraComponent>(activeScene->GetRegistry(), entity)) continue;
		const auto& camera = view.get<CameraComponent>(entity);
		const auto& tr = view.get<WorldTransformComponent>(entity);
		const auto& flag = view.get<FlagComponent>(entity);
		if (!IsSceneOverlayVisible(flag))
			continue;

		const vec3 worldPos = vec3(tr.worldMatrix[3]);
		ImVec2 screenPos;
		if (!WorldToViewportScreen(worldPos, editorViewProj, m_ImageScreenPos, m_ImageSize, screenPos))
			continue;

		const float dist = glm::length(worldPos - editorCameraPos);
		const float t = glm::clamp((dist - 2.0f) / (40.0f - 2.0f), 0.0f, 1.0f);
		const float distanceScale = glm::mix(1.9f, 0.75f, t);
		const float lineThickness = glm::max(1.5f, 1.8f * distanceScale);

		ImFont* font = ImGui::GetFont();
		const float iconFontSize = ImGui::GetFontSize() * 1.7f * distanceScale;
		const ImVec2 iconSize = font->CalcTextSizeA(iconFontSize, FLT_MAX, 0.0f, cameraIcon);
		const float fillRadius = glm::max(iconSize.x, iconSize.y) * 0.5f + 4.0f;
		const float strokeRadius = fillRadius + 2.0f;

		drawList->AddCircleFilled(screenPos, fillRadius, IM_COL32(0, 0, 0, 140));
		drawList->AddCircle(screenPos, strokeRadius, cameraColor, 0, lineThickness);
		EditorUI::DrawCenteredGlyph(drawList, ImVec2(screenPos.x - fillRadius, screenPos.y - fillRadius),
			ImVec2(screenPos.x + fillRadius, screenPos.y + fillRadius), cameraIcon, cameraColor, iconFontSize);

		const float displayNear = 0.5f;
		const float displayFar = glm::clamp(dist * 0.5f, 2.0f, 20.0f);

		vec3 right = vec3(tr.worldMatrix[0]);
		vec3 up = vec3(tr.worldMatrix[1]);
		vec3 forward = vec3(tr.worldMatrix[2]);
		right = glm::dot(right, right) > 1e-6f ? glm::normalize(right) : vec3(1.0f, 0.0f, 0.0f);
		up = glm::dot(up, up) > 1e-6f ? glm::normalize(up) : vec3(0.0f, 1.0f, 0.0f);
		forward = glm::dot(forward, forward) > 1e-6f ? glm::normalize(forward) : vec3(0.0f, 0.0f, 1.0f);

		const float aspect = (std::isfinite(camera.AspectRatio) && camera.AspectRatio > 0.0f) ? camera.AspectRatio : (16.0f / 9.0f);
		float nearHalfH = 0.0f, nearHalfW = 0.0f, farHalfH = 0.0f, farHalfW = 0.0f;

		if (camera.CameraType == ECameraType::Perspective)
		{
			const float fovRad = glm::radians(camera.FOV);
			nearHalfH = glm::tan(fovRad * 0.5f) * displayNear;
			nearHalfW = nearHalfH * aspect;
			farHalfH = glm::tan(fovRad * 0.5f) * displayFar;
			farHalfW = farHalfH * aspect;
		}
		else
		{
			const float orthoH = camera.OrthographicSize * 0.5f;
			const float orthoW = orthoH * aspect;
			nearHalfH = farHalfH = orthoH;
			nearHalfW = farHalfW = orthoW;
		}

		const vec3 nearCenter = worldPos + forward * displayNear;
		const vec3 farCenter = worldPos + forward * displayFar;

		const vec3 corners[8] =
		{
			nearCenter - right * nearHalfW - up * nearHalfH,
			nearCenter + right * nearHalfW - up * nearHalfH,
			nearCenter + right * nearHalfW + up * nearHalfH,
			nearCenter - right * nearHalfW + up * nearHalfH,
			farCenter - right * farHalfW - up * farHalfH,
			farCenter + right * farHalfW - up * farHalfH,
			farCenter + right * farHalfW + up * farHalfH,
			farCenter - right * farHalfW + up * farHalfH,
		};

		const int edges[12][2] =
		{
			{ 0, 1 }, { 1, 2 }, { 2, 3 }, { 3, 0 },
			{ 4, 5 }, { 5, 6 }, { 6, 7 }, { 7, 4 },
			{ 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 },
		};

		for (int i = 0; i < 12; ++i)
		{
			DrawViewportLineIfVisible(drawList, corners[edges[i][0]], corners[edges[i][1]], editorViewProj, m_ImageScreenPos, m_ImageSize, frustumColor, lineThickness);
		}

		ImVec2 farCenterScreen;
		if (WorldToViewportScreen(farCenter, editorViewProj, m_ImageScreenPos, m_ImageSize, farCenterScreen))
			drawList->AddLine(screenPos, farCenterScreen, cameraColor, lineThickness);
	}
}

void SceneViewportPanel::DrawVolumeOverlay()
{
	if (!m_ShowVolumeOverlay || !m_CameraController)
		return;

	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	ImFont* font = ImGui::GetFont();
	if (!cameraBuffer.has_value() || !drawList || !activeScene || !font)
		return;

	auto& registry = activeScene->GetRegistry();
	// 꺼진 것도 다시 켤 수 있게 흐린 색으로 그리고 고를 수 있게 둔다(PickOverlayEntity와 같은 조건).
	const auto drawIcon = [&](const mat4& worldMatrix, bool enabled, ImU32 color, const char* icon)
		{
			const vec3 worldPos = vec3(worldMatrix[3]);
			ImVec2 screenPos;
			if (!WorldToViewportScreen(worldPos, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, screenPos))
				return;

			const ImU32 ringColor = enabled ? color : IM_COL32(120, 120, 130, 255);
			const float dist = glm::length(worldPos - cameraBuffer->cameraPosition);
			const float distanceScale = glm::mix(1.9f, 0.75f, glm::clamp((dist - 2.0f) / (40.0f - 2.0f), 0.0f, 1.0f));
			const float iconFontSize = ImGui::GetFontSize() * 1.6f * distanceScale;
			const ImVec2 iconSize = font->CalcTextSizeA(iconFontSize, FLT_MAX, 0.0f, icon);
			const float fillRadius = glm::max(iconSize.x, iconSize.y) * 0.5f + 4.0f;

			drawList->AddCircleFilled(screenPos, fillRadius, IM_COL32(0, 0, 0, 140));
			drawList->AddCircle(screenPos, fillRadius + 2.0f, ringColor, 0, glm::max(1.5f, 2.0f * distanceScale));
			EditorUI::DrawCenteredGlyph(drawList, ImVec2(screenPos.x - fillRadius, screenPos.y - fillRadius),
				ImVec2(screenPos.x + fillRadius, screenPos.y + fillRadius), icon, ringColor, iconFontSize);
		};

	auto decals = registry.view<Engine::DecalComponent, WorldTransformComponent, FlagComponent>();
	for (auto entity : decals)
	{
		if (IsSceneOverlayVisible(decals.get<FlagComponent>(entity)))
			drawIcon(decals.get<WorldTransformComponent>(entity).worldMatrix, IsComponentEnabled<Engine::DecalComponent>(registry, entity),
				IM_COL32(190, 90, 240, 255), ICON_FA_STAMP);
	}
	auto volumes = registry.view<Engine::ProbeGIVolumeComponent, WorldTransformComponent, FlagComponent>();
	for (auto entity : volumes)
	{
		if (IsSceneOverlayVisible(volumes.get<FlagComponent>(entity)))
			drawIcon(volumes.get<WorldTransformComponent>(entity).worldMatrix, IsComponentEnabled<Engine::ProbeGIVolumeComponent>(registry, entity),
				IM_COL32(110, 230, 140, 255), ICON_FA_CUBES_STACKED);
	}
}

void SceneViewportPanel::DrawSelectionLocked()
{
	// 선택 잠금 상태인지 확인
	if (SelectionManager::Get().IsPrimarySelectionLocked())
	{
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		if (!drawList) return;
		// ─── 1. 위치 계산 (좌측 하단) ───
		float padding = 15.0f; // 여백
		float fontSize = ImGui::GetFontSize();

		// 위치: 이미지 왼쪽 끝 + 패딩, 이미지 아래쪽 끝 - 패딩 - 글자 높이
		ImVec2 textPos = ImVec2(
			m_ImageScreenPos.x + padding,
			m_ImageScreenPos.y + m_ImageSize.y - padding - fontSize
		);
		// ─── 2. 가독성을 위한 그림자/배경 (선택 사항) ───
		// 검은색 그림자를 살짝 깔아주면 밝은 배경에서도 잘 보입니다.
		drawList->AddText(ImVec2(textPos.x + 1, textPos.y + 1), IM_COL32(0, 0, 0, 200),
			LOCAL_CSTR("Viewport.SelectionLocked"));
		// ─── 3. 초록색 텍스트 출력 ───
		// 밝은 초록색 (Green)
		ImU32 textColor = IM_COL32(50, 255, 50, 255);
		drawList->AddText(textPos, textColor, LOCAL_CSTR("Viewport.SelectionLocked"));
	}
}
#pragma endregion

#pragma region Rendering
bool SceneViewportPanel::SyncPostProcess(Scene& scene, entt::entity entity, const PostProcessComponent& source)
{
	const auto restoreRequest = m_PostProcessChain.TakeSceneRestoreRequest();
	const bool restoreRequested = restoreRequest &&
		restoreRequest->TargetScene == &scene && restoreRequest->TargetEntity == entity;

	if (restoreRequest && !restoreRequested)
	{
		m_PostProcessChain.CompleteSceneRestore(false);

		NotificationManager::Get().AddNotification(LOCAL("PostProcess.MenuTitle"),
			LOCAL("PostProcess.RestoreUnavailable"), ELogLevel::Warn);
	}

	const bool unchanged = !restoreRequested &&
		m_LastBoundScene == &scene && m_LastPostProcessEntity == entity &&
		m_LastPostProcessPreset == source.PresetName && m_LastPostProcessSettings == source.PipelineSettings;

	if (unchanged)
		return m_PostProcessStateUsable;

	m_LastBoundScene = &scene;
	m_LastPostProcessEntity = entity;
	m_LastPostProcessPreset = source.PresetName;
	m_LastPostProcessSettings = source.PipelineSettings;

	EDITOR_LOG_INFO("Post-process source: scene={}, preset={}, inlineBytes={}",
		Engine::Unicode::WideToUtf8(scene.GetName()), source.PresetName, source.PipelineSettings.size());

	const auto notifyFailure = [this, restoreRequested]
		{
			if (restoreRequested)
				m_PostProcessChain.CompleteSceneRestore(false);

			const char* key = m_PostProcessStateUsable
				? "PostProcess.ApplyFailed" : "PostProcess.RestoreFailed";

			NotificationManager::Get().AddNotification(LOCAL("PostProcess.MenuTitle"), LOCAL(key), ELogLevel::Error);
		};

	auto& pipeline = m_PostProcessChain.GetPipeline();
	const bool hadUsableState = m_PostProcessStateUsable;
	std::string previousSettings;

	if (m_DefaultPostProcessSettings.empty() ||
		(hadUsableState && !pipeline.SaveToString(previousSettings)))
	{
		EDITOR_LOG_ERROR("Post-process settings backup is unavailable: {}", Engine::Unicode::WideToUtf8(m_Name));
		notifyFailure();
		return m_PostProcessStateUsable;
	}

	bool applied = pipeline.LoadFromString(m_DefaultPostProcessSettings);

	if (applied && !source.PipelineSettings.empty())
	{
		applied = pipeline.LoadFromString(source.PipelineSettings);
	}
	else if (applied && !source.PresetName.empty())
	{
		const auto path = Engine::Unicode::Utf8ToWide("Resources/Config/PostProcess/Presets/" + source.PresetName + ".json");
		applied = pipeline.LoadFromFile(path);
	}

	if (applied)
	{
		std::string actualSettings;

		if (pipeline.SaveToString(actualSettings))
			EDITOR_LOG_INFO("Post-process applied settings: {}", actualSettings);

		m_PostProcessStateUsable = true;
		if (restoreRequested)
		{
			m_PostProcessChain.CompleteSceneRestore(true);

			NotificationManager::Get().AddNotification(LOCAL("PostProcess.MenuTitle"),
				LOCAL("PostProcess.SceneRestored"), ELogLevel::Info);
		}

		return true;
	}

	m_PostProcessStateUsable = hadUsableState && pipeline.LoadFromString(previousSettings);

	EDITOR_LOG_ERROR("Post-process apply failed: viewport={}, preset={}, restored={}",
		Engine::Unicode::WideToUtf8(m_Name), source.PresetName, m_PostProcessStateUsable);

	notifyFailure();
	return m_PostProcessStateUsable;
}

void SceneViewportPanel::SubmitPostProcessPass(f32 dt, uint32& slot, std::wstring& currentRT)
{
	// 다른 씬의 자동 노출 등 이전 프레임 값을 이어 쓰지 않는다.
	m_PostProcessChain.GetPipeline().SetHistoryScene(SceneManager::Get().GetCurrentScene());
	if (Scene* activeScene = SceneManager::Get().GetCurrentScene())
	{
		auto view = activeScene->GetRegistry().view<PostProcessComponent>();

		for (auto [entity, source] : view.each())
		{
			if (!IsComponentEnabled<PostProcessComponent>(activeScene->GetRegistry(), entity))
				continue;

			if (SyncPostProcess(*activeScene, entity, source))
				currentRT = m_PostProcessChain.ExecuteChain(dt, currentRT, m_Pipeline.UsesFXAA());

			return;
		}
	}

	const bool wasDefaultState = (m_LastBoundScene == nullptr && m_LastPostProcessEntity == entt::null);
	if (!wasDefaultState)
	{
		m_LastBoundScene = nullptr;
		m_LastPostProcessEntity = entt::null;
		m_LastPostProcessPreset.clear();
		m_LastPostProcessSettings.clear();
		if (!m_DefaultPostProcessSettings.empty())
			m_PostProcessStateUsable = m_PostProcessChain.GetPipeline().LoadFromString(m_DefaultPostProcessSettings);
	}

	if (m_PostProcessChain.TakeSceneRestoreRequest())
	{
		m_PostProcessChain.CompleteSceneRestore(false);
		NotificationManager::Get().AddNotification(LOCAL("PostProcess.MenuTitle"), LOCAL("PostProcess.RestoreUnavailable"), ELogLevel::Warn);
	}

	// 씬에 활성화된 PostProcessComponent가 없더라도, 선형 HDR 버퍼의 안전한 변환을 위해 기본 톤매핑 체인을 실행
	if (m_PostProcessStateUsable)
		currentRT = m_PostProcessChain.ExecuteChain(dt, currentRT, m_Pipeline.UsesFXAA());
}
void SceneViewportPanel::SubmitUIOverlayPass(const wstring& currentRT)
{
	RenderPassManager::Get().GetRenderPassByID(m_UIOverlayPassID)->SetColorAttachments({ currentRT });
}
#pragma endregion

#pragma region Inputs
void SceneViewportPanel::CapturePickingRequest(bool imageHovered)
{
	if (TerrainEditor::Get() && TerrainEditor::Get()->IsSculptingActive()) return;
	if (!imageHovered || !InputManager::Get().IsMouseButtonDown(EMouseButton::Left) || !ImGui::IsWindowHovered() ||
		ImGui::IsAnyItemActive() || ImGuizmo::IsOver() || ImGuizmo::IsUsing() ||
		ImViewGuizmo::IsOver() || ImViewGuizmo::IsUsing() ||
		InputManager::Get().IsMouseButtonPressed(EMouseButton::Right) || SelectionManager::Get().IsPrimarySelectionLocked()) return;
	const auto screenMouse = InputManager::Get().GetScreenMousePosition();
	const ImVec2 mouse(screenMouse.x, screenMouse.y);
	vec2 uv;
	if (!PickingManager::TryGetViewportUV(vec2(mouse.x, mouse.y), vec2(m_ImageScreenPos.x, m_ImageScreenPos.y),
		vec2(m_ImageSize.x, m_ImageSize.y), uv)) return;
	if (Entity* overlayEntity = PickOverlayEntity(mouse))
	{
		m_PickingRequest.pending = false;
		auto& selection = SelectionManager::Get();
		if (InputManager::Get().IsCtrlPressed())
			selection.AddToEntitySelection(overlayEntity);
		else
			selection.SetSelectedEntity(overlayEntity);
		return;
	}
	auto* target = RenderTargetManager::Get().GetRenderTarget(m_Name + L"_GBuffer_Position");
	if (!target || !target->GetTexture()) return;
	PickingRequest request;
	request.additive = InputManager::Get().IsCtrlPressed();
	request.mode = m_PickingMode;
	request.uv = uv;
	request.frameSerial = PickingManager::Get().GetPickingFrameSerial();
	request.width = target->GetWidth();
	request.height = target->GetHeight();
	if (request.mode == EScenePickingMode::RayBounds && !ScreenPosToRay(mouse, request.ray, request.maxDistance))
		return;
	request.pending = true;
	m_PickingRequest = request;
}

void SceneViewportPanel::ProcessPickingRequest()
{
	if (!m_PickingRequest.pending) return;
	const PickingRequest request = m_PickingRequest;
	m_PickingRequest.pending = false;
	auto& selection = SelectionManager::Get();
	if (selection.IsPrimarySelectionLocked()) return;
	auto& picking = PickingManager::Get();
	Entity* picked = nullptr;
	if (request.mode == EScenePickingMode::GPUId)
	{
		if (request.frameSerial != picking.GetCompletedPickingFrameSerial() ||
			!picking.HasPickingPass(m_GeometryPassID)) return;
		auto* target = RenderTargetManager::Get().GetRenderTarget(m_Name + L"_GBuffer_Position");
		if (!target || !target->GetTexture() || target->GetWidth() != request.width ||
			target->GetHeight() != request.height || request.width == 0 || request.height == 0) return;
		const uint32 x = glm::min(static_cast<uint32>(request.uv.x * request.width), request.width - 1);
		const uint32 y = glm::min(static_cast<uint32>(request.uv.y * request.height), request.height - 1);
		vec4 pixel(0.0f);
		if (Renderer::Get().GetRHI()->ReadTexturePixel(target->GetTexture(), x, y, pixel) != EResult::Success)
		{
			EDITOR_LOG_ERROR("Scene viewport ID picking: pixel download failed.");
			return;
		}
		if (!std::isfinite(pixel.a) || pixel.a < 0.0f || pixel.a > 16777215.0f || std::floor(pixel.a) != pixel.a)
			return;
		const uint32 pickingId = static_cast<uint32>(pixel.a);
		const auto subobject = picking.ResolvePickingSubobject(pickingId);
		if (subobject && subobject->source == entt::type_hash<TerrainComponent>::value())
		{
			selection.SelectFoliage(subobject->entity, subobject->index, subobject->revision, request.additive);
			return;
		}
		picked = picking.ResolvePickingEntity(pickingId);
		if (pixel.a != 0.0f && !picked) return;
	}
	else
	{
		picked = picking.PickEntityByRay(request.ray, request.maxDistance);
	}
	if (request.additive)
	{
		if (picked) selection.AddToEntitySelection(picked);
	}
	else
	{
		selection.SetSelectedEntity(picked);
	}
}

bool SceneViewportPanel::ScreenPosToRay(const ImVec2& mousePos, Engine::Ray& ray, float& maxDistance)
{
	if (!m_CameraController) return false;
	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	if (!cameraBuffer.has_value()) return false;
	vec2 uv;
	if (!PickingManager::TryGetViewportUV(vec2(mousePos.x, mousePos.y), vec2(m_ImageScreenPos.x, m_ImageScreenPos.y),
		vec2(m_ImageSize.x, m_ImageSize.y), uv)) return false;
	return PickingManager::TryBuildRay(cameraBuffer->invViewProjMatrix, uv, ray, &maxDistance);
}
Entity* SceneViewportPanel::PickOverlayEntity(const ImVec2& mousePos) const
{
	if ((!m_ShowLightOverlay && !m_ShowCameraOverlay && !m_ShowVolumeOverlay) || !m_CameraController) return nullptr;
	const std::optional<CameraBuffer> cameraBuffer = const_cast<SceneViewportPanel*>(this)->GetActiveCameraBuffer();
	if (!cameraBuffer.has_value()) return nullptr;
	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	if (!activeScene) return nullptr;
	ImFont* font = ImGui::GetFont();
	if (!font) return nullptr;
	const mat4 viewProj = cameraBuffer->viewProjMatrix;
	const vec3 cameraPos = cameraBuffer->cameraPosition;
	const float baseFontSize = ImGui::GetFontSize();
	auto& registry = activeScene->GetRegistry();
	Entity* closestEntity = nullptr;
	float closestCameraDist = FLT_MAX;
	const auto testOverlayIcon = [&](entt::entity handle, const mat4& worldMatrix, const char* icon, float fontScale)
		{
			const vec3 worldPos = vec3(worldMatrix[3]);
			ImVec2 screenPos{};
			if (!WorldToViewportScreen(worldPos, viewProj, m_ImageScreenPos, m_ImageSize, screenPos)) return;
			const float dist = glm::length(worldPos - cameraPos);
			const float t = glm::clamp((dist - 2.0f) / (40.0f - 2.0f), 0.0f, 1.0f);
			const float distanceScale = glm::mix(1.9f, 0.75f, t);
			const float iconFontSize = baseFontSize * fontScale * distanceScale;
			const ImVec2 iconSize = font->CalcTextSizeA(iconFontSize, FLT_MAX, 0.0f, icon);
			const float strokeRadius = glm::max(iconSize.x, iconSize.y) * 0.5f + 6.0f;
			const float dx = mousePos.x - screenPos.x;
			const float dy = mousePos.y - screenPos.y;
			if ((dx * dx + dy * dy) <= (strokeRadius * strokeRadius) && dist < closestCameraDist)
			{
				if (Entity* candidate = activeScene->FindEntity(handle))
				{
					closestEntity = candidate;
					closestCameraDist = dist;
				}
			}
		};
	if (m_ShowLightOverlay)
	{
		auto view = registry.view<LightComponent, WorldTransformComponent, FlagComponent>();
		for (auto entity : view)
		{
			const auto& light = view.get<LightComponent>(entity);
			const auto& tr = view.get<WorldTransformComponent>(entity);
			const auto& flag = view.get<FlagComponent>(entity);
			if (!IsComponentEnabled<LightComponent>(registry, entity) || !IsSceneOverlayVisible(flag))
				continue;
			const char* lightIcon = ICON_FA_LIGHTBULB;
			switch (light.LightType)
			{
			case ELightType::Directional: lightIcon = ICON_FA_SUN; break;
			case ELightType::Spot: lightIcon = ICON_FA_LOCATION_DOT; break;
			case ELightType::Sky: lightIcon = ICON_FA_CLOUD_SUN; break;
			case ELightType::Point:
			default: lightIcon = ICON_FA_LIGHTBULB; break;
			}
			testOverlayIcon(entity, tr.worldMatrix, lightIcon, 1.8f);
		}
	}
	if (m_ShowCameraOverlay)
	{
		auto view = registry.view<CameraComponent, WorldTransformComponent, FlagComponent>();
		for (auto entity : view)
		{
			const auto& tr = view.get<WorldTransformComponent>(entity);
			const auto& flag = view.get<FlagComponent>(entity);
			if (!IsSceneOverlayVisible(flag))
				continue;
			if (!IsComponentEnabled<CameraComponent>(registry, entity)) continue;
			testOverlayIcon(entity, tr.worldMatrix, ICON_FA_CAMERA, 1.7f);
		}
	}
	if (m_ShowVolumeOverlay)
	{
		// DrawVolumeOverlay와 같은 조건. 꺼진 것도 고를 수 있다.
		auto decals = registry.view<Engine::DecalComponent, WorldTransformComponent, FlagComponent>();
		for (auto entity : decals)
		{
			if (IsSceneOverlayVisible(decals.get<FlagComponent>(entity)))
				testOverlayIcon(entity, decals.get<WorldTransformComponent>(entity).worldMatrix, ICON_FA_STAMP, 1.6f);
		}
		auto volumes = registry.view<Engine::ProbeGIVolumeComponent, WorldTransformComponent, FlagComponent>();
		for (auto entity : volumes)
		{
			if (IsSceneOverlayVisible(volumes.get<FlagComponent>(entity)))
				testOverlayIcon(entity, volumes.get<WorldTransformComponent>(entity).worldMatrix, ICON_FA_CUBES_STACKED, 1.6f);
		}
	}
	return closestEntity;
}
#pragma endregion

std::optional<CameraBuffer> SceneViewportPanel::GetActiveCameraBuffer()
{
	return m_CameraController ? m_CameraController->GetCameraBuffer() : std::nullopt;
}

void SceneViewportPanel::DrawTerrainAttributeOverlay(const Engine::TerrainComponent& terrain, const glm::mat4& worldMatrix)
{
	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	uint32 axisCount = 0;
	std::size_t sampleCount = 0;
	if (!cameraBuffer || !Engine::TerrainUtility::TryGetGridLayout(terrain.Resolution, axisCount, sampleCount) ||
		terrain.AttributeData.size() != sampleCount || terrain.HeightData.size() != sampleCount)
		return;

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const float stepX = terrain.Width / static_cast<float>(terrain.Resolution);
	const float stepZ = terrain.Length / static_cast<float>(terrain.Resolution);
	const float halfW = terrain.Width * 0.5f;
	const float halfL = terrain.Length * 0.5f;
	for (std::size_t index = 0; index < sampleCount; ++index)
	{
		const uint8 attribute = terrain.AttributeData[index];
		if (attribute == static_cast<uint8>(Engine::ETerrainAttribute::None)) continue;
		const float x = static_cast<float>(index % axisCount) * stepX - halfW;
		const float z = static_cast<float>(index / axisCount) * stepZ - halfL;
		// 높이는 셰이더와 같이 0~1 값에 MaxHeight를 곱한다. 지면에 가려지지 않게 살짝 띄운다.
		const glm::vec3 world = glm::vec3(worldMatrix * glm::vec4(x, terrain.HeightData[index] * terrain.MaxHeight + 0.05f, z, 1.0f));
		ImVec2 screen{};
		if (!WorldToViewportScreen(world, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, screen)) continue;
		ImU32 color = IM_COL32(255, 70, 60, 220);
		if (attribute == static_cast<uint8>(Engine::ETerrainAttribute::Water)) color = IM_COL32(60, 140, 255, 220);
		else if (attribute == static_cast<uint8>(Engine::ETerrainAttribute::Hole)) color = IM_COL32(180, 70, 255, 220);
		drawList->AddCircleFilled(screen, 3.0f, color);
	}
}

namespace
{
	using TerrainTileBefore = std::vector<std::pair<entt::entity, Engine::TerrainComponent>>;

	// 스트로크에서 처음 바뀌기 전의 타일 지형을 Undo용으로 복사해 둔다.
	void RememberTileBefore(const entt::registry& registry, entt::entity tile, TerrainTileBefore& before)
	{
		if (std::ranges::none_of(before, [tile](const auto& entry) { return entry.first == tile; }))
			before.emplace_back(tile, registry.get<Engine::TerrainComponent>(tile));
	}

	struct TerrainBrushTargets
	{
		std::vector<entt::entity> Tiles;      // 레이캐스트할 지형(랜드스케이프면 켜진 타일 전부)
		entt::entity Landscape = entt::null;  // 영역 경로로 편집할 랜드스케이프. null이면 맞은 지형 하나만 편집한다
		glm::mat4 LandscapeWorld{ 1.0f };
		glm::mat4 ToLandscapeLocal{ 1.0f };
		glm::vec3 LandscapeCenterLocal{ 0.0f };
	};

	// R2-3: 대상이 랜드스케이프 타일이면 같은 랜드스케이프의 타일 전체를 브러시 대상으로 삼는다.
	TerrainBrushTargets CollectTerrainBrushTargets(entt::registry& registry, entt::entity target)
	{
		TerrainBrushTargets out;
		const entt::entity landscape = Engine::TerrainUtility::FindOwningLandscape(registry, target);
		const auto* hierarchy = landscape != entt::null ? registry.try_get<Engine::HierarchyComponent>(landscape) : nullptr;
		if (!hierarchy)
		{
			out.Tiles.push_back(target);
			return out;
		}
		for (const entt::entity child : hierarchy->children)
			if (registry.valid(child) && TryGetEnabledComponent<Engine::TerrainComponent>(registry, child) && registry.all_of<Engine::WorldTransformComponent>(child))
				out.Tiles.push_back(child);

		// R5-2: ScatterLandscapeRegion이 활성 편집 레이어 델타를 지원하므로 랜드스케이프 영역 경로를 그대로 사용한다.
		const auto* transform = registry.try_get<Engine::WorldTransformComponent>(landscape);
		const auto* settings = registry.try_get<Engine::LandscapeComponent>(landscape);
		if (transform && settings && !out.Tiles.empty())
		{
			out.Landscape = landscape;
			out.LandscapeWorld = transform->worldMatrix;
			out.ToLandscapeLocal = glm::inverse(transform->worldMatrix);
			// R2-4: 랜드스케이프 타일 격자 범위의 정중앙을 대칭 중심으로 쓴다.
			int32 minTX = (std::numeric_limits<int32>::max)(), maxTX = std::numeric_limits<int32>::lowest();
			int32 minTZ = (std::numeric_limits<int32>::max)(), maxTZ = std::numeric_limits<int32>::lowest();
			for (const entt::entity tile : out.Tiles)
			{
				const auto& t = registry.get<Engine::TerrainComponent>(tile);
				minTX = (std::min)(minTX, t.TileX);
				maxTX = (std::max)(maxTX, t.TileX);
				minTZ = (std::min)(minTZ, t.TileZ);
				maxTZ = (std::max)(maxTZ, t.TileZ);
			}
			out.LandscapeCenterLocal = glm::vec3(
				static_cast<float>(minTX + maxTX) * 0.5f * settings->TileWidth,
				0.0f,
				static_cast<float>(minTZ + maxTZ) * 0.5f * settings->TileLength);
		}
		return out;
	}

	// 랜드스케이프 로컬 범위 [minLocal, maxLocal]에 reach와 이웃 한 칸을 더한 정점 영역을 모아 op를 적용하고 타일에 나눠 쓴다.
	template <typename Op>
	bool ApplyLandscapeDab(entt::registry& registry, entt::entity landscape, const glm::vec3& minLocal, const glm::vec3& maxLocal,
		float reach, Engine::ETerrainRegionChannels channels, TerrainTileBefore& before, Op&& op)
	{
		const auto& settings = registry.get<Engine::LandscapeComponent>(landscape);
		if (!(settings.TileWidth > 0.0f) || !(settings.TileLength > 0.0f) || settings.TileResolution == 0) return false;
		const float resolution = static_cast<float>(settings.TileResolution);
		const float x0 = ((minLocal.x - reach) / settings.TileWidth + 0.5f) * resolution;
		const float x1 = ((maxLocal.x + reach) / settings.TileWidth + 0.5f) * resolution;
		const float z0 = ((minLocal.z - reach) / settings.TileLength + 0.5f) * resolution;
		const float z1 = ((maxLocal.z + reach) / settings.TileLength + 0.5f) * resolution;
		// 정수 변환 전에 비정상 좌표를 거른다. 실제 크기 제한은 GatherLandscapeRegion이 한다.
		for (const float v : { x0, x1, z0, z1 })
			if (!(std::abs(v) < 1.0e8f)) return false;

		static Engine::TerrainRegionBuffer regionBuffer;
		if (!Engine::TerrainUtility::GatherLandscapeRegion(registry, landscape, static_cast<int32>(std::floor(x0)) - 1, static_cast<int32>(std::floor(z0)) - 1,
			static_cast<int32>(std::ceil(x1)) + 1, static_cast<int32>(std::ceil(z1)) + 1, regionBuffer, channels) || !op(regionBuffer))
			return false;
		for (const entt::entity tile : regionBuffer.Tiles)
			RememberTileBefore(registry, tile, before);
		return Engine::TerrainUtility::ScatterLandscapeRegion(registry, regionBuffer) > 0;
	}
}

void SceneViewportPanel::HandleTerrainSculpting(bool imageHovered)
{
	auto* terrainEditor = TerrainEditor::Get();
	const bool canSculpt = terrainEditor && terrainEditor->IsSculptingActive() && imageHovered;

	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	Entity* targetEntity = terrainEditor ? terrainEditor->GetTargetTerrainEntity() : nullptr;

	// 1. 마우스 좌클릭을 떼었을 때 (Stroke 종료): Undo/Redo 히스토리에 단일 작업으로 등록
	if (m_IsSculptStrokeActive && !InputManager::Get().IsMouseButtonPressed(EMouseButton::Left))
	{
		if (m_IsRampDragging && activeScene && targetEntity && targetEntity->GetScene() == activeScene && terrainEditor)
		{
			auto& reg = activeScene->GetRegistry();
			const entt::entity rampEntity = targetEntity->GetEntityHandle();
			auto* rampTerrain = TryGetEnabledComponent<Engine::TerrainComponent>(reg, rampEntity);
			auto* rampTransform = reg.try_get<Engine::WorldTransformComponent>(rampEntity);
			const auto& brush = terrainEditor->GetBrushParams();
			const TerrainBrushTargets brushTargets = rampTerrain ? CollectTerrainBrushTargets(reg, rampEntity) : TerrainBrushTargets{};
			if (brushTargets.Landscape != entt::null)
			{
				const glm::vec3 a = glm::vec3(brushTargets.ToLandscapeLocal * glm::vec4(m_RampStartWorldPos, 1.0f));
				const glm::vec3 b = glm::vec3(brushTargets.ToLandscapeLocal * glm::vec4(m_RampEndWorldPos, 1.0f));
				// shortcut: 경사로 영역이 타일 16개 분량을 넘으면 GatherLandscapeRegion이 거부해 적용되지 않는다. 긴 경사로가 필요해지면 구간을 나눠 적용한다.
				if (ApplyLandscapeDab(reg, brushTargets.Landscape, glm::min(a, b), glm::max(a, b), brush.Radius, Engine::ETerrainRegionChannels::Heights, m_SculptTileBefore,
					[&](Engine::TerrainRegionBuffer& region) { return Engine::TerrainUtility::ApplyRamp(region, a, b, brush.Radius, brush.Falloff); }))
					m_SculptModified = true;
			}
			else if (rampTerrain && rampTransform)
			{
				RememberTileBefore(reg, rampEntity, m_SculptTileBefore);
				if (Engine::TerrainUtility::ApplyRamp(*rampTerrain, m_RampStartWorldPos, m_RampEndWorldPos, rampTransform->worldMatrix, brush.Radius, brush.Falloff))
					m_SculptModified = true;
			}
		}
		m_IsRampDragging = false;

		if (m_SculptModified && activeScene && targetEntity && targetEntity->GetScene() == activeScene)
		{
			auto& reg = activeScene->GetRegistry();
			std::erase_if(m_SculptTileBefore, [&](const auto& entry) { return !reg.valid(entry.first) || !reg.all_of<Engine::TerrainComponent>(entry.first); });
			std::vector<entt::entity> targets;
			for (const auto& entry : m_SculptTileBefore) targets.push_back(entry.first);
			// L4-1: 인접 타일 심 동기화는 안전장치로 유지한다(R2-5).
			for (const entt::entity tile : targets)
			{
				Engine::TerrainUtility::SyncSceneTerrainSeams(reg, tile);
				// 드래그 중 지연시킨 식생 재스냅을 스트로크 종료 시 한 번만 실행한다.
				if (auto* t = reg.try_get<Engine::TerrainComponent>(tile)) t->IsFoliageDirty = true;
			}
			// 건드린 타일에 처음 값을 잠시 넣어 before를 찍고, 다시 바꿔 현재 값으로 after를 찍는다.
			const auto swapBefore = [&]
				{
					for (auto& [tile, terrain] : m_SculptTileBefore)
						std::swap(reg.get<Engine::TerrainComponent>(tile), terrain);
				};
			swapBefore();
			SceneEditSnapshot before = SceneEditSnapshot::Capture(*activeScene, targets);
			swapBefore();
			SceneEditSnapshot after = SceneEditSnapshot::Capture(*activeScene, targets);
			const char* labelKey = "TerrainEditor.Sculpt";
			if (terrainEditor && terrainEditor->GetTool() == ETerrainTool::Paint) labelKey = "TerrainEditor.PaintTool";
			else if (terrainEditor && terrainEditor->GetTool() == ETerrainTool::Attribute) labelKey = "TerrainEditor.AttributeTool";
			else if (terrainEditor && terrainEditor->GetTool() == ETerrainTool::Water) labelKey = "TerrainEditor.WaterTool";
			Application::Get().GetEditHistory().Record(std::move(before), std::move(after), LOCAL(labelKey));
		}
		m_IsSculptStrokeActive = false;
		m_SculptModified = false;
		m_HasLastSculptDab = false;
		m_SculptTileBefore.clear();
	}

	if (!canSculpt || !activeScene || !targetEntity || targetEntity->GetScene() != activeScene)
	{
		return;
	}

	auto& registry = activeScene->GetRegistry();
	const entt::entity targetHandle = targetEntity->GetEntityHandle();
	auto* targetTransform = registry.try_get<Engine::WorldTransformComponent>(targetHandle);
	if (!TryGetEnabledComponent<Engine::TerrainComponent>(registry, targetHandle) || !targetTransform) return;
	const TerrainBrushTargets brushTargets = CollectTerrainBrushTargets(registry, targetHandle);

	// 속성 페인트 중에는 보이지 않는 속성 맵을 정점 점으로 보여준다(이동 불가 빨강, 물 파랑). 커서 위치와 무관하게 그린다.
	if (terrainEditor->GetTool() == ETerrainTool::Attribute)
		for (const entt::entity tile : brushTargets.Tiles)
			DrawTerrainAttributeOverlay(registry.get<Engine::TerrainComponent>(tile), registry.get<Engine::WorldTransformComponent>(tile).worldMatrix);

	Engine::Ray ray;
	float maxDist = 1000.0f;
	const auto screenMouse = InputManager::Get().GetScreenMousePosition();
	const ImVec2 mousePos(screenMouse.x, screenMouse.y);
	if (!ScreenPosToRay(mousePos, ray, maxDist)) return;

	// R2-3: 랜드스케이프의 모든 타일에 레이캐스트해 가장 가까운 면을 쓴다.
	Engine::HitResult hitResult;
	entt::entity hitTile = entt::null;
	float hitDistance = 0.0f;
	for (const entt::entity tile : brushTargets.Tiles)
	{
		const auto& tileComp = registry.get<Engine::TerrainComponent>(tile);
		const auto& tileWorld = registry.get<Engine::WorldTransformComponent>(tile).worldMatrix;
		Engine::HitResult tileHit;
		if (Engine::Collision::Raycast(ray, tileComp, tileWorld, tileHit, maxDist))
		{
			const float distance = glm::length(tileHit.point - ray.origin);
			if (hitTile == entt::null || distance < hitDistance)
			{
				hitResult = tileHit;
				hitTile = tile;
				hitDistance = distance;
			}
		}
		// 수면 페인트 도구일 때는 이미 차오른 물 표면도 함께 레이캐스트해 커서와 브러시 중심을 맞춘다.
		if (terrainEditor->GetTool() == ETerrainTool::Water)
		{
			const auto checkWaterMesh = [&](const Engine::Mesh* waterMesh)
				{
					if (!waterMesh) return;
					Engine::HitResult waterHit;
					if (!Engine::Collision::Raycast(ray, *waterMesh, tileWorld, waterHit, maxDist)) return;
					const float distance = glm::length(waterHit.point - ray.origin);
					if (hitTile == entt::null || distance < hitDistance)
					{
						hitResult = waterHit;
						hitTile = tile;
						hitDistance = distance;
					}
				};
			checkWaterMesh(tileComp.SingleWaterMesh.get());
			for (const auto& chunk : tileComp.Chunks)
				if (chunk.IsLoaded) checkWaterMesh(chunk.WaterMesh.get());
		}
	}
	if (hitTile == entt::null) return;
	auto* terrain = &registry.get<Engine::TerrainComponent>(hitTile);
	auto* transform = &registry.get<Engine::WorldTransformComponent>(hitTile);

	// 랜드스케이프면 맞은 위치(와 랜드스케이프 중심 대칭 위치)마다 영역을 모아 적용하고, 아니면 맞은 지형 하나에 적용한다.
	const auto applyDab = [&](float reach, Engine::ETerrainRegionChannels channels, bool mirrorX, bool mirrorZ, const auto& regionOp, const auto& terrainOp) -> bool
		{
			if (brushTargets.Landscape == entt::null)
			{
				RememberTileBefore(registry, hitTile, m_SculptTileBefore);
				return terrainOp(*terrain, transform->worldMatrix);
			}
			const glm::vec3 local = glm::vec3(brushTargets.ToLandscapeLocal * glm::vec4(hitResult.point, 1.0f));
			const glm::vec3 pivot = brushTargets.LandscapeCenterLocal;
			glm::vec3 centers[4];
			uint32 centerCount = 0;
			centers[centerCount++] = local;
			if (mirrorX) centers[centerCount++] = glm::vec3(2.0f * pivot.x - local.x, local.y, local.z);
			if (mirrorZ) centers[centerCount++] = glm::vec3(local.x, local.y, 2.0f * pivot.z - local.z);
			if (mirrorX && mirrorZ) centers[centerCount++] = glm::vec3(2.0f * pivot.x - local.x, local.y, 2.0f * pivot.z - local.z);
			bool modified = false;
			for (uint32 i = 0; i < centerCount; ++i)
			{
				const glm::vec3 center = centers[i];
				modified |= ApplyLandscapeDab(registry, brushTargets.Landscape, center, center, reach, channels, m_SculptTileBefore,
					[&](Engine::TerrainRegionBuffer& region) { return regionOp(region, center); });
			}
			return modified;
		};

	auto& input = InputManager::Get();
	const bool altHeld = input.IsAltPressed();
	const bool shiftHeld = input.IsShiftPressed();
	const bool ctrlHeld = input.IsCtrlPressed();

	// 2. 표면 투영 3D 브러시 데칼 그리기 (L7-2: 지형 기복 밀착 투영 + 회전 방향 표시 + 대칭 미러 프리뷰)
	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	if (cameraBuffer.has_value())
	{
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const auto& brushParams = terrainEditor->GetBrushParams();
		const float radius = (terrainEditor->GetTool() == ETerrainTool::CopyPaste && terrainEditor->GetRegionStamp().IsValid())
			? terrainEditor->GetRegionStamp().Radius : brushParams.Radius;
		const int segments = 48;

		ImU32 ringColor = IM_COL32(50, 220, 100, 255);
		ImU32 innerRingColor = IM_COL32(50, 220, 100, 130);
		if (altHeld)
		{
			ringColor = IM_COL32(255, 230, 80, 255); // 스포이드 / 영역 복사 모드
			innerRingColor = IM_COL32(255, 230, 80, 130);
		}
		else if (terrainEditor->GetTool() == ETerrainTool::Paint)
		{
			ringColor = IM_COL32(80, 160, 255, 255);
			innerRingColor = IM_COL32(80, 160, 255, 130);
		}
		else if (terrainEditor->GetTool() == ETerrainTool::Attribute)
		{
			ringColor = IM_COL32(255, 160, 50, 255);
			innerRingColor = IM_COL32(255, 160, 50, 130);
		}
		else if (terrainEditor->GetTool() == ETerrainTool::Water)
		{
			ringColor = IM_COL32(40, 200, 235, 255);
			innerRingColor = IM_COL32(40, 200, 235, 130);
		}
		else if (terrainEditor->GetTool() == ETerrainTool::CopyPaste)
		{
			ringColor = IM_COL32(200, 110, 255, 255);
			innerRingColor = IM_COL32(200, 110, 255, 130);
		}
		else if (shiftHeld)
		{
			ringColor = IM_COL32(100, 235, 235, 255); // Shift 임시 Smooth
			innerRingColor = IM_COL32(100, 235, 235, 130);
		}
		else if (ctrlHeld)
		{
			ringColor = IM_COL32(255, 95, 95, 255); // Ctrl 반전(Raise↔Lower)
			innerRingColor = IM_COL32(255, 95, 95, 130);
		}

		const auto projectToTerrain = [&](float wx, float wz, float fallbackY) -> glm::vec3
			{
				float surfY = fallbackY;
				bool found = false;
				if (Engine::TerrainUtility::SampleHeightWorld(*terrain, transform->worldMatrix, wx, wz, surfY))
				{
					found = true;
				}
				else
				{
					// 데칼이 이웃 타일로 넘어가면 그 타일 표면에 붙인다.
					for (const entt::entity tile : brushTargets.Tiles)
						if (tile != hitTile && Engine::TerrainUtility::SampleHeightWorld(registry.get<Engine::TerrainComponent>(tile),
							registry.get<Engine::WorldTransformComponent>(tile).worldMatrix, wx, wz, surfY))
						{
							found = true;
							break;
						}
				}
				if (terrainEditor->GetTool() == ETerrainTool::Water)
				{
					Engine::WaterQueryResult waterSample{};
					if (Engine::WaterQuery::SampleAt(registry, wx, wz, 0.0f, waterSample))
					{
						surfY = found ? (std::max)(surfY, waterSample.WaterHeight) : waterSample.WaterHeight;
						found = true;
					}
				}
				return glm::vec3(wx, (found ? surfY : fallbackY) + 0.08f, wz);
			};

		const auto drawProjectedRing = [&](const glm::vec3& center, float r, ImU32 color, float thickness)
			{
				ImVec2 prevScreenPos{};
				bool hasPrev = false;
				for (int i = 0; i <= segments; ++i)
				{
					const float angle = (static_cast<float>(i) / static_cast<float>(segments)) * 6.2831853f;
					const glm::vec3 worldPt = projectToTerrain(center.x + std::cos(angle) * r, center.z + std::sin(angle) * r, center.y);
					ImVec2 screenPos{};
					if (WorldToViewportScreen(worldPt, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, screenPos))
					{
						if (hasPrev) drawList->AddLine(prevScreenPos, screenPos, color, thickness);
						prevScreenPos = screenPos;
						hasPrev = true;
					}
					else hasPrev = false;
				}
			};

		// 주 브러시 투영 데칼 + 내부 폴오프 링 + 알파 스탬프 회전 방향 지시선
		drawProjectedRing(hitResult.point, radius, ringColor, 2.0f);
		if (terrainEditor->GetTool() != ETerrainTool::Attribute)
		{
			const float innerRadius = radius * std::clamp(1.0f - brushParams.Falloff, 0.1f, 0.92f);
			drawProjectedRing(hitResult.point, innerRadius, innerRingColor, 1.25f);
		}
		if (brushParams.AlphaStamp && brushParams.AlphaStamp->IsValid())
		{
			const float rotRad = glm::radians(brushParams.StampRotationDeg);
			const glm::vec3 tipWorld = projectToTerrain(hitResult.point.x + std::cos(rotRad) * radius, hitResult.point.z + std::sin(rotRad) * radius, hitResult.point.y);
			ImVec2 cScr{}, tipScr{};
			if (WorldToViewportScreen(hitResult.point + glm::vec3(0.0f, 0.08f, 0.0f), cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, cScr) &&
				WorldToViewportScreen(tipWorld, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, tipScr))
			{
				drawList->AddLine(cScr, tipScr, IM_COL32(255, 255, 160, 220), 2.0f);
				drawList->AddCircleFilled(tipScr, 3.5f, IM_COL32(255, 255, 160, 255));
			}
		}

		// 대칭(Mirror X/Z) 프리뷰 링
		if ((brushParams.MirrorX || brushParams.MirrorZ) &&
			(terrainEditor->GetTool() == ETerrainTool::Sculpt || terrainEditor->GetTool() == ETerrainTool::Paint))
		{
			// 대칭 중심: 랜드스케이프면 전체 타일 격자 중심, 아니면 맞은 지형 원점(applyDab과 같다).
			const glm::mat4& mirrorWorld = brushTargets.Landscape != entt::null ? brushTargets.LandscapeWorld : transform->worldMatrix;
			const glm::mat4 invWorld = brushTargets.Landscape != entt::null ? brushTargets.ToLandscapeLocal : glm::inverse(mirrorWorld);
			const glm::vec3 pivot = brushTargets.Landscape != entt::null ? brushTargets.LandscapeCenterLocal : glm::vec3(0.0f);
			const glm::vec3 localHit = glm::vec3(invWorld * glm::vec4(hitResult.point, 1.0f));
			const auto drawMirrorAt = [&](float lx, float lz)
				{
					const glm::vec3 mw = glm::vec3(mirrorWorld * glm::vec4(lx, localHit.y, lz, 1.0f));
					drawProjectedRing(mw, radius, innerRingColor, 1.4f);
				};
			if (brushParams.MirrorX) drawMirrorAt(2.0f * pivot.x - localHit.x, localHit.z);
			if (brushParams.MirrorZ) drawMirrorAt(localHit.x, 2.0f * pivot.z - localHit.z);
			if (brushParams.MirrorX && brushParams.MirrorZ) drawMirrorAt(2.0f * pivot.x - localHit.x, 2.0f * pivot.z - localHit.z);
		}

		if (m_IsRampDragging)
		{
			ImVec2 startScr{}, endScr{};
			if (WorldToViewportScreen(m_RampStartWorldPos, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, startScr) &&
				WorldToViewportScreen(hitResult.point, cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, endScr))
			{
				drawList->AddLine(startScr, endScr, IM_COL32(255, 220, 70, 240), 2.5f);
				drawList->AddCircleFilled(startScr, 5.0f, IM_COL32(255, 220, 70, 255));
				drawList->AddCircleFilled(endScr, 5.0f, IM_COL32(255, 130, 50, 255));
			}
		}
	}

	// 3. 마우스 좌클릭 시작: Alt 스포이드 / CopyPaste 복사 / 일반 스트로크 스냅샷 캡처
	if (InputManager::Get().IsMouseButtonDown(EMouseButton::Left) && !ImGuizmo::IsUsing() && !InputManager::Get().IsMouseButtonPressed(EMouseButton::Right))
	{
		if (altHeld && terrainEditor->GetTool() == ETerrainTool::Sculpt)
		{
			// L7-2: Alt+클릭 높이 스포이드 (Flatten 목표 높이 자동 샘플링)
			float surfY = 0.0f;
			float normH = 0.0f;
			if (Engine::TerrainUtility::SampleHeightWorld(*terrain, transform->worldMatrix, hitResult.point.x, hitResult.point.z, surfY, &normH))
				terrainEditor->SetFlattenTargetHeight(normH * terrain->MaxHeight);
			return;
		}
		if (altHeld && terrainEditor->GetTool() == ETerrainTool::CopyPaste)
		{
			// L7-3: Alt+클릭 지형 영역 복사
			Engine::TerrainUtility::CopyTerrainRegion(*terrain, hitResult.point, transform->worldMatrix,
				terrainEditor->GetBrushParams().Radius, terrainEditor->GetRegionStamp(), terrainEditor->GetPasteSplat());
			return;
		}

		m_SculptTileBefore.clear();
		m_IsSculptStrokeActive = true;
		m_SculptModified = false;
		m_HasLastSculptDab = false;
		if (terrainEditor->GetTool() == ETerrainTool::Sculpt && terrainEditor->GetBrushParams().Mode == Engine::ETerrainBrushMode::Ramp)
		{
			m_IsRampDragging = true;
			m_RampStartWorldPos = hitResult.point;
			m_RampEndWorldPos = hitResult.point;
		}
		else if (terrainEditor->GetTool() == ETerrainTool::CopyPaste && terrainEditor->GetRegionStamp().IsValid())
		{
			const auto& stamp = terrainEditor->GetRegionStamp();
			const float strength = terrainEditor->GetPasteStrength();
			const float falloff = terrainEditor->GetBrushParams().Falloff;
			const bool pasteSplat = terrainEditor->GetPasteSplat();
			const Engine::ETerrainRegionChannels pasteChannels = pasteSplat
				? Engine::ETerrainRegionChannels::HeightsAndSplat
				: Engine::ETerrainRegionChannels::Heights;
			if (applyDab((std::max)(0.01f, stamp.Radius), pasteChannels, false, false,
				[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::PasteTerrainRegion(region, center, stamp, strength, falloff, pasteSplat); },
				[&](Engine::TerrainComponent& t, const glm::mat4& world) { return Engine::TerrainUtility::PasteTerrainRegion(t, hitResult.point, world, stamp, strength, falloff, pasteSplat); }))
			{
				m_SculptModified = true;
			}
		}
	}

	// 4. 마우스 좌클릭 드래그 중: 실시간 지형 변형 (Shift 임시 Smooth, Ctrl 반전, 스페이싱·방향 추종)
	if (m_IsSculptStrokeActive && InputManager::Get().IsMouseButtonPressed(EMouseButton::Left) && !ImGuizmo::IsUsing())
	{
		if (terrainEditor->GetTool() == ETerrainTool::CopyPaste)
			return;

		const float dt = TimeManager::Get().GetDeltaTime();
		Engine::TerrainBrushParams brush = terrainEditor->GetBrushParams();

		// L7-1: 스페이싱 및 스트로크 방향 추종 (수면 올리기/내리기는 제자리에서도 계속 차오르게 스페이싱 제한 제외)
		if (m_HasLastSculptDab)
		{
			const glm::vec2 deltaXZ(hitResult.point.x - m_LastSculptDabWorldPos.x, hitResult.point.z - m_LastSculptDabWorldPos.z);
			const float movedDist = glm::length(deltaXZ);
			if (terrainEditor->GetTool() != ETerrainTool::Water && brush.Spacing > 0.001f && movedDist < brush.Radius * brush.Spacing)
				return;
			if (movedDist > 0.001f)
				brush.StrokeAngleRad = std::atan2(deltaXZ.y, deltaXZ.x);
		}
		brush.DabIndex = m_SculptDabIndex++;
		m_LastSculptDabWorldPos = hitResult.point;
		m_HasLastSculptDab = true;

		// L7-2: Shift 임시 Smooth / Ctrl 반전(Raise↔Lower)
		if (terrainEditor->GetTool() == ETerrainTool::Sculpt)
		{
			if (shiftHeld)
				brush.Mode = Engine::ETerrainBrushMode::Smooth;
			else if (ctrlHeld)
			{
				if (brush.Mode == Engine::ETerrainBrushMode::Raise) brush.Mode = Engine::ETerrainBrushMode::Lower;
				else if (brush.Mode == Engine::ETerrainBrushMode::Lower) brush.Mode = Engine::ETerrainBrushMode::Raise;
			}
		}

		bool modified = false;
		switch (terrainEditor->GetTool())
		{
		case ETerrainTool::Sculpt:
			if (brush.Mode == Engine::ETerrainBrushMode::Ramp)
				m_RampEndWorldPos = hitResult.point;
			else
				// ScaleJitter(최대 0.75)가 반경을 키울 수 있어 영역을 1.75배로 모은다.
				modified = applyDab(brush.Radius * 1.75f, Engine::ETerrainRegionChannels::Heights, brush.MirrorX, brush.MirrorZ,
					[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::ApplyBrush(region, center, brush, dt); },
					[&](Engine::TerrainComponent& t, const glm::mat4& world) { return Engine::TerrainUtility::ApplyBrush(t, hitResult.point, world, brush, dt); });
			break;
		case ETerrainTool::Paint:
		{
			const uint32 layer = terrainEditor->GetPaintLayer();
			const float intensity = terrainEditor->GetPaintStrength() * dt;
			const auto& mask = terrainEditor->GetPaintMask();
			const Engine::ETerrainRegionChannels paintChannels = (mask.UseHeightMask || mask.UseSlopeMask)
				? Engine::ETerrainRegionChannels::HeightsAndSplat
				: Engine::ETerrainRegionChannels::Splat;
			modified = applyDab(brush.Radius, paintChannels, brush.MirrorX, brush.MirrorZ,
				[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::ApplyPaint(region, center, layer, brush.Radius, intensity, brush.Falloff, mask); },
				[&](Engine::TerrainComponent& t, const glm::mat4& world)
				{
					return Engine::TerrainUtility::ApplyPaint(t, hitResult.point, world, layer, brush.Radius, intensity, brush.Falloff, mask, brush.MirrorX, brush.MirrorZ);
				});
			break;
		}
		case ETerrainTool::Attribute:
		{
			const uint8 attribute = terrainEditor->GetPaintAttribute();
			modified = applyDab(brush.Radius, Engine::ETerrainRegionChannels::Attributes, false, false,
				[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::ApplyAttributePaint(region, center, attribute, brush.Radius); },
				[&](Engine::TerrainComponent& t, const glm::mat4& world) { return Engine::TerrainUtility::ApplyAttributePaint(t, hitResult.point, world, attribute, brush.Radius); });
			break;
		}
		case ETerrainTool::Water:
		{
			const Engine::ETerrainWaterBrushMode waterMode = terrainEditor->GetWaterBrushMode();
			const float waterStrength = terrainEditor->GetWaterStrength();
			modified = applyDab(brush.Radius, Engine::ETerrainRegionChannels::HeightsWaterAndAttributes, false, false,
				[&](Engine::TerrainRegionBuffer& region, const glm::vec3& center) { return Engine::TerrainUtility::ApplyWaterBrush(region, center, waterMode, brush.Radius, waterStrength, brush.Falloff, dt); },
				[&](Engine::TerrainComponent& t, const glm::mat4& world) { return Engine::TerrainUtility::ApplyWaterBrush(t, hitResult.point, world, waterMode, brush.Radius, waterStrength, brush.Falloff, dt); });
			break;
		}
		case ETerrainTool::CopyPaste:
			break;
		}
		if (modified)
		{
			m_SculptModified = true;
			// 드래그 중에는 매 프레임 식생을 다시 뿌리지 않고 스트로크 종료 시 한 번만 갱신한다.
			for (const auto& entry : m_SculptTileBefore)
			{
				if (auto* t = registry.valid(entry.first) ? registry.try_get<Engine::TerrainComponent>(entry.first) : nullptr)
					t->IsFoliageDirty = false;
			}
		}
	}
}

static void DrawTilemapCellGrid(const Engine::TilemapComponent& tilemap, const mat4& localToClip,
	const ImVec2& imagePos, const ImVec2& imageSize)
{
	const vec2 cellSize = tilemap.cellSize;
	const float w = localToClip[3].w;
	if (!(cellSize.x > 0.0f && cellSize.y > 0.0f && w > 0.0f) || !std::isfinite(w))
		return;

	const vec3 origin = vec3(localToClip[3]) / w;
	const vec3 stepX = vec3(localToClip[0]) * (cellSize.x / w);
	const vec3 stepY = vec3(localToClip[1]) * (cellSize.y / w);
	const glm::mat2 cellToNdc{ vec2(stepX), vec2(stepY) };
	const float determinant = glm::determinant(cellToNdc);
	if (!std::isfinite(determinant) || determinant == 0.0f)
		return;

	const glm::mat2 ndcToCell = glm::inverse(cellToNdc);
	const vec2 center = ndcToCell * -vec2(origin);
	const vec2 halfExtent = glm::abs(ndcToCell[0]) + glm::abs(ndcToCell[1]);
	const vec2 first = glm::floor(center - halfExtent);
	const vec2 last = glm::ceil(center + halfExtent);
	const vec2 span = last - first;

	constexpr float maxVisibleCells = 128.0f;
	if (!(span.x >= 0.0f && span.y >= 0.0f && span.x <= maxVisibleCells && span.y <= maxVisibleCells))
		return;

	const vec2 depthPerCell(stepX.z, stepY.z);
	const float centerDepth = origin.z + glm::dot(depthPerCell, center);
	const float depthExtent = std::abs(glm::dot(depthPerCell, ndcToCell[0])) +
		std::abs(glm::dot(depthPerCell, ndcToCell[1]));
	if (!(centerDepth - depthExtent >= 0.0f && centerDepth + depthExtent <= 1.0f))
		return;

	const auto toScreen = [&](float x, float y)
		{
			const vec2 ndc = vec2(origin) + cellToNdc * vec2(x, y);
			return ImVec2(imagePos.x + (ndc.x * 0.5f + 0.5f) * imageSize.x,
				imagePos.y + (0.5f - ndc.y * 0.5f) * imageSize.y);
		};

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	drawList->PushClipRect(imagePos, ImVec2(imagePos.x + imageSize.x, imagePos.y + imageSize.y), true);
	constexpr ImU32 color = IM_COL32(150, 190, 230, 105);

	for (int i = 0; i <= static_cast<int>(span.x); ++i)
	{
		const float x = first.x + static_cast<float>(i);
		drawList->AddLine(toScreen(x, first.y), toScreen(x, last.y), color);
	}
	for (int i = 0; i <= static_cast<int>(span.y); ++i)
	{
		const float y = first.y + static_cast<float>(i);
		drawList->AddLine(toScreen(first.x, y), toScreen(last.x, y), color);
	}

	drawList->PopClipRect();
}

bool SceneViewportPanel::HandleTilemapPainting(bool imageHovered)
{
	auto* palette = dynamic_cast<TilePalettePanel*>(ImGuiManager::Get().GetImGuiPanel(L"Tile Palette"));
	if (!palette || !palette->IsOpen())
	{
		m_IsTilemapPaintingActive = false;
		m_IsTileBoxFillDragging = false;
		return false;
	}

	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	if (!activeScene) return false;

	Entity* targetEntity = SelectionManager::Get().GetPrimarySelectedEntity();
	auto& registry = activeScene->GetRegistry();

	entt::entity tilemapEntity = entt::null;
	Engine::TilemapComponent* tilemap = nullptr;
	Engine::WorldTransformComponent* worldTransform = nullptr;

	if (targetEntity && targetEntity->GetScene() == activeScene)
	{
		tilemapEntity = targetEntity->GetEntityHandle();
		tilemap = registry.try_get<Engine::TilemapComponent>(tilemapEntity);
		if (tilemap && !IsComponentEnabled(registry, tilemapEntity, *tilemap))
		{
			m_IsTilemapPaintingActive = false;
			m_IsTileBoxFillDragging = false;
			return false;
		}
		worldTransform = registry.try_get<Engine::WorldTransformComponent>(tilemapEntity);
	}

	const bool hasSelectedTilemap = tilemap != nullptr && worldTransform != nullptr;
	if (!hasSelectedTilemap)
	{
		auto view = registry.view<Engine::TilemapComponent, Engine::WorldTransformComponent, Engine::FlagComponent>();
		for (auto [ent, tm, wt, flag] : view.each())
		{
			if (IsComponentEnabled(registry, ent, tm) && flag.IsActiveInHierarchy() &&
				!HasFlag(flag.effectiveFlags, Engine::EEntityFlag::Dead))
			{
				tilemapEntity = ent;
				tilemap = &tm;
				worldTransform = &wt;
				break;
			}
		}
	}

	if (!tilemap || !worldTransform)
	{
		m_IsTilemapPaintingActive = false;
		m_IsTileBoxFillDragging = false;
		return false;
	}

	const mat4& worldMatrix = worldTransform->worldMatrix;
	const auto cameraBuffer = GetActiveCameraBuffer();
	if (!cameraBuffer.has_value())
		return false;

	if (IsOrthographic() && hasSelectedTilemap)
	{
		DrawTilemapCellGrid(*tilemap, cameraBuffer->viewProjMatrix * worldMatrix,
			m_ImageScreenPos, m_ImageSize);
	}
	Engine::Ray ray;
	float maxDist = 2000.0f;
	const auto screenMouse = InputManager::Get().GetScreenMousePosition();
	const ImVec2 mousePos(screenMouse.x, screenMouse.y);
	if (!ScreenPosToRay(mousePos, ray, maxDist)) return false;

	const vec3 planeNormal = glm::normalize(vec3(worldMatrix[2]));
	const vec3 planePoint = vec3(worldMatrix[3]);

	const float denom = glm::dot(ray.direction, planeNormal);
	if (std::abs(denom) < 1e-5f) return false;

	const float t = glm::dot(planePoint - ray.origin, planeNormal) / denom;
	if (t < 0.0f || t > maxDist) return false;

	const vec3 hitWorldPos = ray.origin + ray.direction * t;
	const mat4 invWorld = glm::inverse(worldMatrix);
	const vec4 localHit = invWorld * vec4(hitWorldPos, 1.0f);

	const vec2 cellCoord = tilemap->WorldToCell(vec2(localHit.x, localHit.y));
	const int32 cellX = static_cast<int32>(cellCoord.x);
	const int32 cellY = static_cast<int32>(cellCoord.y);

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const ETileBrushMode brushMode = palette->GetBrushMode();
	const auto selectedSprite = palette->GetSelectedSprite();

	auto getCellScreenQuad = [&](int32 cx, int32 cy, ImVec2 outScreen[4]) -> bool
	{
		const vec2 cellSize = tilemap->cellSize;
		const vec2 minLocal = tilemap->CellToWorld(cx, cy);
		const vec2 maxLocal = minLocal + cellSize;

		const vec3 corners[4] = {
			vec3(worldMatrix * vec4(minLocal.x, minLocal.y, 0.0f, 1.0f)),
			vec3(worldMatrix * vec4(maxLocal.x, minLocal.y, 0.0f, 1.0f)),
			vec3(worldMatrix * vec4(maxLocal.x, maxLocal.y, 0.0f, 1.0f)),
			vec3(worldMatrix * vec4(minLocal.x, maxLocal.y, 0.0f, 1.0f))
		};

		for (int i = 0; i < 4; ++i)
		{
			if (!WorldToViewportScreen(corners[i], cameraBuffer->viewProjMatrix, m_ImageScreenPos, m_ImageSize, outScreen[i]))
				return false;
		}
		return true;
	};

	if (imageHovered)
	{
		ImU32 highlightColor = IM_COL32(255, 220, 50, 220);
		if (brushMode == ETileBrushMode::Erase) highlightColor = IM_COL32(255, 60, 60, 220);
		else if (brushMode == ETileBrushMode::BoxFill) highlightColor = IM_COL32(50, 220, 255, 220);
		else if (brushMode == ETileBrushMode::Picker) highlightColor = IM_COL32(200, 100, 255, 220);

		if (m_IsTileBoxFillDragging && brushMode == ETileBrushMode::BoxFill)
		{
			const int32 startX = static_cast<int32>(m_TileBoxFillStartCell.x);
			const int32 startY = static_cast<int32>(m_TileBoxFillStartCell.y);
			const int32 x0 = std::min(startX, cellX);
			const int32 x1 = std::max(startX, cellX);
			const int32 y0 = std::min(startY, cellY);
			const int32 y1 = std::max(startY, cellY);

			for (int32 y = y0; y <= y1; ++y)
			{
				for (int32 x = x0; x <= x1; ++x)
				{
					ImVec2 quad[4];
					if (getCellScreenQuad(x, y, quad))
					{
						drawList->AddPolyline(quad, 4, highlightColor, ImDrawFlags_Closed, 1.5f);
					}
				}
			}
		}
		else
		{
			ImVec2 quad[4];
			if (getCellScreenQuad(cellX, cellY, quad))
			{
				if (brushMode == ETileBrushMode::Paint && selectedSprite.IsValid() && selectedSprite.Get())
				{
					auto* sp = selectedSprite.Get();
					if (auto* tex = sp->GetTexture(); tex && tex->GetRHITexture())
					{
						const ImTextureID texID = ImGuiManager::Get().GetImGuiTextureID(tex->GetRHITexture());
						const vec4 uv = sp->GetUVTransform();
						drawList->AddImageQuad(texID, quad[0], quad[1], quad[2], quad[3],
							ImVec2(uv.x, uv.y + uv.w), ImVec2(uv.x + uv.z, uv.y + uv.w),
							ImVec2(uv.x + uv.z, uv.y), ImVec2(uv.x, uv.y),
							IM_COL32(255, 255, 255, 140));
					}
				}
				drawList->AddPolyline(quad, 4, highlightColor, ImDrawFlags_Closed, 2.0f);
			}
		}
	}

	auto& history = Application::Get().GetEditHistory();
	auto& input = InputManager::Get();
	const bool leftDown = input.IsMouseButtonDown(EMouseButton::Left);
	const bool leftHeld = input.IsMouseButtonPressed(EMouseButton::Left);
	const bool hasAutotileRule = !tilemap->autotileSprites.empty() && tilemap->autotileSprites.front().IsValid();

	const bool canUseBrush = brushMode == ETileBrushMode::Autotile ? hasSelectedTilemap && hasAutotileRule :
		brushMode == ETileBrushMode::Erase || brushMode == ETileBrushMode::Picker || selectedSprite.IsValid();

	const bool sameStrokeTarget = m_TilemapStrokeEntity == tilemapEntity &&
		m_TilemapStrokeRevision == history.Revision();
	if (m_IsTilemapPaintingActive && !sameStrokeTarget)
	{
		m_IsTilemapPaintingActive = false;
		m_IsTileBoxFillDragging = false;
	}

	if (input.IsMouseButtonPressed(EMouseButton::Right)) return false;

	if (imageHovered && leftDown && canUseBrush)
	{
		history.Flush();
		m_IsTilemapPaintingActive = true;
		m_TilemapStrokeEntity = tilemapEntity;
		m_TilemapStrokeRevision = history.Revision();
		m_IsTileBoxFillDragging = brushMode == ETileBrushMode::BoxFill;
		m_TileBoxFillStartCell = cellCoord;
	}

	if (!m_IsTilemapPaintingActive) return imageHovered && canUseBrush;

	const auto recordEdit = [&](auto edit, bool merge)
		{
			const std::array targets{ tilemapEntity };
			auto before = SceneEditSnapshot::Capture(*activeScene, targets);
			if (!before || !edit()) return;

			tilemap->SyncSavedTiles();
			history.Record(std::move(before), SceneEditSnapshot::Capture(*activeScene, targets),
				"History.Command.PaintTilemap", merge);
		};

	if (leftHeld && imageHovered && canUseBrush && !m_IsTileBoxFillDragging)
	{
		const auto* cell = tilemap->GetTile(cellX, cellY);
		switch (brushMode)
		{
		case ETileBrushMode::Autotile:
			if (!cell || !cell->isAutotile)
				recordEdit([&] { return tilemap->SetAutotile(cellX, cellY); }, true);
			break;
		case ETileBrushMode::Paint:
			if (!cell || cell->isAutotile || cell->sprite != selectedSprite || cell->color != vec4(1.0f))
				recordEdit([&] { return tilemap->SetTile(cellX, cellY, selectedSprite); }, true);
			break;
		case ETileBrushMode::Erase:
			if (cell) recordEdit([&] { return tilemap->ClearTile(cellX, cellY); }, true);
			break;
		case ETileBrushMode::Picker:
			if (leftDown && cell && tilemap->ResolveTileSprite(*cell).IsValid())
			{
				palette->SetSelectedSprite(tilemap->ResolveTileSprite(*cell));
				palette->SetBrushMode(ETileBrushMode::Paint);
			}
			break;
		case ETileBrushMode::BoxFill:
			break;
		}
	}

	if (!leftHeld)
	{
		if (m_IsTileBoxFillDragging && brushMode == ETileBrushMode::BoxFill && selectedSprite.IsValid())
		{
			recordEdit([&]
				{
					const int32 startX = static_cast<int32>(m_TileBoxFillStartCell.x);
					const int32 startY = static_cast<int32>(m_TileBoxFillStartCell.y);
					bool changed = false;
					for (int32 y = std::min(startY, cellY); y <= std::max(startY, cellY); ++y)
					{
						for (int32 x = std::min(startX, cellX); x <= std::max(startX, cellX); ++x)
							changed |= tilemap->SetTile(x, y, selectedSprite);
					}
					return changed;
				}, false);
		}

		history.Flush();
		m_IsTilemapPaintingActive = false;
		m_IsTileBoxFillDragging = false;
	}

	return imageHovered && (canUseBrush || m_IsTilemapPaintingActive);
}

void SceneViewportPanel::FocusSelectedEntity()
{
	if (m_CameraController)
		m_CameraController->FocusEntity(SelectionManager::Get().GetPrimarySelectedEntity());
}

void SceneViewportPanel::FocusWorldPoint(const Engine::vec3& worldPos, float distance)
{
	if (!m_CameraController) return;
	auto* transform = m_CameraController->GetTransformComponent();
	if (!transform) return;

	const float clampedDist = std::clamp(distance, 4.0f, 1000.0f);
	// 대상 지점을 45도 위에서 내려다보는 안정적인 시점으로 즉시 안내한다.
	const Engine::vec3 offset(0.0f, clampedDist * 0.7f, clampedDist * 0.7f);
	const Engine::vec3 cameraPos = worldPos + offset;
	const Engine::vec3 forwardDir = glm::normalize(worldPos - cameraPos);
	const float pitch = -glm::degrees(std::asin(std::clamp(forwardDir.y, -1.0f, 1.0f)));
	const float yaw = glm::degrees(std::atan2(forwardDir.x, forwardDir.z));
	const Engine::vec3 euler(std::clamp(pitch, -89.0f, 89.0f), yaw, 0.0f);
	(void)transform->SetLocalPosition(cameraPos);
	(void)transform->SetEulerRotation(euler);
	m_CameraController->SetPivotPoint(worldPos);
	m_CameraController->SetControlRotation(euler);
	m_CameraController->RefreshMatrices();
	Focus();
}

std::optional<Engine::vec3> SceneViewportPanel::GetEditorCameraPosition() const
{
	if (!m_CameraController) return std::nullopt;
	if (const auto* transform = m_CameraController->GetTransformComponent())
		return transform->position;
	return std::nullopt;
}

std::optional<Engine::vec3> SceneViewportPanel::GetEditorCameraForward() const
{
	if (!m_CameraController) return std::nullopt;
	if (const auto* transform = m_CameraController->GetTransformComponent())
		return glm::normalize(transform->GetLocalForward());
	return std::nullopt;
}

#pragma region Spline
void DrawSelectedCamera2DRoom(Engine::Scene* scene, DebugRenderer& debugRenderer)
{
	auto* selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (!scene || !selected || selected->GetScene() != scene)
		return;

	auto& world = scene->GetRegistry();
	const auto entity = selected->GetEntityHandle();
	if (!world.valid(entity))
		return;

	const auto* room = world.try_get<Engine::Camera2DRoomComponent>(entity);
	if (!room || !IsComponentEnabled<Engine::Camera2DRoomComponent>(world, entity))
		return;

	f32 z = 0.0f;
	if (const auto* worldTransform = world.try_get<Engine::WorldTransformComponent>(entity))
		z = worldTransform->worldMatrix[3].z;
	else if (const auto* transform = world.try_get<Engine::TransformComponent>(entity))
		z = transform->position.z;

	const vec3 minP(room->roomMin.x, room->roomMin.y, z);
	const vec3 maxP(room->roomMax.x, room->roomMax.y, z);
	const vec3 topLeft(room->roomMin.x, room->roomMax.y, z);
	const vec3 bottomRight(room->roomMax.x, room->roomMin.y, z);
	const vec4 roomColor(0.2f, 0.9f, 1.0f, 1.0f);

	debugRenderer.DrawLine(minP, bottomRight, roomColor);
	debugRenderer.DrawLine(bottomRight, maxP, roomColor);
	debugRenderer.DrawLine(maxP, topLeft, roomColor);
	debugRenderer.DrawLine(topLeft, minP, roomColor);
}

void SceneViewportPanel::DrawSelectedDecal(Engine::Scene* scene)
{
	auto* selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (!scene || !selected || selected->GetScene() != scene)
		return;

	auto& world = scene->GetRegistry();
	const auto entity = selected->GetEntityHandle();
	if (!world.valid(entity))
		return;

	// 꺼진 데칼도 위치를 잡을 수 있게 흐린 색으로 그린다.
	const auto* decal = world.try_get<Engine::DecalComponent>(entity);
	mat4 worldMatrix;
	if (!decal || !Engine::TransformSystem::TryGetWorldMatrix(world, entity, worldMatrix))
		return;

	const mat4 box = Engine::MakeDecalBoxMatrix(worldMatrix, decal->Size);
	mat4 worldToBox;
	if (!Engine::TryGetDecalWorldToBox(box, worldToBox))
		return;

	const bool enabled = IsComponentEnabled<Engine::DecalComponent>(world, entity);
	const vec4 boxColor = enabled ? vec4(0.75f, 0.35f, 0.95f, 1.0f) : vec4(0.45f, 0.45f, 0.5f, 1.0f);
	m_DebugRenderer.DrawBox(vec3(0.0f), vec3(0.5f), boxColor, box);

	// 투영 방향: 상자 중심에서 +z 면까지의 화살표. 데칼은 양쪽 면을 모두 받으므로 방향은 텍스처의 앞쪽만 뜻한다.
	const vec3 center(box[3]);
	const vec3 tip = vec3(box * vec4(0.0f, 0.0f, 0.5f, 1.0f));
	const vec3 side = vec3(box * vec4(0.15f, 0.0f, 0.35f, 1.0f));
	const vec3 otherSide = vec3(box * vec4(-0.15f, 0.0f, 0.35f, 1.0f));
	const vec4 arrowColor = enabled ? vec4(1.0f, 0.85f, 0.2f, 1.0f) : boxColor;
	m_DebugRenderer.DrawLine(center, tip, arrowColor);
	m_DebugRenderer.DrawLine(tip, side, arrowColor);
	m_DebugRenderer.DrawLine(tip, otherSide, arrowColor);
}

void SceneViewportPanel::DrawSelectedProbeVolume(Engine::Scene* scene)
{
	auto* selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (!scene || !selected || selected->GetScene() != scene)
		return;

	auto& world = scene->GetRegistry();
	const auto entity = selected->GetEntityHandle();
	if (!world.valid(entity))
		return;

	const auto* volume = world.try_get<Engine::ProbeGIVolumeComponent>(entity);
	mat4 worldMatrix;
	if (!volume || !Engine::TransformSystem::TryGetWorldMatrix(world, entity, worldMatrix))
		return;

	// 렌더러와 같은 규칙(ProbeGrid::MakeGrid)으로 만든다. 회전·배율은 쓰지 않는 월드 축 정렬 상자다.
	const auto grid = Engine::ProbeGrid::MakeGrid(vec3(worldMatrix[3]), volume->Size, volume->ProbeCountX, volume->ProbeCountY, volume->ProbeCountZ);
	const vec3 size = grid.Spacing * vec3(static_cast<f32>(grid.Counts.X - 1u), static_cast<f32>(grid.Counts.Y - 1u), static_cast<f32>(grid.Counts.Z - 1u));
	const bool enabled = IsComponentEnabled<Engine::ProbeGIVolumeComponent>(world, entity);
	const vec4 boxColor = enabled ? vec4(0.45f, 0.9f, 0.55f, 1.0f) : vec4(0.45f, 0.45f, 0.5f, 1.0f);
	m_DebugRenderer.DrawBox(vec3(0.0f), size * 0.5f, boxColor, glm::translate(mat4(1.0f), grid.Origin + size * 0.5f));

	// 프로브마다 작은 십자를 그린다. 선 예산(DebugRenderer 8192개)을 다른 표시와 나눠 쓰므로 많으면 생략한다.
	constexpr Engine::uint32 maxMarkedProbes = 2048u;
	const Engine::uint32 probeCount = grid.Counts.X * grid.Counts.Y * grid.Counts.Z;
	if (probeCount > maxMarkedProbes)
		return;
	const f32 arm = glm::min(grid.Spacing.x, glm::min(grid.Spacing.y, grid.Spacing.z)) * 0.08f;
	const vec4 probeColor = enabled ? vec4(0.75f, 1.0f, 0.8f, 1.0f) : boxColor;
	for (Engine::uint32 index = 0; index < probeCount; ++index)
	{
		const vec3 position = Engine::ProbeGrid::ProbePosition(grid, Engine::ProbeGrid::ToCoord(grid.Counts, index));
		m_DebugRenderer.DrawLine(position - vec3(arm, 0.0f, 0.0f), position + vec3(arm, 0.0f, 0.0f), probeColor);
		m_DebugRenderer.DrawLine(position - vec3(0.0f, 0.0f, arm), position + vec3(0.0f, 0.0f, arm), probeColor);
	}
}

void SceneViewportPanel::DrawSelectedSpline(Engine::Scene* scene)
{
	auto* selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (!scene || !selected || selected->GetScene() != scene)
		return;

	auto& world = scene->GetRegistry();
	const auto entity = selected->GetEntityHandle();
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
	auto* selected = SelectionManager::Get().GetPrimarySelectedEntity();

	if (!PIEManager::Get().IsEditing() || !history.Enabled() || !scene || !selected ||
		selected->GetScene() != scene || selected->GetEntityHandle() != entity)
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
	auto* selected = SelectionManager::Get().GetPrimarySelectedEntity();

	if (!PIEManager::Get().IsEditing() || !history.Enabled() ||
		!scene || !selected || selected->GetScene() != scene ||
		(TerrainEditor::Get() && TerrainEditor::Get()->IsSculptingActive()))
	{
		ResetSplinePointSelection();
		return m_SplinePointBlockUntilRelease;
	}

	auto& world = scene->GetRegistry();
	const auto entity = selected->GetEntityHandle();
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
						valid = TryTransformLocalPoint(
							glm::inverse(ownerMatrix), vec3(pointWorld[3]), candidate.Position);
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

	const bool canSelect = imageHovered && ImGui::IsWindowHovered() &&
		!ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput && !navigating &&
		!usingNow && !gizmoOver && !ImGuizmo::IsUsingAny();

	if (canSelect && input.IsMouseButtonDown(EMouseButton::Left))
	{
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

#pragma endregion

#pragma region Camera
void SceneViewportPanel::RequestProjectionMode(bool perspective)
{
	if (!m_CameraController || perspective == IsPerspective())
		return;

	auto* transform = m_CameraController->GetTransformComponent();
	auto* camera = m_CameraController->GetCameraComponent();
	if (!transform || !camera)
		return;

	auto next = *transform;
	const vec3 pivot = m_CameraController->GetPivotPoint();

	if (perspective)
	{
		const float defaultPitch = glm::degrees(std::atan2(4.0f, 8.0f));
		const PerspectiveView view = m_LastPerspectiveView.value_or(PerspectiveView{
			vec3(0.0f, 4.0f, -8.0f), vec3(defaultPitch, 0.0f, 0.0f), vec3(0.0f, 0.5f, 0.0f)
			});

		if (!next.SetLocalPosition(view.Position) || !next.SetEulerRotation(view.Rotation))
			return;

		if (m_LastPerspectiveView)
			m_LastXYPosition = transform->position;

		m_CameraController->SetPivotPoint(view.Pivot);
	}
	else
	{
		const vec3 position = m_LastXYPosition.value_or(vec3(pivot.x, pivot.y, -10.0f));
		if (!next.SetLocalPosition(position) || !next.SetEulerRotation(vec3(0.0f)))
			return;

		m_LastPerspectiveView = PerspectiveView{ transform->position, transform->eulerRotation, pivot };
		if (!m_LastXYPosition)
			camera->OrthographicSize = 10.0f;
	}

	*transform = next;
	m_CameraController->SyncControlRotationFromTransform();
	SetPerspective(perspective);
}

bool SceneViewportPanel::HasActiveNavGrid() const
{
	Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene) return false;

	if (Engine::NavigationSystem::GetSceneNavGrid(scene))
		return true;

	if (const auto* ctxGrid = scene->GetRegistry().ctx().find<std::shared_ptr<Engine::NavGrid>>())
		return ctxGrid->operator bool();

	return false;
}

void SceneViewportPanel::BakeSceneNavGrid()
{
	Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene)
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.NavGridTitle"), LOCAL("Viewport.NavGridNoActiveScene"), ELogLevel::Warn, 3.0f);
		return;
	}

	BoundingBox sceneBounds;
	int32 width = 64;
	int32 height = 64;
	f32 cellSize = 0.5f;
	vec3 origin(-16.0f, 0.0f, -16.0f);

	if (Engine::NavGrid::CalculateSceneBounds(*scene, sceneBounds))
	{
		constexpr f32 margin = 2.0f;
		const vec3 minPt = sceneBounds.min - vec3(margin, 0.0f, margin);
		const vec3 maxPt = sceneBounds.max + vec3(margin, 0.0f, margin);

		const f32 spanX = maxPt.x - minPt.x;
		const f32 spanZ = maxPt.z - minPt.z;

		width = static_cast<int32>(std::ceil(spanX / cellSize));
		height = static_cast<int32>(std::ceil(spanZ / cellSize));

		width = std::clamp(width, 16, 512);
		height = std::clamp(height, 16, 512);

		origin = vec3(minPt.x, minPt.y, minPt.z);
	}

	auto navGrid = std::make_shared<Engine::NavGrid>(width, height, cellSize, origin);
	navGrid->BakeObstaclesFromScene(*scene, 0.4f);

	Engine::NavigationSystem::SetSceneNavGrid(scene, navGrid);

	// 베이크 완료 시 오버레이 시각화 활성화
	m_DebugRenderer.SetShowNavGridOverlay(true);

	// 장애물 셀 카운트 집계
	int32 obstacleCount = 0;
	for (int32 z = 0; z < height; ++z)
	{
		for (int32 x = 0; x < width; ++x)
		{
			if (!navGrid->IsWalkable(x, z))
			{
				++obstacleCount;
			}
		}
	}

	const std::string msg = LOCAL_FMT("Viewport.NavGridBakedMessage", width, height, obstacleCount, cellSize);

	NotificationManager::Get().AddNotification(
		LOCAL("Viewport.NavGridBakeTitle"), msg, ELogLevel::Info, 4.0f);
}

bool SceneViewportPanel::HasActiveNavMesh() const
{
	Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene) return false;

	if (Engine::NavigationSystem::GetSceneNavMesh(scene))
		return true;

	if (const auto* ctxNavMesh = scene->GetRegistry().ctx().find<std::shared_ptr<Engine::NavMesh>>())
		return ctxNavMesh->operator bool();

	return false;
}

void SceneViewportPanel::BakeSceneNavMesh()
{
	if (m_NavMeshBake.Active || s_NavMeshBakeInProgress.load(std::memory_order_relaxed))
		return;

	Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene)
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.NavMeshTitle"), LOCAL("Viewport.NavMeshNoActiveScene"), ELogLevel::Warn, 3.0f);
		return;
	}

	Engine::NavMeshBuildInput input;
	if (!input.CollectFromScene(*scene))
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.NavMeshBakeTitle"), LOCAL("Viewport.NavMeshBakeFailedMessage"), ELogLevel::Warn, 4.0f);
		return;
	}

	m_NavMeshBake.Active = true;
	m_NavMeshBake.TargetScene = scene;
	s_NavMeshBakeInProgress.store(true, std::memory_order_relaxed);

	m_NavMeshBake.Future = std::async(std::launch::async, [buildInput = std::move(input)]() -> NavMeshBakeResult
	{
		NavMeshBakeResult result;
		auto navMesh = std::make_shared<Engine::NavMesh>();
		if (navMesh->Build(buildInput))
		{
			result.Success = true;
			result.NavMesh = std::move(navMesh);
		}
		return result;
	});
}

void SceneViewportPanel::PollNavMeshBake()
{
	if (!m_NavMeshBake.Active)
		return;

	if (!m_NavMeshBake.Future.valid())
	{
		m_NavMeshBake.Active = false;
		m_NavMeshBake.TargetScene = nullptr;
		s_NavMeshBakeInProgress.store(false, std::memory_order_relaxed);
		return;
	}

	if (m_NavMeshBake.Future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;

	NavMeshBakeResult result = m_NavMeshBake.Future.get();
	Engine::Scene* targetScene = m_NavMeshBake.TargetScene;
	m_NavMeshBake.Active = false;
	m_NavMeshBake.TargetScene = nullptr;
	s_NavMeshBakeInProgress.store(false, std::memory_order_relaxed);

	Engine::Scene* currentScene = SceneManager::Get().GetCurrentScene();
	if (!currentScene || currentScene != targetScene)
		return;

	if (!result.Success || !result.NavMesh)
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.NavMeshBakeTitle"), LOCAL("Viewport.NavMeshBakeFailedMessage"), ELogLevel::Warn, 4.0f);
		return;
	}

	Engine::NavigationSystem::SetSceneNavMesh(currentScene, result.NavMesh);
	m_DebugRenderer.SetShowNavMeshOverlay(true);

	const std::string msg = LOCAL_FMT(
		"Viewport.NavMeshBakedMessage", result.NavMesh->GetPolygonCount(), result.NavMesh->GetVertexCount());
	NotificationManager::Get().AddNotification(
		LOCAL("Viewport.NavMeshBakeTitle"), msg, ELogLevel::Info, 4.0f);
}

void SceneViewportPanel::CancelNavMeshBake()
{
	if (m_NavMeshBake.Future.valid())
		m_NavMeshBake.Future.wait();
	if (m_NavMeshBake.Active)
		s_NavMeshBakeInProgress.store(false, std::memory_order_relaxed);
	m_NavMeshBake.Active = false;
	m_NavMeshBake.TargetScene = nullptr;
	m_NavMeshBake.Future = {};
}
#pragma endregion

#pragma region HDR Capture
void SceneViewportPanel::RequestHDRCaptureFromCurrentLocation()
{
	if (m_HDRCapture.Active)
		return;

	Engine::Scene* activeScene = SceneManager::Get().GetCurrentScene();
	const std::optional<CameraBuffer> cameraBuffer = GetActiveCameraBuffer();
	if (!activeScene || !cameraBuffer.has_value())
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.CaptureHDRTitle"), LOCAL("Viewport.CaptureHDRNoCamera"), ELogLevel::Warn, 3.0f);
		return;
	}

	// 선택된 엔티티가 유효한 월드 위치를 가지면 그 위치를, 아니면 현재 Scene View 카메라 위치를 캡처 원점으로 사용한다.
	vec3 captureOrigin = cameraBuffer->cameraPosition;
	if (Engine::Entity* selectedEntity = SelectionManager::Get().GetPrimarySelectedEntity())
	{
		if (selectedEntity->GetScene() == activeScene)
		{
			auto& registry = activeScene->GetRegistry();
			const entt::entity handle = selectedEntity->GetEntityHandle();
			glm::mat4 worldMatrix(1.0f);
			if (registry.valid(handle) && Engine::TransformSystem::TryGetWorldMatrix(registry, handle, worldMatrix))
			{
				const vec3 entityPos(worldMatrix[3]);
				if (std::isfinite(entityPos.x) && std::isfinite(entityPos.y) && std::isfinite(entityPos.z))
					captureOrigin = entityPos;
			}
		}
	}

	std::filesystem::path initialDir = Engine::PlatformPath::GetProjectAssetRoot() / L"Texture" / L"IBL";
	std::error_code ec;
	if (!initialDir.empty())
	{
		if (!std::filesystem::exists(initialDir, ec))
			std::filesystem::create_directories(initialDir, ec);
		if (ec)
			initialDir = Engine::PlatformPath::GetProjectAssetRoot();
	}

	std::wstring savePath;
	const std::vector<FileDialogFilter> filters = { { L"Radiance HDR (*.hdr)", L"*.hdr" } };
	if (!FileDialogs::SaveFileDialog(savePath, filters, L"IBLCapture.hdr", L"hdr", initialDir.wstring(), EFileDialogContext::General))
		return;

	CancelHDRCapture();

	const std::wstring capturePrefix = m_Name + L"_IBLCapture";
	if (!m_HDRCapture.Pipeline.Initialize(capturePrefix, HDRCaptureState::FaceSize, HDRCaptureState::FaceSize, true))
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.CaptureHDRTitle"), LOCAL("Viewport.CaptureHDRInitFailed"), ELogLevel::Error, 4.0f);
		return;
	}

	// 단발 6면 캡처에서 시간 누적 지터·이력 잔상을 방지하기 위해 TAA 및 시간 누적 기반 패스를 끈다.
	m_HDRCapture.Pipeline.SetAntiAliasingMode(Engine::EAntiAliasingMode::Off);
	m_HDRCapture.Pipeline.SetRaytracedReflectionMode(Engine::ERaytracedShadowMode::Off);
	m_HDRCapture.Pipeline.SetAmbientOcclusionMode(Engine::EAmbientOcclusionMode::Off);

	f32 farPlane = 10000.0f;
	if (m_CameraController)
	{
		if (const auto* camComp = m_CameraController->GetCameraComponent())
			farPlane = (std::max)(farPlane, camComp->FarPlane);
	}

	m_HDRCapture.Active = true;
	m_HDRCapture.Origin = captureOrigin;
	m_HDRCapture.FarPlane = farPlane;
	m_HDRCapture.OutputPath = savePath;
	m_HDRCapture.TargetScene = activeScene;
	m_HDRCapture.SubmittedFace = -1;
	m_HDRCapture.NextFace = 0;
	for (auto& pixels : m_HDRCapture.FacePixels)
		pixels.clear();
}

void SceneViewportPanel::ProcessHDRCapture(Engine::Scene* activeScene)
{
	if (!m_HDRCapture.Active)
		return;

	if (!activeScene || activeScene != m_HDRCapture.TargetScene)
	{
		CancelHDRCapture();
		return;
	}

	Engine::RHI* rhi = Renderer::Get().GetRHI();
	if (!rhi)
	{
		CancelHDRCapture();
		return;
	}

	// 1. 직전 프레임에 제출한 면의 선형 HDR LightingColor(R16G16B16A16_FLOAT) Readback
	if (m_HDRCapture.SubmittedFace >= 0 && m_HDRCapture.SubmittedFace < 6)
	{
		const int32 faceIdx = m_HDRCapture.SubmittedFace;
		auto* rt = RenderTargetManager::Get().GetRenderTarget(m_HDRCapture.Pipeline.GetFinalColorRTName());
		auto* texture = rt ? rt->GetTexture() : nullptr;
		const uint32 expectedBytes = HDRCaptureState::FaceSize * HDRCaptureState::FaceSize * 8;
		auto& dstPixels = m_HDRCapture.FacePixels[faceIdx];
		dstPixels.resize(expectedBytes);

		if (!texture || rhi->ReadTexturePixels(texture, dstPixels.data(), expectedBytes) != EResult::Success)
		{
			CancelHDRCapture();
			NotificationManager::Get().AddNotification(
				LOCAL("Viewport.CaptureHDRTitle"), LOCAL_FMT("Viewport.CaptureHDRReadbackFailed", faceIdx), ELogLevel::Error, 4.0f);
			return;
		}
		m_HDRCapture.SubmittedFace = -1;
	}

	// 2. 6면 수집 완료 시 Equirectangular 변환 및 .hdr 저장
	if (m_HDRCapture.NextFace >= 6)
	{
		const std::array<const uint8*, 6> facePtrs = {
			m_HDRCapture.FacePixels[0].data(), m_HDRCapture.FacePixels[1].data(),
			m_HDRCapture.FacePixels[2].data(), m_HDRCapture.FacePixels[3].data(),
			m_HDRCapture.FacePixels[4].data(), m_HDRCapture.FacePixels[5].data()
		};

		std::vector<float> equirectRGB;
		const std::filesystem::path outPath(m_HDRCapture.OutputPath);
		const std::string displayPath = Engine::Unicode::WideToUtf8(outPath.filename().wstring());
		const bool saved = Engine::IBLManager::ConvertCubemapFacesToEquirectangular(
			facePtrs, HDRCaptureState::FaceSize, HDRCaptureState::EquirectWidth, HDRCaptureState::EquirectHeight, equirectRGB) &&
			Engine::IBLManager::SaveEquirectangularHDR(outPath, equirectRGB.data(), HDRCaptureState::EquirectWidth, HDRCaptureState::EquirectHeight);

		CancelHDRCapture();

		if (saved)
		{
			NotificationManager::Get().AddNotification(
				LOCAL("Viewport.CaptureHDRTitle"), LOCAL_FMT("Viewport.CaptureHDRSucceeded", displayPath), ELogLevel::Info, 4.0f);
		}
		else
		{
			NotificationManager::Get().AddNotification(
				LOCAL("Viewport.CaptureHDRTitle"), LOCAL_FMT("Viewport.CaptureHDRSaveFailed", displayPath), ELogLevel::Error, 4.0f);
		}
		return;
	}

	// 3. 다음 면 렌더링 제출 (DirectX LH 큐브맵 6면 규격: +X, -X, +Y, -Y, +Z, -Z)
	static constexpr vec3 kCubeDirections[6] = {
		vec3(1.0f,  0.0f,  0.0f), vec3(-1.0f,  0.0f,  0.0f),
		vec3(0.0f,  1.0f,  0.0f), vec3( 0.0f, -1.0f,  0.0f),
		vec3(0.0f,  0.0f,  1.0f), vec3( 0.0f,  0.0f, -1.0f)
	};
	static constexpr vec3 kCubeUps[6] = {
		vec3(0.0f, 1.0f,  0.0f), vec3(0.0f, 1.0f, 0.0f),
		vec3(0.0f, 0.0f, -1.0f), vec3(0.0f, 0.0f, 1.0f),
		vec3(0.0f, 1.0f,  0.0f), vec3(0.0f, 1.0f, 0.0f)
	};

	const int32 faceIdx = m_HDRCapture.NextFace;
	const mat4 view = glm::lookAtLH(m_HDRCapture.Origin, m_HDRCapture.Origin + kCubeDirections[faceIdx], kCubeUps[faceIdx]);
	const mat4 proj = glm::perspectiveLH_ZO(glm::radians(90.0f), 1.0f, 0.05f, m_HDRCapture.FarPlane);
	const CameraBuffer faceCamera = CameraBuffer::FromMatrices(
		view, proj, m_HDRCapture.Origin, static_cast<f32>(TimeManager::Get().GetTotalTime()));

	m_HDRCapture.Pipeline.Submit(faceCamera, activeScene);
	m_HDRCapture.SubmittedFace = faceIdx;
	++m_HDRCapture.NextFace;
}

void SceneViewportPanel::CancelHDRCapture()
{
	m_HDRCapture.Pipeline.Free();
	m_HDRCapture.Active = false;
	m_HDRCapture.TargetScene = nullptr;
	m_HDRCapture.SubmittedFace = -1;
	m_HDRCapture.NextFace = 0;
	m_HDRCapture.OutputPath.clear();
	for (auto& pixels : m_HDRCapture.FacePixels)
		pixels.clear();
}
#pragma endregion
