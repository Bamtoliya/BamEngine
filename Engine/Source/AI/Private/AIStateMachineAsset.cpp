#include "AIStateMachineAsset.h"
#include "AIBuiltinTasks.h"
#include "AIDecisionAssetIO.h"
#include <algorithm>
#include <format>
#include <unordered_map>

BEGIN(Engine)

namespace
{
	constexpr const char* AssetArchiveKey = "AIStateMachine";

	struct DecisionFactories
	{
		std::unordered_map<std::string, AIDecisionTypeRegistry::TaskFactory> tasks;
		std::unordered_map<std::string, AIDecisionTypeRegistry::ConditionFactory> conditions;
	};

	DecisionFactories& GetFactories()
	{
		static DecisionFactories factories = []
		{
			DecisionFactories built;
			built.tasks["MoveTo"] = [](const AITaskDesc& desc) -> std::unique_ptr<AITask>
			{
				if (desc.key.empty() || desc.repathDistance < 0.0f) return nullptr;
				return std::make_unique<AIMoveToTask>(desc.key, desc.repathDistance);
			};
			built.tasks["Wait"] = [](const AITaskDesc& desc) -> std::unique_ptr<AITask>
			{
				if (desc.duration < 0.0f) return nullptr;
				return std::make_unique<AIWaitTask>(desc.duration);
			};
			built.tasks["Patrol"] = [](const AITaskDesc& desc) -> std::unique_ptr<AITask>
			{
				if (desc.waypoints.empty()) return nullptr;
				std::vector<vec3> points;
				points.reserve(desc.waypoints.size());
				for (const AIWaypointDesc& waypoint : desc.waypoints) points.push_back(waypoint.position);
				return std::make_unique<AIPatrolTask>(std::move(points));
			};
			built.conditions["HasEntity"] = [](const AIConditionDesc& desc) -> std::unique_ptr<AICondition>
			{
				if (desc.key.empty()) return nullptr;
				return std::make_unique<AIHasEntityCondition>(desc.key, desc.expected);
			};
			built.conditions["BoolKey"] = [](const AIConditionDesc& desc) -> std::unique_ptr<AICondition>
			{
				if (desc.key.empty()) return nullptr;
				return std::make_unique<AIBoolKeyCondition>(desc.key, desc.expected);
			};
			built.conditions["DistanceToKey"] = [](const AIConditionDesc& desc) -> std::unique_ptr<AICondition>
			{
				if (desc.key.empty() || desc.distance < 0.0f) return nullptr;
				return std::make_unique<AIDistanceToKeyCondition>(desc.key, desc.compare, desc.distance);
			};
			return built;
		}();
		return factories;
	}
}

bool AIDecisionTypeRegistry::RegisterTask(const std::string& type, TaskFactory factory)
{
	if (type.empty() || !factory) return false;
	return GetFactories().tasks.try_emplace(type, std::move(factory)).second;
}

bool AIDecisionTypeRegistry::RegisterCondition(const std::string& type, ConditionFactory factory)
{
	if (type.empty() || !factory) return false;
	return GetFactories().conditions.try_emplace(type, std::move(factory)).second;
}

void AIDecisionTypeRegistry::UnregisterTask(const std::string& type)
{
	GetFactories().tasks.erase(type);
}

void AIDecisionTypeRegistry::UnregisterCondition(const std::string& type)
{
	GetFactories().conditions.erase(type);
}

std::unique_ptr<AITask> AIDecisionTypeRegistry::CreateTask(const AITaskDesc& desc)
{
	const auto& tasks = GetFactories().tasks;
	const auto found = tasks.find(desc.type);
	return found != tasks.end() ? found->second(desc) : nullptr;
}

std::unique_ptr<AICondition> AIDecisionTypeRegistry::CreateCondition(const AIConditionDesc& desc)
{
	const auto& conditions = GetFactories().conditions;
	const auto found = conditions.find(desc.type);
	return found != conditions.end() ? found->second(desc) : nullptr;
}

namespace
{
	template<class TMap>
	std::vector<std::string> SortedAIDecisionTypes(const TMap& map)
	{
		std::vector<std::string> keys;
		keys.reserve(map.size());
		for (const auto& [key, factory] : map) keys.push_back(key);
		std::ranges::sort(keys);
		return keys;
	}
}

std::vector<std::string> AIDecisionTypeRegistry::GetTaskTypes()
{
	return SortedAIDecisionTypes(GetFactories().tasks);
}

std::vector<std::string> AIDecisionTypeRegistry::GetConditionTypes()
{
	return SortedAIDecisionTypes(GetFactories().conditions);
}

bool AIStateMachineAsset::SaveToFile(const std::string& filePath) const
{
	return AIDecisionAssetIO::Save(*this, AssetArchiveKey, filePath);
}

bool AIStateMachineAsset::LoadFromFile(const std::string& filePath)
{
	return AIDecisionAssetIO::Load(*this, AssetArchiveKey, filePath);
}

std::unique_ptr<AIStateMachine> AIStateMachineAsset::Instantiate(AIBlackboard& blackboard, std::string& error) const
{
	if (schemaVersion < 1 || schemaVersion > CurrentSchemaVersion)
	{
		error = std::format("unsupported schemaVersion {}", schemaVersion);
		return nullptr;
	}
	if (states.empty())
	{
		error = "no states";
		return nullptr;
	}

	if (!AIDecisionAssetIO::AddBlackboardKeys(blackboardKeys, blackboard, error))
	{
		return nullptr;
	}

	auto machine = std::make_unique<AIStateMachine>();
	std::unordered_map<std::string, AIStateIndex> stateIndices;
	for (const AIStateDesc& state : states)
	{
		if (state.name.empty() || state.name == AnyStateName || stateIndices.contains(state.name))
		{
			error = std::format("state name '{}' is empty, reserved or duplicated", state.name);
			return nullptr;
		}
		std::unique_ptr<AITask> task;
		if (!state.task.type.empty())
		{
			task = AIDecisionTypeRegistry::CreateTask(state.task);
			if (!task)
			{
				error = std::format("state '{}': task '{}' is unknown or has invalid parameters", state.name, state.task.type);
				return nullptr;
			}
		}
		stateIndices.emplace(state.name, machine->AddState(state.name, std::move(task)));
	}

	if (!initialState.empty())
	{
		const auto found = stateIndices.find(initialState);
		if (found == stateIndices.end())
		{
			error = std::format("initial state '{}' not found", initialState);
			return nullptr;
		}
		machine->SetInitialState(found->second);
	}

	for (const AITransitionDesc& desc : transitions)
	{
		AIStateTransition transition;
		const auto from = stateIndices.find(desc.from);
		const auto to = stateIndices.find(desc.to);
		if ((desc.from != AnyStateName && from == stateIndices.end()) || to == stateIndices.end())
		{
			error = std::format("transition '{}' -> '{}' references an unknown state", desc.from, desc.to);
			return nullptr;
		}
		transition.from = desc.from == AnyStateName ? AIAnyState : from->second;
		transition.to = to->second;
		transition.priority = desc.priority;
		transition.requiredResult = desc.requiredResult;
		for (const AIConditionDesc& conditionDesc : desc.conditions)
		{
			auto condition = AIDecisionTypeRegistry::CreateCondition(conditionDesc);
			if (!condition)
			{
				error = std::format("transition '{}' -> '{}': condition '{}' is unknown or has invalid parameters", desc.from, desc.to, conditionDesc.type);
				return nullptr;
			}
			transition.conditions.push_back(std::move(condition));
		}
		machine->AddTransition(std::move(transition));
	}
	return machine;
}

END
