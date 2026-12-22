# GraphPanel: ImGui 노드 편집 패널

2026-10-24 보완: 현재 GraphPanel에는 GraphFile JSON 저장/로드와 제한된 HLSL 생성·컴파일 호출이 있다.
이 문서의 초기 패널 작성 범위와 최신 코드의 존재, 실제 Editor·GPU 검증을 구분한다.
후속 선택은 [DevelopmentPriorities.md](../../Plans/Roadmap/DevelopmentPriorities.md), 책임 분류는 [SourceOrganizationGuidelines.md](../../Guidelines/SourceOrganizationGuidelines.md)를 따른다.

## 구현 범위와 검증 상태

`ImGuiInterface`를 상속한 `GraphPanel`을 기본 패널에 등록했다.
기존 Console·Metrics 패널처럼 `m_Open`, `m_Focused`, `m_Hovered`, `m_Name`과
번역 제목 뒤의 고정 `###GraphPanel` ID를 사용한다.
창 메뉴의 `Panels → Graph`에서 다시 열 수 있다.

화면 편집에는 [imgui-node-editor](https://github.com/thedmd/imgui-node-editor)를 사용한다.
언리얼 엔진 블루프린트 수준의 노드·핀·연결선 렌더링, 노드 이동, 캔버스 줌/패닝, 실행선 펄스 애니메이션(`ed::Flow`)과 그룹 노드(`ed::Group`)를 확장이 담당한다.
자료형, 연결 개수, 데이터 순환과 기본값 검증은 기존 Engine API가 담당한다.
공통 기반과 실행 제한은 `Docs/GraphFoundation.md`를 참고한다.

로직 그래프 우측의 노드 입력, 연결 정보, 변수와 실행 설정은 `EditorUI`의 공용 인스펙터 속성 표를 사용한다. 입력 핀의 `GraphValue`는 `ReflectionPropertyDrawer`에서 자료형별로 그린다. 벡터는 인스펙터와 같은 축별 입력을 사용해 폭이 좁으면 세로로 배치된다. 축 버튼은 해당 축을 0으로 초기화하고, 그래프의 기본값 복원 버튼은 입력 핀 전체의 재정의를 제거한다. 연결된 입력은 편집을 막고 값 적용·복원은 그래프 API와 기존 문서 이력을 거친다.

## 의존성

- `Editor/CMake/NodeEditor.cmake`에서 CMake FetchContent로 `imgui-node-editor` 공식 소스를 가져온다 (`bam_imgui_node_editor`).
- 최신 `develop` 브랜치를 사용하며, 기존 `imgui::imgui`와 직접 링크하여 예제 빌드 충돌 및 백엔드 의존성을 배제한다.
- Editor만 `imgui-node-editor`를 링크한다. Engine 그래프 자료형에 확장 라이브러리의 ID나 헤더를 추가하지 않는다.

## 파일별 책임

- `Editor/Source/ImGui/GraphPanel/Public/GraphPanel.h`: 패널과 두 도메인의 편집 문서 상태.
- `Private/GraphPanel.cpp`: 창, 도구 모음, 속성, 진단과 그래프 편집 API 호출.
- `Private/GraphPanelNodeEditor.cpp`: imnodes 컨텍스트, 노드·핀 표시와 연결·선택 이벤트 변환.
- `Public/GraphNodePalette.h`: UI와 독립적인 호환 후보 조회·검색 및 노드 생성과 연결의 일괄 적용.
- `Private/GraphPanelExecution.cpp`: 실행 미리보기와 추적, 노드에 표시할 최근 관측값 조회.
- `ImGuiManager.cpp`: 기존 패널과 같은 생성·등록 경로.
- `Resources/Data/Localization/Editor.csv`: `GraphPanel.*` 한국어·영어 문구.
- `Engine::GraphRegistry::GetTypes()`: 도메인 필터와 정렬을 적용한 노드 추가 목록.

각 문서는 Engine 그래프와 imnodes 컨텍스트를 소유한다. Logic과 Shader의 데이터·위치·선택·화면 이동은 독립적이다.
Engine의 노드·연결 ID는 64비트이며 imnodes는 `int` ID를 사용한다.
Engine ID를 잘라서 변환하지 않고, 노드·핀·연결마다 고유한 편집용 ID를 별도 발급하여 대응시킨다.
편집용 ID 공간이 부족하면 모델을 변경하기 전에 오류로 거부한다. 삭제한 편집용 ID도 재사용하지 않는다.

패널이 숨겨지면 마우스 해제 프레임을 놓칠 수 있다.
다시 표시할 때 위치·화면 이동을 메모리 문자열로 옮긴 뒤 UI 컨텍스트를 재생성하여 드래그 상태를 정리한다.
선택은 모델과 ID 대응이 남아 있는 항목에 복원한다. 삭제 후에도 같은 방식으로 UI 내부 참조를 정리한다.
이 과정은 파일 저장이 아니며 그래프 문서 자체를 교체하지 않는다.
이전 imnodes 컨텍스트는 패널을 그린 뒤 복구하며, 종료 시 패널의 `Free()`에서 소유 컨텍스트를 해제한다.
기존 ImGuiManager는 패널을 해제한 다음 ImGui를 종료한다.

## 조작과 확인할 결과

그래프 캔버스와 오른쪽 패널 사이의 세로 스플리터로 너비를 조절한다. 오른쪽 패널은 위에 선택한 노드·링크의 속성을, 아래에 변수·진단·실행 추적을 표시한다. 두 영역은 독립적으로 스크롤하며 가로 스플리터로 높이를 조절한다. 드래그한 선호 크기는 워크스페이스에 저장되며, 창을 잠깐 줄이면 표시 크기만 제한한다.

두 경계를 끝까지 드래그해 맞은편 영역을 다시 조작할 수 있는지 확인한다. 좁은 도킹 창과 UI 배율 2.0x에서도 좌우 패널이 가로로 넘치지 않아야 한다. 창 축소 후 복원과 에디터 재시작으로 크기를 다시 확인하고, 캔버스 줌·노드 선택·리소스 피커와 우측의 입력·스크롤을 확인한다.

로직 그래프에서 에셋을 직접 받는 입력은 노드 본문과 우측 속성 표에서 공용 경로 피커를 연다. 대상은 오디오 원샷·BGM, 파티클·복합 VFX 생성, 프리팹 생성, 씬 전환, CSV 데이터 테이블 로드다. 각 입력은 호환 파일만 목록과 드롭 대상으로 받는다. 검색어에 파일명이나 가상 경로 일부를 입력할 수 있으며 `/`와 `\`를 모두 지원한다.

선택한 가상 URI는 기존 문자열 입력값으로 저장된다. 같은 에셋은 입력을 변수로 승격한 뒤 여러 노드에 연결해 공유할 수 있다. 연결된 입력에서는 선택을 잠근다. 같은 이름의 다른 폴더 파일, 한글 경로, 잘못된 종류 드롭, 기본값 복원·Undo, 저장 후 다시 열기, 캔버스 줌 상태의 팝업과 실제 노드 실행을 확인한다.

핀 우클릭 메뉴에서 호환 노드를 추가해 바로 연결하거나, 해당 핀에 연결된 와이어를 모두 해제할 수 있다. 연결되지 않은 데이터 입력은 기본값으로 복원할 수 있다. 변수로 승격하면 현재 입력값을 초기값으로 보존하고 읽기 노드를 그 핀에 연결한다.

1. `Logic`을 선택하고 `노드 추가`에서 `Core.Float`, `Math.AddFloat`, `Logic.FloatResult`를 추가한다.
   목록은 현재 도메인의 레지스트리 정의에서 생성된다. Shader 전용 노드는 Logic 목록에 없어야 한다.
2. 노드 몸체를 드래그해 겹치지 않게 배치하고, 가운데 버튼 드래그로 화면을 이동한다.
   `화면 초기화`는 이동만 초기화하며 노드 배치는 유지해야 한다.
3. 선택하지 않은 `Core.Float` 노드 안에서 `value`를 2로 편집한다. 오른쪽 속성에서도 편집할 수 있다.
   `Math.AddFloat.b`를 3으로 편집한다. 입력하지 않은 필수 값은 `값 지정`으로 0 등 표시된 값을 명시할 수 있다.
4. `Core.Float.result → Math.AddFloat.a` 연결을 만들고,
   `Math.AddFloat.result → Logic.FloatResult.value`를 연결한다.
   입력 핀에서 출력 핀 방향으로 드래그해도 모델에는 출력→입력으로 저장해야 한다.
5. 연결된 입력은 노드 안에서 기본값 편집 대신 관측값을 표시하고 오른쪽 속성의 편집은 비활성화되어야 한다.
   연결 편집만으로 계산하지 않는다. Start.exec를 FloatResult.exec에 연결한 뒤 실행하면 값을 계산한다.
   실행 조작과 추적은 GraphExecution.md의 절차를 따른다.
6. 연결선을 선택하고 `Delete` 또는 속성의 `연결 해제`를 누른다.
   연결이 제거되고 이전 입력 재정의나 정의의 기본값을 다시 편집할 수 있어야 한다.
7. `Flow.Branch.condition`에 Float 출력을 연결하거나, 입력에 두 번째 소스를 연결하거나,
   Add 노드들로 데이터 순환을 만든다. 후보 핀에 머무를 때 오류가 표시되고,
   놓았을 때 기존 연결을 보존하면서 새 연결을 거부해야 한다.
8. `Core.Float.result`를 빈 캔버스에 놓으면 검색창이 있는 호환 노드 목록이 열려야 한다.
   `add`를 검색하면 `Math / AddFloat / a`와 `Math / AddFloat / b`가 표시되고,
   선택한 입력에 새 노드가 자동 연결되어야 한다. 입력 핀에서 시작하면 연결 가능한 출력 후보를 표시한다.
   다른 노드 몸체·연결선·잘못된 핀이나 캔버스 밖에 놓으면 추가 팝업을 열지 않는다.
   팝업에서 Esc 또는 바깥 클릭으로 취소하면 노드와 연결이 생기지 않아야 한다.
9. Ctrl 또는 드래그 상자로 여러 노드·연결을 선택하고 삭제한다.
   선택 노드의 부속 연결도 정리되며, 숫자 입력 중 Delete가 그래프 삭제로 전달되지 않아야 한다.
10. Shader로 바꾸어 `Shader.ColorOutput.color`의 Float4 값을 편집한다.
    로직 전용 노드는 목록에 없어야 하며, Float 출력을 color에 연결하면 거부해야 한다.
11. Logic으로 돌아오거나 패널을 닫았다 다시 연다. 데이터·배치·화면 이동·선택이 보존되고,
    이전에 잡고 있던 드래그가 남지 않아야 한다. 언어를 바꿔도 같은 패널·속성 ID를 사용해야 한다.
12. 패널 밖의 창에서 Delete를 누르거나 다른 창에서 시작한 마우스 드래그를 캔버스 위로 옮긴다.
    그래프가 임의로 삭제되거나 이동하지 않아야 한다.
13. 상단 추가 버튼과 우클릭 메뉴에서도 이름·타입 키·분류·설명으로 검색한다.
    영문 대소문자를 구분하지 않으며 공백으로 구분한 모든 단어가 일치해야 한다.
    검색 결과는 도메인 제한을 유지하고 핀에서 시작한 경우 호환 핀의 키·표시 이름도 검색한다.
14. Bool·Int·Float·Float2/3/4·String(`std::string`, 2026-11-01 확장)의 미연결 입력을 노드 안에서 편집한다.
    필수 입력은 경고와 `값 지정`을 표시하며, 보이는 0이 자동으로 저장되어서는 안 된다.
    숫자나 문자열을 편집하는 동안 노드가 함께 이동하거나 Delete가 노드를 삭제하지 않아야 한다.
    우측 속성 표에서도 각 타입을 편집한다. 한·영 및 UI 배율 1.0x/2.0x에서 폭을 줄였을 때 벡터 축과 핀 전체 복원 버튼이 겹치지 않아야 한다.
    벡터 축을 한 번 드래그한 뒤 `Ctrl+Z`로 직전 값까지 복원되는지, 축 초기화와 핀 전체 복원이 각각 기대한 값을 적용하는지 확인한다.
15. Start → FloatResult를 연결하고 실행하여 데이터 연결의 입력·출력에 `= 값` 표시를 확인한다.
    미평가 핀은 `관측값 없음`이며 Shader에는 실행 결과가 없다.
    값을 편집하거나 실행 상태를 초기화하면 이전 관측값을 지워야 한다.

편집에 성공할 때 전체 구조 진단을 갱신하며, `검사` 버튼으로도 다시 확인할 수 있다.
마지막 편집 오류는 하단에 노드 ID·핀 키와 함께 표시한다.
Engine의 기본 진단 문구와 실행 추적 오류는 CSV를 통해 한국어·영어로 표시한다.
진단에 붙는 노드 유형·핀 식별자는 보존하며, 등록되지 않은 외부 오류 상세는 원문을 유지한다.

## 사용자 노드

사용자 코드가 패널의 `RegisterNode(GraphNodeDefinition)`를 호출하면 해당 도메인의 추가 메뉴에 반영된다.
엔진 어노테이션 노드는 생성 시 리플렉션에서 추가한다. 별도 모듈은 `RegisterReflectionNodes`로 등록한다.
목록은 Category / DisplayName으로 표시하며 Tooltip과 고정 타입·핀 키도 검색할 수 있다.
핀에서 시작한 목록은 방향·정확한 자료형·ObjectType·연결 개수 제한을 Engine::Graph::CanConnect로 확인한다.
Float와 Float3 같은 암묵적 변환이나 기존 연결의 자동 교체는 없다.
호환 핀이 여러 개면 핀별로 항목을 표시하여 사용자가 연결할 곳을 선택한다.
후보 조회는 팝업을 열 때 수행하며 검색 입력은 준비된 후보를 필터링한다.
선택하면 그래프 복사본에서 생성과 연결을 검증한 뒤 함께 적용한다. 실패하면 원본 데이터와 ID를 보존한다.
Object 입력은 타입이 맞는 연결만 허용하고 기본값을 입력할 수 없다.
어노테이션과 기본 제어 흐름의 정의는 `Docs/GraphReflection.md`를 참고한다.
등록 결과의 `Succeeded()`를 반드시 확인한다. 별도의 메뉴 항목 등록은 필요 없다.
속성 창과 노드 내부 편집은 Bool·Int·Float·Float2·Float3·Float4·String을 지원한다.
실행 함수나 셰이더 생성 함수의 등록까지 제공하는 API는 아니다.

노드의 읽기 전용 값은 최근 2,048개 실행 기록에 남은 마지막 관측값이다.
실행하지 않은 분기의 현재 값이나 실시간 계산 결과를 보장하지 않는다.
추적을 한 번 훑어 프레임의 표시용 값을 구성하며 핀마다 기록 전체를 검색하지 않는다.
과거 기록을 선택해도 노드 값이 그 시점으로 되감기지는 않는다. 선택 기록의 값은 오른쪽 추적에서 확인한다.

## 사용자 실행 명령

기존 의존성 설정이 있는 빌드 디렉터리에서 실행한다.
Editor 빌드는 기존 `GenerateLocalization` 작업을 통해 CSV의 번역 JSON도 갱신한다.

```powershell
cmake -S . -B out/build/engine-reflection-unified -DBAMENGINE_BUILD_GRAPH_CHECK=ON -DBAMENGINE_BUILD_REFLECTION_CHECK=ON -DBUILD_TESTING=ON
cmake --build out/build/engine-reflection-unified --config Debug --target Editor GraphPaletteCheck GraphFoundationCheck GraphReflectionCheck
ctest --test-dir out/build/engine-reflection-unified -C Debug -R '^Graph(Palette|Foundation|Reflection)Check$' --output-on-failure
```

`GraphFoundationCheck`에 도메인별 목록, 정렬과 사용자 노드 노출 검사를 추가했다.
`GraphPaletteCheck`에는 양방향 후보, 여러 호환 핀, 실행·데이터 연결 개수, 정확한 객체 타입·벡터 크기,
검색과 실패 시 생성·연결·ID 보존 검사를 작성했다. 두 검사는 작성 상태이며 이번 작업에서 실행하지 않았다.
이는 위의 실제 UI 입력·배치·도킹 검증을 대신하지 않는다.

## 남은 범위

Logic 실행·추적 미리보기의 사용법은 `Docs/GraphExecution.md`에 기록한다.
초기 패널 단계 이후 GraphFile을 이용한 JSON 저장/로드와 제한된 셰이더 생성·컴파일 호출이 추가돼 있다.
저장 후 재실행·실패 보존·미지원 노드·셰이더 교체 실패와 실제 GPU 출력은 별도 검증해야 한다.

### 저장 범위와 미저장 표시 (2026-11-17)

- 파일에 저장되는 것은 `Engine::Graph`(노드·연결·입력값·변수)와 노드의 에디터 메타데이터(`GraphNode::PositionX/PositionY/HasPosition`, `Comment`)다. 메타데이터 필드는 `ALLOW_MISSING`이라 예전 파일도 열린다. 위치가 없는 예전 노드는 3열 격자에 배치하고, 그 배치를 로드 시점의 저장 기준에 포함한다.
- 주석 박스(`Core.Comment`)는 엔진 기본 노드다. 제목은 `GraphNode::Comment`, 크기는 리터럴 전용 `Size`(Float2) 입력값이며 `Size`는 노드 전체가 아니라 노드 에디터의 그룹 영역 크기(`ed::NodeState::GroupSize`)다. 실행기와 셰이더 컴파일러는 주석을 건너뛴다.
- 캔버스 위치는 매 프레임 `ed::GetNodePosition`에서 문서로 반영하며(`Graph::SetNodePosition`, 0.5px 미만 차이는 수정 아님), 노드 에디터 상태를 `imgui.ini`에 저장하지 않는다(`SettingsName = nullptr`). 그래서 캔버스 화면 이동·확대는 재실행 시 기억되지 않는다.
- 각 도메인에서 Graph 리비전 변경을 편집 이력에 기록한다. 미저장 판정은 미확정 편집과 이력의 현재 상태 ID를 저장 기준점과 비교한다. Logic·Shader 중 하나라도 다르면 창 제목 `*`, 앱 종료 확인, 다른 에셋 열기 차단이 적용된다. 노드 이동·주석 제목·주석 크기 조절도 미저장으로 표시된다.
- 로드에 실패하면 단계와 원인을 알림으로 표시하고 기존 문서·대상 경로를 유지한다(`ReportLoadFailure`).
- 데이터 핀 원은 노드 테두리 위에 반쯤 걸쳐 그린다(행을 그린 뒤 테두리 좌표에서 `PinRect`/`PinPivotRect` 선언). 핀 색은 연결 여부와 무관하게 타입 색으로 불투명하게 표시하고, 연결 상태는 와이어로 구분한다. 실행 핀은 노드 안쪽에 둔다. 캔버스 이동은 휠 클릭 드래그이며, 우클릭은 컨텍스트 메뉴 전용이다(`CreateEditorContext`).
- 파일 열기는 메뉴와 Ctrl+O 모두 `RequestOpenDocument()`를 거치며, 어느 도메인이든 미저장이면 교체 확인 모달을 띄운다. 콘텐츠 브라우저와 편집기 내부 열기는 공통 저장·버리기 확인을 사용한다. 이미 열린 Logic·Shader 파일을 다시 열면 해당 문서로 이동한다. 패널을 닫으면 양쪽 문서를 해제하며, 저장을 선택하면 두 도메인의 미저장 변경을 모두 처리한다.
편집 메뉴·퀵액세스·Ctrl+Z·Ctrl+Y는 활성 Logic/Shader 문서만 복원한다. 복원 시 노드·핀 뷰와 캔버스 컨텍스트를 다시 만들고 기존 디버그 실행을 종료한다.
현재 씬 연결 검토 대상은 GraphBindingComponent이며, 과거 GraphComponent와 Python GraphCompiler 실험을 같은 경로로 취급하지 않는다.

## 콘텐츠 브라우저에서 그래프 이동·이름 변경

- `GraphBindingComponent.graphFile`을 저장된 씬·프리팹과 편집 이력에서 갱신한다. 검증과 `GraphSystem`은 같은 해석기를 사용하며 프로젝트 URI, 상대 경로와 레거시 `.json`의 `.bamgraph.json` 대체를 지원한다.
- **지연 ID 해석 (2026-12-07, 사용자 빌드·전체 검사 통과 보고):** 씬·프리팹 저장에는 `ResourceReferences` 선로드 목록과 별도로 `AssetPathReferences` 매핑을 둔다. `GraphBindingComponent.graphFile`의 경로 힌트와 에셋 ID를 엔티티 영속 ID·컴포넌트·속성에 연결한다. 로드 중 힌트 경로가 같은 ID를 가리키면 유지하고, 다르면 ID로 현재 URI를 찾아 해당 필드만 갱신한다. ID 누락·중복은 문서 로드를 실패시켜 다른 그래프를 경로 폴백으로 선택하지 않는다. 매핑이 없는 기존 문서와 리졸버 미준비 상태는 기존 `ResolveGraphPath` 동작을 유지한다.
- 이는 씬을 다시 열 때의 로드 경로를 위한 첫 직접 참조 소비자다. 이동·Undo/Redo의 기존 참조 검사와 경로 재기록은 아직 유지하며, 마이그레이션과 다른 직접 경로 소비자를 연결한 뒤에만 제거 여부를 판단한다.
- 실행기는 기존 그래프 데이터와 변수·시작 상태를 유지한다. 디버그 콜백은 현재 실행 상태의 전체 파일 경로를 읽는다. 파일 기록이 성공한 뒤 이동 및 재기록된 그래프의 템플릿 캐시만 무효화한다.
- 편집기의 중단점은 전체 경로로 구분하며 파일과 함께 이동하고 파일 Undo/Redo로 복원된다. 열린 그래프의 내용 자체를 갱신해야 하거나 미저장 상태면 파일 작업을 차단한다.
