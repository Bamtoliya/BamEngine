#pragma once

#include "ResourceEditorInterface.h"
#include "ResourceDocumentHistory.h"
#include "PhysicsMaterial.h"

BEGIN(Editor)

// 물리 재질 에셋(.bamphysmat.json) 편집기. 값 묶음 하나를 사본으로 편집하고, 저장하면 파일을 쓴다.
// 이미 불러온 런타임 에셋은 에셋 핫 리로드가 파일 변경을 받아 갱신하므로 이 재질을 쓰는 모든 콜라이더에 반영된다.
class PhysicsMaterialEditor final : public ResourceEditorInterface
{
public:
	PhysicsMaterialEditor() { m_Name = L"Physics Material Editor"; m_DisplayNameKey = "ResourceEditor.PhysicsMaterialTitle"; }
	virtual ~PhysicsMaterialEditor() = default;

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
	EShortcutContext GetShortcutContext() const override { return EShortcutContext::PhysicsMaterialEditor; }

protected:
	void DrawCustomToolbar() override;
	void DrawCustomQuickAccess() override;
	void DrawCustomContent() override;
	void ReleaseResourceDocument() override;
	bool RestoreSavedResource() override;
	const char* GetSaveActionId() const override { return "PhysicsMaterialEditor.Save"; }

private:
	struct Values
	{
		f32 StaticFriction = 0.5f;
		f32 DynamicFriction = 0.5f;
		f32 Restitution = 0.0f;
		Engine::EPhysicsCombineMode FrictionCombine = Engine::EPhysicsCombineMode::Average;
		Engine::EPhysicsCombineMode RestitutionCombine = Engine::EPhysicsCombineMode::Average;
	};

	bool LoadDocument();
	bool CommitDocumentEdit();

	Values m_Values;
	ResourceDocumentHistory<Values> m_History;
	bool m_Loaded = false;
};

END
