#pragma once

#include "GraphAnnotations.h"
#include "GraphGameplayApi.h"
#include <cstdint>
#include <string>

namespace Engine::GraphGameplay
{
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
}
