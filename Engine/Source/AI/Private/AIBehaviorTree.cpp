#include "AIBehaviorTree.h"
#include "Logger.h"

namespace Engine
{
	AIBTNodeIndex AIBehaviorTree::AddSelector(AIBTNodeIndex parent, std::string name)
	{
		Node node;
		node.type = EAIBTNodeType::Selector;
		node.name = std::move(name);
		return AddNode(parent, std::move(node));
	}

	AIBTNodeIndex AIBehaviorTree::AddSequence(AIBTNodeIndex parent, std::string name)
	{
		Node node;
		node.type = EAIBTNodeType::Sequence;
		node.name = std::move(name);
		return AddNode(parent, std::move(node));
	}

	AIBTNodeIndex AIBehaviorTree::AddDecorator(AIBTNodeIndex parent, std::string name, std::unique_ptr<AICondition> condition, bool invert)
	{
		if (!condition)
		{
			BAM_LOG(Warn, "Engine", "AI", "Behavior tree decorator '{}' rejected: no condition.", name);
			return AIInvalidBTNode;
		}
		Node node;
		node.type = EAIBTNodeType::Decorator;
		node.name = std::move(name);
		node.condition = std::move(condition);
		node.invert = invert;
		return AddNode(parent, std::move(node));
	}

	AIBTNodeIndex AIBehaviorTree::AddTask(AIBTNodeIndex parent, std::string name, std::unique_ptr<AITask> task)
	{
		if (!task)
		{
			BAM_LOG(Warn, "Engine", "AI", "Behavior tree task '{}' rejected: no task.", name);
			return AIInvalidBTNode;
		}
		Node node;
		node.type = EAIBTNodeType::Task;
		node.name = std::move(name);
		node.task = std::move(task);
		return AddNode(parent, std::move(node));
	}

	AIBTNodeIndex AIBehaviorTree::AddNode(AIBTNodeIndex parent, Node node)
	{
		const bool validParent = parent == AIInvalidBTNode ? m_Nodes.empty() :
			IsValidNode(parent) && m_Nodes[parent].type != EAIBTNodeType::Task &&
			!(m_Nodes[parent].type == EAIBTNodeType::Decorator && !m_Nodes[parent].children.empty());
		if (!validParent)
		{
			BAM_LOG(Warn, "Engine", "AI", "Behavior tree node '{}' rejected: invalid parent {}.", node.name, parent);
			return AIInvalidBTNode;
		}

		const auto index = static_cast<AIBTNodeIndex>(m_Nodes.size());
		node.parent = parent;
		m_Nodes.push_back(std::move(node));
		if (parent != AIInvalidBTNode)
		{
			m_Nodes[parent].children.push_back(index);
		}
		return index;
	}

	EAITaskStatus AIBehaviorTree::Tick(AITaskContext& context)
	{
		++m_TickCount;
		if (m_Nodes.empty())
		{
			return EAITaskStatus::Failure;
		}

		const EAITaskStatus status = Visit(0, context);
		// 이번 경로에서 빠진 Running Task(위쪽 Decorator 실패 등)를 정리한다.
		if (m_RunningTask != AIInvalidBTNode && m_Nodes[m_RunningTask].lastVisitTick != m_TickCount)
		{
			AbortRunningTask(context);
		}
		return status;
	}

	void AIBehaviorTree::Stop(AITaskContext& context)
	{
		AbortRunningTask(context);
		// 다음 Tick에서 모든 Sequence가 "직전 Tick 미방문"으로 보여 처음부터 시작한다.
		++m_TickCount;
	}

	std::string_view AIBehaviorTree::GetNodeName(AIBTNodeIndex node) const
	{
		return IsValidNode(node) ? std::string_view(m_Nodes[node].name) : std::string_view();
	}

	AIBTNodeIndex AIBehaviorTree::GetParent(AIBTNodeIndex node) const
	{
		return IsValidNode(node) ? m_Nodes[node].parent : AIInvalidBTNode;
	}

	bool AIBehaviorTree::IsValidNode(AIBTNodeIndex node) const
	{
		return node >= 0 && static_cast<size_t>(node) < m_Nodes.size();
	}

	EAITaskStatus AIBehaviorTree::Visit(AIBTNodeIndex index, AITaskContext& context)
	{
		Node& node = m_Nodes[index];
		const bool visitedLastTick = node.lastVisitTick + 1 == m_TickCount;
		node.lastVisitTick = m_TickCount;

		switch (node.type)
		{
		case EAIBTNodeType::Selector:
			for (const AIBTNodeIndex child : node.children)
			{
				if (const EAITaskStatus status = Visit(child, context); status != EAITaskStatus::Failure)
				{
					return status;
				}
			}
			return EAITaskStatus::Failure;

		case EAIBTNodeType::Sequence:
			if (!visitedLastTick)
			{
				node.sequenceIndex = 0;
			}
			while (node.sequenceIndex < node.children.size())
			{
				const EAITaskStatus status = Visit(node.children[node.sequenceIndex], context);
				if (status == EAITaskStatus::Running)
				{
					return status;
				}
				if (status == EAITaskStatus::Failure)
				{
					node.sequenceIndex = 0;
					return status;
				}
				++node.sequenceIndex;
			}
			node.sequenceIndex = 0;
			return EAITaskStatus::Success;

		case EAIBTNodeType::Decorator:
			if (node.condition->Evaluate(context) == node.invert)
			{
				return EAITaskStatus::Failure;
			}
			return node.children.empty() ? EAITaskStatus::Success : Visit(node.children.front(), context);

		case EAIBTNodeType::Task:
			return VisitTask(index, context);
		}
		return EAITaskStatus::Failure;
	}

	EAITaskStatus AIBehaviorTree::VisitTask(AIBTNodeIndex index, AITaskContext& context)
	{
		AITask& task = *m_Nodes[index].task;
		if (m_RunningTask != index)
		{
			// 새 Task의 Enter가 이동 명령 등을 걸기 전에 이전 Task의 부작용을 먼저 되돌린다.
			AbortRunningTask(context);
			task.Enter(context);
			m_RunningTask = index;
		}

		const EAITaskStatus status = task.Tick(context);
		if (status != EAITaskStatus::Running)
		{
			task.Exit(context);
			m_RunningTask = AIInvalidBTNode;
		}
		return status;
	}

	void AIBehaviorTree::AbortRunningTask(AITaskContext& context)
	{
		if (m_RunningTask != AIInvalidBTNode)
		{
			const AIBTNodeIndex running = m_RunningTask;
			m_RunningTask = AIInvalidBTNode;
			m_Nodes[running].task->Abort(context);
		}
	}
}
