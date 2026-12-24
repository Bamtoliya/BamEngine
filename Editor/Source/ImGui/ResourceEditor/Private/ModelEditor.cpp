#pragma once
#include "EditorUI.h"
#include "EditorAssetFactory.h"
#include "EntityFactory.h"
#include "ModelEditor.h"
#include "ShortcutManager.h"
#include "Application.h"
#include "Scene.h"
#include "ModelInstance.h"
#include "SceneManager.h"
#include "SceneEditHistory.h"
#include "SelectionManager.h"
#include "ResourceManager.h"
#include "Model.h"
#include "Mesh.h"
#include "Material.h"
#include "Skeleton.h"
#include "Animation.h"
#include "Logger.h"
#include "Functions.h"
#include "ResourcePicker.h"
#include "PIEManager.h"
#include "IconsFontAwesome7.h"
#include "NotificationManager.h"
#include "AnimatorComponent.h"
#include "StaticMeshRendererComponent.h"
#include "SkinnedMeshRendererComponent.h"
#include "LODGroupComponent.h" 
#include "PlatformPath.h"
#include "RenderTarget.h"
#include "RenderTargetManager.h"
#include "Renderer.h"
#include "RHI.h"
#include "RHITexture.h"
#include <stb_image_write.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>

ModelEditor::ModelEditor()
{
	m_Name = L"Model Editor";
	m_DisplayNameKey = "ResourceEditor.ModelTitle";
	m_PreviewWidget.Initialize(L"ModelEditorPreview", 512, 512, true);
}

ModelEditor::~ModelEditor()
{
	m_PreviewWidget.Free();
}

namespace
{
	bool IsImportedModelFile(const std::filesystem::path& path)
	{
		const auto name = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(path.filename().wstring()));
		return name.ends_with(".bammodel") || name.ends_with(".bammodel.json");
	}

	bool IsMeshFile(const std::filesystem::path& path)
	{
		const auto name = Engine::ToLowerWStr(path.filename().wstring());
		return name.ends_with(L".bammesh") || name.ends_with(L".bammesh.json");
	}
}

bool ModelEditor::IsSupported(const std::filesystem::path& assetPath) const
{
	const auto ext = assetPath.extension().wstring();
	return ext == L".fbx" || ext == L".obj" || ext == L".gltf" || ext == L".glb" ||
		IsImportedModelFile(assetPath) || IsMeshFile(assetPath);
}

void ModelEditor::Update(f32 dt)
{
	if (!m_Open)
		return;

	if (m_ImpostorBake.Active)
		StepImpostorBake();

	m_PreviewWidget.BeginFrame(dt);
	m_PreviewWidget.Submit(dt);
}

void ModelEditor::SetupPreview()
{
	if (!m_PreviewWidget.GetScene())
		return;

	// 기존 프리뷰 엔티티 및 하위 메쉬들 제거
	if (m_PreviewEntity)
	{
		(void)m_PreviewWidget.GetScene()->DestroyEntity(m_PreviewEntity);
		m_PreviewEntity = Engine::Entity::Null();
	}

	if (const auto* mesh = m_MeshHandle.Get())
	{
		auto& scene = *m_PreviewWidget.GetScene();
		const bool isSkinned = mesh->IsSkinned();
		Engine::ResourceHandle<Engine::MaterialInterface> material(Engine::ResourceManager::Get().LoadFile(isSkinned
			? L"Engine://Material/SkinningMaterial.bammat.json"
			: L"Engine://Material/DefaultMaterial.bammat.json"));
		m_PreviewEntity = m_PreviewWidget.CreateEntity(m_TargetResourcePath.filename().wstring());
		if (isSkinned)
		{
			// Without an Animator the skinned draw binds identity bone matrices.
			auto& renderer = scene.AddComponent<Engine::SkinnedMeshRendererComponent>(m_PreviewEntity);
			renderer.meshHandle = m_MeshHandle;
			renderer.materialHandle = material;
		}
		else
		{
			auto& renderer = scene.AddComponent<Engine::StaticMeshRendererComponent>(m_PreviewEntity);
			renderer.meshHandle = m_MeshHandle;
			renderer.materialHandle = material;
		}
		if (!material.IsValid())
			EDITOR_LOG_ERROR("Failed to load the default material for the mesh preview.");
		if (!m_PreviewWidget.SetModelFocusTarget(m_PreviewEntity))
			EDITOR_LOG_ERROR("Failed to frame the preview mesh.");
		return;
	}

	auto* model = m_ModelHandle.Get();
	if (!model) return;

	// 기본 머티리얼 선택 (모델 자체 슬롯의 첫 번째 머티리얼 또는 기본 셰이딩 머티리얼)
	auto& rm = Engine::ResourceManager::Get();
	auto materials = model->GetMaterials();
	Engine::ResourceHandle<Engine::MaterialInterface> matHandle;
	if (!materials.empty() && materials[0].IsValid())
	{
		matHandle = materials[0];
	}
	else
	{
		const wchar_t* defaultMatPath = model->GetSkeleton().IsValid()
			? Editor::AssetFactory::SkinningMaterialUri
			: Editor::AssetFactory::DefaultMaterialUri;
		matHandle = Engine::ResourceHandle<Engine::MaterialInterface>(rm.LoadFile(defaultMatPath));
	}

	// 프리뷰 씬에 모델 인스턴스화
	const Engine::EResult result = Engine::ModelInstance::Instantiate(*m_PreviewWidget.GetScene(), *model, matHandle, m_PreviewEntity);
	if (result != Engine::EResult::Success)
	{
		EDITOR_LOG_ERROR("Failed to instantiate preview model: {}", ResultToString(result));
		return;
	}
	// 모델 에디터에서는 기본적으로 정적인 T-포즈(바인드 포즈)로 표시
	m_SelectedAnimIndex = 0;
	m_ForcedLOD = -1;
	if (m_PreviewEntity)
	{
		auto& reg = m_PreviewWidget.GetRegistry();
		if (auto* animator = reg.try_get<Engine::AnimatorComponent>(m_PreviewEntity.GetEntityHandle()))
		{
			animator->isPlaying = false;
			animator->currentTime = 0.0f;
			const auto anims = model->GetAnimations();
			if (!anims.empty())
				animator->currentClip = anims.front();
		}
		if (!m_PreviewWidget.SetModelFocusTarget(m_PreviewEntity))
			EDITOR_LOG_ERROR("Failed to frame the preview model.");
	}
}

bool ModelEditor::CommitDocumentEdit()
{
	if (!m_History.HasPendingEdit()) return true;
	auto* model = m_ModelHandle.Get();
	return model && m_History.Record(model->GetMaterials(),
		[this](const auto& snapshot) { return ApplyDocumentSnapshot(snapshot); }, LOCAL("History.Command.EditProperty"));
}

bool ModelEditor::ApplyDocumentSnapshot(const ModelEditor::MaterialSlots& snapshot)
{
	auto* model = m_ModelHandle.Get();
	if (!model || model->GetMaterials().size() != snapshot.size()) return false;
	for (const auto& material : snapshot)
	{
		if (material.GetRawHandle().IsValid() && !material.Get()) return false;
	}
	for (std::size_t i = 0; i < snapshot.size(); ++i)
	{
		if (model->SetMaterial(static_cast<uint32>(i), snapshot[i]) != EResult::Success) return false;
	}
	SetupPreview();
	return true;
}

bool ModelEditor::CanUndoDocument() const
{
	return CanSaveDocument() && m_History.CanUndo() && (!m_History.HasPendingEdit() || !IsHistoryGestureActive());
}

bool ModelEditor::CanRedoDocument() const
{
	return CanSaveDocument() && m_History.CanRedo();
}

void ModelEditor::UndoDocument()
{
	if (CanUndoDocument() && CommitDocumentEdit()) m_History.Undo();
}

void ModelEditor::RedoDocument()
{
	if (CanRedoDocument()) m_History.Redo();
}

void ModelEditor::DrawCustomToolbar()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.File").c_str()))
	{
		const bool viewingMesh = m_MeshHandle.IsValid();
		if (!viewingMesh)
			DrawSaveMenuItem();
		if (!viewingMesh && ImGui::MenuItem((ICON_FA_ROTATE_RIGHT " " + LOCAL_LABEL("ModelEditor.RetryLoad")).c_str(),
			nullptr, false, !m_TargetResourcePath.empty()))
		{
			RunWithDiscardConfirmation([this] {
				if (!HasUnsavedResourceChanges()) SetTargetResource(m_TargetResourcePath);
				else if (RestoreSavedChanges()) SetupPreview();
			}, false);
		}
		DrawCloseMenuItem();

		ImGui::EndMenu();
	}

	if (!m_MeshHandle.IsValid() && ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Edit").c_str()))
	{
		DrawHistoryMenuItems("ModelEditor");
		ImGui::Separator();
		auto& history = Application::Get().GetEditHistory();
		const bool canPlace = history.Enabled() && SceneManager::Get().GetCurrentScene() && m_ModelHandle.IsValid();
		ImGui::BeginDisabled(!canPlace);
		if (ImGui::MenuItem((ICON_FA_PLUS " " + LOCAL_LABEL("ResourceEditor.InstantiateModel")).c_str()))
			InstantiateModel();
        if (ImGui::MenuItem(LOCAL_LABEL("ResourceEditor.InstantiateExpandedModel").c_str()))
            InstantiateModel(true);
		ImGui::EndDisabled();

		ImGui::EndMenu();
	}

	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.View").c_str()))
	{
		auto& sm = ShortcutManager::Get();
		const auto* focusKey = m_MeshHandle.IsValid() ? "PreviewViewport.Focus" : "ModelEditor.Focus";
		if (ImGui::MenuItem((ICON_FA_CROSSHAIRS " " + LOCAL_LABEL(focusKey)).c_str(), sm.GetShortcutHint("Viewport.Focus")))
		{
			if (m_PreviewEntity) m_PreviewWidget.SetModelFocusTarget(m_PreviewEntity);
		}

		if (ImGui::MenuItem((ICON_FA_BORDER_ALL " " + LOCAL_LABEL("ModelEditor.ToggleGrid")).c_str(), sm.GetShortcutHint("Viewport.ToggleGrid"), m_PreviewWidget.IsGridVisible()))
		{
			m_PreviewWidget.ToggleGrid();
		}

		ImGui::Separator();
		const bool canBakeImpostor = m_PreviewEntity.IsValid() && m_ModelHandle.IsValid() && !m_ImpostorBake.Active;
		const std::string bakeLabel = m_ImpostorBake.Active
			? LOCAL_FMT("ModelEditor.ImpostorBakeProgress", m_ImpostorBake.CellIndex)
			: LOCAL("ModelEditor.BakeImpostor");
		if (ImGui::MenuItem((ICON_FA_IMAGE " " + bakeLabel).c_str(), nullptr, false, canBakeImpostor))
		{
			StartImpostorBake();
		}

		ImGui::EndMenu();
	}
}

void ModelEditor::DrawCustomQuickAccess()
{
	EditorUI::ToolbarLayout toolbar;
	const bool viewingMesh = m_MeshHandle.IsValid();
	if (!viewingMesh)
	{
		DrawSaveButton(toolbar);
		DrawHistoryButtons(toolbar, "ModelEditor");
	}

	EditorUI::IconButtonOptions focusOptions;
	focusOptions.ShortcutHint = ShortcutManager::Get().GetShortcutHint("Viewport.Focus");
	if (toolbar.Icon("FocusModel", ICON_FA_CROSSHAIRS, "PreviewViewport.Focus", focusOptions))
	{
		if (m_PreviewEntity) m_PreviewWidget.SetModelFocusTarget(m_PreviewEntity);
	}

	EditorUI::IconButtonOptions gridOptions;
	gridOptions.Active = m_PreviewWidget.IsGridVisible();
	gridOptions.ShortcutHint = ShortcutManager::Get().GetShortcutHint("Viewport.ToggleGrid");
	if (toolbar.Icon("ToggleGrid", ICON_FA_BORDER_ALL, "Action.Viewport.ToggleGrid", gridOptions))
		m_PreviewWidget.ToggleGrid();

	if (viewingMesh)
		return;

	auto& history = Application::Get().GetEditHistory();
	const bool canPlace = history.Enabled() && SceneManager::Get().GetCurrentScene() && m_ModelHandle.IsValid();
	ImGui::BeginDisabled(!canPlace);
	if (toolbar.Button("InstantiateModel", ICON_FA_PLUS, "ResourceEditor.InstantiateModel"))
		InstantiateModel();
	ImGui::EndDisabled();

	if (auto* model = m_ModelHandle.Get())
	{
		const auto& animations = model->GetAnimations();
		if (!animations.empty())
		{
			auto* animator = GetPreviewAnimator();
			if (animator)
			{
				const char* playIcon = animator->isPlaying ? ICON_FA_PAUSE : ICON_FA_PLAY;
				if (toolbar.Icon("ModelPlayback", playIcon, animator->isPlaying ? "ModelEditor.PauseClip" : "ModelEditor.PlayClip"))
				{
					animator->isPlaying = !animator->isPlaying;
				}

				toolbar.SetNextItemWidth(ImGui::GetFontSize() * 10.0f);

				const int validIdx = (m_SelectedAnimIndex >= 0 && m_SelectedAnimIndex < static_cast<int>(animations.size()))
					? m_SelectedAnimIndex : 0;
				auto* curClip = animations[validIdx].Get();
				const std::string curName = curClip
					? (!curClip->GetName().empty() ? Engine::Unicode::WideToUtf8(curClip->GetName()) : std::filesystem::path(curClip->GetKey()).stem().string())
					: ("Clip #" + std::to_string(validIdx));

				if (ImGui::BeginCombo("##ToolbarAnimCombo", curName.c_str(), ImGuiComboFlags_HeightRegular))
				{
					for (size_t i = 0; i < animations.size(); ++i)
					{
						auto* clip = animations[i].Get();
						if (!clip) continue;
						const std::string name = !clip->GetName().empty()
							? Engine::Unicode::WideToUtf8(clip->GetName()) : std::filesystem::path(clip->GetKey()).stem().string();
						const bool isSelected = (static_cast<int>(i) == m_SelectedAnimIndex);
						if (ImGui::Selectable(name.c_str(), isSelected))
						{
							SelectAnimation(static_cast<int>(i), true);
						}
						if (isSelected) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOCAL_CSTR("ModelEditor.SelectClip"));
			}
		}
	}

	if (auto* model = m_ModelHandle.Get())
	{
		const bool hasLODs = model->HasLODs();
		std::string lodLabel;
		if (m_ForcedLOD < 0) lodLabel = LOCAL("ModelEditor.LODAuto");
		else if (m_ForcedLOD == 0) lodLabel = LOCAL("ModelEditor.LOD0");
		else if (m_ForcedLOD == 1) lodLabel = LOCAL("ModelEditor.LOD1");
		else lodLabel = LOCAL("ModelEditor.LOD2");

		ImGui::BeginDisabled(!hasLODs);
		toolbar.SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
		if (ImGui::BeginCombo("##ToolbarLODCombo", (ICON_FA_LAYER_GROUP " " + lodLabel).c_str(), ImGuiComboFlags_HeightRegular))
		{
			if (ImGui::Selectable(LOCAL_CSTR("ModelEditor.LODAuto"), m_ForcedLOD == -1))
				SetForcedLOD(-1);
			if (ImGui::Selectable(LOCAL_CSTR("ModelEditor.LOD0"), m_ForcedLOD == 0))
				SetForcedLOD(0);
			if (ImGui::Selectable(LOCAL_CSTR("ModelEditor.LOD1"), m_ForcedLOD == 1))
				SetForcedLOD(1);
			if (ImGui::Selectable(LOCAL_CSTR("ModelEditor.LOD2"), m_ForcedLOD == 2))
				SetForcedLOD(2);
			ImGui::EndCombo();
		}
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		{
			ImGui::SetTooltip("%s", hasLODs ? LOCAL_CSTR("ModelEditor.SelectLOD") : LOCAL_CSTR("ModelEditor.NoLODsAvailable"));
		}
	}

	// 파일 상태 배지
	const std::string fileName = m_TargetResourcePath.empty()
		? LOCAL("AnimatorGraph.Unsaved") : m_TargetResourcePath.filename().string();
	toolbar.Text(("[" + fileName + (HasUnsavedResourceChanges() ? " *]" : "]")).c_str());
}

void ModelEditor::SetForcedLOD(int lod)
{
	m_ForcedLOD = lod;

	auto* model = m_ModelHandle.Get();
	if (!model || !m_PreviewEntity)
		return;

	auto* scene = m_PreviewWidget.GetScene();
	if (!scene)
		return;

	auto& reg = scene->GetRegistry();
	const auto& baseMeshes = model->GetMeshes();

	auto updateEntityMesh = [&](entt::entity e)
	{
		auto* skinned = reg.try_get<Engine::SkinnedMeshRendererComponent>(e);
		auto* rigid = reg.try_get<Engine::StaticMeshRendererComponent>(e);

		int foundMeshIndex = -1;
		for (size_t i = 0; i < baseMeshes.size(); ++i)
		{
			const uint32 idx = static_cast<uint32>(i);
			const auto baseHandle = baseMeshes[i];
			const auto lod1Handle = model->GetMeshLOD(idx, 1);
			const auto lod2Handle = model->GetMeshLOD(idx, 2);

			if ((skinned && (skinned->meshHandle == baseHandle || skinned->meshHandle == lod1Handle || skinned->meshHandle == lod2Handle)) ||
				(rigid && (rigid->meshHandle == baseHandle || rigid->meshHandle == lod1Handle || rigid->meshHandle == lod2Handle)))
			{
				foundMeshIndex = static_cast<int>(i);
				break;
			}
		}

		if (foundMeshIndex < 0) return;

		const uint32 meshIdx = static_cast<uint32>(foundMeshIndex);
		if (m_ForcedLOD < 0)
		{
			if (skinned) skinned->meshHandle = baseMeshes[meshIdx];
			if (rigid) rigid->meshHandle = baseMeshes[meshIdx];
		}
		else
		{
			auto targetMesh = model->GetMeshLOD(meshIdx, static_cast<uint32>(m_ForcedLOD));
			if (!targetMesh.IsValid())
				targetMesh = baseMeshes[meshIdx];

			if (skinned) skinned->meshHandle = targetMesh;
			if (rigid) rigid->meshHandle = targetMesh;
		}
	};

	auto skinnedView = reg.view<Engine::SkinnedMeshRendererComponent>();
	for (auto entity : skinnedView)
		updateEntityMesh(entity);

	auto rigidView = reg.view<Engine::StaticMeshRendererComponent>();
	for (auto entity : rigidView)
		updateEntityMesh(entity);
}

void ModelEditor::DrawLODInfo(Engine::Model& model)
{
	if (!ImGui::CollapsingHeader((ICON_FA_LAYER_GROUP " " + LOCAL("ModelEditor.LODHeader")).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	const auto& baseMeshes = model.GetMeshes();

	auto getMeshStats = [](const std::vector<Engine::ResourceHandle<Engine::Mesh>>& meshes, uint32& outTris, uint32& outVerts)
	{
		outTris = 0;
		outVerts = 0;
		for (const auto& h : meshes)
		{
			if (auto* m = h.Get())
			{
				outTris += m->GetIndexCount() / 3;
				outVerts += m->GetVertexCount();
			}
		}
	};

	uint32 lod0Tris = 0, lod0Verts = 0;
	getMeshStats(baseMeshes, lod0Tris, lod0Verts);

	std::vector<Engine::ResourceHandle<Engine::Mesh>> lod1Meshes;
	std::vector<Engine::ResourceHandle<Engine::Mesh>> lod2Meshes;
	for (size_t i = 0; i < baseMeshes.size(); ++i)
	{
		auto lod1 = model.GetMeshLOD(static_cast<uint32>(i), 1);
		if (lod1.IsValid()) lod1Meshes.push_back(lod1);
		auto lod2 = model.GetMeshLOD(static_cast<uint32>(i), 2);
		if (lod2.IsValid()) lod2Meshes.push_back(lod2);
	}

	uint32 lod1Tris = 0, lod1Verts = 0;
	getMeshStats(lod1Meshes, lod1Tris, lod1Verts);
	uint32 lod2Tris = 0, lod2Verts = 0;
	getMeshStats(lod2Meshes, lod2Tris, lod2Verts);

	// 전체 합산 헤더
	ImGui::TextDisabled("%s (%s %zu)", LOCAL_CSTR("ModelEditor.TotalModel"), LOCAL_CSTR("ModelEditor.MeshCount"), baseMeshes.size());

	if (ImGui::BeginTable("##ModelLODTable", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
	{
		ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.LODLevel"), ImGuiTableColumnFlags_WidthFixed, 60.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.Triangles"), ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.Vertices"), ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.Reduction"), ImGuiTableColumnFlags_WidthFixed, 75.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.Action"), ImGuiTableColumnFlags_WidthFixed, 60.0f);
		ImGui::TableHeadersRow();

		// Row 0: LOD 0
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::Text("%s%s", LOCAL_CSTR("ModelEditor.LOD0Label"), m_ForcedLOD == 0 ? " *" : "");
		ImGui::TableSetColumnIndex(1);
		ImGui::Text("%u", lod0Tris);
		ImGui::TableSetColumnIndex(2);
		ImGui::Text("%u", lod0Verts);
		ImGui::TableSetColumnIndex(3);
		ImGui::TextDisabled("100%%");
		ImGui::TableSetColumnIndex(4);
		if (ImGui::SmallButton((LOCAL("ModelEditor.ViewLOD") + "##0").c_str()))
			SetForcedLOD(0);

		// Row 1: LOD 1
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::Text("%s%s", LOCAL_CSTR("ModelEditor.LOD1Label"), m_ForcedLOD == 1 ? " *" : "");
		ImGui::TableSetColumnIndex(1);
		if (!lod1Meshes.empty()) ImGui::Text("%u", lod1Tris);
		else ImGui::TextDisabled("-");
		ImGui::TableSetColumnIndex(2);
		if (!lod1Meshes.empty()) ImGui::Text("%u", lod1Verts);
		else ImGui::TextDisabled("-");
		ImGui::TableSetColumnIndex(3);
		if (!lod1Meshes.empty() && lod0Tris > 0)
			ImGui::Text("%.1f%%", (static_cast<float>(lod1Tris) / static_cast<float>(lod0Tris)) * 100.0f);
		else ImGui::TextDisabled("-");
		ImGui::TableSetColumnIndex(4);
		if (!lod1Meshes.empty())
		{
			if (ImGui::SmallButton((LOCAL("ModelEditor.ViewLOD") + "##1").c_str()))
				SetForcedLOD(1);
		}
		else ImGui::TextDisabled("-");

		// Row 2: LOD 2
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::Text("%s%s", LOCAL_CSTR("ModelEditor.LOD2Label"), m_ForcedLOD == 2 ? " *" : "");
		ImGui::TableSetColumnIndex(1);
		if (!lod2Meshes.empty()) ImGui::Text("%u", lod2Tris);
		else ImGui::TextDisabled("-");
		ImGui::TableSetColumnIndex(2);
		if (!lod2Meshes.empty()) ImGui::Text("%u", lod2Verts);
		else ImGui::TextDisabled("-");
		ImGui::TableSetColumnIndex(3);
		if (!lod2Meshes.empty() && lod0Tris > 0)
			ImGui::Text("%.1f%%", (static_cast<float>(lod2Tris) / static_cast<float>(lod0Tris)) * 100.0f);
		else ImGui::TextDisabled("-");
		ImGui::TableSetColumnIndex(4);
		if (!lod2Meshes.empty())
		{
			if (ImGui::SmallButton((LOCAL("ModelEditor.ViewLOD") + "##2").c_str()))
				SetForcedLOD(2);
		}
		else ImGui::TextDisabled("-");

		ImGui::EndTable();
	}

	if (m_ForcedLOD >= 0)
	{
		ImGui::Spacing();
		EditorUI::TextButtonOptions resetLodOptions;
		resetLodOptions.Icon = ICON_FA_ROTATE_LEFT;
		if (EditorUI::TextButton("ResetAutoLOD", "ModelEditor.ResetAutoLOD", resetLodOptions))
			SetForcedLOD(-1);
	}

	// 파츠별 세부 브레이크다운 (파츠가 2개 이상인 경우)
	if (baseMeshes.size() > 1)
	{
		ImGui::Spacing();
		if (ImGui::TreeNode(LOCAL_CSTR("ModelEditor.PartBreakdown")))
		{
			if (ImGui::BeginTable("##PartLODTable", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
			{
				ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.PartName"), ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.LOD0Label"), ImGuiTableColumnFlags_WidthFixed, 60.0f);
				ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.LOD1Label"), ImGuiTableColumnFlags_WidthFixed, 75.0f);
				ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.LOD2Label"), ImGuiTableColumnFlags_WidthFixed, 75.0f);
				ImGui::TableHeadersRow();

				for (size_t i = 0; i < baseMeshes.size(); ++i)
				{
					const uint32 idx = static_cast<uint32>(i);
					auto baseMesh = baseMeshes[i].Get();
					auto lod1Mesh = model.GetMeshLOD(idx, 1).Get();
					auto lod2Mesh = model.GetMeshLOD(idx, 2).Get();

					const uint32 p0Tris = baseMesh ? baseMesh->GetIndexCount() / 3 : 0;
					const uint32 p1Tris = lod1Mesh ? lod1Mesh->GetIndexCount() / 3 : 0;
					const uint32 p2Tris = lod2Mesh ? lod2Mesh->GetIndexCount() / 3 : 0;

					std::string partName = baseMesh ? std::filesystem::path(baseMesh->GetKey()).stem().string() : ("Part #" + std::to_string(i));
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					EditorUI::TextEllipsis(partName.c_str());

					ImGui::TableSetColumnIndex(1);
					ImGui::Text("%u", p0Tris);

					ImGui::TableSetColumnIndex(2);
					if (lod1Mesh)
					{
						const float r1 = p0Tris > 0 ? (static_cast<float>(p1Tris) / static_cast<float>(p0Tris)) * 100.0f : 0.0f;
						ImGui::Text("%u (%.0f%%)", p1Tris, r1);
					}
					else
					{
						ImGui::TextDisabled("-");
					}

					ImGui::TableSetColumnIndex(3);
					if (lod2Mesh)
					{
						const float r2 = p0Tris > 0 ? (static_cast<float>(p2Tris) / static_cast<float>(p0Tris)) * 100.0f : 0.0f;
						ImGui::Text("%u (%.0f%%)", p2Tris, r2);
					}
					else
					{
						ImGui::TextDisabled("-");
					}
				}

				ImGui::EndTable();
			}
			ImGui::TreePop();
		}
	}
}

void ModelEditor::DrawModelInfo(Engine::Model& model)
{
	if (!ImGui::CollapsingHeader((ICON_FA_CIRCLE_INFO " " + LOCAL("ModelEditor.ModelInfo")).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	if (ImGui::BeginTable("##ModelInfoTable", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::TextDisabled("%s", LOCAL_CSTR("ModelEditor.MeshCount"));
		ImGui::TableSetColumnIndex(1);
		ImGui::Text("%zu", model.GetMeshes().size());

		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::TextDisabled("%s", LOCAL_CSTR("ModelEditor.NodeCount"));
		ImGui::TableSetColumnIndex(1);
		ImGui::Text("%zu", model.GetNodes().size());

		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::TextDisabled("%s", LOCAL_CSTR("ModelEditor.SkeletonInfo"));
		ImGui::TableSetColumnIndex(1);
		const auto skeleton = model.GetSkeleton();
		if (skeleton.IsValid() && skeleton.Get())
		{
			const auto boneCount = skeleton.Get()->GetBones().size();
			ImGui::Text("%s (%s %zu)", LOCAL_CSTR("ModelEditor.HasSkeleton"), LOCAL_CSTR("ModelEditor.BoneCount"), boneCount);
		}
		else
		{
			ImGui::TextDisabled("%s", LOCAL_CSTR("ModelEditor.NoSkeleton"));
		}

		ImGui::EndTable();
	}
}

void ModelEditor::DrawAnimations(Engine::Model& model)
{
	const auto& animations = model.GetAnimations();
	if (animations.empty()) return;

	if (!ImGui::CollapsingHeader((ICON_FA_PERSON_RUNNING " " + LOCAL("ModelEditor.Animations")).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	auto* animator = GetPreviewAnimator();

	// 1. 애니메이션 클립 목록 테이블
	ImGui::TextDisabled("%s (%zu)", LOCAL_CSTR("ModelEditor.EmbeddedClips"), animations.size());

	if (ImGui::BeginTable("##ModelAnimTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
	{
		ImGui::TableSetupColumn("##Status", ImGuiTableColumnFlags_WidthFixed, 26.0f);
		ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.ClipName"), ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn(LOCAL_CSTR("ModelEditor.Duration"), ImGuiTableColumnFlags_WidthFixed, 65.0f);
		ImGui::TableHeadersRow();

		for (size_t i = 0; i < animations.size(); ++i)
		{
			const auto animHandle = animations[i];
			auto* clip = animHandle.Get();
			if (!clip) continue;

			ImGui::TableNextRow();
			const bool isSelected = (static_cast<int>(i) == m_SelectedAnimIndex);
			const bool isCurrentlyPlaying = (animator && animator->isPlaying && animator->currentClip.Get() == clip);

			// 열 0: 재생/일시정지 작은 버튼
			ImGui::TableSetColumnIndex(0);
			const char* playIcon = isCurrentlyPlaying ? ICON_FA_PAUSE : ICON_FA_PLAY;
			ImGui::PushID(static_cast<int>(i));
			EditorUI::IconButtonOptions playRowOptions;
			playRowOptions.Compact = true;
			playRowOptions.NoWrap = true;
			if (EditorUI::IconButton("PlayRow", playIcon, isCurrentlyPlaying ? "ModelEditor.PauseClip" : "ModelEditor.PlayClip", playRowOptions))
			{
				if (isCurrentlyPlaying)
				{
					animator->isPlaying = false;
				}
				else
				{
					SelectAnimation(static_cast<int>(i), true);
				}
			}
			ImGui::PopID();

			// 열 1: 클립 이름 (선택 시 해당 클립으로 변경 및 재생)
			ImGui::TableSetColumnIndex(1);
			const std::string name = !clip->GetName().empty()
				? Engine::Unicode::WideToUtf8(clip->GetName())
				: (!clip->GetKey().empty() ? std::filesystem::path(clip->GetKey()).stem().string() : ("Clip #" + std::to_string(i)));

			bool clipClipped = false;
			const std::string displayClip = EditorUI::EllipsizeText(name.c_str(), std::max(1.0f, ImGui::GetContentRegionAvail().x), &clipClipped);
			if (ImGui::Selectable((displayClip + "###AnimClip_" + std::to_string(i)).c_str(), isSelected, ImGuiSelectableFlags_SpanAllColumns))
			{
				SelectAnimation(static_cast<int>(i), true);
			}
			if (clipClipped && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", name.c_str());

			// 열 2: 클립 길이 (초)
			ImGui::TableSetColumnIndex(2);
			const double tps = clip->GetTicksPerSecond() > 0.0 ? clip->GetTicksPerSecond() : 25.0;
			const float durationSec = clip->GetDuration() > 0.0 ? static_cast<float>(clip->GetDuration() / tps) : 0.0f;
			ImGui::Text("%s", LOCAL_FMT("ModelEditor.SecondsFormat", durationSec).c_str());
		}
		ImGui::EndTable();
	}

	ImGui::Spacing();

	// 2. 선택된 클립의 정밀 제어 (타임라인 슬라이더, 루프, 배속 조절)
	if (animator && m_SelectedAnimIndex >= 0 && m_SelectedAnimIndex < static_cast<int>(animations.size()))
	{
		auto* activeClip = animations[m_SelectedAnimIndex].Get();
		if (activeClip)
		{
			const double tps = activeClip->GetTicksPerSecond() > 0.0 ? activeClip->GetTicksPerSecond() : 25.0;
			const float durationSec = activeClip->GetDuration() > 0.0 ? static_cast<float>(activeClip->GetDuration() / tps) : 0.0f;

			// 재생 / 일시정지 / 바인드 포즈 리셋 버튼
			EditorUI::TextButtonOptions playBtnOptions;
			playBtnOptions.Icon = animator->isPlaying ? ICON_FA_PAUSE : ICON_FA_PLAY;
			if (EditorUI::TextButton("ToggleClipPlay", animator->isPlaying ? "ModelEditor.PauseClip" : "ModelEditor.PlayClip", playBtnOptions))
			{
				animator->isPlaying = !animator->isPlaying;
			}
			EditorUI::TextButtonOptions stopBtnOptions;
			stopBtnOptions.Icon = ICON_FA_STOP;
			stopBtnOptions.SameLine = true;
			if (EditorUI::TextButton("StopClipPlay", "ModelEditor.StopAndReset", stopBtnOptions))
			{
				animator->isPlaying = false;
				animator->currentTime = 0.0f;
			}

			// 타임라인 슬라이더
			float time = animator->currentTime;
			if (durationSec > 0.0f)
			{
				if (ImGui::SliderFloat("##AnimTimeSlider", &time, 0.0f, durationSec, "%.2f / %.2fs"))
				{
					animator->currentTime = time;
				}
			}

			// 루프 토글 및 배속 슬라이더
			ImGui::Checkbox(LOCAL_CSTR("ModelEditor.LoopAnimation"), &animator->isLooping);
			ImGui::SameLine(0.0f, 20.0f);
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(LOCAL_CSTR("ModelEditor.PlayRate"));
			ImGui::SameLine();
			ImGui::SetNextItemWidth(120.0f);
			ImGui::SliderFloat("##ModelPlayRate", &animator->playRate, 0.1f, 3.0f, "%.2fx");
		}
	}
}

void ModelEditor::DrawCustomContent()
{
	auto& history = Application::Get().GetEditHistory();
	const float height = ImGui::GetContentRegionAvail().y;
	const auto previewFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
	Editor::DrawSidebarLayout("##ModelViewportPane", "##ModelSplitter", "##ModelDetailsPane",
		m_LeftPaneWidth, height, 250.0f, 280.0f,
		[this] { m_PreviewWidget.Draw(); },
		[this, &history]
		{
			if (const auto* mesh = m_MeshHandle.Get())
			{
				ImGui::TextUnformatted(LOCAL_CSTR("ModelEditor.MeshPreview"));
				if (EditorUI::BeginPropertyTable("##MeshInfo", EditorUI::InspectorPropertyTableStyle()))
				{
					EditorUI::PropertyRow("ModelEditor.Vertices");
					ImGui::Text("%u", mesh->GetVertexCount());
					EditorUI::PropertyRow("ModelEditor.IndexCount");
					ImGui::Text("%u", mesh->GetIndexCount());
					EditorUI::EndPropertyTable();
				}
				return;
			}
			if (auto* model = m_ModelHandle.Get())
			{
				const bool canEdit = PIEManager::Get().IsEditing();

				DrawMissingResourcesBanner(m_MissingResources, [this, model, canEdit]()
				{
					if (!model || !canEdit) return;
					auto& rm = Engine::ResourceManager::Get();
					bool anyFixed = false;
					std::vector<Engine::MissingResourceEntry> remaining;
					for (const auto& entry : m_MissingResources)
					{
						bool fixed = false;
						if (entry.ExpectedResourceType.find("Material") != std::string::npos)
						{
							const auto found = FindNearbyReplacementAsset(m_TargetResourcePath, entry);
							if (!found.empty())
							{
								auto loaded = rm.GetResourceHandle<Engine::MaterialInterface>(found.wstring());
								if (!loaded.IsValid())
									loaded = Engine::ResourceHandle<Engine::MaterialInterface>(rm.LoadFile(found.wstring()));
								if (loaded.IsValid())
								{
									const auto materials = model->GetMaterials();
									for (std::size_t i = 0; i < materials.size(); ++i)
									{
										if (!materials[i].IsValid() &&
											model->SetMaterial(static_cast<uint32>(i), loaded) == EResult::Success)
										{
											fixed = true;
											anyFixed = true;
											break;
										}
									}
								}
							}
						}
						if (!fixed) remaining.push_back(entry);
					}
					m_MissingResources = std::move(remaining);
					if (anyFixed)
					{
						m_History.MarkEdited();
						SetupPreview();
					}
				});
				DrawModelInfo(*model);
				ImGui::Spacing();

				if (m_PreviewEntity)
					m_PreviewWidget.DrawModelMeshVisibility(m_PreviewEntity);
				ImGui::Spacing();

				DrawLODInfo(*model);
				ImGui::Spacing();

				const auto modelKey = Engine::Unicode::WideToUtf8(model->GetKey());
				ImGui::PushID(modelKey.c_str());
				DrawMaterialSlots(*model, canEdit);
				ImGui::PopID();
				ImGui::Spacing();

				DrawAnimations(*model);
				ImGui::Spacing();

				if (ImGui::CollapsingHeader((ICON_FA_LAYER_GROUP " " + LOCAL("ModelEditor.Placement")).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
				{
					const bool canPlace = history.Enabled() && SceneManager::Get().GetCurrentScene();
					EditorUI::TextButtonOptions placeOptions;
					placeOptions.Icon = ICON_FA_PLUS;
					placeOptions.Enabled = canPlace;
					if (EditorUI::TextButton("InstantiateModel", "ResourceEditor.InstantiateModel", placeOptions))
						InstantiateModel();

					if (!m_StatusKey.empty())
						ImGui::TextWrapped("%s", LOCAL(m_StatusKey).c_str());
				}
			}
			else
			{
				ImGui::TextWrapped("%s", LOCAL("ModelEditor.NoModel").c_str());
				if (ImGui::Button(LOCAL_LABEL("ModelEditor.RetryLoad").c_str()))
					SetTargetResource(m_TargetResourcePath);
			}
		}, previewFlags, /*reserveHalfForContent=*/false);
	if (!IsHistoryGestureActive()) CommitDocumentEdit();
}

void ModelEditor::InstantiateModel(bool expandHierarchy)
{
	Scene* scene = SceneManager::Get().GetCurrentScene();
	auto& history = Application::Get().GetEditHistory();
	if (!scene || !history.Enabled())
		return;
	auto model = m_ModelHandle;
	if (!model.IsValid())
	{
		EDITOR_LOG_ERROR("Model placement requires a valid model.");
		return;
	}

	auto before = SceneEditSnapshot::Capture(*scene);
	if (!before)
	{
		EDITOR_LOG_ERROR("Failed to capture scene before model placement.");
		return;
	}

	const Entity root = EntityFactory::InstantiateModelEntity(scene, model, expandHierarchy);
	if (!root)
		return;

	history.Record(std::move(before), SceneEditSnapshot::Capture(*scene), "History.Command.CreateEntity");
	SelectionManager::Get().SetSelectedEntity(root);
}

void ModelEditor::SetTargetResource(const std::filesystem::path& assetPath)
{
	CancelAsyncOpen();
	if (IsMeshFile(assetPath))
	{
		auto& manager = Engine::ResourceManager::Get();
		const auto handle = manager.LoadFile(assetPath.wstring());
		if (!dynamic_cast<Engine::Mesh*>(manager.GetResource(handle)))
		{
			NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("ModelEditor.MeshLoadFailed"), ELogLevel::Error);
			return;
		}
		if (!RestoreSavedChanges()) return;

		ResourceEditorInterface::SetTargetResource(assetPath);
		m_ModelHandle.Reset();
		m_MeshHandle = Engine::ResourceHandle<Engine::Mesh>(handle);
		m_StatusKey.clear();
		m_MissingResources.clear();
		m_History.Clear();
		SetupPreview();
		return;
	}
	if (!IsImportedModelFile(assetPath)) return;
	using Clock = std::chrono::steady_clock;
	using Milliseconds = std::chrono::duration<double, std::milli>;
	const auto loadStart = Clock::now();
	auto& manager = ResourceManager::Get();
	Engine::MissingResourceRecoveryContext recovery;
	Engine::Handle handle;
	{
		Engine::MissingResourceRecoveryScope recoveryScope(&recovery);
		handle = manager.LoadFile(assetPath.wstring());
	}
	const auto loadEnd = Clock::now();
	if (!dynamic_cast<Model*>(manager.GetResource(handle)) || !RestoreSavedChanges()) return;

	ResourceEditorInterface::SetTargetResource(assetPath);
	m_MeshHandle.Reset();
	m_ModelHandle = ResourceHandle<Model>(handle);
	m_StatusKey.clear();
	m_MissingResources = std::move(recovery.Entries);
	NotifyMissingResources(assetPath, m_MissingResources);
	m_History.Reset(m_ModelHandle.Get()->GetMaterials());
	const auto previewStart = Clock::now();
	SetupPreview();
	const auto previewEnd = Clock::now();
	EDITOR_LOG_INFO("[ResourceOpenTiming] Model {}: resource={:.2f}ms, preview={:.2f}ms, total={:.2f}ms",
		Engine::Unicode::WideToUtf8(assetPath.wstring()), Milliseconds(loadEnd - loadStart).count(),
		Milliseconds(previewEnd - previewStart).count(), Milliseconds(previewEnd - loadStart).count());
}

bool ModelEditor::BeginAsyncOpen(const std::filesystem::path& assetPath)
{
	if (!IsSupported(assetPath))
		return false;

	if (!RestoreSavedChanges())
		return false;

	CancelAsyncOpen();

	m_TargetResourcePath = assetPath;
	m_AsyncTargetPath = assetPath;
	m_ModelHandle.Reset();
	m_MeshHandle.Reset();
	m_StatusKey.clear();
	m_MissingResources.clear();
	m_History.Clear();
	if (m_PreviewEntity && m_PreviewWidget.GetScene())
	{
		(void)m_PreviewWidget.GetScene()->DestroyEntity(m_PreviewEntity);
		m_PreviewEntity = Engine::Entity::Null();
	}

	m_AsyncStartTime = std::chrono::steady_clock::now();
	m_AsyncLoadStart = m_AsyncStartTime;
	m_AsyncLoadDurationMs = 0.0;
	m_AsyncStage = EAsyncStage::WaitingBackground;
	m_AsyncProgress = 0.08f;

	Open();
	Focus();
	return true;
}

bool ModelEditor::StepAsyncOpen(float maxTimeSeconds)
{
	using Clock = std::chrono::steady_clock;
	using Milliseconds = std::chrono::duration<double, std::milli>;
	const auto stepDeadline = Clock::now() + std::chrono::duration_cast<Clock::duration>(
		std::chrono::duration<float>(maxTimeSeconds));

	if (m_AsyncStage == EAsyncStage::WaitingBackground)
	{
		m_AsyncStage = EAsyncStage::LoadingResource;
		m_AsyncProgress = 0.35f;
		m_AsyncLoadStart = Clock::now();
	}

	if (m_AsyncStage == EAsyncStage::LoadingResource)
	{
		auto& manager = Engine::ResourceManager::Get();
		if (IsMeshFile(m_AsyncTargetPath))
		{
			const auto handle = manager.LoadFile(m_AsyncTargetPath.wstring());
			if (!dynamic_cast<Engine::Mesh*>(manager.GetResource(handle)))
			{
				NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("ModelEditor.MeshLoadFailed"), ELogLevel::Error);
				m_AsyncStage = EAsyncStage::Failed;
				return true;
			}
			m_MeshHandle = Engine::ResourceHandle<Engine::Mesh>(handle);
		}
		else if (IsImportedModelFile(m_AsyncTargetPath))
		{
			Engine::MissingResourceRecoveryContext recovery;
			Engine::Handle handle;
			{
				Engine::MissingResourceRecoveryScope recoveryScope(&recovery);
				handle = manager.LoadFile(m_AsyncTargetPath.wstring());
			}
			auto* model = dynamic_cast<Model*>(manager.GetResource(handle));
			if (!model)
			{
				NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL("ModelImport.PreviewFailed"), ELogLevel::Error);
				m_AsyncStage = EAsyncStage::Failed;
				return true;
			}
			m_ModelHandle = ResourceHandle<Model>(handle);
			m_MissingResources = std::move(recovery.Entries);
			NotifyMissingResources(m_AsyncTargetPath, m_MissingResources);
			m_History.Reset(m_ModelHandle.Get()->GetMaterials());
		}
		else
		{
			m_AsyncStage = EAsyncStage::Failed;
			return true;
		}

		m_AsyncLoadDurationMs = Milliseconds(Clock::now() - m_AsyncLoadStart).count();
		m_AsyncStage = EAsyncStage::SettingUpPreview;
		m_AsyncProgress = 0.70f;

		if (Clock::now() >= stepDeadline)
			return false; // Yield to next frame within budget
	}

	if (m_AsyncStage == EAsyncStage::SettingUpPreview)
	{
		const auto previewStart = Clock::now();
		SetupPreview();
		const auto previewEnd = Clock::now();
		const double previewMs = Milliseconds(previewEnd - previewStart).count();
		const double totalMs = Milliseconds(previewEnd - m_AsyncStartTime).count();

		EDITOR_LOG_INFO("[ResourceOpenTiming] Model {}: resource={:.2f}ms, preview={:.2f}ms, total={:.2f}ms (async)",
			Engine::Unicode::WideToUtf8(m_AsyncTargetPath.wstring()), m_AsyncLoadDurationMs, previewMs, totalMs);

		m_AsyncProgress = 1.0f;
		m_AsyncStage = EAsyncStage::None;
		return true; // Complete!
	}

	if (m_AsyncStage == EAsyncStage::Failed)
	{
		return true;
	}

	return true;
}

void ModelEditor::CancelAsyncOpen()
{
	m_AsyncStage = EAsyncStage::None;
	m_AsyncProgress = 0.0f;
}

void ModelEditor::DrawAsyncLoadingOverlay()
{
	DrawStandardAsyncLoadingOverlay(m_AsyncTargetPath, m_AsyncProgress,
		m_AsyncStage == EAsyncStage::WaitingBackground, m_AsyncStage == EAsyncStage::Failed);
}

bool ModelEditor::CanSaveDocument() const
{
	return m_Open && m_ModelHandle.Get() && PIEManager::Get().IsEditing() && !IsAsyncLoading();
}

bool ModelEditor::RestoreSavedResource()
{
	auto* model = m_ModelHandle.Get();
	if (!model) return false;
	Engine::MissingResourceRecoveryContext recovery;
	EResult reloadResult = EResult::Fail;
	{
		Engine::MissingResourceRecoveryScope recoveryScope(&recovery);
		reloadResult = model->Reload(m_TargetResourcePath);
	}
	if (reloadResult != EResult::Success) return false;
	m_StatusKey.clear();
	m_MissingResources = std::move(recovery.Entries);
	NotifyMissingResources(m_TargetResourcePath, m_MissingResources);
	m_History.Reset(model->GetMaterials());
	return true;
}

void ModelEditor::ReleaseResourceDocument()
{
	CancelAsyncOpen();
	m_ModelHandle.Reset();
	m_MeshHandle.Reset();
	SetupPreview();
	m_StatusKey.clear();
	m_MissingResources.clear();
	m_History.Clear();
}

void ModelEditor::DrawMaterialSlots(Model& model, bool canEdit)
{
	if (!ImGui::CollapsingHeader((ICON_FA_FILL_DRIP " " + LOCAL("ModelEditor.MaterialSlots")).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	const auto materials = model.GetMaterials();
	if (materials.empty())
	{
		ImGui::TextWrapped("%s", LOCAL("ModelEditor.NoSlots").c_str());
		return;
	}

	// 1. 표준 검색 바 (EditorUI::DrawSearchBar) 도입
	EditorUI::DrawSearchBar("ModelSlotSearch", m_MaterialSlotSearch, sizeof(m_MaterialSlotSearch), "ModelEditor.SearchSlots");
	ImGui::Spacing();

	const std::string filterLower = Engine::ToLowerStr(m_MaterialSlotSearch);

	for (size_t i = 0; i < materials.size(); ++i)
	{
		const std::string slotName = LOCAL_FMT("ModelEditor.MaterialSlot", i);
		const std::string matName = materials[i].IsValid() && materials[i].Get()
			? Engine::Unicode::WideToUtf8(materials[i].Get()->GetKey()) : "";

		// 슬롯 번호 또는 할당된 머티리얼 이름으로 필터링
		if (!filterLower.empty())
		{
			const bool matchSlot = Engine::ToLowerStr(slotName).find(filterLower) != std::string::npos;
			const bool matchMat = !matName.empty() && Engine::ToLowerStr(matName).find(filterLower) != std::string::npos;
			if (!matchSlot && !matchMat) continue;
		}

		const auto slotId = std::to_string(i);
		ImGui::PushID(slotId.c_str());
		EditorUI::TextEllipsis(slotName.c_str());

		auto candidate = materials[i];
		if (DrawInspectorResourcePicker(candidate, canEdit) && candidate != materials[i])
		{
			const EResult result = model.SetMaterial(static_cast<uint32>(i), candidate);
			m_StatusKey = (result == EResult::Success) ? "ModelEditor.PendingSave" : "ResourcePicker.Rejected";

			if (result == EResult::Success)
			{
				m_History.MarkEdited();
				SetupPreview();
			}
		}

		ImGui::PopID();
	}
}

void ModelEditor::SaveModel()
{
	auto* model = m_ModelHandle.Get();
	if (!model || !PIEManager::Get().IsEditing() || !CommitDocumentEdit())
		return;

	auto& manager = ResourceManager::Get();
	const auto path = m_TargetResourcePath.wstring();
	const bool isJson = Engine::ToLowerStr(Engine::Unicode::WideToUtf8(m_TargetResourcePath.extension().wstring())) == ".json";
	const EResult result = isJson ? manager.SaveToJsonFile(model, path) : manager.SaveToBinaryFile(model, path);
	if (result != EResult::Success)
	{
		m_StatusKey = "ModelEditor.SaveFailed";
		NotificationManager::Get().AddNotification(GetDisplayName(), LOCAL(m_StatusKey), ELogLevel::Error);
		EDITOR_LOG_ERROR("Model save failed: path={}, result={}",
			m_TargetResourcePath.string(), ResultToString(result));
		return;
	}

	m_StatusKey = "ModelEditor.Saved";
	m_MissingResources.clear();
	m_History.MarkSaved();
}

void ModelEditor::CaptureState(EditorWorkspace& workspace) const
{
	IImGui::CaptureState(workspace);
	workspace.SetSplitter("ModelEditor.LeftPaneWidth", m_LeftPaneWidth);
}

void ModelEditor::RestoreState(const EditorWorkspace& workspace)
{
	IImGui::RestoreState(workspace);
	m_LeftPaneWidth = workspace.GetSplitter("ModelEditor.LeftPaneWidth", 420.0f);
}

Engine::AnimatorComponent* ModelEditor::GetPreviewAnimator() const
{
	if (!m_PreviewEntity) return nullptr;
	auto& reg = const_cast<PreviewViewportWidget&>(m_PreviewWidget).GetRegistry();
	return reg.try_get<Engine::AnimatorComponent>(m_PreviewEntity.GetEntityHandle());
}

void ModelEditor::SelectAnimation(int index, bool autoPlay)
{
	auto* model = m_ModelHandle.Get();
	if (!model) return;
	const auto& animations = model->GetAnimations();
	if (index < 0 || index >= static_cast<int>(animations.size())) return;

	m_SelectedAnimIndex = index;
	auto* animator = GetPreviewAnimator();
	if (animator)
	{
		animator->currentClip = animations[index];
		animator->currentTime = 0.0f;
		if (autoPlay)
		{
			animator->isPlaying = true;
		}
	}
}

namespace
{
	Engine::vec3 DecodeHemiOctahedron(uint32 cx, uint32 cy, uint32 gridSize)
	{
		const float u = (gridSize > 1u ? static_cast<float>(cx) / static_cast<float>(gridSize - 1u) : 0.5f) * 2.0f - 1.0f;
		const float v = (gridSize > 1u ? static_cast<float>(cy) / static_cast<float>(gridSize - 1u) : 0.5f) * 2.0f - 1.0f;
		const float x = 0.5f * (u + v);
		const float z = 0.5f * (u - v);
		const float y = (std::max)(0.0f, 1.0f - std::abs(x) - std::abs(z));
		const Engine::vec3 dir(x, y, z);
		const float len = glm::length(dir);
		return len > 1e-5f ? (dir / len) : Engine::vec3(0.0f, 1.0f, 0.0f);
	}

	float HalfBitsToFloat(uint16 bits)
	{
		const uint32 sign = (static_cast<uint32>(bits & 0x8000u)) << 16u;
		const uint32 exp = (bits & 0x7C00u) >> 10u;
		const uint32 mant = bits & 0x03FFu;
		uint32 out = 0u;
		if (exp == 0u)
		{
			if (mant != 0u)
			{
				uint32 m = mant;
				int e = -14;
				while ((m & 0x0400u) == 0u) { m <<= 1u; --e; }
				m &= 0x03FFu;
				out = sign | (static_cast<uint32>(e + 127) << 23u) | (m << 13u);
			}
			else out = sign;
		}
		else if (exp == 31u)
			out = sign | 0x7F800000u | (mant << 13u);
		else
			out = sign | ((exp + 112u) << 23u) | (mant << 13u);
		float value = 0.0f;
		std::memcpy(&value, &out, sizeof(float));
		return value;
	}

	bool ReadTextureToFloatRGBA(Engine::RHI* rhi, Engine::RHITexture* texture, std::vector<float>& outRgba, uint32& outW, uint32& outH)
	{
		if (!rhi || !texture) return false;
		outW = texture->GetWidth();
		outH = texture->GetHeight();
		const std::size_t pixelCount = static_cast<std::size_t>(outW) * outH;
		if (pixelCount == 0u) return false;
		outRgba.resize(pixelCount * 4u);

		const auto fmt = texture->GetFormat();
		if (fmt == Engine::ETextureFormat::R8G8B8A8_UNORM || fmt == Engine::ETextureFormat::R8G8B8A8_UNORM_SRGB ||
			fmt == Engine::ETextureFormat::B8G8R8A8_UNORM || fmt == Engine::ETextureFormat::B8G8R8A8_UNORM_SRGB)
		{
			std::vector<uint8> raw(pixelCount * 4u);
			if (rhi->ReadTexturePixels(texture, raw.data(), static_cast<uint32>(raw.size())) != Engine::EResult::Success)
				return false;
			const bool bgra = (fmt == Engine::ETextureFormat::B8G8R8A8_UNORM || fmt == Engine::ETextureFormat::B8G8R8A8_UNORM_SRGB);
			for (std::size_t i = 0; i < pixelCount; ++i)
			{
				const std::size_t idx = i * 4u;
				outRgba[idx + 0] = static_cast<float>(raw[idx + (bgra ? 2 : 0)]) / 255.0f;
				outRgba[idx + 1] = static_cast<float>(raw[idx + 1]) / 255.0f;
				outRgba[idx + 2] = static_cast<float>(raw[idx + (bgra ? 0 : 2)]) / 255.0f;
				outRgba[idx + 3] = static_cast<float>(raw[idx + 3]) / 255.0f;
			}
			return true;
		}
		if (fmt == Engine::ETextureFormat::R16G16B16A16_FLOAT)
		{
			std::vector<uint16> raw(pixelCount * 4u);
			if (rhi->ReadTexturePixels(texture, raw.data(), static_cast<uint32>(raw.size() * sizeof(uint16))) != Engine::EResult::Success)
				return false;
			for (std::size_t i = 0; i < raw.size(); ++i)
				outRgba[i] = HalfBitsToFloat(raw[i]);
			return true;
		}
		if (fmt == Engine::ETextureFormat::R32G32B32A32_FLOAT)
		{
			return rhi->ReadTexturePixels(texture, outRgba.data(), static_cast<uint32>(outRgba.size() * sizeof(float))) == Engine::EResult::Success;
		}
		return false;
	}

	bool WriteRgbaPngFile(const std::filesystem::path& path, const std::vector<uint8>& pixels, uint32 width, uint32 height)
	{
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		if (!out) return false;
		const auto writeFn = [](void* ctx, void* data, int size)
		{
			auto* stream = static_cast<std::ofstream*>(ctx);
			if (stream && data && size > 0)
				stream->write(static_cast<const char*>(data), size);
		};
		return stbi_write_png_to_func(writeFn, &out, static_cast<int>(width), static_cast<int>(height), 4,
			pixels.data(), static_cast<int>(width * 4u)) != 0 && out.good();
	}
}

void ModelEditor::StartImpostorBake()
{
	if (!m_PreviewEntity || !m_ModelHandle.IsValid() || m_TargetResourcePath.empty())
		return;

	m_ImpostorBake = {};
	m_ImpostorBake.Active = true;
	m_ImpostorBake.CellIndex = 0u;
	m_ImpostorBake.SavedGridVisible = m_PreviewWidget.IsGridVisible();
	m_ImpostorBake.FocusCenter = m_PreviewWidget.GetFocusPosition();
	m_ImpostorBake.Distance = (std::max)(m_PreviewWidget.GetFocusDistance(), 1.0f);
	Engine::BoundingBox modelBounds;
	if (m_PreviewWidget.TryGetFocusedModelBounds(modelBounds))
	{
		m_ImpostorBake.FocusCenter = (modelBounds.min + modelBounds.max) * 0.5f;
		const Engine::vec3 size = modelBounds.max - modelBounds.min;
		const float maxExtent = (std::max)({ size.x, size.y, size.z });
		// FOV 60° (tan 30° = 0.57735)에서 모델 전체가 셀의 ~82.5%에 들어와 사방 안전 여백이 확보되도록 거리를 설정한다(빌보드 halfExtent 1.21배와 1:1 크기 일치).
		m_ImpostorBake.Distance = (std::max)(maxExtent * 1.05f, 1.0f);
	}
	m_ImpostorBake.OutputDir = m_TargetResourcePath.parent_path();
	m_ImpostorBake.ModelStem = Engine::Unicode::WideToUtf8(m_TargetResourcePath.stem().wstring());
	const std::size_t atlasBytes = static_cast<std::size_t>(ImpostorBakeState::AtlasSize) * ImpostorBakeState::AtlasSize * 4u;
	m_ImpostorBake.AlbedoAtlas.assign(atlasBytes, 0u);
	m_ImpostorBake.NormalAtlas.assign(atlasBytes, 0u);

	m_PreviewWidget.SetGridVisible(false);
	// 모델 에디터 창 크기·종횡비·사용자 FOV와 무관하게 항상 512x512 정사각형·FOV 60°로 고정 캡처한다(2x2 SSAA -> 256x256 셀).
	m_PreviewWidget.SetBakeViewportOverride(ImpostorBakeState::CellSize * 2u, ImpostorBakeState::CellSize * 2u, 60.0f);
}

void ModelEditor::StepImpostorBake()
{
	constexpr uint32 grid = ImpostorBakeState::GridSize;
	constexpr uint32 totalCells = grid * grid;
	constexpr uint32 cellSize = ImpostorBakeState::CellSize;
	constexpr uint32 atlasSize = ImpostorBakeState::AtlasSize;

	// 직전 프레임에 렌더된 셀(CellIndex - 1)을 GBuffer에서 리드백해 아틀라스에 복사
	if (m_ImpostorBake.CellIndex > 0u)
	{
		const uint32 prevCell = m_ImpostorBake.CellIndex - 1u;
		const uint32 cx = prevCell % grid;
		const uint32 cy = prevCell / grid;

		auto* rhi = Engine::Renderer::Get().GetRHI();
		auto& rtm = Engine::RenderTargetManager::Get();
		auto* diffRT = rtm.GetRenderTarget(m_PreviewWidget.GetGBufferDiffuseRTName());
		auto* normRT = rtm.GetRenderTarget(m_PreviewWidget.GetGBufferNormalRTName());

		std::vector<float> diffPx, normPx;
		uint32 w = 0u, h = 0u, nw = 0u, nh = 0u;
		if (!diffRT || !normRT ||
			!ReadTextureToFloatRGBA(rhi, diffRT->GetTexture(), diffPx, w, h) ||
			!ReadTextureToFloatRGBA(rhi, normRT->GetTexture(), normPx, nw, nh) ||
			w != nw || h != nh)
		{
			m_ImpostorBake.Active = false;
			m_PreviewWidget.ClearBakeViewportOverride();
			m_PreviewWidget.SetGridVisible(m_ImpostorBake.SavedGridVisible);
			m_PreviewWidget.RefocusTarget();
			NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.ModelTitle"),
				LOCAL("ModelEditor.ImpostorBakeFailed"), ELogLevel::Warn);
			return;
		}

		// 프리뷰 뷰포트가 가로/세로 직사각형이어도 종횡비가 찌그러지지 않도록 중앙 정사각형 영역만 크롭한다.
		const uint32 square = (std::min)(w, h);
		const uint32 xOff = (w - square) / 2u;
		const uint32 yOff = (h - square) / 2u;
		const auto linearToSrgbByte = [](float c) -> uint8
		{
			const float clamped = (std::clamp)(c, 0.0f, 1.0f);
			const float srgb = (clamped <= 0.0031308f) ? (clamped * 12.92f) : (1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f);
			return static_cast<uint8>((std::clamp)(srgb * 255.0f + 0.5f, 0.0f, 255.0f));
		};

		for (uint32 ty = 0u; ty < cellSize; ++ty)
		{
			const uint32 sy0 = yOff + (ty * square) / cellSize;
			const uint32 sy1 = yOff + (std::max)((ty * square) / cellSize + 1u, ((ty + 1u) * square) / cellSize);
			for (uint32 tx = 0u; tx < cellSize; ++tx)
			{
				const uint32 sx0 = xOff + (tx * square) / cellSize;
				const uint32 sx1 = xOff + (std::max)((tx * square) / cellSize + 1u, ((tx + 1u) * square) / cellSize);

				float rSum = 0.0f, gSum = 0.0f, bSum = 0.0f;
				float nxSum = 0.0f, nySum = 0.0f, nzSum = 0.0f;
				uint32 hitCount = 0u, totalCount = 0u;
				for (uint32 sy = sy0; sy < sy1 && sy < h; ++sy)
				{
					for (uint32 sx = sx0; sx < sx1 && sx < w; ++sx)
					{
						const std::size_t idx = (static_cast<std::size_t>(sy) * w + sx) * 4u;
						++totalCount;
						// 프리뷰 뷰포트는 PickingId=0이므로 Position.w 대신 GBuffer Normal(배경 0, 모델 worldNormal*0.5+0.5)로 실루엣을 판정한다.
						const float nMagSq = normPx[idx + 0] * normPx[idx + 0] + normPx[idx + 1] * normPx[idx + 1] + normPx[idx + 2] * normPx[idx + 2];
						if (nMagSq > 0.01f)
						{
							rSum += diffPx[idx + 0];
							gSum += diffPx[idx + 1];
							bSum += diffPx[idx + 2];
							nxSum += normPx[idx + 0];
							nySum += normPx[idx + 1];
							nzSum += normPx[idx + 2];
							++hitCount;
						}
					}
				}

				const std::size_t dstIdx = (static_cast<std::size_t>(cy * cellSize + ty) * atlasSize + (cx * cellSize + tx)) * 4u;
				const float alpha = totalCount > 0u ? static_cast<float>(hitCount) / static_cast<float>(totalCount) : 0.0f;
				const auto toByte = [](float v) -> uint8 { return static_cast<uint8>((std::clamp)(v * 255.0f + 0.5f, 0.0f, 255.0f)); };
				if (hitCount > 0u)
				{
					const float invHit = 1.0f / static_cast<float>(hitCount);
					// 원본 PNG는 R8G8B8A8_UNORM(선형)으로 로드되므로 GBuffer 선형 Diffuse를 그대로 저장한다.
					m_ImpostorBake.AlbedoAtlas[dstIdx + 0] = toByte(rSum * invHit);
					m_ImpostorBake.AlbedoAtlas[dstIdx + 1] = toByte(gSum * invHit);
					m_ImpostorBake.AlbedoAtlas[dstIdx + 2] = toByte(bSum * invHit);
					m_ImpostorBake.AlbedoAtlas[dstIdx + 3] = toByte(alpha);

					m_ImpostorBake.NormalAtlas[dstIdx + 0] = toByte(nxSum * invHit);
					m_ImpostorBake.NormalAtlas[dstIdx + 1] = toByte(nySum * invHit);
					m_ImpostorBake.NormalAtlas[dstIdx + 2] = toByte(nzSum * invHit);
					m_ImpostorBake.NormalAtlas[dstIdx + 3] = 255u;
				}
				else
				{
					m_ImpostorBake.AlbedoAtlas[dstIdx + 3] = 0u;
					m_ImpostorBake.NormalAtlas[dstIdx + 0] = 128u;
					m_ImpostorBake.NormalAtlas[dstIdx + 1] = 255u;
					m_ImpostorBake.NormalAtlas[dstIdx + 2] = 128u;
					m_ImpostorBake.NormalAtlas[dstIdx + 3] = 0u;
				}
			}
		}
	}

	if (m_ImpostorBake.CellIndex >= totalCells)
	{
		FinalizeImpostorBake();
		return;
	}

	const uint32 nextCx = m_ImpostorBake.CellIndex % grid;
	const uint32 nextCy = m_ImpostorBake.CellIndex / grid;
	const Engine::vec3 dir = DecodeHemiOctahedron(nextCx, nextCy, grid);
	m_PreviewWidget.SetCameraFromDirection(m_ImpostorBake.FocusCenter, dir, m_ImpostorBake.Distance);
	++m_ImpostorBake.CellIndex;
}

void ModelEditor::FinalizeImpostorBake()
{
	m_ImpostorBake.Active = false;
	m_PreviewWidget.ClearBakeViewportOverride();
	m_PreviewWidget.SetGridVisible(m_ImpostorBake.SavedGridVisible);
	m_PreviewWidget.RefocusTarget();

	const std::filesystem::path albedoPath = m_ImpostorBake.OutputDir / Engine::Utf8ToPath(m_ImpostorBake.ModelStem + "_Impostor_Albedo.png");
	const std::filesystem::path normalPath = m_ImpostorBake.OutputDir / Engine::Utf8ToPath(m_ImpostorBake.ModelStem + "_Impostor_Normal.png");
	const std::filesystem::path matPath = m_ImpostorBake.OutputDir / Engine::Utf8ToPath(m_ImpostorBake.ModelStem + "_Impostor.bammat.json");

	// 셀 경계를 넘지 않고 각 셀 내부에서 불투명 픽셀의 RGB·Normal을 투명 영역으로 확장(Alpha Dilation)해 검은 테두리 블리딩을 방지한다.
	{
		constexpr uint32 grid = ImpostorBakeState::GridSize;
		constexpr uint32 cellSize = ImpostorBakeState::CellSize;
		constexpr uint32 atlasSize = ImpostorBakeState::AtlasSize;
		constexpr uint32 dilationPasses = 8u;
		std::vector<uint8> mask(static_cast<std::size_t>(cellSize) * cellSize, 0u);
		std::vector<uint8> nextMask(static_cast<std::size_t>(cellSize) * cellSize, 0u);
		std::vector<uint8> nextAlbedo(static_cast<std::size_t>(cellSize) * cellSize * 3u, 0u);
		std::vector<uint8> nextNormal(static_cast<std::size_t>(cellSize) * cellSize * 3u, 0u);

		for (uint32 cy = 0u; cy < grid; ++cy)
		{
			for (uint32 cx = 0u; cx < grid; ++cx)
			{
				const uint32 baseX = cx * cellSize;
				const uint32 baseY = cy * cellSize;
				for (uint32 y = 0u; y < cellSize; ++y)
				{
					for (uint32 x = 0u; x < cellSize; ++x)
					{
						const std::size_t aIdx = (static_cast<std::size_t>(baseY + y) * atlasSize + (baseX + x)) * 4u;
						mask[static_cast<std::size_t>(y) * cellSize + x] = (m_ImpostorBake.AlbedoAtlas[aIdx + 3] > 0u) ? 1u : 0u;
					}
				}

				for (uint32 pass = 0u; pass < dilationPasses; ++pass)
				{
					nextMask = mask;
					bool changed = false;
					for (uint32 y = 0u; y < cellSize; ++y)
					{
						for (uint32 x = 0u; x < cellSize; ++x)
						{
							const std::size_t localIdx = static_cast<std::size_t>(y) * cellSize + x;
							if (mask[localIdx] != 0u)
								continue;

							uint32 rSum = 0u, gSum = 0u, bSum = 0u;
							uint32 nxSum = 0u, nySum = 0u, nzSum = 0u;
							uint32 count = 0u;
							for (int dy = -1; dy <= 1; ++dy)
							{
								const int ny = static_cast<int>(y) + dy;
								if (ny < 0 || ny >= static_cast<int>(cellSize)) continue;
								for (int dx = -1; dx <= 1; ++dx)
								{
									if (dx == 0 && dy == 0) continue;
									const int nx = static_cast<int>(x) + dx;
									if (nx < 0 || nx >= static_cast<int>(cellSize)) continue;
									if (mask[static_cast<std::size_t>(ny) * cellSize + static_cast<uint32>(nx)] == 0u) continue;

									const std::size_t nIdx = (static_cast<std::size_t>(baseY + static_cast<uint32>(ny)) * atlasSize + (baseX + static_cast<uint32>(nx))) * 4u;
									rSum += m_ImpostorBake.AlbedoAtlas[nIdx + 0];
									gSum += m_ImpostorBake.AlbedoAtlas[nIdx + 1];
									bSum += m_ImpostorBake.AlbedoAtlas[nIdx + 2];
									nxSum += m_ImpostorBake.NormalAtlas[nIdx + 0];
									nySum += m_ImpostorBake.NormalAtlas[nIdx + 1];
									nzSum += m_ImpostorBake.NormalAtlas[nIdx + 2];
									++count;
								}
							}

							if (count > 0u)
							{
								nextMask[localIdx] = 1u;
								nextAlbedo[localIdx * 3u + 0] = static_cast<uint8>(rSum / count);
								nextAlbedo[localIdx * 3u + 1] = static_cast<uint8>(gSum / count);
								nextAlbedo[localIdx * 3u + 2] = static_cast<uint8>(bSum / count);
								nextNormal[localIdx * 3u + 0] = static_cast<uint8>(nxSum / count);
								nextNormal[localIdx * 3u + 1] = static_cast<uint8>(nySum / count);
								nextNormal[localIdx * 3u + 2] = static_cast<uint8>(nzSum / count);
								changed = true;
							}
						}
					}

					if (!changed)
						break;

					for (uint32 y = 0u; y < cellSize; ++y)
					{
						for (uint32 x = 0u; x < cellSize; ++x)
						{
							const std::size_t localIdx = static_cast<std::size_t>(y) * cellSize + x;
							if (mask[localIdx] == 0u && nextMask[localIdx] != 0u)
							{
								const std::size_t aIdx = (static_cast<std::size_t>(baseY + y) * atlasSize + (baseX + x)) * 4u;
								m_ImpostorBake.AlbedoAtlas[aIdx + 0] = nextAlbedo[localIdx * 3u + 0];
								m_ImpostorBake.AlbedoAtlas[aIdx + 1] = nextAlbedo[localIdx * 3u + 1];
								m_ImpostorBake.AlbedoAtlas[aIdx + 2] = nextAlbedo[localIdx * 3u + 2];
								m_ImpostorBake.NormalAtlas[aIdx + 0] = nextNormal[localIdx * 3u + 0];
								m_ImpostorBake.NormalAtlas[aIdx + 1] = nextNormal[localIdx * 3u + 1];
								m_ImpostorBake.NormalAtlas[aIdx + 2] = nextNormal[localIdx * 3u + 2];
							}
						}
					}
					mask.swap(nextMask);
				}
			}
		}
	}

	const bool pngOk = WriteRgbaPngFile(albedoPath, m_ImpostorBake.AlbedoAtlas, ImpostorBakeState::AtlasSize, ImpostorBakeState::AtlasSize) &&
		WriteRgbaPngFile(normalPath, m_ImpostorBake.NormalAtlas, ImpostorBakeState::AtlasSize, ImpostorBakeState::AtlasSize);

	const std::string albedoUri = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(albedoPath));
	const std::string normalUri = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(normalPath));
	const std::string matUri = Engine::Unicode::WideToUtf8(Engine::PlatformPath::ToVirtualUri(matPath));

	bool matOk = false;
	if (pngOk)
	{
		std::ofstream matOut(matPath, std::ios::binary | std::ios::trunc);
		if (matOut)
		{
			matOut << "{\n"
				"    \"AssetHeader\": { \"MagicNumber\": 6072351289621954882, \"ResourceType\": 3, \"Version\": 0 },\n"
				"    \"m_BlendMode\": 16,\n"
				"    \"m_BufferLayout\": { \"Entries\": [], \"TotalBufferSize\": 64 },\n"
				"    \"m_CullMode\": 0,\n"
				"    \"m_DepthCompareOp\": 1,\n"
				"    \"m_DepthMode\": 2,\n"
				"    \"m_Domain\": 0,\n"
				"    \"m_FillMode\": 1,\n"
				"    \"m_FrontFace\": 1,\n"
				"    \"m_Key\": \"" << matUri << "\",\n"
				"    \"m_Parameters\": [\n"
				"        { \"Key\": \"BaseColor\", \"Value\": { \"data\": [0,0,128,63,0,0,128,63,0,0,128,63,0,0,128,63], \"defaultValue\": [0,0,128,63,0,0,128,63,0,0,128,63,0,0,128,63], \"displayNameKey\": \"\", \"isColor\": true, \"maxValue\": 1, \"minValue\": 0, \"offset\": 0, \"type\": 3 } },\n"
				"        { \"Key\": \"Roughness\", \"Value\": { \"data\": [51,51,51,63], \"defaultValue\": [51,51,51,63], \"displayNameKey\": \"\", \"isColor\": false, \"maxValue\": 1, \"minValue\": 0, \"offset\": 16, \"type\": 0 } },\n"
				"        { \"Key\": \"Metallic\", \"Value\": { \"data\": [0,0,0,0], \"defaultValue\": [0,0,0,0], \"displayNameKey\": \"\", \"isColor\": false, \"maxValue\": 1, \"minValue\": 0, \"offset\": 20, \"type\": 0 } }\n"
				"    ],\n"
				"    \"m_PassShaders\": [],\n"
				"    \"m_PixelShaderHandle\": { \"AssetKey\": \"Resources/Shader/ImpostorOctahedralPS\", \"AssetPath\": \"Engine://Shader/bin/dxil/impostorOctahedralPS.cso\", \"Null\": false },\n"
				"    \"m_PrimaryPassType\": 1,\n"
				"    \"m_ResourceType\": 3,\n"
				"    \"m_SamplerDescriptors\": [],\n"
				"    \"m_ShaderGraphPath\": \"\",\n"
				"    \"m_ShadingModel\": 0,\n"
				"    \"m_TextureBindings\": [\n"
				"        { \"hasCustomSampler\": true, \"name\": \"Diffuse\", \"samplerDesc\": { \"AddressU\": 2, \"AddressV\": 2, \"AddressW\": 2, \"BorderColor\": [0,0,0,0], \"MagFilter\": 1, \"MaxAnisotropy\": 1, \"MinFilter\": 1, \"MipFilter\": 1 }, \"slot\": 0, \"texture\": { \"AssetKey\": \"" << albedoUri << "\", \"AssetPath\": \"" << albedoUri << "\", \"Null\": false } },\n"
				"        { \"hasCustomSampler\": true, \"name\": \"Normal\", \"samplerDesc\": { \"AddressU\": 2, \"AddressV\": 2, \"AddressW\": 2, \"BorderColor\": [0,0,0,0], \"MagFilter\": 1, \"MaxAnisotropy\": 1, \"MinFilter\": 1, \"MipFilter\": 1 }, \"slot\": 1, \"texture\": { \"AssetKey\": \"" << normalUri << "\", \"AssetPath\": \"" << normalUri << "\", \"Null\": false } }\n"
				"    ],\n"
				"    \"m_TextureDescriptors\": [],\n"
				"    \"m_VertexShaderHandle\": { \"AssetKey\": \"Resources/Shader/GBufferVS\", \"AssetPath\": \"Engine://Shader/bin/dxil/gbufferVS.cso\", \"Null\": false }\n"
				"}\n";
			matOk = matOut.good();
		}
	}

	m_ImpostorBake.AlbedoAtlas.clear();
	m_ImpostorBake.NormalAtlas.clear();

	if (pngOk && matOk)
	{
		Detail::InvalidatePickerAssetCatalog();
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.ModelTitle"),
			LOCAL_FMT("ModelEditor.ImpostorBakeDone", Engine::Unicode::WideToUtf8(matPath.filename().wstring())), ELogLevel::Info);
	}
	else
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.ModelTitle"),
			LOCAL("ModelEditor.ImpostorBakeFailed"), ELogLevel::Warn);
	}
}
