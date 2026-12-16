#pragma once

#include "Engine_API.h"
#include "Resource.h"
#include "ResourceHandle.h"
#include "Mesh.h"
#include "Model.h"
#include "MaterialInterface.h"
#include <filesystem>
#include <string>
#include <vector>

BEGIN(Engine)

ENUM()
enum class ETerrainFoliageCardPreset : uint8
{
	None = 0,
	CrossQuad,
	Star3Plane,
	BentCluster,
	BladeClump,
};

STRUCT()
struct TerrainFoliageVariant
{
	REFLECT_BODY()

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_VARIANT_ROOT"),
	    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_VARIANT_ROOT"))
	wstring ModelRoot;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_BILLBOARD_MATERIAL"), EDITCONDITION(!UseAuthoredLod2),
	    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_VARIANT_BILLBOARD"))
	ResourceHandle<MaterialInterface> BillboardMaterialHandle;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_FOLIAGE_AUTHORED_LOD2"), TOOLTIP("TOOLTIP_FOLIAGE_AUTHORED_LOD2"))
	bool UseAuthoredLod2 = false;

	bool operator==(const TerrainFoliageVariant& other) const = default;
};

// 배치 규칙은 지형에 남겨 두고 여러 지형이 공유할 표현만 저장한다.
STRUCT()
struct FoliageTypeSettings
{
	REFLECT_BODY()

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MODEL"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
	ResourceHandle<Model> ModelHandle;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_VARIANTS"), EDITCONDITION(ModelHandle),
	    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_VARIANTS"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
	std::vector<TerrainFoliageVariant> ModelVariants;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MESH"), EDITCONDITION(!ModelHandle),
	    CATEGORY("CATEGORY_ASSET_REFERENCES"))
	ResourceHandle<Mesh> MeshHandle;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CARD_PRESET"),
	    EDITCONDITION(!ModelHandle), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
	ETerrainFoliageCardPreset CardPreset = ETerrainFoliageCardPreset::None;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_TREE_WIND"), EDITCONDITION(ModelHandle || CardPreset == None),
	    CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
	bool EnableTreeWind = false;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_LOD1_MESH"), EDITCONDITION(!ModelHandle && CardPreset == None),
	    CATEGORY("CATEGORY_DETAIL_LOD"))
	ResourceHandle<Mesh> Lod1MeshHandle;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1.0, 1000.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_LOD1_DISTANCE"),
	    CATEGORY("CATEGORY_DETAIL_LOD"))
	f32 Lod1Distance = 45.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_BILLBOARD_MATERIAL"), EDITCONDITION(ModelHandle || CardPreset == None),
	    CATEGORY("CATEGORY_DETAIL_LOD"))
	ResourceHandle<MaterialInterface> BillboardMaterialHandle;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1.0, 1000.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_BILLBOARD_DISTANCE"),
	    CATEGORY("CATEGORY_DETAIL_LOD"))
	f32 BillboardDistance = 100.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 100.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_LOD_FADE"),
	    CATEGORY("CATEGORY_DETAIL_LOD"))
	f32 LodCrossFadeDistance = 8.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CANOPY_NORMALS"), EDITCONDITION(ModelHandle || CardPreset == None),
	    CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
	bool UseSphericalCanopyNormals = false;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_GRASS_SHADING"), TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_GRASS_SHADING"),
	    EDITCONDITION(ModelHandle), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
	bool UseGrassShading = false;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CLUMP_DRYNESS"),
	    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_CLUMP_DRYNESS"), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
	f32 ClumpDryness = 0.35f;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 0.5, 0.01), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CLUMP_BRIGHTNESS"),
	    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_CLUMP_BRIGHTNESS"), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
	f32 ClumpBrightnessVariation = 0.13f;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1000.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_START_DISTANCE"),
	    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_START_DISTANCE"), EDITCONDITION(!ModelHandle && CardPreset != None), CATEGORY("CATEGORY_DETAIL_LOD"))
	f32 StartDistance = 0.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MATERIAL"),
	    CATEGORY("CATEGORY_ASSET_REFERENCES"))
	ResourceHandle<MaterialInterface> MaterialHandle;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(5.0, 1000.0, 5.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CULL_DISTANCE"),
	    CATEGORY("CATEGORY_DETAIL_LOD"))
	f32 CullDistance = 120.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1000.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_FADE_DISTANCE"),
	    CATEGORY("CATEGORY_DETAIL_LOD"))
	f32 FadeDistance = 0.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1000.0, 5.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_DENSITY_FALLOFF_DISTANCE"),
	    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_DENSITY_FALLOFF_DISTANCE"), CATEGORY("CATEGORY_DETAIL_LOD"))
	f32 DensityFalloffDistance = 0.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_CAST_SHADOW"), CATEGORY("CATEGORY_SHADOW"))
	bool CastShadows = true;

	PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1000.0, 5.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_SHADOW_DISTANCE"),
	    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_SHADOW_DISTANCE"), EDITCONDITION(CastShadows), CATEGORY("CATEGORY_SHADOW"))
	f32 ShadowDistance = 0.0f;
};

struct FoliageTypeCreateDesc : public ResourceCreateDesc
{
};

CLASS()
class ENGINE_API FoliageTypeAsset : public Resource
{
	REFLECT_CLASS()
	DECLARE_RESOURCE(FoliageTypeAsset)

private:
	using DESC = FoliageTypeCreateDesc;
	FoliageTypeAsset() : Resource(EResourceType::FoliageType) {}
	virtual ~FoliageTypeAsset() = default;

public:
	static constexpr const wchar_t* FileSuffix = L".bamfoliage.json";

	virtual EResult Initialize(void* arg = nullptr) override;
	virtual void Free() override {}
	static FoliageTypeAsset* Create(void* arg = nullptr);

	static bool IsFoliageTypeFile(const std::filesystem::path& path);
	bool SaveToFile(const std::filesystem::path& path) const;
	bool LoadFromFile(const std::filesystem::path& path);
	[[nodiscard]] archive::ArchiveResult ReadArchive(const archive::IArchive& ar) override;

	const FoliageTypeSettings& GetSettings() const { return m_Settings; }
	bool SetSettings(const FoliageTypeSettings& settings);

private:
	PROPERTY(EDITABLE)
	FoliageTypeSettings m_Settings;
};

END
