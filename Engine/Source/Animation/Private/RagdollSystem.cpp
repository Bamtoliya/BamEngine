#include "RagdollSystem.h"
#include "AnimationEvaluator.h"
#include "AnimationSceneQuery.h"
#include "AnimatorComponent.h"
#include "ComponentEnable.h"
#include "PhysicsSystem.h"
#include "Scene.h"
#include "Skeleton.h"
#include "WorldTransformComponent.h"
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>

namespace Engine
{
    namespace
    {
        constexpr f32 kMaxDt = 1.0f / 30.0f; // shortcut: 가변 dt Verlet이라 큰 프레임은 잘라낸다. 고정 스텝 서브스텝이 필요하면 여기서 확장.
        constexpr f32 kGroundFriction = 0.5f; // 접지 입자의 스텝당 수평 속도 유지 비율.
        constexpr f32 kGroundRayLift = 0.5f;

        quat ShortestArc(const vec3& from, const vec3& to)
        {
            const f32 d = glm::dot(from, to);
            if (d < -0.9999f)
            {
                const vec3 axis = glm::cross(from, std::abs(from.x) < 0.9f ? vec3(1.f, 0.f, 0.f) : vec3(0.f, 1.f, 0.f));
                return glm::angleAxis(glm::pi<f32>(), glm::normalize(axis));
            }
            const vec3 c = glm::cross(from, to);
            return glm::normalize(quat(1.f + d, c.x, c.y, c.z));
        }

        // 입자 위치/방향을 스키닝 행렬(Animator 엔티티 공간)로 변환한다.
        void WriteSkinningMatrices(const RagdollComponent& ragdoll, const mat4& animatorWorld, const Skeleton& skeleton, std::vector<mat4>& out)
        {
            const auto& bones = skeleton.GetBones();
            const auto& ps = ragdoll.Particles;
            const mat4 inverseWorld = glm::inverse(animatorWorld);
            out.resize(ps.size());
            std::vector<quat> delta(ps.size(), glm::identity<quat>());
            for (size_t i = 0; i < ps.size(); ++i)
            {
                const auto& p = ps[i];
                if (p.Child >= 0)
                {
                    const vec3 toChild = ps[p.Child].Pos - p.Pos;
                    const f32 len = glm::length(toChild);
                    if (len > 1.0e-6f) delta[i] = ShortestArc(p.RefDir, toChild / len);
                }
                else if (p.Parent >= 0)
                {
                    delta[i] = delta[p.Parent]; // 말단 본은 부모 회전을 따른다.
                }
                const mat4 world = glm::translate(mat4(1.f), p.Pos) * glm::mat4_cast(delta[i]) * mat4(p.RefRot);
                out[i] = inverseWorld * world * bones[i].OffsetMatrix;
            }
        }
    }

    EResult RagdollSystem::Initialize(void* arg)
    {
        (void)arg;
        return EResult::Success;
    }

    RagdollSystem* RagdollSystem::Create(void* arg)
    {
        auto* system = new RagdollSystem();
        if (system->Initialize(arg) != EResult::Success)
        {
            Safe_Release(system);
            return nullptr;
        }
        return system;
    }

    void RagdollSystem::Free() {}

    bool RagdollSystem::Activate(Scene& scene, entt::entity entity)
    {
        auto& world = scene.GetRegistry();
        if (!world.valid(entity)) return false;

        const entt::entity animatorEntity = FindAnimatorEntityInHierarchy(world, entity);
        if (animatorEntity == entt::null) return false;
        auto* animator = TryGetEnabledComponent<AnimatorComponent>(world, animatorEntity);
        const Skeleton* skeleton = FindEnabledSkeletonInHierarchy(world, animatorEntity);
        if (!animator || !skeleton || skeleton->GetBones().empty()) return false;

        const auto& bones = skeleton->GetBones();
        if (animator->finalBoneMatrices.size() != bones.size())
            AnimationEvaluator::EvaluateBindPoseSkinningMatrices(*skeleton, animator->finalBoneMatrices);

        const auto* worldTransform = world.try_get<WorldTransformComponent>(animatorEntity);
        const mat4 animatorWorld = worldTransform ? worldTransform->worldMatrix : mat4(1.f);

        auto& ragdoll = world.get_or_emplace<RagdollComponent>(entity);
        ragdoll.Particles.assign(bones.size(), RagdollParticle{});
        auto& ps = ragdoll.Particles;
        for (size_t i = 0; i < bones.size(); ++i)
        {
            // 입자 인덱스 == 본 인덱스. 스켈레톤은 부모가 항상 자식보다 앞선다(BuildSkinningMatrices와 같은 전제).
            const mat4 boneWorld = animatorWorld * animator->finalBoneMatrices[i] * glm::inverse(bones[i].OffsetMatrix);
            auto& p = ps[i];
            p.Bone = static_cast<int32>(i);
            p.Pos = p.Prev = vec3(boneWorld[3]);
            p.RefRot = mat3(boneWorld);

            const int32 parent = bones[i].ParentIndex;
            if (parent < 0 || static_cast<size_t>(parent) >= i) continue;
            p.Parent = parent;
            p.RestLength = glm::length(p.Pos - ps[parent].Pos);
            if (p.RestLength > 1.0e-4f && ps[parent].Child < 0)
            {
                ps[parent].Child = static_cast<int32>(i);
                ps[parent].RefDir = (p.Pos - ps[parent].Pos) / p.RestLength;
            }
        }

        ragdoll.AnimatorEntity = animatorEntity;
        ragdoll.Active = true;
        return true;
    }

    void RagdollSystem::Deactivate(Scene& scene, entt::entity entity)
    {
        auto& world = scene.GetRegistry();
        if (!world.valid(entity)) return;
        if (auto* ragdoll = world.try_get<RagdollComponent>(entity))
        {
            ragdoll->Active = false;
            ragdoll->Particles.clear();
        }
    }

    void RagdollSystem::Step(RagdollComponent& ragdoll, f32 dt, const std::function<f32(const vec3&)>& groundY)
    {
        if (!std::isfinite(dt) || dt <= 0.f) return;
        auto& ps = ragdoll.Particles;

        const vec3 gravity(0.f, -9.81f * ragdoll.GravityScale, 0.f);
        const f32 damping = std::exp(-std::max(0.f, ragdoll.Damping) * dt);
        for (auto& p : ps)
        {
            const vec3 velocity = (p.Pos - p.Prev) * damping;
            p.Prev = p.Pos;
            p.Pos += velocity + gravity * dt * dt;
        }

        // 바닥 높이는 스텝당 한 번만 조회한다(레이캐스트 비용). 반복 중에는 캐시를 쓴다.
        std::vector<f32> ground(ps.size(), -FLT_MAX);
        if (groundY)
            for (size_t i = 0; i < ps.size(); ++i) ground[i] = groundY(ps[i].Pos);

        std::vector<char> grounded(ps.size(), 0);
        const int32 iterations = std::clamp(ragdoll.SolverIterations, 1, 32);
        for (int32 it = 0; it < iterations; ++it)
        {
            for (auto& p : ps)
            {
                if (p.Parent < 0 || p.RestLength <= 0.f) continue;
                auto& parent = ps[p.Parent];
                const vec3 d = p.Pos - parent.Pos;
                const f32 len = glm::length(d);
                if (len < 1.0e-6f) continue;
                const vec3 correction = d * ((len - p.RestLength) / len * 0.5f);
                parent.Pos += correction;
                p.Pos -= correction;
            }
            for (size_t i = 0; i < ps.size(); ++i)
            {
                if (ps[i].Pos.y >= ground[i] + ragdoll.Radius) continue;
                ps[i].Pos.y = ground[i] + ragdoll.Radius;
                grounded[i] = 1;
            }
        }

        // 접지 입자: 수직 속도 제거(튕김 방지), 수평 속도 감쇠(마찰).
        for (size_t i = 0; i < ps.size(); ++i)
        {
            if (!grounded[i]) continue;
            auto& p = ps[i];
            p.Prev.y = p.Pos.y;
            p.Prev.x = p.Pos.x + (p.Prev.x - p.Pos.x) * kGroundFriction;
            p.Prev.z = p.Pos.z + (p.Prev.z - p.Pos.z) * kGroundFriction;
        }
    }

    void RagdollSystem::OnLateUpdate(entt::registry& globalRegistry, const vector<Scene*>& activeScenes, f32 dt)
    {
        (void)globalRegistry;
        if (!std::isfinite(dt) || dt <= 0.f) return;
        dt = std::min(dt, kMaxDt);

        for (Scene* scene : activeScenes)
        {
            if (!scene || !scene->IsActive() || scene->IsPaused()) continue;
            auto& world = scene->GetRegistry();
            for (auto entity : world.view<RagdollComponent>())
            {
                auto& ragdoll = world.get<RagdollComponent>(entity);
                if (!ragdoll.Active || !IsComponentEnabled<RagdollComponent>(world, entity)) continue;
                if (!world.valid(ragdoll.AnimatorEntity)) continue;

                auto* animator = TryGetEnabledComponent<AnimatorComponent>(world, ragdoll.AnimatorEntity);
                const Skeleton* skeleton = FindEnabledSkeletonInHierarchy(world, ragdoll.AnimatorEntity);
                if (!animator || !skeleton || skeleton->GetBones().size() != ragdoll.Particles.size()) continue;

                const auto groundY = [&](const vec3& position)
                {
                    RaycastQuery query{};
                    query.maxDistance = kGroundRayLift * 2.f;
                    query.ignoreEntity = entity;
                    SceneRaycastHit hit{};
                    const Ray ray(position + vec3(0.f, kGroundRayLift, 0.f), vec3(0.f, -1.f, 0.f));
                    return PhysicsSystem::Raycast(*scene, ray, hit, query) && hit.Hit.hasHit ? hit.Hit.point.y : -FLT_MAX;
                };
                Step(ragdoll, dt, groundY);

                const auto* worldTransform = world.try_get<WorldTransformComponent>(ragdoll.AnimatorEntity);
                WriteSkinningMatrices(ragdoll, worldTransform ? worldTransform->worldMatrix : mat4(1.f), *skeleton, animator->finalBoneMatrices);
            }
        }
    }
}
