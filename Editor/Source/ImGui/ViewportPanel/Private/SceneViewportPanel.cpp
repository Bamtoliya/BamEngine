#include "SceneViewportPanel.h"
#include "SceneViewportCoordinates.h"
#include "UpscalerFactory.h"
#include "EntityFactory.h"
#include "ComponentEnable.h"
#include "EditorDesignTokens.h"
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
#include "PrefabFile.h"

#include "Entity.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "RenderComponents.h"
#include "Camera2DRoomComponent.h"
#include "DecalProjection.h"
#include "ProbeGrid.h"
#include "Light.h"
#include "SkyAtmosphereComponent.h"
#include "VolumetricCloudComponent.h"
#include "TransformSystem.h"
#include "PickingManager.h"
#include "PIEManager.h"
#include "DebugDraw.h"

#include <glm/gtc/type_ptr.hpp>

#if BAM_WITH_TERRAIN_MODULE
#include "TerrainEditor.h"
#endif
#include "TerrainComponent.h"
#include "Collision.h"
#include <algorithm>
#include "SceneEditHistory.h"
#include "EditorSettings.h"
#include "PostProcessComponent.h"
#include "NotificationManager.h"
#include <archive/JsonArchive.h>
#include "PrefabModeManager.h"
#include "Model.h"
#include "ResourceManager.h"
#include "ImGuiManager.h"
#include "ContentBrowserDragPayload.h"
#include "HierarchyPanel.h"
#include "EntityClipboard.h"
#include "RaytracedShadowModeUI.h"
#include "AmbientOcclusionModeUI.h"
#include "AntiAliasingModeUI.h"
#include "RHI.h"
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
	if (m_CameraPiPPipeline)
	{
		m_CameraPiPPipeline->Free();
		m_CameraPiPPipeline.reset();
	}
	for (auto& pane : m_SplitPanes)
	{
		if (pane.Pipeline)
		{
			pane.Pipeline->Free();
			pane.Pipeline.reset();
		}
	}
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
	// 2. 적응형 프레임 쓰로틀링 판정 (HDR 캡처 또는 MCP 다중 프레임 진단 샘플링 진행 중에는 쓰로틀링 우회)
	const bool forceUnthrottled = m_ForcedUnthrottledFrames > 0;
	if (forceUnthrottled)
		--m_ForcedUnthrottledFrames;
	const bool isHighPriority = m_Focused || m_Hovered || PIEManager::Get().IsPlaying() || m_HDRCapture.Active || forceUnthrottled;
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
	RenderPassManager& rpMgr = RenderPassManager::Get();
	Renderer& renderer = Renderer::Get();
	if (cameraBuffer.has_value())
	{
		m_Pipeline.Submit(*cameraBuffer, activeScene);
		// 에디터 자유 카메라 씬 뷰에서는 카메라 부착 3D VFX가 편집 시야를 가리지 않도록 월드 위치에 표시한다.
		renderer.SetViewportCameraAttachedVFXEnabled(m_Pipeline.GetGeometryPassID(), false);
		SubmitSecondaryViewports(activeScene, *cameraBuffer);
	}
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
	const wstring finalColorRT = m_Pipeline.GetFinalColorRTName();
	wstring currentRT = finalColorRT.empty() ? m_LightingColorName : finalColorRT;
	// Lighting이 꺼진 경우 디버깅 화면으로 GBuffer_Diffuse(0번 인덱스)를 우회 표시
	if (!isPassEnabled(m_LightingPassID) && !m_OwnedRTNames.empty())
		currentRT = m_OwnedRTNames[0];
	// 피사계 심도·아웃라인 등이 읽는 장면 입력. 씬 뷰는 카메라 덮어쓰기를 쓰지 않고 후처리 값만 쓴다.
	if (cameraBuffer.has_value())
		m_PostProcessChain.GetPipeline().SetSceneInputs({ m_Pipeline.GetPositionRTName(), m_Pipeline.GetDiffuseRTName(), *cameraBuffer,
			std::nullopt, m_Pipeline.GetNormalRTName(), m_Pipeline.GetTranslucentDepthRTName(),
			isPassEnabled(m_LightingPassID) && isPassEnabled(m_Pipeline.GetShadowPassID()) ?
				m_Pipeline.GetShadowDepthRTName() : wstring{}, isPassEnabled(m_LightingPassID) ? activeScene : nullptr,
			m_Pipeline.GetWaterViewBinding() });
	SubmitPostProcessPass(dt, ppSlot, currentRT);
	if (isPassEnabled(m_UIOverlayPassID))
		SubmitUIOverlayPass(currentRT);
	m_FinalComposedRTName = currentRT;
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
			if (selected.terrain.GetScene() != activeScene) continue;
			const auto& world = activeScene->GetRegistry();
			const auto handle = selected.terrain.GetEntityHandle();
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
		LOCAL_CSTR("Viewport.RenderPassesMenu"), LOCAL_CSTR("Viewport.Picking"), LOCAL_CSTR("Viewport.LayoutMenu") }) +
		EditorUI::GetIconButtonSize(ICON_FA_CLOCK, true).x +
		EditorUI::GetIconButtonSize(ICON_FA_MAP, true).x +
		EditorUI::GetIconButtonSize(ICON_FA_HAMMER, true).x +
		EditorUI::GetIconButtonSize(ICON_FA_VIDEO, true).x +
		ImGui::GetStyle().ItemSpacing.x * 4.0f;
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

	EditorUI::IconButtonOptions pipOpt;
	pipOpt.Compact = true;
	pipOpt.Active = m_CameraPiPEnabled;
	pipOpt.ShortcutHint = ShortcutManager::Get().GetShortcutHint("Viewport.ToggleCameraPiP");
	if (EditorUI::IconButton("CameraPiP", ICON_FA_VIDEO, "Viewport.CameraPiPTooltip", pipOpt))
		ToggleCameraPiP();

	DrawLayoutMenu();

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

static Engine::Entity InstantiateDroppedModel(Engine::Scene& scene, const std::wstring& path)
{
	auto& resources = Engine::ResourceManager::Get();
	const Engine::ResourceHandle<Engine::Model> model(resources.LoadFile(path));
	return Editor::EntityFactory::InstantiateModelEntity(&scene, model, ImGui::GetIO().KeyShift);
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
	std::vector<Engine::Entity> spawnedRoots;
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

		Engine::Entity root{};
		if (isModel)
			root = InstantiateDroppedModel(*scene, path);
		else
		{
			archive::JsonArchive ar;
			if (Engine::PrefabFile::Instantiate(*scene, ar, path, root, Engine::Entity::Null()) != Engine::EResult::Success)
				root = Engine::Entity::Null();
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
			for (auto root : spawnedRoots)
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
	const ImVec2 fullOrigin = ImGui::GetCursorScreenPos();
	const ImVec2 fullAvail = ImGui::GetContentRegionAvail();
	if (m_RTGridMode != ERenderTargetGridMode::Off)
	{
		DrawRenderTargetGrid(fullOrigin, fullAvail);
		return;
	}
	bool imageHovered = false;
	if (m_LayoutMode != EViewportLayoutMode::Single)
	{
		// 분할 모드: 좌상단 메인 뷰포트와 보조 분할 뷰포트 모두 타이틀바 + 실제 Deferred 렌더링 표시
		const ImVec2 primarySize(
			m_LayoutMode == EViewportLayoutMode::Split2Horizontal ? fullAvail.x : fullAvail.x * 0.5f,
			m_LayoutMode == EViewportLayoutMode::Split2Vertical ? fullAvail.y : fullAvail.y * 0.5f);
		const float headerH = ImGui::GetFrameHeight() + 4.0f;
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		if (ImGui::BeginChild("##PrimaryViewportPane", primarySize, false,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
		{
			const ImVec2 pMin = ImGui::GetWindowPos();
			const ImVec2 pMax(pMin.x + primarySize.x, pMin.y + primarySize.y);
			ImDrawList* dl = ImGui::GetWindowDrawList();
			dl->AddRectFilled(pMin, ImVec2(pMax.x, pMin.y + headerH),
				ImGui::ColorConvertFloat4ToU32(EditorDesignTokens::Colors::TitleBgActive));
			const char* mainLabel = IsOrthographic() ? LOCAL_CSTR("Viewport.Pane2DMain") : LOCAL_CSTR("Viewport.PanePerspective");
			dl->AddText(ImVec2(pMin.x + 8.0f, pMin.y + (headerH - ImGui::GetTextLineHeight()) * 0.5f),
				IM_COL32(235, 242, 250, 255), mainLabel);
			ImGui::SetCursorPosY(headerH);
			BaseViewportPanel::DrawCustomViewport();
			imageHovered = ImGui::IsItemHovered();
			if (imageHovered && InputManager::Get().IsMouseButtonDown(EMouseButton::Left))
				m_ActivePaneIndex = 0;
			const ImU32 borderCol = ImGui::ColorConvertFloat4ToU32(
				m_ActivePaneIndex == 0 ? EditorDesignTokens::Colors::Accent : EditorDesignTokens::Colors::Border);
			dl->AddRect(pMin, pMax, borderCol, 0.0f, 0, m_ActivePaneIndex == 0 ? 2.0f : 1.0f);
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
		DrawSplitSecondaryPanes(fullOrigin, fullAvail);
	}
	else
	{
		BaseViewportPanel::DrawCustomViewport();
		imageHovered = ImGui::IsItemHovered();
	}
	if (m_ImageSize.x <= 0.f || m_ImageSize.y <= 0.f)
		return;
	DrawVisualizationOverlay();
	DrawCameraPiPOverlay();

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
		EntityClipboard::Paste(scene);
	if (ImGui::MenuItem((ICON_FA_PASTE " " + LOCAL_LABEL("EditorCommon.Paste")).c_str(), shortcuts.GetShortcutHint("Edit.Paste"), false,
		editing && EntityClipboard::HasData()))
		EntityClipboard::Paste(scene);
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
bool SceneViewportPanel::IsGridVisible() const
{
	const bool* visible = const_cast<Grid&>(m_Grid).GetVisible();
	return visible && *visible;
}

void SceneViewportPanel::SetGridVisible(bool visible)
{
	if (visible)
		m_Grid.Show();
	else
		m_Grid.Hide();
}

std::vector<std::wstring> SceneViewportPanel::GetAvailableRenderTargetNames() const
{
	std::vector<std::wstring> result;
	auto appendUnique = [&result](const std::wstring& name)
	{
		if (name.empty())
			return;
		if (std::find(result.begin(), result.end(), name) == result.end())
			result.push_back(name);
	};

	for (const auto& name : m_OwnedRTNames)
		appendUnique(name);
	appendUnique(m_ShadowDepthName);
	appendUnique(m_PointShadowDepthName);
	appendUnique(m_LightingColorName);
	return result;
}

bool SceneViewportPanel::SetPreviewRenderTarget(const std::wstring& rtName)
{
	if (rtName.empty())
	{
		m_RTGridMode = ERenderTargetGridMode::Off;
		m_ShowFinalComposed = true;
		m_Grid.Show();
		return true;
	}

	const auto available = GetAvailableRenderTargetNames();
	if (std::find(available.begin(), available.end(), rtName) == available.end())
		return false;

	m_RTGridMode = ERenderTargetGridMode::Off;
	m_SelectedRTName = rtName;
	m_ShowFinalComposed = false;
	m_Grid.Hide();
	return true;
}

void SceneViewportPanel::DrawSceneRenderTargetMenu()
{
	if (ImGui::BeginMenu(LOCAL_CSTR("Viewport.RenderTargetsMenu")))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.FinalOutput").c_str(), nullptr,
			m_RTGridMode == ERenderTargetGridMode::Off && m_ShowFinalComposed && m_VisualizationMode == EViewportVisualizationMode::Lit))
		{
			SetVisualizationMode(EViewportVisualizationMode::Lit);
		}

		if (ImGui::BeginMenu(LOCAL_CSTR("Viewport.RTGridMenu")))
		{
			if (ImGui::MenuItem(LOCAL_CSTR("Viewport.RTGridOff"), nullptr, m_RTGridMode == ERenderTargetGridMode::Off))
				SetRenderTargetGridMode(ERenderTargetGridMode::Off);
			if (ImGui::MenuItem(LOCAL_CSTR("Viewport.RTGrid2x2"), nullptr, m_RTGridMode == ERenderTargetGridMode::Grid2x2))
				SetRenderTargetGridMode(ERenderTargetGridMode::Grid2x2);
			if (ImGui::MenuItem(LOCAL_CSTR("Viewport.RTGrid3x3"), nullptr, m_RTGridMode == ERenderTargetGridMode::Grid3x3))
				SetRenderTargetGridMode(ERenderTargetGridMode::Grid3x3);
			ImGui::Separator();
			if (ImGui::MenuItem(LOCAL_CSTR("Viewport.RTGridReset")))
				InitializeDefaultRTGridSlots();
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu(LOCAL_CSTR("Viewport.ViewModeMenu")))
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
			for (int i = 0; i < IM_ARRAYSIZE(kVisKeys); ++i)
			{
				const auto mode = static_cast<EViewportVisualizationMode>(i);
				if (ImGui::MenuItem(LOCAL_CSTR(kVisKeys[i]), nullptr, m_VisualizationMode == mode))
					SetVisualizationMode(mode);
			}
			ImGui::EndMenu();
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
				bool selected = m_RTGridMode == ERenderTargetGridMode::Off && !m_ShowFinalComposed && (m_OwnedRTNames[i] == m_SelectedRTName);
				if (ImGui::Selectable(shortLabels[i].c_str(), selected))
				{
					m_RTGridMode = ERenderTargetGridMode::Off;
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
				bool selected = m_RTGridMode == ERenderTargetGridMode::Off && !m_ShowFinalComposed && (name == m_SelectedRTName);
				if (ImGui::MenuItem(label.c_str(), nullptr, selected))
				{
					m_RTGridMode = ERenderTargetGridMode::Off;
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
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.VertexSnap").c_str(),
			sm.GetShortcutHint("Viewport.ToggleVertexSnap"), m_VertexSnapToggle))
			m_VertexSnapToggle = !m_VertexSnapToggle;
		if (ImGui::MenuItem(LOCAL_LABEL("Viewport.SurfaceSnap").c_str(),
			sm.GetShortcutHint("Viewport.ToggleSurfaceSnap"), m_SurfaceSnapEnabled))
			m_SurfaceSnapEnabled = !m_SurfaceSnapEnabled;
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
#if BAM_WITH_TERRAIN_MODULE
	if (TerrainEditor::Get() && TerrainEditor::Get()->IsSculptingActive()) return;
#endif
	if (!imageHovered || !InputManager::Get().IsMouseButtonDown(EMouseButton::Left) || !ImGui::IsWindowHovered() ||
		ImGui::IsAnyItemActive() || ImGuizmo::IsOver() || ImGuizmo::IsUsing() ||
		ImViewGuizmo::IsOver() || ImViewGuizmo::IsUsing() ||
		InputManager::Get().IsMouseButtonPressed(EMouseButton::Right) || SelectionManager::Get().IsPrimarySelectionLocked()) return;
	const auto screenMouse = InputManager::Get().GetScreenMousePosition();
	const ImVec2 mouse(screenMouse.x, screenMouse.y);
	vec2 uv;
	if (!PickingManager::TryGetViewportUV(vec2(mouse.x, mouse.y), vec2(m_ImageScreenPos.x, m_ImageScreenPos.y),
		vec2(m_ImageSize.x, m_ImageSize.y), uv)) return;
	if (Entity overlayEntity = PickOverlayEntity(mouse))
	{
		m_PickingRequest.pending = false;
		auto& selection = SelectionManager::Get();
		if (InputManager::Get().IsCtrlPressed())
			selection.AddToEntitySelection(overlayEntity);
		else
			selection.SetSelectedEntity(overlayEntity);
		return;
	}
	auto* target = RenderTargetManager::Get().GetRenderTarget(m_Name + L"_GBuffer_Picking");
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
	Entity picked{};
	if (request.mode == EScenePickingMode::GPUId)
	{
		if (request.frameSerial != picking.GetCompletedPickingFrameSerial() ||
			!picking.HasPickingPass(m_GeometryPassID)) return;
		auto* target = RenderTargetManager::Get().GetRenderTarget(m_Name + L"_GBuffer_Picking");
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
		if (!std::isfinite(pixel.r) || pixel.r < 0.0f || pixel.r > 16777215.0f || std::floor(pixel.r) != pixel.r)
			return;
		const uint32 pickingId = static_cast<uint32>(pixel.r);
		const auto subobject = picking.ResolvePickingSubobject(pickingId);
		if (subobject && subobject->source == entt::type_hash<TerrainComponent>::value())
		{
			selection.SelectFoliage(subobject->entity, subobject->index, subobject->revision, request.additive);
			return;
		}
		picked = picking.ResolvePickingEntity(pickingId);
		if (pixel.r != 0.0f && !picked) return;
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
Entity SceneViewportPanel::PickOverlayEntity(const ImVec2& mousePos) const
{
	if ((!m_ShowLightOverlay && !m_ShowCameraOverlay && !m_ShowVolumeOverlay) || !m_CameraController) return Entity::Null();
	const std::optional<CameraBuffer> cameraBuffer = const_cast<SceneViewportPanel*>(this)->GetActiveCameraBuffer();
	if (!cameraBuffer.has_value()) return Entity::Null();
	Scene* activeScene = SceneManager::Get().GetCurrentScene();
	if (!activeScene) return Entity::Null();
	ImFont* font = ImGui::GetFont();
	if (!font) return Entity::Null();
	const mat4 viewProj = cameraBuffer->viewProjMatrix;
	const vec3 cameraPos = cameraBuffer->cameraPosition;
	const float baseFontSize = ImGui::GetFontSize();
	auto& registry = activeScene->GetRegistry();
	Entity closestEntity{};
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
				if (Entity candidate = activeScene->FindEntity(handle))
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

void SceneViewportPanel::FocusSelectedEntity()
{
	if (m_CameraController)
		m_CameraController->FocusEntity(SelectionManager::Get().GetPrimarySelectedEntity());
}

void SceneViewportPanel::FocusWorldPoint(const Engine::vec3& worldPos, float distance)
{
	const float clampedDist = std::clamp(distance, 4.0f, 1000.0f);
	// 대상 지점을 45도 위에서 내려다보는 안정적인 시점으로 즉시 안내한다.
	(void)LookAtWorldPoint(worldPos + Engine::vec3(0.0f, clampedDist * 0.7f, clampedDist * 0.7f), worldPos);
}

bool SceneViewportPanel::LookAtWorldPoint(const Engine::vec3& cameraPos, const Engine::vec3& worldPos)
{
	if (!m_CameraController) return false;
	auto* transform = m_CameraController->GetTransformComponent();
	if (!transform) return false;

	const Engine::vec3 delta = worldPos - cameraPos;
	if (glm::dot(delta, delta) < 1.0e-6f) return false;
	const Engine::vec3 forwardDir = glm::normalize(delta);
	const float pitch = -glm::degrees(std::asin(std::clamp(forwardDir.y, -1.0f, 1.0f)));
	const float yaw = glm::degrees(std::atan2(forwardDir.x, forwardDir.z));
	const Engine::vec3 euler(std::clamp(pitch, -89.0f, 89.0f), yaw, 0.0f);
	(void)transform->SetLocalPosition(cameraPos);
	(void)transform->SetEulerRotation(euler);
	m_CameraController->SetPivotPoint(worldPos);
	m_CameraController->SetControlRotation(euler);
	m_CameraController->RefreshMatrices();
	Focus();
	return true;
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

#pragma region Selection Overlays
void DrawSelectedCamera2DRoom(Engine::Scene* scene, DebugRenderer& debugRenderer)
{
	const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (!scene || !selected || selected.GetScene() != scene)
		return;

	auto& world = scene->GetRegistry();
	const auto entity = selected.GetEntityHandle();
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
	const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (!scene || !selected || selected.GetScene() != scene)
		return;

	auto& world = scene->GetRegistry();
	const auto entity = selected.GetEntityHandle();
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
	const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
	if (!scene || !selected || selected.GetScene() != scene)
		return;

	auto& world = scene->GetRegistry();
	const auto entity = selected.GetEntityHandle();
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
#pragma endregion
