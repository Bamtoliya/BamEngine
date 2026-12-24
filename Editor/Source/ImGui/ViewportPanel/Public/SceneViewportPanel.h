#pragma once

#include "CameraViewportPanel.h"
#include "Entity.h"
#include "DebugRenderer.h"
#include "Grid.h"
#include "ViewportDeferredPipeline.h"
#include "SceneEditHistory.h"
#include "SplineComponent.h"
#include "TerrainComponent.h"
#include "GizmoHelper.h"

#include <atomic>
#include <future>

BEGIN(Engine)
class NavMesh;
struct PostProcessComponent;
struct TerrainComponent;
END

BEGIN(Editor)

enum class EScenePickingMode : uint8
{
	GPUId,
	RayBounds,
};

enum class EViewportLayoutMode : uint8
{
	Single = 0,
	Split2Horizontal,
	Split2Vertical,
	Split4Quad,
};

enum class ESplitPaneViewType : uint8
{
	Top = 0,
	Front,
	Side,
	Back,
	Left,
	Bottom,
	Perspective,
	SceneCamera,
};

enum class EViewportVisualizationMode : uint8
{
	Lit = 0,
	Unlit,
	Wireframe,
	Albedo,
	Normal,
	Roughness,
	Metallic,
	Depth,
	Overdraw,
	LightingOnly,
};

enum class ERenderTargetGridMode : uint8
{
	Off = 0,
	Grid2x2,
	Grid3x3,
};

struct SceneViewportPanelDesc : public CameraViewportPanelDesc
{

};

class SceneViewportPanel : public CameraViewportPanel, public IGizmoHost
{
	using DESC = SceneViewportPanelDesc;
#pragma region Constructor&Destructor
public:
	SceneViewportPanel() { m_Name = L"Scene Viewport"; }
	virtual ~SceneViewportPanel();
protected:
	EResult OnInitialize(void* arg) override;
public:
	virtual void Free();
	virtual PostProcessChain* GetPostProcessChain() override { return &m_PostProcessChain; }
	virtual const PostProcessChain* GetPostProcessChain() const override { return &m_PostProcessChain; }
public:
	virtual EShortcutContext GetShortcutContext() const override { return EShortcutContext::Viewport; }
	static SceneViewportPanel* GetActiveSceneViewport() { return s_ActiveSceneViewport; }
	bool IsRealtime() const { return m_IsRealtime; }
	void SetRealtime(bool realtime) { m_IsRealtime = realtime; }
	void ToggleRealtime() { m_IsRealtime = !m_IsRealtime; }
	void RequestUnthrottledFrames(uint32 count) { m_ForcedUnthrottledFrames = std::max(m_ForcedUnthrottledFrames, count); }
	[[nodiscard]] bool HasForcedUnthrottledFrames() const noexcept { return m_ForcedUnthrottledFrames > 0; }
	void ToggleSnap() { ToggleGizmoSnap(); } // 기존 호출부 하위 호환
	void ToggleGrid() { m_Grid.Toggle(); }
	EViewportLayoutMode GetLayoutMode() const { return m_LayoutMode; }
	void SetLayoutMode(EViewportLayoutMode mode) { m_LayoutMode = mode; }
	void CycleLayoutMode();
	EViewportVisualizationMode GetVisualizationMode() const { return m_VisualizationMode; }
	void SetVisualizationMode(EViewportVisualizationMode mode);
	ERenderTargetGridMode GetRenderTargetGridMode() const { return m_RTGridMode; }
	void SetRenderTargetGridMode(ERenderTargetGridMode mode);
	bool IsCameraPiPEnabled() const { return m_CameraPiPEnabled; }
	void SetCameraPiPEnabled(bool enabled) { m_CameraPiPEnabled = enabled; }
	void ToggleCameraPiP() { m_CameraPiPEnabled = !m_CameraPiPEnabled; }
	bool IsVertexSnapEnabled() const { return m_VertexSnapToggle; }
	void SetVertexSnapEnabled(bool enabled) { m_VertexSnapToggle = enabled; }
	void ToggleVertexSnap() { m_VertexSnapToggle = !m_VertexSnapToggle; }
	bool IsSurfaceSnapEnabled() const { return m_SurfaceSnapEnabled; }
	void SetSurfaceSnapEnabled(bool enabled) { m_SurfaceSnapEnabled = enabled; }
	void ToggleSurfaceSnap() { m_SurfaceSnapEnabled = !m_SurfaceSnapEnabled; }
	bool IsGridVisible() const;
	void SetGridVisible(bool visible);
	bool IsDrawColliders() const { return m_DebugRenderer.IsDrawColliders(); }
	void SetDrawColliders(bool draw) { m_DebugRenderer.SetDrawColliders(draw); }
	bool IsDrawGameplayGizmos() const { return m_DebugRenderer.IsDrawGameplayGizmos(); }
	void SetDrawGameplayGizmos(bool draw) { m_DebugRenderer.SetDrawGameplayGizmos(draw); }
	bool IsShowNavGridOverlay() const { return m_DebugRenderer.IsShowNavGridOverlay(); }
	void SetShowNavGridOverlay(bool show) { m_DebugRenderer.SetShowNavGridOverlay(show); }
	bool IsShowNavMeshOverlay() const { return m_DebugRenderer.IsShowNavMeshOverlay(); }
	void SetShowNavMeshOverlay(bool show) { m_DebugRenderer.SetShowNavMeshOverlay(show); }
	bool IsShowFinalComposed() const { return m_ShowFinalComposed; }
	void SetShowFinalComposed(bool show) { m_ShowFinalComposed = show; }
	const std::wstring& GetSelectedRenderTargetName() const { return m_SelectedRTName; }
	std::vector<std::wstring> GetAvailableRenderTargetNames() const;
	bool SetPreviewRenderTarget(const std::wstring& rtName);
	ChannelFilter& GetChannelFilter() { return m_ChannelFilter; }
	const ChannelFilter& GetChannelFilter() const { return m_ChannelFilter; }
	ViewportDeferredPipeline& GetDeferredPipeline() { return m_Pipeline; }
	const ViewportDeferredPipeline& GetDeferredPipeline() const { return m_Pipeline; }
	std::vector<ViewportPassInfo>& GetPassOptions() { return m_PassOptions; }
	const std::vector<ViewportPassInfo>& GetPassOptions() const { return m_PassOptions; }
	void ToggleNavGridOverlay() { m_DebugRenderer.ToggleShowNavGridOverlay(); }
	void BakeSceneNavGrid();
	bool HasActiveNavGrid() const;
	void ToggleNavMeshOverlay() { m_DebugRenderer.ToggleShowNavMeshOverlay(); }
	void BakeSceneNavMesh();
	bool HasActiveNavMesh() const;
	static bool IsNavMeshBakeInProgress() { return s_NavMeshBakeInProgress.load(std::memory_order_relaxed); }
	void FocusSelectedEntity();
	// 미니맵·파티션 패널에서 지정한 월드 좌표로 에디터 카메라를 즉시 이동(안내)한다(L2-4).
	void FocusWorldPoint(const Engine::vec3& worldPos, float distance = 40.0f);
	// 에디터 카메라를 position에 두고 target을 바라보게 즉시 옮긴다. 두 점이 겹치거나 카메라가 없으면 false.
	bool LookAtWorldPoint(const Engine::vec3& position, const Engine::vec3& target);
	std::optional<Engine::vec3> GetEditorCameraPosition() const;
	std::optional<Engine::vec3> GetEditorCameraForward() const;
	void RequestHDRCaptureFromCurrentLocation();

	void SelectSplinePoint(Engine::Scene* scene, entt::entity entity, int index);
private:
	inline static SceneViewportPanel* s_ActiveSceneViewport = nullptr;
#pragma endregion

#pragma region Workspace Settings
public:
	void RestoreViewportState(const ViewportWorkspace& state) override;
	ViewportWorkspace CaptureViewportState() const override;
#pragma endregion

#pragma region Prepare Rendering Pipeline
private:
	void PrepareRenderTargetsAndPasses(uint32 width, uint32 height);
	void PreparePipelines();
#pragma endregion

#pragma region Loop
public:
	virtual void Update(f32 dt) override;
	void SubmitFrame(f32 dt);
public:
	virtual void Draw() override;
#pragma endregion

#pragma region Custom Draws
protected:
	virtual void DrawCustomOptions() override;
	float GetCustomOptionsWidth() const override;
	virtual void DrawCustomViewport() override;
#pragma endregion

#pragma region Options Bar
protected:
	void DrawSceneRenderTargetMenu();
	void DrawGizmoMenu();
	void DrawDebugMenu();
	void DrawPostProcessMenu();
	void DrawRenderPassMenu();
	void DrawPickingMenu();
	void DrawLayoutMenu();
	void DrawVisualizationCombo();
#pragma endregion

#pragma region Overlay
protected:
	void DrawImGuizmo(bool imageHovered);
	bool ApplySurfaceOrVertexSnap(Engine::Scene& scene, entt::entity entity, glm::mat4& inOutWorldMatrix, const CameraBuffer& camera);
	void DrawVisualizationOverlay();
	void DrawCameraPiPOverlay();
	void DrawSplitSecondaryPanes(const ImVec2& origin, const ImVec2& totalSize);
	void DrawSplitPane(int paneIndex, const ImVec2& paneMin, const ImVec2& paneMax);
	void InitializeDefaultRTGridSlots();
	void DrawRenderTargetGrid(const ImVec2& origin, const ImVec2& totalSize);
	void SubmitSecondaryViewports(Engine::Scene* activeScene, const CameraBuffer& primaryCamera);
	bool DrawNavMeshLandingGizmo(Engine::Scene& scene, entt::entity entity, const mat4& ownerWorld,
		const CameraBuffer& camera, bool imageHovered, const float* snap);
	void DrawImViewGuizmo();
protected:
	void DrawLightOverlay();
	void DrawCameraOverlay();
	// 데칼·프로브 GI 볼륨은 자기 표면이 없어 메시 피킹으로 고를 수 없으므로 상자 중심에 아이콘을 두고 그 아이콘으로 고른다.
	void DrawVolumeOverlay();
	void DrawSelectionLocked();
	// 우클릭(이동 없이 뗄 때)으로 마우스 위치에 여는 컨텍스트 메뉴. 우클릭 드래그는 카메라 조작이므로 메뉴를 열지 않는다.
	void DrawSceneContextMenu(bool imageHovered);
	// 화면 위치 아래의 월드 지점(메시 삼각형과 지형 중 가까운 쪽). 맞는 것이 없으면 nullopt.
	[[nodiscard]] std::optional<vec3> PickWorldPoint(const vec2& screenPosition);
#pragma endregion

#pragma region Resolution & Aspect
protected:
	EResult ResizeRenderTargets(uint32 width, uint32 height) override;
#pragma endregion

#pragma region Render Passes
private:
	bool SyncPostProcess(Engine::Scene& scene, entt::entity entity, const Engine::PostProcessComponent& source);
	void SubmitPostProcessPass(f32 dt, uint32& slot, std::wstring& currentRT);
	void SubmitUIOverlayPass(const wstring& currentRT);
#pragma endregion

#pragma region Inputs
private:
	void CapturePickingRequest(bool imageHovered);
	void ProcessPickingRequest();
private:
	bool ScreenPosToRay(const ImVec2& mousePos, Engine::Ray& ray, float& maxDistance);
	Engine::Entity PickOverlayEntity(const ImVec2& mousePos) const;
#pragma endregion

#pragma region Camera
protected:
	void RequestProjectionMode(bool perspective) override;
#pragma endregion


private:
	std::optional<CameraBuffer> GetActiveCameraBuffer();
	void HandleTerrainSculpting(bool imageHovered);
	// 속성 페인트 중 지형 속성 맵(이동 불가·물)을 정점 점으로 그린다.
	void DrawTerrainAttributeOverlay(const Engine::TerrainComponent& terrain, const glm::mat4& worldMatrix);
	bool HandleTilemapPainting(bool imageHovered);

private:
	bool m_IsTilemapPaintingActive = false;
	bool m_IsRampDragging = false;
	Engine::vec3 m_RampStartWorldPos{ 0.0f };
	Engine::vec3 m_RampEndWorldPos{ 0.0f };
	Engine::vec3 m_LastSculptDabWorldPos{ 0.0f };
	bool m_HasLastSculptDab = false;
	uint32 m_SculptDabIndex = 0;
	entt::entity m_TilemapStrokeEntity = entt::null;
	uint64 m_TilemapStrokeRevision = 0;
	vec2 m_TileBoxFillStartCell{ 0.0f, 0.0f };
	bool m_IsTileBoxFillDragging = false;

#pragma region Spline
private:
	void DrawSelectedSpline(Engine::Scene* scene);
	// 선택한 DecalComponent의 투영 상자와 투영 방향(상자의 로컬 z)
	void DrawSelectedDecal(Engine::Scene* scene);
	// 선택한 프로브 GI 볼륨의 상자와 프로브 위치(벽 밖으로 옮기기 전)
	void DrawSelectedProbeVolume(Engine::Scene* scene);
	bool DrawSplinePointEditor(bool imageHovered);
	void ResetSplinePointSelection();
	void StopSplinePointDrag();

	ImGuizmo::OPERATION m_SplinePointDragOperation = static_cast<ImGuizmo::OPERATION>(0);
	mat4 m_SplinePointDragOwnerWorld{ 1.0f };

	Engine::Scene* m_SplinePointScene = nullptr;
	entt::entity m_SplinePointEntity = entt::null;
	uint64 m_SplinePointOwnerId = 0;
	uint64 m_SplinePointRevision = 0;
	int m_SplinePointIndex = -1;

	std::vector<Engine::SplinePoint> m_SplinePointExpected;
	bool m_SplinePointWasUsing = false;
	bool m_NavMeshLandingEdited = false;
	bool m_ContextMenuArmed = false;
	vec2 m_ContextMenuPressPos{};
	std::optional<vec3> m_ContextMenuWorldPoint;
	bool m_SplinePointBlockUntilRelease = false;

	static constexpr size_t MaxSplinePreviewSegments = 256;

	std::vector<Engine::SplinePoint> m_SplinePreviewSource;
	std::vector<vec3> m_SplinePreviewSamples;
	bool m_SplinePreviewClosed = false;
	bool m_SplinePreviewCached = false;
#pragma endregion

#pragma region Member Variables
private:
	vector<ViewportPassInfo> m_PassOptions;
	ViewportDeferredPipeline m_Pipeline;
	// Render Passes
	RenderPassID m_GeometryPassID = INVALID_PASS_ID;
	RenderPassID m_LightingPassID = INVALID_PASS_ID;
	RenderPassID m_DebugPassID = INVALID_PASS_ID;
	RenderPassID m_ShadowPassID = INVALID_PASS_ID;
	RenderPassID m_PointShadowPassID = INVALID_PASS_ID;
	RenderPassID m_ForwardPassID = INVALID_PASS_ID;
	RenderPassID m_ForwardTransparentPassID = INVALID_PASS_ID;
	RenderPassID m_ChannelPreviewPassID = INVALID_PASS_ID;
	RenderPassID m_UIOverlayPassID = INVALID_PASS_ID;
	// 하위 호환 및 RT 메뉴 캐시 (m_Pipeline에서 공급받음)
	wstring m_ShadowDepthName;
	wstring m_PointShadowDepthName;
	wstring m_LightingColorName;
	wstring m_FinalComposedRTName;
	vector<wstring> m_OwnedRTNames;
	bool m_ShowFinalComposed = true;
	ERenderTargetGridMode m_RTGridMode = ERenderTargetGridMode::Off;
	std::array<wstring, 9> m_RTGridSlots;
	bool m_RTGridInitialized = false;
	char m_RTGridSearch[256] = {};
private:
	PostProcessChain m_PostProcessChain;
	string m_DefaultPostProcessSettings;
	string m_LastPostProcessPreset;
	string m_LastPostProcessSettings;
	Engine::Scene* m_LastBoundScene = nullptr;
	entt::entity m_LastPostProcessEntity = entt::null;
	bool m_PostProcessStateUsable = true;
	// Grid
	Grid m_Grid;
	bool m_ShowGrid = { true };
	bool m_IsRealtime = false;
	uint32 m_ForcedUnthrottledFrames = 0;
private:
	EScenePickingMode m_PickingMode = EScenePickingMode::GPUId;
	struct PickingRequest
	{
		bool pending = false;
		bool additive = false;
		EScenePickingMode mode = EScenePickingMode::GPUId;
		vec2 uv = vec2(0.0f);
		Engine::Ray ray{};
		float maxDistance = 0.0f;
		uint64 frameSerial = 0;
		uint32 width = 0;
		uint32 height = 0;
	};
	PickingRequest m_PickingRequest;

#pragma region Guizmo 
private://3D
	bool m_GizmoShowBounds = { false };
protected:
	DebugRenderer m_DebugRenderer;
protected:
	bool m_ShowLightOverlay = { true };
	bool m_ShowCameraOverlay = { true };
	bool m_ShowVolumeOverlay = { true };
	EViewportLayoutMode m_LayoutMode = EViewportLayoutMode::Single;
	EViewportVisualizationMode m_VisualizationMode = EViewportVisualizationMode::Lit;
	int32 m_ActivePaneIndex = 0;
	bool m_CameraPiPEnabled = false;
	bool m_VertexSnapToggle = false;
	bool m_SurfaceSnapEnabled = false;
	float m_SplitOrthoSize = 20.0f;

	struct SplitPaneState
	{
		ESplitPaneViewType ViewType = ESplitPaneViewType::Top;
		entt::entity CameraEntity = entt::null;
		float OrthoSize = 20.0f;
		std::unique_ptr<ViewportDeferredPipeline> Pipeline;
		uint32 Width = 0;
		uint32 Height = 0;
	};
	std::array<SplitPaneState, 3> m_SplitPanes = {
		SplitPaneState{ ESplitPaneViewType::Top },
		SplitPaneState{ ESplitPaneViewType::Front },
		SplitPaneState{ ESplitPaneViewType::Side }
	};
	std::unique_ptr<ViewportDeferredPipeline> m_CameraPiPPipeline;
	uint32 m_CameraPiPWidth = 0;
	uint32 m_CameraPiPHeight = 0;
private:
	// 스트로크가 처음 건드린 타일의 지형 값(R2-3). 스트로크가 끝나면 이 값으로 Undo의 before를 만든다.
	std::vector<std::pair<entt::entity, Engine::TerrainComponent>> m_SculptTileBefore;
	bool m_IsSculptStrokeActive = false;
	bool m_SculptModified = false;
#pragma endregion

#pragma region Camera
private:
	struct PerspectiveView
	{
		vec3 Position;
		vec3 Rotation;
		vec3 Pivot;
	};

	std::optional<PerspectiveView> m_LastPerspectiveView;
	std::optional<vec3> m_LastXYPosition;
#pragma endregion

#pragma region HDR Capture
private:
	void ProcessHDRCapture(Engine::Scene* activeScene);
	void CancelHDRCapture();

	struct HDRCaptureState
	{
		static constexpr uint32 FaceSize = 512;
		static constexpr uint32 EquirectWidth = 1024;
		static constexpr uint32 EquirectHeight = 512;

		bool Active = false;
		vec3 Origin{ 0.0f };
		f32 FarPlane = 10000.0f;
		std::wstring OutputPath;
		Engine::Scene* TargetScene = nullptr;
		int32 SubmittedFace = -1;
		int32 NextFace = 0;
		ViewportDeferredPipeline Pipeline;
		std::array<std::vector<uint8>, 6> FacePixels;
	};
	HDRCaptureState m_HDRCapture;
#pragma endregion

#pragma region NavMesh Bake
private:
	void PollNavMeshBake();
	void CancelNavMeshBake();

	struct NavMeshBakeResult
	{
		bool Success = false;
		std::shared_ptr<Engine::NavMesh> NavMesh;
	};

	struct NavMeshBakeState
	{
		bool Active = false;
		bool StartedInEdit = false;
		bool SawPlay = false;
		Engine::Scene* TargetScene = nullptr;
		std::future<NavMeshBakeResult> Future;
	};
	NavMeshBakeState m_NavMeshBake;
	inline static std::atomic<bool> s_NavMeshBakeInProgress{ false };
#pragma endregion

};
END
