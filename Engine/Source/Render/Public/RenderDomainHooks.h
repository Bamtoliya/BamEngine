#pragma once

#include "DecalProjection.h"
#include "Engine_API.h"
#include "Light.h"
#include "Macro.h"
#include "RainImpactWetness.h"
#include "RenderCommands.h"
#include "ScreenEffectDrawData.h"
#include "Types.h"
#include <entt/entity/registry.hpp>
#include <functional>
#include <memory>
#include <span>
#include <vector>

BEGIN(Engine)

class MaterialInterface;
class Mesh;
class Scene;
namespace WaterSurface { struct OceanSpectrum; }

struct RenderWaterSample
{
	bool HasWater = false;
	f32 WaterHeight = 0.0f;
	f32 TerrainHeight = 0.0f;
	f32 Depth = 0.0f;
	vec3 Velocity{ 0.0f };
	vec3 SurfaceNormal{ 0.0f, 1.0f, 0.0f };
	vec2 RestOffset{ 0.0f };
};

struct RenderVFXHooks
{
	uint32 (*CollectFlashLights)(const Scene& scene, std::span<GPULight> output) = nullptr;
	void (*CollectDecals)(const Scene& scene, std::vector<DecalDrawData>& outDecals) = nullptr;
	bool (*HasActiveScreenEffects)(const Scene& scene) = nullptr;
	void (*CollectScreenEffects)(const Scene& scene, const vec3& cameraPosition, std::vector<ScreenEffectDrawItem>& outItems) = nullptr;
};

struct RenderSpriteHooks
{
	bool (*TryGetSpritePickingMesh)(const entt::registry& world, entt::entity entity, Mesh*& outMesh, mat4& outLocalMatrix) = nullptr;
};

struct RenderSplineHooks
{
	bool (*IsSplineMeshEntity)(const entt::registry& world, entt::entity entity) = nullptr;
	bool (*TryPickSplineMesh)(
		const entt::registry& world,
		entt::entity entity,
		Mesh* baseMesh,
		const mat4& worldMatrix,
		const std::function<void(const Mesh*, const mat4&)>& testMesh) = nullptr;
	void (*PruneSplineMeshes)(entt::registry& world) = nullptr;
	// Returns true if entity has an enabled SplineMeshComponent (even if no commands were emitted).
	bool (*TryBuildSplineMeshCommands)(
		entt::registry& world,
		entt::entity entity,
		const mat4& worldMatrix,
		Mesh* baseMesh,
		MaterialInterface* material,
		uint32 pickingId,
		std::vector<StaticDrawCommand>& outCommands) = nullptr;
};

struct RenderShallowWaterDomain
{
	vec2 OriginXZ{ 0.0f };
	vec2 ExtentXZ{ 0.0f };
	f32 RestWaterY = 0.0f;
	f32 BaseDepth = 1.5f;
	uint32 GridSize = 64u;
};

struct RenderRaytracedTerrainMesh
{
	std::shared_ptr<Mesh> MeshHandle;
	mat4 WorldMatrix{ 1.0f };
	f32 Roughness = 0.88f;
};

struct RenderTerrainWaterHooks
{
	bool (*SampleTerrainHeightWorld)(const entt::registry& world, f32 worldX, f32 worldZ, f32& outWorldY) = nullptr;
	bool (*SampleWaterAt)(const entt::registry& world, f32 worldX, f32 worldZ, f32 time, RenderWaterSample& outSample) = nullptr;
	const MaterialInterface* (*FindTerrainOrWaterBodyMaterial)(const entt::registry& world) = nullptr;
	bool (*TryEvaluateTerrainOrWaterBodySurface)(
		const entt::registry& world,
		const vec3& cameraPosition,
		const WaterSurface::OceanSpectrum& spectrum,
		const std::function<bool(const MaterialInterface*, const Mesh*, const mat4&, bool, f32, f32, f32)>& trySurface) = nullptr;
	void (*CollectWaterContactWetness)(
		const entt::registry& world,
		const vec3& cameraPosition,
		f32& outStandingWaterLevel,
		f32& outStandingShoreWetSpan,
		std::span<RainWetnessPatch> outPatches,
		uint32& inoutPatchCount) = nullptr;
	bool (*FindActiveShallowWaterDomain)(
		const entt::registry& world,
		const vec3& cameraPosition,
		RenderShallowWaterDomain& outDomain) = nullptr;
	void (*CollectRaytracedTerrainMeshes)(
		const entt::registry& world,
		std::vector<RenderRaytracedTerrainMesh>& outMeshes) = nullptr;
};

class ENGINE_API RenderDomainHooks final
{
public:
	static void SetVFXHooks(const RenderVFXHooks& hooks) noexcept;
	[[nodiscard]] static const RenderVFXHooks& GetVFXHooks() noexcept;

	static void SetSpriteHooks(const RenderSpriteHooks& hooks) noexcept;
	[[nodiscard]] static const RenderSpriteHooks& GetSpriteHooks() noexcept;

	static void SetSplineHooks(const RenderSplineHooks& hooks) noexcept;
	[[nodiscard]] static const RenderSplineHooks& GetSplineHooks() noexcept;

	static void SetTerrainWaterHooks(const RenderTerrainWaterHooks& hooks) noexcept;
	[[nodiscard]] static const RenderTerrainWaterHooks& GetTerrainWaterHooks() noexcept;
};

END
