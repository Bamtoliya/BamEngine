#include "NavGrid.h"
#include "NavMesh.h"
#include "NavigationQuery.h"
#include "RigidBodyComponent.h"
#include "NavAgentComponent.h"
#include "AIPerceptionComponent.h"
#include "NavigationSystem.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "TransformSystem.h"
#include "ColliderComponent.h"
#include "Collider2DComponent.h"
#if BAM_WITH_TILEMAP_MODULE
#include "TilemapComponent.h"
#endif
#include "RigidBody2DComponent.h"
#include "KinematicCharacterSystem.h"
#include "TerrainComponent.h"
#include "TagComponent.h"

#include <iostream>
#include <memory>
#include <cmath>
#include <filesystem>
#include <vector>

namespace
{
	using namespace Engine;

	struct ReleaseObject
	{
		void operator()(Base* object) const
		{
			if (object)
			{
				object->Release();
			}
		}
	};

	bool TestNavGridAStar()
	{
		// 1-1. 평탄한 열린 공간 경로 탐색
		NavGrid openGrid(20, 20, 1.0f, vec3(0.0f));
		if (openGrid.GetWidth() != 20 || openGrid.GetHeight() != 20 || openGrid.GetCellSize() != 1.0f)
		{
			std::cerr << "NavGrid dimension or cell size mismatch.\n";
			return false;
		}

		std::vector<vec3> waypoints;
		const vec3 start(1.5f, 0.0f, 1.5f);
		const vec3 goal(18.5f, 0.0f, 18.5f);

		if (!openGrid.FindPath(start, goal, waypoints))
		{
			std::cerr << "Failed to find path in open grid.\n";
			return false;
		}

		if (waypoints.empty() || glm::distance(waypoints.back(), goal) > 1e-3f)
		{
			std::cerr << "Goal waypoint is incorrect in open grid path.\n";
			return false;
		}

		// 1-2. 장애물 우회 경로 탐색 (Wall 우회)
		NavGrid obstacleGrid(11, 11, 1.0f, vec3(0.0f));
		// z = 5에 x = 1..9 장애물 배치 (x = 0, 10은 통행 가능)
		for (int32 x = 1; x <= 9; ++x)
		{
			obstacleGrid.SetWalkable(x, 5, false);
		}

		const vec3 obsStart(5.5f, 0.0f, 2.5f);
		const vec3 obsGoal(5.5f, 0.0f, 8.5f);
		waypoints.clear();

		if (!obstacleGrid.FindPath(obsStart, obsGoal, waypoints))
		{
			std::cerr << "Failed to find path around obstacle wall.\n";
			return false;
		}

		// 경로 선분이 장애물 셀을 통과하지 않는지 검증
		for (size_t i = 0; i + 1 < waypoints.size(); ++i)
		{
			if (!obstacleGrid.IsLineWalkable(waypoints[i], waypoints[i + 1]))
			{
				std::cerr << "Smoothed waypoint line penetrated obstacle.\n";
				return false;
			}
		}

		// 1-3. 막힌 목표 실패 반환
		obstacleGrid.SetWalkable(5, 8, false);
		waypoints.clear();
		if (obstacleGrid.FindPath(obsStart, obsGoal, waypoints))
		{
			std::cerr << "FindPath should fail when goal cell is blocked.\n";
			return false;
		}

		// 1-4. 대각선 코너 컷 방지 검증 (Corner Cut Prevention)
		NavGrid cornerGrid(4, 4, 1.0f, vec3(0.0f));
		cornerGrid.SetWalkable(1, 0, false);
		cornerGrid.SetWalkable(0, 1, false);
		waypoints.clear();
		// (0,0)에서 (1,1)로의 대각선 이동 시 직교 인접 셀(1,0), (0,1)이 막혀있으므로 차단되어야 함
		if (cornerGrid.FindPath(vec3(0.5f, 0.0f, 0.5f), vec3(1.5f, 0.0f, 1.5f), waypoints, true))
		{
			std::cerr << "Diagonal path cutting through blocked corners should not be allowed.\n";
			return false;
		}

		// 1-5. 씬 장애물 베이크 검증 (BakeObstaclesFromScene)
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		if (!scene)
		{
			std::cerr << "Failed to create scene for bake test.\n";
			return false;
		}

		auto& world = scene->GetRegistry();
		const auto wallEntity = scene->CreateEntity().GetEntityHandle();
		auto& tr = world.get_or_emplace<TransformComponent>(wallEntity);
		auto& wt = world.get_or_emplace<WorldTransformComponent>(wallEntity);
		(void)tr.SetLocalPosition(vec3(5.0f, 0.0f, 5.0f));
		TransformSystem::UpdateRootWorld(tr, wt);

		auto& col = world.emplace<ColliderComponent>(wallEntity);
		(void)col.SetShape(BoxShape{ vec3(2.0f, 2.0f, 2.0f) });

		NavGrid bakeGrid(15, 15, 1.0f, vec3(0.0f));
		bakeGrid.BakeObstaclesFromScene(*scene, 0.4f);

		// 중심 셀 (5, 5) 및 에이전트 반경으로 확장된 셀 (4, 5)는 비통행 상태여야 함
		if (bakeGrid.IsWalkable(5, 5) || bakeGrid.IsWalkable(4, 5) || bakeGrid.IsWalkable(6, 6))
		{
			std::cerr << "Baked scene obstacle did not mark expected cells as unwalkable.\n";
			return false;
		}

		// 장애물에서 먼 셀 (1, 1)은 통행 가능해야 함
		if (!bakeGrid.IsWalkable(1, 1))
		{
			std::cerr << "Unrelated cell was unexpectedly marked unwalkable during scene bake.\n";
			return false;
		}

		return true;
	}

	bool TestNavAgentMovement()
	{
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		if (!scene)
		{
			std::cerr << "Failed to create scene for agent movement test.\n";
			return false;
		}

		auto& world = scene->GetRegistry();
		auto grid = std::make_shared<NavGrid>(10, 10, 1.0f, vec3(0.0f));
		NavigationSystem::SetSceneNavGrid(scene.get(), grid);

		const auto agentEntity = scene->CreateEntity().GetEntityHandle();
		auto& tr = world.get_or_emplace<TransformComponent>(agentEntity);
		auto& wt = world.get_or_emplace<WorldTransformComponent>(agentEntity);
		(void)tr.SetLocalPosition(vec3(1.0f, 0.0f, 1.0f));
		TransformSystem::UpdateRootWorld(tr, wt);

		auto& agent = world.emplace<NavAgentComponent>(agentEntity);
		agent.moveSpeed = 5.0f;
		agent.stoppingDistance = 0.25f;
		agent.SetDestination(vec3(7.0f, 0.0f, 1.0f));

		if (!agent.hasDestination || !agent.pathPending || agent.reachedDestination)
		{
			std::cerr << "NavAgent initial destination state is incorrect.\n";
			return false;
		}

		// 이동 시뮬레이션 루프
		for (int step = 0; step < 40; ++step)
		{
			NavigationSystem::ProcessScene(*scene, 0.05f);
			if (agent.reachedDestination)
			{
				break;
			}
		}

		if (!agent.reachedDestination)
		{
			std::cerr << "NavAgent failed to reach destination within time limit.\n";
			return false;
		}

		if (agent.HasActivePath())
		{
			std::cerr << "NavAgent should not have active path after reaching destination.\n";
			return false;
		}

		const f32 finalDist = glm::distance(tr.position, vec3(7.0f, 0.0f, 1.0f));
		if (finalDist > agent.stoppingDistance)
		{
			std::cerr << "NavAgent stopped beyond stopping distance threshold.\n";
			return false;
		}

		if (glm::length(agent.velocity) > 1e-3f)
		{
			std::cerr << "NavAgent velocity should be zero after arrival.\n";
			return false;
		}

		NavigationSystem::RemoveSceneNavGrid(scene.get());
		return true;
	}

	bool TestAIPerception()
	{
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		if (!scene)
		{
			std::cerr << "Failed to create scene for AI perception test.\n";
			return false;
		}

		auto& world = scene->GetRegistry();

		// AI 엔티티 생성 (+Z 전방 응시)
		const auto aiEntity = scene->CreateEntity().GetEntityHandle();
		auto& aiTr = world.get_or_emplace<TransformComponent>(aiEntity);
		auto& aiWt = world.get_or_emplace<WorldTransformComponent>(aiEntity);
		(void)aiTr.SetLocalPosition(vec3(0.0f, 0.0f, 0.0f));
		(void)aiTr.SetEulerRotation(vec3(0.0f, 0.0f, 0.0f));
		TransformSystem::UpdateRootWorld(aiTr, aiWt);

		auto& perception = world.emplace<AIPerceptionComponent>(aiEntity);
		perception.sightRange = 10.0f;
		perception.sightHalfAngleDegrees = 45.0f;
		perception.hearingRange = 3.0f;
		perception.targetTag = "Player";
		perception.requireLineOfSight = true;

		// 타깃(Player) 엔티티 생성 (전방 5.0m 위치)
		const auto playerEntity = scene->CreateEntity().GetEntityHandle();
		auto& playerTr = world.get_or_emplace<TransformComponent>(playerEntity);
		auto& playerWt = world.get_or_emplace<WorldTransformComponent>(playerEntity);
		(void)playerTr.SetLocalPosition(vec3(0.0f, 0.0f, 5.0f));
		TransformSystem::UpdateRootWorld(playerTr, playerWt);

		auto& tagComp = world.emplace<TagComponent>(playerEntity);
		tagComp.tags.insert(L"Player");

		// 3-1. 시야각 내부 및 시야 범위 내 타깃 감지 (시야선 확보)
		NavigationSystem::ProcessScene(*scene, 0.1f);
		if (!perception.HasTarget() || perception.detectedTarget != playerEntity || !perception.hasLineOfSight)
		{
			std::cerr << "Failed to detect player within sight cone and range with LOS.\n";
			return false;
		}
		if (glm::distance(perception.lastKnownTargetPos, vec3(0.0f, 0.0f, 5.0f)) > 1e-3f)
		{
			std::cerr << "Perception lastKnownTargetPos is incorrect.\n";
			return false;
		}

		// 3-2. 시야각 외부 (후방) 및 청각 범위 밖 (거리 6.0m)
		(void)playerTr.SetLocalPosition(vec3(0.0f, 0.0f, -6.0f));
		TransformSystem::UpdateRootWorld(playerTr, playerWt);
		perception.ClearTarget();

		NavigationSystem::ProcessScene(*scene, 0.1f);
		if (perception.HasTarget())
		{
			std::cerr << "AI should not detect player behind outside hearing range.\n";
			return false;
		}

		// 3-3. 시야각 외부 (후방)이지만 청각 범위 내 (거리 2.0m)
		(void)playerTr.SetLocalPosition(vec3(0.0f, 0.0f, -2.0f));
		TransformSystem::UpdateRootWorld(playerTr, playerWt);
		perception.ClearTarget();

		NavigationSystem::ProcessScene(*scene, 0.1f);
		if (!perception.HasTarget() || perception.detectedTarget != playerEntity || perception.hasLineOfSight)
		{
			std::cerr << "AI should hear player behind within hearing range without LOS.\n";
			return false;
		}

		// 3-4. 전방이지만 시야 범위 초과 (거리 20.0m)
		(void)playerTr.SetLocalPosition(vec3(0.0f, 0.0f, 20.0f));
		TransformSystem::UpdateRootWorld(playerTr, playerWt);
		perception.ClearTarget();

		NavigationSystem::ProcessScene(*scene, 0.1f);
		if (perception.HasTarget())
		{
			std::cerr << "AI should not detect player beyond sight range.\n";
			return false;
		}

		// 3-5. 시야각 및 시야 범위 내이지만 벽에 의해 LOS 차폐 (거리 6.0m, 청각 범위 3.0m 초과)
		(void)playerTr.SetLocalPosition(vec3(0.0f, 0.0f, 6.0f));
		TransformSystem::UpdateRootWorld(playerTr, playerWt);

		// AI(0,0,0)와 Player(0,0,6) 사이 z = 3.0에 벽 장애물 배치
		const auto wallEntity = scene->CreateEntity().GetEntityHandle();
		auto& wallTr = world.get_or_emplace<TransformComponent>(wallEntity);
		auto& wallWt = world.get_or_emplace<WorldTransformComponent>(wallEntity);
		(void)wallTr.SetLocalPosition(vec3(0.0f, 0.0f, 3.0f));
		TransformSystem::UpdateRootWorld(wallTr, wallWt);

		auto& wallCol = world.emplace<ColliderComponent>(wallEntity);
		(void)wallCol.SetShape(BoxShape{ vec3(6.0f, 6.0f, 1.0f) });

		perception.ClearTarget();
		NavigationSystem::ProcessScene(*scene, 0.1f);

		if (perception.hasLineOfSight || perception.HasTarget())
		{
			std::cerr << "AI should not see player occluded by wall collider.\n";
			return false;
		}

		// 3-6. 벽 차폐 비활성화 후 정상 재감지 확인
		(void)wallCol.SetSettings(ColliderSettings{ .Enabled = false });
		NavigationSystem::ProcessScene(*scene, 0.1f);

		if (!perception.HasTarget() || perception.detectedTarget != playerEntity || !perception.hasLineOfSight)
		{
			std::cerr << "AI failed to redetect player after wall occlusion was removed.\n";
			return false;
		}

		return true;
	}

	bool TestTerrainNavGridBakeAndPersistence()
	{
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		if (!scene)
		{
			std::cerr << "Failed to create scene for terrain NavGrid test.\n";
			return false;
		}

		auto& world = scene->GetRegistry();
		const auto terrainEntity = scene->CreateEntity().GetEntityHandle();
		auto& tr = world.get_or_emplace<TransformComponent>(terrainEntity);
		auto& wt = world.get_or_emplace<WorldTransformComponent>(terrainEntity);
		(void)tr.SetLocalPosition(vec3(0.0f, 0.0f, 0.0f));
		TransformSystem::UpdateRootWorld(tr, wt);

		auto& terrain = world.emplace<TerrainComponent>(terrainEntity);
		terrain.Width = 16.0f;
		terrain.Length = 16.0f;
		terrain.MaxHeight = 20.0f;
		terrain.Resolution = 16;
		const size_t axis = 17;
		terrain.HeightData.assign(axis * axis, 0.0f);
		terrain.AttributeData.assign(axis * axis, static_cast<uint8>(ETerrainAttribute::None));

		// 상반부(vz 0..7): 중앙에 급경사 절벽(높이 10m -> 경사 > 45도)
		for (size_t vz = 0; vz <= 7; ++vz)
		{
			terrain.HeightData[vz * axis + 8] = 0.5f;
		}
		// 중하반부(vz 8..13): 중앙에 Blocked 속성 영역, vz 14..16은 우회 통로로 개방
		for (size_t vz = 8; vz <= 13; ++vz)
		{
			terrain.AttributeData[vz * axis + 7] = static_cast<uint8>(ETerrainAttribute::Blocked);
			terrain.AttributeData[vz * axis + 8] = static_cast<uint8>(ETerrainAttribute::Blocked);
		}

		BoundingBox bounds;
		if (!NavGrid::CalculateSceneBounds(*scene, bounds) || bounds.min.x > -7.9f || bounds.max.x < 7.9f)
		{
			std::cerr << "CalculateSceneBounds did not include terrain bounds.\n";
			return false;
		}

		NavGrid grid(16, 16, 1.0f, vec3(-8.0f, 0.0f, -8.0f));
		grid.BakeObstaclesFromScene(*scene, 0.4f, 45.0f, 0.5f);

		// 급경사(cell 7,3)와 Blocked(cell 7,10)는 비통행, 평탄 영역(cell 3,3 / 12,3 / 7,15)은 통행 가능
		if (grid.IsWalkable(7, 3))
		{
			std::cerr << "Steep terrain slope cell was unexpectedly walkable.\n";
			return false;
		}
		if (grid.IsWalkable(7, 10))
		{
			std::cerr << "Blocked terrain attribute cell was unexpectedly walkable.\n";
			return false;
		}
		if (!grid.IsWalkable(3, 3) || !grid.IsWalkable(12, 3) || !grid.IsWalkable(7, 15))
		{
			std::cerr << "Flat walkable terrain cells were unexpectedly blocked.\n";
			return false;
		}

		const vec3 start(-4.5f, 0.0f, -4.5f);
		const vec3 goal(4.5f, 0.0f, -4.5f);
		std::vector<vec3> path;
		if (!grid.FindPath(start, goal, path) || path.size() < 3)
		{
			std::cerr << "Failed to find detour path around steep slope and Blocked terrain.\n";
			return false;
		}

		// R4-1: 지형의 WalkableMaxSlopeDeg를 높이면 같은 경사 셀도 통행 가능으로 바뀐다(Blocked 속성은 유지).
		for (auto [entity, terrain] : scene->GetRegistry().view<TerrainComponent>().each())
			terrain.WalkableMaxSlopeDeg = 89.0f;
		NavGrid relaxedGrid(16, 16, 1.0f, vec3(-8.0f, 0.0f, -8.0f));
		relaxedGrid.BakeObstaclesFromScene(*scene, 0.4f, 45.0f, 0.5f);
		if (!relaxedGrid.IsWalkable(7, 3) || relaxedGrid.IsWalkable(7, 10))
		{
			std::cerr << "NavGrid did not apply terrain WalkableMaxSlopeDeg.\n";
			return false;
		}

		// 경로는 남쪽 우회 통로(z > 5.0)를 거쳐야 함
		bool detouredSouth = false;
		for (const auto& wp : path)
		{
			if (wp.z > 5.0f) detouredSouth = true;
		}
		if (!detouredSouth)
		{
			std::cerr << "Path did not detour around terrain obstacles.\n";
			return false;
		}

		// UTF-8/한글 경로 저장 → 재로드 왕복 검증
		const auto folder = std::filesystem::temp_directory_path() / L"BamNavGridT4Check";
		std::error_code ec;
		std::filesystem::remove_all(folder, ec);
		std::filesystem::create_directories(folder, ec);
		const auto filePath = folder / L"지형_네비.bamnavgrid";

		if (!grid.SaveToFile(filePath))
		{
			std::cerr << "NavGrid::SaveToFile failed for UTF-8 path.\n";
			return false;
		}

		NavGrid loaded;
		if (!loaded.LoadFromFile(filePath) || loaded.GetWidth() != 16 || loaded.GetHeight() != 16 ||
			loaded.IsWalkable(7, 3) || loaded.IsWalkable(7, 10) || !loaded.IsWalkable(7, 15))
		{
			std::cerr << "NavGrid::LoadFromFile did not restore baked terrain walkability.\n";
			std::filesystem::remove_all(folder, ec);
			return false;
		}

		std::vector<vec3> reloadedPath;
		if (!loaded.FindPath(start, goal, reloadedPath) || reloadedPath.size() != path.size())
		{
			std::cerr << "Reloaded NavGrid produced a different path.\n";
			std::filesystem::remove_all(folder, ec);
			return false;
		}

		std::filesystem::remove_all(folder, ec);
		return true;
	}

	bool TestMultiLayerNavMesh()
	{
		// 5-1. 다층(1층 바닥 + 램프 + 2층 오버패스 다리 + 급경사 필터링) 베이크 검증
		NavMeshBuildInput input;
		input.settings.maxSlopeDegrees = 45.0f;
		input.settings.maxStepHeight = 0.5f;

		// 1층 바닥 (y = 0, x: -6..6, z: -6..6)
		input.AddQuad(vec3(-6.0f, 0.0f, -6.0f), vec3(-6.0f, 0.0f, 6.0f), vec3(6.0f, 0.0f, 6.0f), vec3(6.0f, 0.0f, -6.0f));

		// 1층(x=2) -> 2층(x=6)으로 올라가는 램프 (z: -1..1, 경사각 atan(3/4) ≈ 36.87 deg <= 45 deg)
		input.AddQuad(vec3(2.0f, 0.0f, -1.0f), vec3(2.0f, 0.0f, 1.0f), vec3(6.0f, 3.0f, 1.0f), vec3(6.0f, 3.0f, -1.0f));

		// 2층 오버패스 다리 (y = 3, x: -4..6, z: -1..1) — 1층 바닥과 XZ가 겹치는 2층 레이어
		input.AddQuad(vec3(-4.0f, 3.0f, -1.0f), vec3(-4.0f, 3.0f, 1.0f), vec3(6.0f, 3.0f, 1.0f), vec3(6.0f, 3.0f, -1.0f));

		// 60도 초과 급경사 삼각형 (필터링되어야 함)
		input.AddTriangle(vec3(-5.0f, 0.0f, -5.0f), vec3(-5.0f, 0.0f, -4.0f), vec3(-4.5f, 3.0f, -4.5f));

		NavMesh navMesh;
		if (!navMesh.Build(input))
		{
			std::cerr << "NavMesh::Build failed for multi-layer geometry.\n";
			return false;
		}

		// NAV-L04 볼록 병합 이후: 1층(1) + 램프(1) + 2층(1) = 3개 쿼드 폴리곤 (급경사 1개 제외는 stats.slopeRejected로 검증)
		if (navMesh.GetPolygonCount() != 3)
		{
			std::cerr << "NavMesh slope filtering/merge mismatch. Expected 3 polygons, got " << navMesh.GetPolygonCount() << ".\n";
			return false;
		}
		const auto& stats = navMesh.GetData().stats;
		if (stats.inputTriangles != 7 || stats.slopeRejected != 1)
		{
			std::cerr << "NavMesh build stats mismatch: input " << stats.inputTriangles << ", slope " << stats.slopeRejected << ".\n";
			return false;
		}

		// 2층 다리 위 좌표는 1층(y=0)이 아닌 2층(y=3) 폴리곤을 선택해야 함
		vec3 snappedUpper(0.0f);
		const int32 upperPoly = navMesh.FindClosestPolygon(vec3(0.0f, 3.1f, 0.0f), &snappedUpper);
		if (upperPoly < 0 || std::abs(snappedUpper.y - 3.0f) > 0.1f)
		{
			std::cerr << "NavMesh::FindClosestPolygon did not select upper bridge layer.\n";
			return false;
		}

		// 5-2. 1층(-3, 0, 0) -> 2층 다리(-2, 3, 0) 3D 경로 탐색 (램프 경유 필수)
		const vec3 startPos(-3.0f, 0.0f, 0.0f);
		const vec3 goalPos(-2.0f, 3.0f, 0.0f);
		std::vector<vec3> path;
		if (!navMesh.FindPath(startPos, goalPos, path) || path.size() < 3)
		{
			std::cerr << "NavMesh::FindPath failed on multi-layer ramp + bridge.\n";
			return false;
		}

		bool visitedRampEntry = false;
		for (const auto& wp : path)
		{
			if (wp.x >= 1.9f)
			{
				visitedRampEntry = true;
			}
		}
		if (!visitedRampEntry || std::abs(path.back().y - 3.0f) > 0.1f)
		{
			std::cerr << "Multi-layer NavMesh path did not traverse ramp to reach upper bridge.\n";
			return false;
		}

		// 5-3. .bamnavmesh UTF-8/한글 경로 저장 → 재로드 왕복 검증
		const auto folder = std::filesystem::temp_directory_path() / L"BamNavMeshCheck";
		std::error_code ec;
		std::filesystem::remove_all(folder, ec);
		std::filesystem::create_directories(folder, ec);
		const auto filePath = folder / L"다층_네비.bamnavmesh";

		if (!navMesh.SaveToFile(filePath))
		{
			std::cerr << "NavMesh::SaveToFile failed.\n";
			return false;
		}

		auto loadedMesh = std::make_shared<NavMesh>();
		if (!loadedMesh->LoadFromFile(filePath) ||
			loadedMesh->GetPolygonCount() != navMesh.GetPolygonCount() ||
			loadedMesh->GetVertexCount() != navMesh.GetVertexCount())
		{
			std::cerr << "NavMesh::LoadFromFile failed or mismatched counts.\n";
			std::filesystem::remove_all(folder, ec);
			return false;
		}

		std::vector<vec3> reloadedPath;
		if (!loadedMesh->FindPath(startPos, goalPos, reloadedPath) || reloadedPath.size() != path.size())
		{
			std::cerr << "Reloaded NavMesh produced a different path.\n";
			std::filesystem::remove_all(folder, ec);
			return false;
		}
		std::filesystem::remove_all(folder, ec);

		// 5-4. NavigationSystem NavMesh 우선 사용 및 3D 에이전트 이동 검증
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		if (!scene)
		{
			std::cerr << "Failed to create scene for NavMesh NavigationSystem test.\n";
			return false;
		}
		NavigationSystem::SetSceneNavMesh(scene.get(), loadedMesh);

		auto& world = scene->GetRegistry();
		const auto agentEntity = scene->CreateEntity().GetEntityHandle();
		auto& tr = world.get_or_emplace<TransformComponent>(agentEntity);
		auto& wt = world.get_or_emplace<WorldTransformComponent>(agentEntity);
		(void)tr.SetLocalPosition(startPos);
		TransformSystem::UpdateRootWorld(tr, wt);

		auto& agent = world.emplace<NavAgentComponent>(agentEntity);
		agent.moveSpeed = 8.0f;
		agent.stoppingDistance = 0.25f;
		agent.SetDestination(goalPos);

		for (int step = 0; step < 120; ++step)
		{
			NavigationSystem::ProcessScene(*scene, 0.05f);
			if (agent.reachedDestination)
			{
				break;
			}
		}

		if (!agent.reachedDestination || std::abs(tr.position.y - 3.0f) > 0.35f)
		{
			std::cerr << "NavAgent failed to climb ramp onto 2nd floor bridge via NavigationSystem NavMesh.\n";
			NavigationSystem::RemoveSceneNavMesh(scene.get());
			return false;
		}

		NavigationSystem::RemoveSceneNavMesh(scene.get());
		return true;
	}
}

static bool TestSceneMovementLinkRefresh(const NavMesh& bakedMesh, const vec3& jumpStart, const vec3& jumpEnd,
	const vec3& dropEnd)
{
	std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
	if (!scene)
	{
		return false;
	}

	const auto entity = scene->CreateEntity().GetEntityHandle();
	auto& world = scene->GetRegistry();
	auto& transform = world.get_or_emplace<TransformComponent>(entity);
	if (!transform.SetLocalPosition(jumpStart))
	{
		return false;
	}
	auto& link = world.emplace<NavMeshLinkComponent>(entity);
	link.landingOffset = jumpEnd - jumpStart;

	auto mesh = std::make_shared<NavMesh>();
	mesh->SetData(bakedMesh.GetData());
	if (!mesh->AddMovementLink({ jumpEnd, dropEnd, ENavMeshMovement::Drop }))
	{
		return false;
	}
	NavigationSystem::SetSceneNavMesh(scene.get(), mesh);

	std::vector<vec3> path;
	std::vector<NavMeshPathTraversal> traversals;
	if (!mesh->FindPath(jumpStart, dropEnd, path, traversals) || traversals.size() != 2)
	{
		return false;
	}
	if (mesh->FindPath(jumpEnd, jumpStart, path, traversals))
	{
		return false;
	}

	link.bidirectional = true;
	NavigationSystem::RefreshSceneMovementLinks(*scene);
	if (!mesh->FindPath(jumpEnd, jumpStart, path, traversals) || traversals.size() != 1 ||
		mesh->FindPath(dropEnd, jumpEnd, path, traversals))
	{
		return false;
	}

	link.enabled = false;
	NavigationSystem::RefreshSceneMovementLinks(*scene);
	return !mesh->FindPath(jumpStart, dropEnd, path, traversals) &&
		mesh->FindPath(jumpEnd, dropEnd, path, traversals) && traversals.size() == 1;
}

static bool TestNavMeshMovementLinks()
{
	NavMeshBuildInput input;
	input.AddQuad({ 0, 2, 0 }, { 0, 2, 2 }, { 2, 2, 2 }, { 2, 2, 0 });
	input.AddQuad({ 5, 2, 0 }, { 5, 2, 2 }, { 7, 2, 2 }, { 7, 2, 0 });
	input.AddQuad({ 5, 0, 0 }, { 5, 0, 2 }, { 7, 0, 2 }, { 7, 0, 0 });

	const vec3 jumpStart(1.5f, 2.0f, 0.5f);
	const vec3 jumpEnd(5.5f, 2.0f, 1.5f);
	const vec3 dropEnd(5.5f, 0.0f, 1.5f);
	auto mesh = std::make_shared<NavMesh>();
	if (!mesh->Build(input) ||
		!mesh->CanAddMovementLink({ jumpStart, jumpEnd, ENavMeshMovement::Jump }) ||
		mesh->CanAddMovementLink({ jumpStart, jumpEnd + vec3(0.0f, 1.0f, 0.0f), ENavMeshMovement::Jump }) ||
		mesh->CanAddMovementLink({ dropEnd, jumpEnd, ENavMeshMovement::Drop }) ||
		mesh->AddMovementLink({ dropEnd, jumpEnd, ENavMeshMovement::Drop }) ||
		!mesh->AddMovementLink({ jumpStart, jumpEnd, ENavMeshMovement::Jump, 1.0f, 1.0f }) ||
		!mesh->AddMovementLink({ jumpEnd, dropEnd, ENavMeshMovement::Drop, 0.5f }))
	{
		return false;
	}

	std::vector<vec3> path;
	std::vector<NavMeshPathTraversal> traversals;
	if (mesh->FindPath(jumpStart, dropEnd, path) ||
		mesh->FindPath(dropEnd, jumpStart, path, traversals) ||
		!mesh->FindPath(jumpStart, dropEnd, path, traversals) || traversals.size() != 2 ||
		traversals[0].link.movement != ENavMeshMovement::Jump ||
		traversals[1].link.movement != ENavMeshMovement::Drop ||
		traversals[0].endWaypointIndex + 1 != traversals[1].endWaypointIndex)
	{
		return false;
	}

	const NavMeshMovementLink excluded = traversals.front().link;
	if (mesh->FindPath(jumpStart, dropEnd, path, traversals, { &excluded, 1 }) ||
		!mesh->FindPath(jumpStart, dropEnd, path, traversals) || traversals.size() != 2)
	{
		return false;
	}

	entt::registry world;
	world.ctx().emplace<std::shared_ptr<NavMesh>>(mesh);
	const auto entity = world.create();
	auto& tr = world.emplace<TransformComponent>(entity);
	if (!tr.SetLocalPosition(jumpStart))
	{
		return false;
	}
	auto& agent = world.emplace<NavAgentComponent>(entity);
	agent.SetDestination(dropEnd);
	bool sawJumpArc = false;
	bool sawVerticalDrop = false;
	bool retargetedInAir = false;
	for (int step = 0; step < 32 && !agent.reachedDestination; ++step)
	{
		NavigationSystem::ProcessRegistry(world, 0.125f, nullptr);
		sawJumpArc |= tr.position.y > 2.9f;
		sawVerticalDrop |= tr.position.y < 2.0f && tr.position.y > 0.0f &&
			std::abs(tr.position.x - dropEnd.x) < 1e-4f && agent.velocity.y < 0.0f;
		if (sawJumpArc && !retargetedInAir)
		{
			agent.SetDestination(dropEnd);
			retargetedInAir = agent.pathPending && agent.traversalElapsed > 0.0f;
		}
	}
	return retargetedInAir && sawVerticalDrop && agent.reachedDestination && glm::distance(tr.position, dropEnd) < 1e-4f &&
		TestSceneMovementLinkRefresh(*mesh, jumpStart, jumpEnd, dropEnd);
}

static bool TestCharacterControllerMovementLink(bool blocked, bool hasAlternate)
{
	std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
	std::unique_ptr<KinematicCharacterSystem, ReleaseObject> controllerSystem(KinematicCharacterSystem::Create());
	if (!scene || !controllerSystem)
		return false;
	scene->SetActive(true);
	auto& world = scene->GetRegistry();

	const auto makeEntity = [&](const vec3& position)
	{
		const auto entity = scene->CreateEntity().GetEntityHandle();
		auto& transform = world.get_or_emplace<TransformComponent>(entity);
		auto& worldTransform = world.get_or_emplace<WorldTransformComponent>(entity);
		return transform.SetLocalPosition(position) && TransformSystem::UpdateRootWorld(transform, worldTransform)
			? entity : entt::null;
	};
	const auto addBox = [&](const vec3& center, const vec3& size)
	{
		const auto entity = makeEntity(center);
		BoxShape shape;
		shape.Size = size;
		return entity != entt::null && world.emplace<ColliderComponent>(entity).SetShape(shape);
	};
	if (!addBox({ -4.0f, 1.75f, 0.0f }, { 4.0f, 0.5f, 4.0f }) ||
		!addBox({ 2.0f, 1.75f, 0.0f }, { 4.0f, 0.5f, 4.0f }) ||
		!addBox({ 7.0f, 0.25f, 0.0f }, { 4.0f, 0.5f, 4.0f }))
		return false;

	auto mesh = std::make_shared<NavMesh>();
	if (!mesh->BuildFromScene(*scene) ||
		!mesh->AddMovementLink({ { -2.18f, 2.0f, 0.0f }, { 0.32f, 2.0f, 0.0f }, ENavMeshMovement::Jump }) ||
		!mesh->AddMovementLink({ { 3.9f, 2.0f, 0.0f }, { 5.2f, 0.5f, 0.0f }, ENavMeshMovement::Drop }))
		return false;
	if (hasAlternate &&
		!mesh->AddMovementLink({ { -2.35f, 2.0f, 1.4f }, { 0.32f, 2.0f, 1.4f }, ENavMeshMovement::Jump }))
		return false;
	if (mesh->GetData().stats.colliderCount != 3 || mesh->GetData().stats.terrainCount != 0)
	{
		std::cerr << "NavMesh collect stats mismatch.\n";
		return false;
	}
	if (blocked && !addBox({ -1.56f, 3.75f, 0.0f }, { 0.35f, 4.5f, 1.25f }))
		return false;
	NavigationSystem::SetSceneNavMesh(scene.get(), mesh);

	const auto character = makeEntity({ -5.0f, 2.0f, 0.0f });
	if (character == entt::null)
		return false;
	auto& agent = world.emplace<NavAgentComponent>(character);
	agent.moveSpeed = 5.0f;
	agent.autoRepath = true;
	const vec3 goal(8.0f, 0.5f, 0.0f);
	if (!blocked)
	{
		agent.clickToMove = true;
		mat4 inverseViewProjection(1.0f);
		inverseViewProjection[2] = vec4(0.0f, -6.0f, 0.0f, 0.0f);
		inverseViewProjection[3] = vec4(-4.0f, 5.0f, 0.0f, 1.0f);
		const vec2 center(0.5f);
		if (!NavigationSystem::TrySetClickDestination(*scene, inverseViewProjection, center) ||
			glm::distance(agent.targetPosition, vec3(-4.0f, 2.0f, 0.0f)) > 1e-3f)
			return false;
		const vec3 clickedDestination = agent.targetPosition;
		inverseViewProjection[3].x = 50.0f;
		if (NavigationSystem::TrySetClickDestination(*scene, inverseViewProjection, center) ||
			agent.targetPosition != clickedDestination)
			return false;

		inverseViewProjection[3].x = -3.5f;
		if (NavigationSystem::TrySetClickDestination(*scene, inverseViewProjection, center, true))
			return false;
		agent.clickRetargetCooldown = 0.0f;
		if (!NavigationSystem::TrySetClickDestination(*scene, inverseViewProjection, center, true) ||
			glm::distance(agent.targetPosition, vec3(-3.5f, 2.0f, 0.0f)) > 1e-3f)
			return false;
		agent.clickRetargetCooldown = 0.0f;
		inverseViewProjection[3].x = -3.4f;
		if (NavigationSystem::TrySetClickDestination(*scene, inverseViewProjection, center, true))
			return false;
	}
	agent.SetDestination(goal);
	auto& controller = world.emplace<CharacterControllerComponent>(character);
	controller.Height = 1.2f;
	controller.Radius = 0.3f;
	controller.Center.y = 0.6f;
	controller.JumpForce = 10.0f;
	controller.AirControl = 1.0f;
	controller.AutoUpdateAnimator = false;

	const auto& transform = world.get<TransformComponent>(character);
	bool jumped = false;
	bool excludedBlockedLink = false;
	bool jumpedOnAlternate = false;
	for (int step = 0; step < 600 && !agent.reachedDestination && !agent.movementFailed; ++step)
	{
		constexpr f32 dt = 1.0f / 60.0f;
		NavigationSystem::ProcessScene(*scene, dt);
		controllerSystem->OnUpdate(world, { scene.get() }, dt);
		jumped |= transform.position.y > 2.2f && !controller.IsGrounded;
		excludedBlockedLink |= !agent.excludedMovementLinks.empty();
		jumpedOnAlternate |= transform.position.y > 2.2f && transform.position.z > 1.0f && !controller.IsGrounded;
		if (blocked && std::abs(transform.position.x + 1.56f) < 0.175f &&
			std::abs(transform.position.z) < 0.625f && transform.position.y >= 1.5f)
			return false;
	}

	if (blocked && !hasAlternate)
		return jumped && excludedBlockedLink && agent.movementFailed && !agent.reachedDestination;
	return jumped && agent.reachedDestination && controller.IsGrounded &&
		excludedBlockedLink == blocked && jumpedOnAlternate == blocked &&
		glm::distance(goal, transform.position) <= agent.stoppingDistance + 0.05f;
}

static bool TestCrowdAvoidance(bool narrow)
{
	std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
	if (!scene)
		return false;
	scene->SetActive(true);
	auto mesh = std::make_shared<NavMesh>();
	NavMeshBuildInput input;
	const f32 halfWidth = narrow ? 0.1f : 3.0f;
	input.AddQuad({ -5, 0, -halfWidth }, { -5, 0, halfWidth }, { 5, 0, halfWidth }, { 5, 0, -halfWidth });
	if (!mesh->Build(input))
		return false;
	NavigationSystem::SetSceneNavMesh(scene.get(), mesh);
	auto& world = scene->GetRegistry();
	const auto add = [&](f32 x)
	{
		const auto entity = scene->CreateEntity().GetEntityHandle();
		auto& transform = world.get_or_emplace<TransformComponent>(entity);
		auto& cache = world.get_or_emplace<WorldTransformComponent>(entity);
		if (!transform.SetLocalPosition({ x, 0, 0 }) || !TransformSystem::UpdateRootWorld(transform, cache))
			return entt::entity(entt::null);
		auto& agent = world.emplace<NavAgentComponent>(entity);
		agent.avoidAgents = true;
		agent.SetDestination({ -x * 4, 0, 0 });
		world.emplace<CharacterControllerComponent>(entity).IsGrounded = true;
		return entity;
	};
	const auto a = add(-0.75f);
	const auto b = add(0.75f);
	if (a == entt::null || b == entt::null)
		return false;
	NavigationSystem::ProcessScene(*scene, 1.0f / 60.0f);
	NavigationSystem::ProcessScene(*scene, 1.0f / 60.0f);
	if (narrow)
		return world.get<CharacterControllerComponent>(a).MoveInput.x > 0.9f &&
			world.get<CharacterControllerComponent>(b).MoveInput.x > 0.9f;
	return world.get<CharacterControllerComponent>(a).MoveInput.z < -0.05f &&
		world.get<CharacterControllerComponent>(b).MoveInput.z > 0.05f;
}

static bool TestSharedMovementLink()
{
	std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
	if (!scene)
		return false;
	scene->SetActive(true);
	auto& world = scene->GetRegistry();
	const auto addAgent = [&](const vec3& start, const vec3& end)
	{
		const auto entity = scene->CreateEntity().GetEntityHandle();
		auto& transform = world.get_or_emplace<TransformComponent>(entity);
		auto& cache = world.get_or_emplace<WorldTransformComponent>(entity);
		if (!transform.SetLocalPosition(start) || !TransformSystem::UpdateRootWorld(transform, cache))
			return entt::entity(entt::null);
		auto& agent = world.emplace<NavAgentComponent>(entity);
		agent.hasDestination = true;
		agent.avoidAgents = true;
		agent.path = { start, end };
		agent.pathTraversals = { { 1, { start, end } } };
		world.emplace<CharacterControllerComponent>(entity).IsGrounded = true;
		return entity;
	};
	const vec3 start(0.0f);
	const vec3 end(3.0f, 0.0f, 0.0f);
	const auto first = addAgent(start, end);
	const auto second = addAgent(end, start);
	if (first == entt::null || second == entt::null)
		return false;
	auto& a = world.get<NavAgentComponent>(first);
	auto& b = world.get<NavAgentComponent>(second);
	NavigationSystem::ProcessScene(*scene, 1.0f / 60.0f);
	if (a.currentWaypointIndex + b.currentWaypointIndex != 1)
		return false;
	auto& waiting = a.currentWaypointIndex == 0 ? a : b;
	auto& occupying = a.currentWaypointIndex == 1 ? a : b;
	occupying.Stop();
	NavigationSystem::ProcessScene(*scene, 1.0f / 60.0f);
	return waiting.currentWaypointIndex == 1;
}

bool TestNavBakeExclusionsAndSlope()
{
	// 1. Moving entity (Dynamic RigidBody) should be excluded from NavMesh obstacle collection,
	// while static SphereShape should carve out triangles within radius + agentRadius.
	std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
	Entity floorEnt = scene->CreateEntity();
	auto& floorCol = floorEnt.AddComponent<ColliderComponent>();
	(void)floorCol.SetShape(BoxShape{ vec3(20.0f, 1.0f, 20.0f) });
	floorEnt.AddComponent<TransformComponent>().position = vec3(0.0f, -0.5f, 0.0f);

	Entity dynamicEnt = scene->CreateEntity();
	auto& dynCol = dynamicEnt.AddComponent<ColliderComponent>();
	(void)dynCol.SetShape(BoxShape{ vec3(2.0f, 2.0f, 2.0f) });
	auto& dynRb = dynamicEnt.AddComponent<RigidBodyComponent>();
	dynRb.BodyType = ERigidBodyType::Dynamic;
	dynamicEnt.AddComponent<TransformComponent>().position = vec3(0.0f, 1.0f, 0.0f);

	Entity staticSphere = scene->CreateEntity();
	auto& sphereCol = staticSphere.AddComponent<ColliderComponent>();
	(void)sphereCol.SetShape(SphereShape{ 1.5f });
	staticSphere.AddComponent<TransformComponent>().position = vec3(4.0f, 1.0f, 0.0f);

	NavMeshBuildInput input;
	input.settings.agentRadius = 0.5f;
	if (!input.CollectFromScene(*scene))
	{
		return false;
	}
	// Only Floor (Box) and StaticSphere (Sphere) should be collected; DynamicBox is excluded.
	if (input.obstacles.size() != 2)
	{
		std::cerr << "[NavigationAICheck] Expected 2 static obstacles, got " << input.obstacles.size() << "\n";
		return false;
	}

	DefaultNavMeshBuilder builder;
	NavMeshData data;
	if (!builder.Build(input, data) || data.polygons.empty())
	{
		return false;
	}

	// Verify no polygon centroid lies inside the static sphere's XZ exclusion zone (radius 1.5 + agentRadius 0.5 = 2.0)
	for (const auto& poly : data.polygons)
	{
		vec3 center(0.0f);
		for (uint32 idx : poly.vertexIndices)
		{
			center += data.vertices[idx];
		}
		center /= static_cast<f32>(poly.vertexIndices.size());
		const f32 dx = center.x - 4.0f;
		const f32 dz = center.z - 0.0f;
		if (dx * dx + dz * dz < 1.9f * 1.9f)
		{
			std::cerr << "[NavigationAICheck] Polygon centroid found inside static sphere obstacle\n";
			return false;
		}
	}
	return true;
}

bool TestNavMeshConvexMerge()
{
	// Flat 2x2 quad grid (8 triangles). Should merge into fewer convex polygons while keeping boundary grid vertices.
	NavMeshBuildInput input;
	for (int32 z = 0; z < 2; ++z)
	{
		for (int32 x = 0; x < 2; ++x)
		{
			const f32 x0 = static_cast<f32>(x) * 2.0f;
			const f32 z0 = static_cast<f32>(z) * 2.0f;
			input.AddQuad(vec3(x0, 0.0f, z0), vec3(x0, 0.0f, z0 + 2.0f), vec3(x0 + 2.0f, 0.0f, z0 + 2.0f), vec3(x0 + 2.0f, 0.0f, z0));
		}
	}

	NavMesh navMesh;
	if (!navMesh.Build(input))
	{
		return false;
	}
	const auto& data = navMesh.GetData();
	if (data.stats.inputTriangles != 8)
	{
		std::cerr << "[NavigationAICheck] Expected 8 input triangles, got " << data.stats.inputTriangles << "\n";
		return false;
	}
	// 단일 공유 에지 병합은 2x2 내부 정점(2,0,2)이 2개 에지에 걸쳐 있어 8삼각형 -> 2개 블록까지 병합된다.
	if (data.polygons.size() > 2 || data.polygons.empty())
	{
		std::cerr << "[NavigationAICheck] Expected flat 2x2 grid to merge into 1..2 polygons, got " << data.polygons.size() << "\n";
		return false;
	}
	// 외곽·경계 격자 정점이 유지되는지 확인(병합된 각 폴리곤은 최소 4개 정점 유지)
	for (const auto& poly : data.polygons)
	{
		if (poly.vertexIndices.size() < 4)
		{
			std::cerr << "[NavigationAICheck] Expected merged polygon to keep >= 4 vertices, got " << poly.vertexIndices.size() << "\n";
			return false;
		}
	}
	std::vector<vec3> path;
	if (!navMesh.FindPath(vec3(0.5f, 0.0f, 0.5f), vec3(3.5f, 0.0f, 3.5f), path) || path.size() < 2)
	{
		std::cerr << "[NavigationAICheck] FindPath failed on merged polygon\n";
		return false;
	}
	return true;
}

bool TestIndependentNavigationQueryAndProfile()
{
	std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
	if (!scene)
	{
		std::cerr << "[NavigationAICheck] Failed to create scene for independent query test.\n";
		return false;
	}

	auto& world = scene->GetRegistry();

	// 1. NavGrid + NavMesh 준비 (NavMesh: radius 0.4, height 1.8 / NavGrid: radius 0.4)
	auto grid = std::make_shared<NavGrid>(16, 16, 1.0f, vec3(0.0f));
	grid->SetBakedAgentRadius(0.4f);
	grid->SetBakedMaxSlopeDegrees(45.0f);
	NavigationSystem::SetSceneNavGrid(scene.get(), grid);

	NavMeshBuildInput meshInput;
	meshInput.settings.agentRadius = 0.4f;
	meshInput.settings.agentHeight = 1.8f;
	meshInput.settings.maxSlopeDegrees = 45.0f;
	meshInput.AddQuad(vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 16.0f),
		vec3(16.0f, 0.0f, 16.0f), vec3(16.0f, 0.0f, 0.0f));

	auto mesh = std::make_shared<NavMesh>();
	if (!mesh->Build(meshInput))
	{
		std::cerr << "[NavigationAICheck] Failed to build NavMesh for independent query test.\n";
		return false;
	}
	NavigationSystem::SetSceneNavMesh(scene.get(), mesh);

	// 2. Transform-only 엔티티 독립 질의 (NavAgent/KCC 없음)
	const entt::entity walker = world.create();
	auto& walkerTr = world.emplace<TransformComponent>(walker);
	(void)walkerTr.SetLocalPosition(vec3(2.0f, 0.2f, 2.0f));
	auto& walkerWt = world.emplace<WorldTransformComponent>(walker);
	TransformSystem::UpdateRootWorld(walkerTr, walkerWt);

	NavigationQueryOptions gridOpts;
	gridOpts.backend = ENavigationBackend::NavGridXZ;
	const NavigationSurfacePoint gridPoint = NavigationQuery::ProjectPoint(scene.get(), &world, vec3(2.0f, 0.2f, 2.0f), gridOpts);
	if (!gridPoint.IsValid() || gridPoint.resolvedBackend != ENavigationBackend::NavGridXZ)
	{
		std::cerr << "[NavigationAICheck] NavGrid ProjectPoint failed.\n";
		return false;
	}

	NavigationQueryOptions meshOpts;
	meshOpts.backend = ENavigationBackend::NavMesh3D;
	if (!NavigationQuery::IsPointNavigable(scene.get(), &world, vec3(2.0f, 0.2f, 2.0f), meshOpts) ||
		!NavigationQuery::IsSegmentNavigable(scene.get(), &world, vec3(2.0f, 0.0f, 2.0f), vec3(12.0f, 0.0f, 12.0f), meshOpts))
	{
		std::cerr << "[NavigationAICheck] NavMesh point/segment navigability check failed.\n";
		return false;
	}

	const NavigationPathResult entityPath = NavigationQuery::FindPathForEntity(*scene, walker, vec3(12.0f, 0.0f, 12.0f), meshOpts);
	if (!entityPath.Succeeded() || entityPath.waypoints.size() < 2)
	{
		std::cerr << "[NavigationAICheck] FindPathForEntity failed for Transform-only entity.\n";
		return false;
	}

	// 3. Collider 기반 NavigationProfile 산출 및 Override 검증 (NAV-A03)
	{
		auto& boxCol = world.emplace<ColliderComponent>(walker);
		BoxShape boxShape;
		boxShape.Size = vec3(1.0f, 2.0f, 0.5f);
		(void)boxCol.SetShape(boxShape);
		(void)walkerTr.SetEulerRotation(vec3(0.0f, 45.0f, 0.0f));
		(void)walkerTr.SetLocalScale(vec3(2.0f, 1.0f, 1.0f));
		TransformSystem::UpdateRootWorld(walkerTr, walkerWt);

		const NavigationProfile boxProfile = NavigationQuery::BuildProfileFromEntity(world, walker);
		// halfX = 1.0, halfZ = 0.25, 45도 회전 투영 반경 = (1.0 + 0.25) * cos(45°) ≈ 0.8839
		if (boxProfile.agentRadius < 0.85f || boxProfile.agentRadius > 0.92f || std::abs(boxProfile.agentHeight - 2.0f) > 1e-2f)
		{
			std::cerr << "[NavigationAICheck] BoxShape BuildProfileFromEntity mismatch: radius=" << boxProfile.agentRadius
				<< " height=" << boxProfile.agentHeight << "\n";
			return false;
		}

		// Override 덮어쓰기 확인
		NavigationProfileOverride ov;
		ov.agentRadius = 0.35f;
		ov.agentHeight = 1.6f;
		ov.checkCompatibility = true;
		const NavigationProfile overridden = NavigationQuery::BuildProfileFromEntity(world, walker, ov);
		if (std::abs(overridden.agentRadius - 0.35f) > 1e-4f || std::abs(overridden.agentHeight - 1.6f) > 1e-4f || !overridden.checkCompatibility)
		{
			std::cerr << "[NavigationAICheck] NavigationProfileOverride failed.\n";
			return false;
		}

		// SphereShape (스케일 2배)
		SphereShape sphereShape;
		sphereShape.Radius = 0.5f;
		(void)boxCol.SetShape(sphereShape);
		(void)walkerTr.SetEulerRotation(vec3(0.0f));
		(void)walkerTr.SetLocalScale(vec3(2.0f, 1.0f, 1.0f));
		TransformSystem::UpdateRootWorld(walkerTr, walkerWt);
		const NavigationProfile sphereProfile = NavigationQuery::BuildProfileFromEntity(world, walker);
		if (std::abs(sphereProfile.agentRadius - 1.0f) > 1e-3f || std::abs(sphereProfile.agentHeight - 2.0f) > 1e-3f)
		{
			std::cerr << "[NavigationAICheck] SphereShape BuildProfileFromEntity mismatch.\n";
			return false;
		}

		// CapsuleShape
		CapsuleShape capsuleShape;
		capsuleShape.Radius = 0.4f;
		capsuleShape.Height = 2.0f;
		(void)boxCol.SetShape(capsuleShape);
		(void)walkerTr.SetLocalScale(vec3(1.0f));
		TransformSystem::UpdateRootWorld(walkerTr, walkerWt);
		const NavigationProfile capsuleProfile = NavigationQuery::BuildProfileFromEntity(world, walker);
		if (std::abs(capsuleProfile.agentRadius - 0.4f) > 1e-3f || std::abs(capsuleProfile.agentHeight - 2.0f) > 1e-3f)
		{
			std::cerr << "[NavigationAICheck] CapsuleShape BuildProfileFromEntity mismatch.\n";
			return false;
		}

		// Collider2DComponent
		const entt::entity entity2D = world.create();
		auto& tr2D = world.emplace<TransformComponent>(entity2D);
		auto& wt2D = world.emplace<WorldTransformComponent>(entity2D);
		TransformSystem::UpdateRootWorld(tr2D, wt2D);
		auto& col2D = world.emplace<Collider2DComponent>(entity2D);
		Circle2DShape c2d;
		c2d.Radius = 0.6f;
		(void)col2D.SetShape(c2d);
		const NavigationProfile profile2D = NavigationQuery::BuildProfileFromEntity(world, entity2D);
		if (!profile2D.is2D || std::abs(profile2D.agentRadius - 0.6f) > 1e-3f)
		{
			std::cerr << "[NavigationAICheck] Collider2D BuildProfileFromEntity mismatch.\n";
			return false;
		}
	}

	// 4. Profile 호환성 검사 (NAV-A08)
	{
		NavigationQueryOptions compatOpts;
		compatOpts.backend = ENavigationBackend::NavMesh3D;
		compatOpts.profile.checkCompatibility = true;
		compatOpts.profile.agentRadius = 0.35f;
		compatOpts.profile.agentHeight = 1.6f;
		if (!NavigationQuery::FindPath(scene.get(), &world, vec3(2.0f, 0.0f, 2.0f), vec3(10.0f, 0.0f, 10.0f), compatOpts).Succeeded())
		{
			std::cerr << "[NavigationAICheck] Compatible profile should succeed.\n";
			return false;
		}

		compatOpts.profile.agentRadius = 1.0f;
		const NavigationPathResult tooWide = NavigationQuery::FindPath(scene.get(), &world, vec3(2.0f, 0.0f, 2.0f), vec3(10.0f, 0.0f, 10.0f), compatOpts);
		if (tooWide.status != ENavigationQueryStatus::IncompatibleProfile)
		{
			std::cerr << "[NavigationAICheck] Oversized agentRadius should return IncompatibleProfile.\n";
			return false;
		}

		compatOpts.profile.agentRadius = 0.35f;
		compatOpts.profile.agentHeight = 2.5f;
		const NavigationPathResult tooTall = NavigationQuery::FindPath(scene.get(), &world, vec3(2.0f, 0.0f, 2.0f), vec3(10.0f, 0.0f, 10.0f), compatOpts);
		if (tooTall.status != ENavigationQueryStatus::IncompatibleProfile)
		{
			std::cerr << "[NavigationAICheck] Oversized agentHeight should return IncompatibleProfile.\n";
			return false;
		}

		NavigationQueryOptions gridCompatOpts;
		gridCompatOpts.backend = ENavigationBackend::NavGridXZ;
		gridCompatOpts.profile.checkCompatibility = true;
		gridCompatOpts.profile.agentRadius = 0.8f;
		const NavigationPathResult gridTooWide = NavigationQuery::FindPath(scene.get(), &world, vec3(2.5f, 0.0f, 2.5f), vec3(10.5f, 0.0f, 10.5f), gridCompatOpts);
		if (gridTooWide.status != ENavigationQueryStatus::IncompatibleProfile)
		{
			std::cerr << "[NavigationAICheck] Oversized agentRadius on NavGrid should return IncompatibleProfile.\n";
			return false;
		}
	}

	// 5. Collider Sweep/Slide 이동 검증 (NAV-A04)
	{
		// 정적 벽 배치 (x = 5..6, y = 0..4, z = 0..10)
		const entt::entity wall = world.create();
		auto& wallTr = world.emplace<TransformComponent>(wall);
		(void)wallTr.SetLocalPosition(vec3(5.5f, 1.0f, 5.0f));
		auto& wallWt = world.emplace<WorldTransformComponent>(wall);
		TransformSystem::UpdateRootWorld(wallTr, wallWt);
		auto& wallCol = world.emplace<ColliderComponent>(wall);
		BoxShape wallBox;
		wallBox.Size = vec3(1.0f, 2.0f, 10.0f);
		(void)wallCol.SetShape(wallBox);

		const entt::entity slider = world.create();
		auto& sliderTr = world.emplace<TransformComponent>(slider);
		(void)sliderTr.SetLocalPosition(vec3(4.0f, 0.5f, 3.0f));
		auto& sliderWt = world.emplace<WorldTransformComponent>(slider);
		TransformSystem::UpdateRootWorld(sliderTr, sliderWt);
		auto& sliderCol = world.emplace<ColliderComponent>(slider);
		SphereShape sliderSphere;
		sliderSphere.Radius = 0.5f;
		(void)sliderCol.SetShape(sliderSphere);

		// 벽 쪽(+X)과 전방(+Z)으로 대각 이동 → x=5.0 경계를 뚫지 않고 +Z로 슬라이드해야 함
		const NavigationMoveResult slideRes = NavigationQuery::MoveEntityWithColliderSweep(*scene, slider, vec3(2.0f, 0.0f, 2.0f));
		if (!slideRes.collided || !slideRes.moved || slideRes.finalPosition.x > 4.6f || slideRes.finalPosition.z <= 3.5f)
		{
			std::cerr << "[NavigationAICheck] ColliderSweepSlide failed: collided=" << slideRes.collided
				<< " final=(" << slideRes.finalPosition.x << ", " << slideRes.finalPosition.z << ")\n";
			return false;
		}
	}

	// 6. 이동 어댑터(RigidBody / KCC) 및 외부 제어권 보호 (NAV-A05)
	{
		NavigationMoveIntent intent;
		intent.hasWaypoint = true;
		intent.desiredDirection = vec3(1.0f, 0.0f, 0.0f);
		intent.desiredSpeed = 4.0f;
		intent.desiredVelocity = vec3(4.0f, 0.0f, 0.0f);

		// Dynamic RigidBody: 수직 속도(-3.0) 보존, Transform 직접 덮어쓰기 안 함
		const entt::entity rbEntity = world.create();
		auto& rbTr = world.emplace<TransformComponent>(rbEntity);
		(void)rbTr.SetLocalPosition(vec3(1.0f, 2.0f, 1.0f));
		auto& rbWt = world.emplace<WorldTransformComponent>(rbEntity);
		TransformSystem::UpdateRootWorld(rbTr, rbWt);
		auto& rb = world.emplace<RigidBodyComponent>(rbEntity);
		rb.BodyType = ERigidBodyType::Dynamic;
		rb.LinearVelocity = vec3(0.0f, -3.0f, 0.0f);

		const NavigationMoveResult rbRes = NavigationQuery::ApplyMovementIntent(*scene, rbEntity, intent, 0.1f);
		if (rbRes.usedBackend != ENavigationMovementBackend::RigidBodyVelocity || !rbRes.moved ||
			std::abs(rb.LinearVelocity.x - 4.0f) > 1e-4f || std::abs(rb.LinearVelocity.y - (-3.0f)) > 1e-4f ||
			std::abs(rbTr.position.x - 1.0f) > 1e-4f)
		{
			std::cerr << "[NavigationAICheck] RigidBodyVelocity adapter failed.\n";
			return false;
		}

		// CharacterController: MoveInput 설정, Transform 직접 덮어쓰기 안 함
		const entt::entity kccEntity = world.create();
		auto& kccTr = world.emplace<TransformComponent>(kccEntity);
		(void)kccTr.SetLocalPosition(vec3(3.0f, 0.0f, 3.0f));
		auto& kccWt = world.emplace<WorldTransformComponent>(kccEntity);
		TransformSystem::UpdateRootWorld(kccTr, kccWt);
		auto& kcc = world.emplace<CharacterControllerComponent>(kccEntity);

		const NavigationMoveResult kccRes = NavigationQuery::ApplyMovementIntent(*scene, kccEntity, intent, 0.1f);
		if (kccRes.usedBackend != ENavigationMovementBackend::CharacterController || !kccRes.moved ||
			glm::length(kcc.MoveInput) < 0.5f || std::abs(kccTr.position.x - 3.0f) > 1e-4f)
		{
			std::cerr << "[NavigationAICheck] CharacterController adapter failed.\n";
			return false;
		}

		// 외부 제어권 보호 확인 (종료 전 반드시 nullptr 복원)
		NavigationSystem::SetExternalControllerCheck([](const entt::registry&, entt::entity target) -> bool
		{
			return target != entt::null;
		});
		rb.LinearVelocity = vec3(0.0f, -3.0f, 0.0f);
		const NavigationMoveResult blockedRes = NavigationQuery::ApplyMovementIntent(*scene, rbEntity, intent, 0.1f);
		NavigationSystem::SetExternalControllerCheck(nullptr);
		if (!blockedRes.blockedByExternalControl || blockedRes.moved || std::abs(rb.LinearVelocity.x) > 1e-4f)
		{
			std::cerr << "[NavigationAICheck] External control protection failed.\n";
			return false;
		}
	}

	NavigationSystem::RemoveSceneNavMesh(scene.get());
	NavigationSystem::RemoveSceneNavGrid(scene.get());
	return true;
}

bool TestNavGridBakeImprovements()
{
	// 1. NAV-G01: 256m 초과 대규모 영역에서도 autoScaleCellSize로 끝단까지 잘리지 않음
	{
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		auto& world = scene->GetRegistry();

		const auto farWall = scene->CreateEntity().GetEntityHandle();
		auto& tr = world.get_or_emplace<TransformComponent>(farWall);
		(void)tr.SetLocalPosition(vec3(390.0f, 1.0f, 390.0f));
		auto& wt = world.get_or_emplace<WorldTransformComponent>(farWall);
		TransformSystem::UpdateRootWorld(tr, wt);
		auto& col = world.emplace<ColliderComponent>(farWall);
		(void)col.SetShape(BoxShape{ vec3(4.0f, 2.0f, 4.0f) });

		const auto originFloor = scene->CreateEntity().GetEntityHandle();
		auto& tr0 = world.get_or_emplace<TransformComponent>(originFloor);
		(void)tr0.SetLocalPosition(vec3(0.0f, -0.5f, 0.0f));
		auto& wt0 = world.get_or_emplace<WorldTransformComponent>(originFloor);
		TransformSystem::UpdateRootWorld(tr0, wt0);
		auto& col0 = world.emplace<ColliderComponent>(originFloor);
		(void)col0.SetShape(BoxShape{ vec3(4.0f, 0.2f, 4.0f) });

		NavGridBakeSettings settings;
		settings.cellSize = 0.5f;
		settings.maxGridExtent = 256;
		settings.autoScaleCellSize = true;

		NavGrid largeGrid;
		if (!largeGrid.BakeFromScene(*scene, settings))
		{
			std::cerr << "[NavigationAICheck] NAV-G01: BakeFromScene failed.\n";
			return false;
		}
		int32 cx = -1, cz = -1;
		if (largeGrid.GetCellSize() <= 0.5f || !largeGrid.WorldToCell(vec3(390.0f, 0.0f, 390.0f), cx, cz) ||
			largeGrid.IsWalkable(cx, cz))
		{
			std::cerr << "[NavigationAICheck] NAV-G01: Large scene >256m clipped or far wall not baked.\n";
			return false;
		}
	}

	// 2. NAV-G02 & NAV-G04: Terrain 모드 NoSurface 차단 및 에이전트 경사 제한 적용
	{
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		auto& world = scene->GetRegistry();

		const auto terrainEnt = scene->CreateEntity().GetEntityHandle();
		auto& tr = world.get_or_emplace<TransformComponent>(terrainEnt);
		(void)tr.SetLocalPosition(vec3(8.0f, 0.0f, 8.0f));
		auto& wt = world.get_or_emplace<WorldTransformComponent>(terrainEnt);
		TransformSystem::UpdateRootWorld(tr, wt);

		auto& terrain = world.emplace<TerrainComponent>(terrainEnt);
		terrain.Width = 16.0f;
		terrain.Length = 16.0f;
		terrain.Resolution = 4;
		terrain.MaxHeight = 10.0f;
		terrain.WalkableMaxSlopeDeg = 60.0f;
		// 5x5 정점: 왼쪽(x=0..1)은 평지(0), 오른쪽(x=2..4)은 급경사(x=2->0, x=3->0.25, x=4->0.5 => ~32도)
		terrain.HeightData.assign(25, 0.0f);
		for (uint32 z = 0; z <= 4; ++z)
		{
			terrain.HeightData[z * 5 + 3] = 0.25f; // +2.5m over 4m => atan(2.5/4) ≈ 32 deg
			terrain.HeightData[z * 5 + 4] = 0.50f;
		}

		NavGrid terrainGrid(32, 32, 1.0f, vec3(0.0f));
		terrainGrid.BakeObstaclesFromScene(*scene, 0.4f, 20.0f, 0.5f, 1.8f, true, true);

		// 지형 평지 위 (4, 8)은 walkable, 지형 밖 빈 영역 (25, 25)은 NoSurface로 unwalkable
		if (!terrainGrid.IsWalkable(4, 8) || terrainGrid.IsWalkable(25, 25))
		{
			std::cerr << "[NavigationAICheck] NAV-G02: Terrain surface/no-surface walkability mismatch.\n";
			return false;
		}
		// 지형 경사 32도 구간(x=10..14)은 Terrain WalkableMaxSlopeDeg=60보다 엄격한 agent maxSlope=20에 의해 차단되어야 함
		if (terrainGrid.IsWalkable(12, 8))
		{
			std::cerr << "[NavigationAICheck] NAV-G04: Agent maxSlopeDegrees=20 did not block ~32 deg slope.\n";
			return false;
		}
	}

	// 3. NAV-G06, NAV-G07, NAV-G08: 바닥/천장 Clearance, 격자 밖 AABB 보호, 재베이크 초기화
	{
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		auto& world = scene->GetRegistry();

		// 바닥 (y: -1.0..0.0) -> stepHeight(0.5) 이하이므로 통과 가능해야 함
		const auto floorEnt = scene->CreateEntity().GetEntityHandle();
		auto& fTr = world.get_or_emplace<TransformComponent>(floorEnt);
		(void)fTr.SetLocalPosition(vec3(5.0f, -0.5f, 5.0f));
		auto& fWt = world.get_or_emplace<WorldTransformComponent>(floorEnt);
		TransformSystem::UpdateRootWorld(fTr, fWt);
		(void)world.emplace<ColliderComponent>(floorEnt).SetShape(BoxShape{ vec3(10.0f, 1.0f, 10.0f) });

		// 머리 위 다리 (y: 2.2..2.8) -> agentHeight(1.8) 위이므로 통과 가능해야 함
		const auto bridgeEnt = scene->CreateEntity().GetEntityHandle();
		auto& bTr = world.get_or_emplace<TransformComponent>(bridgeEnt);
		(void)bTr.SetLocalPosition(vec3(3.0f, 2.5f, 3.0f));
		auto& bWt = world.get_or_emplace<WorldTransformComponent>(bridgeEnt);
		TransformSystem::UpdateRootWorld(bTr, bWt);
		(void)world.emplace<ColliderComponent>(bridgeEnt).SetShape(BoxShape{ vec3(2.0f, 0.6f, 2.0f) });

		// 격자 밖 장애물 (x=50, 격자 [0..10] 밖) -> 가장자리 셀 (9, 5)를 막지 않아야 함
		const auto outEnt = scene->CreateEntity().GetEntityHandle();
		auto& oTr = world.get_or_emplace<TransformComponent>(outEnt);
		(void)oTr.SetLocalPosition(vec3(50.0f, 1.0f, 5.0f));
		auto& oWt = world.get_or_emplace<WorldTransformComponent>(outEnt);
		TransformSystem::UpdateRootWorld(oTr, oWt);
		(void)world.emplace<ColliderComponent>(outEnt).SetShape(BoxShape{ vec3(2.0f, 2.0f, 2.0f) });

		// 실제 벽 (x=7, y: 0..2, z=5) -> 막아야 함
		const auto wallEnt = scene->CreateEntity().GetEntityHandle();
		auto& wTr = world.get_or_emplace<TransformComponent>(wallEnt);
		(void)wTr.SetLocalPosition(vec3(7.0f, 1.0f, 5.0f));
		auto& wWt = world.get_or_emplace<WorldTransformComponent>(wallEnt);
		TransformSystem::UpdateRootWorld(wTr, wWt);
		(void)world.emplace<ColliderComponent>(wallEnt).SetShape(BoxShape{ vec3(1.0f, 2.0f, 1.0f) });

		NavGrid grid(10, 10, 1.0f, vec3(0.0f));
		grid.BakeObstaclesFromScene(*scene, 0.4f, 45.0f, 0.5f, 1.8f, false);

		if (!grid.IsWalkable(3, 3))
		{
			std::cerr << "[NavigationAICheck] NAV-G06: Floor or overhead bridge blocked cell.\n";
			return false;
		}
		if (!grid.IsWalkable(9, 5))
		{
			std::cerr << "[NavigationAICheck] NAV-G07: Out-of-bounds obstacle polluted boundary cell.\n";
			return false;
		}
		if (grid.IsWalkable(7, 5))
		{
			std::cerr << "[NavigationAICheck] NAV-G06: Ground-level wall did not block cell.\n";
			return false;
		}

		// NAV-G08: 벽 제거 후 재베이크 시 (7, 5)가 walkable로 복구되어야 함
		world.destroy(wallEnt);
		grid.BakeObstaclesFromScene(*scene, 0.4f, 45.0f, 0.5f, 1.8f, false);
		if (!grid.IsWalkable(7, 5))
		{
			std::cerr << "[NavigationAICheck] NAV-G08: Rebake did not reset previous blocked cells.\n";
			return false;
		}
	}

	return true;
}

bool TestNavigation2DXY()
{
	// 1. NAV-2D01: XY 평면 경로 탐색, Z 좌표 유지, 대각선 코너 컷 방지
	{
		NavGrid xyGrid(10, 10, 1.0f, vec3(0.0f, 0.0f, 5.0f));
		xyGrid.SetPlane(ENavGridPlane::XY);
		xyGrid.SetWalkable(1, 0, false);
		xyGrid.SetWalkable(0, 1, false);
		std::vector<vec3> cornerPath;
		if (xyGrid.FindPath(vec3(0.5f, 0.5f, 5.0f), vec3(1.5f, 1.5f, 5.0f), cornerPath, true))
		{
			std::cerr << "[NavigationAICheck] NAV-2D01: XY diagonal corner cut should be blocked.\n";
			return false;
		}

		NavGrid openXY(10, 10, 1.0f, vec3(0.0f, 0.0f, 5.0f));
		openXY.SetPlane(ENavGridPlane::XY);
		openXY.SetWalkable(4, 3, false);
		openXY.SetWalkable(4, 4, false);
		openXY.SetWalkable(4, 5, false);
		std::vector<vec3> xyPath;
		if (!openXY.FindPath(vec3(1.5f, 4.5f, 2.0f), vec3(7.5f, 4.5f, 9.0f), xyPath, true) || xyPath.size() < 2)
		{
			std::cerr << "[NavigationAICheck] NAV-2D01: XY FindPath failed.\n";
			return false;
		}
		for (const vec3& wp : xyPath)
		{
			if (std::abs(wp.z - 5.0f) > 1e-4f)
			{
				std::cerr << "[NavigationAICheck] NAV-2D01: XY waypoint Z did not preserve grid origin Z.\n";
				return false;
			}
		}
	}

	// 2. NAV-2D02 & NAV-2D03: Collider2D(오프셋/레이어/트리거) + Tilemap(음수 좌표/부분 갱신) 베이크
	{
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		auto& world = scene->GetRegistry();

		// 바닥/영역 기준용 먼 코너 콜라이더 2개 (Mask=1)
		const auto minAnchor = scene->CreateEntity().GetEntityHandle();
		auto& minTr = world.get_or_emplace<TransformComponent>(minAnchor);
		(void)minTr.SetLocalPosition(vec3(-6.0f, -6.0f, 0.0f));
		TransformSystem::UpdateRootWorld(minTr, world.get_or_emplace<WorldTransformComponent>(minAnchor));
		(void)world.emplace<Collider2DComponent>(minAnchor).SetShape(Box2DShape{ vec2(0.5f, 0.5f) });

		const auto maxAnchor = scene->CreateEntity().GetEntityHandle();
		auto& maxTr = world.get_or_emplace<TransformComponent>(maxAnchor);
		(void)maxTr.SetLocalPosition(vec3(6.0f, 6.0f, 0.0f));
		TransformSystem::UpdateRootWorld(maxTr, world.get_or_emplace<WorldTransformComponent>(maxAnchor));
		(void)world.emplace<Collider2DComponent>(maxAnchor).SetShape(Box2DShape{ vec2(0.5f, 0.5f) });

		// Trigger(무시되어야 함) 및 Mask=2 레이어 콜라이더(마스크=1일 때 무시되어야 함)
		const auto triggerEnt = scene->CreateEntity().GetEntityHandle();
		auto& trigTr = world.get_or_emplace<TransformComponent>(triggerEnt);
		(void)trigTr.SetLocalPosition(vec3(2.0f, 2.0f, 0.0f));
		TransformSystem::UpdateRootWorld(trigTr, world.get_or_emplace<WorldTransformComponent>(triggerEnt));
		auto& trigCol = world.emplace<Collider2DComponent>(triggerEnt);
		(void)trigCol.SetShape(Circle2DShape{ 0.5f });
		ColliderSettings trigSettings = trigCol.GetSettings();
		trigSettings.IsTrigger = true;
		(void)trigCol.SetSettings(trigSettings);

		const auto layer2Ent = scene->CreateEntity().GetEntityHandle();
		auto& l2Tr = world.get_or_emplace<TransformComponent>(layer2Ent);
		(void)l2Tr.SetLocalPosition(vec3(3.0f, 3.0f, 0.0f));
		TransformSystem::UpdateRootWorld(l2Tr, world.get_or_emplace<WorldTransformComponent>(layer2Ent));
		auto& l2Col = world.emplace<Collider2DComponent>(layer2Ent);
		(void)l2Col.SetShape(Circle2DShape{ 0.5f });
		ColliderSettings l2Settings = l2Col.GetSettings();
		l2Settings.CollisionLayer = 2u;
		(void)l2Col.SetSettings(l2Settings);

		// 오프셋 있는 Box2D 장애물 (위치 (0,0), 오프셋 (2, 0) => (2, 0) 차단)
		const auto boxEnt = scene->CreateEntity().GetEntityHandle();
		auto& boxTr = world.get_or_emplace<TransformComponent>(boxEnt);
		TransformSystem::UpdateRootWorld(boxTr, world.get_or_emplace<WorldTransformComponent>(boxEnt));
		auto& boxCol = world.emplace<Collider2DComponent>(boxEnt);
		(void)boxCol.SetOffset(vec2(2.0f, 0.0f));
		(void)boxCol.SetShape(Box2DShape{ vec2(1.0f, 1.0f) });

#if BAM_WITH_TILEMAP_MODULE
		// 음수 좌표 Tilemap 벽 (x=-3, y=-2..2)
		const auto tileEnt = scene->CreateEntity().GetEntityHandle();
		auto& tileTr = world.get_or_emplace<TransformComponent>(tileEnt);
		TransformSystem::UpdateRootWorld(tileTr, world.get_or_emplace<WorldTransformComponent>(tileEnt));
		auto& tilemap = world.emplace<TilemapComponent>(tileEnt);
		tilemap.cellSize = vec2(1.0f, 1.0f);
		for (int32 ty = -2; ty <= 2; ++ty)
		{
			SavedTile st;
			st.x = -3;
			st.y = ty;
			st.isAutotile = true;
			tilemap.savedTiles.push_back(st);
		}
#endif

		NavGridBakeSettings bake2D;
		bake2D.plane = ENavGridPlane::XY;
		bake2D.cellSize = 0.5f;
		bake2D.agentRadius = 0.1f;
		bake2D.collisionLayerMask = 1u;
		bake2D.bakeTilemapObstacles = true;

		NavGrid grid2D;
		if (!grid2D.BakeFromScene(*scene, bake2D) || !grid2D.Is2DXY())
		{
			std::cerr << "[NavigationAICheck] NAV-2D02: BakeFromScene 2D failed.\n";
			return false;
		}

		int32 cx = 0, cy = 0;
		if (!grid2D.WorldToCell(vec3(2.0f, 2.0f, 0.0f), cx, cy) || !grid2D.IsWalkable(cx, cy) ||
			!grid2D.WorldToCell(vec3(3.0f, 3.0f, 0.0f), cx, cy) || !grid2D.IsWalkable(cx, cy))
		{
			std::cerr << "[NavigationAICheck] NAV-2D02: Trigger or filtered CollisionLayer blocked 2D cell.\n";
			return false;
		}
		if (!grid2D.WorldToCell(vec3(2.0f, 0.0f, 0.0f), cx, cy) || grid2D.IsWalkable(cx, cy))
		{
			std::cerr << "[NavigationAICheck] NAV-2D02: Offset Box2DCollider did not block expected cell.\n";
			return false;
		}
#if BAM_WITH_TILEMAP_MODULE
		if (!grid2D.WorldToCell(vec3(-2.5f, 0.5f, 0.0f), cx, cy) || grid2D.IsWalkable(cx, cy))
		{
			std::cerr << "[NavigationAICheck] NAV-2D03: Negative-chunk Tilemap tile (-3, 0) did not block cell.\n";
			return false;
		}

		// NAV-2D03: 부분 타일 갱신으로 (-3, 0) 통로 개방
		if (grid2D.UpdateTilemapCell2D(tilemap, mat4(1.0f), -3, 0, false, 0.0f) <= 0 ||
			!grid2D.WorldToCell(vec3(-2.5f, 0.5f, 0.0f), cx, cy) || !grid2D.IsWalkable(cx, cy))
		{
			std::cerr << "[NavigationAICheck] NAV-2D03: UpdateTilemapCell2D failed to reopen tile.\n";
			return false;
		}
#endif
	}

	// 3. NAV-2D04 & NAV-A06: 2D/3D 혼용 방지, RigidBody2D 어댑터, NavAgent XY 이동
	{
		std::unique_ptr<Scene, ReleaseObject> scene(Scene::Create());
		auto& world = scene->GetRegistry();

		auto xyGrid = std::make_shared<NavGrid>(12, 12, 1.0f, vec3(0.0f, 0.0f, 3.0f));
		xyGrid->SetPlane(ENavGridPlane::XY);
		NavigationSystem::SetSceneNavGrid(scene.get(), xyGrid);

		// XZ 백엔드를 명시하면 XY 그리드는 거부되어야 함
		NavigationQueryOptions xzOpts;
		xzOpts.backend = ENavigationBackend::NavGridXZ;
		if (NavigationQuery::FindPath(scene.get(), &world, vec3(1.5f, 1.5f, 3.0f), vec3(8.5f, 8.5f, 3.0f), xzOpts).status !=
			ENavigationQueryStatus::NoNavigationData)
		{
			std::cerr << "[NavigationAICheck] NAV-2D04: NavGridXZ query should not use XY grid.\n";
			return false;
		}

		NavigationQueryOptions xyOpts;
		xyOpts.backend = ENavigationBackend::NavGridXY2D;
		if (!NavigationQuery::FindPath(scene.get(), &world, vec3(1.5f, 1.5f, 3.0f), vec3(8.5f, 8.5f, 3.0f), xyOpts).Succeeded())
		{
			std::cerr << "[NavigationAICheck] NAV-2D04: NavGridXY2D query failed.\n";
			return false;
		}

		// Dynamic RigidBody2D 어댑터 확인
		const auto rb2dEnt = scene->CreateEntity().GetEntityHandle();
		auto& rb2dTr = world.get_or_emplace<TransformComponent>(rb2dEnt);
		(void)rb2dTr.SetLocalPosition(vec3(1.5f, 1.5f, 3.0f));
		TransformSystem::UpdateRootWorld(rb2dTr, world.get_or_emplace<WorldTransformComponent>(rb2dEnt));
		auto& rb2d = world.emplace<RigidBody2DComponent>(rb2dEnt);
		rb2d.BodyType = ERigidBodyType::Dynamic;

		NavigationMoveIntent intent;
		intent.hasWaypoint = true;
		intent.desiredDirection = vec3(1.0f, 0.0f, 0.0f);
		intent.desiredSpeed = 4.0f;
		intent.desiredVelocity = vec3(4.0f, 0.0f, 0.0f);
		const NavigationMoveResult rb2dRes = NavigationQuery::ApplyMovementIntent(*scene, rb2dEnt, intent, 0.1f);
		if (rb2dRes.usedBackend != ENavigationMovementBackend::RigidBody2DVelocity || !rb2dRes.moved ||
			std::abs(rb2d.LinearVelocity.x - 4.0f) > 1e-4f || std::abs(rb2dTr.position.x - 1.5f) > 1e-4f)
		{
			std::cerr << "[NavigationAICheck] NAV-A06: RigidBody2DVelocity adapter failed.\n";
			return false;
		}

		// NavAgentComponent XY 이동 및 Z 보존
		const auto agent2D = scene->CreateEntity().GetEntityHandle();
		auto& agTr = world.get_or_emplace<TransformComponent>(agent2D);
		(void)agTr.SetLocalPosition(vec3(1.5f, 1.5f, 3.0f));
		TransformSystem::UpdateRootWorld(agTr, world.get_or_emplace<WorldTransformComponent>(agent2D));
		auto& ag = world.emplace<NavAgentComponent>(agent2D);
		ag.moveSpeed = 6.0f;
		ag.stoppingDistance = 0.2f;
		ag.SetDestination(vec3(7.5f, 7.5f, 3.0f));

		for (int i = 0; i < 40; ++i)
		{
			NavigationSystem::ProcessScene(*scene, 0.05f);
			if (ag.reachedDestination)
			{
				break;
			}
		}
		if (!ag.reachedDestination || std::abs(agTr.position.y - 7.5f) > 0.3f || std::abs(agTr.position.z - 3.0f) > 1e-4f)
		{
			std::cerr << "[NavigationAICheck] NAV-2D04: NavAgent XY movement failed.\n";
			return false;
		}

		NavigationSystem::RemoveSceneNavGrid(scene.get());
	}

	// 4. NavGrid v2 파일 포맷 (XY 평면 + 베이크 프로파일) 왕복 영속성
	{
		NavGrid saveGrid(8, 8, 1.0f, vec3(0.0f, 0.0f, 3.0f));
		saveGrid.SetPlane(ENavGridPlane::XY);
		saveGrid.SetBakedAgentRadius(0.75f);
		saveGrid.SetBakedAgentHeight(1.6f);
		saveGrid.SetBakedMaxSlopeDegrees(30.0f);
		saveGrid.SetWalkable(3, 4, false);

		const auto v2Folder = std::filesystem::temp_directory_path() / L"BamNavGridV2Check";
		std::error_code ec;
		std::filesystem::remove_all(v2Folder, ec);
		std::filesystem::create_directories(v2Folder, ec);
		const auto v2Path = v2Folder / L"nav2d_v2.bamnavgrid";

		if (!saveGrid.SaveToFile(v2Path))
		{
			std::cerr << "[NavigationAICheck] NavGrid v2 SaveToFile failed.\n";
			std::filesystem::remove_all(v2Folder, ec);
			return false;
		}

		NavGrid loadGrid;
		const bool loaded = loadGrid.LoadFromFile(v2Path);
		std::filesystem::remove_all(v2Folder, ec);
		if (!loaded || !loadGrid.Is2DXY() ||
			std::abs(loadGrid.GetBakedAgentRadius() - 0.75f) > 1e-4f ||
			std::abs(loadGrid.GetBakedAgentHeight() - 1.6f) > 1e-4f ||
			std::abs(loadGrid.GetBakedMaxSlopeDegrees() - 30.0f) > 1e-4f ||
			loadGrid.IsWalkable(3, 4) || !loadGrid.IsWalkable(2, 2))
		{
			std::cerr << "[NavigationAICheck] NavGrid v2 LoadFromFile round-trip mismatch.\n";
			return false;
		}
	}

	return true;
}

bool TestNavMeshCostSpatialAndDynamicObstacles()
{
	// 1. NAV-L06: 비용 경계 보존 및 고비용 중앙 띠 우회
	{
		NavMeshBuildInput input;
		// 3x3 타일(각 2m x 2m): z = 2..4 중앙 띠만 cost = 20.0, 단 x = 4..6 우회 통로는 cost = 1.0
		for (int32 z = 0; z < 3; ++z)
		{
			for (int32 x = 0; x < 3; ++x)
			{
				const f32 x0 = static_cast<f32>(x) * 2.0f;
				const f32 z0 = static_cast<f32>(z) * 2.0f;
				const f32 cost = (z == 1 && x < 2) ? 20.0f : 1.0f;
				input.AddQuad(vec3(x0, 0.0f, z0), vec3(x0, 0.0f, z0 + 2.0f),
					vec3(x0 + 2.0f, 0.0f, z0 + 2.0f), vec3(x0 + 2.0f, 0.0f, z0), cost);
			}
		}

		NavMesh navMesh;
		if (!navMesh.Build(input))
		{
			std::cerr << "[NavigationAICheck] NAV-L06: Failed to build cost-varied NavMesh.\n";
			return false;
		}
		if (navMesh.GetPolygonCount() < 2)
		{
			std::cerr << "[NavigationAICheck] NAV-L06: Different cost polygons merged unexpectedly.\n";
			return false;
		}

		std::vector<vec3> path;
		if (!navMesh.FindPath(vec3(1.0f, 0.0f, 1.0f), vec3(1.0f, 0.0f, 5.0f), path) || path.size() < 3)
		{
			std::cerr << "[NavigationAICheck] NAV-L06: FindPath failed.\n";
			return false;
		}
		bool detouredEast = false;
		for (const vec3& wp : path)
		{
			if (wp.x > 3.5f)
			{
				detouredEast = true;
			}
		}
		if (!detouredEast)
		{
			std::cerr << "[NavigationAICheck] NAV-L06: Path did not detour around high-cost center band.\n";
			return false;
		}
	}

	// 2. NAV-L10: 64개 초과 폴리곤에서 공간 인덱스 기반 FindClosestPolygon 정확성 확인
	{
		NavMeshBuildInput largeInput;
		for (int32 z = 0; z < 10; ++z)
		{
			for (int32 x = 0; x < 10; ++x)
			{
				const f32 x0 = static_cast<f32>(x) * 2.0f;
				const f32 z0 = static_cast<f32>(z) * 2.0f;
				// 기울기를 다르게 주어 병합되지 않도록 >64개 폴리곤 유지
				const f32 yOffset = ((x + z) % 2 == 0) ? 0.0f : 0.15f;
				largeInput.AddQuad(vec3(x0, yOffset, z0), vec3(x0, yOffset, z0 + 2.0f),
					vec3(x0 + 2.0f, yOffset, z0 + 2.0f), vec3(x0 + 2.0f, yOffset, z0));
			}
		}

		NavMesh largeMesh;
		if (!largeMesh.Build(largeInput) || largeMesh.GetPolygonCount() <= 64)
		{
			std::cerr << "[NavigationAICheck] NAV-L10: Expected > 64 polygons, got " << largeMesh.GetPolygonCount() << "\n";
			return false;
		}

		vec3 snapped(0.0f);
		const int32 polyIdx = largeMesh.FindClosestPolygon(vec3(15.0f, 1.0f, 15.0f), &snapped);
		if (polyIdx < 0 || glm::distance(vec2(snapped.x, snapped.z), vec2(15.0f, 15.0f)) > 0.5f)
		{
			std::cerr << "[NavigationAICheck] NAV-L10: Spatial index FindClosestPolygon returned inaccurate point.\n";
			return false;
		}
	}

	// 3. NAV-L12: NavMesh 동적 장애물 Box/Sphere 우회, 목표 차단, Clear 복원
	{
		NavMeshBuildInput laneInput;
		// 3x3 (각 4m x 4m): 병합 방지를 위해 중앙 열(x=1, z=1)만 cost=2.0f
		for (int32 z = 0; z < 3; ++z)
		{
			for (int32 x = 0; x < 3; ++x)
			{
				const f32 x0 = static_cast<f32>(x) * 4.0f;
				const f32 z0 = static_cast<f32>(z) * 4.0f;
				const f32 cost = (x == 1 && z == 1) ? 2.0f : 1.0f;
				laneInput.AddQuad(vec3(x0, 0.0f, z0), vec3(x0, 0.0f, z0 + 4.0f),
					vec3(x0 + 4.0f, 0.0f, z0 + 4.0f), vec3(x0 + 4.0f, 0.0f, z0), cost);
			}
		}

		NavMesh dynMesh;
		if (!dynMesh.Build(laneInput))
		{
			std::cerr << "[NavigationAICheck] NAV-L12: Failed to build lane NavMesh.\n";
			return false;
		}

		// 중앙 (6, 0, 6) 폴리곤을 Box 동적 장애물로 차단 -> 우회 경로로 돌아가야 함
		if (dynMesh.SetDynamicObstacleBox(vec3(5.0f, -1.0f, 5.0f), vec3(7.0f, 2.0f, 7.0f), true) <= 0)
		{
			std::cerr << "[NavigationAICheck] NAV-L12: SetDynamicObstacleBox affected 0 polygons.\n";
			return false;
		}

		std::vector<vec3> detourPath;
		if (!dynMesh.FindPath(vec3(6.0f, 0.0f, 2.0f), vec3(6.0f, 0.0f, 10.0f), detourPath) || detourPath.size() < 3)
		{
			std::cerr << "[NavigationAICheck] NAV-L12: FindPath failed to detour around dynamic box obstacle.\n";
			return false;
		}
		bool leftCenterLane = false;
		for (const vec3& wp : detourPath)
		{
			if (wp.x < 4.5f || wp.x > 7.5f)
			{
				leftCenterLane = true;
			}
		}
		if (!leftCenterLane)
		{
			std::cerr << "[NavigationAICheck] NAV-L12: Path stayed in blocked center polygon.\n";
			return false;
		}

		// 목표 지점을 Sphere 동적 장애물로 차단 -> 경로 탐색 실패해야 함
		if (dynMesh.SetDynamicObstacleSphere(vec3(6.0f, 0.0f, 10.0f), 1.0f, true) <= 0)
		{
			std::cerr << "[NavigationAICheck] NAV-L12: SetDynamicObstacleSphere affected 0 polygons.\n";
			return false;
		}
		std::vector<vec3> blockedPath;
		if (dynMesh.FindPath(vec3(6.0f, 0.0f, 2.0f), vec3(6.0f, 0.0f, 10.0f), blockedPath))
		{
			std::cerr << "[NavigationAICheck] NAV-L12: FindPath should fail when goal polygon is dynamically blocked.\n";
			return false;
		}

		// ClearDynamicObstacles 호출 후 직선 경로 복원
		dynMesh.ClearDynamicObstacles();
		std::vector<vec3> restoredPath;
		if (!dynMesh.FindPath(vec3(6.0f, 0.0f, 2.0f), vec3(6.0f, 0.0f, 10.0f), restoredPath) || restoredPath.size() < 2)
		{
			std::cerr << "[NavigationAICheck] NAV-L12: FindPath failed after ClearDynamicObstacles.\n";
			return false;
		}
	}

	return true;
}

int main()
{
	std::cout << "[NavigationAICheck] Running NavGrid & A* Pathfinding tests...\n";
	if (!TestNavGridAStar())
	{
		std::cerr << "[NavigationAICheck] FAILED: NavGrid A* Pathfinding\n";
		return 1;
	}

	std::cout << "[NavigationAICheck] Running NavAgentComponent movement tests...\n";
	if (!TestNavAgentMovement())
	{
		std::cerr << "[NavigationAICheck] FAILED: NavAgent movement\n";
		return 1;
	}

	std::cout << "[NavigationAICheck] Running AIPerceptionComponent tests...\n";
	if (!TestAIPerception())
	{
		std::cerr << "[NavigationAICheck] FAILED: AI perception\n";
		return 1;
	}

	std::cout << "[NavigationAICheck] Running Terrain NavGrid bake & persistence tests...\n";
	if (!TestTerrainNavGridBakeAndPersistence())
	{
		std::cerr << "[NavigationAICheck] FAILED: Terrain NavGrid bake & persistence\n";
		return 1;
	}

	std::cout << "[NavigationAICheck] Running 3D Multi-Layer NavMesh tests...\n";
	if (!TestMultiLayerNavMesh())
	{
		std::cerr << "[NavigationAICheck] FAILED: 3D Multi-Layer NavMesh\n";
		return 1;
	}

	if (!TestNavMeshMovementLinks())
	{
		std::cerr << "[NavigationAICheck] FAILED: directional NavMesh jump and drop links\n";
		return 1;
	}

	if (!TestCharacterControllerMovementLink(false, true) || !TestCharacterControllerMovementLink(true, true) ||
		!TestCharacterControllerMovementLink(true, false))
	{
		std::cerr << "[NavigationAICheck] FAILED: KCC NavMesh traversal, blocked-link reroute or stop\n";
		return 1;
	}

	if (!TestCrowdAvoidance(false) || !TestCrowdAvoidance(true))
	{
		std::cerr << "[NavigationAICheck] FAILED: opposing KCC agents did not steer apart\n";
		return 1;
	}
	if (!TestNavBakeExclusionsAndSlope())
	{
		std::cerr << "[NavigationAICheck] FAILED: Nav bake exclusions and slope\n";
		return 1;
	}

	if (!TestNavMeshConvexMerge())
	{
		std::cerr << "[NavigationAICheck] FAILED: NavMesh convex merge\n";
		return 1;
	}

	if (!TestSharedMovementLink())
	{
		std::cerr << "[NavigationAICheck] FAILED: shared link entry was not serialized\n";
		return 1;
	}

	std::cout << "[NavigationAICheck] Running independent navigation query, profile & sweep tests...\n";
	if (!TestIndependentNavigationQueryAndProfile())
	{
		std::cerr << "[NavigationAICheck] FAILED: independent navigation query, profile & sweep\n";
		return 1;
	}

	std::cout << "[NavigationAICheck] Running NavGrid bake improvements (NAV-G01..G09) tests...\n";
	if (!TestNavGridBakeImprovements())
	{
		std::cerr << "[NavigationAICheck] FAILED: NavGrid bake improvements\n";
		return 1;
	}

	std::cout << "[NavigationAICheck] Running 2D XY navigation (NAV-2D01..2D04, NAV-A06) tests...\n";
	if (!TestNavigation2DXY())
	{
		std::cerr << "[NavigationAICheck] FAILED: 2D XY navigation\n";
		return 1;
	}

	std::cout << "[NavigationAICheck] Running 3D NavMesh cost, spatial index & dynamic obstacle tests...\n";
	if (!TestNavMeshCostSpatialAndDynamicObstacles())
	{
		std::cerr << "[NavigationAICheck] FAILED: 3D NavMesh cost, spatial index & dynamic obstacle\n";
		return 1;
	}
	std::cout << "[NavigationAICheck] All tests PASSED successfully!\n";
	return 0;
}
