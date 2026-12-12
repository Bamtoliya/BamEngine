#pragma once

#include "ComponentAnnotations.h"
#include "Types.h"
#include <entt/entity/entity.hpp>

namespace Engine
{
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_THIRD_PERSON_CONTROLLER"), CATEGORY("CATEGORY_PHYSICS"), REQUIRE_COMPONENTS(TransformComponent, WorldTransformComponent, CharacterControllerComponent))
        struct ThirdPersonControllerComponent
    {
        REFLECT_BODY()

        // 조작할 스프링 암 엔티티 (비어있으면 동일 엔티티 또는 자식/부모에서 자동 탐색)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SPRING_ARM_ENTITY"), CATEGORY("CATEGORY_CONTROLLER_CAMERA_INPUT"))
        entt::entity SpringArmEntity = entt::null;

        // 마우스 회전 감도
        PROPERTY(EDITABLE, RANGE(0.01, 2.0), DISPLAY_NAME("PROP_MOUSE_SENSITIVITY"), CATEGORY("CATEGORY_CONTROLLER_CAMERA_INPUT"))
        f32 MouseSensitivity = 0.15f;

        // 마우스 휠 줌 감도
        PROPERTY(EDITABLE, RANGE(0.1, 5.0), DISPLAY_NAME("PROP_ZOOM_SENSITIVITY"), CATEGORY("CATEGORY_CONTROLLER_CAMERA_INPUT"))
        f32 ZoomSensitivity = 0.5f;

        // 마우스 우클릭을 누르고 있을 때만 카메라 회전 (false면 상시 회전)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_REQUIRE_RIGHT_CLICK_ROTATE"), CATEGORY("CATEGORY_CONTROLLER_CAMERA_INPUT"))
        bool RequireRightClickToRotate = true;

        // Pitch(상하) 회전 반전 여부
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_INVERT_PITCH"), CATEGORY("CATEGORY_CONTROLLER_CAMERA_INPUT"))
        bool InvertPitch = false;

        
        // 캐릭터가 이동하는 방향을 바라보도록 자동 회전
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ORIENT_ROTATION_TO_MOVEMENT"), CATEGORY("CATEGORY_CONTROLLER_MOVEMENT"))
        bool OrientRotationToMovement = true;

        // 이동 방향 정렬과 락온에 사용하는 몸체 회전 보간 속도
        PROPERTY(EDITABLE, CATEGORY("CATEGORY_CONTROLLER_MOVEMENT"), RANGE(1.0, 30.0), DISPLAY_NAME("PROP_ROTATION_SMOOTH_SPEED"), EDITCONDITION(OrientRotationToMovement || LockOnEnabled))
        f32 RotationSmoothSpeed = 12.0f;

        // 입력 활성화 여부
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_INPUT_ENABLED"))
        bool InputEnabled = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_USE_GRAPH_MOVE_INPUT"), CATEGORY("CATEGORY_CONTROLLER_MOVEMENT"))
            bool UseGraphMoveInput = false;

        vec2 GraphMoveAxis = vec2(0.0f);
        bool GraphSprint = false;
        bool GraphJumpRequested = false;

        // 오른쪽 스틱 카메라 회전 속도 (deg/s, 스틱을 끝까지 기울였을 때)
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(10.0, 720.0), DISPLAY_NAME("PROP_GAMEPAD_LOOK_SPEED"), CATEGORY("CATEGORY_CONTROLLER_CAMERA_INPUT"))
        f32 GamepadLookSpeed = 140.0f;

        // 타깃 락온: "Gameplay" 맵의 LockOn(토글), LockOnSwitchLeft/LockOnSwitchRight(타깃 전환) 액션으로 조작한다.
        // 후보는 HealthComponent를 가진 살아 있는 다른 엔티티이다.
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_LOCK_ON_ENABLED"), CATEGORY("CATEGORY_CONTROLLER_LOCK_ON"))
            bool LockOnEnabled = true;

        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1.0, 100.0), DISPLAY_NAME("PROP_LOCK_ON_MAX_DISTANCE"), EDITCONDITION(LockOnEnabled), CATEGORY("CATEGORY_CONTROLLER_LOCK_ON"))
            f32 LockOnMaxDistance = 20.0f;

        // 락온을 걸 때 카메라 정면 기준 허용 시야각(전체 각도)
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(10.0, 360.0), DISPLAY_NAME("PROP_LOCK_ON_MAX_FOV"), EDITCONDITION(LockOnEnabled), CATEGORY("CATEGORY_CONTROLLER_LOCK_ON"))
            f32 LockOnMaxFovDeg = 120.0f;

        // 카메라가 타깃을 향해 도는 속도 (클수록 빠르다)
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1.0, 30.0), DISPLAY_NAME("PROP_LOCK_ON_TURN_SPEED"), EDITCONDITION(LockOnEnabled), CATEGORY("CATEGORY_CONTROLLER_LOCK_ON"))
            f32 LockOnTurnSpeed = 8.0f;

        // 락온 대상 위에 표식(런타임 UI)을 그린다
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_LOCK_ON_SHOW_MARKER"), EDITCONDITION(LockOnEnabled), CATEGORY("CATEGORY_CONTROLLER_LOCK_ON"))
            bool LockOnShowMarker = true;

        // 현재 락온 대상(런타임 전용, 저장하지 않는다)
        entt::entity LockOnTarget = entt::null;

        // 락온 표식 UI 엔티티(런타임 전용, 처음 필요할 때 만든다)
        entt::entity LockOnMarker = entt::null;

        // Shift(달리기) 시 속도 배율
        PROPERTY(EDITABLE, RANGE(1.0, 3.0), DISPLAY_NAME("PROP_SPRINT_MULTIPLIER"), CATEGORY("CATEGORY_CONTROLLER_MOVEMENT"))
        f32 SprintMultiplier = 1.6f;
    };
}