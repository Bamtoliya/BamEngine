#include "ProjectSettingsWidget.h"
#include "EditorSettingsService.h"
#include "FileDialogs.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "LocalizationManager.h"
#include "EditorUI.h"
#include "RaytracedShadowModeUI.h"
#include "AmbientOcclusionModeUI.h"
#include "AssetHotReloadManager.h"
#include "HotReloadManager.h"
#include "PlatformPath.h"
#include "ResourceStreamer.h"

namespace
{
    void DrawProjectLocalization()
    {
        if (!ImGui::CollapsingHeader(LOCAL_LABEL("Settings.ProjectLocale").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
            return;

        const auto uri = Engine::Unicode::WideToUtf8(Engine::LocalizationManager::ProjectCatalogDirectory);
        ImGui::TextWrapped("%s", LOCAL_FMT("Settings.ProjectLocaleHelp", uri).c_str());
        if (!Engine::LocalizationManager::IsCreated() || !Editor::HotReloadManager::IsCreated())
            return;

        auto& locale = Engine::LocalizationManager::Get();
        const auto& files = locale.GetProjectCatalogFiles();
        if (files.empty())
            ImGui::TextWrapped("%s", LOCAL_CSTR("Settings.ProjectLocaleEmpty"));
        else
        {
            for (const auto& file : files)
            {
                ImGui::Bullet();
                ImGui::TextWrapped("%s", Engine::Unicode::WideToUtf8(file.filename().wstring()).c_str());
            }
        }

        auto& reloader = Editor::HotReloadManager::Get().GetAssetReloader();
        EditorUI::ToolbarLayout actions;
        if (actions.Button("ImportProjectLocale", ICON_FA_FILE_IMPORT, "Settings.ProjectLocaleImport"))
        {
            std::wstring path;
            const auto catalogDirectory = Engine::PlatformPath::ResolveUri(Engine::LocalizationManager::ProjectCatalogDirectory);
            const vector<FileDialogFilter> filters = {
                { Engine::Unicode::Utf8ToWide(LOCAL("Settings.ProjectLocaleFiles")), L"*.csv;*.json" }
            };
            if (FileDialogs::OpenFileDialog(path, filters, catalogDirectory.wstring(), "Settings.ProjectLocaleImport"))
                reloader.RequestProjectLocalizationImport(std::filesystem::path(path));
        }
        if (actions.Button("ReloadProjectLocale", ICON_FA_ROTATE, "Settings.ProjectLocaleReload"))
            reloader.RequestProjectLocalizationReload();
    }
}

void ProjectSettingsWidget::ReloadDraft(const EditorSettingsService& settings)
{
    const auto& project = settings.GetProjectSettings();
    m_DraftProjectName = project.ProjectName;
    m_DraftStartupScenePath = project.StartupScenePath;
    m_DraftAssetDirectory = project.AssetDirectory;
    m_DraftShaderSourceDirectory = project.ShaderSourceDirectory;
    m_DraftRaytracedShadow = project.RaytracedShadowMode;
    m_DraftRaytracedReflection = project.RaytracedReflectionMode;
    m_DraftTemporalAA = project.TemporalAAMode;
    m_DraftAmbientOcclusion = project.AmbientOcclusionMode;
    m_DraftProbeGI = project.ProbeGIMode;
    m_DraftStreamingBudget = project.ResourceStreamingBudgetMB;
    m_DraftMeshToParticlesMaxParticles = project.MeshToParticlesMaxParticles;
    m_DraftMeshToParticlesMaxConcurrent = project.MeshToParticlesMaxConcurrent;
    m_DraftParticleMaxCpuParticles = project.ParticleMaxCpuParticles;
    m_DraftParticleSimulationDistance = project.ParticleSimulationDistance;
    m_Dirty = false;
}

void ProjectSettingsWidget::Apply(EditorSettingsService& settings)
{
    if (!m_Dirty) return;

    auto project = settings.GetProjectSettings();
    project.ProjectName = m_DraftProjectName;
    project.StartupScenePath = m_DraftStartupScenePath;
    project.AssetDirectory = m_DraftAssetDirectory;
    project.ShaderSourceDirectory = m_DraftShaderSourceDirectory;
    project.RaytracedShadowMode = m_DraftRaytracedShadow;
    project.RaytracedReflectionMode = m_DraftRaytracedReflection;
    project.TemporalAAMode = m_DraftTemporalAA;
    project.AmbientOcclusionMode = m_DraftAmbientOcclusion;
    project.ProbeGIMode = m_DraftProbeGI;
    project.ResourceStreamingBudgetMB = m_DraftStreamingBudget;
    project.MeshToParticlesMaxParticles = m_DraftMeshToParticlesMaxParticles;
    project.MeshToParticlesMaxConcurrent = m_DraftMeshToParticlesMaxConcurrent;
    project.ParticleMaxCpuParticles = m_DraftParticleMaxCpuParticles;
    project.ParticleSimulationDistance = m_DraftParticleSimulationDistance;

    const auto result = settings.SaveProjectSettings(project);
    if (result == EEditorSettingsSaveStatus::Saved)
        m_Dirty = false;
    ImGuiManager::Get().NotifySettingsChange({ result == EEditorSettingsSaveStatus::Saved, result });
}

void ProjectSettingsWidget::Draw(const EditorSettingsService& settings)
{
    ImGui::TextUnformatted(LOCAL_CSTR("Settings.CategoryProjectSettings"));
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::CollapsingHeader(LOCAL_LABEL("Settings.ProjectMetadata").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        DrawMetadata(settings);

    DrawRendering();
    DrawProjectLocalization();
}

void ProjectSettingsWidget::DrawRendering()
{
    if (ImGui::CollapsingHeader(LOCAL_LABEL("GraphicsSettings.SectionAntiAliasing").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (EditorUI::BeginPropertyTable("##ProjectAntiAliasingTable"))
        {
            EditorUI::PropertyRow("GraphicsSettings.TemporalAA");
            m_Dirty |= DrawRaytracedShadowModeCombo("###ProjectTemporalAA", m_DraftTemporalAA, "GraphicsSettings.TemporalAAHint");
            EditorUI::EndPropertyTable();
        }
        ImGui::Spacing();
    }

    if (ImGui::CollapsingHeader(LOCAL_LABEL("GraphicsSettings.SectionLighting").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (EditorUI::BeginPropertyTable("##ProjectLightingTable"))
        {
            EditorUI::PropertyRow("GraphicsSettings.AmbientOcclusion");
            m_Dirty |= DrawAmbientOcclusionModeCombo("###ProjectAmbientOcclusion", m_DraftAmbientOcclusion);
            EditorUI::EndPropertyTable();
        }
        ImGui::Spacing();
    }

    if (ImGui::CollapsingHeader(LOCAL_LABEL("GraphicsSettings.SectionRaytracing").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (EditorUI::BeginPropertyTable("##ProjectRaytracingTable"))
        {
            EditorUI::PropertyRow("GraphicsSettings.RaytracedShadow");
            m_Dirty |= DrawRaytracedShadowModeCombo("###ProjectRaytracedShadow", m_DraftRaytracedShadow);
            EditorUI::PropertyRow("GraphicsSettings.RaytracedReflection");
            m_Dirty |= DrawRaytracedShadowModeCombo("###ProjectRaytracedReflection", m_DraftRaytracedReflection, "GraphicsSettings.RaytracedReflectionHint");
            EditorUI::PropertyRow("GraphicsSettings.ProbeGI");
            m_Dirty |= DrawRaytracedShadowModeCombo("###ProjectProbeGI", m_DraftProbeGI, "GraphicsSettings.ProbeGIHint");
            EditorUI::EndPropertyTable();
        }
        ImGui::Spacing();
    }

    if (ImGui::CollapsingHeader(LOCAL_LABEL("GraphicsSettings.SectionStreaming").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (EditorUI::BeginPropertyTable("##ProjectStreamingTable"))
        {
            constexpr int32 minBudget = static_cast<int32>(Engine::ResourceStreamer::MinBudgetMB);
            constexpr int32 maxBudget = static_cast<int32>(Engine::ResourceStreamer::MaxBudgetMB);
            EditorUI::PropertyRow("GraphicsSettings.StreamingBudget");
            m_Dirty |= ImGui::DragInt("###ProjectStreamingBudget", &m_DraftStreamingBudget, 8.0f, minBudget, maxBudget, "%d MB", ImGuiSliderFlags_AlwaysClamp);
            EditorUI::EndPropertyTable();
        }
        ImGui::TextWrapped("%s", LOCAL_CSTR("GraphicsSettings.StreamingBudgetHint"));
        ImGui::Spacing();
    }

    if (ImGui::CollapsingHeader(LOCAL_LABEL("GraphicsSettings.SectionMeshToParticles").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (EditorUI::BeginPropertyTable("##ProjectMeshToParticlesTable"))
        {
            EditorUI::PropertyRow("GraphicsSettings.MeshToParticlesMaxParticles");
            m_Dirty |= ImGui::DragInt("###ProjectMeshToParticlesMaxParticles", &m_DraftMeshToParticlesMaxParticles, 100.0f, 0, 1000000, "%d", ImGuiSliderFlags_AlwaysClamp);
            EditorUI::PropertyRow("GraphicsSettings.MeshToParticlesMaxConcurrent");
            m_Dirty |= ImGui::DragInt("###ProjectMeshToParticlesMaxConcurrent", &m_DraftMeshToParticlesMaxConcurrent, 0.1f, 0, 256, "%d", ImGuiSliderFlags_AlwaysClamp);
            EditorUI::EndPropertyTable();
        }
        ImGui::TextWrapped("%s", LOCAL_CSTR("GraphicsSettings.MeshToParticlesBudgetHint"));
        ImGui::Spacing();
    }

    if (ImGui::CollapsingHeader(LOCAL_LABEL("GraphicsSettings.SectionParticleBudget").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (EditorUI::BeginPropertyTable("##ProjectParticleBudgetTable"))
        {
            EditorUI::PropertyRow("GraphicsSettings.ParticleMaxCpuParticles");
            m_Dirty |= ImGui::DragInt("###ProjectParticleMaxCpuParticles", &m_DraftParticleMaxCpuParticles, 100.0f, 0, 1000000, "%d", ImGuiSliderFlags_AlwaysClamp);
            EditorUI::PropertyRow("GraphicsSettings.ParticleSimulationDistance");
            m_Dirty |= ImGui::DragInt("###ProjectParticleSimulationDistance", &m_DraftParticleSimulationDistance, 1.0f, 0, 100000, "%d m", ImGuiSliderFlags_AlwaysClamp);
            EditorUI::EndPropertyTable();
        }
        ImGui::TextWrapped("%s", LOCAL_CSTR("GraphicsSettings.ParticleBudgetHint"));
        ImGui::Spacing();
    }
}

void ProjectSettingsWidget::DrawMetadata(const EditorSettingsService& settings)
{
    const auto& projectRoot = settings.GetProjectRoot();

    if (EditorUI::BeginPropertyTable("##ProjectSettingsTable"))
    {
        const auto assignSelectedPath = [&](std::string& draft, const std::wstring& selectedPath)
            {
                std::error_code ec;
                const auto relativePath = std::filesystem::relative(selectedPath, projectRoot, ec);
                draft = ec ? Engine::Unicode::WideToUtf8(selectedPath) : relativePath.generic_string();
                m_Dirty = true;
            };

        // 1. Project Root
        EditorUI::PropertyRow("Settings.ProjectRoot");
        ImGui::AlignTextToFramePadding();
        EditorUI::TextEllipsisDisabled(Engine::Unicode::WideToUtf8(projectRoot.wstring()).c_str());

        // 2. Project Name
        EditorUI::PropertyRow("Settings.ProjectName");
        char nameBuffer[256];
        strncpy_s(nameBuffer, m_DraftProjectName.c_str(), sizeof(nameBuffer));
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputText("###ProjectName", nameBuffer, sizeof(nameBuffer)))
        {
            m_DraftProjectName = nameBuffer;
            m_Dirty = true;
        }

        // 3. Startup Scene
        EditorUI::PropertyRow("Settings.StartupScene");
        const std::string browseSceneBtnText = LOCAL("Settings.BrowseScene");
        const float browseSceneBtnW = ImGui::CalcTextSize(browseSceneBtnText.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
        char sceneBuffer[512];
        strncpy_s(sceneBuffer, m_DraftStartupScenePath.c_str(), sizeof(sceneBuffer));
        ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - browseSceneBtnW - ImGui::GetStyle().ItemSpacing.x));
        if (ImGui::InputText("###StartupScene", sceneBuffer, sizeof(sceneBuffer)))
        {
            m_DraftStartupScenePath = sceneBuffer;
            m_Dirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Button((browseSceneBtnText + "###BrowseStartupScene").c_str(), ImVec2(browseSceneBtnW, 0.0f)))
        {
            std::wstring scenePath;
            const auto scenesDir = projectRoot / "Resources" / "Scenes";
            if (FileDialogs::OpenFileDialog(scenePath,
                { { Engine::Unicode::Utf8ToWide(LOCAL("FileDialog.EditorSceneFiles")), L"*.bamscene.json;*.json" } },
                scenesDir.wstring()))
            {
                assignSelectedPath(m_DraftStartupScenePath, scenePath);
            }
        }

        const auto drawFolderRow = [&](const char* labelKey, const char* inputId, const char* buttonId, std::string& draft)
            {
                EditorUI::PropertyRow(labelKey);
                const std::string browseFolderBtnText = LOCAL("Settings.BrowseFolder");
                const float browseFolderBtnW = ImGui::CalcTextSize(browseFolderBtnText.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
                char buffer[256];
                strncpy_s(buffer, draft.c_str(), sizeof(buffer));
                ImGui::SetNextItemWidth(std::max(100.0f, ImGui::GetContentRegionAvail().x - browseFolderBtnW - ImGui::GetStyle().ItemSpacing.x));
                if (ImGui::InputText(inputId, buffer, sizeof(buffer)))
                {
                    draft = buffer;
                    m_Dirty = true;
                }
                ImGui::SameLine();
                if (ImGui::Button((browseFolderBtnText + buttonId).c_str(), ImVec2(browseFolderBtnW, 0.0f)))
                {
                    std::wstring folderPath;
                    if (FileDialogs::OpenFolderDialog(folderPath, projectRoot.wstring()))
                        assignSelectedPath(draft, folderPath);
                }
            };

        // 4. Asset Directory
        drawFolderRow("Settings.AssetDirectory", "###AssetDirectory", "###BrowseAssetDir", m_DraftAssetDirectory);

        // 5. Shader Directory
        drawFolderRow("Settings.ShaderDirectory", "###ShaderDirectory", "###BrowseShaderDir", m_DraftShaderSourceDirectory);

        EditorUI::EndPropertyTable();
    }
    ImGui::Spacing();
}