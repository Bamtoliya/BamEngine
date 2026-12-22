# 애니메이터 그래프와 애니메이션 상태 머신 개발 계획

- 작성일: 2026-11-01 (갱신: 2026-12-04)
- 상태: 2D 사각·Freeform(Gradient Band) 블렌드, `imgui-node-editor` 기반 캔버스 전환, IK·리타게팅·루트 모션·본 마스크·레이어 합성, 조건 그룹과 `Any State` 저작 기능 구현. `BlendTree2DCheck` 통과. 에디터에서 저장·재열기와 레이어 합성의 시각 확인은 후속이다.
- 공통 기준: [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md), [SourceOrganizationGuidelines.md](../../Guidelines/SourceOrganizationGuidelines.md)
- 선행 기반: [EngineDevelopmentPlan.md](../Roadmap/EngineDevelopmentPlan.md) 9·10절, [GraphFoundation.md](../../Technical/Graph/GraphFoundation.md), [GraphPanel.md](../../Technical/Graph/GraphPanel.md), [VisualScriptingBlueprintPlan.md](../Graph/VisualScriptingBlueprintPlan.md)
- 통합 우선순위 연결: [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md) (P2-D 및 P3/P4 애니메이션 및 콘텐츠 확장)
- 액션 타임라인 연계와 이동 상태 복귀 검증 · [애니메이션 제작·실행 파이프라인 개선 계획](AnimationPipelineIntegrationPlan.md)
- 근거: [코드·문서 점검](../../History/Audits/CodeDocumentationAudit-2026-11-02.md) F01·F06·F07·F11 및 [구현 기록](../../History/ImplementationLog.md).

---

## 1. 목적과 비전

현재 BamEngine에는 본·키프레임 데이터와 스프라이트 재생 외에 3D 클립 평가·상태 머신·1D 블렌드·저작 패널의 기본 경로가 있다.
이 계획은 기존 경로의 정확성·파일 보호·검증을 마무리하고 고급 애니메이션 기능으로 확장하는 목표를 관리한다.

본 계획의 목표는 언리얼 엔진의 **애니메이션 블루프린트(Animation Blueprint / State Machine)** 및 유니티의 **애니메이터 컨트롤러(Animator Controller)** 와 동등한 수준으로, 캐릭터의 상태 전이 로직과 포즈 블렌딩을 시각적으로 저작하고 런타임에서 안정적으로 구동하는 통합 애니메이션 시스템을 구축하는 것이다.

> [!IMPORTANT]
> **설계 핵심 원칙:**
> 1. **에셋 정의와 런타임 상태의 엄격한 분리:** 그래프 에셋(`AnimatorGraphAsset`)은 상태·전이 조건·블렌드 트리 구조 등 불변 데이터만 정의하며, 재생 시간·현재 활성 상태·파라미터 값은 엔티티별 `AnimatorComponent`(`AnimatorRuntimeState`)가 완전히 독립적으로 소유한다. 동일 에셋을 수백 마리의 몬스터 엔티티가 공유해도 상태 오염이 발생하지 않아야 한다.
> 2. **이원화 평가 구조 (상태 머신 vs 포즈 그래프):** 상위 제어 흐름(어떤 상태에서 어떤 상태로 언제 전이하는가)을 다루는 **상태 머신(Animation State Machine, ASM)** 과, 상태 내부에서 최종 본 트랜스폼 행렬을 계산하는 **포즈 블렌드 트리(Pose Blend Tree)** 의 책임을 명확히 분리한다.
> 3. **기존 엔진 생태계와의 완전한 일체화:** `imgui-node-editor` 기반 UI 캔버스 재사용, `ReflectionArchive` 기반 JSON 에셋 직렬화, `VisualScriptingBlueprintPlan`과의 게임플레이 파라미터 연동, 그리고 지침 14절에 따른 로캘 키(`AnimatorGraph.*`) 일원화를 준수한다.

---

## 2. 현재 상태와 갭 분석 (Gap Analysis)

### 2.1 이미 구축된 기반
- **애니메이션 원천 데이터:** `Engine/Source/Resource/Model/Public/Animation.h`, `Skeleton.h`, `Bone.h`에 뼈 계층, 포지션/로테이션/스케일 키프레임, 지속 시간(`Duration`), `TicksPerSecond` 정의 완비.
- **런타임 포즈 평가 및 GPU 스키닝 (Phase 1 기본 구현):** `AnimationEvaluator`, `AnimatorComponent`, `AnimationSystem`, `MeshRenderSystem`과 Renderer의 스키닝 제출이 있다. `InstantiateModel()`은 루트에 Animator, 하위 메시 노드에 SkinnedMeshRenderer를 생성한다. 재생 경계·부분 트랙 정확성은 별도 잔여다.
- **상태 머신 및 블렌드 트리:** `AnimState`는 `BlendTree1D`와 `BlendTree2D`(사각 격자 `EvaluateGrid` 및 임의 좌표 `EvaluateGradientBand` — Johansen 2009 Freeform Cartesian Gradient Band)를 값으로 소유한다. `.animator`는 리플렉션으로 읽고 쓰며, 새 필드를 생략한 구버전 데이터는 기본값으로 복원한다.
- **고급 애니메이션 런타임 모듈:** `AnimationIK.h`, `AnimationRetarget.h/.cpp`, `RootMotion.h`, `BoneMask.h`, `AnimatorPoseUpdate.h/.cpp`가 `Engine/Source/Animation/`에 구현되어 있다.
- **에디터 시각 저작 패널:** `AnimatorGraphPanel`은 `imgui-node-editor`(`ax::NodeEditor`, `ed::Begin("##AnimatorCanvas")`) 기반 캔버스, 저장·문서 교체 보호, 파라미터·상태·전이 편집과 독립 3D 프리뷰를 제공한다. (에디터의 `GraphPanel`, `MaterialEditor` 포함 그래프 에디터 3종 모두 `imgui-node-editor`로 통일 완료)
- **비주얼 스크립팅 연동 인프라:** `GraphGameplayLibrary`에 `Animator.Play/Pause/Stop/SetPlayRate/SetTime/IsPlaying/GetCurrentTime` 및 `Animator.SetFloat/SetInt/SetBool/SetTrigger/GetFloat/GetBool` 노드가 등록되었고, `EGraphPinType::String` 지원(`d3fc6bd2`)을 통해 블루프린트에서 문자열 파라미터 이름을 직접 전달할 수 있음.
- **2D 프레임 애니메이션:** 독립 `SpriteAnimation` 에셋(`.spriteanim`), `SpriteAnimationComponent`/`System`, 전용 `SpriteAnimationEditor` 구축 완료.

### 2.2 남은 핵심 과제

1. 에디터에서 `Any State`와 일반 전이가 함께 있는 컨트롤러를 저장·재열기하고, 두 출발 상태에서 같은 트리거로 전이하는지 확인한다.
2. 독립 프리뷰의 2D 블렌드와 본 마스크 합성을 실제 모델로 확인하고, 에셋을 공유하는 엔티티 사이에서 프리뷰 조작이 격리되는지 검증한다.
3. *(완료됨, 2026-12-04 정적 확인)* 애니메이터 캔버스 `imgui-node-editor` 전환(`AnimatorGraphPanel.cpp`) 및 2D Freeform 임의 배치 보간(`BlendTree2D::EvaluateGradientBand`) 반영 확인.

---

## 3. 단계별 개발 로드맵

아래 세부 목록은 단계별 목표와 구현 상태를 함께 기록한다. 현재 검증 범위는 2절과 구현 기록을 따른다.
현재 구현은 2.1절, 미완료 결함과 검증 범위는 2.2절 및 연결한 점검 문서를 따른다.

2026-11-02 실행 순서 조정: 파일 저장 결과/미저장 교체 보호 → 상대 경로·재시도 → 비반복/부분 트랙·ASM 제어 → 다중 인스턴스/지원 실행 경로 확인 → 고급 기능으로 진행한다.
로캘·InputManager는 해당 패널 수정과 함께 적용한다. 이미 있는 계층 연결을 다시 구현하지 않으며,
전체 배포·머티리얼 그래프 완성을 이 경로의 필수 조건으로 두지 않는다. 전역 선택은 [통합 우선순위 10절](../Roadmap/DevelopmentPriorities.md)을 따른다.

```mermaid
flowchart TD
    P1["Phase 1: 런타임 클립 평가 및 스키닝 파이프라인\n(Local Pose Sampling -> Global Matrix Palette -> GPU Skinned Mesh)"]
    P2["Phase 2: 애니메이션 상태 머신(ASM) 런타임 코어\n(State, Transition, Float/Int/Bool/Trigger Parameters)"]
    P3["Phase 3: 포즈 블렌딩 및 1D/2D 블렌드 트리\n(Crossfade Blending, Blend Space 1D/2D)"]
    P4["Phase 4: 에디터 저작 패널 (AnimatorGraphPanel)\n(ASM Canvas, Transition Inspector, Parameters Tab, Live Preview)"]
    P5["Phase 5: 게임플레이 연동 및 고급 기능\n(AnimatorComponent, BP 노드 바인딩, AnimNotify, 본 마스킹)"]

    P1 --> P2
    P2 --> P3
    P2 --> P4
    P3 --> P4
    P4 --> P5
```

---

### Phase 1. 런타임 클립 평가 및 스키닝 파이프라인 (기본 구현 / 경계 검증 잔여)
- **목적:** 3D 메시가 단일 애니메이션 클립을 시간에 맞춰 올바르게 재생하고 화면에 렌더링되도록 한다.
- **세부 내용:**
  - `SkeletonPose`: 본 인덱스별 로컬 변환(Position, Rotation, Scale) 배열 구조체 정의.
  - `ClipEvaluator`: 시간 `t`에서 키프레임 탐색(이진 탐색/캐싱) 및 선형(LERP)/구면선형(SLERP) 보간 수행.
  - `SkeletonEvaluator`: 로컬 본 포즈를 부모-자식 계층 순서로 누적하여 모델 공간 행렬 도출 후, `InverseBindPoseMatrix`와 곱해 최종 스키닝 행렬 팔레트(`std::vector<Matrix4x4>`) 생성.
  - RHI 스키닝 버퍼 바인딩: `BINDING_LAYOUT.md`의 스키닝 버퍼 규약과 대조하여 정점 셰이더로 행렬 배열 전달.
  - `SceneModel.cpp`의 `InstantiateModel()`에서 스켈레탈 메시 생성 지원 연결.
- **완료 기준:** 에디터 씬에 배치된 단일 3D 캐릭터가 T-포즈에서 벗어나 지정된 단일 클립(예: Walk)을 지정 속도와 루프로 지속 재생한다.

---

### Phase 2. 애니메이션 상태 머신(ASM) 런타임 코어 (기본 구현 / 제어 의미·검증 잔여)
- **목적:** 엔티티가 파라미터 값에 따라 여러 애니메이션 상태를 오갈 수 있는 순수 C++ 런타임 엔진을 구축한다.
- **세부 내용:**
  - **파라미터 시스템 (`AnimatorParameter`):**
    - 지원 타입: `Float`, `Int`, `Bool`, `Trigger` (1회 전이 후 자동 소모).
    - 해시 기반 식별자(`ParamId` 또는 `std::string`) 및 기본값 보관.
  - **상태 (`AnimState`):**
    - 재생할 모션(단일 클립 핸들 또는 추후 블렌드 트리).
    - 재생 속도 배율, 루프 여부, 상태 진입/퇴장 알림 이벤트.
  - **전이 (`AnimTransition`):**
    - 소스 상태(`SourceState`) → 타깃 상태(`TargetState`).
    - 전이 지속 시간(`TransitionDuration`), 크로스페이드 보간 방식(Linear / SmoothStep).
    - 종료 시간 전이(`HasExitTime`, `ExitTime` 0.0~1.0): 조건 없이 클립이 일정 비율 재생되면 자동 전이.
    - 조건 목록(`std::vector<TransitionCondition>`): 비교 연산자(`Greater`, `Less`, `Equal`, `NotEqual`)와 파라미터 비교.
  - **인스턴스 격리 (`AnimatorRuntimeState`):**
    - 현재 상태 포인터/ID, 현재 재생 시간, 전이 중인 경우 소스/타깃 상태 및 전이 진행도(0.0~1.0), 파라미터 현재 값 맵.
    - 틱 갱신 함수: `Update(float deltaTime)`에서 파라미터 평가 → 전이 조건 검사 → 상태 전이 개시 → 포즈 크로스페이드 샘플링.
- **완료 기준:** C++ 단위 테스트 또는 작은 씬에서 `Speed` 파라미터가 0이면 Idle, 0보다 커지면 Walk로 0.25초에 걸쳐 부드럽게 크로스페이드 전이되며, `Jump` 트리거 발동 시 Jump 상태로 전환된다.

---

### Phase 3. 포즈 블렌딩 및 1D/2D 블렌드 트리
- **목적:** 불연속적인 상태 전이뿐 아니라, 속도나 방향과 같은 연속적인 파라미터에 따라 복수의 클립 포즈를 가중치로 합성한다.
- **세부 내용:**
  - **포즈 합성기 (`PoseBlender`):**
    - 두 본 포즈 `PoseA`, `PoseB`를 가중치 `alpha`(0~1)로 LERP/SLERP 합성.
    - 본 회전 합성 시 쿼터니언 최단 경로 정규화 보장.
  - **1D Blend Tree (Blend Space 1D):**
    - 단일 파라미터(예: `Speed`) 축에 여러 클립 배치 (예: 0=Idle, 2=Walk, 6=Run).
    - 입력값 위치에 인접한 두 클립을 찾아 정규화된 가중치로 실시간 합성.
  - **2D Blend Tree (Blend Space 2D):**
    - 두 Float 파라미터로 네 코너의 가중치를 계산하고, 공통 위상에서 샘플링한 로컬 포즈를 합성한다. 사각 보간과 X·Y 보간이 구현돼 있다.
- **완료 기준:** 캐릭터가 멈춰 있다가 달릴 때 Idle → Walk → Run이 끊김 없이 매끄럽게 가속도에 맞춰 보간되어 재생된다.

---

### Phase 4. 에디터 저작 패널 (`AnimatorGraphPanel`)
- **목적:** 기획자 및 아티스트가 코드를 작성하지 않고도 시각적으로 상태 머신과 파라미터를 저작하는 전문 GUI를 제공한다.
- **2026-11-02 구현 완료:**
  - 원자적 파일 저장/로드 및 실패 결과 전파(F01 단계 1), `AnimState::blendTree` 값 타입(방안 B) 직렬화 안정화.
  - New/Open/종료 시 미저장 변경사항 보호 모달(`Save/Discard/Cancel`) 및 포커스 기반 단축키(Ctrl+S, Ctrl+N, Ctrl+O) 연동(F01 단계 2).
  - ESC 취소, 마우스 좌표/드래그/패닝의 `InputManager` 일원화 및 표시 문자열 `Editor.csv` 로캘 키 연동(F11 단계 3).
- **2026-11-05 구현:**
  - 독립 3D 모델 프리뷰와 2D 블렌드 그래프 조작, 기본 상태 재시작, 현재 상태 및 전이 목적지·진행률 표시.
  - 조건 그룹의 AND·OR 설정, 목적지 상태에서 `Any State` 전이 추가, 상태 이름 중복 방지와 이름 확정 시 전이 참조 갱신.
- **2026-11-19 구현 완료 (캔버스 UI 토대 일원화 — `imgui-node-editor` 전환):**
  - 자체 `ImDrawList` 수동 캔버스를 `GraphPanel`과 동일한 `imgui-node-editor`(`ax::NodeEditor`) 프레임워크로 완전 마이그레이션.
  - 데이터 모델(`AnimatorStateMachine`)의 직렬화 구조를 100% 보존하면서 Entry, Any State, 일반 상태 노드 및 전이 와이어를 정식 노드/핀/링크로 렌더링.
  - 휠 드래그 패닝, 무한 마우스 휠 줌, 다중 노드 마퀴(Marquee) 박스 선택, 핀 드래그앤드롭 트랜지션 연결, 컨텍스트 메뉴 및 `F` 키 전체 보기(`ResetCanvasView`) 지원.
  - 런타임 활성 상태 하이라이트 및 트랜지션 진행 시 `ed::Flow` 와이어 흐름 피드백 제공.
- **2026-11-19 편집 이력:** 상태·전이·파라미터·블렌드 트리·노티파이·노드 위치는 컨트롤러 스냅샷으로 복원한다. 노드 위치는 선택적 `editorNodePositions` 필드로 저장한다. 기존 컨트롤러는 기본 노드 배치로 열린다. 편집 메뉴, 퀵액세스와 Ctrl+Z·Ctrl+Y는 동일한 문서 액션을 실행한다.
- **2026-11-19 노드 에디터 UX/UI 안정화 및 표준 표 일원화 (완료):**
  - **공통 컴포넌트 (`NodeEditorUI`):** 모든 노드 에디터 패널의 헤더·핀·테마·와이어 렌더링을 일원화하는 공통 컴포넌트 신설.
  - **양측 핀 및 스마트 라우팅:** Entry/AnyState 좌우 듀얼 출력 핀 및 상태 노드 4-Way 핀(LeftIn/RightIn/LeftOut/RightOut)을 도입하여 상호 전이 시 X자 교차 및 노드 관통을 차단하고 바깥쪽 우회 곡선 강제. 핀 테두리 50% 걸침 정렬 복원.
  - **가로 스크롤 결함 해결:** 3단 레이아웃 `overhead` 계산 시 4개 `ItemSpacing` 정확 반영 및 윈도우 스크롤 플래그 차단으로 가로 스크롤바 원천 제거.
  - **인스펙터 표준 표 일원화:** 상태 기본 속성, 모션 설정(1D/2D 블렌드 트리, 클립), 전이 속성 인스펙터를 `EditorUI::BeginPropertyTable` 기반 표준 표로 개편(`LabelWidth = 9em`, `Label | 선택지`).
  - **전이 리스트 뷰 개편:** 전이 목록을 방향(`Out`/`In`/`[Any]`), 상대 상태, 지속 시간, 삭제(`휴지통`) 및 상단 `+` 버튼을 갖춘 정돈된 테이블 뷰로 개편.
  - **로캘 키 보강:** `AnimatorGraph.TransitionDirection`, `SourceState`, `TargetState`, `NoTransitions`, `Outgoing`, `Incoming` 추가 등록.
- **후속 개발 로드맵 (Next Milestones):**
  1. *[단기]* 트랜지션 전이 조건(`Conditions`) 편집 UI의 표(`EditorUI::BeginPropertyTable`) 규격 정돈 및 파라미터 타입별 위젯 자동 전환.
  2. *[단기]* 캔버스 와이어(전이선) 우클릭 컨텍스트 메뉴(`전이 삭제`, `반대 방향 전이 생성`) 추가.
  3. *[중기]* PIE 실행 중 씬에서 캐릭터 선택 시 `AnimatorGraphPanel` 실시간 상태 동기화 및 전이 흐름(`ed::Flow`) 디버깅.
  4. *[장기]* 다중 애니메이션 레이어(`AnimatorLayer`) 저작 탭 및 서브 상태 머신 지원.

---

> 레이어·마스크 사용법과 작업 과정은 `Docs/AnimationLayerGuide.md`를 따른다.

### Phase 5. 게임플레이 연동 및 고급 기능 (2026-11-03 구현 및 런타임 검증 완료)
- **목적:** 비주얼 스크립팅 및 C++ 게임플레이 코드에서 애니메이터를 자유자재로 제어하고, 계층형 모델 참조·사운드/이펙트 트리거·상체/하체 분리 재생을 지원한다.
- **세부 내용:**
  - **컴포넌트 및 시스템 연동 (구현 및 검증 완료):**
    - `AnimatorComponent` 및 `AnimationSystem`(`Editor`·`Client` 등록 완료) 구축 완료.
    - 루트 `AnimatorComponent`와 하위 `SkinnedMeshRendererComponent` 계층 스켈레톤 조회 및 런타임 GPU 스키닝 연동.
  - **비주얼 스크립팅 노드 (`GraphGameplayLibrary` — 구현 완료):**
    - `Animator.Play/Pause/Stop/SetPlayRate/SetTime/IsPlaying/GetCurrentTime` 및 `Animator.SetFloat/SetInt/SetBool/SetTrigger/GetFloat/GetBool`.
    - 레이어 제어 노드: `Animator.SetLayerWeight`, `Animator.GetLayerWeight`, `Animator.StopLayer` 등록 완료.
  - **애니메이션 노티파이 (`AnimNotify` — 2026-11-03 코어 및 인스펙터 저작 완료):**
    - `AnimNotify`, `AnimNotifyEvent` 구조체 정의 및 `AnimState::notifies` 리플렉션 프로퍼티 직렬화 (`ALLOW_MISSING` 하위 호환성 확보).
    - `AnimatorRuntimeState::Update()`에서 루프 래핑 구간 포함 노티파이 검출 및 `AnimatorComponent::notifyCallbacks` 디스패치 파이프라인 완성.
    - `AnimatorGraphPanel` State Inspector에서 알림 시간/이름/페이로드 시각적 추가/삭제 저작 UI 완비.
  - **레이어드 애니메이션 & 본 마스킹 (`Layered Animation & Bone Mask` — 2026-11-03 코어 및 런타임 검증 완료):**
    - 스켈레톤 계층 순회 기반 본 마스크 가중치 빌더 (`BoneMask.h`).
    - `AnimationEvaluator::EvaluateMaskedSkinningMatrices()`: 베이스 클립과 오버레이 클립을 본 마스크 가중치 및 레이어 알파로 선형/구면선형(SLERP) 합성하는 엔진 코어 구현.
    - `AnimatorComponent::layers` 다중 레이어(`AnimatorLayer`) 구조체 및 제어 API (`PlayLayer`, `StopLayer`, `SetLayerWeight`, `GetLayerWeight`) 제공.
    - `ReflectionPropertyDrawer`에 리플렉션 제네릭 컨테이너(`std::vector<T>`) 에디터 구현: 인스펙터에서 `[+]` 버튼으로 레이어를 추가/삭제하고, 각 레이어의 가중치, 마스크 본(`b_Spine01_02`, `Skeleton_torso_joint_1`), 클립을 직접 편집 가능.
    - Fox 모델(베이스: `Fox_Walk`, 레이어: `Fox_Survey`, 마스크: `b_Spine01_02`)을 통해 상·하체 분리 블렌딩 런타임 검증 완료.
- **2026-11-30 자동 검증과 결함 수정:** `Engine/examples/AnimationLayerCheck.cpp`(CTest `AnimationLayerCheck`)가 `BoneMask::BuildWeights`(자식 포함·미포함·없는 뼈·빈 이름), `AnimationEvaluator::ApplyMaskedLocalPose`(알파×마스크, 알파 0·1 초과, 크기 불일치 거부), `AnimatorComponent` 레이어 API(`PlayLayer`/`StopLayer`/`SetLayerWeight` 한계), `UpdateAnimatorSkinning`(마스크 적용·가중치 0·비반복 레이어 종료), `AnimatorRuntimeState` 노티파이(반복 래핑, 비반복 종료·재발동 없음, 재생 속도, 재연결 시 초기화)를 검사한다. 작성 중 확인한 결함: 마스크 가중치는 뼈 개수가 달라질 때만 다시 만들어져, 재생 중 `rootBoneName`·`includeChildren`을 바꿔도 이전 가중치가 쓰였다. `BoneMask::EnsureWeights`가 설정과 스켈레톤 포인터가 바뀌면 다시 만들도록 고쳤다(같은 주소에 다른 내용의 스켈레톤을 다시 불러오는 경우는 감지하지 못한다). 실행 결과는 사용자 검증 대기이다.
- **2026-11-05 프리뷰 합성:** `PreviewViewportWidget`은 베이스 로컬 포즈 위에 본 마스크 레이어를 순서대로 합성한 후 스키닝 행렬을 만든다. 실제 모델에서 베이스 블렌드와 여러 레이어가 함께 재생되는 결과는 추가 확인한다.

---

## 4. 데이터 모델 및 아키텍처 계약

### 4.1 에셋 구조 (`AnimatorGraphAsset`)
```cpp
// 직렬화 대상 불변 에셋
struct AnimatorTransitionAsset
{
    std::string SourceStateName;
    std::string TargetStateName;
    float Duration = 0.25f;
    bool HasExitTime = false;
    float ExitTime = 1.0f;
    std::vector<TransitionCondition> Conditions;
};

struct AnimatorStateAsset
{
    std::string Name;
    std::string MotionClipGuid; // Animation Resource GUID
    float Speed = 1.0f;
    bool IsLooping = true;
    std::vector<AnimNotify> Notifies; // 상태 타임라인 알림 이벤트
    ImVec2 EditorPosition; // 캔버스 노드 위치
};

struct AnimatorGraphAsset
{
    std::string EntryStateName;
    std::vector<AnimatorParameterDef> Parameters;
    std::vector<AnimatorStateAsset> States;
    std::vector<AnimatorTransitionAsset> Transitions;
};
```

### 4.2 런타임 인스턴스 상태 (`AnimatorRuntimeState`)
```cpp
// 엔티티별 가변 런타임 상태
struct AnimatorRuntimeState
{
    const AnimatorGraphAsset* Asset = nullptr;
    const AnimatorStateAsset* CurrentState = nullptr;
    const AnimatorTransitionAsset* ActiveTransition = nullptr;

    float StateTime = 0.0f;
    float TransitionTime = 0.0f;

    std::unordered_map<std::string, float> FloatParams;
    std::unordered_map<std::string, int32_t> IntParams;
    std::unordered_map<std::string, bool> BoolParams;
    std::unordered_set<std::string> ActiveTriggers;

    std::vector<AnimNotifyEvent> TriggeredNotifies;
    SkeletonPose EvaluatedPose; // 최종 평가된 로컬 본 포즈
};
```

---

## 5. 지침 준수 및 품질 기준

- **로캘 및 입력 규칙 (`EngineEditorClientGuidelines.md` 14절):**
  - UI 텍스트, 노드 이름, 파라미터 타입명, 툴팁, 경고 메시지는 모두 `AnimatorGraph.*` 및 `NODE_ANIMATOR_*` 로캘 키를 사용하며 `Editor.csv`/`Engine.csv`에 한국어 및 영어 원본을 등록한다.
  - 캔버스 조작(패닝, 줌, 선택)은 프로젝트의 통합 `InputManager`를 따른다.
- **안전성 및 메모리 관리:**
  - 존재하지 않는 클립, 삭제된 파라미터 참조 시 크래시 없이 안전하게 에러 진단(`LogWarning`)을 기록하고 기본 상태(T-포즈 또는 정지)를 유지한다.
  - 매 프레임 동적 힙 할당(`new`/`malloc`)을 지양하고, 마스크 가중치는 스켈레톤 본 개수 변경 시에만 원자적으로 캐시 갱신한다.

---

## 6. 완료 검증 체크리스트

애니메이터 핀 우클릭에서는 Entry에서 기본 상태를 선택하고, Any State에서 전이 대상을 지정할 수 있다. 일반 상태 출력 핀에서는 대상 클릭 방식으로 전이를 추가하고, 입력 핀에서는 해당 상태를 기본 진입으로 지정할 수 있다. 연결 해제는 같은 상태의 좌우 핀이 공유하는 입력 또는 출력 방향 전체에 적용하며 Entry 기본 상태는 유지한다.

- [x] **런타임 클립 재생:** 3D 캐릭터 모델에 단일 클립을 적용했을 때 관절 왜곡 없이 정확한 포즈로 스키닝 렌더링되는가? (`AnimationEvaluator`, `MeshRenderSystem` GPU 스키닝 구조화 버퍼 바인딩 완료)
- [x] **상태 전이 및 크로스페이드:** Idle에서 Walk로 전이할 때 관절이 튀지 않고 지정된 시간 동안 부드럽게 보간되는가? (로컬 TRS 최단 경로 쿼터니언 slerp 크로스페이드 완료)
- [x] **파라미터 및 트리거:** 재생 가능한 목적지에 전이를 시작할 때 일치한 트리거를 소모한다. 목적지를 평가할 수 없으면 다음 전이를 검사한다. (`BlendTree2DCheck`)
- [x] **다중 인스턴스 격리:** 동일한 에셋을 공유하는 두 엔티티가 서로 다른 파라미터를 가질 때 간섭 없이 독립 동작하는가? (`AnimatorRuntimeState` 독립 인스턴스 격리 완료)
- [x] **전이 직렬화:** `Any State` 플래그와 트리거 조건이 JSON 왕복에서 복원되고, 플래그가 없는 구버전 전이는 일반 전이로 읽힌다. (`BlendTree2DCheck`)
- [ ] **에디터 저장·재열기:** 일반 전이와 `Any State`를 함께 편집하고 저장한 뒤 연결선·조건을 확인한다.
- [x] **애니메이션 노티파이 (AnimNotify):** 타임라인 특정 프레임에서 알림 이벤트가 누락 없이 발동하며 인스펙터에서 편집 및 직렬화되는가? (2026-11-03 완료)
- [x] **레이어드 애니메이션 & 본 마스킹:** 상·하체 분리 재생(예: 걷기 + 둘러보기)이 본 마스크 가중치에 따라 왜곡 없이 블렌딩되는가? (2026-11-03 Fox 모델 런타임 검증 완료)
- [x] **리플렉션 제네릭 컨테이너 인스펙터:** `std::vector<AnimatorLayer>`를 포함한 컨테이너 속성이 인스펙터에서 직접 요소 추가/삭제 및 하위 프로퍼티 편집이 가능한가? (2026-11-03 `ReflectionPropertyDrawer` 완료)
- [ ] **비주얼 스크립팅 및 계층형 모델 완전 연동:** 블루프린트 그래프에서 캐릭터 속도에 따라 `SetFloat("Speed", value)`를 호출하여 계층형 3D 캐릭터의 애니메이션 상태를 통제할 수 있는가? (`NODE_ANIMATOR_*` 노드 및 `EGraphPinType::String` 지원 완료, 루트 `AnimatorComponent` ↔ 자식 `SkinnedMeshRendererComponent` 계층 참조 연결 및 `.animator` 에셋 자동 로드 검증 대기)
