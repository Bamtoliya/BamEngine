#include "GameViewportPanel.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "NavigationSystem.h"
#include "NavAgentComponent.h"
#endif
#include "PickingManager.h"
#include "SceneManager.h"
#include "Scene.h"
#include "CameraComponent.h"
#include "ComponentEnable.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "FlagComponent.h"
#include "CameraSystem.h"
#include "PIEManager.h"
#include "LocalizationManager.h"
#include "InputManager.h"
#include "Logger.h"
#include "Renderer.h"
#include "RenderPassManager.h"
#include "RenderTargetManager.h"
#include "TimeManager.h"
#include "SceneViewportPanel.h"
#include "PixelPerfectCameraComponent.h"
#include "EditorSettingsService.h"
#include "PlatformPath.h"
#include "SceneTransitionManager.h"
#include <SDL3/SDL.h>
#include <fmt/format.h>
#include <algorithm>
#include <cstring>

EResult GameViewportPanel::OnInitialize(void* arg)
{
	CAST_DESC
	const EResult result = BaseViewportPanel::OnInitialize(static_cast<ViewportPanelDesc*>(desc));
	if (result != EResult::Success)
		return result;

	m_UseScenePostProcess = true;
	const auto& profilePath = EditorSettingsService::Get().GetProjectSettings().RenderPipelineProfilePath;
	if (profilePath.empty())
	{
		if (!m_Pipeline.Initialize(m_Name, m_RenderWidth, m_RenderHeight))
			return EResult::Fail;
	}
	else
	{
		Engine::RenderPipelineProfile profile;
		const auto file = Engine::PlatformPath::ResolveUri(Engine::Utf8ToPath(profilePath).wstring());
		auto profileResult = Engine::LoadRenderPipelineProfile(file, profile);
		if (profileResult)
			profileResult = m_Pipeline.Initialize(profile, m_Name, m_RenderWidth, m_RenderHeight);
		if (!profileResult)
		{
			EDITOR_LOG_ERROR("Game View render profile '{}', field '{}': {}", profilePath, profileResult.Field, profileResult.Message);
			return EResult::Fail;
		}
		m_UseScenePostProcess = m_Pipeline.UsesScenePostProcess();
	}
	if (m_UseScenePostProcess)
	{
		m_PostProcessChain.Initialize(m_Name);
		m_PostProcessChain.PrepareResources(m_RenderWidth, m_RenderHeight);
		if (!m_ScenePostProcess.CaptureDefaults(m_PostProcessChain.GetPipeline()))
			return EResult::Fail;
	}

	RenderPassManager& rpMgr = RenderPassManager::Get();
	m_UIOverlayPassID = rpMgr.RegisterRenderPass(
		m_Name + L"_UIOverlayPass", {}, L"",
		ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
		ERenderPassLoadOperation::RPLO_Load, ERenderPassStoreOperation::RPSO_Store,
		vec4(0.f, 0.f, 0.f, -1.f), 200, ERenderSortType::FrontToBack, ERenderPassType::UI,
		EBlendMode::Opaque | EBlendMode::Masked | EBlendMode::AlphaBlend | EBlendMode::Additive | EBlendMode::PureAdditive | EBlendMode::NonPremultiplied);

	m_SelectedRTName = m_DisplayRTName = m_Pipeline.GetFinalColorRTName();
	m_RuntimeUIInput.SetClipboardCallbacks(
		[]() -> std::string { char* text = SDL_GetClipboardText(); std::string out = text ? text : ""; SDL_free(text); return out; },
		[](std::string_view text) { std::string copy(text); SDL_SetClipboardText(copy.c_str()); });
	return m_UIOverlayPassID != INVALID_PASS_ID ? EResult::Success : EResult::Fail;
}

void GameViewportPanel::Free()
{
#if BAM_WITH_AVATAR_MODULE
	if (m_BroadcastOutput)
	{
		m_BroadcastOutput->Shutdown();
		m_BroadcastOutput.reset();
	}
	m_BroadcastEnabled = false;
#endif
	m_RuntimeUIInput.Clear();
	if (RenderPassManager::IsCreated())
		RenderPassManager::Get().RemoveRenderPass(m_UIOverlayPassID);
	m_UIOverlayPassID = INVALID_PASS_ID;
	m_PostProcessChain.Free();
	m_ScenePostProcess.Reset();
	m_Pipeline.Free();
	__super::Free();
}

EResult GameViewportPanel::ResizeRenderTargets(uint32 width, uint32 height)
{
	const auto pipelineResult = m_Pipeline.Resize(width, height);
	const auto ppResult = m_UseScenePostProcess ? m_PostProcessChain.Resize(width, height) : EResult::Success;
	const auto channelResult = BaseViewportPanel::ResizeRenderTargets(width, height);

	if (pipelineResult != EResult::Success) return pipelineResult;
	if (ppResult != EResult::Success) return ppResult;
	return channelResult;
}

void GameViewportPanel::Update(f32 dt)
{
	if (PIEManager::Get().IsPlaying() && Engine::SceneTransitionManager::IsCreated())
		Engine::SceneTransitionManager::Get().Update(dt);
}

void GameViewportPanel::SubmitFrame(f32 dt)
{
#if BAM_WITH_AVATAR_MODULE
	m_RenderedThisFrame = false;
	const bool broadcastActive = m_BroadcastEnabled;
#else
	constexpr bool broadcastActive = false;
#endif
	// 1. 창이 닫혔거나 다른 탭 뒤에 숨겨진 경우 렌더링 차단 (단, Spout2 실시간 송출 활성 시에는 백그라운드에서도 유지)
	if (!m_Open || (!m_IsVisibleOnScreen && !broadcastActive))
		return;
	// 2. 적응형 프레임 쓰로틀링 판정 (Spout2 실시간 송출 중에는 60+ FPS 고정 우선순위 유지)
	const bool isHighPriority = m_Focused || m_Hovered || PIEManager::Get().IsPlaying() || broadcastActive;
	const float targetInterval = isHighPriority ? 0.0f : (1.0f / 15.0f); // 비포커스 시 15 FPS
	m_TimeSinceLastRender += dt;
	if (m_TimeSinceLastRender < targetInterval)
	{
		// 이번 프레임은 GPU 렌더링 제출 생략 (이전 프레임의 RT 이미지를 그대로 표시)
		return;
	}
	m_TimeSinceLastRender = 0.0f;
	uint32 targetWidth = m_PanelWidth;
	uint32 targetHeight = m_PanelHeight;
	if (m_ResolutionMode == EViewportResolutionMode::Free && m_AspectRatioMode == EAspectRatioMode::Free &&
		m_PanelWidth > 0 && m_PanelHeight > 0)
	{
		if (Engine::Scene* scene = Engine::SceneManager::Get().GetCurrentScene())
		{
			auto& reg = scene->GetRegistry();
			auto camView = reg.view<Engine::CameraComponent, Engine::FlagComponent>();
			for (int pass = 0; pass < 2; ++pass)
			{
				bool resolvedCrop = false;
				for (const auto ent : camView)
				{
					if (!Engine::IsComponentEnabled<Engine::CameraComponent>(reg, ent)) continue;
					const auto& cam = camView.get<Engine::CameraComponent>(ent);
					if (cam.IsMainCamera != (pass == 0)) continue;
					const auto& flag = camView.get<Engine::FlagComponent>(ent);
					if (!flag.IsActiveInHierarchy() || Engine::HasFlag(flag.effectiveFlags, Engine::EEntityFlag::Dead)) continue;
					const auto* pp = Engine::TryGetEnabledComponent<Engine::PixelPerfectCameraComponent>(reg, ent);
					if (cam.CameraType == Engine::ECameraType::Orthographic && pp && pp->assetsPPU > 0.0f && (pp->cropFrameX || pp->cropFrameY))
					{
						const int32 refX = std::max(1, pp->refResolutionX);
						const int32 refY = std::max(1, pp->refResolutionY);
						const int32 zoom = std::max(1, std::min(static_cast<int32>(m_PanelWidth) / refX, static_cast<int32>(m_PanelHeight) / refY));
						if (pp->cropFrameX) targetWidth = std::min(m_PanelWidth, static_cast<uint32>(refX * zoom));
						if (pp->cropFrameY) targetHeight = std::min(m_PanelHeight, static_cast<uint32>(refY * zoom));
					}
					resolvedCrop = true;
					break;
				}
				if (resolvedCrop) break;
			}
		}
	}
	if (!CalculateRenderResolution(targetWidth, targetHeight))
		return;

	const auto cameraBuffer = FindActiveGameCameraBuffer();
	if (auto* pass = RenderPassManager::Get().GetRenderPassByID(m_Pipeline.GetGeometryPassID()))
		pass->SetPointSpriteSampling(m_UsePixelPerfectView);
	if (auto* transPass = RenderPassManager::Get().GetRenderPassByID(m_Pipeline.GetForwardTransparentPassID()))
		transPass->SetPointSpriteSampling(m_UsePixelPerfectView);
	m_HasActiveCamera = cameraBuffer.has_value();
	m_GameplayCameraScene = nullptr;
	if (!m_HasActiveCamera) return;

	Engine::Scene* activeScene = Engine::SceneManager::Get().GetCurrentScene();
	m_GameplayCameraScene = activeScene;
	m_GameplayInverseViewProjection = cameraBuffer->invViewProjMatrix;
	m_Pipeline.SetTranslucentDepthEnabled(m_UseScenePostProcess && m_PostProcessChain.GetPipeline().UsesTranslucentDepth());
	m_Pipeline.Submit(*cameraBuffer, activeScene);
	Renderer::Get().RegisterUIPass(RenderPassManager::Get().GetRenderPassByID(m_UIOverlayPassID), *cameraBuffer);
	std::wstring currentRT = m_Pipeline.GetFinalColorRTName();

	if (m_UseScenePostProcess && m_ScenePostProcess.Apply(m_PostProcessChain.GetPipeline(), activeScene))
	{
		// 피사계 심도·아웃라인 등이 읽는 장면 입력. 메인 카메라가 덮어쓰기를 켰으면 그 초점 값을 쓴다.
		m_PostProcessChain.GetPipeline().SetSceneInputs({ m_Pipeline.GetPositionRTName(), m_Pipeline.GetDiffuseRTName(), *cameraBuffer,
			m_CameraDepthOfField, m_Pipeline.GetNormalRTName(), m_Pipeline.GetTranslucentDepthRTName(),
			m_Pipeline.GetShadowDepthRTName(), activeScene, m_Pipeline.GetWaterViewBinding() });
		currentRT = m_PostProcessChain.ExecuteChain(dt, currentRT, m_Pipeline.UsesFXAA() && !m_UsePixelPerfectView);
	}
	RenderPassManager::Get().GetRenderPassByID(m_UIOverlayPassID)->SetColorAttachments({ currentRT });
	m_DisplayRTName = currentRT;

	m_ChannelFilter.SubmitChannelPreviewPass(m_DisplayRTName, m_DisplayRTName);
#if BAM_WITH_AVATAR_MODULE
	m_RenderedThisFrame = true;
#endif
}

void GameViewportPanel::PublishBroadcastFrame()
{
#if BAM_WITH_AVATAR_MODULE
	if (!m_BroadcastEnabled || !m_BroadcastOutput || !m_RenderedThisFrame || m_DisplayRTName.empty())
		return;
	m_RenderedThisFrame = false;
	if (!Engine::RenderTargetManager::IsCreated())
		return;
	auto* rt = Engine::RenderTargetManager::Get().GetRenderTarget(m_DisplayRTName);
	auto* tex = rt ? rt->GetTexture() : nullptr;
	if (!tex)
		return;
	const f64 nowSec = Engine::TimeManager::IsCreated() ? Engine::TimeManager::Get().GetTotalTime() : 0.0;
	(void)m_BroadcastOutput->SubmitFrame(tex, ++m_BroadcastFrameCounter, nowSec);
#endif
}

void GameViewportPanel::Draw()
{
	m_GameplayImageWindowId = 0;
	m_ImageSize = ImVec2(0.0f, 0.0f);
	__super::Draw();
}

bool GameViewportPanel::HitTestGameplayImage(const vec2& screenPosition, bool ownsPointer) const
{
	if (!m_Open || !m_IsVisibleOnScreen || m_GameplayImageWindowId == 0 ||
		m_ImageSize.x <= 0.0f || m_ImageSize.y <= 0.0f)
	{
		return false;
	}

	const ImVec2 point(screenPosition.x, screenPosition.y);
	const ImRect imageRect(m_ImageScreenPos,
		ImVec2(m_ImageScreenPos.x + m_ImageSize.x, m_ImageScreenPos.y + m_ImageSize.y));
	if (!imageRect.Contains(point))
		return false;

	if (ownsPointer)
	{
		const auto* window = ImGui::FindWindowByID(m_GameplayImageWindowId);
		return window && window->InnerClipRect.Contains(point);
	}

	ImGuiWindow* hoveredWindow = nullptr;
	ImGuiWindow* hoveredWindowUnderMovingWindow = nullptr;
	ImGui::FindHoveredWindowEx(point, true, &hoveredWindow, &hoveredWindowUnderMovingWindow);

	return hoveredWindow && hoveredWindow->ID == m_GameplayImageWindowId &&
		hoveredWindow->InnerClipRect.Contains(point);
}

bool GameViewportPanel::HasPassiveBackgroundDrag() const
{
	const auto* context = ImGui::GetCurrentContext();
	const auto* window = context ? context->ActiveIdWindow : nullptr;
	// ImGui holds MoveId on a background press even when title-bar-only movement prevents a window move.
	return window && window->ID == m_GameplayImageWindowId &&
		context->ActiveId == window->MoveId && context->MovingWindow == nullptr;
}

void GameViewportPanel::HandleClickToMove(Engine::InputManager& input, bool allowGameplay, bool pointerBlockedByUI)
{
	if (!PIEManager::Get().IsPlaying())
	{
		m_ClickMoveDragTrace.reset();
		return;
	}

#if BAM_WITH_NAVIGATION_MODULE
	auto* scene = Engine::SceneManager::Get().GetCurrentScene();
	if (const auto down = input.GetMouseButtonDownScreenPosition(Engine::EMouseButton::Left);
		down && scene && HitTestGameplayImage(*down, true))
	{
		const auto agents = scene->GetRegistry().view<const Engine::NavAgentComponent>();
		for (const auto entity : agents)
		{
			if (agents.get<const Engine::NavAgentComponent>(entity).clickToMove)
			{
				m_ClickMoveDragTrace.emplace().start = *down;
				break;
			}
		}
	}

	const vec2 pointer = input.GetPointerScreenPosition();
	if (m_ClickMoveDragTrace)
	{
		auto& trace = *m_ClickMoveDragTrace;
		++trace.frames;
		trace.gameplayBlocked += !allowGameplay;
		trace.uiBlocked += pointerBlockedByUI;
		trace.cursorTravel = glm::max(trace.cursorTravel, glm::distance(trace.start, pointer));
		if (input.IsMouseButtonUp(Engine::EMouseButton::Left))
		{
			BAM_LOG(Info, "Editor", "Navigation",
				"ClickMove drag: pressAccepted={}, frames={}, gameplayBlocked={}, uiBlocked={}, heldAction={}, imageHits={}, destinations={}, cursorTravel={:.1f}px",
				trace.pressAccepted, trace.frames, trace.gameplayBlocked, trace.uiBlocked, trace.heldAction,
				trace.imageHits, trace.destinations, trace.cursorTravel);
			m_ClickMoveDragTrace.reset();
		}
	}

	if (!allowGameplay || pointerBlockedByUI)
		return;

	const auto button = input.GetActionMouseButtonDown("Gameplay", "NavClickMove");
	const bool held = !button && input.GetActionMouseButtonHeld("Gameplay", "NavClickMove").has_value();
	if (m_ClickMoveDragTrace)
	{
		m_ClickMoveDragTrace->pressAccepted |= button.has_value();
		m_ClickMoveDragTrace->heldAction += held;
	}
	if ((!button && !held) || !scene || scene != m_GameplayCameraScene ||
		input.HasRelativeMouseCapture(Engine::EMouseCaptureContext::Gameplay))
		return;

	const auto click = button ? input.GetMouseButtonDownScreenPosition(*button) : std::optional{ pointer };
	vec2 uv;
	if (click && HitTestGameplayImage(*click, held) && Engine::PickingManager::TryGetViewportUV(*click,
		vec2(m_ImageScreenPos.x, m_ImageScreenPos.y), vec2(m_ImageSize.x, m_ImageSize.y), uv))
	{
		const bool destinationSet = Engine::NavigationSystem::TrySetClickDestination(*scene, m_GameplayInverseViewProjection, uv, held);
		if (m_ClickMoveDragTrace && held)
		{
			++m_ClickMoveDragTrace->imageHits;
			m_ClickMoveDragTrace->destinations += destinationSet;
		}
	}
#else
	(void)input;
	(void)allowGameplay;
	(void)pointerBlockedByUI;
#endif
}

uint32 GameViewportPanel::UpdateGameplayMouseButtons(Engine::InputManager& input, bool enabled)
{
	if (!enabled)
	{
		m_GameplayMouseButtons = 0;
		return 0;
	}

	uint32 frameButtons = 0;
	for (uint32 index = 0; index < static_cast<uint32>(Engine::EMouseButton::Count); ++index)
	{
		const auto button = static_cast<Engine::EMouseButton>(index);
		const auto bit = uint32{ 1 } << index;

		if (input.IsMouseButtonDown(button))
		{
			m_GameplayMouseButtons &= ~bit;
			const auto position = input.GetMouseButtonDownScreenPosition(button);
			if (position && HitTestGameplayImage(*position))
				m_GameplayMouseButtons |= bit;
		}

		frameButtons |= m_GameplayMouseButtons & bit;
		if (input.IsMouseButtonUp(button))
			m_GameplayMouseButtons &= ~bit;
	}

	return frameButtons;
}

bool GameViewportPanel::UpdateRuntimeUI(Engine::InputManager& input, bool enabled, float wheelDelta, bool& wheelConsumed)
{
	if (!PIEManager::Get().IsPlaying())
	{
		m_RuntimeUIInput.Clear();
		return false;
	}

	Engine::UIPointerInput pointer;
	const auto position = input.GetScreenMousePosition();
	pointer.focused = enabled && m_GameplayImageWindowId != 0 && m_ImageSize.x > 0.0f && m_ImageSize.y > 0.0f;
	if (pointer.focused)
	{
		const auto origin = vec2(m_ImageScreenPos.x, m_ImageScreenPos.y);
		const auto size = vec2(m_ImageSize.x, m_ImageSize.y);
		pointer.position = (position - origin) / size;
		pointer.insideViewport = HitTestGameplayImage(position);
		if (const auto down = input.GetMouseButtonDownScreenPosition(Engine::EMouseButton::Left))
		{
			pointer.downPosition = (*down - origin) / size;
			pointer.downInsideViewport = HitTestGameplayImage(*down);
		}
	}
	pointer.held = input.IsMouseButtonPressed(Engine::EMouseButton::Left);
	pointer.down = input.IsMouseButtonDown(Engine::EMouseButton::Left);
	pointer.up = input.IsMouseButtonUp(Engine::EMouseButton::Left);
	pointer.wheelDelta = wheelDelta;
	return m_RuntimeUIInput.Update(Engine::SceneManager::Get().GetActiveScenes(), pointer, &wheelConsumed);
}

bool GameViewportPanel::TryGetFocusedRuntimeTextInputScreenRect(vec4& outScreenRect) const
{
	if (!PIEManager::Get().IsPlaying() || m_ImageSize.x <= 0.0f || m_ImageSize.y <= 0.0f) return false;
	glm::vec4 normRect(0.0f);
	if (!m_RuntimeUIInput.TryGetFocusedTextInputNormalizedRect(normRect)) return false;
	outScreenRect = vec4(
		m_ImageScreenPos.x + normRect.x * m_ImageSize.x,
		m_ImageScreenPos.y + normRect.y * m_ImageSize.y,
		normRect.z * m_ImageSize.x,
		normRect.w * m_ImageSize.y);
	return true;
}

void GameViewportPanel::DrawCustomViewport()
{
	if (m_HasActiveCamera)
	{
		DrawRenderTargetImage(m_DisplayRTName, m_UsePixelPerfectView);
		m_GameplayImageWindowId = ImGui::GetCurrentWindowRead()->ID;
		if (Engine::SceneTransitionManager::IsCreated())
		{
			const auto& transition = Engine::SceneTransitionManager::Get();
			const f32 fadeAlpha = transition.GetFadeAlpha();
			if (fadeAlpha > 0.001f && m_ImageSize.x > 0.0f && m_ImageSize.y > 0.0f)
			{
				const vec4& fadeColor = transition.GetFadeColor();
				const ImVec2 imageMin = m_ImageScreenPos;
				const ImVec2 imageMax(m_ImageScreenPos.x + m_ImageSize.x, m_ImageScreenPos.y + m_ImageSize.y);
				const ImU32 colorU32 = ImGui::ColorConvertFloat4ToU32(
					ImVec4(fadeColor.r, fadeColor.g, fadeColor.b, std::clamp(fadeAlpha, 0.0f, 1.0f)));
				ImGui::GetWindowDrawList()->AddRectFilled(imageMin, imageMax, colorU32);
			}
		}
		return;
	}

	const auto noCamText = LOCAL("Viewport.NoUsableCamera");
	const ImVec2 avail = ImGui::GetContentRegionAvail();
	const ImVec2 textSize = ImGui::CalcTextSize(noCamText.c_str());
	ImGui::SetCursorPos(ImVec2((avail.x - textSize.x) * 0.5f, (avail.y - textSize.y) * 0.5f));
	ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "%s", noCamText.c_str());
}

void GameViewportPanel::DrawCustomOptions()
{
	DrawResolutionMenu();
	DrawRenderTargetMenu();

#if BAM_WITH_AVATAR_MODULE
	ImGui::SameLine();
	if (ImGui::BeginMenu(LOCAL_CSTR("Viewport.BroadcastMenu")))
	{
		const bool spoutAvail = Engine::Avatar::Spout2BroadcastOutput::IsBackendAvailable();
		if (!spoutAvail)
		{
			ImGui::TextDisabled("%s", LOCAL_CSTR("Viewport.BroadcastUnavailable"));
		}
		else
		{
			char nameBuf[256] = {};
			std::strncpy(nameBuf, m_BroadcastSenderName.c_str(), sizeof(nameBuf) - 1u);
			ImGui::BeginDisabled(m_BroadcastEnabled);
			if (ImGui::InputText(LOCAL_CSTR("Viewport.BroadcastSenderName"), nameBuf, sizeof(nameBuf)))
			{
				if (nameBuf[0] != '\0')
					m_BroadcastSenderName = nameBuf;
			}
			ImGui::EndDisabled();

			bool wantEnable = m_BroadcastEnabled;
			if (ImGui::Checkbox(LOCAL_CSTR("Viewport.BroadcastEnable"), &wantEnable))
			{
				if (wantEnable)
				{
					Engine::Avatar::BroadcastOutputDesc bDesc{};
					bDesc.backend = Engine::Avatar::EBroadcastBackend::Spout2DX12;
					bDesc.senderName = m_BroadcastSenderName.empty() ? "BamEngineAvatar" : m_BroadcastSenderName;
					bDesc.width = std::max(1u, m_RenderWidth);
					bDesc.height = std::max(1u, m_RenderHeight);
					bDesc.transparentAlpha = true;
					m_BroadcastLastError.clear();
					m_BroadcastOutput = Engine::Avatar::CreateBroadcastOutput(bDesc, m_BroadcastLastError);
					m_BroadcastEnabled = (m_BroadcastOutput != nullptr);
				}
				else
				{
					if (m_BroadcastOutput)
					{
						m_BroadcastOutput->Shutdown();
						m_BroadcastOutput.reset();
					}
					m_BroadcastEnabled = false;
				}
			}

			if (m_BroadcastEnabled && m_BroadcastOutput)
			{
				const auto stats = m_BroadcastOutput->GetStats();
				const std::string statusText = fmt::format(fmt::runtime(LOCAL("Viewport.BroadcastStatusActive")),
					stats.width, stats.height, stats.framesSubmitted);
				ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.0f), "%s", statusText.c_str());
			}
			else if (!m_BroadcastLastError.empty())
			{
				ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.45f, 1.0f), "%s", m_BroadcastLastError.c_str());
			}
			else
			{
				ImGui::TextDisabled("%s", LOCAL_CSTR("Viewport.BroadcastStatusInactive"));
			}
		}
		ImGui::EndMenu();
	}
#endif
}

std::optional<CameraBuffer> GameViewportPanel::FindActiveGameCameraBuffer()
{
	m_UsePixelPerfectView = false;
	m_CameraDepthOfField.reset();
	if (m_RenderWidth == 0 || m_RenderHeight == 0)
		return std::nullopt;

	Engine::Scene* activeScene = Engine::SceneManager::Get().GetCurrentScene();
	if (!activeScene) return std::nullopt;

	activeScene->UpdateHierarchyFlags();

	auto& registry = activeScene->GetRegistry();
	auto view = registry.view<Engine::CameraComponent, Engine::WorldTransformComponent, Engine::FlagComponent>();
	const f32 aspectRatio = static_cast<f32>(m_RenderWidth) / static_cast<f32>(m_RenderHeight);

	// 메인 카메라를 먼저 검사하고, 실패하면 일반 카메라를 검사합니다.
	for (int pass = 0; pass < 2; ++pass)
	{
		const bool requireMainCamera = pass == 0;

		for (const auto entity : view)
		{
			if (!Engine::IsComponentEnabled<Engine::CameraComponent>(registry, entity)) continue;
			auto& camera = view.get<Engine::CameraComponent>(entity);
			if (camera.IsMainCamera != requireMainCamera)
				continue;

			const auto& flag = view.get<Engine::FlagComponent>(entity);
			if (!flag.IsActiveInHierarchy() ||
				Engine::HasFlag(flag.effectiveFlags, Engine::EEntityFlag::Dead))
				continue;

			const f32 previousAspectRatio = camera.AspectRatio;
			camera.AspectRatio = aspectRatio;

			if (!Engine::CameraSystem::UpdateCamera(registry, entity, m_RenderWidth, m_RenderHeight))
			{
				camera.AspectRatio = previousAspectRatio;
				continue;
			}

			const auto* pixelPerfect = Engine::TryGetEnabledComponent<Engine::PixelPerfectCameraComponent>(registry, entity);
			m_UsePixelPerfectView = camera.CameraType == Engine::ECameraType::Orthographic &&
				pixelPerfect && pixelPerfect->assetsPPU > 0.0f;
			m_CameraDepthOfField = camera.GetDepthOfFieldOverride();

			return camera.GetCameraBuffer();
		}
	}

	return std::nullopt;
}
