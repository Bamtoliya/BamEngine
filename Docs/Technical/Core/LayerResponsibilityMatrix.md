# BamEngine 계층 책임 분리 매트릭스 및 Phase 0 기준선

- 작성일: 2026-12-17 (기준 SHA: `8126f67a`)
- 상위 지침: [EngineEditorClientGuidelines.md](../../Guidelines/EngineEditorClientGuidelines.md), [ArchitectureAuditBaseline.md](ArchitectureAuditBaseline.md), [WeatherAndSurfaceAccumulationPlan.md](../../Plans/World/WeatherAndSurfaceAccumulationPlan.md)
- 관련 Notion: `BamEngine | 설계 문서 DB` — `34 · Architecture Dependency Audit`
- 감사 도구: [audit_layer_boundaries.py](../../../Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py) (읽기 전용 정적 경계 검사)
- 실행 명령:
  ```powershell
  python Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py
  python Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py --json
  ```

---

## 1. 4계층 책임 판별 매트릭스

| 계층 | 포함 기준 (Yes) | 제외 기준 (No) | 대표 모듈·위치 |
| :--- | :--- | :--- | :--- |
| **1. Engine Core (`Engine.dll`)** | 모든 프로젝트(2D/3D 게임, 아바타, RL)가 공통으로 쓰는 실행 인프라·프리미티브·확장점 (`ECS`, `RHI`, `PBR/IBL`, `Physics`, `Audio`, `Input`, `Graph Runtime`, `SaveGame`, `DataTable`, `WeatherMap`/`WeatherOcclusion` 공용 채널) | 특정 장르 규칙(HP/전투/3인칭), 특정 샘플 셰이더(`CoastalDiorama`), 에디터 UI/피킹/그리드 | `Engine/Source/` (비-장르 코어 모듈) |
| **2. Optional Runtime Plugins (`Plugins/`)** | 여러 게임이 선택적으로 활성화해 쓰는 기능 패키지 (예: 전투·장르 헬퍼, 3인칭 컨트롤러, RL 샘플 환경) | 엔진 코어에 강제 링크되는 의존성 | `Plugins/` |
| **3. Client · GameModule (`Projects/`)** | 개별 게임의 규칙·아트 연출·전용 셰이더·특수 파티클/표면 변형(날씨 W4~W5 등) | 엔진 코어 소스를 직접 수정해야만 붙는 하드코딩 | `Client/`, `Projects/GameModule/` |
| **4. Editor & AssetTools (`Editor/`, `Tools/`)** | 씬 편집, 선택/피킹, 기즈모, Undo/Redo, 프리뷰/썸네일, 임포트/베이킹/참조 검증(UI 없는 `AssetTools`로 분리) | 독립형 Client 실행 시 필수 의존성 | `Editor/`, `Tools/` |

---

## 2. Phase 0 실측 기준선 (2026-12-17)

`python Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py` 실행 결과 실측치:

| 규칙 | 측정 항목 | 실측 수 | 주요 대상 |
| --- | --- | ---: | --- |
| `LAY-01` | 엔진 내 샘플/데모 셰이더·플래그 파일 (`sample_shader_files`) | **9** | `MaterialInterface.h` (`HasSandColor`, `HasSandNormal`, `SandNormalBC5`), `coastalDiorama*` 7종, `gbufferPS.hlsl` (`BAM_GBUFFER_COAST_BLEND`, `CoastalRockMacro`) |
| `LAY-01` | 엔진 내 장르/벤치마크 특화 파일 (`genre_engine_files`) | **16** | `Gameplay` 전투/장르 헬퍼·컴포넌트 12개, `ThirdPersonController*` 2개, `CartPoleEnvironment.*` 2개 |
| `LAY-02` | 엔진 내 ImGui include (`engine_imgui_includes`) | **1** | `Engine/Source/Core/Public/Engine_Includes.h` |
| `LAY-02` | 엔진 리소스 내 에디터 전용 셰이더 (`engine_editor_shaders`) | **2** | `Engine/Resources/Shader/hlsl/editorGridVS.hlsl`, `editorGridPS.hlsl` |
| `LAY-02` | 엔진 내 프리뷰 문자열 분기 (`engine_preview_branches`) | **1** | `Engine/Source/Render/Pipeline/Private/DeferredSceneLighting.cpp` (`MatPreview`, `Thumbnail` 2회) |
| `LAY-03` | 엔진 내 뷰포트 피킹 결합 파일 (`engine_picking_files`) | **15** | `ShaderGraphCompiler.cpp`(22), `PickingManager.cpp`(18), `MeshRenderSystem.cpp`(4), `TerrainSystem.cpp`(4), `ParticleSystem.cpp`(4), `Runtime.cpp`(3) 등 |
| `LAY-03` | `Engine/Source/VFX/` 내 `PlayState` 참조 (`vfx_playstate_files`) | **0** | *(기존 `PlayState` 직접 토큰 매칭 0건)* |
| `LAY-04` | 엔진 내 `BAM_EDITOR` 전처리 분포 (`bam_editor_occurrences`) | **61** | `Core`(13), `Graph`(13), `World`(11), `Resource`(9), `Animation`(5), `Model`(4), `Runtime`(4), `Render`(1), `Terrain`(1) |
| `LAY-05` | Client → Editor 역참조 (`client_editor_leaks`) | **0** | 없음 |
| `LAY-06` | Editor 내 헤드리스 가능 에셋 도구 헤더 (`editor_trapped_asset_tools`) | **10** | `Editor/Source/AssetManager/Importer/` 8종, `SpriteSheetBaker.h`, `AssetReferenceValidator.h` |

### 현재 실측치 비교 (Phase 0 → 2026-12-17 → 2026-12-22 `46a9c5e2`)

| 규칙 | 측정 항목 | Phase 0 | `2026-12-17` (`39f7ea16`) | **`2026-12-22` (`46a9c5e2`)** | 비고 |
| --- | --- | ---: | ---: | ---: | --- |
| `LAY-01` | `sample_shader_files` | 9 | 0 | **0** | `coastalDiorama*` 7종 `Assets/Shader/hlsl/` 이관 유지 |
| `LAY-01` | `genre_engine_files` | 16 | 7 | **7** | 리플렉션 호환 컴포넌트 5종 + `CartPoleEnvironment` 2종 잔존 |
| `LAY-01` | `genre_engine_unisolated_cpp` | 6 | 0 | **0** | `EngineGameplayCombat` + `EngineRLBenchmarks` 100% 격리 |
| `LAY-02` | `engine_imgui_includes` / `editor_shaders` / `preview_branches` | 1 / 2 / 1 | 0 / 0 / 0 | **0 / 0 / 0** | `Engine_Includes.h`·`editorGrid`·프리뷰 문자열 완전 해소 유지 |
| `LAY-03` | `engine_picking_files` / `vfx_playstate_files` | 15 / 0 | — | **16 / 0** | `VFX` `PlayState` 0건 유지 |
| `LAY-04` | `bam_editor_occurrences` | 61 | 61 | **67** | `Engine/Source/Plugin/` 신규 7건 포함 (`Core` 12, `Resource` 9, `Runtime` 9 등) |
| `LAY-05` | `client_editor_leaks` | 0 | 0 | **0** | 역참조 없음 유지 |
| `LAY-06` | `editor_trapped_asset_tools` | 10 | 0 | **0** | `BamAssetTools` 17개 파일 분리 유지 |
| `LAY-07` | `engine_plugin_reverse_refs` / `unguarded_plugin_includes` | — | — | **0 / 0** | `ModularPluginMigrationPlan` P0~P4 + 멀티모듈 통합 이후 코어→플러그인 역참조 0건 |

---

## 3. 단계별 분리 로드맵 (Phase 0 ~ Phase 4)

| 단계 | 작업 내용 | 위험도 | 완료 기준 |
| :--- | :--- | :--- | :--- |
| **Phase 0 (완료)** | `LayerResponsibilityMatrix.md` 작성 및 `audit_layer_boundaries.py` 기준선 확보 | 매우 낮음 | `LAY-01`~`LAY-06` 실측 수치 기록 및 자동 검사 스크립트 동작 확인 |
| **Phase 1 (완료 — 빌드·전체 CTest·씬 확인)** | ① `gbufferPS.hlsl`에서 `BAM_GBUFFER_COAST_BLEND`를 `coastalDioramaBlendPS.hlsl`로 완전 분리 (`ClientPackage.cpp`에서 `coastalDiorama*` 6종 배포 제외)<br>② `Engine_Includes.h`의 `ImGui` include를 `Editor_Includes.h`로 이동 및 전역 `#define new DBG_NEW` 치환 제거<br>③ 미사용 레거시 `editorGridVS/PS.hlsl` 제거 | 낮음 | `LAY-02_engine_imgui_includes`: `1 → 0`, `LAY-02_engine_editor_shaders`: `2 → 0`, `LAY-01_sample_shader_files`: `9 → 8` (`gbufferPS.hlsl` 해소, `LAY-04` `61 → 60`). 나머지 `coastalDiorama*` 6종·`MaterialInterface.h` 3비트는 샘플 씬 호환을 위해 프로젝트 셰이더 파이프라인 도입 후 이관 |
| **Phase 1-B (완료 — `CompileShaders`·`Engine`·`Editor`·`MaterialFeatureFlagsCheck` 통과, `LAY-01_sample_shader_files == 0`)** | ① `Engine/Resources/Shader/hlsl/coastalDiorama*` 7종을 프로젝트 셰이더(`Assets/Shader/hlsl/`)로 이관하고 샘플 `.bamshader.json` 6종을 `Project://Shader/bin/...`으로 전환<br>② `MaterialInterface.h`·`shading_flags.hlsli`의 `HasSandColor`/`HasSandNormal`/`SandNormalBC5`를 범용 슬롯명(`HasTexture5`/`HasTexture6`/`Texture6BC5`, 비트 불변)으로 일반화<br>③ `ClientPackage.cpp` 목록 및 `MaterialFeatureFlagsCheck.cpp`(`gbufferParallaxPS.spv`) 갱신 | 낮음 | `LAY-01_sample_shader_files == 0` 정적 감사 및 `CompileShaders`·`Engine`·`Editor`·`MaterialFeatureFlagsCheck` 통과 (완료) |
| **Phase 2 (완료 — 빌드·전체 CTest·에디터 피킹 확인)** | ① `PickingManager`·`Runtime.cpp`·7개 렌더/패스 호출부를 `*IfActive` + `#if BAM_EDITOR` 스트립으로 격리(`!BAM_EDITOR`에서 인스턴스·프레임 비용 0, `TryBuildRay` 레이 수학 유지)<br>② `DeferredSceneLighting.cpp` 프리뷰 주석(`Thumbnail, MatPreview`) → `!acceptSceneMeshes` 추상화 용어로 정리 | 중간 | `LAY-02_engine_preview_branches`: `1 → 0` (`LAY-02` 전체 `0`), `BAMENGINE_WITH_EDITOR=OFF` 빌드에서 피킹 런타임 제거 및 `ClientStartupCheck`·`PickingMathCheck` 통과 |
| **Phase 3-A (완료 — 빌드·전체 CTest 통과)** | ① `CartPoleEnvironment`를 `EngineRLBenchmarks` OBJECT 타깃으로 분리하고 `BAMENGINE_SHIPPING` 빌드에서 스트립(`VectorizedRLEnvironment::CreateCartPole()` `#if !BAM_SHIPPING` 가드)<br>② `Platformer2DHelpers`·`StrategyRpgHelpers`를 `EngineGameplayTemplates` 독립 OBJECT 타깃(`UNITY_BUILD OFF`, `DISABLE_PRECOMPILE_HEADERS ON`)으로 격리해 기존 `Engine.dll`·`SDKConsumerCheck` 계약 100% 유지 | 낮음~중간 | `BamEngine`, `Client`, `RLSimulationCheck`, `GameplayCommonCheck`, `SDKConsumerCheck` 빌드·테스트 통과 및 Shipping 스트립 유지 |
| **Phase 3-B-1 (완료 — 빌드·전체 CTest 통과)** | `ActionCombatHelpers`에서 범용 피드백 인프라(`HitstopState`·`LocalHitstopComponent`·`CameraShakeState`·`CombatEffectService`)를 `GameplayFeedbackService.h/.cpp`로 분리해 엔진 코어 7개 파일의 `ActionCombatHelpers` 역의존을 제거하고, `ActionCombatHelpers.cpp`(`TargetLockOnSelector`)를 `EngineGameplayTemplates`로 격리 | 낮음~중간 | `Engine`, `Editor`, `Client`, `GameplayCommonCheck`, `ActionTimelinePlaybackCheck`, `SDKConsumerCheck` 빌드·테스트 통과 (완료) |
| **Phase 3-B-2 (완료 — 빌드·전체 CTest 통과)** | `ActionTimelineSystem`→`HitboxComponent`, `NavigationSystem`→`ThirdPersonControllerComponent`, `SaveGameManager`→`HealthComponent` 역의존 3곳을 정적 훅(`SetHitboxWindowHandler`, `SetExternalControllerCheck`, `SetCheckpointEntityHooks`)으로 분리하고 `GameplayCombatSystem.cpp`·`ThirdPersonControllerSystem.cpp`에서 자동 등록 | 낮음~중간 | `Engine`, `Editor`, `Client`, `ActionTimelinePlaybackCheck`, `NavigationCheck`, `SaveGameCheck`, `GameplayCommonCheck` 빌드·테스트 통과 (완료) |
| **Phase 3-B-3 (옵션 A 1단계 — 완료 — 빌드·전체 CTest 통과)** | `GameplayCombatSystem.cpp`·`ThirdPersonControllerSystem.cpp`를 독립 OBJECT 타깃 `EngineGameplayCombat`(`UNITY_BUILD OFF`, `DISABLE_PRECOMPILE_HEADERS ON`)으로 분리하고 `BAMENGINE_WITH_GAMEPLAY_PACK`(기본 `ON`) 옵션 및 `Systems.h`·`RuntimeSystemManifest.h` 가드(`BAM_WITH_GAMEPLAY_PACK`) 도입 | 낮음~중간 | `Engine`, `Editor`, `Client`, `GameplayCommonCheck`, `RuntimeSystemManifestCheck`, `SDKConsumerCheck` 빌드·테스트 통과 (완료) |
| **Phase 3-B-3 (옵션 A 2단계 — 완료 — 빌드·전체 CTest 통과)** | `NetworkGameplayBindings.cpp`·`DebugRenderer.cpp`·`GraphControllerNodes.h`·`GraphEventNodes.h`에 `#if BAM_WITH_GAMEPLAY_PACK` 가드를 적용하고, `GraphCombatNodes.h`·`GraphGameplayLibrary.cpp`의 `ActionCombatHelpers.h` 참조를 `GameplayFeedbackService.h`로 전환해 `BAMENGINE_WITH_GAMEPLAY_PACK=OFF` 경계 확보 | 낮음~중간 | `Engine`, `Editor`, `Client`, `GameplayCommonCheck`, `GraphExecutionCheck`, `NetworkRpcCheck`, `RuntimeSystemManifestCheck`, `SDKConsumerCheck` 빌드·테스트 통과 (완료) |
| **Phase 3-B-3 (옵션 A 4단계 — 완료 — `-DBAMENGINE_WITH_GAMEPLAY_PACK=OFF` 빌드·CTest 통과)** | `ActionCombatHelpers.cpp`를 `EngineGameplayCombat`으로 이동하고 `EngineGameplayTemplates`(`Platformer2DHelpers`·`StrategyRpgHelpers`)의 코어 링크는 유지한 뒤, `Checks.cmake` (`GameplayCommonCheck`), `RuntimeSystemManifestCheck.cpp`, `ActionTimelinePlaybackCheck.cpp`에 `BAM_WITH_GAMEPLAY_PACK` 조건부 가드 적용 | 낮음 | `-DBAMENGINE_WITH_GAMEPLAY_PACK=OFF` 구성에서 `CompileShaders`, `Engine`, `Editor`, `Client`, `RuntimeSystemManifestCheck`, `ActionTimelinePlaybackCheck`, `MaterialFeatureFlagsCheck`, `ClientStartupCheck` 빌드·CTest 통과 (완료) |
| **Phase 3-B-3 (옵션 A 5단계 — 완료 — `-DBAMENGINE_WITH_GAMEPLAY_PACK=OFF` 빌드·CTest 통과)** | `StrategyRpgHelpers.cpp`(`QuestTracker`·`InventoryContainer`)를 `EngineGameplayCombat`으로 이동하고 `GameplaySession.h`·`GraphGameplayLibrary.cpp`를 `#if BAM_WITH_GAMEPLAY_PACK`으로 가드 | 낮음 | `-DBAMENGINE_WITH_GAMEPLAY_PACK=OFF` 구성에서 `Engine`, `Editor`, `Client`, `RuntimeSystemManifestCheck`, `ActionTimelinePlaybackCheck`, `ClientStartupCheck` 빌드·CTest 통과 (완료) |
| **Phase 3-B-3 (옵션 A 6단계 — 완료 — `-DBAMENGINE_WITH_GAMEPLAY_PACK=OFF` 빌드·CTest 통과, 장르 `.cpp` 100% 스트립)** | `CameraSystem.cpp`·`PhysicsSystem.cpp`의 `Platformer2DHelpers.h` 직접 참조를 내부 헬퍼로 분리하고, `Platformer2DHelpers.cpp`를 `EngineGameplayCombat`(총 5개 파일)에 통합해 빈 `GameplayTemplates.cmake` 제거 | 낮음 | `-DBAMENGINE_WITH_GAMEPLAY_PACK=OFF` 구성에서 `Engine`, `Editor`, `Client`, `RuntimeSystemManifestCheck`, `ActionTimelinePlaybackCheck`, `ClientStartupCheck` 빌드·CTest 통과 (`LAY-01_genre_engine_unisolated_cpp == 0`, 완료) |
| **Phase 3-B-4 (1단계 — 완료 — 빌드·전체 CTest 통과)** | ① 비-리플렉션 장르 헤더·소스 10개(`ActionCombatHelpers`·`Platformer2DHelpers`·`StrategyRpgHelpers`·`GameplayCombatSystem`·`ThirdPersonControllerSystem` `.h/.cpp`)를 `Engine/Source/`에서 `Projects/Plugins/BamGameplay/`로 물리 이동하고 `GameplayCombat.cmake`·`Engine/CMakeLists.txt` 경로 전환 (`LAY-01_genre_engine_files`: `16 → 7`)<br>② `LAY-04` 정리: `GraphSystem.cpp`·`SystemManager.cpp`의 분산 `#if BAM_EDITOR` 블록을 제로 오버헤드 헬퍼(`AttachNodeStepHook`·`NotifyNodeHook`·`ScopedSystemUpdateTimer`)로 통합 (`LAY-04`: `68 → 61`) | 중간 | `Engine`, `Editor`, `Client`, `GameplayCommonCheck`, `ActionTimelinePlaybackCheck`, `RuntimeSystemManifestCheck`, `SDKConsumerCheck` 빌드·전체 CTest 통과 (완료) |
| **Phase 4-A (완료 — 빌드·전체 CTest 통과)** | `Editor/Source/AssetManager/`에서 `ImGui`·`EditorUI`·`Application` 의존성이 0인 에셋 파이프라인 소스 9개(`AssetIdentityMetadata*`, `AssetIdentityIndex`, `AssetOutputRedirect`, `AssetPathRelocation`, `AssetReferenceMove`, `AssetReferenceValidator`, `SpriteSlicingService`, `TextureMapRole`)를 UI 없는 정적 라이브러리 `BamAssetTools`(`UNITY_BUILD OFF`, `DISABLE_PRECOMPILE_HEADERS ON`)로 분리 | 중간 | `BamAssetTools`, `Editor` 및 관련 CTest(`AssetReferenceCheck`, `AssetIdentityMetadataCheck`, `AssetOutputRedirectCheck`, `TextureMapRoleCheck`, `SpriteSlicingCheck`) 빌드·테스트 통과 |
| **Phase 4-B (완료 — 빌드·전체 CTest 통과 — Importers 4종·AssetWorkerHost 편입, 총 14개 파일)** | `ImporterInterface.h`·`AssetWorkerHost.h`에서 `Editor_Includes.h` 의존 제거 후 `AnimationImporter`·`ShaderImporter`·`SpriteImporter`·`TextureImporter`·`AssetWorkerHost`를 `BamAssetTools`로 편입 | 중간~높음 | `BamAssetTools`, `Editor` 빌드 및 관련 CTest 통과 (`ImGui`/`Editor_Includes.h` 없이 독립 컴파일 유지) |
| **Phase 4-C (완료 — 빌드·전체 CTest 통과 — `ModelImporter`·`ModelImportTask` 편입, 총 16개 파일)** | `ModelImporter`의 `HotReloadManager`·`AssetCache` 직접 결합을 정적 콜백(`SetOnMeshFilePublished`, `SetOnEmbeddedTextureWritten`)으로 분리해 `AssetManager::Initialize()`에 위임하고, `ModelImporter.cpp`·`ModelImportTask.cpp`를 `BamAssetTools`로 편입(`LAY-06`: `10 → 2`, 전체 5종 Importer 헤드리스화 달성) | 중간 | `BamAssetTools`, `Editor` 빌드 및 관련 CTest 통과 (완료) |
| **Phase 4-D (완료 — 빌드·전체 CTest 통과 — `SpriteSheetBaker` 편입, 총 17개 파일, `LAY-06 == 0`)** | `SpriteSheetBaker`에서 `ThumbnailRenderer`·`Renderer` 의존성(`CaptureThumbnailFrameRGBA`)을 `ContentBrowserTreeAndModals.cpp`로 이관하고 `SpriteSheetBaker.cpp`를 `BamAssetTools`로 편입, `audit_layer_boundaries.py` `LAY-06`에서 UI 모달(`*Modal.h`) 제외 (`LAY-06`: `2 → 0`) | 낮음 | `BamAssetTools`, `Editor` 빌드 및 관련 CTest 통과 (완료) |

---

## 4. 신규 기능 추가 시 자체 점검 체크리스트

1. **범용성 확인:** 이 기능이 2D/3D 게임·아바타·RL 중 둘 이상의 프로젝트 유형에 공통 인프라로 필요한가? 특정 장르/샘플 전용이라면 `Plugins/` 또는 `Projects/`에 둔다.
2. **에디터 독립성:** 독립형 `Client` / `Shipping`(`BAMENGINE_WITH_EDITOR=OFF`) 실행에 필요한가? 에디터 전용이라면 `Editor/` 또는 `BAM_EDITOR` 가드 뒤에 둔다.
3. **공용 셰이더·ABI 오염 방지:** `gbufferPS.hlsl`, `EMaterialFeatureFlags`, `CommonData`에 특정 샘플/장르 전용 필드·분기를 추가하지 않는다.
4. **도구 재사용성:** 임포트·변환·검증 로직은 `ImGui`/패널 상태에 의존하지 않도록 UI와 분리한다.
