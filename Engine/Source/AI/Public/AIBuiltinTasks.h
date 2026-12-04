#pragma once

#include "AITask.h"
#include <string>
#include <vector>

namespace Engine
{
	// Blackboard 키(Vec3 위치 또는 Entity 대상)로 NavAgent를 이동시킨다.
	// Entity 대상은 repathDistance 이상 움직였을 때만 목적지를 갱신한다.
	// 키 누락·대상 삭제·NavAgent 비활성·경로 실패·외부 정지는 Failure다.
	class ENGINE_API AIMoveToTask final : public AITask
	{
	public:
		explicit AIMoveToTask(std::string targetKey, f32 repathDistance = 0.5f);

		void Enter(AITaskContext& context) override;
		[[nodiscard]] EAITaskStatus Tick(AITaskContext& context) override;
		void Exit(AITaskContext& context) override;

	private:
		std::string m_TargetKey;
		f32 m_RepathDistance = 0.5f;
		bool m_Started = false;
	};

	// 웨이포인트를 순환하며 이동한다. 정상 상태에서는 끝나지 않고 Running을 유지한다.
	// 중단 후 다시 Enter하면 가던 웨이포인트부터 재개한다. 웨이포인트가 없거나 경로 실패·외부 정지는 Failure다.
	class ENGINE_API AIPatrolTask final : public AITask
	{
	public:
		explicit AIPatrolTask(std::vector<vec3> waypoints);

		void Enter(AITaskContext& context) override;
		[[nodiscard]] EAITaskStatus Tick(AITaskContext& context) override;
		void Exit(AITaskContext& context) override;

		[[nodiscard]] size_t GetWaypointIndex() const { return m_WaypointIndex; }

	private:
		std::vector<vec3> m_Waypoints;
		size_t m_WaypointIndex = 0;
		bool m_Started = false;
	};

	class ENGINE_API AIWaitTask final : public AITask
	{
	public:
		explicit AIWaitTask(f32 duration);

		void Enter(AITaskContext& context) override;
		[[nodiscard]] EAITaskStatus Tick(AITaskContext& context) override;

	private:
		f32 m_Duration = 0.0f;
		f32 m_Elapsed = 0.0f;
	};
}
