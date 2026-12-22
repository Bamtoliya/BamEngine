# AI 의사결정 개발 계획 (상태 머신 · Behavior Tree)

## 0. 상태

- 계획 확정(2026-12-05). A1~A3 구현·`AIDecisionCheck` 통과, A1~A4 구현·CTest 통과·Lab 씬 확인(커밋 `fd2edfb3`). B1 구현·`AIDecisionCheck` 통과([ImplementationLog.md](../../History/ImplementationLog.md) 2026-12-05 항목). B2 구현·`AIDecisionCheck` 통과·Lab 씬 BT 적 확인(커밋 `32c7d3d0`). E1 구현·실환경 확인([GraphEditorCommonPlan.md](../Graph/GraphEditorCommonPlan.md) 'E1 구현 결과'). E2 1~4단계 사용자 확인(`71952b2c`·`11fe0760`). B3 측정·결정(`86c75348`). B5 Logic Graph Task(GraphEvent) 1·2단계 사용자 확인(3.2절).
- 2026-12-05 방향 변경: 그래프 편집기는 [GraphEditorCommonPlan.md](../Graph/GraphEditorCommonPlan.md)를 따른다(공용 캔버스 층 G1·G2 후 AI 그래프 편집기 E1·E2). AI 에셋은 `Engine::Graph`가 아닌 전용 에셋을 유지한다.
- 근거 문서: [EngineDevelopmentPlan.md](../Roadmap/EngineDevelopmentPlan.md) F절, [ExpansionPlan FP-11](../../Research/ExpansionPlan/BamEngineFeatureExpansionPlans-2026-11-26.md)(StateTree 제안, 비교 참고만), [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md)의 게임 AI 항목.

### 현재 기반 (2026-12-05 코드 확인)

- `AIPerceptionComponent`(`Engine/Source/Navigation/Public`): 시야·청각·LOS 설정과 런타임 `detectedTarget`·`lastKnownTargetPos`·`hasLineOfSight`·`timeSinceLastSeen`. 판정은 `NavigationSystem::ProcessRegistry`가 수행하며 대상 상실 10초 후 `ClearTarget()`(하드코딩).
- `NavAgentComponent`: `SetDestination`·`Stop`·`FailMovement`와 `reachedDestination`·`movementFailed`·`pathPending` 상태.
- `GraphGameplayLibrary`: `SetNavDestination`·`StopNav`·`HasReachedNavDestination`·`GetAIDetectedTarget`·`HasAILineOfSight` 그래프 노드.
- `GraphExecutor`: 인스턴스별 변수·실행 예산·trace는 있으나 여러 프레임에 걸친 Running(latent) 노드는 없다.
- `AnimatorStateMachine`/`AnimatorRuntimeState`: 에셋 정의와 인스턴스 런타임 상태 분리, `.animator` JSON 직렬화 선례.
- 없음: FSM·BT·Blackboard·AI 컨트롤러 컴포넌트, 순찰/추적 행동 선택 로직.

## 1. 목표와 범위

- 목표: 순찰 → 발견 → 추적 → 공격 → 복귀 흐름을 상태 머신과 Behavior Tree로 각각 작성할 수 있다. 작업 중단·목표 삭제·컴포넌트 비활성화·씬 초기화에서 상태가 일관되게 정리된다.
- 원칙: Blackboard·Task·Condition·컨트롤러 컴포넌트는 FSM과 BT가 공유한다. FSM과 BT는 "어떤 Task를 언제 실행·중단할지"만 다르다.
- 애니메이션 상태 머신(`AnimatorStateMachine`)과 섞지 않는다. AI는 이동·행동 명령을 내리고 애니메이션은 결과를 표현한다.
- Task는 `NavAgentComponent`·`GraphGameplayLibrary`와 같은 게임 명령 경로(`SetDestination`/`Stop` 등)를 사용해 이후 RL 정책을 Task로 연결할 수 있게 한다.

### 범위 밖 (필요해질 때 별도 계획)

- Logic Graph로 Task 작성 (`GraphExecutor`에 latent 실행이 없음)
- 이벤트 기반 재평가·Observer Abort(UE 방식), Parallel 노드
- 계층형 상태(StateTree), Utility AI(AF-69), Smart Object
- 에디터 노드 그래프 편집기 (1차는 인스펙터 + 런타임 디버그 표시)
- 한 엔티티의 다중 컨트롤러와 이동 소유 규칙 (예: 탱크 차체 이동 + 포탑 조준을 하위 엔티티별 컨트롤러로 분리, NavAgent는 한쪽만 사용)
- FSM 상태에서 BT를 Task로 실행하는 계층 구성 (예: 보스 페이즈는 FSM, 페이즈 내 패턴 선택은 BT)

## 2. 구조

| 계층 | 책임 | 위치(제안) |
|---|---|---|
| AIBlackboard | 엔티티별 typed 키-값 저장소 | `Engine/Source/AI` |
| AITask / AICondition | 실행 단위와 판정 단위 | `Engine/Source/AI` |
| AIStateMachine (Asset/Runtime) | 상태·전환 정의 / 현재 상태 | `Engine/Source/AI` |
| AIBehaviorTree (Asset/Runtime) | 노드 트리 정의 / 실행 중 경로 | `Engine/Source/AI` |
| AIControllerComponent | 에셋 참조, 활성화, 런타임 인스턴스 소유 | `Engine/Source/AI` |
| AIDecisionSystem | 인지 → Blackboard 동기화, FSM/BT Tick | `Engine/Source/AI` |

의존 방향: AI → Navigation, World(Scene/Registry). Navigation은 AI에 의존하지 않는다. 위 클래스 이름은 설계 제안이며 확정 API가 아니다.

`Engine/Source/AI/Public|Private` 새 기능 폴더로 확정(2026-12-05). Navigation(경로·인지)과 의사결정은 상태 소유자가 달라 분리한다([SourceOrganizationGuidelines.md](../../Guidelines/SourceOrganizationGuidelines.md) 4·5절). `Engine/CMakeLists.txt`가 `Engine/Source`를 `GLOB_RECURSE CONFIGURE_DEPENDS`로 수집하고 `/Public` 폴더를 include 경로에 자동 추가하므로 CMake 수정 없이 재구성만 필요하며, PCH는 기존 `Core/Public/Engine_Includes.h`를 사용한다.

### 2.1 Blackboard

- 값 타입: Bool, Int, Float, Vec3, Entity. 키는 문자열 이름. 정의(키·타입·기본값)는 에셋에, 값은 런타임에 둔다.
- 타입 불일치 읽기·쓰기는 실패를 반환하고 진단한다. 조용히 기본값을 돌려주지 않는다.
- Entity 값은 읽을 때 `registry.valid()`를 재확인하고, 삭제된 엔티티는 "값 없음"으로 취급한다.
- 예약 키(시스템이 매 Tick 갱신): `TargetEntity`, `TargetLastKnownPos`, `HasLineOfSight`, `TimeSinceLastSeen`. `AIPerceptionComponent`에서 복사한다.
- 대상 상실 기억 시간을 `AIPerceptionComponent`의 편집 가능 속성으로 노출한다(2026-12-05 확정). 현재 `NavigationSystem.cpp`의 하드코딩 10초를 기본값으로 유지하며, 기존 씬 호환을 위해 `ALLOW_MISSING`을 붙이고 로캘 키는 Engine CSV에 추가한다. A3에서 `targetMemoryDuration`으로 반영했다.

### 2.2 Task / Condition

- 수명주기: `Enter` → `Tick`(반복) → `Exit`(정상 종료) / `Abort`(외부 중단). 결과는 `Running`·`Success`·`Failure`.
- `Exit`·`Abort`는 Task가 건 부작용을 반드시 되돌린다(예: MoveTo → `NavAgentComponent::Stop()`).
- 1차 내장 Task: MoveTo(Blackboard Vec3 또는 Entity 키), Wait(초), Patrol(웨이포인트 순환), StopMove.
- 공격 Task는 엔진에 내장하지 않는다(2026-12-05 사용자 결정으로 보류). `GameplayCombatSystem` 같은 전투 규칙은 Example 또는 게임 모듈로 빠져야 할 대상이므로, 공격은 해당 모듈이 문자열 타입 ID로 Task를 등록하는 방식으로 연결한다. 1차 예제의 "공격" 단계는 사거리 도달(DistanceToKey) 판정으로 대체한다.
- 1차 내장 Condition: HasTarget, HasLineOfSight, DistanceToKey(<, >), BlackboardCompare.
- Task 인스턴스 상태(경과 시간 등)는 런타임 인스턴스에, 상수 매개변수는 에셋에 둔다.

### 2.3 상태 머신 실행 규칙

- 상태 = Task 1개. 전환 = (출발 상태 또는 Any) + Condition 목록(AND) + 우선순위.
- Tick 순서:
  1. 현재 상태에서 나갈 수 있는 전환을 우선순위 → 정의 순서로 평가해 처음 참인 전환 하나만 적용한다.
  2. 전환 시 현재 Task를 `Abort`(Running인 경우) 또는 `Exit`하고 새 Task를 `Enter`한다.
  3. 전환이 없으면 현재 Task를 `Tick`한다.
- Task의 Success/Failure는 OnSuccess/OnFailure 전환 조건으로 사용할 수 있다.
- 한 Tick에 전환은 1회만 한다(전환 루프 방지).
- A2 구현에서 확정한 세부 규칙(2026-12-05):
  - Task가 끝난 상태는 전환이 일어날 때까지 머물며 Task를 다시 실행하지 않는다. 재실행이 필요하면 `from == to` 전환을 둔다.
  - Any 전환은 현재 상태로 향하는 경우 무시한다(매 Tick 재진입 방지).
  - Success/Failure 결과 전환은 Task가 끝난 다음 Tick에 적용된다(①전환 평가 → ③Tick 순서의 결과).
  - 이미 끝난(Exit된) Task는 상태를 떠날 때 Abort하지 않는다. 상태 머신 파괴 전 `Stop()`으로 실행 중 Task를 정리하는 책임은 소유자(A3 컨트롤러)에 있다.

### 2.4 Behavior Tree 실행 규칙 (1차)

- 노드: Selector, Sequence, Decorator(Condition, 반전 가능), Task.
- 매 Tick 루트부터 재평가한다. 이전 Tick의 Running Task와 이번 경로가 다르면 이전 Task를 먼저 `Abort`한다.
- Sequence는 자식 진행 인덱스를 기억하며, 재평가로 더 높은 우선순위 분기가 선택되면 이전 Sequence 진행을 초기화한다.
- 의도적으로 제외: 이벤트 기반 재평가, Abort 모드 선택, Parallel. 매 Tick 재평가 비용은 B3에서 측정해 판단한다.
- B1 구현에서 확정한 세부 규칙(2026-12-05, `AIBehaviorTree`):
  - 자식 순서(우선순위)는 추가 순서다. 루트는 하나, Decorator 자식은 하나, Task는 자식이 없다.
  - Running Task는 트리 전체에서 하나다. 경로가 다른 Task에 닿으면 이전 Task를 Abort한 **뒤** 새 Task를 Enter한다(이동 명령 충돌 방지). 새 Task가 같은 Tick에 바로 실패해 Selector가 이전 Task로 돌아오면 그 Task는 다시 Enter된다(Patrol은 웨이포인트 위치를 유지한다).
  - 경로에서 빠졌지만 다른 Task로 대체되지 않은 Running Task는 Tick 끝에 Abort한다.
  - Sequence 진행 위치는 직전 Tick에 그 Sequence가 방문됐을 때만 이어간다. 완료·실패·Stop 후에는 처음부터다. 이미 지난 자식은 다시 평가하지 않으므로, 실행 중에도 유지돼야 하는 조건은 Task를 Decorator로 감싼다.
  - 자식 없는 Decorator는 조건 노드로 동작한다(참 Success, 거짓 Failure).
  - 끝난 Task는 Exit하고, 다음에 방문되면 다시 Enter한다(FSM과 달리 머물지 않는다).
  - 컨트롤러 연결(B2): `AIControllerRuntime`이 상태 머신 또는 트리 하나만 보유한다. BT는 시작 단계 없이 첫 Tick부터 루트를 평가하고, Stop·비활성화 규칙은 FSM과 같다.

### 2.5 컴포넌트와 시스템

- `AIControllerComponent`: `enabled`(`ComponentEnableMember`, [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md) 5.1절), `tickInterval`, `decisionAsset`(FSM 또는 BT 경로, A4에서 추가). 런타임 인스턴스는 직렬화하지 않는다.
  - A3 구현: 런타임은 컴포넌트 안의 비리플렉션 멤버 `AIControllerRuntime`(Blackboard·상태 머신·누적 시간)이다. 별도 런타임 컴포넌트를 엔티티에 붙이면 `SceneArchive::CollectComponents`가 리플렉션되지 않은 저장소를 `UnsupportedType`으로 거부해 씬 저장이 실패하기 때문이다(`CompositeVFXComponent`의 `VFXSoundTrackRuntime`과 같은 방식).
  - 복사 생성(씬·프리팹 복제)은 빈 실행 상태로 시작하고, 복사 대입(인스펙터 편집·Undo)은 대상의 실행 상태를 유지한다.
  - A3에서는 `AIDecisionSystem::AssignStateMachine`으로 코드에서 상태 머신을 연결한다. 예약 키 4종을 준비하며, 같은 이름이 다른 타입으로 있으면 거부한다. A4의 에셋 로드도 같은 경로를 사용한다.
- **FSM·BT 공용 컴포넌트 하나로 확정(2026-12-05 사용자 결정).** 방식은 연결된 에셋 종류로 구분하고, 런타임 인스턴스만 FSM/BT로 분기한다. 활성화·Abort·정리·Blackboard 동기화는 한 경로에 두며, 한 엔티티에 FSM과 BT가 동시에 붙어 이동 명령이 충돌하는 상태를 구조적으로 막는다. 에셋 종류가 맞지 않거나 해석할 수 없으면 로드 단계에서 진단한다.
  - 분리를 다시 검토할 조건: 실행 단계·스레드·네트워크 권한이 방식별로 달라지거나, 한쪽 전용 설정이 커져 공용 컴포넌트에 미사용 필드가 쌓일 때.
- `AIDecisionSystem`: `ESystemPhase::Gameplay`. Active·Dead·Paused 엔티티 처리 규칙은 `NavigationSystem`의 인지 처리와 같다.
- 비활성화·사망·엔티티 삭제·씬 종료 시 Running Task를 `Abort`하고 런타임 인스턴스를 비운다. 재활성화 시 초기 상태/루트부터 시작한다.
- 에셋 연결(A4): `decisionAssetPath`가 `runtime.loadedAssetPath`와 다르면 실행을 Stop하고 Blackboard를 비운 뒤 에셋을 읽어 `AssignStateMachine`으로 연결한다. 복제된 컴포넌트(PIE 씬)는 `loadedAssetPath`가 비어 있어 첫 갱신에서 로드된다. 실패한 경로는 바뀔 때까지 다시 읽지 않는다. 인스펙터는 인스턴스를 만들 수 없는 에셋을 피커에서 거부하고, PIE 중 현재 상태와 Blackboard 값을 읽기 전용으로 표시한다.
- 실행 순서(A3에서 결정, 2026-12-05): `SystemManager`는 등록 순서대로 실행하므로 Editor(`Application::InitializeSystem`)·Client(`ClientGameRuntime`)·`RegisterCommonRuntimeSystems` 모두 `NavigationSystem` 바로 다음에 등록했다. 같은 프레임의 인지 결과로 판단하고, 내린 이동 명령은 다음 프레임 `NavigationSystem`이 처리한다(이동 1프레임 지연). 반대 순서는 인지가 1프레임 늦어지므로 둘 중 하나의 지연은 불가피하다. 문제가 확인되면 순서만 바꿔 재검토한다.

### 2.6 에셋

- ReflectionArchive(JSON)로 저장하고 `schemaVersion`을 포함한다([ReflectionArchiveGuidelines.md](../../Guidelines/ReflectionArchiveGuidelines.md)).
- 확장자(2026-12-05 확정): FSM `.bamaifsm.json`, BT `.bamaibt.json`. 로캘 키는 기존 `STRUCT_`·`PROP_`·`CATEGORY_AI` 규칙을 따른다.
- A4 FSM 에셋 구현(2026-12-05): `AIStateMachineAsset`(루트 키 `AIStateMachine`, `schemaVersion` 1).
  - 상태와 전환은 이름으로 참조하며 Any 전환은 `from: "*"`이다. Task·Condition은 공용 매개변수 구조체(`AITaskDesc`·`AIConditionDesc`)와 문자열 `type`으로 저장한다.
  - 내장 타입: Task `MoveTo`·`Wait`·`Patrol`(빈 문자열은 Task 없는 대기 상태), Condition `HasEntity`·`BoolKey`·`DistanceToKey`.
  - `AIDecisionTypeRegistry`로 게임 모듈이 타입을 등록·해제한다. 모듈을 내리기 전에 해제해야 한다.
  - `Instantiate`는 알 수 없는 타입·잘못된 매개변수·없는 상태·중복 이름·지원하지 않는 schemaVersion을 실패로 돌려준다. 읽기 실패 시 기존 에셋 내용은 보존된다.
  - enum은 정수, `vec3`는 배열로 저장된다. 예시: [Samples/PatrolChase_Sample.bamaifsm.json](Samples/PatrolChase_Sample.bamaifsm.json).
  - 알려진 제약: Patrol 웨이포인트와 Vec3 키 기본값은 에셋에 담긴 월드 좌표라 같은 에셋을 쓰는 엔티티가 같은 경로·Home을 공유한다. 엔티티별 Blackboard 초기값 덮어쓰기는 필요해질 때 추가한다. 엔티티마다 파일을 읽으며 경로별 캐시는 없다.
- B2 BT 에셋 구현(2026-12-05): `AIBehaviorTreeAsset`(루트 키 `AIBehaviorTree`, `schemaVersion` 1).
  - 노드는 평평한 목록이며 부모를 이름으로 참조한다. 루트는 부모가 빈 첫 노드 하나, 부모는 자식보다 앞에 있어야 하고 같은 부모의 자식 순서가 우선순위다. 그래프 편집기에서 엣지를 이름 참조로 저장하기 쉽고 FSM의 이름 참조 방식과 같다.
  - Decorator는 `condition`·`invert`, Task는 `task`를 쓴다. `type` enum은 Selector 0, Sequence 1, Decorator 2, Task 3.
  - `Instantiate` 실패: 지원하지 않는 schemaVersion, 빈·중복 이름, 루트 위치·개수 위반, 앞에 없는 부모, Task 부모·두 번째 Decorator 자식, 알 수 없는 타입과 잘못된 매개변수.
  - 에셋 종류는 확장자로 구분한다(`.bamaibt.json`이면 BT, 아니면 FSM).
  - 노드 위치: FSM 상태와 BT 노드에 `editorPosition`(`vec2`, `ALLOW_MISSING`)을 두었다. E1 그래프 편집기가 쓰며 실행에는 영향이 없다.
  - 예시: [Samples/PatrolChase_Sample.bamaibt.json](Samples/PatrolChase_Sample.bamaibt.json). FSM의 Return 상태 없이, 대상이 없으면 Selector가 Patrol로 돌아간다.
- Task·Condition 종류는 문자열 타입 ID로 저장한다. 알 수 없는 타입은 로드 실패로 진단하고 건너뛰지 않는다.
- 표시 문구는 Engine 로캘 CSV에 키를 추가한다(JSON 직접 수정 금지, EngineEditorClientGuidelines 14절).

## 3. 단계

| 단계 | 내용 | 완료 기준 |
|---|---|---|
| A1 | Blackboard + Task/Condition 인터페이스 + 내장 Task(MoveTo, Wait) | CTest: 타입 불일치 거부, 삭제된 Entity 키, MoveTo Abort 시 NavAgent 정지 |
| A2 | FSM 런타임(코드 정의) | CTest: 순찰→추적→복귀 전환, 동시 참 전환의 결정적 우선순위, 전환 시 Abort |
| A3 | AIControllerComponent + AIDecisionSystem + 인지 동기화 | CTest: 비활성화/재활성화, Dead, 컴포넌트 제거·복사, 대상 기억 시간, tickInterval. (PIE 예제 씬은 에셋 연결이 필요하므로 A4로 이동) |
| A4 | FSM 에셋 저장/로드 + 인스펙터의 현재 상태·Blackboard 표시 + PIE 예제 | CTest: 저장·로드 왕복(한글 경로), 검증 실패 8종, 타입 등록·해제, 경로 변경·잘못된 에셋·복제 재로드. 실환경: Test 프로젝트 `Assets/Samples/AI/AIDecisionLab` 씬(B3에서 BT 적 추가)의 PIE에서 순찰→추적→복귀, 씬 저장·재열기, 패키징 Client |
| B1 | BT 런타임(코드 정의), A1 Task 재사용 | CTest: 구성 규칙·경로 이탈 Abort, Selector 분기 전환 시 Abort→Enter 순서, Sequence 진행 유지·초기화(완료·끼어들기·실패), FSM과 같은 순찰·추적 |
| G1·G2 | 그래프 편집기 공용 층과 공통 단축키 ([GraphEditorCommonPlan.md](../Graph/GraphEditorCommonPlan.md)) | 해당 문서 4절 |
| B2 | BT 에셋 `.bamaibt.json` + 컨트롤러 BT 연결 + FSM·BT Desc 노드 위치 + 인스펙터 디버그(실행 경로) | A4와 같은 기준, Lab 씬 BT 적 |
| E1·E2 | AI 그래프 편집기 보기(PIE 실행 강조) → 편집(조건 속성 패널, Undo, 저장) | [GraphEditorCommonPlan.md](../Graph/GraphEditorCommonPlan.md) 4절 |
| B3 | 같은 예제를 FSM·BT로 작성해 비교 기록 | 저작 편의, 디버깅, 실행 비용(에이전트 N개, p50/p95) 기록 |

각 단계는 별도로 검증·커밋한다. 진행 순서: A4 마무리 → B1 → G1 → G2 → B2 → E1 → E2 → B3. Logic Graph Task(로직 그래프에서 AI Task 호출)는 B3 결과를 보고 결정한다.

### 3.1 B3 진행 (2026-12-06)

1. 실행 비용 측정(구현, 결과 대기): `Engine/examples/AIDecisionBenchmark.cpp`(CTest 미등록, Release에서 직접 실행).
   - 같은 행동: 대상이 있으면 Chase(MoveTo TargetEntity), 없으면 Patrol(웨이포인트 4개). FSM은 상태 2·전환 2(Any→Chase, Chase→Patrol), BT는 Selector·Decorator·Task 2개.
   - 64×64 NavGrid에 에이전트 1·100·1000개를 같은 씨앗으로 배치하고, 대상이 맵 중앙을 원으로 돌며 발견·상실을 계속 만든다. 시야 8m·360°·기억 1초, `tickInterval` 0(매 프레임 판단).
   - 워밍업 60프레임 후 600프레임(인자로 변경)의 `AIDecisionSystem::ProcessScene` 시간을 p50·p95·최대로, 참고로 `NavigationSystem` p50과 평균 추적 비율을 출력한다. 인지·이동은 측정 구간에 넣지 않는다.
   - 결과(2026-12-06 사용자 실행, Release, 1회):

     | 방식 | 에이전트 | 판단 p50 (ms) | p95 (ms) | 최대 (ms) | p50/에이전트 (µs) | Nav p50 (ms) | 추적 (%) |
     |---|---|---|---|---|---|---|---|
     | FSM | 1 | 0.0002 | 0.0003 | 0.0027 | 0.200 | 0.0004 | 23.8 |
     | BT | 1 | 0.0002 | 0.0003 | 0.0006 | 0.200 | 0.0004 | 23.8 |
     | FSM | 100 | 0.0172 | 0.0296 | 0.9073 | 0.172 | 0.1122 | 17.3 |
     | BT | 100 | 0.0176 | 0.0263 | 0.3322 | 0.176 | 0.1129 | 17.3 |
     | FSM | 1000 | 0.2864 | 0.6796 | 3.0690 | 0.286 | 5.4283 | 16.7 |
     | BT | 1000 | 0.2467 | 0.5785 | 1.8762 | 0.247 | 5.3131 | 16.8 |

   - 해석: 이 행동(노드 4개)에서 판단 비용은 에이전트당 약 0.2~0.3µs, 1000개 p95 약 0.6~0.7ms(60fps 프레임의 약 4%)다. FSM과 BT 차이는 1회 측정의 흔들림 범위로 보며 BT 재평가가 더 비싸다는 근거는 없다. 같은 조건의 `NavigationSystem` p50(5.3ms)이 판단의 약 19배로 병목은 인지·경로 쪽이다. 최대값(최대 3ms)은 1회 측정의 일시 지연으로 원인은 확인하지 않았다. 추적 비율이 두 방식에서 같아 같은 상황을 비교했다.
   - 한계: 얕은 트리 하나만 측정했다. 깊은 트리·조건이 많은 경우 비용은 평가 경로 길이에 비례해 늘 것으로 추정하며 측정하지 않았다.
2. 저작 비교(분석 초안, 사용자 사용 경험 추가 필요):
   - 같은 Patrol↔Chase 행동에 FSM은 전환 2개에 조건을 각각 적고(반대 조건 `expected=false` 포함), BT는 Decorator 하나의 조건으로 우선순위가 표현된다. 조건을 추가할 때 FSM은 관련 전환마다 고쳐야 한다.
   - "상실 후 Home 복귀 → 순찰"은 FSM에서 Return 상태와 결과 전환(Success·Failure)으로 직접 표현된다. BT는 2.4절 규칙상 `Selector{HasTarget→Chase, Sequence{MoveTo Home, Patrol}}`로 표현 가능하나, 시작 시에도 Home부터 가며 Sequence 진행 유지 규칙을 알아야 한다(실행 검증 전 분석).
   - 새 동작은 두 방식 모두 C++ Task 등록이 필요하다(5절 결정 대상).
3. 디버깅 비교(사용자 확인 필요): 그래프 편집기의 PIE 강조는 FSM 현재 상태 하나, BT 실행 경로(루트→Task)를 보인다. 인스펙터는 Blackboard 값과 상태/경로를 보인다.
4. 결정(2026-12-06):
   - 매 Tick 재평가: 유지(추천안). 판단 비용이 내비게이션보다 한 자릿수 작다. 다시 검토할 조건: 실제 게임 트리에서 판단 p95가 1ms를 넘을 때(제안 기준, 사용자 확정 필요). 에이전트가 많으면 `tickInterval`로 줄인다.
   - Task 저작 방식: **A+B 병행(사용자 결정)**. A = 범용 내장 Task 추가(B4), B = 엔티티 로직 그래프로 Task 동작 작성(B5). 게임 고유 C++ Task 등록 경로는 그대로 둔다.
   - 병목인 내비게이션 개선은 [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md) 11절 게임 AI 항목에 후속 작업으로 등록했다.

### 3.2 B4·B5 (계획, 2026-12-06)

- 2026-12-06 사용자 결정: B5로 같은 동작을 만들 수 있으면 B4를 미리 추가하지 않는다. `StopMove`는 그래프의 `Nav.Stop`, `SetBlackboard`는 B5의 Blackboard 노드로 대체되므로 B4는 보류한다.
- B4 범용 내장 Task(A안, 보류). 후보: `StopMove`(2절 목록에 있으나 미구현), `SetBlackboard`(키에 값 쓰기, `AITaskDesc`에 값 필드 추가 필요), `LookAt`(대상 방향 회전). 완료 기준: `AIDecisionCheck` 사례, 편집기 Task 종류 목록·매개변수 표시.
- B5 Logic Graph Task(B안). 현재 `GraphExecutor`에는 여러 프레임에 걸친 latent 노드가 없으므로 latent를 만들지 않는 구성을 우선 검토한다(설계 초안, 사용자 확인 필요):
  - Task 종류 `GraphEvent`: 엔티티의 `GraphBindingComponent` 그래프에 `GraphSystem::DispatchCustomEvent`로 `<이름>.Enter`·`<이름>.Tick`·`<이름>.Abort` 사용자 이벤트를 보낸다.
  - 결과는 그래프 변수(예: `AITaskStatus` 0 Running·1 Success·2 Failure)를 매 Tick 읽는다. 여러 프레임 동작은 그래프가 Tick 이벤트마다 이어서 처리한다.
  - 확인할 제약: `AITaskContext`에 `Scene*`가 없다(`DispatchCustomEvent`는 Scene을 받는다). AI → Graph 의존 방향(2절은 AI → Navigation·World만 정했다). Blackboard 값을 그래프에서 읽고 쓰는 노드. 그래프가 없거나 이벤트가 없을 때의 Failure 규칙.
- B5 1단계 구현(2026-12-06, 사용자 확인):
  - 의존 방향은 Graph → AI로 정했다. AI 모듈은 Graph를 모른다. `GraphAITask`(`Engine/Source/Graph`)가 `GraphSystem::OnInitialize`에서 Task 종류 `GraphEvent`를 등록하고 `Free`에서 해제한다. GraphSystem이 없는 실행(일부 CTest)에서는 이 종류가 없다.
  - `AITaskContext::scene`을 추가했다. `AIDecisionSystem::ProcessScene` Tick 경로에서만 채워지고, 컴포넌트 제거·교체로 인한 Stop에서는 nullptr이라 `.Abort` 이벤트를 보내지 않는다.
  - 결과 전달: 그래프 변수 대신 Blackboard Int 키 `GraphTaskResult`(0 실행 중, 1 성공, 2 실패)를 쓴다. Enter에서 없으면 만들고 0으로 되돌린다. 인스펙터 Blackboard 표시로 디버깅할 수 있다.
  - 규칙: 바인딩 없음·그래프 무효·`.Enter`와 `.Tick`이 모두 없음·scene 없음은 Failure, 그래프 로드 대기는 Running. 첫 Tick에 `.Enter`, 이후 `.Tick`을 보내고 같은 Tick에 결과를 읽는다.
  - 그래프 노드(`AI` 분류): `AI.Get/SetBlackboardBool·Int·Float·Vector`, `AI.GetBlackboardEntity`, `AI.FinishTask`.
  - 이벤트 안에서 그래프의 자기 엔티티 파괴 요청은 경고 후 무시한다(`DispatchCustomEvent`의 `allowDestroy=false`). 이벤트 안에서 AI 컨트롤러가 붙은 다른 엔티티를 만들거나 지우는 경우는 다루지 않는다(`shortcut:` 주석).
  - 편집기: Task 종류 `GraphEvent`는 이벤트 이름 입력과 보낼 이벤트 이름 3개를 보인다.
- B5 2단계(2026-12-06, 사용자 PIE 확인): Lab 예제와 이벤트 시간.
  - `GraphSystem::DispatchCustomEvent`에 `deltaTime`을 추가했다. 사용자 이벤트 안의 `Time.GetDeltaSeconds`가 0이라 여러 프레임 동작을 만들 수 없었기 때문이다. GraphEvent는 AI Tick의 시간을 넘긴다(기존 호출은 0 유지).
  - Test 프로젝트 `Assets/Samples/AI`(저장소 밖)에 새 파일을 만들었다. 기존 `PatrolChase.*`는 그대로 둔다.
    - `EnemyAttack.bamgraph.json`: `Attack.Enter`(Nav.Stop, AttackTimer=0) → `Attack.Tick`(AttackTimer += dt, 1초 넘으면 `AI.FinishTask(true)`) → `Attack.Abort`(AttackTimer=0).
    - `PatrolChaseAttack.bamaifsm.json`: Patrol·Chase·Attack(GraphEvent "Attack")·Return. Any→Chase 대신 Patrol·Return→Chase를 쓴다(Any 전환은 Attack 중에도 대상이 있으면 Chase로 끊기 때문). 사거리 2m에서 Attack, 성공하면 Chase로 돌아가 다시 사거리를 판정한다.
    - `PatrolChaseAttack.bamaibt.json`: Selector{InRange(2m)→Attack, HasTarget→Chase, Patrol}. 끝난 Task는 다시 방문되면 Enter하므로 사거리 안에서는 1초마다 공격을 반복한다.
  - 저작 비교 관찰(B3 2단계 보강): 공격을 끼우는 데 FSM은 Any 전환을 출발 상태별 전환으로 바꾸고 전환 4개를 추가해야 했고, BT는 Decorator·Task 2개를 Selector 맨 앞에 넣는 것으로 끝났다.
  - 확인(2026-12-06 사용자 보고): Lab 씬 FSM·BT 적에 `PatrolChaseAttack` 에셋과 `EnemyAttack` 그래프를 연결해 PIE에서 정상 동작. 항목별(공격 반복·Abort 시 AttackTimer 초기화·경고 로그 없음) 결과는 따로 전달받지 않았다.
- B5 완료(2026-12-06). 남은 후속: B4 범용 Task는 필요가 드러나면 재검토, 이벤트 안 엔티티 생성·파괴(`shortcut:`), 저작·디버깅 사용 경험(B3 2·3단계) 수집.

## 4. 검증 시나리오 (`AIDecisionCheck` 제안)

- 순찰 중 대상 발견 → 추적 → 시야 상실 → `TimeSinceLastSeen` 초과 → 복귀.
- 추적 중 대상 엔티티 삭제 → 다음 Tick에 HasTarget 거짓, 이동 정지 후 복귀.
- 추적 중 `AIControllerComponent` 비활성화 → NavAgent 정지, 재활성화 시 초기 상태부터 시작.
- 경로 실패(`movementFailed`) → MoveTo Failure → 실패 전환 적용.
- 두 전환이 동시에 참 → 항상 같은 전환 선택.

## 5. 결정 필요

- 공격 Task를 등록할 Example/게임 모듈의 위치와 `GameplayCombatSystem` 이관 범위 (별도 작업)
- 편집기에서 새 Task 종류(동작)를 만드는 방법(2026-12-05 사용자 요청) → 2026-12-06 A+B 병행으로 결정(3.1·3.2절). B4 Task 목록과 B5 설계 초안 확인이 남았다.
- 문서와 코드 차이: 2절의 1차 내장 Task 목록에 `StopMove`가 있으나 구현되지 않았다.
