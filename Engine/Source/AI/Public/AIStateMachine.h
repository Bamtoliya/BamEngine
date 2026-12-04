#pragma once

#include "AITask.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Engine
{
	using AIStateIndex = int32;
	inline constexpr AIStateIndex AIInvalidState = -1;
	inline constexpr AIStateIndex AIAnyState = -2;

	// 전환이 요구하는 현재 Task 결과. Any는 Task 진행 여부와 무관하게 조건만 본다.
	ENUM()
	enum class EAITransitionResult : uint8 { Any, Success, Failure };

	struct AIStateTransition
	{
		AIStateIndex from = AIAnyState;
		AIStateIndex to = AIInvalidState;
		int32 priority = 0;
		EAITransitionResult requiredResult = EAITransitionResult::Any;
		// 모두 참이어야 한다(AND). 비어 있으면 참이다.
		std::vector<std::unique_ptr<AICondition>> conditions;
	};

	// 엔티티별 상태 머신 인스턴스(코드 정의). 상태 = Task 1개.
	// Tick 순서: ① 나갈 수 있는 전환을 우선순위 → 추가 순서로 평가해 처음 참인 하나만 적용(Tick당 1회)
	//            ② 전환 시 Running Task는 Abort, 새 상태 Enter ③ 전환이 없으면 현재 Task Tick, 끝나면 Exit.
	// 끝난 상태는 전환이 일어날 때까지 머문다. 같은 상태를 다시 실행하려면 from == to 전환을 둔다.
	// Any 전환은 현재 상태로 향하는 경우 무시한다. 파괴 전에 Stop()으로 실행 중 Task를 정리해야 한다.
	class ENGINE_API AIStateMachine
	{
	public:
		AIStateMachine() = default;
		AIStateMachine(const AIStateMachine&) = delete;
		AIStateMachine& operator=(const AIStateMachine&) = delete;
		AIStateMachine(AIStateMachine&&) = default;
		AIStateMachine& operator=(AIStateMachine&&) = default;

		// 첫 번째로 추가한 상태가 기본 초기 상태다. task가 없으면 끝나지 않는 대기 상태다.
		AIStateIndex AddState(std::string name, std::unique_ptr<AITask> task);
		bool AddTransition(AIStateTransition transition);
		bool SetInitialState(AIStateIndex state);

		void Start(AITaskContext& context);
		void Tick(AITaskContext& context);
		void Stop(AITaskContext& context);

		[[nodiscard]] AIStateIndex GetCurrentState() const { return m_CurrentState; }
		[[nodiscard]] EAITaskStatus GetCurrentStatus() const { return m_CurrentStatus; }
		[[nodiscard]] std::string_view GetStateName(AIStateIndex state) const;

	private:
		struct State
		{
			std::string name;
			std::unique_ptr<AITask> task;
		};

		[[nodiscard]] bool IsValidState(AIStateIndex state) const;
		[[nodiscard]] bool CanTake(const AIStateTransition& transition, const AITaskContext& context) const;
		void EnterState(AIStateIndex state, AITaskContext& context);
		void LeaveCurrentState(AITaskContext& context);

		std::vector<State> m_States;
		std::vector<AIStateTransition> m_Transitions; // 우선순위 내림차순, 같은 우선순위는 추가 순서
		AIStateIndex m_InitialState = AIInvalidState;
		AIStateIndex m_CurrentState = AIInvalidState;
		EAITaskStatus m_CurrentStatus = EAITaskStatus::Running;
	};
}
