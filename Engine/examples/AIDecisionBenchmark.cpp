// B3: 같은 순찰·추적 행동을 상태 머신과 Behavior Tree로 만든 에이전트 N개의 판단 비용을 잰다.
// CTest에 넣지 않는다(시간 측정은 실행 환경에 따라 흔들린다). Release 빌드에서 직접 실행한다.
// 사용법: AIDecisionBenchmark [측정 프레임 수, 기본 600]
#include "AIBehaviorTreeAsset.h"
#include "AIControllerComponent.h"
#include "AIDecisionSystem.h"
#include "AIPerceptionComponent.h"
#include "AIStateMachineAsset.h"
#include "NavAgentComponent.h"
#include "NavGrid.h"
#include "NavigationSystem.h"
#include "Scene.h"
#include "TagComponent.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{
	using namespace Engine;

	struct ReleaseObject
	{
		void operator()(Base* object) const
		{
			if (object) object->Release();
		}
	};

	constexpr f32 FrameDelta = 1.0f / 60.0f;
	constexpr int WarmupFrames = 60;
	constexpr int GridSize = 64;

	AIConditionDesc HasTargetCondition(bool expected)
	{
		AIConditionDesc condition;
		condition.type = "HasEntity";
		condition.key = AIBlackboardKeys::TargetEntity;
		condition.expected = expected;
		return condition;
	}

	AITaskDesc PatrolTask()
	{
		AITaskDesc task;
		task.type = "Patrol";
		for (const vec3& point : { vec3(8.0f, 0.0f, 8.0f), vec3(56.0f, 0.0f, 8.0f), vec3(56.0f, 0.0f, 56.0f), vec3(8.0f, 0.0f, 56.0f) })
			task.waypoints.emplace_back().position = point;
		return task;
	}

	AITaskDesc ChaseTask()
	{
		AITaskDesc task;
		task.type = "MoveTo";
		task.key = AIBlackboardKeys::TargetEntity;
		return task;
	}

	// 두 방식이 같은 행동: 대상이 있으면 Chase, 없으면 Patrol.
	AIStateMachineAsset MakeMachine()
	{
		AIStateMachineAsset asset;
		asset.initialState = "Patrol";
		AIStateDesc patrol;
		patrol.name = "Patrol";
		patrol.task = PatrolTask();
		AIStateDesc chase;
		chase.name = "Chase";
		chase.task = ChaseTask();
		asset.states = { patrol, chase };

		AITransitionDesc toChase;
		toChase.from = AIStateMachineAsset::AnyStateName;
		toChase.to = "Chase";
		toChase.conditions.push_back(HasTargetCondition(true));
		AITransitionDesc toPatrol;
		toPatrol.from = "Chase";
		toPatrol.to = "Patrol";
		toPatrol.conditions.push_back(HasTargetCondition(false));
		asset.transitions = { toChase, toPatrol };
		return asset;
	}

	AIBehaviorTreeAsset MakeTree()
	{
		AIBehaviorTreeAsset asset;
		AIBTNodeDesc root;
		root.name = "Root";
		root.type = EAIBTNodeType::Selector;
		AIBTNodeDesc hasTarget;
		hasTarget.name = "HasTarget";
		hasTarget.type = EAIBTNodeType::Decorator;
		hasTarget.parent = "Root";
		hasTarget.condition = HasTargetCondition(true);
		AIBTNodeDesc chase;
		chase.name = "Chase";
		chase.type = EAIBTNodeType::Task;
		chase.parent = "HasTarget";
		chase.task = ChaseTask();
		AIBTNodeDesc patrol;
		patrol.name = "Patrol";
		patrol.type = EAIBTNodeType::Task;
		patrol.parent = "Root";
		patrol.task = PatrolTask();
		asset.nodes = { root, hasTarget, chase, patrol };
		return asset;
	}

	double Percentile(std::vector<double> values, double ratio)
	{
		std::sort(values.begin(), values.end());
		const size_t index = static_cast<size_t>(ratio * static_cast<double>(values.size() - 1) + 0.5);
		return values[(std::min)(index, values.size() - 1)];
	}

	struct BenchResult
	{
		double decisionP50 = 0.0;
		double decisionP95 = 0.0;
		double decisionMax = 0.0;
		double navigationP50 = 0.0;
		double chasingRatio = 0.0;
	};

	struct BenchScene
	{
		std::unique_ptr<Scene, ReleaseObject> scene{ Scene::Create() };
		~BenchScene()
		{
			if (scene) NavigationSystem::RemoveSceneNavGrid(scene.get());
		}

		entt::entity Create(const vec3& position)
		{
			auto& world = scene->GetRegistry();
			const entt::entity entity = scene->CreateEntity().GetEntityHandle();
			auto& transform = world.get_or_emplace<TransformComponent>(entity);
			auto& worldTransform = world.get_or_emplace<WorldTransformComponent>(entity);
			(void)transform.SetLocalPosition(position);
			TransformSystem::UpdateRootWorld(transform, worldTransform);
			return entity;
		}
	};

	bool Run(bool useTree, int agentCount, int frames, BenchResult& result)
	{
		BenchScene bench;
		if (!bench.scene)
		{
			std::cerr << "Failed to create scene.\n";
			return false;
		}
		NavigationSystem::SetSceneNavGrid(bench.scene.get(), std::make_shared<NavGrid>(GridSize, GridSize, 1.0f, vec3(0.0f)));
		auto& world = bench.scene->GetRegistry();
		const AIStateMachineAsset machineAsset = MakeMachine();
		const AIBehaviorTreeAsset treeAsset = MakeTree();

		// 같은 씨앗을 써서 FSM·BT가 같은 배치에서 시작한다.
		uint32 seed = 12345u;
		const auto random01 = [&] { seed = seed * 1664525u + 1013904223u; return static_cast<f32>(seed >> 8) / static_cast<f32>(1u << 24); };
		for (int i = 0; i < agentCount; ++i)
		{
			const entt::entity entity = bench.Create(vec3(2.0f + random01() * 60.0f, 0.0f, 2.0f + random01() * 60.0f));
			auto& agent = world.emplace<NavAgentComponent>(entity);
			agent.moveSpeed = 3.0f;
			agent.stoppingDistance = 0.25f;
			auto& perception = world.emplace<AIPerceptionComponent>(entity);
			perception.sightRange = 8.0f;
			perception.sightHalfAngleDegrees = 180.0f;
			perception.hearingRange = 0.0f;
			perception.targetTag = "Player";
			perception.requireLineOfSight = false;
			perception.targetMemoryDuration = 1.0f;
			auto& controller = world.emplace<AIControllerComponent>(entity);

			std::string error;
			const bool assigned = useTree
				? AIDecisionSystem::AssignBehaviorTree(world, entity, treeAsset.Instantiate(controller.runtime.blackboard, error))
				: AIDecisionSystem::AssignStateMachine(world, entity, machineAsset.Instantiate(controller.runtime.blackboard, error));
			if (!assigned)
			{
				std::cerr << "Assign failed: " << error << "\n";
				return false;
			}
		}

		// 대상은 맵 중앙을 원으로 돌며 에이전트 일부의 시야에 들어갔다 나간다(발견·상실 전환을 계속 만든다).
		const entt::entity player = bench.Create(vec3(32.0f, 0.0f, 32.0f));
		world.emplace<TagComponent>(player).tags.insert(L"Player");

		std::vector<double> decision;
		std::vector<double> navigation;
		decision.reserve(static_cast<size_t>(frames));
		navigation.reserve(static_cast<size_t>(frames));
		double chasingSum = 0.0;
		using Clock = std::chrono::steady_clock;
		for (int frame = 0; frame < WarmupFrames + frames; ++frame)
		{
			const f32 angle = static_cast<f32>(frame) * FrameDelta * 0.5f;
			auto& transform = world.get<TransformComponent>(player);
			(void)transform.SetLocalPosition(vec3(32.0f + 22.0f * std::cos(angle), 0.0f, 32.0f + 22.0f * std::sin(angle)));
			TransformSystem::UpdateRootWorld(transform, world.get<WorldTransformComponent>(player));

			const auto navigationStart = Clock::now();
			NavigationSystem::ProcessScene(*bench.scene, FrameDelta);
			const auto decisionStart = Clock::now();
			AIDecisionSystem::ProcessScene(*bench.scene, FrameDelta);
			const auto decisionEnd = Clock::now();
			if (frame < WarmupFrames) continue;

			navigation.push_back(std::chrono::duration<double, std::milli>(decisionStart - navigationStart).count());
			decision.push_back(std::chrono::duration<double, std::milli>(decisionEnd - decisionStart).count());
			size_t chasing = 0;
			for (auto [entity, perception] : world.view<const AIPerceptionComponent>().each())
				chasing += perception.HasTarget() ? 1 : 0;
			chasingSum += static_cast<double>(chasing) / static_cast<double>(agentCount);
		}

		result.decisionP50 = Percentile(decision, 0.5);
		result.decisionP95 = Percentile(decision, 0.95);
		result.decisionMax = Percentile(decision, 1.0);
		result.navigationP50 = Percentile(navigation, 0.5);
		result.chasingRatio = chasingSum / static_cast<double>(frames);
		return true;
	}
}

int main(int argc, char** argv)
{
	const int frames = argc > 1 ? (std::max)(1, std::atoi(argv[1])) : 600;
#ifdef NDEBUG
	const char* config = "Release";
#else
	const char* config = "Debug (timings are not representative)";
#endif
	std::printf("[AIDecisionBenchmark] %s, %d measured frames after %d warmup, dt %.4f s\n", config, frames, WarmupFrames, FrameDelta);
	std::printf("%-4s %6s %12s %12s %12s %14s %12s %8s\n", "Kind", "Agents", "Decide p50", "Decide p95", "Decide max", "p50/agent", "Nav p50", "Chasing");
	std::printf("%-4s %6s %12s %12s %12s %14s %12s %8s\n", "", "", "(ms)", "(ms)", "(ms)", "(us)", "(ms)", "(%)");

	for (const int agents : { 1, 100, 1000 })
	{
		for (const bool useTree : { false, true })
		{
			BenchResult result;
			if (!Run(useTree, agents, frames, result))
			{
				std::cerr << "[AIDecisionBenchmark] FAILED\n";
				return 1;
			}
			std::printf("%-4s %6d %12.4f %12.4f %12.4f %14.3f %12.4f %8.1f\n", useTree ? "BT" : "FSM", agents, result.decisionP50, result.decisionP95,
				result.decisionMax, result.decisionP50 * 1000.0 / agents, result.navigationP50, result.chasingRatio * 100.0);
		}
	}
	return 0;
}
