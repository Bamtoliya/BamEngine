# 그래프 편집기 공용 층(GraphCommon)과 AI 그래프 편집기 계획

- 작성일: 2026-12-05
- 상태: 계획 확정. G1 구현·빌드·CTest·실환경 확인(2026-12-05, 정렬 Undo 수정 포함). G2 구현·CTest·실환경 확인(커밋 `194ba8b6`). B2 완료(커밋 `32c7d3d0`). E1 구현·실환경 확인. E2 완료(커밋 `71952b2c`·`11fe0760`). G3 보류 유지, 복합 편집기는 채택하지 않음(6절, 2026-12-06). 진행 순서는 [AIDecisionPlan.md](../AI/AIDecisionPlan.md) 3절과 함께 본다.
- 공통 기준: [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md) 14·19절, [EditorUXTestGuidelines.md](../../Testing/EditorUXTestGuidelines.md), [EditorUndoRedo.md](../../Technical/Editor/EditorUndoRedo.md)
- 이전 설계: [MaterialGraphSynchronizationAndStageDesign.md](../../Technical/Render/MaterialGraphSynchronizationAndStageDesign.md) 3.2절(`Editor::GraphCommon`, 2026-11-20 설계, 미구현). 이 문서가 그 범위를 이어받고 AI 편집기 요구를 더한다.

## 1. 배경과 결정

AI 의사결정(FSM·BT)을 그래프로 보고 편집하려면 네 번째 그래프 편집기가 필요하다. 현재 편집기는 다음과 같다.

| 편집기 | 데이터 | 캔버스 코드 |
|---|---|---|
| `GraphPanel` (Logic 전용, 다른 도메인 파일은 `GraphPanel.FileDomainMismatch`로 거부) | `Engine::Graph` (`.bamgraph.json`, Domain 0) | `GraphPanelNodeEditor.cpp` |
| `MaterialEditor` (셰이더 그래프를 GraphPanel에서 이관) | `Engine::Graph` (Domain 1) | `MaterialEditorCanvas.cpp` |
| `AnimatorGraphPanel` | `AnimatorStateMachine` | `AnimatorGraphPanel.cpp` |

결정(2026-12-05, 사용자 확정):

1. **편집기를 하나로 합치지 않는다.** 그래프는 그 에셋을 소유한 편집기가 다룬다(셰이더 그래프 → MaterialEditor 이관과 같은 방향, Unreal의 에셋별 편집기와 같은 방식).
2. **데이터 모델을 `Engine::Graph`로 통일하지 않는다.** `GraphLink`는 `Id/From/To`만 있어 전환 조건을 담을 수 없고, Execution 출력 핀은 링크 하나만 허용하며(`ExecutionOutputAlreadyConnected`), `GraphNode::InputValues`는 단일 값만 담는다. AI는 전용 에셋(`.bamaifsm.json`, `.bamaibt.json`)을 유지한다.
3. **캔버스 공용 층을 만든다.** 공유하는 것은 그래프를 그리고 조작하는 도구이고, 데이터 반영·연결 규칙·Undo 기록은 각 편집기가 맡는다.
4. 실행기는 공유하지 않는다. BT·FSM의 Running·Abort는 Logic 그래프 실행기(`GraphExecutor`)에 넣지 않는다.

## 2. 현재 중복과 불일치 (2026-12-05 코드 확인)

| 기능 | GraphPanel | Material | Animator | 차이 |
|---|---|---|---|---|
| 노드 정렬 `AlignSelectedNodes` | 4방향 + 가로·세로 균등 | 좌·상단만 | 4방향 + 균등 | Material만 기능이 적다 |
| 화면 초기화 `ResetCanvasView` | ✓ | ✓ | ✓ | 동작 같음, 컨텍스트 전환 방식 3가지(`RestoreEditorContext`, `RestoreMaterialContext`, 수동 저장·복원) |
| 선택 읽기 `ReadSelection` | ✓ | ✓ | (직접 조회) | 같은 일을 다른 코드로 |
| 복제·주석·리라우트·연결 처리·노드 메뉴·선택 삭제 | ✓ | ✓ | 일부 | 이름만 비교, 본문 미비교 |
| 단축키 문맥 | `GraphEditor` (`Graph.*` 액션) | `MaterialEditor` | `AnimatorGraph` | 정렬·삭제 등 같은 동작이 편집기마다 다르게 등록 |
| Undo | 자체 | `ResourceDocumentHistory<DocumentSnapshot>` | 같음 | 공용 템플릿 이미 존재 |

이 중복은 코드량 문제와 함께 AGENTS 12절의 유사 UI 파편화(같은 동작의 기능 차이)에 해당한다.

## 3. 구조

```
Editor/Source/ImGui/GraphCommon/            (새 폴더)
  L1. 데이터 모델을 모르는 도구
    GraphCanvasScope    노드 편집기 컨텍스트 전환 RAII (세 가지 방식을 하나로)
    GraphNodeAlign      선택 노드 {id, 위치, 크기} → 새 위치. 순수 계산
    GraphCommentBounds  선택 노드 경계 → 주석 박스 위치·크기. 순수 계산
    GraphNavigation     처음 열 때 한 프레임 늦춘 화면 맞춤, 화면 초기화
    GraphToolbar        공통 툴바 항목(화면 맞춤, 정렬, 와이어 스타일)
    GraphSelection      선택된 ed::NodeId / ed::LinkId 읽기

편집기별: 노드·핀 그리기, 연결 규칙, 데이터 반영, Undo 기록, 속성 패널
```

원칙:

- L1 함수는 결과만 돌려준다. 정렬은 새 위치 목록을 돌려주고, 데이터 반영과 Undo 기록은 호출한 편집기가 한다. 각 편집기의 데이터 모델과 Undo 방식을 바꾸지 않는다.
- 어댑터 인터페이스(Unreal Schema 같은 추상화)는 만들지 않는다. 데이터 모델이 셋이고 공유 부분은 L1로 해결된다. 필요성이 측정되면 G3에서 다시 판단한다.
- 기존 `NodeEditorUI`(헤더·핀·링크 그리기, 테마, 노드 팔레트)는 그대로 두고 L1에서 사용한다. 폴더 이동은 하지 않는다.
- 표시 문구·단축키는 EngineEditorClientGuidelines 14절과 AGENTS 11절(ShortcutManager 등록, CSV 원본)을 따른다.

## 4. 단계

AI 단계(A·B)와 섞어 진행한다. 각 단계는 별도로 검증·커밋한다.

| 단계 | 내용 | 완료 기준 |
|---|---|---|
| A4 마무리 | KCC 에이전트 진행 방향 회전, Lab 씬 PIE 확인, A1~A4 커밋 | 적이 진행 방향을 바라본다 |
| B1 | BT 런타임(코드 정의). 편집기와 무관 | `AIDecisionCheck` BT 테스트 |
| **G1** | GraphCommon L1 추가, GraphPanel·Material·Animator를 교체 | 세 편집기의 정렬·주석·화면 맞춤 결과가 같다. 정렬·주석 경계 계산 헤드리스 테스트 통과 |
| **G2** | 정렬·복제·삭제·주석·화면 맞춤을 ShortcutManager 공통 액션으로 등록하고 세 편집기 문맥에서 동작 | 단축키 설정 창에서 한 번 바꾸면 세 편집기에 모두 적용, 텍스트 입력 중 미동작 |
| B2 | BT 에셋 `.bamaibt.json`(Desc·검증·타입 등록소 재사용). FSM·BT Desc에 노드 위치(`ALLOW_MISSING`) 추가 | 저장·로드 왕복, Lab 씬 BT 적 동작 |
| **E1** | AI 그래프 편집기 보기: FSM(상태·전환)과 BT(트리) 표시, PIE 중 현재 상태·실행 노드 강조. G1 도구 사용 | Lab 씬 PIE에서 순찰→추적→복귀가 그래프에 실시간 표시 |
| **E2** | AI 그래프 편집기 편집: 상태·노드 추가·삭제, 연결, 선택한 전환·노드의 조건을 속성 패널에서 편집, `ResourceDocumentHistory` Undo, 저장 | 편집 → 저장 → PIE 반영, Undo/Redo 왕복, 잘못된 연결(미등록 타입, 없는 상태) 거부 |
| B3 | Lab 씬에서 FSM 적과 BT 적 비교 | 비교 기록 |
| G3 (보류) | GraphPanel·Material의 `Engine::Graph` 캔버스(노드 그리기, 연결 처리) 공용화 | E2 이후 중복량을 측정해 결정. 1차 측정은 6.2절 |

순서 근거: B1은 편집기와 무관해 먼저 진행한다. G1은 E1보다 반드시 먼저 해 AI 편집기가 네 번째 중복 구현이 되지 않게 한다. G1은 동작 중인 편집기 세 개를 바꾸므로 AI 기능과 섞지 않는다.

### FSM·BT를 그래프로 표현하는 규칙 (E1·E2)

- FSM: 상태는 노드, 전환은 화살표다. 조건은 핀으로 잇지 않고 선택한 전환의 속성 패널에서 목록으로 편집한다(`AITransitionDesc.conditions`와 대응). Any 전환은 별도 Any 노드에서 나가는 화살표로 그린다(Animator의 AnyState 표시 규칙 재사용).
- BT: 부모 출력 하나에서 자식 여러 개로 연결한다. 자식 순서(우선순위)는 Desc의 배열 순서가 기준이며, 캔버스 위치로 정하지 않는다. 조건(Decorator)은 노드에 붙은 속성으로 편집한다.
- 다른 엔진 참고(2026-12-05 확인): Unreal StateTree는 전환 조건을 디테일 패널에서 편집하고, Unity Behavior 패키지는 전용 그래프 편집기와 실시간 디버깅을 제공한다.

### G1 구현 결과 (2026-12-05)

착수 시 본문을 비교해 범위를 조정했다.

| 계획한 L1 도구 | 결과 |
|---|---|
| GraphCanvasScope | 구현. GraphPanel `RestoreEditorContext`·Material `RestoreMaterialContext`를 대체하고, Animator의 단순 저장·복원 4곳을 바꿨다. 함수 중간에서 복원하는 Animator `DeleteSelection`·`DrawCanvas`는 회귀 위험 때문에 그대로 두었다. |
| GraphNodeAlign | `GraphLayout.h`의 `AlignNodeRects`(glm, 헤더 전용). 세 편집기가 사용한다. |
| GraphCommentBounds | `CommentBoundsAround`. GraphPanel·Material의 같은 수치(좌우 35, 아래 25, 위 25+머리글 32)를 옮겼다. |
| GraphSelection | `GetSelectedNodeIds`·`GetSelectedLinkIds`, 배치 여부를 거르는 `TryGetNodeRect`. |
| (추가) 정렬 메뉴 | `DrawAlignmentMenu(선택 수)`. GraphPanel·Animator의 같은 하위 메뉴를 대체했다. G2에서 단축키 접두사 인자를 없애고 공용 `Graph.*` 힌트를 쓴다. |
| GraphNavigation | 제외. 화면 맞춤은 플래그와 호출 1~3줄 패턴이라 공용화 이득이 없다. |
| GraphToolbar | G2로 이동. 툴바는 편집기별 도메인 버튼과 섞여 있고 와이어 스타일 UI도 다르다(GraphPanel 메뉴, Material 아이콘 순환, Animator 없음). |

발견 사항: Material의 `AlignSelectedNodes`는 메뉴·단축키 어디에서도 호출되지 않는 코드였고 좌·상단 맞춤만 지원했다(첫 선택 노드 기준). G1에서 노드 우클릭 메뉴에 정렬 하위 메뉴를 붙였고 6방향 모두 지원한다. 문서 위치도 바로 갱신해 Undo 스냅샷에 새 위치가 담긴다. Material 정렬 단축키는 G2에서 등록한다.

알려진 문제(해결): MaterialEditor·AnimatorGraphPanel에서 정렬 후 Undo로 위치가 되돌아가지 않았다. 원인과 수정은 ImplementationLog의 'G1 후속' 항목에 있고, 사용자가 실환경에서 정렬·Undo를 확인했다.

검증: `Editor/examples/GraphLayoutCheck.cpp`(맞춤 4방향, 입력 순서와 다른 균등 배치, 개수 부족·잘못된 방향, 주석 경계). 실환경: 세 편집기에서 노드 2·3개 선택 후 정렬, 주석 박스 생성, Undo/Redo 후 위치.

### G2 설계와 구현 결과 (2026-12-05)

확인한 사실: 액션은 문맥 하나(`EditorAction::Context`)만 가지고, 실행 함수는 어느 문맥에서 눌렸는지 모른다. 같은 기능이 `Graph.*`·`Animator.*`·`MaterialEditor.*`로 따로 등록되어 있었고 기본 키는 이미 같았다.

비교한 안: 편집기별 액션 유지(완료 기준 미충족), 종속 액션이 대표 액션의 키를 따르는 공유(편집기마다 액션 약 10개 반복), 액션 하나에 여러 문맥(실행 함수가 편집기를 분기), 전역 액션(Delete·C가 다른 패널과 충돌). E1·E2에서 그래프 편집기가 늘어나므로 상위 문맥 안을 택했다.

구조:

- `EShortcutContext::NodeGraph`와 `GetParentContext()`. GraphEditor·MaterialEditor·AnimatorGraph의 상위가 NodeGraph이고 나머지는 Global이다. `ProcessShortcuts`는 현재 문맥부터 상위 문맥을 따라 Global 전까지 검사한다. 하위 문맥 액션이 우선하고, 키가 맞은 액션은 실행 불가여도 키를 소비한다(기존 지역 규칙과 같다). 충돌 검사는 기존처럼 같은 문맥끼리만 한다.
- `GraphCommon/Public/GraphCanvasCommands.h`: 세 편집기가 구현하는 명령 인터페이스. 편집기는 포커스된 프레임에 `MarkActiveCanvas()`를 불러 대상이 된다.
- 공용 액션(NodeGraph, ID는 기존 `Graph.*` 유지): 정렬 6, `Graph.Duplicate`, `Graph.Delete`, `Graph.CreateComment`, 새 `Graph.ResetView`(F, 편집기 안 프리뷰 뷰포트가 대상이면 프리뷰 카메라를 맞춘다).
- 삭제한 액션: `Animator.Align*` 6개, `Animator.DeleteSelection`, `Animator.ResetView`, `MaterialEditor.Delete/Duplicate/CreateComment/ResetView`. 전역 `Viewport.Focus`의 GraphPanel·Animator 분기도 지웠다.

계획과 달라진 점: 대상 편집기를 `ImGuiManager`의 포커스 패널로 찾으려 했으나, 편집기 안의 우클릭 메뉴가 열리면 포커스가 팝업으로 옮겨 가서 메뉴의 `ACTION_MENU_ITEM` 실행이 대상을 잃는다. 그래서 마지막으로 포커스된 그래프 편집기를 기억하는 방식으로 바꿨다. 단축키는 그래프 편집기가 포커스된 때만 NodeGraph 문맥에 닿으므로 대상이 어긋나지 않는다.

동작 변경: Animator에 포커스가 있을 때 Ctrl+D·C가 더 이상 전역 액션(씬 엔티티 복제 등)으로 넘어가지 않는다. Material에도 정렬 단축키(Shift+W/S/A/D/H/V)가 생겼다. 편집기별로 바꿔 저장한 `Animator.*`·`MaterialEditor.*` 단축키 설정은 적용되지 않는다(`Graph.*` 설정은 유지).

제외: 툴바 공용화는 완료 기준에 없고 편집기별 도메인 버튼과 섞여 있어 보류한다. 노드 추가(Space)도 공용화할 수 있으나 범위 밖이다.

후속 후보: 리소스 편집기 공통 Undo·Redo·Save는 9개 편집기가 `ResourceEditorInterface`로 같은 처리를 하므로 `ResourceEditor` 상위 문맥으로 묶을 수 있다. 편집기별 Save 처리 함수 차이와 플러그인 편집기의 `PanelScope` 동작을 먼저 확인해야 한다. 키만 같고 의미가 다른 액션(Delete·F·Space·F2의 다른 도메인 사용)은 묶지 않는다.

검증: `ShortcutManagerCheck`에 상위 문맥 실행, 범위 밖 문맥, 실행 불가 상위 액션의 키 소비, 지역 액션 우선을 추가했다.

### E1 구현 결과 (2026-12-05)

- `ResourceEditor/AIGraphEditor`(패널 이름 `AI Graph Editor`): `.bamaifsm.json`·`.bamaibt.json`을 콘텐츠 브라우저에서 열면 읽기 전용 그래프로 보인다. 데이터는 엔진 에셋 Desc(`AIStateMachineAsset`·`AIBehaviorTreeAsset`)를 그대로 읽는다(1절 원칙 2).
- FSM: Any 노드 + 상태 노드(시작 상태는 배지·주황 헤더, 본문은 Task 요약), 전환은 출력 → 입력 화살표(Any 전환은 보라색). 핀은 왼쪽 입력·오른쪽 출력 한 쌍만 둔다(Animator의 4방향 핀은 E2에서 필요해지면 검토).
- BT: 부모 출력 하나에서 자식 입력으로 연결하고, 같은 부모 아래 자식 순서(우선순위)를 `#n` 배지로 보인다. 종류별 헤더 색(Selector·Sequence·Decorator·Task).
- 배치: Desc의 `editorPosition`이 하나라도 있으면 그대로 쓰고, 없으면 자동 배치한다(FSM 4열 격자, BT 왼쪽 → 오른쪽 트리, 잎을 위에서부터 놓고 부모는 자식 가운데). 노드를 끌어 옮길 수 있으나 저장하지 않는다(E2).
- PIE 강조: 선택한 엔티티(또는 부모)의 `AIControllerComponent`가 이 에셋을 쓰면 그것을, 아니면 씬에서 이 에셋을 쓰는 첫 컨트롤러를 관찰한다. FSM은 현재 상태, BT는 루트 → 실행 중 Task 경로의 노드와 링크를 강조한다. 런타임 이름으로 Desc 노드를 찾는다.
- 세부 정보 창(왼쪽): 디버그 대상 엔티티, `Instantiate` 실패 원인(실행할 수 없는 에셋도 구조는 표시), 선택한 상태·전환(우선순위·필요 결과·조건 목록)·BT 노드의 내용.
- 단축키: `EShortcutContext::AIGraphEditor`(상위 NodeGraph). 공용 액션 중 화면 맞춤(`Graph.ResetView`)만 지원하고 나머지는 보기 전용이라 실행하지 않는다(키는 소비). 툴바에 화면 맞춤 버튼.
- 로캘: `Editor.AIGraph.csv`, `ResourceEditor.AIGraphTitle`.
- 알려진 제약: 같은 두 상태 사이 전환이 여럿이거나 양방향이면 선이 겹친다. 경로 정규화를 매 프레임 컨트롤러마다 한다(컨트롤러가 많으면 캐시).

### E2 구현 결과 (2026-12-05, 완료)

4단계로 나눠 각 단계를 검증한다: ① 편집 틀(Undo·저장·노드 위치) ② 속성 패널 편집 ③ 구조 편집(추가·삭제·연결·자식 순서) ④ 저장 전 검증·PIE 반영 정책.

- 1단계(구현·사용자 확인, 커밋 `71952b2c`):
  - Undo 단위는 FSM·BT Desc 사본(`ResourceDocumentHistory<DocumentSnapshot>`). 드래그·입력이 끝난 프레임에 한 건으로 기록한다(다른 리소스 편집기와 같은 규칙).
  - 노드를 끌면 `editorPosition`에 반영한다. 캔버스는 위치를 정수로 내리므로 문서 값의 내림과 비교해, 소수 위치가 저장된 파일을 열어도 수정됨으로 보이지 않는다.
  - 자동 배치는 문서를 불러올 때 문서에 쓴다(열자마자 수정됨으로 보이지 않게). Undo/Redo는 문서 위치를 캔버스에 다시 적용한다(G1 후속에서 확인한 Material 문제와 같은 원인 방지).
  - 단축키: `AIGraph.Undo`·`AIGraph.Redo`·`AIGraph.Save`(AIGraphEditor 문맥). 읽기 전용 대상은 저장·위치 기록을 하지 않는다.
  - 저장은 지금 검증 없이 쓴다(`shortcut:` 주석). FSM Any 노드 위치는 저장하지 않는다.
- 2단계(구현·사용자 확인): 세부 정보 창 편집.
  - 상태·BT 노드 이름: 입력을 마칠 때 한 번 바꾸고 참조(전환 from/to, 시작 상태, 자식의 parent)를 함께 고친다. 빈 이름·중복·`*`는 알림 후 거부한다.
  - FSM 상태: 시작 상태 지정, Task 종류·매개변수. 전환: 우선순위, 필요한 Task 결과, 조건 목록 추가·삭제·편집(계획 문서 3절 "조건은 선택한 전환의 속성 패널에서 목록으로 편집"과 같다).
  - BT: Decorator 반전·조건, Task 종류·매개변수. 노드 종류 변경은 구조 편집(3단계)에서 다룬다.
  - Task·Condition 종류는 `AIDecisionTypeRegistry::GetTaskTypes`·`GetConditionTypes`(엔진에 추가, 이름순)에서 고른다. 내장 타입은 쓰는 매개변수만, 게임 모듈 타입은 모든 매개변수를 보인다. 키는 예약 인지 키 4개와 에셋 키에서 고른다.
  - 선택이 없을 때 Blackboard 키 목록(이름·종류·기본값, 추가·삭제)을 편집한다. 키 이름을 바꿔도 참조는 바뀌지 않으며 검증 경고로 드러난다.
  - 편집 후 `Instantiate` 검증 결과를 세부 정보 창 경고로 바로 보인다.
- 3단계(구현·사용자 확인): 구조 편집.
  - 빈 캔버스 우클릭: FSM 상태 추가, BT Selector·Sequence·Decorator·Task 추가(바로 실행 가능한 기본값). 화면 맞춤.
  - 노드·링크 우클릭과 `Graph.Delete`: 선택한 상태·전환·BT 노드·연결 삭제. 지운 상태를 잇는 전환은 함께 지우고, 지운 BT 노드의 자식과 연결을 끊은 자식은 부모 없는 노드로 남는다(연결 전까지 검증 경고).
  - 연결: FSM 출력 핀(상태·Any) → 상태 입력 핀으로 전환 생성, BT 부모 출력 핀 → 자식 입력 핀으로 부모 지정(이미 부모가 있으면 옮기고 마지막 자식이 된다). 같은 전환 중복, 자기 자신·자손을 부모로, Decorator 두 번째 자식은 거부하고 사유를 툴팁으로 보인다.
  - BT 노드 종류 변경(자식이 있으면 Task, 둘 이상이면 Decorator 불가)과 자식 순서 위·아래 이동. 구조가 바뀌면 목록을 부모 우선 전위 순서로 다시 정렬한다.
  - 정렬(`Graph.Align*`)은 캔버스 위치를 옮기고 다음 프레임 위치 동기화로 한 건 기록된다.
  - 노드 ID가 목록 위치이므로 구조 변경·Undo 후 선택을 이름으로 다시 고른다.
- 4단계(구현·사용자 확인): 저장·PIE 정책. 2026-12-05 사용자 결정으로 둘 다 A안.
  - 저장: 실행할 수 없는 에셋도 저장하고 `Instantiate` 오류를 경고 알림으로 보인다(저장 차단·확인 창 안은 채택하지 않음).
  - PIE: 저장이 성공하면 PIE 장면에서 같은 에셋을 쓰는 `AIControllerComponent`의 `runtime.loadedAssetPath`를 비워 다음 Tick에 다시 읽게 한다. 시작 상태·빈 Blackboard로 다시 시작하며, 실행할 수 없는 에셋이면 그 AI는 멈추고 오류 로그가 남는다.

## 5. 위험과 미확인 사항

- G1 회귀: 세 편집기 실환경 확인이 필요하다(정렬, 주석, 화면 맞춤, Undo 후 위치). Material은 정렬 방식이 늘어나며 의도된 동작 변경이다.
- G2: 확인 완료. 액션 하나는 문맥 하나만 가지므로 상위 문맥(NodeGraph)으로 확장했다(4절 G2 항목).
- E2가 가장 크다. 노드 그리기·연결 처리·속성 패널은 새로 작성한다. Animator 수준의 정렬 외 기능(리라우트 등)은 넣지 않고 시작한다.
- 중복 판단 중 본문까지 비교한 것은 정렬·화면 초기화·선택 읽기뿐이다. G1 착수 시 나머지 함수를 비교해 L1 범위를 확정한다.
- `NodeEditorUI::DrawNodePalette`는 `GraphRegistry`를 받으므로 AI 편집기에서는 그대로 쓸 수 없을 수 있다.

## 6. 마무리와 후속 토의 (2026-12-06)

### 6.1 결과

- 계획한 단계(A4·B1·G1·G2·B2·E1·E2·B3)를 모두 마쳤다. AI 쪽 결과와 B3 결정, 추가 단계 B5(로직 그래프로 Task 작성, `GraphEvent`)는 [AIDecisionPlan.md](../AI/AIDecisionPlan.md) 3.1·3.2절에 있다.
- 그래프 편집기 4개(GraphPanel, MaterialEditor, AnimatorGraphPanel, AIGraphEditor)는 모두 `ResourceEditorInterface`와 `GraphCommon::GraphCanvasCommands`를 상속한다. 정렬·주석·화면 맞춤·선택 읽기·컨텍스트 전환(G1)과 공통 단축키(G2)는 공유하고, 데이터 반영·연결 규칙·Undo·속성 패널은 편집기별로 둔다(1절 결정 그대로).

### 6.2 G3 1차 측정 (정적 비교, 2026-12-06)

- 대상: `GraphPanelNodeEditor.cpp`(1112줄)와 `MaterialEditorCanvas.cpp`(1074줄). 둘 다 `Engine::Graph`를 그린다.
- 같은 이름의 함수가 약 18개다: `DrawNode`, `DrawLinks`, `DrawPinValue`, `DrawCommentNode`, `DrawRerouteNode`, `HandleConnections`, `GetConnectionPins`, `FindPinId`, `DuplicateSelection`, `DeleteSelectedElements`, `BreakAllNodeLinks`, `InsertRerouteNodeOnLink`, `CreateCommentBoxFromSelection`, `OpenAddNodeMenu`, `PinColor`, `ReserveEditorIds`, `ReadSelection`, `ResetCanvasView`, `AlignSelectedNodes`.
- 공백을 제외한 15자 넘는 줄 중 다른 파일에 똑같이 있는 줄은 약 21%다. 복사 후 따로 고쳐 온 상태로 보이며, 한쪽 버그 수정이 다른 쪽에 반영되지 않는 위험이 있다.
- 줄 일치율은 대략적인 지표다. 함수별로 의도된 차이(셰이더 미리보기, 실행 디버깅 등)와 갈라진 버그를 구분하는 분석은 하지 않았다. G3 착수 시 그 분석부터 하고 공용 범위를 정한다.
- Animator·AI 편집기는 데이터 모델이 달라 G3 대상이 아니다.

### 6.3 토의: 여러 편집기를 합친 복합 편집기·패널

사용자 질문(2026-12-06): 블루프린트 편집기처럼 여러 편집기를 합친 복합 편집기·패널을 만드는 방안. 결론은 **지금은 만들지 않고 이대로 마무리한다**(사용자 확정).

두 가지 해석으로 나눠 판단했다.

1. 한 창에서 여러 종류의 그래프를 탭으로 여는 그래프 작업 공간
   - 편집기 틀과 공통 동작·단축키는 이미 G1·G2로 공유한다. 새로 얻는 것은 창이 탭으로 모이는 정도이고, ImGui 도킹으로 지금도 할 수 있다.
   - 비용: 서로 다른 툴바·속성 패널·Undo 방식(GraphPanel 자체 방식, 나머지 `ResourceDocumentHistory`)과 미리보기·디버깅 기능이 한 클래스에 섞인다. 1절 결정의 근거가 그대로 유효하다.
2. 블루프린트처럼 하나의 대상을 중심으로 관련 그래프를 모아 보는 편집기
   - 실제 필요가 드러난 방향이다. B5에서 적 하나에 AI 에셋(FSM·BT)과 로직 그래프를 각각 다른 편집기에서 편집하고, 이벤트 이름(예: `Attack`)을 두 곳에 문자열로 따로 적는다. 오타는 편집기에서 드러나지 않고 PIE에서 Task Failure로만 나타난다.
   - Unreal 블루프린트 편집기는 블루프린트 클래스 에셋이 여러 그래프를 소유하기 때문에 성립한다. 이 엔진에는 그런 에셋이 없고, AI 에셋과 그래프는 엔티티의 두 컴포넌트(`AIControllerComponent`, `GraphBindingComponent`)로만 묶인다.

대신 필요할 때 적용할 작은 후속안(미구현, 우선순위 미정):

- 인스펙터 경고: 한 엔티티에 AI 컨트롤러와 그래프 바인딩이 함께 있으면, AI 에셋의 `GraphEvent` 이름에 대응하는 `<이름>.Enter`·`<이름>.Tick` 사용자 이벤트가 그래프에 있는지 검사해 경고한다. 이름 오타 문제를 해결한다.
- 인스펙터의 AI 에셋·그래프 경로 옆 "편집기로 열기" 동선(이미 있는지는 확인하지 않았다).
- 필요하면 AI 작업용 도킹 배치(AI 그래프 편집기 + GraphPanel).

재검토 조건: 프리팹이 적 같은 행동 단위 에셋 역할을 맡고 그 단위로 작업하는 일이 잦아질 때. 그때는 새 편집기보다 PrefabEditor 안에 참조 그래프를 탭으로 보여 주는 방식을 먼저 검토하며, 그래프 그리기는 지금 편집기 코드를 재사용한다. `PrefabEditor`(`Editor/Source/ImGui/PrefabEditor`)의 구조는 확인하지 않았다.

G3는 이 토의와 별개다. 화면 구성을 바꾸지 않고 내부 중복만 줄이므로 어느 방향에서도 유효하다.
