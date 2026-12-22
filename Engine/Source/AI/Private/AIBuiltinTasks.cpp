#include "AIBuiltinTasks.h"
#include "AIWorldQuery.h"
#include "ComponentEnable.h"
#if BAM_WITH_NAVIGATION_MODULE
#include "NavAgentComponent.h"
#endif

namespace Engine
{
	AIMoveToTask::AIMoveToTask(std::string targetKey, f32 repathDistance)
		: m_TargetKey(std::move(targetKey)), m_RepathDistance(repathDistance)
	{
	}

	void AIMoveToTask::Enter(AITaskContext& context)
	{
		m_Started = false;
#if BAM_WITH_NAVIGATION_MODULE
		vec3 destination(0.0f);
		auto* agent = TryGetEnabledComponent<NavAgentComponent>(context.world, context.self);
		if (!agent || !AIDetail::TryResolveKeyPosition(context.world, context.blackboard, m_TargetKey, destination))
		{
			return;
		}
		agent->SetDestination(destination);
		m_Started = true;
#else
		(void)context;
#endif
	}

	EAITaskStatus AIMoveToTask::Tick(AITaskContext& context)
	{
#if BAM_WITH_NAVIGATION_MODULE
		auto* agent = TryGetEnabledComponent<NavAgentComponent>(context.world, context.self);
		vec3 destination(0.0f);
		if (!m_Started || !agent || !AIDetail::TryResolveKeyPosition(context.world, context.blackboard, m_TargetKey, destination))
		{
			return EAITaskStatus::Failure;
		}
		if (agent->reachedDestination)
		{
			return EAITaskStatus::Success;
		}
		// 경로 실패 또는 다른 코드가 Stop()으로 이동을 끊은 경우
		if (agent->movementFailed || !agent->hasDestination)
		{
			return EAITaskStatus::Failure;
		}
		if (glm::distance(agent->targetPosition, destination) >= m_RepathDistance)
		{
			agent->SetDestination(destination);
		}
		return EAITaskStatus::Running;
#else
		(void)context;
		return EAITaskStatus::Failure;
#endif
	}

	void AIMoveToTask::Exit(AITaskContext& context)
	{
#if BAM_WITH_NAVIGATION_MODULE
		// 도착 시 NavigationSystem이 hasDestination을 내리므로, 이동 중일 때만 정지한다.
		auto* agent = TryGetEnabledComponent<NavAgentComponent>(context.world, context.self);
		if (m_Started && agent && agent->hasDestination)
		{
			agent->Stop();
		}
#else
		(void)context;
#endif
		m_Started = false;
	}

	AIPatrolTask::AIPatrolTask(std::vector<vec3> waypoints)
		: m_Waypoints(std::move(waypoints))
	{
	}

	void AIPatrolTask::Enter(AITaskContext& context)
	{
		m_Started = false;
#if BAM_WITH_NAVIGATION_MODULE
		auto* agent = TryGetEnabledComponent<NavAgentComponent>(context.world, context.self);
		if (!agent || m_Waypoints.empty())
		{
			return;
		}
		// 중단 후 다시 들어오면 이어서 가던 웨이포인트부터 재개한다.
		agent->SetDestination(m_Waypoints[m_WaypointIndex]);
		m_Started = true;
#else
		(void)context;
#endif
	}

	EAITaskStatus AIPatrolTask::Tick(AITaskContext& context)
	{
#if BAM_WITH_NAVIGATION_MODULE
		auto* agent = TryGetEnabledComponent<NavAgentComponent>(context.world, context.self);
		if (!m_Started || !agent)
		{
			return EAITaskStatus::Failure;
		}
		if (agent->reachedDestination)
		{
			m_WaypointIndex = (m_WaypointIndex + 1) % m_Waypoints.size();
			agent->SetDestination(m_Waypoints[m_WaypointIndex]);
			return EAITaskStatus::Running;
		}
		if (agent->movementFailed || !agent->hasDestination)
		{
			return EAITaskStatus::Failure;
		}
		return EAITaskStatus::Running;
#else
		(void)context;
		return EAITaskStatus::Failure;
#endif
	}

	void AIPatrolTask::Exit(AITaskContext& context)
	{
#if BAM_WITH_NAVIGATION_MODULE
		auto* agent = TryGetEnabledComponent<NavAgentComponent>(context.world, context.self);
		if (m_Started && agent && agent->hasDestination)
		{
			agent->Stop();
		}
#else
		(void)context;
#endif
		m_Started = false;
	}

	AIWaitTask::AIWaitTask(f32 duration)
		: m_Duration(duration)
	{
	}

	void AIWaitTask::Enter(AITaskContext& context)
	{
		(void)context;
		m_Elapsed = 0.0f;
	}

	EAITaskStatus AIWaitTask::Tick(AITaskContext& context)
	{
		m_Elapsed += context.deltaTime;
		return m_Elapsed >= m_Duration ? EAITaskStatus::Success : EAITaskStatus::Running;
	}
}
