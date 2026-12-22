#include "AnimatorGraphPanel.h"

#if BAM_WITH_EDITOR_AUTOMATION
#include "AnimatorComponent.h"
#include "EditorBridgeCommandRegistry.h"
#include "Entity.h"
#include "Functions.h"
#include "ImGuiManager.h"
#include "Scene.h"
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
        BridgeJsonValue MakeAnimNum(double value)
        {
            BridgeJsonValue out;
            out.data = std::isfinite(value) ? value : 0.0;
            return out;
        }

        bool TryGetAnimNum(const BridgeJsonObject& obj, std::string_view key, double& outValue)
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

        bool TryGetAnimInt(const BridgeJsonObject& obj, std::string_view key, int& outValue)
        {
            double num = 0.0;
            if (!TryGetAnimNum(obj, key, num))
                return false;
            outValue = static_cast<int>(num);
            return true;
        }

        const char* ParamTypeToString(Engine::EAnimatorParamType type) noexcept
        {
            switch (type)
            {
            case Engine::EAnimatorParamType::Int: return "Int";
            case Engine::EAnimatorParamType::Bool: return "Bool";
            case Engine::EAnimatorParamType::Trigger: return "Trigger";
            case Engine::EAnimatorParamType::Float:
            default: return "Float";
            }
        }

        std::optional<Engine::EAnimatorParamType> ParseParamType(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "float") return Engine::EAnimatorParamType::Float;
            if (lower == "int" || lower == "integer") return Engine::EAnimatorParamType::Int;
            if (lower == "bool" || lower == "boolean") return Engine::EAnimatorParamType::Bool;
            if (lower == "trigger") return Engine::EAnimatorParamType::Trigger;
            return std::nullopt;
        }

        std::optional<Engine::EConditionMode> ParseConditionMode(std::string_view text)
        {
            const std::string lower = Engine::ToLowerAscii(std::string(text));
            if (lower == "greater" || lower == ">") return Engine::EConditionMode::Greater;
            if (lower == "less" || lower == "<") return Engine::EConditionMode::Less;
            if (lower == "equal" || lower == "==") return Engine::EConditionMode::Equal;
            if (lower == "notequal" || lower == "not_equal" || lower == "!=") return Engine::EConditionMode::NotEqual;
            if (lower == "iftrue" || lower == "if_true" || lower == "true") return Engine::EConditionMode::IfTrue;
            if (lower == "iffalse" || lower == "if_false" || lower == "false") return Engine::EConditionMode::IfFalse;
            return std::nullopt;
        }

        AnimatorGraphPanel* FindAnimatorGraphPanel()
        {
            if (!ImGuiManager::IsCreated())
                return nullptr;
            for (auto* panel : ImGuiManager::Get().GetImGuiPanels())
            {
                if (auto* anim = dynamic_cast<AnimatorGraphPanel*>(panel))
                    return anim;
            }
            return nullptr;
        }
    }

    struct AnimatorBridgeAccess
    {
        static bool IsBusy(const AnimatorGraphPanel& panel)
        {
            return panel.HasPendingResourceAction() ||
                ResourceEditorInterface::IsHistoryGestureActive() ||
                panel.m_Blend2DDraggingSampleIndex >= 0 ||
                panel.m_Blend2DDraggingTestCursor;
        }

        static Engine::AnimatorRuntimeState* GetPreviewRuntimeState(AnimatorGraphPanel& panel)
        {
            if (!panel.m_PreviewModelEntity || !panel.m_PreviewWidget.GetScene())
                return nullptr;
            auto& world = panel.m_PreviewWidget.GetRegistry();
            auto* anim = world.try_get<Engine::AnimatorComponent>(panel.m_PreviewModelEntity.GetEntityHandle());
            return anim ? &anim->runtimeState : nullptr;
        }

        static BridgeJsonObject BuildStateJson(AnimatorGraphPanel& panel)
        {
            BridgeJsonObject result;
            result["ok"] = BridgeJson::Bool(true);
            result["panelId"] = BridgeJson::String("Animator Graph");
            result["isOpen"] = BridgeJson::Bool(panel.IsOpen());
            result["targetResource"] = BridgeJson::String(Engine::Unicode::WideToUtf8(panel.GetTargetResource().wstring()));
            result["currentFilePath"] = BridgeJson::String(panel.m_CurrentFilePath);
            result["isDirty"] = BridgeJson::Bool(panel.HasUnsavedResourceChanges());
            result["canUndo"] = BridgeJson::Bool(panel.CanUndoDocument());
            result["canRedo"] = BridgeJson::Bool(panel.CanRedoDocument());
            result["showPreviewViewport"] = BridgeJson::Bool(panel.m_ShowPreviewViewport);
            result["selectedStateIndex"] = BridgeJson::Int(panel.m_SelectedStateIndex);
            result["selectedTransitionIndex"] = BridgeJson::Int(panel.m_SelectedTransitionIndex);

            const auto& sm = panel.m_StateMachine;
            result["hasDocument"] = BridgeJson::Bool(sm != nullptr);
            if (!sm)
                return result;

            result["defaultState"] = BridgeJson::String(sm->defaultState);
            result["stateCount"] = BridgeJson::Uint(sm->states.size());
            result["transitionCount"] = BridgeJson::Uint(sm->transitions.size());

            BridgeJsonArray statesJson;
            statesJson.reserve(sm->states.size());
            for (std::size_t i = 0; i < sm->states.size(); ++i)
            {
                const auto& st = sm->states[i];
                BridgeJsonObject item;
                item["index"] = BridgeJson::Uint(i);
                item["name"] = BridgeJson::String(st.name);
                item["playRate"] = MakeAnimNum(st.playRate);
                item["isLooping"] = BridgeJson::Bool(st.isLooping);
                item["isBlendTree"] = BridgeJson::Bool(st.isBlendTree);
                item["isBlendTree2D"] = BridgeJson::Bool(st.IsBlendTree2D());
                item["notifyCount"] = BridgeJson::Uint(st.notifies.size());
                if (const auto posIt = panel.m_NodePositions.find(st.name); posIt != panel.m_NodePositions.end())
                {
                    BridgeJsonArray pos;
                    pos.push_back(MakeAnimNum(posIt->second.x));
                    pos.push_back(MakeAnimNum(posIt->second.y));
                    item["position"] = BridgeJson::Array(std::move(pos));
                }
                statesJson.push_back(BridgeJson::Object(std::move(item)));
            }
            result["states"] = BridgeJson::Array(std::move(statesJson));

            BridgeJsonArray transitionsJson;
            transitionsJson.reserve(sm->transitions.size());
            for (std::size_t i = 0; i < sm->transitions.size(); ++i)
            {
                const auto& tr = sm->transitions[i];
                BridgeJsonObject item;
                item["index"] = BridgeJson::Uint(i);
                item["sourceState"] = BridgeJson::String(tr.sourceState);
                item["targetState"] = BridgeJson::String(tr.targetState);
                item["fromAnyState"] = BridgeJson::Bool(tr.fromAnyState);
                item["duration"] = MakeAnimNum(tr.duration);
                item["hasExitTime"] = BridgeJson::Bool(tr.hasExitTime);
                item["exitTime"] = MakeAnimNum(tr.exitTime);
                item["conditionCount"] = BridgeJson::Uint(tr.conditions.size());
                transitionsJson.push_back(BridgeJson::Object(std::move(item)));
            }
            result["transitions"] = BridgeJson::Array(std::move(transitionsJson));

            BridgeJsonArray paramsJson;
            std::vector<std::string> paramNames;
            paramNames.reserve(sm->defaultParameters.size());
            for (const auto& [name, _] : sm->defaultParameters)
                paramNames.push_back(name);
            std::sort(paramNames.begin(), paramNames.end());

            for (const auto& name : paramNames)
            {
                const auto& p = sm->defaultParameters.at(name);
                BridgeJsonObject item;
                item["name"] = BridgeJson::String(name);
                item["type"] = BridgeJson::String(ParamTypeToString(p.type));
                switch (p.type)
                {
                case Engine::EAnimatorParamType::Int:
                    item["defaultValue"] = BridgeJson::Int(p.intValue);
                    break;
                case Engine::EAnimatorParamType::Bool:
                case Engine::EAnimatorParamType::Trigger:
                    item["defaultValue"] = BridgeJson::Bool(p.boolValue);
                    break;
                case Engine::EAnimatorParamType::Float:
                default:
                    item["defaultValue"] = MakeAnimNum(p.floatValue);
                    break;
                }
                paramsJson.push_back(BridgeJson::Object(std::move(item)));
            }
            result["parameters"] = BridgeJson::Array(std::move(paramsJson));

            if (auto* rt = GetPreviewRuntimeState(panel))
            {
                BridgeJsonObject preview;
                preview["currentState"] = BridgeJson::String(rt->GetCurrentStateName());
                preview["stateTime"] = MakeAnimNum(rt->GetStateTime());
                preview["isTransitioning"] = BridgeJson::Bool(rt->IsTransitioning());
                preview["transitionTarget"] = BridgeJson::String(std::string(rt->GetTransitionTargetStateName()));
                preview["transitionProgress"] = MakeAnimNum(rt->GetTransitionProgress());
                result["previewRuntime"] = BridgeJson::Object(std::move(preview));
            }

            return result;
        }

        static int FindStateIndex(const Engine::AnimatorStateMachine& sm, const BridgeJsonObject& params, std::string_view nameKey = "stateName")
        {
            if (const auto name = BridgeJson::GetString(params, nameKey); name && !name->empty())
            {
                for (std::size_t i = 0; i < sm.states.size(); ++i)
                {
                    if (sm.states[i].name == *name)
                        return static_cast<int>(i);
                }
                return -1;
            }
            int idx = -1;
            if (TryGetAnimInt(params, "index", idx) && idx >= 0 && static_cast<std::size_t>(idx) < sm.states.size())
                return idx;
            return -1;
        }

        static void SyncEditorPositionsToStateMachine(AnimatorGraphPanel& panel)
        {
            if (!panel.m_StateMachine)
                return;
            panel.m_StateMachine->editorNodePositions.clear();
            for (const auto& [name, pos] : panel.m_NodePositions)
                panel.m_StateMachine->editorNodePositions[name] = { pos.x, pos.y };
        }

        static BridgeRpcResponse HandleEditGraph(AnimatorGraphPanel& panel, const BridgeJsonObject& params)
        {
            if (!panel.IsOpen() || !panel.m_StateMachine)
                return BridgeRpcResponse::Fail("PANEL_NOT_OPEN", "Animator Graph panel is not open with an active state machine.");
            if (IsBusy(panel))
                return BridgeRpcResponse::Fail("PANEL_BUSY", "Animator Graph panel has an active interactive drag or modal.");

            const auto actionOpt = BridgeJson::GetString(params, "action");
            if (!actionOpt)
                return BridgeRpcResponse::Fail("MISSING_FIELD", "animator.edit_graph requires 'action'.");

            const std::string action = Engine::ToLowerAscii(*actionOpt);
            auto& sm = *panel.m_StateMachine;

            if (action == "add_state")
            {
                ImVec2 pos(240.0f + static_cast<float>(sm.states.size() * 160), 150.0f);
                if (const auto* posVal = BridgeJson::Find(params, "position"))
                {
                    if (const auto* arr = posVal->get_if<BridgeJsonArray>(); arr && arr->size() >= 2)
                    {
                        if (const auto* x = (*arr)[0].get_if<double>()) pos.x = static_cast<float>(*x);
                        if (const auto* y = (*arr)[1].get_if<double>()) pos.y = static_cast<float>(*y);
                    }
                }

                std::string desiredName = BridgeJson::GetString(params, "name").value_or("");
                if (desiredName.empty())
                {
                    int suffix = static_cast<int>(sm.states.size()) + 1;
                    do
                    {
                        desiredName = "State_" + std::to_string(suffix++);
                    } while (sm.FindState(desiredName) != nullptr);
                }
                else if (sm.FindState(desiredName) != nullptr)
                {
                    return BridgeRpcResponse::Fail("DUPLICATE_STATE", "State '" + desiredName + "' already exists.");
                }

                Engine::AnimState state;
                state.name = desiredName;
                double rate = 1.0;
                if (TryGetAnimNum(params, "playRate", rate) && rate > 0.0)
                    state.playRate = static_cast<float>(rate);
                if (const auto loop = BridgeJson::GetBool(params, "isLooping"))
                    state.isLooping = *loop;

                sm.states.push_back(std::move(state));
                panel.m_NodePositions[desiredName] = pos;
                if (sm.defaultState.empty() || BridgeJson::GetBool(params, "makeDefault").value_or(false))
                    sm.defaultState = desiredName;

                panel.m_SelectedStateIndex = static_cast<int>(sm.states.size() - 1);
                panel.m_SelectedTransitionIndex = -1;
                panel.m_NeedNodePositionSync = true;
                SyncEditorPositionsToStateMachine(panel);
                panel.m_History.MarkEdited();
                (void)panel.CommitDocumentEdit();
                panel.SyncPreviewStateMachine();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "modify_state")
            {
                const int idx = FindStateIndex(sm, params);
                if (idx < 0)
                    return BridgeRpcResponse::Fail("STATE_NOT_FOUND", "Target state was not found (specify 'stateName' or 'index').");

                auto& state = sm.states[static_cast<std::size_t>(idx)];
                const std::string oldName = state.name;

                if (const auto newName = BridgeJson::GetString(params, "newName"); newName && !newName->empty() && *newName != oldName)
                {
                    if (sm.FindState(*newName) != nullptr)
                        return BridgeRpcResponse::Fail("DUPLICATE_STATE", "State '" + *newName + "' already exists.");

                    state.name = *newName;
                    if (sm.defaultState == oldName)
                        sm.defaultState = *newName;
                    for (auto& tr : sm.transitions)
                    {
                        if (tr.sourceState == oldName) tr.sourceState = *newName;
                        if (tr.targetState == oldName) tr.targetState = *newName;
                    }
                    if (const auto posNode = panel.m_NodePositions.extract(oldName); !posNode.empty())
                    {
                        panel.m_NodePositions[*newName] = posNode.mapped();
                    }
                }

                double rate = 1.0;
                if (TryGetAnimNum(params, "playRate", rate) && rate > 0.0)
                    state.playRate = static_cast<float>(rate);
                if (const auto loop = BridgeJson::GetBool(params, "isLooping"))
                    state.isLooping = *loop;
                if (BridgeJson::GetBool(params, "makeDefault").value_or(false))
                    sm.defaultState = state.name;

                if (const auto* posVal = BridgeJson::Find(params, "position"))
                {
                    if (const auto* arr = posVal->get_if<BridgeJsonArray>(); arr && arr->size() >= 2)
                    {
                        ImVec2 pos = panel.m_NodePositions[state.name];
                        if (const auto* x = (*arr)[0].get_if<double>()) pos.x = static_cast<float>(*x);
                        if (const auto* y = (*arr)[1].get_if<double>()) pos.y = static_cast<float>(*y);
                        panel.m_NodePositions[state.name] = pos;
                    }
                }

                panel.m_SelectedStateIndex = idx;
                panel.m_NeedNodePositionSync = true;
                SyncEditorPositionsToStateMachine(panel);
                panel.m_History.MarkEdited();
                (void)panel.CommitDocumentEdit();
                panel.SyncPreviewStateMachine();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "remove_state")
            {
                const int idx = FindStateIndex(sm, params);
                if (idx < 0)
                    return BridgeRpcResponse::Fail("STATE_NOT_FOUND", "Target state was not found.");

                panel.m_SelectedStateIndex = idx;
                panel.m_SelectedTransitionIndex = -1;
                panel.DeleteSelection();
                SyncEditorPositionsToStateMachine(panel);
                (void)panel.CommitDocumentEdit();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "add_transition")
            {
                const auto targetState = BridgeJson::GetString(params, "targetState");
                if (!targetState || targetState->empty() || !sm.FindState(*targetState))
                    return BridgeRpcResponse::Fail("STATE_NOT_FOUND", "add_transition requires an existing 'targetState'.");

                const bool fromAny = BridgeJson::GetBool(params, "fromAnyState").value_or(false);
                std::string sourceState = BridgeJson::GetString(params, "sourceState").value_or("");
                if (!fromAny && (sourceState.empty() || !sm.FindState(sourceState)))
                    return BridgeRpcResponse::Fail("STATE_NOT_FOUND", "add_transition requires an existing 'sourceState' unless fromAnyState is true.");

                Engine::AnimTransition tr;
                tr.fromAnyState = fromAny;
                tr.sourceState = fromAny ? std::string{} : sourceState;
                tr.targetState = *targetState;

                double duration = 0.25;
                if (TryGetAnimNum(params, "duration", duration) && duration >= 0.0)
                    tr.duration = static_cast<float>(duration);
                if (const auto hasExit = BridgeJson::GetBool(params, "hasExitTime"))
                    tr.hasExitTime = *hasExit;
                double exitTime = 0.9;
                if (TryGetAnimNum(params, "exitTime", exitTime))
                    tr.exitTime = static_cast<float>(std::clamp(exitTime, 0.0, 1.0));

                if (const auto paramName = BridgeJson::GetString(params, "parameterName"); paramName && !paramName->empty())
                {
                    Engine::TransitionCondition cond;
                    cond.parameterName = *paramName;
                    if (const auto modeStr = BridgeJson::GetString(params, "conditionMode"))
                    {
                        const auto parsedMode = ParseConditionMode(*modeStr);
                        if (!parsedMode)
                            return BridgeRpcResponse::Fail("INVALID_PARAM", "Invalid conditionMode: " + *modeStr);
                        cond.mode = *parsedMode;
                    }
                    double threshold = 0.0;
                    if (TryGetAnimNum(params, "threshold", threshold))
                        cond.threshold = static_cast<float>(threshold);
                    tr.conditions.push_back(std::move(cond));
                }

                sm.transitions.push_back(std::move(tr));
                panel.m_SelectedTransitionIndex = static_cast<int>(sm.transitions.size() - 1);
                panel.m_SelectedStateIndex = -1;
                panel.m_History.MarkEdited();
                (void)panel.CommitDocumentEdit();
                panel.SyncPreviewStateMachine();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "remove_transition")
            {
                int idx = -1;
                if (!TryGetAnimInt(params, "index", idx) || idx < 0 || static_cast<std::size_t>(idx) >= sm.transitions.size())
                    return BridgeRpcResponse::Fail("OUT_OF_RANGE", "Transition index is out of range.");

                panel.m_SelectedTransitionIndex = idx;
                panel.m_SelectedStateIndex = -1;
                panel.DeleteSelection();
                (void)panel.CommitDocumentEdit();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            if (action == "set_parameter_default")
            {
                const auto name = BridgeJson::GetString(params, "name");
                if (!name || name->empty())
                    return BridgeRpcResponse::Fail("MISSING_FIELD", "set_parameter_default requires non-empty 'name'.");

                Engine::AnimatorParameter param{};
                if (const auto existing = sm.defaultParameters.find(*name); existing != sm.defaultParameters.end())
                    param = existing->second;

                if (const auto typeStr = BridgeJson::GetString(params, "paramType"))
                {
                    const auto parsed = ParseParamType(*typeStr);
                    if (!parsed)
                        return BridgeRpcResponse::Fail("INVALID_PARAM", "Invalid paramType: " + *typeStr);
                    param.type = *parsed;
                }

                switch (param.type)
                {
                case Engine::EAnimatorParamType::Int:
                {
                    int iv = 0;
                    if (TryGetAnimInt(params, "value", iv))
                        param.intValue = iv;
                    break;
                }
                case Engine::EAnimatorParamType::Bool:
                case Engine::EAnimatorParamType::Trigger:
                {
                    if (const auto bv = BridgeJson::GetBool(params, "value"))
                        param.boolValue = *bv;
                    break;
                }
                case Engine::EAnimatorParamType::Float:
                default:
                {
                    double fv = 0.0;
                    if (TryGetAnimNum(params, "value", fv))
                        param.floatValue = static_cast<float>(fv);
                    break;
                }
                }

                sm.defaultParameters[*name] = param;
                panel.m_History.MarkEdited();
                (void)panel.CommitDocumentEdit();
                panel.SyncPreviewStateMachine();
                return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
            }

            return BridgeRpcResponse::Fail("INVALID_ACTION", "Unsupported animator.edit_graph action: " + *actionOpt);
        }

        static BridgeRpcResponse HandlePreviewControl(AnimatorGraphPanel& panel, const BridgeJsonObject& params)
        {
            if (!panel.IsOpen() || !panel.m_StateMachine)
                return BridgeRpcResponse::Fail("PANEL_NOT_OPEN", "Animator Graph panel is not open with an active state machine.");

            auto* rt = GetPreviewRuntimeState(panel);
            if (!rt)
                return BridgeRpcResponse::Fail("PREVIEW_UNAVAILABLE", "Animator Graph 3D preview entity does not have an active runtime state.");

            if (BridgeJson::GetBool(params, "reset").value_or(false))
                rt->Reset();

            if (const auto paramName = BridgeJson::GetString(params, "name"); paramName && !paramName->empty())
            {
                if (BridgeJson::GetBool(params, "trigger").value_or(false))
                {
                    rt->SetTrigger(*paramName);
                }
                else if (const auto bv = BridgeJson::GetBool(params, "value"))
                {
                    rt->SetBool(*paramName, *bv);
                }
                else
                {
                    const auto it = panel.m_StateMachine->defaultParameters.find(*paramName);
                    if (it != panel.m_StateMachine->defaultParameters.end() && it->second.type == Engine::EAnimatorParamType::Int)
                    {
                        int iv = 0;
                        if (TryGetAnimInt(params, "value", iv))
                            rt->SetInt(*paramName, iv);
                    }
                    else
                    {
                        double fv = 0.0;
                        if (TryGetAnimNum(params, "value", fv))
                            rt->SetFloat(*paramName, static_cast<float>(fv));
                    }
                }
            }

            double stepDt = 0.0;
            if (TryGetAnimNum(params, "stepDt", stepDt) && stepDt > 0.0)
            {
                const int steps = std::clamp(static_cast<int>(std::ceil(stepDt / (1.0 / 60.0))), 1, 600);
                const float dtPerStep = static_cast<float>(stepDt / static_cast<double>(steps));
                for (int i = 0; i < steps; ++i)
                    panel.UpdatePreview(dtPerStep);
            }

            return BridgeRpcResponse::Ok(BridgeJson::Object(BuildStateJson(panel)));
        }
    };

    namespace
    {
        EditorBridgeCommandDescriptor MakeAnimatorCommand(
            const char* method,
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
            desc.TargetPanelId = L"Animator Graph";
            desc.Origin = EBridgeCommandOrigin::Core;
            desc.ReadOnly = readOnly;
            desc.SupportsUndo = supportsUndo;
            desc.Handler = std::move(handler);
            return desc;
        }

        const ScopedEditorBridgeCommandRegistrar s_AnimatorGetStateCmd(MakeAnimatorCommand(
            "animator.get_state",
            "Inspect live Animator Graph panel states, transitions, parameters, node positions, dirty/undo flags, and 3D preview runtime state.",
            R"({"type":"object"})",
            true,
            false,
            [](const EditorBridgeCommandContext&, const BridgeJsonObject&) -> BridgeRpcResponse
            {
                auto* panel = FindAnimatorGraphPanel();
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Animator Graph panel is not registered.");
                return BridgeRpcResponse::Ok(BridgeJson::Object(AnimatorBridgeAccess::BuildStateJson(*panel)));
            }));

        const ScopedEditorBridgeCommandRegistrar s_AnimatorEditGraphCmd(MakeAnimatorCommand(
            "animator.edit_graph",
            "Add, modify, or delete Animator Graph states, transitions, and default parameters with atomic DocumentSnapshot Undo/Redo.",
            R"({"type":"object","required":["action"],"properties":{"action":{"type":"string","enum":["add_state","modify_state","remove_state","add_transition","remove_transition","set_parameter_default"]},"name":{"type":"string"},"stateName":{"type":"string"},"newName":{"type":"string"},"index":{"type":"integer","minimum":0},"position":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"playRate":{"type":"number","exclusiveMinimum":0},"isLooping":{"type":"boolean"},"makeDefault":{"type":"boolean"},"sourceState":{"type":"string"},"targetState":{"type":"string"},"fromAnyState":{"type":"boolean"},"duration":{"type":"number","minimum":0},"hasExitTime":{"type":"boolean"},"exitTime":{"type":"number","minimum":0,"maximum":1},"parameterName":{"type":"string"},"conditionMode":{"type":"string","enum":["Greater","Less","Equal","NotEqual","IfTrue","IfFalse"]},"threshold":{"type":"number"},"paramType":{"type":"string","enum":["Float","Int","Bool","Trigger"]},"value":{}}})",
            false,
            true,
            [](const EditorBridgeCommandContext&, const BridgeJsonObject& params) -> BridgeRpcResponse
            {
                auto* panel = FindAnimatorGraphPanel();
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Animator Graph panel is not registered.");
                return AnimatorBridgeAccess::HandleEditGraph(*panel, params);
            }));

        const ScopedEditorBridgeCommandRegistrar s_AnimatorPreviewCmd(MakeAnimatorCommand(
            "animator.preview_control",
            "Drive live Animator Graph 3D preview runtime parameters, triggers, reset, and time stepping without dirtying the asset.",
            R"({"type":"object","properties":{"reset":{"type":"boolean"},"name":{"type":"string","description":"Preview parameter name to update."},"value":{"description":"Float, integer, or boolean parameter value."},"trigger":{"type":"boolean","description":"Fire trigger parameter when true."},"stepDt":{"type":"number","minimum":0,"description":"Optional simulation duration in seconds to step the 3D preview."}}})",
            false,
            false,
            [](const EditorBridgeCommandContext&, const BridgeJsonObject& params) -> BridgeRpcResponse
            {
                auto* panel = FindAnimatorGraphPanel();
                if (!panel)
                    return BridgeRpcResponse::Fail("PANEL_NOT_FOUND", "Animator Graph panel is not registered.");
                return AnimatorBridgeAccess::HandlePreviewControl(*panel, params);
            }));
    }
}
#endif
