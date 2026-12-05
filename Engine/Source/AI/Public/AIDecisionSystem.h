#pragma once

#include "Engine_Includes.h"
#include "System.h"
#include "AIStateMachine.h"
#include "AIBehaviorTree.h"
#include <entt/entity/registry.hpp>
#include <memory>

BEGIN(Engine)

class Scene;

// AIControllerComponent의 상태 머신 또는 Behavior Tree를 실행한다. Gameplay 단계, NavigationSystem 다음에 등록한다
// (같은 프레임의 인지 결과로 판단하고, 내린 이동 명령은 다음 프레임 NavigationSystem이 처리한다).
// 컴포넌트 비활성화·Active 해제·Dead에서는 Stop(실행 중 Task Abort)하고, 다시 활성화되면 초기 상태부터 시작한다.
// Paused에서는 상태를 유지한 채 건너뛴다. 컴포넌트 제거 시에도 Stop한다.
// decisionAssetPath가 바뀌거나 복제된 컴포넌트가 처음 갱신될 때 에셋을 읽어 상태 머신과 Blackboard를 다시 만든다.
class ENGINE_API AIDecisionSystem : public ISystem
{
private:
	AIDecisionSystem() = default;
	virtual ~AIDecisionSystem() = default;
	EResult Initialize(void* arg = nullptr);

public:
	static AIDecisionSystem* Create(void* arg = nullptr);
	virtual void Free() override;

	virtual void OnUpdate(entt::registry& registry, const vector<Scene*>& activeScenes, f32 dt) override;
	virtual uint8 GetExecutionPhases() const override { return static_cast<uint8>(ESystemPhase::Gameplay); }

	// 상태 머신을 연결하고 예약 Blackboard 키를 준비한다. 기존 실행은 Stop 후 교체되고 다음 Tick에 초기 상태부터 시작한다.
	// 컴포넌트가 없거나 예약 키가 다른 타입으로 이미 있으면 false.
	static bool AssignStateMachine(entt::registry& world, entt::entity entity, std::unique_ptr<AIStateMachine> machine);
	// Behavior Tree판. 연결된 상태 머신은 Stop 후 제거된다(반대도 같다). 다음 Tick에 루트부터 평가한다.
	static bool AssignBehaviorTree(entt::registry& world, entt::entity entity, std::unique_ptr<AIBehaviorTree> tree);

	static void ProcessScene(Scene& scene, f32 dt);
	// scene은 그래프 이벤트 Task(GraphEvent)가 쓴다. 없으면 그 Task는 실패한다.
	static void ProcessRegistry(entt::registry& world, f32 dt, Scene* scene = nullptr);
};

END
