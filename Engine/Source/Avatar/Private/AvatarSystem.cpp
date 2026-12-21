#include "AvatarSystem.h"
#include "Avatar2DRenderBridge.h"
#include "BlendshapePresetMap.h"

#include "AnimationEvaluator.h"
#include "AnimatorComponent.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "HierarchyComponent.h"
#include "MaterialInterface.h"
#include "PickingManager.h"
#include "RenderPass.h"
#include "Renderer.h"
#include "ResourceManager.h"
#include "Scene.h"
#include "Skeleton.h"
#include "SkinnedMeshRendererComponent.h"
#include "Texture.h"
#include "Unicode.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <cmath>

namespace Engine
{
	namespace
	{
		void CollectSkinnedMeshesInSubtree(entt::registry& world, entt::entity root, std::vector<SkinnedMeshRendererComponent*>& out)
		{
			if (!world.valid(root)) return;
			if (auto* sr = TryGetEnabledComponent<SkinnedMeshRendererComponent>(world, root))
				out.push_back(sr);
			if (const auto* hier = world.try_get<HierarchyComponent>(root))
			{
				for (entt::entity child : hier->children)
					CollectSkinnedMeshesInSubtree(world, child, out);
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
		for (auto& [key, entry] : m_PolicyRunners)
		{
			if (entry.runner) entry.runner->Shutdown();
		}
		m_PolicyRunners.clear();
		for (auto& [key, entry] : m_SharedVmcPorts)
		{
			if (entry.receiver) entry.receiver->Stop();
		}
		m_SharedVmcPorts.clear();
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
		if (const auto it = m_Runtimes.find(key); it != m_Runtimes.end() && it->second.runtime)
		{
			(void)it->second.runtime->ProcessAudioPcm(interleavedSamples, sampleRate, channels, dt);
			return true;
		}
		return false;
	}

	const Avatar::AvatarRuntime* AvatarSystem::FindRuntime(const Scene& scene, entt::entity entity) const
	{
		const RuntimeKey key{ &scene, static_cast<uint32>(entt::to_integral(entity)) };
		if (const auto it = m_Runtimes.find(key); it != m_Runtimes.end())
			return it->second.runtime.get();
		return nullptr;
	}

	void AvatarSystem::OnLateUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt)
	{
		(void)globalRegistry;
		const f32 safeDt = (std::isfinite(dt) && dt > 0.0f) ? std::min(dt, 0.1f) : (1.0f / 60.0f);
		m_ClockSeconds += static_cast<f64>(safeDt);
		++m_UpdateTick;

		// ── Pass 0: 동일 (bindIp, port > 0)을 쓰는 모든 3D/2D 아바타를 위한 단일 공유 UDP VMC 수신기 폴링 ──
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

		for (Scene* scene : activeScenes)
		{
			if (!scene || !scene->IsActive()) continue;
			auto& world = scene->GetRegistry();
			for (auto [entity, controller] : world.view<AvatarControllerComponent>().each())
			{
				const bool activeFlag = !world.all_of<FlagComponent>(entity) ||
					(world.get<FlagComponent>(entity).IsActiveInHierarchy() &&
					!HasFlag(world.get<FlagComponent>(entity).effectiveFlags, EEntityFlag::Dead));
				const int32 clampedPort = std::clamp(controller.vmcPort, 0, 65535);
				if (IsComponentEnabled<AvatarControllerComponent>(world, entity) && activeFlag &&
					controller.enableVmcReceiver && clampedPort > 0)
				{
					(void)touchSharedVmcPort(controller.vmcBindIp, static_cast<uint16>(clampedPort));
				}
			}
			for (auto [entity, av2d] : world.view<Avatar2DComponent>().each())
			{
				const bool activeFlag = !world.all_of<FlagComponent>(entity) ||
					(world.get<FlagComponent>(entity).IsActiveInHierarchy() &&
					!HasFlag(world.get<FlagComponent>(entity).effectiveFlags, EEntityFlag::Dead));
				const int32 clampedPort = std::clamp(av2d.vmcPort, 0, 65535);
				if (IsComponentEnabled<Avatar2DComponent>(world, entity) && activeFlag &&
					!av2d.assetPath.empty() && av2d.enableVmcReceiver && clampedPort > 0)
				{
					(void)touchSharedVmcPort(av2d.vmcBindIp, static_cast<uint16>(clampedPort));
				}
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
					continue;
				}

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
				if (!skeleton)
				{
					controller.runtimeVmcListening = false;
					controller.runtimeTrackingActive = false;
					controller.runtimeBoundPort = 0u;
					controller.runtimeMappedHumanoidBones = 0u;
					continue;
				}

				const RuntimeKey key{ scene, static_cast<uint32>(entt::to_integral(entity)) };
				auto& entry = m_Runtimes[key];
				entry.seenTick = m_UpdateTick;

				const int32 clampedPort = std::clamp(controller.vmcPort, 0, 65535);
				const bool usePrivateEphemeralVmc = controller.enableVmcReceiver && (clampedPort == 0);
				const bool needsReinit = !entry.runtime ||
					entry.enableVmc != usePrivateEphemeralVmc ||
					entry.bindIp != controller.vmcBindIp ||
					entry.port != clampedPort ||
					entry.autoMap != controller.autoMapHumanoidBones ||
					entry.autoMapBlends != controller.autoMapBlendshapes ||
					entry.userAliasCount != controller.blendshapeAliases.size() ||
					entry.skeletonPtr != skeleton;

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

					if (controller.autoMapBlendshapes)
					{
						std::vector<std::string> allMorphNames;
						for (auto* sr : skinnedMeshes)
						{
							const Mesh* m = sr ? sr->meshHandle.Get() : nullptr;
							if (!m || !m->HasMorphTargets()) continue;
							for (const auto& t : m->GetMorphTargets())
								allMorphNames.push_back(t.name);
						}
						const auto autoAliases = Avatar::BlendshapePresetMap::BuildAutoAliases(allMorphNames);
						for (const auto& [extKey, meshMorph] : autoAliases)
						{
							if (!rCfg.trackingMapping.blendshapeAliases.contains(extKey))
								rCfg.trackingMapping.blendshapeAliases[extKey] = meshMorph;
						}
					}

					(void)entry.runtime->Initialize(*skeleton, rCfg);
					entry.enableVmc = usePrivateEphemeralVmc;
					entry.bindIp = controller.vmcBindIp;
					entry.port = clampedPort;
					entry.autoMap = controller.autoMapHumanoidBones;
					entry.autoMapBlends = controller.autoMapBlendshapes;
					entry.userAliasCount = controller.blendshapeAliases.size();
					entry.mappedBlendshapes = static_cast<uint32>(rCfg.trackingMapping.blendshapeAliases.size());
					entry.skeletonPtr = skeleton;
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

				const mat4 worldMat = world.all_of<WorldTransformComponent>(entity)
					? world.get<WorldTransformComponent>(entity).worldMatrix
					: mat4(1.0f);

				std::vector<BoneLocalPose> fallbackPose;
				std::vector<BoneLocalPose>* targetPose = &fallbackPose;
				if (animator)
				{
					const bool hasPlayingClip = animator->isPlaying &&
						(animator->currentClip.IsValid() || animator->runtimeState.HasStateMachine());
					if (animator->localBonePose.size() != skeleton->GetBones().size() || !hasPlayingClip)
					{
						const auto& bones = skeleton->GetBones();
						animator->localBonePose.resize(bones.size());
						for (std::size_t i = 0; i < bones.size(); ++i)
						{
							animator->localBonePose[i].Position = vec3(bones[i].LocalTransform[3]);
							animator->localBonePose[i].Rotation = glm::normalize(glm::quat_cast(mat3(bones[i].LocalTransform)));
							animator->localBonePose[i].Scale = vec3(1.0f);
						}
					}
					targetPose = &animator->localBonePose;
				}
				else
				{
					fallbackPose.resize(skeleton->GetBones().size());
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
				}

				if (animator && entry.runtime->GetTrackingApplier().IsTrackingActive())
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
						entry.loadedAssetPath = av2d.assetPath;
					else
						entry.loadedAssetPath.clear();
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
					continue;
				}

				bool receivedVmc = false;
				if (sharedPort && sharedPort->hasFreshFrame)
				{
					entry.runtime.ApplyTrackingFrame(sharedPort->latestTickFrame);
					receivedVmc = true;
				}
				else if (entry.vmcReceiver && entry.vmcReceiver->IsRunning())
				{
					AvatarTrackingFrame vmcFrame{};
					if (entry.vmcReceiver->Poll(m_ClockSeconds, vmcFrame))
					{
						entry.runtime.ApplyTrackingFrame(vmcFrame);
						receivedVmc = true;
					}
				}

				if (!receivedVmc && !av2d.runtimeVmcListening)
					entry.runtime.ResetParametersToDefault();

				for (const auto& [paramId, val] : av2d.parameterOverrides)
					(void)entry.runtime.SetParameter(paramId, val);

				entry.runtime.Evaluate(entry.evaluatedParts);
				av2d.runtimeVisibleParts = static_cast<uint32>(entry.evaluatedParts.size());
			}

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
		}

		// 비활성화·삭제된 엔티티 또는 닫힌 씬의 런타임(UDP 소켓 포함) 즉시 회수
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
