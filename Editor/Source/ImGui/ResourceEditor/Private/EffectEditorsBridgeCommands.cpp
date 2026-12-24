#include "VFXEditorPanel.h"
#include "ParticleEditorPanel.h"

#if BAM_WITH_EDITOR_AUTOMATION
#include "EditorBridgeCommandRegistry.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "PlatformPath.h"
#include "ResourceManager.h"
#include "Unicode.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

namespace Editor
{
    namespace
    {
        BridgeJsonValue MakeEffectNum(double value) { return BridgeJson::Double(value); }

        bool TryGetEffectNum(const BridgeJsonObject& obj, std::string_view key, double& outValue)
        {
            const auto parsed = BridgeJson::GetFiniteDouble(obj, key);
            if (!parsed) return false;
            outValue = *parsed;
            return true;
        }

        bool TryGetEffectInt(const BridgeJsonObject& obj, std::string_view key, int& outValue)
        {
            const auto parsed = BridgeJson::GetInt64(obj, key);
            if (!parsed) return false;
            outValue = static_cast<int>(*parsed);
            return true;
        }

        bool TryGetEffectVec2(const BridgeJsonObject& obj, std::string_view key, Engine::vec2& outVec)
        {
            double v[2] = {};
            if (!BridgeJson::GetFixedDoubleArray(obj, key, v, 2)) return false;
            outVec = Engine::vec2(static_cast<f32>(v[0]), static_cast<f32>(v[1]));
            return true;
        }

        bool TryGetEffectVec4(const BridgeJsonObject& obj, std::string_view key, Engine::vec4& outVec)
        {
            double v[4] = {};
            if (!BridgeJson::GetFixedDoubleArray(obj, key, v, 4)) return false;
            outVec = Engine::vec4(static_cast<f32>(v[0]), static_cast<f32>(v[1]), static_cast<f32>(v[2]), static_cast<f32>(v[3]));
            return true;
        }

        BridgeJsonValue MakeEffectVec2(const Engine::vec2& v) { return BridgeJson::DoubleArray({ v.x, v.y }); }
        BridgeJsonValue MakeEffectVec4(const Engine::vec4& v) { return BridgeJson::DoubleArray({ v.x, v.y, v.z, v.w }); }

        const char* AttachSpaceToString(Engine::EVFXAttachSpace space) noexcept
        {
            return space == Engine::EVFXAttachSpace::Camera ? "Camera" : "World";
        }

        std::optional<Engine::EVFXAttachSpace> ParseAttachSpace(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "world") return Engine::EVFXAttachSpace::World;
            if (lower == "camera" || lower == "camera_space" || lower == "cameraspace") return Engine::EVFXAttachSpace::Camera;
            return std::nullopt;
        }

        const char* ScreenEffectTypeToString(Engine::EScreenEffectType type) noexcept
        {
            switch (type)
            {
            case Engine::EScreenEffectType::SpeedLines: return "SpeedLines";
            case Engine::EScreenEffectType::RadialBlur: return "RadialBlur";
            case Engine::EScreenEffectType::VignetteFlash: return "VignetteFlash";
            case Engine::EScreenEffectType::ColorFlash: return "ColorFlash";
            case Engine::EScreenEffectType::CustomMaterial: return "CustomMaterial";
            default: return "SpeedLines";
            }
        }

        std::optional<Engine::EScreenEffectType> ParseScreenEffectType(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "speedlines" || lower == "speed_lines" || lower == "wind") return Engine::EScreenEffectType::SpeedLines;
            if (lower == "radialblur" || lower == "radial_blur") return Engine::EScreenEffectType::RadialBlur;
            if (lower == "vignetteflash" || lower == "vignette_flash" || lower == "vignette") return Engine::EScreenEffectType::VignetteFlash;
            if (lower == "colorflash" || lower == "color_flash" || lower == "flash") return Engine::EScreenEffectType::ColorFlash;
            if (lower == "custommaterial" || lower == "custom_material" || lower == "material") return Engine::EScreenEffectType::CustomMaterial;
            return std::nullopt;
        }

        Engine::ResourceHandle<Engine::MaterialInterface> ResolveMaterialHandle(const std::string& uriOrPath)
        {
            if (uriOrPath.empty()) return {};
            auto& rm = Engine::ResourceManager::Get();
            const std::wstring key = Engine::Unicode::Utf8ToWide(uriOrPath);
            auto handle = rm.GetResourceHandle<Engine::MaterialInterface>(key);
            if (!handle.IsValid())
                handle = Engine::ResourceHandle<Engine::MaterialInterface>(rm.LoadFile(Engine::PlatformPath::ResolveUri(key).wstring()));
            return handle;
        }

        template <typename TrackT>
        bool ApplyOptionalTrackParams(TrackT& track, const BridgeJsonObject& params, std::string& outError)
        {
            if (const auto spaceStr = BridgeJson::GetString(params, "attachSpace"))
            {
                const auto parsed = ParseAttachSpace(*spaceStr);
                if (!parsed)
                {
                    outError = "Unknown attachSpace: " + *spaceStr + " (expected World or Camera).";
                    return false;
                }
                if constexpr (requires { track.attachSpace; })
                    track.attachSpace = *parsed;
            }
            if (const auto loopOpt = BridgeJson::GetBool(params, "loop"))
            {
                if constexpr (requires { track.loop; })
                    track.loop = *loopOpt;
            }
            if (const auto curveOpt = BridgeJson::GetBool(params, "useIntensityCurve"))
            {
                if constexpr (requires { track.useIntensityCurve; })
                    track.useIntensityCurve = *curveOpt;
            }

            if constexpr (std::is_same_v<std::decay_t<TrackT>, Engine::VFXScreenEffectTrack>)
            {
                if (const auto effTypeStr = BridgeJson::GetString(params, "effectType"))
                {
                    const auto parsed = ParseScreenEffectType(*effTypeStr);
                    if (!parsed)
                    {
                        outError = "Unknown effectType: " + *effTypeStr;
                        return false;
                    }
                    track.effectType = *parsed;
                }
                if (const auto matStr = BridgeJson::GetString(params, "customMaterial"))
                    track.customMaterial = ResolveMaterialHandle(*matStr);

                double num = 0.0;
                if (TryGetEffectNum(params, "fadeIn", num)) track.fadeIn = static_cast<f32>(std::max(0.0, num));
                if (TryGetEffectNum(params, "fadeOut", num)) track.fadeOut = static_cast<f32>(std::max(0.0, num));
                if (TryGetEffectNum(params, "innerRadius", num)) track.innerRadius = static_cast<f32>(std::clamp(num, 0.0, 1.5));
                if (TryGetEffectNum(params, "outerRadius", num)) track.outerRadius = static_cast<f32>(std::clamp(num, 0.05, 2.0));
                if (TryGetEffectNum(params, "density", num)) track.density = static_cast<f32>(std::clamp(num, 4.0, 160.0));
                if (TryGetEffectNum(params, "speed", num)) track.speed = static_cast<f32>(std::clamp(num, 0.0, 60.0));
                if (TryGetEffectNum(params, "blurStrength", num)) track.blurStrength = static_cast<f32>(std::clamp(num, 0.0, 1.0));
                if (TryGetEffectNum(params, "radius", num)) track.radius = static_cast<f32>(std::max(0.0, num));
                int prio = 0;
                if (TryGetEffectInt(params, "priority", prio)) track.priority = prio;

                Engine::vec4 color{};
                if (TryGetEffectVec4(params, "color", color)) track.color = color;
                Engine::vec2 uv{};
                if (TryGetEffectVec2(params, "centerUV", uv)) track.centerUV = uv;
                Engine::vec2 dir{};
                if (TryGetEffectVec2(params, "direction", dir)) track.direction = dir;
            }
            return true;
        }

        const char* VFXTrackTypeToString(ESelectedVFXTrackType type) noexcept
        {
            switch (type)
            {
            case ESelectedVFXTrackType::Sprite: return "Sprite";
            case ESelectedVFXTrackType::Particle: return "Particle";
            case ESelectedVFXTrackType::Light: return "Light";
            case ESelectedVFXTrackType::Mesh: return "Mesh";
            case ESelectedVFXTrackType::Sound: return "Sound";
            case ESelectedVFXTrackType::Trail: return "Trail";
            case ESelectedVFXTrackType::Decal: return "Decal";
            case ESelectedVFXTrackType::CameraShake: return "CameraShake";
            case ESelectedVFXTrackType::ScreenEffect: return "ScreenEffect";
            case ESelectedVFXTrackType::None:
            default: return "None";
            }
        }

        std::optional<ESelectedVFXTrackType> ParseVFXTrackType(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "sprite" || lower == "spriteflipbook") return ESelectedVFXTrackType::Sprite;
            if (lower == "particle" || lower == "particleemitter") return ESelectedVFXTrackType::Particle;
            if (lower == "light" || lower == "lightflash") return ESelectedVFXTrackType::Light;
            if (lower == "mesh" || lower == "mesheffect") return ESelectedVFXTrackType::Mesh;
            if (lower == "sound" || lower == "sfx") return ESelectedVFXTrackType::Sound;
            if (lower == "trail") return ESelectedVFXTrackType::Trail;
            if (lower == "decal") return ESelectedVFXTrackType::Decal;
            if (lower == "camerashake" || lower == "camera_shake" || lower == "shake") return ESelectedVFXTrackType::CameraShake;
            if (lower == "screeneffect" || lower == "screen_effect" || lower == "screenfx" || lower == "screen") return ESelectedVFXTrackType::ScreenEffect;
            return std::nullopt;
        }

        VFXEditorPanel* FindVFXEditorPanel()
        {
            if (!ImGuiManager::IsCreated())
                return nullptr;
            for (auto* panel : ImGuiManager::Get().GetImGuiPanels())
            {
                if (auto* vfx = dynamic_cast<VFXEditorPanel*>(panel))
                    return vfx;
            }
            return nullptr;
        }

        ParticleEditorPanel* FindParticleEditorPanel()
        {
            if (!ImGuiManager::IsCreated())
                return nullptr;
            for (auto* panel : ImGuiManager::Get().GetImGuiPanels())
            {
                if (auto* particle = dynamic_cast<ParticleEditorPanel*>(panel))
                    return particle;
            }
            return nullptr;
        }
    }

    struct VFXBridgeAccess
    {
        static bool IsBusy(const VFXEditorPanel& panel)
        {
            return panel.HasPendingResourceAction() ||
                panel.IsAsyncLoading() ||
                ResourceEditorInterface::IsHistoryGestureActive() ||
                panel.m_Timeline.Drag.has_value() ||
                panel.m_SoundStartEdit.has_value() ||
                panel.m_IsGizmoUsing;
        }

        template <typename Fn>
        static void ForEachTrackList(Engine::CompositeEffect& effect, Fn&& fn)
        {
            fn(ESelectedVFXTrackType::Sprite, effect.GetSpriteTracks());
            fn(ESelectedVFXTrackType::Particle, effect.GetParticleTracks());
            fn(ESelectedVFXTrackType::Light, effect.GetLightTracks());
            fn(ESelectedVFXTrackType::Mesh, effect.GetMeshTracks());
            fn(ESelectedVFXTrackType::Sound, effect.GetSoundTracks());
            fn(ESelectedVFXTrackType::Trail, effect.GetTrailTracks());
            fn(ESelectedVFXTrackType::Decal, effect.GetDecalTracks());
            fn(ESelectedVFXTrackType::CameraShake, effect.GetCameraShakeTracks());
            fn(ESelectedVFXTrackType::ScreenEffect, effect.GetScreenEffectTracks());
        }

        static BridgeJsonObject BuildStateJson(const VFXEditorPanel& panel)
        {
            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["panelId"] = BridgeJson::String("Composite VFX Editor");
            result["isOpen"] = BridgeJson::Bool(panel.IsOpen());
            result["targetResource"] = BridgeJson::String(Engine::Unicode::WideToUtf8(panel.GetTargetResource().wstring()));
            result["isDirty"] = BridgeJson::Bool(panel.HasUnsavedResourceChanges());
            result["canUndo"] = BridgeJson::Bool(panel.CanUndoDocument());
            result["canRedo"] = BridgeJson::Bool(panel.CanRedoDocument());
            result["isAsyncLoading"] = BridgeJson::Bool(panel.IsAsyncLoading());
            result["isPlaying"] = BridgeJson::Bool(panel.m_IsPlaying);
            result["isLooping"] = BridgeJson::Bool(panel.m_IsLooping);
            result["playRate"] = MakeEffectNum(panel.m_PlayRate);
            result["currentTime"] = MakeEffectNum(panel.m_CurrentTime);

            BridgeJsonObject sel;
            sel["type"] = BridgeJson::String(VFXTrackTypeToString(panel.m_SelectedTrack.type));
            sel["index"] = BridgeJson::Int(panel.m_SelectedTrack.index);
            result["selectedTrack"] = BridgeJson::Object(std::move(sel));

            Engine::CompositeEffect* effect = panel.m_EffectHandle.Get();
            result["hasDocument"] = BridgeJson::Bool(effect != nullptr);
            if (!effect)
                return result;

            result["totalDuration"] = MakeEffectNum(effect->GetTotalDuration());
            result["effectLooping"] = BridgeJson::Bool(effect->IsLooping());
            result["trackCount"] = BridgeJson::Uint(effect->GetTotalTrackCount());

            BridgeJsonArray tracksJson;
            ForEachTrackList(*effect, [&](ESelectedVFXTrackType type, const auto& list)
            {
                for (std::size_t i = 0; i < list.size(); ++i)
                {
                    const auto& tr = list[i];
                    BridgeJsonObject item;
                    item["type"] = BridgeJson::String(VFXTrackTypeToString(type));
                    item["index"] = BridgeJson::Uint(i);
                    item["trackName"] = BridgeJson::String(tr.trackName);
                    item["enabled"] = BridgeJson::Bool(tr.enabled);
                    item["isMuted"] = BridgeJson::Bool(tr.isMuted);
                    item["startTime"] = MakeEffectNum(tr.startTime);
                    if constexpr (requires { tr.duration; })
                        item["duration"] = MakeEffectNum(tr.duration);
                    else if constexpr (requires { tr.playDuration; })
                        item["duration"] = MakeEffectNum(tr.playDuration);
                    if constexpr (requires { tr.attachSpace; })
                        item["attachSpace"] = BridgeJson::String(AttachSpaceToString(tr.attachSpace));
                    if constexpr (std::is_same_v<std::decay_t<decltype(tr)>, Engine::VFXScreenEffectTrack>)
                    {
                        item["effectType"] = BridgeJson::String(ScreenEffectTypeToString(tr.effectType));
                        item["peakIntensity"] = MakeEffectNum(tr.peakIntensity);
                        item["fadeIn"] = MakeEffectNum(tr.fadeIn);
                        item["fadeOut"] = MakeEffectNum(tr.fadeOut);
                        item["loop"] = BridgeJson::Bool(tr.loop);
                        item["useIntensityCurve"] = BridgeJson::Bool(tr.useIntensityCurve);
                        item["innerRadius"] = MakeEffectNum(tr.innerRadius);
                        item["outerRadius"] = MakeEffectNum(tr.outerRadius);
                        item["density"] = MakeEffectNum(tr.density);
                        item["speed"] = MakeEffectNum(tr.speed);
                        item["blurStrength"] = MakeEffectNum(tr.blurStrength);
                        item["priority"] = BridgeJson::Int(tr.priority);
                        item["radius"] = MakeEffectNum(tr.radius);
                        item["color"] = MakeEffectVec4(tr.color);
                        item["centerUV"] = MakeEffectVec2(tr.centerUV);
                        item["direction"] = MakeEffectVec2(tr.direction);
                        if (const auto* mat = tr.customMaterial.Get())
                            item["customMaterial"] = BridgeJson::String(Engine::Unicode::WideToUtf8(mat->GetPath()));
                    }
                    tracksJson.push_back(BridgeJson::Object(std::move(item)));
                }
            });
            result["tracks"] = BridgeJson::Array(std::move(tracksJson));
            return result;
        }

        static BridgeRpcResponse HandleTransport(VFXEditorPanel& panel, const BridgeJsonObject& params)
        {
            if (!panel.IsOpen() || !panel.m_EffectHandle.Get())
                return BridgeRpcResponse::Fail("PANEL_NOT_OPEN", "Composite VFX Editor is not open with an active document.");
            if (IsBusy(panel))
                return BridgeRpcResponse::Fail("PANEL_BUSY", "Composite VFX Editor has an active interactive drag or modal.");

            const auto actionOpt = BridgeJson::GetString(params, "action");
            if (!actionOpt)
                return BridgeRpcResponse::Fail("MISSING_FIELD", "vfx.transport requires 'action'.");

            const std::string action = Engine::ToLowerAscii(*actionOpt);
            if (action == "scrub" || action == "seek")
            {
                double t = 0.0;
                if (!TryGetEffectNum(params, "time", t))
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "vfx.transport('scrub') requires numeric 'time'.");
                panel.m_IsPlaying = false;
                panel.ScrubTime(static_cast<f32>(std::max(0.0, t)));
            }
            else if (action == "play")
            {
                panel.m_IsPlaying = true;
            }
            else if (action == "pause")
            {
                panel.m_IsPlaying = false;
            }
            else if (action == "toggle_play")
            {
                panel.ExecuteTimelineAction(EditorUI::TimelineAction::PlayPause);
            }
            else if (action == "restart")
            {
                panel.RestartSimulation();
            }
            else if (action == "step_frame")
            {
                int frames = 1;
                (void)TryGetEffectInt(params, "frames", frames);
                panel.m_IsPlaying = false;
                panel.StepFrame(frames);
            }
            else if (action == "toggle_loop")
            {
                panel.ExecuteTimelineAction(EditorUI::TimelineAction::Loop);
            }
            else if (action == "set_play_rate")
            {
                double rate = 1.0;
                if (!TryGetEffectNum(params, "playRate", rate) || rate <= 0.0)
                    return BridgeRpcResponse::Fail("INVALID_PARAM", "vfx.transport('set_play_rate') requires positive 'playRate'.");
                panel.m_PlayRate = static_cast<f32>(std::clamp(rate, 0.05, 10.0));
            }
            else
            {
                return BridgeRpcResponse::Fail("INVALID_ACTION", "Unsupported vfx.transport action: " + *actionOpt);
            }

            return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
        }

        static BridgeRpcResponse HandleEditTrack(VFXEditorPanel& panel, const BridgeJsonObject& params)
        {
            auto* effect = panel.m_EffectHandle.Get();
            if (!panel.IsOpen() || !effect)
                return BridgeRpcResponse::Fail("PANEL_NOT_OPEN", "Composite VFX Editor is not open with an active document.");
            if (IsBusy(panel))
                return BridgeRpcResponse::Fail("PANEL_BUSY", "Composite VFX Editor has an active interactive drag or modal.");

            if (panel.m_InspectorEdit)
                panel.CommitInspectorEdit();

            const auto actionOpt = BridgeJson::GetString(params, "action");
            if (!actionOpt)
                return BridgeRpcResponse::Fail("MISSING_FIELD", "vfx.edit_track requires 'action' (add, modify, select, delete, set_duration).");

            const std::string action = Engine::ToLowerAscii(*actionOpt);
            const auto handle = panel.m_EffectHandle;

            if (action == "set_duration")
            {
                double newDuration = 0.0;
                if (!TryGetEffectNum(params, "totalDuration", newDuration) || newDuration < 0.05)
                    return BridgeRpcResponse::Fail("INVALID_PARAM", "set_duration requires 'totalDuration' >= 0.05.");

                EditorUI::TimelineEdit edit{};
                edit.Mode = EditorUI::TimelineDragMode::Duration;
                edit.End = static_cast<float>(newDuration);
                panel.ApplyTimelineEdit(edit);
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "add")
            {
                const auto typeStr = BridgeJson::GetString(params, "trackType");
                if (!typeStr)
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "vfx.edit_track('add') requires 'trackType'.");
                const auto trackTypeOpt = ParseVFXTrackType(*typeStr);
                if (!trackTypeOpt)
                    return BridgeRpcResponse::Fail("INVALID_PARAM", "Unknown VFX trackType: " + *typeStr);

                const ESelectedVFXTrackType trackType = *trackTypeOpt;
                const auto customName = BridgeJson::GetString(params, "trackName");
                double startTime = 0.0;
                const bool hasStart = TryGetEffectNum(params, "startTime", startTime);
                double duration = 1.0;
                const bool hasDuration = TryGetEffectNum(params, "duration", duration);

                std::string patchError;
                auto pushAddCommand = [&](auto newTrack) -> bool
                {
                    if (customName && !customName->empty())
                        newTrack.trackName = *customName;
                    if (hasStart)
                        newTrack.startTime = static_cast<f32>(std::max(0.0, startTime));
                    if (hasDuration)
                    {
                        if constexpr (requires { newTrack.duration; })
                            newTrack.duration = static_cast<f32>(std::max(0.05, duration));
                        else if constexpr (requires { newTrack.playDuration; })
                            newTrack.playDuration = static_cast<f32>(std::max(0.0, duration));
                    }
                    double peakVal = 0.0;
                    if (TryGetEffectNum(params, "peakIntensity", peakVal))
                    {
                        if constexpr (requires { newTrack.peakIntensity; })
                            newTrack.peakIntensity = static_cast<f32>(std::max(0.0, peakVal));
                    }
                    if (!ApplyOptionalTrackParams(newTrack, params, patchError))
                        return false;

                    using TrackT = decltype(newTrack);
                    auto apply = [&panel, handle, trackType, added = std::move(newTrack)](bool undo) -> bool
                    {
                        auto* target = handle.Get();
                        if (!target) return false;
                        bool changed = false;
                        ForEachTrackList(*target, [&](ESelectedVFXTrackType candidateType, auto& list)
                        {
                            if constexpr (std::is_same_v<std::decay_t<decltype(list)>, std::vector<TrackT>>)
                            {
                                if (candidateType == trackType)
                                {
                                    if (undo)
                                    {
                                        if (list.empty()) return;
                                        list.pop_back();
                                        panel.m_SelectedTrack.Clear();
                                    }
                                    else
                                    {
                                        list.push_back(added);
                                        panel.m_SelectedTrack = { trackType, static_cast<int>(list.size() - 1) };
                                    }
                                    changed = true;
                                }
                            }
                        });
                        if (changed)
                        {
                            panel.m_Timeline.Drag.reset();
                            panel.InvalidateTimelinePreview();
                        }
                        return changed;
                    };

                    panel.m_TimelineHistory.Execute(std::make_unique<CallbackEditorCommand>(
                        "MCP Add VFX Track",
                        [apply] { return apply(false); },
                        [apply] { return apply(true); }));
                    return true;
                };

                bool addedOk = true;
                switch (trackType)
                {
                case ESelectedVFXTrackType::Sprite:
                {
                    Engine::VFXSpriteTrack t;
                    t.trackName = "Sprite_" + std::to_string(effect->GetSpriteTracks().size() + 1);
                    addedOk = pushAddCommand(std::move(t));
                    break;
                }
                case ESelectedVFXTrackType::Particle:
                {
                    Engine::VFXParticleTrack t;
                    t.trackName = "Particle_" + std::to_string(effect->GetParticleTracks().size() + 1);
                    addedOk = pushAddCommand(std::move(t));
                    break;
                }
                case ESelectedVFXTrackType::Light:
                {
                    Engine::VFXLightTrack t;
                    t.trackName = "Light_" + std::to_string(effect->GetLightTracks().size() + 1);
                    addedOk = pushAddCommand(std::move(t));
                    break;
                }
                case ESelectedVFXTrackType::Mesh:
                {
                    Engine::VFXMeshTrack t;
                    t.trackName = "Mesh_" + std::to_string(effect->GetMeshTracks().size() + 1);
                    auto additiveMat = Engine::ResourceManager::Get().GetResourceHandle<Engine::MaterialInterface>(
                        L"Engine://Material/ParticleMaterial_Additive.bammat.json");
                    if (additiveMat.IsValid())
                        t.materialHandle = additiveMat;
                    addedOk = pushAddCommand(std::move(t));
                    break;
                }
                case ESelectedVFXTrackType::Sound:
                {
                    Engine::VFXSoundTrack t;
                    t.trackName = "Sound_" + std::to_string(effect->GetSoundTracks().size() + 1);
                    addedOk = pushAddCommand(std::move(t));
                    break;
                }
                case ESelectedVFXTrackType::Trail:
                {
                    Engine::VFXTrailTrack t;
                    t.trackName = "Trail_" + std::to_string(effect->GetTrailTracks().size() + 1);
                    addedOk = pushAddCommand(std::move(t));
                    break;
                }
                case ESelectedVFXTrackType::Decal:
                {
                    Engine::VFXDecalTrack t;
                    t.trackName = "Decal_" + std::to_string(effect->GetDecalTracks().size() + 1);
                    addedOk = pushAddCommand(std::move(t));
                    break;
                }
                case ESelectedVFXTrackType::CameraShake:
                {
                    Engine::VFXCameraShakeTrack t;
                    t.trackName = "Shake_" + std::to_string(effect->GetCameraShakeTracks().size() + 1);
                    addedOk = pushAddCommand(std::move(t));
                    break;
                }
                case ESelectedVFXTrackType::ScreenEffect:
                {
                    Engine::VFXScreenEffectTrack t;
                    t.trackName = "ScreenFX_" + std::to_string(effect->GetScreenEffectTracks().size() + 1);
                    addedOk = pushAddCommand(std::move(t));
                    break;
                }
                default:
                    break;
                }

                if (!addedOk)
                    return BridgeRpcResponse::Fail("INVALID_PARAM", patchError);

                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            SelectedVFXTrack targetSel = panel.m_SelectedTrack;
            if (const auto typeStr = BridgeJson::GetString(params, "trackType"))
            {
                const auto parsed = ParseVFXTrackType(*typeStr);
                if (!parsed)
                    return BridgeRpcResponse::Fail("INVALID_PARAM", "Unknown VFX trackType: " + *typeStr);
                targetSel.type = *parsed;
            }
            int explicitIdx = -1;
            if (TryGetEffectInt(params, "index", explicitIdx))
                targetSel.index = explicitIdx;

            if (!targetSel.IsValid())
                return BridgeRpcResponse::Fail("INVALID_SELECTION", "Specify 'trackType' and 'index', or select a track first.");

            bool exists = false;
            ForEachTrackList(*effect, [&](ESelectedVFXTrackType candidateType, const auto& list)
            {
                if (candidateType == targetSel.type && targetSel.index >= 0 && static_cast<std::size_t>(targetSel.index) < list.size())
                    exists = true;
            });
            if (!exists)
                return BridgeRpcResponse::Fail("OUT_OF_RANGE", "Requested VFX track index is out of range.");

            if (action == "select")
            {
                panel.SelectTrack(targetSel);
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "delete")
            {
                panel.SelectTrack(targetSel);
                panel.DeleteSelectedTrack();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "modify")
            {
                const auto newName = BridgeJson::GetString(params, "trackName");
                const auto newEnabled = BridgeJson::GetBool(params, "enabled");
                const auto newMuted = BridgeJson::GetBool(params, "isMuted");
                double newStart = 0.0;
                const bool hasStart = TryGetEffectNum(params, "startTime", newStart);
                double newDuration = 0.0;
                const bool hasDuration = TryGetEffectNum(params, "duration", newDuration);
                double newPeakIntensity = 0.0;
                const bool hasPeakIntensity = TryGetEffectNum(params, "peakIntensity", newPeakIntensity);

                const float oldTotalDuration = effect->GetTotalDuration();
                bool scheduled = false;
                std::string patchError;

                ForEachTrackList(*effect, [&](ESelectedVFXTrackType candidateType, auto& list)
                {
                    if (candidateType != targetSel.type)
                        return;

                    const std::size_t idx = static_cast<std::size_t>(targetSel.index);
                    using TrackT = std::decay_t<decltype(list[idx])>;
                    const TrackT beforeTrack = list[idx];
                    TrackT afterTrack = beforeTrack;

                    if (newName && !newName->empty())
                        afterTrack.trackName = *newName;
                    if (newEnabled)
                        afterTrack.enabled = *newEnabled;
                    if (newMuted)
                        afterTrack.isMuted = *newMuted;
                    if (hasStart)
                        afterTrack.startTime = static_cast<f32>(std::max(0.0, newStart));
                    if (hasDuration)
                    {
                        if constexpr (requires { afterTrack.duration; })
                            afterTrack.duration = static_cast<f32>(std::max(0.05, newDuration));
                        else if constexpr (requires { afterTrack.playDuration; })
                            afterTrack.playDuration = static_cast<f32>(std::max(0.0, newDuration));
                    }
                    if (hasPeakIntensity)
                    {
                        if constexpr (requires { afterTrack.peakIntensity; })
                            afterTrack.peakIntensity = static_cast<f32>(std::max(0.0, newPeakIntensity));
                    }
                    if (!ApplyOptionalTrackParams(afterTrack, params, patchError))
                        return;

                    float afterTotal = oldTotalDuration;
                    if constexpr (requires { afterTrack.duration; })
                        afterTotal = std::max(afterTotal, afterTrack.startTime + afterTrack.duration);

                    auto applyState = [&panel, handle, targetSel, idx](const TrackT& state, float totalDur) -> bool
                    {
                        auto* target = handle.Get();
                        if (!target) return false;
                        bool applied = false;
                        ForEachTrackList(*target, [&](ESelectedVFXTrackType t, auto& tracks)
                        {
                            if constexpr (std::is_same_v<std::decay_t<decltype(tracks)>, std::vector<TrackT>>)
                            {
                                if (t == targetSel.type && idx < tracks.size())
                                {
                                    tracks[idx] = state;
                                    applied = true;
                                }
                            }
                        });
                        if (applied)
                        {
                            target->SetTotalDuration(totalDur);
                            panel.m_SelectedTrack = targetSel;
                            panel.InvalidateTimelinePreview();
                        }
                        return applied;
                    };

                    panel.m_TimelineHistory.Execute(std::make_unique<CallbackEditorCommand>(
                        "MCP Modify VFX Track",
                        [applyState, afterTrack, afterTotal] { return applyState(afterTrack, afterTotal); },
                        [applyState, beforeTrack, oldTotalDuration] { return applyState(beforeTrack, oldTotalDuration); }));
                    scheduled = true;
                });

                if (!patchError.empty())
                    return BridgeRpcResponse::Fail("INVALID_PARAM", patchError);
                if (!scheduled)
                    return BridgeRpcResponse::Fail("EDIT_FAILED", "Could not apply VFX track edit.");
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            return BridgeRpcResponse::Fail("INVALID_ACTION", "Unsupported vfx.edit_track action: " + *actionOpt);
        }
    };

    struct ParticleBridgeAccess
    {
        static bool IsBusy(const ParticleEditorPanel& panel)
        {
            return panel.HasPendingResourceAction() ||
                ResourceEditorInterface::IsHistoryGestureActive() ||
                panel.m_Timeline.Drag.has_value() ||
                panel.m_SplineDragging;
        }

        static BridgeJsonObject BuildStateJson(const ParticleEditorPanel& panel)
        {
            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["panelId"] = BridgeJson::String("Particle Editor");
            result["isOpen"] = BridgeJson::Bool(panel.IsOpen());
            result["targetResource"] = BridgeJson::String(Engine::Unicode::WideToUtf8(panel.GetTargetResource().wstring()));
            result["isDirty"] = BridgeJson::Bool(panel.HasUnsavedResourceChanges());
            result["canUndo"] = BridgeJson::Bool(panel.CanUndoDocument());
            result["canRedo"] = BridgeJson::Bool(panel.CanRedoDocument());
            result["isPlaying"] = BridgeJson::Bool(panel.m_IsPlaying);
            result["isLooping"] = BridgeJson::Bool(panel.m_IsLooping);
            result["playRate"] = MakeEffectNum(panel.m_PlayRate);
            result["simulatedTime"] = MakeEffectNum(panel.m_SimulatedTime);
            result["selectedEmitterIndex"] = BridgeJson::Int(panel.m_SelectedEmitterIndex);

            const Engine::ParticleEffect* effect = panel.m_EffectHandle.Get();
            result["hasDocument"] = BridgeJson::Bool(effect != nullptr);
            if (!effect)
                return result;

            result["playbackDuration"] = MakeEffectNum(effect->GetPlaybackDuration());
            result["emitterCount"] = BridgeJson::Int(effect->GetEmitterCount());

            BridgeJsonArray emittersJson;
            const auto& emitters = effect->GetEmitters();
            emittersJson.reserve(emitters.size());
            for (std::size_t i = 0; i < emitters.size(); ++i)
            {
                const auto& em = emitters[i];
                BridgeJsonObject item;
                item["index"] = BridgeJson::Uint(i);
                item["name"] = BridgeJson::String(em.name);
                item["enabled"] = BridgeJson::Bool(em.enabled);
                item["gpuSimulation"] = BridgeJson::Bool(em.gpuSimulation);
                item["maxParticles"] = BridgeJson::Uint(em.maxParticles);
                item["emissionRate"] = MakeEffectNum(em.emissionRate);
                item["burstCount"] = BridgeJson::Uint(em.burstCount);
                item["burstInterval"] = MakeEffectNum(em.burstInterval);
                item["emissionStartTime"] = MakeEffectNum(em.emissionStartTime);
                item["emissionDuration"] = MakeEffectNum(em.emissionDuration);
                item["lifetimeMin"] = MakeEffectNum(em.lifetimeMin);
                item["lifetimeMax"] = MakeEffectNum(em.lifetimeMax);
                item["speedMin"] = MakeEffectNum(em.speedMin);
                item["speedMax"] = MakeEffectNum(em.speedMax);
                item["spreadAngleDegrees"] = MakeEffectNum(em.spreadAngleDegrees);
                emittersJson.push_back(BridgeJson::Object(std::move(item)));
            }
            result["emitters"] = BridgeJson::Array(std::move(emittersJson));
            return result;
        }

        static BridgeRpcResponse HandleTransport(ParticleEditorPanel& panel, const BridgeJsonObject& params)
        {
            if (!panel.IsOpen() || !panel.m_EffectHandle.Get())
                return BridgeRpcResponse::Fail("PANEL_NOT_OPEN", "Particle Editor is not open with an active document.");
            if (IsBusy(panel))
                return BridgeRpcResponse::Fail("PANEL_BUSY", "Particle Editor has an active interactive drag or modal.");

            const auto actionOpt = BridgeJson::GetString(params, "action");
            if (!actionOpt)
                return BridgeRpcResponse::Fail("MISSING_FIELD", "particle.transport requires 'action'.");

            const std::string action = Engine::ToLowerAscii(*actionOpt);
            if (action == "scrub" || action == "seek")
            {
                double t = 0.0;
                if (!TryGetEffectNum(params, "time", t))
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "particle.transport('scrub') requires numeric 'time'.");
                panel.m_IsPlaying = false;
                panel.ScrubTime(static_cast<f32>(std::max(0.0, t)));
            }
            else if (action == "play")
            {
                panel.m_IsPlaying = true;
            }
            else if (action == "pause")
            {
                panel.m_IsPlaying = false;
            }
            else if (action == "toggle_play")
            {
                panel.ExecuteTimelineAction(EditorUI::TimelineAction::PlayPause);
            }
            else if (action == "restart")
            {
                panel.RestartSimulation();
            }
            else if (action == "toggle_loop")
            {
                panel.ExecuteTimelineAction(EditorUI::TimelineAction::Loop);
            }
            else if (action == "set_play_rate")
            {
                double rate = 1.0;
                if (!TryGetEffectNum(params, "playRate", rate) || rate <= 0.0)
                    return BridgeRpcResponse::Fail("INVALID_PARAM", "particle.transport('set_play_rate') requires positive 'playRate'.");
                panel.m_PlayRate = static_cast<f32>(std::clamp(rate, 0.05, 10.0));
            }
            else
            {
                return BridgeRpcResponse::Fail("INVALID_ACTION", "Unsupported particle.transport action: " + *actionOpt);
            }

            return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
        }

        static void ApplyEmitterPatch(Engine::ParticleEmitterData& em, const BridgeJsonObject& params)
        {
            if (const auto name = BridgeJson::GetString(params, "name"); name && !name->empty())
                em.name = *name;
            if (const auto enabled = BridgeJson::GetBool(params, "enabled"))
                em.enabled = *enabled;
            if (const auto gpu = BridgeJson::GetBool(params, "gpuSimulation"))
                em.gpuSimulation = *gpu;

            double v = 0.0;
            if (TryGetEffectNum(params, "maxParticles", v))
                em.maxParticles = static_cast<Engine::uint32>(std::clamp(v, 10.0, 200000.0));
            if (TryGetEffectNum(params, "emissionRate", v))
                em.emissionRate = static_cast<f32>(std::clamp(v, 0.0, 20000.0));
            if (TryGetEffectNum(params, "burstCount", v))
                em.burstCount = static_cast<Engine::uint32>(std::clamp(v, 0.0, 5000.0));
            if (TryGetEffectNum(params, "burstInterval", v))
                em.burstInterval = static_cast<f32>(std::max(0.05, v));
            if (TryGetEffectNum(params, "emissionStartTime", v))
                em.emissionStartTime = static_cast<f32>(std::max(0.0, v));
            if (TryGetEffectNum(params, "emissionDuration", v))
                em.emissionDuration = static_cast<f32>(std::max(0.0, v));
            if (TryGetEffectNum(params, "lifetimeMin", v))
                em.lifetimeMin = static_cast<f32>(std::max(0.01, v));
            if (TryGetEffectNum(params, "lifetimeMax", v))
                em.lifetimeMax = static_cast<f32>(std::max(static_cast<double>(em.lifetimeMin), v));
            if (TryGetEffectNum(params, "speedMin", v))
                em.speedMin = static_cast<f32>(std::max(0.0, v));
            if (TryGetEffectNum(params, "speedMax", v))
                em.speedMax = static_cast<f32>(std::max(static_cast<double>(em.speedMin), v));
            if (TryGetEffectNum(params, "spreadAngleDegrees", v))
                em.spreadAngleDegrees = static_cast<f32>(std::clamp(v, 0.0, 180.0));
        }

        static BridgeRpcResponse HandleEditEmitter(ParticleEditorPanel& panel, const BridgeJsonObject& params)
        {
            auto* effect = panel.m_EffectHandle.Get();
            if (!panel.IsOpen() || !effect)
                return BridgeRpcResponse::Fail("PANEL_NOT_OPEN", "Particle Editor is not open with an active document.");
            if (IsBusy(panel))
                return BridgeRpcResponse::Fail("PANEL_BUSY", "Particle Editor has an active interactive drag or modal.");

            if (panel.m_HasPreEditSnapshot)
                panel.PushSnapshot("Flush Pending Edit");

            const auto actionOpt = BridgeJson::GetString(params, "action");
            if (!actionOpt)
                return BridgeRpcResponse::Fail("MISSING_FIELD", "particle.edit_emitter requires 'action' (add, modify, select, delete).");

            const std::string action = Engine::ToLowerAscii(*actionOpt);
            if (action == "add")
            {
                panel.m_PreEditSnapshot = panel.CaptureSnapshot();
                panel.m_HasPreEditSnapshot = true;

                Engine::ParticleEmitterData added;
                added.name = "Emitter_" + std::to_string(effect->GetEmitterCount() + 1);
                ApplyEmitterPatch(added, params);
                effect->AddEmitter(added);
                effect->IncreaseVersion();
                panel.m_SelectedEmitterIndex = effect->GetEmitterCount() - 1;
                panel.PushSnapshot("MCP Add Particle Emitter");
                panel.SetupPreview();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            int idx = panel.m_SelectedEmitterIndex;
            (void)TryGetEffectInt(params, "index", idx);
            if (idx < 0 || idx >= effect->GetEmitterCount())
                return BridgeRpcResponse::Fail("OUT_OF_RANGE", "Emitter index is out of range.");

            if (action == "select")
            {
                panel.m_SelectedEmitterIndex = idx;
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "delete")
            {
                panel.m_SelectedEmitterIndex = idx;
                panel.DeleteSelectedEmitter();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "modify")
            {
                panel.m_PreEditSnapshot = panel.CaptureSnapshot();
                panel.m_HasPreEditSnapshot = true;

                auto* emitter = effect->GetEmitter(idx);
                if (!emitter)
                {
                    panel.m_HasPreEditSnapshot = false;
                    return BridgeRpcResponse::Fail("OUT_OF_RANGE", "Emitter index is invalid.");
                }

                ApplyEmitterPatch(*emitter, params);
                effect->IncreaseVersion();
                panel.m_SelectedEmitterIndex = idx;
                panel.PushSnapshot("MCP Modify Particle Emitter");
                panel.SetupPreview();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            return BridgeRpcResponse::Fail("INVALID_ACTION", "Unsupported particle.edit_emitter action: " + *actionOpt);
        }
    };

    namespace
    {
        EditorBridgeCommandDescriptor MakeCorePanelCommand(
            const char* method,
            const wchar_t* targetPanelId,
            const char* summary,
            const char* schemaJson,
            bool readOnly,
            bool supportsUndo,
            EditorBridgeCommandHandler handler)
        {
            EditorBridgeCommandDescriptor desc;
            desc.Method = method;
            desc.Summary = summary;
            desc.InputSchemaJson = schemaJson;
            desc.TargetPanelId = targetPanelId;
            desc.Origin = EBridgeCommandOrigin::Core;
            desc.ReadOnly = readOnly;
            desc.SupportsUndo = supportsUndo;
            desc.Handler = std::move(handler);
            return desc;
        }

        const ScopedEditorBridgeCommandRegistrar s_VfxGetStateCmd(MakeCorePanelCommand(
            "vfx.get_state",
            L"Composite VFX Editor",
            "Inspect live Composite VFX Editor state, playback cursor, dirty/undo flags, and all multi-type effect tracks.",
            R"({"type":"object"})",
            true,
            false,
            [](const EditorBridgeCommandContext&, const BridgeJsonObject&) -> BridgeRpcResponse
            {
                auto* panel = FindVFXEditorPanel();
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Composite VFX Editor panel is not registered.");
                return BridgeRpcResponse::Ok(BridgeJson::Object(VFXBridgeAccess::BuildStateJson(*panel)));
            }));

        const ScopedEditorBridgeCommandRegistrar s_VfxTransportCmd(MakeCorePanelCommand(
            "vfx.transport",
            L"Composite VFX Editor",
            "Control Composite VFX Editor non-PIE preview playback (scrub, play, pause, toggle_play, restart, step_frame, toggle_loop, set_play_rate).",
            R"({"type":"object","required":["action"],"properties":{"action":{"type":"string","enum":["scrub","play","pause","toggle_play","restart","step_frame","toggle_loop","set_play_rate"]},"time":{"type":"number","minimum":0},"frames":{"type":"integer"},"playRate":{"type":"number","exclusiveMinimum":0}}})",
            false,
            false,
            [](const EditorBridgeCommandContext&, const BridgeJsonObject& params) -> BridgeRpcResponse
            {
                auto* panel = FindVFXEditorPanel();
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Composite VFX Editor panel is not registered.");
                return VFXBridgeAccess::HandleTransport(*panel, params);
            }));

        const ScopedEditorBridgeCommandRegistrar s_VfxEditTrackCmd(MakeCorePanelCommand(
            "vfx.edit_track",
            L"Composite VFX Editor",
            "Add, modify, select, delete, or resize tracks in the live Composite VFX Editor with CommandHistory Undo/Redo and preview invalidation.",
            R"({"type":"object","required":["action"],"properties":{"action":{"type":"string","enum":["add","modify","select","delete","set_duration"]},"trackType":{"type":"string","enum":["Sprite","Particle","Light","Mesh","Sound","Trail","Decal","CameraShake","ScreenEffect"]},"index":{"type":"integer","minimum":0},"trackName":{"type":"string"},"enabled":{"type":"boolean"},"isMuted":{"type":"boolean"},"startTime":{"type":"number","minimum":0},"duration":{"type":"number","minimum":0.05},"peakIntensity":{"type":"number","minimum":0},"totalDuration":{"type":"number","minimum":0.05},"attachSpace":{"type":"string","enum":["World","Camera"]},"effectType":{"type":"string","enum":["SpeedLines","RadialBlur","VignetteFlash","ColorFlash","CustomMaterial"]},"customMaterial":{"type":"string"},"loop":{"type":"boolean"},"useIntensityCurve":{"type":"boolean"},"fadeIn":{"type":"number","minimum":0},"fadeOut":{"type":"number","minimum":0},"innerRadius":{"type":"number","minimum":0,"maximum":1.5},"outerRadius":{"type":"number","minimum":0.05,"maximum":2},"density":{"type":"number","minimum":4,"maximum":160},"speed":{"type":"number","minimum":0,"maximum":60},"blurStrength":{"type":"number","minimum":0,"maximum":1},"priority":{"type":"integer"},"radius":{"type":"number","minimum":0},"color":{"type":"array","items":{"type":"number"},"minItems":4,"maxItems":4},"centerUV":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"direction":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2}}})",
            false,
            true,
            [](const EditorBridgeCommandContext&, const BridgeJsonObject& params) -> BridgeRpcResponse
            {
                auto* panel = FindVFXEditorPanel();
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Composite VFX Editor panel is not registered.");
                return VFXBridgeAccess::HandleEditTrack(*panel, params);
            }));

        const ScopedEditorBridgeCommandRegistrar s_ParticleGetStateCmd(MakeCorePanelCommand(
            "particle.get_state",
            L"Particle Editor",
            "Inspect live Particle Editor state, simulated preview time, dirty/undo flags, and emitter module parameters.",
            R"({"type":"object"})",
            true,
            false,
            [](const EditorBridgeCommandContext&, const BridgeJsonObject&) -> BridgeRpcResponse
            {
                auto* panel = FindParticleEditorPanel();
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Particle Editor panel is not registered.");
                return BridgeRpcResponse::Ok(BridgeJson::Object(ParticleBridgeAccess::BuildStateJson(*panel)));
            }));

        const ScopedEditorBridgeCommandRegistrar s_ParticleTransportCmd(MakeCorePanelCommand(
            "particle.transport",
            L"Particle Editor",
            "Control Particle Editor non-PIE 3D preview simulation (scrub, play, pause, toggle_play, restart, toggle_loop, set_play_rate).",
            R"({"type":"object","required":["action"],"properties":{"action":{"type":"string","enum":["scrub","play","pause","toggle_play","restart","toggle_loop","set_play_rate"]},"time":{"type":"number","minimum":0},"playRate":{"type":"number","exclusiveMinimum":0}}})",
            false,
            false,
            [](const EditorBridgeCommandContext&, const BridgeJsonObject& params) -> BridgeRpcResponse
            {
                auto* panel = FindParticleEditorPanel();
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Particle Editor panel is not registered.");
                return ParticleBridgeAccess::HandleTransport(*panel, params);
            }));

        const ScopedEditorBridgeCommandRegistrar s_ParticleEditEmitterCmd(MakeCorePanelCommand(
            "particle.edit_emitter",
            L"Particle Editor",
            "Add, modify, select, or delete emitters in the live Particle Editor with snapshot Undo/Redo and immediate 3D preview rebuild.",
            R"({"type":"object","required":["action"],"properties":{"action":{"type":"string","enum":["add","modify","select","delete"]},"index":{"type":"integer","minimum":0},"name":{"type":"string"},"enabled":{"type":"boolean"},"gpuSimulation":{"type":"boolean"},"maxParticles":{"type":"integer","minimum":10,"maximum":200000},"emissionRate":{"type":"number","minimum":0},"burstCount":{"type":"integer","minimum":0},"burstInterval":{"type":"number","minimum":0.05},"emissionStartTime":{"type":"number","minimum":0},"emissionDuration":{"type":"number","minimum":0},"lifetimeMin":{"type":"number","minimum":0.01},"lifetimeMax":{"type":"number","minimum":0.01},"speedMin":{"type":"number","minimum":0},"speedMax":{"type":"number","minimum":0},"spreadAngleDegrees":{"type":"number","minimum":0,"maximum":180}}})",
            false,
            true,
            [](const EditorBridgeCommandContext&, const BridgeJsonObject& params) -> BridgeRpcResponse
            {
                auto* panel = FindParticleEditorPanel();
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Particle Editor panel is not registered.");
                return ParticleBridgeAccess::HandleEditEmitter(*panel, params);
            }));
    }
}
#endif
