#include "SceneViewportPanel.h"
#include "SceneManager.h"
#include "Scene.h"
#include "NotificationManager.h"
#include "NavGrid.h"
#include "NavMesh.h"
#include "NavigationSystem.h"
#include "PIEManager.h"
#include "BoundingBox.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <future>

bool SceneViewportPanel::HasActiveNavGrid() const
{
	Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene) return false;

	if (Engine::NavigationSystem::GetSceneNavGrid(scene))
		return true;

	if (const auto* ctxGrid = scene->GetRegistry().ctx().find<std::shared_ptr<Engine::NavGrid>>())
		return ctxGrid->operator bool();

	return false;
}

void SceneViewportPanel::BakeSceneNavGrid()
{
	Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene)
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.NavGridTitle"), LOCAL("Viewport.NavGridNoActiveScene"), ELogLevel::Warn, 3.0f);
		return;
	}

	BoundingBox sceneBounds;
	int32 width = 64;
	int32 height = 64;
	f32 cellSize = 0.5f;
	vec3 origin(-16.0f, 0.0f, -16.0f);

	if (Engine::NavGrid::CalculateSceneBounds(*scene, sceneBounds))
	{
		constexpr f32 margin = 2.0f;
		const vec3 minPt = sceneBounds.min - vec3(margin, 0.0f, margin);
		const vec3 maxPt = sceneBounds.max + vec3(margin, 0.0f, margin);

		const f32 spanX = maxPt.x - minPt.x;
		const f32 spanZ = maxPt.z - minPt.z;

		width = static_cast<int32>(std::ceil(spanX / cellSize));
		height = static_cast<int32>(std::ceil(spanZ / cellSize));

		width = std::clamp(width, 16, 512);
		height = std::clamp(height, 16, 512);

		origin = vec3(minPt.x, minPt.y, minPt.z);
	}

	auto navGrid = std::make_shared<Engine::NavGrid>(width, height, cellSize, origin);
	navGrid->BakeObstaclesFromScene(*scene, 0.4f);

	Engine::NavigationSystem::SetSceneNavGrid(scene, navGrid);

	// 베이크 완료 시 오버레이 시각화 활성화
	m_DebugRenderer.SetShowNavGridOverlay(true);

	// 장애물 셀 카운트 집계
	int32 obstacleCount = 0;
	for (int32 z = 0; z < height; ++z)
	{
		for (int32 x = 0; x < width; ++x)
		{
			if (!navGrid->IsWalkable(x, z))
			{
				++obstacleCount;
			}
		}
	}

	const std::string msg = LOCAL_FMT("Viewport.NavGridBakedMessage", width, height, obstacleCount, cellSize);

	NotificationManager::Get().AddNotification(
		LOCAL("Viewport.NavGridBakeTitle"), msg, ELogLevel::Info, 4.0f);
}

bool SceneViewportPanel::HasActiveNavMesh() const
{
	Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene) return false;

	if (Engine::NavigationSystem::GetSceneNavMesh(scene))
		return true;

	if (const auto* ctxNavMesh = scene->GetRegistry().ctx().find<std::shared_ptr<Engine::NavMesh>>())
		return ctxNavMesh->operator bool();

	return false;
}

void SceneViewportPanel::BakeSceneNavMesh()
{
	if (m_NavMeshBake.Active || s_NavMeshBakeInProgress.load(std::memory_order_relaxed))
		return;

	Engine::Scene* scene = SceneManager::Get().GetCurrentScene();
	if (!scene)
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.NavMeshTitle"), LOCAL("Viewport.NavMeshNoActiveScene"), ELogLevel::Warn, 3.0f);
		return;
	}

	Engine::NavMeshBuildInput input;
	if (!input.CollectFromScene(*scene))
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.NavMeshBakeTitle"), LOCAL("Viewport.NavMeshBakeFailedMessage"), ELogLevel::Warn, 4.0f);
		return;
	}

	m_NavMeshBake.Active = true;
	m_NavMeshBake.StartedInEdit = PIEManager::Get().IsEditing();
	m_NavMeshBake.TargetScene = scene;
	s_NavMeshBakeInProgress.store(true, std::memory_order_relaxed);

	m_NavMeshBake.Future = std::async(std::launch::async, [buildInput = std::move(input)]() -> NavMeshBakeResult
	{
		NavMeshBakeResult result;
		auto navMesh = std::make_shared<Engine::NavMesh>();
		if (navMesh->Build(buildInput))
		{
			result.Success = true;
			result.NavMesh = std::move(navMesh);
		}
		return result;
	});
}

void SceneViewportPanel::PollNavMeshBake()
{
	if (!m_NavMeshBake.Active)
		return;

	if (!m_NavMeshBake.Future.valid())
	{
		m_NavMeshBake.Active = false;
		m_NavMeshBake.TargetScene = nullptr;
		s_NavMeshBakeInProgress.store(false, std::memory_order_relaxed);
		return;
	}

	// PIE 정지는 같은 문서를 스냅샷의 새 씬 객체로 바꾼다. 편집 중 시작한 베이크의 대상을 복원된 씬으로 옮긴다.
	const bool editing = PIEManager::Get().IsEditing();
	if (m_NavMeshBake.StartedInEdit && !editing)
		m_NavMeshBake.SawPlay = true;
	else if (m_NavMeshBake.SawPlay && editing)
	{
		m_NavMeshBake.TargetScene = SceneManager::Get().GetCurrentScene();
		m_NavMeshBake.SawPlay = false;
	}

	if (m_NavMeshBake.Future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		return;

	NavMeshBakeResult result = m_NavMeshBake.Future.get();
	Engine::Scene* targetScene = m_NavMeshBake.TargetScene;
	const bool keepAfterPlay = m_NavMeshBake.StartedInEdit && !editing;
	m_NavMeshBake.Active = false;
	m_NavMeshBake.TargetScene = nullptr;
	m_NavMeshBake.SawPlay = false;
	s_NavMeshBakeInProgress.store(false, std::memory_order_relaxed);

	if (!result.Success || !result.NavMesh)
	{
		NotificationManager::Get().AddNotification(
			LOCAL("Viewport.NavMeshBakeTitle"), LOCAL("Viewport.NavMeshBakeFailedMessage"), ELogLevel::Warn, 4.0f);
		return;
	}

	// 플레이 중 끝난 편집 베이크는 정지 후 복원되는 씬에 남긴다. 플레이 중 씬 전환이 있어도 같다.
	if (keepAfterPlay)
		PIEManager::Get().KeepNavMeshAfterPlay(*result.NavMesh);

	Engine::Scene* currentScene = SceneManager::Get().GetCurrentScene();
	if (!currentScene || currentScene != targetScene)
	{
		if (!keepAfterPlay)
			NotificationManager::Get().AddNotification(
				LOCAL("Viewport.NavMeshBakeTitle"), LOCAL("Viewport.NavMeshBakeDiscardedMessage"), ELogLevel::Warn, 5.0f);
		return;
	}

	Engine::NavigationSystem::SetSceneNavMesh(currentScene, result.NavMesh);
	m_DebugRenderer.SetShowNavMeshOverlay(true);

	// 베이크 진단(NAV-L01): 단계별 시간으로 병합·공간 해시(4단계)의 필요 여부를 판단한다.
	const auto& stats = result.NavMesh->GetData().stats;
	const f64 buildMs = stats.triangleMs + stats.sharedEdgeMs + stats.stepEdgeMs + stats.landingMs;
	BAM_LOG(Info, "Editor", "Navigation",
		"NavMesh bake: terrains={}, colliders={}, inputTris={}, slopeRejected={}, polygons={}, vertices={}, "
		"collect={:.1f} ms, triangles={:.1f} ms, sharedEdges={:.1f} ms, stepEdges={:.1f} ms, landing={:.1f} ms",
		stats.terrainCount, stats.colliderCount, stats.inputTriangles, stats.slopeRejected,
		result.NavMesh->GetPolygonCount(), result.NavMesh->GetVertexCount(),
		stats.collectMs, stats.triangleMs, stats.sharedEdgeMs, stats.stepEdgeMs, stats.landingMs);
	const std::string msg = LOCAL_FMT("Viewport.NavMeshBakedMessage", result.NavMesh->GetPolygonCount(),
		result.NavMesh->GetVertexCount(), stats.slopeRejected, static_cast<int64>(stats.collectMs + buildMs));
	NotificationManager::Get().AddNotification(
		LOCAL("Viewport.NavMeshBakeTitle"), msg, ELogLevel::Info, 4.0f);
}

void SceneViewportPanel::CancelNavMeshBake()
{
	if (m_NavMeshBake.Future.valid())
		m_NavMeshBake.Future.wait();
	if (m_NavMeshBake.Active)
		s_NavMeshBakeInProgress.store(false, std::memory_order_relaxed);
	m_NavMeshBake.Active = false;
	m_NavMeshBake.TargetScene = nullptr;
	m_NavMeshBake.SawPlay = false;
	m_NavMeshBake.Future = {};
}
