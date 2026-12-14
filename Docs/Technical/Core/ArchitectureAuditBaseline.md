# BamEngine Architecture Audit Baseline (UR-03 / ARCH-01)

- 작성일: 2026-12-14
- 검사 도구: [audit_architecture.py](../../../Tools/Audit/ArchitectureAuditor/audit_architecture.py) (읽기 전용 정적 `#include "..."` 분석)
- 실행 명령:
  ```powershell
  python Tools/Audit/ArchitectureAuditor/audit_architecture.py
  python Tools/Audit/ArchitectureAuditor/audit_architecture.py --json
  ```

## 기준선 요약

| 항목 | 최초 기준선 | UR-04/05 1~4차 후 | **최종 (`UI*MaskGeometry`·`TextureMipLayout` 분리 후)** |
| --- | --- | --- | --- |
| Engine 파일 수 | 748 | 748 | **749** |
| Editor 파일 수 | 399 | 399 | 399 |
| Engine 모듈 수 | 24 | 24 | 24 |
| 고유 모듈 간 `#include` 간선 수 (헤더 전용) | 110 | 99 | **97** |
| 순환 SCC (크기 > 1, 헤더 전용) | 1개 (**21개 모듈**) | 1개 (6개 모듈) | **0개 (`None detected.`)** |
| `Engine` → `Editor` 역방향 include | **0** | **0** | **0** |

### UR-04/05 헤더 이동 및 정리 완료 내역
- `Systems.h` · `RuntimeSystemManifest.h` → `Engine/Source/Runtime/Public/` (`AI`, `Gameplay`, `Graph`, `Input`, `Navigation`, `Network` 분리)
- `ComponentEnable.h` → `Engine/Source/Core/Public/`
- `Resources.h` → `Engine/Source/Runtime/Public/` (`Audio` 분리, `Resource` 헤더 Fan-Out 8 → 2)
- `RenderComponents.h` → `Engine/Source/Runtime/Public/` (`Camera`, `Model`, `Spline`, `Sprite`, `Terrain`, `Tilemap`, `VFX` 분리, `Render` 헤더 Fan-Out 10 → 5)
- `Core/Public/Structs.h`에서 `RenderTypes.h`·`Vertex.h` 제거 및 `Render/Public/Renderer.h`에 `Vertex.h` 추가 (`Core` 분리, **`Core` 헤더 Fan-Out 0 — 완전한 리프 기반 모듈**)
- `TriggerEvent.h` → `Engine/Source/Core/Public/` (`World → Physics` 헤더 간선 제거, 고유 간선 99 → 98)
- `UIEllipseMaskGeometry.h` · `UIAlphaMaskGeometry.h` → `Engine/Source/Render/Public/` (`Render → UI` 제거)
- `TextureMipLayout` → `Engine/Source/Resource/Public/TextureMipLayout.h` 분리 (`ResourceStreamer.h`·`TextureMipCache.h` 공유, `Resource → Render` 제거)
- **결과: 전체 24개 Engine 모듈의 헤더 의존성 순환 SCC 0개 달성 (완전 비순환 DAG, 고유 간선 110 → 97)**
- 참고: `SkinnedMeshRendererComponent.h → Skeleton.h`, `AnimationIK.h → PhysicsSystem.h`는 이제 순환을 만들지 않는 단방향 간선이므로 추가 변경 없이 유지한다.

### UR-08/09/10 1~6차 개편 내역 (`feat/arch-renewal-ur08`, 2026-12-15)
- **UR-08 1~4차**: `EngineContext`·`RuntimeLifecycleHooks`·`RuntimeFeatureBindings.cpp` 분리, `RuntimeSettingsServiceCallbacks` + `RuntimeSettingsBindings.cpp` 이관, `ReflectionRegistry`의 `PopulateEngineReflection`/`RegisterComponentOperations` → `EngineReflectionBindings.cpp` 이관, `LocalizationManager`의 `LocalizationFileReader` 주입 및 `PakArchive.cpp` RAII 등록으로 `Core → Resource` 제거, `ResourceLoaders.cpp` → `Runtime/Private/` 이동 및 7개 시스템의 `RenderComponents.h` 제거로 `Runtime` Fan-In 0 달성.
- **UR-08 5차**: GPU 업로드·스트리밍·시작 매니페스트 구현 4개(`ResourceUpload.cpp`, `ResourcePreloader.cpp`, `ResourceStreamer.cpp`, `StartupResourceLoader.cpp`)를 `Engine/Source/Render/Streaming/Private/`로 이동해 **`Resource` 모듈의 `Render` 역의존 완전 제거(전체 순환 SCC 탈출, `Resource` 외부 의존 `Core` 단독)**. `NetworkSystem::RegisterBuiltinComponentReplicators()`(`HealthComponent` 복제)를 `Engine/Source/Runtime/Private/NetworkGameplayBindings.cpp`로 이관(`#if !defined(__EMSCRIPTEN__)`)해 `Network → Gameplay` 간선 제거.
- **UR-08 6차**: `ReflectionRegistry`에 `ComponentAssetPathBinding` 등록을 추가하고 6개 컴포넌트의 직렬화 경로 어댑터를 `Runtime/Private/EngineReflectionBindings.cpp`로 이관(`SceneArchive.cpp`에서 `GraphBindingComponent`·`AnimatorComponent`·`ActionTimelineComponent`·`TerrainComponent` 제거 → **`World → Terrain` 0건**). `EventBindingSystem::SetGraphEventBridge`, `PhysicsSystem::SetExternalTriggerDispatcher`, `SceneManager::RegisterScenePreparedCallback`을 도입하고 `GraphSystem::OnInitialize()`/`Free()`에서 자동 등록·해제하도록 전환해 **`Graph`·`Network`·`AI` 3개 모듈이 한 번에 전체 순환 SCC 탈출**.
- **UR-09 1~6차**: `PrefabFile::Save`/`Instantiate` 분리 및 Editor 4곳 이관, `ResourceManagerPersistence.cpp` 분리, `ModelInstance::*` 경계 신설 및 Editor 6곳 이관, `InspectorPanel` → `InspectorPrefabAndModel.cpp` + `InspectorMultiSelection.cpp` 분리(-644줄), `AnimatorGraphPanel` → `AnimatorGraphBlend2D.cpp` + `AnimatorGraphPreview.cpp`(-662줄) + `AnimatorGraphParametersAndLayers.cpp`(-492줄, 3466→2312줄), `Application` → `ApplicationSceneLifecycle.cpp` 분리(-153줄, 1324→1171줄), `ContentBrowserPanel` → `ContentBrowserTreeAndModals.cpp` + `ContentBrowserHeaderBar.cpp` 분리(-953줄, 4250→3297줄).
- **UR-10 1~6차**: `EngineCoreLeaf`, `EngineSplineCore`, `EngineTime`, `EngineAICore`, `EngineInputCore`, `EngineAudioCore`(`AudioMixer`), `EngineNetworkCore`(비-Emscripten, 8개 `.cpp`), `EngineAnimationCore`(`BlendTree1D`, `BlendTree2D`, `AnimationEvaluator`, `AnimationRetarget`, `ActionTimelineEvents`) OBJECT 타깃(`UNITY_BUILD OFF`, `DISABLE_PRECOMPILE_HEADERS ON`) 분리 — 기존 3개 포함 **총 11개 독립 OBJECT 타깃**(Emscripten 10개).
- **실측 변화 (6차 완료·최종)**: Engine 파일 761개, Editor 파일 407개, 헤더 전용 순환 SCC **0개 유지**(간선 97), 전체(`.cpp` 포함) 교차 모듈 간선 **176 → 152 (-24)**, **`Core` 전체 Fan-Out 12 → 0**, **`Runtime` 전체 Fan-In 5 → 0**, 전체 순환 SCC **23개 → 15개 모듈**(`Core`, `Resource`, `Input`, `Time`, `Runtime`, `Simulation`, `Graph`, `Network`, `AI` **9개 모듈 비순환**). 1~6차 전 회차 사용자 `x64-ninja-debug` 전체 빌드·모든 CTest·`SDKConsumerCheck` 통과 보고 완료(2026-12-15) 및 UR-08/09/10 아키텍처 개편 1단계 마무리.

### 순환 SCC
- **SCC 1 (22개 모듈)**: `AI`, `Animation`, `Audio`, `Camera`, `Core`, `Gameplay`, `Graph`, `Input`, `Model`, `Navigation`, `Network`, `Physics`, `Render`, `Resource`, `Spline`, `Sprite`, `Terrain`, `Tilemap`, `Time`, `UI`, `VFX`, `World`

### 상위 Fan-Out (다른 모듈을 많이 include하는 모듈)
| 모듈 | 의존 모듈 수 |
| --- | --- |
| `World` | 19 |
| `Graph` | 16 |
| `Physics` | 13 |
| `Render` | 13 |
| `Animation` | 11 |
| `Core` | 11 |
| `VFX` | 10 |
| `Resource` | 9 |
| `Runtime` | 8 |
| `Terrain` | 7 |
| `UI` | 7 |
| `Camera` | 6 |

### 상위 Fan-In (다른 모듈에서 많이 include되는 모듈)
| 모듈 | 피의존 모듈 수 |
| --- | --- |
| `Core` | 23 |
| `World` | 19 |
| `Render` | 16 |
| `Resource` | 15 |
| `Physics` | 13 |
| `Animation` | 9 |
| `Gameplay` | 9 |
| `Audio` | 7 |
| `Sprite` | 7 |
| `UI` | 7 |
| `Camera` | 6 |
| `Terrain` | 6 |

## 핵심 관찰
1. **`Engine` → `Editor` 역방향 의존은 0건**으로 계층 경계가 유지되고 있다.
2. **전체(`.cpp` 포함) vs 헤더 전용(`--headers-only`) 비교**:
   - 헤더 전용에서도 고유 교차 간선 **110개**, 순환 SCC 1개(**21개 모듈**)가 유지된다(`Time`만 빠짐).
   - `Core`의 상위 모듈 include 11개 중 **9개 모듈은 `Core/Reflection/Private/ReflectionRegistry.cpp`**, **3개 모듈(`Audio`/`Render`/`Time`)은 `Core/Config/Private/RuntimeSettingsManager.cpp`**, **1개(`Resource`)는 `Core/Localization/Private/LocalizationManager.cpp`**라는 3개 `.cpp` 파일에 집중되어 있다.
   - `Core` 공개 헤더의 외부 include는 단 2건뿐이다:
     - `Core/Public/Structs.h` → `RenderTypes.h`, `Vertex.h` (`Render`)
     - `Core/Reflection/Public/ReflectionRegistry.h` → `ComponentEnable.h` (`World`)
   - 따라서 실제 헤더 SCC를 깨는 핵심 병목은 `Core`가 아니라 **`World`(헤더 Fan-In 18 / Fan-Out 18)**와 `Core/Reflection/Public/ReflectionRegistry.h`의 `World` 역참조다.
3. **`World` 헤더 의존성 상세 분석 (`--detail-module World`) 및 시뮬레이션 결과**:
   - `World` 헤더 외부 include 18개 모듈 중 **15개 모듈이 단 하나의 우산 헤더 `World/System/Public/Systems.h`에서 발생**한다(유일한 사용처: `World/System/Public/RuntimeSystemManifest.h`).
   - `World/Entity/Public/ComponentEnable.h`(84줄)는 EnTT와 표준 헤더만 의존하며 `World` 타입에 전혀 의존하지 않는다.
   - **시뮬레이션(읽기 전용)**: `Systems.h`·`RuntimeSystemManifest.h`를 `Runtime/Public/`으로, `ComponentEnable.h`를 `Core/Public/`으로 옮기면 헤더 전용 순환 SCC가 **21개 모듈 → 15개 모듈**로 즉시 축소된다(`AI`, `Gameplay`, `Graph`, `Input`, `Navigation`, `Network` **6개 모듈 분리**).
4. 이 도구는 동일한 파일명을 가진 모호한 헤더와 조건부 전처리기(`#if`)를 구분하지 않으므로, 실제 링크/타깃 분리 판단 전에는 [RuntimeHeaderDependencies.md](RuntimeHeaderDependencies.md) 및 컴파일러 의존성 그래프와 교차 확인한다.

## 기존 핵심 코드 지도 색인
- [RuntimeCodeMap.md](RuntimeCodeMap.md) — 초기화·프레임·종료·2차 개편 결과
- [SceneEntityCodeMap.md](SceneEntityCodeMap.md) — 엔티티 생성·삭제·ID·참조
- [ResourceLifetimeCodeMap.md](ResourceLifetimeCodeMap.md) — 리소스 수명·참조·수거
- [RenderCodeMap.md](RenderCodeMap.md) — RenderGraph·패스 순서·제출
- [EngineReflectionIntegration.md](EngineReflectionIntegration.md) — Reflection·Archive·코덱
- [GameApiCodeMap.md](GameApiCodeMap.md) — 게임/모듈 공개 API 경계
- [SceneResourceReferenceCodeMap.md](SceneResourceReferenceCodeMap.md) — 씬-리소스 참조
- [RuntimeHeaderDependencies.md](RuntimeHeaderDependencies.md) — 런타임 헤더 의존성 검증 절차
