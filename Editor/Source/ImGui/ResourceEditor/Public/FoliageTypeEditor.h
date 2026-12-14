#pragma once

#include "ResourceEditorInterface.h"
#include "ResourceDocumentHistory.h"
#include "FoliageTypeAsset.h"

BEGIN(Editor)

// 식생 타입 에셋(.bamfoliage.json) 편집기. TerrainLayerEditor와 같은 구조로 설정 구조체 사본을 편집하고 저장하면 파일을 쓴다.
// 불러온 런타임 에셋은 에셋 핫 리로드가 파일 변경을 받아 갱신하므로 이 타입을 쓰는 모든 식생 레이어에 반영된다.
class FoliageTypeEditor final : public ResourceEditorInterface
{
public:
	FoliageTypeEditor() { m_Name = L"Foliage Type Editor"; m_DisplayNameKey = "ResourceEditor.FoliageTypeTitle"; }
	virtual ~FoliageTypeEditor() = default;

	bool IsSupported(const std::filesystem::path& assetPath) const override;
	void SetTargetResource(const std::filesystem::path& assetPath) override;
	bool PrepareAssetPathRelocation(AssetPathRelocation& relocation) override { return PrepareTargetPathRelocation(relocation); }

	bool HasUnsavedResourceChanges() const override { return m_Loaded && m_History.IsDirty(); }
	void SaveResource() override;
	bool CanSaveDocument() const;
	bool CanUndoDocument() const override;
	bool CanRedoDocument() const override;
	void UndoDocument() override;
	void RedoDocument() override;
	EShortcutContext GetShortcutContext() const override { return EShortcutContext::FoliageTypeEditor; }

protected:
	void DrawCustomToolbar() override;
	void DrawCustomQuickAccess() override;
	void DrawCustomContent() override;
	void ReleaseResourceDocument() override;
	bool RestoreSavedResource() override;
	const char* GetSaveActionId() const override { return "FoliageTypeEditor.Save"; }

private:
	bool LoadDocument();
	bool CommitDocumentEdit();

	Engine::FoliageTypeSettings m_Settings;
	ResourceDocumentHistory<Engine::FoliageTypeSettings> m_History;
	bool m_Loaded = false;
};

END
