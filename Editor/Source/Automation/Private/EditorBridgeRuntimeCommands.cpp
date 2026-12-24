#include "EditorBridgeServiceInternal.h"

namespace Editor
{

    namespace
    {
        Engine::RenderTarget* ResolveBridgeRenderTarget(std::string_view requestedUtf8, std::wstring& outResolvedWide,
            BridgeJsonArray& outAvailableList)
        {
            outResolvedWide.clear();
            outAvailableList.clear();
            if (!Engine::RenderTargetManager::IsCreated())
                return nullptr;

            auto& rtMgr = Engine::RenderTargetManager::Get();
            const std::wstring requestedWide = Engine::Utf8ToPath(requestedUtf8).wstring();
            if (auto* exact = rtMgr.GetRenderTarget(requestedWide))
            {
                outResolvedWide = requestedWide;
                return exact;
            }

            const std::string lowerReq = Engine::ToLowerAscii(requestedUtf8);
            Engine::RenderTarget* ciMatch = nullptr;
            for (const auto& name : rtMgr.GetAllRenderTargetNames())
            {
                const std::string utf8Name = Engine::Unicode::WideToUtf8(name);
                if (outAvailableList.size() < 64)
                    outAvailableList.push_back(BridgeJson::String(utf8Name));
                if (!ciMatch && Engine::ToLowerAscii(utf8Name) == lowerReq)
                {
                    ciMatch = rtMgr.GetRenderTarget(name);
                    outResolvedWide = name;
                }
            }
            return ciMatch;
        }
    }

    EditorBridgeServer::AsyncRpcResult EditorBridgeService::HandleViewportCaptureAsync(const BridgeJsonObject& params)
    {
        if (!ImGuiManager::IsCreated())
            return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

        const std::string view = Engine::ToLowerAscii(BridgeJson::GetString(params, "view").value_or("scene"));
        if (view != "scene" && view != "game")
            return BridgeRpcResponse::Fail("INVALID_VALUE", "viewport.capture 'view' must be 'scene' or 'game'.");

        bool includeImage = false;
        if (BridgeJson::Find(params, "includeImage") != nullptr)
        {
            const auto incOpt = BridgeJson::GetBool(params, "includeImage");
            if (!incOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "viewport.capture 'includeImage' must be a boolean.");
            includeImage = *incOpt;
        }

        Engine::uint32 thumbnailWidth = 640;
        if (BridgeJson::Find(params, "thumbnailWidth") != nullptr)
        {
            const auto twOpt = BridgeJson::GetUint64(params, "thumbnailWidth");
            if (!twOpt || *twOpt < 64 || *twOpt > 960)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "viewport.capture 'thumbnailWidth' must be an integer in [64, 960].");
            thumbnailWidth = static_cast<Engine::uint32>(*twOpt);
        }

        Engine::uint32 waitForFrames = 0;
        if (BridgeJson::Find(params, "waitForFrames") != nullptr)
        {
            const auto wfOpt = BridgeJson::GetUint64(params, "waitForFrames");
            if (!wfOpt || *wfOpt > 16)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "viewport.capture 'waitForFrames' must be an integer in [0, 16].");
            waitForFrames = static_cast<Engine::uint32>(*wfOpt);
        }

        const std::string requestedRt = BridgeJson::GetString(params, "renderTarget").value_or("");

        std::filesystem::path outputPath;
        if (const auto requestedPath = BridgeJson::GetString(params, "path"); requestedPath && !requestedPath->empty())
        {
            if (!ResolveProjectSafePath(m_ActiveProjectRoot, *requestedPath, outputPath))
                return BridgeRpcResponse::Fail("PATH_OUTSIDE_PROJECT", "Screenshot output path must stay inside the active project root.");
        }
        else
        {
            const std::wstring filename = view == "game" ? L"bridge_game.png" : L"bridge_scene.png";
            outputPath = m_ActiveProjectRoot / L"Saved" / L"Screenshots" / filename;
        }

        const auto executeCaptureNow = [this, view, outputPath, requestedRt, includeImage, thumbnailWidth, waitForFrames]() -> BridgeRpcResponse
        {
            if (!ImGuiManager::IsCreated())
                return BridgeRpcResponse::Fail("EDITOR_UI_UNAVAILABLE", "ImGuiManager is not initialized.");

            BaseViewportPanel* viewport = nullptr;
            if (view == "scene")
            {
                viewport = SceneViewportPanel::GetActiveSceneViewport();
                if (!viewport)
                    viewport = dynamic_cast<BaseViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Scene Viewport"));
            }
            else
            {
                viewport = dynamic_cast<BaseViewportPanel*>(ImGuiManager::Get().GetImGuiPanel(L"Game View"));
            }

            if (!viewport)
                return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "Requested viewport panel '" + view + "' is not available.");

            Engine::RHI* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
            if (!rhi || !Engine::RenderTargetManager::IsCreated())
                return BridgeRpcResponse::Fail("RENDERER_UNAVAILABLE", "Renderer/RenderTargetManager is not initialized.");

            std::wstring targetRtWide;
            Engine::RenderTarget* rt = nullptr;
            if (!requestedRt.empty())
            {
                BridgeJsonArray availableList;
                rt = ResolveBridgeRenderTarget(requestedRt, targetRtWide, availableList);
                if (!rt || !rt->GetTexture())
                {
                    BridgeJsonObject extra;
                    extra["availableRenderTargets"] = BridgeJson::Array(std::move(availableList));
                    return BridgeRpcResponse::Fail("RENDER_TARGET_NOT_FOUND",
                        "Render target '" + requestedRt + "' was not found.", -32000, std::move(extra));
                }
            }
            else
            {
                targetRtWide = viewport->GetDisplayRenderTargetName();
                rt = Engine::RenderTargetManager::Get().GetRenderTarget(targetRtWide);
                if (!rt || !rt->GetTexture())
                    return BridgeRpcResponse::Fail("CAPTURE_FAILED", "Viewport display render target is not ready.");
            }

            constexpr std::size_t kMaxInlineBase64Bytes = 4u * 1024u * 1024u;
            const Engine::TexturePngCaptureResult capture = Engine::CaptureTextureToPngAndThumbnail(
                rhi, rt->GetTexture(), outputPath, includeImage, thumbnailWidth, kMaxInlineBase64Bytes, true, true);
            if (!capture.Succeeded())
            {
                return BridgeRpcResponse::Fail("CAPTURE_FAILED",
                    capture.Error.empty() ? "Viewport PNG capture failed." : capture.Error);
            }

            std::error_code ec;
            const std::uint64_t fileBytes = std::filesystem::file_size(outputPath, ec);
            const std::uint64_t frameIdx = m_Telemetry ? m_Telemetry->GetObservedFrameIndex() : 0ULL;

            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["view"] = BridgeJson::String(view);
            result["renderTarget"] = BridgeJson::String(Engine::Unicode::WideToUtf8(targetRtWide));
            result["path"] = BridgeJson::String(Engine::Unicode::WideToUtf8(outputPath.wstring()));
            result["width"] = BridgeJson::Uint(capture.Width);
            result["height"] = BridgeJson::Uint(capture.Height);
            result["bytes"] = BridgeJson::Uint(ec ? 0ULL : fileBytes);
            result["capturedFrameIndex"] = BridgeJson::Uint(frameIdx);
            result["waitedFrames"] = BridgeJson::Uint(waitForFrames);
            if (includeImage)
            {
                result["mimeType"] = BridgeJson::String("image/png");
                result["thumbnailWidth"] = BridgeJson::Uint(capture.ThumbnailWidth);
                result["thumbnailHeight"] = BridgeJson::Uint(capture.ThumbnailHeight);
                result["truncated"] = BridgeJson::Bool(capture.ThumbnailTruncated);
                if (!capture.InlineBase64Png.empty())
                    result["inlineBase64"] = BridgeJson::String(capture.InlineBase64Png);
            }
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
        };

        if (waitForFrames == 0)
            return executeCaptureNow();

        if (auto* sceneVp = SceneViewportPanel::GetActiveSceneViewport())
            sceneVp->RequestUnthrottledFrames(waitForFrames + 1u);

        auto remaining = std::make_shared<Engine::uint32>(waitForFrames);
        return EditorBridgeServer::DeferredRpcStep(
            [remaining, executeCaptureNow]() mutable -> std::optional<BridgeRpcResponse>
            {
                if (auto* sceneVp = SceneViewportPanel::GetActiveSceneViewport())
                    sceneVp->RequestUnthrottledFrames(*remaining);
                if (*remaining > 1u)
                {
                    --(*remaining);
                    return std::nullopt;
                }
                *remaining = 0u;
                return executeCaptureNow();
            });
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportCapture(const BridgeJsonObject& params)
    {
        BridgeJsonObject syncParams = params;
        syncParams["waitForFrames"] = BridgeJson::Uint(0);
        auto res = HandleViewportCaptureAsync(syncParams);
        if (auto* imm = std::get_if<BridgeRpcResponse>(&res))
            return std::move(*imm);
        return BridgeRpcResponse::Fail("CAPTURE_FAILED", "Unexpected deferred capture state.");
    }

    BridgeRpcResponse EditorBridgeService::HandlePieControl(const BridgeJsonObject& params)
    {
        if (!PIEManager::IsCreated())
            return BridgeRpcResponse::Fail("PIE_UNAVAILABLE", "PIEManager is not initialized.");
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "Cannot control PIE while a scene is loading.");
        if (IsHotReloadingNow())
            return BridgeRpcResponse::Fail("BUSY_HOT_RELOAD", "Cannot control PIE while hot reload is in progress.");

        const auto actionOpt = BridgeJson::GetString(params, "action");
        if (!actionOpt || actionOpt->empty())
            return BridgeRpcResponse::Fail("MISSING_FIELD", "pie.control requires string field 'action' (play|stop|pause|resume|step).");

        const std::string action = Engine::ToLowerAscii(*actionOpt);
        auto& pie = PIEManager::Get();

        if (action == "play")
        {
            if (pie.IsEditing())
                pie.StartPlay();
            else if (pie.IsPaused())
                pie.Resume();
        }
        else if (action == "stop")
        {
            if (!pie.IsEditing())
                pie.Stop();
        }
        else if (action == "pause")
        {
            if (!pie.IsPlaying())
                return BridgeRpcResponse::Fail("INVALID_PIE_STATE", "Cannot pause unless PIE is currently playing.");
            pie.Pause();
        }
        else if (action == "resume")
        {
            if (!pie.IsPaused())
                return BridgeRpcResponse::Fail("INVALID_PIE_STATE", "Cannot resume unless PIE is currently paused.");
            pie.Resume();
        }
        else if (action == "step")
        {
            if (!pie.IsPaused())
                return BridgeRpcResponse::Fail("INVALID_PIE_STATE", "Single-step requires PIE to be paused.");
            pie.RequestSingleStep();
        }
        else
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Unsupported PIE action '" + *actionOpt + "'.");
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["action"] = BridgeJson::String(action);
        result["playState"] = BridgeJson::String(PlayStateToString(pie.GetState()));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandlePieInjectInput(const BridgeJsonObject& params)
    {
        if (!PIEManager::IsCreated())
            return BridgeRpcResponse::Fail("PIE_UNAVAILABLE", "PIEManager is not initialized.");
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "Cannot inject PIE input while a scene is loading.");
        if (IsHotReloadingNow())
            return BridgeRpcResponse::Fail("BUSY_HOT_RELOAD", "Cannot inject PIE input while hot reload is in progress.");
        if (PIEManager::Get().IsEditing())
            return BridgeRpcResponse::Fail("INVALID_PIE_STATE", "pie.inject_input requires PIE to be active (Play or Pause).");
        if (!Engine::InputManager::IsCreated())
            return BridgeRpcResponse::Fail("INPUT_UNAVAILABLE", "InputManager is not initialized.");

        auto parseOptionalBool = [&](std::string_view key, std::optional<bool>& out) -> bool
        {
            if (BridgeJson::Find(params, key) == nullptr) return true;
            const auto val = BridgeJson::GetBool(params, key);
            if (!val) return false;
            out = *val;
            return true;
        };

        std::optional<bool> enabled, gameplayInput, clear;
        if (!parseOptionalBool("enabled", enabled) || !parseOptionalBool("gameplayInput", gameplayInput) ||
            !parseOptionalBool("clear", clear))
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'enabled', 'gameplayInput' and 'clear' must be booleans.");
        }

        bool vecInvalid = false;
        const auto mouseDelta = GetVec2(params, "mouseDelta", vecInvalid);
        const auto mouseScroll = GetVec2(params, "mouseScroll", vecInvalid);
        if (vecInvalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'mouseDelta' and 'mouseScroll' must be [x, y] finite number arrays.");

        std::vector<std::pair<Engine::EKeyCode, bool>> keyEvents;
        if (const BridgeJsonValue* keysVal = BridgeJson::Find(params, "keys"))
        {
            const auto* arr = keysVal->get_if<BridgeJsonArray>();
            if (!arr)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'keys' must be an array of { key, pressed } objects.");
            for (const auto& item : *arr)
            {
                if (!item.is_object())
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'keys' must be an object with 'key' and 'pressed'.");
                const auto& obj = item.get_object();
                const auto keyStr = BridgeJson::GetString(obj, "key");
                const auto pressed = BridgeJson::GetBool(obj, "pressed");
                if (!keyStr || keyStr->empty() || !pressed)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'keys' requires string 'key' and boolean 'pressed'.");
                const Engine::EKeyCode code = Engine::StringToEngineKeyCode(*keyStr);
                if (code == Engine::EKeyCode::Unknown)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown key name '" + *keyStr + "'.");
                keyEvents.emplace_back(code, *pressed);
            }
        }

        std::vector<std::pair<Engine::EMouseButton, bool>> mouseEvents;
        if (const BridgeJsonValue* buttonsVal = BridgeJson::Find(params, "mouseButtons"))
        {
            const auto* arr = buttonsVal->get_if<BridgeJsonArray>();
            if (!arr)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'mouseButtons' must be an array of { button, pressed } objects.");
            for (const auto& item : *arr)
            {
                if (!item.is_object())
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'mouseButtons' must be an object with 'button' and 'pressed'.");
                const auto& obj = item.get_object();
                const auto btnStr = BridgeJson::GetString(obj, "button");
                const auto pressed = BridgeJson::GetBool(obj, "pressed");
                if (!btnStr || btnStr->empty() || !pressed)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'mouseButtons' requires string 'button' and boolean 'pressed'.");
                const Engine::EMouseButton btn = ParseMouseButton(*btnStr);
                if (btn == Engine::EMouseButton::Count)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown mouse button '" + *btnStr + "'.");
                mouseEvents.emplace_back(btn, *pressed);
            }
        }

        auto& input = Engine::InputManager::Get();
        if (clear && *clear)
            input.ClearVirtualInput();
        if (enabled)
            input.SetVirtualInputEnabled(*enabled);
        if (gameplayInput)
            input.SetVirtualGameplayInput(*gameplayInput);

        for (const auto& [code, pressed] : keyEvents)
            input.SetVirtualKey(code, pressed);
        for (const auto& [btn, pressed] : mouseEvents)
            input.SetVirtualMouseButton(btn, pressed);
        if (mouseDelta)
            input.AddVirtualMouseDelta(*mouseDelta);
        if (mouseScroll)
            input.AddVirtualMouseScroll(*mouseScroll);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["virtualInputEnabled"] = BridgeJson::Bool(input.IsVirtualInputEnabled());
        result["gameplayInputEnabled"] = BridgeJson::Bool(input.IsGameplayInputEnabled());
        result["keysApplied"] = BridgeJson::Uint(keyEvents.size());
        result["mouseButtonsApplied"] = BridgeJson::Uint(mouseEvents.size());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandlePieSetTimeScale(const BridgeJsonObject& params)
    {
        if (!Engine::TimeManager::IsCreated())
            return BridgeRpcResponse::Fail("TIME_UNAVAILABLE", "TimeManager is not initialized.");

        bool invalid = false;
        const auto scaleOpt = GetFiniteNumber(params, "scale", invalid);
        if (invalid || !scaleOpt)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "pie.set_time_scale requires finite number 'scale'.");

        auto& tm = Engine::TimeManager::Get();
        if (!tm.SetTimeScale(static_cast<Engine::f32>(*scaleOpt)))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Time scale must be a finite number within [0.0, 10.0].");

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["timeScale"] = MakeDouble(tm.GetTimeScale());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleTerrainGetInfo(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        std::optional<std::uint64_t> entityIdFilter;
        if (BridgeJson::Find(params, "entityId") != nullptr)
        {
            entityIdFilter = BridgeJson::GetUint64(params, "entityId");
            if (!entityIdFilter || *entityIdFilter == 0)
                return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.get_info 'entityId' must be a positive integer.");
        }

        const auto& world = scene->GetRegistry();
        const auto allEntities = CollectSortedEntities(*scene);

        // Pre-count landscape child tiles for each LandscapeComponent entity.
        std::unordered_map<entt::entity, std::uint64_t> landscapeTileCounts;
        for (const auto& [persistentId, handle] : allEntities)
        {
            if (!world.all_of<Engine::TerrainComponent>(handle)) continue;
            const entt::entity owner = Engine::TerrainUtility::FindOwningLandscape(world, handle);
            if (owner != entt::null)
                ++landscapeTileCounts[owner];
        }

        BridgeJsonArray terrainsJson;
        BridgeJsonArray landscapesJson;
        for (const auto& [persistentId, handle] : allEntities)
        {
            if (entityIdFilter.has_value() && persistentId != *entityIdFilter) continue;

            std::string name;
            if (const auto* nameComp = world.try_get<Engine::NameComponent>(handle))
                name = Engine::Unicode::WideToUtf8(nameComp->name);

            if (const auto* terrain = world.try_get<Engine::TerrainComponent>(handle))
            {
                const entt::entity ownerLandscape = Engine::TerrainUtility::FindOwningLandscape(world, handle);

                BridgeJsonObject obj;
                obj["entityId"] = BridgeJson::Uint(persistentId);
                obj["name"] = BridgeJson::String(name);
                obj["width"] = MakeDouble(terrain->Width);
                obj["length"] = MakeDouble(terrain->Length);
                obj["maxHeight"] = MakeDouble(terrain->MaxHeight);
                obj["resolution"] = BridgeJson::Uint(terrain->Resolution);
                obj["chunkCountPerAxis"] = BridgeJson::Uint(terrain->ChunkCountPerAxis);
                obj["enableChunkLOD"] = BridgeJson::Bool(terrain->EnableChunkLOD);
                obj["tileX"] = BridgeJson::Int(terrain->TileX);
                obj["tileZ"] = BridgeJson::Int(terrain->TileZ);
                obj["isTilePinned"] = BridgeJson::Bool(terrain->IsTilePinned);
                obj["layerCount"] = BridgeJson::Uint(terrain->Layers.size());
                obj["foliageLayerCount"] = BridgeJson::Uint(terrain->FoliageLayers.size());
                obj["enableGpuFoliage"] = BridgeJson::Bool(terrain->EnableGpuFoliage);
                obj["hasHeightData"] = BridgeJson::Bool(!terrain->HeightData.empty());
                obj["hasSplatData"] = BridgeJson::Bool(!terrain->SplatData.empty());
                obj["isDataDirty"] = BridgeJson::Bool(terrain->IsDataDirty);
                obj["dataPath"] = BridgeJson::String(terrain->DataPath);
                obj["isLandscapeTile"] = BridgeJson::Bool(ownerLandscape != entt::null);
                if (ownerLandscape != entt::null && world.valid(ownerLandscape))
                {
                    if (const auto* lid = world.try_get<Engine::IDComponent>(ownerLandscape))
                        obj["landscapeEntityId"] = BridgeJson::Uint(lid->id);
                }
                if (const auto* wt = world.try_get<Engine::WorldTransformComponent>(handle))
                    obj["worldPosition"] = Vec3ToJson(Engine::vec3(wt->worldMatrix[3]));
                terrainsJson.push_back(BridgeJson::Object(std::move(obj)));
            }

            if (const auto* landscape = world.try_get<Engine::LandscapeComponent>(handle))
            {
                BridgeJsonObject obj;
                obj["entityId"] = BridgeJson::Uint(persistentId);
                obj["name"] = BridgeJson::String(name);
                obj["tileWidth"] = MakeDouble(landscape->TileWidth);
                obj["tileLength"] = MakeDouble(landscape->TileLength);
                obj["maxHeight"] = MakeDouble(landscape->MaxHeight);
                obj["tileResolution"] = BridgeJson::Uint(landscape->TileResolution);
                obj["chunkCountPerAxis"] = BridgeJson::Uint(landscape->ChunkCountPerAxis);
                obj["enableChunkLOD"] = BridgeJson::Bool(landscape->EnableChunkLOD);
                obj["layerCount"] = BridgeJson::Uint(landscape->Layers.size());
                obj["foliageLayerCount"] = BridgeJson::Uint(landscape->FoliageLayers.size());
                obj["enableGpuFoliage"] = BridgeJson::Bool(landscape->EnableGpuFoliage);
                const auto tileIt = landscapeTileCounts.find(handle);
                obj["tileCount"] = BridgeJson::Uint(tileIt != landscapeTileCounts.end() ? tileIt->second : 0ULL);
                landscapesJson.push_back(BridgeJson::Object(std::move(obj)));
            }
        }

        if (entityIdFilter.has_value() && terrainsJson.empty() && landscapesJson.empty())
        {
            if (!scene->FindEntityById(*entityIdFilter))
                return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityIdFilter) + " was not found.");
            return BridgeRpcResponse::Fail("INVALID_COMPONENT",
                "Entity " + std::to_string(*entityIdFilter) + " does not have TerrainComponent or LandscapeComponent.");
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["terrainCount"] = BridgeJson::Uint(terrainsJson.size());
        result["terrains"] = BridgeJson::Array(std::move(terrainsJson));
        result["landscapeCount"] = BridgeJson::Uint(landscapesJson.size());
        result["landscapes"] = BridgeJson::Array(std::move(landscapesJson));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleTerrainSampleHeight(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        bool invalid = false;
        const auto worldX = GetFiniteNumber(params, "worldX", invalid);
        const auto worldZ = GetFiniteNumber(params, "worldZ", invalid);
        if (invalid || !worldX || !worldZ)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.sample_height requires finite numbers 'worldX' and 'worldZ'.");

        const auto& world = scene->GetRegistry();
        Engine::TerrainSurfaceSample sample{};
        const bool hit = Engine::TerrainUtility::SampleSceneHeightWorld(
            world, static_cast<Engine::f32>(*worldX), static_cast<Engine::f32>(*worldZ), sample);

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["hit"] = BridgeJson::Bool(hit);
        result["worldX"] = MakeDouble(*worldX);
        result["worldZ"] = MakeDouble(*worldZ);
        if (hit)
        {
            std::uint64_t tileEntityId = 0;
            if (sample.TileEntity != entt::null && world.valid(sample.TileEntity))
            {
                if (const auto* idComp = world.try_get<Engine::IDComponent>(sample.TileEntity))
                    tileEntityId = idComp->id;
            }
            result["worldY"] = MakeDouble(sample.WorldY);
            result["normHeight"] = MakeDouble(sample.NormHeight);
            result["attribute"] = BridgeJson::String(TerrainAttributeToString(sample.Attribute));
            result["tileEntityId"] = BridgeJson::Uint(tileEntityId);
        }
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleTerrainSculpt(const BridgeJsonObject& params)
    {
        Engine::Scene* scene = nullptr;
        SceneEditHistory* history = nullptr;
        if (auto gateError = CheckSceneEditGates(scene, history))
            return *gateError;

        const auto entityId = BridgeJson::GetUint64(params, "entityId");
        if (!entityId || *entityId == 0)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.sculpt requires positive integer 'entityId'.");

        const auto modeOpt = BridgeJson::GetString(params, "mode");
        if (!modeOpt || modeOpt->empty())
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.sculpt requires string 'mode'.");

        const auto brushMode = ParseTerrainBrushMode(*modeOpt);
        if (!brushMode)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "Unsupported terrain brush mode '" + *modeOpt + "'.");

        bool invalid = false;
        const auto worldPos = GetVec3(params, "worldPos", invalid);
        const auto radius = GetFiniteNumber(params, "radius", invalid);
        const auto strength = GetFiniteNumber(params, "strength", invalid);
        const auto falloff = GetFiniteNumber(params, "falloff", invalid);
        const auto targetHeight = GetFiniteNumber(params, "targetHeight", invalid);
        const auto dtOpt = GetFiniteNumber(params, "dt", invalid);
        if (invalid || !worldPos || !radius || !(*radius > 0.0) || (dtOpt && !(*dtOpt > 0.0)))
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.sculpt requires valid 'worldPos' [x,y,z] and positive 'radius' (and positive optional 'dt').");

        const Engine::Entity entity = scene->FindEntityById(*entityId);
        if (!entity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");

        auto& world = scene->GetRegistry();
        const entt::entity handle = entity.GetEntityHandle();
        auto* terrain = world.try_get<Engine::TerrainComponent>(handle);
        if (!terrain)
            return BridgeRpcResponse::Fail("INVALID_COMPONENT", "Entity " + std::to_string(*entityId) + " does not have TerrainComponent.");

        Engine::TransformSystem::UpdateHierarchy(world);
        Engine::mat4 worldMatrix(1.0f);
        if (const auto* wt = world.try_get<Engine::WorldTransformComponent>(handle))
            worldMatrix = wt->worldMatrix;

        Engine::TerrainBrushParams brushParams{};
        brushParams.Mode = *brushMode;
        brushParams.Radius = static_cast<Engine::f32>(*radius);
        brushParams.Strength = static_cast<Engine::f32>(strength.value_or(5.0));
        brushParams.Falloff = static_cast<Engine::f32>(std::clamp(falloff.value_or(0.5), 0.0, 1.0));
        brushParams.TargetHeight = static_cast<Engine::f32>(targetHeight.value_or(0.0));
        const float dt = static_cast<float>(dtOpt.value_or(0.1));

        bool applied = false;
        Engine::uint32 seamsSynced = 0;
        {
            const std::string label = BridgeJson::GetString(params, "label").value_or("AI Bridge: terrain.sculpt");
            SceneEditScope editScope(*history, *scene, label);

            applied = Engine::TerrainUtility::ApplyBrush(*terrain, *worldPos, worldMatrix, brushParams, dt);
            if (applied)
            {
                if (!terrain->IsDirty) terrain->MarkHeightDirty();
                terrain->IsDataDirty = true;
                seamsSynced = Engine::TerrainUtility::SyncSceneTerrainSeams(world, handle);
            }
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["entityId"] = BridgeJson::Uint(*entityId);
        result["mode"] = BridgeJson::String(Engine::ToLowerAscii(*modeOpt));
        result["applied"] = BridgeJson::Bool(applied);
        result["seamsSynced"] = BridgeJson::Uint(seamsSynced);
        result["canUndo"] = BridgeJson::Bool(history->CanUndo());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleTerrainPaintLayer(const BridgeJsonObject& params)
    {
        Engine::Scene* scene = nullptr;
        SceneEditHistory* history = nullptr;
        if (auto gateError = CheckSceneEditGates(scene, history))
            return *gateError;

        const auto entityId = BridgeJson::GetUint64(params, "entityId");
        if (!entityId || *entityId == 0)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.paint_layer requires positive integer 'entityId'.");

        const auto layerIndexOpt = BridgeJson::GetUint64(params, "layerIndex");
        if (!layerIndexOpt || *layerIndexOpt >= Engine::TerrainComponent::MaxLayers)
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.paint_layer requires 'layerIndex' in range [0, 7].");

        bool invalid = false;
        const auto worldPos = GetVec3(params, "worldPos", invalid);
        const auto radius = GetFiniteNumber(params, "radius", invalid);
        const auto intensityOpt = GetFiniteNumber(params, "intensity", invalid);
        const auto falloffOpt = GetFiniteNumber(params, "falloff", invalid);
        if (invalid || !worldPos || !radius || !(*radius > 0.0) || (intensityOpt && !(*intensityOpt > 0.0)))
            return BridgeRpcResponse::Fail("INVALID_PARAMS", "terrain.paint_layer requires valid 'worldPos' [x,y,z] and positive 'radius' (and positive optional 'intensity').");

        const Engine::Entity entity = scene->FindEntityById(*entityId);
        if (!entity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");

        auto& world = scene->GetRegistry();
        const entt::entity handle = entity.GetEntityHandle();
        auto* terrain = world.try_get<Engine::TerrainComponent>(handle);
        if (!terrain)
            return BridgeRpcResponse::Fail("INVALID_COMPONENT", "Entity " + std::to_string(*entityId) + " does not have TerrainComponent.");

        Engine::TransformSystem::UpdateHierarchy(world);
        Engine::mat4 worldMatrix(1.0f);
        if (const auto* wt = world.try_get<Engine::WorldTransformComponent>(handle))
            worldMatrix = wt->worldMatrix;

        const Engine::uint32 layerIndex = static_cast<Engine::uint32>(*layerIndexOpt);
        const Engine::f32 paintRadius = static_cast<Engine::f32>(*radius);
        const Engine::f32 intensity = static_cast<Engine::f32>(intensityOpt.value_or(1.0));
        const Engine::f32 falloff = static_cast<Engine::f32>(std::clamp(falloffOpt.value_or(0.5), 0.0, 1.0));

        bool applied = false;
        {
            const std::string label = BridgeJson::GetString(params, "label").value_or("AI Bridge: terrain.paint_layer");
            SceneEditScope editScope(*history, *scene, label);

            applied = Engine::TerrainUtility::ApplyPaint(*terrain, *worldPos, worldMatrix, layerIndex, paintRadius, intensity, falloff);
            if (applied)
            {
                if (!terrain->IsSplatDirty) terrain->MarkSplatDirty();
                terrain->IsDataDirty = true;
                (void)Engine::TerrainUtility::SyncSceneTerrainSeams(world, handle);
            }
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["entityId"] = BridgeJson::Uint(*entityId);
        result["layerIndex"] = BridgeJson::Uint(layerIndex);
        result["applied"] = BridgeJson::Bool(applied);
        result["canUndo"] = BridgeJson::Bool(history->CanUndo());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }
}
