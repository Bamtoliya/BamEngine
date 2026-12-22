#include "FoliageTypeEditor.h"
#include "EditorUI.h"
#include "IconsFontAwesome7.h"
#include "LocalizationManager.h"
#include "NotificationManager.h"
#include "PlatformPath.h"
#include "ReflectionPropertyDrawer.h"
#include "ReflectionRegistry.h"
#include "ResourceManager.h"
#include "EditorPanelRegistry.h"
#include "LocalizationCatalogRegistry.h"
#include "Functions.h"

namespace
{
	const Engine::ScopedLocalizationCatalogRegistrar s_FoliageTypeLocalizationRegistrar(
		"com.bam.terrain",
		L"Plugins://BamTerrain/Editor/Resources/Data/Localization/Editor.FoliageTypeEditor.csv",
		10);

	const Editor::ScopedEditorPanelRegistrar s_FoliageTypeEditorRegistrar([]()
	{
		Editor::EditorPanelRegistration reg;
		reg.Id = L"Foliage Type Editor";
		reg.Category = Editor::EPanelMenuCategory::Assets;
		reg.DefaultOpen = false;
		reg.Factory = []() -> Editor::IImGui* { return new FoliageTypeEditor(); };
		reg.OwnerPluginId = "com.bam.terrain";
		return reg;
	}());

	// 편집용 사본은 경로 없이 만든다. 경로를 주면 Initialize가 파일을 바로 읽는다.
	Engine::FoliageTypeAsset* CreateUnregisteredFoliageType()
	{
		Engine::FoliageTypeCreateDesc desc;
		return Engine::FoliageTypeAsset::Create(&desc);
	}
}

bool FoliageTypeEditor::IsSupported(const std::filesystem::path& assetPath) const
{
	return Engine::FoliageTypeAsset::IsFoliageTypeFile(assetPath);
}

void FoliageTypeEditor::SetTargetResource(const std::filesystem::path& assetPath)
{
	ResourceEditorInterface::SetTargetResource(assetPath);
	if (!LoadDocument())
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.FoliageTypeTitle"),
			LOCAL_FMT("FoliageTypeEditor.LoadFailed", Engine::Unicode::WideToUtf8(assetPath.filename().wstring())), ELogLevel::Warn);
	}
}

bool FoliageTypeEditor::LoadDocument()
{
	m_Loaded = false;
	m_History.Clear();
	if (m_TargetResourcePath.empty()) return false;

	// 편집용 사본은 ResourceManager에 등록하지 않는 임시 에셋으로 읽는다(런타임 에셋과 분리).
	auto* asset = CreateUnregisteredFoliageType();
	if (!asset) return false;
	const bool loaded = asset->LoadFromFile(m_TargetResourcePath);
	if (loaded) m_Settings = asset->GetSettings();
	Engine::ResourceManager::DestroyUnregisteredResource(asset);
	if (!loaded) return false;

	m_History.Reset(m_Settings);
	m_Loaded = true;
	return true;
}

bool FoliageTypeEditor::CommitDocumentEdit()
{
	return m_History.Record(m_Settings, [this](const Engine::FoliageTypeSettings& value) { m_Settings = value; return true; },
		LOCAL("History.Command.EditProperty"));
}

bool FoliageTypeEditor::CanSaveDocument() const
{
	return m_Open && m_Loaded && !Engine::PlatformPath::IsReadOnlyTarget(m_TargetResourcePath);
}

void FoliageTypeEditor::SaveResource()
{
	if (!CanSaveDocument() || !CommitDocumentEdit()) return;

	// 기존 파일을 읽은 뒤 설정만 바꿔 쓴다. 파일의 다른 필드(머리말 등)는 보존된다.
	// SetSettings는 음수 거리·중복 변형 루트 같은 잘못된 설정을 거부한다. 그때는 파일을 쓰지 않는다.
	auto* asset = CreateUnregisteredFoliageType();
	if (!asset) return;
	const bool loaded = asset->LoadFromFile(m_TargetResourcePath);
	const bool saved = loaded && asset->SetSettings(m_Settings) && asset->SaveToFile(m_TargetResourcePath);
	Engine::ResourceManager::DestroyUnregisteredResource(asset);

	const auto fileName = Engine::Unicode::WideToUtf8(m_TargetResourcePath.filename().wstring());
	if (!saved)
	{
		NotificationManager::Get().AddNotification(LOCAL("ResourceEditor.FoliageTypeTitle"),
			LOCAL_FMT("FoliageTypeEditor.SaveFailed", fileName), ELogLevel::Warn);
		return;
	}
	m_History.MarkSaved();
}

bool FoliageTypeEditor::CanUndoDocument() const
{
	return m_Loaded && m_History.CanUndo() && (!m_History.HasPendingEdit() || !IsHistoryGestureActive());
}

bool FoliageTypeEditor::CanRedoDocument() const
{
	return m_Loaded && m_History.CanRedo();
}

void FoliageTypeEditor::UndoDocument()
{
	if (CanUndoDocument() && CommitDocumentEdit()) m_History.Undo();
}

void FoliageTypeEditor::RedoDocument()
{
	if (CanRedoDocument()) m_History.Redo();
}

void FoliageTypeEditor::ReleaseResourceDocument()
{
	m_Settings = {};
	m_History.Clear();
	m_Loaded = false;
}

bool FoliageTypeEditor::RestoreSavedResource()
{
	return LoadDocument();
}

void FoliageTypeEditor::DrawCustomToolbar()
{
	if (ImGui::BeginMenu(LOCAL_LABEL("EditorMenu.Edit").c_str()))
	{
		DrawHistoryMenuItems("FoliageTypeEditor");
		ImGui::EndMenu();
	}
}

void FoliageTypeEditor::DrawCustomQuickAccess()
{
	EditorUI::ToolbarLayout toolbar;
	DrawCopyResourcePath(toolbar);
	DrawSaveButton(toolbar);
	DrawHistoryButtons(toolbar, "FoliageTypeEditor");
}

void FoliageTypeEditor::DrawCustomContent()
{
	if (!m_Loaded)
	{
		EditorUI::EmptyState("ResourceEditor.NoResource");
		return;
	}

	EditorUI::TextWrappedDisabled(LOCAL_CSTR("FoliageTypeEditor.Hint"));
	ImGui::Spacing();

	const auto& registry = Engine::ReflectionRegistry::Get().GetRegistry();
	const auto object = reflection::ObjectView::From(m_Settings);
	const auto* type = registry.FindType(object);
	ImGui::BeginDisabled(Engine::PlatformPath::IsReadOnlyTarget(m_TargetResourcePath));
	if (type && ReflectionPropertyDrawer::DrawPropertyTable(*type, object, &registry))
		m_History.MarkEdited();
	ImGui::EndDisabled();

	// 드래그·입력이 끝난 프레임에 한 건으로 기록한다(다른 리소스 편집기와 같은 규칙).
	if (!IsHistoryGestureActive()) CommitDocumentEdit();
}
