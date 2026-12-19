#pragma once

#include "PickingManager.h"
#include "ComponentEnable.h"
#include "SceneManager.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "StaticMeshRendererComponent.h"
#include "LODGroupComponent.h"
#include "SpriteRendererComponent.h"
#include "TransformSystem.h"
#include "Mesh.h"
#include "ResidentMeshLODs.h"
#include "MaterialInterface.h"
#include "Sprite.h"
#include "Collision.h"
#include "SplineComponent.h"
#include "SplineMeshComponent.h"
#include "SplineMeshDeformCache.h"
#include <cmath>

IMPLEMENT_SINGLETON(PickingManager)

#pragma region Constructor&Destructor
EResult PickingManager::Initialize(void* arg)
{
	(void)arg;
	ClearState();
	return EResult::Success;
}

void PickingManager::Free()
{
	ClearState();
}
#pragma endregion

void PickingManager::BeginFrame()
{
	++m_PickingFrameSerial;
	ClearPickingTargets(m_PickingTargets);
	m_PickingIds.clear();
	m_PickingPasses.clear();
	m_NextPickingId = 1;
}

void PickingManager::EndFrame(bool frameSucceeded)
{
	ClearPickingTargets(m_CompletedPickingTargets);
	m_CompletedPickingPasses.clear();
	m_CompletedPickingFrameSerial = 0;
	if (!frameSucceeded) return;
	m_CompletedPickingTargets.swap(m_PickingTargets);
	m_CompletedPickingPasses.swap(m_PickingPasses);
	m_CompletedPickingFrameSerial = m_PickingFrameSerial;
}

void PickingManager::ClearPickingTargets(std::vector<PickingTarget>& targets)
{
	for (auto& target : targets) Safe_Release(target.scene);
	targets.clear();
}

void PickingManager::ClearState()
{
	ClearPickingTargets(m_PickingTargets);
	ClearPickingTargets(m_CompletedPickingTargets);
	m_PickingIds.clear();
	m_PickingPasses.clear();
	m_CompletedPickingPasses.clear();
	m_CompletedPickingFrameSerial = 0;
	m_NextPickingId = 1;
}

uint32 PickingManager::RegisterPickingEntity(Scene* scene, entt::entity entity, entt::id_type source)
{
	if (!scene || !scene->GetRegistry().valid(entity)) return 0;
	const auto* id = scene->GetRegistry().try_get<IDComponent>(entity);
	if (!id || id->id == 0) return 0;
	auto& ids = m_PickingIds[scene][source];
	if (const auto found = ids.find(entity); found != ids.end()) return found->second;
	if (m_NextPickingId > 0x00ffffffu) return 0;
	const uint32 pickingId = m_NextPickingId++;
	m_PickingTargets.push_back({ scene, entity, id->id, source, pickingId });
	Safe_AddRef(scene);
	ids.emplace(entity, pickingId);
	return pickingId;
}

uint32 PickingManager::RegisterPickingSubobjects(Scene* scene, entt::entity entity, entt::id_type source, uint32 count, uint64 revision)
{
	if (!scene || !scene->GetRegistry().valid(entity) || source == 0 || count == 0) return 0;
	const auto* id = scene->GetRegistry().try_get<IDComponent>(entity);
	if (!id || id->id == 0) return 0;
	if (count > 0x01000000u - m_NextPickingId)
	{
		ENGINE_LOG_WARN("Picking subobject range exceeds the 24-bit picking ID capacity.");
		return 0;
	}
	const uint32 firstId = m_NextPickingId;
	m_NextPickingId += count;
	m_PickingTargets.push_back({ scene, entity, id->id, source, firstId, count, revision, true });
	Safe_AddRef(scene);
	return firstId;
}

const PickingManager::PickingTarget* PickingManager::FindCompletedTarget(uint32 pickingId) const
{
	if (pickingId == 0) return nullptr;
	const auto it = std::upper_bound(m_CompletedPickingTargets.begin(), m_CompletedPickingTargets.end(), pickingId,
		[](uint32 value, const PickingTarget& target) { return value < target.firstId; });
	if (it == m_CompletedPickingTargets.begin()) return nullptr;
	const auto& target = *std::prev(it);
	return pickingId - target.firstId < target.count ? &target : nullptr;
}

Entity PickingManager::ResolveTarget(const PickingTarget& target) const
{
	const auto scenes = SceneManager::Get().GetActiveScenes();
	if (std::find(scenes.begin(), scenes.end(), target.scene) == scenes.end()) return Entity::Null();

	const auto& world = target.scene->GetRegistry();
	if (!world.valid(target.entity)) return Entity::Null();

	const auto* id = world.try_get<IDComponent>(target.entity);
	if (!id || id->id != target.persistentId) return Entity::Null();
	if (target.source != 0)
	{
		const auto* storage = world.storage(target.source);
		if (!storage || !storage->contains(target.entity) || !IsComponentEnabled(world, target.entity, target.source))
			return Entity::Null();
	}

	target.scene->UpdateHierarchyFlags();

	const auto* flag = world.try_get<FlagComponent>(target.entity);
	if (!flag || !flag->IsActiveInHierarchy() || !flag->IsVisibleInHierarchy() ||
		HasFlag(flag->effectiveFlags, EEntityFlag::Dead)) return Entity::Null();

	return target.scene->FindEntity(target.entity);
}

Entity PickingManager::ResolvePickingEntity(uint32 pickingId) const
{
	const auto* target = FindCompletedTarget(pickingId);
	return target ? ResolveTarget(*target) : Entity::Null();
}

std::optional<PickingSubobject> PickingManager::ResolvePickingSubobject(uint32 pickingId) const
{
	const auto* target = FindCompletedTarget(pickingId);
	if (!target || !target->subobjects) return std::nullopt;
	const Entity entity = ResolveTarget(*target);
	if (!entity) return std::nullopt;
	return PickingSubobject{ entity, pickingId - target->firstId, target->revision, target->source };
}

bool PickingManager::TryGetViewportUV(const vec2& mouse, const vec2& origin, const vec2& size, vec2& outUV)
{
	if (!std::isfinite(size.x) || !std::isfinite(size.y) || size.x <= 0.0f || size.y <= 0.0f) return false;
	outUV = (mouse - origin) / size;
	return std::isfinite(outUV.x) && std::isfinite(outUV.y) &&
		outUV.x >= 0.0f && outUV.y >= 0.0f && outUV.x < 1.0f && outUV.y < 1.0f;
}
bool PickingManager::TryBuildRay(const mat4& inverseViewProjection, const vec2& uv, Ray& outRay, f32* outMaxDistance)
{
	if (!IsFinite(uv) || uv.x < 0.0f || uv.y < 0.0f || uv.x >= 1.0f || uv.y >= 1.0f)
		return false;
	const f32 x = uv.x * 2.0f - 1.0f;
	const f32 y = 1.0f - uv.y * 2.0f;
	const vec4 nearPoint = inverseViewProjection * vec4(x, y, 0.0f, 1.0f);
	const vec4 farPoint = inverseViewProjection * vec4(x, y, 1.0f, 1.0f);
	if (!std::isfinite(nearPoint.w) || !std::isfinite(farPoint.w) || nearPoint.w == 0.0f || farPoint.w == 0.0f)
		return false;
	const vec3 origin = vec3(nearPoint) / nearPoint.w;
	const vec3 delta = vec3(farPoint) / farPoint.w - origin;
	const f32 length = glm::length(delta);
	if (!IsFinite(origin) || !IsFinite(delta) || !std::isfinite(length) || length <= 0.0f)
		return false;
	outRay = Ray(origin, delta / length);
	if (outMaxDistance) *outMaxDistance = length;
	return true;
}

Entity PickingManager::PickEntityByRay(const Ray& ray, f32 maxDistance, HitResult* outHitResult, bool testTriangles) const
{
	if (outHitResult) outHitResult->Reset();
	if (!std::isfinite(maxDistance) || maxDistance < 0.0f) return Entity::Null();

	Entity closest = Entity::Null();
	f32 closestDistance = maxDistance;

	for (Scene* scene : SceneManager::Get().GetActiveScenes())
	{
		if (!scene) continue;
		auto& world = scene->GetRegistry();
		if (!TransformSystem::UpdateHierarchy(world)) continue;
		scene->UpdateHierarchyFlags();
		for (auto [entity, transform, flag] : world.view<WorldTransformComponent, FlagComponent>().each())
		{
			if (!flag.IsActiveInHierarchy() || !flag.IsVisibleInHierarchy() ||
				HasFlag(flag.effectiveFlags, EEntityFlag::Dead)) continue;
			const Entity candidate = scene->FindEntity(entity);
			if (!candidate) continue;

			const auto testMesh = [&](Mesh* mesh, const mat4& matrix)
				{
					if (!mesh) return;
					HitResult hit{};
					const bool hasHit = testTriangles
						? Collision::Raycast(ray, *mesh, matrix, hit, closestDistance)
						: Collision::Raycast(ray, BoundingBox(mesh->GetMin(), mesh->GetMax()), matrix, hit, closestDistance);
					if (hasHit && (!closest || hit.distance < closestDistance))
					{
						closest = candidate;
						closestDistance = hit.distance;
						if (outHitResult)
						{
							*outHitResult = hit;
							outHitResult->userData = nullptr;
						}
					}
				};

			if (const auto* renderer = TryGetEnabledComponent<StaticMeshRendererComponent>(world, entity))
			{
				Mesh* mesh = renderer->meshHandle.Get();

				if (renderer->materialHandle.Get())
				{
					if (const auto* splineMesh = TryGetEnabledComponent<SplineMeshComponent>(world, entity);
						splineMesh && splineMesh->DeformToPath)
					{
						const auto instance = SplineMeshDeformCache::Find(world, entity, transform.worldMatrix);
						testMesh(instance.Geometry.get(), instance.WorldMatrix);
					}
					else if (splineMesh)
					{
						const auto* spline = TryGetEnabledComponent<SplineComponent>(world, entity);
						std::vector<mat4> matrices;

						if (mesh && !mesh->IsDynamic() && !mesh->IsSkinned() && spline &&
							splineMesh->BuildMatrices(*spline, transform.worldMatrix, matrices))
						{
							const BoundingBox localBounds(mesh->GetMin(), mesh->GetMax());

							const bool validBounds = std::all_of(matrices.begin(), matrices.end(),
								[&localBounds](const mat4& matrix)
								{
									BoundingBox worldBounds;
									return localBounds.TryTransformToAABB(matrix, worldBounds);
								});

							if (validBounds)
							{
								for (const auto& matrix : matrices)
									testMesh(mesh, matrix);
							}
						}
					}
					else
					{
						// 읽는 중인 메시를 기다리지 않고 화면에 보이는 LOD로 판정한다.
						const ResidentMeshLODs lodMeshes(mesh, TryGetEnabledComponent<LODGroupComponent>(world, entity));
						testMesh(lodMeshes.Find(0), transform.worldMatrix);
					}
				}
			}
			if (const auto* renderer = TryGetEnabledComponent<SpriteRendererComponent>(world, entity))
			{
				mat4 quadMatrix;
				if (renderer->drawMode == ESpriteDrawMode::Simple && renderer->spriteHandle.Get() &&
					renderer->materialHandle.Get() && renderer->spriteHandle.Get()->TryGetQuadMatrix(quadMatrix))
					testMesh(renderer->meshHandle.Get(), transform.worldMatrix * quadMatrix);
			}
		}
	}
	return closest;
}