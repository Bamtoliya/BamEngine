# BamEngine 모듈·플러그인 분리 개편 계획 (`ModularPluginMigrationPlan`)

- 작성일: 2026-12-22
- 기준 커밋선: `main` (`a474c315` → `46a9c5e2`, Phase P0~P4 및 후속 고도화 반영 완료)
- 관련 Notion: [Notion 47번 (`BamEngine | 47 · Modular Plugin Migration`)](https://app.notion.com/p/43e90b2f7c8f81b0bfbcd2b08a47a0d8)
- 연계 기준 문서:
  - [LayerResponsibilityMatrix.md](../../Technical/Core/LayerResponsibilityMatrix.md) (`4계층 책임 판별 매트릭스` · `Projects/Plugins/BamGameplay` 선행 사례)
  - [EditorPluginArchitecturePlan.md](../Editor/EditorPluginArchitecturePlan.md) (에디터 DLL 패널 플러그인 `PluginHost` / `EditorPanelPluginApi.h`)
  - [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md)
  - [ImplementationLog.md](../../History/ImplementationLog.md)

---

## 1. 목적 및 배경

BamEngine은 2D/3D 게임, 강화학습(RL), 3D/2D 아바타(VTuber), 방송 출력(Spout2)까지 폭넓은 도메인을 하나의 저장소에서 지원한다.  
현재 `Engine/Source/`와 `Editor/Source/`에 도메인 특화 기능(`Avatar`, `Simulation`, `Terrain`, `Tilemap`, `Spline`, `Network`, `AI`, `Navigation`, `Timeline`, `Automation` 등)이 기본 탑재되어 있어 다음 문제가 누적된다.

1. **불필요한 바이너리·외부 의존성 전파**: 일반 게임 프로젝트 빌드에도 D3D11On12(Spout2), FMOD 녹음, UDP 트래킹 수신기(VMC/iFacialMocap), ONNX/RL 정책 추론, 전용 에디터 패널이 함께 링크된다.
2. **코어 결합도 증가**: `RuntimeSystemManifest`, `ImGuiManagerPanels`, `DebugRenderer`, `InspectorPanel` 등에 개별 도메인 타입이 직접 하드코딩되면 수정 범위와 빌드 시간이 함께 커진다.
3. **프로젝트별 경량 패키징 제약**: 독립 `Client` 패키징 시 프로젝트가 쓰지 않는 기능을 CMake 옵션이나 플러그인 매니페스트로 깨끗하게 스트립하기 어렵다.

선행 사례로 `Projects/Plugins/BamGameplay/` + `BAMENGINE_WITH_GAMEPLAY_PACK` 패턴이 이미 검증되었으며, 본 문서는 이를 **엔진 전반의 모듈·플러그인 분리 로드맵**으로 확장한다.

---

## 2. 현재 플러그인 인프라 현황과 한계

- **이미 구축된 것**:
  - **Editor Panel DLL 플러그인 (`Editor/Source/Plugin/`)**: `PluginDiscovery`, `PluginCatalog`, `PluginApproval`, `PluginHost`, `EditorPanelPluginApi.h`(`BamGetPluginV2`, `environment: "Editor"`), 샘플 `Plugins/UserPanel_Test/`.
  - **CMake 선택적 팩 분리 (`Projects/Plugins/BamGameplay/`)**: `BAMENGINE_WITH_GAMEPLAY_PACK` + 정적 콜백 훅(`SetHitboxWindowHandler`, `SetExternalControllerCheck`, `SetCheckpointEntityHooks`) 패턴.
  - **헤드리스 에셋 도구 분리**: `BamAssetTools` (`ImGui` 무의존).
- **아직 없는 것 (선행 필요)**:
  - **Engine Runtime Plugin SDK**: 외부 DLL에서 ① ECS `System` 등록, ② `REFLECT_BODY()` 컴포넌트/타입 동적 등록·씬 직렬화, ③ `AssetPicker` 확장자 등록, ④ 로컬라이징 CSV 자동 로드, ⑤ `DebugRenderer` 오버레이 훅, ⑥ `Client.exe` 패키징/런타임 로드를 일괄 처리하는 통합 진입점.

따라서 **1단계에서 CMake 모듈 분리 + 코어 역의존성 제거(등록 훅화)**를 먼저 끝내고, **2단계에서 Runtime Plugin SDK를 구축해 DLL 플러그인으로 승격**하는 2트랙 전략을 채택한다.

---

## 3. 모듈 분류 매트릭스 (Core 유지 vs 플러그인 분리)

### 3.1 1순위 — 최우선 분리 대상 (특수 도메인 · 높은 외부 의존성)

| 플러그인 ID | 현재 위치 (`Engine` / `Editor`) | CMake 옵션 (1단계) | 분리 근거 및 코어 잔류 경계 |
| :--- | :--- | :--- | :--- |
| **`BamAvatar`** | `Engine/Source/Avatar` + `Editor/Source/ImGui/AvatarEditorPanel` + `AvatarEditorViewModel` + `Editor.AvatarEditor.csv` | `BAMENGINE_WITH_AVATAR_MODULE` (기본 `ON`) | VMC/iFacialMocap UDP, 마이크 립싱크, VRM SpringBone, 2D 아바타, Spout2 송출, 전용 에디터 패널 일체 분리. **코어 유지**: `MorphTarget`, `SkinnedMeshRendererComponent` 모프 평가, 범용 `HumanoidBoneMap`/IK 기반 |
| **`BamSimulation`** | `Engine/Source/Simulation` (`RLPolicy`, `ArticulatedPolicyPlayer`, `RigParameterOptimizer`) | `BAMENGINE_WITH_SIMULATION_MODULE` (기본 `ON`) | 강화학습 정책 추론·ONNX 런타임 연동·리그 최적화는 일반 게임 런타임에 불필요 |
| **`BamAutomation`** | `Editor/Source/Automation` (`EditorBridgeService` 등) | `BAMENGINE_WITH_EDITOR_AUTOMATION` (기본 `ON`) | 외부 MCP/자동화 브리지 전용. 배포용 경량 에디터에서는 옵션화 가능 |
| **`BamDevDiagnostics`** | `PanelLifecycleProbe`, `RenderGraphViewerPanel`, `SizeMapPanel` | `BAMENGINE_WITH_DEV_DIAGNOSTICS` (기본 `ON` in Debug/Dev) | 엔진 개발자 진단용 에디터 패널 묶음 |

### 3.2 2순위 — 장르 선택형 모듈 (프로젝트 성격별 ON/OFF)

| 플러그인 ID | 현재 위치 (`Engine` / `Editor`) | CMake 옵션 (1단계) | 분리 근거 |
| :--- | :--- | :--- | :--- |
| **`BamTerrain`** | `Engine/Source/Terrain` + `Editor/Source/ImGui/TerrainEditor` | `BAMENGINE_WITH_TERRAIN_MODULE` | 야외·오픈월드 3D 전용 (실내·2D·아바타 프로젝트 제외 가능) |
| **`BamTilemap`** | `Engine/Source/Tilemap` + `Editor/Source/ImGui/TilemapEditor` | `BAMENGINE_WITH_TILEMAP_MODULE` | 2D 타일맵 게임 전용 |
| **`BamSpline`** | `Engine/Source/Spline` | `BAMENGINE_WITH_SPLINE_MODULE` | 도로·카메라 레일·경로 생성 전용 |
| **`BamNetwork`** | `Engine/Source/Network` + `NetworkProfilerPanel` | `BAMENGINE_WITH_NETWORK_MODULE` | 싱글플레이 프로젝트에서 소켓·복제 계층 제외 가능 (단, `BamAvatar`의 UDP 전송은 경량 소켓 유틸 의존성 정리 필요) |
| **`BamAI` / `BamNavigation`** | `Engine/Source/AI`, `Engine/Source/Navigation` | `BAMENGINE_WITH_AI_MODULE` / `BAMENGINE_WITH_NAVIGATION_MODULE` | NavMesh·BehaviorTree가 불필요한 단순 앱·퍼즐·아바타 프로젝트에서 제외 가능 |
| **`BamTimeline`** | `Engine/Source/Timeline` + `TimelinePanel` | `BAMENGINE_WITH_TIMELINE_MODULE` | 컷신·시퀀서 연출 프로젝트 전용 |

### 3.3 Engine / Editor Core에 유지할 모듈 (분리 제외)

- **Engine Core**: `Core`, `Runtime`, `World`, `Resource`, `Time`, `Input`, `Render`, `Camera`, `Model`, `Animation`(기본 스켈레톤·MorphTarget·범용 IK), `Physics`, `Audio`, `UI`, `Sprite`, `VFX`, `Gameplay`(범용 태그·피드백 코어), `Graph`(셰이더/애니메이터 그래프 코어)
- **Editor Core**: `Application`, `AssetManager`, `Build`, `Command`, `Document`, `HotReload`, `PIE`, `Plugin`, `Project`, `Selection`, `Settings`, `ViewportPanel`, `HierarchyPanel`, `InspectorPanel`, `ContentBrowserPanel`, `ConsolePanel`, `ToolBar`, `PrefabEditor`

---

## 4. 단계별 개편 로드맵 (`Phase P0 ~ P4`)

### Phase P0 — 코어 등록 훅(Extension Points) 표준화
코어(`RuntimeSystemManifest`, `ImGuiManagerPanels`, `DebugRenderer`, `InspectorPanel`, `AssetPathPicker`)가 개별 모듈 헤더를 직접 `#include`하지 않도록 정적/동적 레지스트리 훅을 마련한다.

- **핵심 훅 5종**:
  1. `RuntimeSystemRegistry`: 모듈이 자신의 ECS `System` 생성/우선순위를 등록
  2. `DebugOverlayRegistry`: 모듈이 `DebugRenderer` 패스에서 구/캡슐/라인 기즈모를 그리는 콜백 등록 (예: `BamAvatar` SpringBone 충돌체 기즈모)
  3. `EditorPanelRegistry`: 모듈이 `IImGui` 패널과 `EPanelMenuCategory`를 등록 (예: `AvatarEditorPanel`)
  4. `AssetPickerRegistry`: 모듈이 `META("AssetPicker", "Vrm" | "Avatar2D" | "RLPolicy" | ...)` 확장자 규칙을 등록
  5. `LocalizationCatalogRegistry`: 모듈별 `*.csv` / `*.json` 번역 카탈로그 자동 병합

- **완료 기준 (Exit Gate)**:
  - 코어 파일(`DebugRenderer.cpp`, `ImGuiManagerPanels.cpp`, `RuntimeSystemManifest.h`)에서 `Avatar*` 직접 참조 0건 달성
  - 기존 전체 빌드 및 CTest 회귀 0건

### Phase P1 — 1호 파일럿 `BamAvatar` 독립 CMake 모듈 분리
- `Engine/Source/Avatar` → `Plugins/BamAvatar/Runtime/` (또는 `Engine/Modules/BamAvatar/` 경유) + `Plugins/BamAvatar/Editor/` 구조로 격리
- `BAMENGINE_WITH_AVATAR_MODULE=ON/OFF` CMake 옵션 추가
- `BAMENGINE_WITH_AVATAR_MODULE=OFF` 구성에서 `BamEngine`, `BamEditor`, `Client`가 아바타 심볼·Spout2·VMC·`AvatarEditorPanel` 없이 깨끗하게 빌드·기동되는지 검증
- `Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py`에 모듈 역참조 검사 규칙 추가

- **완료 기준 (Exit Gate)**:
  - `BAMENGINE_WITH_AVATAR_MODULE=ON`에서 기존 Avatar CTest 전체 통과 + `AvatarEditorPanel` 및 Spring 충돌체 기즈모 정상 동작
  - `BAMENGINE_WITH_AVATAR_MODULE=OFF`에서 `BamEngine`, `BamEditor`, `Client`, `ClientStartupCheck`, `RuntimeSystemManifestCheck` 전체 통과

### Phase P2 — 2호 파일럿 `BamSimulation` + `BamAutomation` + `BamDevDiagnostics` 분리
- `Engine/Source/Simulation`을 `BAMENGINE_WITH_SIMULATION_MODULE`로 분리 (기존 `EngineRLBenchmarks` 및 `BamGameplay` 패턴 통일)
- `Editor/Source/Automation` 및 개발 진단 패널 3종(`PanelLifecycleProbe`, `RenderGraphViewerPanel`, `SizeMapPanel`)을 선택적 에디터 모듈로 분리
- **완료 기준**: 각 옵션 `OFF` 조합에서 Release 빌드·핵심 CTest 통과

### Phase P3 — Engine Runtime Plugin SDK 및 동적 DLL 로딩 구축
- `plugin.json` 매니페스트에 `"environment": "Runtime"` / `"Editor"` / `"Both"` 다중 모듈 스펙 도입
- `Engine/Source/Plugin/`(가칭)에 `IRuntimePlugin` 인터페이스, ABI/SDK 호환성 검증(`PluginSdkCompatibility`), `ReflectionRegistry` 동적 등록·언로드 안전 장치, `ClientPackage` 플러그인 DLL 자동 스테이징 구현
- `BamAvatar`와 `BamGameplay`를 정적/CMake 모듈에서 **공식 내장 DLL 플러그인(`Plugins/BamAvatar`, `Plugins/BamGameplay`)**으로 승격

- **완료 기준 (Exit Gate)**:
  - 프로젝트 설정(`project.bamproj`)의 `enabledPlugins` 목록만으로 에디터·독립 `Client` 모두에서 `BamAvatar` ON/OFF 전환 가능
  - 비활성화된 플러그인의 컴포넌트가 포함된 씬을 열 때 크래시 없이 Unknown Component 보존·경고 출력

### Phase P4 — 2순위 장르 모듈 순차 분리 (`Terrain`, `Tilemap`, `Spline`, `Network`, `AI/Navigation`, `Timeline`)
- P3에서 검증된 SDK 규격에 맞춰 2순위 모듈을 프로젝트 템플릿(`Empty`, `2D`, `3D`, `Avatar`, `RL`)별 기본 활성 플러그인 프리셋과 함께 순차 이관
- 예: `2D` 템플릿은 `BamTilemap` 활성 / `BamTerrain` 비활성, `Avatar` 템플릿은 `BamAvatar` 활성 / `BamTerrain`·`BamTilemap` 비활성

---

## 5. 호환성·안전 원칙

1. **기존 씬·프리팹 직렬화 호환성 유지**: 컴포넌트 리플렉션 이름(`Engine::AvatarControllerComponent`, `Engine::Avatar2DComponent` 등)과 필드명은 모듈 이동 시에도 변경하지 않는다.
2. **점진적 전환 (Big-Bang 금지)**: 한 번에 여러 모듈을 뜯어내지 않고, `P0(훅) → P1(BamAvatar) → P2(Simulation/Automation)` 순으로 매 단계 Release 빌드와 CTest를 통과시킨다.
3. **신규 기능 선제 적용**: 앞으로 구현할 `BamAvatar` 후속 기능(Spring 충돌체 기즈모, 포즈 프리셋/단축키, 2D 실시간 프리뷰)은 P0의 등록 훅 위에 바로 올려 재작업을 방지한다.

---

## 6. 진행 현황 (2026-12-22 — Phase P0 ~ P4 전체 완료)

- **Phase P0 완료 (`4fd7e1d4`)**: 5대 코어 등록 훅(`RuntimeSystemRegistry`, `DebugOverlayRegistry`, `EditorPanelRegistry`, `AssetPickerRegistry`, `LocalizationCatalogRegistry`) 표준화, 코어 내 `Avatar` 직접 참조 제거, Release 빌드 및 CTest 검증 완료.
- **Phase P1 완료 (`BamAvatar`, `BAMENGINE_WITH_AVATAR_MODULE`)**:
  - **파일 격리**: `HumanoidBoneMap.{h,cpp}`는 코어 공용(`Engine/Source/Animation/{Public,Private}/`, `namespace Engine::Avatar` 유지)에 존치하고, 런타임 18헤더/16 `.cpp`를 `Plugins/BamAvatar/Runtime/{Public,Private}/`로, 에디터 `AvatarEditorPanel`/`AvatarEditorViewModel` 및 `Editor.AvatarEditor.csv`를 `Plugins/BamAvatar/Editor/`로 이관(`Engine/Source/Avatar/` 제거).
  - **CMake·리플렉션·로캘 분리**: 루트 `BAMENGINE_WITH_AVATAR_MODULE`(기본 `ON`) 옵션과 `Engine/CMake/AvatarModule.cmake`(`EngineAvatarModule` OBJECT 타깃, `BamAvatar` 리플렉션 모듈 생성, Spout2/DirectX/FMOD 조건부 연동)을 신설. `ReflectionRegistry` 모듈 초기화 훅(`RegisterModuleInitializer`/`InvokeModuleInitializers`)과 `BamAvatarModuleRegistration.cpp`로 기존 컴포넌트 정규화 이름(`Engine::AvatarControllerComponent`, `Engine::Avatar2DComponent`)·직렬화 호환을 유지. `Plugins://` 가상 URI 스킴과 `ScopedLocalizationCatalogRegistrar`로 `Editor.AvatarEditor.csv`를 자동 등록하며, `LocalizationExport.cmake`·`Checks.cmake`·`Editor/CMakeLists.txt`를 연동.
  - **외부 참조 가드·감사·빌드 검증 완료**: `#if BAM_WITH_AVATAR_MODULE` 가드 6개 파일 적용, `MicrophoneAudioCapture.h` 전방 선언 정리, `audit_layer_boundaries.py` **`LAY-07`** **0건**, `audit_localization.py --strict` **1,449파일 / 6,339키 8종 통과**, `ON`/`OFF` 빌드·CTest 통과 완료.
- **Phase P2 완료 (`BamDevDiagnostics` · `BamAutomation` · `BamSimulation`)**:
  - `BamDevDiagnostics` (`BAMENGINE_WITH_DEV_DIAGNOSTICS`, Shipping 기본 `OFF`): `RenderGraphViewerPanel`·`SizeMapPanel`을 `EditorPanelRegistry`(`Diagnostics`, 우선순위 `10`/`20`) 자가 등록으로 전환하고 `EditorPanelLifecycleProbe`를 조건부 빌드화.
  - `BamAutomation` (`BAMENGINE_WITH_EDITOR_AUTOMATION`, Shipping 기본 `OFF`): `Editor/Source/Automation/`·`ws2_32`·`EditorBridgeCheck`를 옵션 게이트하고 `Application.h/.cpp`·`GeneralSettingsWidget.cpp`에 `BAM_WITH_EDITOR_AUTOMATION` 가드 적용.
  - `BamSimulation` (`BAMENGINE_WITH_SIMULATION_MODULE`, 기본 `ON`): `Engine/Source/Simulation/`·`EngineRLBenchmarks`·`onnxruntime`·5개 RL CTest를 옵션 게이트하고 `AvatarSystem`, `Client/Source/Main.cpp`(`--rl`), `AssetPathRelocation`, `InspectorPanelProperties`, `AssetPickerRegistry`에 `BAM_WITH_SIMULATION_MODULE` 가드 적용. `ON`/`OFF` 빌드·CTest 전체 통과 완료.
- **Phase P3 완료 — Engine Runtime Plugin SDK 및 내장 런타임 DLL 플러그인 승격**:
  - **Runtime Plugin SDK (`Engine/Source/Plugin/`)**: `RuntimePluginInterface.h`(`IRuntimePlugin`), `RuntimePluginManifest.{h,cpp}`(`plugin.json` 다중 모듈 스펙 `environment: "Runtime" | "Editor" | "Both"`, `apiVersion`/`sdkCompatibility`), `RuntimePluginManager.{h,cpp}`(동적 DLL 탐색·로드·언로드 및 수명주기 관리) 구현.
  - **프로젝트 설정·리플렉션·안전 보존·패키징**: `ProjectDescriptor`에 `enabledPlugins` 지원 추가, `ReflectionRegistry` 동적 타입 등록·언로드 안전 정리, `UnknownComponentsComponent.h`·`SceneArchive.cpp`로 비활성 플러그인 컴포넌트 크래시 없이 보존·경고 출력(`BamTool` `validate-scene` 진단 연동), `ClientPackage.cpp`의 런타임 플러그인 DLL 자동 스테이징 및 `PluginCatalog.cpp` 연동 구현.
  - **내장 런타임 DLL 플러그인 승격 (`Engine/CMake/BuiltinRuntimePlugins.cmake`)**: `BAMENGINE_BUILD_BUILTIN_RUNTIME_PLUGINS`(기본 `ON`) 옵션으로 `BamAvatarRuntimePlugin`(`Plugins/BamAvatar/plugin.json`, `com.bam.avatar`) 및 `BamGameplayRuntimePlugin`(`Projects/Plugins/BamGameplay/plugin.json`, `com.bam.gameplay`) DLL 빌드 및 `BuiltinPlugins/` 자동 스테이징 구성.
  - **검증 완료**: `RuntimePluginSdkCheck`, `BuiltinRuntimePluginsCheck`, `BamToolCheck` 포함 빌드 및 CTest 전체 통과 완료.
- **Phase P4 완료 (`a57219ff`, P4-1 ~ P4-7, 2순위 장르 선택형 모듈 7종 분리)**:
  - **P4-1 `BamTilemap` (`BAMENGINE_WITH_TILEMAP_MODULE`)**: `TilemapRenderSystem`·`TilePalettePanel` 자가 등록 전환 및 관련 에디터·테스트 가드 완료.
  - **P4-2 `BamTimeline` (`BAMENGINE_WITH_TIMELINE_MODULE`)**: `Engine/Source/Animation/Timeline/` 공용 계약은 Core 유지, `Engine/Source/Timeline/` + `AnimationTimelinePanel`/`AnimationTimelineViewModel` 분리·자가 등록 및 `EngineGameplayCombat` 전파 가드.
  - **P4-3 `BamAI` (`BAMENGINE_WITH_AI_MODULE`)**: `EngineAICore`·`Engine/Source/AI/`·`GraphAITask`/`GraphAINodes`·`AIGraphEditor`·`AIDecisionCheck`/`AIDecisionBenchmark` 조건부 분리 및 자가 등록.
  - **P4-4 `BamNetwork` (`BAMENGINE_WITH_NETWORK_MODULE`)**: `ERuntimeSystemSlot::Network` 신설 및 `NetworkSystem` 자가 등록, `NETWORK=OFF`·`AVATAR=ON` 지원을 위해 `EngineNetworkCore`에 최소 UDP 전송 유지.
  - **P4-5 `BamNavigation` (`BAMENGINE_WITH_NAVIGATION_MODULE`)**: `Engine/Source/Navigation/`·`GraphNavigationNodes` 분리, `NavigationSystem`(`Navigation` 슬롯 priority `-10`) 자가 등록 및 관련 15여 파일 가드.
  - **P4-6 `BamSpline` (`BAMENGINE_WITH_SPLINE_MODULE`)**: `SplineComponent`·`SplineCurve`·`SplineDistanceTable`은 Core 유지, `SplineFollowSystem`·`SplineFollowerComponent`·`SplineFrameTable`·`SplinePlacement`·`SplineMesh*` 분리·자가 등록.
  - **P4-7 `BamTerrain` (`BAMENGINE_WITH_TERRAIN_MODULE`)**: `TerrainComponent`/`LandscapeComponent`/`WaterBodyComponent`·워터 솔버는 Core 유지, `TerrainSystem`·`TerrainPhysicsCollision` 및 에디터 패널 4종 분리·자가 등록.
  - **검증 완료**: P4-1 ~ P4-7 전체 빌드 및 CTest 통과 완료.
- **후속 고도화 (2026-12-22 — Built-in/Third-Party 멀티모듈 통합 · 크래시 안전 복구 · 미빌드 C++ 모듈 컴파일 · 커스텀 레이아웃)**:
  - `PluginCatalog`·`PluginDiscovery`·`PluginHost`·`RuntimePluginManager`에 `environment: "Both"` 다중 모듈(Runtime+Editor) 동기화, `com.bam.*` 네임스페이스 스푸핑 방어, 사용자 공용 플러그인 경로(`%APPDATA%/BamEngine/Plugins`)를 도입하고 `PluginManagerPanel`을 패키지 단위 통합 뷰(Origin 필터·제공 패널/컴포넌트 목록·`.bamproject` `enabledPlugins` 토글·18종 EN/KO 통일)로 정리.
  - `ProjectSessionManager` 기반 프로젝트 단위 에디터 패널 및 인스펙터 컴포넌트 게이팅을 적용하고, 씬 로드 시 비활성 플러그인·`UnknownComponentsComponent` 무손실 보존 컴포넌트를 감지하는 복구 모달(`EditorSceneLoader::DrawMissingPluginsModal`)과 인스펙터 경고 배너·누락 컴포넌트 카드를 추가.
  - 프로젝트 열기 시 미빌드 C++ 게임 모듈 DLL을 별도 감지하는 **미빌드 프로젝트 모듈 컴파일 모달**(`HotReloadManager` + `ImGuiManager::DrawUnbuiltProjectModuleModal`)을 분리 신설하고, 컴파일·핫리로드 완료 후 씬 누락 모달이 자동 재검사(`NeedsRescan`)하도록 연동.
  - `<EditorPrefsDir>/Layouts/*.json` 기반 사용자 정의 에디터 레이아웃 저장/적용/삭제 기능 추가(`ImGuiManagerLayout.cpp`, `ToolBar`).
  - 정적 감사: `audit_localization.py --strict`(6,447키 8/8 통과) · `audit_layer_boundaries.py`(`LAY-02/05/06/07` 0건) · `audit_architecture.py`(헤더·전체 `.cpp` 순환 SCC 0건, `RuntimeSystemRegistry` → `World/System` 이동) 통과.
- **플러그인 동적 소유권 조회 · 매니페스트 `provides` 폴백 · 모듈 소유 로컬라이제이션 분리 (2026-12-22)**:
  - `ReflectionRegistry`·`RuntimeSystemRegistry`·`EditorPanelRegistry`에 소유자 기반 조회 API(`FindComponentOwner`, `GetSystemNamesByOwner`, `OwnerPluginId` / `GetPanelIdsByOwner` / `FindPanelOwner`)를 추가하고 내장 선택형 모듈·런타임 플러그인의 컴포넌트·시스템(8종)·에디터 패널(10종)에 표준 플러그인 ID(`com.bam.*`)를 태깅해 `ProjectSessionManager` 하드코딩 매핑을 동적 조회로 전환.
  - `RuntimePluginManifest`·`PluginDiscovery`·`PluginCatalog`에 선택적 `"provides": { "components", "systems", "panels" }` 파싱을 도입(`Plugins/BamAvatar/plugin.json`, `Projects/Plugins/BamGameplay/plugin.json` 적용)하고, `PluginManagerPanel::DrawProvidedFeatures()`에서 로드/미로드 플러그인 모두의 제공 컴포넌트·런타임 시스템(`PluginManager.ProvidedSystemsLabel`)·에디터 패널을 통합 표시.
  - 11개 선택형 모듈 에디터 번역 CSV(`BamTerrain` 4, `BamAI` 2, `BamDevDiagnostics` 2, `BamTilemap` 1, `BamTimeline` 1, `BamNetwork` 1)를 `Plugins/<Module>/Editor/Resources/Data/Localization/`으로 이관하고 각 소유 `.cpp`에 `ScopedLocalizationCatalogRegistrar`(`Plugins://...`) 등록 및 `ReflectionInspectorCheck.cpp` 검증을 반영.
  - 정적 감사(`audit_localization.py --strict` 6,531키, `audit_architecture.py` 순환 SCC 0, `audit_layer_boundaries.py` `LAY-07` 0) + 로컬 빌드·전체 CTest·에디터 실실행 확인 완료.

---

## 7. Phase P0~P4 수동·실환경 검증 체크리스트

에디터 UI, 런타임 동작, CMake OFF 조합, 플러그인 패키징의 수동 검증 추적표다(2026-12-22 기준 **3/16 확인 완료**).

### P0·P1 훅 & 아바타
- [x] **자가 등록 패널 메뉴 노출 및 열기/닫기 확인** — `Graph & Animation -> Avatar Editor` 등 `EditorPanelRegistry` 등록 패널 정상 표시
- [ ] **DebugOverlayRegistry 기즈모 렌더링 확인** — Avatar Editor에서 SpringBone 충돌체 기즈모 토글 시 씬 뷰포트 오버레이 출력
- [x] **AssetPicker 필터 및 `Plugins://` 다국어 전환 확인** — 인스펙터 `Vrm`/`Avatar2D`/`RLPolicy`/`RigOpt` 피커 필터와 한/영 전환 시 `Editor.AvatarEditor.csv` 반영
- [x] **BamAvatar ON: 기존 3D/2D 아바타 씬 왕복 및 기능 확인** — `AvatarControllerComponent`/`Avatar2DComponent` 로드·저장 호환, 표정 프리셋/중립 복귀, Avatar 2D 파츠 편집, VMC/Spout2
- [ ] **BamAvatar OFF: 클린 기동 및 정적 감사 확인** — `-DBAMENGINE_WITH_AVATAR_MODULE=OFF`로 Editor/Client 실행 시 아바타 패널·Spout2 없이 정상 기동

### P2 옵션 모듈
- [ ] **BamDevDiagnostics ON/OFF 전환 확인** — `Diagnostics` 메뉴의 `RenderGraphViewerPanel`·`SizeMapPanel` 표시 여부 및 OFF/Shipping 기동
- [ ] **BamAutomation ON/OFF 전환 확인** — `GeneralSettings`의 AI 에이전트 브리지 UI 섹션 및 `--enable-bridge` 옵션 동작/제외
- [ ] **BamSimulation ON/OFF 및 `Client --rl` 예외 처리 확인** — OFF 빌드에서 `Client --rl` 실행 시 안내 출력 후 종료 코드 `1` 반환, 인스펙터 `RLPolicy`/`RigOpt` 피커 제외

### P3 런타임 플러그인
- [ ] **`BuiltinPlugins/` 내장 런타임 DLL 스테이징 확인** — 빌드 출력의 `BuiltinPlugins/` 아래 `com.bam.avatar`, `com.bam.gameplay` DLL 및 `plugin.json` 존재 확인
- [ ] **`.bamproject` `enabledPlugins` 토글 동작 확인** — `enabledPlugins`에서 `com.bam.avatar`/`com.bam.gameplay` 추가·제거 후 Editor/Client 로드 상태 비교
- [ ] **Unknown Component 무손실 왕복 및 `BamTool` 진단 확인** — 플러그인 OFF 상태로 씬 열기·재저장 → 다시 ON 후 데이터 복원, `BamTool validate-scene` 경고 출력
- [ ] **`ClientPackage` 패키징 및 독립 `Client.exe` 실행 확인** — 패키징 결과물에 활성 런타임 플러그인 DLL·매니페스트가 자동 복사되고 독립 실행 정상 동작

### P4 장르 모듈 7종
- [ ] **BamTilemap & BamTimeline 에디터·런타임 동작 확인** — `TilePalettePanel`/타일맵 렌더, `AnimationTimelinePanel` 편집·재생 및 각각 OFF 빌드 기동
- [ ] **BamAI & BamNavigation 동작 및 OFF 조합 확인** — `AIGraphEditor`, NavMesh/`NavigationSystem` 동작 및 `AI=OFF` 또는 `Navigation=OFF` 기동
- [ ] **`NETWORK=OFF` + `AVATAR=ON` 교차 조합 확인** — `BamNetwork` 비활성 상태에서도 `EngineNetworkCore` 최소 UDP로 아바타 VMC/iFacialMocap 수신 정상
- [ ] **BamSpline & BamTerrain 동작 및 코어 잔류 확인** — `SplineFollowSystem` 추종, 지형 패널 4종·물리 충돌 확인 및 OFF 시 `SplineComponent`/`WaterBodyComponent` 유지
