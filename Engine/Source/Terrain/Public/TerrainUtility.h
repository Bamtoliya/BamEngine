#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "Mesh.h"
#include "BoundingBox.h"
#include "FrustumCuller.h"
#include "ResourceHandle.h"
#include <entt/entity/registry.hpp>
#include <cstddef>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

BEGIN(Engine)

struct TerrainComponent;
struct LandscapeComponent;
struct TerrainFoliageInstance;
struct TerrainFoliageLayer;
struct TerrainFoliageVariant;
struct FoliagePartInstanceTarget;
class Model;
class MaterialInterface;
struct ModelRenderPart;
enum class ETerrainFoliageCardPreset : uint8;
struct SplineComponent;
enum class ETerrainAttribute : uint8;
struct TerrainSurfaceSample
{
	f32 WorldY = 0.0f;
	f32 NormHeight = 0.0f;
	ETerrainAttribute Attribute{};
	entt::entity TileEntity = entt::null;
};

struct FoliagePartBounds
{
	BoundingBox LocalBounds;
	mat4 ModelLocalTransform{ 1.0f };
};
enum class ETerrainBrushMode : uint8
{
	Raise = 0,
	Lower,
	Smooth,
	Flatten,
	Noise,
	Terrace,
	Ramp,
	Erode,
	Pinch,
	Clay
};
// 브러시 감쇠 커브(L7-1).
enum class ETerrainFalloffCurve : uint8
{
	Smooth = 0,
	Linear,
	Spherical,
	Tip
};
// 그레이스케일 알파 스탬프(L7-1: 0~1 정규화).
struct TerrainAlphaStamp
{
	uint32 Width = 0;
	uint32 Height = 0;
	std::vector<f32> Data;

	bool IsValid() const { return Width > 0 && Height > 0 && Data.size() == static_cast<std::size_t>(Width) * Height; }
};
// 영역 복사/붙여넣기 스탬프(L7-3: 중심 기준 높이 오프셋 + 선택적 스플랫 가중치).
struct TerrainRegionStamp
{
	uint32 Width = 0;
	uint32 Height = 0;
	f32 Radius = 10.0f;
	std::vector<f32> HeightOffsets; // 정점당 중심 높이 대비 상대 오프셋(정규화 0~1 공간)
	std::vector<uint8> Splat0;      // RGBA8 (레이어 0~3)
	std::vector<uint8> Splat1;      // RGBA8 (레이어 4~7)
	bool HasSplat = false;

	bool IsValid() const { return Width > 0 && Height > 0 && HeightOffsets.size() == static_cast<std::size_t>(Width) * Height; }
};

// 랜드스케이프 영역 버퍼에서 모을 채널 마스크(드래그 중 불필요한 채널 할당·복사를 건너뛴다).
enum class ETerrainRegionChannels : uint8
{
	None = 0,
	Heights = 1 << 0,
	Splat = 1 << 1,
	Attributes = 1 << 2,
	WaterHeights = 1 << 3,
	HeightsAndSplat = Heights | Splat,
	HeightsWaterAndAttributes = Heights | WaterHeights | Attributes,
	All = Heights | Splat | Attributes | WaterHeights
};
inline constexpr bool HasTerrainRegionChannel(ETerrainRegionChannels mask, ETerrainRegionChannels flag)
{
	return (static_cast<uint8>(mask) & static_cast<uint8>(flag)) != 0;
}

END

ENABLE_BITMASK_OPERATORS(Engine::ETerrainRegionChannels)

BEGIN(Engine)

// 랜드스케이프 정점 격자의 한 영역을 타일 경계와 무관하게 담는 버퍼(R2-1, PaintContext 방식).
// 랜드스케이프 정점 좌표: 타일 (TileX, TileZ)의 로컬 정점 (x, z)는 (TileX·Resolution + x, TileZ·Resolution + z)이다.
// 이웃 타일의 경계 정점은 같은 좌표를 가지므로 버퍼에서 한 칸이다. 행 우선(z * Width + x) 배치다.
struct TerrainRegionBuffer
{
	int32 MinX = 0;
	int32 MinZ = 0;
	uint32 Width = 0;
	uint32 Height = 0;
	uint32 Resolution = 0;
	ETerrainRegionChannels Channels = ETerrainRegionChannels::All;
	f32 TileWidth = 0.0f;  // 랜드스케이프 공유 설정(브러시가 정점 위치·높이를 계산할 때 쓴다)
	f32 TileLength = 0.0f;
	f32 MaxHeight = 0.0f;
	std::vector<f32> Heights;
	std::vector<uint8> Splat0;     // RGBA8 (레이어 0~3)
	std::vector<uint8> Splat1;     // RGBA8 (레이어 4~7)
	std::vector<uint8> Attributes; // 정점당 ETerrainAttribute
	std::vector<f32> WaterHeights; // 정점당 수면 높이(W2, <0이면 수면 없음)
	std::vector<uint8> Coverage;   // 1이면 타일이 있는 정점. 0인 정점은 쓰지 않는다.

	// 모은 시점의 값. 분배할 때 이 값과 달라진 정점만 쓰므로, 모으고 바로 나눠 쓰면 타일 데이터가 그대로다.
	std::vector<f32> OriginalHeights;
	std::vector<uint8> OriginalSplat0;
	std::vector<uint8> OriginalSplat1;
	std::vector<uint8> OriginalAttributes;
	std::vector<f32> OriginalWaterHeights;
	std::vector<entt::entity> Tiles; // 영역에 걸친 타일

	std::size_t Index(int32 x, int32 z) const { return static_cast<std::size_t>(z - MinZ) * Width + static_cast<std::size_t>(x - MinX); }
};

enum class ETerrainWaterBrushMode : uint8
{
	RaiseWater = 0,
	LowerWater,
	FlattenWater,
	EraseWater
};

struct TerrainBrushParams
{
	ETerrainBrushMode Mode = ETerrainBrushMode::Raise;
	f32 Radius = 10.0f;
	f32 Strength = 5.0f;
	f32 Falloff = 0.5f;
	f32 TargetHeight = 0.0f;
	f32 NoiseScale = 0.08f;
	uint32 NoiseSeed = 1337u;
	f32 TerraceSteps = 8.0f;
	// 계단 라이저 날카로움(0~1). 1이면 가장 가까운 단으로 끊어 맞추고(라이저 1칸, 비스듬하면 톱니), 작을수록 단 사이를 smoothstep으로 이어
	// 라이저가 경사에 비례해 여러 칸에 걸친다(등고선을 따라 매끄럽다). 값은 단 높이 중 이어 붙이는 비율의 보수(1 − 폭)다.
	f32 TerraceSharpness = 0.5f;
	// 스트로크 시작 때의 정규화 높이를 격자 정점 (x, z)로 조회한다(단일 지형은 타일 정점, 랜드스케이프는 전역 정점 좌표). 없거나 false면 지금 높이.
	// Terrace는 목표를 이 높이로 정해, 오래 눌러도 매 프레임 다시 끊어 맞추며 라이저가 1칸으로 좁아지지 않는다.
	const std::function<bool(int32 x, int32 z, f32& outHeight)>* StrokeStartHeight = nullptr;
	// L7-1: 커스텀 폴오프 · 알파 스탬프 · 지터 · 스페이싱
	ETerrainFalloffCurve FalloffCurve = ETerrainFalloffCurve::Smooth;
	const TerrainAlphaStamp* AlphaStamp = nullptr;
	f32 StampRotationDeg = 0.0f;
	bool FollowStrokeDirection = false;
	f32 RotationJitterDeg = 0.0f;
	f32 ScaleJitter = 0.0f;
	f32 Spacing = 0.0f;       // 0이면 연속 적용, >0이면 Radius * Spacing 간격으로 스탬프
	f32 StrokeAngleRad = 0.0f;
	uint32 DabIndex = 0;
	// L7-3: 대칭(Mirror) 스컬프트
	bool MirrorX = false;
	bool MirrorZ = false;
};

// 페인트 자동 마스크(L2-2): 지정한 정규화 높이(0~1)·경사각(도) 범위 안의 정점만 칠한다.
struct TerrainPaintMask
{
	bool UseHeightMask = false;
	f32 MinHeight = 0.0f;
	f32 MaxHeight = 1.0f;
	bool UseSlopeMask = false;
	f32 MinSlopeDeg = 0.0f;
	f32 MaxSlopeDeg = 90.0f;
};

// 절차적 지형 생성 설정(L2-3).
enum class ETerrainNoiseType : uint8
{
	Fbm = 0,
	Ridged,
	Billow
};
struct TerrainProceduralParams
{
	ETerrainNoiseType Type = ETerrainNoiseType::Fbm;
	uint32 Seed = 1337u;
	f32 Frequency = 3.0f;
	uint32 Octaves = 5;
	f32 Lacunarity = 2.0f;
	f32 Persistence = 0.5f;
	f32 Amplitude = 0.7f;
	f32 BaseHeight = 0.15f;
};

// 침식 필터 설정(L2-3: 열 침식 / 수력 침식).
struct TerrainErosionParams
{
	uint32 Iterations = 40;
	f32 TalusAngleDeg = 35.0f;
	f32 ThermalRate = 0.4f;
	uint32 Droplets = 8000;
	f32 ErosionRate = 0.3f;
	f32 DepositionRate = 0.3f;
	f32 Evaporation = 0.02f;
	uint32 Seed = 42u;
};

// 스플라인 기반 지형 높이 변형 설정(L3-1: 도로 평탄화·성토·강바닥 절토·U자 하천 수로).
enum class ETerrainSplineDeformMode : uint8
{
	Flatten = 0,
	RaiseOnly,
	LowerOnly,
	RiverChannel
};
struct TerrainSplineDeformParams
{
	ETerrainSplineDeformMode Mode = ETerrainSplineDeformMode::Flatten;
	f32 Width = 6.0f;         // 중심 평탄/수로 폭(m)
	f32 FalloffWidth = 4.0f;  // 외곽 감쇠 폭(m)
	f32 HeightOffset = 0.0f;  // 스플라인 높이 기준 오프셋(m, 음수면 강바닥 깊이)
	f32 Strength = 1.0f;      // 변형 적용 강도(0~1)
	uint32 SamplesPerSegment = 16;
};

// 스플라인 급경사 절벽 구간에서 자동 검출한 폭포(ParticleFluidVolumeComponent) 배치 정보.
struct TerrainWaterfallPlacement
{
	vec3 WorldCenter{ 0.0f };
	vec3 BoundsHalfExtents{ 8.0f, 10.0f, 8.0f };
	vec3 EmitterOffset{ 0.0f, 6.0f, 0.0f };
	vec3 EmitterHalfExtents{ 2.2f, 0.35f, 0.55f };
	vec3 InitialVelocity{ 0.0f, -1.8f, 2.0f };
	f32 DropHeight = 0.0f;
	f32 MaxSlopeDeg = 0.0f;
};

// 스플라인 기반 자동 레이어·속성 페인팅 설정(L3-2).
struct TerrainSplinePaintParams
{
	f32 Width = 6.0f;
	f32 FalloffWidth = 3.0f;
	bool PaintLayer = true;
	uint32 TargetLayer = 2;
	f32 LayerIntensity = 1.0f;
	bool PaintAttribute = false;
	uint8 Attribute = 2; // ETerrainAttribute::Water
	uint32 SamplesPerSegment = 16;
};

// 비파괴 Heightfield 레시피 연산자(L6-1: 월드 좌표 연속 노이즈·워핑·침식 조합).
enum class ETerrainProceduralOpType : uint8
{
	Fbm = 0,
	Ridged,
	Billow,
	Voronoi,
	DomainWarp,
	Terrace,
	Clamp,
	ThermalErosion,
	HydraulicErosion
};
enum class ETerrainOpBlendMode : uint8
{
	Replace = 0,
	Add,
	Subtract,
	Multiply,
	Min,
	Max
};
struct TerrainProceduralOp
{
	ETerrainProceduralOpType Type = ETerrainProceduralOpType::Fbm;
	ETerrainOpBlendMode Blend = ETerrainOpBlendMode::Add;
	bool Enabled = true;
	uint32 Seed = 1337u;
	f32 Frequency = 0.02f; // 월드 미터 기준 주파수(타일 간 경계 연속성 보장)
	uint32 Octaves = 5;
	f32 Lacunarity = 2.0f;
	f32 Persistence = 0.5f;
	f32 Amplitude = 0.5f;
	f32 ParamA = 0.0f;     // DomainWarp 강도 / Terrace 계단 수 / Clamp Min / Thermal TalusDeg / Hydraulic Droplets
	f32 ParamB = 1.0f;     // Clamp Max / Thermal Iterations / Hydraulic ErosionRate
};
struct TerrainProceduralRecipe
{
	f32 BaseHeight = 0.15f;
	std::vector<TerrainProceduralOp> Ops;
};

// 바이옴 규칙 기반 자동 스플랫·속성 베이크 규칙(L6-2).
struct TerrainBiomeRule
{
	uint32 TargetLayer = 0;
	f32 MinHeight = 0.0f;
	f32 MaxHeight = 1.0f;
	f32 HeightFalloff = 0.08f;
	f32 MinSlopeDeg = 0.0f;
	f32 MaxSlopeDeg = 90.0f;
	f32 SlopeFalloffDeg = 8.0f;
	f32 Weight = 1.0f;
	bool MarkWaterBelowHeight = false;
	f32 WaterLevel = 0.15f;
	bool MarkBlockedAboveSlope = false;
	f32 BlockedSlopeDeg = 55.0f;
};

// CPU-only recipe results. Preview never owns live terrain meshes, textures or scene components.
struct TerrainTilePreview
{
	entt::entity Entity = entt::null;
	int32 TileX = 0, TileZ = 0;
	uint32 Resolution = 0;
	std::vector<f32> HeightData, BaseHeightData;
	std::vector<uint8> SplatData, SplatDataExtra, AttributeData;
	std::vector<uint32> FoliageCounts;
	uint64 InputHash = 0;
};

struct TerrainWorldPreview
{
	std::vector<TerrainTilePreview> Tiles;
	const entt::registry* Owner = nullptr;
	entt::entity Landscape = entt::null;
	uint64 LandscapeHash = 0;
	bool ApplyAutoSplat = false;
};

class ENGINE_API TerrainUtility
{
public:
	// 지정한 가로/세로 크기와 분할 해상도로 XZ 평면 그리드 Mesh를 생성하여 반환합니다.
	static Mesh* CreateGridMesh(float width, float length, uint32 resolution);
	// vertexColorAlpha가 있으면(정점 수와 같은 크기, 행 우선) 정점 색 A에 넣는다(물 수체의 정지 수심, R6c-3).
	static Mesh* CreateGridMesh(float width, float length, uint32 segmentsX, uint32 segmentsZ, bool reverseWinding, const std::vector<f32>* vertexColorAlpha = nullptr);
	// 전체 그리드 [0..resolution] 중 [minVertexX..maxVertexX] x [minVertexZ..maxVertexZ] 서브영역을 lodStep 간격으로 샘플링한 청크 Mesh를 생성한다.
	// skirtDepth > 0이면 인접 LOD 경계 크랙(T-junction)을 막기 위해 4변 아래로 스커트 띠를 추가한다.
	static Mesh* CreateChunkGridMesh(float width, float length, uint32 resolution, uint32 minVertexX, uint32 maxVertexX, uint32 minVertexZ, uint32 maxVertexZ, uint32 lodStep, float skirtDepth = 0.0f);
	// 초원거리 타일 대체용 저해상도 프록시 메시(최대 16x16 분할)를 생성한다(L4-2).
	static Mesh* CreateProxyGridMesh(float width, float length, uint32 resolution, float skirtDepth = 0.0f);
	// DXR 반사·ProbeGI TLAS용 3D 높이·법선·ColorBake 정점 색이 구워진 지형 메시를 생성한다.
	static Mesh* CreateRaytracedTerrainMesh(const TerrainComponent& terrain, uint32 maxSegments = 128u);
	// 청크 또는 전체 타일 범위에서 수면이 지형보다 높은 셀만 모아 수면 Mesh를 생성한다(W2). 수면이 없으면 nullptr.
	static Mesh* CreateWaterMesh(const TerrainComponent& terrain, uint32 minVertexX, uint32 maxVertexX, uint32 minVertexZ, uint32 maxVertexZ);
	// 스플라인 경로를 따라 강(River) 수면 리본 메시(VertexMaterial::color에 Flow Vector 인코딩)를 생성한다(W3).
	// sceneRegistry와 conformToTerrain이 주어지면 각 분할 링이 실제 지형 표면 높이를 샘플링해 곡면 지형에 밀착하고 경사 법선·유속 가속을 계산한다.
	// outOutlines가 있으면 닫힌 볼륨 옆면(R6b)용 가장자리 고리(CreateWaterSkirtMesh 약속의 방향)를 채운다.
	static Mesh* CreateRiverSplineMesh(const SplineComponent& spline, const mat4& splineWorldMatrix, f32 width, f32 flowSpeed, uint32 subdivisions = 48,
		std::vector<std::vector<vec3>>* outOutlines = nullptr, const entt::registry* sceneRegistry = nullptr,
		bool conformToTerrain = false, f32 terrainSurfaceOffset = 0.35f, f32 slopeFlowBoost = 1.5f);
	// 수면 가장자리 고리마다 아래로 내려가는 옆면 메시(닫힌 볼륨, R6b). 각 고리는 닫혀 있고, 위에서 볼 때 바깥 법선이 (dz, 0, -dx)가 되는 방향이다
	// (격자라면 -Z 변을 +X로 먼저 지나는 방향). xyz는 수면 가장자리 로컬 위치, w는 그 아래 옆면 바닥의 로컬 Y.
	// 옆면 정점의 texCoord.y는 수면에서 내려온 깊이(윗줄 0)이고, 물 VS가 윗줄만 파도로 움직인다.
	// waterDepths가 있으면(고리·점마다) 그 위치의 정지 수심을 정점 색 A에 넣는다(윗줄 파도 감쇠를 수면 가장자리와 맞춤, R6c-3).
	static Mesh* CreateWaterSkirtMesh(const std::vector<std::vector<vec4>>& outlines, const std::vector<std::vector<f32>>* waterDepths = nullptr);
	// 인접한 두 지형 타일(a에서 b로 향하는 방향 dirX/dirZ ∈ {-1,0,1})의 공유 경계 높이·스플랫 심을 평균 동기화한다(L4-1).
	static bool SyncTileEdgeSeam(TerrainComponent& a, TerrainComponent& b, int32 dirX, int32 dirZ);
	// 씬 내에서 편집된 타일 엔티티와 인접한 4방향 타일(TileX±1, TileZ±1)의 경계 심을 자동 동기화한다(L4-1).
	static uint32 SyncSceneTerrainSeams(entt::registry& registry, entt::entity editedEntity);
	// 부모 엔티티에 LandscapeComponent가 있는 지형이 랜드스케이프 타일이다. 타일이 아니면 entt::null(R1-2).
	static entt::entity FindOwningLandscape(const entt::registry& registry, entt::entity terrainEntity);
	static bool IsLandscapeTile(const entt::registry& registry, entt::entity terrainEntity) { return FindOwningLandscape(registry, terrainEntity) != entt::null; }
	// 랜드스케이프가 소유해 타일에 써 넣는 TerrainComponent 프로퍼티 이름. 타일 인스펙터는 이 항목을 읽기 전용으로 보인다(R1-2).
	static std::span<const char* const> GetLandscapeOwnedTerrainProperties();
	// 모든 랜드스케이프의 공유 설정과 격자 Transform(TileX·TileZ 오프셋, 회전 없음, 스케일 1)을 자식 타일에 쓴다(R1-2).
	static void SyncLandscapeTiles(entt::registry& registry);
	// 랜드스케이프 정점 좌표 [minX, maxX] x [minZ, maxZ](양 끝 포함)의 높이·스플랫·속성을 버퍼 하나로 모은다(R2-1).
	// 경계 정점은 (TileZ, TileX)가 가장 작은 타일의 값을 쓴다. 스플랫·속성이 없는 타일은 EnsureLayerData 기본값으로 채우며 타일은 바꾸지 않는다.
	static bool GatherLandscapeRegion(const entt::registry& registry, entt::entity landscape, int32 minX, int32 minZ, int32 maxX, int32 maxZ,
		TerrainRegionBuffer& out, ETerrainRegionChannels channels = ETerrainRegionChannels::All);
	// 모은 시점과 달라진 정점만, 그 정점을 가진 모든 타일에 쓰고 바뀐 범위만 더티로 표시한다. 바뀐 타일 수를 돌려준다(R2-1).
	static uint32 ScatterLandscapeRegion(entt::registry& registry, const TerrainRegionBuffer& region);
	// 영역 버퍼에 직접 적용하는 브러시(R2-2). 위치는 랜드스케이프 로컬 공간(타일 (0, 0)의 중심이 원점)이다.
	// 단일 지형 함수와 같은 핵심을 쓴다. 편집 레이어와 대칭(Mirror)은 다루지 않는다. 결과는 ScatterLandscapeRegion으로 타일에 쓴다.
	static bool ApplyBrush(TerrainRegionBuffer& region, const vec3& localPos, const TerrainBrushParams& params, float dt);
	static bool ApplyRamp(TerrainRegionBuffer& region, const vec3& localStart, const vec3& localEnd, f32 radius, f32 falloff);
	static bool ApplyPaint(TerrainRegionBuffer& region, const vec3& localPos, uint32 targetLayer, f32 radius, f32 intensity, f32 falloff, const TerrainPaintMask& mask = {});
	static bool ApplyAttributePaint(TerrainRegionBuffer& region, const vec3& localPos, uint8 attribute, f32 radius);
	static bool ApplyWaterBrush(TerrainRegionBuffer& region, const vec3& localPos, ETerrainWaterBrushMode mode, f32 radius, f32 strength, f32 falloff, f32 dt);
	static bool PasteTerrainRegion(TerrainRegionBuffer& region, const vec3& localPos, const TerrainRegionStamp& stamp, f32 strength = 1.0f, f32 falloff = 0.35f, bool pasteSplat = true);
	// 두 타일의 격자와 월드 변환이 경계 높이 샘플을 공유할 수 있는지 검사한다.
	static bool CanShareTerrainNormalEdge(const TerrainComponent& a, const TerrainComponent& b,
		const mat4& aWorld, const mat4& bWorld, int32 dirX, int32 dirZ);
	// 청크 좌표 (chunkX, chunkZ)의 정점 인덱스 범위와 전체 지형 기준 UV 서브영역을 계산한다.
	static bool ComputeChunkRange(uint32 resolution, uint32 chunkCountPerAxis, uint32 chunkX, uint32 chunkZ, uint32& outMinVertexX, uint32& outMaxVertexX, uint32& outMinVertexZ, uint32& outMaxVertexZ, vec2& outUVOffset, vec2& outUVScale);
	// 청크 범위의 높이 데이터를 기반으로 로컬 공간 AABB를 계산한다.
	static bool ComputeChunkLocalBounds(const TerrainComponent& terrain, uint32 minVertexX, uint32 maxVertexX, uint32 minVertexZ, uint32 maxVertexZ, BoundingBox& outLocalBounds);
	// 로컬 AABB를 월드 행렬로 변환해 월드 AABB를 계산한다.
	static bool ComputeChunkWorldBounds(const BoundingBox& localBounds, const mat4& worldMatrix, BoundingBox& outWorldBounds);
	// 점(카메라)에서 AABB까지의 최단 거리를 계산한다(내부면 0).
	static f32 ComputeDistanceToBoundingBox(const vec3& point, const BoundingBox& bounds);
	// 거리와 이전 LOD, 히스테리시스를 고려해 0..3 LOD 레벨을 선택한다.
	static uint32 SelectChunkLOD(f32 distance, uint32 previousLOD, f32 lod0Distance, f32 lod1Distance, f32 lod2Distance, f32 hysteresis);
	// 스트리밍 로드 거리 임계치(<= 0이면 항상 로드)와 히스테리시스로 청크 활성/로드 여부를 결정한다.
	static bool ShouldChunkBeLoaded(f32 distance, bool currentlyLoaded, f32 loadDistance, f32 hysteresis);
	// 프러스텀과 청크 월드 AABB의 교차 여부를 판정한다.
	static bool IsChunkVisibleInFrustum(const Frustum& frustum, const BoundingBox& worldBounds);
	// 월드 피킹 좌표와 브러시 파라미터를 기반으로 CPU 높이 데이터를 갱신합니다.
	static bool ApplyBrush(TerrainComponent& terrain, const glm::vec3& hitWorldPos, const glm::mat4& worldMatrix, const TerrainBrushParams& params, float dt);
	// 커스텀 감쇠 커브(Smooth/Linear/Spherical/Tip)를 [0..1] 정규화 거리로 평가한다(L7-1).
	static f32 EvaluateFalloff(f32 normalizedDist, f32 falloff, ETerrainFalloffCurve curve);
	// 그레이스케일 알파 스탬프를 바이리니어 샘플링한다(L7-1, UV [0..1]).
	static f32 SampleAlphaStamp(const TerrainAlphaStamp& stamp, f32 u, f32 v);
	// 내장 알파 스탬프 프리셋을 생성한다(L7-1: 1=SoftStar, 2=Crater, 3=RidgeNoise, 4=SquareSoft).
	static TerrainAlphaStamp MakeBuiltinAlphaStamp(uint32 presetIndex, uint32 size = 64);
	// 이미지 파일(PNG/JPG/BMP/RAW)에서 그레이스케일 알파 스탬프를 로드한다(L7-1).
	static bool LoadAlphaStampFromFile(const std::wstring& filePath, TerrainAlphaStamp& outStamp);
	// 월드 XZ 좌표에서 지형 표면의 월드 높이(outWorldY)와 정규화 높이(outNormHeight)를 바이리니어 샘플링한다(L7-2).
	static bool SampleHeightWorld(const TerrainComponent& terrain, const glm::mat4& worldMatrix, f32 worldX, f32 worldZ, f32& outWorldY, f32* outNormHeight = nullptr);
	// 씬 내 활성 지형 타일들 중 월드 XZ 좌표를 포함하는 타일에서 높이와 속성을 샘플링한다(W0).
	static bool SampleSceneHeightWorld(const entt::registry& registry, f32 worldX, f32 worldZ, TerrainSurfaceSample& outSample);
	// 지형 특정 구간의 높이 오프셋과 스플랫 가중치를 스탬프로 복사한다(L7-3).
	static bool CopyTerrainRegion(const TerrainComponent& terrain, const vec3& centerWorldPos, const glm::mat4& worldMatrix, f32 radius, TerrainRegionStamp& outStamp, bool includeSplat = true);
	// 복사해 둔 영역 스탬프를 대상 위치에 블렌딩하여 붙여넣는다(L7-3).
	static bool PasteTerrainRegion(TerrainComponent& terrain, const vec3& centerWorldPos, const glm::mat4& worldMatrix, const TerrainRegionStamp& stamp, f32 strength = 1.0f, f32 falloff = 0.35f, bool pasteSplat = true);
	// 비파괴 편집 레이어 스택을 초기화(현재 HeightData를 Base로 스냅샷)한다(L7-4).
	static bool InitializeEditLayers(TerrainComponent& terrain);
	// 새 비파괴 편집 레이어를 추가하고 인덱스를 반환한다(L7-4).
	static uint32 AddEditLayer(TerrainComponent& terrain, const std::string& name);
	// Base + 가시 편집 레이어 델타를 재합성하여 HeightData를 갱신한다(L7-4).
	static bool RecompositeEditLayers(TerrainComponent& terrain);
	// HeightData를 직접 바꾼 뒤 바뀐 샘플만 BaseHeightData를 재계산한다(클램프로 값이 같은 지점은 유지).
	static bool RebaseEditLayers(TerrainComponent& terrain);
	// 현재 합성된 HeightData로 편집 레이어를 병합(Bake)하고 레이어 스택을 비운다(L7-4).
	static bool BakeEditLayers(TerrainComponent& terrain);
	// 두 월드 좌표 사이를 선형 경사로(Ramp)로 연결한다(L2-2).
	static bool ApplyRamp(TerrainComponent& terrain, const vec3& startWorldPos, const vec3& endWorldPos, const glm::mat4& worldMatrix, f32 radius, f32 falloff);
	// 절차적 노이즈(fBM/Ridged/Billow)로 전체 높이맵을 생성한다(L2-3).
	static bool GenerateProceduralHeightmap(TerrainComponent& terrain, const TerrainProceduralParams& params);
	// 안식각 기반 열 침식(Thermal Erosion) 필터를 적용한다(L2-3).
	static bool ApplyThermalErosion(TerrainComponent& terrain, const TerrainErosionParams& params);
	// 결정적 물방울 기반 수력 침식(Hydraulic Erosion) 필터를 적용한다(L2-3).
	static bool ApplyHydraulicErosion(TerrainComponent& terrain, const TerrainErosionParams& params);
	// 스플라인 경로를 따라 지형 높이를 평탄화·성토·절토·U자 하천 수로로 변형한다(L3-1).
	static bool ApplySplineDeform(TerrainComponent& terrain, const glm::mat4& terrainWorldMatrix, const SplineComponent& spline, const glm::mat4& splineWorldMatrix, const TerrainSplineDeformParams& params);
	// 스플라인 경로를 따라 스플랫 레이어 및 속성 맵을 자동 페인팅한다(L3-2).
	static bool ApplySplinePaint(TerrainComponent& terrain, const glm::mat4& terrainWorldMatrix, const SplineComponent& spline, const glm::mat4& splineWorldMatrix, const TerrainSplinePaintParams& params);
	// 스플라인의 모든 제어점을 활성 지형 표면 높이(+ heightOffset)에 밀착시킨다. enforceDownhill이 true면 상류→하류 단조 하강을 보장한다.
	static bool SnapSplineToTerrain(const entt::registry& registry, SplineComponent& spline, const glm::mat4& splineWorldMatrix, f32 heightOffset = 0.25f, bool enforceDownhill = false);
	// 고지대 시작점(startWorldPos)에서 지형 최대 경사 하강(Steepest Descent) 방향을 따라 목표 수위(minEndWorldY)까지 자연 하천 유로 월드 점열을 추적한다.
	static bool TraceDownhillRiverPath(const entt::registry& registry, const vec3& startWorldPos, f32 minEndWorldY, f32 stepDistance, uint32 maxControlPoints, std::vector<vec3>& outWorldPoints);
	// 스플라인 경로에서 급경사 절벽 낙하 구간을 검출해 폭포(ParticleFluidVolumeComponent) 최적 배치 정보를 산출한다.
	static bool DetectSplineWaterfallDrop(const entt::registry& registry, const SplineComponent& spline, const glm::mat4& splineWorldMatrix, f32 riverWidth, f32 minSlopeDeg, f32 minDropHeight, TerrainWaterfallPlacement& outPlacement);
	static Mesh* CreateFoliageCardMesh(ETerrainFoliageCardPreset preset);
	// 파트와 사용 가능한 LOD의 경계를 합치고 모델 원점 기준의 반경을 구한다. 실패 시 출력은 변경하지 않는다.
	static bool ComputeFoliageModelBounds(std::span<const FoliagePartBounds> parts, BoundingBox& outBounds, f32& outRadius);
	// 상주 정적 모델의 파트와 LOD1을 준비한다. 실패 시 출력은 변경하지 않으며 GPU 버퍼는 검사하지 않는다.
	[[nodiscard]] static EResult PrepareFoliageModelParts(const Model& model, const ResourceHandle<MaterialInterface>& materialOverride,
		std::vector<ModelRenderPart>& outParts, BoundingBox& outBounds, f32& outRadius, bool& outHasWpo,
		std::wstring_view root = {});
	// billboardMesh는 엔진의 [-1, 1] QuadMesh여야 하고 배치 인스턴스는 양의 스케일을 사용해야 한다.
	// 실패 시 출력은 변경하지 않는다.
	[[nodiscard]] static EResult BuildFoliageModelDrawSources(const Model& model, const TerrainFoliageLayer& layer,
		const ResourceHandle<Mesh>& billboardMesh, const mat4& world, uint32 instanceCount,
		std::vector<FoliagePartInstanceTarget>& outTargets, f32& outRadius, const TerrainFoliageVariant* variant = nullptr);
	static vec3 SampleFoliageRootColor(const TerrainComponent& terrain, const vec3& localPosition, std::span<const vec3> layerColors);
	// 식생 레이어 설정의 변경 감지용 해시를 계산한다(L5-1).
	static uint64 ComputeFoliageConfigHash(const TerrainComponent& terrain);
	static uint64 ComputeFoliageModelStateHash(const TerrainComponent& terrain, const ResourceHandle<Mesh>& billboardMesh);
	// 지형 레이어·높이·경사·속성(Hole/Water 제외)을 기반으로 프로시저럴 식생 인스턴스를 결정적으로 산출한다(L5-1).
	// localRect(최소 X, 최소 Z, 최대 X, 최대 Z; 타일 모서리 기준 m)를 주면 그 영역의 격자점만 만들고 레이어 상한을 두지 않는다.
	// 영역을 나눠 부르면 전체 생성과 같은 위치·변형이 나온다(카메라 주변 셀 생성).
	static bool GenerateFoliageInstances(const TerrainComponent& terrain, std::vector<TerrainFoliageInstance>& outInstances,
		const vec4* localRect = nullptr);
	// 기존 식생 인스턴스 목록을 최신 지형 높이·법선에 재스냅하고 Hole/Water 영역의 인스턴스를 제거한다(L5-2).
	static uint32 ResnapFoliageInstances(const TerrainComponent& terrain, std::vector<TerrainFoliageInstance>& instances);
	// 대표 비파괴 절차적 랜드스케이프 레시피 프리셋(L6-1: 0=Mountain, 1=Canyon, 2=Archipelago).
	static TerrainProceduralRecipe MakeProceduralRecipePreset(uint32 presetIndex, uint32 seed = 1337u);
	// 기본 바이옴 자동 스플랫 규칙 세트(저지대 흙/평지 잔디/절벽 암석/고지대 설원 + 수면·절벽 속성).
	static std::vector<TerrainBiomeRule> MakeDefaultBiomeRules();
	static std::vector<TerrainBiomeRule> MakeDefaultBiomeRules(const TerrainComponent& terrain);
	static std::vector<TerrainBiomeRule> MakeDefaultBiomeRules(const LandscapeComponent& landscape);
	// 월드 좌표(worldOriginXZ) 기준 연속 평가로 비파괴 Heightfield 레시피를 실행한다(L6-1, L6-3).
	static bool EvaluateProceduralRecipe(TerrainComponent& terrain, const TerrainProceduralRecipe& recipe, const vec2& worldOriginXZ = vec2(0.0f));
	// 높이·경사 규칙 기반으로 8레이어 스플랫맵과 Water/Blocked 속성맵을 자동 베이크한다(L6-2).
	static bool ApplyBiomeAutoSplat(TerrainComponent& terrain, const std::vector<TerrainBiomeRule>& rules, bool preserveHoles = true);
	static bool PreviewWorldProceduralTiles(entt::registry& registry, entt::entity landscape, const TerrainProceduralRecipe& recipe,
		const std::vector<TerrainBiomeRule>& biomeRules, bool applyAutoSplat, TerrainWorldPreview& out);
	// Validate the entire preview before committing. Success consumes the preview.
	static bool ApplyWorldProceduralPreview(entt::registry& registry, TerrainWorldPreview& preview);
	// 씬의 모든 멀티 타일에 동일 레시피·바이옴을 월드 연속 좌표로 일괄 생성한다(L6-3).
	// landscape의 타일만 생성한다. entt::null이면 랜드스케이프에 속하지 않은 지형만 생성한다(R1-4).
	static uint32 GenerateWorldProceduralTiles(entt::registry& registry, entt::entity landscape, const TerrainProceduralRecipe& recipe, const std::vector<TerrainBiomeRule>& biomeRules, bool applyAutoSplat = true);
	// 높이맵을 읽어 terrain.HeightData를 채운다(크기가 다르면 바이리니어로 맞춘다). PNG 등은 16비트까지, .raw·.r16은 리틀 엔디언 uint16 정사각형이다.
	// 넓은 문자 경로로 읽으므로 한글 경로를 쓸 수 있다. 실패하면 기존 높이를 바꾸지 않는다.
	static bool LoadHeightmapFromFile(TerrainComponent& terrain, const std::wstring& filePath);
	// 현재 높이를 16비트로 내보낸다. 확장자가 .raw·.r16이면 RAW, 그 외에는 16비트 그레이스케일 PNG다.
	static bool SaveHeightmapToFile(const TerrainComponent& terrain, const std::wstring& filePath);
	// 스플랫 레이어(0~7)를 칠한다. 월드 피킹 좌표를 worldMatrix의 역행렬로 지형 로컬 좌표로 바꾸므로 이동·회전한 지형에서도 위치가 맞는다.
	// radius는 로컬 단위다(균일 배율 기준). 칠한 정점의 8개 가중치 합은 255로 정규화한다. 바뀐 정점이 있으면 true.
	static bool ApplyPaint(TerrainComponent& terrain, const vec3& hitWorldPos, const glm::mat4& worldMatrix, uint32 targetLayer, f32 radius, f32 intensity, f32 falloff, const TerrainPaintMask& mask = {}, bool mirrorX = false, bool mirrorZ = false);
	// 속성 맵(ETerrainAttribute)을 반경 안 정점에 그대로 칠한다. 바뀐 정점이 있으면 true.
	static bool ApplyAttributePaint(TerrainComponent& terrain, const vec3& hitWorldPos, const glm::mat4& worldMatrix, uint8 attribute, f32 radius);
	// 타일 수면 높이맵 브러시(W2). 올리기·낮추기·평탄화는 클릭한 물과 이어진 분지를 수위 하나로 채운다(R6c-1b).
	// 채우기는 브러시 반경 × WaterFillRadiusScale 원 안에서만 퍼진다. 랜드스케이프 영역도 이 반경만큼 모아야 한다.
	static constexpr f32 WaterFillRadiusScale = 4.0f;
	// 칠한 물 메시에서 네 모서리 수면 높이 차이가 정점 간격 × 이 값(기울기, 1 = 45°)보다 큰 칸은 그리지 않는다(수위가 다른 두 물 사이의 벽 방지).
	// 경사를 따라 생긴 단 사이의 완만한 칸은 그린다. 흐르는 물은 강 수체(WaterBodyComponent)를 쓴다.
	static constexpr f32 MaxWaterCellSlope = 1.0f;
	static bool ApplyWaterBrush(TerrainComponent& terrain, const vec3& hitWorldPos, const glm::mat4& worldMatrix, ETerrainWaterBrushMode mode, f32 radius, f32 strength, f32 falloff, f32 dt);
	// 레이어 0~3·4~7 평면과 속성 맵이 현재 해상도 크기인지 맞춘다. 비었으면 기본값(레이어 0 = 255, 나머지 0)으로 채운다.
	// 해상도가 바뀌어 크기가 다르면 최근접 리샘플링한다. 데이터가 바뀌었으면 true.
	static bool EnsureLayerData(TerrainComponent& terrain);
	static bool ResampleHeightData(const std::vector<f32>& source, uint32 sourceResolution, uint32 targetResolution, std::vector<f32>& result);
	static bool TryGetGridLayout(uint32 resolution, uint32& axisCount, std::size_t& sampleCount);
};

END
