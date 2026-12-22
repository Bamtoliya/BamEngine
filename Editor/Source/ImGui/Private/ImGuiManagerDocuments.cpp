#include "ImGuiManager.h"
#include "Application.h"
#include "EditorAssetFactory.h"
#include "EditorDocumentManager.h"
#include "EditorSceneLoader.h"
#include "EditorUI.h"
#include "Functions.h"
#include "HotReloadManager.h"
#include "InputManager.h"
#include "LocalizationManager.h"
#include "ModuleBuildManager.h"
#include "NotificationManager.h"
#include "PIEManager.h"
#include "PrefabModeManager.h"
#include "ResourceEditorInterface.h"
#include "Scene.h"
#include "SceneDocument.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "UnifiedSettingsPanel.h"
#include "imgui.h"
#include <utility>

bool ImGuiManager::CanRequestSceneAction() const
{
	if (!PIEManager::Get().IsEditing())
	{
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL("EditorDocument.SceneActionUnavailable"), ELogLevel::Warn);
		return false;
	}

	if (m_DocumentController->IsBusy() || IsSceneLoading())
	{
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL("EditorDocument.OperationBusy"), ELogLevel::Warn);
		return false;
	}
	return true;
}

bool ImGuiManager::RequestNewScene()
{
	if (!CanRequestSceneAction())
		return false;

	m_ShowNewSceneDialog = true;
	return true;
}

bool ImGuiManager::ExecuteNewScene(ESceneTemplate templateType)
{
	return RequestSceneAction(ESceneDocumentAction::Create, {}, templateType);
}

bool ImGuiManager::RequestOpenScene(const std::filesystem::path& path)
{
	return RequestSceneAction(ESceneDocumentAction::Open, path);
}

bool ImGuiManager::RequestCloseScene()
{
	return RequestSceneAction(ESceneDocumentAction::Close);
}

bool ImGuiManager::RequestSceneAction(ESceneDocumentAction action, std::filesystem::path path, ESceneTemplate templateType)
{
	if (!CanRequestSceneAction())
		return false;

	if (action == ESceneDocumentAction::Close && !SceneManager::Get().GetCurrentScene())
	{
		NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
			LOCAL("EditorDocument.NoSceneLoaded"), ELogLevel::Warn);
		return false;
	}

	if (action == ESceneDocumentAction::Open)
	{
		std::error_code error;
		path = std::filesystem::absolute(path, error);
		if (error)
		{
			BAM_LOG(Error, "Editor", "Document", "Cannot resolve scene path: {}", error.message());

			NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
				LOCAL("EditorDocument.OperationFailed"), ELogLevel::Error);
			return false;
		}

		path = path.lexically_normal();
	}

	auto& application = Application::Get();
	std::vector<EditorDocumentId> documents;

	if (application.GetSceneDocumentId() != InvalidEditorDocumentId)
		documents.push_back(application.GetSceneDocumentId());

	return m_DocumentController->RequestAction(std::move(documents),
		[this, action, templateType, path = std::move(path)](const std::vector<EditorDocumentId>&) -> EResult
		{
			if (!PIEManager::Get().IsEditing())
				return EResult::AccessDenied;

			if (action == ESceneDocumentAction::Open)
				return m_SceneLoader->Begin(path) ? EResult::Success : EResult::Fail;

			auto& scenes = SceneManager::Get();
			const bool creating = action == ESceneDocumentAction::Create;
			const EResult result = creating ? scenes.NewScene() : scenes.CloseScene();
			if (result != EResult::Success)
				return result;
			m_SceneLoader->Recovery().Clear();

			if (creating && templateType == ESceneTemplate::Basic)
			{
				if (auto* scene = scenes.GetCurrentScene())
					Editor::AssetFactory::PopulateBasicScene(*scene);
			}

			SelectionManager::Get().ClearSelection(true);
			Application::Get().AdoptSceneDocument(std::filesystem::path{});

			NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
				creating ? LOCAL("EditorDocument.SceneCreated") : LOCAL("EditorDocument.SceneClosed"), ELogLevel::Info);

			return EResult::Success;
		});
}

bool ImGuiManager::RestoreSceneOnStartup(const std::filesystem::path& path, std::function<void(bool)> onFinished)
{
	return m_SceneLoader->Begin(path, std::move(onFinished));
}

bool ImGuiManager::IsSceneLoading() const
{
	return m_SceneLoader->IsLoading();
}

bool ImGuiManager::HasMissingResources() const
{
	return m_SceneLoader->Recovery().HasEntries();
}

std::size_t ImGuiManager::GetUnresolvedMissingResourceCount() const
{
	return m_SceneLoader->Recovery().UnresolvedCount();
}

bool ImGuiManager::OpenMissingResourceRecoveryModal()
{
	return m_SceneLoader->Recovery().Open();
}

bool ImGuiManager::RequestGuardedAction(std::function<void()> action)
{
	return action && RequestAfterUnsavedCheck(std::move(action));
}

bool ImGuiManager::RequestQuit()
{
	return RequestAfterUnsavedCheck({});
}

bool ImGuiManager::RequestAfterUnsavedCheck(std::function<void()> action)
{
	if (m_DocumentController->IsBusy() || IsSceneLoading())
		return false;

	for (auto* panel : m_ImGuiPanels)
	{
		if (const auto* editor = dynamic_cast<const ResourceEditorInterface*>(panel);
			editor && editor->HasPendingResourceAction())
			return false;
	}

	// 설정 초안과 프리팹 종료는 앱 종료 요청에만 적용한다.
	if (!action)
	{
		if (auto* settings = dynamic_cast<UnifiedSettingsPanel*>(GetImGuiPanel(L"UnifiedSettings"));
			settings && !settings->ResolveDraftBeforeQuit())
			return true;
		if (PrefabModeManager::IsCreated() && !PrefabModeManager::Get().ResolvePrefabModeBeforeQuit())
			return true;
	}

	if (!HasUnsavedResourceChanges())
		return ConfirmSceneDocuments(std::move(action));

	return m_DocumentController->RequestResourceConfirmation([this, action = std::move(action)]() mutable
		{
			ConfirmSceneDocuments(std::move(action));
		});
}

bool ImGuiManager::ConfirmSceneDocuments(std::function<void()> action)
{
	if (m_DocumentController->IsBusy() || IsSceneLoading())
		return false;

	if (!PIEManager::Get().IsEditing())
	{
		PIEManager::Get().Stop();
		if (!PIEManager::Get().IsEditing())
		{
			if (!action)
			{
				// 앱 종료 요청 중에는 PIE 씬 복원 실패로 종료가 영구 차단되지 않도록 강제 정지 후 종료 진행
				PIEManager::Get().ForceStopForShutdown();
			}
			else
			{
				NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
					LOCAL("EditorDocument.OperationFailed"), ELogLevel::Error);
				return false;
			}
		}
	}

	auto& application = Application::Get();

	return m_DocumentController->RequestAction(application.GetDocuments().GetDocumentIds(),
		[guarded = std::move(action)](const std::vector<EditorDocumentId>&) -> EResult
		{
			if (guarded)
				guarded();
			else
				Application::Get().CompleteQuitRequest();
			return EResult::Success;
		});
}

void ImGuiManager::ProcessPendingDocumentActions()
{
	if (const auto result = m_DocumentController->ProcessPendingSave())
	{
		auto& application = Application::Get();

		if (result->Status == EDocumentSaveStatus::Saved)
		{
			const auto* document = application.GetDocuments().Find(result->Id);

			if (document && result->Id == application.GetSceneDocumentId())
				application.RememberEditedScene(document->GetPath());

			const auto name = document && !document->GetPath().empty()
				? Engine::Unicode::WideToUtf8(document->GetPath().wstring()) : LOCAL("EditorDocument.Untitled");

			NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
				LOCAL_FMT("EditorDocument.Saved", name), ELogLevel::Info);
		}
		else if (result->Status == EDocumentSaveStatus::Failed)
		{
			NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
				LOCAL("EditorDocument.SaveFailed"), ELogLevel::Error);
		}
		else if (result->Status == EDocumentSaveStatus::Unavailable)
		{
			NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
				LOCAL("EditorDocument.SaveUnavailable"), ELogLevel::Warn);
		}

		m_DocumentController->NotifySaveResult(*result);
	}

	if (const auto result = m_DocumentController->ProcessPendingAction())
	{
		if (*result != EResult::Success)
		{
			BAM_LOG(Error, "Editor", "Document", "Document action failed: {}", ResultToString(*result));
			NotificationManager::Get().AddNotification(LOCAL("EditorDocument.Title"),
				LOCAL("EditorDocument.OperationFailed"), ELogLevel::Error);
		}
	}
}

void ImGuiManager::DrawResourceQuitConfirmation()
{
	const auto title = LOCAL("ResourceEditor.QuitConfirmTitle") + "###ResourceQuitConfirm";

	auto& controller = *m_DocumentController;
	if (controller.HasResourceConfirmation() && !ImGui::IsPopupOpen(title.c_str()))
		ImGui::OpenPopup(title.c_str());

	if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;

	const auto editors = CollectUnsavedResourceEditors();
	if (!controller.HasResourceConfirmation() || editors.empty())
	{
		// 확인 도중 미저장 편집기가 사라졌다면 남은 종료 절차(씬 문서 확인)를 이어간다.
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		controller.ResolveResourceConfirmation(true);
		return;
	}

	const float fontSize = ImGui::GetFontSize();
	const float editorWidth = fontSize * 10.0f;
	const float fileWidth = fontSize * 20.0f;
	const auto showLabel = LOCAL("ResourceEditor.QuitShowEditor");
	const float showWidth = EditorUI::GetTextButtonSize(showLabel.c_str()).x + 1.0f;
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + editorWidth + fileWidth + showWidth);
	ImGui::TextUnformatted(LOCAL_CSTR("ResourceEditor.QuitUnsavedMessage"));
	ImGui::PopTextWrapPos();
	ImGui::Spacing();

	ResourceEditorInterface* showTarget = nullptr;
	EditorUI::TableStyle tableStyle;
	tableStyle.Resizable = false;
	constexpr ImGuiTableFlags tableFlags = ImGuiTableFlags_SizingFixedFit |
		ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoSavedSettings;
	if (EditorUI::BeginSettingsTable("UnsavedResourceEditors", 3, tableFlags, tableStyle))
	{
		ImGui::TableSetupColumn("##Editor", ImGuiTableColumnFlags_WidthFixed, editorWidth);
		ImGui::TableSetupColumn("##File", ImGuiTableColumnFlags_WidthFixed, fileWidth);
		ImGui::TableSetupColumn("##Show", ImGuiTableColumnFlags_WidthFixed, showWidth);
		for (auto* editor : editors)
		{
			const auto& target = editor->GetTargetResource();
			const auto targetName = target.empty() ? LOCAL("EditorDocument.Untitled") : Engine::Unicode::WideToUtf8(target.filename().wstring());

			ImGui::PushID(editor);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			EditorUI::TextEllipsis(editor->GetDisplayName().c_str());
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			const std::string targetFullPath = target.empty() ? std::string() : Engine::Unicode::WideToUtf8(target.wstring());
			EditorUI::TextEllipsis(targetName.c_str(), 0.0f, targetFullPath.empty() ? nullptr : targetFullPath.c_str());
			ImGui::TableNextColumn();
			if (EditorUI::TextButtonRaw("QuitShowEditor", showLabel.c_str()))
				showTarget = editor;
			ImGui::PopID();
		}
		EditorUI::EndSettingsTable();
	}

	ImGui::Spacing();
	const EditorUI::DialogAction actions[] = { { "EditorCommon.Cancel" }, { "ResourceEditor.QuitDiscard", true, true } };
	const int action = EditorUI::DialogButtonBar("ResourceQuitActions", actions, IM_ARRAYSIZE(actions));

	bool continueQuit = false;
	if (showTarget || action == 0)
	{
		controller.ResolveResourceConfirmation(false);
		ImGui::CloseCurrentPopup();
	}
	else if (action == 1)
	{
		// 확정한 폐기는 씬 확인과 별도로 완료한다.
		continueQuit = true;
		ImGui::CloseCurrentPopup();
	}
	ImGui::EndPopup();

	if (showTarget)
		FocusResourceEditor(showTarget);

	if (continueQuit)
	{
		for (auto* editor : editors)
		{
			if (!editor->CloseResourceDocument())
			{
				controller.ResolveResourceConfirmation(false);
				return;
			}
		}
		controller.ResolveResourceConfirmation(!HasUnsavedResourceChanges());
	}
}

bool ImGuiManager::PreparePendingSceneSave()
{
	return false;
}

void ImGuiManager::DrawDocumentConfirmation()
{
	auto& controller = *m_DocumentController;
	const auto title = LOCAL("EditorDocument.ConfirmTitle") + "###DocumentActionConfirm";

	if (controller.HasPendingAction() && !ImGui::IsPopupOpen(title.c_str()))
		ImGui::OpenPopup(title.c_str());

	if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;

	if (!controller.HasPendingAction())
	{
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}

	const auto id = controller.GetConfirmationDocumentId();
	if (id == InvalidEditorDocumentId)
	{
		ImGui::TextUnformatted(LOCAL_CSTR("EditorDocument.Processing"));
		ImGui::EndPopup();
		return;
	}

	const auto* document = Application::Get().GetDocuments().Find(id);
	if (!document)
	{
		controller.CancelForDocument(id);
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}

	const auto name = document->GetPath().empty()
		? LOCAL("EditorDocument.Untitled") : Engine::Unicode::WideToUtf8(document->GetPath().wstring());

	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 36.0f);
	ImGui::TextUnformatted(LOCAL_FMT("EditorDocument.UnsavedMessage", name).c_str());
	ImGui::PopTextWrapPos();
	ImGui::Spacing();

	const EditorUI::DialogAction actions[] = {
		{ "EditorCommon.Cancel" }, { "EditorDocument.Discard", true, true }, { "EditorDocument.Save", document->CanSave() }
	};
	const int action = EditorUI::DialogButtonBar("DocumentActions", actions, IM_ARRAYSIZE(actions));
	if (action == 2)
		controller.ResolveConfirmation(EDocumentActionChoice::Save);
	else if (action == 1)
		controller.ResolveConfirmation(EDocumentActionChoice::Discard);
	else if (action == 0)
	{
		controller.ResolveConfirmation(EDocumentActionChoice::Cancel);
		ImGui::CloseCurrentPopup();
	}

	ImGui::EndPopup();
}

void ImGuiManager::OpenProjectHubOnStartup()
{
	m_ProjectHubModal.OpenAsStartup();
}

void ImGuiManager::OpenProjectHub()
{
	m_ProjectHubModal.Open();
}

bool ImGuiManager::RequestProjectSwitch(const std::filesystem::path& projectFileOrRoot)
{
	return m_ProjectHubModal.TrySwitchProject(projectFileOrRoot);
}

void ImGuiManager::DrawNewSceneDialog()
{
	const std::string modalTitle = LOCAL("EditorDocument.NewSceneDialogTitle") + "###NewSceneTemplateModal";

	if (m_ShowNewSceneDialog)
	{
		ImGui::OpenPopup(modalTitle.c_str());
		m_ShowNewSceneDialog = false;
	}

	ImGui::SetNextWindowSize(ImVec2(480.0f, 0.0f), ImGuiCond_Appearing);
	if (!ImGui::BeginPopupModal(modalTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;

	ImGui::TextUnformatted(LOCAL_CSTR("EditorDocument.NewSceneTemplatePrompt"));
	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	// 1. Basic (3D) Template
	const bool isBasic = (m_SelectedSceneTemplate == ESceneTemplate::Basic);
	if (ImGui::Selectable(LOCAL_CSTR("EditorDocument.TemplateBasic"), isBasic, ImGuiSelectableFlags_DontClosePopups))
	{
		m_SelectedSceneTemplate = ESceneTemplate::Basic;
	}
	if (ImGui::IsItemHovered() && Engine::InputManager::Get().IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
	{
		m_SelectedSceneTemplate = ESceneTemplate::Basic;
		ExecuteNewScene(m_SelectedSceneTemplate);
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}
	ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
	ImGui::TextWrapped("  %s", LOCAL_CSTR("EditorDocument.TemplateBasicDesc"));
	ImGui::PopStyleColor();

	ImGui::Spacing();

	// 2. Empty Scene Template
	const bool isEmpty = (m_SelectedSceneTemplate == ESceneTemplate::Empty);
	if (ImGui::Selectable(LOCAL_CSTR("EditorDocument.TemplateEmpty"), isEmpty, ImGuiSelectableFlags_DontClosePopups))
	{
		m_SelectedSceneTemplate = ESceneTemplate::Empty;
	}
	if (ImGui::IsItemHovered() && Engine::InputManager::Get().IsMouseButtonDoubleClicked(Engine::EMouseButton::Left))
	{
		m_SelectedSceneTemplate = ESceneTemplate::Empty;
		ExecuteNewScene(m_SelectedSceneTemplate);
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		return;
	}
	ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
	ImGui::TextWrapped("  %s", LOCAL_CSTR("EditorDocument.TemplateEmptyDesc"));
	ImGui::PopStyleColor();

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	const EditorUI::DialogAction actions[] = {
		{ "EditorCommon.Cancel" }, { "EditorDocument.Create" }
	};
	const int action = EditorUI::DialogButtonBar("NewSceneActions", actions, IM_ARRAYSIZE(actions));
	if (action == 1)
	{
		ExecuteNewScene(m_SelectedSceneTemplate);
		ImGui::CloseCurrentPopup();
	}
	else if (action == 0)
		ImGui::CloseCurrentPopup();

	ImGui::EndPopup();
}

void ImGuiManager::DrawUnbuiltProjectModuleModal()
{
	if (!HotReloadManager::IsCreated())
		return;

	auto& hotReload = HotReloadManager::Get();
	const std::string modalTitle = LOCAL("ProjectHub.UnbuiltModuleTitle") + "###UnbuiltProjectModuleModal";
	static bool s_CompileStartedInModal = false;

	if (!hotReload.HasPendingUnbuiltProjectModule())
	{
		if (ImGui::IsPopupOpen(modalTitle.c_str()))
		{
			if (ImGui::BeginPopupModal(modalTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings))
			{
				ImGui::CloseCurrentPopup();
				ImGui::EndPopup();
			}
		}
		s_CompileStartedInModal = false;
		return;
	}

	if (!ImGui::IsPopupOpen(modalTitle.c_str()) && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
	{
		ImGui::OpenPopup(modalTitle.c_str());
		s_CompileStartedInModal = false;
	}

	const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
	ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(540.0f, 0.0f), ImGuiCond_Appearing);
	ImGui::SetNextWindowSizeConstraints(ImVec2(480.0f, 160.0f), ImVec2(780.0f, 540.0f));

	constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
	if (!ImGui::BeginPopupModal(modalTitle.c_str(), nullptr, flags))
		return;

	const auto& optInfo = hotReload.GetUnbuiltProjectModule();
	if (!optInfo.has_value() || optInfo->Dismissed)
	{
		ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
		s_CompileStartedInModal = false;
		return;
	}

	const auto& info = *optInfo;
	auto& builder = hotReload.GetModuleBuilder();
	const EModuleBuildStatus status = builder.GetStatus();

	ImGui::TextWrapped("%s", LOCAL_FMT("ProjectHub.UnbuiltModuleSummary", info.ProjectName, info.ModuleName).c_str());
	ImGui::Spacing();
	ImGui::TextDisabled("%s", LOCAL_FMT("ProjectHub.UnbuiltModulePath", Engine::Unicode::WideToUtf8(info.ExpectedDllPath.wstring())).c_str());
	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();

	if (status == EModuleBuildStatus::Compiling)
	{
		const float spinnerRadius = (std::max)(6.0f, ImGui::GetFontSize() * 0.45f);
		const float lineHeight = (std::max)(spinnerRadius * 2.0f, ImGui::GetTextLineHeight());
		const ImVec2 rowStart = ImGui::GetCursorPos();
		ImGui::SetCursorPos(ImVec2(rowStart.x, rowStart.y + (lineHeight - spinnerRadius * 2.0f) * 0.5f));
		EditorUI::LoadingSpinner("##UnbuiltModuleSpinner", spinnerRadius);
		ImGui::SetCursorPos(ImVec2(rowStart.x + spinnerRadius * 2.0f + ImGui::GetStyle().ItemSpacing.x,
			rowStart.y + (lineHeight - ImGui::GetTextLineHeight()) * 0.5f));
		ImGui::TextUnformatted(LOCAL_FMT("ProjectHub.UnbuiltModuleCompiling", info.ModuleName).c_str());
		ImGui::SetCursorPosY(rowStart.y + lineHeight + ImGui::GetStyle().ItemSpacing.y);
	}
	else if (s_CompileStartedInModal && status == EModuleBuildStatus::Succeeded)
	{
		const float spinnerRadius = (std::max)(6.0f, ImGui::GetFontSize() * 0.45f);
		const float lineHeight = (std::max)(spinnerRadius * 2.0f, ImGui::GetTextLineHeight());
		const ImVec2 rowStart = ImGui::GetCursorPos();
		ImGui::SetCursorPos(ImVec2(rowStart.x, rowStart.y + (lineHeight - spinnerRadius * 2.0f) * 0.5f));
		EditorUI::LoadingSpinner("##UnbuiltModuleLoadSpinner", spinnerRadius);
		ImGui::SetCursorPos(ImVec2(rowStart.x + spinnerRadius * 2.0f + ImGui::GetStyle().ItemSpacing.x,
			rowStart.y + (lineHeight - ImGui::GetTextLineHeight()) * 0.5f));
		ImGui::TextUnformatted(LOCAL_CSTR("ProjectHub.UnbuiltModuleLoading"));
		ImGui::SetCursorPosY(rowStart.y + lineHeight + ImGui::GetStyle().ItemSpacing.y);
	}
	else
	{
		if (s_CompileStartedInModal && status == EModuleBuildStatus::Failed)
		{
			ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%s", LOCAL_CSTR("ProjectHub.UnbuiltModuleCompileFailed"));
			const std::string& output = builder.GetLastBuildOutput();
			if (!output.empty())
			{
				ImGui::Spacing();
				if (ImGui::BeginChild("##UnbuiltModuleBuildOutput", ImVec2(0.0f, 160.0f), true))
				{
					constexpr std::size_t kMaxTail = 4096;
					const std::size_t offset = output.size() > kMaxTail ? output.size() - kMaxTail : 0;
					ImGui::TextUnformatted(output.c_str() + offset);
					ImGui::SetScrollHereY(1.0f);
				}
				ImGui::EndChild();
			}
			ImGui::Spacing();
		}

		const char* compileLabel = (s_CompileStartedInModal && status == EModuleBuildStatus::Failed)
			? LOCAL_CSTR("ProjectHub.UnbuiltModuleRetry")
			: LOCAL_CSTR("ProjectHub.UnbuiltModuleCompileNow");
		if (ImGui::Button(compileLabel))
		{
			if (builder.RequestBuild())
				s_CompileStartedInModal = true;
		}
		ImGui::SameLine();
		if (ImGui::Button(LOCAL_CSTR("ProjectHub.UnbuiltModuleContinue")))
		{
			hotReload.DismissUnbuiltProjectModule();
			s_CompileStartedInModal = false;
			ImGui::CloseCurrentPopup();
		}
	}

	ImGui::EndPopup();
}

void ImGuiManager::SynchronizeSceneDocumentAccess()
{
	auto& application = Application::Get();

	if (auto* document = application.GetSceneDocument())
	{
		const bool readOnly = !PIEManager::Get().IsEditing();
		document->SetReadOnly(readOnly);

		if (readOnly)
			m_DocumentController->CancelForDocument(application.GetSceneDocumentId());
	}
}
