#include "AIDecisionSystem.h"
#include "AIControllerComponent.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "AIPerceptionComponent.h"
#endif
#include "AIStateMachineAsset.h"
#include "AIBehaviorTreeAsset.h"
#include "ComponentEnable.h"
#include "FlagComponent.h"
#include "Logger.h"
#include "Scene.h"
#include "SystemManager.h"
#include "RuntimeSystemRegistry.h"

BEGIN(Engine)

namespace
{
	// 코어 RuntimeSystemManifest에 직접 결합하지 않고 Navigation 슬롯에 자가 등록한다.
	const ScopedRuntimeSystemRegistrar s_AIDecisionSystemRegistrar([]()
	{
		RuntimeSystemRegistration reg;
		reg.Name = "AIDecisionSystem";
		reg.Owner = "com.bam.ai";
		reg.Slot = ERuntimeSystemSlot::Navigation;
		reg.Priority = 0;
		reg.TargetMask = static_cast<uint8>(ERuntimeSystemTarget::All);
		reg.TypeIndex = std::type_index(typeid(AIDecisionSystem));
		reg.Factory = [](SystemManager& manager) -> bool
		{
			return manager.AddSystem<AIDecisionSystem>();
		};
		return reg;
	}());

	// 컴포넌트 제거 시 실행 중 Task를 정리하는 신호를 레지스트리당 한 번만 연결하기 위한 표식.
	struct AIControllerSignalsConnected {};

	void StopRuntime(entt::registry& world, entt::entity entity, AIControllerRuntime& runtime, Scene* scene = nullptr)
	{
		if (runtime.started)
		{
			AITaskContext context{ world, entity, runtime.blackboard, 0.0f, scene };
			if (runtime.machine) runtime.machine->Stop(context);
			if (runtime.tree) runtime.tree->Stop(context);
		}
		runtime.started = false;
		runtime.tickAccumulator = 0.0f;
	}

	void OnControllerDestroyed(entt::registry& world, entt::entity entity)
	{
		StopRuntime(world, entity, world.get<AIControllerComponent>(entity).runtime);
	}

	bool EnsureKey(AIBlackboard& blackboard, const char* key, AIBlackboardValue initialValue)
	{
		const auto type = blackboard.GetKeyType(key);
		if (!type.has_value())
		{
			return blackboard.AddKey(key, std::move(initialValue));
		}
		if (*type != AIBlackboard::TypeOf(initialValue))
		{
			BAM_LOG(Warn, "Engine", "AI", "Reserved blackboard key '{}' already exists with a different type.", key);
			return false;
		}
		return true;
	}

	// decisionAssetPath가 바뀌었거나 복제된 컴포넌트가 아직 로드하지 않았으면 에셋에서 상태 머신을 다시 만든다.
	// 실패하면 상태 머신 없이 남고, 같은 경로는 경로가 바뀔 때까지 다시 읽지 않는다.
	void SyncDecisionAsset(entt::registry& world, entt::entity entity, AIControllerComponent& controller, Scene* scene)
	{
		auto& runtime = controller.runtime;
		if (controller.decisionAssetPath == runtime.loadedAssetPath)
		{
			return;
		}
		StopRuntime(world, entity, runtime, scene);
		runtime.machine.reset();
		runtime.tree.reset();
		runtime.blackboard = AIBlackboard();
		runtime.loadedAssetPath = controller.decisionAssetPath;
		if (controller.decisionAssetPath.empty())
		{
			return;
		}

		// shortcut: 엔티티마다 파일을 읽는다. 같은 에셋을 쓰는 NPC가 많아 로드 비용이 보이면 경로별 에셋 캐시를 둔다.
		const auto instantiate = [&](auto asset, auto assign)
		{
			if (!asset.LoadFromFile(controller.decisionAssetPath))
			{
				return;
			}
			std::string error;
			auto instance = asset.Instantiate(runtime.blackboard, error);
			if (!instance)
			{
				BAM_LOG(Error, "Engine", "AI", "AI decision asset '{}' could not be instantiated: {}", controller.decisionAssetPath, error);
				runtime.blackboard = AIBlackboard();
				return;
			}
			assign(world, entity, std::move(instance));
		};
		if (IsAIBehaviorTreeAssetPath(controller.decisionAssetPath))
			instantiate(AIBehaviorTreeAsset(), &AIDecisionSystem::AssignBehaviorTree);
		else
			instantiate(AIStateMachineAsset(), &AIDecisionSystem::AssignStateMachine);
	}

	// 컴포넌트가 없으면 다른 코드가 키를 관리한다고 보고 건드리지 않는다. 비활성 인지는 "감지 없음"으로 쓴다.
	void SyncPerception(const entt::registry& world, entt::entity entity, AIBlackboard& blackboard)
	{
#if BAM_WITH_NAVIGATION_MODULE
		const auto* perception = world.try_get<AIPerceptionComponent>(entity);
		if (!perception)
		{
			return;
		}

		const bool sensing = IsComponentEnabled(world, entity, *perception) && perception->HasTarget() && world.valid(perception->detectedTarget);
		blackboard.Set(AIBlackboardKeys::TargetEntity, sensing ? perception->detectedTarget : static_cast<entt::entity>(entt::null));
		blackboard.Set(AIBlackboardKeys::TargetLastKnownPos, sensing ? perception->lastKnownTargetPos : vec3(0.0f));
		blackboard.Set(AIBlackboardKeys::HasLineOfSight, sensing && perception->hasLineOfSight);
		blackboard.Set(AIBlackboardKeys::TimeSinceLastSeen, sensing ? perception->timeSinceLastSeen : 0.0f);
#else
		(void)world;
		(void)entity;
		(void)blackboard;
#endif
	}
}

EResult AIDecisionSystem::Initialize(void* arg)
{
	(void)arg;
	return EResult::Success;
}

AIDecisionSystem* AIDecisionSystem::Create(void* arg)
{
	AIDecisionSystem* instance = new AIDecisionSystem();
	if (IsFailure(instance->Initialize(arg)))
	{
		Safe_Release(instance);
		return nullptr;
	}
	return instance;
}

void AIDecisionSystem::Free()
{
	ISystem::Free();
}

void AIDecisionSystem::OnUpdate(entt::registry& registry, const std::vector<Scene*>& activeScenes, f32 dt)
{
	if (!SystemManager::IsGameplayUpdateAllowed())
	{
		return;
	}

	if (activeScenes.empty())
	{
		ProcessRegistry(registry, dt);
		return;
	}
	for (Scene* scene : activeScenes)
	{
		if (scene && scene->IsActive() && !scene->IsPaused())
		{
			ProcessScene(*scene, dt);
		}
	}
}

namespace
{
	// 연결 공통 단계: 예약 키 준비, 제거 신호 연결, 기존 실행 Stop. 실패하면 nullptr.
	AIControllerRuntime* PrepareAssign(entt::registry& world, entt::entity entity, bool hasInstance)
	{
		auto* controller = world.valid(entity) ? world.try_get<AIControllerComponent>(entity) : nullptr;
		if (!controller || !hasInstance)
		{
			BAM_LOG(Warn, "Engine", "AI", "Assigning AI decision logic requires an AIControllerComponent and a state machine or behavior tree.");
			return nullptr;
		}

		auto& blackboard = controller->runtime.blackboard;
		const bool keysReady =
			EnsureKey(blackboard, AIBlackboardKeys::TargetEntity, static_cast<entt::entity>(entt::null)) &&
			EnsureKey(blackboard, AIBlackboardKeys::TargetLastKnownPos, vec3(0.0f)) &&
			EnsureKey(blackboard, AIBlackboardKeys::HasLineOfSight, false) &&
			EnsureKey(blackboard, AIBlackboardKeys::TimeSinceLastSeen, 0.0f);
		if (!keysReady)
		{
			return nullptr;
		}

		if (!world.ctx().contains<AIControllerSignalsConnected>())
		{
			world.ctx().emplace<AIControllerSignalsConnected>();
			world.on_destroy<AIControllerComponent>().connect<&OnControllerDestroyed>();
		}

		StopRuntime(world, entity, controller->runtime);
		controller->runtime.machine.reset();
		controller->runtime.tree.reset();
		return &controller->runtime;
	}
}

bool AIDecisionSystem::AssignStateMachine(entt::registry& world, entt::entity entity, std::unique_ptr<AIStateMachine> machine)
{
	auto* runtime = PrepareAssign(world, entity, machine != nullptr);
	if (runtime) runtime->machine = std::move(machine);
	return runtime != nullptr;
}

bool AIDecisionSystem::AssignBehaviorTree(entt::registry& world, entt::entity entity, std::unique_ptr<AIBehaviorTree> tree)
{
	auto* runtime = PrepareAssign(world, entity, tree != nullptr);
	if (runtime) runtime->tree = std::move(tree);
	return runtime != nullptr;
}

void AIDecisionSystem::ProcessScene(Scene& scene, f32 dt)
{
	ProcessRegistry(scene.GetRegistry(), dt, &scene);
}

void AIDecisionSystem::ProcessRegistry(entt::registry& world, f32 dt, Scene* scene)
{
	auto view = world.view<AIControllerComponent>();
	for (const entt::entity entity : view)
	{
		auto& controller = view.get<AIControllerComponent>(entity);
		auto& runtime = controller.runtime;
		SyncDecisionAsset(world, entity, controller, scene);
		if (!runtime.machine && !runtime.tree)
		{
			continue;
		}

		const auto* flag = world.try_get<FlagComponent>(entity);
		const bool alive = !flag || (flag->IsActiveInHierarchy() && !HasFlag(flag->effectiveFlags, EEntityFlag::Dead));
		if (!alive || !IsComponentEnabled(world, entity, controller))
		{
			StopRuntime(world, entity, runtime, scene);
			continue;
		}
		if (flag && HasFlag(flag->effectiveFlags, EEntityFlag::Paused))
		{
			continue;
		}

		SyncPerception(world, entity, runtime.blackboard);
		AITaskContext context{ world, entity, runtime.blackboard, 0.0f, scene };
		if (!runtime.started)
		{
			// Behavior Tree는 시작 단계 없이 매 Tick 루트부터 평가한다.
			if (runtime.machine) runtime.machine->Start(context);
			runtime.started = true;
			runtime.tickAccumulator = 0.0f;
		}

		runtime.tickAccumulator += dt;
		if (controller.tickInterval > 0.0f && runtime.tickAccumulator < controller.tickInterval)
		{
			continue;
		}
		context.deltaTime = runtime.tickAccumulator;
		runtime.tickAccumulator = 0.0f;
		if (runtime.machine) runtime.machine->Tick(context);
		else runtime.tree->Tick(context);
	}
}

END
