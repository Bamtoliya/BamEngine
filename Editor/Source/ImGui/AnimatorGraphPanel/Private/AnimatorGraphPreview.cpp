#include "AnimatorGraphPanel.h"
#include "AnimatorComponent.h"
#include "ComponentEnable.h"
#include "EditorAssetFactory.h"
#include "EditorSettings.h"
#include "Entity.h"
#include "MaterialInterface.h"
#include "Model.h"
#include "ModelInstance.h"
#include "NotificationManager.h"
#include "ResourceManager.h"
#include "ResourcePicker.h"
#include "Scene.h"
#include <imgui_node_editor.h>

namespace ed = ax::NodeEditor;

void AnimatorGraphPanel::RequestNew()
{
	RunWithDiscardConfirmation([this] { ExecuteNew(); m_NewDocument = true; }, true);
}

void AnimatorGraphPanel::RequestOpen()
{
	RunWithDiscardConfirmation([this] { OpenDocument(); }, true);
}

void AnimatorGraphPanel::ExecuteNew()
{
	m_StateMachine = std::make_shared<Engine::AnimatorStateMachine>(AssetFactory::MakeDefaultAnimatorController());
	m_CurrentFilePath.clear();
	m_TargetResourcePath.clear();
	m_SelectedStateIndex = -1;
	m_SelectedTransitionIndex = -1;
	m_ConnectingSourceIndex = -1;
	ResetHistoryFromStateMachine();
	m_NeedNavigateToContent = true;
	m_NeedNodePositionSync = true;
	SyncPreviewStateMachine();
}

void AnimatorGraphPanel::ReleaseResourceDocument()
{
	m_PendingPreviewModel.reset();
	ReplacePreviewModel({});
	m_CurrentFilePath.clear();
	m_TargetResourcePath.clear();
	m_NodePositions.clear();
	m_SelectedStateIndex = -1;
	m_SelectedTransitionIndex = -1;
	m_ConnectingSourceIndex = -1;
	m_ParameterRenameDraft.clear();
	m_StateRenameDraft.clear();
	m_History.Clear();
	m_NewDocument = false;
	if (m_EditorContext)
	{
		if (ed::GetCurrentEditor() == m_EditorContext) ed::SetCurrentEditor(nullptr);
		ed::DestroyEditor(m_EditorContext);
		m_EditorContext = nullptr;
	}
	ExecuteNew();
}

void AnimatorGraphPanel::InitializePreview()
{
	m_PreviewWidget.Initialize(L"AnimGraphPreview", 260, 240, true);
}

bool AnimatorGraphPanel::ReplacePreviewModel(const Engine::ResourceHandle<Engine::Model>& requested)
{
	auto* scene = m_PreviewWidget.GetScene();
	if (!scene) return false;

	Engine::Entity* replacement = nullptr;
	if (requested != Engine::ResourceHandle<Engine::Model>{})
	{
		const auto* model = requested.Get();
		if (!model || !model->GetSkeleton().IsValid())
		{
			EDITOR_LOG_ERROR("Animator preview requires a model with a loaded skeleton.");
			return false;
		}

		auto& manager = Engine::ResourceManager::Get();
		const Engine::ResourceHandle<Engine::MaterialInterface> material(
			manager.LoadFile(Editor::AssetFactory::SkinningMaterialUri));

		const auto result = Engine::ModelInstance::Instantiate(*scene, *model, material, replacement);
		if (result != Engine::EResult::Success)
		{
			EDITOR_LOG_ERROR("Failed to instantiate animator preview model: {}", ResultToString(result));
			return false;
		}
	}

	if (m_PreviewModelEntity && !scene->DestroyEntity(*m_PreviewModelEntity))
	{
		EDITOR_LOG_ERROR("Failed to remove the current animator preview model.");
		if (replacement && !scene->DestroyEntity(*replacement))
		{
			EDITOR_LOG_ERROR("Failed to roll back the replacement animator preview model.");
		}
		return false;
	}

	m_PreviewModel = requested;
	m_PreviewModelEntity = replacement;
	SyncPreviewStateMachine();
	return true;
}

void AnimatorGraphPanel::SyncPreviewStateMachine()
{
	if (!m_PreviewModelEntity || !m_StateMachine) return;
	auto* animator = m_PreviewWidget.GetRegistry().try_get<Engine::AnimatorComponent>(m_PreviewModelEntity->GetEntityHandle());
	if (animator)
	{
		animator->runtimeState.BindStateMachine(m_StateMachine);
		animator->isPlaying = true;
	}
}

void AnimatorGraphPanel::UpdatePreview(f32 dt)
{
	if (!m_ShowPreviewViewport || !m_PreviewWidget.GetScene()) return;

	if (m_PendingPreviewModel)
	{
		auto requested = std::move(*m_PendingPreviewModel);
		m_PendingPreviewModel.reset();

		if (!ReplacePreviewModel(requested))
		{
			NotificationManager::Get().AddNotification(LOCAL("AnimatorGraph.Title"),
				LOCAL("AnimatorGraph.PreviewModelChangeFailed"), ELogLevel::Warn);
		}
	}

	if (m_PreviewModelEntity && m_StateMachine)
	{
		auto& world = m_PreviewWidget.GetRegistry();
		const auto entity = m_PreviewModelEntity->GetEntityHandle();
		auto* animator = Engine::TryGetEnabledComponent<Engine::AnimatorComponent>(world, entity);

		if (animator)
		{
			auto& runtime = animator->runtimeState;
			if (runtime.GetStateMachine() != m_StateMachine)
			{
				runtime.BindStateMachine(m_StateMachine);
			}

			const auto& defaults = m_StateMachine->defaultParameters;
			auto& parameters = runtime.GetParameters().GetAll();

			std::erase_if(parameters, [&](const auto& entry)
				{
					return !defaults.contains(entry.first);
				});

			for (const auto& [name, definition] : defaults)
			{
				auto [it, inserted] = parameters.try_emplace(name, definition);
				if (!inserted && it->second.type != definition.type)
				{
					it->second = definition;
				}
			}
		}
	}

	m_PreviewWidget.BeginFrame(dt);
	m_PreviewWidget.Submit(dt);
}

void AnimatorGraphPanel::DrawPreviewSection(float width, float height)
{
	ImGui::TextUnformatted(LOCAL_CSTR("AnimatorGraph.PreviewModel"));

	auto candidate = m_PreviewModel;
	if (DrawInspectorResourcePicker(candidate, true) && candidate != m_PreviewModel)
	{
		m_PendingPreviewModel = std::move(candidate);
	}

	m_PreviewWidget.Draw(ImVec2(width, height));
}

void AnimatorGraphPanel::CaptureState(EditorWorkspace& workspace) const
{
	IImGui::CaptureState(workspace);
	workspace.SetSplitter("Animator.LeftPaneWidth", m_LeftPaneWidth);
	workspace.SetSplitter("Animator.InspectorWidth", m_InspectorWidth);
}

void AnimatorGraphPanel::RestoreState(const EditorWorkspace& workspace)
{
	IImGui::RestoreState(workspace);
	m_LeftPaneWidth = workspace.GetSplitter("Animator.LeftPaneWidth", 260.0f);
	m_InspectorWidth = workspace.GetSplitter("Animator.InspectorWidth", 280.0f);
}
