#pragma once

#if BAM_WITH_SIMULATION_MODULE
#include "ArticulatedPolicyPlayerComponent.h"
#include "ArticulatedPolicyRunner.h"
#endif
#include "Avatar2DComponent.h"
#include "Avatar2DDeformer.h"
#include "AvatarControllerComponent.h"
#include "AvatarRuntime.h"
#include "Engine_API.h"
#include "IFacialMocapReceiver.h"
#include "MicrophoneAudioCapture.h"
#include "System.h"

#include <entt/entity/entity.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Engine
{
	class Scene;

	// 씬 내 AvatarControllerComponent·Avatar2DComponent 엔티티의 런타임 수명, 공유 VMC/마이크 버스, 프레임 경계 갱신을 관리한다.
	// AnimationSystem 이후, MeshRenderSystem 이전에 실행된다.
	class ENGINE_API AvatarSystem : public ISystem
	{
	public:
		AvatarSystem() = default;
		virtual ~AvatarSystem() override;

		AvatarSystem(const AvatarSystem&) = delete;
		AvatarSystem& operator=(const AvatarSystem&) = delete;

		static AvatarSystem* Create(void* arg = nullptr);
		EResult Initialize(void* arg = nullptr);
		virtual void Free() override;

		virtual void OnLateUpdate(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt) override;
		virtual void OnSubmit(entt::registry& globalRegistry, const std::vector<Scene*>& activeScenes, f32 dt) override;

		// 스크립트·플러그인·테스트에서 특정 아바타 엔티티(3D 또는 2D)에 추적 프레임이나 음성 PCM을 직접 주입한다.
		bool FeedTrackingFrame(Scene& scene, entt::entity entity, const AvatarTrackingFrame& frame);
		bool FeedAudioPcm(Scene& scene, entt::entity entity, std::span<const f32> interleavedSamples, uint32 sampleRate, uint32 channels, f32 dt);

		// 공유 마이크 버스(requestedDeviceId, 기본 -1)에 다음 OnLateUpdate에서 소비할 PCM 청크를 주입한다(무마이크 CI·동시 3D/2D 립싱크 검증용).
		void FeedSharedMicrophonePcm(int32 requestedDeviceId, std::span<const f32> interleavedSamples, uint32 sampleRate, uint32 channels);

		[[nodiscard]] const Avatar::AvatarRuntime* FindRuntime(const Scene& scene, entt::entity entity) const;
		[[nodiscard]] std::span<const Avatar::Avatar2DEvaluatedPart> FindEvaluatedParts2D(const Scene& scene, entt::entity entity) const;

	private:
		struct RuntimeKey
		{
			const Scene* scene = nullptr;
			uint32 entityId = 0u;
			bool operator==(const RuntimeKey& other) const = default;
		};

		struct RuntimeKeyHash
		{
			std::size_t operator()(const RuntimeKey& k) const noexcept
			{
				return std::hash<const void*>{}(k.scene) ^ (std::hash<uint32>{}(k.entityId) << 1);
			}
		};

		struct RuntimeEntry
		{
			std::unique_ptr<Avatar::AvatarRuntime> runtime;
			bool enableVmc = false;
			std::string bindIp;
			int32 port = 0;
			bool autoMap = true;
			bool autoMapBlends = true;
			bool enableSpringBone = true;
			std::string vrmSpringBonePath;
			bool springFromVrm = false;
			std::size_t userAliasCount = 0u;
			uint32 mappedBlendshapes = 0u;
			const Skeleton* skeletonPtr = nullptr;
			std::vector<std::string> morphNames;
			uint64 lastExternalAudioTick = 0u;
			uint64 seenTick = 0u;
		};

		struct RuntimeEntry2D
		{
			Avatar::Avatar2DRuntime runtime;
			Avatar::LipSyncAnalyzer lipSync;
			std::unique_ptr<Avatar::VmcTrackingReceiver> vmcReceiver;
			std::string loadedAssetPath;
			std::vector<std::string> mouthParamIds;
			std::unordered_map<std::string, f32> vmcBaseMouthValues;
			AvatarTrackingFrame targetVmcFrame{};
			AvatarTrackingFrame smoothedVmcFrame{};
			bool hasVmcFrame = false;
			f64 lastVmcReceiveSeconds = -1.0;
			bool enableVmc = false;
			std::string bindIp;
			int32 port = 0;
			bool wasLipSyncDriving = false;
			uint64 lastExternalAudioTick = 0u;
			std::vector<Avatar::Avatar2DEvaluatedPart> evaluatedParts;
			uint64 seenTick = 0u;
		};

#if BAM_WITH_SIMULATION_MODULE
		struct PolicyRunnerEntry
		{
			std::unique_ptr<ArticulatedPolicyRunner> runner;
			std::string policyPath;
			std::string rigOverridePath;
			int32 linkCount = 0;
			f32 linkLength = 0.0f;
			bool rootIsStatic = true;
			uint64 seenTick = 0u;
		};
#endif

		struct SharedVmcPortKey
		{
			std::string bindIp;
			uint16 port = 0u;
			bool operator==(const SharedVmcPortKey& other) const = default;
		};

		struct SharedVmcPortKeyHash
		{
			std::size_t operator()(const SharedVmcPortKey& k) const noexcept
			{
				return std::hash<std::string>{}(k.bindIp) ^ (static_cast<std::size_t>(k.port) << 1);
			}
		};

		struct SharedVmcPortEntry
		{
			std::unique_ptr<Avatar::VmcTrackingReceiver> receiver;
			AvatarTrackingFrame latestTickFrame{};
			bool hasFreshFrame = false;
			uint64 seenTick = 0u;
		};

		struct SharedIFacialMocapPortEntry
		{
			std::unique_ptr<Avatar::IFacialMocapReceiver> receiver;
			AvatarTrackingFrame latestTickFrame{};
			bool hasFreshFrame = false;
			uint64 seenTick = 0u;
		};

		struct SharedMicCaptureEntry
		{
			std::unique_ptr<Avatar::MicrophoneAudioCapture> capture;
			std::vector<f32> latestSamples;
			uint32 sampleRate = 48000u;
			uint32 channels = 1u;
			bool hasFreshSamples = false;
			bool syntheticActive = false;
			f32 chunkDt = 1.0f / 60.0f;
			f64 lastSampleSeconds = -1.0;
			f64 lastRetrySeconds = -10.0;
			std::vector<f32> pendingInjectedSamples;
			uint32 pendingInjectedRate = 48000u;
			uint32 pendingInjectedChannels = 1u;
			bool hasPendingInjected = false;
			uint64 seenTick = 0u;
		};

		std::unordered_map<RuntimeKey, RuntimeEntry, RuntimeKeyHash> m_Runtimes;
		std::unordered_map<SharedVmcPortKey, SharedIFacialMocapPortEntry, SharedVmcPortKeyHash> m_SharedIFacialMocapPorts;
		std::unordered_map<RuntimeKey, RuntimeEntry2D, RuntimeKeyHash> m_Runtimes2D;
#if BAM_WITH_SIMULATION_MODULE
		std::unordered_map<RuntimeKey, PolicyRunnerEntry, RuntimeKeyHash> m_PolicyRunners;
#endif
		std::unordered_map<SharedVmcPortKey, SharedVmcPortEntry, SharedVmcPortKeyHash> m_SharedVmcPorts;
		std::unordered_map<int32, SharedMicCaptureEntry> m_SharedMicCaptures;
		f64 m_ClockSeconds = 0.0;
		uint64 m_UpdateTick = 0u;
	};
}
