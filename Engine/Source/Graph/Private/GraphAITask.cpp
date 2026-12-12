#include "GraphAITask.h"
#include "AIBlackboard.h"
#include "AIStateMachineAsset.h"
#include "AITask.h"
#include "ComponentEnable.h"
#include "GraphBindingComponent.h"
#include "GraphSystem.h"
#include "Scene.h"
#include <string>
#include <utility>

BEGIN(Engine)

namespace
{
	// 그래프 이벤트로 동작을 위임하는 Task. 그래프가 아직 로드 중이면 기다리고(Running), 없거나 잘못됐으면 실패한다.
	// shortcut: 그래프가 이벤트 안에서 AI 컨트롤러가 붙은 다른 엔티티를 만들거나 지우는 경우는 다루지 않는다(AIDecisionSystem이 그 저장소를 순회 중이다).
	// 문제가 확인되면 생성·파괴를 프레임 끝으로 미루는 경로를 둔다.
	class GraphEventTask final : public AITask
	{
	public:
		explicit GraphEventTask(std::string eventName) : m_EventName(std::move(eventName)) {}

		void Enter(AITaskContext& context) override
		{
			m_Entered = false;
			m_KeyReady = ResetResult(context.blackboard);
		}

		EAITaskStatus Tick(AITaskContext& context) override
		{
			if (!m_KeyReady || !context.scene)
			{
				return EAITaskStatus::Failure;
			}
			const auto* binding = TryGetEnabledComponent<GraphBindingComponent>(context.world, context.self);
			if (!binding || binding->graphFile.empty())
			{
				return EAITaskStatus::Failure;
			}
			const auto* runtime = context.world.try_get<GraphRuntimeState>(context.self);
			if (!runtime || runtime->loadedPath != binding->graphFile)
			{
				return EAITaskStatus::Running; // GraphSystem이 아직 그래프를 올리지 않았다.
			}
			const bool hasEnter = runtime->customEventEntries.contains(m_EventName + ".Enter");
			const bool hasTick = runtime->customEventEntries.contains(m_EventName + ".Tick");
			if (!runtime->isValid || (!hasEnter && !hasTick))
			{
				return EAITaskStatus::Failure;
			}

			// 그래프가 같은 이벤트에서 끝을 알리면 같은 Tick에 결과가 나온다.
			if (!m_Entered)
			{
				m_Entered = true;
				if (hasEnter) Dispatch(context, ".Enter");
			}
			else if (hasTick)
			{
				Dispatch(context, ".Tick");
			}

			const int32* result = context.blackboard.Get<int32>(GraphAITask::GraphTaskResultKey);
			if (!result) return EAITaskStatus::Failure;
			if (*result == static_cast<int32>(GraphAITask::EResultCode::Success)) return EAITaskStatus::Success;
			if (*result == static_cast<int32>(GraphAITask::EResultCode::Failure)) return EAITaskStatus::Failure;
			return EAITaskStatus::Running;
		}

		void Exit(AITaskContext& context) override
		{
			(void)context;
			m_Entered = false;
		}

		// 컴포넌트 제거·교체로 인한 Stop(scene 없음)에서는 그래프가 정리 중일 수 있어 이벤트를 보내지 않는다.
		void Abort(AITaskContext& context) override
		{
			const bool entered = m_Entered;
			m_Entered = false;
			if (!entered || !context.scene || !context.world.valid(context.self)) return;
			const auto* runtime = context.world.try_get<GraphRuntimeState>(context.self);
			if (runtime && runtime->isValid && runtime->customEventEntries.contains(m_EventName + ".Abort")) Dispatch(context, ".Abort");
		}

	private:
		static bool ResetResult(AIBlackboard& blackboard)
		{
			const auto type = blackboard.GetKeyType(GraphAITask::GraphTaskResultKey);
			const int32 running = static_cast<int32>(GraphAITask::EResultCode::Running);
			if (!type) return blackboard.AddKey(GraphAITask::GraphTaskResultKey, running);
			return *type == EAIBlackboardType::Int && blackboard.Set(GraphAITask::GraphTaskResultKey, running);
		}

		// 이 Task를 실행 중인 컴포넌트가 지워지지 않도록 그래프의 자기 파괴 요청은 무시한다.
		void Dispatch(AITaskContext& context, const char* suffix)
		{
			GraphSystem::DispatchCustomEvent(context.scene, context.self, m_EventName + suffix, false, context.deltaTime);
		}

		std::string m_EventName;
		bool m_Entered = false;
		bool m_KeyReady = false;
	};
}

void GraphAITask::Register()
{
	(void)AIDecisionTypeRegistry::RegisterTask(TypeId, [](const AITaskDesc& desc) -> std::unique_ptr<AITask>
	{
		if (desc.key.empty()) return nullptr;
		return std::make_unique<GraphEventTask>(desc.key);
	});
}

void GraphAITask::Unregister()
{
	AIDecisionTypeRegistry::UnregisterTask(TypeId);
}

END
