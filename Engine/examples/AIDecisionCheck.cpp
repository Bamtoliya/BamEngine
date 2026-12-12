#include "AIBehaviorTree.h"
#include "AIBehaviorTreeAsset.h"
#include "AIBlackboard.h"
#include "AIBuiltinConditions.h"
#include "AIBuiltinTasks.h"
#include "AIControllerComponent.h"
#include "AIDecisionSystem.h"
#include "AIPerceptionComponent.h"
#include "AIStateMachine.h"
#include "AIStateMachineAsset.h"
#include "FlagComponent.h"
#include "GraphAITask.h"
#include "GraphBindingComponent.h"
#include "GraphGameplayLibrary.h"
#include "GraphSystem.h"
#include "ReflectionRegistry.h"
#include "Unicode.h"
#include "TagComponent.h"
#include "NavAgentComponent.h"
#include "NavGrid.h"
#include "NavigationSystem.h"
#include "Scene.h"
#include "TransformComponent.h"
#include "TransformSystem.h"
#include "WorldTransformComponent.h"

#include <filesystem>
#include <utility>
#include <algorithm>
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
			if (object)
			{
				object->Release();
			}
		}
	};

	bool Expect(bool condition, const char* message)
	{
		if (!condition)
		{
			std::cerr << message << "\n";
		}
		return condition;
	}

	bool TestBlackboard()
	{
		entt::registry world;
		AIBlackboard blackboard;

		if (!Expect(blackboard.AddKey("Alert", false), "AddKey(Bool) failed.") ||
			!Expect(blackboard.AddKey("Goal", vec3(1.0f, 0.0f, 2.0f)), "AddKey(Vec3) failed.") ||
			!Expect(blackboard.AddKey("Target", static_cast<entt::entity>(entt::null)), "AddKey(Entity) failed.") ||
			!Expect(!blackboard.AddKey("Alert", true), "Duplicate key must be rejected."))
		{
			return false;
		}

		if (!Expect(!blackboard.Set("Alert", 3), "Type mismatch write must be rejected.") ||
			!Expect(*blackboard.Get<bool>("Alert") == false, "Rejected write must keep previous value.") ||
			!Expect(blackboard.Get<int32>("Alert") == nullptr, "Type mismatch read must return null.") ||
			!Expect(blackboard.Get<bool>("Missing") == nullptr, "Missing key read must return null.") ||
			!Expect(!blackboard.Set("Missing", true), "Missing key write must be rejected.") ||
			!Expect(blackboard.GetKeyType("Goal") == EAIBlackboardType::Vec3, "GetKeyType returned wrong type.") ||
			!Expect(!blackboard.GetKeyType("Missing").has_value(), "GetKeyType must be empty for missing key."))
		{
			return false;
		}

		const entt::entity target = world.create();
		if (!Expect(blackboard.Set("Target", target), "Entity write failed.") ||
			!Expect(blackboard.GetValidEntity(world, "Target") == target, "Valid entity must be returned."))
		{
			return false;
		}

		world.destroy(target);
		return Expect(blackboard.GetValidEntity(world, "Target") == entt::null, "Destroyed entity must read as null.");
	}

	bool TestWaitTask()
	{
		entt::registry world;
		AIBlackboard blackboard;
		AITaskContext context{ world, world.create(), blackboard, 0.25f };

		AIWaitTask wait(0.5f);
		wait.Enter(context);
		if (!Expect(wait.Tick(context) == EAITaskStatus::Running, "Wait must run before duration.") ||
			!Expect(wait.Tick(context) == EAITaskStatus::Success, "Wait must succeed at duration."))
		{
			return false;
		}

		// 다시 Enter하면 경과 시간이 초기화되어야 한다.
		wait.Enter(context);
		return Expect(wait.Tick(context) == EAITaskStatus::Running, "Wait must restart after Enter.");
	}

	struct MoveFixture
	{
		std::unique_ptr<Scene, ReleaseObject> scene{ Scene::Create() };
		entt::entity agentEntity = entt::null;

		bool Initialize()
		{
			if (!scene)
			{
				std::cerr << "Failed to create scene.\n";
				return false;
			}
			NavigationSystem::SetSceneNavGrid(scene.get(), std::make_shared<NavGrid>(10, 10, 1.0f, vec3(0.0f)));
			agentEntity = CreatePositioned(vec3(1.0f, 0.0f, 1.0f));
			auto& agent = scene->GetRegistry().emplace<NavAgentComponent>(agentEntity);
			agent.moveSpeed = 5.0f;
			agent.stoppingDistance = 0.25f;
			return true;
		}

		~MoveFixture()
		{
			if (scene)
			{
				NavigationSystem::RemoveSceneNavGrid(scene.get());
			}
		}

		entt::entity CreatePositioned(const vec3& position)
		{
			auto& world = scene->GetRegistry();
			const entt::entity entity = scene->CreateEntity().GetEntityHandle();
			auto& transform = world.get_or_emplace<TransformComponent>(entity);
			auto& worldTransform = world.get_or_emplace<WorldTransformComponent>(entity);
			transform.SetLocalPosition(position);
			TransformSystem::UpdateRootWorld(transform, worldTransform);
			return entity;
		}

		NavAgentComponent& Agent() { return scene->GetRegistry().get<NavAgentComponent>(agentEntity); }
	};

	bool TestMoveToReachesVec3()
	{
		MoveFixture fixture;
		if (!fixture.Initialize())
		{
			return false;
		}

		AIBlackboard blackboard;
		blackboard.AddKey("Goal", vec3(7.0f, 0.0f, 1.0f));
		AITaskContext context{ fixture.scene->GetRegistry(), fixture.agentEntity, blackboard, 0.05f };

		AIMoveToTask moveTo("Goal");
		moveTo.Enter(context);
		EAITaskStatus status = EAITaskStatus::Running;
		for (int step = 0; step < 60 && status == EAITaskStatus::Running; ++step)
		{
			NavigationSystem::ProcessScene(*fixture.scene, context.deltaTime);
			status = moveTo.Tick(context);
		}
		moveTo.Exit(context);

		return Expect(status == EAITaskStatus::Success, "MoveTo must succeed when the agent arrives.") &&
			Expect(fixture.Agent().reachedDestination, "Exit after arrival must keep reachedDestination.");
	}

	bool TestMoveToAbortStopsAgent()
	{
		MoveFixture fixture;
		if (!fixture.Initialize())
		{
			return false;
		}

		AIBlackboard blackboard;
		blackboard.AddKey("Goal", vec3(8.0f, 0.0f, 8.0f));
		AITaskContext context{ fixture.scene->GetRegistry(), fixture.agentEntity, blackboard, 0.05f };

		AIMoveToTask moveTo("Goal");
		moveTo.Enter(context);
		NavigationSystem::ProcessScene(*fixture.scene, context.deltaTime);
		if (!Expect(moveTo.Tick(context) == EAITaskStatus::Running, "MoveTo must be running mid-path."))
		{
			return false;
		}

		moveTo.Abort(context);
		const auto& agent = fixture.Agent();
		return Expect(!agent.hasDestination && !agent.HasActivePath(), "Abort must stop the NavAgent.") &&
			Expect(glm::length(agent.velocity) <= 1e-6f, "Abort must clear agent velocity.");
	}

	bool TestMoveToFailures()
	{
		MoveFixture fixture;
		if (!fixture.Initialize())
		{
			return false;
		}

		auto& world = fixture.scene->GetRegistry();
		AIBlackboard blackboard;
		blackboard.AddKey("Flag", true);
		blackboard.AddKey("Target", static_cast<entt::entity>(entt::null));
		AITaskContext context{ world, fixture.agentEntity, blackboard, 0.05f };

		// 1) 키 누락 / 잘못된 키 타입: 에이전트에 명령을 내리지 않고 실패
		AIMoveToTask missingKey("Missing");
		missingKey.Enter(context);
		AIMoveToTask wrongType("Flag");
		wrongType.Enter(context);
		if (!Expect(missingKey.Tick(context) == EAITaskStatus::Failure, "MoveTo with missing key must fail.") ||
			!Expect(wrongType.Tick(context) == EAITaskStatus::Failure, "MoveTo with non-position key must fail.") ||
			!Expect(!fixture.Agent().hasDestination, "Failed MoveTo must not command the agent."))
		{
			return false;
		}

		// 2) 추적 대상 삭제: 다음 Tick에 실패하고 Exit가 에이전트를 정지
		const entt::entity target = fixture.CreatePositioned(vec3(8.0f, 0.0f, 8.0f));
		blackboard.Set("Target", target);
		AIMoveToTask chase("Target");
		chase.Enter(context);
		NavigationSystem::ProcessScene(*fixture.scene, context.deltaTime);
		if (!Expect(chase.Tick(context) == EAITaskStatus::Running, "MoveTo to entity must be running."))
		{
			return false;
		}

		fixture.scene->GetRegistry().destroy(target);
		if (!Expect(chase.Tick(context) == EAITaskStatus::Failure, "MoveTo must fail after target deletion."))
		{
			return false;
		}
		chase.Exit(context);
		if (!Expect(!fixture.Agent().hasDestination, "Exit after failure must stop the agent."))
		{
			return false;
		}

		// 3) 외부 정지: 다른 코드가 Stop()하면 실패
		blackboard.Set("Target", fixture.CreatePositioned(vec3(8.0f, 0.0f, 1.0f)));
		chase.Enter(context);
		fixture.Agent().Stop();
		return Expect(chase.Tick(context) == EAITaskStatus::Failure, "MoveTo must fail after external Stop().");
	}

	// ── A2: 상태 머신 ──

	struct TaskLog
	{
		int enter = 0;
		int tick = 0;
		int exit = 0;
		int abort = 0;
	};

	// ticksToFinish번째 Tick에 result를 반환한다. 0 이하이면 끝나지 않는다.
	class ScriptedTask final : public AITask
	{
	public:
		ScriptedTask(TaskLog& log, EAITaskStatus result, int ticksToFinish) : m_Log(log), m_Result(result), m_TicksToFinish(ticksToFinish) {}

		void Enter(AITaskContext&) override { ++m_Log.enter; m_Ticks = 0; }
		EAITaskStatus Tick(AITaskContext&) override
		{
			++m_Log.tick;
			++m_Ticks;
			return (m_TicksToFinish > 0 && m_Ticks >= m_TicksToFinish) ? m_Result : EAITaskStatus::Running;
		}
		void Exit(AITaskContext&) override { ++m_Log.exit; }
		void Abort(AITaskContext&) override { ++m_Log.abort; }

	private:
		TaskLog& m_Log;
		EAITaskStatus m_Result;
		int m_TicksToFinish;
		int m_Ticks = 0;
	};

	AIStateTransition MakeTransition(AIStateIndex from, AIStateIndex to, int32 priority, EAITransitionResult result = EAITransitionResult::Any)
	{
		AIStateTransition transition;
		transition.from = from;
		transition.to = to;
		transition.priority = priority;
		transition.requiredResult = result;
		return transition;
	}

	AIStateTransition MakeKeyTransition(AIStateIndex from, AIStateIndex to, int32 priority, const char* boolKey)
	{
		AIStateTransition transition = MakeTransition(from, to, priority);
		transition.conditions.push_back(std::make_unique<AIBoolKeyCondition>(boolKey));
		return transition;
	}

	bool TestStateMachinePriority()
	{
		entt::registry world;
		AIBlackboard blackboard;
		blackboard.AddKey("Go", false);
		AITaskContext context{ world, world.create(), blackboard, 0.1f };

		AIStateMachine machine;
		const AIStateIndex a = machine.AddState("A", nullptr);
		const AIStateIndex b = machine.AddState("B", nullptr);
		const AIStateIndex c = machine.AddState("C", nullptr);
		machine.AddTransition(MakeKeyTransition(a, b, 0, "Go"));
		machine.AddTransition(MakeKeyTransition(a, c, 5, "Go"));
		machine.AddTransition(MakeKeyTransition(a, b, 5, "Go"));
		machine.AddTransition(MakeKeyTransition(c, a, 0, "Go"));

		if (!Expect(!machine.AddTransition(MakeTransition(a, 7, 0)), "Transition to invalid state must be rejected.") ||
			!Expect(!machine.AddTransition(MakeTransition(42, a, 0)), "Transition from invalid state must be rejected."))
		{
			return false;
		}

		machine.Start(context);
		machine.Tick(context);
		if (!Expect(machine.GetCurrentState() == a, "No transition must fire while conditions are false."))
		{
			return false;
		}

		blackboard.Set("Go", true);
		machine.Tick(context);
		// 우선순위 5인 전환 두 개 중 먼저 추가한 A→C가 선택되고, 같은 Tick에 C→A로 연쇄되지 않아야 한다.
		if (!Expect(machine.GetCurrentState() == c, "Highest priority, earliest transition must win.") ||
			!Expect(machine.GetStateName(c) == "C", "State name lookup failed."))
		{
			return false;
		}

		machine.Tick(context);
		return Expect(machine.GetCurrentState() == a, "Only one transition may fire per tick.");
	}

	bool TestStateMachineTaskLifecycle()
	{
		entt::registry world;
		AIBlackboard blackboard;
		blackboard.AddKey("Interrupt", false);
		AITaskContext context{ world, world.create(), blackboard, 0.1f };

		TaskLog workLog;
		TaskLog finishLog;
		AIStateMachine machine;
		const AIStateIndex work = machine.AddState("Work", std::make_unique<ScriptedTask>(workLog, EAITaskStatus::Success, 0));
		const AIStateIndex finish = machine.AddState("Finish", std::make_unique<ScriptedTask>(finishLog, EAITaskStatus::Success, 2));
		const AIStateIndex onFailure = machine.AddState("OnFailure", nullptr);
		const AIStateIndex onSuccess = machine.AddState("OnSuccess", nullptr);
		machine.AddTransition(MakeKeyTransition(work, finish, 0, "Interrupt"));
		machine.AddTransition(MakeTransition(finish, onFailure, 10, EAITransitionResult::Failure));
		machine.AddTransition(MakeTransition(finish, onSuccess, 0, EAITransitionResult::Success));

		machine.Start(context);
		machine.Tick(context);
		machine.Tick(context);
		blackboard.Set("Interrupt", true);
		machine.Tick(context);
		if (!Expect(machine.GetCurrentState() == finish, "Interrupt transition did not fire.") ||
			!Expect(workLog.enter == 1 && workLog.tick == 2, "Work task enter/tick count mismatch.") ||
			!Expect(workLog.abort == 1 && workLog.exit == 0, "Running task must be aborted, not exited, on transition.") ||
			!Expect(finishLog.enter == 1 && finishLog.tick == 0, "New state must enter without ticking in the same tick."))
		{
			return false;
		}

		machine.Tick(context);
		machine.Tick(context);
		// 두 번째 Tick에 Success로 끝나 Exit되고, 결과 전환은 다음 Tick에 적용된다.
		if (!Expect(machine.GetCurrentState() == finish && machine.GetCurrentStatus() == EAITaskStatus::Success, "Finished task must stay until a transition fires.") ||
			!Expect(finishLog.exit == 1 && finishLog.abort == 0, "Finished task must be exited exactly once."))
		{
			return false;
		}

		machine.Tick(context);
		if (!Expect(machine.GetCurrentState() == onSuccess, "Success result transition must fire; Failure transition must not."))
		{
			return false;
		}

		machine.Stop(context);
		return Expect(machine.GetCurrentState() == AIInvalidState, "Stop must clear the current state.") &&
			Expect(finishLog.exit == 1 && finishLog.abort == 0, "Leaving a finished state must not call Abort.");
	}

	bool TestStateMachinePatrolChaseReturn()
	{
		MoveFixture fixture;
		if (!fixture.Initialize())
		{
			return false;
		}

		auto& world = fixture.scene->GetRegistry();
		const vec3 home(1.0f, 0.0f, 1.0f);
		AIBlackboard blackboard;
		blackboard.AddKey("Target", static_cast<entt::entity>(entt::null));
		blackboard.AddKey("Home", home);
		AITaskContext context{ world, fixture.agentEntity, blackboard, 0.05f };

		AIStateMachine machine;
		const AIStateIndex patrol = machine.AddState("Patrol", std::make_unique<AIPatrolTask>(std::vector<vec3>{ vec3(1.0f, 0.0f, 8.0f), home }));
		const AIStateIndex chase = machine.AddState("Chase", std::make_unique<AIMoveToTask>("Target"));
		const AIStateIndex back = machine.AddState("Return", std::make_unique<AIMoveToTask>("Home"));

		AIStateTransition toChase = MakeTransition(AIAnyState, chase, 10);
		toChase.conditions.push_back(std::make_unique<AIHasEntityCondition>("Target"));
		machine.AddTransition(std::move(toChase));
		AIStateTransition lostTarget = MakeTransition(chase, back, 10);
		lostTarget.conditions.push_back(std::make_unique<AIHasEntityCondition>("Target", false));
		machine.AddTransition(std::move(lostTarget));
		machine.AddTransition(MakeTransition(chase, back, 0, EAITransitionResult::Failure));
		machine.AddTransition(MakeTransition(back, patrol, 0, EAITransitionResult::Success));

		const auto step = [&](int count)
		{
			for (int i = 0; i < count; ++i)
			{
				NavigationSystem::ProcessScene(*fixture.scene, context.deltaTime);
				machine.Tick(context);
			}
		};

		machine.Start(context);
		step(5);
		if (!Expect(machine.GetCurrentState() == patrol && fixture.Agent().hasDestination, "Agent must be patrolling."))
		{
			return false;
		}

		const entt::entity target = fixture.CreatePositioned(vec3(8.0f, 0.0f, 8.0f));
		blackboard.Set("Target", target);
		step(1);
		if (!Expect(machine.GetCurrentState() == chase, "Detecting a target must switch to Chase.") ||
			!Expect(glm::distance(fixture.Agent().targetPosition, vec3(8.0f, 0.0f, 8.0f)) < 1e-4f, "Chase must retarget the agent to the target."))
		{
			return false;
		}

		step(5);
		world.destroy(target);
		step(1);
		if (!Expect(machine.GetCurrentState() == back, "Losing the target must switch to Return.") ||
			!Expect(glm::distance(fixture.Agent().targetPosition, home) < 1e-4f, "Return must send the agent home."))
		{
			return false;
		}

		for (int i = 0; i < 200 && machine.GetCurrentState() != patrol; ++i)
		{
			step(1);
		}
		if (!Expect(machine.GetCurrentState() == patrol, "Arriving home must resume Patrol."))
		{
			return false;
		}

		machine.Stop(context);
		return Expect(!fixture.Agent().hasDestination, "Stopping the machine must stop the agent.");
	}

	// ── A3: 컨트롤러 컴포넌트 · AIDecisionSystem · 인지 동기화 ──

	// Patrol ⇄ Chase(TargetEntity). 대상이 생기면 추적, 사라지면 순찰로 돌아간다.
	std::unique_ptr<AIStateMachine> MakePatrolChaseMachine()
	{
		auto machine = std::make_unique<AIStateMachine>();
		machine->AddState("Patrol", std::make_unique<AIPatrolTask>(std::vector<vec3>{ vec3(1.0f, 0.0f, 8.0f), vec3(1.0f, 0.0f, 1.0f) }));
		const AIStateIndex chase = machine->AddState("Chase", std::make_unique<AIMoveToTask>(AIBlackboardKeys::TargetEntity));

		AIStateTransition toChase = MakeTransition(AIAnyState, chase, 10);
		toChase.conditions.push_back(std::make_unique<AIHasEntityCondition>(AIBlackboardKeys::TargetEntity));
		machine->AddTransition(std::move(toChase));
		AIStateTransition toPatrol = MakeTransition(chase, 0, 10);
		toPatrol.conditions.push_back(std::make_unique<AIHasEntityCondition>(AIBlackboardKeys::TargetEntity, false));
		machine->AddTransition(std::move(toPatrol));
		return machine;
	}

	struct ControllerFixture : MoveFixture
	{
		entt::entity target = entt::null;

		bool InitializeController()
		{
			if (!Initialize())
			{
				return false;
			}
			auto& world = scene->GetRegistry();
			auto& perception = world.emplace<AIPerceptionComponent>(agentEntity);
			perception.sightRange = 20.0f;
			perception.sightHalfAngleDegrees = 180.0f;
			perception.hearingRange = 0.0f;
			perception.targetTag = "Player";
			perception.requireLineOfSight = false;
			perception.targetMemoryDuration = 0.2f;
			world.emplace<AIControllerComponent>(agentEntity);
			return Expect(AIDecisionSystem::AssignStateMachine(world, agentEntity, MakePatrolChaseMachine()), "AssignStateMachine failed.");
		}

		entt::entity SpawnPlayer(const vec3& position)
		{
			target = CreatePositioned(position);
			scene->GetRegistry().emplace<TagComponent>(target).tags.insert(L"Player");
			return target;
		}

		void Step(int count = 1)
		{
			for (int i = 0; i < count; ++i)
			{
				NavigationSystem::ProcessScene(*scene, 0.05f);
				AIDecisionSystem::ProcessScene(*scene, 0.05f);
			}
		}

		AIControllerComponent& Controller() { return scene->GetRegistry().get<AIControllerComponent>(agentEntity); }
		AIStateIndex State() { return Controller().runtime.machine->GetCurrentState(); }
	};

	constexpr AIStateIndex PatrolState = 0;
	constexpr AIStateIndex ChaseState = 1;

	bool TestControllerPerceptionChase()
	{
		ControllerFixture fixture;
		if (!fixture.InitializeController())
		{
			return false;
		}

		fixture.Step(2);
		auto& blackboard = fixture.Controller().runtime.blackboard;
		if (!Expect(fixture.State() == PatrolState, "Controller must start in Patrol.") ||
			!Expect(blackboard.GetKeyType(AIBlackboardKeys::HasLineOfSight) == EAIBlackboardType::Bool, "Reserved keys must be created."))
		{
			return false;
		}

		const entt::entity player = fixture.SpawnPlayer(vec3(8.0f, 0.0f, 8.0f));
		fixture.Step();
		if (!Expect(*blackboard.Get<entt::entity>(AIBlackboardKeys::TargetEntity) == player, "Perception target must be copied to the blackboard.") ||
			!Expect(fixture.State() == ChaseState, "Perceived target must switch to Chase in the same frame.") ||
			!Expect(glm::distance(fixture.Agent().targetPosition, vec3(8.0f, 0.0f, 8.0f)) < 1e-4f, "Chase must move toward the perceived target."))
		{
			return false;
		}

		// 감지가 끊겨도 targetMemoryDuration(0.2초) 동안은 대상을 기억한다.
		fixture.scene->GetRegistry().remove<TagComponent>(player);
		fixture.Step();
		if (!Expect(fixture.State() == ChaseState, "Target must be remembered within targetMemoryDuration."))
		{
			return false;
		}

		for (int i = 0; i < 20 && fixture.State() != PatrolState; ++i)
		{
			fixture.Step();
		}
		return Expect(fixture.State() == PatrolState, "Forgotten target must return the controller to Patrol.");
	}

	bool TestControllerLifecycle()
	{
		ControllerFixture fixture;
		if (!fixture.InitializeController())
		{
			return false;
		}
		auto& world = fixture.scene->GetRegistry();

		const entt::entity player = fixture.SpawnPlayer(vec3(8.0f, 0.0f, 8.0f));
		fixture.Step(2);
		if (!Expect(fixture.State() == ChaseState, "Controller must be chasing before lifecycle checks."))
		{
			return false;
		}

		// 1) 비활성화 → Stop, 재활성화 → 초기 상태부터
		fixture.Controller().enabled = false;
		fixture.Step();
		if (!Expect(fixture.State() == AIInvalidState, "Disabled controller must stop its state machine.") ||
			!Expect(!fixture.Agent().hasDestination, "Disabled controller must stop the agent."))
		{
			return false;
		}
		world.destroy(player);
		fixture.Controller().enabled = true;
		fixture.Step();
		if (!Expect(fixture.State() == PatrolState, "Re-enabled controller must restart from the initial state."))
		{
			return false;
		}

		// 2) Dead → Stop
		auto& flag = world.get_or_emplace<FlagComponent>(fixture.agentEntity);
		flag.effectiveFlags |= EEntityFlag::Dead;
		fixture.Step();
		if (!Expect(fixture.State() == AIInvalidState && !fixture.Agent().hasDestination, "Dead entity must stop its controller."))
		{
			return false;
		}
		flag.effectiveFlags &= ~EEntityFlag::Dead;

		// 3) 복사본은 실행 상태를 공유하지 않는다.
		fixture.Step();
		const AIControllerComponent copy = fixture.Controller();
		if (!Expect(!copy.runtime.machine && !copy.runtime.started, "Copied controller must start without runtime state.") ||
			!Expect(fixture.Controller().runtime.machine != nullptr, "Copying must not affect the source controller."))
		{
			return false;
		}

		// 속성값 덮어쓰기(복사 대입)는 실행 상태를 유지한다.
		AIControllerComponent edited = copy;
		edited.tickInterval = 0.0f;
		fixture.Controller() = edited;
		if (!Expect(fixture.Controller().runtime.machine != nullptr && fixture.State() == PatrolState, "Copy assignment must keep the running state machine."))
		{
			return false;
		}

		// 4) 컴포넌트 제거 → 실행 중 Task 정리
		if (!Expect(fixture.State() == PatrolState && fixture.Agent().hasDestination, "Controller must be patrolling before removal."))
		{
			return false;
		}
		world.remove<AIControllerComponent>(fixture.agentEntity);
		return Expect(!fixture.Agent().hasDestination, "Removing the controller must stop the agent.");
	}

	bool TestControllerTickIntervalAndAssign()
	{
		TaskLog log; // 레지스트리 파괴 시 Task 정리가 log에 쓸 수 있으므로 먼저 선언한다.
		entt::registry world;
		const entt::entity entity = world.create();
		auto& controller = world.emplace<AIControllerComponent>(entity);
		controller.tickInterval = 0.5f;

		auto machine = std::make_unique<AIStateMachine>();
		machine->AddState("Work", std::make_unique<ScriptedTask>(log, EAITaskStatus::Success, 0));
		if (!Expect(AIDecisionSystem::AssignStateMachine(world, entity, std::move(machine)), "AssignStateMachine failed."))
		{
			return false;
		}

		for (int i = 0; i < 4; ++i)
		{
			AIDecisionSystem::ProcessRegistry(world, 0.25f);
		}
		if (!Expect(log.enter == 1 && log.tick == 2, "tickInterval 0.5 with dt 0.25 must tick twice in four frames."))
		{
			return false;
		}

		// 예약 키가 다른 타입으로 이미 있으면 연결을 거부한다.
		const entt::entity other = world.create();
		world.emplace<AIControllerComponent>(other).runtime.blackboard.AddKey(AIBlackboardKeys::TargetEntity, true);
		return Expect(!AIDecisionSystem::AssignStateMachine(world, other, std::make_unique<AIStateMachine>()), "Reserved key type conflict must be rejected.");
	}

	// ── A4: 상태 머신 에셋 ──

	struct ReflectionScope
	{
		const ReflectionRegistry* registry = ReflectionRegistry::Create();
		~ReflectionScope() { ReflectionRegistry::Destroy(); }
	};

	AIConditionDesc MakeConditionDesc(const char* type, const char* key, bool expected = true)
	{
		AIConditionDesc desc;
		desc.type = type;
		desc.key = key;
		desc.expected = expected;
		return desc;
	}

	AITransitionDesc MakeTransitionDesc(const char* from, const char* to, int32 priority, EAITransitionResult result = EAITransitionResult::Any)
	{
		AITransitionDesc desc;
		desc.from = from;
		desc.to = to;
		desc.priority = priority;
		desc.requiredResult = result;
		return desc;
	}

	// Patrol → (대상 발견) Chase → (대상 상실·추적 실패) Return → (도착) Patrol
	AIStateMachineAsset MakePatrolChaseReturnAsset()
	{
		AIStateMachineAsset asset;
		asset.initialState = "Patrol";

		AIBlackboardKeyDesc home;
		home.name = "Home";
		home.type = EAIBlackboardType::Vec3;
		home.vec3Value = vec3(1.0f, 0.0f, 1.0f);
		asset.blackboardKeys.push_back(home);

		AIStateDesc patrol;
		patrol.name = "Patrol";
		patrol.task.type = "Patrol";
		patrol.editorPosition = vec2(120.0f, -40.0f);
		for (const vec3& point : { vec3(1.0f, 0.0f, 8.0f), vec3(1.0f, 0.0f, 1.0f) })
		{
			patrol.task.waypoints.emplace_back().position = point;
		}
		AIStateDesc chase;
		chase.name = "Chase";
		chase.task.type = "MoveTo";
		chase.task.key = AIBlackboardKeys::TargetEntity;
		AIStateDesc back;
		back.name = "Return";
		back.task.type = "MoveTo";
		back.task.key = "Home";
		asset.states = { patrol, chase, back };

		AITransitionDesc toChase = MakeTransitionDesc(AIStateMachineAsset::AnyStateName, "Chase", 10);
		toChase.conditions.push_back(MakeConditionDesc("HasEntity", AIBlackboardKeys::TargetEntity));
		AITransitionDesc lostTarget = MakeTransitionDesc("Chase", "Return", 10);
		lostTarget.conditions.push_back(MakeConditionDesc("HasEntity", AIBlackboardKeys::TargetEntity, false));
		asset.transitions = { toChase, lostTarget, MakeTransitionDesc("Chase", "Return", 0, EAITransitionResult::Failure),
			MakeTransitionDesc("Return", "Patrol", 0, EAITransitionResult::Success) };
		return asset;
	}

	std::filesystem::path PrepareTempFolder()
	{
		const auto folder = std::filesystem::temp_directory_path() / L"BamAIDecisionCheck";
		std::filesystem::create_directories(folder);
		return folder;
	}

	std::string ToUtf8(const std::filesystem::path& path) { return Unicode::WideToUtf8(path.wstring()); }

	bool ExpectInstantiateFails(const AIStateMachineAsset& asset, const char* message)
	{
		AIBlackboard blackboard;
		std::string error;
		const bool failed = asset.Instantiate(blackboard, error) == nullptr && !error.empty();
		if (!failed)
		{
			std::cerr << message << "\n";
		}
		return failed;
	}

	bool TestStateMachineAssetRoundTrip()
	{
		ReflectionScope reflection;
		if (!Expect(reflection.registry != nullptr, "Reflection initialization failed."))
		{
			return false;
		}

		const std::string path = ToUtf8(PrepareTempFolder() / L"순찰_PatrolChase.bamaifsm.json");
		const AIStateMachineAsset source = MakePatrolChaseReturnAsset();
		AIStateMachineAsset loaded;
		if (!Expect(source.SaveToFile(path), "Asset save failed.") ||
			!Expect(loaded.LoadFromFile(path), "Asset load failed."))
		{
			return false;
		}

		if (!Expect(loaded.initialState == "Patrol" && loaded.states.size() == 3 && loaded.transitions.size() == 4, "Asset structure mismatch after round trip.") ||
			!Expect(loaded.states[0].task.waypoints.size() == 2 && loaded.states[0].task.waypoints[0].position == vec3(1.0f, 0.0f, 8.0f), "Waypoints mismatch after round trip.") ||
			!Expect(loaded.transitions[0].from == "*" && loaded.transitions[0].conditions.size() == 1, "Any transition mismatch after round trip.") ||
			!Expect(loaded.transitions[3].requiredResult == EAITransitionResult::Success, "Transition result mismatch after round trip.") ||
			!Expect(loaded.blackboardKeys.size() == 1 && loaded.blackboardKeys[0].vec3Value == vec3(1.0f, 0.0f, 1.0f), "Blackboard key mismatch after round trip.") ||
			!Expect(loaded.states[0].editorPosition == vec2(120.0f, -40.0f) && loaded.states[1].editorPosition == vec2(0.0f), "State editor positions mismatch after round trip."))
		{
			return false;
		}

		// 읽기 실패는 기존 내용을 보존한다.
		if (!Expect(!loaded.LoadFromFile(ToUtf8(PrepareTempFolder() / L"Missing.bamaifsm.json")), "Missing file must fail to load.") ||
			!Expect(loaded.states.size() == 3, "Failed load must keep the previous asset content."))
		{
			return false;
		}

		AIBlackboard blackboard;
		std::string error;
		auto machine = loaded.Instantiate(blackboard, error);
		return Expect(machine != nullptr, "Valid asset must instantiate.") &&
			Expect(machine->GetStateName(machine->GetCurrentState()).empty() && machine->GetStateName(0) == "Patrol", "Instantiated state names mismatch.") &&
			Expect(blackboard.GetKeyType("Home") == EAIBlackboardType::Vec3, "Asset blackboard keys must be created.");
	}

	bool TestStateMachineAssetValidation()
	{
		const AIStateMachineAsset valid = MakePatrolChaseReturnAsset();

		AIStateMachineAsset unknownTask = valid;
		unknownTask.states[1].task.type = "Teleport";
		AIStateMachineAsset invalidParams = valid;
		invalidParams.states[0].task.waypoints.clear();
		AIStateMachineAsset unknownCondition = valid;
		unknownCondition.transitions[0].conditions[0].type = "IsHungry";
		AIStateMachineAsset unknownState = valid;
		unknownState.transitions[1].to = "Flee";
		AIStateMachineAsset duplicateState = valid;
		duplicateState.states[2].name = "Patrol";
		AIStateMachineAsset badInitial = valid;
		badInitial.initialState = "Sleep";
		AIStateMachineAsset futureSchema = valid;
		futureSchema.schemaVersion = AIStateMachineAsset::CurrentSchemaVersion + 1;
		AIStateMachineAsset duplicateKey = valid;
		duplicateKey.blackboardKeys.push_back(duplicateKey.blackboardKeys[0]);

		if (!ExpectInstantiateFails(unknownTask, "Unknown task type must be rejected.") ||
			!ExpectInstantiateFails(invalidParams, "Patrol without waypoints must be rejected.") ||
			!ExpectInstantiateFails(unknownCondition, "Unknown condition type must be rejected.") ||
			!ExpectInstantiateFails(unknownState, "Transition to unknown state must be rejected.") ||
			!ExpectInstantiateFails(duplicateState, "Duplicate state name must be rejected.") ||
			!ExpectInstantiateFails(badInitial, "Unknown initial state must be rejected.") ||
			!ExpectInstantiateFails(futureSchema, "Unsupported schema version must be rejected.") ||
			!ExpectInstantiateFails(duplicateKey, "Duplicate blackboard key must be rejected."))
		{
			return false;
		}

		// 게임 모듈 확장: 등록한 타입은 생성되고, 해제하면 다시 알 수 없는 타입이 된다.
		AIStateMachineAsset custom = valid;
		custom.states[1].task.type = "CheckIdle";
		const auto factory = [](const AITaskDesc&) -> std::unique_ptr<AITask> { return std::make_unique<AIWaitTask>(1.0f); };
		if (!Expect(AIDecisionTypeRegistry::RegisterTask("CheckIdle", factory), "Custom task registration failed.") ||
			!Expect(!AIDecisionTypeRegistry::RegisterTask("CheckIdle", factory), "Duplicate task registration must be rejected.") ||
			!Expect(!AIDecisionTypeRegistry::RegisterTask("MoveTo", factory), "Built-in task type must not be overwritten."))
		{
			return false;
		}
		AIBlackboard blackboard;
		std::string error;
		const bool created = custom.Instantiate(blackboard, error) != nullptr;
		const auto taskTypes = AIDecisionTypeRegistry::GetTaskTypes();
		const auto conditionTypes = AIDecisionTypeRegistry::GetConditionTypes();
		const bool listed = std::ranges::is_sorted(taskTypes) && std::find(taskTypes.begin(), taskTypes.end(), "CheckIdle") != taskTypes.end() &&
			std::find(conditionTypes.begin(), conditionTypes.end(), "DistanceToKey") != conditionTypes.end();
		AIDecisionTypeRegistry::UnregisterTask("CheckIdle");
		const auto remainingTypes = AIDecisionTypeRegistry::GetTaskTypes();
		return Expect(created, "Asset using a registered custom task must instantiate.") &&
			Expect(listed, "Registered types must be listed in name order.") &&
			Expect(std::find(remainingTypes.begin(), remainingTypes.end(), "CheckIdle") == remainingTypes.end(), "Unregistered type must leave the list.") &&
			ExpectInstantiateFails(custom, "Unregistered custom task must be rejected.");
	}

	bool TestControllerDecisionAsset()
	{
		ReflectionScope reflection;
		MoveFixture fixture;
		if (!Expect(reflection.registry != nullptr, "Reflection initialization failed.") || !fixture.Initialize())
		{
			return false;
		}

		const auto folder = PrepareTempFolder();
		const std::string validPath = ToUtf8(folder / L"Controller.bamaifsm.json");
		const std::string brokenPath = ToUtf8(folder / L"Broken.bamaifsm.json");
		AIStateMachineAsset broken = MakePatrolChaseReturnAsset();
		broken.states[0].task.type = "Teleport";
		if (!Expect(MakePatrolChaseReturnAsset().SaveToFile(validPath) && broken.SaveToFile(brokenPath), "Asset save failed."))
		{
			return false;
		}

		auto& world = fixture.scene->GetRegistry();
		world.emplace<AIControllerComponent>(fixture.agentEntity).decisionAssetPath = validPath;
		const auto controller = [&]() -> AIControllerComponent& { return world.get<AIControllerComponent>(fixture.agentEntity); };
		const auto step = [&]()
		{
			NavigationSystem::ProcessScene(*fixture.scene, 0.05f);
			AIDecisionSystem::ProcessScene(*fixture.scene, 0.05f);
		};

		step();
		const auto& runtime = controller().runtime;
		if (!Expect(runtime.machine && runtime.machine->GetStateName(runtime.machine->GetCurrentState()) == "Patrol", "Controller must run the asset's initial state.") ||
			!Expect(runtime.blackboard.GetKeyType("Home") == EAIBlackboardType::Vec3 && runtime.blackboard.HasKey(AIBlackboardKeys::TargetEntity), "Asset and reserved keys must both exist.") ||
			!Expect(fixture.Agent().hasDestination, "Patrol from the asset must move the agent."))
		{
			return false;
		}

		// 복제된 컴포넌트(PIE 씬 복제)는 경로만 가지고 다음 갱신에서 다시 로드한다.
		const AIControllerComponent copy = controller();
		if (!Expect(copy.decisionAssetPath == validPath && copy.runtime.loadedAssetPath.empty() && !copy.runtime.machine, "Copied controller must reload from its asset path."))
		{
			return false;
		}

		// 인스턴스를 만들 수 없는 에셋으로 바꾸면 실행을 멈추고 상태 머신 없이 남는다.
		controller().decisionAssetPath = brokenPath;
		step();
		if (!Expect(!controller().runtime.machine && controller().runtime.loadedAssetPath == brokenPath, "Broken asset must leave the controller without a state machine.") ||
			!Expect(!fixture.Agent().hasDestination, "Switching assets must stop the running task."))
		{
			return false;
		}

		controller().decisionAssetPath = validPath;
		step();
		return Expect(controller().runtime.machine && controller().runtime.machine->GetCurrentState() == 0, "Restoring a valid asset path must reload and restart.");
	}

	// ── B1: Behavior Tree ──

	// Enter·Abort·Exit 순서를 이름과 함께 기록한다. 끝나지 않는 Task다.
	class TraceTask final : public AITask
	{
	public:
		TraceTask(std::vector<std::string>& events, std::string name) : m_Events(events), m_Name(std::move(name)) {}

		void Enter(AITaskContext&) override { m_Events.push_back(m_Name + ".Enter"); }
		EAITaskStatus Tick(AITaskContext&) override { return EAITaskStatus::Running; }
		void Exit(AITaskContext&) override { m_Events.push_back(m_Name + ".Exit"); }
		void Abort(AITaskContext&) override { m_Events.push_back(m_Name + ".Abort"); }

	private:
		std::vector<std::string>& m_Events;
		std::string m_Name;
	};

	bool ExpectEvents(const std::vector<std::string>& events, const std::vector<std::string>& expected, const char* message)
	{
		if (events == expected)
		{
			return true;
		}
		std::cerr << message << " Got:";
		for (const std::string& event : events)
		{
			std::cerr << ' ' << event;
		}
		std::cerr << "\n";
		return false;
	}

	bool TestBehaviorTreeBuildRules()
	{
		entt::registry world;
		AIBlackboard blackboard;
		blackboard.AddKey("Alert", false);
		AITaskContext context{ world, world.create(), blackboard, 0.1f };
		TaskLog log;

		AIBehaviorTree empty;
		if (!Expect(empty.Tick(context) == EAITaskStatus::Failure, "Empty tree must fail."))
		{
			return false;
		}

		AIBehaviorTree tree;
		const AIBTNodeIndex guard = tree.AddDecorator(AIInvalidBTNode, "Guard", std::make_unique<AIBoolKeyCondition>("Alert"));
		const AIBTNodeIndex work = tree.AddTask(guard, "Work", std::make_unique<ScriptedTask>(log, EAITaskStatus::Success, 0));
		if (!Expect(guard == 0 && work == 1 && tree.GetNodeName(work) == "Work", "Valid nodes must be added in order.") ||
			!Expect(tree.AddSelector(AIInvalidBTNode, "SecondRoot") == AIInvalidBTNode, "Second root must be rejected.") ||
			!Expect(tree.AddSequence(guard, "SecondChild") == AIInvalidBTNode, "Decorator must accept only one child.") ||
			!Expect(tree.AddSequence(work, "UnderTask") == AIInvalidBTNode, "Task must not have children.") ||
			!Expect(tree.AddSequence(42, "Orphan") == AIInvalidBTNode, "Invalid parent must be rejected.") ||
			!Expect(tree.AddTask(guard, "Null", nullptr) == AIInvalidBTNode, "Null task must be rejected.") ||
			!Expect(tree.AddDecorator(guard, "Null", nullptr) == AIInvalidBTNode, "Null condition must be rejected."))
		{
			return false;
		}

		// 위쪽 Decorator가 실패해 다른 Task 없이 경로에서 빠진 Running Task는 Tick 끝에 Abort된다.
		if (!Expect(tree.Tick(context) == EAITaskStatus::Failure && log.enter == 0, "Closed decorator must not run its child."))
		{
			return false;
		}
		blackboard.Set("Alert", true);
		if (!Expect(tree.Tick(context) == EAITaskStatus::Running && tree.GetRunningTask() == work, "Open decorator must run its child."))
		{
			return false;
		}
		blackboard.Set("Alert", false);
		return Expect(tree.Tick(context) == EAITaskStatus::Failure, "Closing the decorator must fail the tree.") &&
			Expect(log.abort == 1 && log.exit == 0 && tree.GetRunningTask() == AIInvalidBTNode, "Task dropped from the path must be aborted once.");
	}

	bool TestBehaviorTreeSelectorAbort()
	{
		entt::registry world;
		AIBlackboard blackboard;
		blackboard.AddKey("Alert", false);
		AITaskContext context{ world, world.create(), blackboard, 0.1f };
		std::vector<std::string> events;

		AIBehaviorTree tree;
		const AIBTNodeIndex root = tree.AddSelector(AIInvalidBTNode, "Root");
		const AIBTNodeIndex alert = tree.AddDecorator(root, "IfAlert", std::make_unique<AIBoolKeyCondition>("Alert"));
		tree.AddTask(alert, "High", std::make_unique<TraceTask>(events, "High"));
		const AIBTNodeIndex low = tree.AddTask(root, "Low", std::make_unique<TraceTask>(events, "Low"));

		tree.Tick(context);
		tree.Tick(context);
		if (!ExpectEvents(events, { "Low.Enter" }, "Running task must not re-enter on later ticks.") ||
			!Expect(tree.GetRunningTask() == low, "Low must be the running task."))
		{
			return false;
		}

		// 높은 분기가 열리면 이전 Task를 먼저 Abort하고 새 Task를 Enter한다.
		blackboard.Set("Alert", true);
		tree.Tick(context);
		blackboard.Set("Alert", false);
		tree.Tick(context);
		if (!ExpectEvents(events, { "Low.Enter", "Low.Abort", "High.Enter", "High.Abort", "Low.Enter" }, "Selector must abort before switching branches."))
		{
			return false;
		}

		tree.Stop(context);
		return ExpectEvents(events, { "Low.Enter", "Low.Abort", "High.Enter", "High.Abort", "Low.Enter", "Low.Abort" }, "Stop must abort the running task.") &&
			Expect(tree.GetRunningTask() == AIInvalidBTNode, "Stop must clear the running task.");
	}

	bool TestBehaviorTreeSequenceProgress()
	{
		entt::registry world;
		AIBlackboard blackboard;
		blackboard.AddKey("Alert", false);
		blackboard.AddKey("Ready", true);
		AITaskContext context{ world, world.create(), blackboard, 0.1f };
		TaskLog highLog;
		TaskLog firstLog;
		TaskLog secondLog;

		// Root: [IfAlert → High] or [Work: First(1 Tick) → IfReady → Second(2 Tick)]
		AIBehaviorTree tree;
		const AIBTNodeIndex root = tree.AddSelector(AIInvalidBTNode, "Root");
		tree.AddTask(tree.AddDecorator(root, "IfAlert", std::make_unique<AIBoolKeyCondition>("Alert")), "High", std::make_unique<ScriptedTask>(highLog, EAITaskStatus::Success, 0));
		const AIBTNodeIndex work = tree.AddSequence(root, "Work");
		tree.AddTask(work, "First", std::make_unique<ScriptedTask>(firstLog, EAITaskStatus::Success, 1));
		tree.AddDecorator(work, "IfReady", std::make_unique<AIBoolKeyCondition>("Ready"));
		tree.AddTask(work, "Second", std::make_unique<ScriptedTask>(secondLog, EAITaskStatus::Success, 2));

		// 같은 Tick에 First 성공 → 조건 통과 → Second 시작. 다음 Tick은 Second부터 이어간다.
		if (!Expect(tree.Tick(context) == EAITaskStatus::Running, "Sequence must be running on the second task.") ||
			!Expect(tree.Tick(context) == EAITaskStatus::Success, "Sequence must finish when the last task succeeds.") ||
			!Expect(firstLog.enter == 1 && firstLog.exit == 1 && secondLog.enter == 1 && secondLog.exit == 1, "Sequence must resume from its progress, not restart."))
		{
			return false;
		}

		// 완료 후에는 처음부터 다시 실행한다.
		tree.Tick(context);
		if (!Expect(firstLog.enter == 2 && secondLog.enter == 2, "Completed sequence must restart from the first child."))
		{
			return false;
		}

		// 높은 분기가 끼어들면 진행 중이던 Sequence는 다음 방문에서 처음부터 시작한다.
		blackboard.Set("Alert", true);
		tree.Tick(context);
		blackboard.Set("Alert", false);
		tree.Tick(context);
		if (!Expect(secondLog.abort == 1 && highLog.enter == 1 && highLog.abort == 1, "Higher branch must abort the sequence task and be aborted in turn.") ||
			!Expect(firstLog.enter == 3, "Interrupted sequence must restart from the first child."))
		{
			return false;
		}

		// 중간 조건이 실패하면 Sequence와 트리가 실패하고 진행이 초기화된다.
		tree.Stop(context);
		blackboard.Set("Ready", false);
		if (!Expect(tree.Tick(context) == EAITaskStatus::Failure && firstLog.enter == 4, "Failing condition must fail the sequence."))
		{
			return false;
		}
		blackboard.Set("Ready", true);
		tree.Tick(context);
		return Expect(firstLog.enter == 5 && secondLog.enter == 4, "Failed sequence must restart from the first child.");
	}

	bool TestBehaviorTreePatrolChase()
	{
		MoveFixture fixture;
		if (!fixture.Initialize())
		{
			return false;
		}

		auto& world = fixture.scene->GetRegistry();
		AIBlackboard blackboard;
		blackboard.AddKey("Target", static_cast<entt::entity>(entt::null));
		AITaskContext context{ world, fixture.agentEntity, blackboard, 0.05f };

		// FSM 테스트의 Patrol·Chase와 같은 행동: 대상이 있으면 추적, 없으면 순찰.
		AIBehaviorTree tree;
		const AIBTNodeIndex root = tree.AddSelector(AIInvalidBTNode, "Root");
		const AIBTNodeIndex chase = tree.AddTask(tree.AddDecorator(root, "HasTarget", std::make_unique<AIHasEntityCondition>("Target")), "Chase", std::make_unique<AIMoveToTask>("Target"));
		const AIBTNodeIndex patrol = tree.AddTask(root, "Patrol", std::make_unique<AIPatrolTask>(std::vector<vec3>{ vec3(1.0f, 0.0f, 8.0f), vec3(1.0f, 0.0f, 1.0f) }));

		const auto step = [&](int count)
		{
			for (int i = 0; i < count; ++i)
			{
				NavigationSystem::ProcessScene(*fixture.scene, context.deltaTime);
				tree.Tick(context);
			}
		};

		step(5);
		if (!Expect(tree.GetRunningTask() == patrol && fixture.Agent().hasDestination, "Agent must be patrolling."))
		{
			return false;
		}

		const entt::entity target = fixture.CreatePositioned(vec3(8.0f, 0.0f, 8.0f));
		blackboard.Set("Target", target);
		step(1);
		if (!Expect(tree.GetRunningTask() == chase, "Detecting a target must switch to Chase.") ||
			!Expect(glm::distance(fixture.Agent().targetPosition, vec3(8.0f, 0.0f, 8.0f)) < 1e-4f, "Chase must retarget the agent to the target."))
		{
			return false;
		}

		step(5);
		world.destroy(target);
		step(1);
		if (!Expect(tree.GetRunningTask() == patrol && fixture.Agent().hasDestination, "Losing the target must resume Patrol.") ||
			!Expect(glm::distance(fixture.Agent().targetPosition, vec3(8.0f, 0.0f, 8.0f)) > 1e-4f, "Patrol must replace the chase destination."))
		{
			return false;
		}

		tree.Stop(context);
		return Expect(!fixture.Agent().hasDestination, "Stopping the tree must stop the agent.");
	}
}

namespace
{
	// ── B2: Behavior Tree 에셋 ──

	AIBTNodeDesc MakeBTNodeDesc(const char* name, EAIBTNodeType type, const char* parent)
	{
		AIBTNodeDesc desc;
		desc.name = name;
		desc.type = type;
		desc.parent = parent;
		return desc;
	}

	// Root(Selector) ─ HasTarget(Decorator) ─ Chase(MoveTo TargetEntity)
	//                └ Patrol(Patrol)
	AIBehaviorTreeAsset MakePatrolChaseTreeAsset()
	{
		AIBehaviorTreeAsset asset;
		AIBTNodeDesc root = MakeBTNodeDesc("Root", EAIBTNodeType::Selector, "");
		AIBTNodeDesc hasTarget = MakeBTNodeDesc("HasTarget", EAIBTNodeType::Decorator, "Root");
		hasTarget.condition = MakeConditionDesc("HasEntity", AIBlackboardKeys::TargetEntity);
		hasTarget.editorPosition = vec2(-80.0f, 120.0f);
		AIBTNodeDesc chase = MakeBTNodeDesc("Chase", EAIBTNodeType::Task, "HasTarget");
		chase.task.type = "MoveTo";
		chase.task.key = AIBlackboardKeys::TargetEntity;
		AIBTNodeDesc patrol = MakeBTNodeDesc("Patrol", EAIBTNodeType::Task, "Root");
		patrol.task.type = "Patrol";
		for (const vec3& point : { vec3(1.0f, 0.0f, 8.0f), vec3(1.0f, 0.0f, 1.0f) })
		{
			patrol.task.waypoints.emplace_back().position = point;
		}
		asset.nodes = { root, hasTarget, chase, patrol };
		return asset;
	}

	bool ExpectTreeInstantiateFails(const AIBehaviorTreeAsset& asset, const char* message)
	{
		AIBlackboard blackboard;
		std::string error;
		const bool failed = asset.Instantiate(blackboard, error) == nullptr && !error.empty();
		if (!failed)
		{
			std::cerr << message << "\n";
		}
		return failed;
	}

	bool TestBehaviorTreeAssetRoundTrip()
	{
		ReflectionScope reflection;
		if (!Expect(reflection.registry != nullptr, "Reflection initialization failed."))
		{
			return false;
		}

		const std::string path = ToUtf8(PrepareTempFolder() / L"추적_PatrolChase.bamaibt.json");
		AIBehaviorTreeAsset loaded;
		if (!Expect(MakePatrolChaseTreeAsset().SaveToFile(path), "Tree asset save failed.") ||
			!Expect(loaded.LoadFromFile(path), "Tree asset load failed."))
		{
			return false;
		}
		if (!Expect(loaded.nodes.size() == 4 && loaded.nodes[1].type == EAIBTNodeType::Decorator && loaded.nodes[1].parent == "Root", "Tree structure mismatch after round trip.") ||
			!Expect(loaded.nodes[1].condition.type == "HasEntity" && loaded.nodes[3].task.waypoints.size() == 2, "Tree node parameters mismatch after round trip.") ||
			!Expect(loaded.nodes[1].editorPosition == vec2(-80.0f, 120.0f), "Tree editor position mismatch after round trip."))
		{
			return false;
		}
		if (!Expect(!loaded.LoadFromFile(ToUtf8(PrepareTempFolder() / L"Missing.bamaibt.json")) && loaded.nodes.size() == 4, "Failed tree load must keep the previous content."))
		{
			return false;
		}

		AIBlackboard blackboard;
		std::string error;
		auto tree = loaded.Instantiate(blackboard, error);
		return Expect(tree != nullptr, "Valid tree asset must instantiate.") &&
			Expect(tree->GetNodeName(2) == "Chase" && tree->GetParent(2) == 1 && tree->GetParent(0) == AIInvalidBTNode, "Instantiated tree hierarchy mismatch.") &&
			Expect(IsAIBehaviorTreeAssetPath("Enemy.BAMAIBT.JSON") && !IsAIBehaviorTreeAssetPath("Enemy.bamaifsm.json"), "Tree asset extension check mismatch.");
	}

	bool TestBehaviorTreeAssetValidation()
	{
		const AIBehaviorTreeAsset valid = MakePatrolChaseTreeAsset();
		AIBehaviorTreeAsset empty;
		AIBehaviorTreeAsset rootNotFirst = valid;
		std::swap(rootNotFirst.nodes[0], rootNotFirst.nodes[3]);
		AIBehaviorTreeAsset twoRoots = valid;
		twoRoots.nodes[3].parent.clear();
		AIBehaviorTreeAsset parentAfterChild = valid;
		std::swap(parentAfterChild.nodes[1], parentAfterChild.nodes[2]);
		AIBehaviorTreeAsset unknownParent = valid;
		unknownParent.nodes[3].parent = "Missing";
		AIBehaviorTreeAsset taskParent = valid;
		taskParent.nodes[3].parent = "Chase";
		AIBehaviorTreeAsset decoratorTwoChildren = valid;
		decoratorTwoChildren.nodes[3].parent = "HasTarget";
		AIBehaviorTreeAsset duplicateName = valid;
		duplicateName.nodes[3].name = "Chase";
		AIBehaviorTreeAsset unknownTask = valid;
		unknownTask.nodes[2].task.type = "Teleport";
		AIBehaviorTreeAsset unknownCondition = valid;
		unknownCondition.nodes[1].condition.type = "IsHungry";
		AIBehaviorTreeAsset futureSchema = valid;
		futureSchema.schemaVersion = AIBehaviorTreeAsset::CurrentSchemaVersion + 1;

		return ExpectTreeInstantiateFails(empty, "Empty tree must be rejected.") &&
			ExpectTreeInstantiateFails(rootNotFirst, "Root must be the first node.") &&
			ExpectTreeInstantiateFails(twoRoots, "Second root must be rejected.") &&
			ExpectTreeInstantiateFails(parentAfterChild, "Parent listed after its child must be rejected.") &&
			ExpectTreeInstantiateFails(unknownParent, "Unknown parent must be rejected.") &&
			ExpectTreeInstantiateFails(taskParent, "Task parent must be rejected.") &&
			ExpectTreeInstantiateFails(decoratorTwoChildren, "Decorator second child must be rejected.") &&
			ExpectTreeInstantiateFails(duplicateName, "Duplicate node name must be rejected.") &&
			ExpectTreeInstantiateFails(unknownTask, "Unknown task type must be rejected.") &&
			ExpectTreeInstantiateFails(unknownCondition, "Unknown condition type must be rejected.") &&
			ExpectTreeInstantiateFails(futureSchema, "Unsupported tree schema version must be rejected.");
	}

	bool TestControllerBehaviorTreeAsset()
	{
		ReflectionScope reflection;
		ControllerFixture fixture;
		if (!Expect(reflection.registry != nullptr, "Reflection initialization failed.") || !fixture.Initialize())
		{
			return false;
		}

		const auto folder = PrepareTempFolder();
		const std::string treePath = ToUtf8(folder / L"Controller.bamaibt.json");
		const std::string machinePath = ToUtf8(folder / L"ControllerSwitch.bamaifsm.json");
		if (!Expect(MakePatrolChaseTreeAsset().SaveToFile(treePath) && MakePatrolChaseReturnAsset().SaveToFile(machinePath), "Asset save failed."))
		{
			return false;
		}

		auto& world = fixture.scene->GetRegistry();
		auto& perception = world.emplace<AIPerceptionComponent>(fixture.agentEntity);
		perception.sightRange = 20.0f;
		perception.sightHalfAngleDegrees = 180.0f;
		perception.hearingRange = 0.0f;
		perception.targetTag = "Player";
		perception.requireLineOfSight = false;
		world.emplace<AIControllerComponent>(fixture.agentEntity).decisionAssetPath = treePath;
		const auto runningName = [&]
		{
			const auto& tree = fixture.Controller().runtime.tree;
			return tree ? std::string(tree->GetNodeName(tree->GetRunningTask())) : std::string();
		};

		fixture.Step(2);
		if (!Expect(!fixture.Controller().runtime.machine && runningName() == "Patrol" && fixture.Agent().hasDestination, "Controller must run the tree asset's Patrol branch."))
		{
			return false;
		}

		fixture.SpawnPlayer(vec3(8.0f, 0.0f, 8.0f));
		fixture.Step(2);
		if (!Expect(runningName() == "Chase" && glm::distance(fixture.Agent().targetPosition, vec3(8.0f, 0.0f, 8.0f)) < 1e-4f, "Perceived target must switch the tree to Chase."))
		{
			return false;
		}

		// 같은 컨트롤러를 상태 머신 에셋으로 바꾸면 트리를 Stop하고 제거한다.
		fixture.Controller().decisionAssetPath = machinePath;
		fixture.Step(1);
		return Expect(!fixture.Controller().runtime.tree && fixture.Controller().runtime.machine, "Switching to a state machine asset must replace the tree.");
	}
}

namespace
{
	// B5: GraphEvent Task의 대기·실패 규칙과 AI.FinishTask·Blackboard 그래프 노드. 실제 그래프 대신 런타임 상태를 직접 둔다.
	bool TestGraphEventTask()
	{
		ControllerFixture fixture;
		if (!fixture.Initialize())
		{
			return false;
		}
		GraphAITask::Register();
		struct UnregisterScope { ~UnregisterScope() { GraphAITask::Unregister(); } } unregister;

		AITaskDesc desc;
		desc.type = GraphAITask::TypeId;
		desc.key = "Attack";
		auto task = AIDecisionTypeRegistry::CreateTask(desc);
		desc.key.clear();
		if (!Expect(task != nullptr, "GraphEvent task must be registered.") ||
			!Expect(AIDecisionTypeRegistry::CreateTask(desc) == nullptr, "GraphEvent without an event name must be rejected."))
		{
			return false;
		}

		auto& world = fixture.scene->GetRegistry();
		const entt::entity self = fixture.agentEntity;
		auto& blackboard = world.emplace<AIControllerComponent>(self).runtime.blackboard;
		AITaskContext context{ world, self, blackboard, 0.05f, fixture.scene.get() };
		const auto run = [&] { task->Enter(context); return task->Tick(context); };

		if (!Expect(run() == EAITaskStatus::Failure, "Missing GraphBindingComponent must fail."))
		{
			return false;
		}
		const std::wstring graphFile = L"Fake.bamgraph";
		world.emplace<GraphBindingComponent>(self).graphFile = graphFile;
		if (!Expect(run() == EAITaskStatus::Running, "A graph that is not loaded yet must wait."))
		{
			return false;
		}
		auto& runtime = world.emplace<GraphRuntimeState>(self);
		runtime.loadedPath = graphFile;
		if (!Expect(run() == EAITaskStatus::Failure, "A graph without Attack.Enter/Attack.Tick events must fail."))
		{
			return false;
		}

		runtime.customEventEntries["Attack.Tick"] = {};
		if (!Expect(run() == EAITaskStatus::Running && task->Tick(context) == EAITaskStatus::Running, "Without FinishTask the task keeps running."))
		{
			return false;
		}
		{
			GraphSystem::SetCurrentContext(fixture.scene.get(), self, 0.05f);
			GraphGameplay::FinishTask(-1, true);
			GraphSystem::ClearCurrentContext();
		}
		if (!Expect(task->Tick(context) == EAITaskStatus::Success, "FinishTask(true) must end the task with Success."))
		{
			return false;
		}
		task->Exit(context);
		if (!Expect(run() == EAITaskStatus::Running, "Re-entering must reset the previous result."))
		{
			return false;
		}
		AITaskContext noScene{ world, self, blackboard, 0.05f };
		task->Abort(noScene);
		task->Enter(noScene);
		if (!Expect(task->Tick(noScene) == EAITaskStatus::Failure, "A context without a scene must fail."))
		{
			return false;
		}

		// Blackboard 노드: 정의된 키만 쓰고, 타입이 맞을 때만 읽는다.
		blackboard.AddKey("Alert", 0.0f);
		GraphSystem::SetCurrentContext(fixture.scene.get(), self, 0.05f);
		GraphGameplay::SetBlackboardFloat(-1, "Alert", 2.5f);
		GraphGameplay::SetBlackboardFloat(-1, "Missing", 1.0f);
		const float alert = GraphGameplay::GetBlackboardFloat(-1, "Alert");
		const bool wrongType = GraphGameplay::GetBlackboardBool(-1, "Alert");
		GraphSystem::ClearCurrentContext();
		return Expect(alert == 2.5f && !wrongType && !blackboard.HasKey("Missing"), "Blackboard graph nodes must read and write typed keys only.");
	}
}

int main()
{
	struct Case { const char* name; bool (*run)(); };
	const Case cases[] = {
		{ "Blackboard typed keys", TestBlackboard },
		{ "Wait task", TestWaitTask },
		{ "MoveTo reaches Vec3", TestMoveToReachesVec3 },
		{ "MoveTo abort stops agent", TestMoveToAbortStopsAgent },
		{ "MoveTo failure paths", TestMoveToFailures },
		{ "StateMachine priority", TestStateMachinePriority },
		{ "StateMachine task lifecycle", TestStateMachineTaskLifecycle },
		{ "StateMachine patrol-chase-return", TestStateMachinePatrolChaseReturn },
		{ "Controller perception chase", TestControllerPerceptionChase },
		{ "Controller lifecycle", TestControllerLifecycle },
		{ "Controller tick interval and assign", TestControllerTickIntervalAndAssign },
		{ "StateMachine asset round trip", TestStateMachineAssetRoundTrip },
		{ "StateMachine asset validation", TestStateMachineAssetValidation },
		{ "Controller decision asset", TestControllerDecisionAsset },
		{ "BehaviorTree build rules", TestBehaviorTreeBuildRules },
		{ "BehaviorTree selector abort", TestBehaviorTreeSelectorAbort },
		{ "BehaviorTree sequence progress", TestBehaviorTreeSequenceProgress },
		{ "BehaviorTree patrol-chase", TestBehaviorTreePatrolChase },
		{ "BehaviorTree asset round trip", TestBehaviorTreeAssetRoundTrip },
		{ "BehaviorTree asset validation", TestBehaviorTreeAssetValidation },
		{ "Controller behavior tree asset", TestControllerBehaviorTreeAsset },
		{ "GraphEvent task", TestGraphEventTask },
	};

	for (const Case& testCase : cases)
	{
		std::cout << "[AIDecisionCheck] Running " << testCase.name << "...\n";
		if (!testCase.run())
		{
			std::cerr << "[AIDecisionCheck] FAILED: " << testCase.name << "\n";
			return 1;
		}
	}

	std::cout << "[AIDecisionCheck] All tests passed.\n";
	return 0;
}
