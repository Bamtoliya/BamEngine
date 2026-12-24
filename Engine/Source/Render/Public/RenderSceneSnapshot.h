#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"
#include "BoundingBox.h"
#include "CameraBuffer.h"
#include "DirectionalShadowCascades.h"
#include "FoliageRenderData.h"
#include "FogComponent.h"
#include "Light.h"
#include "LightTypes.h"
#include "RenderCommands.h"
#include "RenderTypes.h"
#include "SceneEnvironment.h"
#include "SkyAtmosphereComponent.h"

#include <entt/entity/entity.hpp>
#include <entt/entity/registry.hpp>

#include <array>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

BEGIN(Engine)

class RenderPass;
class Scene;

enum class ESnapshotMeshFlags : uint32
{
	None = 0u,
	CastShadow = 1u << 0,
	ReceiveDecals = 1u << 1,
	ContributeTranslucentDepth = 1u << 2,
	Mirrored = 1u << 3
};

struct SnapshotCameraItem
{
	CameraBuffer Camera{};
	bool HasCamera = false;
	RenderPass* RenderPassPtr = nullptr;
	RenderPassID PassID = INVALID_PASS_ID;
	RenderPassID ViewID = INVALID_PASS_ID;
	bool AcceptsSceneSubmissions = true;
	CameraBuffer LodCamera{};
	bool HasLodCamera = false;
	CameraBuffer UIViewCamera{};
	bool HasUIViewCamera = false;
	Scene* UIScene = nullptr;
	entt::entity UICanvas = entt::null;
	bool FilterUICanvas = false;
	glm::dvec3 CameraWorldPosition{ 0.0, 0.0, 0.0 };
	glm::dvec3 WorldOrigin{ 0.0, 0.0, 0.0 };
	bool HasCameraWorldPosition = false;
};

struct SnapshotMeshItem
{
	uint32 SceneId = 0u;
	uint32 EntityId = 0u;
	uint32 PartId = 0u;
	mat4 WorldMatrix{ 1.0f };
	Mesh* MeshPtr = nullptr;
	MaterialInterface* MaterialPtr = nullptr;
	ResourceHandle<Mesh> MeshHandle;
	ResourceHandle<MaterialInterface> MaterialHandle;
	BoundingBox WorldBounds{};
	bool HasWorldBounds = false;
	uint32 Flags = 0u;
	vec4 CustomData{ 0.0f };
};

// 스킨드 메시의 본 행렬 포인터가 다음 프레임 AnimatorComponent 갱신과 레이스하지 않도록
// 스냅샷 내부에 본 행렬 벡터를 값으로 복사하여 소유한다.
struct SnapshotSkinnedDrawItem
{
	SkinnedDrawCommand Command{};
	std::vector<mat4> OwnedBoneMatrices;

	SnapshotSkinnedDrawItem() = default;

	explicit SnapshotSkinnedDrawItem(const SkinnedDrawCommand& cmd)
		: Command(cmd)
	{
		if (cmd.boneMatrices && !cmd.boneMatrices->empty())
		{
			OwnedBoneMatrices = *cmd.boneMatrices;
			Command.boneMatrices = &OwnedBoneMatrices;
		}
		else
		{
			Command.boneMatrices = nullptr;
		}
	}

	SnapshotSkinnedDrawItem(const SnapshotSkinnedDrawItem& other)
		: Command(other.Command), OwnedBoneMatrices(other.OwnedBoneMatrices)
	{
		Command.boneMatrices = OwnedBoneMatrices.empty() ? nullptr : &OwnedBoneMatrices;
	}

	SnapshotSkinnedDrawItem(SnapshotSkinnedDrawItem&& other) noexcept
		: Command(std::move(other.Command)), OwnedBoneMatrices(std::move(other.OwnedBoneMatrices))
	{
		Command.boneMatrices = OwnedBoneMatrices.empty() ? nullptr : &OwnedBoneMatrices;
		other.Command.boneMatrices = nullptr;
	}

	SnapshotSkinnedDrawItem& operator=(const SnapshotSkinnedDrawItem& other)
	{
		if (this != &other)
		{
			Command = other.Command;
			OwnedBoneMatrices = other.OwnedBoneMatrices;
			Command.boneMatrices = OwnedBoneMatrices.empty() ? nullptr : &OwnedBoneMatrices;
		}
		return *this;
	}

	SnapshotSkinnedDrawItem& operator=(SnapshotSkinnedDrawItem&& other) noexcept
	{
		if (this != &other)
		{
			Command = std::move(other.Command);
			OwnedBoneMatrices = std::move(other.OwnedBoneMatrices);
			Command.boneMatrices = OwnedBoneMatrices.empty() ? nullptr : &OwnedBoneMatrices;
			other.Command.boneMatrices = nullptr;
		}
		return *this;
	}
};

struct SnapshotLightItem
{
	GPULight GpuLight{};
	ELightType Type = ELightType::Directional;
	uint32 SceneId = 0u;
	uint32 EntityId = 0u;
	const Scene* SceneKey = nullptr;
	bool CastsShadows = false;
	bool RaytracedShadow = false;
	bool IsAtmosphereSun = false;
	bool UseInDeferred = true;
	bool IsFlashLight = false;
	bool HasValidGpuDesc = true;
	std::optional<DirectionalShadowSettings> DirectionalShadow;
	std::optional<CameraBuffer> SpotShadowCamera;
	vec4 SpotShadowParams{ 0.0f };
	std::array<CameraBuffer, 6> PointShadowCameras{};
	bool HasPointShadow = false;
	vec4 PointShadowParams{ 0.0f };
};

// SceneEnvironment의 raw 컴포넌트 포인터를 제거한 불변 값 복사본.
struct SnapshotEnvironment
{
	bool HasSky = false;
	SkyAtmosphereData SkyData{};
	SceneCelestialLighting Celestial{};
	bool HasFog = false;
	FogData Fog{};
	bool HasWind = false;
	vec4 WindMotion{ 0.0f };
	f32 SurfaceWetness = 0.0f;
	SceneWeather Weather{};
};

struct SnapshotPostProcess
{
	bool HasVolume = false;
	bool IsUnbound = true;
	f32 Priority = 0.0f;
	std::string PresetName;
	std::string PipelineSettings;
};

struct SnapshotWorldStamp
{
	vec3 Position{ 0.0f };
	f32 Radius = 0.5f;
	f32 Depth = 1.0f;
	f32 Rim = 0.5f;
};

struct SnapshotParticleCollisionView
{
	const Scene* ScenePtr = nullptr;
	wstring Diffuse;
	wstring Normal;
	wstring Position;
	mat4 ViewProj{ 1.0f };
	vec3 CameraPosition{ 0.0f };
};

struct PassDrawSnapshot
{
	using CustomRenderCommand = std::function<EResult(f32, RenderPass*)>;

	std::vector<StaticDrawCommand> StaticDraws;
	std::vector<FoliageDrawBatch> FoliageDraws;
	std::vector<SnapshotSkinnedDrawItem> SkinnedDraws;
	std::vector<SpriteDrawCommand> SpriteDraws;
	std::vector<GpuParticleDrawCommand> GpuParticleDraws;
	std::vector<DynamicGeometryDrawCommand> DynamicGeometryDraws;
	std::vector<UIImageDrawCommand> UIImageDraws;
	std::vector<CustomRenderCommand> CustomCommands;

	void Clear()
	{
		StaticDraws.clear();
		FoliageDraws.clear();
		SkinnedDraws.clear();
		SpriteDraws.clear();
		GpuParticleDraws.clear();
		DynamicGeometryDraws.clear();
		UIImageDraws.clear();
		CustomCommands.clear();
	}

	bool HasAnyDraws() const noexcept
	{
		return !StaticDraws.empty() || !FoliageDraws.empty() || !SkinnedDraws.empty() ||
			!SpriteDraws.empty() || !GpuParticleDraws.empty() || !DynamicGeometryDraws.empty() ||
			!UIImageDraws.empty();
	}

	uint32 GetDrawCount() const noexcept
	{
		return static_cast<uint32>(StaticDraws.size() + FoliageDraws.size() + SkinnedDraws.size() +
			SpriteDraws.size() + GpuParticleDraws.size() + DynamicGeometryDraws.size() + UIImageDraws.size());
	}
};

// Game Thread -> Render Thread 단방향 불변 프레임 스냅샷.
// 추출 완료 후 Render Thread가 소비하는 동안 Game Thread는 이 객체를 수정하지 않는다.
struct ENGINE_API RenderSceneSnapshot
{
	uint64 FrameIndex = 0u;
	f32 DeltaTime = 0.0f;
	f64 TotalTime = 0.0;
	uint32 SnapshotRevision = 0u;

	// Large World Coordinates (LWC) double-precision camera/origin reference for Camera-Relative rendering.
	glm::dvec3 CameraWorldPosition{ 0.0, 0.0, 0.0 };
	glm::dvec3 WorldOrigin{ 0.0, 0.0, 0.0 };
	bool UseCameraRelativeRendering = false;

	std::array<vec4, CameraBuffer::MaxGlobalMaterialParams> GlobalMaterialParams{};
	std::vector<SnapshotWorldStamp> WorldStamps;
	f32 WorldStampRefillRate = 0.0f;

	std::vector<SnapshotCameraItem> ViewportCameras;
	std::map<RenderPassID, PassDrawSnapshot> PassQueues;

	std::vector<GpuParticleUpdateCommand> GpuParticleUpdates;
	std::vector<SnapshotParticleCollisionView> PendingParticleCollisionViews;

	// ECS 직접 추출 페이로드 (라이트, 메시 요약, 대기/환경, 포스트프로세스)
	std::vector<SnapshotMeshItem> ExtractedMeshes;
	std::vector<SnapshotLightItem> Lights;
	bool HasExtractedLights = false;
	SnapshotEnvironment Environment;
	SnapshotPostProcess PostProcess;

	// 버퍼 용량을 유지하며 다음 프레임 추출용으로 초기화한다.
	void Reset(uint64 frameIndex, f32 deltaTime, f64 totalTime);

	void SetCameraRelativeOrigin(const glm::dvec3& cameraWorldPos, const glm::dvec3& worldOrigin = glm::dvec3(0.0)) noexcept
	{
		CameraWorldPosition = cameraWorldPos;
		WorldOrigin = worldOrigin;
		UseCameraRelativeRendering = true;
	}

	// 단일 레지스트리 또는 활성 씬 목록에서 라이트·메시·대기·포스트프로세스 스냅샷을 추출한다.
	void ExtractFromRegistry(const entt::registry& registry, uint32 sceneId = 1u, const Scene* sceneKey = nullptr);
	void ExtractFromScenes(std::span<Scene* const> scenes);

	uint32 GetTotalDrawCount() const noexcept;
	uint64 ComputeContentHash() const noexcept;
};

// Game Thread와 Render Thread 간 1프레임 파이프라이닝용 더블 버퍼(Ping-Pong) 스냅샷 관리자.
// 4상태 머신(Free -> Extracting -> Ready -> Rendering -> Free)으로 교차 프레임 데이터 레이스를 원천 차단한다.
class ENGINE_API DoubleBufferedRenderSnapshot final
{
	NO_COPY(DoubleBufferedRenderSnapshot)
public:
	enum class ESlotState : uint8
	{
		Free = 0,
		Extracting = 1,
		Ready = 2,
		Rendering = 3
	};

	DoubleBufferedRenderSnapshot() = default;
	~DoubleBufferedRenderSnapshot() = default;

	// Game Thread: 쓰기 가능한 핑퐁 슬롯을 획득하고 Reset 후 반환한다.
	// 상대 슬롯이 Render Thread에서 아직 소비 중이면 해제될 때까지 안전하게 대기한다.
	RenderSceneSnapshot& BeginExtract(uint64 frameIndex, f32 deltaTime, f64 totalTime);

	// Game Thread: 추출 완료를 확정하고 슬롯을 Ready 상태로 게시한 뒤 다음 쓰기 슬롯으로 전환한다.
	const RenderSceneSnapshot* EndExtract();

	// Render Thread: FIFO 순서로 다음 Ready 슬롯을 획득하여 Rendering 상태로 전환한다.
	// AbortWaiters() 호출 시 대기 중이었다면 nullptr을 반환한다.
	const RenderSceneSnapshot* AcquireForRender();

	// Render Thread: Ready 슬롯이 있을 때만 비블로킹으로 획득한다. 없으면 nullptr.
	const RenderSceneSnapshot* TryAcquireForRender();

	// Render Thread: 렌더링 완료 후 슬롯을 Free 상태로 반환하여 Game Thread 대기를 해제한다.
	void ReleaseFromRender(const RenderSceneSnapshot* snapshot);

	// 종료/리셋 시 대기 중인 스레드를 깨운다.
	void AbortWaiters();
	void Reset();

	uint32 GetNextWriteSlotIndex() const noexcept;
	uint32 GetNextReadSlotIndex() const noexcept;
	ESlotState GetSlotState(uint32 slotIndex) const noexcept;
	uint64 GetPublishedFrameCount() const noexcept;
	uint64 GetReleasedFrameCount() const noexcept;

private:
	std::array<RenderSceneSnapshot, 2> m_Buffers{};
	mutable std::mutex m_Mutex;
	std::condition_variable m_Cv;
	std::array<ESlotState, 2> m_SlotStates{ ESlotState::Free, ESlotState::Free };
	uint32 m_NextWriteSlot = 0u;
	uint32 m_NextReadSlot = 0u;
	uint32 m_ActiveWriteSlot = 0u;
	bool m_WriteInProgress = false;
	bool m_Aborted = false;
	uint64 m_PublishedCount = 0u;
	uint64 m_ReleasedCount = 0u;
};

END
