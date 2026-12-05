#pragma once

#include "GraphAnnotations.h"
#include "GraphSystem.h"
#include "RigidBodyComponent.h"
#include "ComponentEnable.h"
#include "AudioManager.h"
#include "AudioClip.h"
#include "ResourceManager.h"
#include "CompositeVFXComponent.h"
#include "CompositeEffect.h"
#include "ParticleEffect.h"
#include "ParticleEffectComponent.h"
#include "EventBindingSystem.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "TransformSystem.h"
#include "NameComponent.h"
#include "HealthComponent.h"
#include "InputManager.h"
#include "PhysicsSystem.h"
#include "ActionCombatHelpers.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include "Logger.h"
#include "SpriteAnimationComponent.h"
#include "CharacterControllerComponent.h"
#include "AnimatorComponent.h"
#include "AnimationSceneQuery.h"
#include "ThirdPersonControllerComponent.h"
#include "SpringArmComponent.h"
#include "ActionTimelineComponent.h"
#include "FlagComponent.h"
#include "AnimationIK.h"
#include "SaveGameManager.h"
#include "NavAgentComponent.h"
#include "AIPerceptionComponent.h"
#include "AIControllerComponent.h"
#include "GraphAITask.h"
#include "NavigationSystem.h"
#include "AudioMixer.h"
#include "SceneManager.h"
#include "ScenePersistenceComponent.h"
#include "PakArchive.h"
#if !defined(__EMSCRIPTEN__)
#include "NetworkSystem.h"
#endif

namespace Engine
{
	class ENGINE_API GraphGameplayLibrary
	{
	public:
		static void SetAnimationIKEnabled(uint64 entityId, bool enabled);
		static void SetTwoBoneIKTarget(uint64 entityId, int32 chainIndex, vec3 targetPos, float weight = 1.0f);
		static void SetLookAtIKTarget(uint64 entityId, int32 targetIndex, vec3 targetPos, float weight = 1.0f);
		static void SetFootGroundIKEnabled(uint64 entityId, bool enabled, float footHeightOffset = 0.05f);

		// Overloads taking an explicit Scene reference (for testing and direct script invocations)
		static void SetAnimationIKEnabled(Scene& scene, uint64 entityId, bool enabled);
		static void SetTwoBoneIKTarget(Scene& scene, uint64 entityId, int32 chainIndex, vec3 targetPos, float weight = 1.0f);
		static void SetLookAtIKTarget(Scene& scene, uint64 entityId, int32 targetIndex, vec3 targetPos, float weight = 1.0f);
		static void SetFootGroundIKEnabled(Scene& scene, uint64 entityId, bool enabled, float footHeightOffset = 0.05f);

		// SaveGame
		static bool WriteCheckpointSlot(const std::string& slotName, const std::string& checkpointId);
		static bool WriteCheckpointSlot(Scene& scene, entt::entity entity, const std::string& slotName, const std::string& checkpointId);
		static bool LoadCheckpointSlot(const std::string& slotName);
		static bool LoadCheckpointSlot(Scene& scene, entt::entity entity, const std::string& slotName);
		static bool HasSlot(const std::string& slotName);
		static bool DeleteSlot(const std::string& slotName);

		// Navigation & AI
		static void SetNavDestination(int64 entityId, float x, float y, float z);
		static void SetNavDestination(Scene& scene, entt::entity entity, const vec3& dest);
		static void StopNav(int64 entityId);
		static void StopNav(Scene& scene, entt::entity entity);
		static bool HasReachedNavDestination(int64 entityId);
		static bool HasReachedNavDestination(const Scene& scene, entt::entity entity);
		static int64 GetAIDetectedTarget(int64 entityId);
		static int64 GetAIDetectedTarget(const Scene& scene, entt::entity entity);
		static bool HasAILineOfSight(int64 entityId);
		static bool HasAILineOfSight(const Scene& scene, entt::entity entity);

		// AudioMixer
		static void SetBusVolume(const std::string& busName, float volume);
		static float GetBusVolume(const std::string& busName);
		static void SetBusMuted(const std::string& busName, bool muted);
		static void FadeBusVolume(const std::string& busName, float targetVolume, float duration);

		// SceneStreaming
		static void MarkDontDestroyOnLoad(int64 entityId, const std::string& group);
		static void MarkDontDestroyOnLoad(Scene& scene, entt::entity entity, const std::string& group);
		static bool UnloadAdditiveScene(const std::string& subSceneName);

		// Network RPC & Diagnostics
		static bool SendServerRpc(int64 netId, const std::string& rpcName, const std::string& payloadText);
		static bool SendMulticastRpc(int64 netId, const std::string& rpcName, const std::string& payloadText);
		static bool IsNetworkServer();
		static bool IsNetworkClient();
		static float GetNetworkSimulatedLatencyMs();

		// Camera Sequencer (ActionTimeline)
		static bool PlayCameraSequence(int64 entityId, float startTime);
		static void StopCameraSequence(int64 entityId);
		static bool IsCameraSequencePlaying(int64 entityId);

		// PakArchive Mount
		static bool IsPakMounted();
		static bool HasPakEntry(const std::string& uri);

		// SceneTransition
		static bool TransitionToScene(const std::string& scenePath, f32 fadeOutDuration = 0.5f, f32 fadeInDuration = 0.5f);
		static bool IsSceneTransitioning();

		// Audio BGM & Concurrency
		static bool CrossfadeBGMByPath(const std::string& audioPath, f32 fadeDuration = 1.0f, f32 volume = 1.0f);
		static bool SetSoundConcurrencyByPath(const std::string& audioPath, int32 maxConcurrentVoices = 0, f32 minRetriggerInterval = 0.0f);
		static void StopBGM();
		static bool IsBGMPlaying();
		static bool IsBGMCrossfading();

		// Gamepad
		static bool SetGamepadRumble(f32 lowFreq, f32 highFreq, int32 durationMs, int32 gamepadIndex = 0);

		// DataTable
		static bool LoadDataTableCsv(const std::string& tableId, const std::string& filePath, const std::string& keyColumn = "Id");
		static std::string GetDataTableString(const std::string& tableId, const std::string& key, const std::string& column, const std::string& defaultValue = "");
		static int64 GetDataTableInt(const std::string& tableId, const std::string& key, const std::string& column, int64 defaultValue = 0);
		static float GetDataTableFloat(const std::string& tableId, const std::string& key, const std::string& column, float defaultValue = 0.0f);
		static bool GetDataTableBool(const std::string& tableId, const std::string& key, const std::string& column, bool defaultValue = false);

		// Combat (Hitstop / CameraShake)
		static void TriggerHitstop(float duration = 0.08f, float timeScale = 0.0f);
		static bool IsHitstopActive();
		static void TriggerCameraShake(float intensity = 0.5f, float duration = 0.25f, float frequency = 25.0f);
		static bool IsCameraShakeActive();
		static float UpdateCombatEffects(float unscaledDt);
		static vec3 GetCameraShakePositionOffset();
		static vec3 GetCameraShakeRotationOffsetDeg();

		// Quest
		static bool StartQuest(const std::string& questId, int64 targetCount = 1);
		static bool AdvanceQuest(const std::string& questId, int64 delta = 1);
		static bool FailQuest(const std::string& questId);
		static bool IsQuestCompleted(const std::string& questId);

		// UI Tween & Projection
		static bool UIPunchScale(int64 entityId, float peakScale = 1.25f, float duration = 0.25f);
		static bool UIFadeAlpha(int64 entityId, float fromAlpha = 0.0f, float toAlpha = 1.0f, float duration = 0.25f);
		static bool UIMoveOffset(int64 entityId, vec2 fromOffset, vec2 toOffset, float duration = 0.25f);
		static void UIStopTweens(int64 entityId);
		static vec2 UIWorldToScreen(vec3 worldPos, vec2 viewportSize);
		static bool UIIsWorldPointInFront(vec3 worldPos, vec2 viewportSize);

		// Inventory
		static int64 AddInventoryItem(const std::string& itemId, int64 count = 1, int64 maxStack = 99);
		static int64 RemoveInventoryItem(const std::string& itemId, int64 count = 1);
		static int64 GetInventoryItemCount(const std::string& itemId);
		static void ClearInventory();

		// NavGrid Dynamic Obstacles
		static int64 SetNavGridObstacleBox(const vec3& minBounds, const vec3& maxBounds, bool addObstacle = true);
		static int64 SetNavGridObstacleCircle(const vec3& center, float radius = 1.0f, bool addObstacle = true);
		static void ClearNavGridObstacles();

		// Session State Lifecycle
		static void ResetSessionState();
	};
}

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

	// ── 디버그 출력 노드 (Debug) ──
		// ── 디버그 출력 노드 (Debug) ──
	FUNCTION(GRAPH_CALLABLE("Debug.PrintFloat"), DISPLAY_NAME("NODE_DEBUG_PRINT_FLOAT"), CATEGORY("CATEGORY_DEBUG"),
		GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
		inline void PrintFloat(float value)
	{
		BAM_LOG(Info, "Engine", "BlueprintLog", "Float: {}", value);
	}

	FUNCTION(GRAPH_CALLABLE("Debug.PrintInt"), DISPLAY_NAME("NODE_DEBUG_PRINT_INT"), CATEGORY("CATEGORY_DEBUG"),
		GRAPH_PIN_DEFAULT("value", 0), GRAPH_PIN_NAME("value", "PIN_VALUE"))
		inline void PrintInt(std::int64_t value)
	{
		BAM_LOG(Info, "Engine", "BlueprintLog", "Int: {}", value);
	}

	FUNCTION(GRAPH_CALLABLE("Debug.PrintVector"), DISPLAY_NAME("NODE_DEBUG_PRINT_VECTOR"), CATEGORY("CATEGORY_DEBUG"),
		GRAPH_PIN_NAME("value", "PIN_VALUE"))
		inline void PrintVector(std::array<float, 3> value)
	{
		BAM_LOG(Info, "Engine", "BlueprintLog", "Vector: ({}, {}, {})", value[0], value[1], value[2]);
	}

	// ── 시간 노드 (Time) ──
	FUNCTION(GRAPH_PURE("Time.GetDeltaSeconds"), DISPLAY_NAME("NODE_TIME_GET_DELTA_SECONDS"), CATEGORY("CATEGORY_TIME"))
		inline float GetDeltaSeconds()
	{
		return GraphSystem::GetCurrentDeltaTime();
	}

	// ── 입력 노드 (Input) ──
	FUNCTION(GRAPH_PURE("Input.GetAxisHorizontal"), DISPLAY_NAME("NODE_INPUT_GET_AXIS_HORIZONTAL"),
		CATEGORY("CATEGORY_INPUT"))
		inline float GetAxisHorizontal()
	{
		auto& input = InputManager::Get();
		float axis = 0.0f;
		if (input.IsKeyButtonPressed(EKeyCode::D) || input.IsKeyButtonPressed(EKeyCode::Right)) axis += 1.0f;
		if (input.IsKeyButtonPressed(EKeyCode::A) || input.IsKeyButtonPressed(EKeyCode::Left)) axis -= 1.0f;
		return axis;
	}

	FUNCTION(GRAPH_PURE("Input.GetAxisVertical"), DISPLAY_NAME("NODE_INPUT_GET_AXIS_VERTICAL"), CATEGORY("CATEGORY_INPUT"))
		inline float GetAxisVertical()
	{
		auto& input = InputManager::Get();
		float axis = 0.0f;
		if (input.IsKeyButtonPressed(EKeyCode::W) || input.IsKeyButtonPressed(EKeyCode::Up)) axis += 1.0f;
		if (input.IsKeyButtonPressed(EKeyCode::S) || input.IsKeyButtonPressed(EKeyCode::Down)) axis -= 1.0f;
		return axis;
	}

	FUNCTION(GRAPH_PURE("Input.IsSpacePressed"), DISPLAY_NAME("NODE_INPUT_IS_SPACE_PRESSED"), CATEGORY("CATEGORY_INPUT"))
		inline bool IsSpacePressed()
	{
		return InputManager::Get().IsKeyButtonPressed(EKeyCode::Space);
	}

	FUNCTION(GRAPH_PURE("Input.WasActionPressed"), DISPLAY_NAME("NODE_INPUT_WAS_ACTION_PRESSED"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_NAME("actionId", "PIN_INPUT_ACTION_ID"), GRAPH_PIN_DEFAULT("actionId", ""))
		inline bool WasActionPressed(std::string mapId, std::string actionId)
	{
		return InputManager::Get().WasActionPressed(mapId, actionId);
	}

	FUNCTION(GRAPH_PURE("Input.WasActionReleased"), DISPLAY_NAME("NODE_INPUT_WAS_ACTION_RELEASED"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_NAME("actionId", "PIN_INPUT_ACTION_ID"), GRAPH_PIN_DEFAULT("actionId", ""))
		inline bool WasActionReleased(std::string mapId, std::string actionId)
	{
		return InputManager::Get().WasActionReleased(mapId, actionId);
	}

	FUNCTION(GRAPH_PURE("Input.IsActionHeld"), DISPLAY_NAME("NODE_INPUT_IS_ACTION_HELD"), CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_NAME("actionId", "PIN_INPUT_ACTION_ID"), GRAPH_PIN_DEFAULT("actionId", ""))
		inline bool IsActionHeld(std::string mapId, std::string actionId)
	{
		return InputManager::Get().IsActionHeld(mapId, actionId);
	}

	FUNCTION(GRAPH_PURE("Input.GetActionAxis"), DISPLAY_NAME("NODE_INPUT_GET_ACTION_AXIS"), CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_NAME("positiveActionId", "PIN_INPUT_POSITIVE_ACTION_ID"), GRAPH_PIN_DEFAULT("positiveActionId", ""),
		GRAPH_PIN_NAME("negativeActionId", "PIN_INPUT_NEGATIVE_ACTION_ID"), GRAPH_PIN_DEFAULT("negativeActionId", ""))
		inline float GetActionAxis(std::string mapId, std::string positiveActionId, std::string negativeActionId)
	{
		const auto& input = InputManager::Get();
		const bool positiveHeld = input.IsActionHeld(mapId, positiveActionId);
		const bool negativeHeld = input.IsActionHeld(mapId, negativeActionId);
		return static_cast<float>(positiveHeld) - static_cast<float>(negativeHeld);
	}

	FUNCTION(GRAPH_PURE("Input.IsKeyPressed"), DISPLAY_NAME("NODE_INPUT_IS_KEY_PRESSED"), CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_DEFAULT("keyCode", 0), GRAPH_PIN_NAME("keyCode", "PIN_KEY_CODE"))
		inline bool IsKeyPressed(std::int64_t keyCode)
	{
		if (keyCode <= 0 || keyCode >= static_cast<std::int64_t>(EKeyCode::Count)) return false;
		return InputManager::Get().IsKeyButtonPressed(static_cast<EKeyCode>(keyCode));
	}

	// ── 물리 제어 노드 (Physics) ──
	FUNCTION(GRAPH_CALLABLE("Physics.AddImpulse"), DISPLAY_NAME("NODE_PHYSICS_ADD_IMPULSE"), CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
		inline void AddImpulse(float x, float y, float z)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* rb = TryGetEnabledComponent<RigidBodyComponent>(reg, entity);
		if (!rb || rb->BodyType != ERigidBodyType::Dynamic || rb->Mass <= 0.0f) return;

		rb->LinearVelocity += glm::vec3(x, y, z) / rb->Mass;
	}

	FUNCTION(GRAPH_CALLABLE("Physics.AddForce"), DISPLAY_NAME("NODE_PHYSICS_ADD_FORCE"), CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
		inline void AddForce(float x, float y, float z)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* rb = TryGetEnabledComponent<RigidBodyComponent>(reg, entity);
		if (!rb || rb->BodyType != ERigidBodyType::Dynamic) return;

		rb->AccumulatedForce += glm::vec3(x, y, z);
	}

	FUNCTION(GRAPH_CALLABLE("Physics.SetLinearVelocity"), DISPLAY_NAME("NODE_PHYSICS_SET_LINEAR_VELOCITY"),
		CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
		inline void SetLinearVelocity(float x, float y, float z)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* rb = TryGetEnabledComponent<RigidBodyComponent>(reg, entity);
		if (!rb) return;

		rb->LinearVelocity = glm::vec3(x, y, z);
	}

	FUNCTION(GRAPH_PURE("Physics.GetLinearVelocity"), DISPLAY_NAME("NODE_PHYSICS_GET_LINEAR_VELOCITY"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline std::array<float, 3> GetLinearVelocity()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return { 0.0f, 0.0f, 0.0f };

		auto& reg = scene->GetRegistry();
		const auto* rb = TryGetEnabledComponent<RigidBodyComponent>(reg, entity);
		if (!rb) return { 0.0f, 0.0f, 0.0f };

		return { rb->LinearVelocity.x, rb->LinearVelocity.y, rb->LinearVelocity.z };
	}

	// ── 오디오 노드 (Audio) ──
	FUNCTION(GRAPH_CALLABLE("Audio.PlayOneShot"), DISPLAY_NAME("NODE_AUDIO_PLAY_ONE_SHOT"), CATEGORY("CATEGORY_AUDIO"),
		META("Graph.PinAsset.clipPath", "Audio"),
		GRAPH_PIN_DEFAULT("clipPath", ""), GRAPH_PIN_DEFAULT("volume", 1.0f), GRAPH_PIN_NAME("clipPath", "PIN_CLIP_PATH"),
		GRAPH_PIN_NAME("volume", "PIN_VOLUME"))
		inline bool PlayOneShotAudio(std::string clipPath, float volume)
	{
		if (clipPath.empty() || !AudioManager::IsCreated() || !ResourceManager::IsCreated()) return false;

		const auto handle = ResourceManager::Get().LoadFile(clipPath);
		if (!handle.IsValid()) return false;

		auto* clip = dynamic_cast<AudioClip*>(ResourceManager::Get().GetResource(handle));
		if (!clip) return false;

		auto* sound = clip->GetFMODSound();
		if (!sound) return false;

		return AudioManager::Get().PlayOneShot(sound, std::clamp(volume, 0.0f, 1.0f)) == EResult::Success;
	}

	FUNCTION(GRAPH_CALLABLE("Audio.StopAll"), DISPLAY_NAME("NODE_AUDIO_STOP_ALL"), CATEGORY("CATEGORY_AUDIO"))
		inline void StopAllAudio()
	{
		if (!AudioManager::IsCreated()) return;
		AudioManager::Get().StopAllSounds();
	}

	FUNCTION(GRAPH_CALLABLE("Audio.SetMasterVolume"), DISPLAY_NAME("NODE_AUDIO_SET_MASTER_VOLUME"),
		CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("volume", 1.0f), GRAPH_PIN_NAME("volume", "PIN_VOLUME"))
		inline void SetMasterVolume(float volume)
	{
		if (!AudioManager::IsCreated()) return;
		AudioManager::Get().SetMasterVolume(std::clamp(volume, 0.0f, 1.0f));
	}

	// ── 물리 레이캐스트 노드 (Line Trace) ──
	inline SceneRaycastHit s_LastRaycastHit{};
	FUNCTION(GRAPH_CALLABLE("Physics.Raycast"), DISPLAY_NAME("NODE_PHYSICS_RAYCAST"), CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("originX", 0.0f), GRAPH_PIN_DEFAULT("originY", 0.0f), GRAPH_PIN_DEFAULT("originZ", 0.0f),
		GRAPH_PIN_DEFAULT("dirX", 0.0f), GRAPH_PIN_DEFAULT("dirY", -1.0f), GRAPH_PIN_DEFAULT("dirZ", 0.0f),
		GRAPH_PIN_DEFAULT("maxDistance", 1000.0f), GRAPH_PIN_NAME("originX", "PIN_ORIGIN_X"),
		GRAPH_PIN_NAME("originY", "PIN_ORIGIN_Y"), GRAPH_PIN_NAME("originZ", "PIN_ORIGIN_Z"),
		GRAPH_PIN_NAME("dirX", "PIN_DIR_X"), GRAPH_PIN_NAME("dirY", "PIN_DIR_Y"), GRAPH_PIN_NAME("dirZ", "PIN_DIR_Z"),
		GRAPH_PIN_NAME("maxDistance", "PIN_MAX_DISTANCE"))
		inline bool LineTrace(float originX, float originY, float originZ,
			float dirX, float dirY, float dirZ, float maxDistance)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		const glm::vec3 dir = glm::vec3(dirX, dirY, dirZ);
		const float dirLen = glm::length(dir);
		if (dirLen <= 0.0001f) return false;
		const Ray ray(vec3(originX, originY, originZ), dir / dirLen);
		const bool hit = PhysicsSystem::Raycast(*scene, ray, s_LastRaycastHit, maxDistance);
		return hit;
	}
	FUNCTION(GRAPH_PURE("Physics.GetLastHitLocation"), DISPLAY_NAME("NODE_PHYSICS_GET_LAST_HIT_LOCATION"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline std::array<float, 3> GetLastHitLocation()
	{
		return { s_LastRaycastHit.Hit.point.x, s_LastRaycastHit.Hit.point.y, s_LastRaycastHit.Hit.point.z };
	}
	FUNCTION(GRAPH_PURE("Physics.GetLastHitNormal"), DISPLAY_NAME("NODE_PHYSICS_GET_LAST_HIT_NORMAL"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline std::array<float, 3> GetLastHitNormal()
	{
		return { s_LastRaycastHit.Hit.normal.x, s_LastRaycastHit.Hit.normal.y, s_LastRaycastHit.Hit.normal.z };
	}
	FUNCTION(GRAPH_PURE("Physics.GetLastHitDistance"), DISPLAY_NAME("NODE_PHYSICS_GET_LAST_HIT_DISTANCE"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline float GetLastHitDistance()
	{
		return s_LastRaycastHit.Hit.distance;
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

	// ── 캐릭터 컨트롤러 노드 (CharacterController) ──
	FUNCTION(GRAPH_CALLABLE("CharacterController.Move"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_MOVE"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_DEFAULT("run", false), GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"),
		GRAPH_PIN_NAME("z", "PIN_Z"), GRAPH_PIN_NAME("run", "PIN_RUN"))
		inline void CharacterMove(float x, float y, float z, bool run)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto& reg = scene->GetRegistry();
		auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return;
		kcc->Move(glm::vec3(x, y, z), run);
	}
	FUNCTION(GRAPH_CALLABLE("CharacterController.Jump"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_JUMP"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline void CharacterJump()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto& reg = scene->GetRegistry();
		auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return;
		kcc->Jump();
	}
	FUNCTION(GRAPH_PURE("CharacterController.IsGrounded"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_IS_GROUNDED"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline bool CharacterIsGrounded()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return false;
		auto& reg = scene->GetRegistry();
		const auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		return kcc ? kcc->IsGrounded : false;
	}
	FUNCTION(GRAPH_PURE("CharacterController.GetVelocity"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_GET_VELOCITY"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline std::array<float, 3> CharacterGetVelocity()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return { 0.0f, 0.0f, 0.0f };
		auto& reg = scene->GetRegistry();
		const auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return { 0.0f, 0.0f, 0.0f };
		return { kcc->Velocity.x, kcc->Velocity.y, kcc->Velocity.z };
	}
	FUNCTION(GRAPH_CALLABLE("CharacterController.SetVelocity"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_SET_VELOCITY"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
		inline void CharacterSetVelocity(float x, float y, float z)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;
		auto& reg = scene->GetRegistry();
		auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return;
		kcc->SetVelocity(glm::vec3(x, y, z));
	}
	FUNCTION(GRAPH_PURE("CharacterController.GetGroundNormal"),
		DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_GET_GROUND_NORMAL"), CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline std::array<float, 3> CharacterGetGroundNormal()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return { 0.0f, 1.0f, 0.0f };
		auto& reg = scene->GetRegistry();
		const auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		if (!kcc) return { 0.0f, 1.0f, 0.0f };
		return { kcc->GroundNormal.x, kcc->GroundNormal.y, kcc->GroundNormal.z };
	}
	FUNCTION(GRAPH_PURE("CharacterController.GetGroundAngle"), DISPLAY_NAME("NODE_CHARACTER_CONTROLLER_GET_GROUND_ANGLE"),
		CATEGORY("CATEGORY_CHARACTER_CONTROLLER"))
		inline float CharacterGetGroundAngle()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return 0.0f;
		auto& reg = scene->GetRegistry();
		const auto* kcc = TryGetEnabledComponent<CharacterControllerComponent>(reg, entity);
		return kcc ? kcc->GroundAngle : 0.0f;
	}

	inline ThirdPersonControllerComponent* FindGraphMoveController()
	{
		auto* scene = GraphSystem::GetCurrentScene();
		const auto entity = GraphSystem::GetCurrentEntity();
		if (!scene) return nullptr;
		auto& world = scene->GetRegistry();
		if (!world.valid(entity) || !TryGetEnabledComponent<CharacterControllerComponent>(world, entity)) return nullptr;

		auto* ctrl = TryGetEnabledComponent<ThirdPersonControllerComponent>(world, entity);
		return ctrl && ctrl->InputEnabled && ctrl->UseGraphMoveInput ? ctrl : nullptr;
	}

	FUNCTION(GRAPH_CALLABLE("ThirdPersonController.SetMoveInput"), DISPLAY_NAME("NODE_THIRD_PERSON_SET_MOVE_INPUT"),
		CATEGORY("CATEGORY_PHYSICS"),
		GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_DEFAULT("run", false),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("z", "PIN_Z"), GRAPH_PIN_NAME("run", "PIN_RUN"))
		inline void SetThirdPersonMoveInput(float x, float z, bool run)
	{
		if (auto* ctrl = FindGraphMoveController())
		{
			// 왼쪽 스틱을 더한다(위쪽이 -y이므로 전진은 부호를 뒤집는다). 그래프가 이동을 막으려면 이 노드를 부르지 않는다.
			const vec2 stick = InputManager::Get().GetActionMapGamepadStick("Gameplay", false);
			vec2 axis(x + stick.x, z - stick.y);
			if (glm::length2(axis) > 1.0f) axis = glm::normalize(axis);
			ctrl->GraphMoveAxis = axis;
			ctrl->GraphSprint = run;
		}
	}

	FUNCTION(GRAPH_CALLABLE("ThirdPersonController.RequestJump"), DISPLAY_NAME("NODE_THIRD_PERSON_REQUEST_JUMP"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline void RequestThirdPersonJump()
	{
		if (auto* ctrl = FindGraphMoveController())
			ctrl->GraphJumpRequested = true;
	}

	// 락온 노드는 그래프 이동 입력 사용 여부와 무관하게 현재 엔티티의 컨트롤러를 본다.
	inline ThirdPersonControllerComponent* FindLockOnController()
	{
		auto* scene = GraphSystem::GetCurrentScene();
		const auto entity = GraphSystem::GetCurrentEntity();
		if (!scene || !scene->GetRegistry().valid(entity)) return nullptr;
		return TryGetEnabledComponent<ThirdPersonControllerComponent>(scene->GetRegistry(), entity);
	}

	FUNCTION(GRAPH_PURE("ThirdPersonController.IsLockedOn"), DISPLAY_NAME("NODE_THIRD_PERSON_IS_LOCKED_ON"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline bool IsThirdPersonLockedOn()
	{
		const auto* ctrl = FindLockOnController();
		return ctrl && ctrl->LockOnTarget != entt::null;
	}

	// 락온 대상이 없으면 -1 (AI.GetDetectedTarget과 같은 규칙)
	FUNCTION(GRAPH_PURE("ThirdPersonController.GetLockOnTarget"), DISPLAY_NAME("NODE_THIRD_PERSON_GET_LOCK_ON_TARGET"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline std::int64_t GetThirdPersonLockOnTarget()
	{
		const auto* ctrl = FindLockOnController();
		if (!ctrl || ctrl->LockOnTarget == entt::null) return -1;
		return static_cast<std::int64_t>(static_cast<std::uint32_t>(ctrl->LockOnTarget));
	}

	FUNCTION(GRAPH_CALLABLE("ThirdPersonController.ClearLockOn"), DISPLAY_NAME("NODE_THIRD_PERSON_CLEAR_LOCK_ON"),
		CATEGORY("CATEGORY_PHYSICS"))
		inline void ClearThirdPersonLockOn()
	{
		if (auto* ctrl = FindLockOnController())
			ctrl->LockOnTarget = entt::null;
	}

	// ── 스프링 암 노드 (SpringArm) ──
	FUNCTION(GRAPH_CALLABLE("SpringArm.AddPitch"), DISPLAY_NAME("NODE_SPRING_ARM_ADD_PITCH"), CATEGORY("CATEGORY_CAMERA"),
		GRAPH_PIN_DEFAULT("delta", 0.0f), GRAPH_PIN_NAME("delta", "PIN_DELTA"))
		inline void SpringArmAddPitch(float delta)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* arm = TryGetEnabledComponent<SpringArmComponent>(reg, entity);
		if (arm) arm->AddPitch(delta);
	}

	FUNCTION(GRAPH_CALLABLE("SpringArm.AddYaw"), DISPLAY_NAME("NODE_SPRING_ARM_ADD_YAW"), CATEGORY("CATEGORY_CAMERA"),
		GRAPH_PIN_DEFAULT("delta", 0.0f), GRAPH_PIN_NAME("delta", "PIN_DELTA"))
		inline void SpringArmAddYaw(float delta)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* arm = TryGetEnabledComponent<SpringArmComponent>(reg, entity);
		if (arm) arm->AddYaw(delta);
	}

	FUNCTION(GRAPH_CALLABLE("SpringArm.SetArmLength"), DISPLAY_NAME("NODE_SPRING_ARM_SET_ARM_LENGTH"),
		CATEGORY("CATEGORY_CAMERA"),
		GRAPH_PIN_DEFAULT("length", 4.0f), GRAPH_PIN_NAME("length", "PIN_LENGTH"))
		inline void SpringArmSetArmLength(float length)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return;

		auto& reg = scene->GetRegistry();
		auto* arm = TryGetEnabledComponent<SpringArmComponent>(reg, entity);
		if (arm) arm->TargetArmLength = length;
	}

	FUNCTION(GRAPH_PURE("SpringArm.GetArmLength"), DISPLAY_NAME("NODE_SPRING_ARM_GET_ARM_LENGTH"),
		CATEGORY("CATEGORY_CAMERA"))
		inline float SpringArmGetArmLength()
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null) return 4.0f;

		auto& reg = scene->GetRegistry();
		const auto* arm = TryGetEnabledComponent<SpringArmComponent>(reg, entity);
		return arm ? arm->CurrentArmLength : 4.0f;
	}

	namespace Detail
	{
		inline entt::entity ResolveGameplayTargetEntity(const entt::registry& reg, std::int64_t targetEntityId)
		{
			if (targetEntityId < 0)
			{
				const entt::entity current = GraphSystem::GetCurrentEntity();
				return (current != entt::null && reg.valid(current)) ? current : entt::null;
			}
			if (targetEntityId > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max()))
				return entt::null;
			const entt::entity target = static_cast<entt::entity>(static_cast<std::uint32_t>(targetEntityId));
			return reg.valid(target) ? target : entt::null;
		}
	}

	// ── VFX 노드 (복합 VFX·파티클 이펙트) ──
	// 생성 노드는 엔티티 번호(32비트)를 돌려준다. 실패하면 -1이다. 다른 VFX 노드는 이 번호를 받는다.
	namespace Detail
	{
		inline entt::entity CreateVFXEntity(Scene& scene, const wchar_t* name, const glm::vec3& position)
		{
			Entity& newEntity = scene.CreateEntity();
			const entt::entity vfxEntity = newEntity.GetEntityHandle();
			auto& world = scene.GetRegistry();
			world.get_or_emplace<NameComponent>(vfxEntity).name = name;

			auto& trans = world.get_or_emplace<TransformComponent>(vfxEntity);
			(void)trans.SetLocalPosition(position);
			auto& worldTrans = world.get_or_emplace<WorldTransformComponent>(vfxEntity);
			TransformSystem::UpdateRootWorld(trans, worldTrans);

			auto& flag = world.get_or_emplace<FlagComponent>(vfxEntity);
			flag.flags = EEntityFlag::Active | EEntityFlag::Visible;
			flag.effectiveFlags = flag.flags;
			return vfxEntity;
		}

		// 생성 노드가 돌려준 번호를 VFX 엔티티로 바꾼다. 음수·범위 밖·지워진 엔티티는 null이다.
		inline entt::entity ResolveVFXEntity(const entt::registry& reg, std::int64_t vfxEntityId)
		{
			if (vfxEntityId < 0 || vfxEntityId > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max())) return entt::null;
			const entt::entity entity = static_cast<entt::entity>(static_cast<std::uint32_t>(vfxEntityId));
			return reg.valid(entity) ? entity : entt::null;
		}
	}

	FUNCTION(GRAPH_CALLABLE("VFX.SpawnCompositeVFX"), DISPLAY_NAME("NODE_VFX_SPAWN_COMPOSITE_VFX"),
		CATEGORY("CATEGORY_VFX"),
		META("Graph.PinAsset.vfxPath", "CompositeEffect"),
		GRAPH_PIN_DEFAULT("vfxPath", ""), GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f),
		GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_DEFAULT("playRate", 1.0f), GRAPH_PIN_NAME("vfxPath", "PIN_VFX_PATH"),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"),
		GRAPH_PIN_NAME("playRate", "PIN_PLAY_RATE"))
		inline std::int64_t SpawnCompositeVFX(std::string vfxPath, float x, float y, float z, float playRate)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene || vfxPath.empty() || !ResourceManager::IsCreated()) return -1;

		const auto handle = ResourceManager::Get().LoadFile(vfxPath);
		if (!handle.IsValid()) return -1;

		ResourceHandle<CompositeEffect> effectHandle(handle);
		if (!effectHandle.Get()) return -1;

		const entt::entity vfxEntity = Detail::CreateVFXEntity(*scene, L"Spawned_CompositeVFX", glm::vec3(x, y, z));
		auto& world = scene->GetRegistry();
		auto& vfxComp = world.get_or_emplace<CompositeVFXComponent>(vfxEntity);
		vfxComp.effectHandle = effectHandle;
		vfxComp.isPlaying = true;
		vfxComp.isLooping = false;
		vfxComp.playOnce = true;
		vfxComp.playRate = playRate > 0.0f ? playRate : 1.0f;
		vfxComp.Restart();

		world.get_or_emplace<ActionVFXLifecycleComponent>(vfxEntity).autoDestroy = true;
		return static_cast<std::int64_t>(static_cast<std::uint32_t>(vfxEntity));
	}

	// 단일 파티클 이펙트(.bameffect). 재생 길이가 있으면 끝나고 입자가 사라진 뒤 지워지고, 길이가 0(무한 반복)이면 Stop VFX로 멈춰야 한다.
	FUNCTION(GRAPH_CALLABLE("VFX.SpawnParticleEffect"), DISPLAY_NAME("NODE_VFX_SPAWN_PARTICLE_EFFECT"),
		CATEGORY("CATEGORY_VFX"),
		META("Graph.PinAsset.effectPath", "ParticleEffect"),
		GRAPH_PIN_DEFAULT("effectPath", ""), GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f),
		GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_DEFAULT("playRate", 1.0f), GRAPH_PIN_NAME("effectPath", "PIN_EFFECT_PATH"),
		GRAPH_PIN_NAME("x", "PIN_X"), GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"),
		GRAPH_PIN_NAME("playRate", "PIN_PLAY_RATE"))
		inline std::int64_t SpawnParticleEffect(std::string effectPath, float x, float y, float z, float playRate)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene || effectPath.empty() || !ResourceManager::IsCreated()) return -1;

		const auto handle = ResourceManager::Get().LoadFile(effectPath);
		if (!handle.IsValid()) return -1;

		ResourceHandle<ParticleEffect> effectHandle(handle);
		if (!effectHandle.Get() || effectHandle->GetEmitters().empty()) return -1;

		const entt::entity vfxEntity = Detail::CreateVFXEntity(*scene, L"Spawned_ParticleEffect", glm::vec3(x, y, z));
		auto& world = scene->GetRegistry();
		auto& particle = world.emplace<ParticleEffectComponent>(vfxEntity);
		particle.effectHandle = effectHandle;
		particle.playRate = playRate > 0.0f ? playRate : 1.0f;
		if (effectHandle->GetPlaybackDuration() > 0.0f)
			world.emplace<ActionVFXLifecycleComponent>(vfxEntity);
		return static_cast<std::int64_t>(static_cast<std::uint32_t>(vfxEntity));
	}

	// 타임라인 노티파이의 소켓 부착과 같은 컴포넌트를 쓴다. 위치는 다음 액션 타임라인 갱신부터 따라가고, 대상이 죽으면 VFX도 지워진다.
	// 히트스톱은 부착 대상의 배율을 따른다. targetEntityId가 -1이면 이 그래프의 엔티티, boneName이 비면 대상 원점이다.
	FUNCTION(GRAPH_CALLABLE("VFX.AttachToSocket"), DISPLAY_NAME("NODE_VFX_ATTACH_TO_SOCKET"), CATEGORY("CATEGORY_VFX"),
		GRAPH_PIN_DEFAULT("vfxEntityId", -1), GRAPH_PIN_DEFAULT("targetEntityId", -1), GRAPH_PIN_DEFAULT("boneName", ""),
		GRAPH_PIN_DEFAULT("offsetX", 0.0f), GRAPH_PIN_DEFAULT("offsetY", 0.0f), GRAPH_PIN_DEFAULT("offsetZ", 0.0f),
		GRAPH_PIN_NAME("vfxEntityId", "PIN_VFX_ENTITY_ID"), GRAPH_PIN_NAME("targetEntityId", "PIN_TARGET_ENTITY_ID"),
		GRAPH_PIN_NAME("boneName", "PIN_BONE_NAME"), GRAPH_PIN_NAME("offsetX", "PIN_OFFSET_X"),
		GRAPH_PIN_NAME("offsetY", "PIN_OFFSET_Y"), GRAPH_PIN_NAME("offsetZ", "PIN_OFFSET_Z"))
		inline bool AttachVFXToSocket(std::int64_t vfxEntityId, std::int64_t targetEntityId, std::string boneName, float offsetX, float offsetY, float offsetZ)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		auto& world = scene->GetRegistry();
		const entt::entity vfxEntity = Detail::ResolveVFXEntity(world, vfxEntityId);
		const entt::entity target = Detail::ResolveGameplayTargetEntity(world, targetEntityId);
		if (vfxEntity == entt::null || target == entt::null || vfxEntity == target) return false;

		auto& attach = world.get_or_emplace<SocketAttachmentComponent>(vfxEntity);
		attach.targetEntity = target;
		attach.boneName = std::move(boneName);
		attach.offsetPosition = glm::vec3(offsetX, offsetY, offsetZ);
		return true;
	}

	// immediate가 false면 새 방출만 멈추고 남은 입자가 사라진 뒤 엔티티를 지운다. true면 바로 지운다.
	FUNCTION(GRAPH_CALLABLE("VFX.StopVFX"), DISPLAY_NAME("NODE_VFX_STOP_VFX"), CATEGORY("CATEGORY_VFX"),
		GRAPH_PIN_DEFAULT("vfxEntityId", -1), GRAPH_PIN_DEFAULT("immediate", false),
		GRAPH_PIN_NAME("vfxEntityId", "PIN_VFX_ENTITY_ID"), GRAPH_PIN_NAME("immediate", "PIN_IMMEDIATE"))
		inline bool StopVFX(std::int64_t vfxEntityId, bool immediate)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		auto& world = scene->GetRegistry();
		const entt::entity vfxEntity = Detail::ResolveVFXEntity(world, vfxEntityId);
		if (vfxEntity == entt::null) return false;
		auto* composite = world.try_get<CompositeVFXComponent>(vfxEntity);
		auto* particle = world.try_get<ParticleEffectComponent>(vfxEntity);
		if (!composite && !particle) return false;

		if (immediate)
		{
			Entity* entity = scene->FindEntity(vfxEntity);
			return entity && scene->DestroyEntity(*entity);
		}
		if (composite)
		{
			composite->isLooping = false;
			composite->Release();
		}
		if (particle) particle->stopEmission = true;
		world.get_or_emplace<ActionVFXLifecycleComponent>(vfxEntity).autoDestroy = true;
		return true;
	}

	FUNCTION(GRAPH_CALLABLE("VFX.SetPlayRate"), DISPLAY_NAME("NODE_VFX_SET_PLAY_RATE"), CATEGORY("CATEGORY_VFX"),
		GRAPH_PIN_DEFAULT("vfxEntityId", -1), GRAPH_PIN_DEFAULT("playRate", 1.0f),
		GRAPH_PIN_NAME("vfxEntityId", "PIN_VFX_ENTITY_ID"), GRAPH_PIN_NAME("playRate", "PIN_PLAY_RATE"))
		inline bool SetVFXPlayRate(std::int64_t vfxEntityId, float playRate)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		auto& world = scene->GetRegistry();
		const entt::entity vfxEntity = Detail::ResolveVFXEntity(world, vfxEntityId);
		if (vfxEntity == entt::null) return false;
		const float rate = std::max(0.0f, playRate);
		bool applied = false;
		if (auto* composite = world.try_get<CompositeVFXComponent>(vfxEntity)) { composite->playRate = rate; applied = true; }
		if (auto* particle = world.try_get<ParticleEffectComponent>(vfxEntity)) { particle->playRate = rate; applied = true; }
		return applied;
	}

	// 같은 에셋을 상황마다 다르게 쓰는 인스턴스 배율. emissionScale은 0~1(에셋 방출량이 최대), 색은 수명 색에, 크기는 수명 크기에 곱한다.
	FUNCTION(GRAPH_CALLABLE("VFX.SetParameters"), DISPLAY_NAME("NODE_VFX_SET_PARAMETERS"), CATEGORY("CATEGORY_VFX"),
		GRAPH_PIN_DEFAULT("vfxEntityId", -1), GRAPH_PIN_DEFAULT("emissionScale", 1.0f), GRAPH_PIN_DEFAULT("r", 1.0f),
		GRAPH_PIN_DEFAULT("g", 1.0f), GRAPH_PIN_DEFAULT("b", 1.0f), GRAPH_PIN_DEFAULT("a", 1.0f),
		GRAPH_PIN_DEFAULT("sizeScale", 1.0f), GRAPH_PIN_NAME("vfxEntityId", "PIN_VFX_ENTITY_ID"),
		GRAPH_PIN_NAME("emissionScale", "PIN_EMISSION_SCALE"), GRAPH_PIN_NAME("r", "PIN_R"), GRAPH_PIN_NAME("g", "PIN_G"),
		GRAPH_PIN_NAME("b", "PIN_B"), GRAPH_PIN_NAME("a", "PIN_A"), GRAPH_PIN_NAME("sizeScale", "PIN_SIZE_SCALE"))
		inline bool SetVFXParameters(std::int64_t vfxEntityId, float emissionScale, float r, float g, float b, float a, float sizeScale)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return false;
		auto& world = scene->GetRegistry();
		const entt::entity vfxEntity = Detail::ResolveVFXEntity(world, vfxEntityId);
		if (vfxEntity == entt::null) return false;
		const float emission = std::clamp(emissionScale, 0.0f, 1.0f);
		const glm::vec4 color = glm::max(glm::vec4(r, g, b, a), glm::vec4(0.0f));
		const float size = std::max(0.0f, sizeScale);
		bool applied = false;
		if (auto* composite = world.try_get<CompositeVFXComponent>(vfxEntity))
		{
			composite->emissionScale = emission;
			composite->colorScale = color;
			composite->sizeScale = size;
			applied = true;
		}
		if (auto* particle = world.try_get<ParticleEffectComponent>(vfxEntity))
		{
			particle->emissionScale = emission;
			particle->colorScale = color;
			particle->sizeScale = size;
			applied = true;
		}
		return applied;
	}

	// ── 이벤트 바인딩 값: EventBindingComponent의 Graph 대상(Event.OnCustomEvent)이 실행되는 동안만 유효하고, 밖에서는 0·-1이다 ──
	// Particle.Collision: 위치는 충돌 지점, 값은 충돌 속력, 상대는 레이캐스트로 맞은 엔티티(바닥 평면이면 -1). Collision.*: 값은 상대 속력.
	FUNCTION(GRAPH_PURE("EventBinding.GetPosition"), DISPLAY_NAME("NODE_EVENT_BINDING_GET_POSITION"), CATEGORY("CATEGORY_EVENT"))
		inline std::array<float, 3> GetEventBindingPosition()
	{
		const vec3 position = EventBindingSystem::GetCurrentPosition();
		return { position.x, position.y, position.z };
	}

	FUNCTION(GRAPH_PURE("EventBinding.GetValue"), DISPLAY_NAME("NODE_EVENT_BINDING_GET_VALUE"), CATEGORY("CATEGORY_EVENT"))
		inline float GetEventBindingValue()
	{
		return EventBindingSystem::GetCurrentValue();
	}

	FUNCTION(GRAPH_PURE("EventBinding.GetConstant"), DISPLAY_NAME("NODE_EVENT_BINDING_GET_CONSTANT"), CATEGORY("CATEGORY_EVENT"))
		inline float GetEventBindingConstant()
	{
		return EventBindingSystem::GetCurrentConstant();
	}

	FUNCTION(GRAPH_PURE("EventBinding.GetOther"), DISPLAY_NAME("NODE_EVENT_BINDING_GET_OTHER"), CATEGORY("CATEGORY_EVENT"))
		inline std::int64_t GetEventBindingOther()
	{
		const entt::entity other = EventBindingSystem::GetCurrentOther();
		return other == entt::null ? -1 : static_cast<std::int64_t>(static_cast<std::uint32_t>(other));
	}

	// ── 게임플레이 체력 노드 (Gameplay) ──
	FUNCTION(GRAPH_CALLABLE("Gameplay.ApplyDamage"), DISPLAY_NAME("NODE_GAMEPLAY_APPLY_DAMAGE"),
		CATEGORY("CATEGORY_GAMEPLAY"),
		GRAPH_PIN_DEFAULT("amount", 0.0f), GRAPH_PIN_DEFAULT("targetEntityId", -1), GRAPH_PIN_NAME("amount", "PIN_AMOUNT"),
		GRAPH_PIN_NAME("targetEntityId", "PIN_TARGET_ENTITY_ID"))
		inline float ApplyDamage(float amount, std::int64_t targetEntityId)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return 0.0f;

		auto& reg = scene->GetRegistry();
		const entt::entity target = Detail::ResolveGameplayTargetEntity(reg, targetEntityId);
		if (target == entt::null) return 0.0f;

		auto* health = TryGetEnabledComponent<HealthComponent>(reg, target);
		if (!health) return 0.0f;
		return health->ApplyDamage(amount);
	}

	FUNCTION(GRAPH_CALLABLE("Gameplay.Heal"), DISPLAY_NAME("NODE_GAMEPLAY_HEAL"), CATEGORY("CATEGORY_GAMEPLAY"),
		GRAPH_PIN_DEFAULT("amount", 0.0f), GRAPH_PIN_DEFAULT("targetEntityId", -1), GRAPH_PIN_NAME("amount", "PIN_AMOUNT"),
		GRAPH_PIN_NAME("targetEntityId", "PIN_TARGET_ENTITY_ID"))
		inline float Heal(float amount, std::int64_t targetEntityId)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return 0.0f;

		auto& reg = scene->GetRegistry();
		const entt::entity target = Detail::ResolveGameplayTargetEntity(reg, targetEntityId);
		if (target == entt::null) return 0.0f;

		auto* health = TryGetEnabledComponent<HealthComponent>(reg, target);
		if (!health) return 0.0f;
		return health->Heal(amount);
	}

	FUNCTION(GRAPH_PURE("Gameplay.GetHealth"), DISPLAY_NAME("NODE_GAMEPLAY_GET_HEALTH"), CATEGORY("CATEGORY_GAMEPLAY"),
		GRAPH_PIN_DEFAULT("targetEntityId", -1), GRAPH_PIN_NAME("targetEntityId", "PIN_TARGET_ENTITY_ID"))
		inline float GetHealth(std::int64_t targetEntityId)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene) return 0.0f;

		const auto& reg = scene->GetRegistry();
		const entt::entity target = Detail::ResolveGameplayTargetEntity(reg, targetEntityId);
		if (target == entt::null) return 0.0f;

		const auto* health = TryGetEnabledComponent<HealthComponent>(reg, target);
		return health ? health->currentHealth : 0.0f;
	}

	// ── Animation IK 제어 노드 ──
	FUNCTION(GRAPH_CALLABLE("AnimationIK.SetEnabled"), DISPLAY_NAME("NODE_ANIMATION_IK_SET_ENABLED"),
		CATEGORY("CATEGORY_ANIMATION/CATEGORY_ANIMATION_IK"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("enabled", true), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"),
		GRAPH_PIN_NAME("enabled", "PIN_ENABLED"))
	inline void SetAnimationIKEnabled(std::int64_t entityId, bool enabled)
	{
		if (entityId >= 0) GraphGameplayLibrary::SetAnimationIKEnabled(static_cast<uint64>(entityId), enabled);
	}

	FUNCTION(GRAPH_CALLABLE("AnimationIK.SetTwoBoneIKTarget"), DISPLAY_NAME("NODE_ANIMATION_IK_SET_TWO_BONE_IK_TARGET"),
		CATEGORY("CATEGORY_ANIMATION/CATEGORY_ANIMATION_IK"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("chainIndex", 0), GRAPH_PIN_DEFAULT("targetX", 0.0f),
		GRAPH_PIN_DEFAULT("targetY", 0.0f), GRAPH_PIN_DEFAULT("targetZ", 0.0f), GRAPH_PIN_DEFAULT("weight", 1.0f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("chainIndex", "PIN_CHAIN_INDEX"),
		GRAPH_PIN_NAME("targetX", "PIN_TARGET_X"), GRAPH_PIN_NAME("targetY", "PIN_TARGET_Y"),
		GRAPH_PIN_NAME("targetZ", "PIN_TARGET_Z"), GRAPH_PIN_NAME("weight", "PIN_WEIGHT"))
	inline void SetTwoBoneIKTarget(std::int64_t entityId, std::int64_t chainIndex, float targetX, float targetY, float targetZ, float weight = 1.0f)
	{
		if (entityId >= 0) GraphGameplayLibrary::SetTwoBoneIKTarget(static_cast<uint64>(entityId), static_cast<int32>(chainIndex), vec3(targetX, targetY, targetZ), weight);
	}

	FUNCTION(GRAPH_CALLABLE("AnimationIK.SetLookAtIKTarget"), DISPLAY_NAME("NODE_ANIMATION_IK_SET_LOOK_AT_IK_TARGET"),
		CATEGORY("CATEGORY_ANIMATION/CATEGORY_ANIMATION_IK"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("targetIndex", 0), GRAPH_PIN_DEFAULT("targetX", 0.0f),
		GRAPH_PIN_DEFAULT("targetY", 0.0f), GRAPH_PIN_DEFAULT("targetZ", 0.0f), GRAPH_PIN_DEFAULT("weight", 1.0f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("targetIndex", "PIN_TARGET_INDEX"),
		GRAPH_PIN_NAME("targetX", "PIN_TARGET_X"), GRAPH_PIN_NAME("targetY", "PIN_TARGET_Y"),
		GRAPH_PIN_NAME("targetZ", "PIN_TARGET_Z"), GRAPH_PIN_NAME("weight", "PIN_WEIGHT"))
	inline void SetLookAtIKTarget(std::int64_t entityId, std::int64_t targetIndex, float targetX, float targetY, float targetZ, float weight = 1.0f)
	{
		if (entityId >= 0) GraphGameplayLibrary::SetLookAtIKTarget(static_cast<uint64>(entityId), static_cast<int32>(targetIndex), vec3(targetX, targetY, targetZ), weight);
	}

	FUNCTION(GRAPH_CALLABLE("AnimationIK.SetFootGroundIKEnabled"),
		DISPLAY_NAME("NODE_ANIMATION_IK_SET_FOOT_GROUND_IK_ENABLED"), CATEGORY("CATEGORY_ANIMATION/CATEGORY_ANIMATION_IK"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("enabled", true), GRAPH_PIN_DEFAULT("footHeightOffset", 0.05f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("enabled", "PIN_ENABLED"),
		GRAPH_PIN_NAME("footHeightOffset", "PIN_FOOT_HEIGHT_OFFSET"))
	inline void SetFootGroundIKEnabled(std::int64_t entityId, bool enabled, float footHeightOffset = 0.05f)
	{
		if (entityId >= 0) GraphGameplayLibrary::SetFootGroundIKEnabled(static_cast<uint64>(entityId), enabled, footHeightOffset);
	}

	// ── 세이브 게임 노드 (SaveGame) ──
	FUNCTION(GRAPH_CALLABLE("Save.WriteCheckpointSlot"), DISPLAY_NAME("NODE_SAVE_WRITE_CHECKPOINT_SLOT"),
		CATEGORY("CATEGORY_SAVE_GAME"),
		GRAPH_PIN_DEFAULT("slotName", ""), GRAPH_PIN_DEFAULT("checkpointId", ""), GRAPH_PIN_NAME("slotName", "PIN_SLOT_NAME"),
		GRAPH_PIN_NAME("checkpointId", "PIN_CHECKPOINT_ID"))
	inline bool WriteCheckpointSlot(std::string slotName, std::string checkpointId)
	{
		return GraphGameplayLibrary::WriteCheckpointSlot(slotName, checkpointId);
	}

	FUNCTION(GRAPH_CALLABLE("Save.LoadCheckpointSlot"), DISPLAY_NAME("NODE_SAVE_LOAD_CHECKPOINT_SLOT"),
		CATEGORY("CATEGORY_SAVE_GAME"),
		GRAPH_PIN_DEFAULT("slotName", ""), GRAPH_PIN_NAME("slotName", "PIN_SLOT_NAME"))
	inline bool LoadCheckpointSlot(std::string slotName)
	{
		return GraphGameplayLibrary::LoadCheckpointSlot(slotName);
	}

	FUNCTION(GRAPH_PURE("Save.HasSlot"), DISPLAY_NAME("NODE_SAVE_HAS_SLOT"), CATEGORY("CATEGORY_SAVE_GAME"),
		GRAPH_PIN_DEFAULT("slotName", ""), GRAPH_PIN_NAME("slotName", "PIN_SLOT_NAME"))
	inline bool HasSlot(std::string slotName)
	{
		return GraphGameplayLibrary::HasSlot(slotName);
	}

	FUNCTION(GRAPH_CALLABLE("Save.DeleteSlot"), DISPLAY_NAME("NODE_SAVE_DELETE_SLOT"), CATEGORY("CATEGORY_SAVE_GAME"),
		GRAPH_PIN_DEFAULT("slotName", ""), GRAPH_PIN_NAME("slotName", "PIN_SLOT_NAME"))
	inline bool DeleteSlot(std::string slotName)
	{
		return GraphGameplayLibrary::DeleteSlot(slotName);
	}

	// ── 내비게이션 & AI 노드 (Navigation / AI) ──
	FUNCTION(GRAPH_CALLABLE("Nav.SetDestination"), DISPLAY_NAME("NODE_NAV_SET_DESTINATION"),
		CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("x", 0.0f), GRAPH_PIN_DEFAULT("y", 0.0f),
		GRAPH_PIN_DEFAULT("z", 0.0f), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("x", "PIN_X"),
		GRAPH_PIN_NAME("y", "PIN_Y"), GRAPH_PIN_NAME("z", "PIN_Z"))
	inline void SetDestination(std::int64_t entityId, float x, float y, float z)
	{
		GraphGameplayLibrary::SetNavDestination(entityId, x, y, z);
	}

	FUNCTION(GRAPH_CALLABLE("Nav.Stop"), DISPLAY_NAME("NODE_NAV_STOP"), CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline void StopNavigation(std::int64_t entityId)
	{
		GraphGameplayLibrary::StopNav(entityId);
	}

	FUNCTION(GRAPH_PURE("Nav.HasReachedDestination"), DISPLAY_NAME("NODE_NAV_HAS_REACHED_DESTINATION"),
		CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline bool HasReachedDestination(std::int64_t entityId)
	{
		return GraphGameplayLibrary::HasReachedNavDestination(entityId);
	}

	FUNCTION(GRAPH_PURE("AI.GetDetectedTarget"), DISPLAY_NAME("NODE_AI_GET_DETECTED_TARGET"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline std::int64_t GetDetectedTarget(std::int64_t entityId)
	{
		return GraphGameplayLibrary::GetAIDetectedTarget(entityId);
	}

	FUNCTION(GRAPH_PURE("AI.HasLineOfSight"), DISPLAY_NAME("NODE_AI_HAS_LINE_OF_SIGHT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline bool HasLineOfSight(std::int64_t entityId)
	{
		return GraphGameplayLibrary::HasAILineOfSight(entityId);
	}

	// ── AI Blackboard·그래프 Task 노드 (AIDecisionPlan B5) ──
	// 대상 엔티티(-1이면 그래프 소유 엔티티)의 AIControllerComponent Blackboard를 읽고 쓴다.
	// 키가 없거나 타입이 다르면 읽기는 기본값, 쓰기는 무시된다(Blackboard가 진단 로그를 남긴다).
	namespace Detail
	{
		inline AIBlackboard* ResolveAIBlackboard(std::int64_t entityId)
		{
			Scene* scene = GraphSystem::GetCurrentScene();
			if (!scene) return nullptr;
			auto& reg = scene->GetRegistry();
			const entt::entity target = ResolveGameplayTargetEntity(reg, entityId);
			auto* controller = target != entt::null ? reg.try_get<AIControllerComponent>(target) : nullptr;
			return controller ? &controller->runtime.blackboard : nullptr;
		}

		template<typename T>
		T ReadAIBlackboard(std::int64_t entityId, const std::string& key, T fallback)
		{
			const AIBlackboard* blackboard = ResolveAIBlackboard(entityId);
			const T* value = blackboard ? blackboard->Get<T>(key) : nullptr;
			return value ? *value : fallback;
		}

		inline void WriteAIBlackboard(std::int64_t entityId, const std::string& key, const AIBlackboardValue& value)
		{
			if (AIBlackboard* blackboard = ResolveAIBlackboard(entityId)) (void)blackboard->Set(key, value);
		}
	}

	FUNCTION(GRAPH_PURE("AI.GetBlackboardBool"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_BOOL"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline bool GetBlackboardBool(std::int64_t entityId, std::string key)
	{
		return Detail::ReadAIBlackboard<bool>(entityId, key, false);
	}

	FUNCTION(GRAPH_PURE("AI.GetBlackboardInt"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_INT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline std::int64_t GetBlackboardInt(std::int64_t entityId, std::string key)
	{
		return Detail::ReadAIBlackboard<int32>(entityId, key, 0);
	}

	FUNCTION(GRAPH_PURE("AI.GetBlackboardFloat"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_FLOAT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline float GetBlackboardFloat(std::int64_t entityId, std::string key)
	{
		return Detail::ReadAIBlackboard<f32>(entityId, key, 0.0f);
	}

	FUNCTION(GRAPH_PURE("AI.GetBlackboardVector"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_VECTOR"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline std::array<float, 3> GetBlackboardVector(std::int64_t entityId, std::string key)
	{
		const vec3 value = Detail::ReadAIBlackboard<vec3>(entityId, key, vec3(0.0f));
		return { value.x, value.y, value.z };
	}

	// 값이 없거나 삭제된 엔티티면 -1.
	FUNCTION(GRAPH_PURE("AI.GetBlackboardEntity"), DISPLAY_NAME("NODE_AI_GET_BLACKBOARD_ENTITY"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"))
	inline std::int64_t GetBlackboardEntity(std::int64_t entityId, std::string key)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		const AIBlackboard* blackboard = Detail::ResolveAIBlackboard(entityId);
		if (!scene || !blackboard) return -1;
		const entt::entity value = blackboard->GetValidEntity(scene->GetRegistry(), key);
		return value == entt::null ? -1 : static_cast<std::int64_t>(entt::to_integral(value));
	}

	FUNCTION(GRAPH_CALLABLE("AI.SetBlackboardBool"), DISPLAY_NAME("NODE_AI_SET_BLACKBOARD_BOOL"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_DEFAULT("value", false), GRAPH_PIN_NAME("value", "PIN_VALUE"))
	inline void SetBlackboardBool(std::int64_t entityId, std::string key, bool value)
	{
		Detail::WriteAIBlackboard(entityId, key, value);
	}

	FUNCTION(GRAPH_CALLABLE("AI.SetBlackboardInt"), DISPLAY_NAME("NODE_AI_SET_BLACKBOARD_INT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_DEFAULT("value", 0), GRAPH_PIN_NAME("value", "PIN_VALUE"))
	inline void SetBlackboardInt(std::int64_t entityId, std::string key, std::int64_t value)
	{
		Detail::WriteAIBlackboard(entityId, key, static_cast<int32>(value));
	}

	FUNCTION(GRAPH_CALLABLE("AI.SetBlackboardFloat"), DISPLAY_NAME("NODE_AI_SET_BLACKBOARD_FLOAT"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_DEFAULT("value", 0.0f), GRAPH_PIN_NAME("value", "PIN_VALUE"))
	inline void SetBlackboardFloat(std::int64_t entityId, std::string key, float value)
	{
		Detail::WriteAIBlackboard(entityId, key, value);
	}

	FUNCTION(GRAPH_CALLABLE("AI.SetBlackboardVector"), DISPLAY_NAME("NODE_AI_SET_BLACKBOARD_VECTOR"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("value", "PIN_VALUE"))
	inline void SetBlackboardVector(std::int64_t entityId, std::string key, std::array<float, 3> value)
	{
		Detail::WriteAIBlackboard(entityId, key, vec3(value[0], value[1], value[2]));
	}

	// GraphEvent Task의 결과를 알린다. 그 Task의 다음 판정(같은 이벤트 안이면 같은 Tick)에 Success/Failure로 끝난다.
	FUNCTION(GRAPH_CALLABLE("AI.FinishTask"), DISPLAY_NAME("NODE_AI_FINISH_TASK"), CATEGORY("CATEGORY_AI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_DEFAULT("success", true), GRAPH_PIN_NAME("success", "PIN_SUCCESS"))
	inline void FinishTask(std::int64_t entityId, bool success)
	{
		const auto code = success ? GraphAITask::EResultCode::Success : GraphAITask::EResultCode::Failure;
		Detail::WriteAIBlackboard(entityId, GraphAITask::GraphTaskResultKey, static_cast<int32>(code));
	}

	// ── 오디오 믹서 노드 (Audio) ──
	FUNCTION(GRAPH_CALLABLE("Audio.SetBusVolume"), DISPLAY_NAME("NODE_AUDIO_SET_BUS_VOLUME"), CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("busName", "Master"), GRAPH_PIN_DEFAULT("volume", 1.0f), GRAPH_PIN_NAME("busName", "PIN_BUS_NAME"),
		GRAPH_PIN_NAME("volume", "PIN_VOLUME"))
	inline void SetBusVolume(std::string busName, float volume)
	{
		GraphGameplayLibrary::SetBusVolume(busName, volume);
	}

	FUNCTION(GRAPH_PURE("Audio.GetBusVolume"), DISPLAY_NAME("NODE_AUDIO_GET_BUS_VOLUME"), CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("busName", "Master"), GRAPH_PIN_NAME("busName", "PIN_BUS_NAME"))
	inline float GetBusVolume(std::string busName)
	{
		return GraphGameplayLibrary::GetBusVolume(busName);
	}

	FUNCTION(GRAPH_CALLABLE("Audio.SetBusMuted"), DISPLAY_NAME("NODE_AUDIO_SET_BUS_MUTED"), CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("busName", "Master"), GRAPH_PIN_DEFAULT("muted", false), GRAPH_PIN_NAME("busName", "PIN_BUS_NAME"),
		GRAPH_PIN_NAME("muted", "PIN_MUTED"))
	inline void SetBusMuted(std::string busName, bool muted)
	{
		GraphGameplayLibrary::SetBusMuted(busName, muted);
	}

	FUNCTION(GRAPH_CALLABLE("Audio.FadeBusVolume"), DISPLAY_NAME("NODE_AUDIO_FADE_BUS_VOLUME"), CATEGORY("CATEGORY_AUDIO"),
		GRAPH_PIN_DEFAULT("busName", "Master"), GRAPH_PIN_DEFAULT("targetVolume", 1.0f), GRAPH_PIN_DEFAULT("duration", 1.0f),
		GRAPH_PIN_NAME("busName", "PIN_BUS_NAME"), GRAPH_PIN_NAME("targetVolume", "PIN_TARGET_VOLUME"),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"))
	inline void FadeBusVolume(std::string busName, float targetVolume, float duration)
	{
		GraphGameplayLibrary::FadeBusVolume(busName, targetVolume, duration);
	}

	// ── 씬 스트리밍 및 영속성 노드 (Scene) ──
	FUNCTION(GRAPH_CALLABLE("Scene.MarkDontDestroyOnLoad"), DISPLAY_NAME("NODE_SCENE_MARK_DONT_DESTROY_ON_LOAD"),
		CATEGORY("CATEGORY_SCENE"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("group", "Global"), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"),
		GRAPH_PIN_NAME("group", "PIN_GROUP"))
	inline void MarkDontDestroyOnLoad(std::int64_t entityId, std::string group)
	{
		GraphGameplayLibrary::MarkDontDestroyOnLoad(entityId, group);
	}

	FUNCTION(GRAPH_CALLABLE("Scene.UnloadAdditive"), DISPLAY_NAME("NODE_SCENE_UNLOAD_ADDITIVE"),
		CATEGORY("CATEGORY_SCENE"),
		GRAPH_PIN_DEFAULT("subSceneName", ""), GRAPH_PIN_NAME("subSceneName", "PIN_SUB_SCENE_NAME"))
	inline bool UnloadAdditive(std::string subSceneName)
	{
		return GraphGameplayLibrary::UnloadAdditiveScene(subSceneName);
	}

	// ── 네트워크 RPC & 상태 노드 (Network) ──
	FUNCTION(GRAPH_CALLABLE("Net.SendServerRpc"), DISPLAY_NAME("NODE_NET_SEND_SERVER_RPC"), CATEGORY("CATEGORY_NETWORK"),
		GRAPH_PIN_DEFAULT("netId", 0), GRAPH_PIN_DEFAULT("rpcName", ""), GRAPH_PIN_DEFAULT("payloadText", ""),
		GRAPH_PIN_NAME("netId", "PIN_NET_ID"), GRAPH_PIN_NAME("rpcName", "PIN_RPC_NAME"),
		GRAPH_PIN_NAME("payloadText", "PIN_PAYLOAD_TEXT"))
	inline bool SendServerRpc(std::int64_t netId, std::string rpcName, std::string payloadText)
	{
		return GraphGameplayLibrary::SendServerRpc(netId, rpcName, payloadText);
	}

	FUNCTION(GRAPH_CALLABLE("Net.SendMulticastRpc"), DISPLAY_NAME("NODE_NET_SEND_MULTICAST_RPC"),
		CATEGORY("CATEGORY_NETWORK"),
		GRAPH_PIN_DEFAULT("netId", 0), GRAPH_PIN_DEFAULT("rpcName", ""), GRAPH_PIN_DEFAULT("payloadText", ""),
		GRAPH_PIN_NAME("netId", "PIN_NET_ID"), GRAPH_PIN_NAME("rpcName", "PIN_RPC_NAME"),
		GRAPH_PIN_NAME("payloadText", "PIN_PAYLOAD_TEXT"))
	inline bool SendMulticastRpc(std::int64_t netId, std::string rpcName, std::string payloadText)
	{
		return GraphGameplayLibrary::SendMulticastRpc(netId, rpcName, payloadText);
	}

	FUNCTION(GRAPH_PURE("Net.IsServer"), DISPLAY_NAME("NODE_NET_IS_SERVER"), CATEGORY("CATEGORY_NETWORK"))
	inline bool IsNetworkServer()
	{
		return GraphGameplayLibrary::IsNetworkServer();
	}

	FUNCTION(GRAPH_PURE("Net.IsClient"), DISPLAY_NAME("NODE_NET_IS_CLIENT"), CATEGORY("CATEGORY_NETWORK"))
	inline bool IsNetworkClient()
	{
		return GraphGameplayLibrary::IsNetworkClient();
	}

	FUNCTION(GRAPH_PURE("Net.GetSimulatedLatency"), DISPLAY_NAME("NODE_NET_GET_SIMULATED_LATENCY"),
		CATEGORY("CATEGORY_NETWORK"))
	inline float GetSimulatedLatency()
	{
		return GraphGameplayLibrary::GetNetworkSimulatedLatencyMs();
	}

	// ── 카메라 시퀀서 제어 노드 (Camera) ──
	FUNCTION(GRAPH_CALLABLE("CameraSequencer.Play"), DISPLAY_NAME("NODE_CAMERA_SEQUENCER_PLAY"),
		CATEGORY("CATEGORY_CAMERA"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("startTime", 0.0f), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"),
		GRAPH_PIN_NAME("startTime", "PIN_START_TIME"))
	inline bool PlayCameraSequence(std::int64_t entityId, float startTime)
	{
		return GraphGameplayLibrary::PlayCameraSequence(entityId, startTime);
	}

	FUNCTION(GRAPH_CALLABLE("CameraSequencer.Stop"), DISPLAY_NAME("NODE_CAMERA_SEQUENCER_STOP"),
		CATEGORY("CATEGORY_CAMERA"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline void StopCameraSequence(std::int64_t entityId)
	{
		GraphGameplayLibrary::StopCameraSequence(entityId);
	}

	FUNCTION(GRAPH_PURE("CameraSequencer.IsPlaying"), DISPLAY_NAME("NODE_CAMERA_SEQUENCER_IS_PLAYING"),
		CATEGORY("CATEGORY_CAMERA"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline bool IsCameraSequencePlaying(std::int64_t entityId)
	{
		return GraphGameplayLibrary::IsCameraSequencePlaying(entityId);
	}

	// ── 리소스 팩 마운트 조회 노드 (Resource) ──
	FUNCTION(GRAPH_PURE("Pak.IsMounted"), DISPLAY_NAME("NODE_PAK_IS_MOUNTED"), CATEGORY("CATEGORY_RESOURCE"))
	inline bool IsPakMounted()
	{
		return GraphGameplayLibrary::IsPakMounted();
	}

	FUNCTION(GRAPH_PURE("Pak.HasEntry"), DISPLAY_NAME("NODE_PAK_HAS_ENTRY"), CATEGORY("CATEGORY_RESOURCE"),
		GRAPH_PIN_DEFAULT("uri", ""), GRAPH_PIN_NAME("uri", "PIN_URI"))
	inline bool HasPakEntry(std::string uri)
	{
		return GraphGameplayLibrary::HasPakEntry(uri);
	}

	// ── 씬 전환 페이드 노드 (Scene) ──
	FUNCTION(GRAPH_CALLABLE("Scene.TransitionToScene"), DISPLAY_NAME("NODE_SCENE_TRANSITION_TO_SCENE"),
		CATEGORY("CATEGORY_SCENE"),
		META("Graph.PinAsset.scenePath", "Scene"),
		GRAPH_PIN_DEFAULT("scenePath", ""), GRAPH_PIN_DEFAULT("fadeOutDuration", 0.5f),
		GRAPH_PIN_DEFAULT("fadeInDuration", 0.5f), GRAPH_PIN_NAME("scenePath", "PIN_SCENE_PATH"),
		GRAPH_PIN_NAME("fadeOutDuration", "PIN_FADE_OUT_DURATION"), GRAPH_PIN_NAME("fadeInDuration", "PIN_FADE_IN_DURATION"))
	inline bool TransitionToScene(std::string scenePath, float fadeOutDuration, float fadeInDuration)
	{
		return GraphGameplayLibrary::TransitionToScene(scenePath, fadeOutDuration, fadeInDuration);
	}

	FUNCTION(GRAPH_PURE("Scene.IsTransitioning"), DISPLAY_NAME("NODE_SCENE_IS_TRANSITIONING"), CATEGORY("CATEGORY_SCENE"))
	inline bool IsSceneTransitioning()
	{
		return GraphGameplayLibrary::IsSceneTransitioning();
	}

	// ── BGM 크로스페이드 / 정지 노드 (Audio) ──
	FUNCTION(GRAPH_CALLABLE("Audio.CrossfadeBGM"), DISPLAY_NAME("NODE_AUDIO_CROSSFADE_BGM"), CATEGORY("CATEGORY_AUDIO"),
		META("Graph.PinAsset.audioPath", "Audio"),
		GRAPH_PIN_DEFAULT("audioPath", ""), GRAPH_PIN_DEFAULT("fadeDuration", 1.0f), GRAPH_PIN_DEFAULT("volume", 1.0f),
		GRAPH_PIN_NAME("audioPath", "PIN_AUDIO_PATH"), GRAPH_PIN_NAME("fadeDuration", "PIN_FADE_DURATION"),
		GRAPH_PIN_NAME("volume", "PIN_VOLUME"))
	inline bool CrossfadeBGMByPath(std::string audioPath, float fadeDuration, float volume)
	{
		return GraphGameplayLibrary::CrossfadeBGMByPath(audioPath, fadeDuration, volume);
	}

	FUNCTION(GRAPH_CALLABLE("Audio.StopBGM"), DISPLAY_NAME("NODE_AUDIO_STOP_BGM"), CATEGORY("CATEGORY_AUDIO"))
	inline void StopBGM()
	{
		GraphGameplayLibrary::StopBGM();
	}

	FUNCTION(GRAPH_PURE("Audio.IsBGMPlaying"), DISPLAY_NAME("NODE_AUDIO_IS_BGM_PLAYING"), CATEGORY("CATEGORY_AUDIO"))
	inline bool IsBGMPlaying()
	{
		return GraphGameplayLibrary::IsBGMPlaying();
	}

	FUNCTION(GRAPH_PURE("Audio.IsBGMCrossfading"), DISPLAY_NAME("NODE_AUDIO_IS_BGM_CROSSFADING"),
		CATEGORY("CATEGORY_AUDIO"))
	inline bool IsBGMCrossfading()
	{
		return GraphGameplayLibrary::IsBGMCrossfading();
	}

	FUNCTION(GRAPH_CALLABLE("Audio.SetSoundConcurrency"), DISPLAY_NAME("NODE_AUDIO_SET_SOUND_CONCURRENCY"), CATEGORY("CATEGORY_AUDIO"),
		META("Graph.PinAsset.audioPath", "Audio"),
		GRAPH_PIN_DEFAULT("audioPath", ""), GRAPH_PIN_DEFAULT("maxConcurrentVoices", 0), GRAPH_PIN_DEFAULT("minRetriggerInterval", 0.0f),
		GRAPH_PIN_NAME("audioPath", "PIN_AUDIO_PATH"), GRAPH_PIN_NAME("maxConcurrentVoices", "PIN_MAX_CONCURRENT_VOICES"),
		GRAPH_PIN_NAME("minRetriggerInterval", "PIN_MIN_RETRIGGER_INTERVAL"))
	inline bool SetSoundConcurrencyByPath(std::string audioPath, std::int64_t maxConcurrentVoices, float minRetriggerInterval)
	{
		return GraphGameplayLibrary::SetSoundConcurrencyByPath(audioPath, static_cast<int32>(maxConcurrentVoices), minRetriggerInterval);
	}

	// ── 게임패드 진동 노드 (Input) ──
	FUNCTION(GRAPH_CALLABLE("Input.SetGamepadRumble"), DISPLAY_NAME("NODE_INPUT_SET_GAMEPAD_RUMBLE"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_DEFAULT("lowFreq", 0.5f), GRAPH_PIN_DEFAULT("highFreq", 0.5f), GRAPH_PIN_DEFAULT("durationMs", 200),
		GRAPH_PIN_DEFAULT("gamepadIndex", 0), GRAPH_PIN_NAME("lowFreq", "PIN_LOW_FREQ"),
		GRAPH_PIN_NAME("highFreq", "PIN_HIGH_FREQ"), GRAPH_PIN_NAME("durationMs", "PIN_DURATION_MS"),
		GRAPH_PIN_NAME("gamepadIndex", "PIN_GAMEPAD_INDEX"))
	inline bool SetGamepadRumble(float lowFreq, float highFreq, std::int64_t durationMs, std::int64_t gamepadIndex)
	{
		if (durationMs < 0 || durationMs > std::numeric_limits<int32>::max() ||
			gamepadIndex < 0 || gamepadIndex > std::numeric_limits<int32>::max())
		{
			return false;
		}
		return GraphGameplayLibrary::SetGamepadRumble(
			lowFreq, highFreq, static_cast<int32>(durationMs), static_cast<int32>(gamepadIndex));
	}

	// 액션 맵이 꺼져 있으면 {0, 0}. 위쪽이 +y가 되도록 SDL의 y 부호를 뒤집는다.
	FUNCTION(GRAPH_PURE("Input.GetGamepadStick"), DISPLAY_NAME("NODE_INPUT_GET_GAMEPAD_STICK"), CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_NAME("mapId", "PIN_INPUT_MAP_ID"), GRAPH_PIN_DEFAULT("mapId", "Gameplay"),
		GRAPH_PIN_DEFAULT("rightStick", false), GRAPH_PIN_NAME("rightStick", "PIN_RIGHT_STICK"))
		inline std::array<float, 2> GetGamepadStick(std::string mapId, bool rightStick)
	{
		const vec2 stick = InputManager::Get().GetActionMapGamepadStick(mapId, rightStick);
		return { stick.x, -stick.y };
	}

	// 트리거는 액션 맵과 무관한 원시 값(0~1)이다. 연결되지 않은 패드는 0.
	FUNCTION(GRAPH_PURE("Input.GetGamepadTrigger"), DISPLAY_NAME("NODE_INPUT_GET_GAMEPAD_TRIGGER"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_DEFAULT("rightTrigger", false), GRAPH_PIN_DEFAULT("gamepadIndex", 0),
		GRAPH_PIN_NAME("rightTrigger", "PIN_RIGHT_TRIGGER"), GRAPH_PIN_NAME("gamepadIndex", "PIN_GAMEPAD_INDEX"))
		inline float GetGamepadTrigger(bool rightTrigger, std::int64_t gamepadIndex)
	{
		if (gamepadIndex < 0 || gamepadIndex >= static_cast<std::int64_t>(InputManager::MaxGamepads)) return 0.0f;
		const auto& input = InputManager::Get();
		const auto index = static_cast<uint32>(gamepadIndex);
		return rightTrigger ? input.GetGamepadRightTrigger(index) : input.GetGamepadLeftTrigger(index);
	}

	FUNCTION(GRAPH_PURE("Input.IsGamepadConnected"), DISPLAY_NAME("NODE_INPUT_IS_GAMEPAD_CONNECTED"),
		CATEGORY("CATEGORY_INPUT"),
		GRAPH_PIN_DEFAULT("gamepadIndex", 0), GRAPH_PIN_NAME("gamepadIndex", "PIN_GAMEPAD_INDEX"))
		inline bool IsGamepadConnected(std::int64_t gamepadIndex)
	{
		if (gamepadIndex < 0 || gamepadIndex >= static_cast<std::int64_t>(InputManager::MaxGamepads)) return false;
		return InputManager::Get().IsGamepadConnected(static_cast<uint32>(gamepadIndex));
	}

	// ── 데이터 테이블 노드 (DataTable) ──
	FUNCTION(GRAPH_CALLABLE("DataTable.LoadCsv"), DISPLAY_NAME("NODE_DATA_TABLE_LOAD_CSV"),
		CATEGORY("CATEGORY_DATA_TABLE"),
		META("Graph.PinAsset.filePath", "Csv"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("filePath", ""), GRAPH_PIN_DEFAULT("keyColumn", "Id"),
		GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("filePath", "PIN_FILE_PATH"),
		GRAPH_PIN_NAME("keyColumn", "PIN_KEY_COLUMN"))
	inline bool LoadDataTableCsv(std::string tableId, std::string filePath, std::string keyColumn)
	{
		return GraphGameplayLibrary::LoadDataTableCsv(tableId, filePath, keyColumn);
	}

	FUNCTION(GRAPH_PURE("DataTable.EqualsString"), DISPLAY_NAME("NODE_DATA_TABLE_EQUALS_STRING"),
		CATEGORY("CATEGORY_DATA_TABLE"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_DEFAULT("column", ""),
		GRAPH_PIN_DEFAULT("expectedValue", ""), GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("column", "PIN_COLUMN"), GRAPH_PIN_NAME("expectedValue", "PIN_EXPECTED_VALUE"))
	inline bool DataTableStringEquals(std::string tableId, std::string key, std::string column, std::string expectedValue)
	{
		return GraphGameplayLibrary::GetDataTableString(tableId, key, column, "") == expectedValue;
	}

	FUNCTION(GRAPH_PURE("DataTable.GetInt"), DISPLAY_NAME("NODE_DATA_TABLE_GET_INT"), CATEGORY("CATEGORY_DATA_TABLE"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_DEFAULT("column", ""),
		GRAPH_PIN_DEFAULT("defaultValue", 0), GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("column", "PIN_COLUMN"), GRAPH_PIN_NAME("defaultValue", "PIN_DEFAULT_VALUE"))
	inline std::int64_t GetDataTableInt(std::string tableId, std::string key, std::string column, std::int64_t defaultValue)
	{
		return GraphGameplayLibrary::GetDataTableInt(tableId, key, column, defaultValue);
	}

	FUNCTION(GRAPH_PURE("DataTable.GetFloat"), DISPLAY_NAME("NODE_DATA_TABLE_GET_FLOAT"), CATEGORY("CATEGORY_DATA_TABLE"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_DEFAULT("column", ""),
		GRAPH_PIN_DEFAULT("defaultValue", 0.0f), GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("column", "PIN_COLUMN"), GRAPH_PIN_NAME("defaultValue", "PIN_DEFAULT_VALUE"))
	inline float GetDataTableFloat(std::string tableId, std::string key, std::string column, float defaultValue)
	{
		return GraphGameplayLibrary::GetDataTableFloat(tableId, key, column, defaultValue);
	}

	FUNCTION(GRAPH_PURE("DataTable.GetBool"), DISPLAY_NAME("NODE_DATA_TABLE_GET_BOOL"), CATEGORY("CATEGORY_DATA_TABLE"),
		GRAPH_PIN_DEFAULT("tableId", ""), GRAPH_PIN_DEFAULT("key", ""), GRAPH_PIN_DEFAULT("column", ""),
		GRAPH_PIN_DEFAULT("defaultValue", false), GRAPH_PIN_NAME("tableId", "PIN_TABLE_ID"), GRAPH_PIN_NAME("key", "PIN_KEY"),
		GRAPH_PIN_NAME("column", "PIN_COLUMN"), GRAPH_PIN_NAME("defaultValue", "PIN_DEFAULT_VALUE"))
	inline bool GetDataTableBool(std::string tableId, std::string key, std::string column, bool defaultValue)
	{
		return GraphGameplayLibrary::GetDataTableBool(tableId, key, column, defaultValue);
	}

	// ── 전투 피드백 노드 (Combat) ──
	FUNCTION(GRAPH_CALLABLE("Combat.TriggerHitstop"), DISPLAY_NAME("NODE_COMBAT_TRIGGER_HITSTOP"),
		CATEGORY("CATEGORY_COMBAT"),
		GRAPH_PIN_DEFAULT("duration", 0.08f), GRAPH_PIN_DEFAULT("timeScale", 0.0f),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"), GRAPH_PIN_NAME("timeScale", "PIN_TIME_SCALE"))
	inline void TriggerHitstop(float duration, float timeScale)
	{
		GraphGameplayLibrary::TriggerHitstop(duration, timeScale);
	}

	FUNCTION(GRAPH_PURE("Combat.IsHitstopActive"), DISPLAY_NAME("NODE_COMBAT_IS_HITSTOP_ACTIVE"),
		CATEGORY("CATEGORY_COMBAT"))
	inline bool IsHitstopActive()
	{
		return GraphGameplayLibrary::IsHitstopActive();
	}

	FUNCTION(GRAPH_CALLABLE("Combat.TriggerCameraShake"), DISPLAY_NAME("NODE_COMBAT_TRIGGER_CAMERA_SHAKE"),
		CATEGORY("CATEGORY_COMBAT"),
		GRAPH_PIN_DEFAULT("intensity", 0.5f), GRAPH_PIN_DEFAULT("duration", 0.25f), GRAPH_PIN_DEFAULT("frequency", 25.0f),
		GRAPH_PIN_NAME("intensity", "PIN_INTENSITY"), GRAPH_PIN_NAME("duration", "PIN_DURATION"),
		GRAPH_PIN_NAME("frequency", "PIN_FREQUENCY"))
	inline void TriggerCameraShake(float intensity, float duration, float frequency)
	{
		GraphGameplayLibrary::TriggerCameraShake(intensity, duration, frequency);
	}

	FUNCTION(GRAPH_PURE("Combat.IsCameraShakeActive"), DISPLAY_NAME("NODE_COMBAT_IS_CAMERA_SHAKE_ACTIVE"),
		CATEGORY("CATEGORY_COMBAT"))
	inline bool IsCameraShakeActive()
	{
		return GraphGameplayLibrary::IsCameraShakeActive();
	}

	// ── 퀘스트 노드 (Quest) ──
	FUNCTION(GRAPH_CALLABLE("Quest.Start"), DISPLAY_NAME("NODE_QUEST_START"), CATEGORY("CATEGORY_QUEST"),
		GRAPH_PIN_DEFAULT("questId", ""), GRAPH_PIN_DEFAULT("targetCount", 1), GRAPH_PIN_NAME("questId", "PIN_QUEST_ID"),
		GRAPH_PIN_NAME("targetCount", "PIN_TARGET_COUNT"))
	inline bool StartQuest(std::string questId, std::int64_t targetCount)
	{
		return GraphGameplayLibrary::StartQuest(questId, targetCount);
	}

	FUNCTION(GRAPH_CALLABLE("Quest.Advance"), DISPLAY_NAME("NODE_QUEST_ADVANCE"), CATEGORY("CATEGORY_QUEST"),
		GRAPH_PIN_DEFAULT("questId", ""), GRAPH_PIN_DEFAULT("delta", 1), GRAPH_PIN_NAME("questId", "PIN_QUEST_ID"),
		GRAPH_PIN_NAME("delta", "PIN_DELTA"))
	inline bool AdvanceQuest(std::string questId, std::int64_t delta)
	{
		return GraphGameplayLibrary::AdvanceQuest(questId, delta);
	}

	FUNCTION(GRAPH_CALLABLE("Quest.Fail"), DISPLAY_NAME("NODE_QUEST_FAIL"), CATEGORY("CATEGORY_QUEST"),
		GRAPH_PIN_DEFAULT("questId", ""), GRAPH_PIN_NAME("questId", "PIN_QUEST_ID"))
	inline bool FailQuest(std::string questId)
	{
		return GraphGameplayLibrary::FailQuest(questId);
	}

	FUNCTION(GRAPH_PURE("Quest.IsCompleted"), DISPLAY_NAME("NODE_QUEST_IS_COMPLETED"), CATEGORY("CATEGORY_QUEST"),
		GRAPH_PIN_DEFAULT("questId", ""), GRAPH_PIN_NAME("questId", "PIN_QUEST_ID"))
	inline bool IsQuestCompleted(std::string questId)
	{
		return GraphGameplayLibrary::IsQuestCompleted(questId);
	}

	// ── UI 트윈 & 투영 노드 (UI) ──
	FUNCTION(GRAPH_CALLABLE("UI.PunchScale"), DISPLAY_NAME("NODE_UI_PUNCH_SCALE"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("peakScale", 1.25f), GRAPH_PIN_DEFAULT("duration", 0.25f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("peakScale", "PIN_PEAK_SCALE"),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"))
	inline bool UIPunchScale(std::int64_t entityId, float peakScale, float duration)
	{
		return GraphGameplayLibrary::UIPunchScale(entityId, peakScale, duration);
	}

	FUNCTION(GRAPH_CALLABLE("UI.FadeAlpha"), DISPLAY_NAME("NODE_UI_FADE_ALPHA"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("fromAlpha", 0.0f), GRAPH_PIN_DEFAULT("toAlpha", 1.0f),
		GRAPH_PIN_DEFAULT("duration", 0.25f), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"),
		GRAPH_PIN_NAME("fromAlpha", "PIN_FROM_ALPHA"), GRAPH_PIN_NAME("toAlpha", "PIN_TO_ALPHA"),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"))
	inline bool UIFadeAlpha(std::int64_t entityId, float fromAlpha, float toAlpha, float duration)
	{
		return GraphGameplayLibrary::UIFadeAlpha(entityId, fromAlpha, toAlpha, duration);
	}

	FUNCTION(GRAPH_CALLABLE("UI.MoveOffset"), DISPLAY_NAME("NODE_UI_MOVE_OFFSET"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_DEFAULT("duration", 0.25f), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"),
		GRAPH_PIN_NAME("fromOffset", "PIN_FROM_OFFSET"), GRAPH_PIN_NAME("toOffset", "PIN_TO_OFFSET"),
		GRAPH_PIN_NAME("duration", "PIN_DURATION"))
	inline bool UIMoveOffset(std::int64_t entityId, std::array<float, 2> fromOffset, std::array<float, 2> toOffset, float duration)
	{
		return GraphGameplayLibrary::UIMoveOffset(
			entityId, vec2(fromOffset[0], fromOffset[1]), vec2(toOffset[0], toOffset[1]), duration);
	}

	FUNCTION(GRAPH_CALLABLE("UI.StopTweens"), DISPLAY_NAME("NODE_UI_STOP_TWEENS"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_DEFAULT("entityId", -1), GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"))
	inline void UIStopTweens(std::int64_t entityId)
	{
		GraphGameplayLibrary::UIStopTweens(entityId);
	}

	FUNCTION(GRAPH_PURE("UI.WorldToScreen"), DISPLAY_NAME("NODE_UI_WORLD_TO_SCREEN"), CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_NAME("worldPos", "PIN_WORLD_POS"), GRAPH_PIN_NAME("viewportSize", "PIN_VIEWPORT_SIZE"))
	inline std::array<float, 2> UIWorldToScreen(std::array<float, 3> worldPos, std::array<float, 2> viewportSize)
	{
		const vec2 screenPos = GraphGameplayLibrary::UIWorldToScreen(
			vec3(worldPos[0], worldPos[1], worldPos[2]),
			vec2(viewportSize[0], viewportSize[1]));
		return { screenPos.x, screenPos.y };
	}

	FUNCTION(GRAPH_PURE("UI.IsWorldPointInFront"), DISPLAY_NAME("NODE_UI_IS_WORLD_POINT_IN_FRONT"),
		CATEGORY("CATEGORY_UI"),
		GRAPH_PIN_NAME("worldPos", "PIN_WORLD_POS"), GRAPH_PIN_NAME("viewportSize", "PIN_VIEWPORT_SIZE"))
	inline bool UIIsWorldPointInFront(std::array<float, 3> worldPos, std::array<float, 2> viewportSize)
	{
		return GraphGameplayLibrary::UIIsWorldPointInFront(
			vec3(worldPos[0], worldPos[1], worldPos[2]),
			vec2(viewportSize[0], viewportSize[1]));
	}

	// ── 인벤토리 노드 (Inventory) ──
	FUNCTION(GRAPH_CALLABLE("Inventory.AddItem"), DISPLAY_NAME("NODE_INVENTORY_ADD_ITEM"), CATEGORY("CATEGORY_INVENTORY"),
		GRAPH_PIN_DEFAULT("itemId", ""), GRAPH_PIN_DEFAULT("count", 1), GRAPH_PIN_DEFAULT("maxStack", 99),
		GRAPH_PIN_NAME("itemId", "PIN_ITEM_ID"), GRAPH_PIN_NAME("count", "PIN_COUNT"),
		GRAPH_PIN_NAME("maxStack", "PIN_MAX_STACK"))
	inline std::int64_t AddInventoryItem(std::string itemId, std::int64_t count, std::int64_t maxStack)
	{
		return GraphGameplayLibrary::AddInventoryItem(itemId, count, maxStack);
	}

	FUNCTION(GRAPH_CALLABLE("Inventory.RemoveItem"), DISPLAY_NAME("NODE_INVENTORY_REMOVE_ITEM"),
		CATEGORY("CATEGORY_INVENTORY"),
		GRAPH_PIN_DEFAULT("itemId", ""), GRAPH_PIN_DEFAULT("count", 1), GRAPH_PIN_NAME("itemId", "PIN_ITEM_ID"),
		GRAPH_PIN_NAME("count", "PIN_COUNT"))
	inline std::int64_t RemoveInventoryItem(std::string itemId, std::int64_t count)
	{
		return GraphGameplayLibrary::RemoveInventoryItem(itemId, count);
	}

	FUNCTION(GRAPH_PURE("Inventory.GetItemCount"), DISPLAY_NAME("NODE_INVENTORY_GET_ITEM_COUNT"),
		CATEGORY("CATEGORY_INVENTORY"),
		GRAPH_PIN_DEFAULT("itemId", ""), GRAPH_PIN_NAME("itemId", "PIN_ITEM_ID"))
	inline std::int64_t GetInventoryItemCount(std::string itemId)
	{
		return GraphGameplayLibrary::GetInventoryItemCount(itemId);
	}

	FUNCTION(GRAPH_CALLABLE("Inventory.Clear"), DISPLAY_NAME("NODE_INVENTORY_CLEAR"), CATEGORY("CATEGORY_INVENTORY"))
	inline void ClearInventory()
	{
		GraphGameplayLibrary::ClearInventory();
	}

	// ── 내비게이션 그리드 동적 장애물 노드 (NavGrid) ──
	FUNCTION(GRAPH_CALLABLE("NavGrid.SetObstacleBox"), DISPLAY_NAME("NODE_NAV_GRID_SET_OBSTACLE_BOX"),
		CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("addObstacle", true), GRAPH_PIN_NAME("minBounds", "PIN_MIN_BOUNDS"),
		GRAPH_PIN_NAME("maxBounds", "PIN_MAX_BOUNDS"), GRAPH_PIN_NAME("addObstacle", "PIN_ADD_OBSTACLE"))
	inline std::int64_t SetNavGridObstacleBox(std::array<float, 3> minBounds, std::array<float, 3> maxBounds, bool addObstacle)
	{
		return GraphGameplayLibrary::SetNavGridObstacleBox(
			vec3(minBounds[0], minBounds[1], minBounds[2]),
			vec3(maxBounds[0], maxBounds[1], maxBounds[2]),
			addObstacle);
	}

	FUNCTION(GRAPH_CALLABLE("NavGrid.SetObstacleCircle"), DISPLAY_NAME("NODE_NAV_GRID_SET_OBSTACLE_CIRCLE"),
		CATEGORY("CATEGORY_NAVIGATION"),
		GRAPH_PIN_DEFAULT("radius", 1.0f), GRAPH_PIN_DEFAULT("addObstacle", true), GRAPH_PIN_NAME("center", "PIN_CENTER"),
		GRAPH_PIN_NAME("radius", "PIN_RADIUS"), GRAPH_PIN_NAME("addObstacle", "PIN_ADD_OBSTACLE"))
	inline std::int64_t SetNavGridObstacleCircle(std::array<float, 3> center, float radius, bool addObstacle)
	{
		return GraphGameplayLibrary::SetNavGridObstacleCircle(
			vec3(center[0], center[1], center[2]),
			radius,
			addObstacle);
	}

	FUNCTION(GRAPH_CALLABLE("NavGrid.ClearObstacles"), DISPLAY_NAME("NODE_NAV_GRID_CLEAR_OBSTACLES"),
		CATEGORY("CATEGORY_NAVIGATION"))
	inline void ClearNavGridObstacles()
	{
		GraphGameplayLibrary::ClearNavGridObstacles();
	}

	// ── 엔티티별 히트스톱 노드: entityId 0은 현재 엔티티. 그 엔티티 계층의 Animator·타임라인만 느려진다 ──
	FUNCTION(GRAPH_CALLABLE("Combat.TriggerEntityHitstop"), DISPLAY_NAME("NODE_COMBAT_TRIGGER_ENTITY_HITSTOP"),
		CATEGORY("CATEGORY_COMBAT"),
		GRAPH_PIN_DEFAULT("entityId", 0), GRAPH_PIN_DEFAULT("duration", 0.08f), GRAPH_PIN_DEFAULT("timeScale", 0.0f),
		GRAPH_PIN_NAME("entityId", "PIN_ENTITY_ID"), GRAPH_PIN_NAME("duration", "PIN_DURATION"),
		GRAPH_PIN_NAME("timeScale", "PIN_TIME_SCALE"))
	inline void TriggerEntityHitstop(std::int64_t entityId, float duration, float timeScale)
	{
		Scene* scene = GraphSystem::GetCurrentScene();
		if (!scene || entityId < 0 || entityId > static_cast<std::int64_t>(std::numeric_limits<uint32>::max())) return;
		const entt::entity target = entityId == 0 ? GraphSystem::GetCurrentEntity() : static_cast<entt::entity>(static_cast<uint32>(entityId));
		if (target == entt::null) return;
		CombatEffectService::TriggerEntityHitstop(scene->GetRegistry(), std::span<const entt::entity>(&target, 1), duration, timeScale);
	}

	// ── 네트워크 노드 보강 (Network) ──
	FUNCTION(GRAPH_PURE("Net.IsLocallyControlled"), DISPLAY_NAME("NODE_NET_IS_LOCALLY_CONTROLLED"), CATEGORY("CATEGORY_NETWORK"))
	inline bool IsNetworkLocallyControlled()
	{
#if !defined(__EMSCRIPTEN__)
		const auto* net = NetworkSystem::GetActive();
		if (!net || net->GetDriver().GetNetworkMode() == Network::ENetworkMode::Standalone)
			return true;

		Scene* scene = GraphSystem::GetCurrentScene();
		const entt::entity entity = GraphSystem::GetCurrentEntity();
		if (!scene || entity == entt::null || !scene->GetRegistry().valid(entity))
			return false;

		const auto* netId = TryGetEnabledComponent<NetworkIdentityComponent>(scene->GetRegistry(), entity);
		if (!netId)
			return true;

		return netId->IsLocallyControlled(net->GetDriver().GetLocalClientId());
#else
		return true;
#endif
	}
}
