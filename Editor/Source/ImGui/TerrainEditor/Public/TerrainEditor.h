#pragma once

#include "ImGuiInterface.h"
#include "TerrainUtility.h"
#include "Entity.h"

namespace Engine { class Scene; }

BEGIN(Editor)

// 뷰포트 브러시가 하는 일: 높이 조형, 스플랫 레이어 페인트, 속성 맵(차단·물) 페인트, 영역 복사/붙여넣기
enum class ETerrainTool : uint8 { Sculpt, Paint, Attribute, Water, CopyPaste };
// 지형 편집기 모드 탭(R6)
enum class ETerrainEditorTab : uint8 { Manage = 0, Sculpt, Paint, Generate, Spline, Foliage };
// 파괴적 작업 확인 모달 대상(R6)
enum class EDestructiveTerrainAction : uint8 { None = 0, ResetTerrain, BakeEditLayers, GenerateWorldTiles };

struct TerrainBrushPreset
{
	std::string Name;
	Engine::TerrainBrushParams Brush{};
	Engine::TerrainPaintMask Mask{};
};

class TerrainEditor : public IImGui
{
public:
	TerrainEditor();
	virtual ~TerrainEditor() override;

	virtual void Draw() override;
	void OnBeforeSceneUnload() override;
	void SetOpen(bool open) override;

	static TerrainEditor* Get() { return s_Instance; }
	EPanelMenuCategory GetPanelMenuCategory() const override { return EPanelMenuCategory::SceneEditing; }
	// 브러시가 켜져 있으면 뷰포트 좌클릭이 선택 대신 지형 편집이 된다(도구와 무관).
	bool IsSculptingActive() const { return m_Open && m_IsSculpting; }
	bool HasTargetTerrain() const { return m_Open && m_TargetEntity.IsValid(); }
	void ToggleSculpting() { if (HasTargetTerrain()) m_IsSculpting = !m_IsSculpting; }
	void SetActiveTab(ETerrainEditorTab tab);
	const Engine::TerrainBrushParams& GetBrushParams() const { return m_BrushParams; }
	Engine::Entity GetTargetTerrainEntity() const { return m_TargetEntity; }
	void SetTargetTerrainEntity(Engine::Entity entity) { m_TargetEntity = entity; }

	ETerrainTool GetTool() const { return m_Tool; }
	void SetTool(ETerrainTool tool) { m_Tool = tool; }
	uint32 GetPaintLayer() const { return m_PaintLayer; }
	uint8 GetPaintAttribute() const { return m_PaintAttribute; }
	Engine::ETerrainWaterBrushMode GetWaterBrushMode() const { return m_WaterBrushMode; }
	float GetWaterStrength() const { return m_WaterStrength; }
	// 1초 동안 누르고 있을 때 더해지는 가중치 비율(0~1). 프레임마다 dt를 곱해 쓴다.
	float GetPaintStrength() const { return m_PaintStrength; }
	const Engine::TerrainPaintMask& GetPaintMask() const { return m_PaintMask; }
	Engine::TerrainRegionStamp& GetRegionStamp() { return m_RegionStamp; }
	const Engine::TerrainRegionStamp& GetRegionStamp() const { return m_RegionStamp; }
	bool GetPasteSplat() const { return m_PasteSplat; }
	float GetPasteStrength() const { return m_PasteStrength; }
	bool IsSplineSnapToTerrain() const { return m_SplineSnapToTerrain; }
	float GetRiverSurfaceOffset() const { return m_RiverSurfaceOffset; }

	// 단축키(ShortcutManager)와 패널 UI가 함께 쓰는 조작
	bool CanUseLayerShortcuts() const { return IsSculptingActive() && m_Tool == ETerrainTool::Paint; }
	void SelectPaintLayer(uint32 layer);
	void AdjustBrushRadius(float factor);
	void AdjustBrushStrength(float factor);
	void SetFlattenTargetHeight(float heightMeters);
	void ToggleMirrorX() { m_BrushParams.MirrorX = !m_BrushParams.MirrorX; }
	void ToggleMirrorZ() { m_BrushParams.MirrorZ = !m_BrushParams.MirrorZ; }

private:
	void DiscardWorldPreview();
	void DrawWorldPreview();
	void ApplyWorldPreview(Engine::Scene& scene);
	void DrawPalette(Engine::Scene& scene, Engine::Entity targetEntity, Engine::TerrainComponent& terrain);
	void ApplyBuiltinBrushPreset(int index);
	void LoadUserPresets();
	void SaveUserPresets() const;

	static TerrainEditor* s_Instance;
	bool m_IsSculpting = false;
	ETerrainEditorTab m_ActiveTab = ETerrainEditorTab::Sculpt;
	ETerrainEditorTab m_RequestedTab = ETerrainEditorTab::Sculpt;
	bool m_HasRequestedTab = false;
	EDestructiveTerrainAction m_PendingDestructiveAction = EDestructiveTerrainAction::None;
	bool m_OpenDestructiveModal = false;
	char m_PresetNameBuf[64]{};
	bool m_UserPresetsLoaded = false;
	Engine::TerrainBrushParams m_BrushParams{};
	Engine::TerrainPaintMask m_PaintMask{};
	Engine::TerrainAlphaStamp m_AlphaStamp{};
	int m_AlphaStampPreset = 0; // 0=None, 1=SoftStar, 2=Crater, 3=RidgeNoise, 4=SquareSoft, 5=CustomFile
	Engine::TerrainRegionStamp m_RegionStamp{};
	bool m_PasteSplat = true;
	float m_PasteStrength = 1.0f;
	std::vector<TerrainBrushPreset> m_UserPresets;
	Engine::TerrainProceduralParams m_ProceduralParams{};
	Engine::TerrainErosionParams m_ErosionParams{};
	Engine::TerrainSplineDeformParams m_SplineDeformParams{ Engine::ETerrainSplineDeformMode::RiverChannel, 5.0f, 3.5f, -1.1f, 1.0f, 24u };
	Engine::TerrainSplinePaintParams m_SplinePaintParams{ 5.0f, 3.0f, true, 2u, 1.0f, true, 2u, 24u };
	bool m_SplineSnapToTerrain = true;
	float m_RiverSurfaceOffset = 0.35f;
	float m_RiverFlowSpeed = 2.2f;
	float m_RiverEndWaterLevel = 2.8f;
	float m_WaterfallMinSlopeDeg = 35.0f;
	float m_WaterfallMinDrop = 2.5f;
	int m_RecipePreset = 0; // 0=Mountain, 1=Canyon, 2=Archipelago
	bool m_RecipeApplyAutoSplat = true;
	Engine::TerrainWorldPreview m_WorldPreview;
	entt::entity m_PreviewTarget = entt::null;
	std::vector<entt::entity> m_PreviewSelection;
	int m_PreviewTile = 1;
	Engine::Entity m_TargetEntity{};
	Engine::Entity m_TargetSplineEntity{};
	ETerrainTool m_Tool = ETerrainTool::Sculpt;
	uint32 m_PaintLayer = 0;
	int m_AssignPopupSlot = -1;
	char m_LayerSearchBuf[128]{};
	uint8 m_PaintAttribute = 1; // ETerrainAttribute::Blocked
	Engine::ETerrainWaterBrushMode m_WaterBrushMode = Engine::ETerrainWaterBrushMode::RaiseWater;
	float m_WaterStrength = 2.0f;
	float m_PaintStrength = 1.0f;
};
END
