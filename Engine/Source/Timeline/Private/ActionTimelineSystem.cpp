#include "ActionTimelineSystem.h"
#include "ComponentEnable.h"
#include "ActionTimelineComponent.h"
#include "AnimatorComponent.h"
#include "SkinnedMeshRendererComponent.h"
#include "StaticMeshRendererComponent.h"
#include "MaterialInterface.h"
#include "ActionTimelineCamera.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"
#include "FlagComponent.h"
#include "HierarchyComponent.h"
#include "ResourceManager.h"
#include "ResourceHandle.h"
#include "AudioManager.h"
#include "AudioClip.h"
#include "Scene.h"
#include "SceneDomainHooks.h"
#include "PlatformPath.h"
#include <cmath>
#include "AnimationSceneQuery.h"
#include "Skeleton.h"
#include "CompositeVFXComponent.h"
#include "CompositeEffect.h"
#include "ParticleEffect.h"
#include "ParticleEffectComponent.h"
#include "ParticleSystem.h"
#include "NameComponent.h"
#include "AnimationEvaluator.h"
#include "AnimationIK.h"
#include "AnimatorPoseUpdate.h"
#include "Animation.h"
#include "Model.h"
#include "ModelInstanceComponent.h"
#include "ModelRendererComponent.h"
#include "Logger.h"
#include "ActionTimelineEvents.h"
#include "ActionTimelinePlayback.h"
#include "SystemManager.h"
#include "RuntimeSystemRegistry.h"
#include "GameplayFeedbackService.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <tuple>
#include <unordered_map>

namespace
{
	// 코어 RuntimeSystemManifest에 직접 결합하지 않고 Effects 슬롯에 자가 등록한다.
	const Engine::ScopedRuntimeSystemRegistrar s_ActionTimelineSystemRegistrar([]()
	{
		Engine::RuntimeSystemRegistration reg;
		reg.Name = "ActionTimelineSystem";
		reg.Owner = "com.bam.timeline";
		reg.Slot = Engine::ERuntimeSystemSlot::Effects;
		reg.Priority = 0;
		reg.TargetMask = static_cast<uint8>(Engine::ERuntimeSystemTarget::All);
		reg.TypeIndex = std::type_index(typeid(Engine::ActionTimelineSystem));
		reg.Factory = [](Engine::SystemManager& manager) -> bool
		{
			return manager.AddSystem<Engine::ActionTimelineSystem>();
		};
		return reg;
	}());

	ActionTimelineSystem::HitboxWindowHandlerFn s_HitboxWindowHandler = nullptr;
	enum class TimelineResourceLoadStage { ScenePreparation, Playback };
	using TimelineClock = std::chrono::steady_clock;

	void LogSlowTimelineWork(TimelineClock::time_point start, std::string_view operation, const std::string& path)
	{
		const double elapsedMs = std::chrono::duration<double, std::milli>(TimelineClock::now() - start).count();
		if (elapsedMs >= 2.0)
			BAM_LOG(Info, "Engine", "ActionTimeline", "{} took {:.2f} ms: {}", operation, elapsedMs, path);
	}

	Handle LoadTimelineResource(const std::string& path, TimelineResourceLoadStage stage)
	{
		const auto start = TimelineClock::now();
		const auto handle = ResourceManager::Get().LoadFile(path);
		LogSlowTimelineWork(start, stage == TimelineResourceLoadStage::ScenePreparation ? "Scene preparation load" : "Playback load", path);
		return handle;
	}

	struct SocketWorldTransform
	{
		vec3 position = vec3(0.0f);
		quat rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
	};

	// 본 소켓 월드 위치 및 회전 계산 헬퍼
	SocketWorldTransform ComputeSocketWorldTransform(const entt::registry& world, entt::entity entity, const std::string& boneName, const vec3& offsetPos, const vec3& offsetRot)
	{
		SocketWorldTransform result;
		const auto* worldTrans = world.try_get<WorldTransformComponent>(entity);
		mat4 entityWorldMat = worldTrans ? worldTrans->worldMatrix : mat4(1.0f);
		(void)TransformSystem::TryGetWorldMatrix(world, entity, entityWorldMat);

		const mat4 rotMat = glm::mat4_cast(glm::quat(glm::radians(offsetRot)));
		const mat4 offsetMat = glm::translate(mat4(1.0f), offsetPos) * rotMat;

		if (boneName.empty())
		{
			const mat4 finalMat = entityWorldMat * offsetMat;
			result.position = vec3(finalMat[3]);
			result.rotation = glm::quat_cast(finalMat);
			return result;
		}

		// 본 행렬은 Animator 엔티티(모델 루트) 공간이다. 대상 엔티티의 자식에 모델을 둔 구성도 있으므로 자식 계층까지 찾는다.
		const entt::entity animatorEntity = FindAnimatorEntityInHierarchy(world, entity);
		const auto* animator = animatorEntity != entt::null ? TryGetEnabledComponent<AnimatorComponent>(world, animatorEntity) : nullptr;
		const auto skeletonEntity = animator ? animatorEntity : entity;
		const auto* skeleton = FindEnabledSkeletonInHierarchy(world, skeletonEntity);
		if (!skeleton)
		{
			const mat4 finalMat = entityWorldMat * offsetMat;
			result.position = vec3(finalMat[3]);
			result.rotation = glm::quat_cast(finalMat);
			return result;
		}

		const std::wstring boneNameW = Engine::Unicode::Utf8ToWide(boneName);
		const auto& boneMap = skeleton->GetBoneMap();
		const auto& bones = skeleton->GetBones();
		std::vector<mat4> bindPalette;
		if (!animator || animator->finalBoneMatrices.empty())
			AnimationEvaluator::EvaluateBindPoseSkinningMatrices(*skeleton, bindPalette);
		const auto& palette = bindPalette.empty() && animator ? animator->finalBoneMatrices : bindPalette;
		auto it = boneMap.find(boneNameW);
		if (it != boneMap.end() && std::count_if(bones.begin(), bones.end(), [&](const auto& b) { return b.Name == boneNameW; }) == 1)
		{
			uint32 boneIdx = it->second;
			if (boneIdx < palette.size() && boneIdx < bones.size())
			{
				mat4 invOffset = glm::inverse(bones[boneIdx].OffsetMatrix);
				mat4 combined = palette[boneIdx] * invOffset;
				// 스킨드 렌더링과 같이 Animator 엔티티의 월드 행렬을 곱한다. 같은 엔티티 구성이면 entityWorldMat과 같다.
				const auto* animatorWorld = world.try_get<WorldTransformComponent>(skeletonEntity);
				mat4 animatorWorldMat = animatorWorld ? animatorWorld->worldMatrix : entityWorldMat;
				(void)TransformSystem::TryGetWorldMatrix(world, skeletonEntity, animatorWorldMat);
				mat4 placementMatrix(1.f);
				if (const auto* compact = TryGetEnabledComponent<ModelRendererComponent>(world, skeletonEntity))
					if (const auto* model = compact->modelHandle.Get())
					{
						TransformComponent placement;
						if (placement.SetEulerRotation(model->GetPlacementEulerDegrees()))
							placementMatrix = mat4(placement.GetLocalMatrixDouble());
					}
				mat4 finalMat = animatorWorldMat * placementMatrix * combined * offsetMat;
				result.position = vec3(finalMat[3]);
				result.rotation = glm::quat_cast(finalMat);
				return result;
			}
		}

		const mat4 finalMat = entityWorldMat * offsetMat;
		result.position = vec3(finalMat[3]);
		result.rotation = glm::quat_cast(finalMat);
		return result;
	}

	// 본 소켓 월드 좌표 계산 헬퍼 (기존 호환 유지)
    // Pure transform update, shared by gameplay and the editor. Preview never destroys entities.
    void ApplySocketAttachmentTransform(entt::registry& world, entt::entity entity,
        const SocketAttachmentComponent& attach, TransformComponent& trans)
    {
        // A root attachment is valid; prohibit attaching to itself/its own descendants.
        auto ancestor = attach.targetEntity;
        for (size_t depth = 0; ancestor != entt::null; ++depth)
        {
            if (!world.valid(ancestor) || ancestor == entity || depth >= 256) return;
            const auto* hierarchy = world.try_get<HierarchyComponent>(ancestor);
            ancestor = hierarchy ? hierarchy->parent : entt::null;
        }
        mat4 parentWorld(1.f), desired(1.f);
        if (const auto* hierarchy = world.try_get<HierarchyComponent>(entity);
            hierarchy && hierarchy->parent != entt::null &&
            !TransformSystem::TryGetWorldMatrix(world, hierarchy->parent, parentWorld)) return;
        if (!attach.modelNodeKey.empty())
        {
            const auto* compact = TryGetEnabledComponent<ModelRendererComponent>(world, attach.targetEntity);
            const auto* animator = TryGetEnabledComponent<AnimatorComponent>(world, attach.targetEntity);
            mat4 node(1.f), targetWorld(1.f);
            if (!compact || !compact->TryGetModelNodeTransform(Engine::Unicode::Utf8ToWide(attach.modelNodeKey), animator, node) ||
                !TransformSystem::TryGetWorldMatrix(world, attach.targetEntity, targetWorld)) return;
            desired = targetWorld * node * glm::translate(mat4(1.f), attach.offsetPosition) *
                glm::mat4_cast(glm::quat(glm::radians(attach.offsetRotation))) * glm::scale(mat4(1.f), attach.scale);
        }
        else
        {
            const auto xform = ComputeSocketWorldTransform(world, attach.targetEntity, attach.boneName, attach.offsetPosition, attach.offsetRotation);
            desired = glm::translate(mat4(1.f), xform.position) * glm::mat4_cast(glm::normalize(xform.rotation)) *
                glm::scale(mat4(1.f), attach.scale);
        }
        glm::dmat4 local(1.0);
        auto candidate = trans;
        if (TransformSystem::TryGetLocalMatrix(parentWorld, trans.absolute, desired, local) &&
            TransformSystem::TryAssignLocalMatrix(candidate, local)) trans = std::move(candidate);
    }

	vec3 ComputeSocketWorldPos(const entt::registry& world, entt::entity entity, const std::string& boneName, const vec3& offset)
	{
		return ComputeSocketWorldTransform(world, entity, boneName, offset, vec3(0.0f)).position;
	}

	ResourceHandle<Animation> FindClipByName(const Model* model, const std::wstring& name)
	{
		if (!model) return {};
		for (const auto& clip : model->GetAnimations())
		{
			if (clip.IsValid() && clip->GetName() == name) return clip;
		}
		return {};
	}

	ResourceHandle<Animation> FindTargetModelClip(const entt::registry& world, entt::entity animatorEntity, const std::wstring& clipName)
	{
		if (animatorEntity != entt::null)
			if (const auto* compact = TryGetEnabledComponent<ModelRendererComponent>(world, animatorEntity))
				return FindClipByName(compact->modelHandle.Get(), clipName);
		const auto* instance = animatorEntity != entt::null ? world.try_get<ModelInstanceComponent>(animatorEntity) : nullptr;
		return instance ? FindClipByName(instance->modelHandle.Get(), clipName) : ResourceHandle<Animation>{};
	}

	// 타임라인을 작성한 클립을 찾는다. Animator 엔티티(모델 루트)의 연결 모델을 먼저 보고, 없으면 타임라인에 저장된 작성 모델에서 찾는다.
	// 클립은 스켈레톤 기준이므로 같은 스켈레톤을 쓰는 다른 모델에도 적용할 수 있다.
	ResourceHandle<Animation> ResolveTimelineClip(const entt::registry& world, entt::entity animatorEntity, const ActionTimelineAsset& asset)
	{
		if (asset.GetClipName().empty()) return {};
		const std::wstring clipName = Engine::Unicode::Utf8ToWide(asset.GetClipName());

		auto clip = FindTargetModelClip(world, animatorEntity, clipName);
		if (!clip.IsValid() && !asset.GetModelPath().empty())
		{
			const ResourceHandle<Model> authoringModel(LoadTimelineResource(asset.GetModelPath(), TimelineResourceLoadStage::Playback));
			const auto authoringSkeletonHandle = authoringModel.IsValid() ? authoringModel->GetSkeleton() : ResourceHandle<Skeleton>();
			const auto* targetSkeleton = animatorEntity != entt::null ? FindEnabledSkeletonInHierarchy(world, animatorEntity) : nullptr;
			const auto* authoringSkeleton = authoringSkeletonHandle.Get();
			if (targetSkeleton && authoringSkeleton &&
				targetSkeleton->GetSkinBindingSignature() != authoringSkeleton->GetSkinBindingSignature())
			{
				BAM_LOG(Warn, "Engine", "ActionTimeline",
					"Timeline '{}' resolves clip '{}' from an authoring model with a different skeleton binding signature.",
					Engine::Unicode::WideToUtf8(asset.GetPath()), asset.GetClipName());
			}
			clip = FindClipByName(authoringModel.Get(), clipName);
		}
		if (!clip.IsValid())
			BAM_LOG(Warn, "Engine", "ActionTimeline", "Timeline clip '{}' was not found (model: '{}'). The animator keeps its current clip.", asset.GetClipName(), asset.GetModelPath());
		return clip;
	}

	// 노티파이 소켓 본이 엔티티 스켈레톤에 없으면 엔티티 원점에서 발동한다. 타임라인을 불러올 때 한 번 알린다.
	void WarnMissingSocketBones(const entt::registry& world, entt::entity entity, const ActionTimelineAsset& asset)
	{
		// 소켓 계산과 같은 스켈레톤(Animator 엔티티 계층)으로 판정한다. Animator가 없으면 모든 소켓이 원점으로 대체된다.
		const entt::entity animatorEntity = FindAnimatorEntityInHierarchy(world, entity);
		const auto* skeleton = animatorEntity != entt::null ? FindEnabledSkeletonInHierarchy(world, animatorEntity) : nullptr;
		for (const auto& track : asset.GetNotifyTracks())
		{
			for (const auto& notify : track.Notifies)
			{
				if (notify.SocketBoneName.empty()) continue;
				if (skeleton && skeleton->GetBoneMap().contains(Engine::Unicode::Utf8ToWide(notify.SocketBoneName))) continue;
				BAM_LOG(Warn, "Engine", "ActionTimeline", "Socket bone '{}' of notify '{}' was not found on the entity skeleton. The entity origin is used instead.", notify.SocketBoneName, notify.Name);
			}
		}
	}

	// 작성 클립의 길이(초). 클립이 없으면 0이다.
	float GetClipLengthSeconds(const Animation* clip)
	{
		if (!clip || clip->GetDuration() <= 0.0) return 0.0f;
		const double ticksPerSecond = clip->GetTicksPerSecond() > 0.0 ? clip->GetTicksPerSecond() : 25.0;
		return static_cast<float>(clip->GetDuration() / ticksPerSecond);
	}

	// 엔티티와 직계 자식의 히트박스를 함께 켜거나 끈다.
	void SetTimelineHitboxesActive(entt::registry& world, entt::entity entity, bool active)
	{
		if (s_HitboxWindowHandler)
			s_HitboxWindowHandler(world, entity, active, true);
	}

	// 추적하던 재생 세션을 끝낸다. 세션이 연 히트박스 창은 사유와 관계없이 닫고, 종료 이벤트는 씬 갱신 뒤에 보낸다.
	void EndTrackedSession(Scene& scene, entt::registry& world, entt::entity entity, ActionTimelineComponent& timeline,
		EActionTimelineEndReason reason, std::vector<ActionTimelineEndEvent>& pendingEndEvents)
	{
		if (timeline.hitboxWindowOpen)
		{
			SetTimelineHitboxesActive(world, entity, false);
			timeline.hitboxWindowOpen = false;
		}
		timeline.interruptPending = false;
		if (!timeline.trackedSessionActive) return;
		timeline.trackedSessionActive = false;
		static constexpr const char* reasonNames[] = { "Completed", "Stopped", "Interrupted" };
		BAM_LOG(Info, "Engine", "ActionTimeline", "Session {} ended: {} at {:.3f}s (elapsed {:.3f}s): {}", timeline.trackedSessionSerial,
			reasonNames[static_cast<int>(reason)], timeline.currentTime, timeline.playElapsed, timeline.timelinePath);
		pendingEndEvents.push_back({ &scene, entity, reason, timeline.trackedSessionSerial });
	}

	void WarnOutOfRangeNotifies(const ActionTimelineAsset& asset)
	{
		// 마지막 트랙 끝에서 끝나는 타임라인은 길이가 항목을 따라가므로 범위를 벗어난 노티파이가 없다.
		if (asset.GetEndPolicy() == ETimelineEndPolicy::LastTrackEnd) return;
		const float duration = std::max(ActionTimelineAsset::MinPlaybackDuration, asset.GetDuration());
		for (const auto& track : asset.GetNotifyTracks())
		{
			for (const auto& notify : track.Notifies)
			{
				if (!std::isfinite(notify.TriggerTime) || notify.TriggerTime < 0.0f || notify.TriggerTime > duration ||
					!std::isfinite(notify.Duration) || notify.Duration < 0.0f ||
					(notify.Duration > 0.0f && notify.TriggerTime + notify.Duration > duration))
				{
					BAM_LOG(Warn, "Engine", "ActionTimeline",
						"Notify '{}' is outside timeline duration ({:.3f}s).", notify.Name, duration);
				}
			}
		}
	}

	struct ActionTimelineDestroyHookTag {};

	// 소유 타임라인이 유지 중이던 지속형 VFX를 즉시 해제한다.
	// detachSockets가 true이면(컴포넌트 제거·비활성화 등) 소유 엔티티에 붙어 있던 SocketAttachmentComponent도 함께 정리한다.
	void ReleaseHeldVFXForOwner(entt::registry& world, entt::entity ownerEntity, bool detachSockets = false)
	{
		std::vector<entt::entity> released;
		auto holdView = world.view<ActionVFXHoldComponent>();
		for (auto vfxEntity : holdView)
		{
			if (holdView.get<ActionVFXHoldComponent>(vfxEntity).ownerEntity == ownerEntity)
				released.push_back(vfxEntity);
		}
		for (auto vfxEntity : released)
		{
			if (!world.valid(vfxEntity)) continue;
			if (auto* vfx = world.try_get<CompositeVFXComponent>(vfxEntity)) vfx->Release();
			if (world.all_of<ActionVFXHoldComponent>(vfxEntity)) world.remove<ActionVFXHoldComponent>(vfxEntity);
			if (detachSockets)
			{
				if (const auto* attach = world.try_get<SocketAttachmentComponent>(vfxEntity); attach && attach->targetEntity == ownerEntity)
					world.remove<SocketAttachmentComponent>(vfxEntity);
			}
		}
	}

	// 넘겨받은 Animator를 보관한 상태로 되돌리고, 타임라인의 마지막 포즈에서 원래 애니메이션으로 섞어 넘어간다.
	// 이미 다른 소유자에게 넘어갔거나 Animator가 파괴된 경우에는 건드리지 않는다.
	void EndAnimatorOverride(entt::registry& world, entt::entity ownerEntity, ActionTimelineComponent& timeline, float blendOutTime)
	{
		const entt::entity animatorEntity = timeline.animatorOverrideEntity;
		if (animatorEntity == entt::null) return;
		timeline.animatorOverrideEntity = entt::null;

		auto* animator = world.valid(animatorEntity) ? world.try_get<AnimatorComponent>(animatorEntity) : nullptr;
		if (!animator || animator->timelineOverrideOwner != ownerEntity ||
			animator->timelineOverrideSerial != timeline.animatorOverrideSerial) return;

		animator->timelineOverrideOwner = entt::null;
		animator->timelineOverrideSerial = 0;
		if (animator->timelineSavedPlaying)
			animator->BeginBlendFromPose(animator->localBonePose, blendOutTime);
		animator->currentClip = animator->timelineSavedClip;
		animator->currentTime = animator->timelineSavedTime;
		animator->isPlaying = animator->timelineSavedPlaying;
		animator->timelineSavedClip = {};
		animator->timelineSavedTime = 0.0f;
		animator->timelineSavedPlaying = false;
	}

	void CollectHierarchyEntities(const entt::registry& world, entt::entity root, std::vector<entt::entity>& outEntities)
	{
		if (root == entt::null || !world.valid(root)) return;
		if (std::find(outEntities.begin(), outEntities.end(), root) != outEntities.end()) return;
		outEntities.push_back(root);
		if (const auto* hierarchy = world.try_get<HierarchyComponent>(root))
		{
			for (entt::entity child : hierarchy->children)
				CollectHierarchyEntities(world, child, outEntities);
		}
	}

	void MarkCurveTargetOverrideActive(ActionTimelineComponent& timeline)
	{
		timeline.curveTargetOverrideActive = true;
		timeline.curveTargetOverrideSerial = timeline.playSerial;
	}

	void EndCurveTargetOverrides(entt::registry& world, ActionTimelineComponent& timeline)
	{
		if (!timeline.curveTargetOverrideActive) return;

		for (const auto& saved : timeline.savedLayerWeights)
		{
			if (saved.animatorEntity == entt::null || !world.valid(saved.animatorEntity)) continue;
			if (auto* animator = world.try_get<AnimatorComponent>(saved.animatorEntity))
			{
				if (auto* layer = animator->FindLayer(saved.layerName))
				{
					layer->weight = saved.savedWeight;
					layer->fadeTarget = saved.savedFadeTarget;
					layer->fadeSpeed = saved.savedFadeSpeed;
					layer->stopWhenFaded = saved.savedStopWhenFaded;
				}
			}
		}

		for (const auto& saved : timeline.savedMorphStates)
		{
			if (saved.entity == entt::null || !world.valid(saved.entity)) continue;
			if (saved.isAnimatorEvaluated)
			{
				if (auto* animator = world.try_get<AnimatorComponent>(saved.entity))
					animator->evaluatedMorphWeights = saved.savedMorphWeights;
			}
			else if (auto* skinned = world.try_get<SkinnedMeshRendererComponent>(saved.entity))
			{
				skinned->morphWeights = saved.savedMorphWeights;
				skinned->morphRuntime.Reset();
			}
		}

		for (const auto& saved : timeline.savedMaterialStates)
		{
			if (saved.hasStaticCustomData && saved.entity != entt::null && world.valid(saved.entity))
			{
				if (auto* staticMesh = world.try_get<StaticMeshRendererComponent>(saved.entity))
					staticMesh->customData = saved.savedStaticCustomData;
			}
			if (saved.hasSkinnedTempEffect && saved.entity != entt::null && world.valid(saved.entity))
			{
				if (auto* skinned = world.try_get<SkinnedMeshRendererComponent>(saved.entity))
				{
					skinned->temporaryEffect.parameterOverride.roughness = saved.savedRoughness;
					skinned->temporaryEffect.parameterOverride.metallic = saved.savedMetallic;
					skinned->temporaryEffect.parameterOverride.cavity = saved.savedCavity;
					skinned->temporaryEffect.parameterOverride.ao = saved.savedAO;
					skinned->temporaryEffect.remainingTime = saved.savedTempRemainingTime;
					skinned->temporaryEffect.isActive = saved.savedTempActive;
				}
			}
			if (!saved.paramName.empty())
			{
				if (auto* mat = saved.materialHandle.Get())
				{
					if (saved.hadParam) mat->SetFloat(saved.paramName, saved.savedParamValue);
					else (void)mat->RemoveParameter(saved.paramName);
				}
			}
		}

		timeline.savedLayerWeights.clear();
		timeline.savedMorphStates.clear();
		timeline.savedMaterialStates.clear();
		timeline.curveTargetOverrideActive = false;
		timeline.curveTargetOverrideSerial = 0;
	}

	void ApplyAnimatorLayerWeightCurves(ActionTimelineComponent& timeline, entt::entity animatorEntity,
		AnimatorComponent& animator, const std::vector<TimelineFloatCurveTrack>& curveTracks)
	{
		for (const auto& track : curveTracks)
		{
			if (track.IsMuted || track.Target != ETimelineCurveTarget::AnimatorLayerWeight ||
				track.TargetName.empty() || track.Curve.IsEmpty())
				continue;
			auto* layer = animator.FindLayer(track.TargetName);
			if (!layer) continue;

			const bool alreadySaved = std::any_of(timeline.savedLayerWeights.begin(), timeline.savedLayerWeights.end(),
				[&](const TimelineLayerWeightSavedState& s) { return s.animatorEntity == animatorEntity && s.layerName == track.TargetName; });
			if (!alreadySaved)
			{
				timeline.savedLayerWeights.push_back({ animatorEntity, track.TargetName, layer->weight, layer->fadeTarget, layer->fadeSpeed, layer->stopWhenFaded });
				MarkCurveTargetOverrideActive(timeline);
			}
			const float evaluated = track.Curve.Evaluate(timeline.currentTime, layer->weight);
			if (std::isfinite(evaluated))
			{
				layer->weight = std::clamp(evaluated, 0.0f, 1.0f);
				layer->fadeTarget = -1.0f;
				layer->fadeSpeed = 0.0f;
				layer->stopWhenFaded = false;
			}
		}
	}

	void ApplyMorphAndMaterialCurveTracks(entt::registry& world, entt::entity ownerEntity, entt::entity animatorEntity,
		AnimatorComponent* animator, ActionTimelineComponent& timeline, const std::vector<TimelineFloatCurveTrack>& curveTracks, float duration)
	{
		bool hasMorphOrMatTrack = false;
		for (const auto& track : curveTracks)
		{
			if (!track.IsMuted && !track.TargetName.empty() && !track.Curve.IsEmpty() &&
				(track.Target == ETimelineCurveTarget::MorphTargetWeight || track.Target == ETimelineCurveTarget::MaterialScalar))
			{
				hasMorphOrMatTrack = true;
				break;
			}
		}
		if (!hasMorphOrMatTrack) return;

		std::vector<entt::entity> hierarchyEntities;
		CollectHierarchyEntities(world, ownerEntity, hierarchyEntities);
		if (animatorEntity != entt::null) CollectHierarchyEntities(world, animatorEntity, hierarchyEntities);

		const auto saveMaterialParamOnce = [&](const ResourceHandle<MaterialInterface>& matHandle, const std::string& param)
		{
			auto* mat = matHandle.Get();
			if (!mat || param.empty()) return;
			const bool exists = std::any_of(timeline.savedMaterialStates.begin(), timeline.savedMaterialStates.end(),
				[&](const TimelineMaterialSavedState& s) { return s.materialHandle == matHandle && s.paramName == param; });
			if (!exists)
			{
				TimelineMaterialSavedState saved{};
				saved.materialHandle = matHandle;
				saved.paramName = param;
				saved.hadParam = mat->HasParameter(param);
				saved.savedParamValue = saved.hadParam ? mat->GetParameter<f32>(param, 0.0f) : 0.0f;
				timeline.savedMaterialStates.push_back(std::move(saved));
				MarkCurveTargetOverrideActive(timeline);
			}
		};

		for (const auto& track : curveTracks)
		{
			if (track.IsMuted || track.TargetName.empty() || track.Curve.IsEmpty()) continue;
			const float rawVal = track.Curve.Evaluate(timeline.currentTime, 0.0f);
			if (!std::isfinite(rawVal)) continue;

			if (track.Target == ETimelineCurveTarget::MorphTargetWeight)
			{
				const float weight = std::clamp(rawVal, 0.0f, 1.0f);
				if (animator && animatorEntity != entt::null)
				{
					const bool savedAnim = std::any_of(timeline.savedMorphStates.begin(), timeline.savedMorphStates.end(),
						[&](const TimelineMorphSavedState& s) { return s.entity == animatorEntity && s.isAnimatorEvaluated; });
					if (!savedAnim)
					{
						timeline.savedMorphStates.push_back({ animatorEntity, animator->evaluatedMorphWeights, true });
						MarkCurveTargetOverrideActive(timeline);
					}
					animator->evaluatedMorphWeights[track.TargetName] = weight;
				}
				for (entt::entity targetE : hierarchyEntities)
				{
					auto* skinned = TryGetEnabledComponent<SkinnedMeshRendererComponent>(world, targetE);
					if (!skinned) continue;
					const bool savedSkinned = std::any_of(timeline.savedMorphStates.begin(), timeline.savedMorphStates.end(),
						[&](const TimelineMorphSavedState& s) { return s.entity == targetE && !s.isAnimatorEvaluated; });
					if (!savedSkinned)
					{
						timeline.savedMorphStates.push_back({ targetE, skinned->morphWeights, false });
						MarkCurveTargetOverrideActive(timeline);
					}
					skinned->SetMorphWeight(track.TargetName, weight);
				}
			}
			else if (track.Target == ETimelineCurveTarget::MaterialScalar)
			{
				const auto& param = track.TargetName;
				int customDataChannel = -1;
				if (param == "CustomData.x" || param == "0") customDataChannel = 0;
				else if (param == "CustomData.y" || param == "1") customDataChannel = 1;
				else if (param == "CustomData.z" || param == "2") customDataChannel = 2;
				else if (param == "CustomData.w" || param == "3") customDataChannel = 3;

				const bool isRoughness = (param == "Roughness" || param == "roughness");
				const bool isMetallic = (param == "Metallic" || param == "metallic");
				const bool isCavity = (param == "Cavity" || param == "cavity");
				const bool isAO = (param == "AO" || param == "ao");

				for (entt::entity targetE : hierarchyEntities)
				{
					if (auto* staticMesh = TryGetEnabledComponent<StaticMeshRendererComponent>(world, targetE))
					{
						if (customDataChannel >= 0)
						{
							const bool savedStatic = std::any_of(timeline.savedMaterialStates.begin(), timeline.savedMaterialStates.end(),
								[&](const TimelineMaterialSavedState& s) { return s.entity == targetE && s.hasStaticCustomData; });
							if (!savedStatic)
							{
								TimelineMaterialSavedState saved{};
								saved.entity = targetE;
								saved.savedStaticCustomData = staticMesh->customData;
								saved.hasStaticCustomData = true;
								timeline.savedMaterialStates.push_back(std::move(saved));
								MarkCurveTargetOverrideActive(timeline);
							}
							staticMesh->customData[customDataChannel] = rawVal;
						}
						else if (auto* mat = staticMesh->materialHandle.Get())
						{
							saveMaterialParamOnce(staticMesh->materialHandle, param);
							mat->SetFloat(param, rawVal);
						}
					}
					if (auto* skinned = TryGetEnabledComponent<SkinnedMeshRendererComponent>(world, targetE))
					{
						if (isRoughness || isMetallic || isCavity || isAO)
						{
							const bool savedTemp = std::any_of(timeline.savedMaterialStates.begin(), timeline.savedMaterialStates.end(),
								[&](const TimelineMaterialSavedState& s) { return s.entity == targetE && s.hasSkinnedTempEffect; });
							if (!savedTemp)
							{
								TimelineMaterialSavedState saved{};
								saved.entity = targetE;
								saved.savedRoughness = skinned->temporaryEffect.parameterOverride.roughness;
								saved.savedMetallic = skinned->temporaryEffect.parameterOverride.metallic;
								saved.savedCavity = skinned->temporaryEffect.parameterOverride.cavity;
								saved.savedAO = skinned->temporaryEffect.parameterOverride.ao;
								saved.savedTempRemainingTime = skinned->temporaryEffect.remainingTime;
								saved.savedTempActive = skinned->temporaryEffect.isActive;
								saved.hasSkinnedTempEffect = true;
								timeline.savedMaterialStates.push_back(std::move(saved));
								MarkCurveTargetOverrideActive(timeline);
							}
							skinned->temporaryEffect.isActive = true;
							skinned->temporaryEffect.remainingTime = std::max(skinned->temporaryEffect.remainingTime, duration + 1.0f);
							const float clamped01 = std::clamp(rawVal, 0.0f, 1.0f);
							if (isRoughness) skinned->temporaryEffect.parameterOverride.roughness = clamped01;
							else if (isMetallic) skinned->temporaryEffect.parameterOverride.metallic = clamped01;
							else if (isCavity) skinned->temporaryEffect.parameterOverride.cavity = clamped01;
							else if (isAO) skinned->temporaryEffect.parameterOverride.ao = clamped01;
						}
						else if (auto* mat = skinned->materialHandle.Get())
						{
							saveMaterialParamOnce(skinned->materialHandle, param);
							mat->SetFloat(param, rawVal);
						}
					}
				}
			}
		}
	}

	void OnActionTimelineComponentDestroy(entt::registry& world, entt::entity entity);

	void OnActionTimelineComponentDestroy(entt::registry& world, entt::entity entity)
	{
		auto& timeline = world.get<ActionTimelineComponent>(entity);
		const auto* asset = timeline.timelineAsset.Get();
		const float blendOutTime = asset ? asset->GetBlendOutTime() : ActionTimelineAsset::DefaultBlendOutTime;
		EndAnimatorOverride(world, entity, timeline, blendOutTime);
		Engine::TimelineCamera::EndCameraOverride(world, timeline);
		EndCurveTargetOverrides(world, timeline);
		ReleaseHeldVFXForOwner(world, entity, true);
		if (timeline.hitboxWindowOpen) SetTimelineHitboxesActive(world, entity, false);
		else if (s_HitboxWindowHandler) s_HitboxWindowHandler(world, entity, false, false);
	}

	void EnsureDestroyHook(entt::registry& world)
	{
		if (world.ctx().contains<ActionTimelineDestroyHookTag>()) return;
		world.ctx().emplace<ActionTimelineDestroyHookTag>();
		world.on_destroy<ActionTimelineComponent>().connect<&OnActionTimelineComponentDestroy>();
	}

	// 타임라인이 Animator를 넘겨받는다. 처음 넘겨받을 때만 원래 상태를 Animator에 저장하고,
	// 다른 타임라인에서 인계받는 경우에는 기존 원래 상태를 덮어쓰지 않고 소유권만 넘긴다.
	void BeginAnimatorOverride(entt::registry& world, entt::entity ownerEntity, ActionTimelineComponent& timeline,
		entt::entity animatorEntity, AnimatorComponent& animator)
	{
		EnsureDestroyHook(world);

		if (animator.timelineOverrideOwner != entt::null && animator.timelineOverrideOwner != ownerEntity)
		{
			if (world.valid(animator.timelineOverrideOwner))
			{
				if (auto* prevTimeline = world.try_get<ActionTimelineComponent>(animator.timelineOverrideOwner))
				{
					if (prevTimeline->animatorOverrideEntity == animatorEntity)
					{
						prevTimeline->animatorOverrideEntity = entt::null;
						prevTimeline->interruptPending = true;
						prevTimeline->isPlaying = false;
						prevTimeline->notifyStartPending = true;
						++prevTimeline->playSerial;
						ReleaseHeldVFXForOwner(world, animator.timelineOverrideOwner);
					}
				}
			}
		}
		else if (animator.timelineOverrideOwner == entt::null)
		{
			animator.timelineSavedClip = animator.currentClip;
			animator.timelineSavedTime = animator.currentTime;
			animator.timelineSavedPlaying = animator.isPlaying;
		}

		animator.timelineOverrideOwner = ownerEntity;
		animator.timelineOverrideSerial = timeline.playSerial;
		timeline.animatorOverrideEntity = animatorEntity;
		timeline.animatorOverrideSerial = timeline.playSerial;
	}

	ResourceHandle<CompositeEffect> GetOrCreateNotifyParticleEffect(const AnimNotifyData& notify)
	{
		if (!ResourceManager::IsCreated() || notify.BurstCount == 0) return {};

		const auto quantize = [](float value, float scale) -> long long
		{
			return std::isfinite(value) ? std::llround(static_cast<double>(value) * static_cast<double>(scale)) : 0LL;
		};
		const uint32 clampedBurst = std::max<uint32>(notify.BurstCount, 1u);
		const float clampedSize = std::max(0.01f, notify.ParticleSize);
		const float clampedSpeed = std::max(0.0f, notify.ParticleSpeed);
		const float clampedLifetime = std::max(0.05f, notify.ParticleLifetime);

		const std::wstring keySuffix = std::to_wstring(clampedBurst) + L"_" +
			std::to_wstring(quantize(clampedSize, 1000.0f)) + L"_" +
			std::to_wstring(quantize(clampedSpeed, 1000.0f)) + L"_" +
			std::to_wstring(quantize(clampedLifetime, 1000.0f)) + L"_" +
			std::to_wstring(quantize(notify.ParticleColor.r, 255.0f)) + L"_" +
			std::to_wstring(quantize(notify.ParticleColor.g, 255.0f)) + L"_" +
			std::to_wstring(quantize(notify.ParticleColor.b, 255.0f)) + L"_" +
			std::to_wstring(quantize(notify.ParticleColor.a, 255.0f));

		const std::wstring particleKey = L"__ActionTimelineParticleEffect_" + keySuffix;
		const std::wstring compositeKey = L"__ActionTimelineParticleComposite_" + keySuffix;

		auto& rm = ResourceManager::Get();
		if (auto existing = rm.GetResourceHandle<CompositeEffect>(compositeKey); existing.IsValid())
		{
			return existing;
		}

		auto particleHandle = rm.GetResourceHandle<ParticleEffect>(particleKey);
		if (!particleHandle.IsValid())
		{
			ParticleEmitterData emitter;
			emitter.name = "NotifyBurst";
			emitter.triggerMode = EParticleEmitterTrigger::Continuous;
			emitter.maxParticles = clampedBurst;
			emitter.emissionRate = 0.0f;
			emitter.burstCount = clampedBurst;
			emitter.burstInterval = 0.001f;
			emitter.lifetimeMax = clampedLifetime;
			emitter.lifetimeMin = std::max(0.05f, clampedLifetime * 0.8f);
			emitter.speedMax = clampedSpeed;
			emitter.speedMin = std::max(0.0f, clampedSpeed * 0.7f);
			emitter.spreadAngleDegrees = 180.0f;
			emitter.sizeStart = vec2(clampedSize);
			emitter.sizeEnd = vec2(std::max(0.005f, clampedSize * 0.25f));
			emitter.colorStart = notify.ParticleColor;
			emitter.colorEnd = vec4(notify.ParticleColor.r, notify.ParticleColor.g, notify.ParticleColor.b, 0.0f);

			ParticleEffectCreateDesc particleDesc;
			particleDesc.emitters.push_back(emitter);
			particleHandle = rm.AddResource(particleKey, ParticleEffect::Create(&particleDesc));
		}
		if (!particleHandle.IsValid()) return {};

		CompositeEffectCreateDesc effectDesc;
		effectDesc.totalDuration = 0.06f;
		auto effectHandle = rm.AddResource(compositeKey, CompositeEffect::Create(&effectDesc));
		if (!effectHandle.IsValid()) return {};

		VFXParticleTrack track;
		track.trackName = "NotifyBurst";
		track.startTime = 0.0f;
		track.duration = 0.06f;
		track.effectHandle = particleHandle;
		effectHandle->GetParticleTracks().push_back(track);
		return effectHandle;
	}

	entt::entity SpawnTimelineEffectEntity(Scene& scene, entt::registry& world, const std::wstring& entityName,
		const SocketWorldTransform& xform, const vec3& scale)
	{
		const Entity newEntity = scene.CreateEntity();
		const entt::entity vfxEntity = newEntity.GetEntityHandle();

		world.get_or_emplace<NameComponent>(vfxEntity).name = entityName;

		auto& trans = world.get_or_emplace<TransformComponent>(vfxEntity);
		std::ignore = trans.SetLocalPosition(xform.position);
		trans.rotation = xform.rotation;
		std::ignore = trans.SetEulerRotation(glm::degrees(glm::eulerAngles(xform.rotation)));
		std::ignore = trans.SetLocalScale(scale);

		auto& worldTrans = world.get_or_emplace<WorldTransformComponent>(vfxEntity);
		TransformSystem::UpdateRootWorld(trans, worldTrans);

		auto& flag = world.get_or_emplace<FlagComponent>(vfxEntity);
		flag.flags = EEntityFlag::Active | EEntityFlag::Visible;
		flag.effectiveFlags = flag.flags;
		return vfxEntity;
	}

	entt::entity SpawnTimelineVFXEntity(Scene& scene, entt::registry& world, const std::wstring& entityName,
		const SocketWorldTransform& xform, const vec3& scale, const ResourceHandle<CompositeEffect>& effectHandle,
		float playRate, bool holdUntilRelease, bool autoDestroy)
	{
		const entt::entity vfxEntity = SpawnTimelineEffectEntity(scene, world, entityName, xform, scale);
		auto& vfxComp = world.get_or_emplace<CompositeVFXComponent>(vfxEntity);
		vfxComp.effectHandle = effectHandle;
		vfxComp.isPlaying = true;
		vfxComp.isLooping = false;
		vfxComp.playOnce = true;
		vfxComp.holdUntilRelease = holdUntilRelease;
		vfxComp.playRate = playRate;
		vfxComp.Restart();

		if (autoDestroy)
		{
			(void)world.get_or_emplace<ActionVFXLifecycleComponent>(vfxEntity);
		}
		return vfxEntity;
	}
}

// 이 파일은 Engine 네임스페이스 밖에 있으므로, 헤더에 선언한 Engine::StartAnimatorLayerNotify와 이름이 맞도록 한정해 정의한다.
bool Engine::StartAnimatorLayerNotify(AnimatorComponent& animator, const AnimNotifyData& notify, const ResourceHandle<Animation>& clip)
{
	auto* layer = animator.FindLayer(notify.LayerName);
	if (!layer)
	{
		AnimatorLayer created;
		created.name = notify.LayerName;
		animator.layers.push_back(std::move(created));
		layer = &animator.layers.back();
	}
	if (clip.IsValid()) layer->clip = clip;
	if (!layer->clip.IsValid()) return false;
	if (!notify.LayerMaskRoot.empty())
	{
		layer->mask.rootBoneName = Engine::Unicode::Utf8ToWide(notify.LayerMaskRoot);
		layer->mask.includeChildren = true;
	}
	layer->isLooping = notify.LayerLooping;
	return animator.RestartLayer(notify.LayerName, notify.LayerWeight, notify.LayerFadeIn);
}

entt::entity Engine::SpawnActionTimelineParticle(Scene& scene, const ResourceHandle<ParticleEffect>& effect,
	const vec3& position, const quat& rotation, const std::wstring& name)
{
	const auto* asset = effect.Get();
	if (!asset || asset->GetPlaybackDuration() <= 0.0f || asset->GetEmitters().empty()) return entt::null;

	auto& world = scene.GetRegistry();
	const entt::entity entity = SpawnTimelineEffectEntity(scene, world, name, { position, rotation }, vec3(1.0f));
	world.emplace<ParticleEffectComponent>(entity).effectHandle = effect;
	world.emplace<ActionVFXLifecycleComponent>(entity);
	return entity;
}

bool Engine::IsActionTimelineParticleFinished(const ParticleEffectComponent& particle)
{
	const auto* asset = particle.effectHandle.Get();
	if (!asset || asset->GetEmitters().empty()) return true;
	if (!particle.stopEmission && asset->GetPlaybackDuration() <= 0.0f) return true;
	// 방출을 멈춘(stopEmission) 이펙트는 재생 길이와 무관하게 남은 입자가 사라지면 끝이다(길이 0인 무한 이펙트 포함).
	if (particle.instances.empty() || (!particle.stopEmission && particle.instances.front().elapsedTime < asset->GetPlaybackDuration())) return false;
	return std::none_of(particle.instances.begin(), particle.instances.end(), [](const ParticleEmitterInstance& emitter)
	{
		return !emitter.particles.empty() || emitter.gpuVisible;
	});
}

#if BAM_EDITOR
void ActionTimelineSystem::PreviewSocketAttachments(Scene& scene)
{
    auto& world = scene.GetRegistry();
    auto view = world.view<SocketAttachmentComponent, TransformComponent>();
    for (auto entity : view)
    {
        if (!IsComponentEnabled<SocketAttachmentComponent>(world, entity)) continue;
        const auto& attach = view.get<SocketAttachmentComponent>(entity);
        if (!world.valid(attach.targetEntity)) continue;
        ApplySocketAttachmentTransform(world, entity, attach, view.get<TransformComponent>(entity));
    }
}
#endif

void ActionTimelineSystem::SetHitboxWindowHandler(HitboxWindowHandlerFn fn)
{
	s_HitboxWindowHandler = fn;
}

namespace
{
	struct ActionTimelineSceneOpenedAutoRegister
	{
		ActionTimelineSceneOpenedAutoRegister()
		{
			Engine::SceneDomainHooks::RegisterSceneOpenedHook(this, [](Engine::Scene& scene)
			{
				Engine::ActionTimelineSystem::PrepareSceneResources(scene);
			});
			Engine::CombatEffectService::SetExternalAttachmentParentResolver(
				[](const entt::registry& registry, entt::entity entity) -> entt::entity
				{
					if (const auto* attach = registry.try_get<Engine::SocketAttachmentComponent>(entity))
						return attach->targetEntity;
					return entt::null;
				});
		}
	};
	ActionTimelineSceneOpenedAutoRegister g_ActionTimelineSceneOpenedAutoRegister;
}

ActionTimelineSystem* ActionTimelineSystem::Create(void* arg)
{
	auto* instance = new ActionTimelineSystem();
	if (instance->Initialize(arg) != EResult::Success)
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void ActionTimelineSystem::PrepareSceneResources(const Scene& scene)
{
	if (!ResourceManager::IsCreated()) return;

	const auto& world = scene.GetRegistry();
	std::unordered_map<std::string, Handle> preparedPaths;
	const auto prepare = [&preparedPaths](const std::string& path) -> Handle
	{
		if (path.empty()) return {};
		const auto [entry, inserted] = preparedPaths.try_emplace(path);
		if (inserted)
		{
			try
			{
				entry->second = LoadTimelineResource(path, TimelineResourceLoadStage::ScenePreparation);
			}
			catch (const std::filesystem::filesystem_error& error)
			{
				BAM_LOG(Warn, "Engine", "ActionTimeline", "Scene preparation could not load '{}': {}", path, error.what());
			}
		}
		return entry->second;
	};

	for (auto [entity, timeline] : world.view<const ActionTimelineComponent>().each())
	{
		if (!IsComponentEnabled<ActionTimelineComponent>(world, entity) || timeline.timelinePath.empty()) continue;
		const ResourceHandle<ActionTimelineAsset> timelineHandle(prepare(timeline.timelinePath));
		const auto* asset = timelineHandle.Get();
		if (!asset) continue;

		if (!asset->GetClipName().empty() && !asset->GetModelPath().empty())
		{
			const auto animator = FindAnimatorEntityInHierarchy(world, entity);
			if (!FindTargetModelClip(world, animator, Engine::Unicode::Utf8ToWide(asset->GetClipName())).IsValid())
				prepare(asset->GetModelPath());
		}

		for (const auto& track : asset->GetNotifyTracks())
		{
			if (track.IsMuted) continue;
			for (const auto& notify : track.Notifies)
			{
				if (notify.Type == EAnimNotifyType::Sound)
					prepare(notify.SoundPath);
				else if (notify.Type == EAnimNotifyType::SpawnCompositeVFX)
					prepare(notify.VFXPath);
				else if (notify.Type == EAnimNotifyType::Particle)
					prepare(notify.ParticleEffectPath);
			}
		}
	}
}

void ActionTimelineSystem::OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt)
{
	(void)registry;
	if (!std::isfinite(dt) || dt <= 0.0f) return;

	// 편집 모드 뷰포트 Realtime(Presentation)에서는 실제 씬의 타임라인 진행·VFX 생성·카메라 FOV 변경을 막는다.
	if (!SystemManager::IsGameplayUpdateAllowed())
		return;

	for (Scene* scene : activeScenes)
	{
		if (!scene || !scene->IsActive() || scene->IsPaused()) continue;
		auto& world = scene->GetRegistry();
		EnsureDestroyHook(world);

		// 타임라인 순회 중에는 모으기만 하고, 씬의 갱신이 끝난 뒤 같은 프레임에 발행한다(핸들러가 엔티티를 바꿔도 순회가 깨지지 않게).
		std::vector<ActionTimelineEvent> pendingEvents;
		std::vector<ActionTimelineEndEvent> pendingEndEvents;

		// ── 0-1. 재생 완료된 1회성 액션 VFX 엔티티 자동 소멸 (AutoDestroy) ──
		{
			auto vfxView = world.view<CompositeVFXComponent, ActionVFXLifecycleComponent>();
			std::vector<entt::entity> finishedVFX;

			for (auto vfxEntity : vfxView)
			{
				if (!IsComponentEnabled<ActionVFXLifecycleComponent, CompositeVFXComponent>(world, vfxEntity)) continue;
				const auto& vfxComp = vfxView.get<CompositeVFXComponent>(vfxEntity);
				const auto& lifecycle = vfxView.get<ActionVFXLifecycleComponent>(vfxEntity);

				if (lifecycle.autoDestroy && vfxComp.isFinished && !vfxComp.isLooping)
				{
					finishedVFX.push_back(vfxEntity);
				}
			}

			auto particles = world.view<ParticleEffectComponent, ActionVFXLifecycleComponent>();
			for (const auto entity : particles)
			{
				if (!IsComponentEnabled<ActionVFXLifecycleComponent, ParticleEffectComponent>(world, entity)) continue;
				const auto& lifecycle = particles.get<ActionVFXLifecycleComponent>(entity);
				if (lifecycle.autoDestroy && IsActionTimelineParticleFinished(particles.get<ParticleEffectComponent>(entity)))
					finishedVFX.push_back(entity);
			}

			for (auto e : finishedVFX)
			{
				if (const Entity ent = scene->FindEntity(e)) (void)scene->DestroyEntity(ent);
			}
		}

		auto view = world.view<ActionTimelineComponent>();

		for (auto entity : view)
		{
			auto& timeline = view.get<ActionTimelineComponent>(entity);
			const auto* flag = world.try_get<FlagComponent>(entity);
			if (!IsComponentEnabled<ActionTimelineComponent>(world, entity) ||
				(flag && (!flag->IsActiveInHierarchy() || HasFlag(flag->effectiveFlags, EEntityFlag::Dead))))
			{
				const auto* existingAsset = timeline.timelineAsset.Get();
				const float blendOutTime = existingAsset ? existingAsset->GetBlendOutTime() : ActionTimelineAsset::DefaultBlendOutTime;
				EndAnimatorOverride(world, entity, timeline, blendOutTime);
				Engine::TimelineCamera::EndCameraOverride(world, timeline);
				EndCurveTargetOverrides(world, timeline);
				ReleaseHeldVFXForOwner(world, entity, true);
				EndTrackedSession(*scene, world, entity, timeline,
					timeline.interruptPending ? EActionTimelineEndReason::Interrupted : EActionTimelineEndReason::Stopped,
					pendingEndEvents);
				continue;
			}
			if (flag && HasFlag(flag->effectiveFlags, EEntityFlag::Paused))
			{
				continue;
			}

			// 0. 추적하던 세션의 번호가 바뀌었으면 그 세션은 끝났다. 끝 시점 도달(Completed)은 3단계 뒤에서 보낸다.
			// 재생 중이면 Play 재호출·에셋 교체로 끊긴 것이고, 멈춰 있으면 Stop이다. 다른 타임라인의 Animator 인계는 표시로 구분한다.
			if (timeline.trackedSessionActive && timeline.trackedSessionSerial != timeline.playSerial)
			{
				const auto reason = timeline.interruptPending || timeline.isPlaying
					? EActionTimelineEndReason::Interrupted : EActionTimelineEndReason::Stopped;
				EndTrackedSession(*scene, world, entity, timeline, reason, pendingEndEvents);
			}

			// 1. 에셋 경로 변경 시 자동 로드 동기화
			if (timeline.timelinePath != timeline.loadedTimelinePath)
			{
				Engine::TimelineCamera::EndCameraOverride(world, timeline);
				EndCurveTargetOverrides(world, timeline);
				timeline.loadedTimelinePath = timeline.timelinePath;
				++timeline.playSerial; // 다른 타임라인으로 바뀌면 이전 지속형 VFX를 해제한다
				timeline.currentTime = 0.0f;
				timeline.prevTime = 0.0f;
				timeline.playElapsed = 0.0f;
				timeline.notifyStartPending = true;
				timeline.playbackCompleted = false;
				if (!timeline.timelinePath.empty())
				{
					auto handle = LoadTimelineResource(timeline.timelinePath, TimelineResourceLoadStage::Playback);
					timeline.timelineAsset = ResourceHandle<ActionTimelineAsset>(handle);
					if (const auto* loaded = timeline.timelineAsset.Get())
					{
						WarnMissingSocketBones(world, entity, *loaded);
						WarnOutOfRangeNotifies(*loaded);
					}
				}
				else
				{
					timeline.timelineAsset = {};
				}
			}

			auto* asset = timeline.timelineAsset.Get();
			const entt::entity animatorEntity = asset && (timeline.isPlaying || timeline.animatorOverrideEntity != entt::null)
				? FindAnimatorEntityInHierarchy(world, entity) : entt::entity(entt::null);

			// 세션이 끝났으면 Animator/Camera/CurveTarget을 타임라인 이전 상태로 되돌린다. 일시정지(같은 세션, 끝나기 전)는 마지막 상태를 유지한다.
			if (timeline.animatorOverrideEntity != entt::null)
			{
				const bool sessionChanged = timeline.animatorOverrideSerial != timeline.playSerial;
				if (!asset || timeline.animatorOverrideEntity != animatorEntity ||
					(!timeline.isPlaying && (sessionChanged || timeline.playbackCompleted)))
					EndAnimatorOverride(world, entity, timeline, asset ? asset->GetBlendOutTime() : ActionTimelineAsset::DefaultBlendOutTime);
			}
			if (timeline.cameraOverrideActive)
			{
				const bool sessionChanged = timeline.cameraOverrideSerial != timeline.playSerial;
				if (!asset || sessionChanged || (!timeline.isPlaying && timeline.playbackCompleted))
					Engine::TimelineCamera::EndCameraOverride(world, timeline);
			}
			if (timeline.curveTargetOverrideActive)
			{
				const bool sessionChanged = timeline.curveTargetOverrideSerial != timeline.playSerial;
				if (!asset || sessionChanged || (!timeline.isPlaying && timeline.playbackCompleted))
					EndCurveTargetOverrides(world, timeline);
			}
			if (!asset || !timeline.isPlaying) continue;

			// 엔티티별 히트스톱: 배율 0이면 진행·포즈·노티파이를 모두 멈추고, 아니면 이 타임라인의 dt만 줄인다.
			const f32 timelineDt = dt * CombatEffectService::GetEntityTimeScale(world, entity);
			if (timelineDt <= 0.0f) continue;

			// 재생 세션이나 활성 Animator 대상이 바뀌면 작성 클립을 다시 찾는다.
			if (timeline.boundClipSerial != timeline.playSerial || timeline.boundClipAnimator != animatorEntity)
			{
				timeline.boundClip = ResolveTimelineClip(world, animatorEntity, *asset);
				timeline.boundClipSerial = timeline.playSerial;
				timeline.boundClipAnimator = animatorEntity;
			}

			// 재생 길이는 에셋의 종료 정책으로 매 틱 정한다(편집으로 트랙이 바뀌어도 따라간다).
			const float rawClipLength = GetClipLengthSeconds(timeline.boundClip.Get());
			const float duration = asset->ResolvePlaybackDuration(rawClipLength);
			timeline.trackedSessionSerial = timeline.playSerial;
			timeline.trackedSessionActive = true;
			timeline.prevTime = timeline.currentTime;
			const float rateCurveScale = EvaluateTimelinePlaybackRateScale(asset->GetCurveTracks(), timeline.currentTime);
			const float effectiveStepDelta = timelineDt * timeline.playRate * rateCurveScale;
			const auto playbackStep = AdvanceActionTimeline(timeline.currentTime, effectiveStepDelta, duration,
				timeline.isLooping, timeline.notifyStartPending);
			timeline.currentTime = playbackStep.CurrentTime;
			timeline.playElapsed += effectiveStepDelta;
			timeline.notifyStartPending = false;
			if (playbackStep.Finished)
			{
				timeline.isPlaying = false;
				timeline.playbackCompleted = true;
			}

			// 2. Animator 구동: 작성 클립이 있을 때만 넘겨받는다. 클립이 없는 타임라인(사운드·카메라 전용)은 Animator를 건드리지 않는다.
			// Animator는 자신 또는 자식 모델 루트에서 찾는다.
			auto* animator = animatorEntity != entt::null ? TryGetEnabledComponent<AnimatorComponent>(world, animatorEntity) : nullptr;
			const auto* clip = timeline.boundClip.Get();
			const auto* skeleton = (animator && clip) ? FindEnabledSkeletonInHierarchy(world, animatorEntity) : nullptr;
			if (animator && clip && skeleton)
			{
				const float clipSampleTime = EvaluateClipSampleTime(asset->GetClipTimingWarp(), timeline.currentTime, duration, rawClipLength);
				BeginAnimatorOverride(world, entity, timeline, animatorEntity, *animator);
				animator->isPlaying = false; // 타임라인이 시간을 구동하므로 AnimationSystem의 자체 진행을 멈춘다
				animator->currentClip = timeline.boundClip;
				animator->currentTime = clipSampleTime;
				// isPlaying이 false이면 AnimationSystem이 포즈를 계산하지 않으므로 여기서 계산한다. 소켓 위치도 이 행렬을 쓰므로 노티파이 검출보다 먼저 갱신한다.
				AnimationEvaluator::EvaluateLocalPose(*clip, *skeleton, clipSampleTime, animator->localBonePose, timeline.isLooping);
				AnimationEvaluator::EvaluateMorphWeights(*clip, clipSampleTime, animator->evaluatedMorphWeights, timeline.isLooping);
				if (!playbackStep.Finished)
					ApplyAnimatorLayerWeightCurves(timeline, animatorEntity, *animator, asset->GetCurveTracks());
				ApplyAnimatorLayers(*animator, *skeleton, timelineDt * rateCurveScale); // 레이어 노티파이·그래프 노드로 재생 중인 레이어를 얹는다

				entt::entity ikEntity = animatorEntity;
				auto* ikComp = TryGetEnabledComponent<AnimationIKComponent>(world, animatorEntity);
				if (!ikComp && entity != animatorEntity)
				{
					ikEntity = entity;
					ikComp = TryGetEnabledComponent<AnimationIKComponent>(world, entity);
				}

				bool appliedIK = false;
				if (ikComp && ikComp->enabled && !skeleton->GetBones().empty() && animator->localBonePose.size() == skeleton->GetBones().size())
				{
					mat4 worldMatrix = mat4(1.0f);
					if (const auto* wt = world.try_get<WorldTransformComponent>(animatorEntity))
						worldMatrix = wt->worldMatrix;
					else if (const auto* tr = world.try_get<TransformComponent>(animatorEntity))
						worldMatrix = tr->GetLocalMatrix();

					if (ikComp->enableFootGroundIK)
						UpdateFootGroundIK(*scene, ikEntity, *skeleton, animator->localBonePose, animator->finalBoneMatrices, *ikComp, worldMatrix, timelineDt);

					ApplyAnimationIK(*skeleton, animator->localBonePose, animator->finalBoneMatrices, *ikComp, worldMatrix);
					appliedIK = true;
				}
				if (!appliedIK)
					AnimationEvaluator::BuildSkinningMatrices(*skeleton, animator->localBonePose, animator->finalBoneMatrices);
			}
			else
			{
				EndAnimatorOverride(world, entity, timeline, asset->GetBlendOutTime());
				if (animator && !playbackStep.Finished)
					ApplyAnimatorLayerWeightCurves(timeline, animatorEntity, *animator, asset->GetCurveTracks());
			}

			if (!playbackStep.Finished)
				ApplyMorphAndMaterialCurveTracks(world, entity, animatorEntity, animator, timeline, asset->GetCurveTracks(), duration);

			// 3. 노티파이 이벤트 구간 검출 및 트리거
			const auto notifyPlaySerial = timeline.playSerial;
			const auto& notifyTracks = asset->GetNotifyTracks();
			for (const auto& track : notifyTracks)
			{
				if (track.IsMuted) continue;
				for (const auto& notify : track.Notifies)
				{
					const std::size_t crossingCount = CountActionTimelineCrossings(playbackStep, notify.TriggerTime);
					for (std::size_t crossing = 0; crossing < crossingCount; ++crossing)
					{
						// (1) 등록된 C++ / 스크립트 게임플레이 콜백 실행
						for (const auto& cb : timeline.notifyCallbacks) { if (cb) cb(entity, notify); }

						// (1-1) 이벤트 노티파이: 씬 갱신이 끝난 뒤 ActionTimelineEvents 구독자에게 발행한다.
						if (notify.Type == EAnimNotifyType::CustomEvent)
							pendingEvents.push_back({ scene, entity, notify.EventTag, notify.Name, notify.TriggerTime, notifyPlaySerial });

						// (1-2) 히트박스 노티파이 창 (HitboxOn / HitboxOff)
						const bool isHitboxOn = (notify.EventTag == "HitboxOn" || notify.EventTag == "Hitbox.Enable" ||
							notify.Name == "HitboxOn" || notify.Name == "Hitbox.Enable");
						const bool isHitboxOff = (notify.EventTag == "HitboxOff" || notify.EventTag == "Hitbox.Disable" ||
							notify.Name == "HitboxOff" || notify.Name == "Hitbox.Disable");
						if (isHitboxOn || isHitboxOff)
						{
							SetTimelineHitboxesActive(world, entity, isHitboxOn);
							timeline.hitboxWindowOpen = isHitboxOn;
						}

						// (2) 소리 노티파이 (Audio FX)
						if (notify.Type == EAnimNotifyType::Sound && !notify.SoundPath.empty())
						{
							const ResourceHandle<AudioClip> clipHandle(
								LoadTimelineResource(notify.SoundPath, TimelineResourceLoadStage::Playback));
							if (auto* clip = clipHandle.Get())
							{
								if (auto* snd = clip->GetFMODSound())
								{
									const auto start = TimelineClock::now();
									AudioManager::Get().PlayOneShot(snd, notify.SoundVolume);
									LogSlowTimelineWork(start, "FMOD playSound", notify.SoundPath);
								}
							}
						}

						if (notify.Type == EAnimNotifyType::Particle)
						{
							const auto name = Engine::Unicode::Utf8ToWide(notify.Name.empty() ? "Spawned_ParticleNotify" : (notify.Name + "_Particle"));
							if (!notify.ParticleEffectPath.empty())
							{
								const ResourceHandle<ParticleEffect> effect(LoadTimelineResource(notify.ParticleEffectPath, TimelineResourceLoadStage::Playback));
								const auto xform = ComputeSocketWorldTransform(world, entity, notify.SocketBoneName, notify.OffsetPosition, vec3(0.0f));
								if (SpawnActionTimelineParticle(*scene, effect, xform.position, xform.rotation, name) == entt::null)
									BAM_LOG(Warn, "Engine", "ActionTimeline", "Particle notify '{}': '{}' must be a loadable particle effect with emitters and a positive playback duration.",
										notify.Name, notify.ParticleEffectPath);
							}
							else if (auto effectHandle = GetOrCreateNotifyParticleEffect(notify); effectHandle.IsValid())
							{
								const vec3 socketWorldPos = ComputeSocketWorldPos(world, entity, notify.SocketBoneName, notify.OffsetPosition);
								SpawnTimelineVFXEntity(*scene, world, name,
									SocketWorldTransform{ socketWorldPos, quat(1.0f, 0.0f, 0.0f, 0.0f) },
									vec3(1.0f), effectHandle, 1.0f, false, true);
							}
						}

						// (3-1) Animator 레이어 노티파이: 같은 이름 레이어를 처음부터 재생한다.
						if (notify.Type == EAnimNotifyType::AnimatorLayer && animator)
						{
							const auto layerClip = notify.LayerClipName.empty() ? ResourceHandle<Animation>{}
								: FindTargetModelClip(world, animatorEntity, Engine::Unicode::Utf8ToWide(notify.LayerClipName));
							if (!StartAnimatorLayerNotify(*animator, notify, layerClip))
								BAM_LOG(Warn, "Engine", "ActionTimeline", "Layer notify '{}' has no clip for layer '{}'.", notify.Name, notify.LayerName);
						}

						// (3-2) 전투 이펙트 노티파이: 히트스톱·카메라 셰이크는 전역 서비스가 받는다.
						if (notify.Type == EAnimNotifyType::Hitstop && notify.Duration > 0.0f)
						{
							if (notify.HitstopScope == EHitstopScope::Owner)
							{
								const entt::entity owner = entity;
								CombatEffectService::TriggerEntityHitstop(world, std::span<const entt::entity>(&owner, 1), notify.Duration, notify.HitstopTimeScale);
							}
							else
								CombatEffectService::TriggerHitstop(notify.Duration, notify.HitstopTimeScale);
							BAM_LOG(Info, "Engine", "ActionTimeline", "Hitstop notify '{}': duration {:.3f}s, time scale {:.2f}", notify.Name, notify.Duration, notify.HitstopTimeScale);
						}
						else if (notify.Type == EAnimNotifyType::CameraShake && notify.Duration > 0.0f && notify.ShakeIntensity > 0.0f)
						{
							const float shakeScale = EvaluateTimelineCameraShakeScale(asset->GetCurveTracks(), timeline.currentTime);
							const float scaledShake = notify.ShakeIntensity * shakeScale;
							if (scaledShake > 0.0f)
							{
								CombatEffectService::TriggerCameraShake(scaledShake, notify.Duration, notify.ShakeFrequency);
								BAM_LOG(Info, "Engine", "ActionTimeline", "CameraShake notify '{}': intensity {:.2f} (scale {:.2f}), duration {:.3f}s, frequency {:.1f}", notify.Name, scaledShake, shakeScale, notify.Duration, notify.ShakeFrequency);
							}
						}
						else if ((notify.Type == EAnimNotifyType::Hitstop || notify.Type == EAnimNotifyType::CameraShake))
							BAM_LOG(Warn, "Engine", "ActionTimeline", "Combat effect notify '{}' ignored: Duration and (for shake) ShakeIntensity must be greater than 0.", notify.Name);

						// (4) [신설] 복합 VFX 노티파이 (SpawnCompositeVFX)
						if (notify.Type == EAnimNotifyType::SpawnCompositeVFX && !notify.VFXPath.empty())
						{
							const ResourceHandle<CompositeEffect> effect(
								LoadTimelineResource(notify.VFXPath, TimelineResourceLoadStage::Playback));
							if (effect.Get())
							{
								const auto xform = ComputeSocketWorldTransform(world, entity, notify.SocketBoneName, notify.OffsetPosition, notify.OffsetRotation);
								const std::wstring name = Engine::Unicode::Utf8ToWide(notify.Name.empty() ? "Spawned_CompositeVFX" : (notify.Name + "_VFX"));
								const bool holdUntilRelease = notify.Duration > 0.0f;
								const entt::entity vfxEntity = SpawnTimelineVFXEntity(*scene, world, name, xform, notify.VFXScale,
									effect, notify.VFXPlayRate, holdUntilRelease, notify.AutoDestroy);

								if (notify.AttachToSocket)
								{
									auto& attach = world.get_or_emplace<SocketAttachmentComponent>(vfxEntity);
									attach.targetEntity = entity;
									attach.boneName = notify.SocketBoneName;
									attach.offsetPosition = notify.OffsetPosition;
									attach.offsetRotation = notify.OffsetRotation;
									attach.scale = notify.VFXScale;
								}

								if (holdUntilRelease)
								{
									auto& hold = world.get_or_emplace<ActionVFXHoldComponent>(vfxEntity);
									hold.ownerEntity = entity;
									hold.playSerial = timeline.playSerial;
									hold.releaseElapsed = timeline.playElapsed + notify.Duration;
								}
							}
						}

						// (5) 메시→파티클 변환: 소스 메시를 즉시 입자로 바꾸고 MeshHoldTime 동안 멈췄다가 Duration 동안 노이즈 순서로 날린다.
						if (notify.Type == EAnimNotifyType::MeshToParticles)
						{
							const entt::entity source = ParticleSystem::FindMeshSurfaceSource(world, entity, notify.MeshSourceName);
							const ResourceHandle<ParticleEffect> effectHandle = notify.MeshParticleEffectPath.empty() ? ResourceHandle<ParticleEffect>() :
								ResourceHandle<ParticleEffect>(LoadTimelineResource(notify.MeshParticleEffectPath, TimelineResourceLoadStage::Playback));
							if (source == entt::null || !effectHandle.IsValid() ||
								ParticleSystem::StartMeshToParticles(scene, source, effectHandle, { notify.MeshHoldTime, notify.Duration, notify.MeshColorBlendTime, notify.MeshParticleAutoSize }) == entt::null)
								BAM_LOG(Warn, "Engine", "ActionTimeline", "MeshToParticles notify '{}' ignored: needs a static or skinned mesh source ('{}') and a loadable particle effect ('{}').",
									notify.Name, notify.MeshSourceName, notify.MeshParticleEffectPath);
						}
					}

					// 지속형 레이어 노티파이는 끝 시점에 레이어를 멈춘다.
					if (notify.Type == EAnimNotifyType::AnimatorLayer && notify.Duration > 0.0f && animator &&
						CountActionTimelineCrossings(playbackStep, AnimatorLayerNotifyReleaseTime(notify)) > 0)
						ReleaseAnimatorLayerNotify(*animator, notify);

					// 지속형 히트박스 노티파이 창 (TriggerTime + Duration 끝나는 시점 검출)
					if (notify.Duration > 0.0f)
					{
						const bool isHitboxWindowStart = (notify.EventTag == "HitboxOn" || notify.EventTag == "Hitbox.Enable" ||
							notify.Name == "HitboxOn" || notify.Name == "Hitbox.Enable");
						if (isHitboxWindowStart)
						{
							const std::size_t endCrossings = CountActionTimelineCrossings(playbackStep, notify.TriggerTime + notify.Duration);
							if (endCrossings > 0)
							{
								SetTimelineHitboxesActive(world, entity, false);
								timeline.hitboxWindowOpen = false;
							}
						}
					}
				}
			}

			// 4. 카메라 시퀀서 (Camera Cut / Spline Path & Look-At / Camera Shots)
			if (playbackStep.Finished)
			{
				Engine::TimelineCamera::EndCameraOverride(world, timeline);
				EndCurveTargetOverrides(world, timeline);
				// 끝 시점의 노티파이까지 처리한 뒤 세션을 끝낸다.
				EndTrackedSession(*scene, world, entity, timeline, EActionTimelineEndReason::Completed, pendingEndEvents);
			}
			else
			{
				Engine::TimelineCamera::EvaluateCameraSequencerTracks(world, entity, timeline, *asset, timelineDt);
			}
		}

		// ── 4-5. 소켓 부착(AttachToSocket) 엔티티 위치 및 회전 실시간 동기화 ──
		// 프리뷰(AnimationTimelinePanel::Update)와 동일하게 타임라인 진행·포즈 평가·노티파이 스폰 뒤에 평가해 1프레임 지연을 없앤다.
		{
			auto attachView = world.view<SocketAttachmentComponent, TransformComponent>();
			std::vector<entt::entity> deadAttachments;
			std::vector<entt::entity> staleAttachments;

			for (auto attachEntity : attachView)
			{
				if (!IsComponentEnabled<SocketAttachmentComponent>(world, attachEntity)) continue;
				auto& attach = attachView.get<SocketAttachmentComponent>(attachEntity);
				auto& trans = attachView.get<TransformComponent>(attachEntity);

				const auto* targetFlag = world.valid(attach.targetEntity) ? world.try_get<FlagComponent>(attach.targetEntity) : nullptr;
				const bool targetGone = !world.valid(attach.targetEntity) ||
					(targetFlag && HasFlag(targetFlag->effectiveFlags, EEntityFlag::Dead));
				if (targetGone)
				{
					if (attach.autoDestroyOnTargetDead) deadAttachments.push_back(attachEntity);
					else staleAttachments.push_back(attachEntity);
					continue;
				}

				if (const auto* vfxComp = world.try_get<CompositeVFXComponent>(attachEntity);
					vfxComp && vfxComp->isFinished && !vfxComp->isLooping)
				{
					staleAttachments.push_back(attachEntity);
					continue;
				}

                ApplySocketAttachmentTransform(world, attachEntity, attach, trans);
			}

			for (auto deadE : deadAttachments)
			{
				if (const Entity ent = scene->FindEntity(deadE)) (void)scene->DestroyEntity(ent);
			}
			for (auto staleE : staleAttachments)
			{
				if (world.valid(staleE) && world.all_of<SocketAttachmentComponent>(staleE))
					world.remove<SocketAttachmentComponent>(staleE);
			}
		}

		// ── 5. 지속형 VFX 노티파이 해제 ──
		// 소유자가 사라지거나 비활성화될 때, 타임라인을 다시 재생·정지·교체할 때, 끝 시점을 지나거나 재생이 끝났을 때 해제한다.
		// 일시정지(Pause·Paused 플래그) 중에는 유지한다.
		{
			auto holdView = world.view<ActionVFXHoldComponent>();
			std::vector<entt::entity> released;
			for (auto vfxEntity : holdView)
			{
				const auto& hold = holdView.get<ActionVFXHoldComponent>(vfxEntity);
				auto* vfx = world.try_get<CompositeVFXComponent>(vfxEntity);
				if (!vfx || !IsComponentEnabled<CompositeVFXComponent>(world, vfxEntity) ||
					!IsComponentEnabled<ActionVFXHoldComponent>(world, vfxEntity))
				{
					released.push_back(vfxEntity);
					continue;
				}
				const auto* owner = world.valid(hold.ownerEntity) ? TryGetEnabledComponent<ActionTimelineComponent>(world, hold.ownerEntity) : nullptr;
				const auto* ownerFlag = owner ? world.try_get<FlagComponent>(hold.ownerEntity) : nullptr;
				const bool ownerGone = !owner || (ownerFlag && (!ownerFlag->IsActiveInHierarchy() || HasFlag(ownerFlag->effectiveFlags, EEntityFlag::Dead)));
				const bool ownerEnded = owner && !owner->isPlaying && owner->playbackCompleted;
				if (ownerGone || ownerEnded || owner->playSerial != hold.playSerial || owner->playElapsed >= hold.releaseElapsed)
					released.push_back(vfxEntity);
				else
				{
					vfx->timelineTimeScale = std::max(0.0f, owner->playRate);
					vfx->SetTimelinePaused(!owner->isPlaying || vfx->timelineTimeScale == 0.0f ||
						(ownerFlag && HasFlag(ownerFlag->effectiveFlags, EEntityFlag::Paused)));
				}
			}
			for (auto vfxEntity : released)
			{
				if (!world.valid(vfxEntity)) continue;
				if (auto* vfx = world.try_get<CompositeVFXComponent>(vfxEntity)) vfx->Release();
				if (world.all_of<ActionVFXHoldComponent>(vfxEntity)) world.remove<ActionVFXHoldComponent>(vfxEntity);
			}
		}

		// ── 6. 이벤트 노티파이 발행 ──
		// 앞선 핸들러가 소유 엔티티를 지웠을 수 있으므로 발행 직전에 확인한다.
		for (const auto& event : pendingEvents)
		{
			const auto* timeline = TryGetEnabledComponent<ActionTimelineComponent>(world, event.entity);
			if (timeline && timeline->playSerial == event.playSerial)
				ActionTimelineEvents::Publish(event);
		}

		// ── 7. 재생 종료 발행 ──
		// 끝난 세션의 알림이므로 세션 번호는 비교하지 않고, 엔티티와 컴포넌트가 남아 있을 때만 보낸다.
		for (const auto& event : pendingEndEvents)
		{
			if (world.valid(event.entity) && world.all_of<ActionTimelineComponent>(event.entity))
				ActionTimelineEvents::PublishEnd(event);
		}
	}
}
