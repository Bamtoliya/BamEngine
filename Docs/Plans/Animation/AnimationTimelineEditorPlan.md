# 애니메이션·이펙트·노티파이 통합 타임라인 에디터 개발 계획 (Animation & FX Timeline Editor Plan)

- 작성일: 2026-11-03 (갱신일: 2026-12-22)
- 상태: Phase 1~5 기본 기능 구현. 확인한 동작과 미검증 항목은 8.5~11절에 기록한다. 편집 씬 격리, Animator 복원, 프리뷰 발동 규칙과 독립 Client 통합 검증은 [파이프라인 개선 계획](AnimationPipelineIntegrationPlan.md)을 따른다.
- 공통 기준: [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md), [SourceOrganizationGuidelines.md](../../Guidelines/SourceOrganizationGuidelines.md)
- 연계 계획: [AnimatorGraphPlan.md](AnimatorGraphPlan.md) (Phase 5 AnimNotify 및 독립 프리뷰), [EngineDevelopmentPlan.md](../Roadmap/EngineDevelopmentPlan.md) 4절(파티클 시스템), [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md) (P3/P4)

---

## 1. 목적과 필요성

캐릭터 액션(공격, 점프, 스킬 등)과 게임플레이 비주얼을 제작할 때, 애니메이션의 특정 타격 순간에 칼날의 궤적 파티클(Slash FX), 발디딤 먼지 파티클, 타격 사운드가 프레임 단위로 정확하게 일치해야 합니다.

현재 BamEngine은:
1. **PIE 종속성:** 에디터가 정지(Non-PIE) 상태일 때는 `m_Runtime->Update`가 호출되지 않아 파티클과 애니메이션이 실시간으로 재생되거나 루프를 돌지 못합니다.
2. **이펙트-애니메이션 연동 도구 부재:** 애니메이션 클립의 특정 시간(Time/Frame)에 파티클 이펙트나 사운드를 시각적으로 배치하고, 타임라인을 마우스로 앞뒤로 긁어가며(Scrubbing) 확인할 수 있는 전용 에디터 창이 없습니다.

본 계획의 목표는 언리얼 엔진의 **Persona / Montage Editor**와 유니티의 **Animation Window**를 벤치마크하여, **비-PIE 상태에서도 실시간 시뮬레이션이 가능한 프리뷰 루프**를 구축하고, 애니메이션 타임라인 위에서 키프레임·노티파이·파티클 이펙트를 한눈에 편집할 수 있는 **통합 애니메이션 & FX 타임라인 에디터(`AnimationTimelinePanel`)**를 구축하는 것입니다.

---

## 2. 핵심 아키텍처 및 설계 원칙

```mermaid
flowchart TD
    subgraph CoreEngine["코어 런타임 & 데이터 모델"]
        Clip["AnimationClip\n(본 변환 키프레임)"]
        Montage["AnimMontage / TimelineAsset\n(클립 + 노티파이 트랙)"]
        Notify["AnimNotifyEvent\n(타입, 시간, 본 소켓, 파티클/사운드)"]
        Montage --> Clip
        Montage --> Notify
    end

    subgraph PreviewPipeline["독립 프리뷰 & 실시간 루프"]
        EditorLoop["Non-PIE 에디터 루프\n(EditorPreviewUpdate)"]
        PreviewScene["독립 PreviewScene\n(메인 씬 오염 방지)"]
        EditorLoop --> PreviewScene
    end

    subgraph TimelineGUI["AnimationTimelinePanel (통합 저작 패널)"]
        Toolbar["상단 툴바\n(Play / Pause / Loop / Scrub / FPS)"]
        Viewport["중앙 3D 프리뷰 뷰포트\n(그리드, 카메라 회전, 소켓 기즈모)"]
        Timeline["하단 다중 트랙 타임라인\n(시간 눈금자, 노티파이 마커, 드래그 이동)"]
        Inspector["우측 이벤트 인스펙터\n(소켓 본 지정, 파티클 파라미터, 오프셋)"]
    end

    CoreEngine --> TimelineGUI
    PreviewPipeline --> Viewport
```

### 2.1 비-PIE 실시간 프리뷰 파이프라인 (Non-PIE Realtime Preview)
- **메인 씬 격리:** 에디터에서 파티클이나 애니메이션을 루프 재생할 때, 편집 중인 메인 씬(`ActiveScene`)의 오브젝트 상태(Transform, 컴포넌트 데이터)가 변형되거나 저장되지 않은 변경사항으로 오염되면 안 됩니다.
- **`PreviewScene` 기반 독립 시뮬레이션:**
  - 에디터 전용 오프스크린 씬(`PreviewScene`)을 생성하고, 여기에 대상 모델과 파티클 이미터를 인스턴스화합니다.
  - `Application.cpp` 메인 루프에서 PIE가 꺼져 있더라도, 타임라인 패널이 열려 있거나 에디터 뷰포트의 "실시간 프리뷰(Realtime)" 토글이 켜져 있으면 `PreviewScene`에 대해 독립적인 `Update(dt)` 및 파티클/애니메이션 틱을 수행합니다.

### 2.2 노티파이 데이터 모델 (`AnimNotify`)
- **`AnimNotifyEvent` 구조체:**
  - `f32 triggerTime`: 애니메이션 클립 내 격발 시간 (초 단위 또는 0.0~1.0 정규화 비율).
  - `EAnimNotifyType type`: 
    - `Particle`: 특정 본(Bone) 소켓 위치에 파티클 이미터 스폰/활성화.
    - `Sound`: 특정 오디오 클립 재생.
    - `CustomEvent`: 비주얼 스크립팅/C++ 게임플레이 이벤트 브로드캐스트.
  - `std::string socketBoneName`: 부착할 본의 명칭 (예: `"Hand_R"`, `"Foot_L"`, 빈 문자열이면 루트 위치).
  - `vec3 localOffset`, `vec3 localRotation`: 소켓 기준 위치/회전 오프셋.
  - `ResourceHandle<Texture>` / `ResourceHandle<MaterialInterface>` 또는 파티클 프리셋 핸들.
  - `f32 duration`: 지속 시간 (0이면 1회성 버스트 스폰, 0보다 크면 해당 시간 동안 활성화 후 정지).

### 2.3 에디터 창 레이아웃 (`AnimationTimelinePanel`)
- **상단 툴바 (Control Bar):**
  - 재생(`Play`), 일시정지(`Pause`), 정지(`Stop`), 루프 토글(`Loop`).
  - 첫 프레임으로 이동(`|<`), 이전 키프레임(`<`), 다음 키프레임(`>`), 끝으로 이동(`>|`).
  - 현재 시간 및 프레임 표시 (예: `01:24 (Frame 42 / 90)`), 재생 속도 슬라이더 (`0.1x` ~ `2.0x`).
- **중앙 3D 프리뷰 뷰포트 (`PreviewViewport`):**
  - **공통 디퍼드 파이프라인(`ViewportDeferredPipeline`) 기반:** 메인 씬 뷰포트(`SceneViewportPanel`)와 동일한 G-Buffer 생성, PBR 디퍼드 라이팅, SkyAtmosphere/IBL, ACES 톤매핑 후처리를 적용하여 렌더링 퀄리티 및 룩 디벨롭먼트 일관성 유지.
  - **G-Buffer 채널 뷰 지원:** `BaseViewportPanel`의 채널 필터(Albedo, Normal, Roughness, Metallic, Depth 등)를 지원하여 캐릭터 및 머티리얼 디버깅 가능.
  - **에디터 표준 카메라(`EditorCameraController`) 적용:** 자체적인 궤도 계산 대신 표준 카메라 컨트롤러를 탑재하여 `Alt+LMB` 궤도 회전(Orbit), `Alt+MMB` 팬(Pan), `Alt+RMB`/`휠` 줌(Zoom), 우클릭+`WASD` 플라이, `F` 키 모델 중심 자동 포커싱을 완벽히 지원.
  - **독립 프리뷰 씬(`PreviewScene`):** 메인 월드 오염을 방지하기 위해 격리된 경량 `Scene`을 소유하고, 여기에 모델, 바닥 그리드, 노티파이 파티클 이미터를 배치하여 렌더링.
  - **본 소켓 기즈모 및 파티클 위치 시각화:** 캐릭터 본 계층, 부착 소켓 위치 및 파티클 발생 지점 실시간 시각화.
- **하단 다중 트랙 타임라인 (Multi-Track Timeline):**
  - **헤더 눈금자 (Time Ruler):** 프레임/초 눈금 표시 및 타임라인 스크러버(Scrubber) 드래그 바.
  - **트랙 0 (Animation Pose):** 클립 전체 길이, 키프레임 위치 마커.
  - **트랙 1 (FX Track - Particles):** 파티클 스폰 이벤트 마커 (클릭 시 우측 인스펙터에 파라미터 표시, 좌우 드래그로 발생 시점 조절).
  - **트랙 2 (Audio Track):** 효과음 재생 이벤트 마커.
  - **트랙 3 (Notify Events):** 게임플레이 타격 판정/무적 시간 등의 노티파이 마커.
- **우측 디테일 패널 (Event Inspector):**
  - 선택한 노티파이/파티클 이벤트의 상세 속성 편집.

---

## 3. 단계별 개발 로드맵

```mermaid
flowchart TD
    P1["Phase 1: 비-PIE 에디터 실시간 프리뷰 루프 (완료)\n(Application 에디터 틱 분기, 파티클 루프 토글, 씬 뷰포트 실시간 시뮬레이션)"]
    P2["Phase 2: 애니메이션 노티파이 코어 데이터 모델 (완료)\n(AnimNotifyData, ActionTimelineAsset, 소켓 본 계층 바인딩, JSON 직렬화)"]
    P3["Phase 3: AnimationTimelinePanel 기본 GUI (완료)\n(3D 오프스크린 뷰포트, 타임라인 눈금자, 스크러빙, 키프레임 재생기, 3중 스플리터)"]
    P4["Phase 4: 다중 트랙 저작 & 에디터 인터랙션 완성 (완료)\n(FX/카메라 트랙, 노티파이 마커 드래그, 단축키 시스템, 콘텐츠 브라우저 연동)"]
    P5["Phase 5: 런타임 액션 타임라인 재생 시스템 (완료)\n(ActionTimelineComponent, ActionTimelineSystem, 3D 오디오, 파티클 버스트, 카메라 연출)"]

    P1 --> P2 --> P3 --> P4 --> P5
```

---

### Phase 1. 비-PIE 에디터 실시간 프리뷰 루프 (Editor Realtime Simulation)
- **목적:** PIE를 실행하지 않고도 에디터 편집 상태에서 파티클이 지속적으로 방출되고 루프를 돌 수 있는 기반 마련.
- **세부 내용:**
  - `ParticleEmitterComponent`에 `bPreviewInEditor` (에디터 프리뷰 활성화) 플래그 지원.
  - `Application.cpp` 메인 루프 개선:
    - PIE가 꺼져 있을 때(`!PIEManager::Get().IsPlaying()`)에도, `ParticleSystem`과 같은 시각적 프리뷰가 필요한 시스템을 안전하게 업데이트하는 `EditorUpdate(dt)` 진입점 분리.
    - 에디터 메인 뷰포트 상단에 `Realtime (Ctrl+R)` 토글 버튼 추가: 켜져 있으면 에디터 상태에서도 매 프레임 파티클이 자연스럽게 시뮬레이션됨.
- **완료 기준:** PIE 버튼을 누르지 않은 에디터 기본 상태에서 파티클 이미터가 정지해 있지 않고 실시간으로 연속 방출·소멸을 반복한다.

---

### Phase 2. 애니메이션 노티파이 및 몽타주 데이터 모델 (AnimNotify Core)
- **목적:** 애니메이션의 특정 시점에 파티클/사운드/이벤트를 결합하여 저장할 수 있는 에셋 구조 구축.
- **세부 내용:**
  - `AnimNotifyEvent` 구조체 정의 및 리플렉션 등록.
  - `AnimMontage` (또는 `AnimTimelineAsset`, 확장자 `.montage` / `.animtimeline.json`):
    - 베이스 `AnimationClip` 참조.
    - 노티파이 트랙 목록(`std::vector<AnimNotifyTrack>`).
    - 본 소켓 정의(`SocketDefinition`: 대상 본 인덱스/이름 + 오프셋 변환).
  - `AnimationEvaluator` 확장: 특정 시간 `t`를 스크러빙할 때, 직전 시간과 현재 시간 사이에 위치한 노티파이 이벤트를 검출하여 콜백/트리거 발생.
- **완료 기준:** C++ 단위 코드 또는 스크립트에서 애니메이션 재생 시 지정한 프레임(예: 0.5초)에 파티클 스폰 노티파이 콜백이 정확히 1회 호출된다.

---

### Phase 3. `AnimationTimelinePanel` GUI 토대 구축
- **목적:** 애니메이션 클립을 로드하고, 타임라인을 스크러빙하며 공통 표준 3D 뷰포트에서 캐릭터 포즈를 확인하는 전용 창 구축.
- **세부 내용:**
  - 패널 등록: [ImGuiDevelopmentPlan.md](../Editor/ImGuiDevelopmentPlan.md) 규격에 따라 `Editor/Source/ImGui/TimelinePanel/`에 구축.
  - 공통 디퍼드 뷰포트 및 표준 카메라 연동:
    - [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md) 16절 준수.
    - `ViewportDeferredPipeline` 인스턴스(`Timeline_` 접두사)를 소유하여 PBR 디퍼드 라이팅, G-Buffer 채널 분리 뷰, ACES 톤매핑 후처리 지원.
    - `EditorCameraController`를 탑재하여 `F` 키 모델 포커싱, `Alt+LMB` 궤도 회전, `Alt+MMB` 패닝 등 메인 뷰포트와 100% 동일한 조작감 제공.
  - 하단 타임라인 렌더러: ImGui 커스텀 드로우(`ImDrawList`) 기반의 눈금자, 초/프레임 텍스트, 시간 커서(오렌지-레드 스크러빙 라인).
  - 마우스 스크러빙: 타임라인을 드래그하면 즉각 캐릭터의 포즈가 해당 프레임으로 갱신됨.
- **완료 기준:** 패널에서 애니메이션 클립을 선택하면 디퍼드 3D 뷰포트에 PBR 조명을 받는 캐릭터가 나타나고, `F` 키로 포커스되며 타임라인을 마우스로 드래그하는 속도에 맞춰 캐릭터 모션이 전/후진한다.

---

### Phase 4. 다중 트랙 저작 & 에디터 인터랙션 완성 - [완료]
- **목적:** 타임라인 위에서 파티클 이펙트와 사운드를 자유롭게 배치하고, 키보드 단축키 및 콘텐츠 브라우저 연동 완성.
- **세부 내용:**
  - 트랙 UI: 우클릭 컨텍스트 메뉴로 `Add FX Track`, `Add Audio Track`, `Add Camera Shot Track` 지원.
  - 노티파이 마커 및 카메라 샷 블록 드래그 앤 이동:
    - 그랩 시간 오프셋(`m_DragTimeOffset`) 보존으로 마우스 클릭 시 커서 점프 방지.
    - 트랙 캔버스 영역에 `ImGui::InvisibleButton` 배치 및 `NoMove` 동적 플래그로 마커 드래그 시 패널 창 전체가 끌려다니는 버그 원천 해결.
  - `ShortcutManager` 중앙 단축키 등록 (`Timeline.PlayPause`, `Timeline.PrevFrame`, `Timeline.NextFrame`, `Timeline.FirstFrame`, `Timeline.LastFrame`, `Timeline.ToggleLoop`, `Timeline.ZoomReset`, `Timeline.DeleteSelected`).
  - `ResourceEditorInterface` 상속 및 구현: 콘텐츠 브라우저에서 `.actiontimeline.json` 파일 더블 클릭 시 자동 열기 및 로드.
  - 씬 선택 엔티티 동기화 (`SyncFromSelectedEntity`): 씬에서 선택한 캐릭터 엔티티의 모델과 타임라인 에셋을 툴바 버튼으로 즉시 연동.
- **완료 검증:** 에디터에서 타임라인 마커를 자유롭게 이동·삭제하고, 콘텐츠 브라우저 더블클릭 및 씬 동기화 정상 작동 확인.

---

### Phase 5. 런타임 액션 타임라인 재생 시스템 (기본 구현)

- `ActionTimelineComponent`가 에셋 경로와 재생 상태를 관리한다. `ActionTimelineSystem`은 재생 시간을 진행하고 작성 클립이 있을 때 Animator 포즈를 구동한다. Editor와 Client가 이 시스템을 등록한다. [시스템 구현](../Engine/Source/Animation/Timeline/Private/ActionTimelineSystem.cpp) · [Client 등록](../Client/Source/Execution/Private/ClientGameRuntime.cpp)
- 런타임은 사운드 `PlayOneShot`, 본 소켓 기반 Composite VFX 생성, Gameplay의 `CustomEvent` 발행을 처리한다. 직접 `Particle` Notify는 소켓에서 파티클 에셋을 한 번 재생한다([13절](#13-파티클-에셋-노티파이)). 카메라 샷의 기본 동작은 목표 FOV 보간까지이며, 본 포커스·셰이크·종료 시 FOV 복원은 후속이다.
- 8.5절은 PIE의 이벤트 수신과 모듈 핫리로드 검증 결과를 기록한다. 편집 씬 격리, 패널과 런타임의 발동 일치, 참조 검증과 Client 실행의 완료 기준은 [파이프라인 개선 계획](AnimationPipelineIntegrationPlan.md)에 둔다.

---

## 4. 완료 현황 요약

1. **파티클 시스템 기초 (P3, 완료):** 단일 CPU 이미터, 빌보드 렌더러, 파티클 수명/적분 코어 완료.
2. **Phase 1 ~ Phase 4 (에디터 통합 저작 도구, 완료):** 비-PIE 실시간 프리뷰 루프, 다중 트랙 GUI, 스플리터, 마커 드래그, 단축키, 에셋 브라우저 연동 완료.
3. **Phase 5 (인게임 런타임 재생 시스템, 기본 구현):** 액션 클립 구동, 소켓 Composite VFX, 사운드, C++ 이벤트 발행과 카메라 FOV 보간을 연결했다. 기존 확인 범위와 후속 검증은 Phase 5 및 8.5~11절에 기록한다.

## 5. 이펙트 편집기와 공통 UI (2026-11-09)

시간 좌표, 확대·이동, 눈금자, 재생 헤드와 재생 툴바를 `EffectTimelineView`로 옮겨 Particle 및 Composite Effect와 공유한다. ActionTimeline의 노티파이 마커·카메라 샷 편집과 에셋 재생은 기존 패널이 담당한다. 사용자 검증에는 세 창에서 휠·패닝·재생 헤드 위치, 확대 상태에서 포인터 시간 유지, 매우 좁은 폭의 헤더 경계, ActionTimeline의 마커/샷 이동과 기존 파일 재열기를 포함한다.

## 6. 타임라인 시각 규격 통일과 고정 머리 (2026-11-17)

애니메이션 타임라인과 이펙트(통합 VFX·파티클) 타임라인이 같은 규격으로 보이고 같은 규칙으로 조작되도록 공통 기능을 정리했다.

- **공통 모듈 분리:** 시간 축·눈금자·재생 헤드·줌/이동, 트랙 행 시각 규격(배경·그리드·이름 칸·막대·마커), 트랙 머리 칸(`DrawTimelineCorner`), 휠 규칙(`SplitTimelineWheel`), 재생 버튼(`DrawTimelineAction`/`DrawTimelineTransport`)을 `TimelineView.h/.cpp`로 옮겼다. `EffectTimelineView`에는 이펙트 전용 위젯과 편집기 배치만 남긴다.
- **트랙 이름 칸:** 트랙마다 종류 아이콘 하나를 고정 폭 칸 가운데에 두어 모든 행의 이름 시작 위치를 맞췄다. 이름 색은 보통·선택·비활성(음소거·꺼짐) 3단계이며, 노티파이 음소거와 카메라 샷 활성 전환은 행 우클릭 메뉴에서 한다.
- **고정 머리:** 두 타임라인 모두 눈금자와 "트랙" 칸은 바깥 창에 고정하고 트랙 행만 아래 자식 창에서 세로로 스크롤한다. 행은 자식 창이 열려 있는 동안 그려야 그 창의 잘라내기 영역이 적용된다(닫은 뒤 그리면 행이 눈금자를 덮는다).
- **이름 칸 폭 스플리터:** `Editor::SplitterHandle`(자식 창 위에서도 판정, 겹침 비허용)을 눈금자와 행 영역에 걸쳐 먼저 제출하고, `DrawVerticalSplitterLine`으로 창마다 막대를 그린다.
- **입력 규칙:** 막대 칸 휠은 줌, Shift+휠은 좌우 이동, 이름 칸 휠과 Alt+휠은 행 세로 스크롤이다. 트랙 머리 칸의 `+` 버튼으로 트랙 추가 메뉴를 열 수 있어 빈 공간이 없을 때도 트랙을 추가할 수 있다(파티클 편집기는 버튼 없음).
- **재생 바:** 애니메이션 재생 버튼은 등록된 `Timeline.*` 단축키 액션을 실행해, 툴팁 로캘·단축키 힌트·루프 활성 표시가 이펙트 편집기와 같다.
- **남은 한계:** 패널 폭이 매우 좁으면 상단 세 영역의 최소 폭 때문에 가로로 넘칠 수 있다. 이름 칸 폭 조절은 ESC로 취소되지 않는다.

## 7. 콘텐츠 브라우저에서 타임라인과 의존 에셋 이동

- 지원 형식은 프로젝트의 JSON 타임라인(`.bamtimeline.json`, `.actiontimeline.json`, `.actiontimeline`)이다. 씬·프리팹 JSON의 명시적 `ActionTimelineComponent.timelinePath`와 타임라인의 모델·노티파이 사운드·VFX·파티클·메시 파티클 경로를 참조 검사, 빌드 씬 의존성 수집, 이동 및 이름 변경에 연결한다. 노티파이 이름이나 이벤트 태그에 적힌 경로 문자열은 참조로 취급하지 않는다.
- **씬·프리팹 경로 지연 ID 해석 (2026-12-07, 사용자 빌드·전체 검사 통과 보고):** `ActionTimelineComponent.timelinePath`를 씬·프리팹의 `AssetPathReferences`에 연결해 저장 문서를 다시 열 때 ID로 현재 URI를 해석한다. `SceneArchiveCheck`가 JSON·BEVE 씬, 프리팹, 누락·중복 ID를 검사한다.
- **타임라인 내부 경로 지연 ID 해석 (2026-12-07, 사용자 빌드·전체 테스트 통과 보고):** `ActionTimelineAsset`의 모델 및 네 종류 노티파이 경로를 필드 경로와 ID로 기록한다. 오래된 경로는 ID로 복원하며 해석 실패는 후보 객체에서 처리해 기존 리소스 상태를 보존한다. `MeshParticleEffectPath`를 기존 이동 경로 갱신에도 연결했다. `SceneArchiveCheck`에 회귀 사례를 추가했다. 이 단계는 기존 이동 시 참조 검사·문서 재기록을 제거하지 않는다.
- **기존 `.actiontimeline` 이관 제안 (2026-12-07, 사용자 테스트 통과 보고):** JSON 타임라인에도 원문을 유지하는 읽기 전용 직접 경로 ID 제안을 작성한다. 타입이 다른 문서나 바이너리는 제안하지 않는다. `LoadFromFile` 회귀 검사에 대해 사용자가 테스트 통과를 보고했다. 실제 이관 쓰기와 이동 시 전체 참조 검색 제거는 미완료다. [에셋 ID 전환 계획](../Resource/AssetIdentityAndDeferredReferencesPlan.md)
- 파일·저장 참조가 함께 갱신되면 로드된 타임라인과 편집기의 내부 경로, 씬 컴포넌트의 설정/로드 경로와 씬 편집 스냅샷을 갱신한다. 현재 로드된 객체와 핸들 및 재생 상태를 유지한다. 콘텐츠 브라우저 Undo/Redo에도 같은 순서를 사용한다.
- 바이너리 타임라인 내부와 프로젝트 밖 문서를 재작성하는 기능은 후속이다. 그런 타임라인을 로드한 상태에서 내부 의존 경로가 영향받으면 이동을 거부한다. 저장되지 않은 편집과 기존 대상 충돌도 보호한다.
- 완료 확인은 `AssetReferenceCheck`, `EditorHistoryCheck`와 [에디터 실환경 점검](../../Testing/EditorUXTestGuidelines.md#52-tier-3-대화형-ui-점검-체크리스트)에서 판단한다.

## 8. 이벤트 노티파이 수신 경로 (1단계 C++ 모듈 경로 완료 · 2026-11-19)

이벤트 노티파이(`EAnimNotifyType::CustomEvent`, `EventTag`)는 에디터에서 배치·편집할 수 있지만, 게임플레이 쪽에서 받는 경로가 비어 있었다. 8.1~8.4는 착수 전 조사와 권장 방향이고, 8.5가 1단계(C++ 게임 모듈 수신) 구현과 완료 기준이다.

### 8.1 착수 전 상태 (2026-11-19 코드 확인)

- `ActionTimelineSystem`은 노티파이 시점을 지날 때 `ActionTimelineComponent::notifyCallbacks`의 모든 함수를 `(entity, notify)`로 호출한다. 유형과 관계없이 모든 노티파이에 대해 호출하며, 이벤트 노티파이는 콜백 안에서 `Type`·`EventTag`로 구분하는 데이터 표식이다.
- `RegisterNotifyCallback`을 호출하는 코드가 엔진·에디터·GameModule에 없다. 그래프 스크립트에도 이 이벤트를 받는 노드가 없다(그래프 이벤트 전달은 물리 트리거 Enter·Stay·Exit만 있다). 따라서 현재 이벤트 노티파이는 런타임에서 아무 효과가 없고, 에디터 테스트 발동은 이름 토스트만 표시한다.
- 엔진에 구독 핸들로 해제할 수 있는 `EventBus`(`Engine/Source/Core/Event/Public/EventBus.h`)가 있으나 인스턴스와 사용처가 없다.

### 8.2 현재 콜백 방식의 문제

- **해제 수단이 없다.** `notifyCallbacks`는 핸들 없는 `std::function` 벡터다. 핫리로드되는 GameModule DLL이 등록하면 모듈 언로드 뒤에도 내려간 코드를 가리키는 콜백이 남아, 다음 노티파이에서 충돌할 수 있다.
- **등록 시점이 불분명하다.** 콜백이 컴포넌트에 저장되므로 새로 생긴 엔티티마다 등록해야 하고, 중복 등록을 막는 장치가 없다.
- **순회 중 호출된다.** 시스템이 `ActionTimelineComponent` 뷰를 순회하는 도중에 콜백을 호출하므로, 콜백에서 엔티티를 파괴하거나 컴포넌트를 추가하면 순회가 깨질 수 있다.
- `AnimatorComponent::notifyCallbacks`(애니메이션 클립 노티파이)도 같은 구조이므로 같은 결정을 적용한다.

### 8.3 권장 방향

콜백을 컴포넌트에 저장하지 않고, 엔진이 이벤트를 발행하고 받는 쪽이 구독하거나 처리한다. 받는 쪽에 따라 구현이 달라진다.

| 받는 쪽 | 방법 | 장점 | 비용 |
|---|---|---|---|
| C++ 게임 모듈 | 씬 단위로 이벤트를 큐에 쌓고(또는 `EventBus`), 모듈 시스템이 `OnLoad`에서 구독하고 `OnUnload`에서 해제한다. 이벤트 데이터는 `{소유 엔티티, EventTag, 노티파이 이름}`이다. | 핫리로드에 안전하다. 큐로 처리하면 순회 중 구조 변경 문제도 사라진다. | 엔진에 이벤트 타입과 발행 지점을 추가해야 한다. |
| 그래프 스크립트 | 물리 트리거와 같은 패턴으로 `On Action Event(Tag)` 그래프 이벤트 노드를 만들고, `ActionTimelineSystem`이 해당 엔티티 그래프로 전달한다. | 기획자가 코드 없이 "공격 판정 시점"을 연결할 수 있다. | 그래프 노드 등록, 런타임 노드 목록, 에디터 노드 UI가 필요하다. |

- 두 경로를 모두 지원하더라도 **발행 지점은 `ActionTimelineSystem` 한 곳**으로 둔다. 시스템이 이벤트를 한 번 만들고, 모듈 구독자와 그래프 전달이 그것을 받는다.
- 새 경로로 옮긴 뒤 기존 `notifyCallbacks`는 제거하거나 사용 중단으로 표시한다.

### 8.4 착수 전 결정할 사항

- 게임플레이 이벤트를 주로 받는 곳(C++ 게임 모듈 또는 그래프 스크립트)과 먼저 구현할 경로.
- 이벤트를 즉시 전달할지, 프레임 끝에 큐로 모아 전달할지(순회 안전성과 지연 1프레임의 교환).
- 에디터 프리뷰에서 이벤트 노티파이 테스트 발동 시 구독자·그래프까지 전달할지, 표시만 할지.

### 8.5 1단계: C++ 게임 모듈 수신 (2026-11-19)

결정: 먼저 C++ 게임 모듈 경로를 만든다. 순회 중에는 모으기만 하고, 같은 프레임에 씬 갱신이 끝난 뒤 발행한다(지연 없음, 순회 안전). 에디터 프리뷰 테스트 발동은 지금처럼 표시만 한다.

- **구독 창구:** `ActionTimelineEvents::Subscribe/Unsubscribe/Publish/GetSubscriberCount` (`Engine/Source/Animation/Timeline/Public/ActionTimelineEvents.h`). 이벤트 데이터는 `{scene, 소유 엔티티, EventTag, 노티파이 이름, TriggerTime}`이고 핸들러 호출 동안만 유효하다.
- **리스너 소유:** 리스너 목록은 엔진 DLL의 `.cpp`가 소유한다. 범용 `EventBus`를 모듈에서 직접 쓰면 저장소 객체가 모듈 DLL에서 템플릿으로 만들어져, 언로드 뒤 그 저장소를 정리할 코드가 사라진다. 그래서 이 경로에는 쓰지 않았다.
- **발행 지점:** `ActionTimelineSystem`만 발행한다. 씬마다 타임라인 순회 → 지속형 VFX 해제를 마친 뒤 발행하고, 발행 직전에 소유 엔티티가 유효한지 확인한다.
- **발행 조건:** `SystemManager::GetUpdatePhaseMask()`에 Gameplay 페이즈가 있을 때만 발행한다. 에디터 편집 모드의 실시간 프리뷰는 Presentation만 돌리므로 이벤트가 나가지 않는다. PIE와 Client는 발행한다.
- **한 번만 발동:** 노티파이 검출 구간을 `(이전 시간, 현재 시간]`으로 바꿨다. 이전에는 양 끝을 모두 포함해, 시점이 틱 경계에 정확히 걸리거나 일시정지 후 재개하면 같은 노티파이가 두 번 발동할 수 있었다(모든 노티파이 유형 공통). 세션 첫 틱만 0을 포함하고, 루프한 틱은 0부터 다시 포함한다.
- **모듈 수명주기:** `GameModule::OnLoad`에서 구독하고 구독자 수를 로그로 남긴다. `OnUnload`의 첫 단계에서 해제한다. 핫리로드는 `OnUnload → FreeLibrary → LoadLibrary → OnLoad` 순서이므로 리로드 뒤에도 구독은 하나다.
- **기존 콜백:** `ActionTimelineComponent::notifyCallbacks`는 호출 경로를 유지하되 사용 중단 예정으로 표시했다. `AnimatorComponent::notifyCallbacks`는 이번 범위가 아니다.
- **완료 기준과 실행 결과(2026-11-19, `BaselineVerification` 씬 Rogue 엔티티, `x64-ninja-debug`):**
  1. PIE에서 `CustomEvent` 노티파이(0.40초)가 있는 타임라인을 재생하면 지정 시점을 지날 때 `GameModule/ActionEvent` 로그가 한 번 남는다. 루프 타임라인은 한 바퀴에 한 번이다. — 통과(일회·루프 모두 한 줄).
  2. 편집 모드에서 뷰포트 실시간 프리뷰를 켜도 로그가 남지 않는다. — 통과.
  3. GameModule을 핫리로드한 뒤 구독자 수 로그가 `1`이고, 다시 재생할 때 이벤트 로그가 한 번만 남는다. — 통과(로그 문구를 두 번 바꿔 리로드, 최신 문구로 한 줄).
- **핫리로드 빌드 환경:** VS에서 실행한 에디터는 MSVC 환경 변수(`INCLUDE` 등)가 없어 Ninja 빌드 트리의 모듈 자동 빌드가 표준 헤더를 찾지 못했다. `ModuleBuildManager`가 이 경우 `CMakeCache.txt`의 컴파일러 경로에서 VS 설치 경로와 MSVC 버전을 읽어 `VsDevCmd.bat`을 먼저 적용하도록 고쳤고, 위 3번이 이 경로로 통과했다.
- **확인하지 않은 것:** 일시정지 후 재개 시 경계 시점 이중 발동 방지(에디터 UI로는 같은 세션을 재개할 수 없음), Client 실행.
- **남은 범위:** 그래프 스크립트 `On Action Event(Tag)` 노드, 에디터 테스트 발동의 구독자 전달, `AnimatorComponent` 노티파이 이관, 기존 `notifyCallbacks` 제거.

## 9. 지속형 VFX 노티파이와 트랙 종류 (2026-11-19)

- **순간과 지속:** VFX 노티파이의 `Duration`이 0이면 발동 시 에셋을 한 번 재생하고 끝나면 제거한다. 0보다 크면 `TriggerTime`부터 `Duration` 동안 유지한 뒤 해제한다. 트랙에서는 막대로 표시되고 오른쪽 끝을 드래그해 길이를 바꾼다.
- **유지 중 그려지는 것:** 유지 구간에는 `loop`가 켜진 트랙만 계속 활성이다. 무기 트레일처럼 계속 그려야 하는 트랙은 VFX 에셋에서 `loop`를 켠다. `loop`가 꺼진 트랙은 자기 구간에서 끝난다.
- **해제 후:** 새 파티클 방출과 이벤트 연쇄를 중단하고 기존 입자와 트레일은 각 수명까지 갱신한다. 모두 사라진 뒤 완료된다. 조명·사운드·셰이크는 해제 시 정리한다. 이 동작은 일반 1회성 복합 VFX의 종료에도 적용된다.
- **해제 시점:** 에디터는 재생 중 `TriggerTime + Duration`을 지날 때(즉시 발동 테스트는 실제 시간 기준)이며, 되감기·루프 시 모두 정리한다. 런타임은 해제 시간 경과, `Play()`·`Stop()`·타임라인 교체(공격 취소), 소유 엔티티 소멸·비활성, 비루프 타임라인 종료 시 해제하고 일시정지 중에는 유지한다.
- **소켓 대상 소멸:** 기본 `SocketAttachmentComponent`는 대상 엔티티가 사라지거나 Dead가 되면 부착 VFX 엔티티를 파괴하므로, 이 경우 잔존 입자의 자연 소멸이 보장되지 않는다.
- **재생 동기화:** 프리뷰 타임라인의 일시정지·배속은 재생 중 발동한 복합 VFX 시뮬레이션에 반영하며, 즉시 발동 테스트는 독립 시간으로 진행한다. 런타임에서는 지속형만 소유 타임라인의 일시정지·배속을 따른다. 복합 VFX 내부의 재생 중인 사운드 채널은 일시정지·재개하지만 배속에 따른 피치 변경은 지원하지 않는다. 별도의 순간형 Sound Notify는 추적하지 않는다.
- **탐색과 시간 경계:** 타임라인 프레임 이동이나 눈금자 스크럽은 기존 프리뷰 VFX를 지운다. 해당 시각의 과거 파티클·트레일을 재구성하지 않으므로 효과를 확인하려면 시작 전으로 이동해 재생해야 한다. 파티클 트랙의 시작·끝과 복합 효과의 종료를 한 프레임에서 넘어가면 활성 구간과 잔존 구간을 나누어 갱신한다. Notify 해제와 루프 경계는 여전히 프레임 단위이며 정확한 부분 시간 시뮬레이션을 보장하지 않는다.
- **검증 상태:** 위 동기화·잔존 처리와 PIE 인스펙터 재개 버튼은 코드 반영만 했으며 빌드·실행 및 기존 VFX 회귀 검증은 하지 않았다. PIE 전체 일시정지(F6)에서 Realtime Presentation이 켜진 경우의 효과 동기화는 별도 확인이 필요하다.
- **트랙 종류:** 노티파이 트랙은 이펙트·오디오·이벤트 종류를 저장하며 아이콘과 더블클릭으로 만드는 노티파이 유형을 정한다. 종류가 없던 이전 파일은 로드할 때 이름(`Audio`·`Sound`·`Event` 포함 여부)으로 한 번 판정한다.
- **편집 이력:** 저장되는 문서 내용(트랙, 작성 모델, 클립, 길이, 블렌드 아웃)을 스냅샷으로 비교해 조작이 끝날 때마다 한 건으로 기록한다. Ctrl+Z·Ctrl+Y, 편집 메뉴, 퀵액세스 버튼으로 되돌린다. 저장 시점과 같은 상태로 돌아오면 미저장 표시가 사라진다.
- **남은 한계:** 카메라 샷 막대는 선택 시 핸들이 보이지만 길이 조절이 없다.

## 10. 작성 모델·클립 바인딩 (2026-11-19)

소켓 노티파이와 클립 타이밍을 쓰는 타임라인에서 실제로 필요한 것은 스켈레톤(소켓 본)과 애니메이션 클립의 바인딩이다. 작성 모델은 그 바인딩을 저작·확인하는 수단이며, 같은 스켈레톤을 쓰는 다른 캐릭터에도 타임라인을 쓸 수 있다.

- **저장 정책:** 모델·클립이 없어도 저장할 수 있다(카메라 샷·사운드만 있는 타임라인, 모델을 나중에 붙이는 작업 순서). 대신 저장 시 모델 없음, 클립 없음, 스켈레톤에 없는 소켓 본을 알림으로 경고한다.
- **에디터:** 모델이 없으면 뷰포트에 안내를 띄우고 소켓 본 선택을 비활성화한다. 현재 스켈레톤에 없는 소켓 본은 인스펙터에서 경고한다.
- **엔티티에서 열기:** 인스펙터 `ActionTimelineComponent`의 타임라인 경로 필드를 더블클릭하면 공용 리소스 편집기 경로로 타임라인 패널이 열린다. 패널에 미저장 변경이 있으면 버릴지 먼저 확인한다. 같은 일을 하던 "타임라인 에디터에서 열기" 버튼은 `LoadFromFile`을 직접 불러 이 확인을 건너뛰었으므로 제거했다(2026-11-19).
- **런타임:** 재생 세션마다 `ClipName`을 Animator 엔티티(모델 루트)의 연결 모델, 없으면 작성 모델에서 찾아 Animator에 걸고, 타임라인 시간으로 포즈를 계산한다. 클립을 찾지 못하면 경고하고 Animator를 건드리지 않는다. 스켈레톤에 없는 소켓 본은 타임라인을 불러올 때 경고하고 타임라인 엔티티 원점에서 발동한다.
- **남은 한계:** 작성 모델 경로를 실제 경로(`Resource::GetPath()`)로 저장한다. 다른 경로의 저장소나 패키징한 Client에서는 작성 모델을 찾지 못하므로 가상 경로로 바꿔야 한다.

## 11. Animator 넘겨받기·복원과 계층 탐색 (2026-11-19)

- **넘겨받기:** 작성 클립과 스켈레톤이 있을 때만 타임라인이 Animator를 넘겨받는다. 처음 넘겨받을 때 원래 `currentClip`·`currentTime`·`isPlaying`을 보관하고, 재생 중 다시 `Play()`해도 처음 보관한 값을 유지한다. 클립이 없는 타임라인(카메라·사운드 전용)은 Animator를 멈추지 않는다(이전에는 클립 유무와 관계없이 `isPlaying = false`로 만들었다).
- **복원:** `Stop()`, 비루프 종료, 에셋 해제, 새 세션에 클립 없음일 때 보관한 상태로 되돌린다. `Pause()`(같은 세션, 끝나기 전)는 마지막 포즈를 유지한다.
- **블렌드 아웃:** 복원할 때 타임라인의 마지막 로컬 포즈를 `AnimatorComponent::BeginBlendFromPose`로 넘기고, `UpdateAnimatorSkinning`이 기본 포즈를 계산한 직후(레이어 합성 전) smoothstep으로 섞는다. 시간은 타임라인 에셋의 `m_BlendOutTime`(기본 0.2초, 이전 파일은 기본값)이며 타임라인 패널 트랜스포트 바에서 편집한다. 원래 Animator가 정지 상태였으면 섞지 않는다.
- **계층 탐색:** `FindAnimatorEntityInHierarchy`(자신 → 자식 깊이 우선)를 `AnimationSceneQuery`에 두고 타임라인 구동·복원·클립 찾기·소켓, 그래프 `Animator.*` 노드, 캐릭터 이동 시스템의 파라미터 주입이 함께 쓴다. 소켓 위치는 스킨드 렌더링과 같이 Animator 엔티티의 월드 행렬로 계산하므로 루트(이동·타임라인)의 자식에 모델을 둔 구성도 동작한다.
- **남은 한계:** 블렌드 인은 없다(공격 시작 시 즉시 전환). 넘겨받은 동안 상태 머신 시간은 멈춘다. `ActionTimelineComponent`만 제거하면 Animator가 멈춘 채 남는다. 자식에 Animator가 둘 이상이면 처음 찾은 것을 쓴다. 블렌드 인과 하체 이동이 필요해지면 Animator 덮어쓰기 슬롯(타임라인은 클립·시간만 요청하고 `AnimationSystem`이 섞음)으로 옮긴다.
- **실행 확인:** 빌드는 통과했다. 블렌드 아웃의 실제 전환, 자식 모델 구성의 소켓·구동·복원은 PIE에서 확인하지 않았다.

## 12. 종료 정책과 재생 종료 이벤트 (2026-11-23)

- **배경:** 새 타임라인은 길이 3초로 만들어지고, 클립이 없으면 끝나는 조건이 이 길이뿐이었다. 마지막 노티파이가 0.4초여도 3초가 지나야 끝났고, `ActionTimeline.Play`는 재생 중 재실행을 거부하므로 다음 공격이 그만큼 늦었다([DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md) 11.7절 1-B).
- **종료 정책(`ETimelineEndPolicy`, 에셋 `m_EndPolicy`):** 값이 없던 이전 파일은 `Fixed`로 읽어 기존처럼 끝난다.
  - `Fixed`(고정 길이): 저장한 길이에서 끝난다.
  - `ClipLength`(클립 길이): 런타임에서 찾은 작성 클립의 길이에서 끝난다. 클립을 찾지 못하면 저장한 길이를 쓴다.
  - `LastTrackEnd`(마지막 트랙 끝): 작성 클립과 모든 트랙 항목 중 가장 늦게 끝나는 시점에서 끝난다. 항목의 끝은 노티파이 `TriggerTime + Duration`, 카메라 샷 `StartTime + Duration`, 컷·스플라인 `EndTime`이다. 음소거·비활성 항목도 작성된 내용이므로 포함한다(음소거로 길이가 바뀌지 않게).
  - 재생 길이의 하한은 0.05초(`MinPlaybackDuration`)다. 런타임은 매 틱 `ActionTimelineAsset::ResolvePlaybackDuration`으로 길이를 정하고, 편집기 프리뷰도 같은 함수를 쓴다.
- **편집기:** 트랜스포트 바에 `종료 시점` 콤보를 두었다. 고정 길이가 아니면 `x초에 종료`를 표시하고, 끝이 편집 범위보다 앞이면 트랙 영역에 파란 세로선을 그린다. 길이 값(`m_Duration`)은 고정 길이에서만 재생 길이이고, 그 외에는 눈금자 편집 범위다. 프리뷰 재생·끝 판정·마지막 프레임 이동은 재생 길이를 쓴다. 정책은 저장되는 문서 값이라 편집 이력과 미저장 표시에 포함된다.
- **새 타임라인 기본값:** 콘텐츠 브라우저에서 만든 타임라인은 편집 범위 3초, 정책 `LastTrackEnd`다.
- **종료 판정:** 시스템이 재생 중으로 본 세션 번호를 추적한다.
  - `Completed`: 끝 시점에 도달했다. 그 틱의 마지막 노티파이를 처리한 뒤 판정한다.
  - `Stopped`: 세션 번호가 바뀌었고 재생 중이 아니다(`Stop()`).
  - `Interrupted`: 세션 번호가 바뀌었고 재생 중이다(재생 중 `Play()`, 타임라인 경로 교체). 다른 타임라인이 Animator를 넘겨받아 끊긴 세션도 여기에 속한다.
  - 일시정지와 컴포넌트·엔티티 비활성은 종료가 아니다(다시 켜면 이어서 재생한다). `Dead` 표시나 컴포넌트 제거는 종료 이벤트를 보내지 않으며, Animator·카메라·VFX 복원과 해제는 기존 규칙을 따른다.
  - `Stopped`·`Interrupted`는 다음 타임라인 갱신 틱에 판정한다.
- **수신:** C++ 모듈은 `ActionTimelineEvents::SubscribeEnd`로 받고 `UnsubscribeEnd`로 해제한다(노티파이 구독과 핸들을 섞지 않는다). 로직 그래프는 `Event.OnActionTimelineEnded` 노드로 받으며, 출력은 `reason`(정수: 0 완료, 1 정지, 2 중단)과 `completed`(완료 여부)다. 같은 프레임의 노티파이 이벤트를 먼저 보낸 뒤 종료를 보낸다. 끝난 세션의 알림이므로 세션 번호를 비교하지 않고, 엔티티와 그래프 바인딩이 그대로일 때만 전달한다.
- **편집 반영:** 타임라인 패널은 자기 사본을 저장하므로, 씬이 이미 불러온 에셋은 에셋 핫 리로드(`AssetHotReloadManager::ProcessModifiedTimeline`)가 파일 변경을 감지해 제자리에서 다시 읽는다(2026-11-24 추가). 재생 중인 컴포넌트는 다음 틱부터 새 정책·트랙을 따른다.
- **지속형 노티파이 해제:** `HitboxOn`이 연 창은 `HitboxOff`, 노티파이 `Duration` 끝, 세션 종료(사유 무관) 중 먼저 오는 시점에 닫는다. 이전에는 `Stop()`·중단·끝에서 창이 열린 채 남았다. 지속형 VFX 해제는 9절 규칙 그대로다.
- **남은 한계:** `ActionTimeline.Play` 노드는 여전히 재생 중 재실행을 거부한다(공격 캔슬이 필요하면 재시작 노드를 별도로 검토). 완료 후 `Resume()`하면 바로 다시 끝나며 `Completed`를 한 번 더 보낸다(인스펙터는 이 경우 재개 버튼을 막는다).
- **검증:** `ActionTimelinePlaybackCheck`에 정책별 길이 계산, 마지막 트랙 끝 계산, 클립 없는 `LastTrackEnd` 타임라인의 0.4초 종료·`Completed`·히트박스 창 닫힘, `Stop`→`Stopped`, 재생 중 재시작→`Interrupted`, 일시정지 비종료, 정책 직렬화 왕복과 이전 파일 기본값을 추가했다. 빌드·실행은 하지 않았다([ImplementationLog.md](../../History/ImplementationLog.md) 2026-11-23 1-B 기록).

## 13. 파티클 에셋 노티파이

이펙트 트랙을 우클릭해 **파티클 노티파이 추가**를 선택하고 인스펙터에서 파티클 에셋(`.bameffect.json` 또는 `.bameffect`)을 고른다. 타임라인은 발동 시각·소켓·위치 오프셋을, 파티클 에셋은 이미터와 방출 설정을 저장한다. 지정된 소켓의 발동 순간 월드 위치·회전에서 한 번 생성하며, 이후 소켓을 추적하지 않는다.

파티클 에셋에 0보다 큰 **재생 길이**와 이미터가 필요하다. 길이는 새 방출을 끝내는 시각이다. CPU·GPU 입자는 각자의 수명까지 남고, 모두 사라지면 생성 엔티티를 제거한다. 미리보기에서는 일시정지·배속·스크럽 처리를 기존 VFX 흐름에 맞추며 즉시 발동 테스트는 독립적으로 진행한다. 이전 타임라인에서 에셋 경로가 없으면 기존 버스트 값으로 게임에서 재생된다. 새 노티파이는 에셋을 고르기 전까지 방출하지 않는다.

에셋 경로는 씬 준비 시 선로드하며 타임라인 참조 검사·이름 변경·빌드 의존성 수집에서 추적한다. `ActionTimelinePlaybackCheck`에 두 지연 이미터 발동과 방출 종료 후 자동 정리 사례를 추가했고, `AssetReferenceCheck`의 이동·되돌리기 사례에 파티클 경로를 포함했다. 빌드·CTest, 에디터 저장/재열기 및 PIE·독립 Client의 CPU/GPU 재생은 실행 확인 대기다.

## 14. FloatCurve·GLM 기반 애니메이션 타이밍 리매핑 및 커브 트랙 확장 설계 (2026-12-22)

- **상태:** Phase T1 ~ T4 코드·회귀 테스트·정적 감사 구현 완료 (`23d98537`, `133e99c7`, `3d8f3c82`, `4f34d054`). 로컬 `CMake` 빌드·`CTest`(`FloatCurveCheck`, `ActionTimelinePlaybackCheck`)·에디터 실환경 및 독립 Client 재생 확인은 사용자 로컬 빌드 기준 대기다. 상세 설계 원문은 [Notion 설계 문서 #52](https://app.notion.com/p/43e90b2f7c8f8117aeeceb52c27f5754?pvs=204)에 기록한다.
- **목적:** 외부 DCC에서 임포트한 애니메이션 클립을 재수출하지 않고 `AnimationTimelinePanel` 내부에서 구간별 모션 타이밍(선딜레이·스윙 가속·임팩트 홀드·후딜레이)과 연출 강약(배속·레이어·모프·카메라·머티리얼)을 비파괴적으로 제어한다.

### 14.1 기술 스택 결정 (`FloatCurve` + `GLM`, 외부 라이브러리 무추가)

| 구성 요소 | 구현 위치 및 상태 | 역할 | 보강·반영 사항 |
|---|---|---|---|
| `Engine::FloatCurve` | `Engine/Source/Core/Geometry/Public/FloatCurve.h/.cpp` | 다중 키프레임 자유 곡선 저장·직렬화, 비대칭 기울기(`inTangent`/`outTangent`) 평가 | `ETangentMode`(`Free=0` 하위 호환 기본값, `AutoClamped`, `Aligned`, `Broken`), Fritsch-Butland(1984) 가중 조화평균 단조 탄젠트(`RecomputeAutoTangents`), `BakeFromEasing` 구현 완료 (`23d98537`) |
| `GLM` (`<glm/gtx/easing.hpp>`) | `Engine/Source/Core/Geometry/Public/Easing.h/.cpp` (`EngineCoreLeaf`) | 31종 표준 Penner 이징 기반 무키프레임 구간 타이밍 워프 및 프리셋 베이킹 | `DISABLE_PRECOMPILE_HEADERS ON` 환경에서 `GLM_ENABLE_EXPERIMENTAL` 명시 정의, Debug `assert(a >= 0 && a <= 1)` 방지를 위한 `t <= 0 -> 0`, `t >= 1 -> 1` 경계 가드 및 `EvaluateEasingClamped01` 구현 완료 (`23d98537`) |
| `ImCurveEdit.h` (`ImGuizmo`) | `vcpkg.json`(`!emscripten`)에 포함 | **채택 제외** | `ImVec2` 포인트만 다뤄 에르미트 `in/outTangent` 분리 편집 불가, `TimelineView.h` 시간 눈금자와 X축 픽셀 정렬 불일치 |

### 14.2 이중 시간축 분리 (Dual-Clock Separation)

런타임(`ActionTimelineSystem.cpp`)과 에디터 프리뷰(`AnimationTimelineUI.cpp`)에서 타임라인 시간(`currentTime`)과 클립 샘플링 시간(`clipSampleTime`)을 분리해 타임라인 시간 $t \in [0, D]$에서 파생되는 **3가지 커브 의미론**을 독립 구동한다.

```mermaid
flowchart LR
    Clock["실시간 dt * PlayRateCurve(t)\n(하한 0.01x 보장)"] --> T["타임라인 시간 t ∈ [0, Duration]\n(노티파이·히트박스·카메라 기준축)"]
    T --> Warp["ClipTimingWarp τ(t)\n(구간 GLM Easing / FloatCurve)"]
    Warp --> Pose["AnimationEvaluator::EvaluateLocalPose\n(스크러빙 O(1) 결정론적 포즈)"]
    T --> Env["TimelineFloatCurveTrack v(t)\n(LayerWeight / Morph / FOV / Shake / Material)"]
```

| 구분 | 수식 및 입출력 | 적용 대상 | 안전장치 (불변식) |
|---|---|---|---|
| **1. 클립 타이밍 워프 $\tau(t)$** | 타임라인 시각 $t \in [0, D] \mapsto$ 클립 시각 $\tau \in [0, L_{\text{clip}}]$ | 베이스 스켈레탈 애니메이션 클립 포즈·모프 샘플링 | 무상태 순수 함수 $O(1)$ 평가(스크러빙 결정론 보장). `AllowReverse == false`일 때 구간 내 단조 증가 클램프 |
| **2. 타임 딜레이션 배속 $r(t)$** | `effectiveDt = timelineDt * playRate * clamp(r(t), 0.01f, 10.0f)` | `ETimelineCurveTarget::PlaybackRate` (포즈·노티파이·지속 VFX 동시 가감속) | 하한 `0.01f` 강제로 `0` 정지 데드락 차단. 완전 정지(`0.0`)는 `unscaledDt` 기반 `Hitstop` 노티파이가 전담 |
| **3. 연출 강약 엔벨로프 $v(t)$** | 타깃별 보간·가산·배율 평가 | `AnimatorLayerWeight`, `MorphTargetWeight`, `CameraFOVOffset`, `CameraShakeScale`, `MaterialScalar` | 타임라인 자연 종료·`Stop()`·에셋 교체·비활성·컴포넌트 파괴 시 `EndCameraOverride` 및 `EndCurveTargetOverrides`로 원본 상태 무손실 복원 (`4f34d054`) |

### 14.3 코어 수학 및 `ActionTimelineAsset` 데이터 모델 확장

- **PCH 비의존 데이터·평가 계층 (`Engine/Source/Animation/Timeline/Public/ActionTimelinePlayback.h`):**
  - `EngineAnimationCore`가 PCH 없이 컴파일되므로 `ETimelineWarpMode`, `ETimelineCurveTarget`, `TimelineTimingPin`, `TimelineClipTimingWarp`, `TimelineFloatCurveTrack`와 순수 평가 함수(`NormalizeClipTimingWarp`, `EvaluateClipSampleTime`, `EvaluateTimelinePlaybackRateScale`, `EvaluateTimelineCameraFOVOffset`, `EvaluateTimelineCameraShakeScale`, `BakeSectionsToCustomCurve`, `RemapNotifyTimeForTimingPinMove`)를 `"FloatCurve.h"`만 참조하는 `ActionTimelinePlayback.h`에 배치하고 `ActionTimelineAsset.h`가 이를 포함하도록 의존 방향을 정립했다.
- **에셋 직렬화 (`ActionTimelineAsset.h/.cpp`, `ALLOW_MISSING` 하위 호환):**
  - `m_ClipTimingWarp`와 `m_CurveTracks`를 `ALLOW_MISSING` 속성으로 직렬화해 구버전 `.bamtimeline.json` / `.actiontimeline.json` 로드 시 `ETimelineWarpMode::None` 및 빈 커브 트랙으로 안전하게 기본값 복원된다.
  - `ResolveEffectiveClipDuration`은 끝점 핀이 클립 종단(`ClipTime >= rawClipLength`)을 리매핑할 때 해당 핀의 `TimelineTime`을 유효 클립 길이로 해석하고, 내부 핀만 있을 때는 `max(rawClipLength, lastPin.TimelineTime)`을 유지한다.

### 14.4 에디터 UI/UX · 공용 커브 위젯 통합 · 교차 에디터 동선 (`AnimationTimelinePanel`)

- **공용 `EditorUI::CurveCanvasWidget` 통합 (`Editor/Source/ImGui/Public|Private/CurveCanvasWidget.h/.cpp`):**
  - `CurveEditorModal.cpp`(VFX/Particle 모달, GLM 31종 이징 베이킹 콤보 추가), `ReflectionPropertyDrawerWidgets.cpp`(`DrawFloatCurveField`), `AnimationTimelinePanel` 인라인 커브 뷰 3곳의 중복 곡선 캔버스를 단일 위젯으로 통합했다.
  - 타임라인 인라인 모드에서는 `EditorUI::MakeTimelineScale(...)`을 `ExternalTimelineScale`로 주입해 눈금자·노티파이 마커·재생 헤드·커브 키프레임이 1:1 픽셀 정렬된다.
- **타이밍 핀·속도 히트맵·노티파이 연동 리플 (`AnimationTimelineTracks.cpp`):**
  - 포즈 트랙 더블클릭 또는 `P` 단축키로 `TimelineTimingPin`을 추가하고, 드래그 시 감속(청색)/가속(주황색) 속도 비율 히트맵과 배속 배지(`0.50x`, `2.20x`)를 실시간 표시한다.
  - 트랜스포트 바의 `Link Notifies on Retime` 토글이 켜진 상태에서 핀을 이동하면 인접 구간의 노티파이 `TriggerTime`이 비례 리플 이동된다.
- **단일 이력 구조 (`DocumentSnapshot`) 정리:**
  - `AnimationTimelinePanel` 내 호출부가 없던 미사용 `m_ViewModel` 멤버를 제거하고(`AnimationTimelineViewModel.h/.cpp`는 `EditorViewModelCheck`용으로 보존), `DocumentSnapshot`에 `ClipTimingWarp`와 `CurveTracks`를 편입해 핀 이동+노티파이 리플, 커브 베이킹 등 복합 편집이 1단계 원자적 Undo/Redo로 기록되도록 단일화했다.
- **교차 에디터 바로 열기 동선:**
  - `SpawnCompositeVFX`, `Particle`, `MeshToParticles` 노티파이 마커를 타임라인에서 **더블클릭**하거나 우클릭 컨텍스트 메뉴·인스펙터의 **`이펙트 에디터에서 열기`** 버튼을 누르면 `ImGuiManager::RequestOpenResourceEditor`를 통해 참조된 `.bamvfx` / `.bameffect` 에셋을 `VFXEditorPanel` / `ParticleEditorPanel`에서 즉시 연다.
- **단축키 및 로캘:**
  - `EditorActionRegistry.cpp`(`EShortcutContext::AnimationTimeline`)에 `Timeline.ToggleCurveView`(`C`), `Timeline.AddTimingPin`(`P`), `Timeline.BakeTimingToCurve`(`Ctrl+B`), `Timeline.CycleTangentMode`(`T`)를 중앙 등록하고, `Engine.csv`, `Editor.Action.csv`, `Editor.Timeline.csv` 원본 카탈로그에 모든 키를 등록했다.

### 14.5 단계별 구현 결과 및 검증 현황 (Phase T1 ~ T4)

| 단계 | 커밋 SHA | 구현 범위 | 정적 감사 및 회귀 테스트 현황 |
|---|---|---|---|
| **Phase T1** | `23d98537` | `EEasingType`(GLM 31종 안전 래퍼) + `FloatCurve` `ETangentMode`·Fritsch-Butland 단조 탄젠트·`BakeFromEasing` | `FloatCurveCheck.cpp` 신설 등록, `audit_localization.py --strict`·`audit_layer_boundaries.py` 통과 |
| **Phase T2** | `133e99c7` | 이중 시계(`ClipTimingWarp`, `PlaybackRate` `[0.01, 10.0]` 안전 클램프), 단일 이력(`DocumentSnapshot`) 통합 | `ActionTimelinePlaybackCheck`에 구간 리타이밍·역주행 방지·`0` 배속 클램프·노티파이 1회 발화·JSON 하위 호환 테스트 추가, 정적 감사 통과 |
| **Phase T3** | `3d8f3c82` | 공용 `CurveCanvasWidget` 통합 + 포즈 타이밍 핀·히트맵·리플 + 1:1 인라인 커브 트랙 + `.bamvfx`/`.bameffect` 바로 열기 | `audit_localization.py --strict`(6,530키 누락·중복·미번역·미등록 단축키 0건) 및 `audit_layer_boundaries.py` 통과 |
| **Phase T4** | `4f34d054` | 5종 확장 커브 타깃(`AnimatorLayerWeight`, `MorphTargetWeight`, `CameraFOVOffset`, `CameraShakeScale`, `MaterialScalar`) 런타임·프리뷰 구동 및 세션 종료 시 원본 복원 | `ActionTimelinePlaybackCheck`에 5종 타깃 구동·드리프트 부재·`Stop()`/자연 종료 시 무손실 복원 검증 추가, 정적 감사 통과 (로컬 CMake 빌드·CTest 실행·UI 실환경 확인 대기) |
