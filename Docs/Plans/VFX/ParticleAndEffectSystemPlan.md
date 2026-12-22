# 모듈형 파티클 & 비주얼 이펙트 시스템 및 에디터 개발 계획 (Modular Particle & VFX System and Editor Plan)

- **작성일:** 2026-11-07
- **상태:** Phase 1 ~ Phase 5 전체 구현 완료
- **공통 기준:** [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md), [SourceOrganizationGuidelines.md](../../Guidelines/SourceOrganizationGuidelines.md)
- **후속 계획:** [MeshAndSplineParticlePlan.md](MeshAndSplineParticlePlan.md)(메시·스플라인 파티클, 메시↔파티클 변환)
- **연계 계획:** [EngineDevelopmentPlan.md](../Roadmap/EngineDevelopmentPlan.md) 4절(나이아가라형 파티클 시스템), [AnimationTimelineEditorPlan.md](../Animation/AnimationTimelineEditorPlan.md)(비-PIE 프리뷰 루프 및 타임라인 FX), [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md)

---

## 1. 목적과 필요성

1. **물리 및 환경과의 단절 해소:** 기존 파티클 시스템은 공간을 인식하지 못하여 지면이나 벽을 뚫고 지나가며, 바람이나 충격파 등 월드 환경과 상호작용하지 못합니다.
2. **단일 하드코딩 구조의 한계:** 모든 속성이 `ParticleEmitterComponent` 단일 구조체에 집중되어 있어, 복합 이펙트(발사 $\rightarrow$ 충돌 $\rightarrow$ 파편 $\rightarrow$ 연기 $\rightarrow$ 그을음)를 연쇄시키거나 새로운 물리 법칙(컬 노이즈 등)을 모듈식으로 추가하기 어렵습니다.
3. **전용 시각화 저작 도구 부재:** 인스펙터의 수치 입력에만 의존하고 있어, 타임라인을 마우스로 앞뒤로 긁어가며(Scrubbing) 충돌 순간이나 분사 타이밍을 프레임 단위로 미세 조정할 수 있는 독립 에디터가 필요합니다.

본 계획의 목표는 상용 엔진(Unreal Niagara, Unity VFX Graph)의 핵심 아키텍처를 벤치마크하여, **물리 충돌 및 환경 기류 상호작용이 가능한 모듈형 파티클 런타임**과 **독립 프리뷰 뷰포트 및 타임라인 스크러빙을 지원하는 전용 이펙트 에디터(`ParticleEditorPanel`)**를 구축하는 것입니다.

---

## 2. 핵심 아키텍처 및 시스템 흐름

```mermaid
flowchart TD
    subgraph Editor ["에디터 계층 (ParticleEditorPanel)"]
        UI["ParticleEditorPanel"]
        Timeline["타임라인 & 재생 제어 (Play, Pause, Step, Scrubbing)"]
        PreviewScene["독립 PreviewScene (그리드, 암실 조명, 궤도 카메라)"]
        StackUI["모듈 스택 & 커브/그래디언트 편집기"]
    end

    subgraph AssetLayer ["데이터 및 에셋 계층"]
        EffectAsset["ParticleEffect 에셋 (.effect / JSON)"]
        EmitterData["다중 Emitter 설정 (스폰/업데이트/충돌/렌더 모듈)"]
        EffectAsset --> EmitterData
    end

    subgraph SimulationCore ["시뮬레이션 엔진 (ParticleSystem)"]
        SpawnStage["Spawn Stage: 수명/초기속도/원뿔/메시소켓"]
        ForceStage["Force Stage: 중력 + 부력 + 공기저항 + Curl Noise"]
        EnvStage["Environment Stage: 전역 바람 + 방사형 충격파 수신"]
        CollisionStage["Collision Stage: 바닥 평면 / Physics Raycast 반사"]
        EventStage["Event Stage: OnCollision / OnDeath 서브 스폰"]
    end

    subgraph RenderPipeline ["렌더링 엔진 (Renderer)"]
        Billboard["빌보드 스프라이트 렌더러"]
        Ribbon["트레일 / 리본 렌더러"]
        MeshInst["메시 파티클 렌더러"]
        SoftDepth["Soft Particle (Depth Fade)"]
    end

    UI --> EffectAsset
    PreviewScene --> SimulationCore
    EmitterData --> SimulationCore
    SimulationCore --> SpawnStage --> ForceStage --> EnvStage --> CollisionStage --> EventStage
    CollisionStage -.->|"충돌 검사"| PhysicsRaycast["PhysicsSystem::Raycast"]
    EventStage -.->|"데칼 생성"| DecalSystem["DecalManager / RenderTarget"]
    SimulationCore --> RenderPipeline
    RenderPipeline --> Billboard
    RenderPipeline --> Ribbon
    RenderPipeline --> MeshInst
    RenderPipeline --> SoftDepth
```

---

## 3. 단계별 상세 개발 로드맵 (Phase 1 ~ Phase 5)

### Phase 1: 물리 충돌 & 반발(Bounce) 및 바닥 상호작용 (구현 완료)
- **목표:** 입자가 지면 및 물리 콜라이더에 부딪혀 튀거나(바운스), 미끄러지거나(슬라이딩), 접촉 시 소멸하는 충돌 역학 완성.
- **주요 작업:**
  1. `EParticleCollisionMode` 열거형 정의: `None`, `FloorPlane`, `PhysicsRaycast`.
  2. `EParticleCollisionResponse` 열거형 정의: `Bounce`, `Slide`, `DieOnContact`, `Stop`.
  3. `ParticleEmitterComponent` 프로퍼티 확장: 반발 계수(`restitution`), 마찰 계수(`friction`), 바닥 높이(`floorHeight`), 프레임당 최대 검사 수(`maxCollisionChecksPerFrame`), 충돌 반경(`collisionRadius`), 최소 바운스 속도 임계치(`minBounceSpeed`).
  4. `ParticleSystem::UpdateEmitter` 적분 루프에 충돌 감지 및 반사 벡터 계산 적용:
     $$\vec{v}' = \vec{v} - (1 + e)(\vec{v} \cdot \vec{N})\vec{N}$$
  5. `FloorPlane` 초경량 고속 충돌 및 `PhysicsSystem::Raycast` 정밀 충돌 연동.
- **완료 기준:** 바닥에 튄 불꽃/파편 입자가 탄성 계수에 따라 서서히 감쇠하며 바닥에 안착하거나 슬라이딩하는 동작 검증 완료.

### Phase 2: 공간 연기 확산 역학 (부력 & 컬 노이즈 & 환경 외력) (구현 완료)
- **목표:** 연기가 위로 피어오르고(부력), 공기 저항으로 뭉게뭉게 퍼지며(드래그), 3D 노이즈를 따라 소용돌이치고(컬 노이즈), 월드 바람에 휘날리는 자연스러운 확산 구현.
- **주요 작업:**
  1. 부력(Buoyancy, $\vec{a}_{\text{buoyancy}} = (0, b, 0)$) 및 공기 저항 감쇠.
  2. 3D 무발산 컬 노이즈(Curl Noise / Turbulence, $\nabla \times \vec{\Psi}$) 벡터장 계산 및 파티클 속도 합성.
  3. 전역 바람(Global Wind, $\vec{w}$)에 의한 상대 공기 저항 가속도 연동.
  4. 시간에 따른 노이즈 장 스크롤 속도(`curlNoiseScrollSpeed`) 지원.
- **완료 기준:** 바닥에서 발생한 연기가 장애물과 기류를 타고 퍼져나가며, 위로 떠오르다 자연스럽게 흩어지는 비주얼 완성.

### Phase 3: 이벤트 방출 기반 경량화 & 충돌 이벤트 큐 (완료 및 리팩터링)
- **목표:** 엔진 코어는 가벼운 물리/역학 적분과 이벤트 방출에 집중하고, 구체적인 시각 효과(스파크/충격파 등)의 조합은 에디터와 모듈형 에셋 영역으로 위임.
- **주요 작업:**
  1. `ParticleEmitterComponent` C++ 하드코딩 변수 다이어트 (컴포넌트 비대화 해소).
  2. 프레임 단위 충돌 이벤트 구조체(`ParticleCollisionEvent`: 접촉 위치 $\vec{P}$, 법선 $\vec{N}$, 속도 $\vec{V}$, 시각 $t$) 정의.
  3. `UpdateEmitter`에서 충돌 발생 시 `collisionEvents` 버퍼에 O(1) 기록 및 매 프레임 `ClearEvents()` 자동 정리.
  4. 다중 이미터 간의 이벤트 체이닝(Parent OnCollision $\rightarrow$ Child Spawn) 및 지면 충격파/스파크 조합은 Phase 4 모듈형 에셋에서 조립하도록 책임 분리.
- **완료 기준:** 컴포넌트가 최소한의 물리 프리미티브와 이벤트 버퍼만 유지하여, 저작 도구(에디터)에서 무한히 확장 가능한 깔끔한 기반 확립.

### Phase 4: 모듈형 아키텍처 및 독립 에셋화 (`ParticleEffect` Asset) (구현 완료)
- **목표:** 단일 컴포넌트 하드코딩 구조에서 나이아가라 스타일의 다중 이미터 조합형 `.bameffect` 에셋 구조로 아키텍처 전환 완료.
- **주요 작업:**
  1. `EResourceType::ParticleEffect` (확장자 `.bameffect`) 에셋 타입 신설 및 `Resource` 계층 편입.
  2. `ParticleEmitterData`: 식별/트리거 체이닝, 방출, 역학(부력/바람/컬노이즈), 물리 충돌, 렌더링(빌보드/지면 디스크) 모듈형 데이터 정의.
  3. `ParticleEffect` 클래스: 다중 이미터 컬렉션 및 `JsonArchive` 기반 입출력(`SaveToFile`, `LoadFromFile`) 완비.
  4. `ParticleEffectComponent` 신설: 씬 엔티티에 에셋을 장착하여 재생 속도, 인스턴스별 RNG/버퍼 격리 실행 지원.
  5. `ParticleSystem`: 2단계 파이프라인(지속 방출/물리 적분 $\rightarrow$ `OnParentCollision` 이벤트 스폰 체이닝) 및 인스턴스 일괄 드로우콜 제출 연동.
  6. 예제 에셋 제작: `Resources/Effect/Explosion_Fireball.bameffect.json` (메인 발사체 $\rightarrow$ 지면 충격파 링 $\rightarrow$ 충돌 스파크 $\rightarrow$ 연기 퍼프 풀 체인).
- **완료 기준:** 여러 프리팹/엔티티에서 동일한 `.bameffect` 에셋을 참조하여 다중 이미터 연쇄 효과를 일관되게 재생 검증.

### Phase 5: 독립 프리뷰 및 전용 이펙트 에디터 (`ParticleEditorPanel`) (구현 완료)
- **목표:** 메인 씬의 방해 없이 이펙트를 실시간으로 편집하고 프레임 단위로 미세 조정하는 독립 저작 도구 구축.
- **주요 작업:**
  1. 격리된 프리뷰 뷰포트(`PreviewViewportWidget`): 메인 씬 오염 없는 독립 오프스크린 씬 (그리드, 스튜디오 라이팅, 마우스 궤도 카메라, Non-PIE 실시간 뷰포트 렌더링).
  2. 타임라인 및 재생 제어기: Play/Pause, 프레임 이동, Loop, 배속(0.1x~3.0x), 시간·프레임 카운터, 줌 초기화와 활성 파티클 수를 트랙 바로 위 Transport Bar에 배치한다. Quick Access에는 파일·저장·Undo/Redo와 카메라 포커스를 둔다.
  3. 좌측 이미터 리스트 패널: 이미터 추가/삭제/활성화 토글 및 트리거 모드(Continuous, Collision, Death) 시각화.
  4. 우측 모듈 스택 인스펙터 패널: 식별/트리거 체이닝, 수명/속도, 외력(부력/바람/컬노이즈), 물리 충돌(바운스/마찰/바닥높이), 크기/회전, 색상/머티리얼(리소스 피커 연동).
  5. 에디터 통합 및 리소스 등록: `ResourceEditorInterface` 상속, 에셋 브라우저 더블클릭(`.bameffect`, `.bameffect.json`) 시 자동 오픈 및 `ImGuiManager` 메뉴 등록.
- **완료 기준:** 에디터 패널 안에서 이펙트 제작, 실시간 뷰포트 검증, 디스크 저장 및 씬 배치까지 원스톱 워크플로우 완성.

---

## 4. 로캘 및 단축키 관리 기준

- **로캘 키:** 신규 UI 문구 및 파라미터는 번역 JSON을 직접 수정하지 않고, **`Resources/Data/Localization/Editor.csv` 및 `Engine.csv`에 원본 키를 등록**합니다.
- **단축키 중앙 집중 관리:** 에디터 재생 제어 단축키(Space = Play/Pause, `[` / `]` = Step Frame, R = Restart)는 **`ShortcutManager`(`EditorActionRegistry`)에 액션으로 등록**합니다.

---

## 5. 검증 기준 및 확인 절차

1. **물리 충돌 검증:** 경사면 및 바닥 콜라이더에 파티클을 쏘았을 때 법선 반사가 정확하며, 반발 계수($e=0.5$) 시 튀는 높이가 지수적으로 감소하는지 확인.
2. **연기 컬 노이즈 검증:** 파티클들이 직선으로 뻗지 않고 유기적인 소용돌이를 형성하며, 바닥/벽면 충돌 시 뚫고 나가지 않고 모퉁이를 따라 미끄러지는지 확인.
3. **결정론적 스크러빙 검증:** 시드를 고정했을 때 타임라인을 $t=1.0\text{s}$ 위치로 앞뒤로 스크러빙해도 매번 동일한 위치/형태가 나타나는지 확인.
4. **저장 및 복원 검증:** `.effect` 에셋 저장 후 씬을 재열거나 에디터를 재시작했을 때 모든 모듈과 커브 데이터가 무손실 복원되는지 확인.

## 6. ActionTimeline과 공통 시간축 적용 (2026-11-09)

- 파티클 에디터 하단에 공통 눈금자, 재생 헤드, 트랙 막대, 확대·이동과 구간 편집을 적용했다. 라벨과 막대로 에미터를 선택하고, 연속 방출과 부모 이벤트 트랙은 서로 다른 색과 아이콘으로 표시한다.
- `ParticleEmitterData::emissionStartTime`과 `emissionDuration`, `ParticleEffect`의 전체 길이를 저장한다. 누락된 값은 0이다. 지속 시간 0은 고정 방출 종료가 없고 전체 길이 0은 전체 방출 제한이 없다는 의미다. 비어 있는 과거 파일의 편집기 시간축은 최소 5초다.
- 방출 구간은 새 입자의 생성만 제한한다. 연속 방출 및 기존 부모 충돌 이벤트에 적용하며, 이미 생성된 입자는 자신의 수명대로 적분한다. 부모 사망 트리거는 별도 런타임 검증/구현 대상이다.
- 파티클 트랙 막대는 방출 또는 이벤트 수신 가능 구간이며 다이아몬드는 실제 발생 시각이 아닌 구간 편집 경계다. 종료가 지정되지 않은 행은 끝 다이아몬드를 그리지 않는다. 유한한 방출 종료 뒤의 옅은 꼬리는 마지막 생성 시각이 종료 경계에 가깝고 최대 수명을 갖는다는 가정의 추정치이며, 실제 생성·충돌·소멸 결과는 아니다. 전체 방출 제한을 고려하고 무제한 방출, 비활성 이미터와 미구현 트리거에서는 꼬리를 추정하지 않는다. 프레임 단위 시뮬레이션에 따른 오차도 있을 수 있다.
- 시간축 표시 범위는 예상 꼬리까지 확장하지만 저장된 전체 길이와 프리뷰 종료는 변경하지 않는다. 프리뷰 종료 이후의 꼬리는 빗금으로 구분하고 툴팁으로 안내한다. 이 표시는 프리뷰의 자동 연장이나 실제 이벤트 마커를 구현하지 않는다.
- 새 단축키 기본값은 ActionTimeline과 동일한 Space, 좌/우, Home/End, Ctrl+L, F, Delete다. Ctrl+Z/Y, Ctrl+S도 파티클 편집기 문맥에 등록한다.
- 사용자 검증은 기존 파일 재생과 새 파일 저장/재열기, 종료 경계에서 신규 방출만 멈추는지, 부모 참조가 있는 에미터 삭제 후 Undo, 0.5×/1×/2× 배속, 동일 시간 앞뒤 탐색, 좁은 도킹 폭·큰 배율에서 조작 가능 여부를 포함한다. 실행 확인은 남아 있다.

## 7. 게임플레이 상호작용 중심 후속 로드맵 (2026-12-03)

GPU 파티클(`MeshAndSplineParticlePlan.md` 12절) 이후의 후속은 그래픽 품질보다 게임플레이와의 연결을 먼저 한다(사용자 결정). 점검 결과 게임 → 파티클 제어(정지·부착·파라미터), 파티클 → 게임 출력(충돌 이벤트), 동시 다수 이펙트의 규모 관리가 비어 있었다.

| 순서 | 묶음 | 내용 | 상태 |
|---|---|---|---|
| 1 | 결함·계약 정리 | `OnParentDeath` 구현, 이펙트 경로 레이캐스트 프레임당 상한, 엔티티별 히트스톱 적용 | 실행 확인(히트스톱 검증 보류) |
| 2 | 제어 API | 그래프 노드: 단일·복합 이펙트 생성(엔티티·소켓 부착), 정지, 방출 정지, 재생 속도. 인스턴스 파라미터 최소 3종(방출량·색·크기 배율, CPU·GPU 공통) | 실행 확인 |
| 3 | 규모 관리 | 이펙트 경계(형상 + 최대 속도 × 수명), 화면 밖·거리에서 시뮬레이션 건너뛰기·방출 감소, 프로젝트 전역 입자 예산과 통계 | 실행 확인 |
| 4 | 충돌 이벤트 출력 | 이펙트 단위 충돌 이벤트를 그래프 이벤트·이벤트 바인딩 소스로 노출(프레임당 상한) | 실행 확인 |
| 5 | GPU 상호작용 정책 + 깊이 충돌 | "이벤트가 필요한 이미터는 CPU, 대량 시각 효과는 GPU" 문서화. GPU는 깊이 버퍼 충돌(튕김·멈춤)만, 이벤트는 만들지 않음 | 실행 확인(미끄러짐 수정 포함) |
| 6 | 힘 영역 | 바람·항력은 환경 E4(`EnvironmentAndFoliageAdvancementPlan.md`). 끌어당김·소용돌이 영역은 E4와 함께 설계 | E4로 이관 |
| 7 | 품질 | 알파 정렬, GPU 그림자, GPU 메시 파티클, 스플라인 Flow·Swirl, 응집 | 필요 확인 시 |

### 7.1 1단계 구현 (2026-12-03, 빌드·실행 전)
- **`OnParentDeath`:** 이펙트 이미터가 수명 만료 입자의 월드 위치·속도를 `ParticleEmitterInstance::deathEvents`(프레임당 128개 상한, 충돌 이벤트와 같은 구조)에 쌓고, 자식 이미터가 `OnParentCollision`과 같은 경로로 그 위치에서 `triggerBurstCount`개를 만든다. 바닥 지우기·`DieOnContact`로 사라진 입자는 사망 이벤트가 아니다(수명 만료만). 단일 `ParticleEmitterComponent`에는 하위 이미터가 없으므로 해당 없음.
- **GPU 정책:** 이벤트 트리거 자식이 있는 부모 이미터는 GPU 이미터라도 CPU로 돈다(GPU는 이벤트를 만들지 않는다). 자식 자체는 원래대로 CPU다(`CanSimulateOnGpu`).
- **레이캐스트 상한:** `ParticleEmitterData::maxCollisionChecksPerFrame`(기본 100, 기존 로캘 키 `PROP_MAX_COLLISION_CHECKS` 재사용). 상한을 넘은 입자는 그 프레임에 충돌 없이 움직인다.
- **엔티티별 히트스톱:** `ParticleEffectComponent`·`ParticleEmitterComponent`·`CompositeVFXComponent` 갱신 dt에 `CombatEffectService::GetEntityTimeScale`(계층 루트 기준)을 곱하고, 0이면 그 프레임을 건너뛴다(전역 히트스톱과 같은 동작). 히트스톱 루트 탐색(`CombatEffectService::FindHitstopRoot`)은 계층 부모 외에 소켓 부착(`SocketAttachmentComponent::targetEntity`)도 따라간다(2단계에서 보완, 최대 64단계). 부착도 계층도 없이 월드 위치에 생성된 이펙트는 캐릭터의 히트스톱을 따르지 않는다.
- **에디터:** 파티클 타임라인의 꼬리 추정이 사망 트리거도 대상으로 한다(6절의 "부모 사망 트리거는 별도 구현 대상" 해소).

### 7.2 2단계 구현 (2026-12-03, 빌드·실행 전)
- **그래프 노드(`GraphGameplayLibrary.h`, 범주 VFX):** 생성 노드는 엔티티 번호(실패 시 -1)를 돌려주고 나머지 노드가 그 번호를 받는다.

  | 노드 | 동작 |
  |---|---|
  | `VFX.SpawnParticleEffect` | 단일 `.bameffect`를 위치에 생성. 재생 길이가 있으면 끝나고 입자가 사라진 뒤 지워지고, 길이 0(무한)이면 `StopVFX`로 멈춘다 |
  | `VFX.AttachToSocket` | 타임라인 노티파이와 같은 `SocketAttachmentComponent`를 붙인다(대상 -1 = 그래프 엔티티, 뼈 이름 비면 원점). 위치는 다음 액션 타임라인 갱신부터 따라간다 |
  | `VFX.StopVFX` | `immediate=false`: 복합은 `Release()`, 단일은 `stopEmission` 후 남은 입자가 사라지면 지운다. `true`: 바로 지운다 |
  | `VFX.SetPlayRate` | 복합·단일 `playRate`(0 이상) |
  | `VFX.SetParameters` | 방출 비율(0~1), 색 배율(RGBA), 크기 배율 |

  기존 `VFX.SpawnCompositeVFX`는 엔티티 생성부를 공통 함수(`Detail::CreateVFXEntity`)로 옮겼고 동작은 같다.
- **인스턴스 배율(런타임 값, 저장 안 함):** `ParticleEffectComponent`·`CompositeVFXComponent`의 `emissionScale`·`colorScale`·`sizeScale`. CPU는 연속 방출의 방출률 누적과 버스트 개수(반올림)에 방출 비율을, 매 갱신 수명 색·크기에 배율을 곱한다. GPU는 그리기 상수의 시작·끝 색과 크기 배율에 곱하고, 방출 비율은 `GpuParticleSpawnConstants::control.y`(float 비트)로 넘겨 Compute가 입자 번호의 난수(stream 9)로 솎아낸다. GPU는 "태어난 수 = 경과 시간 × 방출률"로 입자 번호를 정하므로 방출률 자체를 바꾸면 재생 중 번호가 건너뛴다. 그래서 비율을 0~1로 제한하고 솎아내기를 쓴다(늘리려면 에셋 방출률을 올린다). 이벤트 트리거 버스트와 메시→파티클 경계 방출에는 방출 비율을 적용하지 않는다. 이벤트로 생성된 입자는 다음 갱신까지 한 프레임 동안 배율 없는 색·크기로 그려질 수 있다.
- **결함 수정(복합 VFX 안의 GPU 이미터):** 복합 VFX 파티클 트랙도 `UpdateEffectComponent`를 거쳐 GPU로 시뮬레이션되었지만, 복합 VFX 렌더 루프는 CPU 입자만 그려 GPU 이미터가 보이지 않았다. 트랙의 임시 컴포넌트에 `allowGpu = false`를 두어 CPU로 돌린다. 복합 트랙에서 대량 GPU 입자가 필요해지면 렌더 루프에 GPU 그리기 제출을 추가한다.
- **정지 판정:** `IsActionTimelineParticleFinished`가 `stopEmission`이면 재생 길이(0 포함)와 무관하게 남은 입자가 사라졌을 때 끝으로 본다.
- **검사:** `GraphExecutionCheck`의 노드 등록 목록에 새 노드 5개를 추가했다.

### 7.3 3단계 구현 (2026-12-03, 빌드·실행 전)
- **프로젝트 설정(`ProjectSettings`, 그래픽 설정의 "파티클 예산" 묶음):** `ParticleMaxCpuParticles`(기본 50000), `ParticleSimulationDistance`(m, 기본 0 = 끔). 에디터(`ImGuiManager`)와 Client(`ClientGameRuntime`)가 `ParticleSystem::SetScaleBudget`으로 넘긴다.
- **전역 CPU 입자 예산:** `ParticleSystem::OnUpdate`가 직전 프레임에 센 CPU 입자 수(단일 이미터, 파티클 이펙트, 복합 VFX 트랙. `UpdateEffectComponent`가 갱신 전에 센다)가 상한 이상이면 이번 프레임의 새 연속 방출과 이벤트 생성을 멈춘다. 이미 있는 입자는 수명대로 산다. 한 프레임 늦게 판정하므로 상한을 조금 넘을 수 있다. GPU 입자와 메시→파티클 경계 방출은 제외한다(각자 칸 수·변환 예산이 있다). 판정은 0.5초가 지나면 버려 `OnUpdate`가 돌지 않는 에디터 편집 중 미리보기 방출을 막지 않는다. 다만 미리보기 입자도 집계에 들어간다.
- **시뮬레이션 거리:** 모든 활성 뷰포트 카메라에서 거리보다 먼 무한 반복 이펙트(재생 길이 0, 방출 정지 전), 단일 이미터, 반복 재생 복합 VFX(방출 정지 전)는 갱신을 건너뛴다. 남은 입자는 그 자리에 멈춘 채 그려진다. 재생 길이가 있는 이펙트는 끝나야 정리되므로 계속 돈다. 카메라가 없으면 멈추지 않는다. 에디터에서는 미리보기 뷰포트 카메라도 포함되므로 덜 멈출 수 있다.
- **GPU 그리기 경계:** GPU 이미터(즉시 교체 제외)마다 `형상 + (최대 속력 + |바람| + 와류 세기) × 수명 + ½|중력+부력|·수명² + 최대 크기`(× 이미터 최대 축척, 최소 1) 반경의 경계를 만들어 `GpuParticleDrawCommand::worldBounds`로 넘기고, `Renderer::RenderGpuParticles`가 카메라 프러스텀 밖이면 그리지 않는다. 월드 시뮬레이션은 입자가 태어난 자리에 남으므로 최근 두 수명 구간의 이미터 위치 범위를 감싼다. Compute 갱신은 그대로 돈다.
- **통계(메트릭 패널):** 거리 때문에 멈춘 이미터·이펙트 수, CPU 입자 예산 도달 경고.
- **하지 않은 것:** CPU 입자의 화면 밖 시뮬레이션 정지(CPU 경계 계산이 없다), 거리별 방출 감소(LOD), GPU 칸 수 전역 예산.

### 7.4 4단계 구현 (2026-12-03, 빌드·실행 전)
- **이벤트 `Particle.Collision`(`EventBindingSystem`):** 이펙트 엔티티(`ParticleEffectComponent` 또는 `CompositeVFXComponent`)에 붙은 `EventBindingComponent`로 보낸다. 값은 충돌 속력, 상대는 레이캐스트로 맞은 엔티티(`ParticleCollisionEvent::hitEntity`, 바닥 평면이면 없음), 위치는 충돌 지점이다. 위치 인자를 위해 `Dispatch`에 `position`(기본 0)을, 읽기용으로 `GetCurrentPosition()`을 더했다. 인스펙터의 이벤트 이름 목록에 나온다.
- **이미터 옵션:** `sendCollisionEvents`(기본 끔), `maxCollisionEventsPerFrame`(기본 4, 1~128). 켠 이미터만 보내고 이미터마다 프레임당 상한까지만 보낸다(파편 100개가 한 번에 닿아도 소리 4개). 충돌 이벤트는 CPU 경로만 만들므로, 이 옵션을 켠 이미터는 GPU 시뮬레이션을 켜도 CPU로 돈다(1단계의 이벤트 자식 정책과 같다).
- **발행 시점:** `SimulateSceneParticles`·`SimulateSceneVFX`가 이번 프레임에 갱신한 엔티티만 모아 순회가 끝난 뒤 보낸다. 보낼 이벤트를 먼저 복사하고, 바인딩이 엔티티를 지우면 멈춘다. 갱신하지 않은(히트스톱 0, 거리 밖) 엔티티는 지난 이벤트를 다시 보내지 않는다.
- **그래프 노드(범주 이벤트):** `EventBinding.GetPosition`, `EventBinding.GetValue`, `EventBinding.GetOther`(엔티티 번호, 없으면 -1). 이벤트 바인딩의 Graph 대상(`Event.OnCustomEvent`)이 실행되는 동안만 유효하다. 함수·스크립트 대상은 `EventBindingSystem::GetCurrent*`를 직접 쓴다.
- **런타임 생성 이펙트:** 그래프 `VFX.Spawn*` 노드로 만든 엔티티에는 바인딩이 없으므로 이벤트를 받으려면 이펙트와 `EventBindingComponent`·`GraphBindingComponent`를 가진 프리팹을 `Entity.SpawnPrefab`으로 생성한다.
- **알려진 한계:** 복합 VFX 트랙은 한 프레임에 방출·잔여 두 번 갱신될 수 있어 첫 갱신의 충돌 이벤트가 지워질 수 있다. 바인딩 실행 시간이 파티클 시뮬레이션 통계(ms)에 포함된다.

### 7.5 5단계 구현 (2026-12-03, 빌드·실행 전)
- **GPU 상호작용 정책(코드 기준):** GPU 이미터는 게임플레이로 아무것도 돌려주지 않는다. 충돌 이벤트(`sendCollisionEvents`), 이벤트 자식(`OnParentDeath`·`OnParentCollision`), 물리 레이캐스트 충돌, 복합 VFX 트랙은 CPU로 돈다. 바닥 평면과 화면 깊이 충돌은 GPU에서 시각 응답만 한다.
- **GPU 바닥 평면:** 이전에는 월드 시뮬레이션 + 소멸만 GPU였다. 이제 튕김·미끄러짐·멈춤·소멸 모두, 로컬 시뮬레이션도 CPU와 같은 식으로 처리한다(`RespondToCollision`).
- **화면 깊이 충돌(`SceneDepth`):** Compute가 모든 패스보다 먼저 돌아서 **지난 프레임** G-Buffer(위치·법선·디퓨즈 알파)와 그 카메라로 판정한다. 입자가 보이는 표면 뒤 `반경 + 깊이 두께` 안에 있고 표면 쪽으로 움직이면 닿은 것으로 본다. 디퍼드 뷰포트가 `Renderer::SetParticleCollisionView`로 장면마다 처음 등록한 뷰포트 하나를 쓰고, 명령의 `scene`이 같을 때만 묶는다(미리보기·다른 장면 G-Buffer에 잘못 부딪히지 않는다).
- **CPU 대체:** `SceneDepth` 이미터가 CPU로 돌면(GPU 끔, 이벤트·이벤트 자식, DX12 아님) 물리 레이캐스트로 대신한다(`maxCollisionChecksPerFrame` 적용). 구형 `ParticleEmitterComponent`도 같다.
- **알려진 한계:** 화면 밖·하늘·가려진 표면 뒤에서는 통과한다. 한 프레임 늦은 표면이라 빠르게 움직이는 물체에는 늦게 닿는다. 같은 장면을 두 뷰포트가 그리면 먼저 등록한 쪽만 쓴다(`shortcut:` 주석). 표면에 닿은 순간을 모르므로 튕김의 남은 이동은 단계 전체로 계산한다. 직교 카메라는 카메라 위치에서 표면 방향으로 거리를 재므로 두께가 정확하지 않다. 상수 320→416바이트(`BINDING_LAYOUT.md`).

### 7.6 검증 대기 목록 (1~5단계, 사용자 실행)
빌드는 1·2단계 확인. 3~5단계는 빌드 전. 아래는 모두 실행 확인 전이다.
1. **사망 트리거:** 자식 이미터를 "On Parent Death"·부모 0으로 두면 부모 입자가 사라진 자리마다 버스트가 나온다. 부모에 GPU를 켜도 동작하고(부모가 CPU로 돈다) GPU 입자 통계에 그 이미터가 잡히지 않는다.
2. **레이캐스트 상한:** PhysicsRaycast 이미터 입자 2000개에서 시뮬레이션 시간이 크게 늘지 않고, 상한 10이면 일부가 통과한다.
3. **히트스톱:** 소켓에 붙은 이펙트(타임라인 노티파이, `VFX.AttachToSocket`)가 캐릭터 히트스톱 동안 멈추고 다른 이펙트는 계속 움직인다. 루프 사운드가 있는 복합 VFX의 소리 상태도 본다.
4. **그래프 노드:** `SpawnParticleEffect` → `AttachToSocket` → `StopVFX(immediate=false)`에서 입자가 자연스럽게 사라지고 엔티티가 지워진다. `immediate=true`면 바로 지워진다. 길이 0인 이펙트도 정지 후 지워진다. `SetPlayRate`, `SetParameters`(색·크기) 반영.
5. **방출 비율:** GPU 이미터에서 `emissionScale` 0.5로 입자가 절반 정도로 줄고, 재생 중에 바꿔도 끊기거나 튀지 않는다. CPU 이미터도 같다.
6. **복합 VFX 안 GPU 이미터:** GPU를 켠 이미터가 복합 VFX에서 보인다(CPU로 돈다).
7. **CPU 입자 예산:** 상한을 1000으로 낮추면 메트릭에 예산 경고가 뜨고 입자 수가 1000 근처에서 멈춘다. 예산을 넘긴 뒤 PIE를 끄면 파티클 에디터 미리보기가 정상 방출한다.
8. **시뮬레이션 거리:** 거리를 20 m로 두고 반복 이펙트에서 멀어지면 메트릭의 "멈춘 이미터·이펙트" 수가 늘고, 다가가면 다시 움직인다. 1회 재생 이펙트는 멀어도 끝까지 재생되고 지워진다.
9. **GPU 경계 컬링:** GPU 이미터를 화면 밖으로 돌리면 그리기 횟수가 줄고, 화면 가장자리·빠르게 움직이는 월드 이미터의 꼬리에서 입자가 갑자기 사라지지 않는다.
10. **충돌 이벤트:** 바닥 평면 충돌 이미터에 "충돌 이벤트 보내기"를 켜고, 이펙트 엔티티에 `Particle.Collision` → Graph(`Event.OnCustomEvent` 태그) 바인딩을 두면 그래프가 실행되고 `Get Event Position`이 충돌 지점, `Get Event Value`가 속력을 준다. 입자 100개가 동시에 닿아도 프레임당 4번까지만 실행된다. 레이캐스트 충돌이면 `Get Event Other`가 맞은 엔티티다. 복합 VFX 엔티티에서도 같다. 바인딩에서 이펙트 엔티티를 지워도 충돌하지 않는다.
11. **GPU 바닥 응답:** GPU 시뮬레이션 이미터에 바닥 평면 + 튕김/미끄러짐/멈춤을 켜면 통계에서 GPU 입자로 남고(CPU로 떨어지지 않음) CPU로 돌릴 때와 비슷하게 튕긴다. 로컬 시뮬레이션에서도 같다.
12. **GPU 화면 깊이:** `화면 깊이 (GPU)` + 튕김으로 경사·계단 메시 위에 뿌리면 표면 법선 방향으로 튕긴다. 카메라를 돌려 표면이 화면 밖으로 나가면 통과한다(정상). 두께를 크게 하면 기둥 뒤를 지나는 입자가 기둥 앞에 막히는지로 두께 효과를 확인한다. 파티클 에디터 미리보기에서는 충돌하지 않는다(정상). PIE 중 편집 씬과 플레이 씬이 각자 자기 G-Buffer로 부딪힌다. GPU를 끄면 레이캐스트로 대신 부딪힌다.
13. **공통:** `GraphExecutionCheck` 통과, `gpuParticleSpawnCS` 셰이더 컴파일, 로캘 JSON 재생성 후 키 누락 없음, 기존 `.bameffect` 열림.

### 7.7 검증 결과와 수정 (2026-12-04, 사용자 실행)
- **통과:** 1, 2, 4~12. 10(충돌 이벤트)은 `Particle.Collision` → Graph 바인딩에서 충돌 지점에 이펙트가 생성되는 것까지 확인했다.
- **보류:** 3(히트스톱). 히트스톱을 거는 전투 흐름에서 함께 확인한다.
- **미확인:** 13의 `GraphExecutionCheck` 단독 실행 결과는 따로 보고받지 않았다(에디터 빌드와 셰이더 컴파일은 실행 확인으로 갈음).
- **빌드 오류 수정:** `ParticleEmitterComponent.h`가 `ParticleCollisionEvent::hitEntity`에 쓰는 `entt::entity`를 포함하지 않아 C2039가 났다. `<entt/entity/entity.hpp>`를 포함한다.
- **미끄러짐 수정(CPU 이미터·이펙트 경로, GPU `RespondToCollision`):** 미끄러짐이 속도만 면 방향으로 바꾸고 위치를 충돌 지점에 두어, 바닥에 붙은 입자(충돌 비율 0, 충돌 지점 = 시작 위치)가 움직이지 않았다. 이제 튕김처럼 충돌 뒤 남은 시간(`dt × (1 − hitFraction)`) 동안 면을 따라 이동한다. 남은 이동 중 재충돌은 검사하지 않는다(튕김과 같다).
- **설명만 한 사항:** "충돌 이벤트 보내기"를 켠 이미터는 GPU를 켜도 CPU로 돌므로(7.4) CPU 입자 예산 경고의 대상이 된다. 7번 검증에서 낮춘 예산을 되돌려야 한다.
- **남은 로드맵:** 6단계(힘 영역)는 환경 E4로 이관, 7단계(품질)는 필요가 확인될 때 한다. 이 계획에서 바로 이어 할 단계는 없다.

