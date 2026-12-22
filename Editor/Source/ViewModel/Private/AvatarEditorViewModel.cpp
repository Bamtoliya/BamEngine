#include "AvatarEditorViewModel.h"
#include "AvatarControllerComponent.h"

#include <algorithm>
#include <cctype>

namespace Editor
{
    namespace
    {
        std::string ToLowerAscii(std::string_view text)
        {
            std::string out(text);
            std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return out;
        }
    }

    void AvatarEditorViewModel::SetMappingFilter(std::string filter)
    {
        m_MappingFilter = std::move(filter);
    }

    void AvatarEditorViewModel::SyncFromController(const Engine::AvatarControllerComponent& controller)
    {
        m_Status = {};
        m_Status.VmcEnabled = controller.enableVmcReceiver;
        m_Status.VmcListening = controller.runtimeVmcListening;
        m_Status.VmcBoundPort = controller.runtimeBoundPort;
        m_Status.VmcPacketsReceived = controller.runtimePacketsReceived;

        m_Status.IFacialMocapEnabled = controller.enableIFacialMocap;
        m_Status.IFacialMocapPort = static_cast<std::uint16_t>(std::clamp(controller.iFacialMocapPort, 0, 65535));

        m_Status.TrackingActive = controller.runtimeTrackingActive;
        m_Status.BodyCollisionAvoidance = controller.enableArmBodyCollisionAvoidance;
        m_Status.SpringBoneEnabled = controller.enableSpringBone;
        m_Status.SpringBoneJoints = controller.runtimeSpringBoneJoints;
        m_Status.SpringBoneColliders = controller.runtimeSpringBoneColliders;
        m_Status.SpringBoneFromVrm = controller.runtimeSpringBoneFromVrm;

        m_Status.MicLipSyncEnabled = controller.enableMicLipSync;
        m_Status.MicCapturing = controller.runtimeMicCapturing;
        m_Status.MicDeviceName = controller.runtimeMicDeviceName;
        m_Status.MicRms = controller.runtimeMicRms;
        m_Status.MicJawOpen = controller.runtimeMicJawOpen;

        m_Status.MappedHumanoidBones = controller.runtimeMappedHumanoidBones;
        m_Status.MappedBlendshapes = controller.runtimeMappedBlendshapes;

        m_MappingRows.clear();
        m_MappingRows.reserve(controller.boneAliases.size() + controller.blendshapeAliases.size());

        for (const auto& [src, dst] : controller.boneAliases)
        {
            AvatarMappingRowModel row{};
            row.SourceKey = src;
            row.TargetName = dst;
            row.IsBlendshape = false;
            row.AutoMapped = false;
            m_MappingRows.push_back(std::move(row));
        }
        for (const auto& [src, dst] : controller.blendshapeAliases)
        {
            AvatarMappingRowModel row{};
            row.SourceKey = src;
            row.TargetName = dst;
            row.IsBlendshape = true;
            row.AutoMapped = false;
            m_MappingRows.push_back(std::move(row));
        }
        std::sort(m_MappingRows.begin(), m_MappingRows.end(), [](const AvatarMappingRowModel& a, const AvatarMappingRowModel& b) {
            if (a.IsBlendshape != b.IsBlendshape)
                return !a.IsBlendshape;
            return a.SourceKey < b.SourceKey;
        });
    }

    std::vector<AvatarMappingRowModel> AvatarEditorViewModel::GetFilteredMappingRows() const
    {
        if (m_MappingFilter.empty())
            return m_MappingRows;

        const std::string needle = ToLowerAscii(m_MappingFilter);
        std::vector<AvatarMappingRowModel> filtered;
        filtered.reserve(m_MappingRows.size());
        for (const auto& row : m_MappingRows)
        {
            if (ToLowerAscii(row.SourceKey).find(needle) != std::string::npos ||
                ToLowerAscii(row.TargetName).find(needle) != std::string::npos)
            {
                filtered.push_back(row);
            }
        }
        return filtered;
    }
}
