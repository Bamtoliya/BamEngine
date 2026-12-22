#include "Engine_Includes.h"
#include "ThirdPersonControllerSystem.h"
#include "ComponentEnable.h"
#include "Scene.h"
#include "WorldComponents.h"
#include "CharacterControllerComponent.h"
#include "ThirdPersonControllerComponent.h"
#include "SpringArmComponent.h"
#include "InputManager.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "NavigationSystem.h"
#endif
#include "HealthComponent.h"
#include "ActionCombatHelpers.h"
#include "CameraComponent.h"
#include "UIComponents.h"
#include "UIProjection.h"
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

EResult ThirdPersonControllerSystem::Initialize(void* arg)
{
    (void)arg;
    return EResult::Success;
}

ThirdPersonControllerSystem* ThirdPersonControllerSystem::Create(void* arg)
{
    auto* system = new ThirdPersonControllerSystem();
    if (system->Initialize(arg) != EResult::Success)
    {
        Safe_Release(system);
        return nullptr;
    }
    return system;
}

void ThirdPersonControllerSystem::Free() {}

void ThirdPersonControllerSystem::OnUpdate(entt::registry& globalRegistry, const vector<Scene*>& activeScenes, f32 dt)
{
    (void)globalRegistry;
    if (!std::isfinite(dt) || dt <= 0.0f) return;

    for (Scene* scene : activeScenes)
    {
        if (scene && scene->IsActive() && !scene->IsPaused())
            UpdateControllers(*scene, dt);
    }
}

namespace
{
#if BAM_WITH_NAVIGATION_MODULE
    struct ThirdPersonNavHookRegistrar
    {
        ThirdPersonNavHookRegistrar()
        {
            NavigationSystem::SetExternalControllerCheck([](const entt::registry& world, entt::entity entity) -> bool
            {
                return TryGetEnabledComponent<ThirdPersonControllerComponent>(world, entity) != nullptr;
            });
        }
    } s_ThirdPersonNavHookRegistrar;
#endif

    struct ThirdPersonMoveInput
    {
        vec2 Axis;
        bool Sprint;
        bool JumpPressed;
    };

    ThirdPersonMoveInput ReadMoveInput(const InputManager& input)
    {
        const f32 x = static_cast<f32>(input.IsActionHeld("Gameplay", "MoveRight")) -
            static_cast<f32>(input.IsActionHeld("Gameplay", "MoveLeft"));
        const f32 z = static_cast<f32>(input.IsActionHeld("Gameplay", "MoveForward")) -
            static_cast<f32>(input.IsActionHeld("Gameplay", "MoveBackward"));

        // 왼쪽 스틱은 키보드 입력에 더한다. 스틱의 위쪽이 -y이므로 전진(z)은 부호를 뒤집는다.
        const vec2 stick = input.GetActionMapGamepadStick("Gameplay", false);
        vec2 axis(x + stick.x, z - stick.y);
        if (glm::length2(axis) > 1.0f) axis = glm::normalize(axis);

        return { axis, input.IsActionHeld("Gameplay", "Sprint"), input.WasActionPressed("Gameplay", "Jump") };
    }

    struct LockOnState
    {
        bool Active = false;
        vec3 Position{ 0.0f };
    };

    uint64 ToTargetId(entt::entity entity) { return static_cast<uint64>(entt::to_integral(entity)); }

    // 락온 대상 갱신: 토글·전환 입력을 처리하고, 대상이 사라졌거나 멀어졌으면 해제한다.
    LockOnState UpdateLockOn(entt::registry& world, entt::entity self, ThirdPersonControllerComponent& ctrl,
        const SpringArmComponent* arm, const vec3& origin, const InputManager& input)
    {
        if (!ctrl.LockOnEnabled || !arm)
        {
            ctrl.LockOnTarget = entt::null;
            return {};
        }

        const auto lockablePosition = [&](entt::entity target) -> std::optional<vec3>
        {
            if (target == self || !world.valid(target)) return std::nullopt;
            const auto* health = world.try_get<HealthComponent>(target);
            const auto* worldTransform = world.try_get<WorldTransformComponent>(target);
            if (!health || health->isDead || !worldTransform) return std::nullopt;
            return vec3(worldTransform->worldMatrix[3]);
        };

        const f32 yaw = glm::radians(arm->Yaw);
        const vec3 forward(std::sin(yaw), 0.0f, std::cos(yaw));
        const vec3 right(std::cos(yaw), 0.0f, -std::sin(yaw));
        const f32 maxDistance = std::max(ctrl.LockOnMaxDistance, 1.0f);

        const auto collect = [&]()
        {
            std::vector<TargetCandidate> candidates;
            for (const auto target : world.view<HealthComponent, WorldTransformComponent>())
            {
                if (const auto position = lockablePosition(target))
                    candidates.push_back({ ToTargetId(target), *position });
            }
            return candidates;
        };
        const auto toEntity = [](uint64 id) { return static_cast<entt::entity>(static_cast<std::underlying_type_t<entt::entity>>(id)); };

        const bool hasTarget = ctrl.LockOnTarget != entt::null;
        if (input.WasActionPressed("Gameplay", "LockOn"))
        {
            if (hasTarget) ctrl.LockOnTarget = entt::null;
            else if (const auto best = TargetLockOnSelector::FindBestTarget(collect(), origin, forward, maxDistance, ctrl.LockOnMaxFovDeg))
                ctrl.LockOnTarget = toEntity(*best);
        }
        else if (hasTarget)
        {
            const bool left = input.WasActionPressed("Gameplay", "LockOnSwitchLeft");
            const bool rightPressed = input.WasActionPressed("Gameplay", "LockOnSwitchRight");
            if (left || rightPressed)
            {
                // 전환은 시야각 제한 없이 현재 대상의 좌우 이웃을 고른다.
                if (const auto next = TargetLockOnSelector::SwitchTarget(collect(), origin, forward, right, maxDistance, 360.0f,
                    ToTargetId(ctrl.LockOnTarget), rightPressed))
                    ctrl.LockOnTarget = toEntity(*next);
            }
        }

        if (ctrl.LockOnTarget == entt::null) return {};
        const auto position = lockablePosition(ctrl.LockOnTarget);
        // 해제 거리는 걸 때보다 넉넉히 두어 경계에서 깜빡이지 않게 한다.
        if (!position || glm::distance(*position, origin) > maxDistance * 1.25f)
        {
            ctrl.LockOnTarget = entt::null;
            return {};
        }
        return { true, *position };
    }

    const CameraComponent* FindMarkerCamera(const entt::registry& world)
    {
        const CameraComponent* fallback = nullptr;
        for (const auto entity : world.view<const CameraComponent>())
        {
            if (!IsComponentEnabled<CameraComponent>(world, entity)) continue;
            const auto& camera = world.get<const CameraComponent>(entity);
            if (!camera.GetCameraBuffer()) continue;
            if (camera.IsMainCamera) return &camera;
            if (!fallback) fallback = &camera;
        }
        return fallback;
    }

    // 표식은 캔버스(1920x1080) 아래의 단색 UIImage 마름모이다. PIE와 Client가 같은 UI 렌더 경로를 쓴다.
    entt::entity CreateLockOnMarker(Scene& scene)
    {
        auto& world = scene.GetRegistry();
        const entt::entity canvas = scene.CreateEntity().GetEntityHandle();
        world.emplace<FlagComponent>(canvas);
        world.emplace<NameComponent>(canvas).name = L"LockOnMarkerCanvas";
        world.emplace<HierarchyComponent>(canvas);
        world.emplace<CanvasComponent>(canvas);
        world.emplace<UIRenderOrderComponent>(canvas).zIndex = 1000;

        const entt::entity marker = scene.CreateEntity().GetEntityHandle();
        world.emplace<FlagComponent>(marker).flags = EEntityFlag::None;
        world.emplace<NameComponent>(marker).name = L"LockOnMarker";
        world.emplace<HierarchyComponent>(marker).parent = canvas;
        world.emplace<UIRenderOrderComponent>(marker);
        auto& rect = world.emplace<RectTransformComponent>(marker);
        rect.anchorMin = rect.anchorMax = vec2(0.0f);
        rect.pivot = vec2(0.5f);
        rect.sizeDelta = vec2(28.0f);
        rect.rotation = 45.0f;
        auto& image = world.emplace<UIImageComponent>(marker);
        image.color = vec4(1.0f, 0.25f, 0.2f, 0.9f);
        image.raycastTarget = false;
        world.get<HierarchyComponent>(canvas).children.push_back(marker);
        return marker;
    }

    // 락온 중이고 대상이 카메라 앞 화면 안에 있을 때만 표식을 보인다.
    void UpdateLockOnMarker(Scene& scene, ThirdPersonControllerComponent& ctrl, const LockOnState& lockOn)
    {
        auto& world = scene.GetRegistry();
        if (ctrl.LockOnMarker != entt::null && !world.valid(ctrl.LockOnMarker)) ctrl.LockOnMarker = entt::null;
        const bool wantMarker = ctrl.LockOnShowMarker && lockOn.Active;
        if (!wantMarker && ctrl.LockOnMarker == entt::null) return;
        if (ctrl.LockOnMarker == entt::null) ctrl.LockOnMarker = CreateLockOnMarker(scene);

        bool visible = false;
        vec2 canvasPosition(0.0f);
        if (wantMarker)
        {
            if (const auto* camera = FindMarkerCamera(world))
            {
                // 뷰포트 크기를 캔버스 크기와 같게 넘기면 결과가 곧바로 캔버스 좌표이다.
                const vec2 canvasSize = world.get<CanvasComponent>(world.get<HierarchyComponent>(ctrl.LockOnMarker).parent).referenceResolution;
                // shortcut: 대상 원점 +1m 위에 표시한다, 대상 높이를 알 수 있으면 그 값으로 바꾼다.
                const auto projected = UIProjection::WorldToCanvas(lockOn.Position + vec3(0.0f, 1.0f, 0.0f), *camera, canvasSize, canvasSize);
                visible = projected.isOnScreen;
                canvasPosition = projected.screenPosition;
            }
        }

        world.get<FlagComponent>(ctrl.LockOnMarker).flags = visible ? EEntityFlag::Default : EEntityFlag::None;
        if (visible) world.get<RectTransformComponent>(ctrl.LockOnMarker).anchoredPosition = canvasPosition;
    }

    SpringArmComponent* FindSpringArm(entt::registry& world, entt::entity entity, entt::entity configuredArm)
    {
        if (configuredArm != entt::null && world.valid(configuredArm))
        {
            if (auto* arm = TryGetEnabledComponent<SpringArmComponent>(world, configuredArm)) return arm;
        }

        if (auto* arm = TryGetEnabledComponent<SpringArmComponent>(world, entity)) return arm;

        if (const auto* hierarchy = world.try_get<HierarchyComponent>(entity))
        {
            for (const auto child : hierarchy->children)
            {
                if (!world.valid(child)) continue;
                if (auto* arm = TryGetEnabledComponent<SpringArmComponent>(world, child)) return arm;
            }
        }

        return nullptr;
    }

    // lockYaw가 true이면 좌우 회전은 락온이 맡고, 상하 회전만 입력을 받는다.
    void UpdateOrbit(SpringArmComponent& arm, const ThirdPersonControllerComponent& ctrl, const InputManager& input, bool lockYaw, f32 dt)
    {
        const f32 pitchSign = ctrl.InvertPitch ? 1.0f : -1.0f;
        if (!ctrl.RequireRightClickToRotate || input.IsActionHeld("Gameplay", "OrbitCamera"))
        {
            const vec2 mouseDelta = input.GetActionMapMouseDelta("Gameplay");
            if (glm::length(mouseDelta) > 0.0001f)
            {
                if (!lockYaw) arm.Yaw += mouseDelta.x * ctrl.MouseSensitivity;
                arm.Pitch += mouseDelta.y * ctrl.MouseSensitivity * pitchSign;
                arm.Pitch = std::clamp(arm.Pitch, arm.MinPitch, arm.MaxPitch);
            }
        }

        // 오른쪽 스틱: 마우스와 달리 프레임당 이동량이 아니라 기울기이므로 시간을 곱한다.
        const vec2 look = input.GetActionMapGamepadStick("Gameplay", true);
        if (glm::length2(look) > 0.0f)
        {
            if (!lockYaw) arm.Yaw += look.x * ctrl.GamepadLookSpeed * dt;
            arm.Pitch = std::clamp(arm.Pitch + look.y * ctrl.GamepadLookSpeed * dt * pitchSign, arm.MinPitch, arm.MaxPitch);
        }

        const f32 scrollY = input.GetActionMapMouseScrollDeltaY("Gameplay");
        if (std::abs(scrollY) > 0.001f)
            arm.TargetArmLength = std::clamp(arm.TargetArmLength - scrollY * ctrl.ZoomSensitivity, 0.5f, 50.0f);
    }

    void ApplyMovement(CharacterControllerComponent& kcc, TransformComponent& transform,
        const ThirdPersonControllerComponent& ctrl, const ThirdPersonMoveInput& moveInput, f32 armYaw, f32 dt)
    {
        const quat yawRotation = quat(vec3(0.0f, glm::radians(armYaw), 0.0f));
        // 키보드 대각선처럼 1을 넘는 입력만 줄이고, 스틱을 조금 기울인 값은 그대로 두어 걷는 속도가 입력에 비례한다.
        vec3 moveDirection = yawRotation * vec3(moveInput.Axis.x, 0.0f, moveInput.Axis.y);
        if (glm::length2(moveDirection) > 1.0f)
            moveDirection = glm::normalize(moveDirection);

        const f32 speedFactor = moveInput.Sprint ? ctrl.SprintMultiplier : 1.0f;
        kcc.Move(moveDirection * speedFactor, moveInput.Sprint);
        if (moveInput.JumpPressed)
            kcc.Jump();

        if (ctrl.OrientRotationToMovement && glm::length2(moveDirection) > 0.001f)
        {
            const f32 targetAngle = std::atan2(moveDirection.x, moveDirection.z);
            const quat targetRotation = glm::angleAxis(targetAngle, vec3(0.0f, 1.0f, 0.0f));
            const f32 blend = glm::clamp(ctrl.RotationSmoothSpeed * dt, 0.0f, 1.0f);
            (void)transform.SetLocalRotation(glm::slerp(transform.rotation, targetRotation, blend));
        }
    }
}

void ThirdPersonControllerSystem::UpdateControllers(Scene& scene, f32 dt)
{
    auto& world = scene.GetRegistry();
    const auto& input = InputManager::Get();
    const auto defaultMoveInput = ReadMoveInput(input);

    auto view = world.view<ThirdPersonControllerComponent, CharacterControllerComponent, TransformComponent>();
    for (const auto entity : view)
    {
        auto& ctrl = view.get<ThirdPersonControllerComponent>(entity);
        const ThirdPersonMoveInput graphMoveInput{
            std::exchange(ctrl.GraphMoveAxis, vec2(0.0f)),
            std::exchange(ctrl.GraphSprint, false),
            std::exchange(ctrl.GraphJumpRequested, false)
        };
        if (!IsComponentEnabled<ThirdPersonControllerComponent, CharacterControllerComponent>(world, entity)) continue;

        const auto* flag = world.try_get<FlagComponent>(entity);
        if (flag && (!flag->IsActive() || HasFlag(flag->flags, EEntityFlag::Paused) || HasFlag(flag->flags, EEntityFlag::Dead)))
            continue;

        if (!ctrl.InputEnabled) continue;

        auto* arm = FindSpringArm(world, entity, ctrl.SpringArmEntity);
        auto& kcc = view.get<CharacterControllerComponent>(entity);
        auto& transform = view.get<TransformComponent>(entity);

        const auto* worldTransform = world.try_get<WorldTransformComponent>(entity);
        const vec3 origin = worldTransform ? vec3(worldTransform->worldMatrix[3]) : transform.position;
        const LockOnState lockOn = UpdateLockOn(world, entity, ctrl, arm, origin, input);
        UpdateLockOnMarker(scene, ctrl, lockOn);
        vec3 toLockTarget = lockOn.Position - origin;
        toLockTarget.y = 0.0f;
        const bool lockActive = lockOn.Active && glm::length2(toLockTarget) > 1.0e-4f;

        if (arm)
        {
            UpdateOrbit(*arm, ctrl, input, lockActive, dt);
            if (lockActive)
            {
                // 카메라를 타깃 쪽으로 돌린다. 각도 차이는 -180~180으로 접어 가까운 방향으로 돈다.
                const f32 targetYaw = glm::degrees(std::atan2(toLockTarget.x, toLockTarget.z));
                const f32 delta = std::remainder(targetYaw - arm->Yaw, 360.0f);
                arm->AddYaw(delta * (1.0f - std::exp(-std::max(ctrl.LockOnTurnSpeed, 0.0f) * dt)));
            }
        }

        const auto& moveInput = ctrl.UseGraphMoveInput ? graphMoveInput : defaultMoveInput;
        ApplyMovement(kcc, transform, ctrl, moveInput, arm ? arm->Yaw : 0.0f, dt);

        if (lockActive)
        {
            // 락온 중에는 이동 방향이 아니라 타깃을 바라본다.
            const quat targetRotation = glm::angleAxis(std::atan2(toLockTarget.x, toLockTarget.z), vec3(0.0f, 1.0f, 0.0f));
            const f32 blend = glm::clamp(ctrl.RotationSmoothSpeed * dt, 0.0f, 1.0f);
            (void)transform.SetLocalRotation(glm::slerp(transform.rotation, targetRotation, blend));
        }
    }
}