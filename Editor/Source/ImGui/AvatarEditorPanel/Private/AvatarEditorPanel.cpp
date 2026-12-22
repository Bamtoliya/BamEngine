#include "AvatarEditorPanel.h"
#include "Avatar2DComponent.h"
#include "AvatarControllerComponent.h"
#include "Entity.h"
#include "PlatformPath.h"
#include "Scene.h"
#include "SelectionManager.h"

#include <imgui.h>
#include <algorithm>
#include <array>

USING(Editor)

AvatarEditorPanel::AvatarEditorPanel()
{
    m_Name = L"Avatar Editor";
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
    const std::string title = GetDisplayName() + "###AvatarEditorPanel";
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
        ImGui::TextDisabled("Select an entity with AvatarControllerComponent or Avatar2DComponent.");
        return;
    }

    if (ImGui::BeginTabBar("AvatarEditorTabs"))
    {
        if (targetController)
        {
            if (ImGui::BeginTabItem("Tracking"))
            {
                m_ViewModel.SetActiveTab(EAvatarEditorTab::Tracking);
                DrawTrackingTab(targetController);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Mapping"))
            {
                m_ViewModel.SetActiveTab(EAvatarEditorTab::Mapping);
                DrawMappingTab(targetController);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Physics"))
            {
                m_ViewModel.SetActiveTab(EAvatarEditorTab::Physics);
                DrawPhysicsTab(targetController);
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Presets"))
            {
                m_ViewModel.SetActiveTab(EAvatarEditorTab::Presets);
                DrawPresetsTab();
                ImGui::EndTabItem();
            }
        }
        if (targetAvatar2D)
        {
            if (ImGui::BeginTabItem("Avatar 2D"))
            {
                DrawAvatar2DTab(targetAvatar2D);
                ImGui::EndTabItem();
            }
        }
        if (ImGui::BeginTabItem("Broadcast"))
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

    ImGui::Text("Tracking Status: %s", status.TrackingActive ? "ACTIVE" : "IDLE");
    ImGui::Separator();

    ImGui::Checkbox("Enable VMC Receiver (UDP)", &controller->enableVmcReceiver);
    if (controller->enableVmcReceiver)
    {
        ImGui::SameLine();
        ImGui::TextColored(
            status.VmcListening ? ImVec4(0.35f, 0.90f, 0.50f, 1.0f) : ImVec4(0.95f, 0.45f, 0.45f, 1.0f),
            status.VmcListening ? "LISTENING :%u (%llu pkts)" : "STOPPED",
            static_cast<unsigned>(status.VmcBoundPort),
            static_cast<unsigned long long>(status.VmcPacketsReceived));
        ImGui::InputInt("VMC Port", &controller->vmcPort);
    }

    ImGui::Checkbox("Enable iFacialMocap (ARKit UDP)", &controller->enableIFacialMocap);
    if (controller->enableIFacialMocap)
    {
        ImGui::InputInt("iFacialMocap Port", &controller->iFacialMocapPort);
    }

    ImGui::Separator();
    ImGui::SliderFloat("Smoothing Alpha", &controller->smoothingAlpha, 0.01f, 1.0f);
    ImGui::SliderFloat("Timeout (sec)", &controller->timeoutSeconds, 0.05f, 5.0f);
    ImGui::Checkbox("Mirror Left/Right", &controller->mirrorLeftRight);

    ImGui::Separator();
    ImGui::Checkbox("Enable Mic LipSync", &controller->enableMicLipSync);
    if (controller->enableMicLipSync)
    {
        ImGui::Text("Device: %s", status.MicDeviceName.empty() ? "(Default)" : status.MicDeviceName.c_str());
        ImGui::ProgressBar(status.MicRms, ImVec2(-1.0f, 14.0f), "RMS");
        ImGui::ProgressBar(status.MicJawOpen, ImVec2(-1.0f, 14.0f), "JawOpen");
    }
}

void AvatarEditorPanel::DrawMappingTab(Engine::AvatarControllerComponent* controller)
{
    const auto& status = m_ViewModel.GetStatus();
    ImGui::Text("Humanoid Bones: %u  |  Blendshapes: %u",
        status.MappedHumanoidBones, status.MappedBlendshapes);
    ImGui::Checkbox("Auto-Map Humanoid Bones", &controller->autoMapHumanoidBones);
    ImGui::SameLine();
    ImGui::Checkbox("Auto-Map Blendshapes", &controller->autoMapBlendshapes);

    if (ImGui::InputTextWithHint("##AvatarMappingFilter", "Filter aliases...", m_MappingFilterBuf, sizeof(m_MappingFilterBuf)))
    {
        m_ViewModel.SetMappingFilter(m_MappingFilterBuf);
    }

    const auto rows = m_ViewModel.GetFilteredMappingRows();
    if (ImGui::BeginTable("AvatarMappingTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0.0f, 220.0f)))
    {
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 76.0f);
        ImGui::TableSetupColumn("Source Key");
        ImGui::TableSetupColumn("Target Name");
        ImGui::TableHeadersRow();

        for (const auto& row : rows)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.IsBlendshape ? "Morph" : "Bone");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.SourceKey.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.TargetName.c_str());
        }
        ImGui::EndTable();
    }
}

void AvatarEditorPanel::DrawPhysicsTab(Engine::AvatarControllerComponent* controller)
{
    const auto& status = m_ViewModel.GetStatus();

    bool showGizmo = m_ViewModel.ShouldShowSpringCollidersGizmo();
    if (ImGui::Checkbox("Show Spring Colliders Gizmo", &showGizmo))
    {
        m_ViewModel.SetShowSpringCollidersGizmo(showGizmo);
    }

    ImGui::Checkbox("Arm Body Collision Avoidance", &controller->enableArmBodyCollisionAvoidance);
    ImGui::Separator();

    ImGui::Checkbox("Enable SpringBone", &controller->enableSpringBone);
    ImGui::Text("Joints: %u  |  Colliders: %u  |  Source: %s",
        status.SpringBoneJoints,
        status.SpringBoneColliders,
        status.SpringBoneFromVrm ? "VRM" : "Skeleton Auto");

    if (controller->enableSpringBone)
    {
        ImGui::SliderFloat("Stiffness Scale", &controller->springStiffnessScale, 0.0f, 4.0f);
        ImGui::SliderFloat("Drag Scale", &controller->springDragScale, 0.0f, 2.0f);
        ImGui::SliderFloat("Gravity Scale", &controller->springGravityScale, 0.0f, 3.0f);
    }
}

void AvatarEditorPanel::DrawPresetsTab()
{
    static constexpr std::array<const char*, 5> kDefaultExpressions = { "Joy", "Angry", "Sorrow", "Fun", "Surprised" };

    ImGui::TextUnformatted("Expression Presets (VRM / ARKit)");
    const std::string& activeExpr = m_ViewModel.GetActiveExpressionPreset();
    for (const char* name : kDefaultExpressions)
    {
        const bool selected = (activeExpr == name);
        if (selected)
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.55f, 0.85f, 1.0f));
        if (ImGui::Button(name))
        {
            m_ViewModel.SetActiveExpressionPreset(selected ? std::string{} : std::string(name));
        }
        if (selected)
            ImGui::PopStyleColor();
        ImGui::SameLine();
    }
    if (ImGui::Button("Clear Expression"))
    {
        m_ViewModel.SetActiveExpressionPreset({});
    }

    ImGui::Separator();
    ImGui::Text("Active Expression: %s", activeExpr.empty() ? "(None)" : activeExpr.c_str());
    const std::string& activePose = m_ViewModel.GetActivePosePreset();
    ImGui::Text("Active Pose: %s", activePose.empty() ? "(None)" : activePose.c_str());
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
        ? Engine::PlatformPath::ResolveUri(assetPath).u8string()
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
    ImGui::Text("Asset: %s", avatar2D->assetPath.empty() ? "(None)" : avatar2D->assetPath.c_str());
    ImGui::Text("Runtime Loaded: %s  |  Visible Parts: %u",
        avatar2D->runtimeLoaded ? "YES" : "NO",
        avatar2D->runtimeVisibleParts);

    if (ImGui::Button("Reload 2D Asset"))
    {
        (void)LoadAvatar2DAssetFromPath(avatar2D->assetPath);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_Avatar2DAssetLoaded || !m_Avatar2DDirty);
    if (ImGui::Button("Save 2D Asset"))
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
    ImGui::TextUnformatted("Parts & Clipping Masks");

    if (ImGui::BeginTable("Avatar2DPartsTable", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0.0f, 260.0f)))
    {
        ImGui::TableSetupColumn("Part ID", ImGuiTableColumnFlags_WidthFixed, 130.0f);
        ImGui::TableSetupColumn("Visible", ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableSetupColumn("Order", ImGuiTableColumnFlags_WidthFixed, 76.0f);
        ImGui::TableSetupColumn("Opacity", ImGuiTableColumnFlags_WidthFixed, 110.0f);
        ImGui::TableSetupColumn("Clipping Mask");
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
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::DragInt("##Order", &part.drawOrder, 1.0f, -1000, 1000))
                m_Avatar2DDirty = true;

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::SliderFloat("##Opacity", &part.opacity, 0.0f, 1.0f, "%.2f"))
                m_Avatar2DDirty = true;

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1.0f);
            const char* previewMask = part.clippingMaskPartId.empty() ? "(None)" : part.clippingMaskPartId.c_str();
            if (ImGui::BeginCombo("##ClipMask", previewMask))
            {
                if (ImGui::Selectable("(None)", part.clippingMaskPartId.empty()))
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
        ImGui::EndTable();
    }
}

void AvatarEditorPanel::DrawBroadcastTab()
{
    ImGui::TextUnformatted("Broadcast Output (Spout2 / OBS)");
    ImGui::Separator();
    ImGui::BulletText("Use Game View -> Broadcast (Spout2) to share the live frame with OBS.");
    ImGui::BulletText("Recommended OBS plugin: obs-spout2-plugin.");
    ImGui::BulletText("Keep AvatarControllerComponent.mirrorLeftRight = false when mediapipe_vmc_bridge.py runs with mirror=True.");
}
