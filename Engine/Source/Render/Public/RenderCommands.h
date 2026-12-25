#pragma once

#include "BoundingBox.h"
#include "MaterialInterface.h"
#include "RenderTargetTypes.h"
#include "ResourceHandle.h"
#include "RHIPipelineTypes.h"
#include "Types.h"
#include "UIEllipseMaskGeometry.h"
#include "UIAlphaMaskGeometry.h"
#include "Vertex.h"
#include <array>
#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>
#include <glm/ext/matrix_transform.hpp>

BEGIN(Engine)

// 프레임이 바뀌어도 같은 물체를 가리키는 번호. sceneId가 0이면 프레임 사이의 움직임을 추적하지 않는다.
// 한 엔티티가 여러 드로우를 내는 경우(스플라인 메시의 배치 인스턴스)에는 subId로 드로우를 구분한다.
struct RenderObjectId
{
	uint32 sceneId = 0;
	uint32 entityId = 0;
	uint32 subId = 0;

	bool IsValid() const { return sceneId != 0; }
	// subId가 0이면 (sceneId, entityId)만으로 정해지는 값과 같다.
	uint64 GetKey() const
	{
		return ((static_cast<uint64>(sceneId) << 32u) | entityId) ^ (static_cast<uint64>(subId) * 0x9E3779B97F4A7C15ull);
	}
};

// 지형 텍스처 슬롯(RHI 텍스처 슬롯). 16 이상은 space3(t = 슬롯 - 16)이다. BINDING_LAYOUT.md "지형 바인딩"과 같아야 한다.
inline constexpr uint32 TerrainLayerNormalBaseSlot = MAX_MATERIAL_TEXTURE_SLOTS + 0; // t0~t7, space3 (레이어 0~7 노멀)
inline constexpr uint32 TerrainHeightmapSlot = MAX_MATERIAL_TEXTURE_SLOTS + 8;       // t8, space3
inline constexpr uint32 TerrainSplatSlot = MAX_MATERIAL_TEXTURE_SLOTS + 9;           // t9, space3 (레이어 0~3)
inline constexpr uint32 TerrainSplatExtraSlot = MAX_MATERIAL_TEXTURE_SLOTS + 10;     // t10, space3 (레이어 4~7)
inline constexpr uint32 TerrainHoleMaskSlot = MAX_MATERIAL_TEXTURE_SLOTS + 11;       // t11, space3 (구멍 마스크 R8_UNORM)
inline constexpr uint32 TerrainNormalNeighborBaseSlot = MAX_MATERIAL_TEXTURE_SLOTS + 12; // t12~t15, space3
inline constexpr uint32 TerrainLayerOrmhBaseSlot = MAX_MATERIAL_TEXTURE_SLOTS + 16;  // t16~t23, space3 (레이어 0~7 ORMH)

using HeightfieldNormalNeighbors = std::array<std::shared_ptr<class RHITexture>, 4>;

// 지형 타일의 ColorBake 상태(WorldEnvironmentQualityPlan.md 3절). TerrainComponent가 소유하고 드로우 데이터로 렌더러에 전달한다.
// requestedKey·generation은 RenderThread와 MainThread 간 원자적으로 동기화한다.
struct TerrainColorBake
{
	std::atomic<uint64> requestedKey{ 0 };  // 지형 입력의 해시. 0이면 굽지 않는다.
	uint64 dispatchedKey = 0; // 마지막으로 굽기를 기록한 키
	uint64 completedKey = 0;  // pixels에 들어 있는 결과의 키
	std::atomic<uint64> generation{ 0 };    // 결과가 들어올 때마다 1씩 오른다
	uint32 axisCount = 0;     // 결과 한 변의 정점 수(Resolution + 1)
	std::vector<uint32> pixels; // 정점마다 sRGB RGBA8(R이 하위 바이트), A = 고체 비율. 배치는 높이맵과 같다.
	std::shared_ptr<class RHIBuffer> output;   // GPU 쓰기 버퍼(Storage)
	std::shared_ptr<class RHIBuffer> readback; // CPU 읽기 버퍼
	uint32 bufferAxisCount = 0; // 두 버퍼가 담는 한 변의 정점 수
	bool inFlight = false;    // 읽기를 기다리는 동안 다시 굽거나 버퍼를 바꾸지 않는다
};

struct HeightfieldDrawData
{
	static constexpr uint32 MaxLayers = 8;

	std::shared_ptr<class RHITexture> heightmap;
	std::shared_ptr<class RHITexture> splatmap;      // 레이어 0~3 가중치 (t9, space3)
	std::shared_ptr<class RHITexture> splatmapExtra; // 레이어 4~7 가중치 (t10, space3)
	std::shared_ptr<class RHITexture> holeMask;      // 구멍 마스크 (t11, space3, R8_UNORM)
	std::shared_ptr<class Mesh> gridMesh;
	f32 maxHeight = 0.f;
	vec2 cellSpacing = vec2(1.f);

	// 레이어 i의 알베도(t8+i, space1), 노멀(t0+i, space3), ORMH(t16+i, space3), 반복 길이(m), 색 배율,
	// PBR(x=Roughness, y=Metallic, z=HasNormalMap, w=Flags: bit0=HasORMH, bit1=UseTriplanar, bit2=BC5, bit3=StochasticTiling).
	std::array<class RHITexture*, MaxLayers> layerTextures{};
	std::array<class RHITexture*, MaxLayers> layerNormalTextures{};
	std::array<class RHITexture*, MaxLayers> layerOrmhTextures{};
	std::array<f32, MaxLayers> layerTiling{};
	std::array<vec4, MaxLayers> layerTints{};
	std::array<vec4, MaxLayers> layerPbrParams{};
	// x: HeightBlendContrast, y: MacroTilingScale, z: MacroBlendStartDistance, w: MacroBlendEndDistance
	vec4 shadingParams{ 0.25f, 0.2f, 40.0f, 140.0f };
	// x: MacroBlendStrength, yzw: reserved
	vec4 shadingExtra{ 0.5f, 0.0f, 0.0f, 0.0f };
	std::shared_ptr<const HeightfieldNormalNeighbors> normalNeighbors;
	std::shared_ptr<TerrainColorBake> colorBake; // 없으면 굽지 않는다
};

struct StaticDrawCommand
{
	class Mesh* mesh = { nullptr };
	class MaterialInterface* material = { nullptr };
	mat4 worldMatrix = { glm::identity<mat4>() };
	RenderObjectId objectId{};
	// 월드 행렬 밖에서 정점·배치가 바뀌었는지 알리는 값(MotionHistory.h의 MakeMotionStamp). 프레임 사이에 값이 바뀌면
	// 이전 월드 행렬로 모션 벡터를 만들 수 없으므로 그 프레임은 움직임이 없는 것으로 본다. 0이면 형상이 변하지 않는다.
	uint64 motionStamp = 0;
	uint32 pickingId = 0;
	std::optional<BoundingBox> worldBounds{};
	std::optional<HeightfieldDrawData> heightfield{};
	std::shared_ptr<Mesh> ownedMesh;
	// TLAS를 요청한 씬의 그림자 캐스터일 때만 설정한다. 이번 프레임 TLAS에 들어갔는지는 렌더 시점에
	// RaytracingSceneManager::GetTopLevelCasters로 확인한다.
	const class Scene* raytracedScene = { nullptr };
	uint32 raytracedViewID = 0;
	uint32 raytracedEntityIndex = 0;
    bool raytracedCastShadow = false; // compact geometry submissions only
	// 월드 행렬이 감긴 방향을 뒤집는지. Renderer::SubmitStatic이 정한다.
	bool mirrored = false;
	// false면 G-Buffer 셰이더가 FLAG_RECEIVE_DECALS를 빼고 기록한다(InstanceData pickingData.y = 1).
	bool receiveDecals = true;
	f32 distanceFade = 0.0f; // InstanceData.pickingData.z, 0은 전체 표시
	f32 foliageData = 0.0f; // pickingData.w: 0 일반, 양수 잔디 RGB8 + 1, 음수 나무
	vec4 customData{ 0.0f }; // 나무면 xy에 로컬 최저 Y와 높이의 역수
	bool contributeTranslucentDepth = true;
	std::shared_ptr<const struct FoliageDrawSource> foliageOwner;
};

// 프레임마다 CPU에서 만든 정점으로 그리는 지오메트리 (트레일·리본 등). 정점은 이미 월드 공간이다.
struct DynamicGeometryDrawCommand
{
	std::vector<VertexPosition> positions;
	std::vector<VertexMaterial> attributes; // positions와 같은 개수
	class Texture* texture = { nullptr };
	class MaterialInterface* material = { nullptr };
	ETopology topology = ETopology::TriangleStrip;
	glm::vec4 color = { 1.0f, 1.0f, 1.0f, 1.0f }; // 정점 색에 곱해지는 전체 색
	RenderObjectId objectId{};
	uint32 pickingId = 0;
};

struct SkinnedDrawCommand
{
	class Mesh* mesh = { nullptr };
	class MaterialInterface* material = { nullptr };
	MaterialConstants materialConstants{};
	mat4 worldMatrix = { glm::identity<mat4>() };
	const std::vector<mat4>* boneMatrices = { nullptr };
	vec4 surfaceWetness{ 0.0f }; // x/y: absorbed/surface water, z: vertex mask, w: negative response code.
	RenderObjectId objectId{};
	uint32 pickingId = 0;
	// StaticDrawCommand와 같다. TLAS를 요청한 씬의 그림자 캐스터일 때만 설정하고,
	// 이번 프레임 TLAS에 들어갔는지는 렌더 시점에 RaytracingSceneManager::GetTopLevelCasters로 확인한다.
	const class Scene* raytracedScene = { nullptr };
	uint32 raytracedViewID = 0;
	uint32 raytracedEntityIndex = 0;
    bool raytracedCastShadow = false; // compact geometry submissions only
	// false면 G-Buffer 셰이더가 FLAG_RECEIVE_DECALS를 빼고 기록한다(SceneUBO pickingData.y = 1).
	bool receiveDecals = true;
	std::shared_ptr<Mesh> ownedMesh;
};

struct SpriteDrawCommand
{
	class Mesh* mesh = { nullptr };
	class Texture* texture = { nullptr };
	class MaterialInterface* material = { nullptr };
	mat4 worldMatrix = { glm::identity<mat4>() };
	glm::vec4 color = { 1.0f, 1.0f, 1.0f, 1.0f };
	glm::vec4 uvTransform = { 0.0f, 0.0f, 1.0f, 1.0f };
	RenderObjectId objectId{};
	uint32 pickingId = 0;
	int32 sortingLayerID = 0;
	int32 orderInLayer = 0;
};

// GPU 입자 한 칸(80바이트). gpuParticle.hlsli의 GpuParticleState와 같아야 한다.
// 생성 Compute(gpuParticleSpawnCS)가 칸의 주인이 바뀌거나 멈춘 동안 다시 쓰고, 정점 셰이더(gbufferGpuParticleVS)가 나이로 움직임을 계산한다.
struct GpuParticleState
{
	vec3 position; f32 release; // 지금 위치(시뮬레이션 공간, Compute가 매 프레임 적분). release: 풀리는 시각(시계 초). 음수면 멈추지 않고 birth부터 움직인다
	vec3 velocity; f32 lifetime; // 지금 속도. lifetime 0 이하면 빈 칸이거나 죽은 입자
	vec3 normal; f32 rotation;   // normal: 멈춘 동안 원판 방향(0이면 빌보드)
	vec4 tint;                   // 멈춘 동안의 표면 색(색 전환의 시작 색)
	f32 birth; f32 angularVelocity; uint32 index; uint32 pad;
};
static_assert(sizeof(GpuParticleState) == 80, "GpuParticleState must match gpuParticle.hlsli");

// 생성 Compute 상수(b0, space3). gpuParticleSpawnCS.hlsl과 같아야 한다. 뒤에 뼈 행렬이 boneCount × float4 3개(3×4 행)로 이어진다.
struct GpuParticleSpawnConstants
{
	mat4 world{ 1.0f };            // 지금 이미터 월드 행렬(월드 시뮬레이션이면 생성 위치를 이것으로 옮긴다)
	mat4 invWorld{ 1.0f };         // 로컬 시뮬레이션의 와류·바닥 계산 결과를 로컬로 되돌린다
	vec4 direction{ 0.0f };        // xyz 방출 방향, w 퍼짐 각(라디안)
	vec4 speedLifetime{ 0.0f };    // x·y 속력 최소·최대, z·w 수명 최소·최대
	vec4 rotationShape{ 0.0f };    // x·y 회전 속도 최소·최대, z 형상(EParticleSpawnShape), w 구 반지름
	vec4 boxExtents{ 0.0f };       // xyz 상자 반변
	vec4 emission{ 0.0f };         // x 방출 시작 시각, y 끝 시각(음수면 끝 없음), z 방출률(초당), w 버스트 간격
	vec4 release{ 0.0f };          // x 멈춤 초, y 풀림 기간 초, z orderScale, w 지금 시계(초)
	vec4 surfaceColor{ 1.0f };     // 표면 색 = 이것 × 알베도 텍셀
	vec4 gravityDrag{ 0.0f };      // xyz 중력+부력(시뮬레이션 공간), w 항력
	vec4 windStep{ 0.0f };         // xyz 바람(시뮬레이션 공간), w 이번 적분 초(dt)
	vec4 curlFloor{ 0.0f };        // x 와류 세기, y 주파수, z 흐름 속도, w 바닥 높이(충돌 반경 포함)
	glm::uvec4 counts{ 0u };       // x 칸 수, y 시드, z 버스트 개수, w 뼈 수
	glm::uvec4 control{ 0u };      // x 플래그(GpuParticleSpawnFlag), y 방출 비율(float 비트), z 충돌 응답(EParticleCollisionResponse)
	vec4 collision{ 0.0f };        // x 반발, y 마찰, z 최소 튕김 속력, w 충돌 반경
	mat4 collisionViewProj{ 1.0f }; // 화면 깊이 충돌: G-Buffer를 그린 이전 프레임 카메라. Renderer가 Dispatch 직전에 채운다
	mat4 collisionInvViewProj{ 1.0f }; // D32_FLOAT 깊이 → 월드 좌표 복원용
	vec4 collisionCamera{ 0.0f };  // xyz 그 카메라 위치(Renderer가 채움), w 깊이 두께(이미터)
};
static_assert(sizeof(GpuParticleSpawnConstants) == 480, "GpuParticleSpawnConstants must match gpuParticleSpawnCS.hlsl");

enum GpuParticleSpawnFlag : uint32
{
	GpuParticleSpawnWorldSpace = 1u << 0,   // 생성 위치·속도·법선을 월드로 옮긴다
	GpuParticleSpawnAlignSurface = 1u << 1, // 표면 법선을 방출 방향 기준축으로 쓴다
	GpuParticleSpawnHold = 1u << 2,         // 메시→파티클 즉시 교체: 칸 i = 입자 i, 시계 0에 모두 태어나 노이즈 순서로 풀린다
	GpuParticleSpawnReset = 1u << 3,        // 모든 칸을 다시 쓴다(버퍼를 새로 만들었거나 되감았을 때)
	GpuParticleSpawnNoise = 1u << 4,        // 노이즈 텍스처(t0, space1)가 있다. 없으면 UV 해시
	GpuParticleSpawnAlbedo = 1u << 5,       // 알베도 텍스처(t1, space1)가 있다
	GpuParticleSpawnCurl = 1u << 6,         // 와류(컬 노이즈)를 이동에 더한다
	GpuParticleSpawnFloor = 1u << 7,        // 바닥 평면 충돌(높이 curlFloor.w, 응답 control.z)
	GpuParticleSpawnSceneDepth = 1u << 8,   // 화면 깊이 충돌. 이 장면을 그린 G-Buffer가 없으면 Renderer가 끈다
	GpuParticleSpawnCameraWrap = 1u << 9,   // 카메라 중심 BoxExtents 영역으로 초기 위치·적분을 무한 순환(랩어라운드)한다
};

// 이미터 하나의 생성·적분 Compute. 시뮬레이션 단계마다 하나씩 제출하고 제출 순서대로 실행한다(미리보기는 한 프레임에 여러 단계).
struct GpuParticleUpdateCommand
{
	std::shared_ptr<class RHIBuffer> state;   // GpuParticleState × count (Storage)
	std::shared_ptr<class RHIBuffer> surface; // 표면 표(ByteAddressBuffer). 없으면 nullptr
	const class Scene* scene = nullptr;       // 화면 깊이 충돌에 쓸 G-Buffer를 고른다(같은 장면을 그린 뷰포트만)
	class Texture* noise = { nullptr };
	class Texture* albedo = { nullptr };
	uint32 count = 0;
	bool reset = false;
	std::vector<uint8> constants; // GpuParticleSpawnConstants + 뼈
};

// GPU 입자 그리기 상수(b0, space2). gbufferGpuParticleVS.hlsl의 GpuParticleConstants와 같아야 한다.
struct GpuParticleConstants
{
	mat4 world{ 1.0f };          // 로컬 시뮬레이션이면 이미터 월드 행렬, 월드면 단위 행렬
	vec4 clock{ 0.0f };          // x 지금 시계(초)
	vec4 sizeFlags{ 0.0f };      // x 크기 배율, y 색 전환 초(표면 색 → 수명 색), w 플래그(GpuParticleFlag)
	vec4 sizeStartEnd{ 0.0f };   // xy 시작 크기, zw 끝 크기
	vec4 colorStart{ 1.0f };
	vec4 colorEnd{ 1.0f };
	vec4 subUV{ 1.0f, 1.0f, 1.0f, 0.0f }; // x 열, y 행, z 반복, w 피킹 번호
	vec4 curves[32] = {};        // 정규화 수명 i/31의 x 크기 배율, y 알파 배율
};
static_assert(sizeof(GpuParticleConstants) == 672, "GpuParticleConstants must match gbufferGpuParticleVS.hlsl");

enum GpuParticleFlag : uint32
{
	GpuParticleBillboardNone = 1u << 0, // 카메라를 보지 않고 XY 평면에 눕힌다
	GpuParticleSurfaceDisk = 1u << 1,   // 수평 원판(충격파)
	GpuParticleAlignVelocity = 1u << 2, // 화면에 투영한 속도 방향으로 돌린다
	GpuParticleWeatherOcclusion = 1u << 3, // 탑다운 날씨 차폐 깊이 맵 아래의 입자를 숨긴다
};

// 이미터 하나의 GPU 입자를 인스턴스 그리기 한 번으로 그린다. state는 같은 프레임의 GpuParticleUpdateCommand가 채운다.
struct GpuParticleDrawCommand
{
	class Mesh* mesh = { nullptr };
	class Texture* texture = { nullptr };
	class MaterialInterface* material = { nullptr };
	std::shared_ptr<class RHIBuffer> state;
	uint32 count = 0;
	GpuParticleConstants constants;
	std::optional<BoundingBox> worldBounds{}; // 있으면 카메라 프러스텀 밖에서 그리지 않는다
};

struct UIImageDrawCommand
{
	ResourceHandle<class Texture> textureHandle;
	ResourceHandle<class MaterialInterface> materialHandle;
	mat4 worldMatrix{ 1.0f };
	vec4 color{ 1.0f };
	vec4 uvTransform{ 0.0f, 0.0f, 1.0f, 1.0f };
	vec2 canvasSize{ 1920.0f, 1080.0f };
	std::optional<vec4> clipRect;
	UIEllipseMaskPlanes ellipseMaskPlanes{};
	std::size_t ellipseMaskCount = 0;
	UIAlphaMaskRegions alphaMasks{};
	std::size_t alphaMaskCount = 0;
};
END
