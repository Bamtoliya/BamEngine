#include "AIBehaviorTreeAsset.h"
#include "AIDecisionAssetIO.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <unordered_map>

BEGIN(Engine)

bool AIBehaviorTreeAsset::SaveToFile(const std::string& filePath) const
{
	return AIDecisionAssetIO::Save(*this, ArchiveKey, filePath);
}

bool AIBehaviorTreeAsset::LoadFromFile(const std::string& filePath)
{
	return AIDecisionAssetIO::Load(*this, ArchiveKey, filePath);
}

std::unique_ptr<AIBehaviorTree> AIBehaviorTreeAsset::Instantiate(AIBlackboard& blackboard, std::string& error) const
{
	if (schemaVersion < 1 || schemaVersion > CurrentSchemaVersion)
	{
		error = std::format("unsupported schemaVersion {}", schemaVersion);
		return nullptr;
	}
	if (nodes.empty() || !nodes.front().parent.empty())
	{
		error = "the first node must be the root (empty parent)";
		return nullptr;
	}
	if (!AIDecisionAssetIO::AddBlackboardKeys(blackboardKeys, blackboard, error))
	{
		return nullptr;
	}

	auto tree = std::make_unique<AIBehaviorTree>();
	std::unordered_map<std::string, AIBTNodeIndex> indices;
	for (const AIBTNodeDesc& desc : nodes)
	{
		if (desc.name.empty() || indices.contains(desc.name))
		{
			error = std::format("node name '{}' is empty or duplicated", desc.name);
			return nullptr;
		}
		AIBTNodeIndex parent = AIInvalidBTNode;
		if (!desc.parent.empty())
		{
			const auto found = indices.find(desc.parent);
			if (found == indices.end())
			{
				error = std::format("node '{}': parent '{}' must be listed before it", desc.name, desc.parent);
				return nullptr;
			}
			parent = found->second;
		}
		else if (!indices.empty())
		{
			error = std::format("node '{}': only one root is allowed", desc.name);
			return nullptr;
		}

		AIBTNodeIndex index = AIInvalidBTNode;
		switch (desc.type)
		{
		case EAIBTNodeType::Selector: index = tree->AddSelector(parent, desc.name); break;
		case EAIBTNodeType::Sequence: index = tree->AddSequence(parent, desc.name); break;
		case EAIBTNodeType::Decorator:
		{
			auto condition = AIDecisionTypeRegistry::CreateCondition(desc.condition);
			if (!condition)
			{
				error = std::format("node '{}': condition '{}' is unknown or has invalid parameters", desc.name, desc.condition.type);
				return nullptr;
			}
			index = tree->AddDecorator(parent, desc.name, std::move(condition), desc.invert);
			break;
		}
		case EAIBTNodeType::Task:
		{
			auto task = AIDecisionTypeRegistry::CreateTask(desc.task);
			if (!task)
			{
				error = std::format("node '{}': task '{}' is unknown or has invalid parameters", desc.name, desc.task.type);
				return nullptr;
			}
			index = tree->AddTask(parent, desc.name, std::move(task));
			break;
		}
		}
		if (index == AIInvalidBTNode)
		{
			error = std::format("node '{}' cannot be added under '{}' (a task has no children, a decorator has one)", desc.name, desc.parent);
			return nullptr;
		}
		indices.emplace(desc.name, index);
	}
	return tree;
}

bool IsAIBehaviorTreeAssetPath(std::string_view path)
{
	const std::string_view extension = AIBehaviorTreeAsset::FileExtension;
	return path.size() >= extension.size() && std::equal(extension.begin(), extension.end(), path.end() - extension.size(),
		[](char a, char b) { return a == std::tolower(static_cast<unsigned char>(b)); });
}

END
