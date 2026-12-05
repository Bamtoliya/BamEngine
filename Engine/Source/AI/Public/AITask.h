#pragma once

#include "Engine_API.h"
#include "Types.h"
#include "ReflectionMacro.h"
#include <entt/entity/registry.hpp>

namespace Engine
{
	class AIBlackboard;
	class Scene;

	enum class EAITaskStatus : uint8 { Running, Success, Failure };

	struct AITaskContext
	{
		entt::registry& world;
		entt::entity self = entt::null;
		AIBlackboard& blackboard;
		f32 deltaTime = 0.0f;
		// 시스템 Tick 경로에서만 채워진다. 컴포넌트 제거·교체로 인한 Stop에서는 nullptr이다(그래프 이벤트 Task가 사용).
		Scene* scene = nullptr;
	};

	// Task 객체는 엔티티별 런타임 인스턴스다. 생성 인자가 에셋의 상수 매개변수, 멤버가 실행 상태다.
	// 실행기(FSM/BT)는 Enter 후 Tick이 Success/Failure를 반환하면 Exit를, Running 중 중단하면 Abort를 정확히 한 번 호출한다.
	class ENGINE_API AITask
	{
	public:
		virtual ~AITask() = default;

		virtual void Enter(AITaskContext& context) { (void)context; }
		[[nodiscard]] virtual EAITaskStatus Tick(AITaskContext& context) = 0;
		// Task가 건 부작용(이동 명령 등)을 되돌린다.
		virtual void Exit(AITaskContext& context) { (void)context; }
		virtual void Abort(AITaskContext& context) { Exit(context); }
	};

	class ENGINE_API AICondition
	{
	public:
		virtual ~AICondition() = default;

		[[nodiscard]] virtual bool Evaluate(const AITaskContext& context) const = 0;
	};
}
