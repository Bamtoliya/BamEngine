#pragma once

#include "ComponentAnnotations.h"
#include "AIBlackboard.h"
#include "AIStateMachine.h"
#include "AIBehaviorTree.h"
#include <memory>
#include <string>

namespace Engine
{
	// AIDecisionSystem이 매 Tick AIPerceptionComponent에서 복사하는 예약 키.
	namespace AIBlackboardKeys
	{
		inline constexpr const char* TargetEntity = "TargetEntity";
		inline constexpr const char* TargetLastKnownPos = "TargetLastKnownPos";
		inline constexpr const char* HasLineOfSight = "HasLineOfSight";
		inline constexpr const char* TimeSinceLastSeen = "TimeSinceLastSeen";
	}

	// 비직렬화 실행 상태.
	// - 복사 생성(PIE 씬 복제·프리팹 복제): 실행 상태를 공유하지 않고 빈 상태로 시작한다.
	// - 복사 대입(인스펙터 편집·Undo 등 속성값 덮어쓰기): 대상 엔티티의 실행 상태를 그대로 유지한다.
	//   비우면 실행 중 Task가 Abort 없이 사라져 NavAgent가 마지막 명령으로 계속 움직이기 때문이다.
	struct AIControllerRuntime
	{
		AIBlackboard blackboard;
		// 둘 중 하나만 있다(AIDecisionSystem::AssignStateMachine·AssignBehaviorTree가 다른 쪽을 비운다).
		std::unique_ptr<AIStateMachine> machine;
		std::unique_ptr<AIBehaviorTree> tree;
		// 마지막으로 로드를 시도한 decisionAssetPath. 실패한 경로를 매 프레임 다시 읽지 않도록 실패해도 기록한다.
		std::string loadedAssetPath;
		f32 tickAccumulator = 0.0f;
		bool started = false;

		AIControllerRuntime() = default;
		AIControllerRuntime(const AIControllerRuntime&) noexcept {}
		AIControllerRuntime& operator=(const AIControllerRuntime&) noexcept { return *this; }
		AIControllerRuntime(AIControllerRuntime&&) noexcept = default;
		AIControllerRuntime& operator=(AIControllerRuntime&&) noexcept = default;
	};

	STRUCT(COMPONENT, DISPLAY_NAME("STRUCT_AI_CONTROLLER"), CATEGORY("CATEGORY_AI"))
	struct AIControllerComponent
	{
		REFLECT_BODY()

		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_ENABLED"), META("ComponentEnable", true))
		bool enabled = true;

		static constexpr auto ComponentEnableMember = &AIControllerComponent::enabled;

		// 상태 머신(.bamaifsm.json) 또는 Behavior Tree(.bamaibt.json) 에셋 경로. 종류는 확장자로 정한다.
		// 비어 있으면 코드에서 AIDecisionSystem::AssignStateMachine·AssignBehaviorTree로 연결한다.
		PROPERTY(EDITABLE, ALLOW_MISSING, DISPLAY_NAME("PROP_AI_DECISION_ASSET"), CATEGORY("CATEGORY_ASSET_REFERENCES"))
		std::string decisionAssetPath;

		// 0이면 매 프레임 판단한다. 양수면 그 간격마다 누적 시간으로 한 번 판단한다.
		PROPERTY(EDITABLE, DISPLAY_NAME("PROP_AI_TICK_INTERVAL"), RANGE(0.0f, 10.0f), CATEGORY("CATEGORY_AI"))
		f32 tickInterval = 0.0f;

		// 비직렬화 런타임 상태
		AIControllerRuntime runtime;
	};
}
