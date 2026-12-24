#include "EditorBridgeServiceInternal.h"

namespace Editor
{

    BridgeRpcResponse EditorBridgeService::HandleViewportGetCamera()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto* controller = viewport->GetCameraController();
        auto* transform = controller ? controller->GetTransformComponent() : nullptr;
        auto* camera = controller ? controller->GetCameraComponent() : nullptr;
        if (!controller || !transform || !camera)
            return BridgeRpcResponse::Fail("CAMERA_UNAVAILABLE", "Editor camera is not available.");

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["position"] = Vec3ToJson(transform->position);
        result["forward"] = Vec3ToJson(glm::normalize(transform->GetLocalForward()));
        result["rotation"] = Vec3ToJson(transform->eulerRotation);
        result["projection"] = BridgeJson::String(camera->CameraType == Engine::ECameraType::Orthographic ? "orthographic" : "perspective");
        result["fov"] = MakeDouble(camera->FOV);
        result["nearPlane"] = MakeDouble(camera->NearPlane);
        result["farPlane"] = MakeDouble(camera->FarPlane);
        result["speed"] = MakeDouble(controller->GetCameraSpeed());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportSetCamera(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        bool invalid = false;
        std::optional<Engine::vec3> target = GetVec3(params, "target", invalid);
        const std::optional<Engine::vec3> position = GetVec3(params, "position", invalid);
        const std::optional<Engine::vec3> offset = GetVec3(params, "offset", invalid);
        const std::optional<Engine::vec3> rotation = GetVec3(params, "rotation", invalid);
        if (invalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'target', 'position', 'offset' and 'rotation' must be [x, y, z] finite number arrays.");

        bool numInvalid = false;
        const auto fov = GetFiniteNumber(params, "fov", numInvalid);
        const auto speed = GetFiniteNumber(params, "speed", numInvalid);
        const auto nearPlane = GetFiniteNumber(params, "nearPlane", numInvalid);
        const auto farPlane = GetFiniteNumber(params, "farPlane", numInvalid);
        if (numInvalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'fov', 'speed', 'nearPlane' and 'farPlane' must be finite numbers.");

        if (fov && (*fov < 1.0 || *fov > 170.0))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'fov' must be within [1, 170].");
        if (speed && !(*speed > 0.0))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "'speed' must be greater than 0.");

        std::optional<std::string> projection;
        if (BridgeJson::Find(params, "projection") != nullptr)
        {
            const auto projOpt = BridgeJson::GetString(params, "projection");
            if (!projOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'projection' must be 'perspective' or 'orthographic'.");
            const std::string lower = Engine::ToLowerAscii(*projOpt);
            if (lower != "perspective" && lower != "orthographic")
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'projection' must be 'perspective' or 'orthographic'.");
            projection = lower;
        }

        // entityId가 있으면 현재 씬(PIE 중이면 PIE 씬)의 월드 위치를 바라본다. 움직이는 물체를 따라가며 찍을 때 쓴다.
        if (const auto entityId = BridgeJson::GetUint64(params, "entityId"))
        {
            auto* scene = SceneManager::IsCreated() ? SceneManager::Get().GetCurrentScene() : nullptr;
            const Engine::Entity entity = scene ? scene->FindEntityById(*entityId) : Engine::Entity::Null();
            if (!entity)
                return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");
            const auto* world = scene->GetRegistry().try_get<Engine::WorldTransformComponent>(entity.GetEntityHandle());
            if (!world)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Entity has no WorldTransformComponent.");
            target = Engine::vec3(world->worldMatrix[3]);
        }

        if (!target && !position && !rotation && !projection && !fov && !speed && !nearPlane && !farPlane)
        {
            return BridgeRpcResponse::Fail("MISSING_FIELD",
                "viewport.set_camera requires at least one of 'target', 'entityId', 'position', 'rotation', 'projection', 'fov', 'speed', 'nearPlane', or 'farPlane'.");
        }

        auto* controller = viewport->GetCameraController();
        auto* transform = controller ? controller->GetTransformComponent() : nullptr;
        auto* camera = controller ? controller->GetCameraComponent() : nullptr;
        if (!controller || !transform || !camera)
            return BridgeRpcResponse::Fail("CAMERA_UNAVAILABLE", "Editor camera is not available.");

        if (projection)
            viewport->SetPerspective(*projection == "perspective");
        if (speed)
            controller->SetCameraSpeed(static_cast<Engine::f32>(*speed));
        if (fov)
        {
            camera->FOV = static_cast<Engine::f32>(*fov);
            camera->InvalidateCache();
        }
        if (nearPlane || farPlane)
        {
            const float nextNear = nearPlane ? static_cast<float>(*nearPlane) : camera->NearPlane;
            const float nextFar = farPlane ? static_cast<float>(*farPlane) : camera->FarPlane;
            if (!viewport->SetCameraClipPlanes(nextNear, nextFar))
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid camera clip planes (nearPlane/farPlane).");
        }

        if (target)
        {
            // position(절대) > offset(target 기준) > 기본값(target 뒤 위 45도, 10 m) 순서로 카메라 위치를 정한다.
            const Engine::vec3 cameraPosition = position ? *position : *target + (offset ? *offset : Engine::vec3(0.0f, 7.0f, 7.0f));
            if (!viewport->LookAtWorldPoint(cameraPosition, *target))
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Camera position must differ from target and the editor camera must exist.");
        }
        else
        {
            if (position)
                (void)transform->SetLocalPosition(*position);
            if (rotation)
                controller->SetControlRotation(*rotation);
        }

        controller->RefreshMatrices();

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["position"] = Vec3ToJson(transform->position);
        result["forward"] = Vec3ToJson(glm::normalize(transform->GetLocalForward()));
        result["rotation"] = Vec3ToJson(transform->eulerRotation);
        if (target)
            result["target"] = Vec3ToJson(*target);
        result["projection"] = BridgeJson::String(camera->CameraType == Engine::ECameraType::Orthographic ? "orthographic" : "perspective");
        result["fov"] = MakeDouble(camera->FOV);
        result["nearPlane"] = MakeDouble(camera->NearPlane);
        result["farPlane"] = MakeDouble(camera->FarPlane);
        result["speed"] = MakeDouble(controller->GetCameraSpeed());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportGetDebugOptions()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        BridgeJsonArray availableRTs;
        for (const auto& rtName : viewport->GetAvailableRenderTargetNames())
        {
            availableRTs.push_back(BridgeJson::String(Engine::Unicode::WideToUtf8(rtName)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["grid"] = BridgeJson::Bool(viewport->IsGridVisible());
        result["colliders"] = BridgeJson::Bool(viewport->IsDrawColliders());
        result["gameplayGizmos"] = BridgeJson::Bool(viewport->IsDrawGameplayGizmos());
        result["navGrid"] = BridgeJson::Bool(viewport->IsShowNavGridOverlay());
        result["navMesh"] = BridgeJson::Bool(viewport->IsShowNavMeshOverlay());
        result["realtime"] = BridgeJson::Bool(viewport->IsRealtime());
        result["showFinalComposed"] = BridgeJson::Bool(viewport->IsShowFinalComposed());
        result["selectedRenderTarget"] = BridgeJson::String(Engine::Unicode::WideToUtf8(viewport->GetSelectedRenderTargetName()));
        result["availableRenderTargets"] = BridgeJson::Array(std::move(availableRTs));
        result["channelView"] = BridgeJson::String(ChannelViewToString(viewport->GetChannelFilter().GetChannelView()));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportSetDebugOptions(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto parseOptionalBool = [&](std::string_view key, std::optional<bool>& out) -> bool
        {
            if (BridgeJson::Find(params, key) == nullptr) return true;
            const auto val = BridgeJson::GetBool(params, key);
            if (!val) return false;
            out = *val;
            return true;
        };

        std::optional<bool> grid, colliders, gameplayGizmos, navGrid, navMesh, realtime, showFinalComposed;
        if (!parseOptionalBool("grid", grid) || !parseOptionalBool("colliders", colliders) ||
            !parseOptionalBool("gameplayGizmos", gameplayGizmos) || !parseOptionalBool("navGrid", navGrid) ||
            !parseOptionalBool("navMesh", navMesh) || !parseOptionalBool("realtime", realtime) ||
            !parseOptionalBool("showFinalComposed", showFinalComposed))
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Boolean debug option fields must be true or false.");
        }

        std::optional<std::string> previewRenderTarget;
        if (BridgeJson::Find(params, "previewRenderTarget") != nullptr)
        {
            const auto rtOpt = BridgeJson::GetString(params, "previewRenderTarget");
            if (!rtOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'previewRenderTarget' must be a string.");
            previewRenderTarget = *rtOpt;
        }

        std::optional<EViewportChannelView> channelView;
        if (BridgeJson::Find(params, "channelView") != nullptr)
        {
            const auto chOpt = BridgeJson::GetString(params, "channelView");
            if (!chOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'channelView' must be a string ('rgba', 'rgb', 'r', 'g', 'b', 'a').");
            channelView = ParseChannelView(*chOpt);
            if (!channelView)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unsupported channelView '" + *chOpt + "'.");
        }

        // SetPreviewRenderTarget toggles m_Grid, so apply previewRenderTarget / showFinalComposed before grid.
        if (previewRenderTarget)
        {
            const std::wstring wideName = Engine::Unicode::Utf8ToWide(*previewRenderTarget);
            if (!viewport->SetPreviewRenderTarget(wideName))
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown render target '" + *previewRenderTarget + "'.");
        }
        if (showFinalComposed)
            viewport->SetShowFinalComposed(*showFinalComposed);

        if (grid)
            viewport->SetGridVisible(*grid);
        if (colliders)
            viewport->SetDrawColliders(*colliders);
        if (gameplayGizmos)
            viewport->SetDrawGameplayGizmos(*gameplayGizmos);
        if (navGrid)
            viewport->SetShowNavGridOverlay(*navGrid);
        if (navMesh)
            viewport->SetShowNavMeshOverlay(*navMesh);
        if (realtime)
            viewport->SetRealtime(*realtime);
        if (channelView)
            viewport->GetChannelFilter().SetChannelView(*channelView);

        return HandleViewportGetDebugOptions();
    }

    namespace
    {
        const char* RaytracedModeToString(Engine::ERaytracedShadowMode mode)
        {
            switch (mode)
            {
            case Engine::ERaytracedShadowMode::On: return "on";
            case Engine::ERaytracedShadowMode::Off: return "off";
            case Engine::ERaytracedShadowMode::Inherit:
            default: return "inherit";
            }
        }

        std::optional<Engine::ERaytracedShadowMode> ParseRaytracedMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "inherit") return Engine::ERaytracedShadowMode::Inherit;
            if (lower == "on") return Engine::ERaytracedShadowMode::On;
            if (lower == "off") return Engine::ERaytracedShadowMode::Off;
            return std::nullopt;
        }

        const char* AmbientOcclusionModeToString(Engine::EAmbientOcclusionMode mode)
        {
            switch (mode)
            {
            case Engine::EAmbientOcclusionMode::Off: return "off";
            case Engine::EAmbientOcclusionMode::ScreenSpace: return "screenSpace";
            case Engine::EAmbientOcclusionMode::Raytraced: return "raytraced";
            case Engine::EAmbientOcclusionMode::Inherit:
            default: return "inherit";
            }
        }

        std::optional<Engine::EAmbientOcclusionMode> ParseAmbientOcclusionMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "inherit") return Engine::EAmbientOcclusionMode::Inherit;
            if (lower == "off") return Engine::EAmbientOcclusionMode::Off;
            if (lower == "screenspace" || lower == "ssao" || lower == "gtao") return Engine::EAmbientOcclusionMode::ScreenSpace;
            if (lower == "raytraced" || lower == "rtao") return Engine::EAmbientOcclusionMode::Raytraced;
            return std::nullopt;
        }

        const char* AntiAliasingModeToString(Engine::EAntiAliasingMode mode)
        {
            switch (mode)
            {
            case Engine::EAntiAliasingMode::TAA: return "taa";
            case Engine::EAntiAliasingMode::Off: return "off";
            case Engine::EAntiAliasingMode::FXAA: return "fxaa";
            case Engine::EAntiAliasingMode::Inherit:
            default: return "inherit";
            }
        }

        std::optional<Engine::EAntiAliasingMode> ParseAntiAliasingMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "inherit") return Engine::EAntiAliasingMode::Inherit;
            if (lower == "taa") return Engine::EAntiAliasingMode::TAA;
            if (lower == "off") return Engine::EAntiAliasingMode::Off;
            if (lower == "fxaa") return Engine::EAntiAliasingMode::FXAA;
            return std::nullopt;
        }

        const char* UpscalerBackendToString(Engine::EUpscalerBackend backend)
        {
            switch (backend)
            {
            case Engine::EUpscalerBackend::Off: return "off";
            case Engine::EUpscalerBackend::FSR: return "fsr";
            case Engine::EUpscalerBackend::DLSS: return "dlss";
            case Engine::EUpscalerBackend::NativeTSR:
            default: return "nativeTSR";
            }
        }

        std::optional<Engine::EUpscalerBackend> ParseUpscalerBackend(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "off") return Engine::EUpscalerBackend::Off;
            if (lower == "nativetsr" || lower == "tsr") return Engine::EUpscalerBackend::NativeTSR;
            if (lower == "fsr") return Engine::EUpscalerBackend::FSR;
            if (lower == "dlss") return Engine::EUpscalerBackend::DLSS;
            return std::nullopt;
        }

        const char* UpscalingQualityToString(Engine::EUpscalingQuality quality)
        {
            switch (quality)
            {
            case Engine::EUpscalingQuality::Quality: return "quality";
            case Engine::EUpscalingQuality::Balanced: return "balanced";
            case Engine::EUpscalingQuality::Performance: return "performance";
            case Engine::EUpscalingQuality::UltraPerformance: return "ultraPerformance";
            case Engine::EUpscalingQuality::Custom: return "custom";
            case Engine::EUpscalingQuality::Native:
            default: return "native";
            }
        }

        std::optional<Engine::EUpscalingQuality> ParseUpscalingQuality(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(text);
            if (lower == "native") return Engine::EUpscalingQuality::Native;
            if (lower == "quality") return Engine::EUpscalingQuality::Quality;
            if (lower == "balanced") return Engine::EUpscalingQuality::Balanced;
            if (lower == "performance") return Engine::EUpscalingQuality::Performance;
            if (lower == "ultraperformance" || lower == "ultra_performance") return Engine::EUpscalingQuality::UltraPerformance;
            if (lower == "custom") return Engine::EUpscalingQuality::Custom;
            return std::nullopt;
        }
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportGetRenderSettings()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        const auto& pipeline = viewport->GetDeferredPipeline();
        BridgeJsonArray passes;
        for (const auto& pass : viewport->GetPassOptions())
        {
            BridgeJsonObject entry;
            entry["name"] = BridgeJson::String(Engine::Unicode::WideToUtf8(pass.Name));
            entry["enabled"] = BridgeJson::Bool(pass.Enabled);
            passes.push_back(BridgeJson::Object(std::move(entry)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["renderPasses"] = BridgeJson::Array(std::move(passes));
        result["raytracedShadow"] = BridgeJson::String(RaytracedModeToString(pipeline.GetRaytracedShadowMode()));
        result["raytracedShadowActive"] = BridgeJson::Bool(pipeline.IsRaytracedShadowActive());
        result["raytracedReflection"] = BridgeJson::String(RaytracedModeToString(pipeline.GetRaytracedReflectionMode()));
        result["raytracedReflectionActive"] = BridgeJson::Bool(pipeline.IsRaytracedReflectionActive());
        result["probeGI"] = BridgeJson::String(RaytracedModeToString(pipeline.GetProbeGIMode()));
        result["probeGIActive"] = BridgeJson::Bool(pipeline.IsProbeGIActive());
        result["probeGIDebugView"] = BridgeJson::Bool(pipeline.IsProbeGIDebugView());
        result["ambientOcclusion"] = BridgeJson::String(AmbientOcclusionModeToString(pipeline.GetAmbientOcclusionMode()));
        result["activeAmbientOcclusion"] = BridgeJson::String(AmbientOcclusionModeToString(pipeline.GetActiveAmbientOcclusion()));
        result["antiAliasing"] = BridgeJson::String(AntiAliasingModeToString(pipeline.GetAntiAliasingMode()));
        result["temporalAAActive"] = BridgeJson::Bool(pipeline.IsTemporalAAActive());
        result["upscalerBackend"] = BridgeJson::String(UpscalerBackendToString(pipeline.GetUpscalerBackend()));
        result["fsrActive"] = BridgeJson::Bool(pipeline.IsFSRActive());
        result["upscalingQuality"] = BridgeJson::String(UpscalingQualityToString(pipeline.GetUpscalingQuality()));
        result["upscalingSharpness"] = BridgeJsonValue{ static_cast<double>(pipeline.GetUpscalingSharpness()) };
        result["dynamicResolution"] = BridgeJson::Bool(pipeline.IsDynamicResolutionEnabled());
        result["dynamicResolutionTargetFps"] = BridgeJsonValue{ static_cast<double>(pipeline.GetDynamicResolutionTargetFPS()) };
        result["orderIndependentTransparency"] = BridgeJson::Bool(pipeline.IsOrderIndependentTransparency());
        result["orderIndependentTransparencyActive"] = BridgeJson::Bool(pipeline.IsOrderIndependentTransparencyActive());
        result["subsurfaceScattering"] = BridgeJson::Bool(pipeline.IsSubsurfaceScattering());
        result["subsurfaceWidth"] = BridgeJsonValue{ static_cast<double>(pipeline.GetSubsurfaceWidth()) };
        result["subsurfaceScatteringActive"] = BridgeJson::Bool(pipeline.IsSubsurfaceScatteringActive());
        result["renderWidth"] = BridgeJson::Uint(pipeline.GetWidth());
        result["renderHeight"] = BridgeJson::Uint(pipeline.GetHeight());
        result["displayWidth"] = BridgeJson::Uint(pipeline.GetDisplayWidth());
        result["displayHeight"] = BridgeJson::Uint(pipeline.GetDisplayHeight());
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportSetRenderSettings(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto& pipeline = viewport->GetDeferredPipeline();
        auto& passOptions = viewport->GetPassOptions();

        if (const auto* passesVal = BridgeJson::Find(params, "renderPasses"))
        {
            if (!passesVal->is_object())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'renderPasses' must be an object mapping pass names to booleans.");
            const auto& passesObj = passesVal->get_object();
            for (const auto& [name, val] : passesObj)
            {
                const bool* boolVal = val.get_if<bool>();
                if (!boolVal)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Pass enabled value for '" + name + "' must be boolean.");
                const std::wstring wideName = Engine::Unicode::Utf8ToWide(name);
                bool found = false;
                for (auto& pass : passOptions)
                {
                    if (pass.Name == wideName)
                    {
                        pass.Enabled = *boolVal;
                        if (Engine::RenderPassManager::IsCreated())
                        {
                            if (auto* rp = Engine::RenderPassManager::Get().GetRenderPassByID(pass.PassID))
                                rp->SetEnabled(pass.Enabled);
                        }
                        found = true;
                        break;
                    }
                }
                if (!found)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown render pass '" + name + "'.");
            }
        }

        if (const auto s = BridgeJson::GetString(params, "raytracedShadow"))
        {
            const auto mode = ParseRaytracedMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'raytracedShadow' mode.");
            pipeline.SetRaytracedShadowMode(*mode);
        }
        if (const auto s = BridgeJson::GetString(params, "raytracedReflection"))
        {
            const auto mode = ParseRaytracedMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'raytracedReflection' mode.");
            pipeline.SetRaytracedReflectionMode(*mode);
        }
        if (const auto s = BridgeJson::GetString(params, "probeGI"))
        {
            const auto mode = ParseRaytracedMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'probeGI' mode.");
            pipeline.SetProbeGIMode(*mode);
        }
        if (const auto b = BridgeJson::GetBool(params, "probeGIDebugView"))
            pipeline.SetProbeGIDebugView(*b);

        if (const auto s = BridgeJson::GetString(params, "ambientOcclusion"))
        {
            const auto mode = ParseAmbientOcclusionMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'ambientOcclusion' mode.");
            pipeline.SetAmbientOcclusionMode(*mode);
        }
        if (const auto s = BridgeJson::GetString(params, "antiAliasing"))
        {
            const auto mode = ParseAntiAliasingMode(*s);
            if (!mode) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'antiAliasing' mode.");
            pipeline.SetAntiAliasingMode(*mode);
        }
        if (const auto s = BridgeJson::GetString(params, "upscalerBackend"))
        {
            const auto backend = ParseUpscalerBackend(*s);
            if (!backend) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'upscalerBackend'.");
            pipeline.SetUpscalerBackend(*backend);
        }
        if (const auto s = BridgeJson::GetString(params, "upscalingQuality"))
        {
            const auto quality = ParseUpscalingQuality(*s);
            if (!quality) return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'upscalingQuality'.");
            pipeline.SetUpscalingQuality(*quality);
        }

        bool numInvalid = false;
        if (const auto sharpness = GetFiniteNumber(params, "upscalingSharpness", numInvalid))
            pipeline.SetUpscalingSharpness(std::clamp(static_cast<float>(*sharpness), 0.0f, 1.0f));
        if (const auto targetFps = GetFiniteNumber(params, "dynamicResolutionTargetFps", numInvalid))
            pipeline.SetDynamicResolutionTargetFPS(std::clamp(static_cast<float>(*targetFps), 30.0f, 240.0f));
        const auto sssWidth = GetFiniteNumber(params, "subsurfaceWidth", numInvalid);
        if (numInvalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Numeric render settings must be finite numbers.");

        if (const auto b = BridgeJson::GetBool(params, "dynamicResolution"))
            pipeline.SetDynamicResolutionEnabled(*b);
        if (const auto b = BridgeJson::GetBool(params, "orderIndependentTransparency"))
            pipeline.SetOrderIndependentTransparency(*b);

        const auto sssEnabled = BridgeJson::GetBool(params, "subsurfaceScattering");
        if (sssEnabled || sssWidth)
        {
            pipeline.SetSubsurfaceScattering(
                sssEnabled.value_or(pipeline.IsSubsurfaceScattering()),
                sssWidth ? std::clamp(static_cast<float>(*sssWidth), 0.0f, 0.2f) : pipeline.GetSubsurfaceWidth());
        }

        return HandleViewportGetRenderSettings();
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportGetPostProcess()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto* postChain = viewport->GetPostProcessChain();
        if (!postChain)
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Post-process chain is unavailable.");

        std::string json;
        if (!postChain->GetPipeline().SaveToString(json))
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Failed to serialize post-process pipeline.");

        BridgeJsonValue parsed;
        if (!BridgeJson::Parse(json, parsed) || !parsed.is_object())
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Failed to parse serialized post-process JSON.");

        BridgeJsonObject result = parsed.get_object();
        result["ok"] = BridgeJson::Bool(true);
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportSetPostProcess(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        auto* viewport = SceneViewportPanel::GetActiveSceneViewport();
        if (!viewport)
            return BridgeRpcResponse::Fail("VIEWPORT_NOT_FOUND", "No active Scene Viewport.");

        auto* postChain = viewport->GetPostProcessChain();
        if (!postChain)
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Post-process chain is unavailable.");

        auto& pipeline = postChain->GetPipeline();
        std::string json;
        if (!pipeline.SaveToString(json))
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Failed to serialize post-process pipeline.");

        BridgeJsonValue parsed;
        if (!BridgeJson::Parse(json, parsed) || !parsed.is_object())
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Failed to parse serialized post-process JSON.");

        auto rootObj = parsed.get_object();
        auto* effectsVal = BridgeJson::Find(rootObj, "Effects");
        if (!effectsVal || !effectsVal->is_array())
            return BridgeRpcResponse::Fail("INTERNAL_ERROR", "Serialized post-process JSON has no 'Effects' array.");
        auto effectsArr = effectsVal->get_array();

        auto applyPatch = [&](const std::string& name, const std::optional<bool>& enabled, const BridgeJsonValue* paramPatch) -> BridgeRpcResponse
        {
            bool matched = false;
            std::string available;
            for (auto& item : effectsArr)
            {
                if (!item.is_object()) continue;
                auto obj = item.get_object();
                const auto curName = BridgeJson::GetString(obj, "Name");
                if (curName)
                {
                    if (!available.empty()) available += ", ";
                    available += *curName;
                }
                if (curName && *curName == name)
                {
                    if (enabled)
                        obj["Enabled"] = BridgeJson::Bool(*enabled);
                    if (paramPatch)
                    {
                        if (!paramPatch->is_object())
                            return BridgeRpcResponse::Fail("INVALID_VALUE", "'parameters' for '" + name + "' must be an object.");
                        BridgeJsonObject mergedParams;
                        if (const auto* existing = BridgeJson::Find(obj, "Parameters"); existing && existing->is_object())
                            mergedParams = existing->get_object();
                        for (const auto& [k, v] : paramPatch->get_object())
                            mergedParams[k] = v;
                        obj["Parameters"] = BridgeJson::Object(std::move(mergedParams));
                    }
                    item = BridgeJson::Object(std::move(obj));
                    matched = true;
                    break;
                }
            }
            if (!matched)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown post-process effect '" + name + "'. Available: " + available);
            return BridgeRpcResponse::Ok(BridgeJson::Object({}));
        };

        if (const auto singleName = BridgeJson::GetString(params, "effectName"))
        {
            const auto err = applyPatch(*singleName, BridgeJson::GetBool(params, "enabled"), BridgeJson::Find(params, "parameters"));
            if (!err.Succeeded) return err;
        }
        else if (const auto* patchList = BridgeJson::Find(params, "effects"))
        {
            if (!patchList->is_array())
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'effects' must be an array.");
            for (const auto& entry : patchList->get_array())
            {
                if (!entry.is_object())
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Each entry in 'effects' must be an object.");
                const auto& entryObj = entry.get_object();
                const auto name = BridgeJson::GetString(entryObj, "effectName").has_value()
                    ? BridgeJson::GetString(entryObj, "effectName")
                    : BridgeJson::GetString(entryObj, "Name");
                if (!name)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Post-process entry missing 'effectName'.");
                const auto enabled = BridgeJson::GetBool(entryObj, "enabled").has_value()
                    ? BridgeJson::GetBool(entryObj, "enabled")
                    : BridgeJson::GetBool(entryObj, "Enabled");
                const auto* paramPatch = BridgeJson::Find(entryObj, "parameters")
                    ? BridgeJson::Find(entryObj, "parameters")
                    : BridgeJson::Find(entryObj, "Parameters");
                const auto err = applyPatch(*name, enabled, paramPatch);
                if (!err.Succeeded) return err;
            }
        }
        else
        {
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Provide 'effectName' (with 'enabled'/'parameters') or 'effects' array.");
        }

        rootObj["Effects"] = BridgeJson::Array(std::move(effectsArr));
        const std::string updatedJson = BridgeJson::Dump(BridgeJson::Object(std::move(rootObj)), false);
        if (!pipeline.LoadFromString(updatedJson))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "Failed to apply post-process settings.");

        return HandleViewportGetPostProcess();
    }

    BridgeRpcResponse EditorBridgeService::HandleEditorGetStats()
    {
        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);

        if (Engine::TimeManager::IsCreated())
        {
            const auto& tm = Engine::TimeManager::Get();
            result["fps"] = BridgeJson::Uint(tm.GetFPS());
            result["deltaTime"] = MakeDouble(tm.GetDeltaTime());
            result["totalTime"] = MakeDouble(tm.GetTotalTime());
            result["fixedStep"] = MakeDouble(tm.GetFixedStep());
            result["targetFps"] = BridgeJson::Uint(tm.GetTargetFPS());
            result["timeScale"] = MakeDouble(tm.GetTimeScale());
        }
        else
        {
            result["fps"] = BridgeJson::Uint(0);
            result["deltaTime"] = MakeDouble(0.0);
            result["totalTime"] = MakeDouble(0.0);
            result["fixedStep"] = MakeDouble(0.0);
            result["targetFps"] = BridgeJson::Uint(0);
            result["timeScale"] = MakeDouble(1.0);
        }

        result["playState"] = BridgeJson::String(PIEManager::IsCreated() ? PlayStateToString(PIEManager::Get().GetState()) : "Edit");

        std::uint64_t entityCount = 0;
        if (SceneManager::IsCreated())
        {
            if (auto* scene = SceneManager::Get().GetCurrentScene())
                entityCount = static_cast<std::uint64_t>(CollectSortedEntities(*scene).size());
        }
        result["entityCount"] = BridgeJson::Uint(entityCount);

        const Engine::RHI* rhi = Engine::Renderer::IsCreated() ? Engine::Renderer::Get().GetRHI() : nullptr;
        if (rhi != nullptr)
        {
            const Engine::RHIFrameMetrics& metrics = rhi->GetLastFrameMetrics();
            result["metricsAvailable"] = BridgeJson::Bool(metrics.Available);
            result["renderSucceeded"] = BridgeJson::Bool(metrics.RenderSucceeded);
            result["drawCalls"] = BridgeJson::Uint(metrics.DrawCalls);
            result["indexedDrawCalls"] = BridgeJson::Uint(metrics.IndexedDrawCalls);
            result["totalDrawCalls"] = BridgeJson::Uint(metrics.GetTotalDrawCalls());
            result["submittedVertices"] = BridgeJson::Uint(metrics.SubmittedVertices);
            result["submittedIndices"] = BridgeJson::Uint(metrics.SubmittedIndices);
            result["totalCpuTimeMs"] = MakeDouble(metrics.TotalCPUTimeMs);
            result["totalGpuTimeMs"] = MakeDouble(metrics.TotalGPUTimeMs);
            result["vramBudgetMB"] = BridgeJson::Uint(metrics.MemoryStats.DedicatedVRAMBudgetMB);
            result["vramUsageMB"] = BridgeJson::Uint(metrics.MemoryStats.DedicatedVRAMUsageMB);
            result["sharedSystemMemoryUsageMB"] = BridgeJson::Uint(metrics.MemoryStats.SharedSystemMemoryUsageMB);
            result["allocatedDescriptors"] = BridgeJson::Uint(metrics.MemoryStats.AllocatedDescriptors);
        }
        else
        {
            result["metricsAvailable"] = BridgeJson::Bool(false);
            result["renderSucceeded"] = BridgeJson::Bool(false);
            result["drawCalls"] = BridgeJson::Uint(0);
            result["indexedDrawCalls"] = BridgeJson::Uint(0);
            result["totalDrawCalls"] = BridgeJson::Uint(0);
            result["submittedVertices"] = BridgeJson::Uint(0);
            result["submittedIndices"] = BridgeJson::Uint(0);
            result["totalCpuTimeMs"] = MakeDouble(0.0);
            result["totalGpuTimeMs"] = MakeDouble(0.0);
            result["vramBudgetMB"] = BridgeJson::Uint(0);
            result["vramUsageMB"] = BridgeJson::Uint(0);
            result["sharedSystemMemoryUsageMB"] = BridgeJson::Uint(0);
            result["allocatedDescriptors"] = BridgeJson::Uint(0);
        }

        if (m_Telemetry)
            m_Telemetry->PopulateEditorSceneFrameStats(result);

        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneRaycast(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        bool vecInvalid = false;
        const auto origin = GetVec3(params, "origin", vecInvalid);
        const auto direction = GetVec3(params, "direction", vecInvalid);
        if (vecInvalid || !origin || !direction)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.raycast requires finite [x, y, z] 'origin' and 'direction'.");

        const float dirLenSq = glm::dot(*direction, *direction);
        if (!(dirLenSq > 1.0e-12f))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.raycast 'direction' must be non-zero.");

        bool numInvalid = false;
        const auto maxDistanceOpt = GetFiniteNumber(params, "maxDistance", numInvalid);
        if (numInvalid || (maxDistanceOpt && !(*maxDistanceOpt > 0.0)))
            return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.raycast 'maxDistance' must be a positive finite number.");

        bool all = false;
        if (BridgeJson::Find(params, "all") != nullptr)
        {
            const auto allOpt = BridgeJson::GetBool(params, "all");
            if (!allOpt)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.raycast 'all' must be a boolean.");
            all = *allOpt;
        }

        const Engine::Ray ray(*origin, glm::normalize(*direction));
        const Engine::f32 maxDistance = static_cast<Engine::f32>(maxDistanceOpt.value_or(1000.0));

        std::vector<Engine::SceneRaycastHit> hits;
        if (all)
        {
            hits = Engine::PhysicsSystem::RaycastAll(*scene, ray, maxDistance);
        }
        else
        {
            Engine::SceneRaycastHit singleHit{};
            if (Engine::PhysicsSystem::Raycast(*scene, ray, singleHit, maxDistance))
                hits.push_back(singleHit);
        }

        const auto& world = scene->GetRegistry();
        BridgeJsonArray hitsJson;
        for (const auto& entry : hits)
        {
            std::uint64_t entityId = 0;
            std::string entityName;
            if (entry.Entity != entt::null && world.valid(entry.Entity))
            {
                if (const auto* idComp = world.try_get<Engine::IDComponent>(entry.Entity))
                    entityId = idComp->id;
                if (const auto* nameComp = world.try_get<Engine::NameComponent>(entry.Entity))
                    entityName = Engine::Unicode::WideToUtf8(nameComp->name);
            }

            BridgeJsonObject hitObj;
            hitObj["entityId"] = BridgeJson::Uint(entityId);
            hitObj["entityName"] = BridgeJson::String(entityName);
            hitObj["distance"] = MakeDouble(entry.Hit.distance);
            hitObj["point"] = Vec3ToJson(entry.Hit.point);
            hitObj["normal"] = Vec3ToJson(entry.Hit.normal);
            hitsJson.push_back(BridgeJson::Object(std::move(hitObj)));
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["hit"] = BridgeJson::Bool(!hits.empty());
        result["count"] = BridgeJson::Uint(hits.size());
        result["hits"] = BridgeJson::Array(std::move(hitsJson));
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    BridgeRpcResponse EditorBridgeService::HandleSceneGetBounds(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        const auto entityId = BridgeJson::GetUint64(params, "entityId");
        if (!entityId || *entityId == 0)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "scene.get_bounds requires positive integer 'entityId'.");

        const Engine::Entity entity = scene->FindEntityById(*entityId);
        if (!entity)
            return BridgeRpcResponse::Fail("ENTITY_NOT_FOUND", "Entity " + std::to_string(*entityId) + " was not found.");

        const auto& world = scene->GetRegistry();
        const entt::entity handle = entity.GetEntityHandle();
        Engine::mat4 worldMatrix(1.0f);
        if (const auto* wt = world.try_get<Engine::WorldTransformComponent>(handle))
            worldMatrix = wt->worldMatrix;
        else
            (void)Engine::TransformSystem::TryGetWorldMatrix(world, handle, worldMatrix);

        const Engine::vec3 worldPosition(worldMatrix[3]);

        Engine::BoundingBox worldBounds;
        bool hasBounds = false;

        if (const auto* smr = world.try_get<Engine::StaticMeshRendererComponent>(handle))
        {
            if (const Engine::Mesh* mesh = smr->meshHandle.Get())
            {
                Engine::BoundingBox localBox(mesh->GetMin(), mesh->GetMax());
                Engine::BoundingBox transformed;
                if (localBox.TryTransformToAABB(worldMatrix, transformed))
                    MergeBoundingBox(worldBounds, hasBounds, transformed);
            }
        }

        if (const auto* skmr = world.try_get<Engine::SkinnedMeshRendererComponent>(handle))
        {
            const Engine::Mesh* mesh = skmr->meshHandle.Get();
            if (skmr->runtimeEquipment.isEquipped && skmr->runtimeEquipment.mesh.IsValid())
                mesh = skmr->runtimeEquipment.mesh.Get();
            if (mesh)
            {
                Engine::BoundingBox localBox(mesh->GetMin(), mesh->GetMax());
                Engine::BoundingBox transformed;
                if (localBox.TryTransformToAABB(worldMatrix, transformed))
                    MergeBoundingBox(worldBounds, hasBounds, transformed);
            }
        }

        if (const auto* collider = world.try_get<Engine::ColliderComponent>(handle))
        {
            Engine::BoundingBox localBox;
            Engine::BoundingBox transformed;
            if (ComputeLocalColliderBounds(*collider, localBox) && localBox.TryTransformToAABB(worldMatrix, transformed))
                MergeBoundingBox(worldBounds, hasBounds, transformed);
        }

        BridgeJsonObject result;
        result["ok"] = BridgeJson::Bool(true);
        result["entityId"] = BridgeJson::Uint(*entityId);
        result["hasBounds"] = BridgeJson::Bool(hasBounds);
        result["worldPosition"] = Vec3ToJson(worldPosition);
        if (hasBounds)
        {
            result["min"] = Vec3ToJson(worldBounds.min);
            result["max"] = Vec3ToJson(worldBounds.max);
            result["center"] = Vec3ToJson(worldBounds.Center());
            result["extents"] = Vec3ToJson(worldBounds.Extent());
        }
        return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(result)));
    }

    namespace
    {
        const char* ScreenEffectModeToString(Engine::EScreenEffectBuiltinMode mode) noexcept
        {
            switch (mode)
            {
            case Engine::EScreenEffectBuiltinMode::SpeedLines: return "SpeedLines";
            case Engine::EScreenEffectBuiltinMode::RadialBlur: return "RadialBlur";
            case Engine::EScreenEffectBuiltinMode::VignetteFlash: return "VignetteFlash";
            case Engine::EScreenEffectBuiltinMode::ColorFlash: return "ColorFlash";
            case Engine::EScreenEffectBuiltinMode::CustomMaterial: return "CustomMaterial";
            default: return "SpeedLines";
            }
        }

        std::optional<Engine::EScreenEffectType> ParseBridgeScreenEffectType(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "speedlines" || lower == "speed_lines" || lower == "wind") return Engine::EScreenEffectType::SpeedLines;
            if (lower == "radialblur" || lower == "radial_blur") return Engine::EScreenEffectType::RadialBlur;
            if (lower == "vignetteflash" || lower == "vignette_flash" || lower == "vignette") return Engine::EScreenEffectType::VignetteFlash;
            if (lower == "colorflash" || lower == "color_flash" || lower == "flash") return Engine::EScreenEffectType::ColorFlash;
            if (lower == "custommaterial" || lower == "custom_material" || lower == "material") return Engine::EScreenEffectType::CustomMaterial;
            return std::nullopt;
        }

        std::optional<Engine::vec4> GetBridgeVec4(const BridgeJsonObject& params, std::string_view key, bool& outInvalid)
        {
            double v[4] = {};
            if (!BridgeJson::GetFixedDoubleArray(params, key, v, 4, &outInvalid))
                return std::nullopt;
            return Engine::vec4(static_cast<Engine::f32>(v[0]), static_cast<Engine::f32>(v[1]),
                static_cast<Engine::f32>(v[2]), static_cast<Engine::f32>(v[3]));
        }

        BridgeJsonValue Vec2ToJson(const Engine::vec2& v) { return BridgeJson::DoubleArray({ v.x, v.y }); }
        BridgeJsonValue Vec4ToJson(const Engine::vec4& v) { return BridgeJson::DoubleArray({ v.x, v.y, v.z, v.w }); }

        Engine::ResourceHandle<Engine::MaterialInterface> ResolveBridgeScreenMaterial(const std::string& uriOrPath)
        {
            if (uriOrPath.empty()) return {};
            auto& rm = Engine::ResourceManager::Get();
            const std::wstring key = Engine::Unicode::Utf8ToWide(uriOrPath);
            auto handle = rm.GetResourceHandle<Engine::MaterialInterface>(key);
            if (!handle.IsValid())
                handle = Engine::ResourceHandle<Engine::MaterialInterface>(rm.LoadFile(Engine::PlatformPath::ResolveUri(key).wstring()));
            return handle;
        }

        Engine::vec3 ResolveActiveViewportCameraPosition()
        {
            if (auto* viewport = SceneViewportPanel::GetActiveSceneViewport())
            {
                if (auto* controller = viewport->GetCameraController())
                {
                    if (auto* transform = controller->GetTransformComponent())
                        return transform->position;
                }
            }
            return Engine::vec3(0.0f);
        }

        BridgeJsonObject BuildScreenEffectsStateJson(const Engine::Scene& scene)
        {
            std::vector<Engine::ScreenEffectDrawItem> active;
            Engine::ScreenEffectSystem::CollectScreenEffects(scene, ResolveActiveViewportCameraPosition(), active);

            BridgeJsonArray arr;
            for (const auto& item : active)
            {
                BridgeJsonObject obj;
                obj["mode"] = BridgeJson::String(ScreenEffectModeToString(item.mode));
                obj["intensity"] = MakeDouble(item.intensity);
                obj["time"] = MakeDouble(item.time);
                obj["normalizedAge"] = MakeDouble(item.normalizedAge);
                obj["centerUV"] = Vec2ToJson(item.centerUV);
                obj["direction"] = Vec2ToJson(item.direction);
                obj["color"] = Vec4ToJson(item.color);
                obj["innerRadius"] = MakeDouble(item.innerRadius);
                obj["outerRadius"] = MakeDouble(item.outerRadius);
                obj["density"] = MakeDouble(item.density);
                obj["speed"] = MakeDouble(item.speed);
                obj["blurStrength"] = MakeDouble(item.blurStrength);
                obj["priority"] = BridgeJson::Int(item.priority);
                if (item.customMaterial)
                    obj["customMaterial"] = BridgeJson::String(Engine::Unicode::WideToUtf8(item.customMaterial->GetPath()));
                arr.push_back(BridgeJson::Object(std::move(obj)));
            }

            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["hasActiveEffects"] = BridgeJson::Bool(Engine::ScreenEffectSystem::HasActiveScreenEffects(scene));
            result["activeCount"] = BridgeJson::Uint(active.size());
            result["maxPasses"] = BridgeJson::Uint(Engine::PostProcessPipeline::MAX_SCREEN_EFFECT_PASSES);
            result["effects"] = BridgeJson::Array(std::move(arr));
            return result;
        }
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportGetScreenEffects()
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        return BridgeRpcResponse::Ok(BridgeJson::Object(BuildScreenEffectsStateJson(*scene)));
    }

    BridgeRpcResponse EditorBridgeService::HandleViewportControlScreenEffect(const BridgeJsonObject& params)
    {
        if (IsSceneLoadingNow())
            return BridgeRpcResponse::Fail("BUSY_SCENE_LOADING", "A scene is currently loading.");
        if (!SceneManager::IsCreated())
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "SceneManager is not initialized.");

        auto* scene = SceneManager::Get().GetCurrentScene();
        if (!scene)
            return BridgeRpcResponse::Fail("NO_ACTIVE_SCENE", "No active scene is open.");

        const auto actionOpt = BridgeJson::GetString(params, "action");
        if (!actionOpt)
            return BridgeRpcResponse::Fail("MISSING_FIELD", "viewport.control_screen_effect requires 'action'.");

        const std::string action = Engine::ToLowerAscii(*actionOpt);
        if (action == "clear_all")
        {
            Engine::ScreenEffectSystem::ClearScene(*scene);
            auto res = BuildScreenEffectsStateJson(*scene);
            res["action"] = BridgeJson::String("clear_all");
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(res)));
        }

        if (action == "stop_one_shot")
        {
            const auto handle = BridgeJson::GetUint64(params, "handle");
            if (!handle || *handle == 0)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "stop_one_shot requires positive integer 'handle'.");
            const bool stopped = Engine::ScreenEffectSystem::StopOneShot(*scene, *handle);
            auto res = BuildScreenEffectsStateJson(*scene);
            res["action"] = BridgeJson::String("stop_one_shot");
            res["handle"] = BridgeJson::Uint(*handle);
            res["stopped"] = BridgeJson::Bool(stopped);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(res)));
        }

        if (action == "clear_channel")
        {
            const auto keyOpt = BridgeJson::GetString(params, "channelKey");
            if (!keyOpt || keyOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "clear_channel requires non-empty 'channelKey'.");
            bool invalid = false;
            const auto fadeOut = GetFiniteNumber(params, "fadeOutTime", invalid);
            if (invalid || (fadeOut && *fadeOut < 0.0))
                return BridgeRpcResponse::Fail("INVALID_VALUE", "'fadeOutTime' must be a non-negative finite number.");
            Engine::ScreenEffectSystem::ClearChannel(*scene, *keyOpt, fadeOut ? static_cast<Engine::f32>(*fadeOut) : 0.25f);
            auto res = BuildScreenEffectsStateJson(*scene);
            res["action"] = BridgeJson::String("clear_channel");
            res["channelKey"] = BridgeJson::String(*keyOpt);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(res)));
        }

        bool invalid = false;
        const auto centerUV = GetVec2(params, "centerUV", invalid);
        const auto direction = GetVec2(params, "direction", invalid);
        const auto color = GetBridgeVec4(params, "color", invalid);
        const auto worldOrigin = GetVec3(params, "worldOrigin", invalid);
        const auto innerRadius = GetFiniteNumber(params, "innerRadius", invalid);
        const auto outerRadius = GetFiniteNumber(params, "outerRadius", invalid);
        const auto density = GetFiniteNumber(params, "density", invalid);
        const auto speed = GetFiniteNumber(params, "speed", invalid);
        const auto blurStrength = GetFiniteNumber(params, "blurStrength", invalid);
        const auto priorityNum = GetFiniteNumber(params, "priority", invalid);
        if (invalid)
            return BridgeRpcResponse::Fail("INVALID_VALUE", "One or more numeric/vector screen effect parameters are invalid.");

        Engine::EScreenEffectType effectType = Engine::EScreenEffectType::SpeedLines;
        if (const auto typeOpt = BridgeJson::GetString(params, "effectType"))
        {
            const auto parsed = ParseBridgeScreenEffectType(*typeOpt);
            if (!parsed)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown 'effectType': " + *typeOpt);
            effectType = *parsed;
        }

        Engine::ResourceHandle<Engine::MaterialInterface> customMat;
        if (const auto matOpt = BridgeJson::GetString(params, "customMaterial"))
            customMat = ResolveBridgeScreenMaterial(*matOpt);

        if (action == "play_one_shot")
        {
            const auto duration = GetFiniteNumber(params, "duration", invalid);
            const auto fadeIn = GetFiniteNumber(params, "fadeIn", invalid);
            const auto fadeOut = GetFiniteNumber(params, "fadeOut", invalid);
            const auto intensity = GetFiniteNumber(params, "intensity", invalid);
            const auto attenuationRadius = GetFiniteNumber(params, "attenuationRadius", invalid);
            if (invalid)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid timing or intensity parameter for play_one_shot.");

            Engine::ScreenEffectPlayDesc desc{};
            desc.type = effectType;
            desc.customMaterial = customMat;
            if (duration) desc.duration = static_cast<Engine::f32>(*duration);
            if (fadeIn) desc.fadeIn = static_cast<Engine::f32>(std::max(0.0, *fadeIn));
            if (fadeOut) desc.fadeOut = static_cast<Engine::f32>(std::max(0.0, *fadeOut));
            if (intensity) desc.peakIntensity = static_cast<Engine::f32>(std::max(0.0, *intensity));
            if (centerUV) desc.centerUV = *centerUV;
            if (direction) desc.direction = *direction;
            if (color) desc.color = *color;
            if (innerRadius) desc.innerRadius = static_cast<Engine::f32>(*innerRadius);
            if (outerRadius) desc.outerRadius = static_cast<Engine::f32>(*outerRadius);
            if (density) desc.density = static_cast<Engine::f32>(*density);
            if (speed) desc.speed = static_cast<Engine::f32>(*speed);
            if (blurStrength) desc.blurStrength = static_cast<Engine::f32>(*blurStrength);
            if (priorityNum) desc.priority = static_cast<Engine::int32>(*priorityNum);
            if (attenuationRadius && *attenuationRadius > 0.0)
            {
                desc.useWorldAttenuation = true;
                desc.attenuationRadius = static_cast<Engine::f32>(*attenuationRadius);
                if (worldOrigin) desc.worldOrigin = *worldOrigin;
            }

            const Engine::uint64 handle = Engine::ScreenEffectSystem::PlayOneShot(*scene, desc);
            if (handle == 0)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "play_one_shot requires positive 'duration' and 'intensity'.");

            auto res = BuildScreenEffectsStateJson(*scene);
            res["action"] = BridgeJson::String("play_one_shot");
            res["handle"] = BridgeJson::Uint(handle);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(res)));
        }

        if (action == "set_channel")
        {
            const auto keyOpt = BridgeJson::GetString(params, "channelKey");
            if (!keyOpt || keyOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "set_channel requires non-empty 'channelKey'.");

            const auto intensity = GetFiniteNumber(params, "intensity", invalid);
            const auto blendSpeed = GetFiniteNumber(params, "blendSpeed", invalid);
            if (invalid)
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'intensity' or 'blendSpeed' for set_channel.");

            Engine::ScreenEffectChannelDesc desc{};
            desc.type = effectType;
            desc.customMaterial = customMat;
            desc.targetIntensity = intensity ? static_cast<Engine::f32>(std::max(0.0, *intensity)) : 1.0f;
            if (blendSpeed) desc.blendSpeed = static_cast<Engine::f32>(*blendSpeed);
            if (centerUV) desc.centerUV = *centerUV;
            if (direction) desc.direction = *direction;
            if (color) desc.color = *color;
            if (innerRadius) desc.innerRadius = static_cast<Engine::f32>(*innerRadius);
            if (outerRadius) desc.outerRadius = static_cast<Engine::f32>(*outerRadius);
            if (density) desc.density = static_cast<Engine::f32>(*density);
            if (speed) desc.speed = static_cast<Engine::f32>(*speed);
            if (blurStrength) desc.blurStrength = static_cast<Engine::f32>(*blurStrength);
            if (priorityNum) desc.priority = static_cast<Engine::int32>(*priorityNum);

            Engine::ScreenEffectSystem::SetChannel(*scene, *keyOpt, desc);
            auto res = BuildScreenEffectsStateJson(*scene);
            res["action"] = BridgeJson::String("set_channel");
            res["channelKey"] = BridgeJson::String(*keyOpt);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(res)));
        }

        return BridgeRpcResponse::Fail("INVALID_ACTION",
            "Unsupported viewport.control_screen_effect action: " + *actionOpt +
            " (expected play_one_shot, stop_one_shot, set_channel, clear_channel, clear_all).");
    }
}
