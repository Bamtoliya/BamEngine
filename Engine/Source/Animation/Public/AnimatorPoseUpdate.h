#pragma once

#include "Engine_API.h"

namespace Engine
{
    struct AnimatorComponent;
    class Skeleton;

    enum class EAnimatorBasePoseSource
    {
        None,
        Clip,
        StateMachine,
    };

    [[nodiscard]] ENGINE_API EAnimatorBasePoseSource UpdateAnimatorBasePose(
        AnimatorComponent& animator, const Skeleton& skeleton, float dt);

    // 기본 포즈(animator.localBonePose) 위에 재생 중인 레이어를 마스크대로 덮어쓴다. 스키닝 행렬은 만들지 않는다.
    ENGINE_API void ApplyAnimatorLayers(AnimatorComponent& animator, const Skeleton& skeleton, float dt);

    ENGINE_API void UpdateAnimatorSkinning(AnimatorComponent& animator, const Skeleton& skeleton, float dt);
}