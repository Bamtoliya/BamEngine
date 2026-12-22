#include "AvatarEditorPanel.h"
#include "AvatarControllerComponent.h"

#include <imgui.h>
#include <array>

USING(Editor)

void AvatarEditorPanel::Update(float dt)
{
    (void)dt;
}

void AvatarEditorPanel::Draw(Engine::AvatarControllerComponent* targetController)
{
    if (targetController)
    {
        m_ViewModel.SyncFromController(*targetController);
    }

    if (!targetController)
    {
        ImGui::TextDisabled("No AvatarControllerComponent selected.");
        return;
    }

    if (ImGui::BeginTabBar("AvatarEditorTabs"))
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

void AvatarEditorPanel::DrawBroadcastTab()
{
    ImGui::TextUnformatted("Broadcast Output (Spout2 / OBS)");
    ImGui::Separator();
    ImGui::BulletText("Use Game View -> Broadcast (Spout2) to share the live frame with OBS.");
    ImGui::BulletText("Recommended OBS plugin: obs-spout2-plugin.");
    ImGui::BulletText("Keep AvatarControllerComponent.mirrorLeftRight = false when mediapipe_vmc_bridge.py runs with mirror=True.");
}
