#include "AnimationSystem.h"
#include "ComponentEnable.h"
#include "AnimatorComponent.h"
#include "ModelRendererComponent.h"
#include "FlagComponent.h"
#include "HierarchyComponent.h"
#include "AnimationEvaluator.h"
#include "Scene.h"
#include "SceneDomainHooks.h"
#include "AnimationSceneQuery.h"
#include "GameplayFeedbackService.h"
#include "Skeleton.h"
#include "AnimatorPoseUpdate.h"
#include "RootMotion.h"
#include "AnimationIK.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "CharacterControllerComponent.h"
#include "PhysicsDomainHooks.h"
#include <algorithm>
#if BAM_EDITOR
#include "Logger.h"
#include "ReflectionRegistry.h"
#include "ResourceManager.h"
#include <filesystem>
#include <string_view>
#include <unordered_set>
#endif

namespace
{
    void UpdateCompactMorphWeights(AnimatorComponent& animator)
    {
        auto& result = animator.evaluatedMorphWeights;
        result.clear();
        const auto& state = animator.runtimeState;
        if (state.HasStateMachine())
        {
            auto evaluate = [](const auto& samples)
            {
                std::unordered_map<std::string, f32> weights;
                f32 total = 0.f;
                for (const auto& sample : samples)
                {
                    const auto* clip = sample.Clip.Get();
                    if (!clip || !clip->IsResident() || !std::isfinite(sample.Weight) || sample.Weight <= 0.f) continue;
                    std::unordered_map<std::string, f32> values;
                    AnimationEvaluator::EvaluateMorphWeights(*clip, sample.Time, values, sample.Looping);
                    for (const auto& [name, value] : values) weights[name] += value * sample.Weight;
                    total += sample.Weight;
                }
                if (total > 0.f) for (auto& [name, value] : weights) value /= total;
                return weights;
            };
            result = evaluate(state.GetModelCurrentSamples());
            if (!state.GetModelTargetSamples().empty())
            {
                const auto alpha = std::clamp(state.GetModelTransitionAlpha(), 0.f, 1.f);
                for (auto& [name, value] : result) value *= (1.f - alpha);
                for (const auto& [name, value] : evaluate(state.GetModelTargetSamples())) result[name] += value * alpha;
            }
        }
        else if (const auto* clip = animator.currentClip.Get(); clip && clip->IsResident() && clip->HasMorphTracks())
            AnimationEvaluator::EvaluateMorphWeights(*clip, animator.currentTime, result, animator.isLooping);
    }
}

AnimationSystem* AnimationSystem::Create(void* arg)
{
	auto* instance = new AnimationSystem();
	if (instance->Initialize(arg) != EResult::Success)
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

#if BAM_EDITOR
void AnimationSystem::PrepareSceneControllerResources(const Scene& scene)
{
	if (!ReflectionRegistry::IsCreated() || !ResourceManager::IsCreated()) return;

	const auto& world = scene.GetRegistry();
	std::unordered_set<std::string_view> preparedPaths;
	for (auto [entity, animator] : world.view<const AnimatorComponent>().each())
	{
		if (!IsComponentEnabled(world, entity, animator) || animator.controllerPath.empty()) continue;
		if (!preparedPaths.emplace(animator.controllerPath).second) continue;

		// 역직렬화가 클립을 리소스 매니저에 올린다. 엔티티 바인딩은 첫 게임 틱에서 수행한다.
		try
		{
			AnimatorStateMachine controller;
			controller.LoadFromFile(animator.controllerPath);
		}
		catch (const std::filesystem::filesystem_error& error)
		{
			BAM_LOG(Warn, "Engine", "AnimatorTiming", "Scene preparation failed for '{}': {}", animator.controllerPath, error.what());
		}
	}
}

namespace
{
	struct AnimationSceneOpenedAutoRegister
	{
		AnimationSceneOpenedAutoRegister()
		{
			Engine::SceneDomainHooks::RegisterSceneOpenedHook(this, [](Engine::Scene& scene)
			{
				Engine::AnimationSystem::PrepareSceneControllerResources(scene);
			});
		}
	};
	AnimationSceneOpenedAutoRegister g_AnimationSceneOpenedAutoRegister;
}
#endif

ComponentAccessDesc AnimationSystem::GetAccessDesc() const
{
	return ComponentAccessDesc{}
		.Read<FlagComponent>()
		.Read<HierarchyComponent>()
		.Read<WorldTransformComponent>()
		.Read<ModelRendererComponent>()
		.Write<AnimatorComponent>()
		.Write<AnimationIKComponent>()
		.Write<TransformComponent>()
		.AllowParallel(false);
}

void AnimationSystem::OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt)
{
	(void)registry;
	if (!std::isfinite(dt) || dt <= 0.0f) return;

	for (Scene* scene : activeScenes)
	{
		if (!scene || !scene->IsActive() || scene->IsPaused()) continue;

		auto& world = scene->GetRegistry();
		auto view = world.view<AnimatorComponent>();

		for (auto entity : view)
		{
			if (!IsComponentEnabled<AnimatorComponent>(world, entity)) continue;
			const auto* flag = world.try_get<FlagComponent>(entity);
			if (flag && (!flag->IsActiveInHierarchy() ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Paused) ||
				HasFlag(flag->effectiveFlags, EEntityFlag::Dead)))
			{
				continue;
			}

			auto& animator = view.get<AnimatorComponent>(entity);

			// 1. 컨트롤러 경로 변경 동기화
			if (animator.controllerPath != animator.loadedControllerPath)
			{
				if (animator.controllerPath.empty())
				{
					animator.ClearController();
				}
				else if (!animator.LoadController(animator.controllerPath))
				{
					// 기존 정책: 같은 실패 경로를 매 프레임 다시 로드하지 않는다.
					animator.loadedControllerPath = animator.controllerPath;
				}
			}

			// 2. 스켈레톤과 재생 상태 확인
            const auto* compactRenderer = TryGetEnabledComponent<ModelRendererComponent>(world, entity);
            const auto* compactModel = compactRenderer ? compactRenderer->modelHandle.Get() : nullptr;
            const auto compactSkeleton = compactModel ? compactModel->GetSkeleton() : ResourceHandle<Skeleton>{};
            if (animator.compactPoseSkeleton != compactSkeleton)
            {
                animator.compactPoseSkeleton = compactSkeleton;
                animator.finalBoneMatrices.clear();
                animator.localBonePose.clear();
                animator.blendFromPose.clear();
            }
			const auto* skeleton = compactModel ? compactSkeleton.Get() : FindEnabledSkeletonInHierarchy(world, entity);
            if (!skeleton)
            {
                const auto* model = compactModel;
                if (!model || !model->IsResident() || model->GetSkeleton().GetRawHandle().IsValid()) continue;
                if (!animator.isPlaying) { UpdateCompactMorphWeights(animator); continue; }
                const f32 step = dt * CombatEffectService::GetEntityTimeScale(world, entity) * animator.playRate;
                if (!std::isfinite(step) || step == 0.f) continue;
                if (animator.runtimeState.HasStateMachine())
                {
                    animator.runtimeState.UpdateModelMotion(step);
                    animator.currentTime = animator.runtimeState.GetStateTime();
                    UpdateCompactMorphWeights(animator);
                    for (const auto& event : animator.runtimeState.PopTriggeredNotifies())
                        for (const auto& callback : animator.notifyCallbacks)
                            if (callback) callback(entity, event);
                    continue;
                }
                const auto* clip = animator.currentClip.Get();
                if (!clip || !clip->IsResident()) continue;
                const f64 tps = clip->GetTicksPerSecond() > 0.0 ? clip->GetTicksPerSecond() : 25.0;
                const f32 duration = static_cast<f32>(clip->GetDuration() / tps);
                if (!std::isfinite(step) || !std::isfinite(duration) || duration <= 0.f) continue;
                animator.currentTime += step;
                if (animator.isLooping)
                {
                    animator.currentTime = std::fmod(animator.currentTime, duration);
                    if (animator.currentTime < 0.f) animator.currentTime += duration;
                }
                else if (animator.currentTime >= duration || animator.currentTime < 0.f)
                {
                    animator.currentTime = std::clamp(animator.currentTime, 0.f, duration);
                    animator.isPlaying = false;
                }
                UpdateCompactMorphWeights(animator);
                continue;
            }

			if (!animator.isPlaying)
			{
                if (compactModel) UpdateCompactMorphWeights(animator);
				if (animator.finalBoneMatrices.empty())
				{
					if (const auto* clip = animator.currentClip.Get(); compactModel && clip && !animator.runtimeState.HasStateMachine())
                        Engine::AnimationEvaluator::EvaluateSkinningMatrices(*clip, *skeleton, animator.currentTime, animator.finalBoneMatrices, animator.isLooping);
                    else
                        Engine::AnimationEvaluator::EvaluateBindPoseSkinningMatrices(*skeleton, animator.finalBoneMatrices);
				}
				continue;
			}

			// 엔티티별 히트스톱: 배율이 0이면 포즈를 그대로 두고, 아니면 이 엔티티의 dt만 줄인다.
			const f32 entityDt = dt * CombatEffectService::GetEntityTimeScale(world, entity);
			if (entityDt <= 0.0f) continue;

			const float prevTime = animator.currentTime;
			const auto source = Engine::UpdateAnimatorBasePose(animator, *skeleton, entityDt);
			if (source == Engine::EAnimatorBasePoseSource::None)
			{
				if (animator.finalBoneMatrices.empty())
				{
					Engine::AnimationEvaluator::EvaluateBindPoseSkinningMatrices(*skeleton, animator.finalBoneMatrices);
				}
				continue;
			}

			if (source == Engine::EAnimatorBasePoseSource::StateMachine)
			{
				const auto notifies = animator.runtimeState.PopTriggeredNotifies();
				for (const auto& event : notifies)
				{
					for (const auto& callback : animator.notifyCallbacks)
					{
						if (callback) callback(entity, event);
					}
				}
			}

			if (animator.applyRootMotion)
			{
				const Animation* clip = nullptr;
				bool isLooping = animator.isLooping;
				if (source == Engine::EAnimatorBasePoseSource::Clip)
				{
					clip = animator.currentClip.Get();
				}
				else if (source == Engine::EAnimatorBasePoseSource::StateMachine)
				{
					clip = animator.runtimeState.GetCurrentClip();
					if (const auto* sm = animator.runtimeState.GetStateMachine().get())
					{
						if (const auto* st = sm->FindState(animator.runtimeState.GetCurrentStateName()))
							isLooping = st->isLooping;
					}
				}

				if (clip)
				{
					int32 rootBoneIdx = 0;
					if (!animator.rootMotionBoneName.empty())
					{
						std::wstring wname = Engine::Unicode::Utf8ToWide(animator.rootMotionBoneName);
						uint32 idx = skeleton->GetBoneIndex(wname);
						if (idx != UINT32_MAX) rootBoneIdx = static_cast<int32>(idx);
					}

					const auto delta = ExtractRootMotionDelta(*clip, rootBoneIdx, prevTime, animator.currentTime, isLooping, skeleton);
					if (delta.valid)
					{
						animator.lastRootMotionDeltaPos = delta.deltaPosition;
						animator.lastRootMotionDeltaRot = delta.deltaRotation;

						if (auto* transform = world.try_get<TransformComponent>(entity))
						{
							(void)transform->TranslateLocal(delta.deltaPosition);
							(void)transform->SetLocalRotation(transform->rotation * delta.deltaRotation);
						}

						if (static_cast<size_t>(rootBoneIdx) < animator.localBonePose.size())
						{
							animator.localBonePose[rootBoneIdx].Position = vec3(0.0f);
							animator.localBonePose[rootBoneIdx].Rotation = glm::identity<quat>();
						}
					}
				}
			}

			Engine::UpdateAnimatorSkinning(animator, *skeleton, entityDt);

			if (animator.applyRootMotion)
			{
				int32 rootBoneIdx = 0;
				if (!animator.rootMotionBoneName.empty())
				{
					std::wstring wname(Engine::Unicode::Utf8ToWide(animator.rootMotionBoneName));
					uint32 idx = skeleton->GetBoneIndex(wname);
					if (idx != UINT32_MAX) rootBoneIdx = static_cast<int32>(idx);
				}

				if (static_cast<size_t>(rootBoneIdx) < animator.localBonePose.size())
				{
					animator.localBonePose[rootBoneIdx].Position = vec3(0.0f);
					animator.localBonePose[rootBoneIdx].Rotation = glm::identity<quat>();
					Engine::AnimationEvaluator::BuildSkinningMatrices(*skeleton, animator.localBonePose, animator.finalBoneMatrices);
				}
			}

			if (compactModel) UpdateCompactMorphWeights(animator);
            else if (const Animation* activeClip = animator.currentClip.Get(); activeClip && activeClip->HasMorphTracks())
			{
				Engine::AnimationEvaluator::EvaluateMorphWeights(*activeClip, animator.currentTime, animator.evaluatedMorphWeights, animator.isLooping);
			}
			else
			{
				animator.evaluatedMorphWeights.clear();
			}

			if (auto* ikComp = TryGetEnabledComponent<AnimationIKComponent>(world, entity))
			{
				if (ikComp->enabled)
				{
					mat4 worldMatrix = mat4(1.0f);
					if (const auto* wt = world.try_get<WorldTransformComponent>(entity))
					{
						worldMatrix = wt->worldMatrix;
					}
					else if (const auto* tr = world.try_get<TransformComponent>(entity))
					{
						worldMatrix = tr->GetLocalMatrix();
					}

					if (ikComp->enableFootGroundIK)
					{
						UpdateFootGroundIK(*scene, entity, *skeleton, animator.localBonePose, animator.finalBoneMatrices, *ikComp, worldMatrix, entityDt);
					}

					ApplyAnimationIK(*skeleton, animator.localBonePose, animator.finalBoneMatrices, *ikComp, worldMatrix);
				}
			}
		}
	}
}

namespace
{
	struct PhysicsAnimatorHooksAutoRegister
	{
		PhysicsAnimatorHooksAutoRegister()
		{
			Engine::PhysicsAnimatorHooks hooks{};
			hooks.UpdateCharacterAnimator = [](entt::registry& world, entt::entity entity, const Engine::CharacterControllerComponent& kcc, bool justJumped)
			{
				Engine::AnimatorComponent* animator = nullptr;
				if (kcc.TargetAnimatorEntity != entt::null && world.valid(kcc.TargetAnimatorEntity))
				{
					animator = Engine::TryGetEnabledComponent<Engine::AnimatorComponent>(world, kcc.TargetAnimatorEntity);
				}
				if (!animator)
				{
					const entt::entity animatorEntity = Engine::FindAnimatorEntityInHierarchy(world, entity);
					if (animatorEntity != entt::null)
						animator = &world.get<Engine::AnimatorComponent>(animatorEntity);
				}
				if (!animator)
					return;

				const Engine::f32 horizontalSpeed = glm::length(Engine::vec2(kcc.Velocity.x, kcc.Velocity.z));
				if (!kcc.SpeedParamName.empty())
					animator->SetFloat(kcc.SpeedParamName, horizontalSpeed);
				if (!kcc.IsGroundedParamName.empty())
					animator->SetBool(kcc.IsGroundedParamName, kcc.IsGrounded);
				if (justJumped && !kcc.JumpParamName.empty())
					animator->SetTrigger(kcc.JumpParamName);

				if (kcc.ScalePlayRateWithSpeed && horizontalSpeed > 0.1f)
				{
					const Engine::f32 baseSpeed = kcc.IsRunning ? kcc.RunSpeed : kcc.WalkSpeed;
					animator->playRate = std::clamp(horizontalSpeed / std::max(baseSpeed, 0.1f), kcc.MinPlayRate, kcc.MaxPlayRate);
				}
				else
				{
					animator->playRate = 1.0f;
				}
			};
			Engine::PhysicsDomainHooks::SetAnimatorHooks(hooks);
		}
	};
	PhysicsAnimatorHooksAutoRegister g_PhysicsAnimatorHooksAutoRegister;
}
