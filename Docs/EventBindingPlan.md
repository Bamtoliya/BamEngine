# 이벤트 바인딩 설계 (인스펙터에서 이벤트에 동작 연결)

2026-12-01 기준 설계 초안. **코드는 아직 작성하지 않았다.** 아래 "현재 구조"는 정적으로 읽은 결과이며 빌드·실행으로 확인하지 않았다.

## 목표

버튼 클릭, 트리거 Enter·Stay·Exit처럼 이벤트를 내는 요소에, 에디터 인스펙터에서 호출할 동작을 고르고 연결한다. 동작의 종류는 세 가지다.

1. **함수**: 게임·엔진 모듈이 노출한 함수(예: 스테이지 재시작).
2. **Native Script 메서드**: 같은 엔티티의 `NativeScriptComponent`가 붙인 스크립트의 메서드.
3. **그래프**: 같은 엔티티의 `GraphBindingComponent`가 가진 그래프의 이벤트 진입점.

동작을 고르는 방식(함수와 메서드 목록)은 **리플렉션**을 쓴다(2026-12-01 결정).

## 현재 구조 (조사 결과)

| 항목 | 사실 | 위치 |
|---|---|---|
| 트리거 이벤트 분배 | `DispatchTriggerEvents`가 엔티티마다 ① `TriggerCallbackComponent`의 `std::function`, ② `NativeScriptSystem::DispatchTrigger`(가상 함수 `OnTriggerEnter/Stay/Exit`), ③ `GraphSystem::DispatchTriggerEvent`(`Event.OnTriggerEnter` 등 노드), 그다음 전역 콜백을 부른다 | `PhysicsSystem.cpp:1952` |
| 충돌 이벤트 | 같은 모양의 `DispatchCollisionEvents`가 `CollisionCallbackComponent`를 부른다 | `PhysicsSystem.cpp:2002` |
| UI 이벤트 | `RuntimeUIInput`이 씬 레지스트리 컨텍스트에 프레임마다 `UIPointerEvent`(Click, Enter, Exit, Down, Up, ValueChanged, Cancel)를 쌓고, 소비자는 `GetRuntimeUIPointerEvents(scene)`를 폴링한다. 다음 `Update`가 시작될 때 비운다 | `RuntimeUIInput.cpp:23`, `:43` |
| 버튼 컴포넌트 | `interactable`과 색상 네 개뿐이며 동작을 가리키는 필드가 없다 | `UIButtonComponent.h` |
| 리플렉션 동적 호출 | `FunctionInfo::InvokeDynamicWithoutObject(span<any>)`는 **자유 함수와 정적 함수**만 지원한다. 인자는 스칼라(포인터와 enum 포함)·수치 `std::array`·`std::string`이고 참조 인자는 안 된다. 그래프 실행기가 이 경로를 쓴다 | `FunctionInfo.h:152`, `GraphExecutorValues.cpp:109` |
| 멤버 함수 호출 | `Invoke<Owner, Args...>`는 인자 타입을 컴파일 시점에 알아야 한다. 타입을 지운 동적 멤버 호출은 **없다** | `FunctionInfo.h:182` |
| 그래프 함수 노출 | `GRAPH_CALLABLE(id)` 메타데이터가 붙은 함수가 노드가 된다. 별도 모듈은 헤더를 `reflection_generate`에 넣고 생성된 등록 함수를 호출해야 한다 | `GraphAnnotations.h:8`, `GraphReflection.md` 102~105행 |
| 타임라인 태그 이벤트 | 그래프의 `Event.OnActionTimelineEvent`는 같은 엔티티에서 대소문자까지 일치하는 태그가 발행될 때 실행된다. 태그를 받아 그래프를 깨우는 선례다 | `GraphExecution.md` 98행 |
| 인스펙터의 목록 선택 | 속성별로 특별 처리한 그리기 분기가 있다. `NativeScriptComponent::scriptTypeId`는 `NativeScriptRegistry::GetRegisteredIds()`로 콤보를 그린다 | `ReflectionPropertyDrawer.cpp:2076` |
| 스크립트 레지스트리 | `NativeScriptRegistry`는 id → 팩토리만 가지며 리플렉션 타입 정보와의 연결은 없다 | `NativeScriptRegistry.h:27` |

## 설계

### 데이터

```
EventBindingComponent            // 엔티티에 붙는 컴포넌트(리플렉션 등록, 직렬화)
  bindings: [ EventBinding ]

EventBinding
  event   : string   // "UI.Click", "Trigger.Enter", "Trigger.Stay", "Trigger.Exit", "Collision.Enter" ...
  kind    : enum     // Function | Script | Graph
  target  : string   // Function: 함수 id, Script: 메서드 이름, Graph: 이벤트 태그
  enabled : bool
```

- 대상은 **이름 문자열**로 저장하고 호출 시점에 찾는다. 모듈 DLL이 언로드되면 이름 조회가 실패할 뿐 댕글링 포인터가 남지 않는다(`ScopedActiveModule`/`UnregisterModule` 경로에 맡긴다). 프리팹에서도 엔티티 참조가 없어 안전하다.
- 첫 단계의 범위는 **같은 엔티티**의 스크립트와 그래프로 제한한다.

### 분배

```
이벤트 소스 (Dispatch만 호출)            EventBindingSystem::Dispatch(scene, self, other, eventName)
 ├ PhysicsSystem::DispatchTriggerEvents   ──►  self의 EventBindingComponent에서 event가 일치하는 항목마다
 ├ PhysicsSystem::DispatchCollisionEvents        ├ Function → 리플렉션 자유 함수를 동적 호출
 └ UI 클릭 폴링(EventBindingSystem::OnUpdate)    ├ Script   → 스크립트 인스턴스의 반사된 멤버 함수를 동적 호출
                                                 └ Graph    → GraphSystem에 태그 이벤트 전달
```

- 소스는 대상 종류를 모른다. 새 이벤트 소스는 `Dispatch` 한 줄을 더하면 된다.
- 트리거는 위 ①②③과 같은 지점에 네 번째 항목으로 넣는다. 기존 세 경로는 바꾸지 않아 중복 호출이 생기지 않는다. 바인딩은 인스펙터에서 지정한 것만 실행한다.
- UI는 `OnUpdate`에서 활성 씬마다 `GetRuntimeUIPointerEvents`를 한 번씩 읽는다. 고정 갱신에서 읽으면 같은 이벤트를 여러 번 처리할 수 있으므로 쓰지 않는다.

### 함수 대상 (리플렉션)

- 호출 가능 함수에 새 메타데이터(가칭 `EVENT_CALLABLE("Stage.Restart")`)를 붙인다. `GRAPH_CALLABLE`과 분리해서 그래프 노드 목록이 오염되지 않게 한다.
- 인스펙터 목록은 리플렉션 레지스트리의 자유 함수 중 이 메타데이터를 가진 것만 보여준다(`Registry::GetFreeFunctions`).
- 함수 인자는 **컨텍스트 인자만** 허용한다. `Scene*`, 이벤트를 받은 엔티티 `entt::entity self`, 상대 `entt::entity other`. 이들은 모두 스칼라라서 현재 동적 호출 규칙(`std::is_scalar_v`)을 만족한다. 인스펙터에서 입력하는 상수 인자는 후속 범위다.
- 이 방식이 새 `ActionRegistry`를 대체한다. 이름 등록 레지스트리를 따로 만들지 않는다.

### Native Script 대상 (리플렉션)

현재 막힌 부분이 두 가지다.
1. **동적 멤버 호출이 없다.** `FunctionInfo`에 객체 포인터를 받는 타입 소거 호출(`InvokeDynamic(void* object, span<const any>)`)을 추가해야 한다. 자유 함수용 `DynamicFreeBinding`과 같은 방식으로 멤버 함수 포인터에 대해 생성한다. 이는 **리플렉션 라이브러리(`Projects/Reflection`)의 변경**이다.
2. **스크립트 id와 리플렉션 타입의 연결이 없다.** `NativeScriptRegistry`는 id → 팩토리만 안다. 등록 시 반사된 타입 이름을 함께 받거나 id를 타입 이름으로 고정해야 한다. 또 `ScriptableEntity` 파생 클래스를 코드 생성기가 처리하는지(가상 소멸자가 있는 일반 클래스) 아직 확인하지 못했다.

두 가지가 해결될 때까지 이 대상은 구현하지 않는다. 막히는 경우의 대안은 스크립트가 `OnCreate`에서 이름을 직접 등록하는 방식이지만, 이번에는 리플렉션으로 정했으므로 코드 생성기 확인 결과에 따라 다시 판단한다.

### 그래프 대상

- 그래프에 `Event.OnCustomEvent`(가칭, 태그를 문자열로 받음) 노드를 추가한다. `Event.OnActionTimelineEvent`의 "엔티티와 태그가 일치하면 실행" 방식을 따른다.
- `EventBindingSystem`이 같은 엔티티의 그래프에 태그를 발행한다. `GraphSystem`에 태그 발행 API가 이미 있는지(타임라인이 쓰는 경로)는 아직 확인하지 못했다.

### 에디터 인스펙터

- 컴포넌트는 리플렉션 등록이라 목록 편집 기본 UI를 쓸 수 있는지 확인이 필요하다. 구조체 벡터를 그리는 일반 드로어가 있는지는 아직 보지 못했다. 없으면 `scriptTypeId`처럼 컴포넌트·속성 이름으로 분기하는 전용 그리기를 추가한다.
- 행마다 **이벤트 콤보**(엔티티가 가진 소스 컴포넌트에 따라 후보를 제한), **종류 콤보**, **대상 콤보**(종류별 목록)를 둔다. 목록에 없는 이름이 저장돼 있으면 `Inspector.NativeScriptUnavailable`처럼 경고 문구를 보여준다.
- 문구는 로캘 CSV에 키를 추가한다(AGENTS.md 11절). 생성 JSON은 직접 고치지 않는다. 인스펙터 UI 규칙은 `EngineEditorClientGuidelines.md` 19절을 따른다.

## 단계

| 단계 | 내용 | 검증 |
|---|---|---|
| 1 | `EventBindingComponent`/`EventBinding`, `EventBindingSystem`, 함수 대상, 컨텍스트 인자, `EVENT_CALLABLE`, 트리거 소스 연결. 인스펙터는 기본 편집으로 시작 | 트리거 Enter에서 함수 호출, 모듈 언로드 후에도 크래시 없음 |
| 2 | UI 클릭 소스. ProjectSlime 결과 패널을 `Stage.Restart`/`Stage.GoToTitle` 함수 바인딩으로 전환하고 `SlimeStageFlow`의 이름 비교를 제거 | 버튼이 인스펙터 설정으로 동작 |
| 3 | 인스펙터 전용 드로어(콤보, 경고) | UX 검증 시트 |
| 4 | 그래프 대상 | 태그 이벤트로 그래프 실행 |
| 5 | 동적 멤버 호출 추가 → 스크립트 대상 | 스크립트 메서드 호출 |
| 6 | 충돌 소스, 값 인자(`ValueChanged`), 상수 인자 | 후속 |

1단계는 리플렉션 라이브러리를 건드리지 않고 기존 동적 자유 함수 호출만으로 가능해서 가장 작다. 5단계가 리플렉션 변경을 요구하므로 마지막에 둔다.

## 위험과 확인할 사항

- **컨텍스트 인자의 호출 순서**. 함수가 `(Scene*, entt::entity, entt::entity)`의 어떤 부분집합을 선언하는지 읽어 `std::any` 배열을 조립해야 한다. 순서와 이름 규칙을 먼저 정해야 한다.
- **UI 이벤트 소비 시점**. `EventBindingSystem`이 `RuntimeUIInput::Update`보다 먼저 돌면 이벤트를 놓치거나 한 프레임 늦는다. 호스트(Editor PIE, Client)별 시스템 순서를 확인해야 한다.
- **재진입**. 바인딩된 함수가 씬을 바꾸거나 엔티티를 지우면 순회 중인 바인딩 목록이 무효가 될 수 있다. 복사본을 순회하거나 지연 실행해야 한다.
- **그래프와 스크립트의 이중 수신**. 트리거 이벤트는 이미 스크립트와 그래프가 따로 받는다. 같은 엔티티에서 바인딩과 가상 함수가 모두 동작하면 의도와 다른 중복이 생길 수 있다. 인스펙터에서 이 점을 안내한다.
- **함수 이름 충돌과 모듈 순서**. 다른 모듈이 같은 id를 등록하면 어느 쪽이 호출되는지 정해야 한다.
- 위 "현재 구조"의 UI·그래프 항목은 코드 읽기만으로 확인했다. 단계 1을 시작하기 전에 `NativeScriptSystem::DispatchTrigger`와 `GraphSystem` 태그 발행 경로를 한 번 더 읽는다.

## 관련 문서

- [그래프 리플렉션](GraphReflection.md), [그래프 실행](GraphExecution.md)
- [ProjectSlime 첫 스테이지 개발 계획](ProjectSlimeStageDevelopmentPlan.md): 결과 패널이 이 구조의 첫 사용처다.
- [엔진 기능 재사용 기준](EngineEditorClientGuidelines.md#22-게임-콘텐츠-개발-시-엔진-내장-기능-우선-재활용-원칙-engine-first-content-development)
