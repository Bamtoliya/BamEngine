#pragma once
#include "ImGuiInterface.h"
#include "EditorSettings.h"
#include "ImGuiManager.h"

EResult IImGui::Initialize(void* arg)
{
	if (m_Registered)
		return EResult::AlreadyInitialized;

	if (!ImGuiManager::IsCreated())
		return EResult::Fail;

	const EResult initResult = OnInitialize(arg);
	if (initResult != EResult::Success)
		return initResult;

	const EResult registerResult = ImGuiManager::Get().AddImGuiPanel(this);
	m_Registered = (registerResult == EResult::Success);
	return registerResult;
}

void IImGui::CaptureState(EditorWorkspace& workspace) const
{
	workspace.PanelOpenStates[GetName()] = IsOpen();
}

void IImGui::RestoreState(const EditorWorkspace& workspace)
{
	const auto found = workspace.PanelOpenStates.find(GetName());

	if (found != workspace.PanelOpenStates.end())
		SetOpen(found->second);
}

bool IImGui::BeginPanelWindow(const char* title, bool& open, ImGuiWindowFlags flags)
{
	const bool focusRequested = m_FocusRequested;
	if (focusRequested)
	{
		ImGui::SetNextWindowFocus();
		m_FocusRequested = false;
	}

	const bool visible = ImGui::Begin(title, &open, flags);
	if (ImGuiWindow* window = ImGui::GetCurrentWindow())
	{
		m_PanelWindowId = window->ID;
		const bool rightClickFocus = visible &&
			!ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
			ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows) &&
			ImGui::IsMouseClicked(ImGuiMouseButton_Right);
		if (focusRequested || rightClickFocus)
		{
			ImGui::FocusWindow(window, ImGuiFocusRequestFlags_UnlessBelowModal);
			ImGui::BringWindowToDisplayFront(window);
			ImGuiViewport* viewport = window->Viewport;
			const auto setWindowFocus = ImGui::GetPlatformIO().Platform_SetWindowFocus;
			if (viewport && viewport->PlatformWindowCreated && viewport->PlatformUserData && setWindowFocus)
				setWindowFocus(viewport);
		}
	}

	if (m_CloseRequestFrame == ImGui::GetFrameCount())
		open = false;

	m_CloseRequestFrame = -1;
	return visible;
}
