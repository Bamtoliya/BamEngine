#include "PhysicsMaterialEditor.h"
#include "EditorUI.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "PlatformPath.h"
#include "ResourceManager.h"
#include "Functions.h"

namespace
{
	bool DrawCombineMode(const char* labelKey, Engine::EPhysicsCombineMode& mode)
	{
		static constexpr const char* modeKeys[] = {
			"PhysicsMaterialEditor.CombineAverage", "PhysicsMaterialEditor.CombineMinimum",
			"PhysicsMaterialEditor.CombineMultiply", "PhysicsMaterialEditor.CombineMaximum" };
		const auto current = std::min<size_t>(static_cast<size_t>(mode), std::size(modeKeys) - 1);

		bool changed = false;
		const auto preview = LOCAL(modeKeys[current]);
		EditorUI::PropertyRow(labelKey);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (ImGui::BeginCombo(("##" + std::string(labelKey)).c_str(), preview.c_str()))
		{
			for (size_t i = 0; i < std::size(modeKeys); ++i)
			{
				if (ImGui::Selectable(LOCAL_LABEL(modeKeys[i]).c_str(), i == current))
				{
					mode = static_cast<Engine::EPhysicsCombineMode>(i);
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
		return changed;
	}
}

bool PhysicsMaterialEditor::IsSupported(const std::filesystem::path& assetPath) const
{
	return Engine::PhysicsMaterial::IsPhysicsMaterialFile(assetPath);
}

void PhysicsMaterialEditor::SetTargetResource(const std::filesystem::path& assetPath)
{
	ResourceEditorInterface::SetTargetResource(assetPath);
	if (!LoadDocument())
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.PhysicsMaterialTitle"),
			LOCAL_FMT("PhysicsMaterialEditor.LoadFailed", Engine::Unicode::WideToUtf8(assetPath.filename().wstring())), ELogLevel::Warn);
	}
}

bool PhysicsMaterialEditor::LoadDocument()
{
	m_Loaded = false;
	m_History.Clear();
	if (m_TargetResourcePath.empty()) return false;

	// 편집용 사본은 ResourceManager에 등록하지 않는 임시 에셋으로 읽는다(런타임 에셋과 분리).
	auto* asset = Engine::PhysicsMaterial::CreateEmpty();
	if (!asset) return false;
	const bool loaded = asset->LoadFromFile(m_TargetResourcePath);
	if (loaded)
	{
		m_Values = { asset->StaticFriction, asset->DynamicFriction, asset->Restitution, asset->FrictionCombine, asset->RestitutionCombine };
	}
	Engine::ResourceManager::DestroyUnregisteredResource(asset);
	if (!loaded) return false;

	m_History.Reset(m_Values);
	m_Loaded = true;
	return true;
}

bool PhysicsMaterialEditor::CommitDocumentEdit()
{
	return m_History.Record(m_Values, [this](const Values& value) { m_Values = value; return true; },
		LOCAL("History.Command.EditProperty"));
}

bool PhysicsMaterialEditor::CanSaveDocument() const
{
	return m_Open && m_Loaded && !Engine::PlatformPath::IsReadOnlyTarget(m_TargetResourcePath);
}

void PhysicsMaterialEditor::SaveResource()
{
	if (!CanSaveDocument() || !CommitDocumentEdit()) return;

	// 기존 파일을 읽은 뒤 값만 바꿔 쓴다. 파일의 다른 필드(머리말 등)는 보존된다.
	auto* asset = Engine::PhysicsMaterial::CreateEmpty();
	if (!asset) return;
	bool saved = asset->LoadFromFile(m_TargetResourcePath);
	if (saved)
	{
		asset->StaticFriction = m_Values.StaticFriction;
		asset->DynamicFriction = m_Values.DynamicFriction;
		asset->Restitution = m_Values.Restitution;
		asset->FrictionCombine = m_Values.FrictionCombine;
		asset->RestitutionCombine = m_Values.RestitutionCombine;
		saved = asset->HasValidParameters() && asset->SaveToFile(m_TargetResourcePath);
	}
	Engine::ResourceManager::DestroyUnregisteredResource(asset);

	if (!saved)
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.PhysicsMaterialTitle"),
			LOCAL_FMT("PhysicsMaterialEditor.SaveFailed", Engine::Unicode::WideToUtf8(m_TargetResourcePath.filename().wstring())),
			ELogLevel::Warn);
		return;
	}
	m_History.MarkSaved();
}

bool PhysicsMaterialEditor::CanUndoDocument() const
{
	return m_Loaded && m_History.CanUndo() && (!m_History.HasPendingEdit() || !IsHistoryGestureActive());
}

bool PhysicsMaterialEditor::CanRedoDocument() const
{
	return m_Loaded && m_History.CanRedo();
}

void PhysicsMaterialEditor::UndoDocument()
{
	if (CanUndoDocument() && CommitDocumentEdit()) m_History.Undo();
}

void PhysicsMaterialEditor::RedoDocument()
{
	if (CanRedoDocument()) m_History.Redo();
}

void PhysicsMaterialEditor::ReleaseResourceDocument()
{
	m_Values = {};
	m_History.Clear();
	m_Loaded = false;
}

bool PhysicsMaterialEditor::RestoreSavedResource()
{
	return LoadDocument();
}

void PhysicsMaterialEditor::DrawCustomToolbar()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Edit").c_str()))
	{
		DrawHistoryMenuItems("PhysicsMaterialEditor");
		ImGui::EndMenu();
	}
}

void PhysicsMaterialEditor::DrawCustomQuickAccess()
{
	EditorUI::ToolbarLayout toolbar;
	DrawCopyResourcePath(toolbar);
	DrawSaveButton(toolbar);
	DrawHistoryButtons(toolbar, "PhysicsMaterialEditor");
}

void PhysicsMaterialEditor::DrawCustomContent()
{
	if (!m_Loaded)
	{
		EditorUI::EmptyState("ResourceEditor.NoResource");
		return;
	}

	EditorUI::TextWrappedDisabled(LOCAL_CSTR("PhysicsMaterialEditor.Hint"));
	ImGui::Spacing();

	bool edited = false;
	ImGui::BeginDisabled(Engine::PlatformPath::IsReadOnlyTarget(m_TargetResourcePath));
	if (EditorUI::BeginPropertyTable("PhysicsMaterialFields", EditorUI::InspectorPropertyTableStyle()))
	{
		EditorUI::PropertyRow("PhysicsMaterialEditor.StaticFriction");
		ImGui::SetNextItemWidth(-FLT_MIN);
		edited |= ImGui::SliderFloat("##StaticFriction", &m_Values.StaticFriction, 0.0f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		EditorUI::PropertyRow("PhysicsMaterialEditor.DynamicFriction");
		ImGui::SetNextItemWidth(-FLT_MIN);
		edited |= ImGui::SliderFloat("##DynamicFriction", &m_Values.DynamicFriction, 0.0f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		EditorUI::PropertyRow("PhysicsMaterialEditor.Restitution");
		ImGui::SetNextItemWidth(-FLT_MIN);
		edited |= ImGui::SliderFloat("##Restitution", &m_Values.Restitution, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		edited |= DrawCombineMode("PhysicsMaterialEditor.FrictionCombine", m_Values.FrictionCombine);
		edited |= DrawCombineMode("PhysicsMaterialEditor.RestitutionCombine", m_Values.RestitutionCombine);
		EditorUI::EndPropertyTable();
	}
	ImGui::EndDisabled();
	if (edited) m_History.MarkEdited();

	// 드래그·입력이 끝난 프레임에 한 건으로 기록한다(다른 리소스 편집기와 같은 규칙).
	if (!IsHistoryGestureActive()) CommitDocumentEdit();
}
