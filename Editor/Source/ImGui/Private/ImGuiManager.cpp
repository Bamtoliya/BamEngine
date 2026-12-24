#pragma once
#include "InputManager.h"
#include "Renderer.h"
#include "ShortcutManager.h"
#include "EditorSettingsService.h"

#pragma region Third Library
#include <algorithm>
#include <cmath>
#include <fmt/core.h>
#pragma endregion

#include "PlatformPath.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "EditorSceneLoader.h"
#include "PickerAssetCatalog.h"
#include "Application.h"
#include "SceneManager.h"
#include "RHI.h"
#include "PIEManager.h"

#include "EditorActionRegistry.h"
#include "GameViewportPanel.h"
#include "SceneViewportPanel.h"
#include "NotificationManager.h"
#include "IconsFontAwesome7.h"
#include "ResourceStreamer.h"
#include "ParticleSystem.h"
#include "Scene.h"
#include "AsyncResourceOpenService.h"
#include "PluginResourceEditor.h"
#include "ProjectSessionManager.h"
#include "RecoveryManager.h"

#include "DirectX12Texture.h"
#include "PrefabModeManager.h"
#include "PreviewViewportWidget.h"
#include "SceneEditHistory.h"

#pragma region Imgui Header
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_freetype.h"
#include "imgui_impl_sdl3.h"
#include "EditorDesignTokens.h"
#pragma push_macro("COLOR")
#undef COLOR

#include "ImGuizmo.h"

#pragma pop_macro("COLOR")
#pragma endregion


IMPLEMENT_SINGLETON(ImGuiManager)

ImGuiManager::ImGuiManager() : m_SceneLoader(std::make_unique<EditorSceneLoader>()) {}
ImGuiManager::~ImGuiManager() = default;

#pragma region Constructor&Destructor
EResult ImGuiManager::Initialize(void* arg)
{
	if (!arg) return EResult::InvalidArgument;

	CAST_DESC
	if (!desc->Window || !desc->RHI)
		return EResult::InvalidArgument;

	auto fail = [this](const char* stage)
	{
		fmt::print(stderr, "ImGuiManager initialization failed: {}\n", stage);
		Free();
		return EResult::Fail;
	};

	m_Window = desc->Window;
	m_RHI = desc->RHI;
	Safe_AddRef(m_RHI);
	m_RHIType = Renderer::Get().GetRHIType();

	IMGUI_CHECKVERSION();
	m_ImGuiContext = ImGui::CreateContext();
	if (!m_ImGuiContext) return fail("CreateContext");

	ImGuiIO& io = ImGui::GetIO(); (void)io;
	io.IniFilename = nullptr;
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
	io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
	io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
	io.ConfigWindowsMoveFromTitleBarOnly = true;

	// 1. 시스템 폰트 디렉터리 동적 취득 및 FreeType 폰트 로더/DPI 설정
	m_DisplayScale = EditorDesignTokens::NormalizeDpiScale(SDL_GetWindowDisplayScale(m_Window));
	m_PrimaryFontPath = Engine::PlatformPath::GetSystemFontDirectory() / "malgun.ttf";
	m_FontSize = EditorDesignTokens::FontSize::Base;
	if (EditorSettingsService::IsCreated())
	{
		const auto& prefs = EditorSettingsService::Get().GetPreferences();
		const auto& customFont = prefs.CustomFontPath;
		if (!customFont.empty() && std::filesystem::exists(customFont))
			m_PrimaryFontPath = customFont;
		if (prefs.FontSize >= EditorDesignTokens::FontSize::Min && prefs.FontSize <= EditorDesignTokens::FontSize::Max)
			m_FontSize = prefs.FontSize; // 설정된 폰트 크기 반영
	}

	io.Fonts->SetFontLoader(ImGuiFreeType::GetFontLoader());
	io.Fonts->FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
	RebuildFonts(m_FontSize);

	// [2. 스타일 적용 함수 호출]
	SetCustomStyle();

	ImGuiStyle& style = ImGui::GetStyle();
	if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
	{
		style.WindowRounding = 0.0f;
		style.Colors[ImGuiCol_WindowBg].w = 1.0f;
	}

	if (InitializeImGui() != EResult::Success)
		return fail("InitializeImGui");

	if (CreateDefaultPanels() != EResult::Success)
		return fail("CreateDefaultPanels");

	m_DocumentController = std::make_unique<EditorDocumentController>(Application::Get().GetDocuments());
	EditorActionRegistry::RegisterAll();
	if (EditorSettingsService::IsCreated())
	{
		const auto& prefsPath = EditorSettingsService::Get().GetPreferencesPath();
		if (!prefsPath.empty())
		{
			m_RingMenuOverlay.GetConfig().SetConfigPath(prefsPath.parent_path() / "EditorRingMenus.json");
			m_RingMenuOverlay.GetConfig().LoadFromFile();
		}
	}
	m_ConsoleOverlay.RegisterEditorConsoleBindings();
	for (auto* panel : m_PluginResourceEditors)
		panel->RegisterSaveAction();

	return EResult::Success;
}

EResult ImGuiManager::InitializeImGui()
{
	switch (m_RHIType)
	{
	case ERHIType::SDLGPU:
		return InitializeImGuiSDLGPU3();
	case ERHIType::DirectX12:
		return InitializeImGuiDirectX12();
	case ERHIType::Vulkan:
		return InitializeImGuiVulkan();
	default:
		return EResult::Fail;
	}
	return EResult::Success;
}

void ImGuiManager::Free()
{
	m_ProjectHubModal.Close();
	m_CommandPaletteModal.Close();
	m_RingMenuOverlay.Close();
	m_ConsoleOverlay.Close();
	m_ConsoleOverlay.UnregisterEditorConsoleBindings();
	AsyncResourceOpenService::Get().Shutdown();
	m_SceneLoader->Shutdown();
	ReleaseFrameTextures();
	if (m_ImGuiContext)
		ImGui::SetCurrentContext(m_ImGuiContext);
	ReleasePanels();

	if (m_RendererBackendInitialized)
	{
		switch (m_RHIType)
		{
		case ERHIType::SDLGPU:
			ShutdownImGuiSDLGPU3();
			break;
		case ERHIType::DirectX12:
			ShutdownImGuiDirectX12();
			break;
		case ERHIType::Vulkan:
			ShutdownImGuiVulkan();
			break;
		default:
			break;
		}
		m_RendererBackendInitialized = false;
	}

	if (m_PlatformBackendInitialized)
	{
		ImGui_ImplSDL3_Shutdown();
		m_PlatformBackendInitialized = false;
	}

	if (m_ImGuiOwnsSrvHeap && m_ImGuiSrvDescHeap)
		m_ImGuiSrvDescHeap->Release();
	m_ImGuiSrvDescHeap = nullptr;
	m_ImGuiOwnsSrvHeap = false;
	m_ImGuiSrvDescriptorSize = 0;

	if (m_ImGuiContext)
	{
		ImGui::DestroyContext(m_ImGuiContext);
		m_ImGuiContext = nullptr;
	}
	m_MonospaceFont = nullptr;

	Safe_Release(m_RHI);
	m_Window = nullptr;
	m_RHIType = ERHIType::Unknown;
}

#pragma endregion

#pragma region Frame

void ImGuiManager::Update(f32 dt)
{
	// Draw에서 시작한 전환의 후속 작업은 렌더 명령 기록이 끝난 다음 프레임에 실행한다.
	m_SceneLoader->DispatchCompletion();
	m_ProjectHubModal.ProcessPendingSwitch();
	AsyncResourceOpenService::Get().Update(0.002f);
	Editor::Detail::UpdatePickerAssetCatalog();
	ApplyPendingPanelChanges();
	m_PluginHost.Update(*this);
	auto& settings = EditorSettingsService::Get();
	settings.ProcessPendingViewportResolutionChange();

	for (auto& panel : m_ImGuiPanels)
	{
		if (ProjectSessionManager::IsCreated() &&
			!ProjectSessionManager::Get().IsEditorPanelEnabledByProject(panel->GetName()))
			continue;

		if (!panel->IsOpen() && !panel->ShouldUpdateWhenClosed())
			continue;

		// Update가 해상도 변경으로 RT를 다시 만들기 전에, 직전 프레임에 표시한 이미지를 저장한다.
		if (auto* viewport = dynamic_cast<BaseViewportPanel*>(panel))
			viewport->ProcessScreenshotRequest();
		panel->Update(dt);
	}

}

void ImGuiManager::SubmitSceneAndGameViews(f32 dt)
{
	for (IImGui* panel : m_ImGuiPanels)
	{
		if (auto* scene = dynamic_cast<SceneViewportPanel*>(panel))
			scene->SubmitFrame(dt);
		else if (auto* game = dynamic_cast<GameViewportPanel*>(panel))
			game->SubmitFrame(dt);
	}
	EditorSettingsService::Get().CompleteViewportResolutionChange();
}

void ImGuiManager::PublishBroadcastViews()
{
	for (IImGui* panel : m_ImGuiPanels)
	{
		if (auto* game = dynamic_cast<GameViewportPanel*>(panel))
			game->PublishBroadcastFrame();
	}
}

void ImGuiManager::NotifyBeforeSceneUnload()
{
	m_SceneLoader->Recovery().Clear();
	for (IImGui* panel : m_ImGuiPanels)
	{
		if (panel)
			panel->OnBeforeSceneUnload();
	}
}

void ImGuiManager::Begin()
{
	// Apply pending DPI font rebuild and language/style changes before any ImGui frame work.
	if (m_PendingFontRebuild)
	{
		RebuildFonts(m_FontSize);
		m_PendingFontRebuild = false;
	}
	m_ToolBar.ApplyPendingLanguageChange();
	ReleaseFrameTextures();
	// [Future RHI] 교체 포인트
	switch (m_RHIType)
	{
	case Engine::ERHIType::SDLGPU:
		SDLGPU3Begin();
		break;
	case Engine::ERHIType::DirectX12:
		DirectX12Begin();
		break;
	case Engine::ERHIType::Vulkan:
		VulkanBegin();
		break;
	case Engine::ERHIType::Metal:
	default:
		break;
	}

	auto& io = ImGui::GetIO();
	const auto savedConfigFlags = io.ConfigFlags;
	if (Engine::InputManager::Get().HasRelativeMouseCapture(Engine::EMouseCaptureContext::Gameplay))
		io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
	ImGui_ImplSDL3_NewFrame();
	io.ConfigFlags = savedConfigFlags;
	ImGui::NewFrame();
	PreviewViewportWidget::BeginShortcutFrame();
	ImGuizmo::BeginFrame();
}

void ImGuiManager::End()
{
	// UI 렌더링 데이터 생성
	ImGui::Render();
	switch (m_RHIType)
	{
	case Engine::ERHIType::SDLGPU:
		SDLGPU3End();
		break;
	case Engine::ERHIType::DirectX12:
		DirectX12End();
		break;
	case Engine::ERHIType::Vulkan:
		VulkanEnd();
		break;
	case Engine::ERHIType::Metal:
	default:
		break;
	}
	m_PlatformWindowsPending = true;
}

void ImGuiManager::RenderPlatformWindows()
{
	if (!m_PlatformWindowsPending)
		return;
	m_PlatformWindowsPending = false;

	ImGuiIO& io = ImGui::GetIO();
	if ((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) == 0)
		return;

	// 메인 프레임 커맨드 리스트가 GPU 큐에 제출된 뒤 보조 OS 창을 기록·제출해야
	// 분리된 리소스 편집기(MaterialEditor 등)의 프리뷰 RT 샘플링이 메인 렌더링과 순서 역전/깜빡임 없이 동기화된다.
	ImGui::UpdatePlatformWindows();
	ImGui::RenderPlatformWindowsDefault();
}

void ImGuiManager::ProcessEvent(const SDL_Event* event)
{
	const bool gameplayPointerEvent = event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
		event->type == SDL_EVENT_MOUSE_MOTION || event->type == SDL_EVENT_MOUSE_WHEEL;
	if (gameplayPointerEvent &&
		Engine::InputManager::Get().HasRelativeMouseCapture(Engine::EMouseCaptureContext::Gameplay))
		return;

	ImGui_ImplSDL3_ProcessEvent(event);
	if (event->type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED && m_Window &&
		event->window.windowID == SDL_GetWindowID(m_Window))
	{
		ApplyDisplayScale(SDL_GetWindowDisplayScale(m_Window));
	}
	else if (event->type == SDL_EVENT_TEXT_EDITING)
	{
		m_ImeCompositionText = event->edit.text ? event->edit.text : "";
		m_ImeCompositionCursor = event->edit.start;
		m_ImeCompositionLength = event->edit.length;
	}
	else if (event->type == SDL_EVENT_TEXT_INPUT)
	{
		m_ImeCompositionText.clear();
		m_ImeCompositionCursor = 0;
		m_ImeCompositionLength = 0;
	}
	else if (event->type == SDL_EVENT_KEY_DOWN && !m_ImeCompositionText.empty())
	{
		if (event->key.key == SDLK_ESCAPE || event->key.key == SDLK_RETURN || event->key.key == SDLK_KP_ENTER)
		{
			m_ImeCompositionText.clear();
			m_ImeCompositionCursor = 0;
			m_ImeCompositionLength = 0;
		}
	}
	for (auto& panel : m_ImGuiPanels)
	{
		if (ProjectSessionManager::IsCreated() &&
			!ProjectSessionManager::Get().IsEditorPanelEnabledByProject(panel->GetName()))
			continue;
		panel->ProcessEvent(event);
	}
}

#pragma endregion

#pragma region DrawUI
void ImGuiManager::Draw()
{
	auto& history = Application::Get().GetEditHistory();
	auto& pieManager = PIEManager::Get();
	history.Synchronize(SceneManager::Get().GetCurrentScene(), pieManager.IsEditing());
	SynchronizeSceneDocumentAccess();
	history.BeginFrame();
	if (PrefabModeManager::IsCreated()) PrefabModeManager::Get().DrawExitConfirmModal();
	DrawResourceQuitConfirmation();
	DrawDocumentConfirmation();
	DrawNewSceneDialog();
	m_ProjectHubModal.Draw();
	if (!m_ProjectHubModal.IsOpen() && !IsSceneLoading())
		DrawUnbuiltProjectModuleModal();
	m_CommandPaletteModal.ProcessPendingExecution();
	m_CommandPaletteModal.Draw();
	m_RingMenuOverlay.ProcessPendingExecution();
	m_RingMenuOverlay.Draw();
	if (Engine::ResourceStreamer::IsCreated() && EditorSettingsService::IsCreated())
	{
		const auto budget = EditorSettingsService::Get().GetProjectSettings().ResourceStreamingBudgetMB;
		Engine::ResourceStreamer::Get().SetBudgetMB(static_cast<uint32>((std::max)(budget, 0)));
	}
	if (EditorSettingsService::IsCreated())
	{
		const auto& project = EditorSettingsService::Get().GetProjectSettings();
		Engine::ParticleSystem::SetMeshToParticlesBudget(static_cast<uint32>((std::max)(project.MeshToParticlesMaxParticles, 0)), static_cast<uint32>((std::max)(project.MeshToParticlesMaxConcurrent, 0)));
		Engine::ParticleSystem::SetScaleBudget(static_cast<uint32>((std::max)(project.ParticleMaxCpuParticles, 0)), static_cast<float>((std::max)(project.ParticleSimulationDistance, 0)));
	}
	m_SceneLoader->Draw();
	// 시작 씬 로드가 끝나기 전에 복원하면 뒤늦은 로드가 복원 결과를 덮어쓴다.
	if (RecoveryManager::IsCreated() && !IsSceneLoading() && !m_ProjectHubModal.IsOpen())
	{
		RecoveryManager::Get().DrawRecoveryModal();
	}
	MainDockspace();
	history.Synchronize(SceneManager::Get().GetCurrentScene(), pieManager.IsEditing());

	//ImGui::ShowDemoWindow(nullptr); // 데모 윈도우 (테스트용, 나중에 제거)

	for (auto& panel : m_ImGuiPanels)
	{
		if (ProjectSessionManager::IsCreated() &&
			!ProjectSessionManager::Get().IsEditorPanelEnabledByProject(panel->GetName()))
		{
			if (panel->IsOpen())
				panel->SetOpen(false);
			continue;
		}
		panel->Draw();
	}

	ApplyPendingPanelChanges();
	OpenPendingResourceEditor();
	m_ConsoleOverlay.Draw();
	// ImGui::ShowMetricsWindow(); // ImGui 내부 디버그 창: 상시 호출하지 않는다(필요 시 일시적으로 활성화)
	SynchronizeSceneDocumentAccess();
	if (!ImGui::IsAnyItemActive() && !ImGuizmo::IsUsing() &&
		!InputManager::Get().IsMouseButtonPressed(EMouseButton::Left))
	{
		history.Flush();

		const bool hasPopup = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
		const bool blockedByEditorState = ImGui::GetIO().WantTextInput || m_ConsoleOverlay.WasClosedThisFrame() ||
			m_DocumentController->HasPendingAction() ||
			m_DocumentController->HasResourceConfirmation() ||
			IsSceneLoading() || EditorSettingsService::Get().IsWindowChangePending() || ShortcutManager::Get().IsCapturing();
		const bool suppressed = blockedByEditorState || hasPopup;
		EShortcutContext activeContext = EShortcutContext::Global;
		std::wstring_view activePanel;
		const auto* navWindow = ImGui::GetCurrentContext()->NavWindow;
		const auto* focusedWindow = navWindow ? navWindow->RootWindow : nullptr;

		for (const auto* panel : m_ImGuiPanels)
		{
			if (!panel || !panel->IsOpen() || !focusedWindow || panel->m_PanelWindowId != focusedWindow->ID)
				continue;

			activeContext = panel->GetShortcutContext();
			activePanel = panel->GetName();
			break;
		}

		m_LastShortcutContext = activeContext;
		m_LastShortcutPanelName.assign(activePanel);

		// Panel draws can change focus before we evaluate the shortcuts for this frame.
		if (activeContext == EShortcutContext::ContentBrowser)
			history.BeginFrame();
		else
			history.AllowShortcuts(activeContext == EShortcutContext::Hierarchy);
		ShortcutManager::Get().ProcessShortcuts(activeContext, suppressed, activePanel);

		// 모달 팝업 안의 프리뷰 뷰포트가 호버·포커스되어 있으면, 액션 정의에서 허용한 프리뷰 단축키만 중앙 경로로 평가한다
		if (hasPopup && !blockedByEditorState && PreviewViewportWidget::GetShortcutTarget())
			ShortcutManager::Get().ProcessModalPreviewShortcuts();

		ProcessPendingDocumentActions();
	}

	NotificationManager::Get().DrawNotificationUI(m_ToolBar.GetFooterBarHeight());
	UpdateImeTextInputArea();
	DrawImeCompositionOverlay();
}

void ImGuiManager::UpdateImeTextInputArea()
{
	ImGuiIO& io = ImGui::GetIO();
	ImGuiContext* ctx = ImGui::GetCurrentContext();
	if (!ctx || !m_Window)
		return;

	if (!io.WantTextInput)
	{
		if (m_EditorOwnsTextInput)
		{
			m_EditorOwnsTextInput = false;
			m_LastImeWindow = nullptr;
			m_LastImeCursorOffset = -1;
			m_LastImeInputArea = {};
		}
		m_ImeCompositionText.clear();
		m_ImeCompositionCursor = 0;
		m_ImeCompositionLength = 0;
		return;
	}

	ImGuiViewport* vp = ctx->PlatformImeData.ViewportId != 0
		? ImGui::FindViewportByID(ctx->PlatformImeData.ViewportId) : ImGui::GetMainViewport();
	SDL_Window* targetWindow = (vp && vp->PlatformHandle)
		? static_cast<SDL_Window*>(vp->PlatformHandle) : m_Window;
	if (!targetWindow)
		return;

	if (!m_EditorOwnsTextInput)
	{
		SDL_StartTextInput(targetWindow);
		m_EditorOwnsTextInput = true;
	}

	const ImVec2 vpPos = vp ? vp->Pos : ImVec2(0.0f, 0.0f);
	const float lineHeight = (std::max)(ctx->PlatformImeData.InputLineHeight, EditorDesignTokens::Scale(18.0f, m_DisplayScale));
	const SDL_Rect area{
		static_cast<int>(std::round(ctx->PlatformImeData.InputPos.x - vpPos.x)),
		static_cast<int>(std::round(ctx->PlatformImeData.InputPos.y - vpPos.y)),
		1,
		(std::max)(1, static_cast<int>(std::round(lineHeight)))
	};
	const int32_t cursorOffset = 0;

	const bool changed = targetWindow != m_LastImeWindow ||
		cursorOffset != m_LastImeCursorOffset ||
		area.x != m_LastImeInputArea.x || area.y != m_LastImeInputArea.y ||
		area.w != m_LastImeInputArea.w || area.h != m_LastImeInputArea.h;
	if (changed)
	{
		SDL_SetTextInputArea(targetWindow, &area, cursorOffset);
		m_LastImeWindow = targetWindow;
		m_LastImeCursorOffset = cursorOffset;
		m_LastImeInputArea = area;
	}
}

void ImGuiManager::DrawImeCompositionOverlay()
{
	ImGuiIO& io = ImGui::GetIO();
	if (!io.WantTextInput)
	{
		m_ImeCompositionText.clear();
		m_ImeCompositionCursor = 0;
		m_ImeCompositionLength = 0;
		return;
	}
	if (m_ImeCompositionText.empty())
		return;

	ImGuiContext* ctx = ImGui::GetCurrentContext();
	if (!ctx)
		return;

	ImGuiViewport* vp = ctx->PlatformImeData.ViewportId != 0 ? ImGui::FindViewportByID(ctx->PlatformImeData.ViewportId) : nullptr;
	if (!vp)
		vp = ImGui::GetMainViewport();
	if (!vp)
		return;

	const float s = EditorDesignTokens::NormalizeDpiScale(m_DisplayScale);
	const ImVec2 textSize = ImGui::CalcTextSize(m_ImeCompositionText.c_str());
	const float padX = EditorDesignTokens::Scale(EditorDesignTokens::Spacing::ImeOverlayPadX, s);
	const float padY = EditorDesignTokens::Scale(EditorDesignTokens::Spacing::ImeOverlayPadY, s);
	const float boxW = (std::max)(textSize.x + padX * 2.0f, EditorDesignTokens::Scale(EditorDesignTokens::Spacing::ImeOverlayMinWidth, s));
	const float boxH = (std::max)(textSize.y, ctx->PlatformImeData.InputLineHeight) + padY * 2.0f;
	const float rounding = EditorDesignTokens::Scale(EditorDesignTokens::Rounding::Overlay, s);
	const float underlineThick = EditorDesignTokens::Scale(EditorDesignTokens::Spacing::ImeUnderlineThickness, s);

	ImVec2 pos = ctx->PlatformImeData.InputPos;
	pos.x = std::clamp(pos.x, vp->Pos.x + 2.0f, (std::max)(vp->Pos.x + 2.0f, vp->Pos.x + vp->Size.x - boxW - 2.0f));
	pos.y = std::clamp(pos.y, vp->Pos.y + 2.0f, (std::max)(vp->Pos.y + 2.0f, vp->Pos.y + vp->Size.y - boxH - 2.0f));

	const ImVec2 boxMax(pos.x + boxW, pos.y + boxH);
	ImDrawList* fg = ImGui::GetForegroundDrawList(vp);
	fg->AddRectFilled(pos, boxMax, EditorDesignTokens::Colors::ImeBg, rounding);
	fg->AddRect(pos, boxMax, EditorDesignTokens::Colors::ImeBorder, rounding);
	const ImVec2 textPos(pos.x + padX, pos.y + padY);
	fg->AddText(textPos, EditorDesignTokens::Colors::ImeText, m_ImeCompositionText.c_str());
	const float underlineY = textPos.y + textSize.y + 1.0f;
	const ImU32 underlineColor = m_ImeCompositionLength > 0
		? EditorDesignTokens::Colors::ImeActiveUnderline : EditorDesignTokens::Colors::ImeUnderline;
	fg->AddLine(ImVec2(textPos.x, underlineY), ImVec2(textPos.x + textSize.x, underlineY), underlineColor, underlineThick);
}

void ImGuiManager::OpenCommandPalette()
{
	m_CommandPaletteModal.Open(m_LastShortcutContext, m_LastShortcutPanelName);
}

void ImGuiManager::OpenRingMenu()
{
	m_RingMenuOverlay.Open(FindHoveredPanel());
}

bool ImGuiManager::CanOpenRingMenu() const
{
	return !m_RingMenuOverlay.IsOpen() && RingMenuOverlay::SupportsPanel(FindHoveredPanel());
}

IImGui* ImGuiManager::FindHoveredPanel() const
{
	const ImGuiContext* ctx = ImGui::GetCurrentContext();
	const ImGuiWindow* hovered = ctx ? ctx->HoveredWindow : nullptr;
	const ImGuiWindow* hoveredRoot = hovered ? hovered->RootWindow : nullptr;
	if (!hoveredRoot)
		return nullptr;

	for (IImGui* panel : m_ImGuiPanels)
	{
		if (!panel || !panel->IsOpen())
			continue;
		if (panel->m_PanelWindowId == hoveredRoot->ID)
			return panel;
	}
	return nullptr;
}

void ImGuiManager::MainDockspace()
{
	const float playBarBottom = m_ToolBar.Draw(m_Window);
	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	const float dockBottom = viewport->WorkPos.y + viewport->WorkSize.y - m_ToolBar.GetFooterBarHeight();
	ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x, playBarBottom));
	const ImVec2 dockSize(viewport->WorkSize.x, std::max(1.0f, dockBottom - playBarBottom));
	ImGui::SetNextWindowSize(dockSize);
	ImGui::SetNextWindowViewport(viewport->ID);

	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));

	ImGuiWindowFlags window_flags = ImGuiWindowFlags_NoDocking;
	window_flags |= ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
	window_flags |= ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;
	// [수정] ImGuiWindowFlags_NoBackground를 제거하여 기본 창 배경색(ImGuiCol_WindowBg)이 칠해지도록 함

	ImGui::Begin("##MainDockSpace", nullptr, window_flags);
	ImGui::PopStyleVar(3);

	ImGuiID dockspace_id = ImGui::GetID("MyDockSpace");
	ApplyPendingLayoutPreset(dockspace_id, dockSize);
	// [수정] ImGuiDockNodeFlags_PassthruCentralNode 대신 ImGuiDockNodeFlags_None 사용
	ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);

	ImGui::End();
}
#pragma endregion

#pragma region Helper
ImTextureID ImGuiManager::GetImGuiTextureID(Engine::RHITexture* texture)
{
	if (texture == nullptr) return ImTextureID{};

	ImTextureID textureID{};

	switch (m_RHIType)
	{
	case ERHIType::SDLGPU:
		textureID = (ImTextureID)texture->GetNativeHandle();
		break;
	case ERHIType::DirectX12:
	{
		const auto* dxTexture = static_cast<const Engine::DirectX12Texture*>(texture);
		textureID = dxTexture->GetSRVGPUHandle().ptr;
		break;
	}
	case ERHIType::Vulkan:
		textureID = GetVulkanImGuiTextureID(texture);
		break;
	default:
		break;
	}

	if (textureID != ImTextureID{} && m_FrameTextures.insert(texture).second)
		texture->AddRef();

	return textureID;
}
void ImGuiManager::ReleaseFrameTextures()
{
	for (auto* texture : m_FrameTextures)
		texture->Release();

	m_FrameTextures.clear();
}
#pragma endregion

#pragma region Settings
void ImGuiManager::NotifySettingsChange(const EditorSettingsChangeResult& result)
{
	const char* key = "EditorSettings.ApplyFailed";
	auto level = ELogLevel::Error;

	if (result.Applied && result.SaveStatus == EEditorSettingsSaveStatus::Saved)
	{
		key = "EditorSettings.Saved";
		level = ELogLevel::Info;
	}
	else if (result.Applied)
	{
		key = result.SaveStatus == EEditorSettingsSaveStatus::SessionOnly
			? "EditorSettings.SessionOnly" : "EditorSettings.SaveFailed";
		level = ELogLevel::Warn;
	}

	NotificationManager::Get().AddNotification(LOCAL("EditorSettings.Title"), LOCAL(key), level);
}

void ImGuiManager::ApplyCameraPreferences(float speed, float fov)
{
	for (auto* panel : m_ImGuiPanels)
	{
		if (auto* cameraPanel = dynamic_cast<CameraViewportPanel*>(panel))
			cameraPanel->ApplyCameraPreferences(speed, fov);
	}
	PreviewViewportWidget::ApplyGlobalCameraPreferences(speed, fov);
}

// 프리뷰 카메라는 대상 크기로 Near·Far를 자동 설정하므로 뷰포트 패널에만 적용한다.
void ImGuiManager::ApplyCameraClipPlanes(float nearPlane, float farPlane)
{
	for (auto* panel : m_ImGuiPanels)
	{
		auto* cameraPanel = dynamic_cast<CameraViewportPanel*>(panel);
		if (cameraPanel && !cameraPanel->SetCameraClipPlanes(nearPlane, farPlane))
			BAM_LOG(Warn, "Editor", "Viewport", "Camera clip planes could not be applied: near={}, far={}", nearPlane, farPlane);
	}
}
#pragma endregion
