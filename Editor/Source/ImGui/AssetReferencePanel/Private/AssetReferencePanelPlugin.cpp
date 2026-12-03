#include "AssetReferencePanel.h"
#include "ModuleApiExport.h"
#include <imgui.h>
#include <cstring>
#include <iterator>

namespace
{
    using namespace Editor;

    constexpr char UsedByHeightKey[] = "AssetReference.UsedByHeight";

    void* CreateAssetReferencePanel(const void* state, std::uint64_t stateSize)
    {
        auto* panel = new AssetReferencePanel();
        if (state && stateSize == sizeof(float))
        {
            float height;
            std::memcpy(&height, state, sizeof(height));
            panel->SetUsedByHeight(height);
        }
        return panel;
    }

    void DestroyAssetReferencePanel(void* instance)
    {
        delete static_cast<AssetReferencePanel*>(instance);
    }

    // 스캔 결과는 다시 만들고 리로드에는 스플리터 위치만 넘긴다.
    std::uint64_t GetAssetReferencePanelStateSize(const void*)
    {
        return sizeof(float);
    }

    bool CaptureAssetReferencePanelState(const void* instance, void* state, std::uint64_t stateSize)
    {
        if (!instance || !state || stateSize != sizeof(float)) return false;
        const float height = static_cast<const AssetReferencePanel*>(instance)->GetUsedByHeight();
        std::memcpy(state, &height, sizeof(height));
        return true;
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

    void SaveAssetReferenceWorkspace(const void* instance, void* context, SetWorkspaceFloatV2 setFloat)
    {
        setFloat(context, UsedByHeightKey, static_cast<const AssetReferencePanel*>(instance)->GetUsedByHeight());
    }

    void RestoreAssetReferenceWorkspace(void* instance, const void* context, GetWorkspaceFloatV2 getFloat)
    {
        auto* panel = static_cast<AssetReferencePanel*>(instance);
        panel->SetUsedByHeight(getFloat(context, UsedByHeightKey, panel->GetUsedByHeight()));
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
            .StateVersion = 2,
            .Create = &CreateAssetReferencePanel,
            .Destroy = &DestroyAssetReferencePanel,
            .GetStateSize = &GetAssetReferencePanelStateSize,
            .CaptureState = &CaptureAssetReferencePanelState,
            .Update = &UpdateAssetReferencePanel,
            .Draw = &DrawAssetReferencePanel,
            .SaveWorkspace = &SaveAssetReferenceWorkspace,
            .RestoreWorkspace = &RestoreAssetReferenceWorkspace,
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
