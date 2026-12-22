# 기능별 시연·실습 안내

[사용자 가이드](README.md) | [English](DemoAndTutorials.en.md) | [개발기](https://bamowl.com/dev)

> 검토 기준: `b75a19b5` (2026-12-23 KST). 샘플 파일 및 관련 구현을 확인한 안내입니다. 이 문서에서 실행 확인을 명시하지 않은 예시는 따라 할 수 있는 실습이며 최신 실행 성공의 기록이 아닙니다.

## 처음 시작한다면

1. [시작하기](GettingStarted.md)의 빌드와 실행 절차를 따른다.
2. Project Hub에서 새 테스트 프로젝트 또는 저장소의 샘플이 있는 프로젝트를 연다.
3. Content Browser에서 씬을 찾고 열어 Scene View와 Game View를 구분한다. 원본 샘플을 편집할 때는 Save As로 복사한 파일을 사용한다.
4. PIE의 시작·정지와 Undo/Redo를 확인한다. 편집 결과를 저장하기 전에 참조와 변경 상태를 확인한다.

아래 샘플은 저장소의 `Assets/Samples/` 아래에 존재하는 씬이다. 각 샘플이 포함된 프로젝트의 Assets 루트를 기준으로 열어야 한다. 별도의 개발용 DemoProject는 공개 엔진 저장소의 필수 의존성이 아니다.

## 기능별 실습

| 기능 | 실습 및 기대 결과 | 상세 안내 |
| --- | --- | --- |
| 씬·엔티티 편집 | 테스트 씬에서 Cube 생성, Transform 이동, Ctrl+Z/Redo로 위치 복원, PIE 진입·종료 | [Editor Workflow](EditorWorkflow.md) |
| 에셋·프리팹 | 모델을 임포트해 씬에 배치, Prefab 생성 후 인스턴스 두 개 배치, 인스턴스 오버라이드와 원본을 구분 | [Asset Workflow](AssetWorkflow.md) |
| 렌더링·성능 관찰 | `BaselineLab/BL_Material.bamscene.json`을 열어 카메라를 고정, Metrics 및 Render Graph Viewer에서 패스별 비용과 중간 결과 확인 | [Rendering](Rendering.md) |
| 머티리얼·셰이더 그래프 | `ShaderGraphLab/ShaderGraphLab.bamscene.json`에서 테스트 재질의 파라미터 하나 수정, Preview·Scene/Game View 비교 | [Material Editor](MaterialEditor.md) |
| 지형·식생 | `BaselineLab/BL_Terrain.bamscene.json` 또는 `Baseline/NatureValley.bamscene.json`의 복제본에서 지형 브러시·식생 레이어 조작, 지형과 식생 변화를 Undo로 복원 | [Terrain & Landscape](TerrainAndLandscape.md) |
| 물·환경 | `BaselineLab/BL_Water.bamscene.json` 또는 `EnvironmentLab/EnvironmentWater.bamscene.json`에서 수면·반사·거품 확인; 물 파라미터는 하나씩 변경 | [Rendering](Rendering.md) · [Terrain](TerrainAndLandscape.md) |
| 2D·UI | 테스트 프로젝트에서 Sprite와 Tilemap, Canvas를 배치하고 Game View에서 정렬·카메라·UI 확인 | [2D 게임 제작](GameDevelopment2D.md) · [UI](UIWorkflow.md) |
| 물리·애니메이션 | 바닥과 콜라이더가 있는 오브젝트로 PIE에서 충돌 확인; Animator 상태 전환과 타임라인 프리뷰를 비교 | [Physics](Physics.md) · [Animation](Animation.md) |
| 그래프·VFX | Logic Graph 또는 VFX 에셋을 복제해 이벤트·파라미터 변경, Preview 또는 PIE로 결과 확인 | [Visual Scripting](VisualScripting.md) · [VFX](VFX.md) |
| AI·MCP | 라이브 연결 확인 → 씬 조회 → 임시 엔티티 생성 → 상태와 캡처 확인 → Undo. 동적 패널 명령은 스키마를 조회한 뒤 복제 에셋에서 실행 | [MCP 가이드](TerminalConsoleAndAIGuide.md) |
| 독립 실행 | Build Profile에서 Windows Client를 패키징하고 Editor 없이 실행해 시작 씬과 리소스 참조를 확인 | [Build & Packaging](BuildAndPackaging.md) |

## 실제 시연 자료

2026-12-23 Windows DX12 Release 에디터의 별도 DemoProject에서 촬영했다. 영상은 실제 화면을 크롭·자막 처리하고 음성을 제거했다. 아래는 확인된 기능만 기록한다.

### 1. 게임뷰 — Nature & Water

![폭포와 호수의 실제 게임뷰](../Images/Tutorials/nature-game-view.gif)

[MP4 영상 (9초)](../Images/Tutorials/nature-game-view.mp4) · [물·환경 사용법](Rendering.md)

PIE에서 Game View를 활성화하고 폭포·수면·식생을 관찰한 뒤 정지했다. 에디터 UI가 아닌 게임뷰 영역만 크롭했다. 짧은 시연은 간헐 깜빡임의 해결 또는 모든 프레임의 안정성을 입증하지 않는다.

### 2. Scene Edit History — 생성·Undo

![임시 엔티티 생성과 Undo](../Images/Tutorials/mcp-scene-undo.gif)

[MP4 영상 (10초)](../Images/Tutorials/mcp-scene-undo.mp4) · [에디터 기본 작업](EditorWorkflow.md)

1. 실제 MCP stdio 연결로 현재 씬과 Dirty 상태를 확인한다.
2. 임시 엔티티를 만들고 Hierarchy에서 선택한다.
3. Undo를 한 번 실행한다. 실제 시연에서 적용 단계 1, 씬 Dirty=false, Redo 가능 상태가 확인됐다. 원본 씬은 저장하지 않았다.

### 3. MCP 동적 도구 — Particle Editor

![파티클 에디터에서 방출률 변경 후 문서 Undo](../Images/Tutorials/mcp-particle-undo.gif)

[MP4 영상 (13초)](../Images/Tutorials/mcp-particle-undo.mp4) · [파티클·VFX](VFX.md) · [MCP 가이드](TerminalConsoleAndAIGuide.md)

실제 MCP stdio 클라이언트에서 DemoProject에 연결했을 때 76개 도구(정적 59, 동적 17)를 확인했다. 활성 플러그인에 따라 구성은 달라진다.

| 순서 | 네이티브 MCP 호출 | 관찰 결과 |
| --- | --- | --- |
| 1 | `particle_get_state({})` | 열린 이펙트의 두 이미터 조회 |
| 2 | `editor_ui_focus_panel({"panelId":"Particle Editor","openIfClosed":true})` + `particle_transport({"action":"play"})` | 패널 프리뷰 재생 |
| 3 | `particle_edit_emitter({"action":"modify","index":1,"emissionRate":195})` | 두 번째 이미터 방출률 65 → 195 |
| 4 | `editor_ui_history({"panelId":"Particle Editor","action":"undo","steps":1})` | 65 복원, isDirty=false |

이 예시는 이미 열린 VFX_SubUVArcLightning.bameffect.json이 대상이었다. 원본 리소스에 저장하지 않았다. 다른 에셋에서는 particle_get_state로 인덱스와 현재 값을 먼저 확인한다.

### 4. Material Editor — 독립 프리뷰

![머티리얼 에디터의 프리뷰 모형과 파이프라인 설정](../Images/Tutorials/material-preview.gif)

[MP4 영상 (20초, 핵심 구간 편집)](../Images/Tutorials/material-preview.mp4) · [고해상도 정지 화면](../Images/Tutorials/material-preview.png)

[머티리얼 에디터 사용법](MaterialEditor.md). Content Browser에서 .bammat.json을 열거나 MCP의 editor_ui_open_asset로 열고, 셰이더·파이프라인 설정과 프리뷰를 함께 확인한다. 촬영에서는 금속 재질의 셰이더볼 → 큐브 → 구체 → 셰이더볼 프리뷰를 비교하고 타깃 포커스와 줌을 확인했다. 원본 재질은 수정하지 않았다.

[시연 자료 기록 및 크레딧](../Images/Tutorials/README.md)

## 시연 자료를 읽는 법

- 게임 화면: 최종 Game View 또는 독립 Client 출력에 집중한다. 에디터 UI는 별도 사용법 영상에서 보여 준다.
- 에디터 화면: 실제 패널·속성창·분할 영역을 넓히고 UI 글자를 키워 재촬영했다. 작업 전 → 동작 → 결과 → Undo 또는 재확인 순서로 보는 것이 좋다. 작은 화면에서는 MP4를 전체 화면으로 재생할 수 있다.
- 성능 비교: 동일 씬·카메라·해상도·빌드·옵션에서 측정한 경우만 수치를 직접 비교한다. 평균 GPU 시간과 전체 FPS는 동일한 지표가 아니다.
- 영상은 실제 녹화인지, 정적 스크린샷인지 구분한다. 최신 전체 실행이나 타 플랫폼 지원을 확인하지 않은 예시에는 그러한 보장을 하지 않는다.

기술적 설계와 문제 해결 사례는 [BamOwl 개발기](https://bamowl.com/dev)에서 읽을 수 있다.
