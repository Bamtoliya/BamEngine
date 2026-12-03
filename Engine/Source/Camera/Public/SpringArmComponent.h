#pragma once

#include "ComponentAnnotations.h"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>

namespace Engine
{
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_SPRING_ARM"), CATEGORY("CATEGORY_CAMERA"))
    struct SpringArmComponent
    {
        REFLECT_BODY()

        // 추종할 대상 엔티티 (비어있고 부모가 있으면 부모 엔티티를 자동 추종)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_TARGET_ENTITY"), CATEGORY("CATEGORY_SPRING_ARM_FOLLOW"))
        entt::entity TargetEntity = entt::null;

        // 목표 암 길이 (m)
        PROPERTY(EDITABLE, RANGE(0.1, 100.0), DISPLAY_NAME("PROP_TARGET_ARM_LENGTH"),
            CATEGORY("CATEGORY_SPRING_ARM_FOLLOW"), UNITS("m"))
        f32 TargetArmLength = 4.0f;

        // 타깃 오브젝트(캐릭터) 중심 기준점 오프셋 (머리/상체 높이)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_TARGET_OFFSET"), CATEGORY("CATEGORY_SPRING_ARM_FOLLOW"))
        vec3 TargetOffset = vec3(0.0f, 1.6f, 0.0f);

        // 암 끝단에서 카메라 소켓 오프셋 (어깨 너머 숄더 뷰 등)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SOCKET_OFFSET"), CATEGORY("CATEGORY_SPRING_ARM_FOLLOW"))
        vec3 SocketOffset = vec3(0.0f, 0.3f, 0.0f);

        // 벽 충돌 감지용 구체 프로브 반지름
        PROPERTY(EDITABLE, RANGE(0.01, 1.0), DISPLAY_NAME("PROP_PROBE_RADIUS"), EDITCONDITION(DoCollisionTest),
            CATEGORY("CATEGORY_CAMERA_COLLISION"))
        f32 ProbeRadius = 0.25f;

        // 벽 가림 시 카메라를 앞으로 당길지 여부
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_DO_COLLISION_TEST"), CATEGORY("CATEGORY_CAMERA_COLLISION"))
        bool DoCollisionTest = true;

        // 카메라 위치 지연 스무딩
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLE_CAMERA_LAG"), CATEGORY("CATEGORY_CAMERA_SMOOTHING"))
            bool EnableCameraLag = true;

        // 위치 지연 추종 속도
        PROPERTY(EDITABLE, RANGE(0.1, 50.0), DISPLAY_NAME("PROP_CAMERA_LAG_SPEED"), EDITCONDITION(EnableCameraLag),
            CATEGORY("CATEGORY_CAMERA_SMOOTHING"))
            f32 CameraLagSpeed = 12.0f;

        // 목표 위치와의 거리가 이 반경(m) 이내면 카메라를 움직이지 않아 미세 떨림 억제
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 2.0), DISPLAY_NAME("PROP_CAMERA_LAG_DEADZONE"), EDITCONDITION(EnableCameraLag),
            CATEGORY("CATEGORY_CAMERA_SMOOTHING"))
            f32 CameraLagDeadZone = 0.04f;

        // 장애물 해제 시 카메라 암 길이 복귀 보간 속도
        PROPERTY(EDITABLE, RANGE(1.0, 50.0), DISPLAY_NAME("PROP_ZOOM_LAG_SPEED"), ALLOW_MISSING,
            CATEGORY("CATEGORY_CAMERA_SMOOTHING"))
            f32 ZoomLagSpeed = 12.0f;
        // 충돌 시 카메라 최소 허용 거리 (m)
        PROPERTY(EDITABLE, RANGE(0.1, 5.0), DISPLAY_NAME("PROP_MIN_ARM_LENGTH"), ALLOW_MISSING, EDITCONDITION(DoCollisionTest),
            CATEGORY("CATEGORY_CAMERA_COLLISION"))
            f32 MinArmLength = 0.3f;

        // 상하 회전 각도 제한 (Pitch Min / Max)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MIN_PITCH"), CATEGORY("CATEGORY_SPRING_ARM_ROTATION"))
            f32 MinPitch = -75.0f;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_MAX_PITCH"), CATEGORY("CATEGORY_SPRING_ARM_ROTATION"))
            f32 MaxPitch = 75.0f;

        // 회전 각도 (도 단위)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_CAMERA_PITCH"), CATEGORY("CATEGORY_SPRING_ARM_ROTATION"))
            f32 Pitch = -15.0f;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_YAW"), CATEGORY("CATEGORY_SPRING_ARM_ROTATION"))
            f32 Yaw = 0.0f;

        // 충돌 검사 대상 레이어 마스크
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_COLLISION_MASK"), EDITCONDITION(DoCollisionTest),
            CATEGORY("CATEGORY_CAMERA_COLLISION"))
            uint32 CollisionMask = 0xFFFFFFFFu;

        // ── 런타임 상태 (직렬화 제외) ──
        PROPERTY(READONLY, NOSERIALIZE, DISPLAY_NAME("PROP_CURRENT_ARM_LENGTH"), CATEGORY("CATEGORY_RUNTIME_STATE"))
            f32 CurrentArmLength = 4.0f;

        vec3 PreviousDesiredPosition = vec3(0.0f);
        vec3 AnchorPosition = vec3(0.0f);
        bool HasAnchor = false;
        bool IsInitialized = false;

        // ── 회전 제어 헬퍼 ──
        void AddPitch(f32 deltaDegrees)
        {
            Pitch = std::clamp(Pitch + deltaDegrees, MinPitch, MaxPitch);
        }

        void AddYaw(f32 deltaDegrees)
        {
            Yaw += deltaDegrees;
            while (Yaw > 180.0f) Yaw -= 360.0f;
            while (Yaw < -180.0f) Yaw += 360.0f;
        }

        void SetTargetEntity(entt::entity target) { TargetEntity = target; }
    };
}
