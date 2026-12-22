#pragma once

#include "imgui.h"
#include "EditorUI.h"
#include "ToolBar.h"

#include "SceneManager.h"
#include "ShortcutManager.h"

#include "LocalizationManager.h"

#include "ImGuiPanels.h"
#include "ImGuiManager.h"

#include "Application.h"

#include <archive/JsonArchive.h>
#include "FileDialogs.h"

#include "SelectionManager.h"
#include "AssetManager.h"
#include "AssetOutputRedirect.h"
#include "ModelImporter.h"

#include "PIEManager.h"
#include "HotReloadManager.h"
#include "ModuleHotReloadManager.h"
#include "ShaderHotReloadManager.h"
#include "NotificationManager.h"
#include "ProjectSessionManager.h"
#include "SceneDocument.h"
#include "EditorSettingsService.h"
#include "PlatformPath.h"
#include "ModuleBuildManager.h"
#include "CrashHandler.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>
#include "AssetWorkerHost.h"
#include "SceneViewportPanel.h"


namespace
{
	float GetWindowControlWidth()
	{
		float width = ImGui::GetFontSize() * 2.5f;
		for (const char* icon : { ICON_FA_MINUS, ICON_FA_WINDOW_RESTORE, ICON_FA_WINDOW_MAXIMIZE, ICON_FA_XMARK })
			width = std::max(width, EditorUI::GetIconButtonSize(icon, true).x);
		return std::ceil(width);
	}

	float GetMainMenuRightEdge()
	{
		const float contentRight = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
		return std::floor(std::min(contentRight, ImGui::GetWindowDrawList()->GetClipRectMax().x));
	}

	void DrawActionTooltip(const char* titleKey, const char* actionId, const std::string& details = {})
	{
		std::string tooltip = LOCAL(titleKey);
		const char* hint = ShortcutManager::Get().GetShortcutHint(actionId);

		if (hint && hint[0] != '\0')
		{
			tooltip += " (";
			tooltip += hint;
			tooltip += ')';
		}

		if (!details.empty())
		{
			tooltip += '\n';
			tooltip += details;
		}

		ImGui::SetTooltip("%s", tooltip.c_str());
	}
}

float ToolBar::Draw(SDL_Window* window)
{
	m_MainMenuBarLayout = {};
	const auto framePadding = ImGui::GetStyle().FramePadding;
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(framePadding.x, std::max(framePadding.y, ImGui::GetFontSize() * 0.15f)));
	if (ImGui::BeginMainMenuBar())
	{
		const float controlWidth = GetWindowControlWidth();
		const float available = GetMainMenuRightEdge() - ImGui::GetCursorScreenPos().x;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		const float reserved = window ? controlWidth * 3.0f + spacing : 0.0f;
		const char* menuKeys[] = { "EditorMenu.File", "EditorMenu.Edit", "Viewport.Scene", "EditorMenu.Window", "EditorMenu.Help" };
		float menuWidth = ImGui::CalcTextSize(ICON_FA_CUBES " BamEngine").x + ImGui::GetStyle().ItemSpacing.x * 3.0f;
		for (const char* key : menuKeys)
			menuWidth += ImGui::CalcTextSize(LOCAL_CSTR(key)).x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
		const auto drawMenus = [&] { DrawFileMenu(); DrawEditMenu(); DrawSceneMenu(); DrawWindowMenu(); DrawHelpMenu(); };
		if (menuWidth + reserved <= available)
		{
			ImGui::TextUnformatted(ICON_FA_CUBES " BamEngine");
			drawMenus();
		}
		else if (available >= (window ? controlWidth : 0.0f) + ImGui::CalcTextSize(ICON_FA_BARS).x + spacing * 2.0f &&
			ImGui::BeginMenu(ICON_FA_BARS "###MainMenuOverflow"))
		{
			drawMenus();
			ImGui::EndMenu();
		}

		const ImVec2 viewportPos = ImGui::GetMainViewport()->Pos;
		const ImVec2 barPos = ImGui::GetWindowPos();
		m_MainMenuBarLayout.Top = barPos.y - viewportPos.y;
		m_MainMenuBarLayout.Bottom = m_MainMenuBarLayout.Top + ImGui::GetWindowHeight();
		m_MainMenuBarLayout.MenusEndX = ImGui::GetCursorScreenPos().x - viewportPos.x;
		m_MainMenuBarLayout.WindowButtonsBeginX = barPos.x - viewportPos.x + ImGui::GetWindowWidth();
		DrawWindowControls(window);

		ImGui::EndMainMenuBar();
	}

	ImGui::PopStyleVar();
	const ImGuiViewport* vp = ImGui::GetMainViewport();
	const float playBarH = GetPlayBarHeight();
	const float footerBarH = GetFooterBarHeight();

	ImGuiWindowFlags barFlags = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
		ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
		ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavFocus;

	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 4.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));

	// 1. 상단 Play Bar
	ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y));
	ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, playBarH));
	ImGui::SetNextWindowViewport(vp->ID);
	const bool playBarVisible = ImGui::Begin("##PlayBarRow", nullptr, barFlags);
	const float playBarBottom = ImGui::GetWindowPos().y + ImGui::GetWindowHeight();
	if (playBarVisible) DrawPlayControls();
	ImGui::End();
	ImGui::PopStyleVar(2);

	// 2. 하단 슬림 Footer Bar (WindowMinSize 제한 해제 및 패딩 축소)
	ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 2.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 1.0f));
	ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y + vp->WorkSize.y - footerBarH));
	ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, footerBarH));
	ImGui::SetNextWindowViewport(vp->ID);
	if (ImGui::Begin("##FooterBarRow", nullptr, barFlags))
	{
		DrawFooterControls();
	}
	ImGui::End();
	NotificationManager::Get().DrawHistoryPopup();
	ImGui::PopStyleVar(3);
	ImGui::PopStyleVar(2);
	DrawSaveLayoutModal();
	DrawManageLayoutsModal();
	DrawAboutModal();
	return playBarBottom;
}

bool ToolBar::IsMainWindowDragArea(const SDL_Point& point) const
{
	return m_MainMenuBarLayout.IsDragArea(static_cast<float>(point.x), static_cast<float>(point.y));
}


#pragma region FileMenu
void ToolBar::DrawFileMenu()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.File").c_str()))
	{
		ACTION_MENU_ITEM(LOCAL_CSTR("Action.Project.OpenHub"), "Project.OpenHub");
		if (ImGui::BeginMenu(LOCAL_LABEL("ProjectHub.RecentProjects").c_str()))
		{
			const std::vector<RecentProjectEntry> emptyEntries;
			const auto& recentProjects = EditorSettingsService::IsCreated()
				? EditorSettingsService::Get().GetRecentProjects() : emptyEntries;
			const auto activeRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectRoot());

			if (recentProjects.empty())
			{
				ImGui::BeginDisabled();
				ImGui::MenuItem(LOCAL_CSTR("ProjectHub.NoRecentProjects"));
				ImGui::EndDisabled();
			}
			else
			{
				for (size_t i = 0; i < recentProjects.size(); ++i)
				{
					const auto& entry = recentProjects[i];
					const std::filesystem::path entryTarget = !entry.ProjectFilePath.empty()
						? std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectFilePath))
						: std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectRoot));
					const auto entryRoot = Engine::PlatformPath::Normalize(!entry.ProjectRoot.empty()
						? std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectRoot))
						: entryTarget.parent_path());
					const bool isActive = !activeRoot.empty() && Engine::PlatformPath::IsSamePath(activeRoot, entryRoot);
					const std::string displayName = entry.ProjectName.empty() ? entry.ProjectRoot : entry.ProjectName;

					ImGui::PushID(static_cast<int>(i));
					if (ImGui::MenuItem(displayName.c_str(), nullptr, isActive, !isActive))
					{
						if (!ImGuiManager::Get().RequestProjectSwitch(entryTarget))
							NotificationManager::Get().AddNotification(LOCAL("ProjectHub.Title"),
								LOCAL("ProjectHub.SwitchBusy"), ELogLevel::Warn);
					}
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					{
						const std::string& pathHint = !entry.ProjectFilePath.empty()
							? entry.ProjectFilePath : entry.ProjectRoot;
						if (!pathHint.empty())
							ImGui::SetTooltip("%s", pathHint.c_str());
					}
					ImGui::PopID();
				}
			}
			ImGui::EndMenu();
		}
		ImGui::Separator();

		ACTION_MENU_ITEM(LOCAL_CSTR("Action.File.Exit"), "File.Exit");
		if (false)
		{
			SDL_Event quit_event;
			quit_event.type = SDL_EVENT_QUIT;
			SDL_PushEvent(&quit_event);
		}
		ACTION_MENU_ITEM(LOCAL_CSTR("Action.File.ImportAsset"), "File.ImportAsset");
		if (false)
		{
			ImportAsset();
		}
		if (ImGui::MenuItem(LOCAL_CSTR("ResourceEditor.LoadResource"), ""))
		{
			LoadResourceFile();
		}

		if (ImGui::MenuItem(LOCAL_LABEL("BuildProfile.Open").c_str()))
		{
			if (auto* panel = ImGuiManager::Get().GetImGuiPanel(L"BuildProfile"))
				panel->Focus();
		}

		ImGui::Separator();

		auto& sm = ShortcutManager::Get();
		if (ImGui::MenuItem(LOCAL_LABEL("Settings.Title").c_str(), sm.GetShortcutHint("Editor.OpenSettings")))
		{
			if (auto* panel = dynamic_cast<UnifiedSettingsPanel*>(ImGuiManager::Get().GetImGuiPanel(L"UnifiedSettings")))
				panel->OpenWithCategory(EUnifiedSettingsCategory::General);
		}

		ImGui::EndMenu();
	}
}

void ToolBar::ImportAsset()
{
	wstring filePath;
	if (!FileDialogs::OpenFileDialog(filePath, {
	{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.AssetFiles")), L"*.*" }
		}, L"", EFileDialogContext::ResourceImport))
		return;

	const filesystem::path sourcePath(filePath);
	wstring extension = sourcePath.extension().wstring();
	for (wchar_t& character : extension)
		character = static_cast<wchar_t>(std::towlower(character));

	const bool isModel = extension == L".fbx" || extension == L".obj" || extension == L".gltf" || extension == L".glb" || extension == L".vrm";
	const bool isTexture = extension == L".png" || extension == L".jpg" || extension == L".jpeg" ||
		extension == L".tga" || extension == L".bmp";
	// 읽기 전용 위치의 모델·텍스처는 프로젝트 애셋 아래 같은 하위 경로로 출력을 돌린다.
	bool redirected = false;
	const filesystem::path destination = isModel
		? ModelImporter::ResolveWritableDestinationDirectory(sourcePath, sourcePath.parent_path(), &redirected)
		: isTexture ? Editor::ResolveReadOnlyOutputDirectory(sourcePath.parent_path(), L"Texture", &redirected) : sourcePath;
	if (redirected)
		NotificationManager::Get().AddNotification(LOCAL("ContentBrowser.Title"), LOCAL_FMT("ContentBrowser.ImportRedirected",
			Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(destination))), ELogLevel::Warn);

	if (isModel || isTexture)
	{
		AssetManager::Get().ImportAsync(sourcePath, destination);
		return;
	}

	const EResult result = AssetManager::Get().Import(sourcePath, destination);
	if (result != EResult::Success)
	{
		BAM_LOG(Error, "Editor", "Asset", "Toolbar import failed: source={}, result={}",
			sourcePath.string(), ResultToString(result));
		return;
	}

	if (auto* panel = ContentBrowserPanel::GetActive())
		panel->RequestRefresh();
}

void ToolBar::LoadResourceFile()
{
	wstring filePath;
	if (!FileDialogs::OpenFileDialog(filePath, {
	{ Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.ResourceFiles")), L"*.bam*;*.json;*.beve" }
		}, L"", EFileDialogContext::ResourceOpen))
		return;

	auto& manager = ResourceManager::Get();
	const auto handle = manager.LoadFile(filePath);

	if (!manager.IsValid(handle))
	{
		BAM_LOG(Error, "Editor", "Asset", "Toolbar resource load failed: path={}", Engine::Unicode::WideToUtf8(filePath));
		NotificationManager::Get().AddNotification(LOCAL("Notification.LoadResourceFailed"),
			LOCAL_FMT("Notification.ResourceLoadFailed", Engine::Unicode::WideToUtf8(filePath)), ELogLevel::Error, 3.0f);
		return;
	}

	BAM_LOG(Info, "Editor", "Asset", "Toolbar resource loaded: path={}", Engine::Unicode::WideToUtf8(filePath));
	NotificationManager::Get().AddNotification(LOCAL("Notification.LoadResourceSucceeded"),
		LOCAL_FMT("Notification.ResourceLoadSucceeded", Engine::Unicode::WideToUtf8(filePath)), ELogLevel::Info, 3.0f);
}
#pragma endregion

#pragma region EditMenu
void ToolBar::DrawEditMenu()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Edit").c_str()))
	{
		ACTION_MENU_ITEM(LOCAL_CSTR("EditorCommon.Undo"), "Edit.Undo");
		ACTION_MENU_ITEM(LOCAL_CSTR("EditorCommon.Redo"), "Edit.Redo");
		ImGui::Separator();
		ACTION_MENU_ITEM(LOCAL_CSTR("EditorCommon.Copy"), "Edit.Copy");
		ACTION_MENU_ITEM(LOCAL_CSTR("EditorCommon.Paste"), "Edit.Paste");
		ACTION_MENU_ITEM(LOCAL_CSTR("Hierarchy.Duplicate"), "Edit.Duplicate");
		ACTION_MENU_ITEM(LOCAL_CSTR("EditorCommon.Delete"), "Edit.Delete");
		ImGui::Separator();
		ACTION_MENU_ITEM(LOCAL_CSTR("Action.Editor.CommandPalette"), "Editor.CommandPalette");
		if (ImGui::MenuItem(LOCAL_LABEL("Settings.CategoryShortcuts").c_str()))
		{
			if (auto* panel = dynamic_cast<UnifiedSettingsPanel*>(ImGuiManager::Get().GetImGuiPanel(L"UnifiedSettings")))
				panel->OpenWithCategory(EUnifiedSettingsCategory::Shortcuts);
		}
		if (ImGui::MenuItem(LOCAL_LABEL("EditorMenu.Plugins").c_str()))
		{
			if (auto* panel = ImGuiManager::Get().GetImGuiPanel(L"PluginManager"))
				panel->Focus();
		}
		ImGui::EndMenu();
	}
}
#pragma endregion

#pragma region SceneMenu
void ToolBar::DrawSceneMenu()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("Viewport.Scene").c_str()))
	{
		ACTION_MENU_ITEM(LOCAL_CSTR("Action.File.NewScene"), "File.NewScene");
		ACTION_MENU_ITEM(LOCAL_CSTR("Action.File.SaveScene"), "File.SaveScene");
		auto* document = Application::Get().GetSceneDocument();
		const bool canSave = PIEManager::Get().IsEditing() && document && document->CanSave();

		ACTION_MENU_ITEM(LOCAL_LABEL("EditorDocument.SaveAs").c_str(), "File.SaveSceneAs");
		if (false)
			SaveScene(true);

		if (document && document->HasUnsavedChanges())
			ImGui::TextUnformatted(LOCAL_CSTR("EditorDocument.Modified"));
		ACTION_MENU_ITEM(LOCAL_CSTR("Action.File.LoadScene"), "File.LoadScene");
		ImGui::Separator();
		ACTION_MENU_ITEM(LOCAL_CSTR("Action.File.CloseScene"), "File.CloseScene");
		if (false)
		{
			ImGuiManager::Get().RequestCloseScene();
		}
		ImGui::EndMenu();
	}
}
void ToolBar::NewScene()
{
	ImGuiManager::Get().RequestNewScene();
}

void ToolBar::SaveScene(bool saveAs)
{
	if (!PIEManager::Get().IsEditing())
	{
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL("EditorDocument.SaveUnavailable"), ELogLevel::Warn);
		return;
	}

	auto& controller = ImGuiManager::Get().GetDocumentController();

	if (controller.IsBusy())
	{
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL("EditorDocument.OperationBusy"), ELogLevel::Warn);
		return;
	}

	const auto id = Application::Get().GetSceneDocumentId();

	if (!controller.RequestSave(id, saveAs))
	{
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL("EditorDocument.SaveUnavailable"), ELogLevel::Warn);
	}
}
void ToolBar::LoadScene()
{
	auto& gui = ImGuiManager::Get();

	if (!PIEManager::Get().IsEditing())
	{
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL("EditorDocument.SceneActionUnavailable"), ELogLevel::Warn);
		return;
	}

	if (gui.GetDocumentController().IsBusy())
	{
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL("EditorDocument.OperationBusy"), ELogLevel::Warn);
		return;
	}

	std::wstring filePath;
	if (!FileDialogs::OpenFileDialog(filePath,
		{ { Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.SceneFiles")), L"*.bamscene.json;*.json" } },
		L"", EFileDialogContext::SceneOpen))
	{
		return;
	}

	gui.RequestOpenScene(std::filesystem::path(filePath));
}
#pragma endregion

#pragma region WindowMenu

void ToolBar::DrawWindowMenu()
{
	auto& gui = ImGuiManager::Get();

	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Window").c_str()))
	{
		if (ImGui::MenuItem(LOCAL_LABEL("Settings.CategoryGraphic").c_str()))
		{
			if (auto* panel = dynamic_cast<UnifiedSettingsPanel*>(ImGuiManager::Get().GetImGuiPanel(L"UnifiedSettings")))
				panel->OpenWithCategory(EUnifiedSettingsCategory::Graphic);
		}

		if (ImGui::MenuItem(LOCAL_LABEL("ToolBar.NewViewportPanel").c_str()))
			AddNewViewportPanel();

		const bool hasMissing = gui.HasMissingResources() && PIEManager::Get().IsEditing();
		const std::size_t unresolvedCount = gui.GetUnresolvedMissingResourceCount();
		const std::string missingLabel = unresolvedCount > 0
			? LOCAL("EditorDocument.OpenMissingResources") + " (" + std::to_string(unresolvedCount) + ")###OpenMissingResources"
			: LOCAL("EditorDocument.OpenMissingResources") + "###OpenMissingResources";
		if (ImGui::MenuItem(missingLabel.c_str(), nullptr, false, hasMissing))
			gui.OpenMissingResourceRecoveryModal();

		ImGui::Separator();

		if (ImGui::BeginMenu(LOCAL_LABEL("ToolBar.Layouts").c_str()))
		{
			ACTION_MENU_ITEM(LOCAL_CSTR("Action.Layout.Preset.Default"), "Layout.Preset.Default");
			ACTION_MENU_ITEM(LOCAL_CSTR("Action.Layout.Preset.TwoD"), "Layout.Preset.TwoD");
			ACTION_MENU_ITEM(LOCAL_CSTR("Action.Layout.Preset.WideViewport"), "Layout.Preset.WideViewport");
			ACTION_MENU_ITEM(LOCAL_CSTR("Action.Layout.Preset.ScriptingGraph"), "Layout.Preset.ScriptingGraph");

			ImGui::Separator();
			gui.EnsureCustomLayoutsLoaded();
			const auto& customLayouts = gui.GetCustomLayouts();
			if (customLayouts.empty())
			{
				ImGui::BeginDisabled();
				ImGui::MenuItem(LOCAL_CSTR("ToolBar.LayoutNoSaved"));
				ImGui::EndDisabled();
			}
			else
			{
				for (std::size_t i = 0; i < customLayouts.size(); ++i)
				{
					const auto& layout = customLayouts[i];
					ImGui::PushID(static_cast<int>(i));
					const std::string itemLabel = layout.Name + "###CustomLayout";
					if (ImGui::MenuItem(itemLabel.c_str()))
						gui.RequestCustomLayout(layout.Name, true);
					ImGui::PopID();
				}
			}

			ImGui::Separator();
			if (ImGui::MenuItem(LOCAL_LABEL("ToolBar.LayoutSaveCurrent").c_str()))
			{
				gui.RefreshCustomLayouts();
				m_SaveLayoutNameBuf[0] = '\0';
				m_SaveLayoutError.clear();
				m_ShowSaveLayoutModal = true;
			}
			if (ImGui::MenuItem(LOCAL_LABEL("ToolBar.LayoutManageSaved").c_str(), nullptr, false, !customLayouts.empty()))
			{
				gui.RefreshCustomLayouts();
				m_ShowManageLayoutsModal = true;
			}
			ImGui::EndMenu();
		}

		if (ImGui::BeginMenu(LOCAL_LABEL("ToolBar.Panels").c_str()))
		{
			const auto drawCategory = [&gui](EPanelMenuCategory category, const string& label)
				{
					if (!ImGui::BeginMenu(label.c_str()))
						return;

					for (auto* panel : gui.GetImGuiPanels())
					{
						if (panel->GetPanelMenuCategory() != category)
							continue;
						if (ProjectSessionManager::IsCreated() &&
							!ProjectSessionManager::Get().IsEditorPanelEnabledByProject(panel->GetName()))
							continue;

						bool open = panel->IsOpen();
						ImGui::PushID(panel);
						const string panelLabel = panel->GetDisplayName() + "###Panel";
						if (ImGui::MenuItem(panelLabel.c_str(), nullptr, &open))
							panel->SetOpen(open);
						ImGui::PopID();
					}

					ImGui::EndMenu();
				};

			drawCategory(EPanelMenuCategory::Viewport, LOCAL_LABEL("EditorMenu.PanelViewports"));
			drawCategory(EPanelMenuCategory::SceneEditing, LOCAL_LABEL("EditorMenu.PanelSceneEditing"));
			drawCategory(EPanelMenuCategory::Assets, LOCAL_LABEL("EditorMenu.PanelAssets"));
			drawCategory(EPanelMenuCategory::GraphAnimation, LOCAL_LABEL("EditorMenu.PanelGraphAnimation"));
			drawCategory(EPanelMenuCategory::Diagnostics, LOCAL_LABEL("EditorMenu.PanelDiagnostics"));
			drawCategory(EPanelMenuCategory::Other, LOCAL_LABEL("EditorCommon.Other"));

			ImGui::Separator();
			if (ImGui::MenuItem(LOCAL_LABEL("ToolBar.NewContentBrowser").c_str()))
				ContentBrowserPanel::OpenAdditional();

			ImGui::EndMenu();
		}



		ImGui::EndMenu();
	}

	DrawNewViewportPopup();
}
void ToolBar::AddNewViewportPanel()
{
	m_newViewportDesc = ViewportPanelDesc();
	strcpy_s(m_NewViewportNameBuf, LOCAL_CSTR("Viewport.NewName"));
	m_ShowNewViewportPopup = true;
}
void ToolBar::DrawNewViewportPopup()
{
	if (m_ShowNewViewportPopup)
	{
		ImGui::OpenPopup("NewViewportPopup");
		m_ShowNewViewportPopup = false;
	}
	if (ImGui::BeginPopup("NewViewportPopup"))
	{
		constexpr ImGuiTableFlags NewViewportFieldsFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
		if (EditorUI::BeginSettingsTable("NewViewportFields", 2, NewViewportFieldsFlags))
		{
			ImGui::TableSetupColumn("##Label", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 6.0f);
			ImGui::TableSetupColumn("##Widget", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 14.0f);
			EditorUI::PropertyRow("EditorCommon.Name");
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::InputText("##ViewportName", m_NewViewportNameBuf, sizeof(m_NewViewportNameBuf));
			EditorUI::PropertyRow("EditorCommon.Width");
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::InputInt("##ViewportWidth", (int*)&m_newViewportDesc.RenderTargetWidth);
			EditorUI::PropertyRow("EditorCommon.Height");
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::InputInt("##ViewportHeight", (int*)&m_newViewportDesc.RenderTargetHeight);
			EditorUI::EndSettingsTable();
		}
		const char* cameraTypes[] = { "Perspective", "Orthographic" };
		//int currentCameraType = (int)m_newViewportDesc.CameraType;
		//if (ImGui::Combo("Camera Type", &currentCameraType, cameraTypes, IM_ARRAYSIZE(cameraTypes)))
		//{
		//	m_newViewportDesc.CameraType = (EViewportCameraType)currentCameraType;
		//}
		//const char* viewportModes[] = { "Wireframe", "Solid", "Textured" };
		//int currentViewportMode = (int)m_newViewportDesc.ViewportMode;
		//if (ImGui::Combo("Viewport Mode", &currentViewportMode, viewportModes, IM_ARRAYSIZE(viewportModes)))
		//{
		//	m_newViewportDesc.ViewportMode = (EViewportMode)currentViewportMode;
		//}
		const EditorUI::DialogAction actions[] = { { "EditorCommon.Cancel" }, { "EditorCommon.Create" } };
		const int action = EditorUI::DialogButtonBar("CreateViewportActions", actions, IM_ARRAYSIZE(actions));
		if (action == 1)
		{
			m_newViewportDesc.Name = Engine::Unicode::Utf8ToWide(m_NewViewportNameBuf);
			if (BaseViewportPanel::CreateAndRegister(m_newViewportDesc))
				ImGui::CloseCurrentPopup();
		}
		if (action == 0)
		{
			ImGui::CloseCurrentPopup();
		}
		
		ImGui::EndPopup();
	}
}

void ToolBar::DrawSaveLayoutModal()
{
	const std::string title = LOCAL("ToolBar.LayoutSaveModalTitle") + "###SaveEditorLayoutModal";
	if (m_ShowSaveLayoutModal)
	{
		ImGui::OpenPopup(title.c_str());
		m_ShowSaveLayoutModal = false;
	}

	const float fontSize = ImGui::GetFontSize();
	ImGui::SetNextWindowSize(ImVec2(std::max(400.0f, fontSize * 24.0f), 0.0f), ImGuiCond_Appearing);
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

	if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
	{
		auto& gui = ImGuiManager::Get();
		const auto& customLayouts = gui.GetCustomLayouts();

		ImGui::TextUnformatted(LOCAL_CSTR("EditorCommon.Name"));
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::IsWindowAppearing())
			ImGui::SetKeyboardFocusHere();
		const bool submitByEnter = ImGui::InputTextWithHint(
			"##SaveLayoutName",
			LOCAL_CSTR("ToolBar.LayoutNamePlaceholder"),
			m_SaveLayoutNameBuf,
			sizeof(m_SaveLayoutNameBuf),
			ImGuiInputTextFlags_EnterReturnsTrue);

		std::string_view rawInput(m_SaveLayoutNameBuf);
		while (!rawInput.empty() && std::isspace(static_cast<unsigned char>(rawInput.front())) != 0)
			rawInput.remove_prefix(1);
		while (!rawInput.empty() && std::isspace(static_cast<unsigned char>(rawInput.back())) != 0)
			rawInput.remove_suffix(1);

		bool willOverwrite = false;
		if (!rawInput.empty())
		{
			for (const auto& existing : customLayouts)
			{
				if (existing.Name.size() == rawInput.size() &&
					std::equal(existing.Name.begin(), existing.Name.end(), rawInput.begin(),
						[](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }))
				{
					willOverwrite = true;
					break;
				}
			}
		}

		if (willOverwrite)
			ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.30f, 1.0f), "%s", LOCAL_CSTR("ToolBar.LayoutOverwriteWarning"));
		if (!m_SaveLayoutError.empty())
			ImGui::TextColored(ImVec4(0.95f, 0.40f, 0.35f, 1.0f), "%s", m_SaveLayoutError.c_str());

		if (!customLayouts.empty())
		{
			ImGui::Spacing();
			ImGui::TextDisabled("%s", LOCAL_CSTR("ToolBar.LayoutExistingList"));
			const float listHeight = std::min(fontSize * 7.5f, static_cast<float>(customLayouts.size()) * (ImGui::GetFrameHeightWithSpacing()) + fontSize * 0.8f);
			if (ImGui::BeginChild("##ExistingLayoutsList", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders))
			{
				for (std::size_t i = 0; i < customLayouts.size(); ++i)
				{
					const auto& layout = customLayouts[i];
					ImGui::PushID(static_cast<int>(i));
					const std::string itemLabel = layout.Name + "###ExistingLayoutPick";
					if (ImGui::Selectable(itemLabel.c_str(), false))
					{
						strncpy_s(m_SaveLayoutNameBuf, sizeof(m_SaveLayoutNameBuf), layout.Name.c_str(), _TRUNCATE);
						m_SaveLayoutError.clear();
					}
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
		}

		ImGui::Spacing();
		const EditorUI::DialogAction actions[] = { { "EditorCommon.Cancel" }, { "EditorCommon.Save" } };
		const int action = EditorUI::DialogButtonBar("SaveLayoutActions", actions, IM_ARRAYSIZE(actions));
		if (action == 1 || submitByEnter)
		{
			if (rawInput.empty())
			{
				m_SaveLayoutError = LOCAL("ToolBar.LayoutEmptyNameError");
			}
			else if (gui.SaveCurrentLayoutAs(rawInput, true))
			{
				m_SaveLayoutError.clear();
				ImGui::CloseCurrentPopup();
			}
		}
		else if (action == 0)
		{
			m_SaveLayoutError.clear();
			ImGui::CloseCurrentPopup();
		}

		ImGui::EndPopup();
	}
}

void ToolBar::DrawManageLayoutsModal()
{
	const std::string title = LOCAL("ToolBar.LayoutManageModalTitle") + "###ManageEditorLayoutsModal";
	if (m_ShowManageLayoutsModal)
	{
		ImGui::OpenPopup(title.c_str());
		m_ShowManageLayoutsModal = false;
	}

	const float fontSize = ImGui::GetFontSize();
	ImGui::SetNextWindowSize(ImVec2(std::max(460.0f, fontSize * 28.0f), std::max(260.0f, fontSize * 16.0f)), ImGuiCond_Appearing);
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

	if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings))
	{
		auto& gui = ImGuiManager::Get();
		const auto customLayouts = gui.GetCustomLayouts();

		const EditorUI::DialogAction closeActions[] = { { "EditorCommon.Close" } };
		const float footerReserve = EditorUI::GetDialogButtonBarHeight(closeActions, IM_ARRAYSIZE(closeActions)) + ImGui::GetStyle().ItemSpacing.y * 2.0f;
		const float listHeight = std::max(120.0f, ImGui::GetContentRegionAvail().y - footerReserve);

		if (ImGui::BeginChild("##ManageLayoutsList", ImVec2(0.0f, listHeight), ImGuiChildFlags_Borders))
		{
			if (customLayouts.empty())
			{
				ImGui::TextDisabled("%s", LOCAL_CSTR("ToolBar.LayoutNoSaved"));
			}
			else if (ImGui::BeginTable("##ManageLayoutsTable", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
			{
				ImGui::TableSetupColumn("##LayoutNameCol", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("##LayoutActionsCol", ImGuiTableColumnFlags_WidthFixed);

				for (std::size_t i = 0; i < customLayouts.size(); ++i)
				{
					const auto& layout = customLayouts[i];
					ImGui::TableNextRow();
					ImGui::PushID(static_cast<int>(i));

					ImGui::TableSetColumnIndex(0);
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted(layout.Name.c_str());

					ImGui::TableSetColumnIndex(1);
					if (ImGui::SmallButton(LOCAL_LABEL("EditorCommon.Apply").c_str()))
					{
						gui.RequestCustomLayout(layout.Name, true);
						ImGui::CloseCurrentPopup();
					}
					ImGui::SameLine();
					if (ImGui::SmallButton(LOCAL_LABEL("ToolBar.LayoutOverwrite").c_str()))
					{
						gui.SaveCurrentLayoutAs(layout.Name, true);
					}
					ImGui::SameLine();
					if (ImGui::SmallButton(LOCAL_LABEL("EditorCommon.Delete").c_str()))
					{
						gui.DeleteCustomLayout(layout.Name, true);
					}

					ImGui::PopID();
				}

				ImGui::EndTable();
			}
		}
		ImGui::EndChild();

		if (EditorUI::DialogButtonBar("ManageLayoutsCloseActions", closeActions, IM_ARRAYSIZE(closeActions)) == 0)
			ImGui::CloseCurrentPopup();

		ImGui::EndPopup();
	}
}

#pragma endregion

#pragma region HelpMenu
void ToolBar::ApplyPendingLanguageChange()
{
	if (!m_PendingLanguage) return;
	const auto language = *m_PendingLanguage;
	m_PendingLanguage.reset();
	if (language == LocalizationManager::Get().GetCurrentLanguage()) return;
	const auto result = EditorSettingsService::Get().SetEditorLanguage(language);
	ImGuiManager::Get().NotifySettingsChange(result);
}

void ToolBar::DrawHelpMenu()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Help").c_str()))
	{
		if (ImGui::BeginMenu(LOCAL_LABEL("Settings.Language").c_str()))
		{
			const auto current = LocalizationManager::Get().GetCurrentLanguage();

			if (ImGui::MenuItem(LOCAL_LABEL("Settings.LanguageEnglish").c_str(), nullptr, current == ELocalizationLanguage::English))
			{
				if (current != ELocalizationLanguage::English)
					m_PendingLanguage = ELocalizationLanguage::English;
			}

			if (ImGui::MenuItem(LOCAL_LABEL("Settings.LanguageKorean").c_str(), nullptr, current == ELocalizationLanguage::Korean))
			{
				if (current != ELocalizationLanguage::Korean)
					m_PendingLanguage = ELocalizationLanguage::Korean;
			}

			ImGui::EndMenu();
		}

		ImGui::Separator();
		if (ImGui::MenuItem(LOCAL_LABEL("Help.TriggerCrashTest").c_str()))
		{
			Engine::CrashHandler::TriggerCrashForTesting();
		}

		ImGui::Separator();
		if (ImGui::MenuItem(LOCAL_LABEL("Help.About").c_str()))
		{
			LoadThirdPartyNotices();
			m_ShowAboutModal = true;
		}

		ImGui::EndMenu();
	}
}

void ToolBar::LoadThirdPartyNotices()
{
	if (m_ThirdPartyNoticesLoaded) return;
	m_ThirdPartyNoticesLoaded = true;
	m_ThirdPartyNoticesText.clear();

	const std::filesystem::path exeDir = Engine::PlatformPath::GetExecutableDirectory();
	const std::filesystem::path roots[] = {
		Engine::PlatformPath::GetEngineRoot(),
		Engine::PlatformPath::GetProjectRoot(),
		exeDir,
		exeDir.has_parent_path() ? exeDir.parent_path() : std::filesystem::path{}
	};

	const auto readFirstAvailable = [&](std::initializer_list<const char*> fileNames) -> std::string
	{
		std::error_code ec;
		for (const auto& root : roots)
		{
			if (root.empty()) continue;
			for (const char* name : fileNames)
			{
				const std::filesystem::path candidate = root / name;
				if (!std::filesystem::is_regular_file(candidate, ec) || ec) continue;
				std::ifstream file(candidate, std::ios::in | std::ios::binary);
				if (!file.is_open()) continue;
				std::ostringstream buffer;
				buffer << file.rdbuf();
				std::string content = buffer.str();
				if (!content.empty()) return content;
			}
		}
		return {};
	};

	const std::string projectLicense = readFirstAvailable({ "LICENSE", "LICENSE.txt" });
	const std::string thirdPartyNotices = readFirstAvailable({ "THIRD_PARTY_NOTICES.txt" });

	if (!projectLicense.empty() && !thirdPartyNotices.empty())
	{
		m_ThirdPartyNoticesText = projectLicense;
		if (m_ThirdPartyNoticesText.back() != '\n') m_ThirdPartyNoticesText.push_back('\n');
		m_ThirdPartyNoticesText += "\n";
		m_ThirdPartyNoticesText += thirdPartyNotices;
	}
	else if (!thirdPartyNotices.empty())
	{
		m_ThirdPartyNoticesText = thirdPartyNotices;
	}
	else
	{
		m_ThirdPartyNoticesText = projectLicense;
	}
}

void ToolBar::DrawAboutModal()
{
	const std::string title = LOCAL("Help.AboutTitle") + "###AboutBamEngineModal";
	if (m_ShowAboutModal)
	{
		ImGui::OpenPopup(title.c_str());
		m_ShowAboutModal = false;
	}

	const float fontSize = ImGui::GetFontSize();
	ImGui::SetNextWindowSize(ImVec2(std::max(560.0f, fontSize * 36.0f), std::max(420.0f, fontSize * 26.0f)), ImGuiCond_Appearing);
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

	if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings))
	{
		ImGui::TextUnformatted(ICON_FA_CUBES " BamEngine");
		ImGui::TextDisabled("%s", LOCAL_CSTR("Help.AboutSummary"));
		ImGui::Separator();

		ImGui::AlignTextToFramePadding();
		const char* headerLabel = LOCAL_CSTR("Help.AboutThirdPartyHeader");
		ImGui::TextUnformatted(headerLabel);
		if (!m_ThirdPartyNoticesText.empty())
		{
			const char* copyLabel = LOCAL_CSTR("Help.AboutCopyNotices");
			const float buttonWidth = ImGui::CalcTextSize(copyLabel).x + ImGui::GetStyle().FramePadding.x * 2.0f;
			const float headerWidth = ImGui::CalcTextSize(headerLabel).x;
			const float availWidth = ImGui::GetContentRegionAvail().x;
			const float spacing = ImGui::GetStyle().ItemSpacing.x;
			if (headerWidth + spacing + buttonWidth <= availWidth)
			{
				ImGui::SameLine(ImGui::GetCursorPosX() + availWidth - buttonWidth);
			}
			if (ImGui::Button(LOCAL_LABEL("Help.AboutCopyNotices").c_str()))
			{
				ImGui::SetClipboardText(m_ThirdPartyNoticesText.c_str());
				NotificationManager::Get().AddNotification(
					LOCAL("Help.AboutTitle"), LOCAL("Help.AboutNoticesCopied"), ELogLevel::Info);
			}
		}

		const EditorUI::DialogAction actions[] = { { "Help.AboutClose" } };
		const float footerReserve = EditorUI::GetDialogButtonBarHeight(actions, IM_ARRAYSIZE(actions)) + ImGui::GetStyle().ItemSpacing.y * 2.0f;
		const float scrollHeight = std::max(140.0f, ImGui::GetContentRegionAvail().y - footerReserve);

		if (ImGui::BeginChild("##ThirdPartyNoticesScroll", ImVec2(0.0f, scrollHeight), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
		{
			if (m_ThirdPartyNoticesText.empty())
			{
				ImGui::TextDisabled("%s", LOCAL_CSTR("Help.AboutNoticesMissing"));
			}
			else
			{
				ImFont* monoFont = ImGuiManager::Get().GetMonospaceFont();
				if (monoFont) ImGui::PushFont(monoFont);
				ImGui::TextUnformatted(m_ThirdPartyNoticesText.c_str());
				if (monoFont) ImGui::PopFont();
			}
		}
		ImGui::EndChild();

		const EditorUI::DialogButtonBarOptions options{ 0 };
		if (EditorUI::DialogButtonBar("AboutBamEngineActions", actions, IM_ARRAYSIZE(actions), options) == 0)
		{
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
}

#pragma endregion

#pragma region Play Controls
float ToolBar::GetPlayBarHeight() const
{
	const auto size = EditorUI::GetIconButtonSize(ICON_FA_PLAY);
	const auto grid = EditorUI::MeasureIconGrid(size, 4, ImGui::GetMainViewport()->WorkSize.x - 16.0f);
	return std::ceil(grid.y + 8.0f);
}
void ToolBar::DrawPlayControls()
{
	PIEManager& pie = PIEManager::Get();
	EPlayState state = pie.GetState();

	const auto buttonSize = EditorUI::GetIconButtonSize(ICON_FA_PLAY);

	if (state == EPlayState::Pause)
	{
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		ImVec2 windowPos = ImGui::GetWindowPos();
		ImVec2 windowSize = ImGui::GetWindowSize();
		ImU32 pauseColor = ImGui::GetColorU32(ImVec4(1.0f, 0.8f, 0.2f, 0.3f));
		drawList->AddRectFilled(windowPos, ImVec2(windowPos.x + windowSize.x, windowPos.y + windowSize.y), pauseColor);
	}

	const auto grid = EditorUI::MeasureIconGrid(buttonSize, 4, ImGui::GetContentRegionAvail().x);
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (ImGui::GetContentRegionAvail().x - grid.x) * 0.5f));
	EditorUI::ToolbarLayout toolbar;
	EditorUI::IconButtonOptions options;
	options.Size = buttonSize;
	options.Enabled = state == EPlayState::Edit;
	options.ShortcutHint = ShortcutManager::Get().GetShortcutHint("PIE.Play");
	if (toolbar.Icon("PlayBtn", ICON_FA_PLAY, "ToolBar.PlayTooltip", options)) pie.StartPlay();
	options.Enabled = state != EPlayState::Edit;
	options.ShortcutHint = ShortcutManager::Get().GetShortcutHint("PIE.PauseResume");
	if (toolbar.Icon("PauseResumeBtn", state == EPlayState::Pause ? ICON_FA_PLAY : ICON_FA_PAUSE,
		state == EPlayState::Pause ? "ToolBar.ResumeTooltip" : "ToolBar.PauseTooltip", options))
	{
		if (state == EPlayState::Pause) pie.Resume();
		else pie.Pause();
	}
	options.Enabled = state == EPlayState::Pause;
	options.ShortcutHint = nullptr;
	if (toolbar.Icon("StepBtn", ICON_FA_FORWARD_STEP, "ToolBar.StepTooltip", options)) pie.RequestSingleStep();
	options.Enabled = state != EPlayState::Edit;
	options.ShortcutHint = ShortcutManager::Get().GetShortcutHint("PIE.Stop");
	if (toolbar.Icon("StopBtn", ICON_FA_STOP, "ToolBar.StopTooltip", options)) pie.Stop();
}
#pragma endregion

#pragma region Footer
float ToolBar::GetFooterBarHeight() const
{
	return ImGui::GetFontSize() + 6.0f;
}
void ToolBar::DrawFooterControls()
{
	auto& buildManager = HotReloadManager::Get().GetModuleBuilder();
	auto& moduleReloader = HotReloadManager::Get().GetModuleReloader();
	auto& shaderReloader = HotReloadManager::Get().GetShaderReloader();
	const float padX = ImGui::GetStyle().WindowPadding.x;
	const float padY = ImGui::GetStyle().WindowPadding.y;
	// ── 1. 우측 컨트롤 (알림 벨 + 컴파일/핫리로드 6개) 크기 및 시작 X 좌표 먼저 계산 ──
	const float btnHeight = ImGui::GetFontSize() + 2.0f;
	const float btnWidth = btnHeight * 1.25f;
	const ImVec2 btnSize(btnWidth, btnHeight);
	const float pairGap = 3.0f;
	const float groupGap = 10.0f;
	const float totalWidth = btnWidth * 6.0f + pairGap * 2.0f + groupGap * 3.0f;
	const float startX = std::max(padX, ImGui::GetWindowWidth() - totalWidth - padX);
	// ── 2. 좌측: 백그라운드 비동기 작업 진행률 표시 (텍스트 영역을 startX 앞까지 엄격히 제한) ──
	AssetWorkerHost::ActiveImportStatus workerStatus;
	const bool hasWorkerImport = AssetWorkerHost::IsCreated() &&
		AssetWorkerHost::Get().GetActiveImportStatus(workerStatus);
	const size_t activeTasks = AssetManager::IsCreated() ? AssetManager::Get().GetActiveTaskCount() : 0;
	const bool isBakingNavMesh = SceneViewportPanel::IsNavMeshBakeInProgress();

	if (hasWorkerImport || activeTasks > 0 || isBakingNavMesh)
	{
		ImGui::SetCursorPos(ImVec2(padX, padY));
		const float maxTextWidth = std::max(10.0f, startX - padX - 8.0f);
		const ImVec2 clipMin = ImGui::GetCursorScreenPos();
		const ImVec2 clipMax(clipMin.x + maxTextWidth, clipMin.y + ImGui::GetFrameHeight());
		ImGui::PushClipRect(clipMin, clipMax, true);

		if (hasWorkerImport)
		{
			EditorUI::IconButtonOptions cancelOptions;
			cancelOptions.Compact = true;
			cancelOptions.NoWrap = true;
			cancelOptions.Size = ImVec2(btnHeight, btnHeight);
			constexpr float gap = 6.0f;
			const float detailsWidth = maxTextWidth - cancelOptions.Size.x - gap;
			if (maxTextWidth >= cancelOptions.Size.x &&
				EditorUI::IconButton("CancelWorkerImport", ICON_FA_XMARK, "EditorCommon.Cancel", cancelOptions))
			{
				AssetWorkerHost::Get().CancelActiveImport(workerStatus.RequestId);
			}

			if (detailsWidth >= ImGui::GetFontSize() * 3.0f)
			{
				ImGui::SetCursorScreenPos(ImVec2(clipMin.x + cancelOptions.Size.x + gap, clipMin.y));
				const float barWidth = std::min(80.0f, detailsWidth);
				ImGui::ProgressBar(workerStatus.Progress, ImVec2(barWidth, btnHeight), "");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s\n%s", workerStatus.AssetName.c_str(), LOCAL_CSTR(workerStatus.StepKey));

				if (detailsWidth > barWidth + gap)
				{
					ImGui::SameLine(0.0f, gap);
					const float labelMaxW = std::max(1.0f, detailsWidth - barWidth - gap);
					const std::string label = ICON_FA_ARROW_ROTATE_RIGHT " " + workerStatus.AssetName;
					const std::string display = EditorUI::EllipsizeText(label.c_str(), labelMaxW);
					ImGui::TextColored(ImVec4(0.3f, 0.8f, 1.0f, 1.0f), "%s", display.c_str());
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s\n%s", workerStatus.AssetName.c_str(), LOCAL_CSTR(workerStatus.StepKey));
				}
			}
		}
		else if (activeTasks > 0)
		{
			const std::string text = ICON_FA_ARROW_ROTATE_RIGHT " " + LOCAL_FMT("ContentBrowser.Importing", (int)activeTasks);
			const std::string display = EditorUI::EllipsizeText(text.c_str(), maxTextWidth);
			ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "%s", display.c_str());
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("%s", text.c_str());
			}
		}

		if (isBakingNavMesh)
		{
			if (hasWorkerImport || activeTasks > 0)
				ImGui::SameLine(0.0f, 10.0f);
			const float navMaxW = std::max(1.0f, clipMax.x - ImGui::GetCursorScreenPos().x);
			const std::string navMeshText = std::string(ICON_FA_SPINNER " ") + LOCAL("Viewport.NavMeshBakingStatus");
			const std::string display = EditorUI::EllipsizeText(navMeshText.c_str(), navMaxW);
			ImGui::TextColored(ImVec4(0.3f, 0.8f, 1.0f, 1.0f), "%s", display.c_str());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", navMeshText.c_str());
		}

		ImGui::PopClipRect();
	}
	// ── 3. 우측 컨트롤 렌더링: Y 좌표를 padY로 강제 고정하여 세로 클리핑 완벽 차단! ──
	ImGui::SetCursorPos(ImVec2(startX, padY));
	// 0. 지나간 알림 히스토리 토글 벨 버튼 (이하 기존 코드 동일)
	auto& notifMgr = NotificationManager::Get();
	const bool historyOpen = notifMgr.IsHistoryPopupOpen();
	const size_t notifCount = notifMgr.GetHistoryCount();
	if (historyOpen)
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.5f, 0.85f, 1.0f));
	else if (notifCount > 0)
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.25f, 0.28f, 0.9f));
	else
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.18f, 0.20f, 0.85f));
	EditorUI::IconButtonOptions footerBtnOptions;
	footerBtnOptions.Compact = true;
	footerBtnOptions.NoWrap = true;
	footerBtnOptions.Size = btnSize;

	if (EditorUI::IconButton("NotificationHistoryBtn", ICON_FA_BELL, nullptr, footerBtnOptions))
	{
		notifMgr.ToggleHistoryPopup();
	}
	ImGui::PopStyleColor();
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip("%s (%d)", LOCAL_CSTR("Notification.HistoryTooltip"), static_cast<int>(notifCount));
	}
	ImGui::SameLine(0.0f, groupGap);

	auto drawToggleIconBtn = [&](const char* id, const char* icon, bool& state) -> bool
		{
			if (state)
			{
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.48f, 0.82f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.59f, 0.98f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.06f, 0.53f, 0.98f, 1.0f));
			}
			else
			{
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.16f, 0.18f, 0.20f, 0.85f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.28f, 0.33f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.20f, 0.24f, 0.29f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
			}

			const bool clicked = EditorUI::IconButton(id, icon, nullptr, footerBtnOptions);
			ImGui::PopStyleColor(state ? 3 : 4);
			if (clicked) state = !state;
			return clicked;
		};

	// 1. C++ GameModule Compile
	const bool compiling = buildManager.IsCompiling();
	EditorUI::IconButtonOptions compileBtnOptions = footerBtnOptions;
	compileBtnOptions.Enabled = !compiling;
	if (EditorUI::IconButton("CompileModuleBtn", compiling ? ICON_FA_SPINNER : ICON_FA_HAMMER, nullptr, compileBtnOptions))
		buildManager.RequestBuild();
	if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
	{
		DrawActionTooltip(compiling ? "ToolBar.ModuleCompiling" : "ToolBar.ModuleCompile", "Build.CompileModule", LOCAL("ToolBar.ModuleCompileTooltip"));
	}

	ImGui::SameLine(0.0f, pairGap);

	// 2. Auto-Compile Toggle
	bool autoCompile = buildManager.IsAutoCompileEnabled();
	if (drawToggleIconBtn("AutoCompileBtn", ICON_FA_BOLT, autoCompile))
		buildManager.SetAutoCompileEnabled(autoCompile);
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip("%s: %s\n%s", LOCAL_CSTR("ToolBar.AutoCompile"), LOCAL_CSTR(autoCompile ? "EditorCommon.On" : "EditorCommon.Off"), LOCAL_CSTR("ToolBar.AutoCompileTooltip"));
	}

	ImGui::SameLine(0.0f, groupGap);

	// 3. Hot Reload Module
	if (EditorUI::IconButton("HotReloadBtn", ICON_FA_ARROWS_ROTATE, nullptr, footerBtnOptions))
		moduleReloader.RequestReload();
	if (ImGui::IsItemHovered())
	{
		DrawActionTooltip("ToolBar.ModuleReload", "Build.ReloadModule",
			LOCAL_FMT("ToolBar.ReloadModuleTooltip", moduleReloader.GetReloadIndex()));
	}

	ImGui::SameLine(0.0f, pairGap);

	// 4. Auto-Reload Toggle
	bool autoReload = moduleReloader.IsAutoReloadEnabled();
	if (drawToggleIconBtn("AutoReloadBtn", ICON_FA_LINK, autoReload))
		moduleReloader.SetAutoReload(autoReload);
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip("%s: %s\n%s", LOCAL_CSTR("ToolBar.AutoReload"), LOCAL_CSTR(autoReload ? "EditorCommon.On" : "EditorCommon.Off"), LOCAL_CSTR("ToolBar.AutoReloadTooltip"));
	}

	ImGui::SameLine(0.0f, groupGap);

	// 5. Shader Reload
	if (EditorUI::IconButton("ShaderReloadBtn", ICON_FA_FIRE, nullptr, footerBtnOptions))
		shaderReloader.RequestRecompileAll();
	if (ImGui::IsItemHovered())
	{
		DrawActionTooltip("ToolBar.ShaderReload", "Build.ReloadShaders", LOCAL("ToolBar.ShaderReloadTooltip"));
	}
}

#pragma endregion

#pragma region Window Controls
void ToolBar::DrawWindowControls(SDL_Window* window)
{
	if (!window) return;

	const float right = GetMainMenuRightEdge();
	const float available = right - ImGui::GetCursorScreenPos().x;
	const float closeMinimum = std::ceil(EditorUI::GetIconButtonSize(ICON_FA_XMARK, true).x);
	if (available < closeMinimum) return;

	const float buttonWidth = GetWindowControlWidth();
	const float closeWidth = std::min(available, buttonWidth);
	const float closeX = right - closeWidth;
	const float moreWidth = std::ceil(ImGui::CalcTextSize(ICON_FA_WINDOW_MAXIMIZE).x + ImGui::GetStyle().ItemSpacing.x * 2.0f);
	const bool showAll = available >= buttonWidth * 3.0f;
	const bool showMore = !showAll && available >= closeWidth + moreWidth;
	const float controlsX = showAll ? right - buttonWidth * 3.0f : closeX - (showMore ? moreWidth : 0.0f);
	m_MainMenuBarLayout.WindowButtonsBeginX = controlsX - ImGui::GetMainViewport()->Pos.x;
	const auto setButtonX = [](float x)
	{
		const auto cursor = ImGui::GetCursorScreenPos();
		ImGui::SetCursorScreenPos(ImVec2(x, cursor.y));
	};

	ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.0f);

	const bool maximized = (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;
	const char* maximizeKey = maximized ? "ToolBar.WindowRestore" : "ToolBar.WindowMaximize";
	const auto toggleMaximize = [&]
	{
		if (maximized) SDL_RestoreWindow(window);
		else SDL_MaximizeWindow(window);
	};

	EditorUI::IconButtonOptions options;
	options.Compact = true;
	options.Size = ImVec2(buttonWidth, ImGui::GetFrameHeight());
	if (showAll)
	{
		setButtonX(controlsX);
		if (EditorUI::IconButton("WindowMinimize", ICON_FA_MINUS, "ToolBar.WindowMinimize", options))
			SDL_MinimizeWindow(window);
		setButtonX(closeX - buttonWidth);
		const char* icon = maximized ? ICON_FA_WINDOW_RESTORE : ICON_FA_WINDOW_MAXIMIZE;
		if (EditorUI::IconButton("WindowMaximize", icon, maximizeKey, options)) toggleMaximize();
	}
	else if (showMore)
	{
		setButtonX(controlsX);
		if (ImGui::BeginMenu(ICON_FA_WINDOW_MAXIMIZE "###WindowActions"))
		{
			if (ImGui::MenuItem(LOCAL_LABEL("ToolBar.WindowMinimize").c_str())) SDL_MinimizeWindow(window);
			if (ImGui::MenuItem(LOCAL_LABEL(maximizeKey).c_str())) toggleMaximize();
			ImGui::EndMenu();
		}
	}

	setButtonX(closeX);
	options.Size.x = closeWidth;
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.9f, 0.1f, 0.1f, 1.0f));
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.8f, 0.0f, 0.0f, 1.0f));
	if (EditorUI::IconButton("WindowClose", ICON_FA_XMARK, "EditorCommon.Close", options))
	{
		SDL_Event quitEvent{};
		quitEvent.type = SDL_EVENT_QUIT;
		SDL_PushEvent(&quitEvent);
	}
	ImGui::PopStyleColor(3);
	ImGui::PopStyleVar();
}
#pragma endregion
