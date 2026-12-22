#include "AvatarEditorPanel.h"

#if BAM_WITH_EDITOR_AUTOMATION
#include "Avatar2DComponent.h"
#include "AvatarControllerComponent.h"
#include "EditorBridgeCommandRegistry.h"
#include "Entity.h"
#include "IDComponent.h"
#include "ImGuiManager.h"
#include "NameComponent.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "Unicode.h"

#include <cmath>
#include <string>
#include <string_view>

namespace Editor
{
    namespace
    {
        BridgeJsonValue MakeAvatarNum(double value)
        {
            BridgeJsonValue out;
            out.data = std::isfinite(value) ? value : 0.0;
            return out;
        }

        const char* AvatarTabToString(EAvatarEditorTab tab) noexcept
        {
            switch (tab)
            {
            case EAvatarEditorTab::Mapping: return "Mapping";
            case EAvatarEditorTab::Physics: return "Physics";
            case EAvatarEditorTab::Presets: return "Presets";
            case EAvatarEditorTab::Broadcast: return "Broadcast";
            case EAvatarEditorTab::Tracking:
            default: return "Tracking";
            }
        }

        AvatarEditorPanel* FindAvatarEditorPanel()
        {
            if (!ImGuiManager::IsCreated())
                return nullptr;

            for (auto* panel : ImGuiManager::Get().GetImGuiPanels())
            {
                if (auto* avatarPanel = dynamic_cast<AvatarEditorPanel*>(panel))
                    return avatarPanel;
            }
            return nullptr;
        }

        struct ResolvedAvatarTarget
        {
            std::uint64_t EntityId = 0;
            std::string EntityName;
            Engine::AvatarControllerComponent* Controller = nullptr;
            Engine::Avatar2DComponent* Avatar2D = nullptr;
        };

        bool ResolveAvatarTarget(const BridgeJsonObject& params, ResolvedAvatarTarget& outTarget, BridgeRpcResponse& outError)
        {
            outTarget = {};
            Engine::Scene* scene = Engine::SceneManager::IsCreated() ? Engine::SceneManager::Get().GetCurrentScene() : nullptr;
            if (!scene)
                return true;

            auto& reg = scene->GetRegistry();
            const auto requestedId = BridgeJson::GetUint64(params, "entityId");
            if (requestedId && *requestedId > 0)
            {
                for (auto [entity, idComp] : reg.view<const Engine::IDComponent>().each())
                {
                    if (idComp.id != *requestedId)
                        continue;

                    outTarget.EntityId = idComp.id;
                    if (const auto* nameComp = reg.try_get<Engine::NameComponent>(entity))
                        outTarget.EntityName = Engine::Unicode::WideToUtf8(nameComp->name);
                    outTarget.Controller = reg.try_get<Engine::AvatarControllerComponent>(entity);
                    outTarget.Avatar2D = reg.try_get<Engine::Avatar2DComponent>(entity);
                    if (!outTarget.Controller && !outTarget.Avatar2D)
                    {
                        outError = BridgeRpcResponse::Fail(
                            "AVATAR_COMPONENT_MISSING",
                            "Target entity does not have AvatarControllerComponent or Avatar2DComponent.");
                        return false;
                    }
                    return true;
                }

                outError = BridgeRpcResponse::Fail(
                    "ENTITY_NOT_FOUND",
                    "Requested entityId was not found in the active scene.");
                return false;
            }

            if (SelectionManager::IsCreated())
            {
                const auto selected = SelectionManager::Get().GetPrimarySelectedEntity();
                if (selected && selected.GetScene() == scene)
                {
                    const auto handle = selected.GetEntityHandle();
                    auto* controller = reg.try_get<Engine::AvatarControllerComponent>(handle);
                    auto* avatar2D = reg.try_get<Engine::Avatar2DComponent>(handle);
                    if (controller || avatar2D)
                    {
                        if (const auto* idComp = reg.try_get<Engine::IDComponent>(handle))
                            outTarget.EntityId = idComp->id;
                        if (const auto* nameComp = reg.try_get<Engine::NameComponent>(handle))
                            outTarget.EntityName = Engine::Unicode::WideToUtf8(nameComp->name);
                        outTarget.Controller = controller;
                        outTarget.Avatar2D = avatar2D;
                        return true;
                    }
                }
            }

            for (auto [entity, controller] : reg.view<Engine::AvatarControllerComponent>().each())
            {
                if (const auto* idComp = reg.try_get<Engine::IDComponent>(entity))
                    outTarget.EntityId = idComp->id;
                if (const auto* nameComp = reg.try_get<Engine::NameComponent>(entity))
                    outTarget.EntityName = Engine::Unicode::WideToUtf8(nameComp->name);
                outTarget.Controller = &controller;
                outTarget.Avatar2D = reg.try_get<Engine::Avatar2DComponent>(entity);
                return true;
            }

            for (auto [entity, avatar2D] : reg.view<Engine::Avatar2DComponent>().each())
            {
                if (const auto* idComp = reg.try_get<Engine::IDComponent>(entity))
                    outTarget.EntityId = idComp->id;
                if (const auto* nameComp = reg.try_get<Engine::NameComponent>(entity))
                    outTarget.EntityName = Engine::Unicode::WideToUtf8(nameComp->name);
                outTarget.Avatar2D = &avatar2D;
                return true;
            }

            return true;
        }

        std::string NormalizePresetArg(std::string_view raw)
        {
            if (raw.empty() || raw == "None" || raw == "none" || raw == "Neutral" || raw == "neutral")
                return {};
            return std::string(raw);
        }
    }

    struct AvatarBridgeAccess
    {
        static BridgeJsonObject BuildStateJson(AvatarEditorPanel& panel, const ResolvedAvatarTarget& target)
        {
            auto& vm = panel.GetViewModel();
            if (target.EntityId != 0)
                vm.SetTargetEntityId(target.EntityId);
            if (target.Controller)
                vm.SyncFromController(*target.Controller);

            const auto& status = vm.GetStatus();
            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["panelId"] = BridgeJson::String("Avatar Editor");
            result["isOpen"] = BridgeJson::Bool(panel.IsOpen());
            result["activeTab"] = BridgeJson::String(AvatarTabToString(vm.GetActiveTab()));
            result["targetEntityId"] = BridgeJson::Uint(target.EntityId);
            result["targetEntityName"] = BridgeJson::String(target.EntityName);
            result["hasAvatarController"] = BridgeJson::Bool(target.Controller != nullptr);
            result["hasAvatar2D"] = BridgeJson::Bool(target.Avatar2D != nullptr);

            const std::string activePose = target.Controller
                ? target.Controller->runtimeActivePosePreset
                : vm.GetActivePosePreset();
            const std::string activeExpr = target.Controller
                ? target.Controller->runtimeActiveExpressionPreset
                : vm.GetActiveExpressionPreset();

            result["activePosePreset"] = BridgeJson::String(activePose);
            result["activeExpressionPreset"] = BridgeJson::String(activeExpr);
            result["showSpringCollidersGizmo"] = BridgeJson::Bool(vm.ShouldShowSpringCollidersGizmo());
            result["mappingFilter"] = BridgeJson::String(vm.GetMappingFilter());
            result["totalMappingRows"] = BridgeJson::Uint(vm.GetTotalMappingRowCount());

            BridgeJsonObject tracking;
            tracking["trackingActive"] = BridgeJson::Bool(status.TrackingActive);
            tracking["vmcEnabled"] = BridgeJson::Bool(status.VmcEnabled);
            tracking["vmcListening"] = BridgeJson::Bool(status.VmcListening);
            tracking["vmcBoundPort"] = BridgeJson::Uint(status.VmcBoundPort);
            tracking["vmcPacketsReceived"] = BridgeJson::Uint(status.VmcPacketsReceived);
            tracking["iFacialMocapEnabled"] = BridgeJson::Bool(status.IFacialMocapEnabled);
            tracking["iFacialMocapPort"] = BridgeJson::Uint(status.IFacialMocapPort);
            tracking["springBoneEnabled"] = BridgeJson::Bool(status.SpringBoneEnabled);
            tracking["springBoneJoints"] = BridgeJson::Uint(status.SpringBoneJoints);
            tracking["springBoneColliders"] = BridgeJson::Uint(status.SpringBoneColliders);
            tracking["springBoneFromVrm"] = BridgeJson::Bool(status.SpringBoneFromVrm);
            tracking["bodyCollisionAvoidance"] = BridgeJson::Bool(status.BodyCollisionAvoidance);
            tracking["micLipSyncEnabled"] = BridgeJson::Bool(status.MicLipSyncEnabled);
            tracking["micCapturing"] = BridgeJson::Bool(status.MicCapturing);
            tracking["micRms"] = MakeAvatarNum(status.MicRms);
            tracking["micJawOpen"] = MakeAvatarNum(status.MicJawOpen);
            tracking["mappedHumanoidBones"] = BridgeJson::Uint(status.MappedHumanoidBones);
            tracking["mappedBlendshapes"] = BridgeJson::Uint(status.MappedBlendshapes);
            result["tracking"] = BridgeJson::Object(std::move(tracking));

            BridgeJsonObject avatar2D;
            avatar2D["loadedInPanel"] = BridgeJson::Bool(panel.m_Avatar2DAssetLoaded);
            avatar2D["isDirty"] = BridgeJson::Bool(panel.m_Avatar2DDirty);
            avatar2D["loadedAssetPath"] = BridgeJson::String(panel.m_LoadedAvatar2DPath);
            avatar2D["partCount"] = BridgeJson::Uint(panel.m_Avatar2DAsset.parts.size());
            if (target.Avatar2D)
            {
                avatar2D["componentAssetPath"] = BridgeJson::String(target.Avatar2D->assetPath);
                avatar2D["runtimeLoaded"] = BridgeJson::Bool(target.Avatar2D->runtimeLoaded);
                avatar2D["runtimeVisibleParts"] = BridgeJson::Uint(target.Avatar2D->runtimeVisibleParts);
            }
            result["avatar2D"] = BridgeJson::Object(std::move(avatar2D));

            return result;
        }
    };

    namespace
    {
        BridgeRpcResponse HandleAvatarGetEditorState(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            auto* panel = FindAvatarEditorPanel();
            if (!panel)
                return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Avatar Editor panel is not registered.");

            ResolvedAvatarTarget target;
            BridgeRpcResponse err;
            if (!ResolveAvatarTarget(params, target, err))
                return err;

            return BridgeRpcResponse::Ok(BridgeJson::Object(AvatarBridgeAccess::BuildStateJson(*panel, target)));
        }

        BridgeRpcResponse HandleAvatarApplyPosePreset(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            auto* panel = FindAvatarEditorPanel();
            if (!panel)
                return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Avatar Editor panel is not registered.");

            const auto presetRaw = BridgeJson::GetString(params, "preset");
            if (!presetRaw)
                return BridgeRpcResponse::Fail("MISSING_FIELD", "avatar.apply_pose_preset requires 'preset' string (pass '' or 'None' to clear).");

            ResolvedAvatarTarget target;
            BridgeRpcResponse err;
            if (!ResolveAvatarTarget(params, target, err))
                return err;

            if (BridgeJson::GetBool(params, "openPanel").value_or(true))
                panel->SetOpen(true);

            const std::string normalized = NormalizePresetArg(*presetRaw);
            auto& vm = panel->GetViewModel();
            vm.SetActiveTab(EAvatarEditorTab::Presets);
            vm.SetActivePosePreset(normalized);
            if (target.Controller)
                target.Controller->runtimeActivePosePreset = normalized;

            return BridgeRpcResponse::Ok(BridgeJson::Object(AvatarBridgeAccess::BuildStateJson(*panel, target)));
        }

        BridgeRpcResponse HandleAvatarSetExpressionPreview(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            auto* panel = FindAvatarEditorPanel();
            if (!panel)
                return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Avatar Editor panel is not registered.");

            const auto exprRaw = BridgeJson::GetString(params, "expression");
            if (!exprRaw)
                return BridgeRpcResponse::Fail("MISSING_FIELD", "avatar.set_expression_preview requires 'expression' string (e.g. 'Joy', 'Angry', 'Sorrow', 'Fun', 'Surprised', or '' to clear).");

            ResolvedAvatarTarget target;
            BridgeRpcResponse err;
            if (!ResolveAvatarTarget(params, target, err))
                return err;

            if (BridgeJson::GetBool(params, "openPanel").value_or(true))
                panel->SetOpen(true);

            const std::string normalized = NormalizePresetArg(*exprRaw);
            auto& vm = panel->GetViewModel();
            vm.SetActiveTab(EAvatarEditorTab::Presets);
            vm.SetActiveExpressionPreset(normalized);
            if (target.Controller)
                target.Controller->runtimeActiveExpressionPreset = normalized;

            return BridgeRpcResponse::Ok(BridgeJson::Object(AvatarBridgeAccess::BuildStateJson(*panel, target)));
        }

        BridgeRpcResponse HandleAvatarToggleColliderGizmos(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            auto* panel = FindAvatarEditorPanel();
            if (!panel)
                return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Avatar Editor panel is not registered.");

            ResolvedAvatarTarget target;
            BridgeRpcResponse err;
            if (!ResolveAvatarTarget(params, target, err))
                return err;

            if (BridgeJson::GetBool(params, "openPanel").value_or(false))
                panel->SetOpen(true);

            auto& vm = panel->GetViewModel();
            const bool nextGizmo = BridgeJson::GetBool(params, "enabled").value_or(!vm.ShouldShowSpringCollidersGizmo());
            vm.SetActiveTab(EAvatarEditorTab::Physics);
            vm.SetShowSpringCollidersGizmo(nextGizmo);

            if (target.Controller)
            {
                if (const auto springEnabled = BridgeJson::GetBool(params, "enableSpringBone"))
                    target.Controller->enableSpringBone = *springEnabled;
                if (const auto bodyCollision = BridgeJson::GetBool(params, "enableBodyCollision"))
                    target.Controller->enableArmBodyCollisionAvoidance = *bodyCollision;
            }

            return BridgeRpcResponse::Ok(BridgeJson::Object(AvatarBridgeAccess::BuildStateJson(*panel, target)));
        }

        EditorBridgeCommandDescriptor MakeAvatarCommand(
            const char* method,
            const char* summary,
            const char* schemaJson,
            bool readOnly,
            EditorBridgeCommandHandler handler)
        {
            EditorBridgeCommandDescriptor desc;
            desc.Method = method;
            desc.Summary = summary;
            desc.InputSchemaJson = schemaJson;
            desc.OwnerPluginId = "com.bam.avatar";
            desc.TargetPanelId = L"Avatar Editor";
            desc.Origin = EBridgeCommandOrigin::BuiltinPlugin;
            desc.ReadOnly = readOnly;
            desc.SupportsUndo = false;
            desc.Handler = std::move(handler);
            return desc;
        }

        const ScopedEditorBridgeCommandRegistrar s_AvatarGetStateCmd(MakeAvatarCommand(
            "avatar.get_editor_state",
            "Inspect live Avatar Editor panel state, active pose/expression preview presets, SpringBone gizmo toggle, VMC/iFacialMocap/lip-sync telemetry, and 2D avatar status.",
            R"({"type":"object","properties":{"entityId":{"type":"integer","minimum":1,"description":"Optional persistent entity ID (defaults to selected or first avatar entity)."}}})",
            true,
            &HandleAvatarGetEditorState));

        const ScopedEditorBridgeCommandRegistrar s_AvatarApplyPoseCmd(MakeAvatarCommand(
            "avatar.apply_pose_preset",
            "Apply or clear a live pose preset in the Avatar Editor panel and target AvatarControllerComponent.",
            R"({"type":"object","required":["preset"],"properties":{"preset":{"type":"string","description":"Pose preset name (or '' / 'None' to clear)."},"entityId":{"type":"integer","minimum":1},"openPanel":{"type":"boolean"}}})",
            false,
            &HandleAvatarApplyPosePreset));

        const ScopedEditorBridgeCommandRegistrar s_AvatarSetExprCmd(MakeAvatarCommand(
            "avatar.set_expression_preview",
            "Preview or clear a facial expression preset (e.g. Joy, Angry, Sorrow, Fun, Surprised) in the Avatar Editor panel and target AvatarControllerComponent.",
            R"({"type":"object","required":["expression"],"properties":{"expression":{"type":"string","description":"Expression preset name (or '' / 'None' to clear)."},"entityId":{"type":"integer","minimum":1},"openPanel":{"type":"boolean"}}})",
            false,
            &HandleAvatarSetExpressionPreview));

        const ScopedEditorBridgeCommandRegistrar s_AvatarToggleGizmoCmd(MakeAvatarCommand(
            "avatar.toggle_collider_gizmos",
            "Toggle or set SpringBone collider gizmo visualization and optional SpringBone/body-collision flags in the Avatar Editor.",
            R"({"type":"object","properties":{"enabled":{"type":"boolean","description":"Explicit gizmo enabled state (toggles current state if omitted)."},"enableSpringBone":{"type":"boolean"},"enableBodyCollision":{"type":"boolean"},"entityId":{"type":"integer","minimum":1},"openPanel":{"type":"boolean"}}})",
            false,
            &HandleAvatarToggleColliderGizmos));
    }
}
#endif
