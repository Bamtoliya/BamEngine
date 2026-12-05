#pragma once

#include "Engine_Includes.h"
#include "ReflectionMacro.h"
#include "AIBlackboard.h"
#include "AIBuiltinConditions.h"
#include "AIStateMachine.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

BEGIN(Engine)

// Blackboard 키 정의. type에 맞는 기본값 필드만 쓴다. Entity 키는 항상 빈 값(entt::null)으로 시작한다.
STRUCT()
struct ENGINE_API AIBlackboardKeyDesc
{
	REFLECT_BODY()

	PROPERTY(EDITABLE)
	std::string name;

	PROPERTY(EDITABLE)
	EAIBlackboardType type = EAIBlackboardType::Bool;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	bool boolValue = false;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	int32 intValue = 0;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	f32 floatValue = 0.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	vec3 vec3Value = vec3(0.0f);
};

STRUCT()
struct ENGINE_API AIWaypointDesc
{
	REFLECT_BODY()

	PROPERTY(EDITABLE)
	vec3 position = vec3(0.0f);
};

// Task 공용 매개변수. type이 쓰는 필드를 정한다.
//   "MoveTo": key, repathDistance / "Wait": duration / "Patrol": waypoints(월드 좌표) / 빈 문자열: Task 없는 대기 상태
STRUCT()
struct ENGINE_API AITaskDesc
{
	REFLECT_BODY()

	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::string type;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::string key;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	f32 duration = 0.0f;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	f32 repathDistance = 0.5f;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::vector<AIWaypointDesc> waypoints;
};

// Condition 공용 매개변수.
//   "HasEntity": key, expected / "BoolKey": key, expected / "DistanceToKey": key, compare, distance
STRUCT()
struct ENGINE_API AIConditionDesc
{
	REFLECT_BODY()

	PROPERTY(EDITABLE)
	std::string type;

	PROPERTY(EDITABLE)
	std::string key;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	bool expected = true;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	EAIDistanceCompare compare = EAIDistanceCompare::Less;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	f32 distance = 0.0f;
};

STRUCT()
struct ENGINE_API AIStateDesc
{
	REFLECT_BODY()

	PROPERTY(EDITABLE)
	std::string name;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	AITaskDesc task;

	// AI 그래프 편집기의 노드 위치. 실행에는 쓰지 않는다.
	PROPERTY(EDITABLE, ALLOW_MISSING)
	vec2 editorPosition = vec2(0.0f);
};

// 상태는 이름으로 참조한다. from이 "*"이면 Any 전환이다.
STRUCT()
struct ENGINE_API AITransitionDesc
{
	REFLECT_BODY()

	PROPERTY(EDITABLE)
	std::string from;

	PROPERTY(EDITABLE)
	std::string to;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	int32 priority = 0;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	EAITransitionResult requiredResult = EAITransitionResult::Any;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::vector<AIConditionDesc> conditions;
};

// 상태 머신 에셋(.bamaifsm.json). 엔티티마다 Instantiate로 런타임 인스턴스를 만든다.
CLASS()
class ENGINE_API AIStateMachineAsset
{
	REFLECT_BODY()

public:
	static constexpr int32 CurrentSchemaVersion = 1;
	static constexpr const char* AnyStateName = "*";

	PROPERTY(EDITABLE)
	int32 schemaVersion = CurrentSchemaVersion;

	// 비어 있으면 첫 번째 상태에서 시작한다.
	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::string initialState;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::vector<AIBlackboardKeyDesc> blackboardKeys;

	PROPERTY(EDITABLE)
	std::vector<AIStateDesc> states;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::vector<AITransitionDesc> transitions;

	bool SaveToFile(const std::string& filePath) const;
	bool LoadFromFile(const std::string& filePath);

	// 정의된 키를 blackboard에 추가하고 런타임 상태 머신을 만든다.
	// 지원하지 않는 schemaVersion, 알 수 없는 Task/Condition 타입, 잘못된 매개변수, 없는 상태 이름, 중복 이름·키는 실패이며 error에 원인을 남긴다.
	[[nodiscard]] std::unique_ptr<AIStateMachine> Instantiate(AIBlackboard& blackboard, std::string& error) const;
};

// Task·Condition 타입 ID → 생성 함수. 내장 타입은 처음 사용할 때 등록된다.
// 게임 모듈은 자신의 타입을 등록하고, 모듈을 내리기 전에 Unregister해야 한다(생성 함수가 모듈 코드를 가리키므로).
// 생성 함수는 매개변수가 잘못되면 nullptr를 반환한다. 메인 스레드 전용.
class ENGINE_API AIDecisionTypeRegistry
{
public:
	using TaskFactory = std::function<std::unique_ptr<AITask>(const AITaskDesc&)>;
	using ConditionFactory = std::function<std::unique_ptr<AICondition>(const AIConditionDesc&)>;

	static bool RegisterTask(const std::string& type, TaskFactory factory);
	static bool RegisterCondition(const std::string& type, ConditionFactory factory);
	static void UnregisterTask(const std::string& type);
	static void UnregisterCondition(const std::string& type);

	[[nodiscard]] static std::unique_ptr<AITask> CreateTask(const AITaskDesc& desc);
	[[nodiscard]] static std::unique_ptr<AICondition> CreateCondition(const AIConditionDesc& desc);

	// 등록된 타입 ID(이름순). 편집기의 타입 선택 목록에 쓴다.
	[[nodiscard]] static std::vector<std::string> GetTaskTypes();
	[[nodiscard]] static std::vector<std::string> GetConditionTypes();
};

END
