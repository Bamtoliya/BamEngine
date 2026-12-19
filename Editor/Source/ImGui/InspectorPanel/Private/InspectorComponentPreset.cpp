#include "InspectorPanel.h"

#include "Application.h"
#include "ComponentPresetService.h"
#include "EditorUI.h"
#include "Entity.h"
#include "FileDialogs.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "PlatformPath.h"
#include "PrefabModeManager.h"
#include "ReflectionInspectorSupport.h"
#include "ReflectionRegistry.h"
#include "Scene.h"
#include "SceneManager.h"
#include "WorldComponents.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <filesystem>
#include <string>
#include <vector>

BEGIN(Editor)

struct ComponentPresetModalState
{
    Engine::Scene* Scene = nullptr;
    uint64 EntityId = 0;
    std::string ComponentType;
    std::string ComponentDisplayName;
    std::filesystem::path PresetPath;
    ComponentPresetAsset Preset;
    std::vector<ComponentPresetPropertyDiff> Diffs;
    bool ChangedOnly = false;
    bool OpenRequested = false;
    bool Active = false;
};

namespace
{
    std::wstring GetDefaultPresetDirectory()
    {
        const std::filesystem::path assetRoot = Engine::PlatformPath::GetProjectAssetRoot();
        if (assetRoot.empty())
            return {};
        const std::filesystem::path presetsDir = assetRoot / L"Presets";
        std::error_code ec;
        if (std::filesystem::exists(presetsDir, ec) && !ec)
            return presetsDir.wstring();
        return assetRoot.wstring();
    }

    std::wstring BuildDefaultPresetFileName(const Engine::ComponentReflectionEntry& entry)
    {
        std::string shortName = entry.ReflectionType != nullptr ? entry.ReflectionType->QualifiedName : entry.Name;
        if (const std::size_t sep = shortName.rfind("::"); sep != std::string::npos)
            shortName.erase(0, sep + 2);
        if (shortName.empty())
            shortName = "Component";
        return Engine::Unicode::Utf8ToWide(shortName) + L".bampreset.json";
    }

    std::vector<FileDialogFilter> GetPresetDialogFilters()
    {
        const std::wstring filterLabel = Engine::Unicode::Utf8ToWide(LOCAL("Preset.FilterName")) + L" (*.bampreset.json)";
        return { { filterLabel, L"*.bampreset.json" } };
    }

    std::string ResolveLocalizedPropertyLabel(
        const Engine::ComponentReflectionEntry& entry, const std::string& propertyName)
    {
        if (entry.ReflectionType == nullptr)
            return propertyName;

        for (const auto& prop : entry.ReflectionType->Properties)
        {
            if (prop.Name == propertyName)
                return InspectorPropertyLabel(prop);
        }
        return propertyName;
    }
}

InspectorPanel::~InspectorPanel() = default;

void InspectorPanel::ClearPresetModalState()
{
    m_PresetModal.reset();
}

void InspectorPanel::SaveComponentPreset(Engine::Entity entity, const Engine::ComponentReflectionEntry& entry)
{
    auto* scene = entity.GetScene();
    if (scene == nullptr)
        return;

    ComponentPresetAsset preset;
    const auto captureRes = ComponentPresetService::CaptureFromComponent(
        scene->GetRegistry(), entity.GetEntityHandle(), entry, preset);
    if (!captureRes)
    {
        NotificationManager::Get().AddNotification(LOCAL("Preset.SaveFailedTitle"), captureRes.Message, ELogLevel::Warn);
        return;
    }

    std::wstring outPath;
    if (!FileDialogs::SaveFileDialog(outPath, GetPresetDialogFilters(),
            BuildDefaultPresetFileName(entry), L"bampreset.json",
            GetDefaultPresetDirectory(), EFileDialogContext::General))
    {
        return;
    }

    const std::filesystem::path targetPath = ComponentPresetService::EnsurePresetExtension(std::filesystem::path(outPath));
    const auto saveRes = ComponentPresetService::SavePresetFile(targetPath, preset);
    if (!saveRes)
    {
        NotificationManager::Get().AddNotification(LOCAL("Preset.SaveFailedTitle"), saveRes.Message, ELogLevel::Error);
        return;
    }

    const std::string fileName = Engine::Unicode::WideToUtf8(targetPath.filename().wstring());
    NotificationManager::Get().AddNotification(
        LOCAL("Preset.SavedTitle"), LOCAL_FMT("Preset.SavedMessage", fileName), ELogLevel::Info);
}

void InspectorPanel::OpenApplyComponentPreset(Engine::Entity entity, const Engine::ComponentReflectionEntry& entry)
{
    auto* scene = entity.GetScene();
    if (scene == nullptr)
        return;

    const auto handle = entity.GetEntityHandle();
    const auto* idComp = scene->GetRegistry().try_get<Engine::IDComponent>(handle);
    if (idComp == nullptr || idComp->id == 0)
        return;

    std::wstring selectedPath;
    if (!FileDialogs::OpenFileDialog(selectedPath, GetPresetDialogFilters(),
            GetDefaultPresetDirectory(), EFileDialogContext::General))
    {
        return;
    }

    const std::filesystem::path presetPath(selectedPath);
    ComponentPresetAsset preset;
    const auto loadRes = ComponentPresetService::LoadPresetFile(presetPath, preset);
    if (!loadRes)
    {
        NotificationManager::Get().AddNotification(LOCAL("Preset.LoadFailedTitle"), loadRes.Message, ELogLevel::Warn);
        return;
    }

    std::vector<ComponentPresetPropertyDiff> diffs;
    const auto diffRes = ComponentPresetService::BuildDiffPreview(scene->GetRegistry(), handle, entry, preset, diffs);
    if (!diffRes)
    {
        if (diffRes.Code == EComponentPresetError::TypeMismatch)
        {
            const std::string targetName = entry.ReflectionType != nullptr ? entry.ReflectionType->QualifiedName : entry.Name;
            NotificationManager::Get().AddNotification(LOCAL("Preset.LoadFailedTitle"),
                LOCAL_FMT("Preset.TypeMismatchMessage", preset.TargetType, targetName), ELogLevel::Warn);
        }
        else
        {
            NotificationManager::Get().AddNotification(LOCAL("Preset.LoadFailedTitle"), diffRes.Message, ELogLevel::Warn);
        }
        return;
    }

    if (!m_PresetModal)
        m_PresetModal = std::make_unique<ComponentPresetModalState>();

    m_PresetModal->Scene = scene;
    m_PresetModal->EntityId = idComp->id;
    m_PresetModal->ComponentType = entry.ReflectionType->QualifiedName;
    m_PresetModal->ComponentDisplayName = LocalizeInspectorText(entry.Name);
    m_PresetModal->PresetPath = presetPath;
    m_PresetModal->Preset = std::move(preset);
    m_PresetModal->Diffs = std::move(diffs);
    m_PresetModal->ChangedOnly = false;
    m_PresetModal->OpenRequested = true;
    m_PresetModal->Active = true;
}

void InspectorPanel::DrawComponentPresetModal()
{
    if (!m_PresetModal || !m_PresetModal->Active)
        return;

    const std::string popupTitle = LOCAL("Preset.ApplyModalTitle") + "###ComponentPresetApplyModal";
    if (m_PresetModal->OpenRequested)
    {
        ImGui::OpenPopup(popupTitle.c_str());
        m_PresetModal->OpenRequested = false;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 center = viewport != nullptr ? viewport->GetCenter() : ImVec2(640.0f, 360.0f);
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 44.0f, ImGui::GetFontSize() * 30.0f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(ImVec2(ImGui::GetFontSize() * 30.0f, ImGui::GetFontSize() * 18.0f), ImVec2(FLT_MAX, FLT_MAX));

    bool keepOpen = true;
    if (!ImGui::BeginPopupModal(popupTitle.c_str(), &keepOpen, ImGuiWindowFlags_None))
    {
        if (!keepOpen)
            m_PresetModal->Active = false;
        return;
    }

    const auto* entry = Engine::ReflectionRegistry::IsCreated()
        ? Engine::ReflectionRegistry::Get().FindComponent(m_PresetModal->ComponentType) : nullptr;
    Engine::Scene* currentScene = SceneManager::Get().GetCurrentScene();
    const bool sceneStillActive = m_PresetModal->Scene != nullptr &&
        (m_PresetModal->Scene == currentScene ||
            (PrefabModeManager::IsCreated() && PrefabModeManager::Get().IsInPrefabMode() &&
                PrefabModeManager::Get().GetPrefabScene() == m_PresetModal->Scene));
    const Engine::Entity targetEntity = sceneStillActive ? m_PresetModal->Scene->FindEntityById(m_PresetModal->EntityId) : Engine::Entity::Null();
    const bool targetValid = targetEntity.IsValid() && entry != nullptr &&
        entry->Has(m_PresetModal->Scene->GetRegistry(), targetEntity.GetEntityHandle());

    std::size_t changedCount = 0;
    std::size_t selectedCount = 0;
    for (const auto& diff : m_PresetModal->Diffs)
    {
        if (diff.Changed) ++changedCount;
        if (diff.Included) ++selectedCount;
    }

    // 대상 컴포넌트 및 프리셋 파일 요약 정보
    const std::string presetFileName = Engine::Unicode::WideToUtf8(m_PresetModal->PresetPath.filename().wstring());
    const std::string presetFullPath = Engine::Unicode::WideToUtf8(m_PresetModal->PresetPath.wstring());
    EditorUI::TextEllipsis(fmt::format("{}: {}", LOCAL("Preset.TargetComponent"), m_PresetModal->ComponentDisplayName).c_str());
    EditorUI::TextEllipsisDisabled(fmt::format("{}: {}", LOCAL("Preset.PresetFile"), presetFileName).c_str(), 0.0f, presetFullPath.c_str());
    EditorUI::TextEllipsisDisabled(LOCAL_FMT("Preset.SummaryFormat", changedCount, m_PresetModal->Diffs.size(), selectedCount).c_str());

    ImGui::Spacing();

    // 필터 및 일괄 선택 바
    ImGui::Checkbox(LOCAL_LABEL("Preset.ChangedOnly").c_str(), &m_PresetModal->ChangedOnly);
    EditorUI::TextButtonOptions selectBtnOptions;
    selectBtnOptions.SameLine = true;
    if (EditorUI::TextButton("PresetSelectAll", "Preset.SelectAll", selectBtnOptions))
    {
        for (auto& diff : m_PresetModal->Diffs) diff.Included = true;
    }
    if (EditorUI::TextButton("PresetSelectChanged", "Preset.SelectChanged", selectBtnOptions))
    {
        for (auto& diff : m_PresetModal->Diffs) diff.Included = diff.Changed;
    }
    if (EditorUI::TextButton("PresetSelectNone", "Preset.SelectNone", selectBtnOptions))
    {
        for (auto& diff : m_PresetModal->Diffs) diff.Included = false;
    }

    ImGui::Separator();

    // 하단 버튼 바 높이 예약 후 Diff 테이블 영역 확보
    const EditorUI::DialogAction actions[] = {
        { "EditorCommon.Cancel", true, false },
        { "EditorCommon.Apply", targetValid && selectedCount > 0, false }
    };
    const float buttonBarHeight = EditorUI::GetDialogButtonBarHeight(actions, 2);
    const float footerReserved = buttonBarHeight + ImGui::GetStyle().ItemSpacing.y * 2.0f + 8.0f;
    const float tableHeight = std::max(ImGui::GetFontSize() * 8.0f, ImGui::GetContentRegionAvail().y - footerReserved);

    std::size_t visibleRows = 0;
    for (const auto& diff : m_PresetModal->Diffs)
    {
        if (!m_PresetModal->ChangedOnly || diff.Changed)
            ++visibleRows;
    }

    if (ImGui::BeginChild("ComponentPresetDiffScroll", ImVec2(0.0f, tableHeight), false))
    {
        if (visibleRows == 0)
        {
            EditorUI::EmptyState("Preset.NoChanges");
        }
        else
        {
            const ImGuiTableFlags tableFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
            if (EditorUI::BeginSettingsTable("ComponentPresetDiffTable", 4, tableFlags))
            {
                const float applyColWidth = std::max(ImGui::GetFrameHeight() * 2.2f,
                    ImGui::CalcTextSize(LOCAL_CSTR("Preset.ColumnApply")).x + ImGui::GetFontSize());
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn(LOCAL_CSTR("Preset.ColumnApply"), ImGuiTableColumnFlags_WidthFixed, applyColWidth);
                ImGui::TableSetupColumn(LOCAL_CSTR("Preset.ColumnProperty"), ImGuiTableColumnFlags_WidthStretch, 0.30f);
                ImGui::TableSetupColumn(LOCAL_CSTR("Preset.ColumnCurrent"), ImGuiTableColumnFlags_WidthStretch, 0.35f);
                ImGui::TableSetupColumn(LOCAL_CSTR("Preset.ColumnPreset"), ImGuiTableColumnFlags_WidthStretch, 0.35f);
                ImGui::TableHeadersRow();

                for (std::size_t i = 0; i < m_PresetModal->Diffs.size(); ++i)
                {
                    auto& diff = m_PresetModal->Diffs[i];
                    if (m_PresetModal->ChangedOnly && !diff.Changed)
                        continue;

                    ImGui::TableNextRow();
                    ImGui::PushID(static_cast<int>(i));

                    ImGui::TableSetColumnIndex(0);
                    ImGui::Checkbox("##Include", &diff.Included);

                    ImGui::TableSetColumnIndex(1);
                    const std::string label = entry != nullptr
                        ? ResolveLocalizedPropertyLabel(*entry, diff.PropertyName) : diff.PropertyName;
                    if (diff.Changed)
                        EditorUI::TextEllipsis(label.c_str(), 0.0f, diff.PropertyName.c_str());
                    else
                        EditorUI::TextEllipsisDisabled(label.c_str(), 0.0f, diff.PropertyName.c_str());

                    ImGui::TableSetColumnIndex(2);
                    if (diff.Changed)
                        EditorUI::TextEllipsis(diff.CurrentValue.c_str());
                    else
                        EditorUI::TextEllipsisDisabled(diff.CurrentValue.c_str());

                    ImGui::TableSetColumnIndex(3);
                    if (diff.Changed)
                        EditorUI::TextEllipsisColored(ImVec4(0.45f, 0.85f, 0.55f, 1.0f), diff.PresetValue.c_str());
                    else
                        EditorUI::TextEllipsisDisabled(diff.PresetValue.c_str());

                    ImGui::PopID();
                }

                EditorUI::EndSettingsTable();
            }
        }
    }
    ImGui::EndChild();

    ImGui::Separator();

    const int chosen = EditorUI::DialogButtonBar("ComponentPresetApplyButtons", actions, 2);
    if (chosen == 0 || !keepOpen)
    {
        m_PresetModal->Active = false;
        ImGui::CloseCurrentPopup();
    }
    else if (chosen == 1 && targetValid)
    {
        std::vector<std::string> selectedProperties;
        selectedProperties.reserve(m_PresetModal->Diffs.size());
        for (const auto& diff : m_PresetModal->Diffs)
        {
            if (diff.Included)
                selectedProperties.push_back(diff.PropertyName);
        }

        auto& scene = *m_PresetModal->Scene;
        auto& world = scene.GetRegistry();
        const entt::entity handle = targetEntity.GetEntityHandle();
        const std::array targets{ handle };

        auto& history = Application::Get().GetEditHistory();
        SceneEditSnapshot before;
        if (history.Enabled())
            before = SceneEditSnapshot::Capture(scene, targets);

        const auto applyRes = ComponentPresetService::ApplyToComponent(
            world, handle, *entry, m_PresetModal->Preset, selectedProperties);
        if (applyRes)
        {
            if (history.Enabled() && before)
            {
                auto after = SceneEditSnapshot::Capture(scene, targets);
                history.Record(std::move(before), std::move(after), "History.Command.ApplyPreset", false);
            }
            ClearCachedSnapshot();

            if (PrefabModeManager::IsCreated())
            {
                auto& prefabMode = PrefabModeManager::Get();
                if (prefabMode.IsInPrefabMode() && prefabMode.GetPrefabScene() == &scene)
                    prefabMode.MarkDirty();
            }

            NotificationManager::Get().AddNotification(
                LOCAL("Preset.AppliedTitle"),
                LOCAL_FMT("Preset.AppliedMessage", m_PresetModal->ComponentDisplayName, selectedProperties.size()),
                ELogLevel::Info);

            m_PresetModal->Active = false;
            ImGui::CloseCurrentPopup();
        }
        else
        {
            NotificationManager::Get().AddNotification(LOCAL("Preset.ApplyFailedTitle"), applyRes.Message, ELogLevel::Error);
        }
    }

    ImGui::EndPopup();
}

END
