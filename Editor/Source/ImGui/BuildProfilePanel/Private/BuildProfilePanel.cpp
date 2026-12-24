#include "BuildProfilePanel.h"
#include "BuildTarget.h"
#include "EditorSettingsService.h"
#include "FileDialogs.h"
#include "Functions.h"
#include <imgui_stdlib.h>
#pragma push_macro("new")
#undef new
#include <imgui_internal.h>
#pragma pop_macro("new")
#include <algorithm>
#include <exception>
#include <shellapi.h>
#include <SDL3/SDL_process.h>
#include "Application.h"
#include "SceneDocument.h"
#include "PIEManager.h"
#include "NotificationManager.h"
#include "EditorUI.h"
#include "IconsFontAwesome7.h"
#include "ImGuiSplitter.h"

BEGIN(Editor)

BuildProfilePanel::BuildProfilePanel()
{
    m_Name = L"BuildProfile";
    m_DisplayNameKey = "BuildProfile.Title";
    m_Open = false;
}

BuildProfilePanel::~BuildProfilePanel()
{
    StopLocalWebServer();
}

EResult BuildProfilePanel::OnInitialize(void*)
{
    RefreshWebToolchain();
    const auto& settings = EditorSettingsService::Get();
    const auto& profile = settings.GetWorkspace().BuildProfile;
    const auto& startup = profile.StartupScene.empty() ? settings.GetProjectSettings().StartupScenePath : profile.StartupScene;

    if (!startup.empty())
        m_StartupScene = Engine::PlatformPath::GetProjectAssetRoot() / std::filesystem::u8path(startup);
    m_AdditionalScenes = profile.AdditionalScenes;
    m_AdditionalAssets = profile.AdditionalAssets;

    if (m_StartupScene.empty() && !m_AdditionalScenes.empty())
    {
        m_StartupScene = Engine::PlatformPath::ResolveUri(m_AdditionalScenes.front());
        m_AdditionalScenes.erase(m_AdditionalScenes.begin());
    }

    m_OutputDirectory = std::filesystem::u8path(profile.OutputDirectory);
    if (!profile.PackageDirectoryName.empty())
        m_PackageDirectoryName = profile.PackageDirectoryName;
    if (!profile.ProgramName.empty())
        m_ProgramName = profile.ProgramName;
    if (!profile.BuildPlatform.empty())
        m_BuildTargetId = std::string(FindBuildTarget(profile.BuildPlatform).Id);
    m_ShippingBuild = profile.ShippingBuild;
    return EResult::Success;
}

void BuildProfilePanel::CaptureState(EditorWorkspace& workspace) const
{
    IImGui::CaptureState(workspace);
    workspace.SetSplitter("BuildProfile.SidebarWidth", m_SidebarWidth);
}

void BuildProfilePanel::RestoreState(const EditorWorkspace& workspace)
{
    IImGui::RestoreState(workspace);
    m_SidebarWidth = workspace.GetSplitter("BuildProfile.SidebarWidth", 200.0f);
}

std::size_t BuildProfilePanel::GetTotalSceneCount() const
{
    return (m_StartupScene.empty() ? 0 : 1) + m_AdditionalScenes.size();
}

std::string BuildProfilePanel::GetSceneUriAt(std::size_t index) const
{
    if (m_StartupScene.empty())
        return index < m_AdditionalScenes.size() ? m_AdditionalScenes[index] : std::string();

    if (index == 0)
    {
        const auto& root = Engine::PlatformPath::GetProjectAssetRoot();
        std::error_code error;
        const auto relative = std::filesystem::relative(m_StartupScene, root, error);
        if (!error && !relative.empty())
            return "Project://" + Engine::Unicode::WideToUtf8(relative.generic_wstring());
        return Engine::Unicode::WideToUtf8(m_StartupScene.generic_wstring());
    }

    const std::size_t addIndex = index - 1;
    return addIndex < m_AdditionalScenes.size() ? m_AdditionalScenes[addIndex] : std::string();
}

void BuildProfilePanel::AddScene(const std::filesystem::path& path)
{
    const auto& root = Engine::PlatformPath::GetProjectAssetRoot();
    std::error_code error;
    const auto relative = std::filesystem::relative(path, root, error);

    if (error || relative.empty() || relative.is_absolute() || *relative.begin() == L".." ||
        !Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring())).ends_with(".bamscene.json") ||
        !std::filesystem::is_regular_file(path, error))
    {
        NotificationManager::Get().AddNotification(
            LOCAL("BuildProfile.Title"), LOCAL("BuildProfile.InvalidAdditionalScene"), ELogLevel::Warn);
        return;
    }

    const auto uri = "Project://" + Engine::Unicode::WideToUtf8(relative.generic_wstring());

    if (!m_StartupScene.empty())
    {
        std::error_code ec;
        if (std::filesystem::equivalent(m_StartupScene, path, ec))
            return;
    }
    if (std::ranges::find(m_AdditionalScenes, uri) != m_AdditionalScenes.end())
        return;

    if (m_StartupScene.empty())
        m_StartupScene = root / relative;
    else
        m_AdditionalScenes.push_back(uri);

    m_SceneReferenceIssues.clear();
    m_HasSceneReferenceResult = false;
    SaveSelection();
}

void BuildProfilePanel::SelectStartupScene(const std::filesystem::path& path)
{
    const auto& root = Engine::PlatformPath::GetProjectAssetRoot();
    std::error_code error;
    const auto relative = std::filesystem::relative(path, root, error);

    if (error || relative.empty() || relative.is_absolute() || *relative.begin() == L".." ||
        !Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring())).ends_with(".bamscene.json") ||
        !std::filesystem::is_regular_file(path, error))
    {
        NotificationManager::Get().AddNotification(
            LOCAL("BuildProfile.Title"), LOCAL("BuildProfile.InvalidStartupScene"), ELogLevel::Warn);
        return;
    }

    const auto uri = "Project://" + Engine::Unicode::WideToUtf8(relative.generic_wstring());
    const auto it = std::ranges::find(m_AdditionalScenes, uri);
    if (it != m_AdditionalScenes.end())
        m_AdditionalScenes.erase(it);

    if (!m_StartupScene.empty())
    {
        std::error_code ec;
        if (!std::filesystem::equivalent(m_StartupScene, path, ec))
        {
            const auto oldRel = std::filesystem::relative(m_StartupScene, root, ec);
            if (!ec && !oldRel.empty())
            {
                const auto oldUri = "Project://" + Engine::Unicode::WideToUtf8(oldRel.generic_wstring());
                if (std::ranges::find(m_AdditionalScenes, oldUri) == m_AdditionalScenes.end())
                    m_AdditionalScenes.insert(m_AdditionalScenes.begin(), oldUri);
            }
        }
    }

    m_StartupScene = root / relative;
    m_SceneReferenceIssues.clear();
    m_HasSceneReferenceResult = false;
    SaveSelection();
}

bool BuildProfilePanel::MoveSceneUp(std::size_t index)
{
    if (index == 0 || GetTotalSceneCount() <= 1)
        return false;

    if (index == 1)
    {
        const auto nextStartupUri = m_AdditionalScenes[0];
        const auto& root = Engine::PlatformPath::GetProjectAssetRoot();
        std::error_code error;
        const auto oldStartupRel = std::filesystem::relative(m_StartupScene, root, error);
        const auto oldStartupUri = (!error && !oldStartupRel.empty())
            ? ("Project://" + Engine::Unicode::WideToUtf8(oldStartupRel.generic_wstring()))
            : ("Project://" + Engine::Unicode::WideToUtf8(m_StartupScene.filename().generic_wstring()));

        m_StartupScene = Engine::PlatformPath::ResolveUri(nextStartupUri);
        m_AdditionalScenes[0] = oldStartupUri;
    }
    else
    {
        const std::size_t addIndex = m_StartupScene.empty() ? index : (index - 1);
        std::swap(m_AdditionalScenes[addIndex], m_AdditionalScenes[addIndex - 1]);
    }

    m_SceneReferenceIssues.clear();
    m_HasSceneReferenceResult = false;
    SaveSelection();
    return true;
}

bool BuildProfilePanel::MoveSceneDown(std::size_t index)
{
    const auto total = GetTotalSceneCount();
    if (index + 1 >= total)
        return false;

    if (index == 0)
    {
        const auto nextStartupUri = m_AdditionalScenes[0];
        const auto& root = Engine::PlatformPath::GetProjectAssetRoot();
        std::error_code error;
        const auto oldStartupRel = std::filesystem::relative(m_StartupScene, root, error);
        const auto oldStartupUri = (!error && !oldStartupRel.empty())
            ? ("Project://" + Engine::Unicode::WideToUtf8(oldStartupRel.generic_wstring()))
            : ("Project://" + Engine::Unicode::WideToUtf8(m_StartupScene.filename().generic_wstring()));

        m_StartupScene = Engine::PlatformPath::ResolveUri(nextStartupUri);
        m_AdditionalScenes[0] = oldStartupUri;
    }
    else
    {
        const std::size_t addIndex = m_StartupScene.empty() ? index : (index - 1);
        std::swap(m_AdditionalScenes[addIndex], m_AdditionalScenes[addIndex + 1]);
    }

    m_SceneReferenceIssues.clear();
    m_HasSceneReferenceResult = false;
    SaveSelection();
    return true;
}

void BuildProfilePanel::RemoveSceneAt(std::size_t index)
{
    const auto total = GetTotalSceneCount();
    if (index >= total)
        return;

    if (index == 0 && !m_StartupScene.empty())
    {
        if (!m_AdditionalScenes.empty())
        {
            m_StartupScene = Engine::PlatformPath::ResolveUri(m_AdditionalScenes.front());
            m_AdditionalScenes.erase(m_AdditionalScenes.begin());
        }
        else
            m_StartupScene.clear();
    }
    else
    {
        const std::size_t addIndex = m_StartupScene.empty() ? index : (index - 1);
        if (addIndex < m_AdditionalScenes.size())
            m_AdditionalScenes.erase(m_AdditionalScenes.begin() + addIndex);
    }

    m_SceneReferenceIssues.clear();
    m_HasSceneReferenceResult = false;
    SaveSelection();
}

void BuildProfilePanel::SaveSelection()
{
    const auto& root = Engine::PlatformPath::GetProjectAssetRoot();
    std::string scene;
    if (!m_StartupScene.empty())
    {
        std::error_code error;
        const auto rel = std::filesystem::relative(m_StartupScene, root, error);
        if (!error && !rel.empty())
        {
            const auto u8 = rel.generic_u8string();
            scene.assign(u8.begin(), u8.end());
        }
    }

    const auto output = m_OutputDirectory.generic_u8string();

    const BuildProfileWorkspace profile{
        scene, std::string(output.begin(), output.end()),
        m_PackageDirectoryName, m_ProgramName, m_AdditionalScenes, m_AdditionalAssets,
        m_BuildTargetId, m_ShippingBuild
    };
    if (EditorSettingsService::Get().SetBuildProfileWorkspace(profile) != EEditorSettingsSaveStatus::Saved)
    {
        NotificationManager::Get().AddNotification(
            LOCAL("BuildProfile.Title"), LOCAL("BuildProfile.SelectionSaveFailed"), ELogLevel::Warn);
    }
}

void BuildProfilePanel::AddAssetsFromFolder(const std::filesystem::path& folderPath)
{
    using Path = Engine::PlatformPath;
    const auto& assetRoot = Path::GetProjectAssetRoot();
    std::error_code error;
    const auto relativeFolder = std::filesystem::relative(folderPath, assetRoot, error);
    if (error || relativeFolder.empty() || relativeFolder.is_absolute() || *relativeFolder.begin() == L".." ||
        !std::filesystem::is_directory(folderPath, error))
    {
        NotificationManager::Get().AddNotification(
            LOCAL("BuildProfile.Title"), LOCAL("BuildProfile.InvalidAssetFolder"), ELogLevel::Warn);
        return;
    }

    size_t addedCount = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folderPath, error))
    {
        if (error) break;
        if (!entry.is_regular_file(error)) continue;

        const auto relFile = std::filesystem::relative(entry.path(), assetRoot, error);
        if (error || relFile.empty() || relFile.is_absolute() || *relFile.begin() == L"..")
            continue;

        const auto uri = "Project://" + Engine::Unicode::WideToUtf8(relFile.generic_wstring());
        if (std::ranges::find(m_AdditionalAssets, uri) == m_AdditionalAssets.end())
        {
            m_AdditionalAssets.push_back(uri);
            ++addedCount;
        }
    }

    if (addedCount > 0)
    {
        SaveSelection();
        NotificationManager::Get().AddNotification(
            LOCAL("BuildProfile.Title"), LOCAL_FMT("BuildProfile.AdditionalAssetsFolderSuccess", addedCount), ELogLevel::Info);
    }
    else
    {
        NotificationManager::Get().AddNotification(
            LOCAL("BuildProfile.Title"), LOCAL("BuildProfile.NoAssetsFoundInFolder"), ELogLevel::Warn);
    }
}

void BuildProfilePanel::Draw()
{
    if (!m_Open)
        return;

    ImGui::SetNextWindowSize(ImVec2(860.0f, 600.0f), ImGuiCond_FirstUseEver);

    if (BeginPanelWindow(LOCAL_LABEL("BuildProfile.Title").c_str(), m_Open))
    {
        m_Focused = ImGui::IsWindowFocused();
        m_Hovered = ImGui::IsWindowHovered();

        DrawHeaderBar();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const float contentHeight = std::max(1.0f, ImGui::GetContentRegionAvail().y);
        Editor::DrawSidebarLayout("BuildProfileSidebarRegion", "##BuildProfileSidebarSplitter", "BuildProfileContentRegion",
            m_SidebarWidth, contentHeight, 160.0f, 250.0f,
            [this] { DrawSidebar(); },
            [this] { DrawContentArea(); });

        DrawReplacePackageDialog();
    }
    ImGui::End();
}

void BuildProfilePanel::DrawHeaderBar()
{
    using Status = ClientBuildJob::Status;
    const auto& projectRoot = EditorSettingsService::Get().GetProjectRoot();
    const Status buildStatus = m_ClientBuild.GetStatus();
    const bool running = (buildStatus == Status::Running);
    const bool exporting = m_ClientBuild.IsExport();
    const auto totalScenes = GetTotalSceneCount();

    const auto& currentTarget = FindBuildTarget(m_BuildTargetId);
    const bool webToolchainBlocked = currentTarget.IsWebWasm && !m_WebToolchain.IsReadyForWasmBuild();
    const bool canExport = !running && !webToolchainBlocked && !m_StartupScene.empty() && !m_OutputDirectory.empty() &&
        !m_PackageDirectoryName.empty() && !m_ProgramName.empty();

    // 1. 핵심 액션 버튼 줄
    EditorUI::TextButtonOptions buildClientOpt;
    buildClientOpt.Enabled = !running && !webToolchainBlocked;
    if (webToolchainBlocked)
        buildClientOpt.TooltipKey = "BuildProfile.WebToolchainMissingTooltip";
    if (EditorUI::TextButton("BuildClient", "BuildProfile.BuildClient", buildClientOpt))
    {
        m_ClientBuild.Start(projectRoot, std::nullopt, m_ShippingBuild, m_BuildTargetId);
        m_ScrollBuildLogToEnd = true;
        m_BuildLogText.clear();
        m_ActiveCategory = EBuildProfileCategory::BuildLog;
    }

    EditorUI::TextButtonOptions exportOpt;
    exportOpt.SameLine = true;
    exportOpt.Enabled = canExport;
    exportOpt.Style = EditorUI::EButtonStyle::Primary;
    if (webToolchainBlocked)
        exportOpt.TooltipKey = "BuildProfile.WebToolchainMissingTooltip";
    else if (!canExport && !running)
        exportOpt.TooltipKey = "BuildProfile.BuildAndExportTooltipMissing";
    if (EditorUI::TextButton("BuildAndExport", "BuildProfile.BuildAndExport", exportOpt))
    {
        try
        {
            ClientPackageRequest request{ m_StartupScene, m_OutputDirectory, m_PackageDirectoryName, m_ProgramName };
            request.AdditionalScenes = m_AdditionalScenes;
            request.AdditionalAssets = m_AdditionalAssets;
            request.PackAssetsIntoBamPak = m_PackAssetsIntoBamPak;
            request.OnlyReferencedAssets = m_OnlyReferencedAssets;
            request.TargetId = m_BuildTargetId;
            request.Shipping = m_ShippingBuild;
            request.Destination = InspectClientPackageDestination(projectRoot, request);
            if (request.Destination.ExistingPackage)
            {
                m_PendingReplacement = std::move(request);
                ImGui::OpenPopup(LOCAL_LABEL("BuildProfile.ReplacePackageTitle").c_str());
            }
            else
            {
                StartExport(std::move(request));
                m_ActiveCategory = EBuildProfileCategory::BuildLog;
            }
        }
        catch (const std::exception& error)
        {
            m_ClientBuild.SetExportPreparationError(LOCAL("BuildProfile.InvalidPackageDestination") + '\n' + error.what());
            m_BuildLogText.clear();
            m_ScrollBuildLogToEnd = true;
            m_ActiveCategory = EBuildProfileCategory::BuildLog;
        }
    }

    EditorUI::TextButtonOptions checkRefOpt;
    checkRefOpt.SameLine = true;
    checkRefOpt.Enabled = (totalScenes > 0 && !running);
    if (totalScenes == 0)
        checkRefOpt.TooltipKey = "BuildProfile.NoScenesInBuild";
    if (EditorUI::TextButton("HeaderCheckSceneReferences", "BuildProfile.CheckSceneReferences", checkRefOpt))
    {
        m_SceneReferenceIssues.clear();
        if (!m_StartupScene.empty())
        {
            const auto issues = AssetReferenceValidator::ValidateBuildScene(m_StartupScene);
            m_SceneReferenceIssues.insert(m_SceneReferenceIssues.end(), issues.begin(), issues.end());
        }
        for (const auto& uri : m_AdditionalScenes)
        {
            const auto issues = AssetReferenceValidator::ValidateBuildScene(Engine::PlatformPath::ResolveUri(uri));
            m_SceneReferenceIssues.insert(m_SceneReferenceIssues.end(), issues.begin(), issues.end());
        }
        m_HasSceneReferenceResult = true;
        m_ActiveCategory = EBuildProfileCategory::Scenes;
    }

    const auto& exportedDirectory = m_ClientBuild.GetExportedDirectory();
    if (!exportedDirectory.empty())
    {
        EditorUI::TextButtonOptions openFolderOpt;
        openFolderOpt.SameLine = true;
        if (EditorUI::TextButton("HeaderOpenExportFolder", "BuildProfile.OpenExportFolder", openFolderOpt))
        {
            const auto result = ShellExecuteW(nullptr, L"open", exportedDirectory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(result) <= 32)
                EDITOR_LOG_WARN("Could not open exported folder: {}", Engine::Unicode::WideToUtf8(exportedDirectory.wstring()));
        }

        std::error_code siteEc;
        const bool hasWasmHtml = std::filesystem::is_regular_file(exportedDirectory / "Client.html", siteEc);
        const bool hasPreviewHtml = std::filesystem::is_regular_file(exportedDirectory / "index.html", siteEc);
        if (hasWasmHtml || hasPreviewHtml)
        {
            EditorUI::TextButtonOptions serverOpt;
            serverOpt.SameLine = true;
            if (m_LocalServerProcess)
            {
                if (EditorUI::TextButton("HeaderStopLocalServer", "BuildProfile.StopLocalServer", serverOpt))
                    StopLocalWebServer();
            }
            else
            {
                serverOpt.Enabled = m_WebToolchain.HasPython;
                if (EditorUI::TextButton("HeaderStartLocalServer", "BuildProfile.StartLocalServer", serverOpt))
                    StartLocalWebServer(exportedDirectory, hasWasmHtml ? "Client.html" : "index.html");
            }
        }
    }

    // 상태 배지 표시
    ImGui::SameLine();
    switch (buildStatus)
    {
    case Status::Idle:
        if (canExport)
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "[%s]", LOCAL_CSTR("BuildProfile.StatusIdle"));
        else
            ImGui::TextDisabled("[%s]", LOCAL_CSTR("BuildProfile.MissingBuildSettings"));
        break;
    case Status::Running:
        ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "[%s]",
            LOCAL_CSTR(exporting ? "BuildProfile.ExportRunning" : "BuildProfile.BuildRunning"));
        break;
    case Status::Succeeded:
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "[%s]",
            LOCAL_CSTR(exporting ? "BuildProfile.ExportSucceeded" : "BuildProfile.BuildSucceeded"));
        break;
    case Status::Failed:
        ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "[%s]",
            LOCAL_CSTR(exporting ? "BuildProfile.ExportFailed" : "BuildProfile.BuildFailed"));
        break;
    }

    // 2. 핵심 요약 바 (Target, Startup Scene, Output Destination, Executable)
    ImGui::Spacing();
    if (ImGui::BeginTable("##HeaderSummaryTable", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV))
    {
        ImGui::TableSetupColumn(LOCAL_CSTR("BuildProfile.Target"), ImGuiTableColumnFlags_WidthStretch, 0.22f);
        ImGui::TableSetupColumn(LOCAL_CSTR("BuildProfile.StartupScene"), ImGuiTableColumnFlags_WidthStretch, 0.25f);
        ImGui::TableSetupColumn(LOCAL_CSTR("BuildProfile.OutputDirectory"), ImGuiTableColumnFlags_WidthStretch, 0.28f);
        ImGui::TableSetupColumn(LOCAL_CSTR("BuildProfile.PackageExecutablePath"), ImGuiTableColumnFlags_WidthStretch, 0.25f);
        ImGui::TableHeadersRow();

        ImGui::TableNextRow();

        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(LOCAL_CSTR("BuildProfile.WindowsRelease"));

        ImGui::TableSetColumnIndex(1);
        if (m_StartupScene.empty())
            ImGui::TextDisabled("%s", LOCAL_CSTR("EditorCommon.None"));
        else
        {
            const auto sceneName = Engine::Unicode::WideToUtf8(m_StartupScene.filename().wstring());
            ImGui::TextUnformatted(sceneName.c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", Engine::Unicode::WideToUtf8(m_StartupScene.wstring()).c_str());
        }

        ImGui::TableSetColumnIndex(2);
        if (m_OutputDirectory.empty())
            ImGui::TextDisabled("%s", LOCAL_CSTR("EditorCommon.None"));
        else
        {
            const auto dirName = Engine::Unicode::WideToUtf8(m_OutputDirectory.filename().wstring());
            ImGui::TextUnformatted(dirName.empty() ? Engine::Unicode::WideToUtf8(m_OutputDirectory.wstring()).c_str() : dirName.c_str());
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", Engine::Unicode::WideToUtf8(m_OutputDirectory.wstring()).c_str());
        }

        ImGui::TableSetColumnIndex(3);
        if (m_ProgramName.empty())
            ImGui::TextDisabled("%s", LOCAL_CSTR("EditorCommon.None"));
        else
        {
            const auto& activeTarget = FindBuildTarget(m_BuildTargetId);
            const std::string exeName = m_ProgramName + std::string(activeTarget.ExecutableExtension);
            ImGui::TextUnformatted(exeName.c_str());
            if (!m_OutputDirectory.empty() && !m_PackageDirectoryName.empty())
            {
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                {
                    const auto fullExe = Engine::Unicode::WideToUtf8(m_OutputDirectory.generic_wstring()) + "/" +
                        m_PackageDirectoryName + "/" + exeName;
                    ImGui::SetTooltip("%s", fullExe.c_str());
                }
            }
        }

        ImGui::EndTable();
    }
}

void BuildProfilePanel::DrawSidebar()
{
    auto drawCategoryItem = [this](EBuildProfileCategory cat, const char* icon, const char* labelKey, const std::string& badge = "")
    {
        const bool isSelected = (m_ActiveCategory == cat);
        std::string label = std::string(icon) + "  " + LOCAL(labelKey);
        if (!badge.empty())
            label += " " + badge;

        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (isSelected) flags |= ImGuiTreeNodeFlags_Selected;

        ImGui::TreeNodeEx((void*)(intptr_t)cat, flags, "%s", label.c_str());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            m_ActiveCategory = cat;
    };

    // 1. 빌드 설정 그룹 (General, Scenes, Assets, Packaging)
    if (ImGui::TreeNodeEx("SidebarGroupConfiguration", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", LOCAL_CSTR("BuildProfile.GroupConfiguration")))
    {
        drawCategoryItem(EBuildProfileCategory::General, ICON_FA_GEAR, "BuildProfile.CategoryGeneral");

        const size_t sceneCount = GetTotalSceneCount();
        std::string sceneBadge;
        if (sceneCount > 0)
            sceneBadge = "(" + std::to_string(sceneCount) + ")";
        if (m_HasSceneReferenceResult && !m_SceneReferenceIssues.empty())
            sceneBadge += " [!]";
        drawCategoryItem(EBuildProfileCategory::Scenes, ICON_FA_FILM, "BuildProfile.CategoryScenes", sceneBadge);

        const size_t assetCount = m_AdditionalAssets.size();
        std::string assetBadge;
        if (assetCount > 0)
            assetBadge = "(" + std::to_string(assetCount) + ")";
        drawCategoryItem(EBuildProfileCategory::Assets, ICON_FA_FOLDER, "BuildProfile.CategoryAssets", assetBadge);

        std::string pakBadge;
        if (m_PackAssetsIntoBamPak)
            pakBadge = "(BamPak)";
        drawCategoryItem(EBuildProfileCategory::Packaging, ICON_FA_BOX, "BuildProfile.CategoryPackaging", pakBadge);

        ImGui::TreePop();
    }

    // 2. 출력 및 진단 그룹 (Build Log)
    if (ImGui::TreeNodeEx("SidebarGroupOutput", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", LOCAL_CSTR("BuildProfile.GroupOutput")))
    {
        std::string logBadge;
        if (m_ClientBuild.GetStatus() == ClientBuildJob::Status::Running)
            logBadge = "...";
        else if (m_ClientBuild.GetStatus() == ClientBuildJob::Status::Failed)
            logBadge = "[X]";
        else if (m_ClientBuild.GetStatus() == ClientBuildJob::Status::Succeeded)
            logBadge = "[OK]";
        drawCategoryItem(EBuildProfileCategory::BuildLog, ICON_FA_TERMINAL, "BuildProfile.CategoryBuildLog", logBadge);

        ImGui::TreePop();
    }
}

void BuildProfilePanel::DrawContentArea()
{
    switch (m_ActiveCategory)
    {
    case EBuildProfileCategory::General:
        DrawGeneralCategory();
        break;
    case EBuildProfileCategory::Scenes:
        DrawScenesCategory();
        break;
    case EBuildProfileCategory::Assets:
        DrawAssetsCategory();
        break;
    case EBuildProfileCategory::Packaging:
        DrawPackagingCategory();
        break;
    case EBuildProfileCategory::BuildLog:
        DrawBuildLogCategory();
        break;
    default:
        break;
    }
}

void BuildProfilePanel::DrawGeneralCategory()
{
    const bool running = m_ClientBuild.GetStatus() == ClientBuildJob::Status::Running;

    ImGui::TextUnformatted(LOCAL_CSTR("BuildProfile.GeneralSection"));
    ImGui::Separator();
    ImGui::Spacing();

    DrawPackagingOptions();
}

void BuildProfilePanel::DrawScenesCategory()
{
    DrawScenesInBuild();
    ImGui::Spacing();
    DrawSceneReferenceCheck();
}

void BuildProfilePanel::DrawAssetsCategory()
{
    DrawAdditionalAssets();
}

void BuildProfilePanel::DrawPackagingCategory()
{
    const bool running = m_ClientBuild.GetStatus() == ClientBuildJob::Status::Running;

    ImGui::TextUnformatted(LOCAL_CSTR("BuildProfile.PackagingSettings"));
    ImGui::Separator();
    ImGui::Spacing();

    if (EditorUI::BeginPropertyTable("##PackagingOptionsTable"))
    {
        EditorUI::PropertyRow("BuildProfile.Format");
        if (m_PackAssetsIntoBamPak)
            ImGui::Text("%s + .bampak", LOCAL_CSTR("BuildProfile.Folder"));
        else
            ImGui::TextUnformatted(LOCAL_CSTR("BuildProfile.Folder"));

        EditorUI::PropertyLabel(LOCAL_CSTR("BuildProfile.BamPakPackaging"), LOCAL_CSTR("BuildProfile.BamPakPackagingTooltip"));
        EditorUI::PropertyValue();
        ImGui::BeginDisabled(running);
        if (ImGui::Checkbox(LOCAL_LABEL("BuildProfile.BamPakPackagingCheckbox").c_str(), &m_PackAssetsIntoBamPak))
            SaveSelection();
        ImGui::EndDisabled();

        EditorUI::PropertyLabel(LOCAL_CSTR("BuildProfile.ShippingBuild"), LOCAL_CSTR("BuildProfile.ShippingBuildTooltip"));
        EditorUI::PropertyValue();
        ImGui::BeginDisabled(running);
        if (ImGui::Checkbox(LOCAL_LABEL("BuildProfile.ShippingBuildCheckbox").c_str(), &m_ShippingBuild))
            SaveSelection();
        ImGui::EndDisabled();

        EditorUI::PropertyLabel(LOCAL_CSTR("BuildProfile.OnlyReferencedAssets"), LOCAL_CSTR("BuildProfile.OnlyReferencedAssetsTooltip"));
        EditorUI::PropertyValue();
        ImGui::BeginDisabled(running);
        if (ImGui::Checkbox(LOCAL_LABEL("BuildProfile.OnlyReferencedAssetsCheckbox").c_str(), &m_OnlyReferencedAssets))
            SaveSelection();
        ImGui::EndDisabled();

        EditorUI::EndPropertyTable();
    }

    DrawBamPakSummary();
}

void BuildProfilePanel::DrawBuildLogCategory()
{
    using Status = ClientBuildJob::Status;
    const Status status = m_ClientBuild.GetStatus();
    const bool exporting = m_ClientBuild.IsExport();

    switch (status)
    {
    case Status::Idle:
        ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "%s", LOCAL_CSTR("BuildProfile.StatusIdle"));
        break;
    case Status::Running:
        ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "%s",
            LOCAL_CSTR(exporting ? "BuildProfile.ExportRunning" : "BuildProfile.BuildRunning"));
        break;
    case Status::Succeeded:
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "%s",
            LOCAL_CSTR(exporting ? "BuildProfile.ExportSucceeded" : "BuildProfile.BuildSucceeded"));
        break;
    case Status::Failed:
        ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%s",
            LOCAL_CSTR(exporting ? "BuildProfile.ExportFailed" : "BuildProfile.BuildFailed"));
        break;
    }

    const auto& exportedDirectory = m_ClientBuild.GetExportedDirectory();
    if (!exportedDirectory.empty())
    {
        EditorUI::TextButtonOptions openFolderOpt;
        openFolderOpt.SameLine = true;
        if (EditorUI::TextButton("LogOpenExportFolder", "BuildProfile.OpenExportFolder", openFolderOpt))
        {
            const auto result = ShellExecuteW(nullptr, L"open", exportedDirectory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(result) <= 32)
                EDITOR_LOG_WARN("Could not open exported folder: {}", Engine::Unicode::WideToUtf8(exportedDirectory.wstring()));
        }
    }

    EditorUI::TextButtonOptions logActionOpt;
    logActionOpt.SameLine = true;
    logActionOpt.Enabled = !m_BuildLogText.empty();
    if (EditorUI::TextButton("CopyBuildLog", "EditorCommon.Copy", logActionOpt))
        ImGui::SetClipboardText(m_BuildLogText.c_str());

    if (EditorUI::TextButton("ClearBuildLog", "BuildProfile.ClearBuildLog", logActionOpt))
        m_BuildLogText.clear();

    ImGui::Spacing();

    const float rowHeight = ImGui::GetFrameHeightWithSpacing();
    const float defaultHeight = std::max(rowHeight * 10.0f, ImGui::GetContentRegionAvail().y);
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, rowHeight * 5.0f), ImVec2(FLT_MAX, FLT_MAX));

    if (ImGui::BeginChild("##ClientBuildOutput", ImVec2(0.0f, defaultHeight),
        ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY, ImGuiWindowFlags_NoScrollbar))
    {
        if (m_BuildLogText.empty())
        {
            EditorUI::EmptyState("BuildProfile.NoBuildOutput");
        }
        else
        {
            constexpr const char* logId = "##BuildLogText";
            const ImGuiID textId = ImGui::GetID(logId);
            const auto& children = ImGui::GetCurrentWindow()->DC.ChildWindows;
            ImGui::InputTextMultiline(logId, &m_BuildLogText, ImGui::GetContentRegionAvail(),
                ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_WordWrap);

            if (m_ScrollBuildLogToEnd && !ImGui::IsItemActive() && !children.empty() &&
                children.back()->ChildId == textId)
            {
                ImGui::SetScrollY(children.back(), FLT_MAX);
                m_ScrollBuildLogToEnd = false;
            }
        }
    }
    ImGui::EndChild();
}

void BuildProfilePanel::DrawScenesInBuild()
{
    const bool running = m_ClientBuild.GetStatus() == ClientBuildJob::Status::Running;

    ImGui::TextUnformatted(LOCAL_CSTR("BuildProfile.ScenesInBuild"));

    EditorUI::TextButtonOptions addCurrentOpt;
    addCurrentOpt.SameLine = true;
    addCurrentOpt.Enabled = !running;
    addCurrentOpt.TooltipKey = "BuildProfile.AddCurrentSceneTooltip";
    if (EditorUI::TextButton("AddCurrentScene", "BuildProfile.AddCurrentScene", addCurrentOpt))
    {
        const auto* document = Application::Get().GetSceneDocument();
        if (PIEManager::Get().IsEditing() && document && !document->GetPath().empty() && !document->HasUnsavedChanges())
            AddScene(document->GetPath());
        else
            NotificationManager::Get().AddNotification(
                LOCAL("BuildProfile.Title"), LOCAL("BuildProfile.SaveCurrentSceneFirst"), ELogLevel::Warn);
    }

    EditorUI::TextButtonOptions addSceneOpt;
    addSceneOpt.SameLine = true;
    addSceneOpt.Enabled = !running;
    if (EditorUI::TextButton("AddSceneFile", "BuildProfile.AddSceneFile", addSceneOpt))
    {
        std::wstring selectedPath;
        const auto scenesDirectory = Engine::PlatformPath::GetProjectAssetRoot() / "Scenes";
        const vector<FileDialogFilter> filters = {
            { Engine::Unicode::Utf8ToWide(LOCAL("BuildProfile.SceneFiles")), L"*.bamscene.json" }
        };

        if (FileDialogs::OpenFileDialog(selectedPath, filters, scenesDirectory.wstring(), "BuildProfile.AddScene"))
            AddScene(selectedPath);
    }

    const auto totalScenes = GetTotalSceneCount();
    const float rowHeight = ImGui::GetFrameHeightWithSpacing();
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, rowHeight * 5.0f), ImVec2(FLT_MAX, FLT_MAX));
    if (ImGui::BeginChild("##ScenesInBuildChild", ImVec2(0.0f, rowHeight * 12.0f),
        ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeY, ImGuiWindowFlags_NoScrollbar))
    {
        if (totalScenes == 0)
        {
            EditorUI::EmptyState("BuildProfile.NoScenesInBuild");
        }
        else
        {
            const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders |
                ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingFixedFit |
                ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;
            const auto indexHeader = LOCAL("BuildProfile.SceneIndex");
            const auto startupHeader = LOCAL("BuildProfile.StartupScene");
            const auto orderHeader = LOCAL("BuildProfile.SceneOrder");
            const auto removeHeader = LOCAL("BuildProfile.RemoveEntry");
            const float nameWidth = ImGui::GetFontSize() * 9.0f;
            const float minPathWidth = ImGui::GetFontSize() * 16.0f;
            const float orderButtonsWidth = EditorUI::GetIconButtonSize(ICON_FA_ARROW_UP, true).x +
                EditorUI::GetIconButtonSize(ICON_FA_ARROW_DOWN, true).x +
                ImGui::GetStyle().ItemSpacing.x;
            const float orderWidth = std::max(orderButtonsWidth, ImGui::CalcTextSize(orderHeader.c_str()).x);
            const float removeWidth = std::max(EditorUI::GetIconButtonSize(ICON_FA_TRASH, true).x,
                ImGui::CalcTextSize(removeHeader.c_str()).x);
            const float minTableWidth = ImGui::CalcTextSize(indexHeader.c_str()).x + ImGui::CalcTextSize(startupHeader.c_str()).x +
                nameWidth + minPathWidth + orderWidth + removeWidth + 12.0f * ImGui::GetStyle().CellPadding.x;
            const ImVec2 tableSize = ImGui::GetContentRegionAvail();
            const float innerWidth = std::max(tableSize.x - ImGui::GetStyle().ScrollbarSize, minTableWidth);
            if (ImGui::BeginTable("##ScenesTable", 6, tableFlags, tableSize, innerWidth))
            {
                ImGui::TableSetupColumn(indexHeader.c_str(), ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn(startupHeader.c_str(), ImGuiTableColumnFlags_WidthFixed);
                ImGui::TableSetupColumn(LOCAL_CSTR("EditorCommon.Name"), ImGuiTableColumnFlags_WidthFixed, nameWidth);
                ImGui::TableSetupColumn(LOCAL_CSTR("EditorCommon.Path"), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn(orderHeader.c_str(), ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, orderWidth);
                ImGui::TableSetupColumn(removeHeader.c_str(), ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, removeWidth);
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableHeadersRow();

                for (size_t i = 0; i < totalScenes; ++i)
                {
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();

                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("%zu", i);

                    ImGui::TableSetColumnIndex(1);
                    if (i == 0)
                    {
                        ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "[%s]", LOCAL_CSTR("BuildProfile.StartupSceneBadge"));
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                            ImGui::SetTooltip("%s", LOCAL_CSTR("BuildProfile.StartupSceneTooltip"));
                    }

                    const auto uri = GetSceneUriAt(i);
                    const auto filenameStart = uri.find_last_of("/\\");
                    auto name = uri.substr(filenameStart == std::string::npos ? 0 : filenameStart + 1);
                    constexpr std::string_view sceneSuffix = ".bamscene.json";
                    if (name.ends_with(sceneSuffix))
                        name.resize(name.size() - sceneSuffix.size());

                    ImGui::TableSetColumnIndex(2);
                    EditorUI::TextEllipsis(name.c_str());

                    ImGui::TableSetColumnIndex(3);
                    EditorUI::TextEllipsis(uri.c_str());

                    ImGui::TableSetColumnIndex(4);
                    ImGui::BeginDisabled(running);

                    const bool canMoveUp = (i > 0);
                    if (EditorUI::SmallIconButton("MoveUp", ICON_FA_ARROW_UP, "EditorCommon.MoveUp", canMoveUp))
                    {
                        MoveSceneUp(i);
                        ImGui::EndDisabled();
                        ImGui::PopID();
                        break;
                    }

                    ImGui::SameLine();
                    const bool canMoveDown = (i + 1 < totalScenes);
                    if (EditorUI::SmallIconButton("MoveDown", ICON_FA_ARROW_DOWN, "EditorCommon.MoveDown", canMoveDown))
                    {
                        MoveSceneDown(i);
                        ImGui::EndDisabled();
                        ImGui::PopID();
                        break;
                    }

                    ImGui::TableSetColumnIndex(5);
                    if (EditorUI::SmallIconButton("RemoveScene", ICON_FA_TRASH, "BuildProfile.RemoveEntry"))
                    {
                        RemoveSceneAt(i);
                        ImGui::EndDisabled();
                        ImGui::PopID();
                        break;
                    }

                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
    }
    ImGui::EndChild();
}

void BuildProfilePanel::DrawPackagingOptions()
{
    const bool running = m_ClientBuild.GetStatus() == ClientBuildJob::Status::Running;

    if (EditorUI::BeginPropertyTable("##PackagingOptions"))
    {
        EditorUI::PropertyRow("BuildProfile.Target");
        ImGui::BeginDisabled(running);
        const auto& currentTarget = FindBuildTarget(m_BuildTargetId);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##BuildTargetCombo", LOCAL_CSTR(std::string(currentTarget.LocaleKey).c_str())))
        {
            for (const auto& target : GetAllBuildTargets())
            {
                const bool selected = (target.Id == m_BuildTargetId);
                ImGui::BeginDisabled(!target.IsSupportedOnCurrentHost);
                std::string label = LOCAL(std::string(target.LocaleKey).c_str());
                if (!target.IsSupportedOnCurrentHost)
                    label += " (" + LOCAL("BuildProfile.TargetUnsupported") + ")";
                if (ImGui::Selectable(label.c_str(), selected))
                {
                    m_BuildTargetId = std::string(target.Id);
                    if (target.IsWebWasm) RefreshWebToolchain();
                    SaveSelection();
                }
                if (selected)
                    ImGui::SetItemDefaultFocus();
                ImGui::EndDisabled();
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();

        if (currentTarget.IsWebWasm)
        {
            EditorUI::PropertyRow("BuildProfile.WebToolchain");
            auto drawToolBadge = [](const char* name, bool ok)
            {
                if (ok)
                    ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "%s", LOCAL_FMT("BuildProfile.WebToolchainReady", name).c_str());
                else
                    ImGui::TextColored(ImVec4(0.95f, 0.42f, 0.35f, 1.0f), "%s", LOCAL_FMT("BuildProfile.WebToolchainMissing", name).c_str());
            };
            drawToolBadge("emcc (EMSDK)", m_WebToolchain.HasEmscripten);
            ImGui::SameLine();
            drawToolBadge("ReflectionGenerator", m_WebToolchain.HasReflectionGenerator);
            drawToolBadge("slangc", m_WebToolchain.HasSlang);
            ImGui::SameLine();
            drawToolBadge("python", m_WebToolchain.HasPython);
            if (!m_WebToolchain.IsReadyForWasmBuild())
            {
                ImGui::TextColored(ImVec4(0.95f, 0.42f, 0.35f, 1.0f), "%s", LOCAL_CSTR("BuildProfile.WebToolchainMissingTooltip"));
            }
            if (m_LocalServerProcess)
            {
                ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "%s", LOCAL_CSTR("BuildProfile.LocalServerRunning"));
            }
        }

        EditorUI::PropertyRow("BuildProfile.RenderPipelineProfile");
        const auto& profile = EditorSettingsService::Get().GetProjectSettings().RenderPipelineProfilePath;
        ImGui::TextWrapped("%s", profile.empty() ? LOCAL_CSTR("EditorCommon.None") : profile.c_str());

        EditorUI::PropertyRow("BuildProfile.OutputDirectory");
        EditorUI::TextButtonOptions browseOpt;
        browseOpt.Enabled = !running;
        if (EditorUI::TextButton("BrowseOutputDirectory", "Settings.BrowseFolder", browseOpt))
        {
            std::wstring selectedPath;
            if (FileDialogs::OpenFolderDialog(selectedPath, m_OutputDirectory.wstring(), "BuildProfile.OutputFolder"))
            {
                m_OutputDirectory = selectedPath;
                SaveSelection();
            }
        }
        if (m_OutputDirectory.empty())
            ImGui::TextUnformatted(LOCAL_CSTR("EditorCommon.None"));
        else
            ImGui::TextWrapped("%s", Engine::Unicode::WideToUtf8(m_OutputDirectory.wstring()).c_str());

        EditorUI::PropertyRow("BuildProfile.ProgramName");
        ImGui::BeginDisabled(running);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText("##ProgramName", &m_ProgramName);
        if (ImGui::IsItemDeactivatedAfterEdit())
            SaveSelection();
        ImGui::EndDisabled();

        EditorUI::PropertyRow("BuildProfile.PackageDirectoryName");
        ImGui::BeginDisabled(running);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText("##PackageDirectoryName", &m_PackageDirectoryName);
        if (ImGui::IsItemDeactivatedAfterEdit())
            SaveSelection();
        ImGui::EndDisabled();

        EditorUI::PropertyRow("BuildProfile.PackageExecutablePath");
        if (m_OutputDirectory.empty() || m_PackageDirectoryName.empty() || m_ProgramName.empty())
            ImGui::TextUnformatted(LOCAL_CSTR("EditorCommon.None"));
        else
        {
            const auto output = Engine::Unicode::WideToUtf8(m_OutputDirectory.generic_wstring()) + "/" +
                m_PackageDirectoryName + "/" + m_ProgramName + ".exe";
            ImGui::TextWrapped("%s", output.c_str());
        }

        EditorUI::EndPropertyTable();
    }
}

void BuildProfilePanel::DrawAdditionalAssets()
{
    const bool running = m_ClientBuild.GetStatus() == ClientBuildJob::Status::Running;
    const auto totalAssets = m_AdditionalAssets.size();

    ImGui::TextUnformatted(LOCAL_CSTR("BuildProfile.AdditionalAssets"));

    EditorUI::TextButtonOptions assetBtnOpt;
    assetBtnOpt.SameLine = true;
    assetBtnOpt.Enabled = !running;

    if (EditorUI::TextButton("AddAssetFile", "BuildProfile.AddAssetFile", assetBtnOpt))
    {
        using Path = Engine::PlatformPath;
        const auto& assetRoot = Path::GetProjectAssetRoot();
        const vector<FileDialogFilter> filters = {
            { Engine::Unicode::Utf8ToWide(LOCAL("BuildProfile.AllFiles")), L"*.*" }
        };
        std::wstring selected;
        if (FileDialogs::OpenFileDialog(selected, filters, assetRoot.wstring(), "BuildProfile.AddAsset"))
        {
            std::error_code error;
            const auto relative = std::filesystem::relative(selected, assetRoot, error);
            const bool valid = !error && !relative.empty() && !relative.is_absolute() && *relative.begin() != L".." &&
                std::filesystem::is_regular_file(selected, error);
            if (valid)
            {
                const auto uri = "Project://" + Engine::Unicode::WideToUtf8(relative.generic_wstring());
                if (std::ranges::find(m_AdditionalAssets, uri) == m_AdditionalAssets.end())
                {
                    m_AdditionalAssets.push_back(uri);
                    SaveSelection();
                }
            }
            else
            {
                NotificationManager::Get().AddNotification(
                    LOCAL("BuildProfile.Title"), LOCAL("BuildProfile.InvalidAdditionalAsset"), ELogLevel::Warn);
            }
        }
    }

    if (EditorUI::TextButton("AddAssetFolder", "BuildProfile.AddAssetFolder", assetBtnOpt))
    {
        using Path = Engine::PlatformPath;
        const auto& assetRoot = Path::GetProjectAssetRoot();
        std::wstring selectedFolder;
        if (FileDialogs::OpenFolderDialog(selectedFolder, assetRoot.wstring(), "BuildProfile.AddFolder"))
            AddAssetsFromFolder(selectedFolder);
    }

    if (totalAssets > 0)
    {
        EditorUI::TextButtonOptions clearAssetsOpt = assetBtnOpt;
        clearAssetsOpt.Style = EditorUI::EButtonStyle::Danger;
        if (EditorUI::TextButton("ClearAllAssets", "BuildProfile.ClearAllAssets", clearAssetsOpt))
        {
            m_AdditionalAssets.clear();
            SaveSelection();
        }
    }

    if (totalAssets > 0)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)", LOCAL_FMT("BuildProfile.AssetCount", totalAssets).c_str());
    }

    const float childHeight = totalAssets == 0 ? 80.0f : std::min(220.0f, std::max(80.0f, totalAssets * 28.0f + 32.0f));
    if (ImGui::BeginChild("##AdditionalAssetsChild", ImVec2(0.0f, childHeight), ImGuiChildFlags_Borders))
    {
        if (totalAssets == 0)
        {
            EditorUI::EmptyState("BuildProfile.NoAdditionalAssets");
        }
        else
        {
            const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY;
            if (ImGui::BeginTable("##AssetsTable", 2, tableFlags))
            {
                ImGui::TableSetupColumn(LOCAL_CSTR("BuildProfile.AdditionalAssets"), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed, 36.0f);
                ImGui::TableHeadersRow();

                for (size_t i = 0; i < m_AdditionalAssets.size(); ++i)
                {
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();

                    ImGui::TableSetColumnIndex(0);
                    EditorUI::TextEllipsis(m_AdditionalAssets[i].c_str());

                    ImGui::TableSetColumnIndex(1);
                    ImGui::BeginDisabled(running);
                    if (EditorUI::SmallIconButton("RemoveAsset", ICON_FA_TRASH, "BuildProfile.RemoveEntry"))
                    {
                        m_AdditionalAssets.erase(m_AdditionalAssets.begin() + i);
                        SaveSelection();
                        ImGui::EndDisabled();
                        ImGui::PopID();
                        break;
                    }
                    ImGui::EndDisabled();

                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
    }
    ImGui::EndChild();
}

void BuildProfilePanel::DrawSceneReferenceCheck()
{
    const bool running = m_ClientBuild.GetStatus() == ClientBuildJob::Status::Running;
    const auto totalScenes = GetTotalSceneCount();

    EditorUI::TextButtonOptions checkRefOpt;
    checkRefOpt.Enabled = (totalScenes > 0 && !running);
    if (totalScenes == 0)
        checkRefOpt.TooltipKey = "BuildProfile.NoScenesInBuild";
    if (EditorUI::TextButton("CheckSceneReferences", "BuildProfile.CheckSceneReferences", checkRefOpt))
    {
        m_SceneReferenceIssues.clear();
        if (!m_StartupScene.empty())
        {
            const auto issues = AssetReferenceValidator::ValidateBuildScene(m_StartupScene);
            m_SceneReferenceIssues.insert(m_SceneReferenceIssues.end(), issues.begin(), issues.end());
        }
        for (const auto& uri : m_AdditionalScenes)
        {
            const auto issues = AssetReferenceValidator::ValidateBuildScene(Engine::PlatformPath::ResolveUri(uri));
            m_SceneReferenceIssues.insert(m_SceneReferenceIssues.end(), issues.begin(), issues.end());
        }
        m_HasSceneReferenceResult = true;
    }

    if (!m_HasSceneReferenceResult)
        return;

    if (m_SceneReferenceIssues.empty())
    {
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "%s", LOCAL_CSTR("BuildProfile.SceneReferencesPassed"));
        return;
    }

    ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%s",
        LOCAL_FMT("BuildProfile.SceneReferenceIssueCount", m_SceneReferenceIssues.size()).c_str());
    const f32 issueListHeight = ImGui::GetTextLineHeightWithSpacing() * 10.0f;
    if (ImGui::BeginChild("##SceneReferenceIssuesChild", ImVec2(0.0f, issueListHeight), ImGuiChildFlags_Borders))
    {
        for (const auto& issue : m_SceneReferenceIssues)
        {
            using Issue = EAssetReferenceIssueType;

            const char* reasonKey = "BuildProfile.ReferenceMissing";
            if (issue.IssueType == Issue::ExternalAbsolutePath)
                reasonKey = "BuildProfile.ReferenceAbsolute";
            else if (issue.IssueType == Issue::UnreadableDocument)
                reasonKey = "BuildProfile.ReferenceUnreadable";
            else if (issue.IssueType == Issue::OutsideRuntimeRoots)
                reasonKey = "BuildProfile.ReferenceOutsideRoots";
            else if (issue.IssueType == Issue::InvalidAssetId)
                reasonKey = "BuildProfile.ReferenceInvalidAssetId";
            else if (issue.IssueType == Issue::AssetIdNotFound)
                reasonKey = "BuildProfile.ReferenceAssetIdNotFound";
            else if (issue.IssueType == Issue::DuplicateAssetId)
                reasonKey = "BuildProfile.ReferenceDuplicateAssetId";
            else if (issue.IssueType == Issue::AssetIdIndexNotReady)
                reasonKey = "BuildProfile.ReferenceAssetIdIndexNotReady";

            ImGui::BulletText("%s", LOCAL_CSTR(reasonKey));
            ImGui::TextWrapped("%s", Engine::Unicode::WideToUtf8(issue.SourceFile.wstring()).c_str());
            if (!issue.TargetReference.empty())
                ImGui::TextWrapped("  -> %s", issue.TargetReference.c_str());
        }
    }
    ImGui::EndChild();
}

void BuildProfilePanel::Update(f32)
{
    m_ClientBuild.Update();
    if (m_ClientBuild.GetStatus() == ClientBuildJob::Status::Succeeded)
    {
        const auto& exportedDir = m_ClientBuild.GetExportedDirectory();
        if (!exportedDir.empty() && m_LastPakSummaryDirectory != exportedDir)
        {
            m_LastPakSummaryDirectory = exportedDir;
            m_LastPakSummary = ReadClientPackageManifestSummary(exportedDir);
        }
    }

    const auto& output = m_ClientBuild.GetOutput();
    if (m_BuildLogText.size() != output.size())
    {
        m_BuildLogText = output;
        m_ScrollBuildLogToEnd = true;
    }
}

void BuildProfilePanel::DrawBamPakSummary() const
{
    if (!m_LastPakSummary.has_value())
        return;

    const auto& manifest = *m_LastPakSummary;
    std::uint64_t totalEntries = 0;
    std::uint64_t totalBytes = 0;
    for (const auto& pak : manifest.Paks)
    {
        totalEntries += pak.EntryCount;
        totalBytes += pak.ByteSize;
    }

    ImGui::Spacing();
    if (EditorUI::BeginPropertyTable("##BamPakSummary"))
    {
        EditorUI::PropertyRow("BuildProfile.BamPakSummary");
        ImGui::TextUnformatted(LOCAL_FMT("BuildProfile.BamPakSummaryValue",
            manifest.Paks.size(),
            static_cast<unsigned long long>(totalEntries),
            static_cast<unsigned long long>(totalBytes)).c_str());

        EditorUI::PropertyRow("BuildProfile.IntegrityCheck");
        if (manifest.IntegrityVerified)
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "%s", LOCAL_CSTR("BuildProfile.IntegrityVerified"));
        else
            ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%s", LOCAL_CSTR("BuildProfile.IntegrityFailed"));

        for (const auto& pak : manifest.Paks)
        {
            EditorUI::PropertyLabel(pak.Path.c_str());
            EditorUI::PropertyValue();
            ImGui::TextUnformatted(LOCAL_FMT("BuildProfile.BamPakArchiveSummary",
                pak.EntryCount, pak.ByteSize, pak.Hash64).c_str());
        }

        if (!manifest.DirectFileExceptions.empty())
        {
            EditorUI::PropertyRow("BuildProfile.DirectFileExceptions");
            ImGui::TextUnformatted(LOCAL_FMT("BuildProfile.DirectFileExceptionsValue",
                manifest.DirectFileExceptions.size()).c_str());
        }

        EditorUI::EndPropertyTable();
    }
}

void BuildProfilePanel::StartExport(ClientPackageRequest request)
{
    const auto& settings = EditorSettingsService::Get();
    m_LastPakSummary.reset();
    m_LastPakSummaryDirectory.clear();
    m_ClientBuild.Start(settings.GetProjectRoot(), std::move(request), m_ShippingBuild, m_BuildTargetId);
    m_ScrollBuildLogToEnd = true;
    m_BuildLogText.clear();
}

void BuildProfilePanel::DrawReplacePackageDialog()
{
    const auto title = LOCAL_LABEL("BuildProfile.ReplacePackageTitle");
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;

    if (m_PendingReplacement)
    {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 34.f * ImGui::GetFontSize());
        ImGui::TextWrapped("%s", LOCAL_CSTR("BuildProfile.ReplacePackageMessage"));
        const auto path = Engine::Unicode::WideToUtf8(m_PendingReplacement->Destination.Directory.wstring());
        ImGui::TextWrapped("%s", path.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Separator();

        const EditorUI::DialogAction actions[] = {
            { "EditorCommon.Cancel" }, { "BuildProfile.ReplacePackage", true, true }
        };
        const int action = EditorUI::DialogButtonBar("ReplacePackageActions", actions, IM_ARRAYSIZE(actions));
        if (action >= 0)
        {
            if (action == 1)
                StartExport(std::move(*m_PendingReplacement));
            m_PendingReplacement.reset();
            ImGui::CloseCurrentPopup();
        }
    }
    else
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void BuildProfilePanel::RefreshWebToolchain()
{
    m_WebToolchain = DetectWebToolchain(Engine::PlatformPath::GetEngineRoot());
}

void BuildProfilePanel::StartLocalWebServer(const std::filesystem::path& siteDir, const char* entryHtml)
{
    StopLocalWebServer();

    const std::string portStr = std::to_string(m_LocalServerPort);
    const std::string dirStr = Engine::Unicode::WideToUtf8(siteDir.wstring());
    const bool hasPython = SearchPathW(nullptr, L"python.exe", nullptr, 0, nullptr, nullptr) > 0;
    const char* exe = hasPython ? "python" : "py";
    const char* args[] = { exe, "-m", "http.server", portStr.c_str(), "--bind", "127.0.0.1", "--directory", dirStr.c_str(), nullptr };

    const SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) return;
    const bool ok = SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args)
        && SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
    m_LocalServerProcess = ok ? SDL_CreateProcessWithProperties(props) : nullptr;
    SDL_DestroyProperties(props);

    if (!m_LocalServerProcess)
    {
        EDITOR_LOG_WARN("Failed to start local web server: {}", SDL_GetError());
        return;
    }

    m_LocalServerDirectory = siteDir;
    const std::wstring url = L"http://127.0.0.1:" + std::to_wstring(m_LocalServerPort) + L"/" + Engine::Unicode::Utf8ToWide(entryHtml);
    (void)ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void BuildProfilePanel::StopLocalWebServer()
{
    if (m_LocalServerProcess)
    {
        SDL_KillProcess(m_LocalServerProcess, true);
        SDL_DestroyProcess(m_LocalServerProcess);
        m_LocalServerProcess = nullptr;
    }
    m_LocalServerDirectory.clear();
}

END
