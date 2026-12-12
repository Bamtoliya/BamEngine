#pragma once

#include "Editor_Includes.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

BEGIN(Editor)

struct ProjectSwitchResult;

class ProjectHubModal
{
public:
	ProjectHubModal() = default;
	~ProjectHubModal() = default;

	void Open();
	void ShowStartupError(const std::string& message);
	// 에디터 시작 시: 프로젝트를 고르기 전에는 씬을 로드하지 않고, 취소하면 기본 프로젝트의 마지막 씬을 로드한다.
	void OpenAsStartup();
	void Close();
	bool IsOpen() const { return m_IsOpen; }
	void Draw();
	void ProcessPendingSwitch();
	bool TrySwitchProject(const std::filesystem::path& projectFileOrRoot);

private:
	void RefreshRecentProjectStatus();
	void DrawRecentProjectsSection();
	void DrawCreateProjectSection();
	void ExecuteSwitch(const std::filesystem::path& projectFileOrRoot);
	void HandleSwitchResult(const ProjectSwitchResult& result);
	void Dismiss();
	void TryCreateProject();

private:
	bool m_OpenRequested = false;
	bool m_IsOpen = false;
	bool m_StartupPending = false;
	bool m_SelectRecentTab = false;
	int m_ActiveTab = 0;
	char m_ProjectNameBuffer[128] = {};
	char m_TargetFolderBuffer[512] = {};
	int m_SelectedTemplateIndex = 0;
	bool m_CreateCppModule = false;
	std::string m_ErrorMessage;
	std::vector<bool> m_RecentProjectExists;
	size_t m_MissingProjectCount = 0;
	// Draw()(렌더 커맨드 기록 중)에서 GPU 대기·리소스/모듈 언로드를 직접 부르지 않도록 Update()로 미룬다.
	std::optional<std::filesystem::path> m_PendingSwitchRequest;
	struct ApprovedSwitch
	{
		std::filesystem::path Target;
		std::uint64_t SceneDocumentId;
		std::uint64_t Revision;
		std::uint64_t StateId;
	};
	std::optional<ApprovedSwitch> m_PendingExecuteSwitch;
};

END
