#include "AIStateMachine.h"
#include "Logger.h"
#include <algorithm>

namespace Engine
{
	AIStateIndex AIStateMachine::AddState(std::string name, std::unique_ptr<AITask> task)
	{
		const auto index = static_cast<AIStateIndex>(m_States.size());
		m_States.push_back({ std::move(name), std::move(task) });
		if (m_InitialState == AIInvalidState)
		{
			m_InitialState = index;
		}
		return index;
	}

	bool AIStateMachine::AddTransition(AIStateTransition transition)
	{
		const bool validFrom = transition.from == AIAnyState || IsValidState(transition.from);
		const bool hasNullCondition = std::ranges::any_of(transition.conditions, [](const auto& condition) { return !condition; });
		if (!validFrom || !IsValidState(transition.to) || hasNullCondition)
		{
			BAM_LOG(Warn, "Engine", "AI", "State machine transition rejected (from {}, to {}).", transition.from, transition.to);
			return false;
		}

		// 같은 우선순위 안에서는 추가 순서를 유지해 동시에 참인 전환의 선택을 결정적으로 만든다.
		const auto position = std::ranges::find_if(m_Transitions, [&](const AIStateTransition& existing) { return existing.priority < transition.priority; });
		m_Transitions.insert(position, std::move(transition));
		return true;
	}

	bool AIStateMachine::SetInitialState(AIStateIndex state)
	{
		if (!IsValidState(state))
		{
			return false;
		}
		m_InitialState = state;
		return true;
	}

	void AIStateMachine::Start(AITaskContext& context)
	{
		LeaveCurrentState(context);
		if (!IsValidState(m_InitialState))
		{
			BAM_LOG(Warn, "Engine", "AI", "State machine has no initial state.");
			return;
		}
		EnterState(m_InitialState, context);
	}

	void AIStateMachine::Tick(AITaskContext& context)
	{
		if (!IsValidState(m_CurrentState))
		{
			return;
		}

		for (const AIStateTransition& transition : m_Transitions)
		{
			const bool fromCurrent = transition.from == m_CurrentState;
			const bool fromAny = transition.from == AIAnyState && transition.to != m_CurrentState;
			if ((fromCurrent || fromAny) && CanTake(transition, context))
			{
				const AIStateIndex target = transition.to;
				LeaveCurrentState(context);
				EnterState(target, context);
				return;
			}
		}

		State& state = m_States[m_CurrentState];
		if (m_CurrentStatus != EAITaskStatus::Running || !state.task)
		{
			return;
		}
		m_CurrentStatus = state.task->Tick(context);
		if (m_CurrentStatus != EAITaskStatus::Running)
		{
			state.task->Exit(context);
		}
	}

	void AIStateMachine::Stop(AITaskContext& context)
	{
		LeaveCurrentState(context);
	}

	std::string_view AIStateMachine::GetStateName(AIStateIndex state) const
	{
		return IsValidState(state) ? std::string_view(m_States[state].name) : std::string_view();
	}

	bool AIStateMachine::IsValidState(AIStateIndex state) const
	{
		return state >= 0 && state < static_cast<AIStateIndex>(m_States.size());
	}

	bool AIStateMachine::CanTake(const AIStateTransition& transition, const AITaskContext& context) const
	{
		if (transition.requiredResult == EAITransitionResult::Success && m_CurrentStatus != EAITaskStatus::Success)
		{
			return false;
		}
		if (transition.requiredResult == EAITransitionResult::Failure && m_CurrentStatus != EAITaskStatus::Failure)
		{
			return false;
		}
		return std::ranges::all_of(transition.conditions, [&](const auto& condition) { return condition->Evaluate(context); });
	}

	void AIStateMachine::EnterState(AIStateIndex state, AITaskContext& context)
	{
		m_CurrentState = state;
		m_CurrentStatus = EAITaskStatus::Running;
		if (auto& task = m_States[state].task)
		{
			task->Enter(context);
		}
	}

	void AIStateMachine::LeaveCurrentState(AITaskContext& context)
	{
		// 이미 끝난 Task는 Tick에서 Exit했으므로 Running일 때만 Abort한다.
		if (IsValidState(m_CurrentState) && m_CurrentStatus == EAITaskStatus::Running)
		{
			if (auto& task = m_States[m_CurrentState].task)
			{
				task->Abort(context);
			}
		}
		m_CurrentState = AIInvalidState;
		m_CurrentStatus = EAITaskStatus::Running;
	}
}
