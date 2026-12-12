#pragma once

#include "System.h"
#include "BuoyancyComponent.h"
#include "RigidBodyComponent.h"
#include "WaterSurface.h"

namespace Engine
{
    // BuoyancyComponent가 붙은 동적 RigidBodyComponent에 부력·항력을 쌓는다. PhysicsSystem보다 먼저 등록해야
    // 같은 고정 스텝의 AccumulatedForce/Torque가 적분에 쓰인다.
    class ENGINE_API BuoyancySystem : public ISystem
    {
    public:
        BuoyancySystem() = default;
        ~BuoyancySystem() override = default;

        static BuoyancySystem* Create(void* arg = nullptr);
        EResult Initialize(void* arg = nullptr);
        void Free() override;

        void OnFixedUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt) override;
        uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::All); }

        // 월드 행렬(회전·스케일 포함)에 놓인 폰툰 8점의 부력·항력을 한 몸에 합산해 body.AccumulatedForce/Torque에 더한다.
        // 질량 중심은 월드 행렬의 평행이동으로 본다. 잠긴 폰툰이 없으면 아무것도 더하지 않는다(물 밖 힘 0).
        // Scene 없이 검증할 수 있도록 분리했다. gravity는 크기만 쓴다.
        static void Apply(BuoyancyComponent& buoyancy, RigidBodyComponent& body, const mat4& worldMatrix, f32 time, const vec3& gravity, const entt::registry* sceneRegistry = nullptr);
    };
}
