#pragma once

#include "ComponentAnnotations.h"
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstdint>

namespace Engine
{
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_NETWORK_TRANSFORM"), CATEGORY("CATEGORY_NETWORK"))
    struct NetworkTransformComponent
    {
        REFLECT_BODY()

        // 초당 동기화 횟수 (기본 20Hz)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SYNC_RATE"), STEP(1.0), SNAP_STEP(5.0), CATEGORY("CATEGORY_NETWORK_SYNC"))
        float SyncRate = 20.0f;

        // 위치 변화 감지 임계치 (단위: 미터, 1cm 이상 이동 시 전송)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_POS_THRESHOLD"), STEP(0.01), EDITCONDITION(SyncPosition),
            CATEGORY("CATEGORY_NETWORK_SYNC"))
        float PositionThreshold = 0.01f;

        // 회전 변화 감지 임계치 (단위: 라디안, 약 0.5도)
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ROT_THRESHOLD"), STEP(0.01), EDITCONDITION(SyncRotation),
            CATEGORY("CATEGORY_NETWORK_SYNC"))
        float RotationThreshold = 0.0087f;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SYNC_POSITION"), CATEGORY("CATEGORY_NETWORK_SYNC"))
        bool SyncPosition = true;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SYNC_ROTATION"), CATEGORY("CATEGORY_NETWORK_SYNC"))
        bool SyncRotation = true;

        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_SYNC_SCALE"), VISIBLE(false))
        bool SyncScale = false; // 기본적으로 스케일은 고정 에셋이 많으므로 대역폭 절약

        // 클라이언트 수신측 LERP 보간 추종 속도
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_INTERPOLATION_SPEED"), STEP(1.0), CATEGORY("CATEGORY_NETWORK_SMOOTHING"))
        float InterpolationSpeed = 15.0f;

        // 속도 기반 외삽(Dead Reckoning) 활성화 여부
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_USE_DEAD_RECKONING"),
            CATEGORY("CATEGORY_NETWORK_SMOOTHING"))
        bool UseDeadReckoning = true;

        // 최대 외삽 허용 시간 (초, 기본 250ms)
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_MAX_EXTRAPOLATION_TIME"), STEP(0.01),
            CATEGORY("CATEGORY_NETWORK_SMOOTHING"), EDITCONDITION(UseDeadReckoning))
        float MaxExtrapolationTime = 0.25f;

        // 오차가 임계치보다 크면 보간을 건너뛰고 즉시 순간이동(Teleport)
        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_TELEPORT_THRESHOLD"), STEP(1.0),
            CATEGORY("CATEGORY_NETWORK_SMOOTHING"))
        float TeleportThreshold = 10.0f;

        // --- 런타임 비직렬화 상태 필드 ---
        glm::vec3 LastSentPosition{ 0.0f };
        glm::quat LastSentRotation = glm::identity<glm::quat>();
        glm::vec3 LastSentScale{ 1.0f };
        glm::vec3 LastSentVelocity{ 0.0f };

        glm::vec3 PreviousPosition{ 0.0f };
        glm::quat PreviousRotation = glm::identity<glm::quat>();

        glm::vec3 TargetPosition{ 0.0f };
        glm::quat TargetRotation = glm::identity<glm::quat>();
        glm::vec3 TargetScale{ 1.0f };
        glm::vec3 TargetVelocity{ 0.0f };

        float TimeSinceLastSnapshot = 0.0f;
        float SnapshotInterval = 0.05f; // 기본 20Hz (1.0f / SyncRate)
        float SyncAccumulator = 0.0f;
        bool HasInitialState = false;
    };
}
