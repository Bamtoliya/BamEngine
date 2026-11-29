#include "AssetReferencePanel.h"
#include "ModuleApiExport.h"
#include <imgui.h>
#include <iterator>

namespace
{
    using namespace Editor;

    void* CreateAssetReferencePanel(const void*, std::uint64_t)
    {
        return new AssetReferencePanel();
    }

    void DestroyAssetReferencePanel(void* instance)
    {
        delete static_cast<AssetReferencePanel*>(instance);
    }

    // 스캔 결과는 다시 만들 수 있어 리로드 시 보존할 상태가 없다.
    std::uint64_t GetAssetReferencePanelStateSize(const void*)
    {
        return 0;
    }

    bool CaptureAssetReferencePanelState(const void*, void*, std::uint64_t stateSize)
    {
        return stateSize == 0;
    }

    void UpdateAssetReferencePanel(void*, float)
    {
    }

    void DrawAssetReferencePanel(void* instance, const PanelDrawContextV2& context)
    {
        ImGui::SetAllocatorFunctions(context.Allocate, context.Free, context.AllocatorData);
        ImGui::SetCurrentContext(context.ImGui);
        static_cast<AssetReferencePanel*>(instance)->Draw(*context.Host);
    }

    void SaveEmptyWorkspace(const void*, void*, SetWorkspaceFloatV2)
    {
    }

    void RestoreEmptyWorkspace(void*, const void*, GetWorkspaceFloatV2)
    {
    }

    bool CommandAssetReferencePanel(void* instance, PanelCommandV2 command, const wchar_t* const* paths, std::uint32_t pathCount,
        std::uint32_t flags)
    {
        auto* panel = static_cast<AssetReferencePanel*>(instance);
        switch (command)
        {
        case PanelCommandV2::ShowReferences:
            if (pathCount == 0 || !paths || !paths[0])
                return false;
            panel->ShowReferences(paths[0]);
            return true;
        case PanelCommandV2::RefreshReferenceScan:
        {
            AssetReferenceChanges changes;
            changes.RequiresFullScan = (flags & PanelCommandFullScanV2) != 0;
            for (std::uint32_t i = 0; paths && i < pathCount; ++i)
            {
                if (paths[i])
                    changes.Documents.emplace_back(paths[i]);
            }
            panel->RequestScanRefresh(std::move(changes));
            return true;
        }
        }
        return false;
    }

    void PrepareAssetReferenceRelocation(void* instance, const PanelRelocationV2* relocation)
    {
        if (relocation)
            static_cast<AssetReferencePanel*>(instance)->PrepareAssetPathRelocation(*relocation);
    }

    const PanelRegistrationV2 Panels[] = {
        {
            .Id = L"AssetReferenceChecker",
            .TitleKey = "AssetRef.Title",
            .InitialWidth = 800.0f,
            .InitialHeight = 500.0f,
            .WindowFlags = 0,
            .StateVersion = 1,
            .Create = &CreateAssetReferencePanel,
            .Destroy = &DestroyAssetReferencePanel,
            .GetStateSize = &GetAssetReferencePanelStateSize,
            .CaptureState = &CaptureAssetReferencePanelState,
            .Update = &UpdateAssetReferencePanel,
            .Draw = &DrawAssetReferencePanel,
            .SaveWorkspace = &SaveEmptyWorkspace,
            .RestoreWorkspace = &RestoreEmptyWorkspace,
            .Command = &CommandAssetReferencePanel,
            .PrepareRelocation = &PrepareAssetReferenceRelocation,
        },
    };

    const PluginApiV2 PluginApi{
        .Size = sizeof(PluginApiV2),
        .PanelSize = sizeof(PanelRegistrationV2),
        .DrawContextSize = sizeof(PanelDrawContextV2),
        .HostServicesSize = sizeof(PanelHostServicesV2),
        .PanelCount = static_cast<std::uint32_t>(std::size(Panels)),
        .Panels = Panels,
    };
}

EXPORT_PLUGIN_API_ENTRY(BamGetPluginV2, Editor::PluginApiV2, PluginApi)
