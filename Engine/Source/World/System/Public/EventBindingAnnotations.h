#pragma once

#include <reflection/Annotations.h>

// FUNCTION(...) 안에서 쓴다. 이 함수가 이벤트 바인딩의 대상 목록에 나타난다.
// 조건: 자유 함수·정적 함수, 인자 없음. 이벤트가 일어난 씬과 엔티티는 EventBindingSystem::GetCurrentScene/Self/Other로 읽는다.
#define EVENT_CALLABLE(id) META("Event.Callable", true), META("Event.Id", id)
