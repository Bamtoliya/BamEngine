#pragma once

#include "ComponentAnnotations.h"
#include "Mesh.h"
#include "Model.h"
#include "MaterialInterface.h"
#include "TerrainLayerAsset.h"
#include "FoliageTypeAsset.h"
#include "ResourceHandle.h"
#include <array>
#include <string>
#include <vector>
#include "BoundingBox.h"
#include "RHITexture.h"
#include "PixelRect.h"

namespace Engine
{
	struct FoliageDrawSource;
	struct TerrainColorBake;
	// 청크 LOD·프러스텀 컬링·지연 스트리밍 프레임 통계(직렬화 제외).
	struct TerrainChunkStats
	{
		uint32 TotalChunks = 0;
		uint32 LoadedChunks = 0;
		uint32 VisibleChunks = 0;
		uint32 CulledChunks = 0;
		uint32 UnloadedChunks = 0;
		std::array<uint32, 4> LodChunkCounts{ 0, 0, 0, 0 };
	};

	// 청크 하나의 런타임 메타데이터 및 LOD 0/1/2/3 메시 풀(직렬화 제외).
	struct TerrainChunkRuntime
	{
		uint32 ChunkX = 0;
		uint32 ChunkZ = 0;
		uint32 MinVertexX = 0;
		uint32 MaxVertexX = 0;
		uint32 MinVertexZ = 0;
		uint32 MaxVertexZ = 0;
		vec2 UVOffset{ 0.0f, 0.0f };
		vec2 UVScale{ 1.0f, 1.0f };
		BoundingBox LocalBounds{};
		bool IsLoaded = false;
		uint32 CurrentLOD = 4; // 주 뷰포트 최신 LOD 요약(초기 미평가 센티넬 = MaxLODLevels)
		std::array<std::shared_ptr<Mesh>, 4> LodMeshes{};
		std::shared_ptr<Mesh> WaterMesh;
		std::vector<std::pair<uint64, uint32>> PassLODs; // 패스별 독립 LOD 이력(다중 뷰포트 히스테리시스 격리)

		uint32 GetPassLOD(uint64 passKey, uint32 fallback) const
		{
			for (const auto& [key, lod] : PassLODs)
				if (key == passKey) return lod;
			return fallback;
		}

		void SetPassLOD(uint64 passKey, uint32 lod)
		{
			for (auto& [key, stored] : PassLODs)
			{
				if (key == passKey) { stored = lod; return; }
			}
			PassLODs.emplace_back(passKey, lod);
		}
	};

	// 지형 속성 맵 값. 파일에 정수로 저장되므로 순서를 바꾸지 않는다.
	enum class ETerrainAttribute : uint8
	{
		None = 0,
		Blocked = 1, // 이동 불가(보이지 않는 마스크)
		Water = 2,   // 물가·얕은 물(실제 수면 메시와 별개)
		Hole = 3     // 지형 구멍(픽셀 절단 및 그림자 제외)
	};

	// 멀티 타일 비동기 디스크 스트리밍 런타임 상태(L4-2, 직렬화 제외).
	enum class ETerrainTileStreamState : uint8
	{
		Loaded = 0,
		LoadingAsync,
		Unloaded
	};

	// 지형 레이어 칸(스플랫 채널 하나)이 참조하는 레이어 에셋. 정의 자체는 TerrainLayerAsset이 가지며 여러 지형이 공유한다.
	// 인스펙터가 목록 요소를 구조체 단위로 편집하므로 핸들 하나를 구조체로 감싼다.
	STRUCT()
	struct TerrainLayerSlot
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_LAYER_ASSET"))
		ResourceHandle<TerrainLayerAsset> Layer;

		bool operator==(const TerrainLayerSlot& other) const = default;
	};

	// 지형 레이어·경사·높이 기반 프로시저럴 잔디/식생 배치 규칙(L5-1).
	STRUCT()
	struct TerrainFoliageLayer
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ENABLED"))
		bool Enabled = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_USE_FOLIAGE_TYPE"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		bool UseFoliageType = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_TYPE"), EDITCONDITION(UseFoliageType),
		    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_TYPE"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<FoliageTypeAsset> TypeHandle;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MODEL"), EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<Model> ModelHandle;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_VARIANTS"), EDITCONDITION(!UseFoliageType && (ModelHandle)),
		    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_VARIANTS"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		std::vector<TerrainFoliageVariant> ModelVariants;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MESH"), EDITCONDITION(!UseFoliageType && (!ModelHandle)),
		    CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<Mesh> MeshHandle;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CARD_PRESET"),
		    EDITCONDITION(!UseFoliageType && (!ModelHandle)), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
		ETerrainFoliageCardPreset CardPreset = ETerrainFoliageCardPreset::None;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_TREE_WIND"), EDITCONDITION(!UseFoliageType && (ModelHandle || CardPreset == None)),
		    CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
		bool EnableTreeWind = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_LOD1_MESH"), EDITCONDITION(!UseFoliageType && (!ModelHandle && CardPreset == None)),
		    CATEGORY("CATEGORY_DETAIL_LOD"))
		ResourceHandle<Mesh> Lod1MeshHandle;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1.0, 1000.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_LOD1_DISTANCE"),
		    EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_DETAIL_LOD"))
		f32 Lod1Distance = 45.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_BILLBOARD_MATERIAL"), EDITCONDITION(!UseFoliageType && (ModelHandle || CardPreset == None)),
		    CATEGORY("CATEGORY_DETAIL_LOD"))
		ResourceHandle<MaterialInterface> BillboardMaterialHandle;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1.0, 1000.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_BILLBOARD_DISTANCE"),
		    EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_DETAIL_LOD"))
		f32 BillboardDistance = 100.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 100.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_LOD_FADE"),
		    EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_DETAIL_LOD"))
		f32 LodCrossFadeDistance = 8.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CANOPY_NORMALS"), EDITCONDITION(!UseFoliageType && (ModelHandle || CardPreset == None)),
		    CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
		bool UseSphericalCanopyNormals = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_GRASS_SHADING"), TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_GRASS_SHADING"),
		    EDITCONDITION(!UseFoliageType && ModelHandle), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
		bool UseGrassShading = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CLUMP_DRYNESS"),
		    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_CLUMP_DRYNESS"), EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
		f32 ClumpDryness = 0.35f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 0.5, 0.01), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CLUMP_BRIGHTNESS"),
		    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_CLUMP_BRIGHTNESS"), EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
		f32 ClumpBrightnessVariation = 0.13f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1000.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_START_DISTANCE"),
		    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_START_DISTANCE"), EDITCONDITION(!UseFoliageType && !ModelHandle && CardPreset != None), CATEGORY("CATEGORY_DETAIL_LOD"))
		f32 StartDistance = 0.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MATERIAL"),
		    EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		ResourceHandle<MaterialInterface> MaterialHandle;

		// 배치 기준 스플랫 레이어 인덱스(0~7).
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0, 7), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_TERRAIN_LAYER"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		uint32 TargetTerrainLayer = 0;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MIN_WEIGHT"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		f32 MinLayerWeight = 0.35f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_WEIGHTED_DENSITY"), CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		bool ScaleDensityByLayerWeight = false;

		// m^2당 후보 밀도(레이어당 최대 MaxInstancesPerLayer 상한 적용).
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.005, 4.0, 0.01), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_DENSITY"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		f32 Density = 0.15f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MIN_HEIGHT"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		f32 MinHeight = 0.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MAX_HEIGHT"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		f32 MaxHeight = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 90.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MIN_SLOPE"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		f32 MinSlopeDeg = 0.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 90.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MAX_SLOPE"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		f32 MaxSlopeDeg = 35.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.1, 10.0, 0.05), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MIN_SCALE"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		f32 MinScale = 0.8f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.1, 10.0, 0.05), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_MAX_SCALE"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		f32 MaxScale = 1.3f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_ALIGN_NORMAL"),
		    CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		bool AlignToNormal = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0, 0.05), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_NORMAL_ALIGN_STRENGTH"),
		    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_NORMAL_ALIGN_STRENGTH"), EDITCONDITION(AlignToNormal), CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		f32 NormalAlignStrength = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(5.0, 1000.0, 5.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_CULL_DISTANCE"),
		    EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_DETAIL_LOD"))
		f32 CullDistance = 120.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1000.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_FADE_DISTANCE"),
		    EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_DETAIL_LOD"))
		f32 FadeDistance = 0.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1000.0, 5.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_DENSITY_FALLOFF_DISTANCE"),
		    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_DENSITY_FALLOFF_DISTANCE"), EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_DETAIL_LOD"))
		f32 DensityFalloffDistance = 0.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_CAST_SHADOW"), EDITCONDITION(!UseFoliageType), CATEGORY("CATEGORY_SHADOW"))
		bool CastShadows = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1000.0, 5.0), DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_SHADOW_DISTANCE"),
		    TOOLTIP("TOOLTIP_TERRAIN_FOLIAGE_SHADOW_DISTANCE"), EDITCONDITION(!UseFoliageType && CastShadows), CATEGORY("CATEGORY_SHADOW"))
		f32 ShadowDistance = 0.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_SEED"), CATEGORY("CATEGORY_FOLIAGE_PLACEMENT"))
		uint32 Seed = 1001u;

		bool operator==(const TerrainFoliageLayer& other) const = default;
	};

	// 산출된 식생 인스턴스 하나(지형 로컬 좌표, 직렬화 제외).
	struct TerrainFoliageInstance
	{
		vec3 LocalPosition{ 0.0f };
		vec3 LocalNormal{ 0.0f, 1.0f, 0.0f };
		f32 Yaw = 0.0f;
		f32 Scale = 1.0f;
		uint32 LayerIndex = 0;
		uint32 VariantIndex = 0;
	};

	// 비파괴 지형 편집 레이어(L7-4: BaseHeightData 위 가중 델타 합성, 직렬화 제외).
	struct TerrainEditLayer
	{
		std::string Name = "Sculpt";
		bool Visible = true;
		f32 Weight = 1.0f;
		std::vector<f32> HeightDelta;
	};

	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_TERRAIN"), CATEGORY("CATEGORY_RENDER"))
	struct TerrainComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_WIDTH"), CATEGORY("CATEGORY_TERRAIN_GEOMETRY"))
		f32 Width = 128.0f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_LENGTH"), CATEGORY("CATEGORY_TERRAIN_GEOMETRY"))
		f32 Length = 128.0f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MAX_HEIGHT"), CATEGORY("CATEGORY_TERRAIN_GEOMETRY"))
		f32 MaxHeight = 30.0f;

		// 그리드 가로/세로 분할 수. 정점은 (Resolution+1)^2이며 상한은 MaxResolution(1024 → 정점 1025)이다.
		PROPERTY(EDITABLE, RANGE(1, 1024), DISPLAY_NAME("PROP_RESOLUTION"), CATEGORY("CATEGORY_TERRAIN_GEOMETRY"))
		uint32 Resolution = 128;

		static constexpr uint32 MaxResolution = 1024;
		// 스플랫 레이어: 최대 8개. 레이어 0~3은 SplatData, 4~7은 SplatDataExtra(각각 정점당 RGBA8)에 담는다.
		static constexpr uint32 MaxLayers = 8;
		static constexpr uint32 LayersPerPlane = 4;
		static constexpr uint32 MaxChunkCountPerAxis = 16;
		static constexpr uint32 MaxLODLevels = 4;

		// ── 청크 분할 · 거리 기반 LOD · 스트리밍 설정 (ALLOW_MISSING으로 기존 씬 JSON 100% 하위 호환) ──
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_ENABLE_CHUNK_LOD"), CATEGORY("CATEGORY_TERRAIN_LOD"))
		bool EnableChunkLOD = true;

		// 축당 청크 분할 수(기본 4 → 4x4=16청크). 1이면 기존 단일 GridMesh 경로로 폴백한다.
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1, 16), DISPLAY_NAME("PROP_TERRAIN_CHUNK_COUNT_PER_AXIS"),
		    CATEGORY("CATEGORY_TERRAIN_LOD"))
		uint32 ChunkCountPerAxis = 4;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_LOD0_DISTANCE"), CATEGORY("CATEGORY_TERRAIN_LOD"))
		f32 LOD0Distance = 80.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_LOD1_DISTANCE"), CATEGORY("CATEGORY_TERRAIN_LOD"))
		f32 LOD1Distance = 180.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_LOD2_DISTANCE"), CATEGORY("CATEGORY_TERRAIN_LOD"))
		f32 LOD2Distance = 350.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_LOD_HYSTERESIS"), CATEGORY("CATEGORY_TERRAIN_LOD"))
		f32 LODHysteresis = 8.0f;

		// 청크 스트리밍 로드 거리 임계치(<= 0이면 거리 제한 없이 전체 청크 활성).
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_STREAMING_LOAD_DISTANCE"),
		    CATEGORY("CATEGORY_TERRAIN_LOD"))
		f32 StreamingLoadDistance = 0.0f;

		// ── 표면 셰이딩 고도화 (L1: Height-based Blending · 원거리 매크로 타일링, ALLOW_MISSING 하위 호환) ──
		// 높이 기반 레이어 블렌딩 대비(0 = 순수 선형 블렌딩, 값이 클수록 높이맵 경계가 선명해진다).
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_TERRAIN_HEIGHT_BLEND_CONTRAST"),
		    CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		f32 HeightBlendContrast = 0.25f;

		// 원거리 매크로 타일링 배율(예: 0.2 = 5배 넓은 반복 길이로 반복 무늬 완화).
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.05, 1.0, 0.01), DISPLAY_NAME("PROP_TERRAIN_MACRO_TILING_SCALE"),
		    CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		f32 MacroTilingScale = 0.2f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 500.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_MACRO_BLEND_START"),
		    CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		f32 MacroBlendStartDistance = 40.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1000.0, 1.0), DISPLAY_NAME("PROP_TERRAIN_MACRO_BLEND_END"),
		    CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		f32 MacroBlendEndDistance = 140.0f;

		// 원거리 매크로 타일링 혼합 강도(0 = 비활성).
		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0, 0.01), DISPLAY_NAME("PROP_TERRAIN_MACRO_BLEND_STRENGTH"),
		    CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		f32 MacroBlendStrength = 0.5f;

		// ── 절벽 및 이동 차단 규칙 (R4-1) ──
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_APPLY_CLIFF_LAYER"), CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		bool ApplyCliffLayer = true;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0, 7), DISPLAY_NAME("PROP_TERRAIN_CLIFF_LAYER_INDEX"), CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		uint32 CliffLayerIndex = 1;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 89.0, 0.5), DISPLAY_NAME("PROP_TERRAIN_CLIFF_START_SLOPE"), CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		f32 CliffStartSlopeDeg = 38.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 89.0, 0.5), DISPLAY_NAME("PROP_TERRAIN_CLIFF_END_SLOPE"), CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		f32 CliffEndSlopeDeg = 56.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 89.0, 0.5), DISPLAY_NAME("PROP_TERRAIN_WALKABLE_MAX_SLOPE"), CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		f32 WalkableMaxSlopeDeg = 45.0f;

		// ── 멀티 타일 랜드스케이프 · 비동기 스트리밍 · 원거리 프록시 (L4, ALLOW_MISSING 하위 호환) ──
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_TILE_X"), CATEGORY("CATEGORY_TERRAIN_STREAMING"))
		int32 TileX = 0;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_TILE_Z"), CATEGORY("CATEGORY_TERRAIN_STREAMING"))
		int32 TileZ = 0;

		// 핀 고정 시 거리 기반 타일 언로드를 건너뛰고 항상 로드 상태를 유지한다.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_TILE_PINNED"), CATEGORY("CATEGORY_TERRAIN_STREAMING"))
		bool IsTilePinned = false;

		// 타일 단위 비동기 디스크 스트리밍 거리(<= 0이면 타일 언로드 비활성).
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_TILE_STREAMING_DISTANCE"),
		    CATEGORY("CATEGORY_TERRAIN_STREAMING"))
		f32 TileStreamingDistance = 0.0f;

		// 이 거리를 넘는 초원거리 타일은 청크 대신 단일 저해상도 프록시 메시로 대체한다(<= 0이면 비활성).
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_PROXY_LOD_DISTANCE"),
		    CATEGORY("CATEGORY_TERRAIN_STREAMING"))
		f32 ProxyLodDistance = 0.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_MATERIAL_HANDLE"), CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		ResourceHandle<MaterialInterface> TerrainMaterial;

		// 지형에 칠한 물(WaterHeightData)의 머티리얼(R6c-1). 비어 있으면 Engine://Material/WaterMaterial.bammat.json.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_WATER_MATERIAL"), CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		ResourceHandle<MaterialInterface> WaterMaterial;

		// 엔진 기본 지형 머티리얼(추적되는 엔진 리소스). 머티리얼이 비어 있거나 찾지 못한 지형도 이것으로 그린다.
		static constexpr const wchar_t* DefaultMaterialUri = L"Engine://Material/TerrainMaterial.bammat.json";

		// 레이어 칸. i번째 항목의 에셋이 스플랫 레이어 i의 정의이며, MaxLayers(8)를 넘는 항목은 쓰지 않는다. 에셋이 없으면 기본 이름을 쓴다.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_LAYERS"), CATEGORY("CATEGORY_TERRAIN_SURFACE"))
		std::vector<TerrainLayerSlot> Layers;

		// 프로시저럴 식생/잔디 배치 규칙 목록(L5-1).
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_FOLIAGE_LAYERS"), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
		std::vector<TerrainFoliageLayer> FoliageLayers;

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_GPU_FOLIAGE"), CATEGORY("CATEGORY_TERRAIN_FOLIAGE"))
		bool EnableGpuFoliage = false;

		// 높이·스플랫을 담은 .bamterrain 파일(가상 URI). 비어 있으면 씬을 처음 저장할 때 씬 옆에 만든다. 이전 씬에는 없다.
		PROPERTY(READONLY, ALLOW_MISSING, DISPLAY_NAME("PROP_TERRAIN_DATA_PATH"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		std::string DataPath;

		// 복구 스냅샷 전용: 스냅샷을 쓰는 동안만 채워지는 임시 데이터 파일(절대 경로). 복원 시 이 파일을 읽고 비운다.
		// 일반 씬 저장에서는 항상 비어 있으며, DataPath(원본 파일)는 바꾸지 않는다.
		PROPERTY(ALLOW_MISSING)
		std::string RecoveryDataPath;

		// ── 데이터 파일 동기화 (런타임 전용) ──
		// LoadedDataPath: 마지막으로 읽기를 시도했거나 쓴 경로. DataPath와 다르면 TerrainSystem이 다시 읽는다.
		// IsDataDirty: 마지막 저장 이후 높이·스플랫을 편집했다. 씬 저장 때 파일을 다시 쓴다.
		std::string LoadedDataPath;
		bool IsDataDirty = false;

		// ── 런타임 GPU/CPU 리소스 (직렬화 제외) ──
		std::shared_ptr<Mesh> GridMesh;
		std::shared_ptr<Mesh> ProxyMesh;
		// DXR 반사·ProbeGI TLAS용 높이·ColorBake 베이킹 지형 메시(직렬화 제외).
		std::shared_ptr<Mesh> RaytracedMesh;
		uint64 RaytracedMeshSignature = 0;
		uint64 RaytracedMeshPendingSignature = 0;
		uint64 RaytracedMeshBakedColorGen = 0;
		f32 RaytracedMeshRebuildDelay = 0.0f;
		std::shared_ptr<Mesh> SingleWaterMesh;
		ETerrainTileStreamState TileStreamState = ETerrainTileStreamState::Loaded;
		bool IsTileManuallyUnloaded = false;
		bool IsUsingProxyLod = false;
		std::vector<f32> HeightData = {};
		std::shared_ptr<RHITexture> HeightmapTexture = nullptr;
		bool IsDirty = false;
		// 타일 수면 높이맵(W2): -1.0f이면 수면 없음, [0..1]은 MaxHeight 기준 정규화 수면 높이. 비어 있으면 수면 없음.
		std::vector<f32> WaterHeightData = {};
		// 런타임 유체/수체 접촉 젖음 마스크(W4, 직렬화 제외): 0=건조, 1=물에 닿아 젖음.
		std::vector<uint8> RuntimeWaterWetMask = {};
		bool IsWaterDirty = true;
		// ── 스플랫 맵 (4채널 레이어 가중치: R=잔디, G=암석, B=흙, A=자갈) ──
		std::vector<uint8> SplatData = {}; // 레이어 0~3: (Resolution + 1)^2 * 4 바이트 (RGBA)
		// 레이어 4~7: SplatData와 같은 배치. SplatmapExtraTexture로 올라가 terrainPS가 읽는다.
		std::vector<uint8> SplatDataExtra = {};
		// 속성 맵: 정점당 ETerrainAttribute 1바이트. 시각 레이어와 별개로 게임 의미(차단·물)를 칠한다. NavGrid가 읽는다(T4).
		std::vector<uint8> AttributeData = {};
		std::shared_ptr<RHITexture> SplatmapTexture = nullptr;      // 레이어 0~3
		std::shared_ptr<RHITexture> SplatmapExtraTexture = nullptr; // 레이어 4~7 (IsSplatDirty로 함께 갱신)
		std::shared_ptr<RHITexture> HoleMaskTexture = nullptr;      // 구멍 마스크(R8_UNORM: 255=Hole, 0=Solid)
		bool IsSplatDirty = false;
		bool IsAttributeDirty = false;
		std::optional<PixelRect> HeightDirtyRegion;
		std::optional<PixelRect> SplatDirtyRegion;
		std::optional<PixelRect> AttributeDirtyRegion;
		// ColorBake(WorldEnvironmentQualityPlan.md 3절): 높이·스플랫·구멍 텍스처를 제자리에서 갱신할 때마다 올린다. 굽기 키에 들어간다.
		uint64 ColorBakeDataVersion = 0;
		std::shared_ptr<TerrainColorBake> ColorBake;

		// ── 청크 분할 · LOD · 스트리밍 런타임 캐시 (직렬화 제외) ──
		std::vector<TerrainChunkRuntime> Chunks;
		uint32 BuiltChunkCountPerAxis = 0;
		uint32 BuiltChunkResolution = 0;
		f32 BuiltChunkWidth = 0.0f;
		f32 BuiltChunkLength = 0.0f;
		f32 BuiltChunkMaxHeight = -1.0f;
		bool ChunkBoundsDirty = true;
		TerrainChunkStats ChunkStats{};

		// ── 프로시저럴 식생 런타임 캐시 (L5, 직렬화 제외) ──
		static constexpr uint32 MaxFoliageInstancesPerLayer = 4096;
		std::vector<TerrainFoliageInstance> FoliageInstances;
		// 카메라 주변 셀 생성: 셀별 배치를 캐시하고 컬링 반경 밖 셀은 비운다. FoliageInstances는 활성 셀을 이은 결과다.
		static constexpr f32 FoliageCellSize = 64.0f;
		std::vector<std::vector<TerrainFoliageInstance>> FoliageCellInstances;
		std::vector<uint8> FoliageCellActive;
		// 셀 단위 독립 드로우 소스 캐시(안 B: 카메라 이동 시 변경된 셀만 GPU 버퍼 생성/해제).
		std::vector<std::vector<std::shared_ptr<FoliageDrawSource>>> FoliageCellDrawSources;
		std::vector<uint8> FoliageCellDrawBuilt;
		bool IsFoliageDirty = true;
		uint64 FoliageGeneration = 0;
		uint64 FoliageConfigHash = 0;
		uint64 FoliageModelStateHash = 0;
		mat4 FoliageDrawWorld{ 1.0f };
		std::vector<std::shared_ptr<FoliageDrawSource>> FoliageDrawSources;

		// ── 비파괴 편집 레이어 스택 (L7-4, 직렬화 제외) ──
		std::vector<f32> BaseHeightData;
		std::vector<TerrainEditLayer> EditLayers;
		int32 ActiveEditLayerIndex = -1; // -1이면 HeightData 직접 편집, >= 0이면 해당 레이어 델타 누적 후 재합성

		void MarkHeightDirty()
		{
			IsDirty = true;
			ChunkBoundsDirty = true;
			IsFoliageDirty = true;
			HeightDirtyRegion.reset();
		}

		void MarkHeightDirty(const PixelRect& region)
		{
			if (region.IsEmpty()) return;

			if (!IsDirty)
			{
				HeightDirtyRegion = region;
			}
			else if (HeightDirtyRegion)
			{
				auto& dirty = *HeightDirtyRegion;
				dirty.minX = (std::min)(dirty.minX, region.minX);
				dirty.minY = (std::min)(dirty.minY, region.minY);
				dirty.maxX = (std::max)(dirty.maxX, region.maxX);
				dirty.maxY = (std::max)(dirty.maxY, region.maxY);
			}

			IsDirty = true;
			ChunkBoundsDirty = true;
			IsFoliageDirty = true;
		}

		void MarkSplatDirty()
		{
			IsSplatDirty = true;
			IsFoliageDirty = true;
			SplatDirtyRegion.reset();
		}

		void MarkSplatDirty(const PixelRect& region)
		{
			if (region.IsEmpty()) return;
			if (!IsSplatDirty)
			{
				SplatDirtyRegion = region;
			}
			else if (SplatDirtyRegion)
			{
				auto& dirty = *SplatDirtyRegion;
				dirty.minX = (std::min)(dirty.minX, region.minX);
				dirty.minY = (std::min)(dirty.minY, region.minY);
				dirty.maxX = (std::max)(dirty.maxX, region.maxX);
				dirty.maxY = (std::max)(dirty.maxY, region.maxY);
			}
			IsSplatDirty = true;
			IsFoliageDirty = true;
		}

		void MarkAttributeDirty()
		{
			IsAttributeDirty = true;
			IsFoliageDirty = true;
			AttributeDirtyRegion.reset();
		}

		void MarkAttributeDirty(const PixelRect& region)
		{
			if (region.IsEmpty()) return;
			if (!IsAttributeDirty)
			{
				AttributeDirtyRegion = region;
			}
			else if (AttributeDirtyRegion)
			{
				auto& dirty = *AttributeDirtyRegion;
				dirty.minX = (std::min)(dirty.minX, region.minX);
				dirty.minY = (std::min)(dirty.minY, region.minY);
				dirty.maxX = (std::max)(dirty.maxX, region.maxX);
				dirty.maxY = (std::max)(dirty.maxY, region.maxY);
			}
			IsAttributeDirty = true;
			IsFoliageDirty = true;
		}
		void MarkWaterDirty()
		{
			IsWaterDirty = true;
		}
	};
}
