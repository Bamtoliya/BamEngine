#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace Engine
{
    struct AvatarControllerComponent;
}

namespace Editor
{
    enum class EAvatarEditorTab : std::uint8_t
    {
        Tracking = 0,
        Mapping,
        Physics,
        Presets,
        Broadcast
    };

    struct AvatarMappingRowModel
    {
        std::string SourceKey;
        std::string TargetName;
        bool IsBlendshape = false;
        bool AutoMapped = false;
    };

    struct AvatarTrackingStatusModel
    {
        bool VmcEnabled = false;
        bool VmcListening = false;
        std::uint16_t VmcBoundPort = 0u;
        std::uint64_t VmcPacketsReceived = 0u;

        bool IFacialMocapEnabled = false;
        std::uint16_t IFacialMocapPort = 49983u;

        bool TrackingActive = false;
        bool BodyCollisionAvoidance = true;
        bool SpringBoneEnabled = true;
        std::uint32_t SpringBoneJoints = 0u;
        std::uint32_t SpringBoneColliders = 0u;
        bool SpringBoneFromVrm = false;

        bool MicLipSyncEnabled = false;
        bool MicCapturing = false;
        std::string MicDeviceName;
        float MicRms = 0.0f;
        float MicJawOpen = 0.0f;

        std::uint32_t MappedHumanoidBones = 0u;
        std::uint32_t MappedBlendshapes = 0u;
    };

    // Pure C++ ViewModel for the Avatar Authoring / Preview panel (zero ImGui dependency).
    class AvatarEditorViewModel final
    {
    public:
        void SetActiveTab(EAvatarEditorTab tab) { m_ActiveTab = tab; }
        EAvatarEditorTab GetActiveTab() const { return m_ActiveTab; }

        void SetTargetEntityId(std::uint64_t entityId) { m_TargetEntityId = entityId; }
        std::uint64_t GetTargetEntityId() const { return m_TargetEntityId; }

        void SetMappingFilter(std::string filter);
        const std::string& GetMappingFilter() const { return m_MappingFilter; }

        void SetShowSpringCollidersGizmo(bool show) { m_ShowSpringCollidersGizmo = show; }
        bool ShouldShowSpringCollidersGizmo() const { return m_ShowSpringCollidersGizmo; }

        void SetActiveExpressionPreset(std::string presetName) { m_ActiveExpressionPreset = std::move(presetName); }
        const std::string& GetActiveExpressionPreset() const { return m_ActiveExpressionPreset; }

        void SetActivePosePreset(std::string presetName) { m_ActivePosePreset = std::move(presetName); }
        const std::string& GetActivePosePreset() const { return m_ActivePosePreset; }

        void SyncFromController(const Engine::AvatarControllerComponent& controller);
        const AvatarTrackingStatusModel& GetStatus() const { return m_Status; }

        std::vector<AvatarMappingRowModel> GetFilteredMappingRows() const;
        std::size_t GetTotalMappingRowCount() const { return m_MappingRows.size(); }

    private:
        EAvatarEditorTab m_ActiveTab = EAvatarEditorTab::Tracking;
        std::uint64_t m_TargetEntityId = 0u;
        std::string m_MappingFilter;
        bool m_ShowSpringCollidersGizmo = true;
        std::string m_ActiveExpressionPreset;
        std::string m_ActivePosePreset;
        AvatarTrackingStatusModel m_Status{};
        std::vector<AvatarMappingRowModel> m_MappingRows;
    };
}
