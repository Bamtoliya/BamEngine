#pragma once

#include "ComponentAnnotations.h"
#include "ResourceHandle.h"
#include "Animation.h"
#include "AnimatorStateMachine.h"
#include "BoneMask.h"
#include "AnimationEvaluator.h"
#include "RootMotion.h"
#include "AnimationIK.h"
#include <functional>

namespace Engine
{
	STRUCT()
		struct ENGINE_API AnimatorLayer
	{
		REFLECT_BODY()

			PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_NAME"))
			std::string name = "UpperBody";

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_ANIMATION"), DISPLAY_NAME("PROP_ANIMATOR_LAYER_WEIGHT"))
			float weight = 0.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_ANIMATION"), DISPLAY_NAME("PROP_ANIMATOR_LAYER_MASK"))
			BoneMask mask;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_ANIMATION"), DISPLAY_NAME("PROP_ANIMATION_CLIP"))
			ResourceHandle<Animation> clip;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PLAYBACK"), DISPLAY_NAME("PROP_PLAY_RATE"))
			float playRate = 1.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PLAYBACK"), DISPLAY_NAME("PROP_IS_LOOPING"))
			bool isLooping = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_PLAYBACK"), DISPLAY_NAME("PROP_IS_PLAYING"))
			bool isPlaying = false;

		PROPERTY(READONLY, NOSERIALIZE, CATEGORY("CATEGORY_RUNTIME_STATE"), DISPLAY_NAME("PROP_CURRENT_TIME"))
			float currentTime = 0.0f;

		// 페이드 상태(런타임 전용). fadeTarget이 0 이상이면 weight가 fadeSpeed(초당)로 그 값을 향해 움직인다.
		float fadeTarget = -1.0f;
		float fadeSpeed = 0.0f;
		bool stopWhenFaded = false;
	};

	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_ANIMATOR"), CATEGORY("CATEGORY_RENDER"))
	struct AnimatorComponent
	{
		REFLECT_BODY()

			PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ANIMATION_CLIP"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
			ResourceHandle<Animation> currentClip;

		// 애니메이터 컨트롤러 파일 경로 (.animator)
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_CONTROLLER_PATH"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
			std::string controllerPath;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_PLAY_RATE"), CATEGORY("CATEGORY_PLAYBACK"))
			f32 playRate = 1.0f;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_IS_LOOPING"), CATEGORY("CATEGORY_PLAYBACK"))
			bool isLooping = true;

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_IS_PLAYING"), CATEGORY("CATEGORY_PLAYBACK"))
			bool isPlaying = true;

		PROPERTY(READONLY, NOSERIALIZE, DISPLAY_NAME("PROP_CURRENT_TIME"), CATEGORY("CATEGORY_RUNTIME_STATE"))
			f32 currentTime = 0.0f;

		PROPERTY(EDITABLE, ALLOW_MISSING, CATEGORY("CATEGORY_ROOT_MOTION"), DISPLAY_NAME("PROP_APPLY_ROOT_MOTION"))
		bool applyRootMotion = false;

		PROPERTY(EDITABLE, ALLOW_MISSING, EDITCONDITION(applyRootMotion), META("BoneName", true),
		    CATEGORY("CATEGORY_ROOT_MOTION"), DISPLAY_NAME("PROP_ROOT_MOTION_BONE"))
		std::string rootMotionBoneName;

		PROPERTY(READONLY, NOSERIALIZE, VISIBLE(false))
		vec3 lastRootMotionDeltaPos = vec3(0.0f);

		PROPERTY(READONLY, NOSERIALIZE, VISIBLE(false))
		quat lastRootMotionDeltaRot = glm::identity<quat>();

		// 셰이더 및 스키닝에 사용할 최종 뼈 변환 행렬 목록
		PROPERTY(READONLY, NOSERIALIZE, VISIBLE(false))
		std::vector<mat4> finalBoneMatrices;

		// 현재 클립의 MorphAnimationTrack에서 평가된 표정/블렌드쉐이프 가중치 (런타임 전용)
		std::unordered_map<std::string, f32> evaluatedMorphWeights;

		std::vector<BoneLocalPose> localBonePose;

		// 외부 구동(액션 타임라인)이 끝난 뒤, 그 마지막 포즈에서 현재 애니메이션으로 섞어 넘어간다 (런타임 전용).
		std::vector<BoneLocalPose> blendFromPose;
		f32 blendFromDuration = 0.0f;
		f32 blendFromElapsed = 0.0f;
		void BeginBlendFromPose(const std::vector<BoneLocalPose>& pose, float duration)
		{
			blendFromPose.clear();
			if (duration <= 0.0f || pose.empty()) return;
			blendFromPose = pose;
			blendFromDuration = duration;
			blendFromElapsed = 0.0f;
		}

		// 외부 구동(액션 타임라인) 소유권과 복원 기준 상태 (런타임 전용, 비직렬화)
		entt::entity timelineOverrideOwner = entt::null;
		uint32 timelineOverrideSerial = 0;
		ResourceHandle<Animation> timelineSavedClip;
		f32 timelineSavedTime = 0.0f;
		bool timelineSavedPlaying = false;

		// 애니메이션 상태 머신 런타임 인스턴스 (비직렬화)
		AnimatorRuntimeState runtimeState;
		std::shared_ptr<AnimatorStateMachine> stateMachineAsset;
		std::string loadedControllerPath;

		using AnimNotifyCallback = std::function<void(entt::entity entity, const AnimNotifyEvent& event)>;
		std::vector<AnimNotifyCallback> notifyCallbacks;
		void RegisterNotifyCallback(AnimNotifyCallback callback)
		{
			notifyCallbacks.push_back(std::move(callback));
		}

		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_ANIMATOR_LAYERS"), CATEGORY("CATEGORY_ANIMATION"))
		std::vector<AnimatorLayer> layers;
		AnimatorLayer* FindLayer(const std::string& name)
		{
			for (auto& layer : layers) { if (layer.name == name) return &layer; }
			return nullptr;
		}
		const AnimatorLayer* FindLayer(const std::string& name) const
		{
			for (const auto& layer : layers) { if (layer.name == name) return &layer; }
			return nullptr;
		}
		void PlayLayer(const std::string& name, ResourceHandle<Animation> clip, float weight = 1.0f, bool isLooping = false)
		{
			auto* layer = FindLayer(name);
			if (!layer)
			{
				layers.push_back(AnimatorLayer{ name, weight, BoneMask{ L"Spine", true }, clip, 1.0f, isLooping, true, 0.0f });
				return;
			}
			layer->clip = clip;
			layer->weight = weight;
			layer->isLooping = isLooping;
			layer->isPlaying = true;
			layer->currentTime = 0.0f;
			layer->fadeTarget = -1.0f;
		}
		// 레이어에 지정된 클립·마스크를 그대로 두고 처음부터 다시 재생한다. 레이어가 없으면 false.
		// fadeInSeconds > 0이면 가중치 0에서 weight까지 그 시간 동안 서서히 올린다.
		bool RestartLayer(const std::string& name, float weight = 1.0f, float fadeInSeconds = 0.0f)
		{
			auto* layer = FindLayer(name);
			if (!layer) return false;
			const float target = std::clamp(weight, 0.0f, 1.0f);
			layer->isPlaying = true;
			layer->currentTime = 0.0f;
			layer->stopWhenFaded = false;
			layer->fadeTarget = -1.0f;
			layer->weight = target;
			if (fadeInSeconds > 0.0f && target > 0.0f)
			{
				layer->weight = 0.0f;
				layer->fadeTarget = target;
				layer->fadeSpeed = target / fadeInSeconds;
			}
			return true;
		}
		// seconds 동안 가중치를 target으로 옮긴다. stopAtEnd면 도착한 뒤 레이어를 멈춘다. seconds가 0 이하이면 즉시 적용한다.
		void FadeLayer(const std::string& name, float target, float seconds, bool stopAtEnd = false)
		{
			auto* layer = FindLayer(name);
			if (!layer) return;
			target = std::clamp(target, 0.0f, 1.0f);
			if (seconds <= 0.0f)
			{
				layer->weight = target;
				layer->fadeTarget = -1.0f;
				if (stopAtEnd) { layer->isPlaying = false; layer->currentTime = 0.0f; }
				return;
			}
			layer->fadeTarget = target;
			layer->fadeSpeed = std::abs(target - layer->weight) / seconds;
			layer->stopWhenFaded = stopAtEnd;
		}
		void StopLayer(const std::string& name)
		{
			if (auto* layer = FindLayer(name)) { layer->isPlaying = false; layer->currentTime = 0.0f; layer->fadeTarget = -1.0f; }
		}
		void SetLayerWeight(const std::string& name, float weight)
		{
			if (auto* layer = FindLayer(name)) { layer->weight = std::clamp(weight, 0.0f, 1.0f); layer->fadeTarget = -1.0f; }
		}
		float GetLayerWeight(const std::string& name) const
		{
			const auto* layer = FindLayer(name);
			return layer ? layer->weight : 0.0f;
		}

		void Play() { isPlaying = true; }
		void Pause() { isPlaying = false; }
		void Stop()
		{
			isPlaying = false;
			currentTime = 0.0f;
			if (runtimeState.HasStateMachine()) runtimeState.Reset();
		}
		void SetTime(float time)
		{
			currentTime = std::max(0.0f, time);
			if (runtimeState.HasStateMachine()) runtimeState.SetStateTime(currentTime);
		}

		// 컨트롤러 파일 로드 및 상태 머신 바인딩
		bool LoadController(const std::string& path)
		{
			auto sm = std::make_shared<AnimatorStateMachine>();
			if (!sm->LoadFromFile(path)) return false;
			stateMachineAsset = sm;
			controllerPath = path;
			loadedControllerPath = path;
			runtimeState.BindStateMachine(stateMachineAsset);
			return true;
		}

		// 컨트롤러 연결을 해제하고 상태 머신 바인딩을 비운다.
		void ClearController()
		{
			controllerPath.clear();
			loadedControllerPath.clear();
			stateMachineAsset.reset();
			runtimeState.BindStateMachine(nullptr);
		}

		void SetFloat(const std::string& name, float value) { runtimeState.SetFloat(name, value); }
		void SetInt(const std::string& name, int32 value) { runtimeState.SetInt(name, value); }
		void SetBool(const std::string& name, bool value) { runtimeState.SetBool(name, value); }
		void SetTrigger(const std::string& name) { runtimeState.SetTrigger(name); }

        ResourceHandle<Skeleton> compactPoseSkeleton; // runtime only
	};
}