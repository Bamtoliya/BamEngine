#include "NavGrid.h"
#include "NavMesh.h"
#include "RigidBodyComponent.h"
#include "NavAgentComponent.h"
#include "AIPerceptionComponent.h"
#include "NavigationSystem.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "WorldTransformComponent.h"
#include "TransformSystem.h"
#include "ColliderComponent.h"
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
		tr.SetLocalPosition(vec3(5.0f, 0.0f, 5.0f));
		TransformSystem::UpdateRootWorld(tr, wt);

		auto& col = world.emplace<ColliderComponent>(wallEntity);
		col.SetShape(BoxShape{ vec3(2.0f, 2.0f, 2.0f) });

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
		tr.SetLocalPosition(vec3(1.0f, 0.0f, 1.0f));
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
		aiTr.SetLocalPosition(vec3(0.0f, 0.0f, 0.0f));
		aiTr.SetEulerRotation(vec3(0.0f, 0.0f, 0.0f));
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
		playerTr.SetLocalPosition(vec3(0.0f, 0.0f, 5.0f));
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
		playerTr.SetLocalPosition(vec3(0.0f, 0.0f, -6.0f));
		TransformSystem::UpdateRootWorld(playerTr, playerWt);
		perception.ClearTarget();

		NavigationSystem::ProcessScene(*scene, 0.1f);
		if (perception.HasTarget())
		{
			std::cerr << "AI should not detect player behind outside hearing range.\n";
			return false;
		}

		// 3-3. 시야각 외부 (후방)이지만 청각 범위 내 (거리 2.0m)
		playerTr.SetLocalPosition(vec3(0.0f, 0.0f, -2.0f));
		TransformSystem::UpdateRootWorld(playerTr, playerWt);
		perception.ClearTarget();

		NavigationSystem::ProcessScene(*scene, 0.1f);
		if (!perception.HasTarget() || perception.detectedTarget != playerEntity || perception.hasLineOfSight)
		{
			std::cerr << "AI should hear player behind within hearing range without LOS.\n";
			return false;
		}

		// 3-4. 전방이지만 시야 범위 초과 (거리 20.0m)
		playerTr.SetLocalPosition(vec3(0.0f, 0.0f, 20.0f));
		TransformSystem::UpdateRootWorld(playerTr, playerWt);
		perception.ClearTarget();

		NavigationSystem::ProcessScene(*scene, 0.1f);
		if (perception.HasTarget())
		{
			std::cerr << "AI should not detect player beyond sight range.\n";
			return false;
		}

		// 3-5. 시야각 및 시야 범위 내이지만 벽에 의해 LOS 차폐 (거리 6.0m, 청각 범위 3.0m 초과)
		playerTr.SetLocalPosition(vec3(0.0f, 0.0f, 6.0f));
		TransformSystem::UpdateRootWorld(playerTr, playerWt);

		// AI(0,0,0)와 Player(0,0,6) 사이 z = 3.0에 벽 장애물 배치
		const auto wallEntity = scene->CreateEntity().GetEntityHandle();
		auto& wallTr = world.get_or_emplace<TransformComponent>(wallEntity);
		auto& wallWt = world.get_or_emplace<WorldTransformComponent>(wallEntity);
		wallTr.SetLocalPosition(vec3(0.0f, 0.0f, 3.0f));
		TransformSystem::UpdateRootWorld(wallTr, wallWt);

		auto& wallCol = world.emplace<ColliderComponent>(wallEntity);
		wallCol.SetShape(BoxShape{ vec3(6.0f, 6.0f, 1.0f) });

		perception.ClearTarget();
		NavigationSystem::ProcessScene(*scene, 0.1f);

		if (perception.hasLineOfSight || perception.HasTarget())
		{
			std::cerr << "AI should not see player occluded by wall collider.\n";
			return false;
		}

		// 3-6. 벽 차폐 비활성화 후 정상 재감지 확인
		wallCol.SetSettings(ColliderSettings{ .Enabled = false });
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
		tr.SetLocalPosition(vec3(0.0f, 0.0f, 0.0f));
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
		tr.SetLocalPosition(startPos);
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
	Entity& floorEnt = scene->CreateEntity();
	auto& floorCol = floorEnt.AddComponent<ColliderComponent>();
	floorCol.SetShape(BoxShape{ vec3(20.0f, 1.0f, 20.0f) });
	floorEnt.AddComponent<TransformComponent>().position = vec3(0.0f, -0.5f, 0.0f);

	Entity& dynamicEnt = scene->CreateEntity();
	auto& dynCol = dynamicEnt.AddComponent<ColliderComponent>();
	dynCol.SetShape(BoxShape{ vec3(2.0f, 2.0f, 2.0f) });
	auto& dynRb = dynamicEnt.AddComponent<RigidBodyComponent>();
	dynRb.BodyType = ERigidBodyType::Dynamic;
	dynamicEnt.AddComponent<TransformComponent>().position = vec3(0.0f, 1.0f, 0.0f);

	Entity& staticSphere = scene->CreateEntity();
	auto& sphereCol = staticSphere.AddComponent<ColliderComponent>();
	sphereCol.SetShape(SphereShape{ 1.5f });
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
	std::cout << "[NavigationAICheck] All tests PASSED successfully!\n";
	return 0;
}
