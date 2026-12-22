# BamEngine Architecture Audit Baseline (UR-03 / ARCH-01)

- 작성일: 2026-12-14 (최종 갱신: 2026-12-22 · 로컬 `main` `46a9c5e2`)
- 검사 도구:
  - [audit_architecture.py](../../../Tools/Audit/ArchitectureAuditor/audit_architecture.py) (읽기 전용 정적 `#include "..."` 및 순환 SCC 분석)
  - [audit_layer_boundaries.py](../../../Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py) (Engine / Editor / Client / Plugin 계층 책임 누수 정적 분석)
- 실행 명령:
  ```powershell
  python Tools/Audit/ArchitectureAuditor/audit_architecture.py
  python Tools/Audit/ArchitectureAuditor/audit_architecture.py --headers-only
  python Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py
  ```

## 기준선 요약 (2026-12-14 최초 → 2026-12-22 현행)

| 항목 | 최초 기준선 (`2026-12-14`) | UR-08/09/10 완료 후 (`2026-12-15`) | Phase 1~4 후 (`2026-12-22` · `a474c315`) | **현행 기준선 (`2026-12-22` · `46a9c5e2`)** |
| --- | --- | --- | --- | --- |
| Engine 파일 수 | 748 | 761 | 926 | **902** (`Plugins/` 이관 반영) |
| Editor 파일 수 | 399 | 407 | 496 | **498** |
| Engine 모듈 수 | 24 | 24 | 26 | **26** |
| 고유 모듈 간 `#include` 간선 수 (헤더 전용) | 110 | 97 | 105 | **96** |
| 고유 모듈 간 `#include` 간선 수 (전체 `.cpp` 포함) | 176 | 152 | 150 | **148** |
| 순환 SCC (크기 > 1, 헤더 전용) | 1개 (**21개 모듈**) | **0개** | **0개 (`None detected.`)** | **0개 (`None detected.`)** |
| 순환 SCC (크기 > 1, 전체 `.cpp` 포함) | 1개 (**23개 모듈**) | 1개 (15개 모듈) | **0개 (`None detected.`)** | **1개 (9개 모듈 — P0/P4 `Runtime` 훅 `.cpp` 참조)** |
| `Engine` → `Editor` 역방향 include | **0** | **0** | **0** | **0** |

### 2026-12-22 모듈·플러그인 분리(`P0~P4`) 및 후속 고도화 실측 (`46a9c5e2`)

- **헤더 DAG 완전 유지 · `.cpp` 구현부 후속 분리 후보 포착 (`audit_architecture.py`)**:
  - `BamAvatar` 등 플러그인 이관으로 `Engine` 스캔 파일이 `926 → 902`, 헤더 전용 간선이 `105 → 96`, 전체 간선이 `150 → 148`로 줄었으며 **헤더 전용 순환 SCC는 0개(`None detected.`)**, `Engine → Editor` 역방향 include는 **0건**, `Core` Fan-Out은 **0**을 유지한다.
  - 다만 Phase P0/P4 자가 등록 훅 도입 과정에서 `AI`, `Graph`, `Navigation`, `Network`, `Spline`, `Terrain`, `Tilemap`, `VFX`의 `.cpp`가 `Runtime` 측 레지스트리 헤더를 include하면서 `Runtime` Fan-In이 `0 → 8`로 늘고 `.cpp` 전용 순환 SCC 1개(9개 모듈)가 새로 포착되었다. 해당 레지스트리 인터페이스를 `Core` 계층으로 내리는 작업은 후속 정리 대상으로 추적한다.
- **계층 책임 경계 실측 (`audit_layer_boundaries.py`, exit 0)**:
  - **위반 0건 유지 항목**: `LAY-01` 샘플 셰이더 **0건** · 미격리 장르 `.cpp` **0건**, `LAY-02` Engine 내 ImGui / 에디터 셰이더 / 프리뷰 분기 **0 / 0 / 0건**, `LAY-03` VFX `PlayState` **0건**, `LAY-05` `Client → Editor` **0건**, `LAY-06` `Editor` 내 헤드리스 에셋 도구 **0건**, `LAY-07` `Core → Plugins` 역참조 **0건** · 미가드 include **0건**.
  - **점진 축소 추적 항목**: `LAY-01` 장르 헤더 등 7파일, `LAY-03` `Picking` 참조 **16파일**(`17 → 16`), `LAY-04` `BAM_EDITOR` **67건**(`Core` 12, `Resource` 9, `Runtime` 9, `Graph` 8, `World` 8, `Plugin` 7, `Animation` 5, `Model` 4, `Render` 4, `Terrain` 1).
- **로캘·입력·UI 엄격 감사 (`audit_localization.py --strict`, exit 0)**: **1,450파일 · 6,447키**, 8/8 전 항목 오류 **0건**.

### 2026-12-20~22 대규모 구조 개편(`Phase 1~4`) 및 아바타·RL 확장 이후 실측 (`a474c315`)

- **전 모듈 완전 비순환 DAG 달성 (`scc_cycles = []`)**:
  - 2026-12-20 대규모 구조 개편 `Phase 1`(`Q1-B/C`, [ArchitectureQualityOverhaulPlan.md](../../Plans/Roadmap/ArchitectureQualityOverhaulPlan.md))을 통해 기존 15개 모듈에 걸쳐 남아 있던 `.cpp` 구현부 순환 SCC를 **0개**로 완전 해소했고, 이후 `Timeline`·`Avatar` 2개 신규 모듈과 RL(`Simulation`) 확장이 추가된 `a474c315` 시점에도 **헤더 전용(간선 105)과 전체 `.cpp` 포함(간선 150) 모두 순환 SCC 0개**를 유지했다.
  - 조립 계층인 `Runtime`(Fan-Out 23, Fan-In **0**)과 기반 리프인 `Core`(Fan-Out **0**, Fan-In 25), `Input`/`Resource`/`Time`(각 외부 의존 `Core` 단독)의 단방향 계층 경계가 유지되었다.
- **계층 책임 경계 실측 (`audit_layer_boundaries.py`, `a474c315`)**:
  - `LAY-01` 7파일(미격리 `.cpp` 0건), `LAY-02` 0/0/0건, `LAY-03` Picking 17파일(`PlayState` 0건), `LAY-04` `BAM_EDITOR` 60건, `LAY-05` 0건, `LAY-06` 0건.

#### 현행 상위 Fan-Out / Fan-In (`audit_architecture.py`, 전체 `.cpp` 포함, `a474c315`)

| 상위 Fan-Out 모듈 | 의존 모듈 수 | 상위 Fan-In 모듈 | 피의존 모듈 수 |
| --- | --- | --- | --- |
| `Runtime` (조립 계층) | 23 | `Core` (기반 리프) | 25 |
| `Graph` | 17 | `World` | 21 |
| `Timeline` | 11 | `Resource` | 16 |
| `VFX` | 10 | `Render` | 13 |
| `Avatar` | 8 | `Physics` | 11 |
| `Terrain` / `UI` | 각 7 | `Animation` | 8 |
| `Camera` / `Navigation` / `Render` / `Tilemap` | 각 6 | `Gameplay` | 7 |
| `Animation` / `Model` / `Simulation` | 각 5 | `Audio` / `Sprite` | 각 5 |

---

## 과거 단계별 개편 이력 보존 (2026-12-14 ~ 2026-12-15)

### UR-04/05 헤더 이동 및 정리 완료 내역 (`2026-12-14`)
- `Systems.h` · `RuntimeSystemManifest.h` → `Engine/Source/Runtime/Public/` (`AI`, `Gameplay`, `Graph`, `Input`, `Navigation`, `Network` 분리)
- `ComponentEnable.h` → `Engine/Source/Core/Public/`
- `Resources.h` → `Engine/Source/Runtime/Public/` (`Audio` 분리, `Resource` 헤더 Fan-Out 8 → 2)
- `RenderComponents.h` → `Engine/Source/Runtime/Public/` (`Camera`, `Model`, `Spline`, `Sprite`, `Terrain`, `Tilemap`, `VFX` 분리, `Render` 헤더 Fan-Out 10 → 5)
- `Core/Public/Structs.h`에서 `RenderTypes.h`·`Vertex.h` 제거 및 `Render/Public/Renderer.h`에 `Vertex.h` 추가 (`Core` 분리, **`Core` 헤더 Fan-Out 0 — 완전한 리프 기반 모듈**)
- `TriggerEvent.h` → `Engine/Source/Core/Public/` (`World → Physics` 헤더 간선 제거, 고유 간선 99 → 98)
- `UIEllipseMaskGeometry.h` · `UIAlphaMaskGeometry.h` → `Engine/Source/Render/Public/` (`Render → UI` 제거)
- `TextureMipLayout` → `Engine/Source/Resource/Public/TextureMipLayout.h` 분리 (`ResourceStreamer.h`·`TextureMipCache.h` 공유, `Resource → Render` 제거)
- **결과: 전체 24개 Engine 모듈의 헤더 의존성 순환 SCC 0개 달성 (완전 비순환 DAG, 고유 간선 110 → 97)**
- 참고: `SkinnedMeshRendererComponent.h → Skeleton.h`, `AnimationIK.h → PhysicsSystem.h`는 순환을 만들지 않는 단방향 간선이므로 유지한다.

### UR-08/09/10 1~6차 개편 내역 (`feat/arch-renewal-ur08`, `2026-12-15`)
- **UR-08 1~4차**: `EngineContext`·`RuntimeLifecycleHooks`·`RuntimeFeatureBindings.cpp` 분리, `RuntimeSettingsServiceCallbacks` + `RuntimeSettingsBindings.cpp` 이관, `ReflectionRegistry`의 `PopulateEngineReflection`/`RegisterComponentOperations` → `EngineReflectionBindings.cpp` 이관, `LocalizationManager`의 `LocalizationFileReader` 주입 및 `PakArchive.cpp` RAII 등록으로 `Core → Resource` 제거, `ResourceLoaders.cpp` → `Runtime/Private/` 이동 및 7개 시스템의 `RenderComponents.h` 제거로 `Runtime` Fan-In 0 달성.
- **UR-08 5차**: GPU 업로드·스트리밍·시작 매니페스트 구현 4개(`ResourceUpload.cpp`, `ResourcePreloader.cpp`, `ResourceStreamer.cpp`, `StartupResourceLoader.cpp`)를 `Engine/Source/Render/Streaming/Private/`로 이동해 **`Resource` 모듈의 `Render` 역의존 완전 제거(전체 순환 SCC 탈출, `Resource` 외부 의존 `Core` 단독)**. `NetworkSystem::RegisterBuiltinComponentReplicators()`(`HealthComponent` 복제)를 `Engine/Source/Runtime/Private/NetworkGameplayBindings.cpp`로 이관(`#if !defined(__EMSCRIPTEN__)`)해 `Network → Gameplay` 간선 제거.
- **UR-08 6차**: `ReflectionRegistry`에 `ComponentAssetPathBinding` 등록을 추가하고 6개 컴포넌트의 직렬화 경로 어댑터를 `Runtime/Private/EngineReflectionBindings.cpp`로 이관(`SceneArchive.cpp`에서 `GraphBindingComponent`·`AnimatorComponent`·`ActionTimelineComponent`·`TerrainComponent` 제거 → **`World → Terrain` 0건**). `EventBindingSystem::SetGraphEventBridge`, `PhysicsSystem::SetExternalTriggerDispatcher`, `SceneManager::RegisterScenePreparedCallback`을 도입하고 `GraphSystem::OnInitialize()`/`Free()`에서 자동 등록·해제하도록 전환해 **`Graph`·`Network`·`AI` 3개 모듈이 한 번에 전체 순환 SCC 탈출**.
- **UR-09 1~6차**: `PrefabFile::Save`/`Instantiate` 분리 및 Editor 4곳 이관, `ResourceManagerPersistence.cpp` 분리, `ModelInstance::*` 경계 신설 및 Editor 6곳 이관, `InspectorPanel` → `InspectorPrefabAndModel.cpp` + `InspectorMultiSelection.cpp` 분리(-644줄), `AnimatorGraphPanel` → `AnimatorGraphBlend2D.cpp` + `AnimatorGraphPreview.cpp`(-662줄) + `AnimatorGraphParametersAndLayers.cpp`(-492줄, 3466→2312줄), `Application` → `ApplicationSceneLifecycle.cpp` 분리(-153줄, 1324→1171줄), `ContentBrowserPanel` → `ContentBrowserTreeAndModals.cpp` + `ContentBrowserHeaderBar.cpp` 분리(-953줄, 4250→3297줄).
- **UR-10 1~6차**: `EngineCoreLeaf`, `EngineSplineCore`, `EngineTime`, `EngineAICore`, `EngineInputCore`, `EngineAudioCore`(`AudioMixer`), `EngineNetworkCore`(비-Emscripten, 8개 `.cpp`), `EngineAnimationCore`(`BlendTree1D`, `BlendTree2D`, `AnimationEvaluator`, `AnimationRetarget`, `ActionTimelineEvents`) OBJECT 타깃(`UNITY_BUILD OFF`, `DISABLE_PRECOMPILE_HEADERS ON`) 분리 — 기존 3개 포함 **총 11개 독립 OBJECT 타깃**(Emscripten 10개).
- **2026-12-15 당시 실측**: Engine 파일 761개, Editor 파일 407개, 헤더 전용 순환 SCC **0개 유지**(간선 97), 전체(`.cpp` 포함) 교차 모듈 간선 **176 → 152 (-24)**, **`Core` 전체 Fan-Out 12 → 0**, **`Runtime` 전체 Fan-In 5 → 0**, 전체 순환 SCC **23개 → 15개 모듈**(이후 2026-12-20 `Phase 1`에서 **0개**로 최종 해소).

### 참고 사항
- `audit_architecture.py`는 동일한 파일명을 가진 모호한 헤더와 조건부 전처리기(`#if`)를 구분하지 않으므로, 실제 링크/타깃 분리 판단 전에는 [RuntimeHeaderDependencies.md](RuntimeHeaderDependencies.md) 및 컴파일러 의존성 그래프와 교차 확인한다.

## 기존 핵심 코드 지도 색인
- [RuntimeCodeMap.md](RuntimeCodeMap.md) — 초기화·프레임·종료·2차 개편 결과
- [SceneEntityCodeMap.md](SceneEntityCodeMap.md) — 엔티티 생성·삭제·ID·참조
- [ResourceLifetimeCodeMap.md](ResourceLifetimeCodeMap.md) — 리소스 수명·참조·수거
- [RenderCodeMap.md](RenderCodeMap.md) — RenderGraph·패스 순서·제출
- [EngineReflectionIntegration.md](EngineReflectionIntegration.md) — Reflection·Archive·코덱
- [GameApiCodeMap.md](GameApiCodeMap.md) — 게임/모듈 공개 API 경계
- [SceneResourceReferenceCodeMap.md](SceneResourceReferenceCodeMap.md) — 씬-리소스 참조
- [RuntimeHeaderDependencies.md](RuntimeHeaderDependencies.md) — 런타임 헤더 의존성 검증 절차
