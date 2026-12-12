#pragma once

#include "System.h"
#include "RagdollComponent.h"

#include <functional>

namespace Engine
{
    class ENGINE_API RagdollSystem : public ISystem
    {
    public:
        RagdollSystem() = default;
        ~RagdollSystem() override = default;

        static RagdollSystem* Create(void* arg = nullptr);
        EResult Initialize(void* arg = nullptr);
        void Free() override;

        // 애니메이션/타임라인이 finalBoneMatrices를 쓴 뒤에 덮어써야 하므로 LateUpdate에서 돈다.
        void OnLateUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt) override;
        uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::All); }

        // 현재 애니메이션 포즈에서 래그돌을 시작한다. RagdollComponent가 없으면 기본값으로 추가한다.
        static bool Activate(Scene& scene, entt::entity entity);
        // 래그돌을 끈다. 애니메이터가 다음 프레임부터 포즈를 다시 쓴다(블렌드 복귀 없음).
        static void Deactivate(Scene& scene, entt::entity entity);

        // Scene 없이 검증 가능한 솔버. groundY(pos)는 입자 아래 바닥 높이, 없으면 -FLT_MAX.
        static void Step(RagdollComponent& ragdoll, f32 dt, const std::function<f32(const vec3&)>& groundY);
    };
}
