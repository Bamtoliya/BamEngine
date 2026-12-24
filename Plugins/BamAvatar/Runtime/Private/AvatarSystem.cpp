#include "AvatarSystem.h"
#include "Avatar2DRenderBridge.h"
#include "BlendshapePresetMap.h"
#include "IFacialMocapReceiver.h"
#include "SpringBoneAutoBuilder.h"

#include "AnimationEvaluator.h"
#include "AnimatorComponent.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "HierarchyComponent.h"
#include "Logger.h"
#include "MaterialInterface.h"
#include "PickingManager.h"
#include "RenderPass.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "RuntimeSystemRegistry.h"
#include "Scene.h"
#include "Skeleton.h"
#include "SkinnedMeshRendererComponent.h"
#include "ModelRendererComponent.h"
#include "Texture.h"
#include "Unicode.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <cmath>

namespace Engine
{
	namespace
	{
		void CollectSkinnedMeshesInSubtree(entt::registry& world, entt::entity root, std::vector<SkinnedMeshRendererComponent*>& out,
			std::vector<ModelRendererComponent*>* compact = nullptr)
		{
			if (!world.valid(root)) return;
			if (auto* sr = TryGetEnabledComponent<SkinnedMeshRendererComponent>(world, root))
				out.push_back(sr);
			if (compact)
				if (auto* renderer = TryGetEnabledComponent<ModelRendererComponent>(world, root))
					compact->push_back(renderer);
			if (const auto* hier = world.try_get<HierarchyComponent>(root))
			{
				for (entt::entity child : hier->children)
					CollectSkinnedMeshesInSubtree(world, child, out, compact);
			}
		}

		AnimatorComponent* FindAnimatorOnOrAbove(entt::registry& world, entt::entity entity)
		{
			entt::entity cur = entity;
			for (int depth = 0; depth < 32 && cur != entt::null && world.valid(cur); ++depth)
			{
				if (auto* anim = TryGetEnabledComponent<AnimatorComponent>(world, cur))
					return anim;
				const auto* hier = world.try_get<HierarchyComponent>(cur);
				if (!hier) break;
				cur = hier->parent;
			}
			return nullptr;
		}

		Avatar::ELipSyncBlendMode ToInternalLipSyncBlend(EAvatarLipSyncBlend mode)
		{
			switch (mode)
			{
			case EAvatarLipSyncBlend::Override: return Avatar::ELipSyncBlendMode::Override;
			case EAvatarLipSyncBlend::Additive: return Avatar::ELipSyncBlendMode::Additive;
			case EAvatarLipSyncBlend::Max:
			default: return Avatar::ELipSyncBlendMode::Max;
			}
		}

		// 코어 RuntimeSystemManifest에 직접 결합하지 않고 Rendering 슬롯에 자가 등록한다.
		const ScopedRuntimeSystemRegistrar s_AvatarSystemRegistrar([]()
		{
			RuntimeSystemRegistration reg;
			reg.Name = "AvatarSystem";
			reg.Owner = "com.bam.avatar";
			reg.Slot = ERuntimeSystemSlot::Rendering;
			reg.Priority = 0;
			reg.TargetMask = static_cast<uint8>(ERuntimeSystemTarget::All);
			reg.TypeIndex = std::type_index(typeid(AvatarSystem));
			reg.Factory = [](SystemManager& manager) -> bool
			{
				return manager.AddSystem<AvatarSystem>() != nullptr;
			};
			return reg;
		}());
	}

	AvatarSystem::~AvatarSystem()
	{
		Free();
	}

	EResult AvatarSystem::Initialize(void* arg)
	{
		(void)arg;
		return EResult::Success;
	}

	AvatarSystem* AvatarSystem::Create(void* arg)
	{
		auto* system = new AvatarSystem();
		if (system->Initialize(arg) != EResult::Success)
		{
			system->Free();
			delete system;
			return nullptr;
		}
		return system;
	}

	void AvatarSystem::Free()
	{
		for (auto& [key, entry] : m_Runtimes)
		{
			if (entry.runtime) entry.runtime->Shutdown();
		}
		m_Runtimes.clear();
		for (auto& [key, entry] : m_Runtimes2D)
		{
			if (entry.vmcReceiver) entry.vmcReceiver->Stop();
		}
		m_Runtimes2D.clear();
#if BAM_WITH_SIMULATION_MODULE
		for (auto& [key, entry] : m_PolicyRunners)
		{
			if (entry.runner) entry.runner->Shutdown();
		}
		m_PolicyRunners.clear();
#endif
		for (auto& [key, entry] : m_SharedVmcPorts)
		{
			if (entry.receiver) entry.receiver->Stop();
		}
		m_SharedVmcPorts.clear();
		for (auto& [key, entry] : m_SharedIFacialMocapPorts)
		{
			if (entry.receiver) entry.receiver->Stop();
		}
		m_SharedIFacialMocapPorts.clear();
		for (auto& [devId, mEntry] : m_SharedMicCaptures)
		{
			if (mEntry.capture) mEntry.capture->Stop();
		}
		m_SharedMicCaptures.clear();
		m_ClockSeconds = 0.0;
		m_UpdateTick = 0u;
	}

	bool AvatarSystem::FeedTrackingFrame(Scene& scene, entt::entity entity, const AvatarTrackingFrame& frame)
	{
		const RuntimeKey key{ &scene, static_cast<uint32>(entt::to_integral(entity)) };
		if (const auto it = m_Runtimes.find(key); it != m_Runtimes.end() && it->second.runtime)
			return it->second.runtime->IngestTrackingFrame(frame, m_ClockSeconds);
		return false;
	}

	bool AvatarSystem::FeedAudioPcm(Scene& scene, entt::entity entity, std::span<const f32> interleavedSamples, uint32 sampleRate, uint32 channels, f32 dt)
	{
		const RuntimeKey key{ &scene, static_cast<uint32>(entt::to_integral(entity)) };
		bool handled = false;
		if (const auto it = m_Runtimes.find(key); it != m_Runtimes.end() && it->second.runtime)
		{
			(void)it->second.runtime->ProcessAudioPcm(interleavedSamples, sampleRate, channels, dt);
			it->second.lastExternalAudioTick = m_UpdateTick + 1u;
			handled = true;
		}
		if (const auto it2d = m_Runtimes2D.find(key); it2d != m_Runtimes2D.end())
		{
			(void)it2d->second.lipSync.ProcessPcmSamples(interleavedSamples, sampleRate, channels, dt);
			it2d->second.lastExternalAudioTick = m_UpdateTick + 1u;
			handled = true;
		}
		return handled;
	}

	void AvatarSystem::FeedSharedMicrophonePcm(int32 requestedDeviceId, std::span<const f32> interleavedSamples, uint32 sampleRate, uint32 channels)
	{
		auto& mEntry = m_SharedMicCaptures[requestedDeviceId];
		mEntry.pendingInjectedSamples.assign(interleavedSamples.begin(), interleavedSamples.end());
		mEntry.pendingInjectedRate = std::max(sampleRate, 8000u);
		mEntry.pendingInjectedChannels = std::clamp(channels, 1u, 2u);
		mEntry.hasPendingInjected = true;
	}

	const Avatar::AvatarRuntime* AvatarSystem::FindRuntime(const Scene& scene, entt::entity entity) const
	{
		const RuntimeKey key{ &scene, static_cast<uint32>(entt::to_integral(entity)) };
		if (const auto it = m_Runtimes.find(key); it != m_Runtimes.end())
			return it->second.runtime.get();
		return nullptr;
	}

	std::span<const Avatar::Avatar2DEvaluatedPart> AvatarSystem::FindEvaluatedParts2D(const Scene& scene, entt::entity entity) const
	{
		const RuntimeKey key{ &scene, static_cast<uint32>(entt::to_integral(entity)) };
		if (const auto it = m_Runtimes2D.find(key); it != m_Runtimes2D.end())
			return it->second.evaluatedParts;
		return {};
	}

	void AvatarSystem::OnLateUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt)
	{
		(void)globalRegistry;
		const f32 safeDt = (std::isfinite(dt) && dt > 0.0f) ? std::min(dt, 0.1f) : (1.0f / 60.0f);
		m_ClockSeconds += static_cast<f64>(safeDt);
		++m_UpdateTick;

		// ── Pass 0a/0b: 동일 VMC 포트 및 동일 마이크 장치를 모든 3D/2D 아바타가 단일 핸들로 공유 ──
		auto touchSharedVmcPort = [&](const std::string& bindIp, uint16 port) -> SharedVmcPortEntry&
		{
			const SharedVmcPortKey pKey{ bindIp, port };
			auto& pEntry = m_SharedVmcPorts[pKey];
			pEntry.seenTick = m_UpdateTick;
			if (!pEntry.receiver)
			{
				pEntry.receiver = std::make_unique<Avatar::VmcTrackingReceiver>();
				Avatar::VmcReceiverConfig vCfg{};
				vCfg.bindIp = bindIp;
				vCfg.port = port;
				(void)pEntry.receiver->Start(vCfg);
			}
			return pEntry;
		};

		auto touchSharedIFacialMocapPort = [&](const std::string& bindIp, uint16 port) -> SharedIFacialMocapPortEntry&
		{
			const SharedVmcPortKey pKey{ bindIp, port };
			auto& pEntry = m_SharedIFacialMocapPorts[pKey];
			pEntry.seenTick = m_UpdateTick;
			if (!pEntry.receiver)
			{
				pEntry.receiver = std::make_unique<Avatar::IFacialMocapReceiver>();
				Avatar::IFacialMocapConfig cfg{};
				cfg.bindIp = bindIp;
				cfg.port = port;
				(void)pEntry.receiver->Start(cfg);
			}
			return pEntry;
		};

		auto touchSharedMic = [&](int32 deviceId) -> SharedMicCaptureEntry&
		{
			auto& mEntry = m_SharedMicCaptures[deviceId];
			mEntry.seenTick = m_UpdateTick;
			return mEntry;
		};

		for (Scene* scene : activeScenes)
		{
			if (!scene || !scene->IsActive()) continue;
			auto& world = scene->GetRegistry();
			for (auto [entity, controller] : world.view<AvatarControllerComponent>().each())
			{
				const bool activeFlag = !world.all_of<FlagComponent>(entity) ||
					(world.get<FlagComponent>(entity).IsActiveInHierarchy() &&
					!HasFlag(world.get<FlagComponent>(entity).effectiveFlags, EEntityFlag::Dead));
				if (!IsComponentEnabled<AvatarControllerComponent>(world, entity) || !activeFlag)
					continue;
				const int32 clampedPort = std::clamp(controller.vmcPort, 0, 65535);
				if (controller.enableVmcReceiver && clampedPort > 0)
					(void)touchSharedVmcPort(controller.vmcBindIp, static_cast<uint16>(clampedPort));
				const int32 clampedIfmPort = std::clamp(controller.iFacialMocapPort, 0, 65535);
				if (controller.enableIFacialMocap && clampedIfmPort > 0)
					(void)touchSharedIFacialMocapPort(controller.iFacialMocapBindIp, static_cast<uint16>(clampedIfmPort));
				if (controller.enableMicLipSync)
					(void)touchSharedMic(std::max(controller.micDeviceId, -1));
			}
			for (auto [entity, av2d] : world.view<Avatar2DComponent>().each())
			{
				const bool activeFlag = !world.all_of<FlagComponent>(entity) ||
					(world.get<FlagComponent>(entity).IsActiveInHierarchy() &&
					!HasFlag(world.get<FlagComponent>(entity).effectiveFlags, EEntityFlag::Dead));
				if (!IsComponentEnabled<Avatar2DComponent>(world, entity) || !activeFlag || av2d.assetPath.empty())
					continue;
				const int32 clampedPort = std::clamp(av2d.vmcPort, 0, 65535);
				if (av2d.enableVmcReceiver && clampedPort > 0)
					(void)touchSharedVmcPort(av2d.vmcBindIp, static_cast<uint16>(clampedPort));
				if (av2d.enableMicLipSync)
					(void)touchSharedMic(std::max(av2d.micDeviceId, -1));
			}
		}

		for (auto& [pKey, pEntry] : m_SharedVmcPorts)
		{
			pEntry.hasFreshFrame = false;
			if (pEntry.seenTick == m_UpdateTick && pEntry.receiver && pEntry.receiver->IsRunning())
			{
				AvatarTrackingFrame frame{};
				if (pEntry.receiver->Poll(m_ClockSeconds, frame))
				{
					pEntry.latestTickFrame = std::move(frame);
					pEntry.hasFreshFrame = true;
				}
			}
		}

		for (auto& [ifmKey, ifmEntry] : m_SharedIFacialMocapPorts)
		{
			ifmEntry.hasFreshFrame = false;
			if (ifmEntry.seenTick == m_UpdateTick && ifmEntry.receiver && ifmEntry.receiver->IsRunning())
			{
				AvatarTrackingFrame frame{};
				if (ifmEntry.receiver->Poll(m_ClockSeconds, frame))
				{
					ifmEntry.latestTickFrame = std::move(frame);
					ifmEntry.hasFreshFrame = true;
				}
			}
		}

		for (auto& [devId, mEntry] : m_SharedMicCaptures)
		{
			mEntry.hasFreshSamples = false;
			if (mEntry.seenTick != m_UpdateTick) continue;

			if (mEntry.hasPendingInjected)
			{
				mEntry.latestSamples = std::move(mEntry.pendingInjectedSamples);
				mEntry.sampleRate = mEntry.pendingInjectedRate;
				mEntry.channels = mEntry.pendingInjectedChannels;
				mEntry.hasPendingInjected = false;
				mEntry.syntheticActive = true;
				if (!mEntry.latestSamples.empty())
				{
					mEntry.hasFreshSamples = true;
					mEntry.chunkDt = (mEntry.lastSampleSeconds >= 0.0)
						? std::clamp(static_cast<f32>(m_ClockSeconds - mEntry.lastSampleSeconds), 1.0e-4f, 0.25f)
						: safeDt;
					mEntry.lastSampleSeconds = m_ClockSeconds;
				}
				continue;
			}

			if (!mEntry.capture)
				mEntry.capture = std::make_unique<Avatar::MicrophoneAudioCapture>();

			if (!mEntry.capture->IsCapturing() && (m_ClockSeconds - mEntry.lastRetrySeconds) >= 1.0)
			{
				mEntry.lastRetrySeconds = m_ClockSeconds;
				(void)mEntry.capture->Start(devId);
			}

			if (mEntry.capture->IsCapturing())
			{
				mEntry.syntheticActive = false;
				if (mEntry.capture->PollSamples(mEntry.latestSamples, mEntry.sampleRate, mEntry.channels) && !mEntry.latestSamples.empty())
				{
					mEntry.hasFreshSamples = true;
					mEntry.chunkDt = (mEntry.lastSampleSeconds >= 0.0)
						? std::clamp(static_cast<f32>(m_ClockSeconds - mEntry.lastSampleSeconds), 1.0e-4f, 0.25f)
						: safeDt;
					mEntry.lastSampleSeconds = m_ClockSeconds;
				}
			}
		}

		for (Scene* scene : activeScenes)
		{
			if (!scene || !scene->IsActive()) continue;
			auto& world = scene->GetRegistry();

			auto view = world.view<AvatarControllerComponent>();
			for (auto [entity, controller] : view.each())
			{
				const bool activeFlag = !world.all_of<FlagComponent>(entity) ||
					(world.get<FlagComponent>(entity).IsActiveInHierarchy() &&
					!HasFlag(world.get<FlagComponent>(entity).effectiveFlags, EEntityFlag::Dead));

				if (!IsComponentEnabled<AvatarControllerComponent>(world, entity) || !activeFlag)
				{
					controller.runtimeVmcListening = false;
					controller.runtimeTrackingActive = false;
					controller.runtimeBoundPort = 0u;
					controller.runtimeMicCapturing = false;
					controller.runtimeMicDeviceName.clear();
					controller.runtimeMicRms = 0.0f;
					controller.runtimeMicJawOpen = 0.0f;
					continue;
				}

				std::vector<SkinnedMeshRendererComponent*> skinnedMeshes;
				std::vector<ModelRendererComponent*> compactModels;
				CollectSkinnedMeshesInSubtree(world, entity, skinnedMeshes, &compactModels);
				auto* animator = FindAnimatorOnOrAbove(world, entity);
				const Skeleton* skeleton = nullptr;
				for (auto* renderer : compactModels)
				{
					const auto* model = renderer->modelHandle.Get();
					if (!model || !model->IsResident()) continue;
					if (const auto* sk = model->GetSkeleton().Get(); sk && sk->IsResident() && !sk->GetBones().empty())
					{
						skeleton = sk;
						break;
					}
				}
				for (auto* sr : skinnedMeshes)
				{
					if (skeleton) break;
					if (const Skeleton* sk = sr ? sr->skeletonHandle.Get() : nullptr; sk && !sk->GetBones().empty())
					{
						skeleton = sk;
						break;
					}
				}
				if (!skeleton)
				{
					controller.runtimeVmcListening = false;
					controller.runtimeTrackingActive = false;
					controller.runtimeBoundPort = 0u;
					controller.runtimeMappedHumanoidBones = 0u;
					controller.runtimeMicCapturing = false;
					controller.runtimeMicDeviceName.clear();
					continue;
				}

				const RuntimeKey key{ scene, static_cast<uint32>(entt::to_integral(entity)) };
				auto& entry = m_Runtimes[key];
				entry.seenTick = m_UpdateTick;

				const int32 clampedPort = std::clamp(controller.vmcPort, 0, 65535);
				const bool usePrivateEphemeralVmc = controller.enableVmcReceiver && (clampedPort == 0);
				// Cache the resolved set, not just the skeleton pointer, because mesh assets may stream later.
				std::vector<std::vector<std::string>> compactMorphNames;
				compactMorphNames.reserve(compactModels.size());
				for (auto* renderer : compactModels) compactMorphNames.push_back(renderer->GetMorphTargetNames());
				std::vector<std::string> allMorphNames;
				if (controller.autoMapBlendshapes)
				{
					for (auto* sr : skinnedMeshes)
						if (const auto* mesh = sr->meshHandle.Get(); mesh && mesh->HasMorphTargets())
							for (const auto& target : mesh->GetMorphTargets()) allMorphNames.push_back(target.name);
					for (const auto& names : compactMorphNames)
						allMorphNames.insert(allMorphNames.end(), names.begin(), names.end());
					std::sort(allMorphNames.begin(), allMorphNames.end());
					allMorphNames.erase(std::unique(allMorphNames.begin(), allMorphNames.end()), allMorphNames.end());
				}
				const bool needsReinit = !entry.runtime ||
					entry.enableVmc != usePrivateEphemeralVmc ||
					entry.bindIp != controller.vmcBindIp ||
					entry.port != clampedPort ||
					entry.autoMap != controller.autoMapHumanoidBones ||
					entry.autoMapBlends != controller.autoMapBlendshapes ||
					entry.enableSpringBone != controller.enableSpringBone ||
					entry.vrmSpringBonePath != controller.vrmSpringBonePath ||
					entry.userAliasCount != controller.blendshapeAliases.size() ||
					entry.morphNames != allMorphNames ||
					entry.skeletonPtr != skeleton;

				const mat4 worldMat = world.all_of<WorldTransformComponent>(entity)
					? world.get<WorldTransformComponent>(entity).worldMatrix
					: mat4(1.0f);

				auto buildBindPose = [&](std::vector<BoneLocalPose>& outPose)
				{
					const auto& bones = skeleton->GetBones();
					outPose.resize(bones.size());
					for (std::size_t i = 0; i < bones.size(); ++i)
					{
						outPose[i].Position = vec3(bones[i].LocalTransform[3]);
						outPose[i].Rotation = glm::normalize(glm::quat_cast(mat3(bones[i].LocalTransform)));
						outPose[i].Scale = vec3(1.0f);
					}
				};

				if (needsReinit)
				{
					if (!entry.runtime)
						entry.runtime = std::make_unique<Avatar::AvatarRuntime>();

					Avatar::AvatarRuntimeConfig rCfg{};
					rCfg.enableVmcReceiver = usePrivateEphemeralVmc;
					rCfg.vmcConfig.bindIp = controller.vmcBindIp;
					rCfg.vmcConfig.port = 0u;
					rCfg.autoMapHumanoidBones = controller.autoMapHumanoidBones;
					rCfg.trackingMapping.smoothingAlpha = controller.smoothingAlpha;
					rCfg.trackingMapping.timeoutSeconds = controller.timeoutSeconds;
					rCfg.trackingMapping.neutralReturnSpeed = controller.neutralReturnSpeed;
					rCfg.trackingMapping.mirrorLeftRight = controller.mirrorLeftRight;
					rCfg.trackingMapping.blendshapeAliases = controller.blendshapeAliases;
					rCfg.trackingMapping.boneAliases = controller.boneAliases;
					rCfg.lipSyncConfig.gain = std::clamp(controller.micGain, 0.05f, 16.0f);
					rCfg.lipSyncConfig.noiseGateRms = std::clamp(controller.micNoiseGate, 0.0f, 0.5f);
					rCfg.lipSyncBlendMode = ToInternalLipSyncBlend(controller.lipSyncBlendMode);
					rCfg.enableBodyCollisionAvoidance = controller.enableArmBodyCollisionAvoidance;

					if (controller.autoMapBlendshapes)
					{
						const auto autoAliases = Avatar::BlendshapePresetMap::BuildAutoAliases(allMorphNames);
						for (const auto& [extKey, meshMorph] : autoAliases)
						{
							if (!rCfg.trackingMapping.blendshapeAliases.contains(extKey))
								rCfg.trackingMapping.blendshapeAliases[extKey] = meshMorph;
						}
					}

					std::vector<Avatar::SpringBoneJointDesc> springJoints;
					std::vector<Avatar::SpringBoneCollider> springColliders;
					std::vector<BoneLocalPose> initialBindPose;
					bool loadedFromVrm = false;
					if (controller.enableSpringBone)
					{
						buildBindPose(initialBindPose);
						std::string effectiveVrmPath = controller.vrmSpringBonePath;
						const bool hasExplicitVrmPath = !effectiveVrmPath.empty();
						if (!hasExplicitVrmPath)
							effectiveVrmPath = Avatar::SpringBoneAutoBuilder::TryFindCompanionVrmPath(*skeleton);

						if (!effectiveVrmPath.empty())
						{
							std::string vrmErr;
							loadedFromVrm = Avatar::SpringBoneAutoBuilder::LoadFromVrmFile(effectiveVrmPath, *skeleton, springJoints, springColliders, vrmErr);
							if (!loadedFromVrm && hasExplicitVrmPath)
								BAM_LOG(Warn, "Engine", "AvatarSystem", "Failed to load VRM SpringBone metadata '{}': {} (falling back to skeleton auto-detect)", effectiveVrmPath, vrmErr);
						}
						if (!loadedFromVrm)
						{
							Avatar::HumanoidBoneMap tempMap;
							(void)tempMap.AutoMapFromSkeleton(*skeleton);
							Avatar::SpringBoneAutoBuilder::BuildFromSkeleton(*skeleton, tempMap, springJoints, springColliders);
						}
					}

					(void)entry.runtime->Initialize(*skeleton, rCfg, springJoints, springColliders, worldMat, initialBindPose);
					entry.enableVmc = usePrivateEphemeralVmc;
					entry.bindIp = controller.vmcBindIp;
					entry.port = clampedPort;
					entry.autoMap = controller.autoMapHumanoidBones;
					entry.autoMapBlends = controller.autoMapBlendshapes;
					entry.enableSpringBone = controller.enableSpringBone;
					entry.vrmSpringBonePath = controller.vrmSpringBonePath;
					entry.springFromVrm = loadedFromVrm;
					entry.userAliasCount = controller.blendshapeAliases.size();
					entry.morphNames = std::move(allMorphNames);
					entry.mappedBlendshapes = static_cast<uint32>(rCfg.trackingMapping.blendshapeAliases.size());
					entry.skeletonPtr = skeleton;
				}

				entry.runtime->UpdateTrackingSettings(controller.smoothingAlpha, controller.timeoutSeconds, controller.neutralReturnSpeed, controller.mirrorLeftRight);
				entry.runtime->SetSpringBoneScales(controller.springStiffnessScale, controller.springDragScale, controller.springGravityScale);
				entry.runtime->SetBodyCollisionAvoidanceEnabled(controller.enableArmBodyCollisionAvoidance);
				entry.runtime->SetActiveExpressionPreset(controller.runtimeActiveExpressionPreset);
				entry.runtime->SetActivePosePreset(controller.runtimeActivePosePreset);

				Avatar::LipSyncConfig liveLipCfg = entry.runtime->GetLipSyncAnalyzer().GetConfig();
				liveLipCfg.gain = std::clamp(controller.micGain, 0.05f, 16.0f);
				liveLipCfg.noiseGateRms = std::clamp(controller.micNoiseGate, 0.0f, 0.5f);
				entry.runtime->UpdateLipSyncSettings(liveLipCfg, ToInternalLipSyncBlend(controller.lipSyncBlendMode));

				// 실시간 공유 마이크 립싱크 공급 (고프레임레이트 WASAPI 콜백 사이 <=45ms 구간은 홀드하여 입 떨림 방지)
				const SharedMicCaptureEntry* sharedMic = nullptr;
				if (controller.enableMicLipSync)
				{
					const int32 reqDev = std::max(controller.micDeviceId, -1);
					if (const auto itMic = m_SharedMicCaptures.find(reqDev); itMic != m_SharedMicCaptures.end())
					{
						sharedMic = &itMic->second;
						if (sharedMic->hasFreshSamples)
							(void)entry.runtime->ProcessAudioPcm(sharedMic->latestSamples, sharedMic->sampleRate, sharedMic->channels, sharedMic->chunkDt);
						else if (sharedMic->lastSampleSeconds < 0.0 || (m_ClockSeconds - sharedMic->lastSampleSeconds) > 0.045)
							(void)entry.runtime->ProcessAudioPcm({}, 48000u, 1u, safeDt);
					}
				}
				else if (entry.lastExternalAudioTick < m_UpdateTick && entry.runtime->GetLipSyncAnalyzer().GetCurrent().jawOpen > 0.0f)
				{
					(void)entry.runtime->ProcessAudioPcm({}, 48000u, 1u, safeDt);
				}

				const SharedVmcPortEntry* sharedPort = nullptr;
				if (controller.enableVmcReceiver && clampedPort > 0)
				{
					const SharedVmcPortKey pKey{ controller.vmcBindIp, static_cast<uint16>(clampedPort) };
					if (const auto itPort = m_SharedVmcPorts.find(pKey); itPort != m_SharedVmcPorts.end())
					{
						sharedPort = &itPort->second;
						if (sharedPort->hasFreshFrame)
							(void)entry.runtime->IngestTrackingFrame(sharedPort->latestTickFrame, m_ClockSeconds);
					}
				}
				const int32 clampedIfmPort = std::clamp(controller.iFacialMocapPort, 0, 65535);
				if (controller.enableIFacialMocap && clampedIfmPort > 0)
				{
					const SharedVmcPortKey ifmKey{ controller.iFacialMocapBindIp, static_cast<uint16>(clampedIfmPort) };
					if (const auto itIfm = m_SharedIFacialMocapPorts.find(ifmKey); itIfm != m_SharedIFacialMocapPorts.end() && itIfm->second.hasFreshFrame)
					{
						(void)entry.runtime->IngestTrackingFrame(itIfm->second.latestTickFrame, m_ClockSeconds);
					}
				}

				std::vector<BoneLocalPose> fallbackPose;
				std::vector<BoneLocalPose>* targetPose = &fallbackPose;
				if (animator)
				{
					const bool hasPlayingClip = animator->isPlaying &&
						(animator->currentClip.IsValid() || animator->runtimeState.HasStateMachine());
					if (animator->localBonePose.size() != skeleton->GetBones().size() || !hasPlayingClip)
					{
						buildBindPose(animator->localBonePose);
					}
					targetPose = &animator->localBonePose;
				}
				else
				{
					buildBindPose(fallbackPose);
				}

				entry.runtime->UpdateAndApply(safeDt, m_ClockSeconds, *skeleton, worldMat, *targetPose, nullptr);

				// VRoid/glTF처럼 얼굴이 재질별 다중 서브메시(Face-0..6)로 나뉜 경우 모든 모프 서브메시에 일괄 브로드캐스트
				const auto mergedBlends = entry.runtime->BuildMergedBlendshapes();
				if (!mergedBlends.empty())
				{
					for (auto* sr : skinnedMeshes)
					{
						if (!sr) continue;
						const Mesh* mesh = sr->meshHandle.Get();
						if (!mesh || !mesh->HasMorphTargets()) continue;
						for (const auto& [name, weight] : mergedBlends)
						{
							if (mesh->FindMorphTargetIndex(name) >= 0)
								sr->SetMorphWeight(name, weight);
						}
					}
					for (std::size_t i = 0; i < compactModels.size(); ++i)
					{
						const auto& names = compactMorphNames[i];
						for (const auto& [name, weight] : mergedBlends)
							if (std::binary_search(names.begin(), names.end(), name))
								compactModels[i]->SetMorphWeight(name, weight);
					}
				}

				const bool hasSpringBones = entry.runtime->GetSpringBoneSolver().GetJointCount() > 0u;
				if (animator && (entry.runtime->GetTrackingApplier().IsTrackingActive() || hasSpringBones || needsReinit))
				{
					AnimationEvaluator::BuildSkinningMatrices(*skeleton, animator->localBonePose, animator->finalBoneMatrices);
				}

				// 에디터 인스펙터 텔레메트리 동기화
				if (sharedPort && sharedPort->receiver)
				{
					controller.runtimeVmcListening = sharedPort->receiver->IsRunning();
					controller.runtimeBoundPort = sharedPort->receiver->GetBoundPort();
					controller.runtimePacketsReceived = sharedPort->receiver->GetPacketsReceived();
				}
				else
				{
					controller.runtimeVmcListening = entry.runtime->GetVmcReceiver().IsRunning();
					controller.runtimeBoundPort = entry.runtime->GetVmcReceiver().GetBoundPort();
					controller.runtimePacketsReceived = entry.runtime->GetVmcReceiver().GetPacketsReceived();
				}
				controller.runtimeTrackingActive = entry.runtime->GetTrackingApplier().IsTrackingActive();
				controller.runtimeMappedHumanoidBones = entry.runtime->GetHumanoidBoneMap().GetMappedCount();
				controller.runtimeMappedBlendshapes = entry.mappedBlendshapes;
				controller.runtimeSpringBoneJoints = static_cast<uint32>(entry.runtime->GetSpringBoneSolver().GetJointCount());
				controller.runtimeSpringBoneColliders = static_cast<uint32>(entry.runtime->GetSpringBoneSolver().GetColliderCount());
				controller.runtimeSpringBoneFromVrm = entry.springFromVrm && hasSpringBones;

				const auto& lipCur = entry.runtime->GetLipSyncAnalyzer().GetCurrent();
				const bool hwCapturing = sharedMic && sharedMic->capture && sharedMic->capture->IsCapturing();
				const bool synthCapturing = sharedMic && sharedMic->syntheticActive &&
					sharedMic->lastSampleSeconds >= 0.0 && (m_ClockSeconds - sharedMic->lastSampleSeconds) <= 0.25;
				controller.runtimeMicCapturing = hwCapturing || synthCapturing;
				if (hwCapturing)
					controller.runtimeMicDeviceName = sharedMic->capture->GetActiveDeviceName();
				else if (synthCapturing)
					controller.runtimeMicDeviceName = "Injected PCM";
				else
					controller.runtimeMicDeviceName.clear();
				controller.runtimeMicRms = lipCur.rms;
				controller.runtimeMicJawOpen = lipCur.jawOpen;
				controller.runtimeMicAa = lipCur.aa;
				controller.runtimeMicIh = lipCur.ih;
				controller.runtimeMicOu = lipCur.ou;
				controller.runtimeMicEe = lipCur.ee;
				controller.runtimeMicOh = lipCur.oh;
			}

			// 2D 아바타(Avatar2DComponent) 갱신 및 평가
			auto view2D = world.view<Avatar2DComponent>();
			for (auto [entity, av2d] : view2D.each())
			{
				const bool activeFlag = !world.all_of<FlagComponent>(entity) ||
					(world.get<FlagComponent>(entity).IsActiveInHierarchy() &&
					!HasFlag(world.get<FlagComponent>(entity).effectiveFlags, EEntityFlag::Dead));

				if (!IsComponentEnabled<Avatar2DComponent>(world, entity) || !activeFlag || av2d.assetPath.empty())
				{
					av2d.runtimeLoaded = false;
					av2d.runtimeVisibleParts = 0u;
					av2d.runtimeVmcListening = false;
					av2d.runtimeBoundPort = 0u;
					av2d.runtimeMicCapturing = false;
					av2d.runtimeMicDeviceName.clear();
					av2d.runtimeMicRms = 0.0f;
					av2d.runtimeMicJawOpen = 0.0f;
					continue;
				}

				const RuntimeKey key{ scene, static_cast<uint32>(entt::to_integral(entity)) };
				auto& entry = m_Runtimes2D[key];
				entry.seenTick = m_UpdateTick;

				if (entry.loadedAssetPath != av2d.assetPath)
				{
					Avatar::Avatar2DModelAsset asset{};
					std::string err;
					if (asset.LoadFromFile(av2d.assetPath, err) && entry.runtime.LoadAsset(asset, err))
					{
						entry.loadedAssetPath = av2d.assetPath;
						entry.mouthParamIds.clear();
						entry.vmcBaseMouthValues.clear();
						auto addMouthParam = [&](const std::string& pid)
						{
							if (pid.empty()) return;
							if (std::find(entry.mouthParamIds.begin(), entry.mouthParamIds.end(), pid) == entry.mouthParamIds.end())
								entry.mouthParamIds.push_back(pid);
						};
						for (const auto& p : asset.parameters)
						{
							if (p.id == "ParamMouthOpenY" || p.id == "MouthOpenY" || p.id == "MouthOpen")
								addMouthParam(p.id);
						}
						for (const auto& b : asset.trackingBindings)
						{
							if (b.sourceKey == "jawOpen" || b.sourceKey == "aa")
								addMouthParam(b.targetParamId);
						}
						for (const auto& pid : entry.mouthParamIds)
							entry.vmcBaseMouthValues[pid] = entry.runtime.GetParameter(pid);
					}
					else
					{
						entry.loadedAssetPath.clear();
						entry.mouthParamIds.clear();
						entry.vmcBaseMouthValues.clear();
					}
				}

				const int32 clampedPort = std::clamp(av2d.vmcPort, 0, 65535);
				const bool usePrivateEphemeralVmc = av2d.enableVmcReceiver && (clampedPort == 0);
				const bool vmcChanged = entry.enableVmc != usePrivateEphemeralVmc ||
					entry.bindIp != av2d.vmcBindIp || entry.port != clampedPort;
				if (vmcChanged)
				{
					if (entry.vmcReceiver) entry.vmcReceiver->Stop();
					if (usePrivateEphemeralVmc)
					{
						if (!entry.vmcReceiver)
							entry.vmcReceiver = std::make_unique<Avatar::VmcTrackingReceiver>();
						Avatar::VmcReceiverConfig vCfg{};
						vCfg.bindIp = av2d.vmcBindIp;
						vCfg.port = 0u;
						(void)entry.vmcReceiver->Start(vCfg);
					}
					entry.enableVmc = usePrivateEphemeralVmc;
					entry.bindIp = av2d.vmcBindIp;
					entry.port = clampedPort;
				}

				const SharedVmcPortEntry* sharedPort = nullptr;
				if (av2d.enableVmcReceiver && clampedPort > 0)
				{
					const SharedVmcPortKey pKey{ av2d.vmcBindIp, static_cast<uint16>(clampedPort) };
					if (const auto itPort = m_SharedVmcPorts.find(pKey); itPort != m_SharedVmcPorts.end())
						sharedPort = &itPort->second;
				}

				av2d.runtimeLoaded = entry.runtime.IsLoaded();
				if (sharedPort && sharedPort->receiver)
				{
					av2d.runtimeVmcListening = sharedPort->receiver->IsRunning();
					av2d.runtimeBoundPort = sharedPort->receiver->GetBoundPort();
				}
				else
				{
					av2d.runtimeVmcListening = entry.vmcReceiver && entry.vmcReceiver->IsRunning();
					av2d.runtimeBoundPort = av2d.runtimeVmcListening ? entry.vmcReceiver->GetBoundPort() : 0u;
				}

				if (!entry.runtime.IsLoaded())
				{
					entry.evaluatedParts.clear();
					av2d.runtimeVisibleParts = 0u;
					av2d.runtimeMicCapturing = false;
					av2d.runtimeMicDeviceName.clear();
					continue;
				}

				bool receivedVmc = false;
				if (sharedPort && sharedPort->hasFreshFrame)
				{
					entry.targetVmcFrame = sharedPort->latestTickFrame;
					receivedVmc = true;
				}
				else if (entry.vmcReceiver && entry.vmcReceiver->IsRunning())
				{
					AvatarTrackingFrame vmcFrame{};
					if (entry.vmcReceiver->Poll(m_ClockSeconds, vmcFrame))
					{
						entry.targetVmcFrame = std::move(vmcFrame);
						receivedVmc = true;
					}
				}

				if (receivedVmc)
				{
					entry.lastVmcReceiveSeconds = m_ClockSeconds;
					if (!entry.hasVmcFrame)
					{
						entry.smoothedVmcFrame = entry.targetVmcFrame;
						entry.hasVmcFrame = true;
					}
				}

				if (entry.hasVmcFrame && av2d.runtimeVmcListening)
				{
					const f32 alpha2D = std::clamp(1.0f - std::pow(1.0f - 0.45f, safeDt * 60.0f), 0.02f, 1.0f);
					entry.smoothedVmcFrame.valid = entry.targetVmcFrame.valid;
					entry.smoothedVmcFrame.confidence = entry.targetVmcFrame.confidence;
					entry.smoothedVmcFrame.coordSystem = entry.targetVmcFrame.coordSystem;
					for (const auto& [k, tv] : entry.targetVmcFrame.blendshapes)
					{
						f32& cv = entry.smoothedVmcFrame.blendshapes[k];
						cv += (tv - cv) * alpha2D;
					}
					for (const auto& [bk, tp] : entry.targetVmcFrame.bonePoses)
					{
						auto& cp = entry.smoothedVmcFrame.bonePoses[bk];
						if (tp.hasRotation)
						{
							cp.rotation = cp.hasRotation ? glm::normalize(glm::slerp(cp.rotation, tp.rotation, alpha2D)) : tp.rotation;
							cp.hasRotation = true;
						}
					}
					entry.runtime.ApplyTrackingFrame(entry.smoothedVmcFrame);
				}
				else if (!av2d.runtimeVmcListening)
				{
					entry.hasVmcFrame = false;
					entry.runtime.ResetParametersToDefault();
				}

				if (entry.hasVmcFrame || !av2d.runtimeVmcListening)
				{
					for (const auto& pid : entry.mouthParamIds)
						entry.vmcBaseMouthValues[pid] = entry.runtime.GetParameter(pid);
				}

				Avatar::LipSyncConfig lipCfg2D = entry.lipSync.GetConfig();
				lipCfg2D.gain = std::clamp(av2d.micGain, 0.05f, 16.0f);
				lipCfg2D.noiseGateRms = std::clamp(av2d.micNoiseGate, 0.0f, 0.5f);
				entry.lipSync.SetConfig(lipCfg2D);

				const SharedMicCaptureEntry* sharedMic = nullptr;
				if (av2d.enableMicLipSync)
				{
					const int32 reqDev = std::max(av2d.micDeviceId, -1);
					if (const auto itMic = m_SharedMicCaptures.find(reqDev); itMic != m_SharedMicCaptures.end())
					{
						sharedMic = &itMic->second;
						if (sharedMic->hasFreshSamples)
							(void)entry.lipSync.ProcessPcmSamples(sharedMic->latestSamples, sharedMic->sampleRate, sharedMic->channels, sharedMic->chunkDt);
						else if (sharedMic->lastSampleSeconds < 0.0 || (m_ClockSeconds - sharedMic->lastSampleSeconds) > 0.045)
							(void)entry.lipSync.ProcessPcmSamples({}, 48000u, 1u, safeDt);
					}
				}
				else if (entry.lastExternalAudioTick < m_UpdateTick && entry.lipSync.GetCurrent().jawOpen > 0.0f)
				{
					(void)entry.lipSync.ProcessPcmSamples({}, 48000u, 1u, safeDt);
				}

				const auto& lipCur2D = entry.lipSync.GetCurrent();
				const bool driveMouth2D = av2d.enableMicLipSync || (entry.lastExternalAudioTick >= m_UpdateTick) || (lipCur2D.jawOpen > 1.0e-4f);
				if (driveMouth2D)
				{
					for (const auto& pid : entry.mouthParamIds)
					{
						const f32 baseVal = entry.vmcBaseMouthValues.contains(pid) ? entry.vmcBaseMouthValues[pid] : 0.0f;
						(void)entry.runtime.SetParameter(pid, std::clamp(std::max(baseVal, lipCur2D.jawOpen), 0.0f, 1.0f));
					}
					entry.wasLipSyncDriving = true;
				}
				else if (entry.wasLipSyncDriving)
				{
					for (const auto& pid : entry.mouthParamIds)
					{
						const f32 baseVal = entry.vmcBaseMouthValues.contains(pid) ? entry.vmcBaseMouthValues[pid] : 0.0f;
						(void)entry.runtime.SetParameter(pid, baseVal);
					}
					entry.wasLipSyncDriving = false;
				}

				for (const auto& [paramId, val] : av2d.parameterOverrides)
					(void)entry.runtime.SetParameter(paramId, val);

				entry.runtime.Evaluate(entry.evaluatedParts);
				av2d.runtimeVisibleParts = static_cast<uint32>(entry.evaluatedParts.size());

				const bool hwCapturing = sharedMic && sharedMic->capture && sharedMic->capture->IsCapturing();
				const bool synthCapturing = sharedMic && sharedMic->syntheticActive &&
					sharedMic->lastSampleSeconds >= 0.0 && (m_ClockSeconds - sharedMic->lastSampleSeconds) <= 0.25;
				av2d.runtimeMicCapturing = hwCapturing || synthCapturing;
				if (hwCapturing)
					av2d.runtimeMicDeviceName = sharedMic->capture->GetActiveDeviceName();
				else if (synthCapturing)
					av2d.runtimeMicDeviceName = "Injected PCM";
				else
					av2d.runtimeMicDeviceName.clear();
				av2d.runtimeMicRms = lipCur2D.rms;
				av2d.runtimeMicJawOpen = lipCur2D.jawOpen;
			}

#if BAM_WITH_SIMULATION_MODULE
			// 3D RL 정책 실시간 시각화(ArticulatedPolicyPlayerComponent) 갱신
			auto viewPolicy = world.view<ArticulatedPolicyPlayerComponent>();
			for (auto [entity, player] : viewPolicy.each())
			{
				const bool activeFlag = !world.all_of<FlagComponent>(entity) ||
					(world.get<FlagComponent>(entity).IsActiveInHierarchy() &&
					!HasFlag(world.get<FlagComponent>(entity).effectiveFlags, EEntityFlag::Dead));

				if (!IsComponentEnabled<ArticulatedPolicyPlayerComponent>(world, entity) || !activeFlag || player.policyPath.empty())
				{
					player.runtimePolicyLoaded = false;
					player.runtimeOverrideApplied = false;
					player.runtimeBackendName.clear();
					continue;
				}

				const RuntimeKey key{ scene, static_cast<uint32>(entt::to_integral(entity)) };
				auto& entry = m_PolicyRunners[key];
				entry.seenTick = m_UpdateTick;

				const bool needsReinit = !entry.runner ||
					entry.policyPath != player.policyPath ||
					entry.rigOverridePath != player.rigOverridePath ||
					entry.linkCount != player.linkCount ||
					std::abs(entry.linkLength - player.linkLength) > 1.0e-4f ||
					entry.rootIsStatic != player.rootIsStatic;

				if (needsReinit)
				{
					if (!entry.runner)
						entry.runner = std::make_unique<ArticulatedPolicyRunner>();
					std::string err;
					(void)entry.runner->Initialize(player, err);
					entry.policyPath = player.policyPath;
					entry.rigOverridePath = player.rigOverridePath;
					entry.linkCount = player.linkCount;
					entry.linkLength = player.linkLength;
					entry.rootIsStatic = player.rootIsStatic;
				}

				if (entry.runner->Step(safeDt, player))
				{
					std::vector<SkinnedMeshRendererComponent*> skinnedMeshes;
					CollectSkinnedMeshesInSubtree(world, entity, skinnedMeshes);
					auto* animator = FindAnimatorOnOrAbove(world, entity);
					const Skeleton* skeleton = nullptr;
					for (auto* sr : skinnedMeshes)
					{
						if (const Skeleton* sk = sr ? sr->skeletonHandle.Get() : nullptr; sk && !sk->GetBones().empty())
						{
							skeleton = sk;
							break;
						}
					}
					if (animator && skeleton)
					{
						const mat4 worldMat = world.all_of<WorldTransformComponent>(entity)
							? world.get<WorldTransformComponent>(entity).worldMatrix
							: mat4(1.0f);
						entry.runner->WriteSkinningMatrices(*skeleton, worldMat, animator->finalBoneMatrices);
					}
				}
			}
#endif
		}

		// 비활성화·삭제된 엔티티 또는 닫힌 씬의 런타임(UDP 소켓·마이크 핸들 포함) 즉시 회수
		for (auto it = m_Runtimes.begin(); it != m_Runtimes.end(); )
		{
			if (it->second.seenTick != m_UpdateTick)
			{
				if (it->second.runtime) it->second.runtime->Shutdown();
				it = m_Runtimes.erase(it);
			}
			else
			{
				++it;
			}
		}
		for (auto it = m_Runtimes2D.begin(); it != m_Runtimes2D.end(); )
		{
			if (it->second.seenTick != m_UpdateTick)
			{
				if (it->second.vmcReceiver) it->second.vmcReceiver->Stop();
				it = m_Runtimes2D.erase(it);
			}
			else
			{
				++it;
			}
		}
#if BAM_WITH_SIMULATION_MODULE
		for (auto it = m_PolicyRunners.begin(); it != m_PolicyRunners.end(); )
		{
			if (it->second.seenTick != m_UpdateTick)
			{
				if (it->second.runner) it->second.runner->Shutdown();
				it = m_PolicyRunners.erase(it);
			}
			else
			{
				++it;
			}
		}
#endif
		for (auto it = m_SharedVmcPorts.begin(); it != m_SharedVmcPorts.end(); )
		{
			if (it->second.seenTick != m_UpdateTick)
			{
				if (it->second.receiver) it->second.receiver->Stop();
				it = m_SharedVmcPorts.erase(it);
			}
			else
			{
				++it;
			}
		}
		for (auto it = m_SharedIFacialMocapPorts.begin(); it != m_SharedIFacialMocapPorts.end(); )
		{
			if (it->second.seenTick != m_UpdateTick)
			{
				if (it->second.receiver) it->second.receiver->Stop();
				it = m_SharedIFacialMocapPorts.erase(it);
			}
			else
			{
				++it;
			}
		}
		for (auto it = m_SharedMicCaptures.begin(); it != m_SharedMicCaptures.end(); )
		{
			if (it->second.seenTick != m_UpdateTick)
			{
				if (it->second.capture) it->second.capture->Stop();
				it = m_SharedMicCaptures.erase(it);
			}
			else
			{
				++it;
			}
		}
	}

	void AvatarSystem::OnSubmit(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt)
	{
		(void)globalRegistry;
		(void)dt;
		if (m_Runtimes2D.empty() || !Renderer::IsCreated() || !ResourceManager::IsCreated())
			return;

		auto& renderer = Renderer::Get();
		std::vector<RenderPassID> transparentPasses;
		for (const auto& viewport : renderer.GetActiveViewportCameras())
		{
			if (!viewport.acceptsSceneSubmissions || !viewport.renderPass || !viewport.hasCamera) continue;
			if (viewport.renderPass->GetPassType() != ERenderPassType::ForwardTransparent) continue;
			const RenderPassID pid = viewport.renderPass->GetID();
			if (std::find(transparentPasses.begin(), transparentPasses.end(), pid) == transparentPasses.end())
				transparentPasses.push_back(pid);
		}
		if (transparentPasses.empty()) return;

		auto& rm = ResourceManager::Get();
		auto matHandle = rm.FindHandleByFilePath(L"Resources/Material/SpriteMaterial_AlphaBlend.bammat.json");
		if (!rm.IsValid(matHandle))
			matHandle = rm.LoadFile(L"Resources/Material/SpriteMaterial_AlphaBlend.bammat.json");
		MaterialInterface* spriteAlphaMat = dynamic_cast<MaterialInterface*>(rm.GetResource(matHandle));
		if (!spriteAlphaMat) return;

		auto resolveTex = [&rm](std::string_view path) -> Texture*
		{
			if (path.empty()) return nullptr;
			const std::wstring wPath = Unicode::Utf8ToWide(path);
			auto h = rm.FindHandleByFilePath(wPath);
			if (!rm.IsValid(h)) h = rm.LoadFile(wPath);
			return dynamic_cast<Texture*>(rm.GetResource(h));
		};

		std::vector<DynamicGeometryDrawCommand> drawCommands;
		for (Scene* scene : activeScenes)
		{
			if (!scene || !scene->IsActive()) continue;
			auto& world = scene->GetRegistry();
			auto view2D = world.view<Avatar2DComponent, WorldTransformComponent>();
			for (auto [entity, av2d, worldTr] : view2D.each())
			{
				if (!IsComponentEnabled<Avatar2DComponent>(world, entity) || !av2d.runtimeLoaded) continue;
				const RuntimeKey key{ scene, static_cast<uint32>(entt::to_integral(entity)) };
				const auto it = m_Runtimes2D.find(key);
				if (it == m_Runtimes2D.end() || it->second.evaluatedParts.empty()) continue;

				const uint32 pickingId = PickingManager::RegisterPickingEntityIfActive<Avatar2DComponent>(scene, entity);
				Avatar::BuildAvatar2DDrawCommands(
					it->second.evaluatedParts, worldTr.worldMatrix, av2d.scale, av2d.tintColor,
					spriteAlphaMat, resolveTex, pickingId, drawCommands);

				for (RenderPassID passId : transparentPasses)
				{
					for (const auto& cmd : drawCommands)
						renderer.SubmitDynamicGeometry(cmd, passId);
				}
			}
		}
	}
}
