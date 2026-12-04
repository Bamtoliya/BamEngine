#pragma once

#include "Engine_Includes.h"
#include "ReflectionMacro.h"
#include "AIBehaviorTree.h"
#include "AIStateMachineAsset.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

BEGIN(Engine)

// Behavior Tree 노드. 부모는 이름으로 참조하며 목록에서 자식보다 앞에 있어야 한다.
// 같은 부모의 자식 순서(우선순위)는 목록 순서다. type이 쓰는 필드: Decorator는 condition·invert, Task는 task.
STRUCT()
struct ENGINE_API AIBTNodeDesc
{
	REFLECT_BODY()

	PROPERTY(EDITABLE)
	std::string name;

	PROPERTY(EDITABLE)
	EAIBTNodeType type = EAIBTNodeType::Selector;

	// 비어 있으면 루트다(하나만 허용, 목록의 첫 노드).
	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::string parent;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	bool invert = false;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	AIConditionDesc condition;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	AITaskDesc task;

	// AI 그래프 편집기의 노드 위치. 실행에는 쓰지 않는다.
	PROPERTY(EDITABLE, ALLOW_MISSING)
	vec2 editorPosition = vec2(0.0f);
};

// Behavior Tree 에셋(.bamaibt.json). Task·Condition 타입과 Blackboard 키 정의는 상태 머신 에셋과 같다.
CLASS()
class ENGINE_API AIBehaviorTreeAsset
{
	REFLECT_BODY()

public:
	static constexpr int32 CurrentSchemaVersion = 1;
	static constexpr const char* ArchiveKey = "AIBehaviorTree";
	static constexpr const char* FileExtension = ".bamaibt.json";

	PROPERTY(EDITABLE)
	int32 schemaVersion = CurrentSchemaVersion;

	PROPERTY(EDITABLE, ALLOW_MISSING)
	std::vector<AIBlackboardKeyDesc> blackboardKeys;

	PROPERTY(EDITABLE)
	std::vector<AIBTNodeDesc> nodes;

	bool SaveToFile(const std::string& filePath) const;
	bool LoadFromFile(const std::string& filePath);

	// 정의된 키를 blackboard에 추가하고 런타임 트리를 만든다. 지원하지 않는 schemaVersion, 빈·중복 노드 이름,
	// 루트가 첫 노드가 아니거나 둘 이상, 앞에 없는 부모, 자식을 가질 수 없는 부모(Task, 자식이 있는 Decorator),
	// 알 수 없는 Task/Condition 타입과 잘못된 매개변수는 실패이며 error에 원인을 남긴다.
	[[nodiscard]] std::unique_ptr<AIBehaviorTree> Instantiate(AIBlackboard& blackboard, std::string& error) const;
};

// decisionAssetPath가 Behavior Tree 에셋인지 확장자로 판단한다(대소문자 무시). 아니면 상태 머신 에셋으로 읽는다.
ENGINE_API bool IsAIBehaviorTreeAssetPath(std::string_view path);

END
