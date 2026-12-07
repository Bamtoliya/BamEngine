#pragma once
#include "Editor_Includes.h"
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
class Entity;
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
	Engine::Entity& CreateEntity(const std::wstring& name = L"PreviewEntity");
	void SetupDefaultStudioLighting();

	// ── 카메라 & 조작 인터페이스 ──
	[[nodiscard]] EditorCameraController* GetCameraController() const { return m_CameraController; }
	void FocusTarget(const Engine::vec3& targetPos, Engine::f32 distance = 3.5f);
	bool SetModelFocusTarget(const Engine::Entity& model, bool refocus = true);
	void SetCameraSpeed(Engine::f32 speed);

	// ── 프레임 틱 및 렌더링 ──
	void BeginFrame(Engine::f32 dt);
	void Submit(Engine::f32 dt);
	void Draw(const ImVec2& size = ImVec2(0.0f, 0.0f));

	// ── 상태 조회 ──
	[[nodiscard]] bool IsHovered() const { return m_IsHovered; }
	[[nodiscard]] bool IsFocused() const { return m_IsFocused; }
	[[nodiscard]] uint32 GetWidth() const { return m_Width; }
	[[nodiscard]] uint32 GetHeight() const { return m_Height; }

	// ── 뷰포트 화면 영역 조회 ──
	[[nodiscard]] ImVec2 GetViewportScreenPos() const { return m_ViewportScreenPos; }
	[[nodiscard]] ImVec2 GetViewportSize() const { return ImVec2(static_cast<float>(m_Width), static_cast<float>(m_Height)); }

	// ── 텍스처 조회 ──
	[[nodiscard]] const std::wstring& GetDisplayRTName() const { return m_DisplayRTName; }
	[[nodiscard]] Engine::RHITexture* GetPreviewRHITexture() const;
	[[nodiscard]] PostProcessChain& GetPostProcessChain() { return m_PostProcessChain; }
	[[nodiscard]] const PostProcessChain& GetPostProcessChain() const { return m_PostProcessChain; }

	static void BeginShortcutFrame() { s_ShortcutTarget = nullptr; }
	static PreviewViewportWidget* GetShortcutTarget() { return s_ShortcutTarget; }
	static void ApplyGlobalCameraPreferences(float speed, float fov);
	// 3점 스튜디오 조명(Key/Fill/Rim)을 지정 레지스트리에 배치한다.
	static void CreateDefaultStudioLights(entt::registry& registry, std::array<entt::entity, 3>& outLights);
	// 스카이/동적 IBL 프로브 환경을 지정 레지스트리에 배치한다.
	static void CreateDefaultStudioEnvironment(entt::registry& registry);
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
	void SetBackgroundColor(const Engine::vec4& color) { m_Pipeline.SetClearColor(color); }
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
	void DrawBoneOverlayPopup();
	void DrawBoneOverlay();
private:
	inline static std::unordered_set<PreviewViewportWidget*> s_ActiveWidgets;

	std::wstring m_Id;
	uint32 m_Width = 512;
	uint32 m_Height = 512;
	ImVec2 m_ViewportScreenPos{ 0.0f, 0.0f };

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
	std::array<entt::entity, 3> m_StudioLights{ entt::null, entt::null, entt::null };
	f32 m_StudioLightMultiplier = 1.0f;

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
