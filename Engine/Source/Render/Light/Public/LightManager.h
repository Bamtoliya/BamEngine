#pragma once

#include "RHI.h"
#include "Light.h"
#include "CameraBuffer.h"
#include "DirectionalShadowCascades.h"
#include "ShadowLightAssignment.h"
#include <span>
#include <optional>
#include <unordered_map>

#define MAX_LIGHTS 1024

struct LightManagerDesc
{
	Engine::RHI* RHI = { nullptr };
};

BEGIN(Engine)
struct RenderSceneSnapshot;

class ENGINE_API LightManager : public Base
{
	NO_COPY(LightManager)
private:
	friend class Runtime;
	static LightManager* CreateInstance(void* arg = nullptr);
	static void BindActiveInstance(LightManager* instance) noexcept;
	static void UnbindActiveInstance(LightManager* instance) noexcept;
public:
	static LightManager* Create(void* arg = nullptr);
	static LightManager& Get();
	static int32_t Destroy();
	static bool IsCreated() noexcept;
private:
	using DESC = LightManagerDesc;
#pragma region Constructor&Destructor
private:
	LightManager() {}
	virtual ~LightManager() = default;
	EResult Initialize(void* arg = nullptr);
public:
	virtual void Free() override;
#pragma endregion

#pragma region Loop
public:
	void Update(f32 dt);
#pragma endregion

#pragma region Light Management
public:
	EResult Bind(uint32 slot);
	EResult UpdateLightBuffer(class Scene* targetScene = nullptr);
	// 불변 RenderSceneSnapshot에서 GPU 광원 버퍼를 갱신한다(Render Thread 안전 경로 — ECS 미접근).
	EResult UpdateLightBufferFromSnapshot(const RenderSceneSnapshot& snapshot);
	// 광원 버퍼에 넣은 광원이 그림자를 만들면 목록에 더하고, 종류별 첫 광원을 섀도맵 소유자로 정한다.
	static void AddShadowLight(ShadowLightSet& set, const struct LightComponent& light, const GPULight& gpuLight, uint32 lightIndex);
	// UpdateLightBuffer와 같은 순서로 씬의 그림자 광원을 모은다.
	static ShadowLightSet CollectShadowLights(std::span<class Scene* const> scenes);
	// 마지막 UpdateLightBuffer가 버퍼에 넣은 그림자 광원
	const ShadowLightSet& GetShadowLights() const { return m_ShadowLights; }
	uint32 GetAtmosphereSunIndex(const class Scene* scene) const;

	struct LightBufferSlotDiagnostic
	{
		uint32 SlotIndex = 0;
		bool BufferAllocated = false;
		bool MappedReadable = false;
		bool Dirty = false;
		uint32 NumLights = 0;
		uint32 Padding[3]{ 0, 0, 0 };
		bool HeaderValid = false;
		bool AllLightsFinite = true;
	};

	struct LightBufferEntryDiagnostic
	{
		uint32 Index = 0;
		uint32 TypeCode = 0;
		f32 Intensity = 0.0f;
		f32 Range = 0.0f;
		vec3 Position{ 0.0f };
		vec3 Direction{ 0.0f };
		vec3 Color{ 0.0f };
		bool CastShadow = false;
		bool UseInDeferred = false;
	};

	struct LightBufferDiagnosticSnapshot
	{
		uint32 ActiveSlotIndex = 0;
		uint32 FrameResourceCount = 0;
		uint32 ActiveLightCount = 0;
		bool ActiveHeaderValid = false;
		bool ActivePaddingZero = true;
		uint32 DirectionalShadowOwner = INVALID_SHADOW_LIGHT;
		uint32 SpotShadowOwner = INVALID_SHADOW_LIGHT;
		uint32 PointShadowOwner = INVALID_SHADOW_LIGHT;
		uint32 AtmosphereSunIndex = INVALID_SHADOW_LIGHT;
		bool HasSkyLight = false;
		std::vector<uint32> RaytracedShadowCandidates;
		std::vector<LightBufferSlotDiagnostic> Slots;
		std::vector<LightBufferEntryDiagnostic> ActiveLights;
	};

	[[nodiscard]] LightBufferDiagnosticSnapshot InspectLightingBuffer(const class Scene* activeScene = nullptr, uint32 maxLights = 16) const;
private:
	EResult EnsureBuffer();
#pragma endregion

#pragma region Shadow
public:
	bool HasShadowCastingLights() const { return m_DirectionalShadow.has_value() || m_HasSpotShadow || m_HasPointShadow; }
	bool HasSpotShadow() const { return m_HasSpotShadow; }
	bool HasPointShadow() const { return m_HasPointShadow; }
	bool HasDirectionalShadow() const { return m_DirectionalShadow.has_value(); }
	// 마지막 UpdateLightBuffer가 버퍼에 넣은 광원 중 지연 렌더링에 쓰이는 Sky Light가 있는지(환경광 경로 표시용)
	bool HasSkyLight() const { return m_HasSkyLight; }
	// 첫 그림자 방향광의 캐스케이드. 그림자 패스와 조명 패스는 같은 뷰의 카메라를 넘겨야 한다.
	bool BuildDirectionalCascades(const CameraBuffer* view, DirectionalShadowCascades& outCascades) const;
	CameraBuffer GetSpotShadowCameraBuffer() const { return m_SpotShadowCameraBuffer; }
	CameraBuffer GetPointShadowCameraBuffer(uint32 faceIndex = 0) const;
	LightShadowData GetShadowData(const CameraBuffer& view) const;
	LightShadowData GetShadowDataFromCascades(const DirectionalShadowCascades* cascades) const;
#pragma endregion

#pragma region Tiled Lighting
public:
	EResult EnsureTileBuffers(uint32 width, uint32 height);
	EResult DispatchLightCulling(const CameraBuffer& cameraBuffer, class RHITexture* positionTexture);
	class RHIBuffer* GetTileLightGridBuffer() const { return m_TileLightGridBuffer; }
	class RHIBuffer* GetTileLightIndexBuffer() const { return m_TileLightIndexBuffer; }
	uint32 GetTileCountX() const { return m_TileCountX; }
	uint32 GetTileCountY() const { return m_TileCountY; }
private:
	EResult EnsureTiledCullingPipeline();
#pragma endregion

#pragma region Member Variables
private:
	class RHIBuffer* m_LightBuffers[MAX_SWAPCHAIN_BUFFERS] = {};
	bool m_BufferDirty[MAX_SWAPCHAIN_BUFFERS] = {};
	std::unordered_map<const class Scene*, uint32> m_AtmosphereSunIndices[MAX_SWAPCHAIN_BUFFERS];
	std::optional<DirectionalShadowSettings> m_DirectionalShadow;
	ShadowLightSet m_ShadowLights;

	class RHIBuffer* m_TileLightGridBuffer = nullptr;
	class RHIBuffer* m_TileLightIndexBuffer = nullptr;
	class RHIPipeline* m_TiledCullingPipeline = nullptr;
	uint32 m_TileCountX = 0;
	uint32 m_TileCountY = 0;

	CameraBuffer m_SpotShadowCameraBuffer{};
	mat4 m_SpotShadowViewProj{ 1.0f };
	vec4 m_SpotShadowParams{ 0.0f };
	bool m_HasSpotShadow = false;

	CameraBuffer m_PointShadowCameraBuffers[6]{};
	vec4 m_PointShadowParams{ 0.0f };
	bool m_HasPointShadow = false;
	bool m_HasSkyLight = false;
private:
	RHI* m_RHI = { nullptr };
#pragma endregion
};
END
