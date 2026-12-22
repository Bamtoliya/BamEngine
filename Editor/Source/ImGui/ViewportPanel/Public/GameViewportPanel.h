#pragma once

#include "BaseViewportPanel.h"
#if BAM_WITH_AVATAR_MODULE
#include "BroadcastOutput.h"
#endif
#include "ViewportDeferredPipeline.h"
#include "PostProcess.h"
#include "ScenePostProcessSettings.h"
#include "RuntimeUIInput.h"
#include <memory>
#include <string>

BEGIN(Engine)
class InputManager;
class Scene;
END

BEGIN(Editor)

struct GameViewportPanelDesc : public ViewportPanelDesc
{
};

class GameViewportPanel : public BaseViewportPanel
{
	using DESC = GameViewportPanelDesc;
public:
	GameViewportPanel() { m_Name = L"Game View"; }
	virtual ~GameViewportPanel() = default;

public:
	virtual void Free() override;

public:
	virtual void Update(f32 dt) override;
	void SubmitFrame(f32 dt);
	void PublishBroadcastFrame();
	virtual void Draw() override;
	void OnBeforeSceneUnload() override { m_RuntimeUIInput.Clear(); m_GameplayCameraScene = nullptr; }
	virtual PostProcessChain* GetPostProcessChain() override { return m_UseScenePostProcess ? &m_PostProcessChain : nullptr; }
	virtual const PostProcessChain* GetPostProcessChain() const override { return m_UseScenePostProcess ? &m_PostProcessChain : nullptr; }

public:
	bool HitTestGameplayImage(const vec2& screenPosition, bool ownsPointer = false) const;
	bool HasPassiveBackgroundDrag() const;
	void HandleClickToMove(Engine::InputManager& input, bool allowGameplay, bool pointerBlockedByUI);
	uint32 UpdateGameplayMouseButtons(Engine::InputManager& input, bool enabled);
	bool UpdateRuntimeUI(Engine::InputManager& input, bool enabled, float wheelDelta, bool& wheelConsumed);
	bool HasFocusedRuntimeTextInput() const { return m_RuntimeUIInput.HasFocusedTextInput(); }
	bool ForwardRuntimeTextInput(std::string_view utf8Text) { return m_RuntimeUIInput.ForwardTextInput(utf8Text); }
	bool ForwardRuntimeImeComposition(std::string_view composition, bool commit = false) { return m_RuntimeUIInput.ForwardImeComposition(composition, commit); }
	bool TryGetFocusedRuntimeTextInputScreenRect(vec4& outScreenRect) const;
protected:
	EResult OnInitialize(void* arg) override;
	virtual void DrawCustomViewport() override;
	virtual void DrawCustomOptions() override;
	EResult ResizeRenderTargets(uint32 width, uint32 height) override;

private:
	std::optional<CameraBuffer> FindActiveGameCameraBuffer();

private:
	ViewportDeferredPipeline m_Pipeline;
	PostProcessChain m_PostProcessChain;
	RenderPassID m_UIOverlayPassID = INVALID_PASS_ID;
	Engine::ScenePostProcessSettings m_ScenePostProcess;
	bool m_UseScenePostProcess = true;
	bool m_HasActiveCamera = false;
	const Engine::Scene* m_GameplayCameraScene = nullptr;
	mat4 m_GameplayInverseViewProjection{ 1.0f };
	struct ClickMoveDragTrace
	{
		vec2 start{ 0.0f };
		bool pressAccepted = false;
		uint32 frames = 0;
		uint32 gameplayBlocked = 0;
		uint32 uiBlocked = 0;
		uint32 heldAction = 0;
		uint32 imageHits = 0;
		uint32 destinations = 0;
		f32 cursorTravel = 0.0f;
	};
	std::optional<ClickMoveDragTrace> m_ClickMoveDragTrace;
	ImGuiID m_GameplayImageWindowId = 0;
	uint32 m_GameplayMouseButtons = 0;
	Engine::RuntimeUIInput m_RuntimeUIInput;
	bool m_UsePixelPerfectView = false;
	// 찾은 카메라가 피사계 심도를 덮어쓸 때의 값(FindActiveGameCameraBuffer가 채운다)
	std::optional<Engine::DepthOfFieldSettings> m_CameraDepthOfField;
#if BAM_WITH_AVATAR_MODULE
	std::unique_ptr<Engine::Avatar::IBroadcastOutput> m_BroadcastOutput;
	bool m_BroadcastEnabled = false;
	bool m_RenderedThisFrame = false;
	std::string m_BroadcastSenderName = "BamEngineAvatar";
	std::string m_BroadcastLastError;
	uint64 m_BroadcastFrameCounter = 0u;
#endif
};

END
