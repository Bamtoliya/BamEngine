#include "ActionTimelineAsset.h"
#include "ActionTimelineComponent.h"
#include "ActionTimelineEvents.h"
#include "ActionTimelinePlayback.h"
#include "ActionTimelineSystem.h"
#include "Animation.h"
#include "AnimationSceneQuery.h"
#include "AnimatorComponent.h"
#include "CameraComponent.h"
#include "ComponentEnable.h"
#include "HierarchyComponent.h"
#include "CompositeVFXComponent.h"
#include "CompositeVFXSystem.h"
#include "FlagComponent.h"
#include "Model.h"
#include "ModelInstanceComponent.h"
#include "ModelRendererComponent.h"
#include "NameComponent.h"
#include "ParticleEffect.h"
#include "ParticleEffectComponent.h"
#include "ParticleSystem.h"
#include "ReflectionRegistry.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "Skeleton.h"
#include "SkinnedMeshRendererComponent.h"
#include "StaticMeshRendererComponent.h"
#include "MaterialInterface.h"
#include "SplineComponent.h"
#include "SplineCurve.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"
#include <string>
#include <vector>
#include <archive/JsonArchive.h>
#if BAM_WITH_GAMEPLAY_PACK
#include "GameplayCombatSystem.h"
#endif
#include "HealthComponent.h"
#include "HitboxComponent.h"
#include "InteractableComponent.h"
#include "RigidBodyComponent.h"
#include "CharacterControllerComponent.h"
#include "TagComponent.h"
#include "RuntimeSystemManifest.h"
#include "SystemManager.h"
#include "GameplayFeedbackService.h"
#include <cmath>
#include <iostream>
#include <memory>
#include <tuple>

namespace
{
	bool Check(bool condition, const char* message)
	{
		if (!condition) std::cerr << message << '\n';
		return condition;
	}

	std::size_t CountCrossings(const Engine::ActionTimelinePlaybackStep& step, float time)
	{
		return Engine::CountActionTimelineCrossings(step, time);
	}

	bool CheckParticleTimeline()
	{
		if (!Engine::ResourceManager::Create())
			return Check(false, "Resource manager creation failed.");
		bool passed = true;
		{
			Engine::ParticleEffectCreateDesc particleDesc;
			Engine::ParticleEmitterData emitter;
			emitter.emissionRate = 40.0f;
			emitter.lifetimeMin = emitter.lifetimeMax = 1.0f;
			emitter.speedMin = emitter.speedMax = 0.0f;
			emitter.gravity = Engine::vec3(0.0f);
			particleDesc.emitters.push_back(emitter);
			auto particle = Engine::ResourceManager::Get().AddResource(L"TimelineCheckParticle", Engine::ParticleEffect::Create(&particleDesc));

			Engine::CompositeEffectCreateDesc effectDesc;
			effectDesc.totalDuration = 2.0f;
			auto effect = Engine::ResourceManager::Get().AddResource(L"TimelineCheckEffect", Engine::CompositeEffect::Create(&effectDesc));
			if (!particle.IsValid() || !effect.IsValid())
			{
				passed = Check(false, "Effect creation failed.");
			}
			else
			{
				Engine::VFXParticleTrack track;
				track.startTime = 0.1f;
				track.duration = 0.1f;
				track.effectHandle = particle;
				effect->GetParticleTracks().push_back(track);

				auto sceneDeleter = [](Engine::Scene* scene) { if (scene) scene->Release(); };
				std::unique_ptr<Engine::Scene, decltype(sceneDeleter)> scene(Engine::Scene::Create(), sceneDeleter);
				if (!scene)
				{
					passed = Check(false, "Scene creation failed.");
				}
				else
				{
					auto& world = scene->GetRegistry();
					const auto entity = world.create();
					world.emplace<Engine::WorldTransformComponent>(entity);
					world.emplace<Engine::FlagComponent>(entity);
					auto& vfx = world.emplace<Engine::CompositeVFXComponent>(entity);
					vfx.effectHandle = effect;
					vfx.previewSeed = 42;
					Engine::CompositeVFXSystem::SimulateSceneVFX(scene.get(), 0.05f);
					Engine::CompositeVFXSystem::SimulateSceneVFX(scene.get(), 0.2f);
					const auto& particles = [&]() -> const std::vector<Engine::Particle>& {
						return vfx.particleRuntimes[0].emitterInstances[0].particles;
					};
					const auto count = particles().size();
					passed &= Check(count > 0, "Crossing the entire track in one tick must still emit particles.");
					if (count > 0)
					{
						const float age = particles()[0].age;
						vfx.SetTimelinePaused(true);
						Engine::CompositeVFXSystem::SimulateSceneVFX(scene.get(), 0.2f);
						passed &= Check(particles().size() == count && particles()[0].age == age, "A paused VFX must not age particles.");
						vfx.SetTimelinePaused(false);
						vfx.Release();
						Engine::CompositeVFXSystem::SimulateSceneVFX(scene.get(), 0.2f);
						passed &= Check(particles().size() == count && particles()[0].age > age,
							"Drain must age existing particles without spawning new ones.");
						Engine::CompositeVFXSystem::SimulateSceneVFX(scene.get(), 1.0f);
						passed &= Check(vfx.isFinished && particles().empty(), "Drain must finish after particles expire.");
					}

					effect->SetTotalDuration(0.3f);
					vfx.Restart();
					Engine::CompositeVFXSystem::SimulateSceneVFX(scene.get(), 0.4f);
					passed &= Check(vfx.isDraining && !vfx.particleRuntimes[0].emitterInstances[0].particles.empty(),
						"Crossing effect end must simulate the active track before draining.");
				}
			}
		}
		Engine::ResourceManager::Destroy();
		return passed;
	}

	struct ReleaseBase
	{
		void operator()(Engine::Base* object) const { if (object) object->Release(); }
	};

	struct ResourceManagerScope
	{
		bool Created = Engine::ResourceManager::Create();
		~ResourceManagerScope()
		{
			if (Created) Engine::ResourceManager::Destroy();
		}
	};

	using ScenePtr = std::unique_ptr<Engine::Scene, ReleaseBase>;
	using TimelineSystemPtr = std::unique_ptr<Engine::ActionTimelineSystem, ReleaseBase>;

	bool CheckParticleNotifySpawnAndAutoDestroy()
	{
		ResourceManagerScope resources;
		if (!resources.Created) return Check(false, "Resource manager creation failed.");

		bool passed = true;
		{
			Engine::AnimNotifyData notify;
			notify.Name = "Burst";
			notify.TriggerTime = 0.05f;
			notify.Type = Engine::EAnimNotifyType::Particle;
			notify.OffsetPosition = Engine::vec3(1.0f, 2.0f, 3.0f);
			notify.ParticleLifetime = 0.2f;
			notify.BurstCount = 12;

			Engine::TimelineNotifyTrack track;
			track.TrackName = "FX Track";
			track.Notifies.push_back(notify);

			Engine::ActionTimelineCreateDesc timelineDesc;
			timelineDesc.Duration = 0.5f;
			timelineDesc.NotifyTracks.push_back(track);
			auto timelineAsset = Engine::ResourceManager::Get().AddResource(
				L"TimelineParticleNotifyAsset", Engine::ActionTimelineAsset::Create(&timelineDesc));

			ScenePtr scene(Engine::Scene::Create());
			TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
			if (!timelineAsset.IsValid() || !scene || !system)
				return Check(false, "Particle notify test setup failed.");

			scene->SetActive(true);
			auto& world = scene->GetRegistry();
			const auto owner = scene->CreateEntity().GetEntityHandle();
			auto& trans = world.get_or_emplace<Engine::TransformComponent>(owner);
			auto& worldTrans = world.get_or_emplace<Engine::WorldTransformComponent>(owner);
			std::ignore = trans.SetLocalPosition(Engine::vec3(0.0f));
			Engine::TransformSystem::UpdateRootWorld(trans, worldTrans);
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(owner);

			auto& timeline = world.emplace<Engine::ActionTimelineComponent>(owner);
			timeline.timelineAsset = timelineAsset;
			timeline.Play();

			system->OnUpdate(world, { scene.get() }, 0.1f);

			Engine::ResourceHandle<Engine::CompositeEffect> firstEffectHandle;
			std::size_t spawnedCount = 0;
			Engine::vec3 spawnedPos(0.0f);
			for (auto vfxEntity : world.view<Engine::CompositeVFXComponent, Engine::ActionVFXLifecycleComponent>())
			{
				++spawnedCount;
				firstEffectHandle = world.get<Engine::CompositeVFXComponent>(vfxEntity).effectHandle;
				spawnedPos = world.get<Engine::TransformComponent>(vfxEntity).position;
			}
			passed &= Check(spawnedCount == 1 && firstEffectHandle.IsValid() &&
				glm::distance(spawnedPos, Engine::vec3(1.0f, 2.0f, 3.0f)) <= 1.0e-4f,
				"Particle notify must spawn one CompositeVFX entity at the socket world position.");

			Engine::CompositeVFXSystem::SimulateSceneVFX(scene.get(), 0.016f);
			std::size_t emittedParticles = 0;
			for (auto vfxEntity : world.view<Engine::CompositeVFXComponent, Engine::ActionVFXLifecycleComponent>())
			{
				const auto& vfxComp = world.get<Engine::CompositeVFXComponent>(vfxEntity);
				if (!vfxComp.particleRuntimes.empty() && !vfxComp.particleRuntimes[0].emitterInstances.empty())
					emittedParticles = vfxComp.particleRuntimes[0].emitterInstances[0].particles.size();
			}
			passed &= Check(emittedParticles == 12,
				"Particle notify must emit BurstCount particles on the spawned emitter.");

			Engine::CompositeVFXSystem::SimulateSceneVFX(scene.get(), 0.35f);
			bool finishedAfterLifetime = false;
			for (auto vfxEntity : world.view<Engine::CompositeVFXComponent, Engine::ActionVFXLifecycleComponent>())
			{
				const auto& vfxComp = world.get<Engine::CompositeVFXComponent>(vfxEntity);
				finishedAfterLifetime = vfxComp.isFinished &&
					vfxComp.particleRuntimes[0].emitterInstances[0].particles.empty();
			}
			passed &= Check(finishedAfterLifetime,
				"Spawned particle notify VFX must finish after particle lifetimes expire.");

			system->OnUpdate(world, { scene.get() }, 0.016f);
			std::size_t remainingCount = 0;
			for (auto vfxEntity : world.view<Engine::ActionVFXLifecycleComponent>())
			{
				(void)vfxEntity;
				++remainingCount;
			}
			passed &= Check(remainingCount == 0,
				"Finished particle notify entity must be auto-destroyed.");

			timeline.Play();
			system->OnUpdate(world, { scene.get() }, 0.1f);
			Engine::ResourceHandle<Engine::CompositeEffect> secondEffectHandle;
			std::size_t respawnedCount = 0;
			for (auto vfxEntity : world.view<Engine::CompositeVFXComponent, Engine::ActionVFXLifecycleComponent>())
			{
				++respawnedCount;
				secondEffectHandle = world.get<Engine::CompositeVFXComponent>(vfxEntity).effectHandle;
			}
			passed &= Check(respawnedCount == 1 && secondEffectHandle == firstEffectHandle,
				"Re-triggering the same particle notify must reuse the cached CompositeEffect handle.");
		}
		return passed;
	}

	bool CheckCompositeNotifyResourceType()
	{
		int notifications = 0;
		ResourceManagerScope resources;
		ScenePtr scene(Engine::Scene::Create());
		TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
		if (!resources.Created || !scene || !system) return Check(false, "Composite notify test setup failed.");

		auto& manager = Engine::ResourceManager::Get();
		Engine::CompositeEffectCreateDesc effectDesc;
		effectDesc.totalDuration = 1.0f;
		const auto effect = manager.AddResource(L"NotifyEffect.bamvfx.json", Engine::CompositeEffect::Create(&effectDesc));
		if (!effect.Get()) return Check(false, "Could not register the composite effect.");

		// Both keys resolve. Only the second one refers to a CompositeEffect.
		Engine::AnimNotifyData notify;
		notify.Type = Engine::EAnimNotifyType::SpawnCompositeVFX;
		notify.TriggerTime = 0.02f;
		notify.VFXPath = "NotifyTypeCheck.actiontimeline";
		Engine::ActionTimelineCreateDesc desc;
		desc.Duration = 0.5f;
		auto& track = desc.NotifyTracks.emplace_back();
		track.Kind = Engine::ETimelineNotifyTrackKind::Effect;
		track.Notifies.push_back(notify);
		notify.TriggerTime = 0.05f;
		notify.VFXPath = "NotifyEffect.bamvfx.json";
		track.Notifies.push_back(notify);
		const auto asset = manager.AddResource(L"NotifyTypeCheck.actiontimeline", Engine::ActionTimelineAsset::Create(&desc));
		if (!asset.Get() || manager.LoadFile(track.Notifies.front().VFXPath) != asset.GetRawHandle())
			return Check(false, "The wrong-type fixture must resolve to the timeline.");

		scene->SetActive(true);
		auto owner = scene->CreateEntity();
		owner.AddComponent<Engine::WorldTransformComponent>();
		auto& timeline = owner.AddComponent<Engine::ActionTimelineComponent>();
		timeline.timelineAsset = asset;
		timeline.RegisterNotifyCallback([&notifications](entt::entity, const Engine::AnimNotifyData&) { ++notifications; });
		timeline.Play();
		auto& world = scene->GetRegistry();
		system->OnUpdate(world, { scene.get() }, 0.1f);

		if (notifications != 2) return Check(false, "Both composite notifies must fire in the same update.");
		const auto spawned = world.view<Engine::CompositeVFXComponent>();
		return Check(spawned.size() == 1 && world.get<Engine::CompositeVFXComponent>(spawned.front()).effectHandle == effect,
			"A wrong-type notify must not spawn an entity or suppress the next valid effect.");
	}

	bool CheckParticleNotifyAssetPlayback()
	{
		ResourceManagerScope resources;
		ScenePtr scene(Engine::Scene::Create());
		TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
		if (!resources.Created || !scene || !system) return Check(false, "Particle asset notify test setup failed.");

		auto& rm = Engine::ResourceManager::Get();
		Engine::ParticleEmitterData emitter;
		emitter.emissionRate = 100.0f;
		emitter.lifetimeMin = emitter.lifetimeMax = 0.3f;
		emitter.emissionStartTime = 0.08f;
		Engine::ParticleEffectCreateDesc effectDesc;
		effectDesc.emitters.push_back(emitter);
		emitter.emissionStartTime = 0.16f;
		effectDesc.emitters.push_back(emitter);

		const auto effect = rm.AddResource(L"TimelineParticleAsset.bameffect.json", Engine::ParticleEffect::Create(&effectDesc));
		if (!effect.IsValid()) return Check(false, "Could not register the fixture particle asset.");
		effect->SetPlaybackDuration(0.25f);

		Engine::AnimNotifyData notify;
		notify.ParticleEffectPath = "TimelineParticleAsset.bameffect.json";
		notify.TriggerTime = 0.05f;
		notify.OffsetPosition = Engine::vec3(1.0f, 2.0f, 3.0f);
		Engine::ActionTimelineCreateDesc desc;
		desc.Duration = 0.5f;
		desc.NotifyTracks.emplace_back().Notifies.push_back(notify);
		const auto timelineAsset = rm.AddResource(L"TimelineWithParticleAsset", Engine::ActionTimelineAsset::Create(&desc));
		if (!timelineAsset.IsValid()) return Check(false, "Could not register the fixture timeline.");

		scene->SetActive(true);
		auto& world = scene->GetRegistry();
		const auto owner = scene->CreateEntity().GetEntityHandle();
		(void)world.get_or_emplace<Engine::WorldTransformComponent>(owner);
		auto& timeline = world.emplace<Engine::ActionTimelineComponent>(owner);
		timeline.timelineAsset = timelineAsset;
		timeline.Play();

		system->OnUpdate(world, { scene.get() }, 0.1f);
		const auto particle = world.view<Engine::ParticleEffectComponent, Engine::ActionVFXLifecycleComponent>().front();
		if (particle == entt::null) return Check(false, "A particle asset notify must spawn a direct ParticleEffectComponent.");
		const auto& component = world.get<Engine::ParticleEffectComponent>(particle);
		bool passed = Check(component.effectHandle == effect &&
			glm::distance(world.get<Engine::TransformComponent>(particle).position, notify.OffsetPosition) <= 1.0e-4f,
			"The spawned particle must use the referenced asset at the notify offset.");

		Engine::ParticleSystem::SimulateSceneParticles(scene.get(), 0.04f);
		system->OnUpdate(world, { scene.get() }, 0.02f);
		if (!world.valid(particle)) return Check(false, "A particle asset must survive until its delayed emission starts.");
		Engine::ParticleSystem::SimulateSceneParticles(scene.get(), 0.15f);
		passed &= Check(component.instances.size() == 2 && !component.instances[0].particles.empty() &&
			!component.instances[1].particles.empty(), "Both authored emitters must emit particles.");

		Engine::ParticleSystem::SimulateSceneParticles(scene.get(), 0.08f);
		system->OnUpdate(world, { scene.get() }, 0.02f);
		passed &= Check(world.valid(particle), "Live particles must remain after the emission duration ends.");

		Engine::ParticleSystem::SimulateSceneParticles(scene.get(), 0.4f);
		system->OnUpdate(world, { scene.get() }, 0.02f);
		passed &= Check(!world.valid(particle), "The spawned entity must be destroyed after its particles expire.");
		return passed;
	}

    bool CheckCompactSocketAttachment()
    {
        ResourceManagerScope resources;
        if (!resources.Created) return Check(false, "Resource manager creation failed.");
        auto& rm = Engine::ResourceManager::Get();
        SkeletonCreateDesc skeletonDesc;
        Bone bone;
        bone.Name = L"Hand";
        bone.LocalTransform = glm::translate(Engine::mat4(1.f), Engine::vec3(2.f, 0.f, 0.f));
        bone.OffsetMatrix = glm::inverse(bone.LocalTransform);
        skeletonDesc.Bones.push_back(bone);
        auto skeleton = rm.AddResource(L"CompactSocketSkeleton", Engine::Skeleton::Create(&skeletonDesc));
        Engine::ModelCreateDesc modelDesc;
        modelDesc.Skeleton = skeleton;
        Engine::ModelNode node;
        node.Name = bone.Name;
        node.SourceNodeKey = L"hand";
        node.LocalTransform = bone.LocalTransform;
        modelDesc.Nodes.push_back(node);
        auto model = rm.AddResource(L"CompactSocketModel", Engine::Model::Create(&modelDesc));
        ScenePtr scene(Engine::Scene::Create());
        TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
        if (!skeleton.IsValid() || !model.IsValid() || !scene || !system)
            return Check(false, "Compact socket fixture setup failed.");
        scene->SetActive(true);
        auto& world = scene->GetRegistry();
        const auto target = scene->CreateEntity().GetEntityHandle();
        const auto attached = scene->CreateEntity().GetEntityHandle();
        (void)world.get_or_emplace<Engine::TransformComponent>(target).SetLocalPosition(Engine::vec3(10.f, 0.f, 0.f));
        (void)world.get_or_emplace<Engine::TransformComponent>(attached);
        world.emplace<Engine::ModelRendererComponent>(target).modelHandle = model;
        auto& animator = world.emplace<Engine::AnimatorComponent>(target);
        auto& attach = world.emplace<Engine::SocketAttachmentComponent>(attached);
        attach.targetEntity = target;
        attach.modelNodeKey = "hand";
        attach.offsetPosition.x = 1.f;
        const auto position = [&] { return world.get<Engine::TransformComponent>(attached).position.x; };
        bool passed = true;
#if BAM_EDITOR
        Engine::ActionTimelineSystem::PreviewSocketAttachments(*scene);
        passed &= Check(std::abs(position() - 13.f) < .001f, "Edit-mode compact socket must follow bind pose on a separate root.");
#endif
        // Simulate the final palette, including a pose correction absent in direct node tracks.
        animator.compactPoseSkeleton = skeleton;
        animator.finalBoneMatrices = { glm::translate(Engine::mat4(1.f), Engine::vec3(5.f, 0.f, 0.f)) };
        system->OnUpdate(world, { scene.get() }, .016f);
        passed &= Check(std::abs(position() - 18.f) < .001f, "Compact bone socket must use final skin pose, not rest node.");
        attach.modelNodeKey = "missing";
        system->OnUpdate(world, { scene.get() }, .016f);
        passed &= Check(std::abs(position() - 18.f) < .001f, "Missing socket key must not jump to the root.");
        return passed;
    }


	bool CheckAnimatorOverrideLifecycle()
	{
		ResourceManagerScope resources;
		if (!resources.Created) return Check(false, "Resource manager creation failed.");

		bool passed = true;
		{
			auto& rm = Engine::ResourceManager::Get();
			SkeletonCreateDesc skelDesc;
			Bone rootBone;
			rootBone.Name = L"Root";
			skelDesc.Bones.push_back(rootBone);
			auto skeleton = rm.AddResource(L"TimelineLifecycleSkeleton", Engine::Skeleton::Create(&skelDesc));

			AnimationCreateDesc origAnimDesc;
			origAnimDesc.Name = L"OrigClip";
			origAnimDesc.Duration = 30.0;
			origAnimDesc.TicksPerSecond = 30.0;
			auto origClip = rm.AddResource(L"TimelineLifecycleOrigClip", Engine::Animation::Create(&origAnimDesc));

			AnimationCreateDesc actionAnimDesc;
			actionAnimDesc.Name = L"ActionClip";
			actionAnimDesc.Duration = 6.0;
			actionAnimDesc.TicksPerSecond = 30.0;
			auto actionClip = rm.AddResource(L"TimelineLifecycleActionClip", Engine::Animation::Create(&actionAnimDesc));

			Engine::ModelCreateDesc modelDesc;
			modelDesc.Skeleton = skeleton;
			modelDesc.Animations.push_back(actionClip);
			auto model = rm.AddResource(L"TimelineLifecycleModel", Engine::Model::Create(&modelDesc));

			Engine::ActionTimelineCreateDesc timelineDesc;
			timelineDesc.ClipName = "ActionClip";
			timelineDesc.Duration = 0.2f;
			auto asset = rm.AddResource(L"TimelineLifecycleAsset", Engine::ActionTimelineAsset::Create(&timelineDesc));
			if (asset.IsValid()) asset->SetBlendOutTime(0.1f);

			ScenePtr scene(Engine::Scene::Create());
			TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
			if (!skeleton.IsValid() || !origClip.IsValid() || !actionClip.IsValid() ||
				!model.IsValid() || !asset.IsValid() || !scene || !system)
				return Check(false, "Animator override lifecycle setup failed.");

			scene->SetActive(true);
			auto& world = scene->GetRegistry();
			const auto ownerB = scene->CreateEntity().GetEntityHandle();
			const auto ownerA = scene->CreateEntity().GetEntityHandle();
			const auto animatorEntity = scene->CreateEntity().GetEntityHandle();

			world.get_or_emplace<Engine::HierarchyComponent>(ownerB).children = { ownerA };
			world.get_or_emplace<Engine::HierarchyComponent>(ownerA).parent = ownerB;
			world.get_or_emplace<Engine::HierarchyComponent>(ownerA).children = { animatorEntity };
			world.get_or_emplace<Engine::HierarchyComponent>(animatorEntity).parent = ownerA;
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(ownerB);
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(ownerA);
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(animatorEntity);

			auto& animator = world.emplace<Engine::AnimatorComponent>(animatorEntity);
			animator.currentClip = origClip;
			animator.currentTime = 0.3f;
			animator.isPlaying = true;
			world.emplace<Engine::SkinnedMeshRendererComponent>(animatorEntity).skeletonHandle = skeleton;
			world.emplace<Engine::ModelInstanceComponent>(animatorEntity).modelHandle = model;

			auto& timelineA = world.emplace<Engine::ActionTimelineComponent>(ownerA);
			timelineA.timelineAsset = asset;
			timelineA.Play();

			// 1) 자연 종료 후 원래 Animator 상태로 복원 + blendFromPose 설정 검증
			system->OnUpdate(world, { scene.get() }, 0.1f);
			passed &= Check(animator.timelineOverrideOwner == ownerA && animator.currentClip == actionClip &&
				!animator.isPlaying && timelineA.animatorOverrideEntity == animatorEntity,
				"Active timeline must acquire animator override ownership.");

			system->OnUpdate(world, { scene.get() }, 0.15f);
			system->OnUpdate(world, { scene.get() }, 0.016f);
			passed &= Check(animator.timelineOverrideOwner == entt::null && animator.currentClip == origClip &&
				std::abs(animator.currentTime - 0.3f) <= 1.0e-5f && animator.isPlaying &&
				animator.blendFromPose.size() == 1 && std::abs(animator.blendFromDuration - 0.1f) <= 1.0e-5f,
				"Natural timeline end must restore saved animator clip, time, playing state, and blend pose.");

			// 2) 오버라이드 도중 컴포넌트 제거 훅(OnActionTimelineComponentDestroy) 복원 검증
			animator.blendFromPose.clear();
			timelineA.Play();
			system->OnUpdate(world, { scene.get() }, 0.05f);
			passed &= Check(animator.timelineOverrideOwner == ownerA && animator.currentClip == actionClip,
				"Second playback must re-acquire animator override.");
			world.remove<Engine::ActionTimelineComponent>(ownerA);
			passed &= Check(animator.timelineOverrideOwner == entt::null && animator.currentClip == origClip &&
				std::abs(animator.currentTime - 0.3f) <= 1.0e-5f && animator.isPlaying,
				"Removing ActionTimelineComponent must immediately restore the overridden animator.");

			// 3) 다른 타임라인으로 소유권 인계 후 이전 소유자 제거 시 중복 복원 차단 검증
			auto& timelineA2 = world.emplace<Engine::ActionTimelineComponent>(ownerA);
			timelineA2.timelineAsset = asset;
			timelineA2.Play();
			system->OnUpdate(world, { scene.get() }, 0.05f);
			passed &= Check(animator.timelineOverrideOwner == ownerA,
				"ownerA must hold animator override before handoff.");

			auto& timelineB = world.emplace<Engine::ActionTimelineComponent>(ownerB);
			timelineB.timelineAsset = asset;
			timelineB.Play();
			system->OnUpdate(world, { scene.get() }, 0.05f);
			passed &= Check(animator.timelineOverrideOwner == ownerB && animator.timelineSavedClip == origClip &&
				timelineA2.animatorOverrideEntity == entt::null && timelineB.animatorOverrideEntity == animatorEntity,
				"ownerB must take over animator override while preserving the original saved clip.");

			world.remove<Engine::ActionTimelineComponent>(ownerA);
			passed &= Check(animator.timelineOverrideOwner == ownerB && animator.currentClip == actionClip &&
				!animator.isPlaying,
				"Destroying previous override owner must not overwrite active handoff owner.");

			system->OnUpdate(world, { scene.get() }, 0.2f);
			system->OnUpdate(world, { scene.get() }, 0.016f);
			passed &= Check(animator.timelineOverrideOwner == entt::null && animator.currentClip == origClip &&
				std::abs(animator.currentTime - 0.3f) <= 1.0e-5f && animator.isPlaying,
				"Ending the handoff timeline must restore the original animator state once.");
		}
		return passed;
	}

	bool CheckHeldVFXReleaseLifecycle()
	{
		ResourceManagerScope resources;
		if (!resources.Created) return Check(false, "Resource manager creation failed.");

		bool passed = true;
		{
			Engine::ActionTimelineCreateDesc timelineDesc;
			timelineDesc.Duration = 1.0f;
			auto asset = Engine::ResourceManager::Get().AddResource(
				L"TimelineHoldAsset", Engine::ActionTimelineAsset::Create(&timelineDesc));

			ScenePtr scene(Engine::Scene::Create());
			TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
			if (!asset.IsValid() || !scene || !system)
				return Check(false, "Held VFX release lifecycle setup failed.");

			scene->SetActive(true);
			auto& world = scene->GetRegistry();
			const auto owner = scene->CreateEntity().GetEntityHandle();
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(owner);
			auto& timeline = world.emplace<Engine::ActionTimelineComponent>(owner);
			timeline.timelineAsset = asset;
			timeline.Play();
			system->OnUpdate(world, { scene.get() }, 0.05f);

			const auto held1 = scene->CreateEntity().GetEntityHandle();
			auto& vfx1 = world.emplace<Engine::CompositeVFXComponent>(held1);
			vfx1.holdUntilRelease = true;
			vfx1.isPlaying = true;
			vfx1.isLooping = true;
			auto& hold1 = world.emplace<Engine::ActionVFXHoldComponent>(held1);
			hold1.ownerEntity = owner;
			hold1.playSerial = timeline.playSerial;
			hold1.releaseElapsed = 0.2f;

			// 일시정지 중에는 해제되지 않고 동기 일시정지만 반영된다.
			timeline.Pause();
			system->OnUpdate(world, { scene.get() }, 0.1f);
			passed &= Check(world.all_of<Engine::ActionVFXHoldComponent>(held1) && vfx1.timelinePaused && !vfx1.isDraining,
				"Paused timeline must pause held VFX without releasing it.");

			// 재개 후 releaseElapsed(0.2s)를 넘기면 해제(Release)되고 Hold 컴포넌트가 제거된다.
			timeline.Resume();
			system->OnUpdate(world, { scene.get() }, 0.2f);
			passed &= Check(!world.all_of<Engine::ActionVFXHoldComponent>(held1) && vfx1.isDraining && !vfx1.holdUntilRelease,
				"Passing releaseElapsed must release held VFX and remove ActionVFXHoldComponent.");

			// 소유 타임라인 컴포넌트 제거 시 지속 중이던 VFX도 즉시 해제된다.
			const auto held2 = scene->CreateEntity().GetEntityHandle();
			auto& vfx2 = world.emplace<Engine::CompositeVFXComponent>(held2);
			vfx2.holdUntilRelease = true;
			vfx2.isPlaying = true;
			auto& hold2 = world.emplace<Engine::ActionVFXHoldComponent>(held2);
			hold2.ownerEntity = owner;
			hold2.playSerial = timeline.playSerial;
			hold2.releaseElapsed = 10.0f;

			world.remove<Engine::ActionTimelineComponent>(owner);
			passed &= Check(!world.all_of<Engine::ActionVFXHoldComponent>(held2) && vfx2.isDraining && !vfx2.holdUntilRelease,
				"Destroying owning ActionTimelineComponent must release any remaining held VFX.");
		}
		return passed;
	}

	bool CheckEndPolicyDuration()
	{
		using Engine::ActionTimelineAsset;
		using Policy = Engine::ETimelineEndPolicy;
		bool passed = true;
		passed &= Check(ActionTimelineAsset::ResolvePlaybackDuration(Policy::Fixed, 3.0f, 1.2f, 0.4f) == 3.0f,
			"Fixed must end at the stored duration even when a clip and tracks end earlier.");
		passed &= Check(ActionTimelineAsset::ResolvePlaybackDuration(Policy::ClipLength, 3.0f, 1.2f, 0.4f) == 1.2f,
			"ClipLength must end at the clip length.");
		passed &= Check(ActionTimelineAsset::ResolvePlaybackDuration(Policy::ClipLength, 3.0f, 0.0f, 0.4f) == 3.0f,
			"ClipLength without a resolved clip must fall back to the stored duration.");
		passed &= Check(ActionTimelineAsset::ResolvePlaybackDuration(Policy::LastTrackEnd, 3.0f, 0.0f, 0.4f) == 0.4f,
			"LastTrackEnd without a clip must end at the last track item, not at the stored duration.");
		passed &= Check(ActionTimelineAsset::ResolvePlaybackDuration(Policy::LastTrackEnd, 3.0f, 1.2f, 0.4f) == 1.2f,
			"LastTrackEnd must wait for the clip when the clip ends after every track item.");
		passed &= Check(ActionTimelineAsset::ResolvePlaybackDuration(Policy::LastTrackEnd, 3.0f, 0.0f, 0.0f) ==
			ActionTimelineAsset::MinPlaybackDuration, "An empty LastTrackEnd timeline must still last the minimum duration.");

		Engine::TimelineNotifyTrack notifyTrack;
		Engine::AnimNotifyData instant;
		instant.TriggerTime = 0.3f;
		Engine::AnimNotifyData held;
		held.TriggerTime = 0.2f;
		held.Duration = 0.5f;
		notifyTrack.Notifies = { instant, held };
		Engine::TimelineCameraTrack shot;
		shot.StartTime = 0.1f;
		shot.Duration = 0.4f;
		Engine::TimelineCameraCutSection cut;
		cut.StartTime = 0.0f;
		cut.EndTime = 0.6f;
		Engine::TimelineCameraSplineSection spline;
		spline.StartTime = 0.2f;
		spline.EndTime = 0.65f;
		const float lastEnd = ActionTimelineAsset::ComputeLastTrackEnd({ notifyTrack }, { shot }, { cut }, { spline });
		passed &= Check(std::abs(lastEnd - 0.7f) < 1.0e-5f, "The last track end must include a held notify's duration.");
		passed &= Check(ActionTimelineAsset::ComputeLastTrackEnd({}, {}, {}, {}) == 0.0f, "No track items must give a zero last track end.");
		return passed;
	}

	bool CheckEndPolicyPlaybackAndEndEvents()
	{
		ResourceManagerScope resources;
		if (!resources.Created) return Check(false, "Resource manager creation failed.");

		bool passed = true;
		ScenePtr scene(Engine::Scene::Create());
		TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
		if (!scene || !system) return Check(false, "Scene or ActionTimelineSystem creation failed.");
		scene->SetActive(true);

		// 새 타임라인 기본값과 같다: 편집 범위 3초, 클립 없음, 마지막 트랙 끝에서 종료.
		// HitboxOn(0.1s)을 끄는 노티파이가 없어도 세션이 끝나면 창이 닫혀야 한다. 마지막 항목은 0.4s의 이벤트다.
		Engine::ActionTimelineCreateDesc desc;
		desc.Duration = 3.0f;
		desc.EndPolicy = Engine::ETimelineEndPolicy::LastTrackEnd;
		Engine::TimelineNotifyTrack track;
		track.Kind = Engine::ETimelineNotifyTrackKind::Event;
		Engine::AnimNotifyData hitboxOn;
		hitboxOn.Name = "HitboxOn";
		hitboxOn.EventTag = "HitboxOn";
		hitboxOn.TriggerTime = 0.1f;
		hitboxOn.Type = Engine::EAnimNotifyType::CustomEvent;
		Engine::AnimNotifyData last;
		last.Name = "Recover";
		last.EventTag = "Recover";
		last.TriggerTime = 0.4f;
		last.Type = Engine::EAnimNotifyType::CustomEvent;
		track.Notifies = { hitboxOn, last };
		desc.NotifyTracks.push_back(track);
		auto asset = Engine::ResourceManager::Get().AddResource(L"TimelineEndPolicyAsset", Engine::ActionTimelineAsset::Create(&desc));
		if (!asset.IsValid()) return Check(false, "End policy timeline asset creation failed.");

		auto& world = scene->GetRegistry();
		const auto entity = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::WorldTransformComponent>(entity);
		world.emplace<Engine::FlagComponent>(entity);
		auto& timeline = world.emplace<Engine::ActionTimelineComponent>(entity);
		timeline.timelineAsset = asset;
		auto& hitbox = world.emplace<Engine::HitboxComponent>(entity);
		hitbox.active = false;

		std::vector<Engine::ActionTimelineEndEvent> ends;
		std::vector<std::string> tags;
		const auto endHandle = Engine::ActionTimelineEvents::SubscribeEnd([&ends](const Engine::ActionTimelineEndEvent& event) { ends.push_back(event); });
		const auto tagHandle = Engine::ActionTimelineEvents::Subscribe([&tags](const Engine::ActionTimelineEvent& event) { tags.push_back(event.eventTag); });

		// 1. 끝까지 재생: 3초가 아니라 0.4초에서 끝나고, 같은 틱에 마지막 노티파이 뒤 Completed가 온다.
		timeline.Play();
		const auto completedSerial = timeline.playSerial;
		system->OnUpdate(world, { scene.get() }, 0.2f);
#if BAM_WITH_GAMEPLAY_PACK
		passed &= Check(hitbox.active && timeline.isPlaying, "HitboxOn must open the window during playback.");
#else
		passed &= Check(timeline.isPlaying, "Timeline must still be playing at 0.2s.");
#endif
		system->OnUpdate(world, { scene.get() }, 0.3f);
		passed &= Check(!timeline.isPlaying && timeline.playbackCompleted && std::abs(timeline.currentTime - 0.4f) < 1.0e-5f,
			"A clip-less LastTrackEnd timeline must finish at its last track item instead of the 3 second editing range.");
		passed &= Check(!tags.empty() && tags.back() == "Recover", "The last notify must fire before the timeline ends.");
		passed &= Check(ends.size() == 1 && ends[0].reason == Engine::EActionTimelineEndReason::Completed && ends[0].playSerial == completedSerial,
			"Finishing must publish one Completed end event for the finished session.");
		passed &= Check(!hitbox.active, "Ending the session must close a hitbox window that no notify closed.");
		system->OnUpdate(world, { scene.get() }, 0.1f);
		passed &= Check(ends.size() == 1, "A finished session must not publish its end twice.");

		// 2. Stop: 열린 히트박스 창을 닫고 Stopped를 보낸다.
		timeline.Play();
		const auto stoppedSerial = timeline.playSerial;
		system->OnUpdate(world, { scene.get() }, 0.2f);
#if BAM_WITH_GAMEPLAY_PACK
		passed &= Check(hitbox.active, "HitboxOn must reopen the window in the next session.");
#endif
		timeline.Stop();
		system->OnUpdate(world, { scene.get() }, 0.1f);
		passed &= Check(ends.size() == 2 && ends[1].reason == Engine::EActionTimelineEndReason::Stopped && ends[1].playSerial == stoppedSerial,
			"Stop must publish Stopped for the stopped session.");
		passed &= Check(!hitbox.active, "Stop must close the open hitbox window.");

		// 3. 재생 중 다시 Play: 이전 세션은 Interrupted, 새 세션은 계속 재생된다.
		timeline.Play();
		const auto interruptedSerial = timeline.playSerial;
		system->OnUpdate(world, { scene.get() }, 0.05f);
		timeline.Play();
		system->OnUpdate(world, { scene.get() }, 0.05f);
		passed &= Check(ends.size() == 3 && ends[2].reason == Engine::EActionTimelineEndReason::Interrupted &&
			ends[2].playSerial == interruptedSerial && timeline.isPlaying,
			"Restarting during playback must publish Interrupted for the previous session and keep playing.");

		// 4. 일시정지는 종료가 아니다.
		timeline.Pause();
		system->OnUpdate(world, { scene.get() }, 0.05f);
		passed &= Check(ends.size() == 3, "Pause must not end the session.");

		Engine::ActionTimelineEvents::UnsubscribeEnd(endHandle);
		Engine::ActionTimelineEvents::Unsubscribe(tagHandle);
		return passed;
	}

#if BAM_WITH_GAMEPLAY_PACK
	bool CheckGameplayCombat()
	{
		bool passed = true;
		ScenePtr scene(Engine::Scene::Create());
		if (!scene)
			return Check(false, "Scene creation failed in CheckGameplayCombat.");

		scene->SetActive(true);
		auto& world = scene->GetRegistry();

		// 1. Attacker entity at (0, 0, 0) with active hitbox
		const auto attacker = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::TransformComponent>(attacker).position = Engine::vec3(0.0f);
		world.emplace<Engine::FlagComponent>(attacker);
		auto& attackerHitbox = world.emplace<Engine::HitboxComponent>(attacker);
		attackerHitbox.damage = 25.0f;
		attackerHitbox.knockbackForce = 10.0f;
		attackerHitbox.fallbackRadius = 3.0f;
		attackerHitbox.teamTag = "PlayerTeam";
		attackerHitbox.active = true;

		// 2. Enemy entity at (1.5, 0, 0) with Health and RigidBody
		const auto enemy = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::TransformComponent>(enemy).position = Engine::vec3(1.5f, 0.0f, 0.0f);
		world.emplace<Engine::FlagComponent>(enemy);
		auto& enemyHealth = world.emplace<Engine::HealthComponent>(enemy);
		enemyHealth.maxHealth = 100.0f;
		enemyHealth.currentHealth = 100.0f;
		auto& enemyRb = world.emplace<Engine::RigidBodyComponent>(enemy);
		enemyRb.LinearVelocity = Engine::vec3(0.0f);

		// 3. Friendly entity at (-1.5, 0, 0) with Health and matching teamTag
		const auto ally = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::TransformComponent>(ally).position = Engine::vec3(-1.5f, 0.0f, 0.0f);
		world.emplace<Engine::FlagComponent>(ally);
		auto& allyHealth = world.emplace<Engine::HealthComponent>(ally);
		allyHealth.maxHealth = 100.0f;
		allyHealth.currentHealth = 100.0f;
		auto& allyHitbox = world.emplace<Engine::HitboxComponent>(ally);
		allyHitbox.teamTag = "PlayerTeam";
		allyHitbox.active = false;

		// Frame 1: active hitbox damages enemy once, skips friendly teamTag, applies knockback
		Engine::GameplayCombatSystem::ProcessSceneCombat(*scene, 0.016f);
		passed &= Check(enemyHealth.currentHealth == 75.0f, "Enemy must take 25 damage on first combat frame.");
		passed &= Check(allyHealth.currentHealth == 100.0f, "Friendly entity with matching teamTag must skip damage (no friendly fire).");
		passed &= Check(enemyRb.LinearVelocity.x > 0.0f, "Knockback must apply positive X linear velocity away from attacker.");
		passed &= Check(attackerHitbox.HasHit(enemy), "Attacker hitbox must record hit on enemy for deduplication.");

		// Frame 2: swing deduplication across multiple frames
		Engine::GameplayCombatSystem::ProcessSceneCombat(*scene, 0.016f);
		passed &= Check(enemyHealth.currentHealth == 75.0f, "Enemy must NOT take damage again in the same swing (swing deduplication).");

		// Reset swing: SetActive(false) -> SetActive(true) resets hit list
		attackerHitbox.SetActive(false);
		passed &= Check(attackerHitbox.hitEntitiesInSwing.empty(), "SetActive(false) must clear swing hits.");
		attackerHitbox.SetActive(true);
		passed &= Check(attackerHitbox.hitEntitiesInSwing.empty(), "SetActive(true) must clear swing hits.");

		// Frame 3: second swing damages enemy again
		Engine::GameplayCombatSystem::ProcessSceneCombat(*scene, 0.016f);
		passed &= Check(enemyHealth.currentHealth == 50.0f, "Enemy must take damage again on new swing after SetActive toggle.");

		// Destroy on hit test
		attackerHitbox.SetActive(false);
		const auto proj = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::TransformComponent>(proj).position = Engine::vec3(1.5f, 0.0f, 0.0f);
		world.emplace<Engine::FlagComponent>(proj);
		auto& projHitbox = world.emplace<Engine::HitboxComponent>(proj);
		projHitbox.damage = 10.0f;
		projHitbox.fallbackRadius = 2.0f;
		projHitbox.destroyOnHit = true;
		projHitbox.active = true;

		Engine::GameplayCombatSystem::ProcessSceneCombat(*scene, 0.016f);
		passed &= Check(enemyHealth.currentHealth == 40.0f, "Projectile must damage enemy.");
		passed &= Check(!projHitbox.active, "destroyOnHit hitbox must deactivate after dealing damage.");

		return passed;
	}

	bool CheckTimelineHitboxWindow()
	{
		ResourceManagerScope resources;
		if (!resources.Created) return Check(false, "Resource manager creation failed.");

		bool passed = true;
		ScenePtr scene(Engine::Scene::Create());
		TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
		if (!scene || !system)
			return Check(false, "Scene or ActionTimelineSystem creation failed.");

		scene->SetActive(true);

		// Create timeline asset with "HitboxOn" at 0.2s and "HitboxOff" at 0.6s
		Engine::ActionTimelineCreateDesc desc;
		desc.Duration = 1.0f;

		Engine::TimelineNotifyTrack notifyTrack;
		notifyTrack.TrackName = "Combat Track";
		notifyTrack.Kind = Engine::ETimelineNotifyTrackKind::Event;

		Engine::AnimNotifyData notifyOn;
		notifyOn.Name = "HitboxOn";
		notifyOn.EventTag = "HitboxOn";
		notifyOn.TriggerTime = 0.2f;
		notifyOn.Type = Engine::EAnimNotifyType::CustomEvent;
		notifyTrack.Notifies.push_back(notifyOn);

		Engine::AnimNotifyData notifyOff;
		notifyOff.Name = "HitboxOff";
		notifyOff.EventTag = "HitboxOff";
		notifyOff.TriggerTime = 0.6f;
		notifyOff.Type = Engine::EAnimNotifyType::CustomEvent;
		notifyTrack.Notifies.push_back(notifyOff);

		desc.NotifyTracks.push_back(notifyTrack);

		auto assetHandle = Engine::ResourceManager::Get().AddResource(
			L"TimelineHitboxWindowAsset", Engine::ActionTimelineAsset::Create(&desc));
		if (!assetHandle.IsValid())
			return Check(false, "ActionTimelineAsset creation failed.");

		auto& world = scene->GetRegistry();
		const auto entity = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::WorldTransformComponent>(entity);
		world.emplace<Engine::FlagComponent>(entity);

		auto& timeline = world.emplace<Engine::ActionTimelineComponent>(entity);
		timeline.timelineAsset = assetHandle;

		auto& hitbox = world.emplace<Engine::HitboxComponent>(entity);
		hitbox.active = false;
		hitbox.damage = 20.0f;

		timeline.Play();

		// Tick 1: dt = 0.1s -> currentTime = 0.1s (< 0.2s). Hitbox must still be inactive.
		system->OnUpdate(world, { scene.get() }, 0.1f);
		passed &= Check(!hitbox.active, "Hitbox must remain inactive before 0.2s HitboxOn notify.");

		// Tick 2: dt = 0.15s -> currentTime = 0.25s (> 0.2s). HitboxOn notify fires!
		system->OnUpdate(world, { scene.get() }, 0.15f);
		passed &= Check(hitbox.active, "Hitbox must be active after crossing 0.2s HitboxOn notify.");

		// Simulate a hit during active window
		hitbox.RecordHit(entity);
		passed &= Check(hitbox.HasHit(entity), "Hitbox should record hit during swing.");

		// Tick 3: dt = 0.4s -> currentTime = 0.65s (> 0.6s). HitboxOff notify fires!
		system->OnUpdate(world, { scene.get() }, 0.4f);
		passed &= Check(!hitbox.active, "Hitbox must be deactivated after crossing 0.6s HitboxOff notify.");
		passed &= Check(hitbox.hitEntitiesInSwing.empty(), "Hitbox swing hits must be cleared on deactivation.");

		return passed;
	}
#endif

	// 히트스톱·카메라 셰이크 노티파이: 교차 전에는 발동하지 않고, 교차하면 CombatEffectService가 활성화된다.
	bool CheckTimelineCombatEffectNotifies()
	{
		ResourceManagerScope resources;
		if (!resources.Created) return Check(false, "Resource manager creation failed.");

		ScenePtr scene(Engine::Scene::Create());
		TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
		if (!scene || !system)
			return Check(false, "Scene or ActionTimelineSystem creation failed.");
		scene->SetActive(true);

		Engine::ActionTimelineCreateDesc desc;
		desc.Duration = 1.0f;
		Engine::TimelineNotifyTrack track;
		track.TrackName = "Combat Effect Track";
		track.Kind = Engine::ETimelineNotifyTrackKind::Effect;

		Engine::AnimNotifyData hitstop;
		hitstop.Name = "Hitstop";
		hitstop.Type = Engine::EAnimNotifyType::Hitstop;
		hitstop.TriggerTime = 0.2f;
		hitstop.Duration = 0.1f;
		track.Notifies.push_back(hitstop);

		Engine::AnimNotifyData shake;
		shake.Name = "Shake";
		shake.Type = Engine::EAnimNotifyType::CameraShake;
		shake.TriggerTime = 0.6f;
		shake.Duration = 0.3f;
		shake.ShakeIntensity = 0.5f;
		track.Notifies.push_back(shake);
		desc.NotifyTracks.push_back(track);

		auto assetHandle = Engine::ResourceManager::Get().AddResource(L"TimelineCombatEffectAsset", Engine::ActionTimelineAsset::Create(&desc));
		if (!assetHandle.IsValid())
			return Check(false, "ActionTimelineAsset creation failed.");

		auto& world = scene->GetRegistry();
		const auto entity = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::WorldTransformComponent>(entity);
		world.emplace<Engine::FlagComponent>(entity);
		auto& timeline = world.emplace<Engine::ActionTimelineComponent>(entity);
		timeline.timelineAsset = assetHandle;

		bool passed = true;
		Engine::CombatEffectService::Reset();
		timeline.Play();

		system->OnUpdate(world, { scene.get() }, 0.1f); // 0.1s: 두 노티파이 모두 아직 지나지 않았다.
		passed &= Check(!Engine::CombatEffectService::IsHitstopActive() && !Engine::CombatEffectService::IsCameraShakeActive(), "Combat effects must not fire before their notify time.");

		system->OnUpdate(world, { scene.get() }, 0.15f); // 0.25s: 히트스톱만 지났다.
		passed &= Check(Engine::CombatEffectService::IsHitstopActive(), "Hitstop notify must trigger the hitstop after crossing 0.2s.");
		passed &= Check(!Engine::CombatEffectService::IsCameraShakeActive(), "Camera shake must not fire before 0.6s.");

		system->OnUpdate(world, { scene.get() }, 0.4f); // 0.65s: 카메라 셰이크가 지났다.
		passed &= Check(Engine::CombatEffectService::IsCameraShakeActive(), "Camera shake notify must trigger the shake after crossing 0.6s.");

		Engine::CombatEffectService::Reset();
		return passed;
	}

#if BAM_WITH_GAMEPLAY_PACK
	bool CheckInteractableQueries()
	{
		bool passed = true;
		ScenePtr scene(Engine::Scene::Create());
		if (!scene)
			return Check(false, "Scene creation failed in CheckInteractableQueries.");

		scene->SetActive(true);
		auto& world = scene->GetRegistry();

		// Object A at (2, 0, 0): Chest, range 3.0, oneShot = true
		const auto objA = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::TransformComponent>(objA).position = Engine::vec3(2.0f, 0.0f, 0.0f);
		world.emplace<Engine::FlagComponent>(objA);
		auto& intA = world.emplace<Engine::InteractableComponent>(objA);
		intA.interactRange = 3.0f;
		intA.interactTag = "Chest";
		intA.oneShot = true;

		// Object B at (5, 0, 0): NPC, range 2.0
		const auto objB = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::TransformComponent>(objB).position = Engine::vec3(5.0f, 0.0f, 0.0f);
		world.emplace<Engine::FlagComponent>(objB);
		auto& intB = world.emplace<Engine::InteractableComponent>(objB);
		intB.interactRange = 2.0f;
		intB.interactTag = "NPC";

		// From (0, 0, 0): nearest interactable is objA (dist 2.0 <= 3.0)
		const auto nearestFromOrigin = Engine::GameplayCombatSystem::FindNearestInteractable(*scene, Engine::vec3(0.0f));
		passed &= Check(nearestFromOrigin == objA, "FindNearestInteractable from origin must find objA.");

		// Tag filter "NPC" from origin (dist 5.0 > 2.0 range) -> none
		const auto npcFromOrigin = Engine::GameplayCombatSystem::FindNearestInteractable(*scene, Engine::vec3(0.0f), "NPC");
		passed &= Check(npcFromOrigin == entt::null, "NPC from origin is out of range, must return null.");

		// From (4.5, 0, 0): nearest NPC is objB (dist 0.5 <= 2.0)
		const auto npcNear = Engine::GameplayCombatSystem::FindNearestInteractable(*scene, Engine::vec3(4.5f, 0.0f, 0.0f), "NPC");
		passed &= Check(npcNear == objB, "FindNearestInteractable near objB with 'NPC' tag must find objB.");

		// TryInteractNearest on objA (oneShot): first interaction succeeds and marks consumed
		entt::entity interacted = entt::null;
		const bool firstInteract = Engine::GameplayCombatSystem::TryInteractNearest(*scene, Engine::vec3(0.0f), &interacted, "Chest");
		passed &= Check(firstInteract && interacted == objA, "First interaction on oneShot chest must succeed.");
		passed &= Check(intA.consumed, "OneShot chest must be consumed after interaction.");

		// Second interaction on oneShot chest must fail
		interacted = entt::null;
		const bool secondInteract = Engine::GameplayCombatSystem::TryInteractNearest(*scene, Engine::vec3(0.0f), &interacted, "Chest");
		passed &= Check(!secondInteract && interacted == entt::null, "Subsequent interaction on consumed oneShot chest must fail.");

		return passed;
	}

	struct SystemManagerScope
	{
		bool Created = static_cast<bool>(Engine::SystemManager::Create());
		~SystemManagerScope()
		{
			if (Created) Engine::SystemManager::Destroy();
		}
	};

	bool CheckRuntimeSystemManifestRegistersCombat()
	{
		if (!Check(Engine::SystemManager::IsGameplayUpdateAllowed() && !Engine::SystemManager::IsCreated(),
			"Standalone gameplay checks must not create a SystemManager."))
			return false;

		SystemManagerScope systems;
		if (!systems.Created)
			return Check(false, "SystemManager creation failed in CheckRuntimeSystemManifestRegistersCombat.");

		bool passed = true;
		auto& systemManager = Engine::SystemManager::Get();
		passed &= Check(Engine::SystemManager::IsGameplayUpdateAllowed(),
			"The initial All mask must allow gameplay before the first update.");
		entt::registry emptyWorld;
		systemManager.Update(emptyWorld, {}, 0.016f, 0);
		passed &= Check(!Engine::SystemManager::IsGameplayUpdateAllowed(),
			"An empty phase mask must block gameplay even without registered systems.");
		systemManager.Update(emptyWorld, {}, 0.016f);
		passed &= Check(Engine::SystemManager::IsGameplayUpdateAllowed(),
			"The default update must restore gameplay after an empty mask.");

		passed &= Check(Engine::RegisterCommonRuntimeSystems(systemManager) == Engine::EResult::Success,
			"RegisterCommonRuntimeSystems must succeed.");

		auto* registeredCombat = systemManager.GetSystem<Engine::GameplayCombatSystem>();
		passed &= Check(registeredCombat != nullptr,
			"RegisterCommonRuntimeSystems must register GameplayCombatSystem.");
		if (registeredCombat)
		{
			passed &= Check(systemManager.AddSystem<Engine::GameplayCombatSystem>() == registeredCombat,
				"Repeated registration must return the existing system.");
			passed &= Check(registeredCombat->GetExecutionPhases() == static_cast<Engine::uint8>(Engine::ESystemPhase::Gameplay),
				"GameplayCombatSystem must execute in ESystemPhase::Gameplay.");
		}

		// 페이즈 마스크 가드 검증: 다른 시스템 싱글톤 의존성을 피하기 위해 GameplayCombatSystem만 단독 유지한다.
		systemManager.ClearSystems();
		passed &= Check(systemManager.GetSystem<Engine::GameplayCombatSystem>() == nullptr,
			"ClearSystems must remove the system lookup before registration resumes.");
		auto* isolatedCombat = systemManager.AddSystem<Engine::GameplayCombatSystem>();
		ScenePtr scene(Engine::Scene::Create());
		if (!isolatedCombat || !scene)
			return Check(false, "Failed to setup isolated GameplayCombatSystem phase guard check.");

		scene->SetActive(true);
		auto& world = scene->GetRegistry();

		const auto attacker = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::TransformComponent>(attacker).position = Engine::vec3(0.0f);
		world.emplace<Engine::FlagComponent>(attacker);
		auto& hitbox = world.emplace<Engine::HitboxComponent>(attacker);
		hitbox.damage = 25.0f;
		hitbox.fallbackRadius = 3.0f;
		hitbox.active = true;

		const auto enemy = scene->CreateEntity().GetEntityHandle();
		world.emplace<Engine::TransformComponent>(enemy).position = Engine::vec3(1.0f, 0.0f, 0.0f);
		world.emplace<Engine::FlagComponent>(enemy);
		auto& health = world.emplace<Engine::HealthComponent>(enemy);
		health.maxHealth = 100.0f;
		health.currentHealth = 100.0f;

		// Presentation 전용 페이즈에서는 전투가 실행되지 않아야 한다.
		systemManager.Update(world, { scene.get() }, 0.016f, static_cast<Engine::uint8>(Engine::ESystemPhase::Presentation));
		passed &= Check(health.currentHealth == 100.0f,
			"GameplayCombatSystem must not apply damage during Presentation-only phase.");

		// OnUpdate 직접 호출 시에도 SystemManager의 마지막 페이즈 마스크에 Gameplay가 없으면 차단된다.
		isolatedCombat->OnUpdate(world, { scene.get() }, 0.016f);
		passed &= Check(health.currentHealth == 100.0f,
			"GameplayCombatSystem::OnUpdate must honor SystemManager Gameplay phase mask.");

		// Gameplay 페이즈에서는 정상적으로 피해를 적용한다.
		systemManager.Update(world, { scene.get() }, 0.016f, static_cast<Engine::uint8>(Engine::ESystemPhase::Gameplay));
		passed &= Check(health.currentHealth == 75.0f,
			"GameplayCombatSystem must apply damage during Gameplay phase.");

		return passed;
	}
#endif

	bool CheckCameraCutTrackAndRestore()
	{
		ResourceManagerScope resources;
		if (!resources.Created) return Check(false, "Resource manager creation failed.");

		bool passed = true;
		{
			Engine::TimelineCameraCutSection cut;
			cut.TrackName = "BossIntroCut";
			cut.IsActive = true;
			cut.StartTime = 0.0f;
			cut.EndTime = 0.6f;
			cut.TargetCameraName = "CutCam";
			cut.LocalPositionOffset = Engine::vec3(0.0f, 1.0f, 2.0f);
			cut.LocalEulerRotationOffset = Engine::vec3(0.0f, 0.0f, 0.0f);
			cut.TargetFOV = 35.0f;
			cut.BlendInDuration = 0.2f;

			Engine::ActionTimelineCreateDesc desc;
			desc.Duration = 0.6f;
			desc.CameraCutTracks.push_back(cut);
			auto asset = Engine::ResourceManager::Get().AddResource(
				L"TimelineCameraCutAsset", Engine::ActionTimelineAsset::Create(&desc));

			ScenePtr scene(Engine::Scene::Create());
			TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
			if (!asset.IsValid() || !scene || !system)
				return Check(false, "Camera cut test setup failed.");

			scene->SetActive(true);
			auto& world = scene->GetRegistry();

			// 1) 원래 메인 카메라
			const auto mainCamEntity = scene->CreateEntity().GetEntityHandle();
			world.get_or_emplace<Engine::NameComponent>(mainCamEntity).name = L"MainCam";
			auto& mainTrans = world.get_or_emplace<Engine::TransformComponent>(mainCamEntity);
			auto& mainWorld = world.get_or_emplace<Engine::WorldTransformComponent>(mainCamEntity);
			(void)mainTrans.SetLocalPosition(Engine::vec3(0.0f, 2.0f, -5.0f));
			(void)mainTrans.SetEulerRotation(Engine::vec3(0.0f, 0.0f, 0.0f));
			(void)Engine::TransformSystem::UpdateRootWorld(mainTrans, mainWorld);
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(mainCamEntity);
			auto& mainCam = world.emplace<Engine::CameraComponent>(mainCamEntity);
			mainCam.FOV = 60.0f;
			mainCam.IsMainCamera = true;

			// 2) 시네마틱 컷 타깃 카메라
			const auto cutCamEntity = scene->CreateEntity().GetEntityHandle();
			world.get_or_emplace<Engine::NameComponent>(cutCamEntity).name = L"CutCam";
			auto& cutTrans = world.get_or_emplace<Engine::TransformComponent>(cutCamEntity);
			auto& cutWorld = world.get_or_emplace<Engine::WorldTransformComponent>(cutCamEntity);
			const Engine::vec3 cutBasePos(10.0f, 4.0f, 5.0f);
			const Engine::vec3 cutBaseEuler(0.0f, 90.0f, 0.0f);
			(void)cutTrans.SetLocalPosition(cutBasePos);
			(void)cutTrans.SetEulerRotation(cutBaseEuler);
			(void)Engine::TransformSystem::UpdateRootWorld(cutTrans, cutWorld);
			const Engine::quat cutBaseRot = cutTrans.rotation;
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(cutCamEntity);
			auto& cutCam = world.emplace<Engine::CameraComponent>(cutCamEntity);
			cutCam.FOV = 45.0f;
			cutCam.IsMainCamera = false;

			const Engine::vec3 expectedTargetPos = cutBasePos + cutBaseRot * cut.LocalPositionOffset;

			// 3) 타임라인 소유자
			const auto owner = scene->CreateEntity().GetEntityHandle();
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(owner);
			auto& timeline = world.emplace<Engine::ActionTimelineComponent>(owner);
			timeline.timelineAsset = asset;
			timeline.Play();

			// 틱 1: t = 0.1s (BlendInDuration 0.2s의 50% 지점)
			system->OnUpdate(world, { scene.get() }, 0.1f);
			const Engine::vec3 expectedMidPos = glm::mix(Engine::vec3(0.0f, 2.0f, -5.0f), expectedTargetPos, 0.5f);
			passed &= Check(cutCam.IsMainCamera && !mainCam.IsMainCamera,
				"Camera Cut section must switch IsMainCamera to the target camera.");
			passed &= Check(glm::distance(cutTrans.position, expectedMidPos) <= 1.0e-3f,
				"Camera Cut must blend position midway during BlendInDuration.");
			passed &= Check(std::abs(cutCam.FOV - 47.5f) <= 1.0e-3f,
				"Camera Cut must blend FOV midway from previous main camera FOV to TargetFOV.");

			// 틱 2: t = 0.25s (BlendIn 완료)
			system->OnUpdate(world, { scene.get() }, 0.15f);
			passed &= Check(glm::distance(cutTrans.position, expectedTargetPos) <= 1.0e-3f,
				"Camera Cut must reach target offset position after BlendInDuration.");
			passed &= Check(std::abs(cutCam.FOV - 35.0f) <= 1.0e-3f,
				"Camera Cut must reach TargetFOV after BlendInDuration.");

			// 4) 중도 취소(Stop) 후 원래 카메라 상태 무손실 복원 검증
			timeline.Stop();
			system->OnUpdate(world, { scene.get() }, 0.016f);
			passed &= Check(mainCam.IsMainCamera && !cutCam.IsMainCamera,
				"Stopping timeline must restore original IsMainCamera flags.");
			passed &= Check(std::abs(mainCam.FOV - 60.0f) <= 1.0e-4f && std::abs(cutCam.FOV - 45.0f) <= 1.0e-4f,
				"Stopping timeline must restore original FOV on both cameras.");
			passed &= Check(glm::distance(mainTrans.position, Engine::vec3(0.0f, 2.0f, -5.0f)) <= 1.0e-4f &&
				glm::distance(cutTrans.position, cutBasePos) <= 1.0e-4f,
				"Stopping timeline must restore original camera positions.");

			// 5) 자연 종료 후 무손실 복원 검증
			timeline.Play();
			system->OnUpdate(world, { scene.get() }, 0.25f);
			passed &= Check(cutCam.IsMainCamera && std::abs(cutCam.FOV - 35.0f) <= 1.0e-3f,
				"Replaying timeline must re-apply Camera Cut.");
			system->OnUpdate(world, { scene.get() }, 0.4f);
			passed &= Check(mainCam.IsMainCamera && !cutCam.IsMainCamera &&
				std::abs(mainCam.FOV - 60.0f) <= 1.0e-4f && std::abs(cutCam.FOV - 45.0f) <= 1.0e-4f &&
				glm::distance(cutTrans.position, cutBasePos) <= 1.0e-4f,
				"Natural timeline end must restore original camera states losslessly.");

			// 6) 컴포넌트 제거(OnActionTimelineComponentDestroy) 시 즉시 복원 검증
			timeline.Play();
			system->OnUpdate(world, { scene.get() }, 0.25f);
			passed &= Check(cutCam.IsMainCamera, "Third playback must switch to CutCam before removal.");
			world.remove<Engine::ActionTimelineComponent>(owner);
			passed &= Check(mainCam.IsMainCamera && !cutCam.IsMainCamera &&
				std::abs(cutCam.FOV - 45.0f) <= 1.0e-4f &&
				glm::distance(cutTrans.position, cutBasePos) <= 1.0e-4f,
				"Removing ActionTimelineComponent must immediately restore camera states.");
		}
		return passed;
	}

	bool CheckCameraSplinePathAndLookAt()
	{
		ResourceManagerScope resources;
		if (!resources.Created) return Check(false, "Resource manager creation failed.");

		bool passed = true;
		{
			Engine::TimelineCameraSplineSection lookAtSection;
			lookAtSection.TrackName = "SplineLookAt";
			lookAtSection.IsActive = true;
			lookAtSection.StartTime = 0.0f;
			lookAtSection.EndTime = 0.5f;
			lookAtSection.SplineEntityName = "CamSpline";
			lookAtSection.StartT = 0.0f;
			lookAtSection.EndT = 1.0f;
			lookAtSection.LookAtTargetName = "HeroTarget";
			lookAtSection.FollowTangent = false;
			lookAtSection.TargetFOV = 50.0f;

			Engine::TimelineCameraSplineSection tangentSection;
			tangentSection.TrackName = "SplineTangent";
			tangentSection.IsActive = true;
			tangentSection.StartTime = 0.5f;
			tangentSection.EndTime = 1.0f;
			tangentSection.SplineEntityName = "CamSpline";
			tangentSection.StartT = 0.0f;
			tangentSection.EndT = 1.0f;
			tangentSection.LookAtTargetName = "";
			tangentSection.FollowTangent = true;

			Engine::ActionTimelineCreateDesc desc;
			desc.Duration = 1.0f;
			desc.CameraSplineTracks.push_back(lookAtSection);
			desc.CameraSplineTracks.push_back(tangentSection);
			auto asset = Engine::ResourceManager::Get().AddResource(
				L"TimelineCameraSplineAsset", Engine::ActionTimelineAsset::Create(&desc));

			ScenePtr scene(Engine::Scene::Create());
			TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
			if (!asset.IsValid() || !scene || !system)
				return Check(false, "Camera spline test setup failed.");

			scene->SetActive(true);
			auto& world = scene->GetRegistry();

			// 메인 카메라
			const auto camEntity = scene->CreateEntity().GetEntityHandle();
			world.get_or_emplace<Engine::NameComponent>(camEntity).name = L"MainCam";
			auto& camTrans = world.get_or_emplace<Engine::TransformComponent>(camEntity);
			auto& camWorld = world.get_or_emplace<Engine::WorldTransformComponent>(camEntity);
			(void)camTrans.SetLocalPosition(Engine::vec3(0.0f));
			(void)camTrans.SetEulerRotation(Engine::vec3(0.0f));
			(void)Engine::TransformSystem::UpdateRootWorld(camTrans, camWorld);
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(camEntity);
			auto& cam = world.emplace<Engine::CameraComponent>(camEntity);
			cam.FOV = 60.0f;
			cam.IsMainCamera = true;

			// 스플라인 엔티티 (월드 오프셋 (1, 2, 3))
			const auto splineEntity = scene->CreateEntity().GetEntityHandle();
			world.get_or_emplace<Engine::NameComponent>(splineEntity).name = L"CamSpline";
			auto& splineTrans = world.get_or_emplace<Engine::TransformComponent>(splineEntity);
			auto& splineWorld = world.get_or_emplace<Engine::WorldTransformComponent>(splineEntity);
			(void)splineTrans.SetLocalPosition(Engine::vec3(1.0f, 2.0f, 3.0f));
			(void)Engine::TransformSystem::UpdateRootWorld(splineTrans, splineWorld);
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(splineEntity);
			auto& spline = world.emplace<Engine::SplineComponent>(splineEntity);
			spline.Closed = false;
			spline.Points = {
				Engine::SplinePoint{ Engine::vec3(0.0f, 0.0f, 0.0f), 0.0f },
				Engine::SplinePoint{ Engine::vec3(0.0f, 0.0f, 10.0f), 0.0f },
				Engine::SplinePoint{ Engine::vec3(10.0f, 0.0f, 10.0f), 0.0f }
			};

			// Look-At 타깃 엔티티
			const auto targetEntity = scene->CreateEntity().GetEntityHandle();
			world.get_or_emplace<Engine::NameComponent>(targetEntity).name = L"HeroTarget";
			auto& targetTrans = world.get_or_emplace<Engine::TransformComponent>(targetEntity);
			auto& targetWorld = world.get_or_emplace<Engine::WorldTransformComponent>(targetEntity);
			const Engine::vec3 heroWorldPos(5.0f, 2.0f, 8.0f);
			(void)targetTrans.SetLocalPosition(heroWorldPos);
			(void)Engine::TransformSystem::UpdateRootWorld(targetTrans, targetWorld);
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(targetEntity);

			// 기대 스플라인 샘플 (t = 0.5)
			const std::vector<Engine::vec3> ctrlPts = {
				Engine::vec3(0.0f, 0.0f, 0.0f),
				Engine::vec3(0.0f, 0.0f, 10.0f),
				Engine::vec3(10.0f, 0.0f, 10.0f)
			};
			Engine::SplineSample expectedSample{};
			passed &= Check(Engine::SplineCurve::Evaluate(ctrlPts, false, 0.5, expectedSample),
				"SplineCurve::Evaluate must succeed at t = 0.5.");
			const Engine::vec3 expectedWorldPos = Engine::vec3(1.0f, 2.0f, 3.0f) + expectedSample.Position;

			// 타임라인 재생
			const auto owner = scene->CreateEntity().GetEntityHandle();
			std::ignore = world.get_or_emplace<Engine::FlagComponent>(owner);
			auto& timeline = world.emplace<Engine::ActionTimelineComponent>(owner);
			timeline.timelineAsset = asset;
			timeline.Play();

			// 틱 1: t = 0.25s (섹션 1 중간 -> spline t = 0.5, HeroTarget 주시)
			system->OnUpdate(world, { scene.get() }, 0.25f);
			const Engine::vec3 expectedLookDir = glm::normalize(heroWorldPos - expectedWorldPos);
			const Engine::vec3 actualLookFwd = glm::normalize(camTrans.GetLocalForward());
			passed &= Check(glm::distance(camTrans.position, expectedWorldPos) <= 1.0e-3f,
				"Spline camera must move along the spline world path at t = 0.5.");
			passed &= Check(glm::dot(actualLookFwd, expectedLookDir) >= 0.999f,
				"Spline camera with LookAtTargetName must orient its forward (+Z) toward the target.");
			passed &= Check(std::abs(cam.FOV - 50.0f) <= 1.0e-3f,
				"Spline camera must apply TargetFOV when specified.");

			// 틱 2: t = 0.75s (섹션 2 중간 -> spline t = 0.5, 접선 방향 바라보기)
			system->OnUpdate(world, { scene.get() }, 0.5f);
			const Engine::vec3 expectedTangentDir = glm::normalize(expectedSample.Tangent);
			const Engine::vec3 actualTangentFwd = glm::normalize(camTrans.GetLocalForward());
			passed &= Check(glm::distance(camTrans.position, expectedWorldPos) <= 1.0e-3f,
				"Second spline section must sample the spline path accurately.");
			passed &= Check(glm::dot(actualTangentFwd, expectedTangentDir) >= 0.999f,
				"Spline camera with FollowTangent must orient its forward (+Z) along the spline tangent.");

			// 틱 3: t = 1.05s -> 자연 종료 시 원래 위치·회전·FOV 복원
			system->OnUpdate(world, { scene.get() }, 0.3f);
			passed &= Check(glm::distance(camTrans.position, Engine::vec3(0.0f)) <= 1.0e-4f &&
				std::abs(cam.FOV - 60.0f) <= 1.0e-4f &&
				glm::dot(glm::normalize(camTrans.GetLocalForward()), Engine::vec3(0.0f, 0.0f, 1.0f)) >= 0.999f,
				"Ending spline camera timeline must restore original camera transform and FOV.");
		}
		return passed;
	}

	bool CheckCameraSequencerArchiveBackwardCompatibility()
	{
		struct ReflectionScope
		{
			bool Created = Engine::ReflectionRegistry::Create() != nullptr;
			~ReflectionScope()
			{
				if (Created) Engine::ReflectionRegistry::Destroy();
			}
		};

		ReflectionScope reflection;
		ResourceManagerScope resources;
		if (!reflection.Created || !resources.Created)
			return Check(false, "ReflectionRegistry or ResourceManager creation failed.");

		bool passed = true;
		{
			Engine::ActionTimelineCreateDesc desc;
			desc.Duration = 2.0f;
			desc.EndPolicy = Engine::ETimelineEndPolicy::LastTrackEnd;
			Engine::TimelineCameraCutSection cut;
			cut.TrackName = "IntroCut";
			cut.StartTime = 0.1f;
			cut.EndTime = 0.9f;
			cut.TargetCameraName = "CutCam";
			cut.LocalPositionOffset = Engine::vec3(1.0f, 2.0f, 3.0f);
			cut.TargetFOV = 42.0f;
			cut.BlendInDuration = 0.25f;
			desc.CameraCutTracks.push_back(cut);

			Engine::TimelineCameraSplineSection spline;
			spline.TrackName = "OrbitPath";
			spline.StartTime = 0.9f;
			spline.EndTime = 1.9f;
			spline.SplineEntityName = "OrbitSpline";
			spline.StartT = 0.2f;
			spline.EndT = 0.8f;
			spline.LookAtTargetName = "Boss";
			desc.CameraSplineTracks.push_back(spline);

			Engine::ActionTimelineCreateDesc emptyDesc;
			auto* srcAsset = Engine::ResourceManager::Get().AddResource(
				L"CamSeqArchiveSrc", Engine::ActionTimelineAsset::Create(&desc)).Get();
			auto* dstAsset = Engine::ResourceManager::Get().AddResource(
				L"CamSeqArchiveDst", Engine::ActionTimelineAsset::Create(&emptyDesc)).Get();
			if (!srcAsset || !dstAsset)
				return Check(false, "Failed to create ActionTimelineAsset for archive test.");

			archive::JsonArchive writeAr;
			std::string serialized;
			passed &= Check(static_cast<bool>(srcAsset->WriteArchive(writeAr)), "WriteArchive must succeed.");
			passed &= Check(static_cast<bool>(writeAr.ToJson(serialized)), "JsonArchive::ToJson must succeed.");

			archive::JsonArchive readAr;
			passed &= Check(static_cast<bool>(readAr.Parse(serialized)), "JsonArchive::Parse must succeed.");
			passed &= Check(static_cast<bool>(dstAsset->ReadArchive(readAr)), "ReadArchive must succeed.");
			passed &= Check(dstAsset->GetCameraCutTracks().size() == 1 &&
				dstAsset->GetCameraCutTracks()[0] == cut,
				"CameraCutTracks must round-trip cleanly through JsonArchive.");
			passed &= Check(dstAsset->GetCameraSplineTracks().size() == 1 &&
				dstAsset->GetCameraSplineTracks()[0] == spline,
				"CameraSplineTracks must round-trip cleanly through JsonArchive.");
			passed &= Check(dstAsset->GetEndPolicy() == Engine::ETimelineEndPolicy::LastTrackEnd,
				"EndPolicy must round-trip cleanly through JsonArchive.");

			// 구버전 JSON(m_CameraCutTracks, m_CameraSplineTracks 누락) 하위 호환 로드 검증
			Engine::ActionTimelineCreateDesc legacyDesc;
			legacyDesc.Duration = 1.5f;
			legacyDesc.ClipName = "Idle";
			auto* legacySrc = Engine::ResourceManager::Get().AddResource(
				L"CamSeqLegacySrc", Engine::ActionTimelineAsset::Create(&legacyDesc)).Get();
			auto* legacyAsset = Engine::ResourceManager::Get().AddResource(
				L"CamSeqLegacyDst", Engine::ActionTimelineAsset::Create(&emptyDesc)).Get();
			if (!legacySrc || !legacyAsset)
				return Check(false, "Failed to create legacy ActionTimelineAsset.");

			archive::JsonArchive legacyWriteAr;
			std::string legacyJson;
			passed &= Check(static_cast<bool>(legacySrc->WriteArchive(legacyWriteAr)), "Legacy WriteArchive must succeed.");
			passed &= Check(static_cast<bool>(legacyWriteAr.ToJson(legacyJson)), "Legacy ToJson must succeed.");

			const auto replaceKey = [](std::string& doc, const std::string& from, const std::string& to)
			{
				const auto pos = doc.find(from);
				if (pos != std::string::npos)
					doc.replace(pos, from.size(), to);
			};
			replaceKey(legacyJson, "\"m_CameraCutTracks\"", "\"m_IgnoredLegacyCut\"");
			replaceKey(legacyJson, "\"m_CameraSplineTracks\"", "\"m_IgnoredLegacySpline\"");
			replaceKey(legacyJson, "\"m_EndPolicy\"", "\"m_IgnoredLegacyEndPolicy\"");

			archive::JsonArchive legacyReadAr;
			passed &= Check(static_cast<bool>(legacyReadAr.Parse(legacyJson)), "Legacy JSON parse must succeed.");
			passed &= Check(static_cast<bool>(legacyAsset->ReadArchive(legacyReadAr)),
				"Legacy ActionTimelineAsset without camera sequencer tracks must load without error.");
			passed &= Check(legacyAsset->GetCameraCutTracks().empty() &&
				legacyAsset->GetCameraSplineTracks().empty() &&
				std::abs(legacyAsset->GetDuration() - 1.5f) <= 1.0e-4f,
				"Legacy asset must default missing camera sequencer tracks to empty.");
			passed &= Check(legacyAsset->GetEndPolicy() == Engine::ETimelineEndPolicy::Fixed &&
				legacyAsset->ResolvePlaybackDuration(0.0f) == 1.5f,
				"A legacy asset without EndPolicy must keep ending at its stored duration.");
		}
		return passed;
	}

	bool CheckTimelineTimingWarpAndPlaybackRateCurve()
	{
		struct ReflectionScope
		{
			bool Created = Engine::ReflectionRegistry::Create() != nullptr;
			~ReflectionScope()
			{
				if (Created) Engine::ReflectionRegistry::Destroy();
			}
		};

		ReflectionScope reflection;
		ResourceManagerScope resources;
		if (!reflection.Created || !resources.Created)
			return Check(false, "ReflectionRegistry or ResourceManager creation failed in CheckTimelineTimingWarpAndPlaybackRateCurve.");

		bool passed = true;

		// 1) 구간 핀(Sections) 리타이밍 & BackIn 역주행 차단 검증
		Engine::TimelineClipTimingWarp warp;
		warp.Mode = Engine::ETimelineWarpMode::Sections;
		warp.AllowReverse = false;
		warp.Pins = {
			Engine::TimelineTimingPin{ 0.0f, 0.0f, Engine::EEasingType::BackIn },
			Engine::TimelineTimingPin{ 0.6f, 0.3f, Engine::EEasingType::Linear },
			Engine::TimelineTimingPin{ 0.8f, 0.8f, Engine::EEasingType::CubicOut },
			Engine::TimelineTimingPin{ 1.2f, 1.0f, Engine::EEasingType::Linear }
		};
		Engine::NormalizeClipTimingWarp(warp, 1.2f, 1.0f);

		float prevSample = 0.0f;
		for (int step = 0; step <= 60; ++step)
		{
			const float t = 1.2f * (static_cast<float>(step) / 60.0f);
			const float sample = Engine::EvaluateClipSampleTime(warp, t, 1.2f, 1.0f);
			if (sample + 1.0e-5f < prevSample)
			{
				passed &= Check(false, "AllowReverse=false must prevent BackIn from moving clip sample time backward.");
				break;
			}
			prevSample = sample;
		}
		passed &= Check(std::abs(Engine::EvaluateClipSampleTime(warp, 0.6f, 1.2f, 1.0f) - 0.3f) <= 1.0e-4f,
			"Pin boundary at t=0.6s must map to clip time 0.3s.");
		passed &= Check(std::abs(Engine::EvaluateClipSampleTime(warp, 0.7f, 1.2f, 1.0f) - 0.55f) <= 1.0e-4f,
			"Linear strike section midpoint at t=0.7s must map to clip time 0.55s.");
		passed &= Check(std::abs(Engine::ActionTimelineAsset::ResolveEffectiveClipDuration(1.0f, warp) - 1.2f) <= 1.0e-4f,
			"End pin mapping clip end 1.0s -> 1.2s must resolve effective clip duration to 1.2s.");

		// 2) 구간 핀 -> CustomCurve 베이킹 일치성 및 노티파이 연동 리플 보정 검증
		Engine::TimelineClipTimingWarp bakedWarp = warp;
		bakedWarp.CustomCurve = Engine::BakeSectionsToCustomCurve(warp, 1.2f, 1.0f, 9);
		bakedWarp.Mode = Engine::ETimelineWarpMode::CustomCurve;
		passed &= Check(std::abs(Engine::EvaluateClipSampleTime(bakedWarp, 0.6f, 1.2f, 1.0f) - 0.3f) <= 1.0e-2f &&
			std::abs(Engine::EvaluateClipSampleTime(bakedWarp, 0.8f, 1.2f, 1.0f) - 0.8f) <= 1.0e-2f,
			"Baked CustomCurve must preserve pinned clip sample anchors.");

		const float rippledLeft = Engine::RemapNotifyTimeForTimingPinMove(0.2f, 0.4f, 0.6f, 0.0f, 1.0f);
		const float rippledRight = Engine::RemapNotifyTimeForTimingPinMove(0.7f, 0.4f, 0.6f, 0.0f, 1.0f);
		const float untouchedOutside = Engine::RemapNotifyTimeForTimingPinMove(1.15f, 0.4f, 0.6f, 0.0f, 1.0f);
		passed &= Check(std::abs(rippledLeft - 0.3f) <= 1.0e-4f && std::abs(rippledRight - 0.8f) <= 1.0e-4f &&
			std::abs(untouchedOutside - 1.15f) <= 1.0e-4f,
			"RemapNotifyTimeForTimingPinMove must proportionally scale adjacent notify intervals only.");

		// 3) PlaybackRate 0.0 클램프(0.01 하한) 데드락 방지 + 노티파이 1회 발화 불변성 검증
		Engine::TimelineFloatCurveTrack zeroRateTrack;
		zeroRateTrack.TrackName = "HitstopSlow";
		zeroRateTrack.Target = Engine::ETimelineCurveTarget::PlaybackRate;
		zeroRateTrack.Curve = Engine::FloatCurve::CreateConstant(0.0f);
		const std::vector<Engine::TimelineFloatCurveTrack> zeroTracks = { zeroRateTrack };
		passed &= Check(std::abs(Engine::EvaluateTimelinePlaybackRateScale(zeroTracks, 0.1f) - Engine::MinTimelinePlaybackRate) <= 1.0e-6f,
			"Zero playback rate curve must clamp to MinTimelinePlaybackRate (0.01) to prevent infinite stall.");

		Engine::ActionTimelineCreateDesc desc;
		desc.Duration = 0.2f;
		desc.ClipTimingWarp = warp;
		Engine::TimelineFloatCurveTrack fastRateTrack;
		fastRateTrack.TrackName = "DoubleSpeed";
		fastRateTrack.Target = Engine::ETimelineCurveTarget::PlaybackRate;
		fastRateTrack.Curve = Engine::FloatCurve::CreateConstant(2.0f);
		desc.CurveTracks.push_back(fastRateTrack);

		Engine::AnimNotifyData notify;
		notify.Name = "StrikeEvent";
		notify.Type = Engine::EAnimNotifyType::CustomEvent;
		notify.TriggerTime = 0.12f;
		desc.NotifyTracks.emplace_back().Notifies.push_back(notify);

		auto assetHandle = Engine::ResourceManager::Get().AddResource(
			L"TimelineTimingWarpRuntimeAsset", Engine::ActionTimelineAsset::Create(&desc));
		ScenePtr scene(Engine::Scene::Create());
		TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
		if (!assetHandle.IsValid() || !scene || !system)
			return Check(false, "Runtime timing warp test setup failed.");

		scene->SetActive(true);
		auto& world = scene->GetRegistry();
		const auto owner = scene->CreateEntity().GetEntityHandle();
		std::ignore = world.get_or_emplace<Engine::FlagComponent>(owner);
		auto& timeline = world.emplace<Engine::ActionTimelineComponent>(owner);
		timeline.timelineAsset = assetHandle;
		int notifyCount = 0;
		timeline.RegisterNotifyCallback([&notifyCount](entt::entity, const Engine::AnimNotifyData&) { ++notifyCount; });
		timeline.Play();

		// 배속 2.0 커브 적용: dt=0.05s -> 타임라인 진행 0.10s (아직 0.12s 미도달)
		system->OnUpdate(world, { scene.get() }, 0.05f);
		passed &= Check(std::abs(timeline.currentTime - 0.10f) <= 1.0e-4f && notifyCount == 0,
			"PlaybackRate curve (2.0x) must advance timeline time by 2*dt without firing future notifies early.");

		// 다음 dt=0.06s -> 타임라인 진행 +0.12s -> 0.20s 종료, 0.12s 노티파이 정확히 1회 발화
		system->OnUpdate(world, { scene.get() }, 0.06f);
		passed &= Check(timeline.playbackCompleted && !timeline.isPlaying && notifyCount == 1,
			"Timeline with PlaybackRate curve and ClipTimingWarp must finish cleanly and fire notify exactly once.");

		// 4) JsonArchive 왕복 직렬화 및 구버전 JSON 하위 호환 검증
		Engine::ActionTimelineCreateDesc emptyDesc;
		auto* dstAsset = Engine::ResourceManager::Get().AddResource(
			L"TimelineTimingWarpArchiveDst", Engine::ActionTimelineAsset::Create(&emptyDesc)).Get();
		if (!dstAsset) return Check(false, "Failed to create destination ActionTimelineAsset.");

		archive::JsonArchive writeAr;
		std::string json;
		passed &= Check(static_cast<bool>(assetHandle.Get()->WriteArchive(writeAr)) && static_cast<bool>(writeAr.ToJson(json)),
			"WriteArchive with ClipTimingWarp and CurveTracks must succeed.");

		archive::JsonArchive readAr;
		passed &= Check(static_cast<bool>(readAr.Parse(json)) && static_cast<bool>(dstAsset->ReadArchive(readAr)),
			"ReadArchive with ClipTimingWarp and CurveTracks must succeed.");
		passed &= Check(dstAsset->GetClipTimingWarp() == warp && dstAsset->GetCurveTracks().size() == 1 &&
			dstAsset->GetCurveTracks()[0] == fastRateTrack,
			"ClipTimingWarp and CurveTracks must round-trip losslessly through JsonArchive.");

		auto replaceKey = [](std::string& doc, const std::string& from, const std::string& to)
		{
			const auto pos = doc.find(from);
			if (pos != std::string::npos) doc.replace(pos, from.size(), to);
		};
		replaceKey(json, "\"m_ClipTimingWarp\"", "\"m_LegacyIgnoredWarp\"");
		replaceKey(json, "\"m_CurveTracks\"", "\"m_LegacyIgnoredCurves\"");

		auto* legacyDst = Engine::ResourceManager::Get().AddResource(
			L"TimelineTimingWarpLegacyDst", Engine::ActionTimelineAsset::Create(&emptyDesc)).Get();
		archive::JsonArchive legacyReadAr;
		passed &= Check(legacyDst && static_cast<bool>(legacyReadAr.Parse(json)) && static_cast<bool>(legacyDst->ReadArchive(legacyReadAr)),
			"Legacy ActionTimelineAsset without m_ClipTimingWarp/m_CurveTracks must load cleanly.");
		if (legacyDst)
		{
			passed &= Check(legacyDst->GetClipTimingWarp().Mode == Engine::ETimelineWarpMode::None &&
				legacyDst->GetCurveTracks().empty(),
				"Missing timing warp fields must default to Mode::None and empty CurveTracks.");
		}

		return passed;
	}

	bool CheckTimelineExtendedCurveTargetsAndRestore()
	{
		ResourceManagerScope resources;
		if (!resources.Created) return Check(false, "Resource manager creation failed in CheckTimelineExtendedCurveTargetsAndRestore.");

		bool passed = true;

		Engine::ActionTimelineCreateDesc desc;
		desc.Duration = 0.4f;

		// 1) AnimatorLayerWeight 커브: 0.0s=0.2 -> 0.4s=1.0 선형
		Engine::TimelineFloatCurveTrack layerTrack;
		layerTrack.TrackName = "UpperBodyWeight";
		layerTrack.Target = Engine::ETimelineCurveTarget::AnimatorLayerWeight;
		layerTrack.TargetName = "UpperBody";
		layerTrack.Curve.keys = { Engine::CurveKey(0.0f, 0.2f), Engine::CurveKey(0.4f, 1.0f) };
		desc.CurveTracks.push_back(layerTrack);

		// 2) MorphTargetWeight 커브: "Angry" = 0.75 상수
		Engine::TimelineFloatCurveTrack morphTrack;
		morphTrack.TrackName = "AngryMorph";
		morphTrack.Target = Engine::ETimelineCurveTarget::MorphTargetWeight;
		morphTrack.TargetName = "Angry";
		morphTrack.Curve = Engine::FloatCurve::CreateConstant(0.75f);
		desc.CurveTracks.push_back(morphTrack);

		// 3) CameraFOVOffset 커브: -12.0도 오프셋 (누적되지 않고 60 -> 48 유지)
		Engine::TimelineFloatCurveTrack fovTrack;
		fovTrack.TrackName = "ZoomFOVOffset";
		fovTrack.Target = Engine::ETimelineCurveTarget::CameraFOVOffset;
		fovTrack.Curve = Engine::FloatCurve::CreateConstant(-12.0f);
		desc.CurveTracks.push_back(fovTrack);

		// 4) CameraShakeScale 커브: 0.0 배율 (CameraShake 노티파이 억제 검증)
		Engine::TimelineFloatCurveTrack shakeScaleTrack;
		shakeScaleTrack.TrackName = "MuteShake";
		shakeScaleTrack.Target = Engine::ETimelineCurveTarget::CameraShakeScale;
		shakeScaleTrack.Curve = Engine::FloatCurve::CreateConstant(0.0f);
		desc.CurveTracks.push_back(shakeScaleTrack);

		// 5) MaterialScalar 커브: CustomData.x = 0.9 및 Roughness = 0.85
		Engine::TimelineFloatCurveTrack customDataTrack;
		customDataTrack.TrackName = "GlowCustomX";
		customDataTrack.Target = Engine::ETimelineCurveTarget::MaterialScalar;
		customDataTrack.TargetName = "CustomData.x";
		customDataTrack.Curve = Engine::FloatCurve::CreateConstant(0.9f);
		desc.CurveTracks.push_back(customDataTrack);

		Engine::TimelineFloatCurveTrack roughnessTrack;
		roughnessTrack.TrackName = "WetRoughness";
		roughnessTrack.Target = Engine::ETimelineCurveTarget::MaterialScalar;
		roughnessTrack.TargetName = "Roughness";
		roughnessTrack.Curve = Engine::FloatCurve::CreateConstant(0.85f);
		desc.CurveTracks.push_back(roughnessTrack);

		Engine::AnimNotifyData shakeNotify;
		shakeNotify.Name = "MutedShake";
		shakeNotify.Type = Engine::EAnimNotifyType::CameraShake;
		shakeNotify.TriggerTime = 0.1f;
		shakeNotify.Duration = 0.2f;
		shakeNotify.ShakeIntensity = 0.6f;
		desc.NotifyTracks.emplace_back().Notifies.push_back(shakeNotify);

		auto asset = Engine::ResourceManager::Get().AddResource(
			L"TimelineExtendedCurveTargetsAsset", Engine::ActionTimelineAsset::Create(&desc));
		ScenePtr scene(Engine::Scene::Create());
		TimelineSystemPtr system(Engine::ActionTimelineSystem::Create());
		if (!asset.IsValid() || !scene || !system)
			return Check(false, "Extended curve targets test setup failed.");

		scene->SetActive(true);
		auto& world = scene->GetRegistry();

		const auto camEntity = scene->CreateEntity().GetEntityHandle();
		std::ignore = world.get_or_emplace<Engine::FlagComponent>(camEntity);
		auto& cam = world.emplace<Engine::CameraComponent>(camEntity);
		cam.FOV = 60.0f;
		cam.IsMainCamera = true;

		const auto owner = scene->CreateEntity().GetEntityHandle();
		std::ignore = world.get_or_emplace<Engine::FlagComponent>(owner);
		auto& animator = world.emplace<Engine::AnimatorComponent>(owner);
		Engine::AnimatorLayer upperLayer;
		upperLayer.name = "UpperBody";
		upperLayer.weight = 0.35f;
		animator.layers.push_back(upperLayer);

		auto& skinned = world.emplace<Engine::SkinnedMeshRendererComponent>(owner);
		skinned.SetMorphWeight("Angry", 0.1f);
		skinned.temporaryEffect.isActive = false;

		auto& staticMesh = world.emplace<Engine::StaticMeshRendererComponent>(owner);
		staticMesh.customData = Engine::vec4(0.25f, 0.5f, 0.75f, 1.0f);

		auto& timeline = world.emplace<Engine::ActionTimelineComponent>(owner);
		timeline.timelineAsset = asset;
		Engine::CombatEffectService::Reset();
		timeline.Play();

		// 틱 1: t = 0.2s (중간 지점: UpperBody 가중치 = 0.6, FOV = 48, 누적 오차 없음, 셰이크 배율 0으로 억제)
		system->OnUpdate(world, { scene.get() }, 0.2f);
		passed &= Check(std::abs(animator.layers[0].weight - 0.6f) <= 1.0e-3f,
			"AnimatorLayerWeight curve must evaluate to 0.6 at midpoint t=0.2s.");
		passed &= Check(std::abs(skinned.GetMorphWeight("Angry") - 0.75f) <= 1.0e-3f &&
			std::abs(animator.evaluatedMorphWeights["Angry"] - 0.75f) <= 1.0e-3f,
			"MorphTargetWeight curve must update both SkinnedMeshRendererComponent and AnimatorComponent.");
		passed &= Check(std::abs(cam.FOV - 48.0f) <= 1.0e-3f,
			"CameraFOVOffset curve (-12 deg) must offset main camera FOV from 60 to 48.");
		passed &= Check(!Engine::CombatEffectService::IsCameraShakeActive(),
			"CameraShakeScale curve at 0.0 must suppress CameraShake notify firing.");
		passed &= Check(std::abs(staticMesh.customData.x - 0.9f) <= 1.0e-3f &&
			skinned.temporaryEffect.isActive && skinned.temporaryEffect.parameterOverride.roughness.has_value() &&
			std::abs(*skinned.temporaryEffect.parameterOverride.roughness - 0.85f) <= 1.0e-3f,
			"MaterialScalar curves must drive StaticMesh customData and SkinnedMesh temporaryEffect.");

		// 틱 2: t = 0.3s (2프레임 연속 평가 시에도 CameraFOVOffset이 누적되지 않고 48.0 유지)
		system->OnUpdate(world, { scene.get() }, 0.1f);
		passed &= Check(std::abs(cam.FOV - 48.0f) <= 1.0e-3f,
			"CameraFOVOffset curve must not accumulate drift across consecutive ticks.");

		// 중도 Stop() 시 모든 원본 상태 무손실 복원 검증
		timeline.Stop();
		system->OnUpdate(world, { scene.get() }, 0.016f);
		passed &= Check(std::abs(animator.layers[0].weight - 0.35f) <= 1.0e-4f &&
			std::abs(skinned.GetMorphWeight("Angry") - 0.1f) <= 1.0e-4f &&
			std::abs(cam.FOV - 60.0f) <= 1.0e-4f &&
			std::abs(staticMesh.customData.x - 0.25f) <= 1.0e-4f &&
			!skinned.temporaryEffect.isActive && !skinned.temporaryEffect.parameterOverride.roughness.has_value(),
			"Stopping timeline must restore original layer weight, morph weight, camera FOV, and material scalars.");

		// 재시작 후 자연 종료(Completed) 시에도 동일하게 무손실 복원 검증
		timeline.Play();
		system->OnUpdate(world, { scene.get() }, 0.2f);
		passed &= Check(std::abs(cam.FOV - 48.0f) <= 1.0e-3f && std::abs(staticMesh.customData.x - 0.9f) <= 1.0e-3f,
			"Replaying timeline must re-apply extended curve target overrides.");
		system->OnUpdate(world, { scene.get() }, 0.25f);
		passed &= Check(timeline.playbackCompleted &&
			std::abs(animator.layers[0].weight - 0.35f) <= 1.0e-4f &&
			std::abs(skinned.GetMorphWeight("Angry") - 0.1f) <= 1.0e-4f &&
			std::abs(cam.FOV - 60.0f) <= 1.0e-4f &&
			std::abs(staticMesh.customData.x - 0.25f) <= 1.0e-4f &&
			!skinned.temporaryEffect.isActive,
			"Natural timeline completion must restore all extended curve target states losslessly.");

		Engine::CombatEffectService::Reset();
		return passed;
	}
}

int main()
{
	bool passed = true;
	const auto firstTick = Engine::AdvanceActionTimeline(0.0f, 0.1f, 1.0f, false, true);
	passed &= Check(CountCrossings(firstTick, 0.0f) == 1, "The initial zero-time notify must fire once.");
	passed &= Check(CountCrossings(firstTick, 0.1f) == 1, "The end of the first interval must be included.");

	const auto boundaryNextTick = Engine::AdvanceActionTimeline(firstTick.CurrentTime, 0.1f, 1.0f, false, false);
	passed &= Check(CountCrossings(boundaryNextTick, 0.1f) == 0, "A notify on the previous interval boundary must not fire twice.");
	passed &= Check(CountCrossings(boundaryNextTick, 0.2f) == 1, "The end of the next interval must be included.");

	const auto resumed = Engine::AdvanceActionTimeline(firstTick.CurrentTime, 0.1f, 1.0f, false, false);
	passed &= Check(CountCrossings(resumed, 0.0f) == 0, "Resume must not re-fire the start notify.");
	const auto paused = Engine::AdvanceActionTimeline(firstTick.CurrentTime, 0.0f, 1.0f, false, false);
	passed &= Check(CountCrossings(paused, 0.0f) == 0, "A paused step must not produce notify crossings.");

	const auto multipleLoops = Engine::AdvanceActionTimeline(0.8f, 2.4f, 1.0f, true, false);
	passed &= Check(multipleLoops.LoopCount == 3, "A multi-loop frame must report every crossed loop.");
	passed &= Check(std::abs(multipleLoops.CurrentTime - 0.2f) < 0.0001f, "A multi-loop frame must retain the wrapped remainder.");
	passed &= Check(CountCrossings(multipleLoops, 0.0f) == 3, "A zero-time notify must fire once at each crossed loop start.");

	const auto exactLoop = Engine::AdvanceActionTimeline(0.0f, 1.0f, 1.0f, true, false);
	passed &= Check(exactLoop.LoopCount == 1 && exactLoop.CurrentTime == 0.0f, "An exact loop boundary must wrap to zero.");
	passed &= Check(CountCrossings(exactLoop, 0.0f) == 1, "An exact loop boundary must include the new loop's zero-time notify.");

	const auto finish = Engine::AdvanceActionTimeline(0.9f, 0.2f, 1.0f, false, false);
	passed &= Check(finish.Finished && finish.CurrentTime == 1.0f, "A non-looping step must clamp and finish at the duration.");
	passed &= Check(CountCrossings(finish, 1.0f) == 1, "The final duration boundary must be included.");

	Engine::CompositeVFXComponent vfx;
	vfx.holdUntilRelease = true;
	vfx.particleRuntimes.resize(1);
	vfx.particleRuntimes[0].emitterInstances.resize(1);
	vfx.particleRuntimes[0].emitterInstances[0].particles.emplace_back();
	vfx.timelineTimeScale = 0.5f;
	vfx.SetTimelinePaused(true);
	vfx.Release();
	passed &= Check(vfx.isDraining && !vfx.isFinished && !vfx.holdUntilRelease, "Release must begin draining.");
	passed &= Check(!vfx.timelinePaused && vfx.timelineTimeScale == 1.0f, "Released effects must no longer follow the owner.");
	passed &= Check(vfx.particleRuntimes[0].emitterInstances[0].particles.size() == 1, "Release must preserve live particles.");
	vfx.Release();
	passed &= Check(vfx.particleRuntimes[0].emitterInstances[0].particles.size() == 1, "Release must be idempotent while draining.");

	{
		entt::registry world;
		const auto root = world.create();
		const auto disabled = world.create();
		const auto enabled = world.create();
		world.emplace<Engine::HierarchyComponent>(root).children = { disabled, enabled };
		world.emplace<Engine::AnimatorComponent>(disabled);
		world.emplace<Engine::AnimatorComponent>(enabled);
		Engine::detail::SetComponentEnabled<Engine::AnimatorComponent>(world, disabled, false);
		passed &= Check(Engine::FindAnimatorEntityInHierarchy(world, root) == enabled,
			"Animator search must skip disabled siblings and continue through the hierarchy.");
		Engine::detail::SetComponentEnabled<Engine::AnimatorComponent>(world, disabled, true);
		passed &= Check(Engine::FindAnimatorEntityInHierarchy(world, root) == disabled,
			"Re-enabling an Animator must restore its normal lookup priority.");
	}

	passed &= CheckParticleTimeline();
	passed &= CheckParticleNotifySpawnAndAutoDestroy();
	passed &= CheckCompositeNotifyResourceType();
	passed &= CheckParticleNotifyAssetPlayback();
	passed &= CheckAnimatorOverrideLifecycle();
	passed &= CheckCompactSocketAttachment();
	passed &= CheckHeldVFXReleaseLifecycle();
	passed &= CheckEndPolicyDuration();
	passed &= CheckEndPolicyPlaybackAndEndEvents();
#if BAM_WITH_GAMEPLAY_PACK
	passed &= CheckGameplayCombat();
	passed &= CheckTimelineHitboxWindow();
#endif
	passed &= CheckTimelineCombatEffectNotifies();
#if BAM_WITH_GAMEPLAY_PACK
	passed &= CheckInteractableQueries();
	passed &= CheckRuntimeSystemManifestRegistersCombat();
#endif
	passed &= CheckCameraCutTrackAndRestore();
	passed &= CheckCameraSplinePathAndLookAt();
	passed &= CheckCameraSequencerArchiveBackwardCompatibility();
	passed &= CheckTimelineTimingWarpAndPlaybackRateCurve();
	passed &= CheckTimelineExtendedCurveTargetsAndRestore();

	return passed ? 0 : 1;
}
