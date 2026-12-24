#pragma once

#include "PickingManager.h"
#include "EngineServiceSlot.h"
#include "ComponentEnable.h"
#include "SceneManager.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "StaticMeshRendererComponent.h"
#include "ModelRendererComponent.h"
#include "LODGroupComponent.h"
#include "TransformSystem.h"
#include "Mesh.h"
#include "ResidentMeshLODs.h"
#include "MaterialInterface.h"
#include "Collision.h"
#include "RenderDomainHooks.h"
#include <cmath>
#include <cstring>
#include "Vertex.h"

namespace
{
    Engine::EngineServiceSlot<PickingManager> s_PickingManagerSlot;

    // CPU picking uses the same model-space skin palette as the draw. Missing raw
    // geometry is not a bind-pose hit; GPU picking remains available in that case.
    bool PickSkinnedMesh(const Ray& ray, const Mesh& mesh, const std::vector<mat4>& palette,
        const mat4& world, bool testTriangles, HitResult& hit, f32 maxDistance)
    {
        if (!mesh.IsResident() || !mesh.IsSkinned() || palette.empty()) return false;
        const auto& position = mesh.GetRawStreamData(EMeshStream::Position);
        const auto& skin = mesh.GetRawStreamData(EMeshStream::SkinData);
        const auto count = mesh.GetVertexCount();
        const auto ps = mesh.GetStreamStride(EMeshStream::Position);
        const auto ss = mesh.GetStreamStride(EMeshStream::SkinData);
        if (count == 0 || ps < sizeof(VertexPosition) || ss < sizeof(VertexSkinData) ||
            position.size() / ps < count || skin.size() / ss < count) return false;
        std::vector<vec3> posed(count);
        vec3 lo(FLT_MAX), hi(-FLT_MAX);
        for (size_t i = 0; i < count; ++i)
        {
            VertexPosition v;
            VertexSkinData weights;
            std::memcpy(&v, position.data() + i * ps, sizeof(v));
            std::memcpy(&weights, skin.data() + i * ss, sizeof(weights));
            vec4 p(0.f);
            float total = 0.f;
            for (int j = 0; j < 4; ++j)
            {
                const float w = weights.weights[j];
                if (!std::isfinite(w) || w < 0.f) return false;
                if (w == 0.f) continue;
                const auto id = glm::min(weights.boneIDs[j], 255u);
                const auto bone = id < palette.size() ? palette[id] : mat4(1.f);
                p += (bone * vec4(v.position, 1.f)) * w;
                total += w;
            }
            if (total <= 0.0001f) p = vec4(v.position, 1.f);
            const vec3 q(world * p);
            if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z)) return false;
            posed[i] = q;
            lo = glm::min(lo, q);
            hi = glm::max(hi, q);
        }
        HitResult bounds{};
        if (!Collision::Raycast(ray, BoundingBox(lo, hi), bounds, maxDistance)) return false;
        if (!testTriangles) { hit = bounds; return true; }
        if (mesh.GetTopology() != ETopology::TriangleList) return false;
        const auto& indices = mesh.GetRawIndexData();
        const auto stride = mesh.GetIndexStride();
        const auto indexCount = mesh.GetIndexCount();
        if (indexCount && ((stride != 2 && stride != 4) || indices.size() / stride < indexCount)) return false;
        auto index = [&](size_t i)
        {
            if (!indexCount) return static_cast<uint32>(i);
            uint32 value = 0;
            if (stride == 2) { uint16 temp; std::memcpy(&temp, indices.data() + i * stride, 2); value = temp; }
            else std::memcpy(&value, indices.data() + i * stride, 4);
            return value;
        };
        bool found = false;
        const size_t n = indexCount ? indexCount : count;
        for (size_t i = 0; i + 2 < n; i += 3)
        {
            const auto a = index(i), b = index(i + 1), c = index(i + 2);
            if (a >= count || b >= count || c >= count) continue;
            HitResult current{};
            if (Collision::Raycast(ray, posed[a], posed[b], posed[c], current, maxDistance))
            {
                hit = current;
                maxDistance = current.distance;
                found = true;
            }
        }
        return found;
    }
}

PickingManager* PickingManager::CreateInstance(void* arg)
{
	auto* instance = new PickingManager();
	if (IsFailure(instance->Initialize(arg)))
	{
		delete instance;
		return nullptr;
	}
	return instance;
}
void PickingManager::BindActiveInstance(PickingManager* instance) noexcept { s_PickingManagerSlot.Bind(instance); }
void PickingManager::UnbindActiveInstance(PickingManager* instance) noexcept { s_PickingManagerSlot.Unbind(instance); }
PickingManager* PickingManager::Create(void* arg) { return s_PickingManagerSlot.CreateOrGetActive([arg]() { return CreateInstance(arg); }); }
PickingManager& PickingManager::Get() { return s_PickingManagerSlot.GetRequired(); }
int32_t PickingManager::Destroy() { return s_PickingManagerSlot.DestroyActive(); }
bool PickingManager::IsCreated() noexcept { return s_PickingManagerSlot.IsBound(); }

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

			const auto testMesh = [&](const Mesh* mesh, const mat4& matrix)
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
					const auto& splineHooks = RenderDomainHooks::GetSplineHooks();
					const bool handledSpline = splineHooks.TryPickSplineMesh &&
						splineHooks.TryPickSplineMesh(world, entity, mesh, transform.worldMatrix, testMesh);
					if (!handledSpline)
					{
						// 읽는 중인 메시를 기다리지 않고 화면에 보이는 LOD로 판정한다.
						const ResidentMeshLODs lodMeshes(mesh, TryGetEnabledComponent<LODGroupComponent>(world, entity));
						testMesh(lodMeshes.Find(0), transform.worldMatrix);
					}
				}
			}
			if (const auto* compact = TryGetEnabledComponent<ModelRendererComponent>(world, entity))
			{
				std::vector<ModelRenderPart> parts;
                const auto* animator = TryGetEnabledComponent<AnimatorComponent>(world, entity);
                const auto* model = compact->modelHandle.Get();
                const auto* skeleton = model ? model->GetSkeleton().Get() : nullptr;
                std::vector<mat4> bindPalette;
                const std::vector<mat4>* palette = nullptr;
                if (skeleton && skeleton->IsResident())
                {
                    if (animator && animator->compactPoseSkeleton.Get() == skeleton &&
                        animator->finalBoneMatrices.size() == skeleton->GetBones().size())
                        palette = &animator->finalBoneMatrices;
                    else
                    {
                        AnimationEvaluator::EvaluateBindPoseSkinningMatrices(*skeleton, bindPalette);
                        palette = &bindPalette;
                    }
                }
                if (compact->BuildRenderParts(parts, animator) == EResult::Success)
				{
					for (size_t partIndex = 0; partIndex < parts.size(); ++partIndex)
                    {
                        const auto& part = parts[partIndex];
                        if (!part.MaterialHandle.Get()) continue;
                        LODGroupComponent lod;
                        lod.lod1Mesh = part.LOD1Mesh;
                        lod.lod2Mesh = part.LOD2Mesh;
                        const ResidentMeshLODs meshes(part.MeshHandle.Get(), &lod);
                        const auto* mesh = meshes.Find(0);
                        if (mesh && mesh->IsResident() && mesh->IsSkinned())
                        {
                            if (!palette || !skeleton || !mesh->IsSkinCompatibleWith(*skeleton)) continue;
                            if (auto it = compact->morphRuntime.find(partIndex * 3);
                                it != compact->morphRuntime.end() && it->second.sourceMesh == mesh &&
                                it->second.morphedMesh && !it->second.appliedWeights.empty() &&
                                std::any_of(it->second.appliedWeights.begin(), it->second.appliedWeights.end(),
                                    [](float w) { return std::abs(w) > 1e-6f; }))
                                mesh = it->second.morphedMesh.get();
                            HitResult hit{};
                            if (PickSkinnedMesh(ray, *mesh, *palette, transform.worldMatrix * part.ModelLocalTransform,
                                testTriangles, hit, closestDistance) && (!closest || hit.distance < closestDistance))
                            {
                                closest = candidate;
                                closestDistance = hit.distance;
                                if (outHitResult) { *outHitResult = hit; outHitResult->userData = nullptr; }
                            }
                            continue;
                        }

                        if (auto it = compact->morphRuntime.find(partIndex * 3);
                            mesh && it != compact->morphRuntime.end() && it->second.sourceMesh == mesh &&
                            it->second.morphedMesh && std::any_of(it->second.appliedWeights.begin(), it->second.appliedWeights.end(),
                                [](float w) { return std::abs(w) > 1e-6f; }))
                            mesh = it->second.morphedMesh.get();
                        testMesh(mesh, transform.worldMatrix * part.ModelLocalTransform);
					}
				}
			}
			if (const auto& spriteHooks = RenderDomainHooks::GetSpriteHooks(); spriteHooks.TryGetSpritePickingMesh)
			{
				Mesh* spriteMesh = nullptr;
				mat4 quadMatrix;
				if (spriteHooks.TryGetSpritePickingMesh(world, entity, spriteMesh, quadMatrix))
					testMesh(spriteMesh, transform.worldMatrix * quadMatrix);
			}
		}
	}
	return closest;
}