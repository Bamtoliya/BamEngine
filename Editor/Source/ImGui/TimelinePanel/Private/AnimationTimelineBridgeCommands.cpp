#include "AnimationTimelineInternal.h"

#if BAM_WITH_EDITOR_AUTOMATION
#include "EditorBridgeCommandRegistry.h"

namespace Editor
{
    namespace
    {
        BridgeJsonValue MakeNum(double value)
        {
            BridgeJsonValue out;
            out.data = std::isfinite(value) ? value : 0.0;
            return out;
        }

        bool TryGetNum(const BridgeJsonObject& obj, std::string_view key, double& outValue)
        {
            const BridgeJsonValue* val = BridgeJson::Find(obj, key);
            if (!val) return false;
            if (const auto* d = val->get_if<double>())
            {
                if (!std::isfinite(*d)) return false;
                outValue = *d;
                return true;
            }
            if (const auto* i = val->get_if<std::int64_t>())
            {
                outValue = static_cast<double>(*i);
                return true;
            }
            if (const auto* u = val->get_if<std::uint64_t>())
            {
                outValue = static_cast<double>(*u);
                return true;
            }
            return false;
        }

        bool TryGetInt(const BridgeJsonObject& obj, std::string_view key, int& outValue)
        {
            const BridgeJsonValue* val = BridgeJson::Find(obj, key);
            if (!val) return false;
            if (const auto* i = val->get_if<std::int64_t>())
            {
                outValue = static_cast<int>(*i);
                return true;
            }
            if (const auto* u = val->get_if<std::uint64_t>())
            {
                outValue = static_cast<int>(*u);
                return true;
            }
            if (const auto* d = val->get_if<double>())
            {
                if (!std::isfinite(*d)) return false;
                outValue = static_cast<int>(*d);
                return true;
            }
            return false;
        }

        BridgeJsonValue Vec3Json(const Engine::vec3& v)
        {
            BridgeJsonArray arr;
            arr.reserve(3);
            arr.push_back(MakeNum(v.x));
            arr.push_back(MakeNum(v.y));
            arr.push_back(MakeNum(v.z));
            return BridgeJson::Array(std::move(arr));
        }

        BridgeJsonValue QuatJson(const Engine::quat& q)
        {
            BridgeJsonArray arr;
            arr.reserve(4);
            arr.push_back(MakeNum(q.x));
            arr.push_back(MakeNum(q.y));
            arr.push_back(MakeNum(q.z));
            arr.push_back(MakeNum(q.w));
            return BridgeJson::Array(std::move(arr));
        }

        const char* WarpModeToString(Engine::ETimelineWarpMode mode) noexcept
        {
            switch (mode)
            {
            case Engine::ETimelineWarpMode::Sections: return "Sections";
            case Engine::ETimelineWarpMode::CustomCurve: return "CustomCurve";
            case Engine::ETimelineWarpMode::None:
            default: return "None";
            }
        }

        std::optional<Engine::ETimelineWarpMode> ParseWarpMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "none") return Engine::ETimelineWarpMode::None;
            if (lower == "sections") return Engine::ETimelineWarpMode::Sections;
            if (lower == "customcurve" || lower == "custom_curve") return Engine::ETimelineWarpMode::CustomCurve;
            return std::nullopt;
        }

        const char* EndPolicyToString(Engine::ETimelineEndPolicy policy) noexcept
        {
            switch (policy)
            {
            case Engine::ETimelineEndPolicy::ClipLength: return "ClipLength";
            case Engine::ETimelineEndPolicy::LastTrackEnd: return "LastTrackEnd";
            case Engine::ETimelineEndPolicy::Fixed:
            default: return "Fixed";
            }
        }

        const char* CurveTargetToString(Engine::ETimelineCurveTarget target) noexcept
        {
            switch (target)
            {
            case Engine::ETimelineCurveTarget::PlaybackRate: return "PlaybackRate";
            case Engine::ETimelineCurveTarget::AnimatorLayerWeight: return "AnimatorLayerWeight";
            case Engine::ETimelineCurveTarget::MorphTargetWeight: return "MorphTargetWeight";
            case Engine::ETimelineCurveTarget::CameraFOVOffset: return "CameraFOVOffset";
            case Engine::ETimelineCurveTarget::CameraShakeScale: return "CameraShakeScale";
            case Engine::ETimelineCurveTarget::MaterialScalar: return "MaterialScalar";
            default: return "PlaybackRate";
            }
        }

        std::optional<Engine::ETimelineCurveTarget> ParseCurveTarget(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "playbackrate" || lower == "playback_rate") return Engine::ETimelineCurveTarget::PlaybackRate;
            if (lower == "animatorlayerweight" || lower == "animator_layer_weight") return Engine::ETimelineCurveTarget::AnimatorLayerWeight;
            if (lower == "morphtargetweight" || lower == "morph_target_weight") return Engine::ETimelineCurveTarget::MorphTargetWeight;
            if (lower == "camerafovoffset" || lower == "camera_fov_offset") return Engine::ETimelineCurveTarget::CameraFOVOffset;
            if (lower == "camerashakescale" || lower == "camera_shake_scale") return Engine::ETimelineCurveTarget::CameraShakeScale;
            if (lower == "materialscalar" || lower == "material_scalar") return Engine::ETimelineCurveTarget::MaterialScalar;
            return std::nullopt;
        }

        const char* InterpModeToString(Engine::ECurveInterpMode mode) noexcept
        {
            switch (mode)
            {
            case Engine::ECurveInterpMode::Constant: return "Constant";
            case Engine::ECurveInterpMode::Linear: return "Linear";
            case Engine::ECurveInterpMode::CubicBezier:
            default: return "CubicBezier";
            }
        }

        std::optional<Engine::ECurveInterpMode> ParseInterpMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "constant") return Engine::ECurveInterpMode::Constant;
            if (lower == "linear") return Engine::ECurveInterpMode::Linear;
            if (lower == "cubicbezier" || lower == "cubic_bezier" || lower == "cubic") return Engine::ECurveInterpMode::CubicBezier;
            return std::nullopt;
        }

        const char* TangentModeToString(Engine::ETangentMode mode) noexcept
        {
            switch (mode)
            {
            case Engine::ETangentMode::AutoClamped: return "AutoClamped";
            case Engine::ETangentMode::Aligned: return "Aligned";
            case Engine::ETangentMode::Broken: return "Broken";
            case Engine::ETangentMode::Free:
            default: return "Free";
            }
        }

        std::optional<Engine::ETangentMode> ParseTangentMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "free") return Engine::ETangentMode::Free;
            if (lower == "autoclamped" || lower == "auto_clamped" || lower == "auto") return Engine::ETangentMode::AutoClamped;
            if (lower == "aligned") return Engine::ETangentMode::Aligned;
            if (lower == "broken") return Engine::ETangentMode::Broken;
            return std::nullopt;
        }

        struct EasingNamePair
        {
            Engine::EEasingType Type;
            const char* Name;
        };

        constexpr EasingNamePair kEasingNames[] = {
            { Engine::EEasingType::Linear, "Linear" },
            { Engine::EEasingType::QuadIn, "QuadIn" }, { Engine::EEasingType::QuadOut, "QuadOut" }, { Engine::EEasingType::QuadInOut, "QuadInOut" },
            { Engine::EEasingType::CubicIn, "CubicIn" }, { Engine::EEasingType::CubicOut, "CubicOut" }, { Engine::EEasingType::CubicInOut, "CubicInOut" },
            { Engine::EEasingType::QuartIn, "QuartIn" }, { Engine::EEasingType::QuartOut, "QuartOut" }, { Engine::EEasingType::QuartInOut, "QuartInOut" },
            { Engine::EEasingType::QuintIn, "QuintIn" }, { Engine::EEasingType::QuintOut, "QuintOut" }, { Engine::EEasingType::QuintInOut, "QuintInOut" },
            { Engine::EEasingType::SineIn, "SineIn" }, { Engine::EEasingType::SineOut, "SineOut" }, { Engine::EEasingType::SineInOut, "SineInOut" },
            { Engine::EEasingType::CircIn, "CircIn" }, { Engine::EEasingType::CircOut, "CircOut" }, { Engine::EEasingType::CircInOut, "CircInOut" },
            { Engine::EEasingType::ExpoIn, "ExpoIn" }, { Engine::EEasingType::ExpoOut, "ExpoOut" }, { Engine::EEasingType::ExpoInOut, "ExpoInOut" },
            { Engine::EEasingType::ElasticIn, "ElasticIn" }, { Engine::EEasingType::ElasticOut, "ElasticOut" }, { Engine::EEasingType::ElasticInOut, "ElasticInOut" },
            { Engine::EEasingType::BackIn, "BackIn" }, { Engine::EEasingType::BackOut, "BackOut" }, { Engine::EEasingType::BackInOut, "BackInOut" },
            { Engine::EEasingType::BounceIn, "BounceIn" }, { Engine::EEasingType::BounceOut, "BounceOut" }, { Engine::EEasingType::BounceInOut, "BounceInOut" }
        };

        const char* EasingToString(Engine::EEasingType type) noexcept
        {
            for (const auto& item : kEasingNames)
            {
                if (item.Type == type)
                    return item.Name;
            }
            return "Linear";
        }

        std::optional<Engine::EEasingType> ParseEasing(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            for (const auto& item : kEasingNames)
            {
                if (Engine::ToLowerAscii(std::string(item.Name)) == lower)
                    return item.Type;
            }
            return std::nullopt;
        }

        const char* NotifyTypeToString(Engine::EAnimNotifyType type) noexcept
        {
            switch (type)
            {
            case Engine::EAnimNotifyType::Particle: return "Particle";
            case Engine::EAnimNotifyType::Sound: return "Sound";
            case Engine::EAnimNotifyType::CustomEvent: return "CustomEvent";
            case Engine::EAnimNotifyType::SpawnCompositeVFX: return "SpawnCompositeVFX";
            case Engine::EAnimNotifyType::AnimatorLayer: return "AnimatorLayer";
            case Engine::EAnimNotifyType::Hitstop: return "Hitstop";
            case Engine::EAnimNotifyType::CameraShake: return "CameraShake";
            case Engine::EAnimNotifyType::MeshToParticles: return "MeshToParticles";
            default: return "Unknown";
            }
        }

        const char* SelectionTypeToString(ETimelineSelectionType type) noexcept
        {
            switch (type)
            {
            case ETimelineSelectionType::NotifyMarker: return "NotifyMarker";
            case ETimelineSelectionType::CameraShot: return "CameraShot";
            case ETimelineSelectionType::CameraCut: return "CameraCut";
            case ETimelineSelectionType::CameraSpline: return "CameraSpline";
            case ETimelineSelectionType::ClipTiming: return "ClipTiming";
            case ETimelineSelectionType::CurveTrack: return "CurveTrack";
            case ETimelineSelectionType::None:
            default: return "None";
            }
        }

        BridgeJsonArray SerializeCurveKeys(const Engine::FloatCurve& curve)
        {
            BridgeJsonArray keys;
            keys.reserve(curve.keys.size());
            for (std::size_t i = 0; i < curve.keys.size(); ++i)
            {
                const auto& k = curve.keys[i];
                BridgeJsonObject kObj;
                kObj["index"] = BridgeJson::Uint(i);
                kObj["time"] = MakeNum(k.time);
                kObj["value"] = MakeNum(k.value);
                kObj["inTangent"] = MakeNum(k.inTangent);
                kObj["outTangent"] = MakeNum(k.outTangent);
                kObj["interpMode"] = BridgeJson::String(InterpModeToString(k.interpMode));
                kObj["tangentMode"] = BridgeJson::String(TangentModeToString(k.tangentMode));
                keys.push_back(BridgeJson::Object(std::move(kObj)));
            }
            return keys;
        }
    }

    struct AnimationTimelineBridgeAccess
    {
        static AnimationTimelinePanel* ResolveActivePanel(bool requireOpen, BridgeRpcResponse& outError)
        {
            auto* panel = AnimationTimelinePanel::GetActivePanel();
            if (!panel && ImGuiManager::IsCreated())
            {
                panel = dynamic_cast<AnimationTimelinePanel*>(ImGuiManager::Get().GetImGuiPanel(L"AnimationTimelinePanel"));
            }
            if (!panel)
            {
                outError = BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "AnimationTimelinePanel is not registered.");
                return nullptr;
            }
            if (requireOpen && !panel->IsOpen())
            {
                outError = BridgeRpcResponse::Fail(
                    "PANEL_NOT_OPEN",
                    "AnimationTimelinePanel is closed. Open a timeline asset first via editor.ui.open_asset or editor.ui.focus_panel.");
                return nullptr;
            }
            return panel;
        }

        static bool CheckEditReady(AnimationTimelinePanel& panel, BridgeRpcResponse& outError)
        {
            if (panel.HasPendingResourceAction() || panel.IsAsyncLoading() || panel.IsEditInProgress())
            {
                outError = BridgeRpcResponse::Fail(
                    "PANEL_BUSY",
                    "AnimationTimelinePanel is currently mid-drag, scrubbing, or awaiting a confirmation dialog.");
                return false;
            }
            return true;
        }

        // 렌더 패스(PreviewViewportWidget::BeginFrame/Submit)를 중복 호출하지 않고 현재 재생 헤드 기준 본 행렬만 즉시 갱신한다.
        static void EvaluatePoseImmediate(AnimationTimelinePanel& panel)
        {
            const bool showBindPose = panel.m_PreviewWidget.IsBindPoseShown();
            const float playbackDuration = panel.GetPlaybackDuration();
            const float clipLength = panel.GetSelectedClipLength();
            const float clipSampleTime = Engine::EvaluateClipSampleTime(
                panel.m_ClipTimingWarp, panel.m_CurrentTime, playbackDuration, clipLength);

            Engine::AnimatorComponent* animator = panel.GetPreviewAnimator();
            auto* model = panel.m_TargetModel.Get();
            auto skeleton = model ? model->GetSkeleton() : Engine::ResourceHandle<Engine::Skeleton>();
            auto anims = model ? model->GetAnimations() : std::vector<Engine::ResourceHandle<Engine::Animation>>();
            auto* skel = skeleton.IsValid() ? skeleton.Get() : nullptr;
            auto* clip = (!showBindPose && panel.m_SelectedClipIndex >= 0 &&
                panel.m_SelectedClipIndex < static_cast<int>(anims.size()))
                ? anims[panel.m_SelectedClipIndex].Get()
                : nullptr;

            if (skel && clip && animator)
            {
                Engine::AnimationEvaluator::EvaluateLocalPose(*clip, *skel, clipSampleTime, animator->localBonePose, panel.m_IsLooping);
                Engine::AnimationEvaluator::EvaluateMorphWeights(*clip, clipSampleTime, animator->evaluatedMorphWeights, panel.m_IsLooping);
                for (const auto& curveTrack : panel.m_CurveTracks)
                {
                    if (curveTrack.IsMuted || curveTrack.TargetName.empty() || curveTrack.Curve.IsEmpty()) continue;
                    if (curveTrack.Target == Engine::ETimelineCurveTarget::AnimatorLayerWeight)
                    {
                        if (auto* layer = animator->FindLayer(curveTrack.TargetName))
                        {
                            layer->weight = std::clamp(curveTrack.Curve.Evaluate(panel.m_CurrentTime, layer->weight), 0.0f, 1.0f);
                            layer->fadeTarget = -1.0f;
                            layer->fadeSpeed = 0.0f;
                            layer->stopWhenFaded = false;
                        }
                    }
                    else if (curveTrack.Target == Engine::ETimelineCurveTarget::MorphTargetWeight)
                    {
                        animator->evaluatedMorphWeights[curveTrack.TargetName] =
                            std::clamp(curveTrack.Curve.Evaluate(panel.m_CurrentTime, 0.0f), 0.0f, 1.0f);
                    }
                }
                Engine::ApplyAnimatorLayers(*animator, *skel, 0.0f);
                Engine::AnimationEvaluator::BuildSkinningMatrices(*skel, animator->localBonePose, panel.m_BoneMatrices);
            }
            else if (skel && clip)
            {
                Engine::AnimationEvaluator::EvaluateSkinningMatrices(*clip, *skel, clipSampleTime, panel.m_BoneMatrices, panel.m_IsLooping);
            }
            else if (skel)
            {
                Engine::AnimationEvaluator::EvaluateBindPoseSkinningMatrices(*skel, panel.m_BoneMatrices);
            }

            if (animator)
                animator->finalBoneMatrices = panel.m_BoneMatrices;
        }

        static BridgeJsonObject BuildStateJson(const AnimationTimelinePanel& panel, bool includeCurveKeys)
        {
            BridgeJsonObject out;
            const float playbackDur = panel.GetPlaybackDuration();
            const float rawClipLen = panel.GetSelectedClipLength();
            const float effClipLen = rawClipLen > 0.0f ? rawClipLen : std::max(panel.m_Duration, playbackDur);

            out["ok"] = BridgeJson::Bool(true);
            out["isOpen"] = BridgeJson::Bool(panel.IsOpen());
            out["assetPath"] = BridgeJson::String(panel.m_CurrentAssetPath);
            out["targetResource"] = BridgeJson::String(Engine::Unicode::WideToUtf8(panel.GetTargetResource().wstring()));
            out["modelPath"] = BridgeJson::String(panel.m_ModelAssetPath);
            out["clipName"] = BridgeJson::String(panel.m_CurrentClipName);
            out["currentTime"] = MakeNum(panel.m_CurrentTime);
            out["duration"] = MakeNum(panel.m_Duration);
            out["playbackDuration"] = MakeNum(playbackDur);
            out["clipLength"] = MakeNum(rawClipLen);
            out["sampledClipTime"] = MakeNum(Engine::EvaluateClipSampleTime(
                panel.m_ClipTimingWarp, panel.m_CurrentTime, std::max(playbackDur, 0.05f), effClipLen));
            out["effectivePlaybackRateScale"] = MakeNum(Engine::EvaluateTimelinePlaybackRateScale(
                panel.m_CurveTracks, panel.m_CurrentTime));
            out["blendOutTime"] = MakeNum(panel.m_BlendOutTime);
            out["endPolicy"] = BridgeJson::String(EndPolicyToString(panel.m_EndPolicy));
            out["fps"] = MakeNum(panel.m_FPS);
            out["playbackSpeed"] = MakeNum(panel.m_PlaybackSpeed);
            out["isPlaying"] = BridgeJson::Bool(panel.m_IsPlaying);
            out["isLooping"] = BridgeJson::Bool(panel.m_IsLooping);
            out["linkNotifiesOnRetime"] = BridgeJson::Bool(panel.m_LinkNotifiesOnRetime);
            out["showPoseCurveInline"] = BridgeJson::Bool(panel.m_ShowPoseCurveInline);
            out["selectedPoseCurveKeyIndex"] = BridgeJson::Int(panel.m_SelectedPoseCurveKeyIndex);
            out["isDirty"] = BridgeJson::Bool(panel.HasUnsavedResourceChanges());
            out["canUndo"] = BridgeJson::Bool(panel.CanUndo());
            out["canRedo"] = BridgeJson::Bool(panel.CanRedo());

            BridgeJsonObject selObj;
            selObj["type"] = BridgeJson::String(SelectionTypeToString(panel.m_Selection.Type));
            selObj["trackIndex"] = BridgeJson::Int(panel.m_Selection.TrackIndex);
            selObj["itemIndex"] = BridgeJson::Int(panel.m_Selection.ItemIndex);
            out["selection"] = BridgeJson::Object(std::move(selObj));

            BridgeJsonObject warpObj;
            warpObj["mode"] = BridgeJson::String(WarpModeToString(panel.m_ClipTimingWarp.Mode));
            warpObj["allowReverse"] = BridgeJson::Bool(panel.m_ClipTimingWarp.AllowReverse);
            BridgeJsonArray pinsArr;
            pinsArr.reserve(panel.m_ClipTimingWarp.Pins.size());
            float prevT = 0.0f;
            float prevC = 0.0f;
            for (std::size_t i = 0; i < panel.m_ClipTimingWarp.Pins.size(); ++i)
            {
                const auto& pin = panel.m_ClipTimingWarp.Pins[i];
                const float dt = pin.TimelineTime - prevT;
                const float dc = pin.ClipTime - prevC;
                const float segSpeed = dt > 1.0e-5f ? (dc / dt) : 1.0f;
                BridgeJsonObject pObj;
                pObj["index"] = BridgeJson::Uint(i);
                pObj["timelineTime"] = MakeNum(pin.TimelineTime);
                pObj["clipTime"] = MakeNum(pin.ClipTime);
                pObj["easeToNext"] = BridgeJson::String(EasingToString(pin.EaseToNext));
                pObj["incomingSectionSpeed"] = MakeNum(segSpeed);
                pinsArr.push_back(BridgeJson::Object(std::move(pObj)));
                prevT = pin.TimelineTime;
                prevC = pin.ClipTime;
            }
            warpObj["pins"] = BridgeJson::Array(std::move(pinsArr));
            warpObj["customCurveKeyCount"] = BridgeJson::Uint(panel.m_ClipTimingWarp.CustomCurve.keys.size());
            if (includeCurveKeys)
                warpObj["customCurveKeys"] = BridgeJson::Array(SerializeCurveKeys(panel.m_ClipTimingWarp.CustomCurve));
            out["clipTimingWarp"] = BridgeJson::Object(std::move(warpObj));

            BridgeJsonArray curvesArr;
            curvesArr.reserve(panel.m_CurveTracks.size());
            for (int i = 0; i < static_cast<int>(panel.m_CurveTracks.size()); ++i)
            {
                const auto& ct = panel.m_CurveTracks[i];
                BridgeJsonObject cObj;
                cObj["index"] = BridgeJson::Int(i);
                cObj["trackName"] = BridgeJson::String(ct.TrackName);
                cObj["target"] = BridgeJson::String(CurveTargetToString(ct.Target));
                cObj["targetName"] = BridgeJson::String(ct.TargetName);
                cObj["isMuted"] = BridgeJson::Bool(ct.IsMuted);
                cObj["expanded"] = BridgeJson::Bool(panel.IsCurveTrackExpanded(i));
                cObj["keyCount"] = BridgeJson::Uint(ct.Curve.keys.size());
                cObj["valueAtPlayhead"] = MakeNum(ct.Curve.Evaluate(panel.m_CurrentTime, 0.0f));
                if (includeCurveKeys)
                    cObj["keys"] = BridgeJson::Array(SerializeCurveKeys(ct.Curve));
                curvesArr.push_back(BridgeJson::Object(std::move(cObj)));
            }
            out["curveTracks"] = BridgeJson::Array(std::move(curvesArr));

            BridgeJsonArray notifyTracksArr;
            notifyTracksArr.reserve(panel.m_NotifyTracks.size());
            for (int t = 0; t < static_cast<int>(panel.m_NotifyTracks.size()); ++t)
            {
                const auto& track = panel.m_NotifyTracks[t];
                BridgeJsonObject tObj;
                tObj["index"] = BridgeJson::Int(t);
                tObj["trackName"] = BridgeJson::String(track.TrackName);
                tObj["isMuted"] = BridgeJson::Bool(track.IsMuted);

                BridgeJsonArray notifiesArr;
                notifiesArr.reserve(track.Notifies.size());
                for (int n = 0; n < static_cast<int>(track.Notifies.size()); ++n)
                {
                    const auto& notify = track.Notifies[n];
                    std::string effectPath;
                    if (notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX) effectPath = notify.VFXPath;
                    else if (notify.Type == Engine::EAnimNotifyType::Particle) effectPath = notify.ParticleEffectPath;
                    else if (notify.Type == Engine::EAnimNotifyType::MeshToParticles) effectPath = notify.MeshParticleEffectPath;

                    BridgeJsonObject nObj;
                    nObj["index"] = BridgeJson::Int(n);
                    nObj["name"] = BridgeJson::String(notify.Name);
                    nObj["type"] = BridgeJson::String(NotifyTypeToString(notify.Type));
                    nObj["triggerTime"] = MakeNum(notify.TriggerTime);
                    nObj["duration"] = MakeNum(notify.Duration);
                    nObj["socketBoneName"] = BridgeJson::String(notify.SocketBoneName);
                    if (!effectPath.empty())
                        nObj["effectPath"] = BridgeJson::String(effectPath);
                    nObj["canOpenEffectEditor"] = BridgeJson::Bool(panel.CanOpenNotifyEffectAsset(notify));
                    notifiesArr.push_back(BridgeJson::Object(std::move(nObj)));
                }
                tObj["notifies"] = BridgeJson::Array(std::move(notifiesArr));
                notifyTracksArr.push_back(BridgeJson::Object(std::move(tObj)));
            }
            out["notifyTracks"] = BridgeJson::Array(std::move(notifyTracksArr));
            return out;
        }

        static BridgeRpcResponse GetState(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            BridgeRpcResponse err;
            auto* panel = ResolveActivePanel(false, err);
            if (!panel) return err;

            const bool includeCurveKeys = BridgeJson::GetBool(params, "includeCurveKeys").value_or(true);
            return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(*panel, includeCurveKeys)));
        }

        static BridgeRpcResponse Transport(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            BridgeRpcResponse err;
            auto* panel = ResolveActivePanel(true, err);
            if (!panel) return err;

            const auto actionOpt = BridgeJson::GetString(params, "action");
            if (!actionOpt || actionOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "timeline.transport requires 'action' (scrub|play|pause|toggle_play|step|first|last|set_loop|reset_zoom).");

            const std::string action = Engine::ToLowerAscii(*actionOpt);
            if (action == "scrub")
            {
                double targetTime = 0.0;
                if (!TryGetNum(params, "time", targetTime))
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "timeline.transport 'scrub' requires finite numeric 'time'.");
                panel->m_IsPlaying = false;
                panel->MoveCurrentTime(static_cast<float>(targetTime));
                EvaluatePoseImmediate(*panel);
            }
            else if (action == "play")
            {
                panel->m_IsPlaying = true;
            }
            else if (action == "pause")
            {
                panel->m_IsPlaying = false;
                EvaluatePoseImmediate(*panel);
            }
            else if (action == "toggle_play")
            {
                panel->TogglePlayPause();
            }
            else if (action == "step")
            {
                int steps = 1;
                (void)TryGetInt(params, "steps", steps);
                panel->m_IsPlaying = false;
                panel->StepFrame(steps);
                EvaluatePoseImmediate(*panel);
            }
            else if (action == "first")
            {
                panel->m_IsPlaying = false;
                panel->GoToFirstFrame();
                EvaluatePoseImmediate(*panel);
            }
            else if (action == "last")
            {
                panel->GoToLastFrame();
                EvaluatePoseImmediate(*panel);
            }
            else if (action == "set_loop")
            {
                const auto loopOpt = BridgeJson::GetBool(params, "loop");
                if (!loopOpt)
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "timeline.transport 'set_loop' requires boolean 'loop'.");
                panel->m_IsLooping = *loopOpt;
            }
            else if (action == "reset_zoom")
            {
                panel->ResetZoom();
            }
            else
            {
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unsupported timeline.transport action: " + *actionOpt);
            }

            return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(*panel, false)));
        }

        static BridgeRpcResponse SamplePreviewPose(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            BridgeRpcResponse err;
            auto* panel = ResolveActivePanel(true, err);
            if (!panel) return err;

            double scrubTime = 0.0;
            if (TryGetNum(params, "time", scrubTime))
            {
                panel->m_IsPlaying = false;
                panel->MoveCurrentTime(static_cast<float>(scrubTime));
            }
            EvaluatePoseImmediate(*panel);

            const float playbackDur = panel->GetPlaybackDuration();
            const float rawClipLen = panel->GetSelectedClipLength();
            const float effClipLen = rawClipLen > 0.0f ? rawClipLen : std::max(panel->m_Duration, playbackDur);

            BridgeJsonObject out;
            out["ok"] = BridgeJson::Bool(true);
            out["currentTime"] = MakeNum(panel->m_CurrentTime);
            out["sampledClipTime"] = MakeNum(Engine::EvaluateClipSampleTime(
                panel->m_ClipTimingWarp, panel->m_CurrentTime, std::max(playbackDur, 0.05f), effClipLen));
            out["effectivePlaybackRateScale"] = MakeNum(Engine::EvaluateTimelinePlaybackRateScale(
                panel->m_CurveTracks, panel->m_CurrentTime));
            out["boneCount"] = BridgeJson::Uint(panel->m_BoneNames.size());
            out["evaluatedMatrixCount"] = BridgeJson::Uint(panel->m_BoneMatrices.size());
            out["previewVfxCount"] = BridgeJson::Uint(panel->m_PreviewVFXEntities.size());
            out["heldPreviewVfxCount"] = BridgeJson::Uint(panel->m_PreviewHeldVFX.size());
            out["lastTriggeredNotify"] = BridgeJson::String(panel->m_LastTriggeredNotifyName);

            std::vector<std::string> requestedBones;
            if (const auto singleBone = BridgeJson::GetString(params, "boneName"); singleBone && !singleBone->empty())
                requestedBones.push_back(*singleBone);
            if (const auto* bonesVal = BridgeJson::Find(params, "bones"); bonesVal && bonesVal->is_array())
            {
                for (const auto& item : bonesVal->get_array())
                {
                    if (const auto* s = item.get_if<std::string>(); s && !s->empty())
                        requestedBones.push_back(*s);
                }
            }

            BridgeJsonArray socketsArr;
            for (const auto& bone : requestedBones)
            {
                const auto xform = panel->GetSocketWorldTransform(bone, Engine::vec3(0.0f), Engine::vec3(0.0f));
                BridgeJsonObject sObj;
                sObj["boneName"] = BridgeJson::String(bone);
                sObj["missingBone"] = BridgeJson::Bool(panel->IsMissingSocketBone(bone));
                sObj["worldPosition"] = Vec3Json(xform.position);
                sObj["worldRotation"] = QuatJson(xform.rotation);
                socketsArr.push_back(BridgeJson::Object(std::move(sObj)));
            }
            out["sockets"] = BridgeJson::Array(std::move(socketsArr));
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
        }

        static BridgeRpcResponse SetRetimeOptions(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            BridgeRpcResponse err;
            auto* panel = ResolveActivePanel(true, err);
            if (!panel || !CheckEditReady(*panel, err)) return err;

            if (const auto linkOpt = BridgeJson::GetBool(params, "linkNotifiesOnRetime"))
                panel->m_LinkNotifiesOnRetime = *linkOpt;

            if (const auto inlineOpt = BridgeJson::GetBool(params, "showPoseCurveInline"))
                panel->m_ShowPoseCurveInline = *inlineOpt;

            bool docTouched = false;
            if (const auto modeStr = BridgeJson::GetString(params, "warpMode"))
            {
                const auto parsed = ParseWarpMode(*modeStr);
                if (!parsed)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'warpMode' (expected None, Sections, or CustomCurve).");
                panel->m_ClipTimingWarp.Mode = *parsed;
                if (*parsed == Engine::ETimelineWarpMode::CustomCurve && panel->m_ClipTimingWarp.CustomCurve.IsEmpty())
                    panel->m_ClipTimingWarp.CustomCurve = Engine::FloatCurve::CreateLinear(0.0f, 1.0f);
                docTouched = true;
            }

            if (const auto revOpt = BridgeJson::GetBool(params, "allowReverse"))
            {
                panel->m_ClipTimingWarp.AllowReverse = *revOpt;
                docTouched = true;
            }

            if (docTouched)
            {
                const float maxT = std::max(panel->m_Duration, panel->GetPlaybackDuration());
                const float rawClip = panel->GetSelectedClipLength();
                Engine::NormalizeClipTimingWarp(panel->m_ClipTimingWarp, maxT, rawClip > 0.0f ? rawClip : maxT);
                panel->m_IsDirty = true;
                panel->CommitDocumentEdit();
                EvaluatePoseImmediate(*panel);
            }

            return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(*panel, true)));
        }

        static BridgeRpcResponse EditTimingPin(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            BridgeRpcResponse err;
            auto* panel = ResolveActivePanel(true, err);
            if (!panel || !CheckEditReady(*panel, err)) return err;

            const auto opOpt = BridgeJson::GetString(params, "op");
            if (!opOpt || opOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "timeline.edit_timing_pin requires 'op' (add|move|set_easing|delete|clear_all).");

            const std::string op = Engine::ToLowerAscii(*opOpt);
            const float maxT = std::max(panel->m_Duration, panel->GetPlaybackDuration());
            const float rawClip = panel->GetSelectedClipLength();
            const float clipLen = rawClip > 0.0f ? rawClip : maxT;

            if (op == "add")
            {
                double pinTime = panel->m_CurrentTime;
                (void)TryGetNum(params, "timelineTime", pinTime);
                panel->AddTimingPinAt(static_cast<float>(pinTime));

                if (panel->m_Selection.Type == ETimelineSelectionType::ClipTiming &&
                    panel->m_Selection.ItemIndex >= 0 &&
                    panel->m_Selection.ItemIndex < static_cast<int>(panel->m_ClipTimingWarp.Pins.size()))
                {
                    auto& addedPin = panel->m_ClipTimingWarp.Pins[panel->m_Selection.ItemIndex];
                    double explicitClipTime = 0.0;
                    if (TryGetNum(params, "clipTime", explicitClipTime))
                        addedPin.ClipTime = std::clamp(static_cast<float>(explicitClipTime), 0.0f, clipLen);
                    if (const auto easeStr = BridgeJson::GetString(params, "easing"))
                    {
                        const auto parsedEase = ParseEasing(*easeStr);
                        if (!parsedEase)
                            return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown GLM easing type: " + *easeStr);
                        addedPin.EaseToNext = *parsedEase;
                    }
                    Engine::NormalizeClipTimingWarp(panel->m_ClipTimingWarp, maxT, clipLen);
                }
            }
            else if (op == "move")
            {
                int pinIndex = -1;
                double newTimelineTime = 0.0;
                if (!TryGetInt(params, "pinIndex", pinIndex) || !TryGetNum(params, "newTimelineTime", newTimelineTime))
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "timeline.edit_timing_pin 'move' requires 'pinIndex' and 'newTimelineTime'.");
                if (pinIndex < 0 || pinIndex >= static_cast<int>(panel->m_ClipTimingWarp.Pins.size()))
                    return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Timing pin index out of range.");

                panel->m_Selection = { ETimelineSelectionType::ClipTiming, 0, pinIndex };
                panel->MoveTimingPinWithRipple(pinIndex, static_cast<float>(newTimelineTime));

                double newClipTime = 0.0;
                if (TryGetNum(params, "newClipTime", newClipTime))
                {
                    panel->m_ClipTimingWarp.Pins[pinIndex].ClipTime = std::clamp(static_cast<float>(newClipTime), 0.0f, clipLen);
                    Engine::NormalizeClipTimingWarp(panel->m_ClipTimingWarp, maxT, clipLen);
                    panel->m_IsDirty = true;
                }
            }
            else if (op == "set_easing")
            {
                int pinIndex = -1;
                const auto easeStr = BridgeJson::GetString(params, "easing");
                if (!TryGetInt(params, "pinIndex", pinIndex) || !easeStr)
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "timeline.edit_timing_pin 'set_easing' requires 'pinIndex' and 'easing'.");
                if (pinIndex < 0 || pinIndex >= static_cast<int>(panel->m_ClipTimingWarp.Pins.size()))
                    return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Timing pin index out of range.");
                const auto parsedEase = ParseEasing(*easeStr);
                if (!parsedEase)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown GLM easing type: " + *easeStr);

                panel->m_ClipTimingWarp.Pins[pinIndex].EaseToNext = *parsedEase;
                panel->m_Selection = { ETimelineSelectionType::ClipTiming, 0, pinIndex };
                panel->m_IsDirty = true;
            }
            else if (op == "delete")
            {
                int pinIndex = -1;
                if (!TryGetInt(params, "pinIndex", pinIndex))
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "timeline.edit_timing_pin 'delete' requires 'pinIndex'.");
                if (pinIndex < 0 || pinIndex >= static_cast<int>(panel->m_ClipTimingWarp.Pins.size()))
                    return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Timing pin index out of range.");

                panel->m_Selection = { ETimelineSelectionType::ClipTiming, 0, pinIndex };
                panel->DeleteSelected();
            }
            else if (op == "clear_all")
            {
                panel->m_ClipTimingWarp.Pins.clear();
                panel->m_ClipTimingWarp.Mode = Engine::ETimelineWarpMode::None;
                panel->m_Selection = {};
                panel->m_IsDirty = true;
            }
            else
            {
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unsupported timeline.edit_timing_pin op: " + *opOpt);
            }

            panel->CommitDocumentEdit();
            EvaluatePoseImmediate(*panel);
            return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(*panel, true)));
        }

        static BridgeRpcResponse BakeTimingToCurve(const EditorBridgeCommandContext&, const BridgeJsonObject&)
        {
            BridgeRpcResponse err;
            auto* panel = ResolveActivePanel(true, err);
            if (!panel || !CheckEditReady(*panel, err)) return err;

            panel->BakeClipTimingToCurve();
            panel->CommitDocumentEdit();
            EvaluatePoseImmediate(*panel);
            return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(*panel, true)));
        }

        static BridgeRpcResponse EditCurveTrack(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            BridgeRpcResponse err;
            auto* panel = ResolveActivePanel(true, err);
            if (!panel || !CheckEditReady(*panel, err)) return err;

            const auto opOpt = BridgeJson::GetString(params, "op");
            if (!opOpt || opOpt->empty())
                return BridgeRpcResponse::Fail("MISSING_FIELD", "timeline.edit_curve_track requires 'op' (add_track|remove_track|set_track_meta|add_key|update_key|cycle_tangent|remove_key|bake_easing).");

            const std::string op = Engine::ToLowerAscii(*opOpt);

            auto resolveCurve = [&](int trackIndex, Engine::FloatCurve*& outCurve) -> bool
            {
                if (trackIndex == -1)
                {
                    if (panel->m_ClipTimingWarp.Mode != Engine::ETimelineWarpMode::CustomCurve)
                        panel->m_ClipTimingWarp.Mode = Engine::ETimelineWarpMode::CustomCurve;
                    panel->m_ShowPoseCurveInline = true;
                    outCurve = &panel->m_ClipTimingWarp.CustomCurve;
                    return true;
                }
                if (trackIndex >= 0 && trackIndex < static_cast<int>(panel->m_CurveTracks.size()))
                {
                    outCurve = &panel->m_CurveTracks[trackIndex].Curve;
                    return true;
                }
                return false;
            };

            if (op == "add_track")
            {
                Engine::TimelineFloatCurveTrack track;
                track.TrackName = BridgeJson::GetString(params, "trackName").value_or("Curve Track");
                if (const auto targetStr = BridgeJson::GetString(params, "target"))
                {
                    const auto parsedTarget = ParseCurveTarget(*targetStr);
                    if (!parsedTarget)
                        return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown curve target: " + *targetStr);
                    track.Target = *parsedTarget;
                }
                track.TargetName = BridgeJson::GetString(params, "targetName").value_or("");
                double defaultValue = (track.Target == Engine::ETimelineCurveTarget::PlaybackRate) ? 1.0 : 0.0;
                (void)TryGetNum(params, "defaultValue", defaultValue);
                track.Curve = Engine::FloatCurve::CreateConstant(static_cast<float>(defaultValue));

                panel->m_CurveTracks.push_back(std::move(track));
                const int newIdx = static_cast<int>(panel->m_CurveTracks.size()) - 1;
                panel->SetCurveTrackExpanded(newIdx, BridgeJson::GetBool(params, "expanded").value_or(true));
                panel->m_Selection = { ETimelineSelectionType::CurveTrack, newIdx, 0 };
                panel->m_IsDirty = true;
            }
            else if (op == "remove_track")
            {
                int trackIndex = -1;
                if (!TryGetInt(params, "trackIndex", trackIndex) ||
                    trackIndex < 0 || trackIndex >= static_cast<int>(panel->m_CurveTracks.size()))
                {
                    return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Valid 'trackIndex' is required for remove_track.");
                }
                panel->m_CurveTracks.erase(panel->m_CurveTracks.begin() + trackIndex);
                if (trackIndex < static_cast<int>(panel->m_CurveTrackExpanded.size()))
                    panel->m_CurveTrackExpanded.erase(panel->m_CurveTrackExpanded.begin() + trackIndex);
                panel->m_Selection = {};
                panel->m_IsDirty = true;
            }
            else if (op == "set_track_meta")
            {
                int trackIndex = -1;
                if (!TryGetInt(params, "trackIndex", trackIndex) ||
                    trackIndex < 0 || trackIndex >= static_cast<int>(panel->m_CurveTracks.size()))
                {
                    return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Valid 'trackIndex' is required for set_track_meta.");
                }
                auto& ct = panel->m_CurveTracks[trackIndex];
                if (const auto nameOpt = BridgeJson::GetString(params, "trackName")) ct.TrackName = *nameOpt;
                if (const auto targetStr = BridgeJson::GetString(params, "target"))
                {
                    const auto parsedTarget = ParseCurveTarget(*targetStr);
                    if (!parsedTarget)
                        return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown curve target: " + *targetStr);
                    ct.Target = *parsedTarget;
                }
                if (const auto targetNameOpt = BridgeJson::GetString(params, "targetName")) ct.TargetName = *targetNameOpt;
                if (const auto mutedOpt = BridgeJson::GetBool(params, "isMuted")) ct.IsMuted = *mutedOpt;
                if (const auto expOpt = BridgeJson::GetBool(params, "expanded")) panel->SetCurveTrackExpanded(trackIndex, *expOpt);
                panel->m_IsDirty = true;
            }
            else if (op == "add_key" || op == "update_key")
            {
                int trackIndex = -999;
                if (!TryGetInt(params, "trackIndex", trackIndex))
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "'trackIndex' (0..N-1, or -1 for pose CustomCurve) is required.");
                Engine::FloatCurve* curve = nullptr;
                if (!resolveCurve(trackIndex, curve))
                    return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Curve trackIndex out of range.");

                int keyIndex = -1;
                if (op == "add_key")
                {
                    double t = panel->m_CurrentTime;
                    double v = 0.0;
                    if (!TryGetNum(params, "time", t) || !TryGetNum(params, "value", v))
                        return BridgeRpcResponse::Fail("MISSING_FIELD", "add_key requires numeric 'time' and 'value'.");
                    keyIndex = curve->AddKey(static_cast<float>(t), static_cast<float>(v),
                        Engine::ECurveInterpMode::CubicBezier, Engine::ETangentMode::AutoClamped);
                }
                else
                {
                    if (!TryGetInt(params, "keyIndex", keyIndex) ||
                        keyIndex < 0 || keyIndex >= static_cast<int>(curve->keys.size()))
                    {
                        return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Valid 'keyIndex' is required for update_key.");
                    }
                    double t = 0.0;
                    double v = 0.0;
                    if (TryGetNum(params, "time", t)) curve->keys[keyIndex].time = static_cast<float>(t);
                    if (TryGetNum(params, "value", v)) curve->keys[keyIndex].value = static_cast<float>(v);
                }

                auto& key = curve->keys[keyIndex];
                if (const auto interpStr = BridgeJson::GetString(params, "interpMode"))
                {
                    const auto parsedInterp = ParseInterpMode(*interpStr);
                    if (!parsedInterp)
                        return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'interpMode' (Constant|Linear|CubicBezier).");
                    key.interpMode = *parsedInterp;
                }
                if (const auto tanStr = BridgeJson::GetString(params, "tangentMode"))
                {
                    const auto parsedTan = ParseTangentMode(*tanStr);
                    if (!parsedTan)
                        return BridgeRpcResponse::Fail("INVALID_VALUE", "Invalid 'tangentMode' (Free|AutoClamped|Aligned|Broken).");
                    key.tangentMode = *parsedTan;
                }
                double inTan = 0.0;
                double outTan = 0.0;
                const bool hasIn = TryGetNum(params, "inTangent", inTan);
                const bool hasOut = TryGetNum(params, "outTangent", outTan);
                if (hasIn) key.inTangent = static_cast<float>(inTan);
                if (hasOut) key.outTangent = static_cast<float>(outTan);
                if (key.tangentMode == Engine::ETangentMode::Aligned)
                {
                    if (hasIn && !hasOut) key.outTangent = key.inTangent;
                    else if (hasOut && !hasIn) key.inTangent = key.outTangent;
                }

                curve->SortKeys();
                curve->RecomputeAutoTangents();
                if (trackIndex >= 0)
                {
                    panel->SetCurveTrackExpanded(trackIndex, true);
                    panel->m_Selection = { ETimelineSelectionType::CurveTrack, trackIndex, keyIndex };
                }
                else
                {
                    panel->m_SelectedPoseCurveKeyIndex = keyIndex;
                    panel->m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
                }
                panel->m_IsDirty = true;
            }
            else if (op == "cycle_tangent")
            {
                int trackIndex = -999;
                int keyIndex = -1;
                if (!TryGetInt(params, "trackIndex", trackIndex) || !TryGetInt(params, "keyIndex", keyIndex))
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "cycle_tangent requires 'trackIndex' (-1 or 0..N-1) and 'keyIndex'.");
                Engine::FloatCurve* curve = nullptr;
                if (!resolveCurve(trackIndex, curve) || keyIndex < 0 || keyIndex >= static_cast<int>(curve->keys.size()))
                    return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Curve trackIndex or keyIndex out of range.");

                if (trackIndex >= 0)
                {
                    panel->SetCurveTrackExpanded(trackIndex, true);
                    panel->m_Selection = { ETimelineSelectionType::CurveTrack, trackIndex, keyIndex };
                }
                else
                {
                    panel->m_ShowPoseCurveInline = true;
                    panel->m_SelectedPoseCurveKeyIndex = keyIndex;
                    panel->m_Selection = { ETimelineSelectionType::ClipTiming, 0, -1 };
                }
                panel->CycleSelectedKeyTangentMode();
            }
            else if (op == "remove_key")
            {
                int trackIndex = -999;
                int keyIndex = -1;
                if (!TryGetInt(params, "trackIndex", trackIndex) || !TryGetInt(params, "keyIndex", keyIndex))
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "remove_key requires 'trackIndex' and 'keyIndex'.");
                Engine::FloatCurve* curve = nullptr;
                if (!resolveCurve(trackIndex, curve) || !curve->RemoveKey(static_cast<std::size_t>(keyIndex)))
                    return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Curve trackIndex or keyIndex out of range.");
                curve->RecomputeAutoTangents();
                panel->m_IsDirty = true;
            }
            else if (op == "bake_easing")
            {
                int trackIndex = -999;
                const auto easeStr = BridgeJson::GetString(params, "easing");
                if (!TryGetInt(params, "trackIndex", trackIndex) || !easeStr)
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "bake_easing requires 'trackIndex' and 'easing'.");
                const auto parsedEase = ParseEasing(*easeStr);
                if (!parsedEase)
                    return BridgeRpcResponse::Fail("INVALID_VALUE", "Unknown GLM easing type: " + *easeStr);
                Engine::FloatCurve* curve = nullptr;
                if (!resolveCurve(trackIndex, curve))
                    return BridgeRpcResponse::Fail("INDEX_OUT_OF_RANGE", "Curve trackIndex out of range.");

                double startTime = 0.0;
                double endTime = (trackIndex == -1) ? 1.0 : static_cast<double>(panel->GetPlaybackDuration());
                double startVal = 0.0;
                double endVal = 1.0;
                int samples = 9;
                (void)TryGetNum(params, "startTime", startTime);
                (void)TryGetNum(params, "endTime", endTime);
                (void)TryGetNum(params, "startValue", startVal);
                (void)TryGetNum(params, "endValue", endVal);
                (void)TryGetInt(params, "sampleCount", samples);
                const bool clamp01 = BridgeJson::GetBool(params, "clamp01").value_or(
                    trackIndex == -1 && !panel->m_ClipTimingWarp.AllowReverse);

                *curve = Engine::FloatCurve::BakeFromEasing(
                    *parsedEase,
                    static_cast<float>(startTime),
                    static_cast<float>(endTime),
                    static_cast<float>(startVal),
                    static_cast<float>(endVal),
                    static_cast<std::size_t>(std::clamp(samples, 2, 65)),
                    clamp01);
                panel->m_IsDirty = true;
            }
            else
            {
                return BridgeRpcResponse::Fail("INVALID_VALUE", "Unsupported timeline.edit_curve_track op: " + *opOpt);
            }

            panel->CommitDocumentEdit();
            EvaluatePoseImmediate(*panel);
            return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(*panel, true)));
        }

        static BridgeRpcResponse OpenNotifyEffect(const EditorBridgeCommandContext&, const BridgeJsonObject& params)
        {
            BridgeRpcResponse err;
            auto* panel = ResolveActivePanel(true, err);
            if (!panel) return err;

            int trackIndex = -1;
            int notifyIndex = -1;
            if (const auto nameOpt = BridgeJson::GetString(params, "notifyName"); nameOpt && !nameOpt->empty())
            {
                for (int t = 0; t < static_cast<int>(panel->m_NotifyTracks.size()) && trackIndex < 0; ++t)
                {
                    const auto& notifies = panel->m_NotifyTracks[t].Notifies;
                    for (int n = 0; n < static_cast<int>(notifies.size()); ++n)
                    {
                        if (notifies[n].Name == *nameOpt)
                        {
                            trackIndex = t;
                            notifyIndex = n;
                            break;
                        }
                    }
                }
            }
            else
            {
                (void)TryGetInt(params, "trackIndex", trackIndex);
                (void)TryGetInt(params, "notifyIndex", notifyIndex);
            }

            if (trackIndex < 0 || trackIndex >= static_cast<int>(panel->m_NotifyTracks.size()) ||
                notifyIndex < 0 || notifyIndex >= static_cast<int>(panel->m_NotifyTracks[trackIndex].Notifies.size()))
            {
                return BridgeRpcResponse::Fail("NOTIFY_NOT_FOUND", "Target notify marker was not found (specify valid trackIndex/notifyIndex or notifyName).");
            }

            const auto& notify = panel->m_NotifyTracks[trackIndex].Notifies[notifyIndex];
            panel->m_Selection = { ETimelineSelectionType::NotifyMarker, trackIndex, notifyIndex };

            if (!panel->CanOpenNotifyEffectAsset(notify))
                return BridgeRpcResponse::Fail("EFFECT_ASSET_UNAVAILABLE", "Selected notify does not reference an openable .bamvfx / .bameffect asset.");

            if (!panel->TryOpenNotifyEffectEditor(notify))
                return BridgeRpcResponse::Fail("OPEN_FAILED", "Failed to request opening the notify's effect editor panel.");

            std::string effectPath;
            if (notify.Type == Engine::EAnimNotifyType::SpawnCompositeVFX) effectPath = notify.VFXPath;
            else if (notify.Type == Engine::EAnimNotifyType::Particle) effectPath = notify.ParticleEffectPath;
            else if (notify.Type == Engine::EAnimNotifyType::MeshToParticles) effectPath = notify.MeshParticleEffectPath;

            BridgeJsonObject out;
            out["ok"] = BridgeJson::Bool(true);
            out["trackIndex"] = BridgeJson::Int(trackIndex);
            out["notifyIndex"] = BridgeJson::Int(notifyIndex);
            out["notifyName"] = BridgeJson::String(notify.Name);
            out["notifyType"] = BridgeJson::String(NotifyTypeToString(notify.Type));
            out["effectPath"] = BridgeJson::String(effectPath);
            return BridgeRpcResponse::Ok(BridgeJson::Object(std::move(out)));
        }
    };

    namespace
    {
        const ScopedEditorBridgeCommandRegistrar s_TimelineGetState({
            "timeline.get_state",
            "Inspect the live AnimationTimelinePanel document, playhead, selection, timing warp pins, curve tracks, notifies, and undo/dirty state.",
            R"({"type":"object","properties":{"includeCurveKeys":{"type":"boolean"}}})",
            "com.bam.timeline", L"AnimationTimelinePanel", EBridgeCommandOrigin::BuiltinPlugin, true, false,
            AnimationTimelineBridgeAccess::GetState
        });

        const ScopedEditorBridgeCommandRegistrar s_TimelineTransport({
            "timeline.transport",
            "Control live AnimationTimelinePanel preview playback and scrubbing (scrub, play, pause, toggle_play, step, first, last, set_loop, reset_zoom).",
            R"({"type":"object","required":["action"],"properties":{"action":{"type":"string","enum":["scrub","play","pause","toggle_play","step","first","last","set_loop","reset_zoom"]},"time":{"type":"number"},"steps":{"type":"integer"},"loop":{"type":"boolean"}}})",
            "com.bam.timeline", L"AnimationTimelinePanel", EBridgeCommandOrigin::BuiltinPlugin, false, false,
            AnimationTimelineBridgeAccess::Transport
        });

        const ScopedEditorBridgeCommandRegistrar s_TimelineSamplePose({
            "timeline.sample_preview_pose",
            "Evaluate the live AnimationTimelinePanel preview skeleton pose and sample world transforms of socket bones at the current or specified playhead time.",
            R"({"type":"object","properties":{"time":{"type":"number"},"boneName":{"type":"string"},"bones":{"type":"array","items":{"type":"string"}}}})",
            "com.bam.timeline", L"AnimationTimelinePanel", EBridgeCommandOrigin::BuiltinPlugin, true, false,
            AnimationTimelineBridgeAccess::SamplePreviewPose
        });

        const ScopedEditorBridgeCommandRegistrar s_TimelineSetRetimeOptions({
            "timeline.set_retime_options",
            "Configure AnimationTimelinePanel timing warp options (linkNotifiesOnRetime toggle, warpMode None/Sections/CustomCurve, allowReverse, showPoseCurveInline).",
            R"({"type":"object","properties":{"linkNotifiesOnRetime":{"type":"boolean"},"warpMode":{"type":"string","enum":["None","Sections","CustomCurve"]},"allowReverse":{"type":"boolean"},"showPoseCurveInline":{"type":"boolean"}}})",
            "com.bam.timeline", L"AnimationTimelinePanel", EBridgeCommandOrigin::BuiltinPlugin, false, true,
            AnimationTimelineBridgeAccess::SetRetimeOptions
        });

        const ScopedEditorBridgeCommandRegistrar s_TimelineEditTimingPin({
            "timeline.edit_timing_pin",
            "Add, ripple-move (respecting linkNotifiesOnRetime), change 31-type GLM easing, or delete timing warp pins in AnimationTimelinePanel with atomic Undo snapshot commit.",
            R"({"type":"object","required":["op"],"properties":{"op":{"type":"string","enum":["add","move","set_easing","delete","clear_all"]},"pinIndex":{"type":"integer"},"timelineTime":{"type":"number"},"clipTime":{"type":"number"},"newTimelineTime":{"type":"number"},"newClipTime":{"type":"number"},"easing":{"type":"string"}}})",
            "com.bam.timeline", L"AnimationTimelinePanel", EBridgeCommandOrigin::BuiltinPlugin, false, true,
            AnimationTimelineBridgeAccess::EditTimingPin
        });

        const ScopedEditorBridgeCommandRegistrar s_TimelineBakeToCurve({
            "timeline.bake_timing_to_curve",
            "Bake section timing warp pins into a normalized CustomCurve and open the inline pose curve view (same execution path as Ctrl+B) with atomic Undo support.",
            R"({"type":"object","properties":{}})",
            "com.bam.timeline", L"AnimationTimelinePanel", EBridgeCommandOrigin::BuiltinPlugin, false, true,
            AnimationTimelineBridgeAccess::BakeTimingToCurve
        });

        const ScopedEditorBridgeCommandRegistrar s_TimelineEditCurveTrack({
            "timeline.edit_curve_track",
            "Add/remove/configure float curve tracks or edit curve keys, tangent modes (Free/AutoClamped/Aligned/Broken), slopes, and GLM easing bakes (trackIndex=-1 targets pose CustomCurve).",
            R"({"type":"object","required":["op"],"properties":{"op":{"type":"string","enum":["add_track","remove_track","set_track_meta","add_key","update_key","cycle_tangent","remove_key","bake_easing"]},"trackIndex":{"type":"integer"},"keyIndex":{"type":"integer"},"trackName":{"type":"string"},"target":{"type":"string","enum":["PlaybackRate","AnimatorLayerWeight","MorphTargetWeight","CameraFOVOffset","CameraShakeScale","MaterialScalar"]},"targetName":{"type":"string"},"isMuted":{"type":"boolean"},"expanded":{"type":"boolean"},"defaultValue":{"type":"number"},"time":{"type":"number"},"value":{"type":"number"},"interpMode":{"type":"string","enum":["Constant","Linear","CubicBezier"]},"tangentMode":{"type":"string","enum":["Free","AutoClamped","Aligned","Broken"]},"inTangent":{"type":"number"},"outTangent":{"type":"number"},"easing":{"type":"string"},"startTime":{"type":"number"},"endTime":{"type":"number"},"startValue":{"type":"number"},"endValue":{"type":"number"},"sampleCount":{"type":"integer"},"clamp01":{"type":"boolean"}}})",
            "com.bam.timeline", L"AnimationTimelinePanel", EBridgeCommandOrigin::BuiltinPlugin, false, true,
            AnimationTimelineBridgeAccess::EditCurveTrack
        });

        const ScopedEditorBridgeCommandRegistrar s_TimelineOpenNotifyEffect({
            "timeline.open_notify_effect",
            "Select an effect notify marker (SpawnCompositeVFX, Particle, MeshToParticles) and cross-open its target .bamvfx / .bameffect asset in VFXEditorPanel or ParticleEditorPanel.",
            R"({"type":"object","properties":{"trackIndex":{"type":"integer"},"notifyIndex":{"type":"integer"},"notifyName":{"type":"string"}}})",
            "com.bam.timeline", L"AnimationTimelinePanel", EBridgeCommandOrigin::BuiltinPlugin, false, false,
            AnimationTimelineBridgeAccess::OpenNotifyEffect
        });
    }
}
#endif
