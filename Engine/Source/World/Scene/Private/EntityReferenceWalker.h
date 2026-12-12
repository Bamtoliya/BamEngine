#pragma once

#include "Macro.h"
#include "SceneEntityReference.h"
#include <entt/entity/entity.hpp>
#include <functional>
#include <reflection/ObjectView.h>
#include <reflection/Registry.h>
#include <reflection/TypeInfo.h>

BEGIN(Engine)

// 리플렉션 객체 안의 엔티티 참조 칸(entt::entity, SceneEntityReference)을 최상위 프로퍼티, 중첩 구조체, vector·배열 요소까지 찾는다.
// visitor는 칸의 값 사본과 쓸 수 있는지(writable)를 받고, 값을 바꿨으면 true를 돌려준다. writable일 때만 다시 써 넣는다.
// shortcut: map·set·optional·포인터 안과 기반 클래스(Bases) 프로퍼티, 읽기 전용 객체의 중첩 칸은 보지 않는다. 그런 곳에 참조를 두는 컴포넌트가 생기면 확장한다.
using EntityHandleVisitor = std::function<bool(entt::entity& value, bool writable)>;
using SceneEntityReferenceVisitor = std::function<bool(SceneEntityReference& value, bool writable)>;

void ForEachEntityReference(const reflection::Registry& registry, const reflection::TypeInfo& type, const reflection::ObjectView& object,
    const EntityHandleVisitor& onHandle, const SceneEntityReferenceVisitor& onReference);

END
