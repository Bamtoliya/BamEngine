#include "RecoveryManager.h"
#include "RecoveryFiles.h"
#include "PIEManager.h"
#include "SceneEditHistory.h"
#include "EditorUI.h"
#include "Application.h"
#include "SceneDocument.h"
#include "SceneManager.h"
#include "Scene.h"
#include "TerrainDataFile.h"
#include <archive/JsonArchive.h>
#include "Logger.h"
#include "CrashHandler.h"
#include "LocalizationManager.h"
#include "IconsFontAwesome7.h"
#include <imgui.h>
#include <fstream>
#include <chrono>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

BEGIN(Editor)

IMPLEMENT_SINGLETON(RecoveryManager)

namespace
{
	std::string GetCurrentTimestampString()
	{
		const auto now = std::chrono::system_clock::now();
		const auto time = std::chrono::system_clock::to_time_t(now);
		std::tm tm{};
		::localtime_s(&tm, &time);

		char buf[64];
		std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
			tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
			tm.tm_hour, tm.tm_min, tm.tm_sec);
		return std::string(buf);
	}
}

Engine::EResult RecoveryManager::Initialize(void* arg)
{
	if (!arg) return Engine::EResult::InvalidArgument;
	CAST_DESC;
	// 프로젝트를 바꿀 때 메모리에 남아 있는 이전 복구 후보와 타이머만 초기화한다.
	m_RecoveryInfo = {};
	m_RestoreFailed = false;
	m_ShowRecoveryModal = false;
	m_ModalTriggered = false;
	m_ElapsedTime = 0.0f;
	m_ProjectRoot = desc->ProjectRoot.empty() ? std::filesystem::current_path() : desc->ProjectRoot;
	m_RecoveryDir = m_ProjectRoot / "Temp/Recovery";
	m_SessionLockPath = m_ProjectRoot / "Temp/Session.lock";
	m_MetadataPath = m_RecoveryDir / "RecoveryMetadata.json";

	std::error_code ec;
	std::filesystem::create_directories(m_RecoveryDir, ec);

	// CrashHandler에 비상 스냅샷 콜백 등록 (Tier 2 Recovery)
	Engine::CrashHandler::RegisterEmergencyCallback([]() {
		if (RecoveryManager::IsCreated())
		{
			RecoveryManager::Get().ExecuteEmergencySnapshot();
		}
	});

	OnStartup();

	return Engine::EResult::Success;
}

void RecoveryManager::Free()
{
	Engine::CrashHandler::RegisterEmergencyCallback(nullptr);
	OnShutdown();
	__super::Free();
}

void RecoveryManager::OnStartup()
{
	CheckPreviousSessionAndRecovery();
	CreateSessionLock();
}

void RecoveryManager::OnShutdown()
{
	if (m_SessionLockPath.empty())
		return;

	if (const auto ec = RecoveryFiles::EndSession(m_SessionLockPath, HasPendingRecovery()))
		BAM_LOG(Warn, "Editor", "Recovery", "Failed to finalize recovery session: {}", ec.message());
}

void RecoveryManager::CheckPreviousSessionAndRecovery()
{
	std::error_code ec;
	if (RecoveryFiles::ShouldCheck(m_SessionLockPath))
	{
		BAM_LOG(Info, "Editor", "Recovery", "Checking recovery candidates in {}", m_RecoveryDir.string());

		RecoverySnapshotInfo info;
		if (LoadRecoveryMetadata(info) && std::filesystem::exists(info.SnapshotFilePath, ec))
		{
			m_RecoveryInfo = info;
			m_RecoveryInfo.IsValid = true;
			m_ShowRecoveryModal = true;
			m_ModalTriggered = false;

			BAM_LOG(Info, "Editor", "Recovery", "Valid recovery snapshot detected! Scene: {}, Saved at: {}",
				info.SceneName, info.Timestamp);
		}
		else
		{
			BAM_LOG(Info, "Editor", "Recovery", "Previous session did not leave a recoverable snapshot.");
		}
	}
}

void RecoveryManager::CreateSessionLock()
{
	std::error_code ec;
	std::filesystem::create_directories(m_SessionLockPath.parent_path(), ec);

	std::ofstream lockFile(m_SessionLockPath);
	if (lockFile.is_open())
	{
		lockFile << "{\n";
		lockFile << "  \"Status\": \"Running\",\n";
		lockFile << "  \"PID\": " << GetCurrentProcessId() << ",\n";
		lockFile << "  \"StartTime\": \"" << GetCurrentTimestampString() << "\"\n";
		lockFile << "}\n";
		lockFile.flush();
	}
}

void RecoveryManager::MarkSessionCrashed()
{
	std::ofstream lockFile(m_SessionLockPath, std::ios::trunc);
	if (lockFile.is_open())
	{
		lockFile << "{\n";
		lockFile << "  \"Status\": \"Crashed\",\n";
		lockFile << "  \"PID\": " << GetCurrentProcessId() << ",\n";
		lockFile << "  \"CrashTime\": \"" << GetCurrentTimestampString() << "\"\n";
		lockFile << "}\n";
		lockFile.flush();
	}
}

bool RecoveryManager::WriteSnapshotInternal(const std::filesystem::path& targetPath, const std::string& reason)
{
	if (PIEManager::IsCreated() && !PIEManager::Get().IsEditing())
		return false;

	// 사용자가 복원 또는 폐기를 결정할 때까지 이전 세션의 파일을 보호한다.
	if (HasPendingRecovery())
		return false;

	auto* doc = Application::Get().GetSceneDocument();
	if (!doc)
		return false;

	auto* scene = doc->GetScene();
	if (!scene)
		return false;

	std::error_code ec;
	std::filesystem::create_directories(targetPath.parent_path(), ec);
	if (ec)
		return false;

	// 저장하지 않은 지형 편집을 스냅샷 옆 임시 파일로 남긴다. 원본 .bamterrain은 사용자가 씬을 저장할 때만 바뀐다.
	// 사본을 쓰지 못해도 씬 스냅샷은 남긴다(그 지형은 복구 시 마지막 저장 파일을 쓴다).
	const Engine::TerrainDataFile::ScopedRecoveryCopies terrainCopies(scene->GetRegistry(), targetPath.parent_path(),
		targetPath.filename().stem().stem().wstring()); // AutoSave_<씬>.bamscene.json → AutoSave_<씬>
	archive::JsonArchive writer;
	if (!scene->WriteArchive(writer))
		return false;

	RecoverySnapshotInfo info;
	info.IsValid = true;
	info.SnapshotFilePath = targetPath;
	info.OriginalScenePath = doc->GetPath();
	info.SceneName = doc->GetPath().empty() ? "Untitled" : doc->GetPath().filename().string();
	info.Timestamp = GetCurrentTimestampString();
	info.SaveReason = reason;

	if (!RecoveryFiles::Save(writer, info, m_MetadataPath))
	{
		BAM_LOG(Error, "Editor", "Recovery", "Failed to save recovery snapshot or metadata: {}", targetPath.string());
		return false;
	}
	return true;
}

bool RecoveryManager::LoadRecoveryMetadata(RecoverySnapshotInfo& outInfo)
{
	std::ifstream metaFile(m_MetadataPath);
	if (!metaFile.is_open())
		return false;

	std::string line;
	while (std::getline(metaFile, line))
	{
		auto parseProp = [](const std::string& l, const std::string& key) -> std::string {
			size_t keyPos = l.find("\"" + key + "\"");
			if (keyPos == std::string::npos) return "";
			size_t colonPos = l.find(':', keyPos);
			if (colonPos == std::string::npos) return "";
			size_t firstQuote = l.find('\"', colonPos);
			if (firstQuote == std::string::npos) return "";
			size_t secondQuote = l.find('\"', firstQuote + 1);
			if (secondQuote == std::string::npos) return "";
			return l.substr(firstQuote + 1, secondQuote - firstQuote - 1);
		};

		std::string val = parseProp(line, "SnapshotFilePath");
		if (!val.empty()) outInfo.SnapshotFilePath = val;

		val = parseProp(line, "OriginalScenePath");
		if (!val.empty()) outInfo.OriginalScenePath = val;

		val = parseProp(line, "SceneName");
		if (!val.empty()) outInfo.SceneName = val;

		val = parseProp(line, "Timestamp");
		if (!val.empty()) outInfo.Timestamp = val;

		val = parseProp(line, "SaveReason");
		if (!val.empty()) outInfo.SaveReason = val;
	}

	return !outInfo.SnapshotFilePath.empty();
}

void RecoveryManager::Update(float dt)
{
	if (!m_AutoSaveEnabled)
		return;

	if (PIEManager::IsCreated() && !PIEManager::Get().IsEditing())
		return;

	auto* doc = Application::Get().GetSceneDocument();
	if (!doc || !doc->HasUnsavedChanges())
	{
		m_ElapsedTime = 0.0f;
		return;
	}

	m_ElapsedTime += dt;
	if (m_ElapsedTime >= m_AutoSaveIntervalSeconds)
	{
		m_ElapsedTime = 0.0f;
		ExecuteAutoSave();
	}
}

bool RecoveryManager::ExecuteAutoSave()
{
	auto* doc = Application::Get().GetSceneDocument();
	if (!doc || !doc->HasUnsavedChanges())
		return false;

	const std::string sceneStem = doc->GetPath().empty() ? "Untitled" : doc->GetPath().stem().string();
	const std::filesystem::path target = m_RecoveryDir / ("AutoSave_" + sceneStem + ".bamscene.json");

	const bool success = WriteSnapshotInternal(target, "AutoSave");
	if (success)
	{
		BAM_LOG(Info, "Editor", "Recovery", "Heartbeat Auto-Save snapshot saved: {}", target.string());
	}
	return success;
}

void RecoveryManager::ExecuteEmergencySnapshot()
{
	MarkSessionCrashed();

	const std::filesystem::path emergencyPath = m_RecoveryDir / "Emergency_Snapshot.bamscene.json";
	WriteSnapshotInternal(emergencyPath, "EmergencyCrash");
}

bool RecoveryManager::RestoreSnapshot()
{
	if (!m_RecoveryInfo.IsValid || m_RecoveryInfo.SnapshotFilePath.empty() || !PIEManager::Get().IsEditing())
		return false;

	archive::JsonArchive reader;
	if (!reader.LoadFromFile(m_RecoveryInfo.SnapshotFilePath))
	{
		BAM_LOG(Error, "Editor", "Recovery", "Failed to load recovery snapshot JSON: {}",
			m_RecoveryInfo.SnapshotFilePath.string());
		return false;
	}

	if (Engine::SceneManager::Get().LoadScene(reader, m_RecoveryInfo.SnapshotFilePath.wstring()) != Engine::EResult::Success)
	{
		BAM_LOG(Error, "Editor", "Recovery", "Failed to parse scene from recovery snapshot.");
		return false;
	}

	// 원본 씬 문서 경로로 재채택하여 사용자가 바로 이어서 저장/작업할 수 있도록 연결
	auto& app = Application::Get();
	app.AdoptSceneDocument(m_RecoveryInfo.OriginalScenePath);
	// 문서 채택이 저장 기준선을 초기화하므로 복구한 변경은 그 뒤에 표시한다.
	app.GetEditHistory().NotifyUntrackedChange();

	BAM_LOG(Info, "Editor", "Recovery", "Work restored successfully from: {}. Document adopted as: {}",
		m_RecoveryInfo.SnapshotFilePath.string(), m_RecoveryInfo.OriginalScenePath.string());

	DiscardSnapshot();
	return true;
}

void RecoveryManager::DiscardSnapshot()
{
	m_RecoveryInfo.IsValid = false;
	m_ShowRecoveryModal = false;

	std::error_code ec;
	std::filesystem::remove(m_MetadataPath, ec);
	if (!m_RecoveryInfo.SnapshotFilePath.empty())
	{
		std::filesystem::remove(m_RecoveryInfo.SnapshotFilePath, ec);
	}
}

void RecoveryManager::DrawRecoveryModal()
{
	if (!m_ShowRecoveryModal || !m_RecoveryInfo.IsValid)
		return;

	const char* popupId = "##CrashRecoveryWizardModal";

	if (!m_ModalTriggered)
	{
		ImGui::OpenPopup(popupId);
		m_ModalTriggered = true;
	}

	const ImGuiViewport* viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowViewport(viewport->ID);
	ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 30.0f, 0.0f), ImGuiCond_Appearing);

	const ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;
	if (ImGui::BeginPopupModal(popupId, nullptr, flags))
	{
		// 제목 및 경고 아이콘
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.75f, 0.2f, 1.0f));
		ImGui::Text("%s  %s", ICON_FA_TRIANGLE_EXCLAMATION, LOCAL_CSTR("Recovery.ModalTitle"));
		ImGui::PopStyleColor();

		ImGui::Separator();
		ImGui::Spacing();

		ImGui::TextWrapped("%s", LOCAL_CSTR("Recovery.CrashDetectedMessage"));
		ImGui::Spacing();

		// 스냅샷 정보 표
		if (EditorUI::BeginSettingsTable("##RecoveryInfoTable", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn(LOCAL_CSTR("EditorCommon.Property"), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 8.0f);
			ImGui::TableSetupColumn(LOCAL_CSTR("EditorCommon.Value"), ImGuiTableColumnFlags_WidthStretch);

			// 씬 이름
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LOCAL_CSTR("Recovery.PropSceneName"));
			ImGui::TableSetColumnIndex(1);
			EditorUI::TextEllipsis(m_RecoveryInfo.SceneName.c_str());

			// 스냅샷 시각
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LOCAL_CSTR("Recovery.PropSavedTime"));
			ImGui::TableSetColumnIndex(1);
			ImGui::TextUnformatted(m_RecoveryInfo.Timestamp.c_str());

			// 저장 사유
			ImGui::TableNextRow();
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted(LOCAL_CSTR("Recovery.PropReason"));
			ImGui::TableSetColumnIndex(1);
			const char* reasonText = (m_RecoveryInfo.SaveReason == "EmergencyCrash") ?
				LOCAL_CSTR("Recovery.ReasonEmergency") : LOCAL_CSTR("Recovery.ReasonAutoSave");
			ImGui::TextUnformatted(reasonText);

			EditorUI::EndSettingsTable();
		}

		ImGui::Spacing();
		if (m_RestoreFailed)
			ImGui::TextWrapped("%s", LOCAL_CSTR("Recovery.RestoreFailed"));
		ImGui::TextWrapped("%s", LOCAL_CSTR("Recovery.PromptQuestion"));
		ImGui::Spacing();

		// 하단 버튼 바 (우측 정렬: [무시하고 새 작업] [복원하여 열기])
		ImGui::Separator();
		ImGui::Spacing();

		const EditorUI::DialogAction actions[] = {
			{ "Recovery.DiscardButton", true, true }, { "Recovery.RestoreButton" }
		};
		EditorUI::DialogButtonBarOptions options;
		options.CancelIndex = -1; // 복구 파일 폐기는 명시적인 버튼 선택으로만 수행한다.
		const int action = EditorUI::DialogButtonBar("RecoveryActions", actions, IM_ARRAYSIZE(actions), options);
		if (action == 0)
			DiscardSnapshot();
		else if (action == 1)
			m_RestoreFailed = !RestoreSnapshot();

		if (!HasPendingRecovery())
			ImGui::CloseCurrentPopup();

		ImGui::EndPopup();
	}
}

END
