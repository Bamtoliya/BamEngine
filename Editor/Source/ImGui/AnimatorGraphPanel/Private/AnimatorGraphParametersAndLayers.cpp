#include "AnimatorGraphPanel.h"
#include "AnimatorComponent.h"
#include "BoneNamePicker.h"
#include "EditorUI.h"
#include "Entity.h"
#include "HierarchyComponent.h"
#include "IconsFontAwesome7.h"
#include "Model.h"
#include "PIEManager.h"
#include "ResourcePicker.h"
#include "Scene.h"
#include "SceneManager.h"
#include "SelectionManager.h"
#include "Skeleton.h"
#include <imgui_stdlib.h>
#include <algorithm>

namespace
{
	bool DrawLayerMaskRootBone(Engine::BoneMask& mask, const Engine::ResourceHandle<Engine::Model>& previewModel)
	{
		const auto* model = previewModel.Get();
		const auto skeletonHandle = model ? model->GetSkeleton() : Engine::ResourceHandle<Engine::Skeleton>();
		const Engine::Skeleton* skeleton = skeletonHandle.IsValid() ? skeletonHandle.Get() : nullptr;

		std::string name = Engine::Unicode::WideToUtf8(mask.rootBoneName);
		ImGui::SetNextItemWidth(-FLT_MIN);
		const bool edited = skeleton ? Editor::DrawBoneNameCombo("##LayerMaskRootBone", name, skeleton)
			: ImGui::InputText("##LayerMaskRootBone", &name);
		if (edited) mask.rootBoneName = Engine::Unicode::Utf8ToWide(name);
		return edited;
	}
}

void AnimatorGraphPanel::DrawParametersTab()
{
	if (!m_StateMachine) return;

	DrawPreviewParameters();
	ImGui::Separator();

	using ParamType = Engine::EAnimatorParamType;
	auto& parameters = m_StateMachine->defaultParameters;

	ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f),
		"%s", LOCAL_CSTR("AnimatorGraph.DefaultParameters"));
	EditorUI::SameLineIfFits(EditorUI::GetIconButtonSize(ICON_FA_PLUS, true).x);

	if (EditorUI::SmallIconButton("AddParameter", ICON_FA_PLUS, "EditorCommon.Add")) ImGui::OpenPopup("AddParamPopup");

	if (ImGui::BeginPopup("AddParamPopup"))
	{
		const auto addParameter = [&](const char* prefix, ParamType type)
			{
				size_t index = parameters.size();
				std::string name;
				do
				{
					name = prefix + std::to_string(index++);
				} while (parameters.contains(name));

				Engine::AnimatorParameter parameter{};
				parameter.type = type;
				parameters.emplace(name, parameter);
				m_History.MarkEdited();
			};

		if (ImGui::MenuItem(LOCAL_CSTR("AnimatorGraph.ParamFloat")))
			addParameter("NewFloat", ParamType::Float);
		if (ImGui::MenuItem(LOCAL_CSTR("AnimatorGraph.ParamInt")))
			addParameter("NewInt", ParamType::Int);
		if (ImGui::MenuItem(LOCAL_CSTR("AnimatorGraph.ParamBool")))
			addParameter("NewBool", ParamType::Bool);
		if (ImGui::MenuItem(LOCAL_CSTR("Animator.Trigger")))
			addParameter("NewTrigger", ParamType::Trigger);

		ImGui::EndPopup();
	}

	ImGui::Separator();
	// 표준 검색 바 (EditorUI::DrawSearchBar) 도입
	EditorUI::DrawSearchBar("AnimParamSearch", m_ParameterSearch, sizeof(m_ParameterSearch), "AnimatorGraph.SearchParameters");
	ImGui::Spacing();
	const std::string filterLower = Engine::ToLowerStr(m_ParameterSearch);
	std::optional<std::string> toRename;
	std::string toDelete;
	for (auto& [paramName, paramData] : parameters)
	{
		// 파라미터 이름 검색 필터링
		if (!filterLower.empty() && Engine::ToLowerStr(paramName).find(filterLower) == std::string::npos)
			continue;
		ImGui::PushID(paramName.c_str());

		if (EditorUI::SmallIconButton("RenameParameter", ICON_FA_PEN, "EditorCommon.Rename"))
		{
			m_ParameterRenameDraft = paramName;
			ImGui::OpenPopup("RenameParameter");
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", LOCAL_CSTR("EditorCommon.Rename"));

		ImGui::SameLine();
		if (EditorUI::SmallIconButton("DeleteParameter", ICON_FA_TRASH, "EditorCommon.Delete"))
			toDelete = paramName;

		ImGui::SameLine();
		ImGui::TextUnformatted(paramName.c_str());

		ImGui::SetNextItemWidth(-1.0f);
		switch (paramData.type)
		{
		case ParamType::Float:
			if (ImGui::DragFloat("##Val", &paramData.floatValue, 0.05f)) m_History.MarkEdited();
			break;
		case ParamType::Int:
			if (ImGui::DragInt("##Val", &paramData.intValue)) m_History.MarkEdited();
			break;
		case ParamType::Bool:
		case ParamType::Trigger:
			if (ImGui::Checkbox("##Val", &paramData.boolValue)) m_History.MarkEdited();
			break;
		}

		if (ImGui::BeginPopup("RenameParameter"))
		{
			ImGui::TextUnformatted(LOCAL_CSTR("EditorCommon.Rename"));
			if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
			ImGui::InputText("##ParameterName", &m_ParameterRenameDraft);

			const bool changed = m_ParameterRenameDraft != paramName;
			const bool blank = m_ParameterRenameDraft.find_first_not_of(" \t\r\n") == std::string::npos;
			const bool duplicate = changed && parameters.contains(m_ParameterRenameDraft);

			if (blank || duplicate)
				ImGui::TextWrapped("%s", LOCAL_CSTR("AnimatorGraph.ParameterNameInvalid"));

			const EditorUI::DialogAction actions[] = {
				{ "EditorCommon.Cancel" }, { "EditorCommon.Rename", changed && !blank && !duplicate }
			};
			const int action = EditorUI::DialogButtonBar("RenameActions", actions, IM_ARRAYSIZE(actions));
			if (action == 1)
			{
				toRename = paramName;
				ImGui::CloseCurrentPopup();
			}
			if (action == 0)
				ImGui::CloseCurrentPopup();

			ImGui::EndPopup();
		}

		ImGui::PopID();
		ImGui::Spacing();
	}

	if (!toDelete.empty())
	{
		parameters.erase(toDelete);
		m_History.MarkEdited();
	}

	if (toRename)
		RenameParameter(*toRename, m_ParameterRenameDraft);
}

void AnimatorGraphPanel::RenameParameter(const std::string& oldName, const std::string& newName)
{
	auto& defaults = m_StateMachine->defaultParameters;
	const auto oldEntry = defaults.find(oldName);
	if (oldEntry == defaults.end()) return;

	const auto definition = oldEntry->second;
	if (!defaults.try_emplace(newName, definition).second) return;
	defaults.erase(oldName);

	for (auto& state : m_StateMachine->states)
	{
		if (state.blendTree.parameterName == oldName)
			state.blendTree.parameterName = newName;
		if (state.blendTree2D.parameterX == oldName)
			state.blendTree2D.parameterX = newName;
		if (state.blendTree2D.parameterY == oldName)
			state.blendTree2D.parameterY = newName;
	}

	const auto renameConditions = [&](std::vector<Engine::TransitionCondition>& conditions)
		{
			for (auto& condition : conditions)
			{
				if (condition.parameterName == oldName)
					condition.parameterName = newName;
			}
		};

	for (auto& transition : m_StateMachine->transitions)
	{
		renameConditions(transition.conditions);
		for (auto& group : transition.conditionGroups)
			renameConditions(group.conditions);
	}

	if (m_PreviewModelEntity && m_PreviewWidget.GetScene())
	{
		auto& world = m_PreviewWidget.GetRegistry();
		const auto entity = m_PreviewModelEntity->GetEntityHandle();
		auto* animator = world.try_get<Engine::AnimatorComponent>(entity);

		if (animator && animator->runtimeState.GetStateMachine() == m_StateMachine)
		{
			auto& values = animator->runtimeState.GetParameters().GetAll();
			const auto oldValue = values.find(oldName);
			if (oldValue != values.end())
			{
				const auto currentValue = oldValue->second;
				values.insert_or_assign(newName, currentValue);
				values.erase(oldName);
			}
		}
	}

	m_History.MarkEdited();
}

void AnimatorGraphPanel::DrawLayersTab()
{
	Engine::AnimatorComponent* targetAnimator = nullptr;
	const bool isPIE = PIEManager::IsCreated() && (PIEManager::Get().IsPlaying() || PIEManager::Get().IsPaused());
	if (isPIE)
	{
		auto* scene = Engine::SceneManager::Get().GetCurrentScene();
		const auto* selected = SelectionManager::Get().GetPrimarySelectedEntity();
		if (scene && selected && selected->GetScene() == scene)
		{
			auto& world = scene->GetRegistry();
			auto entity = selected->GetEntityHandle();
			while (entity != entt::null && world.valid(entity))
			{
				if (auto* anim = world.try_get<Engine::AnimatorComponent>(entity))
				{
					targetAnimator = anim;
					break;
				}
				const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(entity);
				entity = hierarchy ? hierarchy->parent : entt::null;
			}
		}

		if (!targetAnimator && scene)
		{
			auto& world = scene->GetRegistry();
			for (auto [entity, anim] : world.view<Engine::AnimatorComponent>().each())
			{
				if ((!m_CurrentFilePath.empty() && anim.controllerPath == m_CurrentFilePath) ||
					(anim.runtimeState.HasStateMachine() && anim.runtimeState.GetStateMachine() == m_StateMachine))
				{
					targetAnimator = &anim;
					break;
				}
			}
		}
	}

	if (!targetAnimator && m_PreviewModelEntity && m_PreviewWidget.GetScene())
	{
		auto& world = m_PreviewWidget.GetRegistry();
		targetAnimator = world.try_get<Engine::AnimatorComponent>(m_PreviewModelEntity->GetEntityHandle());
	}

	ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", LOCAL_CSTR("PROP_ANIMATOR_LAYERS"));

	if (!targetAnimator)
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("AnimatorGraph.PreviewUnavailable"));
		return;
	}

	ImGui::PushID("AnimatorLayersTab");

	// Base Layer
	if (ImGui::CollapsingHeader(LOCAL_LABEL("AnimatorGraph.BaseLayer").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("AnimatorGraph.BaseLayerWeight"));
		ImGui::TextDisabled("%s", LOCAL_CSTR("AnimatorGraph.BaseLayerMask"));
	}

	// Additional Layers
	int toDeleteIndex = -1;
	for (size_t i = 0; i < targetAnimator->layers.size(); ++i)
	{
		auto& layer = targetAnimator->layers[i];
		ImGui::PushID(static_cast<int>(i));

		std::string headerTitle = layer.name.empty() ? ("Layer " + std::to_string(i + 1)) : layer.name;
		headerTitle += " (" + std::to_string(static_cast<int>(layer.weight * 100.0f)) + "%)###LayerHeader";

		if (ImGui::CollapsingHeader(headerTitle.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		{
			if (EditorUI::BeginPropertyTable("LayerPropertyFields", EditorUI::InspectorPropertyTableStyle()))
			{
				EditorUI::PropertyRow("EditorCommon.Name");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::InputText("##LayerName", &layer.name);
				EditorUI::PropertyRow("AnimatorGraph.Weight");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::SliderFloat("##LayerWeight", &layer.weight, 0.0f, 1.0f, "%.2f");
				EditorUI::PropertyRow("AnimatorGraph.MaskRootBone");
				DrawLayerMaskRootBone(layer.mask, m_PreviewModel);
				EditorUI::EndPropertyTable();
			}
			ImGui::Checkbox(LOCAL_LABEL("AnimatorGraph.RecursiveChildren").c_str(), &layer.mask.includeChildren);
			if (!layer.mask.boneWeights.empty())
			{
				ImGui::TextDisabled("%s", LOCAL_FMT("AnimatorGraph.EvaluatedBones", layer.mask.boneWeights.size()).c_str());
			}

			auto clip = layer.clip;
			if (DrawInspectorResourcePicker(clip, true))
			{
				layer.clip = clip;
			}

			if (EditorUI::BeginPropertyTable("LayerPlaybackFields", EditorUI::InspectorPropertyTableStyle()))
			{
				EditorUI::PropertyRow("AnimatorGraph.PlayRate");
				ImGui::SetNextItemWidth(-FLT_MIN);
				ImGui::DragFloat("##LayerPlayRate", &layer.playRate, 0.05f, 0.1f, 5.0f);
				EditorUI::EndPropertyTable();
			}
			ImGui::Checkbox(LOCAL_LABEL("AnimatorGraph.Looping").c_str(), &layer.isLooping);
			ImGui::SameLine();
			ImGui::Checkbox(LOCAL_LABEL("AnimatorGraph.Playing").c_str(), &layer.isPlaying);

			if (ImGui::Button(LOCAL_CSTR("AnimatorGraph.RestartLayer")))
			{
				layer.isPlaying = true;
				layer.currentTime = 0.0f;
			}
			ImGui::SameLine();
			if (ImGui::Button(LOCAL_CSTR("EditorCommon.Delete")))
			{
				toDeleteIndex = static_cast<int>(i);
			}
		}
		ImGui::PopID();
	}

	if (toDeleteIndex >= 0 && toDeleteIndex < static_cast<int>(targetAnimator->layers.size()))
	{
		targetAnimator->layers.erase(targetAnimator->layers.begin() + toDeleteIndex);
	}

	ImGui::Spacing();
	if (ImGui::Button(LOCAL_CSTR("EditorCommon.Add")))
	{
		targetAnimator->layers.push_back(Engine::AnimatorLayer{
			"UpperBody",
			1.0f,
			Engine::BoneMask{ L"Spine", true },
			{},
			1.0f,
			true,
			true,
			0.0f
		});
	}

	ImGui::PopID();
}

void AnimatorGraphPanel::DrawPreviewParameters()
{
	bool isPIE = false;
	if (PIEManager::IsCreated())
	{
		auto& pie = PIEManager::Get();
		isPIE = pie.IsPlaying() || pie.IsPaused();
	}

	ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f),
		"%s", isPIE ? "[PIE Live Parameters]" : LOCAL_CSTR("AnimatorGraph.PreviewParameters"));

	Engine::AnimatorRuntimeState* activeRuntime = nullptr;
	Engine::AnimatorComponent* activeAnimator = nullptr;

	if (isPIE)
	{
		auto* scene = Engine::SceneManager::Get().GetCurrentScene();
		const auto* selected = SelectionManager::Get().GetPrimarySelectedEntity();
		if (scene && selected && selected->GetScene() == scene)
		{
			auto& world = scene->GetRegistry();
			auto entity = selected->GetEntityHandle();
			while (entity != entt::null && world.valid(entity))
			{
				if (auto* anim = world.try_get<Engine::AnimatorComponent>(entity))
				{
					if (anim->runtimeState.HasStateMachine())
					{
						activeRuntime = &anim->runtimeState;
						activeAnimator = anim;
						break;
					}
				}
				const auto* hierarchy = world.try_get<Engine::HierarchyComponent>(entity);
				entity = hierarchy ? hierarchy->parent : entt::null;
			}
		}

		if (!activeRuntime && scene)
		{
			auto& world = scene->GetRegistry();
			for (auto [entity, anim] : world.view<Engine::AnimatorComponent>().each())
			{
				if (anim.runtimeState.HasStateMachine() &&
					((!m_CurrentFilePath.empty() && anim.controllerPath == m_CurrentFilePath) ||
					 anim.runtimeState.GetStateMachine() == m_StateMachine))
				{
					activeRuntime = &anim.runtimeState;
					activeAnimator = &anim;
					break;
				}
			}
		}
	}
	else if (m_ShowPreviewViewport && m_PreviewWidget.GetScene() && m_PreviewModelEntity)
	{
		auto& world = m_PreviewWidget.GetRegistry();
		const auto entity = m_PreviewModelEntity->GetEntityHandle();
		auto* animator = world.valid(entity) ? world.try_get<Engine::AnimatorComponent>(entity) : nullptr;
		if (animator && animator->runtimeState.GetStateMachine() == m_StateMachine)
		{
			activeRuntime = &animator->runtimeState;
			activeAnimator = animator;
		}
	}

	if (!m_StateMachine || !activeRuntime || !activeAnimator)
	{
		ImGui::TextDisabled("%s", LOCAL_CSTR("AnimatorGraph.PreviewUnavailable"));
		return;
	}

	auto& runtime = *activeRuntime;
	auto* animator = activeAnimator;

	ImGui::PushID("PreviewParameters");
	const auto& defaultState = m_StateMachine->defaultState;
	const bool canRestart = !defaultState.empty() && m_StateMachine->FindState(defaultState) != nullptr;

	if (!isPIE)
	{
		ImGui::BeginDisabled(!canRestart);
		if (ImGui::Button(LOCAL_LABEL("AnimatorGraph.PreviewRestart").c_str()))
			SyncPreviewStateMachine();
		ImGui::EndDisabled();

		if (!canRestart && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", LOCAL_CSTR("AnimatorGraph.PreviewRestartNeedsEntry"));
	}

	const auto& currentState = runtime.GetCurrentStateName();
	const auto targetState = runtime.GetTransitionTargetStateName();

	if (!animator->isPlaying)
	{
		ImGui::TextWrapped("%s", LOCAL_CSTR("AnimatorGraph.PreviewPlaybackPaused"));
	}
	else if (currentState.empty() || !m_StateMachine->FindState(currentState))
	{
		ImGui::TextWrapped("%s", LOCAL_CSTR("AnimatorGraph.PreviewStateMissing"));
	}
	else if (!targetState.empty())
	{
		const float percent = std::clamp(runtime.GetTransitionProgress(), 0.0f, 1.0f) * 100.0f;
		const auto status = LOCAL_FMT("AnimatorGraph.PreviewTransitionStatus", currentState, targetState, percent);
		ImGui::TextWrapped("%s", status.c_str());
	}
	else
	{
		ImGui::TextWrapped("%s", LOCAL_FMT("AnimatorGraph.PreviewCurrentState", currentState).c_str());
	}

	for (const auto& [name, parameter] : runtime.GetParameters().GetAll())
	{
		ImGui::PushID(name.c_str());
		ImGui::TextUnformatted(name.c_str());
		ImGui::SetNextItemWidth(-1.0f);

		switch (parameter.type)
		{
		case Engine::EAnimatorParamType::Float:
		{
			float value = parameter.floatValue;
			if (ImGui::DragFloat("##Value", &value, 0.05f))
				runtime.SetFloat(name, value);
			break;
		}
		case Engine::EAnimatorParamType::Int:
		{
			int32 value = parameter.intValue;
			if (ImGui::DragInt("##Value", &value))
				runtime.SetInt(name, value);
			break;
		}
		case Engine::EAnimatorParamType::Bool:
		{
			bool value = parameter.boolValue;
			if (ImGui::Checkbox("##Value", &value))
				runtime.SetBool(name, value);
			break;
		}
		case Engine::EAnimatorParamType::Trigger:
		{
			const std::string label = LOCAL("Animator.Trigger") + "###FireTrigger";
			if (ImGui::Button(label.c_str()))
				runtime.SetTrigger(name);
			break;
		}
		}

		ImGui::PopID();
		ImGui::Spacing();
	}
	ImGui::PopID();
}
