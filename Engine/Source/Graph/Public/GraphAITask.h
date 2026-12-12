#pragma once

#include "Engine_API.h"
#include "Macro.h"
#include "Types.h"

BEGIN(Engine)

// AI Task를 엔티티의 로직 그래프(GraphBindingComponent)로 작성하는 연결(AIDecisionPlan B5).
// Task 종류 "GraphEvent"(AITaskDesc::key = 이벤트 이름)는 그래프에 사용자 이벤트를 보낸다:
//   "<이름>.Enter" 시작 시 한 번, "<이름>.Tick" 그다음 Tick마다, "<이름>.Abort" 실행 중 중단될 때.
// 그래프는 AI.FinishTask 노드로 결과를 알린다. 결과는 Blackboard Int 키 GraphTaskResultKey(0 실행 중, 1 성공, 2 실패)에 담긴다.
// Graph → AI 의존 방향을 지키기 위해 GraphSystem이 초기화될 때 AIDecisionTypeRegistry에 등록하고 해제할 때 지운다.
namespace GraphAITask
{
	inline constexpr const char* TypeId = "GraphEvent";
	inline constexpr const char* GraphTaskResultKey = "GraphTaskResult";
	enum class EResultCode : int32 { Running = 0, Success = 1, Failure = 2 };

	ENGINE_API void Register();
	ENGINE_API void Unregister();
}

END
