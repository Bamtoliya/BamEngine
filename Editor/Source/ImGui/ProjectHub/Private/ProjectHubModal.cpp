#include "ProjectHubModal.h"
#include "EditorUI.h"
#include "FileDialogs.h"
#include "EditorSettingsService.h"
#include "GameTemplateService.h"
#include "ProjectSessionManager.h"
#include "PrefabModeManager.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "PlatformPath.h"
#include "ProjectDescriptor.h"
#include "Application.h"
#include "ImGuiManager.h"
#include <algorithm>
#include <cstring>

namespace
{
	constexpr const char* kProjectHubPopupId = "ProjectHubModalPopup";

	void CopyUtf8ToBuffer(const std::string& text, char* buffer, size_t bufferSize)
	{
		if (!buffer || bufferSize == 0)
			return;
		const size_t copyLen = std::min(text.size(), bufferSize - 1);
		std::memcpy(buffer, text.data(), copyLen);
		buffer[copyLen] = '\0';
	}

	std::string TrimCopy(std::string_view input)
	{
		size_t first = 0;
		while (first < input.size() && (input[first] == ' ' || input[first] == '\t' || input[first] == '\r' || input[first] == '\n'))
			++first;
		size_t last = input.size();
		while (last > first && (input[last - 1] == ' ' || input[last - 1] == '\t' || input[last - 1] == '\r' || input[last - 1] == '\n'))
			--last;
		return std::string(input.substr(first, last - first));
	}
}

void ProjectHubModal::Open()
{
	m_OpenRequested = true;
	m_IsOpen = true;
	m_ErrorMessage.clear();

	if (EditorSettingsService::IsCreated())
		EditorSettingsService::Get().LoadRecentProjects();

	RefreshRecentProjectStatus();

	if (m_TargetFolderBuffer[0] == '\0')
	{
		const auto defaultRoot = Engine::PlatformPath::GetProjectRoot().parent_path();
		if (!defaultRoot.empty())
			CopyUtf8ToBuffer(Engine::Unicode::WideToUtf8(defaultRoot.wstring()), m_TargetFolderBuffer, sizeof(m_TargetFolderBuffer));
	}
}

void ProjectHubModal::OpenAsStartup()
{
	m_StartupPending = true;
	Open();
}

void ProjectHubModal::Dismiss()
{
	const bool startup = m_StartupPending;
	Close();
	if (startup)
	{
		m_StartupPending = false;
		Application::Get().RestoreLastEditedScene();
	}
}

void ProjectHubModal::Close()
{
	m_OpenRequested = false;
	m_IsOpen = false;
	m_SelectRecentTab = false;
	m_ErrorMessage.clear();
}

void ProjectHubModal::Draw()
{
	const std::string modalTitle = LOCAL("ProjectHub.Title") + "###" + kProjectHubPopupId;
	if (m_OpenRequested)
	{
		ImGui::OpenPopup(modalTitle.c_str());
		m_OpenRequested = false;
	}

	if (!m_IsOpen && !ImGui::IsPopupOpen(modalTitle.c_str()))
		return;

	const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	const ImVec2 workSize = ImGui::GetMainViewport()->WorkSize;
	ImGui::SetNextWindowSize(ImVec2(std::clamp(workSize.x * 0.62f, 900.0f, 1280.0f), std::clamp(workSize.y * 0.72f, 560.0f, 820.0f)), ImGuiCond_Appearing);

	bool open = m_IsOpen;
	ImVec4 modalBg = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
	modalBg.w = 1.0f;
	ImGui::PushStyleColor(ImGuiCol_PopupBg, modalBg);
	if (!ImGui::BeginPopupModal(modalTitle.c_str(), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		ImGui::PopStyleColor();
		if (!open)
			Dismiss();
		return;
	}

	if (!open)
	{
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		ImGui::PopStyleColor();
		Dismiss();
		return;
	}

	const EditorUI::DialogAction recentActions[] = { { "ProjectHub.Cancel", true, false } };
	const EditorUI::DialogAction createActions[] = {
		{ "ProjectHub.Cancel", true, false },
		{ "ProjectHub.CreateAndOpen", true, false }
	};
	const int actionCount = (m_ActiveTab == 1) ? 2 : 1;
	const EditorUI::DialogAction* actions = (m_ActiveTab == 1) ? createActions : recentActions;

	// 본문은 고정 높이 자식 영역에 두어 모달 자체는 스크롤되지 않고, 푸터(오류·취소/확인)는 항상 같은 패널 안에 남는다.
	const ImGuiStyle& style = ImGui::GetStyle();
	const float errorReserve = m_ErrorMessage.empty() ? 0.0f : ImGui::GetTextLineHeightWithSpacing();
	const float footerReserve = EditorUI::GetDialogButtonBarHeight(actions, actionCount) + style.ItemSpacing.y * 3.0f + errorReserve;
	if (ImGui::BeginChild("ProjectHubBody", ImVec2(0.0f, -footerReserve), ImGuiChildFlags_None,
		ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		if (ImGui::BeginTabBar("ProjectHubTabs"))
		{
			const auto recentFlags = m_SelectRecentTab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
			m_SelectRecentTab = false;
			if (ImGui::BeginTabItem(LOCAL_LABEL("ProjectHub.RecentProjects").c_str(), nullptr, recentFlags))
			{
				m_ActiveTab = 0;
				DrawRecentProjectsSection();
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem(LOCAL_LABEL("ProjectHub.CreateNewProject").c_str()))
			{
				m_ActiveTab = 1;
				DrawCreateProjectSection();
				ImGui::EndTabItem();
			}

			ImGui::EndTabBar();
		}
	}
	ImGui::EndChild();

	if (!m_ErrorMessage.empty())
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.35f, 0.35f, 1.0f));
		ImGui::TextWrapped("%s", m_ErrorMessage.c_str());
		ImGui::PopStyleColor();
	}

	ImGui::Separator();
	const int clicked = EditorUI::DialogButtonBar("ProjectHubFooter", actions, actionCount);
	if (clicked == 0)
	{
		ImGui::CloseCurrentPopup();
		Dismiss();
	}
	else if (clicked == 1 && m_ActiveTab == 1)
	{
		TryCreateProject();
	}

	ImGui::EndPopup();
	ImGui::PopStyleColor();
}

void ProjectHubModal::RefreshRecentProjectStatus()
{
	m_RecentProjectExists.clear();
	m_MissingProjectCount = 0;

	if (!EditorSettingsService::IsCreated())
		return;

	const auto& recentProjects = EditorSettingsService::Get().GetRecentProjects();
	m_RecentProjectExists.reserve(recentProjects.size());
	for (const auto& entry : recentProjects)
	{
		const std::filesystem::path entryTarget = !entry.ProjectFilePath.empty()
			? std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectFilePath))
			: std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectRoot));
		std::error_code ec;
		const bool exists = std::filesystem::exists(entryTarget, ec);
		m_RecentProjectExists.push_back(exists);
		if (!exists)
			++m_MissingProjectCount;
	}
}

void ProjectHubModal::DrawRecentProjectsSection()
{
	const EditorUI::TextButtonOptions wrapOptions{ .SameLine = true };
	if (EditorUI::TextButton("ProjectHub.OpenProject", "ProjectHub.OpenProject"))
	{
		std::wstring selectedFile;
		const std::vector<FileDialogFilter> filters = { { L"BamEngine Project (*.bamproject)", L"*.bamproject" } };
		if (FileDialogs::OpenFileDialog(selectedFile, filters, L"", "ProjectHub.OpenProject") && !selectedFile.empty())
			TrySwitchProject(std::filesystem::path(selectedFile));
	}
	if (EditorUI::TextButton("ProjectHub.OpenFolder", "ProjectHub.OpenFolder", wrapOptions))
	{
		std::wstring selectedFolder;
		if (FileDialogs::OpenFolderDialog(selectedFolder, L"", "ProjectHub.OpenFolder") && !selectedFolder.empty())
			TrySwitchProject(std::filesystem::path(selectedFolder));
	}

	const std::vector<RecentProjectEntry> emptyEntries;
	const auto& recentProjects = EditorSettingsService::IsCreated() ? EditorSettingsService::Get().GetRecentProjects() : emptyEntries;
	if (m_RecentProjectExists.size() != recentProjects.size())
		RefreshRecentProjectStatus();

	const auto activeRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectRoot());

	if (m_MissingProjectCount > 0 && EditorSettingsService::IsCreated())
	{
		if (EditorUI::TextButton("ProjectHub.CleanMissing", "ProjectHub.CleanMissing", wrapOptions))
		{
			std::vector<std::filesystem::path> missingTargets;
			missingTargets.reserve(m_MissingProjectCount);
			for (size_t i = 0; i < recentProjects.size() && i < m_RecentProjectExists.size(); ++i)
			{
				if (!m_RecentProjectExists[i])
				{
					const auto& entry = recentProjects[i];
					missingTargets.push_back(!entry.ProjectFilePath.empty()
						? std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectFilePath))
						: std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectRoot)));
				}
			}
			for (const auto& target : missingTargets)
				EditorSettingsService::Get().RemoveRecentProject(target);
			RefreshRecentProjectStatus();
		}
	}

	ImGui::Spacing();
	ImGui::BeginChild("RecentProjectsList", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);

	const auto& currentRecentProjects = EditorSettingsService::IsCreated() ? EditorSettingsService::Get().GetRecentProjects() : emptyEntries;
	std::filesystem::path pendingRemoveTarget;

	if (currentRecentProjects.empty())
	{
		EditorUI::EmptyState("ProjectHub.NoRecentProjects");
	}
	else
	{
		for (size_t i = 0; i < currentRecentProjects.size(); ++i)
		{
			const auto& entry = currentRecentProjects[i];
			const std::filesystem::path entryTarget = !entry.ProjectFilePath.empty()
				? std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectFilePath))
				: std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectRoot));
			const auto entryRoot = Engine::PlatformPath::Normalize(
				!entry.ProjectRoot.empty() ? std::filesystem::path(Engine::Unicode::Utf8ToWide(entry.ProjectRoot)) : entryTarget.parent_path());
			const bool isActive = !activeRoot.empty() && Engine::PlatformPath::IsSamePath(activeRoot, entryRoot);
			const bool exists = (i < m_RecentProjectExists.size()) ? m_RecentProjectExists[i] : false;

			ImGui::PushID(static_cast<int>(i));
			const ImGuiStyle& style = ImGui::GetStyle();
			EditorUI::TextButtonOptions openBtnOpt;
			openBtnOpt.Enabled = !(isActive || !exists);
			const float openButtonWidth = EditorUI::GetTextButtonSize(LOCAL_CSTR("ProjectHub.Open"), openBtnOpt).x;
			EditorUI::TextButtonOptions removeBtnOpt;
			removeBtnOpt.Style = EditorUI::EButtonStyle::Danger;
			const float removeButtonWidth = !exists ? EditorUI::GetTextButtonSize(LOCAL_CSTR("ProjectHub.RemoveFromList"), removeBtnOpt).x : 0.0f;
			const float totalButtonsWidth = openButtonWidth + (!exists ? (removeButtonWidth + style.ItemSpacing.x) : 0.0f);
			const float availableWidth = ImGui::GetContentRegionAvail().x;
			const float textMaxW = EditorUI::GetLeadingItemWidth(totalButtonsWidth + style.ItemSpacing.x);

			ImGui::BeginGroup();
			float tagsWidth = 0.0f;
			const std::string activeTag = isActive ? ("[" + LOCAL("ProjectHub.ActiveProject") + "]") : std::string();
			const std::string missingTag = !exists ? ("[" + LOCAL("ProjectHub.MissingProject") + "]") : std::string();
			if (isActive) tagsWidth += ImGui::CalcTextSize(activeTag.c_str()).x + style.ItemSpacing.x;
			if (!exists) tagsWidth += ImGui::CalcTextSize(missingTag.c_str()).x + style.ItemSpacing.x;
			EditorUI::TextEllipsis(entry.ProjectName.empty() ? entry.ProjectRoot.c_str() : entry.ProjectName.c_str(),
				std::max(1.0f, textMaxW - tagsWidth));
			if (isActive)
			{
				ImGui::SameLine();
				ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "%s", activeTag.c_str());
			}
			if (!exists)
			{
				ImGui::SameLine();
				ImGui::TextColored(ImVec4(0.95f, 0.40f, 0.35f, 1.0f), "%s", missingTag.c_str());
			}
			EditorUI::TextEllipsisDisabled(!entry.ProjectFilePath.empty() ? entry.ProjectFilePath.c_str() : entry.ProjectRoot.c_str(), textMaxW);
			ImGui::EndGroup();

			if (textMaxW < availableWidth)
				ImGui::SameLine(ImGui::GetCursorPosX() + availableWidth - totalButtonsWidth);
			if (!exists)
			{
				if (EditorUI::TextButton("RemoveProject", "ProjectHub.RemoveFromList", removeBtnOpt))
					pendingRemoveTarget = entryTarget;
				openBtnOpt.SameLine = true;
			}

			if (EditorUI::TextButton("OpenProject", "ProjectHub.Open", openBtnOpt))
				TrySwitchProject(entryTarget);

			ImGui::Separator();
			ImGui::PopID();
		}
	}

	if (!pendingRemoveTarget.empty() && EditorSettingsService::IsCreated())
	{
		EditorSettingsService::Get().RemoveRecentProject(pendingRemoveTarget);
		RefreshRecentProjectStatus();
	}

	ImGui::EndChild();
}

void ProjectHubModal::DrawCreateProjectSection()
{
	if (EditorUI::BeginPropertyTable("ProjectHubCreateTable"))
	{
		EditorUI::PropertyRow("ProjectHub.ProjectName");
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::InputText("##ProjectNameInput", m_ProjectNameBuffer, sizeof(m_ProjectNameBuffer));

		EditorUI::PropertyRow("ProjectHub.TargetFolder");
		const EditorUI::TextButtonOptions browseOptions{ .SameLine = true };
		const float browseWidth = EditorUI::GetTextButtonSize(LOCAL_CSTR("ProjectHub.Browse"), browseOptions).x;
		ImGui::SetNextItemWidth(EditorUI::GetLeadingItemWidth(browseWidth + ImGui::GetStyle().ItemSpacing.x));
		ImGui::InputText("##TargetFolderInput", m_TargetFolderBuffer, sizeof(m_TargetFolderBuffer));
		if (EditorUI::TextButton("ProjectHub.Browse", "ProjectHub.Browse", browseOptions))
		{
			std::wstring selectedFolder;
			const std::wstring initialDir = Engine::Unicode::Utf8ToWide(m_TargetFolderBuffer);
			if (FileDialogs::OpenFolderDialog(selectedFolder, initialDir, "ProjectHub.TargetFolder") && !selectedFolder.empty())
				CopyUtf8ToBuffer(Engine::Unicode::WideToUtf8(selectedFolder), m_TargetFolderBuffer, sizeof(m_TargetFolderBuffer));
		}

		EditorUI::PropertyRow("ProjectHub.Template");
		const auto templates = GameTemplateService::GetBuiltinTemplates();
		if (templates.empty())
		{
			EditorUI::TextWrappedDisabled("-");
		}
		else
		{
			m_SelectedTemplateIndex = std::clamp(m_SelectedTemplateIndex, 0, static_cast<int>(templates.size()) - 1);
			std::vector<std::string> labelStorage;
			std::vector<const char*> labelPtrs;
			labelStorage.reserve(templates.size());
			labelPtrs.reserve(templates.size());
			for (const auto& tpl : templates)
			{
				labelStorage.push_back(LOCAL(tpl.TitleKey));
				labelPtrs.push_back(labelStorage.back().c_str());
			}
			ImGui::SetNextItemWidth(-FLT_MIN);
			ImGui::Combo("##ProjectTemplateCombo", &m_SelectedTemplateIndex, labelPtrs.data(), static_cast<int>(labelPtrs.size()));
		}

		EditorUI::PropertyRow("ProjectHub.CreateCppModule");
		ImGui::Checkbox("##CreateCppModuleCheckbox", &m_CreateCppModule);

		EditorUI::EndPropertyTable();

		if (!templates.empty())
		{
			const auto& selected = templates[static_cast<std::size_t>(m_SelectedTemplateIndex)];
			ImGui::Spacing();
			if (ImGui::BeginChild("ProjectHubTemplateDetails", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 5.2f), ImGuiChildFlags_Borders))
			{
				ImGui::TextUnformatted(LOCAL_CSTR("ProjectHub.TemplateDetails"));
				ImGui::SameLine();
				ImGui::TextDisabled("[%s]", LOCAL_CSTR(selected.CategoryKey.c_str()));
				ImGui::Separator();
				EditorUI::TextWrappedDisabled(LOCAL_CSTR(selected.DescriptionKey.c_str()));
				ImGui::Spacing();
				const std::string metaLine = fmt::format("{}: {}  |  {}: {}",
					LOCAL("ProjectHub.TemplateStartupScene"), selected.StartupSceneUri,
					LOCAL("ProjectHub.TemplateLicense"), selected.LicenseId);
				EditorUI::TextEllipsisDisabled(metaLine.c_str());
			}
			ImGui::EndChild();
		}
	}
}

bool ProjectHubModal::TrySwitchProject(const std::filesystem::path& projectFileOrRoot)
{
	m_ErrorMessage.clear();
	if (m_PendingSwitchRequest || m_PendingExecuteSwitch || ImGuiManager::Get().IsSceneLoading())
	{
		m_ErrorMessage = LOCAL("ProjectHub.SwitchBusy");
		return false;
	}

	// ImGui::Draw()는 DX12 CommandList 기록 중이므로 PIE 중단·GPU 대기·리소스 언로드를 Update()로 미룬다.
	m_PendingSwitchRequest = projectFileOrRoot;
	return true;
}

void ProjectHubModal::ProcessPendingSwitch()
{
	if (m_PendingSwitchRequest)
	{
		auto requestedPath = std::move(*m_PendingSwitchRequest);
		m_PendingSwitchRequest.reset();

		// 씬 문서 확인은 프리팹 편집 이력이 아닌 메인 씬을 대상으로 해야 한다.
		if (PrefabModeManager::IsCreated() && PrefabModeManager::Get().IsInPrefabMode())
		{
			auto& prefab = PrefabModeManager::Get();
			if (prefab.HasUnsavedChanges() || !prefab.ExitPrefabMode(false))
			{
				m_ErrorMessage = LOCAL("ProjectHub.ExitPrefabFirst");
				NotificationManager::Get().AddNotification(LOCAL("ProjectHub.Title"), m_ErrorMessage, ELogLevel::Warn);
				return;
			}
		}

		// 종료와 같은 미저장 확인 흐름(리소스 편집기 목록 -> 씬 문서 저장/버리기/취소)을 거친 뒤에만 전환한다.
		const bool accepted = ImGuiManager::Get().RequestGuardedAction([this, requestedPath]()
		{
			auto& app = Application::Get();
			const auto& history = app.GetEditHistory();
			m_PendingExecuteSwitch = ApprovedSwitch{ requestedPath, app.GetSceneDocumentId(),
				history.Revision(), history.Commands().GetCurrentStateId() };
		});
		if (!accepted)
		{
			m_ErrorMessage = LOCAL("ProjectHub.SwitchBusy");
			NotificationManager::Get().AddNotification(LOCAL("ProjectHub.Title"), m_ErrorMessage, ELogLevel::Warn);
		}
	}

	if (m_PendingExecuteSwitch)
	{
		auto approved = std::move(*m_PendingExecuteSwitch);
		m_PendingExecuteSwitch.reset();

		auto& app = Application::Get();
		if (approved.SceneDocumentId != app.GetSceneDocumentId() ||
			!app.GetEditHistory().IsUnchangedSince(approved.Revision, approved.StateId))
		{
			m_ErrorMessage = LOCAL("ProjectHub.SceneChanged");
			NotificationManager::Get().AddNotification(LOCAL("ProjectHub.Title"), m_ErrorMessage, ELogLevel::Warn);
			return;
		}
		ExecuteSwitch(approved.Target);
	}
}

void ProjectHubModal::ExecuteSwitch(const std::filesystem::path& projectFileOrRoot)
{
	// 승인과 실행 사이에 새로 생긴 리소스 변경은 이전 폐기 승인에 포함되지 않는다.
	if (ImGuiManager::Get().HasUnsavedResourceChanges())
	{
		m_ErrorMessage = LOCAL("ProjectHub.ResourceChanged");
		NotificationManager::Get().AddNotification(LOCAL("ProjectHub.Title"), m_ErrorMessage, ELogLevel::Warn);
		return;
	}

	if (!ProjectSessionManager::IsCreated())
		ProjectSessionManager::Create();

	ProjectSwitchOptions options{};
	options.StopPIEAutomatically = true;
	options.AllowUnsavedDiscardWithoutPrompt = true; // 확인은 이미 끝났다.

	options.OnSceneFinished = [this](const ProjectSwitchResult& result) { HandleSwitchResult(result); };
	HandleSwitchResult(ProjectSessionManager::Get().SwitchProject(projectFileOrRoot, options));
}

void ProjectHubModal::ShowStartupError(const std::string& message)
{
	// 오류 창을 닫아도 실패한 프로젝트의 마지막 씬을 다시 열지 않는다.
	m_StartupPending = false;
	Open();
	m_SelectRecentTab = true;
	m_ErrorMessage = message;
	NotificationManager::Get().AddNotification(LOCAL("ProjectHub.Title"), m_ErrorMessage, ELogLevel::Error);
}

void ProjectHubModal::HandleSwitchResult(const ProjectSwitchResult& result)
{
	if (result.StartupScene == EProjectStartupScene::Recovered || result.StartupScene == EProjectStartupScene::Failed)
	{
		if (!result.ErrorMessage.empty())
			ShowStartupError(result.ErrorMessage);
		else
			ShowStartupError(result.StartupScene == EProjectStartupScene::Recovered
				? LOCAL("ProjectHub.StartupSceneRecovered") : LOCAL("ProjectHub.StartupSceneFailed"));
		return;
	}

	if (result.Succeeded || result.StartupScene == EProjectStartupScene::Pending)
	{
		m_StartupPending = false;
		Close();
		return;
	}

	m_ErrorMessage = LOCAL("ProjectHub.SwitchFailed");
	if (!result.ErrorMessage.empty())
		m_ErrorMessage += ": " + result.ErrorMessage;
	NotificationManager::Get().AddNotification(LOCAL("ProjectHub.Title"), m_ErrorMessage, ELogLevel::Error);
}

void ProjectHubModal::TryCreateProject()
{
	m_ErrorMessage.clear();
	const std::string projectName = TrimCopy(m_ProjectNameBuffer);
	const std::string targetFolderUtf8 = TrimCopy(m_TargetFolderBuffer);

	if (projectName.empty())
	{
		m_ErrorMessage = LOCAL("ProjectHub.InvalidProjectName");
		return;
	}
	if (targetFolderUtf8.empty())
	{
		m_ErrorMessage = LOCAL("ProjectHub.InvalidTargetFolder");
		return;
	}

	const std::filesystem::path targetDir = std::filesystem::path(Engine::Unicode::Utf8ToWide(targetFolderUtf8)) / Engine::Unicode::Utf8ToWide(projectName);
	const auto templates = GameTemplateService::GetBuiltinTemplates();
	Engine::EProjectTemplate projectTemplate = Engine::EProjectTemplate::Empty;
	if (!templates.empty())
	{
		const std::size_t idx = static_cast<std::size_t>(std::clamp(m_SelectedTemplateIndex, 0, static_cast<int>(templates.size()) - 1));
		projectTemplate = templates[idx].TemplateEnum;
	}

	const auto result = ProjectSessionManager::CreateProjectFiles(
		targetDir, projectName, projectTemplate, m_CreateCppModule);

	if (!result.Succeeded)
	{
		m_ErrorMessage = !result.ErrorMessage.empty()
			? result.ErrorMessage
			: LOCAL("ProjectHub.CreateFailed");

		NotificationManager::Get().AddNotification(
			LOCAL("ProjectHub.Title"),
			m_ErrorMessage,
			ELogLevel::Error
		);

		return;
	}

	// 이미 생성된 프로젝트를 전환 대상으로 사용한다.
	// 생성은 끝났지만 전환이 취소/실패하면 팝업을 닫지 않고 사유(미저장 확인 등)를 표시한다.
	TrySwitchProject(result.ProjectFilePath);
}
