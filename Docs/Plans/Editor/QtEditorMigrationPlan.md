# Qt 에디터 도입 및 ImGui 단계적 대체 계획

- 작성일: 2026-11-29
- 상태: **보류 (2026-12-16).** Q0~Q3과 Q4-1(Console)까지 실험한 뒤 중단했다. 코드는 `main`에 병합하지 않고 원격 브랜치 `qt-experiment`(`f6b634c2`)에 보존한다. 아래 2절 이하 현황은 계획 작성 당시의 정적 조사다.
- 보류 결정과 근거: [9. 보류 결정](#9-보류-결정-2026-12-16)
- 관련 문서: [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md) 14·19절(로캘·입력·UI 패턴), [EditorUXTestGuidelines.md](../../Testing/EditorUXTestGuidelines.md), [EditorPluginArchitecturePlan.md](EditorPluginArchitecturePlan.md), [ImGuiDevelopmentPlan.md](ImGuiDevelopmentPlan.md), [MultiPlatformAndRHIExpansionPlan.md](../../Build/MultiPlatformAndRHIExpansionPlan.md), [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md)

## 1. 목표와 방향

- 목표: 에디터의 창 프레임, 폼·목록형 패널, 모달을 Qt로 옮기고, 즉시 모드가 적합한 커스텀 편집기는 ImGui로 남기는 **하이브리드**.
- 방향 결정 근거: 전면 대체는 마지막 단계의 비용 대비 이득이 가장 낮다. 처음부터 "ImGui 전부 제거"를 목표로 두지 않는다. 이 판단은 Q1 스파이크 결과에 따라 바꿀 수 있다.
- 비목표: Engine과 Client의 UI 변경(런타임 UI는 ECS 위젯이며 ImGui 의존이 없다), 비Windows 에디터 이식, 한 번에 여러 패널 동시 이관.

## 2. 현황 (정적 확인)

| 항목 | 확인한 사실 |
|---|---|
| ImGui 규모 | `Editor/Source/ImGui`가 약 71,000줄. `ImGui::` 호출 6,955회(`.cpp`). 패널 폴더 23개: AnimatorGraph, AssetReference, BuildProfile, Console, ContentBrowser, Graph, Hierarchy, History, Inspector, Metrics, NetworkProfiler, PanelLifecycleProbe, PluginManager, PostProcess, PrefabEditor, ProjectHub, ResourceEditor, Settings, TerrainEditor, TilemapEditor, Timeline, ToolBar, Viewport |
| ImGui 의존 범위 | Engine은 ImGui를 쓰지 않는다(`Engine_Includes.h` 한 곳만 확인). Editor만 `imgui`, `imgui-node-editor`, `imguizmo`를 링크한다(`Editor/CMakeLists.txt`). Editor 소스 45개 파일이 imgui를 include한다. |
| 기존 Qt 뼈대 | `Editor/Source/Qt/Public/QtManager.h`와 `Private/QtManager.cpp`(80줄). `BAM_ENABLE_QT_EDITOR` 정의 뒤에 있고 `QMainWindow` 하나를 `Show()`한다. `vcpkg.json`에 `qt-editor` 기능(`qtbase`)이 있다. 현재 어디에도 연결되어 있지 않다. |
| Qt 빌드 설정 | `Editor/CMake/QtBuild.cmake`: `Qt6::Widgets`, `QT_NO_KEYWORDS`, `AUTOMOC OFF`. `Q_OBJECT`를 쓰려면 AUTOMOC을 다시 켜야 한다(`ImplementationLog.md` 2026-11-17). |
| 뷰포트 | RHI 텍스처를 `ImGuiManager::GetImGuiTextureID(...)`로 ImGui 이미지로 표시한다(`SceneViewportPanel.cpp`). |
| 도킹 | ImGui Docking과 멀티 뷰포트(`ViewportsEnable`)를 사용한다(`ImGuiManager.cpp`). |
| 액션과 단축키 | 모든 단축키가 `ShortcutManager`/`EditorActionRegistry`에 중앙화되어 있다(AGENTS.md 11절). |
| 로캘 | `LOCAL()`과 CSV 원본(`Editor/Resources/Data/Localization/Editor.*.csv`)이 중심이다. |

## 3. 방향 비교 (AGENTS.md 9절)

| 기준 | ImGui 유지 | Qt 전환 |
|---|---|---|
| 노드 그래프, 타임라인, 커브 편집기, 기즈모 | 즉시 모드가 적합하며 구현되어 있다. | `QGraphicsView`나 Qt Quick으로 재작성해야 하며 가장 비싸다. |
| 폼, 트리, 리스트, 모달, 메뉴 | 직접 그려야 해서 정렬, IME, 접근성이 약하다. | `QTreeView`, `QFormLayout`, 네이티브 메뉴로 이득이 크다. |
| 한글 IME, 텍스트 편집, 접근성, DPI | 한계가 있다. | 강점이다. |
| 입력과 이벤트 루프 | SDL 하나로 일관된다. | Qt와 SDL을 연결해야 하며 위험이 가장 크다. |
| 빌드와 배포 | 가볍다. | Qt DLL 배포, 빌드 시간(vcpkg `qtbase`는 오래 걸린다. 일반 지식), 라이선스 확인이 필요하다. |

권고: **하이브리드.** Qt는 창 프레임(메뉴, 툴바, 상태줄, 도킹), 폼·목록형 패널, 모달을 맡는다. ImGui는 노드 그래프, 타임라인, 커브 편집기, 기즈모, 뷰포트 오버레이, 디버그 HUD에 남긴다.

## 4. 단계별 계획

각 단계는 앞 단계가 통과해야 시작한다. 한 번에 한 패널만 옮기고, 실패해도 이전 단계로 되돌릴 수 있게 유지한다.

| 단계 | 내용 | 완료 기준 | 사용자가 확인할 것 |
|---|---|---|---|
| **Q0 결정 게이트** | Qt 라이선스(LGPL 동적 링크 조건 또는 상용) 확정, `qt-editor` 기능으로 vcpkg 빌드 시간·크기 측정, Editor Debug 빌드의 Qt Debug/Release CRT 혼용 여부 확인 | 라이선스와 빌드 환경 결정이 문서에 기록됨 | `qtbase` 설치 후 `QtManager::Show()`가 창을 띄우는지 |
| **Q1 스파이크 (go/no-go)** | 뼈대 `QMainWindow` 중앙에 네이티브 자식 창을 만들고 그 `HWND`에 DX12 스왑체인을 붙여 삼각형을 그린다. 입력을 `InputManager`로 연결하는 방식을 확정한다. | 뷰포트 렌더링이 Qt 창 안에서 동작한다. **안 되면 중단하고 방향을 재검토** | 리사이즈, 포커스, DPI, 우클릭 마우스 캡처(카메라 이동)가 현재와 같은지 |
| **Q2 입력 브리지** | Qt의 키, 마우스, 휠, IME를 `InputManager`로 변환한다. 단축키는 `QShortcut`/`QAction`에 직접 바인딩하지 않고 `ShortcutManager`의 중앙 평가 경로를 통과한다(규칙 11). `QAction`은 표시와 힌트용이다. | 단축키 설정 창의 재바인딩과 충돌 감지가 그대로 동작 | 텍스트 입력 중, 모달 중 단축키 차단 |
| **Q3 하이브리드 셸** | Qt가 메인 창, 메뉴, 툴바, 상태줄, 도킹을 담당한다. 기존 ImGui 패널 전체는 중앙의 단일 ImGui 호스트 영역에서 그대로 동작한다. 메뉴는 `EditorActionRegistry`에서 `QAction`으로 생성한다. 로캘은 CSV 그대로 `QString::fromUtf8(LOCAL(...))`로 쓰며 `.ts` 파일은 도입하지 않는다. | 현재와 동일한 기능이 Qt 프레임 안에서 동작한다. | Editor UX 회귀, 레이아웃 저장·복원(`EditorWorkspace`) |
| **Q4 첫 패널 이관** | 폼·목록형부터: Console, History, BuildProfile, PluginManager, Settings, ProjectHub 모달 → Hierarchy(트리 모델) → ContentBrowser | 이관한 패널이 같은 기능을 하고 해당 ImGui 코드가 삭제됨. 한 번에 한 패널 | 패널별 UX 체크리스트, 키보드·IME·DnD |
| **Q5 Inspector** | 리플렉션 기반 속성 위젯 팩토리(타입별 `QWidget` 생성), `SceneEditHistory` 연동, 에셋 피커 | 모든 컴포넌트 속성 편집과 Undo/Redo가 현재와 같음 | 컴포넌트 전수 편집, 멀티 선택 |
| **Q6 커스텀 편집기 판단** | 노드 그래프(`imgui-node-editor`), 애니메이터 그래프, 셰이더 그래프, 타임라인, 커브, Terrain·Tilemap 편집기를 Qt로 재작성할지 ImGui로 유지할지를 스파이크로 결정 | 각각에 대한 결정과 근거가 문서화됨 | 같은 편집 속도와 정확도 |
| **Q7 정리** | ImGui를 필요한 곳(오버레이, 기즈모, 디버그 HUD, Q6에서 유지한 편집기)에만 남기고 의존을 정리 | 남긴 ImGui 범위가 이 문서에 명시됨 | |

## 5. 규칙 적용 (AGENTS.md 11·12절)

- **로캘**: 키와 CSV 원본을 유지한다. 번역 JSON은 직접 수정하지 않는다. 새 표시 문구는 CSV에 행을 추가한다.
- **입력과 단축키**: Qt의 키 이벤트는 `InputManager`로 변환해 `ShortcutManager`의 중앙 평가 경로를 거친다. 패널에서 `QKeyEvent`로 하드코딩하지 않는다.
- **UI 일관성**: `EngineEditorClientGuidelines.md` 19절의 규칙(모달 버튼 순서 `[취소] [확인]`, 파괴적 확인 버튼의 Danger 색, 검색창 힌트·클리어·Escape, 빈 상태 문구, 더블클릭과 우클릭 동작)을 Qt 위젯에서도 동일하게 구현한다. 스타일은 QSS나 팔레트로 옮기고 `EditorStyle.json`의 영속화를 Qt 쪽으로 매핑한다.
- **검증**: `EditorUXTestGuidelines.md`의 3계층(정적, 헤드리스 CTest, 실환경)을 따른다. Qt의 `offscreen` 플랫폼으로 헤드리스 UI 테스트를 할 수 있다고 알고 있으나 이 프로젝트에서 검증하지 못했다.

## 6. 위험과 열린 결정

- **입력과 이벤트 루프(최대 위험)**: 현재 SDL이 창과 입력을 모두 처리한다. SDL3는 외부 창의 입력을 받지 않으므로 Qt 입력을 `InputManager`로 번역하는 계층이 필요하다. SDL3가 외부 `HWND`로 창을 만들 수 있는지는 확인하지 못했다.
- **뷰포트 오버레이**: `ImGuizmo`와 디버그 렌더링은 ImGui 컨텍스트가 필요하다. 뷰포트 위 투명 ImGui 오버레이로 유지할지 기즈모를 재구현할지는 Q1 스파이크로 정한다.
- **전환 기간의 DnD**: ImGui 패널과 Qt 패널 사이의 에셋 드래그 앤 드롭은 두 체계가 모두 이해하는 공통 페이로드 형식이 필요하다.
- **에디터 플러그인**: `PanelPluginGenerator`가 ImGui 패널을 생성한다. Qt 패널용 템플릿이 필요하며, 같은 Qt 버전·CRT로 빌드해야 하는 ABI 제약이 핫리로드와 맞물린다.
- **빌드**: `Q_OBJECT`를 쓰면 AUTOMOC을 다시 켜야 하고 빌드가 느려질 수 있다. 시그널·슬롯 대신 람다 연결만 쓰는 방식(`QT_NO_KEYWORDS` 유지)을 권한다.
- **Qt 라이선스(미결정)**: LGPL 동적 링크 조건을 지킬지 상용 라이선스를 쓸지 Q0에서 정한다.
- **목적(결정됨)**: 에디터는 ImGui처럼 부드럽고 즉각적인 반응을 우선한다. 이 기준에 따라 Qt 전환을 보류했다(9절).

## 7. 미검증·확인 필요 항목

- Qt 6 버전과 vcpkg 포트 상태, 빌드 시간과 배포 크기, 라이선스.
- SDL3의 외부 `HWND` 창 생성과 입력 수신, 멀티 뷰포트와 Qt 창의 상호작용.
- 71,000줄 중 폼형과 커스텀형의 정확한 비율(규모 추정은 폴더 이름 기준이며 줄 수 전수 분류는 하지 않았다).
- 기존 에디터 UX 회귀 항목 전체(`EditorUXTestGuidelines.md`)를 읽지 않았다.
- 이 문서의 모든 현황은 정적 읽기 결과이며 빌드와 실행은 하지 않았다.

## 8. 갱신 규칙

각 단계를 마치면 `ImplementationLog.md`에 변경과 실제 검증 결과를 기록하고 이 문서의 단계 표에 상태를 반영한다. 사용자가 방향을 바꾸면 1절을 먼저 갱신한다.

## 9. 보류 결정 (2026-12-16)

- **결정**: Qt 전환을 중단하고 ImGui 에디터를 유지한다. ImGui에서 불편한 점(예: 한글 IME)은 ImGui 안에서 개선한다.
- **보존 위치**: 원격 브랜치 `qt-experiment`(`f6b634c2`). Q0~Q3 통과 결과(`85fb9afe`)와 Q4-1 `QtConsoleDockWidget`·`QtConsoleDockCheck`(CTest 미실행), 실험 중 수정(`AA_DontCreateNativeWidgetSiblings`, 툴팁 대기 400ms)을 포함한다.
- **근거 (사용자 실환경 확인)**:
  - Qt 셸 안에 SDL·DX12 자식 창을 넣는 하이브리드 구조에서는, 중앙 호스트 크기가 바뀔 때(도킹 경계 드래그, 창 크기 변경, 패널 분리·재도킹) Qt 메뉴바·툴바·콘솔·푸터가 하얗게 깜빡였다.
  - Qt가 먼저 다시 배치되고 DX12 스왑체인은 다음 프레임에 `ResizeBuffers`(GPU 대기 포함)로 따라가므로, 넓어진 영역에 1~2프레임 늘어난 화면이나 잔상이 보였다.
  - SDL 창 크기 동기화를 끊는 실험에서 깜빡임이 줄어, SDL·DX12 리사이즈 경로가 주원인으로 좁혀졌다. `DXGI_SCALING_NONE`은 늘어남은 없앴지만 Qt 요소 깜빡임을 다시 키워 되돌렸다.
  - 최종 형태(Q7)에서도 뷰포트와 커스텀 편집기는 DX12·ImGui 자식 창으로 남으므로, 같은 프레임 어긋남이 구조적으로 반복된다. 한 스왑체인에 모두 그리는 ImGui 수준의 즉각성은 기대하기 어렵다고 판단했다.
- **재검토 조건**: ImGui로 해결하기 어려운 요구(한글 IME·대형 텍스트 편집·접근성 등)가 실제 불편으로 확인되고, 크기 변경 시 1프레임 어긋남을 감수할 수 있을 때. 이때는 DX12 창을 Qt 안에 넣지 않는 별도 창 도구(설정·프로젝트 허브 등)부터 범위를 줄여 검토한다.
