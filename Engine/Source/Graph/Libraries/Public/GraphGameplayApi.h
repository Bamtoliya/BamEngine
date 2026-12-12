#pragma once

#include "Engine_API.h"
#include "Types.h"
#include <entt/entity/entity.hpp>
#include <string>

namespace Engine
{
	class Scene;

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
