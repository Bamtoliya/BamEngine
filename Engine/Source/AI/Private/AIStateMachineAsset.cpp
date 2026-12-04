#include "AIStateMachineAsset.h"
#include "AIBuiltinTasks.h"
#include "Logger.h"
#include "PakArchive.h"
#include "PlatformPath.h"
#include "ReflectionRegistry.h"
#include <archive/JsonArchive.h>
#include <reflection_archive/ReflectionArchiveAdapter.h>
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

	AIBlackboardValue MakeInitialValue(const AIBlackboardKeyDesc& desc)
	{
		switch (desc.type)
		{
		case EAIBlackboardType::Bool: return desc.boolValue;
		case EAIBlackboardType::Int: return desc.intValue;
		case EAIBlackboardType::Float: return desc.floatValue;
		case EAIBlackboardType::Vec3: return desc.vec3Value;
		case EAIBlackboardType::Entity: break;
		}
		return static_cast<entt::entity>(entt::null);
	}

	std::filesystem::path ResolveAssetPath(const std::string& filePath)
	{
		const auto path = Utf8ToPath(filePath);
		if (!PlatformPath::IsVirtualUri(path.wstring()))
		{
			const auto projectRelative = PlatformPath::ResolveProjectRelative(path);
			if (PakMountManager::Get().ExistsOrOnDisk(projectRelative))
				return projectRelative;
		}
		return PlatformPath::ResolveUri(path);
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

bool AIStateMachineAsset::SaveToFile(const std::string& filePath) const
{
	const auto& refl = ReflectionRegistry::Get();
	const auto* type = refl.GetRegistry().FindType<AIStateMachineAsset>();
	if (!type)
	{
		BAM_LOG(Error, "Engine", "AI", "Reflection type not found for AIStateMachineAsset.");
		return false;
	}
	const auto path = Utf8ToPath(filePath);
	const auto resolvedPath = PlatformPath::IsVirtualUri(filePath) ? PlatformPath::ResolveUri(path) : PlatformPath::ResolveProjectRelative(path);
	archive::JsonArchive ar;
	const auto writeRes = archive_reflection::WriteObject(ar, AssetArchiveKey, *type, reflection::ObjectView::From(*this), &refl.GetRegistry(), &refl.GetPropertyCodecs());
	if (!writeRes)
	{
		BAM_LOG(Error, "Engine", "AI", "AI state machine write failed: code={}, field={}", static_cast<int>(writeRes.Code), writeRes.Field);
		return false;
	}
	const auto saveRes = ar.SaveToFile(resolvedPath);
	if (!saveRes)
	{
		BAM_LOG(Error, "Engine", "AI", "AI state machine save failed: code={}, field={}, path={}", static_cast<int>(saveRes.Code), saveRes.Field, Unicode::WideToUtf8(resolvedPath.wstring()));
		return false;
	}
	return true;
}

bool AIStateMachineAsset::LoadFromFile(const std::string& filePath)
{
	const auto resolvedPath = ResolveAssetPath(filePath);
	archive::JsonArchive ar;
	const auto loadRes = PakMountManager::Get().LoadArchiveWithFallback(ar, resolvedPath);
	if (!loadRes)
	{
		BAM_LOG(Error, "Engine", "AI", "AI state machine load failed: code={}, field={}, reference='{}', resolved='{}'",
			static_cast<int>(loadRes.Code), loadRes.Field, filePath, Unicode::WideToUtf8(resolvedPath.wstring()));
		return false;
	}
	const auto& refl = ReflectionRegistry::Get();
	const auto* type = refl.GetRegistry().FindType<AIStateMachineAsset>();
	if (!type)
	{
		BAM_LOG(Error, "Engine", "AI", "Reflection type not found for AIStateMachineAsset.");
		return false;
	}
	// 실패 시 기존 내용을 보존하도록 임시 객체에 읽는다.
	AIStateMachineAsset temp;
	const auto readRes = archive_reflection::ReadObject(ar, AssetArchiveKey, *type, temp, &refl.GetRegistry(), &refl.GetPropertyCodecs());
	if (!readRes)
	{
		BAM_LOG(Error, "Engine", "AI", "AI state machine read failed: code={}, field={}, reference='{}'", static_cast<int>(readRes.Code), readRes.Field, filePath);
		return false;
	}
	*this = std::move(temp);
	return true;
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

	for (const AIBlackboardKeyDesc& key : blackboardKeys)
	{
		if (!blackboard.AddKey(key.name, MakeInitialValue(key)))
		{
			error = std::format("blackboard key '{}' is empty or duplicated", key.name);
			return nullptr;
		}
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
