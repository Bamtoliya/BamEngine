#include "EditorBridgeServiceInternal.h"

namespace Editor
{
    EditorBridgeService::EditorBridgeService()
        : m_Telemetry(std::make_unique<EditorBridgeTelemetry>())
        , m_AssetImport(std::make_unique<EditorBridgeAssetImport>())
    {
    }

    EditorBridgeService::~EditorBridgeService()
    {
        Stop();
    }

    void EditorBridgeService::SyncEnabledState(bool desiredEnabled, const std::filesystem::path& projectRoot)
    {
        const std::filesystem::path normalizedRoot = projectRoot.empty()
            ? std::filesystem::path{}
            : Engine::PlatformPath::Normalize(projectRoot);

        if (!desiredEnabled || normalizedRoot.empty())
        {
            if (m_Server.IsRunning())
            {
                const std::uint16_t port = m_Server.GetPort();
                m_Server.Stop();
                BAM_LOG(Info, "Editor", "AIBridge", "Stopped AI Agent Bridge on 127.0.0.1:{}", port);
            }
            if (m_Telemetry)
                m_Telemetry->Reset();
            if (m_AssetImport)
                m_AssetImport->Reset();
            m_ActiveProjectRoot.clear();
            m_StartFailedForCurrentConfig = false;
            return;
        }

        if (m_Server.IsRunning() && m_ActiveProjectRoot == normalizedRoot)
        {
            return;
        }

        if (m_ActiveProjectRoot != normalizedRoot)
        {
            m_StartFailedForCurrentConfig = false;
        }

        if (m_StartFailedForCurrentConfig)
        {
            return;
        }

        if (m_Server.IsRunning())
        {
            m_Server.Stop();
        }

        std::string startError;
        if (m_Server.Start(normalizedRoot, &startError))
        {
            m_ActiveProjectRoot = normalizedRoot;
            m_StartFailedForCurrentConfig = false;
            BAM_LOG(Info, "Editor", "AIBridge", "AI Agent Bridge listening on 127.0.0.1:{} (discovery: {})",
                m_Server.GetPort(), Engine::Unicode::WideToUtf8(m_Server.GetDiscoveryFilePath().wstring()));
        }
        else
        {
            m_ActiveProjectRoot = normalizedRoot;
            m_StartFailedForCurrentConfig = true;
            BAM_LOG(Warn, "Editor", "AIBridge", "Failed to start AI Agent Bridge: {}", startError);
        }
    }

    void EditorBridgeService::UpdateMainThread(std::size_t maxPerFrame)
    {
        if (m_Telemetry)
        {
            const float dt = Engine::TimeManager::IsCreated() ? Engine::TimeManager::Get().GetDeltaTime() : 0.0f;
            m_Telemetry->TickFrame(dt, IsSceneLoadingNow());
        }

        if (!m_Server.IsRunning())
            return;

        // 열린 패널 집합이 바뀔 때만 카탈로그 리비전을 올려 adaptive MCP 클라이언트가 즉시 패널 도구를 동기화하게 한다.
        if (ImGuiManager::IsCreated())
        {
            std::uint64_t sig = 14695981039346656037ULL;
            for (const auto* panel : ImGuiManager::Get().GetImGuiPanels())
            {
                if (!panel || !panel->IsOpen()) continue;
                for (const wchar_t ch : panel->GetName())
                {
                    sig ^= static_cast<std::uint64_t>(ch);
                    sig *= 1099511628211ULL;
                }
                sig ^= 0xFFULL;
                sig *= 1099511628211ULL;
            }
            if (!m_HasOpenPanelsSignature)
            {
                m_LastOpenPanelsSignature = sig;
                m_HasOpenPanelsSignature = true;
            }
            else if (sig != m_LastOpenPanelsSignature)
            {
                m_LastOpenPanelsSignature = sig;
                EditorBridgeCommandRegistry::BumpCatalogRevision();
            }
        }

        m_Server.ProcessMainThreadQueueAsync(
            [this](const std::string& method, const BridgeJsonObject& params)
            {
                return DispatchRpcAsync(method, params);
            },
            maxPerFrame
        );
    }

    void EditorBridgeService::Stop()
    {
        if (m_Server.IsRunning())
        {
            const std::uint16_t port = m_Server.GetPort();
            m_Server.Stop();
            BAM_LOG(Info, "Editor", "AIBridge", "Stopped AI Agent Bridge on 127.0.0.1:{}", port);
        }
        if (m_Telemetry)
            m_Telemetry->Reset();
        if (m_AssetImport)
            m_AssetImport->Reset();
        m_ActiveProjectRoot.clear();
        m_StartFailedForCurrentConfig = false;
    }

    namespace
    {
        bool IsBridgeOwnerPluginEnabled(std::string_view ownerPluginId)
        {
            if (ownerPluginId.empty())
                return true;

            if (ImGuiManager::IsCreated())
            {
                const auto& host = ImGuiManager::Get().GetPluginHost();
                for (std::size_t i = 0; i < host.GetCount(); ++i)
                {
                    const auto& entry = host.GetEntry(i);
                    if (entry.Id != ownerPluginId)
                        continue;

                    // 단독 Editor 패널/라이프사이클 DLL(런타임 모듈 없음)은 PluginHost 로드 상태가 활성 기준이다.
                    if (!entry.HasRuntimeModule)
                        return host.GetStatus(i).IsLoaded;

                    if (!entry.BinaryPath.empty() && !host.GetStatus(i).IsLoaded)
                        return false;
                    break;
                }
            }

            if (ProjectSessionManager::IsCreated() && !ProjectSessionManager::Get().IsPluginEnabled(ownerPluginId))
                return false;

            return true;
        }

        const char* CommandOriginToString(EBridgeCommandOrigin origin) noexcept
        {
            switch (origin)
            {
            case EBridgeCommandOrigin::BuiltinPlugin: return "builtin";
            case EBridgeCommandOrigin::CustomPlugin: return "custom";
            case EBridgeCommandOrigin::Core:
            default: return "core";
            }
        }
    }

    EditorBridgeServer::AsyncRpcResult EditorBridgeService::DispatchRpcAsync(const std::string& method, const BridgeJsonObject& params)
    {
        if (method == "viewport.capture")
            return HandleViewportCaptureAsync(params);
        if (m_Telemetry && method == "telemetry.readback_render_target")
            return m_Telemetry->HandleReadbackRenderTargetAsync(params);
        if (method == "bridge.invoke")
        {
            const auto innerMethod = BridgeJson::GetString(params, "method");
            if (!innerMethod || innerMethod->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "bridge.invoke requires non-empty string field 'method'.");
            if (*innerMethod == "bridge.invoke")
                return BridgeRpcResponse::Fail("INVALID_VALUE", "bridge.invoke cannot recursively invoke 'bridge.invoke'.");
            BridgeJsonObject invokeParams;
            if (const auto* rawParams = BridgeJson::Find(params, "params"))
            {
                if (!rawParams->is_object())
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "bridge.invoke 'params' must be a JSON object when provided.");
                invokeParams = rawParams->get_object();
            }
            return DispatchRpcAsync(*innerMethod, invokeParams);
        }
        return DispatchRpc(method, params);
    }

    BridgeRpcResponse EditorBridgeService::DispatchRpc(const std::string& method, const BridgeJsonObject& params)
    {
        if (method == "bridge.ping") return HandleBridgePing();
        if (method == "bridge.list_commands") return HandleBridgeListCommands(params);
        if (method == "bridge.invoke") return HandleBridgeInvoke(params);
        if (method == "editor.get_state") return HandleEditorGetState();
        if (method == "editor.get_logs") return HandleEditorGetLogs(params);
        if (method == "editor.get_stats") return HandleEditorGetStats();
        if (method == "schema.get") return HandleSchemaGet(params);
        if (method == "assets.list") return HandleAssetsList(params);
        if (method == "assets.reload") return HandleAssetsReload(params);
        if (method == "assets.reimport") return HandleAssetsReimport(params);
        if (method == "assets.validate") return HandleAssetsValidate(params);
        if (m_AssetImport)
        {
            if (method == "assets.import") return m_AssetImport->HandleAssetsImport(params);
            if (method == "assets.import_status") return m_AssetImport->HandleAssetsImportStatus(params);
        }
        if (method == "shader.check") return HandleShaderCheck(params);
        if (method == "shader.compile_graph") return HandleShaderCompileGraph(params);

        if (method == "scene.get_hierarchy") return HandleSceneGetHierarchy(params);
        if (method == "scene.inspect_entity") return HandleSceneInspectEntity(params);
        if (method == "scene.validate") return HandleSceneValidate();
        if (method == "scene.create_entity") return HandleSceneMutationSingle("create_entity", params);
        if (method == "scene.delete_entity") return HandleSceneMutationSingle("delete_entity", params);
        if (method == "scene.reparent_entity") return HandleSceneMutationSingle("reparent_entity", params);
        if (method == "scene.add_component") return HandleSceneMutationSingle("add_component", params);
        if (method == "scene.patch_component") return HandleSceneMutationSingle("patch_component", params);
        if (method == "scene.remove_component") return HandleSceneMutationSingle("remove_component", params);
        if (method == "scene.instantiate_prefab") return HandleSceneMutationSingle("instantiate_prefab", params);
        if (method == "scene.instantiate_model") return HandleSceneMutationSingle("instantiate_model", params);
        if (method == "scene.batch") return HandleSceneBatch(params);
        if (method == "scene.save") return HandleSceneSave(params);
        if (method == "scene.open") return HandleSceneOpen(params);
        if (method == "prefab.create") return HandlePrefabCreate(params);
        if (method == "scene.duplicate_entity") return HandleSceneDuplicateEntity(params);
        if (method == "scene.raycast") return HandleSceneRaycast(params);
        if (method == "scene.get_bounds") return HandleSceneGetBounds(params);
        if (method == "editor.select_entities") return HandleEditorSelectEntities(params);
        if (method == "editor.undo_redo") return HandleEditorUndoRedo(params);

        if (method == "viewport.capture") return HandleViewportCapture(params);
        if (method == "viewport.get_camera") return HandleViewportGetCamera();
        if (method == "viewport.set_camera") return HandleViewportSetCamera(params);
        if (method == "viewport.get_debug_options") return HandleViewportGetDebugOptions();
        if (method == "viewport.set_debug_options") return HandleViewportSetDebugOptions(params);
        if (method == "viewport.get_render_settings") return HandleViewportGetRenderSettings();
        if (method == "viewport.set_render_settings") return HandleViewportSetRenderSettings(params);
        if (method == "viewport.get_post_process") return HandleViewportGetPostProcess();
        if (method == "viewport.set_post_process") return HandleViewportSetPostProcess(params);
        if (method == "viewport.get_screen_effects") return HandleViewportGetScreenEffects();
        if (method == "viewport.control_screen_effect") return HandleViewportControlScreenEffect(params);
        if (method == "pie.control") return HandlePieControl(params);
        if (method == "pie.inject_input") return HandlePieInjectInput(params);
        if (method == "pie.set_time_scale") return HandlePieSetTimeScale(params);

        if (method == "terrain.get_info") return HandleTerrainGetInfo(params);
        if (method == "terrain.sample_height") return HandleTerrainSampleHeight(params);
        if (method == "terrain.sculpt") return HandleTerrainSculpt(params);
        if (method == "terrain.paint_layer") return HandleTerrainPaintLayer(params);

        if (m_Telemetry)
        {
            if (method == "telemetry.start_perf_capture") return m_Telemetry->HandleStartPerfCapture(params);
            if (method == "telemetry.get_perf_capture") return m_Telemetry->HandleGetPerfCapture(params);
            if (method == "telemetry.get_runtime_info") return m_Telemetry->HandleGetRuntimeInfo();
            if (method == "telemetry.get_render_graph_stats") return m_Telemetry->HandleGetRenderGraphStats(params);
            if (method == "telemetry.exec_console") return m_Telemetry->HandleExecConsole(params);
            if (method == "telemetry.list_cvars") return m_Telemetry->HandleListCVars(params);
            if (method == "telemetry.inspect_lighting_buffer") return m_Telemetry->HandleInspectLightingBuffer(params);
        }

        BridgeRpcResponse dynamicResponse;
        if (EditorBridgeCommandRegistry::TryDispatch(
                method,
                params,
                m_ActiveProjectRoot,
                [](std::string_view ownerId) { return IsBridgeOwnerPluginEnabled(ownerId); },
                dynamicResponse))
        {
            return dynamicResponse;
        }

        return BridgeRpcResponse::Fail("METHOD_NOT_FOUND", "Unknown RPC method: " + method, -32601);
    }

    BridgeRpcResponse EditorBridgeService::HandleBridgePing()
    {
        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["protocolVersion"] = BridgeJson::Uint(1);
        result["pid"] = BridgeJson::Uint(GetCurrentProcessIdValue());
        result["port"] = BridgeJson::Uint(m_Server.GetPort());
        result["projectRoot"] = BridgeJson::String(Engine::Unicode::WideToUtf8(m_ActiveProjectRoot.wstring()));
        result["commandsRevision"] = BridgeJson::Uint(EditorBridgeCommandRegistry::GetCatalogRevision());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleBridgeListCommands(const BridgeJsonObject& params)
    {
        const bool includeDisabled = BridgeJson::GetBool(params, "includeDisabled").value_or(false);
        const bool readOnlyOnly = BridgeJson::GetBool(params, "readOnlyOnly").value_or(false);
        const auto prefixFilter = BridgeJson::GetString(params, "prefix");
        const auto ownerFilter = BridgeJson::GetString(params, "ownerPluginId");
        const std::string prefixLower = prefixFilter ? Engine::ToLowerAscii(*prefixFilter) : std::string{};

        const auto snapshot = EditorBridgeCommandRegistry::GetSnapshot(
            [](std::string_view ownerId) { return IsBridgeOwnerPluginEnabled(ownerId); },
            includeDisabled);

        BridgeJsonArray commands;
        commands.reserve(snapshot.size());
        for (const auto& desc : snapshot)
        {
            if (readOnlyOnly && !desc.ReadOnly)
                continue;
            if (!prefixLower.empty() && !Engine::ToLowerAscii(desc.Method).starts_with(prefixLower))
                continue;
            if (ownerFilter && !ownerFilter->empty() && desc.OwnerPluginId != *ownerFilter)
                continue;

            const bool enabled = IsBridgeOwnerPluginEnabled(desc.OwnerPluginId);
            bool panelOpen = true;
            if (!desc.TargetPanelId.empty())
            {
                panelOpen = false;
                if (ImGuiManager::IsCreated())
                {
                    if (auto* targetPanel = ImGuiManager::Get().GetImGuiPanel(desc.TargetPanelId))
                        panelOpen = targetPanel->IsOpen();
                }
            }

            BridgeJsonValue schemaVal;
            if (desc.InputSchemaJson.empty() || !BridgeJson::Parse(desc.InputSchemaJson, schemaVal) || !schemaVal.is_object())
            {
                BridgeJsonObject defaultSchema;
                defaultSchema["type"] = BridgeJson::String("object");
                schemaVal = BridgeJson::Object(std::move(defaultSchema));
            }

            BridgeJsonObject item;
            item["method"] = BridgeJson::String(desc.Method);
            item["mcpToolName"] = BridgeJson::String(EditorBridgeCommandRegistry::ToMcpToolName(desc.Method));
            item["summary"] = BridgeJson::String(desc.Summary);
            item["inputSchema"] = std::move(schemaVal);
            item["ownerPluginId"] = BridgeJson::String(desc.OwnerPluginId);
            item["targetPanelId"] = BridgeJson::String(Engine::Unicode::WideToUtf8(desc.TargetPanelId));
            item["panelOpen"] = BridgeJson::Bool(panelOpen);
            item["origin"] = BridgeJson::String(CommandOriginToString(desc.Origin));
            item["readOnly"] = BridgeJson::Bool(desc.ReadOnly);
            item["supportsUndo"] = BridgeJson::Bool(desc.SupportsUndo);
            item["enabled"] = BridgeJson::Bool(enabled);
            commands.push_back(BridgeJson::Object(std::move(item)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["commandsRevision"] = BridgeJson::Uint(EditorBridgeCommandRegistry::GetCatalogRevision());
        result["count"] = BridgeJson::Uint(commands.size());
        result["commands"] = BridgeJson::Array(std::move(commands));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleBridgeInvoke(const BridgeJsonObject& params)
    {
        const auto methodOpt = BridgeJson::GetString(params, "method");
        if (!methodOpt || methodOpt->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "bridge.invoke requires non-empty string field 'method'.");

        if (*methodOpt == "bridge.invoke")
            return BridgeRpcResponse::Fail("INVALID_VALUE", "bridge.invoke cannot recursively invoke 'bridge.invoke'.");

        BridgeJsonObject invokeParams;
        if (const auto* rawParams = BridgeJson::Find(params, "params"))
        {
            if (!rawParams->is_object())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "bridge.invoke 'params' must be a JSON object when provided.");
            invokeParams = rawParams->get_object();
        }
        return DispatchRpc(*methodOpt, invokeParams);
    }

    BridgeRpcResponse EditorBridgeService::HandleEditorGetState()
    {
        BridgeJsonObject result;
        result["projectRoot"] = BridgeJson::String(Engine::Unicode::WideToUtf8(m_ActiveProjectRoot.wstring()));
        result["projectName"] = BridgeJson::String(Engine::Unicode::WideToUtf8(m_ActiveProjectRoot.filename().wstring()));
        result["bridgePort"] = BridgeJson::Uint(m_Server.GetPort());
        result["commandsRevision"] = BridgeJson::Uint(EditorBridgeCommandRegistry::GetCatalogRevision());
        result["sceneLoading"] = BridgeJson::Bool(IsSceneLoadingNow());
        result["hotReloading"] = BridgeJson::Bool(IsHotReloadingNow());
        result["inPrefabMode"] = BridgeJson::Bool(PrefabModeManager::IsCreated() && PrefabModeManager::Get().IsInPrefabMode());
        result["playState"] = BridgeJson::String(PIEManager::IsCreated() ? PlayStateToString(PIEManager::Get().GetState()) : "Edit");

        auto& app = Application::Get();
        const auto& history = app.GetEditHistory();
        result["canUndo"] = BridgeJson::Bool(history.CanUndo());
        result["canRedo"] = BridgeJson::Bool(history.CanRedo());
        result["dirty"] = BridgeJson::Bool(history.HasUnsavedChanges());
        if (m_Telemetry)
            result["lastSceneLoad"] = BridgeJson::Object(m_Telemetry->BuildLastSceneLoadJson());

        if (auto* doc = app.GetSceneDocument())
        {
            result["scenePath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(doc->GetPath().wstring()));
        }
        else
        {
            result["scenePath"] = BridgeJson::String("");
        }

        if (SceneManager::IsCreated())
        {
            if (auto* scene = SceneManager::Get().GetCurrentScene())
            {
                result["sceneName"] = BridgeJson::String(Engine::Unicode::WideToUtf8(scene->GetName()));
                result["entityCount"] = BridgeJson::Uint(CollectSortedEntities(*scene).size());
            }
            else
            {
                result["sceneName"] = BridgeJson::String("");
                result["entityCount"] = BridgeJson::Uint(0);
            }
        }
        else
        {
            result["sceneName"] = BridgeJson::String("");
            result["entityCount"] = BridgeJson::Uint(0);
        }

        if (ImGuiManager::IsCreated())
        {
            result["unresolvedMissingResources"] = BridgeJson::Uint(ImGuiManager::Get().GetUnresolvedMissingResourceCount());
        }

        if (const auto* viewport = SceneViewportPanel::GetActiveSceneViewport())
        {
            if (const auto position = viewport->GetEditorCameraPosition()) result["cameraPosition"] = Vec3ToJson(*position);
            if (const auto forward = viewport->GetEditorCameraForward()) result["cameraForward"] = Vec3ToJson(*forward);
        }

        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleEditorGetLogs(const BridgeJsonObject& params)
    {
        std::size_t limit = 100;
        if (const auto requested = BridgeJson::GetUint64(params, "limit"))
        {
            limit = static_cast<std::size_t>(std::clamp<std::uint64_t>(*requested, 1, 500));
        }

        Engine::ELogLevel minLevel = Engine::ELogLevel::Trace;
        if (const auto levelStr = BridgeJson::GetString(params, "minLevel"))
        {
            minLevel = ParseLogLevel(*levelStr);
        }

        const auto entries = Engine::Logger::SnapshotRecentEntries(limit, minLevel);
        BridgeJsonArray array;
        array.reserve(entries.size());
        for (const auto& entry : entries)
        {
            BridgeJsonObject obj;
            obj["timestamp"] = BridgeJson::String(FormatTimestampIso8601(entry.Timestamp));
            obj["level"] = BridgeJson::String(LogLevelToString(entry.Level));
            obj["source"] = BridgeJson::String(entry.Source);
            obj["category"] = BridgeJson::String(entry.Category);
            obj["message"] = BridgeJson::String(entry.Message);
            if (!entry.FileName.empty())
                obj["file"] = BridgeJson::String(entry.FileName);
            if (entry.Line != 0)
                obj["line"] = BridgeJson::Uint(entry.Line);
            array.push_back(BridgeJson::Object(std::move(obj)));
        }

        BridgeJsonObject result;
        result["count"] = BridgeJson::Uint(array.size());
        result["entries"] = BridgeJson::Array(std::move(array));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSchemaGet(const BridgeJsonObject& params)
    {
        std::filesystem::path schemaPath = m_ActiveProjectRoot / L"Config" / L"engine-schema.json";
        std::error_code ec;
        if (!std::filesystem::exists(schemaPath, ec) || ec)
        {
            const std::filesystem::path engineSchema = Engine::PlatformPath::GetEngineRoot() / L"Config" / L"engine-schema.json";
            if (std::filesystem::exists(engineSchema, ec) && !ec)
            {
                schemaPath = engineSchema;
            }
            else
            {
                return BridgeRpcResponse::Fail("SCHEMA_NOT_FOUND",
                    "engine-schema.json was not found in project or engine Config directory.");
            }
        }

        std::ifstream input(schemaPath, std::ios::binary);
        if (!input.is_open())
        {
            return BridgeRpcResponse::Fail("SCHEMA_READ_FAILED", "Could not open engine-schema.json.");
        }
        std::ostringstream buffer;
        buffer << input.rdbuf();

        BridgeJsonValue schemaDoc;
        if (!BridgeJson::Parse(buffer.str(), schemaDoc) || !schemaDoc.is_object())
        {
            return BridgeRpcResponse::Fail("SCHEMA_PARSE_FAILED", "engine-schema.json is not a valid JSON object.");
        }

        const auto filterType = BridgeJson::GetString(params, "type");
        const auto filterComponent = BridgeJson::GetString(params, "component");
        const auto query = BridgeJson::GetString(params, "query");

        if (filterType || filterComponent)
        {
            const std::string target = filterComponent ? *filterComponent : *filterType;
            const std::string targetLower = Engine::ToLowerAscii(target);
            const auto& rootObj = schemaDoc.get_object();
            if (const BridgeJsonValue* typesVal = BridgeJson::Find(rootObj, "types"); typesVal && typesVal->is_array())
            {
                for (const auto& typeItem : typesVal->get_array())
                {
                    if (!typeItem.is_object()) continue;
                    const auto& typeObj = typeItem.get_object();
                    const auto qName = BridgeJson::GetString(typeObj, "qualifiedName");
                    const auto sName = BridgeJson::GetString(typeObj, "name");
                    if ((qName && Engine::ToLowerAscii(*qName) == targetLower) ||
                        (sName && Engine::ToLowerAscii(*sName) == targetLower))
                    {
                        BridgeJsonObject out;
                        out["schemaPath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(schemaPath.wstring()));
                        out["type"] = typeItem;
                        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
                    }
                }
            }
            return BridgeRpcResponse::Fail("TYPE_NOT_FOUND", "Type '" + target + "' was not found in engine-schema.json.");
        }

        if (query && !query->empty())
        {
            const std::string needle = Engine::ToLowerAscii(*query);
            BridgeJsonArray matches;
            const auto& rootObj = schemaDoc.get_object();
            if (const BridgeJsonValue* typesVal = BridgeJson::Find(rootObj, "types"); typesVal && typesVal->is_array())
            {
                for (const auto& typeItem : typesVal->get_array())
                {
                    if (!typeItem.is_object()) continue;
                    const auto& typeObj = typeItem.get_object();
                    const auto qName = BridgeJson::GetString(typeObj, "qualifiedName");
                    if (qName && Engine::ToLowerAscii(*qName).find(needle) != std::string::npos)
                    {
                        matches.push_back(typeItem);
                    }
                }
            }
            BridgeJsonObject out;
            out["schemaPath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(schemaPath.wstring()));
            out["count"] = BridgeJson::Uint(matches.size());
            out["matches"] = BridgeJson::Array(std::move(matches));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
        }

        // 필터가 없으면 컨텍스트 폭증을 막기 위해 요약(컴포넌트 이름 목록 + 개수) 반환
        BridgeJsonArray componentNames;
        const auto& rootObj = schemaDoc.get_object();
        std::size_t totalTypes = 0;
        std::size_t totalEnums = 0;
        if (const BridgeJsonValue* typesVal = BridgeJson::Find(rootObj, "types"); typesVal && typesVal->is_array())
        {
            totalTypes = typesVal->get_array().size();
            for (const auto& typeItem : typesVal->get_array())
            {
                if (!typeItem.is_object()) continue;
                const auto& typeObj = typeItem.get_object();
                if (BridgeJson::GetBool(typeObj, "isComponent").value_or(false))
                {
                    if (const auto qName = BridgeJson::GetString(typeObj, "qualifiedName"))
                        componentNames.push_back(BridgeJson::String(*qName));
                }
            }
        }
        if (const BridgeJsonValue* enumsVal = BridgeJson::Find(rootObj, "enums"); enumsVal && enumsVal->is_array())
        {
            totalEnums = enumsVal->get_array().size();
        }

        BridgeJsonObject out;
        out["schemaPath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(schemaPath.wstring()));
        out["typeCount"] = BridgeJson::Uint(totalTypes);
        out["enumCount"] = BridgeJson::Uint(totalEnums);
        out["componentCount"] = BridgeJson::Uint(componentNames.size());
        out["components"] = BridgeJson::Array(std::move(componentNames));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
    }

    BridgeRpcResponse EditorBridgeService::HandleAssetsList(const BridgeJsonObject& params)
    {
        const std::filesystem::path assetRoot = Engine::PlatformPath::Normalize(Engine::PlatformPath::GetProjectAssetRoot());
        std::filesystem::path scanRoot = assetRoot;

        if (const auto subdir = BridgeJson::GetString(params, "subdir"); subdir && !subdir->empty())
        {
            if (!ResolveProjectSafePath(assetRoot, *subdir, scanRoot))
            {
                return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Requested subdir escapes the project Assets directory.");
            }
        }

        const auto extensionFilter = BridgeJson::GetString(params, "extension");
        const std::string extLower = extensionFilter ? Engine::ToLowerAscii(*extensionFilter) : "";
        const auto query = BridgeJson::GetString(params, "query");
        const std::string queryLower = query ? Engine::ToLowerAscii(*query) : "";
        std::size_t limit = 200;
        if (const auto reqLimit = BridgeJson::GetUint64(params, "limit"))
        {
            limit = static_cast<std::size_t>(std::clamp<std::uint64_t>(*reqLimit, 1, 1000));
        }

        std::error_code ec;
        if (!std::filesystem::exists(scanRoot, ec) || ec)
        {
            return BridgeRpcResponse::Fail("DIRECTORY_NOT_FOUND", "Requested assets directory does not exist.");
        }

        struct AssetItem
        {
            std::string Uri;
            std::string RelativePath;
            std::uint64_t SizeBytes = 0;
        };
        std::vector<AssetItem> items;
        bool truncated = false;

        for (auto it = std::filesystem::recursive_directory_iterator(scanRoot, std::filesystem::directory_options::skip_permission_denied, ec);
             !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
        {
            if (!it->is_regular_file(ec) || ec) continue;
            const std::filesystem::path rel = std::filesystem::relative(it->path(), assetRoot, ec);
            if (ec) continue;

            const std::string relUtf8 = NormalizeSlashes(Engine::Unicode::WideToUtf8(rel.wstring()));
            if (!extLower.empty())
            {
                const std::string relLower = Engine::ToLowerAscii(relUtf8);
                if (!relLower.ends_with(extLower)) continue;
            }
            if (!queryLower.empty())
            {
                if (Engine::ToLowerAscii(relUtf8).find(queryLower) == std::string::npos) continue;
            }

            if (items.size() >= limit)
            {
                truncated = true;
                break;
            }

            const auto size = it->file_size(ec);
            items.push_back({ "Project://" + relUtf8, relUtf8, ec ? 0ULL : static_cast<std::uint64_t>(size) });
        }

        std::sort(items.begin(), items.end(), [](const AssetItem& a, const AssetItem& b)
        {
            return a.RelativePath < b.RelativePath;
        });

        BridgeJsonArray arr;
        arr.reserve(items.size());
        for (auto& item : items)
        {
            BridgeJsonObject obj;
            obj["uri"] = BridgeJson::String(std::move(item.Uri));
            obj["relativePath"] = BridgeJson::String(std::move(item.RelativePath));
            obj["sizeBytes"] = BridgeJson::Uint(item.SizeBytes);
            arr.push_back(BridgeJson::Object(std::move(obj)));
        }

        BridgeJsonObject result;
        result["count"] = BridgeJson::Uint(arr.size());
        result["truncated"] = BridgeJson::Bool(truncated);
        result["assets"] = BridgeJson::Array(std::move(arr));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleAssetsReload(const BridgeJsonObject& params)
    {
        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "assets.reload requires string field 'path'.");

        std::filesystem::path resolvedPath;
        if (!ResolveAssetPathInsideAssets(*requestedPath, resolvedPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Asset path must stay inside the project Assets directory.");

        std::error_code ec;
        if (!std::filesystem::is_regular_file(resolvedPath, ec) || ec)
            return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Asset file does not exist: " + Engine::Unicode::WideToUtf8(resolvedPath.wstring()));

        std::string kind;
        std::string errorCode;
        std::string errorMessage;
        if (!TriggerAssetReloadOrRecompile(resolvedPath, kind, errorCode, errorMessage))
            return BridgeRpcResponse::Fail(errorCode, errorMessage);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(resolvedPath.wstring()));
        result["kind"] = BridgeJson::String(kind);
        result["reloaded"] = BridgeJson::Bool(true);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleAssetsReimport(const BridgeJsonObject& params)
    {
        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "assets.reimport requires string field 'path'.");

        std::filesystem::path resolvedPath;
        if (!ResolveAssetPathInsideAssets(*requestedPath, resolvedPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Asset path must stay inside the project Assets directory.");

        std::error_code ec;
        if (!std::filesystem::is_regular_file(resolvedPath, ec) || ec)
            return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Asset file does not exist: " + Engine::Unicode::WideToUtf8(resolvedPath.wstring()));

        std::filesystem::path targetPath = resolvedPath;
        const std::string filenameUtf8 = Engine::Unicode::WideToUtf8(resolvedPath.filename().wstring());
        constexpr std::string_view importSuffix = ".bamimport.json";
        if (Engine::ToLowerAscii(filenameUtf8).ends_with(importSuffix))
        {
            const std::string companionName = filenameUtf8.substr(0, filenameUtf8.size() - importSuffix.size());
            if (companionName.empty())
                return BridgeRpcResponse::Fail("SOURCE_NOT_FOUND", "Could not derive companion source asset name from sidecar.");

            targetPath = resolvedPath.parent_path() / Engine::Unicode::Utf8ToWide(companionName);
            if (!std::filesystem::is_regular_file(targetPath, ec) || ec)
                return BridgeRpcResponse::Fail("SOURCE_NOT_FOUND", "Companion source asset does not exist: " + Engine::Unicode::WideToUtf8(targetPath.wstring()));
        }

        const std::string targetExtLower = Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(targetPath.extension().wstring()));
        if (m_AssetImport && (targetExtLower == ".gltf" || targetExtLower == ".glb" || targetExtLower == ".vrm" || targetExtLower == ".fbx" || targetExtLower == ".obj"))
            return m_AssetImport->HandleReimportModel(targetPath);

        std::string kind;
        std::string errorCode;
        std::string errorMessage;
        if (!TriggerAssetReloadOrRecompile(targetPath, kind, errorCode, errorMessage))
            return BridgeRpcResponse::Fail(errorCode, errorMessage);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(resolvedPath.wstring()));
        result["targetPath"] = BridgeJson::String(Engine::Unicode::WideToUtf8(targetPath.wstring()));
        result["kind"] = BridgeJson::String(kind);
        result["reimported"] = BridgeJson::Bool(true);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleAssetsValidate(const BridgeJsonObject& params)
    {
        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "assets.validate requires string field 'path'.");

        std::filesystem::path resolvedPath;
        if (!ResolveAssetPathInsideAssets(*requestedPath, resolvedPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Asset path must stay inside the project Assets directory.");

        std::error_code ec;
        if (!std::filesystem::is_regular_file(resolvedPath, ec) || ec)
            return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Asset file does not exist: " + Engine::Unicode::WideToUtf8(resolvedPath.wstring()));

        const std::uint64_t sizeBytes = std::filesystem::file_size(resolvedPath, ec);
        const std::string filenameUtf8 = Engine::Unicode::WideToUtf8(resolvedPath.filename().wstring());
        const std::string kind = ClassifyAssetKindFromFilename(filenameUtf8);

        BridgeJsonArray diagnostics;
        bool valid = true;

        if (Engine::ToLowerAscii(filenameUtf8).ends_with(".json"))
        {
            if (!ReadAndValidateJsonFile(resolvedPath, valid))
                return BridgeRpcResponse::Fail("ASSET_READ_FAILED", "Could not open asset file for validation.");

            if (!valid)
            {
                BridgeJsonObject diag;
                diag["severity"] = BridgeJson::String("error");
                diag["code"] = BridgeJson::String("INVALID_JSON");
                diag["message"] = BridgeJson::String("Asset file contains invalid JSON syntax.");
                diagnostics.push_back(BridgeJson::Object(std::move(diag)));
            }
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["valid"] = BridgeJson::Bool(valid);
        result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(resolvedPath.wstring()));
        result["kind"] = BridgeJson::String(kind);
        result["sizeBytes"] = BridgeJson::Uint(ec ? 0ULL : sizeBytes);
        result["diagnostics"] = BridgeJson::Array(std::move(diagnostics));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleShaderCheck(const BridgeJsonObject& params)
    {
        const auto requestedPath = BridgeJson::GetString(params, "path");
        if (!requestedPath || requestedPath->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "shader.check requires string field 'path'.");

        std::filesystem::path resolvedPath;
        if (!ResolveAssetPathInsideAssets(*requestedPath, resolvedPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Shader path must stay inside the project Assets directory.");

        std::error_code ec;
        if (!std::filesystem::is_regular_file(resolvedPath, ec) || ec)
            return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Shader file does not exist: " + Engine::Unicode::WideToUtf8(resolvedPath.wstring()));

        const std::string resolvedUtf8 = Engine::Unicode::WideToUtf8(resolvedPath.wstring());
        const std::string filenameLower = Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(resolvedPath.filename().wstring()));
        const std::string extLower = Engine::ToLowerAscii(Engine::Unicode::WideToUtf8(resolvedPath.extension().wstring()));

        if (extLower == ".hlsl" || extLower == ".hlsli")
        {
            if (!HotReloadManager::IsCreated())
                return BridgeRpcResponse::Fail("INVALID_STATE", "HotReloadManager is not initialized.");

            constexpr std::size_t kLogSnapshotLimit = 1024;
            const auto beforeEntries = Engine::Logger::SnapshotRecentEntries(kLogSnapshotLimit, Engine::ELogLevel::Warn);
            HotReloadManager::Get().GetShaderReloader().RecompileFile(resolvedPath);
            const auto afterEntries = Engine::Logger::SnapshotRecentEntries(kLogSnapshotLimit, Engine::ELogLevel::Warn);

            const std::size_t startIdx = FindNewLogStartIndex(beforeEntries, afterEntries);
            BridgeJsonArray diagnostics;
            std::uint64_t errorCount = 0;
            std::uint64_t warningCount = 0;

            for (std::size_t i = startIdx; i < afterEntries.size(); ++i)
            {
                const auto& entry = afterEntries[i];
                if (entry.Level == Engine::ELogLevel::Warn)
                    ++warningCount;
                else if (entry.Level >= Engine::ELogLevel::Error)
                    ++errorCount;
                else
                    continue;

                BridgeJsonObject diag;
                diag["severity"] = BridgeJson::String(Engine::ToLowerAscii(LogLevelToString(entry.Level)));
                diag["message"] = BridgeJson::String(entry.Message);
                diag["category"] = BridgeJson::String(entry.Category);
                diagnostics.push_back(BridgeJson::Object(std::move(diag)));
            }

            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["valid"] = BridgeJson::Bool(errorCount == 0);
            result["path"] = BridgeJson::String(resolvedUtf8);
            result["kind"] = BridgeJson::String("hlsl");
            result["errorCount"] = BridgeJson::Uint(errorCount);
            result["warningCount"] = BridgeJson::Uint(warningCount);
            result["diagnostics"] = BridgeJson::Array(std::move(diagnostics));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        if (filenameLower.ends_with(".bamshader.json"))
        {
            bool validJson = false;
            if (!ReadAndValidateJsonFile(resolvedPath, validJson))
                return BridgeRpcResponse::Fail("ASSET_READ_FAILED", "Could not open shader asset file for validation.");

            BridgeJsonArray diagnostics;
            std::uint64_t errorCount = 0;
            if (!validJson)
            {
                errorCount = 1;
                BridgeJsonObject diag;
                diag["severity"] = BridgeJson::String("error");
                diag["message"] = BridgeJson::String("Shader asset file contains invalid JSON syntax.");
                diag["category"] = BridgeJson::String("Shader");
                diagnostics.push_back(BridgeJson::Object(std::move(diag)));
            }

            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["valid"] = BridgeJson::Bool(errorCount == 0);
            result["path"] = BridgeJson::String(resolvedUtf8);
            result["kind"] = BridgeJson::String("bamshader");
            result["errorCount"] = BridgeJson::Uint(errorCount);
            result["warningCount"] = BridgeJson::Uint(0);
            result["diagnostics"] = BridgeJson::Array(std::move(diagnostics));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        }

        return BridgeRpcResponse::Fail("UNSUPPORTED_ASSET_TYPE", "shader.check only supports .hlsl, .hlsli, and .bamshader.json files.");
    }

    BridgeRpcResponse EditorBridgeService::HandleShaderCompileGraph(const BridgeJsonObject& params)
    {
        const auto requestedGraph = BridgeJson::GetString(params, "graphPath");
        if (!requestedGraph || requestedGraph->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "shader.compile_graph requires string field 'graphPath'.");

        std::filesystem::path graphPath;
        if (!ResolveAssetPathInsideAssets(*requestedGraph, graphPath))
            return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Graph path must stay inside the project Assets directory.");

        std::error_code ec;
        if (!std::filesystem::is_regular_file(graphPath, ec) || ec)
            return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Shader graph file does not exist: " + Engine::Unicode::WideToUtf8(graphPath.wstring()));

        if (!Engine::ReflectionRegistry::IsCreated())
            return BridgeRpcResponse::Fail("INVALID_STATE", "ReflectionRegistry is not initialized.");

        Engine::GraphRegistry graphRegistry;
        (void)graphRegistry.RegisterBuiltins();
        Engine::Graph graph(Engine::EGraphDomain::Shader);
        auto& refl = Engine::ReflectionRegistry::Get();
        const auto loadRes = Engine::LoadGraphJson(graphPath, graph, graphRegistry, refl.GetRegistry(), refl.GetPropertyCodecs());
        if (!loadRes.Succeeded())
        {
            const std::string err = !loadRes.GraphError.Message.empty()
                ? loadRes.GraphError.Message
                : (loadRes.SystemError ? loadRes.SystemError.message() : "Failed to load shader graph JSON.");
            return BridgeRpcResponse::Fail("GRAPH_LOAD_FAILED", err);
        }
        graph.RegisterDocumentNodes(graphRegistry);

        // Optional: update node texture slots (slot, name, defaultTexture) directly on Shader.TextureSample / slot-pin nodes.
        bool graphModified = false;
        if (const auto* nodeSlotsVal = BridgeJson::Find(params, "nodeSlots"); nodeSlotsVal && nodeSlotsVal->get_if<BridgeJsonArray>())
        {
            for (const auto& entryVal : nodeSlotsVal->get_array())
            {
                if (!entryVal.is_object()) continue;
                const auto& entry = entryVal.get_object();
                const auto nodeIdNum = BridgeJson::GetUint64(entry, "nodeId");
                if (!nodeIdNum || *nodeIdNum == 0) continue;
                const auto nodeId = static_cast<Engine::GraphNodeId>(*nodeIdNum);
                const auto* node = graph.FindNode(nodeId);
                if (!node) continue;

                if (const auto slotVal = BridgeJson::GetUint64(entry, "slot"))
                {
                    if (*slotVal > 7)
                        return BridgeRpcResponse::Fail("INVALID_ARGUMENT", "Texture slot must be in range [0, 7].");
                    const std::string slotPin = BridgeJson::GetString(entry, "pin").value_or("slot");
                    if (const auto diag = graph.SetInputValue(graphRegistry, { nodeId, slotPin }, static_cast<std::int64_t>(*slotVal)); !diag.Succeeded())
                        return BridgeRpcResponse::Fail("GRAPH_EDIT_FAILED", diag.Message);
                    graphModified = true;
                }
                if (const auto nameVal = BridgeJson::GetString(entry, "name"))
                {
                    if (const auto diag = graph.SetInputValue(graphRegistry, { nodeId, "name" }, *nameVal); !diag.Succeeded())
                        return BridgeRpcResponse::Fail("GRAPH_EDIT_FAILED", diag.Message);
                    graphModified = true;
                }
                if (const auto texVal = BridgeJson::GetString(entry, "defaultTexture"))
                {
                    if (const auto diag = graph.SetInputValue(graphRegistry, { nodeId, "defaultTexture" }, *texVal); !diag.Succeeded())
                        return BridgeRpcResponse::Fail("GRAPH_EDIT_FAILED", diag.Message);
                    graphModified = true;
                }
            }
        }
        if (graphModified)
        {
            const auto saveGraphRes = Engine::SaveGraphJson(graphPath, graph, graphRegistry, refl.GetRegistry(), refl.GetPropertyCodecs());
            if (!saveGraphRes.Succeeded())
                return BridgeRpcResponse::Fail("GRAPH_SAVE_FAILED", "Failed to save updated shader graph JSON.");
        }

        // Optional material target determines pass/domain; defaults to GBuffer Surface.
        std::filesystem::path materialPath;
        Engine::MaterialInterface* targetMat = nullptr;
        Engine::ResourceHandle<Engine::MaterialInterface> targetMatHandle;
        auto& rm = Engine::ResourceManager::Get();
        if (const auto reqMat = BridgeJson::GetString(params, "materialPath"); reqMat && !reqMat->empty())
        {
            if (!ResolveAssetPathInsideAssets(*reqMat, materialPath))
                return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Material path must stay inside the project Assets directory.");
            if (!std::filesystem::is_regular_file(materialPath, ec) || ec)
                return BridgeRpcResponse::Fail("ASSET_NOT_FOUND", "Material file does not exist: " + Engine::Unicode::WideToUtf8(materialPath.wstring()));

            const std::wstring matUri = Engine::PlatformPath::ToVirtualUri(materialPath);
            targetMatHandle = rm.GetResourceHandle<Engine::MaterialInterface>(matUri.empty() ? materialPath.wstring() : matUri);
            if (!targetMatHandle.Get())
                targetMatHandle = Engine::ResourceHandle<Engine::MaterialInterface>(rm.LoadFile(materialPath.wstring()));
            targetMat = targetMatHandle.Get();
            if (!targetMat)
                return BridgeRpcResponse::Fail("MATERIAL_LOAD_FAILED", "Failed to load material: " + *reqMat);
        }

        const Engine::ERenderPassType primaryPass = targetMat ? targetMat->GetPrimaryPassType() : Engine::ERenderPassType::Geometry;
        const Engine::EMaterialDomain domain = targetMat ? targetMat->GetDomain() : Engine::EMaterialDomain::Surface;
        const bool isForwardTransparent = primaryPass == Engine::ERenderPassType::ForwardTransparent;
        const bool isTerrain = domain == Engine::EMaterialDomain::Terrain;
        const bool isDecal = domain == Engine::EMaterialDomain::Decal;
        const bool isPostProcess = domain == Engine::EMaterialDomain::PostProcess;
        const bool isParticle = domain == Engine::EMaterialDomain::Particle;
        const bool usesEngineVs = isTerrain || isDecal || isPostProcess;

        std::string vsHlsl;
        if (!usesEngineVs)
        {
            const auto diagVs = isParticle
                ? Engine::ShaderGraphCompiler::GenerateParticleMaterialVS(graph, graphRegistry, vsHlsl)
                : Engine::ShaderGraphCompiler::GenerateGBufferMaterialVS(graph, graphRegistry, vsHlsl,
                    isForwardTransparent ? Engine::EShaderOutputTarget::ForwardTransparent : Engine::EShaderOutputTarget::GBuffer);
            if (!diagVs.Succeeded())
                return BridgeRpcResponse::Fail("GRAPH_COMPILE_FAILED", "VS generation failed: " + diagVs.Message);
        }

        std::string psHlsl;
        Engine::GraphDiagnostic diagPs;
        if (isPostProcess) diagPs = Engine::ShaderGraphCompiler::GeneratePostProcessMaterialHlsl(graph, graphRegistry, psHlsl);
        else if (isDecal) diagPs = Engine::ShaderGraphCompiler::GenerateDecalMaterialHlsl(graph, graphRegistry, psHlsl);
        else if (isTerrain) diagPs = Engine::ShaderGraphCompiler::GenerateTerrainMaterialHlsl(graph, graphRegistry, psHlsl);
        else if (isParticle) diagPs = Engine::ShaderGraphCompiler::GenerateParticleMaterialHlsl(graph, graphRegistry, psHlsl);
        else if (isForwardTransparent) diagPs = Engine::ShaderGraphCompiler::GenerateForwardTransparentMaterialHlsl(graph, graphRegistry, psHlsl);
        else diagPs = Engine::ShaderGraphCompiler::GenerateGBufferMaterialHlsl(graph, graphRegistry, psHlsl);

        if (!diagPs.Succeeded())
            return BridgeRpcResponse::Fail("GRAPH_COMPILE_FAILED", "PS generation failed: " + diagPs.Message);

        // Derive clean shader stem from graph filename (strip .bamgraph.json / .bamgraph).
        std::string stem = Engine::Unicode::WideToUtf8(graphPath.filename().wstring());
        for (const char* suffix : { ".bamgraph.json", ".bamgraph", ".json" })
        {
            const std::size_t len = std::strlen(suffix);
            if (stem.size() > len && Engine::ToLowerAscii(stem.substr(stem.size() - len)) == suffix)
            {
                stem.resize(stem.size() - len);
                break;
            }
        }
        if (stem.empty()) stem = "GeneratedGraph";

        const std::filesystem::path projectAssets = Engine::PlatformPath::ResolveUri(L"Project://");
        const std::filesystem::path shaderDir = projectAssets / "Shader";
        const std::filesystem::path hlslDir = shaderDir / "hlsl";
        std::filesystem::create_directories(hlslDir, ec);

        const std::filesystem::path vsHlslPath = hlslDir / (stem + "VS.hlsl");
        const std::filesystem::path psHlslPath = hlslDir / (stem + "PS.hlsl");
        if (!usesEngineVs)
        {
            std::ofstream out(vsHlslPath, std::ios::binary | std::ios::trunc);
            out.write(vsHlsl.data(), static_cast<std::streamsize>(vsHlsl.size()));
        }
        {
            std::ofstream out(psHlslPath, std::ios::binary | std::ios::trunc);
            out.write(psHlsl.data(), static_cast<std::streamsize>(psHlsl.size()));
        }

        const Engine::ERHIType activeRhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHIType() : Engine::ERHIType::DirectX12;
        const Engine::ERHIType companionRhi = (activeRhi == Engine::ERHIType::DirectX12) ? Engine::ERHIType::Vulkan : Engine::ERHIType::DirectX12;

        Engine::ShaderCompileResult vsCompile;
        Engine::ShaderCompileResult vsCompanion;
        if (!usesEngineVs)
        {
            vsCompile = Engine::ShaderCompiler::Compile(vsHlslPath, EShaderType::Vertex, activeRhi, "main", true);
            if (!vsCompile.Success || vsCompile.Bytecode.empty())
                return BridgeRpcResponse::Fail("SHADER_COMPILE_FAILED", "VS compile error: " + vsCompile.ErrorMessage);
            if (activeRhi == Engine::ERHIType::DirectX12 || activeRhi == Engine::ERHIType::Vulkan)
                vsCompanion = Engine::ShaderCompiler::Compile(vsHlslPath, EShaderType::Vertex, companionRhi, "main", true);
        }

        const Engine::ShaderCompileResult psCompile = Engine::ShaderCompiler::Compile(psHlslPath, EShaderType::Fragment, activeRhi, "main", true);
        if (!psCompile.Success || psCompile.Bytecode.empty())
            return BridgeRpcResponse::Fail("SHADER_COMPILE_FAILED", "PS compile error: " + psCompile.ErrorMessage);
        Engine::ShaderCompileResult psCompanion;
        if (activeRhi == Engine::ERHIType::DirectX12 || activeRhi == Engine::ERHIType::Vulkan)
            psCompanion = Engine::ShaderCompiler::Compile(psHlslPath, EShaderType::Fragment, companionRhi, "main", true);

        const auto texDescriptors = Engine::ShaderGraphCompiler::CollectTextureDescriptors(graph);
        const auto samplerDescriptors = Engine::ShaderGraphCompiler::CollectSamplerDescriptors(graph);
        auto bufferLayout = Engine::ShaderGraphCompiler::BuildMaterialBufferLayout(graph);

        const auto writeAndLoadShaderAsset = [&](const std::string& assetName, EShaderType stage,
            const Engine::ShaderCompileResult& mainRes, const Engine::ShaderCompileResult& compRes)
            -> Engine::ResourceHandle<Engine::Shader>
        {
            const std::filesystem::path assetPath = shaderDir / (assetName + ".bamshader.json");
            const std::wstring assetUri = Engine::PlatformPath::ToVirtualUri(assetPath);
            const std::wstring dxilUri = Engine::PlatformPath::ToVirtualUri(
                activeRhi == Engine::ERHIType::DirectX12 ? mainRes.OutputPath : compRes.OutputPath);
            const std::wstring spirvUri = Engine::PlatformPath::ToVirtualUri(
                activeRhi == Engine::ERHIType::Vulkan ? mainRes.OutputPath : compRes.OutputPath);

            ShaderDesc desc{};
            desc.Key = assetUri.empty() ? assetPath.wstring() : assetUri;
            desc.Path = desc.Key;
            desc.shaderType = stage;
            desc.entryPoint = "main";
            desc.dxilPath = dxilUri;
            desc.spirvPath = spirvUri;
            desc.numSamplers = static_cast<Engine::uint32>((std::max<std::size_t>)(1u, texDescriptors.size()));
            desc.numUniformBuffers = 2u;

            if (auto existing = rm.GetResourceHandle<Engine::Shader>(desc.Key); existing.Get())
            {
                if (IsSuccess(existing.Get()->UpdateBytecode(mainRes.Bytecode)))
                {
                    (void)rm.SaveToJsonFile(existing.Get(), assetPath.wstring());
                    return existing;
                }
                (void)rm.DestroyResource(existing.GetRawHandle());
            }

            Engine::Shader* shader = Engine::Shader::Create(&desc);
            if (!shader) return {};
            auto handle = rm.AddResource<Engine::Shader>(desc.Key, shader);
            (void)rm.SaveToJsonFile(shader, assetPath.wstring());
            return handle;
        };

        Engine::ResourceHandle<Engine::Shader> vsHandle;
        if (!usesEngineVs)
            vsHandle = writeAndLoadShaderAsset(stem + "VS", EShaderType::Vertex, vsCompile, vsCompanion);
        Engine::ResourceHandle<Engine::Shader> psHandle = writeAndLoadShaderAsset(stem + "PS", EShaderType::Fragment, psCompile, psCompanion);
        if (!psHandle.Get() || (!usesEngineVs && !vsHandle.Get()))
            return BridgeRpcResponse::Fail("SHADER_ASSET_FAILED", "Failed to create or save compiled .bamshader.json assets.");

        const std::string graphUriUtf8 = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(graphPath));
        bool materialUpdated = false;
        if (targetMat)
        {
            targetMat->SetShaderGraphPath(graphUriUtf8);
            targetMat->SetBufferLayout(std::move(bufferLayout));
            targetMat->SetTextureDescriptors(texDescriptors);
            targetMat->SyncTextureBindings(texDescriptors);
            targetMat->SetSamplerDescriptors(samplerDescriptors);
            if (vsHandle.Get())
                targetMat->SetVertexShaderHandle(vsHandle);
            targetMat->SetPixelShaderHandle(psHandle);
            if (vsHandle.Get())
                targetMat->SetPassShader(primaryPass, vsHandle, psHandle);

            if (const auto* texSlotsVal = BridgeJson::Find(params, "textureSlots"); texSlotsVal && texSlotsVal->is_object())
            {
                for (const auto& [slotKey, uriVal] : texSlotsVal->get_object())
                {
                    const auto* uriStr = uriVal.get_if<std::string>();
                    if (!uriStr || uriStr->empty()) continue;
                    int slotNum = -1;
                    try { slotNum = std::stoi(slotKey); } catch (...) { continue; }
                    if (slotNum < 0 || slotNum > 7) continue;

                    std::filesystem::path resolvedTex;
                    if (!ResolveAssetPathInsideAssets(*uriStr, resolvedTex)) continue;
                    const std::wstring texUri = Engine::PlatformPath::ToVirtualUri(resolvedTex);
                    auto texHandle = rm.GetResourceHandle<Engine::Texture>(texUri.empty() ? resolvedTex.wstring() : texUri);
                    if (!texHandle.Get())
                        texHandle = Engine::ResourceHandle<Engine::Texture>(rm.LoadFile(resolvedTex.wstring()));
                    if (texHandle.Get())
                        targetMat->SetTextureBySlot(static_cast<Engine::uint32>(slotNum), texHandle);
                }
            }

            targetMat->IncreaseVersion();
            (void)rm.SaveToJsonFile(targetMat, materialPath.wstring());
            materialUpdated = true;
        }

        BridgeJsonArray slotsOut;
        for (const auto& td : texDescriptors)
        {
            BridgeJsonObject slotObj;
            slotObj["slot"] = BridgeJson::Uint(td.Slot);
            slotObj["name"] = BridgeJson::String(td.Name);
            slotObj["defaultTexture"] = BridgeJson::String(td.DefaultTextureUri);
            slotsOut.push_back(BridgeJson::Object(std::move(slotObj)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["graphPath"] = BridgeJson::String(graphUriUtf8);
        result["psHlsl"] = BridgeJson::String(Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(psHlslPath)));
        result["psShaderAsset"] = BridgeJson::String(Engine::Unicode::WideToUtf8(psHandle.Get()->GetKey()));
        if (vsHandle.Get())
        {
            result["vsHlsl"] = BridgeJson::String(Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(vsHlslPath)));
            result["vsShaderAsset"] = BridgeJson::String(Engine::Unicode::WideToUtf8(vsHandle.Get()->GetKey()));
        }
        result["materialUpdated"] = BridgeJson::Bool(materialUpdated);
        result["textureSlots"] = BridgeJson::Array(std::move(slotsOut));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }
}
