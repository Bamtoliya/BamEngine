#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "Scene.h"
#include "ComponentEnable.h"
#include "ActionTimelineComponent.h"
#include "FlagComponent.h"
#include "SpriteAnimationComponent.h"
#include "AnimatorComponent.h"
#include "AnimationSceneQuery.h"
#include <cstdint>
#include <string>

namespace Engine::GraphGameplay
{
	FUNCTION(GRAPH_CALLABLE("ActionTimeline.Play"), DISPLAY_NAME("NODE_PLAY_ACTION_TIMELINE"),
		CATEGORY("CATEGORY_ANIMATION"))
	inline bool PlayActionTimeline()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		const auto entity = GraphSystem::GetCurrentEntity();
		if (!scene || !scene->IsActive() || scene->IsPaused() || entity == entt::null) return false;

		auto& world = scene->GetRegistry();
		auto* timeline = TryGetEnabledComponent<ActionTimelineComponent>(world, entity);
		if (!timeline || timeline->timelinePath.empty() || timeline->isPlaying) return false;
		const auto* flag = world.try_get<FlagComponent>(entity);
		if (flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead) ||
			HasFlag(flag->effectiveFlags, EEntityFlag::Paused))) return false;

		timeline->Play();
		return true;
	}

	// ── 스프라이트 애니메이션 노드 (Sprite Flipbook) ──
	FUNCTION(GRAPH_CALLABLE("Sprite.PlayAnimation"), DISPLAY_NAME("NODE_SPRITE_PLAY_ANIMATION"),
		CATEGORY("CATEGORY_SPRITE"))
		inline void PlaySpriteAnimation()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto* anim = TryGetEnabledComponent<SpriteAnimationComponent>(scene->GetRegistry(), entity);
		if (anim) anim->Play();
	}
	FUNCTION(GRAPH_CALLABLE("Sprite.PauseAnimation"), DISPLAY_NAME("NODE_SPRITE_PAUSE_ANIMATION"),
		CATEGORY("CATEGORY_SPRITE"))
		inline void PauseSpriteAnimation()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto* anim = TryGetEnabledComponent<SpriteAnimationComponent>(scene->GetRegistry(), entity);
		if (anim) anim->Pause();
	}
	FUNCTION(GRAPH_CALLABLE("Sprite.StopAnimation"), DISPLAY_NAME("NODE_SPRITE_STOP_ANIMATION"),
		CATEGORY("CATEGORY_SPRITE"))
		inline void StopSpriteAnimation()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto* anim = TryGetEnabledComponent<SpriteAnimationComponent>(scene->GetRegistry(), entity);
		if (anim) anim->Stop();
	}
	FUNCTION(GRAPH_CALLABLE("Sprite.SetFrame"), DISPLAY_NAME("NODE_SPRITE_SET_FRAME"), CATEGORY("CATEGORY_SPRITE"),
		GRAPH_PIN_DEFAULT("frameIndex", 0), GRAPH_PIN_NAME("frameIndex", "PIN_FRAME_INDEX"))
		inline void SetSpriteAnimationFrame(int frameIndex)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto* anim = TryGetEnabledComponent<SpriteAnimationComponent>(scene->GetRegistry(), entity);
		if (anim) anim->SetFrame(frameIndex);
	}
	FUNCTION(GRAPH_CALLABLE("Sprite.SetPlayRate"), DISPLAY_NAME("NODE_SPRITE_SET_PLAY_RATE"), CATEGORY("CATEGORY_SPRITE"),
		GRAPH_PIN_DEFAULT("rate", 1.0f), GRAPH_PIN_NAME("rate", "PIN_RATE"))
		inline void SetSpritePlayRate(float rate)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto* anim = TryGetEnabledComponent<SpriteAnimationComponent>(scene->GetRegistry(), entity);
		if (anim) anim->playRate = rate;
	}
	FUNCTION(GRAPH_PURE("Sprite.IsPlaying"), DISPLAY_NAME("NODE_SPRITE_IS_PLAYING"), CATEGORY("CATEGORY_SPRITE"))
		inline bool IsSpriteAnimationPlaying()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return false;
		auto* anim = TryGetEnabledComponent<SpriteAnimationComponent>(scene->GetRegistry(), entity);
		return anim ? anim->isPlaying : false;
	}
	FUNCTION(GRAPH_PURE("Sprite.GetCurrentFrame"), DISPLAY_NAME("NODE_SPRITE_GET_CURRENT_FRAME"),
		CATEGORY("CATEGORY_SPRITE"))
		inline int GetCurrentSpriteFrame()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return 0;
		auto* anim = TryGetEnabledComponent<SpriteAnimationComponent>(scene->GetRegistry(), entity);
		return anim ? anim->currentFrameIndex : 0;
	}

	// ── 3D 애니메이터 노드 (3D Skeletal Animation) ──
	namespace Detail
	{
		// 그래프가 붙은 엔티티부터 자식 계층까지 Animator를 찾는다.
		// 캐릭터 루트(이동·그래프)의 자식으로 모델을 둔 구성에서도 모델 루트의 Animator를 제어할 수 있다.
		inline AnimatorComponent* FindGraphAnimator()
		{
			Scene* scene = GraphSystem::GetCurrentScene();
			const entt::entity entity = GraphSystem::GetCurrentEntity();
			if (!scene || entity == entt::null) return nullptr;
			auto& world = scene->GetRegistry();
			const entt::entity animatorEntity = FindAnimatorEntityInHierarchy(world, entity);
			return animatorEntity != entt::null ? &world.get<AnimatorComponent>(animatorEntity) : nullptr;
		}
	}

	FUNCTION(GRAPH_CALLABLE("Animator.Play"), DISPLAY_NAME("NODE_ANIMATOR_PLAY"), CATEGORY("CATEGORY_ANIMATION"))
		inline void Play3DAnimation()
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->Play();
	}
	FUNCTION(GRAPH_CALLABLE("Animator.Pause"), DISPLAY_NAME("NODE_ANIMATOR_PAUSE"), CATEGORY("CATEGORY_ANIMATION"))
		inline void Pause3DAnimation()
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->Pause();
	}
	FUNCTION(GRAPH_CALLABLE("Animator.Stop"), DISPLAY_NAME("NODE_ANIMATOR_STOP"), CATEGORY("CATEGORY_ANIMATION"))
		inline void Stop3DAnimation()
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->Stop();
	}
	FUNCTION(GRAPH_CALLABLE("Animator.SetPlayRate"), DISPLAY_NAME("NODE_ANIMATOR_SET_PLAY_RATE"),
		CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_DEFAULT("rate", 1.0f), GRAPH_PIN_NAME("rate", "PIN_RATE"))
		inline void Set3DAnimationPlayRate(float rate)
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->playRate = rate;
	}
	FUNCTION(GRAPH_CALLABLE("Animator.SetTime"), DISPLAY_NAME("NODE_ANIMATOR_SET_TIME"), CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_DEFAULT("time", 0.0f), GRAPH_PIN_NAME("time", "PIN_TIME"))
		inline void Set3DAnimationTime(float time)
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->SetTime(time);
	}
	FUNCTION(GRAPH_PURE("Animator.IsPlaying"), DISPLAY_NAME("NODE_ANIMATOR_IS_PLAYING"), CATEGORY("CATEGORY_ANIMATION"))
		inline bool Is3DAnimationPlaying()
	{
		const auto* anim = Detail::FindGraphAnimator();
		return anim ? anim->isPlaying : false;
	}
	FUNCTION(GRAPH_PURE("Animator.GetCurrentTime"), DISPLAY_NAME("NODE_ANIMATOR_GET_CURRENT_TIME"),
		CATEGORY("CATEGORY_ANIMATION"))
		inline float Get3DAnimationCurrentTime()
	{
		const auto* anim = Detail::FindGraphAnimator();
		return anim ? anim->currentTime : 0.0f;
	}

	// ── 3D Animator 파라미터 제어 노드 ──
	FUNCTION(GRAPH_CALLABLE("Animator.SetFloat"), DISPLAY_NAME("NODE_ANIMATOR_SET_FLOAT"), CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("name", "PIN_NAME"), GRAPH_PIN_NAME("value", "PIN_VALUE"))
		inline void SetAnimatorFloat(std::string name, float value)
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->SetFloat(name, value);
	}
	FUNCTION(GRAPH_CALLABLE("Animator.SetInt"), DISPLAY_NAME("NODE_ANIMATOR_SET_INT"), CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_DEFAULT("value", 0), GRAPH_PIN_NAME("name", "PIN_NAME"), GRAPH_PIN_NAME("value", "PIN_VALUE"))
		inline void SetAnimatorInt(std::string name, std::int64_t value)
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->SetInt(name, static_cast<int32>(value));
	}
	FUNCTION(GRAPH_CALLABLE("Animator.SetBool"), DISPLAY_NAME("NODE_ANIMATOR_SET_BOOL"), CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_DEFAULT("value", false), GRAPH_PIN_NAME("name", "PIN_NAME"), GRAPH_PIN_NAME("value", "PIN_VALUE"))
		inline void SetAnimatorBool(std::string name, bool value)
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->SetBool(name, value);
	}
	FUNCTION(GRAPH_CALLABLE("Animator.SetTrigger"), DISPLAY_NAME("NODE_ANIMATOR_SET_TRIGGER"),
		CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_NAME("name", "PIN_NAME"))
		inline void SetAnimatorTrigger(std::string name)
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->SetTrigger(name);
	}
	FUNCTION(GRAPH_PURE("Animator.GetFloat"), DISPLAY_NAME("NODE_ANIMATOR_GET_FLOAT"), CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_NAME("name", "PIN_NAME"))
		inline float GetAnimatorFloat(std::string name)
	{
		const auto* anim = Detail::FindGraphAnimator();
		return anim ? anim->runtimeState.GetFloat(name) : 0.0f;
	}
	FUNCTION(GRAPH_PURE("Animator.GetBool"), DISPLAY_NAME("NODE_ANIMATOR_GET_BOOL"), CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_NAME("name", "PIN_NAME"))
		inline bool GetAnimatorBool(std::string name)
	{
		const auto* anim = Detail::FindGraphAnimator();
		return anim ? anim->runtimeState.GetBool(name) : false;
	}

	// ── 3D Animator 레이어 제어 노드 ──
	FUNCTION(GRAPH_CALLABLE("Animator.SetLayerWeight"), DISPLAY_NAME("NODE_ANIMATOR_SET_LAYER_WEIGHT"),
		CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_DEFAULT("weight", 1.0f), GRAPH_PIN_NAME("layerName", "PIN_LAYER_NAME"),
		GRAPH_PIN_NAME("weight", "PIN_WEIGHT"))
		inline void SetAnimatorLayerWeight(std::string layerName, float weight)
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->SetLayerWeight(layerName, weight);
	}
	FUNCTION(GRAPH_PURE("Animator.GetLayerWeight"), DISPLAY_NAME("NODE_ANIMATOR_GET_LAYER_WEIGHT"),
		CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_NAME("layerName", "PIN_LAYER_NAME"))
		inline float GetAnimatorLayerWeight(std::string layerName)
	{
		const auto* anim = Detail::FindGraphAnimator();
		return anim ? anim->GetLayerWeight(layerName) : 0.0f;
	}
	FUNCTION(GRAPH_CALLABLE("Animator.PlayLayer"), DISPLAY_NAME("NODE_ANIMATOR_PLAY_LAYER"),
		CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_DEFAULT("weight", 1.0f), GRAPH_PIN_NAME("layerName", "PIN_LAYER_NAME"),
		GRAPH_PIN_NAME("weight", "PIN_WEIGHT"))
		inline void PlayAnimatorLayer(std::string layerName, float weight)
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->RestartLayer(layerName, weight);
	}
	FUNCTION(GRAPH_CALLABLE("Animator.StopLayer"), DISPLAY_NAME("NODE_ANIMATOR_STOP_LAYER"),
		CATEGORY("CATEGORY_ANIMATION"),
		GRAPH_PIN_NAME("layerName", "PIN_LAYER_NAME"))
		inline void StopAnimatorLayer(std::string layerName)
	{
		if (auto* anim = Detail::FindGraphAnimator()) anim->StopLayer(layerName);
	}
}
