#pragma once

#include "AITask.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Engine
{
	using AIBTNodeIndex = int32;
	inline constexpr AIBTNodeIndex AIInvalidBTNode = -1;

	ENUM()
	enum class EAIBTNodeType : uint8 { Selector, Sequence, Decorator, Task };

	// 엔티티별 Behavior Tree 인스턴스(코드 정의). 노드는 추가 순서가 자식 우선순위다.
	// Tick마다 루트부터 다시 평가한다.
	// - Selector: 자식을 앞에서부터 평가해 Failure가 아닌 첫 결과를 반환한다.
	// - Sequence: 기억한 진행 위치부터 평가한다. Success면 다음 자식, Failure·완료면 처음으로 되돌린다.
	//   직전 Tick에 방문되지 않은 Sequence(더 높은 분기가 선택된 경우 등)는 처음부터 시작한다.
	// - Decorator: 조건(invert 가능)이 참일 때만 자식을 평가한다. 자식이 없으면 조건 결과를 Success/Failure로 반환한다.
	//   매 Tick 경로 위에서 다시 평가되므로, 실행 중에도 유지돼야 하는 조건은 Task를 Decorator로 감싼다.
	// - Task: Running Task는 하나뿐이다. 이번 경로가 다른 Task에 닿으면 이전 Task를 먼저 Abort하고 새 Task를 Enter한다.
	//   경로에서 빠진 Running Task는 Tick 끝에 Abort한다. 끝난 Task는 Exit하며, 다음에 방문하면 다시 Enter한다.
	// 파괴 전에 Stop()으로 실행 중 Task를 정리해야 한다.
	class ENGINE_API AIBehaviorTree
	{
	public:
		AIBehaviorTree() = default;
		AIBehaviorTree(const AIBehaviorTree&) = delete;
		AIBehaviorTree& operator=(const AIBehaviorTree&) = delete;
		AIBehaviorTree(AIBehaviorTree&&) = default;
		AIBehaviorTree& operator=(AIBehaviorTree&&) = default;

		// parent가 AIInvalidBTNode이면 루트다(하나만 허용). 잘못된 부모·두 번째 루트·Decorator의 두 번째 자식·null 인자는 AIInvalidBTNode.
		AIBTNodeIndex AddSelector(AIBTNodeIndex parent, std::string name);
		AIBTNodeIndex AddSequence(AIBTNodeIndex parent, std::string name);
		AIBTNodeIndex AddDecorator(AIBTNodeIndex parent, std::string name, std::unique_ptr<AICondition> condition, bool invert = false);
		AIBTNodeIndex AddTask(AIBTNodeIndex parent, std::string name, std::unique_ptr<AITask> task);

		// 루트 결과를 반환한다. 노드가 없으면 Failure다.
		EAITaskStatus Tick(AITaskContext& context);
		void Stop(AITaskContext& context);

		[[nodiscard]] AIBTNodeIndex GetRunningTask() const { return m_RunningTask; }
		[[nodiscard]] std::string_view GetNodeName(AIBTNodeIndex node) const;
		// 루트는 AIInvalidBTNode를 반환한다. 실행 경로 표시(인스펙터·그래프 편집기)에 쓴다.
		[[nodiscard]] AIBTNodeIndex GetParent(AIBTNodeIndex node) const;

	private:
		struct Node
		{
			EAIBTNodeType type = EAIBTNodeType::Task;
			std::string name;
			AIBTNodeIndex parent = AIInvalidBTNode;
			std::vector<AIBTNodeIndex> children;
			std::unique_ptr<AICondition> condition;
			std::unique_ptr<AITask> task;
			bool invert = false;
			size_t sequenceIndex = 0;
			uint64 lastVisitTick = 0;
		};

		AIBTNodeIndex AddNode(AIBTNodeIndex parent, Node node);
		[[nodiscard]] bool IsValidNode(AIBTNodeIndex node) const;
		EAITaskStatus Visit(AIBTNodeIndex node, AITaskContext& context);
		EAITaskStatus VisitTask(AIBTNodeIndex node, AITaskContext& context);
		void AbortRunningTask(AITaskContext& context);

		std::vector<Node> m_Nodes; // 0번이 루트
		AIBTNodeIndex m_RunningTask = AIInvalidBTNode;
		uint64 m_TickCount = 0;
	};
}
