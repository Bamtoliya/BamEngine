#pragma once

#include "ArticulatedPolicyPlayerComponent.h"
#include "ArticulatedPolicyRunner.h"
#include "Avatar2DComponent.h"
#include "Avatar2DDeformer.h"
#include "AvatarControllerComponent.h"
#include "AvatarRuntime.h"
#include "Engine_API.h"
#include "System.h"

#include <entt/entity/entity.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace Engine
{
	class Scene;

	// 씬 내 AvatarControllerComponent 엔티티의 AvatarRuntime 수명과 프레임 경계 갱신을 관리한다.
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

		// 스크립트·플러그인·테스트에서 특정 아바타 엔티티에 추적 프레임이나 음성 PCM을 직접 주입한다.
		bool FeedTrackingFrame(Scene& scene, entt::entity entity, const AvatarTrackingFrame& frame);
		bool FeedAudioPcm(Scene& scene, entt::entity entity, std::span<const f32> interleavedSamples, uint32 sampleRate, uint32 channels, f32 dt);

		[[nodiscard]] const Avatar::AvatarRuntime* FindRuntime(const Scene& scene, entt::entity entity) const;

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
			std::size_t userAliasCount = 0u;
			uint32 mappedBlendshapes = 0u;
			const Skeleton* skeletonPtr = nullptr;
			uint64 seenTick = 0u;
		};

		struct RuntimeEntry2D
		{
			Avatar::Avatar2DRuntime runtime;
			std::unique_ptr<Avatar::VmcTrackingReceiver> vmcReceiver;
			std::string loadedAssetPath;
			bool enableVmc = false;
			std::string bindIp;
			int32 port = 0;
			std::vector<Avatar::Avatar2DEvaluatedPart> evaluatedParts;
			uint64 seenTick = 0u;
		};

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

		std::unordered_map<RuntimeKey, RuntimeEntry, RuntimeKeyHash> m_Runtimes;
		std::unordered_map<RuntimeKey, RuntimeEntry2D, RuntimeKeyHash> m_Runtimes2D;
		std::unordered_map<RuntimeKey, PolicyRunnerEntry, RuntimeKeyHash> m_PolicyRunners;
		std::unordered_map<SharedVmcPortKey, SharedVmcPortEntry, SharedVmcPortKeyHash> m_SharedVmcPorts;
		f64 m_ClockSeconds = 0.0;
		uint64 m_UpdateTick = 0u;
	};
}
