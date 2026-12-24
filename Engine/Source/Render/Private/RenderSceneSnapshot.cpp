#include "RenderSceneSnapshot.h"

#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "HierarchyComponent.h"
#include "LargeWorldCoordinates.h"
#include "LightComponent.h"
#include "Mesh.h"
#include "MeshWinding.h"
#include "PostProcessComponent.h"
#include "RenderDomainHooks.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "StaticMeshRendererComponent.h"
#include "ModelRendererComponent.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <bit>
#include <cmath>

BEGIN(Engine)

namespace
{
	inline uint64 SnapshotHashCombine64(uint64 seed, uint64 value) noexcept
	{
		seed ^= value + 0x9E3779B97F4A7C15ull + (seed << 6u) + (seed >> 2u);
		return seed;
	}

	inline uint64 SnapshotHashFloat(f32 v) noexcept
	{
		return static_cast<uint64>(std::bit_cast<uint32>(v));
	}

	inline uint64 SnapshotHashDouble(f64 v) noexcept
	{
		return std::bit_cast<uint64>(v);
	}

	inline uint64 SnapshotHashVec3(const vec3& v) noexcept
	{
		uint64 h = SnapshotHashFloat(v.x);
		h = SnapshotHashCombine64(h, SnapshotHashFloat(v.y));
		h = SnapshotHashCombine64(h, SnapshotHashFloat(v.z));
		return h;
	}

	inline uint64 SnapshotHashDVec3(const glm::dvec3& v) noexcept
	{
		uint64 h = SnapshotHashDouble(v.x);
		h = SnapshotHashCombine64(h, SnapshotHashDouble(v.y));
		h = SnapshotHashCombine64(h, SnapshotHashDouble(v.z));
		return h;
	}

	inline bool SnapshotIsNonZeroDVec3(const glm::dvec3& v) noexcept
	{
		return v.x != 0.0 || v.y != 0.0 || v.z != 0.0;
	}

	inline uint64 SnapshotHashMat4(const mat4& m) noexcept
	{
		uint64 h = 0xCBF29CE484222325ull;
		for (int c = 0; c < 4; ++c)
		{
			for (int r = 0; r < 4; ++r)
			{
				h = SnapshotHashCombine64(h, SnapshotHashFloat(m[c][r]));
			}
		}
		return h;
	}
}

void RenderSceneSnapshot::Reset(uint64 frameIndex, f32 deltaTime, f64 totalTime)
{
	FrameIndex = frameIndex;
	DeltaTime = deltaTime;
	TotalTime = totalTime;
	++SnapshotRevision;

	CameraWorldPosition = glm::dvec3(0.0);
	WorldOrigin = glm::dvec3(0.0);
	UseCameraRelativeRendering = false;

	GlobalMaterialParams.fill(vec4(0.0f));
	WorldStamps.clear();
	WorldStampRefillRate = 0.0f;

	ViewportCameras.clear();
	for (auto& [passID, bucket] : PassQueues)
	{
		(void)passID;
		bucket.Clear();
	}

	GpuParticleUpdates.clear();
	PendingParticleCollisionViews.clear();
	ExtractedMeshes.clear();
	Lights.clear();
	HasExtractedLights = false;
	Environment = {};
	PostProcess = {};
}

void RenderSceneSnapshot::ExtractFromRegistry(const entt::registry& registry, uint32 sceneId, const Scene* sceneKey)
{
	// Resolve effective double-precision world origin & camera world position for LWC extraction.
	glm::dvec3 effectiveOrigin = WorldOrigin;
	if (!SnapshotIsNonZeroDVec3(effectiveOrigin))
	{
		if (const auto* ctxOrigin = registry.ctx().find<LargeWorldOrigin>())
		{
			effectiveOrigin = ctxOrigin->Origin;
			if (SnapshotIsNonZeroDVec3(effectiveOrigin))
				WorldOrigin = effectiveOrigin;
		}
	}

	glm::dvec3 effectiveCameraWorldPos = CameraWorldPosition;
	if (!UseCameraRelativeRendering && !SnapshotIsNonZeroDVec3(effectiveCameraWorldPos))
	{
		for (const auto& cam : ViewportCameras)
		{
			if (cam.HasCameraWorldPosition || SnapshotIsNonZeroDVec3(cam.CameraWorldPosition))
			{
				effectiveCameraWorldPos = cam.CameraWorldPosition;
				if (!SnapshotIsNonZeroDVec3(effectiveOrigin) && SnapshotIsNonZeroDVec3(cam.WorldOrigin))
				{
					effectiveOrigin = cam.WorldOrigin;
					WorldOrigin = effectiveOrigin;
				}
				break;
			}
		}
	}

	const bool hasNonZeroOrigin = SnapshotIsNonZeroDVec3(effectiveOrigin);

	// 1. Lights
	const entt::entity atmosphereSun = ReadSceneCelestialLighting(registry).Sun;
	auto lightView = registry.view<const LightComponent>();
	for (const entt::entity entity : lightView)
	{
		const auto& light = lightView.get<const LightComponent>(entity);
		if (!IsComponentEnabled(registry, entity, light))
			continue;

		SnapshotLightItem item{};
		item.Type = light.LightType;
		item.SceneId = sceneId;
		item.EntityId = static_cast<uint32>(entt::to_integral(entity));
		item.SceneKey = sceneKey;
		item.RaytracedShadow = light.RaytracedShadow;
		item.IsAtmosphereSun = (entity == atmosphereSun);

		if (const auto optGpuLight = light.GetGPULightDesc(); optGpuLight.has_value())
		{
			item.GpuLight = *optGpuLight;
			item.HasValidGpuDesc = true;
			item.UseInDeferred = (item.GpuLight.PackedFlags & static_cast<uint32>(ELightFlags::UseInDeferredRendering)) != 0u;
			item.CastsShadows = (item.GpuLight.PackedFlags & static_cast<uint32>(ELightFlags::CastShadows)) != 0u;

			if (light.LightType == ELightType::Directional)
			{
				item.DirectionalShadow = light.GetDirectionalShadowSettings();
			}
			else if (light.LightType == ELightType::Spot)
			{
				if (const auto optCam = light.GetSpotShadowCameraBuffer())
				{
					item.SpotShadowCamera = *optCam;
					item.SpotShadowParams = light.GetShadowParams();
				}
			}
			else if (light.LightType == ELightType::Point)
			{
				bool allFaces = true;
				for (uint32 f = 0u; f < 6u; ++f)
				{
					if (const auto optCam = light.GetPointShadowCameraBuffer(f))
					{
						item.PointShadowCameras[f] = *optCam;
					}
					else
					{
						allFaces = false;
						break;
					}
				}
				if (allFaces)
				{
					item.HasPointShadow = true;
					item.PointShadowParams = vec4(light.ShadowBias, light.ShadowSlopeBias, light.ShadowNormalBias, 1.0f);
				}
			}
		}
		else
		{
			// LightSystem이 실행되지 않은 헤드리스 ECS 추출에서도 컴포넌트 기본 값을 보존한다.
			item.HasValidGpuDesc = false;
			item.GpuLight.Color = light.Color;
			item.GpuLight.Intensity = light.Intensity;
			item.GpuLight.Range = light.Range;
			item.GpuLight.AttenuationCoeff = light.AttenuationCoefficients;
			item.GpuLight.ShadowStrength = light.ShadowStrength;
			item.GpuLight.PackedFlags = PackLightFlags(
				static_cast<uint32>(light.Flags),
				static_cast<uint32>(light.LightType),
				static_cast<uint32>(light.AttenuationMode));
			if (const auto* wt = registry.try_get<WorldTransformComponent>(entity))
			{
				const auto* lwp = registry.try_get<LargeWorldPositionComponent>(entity);
				const bool useLwc = UseCameraRelativeRendering || (lwp != nullptr) || hasNonZeroOrigin;
				if (useLwc)
				{
					if (lwp && !lwp->SyncFromLocalTransform)
					{
						const glm::dvec3 relPos = lwp->WorldPosition - effectiveCameraWorldPos;
						item.GpuLight.Position = vec3(
							static_cast<f32>(relPos.x),
							static_cast<f32>(relPos.y),
							static_cast<f32>(relPos.z));
					}
					else
					{
						const glm::dvec3 originToCam = effectiveOrigin - effectiveCameraWorldPos;
						const glm::dvec3 relPos = glm::dvec3(
							static_cast<double>(wt->worldMatrix[3][0]),
							static_cast<double>(wt->worldMatrix[3][1]),
							static_cast<double>(wt->worldMatrix[3][2])) + originToCam;
						item.GpuLight.Position = vec3(
							static_cast<f32>(relPos.x),
							static_cast<f32>(relPos.y),
							static_cast<f32>(relPos.z));
					}
				}
				else
				{
					item.GpuLight.Position = vec3(wt->worldMatrix[3]);
				}
				const vec3 forward = vec3(wt->worldMatrix[2]);
				const f32 lenSq = glm::dot(forward, forward);
				item.GpuLight.Direction = (lenSq > 1e-12f) ? (forward * (1.0f / std::sqrt(lenSq))) : vec3(0.0f, -1.0f, 0.0f);
			}
			item.UseInDeferred = HasFlag(light.Flags, ELightFlags::UseInDeferredRendering);
			item.CastsShadows = HasFlag(light.Flags, ELightFlags::CastShadows);
		}

		Lights.push_back(std::move(item));
	}

	// 2. Static Meshes (ECS 요약 추출 — 헤드리스/멀티스레드 스냅샷 검증 및 메타데이터 제공)
	const bool hasResourceManager = ResourceManager::IsCreated();
	const auto appendSnapshotMesh = [&](entt::entity entity, const StaticMeshRendererComponent& meshComp,
		const WorldTransformComponent& worldTransform, const mat4& modelLocal, uint32 partId)
	{
		SnapshotMeshItem meshItem{};
		meshItem.SceneId = sceneId;
		meshItem.EntityId = static_cast<uint32>(entt::to_integral(entity));
		meshItem.PartId = partId;

		const auto* lwp = registry.try_get<LargeWorldPositionComponent>(entity);
		const bool useLwc = UseCameraRelativeRendering || (lwp != nullptr) || hasNonZeroOrigin;
		if (useLwc)
		{
			if (lwp && !lwp->SyncFromLocalTransform)
			{
				const auto* tr = registry.try_get<TransformComponent>(entity);
				const auto* hier = registry.try_get<HierarchyComponent>(entity);
				const bool isRoot = (hier == nullptr || hier->parent == entt::null);
				const bool trHasRotationOrScale = (tr != nullptr) &&
					(tr->rotation != glm::quat::wxyz(1.0f, 0.0f, 0.0f, 0.0f) || tr->scale != glm::vec3(1.0f));
				if (tr != nullptr && isRoot && trHasRotationOrScale)
				{
					meshItem.WorldMatrix = LargeWorldOrigin::ToCameraRelativeMatrix(
						lwp->WorldPosition, tr->rotation, tr->scale, effectiveCameraWorldPos);
				}
				else
				{
					glm::dmat4 worldMatDouble(worldTransform.worldMatrix);
					worldMatDouble[3] = glm::dvec4(lwp->WorldPosition, 1.0);
					meshItem.WorldMatrix = LargeWorldOrigin::ToCameraRelativeMatrix(
						worldMatDouble, effectiveCameraWorldPos);
				}
			}
			else
			{
				const glm::dvec3 originToCamera = effectiveOrigin - effectiveCameraWorldPos;
				glm::dmat4 relMat(worldTransform.worldMatrix);
				relMat[3][0] = static_cast<double>(worldTransform.worldMatrix[3][0]) + originToCamera.x;
				relMat[3][1] = static_cast<double>(worldTransform.worldMatrix[3][1]) + originToCamera.y;
				relMat[3][2] = static_cast<double>(worldTransform.worldMatrix[3][2]) + originToCamera.z;
				meshItem.WorldMatrix = glm::mat4(relMat);
			}
		}
		else
		{
			meshItem.WorldMatrix = worldTransform.worldMatrix;
		}
		meshItem.WorldMatrix *= modelLocal;
		meshItem.MeshHandle = meshComp.meshHandle;
		meshItem.MaterialHandle = meshComp.materialHandle;
		meshItem.CustomData = meshComp.customData;

		uint32 flags = 0u;
		if (meshComp.castShadow) flags |= static_cast<uint32>(ESnapshotMeshFlags::CastShadow);
		if (meshComp.receiveDecals) flags |= static_cast<uint32>(ESnapshotMeshFlags::ReceiveDecals);
		if (meshComp.contributeTranslucentDepth) flags |= static_cast<uint32>(ESnapshotMeshFlags::ContributeTranslucentDepth);
		if (IsMirroredTransform(meshItem.WorldMatrix)) flags |= static_cast<uint32>(ESnapshotMeshFlags::Mirrored);
		meshItem.Flags = flags;

		if (hasResourceManager)
		{
			meshItem.MeshPtr = meshComp.meshHandle.Get();
			meshItem.MaterialPtr = meshComp.materialHandle.Get();
			if (meshItem.MeshPtr && meshItem.MeshPtr->IsResident())
			{
				const BoundingBox localBounds(meshItem.MeshPtr->GetMin(), meshItem.MeshPtr->GetMax());
				BoundingBox transformed{};
				if (localBounds.IsValid() && localBounds.TryTransformToAABB(meshItem.WorldMatrix, transformed))
				{
					meshItem.WorldBounds = transformed;
					meshItem.HasWorldBounds = true;
				}
			}
		}

		ExtractedMeshes.push_back(std::move(meshItem));
	};
	auto meshView = registry.view<const StaticMeshRendererComponent, const WorldTransformComponent>();
	for (const entt::entity entity : meshView)
	{
		const auto& meshComp = meshView.get<const StaticMeshRendererComponent>(entity);
		const auto& worldTransform = meshView.get<const WorldTransformComponent>(entity);
		if (!IsComponentEnabled(registry, entity, meshComp))
			continue;
		if (const auto* flag = registry.try_get<FlagComponent>(entity))
		{
			if (!flag->IsActiveInHierarchy() || !flag->IsVisibleInHierarchy() ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Dead))
			{
				continue;
			}
		}

		appendSnapshotMesh(entity, meshComp, worldTransform, mat4(1.0f), 0u);
	}

	std::vector<ModelRenderPart> compactParts;
	for (const auto [entity, compact, transform] : registry.view<const ModelRendererComponent, const WorldTransformComponent>().each())
	{
		if (!IsComponentEnabled(registry, entity, compact)) continue;
		if (const auto* flag = registry.try_get<FlagComponent>(entity);
			flag && (!flag->IsActiveInHierarchy() || !flag->IsVisibleInHierarchy() ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Dead))) continue;
		if (compact.BuildRenderParts(compactParts, TryGetEnabledComponent<AnimatorComponent>(registry, entity)) != EResult::Success) continue;
		StaticMeshRendererComponent settings;
		settings.castShadow = compact.castShadow;
		settings.receiveDecals = compact.receiveDecals;
		settings.contributeTranslucentDepth = compact.contributeTranslucentDepth;
		settings.customData = compact.customData;
		for (size_t i = 0; i < compactParts.size(); ++i)
		{
			const auto& part = compactParts[i];
			if (const auto* mesh = part.MeshHandle.Get(); mesh && mesh->IsSkinned()) continue;
			settings.meshHandle = part.MeshHandle;
			settings.materialHandle = part.MaterialHandle;
			appendSnapshotMesh(entity, settings, transform, part.ModelLocalTransform, static_cast<uint32>(i) + 1u);
		}
	}

	// 3. Atmosphere / Environment (컴포넌트 포인터를 값으로 복사하여 스레드 간 댕글링 제거)
	if (!Environment.HasSky && !Environment.HasFog)
	{
		const SceneEnvironment env = ResolveSceneEnvironment(registry);
		Environment.Celestial = env.Celestial;
		Environment.SurfaceWetness = env.SurfaceWetness;
		Environment.Weather = env.Weather;

		if (env.Sky)
		{
			Environment.HasSky = true;
			Environment.SkyData.GroundColor = env.Sky->GroundColor;
			Environment.SkyData.HorizonColor = env.Sky->HorizonColor;
			Environment.SkyData.HorizonBlend = env.Sky->HorizonBlend;
			Environment.SkyData.SkyIntensity = env.Sky->SkyIntensity;
			Environment.SkyData.SunDirection = env.Celestial.SunDirection;
			Environment.SkyData.SunColor = env.Celestial.SunColor;
			Environment.SkyData.SunIntensity = env.Celestial.SunIntensity;
			Environment.SkyData.MoonDirection = env.Celestial.MoonDirection;
			Environment.SkyData.MoonTangent = env.Celestial.MoonTangent;
			Environment.SkyData.MoonPhaseLight = env.Celestial.MoonPhaseLight;
			Environment.SkyData.MoonColor = env.Celestial.MoonColor;
			Environment.SkyData.MoonIntensity = env.Celestial.MoonIntensity;
			Environment.SkyData.UseTransmittanceLut = env.Sky->EnableTransmittanceLut ? 1u : 0u;
			Environment.SkyData.UseMultipleScatteringLut = env.Sky->EnableMultipleScatteringLut ? 1u : 0u;
			Environment.SkyData.UseSkyViewLut = env.Sky->EnableSkyViewLut ? 1u : 0u;
		}
		if (env.Fog)
		{
			Environment.HasFog = true;
			Environment.Fog.FogColor = env.Fog->FogColor;
			Environment.Fog.FogDensity = env.Fog->FogDensity;
			Environment.Fog.FogHeight = env.Fog->FogHeight;
			Environment.Fog.FogHeightFalloff = env.Fog->FogHeightFalloff;
			Environment.Fog.FogStartDistance = env.Fog->FogStartDistance;
			Environment.Fog.FogEndDistance = env.Fog->FogEndDistance;
			Environment.Fog.FogType = static_cast<uint32>(env.Fog->FogType);
			Environment.Fog.FogMaxOpacity = env.Fog->FogMaxOpacity;
			Environment.Fog.FogEnabled = env.Fog->IsEnabled ? 1u : 0u;
		}
		if (env.Wind)
		{
			Environment.HasWind = true;
			Environment.WindMotion = ReadSceneWindMotion(env.Wind);
		}
	}

	// 4. PostProcess (우선순위가 가장 높은 활성 볼륨 스냅샷)
	auto ppView = registry.view<const PostProcessComponent>();
	for (const entt::entity entity : ppView)
	{
		const auto& pp = ppView.get<const PostProcessComponent>(entity);
		if (!IsComponentEnabled(registry, entity, pp))
			continue;
		if (!PostProcess.HasVolume || pp.Priority >= PostProcess.Priority)
		{
			PostProcess.HasVolume = true;
			PostProcess.IsUnbound = pp.IsUnbound;
			PostProcess.Priority = pp.Priority;
			PostProcess.PresetName = pp.PresetName;
			PostProcess.PipelineSettings = pp.PipelineSettings;
		}
	}
}

void RenderSceneSnapshot::ExtractFromScenes(std::span<Scene* const> scenes)
{
	HasExtractedLights = true;
	for (Scene* scene : scenes)
	{
		if (!scene)
			continue;
		const uint32 sceneId = scene->GetSceneHandle().index;
		ExtractFromRegistry(scene->GetRegistry(), sceneId, scene);
	}

	// VFX 플래시 라이트도 게임 스레드에서 함께 스냅샷하여 Render Thread의 Scene 접근을 차단한다.
	if (const auto& vfxHooks = RenderDomainHooks::GetVFXHooks(); vfxHooks.CollectFlashLights)
	{
		constexpr uint32 kMaxFlashScratch = 128u;
		std::array<GPULight, kMaxFlashScratch> flashBuffer{};
		for (Scene* scene : scenes)
		{
			if (!scene)
				continue;
			const uint32 collected = vfxHooks.CollectFlashLights(*scene, std::span<GPULight>{ flashBuffer });
			for (uint32 i = 0u; i < collected; ++i)
			{
				SnapshotLightItem flashItem{};
				flashItem.GpuLight = flashBuffer[i];
				flashItem.Type = ELightType::Point;
				flashItem.SceneId = scene->GetSceneHandle().index;
				flashItem.SceneKey = scene;
				flashItem.IsFlashLight = true;
				flashItem.HasValidGpuDesc = true;
				Lights.push_back(std::move(flashItem));
			}
		}
	}
}

uint32 RenderSceneSnapshot::GetTotalDrawCount() const noexcept
{
	uint32 total = 0u;
	for (const auto& [passID, bucket] : PassQueues)
	{
		(void)passID;
		total += bucket.GetDrawCount();
	}
	return total;
}

uint64 RenderSceneSnapshot::ComputeContentHash() const noexcept
{
	uint64 h = 0xCBF29CE484222325ull;
	h = SnapshotHashCombine64(h, FrameIndex);
	h = SnapshotHashCombine64(h, SnapshotHashFloat(DeltaTime));
	h = SnapshotHashCombine64(h, SnapshotHashDVec3(CameraWorldPosition));
	h = SnapshotHashCombine64(h, SnapshotHashDVec3(WorldOrigin));
	h = SnapshotHashCombine64(h, UseCameraRelativeRendering ? 1ull : 0ull);
	h = SnapshotHashCombine64(h, static_cast<uint64>(ViewportCameras.size()));
	h = SnapshotHashCombine64(h, static_cast<uint64>(ExtractedMeshes.size()));
	h = SnapshotHashCombine64(h, static_cast<uint64>(Lights.size()));

	for (const auto& cam : ViewportCameras)
	{
		h = SnapshotHashCombine64(h, static_cast<uint64>(cam.PassID));
		h = SnapshotHashCombine64(h, SnapshotHashVec3(cam.Camera.cameraPosition));
	}

	for (const auto& mesh : ExtractedMeshes)
	{
		h = SnapshotHashCombine64(h, mesh.EntityId);
		if (mesh.PartId != 0u) h = SnapshotHashCombine64(h, mesh.PartId);
		h = SnapshotHashCombine64(h, mesh.Flags);
		h = SnapshotHashCombine64(h, SnapshotHashMat4(mesh.WorldMatrix));
	}

	for (const auto& light : Lights)
	{
		h = SnapshotHashCombine64(h, light.EntityId);
		h = SnapshotHashCombine64(h, light.GpuLight.PackedFlags);
		h = SnapshotHashCombine64(h, SnapshotHashVec3(light.GpuLight.Position));
		h = SnapshotHashCombine64(h, SnapshotHashVec3(light.GpuLight.Color));
		h = SnapshotHashCombine64(h, SnapshotHashFloat(light.GpuLight.Intensity));
	}

	for (const auto& [passID, bucket] : PassQueues)
	{
		h = SnapshotHashCombine64(h, static_cast<uint64>(passID));
		h = SnapshotHashCombine64(h, static_cast<uint64>(bucket.GetDrawCount()));
		for (const auto& draw : bucket.StaticDraws)
		{
			h = SnapshotHashCombine64(h, draw.objectId.GetKey());
			h = SnapshotHashCombine64(h, SnapshotHashMat4(draw.worldMatrix));
		}
		for (const auto& skinned : bucket.SkinnedDraws)
		{
			h = SnapshotHashCombine64(h, skinned.Command.objectId.GetKey());
			h = SnapshotHashCombine64(h, static_cast<uint64>(skinned.OwnedBoneMatrices.size()));
			if (!skinned.OwnedBoneMatrices.empty())
				h = SnapshotHashCombine64(h, SnapshotHashMat4(skinned.OwnedBoneMatrices.front()));
		}
		for (const auto& sprite : bucket.SpriteDraws)
		{
			h = SnapshotHashCombine64(h, sprite.objectId.GetKey());
			h = SnapshotHashCombine64(h, SnapshotHashMat4(sprite.worldMatrix));
		}
	}

	return h;
}

// ============================================================================
// DoubleBufferedRenderSnapshot
// ============================================================================

RenderSceneSnapshot& DoubleBufferedRenderSnapshot::BeginExtract(uint64 frameIndex, f32 deltaTime, f64 totalTime)
{
	uint32 slot = 0u;
	{
		std::unique_lock<std::mutex> lock(m_Mutex);
		m_Cv.wait(lock, [this]()
		{
			return m_Aborted || (!m_WriteInProgress && m_SlotStates[m_NextWriteSlot] == ESlotState::Free);
		});

		slot = m_NextWriteSlot;
		m_ActiveWriteSlot = slot;
		m_WriteInProgress = true;
		m_SlotStates[slot] = ESlotState::Extracting;
	}

	m_Buffers[slot].Reset(frameIndex, deltaTime, totalTime);
	return m_Buffers[slot];
}

const RenderSceneSnapshot* DoubleBufferedRenderSnapshot::EndExtract()
{
	uint32 publishedSlot = 0u;
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		if (!m_WriteInProgress)
			return nullptr;

		publishedSlot = m_ActiveWriteSlot;
		m_WriteInProgress = false;
		m_SlotStates[publishedSlot] = ESlotState::Ready;
		m_NextWriteSlot = (publishedSlot + 1u) & 1u;
		++m_PublishedCount;
	}
	m_Cv.notify_all();
	return &m_Buffers[publishedSlot];
}

const RenderSceneSnapshot* DoubleBufferedRenderSnapshot::AcquireForRender()
{
	std::unique_lock<std::mutex> lock(m_Mutex);
	m_Cv.wait(lock, [this]()
	{
		return m_Aborted || m_SlotStates[m_NextReadSlot] == ESlotState::Ready;
	});

	if (m_SlotStates[m_NextReadSlot] != ESlotState::Ready)
		return nullptr;

	const uint32 slot = m_NextReadSlot;
	m_SlotStates[slot] = ESlotState::Rendering;
	return &m_Buffers[slot];
}

const RenderSceneSnapshot* DoubleBufferedRenderSnapshot::TryAcquireForRender()
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	if (m_SlotStates[m_NextReadSlot] != ESlotState::Ready)
		return nullptr;

	const uint32 slot = m_NextReadSlot;
	m_SlotStates[slot] = ESlotState::Rendering;
	return &m_Buffers[slot];
}

void DoubleBufferedRenderSnapshot::ReleaseFromRender(const RenderSceneSnapshot* snapshot)
{
	if (!snapshot)
		return;

	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		for (uint32 i = 0u; i < 2u; ++i)
		{
			if (&m_Buffers[i] == snapshot)
			{
				if (m_SlotStates[i] == ESlotState::Rendering)
				{
					m_SlotStates[i] = ESlotState::Free;
					if (m_NextReadSlot == i)
						m_NextReadSlot = (i + 1u) & 1u;
					++m_ReleasedCount;
				}
				break;
			}
		}
	}
	m_Cv.notify_all();
}

void DoubleBufferedRenderSnapshot::AbortWaiters()
{
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_Aborted = true;
	}
	m_Cv.notify_all();
}

void DoubleBufferedRenderSnapshot::Reset()
{
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_SlotStates = { ESlotState::Free, ESlotState::Free };
		m_NextWriteSlot = 0u;
		m_NextReadSlot = 0u;
		m_ActiveWriteSlot = 0u;
		m_WriteInProgress = false;
		m_Aborted = false;
		m_PublishedCount = 0u;
		m_ReleasedCount = 0u;
	}
	for (auto& buf : m_Buffers)
		buf.Reset(0u, 0.0f, 0.0);
	m_Cv.notify_all();
}

uint32 DoubleBufferedRenderSnapshot::GetNextWriteSlotIndex() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_NextWriteSlot;
}

uint32 DoubleBufferedRenderSnapshot::GetNextReadSlotIndex() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_NextReadSlot;
}

DoubleBufferedRenderSnapshot::ESlotState DoubleBufferedRenderSnapshot::GetSlotState(uint32 slotIndex) const noexcept
{
	if (slotIndex >= 2u)
		return ESlotState::Free;
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_SlotStates[slotIndex];
}

uint64 DoubleBufferedRenderSnapshot::GetPublishedFrameCount() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_PublishedCount;
}

uint64 DoubleBufferedRenderSnapshot::GetReleasedFrameCount() const noexcept
{
	std::lock_guard<std::mutex> lock(m_Mutex);
	return m_ReleasedCount;
}

END
