#include "EditorBridgeServiceInternal.h"
#include "AsyncResourceOpenService.h"

namespace Editor
{
    namespace
    {
        std::string SanitizeFilenameToken(std::string_view text)
        {
            std::string out;
            out.reserve(text.size());
            for (const char ch : text)
            {
                const unsigned char uch = static_cast<unsigned char>(ch);
                if (std::isalnum(uch) != 0)
                    out.push_back(static_cast<char>(std::tolower(uch)));
                else if (out.empty() || out.back() != '_')
                    out.push_back('_');
            }
            while (!out.empty() && out.back() == '_')
                out.pop_back();
            return out.empty() ? "panel" : out;
        }

        IImGui* FindPanelByIdentifier(std::string_view panelIdUtf8)
        {
            if (!ImGuiManager::IsCreated() || panelIdUtf8.empty())
                return nullptr;

            const auto& panels = ImGuiManager::Get().GetImGuiPanels();
            for (auto* panel : panels)
            {
                if (!panel) continue;
                const std::string idUtf8 = Engine::Unicode::WideToUtf8(panel->GetName());
                if (idUtf8 == panelIdUtf8 || panel->GetDisplayName() == panelIdUtf8)
                    return panel;
            }

            const std::string needle = Engine::ToLowerAscii(std::string(panelIdUtf8));
            for (auto* panel : panels)
            {
                if (!panel) continue;
                const std::string idLower = Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(panel->GetName()));
                const std::string titleLower = Engine::ToLowerAscii(panel->GetDisplayName());
                if (idLower == needle || titleLower == needle)
                    return panel;
            }
            return nullptr;
        }

        BridgeJsonObject BuildPanelSummaryJson(IImGui* panel)
        {
            BridgeJsonObject obj;
            if (!panel)
                return obj;

            const std::wstring& wideName = panel->GetName();
            const std::string ownerId = EditorPanelRegistry::FindPanelOwner(wideName);
            const bool enabledByProject = !ProjectSessionManager::IsCreated() ||
                ProjectSessionManager::Get().IsEditorPanelEnabledByProject(wideName);

            obj["panelId"] = BridgeJson::String(Engine::Unicode::WideToUtf8(wideName));
            obj["displayName"] = BridgeJson::String(panel->GetDisplayName());
            obj["isOpen"] = BridgeJson::Bool(panel->IsOpen());
            obj["isFocused"] = BridgeJson::Bool(panel->IsFocused());
            obj["ownerPluginId"] = BridgeJson::String(ownerId);
            obj["enabledByProject"] = BridgeJson::Bool(enabledByProject);

            if (auto* editor = dynamic_cast<ResourceEditorInterface*>(panel))
            {
                obj["isResourceEditor"] = BridgeJson::Bool(true);
                obj["targetResource"] = BridgeJson::String(Engine::Unicode::WideToUtf8(editor->GetTargetResource().wstring()));
                obj["isDirty"] = BridgeJson::Bool(editor->HasUnsavedResourceChanges());
                obj["hasPendingAction"] = BridgeJson::Bool(editor->HasPendingResourceAction());
                obj["isAsyncLoading"] = BridgeJson::Bool(editor->IsAsyncLoading());
                obj["canUndo"] = BridgeJson::Bool(editor->CanUndoDocument());
                obj["canRedo"] = BridgeJson::Bool(editor->CanRedoDocument());
                obj["hasPreviewViewport"] = BridgeJson::Bool(editor->GetPreviewViewportWidget() != nullptr);
            }
            else
            {
                obj["isResourceEditor"] = BridgeJson::Bool(false);
            }
            return obj;
        }

        BridgeRpcResponse HandleUiListPanels(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            if (!ImGuiManager::IsCreated())
                return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

            const bool openOnly = BridgeJson::GetBool(params, "openOnly").value_or(false);
            const bool resourceOnly = BridgeJson::GetBool(params, "resourceEditorsOnly").value_or(false);
            const auto ownerFilter = BridgeJson::GetString(params, "ownerPluginId");

            BridgeJsonArray items;
            for (auto* panel : ImGuiManager::Get().GetImGuiPanels())
            {
                if (!panel) continue;
                if (openOnly && !panel->IsOpen()) continue;
                auto* resEditor = dynamic_cast<ResourceEditorInterface*>(panel);
                if (resourceOnly && !resEditor) continue;

                const std::string ownerId = EditorPanelRegistry::FindPanelOwner(panel->GetName());
                if (ownerFilter && !ownerFilter->empty() && ownerId != *ownerFilter)
                    continue;

                items.push_back(BridgeJson::Object(BuildPanelSummaryJson(panel)));
            }

            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["count"] = BridgeJson::Uint(items.size());
            result["panels"] = BridgeJson::Array(std::move(items));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        BridgeRpcResponse HandleUiOpenAsset(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            if (!ImGuiManager::IsCreated())
                return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");
            if (IsSceneLoadingNow())
                return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "Cannot open resource editor while a scene is loading.");

            const auto pathOpt = BridgeJson::GetString(params, "path");
            if (!pathOpt || pathOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "editor.ui.open_asset requires string field 'path'.");

            std::filesystem::path resolvedPath;
            if (!ResolveAssetPathInsideAssets(*pathOpt, resolvedPath))
                return BridgeRpcResponse::Fail("INVALID_ASSET_PATH", "Asset path must resolve inside project Assets/.");

            std::error_code ec;
            if (!std::filesystem::exists(resolvedPath, ec) || ec)
                return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Asset file does not exist: " + *pathOpt);

            auto& gui = ImGuiManager::Get();
            std::filesystem::path effectivePath = gui.ResolveResourceEditorTarget(resolvedPath);
            if (effectivePath.empty())
                effectivePath = resolvedPath;

            ResourceEditorInterface* editor = nullptr;
            if (const auto panelIdOpt = BridgeJson::GetString(params, "panelId"); panelIdOpt && !panelIdOpt->empty())
            {
                auto* candidate = FindPanelByIdentifier(*panelIdOpt);
                editor = dynamic_cast<ResourceEditorInterface*>(candidate);
                if (!editor)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Resource editor panel '" + *panelIdOpt + "' was not found.");
                if (!editor->IsSupported(effectivePath))
                    return BridgeRpcResponse::Fail("UNSUPPORTED_ASSET", "Panel '" + *panelIdOpt + "' does not support asset: " + *pathOpt);
            }
            else
            {
                for (auto* panel : gui.GetImGuiPanels())
                {
                    auto* candidate = dynamic_cast<ResourceEditorInterface*>(panel);
                    if (candidate && candidate->IsSupported(effectivePath))
                    {
                        editor = candidate;
                        break;
                    }
                }
            }

            if (!editor)
                return BridgeRpcResponse::Fail("UNSUPPORTED_ASSET", "No registered resource editor panel supports asset: " + *pathOpt);

            if (ProjectSessionManager::IsCreated() && !ProjectSessionManager::Get().IsEditorPanelEnabledByProject(editor->GetName()))
                return BridgeRpcResponse::Fail("PLUGIN_DISABLED", "The owning plugin for panel '" + Engine::Unicode::WideToUtf8(editor->GetName()) + "' is disabled in this project.");

            if (editor->HasPendingResourceAction())
                return BridgeRpcResponse::Fail("PANEL_BUSY", "Panel currently has a pending confirmation dialog or resource action.");

            const auto currentTarget = Engine::PlatformPath::ResolveProjectRelative(editor->GetTargetResource());
            std::error_code eqErr;
            const bool sameTarget = !editor->GetTargetResource().empty() &&
                (currentTarget == effectivePath || std::filesystem::equivalent(currentTarget, effectivePath, eqErr));

            const bool discardUnsaved = BridgeJson::GetBool(params, "discardUnsaved").value_or(false);
            if (!sameTarget && editor->HasUnsavedResourceChanges())
            {
                if (!discardUnsaved)
                {
                    return BridgeRpcResponse::Fail(
                        "UNSAVED_CHANGES_BLOCK",
                        "Target panel has unsaved changes. Save first or pass 'discardUnsaved': true.");
                }
                AsyncResourceOpenService::Get().CancelRequestsForEditor(editor);
                editor->CancelAsyncOpen();
                if (!editor->ForceDiscardAndClose())
                    return BridgeRpcResponse::Fail("DISCARD_FAILED", "Failed to discard unsaved resource changes.");
            }

            const bool immediate = BridgeJson::GetBool(params, "immediate").value_or(true);
            AsyncResourceOpenService::Get().CancelRequestsForEditor(editor);
            editor->CancelAsyncOpen();

            SelectionManager::Get().SetSelectedAsset(effectivePath);
            editor->SetOpen(true);
            editor->Focus();

            if (immediate)
            {
                editor->SetTargetResource(effectivePath);
            }
            else if (!gui.RequestOpenResourceEditor(effectivePath))
            {
                return BridgeRpcResponse::Fail("OPEN_FAILED", "Failed to queue resource editor open request.");
            }

            BridgeJsonObject result = BuildPanelSummaryJson(editor);
            result["ok"] = BridgeJson::Bool(true);
            result["resolvedPath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(effectivePath.wstring()));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        BridgeRpcResponse HandleUiFocusPanel(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            if (!ImGuiManager::IsCreated())
                return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

            const auto panelIdOpt = BridgeJson::GetString(params, "panelId");
            if (!panelIdOpt || panelIdOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "editor.ui.focus_panel requires string field 'panelId'.");

            auto* panel = FindPanelByIdentifier(*panelIdOpt);
            if (!panel)
                return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Panel '" + *panelIdOpt + "' was not found.");

            if (ProjectSessionManager::IsCreated() && !ProjectSessionManager::Get().IsEditorPanelEnabledByProject(panel->GetName()))
                return BridgeRpcResponse::Fail("PLUGIN_DISABLED", "Panel '" + *panelIdOpt + "' belongs to a disabled plugin.");

            const bool openIfClosed = BridgeJson::GetBool(params, "openIfClosed").value_or(true);
            if (!panel->IsOpen() && openIfClosed)
                panel->SetOpen(true);
            if (panel->IsOpen())
                panel->Focus();

            BridgeJsonObject result = BuildPanelSummaryJson(panel);
            result["ok"] = BridgeJson::Bool(true);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        BridgeRpcResponse HandleUiClosePanel(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            if (!ImGuiManager::IsCreated())
                return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

            const auto panelIdOpt = BridgeJson::GetString(params, "panelId");
            if (!panelIdOpt || panelIdOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "editor.ui.close_panel requires string field 'panelId'.");

            auto* panel = FindPanelByIdentifier(*panelIdOpt);
            if (!panel)
                return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Panel '" + *panelIdOpt + "' was not found.");

            const bool discardUnsaved = BridgeJson::GetBool(params, "discardUnsaved").value_or(false);
            if (auto* editor = dynamic_cast<ResourceEditorInterface*>(panel))
            {
                if (editor->HasPendingResourceAction())
                    return BridgeRpcResponse::Fail("PANEL_BUSY", "Panel currently has a pending confirmation dialog.");
                if (editor->HasUnsavedResourceChanges() && !discardUnsaved)
                {
                    return BridgeRpcResponse::Fail(
                        "UNSAVED_CHANGES_BLOCK",
                        "Panel has unsaved resource changes. Save first or pass 'discardUnsaved': true.");
                }
                if (!editor->ForceDiscardAndClose())
                    return BridgeRpcResponse::Fail("CLOSE_FAILED", "Failed to close resource editor panel.");
            }
            else
            {
                panel->Close();
            }

            BridgeJsonObject result = BuildPanelSummaryJson(panel);
            result["ok"] = BridgeJson::Bool(true);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        BridgeRpcResponse HandleUiSaveResource(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            if (!ImGuiManager::IsCreated())
                return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

            const auto panelIdOpt = BridgeJson::GetString(params, "panelId");
            if (!panelIdOpt || panelIdOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "editor.ui.save_resource requires string field 'panelId'.");

            auto* panel = FindPanelByIdentifier(*panelIdOpt);
            auto* editor = dynamic_cast<ResourceEditorInterface*>(panel);
            if (!editor)
                return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Resource editor panel '" + *panelIdOpt + "' was not found.");

            if (!editor->IsOpen())
                return BridgeRpcResponse::Fail("PANEL_NOT_OPEN", "Resource editor panel '" + *panelIdOpt + "' is closed.");
            if (editor->HasPendingResourceAction() || editor->IsAsyncLoading())
                return BridgeRpcResponse::Fail("PANEL_BUSY", "Resource editor panel is busy loading or awaiting confirmation.");

            editor->Focus();
            const bool saved = editor->ExecuteSaveResource();
            if (!saved && editor->HasUnsavedResourceChanges())
                return BridgeRpcResponse::Fail("SAVE_FAILED", "Resource editor failed to save document changes.");

            BridgeJsonObject result = BuildPanelSummaryJson(editor);
            result["ok"] = BridgeJson::Bool(true);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        BridgeRpcResponse HandleUiHistory(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            if (!ImGuiManager::IsCreated())
                return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

            const auto panelIdOpt = BridgeJson::GetString(params, "panelId");
            const auto actionOpt = BridgeJson::GetString(params, "action");
            if (!panelIdOpt || panelIdOpt->empty() || !actionOpt || actionOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "editor.ui.history requires 'panelId' and 'action' ('undo' or 'redo').");

            const std::string action = Engine::ToLowerAscii(*actionOpt);
            if (action != "undo" && action != "redo")
                return BridgeRpcResponse::Fail("INVALID_VALUE", "editor.ui.history 'action' must be 'undo' or 'redo'.");

            auto* panel = FindPanelByIdentifier(*panelIdOpt);
            auto* editor = dynamic_cast<ResourceEditorInterface*>(panel);
            if (!editor)
                return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Resource editor panel '" + *panelIdOpt + "' was not found.");
            if (!editor->IsOpen())
                return BridgeRpcResponse::Fail("PANEL_NOT_OPEN", "Resource editor panel '" + *panelIdOpt + "' is not open.");
            if (editor->HasPendingResourceAction() || editor->IsAsyncLoading() || ResourceEditorInterface::IsHistoryGestureActive())
                return BridgeRpcResponse::Fail("PANEL_BUSY", "Panel is currently mid-gesture or awaiting confirmation.");

            std::size_t steps = 1;
            if (const auto stepsOpt = BridgeJson::GetUint64(params, "steps"))
                steps = static_cast<std::size_t>(std::clamp<std::uint64_t>(*stepsOpt, 1, 50));

            std::size_t applied = 0;
            for (std::size_t i = 0; i < steps; ++i)
            {
                if (action == "undo")
                {
                    if (!editor->CanUndoDocument()) break;
                    editor->UndoDocument();
                    ++applied;
                }
                else
                {
                    if (!editor->CanRedoDocument()) break;
                    editor->RedoDocument();
                    ++applied;
                }
            }

            BridgeJsonObject result = BuildPanelSummaryJson(editor);
            result["ok"] = BridgeJson::Bool(true);
            result["action"] = BridgeJson::String(action);
            result["appliedSteps"] = BridgeJson::Uint(applied);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        BridgeRpcResponse HandleUiTriggerShortcut(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            if (!ShortcutManager::IsCreated())
                return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ShortcutManager is not initialized.");

            const auto actionIdOpt = BridgeJson::GetString(params, "actionId");
            if (!actionIdOpt || actionIdOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "editor.ui.trigger_shortcut requires string field 'actionId'.");

            if (const auto panelIdOpt = BridgeJson::GetString(params, "panelId"); panelIdOpt && !panelIdOpt->empty())
            {
                auto* panel = FindPanelByIdentifier(*panelIdOpt);
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Panel '" + *panelIdOpt + "' was not found.");
                if (!panel->IsOpen())
                    panel->SetOpen(true);
                panel->Focus();
            }

            auto& sm = ShortcutManager::Get();
            if (!sm.FindAction(*actionIdOpt))
                return BridgeRpcResponse::Fail("ACTION_NOT_FOUND", "Shortcut action '" + *actionIdOpt + "' is not registered.");
            if (!sm.CanExecuteAction(*actionIdOpt))
                return BridgeRpcResponse::Fail("ACTION_DISABLED", "Shortcut action '" + *actionIdOpt + "' cannot execute in the current state.");

            const bool executed = sm.ExecuteAction(*actionIdOpt);
            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(executed);
            result["actionId"] = BridgeJson::String(*actionIdOpt);
            if (const char* hint = sm.GetShortcutHint(*actionIdOpt))
                result["shortcutHint"] = BridgeJson::String(hint);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        BridgeRpcResponse HandleUiCapturePreview(const EditorBridgeCommandContext& ctx, const BridgeJsonObject& params)
        {
            if (!ImGuiManager::IsCreated())
                return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

            const auto panelIdOpt = BridgeJson::GetString(params, "panelId");
            if (!panelIdOpt || panelIdOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "editor.ui.capture_preview requires string field 'panelId'.");

            auto* panel = FindPanelByIdentifier(*panelIdOpt);
            auto* editor = dynamic_cast<ResourceEditorInterface*>(panel);
            if (!editor)
                return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Resource editor panel '" + *panelIdOpt + "' was not found.");
            if (!editor->IsOpen())
                return BridgeRpcResponse::Fail("PANEL_NOT_OPEN", "Panel '" + *panelIdOpt + "' must be open so its preview viewport renders.");

            PreviewViewportWidget* preview = editor->GetPreviewViewportWidget();
            if (!preview)
                return BridgeRpcResponse::Fail("PREVIEW_UNAVAILABLE", "Panel '" + *panelIdOpt + "' does not expose a 3D preview viewport.");

            Engine::RHITexture* texture = preview->GetPreviewRHITexture();
            Engine::RHI* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
            if (!rhi || !texture)
                return BridgeRpcResponse::Fail("PREVIEW_TEXTURE_UNAVAILABLE", "Preview render target has not rendered a frame yet.");

            std::filesystem::path outputPath;
            if (const auto requestedPath = BridgeJson::GetString(params, "path"); requestedPath && !requestedPath->empty())
            {
                if (!ResolveProjectSafePath(ctx.ProjectRoot, *requestedPath, outputPath))
                    return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Preview screenshot path must stay inside the active project root.");
            }
            else
            {
                const std::string slug = SanitizeFilenameToken(Engine::Unicode::WideToUtf8(editor->GetName()));
                outputPath = ctx.ProjectRoot / L"Saved" / L"Screenshots" / Engine::Utf8ToPath("preview_" + slug + ".png");
            }

            const bool allowFloat = BridgeJson::GetBool(params, "allowFloatConversion").value_or(true);
            const Engine::TexturePngCaptureResult capture = Engine::SaveTextureToPng(rhi, texture, outputPath, true, allowFloat);
            if (!capture.Succeeded())
            {
                return BridgeRpcResponse::Fail(
                    "CAPTURE_FAILED",
                    capture.Error.empty() ? "Panel preview PNG capture failed." : capture.Error);
            }

            std::error_code ec;
            const std::uint64_t fileBytes = std::filesystem::file_size(outputPath, ec);

            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["panelId"] = BridgeJson::String(Engine::Unicode::WideToUtf8(editor->GetName()));
            result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(outputPath.wstring()));
            result["width"] = BridgeJson::Uint(capture.Width);
            result["height"] = BridgeJson::Uint(capture.Height);
            result["bytes"] = BridgeJson::Uint(ec ? 0ULL : fileBytes);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        const ScopedEditorBridgeCommandRegistrar s_UiListPanels({
            "editor.ui.list_panels",
            "List registered Editor UI panels with open/focus state, active target resource, dirty/undo flags, and owning plugin ID.",
            R"({"type":"object","properties":{"openOnly":{"type":"boolean"},"resourceEditorsOnly":{"type":"boolean"},"ownerPluginId":{"type":"string"}}})",
            "", L"", EBridgeCommandOrigin::Core, true, false, HandleUiListPanels
        });

        const ScopedEditorBridgeCommandRegistrar s_UiOpenAsset({
            "editor.ui.open_asset",
            "Open a project asset inside its matching live Resource Editor panel (Timeline, VFX, Particle, Animator, Material, Model, etc.).",
            R"({"type":"object","required":["path"],"properties":{"path":{"type":"string"},"panelId":{"type":"string"},"discardUnsaved":{"type":"boolean"},"immediate":{"type":"boolean"}}})",
            "", L"", EBridgeCommandOrigin::Core, false, false, HandleUiOpenAsset
        });

        const ScopedEditorBridgeCommandRegistrar s_UiFocusPanel({
            "editor.ui.focus_panel",
            "Open and focus an Editor UI panel by panelId or display title.",
            R"({"type":"object","required":["panelId"],"properties":{"panelId":{"type":"string"},"openIfClosed":{"type":"boolean"}}})",
            "", L"", EBridgeCommandOrigin::Core, false, false, HandleUiFocusPanel
        });

        const ScopedEditorBridgeCommandRegistrar s_UiClosePanel({
            "editor.ui.close_panel",
            "Close an Editor UI panel safely (blocks if unsaved resource edits exist unless discardUnsaved is true).",
            R"({"type":"object","required":["panelId"],"properties":{"panelId":{"type":"string"},"discardUnsaved":{"type":"boolean"}}})",
            "", L"", EBridgeCommandOrigin::Core, false, false, HandleUiClosePanel
        });

        const ScopedEditorBridgeCommandRegistrar s_UiSaveResource({
            "editor.ui.save_resource",
            "Save the active document of an open Resource Editor panel using the panel's own save action.",
            R"({"type":"object","required":["panelId"],"properties":{"panelId":{"type":"string"}}})",
            "", L"", EBridgeCommandOrigin::Core, false, false, HandleUiSaveResource
        });

        const ScopedEditorBridgeCommandRegistrar s_UiHistory({
            "editor.ui.history",
            "Undo or redo document edits inside a specific Resource Editor panel's local CommandHistory.",
            R"({"type":"object","required":["panelId","action"],"properties":{"panelId":{"type":"string"},"action":{"type":"string","enum":["undo","redo"]},"steps":{"type":"integer","minimum":1,"maximum":50}}})",
            "", L"", EBridgeCommandOrigin::Core, false, true, HandleUiHistory
        });

        const ScopedEditorBridgeCommandRegistrar s_UiTriggerShortcut({
            "editor.ui.trigger_shortcut",
            "Execute a registered ShortcutManager EditorAction by actionId (optionally focusing target panelId first).",
            R"({"type":"object","required":["actionId"],"properties":{"actionId":{"type":"string"},"panelId":{"type":"string"}}})",
            "", L"", EBridgeCommandOrigin::Core, false, false, HandleUiTriggerShortcut
        });

        const ScopedEditorBridgeCommandRegistrar s_UiCapturePreview({
            "editor.ui.capture_preview",
            "Capture an open Resource Editor panel's non-PIE 3D PreviewViewportWidget render target to a PNG file.",
            R"({"type":"object","required":["panelId"],"properties":{"panelId":{"type":"string"},"path":{"type":"string"},"allowFloatConversion":{"type":"boolean"}}})",
            "", L"", EBridgeCommandOrigin::Core, true, false, HandleUiCapturePreview
        });
    }
}
