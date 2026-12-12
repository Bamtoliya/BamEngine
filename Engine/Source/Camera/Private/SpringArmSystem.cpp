#include "SpringArmSystem.h"
#include "ComponentEnable.h"
#include "Scene.h"
#include "PhysicsSystem.h"
#include "RigidBodyComponent.h"
#include "TimeManager.h"
#include "TransformSystem.h"
#include "SpringArmComponent.h"
#include "CameraComponent.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "HierarchyComponent.h"
#include "FlagComponent.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <tuple>

namespace Engine
{
    EResult SpringArmSystem::Initialize(void* arg)
    {
        (void)arg;
        return EResult::Success;
    }

    SpringArmSystem* SpringArmSystem::Create(void* arg)
    {
        auto* system = new SpringArmSystem();
        if (system->Initialize(arg) != EResult::Success)
        {
            Safe_Release(system);
            return nullptr;
        }
        return system;
    }

    void SpringArmSystem::Free()
    {
    }

    void SpringArmSystem::OnLateUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt)
    {
        (void)globalRegistry;
        if (!std::isfinite(dt) || dt <= 0.0f) return;

        for (Scene* scene : activeScenes)
        {
            if (scene && scene->IsActive() && !scene->IsPaused())
                UpdateSpringArms(*scene, dt);
        }
    }

    void SpringArmSystem::UpdateSpringArms(Scene& scene, f32 dt)
    {
        auto& world = scene.GetRegistry();
        auto view = world.view<SpringArmComponent, TransformComponent, WorldTransformComponent>();

        for (auto entity : view)
        {
            if (!IsComponentEnabled<SpringArmComponent>(world, entity)) continue;
            const auto* flag = world.try_get<FlagComponent>(entity);
            if (flag && (!flag->IsActive() || HasFlag(flag->flags, EEntityFlag::Paused) || HasFlag(flag->flags, EEntityFlag::Dead)))
                continue;

            const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
            entt::entity targetCamEntity = entity;
            bool hasCamera = world.all_of<CameraComponent>(entity);
            if (hierarchy)
            {
                for (const auto child : hierarchy->children)
                {
                    if (!world.valid(child) || !world.all_of<CameraComponent>(child)) continue;
                    hasCamera = true;
                    if (IsComponentEnabled<CameraComponent>(world, child) &&
                        world.all_of<TransformComponent, WorldTransformComponent>(child))
                    {
                        targetCamEntity = child;
                        break;
                    }
                }
            }
            if (targetCamEntity == entity && hasCamera && !TryGetEnabledComponent<CameraComponent>(world, entity))
                continue;

            auto& arm = view.get<SpringArmComponent>(entity);
            // 1. 타깃 기준점 위치 및 회전 산출
            vec3 targetWorldPos = vec3(0.0f);
            entt::entity ignoreEntity = entity;

            if (arm.TargetEntity != entt::null && world.valid(arm.TargetEntity))
            {
                // 1-A. 명시적으로 타깃 엔티티가 지정된 경우 (예: 플레이어 엔티티)
                const auto* targetWorld = world.try_get<WorldTransformComponent>(arm.TargetEntity);
                targetWorldPos = (targetWorld ? vec3(targetWorld->worldMatrix[3]) : vec3(0.0f)) + arm.TargetOffset;
                ignoreEntity = arm.TargetEntity;
            }
            else if (hierarchy && hierarchy->parent != entt::null && world.valid(hierarchy->parent))
            {
                // 1-B. 부모가 있는 경우 (예: 캐릭터의 자식으로 스프링 암이 부착된 경우)
                const auto& parentWorld = world.get<WorldTransformComponent>(hierarchy->parent);
                targetWorldPos = vec3(parentWorld.worldMatrix[3]) + arm.TargetOffset;
                ignoreEntity = hierarchy->parent;
            }
            else
            {
                // 1-C. 단독 빈 엔티티인 경우:
                // 매 틱 뒤로 누적되지 않도록 최초 위치를 앵커로 고정
                if (!arm.HasAnchor)
                {
                    const auto& transform = view.get<TransformComponent>(entity);
                    arm.AnchorPosition = transform.position;
                    arm.HasAnchor = true;
                }
                targetWorldPos = arm.AnchorPosition + arm.TargetOffset;
            }

            // 2. 스프링 암 회전 (Pitch, Yaw) 계산
            const quat armRot = quat(vec3(glm::radians(arm.Pitch), glm::radians(arm.Yaw), 0.0f));
            const vec3 forward = armRot * vec3(0.0f, 0.0f, 1.0f);
            const vec3 armDir = -forward; // 후방 방향

            // 3. 벽/장애물 충돌 검사 (Collision Probe: 다중 레이캐스트로 모서리 관통 방지)
            f32 targetDistance = arm.TargetArmLength;
            if (arm.DoCollisionTest && arm.TargetArmLength > 0.01f)
            {
                const vec3 armRight = armRot * vec3(1.0f, 0.0f, 0.0f);
                const vec3 armUp = armRot * vec3(0.0f, 1.0f, 0.0f);
                const f32 probeOffset = arm.ProbeRadius * 0.7f;
                // 중심 레이 + 상하좌우 4방향 오프셋 레이 (카메라 구체 볼륨 모사)
                const vec3 probeOrigins[5] = {
                    targetWorldPos,
                    targetWorldPos + armRight * probeOffset,
                    targetWorldPos - armRight * probeOffset,
                    targetWorldPos + armUp * probeOffset,
                    targetWorldPos - armUp * probeOffset
                };
                f32 closestHitDistance = arm.TargetArmLength;
                RaycastQuery query{};
                query.maxDistance = arm.TargetArmLength;
                query.layerMask = arm.CollisionMask;
                query.includeTrigger = false;
                query.ignoreEntity = ignoreEntity;
                for (int i = 0; i < 5; ++i)
                {
                    Ray probeRay(probeOrigins[i], armDir);
                    SceneRaycastHit hit{};
                    if (PhysicsSystem::Raycast(scene, probeRay, hit, query) && hit.Hit.hasHit)
                    {
                        // 시작점이 벽에 닿아 발생한 0거리 히트나 벽 뒷면/스침 히트는 무시
                        if (hit.Hit.distance <= 0.05f || glm::dot(hit.Hit.normal, armDir) >= -0.05f)
                            continue;
                        const f32 hitDist = glm::max(arm.MinArmLength, hit.Hit.distance - arm.ProbeRadius);
                        if (hitDist < closestHitDistance)
                        {
                            closestHitDistance = hitDist;
                        }
                    }
                }
                targetDistance = closestHitDistance;
            }
            // 장애물에 부딪혀 거리가 줄어들 때는 벽 관통 방지를 위해 즉시 당기고,
            // 장애물이 사라져 넓어질 때는 부드럽게 LERP 복귀
            if (targetDistance < arm.CurrentArmLength)
            {
                arm.CurrentArmLength = targetDistance;
            }
            else
            {
                const f32 zoomBlend = 1.0f - std::exp(-std::max(arm.ZoomLagSpeed, 0.0f) * dt);
                arm.CurrentArmLength = glm::mix(arm.CurrentArmLength, targetDistance, zoomBlend);
            }

            // 4. 최종 카메라 위치 산출 (암 길이 + 소켓 오프셋)
            const vec3 socketOffsetWorld = armRot * arm.SocketOffset;
            const vec3 desiredPos = targetWorldPos + armDir * arm.CurrentArmLength + socketOffsetWorld;

            // 5. 카메라 지연 (Camera Lag) 보간 (프레임률 독립 지수 감쇠 + 데드존)
            vec3 finalCameraPos = desiredPos;
            if (arm.EnableCameraLag && arm.IsInitialized)
            {
                const vec3 delta = desiredPos - arm.PreviousDesiredPosition;
                const f32 dist = glm::length(delta);
                const f32 deadZone = std::max(arm.CameraLagDeadZone, 0.0f);
                if (dist > deadZone && dist > 1.0e-5f)
                {
                    // 데드존 경계까지만 부드럽게 추적해 미세 떨림 구간에서는 완전히 정지
                    const vec3 targetWithinZone = desiredPos - (delta / dist) * deadZone;
                    const f32 lagBlend = 1.0f - std::exp(-std::max(arm.CameraLagSpeed, 0.0f) * dt);
                    arm.PreviousDesiredPosition = glm::mix(arm.PreviousDesiredPosition, targetWithinZone, lagBlend);
                }
                finalCameraPos = arm.PreviousDesiredPosition;
            }
            else
            {
                arm.PreviousDesiredPosition = desiredPos;
                arm.IsInitialized = true;
            }

            // 6. 활성 카메라 또는 카메라를 붙이지 않은 암의 위치를 갱신한다.
            auto& camTransform = world.get<TransformComponent>(targetCamEntity);
            auto& camWorld = world.get<WorldTransformComponent>(targetCamEntity);
            // 부모 계층이 있는 경우 월드 좌표를 부모 기준 로컬 좌표로 변환하여 적용
            const auto* camHier = world.try_get<HierarchyComponent>(targetCamEntity);
            if (camHier && camHier->parent != entt::null && world.valid(camHier->parent))
            {
                if (const auto* parentWorld = world.try_get<WorldTransformComponent>(camHier->parent))
                {
                    const mat4 invParent = glm::inverse(parentWorld->worldMatrix);
                    const vec3 localPos = vec3(invParent * vec4(finalCameraPos, 1.0f));
                    const quat localRot = glm::quat_cast(invParent * glm::mat4_cast(armRot));
                    std::ignore = camTransform.SetLocalPosition(localPos);
                    camTransform.rotation = localRot;
                    std::ignore = camTransform.SynchronizeRotation();

                    glm::mat4 composedWorld;
                    if (TransformSystem::TryComposeWorld(camTransform, parentWorld->worldMatrix, composedWorld))
                    {
                        TransformSystem::UpdateWorld(camTransform, parentWorld->worldMatrix, camWorld);
                    }
                }
            }
            else
            {
                std::ignore = camTransform.SetLocalPosition(finalCameraPos);
                camTransform.rotation = armRot;
                std::ignore = camTransform.SynchronizeRotation();
                TransformSystem::UpdateRootWorld(camTransform, camWorld);
            }
        }
    }
}