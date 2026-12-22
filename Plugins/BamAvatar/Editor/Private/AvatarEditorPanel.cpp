#include "AvatarEditorPanel.h"
#include "Avatar2DComponent.h"
#include "AvatarControllerComponent.h"
#include "AssetPickerRegistry.h"
#include "EditorPanelRegistry.h"
#include "EditorUI.h"
#include "Entity.h"
#include "LocalizationCatalogRegistry.h"
#include "PlatformPath.h"
#include "Scene.h"
#include "SelectionManager.h"

#include <imgui.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdio>

using namespace Editor;

namespace
{
    const Engine::ScopedLocalizationCatalogRegistrar s_AvatarEditorLocalizationRegistrar(
        "BamAvatar.Editor",
        L"Plugins://BamAvatar/Editor/Resources/Data/Localization/Editor.AvatarEditor.csv",
        10);

    const ScopedEditorPanelRegistrar s_AvatarEditorPanelRegistrar({
        L"Avatar Editor",
        EPanelMenuCategory::GraphAnimation,
        0,
        false,
        []() -> IImGui* { return new AvatarEditorPanel(); },
        "com.bam.avatar"
    });

    const ScopedAssetPickerRegistrar s_VrmAssetPickerRegistrar(
        "Vrm",
        AssetPathPickerDesc{
            { ICON_FA_USER, ImVec4(0.35f, 0.85f, 0.95f, 1.0f), "VRM" },
            [](const std::filesystem::path& path)
            {
                return HasAnyLowerAssetSuffix(path, { ".vrm", ".bamvrmspring.json", ".bamvrmspring", ".vrmspring.json" });
            }
        });

    const ScopedAssetPickerRegistrar s_Avatar2DAssetPickerRegistrar(
        "Avatar2D",
        AssetPathPickerDesc{
            { ICON_FA_USER, ImVec4(1.00f, 0.60f, 0.82f, 1.0f), "AVATAR 2D" },
            [](const std::filesystem::path& path)
            {
                return HasAnyLowerAssetSuffix(path, { ".bamavatar2d.json", ".bamavatar2d", ".avatar2d.json" });
            }
        });
}

AvatarEditorPanel::AvatarEditorPanel()
{
    m_Name = L"Avatar Editor";
    m_DisplayNameKey = "AvatarEditor.Title";
    m_Open = false;
}

void AvatarEditorPanel::Update(f32 dt)
{
    (void)dt;
}

void AvatarEditorPanel::Draw()
{
    if (!m_Open)
        return;

    ImGui::SetNextWindowSize(ImVec2(760.0f, 520.0f), ImGuiCond_FirstUseEver);
    const std::string title = std::string(LOCAL_CSTR("AvatarEditor.Title")) + "###AvatarEditorPanel";
    if (BeginPanelWindow(title.c_str(), m_Open))
    {
        Engine::AvatarControllerComponent* controller = nullptr;
        Engine::Avatar2DComponent* avatar2D = nullptr;

        const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
        if (selected && selected.GetScene())
        {
            auto& reg = selected.GetScene()->GetRegistry();
            controller = reg.try_get<Engine::AvatarControllerComponent>(selected.GetEntityHandle());
            avatar2D = reg.try_get<Engine::Avatar2DComponent>(selected.GetEntityHandle());
        }

        DrawContents(controller, avatar2D);
    }
    ImGui::End();
}

void AvatarEditorPanel::DrawContents(Engine::AvatarControllerComponent* targetController, Engine::Avatar2DComponent* targetAvatar2D)
{
    if (targetController)
    {
        m_ViewModel.SyncFromController(*targetController);
    }

    if (!targetController && !targetAvatar2D)
    {
        EditorUI::TextWrappedDisabled(LOCAL_CSTR("AvatarEditor.SelectHint"));
        return;
    }

    if (ImGui::BeginTabBar("AvatarEditorTabs"))
    {
        if (targetController)
        {
            if (ImGui::BeginTabItem(LOCAL_CSTR("AvatarEditor.TabTracking")))
            {
                m_ViewModel.SetActiveTab(EAvatarEditorTab::Tracking);
                DrawTrackingTab(targetController);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(LOCAL_CSTR("AvatarEditor.TabMapping")))
            {
                m_ViewModel.SetActiveTab(EAvatarEditorTab::Mapping);
                DrawMappingTab(targetController);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(LOCAL_CSTR("AvatarEditor.TabPhysics")))
            {
                m_ViewModel.SetActiveTab(EAvatarEditorTab::Physics);
                DrawPhysicsTab(targetController);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(LOCAL_CSTR("AvatarEditor.TabPresets")))
            {
                m_ViewModel.SetActiveTab(EAvatarEditorTab::Presets);
                DrawPresetsTab(targetController);
                ImGui::EndTabItem();
            }
        }
        if (targetAvatar2D)
        {
            if (ImGui::BeginTabItem(LOCAL_CSTR("AvatarEditor.TabAvatar2D")))
            {
                DrawAvatar2DTab(targetAvatar2D);
                ImGui::EndTabItem();
            }
        }
        if (ImGui::BeginTabItem(LOCAL_CSTR("AvatarEditor.TabBroadcast")))
        {
            m_ViewModel.SetActiveTab(EAvatarEditorTab::Broadcast);
            DrawBroadcastTab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void AvatarEditorPanel::DrawTrackingTab(Engine::AvatarControllerComponent* controller)
{
    const auto& status = m_ViewModel.GetStatus();

    if (EditorUI::BeginPropertyTable("AvatarTrackingTable", EditorUI::InspectorPropertyTableStyle()))
    {
        EditorUI::PropertyRow("AvatarEditor.TrackingStatus");
        ImGui::TextUnformatted(status.TrackingActive
            ? LOCAL_CSTR("AvatarEditor.StatusActive")
            : LOCAL_CSTR("AvatarEditor.StatusIdle"));

        EditorUI::PropertyRow("AvatarEditor.EnableVmc");
        ImGui::Checkbox("##EnableVmc", &controller->enableVmcReceiver);
        if (controller->enableVmcReceiver)
        {
            ImGui::SameLine();
            if (status.VmcListening)
            {
                ImGui::TextColored(
                    ImVec4(0.35f, 0.90f, 0.50f, 1.0f),
                    "%s :%u (%llu)",
                    LOCAL_CSTR("AvatarEditor.StatusListening"),
                    static_cast<unsigned>(status.VmcBoundPort),
                    static_cast<unsigned long long>(status.VmcPacketsReceived));
            }
            else
            {
                ImGui::TextColored(
                    ImVec4(0.95f, 0.45f, 0.45f, 1.0f),
                    "%s",
                    LOCAL_CSTR("AvatarEditor.StatusStopped"));
            }

            EditorUI::PropertyRow("AvatarEditor.VmcPort");
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputInt("##VmcPort", &controller->vmcPort);
        }

        EditorUI::PropertyRow("AvatarEditor.EnableIFacialMocap");
        ImGui::Checkbox("##EnableIFacialMocap", &controller->enableIFacialMocap);
        if (controller->enableIFacialMocap)
        {
            EditorUI::PropertyRow("AvatarEditor.IFacialMocapPort");
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputInt("##IFacialMocapPort", &controller->iFacialMocapPort);
        }

        EditorUI::PropertyRow("AvatarEditor.SmoothingAlpha");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderFloat("##SmoothingAlpha", &controller->smoothingAlpha, 0.01f, 1.0f);

        EditorUI::PropertyRow("AvatarEditor.TimeoutSec");
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderFloat("##TimeoutSec", &controller->timeoutSeconds, 0.05f, 5.0f);

        EditorUI::PropertyRow("AvatarEditor.MirrorLeftRight");
        ImGui::Checkbox("##MirrorLeftRight", &controller->mirrorLeftRight);

        EditorUI::PropertyRow("AvatarEditor.EnableMicLipSync");
        ImGui::Checkbox("##EnableMicLipSync", &controller->enableMicLipSync);
        if (controller->enableMicLipSync)
        {
            EditorUI::PropertyRow("AvatarEditor.MicDevice");
            EditorUI::TextEllipsis(status.MicDeviceName.empty()
                ? LOCAL_CSTR("AvatarEditor.MicDefaultDevice")
                : status.MicDeviceName.c_str());

            char rmsOverlay[32]{};
            std::snprintf(rmsOverlay, sizeof(rmsOverlay), "%.3f", status.MicRms);
            EditorUI::PropertyRow("AvatarEditor.MicRms");
            ImGui::ProgressBar(status.MicRms, ImVec2(-FLT_MIN, 0.0f), rmsOverlay);

            char jawOverlay[32]{};
            std::snprintf(jawOverlay, sizeof(jawOverlay), "%.2f", status.MicJawOpen);
            EditorUI::PropertyRow("AvatarEditor.MicJawOpen");
            ImGui::ProgressBar(status.MicJawOpen, ImVec2(-FLT_MIN, 0.0f), jawOverlay);
        }

        EditorUI::EndPropertyTable();
    }
}

void AvatarEditorPanel::DrawMappingTab(Engine::AvatarControllerComponent* controller)
{
    const auto& status = m_ViewModel.GetStatus();

    if (EditorUI::BeginPropertyTable("AvatarMappingHeaderTable", EditorUI::InspectorPropertyTableStyle()))
    {
        EditorUI::PropertyRow("AvatarEditor.HumanoidBones");
        ImGui::Text("%u", status.MappedHumanoidBones);

        EditorUI::PropertyRow("AvatarEditor.Blendshapes");
        ImGui::Text("%u", status.MappedBlendshapes);

        EditorUI::PropertyRow("AvatarEditor.AutoMapHumanoid");
        ImGui::Checkbox("##AutoMapHumanoid", &controller->autoMapHumanoidBones);

        EditorUI::PropertyRow("AvatarEditor.AutoMapBlendshapes");
        ImGui::Checkbox("##AutoMapBlendshapes", &controller->autoMapBlendshapes);

        EditorUI::EndPropertyTable();
    }

    if (EditorUI::SearchBar("AvatarMappingFilter", m_MappingFilterBuf, sizeof(m_MappingFilterBuf), "AvatarEditor.FilterAliases"))
    {
        m_ViewModel.SetMappingFilter(m_MappingFilterBuf);
    }

    const auto rows = m_ViewModel.GetFilteredMappingRows();
    if (EditorUI::BeginSettingsTable("AvatarMappingTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
    {
        ImGui::TableSetupColumn(LOCAL_CSTR("AvatarEditor.ColType"), ImGuiTableColumnFlags_WidthFixed, 76.0f);
        ImGui::TableSetupColumn(LOCAL_CSTR("AvatarEditor.ColSourceKey"));
        ImGui::TableSetupColumn(LOCAL_CSTR("AvatarEditor.ColTargetName"));
        ImGui::TableHeadersRow();

        for (const auto& row : rows)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.IsBlendshape
                ? LOCAL_CSTR("AvatarEditor.TypeMorph")
                : LOCAL_CSTR("AvatarEditor.TypeBone"));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.SourceKey.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.TargetName.c_str());
        }
        EditorUI::EndSettingsTable();
    }
}

void AvatarEditorPanel::DrawPhysicsTab(Engine::AvatarControllerComponent* controller)
{
    const auto& status = m_ViewModel.GetStatus();

    if (EditorUI::BeginPropertyTable("AvatarPhysicsTable", EditorUI::InspectorPropertyTableStyle()))
    {
        bool showGizmo = m_ViewModel.ShouldShowSpringCollidersGizmo();
        EditorUI::PropertyRow("AvatarEditor.ShowSpringColliders");
        if (ImGui::Checkbox("##ShowSpringColliders", &showGizmo))
        {
            m_ViewModel.SetShowSpringCollidersGizmo(showGizmo);
        }

        EditorUI::PropertyRow("AvatarEditor.ArmBodyCollision");
        ImGui::Checkbox("##ArmBodyCollision", &controller->enableArmBodyCollisionAvoidance);

        EditorUI::PropertyRow("AvatarEditor.EnableSpringBone");
        ImGui::Checkbox("##EnableSpringBone", &controller->enableSpringBone);

        EditorUI::PropertyRow("AvatarEditor.SpringStats");
        ImGui::Text("%u / %u", status.SpringBoneJoints, status.SpringBoneColliders);

        EditorUI::PropertyRow("AvatarEditor.SpringSource");
        ImGui::TextUnformatted(status.SpringBoneFromVrm ? LOCAL_CSTR("AvatarEditor.SpringSourceVrm") : LOCAL_CSTR("AvatarEditor.SpringSourceAuto"));

        if (controller->enableSpringBone)
        {
            EditorUI::PropertyRow("AvatarEditor.StiffnessScale");
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::SliderFloat("##StiffnessScale", &controller->springStiffnessScale, 0.0f, 4.0f);

            EditorUI::PropertyRow("AvatarEditor.DragScale");
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::SliderFloat("##DragScale", &controller->springDragScale, 0.0f, 2.0f);

            EditorUI::PropertyRow("AvatarEditor.GravityScale");
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::SliderFloat("##GravityScale", &controller->springGravityScale, 0.0f, 3.0f);
        }

        EditorUI::EndPropertyTable();
    }
}

void AvatarEditorPanel::DrawPresetsTab(Engine::AvatarControllerComponent* controller)
{
    struct ExpressionPresetItem
    {
        const char* Name;
        const char* LabelKey;
    };
    static constexpr std::array<ExpressionPresetItem, 5> kDefaultExpressions = {{
        { "Joy", "AvatarEditor.ExprJoy" },
        { "Angry", "AvatarEditor.ExprAngry" },
        { "Sorrow", "AvatarEditor.ExprSorrow" },
        { "Fun", "AvatarEditor.ExprFun" },
        { "Surprised", "AvatarEditor.ExprSurprised" }
    }};

    ImGui::TextUnformatted(LOCAL_CSTR("AvatarEditor.ExpressionPresetsTitle"));
    const std::string& activeExpr = controller ? controller->runtimeActiveExpressionPreset : m_ViewModel.GetActiveExpressionPreset();

    for (const auto& item : kDefaultExpressions)
    {
        const bool selected = (activeExpr == item.Name);
        if (selected)
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.55f, 0.85f, 1.0f));
        if (ImGui::Button(LOCAL_CSTR(item.LabelKey)))
        {
            const std::string next = selected ? std::string{} : std::string(item.Name);
            m_ViewModel.SetActiveExpressionPreset(next);
            if (controller)
                controller->runtimeActiveExpressionPreset = next;
        }
        if (selected)
            ImGui::PopStyleColor();
        ImGui::SameLine();
    }
    if (ImGui::Button(LOCAL_CSTR("AvatarEditor.ClearExpression")))
    {
        m_ViewModel.SetActiveExpressionPreset({});
        if (controller)
            controller->runtimeActiveExpressionPreset.clear();
    }

    ImGui::Separator();
    if (EditorUI::BeginPropertyTable("AvatarPresetsStatusTable", EditorUI::InspectorPropertyTableStyle()))
    {
        EditorUI::PropertyRow("AvatarEditor.ActiveExpression");
        ImGui::TextUnformatted(activeExpr.empty() ? LOCAL_CSTR("AvatarEditor.None") : activeExpr.c_str());

        const std::string& activePose = controller ? controller->runtimeActivePosePreset : m_ViewModel.GetActivePosePreset();
        EditorUI::PropertyRow("AvatarEditor.ActivePose");
        ImGui::TextUnformatted(activePose.empty() ? LOCAL_CSTR("AvatarEditor.None") : activePose.c_str());

        EditorUI::EndPropertyTable();
    }
}

bool AvatarEditorPanel::LoadAvatar2DAssetFromPath(const std::string& assetPath)
{
    if (assetPath.empty())
    {
        m_Avatar2DAssetLoaded = false;
        m_Avatar2DStatus = "Asset path is empty.";
        return false;
    }

    const std::string resolvedPath = Engine::PlatformPath::IsVirtualUri(assetPath)
        ? Engine::PathToUtf8(Engine::PlatformPath::ResolveUri(assetPath))
        : assetPath;

    Engine::Avatar::Avatar2DModelAsset loaded{};
    std::string err;
    if (!loaded.LoadFromFile(resolvedPath, err))
    {
        m_Avatar2DAssetLoaded = false;
        m_Avatar2DStatus = "Load failed: " + err;
        return false;
    }

    m_Avatar2DAsset = std::move(loaded);
    m_LoadedAvatar2DPath = resolvedPath;
    m_Avatar2DAssetLoaded = true;
    m_Avatar2DDirty = false;
    m_Avatar2DStatus = "Loaded " + std::to_string(m_Avatar2DAsset.parts.size()) + " parts.";
    return true;
}

bool AvatarEditorPanel::SaveAvatar2DAsset()
{
    if (!m_Avatar2DAssetLoaded || m_LoadedAvatar2DPath.empty())
        return false;

    std::string err;
    if (!m_Avatar2DAsset.Validate(err))
    {
        m_Avatar2DStatus = "Validation failed: " + err;
        return false;
    }
    if (!m_Avatar2DAsset.SaveToFile(m_LoadedAvatar2DPath, err))
    {
        m_Avatar2DStatus = "Save failed: " + err;
        return false;
    }

    m_Avatar2DDirty = false;
    m_Avatar2DStatus = "Saved to " + m_LoadedAvatar2DPath;
    return true;
}

void AvatarEditorPanel::DrawAvatar2DTab(Engine::Avatar2DComponent* avatar2D)
{
    if (EditorUI::BeginPropertyTable("Avatar2DHeaderTable", EditorUI::InspectorPropertyTableStyle()))
    {
        EditorUI::PropertyRow("AvatarEditor.AssetPath");
        EditorUI::TextEllipsis(avatar2D->assetPath.empty() ? LOCAL_CSTR("AvatarEditor.None") : avatar2D->assetPath.c_str());

        EditorUI::PropertyRow("AvatarEditor.RuntimeLoaded");
        ImGui::TextUnformatted(avatar2D->runtimeLoaded ? LOCAL_CSTR("AvatarEditor.Yes") : LOCAL_CSTR("AvatarEditor.No"));

        EditorUI::PropertyRow("AvatarEditor.VisibleParts");
        ImGui::Text("%u", avatar2D->runtimeVisibleParts);

        EditorUI::EndPropertyTable();
    }

    if (ImGui::Button(LOCAL_CSTR("AvatarEditor.Reload2DAsset")))
    {
        (void)LoadAvatar2DAssetFromPath(avatar2D->assetPath);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_Avatar2DAssetLoaded || !m_Avatar2DDirty);
    if (ImGui::Button(LOCAL_CSTR("AvatarEditor.Save2DAsset")))
    {
        (void)SaveAvatar2DAsset();
    }
    ImGui::EndDisabled();

    if (!m_Avatar2DStatus.empty())
    {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", m_Avatar2DStatus.c_str());
    }

    // 선택된 엔티티의 2D 에셋이 바뀌면 자동 로드 시도
    if (!avatar2D->assetPath.empty() && !m_Avatar2DAssetLoaded)
    {
        (void)LoadAvatar2DAssetFromPath(avatar2D->assetPath);
    }

    if (!m_Avatar2DAssetLoaded)
        return;

    ImGui::Separator();
    ImGui::TextUnformatted(LOCAL_CSTR("AvatarEditor.PartsAndMasks"));

    if (EditorUI::BeginSettingsTable("Avatar2DPartsTable", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY))
    {
        ImGui::TableSetupColumn(LOCAL_CSTR("AvatarEditor.ColPartId"), ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn(LOCAL_CSTR("AvatarEditor.ColVisible"), ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableSetupColumn(LOCAL_CSTR("AvatarEditor.ColOrder"), ImGuiTableColumnFlags_WidthFixed, 76.0f);
        ImGui::TableSetupColumn(LOCAL_CSTR("AvatarEditor.ColOpacity"), ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn(LOCAL_CSTR("AvatarEditor.ColClippingMask"));
        ImGui::TableHeadersRow();

        for (std::size_t i = 0u; i < m_Avatar2DAsset.parts.size(); ++i)
        {
            auto& part = m_Avatar2DAsset.parts[i];
            ImGui::PushID(static_cast<int>(i));

            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(part.id.c_str());

            ImGui::TableNextColumn();
            if (ImGui::Checkbox("##Visible", &part.visible))
                m_Avatar2DDirty = true;

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragInt("##Order", &part.drawOrder, 1.0f, -1000, 1000))
                m_Avatar2DDirty = true;

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::SliderFloat("##Opacity", &part.opacity, 0.0f, 1.0f, "%.2f"))
                m_Avatar2DDirty = true;

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            const char* previewMask = part.clippingMaskPartId.empty() ? LOCAL_CSTR("AvatarEditor.None") : part.clippingMaskPartId.c_str();
            if (ImGui::BeginCombo("##ClipMask", previewMask))
            {
                if (ImGui::Selectable(LOCAL_CSTR("AvatarEditor.None"), part.clippingMaskPartId.empty()))
                {
                    part.clippingMaskPartId.clear();
                    m_Avatar2DDirty = true;
                }
                for (std::size_t j = 0u; j < m_Avatar2DAsset.parts.size(); ++j)
                {
                    if (i == j) continue; // 자기 자신 마스킹 방지
                    const std::string& candidateId = m_Avatar2DAsset.parts[j].id;
                    const bool isSelected = (part.clippingMaskPartId == candidateId);
                    if (ImGui::Selectable(candidateId.c_str(), isSelected))
                    {
                        part.clippingMaskPartId = candidateId;
                        m_Avatar2DDirty = true;
                    }
                }
                ImGui::EndCombo();
            }

            ImGui::PopID();
        }
        EditorUI::EndSettingsTable();
    }
}

void AvatarEditorPanel::DrawBroadcastTab()
{
    ImGui::TextUnformatted(LOCAL_CSTR("AvatarEditor.BroadcastTitle"));
    ImGui::Separator();
    ImGui::Bullet();
    EditorUI::TextWrappedDisabled(LOCAL_CSTR("AvatarEditor.BroadcastHint1"));
    ImGui::Bullet();
    EditorUI::TextWrappedDisabled(LOCAL_CSTR("AvatarEditor.BroadcastHint2"));
    ImGui::Bullet();
    EditorUI::TextWrappedDisabled(LOCAL_CSTR("AvatarEditor.BroadcastHint3"));
}
