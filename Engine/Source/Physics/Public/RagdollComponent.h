#pragma once

#include "ComponentAnnotations.h"

#include "Types.h"

#include <entt/entity/entity.hpp>
#include <vector>

namespace Engine
{
    // 본 하나에 대응하는 위치 기반(PBD) 입자. 부모-자식 입자는 활성화 시점의 거리를 유지한다.
    struct RagdollParticle
    {
        int32 Bone = -1;
        int32 Parent = -1;      // 입자 인덱스. 선택된 조상이 없으면 -1.
        int32 Child = -1;       // 방향 기준으로 쓰는 첫 자식 입자 인덱스. 없으면 -1.
        f32 RestLength = 0.f;   // 부모 입자와의 유지 거리.
        vec3 Pos = vec3(0.f);   // 월드 공간.
        vec3 Prev = vec3(0.f);
        vec3 RefDir = vec3(0.f, 1.f, 0.f); // 활성화 시점의 본 -> Child 입자 월드 방향.
        mat3 RefRot = mat3(1.f);           // 활성화 시점의 본 월드 3x3 (스케일 포함).
    };

    // 사망 시 본 체인을 물리로 쓰러뜨리는 최소 래그돌. RagdollSystem::Activate로 켠다.
    STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_RAGDOLL"), CATEGORY("CATEGORY_PHYSICS_3D"))
    struct RagdollComponent
    {
        REFLECT_BODY()
        PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
        bool Enabled = true;
        static constexpr auto ComponentEnableMember = &RagdollComponent::Enabled;

        PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_GRAVITY_SCALE"), CATEGORY("CATEGORY_BODY_DYNAMICS"))
        f32 GravityScale = 1.f;
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0e3), DISPLAY_NAME("PROP_LINEAR_DAMPING"),
            CATEGORY("CATEGORY_BODY_DYNAMICS"))
        f32 Damping = 0.5f;
        // 입자가 바닥 위에서 유지하는 높이.
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(0.0, 1.0e3), DISPLAY_NAME("PROP_RADIUS"),
            CATEGORY("CATEGORY_BODY_DYNAMICS"))
        f32 Radius = 0.05f;
        PROPERTY(EDITABLE, ALLOW_MISSING, RANGE(1.0, 32.0), DISPLAY_NAME("PROP_RAGDOLL_SOLVER_ITERATIONS"),
            CATEGORY("CATEGORY_BODY_DYNAMICS"))
        int32 SolverIterations = 8;

        // 런타임 상태 (비직렬화).
        bool Active = false;
        entt::entity AnimatorEntity = entt::null;
        std::vector<RagdollParticle> Particles;
    };
}
