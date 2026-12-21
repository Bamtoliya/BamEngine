#pragma once
#include "Editor_Includes.h"
#include "Entity.h"
#include "ChannelFilter.h"
#include "PostProcess.h"
#include "ViewportDeferredPipeline.h"
#include "Grid.h"
#include "CameraBuffer.h"
#include <entt/entt.hpp>
#include <memory>
#include <string>
#include "InputMap.h"
#include "ImGuiSplitter.h"
#include <unordered_set>

BEGIN(Engine)
class Scene;
class RHITexture;
struct BoundingBox;
struct HeightfieldDrawData;
END

BEGIN(Editor)

class EditorCameraController;

class PreviewViewportWidget
{
public:
	PreviewViewportWidget() = default;
	~PreviewViewportWidget();

	void Initialize(const std::wstring& widgetId, uint32 width = 512, uint32 height = 512, bool enableGrid = true);
	void Free();

	// ── 씬 & 엔티티 인터페이스 ──
	[[nodiscard]] Engine::Scene* GetScene() const { return m_PreviewScene; }
	[[nodiscard]] entt::registry& GetRegistry();
	Engine::Entity CreateEntity(const std::wstring& name = L"PreviewEntity");
	void SetupDefaultStudioLighting();

	// ── 카메라 & 조작 인터페이스 ──
	[[nodiscard]] EditorCameraController* GetCameraController() const { return m_CameraController; }
	void FocusTarget(const Engine::vec3& targetPos, Engine::f32 distance = 3.5f);
	bool SetModelFocusTarget(Engine::Entity model, bool refocus = true);
	void SetCameraSpeed(Engine::f32 speed);

	// ── 프레임 틱 및 렌더링 ──
	void BeginFrame(Engine::f32 dt);
	void Submit(Engine::f32 dt);
	void Draw(const ImVec2& size = ImVec2(0.0f, 0.0f));
	void DrawModelMeshVisibility(Engine::Entity model);

	// ── 상태 조회 ──
	[[nodiscard]] bool IsHovered() const { return m_IsHovered; }
	[[nodiscard]] bool IsFocused() const { return m_IsFocused; }
	[[nodiscard]] uint32 GetWidth() const { return m_Width; }
	[[nodiscard]] uint32 GetHeight() const { return m_Height; }

	// ── 뷰포트 화면 영역 조회 ──
	[[nodiscard]] ImVec2 GetViewportScreenPos() const { return m_ViewportScreenPos; }
	[[nodiscard]] ImVec2 GetViewportSize() const { return m_DrawnSize; }

	// ── 텍스처 조회 ──
	[[nodiscard]] const std::wstring& GetDisplayRTName() const { return m_DisplayRTName; }
	[[nodiscard]] const std::wstring& GetGBufferDiffuseRTName() const { return m_Pipeline.GetDiffuseRTName(); }
	[[nodiscard]] const std::wstring& GetGBufferNormalRTName() const { return m_Pipeline.GetNormalRTName(); }
	[[nodiscard]] const std::wstring& GetGBufferPositionRTName() const { return m_Pipeline.GetPositionRTName(); }
	[[nodiscard]] const Engine::vec3& GetFocusPosition() const { return m_FocusPosition; }
	[[nodiscard]] Engine::f32 GetFocusDistance() const { return m_FocusDistance; }
	bool TryGetFocusedModelBounds(Engine::BoundingBox& outBounds) const;
	void SetCameraFromDirection(const Engine::vec3& targetPos, const Engine::vec3& dirFromTarget, Engine::f32 distance);
	// 임포스터 베이킹 등 UI 창 크기·비율·사용자 FOV와 무관하게 고정 해상도·FOV로 캡처해야 할 때 사용한다.
	void SetBakeViewportOverride(uint32 width, uint32 height, Engine::f32 fovDegrees);
	void ClearBakeViewportOverride();
	[[nodiscard]] Engine::RHITexture* GetPreviewRHITexture() const;
	[[nodiscard]] PostProcessChain& GetPostProcessChain() { return m_PostProcessChain; }
	[[nodiscard]] const PostProcessChain& GetPostProcessChain() const { return m_PostProcessChain; }

	static void BeginShortcutFrame() { s_ShortcutTarget = nullptr; }
	static PreviewViewportWidget* GetShortcutTarget() { return s_ShortcutTarget; }
	static void ApplyGlobalCameraPreferences(float speed, float fov);
	// 3점 스튜디오 조명(Key/Fill/Rim)을 지정 레지스트리에 배치한다.
	static void CreateDefaultStudioLights(entt::registry& registry, std::array<entt::entity, 3>& outLights);
	// 스카이/동적 IBL 프로브 환경을 지정 레지스트리에 배치한다.
	// 반환값은 하늘 돔 엔티티다(생성하지 못하면 entt::null).
	static entt::entity CreateDefaultStudioEnvironment(entt::registry& registry);
	// 스튜디오 하늘의 환경광 세기(IBLIntensity)를 설정한다. 프리뷰와 썸네일이 같은 경로로 적용한다.
	static void ApplyStudioAmbient(entt::registry& registry, float ambientIntensity);
	bool CanFocusTarget() const;
	void RefocusTarget();
	void ToggleGrid() { SetGridVisible(!m_ShowGrid); }
	void SetGridVisible(bool visible)
	{
		m_ShowGrid = visible;
		if (m_ShowGrid) m_Grid.Show();
		else m_Grid.Hide();
	}
	[[nodiscard]] bool IsGridVisible() const { return m_ShowGrid; }
	// 이펙트 편집용 배경. Sky: 스튜디오 하늘, SolidColor: 하늘을 끄고 단색, DarkRoom: 하늘·조명·환경광을 모두 끈 완전 암실.
	enum class EPreviewBackdrop : uint8 { Sky = 0, SolidColor = 1, DarkRoom = 2 };
	void SetBackdrop(EPreviewBackdrop mode) { m_Backdrop = mode; }
	[[nodiscard]] EPreviewBackdrop GetBackdrop() const { return m_Backdrop; }
	void SetBackdropColor(const Engine::vec4& color) { m_BackdropColor = color; }
	// 오버레이 툴바에 배경 팝업 버튼을 표시한다. 이펙트 시인이 필요한 패널만 켠다.
	void SetBackdropControlsVisible(bool visible) { m_ShowBackdropControls = visible; }
	void SetStudioLightMultiplier(float multiplier) { m_StudioLightMultiplier = std::max(multiplier, 0.0f); }

	// 호스트(타임라인 등)가 finalBoneMatrices를 직접 계산할 때 켠다.
	// 위젯은 Animator를 진행하지 않고, 오버레이에 모션 재생 버튼 대신 바인드 포즈 토글을 표시한다.
	void SetHostPoseControl(bool enabled) { m_HostPoseControl = enabled; }
	[[nodiscard]] bool IsBindPoseShown() const { return m_HostPoseControl && m_ShowBindPose; }

	[[nodiscard]] float GetStudioLightMultiplier() const { return m_StudioLightMultiplier; }
private:
	bool EnsureDummyTerrainData(Engine::HeightfieldDrawData& outData);
	bool TryGetModelBounds(entt::entity root, Engine::BoundingBox& bounds) const;
	bool FrameModelBounds(const Engine::BoundingBox& bounds);
	void ApplyFocus(const Engine::vec3& targetPos, Engine::f32 distance);
	void CheckResize(uint32 targetWidth, uint32 targetHeight);
	void DrawOverlayToolbar();
	void DrawRenderTargetPopup();
	void DrawPreviewLightingPopup();
	void DrawBackdropPopup();
	void DrawBoneOverlayPopup();
	void DrawBoneOverlay();
private:
	inline static std::unordered_set<PreviewViewportWidget*> s_ActiveWidgets;

	std::wstring m_Id;
	uint32 m_Width = 512;
	uint32 m_Height = 512;
	uint32 m_PendingWidth = 0;
	uint32 m_PendingHeight = 0;
	bool m_BakeOverrideActive = false;
	Engine::f32 m_SavedBakeFov = 60.0f;
	ImVec2 m_ViewportScreenPos{ 0.0f, 0.0f };
	ImVec2 m_DrawnSize{ 512.0f, 512.0f };

	// 렌더링 파이프라인 & 후처리
	ViewportDeferredPipeline m_Pipeline;
	PostProcessChain m_PostProcessChain;
	std::wstring m_DisplayRTName;

	// 독립 씬 & 카메라
	Engine::Scene* m_PreviewScene = nullptr;
	EditorCameraController* m_CameraController = nullptr;

	// 바닥 그리드
	Grid m_Grid;
	bool m_ShowGrid = true;

	// UI 상호작용 상태
	bool m_IsHovered = false;
	bool m_IsFocused = false;
	inline static PreviewViewportWidget* s_ShortcutTarget = nullptr;
	Engine::vec3 m_FocusPosition = Engine::vec3(0.0f);
	Engine::f32 m_FocusDistance = 3.0f;
	entt::entity m_FocusModel = entt::null;
	bool m_ModelFocusPending = false;
	std::optional<Engine::EMouseButton> m_CameraDragButton;

	// 빛
	std::optional<std::array<float, 3>> m_PreviewLightDraft;
	float m_PreviewAmbientDraft = 1.0f;
	std::array<entt::entity, 3> m_StudioLights{ entt::null, entt::null, entt::null };
	f32 m_StudioLightMultiplier = 1.0f;
	entt::entity m_SkyDomeEntity = entt::null;
	EPreviewBackdrop m_Backdrop = EPreviewBackdrop::Sky;
	Engine::vec4 m_BackdropColor{ 0.18f, 0.18f, 0.19f, 1.0f };
	bool m_ShowBackdropControls = false;

	// 본 포즈 제어
	bool m_HostPoseControl = false;
	bool m_ShowBindPose = false;
	bool m_ShowBoneJoints = false;
	bool m_ShowBoneAxes = false;
	bool m_ShowBoneNames = false;

	// 채널 필터링
	std::wstring m_SelectedRTName;
	ChannelFilter m_ChannelFilter;

	// 지형 머티리얼 프리뷰용 더미 텍스처
	std::shared_ptr<Engine::RHITexture> m_DummyTerrainHeightmap;
	std::shared_ptr<Engine::RHITexture> m_DummyTerrainSplatmap;
	std::shared_ptr<Engine::RHITexture> m_DummyTerrainSplatmapExtra;
};

END
