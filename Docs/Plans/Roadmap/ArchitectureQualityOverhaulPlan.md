# 엔진·에디터 대규모 구조 개편 및 퀄리티 도약 계획 (ArchitectureQualityOverhaulPlan)

- **작성일**: 2026-12-19 (기준 커밋: `b97b4760` + Phase 0 완료)
- **상태**: **`Phase 0 ~ Phase 4` 전체 구현 및 Debug/Release 빌드·전체 CTest·에디터 기동 검증 완료 (2026-12-20)** — Stage 1~4 전체 구현 후 `x64-ninja-debug` / `x64-ninja-release` 빌드 및 전체 CTest 100% 통과(`Physics2DCheck` 32회 연속 통과 포함), Debug/Release 에디터 정상 기동 검증 완료, `audit_architecture.py` (SCC `0`, `Engine->Editor` `0`), `BuildShaders.py --check-only --spirv-val` (DXIL 160/160, SPIR-V 160/160, WGSL 147/147, FAIL 0), `audit_localization.py` (Missing/Untranslated/Duplicate 0건). 잔여: 실환경 GPU/에디터 장기 Soak·화질 채점 및 릴리즈 마감 체크리스트(7절) 점검.
- **상위 색인**: [Roadmap 개발 계획 색인](INDEX.md) · [통합 개발 우선순위](DevelopmentPriorities.md) · [Docs 색인](../../INDEX.md)
- **Notion 설계 원본**: [BamEngine | 44 · Architecture & Quality Overhaul — 엔진·에디터 대규모 구조 개편 및 우선순위·마감 기준](https://app.notion.com/p/43b90b2f7c8f81258b9cdd630d7a55be)
- **연계 기준 문서**:
  - [ArchitectureAuditBaseline.md](../../Technical/Core/ArchitectureAuditBaseline.md) (모듈 의존성·SCC·독립 `OBJECT` 타깃 기준선)
  - [LayerResponsibilityMatrix.md](../../Technical/Core/LayerResponsibilityMatrix.md) (4계층 경계 및 `audit_layer_boundaries.py` 기준선)
  - [MultiPlatformAndRHIExpansionPlan.md](../../Build/MultiPlatformAndRHIExpansionPlan.md) (Vulkan 1.3 · WebGPU `W7` · Slang PoC)
  - [RenderGraphPlan.md](../Rendering/RenderGraphPlan.md) · [UnifiedWaterLiquidPipelinePlan.md](../Rendering/UnifiedWaterLiquidPipelinePlan.md) (`43번` 물·액체 파이프라인 재설계)
  - [QtEditorMigrationPlan.md](../Editor/QtEditorMigrationPlan.md) (Qt 보류 및 ImGui 유지 결정 근거)
  - [EditorUXTestGuidelines.md](../../Testing/EditorUXTestGuidelines.md) · [RenderingQualityScorecard.md](../../Testing/RenderingQualityScorecard.md)

---

## 1. 배경 및 정적 진단 기준선 (`fd183e18`)

BamEngine은 이미 DX12/Vulkan/SDLGPU/WebGPU RHI, RenderGraph, DXR 인라인 RayQuery, Probe GI, Volumetric Cloud/Fog/Fluid, GPU-Driven Foliage, Out-of-Process `BamAssetWorker`, `BamAssetTools` 헤드리스 분리, `bamengine` MCP 자동화 브리지까지 넓은 기능군을 보유하고 있다. 또한 헤더 순환 SCC 0, `Core` Fan-Out 0, `Engine → Editor` 역참조 0, `DirectX12RHI`의 `ID3D12PipelineLibrary`·`GpuHeapPageAllocator`·Null 디스크립터 템플릿 등 검증된 최적화 자산도 확보돼 있다.

그러나 **상용급 엔진·에디터 퀄리티 천장(Quality Ceiling)**을 돌파하는 데 가로막고 있는 것은 개별 기능의 부족이 아니라 아래 **6대 구조적 병목**이다. 본 문서는 대규모 구조 변경을 전제로, 이 6개 축을 안전하고 측정 가능하게 개편하는 설계·우선순위·엄격한 마감 기준(Exit Gates)을 정의한다.

### 1.1 정적 실측 기준선 (2026-12-19, `fd183e18`)

| 영역 | 실측 지표 | 확인 위치 / 근거 | 구조적 한계 |
| :--- | :--- | :--- | :--- |
| **모듈 의존성** | Engine 814파일 / Editor 437파일 / 헤더 SCC **0** / 전체(`.cpp`) SCC **1개(15개 모듈)** / 고유 간선 **148** | `audit_architecture.py` | `Animation`, `Audio`, `Camera`, `Gameplay`, `Model`, `Navigation`, `Physics`, `Render`, `Spline`, `Sprite`, `Terrain`, `Tilemap`, `UI`, `VFX`, `World` 15개 모듈이 `.cpp` 순환 결합 |
| **계층 경계** | `LAY-01_genre_engine_files=7`, `LAY-03_engine_picking_files=15`, `LAY-04_bam_editor_occurrences=61` | `audit_layer_boundaries.py` | 리플렉션 장르 컴포넌트 5종 + `CartPole` 2종 잔존, 엔진 내 `BAM_EDITOR` 분기 61곳 |
| **전역 상태 / ECS** | 싱글턴 **38개 클래스**(Engine 23, Editor 15, 선언+구현 76건), `Entity` 개별 `new` 힙 할당 + `virtual ~Entity()` + `shared_ptr<Entity*>` | `Runtime.cpp`, `Entity.h` | 다중 월드(편집/PIE/프리뷰/병렬 RL) 완전 격리 및 병렬 ECS 실행 차단 |
| **스레딩 / 프레임 루프** | 공용 `JobSystem` **0**, 분산 `std::thread`/`std::async` **6개 모듈**(`IBLManager`, `ResourcePreloader`, `ResourceStreamer`, `AsyncResourceLoader`, `TerrainSystem`, `SceneManagerPersistence`), `SystemManager` 직렬 `for` 루프, Game/Render 스레드 미분리 | `SystemManager.cpp`, `Runtime.cpp` | CPU 멀티코어 유휴, 스레드 과구독, 프레임 파이프라이닝 불가 |
| **RHI & RenderGraph** | `RHICommandList` 없음(단일 즉시 컨텍스트 API), `DirectX12RHI` 단일 `m_CommandQueue`/`m_CommandList`, Legacy Barrier, `SRVTableKey` 해시맵 복사 + Compute 한정 부분 Bindless, `RGGpuTransientPool` 단순 텍스처 풀(3포맷 분기) | `RHI.h`, `DirectX12RHI.h`, `RenderGraph.h`, `RGGpuTransientPool.cpp` | 멀티스레드 커맨드 기록·Async Compute·물리 GPU 힙 에일리어싱 불가, VRAM 피크 과다 |
| **물리 엔진** | 외부 물리 라이브러리 **0**(`vcpkg.json`), 100% 자체 물리 (`PhysicsSystem.cpp` 3,182줄 + `Collision.cpp` 2,354줄) | `vcpkg.json`, `PhysicsSystem.h/.cpp` | CCD·조인트·래그돌·적층 안정성·SIMD 멀티코어 솔버의 유지보수·품질 한계 |
| **셰이더 & 에셋** | `dxc`+`tint`+`glslang`+`spirv-tools`+`spirv-cross`+`slangc`(PoC) 혼재, 비동기 씬 로드는 파일 파싱만 백그라운드(생성은 메인 1프레임 동기), 런타임 JSON 의존 잔존 | `ShaderCompiler.h`, `vcpkg.json`, `SceneManagerPersistence.cpp` | 셰이더 백엔드별 유지보수 중복, 대형 씬 로딩·최초 PSO 스터터 |
| **에디터 UX & 구조** | `SceneEditSnapshot::Capture` 스냅샷 Undo, 2,000~3,500줄 UI·로직 결합 패널 10+개(`EditorBridgeService` 3,499, `ContentBrowserPanel` 2,991, `AnimationTimelinePanel` 2,783, `MaterialEditor` 2,783, `ReflectionPropertyDrawer` 2,768), `stb_truetype` (`OversampleH=1`) 폰트 | `SceneEditHistory.h`, `ImGuiManager.cpp`, `MetricsPanel.h` | 대형 씬 Undo 스파이크/메모리 급증, 패널 단위 테스트 불가, HiDPI·한글 IME·타임라인 프로파일러 부족 |

---

## 2. 확정된 트레이드오프 결정 및 외부 기술 라이선스 검증 (2026-12-19)

사용자 확정 사항에 따라 아래 4개 아키텍처 원칙을 본 계획의 불변 계약으로 고정한다.

| 결정 항목 | 확정 내용 | 전략적 근거 및 제약 |
| :--- | :--- | :--- |
| **1. RHI 1급 백엔드 집중** | **DirectX 12 + Vulkan 1.3**을 1급(First-Class) 현대 RHI로 집중 개편한다. **WebGPU / SDLGPU / Metal**은 저사양·웹 전용 경량/호환 계층으로 분리한다. | `RHICommandList`, 3-Queue(Direct/AsyncCompute/Copy), Enhanced Barriers/Sync2, 전면 Bindless, Heap Aliasing을 5개 백엔드에 동시 강제하지 않고 DX12·Vulkan 1.3 품질을 상용급으로 끌어올린다. 진행 중인 `WebGPURHI(W7)`는 기존 `RHI` 호환 계층 또는 어댑터로 격리해 회귀를 막는다. |
| **2. 물리 엔진 외부 표준 교체** | **3D: Jolt Physics**, **2D: Box2D v3**로 물리 코어를 교체한다. 기존 `PhysicsSystem` 공개 쿼리·이벤트·컴포넌트 계약은 어댑터로 보존한다. | 자체 물리 5,500줄의 품질 천장(적층·CCD·조인트·래그돌·멀티코어)을 즉시 돌파한다. 두 라이브러리 모두 MIT 라이선스로 상용·비공개 배포에 완전 사용 가능하다. |
| **3. 에디터 UI 전략** | **Dear ImGui 고도화**를 1차 방향으로 채택한다(FreeType + Dynamic DPI + 한글 IME + ViewModel 분리 + Property-Diff 통합 Undo). | Qt 하이브리드 실험(`qt-experiment`)에서 확인된 DX12 리사이즈 깜빡임을 피하면서 단일 스왑체인 즉각성을 유지한다. **ViewModel·Transaction 계층을 ImGui와 100% 분리**해 두어, 향후 전체 구조 변경을 통해 Retained UI로 전환하더라도 도메인 로직·Undo·테스트를 그대로 재사용한다. |
| **4. 외부 표준 기술 적극 도입** | **Slang**(단일 셰이더 툴체인), **enkiTS**(Job System), **FreeType**(폰트 래스터라이저), 선택적 **Tracy**(프로파일링 마커 연동) 등 검증된 오픈소스 표준을 적극 채택한다. | Slang은 이미 2026-12-19 `Tools/Slang/bin/slangc.exe`(2025.23.2) PoC(`S0~S3`) 및 `BuildWGSLShaders.py` 135/135 통과로 도입 리스크가 검증되었다. |

### 2.1 도입 외부 라이브러리 라이선스 및 상용 배포 의무 검증 (2026-12-19 확인)

| 라이브러리 | 용도 | 라이선스 | 상용/비공개 배포 | 필수 준수 의무 |
| :--- | :--- | :--- | :---: | :--- |
| **Jolt Physics** | 3D 강체·충돌·조인트·KCC·BVH | **MIT** | 가능 (로열티 무료) | 저작권 고지 및 MIT 전문 포함 |
| **Box2D (v3)** | 2D 강체·충돌·SIMD 멀티스레드 | **MIT** | 가능 (로열티 무료) | 저작권 고지 및 MIT 전문 포함 |
| **Slang** (`shader-slang`) | 단일 셰이더 컴파일러(DXIL/SPIR-V/WGSL/MSL) + 리플렉션 | **Apache-2.0 WITH LLVM-exception** | 가능 (로열티 무료) | Apache-2.0 전문·저작권 고지 포함, 소스 직접 수정 시 변경 사실 명시 |
| **enkiTS** | Work-Stealing 멀티코어 Job System | **zlib** | 가능 (로열티 무료) | 원작자 오인 금지, 수정 소스 배포 시 변경 명시 |
| **FreeType** | ImGui 고화질 서브픽셀/힌팅 폰트 래스터라이저 | **FreeType License (FTL)** 선택 (GPLv2 비선택) | 가능 (로열티 무료) | 문서/About/패키지에 크레딧 문구 포함 (`Portions of this software are copyright © [Year] The FreeType Project (www.freetype.org). All rights reserved.`) |

> **배포 마감 필수 조항**: 위 라이브러리를 도입하는 첫 PR/단계에서 저장소 루트 및 `ClientPackage` 배포 산출물에 `THIRD_PARTY_NOTICES.txt`를 생성·자동 포함하고, 에디터 `정보(About)` 모달에도 고지를 연결한다.

---

## 3. 6대 구조 개편 트랙 상세 설계 (`Q1 ~ Q6`)

### Track Q1 — 코어 척추·동시성·ECS·월드 격리
- **Q1-A 공용 Job System 통합 (`Engine/Source/Core/Threading/`)**:
  - `enkiTS` 기반 `JobSystem`(워커 스레드 수 = `max(1, hardware_concurrency - 1)`, I/O 전용 저우선순위 스레드 분리) 도입.
  - 기존 6곳의 개별 `std::thread` / `std::async`(`IBLManager`, `ResourcePreloader`, `ResourceStreamer`, `AsyncResourceLoader`, `TerrainSystem`, `SceneManagerPersistence`)를 모두 `JobSystem` 태스크로 이관.
- **Q1-B `Entity` 경량 값 타입화 & `World` 인스턴스 격리**:
  - `Entity.h`의 `new Entity` + `virtual ~Entity()` + `std::shared_ptr<Entity*>` 제거 → 16바이트 값 타입 `EntityHandle { entt::entity Handle; World* Owner; }` + EnTT 내장 version 검증 + 영속 `EntityId(uint64)` 체계로 전환.
  - `World` 객체가 자체 `entt::registry`, `PhysicsWorld`, `NavigationWorld`, `RenderScene`, `TimeState`를 소유하도록 분리해 **편집 씬 / PIE 씬 / 머티리얼·VFX·썸네일 프리뷰 씬 / 병렬 RL 월드**를 전역 오염 없이 동시 구동.
- **Q1-C 싱글턴 해체 & 15모듈 `.cpp` SCC 해소 & System DAG 스케줄러**:
  - 38개 싱글턴 중 월드·렌더·씬 종속 서비스를 `EngineContext`와 `World`로 단계적 이관(엔진 전역 싱글턴 목표 ≤ 5개: `Logger`, `ConsoleRegistry`, `ReflectionRegistry`, `Localization`, `JobSystem` 수준).
  - 15모듈 `.cpp` 순환 SCC를 콜백/인터페이스 역전(UR-08 6차 검증 패턴)으로 해체하여 **전체 모듈 비순환 DAG** 달성.
  - `ISystem`에 `ComponentAccessDesc`(Read/Write 컴포넌트 집합) 선언을 추가해 `SystemScheduler`가 비충돌 시스템을 `JobSystem`에서 병렬 실행.

### Track Q2 — 물리 코어 교체 (Jolt Physics 3D + Box2D v3 2D)
- **Q2-A Jolt Physics 3D 통합 (`Engine/Source/Physics/Jolt/`)**:
  - `vcpkg.json`에 `joltphysics` 추가(에디터/클라이언트 Windows·Linux·Emscripten 빌드 호환 검증 포함).
  - `JoltPhysicsWorld`를 `World`별 인스턴스로 생성하고, Jolt의 `JobSystem` 인터페이스를 `Q1-A` 공용 `JobSystem`에 직접 브릿지(이중 스레드 풀 방지).
  - 기존 `ColliderComponent`(Box/Sphere/Capsule/Mesh/Convex/Terrain Heightfield), `RigidBodyComponent`, `PhysicsMaterial`, `CharacterControllerComponent`(Jolt `CharacterVirtual` 매핑)을 Jolt 바디/셰이프와 양방향 동기화.
  - 기존 `PhysicsSystem` 공개 API(`Raycast`/`RaycastAll`, `Sweep`/`SweepAll`, `OverlapAll`, `TriggerEvent`, `CollisionEvent`, Layer Matrix) 계약을 어댑터로 100% 유지해 `NavigationSystem`, `Gameplay`, `ActionTimeline`, `WaterBuoyancy` 회귀를 차단.
  - **신규 상용 기능 개방**: Constraint/Joint(Fixed/Hinge/Slider/Distance/Cone/6DOF), Ragdoll, Continuous Collision Detection(LinearCast CCD), Island Sleeping, Deterministic Simulation 옵션.
- **Q2-B Box2D v3 2D 통합 (`Engine/Source/Physics/Box2D/`)**:
  - `Collider2DComponent`, `RigidBody2DComponent`, 2D Tilemap(원웨이 플랫폼 포함), `Overlap2D` / `TriggerEvent2D`를 Box2D v3 월드로 이관하고 기존 자체 2D/3D 솔버 코드(`PhysicsSystem.cpp`·`Collision.cpp` ~5,500줄)를 단계적으로 폐기.

### Track Q3 — Explicit RHI 2.0, RenderGraph 2.0 & Render Thread 파이프라이닝
- **Q3-A Explicit CommandList RHI (`DX12` + `Vulkan 1.3` 1급 구현)**:
  - 현행 단일 즉시 컨텍스트 `RHI`를 **`RHIDevice`(리소스·메모리·파이프라인·스왑체인)** + **`RHICommandList`(스레드 독립 커맨드 기록)** + **`RHIQueue`(Direct / AsyncCompute / Copy)** 3분할로 재설계.
  - 배리어 모델: **DX12 Enhanced Barriers (`ID3D12GraphicsCommandList7`)** & **Vulkan 1.3 `VK_KHR_synchronization2`**를 공통 `RHIBarrierDesc`(Layout / SyncStage / Access)로 통합.
  - 기존 `WebGPURHI`/`SDLGPURHI`는 `RHILegacyImmediateAdapter` 또는 경량 폴백 인터페이스로 격리해 1급 백엔드 진화의 발목을 잡지 않도록 경계 분리.
- **Q3-B 전면 Bindless & RenderGraph 2.0 (물리 GPU 힙 에일리어싱 + Async Compute)**:
  - **전면 Bindless**: Shader Model 6.6 `ResourceDescriptorHeap` / `SamplerDescriptorHeap` (DX12) 및 Descriptor Indexing(Vulkan 1.3)을 Graphics + Compute 전 패스에 적용. `DirectX12RHI`의 `SRVTableKey` 해시맵·프레임당 SRV 테이블 복사 경로 완전 제거, 머티리얼 데이터는 GPU `StructuredBuffer<MaterialGpuData>`로 통합.
  - **RenderGraph 2.0**: `RGGpuTransientPool`을 **`RGTransientHeapAllocator`**로 교체. 패스 수명 구간(`[FirstPass, LastPass]`) 기반 인터벌 패킹으로 `ID3D12Heap` + `CreatePlacedResource` / `VkDeviceMemory` + `vkBindImageMemory` **물리 VRAM 에일리어싱** 구현(전환 시 Aliasing Barrier 자동 삽입).
  - Compute 패스(Hi-Z, Light Culling, Volumetric Fog, Fluid, Particle, RTAO/SSR)를 그래프 DAG 분석으로 **Async Compute Queue에 자동 스케줄링**하고 Fence 동기화 자동 삽입.
- **Q3-C Game Thread ↔ Render Thread 1프레임 파이프라이닝**:
  - 프레임 경계에서 ECS → **`RenderSceneSnapshot`**(불변 POD 드로우/라이트/카메라/인스턴스 버퍼) 추출 후 Render Thread로 인계.
  - Render Thread는 `JobSystem` 워커로 패스별 `RHICommandList`를 병렬 기록·제출하는 동안 Game Thread는 프레임 `N+1` 시뮬레이션을 선행 실행.
  - Vulkan 1.3 정식 승격 항목(`VkPipelineCache` 디스크 영속화, Validation OFF Release 성능 동등성 확보)을 본 트랙 완료 게이트에 포함.

### Track Q4 — Slang 단일 셰이더 툴체인 & Binary DDC / Cook 파이프라인
- **Q4-A Slang 단일 셰이더 툴체인 정식 승격**:
  - 이미 검증된 `Tools/Slang/bin/slangc.exe`(+ C++ `slang` 라이브러리 API 연동)를 엔진 공식 셰이더 컴파일러로 단일화하고 `dxc.exe`·`tint`·`glslang`·`spirv-cross` 다중 경로를 단계적으로 퇴역.
  - **단일 소스 → 다중 타깃**: DXIL(DX12), SPIR-V(Vulkan 1.3), WGSL(WebGPU), MSL(향후 Metal)을 Slang 모듈(`.slang`)에서 단일 빌드.
  - **Slang Reflection 기반 자동 바인딩 검증**: C++ CBV/SRV/PushConstant 구조체 레이아웃과 셰이더 바인딩을 빌드 타임 정적 검증(`ShaderLayoutCheck`).
  - **Shader Graph 모듈화**: `ShaderGraphCompiler.cpp`(2,863줄)의 문자열 HLSL 조립을 Slang 인터페이스(`IMaterialSurface`, `ITerrainLayer`, `IParticleSurface`) 코드 생성으로 단순화.
  - **PSO Pre-warming**: 쿠킹 시 수집한 PSO 조합을 `ID3D12PipelineLibrary` / `VkPipelineCache` 아티팩트로 번들링하고, 런타임 미캐시 PSO는 백그라운드 컴파일 + 폴백 셰이더로 첫 프레임 스터터 0 달성.
- **Q4-B Binary DDC(Derived Data Cache) & Cooked `.bampak` & 비동기 씬 스트리밍**:
  - **Authoring vs Runtime 이중 계층**: Git/편집 원본은 텍스트 JSON(`.bamscene.json`, `.bammat.json`) 유지, 런타임/에디터 고속 로드는 콘텐츠 해시(`SourceHash + ImporterVersion + TargetPlatform`) 키 기반 **로컬 DDC 바이너리 캐시**(`BeveArchive` + `LZ4` + Mip Streaming 청크) 우선 로드.
  - **비동기 씬 스트리밍**: `SceneManager::StepAsyncLoadScene`의 메인 스레드 1프레임 동기 생성 병목을 **프레임 예산(기본 2ms/frame) 타임슬라이싱 인스턴스화**로 전환.

### Track Q5 — 에디터 퀄리티 대수술 (ImGui 고도화 + Retained-Ready 분리)
- **Q5-A ImGui 시각·입력·DPI 상용급 폴리싱**:
  - **FreeType 래스터라이저 도입**(`imgui_freetype` + `vcpkg` `freetype`): 서브픽셀 힌팅, 4단계 타이포그래피 계층(Display/Header/Body/Mono), 선명한 한글/아이콘 렌더링.
  - **Per-Monitor Dynamic DPI & 중앙 `DesignTokens`**: 픽셀 상수 하드코딩 제거(`em` 배수 + 4px 그리드), 표면 4계층 배경·시맨틱 상태 색상(Accent/Override/Warning/Danger) 단일 토큰화.
  - **SDL3 한글 IME 조합 UX 완성**: 활성 입력창 커서 사각형과 `SDL_SetTextInputArea` 동기화, 조합 중 텍스트 밑줄(`SDL_EVENT_TEXT_EDITING`) 직접 표시.
  - **마이크로 인터랙션**: 호버/선택/토스트 100~150ms 이징, 유효 드래그앤드롭 대상 하이라이트 + 무효 사유 배지.
- **Q5-B Property-Diff 통합 Undo/Redo 트랜잭션 엔진**:
  - `SceneEditSnapshot::Capture` 전체 스냅샷 의존을 폐지하고, 리플렉션 기반 **경로 단위 속성 패치(`SetPropertyCommand`)** + **서브트리 구조 델타 명령**으로 교체.
  - `EditorTransactionManager` 하나로 씬·프리팹·머티리얼·타임라인·애니메이터·지형·AI 그래프 Undo/Redo를 단일 규약으로 통합.
  - 연속 위젯(`IsItemActivated` ~ `IsItemDeactivatedAfterEdit`) 자동 트랜잭션 병합.
  - **프리팹 오버라이드 Diff UI**: Property-Diff 엔진을 그대로 활용해 변경된 필드 볼드/파란 바 표시 + 개별 속성 Revert / Apply to Prefab 지원.
- **Q5-C Model → ViewModel → View 3계층 분리 (Retained UI 전환 대비 자산 확보)**:
  - 거대 패널 상위 5개(`ContentBrowserPanel`, `ReflectionPropertyDrawer`, `MaterialEditor`, `AnimationTimelinePanel`, `EditorBridgeService`)부터 **순수 C++ ViewModel(ImGui 헤더 0건)**로 로직·상태·검증·트랜잭션 발행을 분리.
  - `ReflectionPropertyDrawer`(2,768줄)의 타입 분기를 `PropertyWidgetRegistry`로 플러그인화.
  - 분리된 ViewModel을 대상으로 **헤드리스 UX 회귀 CTest** 구축(다중 선택 혼합값, 필터링, Undo/Redo, 프리팹 오버라이드, 에셋 이동 차단).
- **Q5-D 프로덕션급 뷰포트 & 진단 도구**:
  - **뷰포트**: 1/2/4분할 레이아웃, 카메라 선택 시 우하단 PiP 프리뷰, 통합 시각화 모드(Lit/Unlit/Wireframe/G-Buffer/Overdraw/ShaderComplexity/MipDensity/LOD/LightComplexity/Collision/NavMesh), 표면 노멀·버텍스 스냅(`V`), `Alt+드래그` 복제, 카메라 북마크(`Ctrl+1~9`).
  - **내장 타임라인 프로파일러**: `JobSystem` CPU 워커 스코프 × RHI `Direct`/`AsyncCompute`/`Copy` GPU 타임스탬프를 동일 시간축(ms) 간트/플레임그래프로 시각화 + 스파이크 프레임 자동 캡처.
  - **RenderGraph Live Inspector & Size Map**: 패스별 입출력 텍스처 실시간 미리보기 + Transient Heap 에일리어싱 맵 + 씬/프리팹/폴더 의존 에셋 디스크/VRAM 트리맵(Size Map).
  - **GraphCommon UX 통일**: 4종 노드 그래프(Material/Logic/Animator/AI)에 미니맵·Reroute·정렬/분배·자동 주석 리사이즈·와이어 펄스 디버깅 공통 적용.

### Track Q6 — 차세대 AAA 비주얼 & 대세계 확장
- **Q6-A Meshlet + GPU 2-Pass Hi-Z Occlusion + Visibility Buffer**:
  - 이미 포함된 `meshoptimizer`로 임포트 시 64v/124t Meshlet 클러스터 생성.
  - 식생 전용이던 GPU 2-Pass Hi-Z 오클루전 컬링을 정적 메시 전체로 일반화하고 `ExecuteIndirect` / Mesh Shader + 선택적 Visibility Buffer 경로 구축.
- **Q6-B Virtual Shadow Maps (VSM)**:
  - 클립맵 페이지 테이블 + 화면 피드백 기반 동적 물리 타일 할당으로 다중 동적 광원 및 장거리 그림자 팝핑/해상도 천장 해소.
- **Q6-C ReSTIR GI / ReSTIR DI**:
  - 기존 DXR 인라인 RayQuery + Probe GI(DDGI) 인프라 위에 시공간 저수지 리샘플링을 결합해 실내·동적 광원 다중 바운스 품질 도약.
- **Q6-D Large World Coordinates (LWC) & World Partition**:
  - 월드 Transform `double` 정밀도 저장 + 렌더링 시 카메라 상대 `float` 행렬 변환, 셀/그리드 기반 동적 월드 스트리밍 및 HLOD.

---

## 4. 현재 코드베이스(`fd183e18`) 상황을 고려한 통합 우선순위 재정렬

기존 활성 트랙(`WebGPU W7-3~W7-4`, `UnifiedWaterLiquidPipelinePlan(43번)`, Vulkan 1.3 정식 승격, UR-11 Release 계측)과 신규 대수술 트랙(`Q1~Q6`) 간의 **의존성 충돌과 중복 작업(Rework)을 최소화**하도록 전체 실행 순서를 `Phase 0 ~ Phase 4`로 재정렬한다.

### 4.1 재정렬 핵심 원칙 (왜 이 순서인가)

1. **기준선 없는 대수술 금지 (`Phase 0` 최우선)**: 직전 세션에서 코드만 작성된 `W7-1/W7-2` 빌드 검증을 먼저 닫고(또는 WebGPU 경계 동결), Release 빌드 기준 CPU/GPU ms·VRAM 피크·Vulkan Validation OFF FPS·대형 씬 Undo 시간을 숫자로 박아 둔다.
2. **Slang 단일화(`Q4-A`)를 RHI 2.0(`Q3`)과 Water 43번(`U1~U4`)보다 먼저 끝낸다**: Slang PoC(`S0~S3`)와 `BuildWGSLShaders.py`(135/135)가 이미 동작 중이다. 지금 Slang을 공식 단일 툴체인으로 승격해 두면, 이후 RHI 2.0(DX12+Vulkan)과 물/액체 재설계(43번)에서 셰이더를 2~3번 중복 작성할 일이 사라진다.
3. **코어 척추(`Q1`) + 물리 교체(`Q2`)를 RHI 대수술(`Q3`)보다 선행한다**: RHI 2.0과 Render Thread 파이프라이닝은 공용 `JobSystem`, 값 타입 `EntityHandle`, `World` 격리, 비순환 모듈 DAG를 전제로 한다. 또한 Jolt/Box2D 교체는 다른 게임플레이·내비게이션·수면 부력 완성도를 즉시 상용급으로 끌어올린다.
4. **에디터 퀄리티(`Q5`)는 RHI 2.0(`Q3`)과 독립적으로 앞당겨 체감 품질을 즉시 확보한다**: `FreeType + DPI + 한글 IME`(`Q5-A`)와 `Property-Diff Undo`(`Q5-B`)는 RHI 2.0을 기다릴 필요가 없으며, 매일 쓰는 에디터 체감 퀄리티와 제작 속도를 바로 끌어올린다.
5. **물·액체 재설계(`43번`, `U1~U4`)의 합류 시점**: `U0~U1`(TAA 이전 스테이지 분리·다채널 거품)은 `Phase 1`의 Slang 승격 직후 진행 가능하며, GPU Compute 집약 단계(`U2~U4`: FFT/SWE/3D FLIP)는 `Phase 3`의 RenderGraph 2.0(Async Compute + Heap Aliasing) 위에 올리는 것이 VRAM·성능·중복 방지 면에서 최적이다.

### 4.2 통합 실행 로드맵 (`Phase 0 ~ Phase 4`)

| 단계 | 우선 | 포함 작업 (기존 트랙 + 신규 `Q` 트랙) | 선행 조건 | 성격 |
| :--- | :---: | :--- | :--- | :--- |
| **Phase 0** | **P0** | ① `W7-1/W7-2` 미검증 빌드 확인 및 WebGPU 경계 확정(`W7-3/W7-4` 마무리 또는 경량 어댑터 동결)<br>② **Release 정량 기준선 확보**(`RenderingFeatureLab` `R0` · `NatureValley` CPU/GPU ms, VRAM 피크, Vulkan `BAM_VK_VALIDATION=0` FPS, 10K 엔티티 Undo ms, 씬 로딩 ms)<br>③ `THIRD_PARTY_NOTICES.txt` 골격 및 에디터 `About` 고지 연결 | 없음 | 기준선 고정 & 직전 작업 마감 |
| **Phase 1** | **P1** | ① **`Q4-A` Slang 단일 셰이더 툴체인 승격** (DX12 DXIL + Vulkan SPIR-V + WebGPU WGSL 단일 빌드, 자동 리플렉션 검증, `ShaderGraph` Slang 모듈화)<br>② **`Q1-A` `enkiTS` 공용 `JobSystem` 통합** (분산 `std::thread` 6곳 전량 제거)<br>③ **`Q1-B/C` `Entity` 값 타입화 · `World` 격리 · 핵심 싱글턴 해체 · 15모듈 `.cpp` SCC 해체 · System DAG 스케줄러**<br>④ **`Q2-A/B` Jolt Physics(3D) + Box2D v3(2D) 물리 코어 교체** (기존 API/컴포넌트 어댑터 유지 + 자체 물리 5,500줄 퇴역) | Phase 0 | 엔진 척추 재건 & 즉시 ROI 최대화 |
| **Phase 2** | **P1** | ① **`Q5-A` ImGui 상용급 폴리싱** (FreeType + Per-Monitor DPI + `DesignTokens` + SDL3 한글 IME)<br>② **`Q5-B` Property-Diff 통합 Undo/Redo + 프리팹 오버라이드 Diff UI**<br>③ **`Q5-C` 거대 5대 패널 ViewModel 분리 + `PropertyWidgetRegistry` + 헤드리스 UX CTest**<br>④ **`Q5-D` 뷰포트 다중 분할/PiP/시각화 모드/스냅 + 내장 CPU×GPU 타임라인 프로파일러 + Size Map + `GraphCommon` 통일** | Phase 1 (`Q1-B` EntityHandle 안정화 권장, `Q5-A`는 Phase 0 직후 착수 가능) | 에디터 체감 퀄리티 도약 & Retained-Ready 기반 |
| **Phase 3** | **P1/P2** | ① **`Q3-A` Explicit `RHIDevice`/`RHICommandList`/`RHIQueue` 2.0** (DX12 + Vulkan 1.3 1급, Enhanced Barriers / Sync2, Vulkan 정식 승격 및 `VkPipelineCache` 영속화)<br>② **`Q3-B` 전면 Bindless(SM 6.6 / Descriptor Indexing) + RenderGraph 2.0(물리 힙 에일리어싱 + Async Compute 자동 스케줄링)**<br>③ **`Q3-C` Game Thread ↔ Render Thread 1프레임 파이프라이닝 (`RenderSceneSnapshot`)**<br>④ **`Q4-B` Binary DDC + Cooked `.bampak` + PSO Pre-warming + 타임슬라이싱 비동기 씬 스트리밍**<br>⑤ *(합류)* **`43번` `UnifiedWaterLiquidPipelinePlan` (`U0~U4`)** RenderGraph 2.0/Slang 기반 실구현 | Phase 1 (`Q1`, `Q4-A`), Phase 2 (`Q5-D` 프로파일러 확보 시 검증 극대화) | 렌더링·로딩 퀀텀 점프 |
| **Phase 4** | **P3** | ① **`Q6-A` Meshlet + GPU 2-Pass Hi-Z Occlusion + Visibility Buffer**<br>② **`Q6-B` Virtual Shadow Maps (VSM)**<br>③ **`Q6-C` ReSTIR GI / ReSTIR DI**<br>④ **`Q6-D` Large World Coordinates (`double` + Camera-Relative) + World Partition** | Phase 3 (`Q3-A/B/C`) | AAA 비주얼 & 대세계 확장 |

---

## 5. 정확한 마감 기준 (Hard Exit Gates / Definition of Done)

> **마감 원칙**: "코드 작성 완료"는 완료가 아니다. 모든 Phase와 하위 트랙은 아래 **정적 게이트 + 자동 CTest + Release 실환경·성능 계측 + 제로 회귀 + 문서/라이선스 마감** 5종을 모두 충족해야 완료(`Done`)로 판정한다. 미충족 항목은 `ImplementationLog.md`의 미검증 항목에 명시하며 다음 Phase의 의존 단계로 넘어갈 수 없다.

### 5.1 전 Phase 공통 필수 게이트 (Global Exit Gates)

- [ ] **빌드 전 구성 통과**: `x64-ninja-debug` + `x64-release` + `BAMENGINE_WITH_EDITOR=OFF` + `BAMENGINE_SHIPPING=ON` 빌드 오류 0건(경고 신규 증가 0건).
- [ ] **회귀 테스트 전수 통과**: 기존 CTest 전체 + 해당 단계 신규 CTest 100% 통과, `SDKConsumerCheck` 통과.
- [ ] **계층·아키텍처 감사 통과**:
  - `python Tools/Audit/ArchitectureAuditor/audit_architecture.py`: 헤더 SCC **0**, `Engine → Editor` **0** 유지.
  - `python Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py`: `LAY-01_sample_shader_files == 0`, `LAY-02 == 0/0/0`, `LAY-05 == 0`, `LAY-06 == 0` 유지.
- [ ] **로캘 & UI 규칙 준수**: 신규 UI 문구는 CSV 원본만 수정(`GenerateLocalization` 통과), 모든 단축키는 `ShortcutManager` 등록, `EditorUXTestGuidelines.md` 19절 위젯 규격 준수.
- [ ] **문서 & 라이선스 마감**: `ImplementationLog.md`에 실제 검증 명령·결과·미검증 항목 기록, 신규 외부 라이브러리 추가 시 `THIRD_PARTY_NOTICES.txt` 및 에디터 `About` 모달 갱신.

### 5.2 Phase별 정량 마감 기준 (Phase-Specific Hard Gates)

#### Phase 0 마감 기준 (기준선 & 경계 확정) — **완료 (2026-12-19)**
- [x] `python Tools/BuildWGSLShaders.py` 실행 및 `W7-2` PC/Wasm 빌드 결과 기록, `WebGPURHI` 경계(경량/호환 계층 동결, `W7-3/W7-4` Phase 3 이후 보류) 명시.
- [x] Release 기준선 리포트 1부 확정 ([OverhaulBaseline-2026-12-19.md](../../Testing/OverhaulBaseline-2026-12-19.md)):
  - DX12 및 Vulkan 1.3(`BAM_VK_VALIDATION=0`) p50/p95 Frame ms, CPU Submit ms, GPU Total ms, VRAM 피크(MB) 및 RenderGraph Transient 통계 (`bamengine` MCP 자동 수집).
  - 10,000 엔티티 합성 씬에서 단일 속성 수정 Undo/Redo 지연(ms) 및 메모리 증가량(MB) (`EditorHistoryCheck --bench-10k`).
  - `RenderingFeatureLab` / `NatureValley` 냉시작(Cold) / 재로딩(Warm) 시간 및 최대 프레임 스파이크(ms).
- [x] `THIRD_PARTY_NOTICES.txt` 생성, 에디터 `About` 모달 및 `ClientPackage` 출력 루트 자동 포함 확인.

#### Phase 1 마감 기준 (코어 척추 + Slang + Jolt/Box2D) — **구현·빌드·CTest 완료 (2026-12-20, `fbddd4c2`)**
- [x] **`Q4-A` Slang 단일화** *(2026-12-19 완료, 2026-12-20 160종 확장 재검증)*:
  - 엔진 전체 셰이더(DX12 DXIL 160/160 + Vulkan SPIR-V 160/160 `spirv-val=OK` + 비-RT WebGPU WGSL 147/147) **100% Slang 단일 빌드** 통과(실패 0건).
  - `ShaderLayoutCheck` CTest 신설 및 C++/셰이더 바인딩·오프셋 불일치 0건 (Debug/Release 통과).
  - `glslang`/`SPIRV-Tools`/`tint` 레거시 경로 제거 및 DXC는 명시적 롤백 옵션(`BAMENGINE_LEGACY_DXC=OFF` / `BAM_SHADER_USE_LEGACY_DXC=1`)으로 격리, `ShaderGraphCompiler.cpp` 4분할 완료.
- [x] **`Q1` 코어 척추** *(2026-12-20 Debug/Release 빌드·전체 CTest·정적 감사 통과)*:
  - [x] `Engine/Source/` 내 분산 `std::thread` / `std::async` 직접 생성 **0건**(`enkiTS` 공용 `JobSystem` 100% 통합, `CompletionAction` 태스크 수명 안정화 완료).
  - [x] `Entity` 힙 할당(`new Entity`, `virtual ~Entity()`, `shared_ptr<Entity*>`) **0건**(`sizeof(EntityHandle) == 12B`, `std::is_trivially_copyable_v == true`, `EntityHandleCheck` Debug/Release 통과).
  - [x] `audit_architecture.py` 전체(`.cpp` 포함) 순환 SCC **15개 모듈 → 0개** (간선 `148 → 140`, `Engine → Editor` `0`).
  - [x] Engine 싱글턴 수 **23개 → 4개** (`DECLARE_SINGLETON` 4개 + `JobSystem` + `EngineServiceSlot`).
  - [x] 다중 `World` 동시 생성·업데이트·파괴(`MultiWorldIsolationCheck`) 및 DAG 병렬 스케줄러(`SystemSchedulerCheck`) Debug/Release 통과.
- [x] **`Q2` Jolt Physics 5.7.0(3D) + Box2D v3(2D)** *(2026-12-20 Debug/Release 빌드·전체 CTest 통과)*:
  - [x] 기존 물리/내비게이션/게임플레이/캐릭터(`KinematicCharacterCheck`, `Physics2DCheck` 32회 연속 통과) 및 신규 `PhysicsJoltCheck` / `PhysicsBox2DCheck` Debug/Release 전수 통과.
  - [x] **정량 스트레스 테스트**: 1,000개 3D 강체 적층 안정 정지, 100m/s CCD 얇은 벽 관통 0건, Heightfield + KCC 경사로/계단 이동(MSVC 14.52 코드젠 이슈 → `custom-ports/joltphysics` 5.7.0 전환 해소), 2D 원웨이 플랫폼·타일맵 회귀 0건.
  - [x] 자체 물리 구형 솔버 코드(`PhysicsSystem.cpp` `2,785 → ~840줄`) 제거 완료.

#### Phase 2 마감 기준 (에디터 퀄리티 대수술 & Retained-Ready) — **구현·헤드리스 CTest 완료 / 실환경 UX QA 잔여**
- [ ] **`Q5-A` ImGui 폴리싱** *(코드·빌드·기동 완료, 실환경 수동 QA 잔여)*:
  - [x] FreeType 래스터라이저(`IMGUI_ENABLE_FREETYPE`), Per-Monitor DPI 동적 스케일, `EditorDesignTokens`, SDL3 한글 IME 구현 및 Debug/Release 에디터 기동 확인.
  - [ ] 실환경 모니터 DPI 100%/150%/200% 동적 전환 및 한글 IME 조합·확정·취소 수동 QA.
- [x] **`Q5-B` Property-Diff 통합 Undo/Redo** *(2026-12-20 Debug/Release `EditorHistoryPerfCheck` 통과)*:
  - [x] 10,000 엔티티 합성 씬에서 속성 변경·Undo/Redo 100회 실행 시 **p95 `< 1.0ms`**(서브트리 갱신 최적화), 스냅샷 대비 메모리 **99.967% 절감** (`EditorHistoryPerfCheck` 통과).
  - [x] 단일 `EditorTransactionManager` 규약 및 프리팹 오버라이드 탐지·Revert/Apply(`PrefabOverrideDiff`) CTest 통과.
- [x] **`Q5-C` ViewModel 분리** *(2026-12-20 Debug/Release `EditorViewModelCheck` 통과)*:
  - [x] 핵심 5대 패널 순수 C++ ViewModel 분리(ImGui include 0건) 및 대형 `.cpp` ≤ 1,200줄 분할 완료.
  - [x] ViewModel 헤드리스 CTest 5종(`EditorViewModelCheck`) Debug/Release 통과.
- [ ] **`Q5-D` 뷰포트 & 진단 도구** *(코드·헤드리스 CTest 통과, 실환경 UX QA 잔여)*:
  - [x] 1/2/4분할 뷰포트 + 카메라 PiP + 시각화 모드 10종 + 표면/버텍스 스냅 + 내장 CPU×GPU 타임라인 프로파일러 + Size Map + `GraphCommon` 구현 및 `SizeMapLayoutCheck`/`TimelineProfilerModelCheck`/`GraphEditorCommonCheck` Debug/Release 통과.
  - [ ] 실환경 에디터 UI 수동 사용성 검증(`EditorUXTestGuidelines.md` Tier 3).

#### Phase 3 마감 기준 (Explicit RHI 2.0 + RG 2.0 + Render Thread + Binary DDC) — **구현·CTest 완료 / 실환경 GPU·성능 계측 잔여**
- [ ] **`Q3-A/B` Explicit RHI 2.0 & RenderGraph 2.0**:
  - [x] `RHICommandList` + 3-Queue + DX12 Enhanced Barriers & Vulkan 1.3 Sync2, 전면 Bindless(`SRVTableKey` 제거), `RGTransientHeapAllocator` 물리 힙 에일리어싱(≥30% 절감 CTest), `VkPipelineCache` 영속화 구현 및 `RHIExplicit2Check`·`RHIConformanceCheck`(DX12/Vulkan)·`RenderGraphCheck` Debug/Release 통과.
  - [ ] 실환경 GPU 캡처(PIX/RenderDoc) Async Compute 중첩 확인, `NatureValley` 1440p/4K VRAM 실측 및 Vulkan 1.3 vs DX12 Release FPS ≥ 90% 실측.
- [ ] **`Q3-C` Game/Render 스레드 파이프라이닝**:
  - [x] `DoubleBufferedRenderSnapshot` + 영구 `RenderThread` + `r.RenderThread` CVar 구현 및 `RenderPipelineThreadCheck` Debug/Release 통과.
  - [ ] `NatureValley` Release 실환경 CPU 프레임 시간 ≥ 40% 단축 실측 및 10분+ 스트레스 검증.
- [ ] **`Q4-B` Binary DDC & 스트리밍**:
  - [x] `.bam/ddc/` LZ4+CRC32+BEVE `BinaryDDC`(UTF-8 BOM 대응 포함), `PSOPrewarmManager`, `SetFrameUploadBudgetMs(4ms)` 타임슬라이싱 스트리밍 구현 및 `BinaryDDCCheck`·`ResourcePreloaderCheck`·`StreamingPolicyCheck` Debug/Release 통과.
  - [ ] `NatureValley` Warm DDC ≥ 70% 단축 및 Shipping `.bampak` 최초 플레이 PSO 스터터 실측.
- [ ] **(`43번` 합류) `UnifiedWaterLiquidPipelinePlan` (`U0~U4`)**:
  - [x] `U0~U4` (`OceanFFTSolver`, `ShallowWater2DSolver`, `UnifiedWaterPipeline`, 입자 통합) 구현 및 `UnifiedWaterCheck` Debug/Release 통과.
  - [ ] 실환경 시각·성능 게이트 확인.

#### Phase 4 마감 기준 (AAA 비주얼 & 대세계) — **구현·CTest 완료 / 실환경 대용량 GPU 벤치마크 잔여**
- [ ] **`Q6-A` Meshlet + Visibility Buffer**: 구현 및 `MeshletVisibilityCheck` Debug/Release 통과 / 100만+ 삼각형 실환경 벤치마크 잔여.
- [ ] **`Q6-B` Virtual Shadow Maps**: 구현 및 `VSMCheck` Debug/Release 통과 / 다중 동적 광원(≥8개) 실환경 검증 잔여.
- [ ] **`Q6-C` ReSTIR GI/DI**: 구현 및 `ReSTIRCheck` Debug/Release 통과 / `RenderingFeatureLab` 다크룸 시각 대조 및 GPU 예산 실측 잔여.
- [ ] **`Q6-D` LWC & World Partition**: 구현 및 `LWCWorldPartitionCheck` Debug/Release 통과 / 50km 실환경 주행·스트리밍 검증 잔여.

---

## 6. 보류·장기 재검토 항목 (비목표 명시)

- **Retained UI 전면 전환**: Phase 2(`Q5-C`)의 ViewModel 분리 완료 후에도 ImGui로 해결할 수 없는 명확한 한계(복합 리치 문서 편집, OS 접근성, 멀티모니터 독립 네이티브 창 등)가 실사용에서 확인될 때만 별도 스파이크로 착수한다.
- **스크립팅 주력 언어 확장(C#/Luau/AngelScript)**: 현재 C++ 핫리로드 + 비주얼 그래프 체계를 유지하며, 실전 게임 제작 단계에서 반복 속도 병목이 측정될 때 별도 결정 게이트를 연다.
- **Linux/macOS 에디터 이식**: 에디터는 Windows 전용을 유지한다(`MultiPlatformAndRHIExpansionPlan.md` 3절). Client 런타임만 멀티 플랫폼 대상이다.

---

## 7. 외부 공개 마감 기준 (Public Release Criteria)

5절의 `Phase 0~4` 게이트가 **내부 아키텍처 완료 기준**이라면, 본 절은 제3자가 개발 환경이 없는 깨끗한 PC에서 BamEngine 및 BamEditor를 내려받아 사용할 수 있는지 판정하는 **외부 공개 마감 기준(Release Readiness Bar)**을 정의한다.

### 7.1 공개 3단계 등급 (`v0.1 Alpha` · `v0.5 Beta` · `v1.0 Stable`)

| 공개 등급 | 권장 시점 (개편 로드맵 연계) | 공개 대상 및 성격 | 핵심 약속 |
| :--- | :--- | :--- | :--- |
| **Tier A · `v0.1 Public Alpha`**<br>*(Developer Preview)* | **`Phase 1` + `Phase 2-A/B` 완료 직후** | 기술 검증자, 포트폴리오/쇼케이스, 얼리어답터 | 클린 Windows PC에서 바이너리 압축 해제 후 **3분 내 에디터 기동**, 내장 3D/2D 샘플 편집·PIE·Windows 독립 Client 내보내기 완주. 데이터 손실·치명적 크래시 0 *(포맷/API 변경 가능 명시)* |
| **Tier B · `v0.5 Public Beta`**<br>*(Creator Release)* | **`Phase 2` + `Phase 3` 완료 직후** | 실제 인디 게임 제작자 | **소규모 게임 1편을 처음부터 끝까지 제작·프로파일링·Shipping 패키징** 완주. DX12/Vulkan 1급 동등성, 에디터 UX 3계층 전수 통과, **저장 포맷 `SchemaVersion` 마이그레이션 정책** 개시 |
| **Tier C · `v1.0 Stable Release`**<br>*(Production Launch)* | **`Phase 3` 장기 안정화 + 실전 레퍼런스 게임 완주** *(Phase 4는 v1.x로 선택 포함)* | 일반 개발자·팀·외부 기여자 | **공개 C++ SDK/ABI 및 저장 포맷 하위 호환(SemVer) 보장**, 60분+ Soak Test 무크래시, 클린 머신 1-Command 소스 빌드, 영/한 튜토리얼·샘플·문서 완비 |

### 7.2 공개 8대 절대 타협 불가 기준 (Release Blockers)

1. **클린 머신 기동 & OOBE**:
   - **바이너리 공개**: VS/vcpkg/LLVM이 없는 깨끗한 Windows 10/11 환경에서 압축 해제 → `BamEditor.exe` 기동 → 샘플 프로젝트 오픈 → `F5(PIE)` → 독립 Client 내보내기 → 외부 폴더 실행까지 수동 설정 0회·3분 이내 성공.
   - **소스 공개(Beta 이상 필수)**: FMOD 미설치 환경용 오픈소스/Null 오디오 백엔드 기본 폴백(`FMOD` 선택 옵션화), LLVM 20.1.8 수동 설치 부담을 없애는 프리빌드 `ReflectionGenerator.exe` 제공 또는 자동 구성 스크립트로 **1-Command 클린 클론 빌드·CTest 성공**.
2. **데이터 안전성 & 포맷 신뢰성 (Zero Data Loss)**:
   - 저장 실패 시 원본 파일 0% 손상(임시 파일 → 원자적 교체), 미저장 변경 보호 모달 100% 동작, 크래시 후 자동 복구(`Recovery`), 누락 리소스 관대 로드·복구 UI.
   - Beta(`v0.5`)부터 모든 씬·에셋 포맷 `SchemaVersion` 및 이전 공개 버전 자동 마이그레이션/안내 계약 고정.
3. **안정성 & 크래시 프리 (Soak Bar)**:
   - **에디터 60분 Soak Test**(Alpha 20분): 씬 편집·기즈모·Undo/Redo 500회·에셋 임포트/리네임·PIE 30회 반복·리소스 편집기 5종 개폐 중 크래시 0·Assert 0·RAM/VRAM 지속 누수 0.
   - **Client 30분 Soak Test**: 씬 전환·리사이즈·Alt-Tab·최소화/복원 반복 중 크래시 0. 예외 발생 시 `Logs/Crashes/` 미니덤프 자동 생성.
4. **화질 & 성능 하한선**:
   - `RenderingQualityScorecard.md` 기준 `RenderingFeatureLab` `S0~S9`(D1/D2/D3) 및 `NatureValley`에서 **0점(명백한 결함·NaN/Inf·빛샘·깜빡임) 항목 0건**.
   - 중급 GPU(RTX 3060/4060급) Release FHD 1080p 기준 `NatureValley` **60 FPS 이상(p95 ≤ 16.6ms)**. Beta 이상은 DX12+Vulkan Validation Error 0, Vulkan FPS ≥ DX12 90%, Shipping 최초 실행 PSO 스터터(>33ms) 0건.
5. **에디터 UX & E2E 제작 완주성**:
   - `EditorUXTestGuidelines.md` 3계층 전수 통과: Tier 1 `audit_localization.py --strict` 오류 0, Tier 2 헤드리스 CTest 100%, Tier 3 한/영 2회 왕복·DPI 100/150/200%·좁은 폭(`260px`)·한글 IME 통과.
   - **E2E Dogfooding**: Alpha는 외부 GLB/PNG 임포트 → 씬/머티리얼/상호작용 → PIE → Shipping 내보내기 완주; Beta/v1.0은 플레이 가능한 **3~5분 분량 미니 게임 1편**을 100% BamEngine만으로 제작·배포 완주.
6. **독립 배포 & 패키징 신뢰성**:
   - 내보낸 Shipping 패키지를 저장소 밖 **한글·공백 포함 경로**로 복사 실행 시 100% 정상 구동.
   - 패키지 내부에 `Editor` DLL·`.pdb`·미사용 테스트 씬·개인 절대 경로(`I:\...`) 0건 자동 검사 통과.
7. **법적·라이선스·에셋 저작권 & 저장소 위생 (Alpha부터 타협 불가)**:
   - 저장소 루트 `LICENSE` 확정 + `THIRD_PARTY_NOTICES.txt`(Jolt/Box2D/Slang/enkiTS/FreeType/EnTT/SDL3/ImGui/glm/glaze/meshoptimizer/Assimp/LZ4/FMOD 등 전수) + 에디터 `About` 창 고지.
   - FMOD 배포 라이선스 요건 처리 또는 오픈소스 오디오 기본 전환.
   - 배포본/공개 저장소에 포함되는 **모든 샘플 에셋(모델·텍스처·HDRI·폰트·오디오) 재배포 라이선스(CC0/MIT 등) 전수 감사** 완료(미확인 에셋 제거/대체).
   - 저장소 루트 임시 잔여 파일(`새 폴더`, `Docs.zip`, `test-*.json`, `test_inc.obj`, `test_vs.cso` 등)·개인 경로·민감 정보 0건.
8. **문서·온보딩·진실성**:
   - `README` 표기 기능과 실제 릴리즈 검증 상태 1:1 일치(미완성/실험 기능은 `Experimental` 명시).
   - Quickstart 15분 가이드, 1페이지 아키텍처 개요, 3D/2D 샘플 프로젝트 안내, Release Notes & Known Issues(최소 사양·알려진 제약) 구비.

### 7.3 등급별 Go / No-Go 판정 매트릭스

| 평가 축 | `v0.1 Public Alpha` | `v0.5 Public Beta` | `v1.0 Stable Release` |
| :--- | :--- | :--- | :--- |
| **① 클린 머신 & 빌드** | 바이너리 3분 기동 필수 *(소스 빌드는 수동 의존성 문서화 허용)* | 바이너리 + **FMOD/LLVM 해소 1-Command 소스 빌드** | 클린 VM CI 자동 빌드·패키징·CTest 상시 통과 |
| **② 데이터 안전성** | 저장 원자성 · 미저장 보호 · 크래시 복구 | + `SchemaVersion` **자동 마이그레이션** | + 구버전 파일 2세대+ 하위 호환 보장 |
| **③ 안정성 (Soak)** | 20분 편집/PIE 무크래시 + 미니덤프 | **60분 에디터 / 30분 Client** 무크래시 · 누수 0 | + 다중 GPU 벤더(NVIDIA/AMD/Intel) 실기 검증 |
| **④ 화질 & 성능** | `RenderingFeatureLab` 0점 0건, DX12 FHD 60FPS | + **Vulkan 1.3 정식(DX12 90%+)**, RG 2.0 VRAM ≥30% 절감, PSO 스터터 0 | + 중급 GPU 1440p 기준선 및 성능 회귀 자동 벤치마크 |
| **⑤ 에디터 UX & 완주** | Tier 1~3 통과 + 기본 E2E 제작→내보내기 완주 | + **미니 게임 1편** 에디터만으로 제작·배포 완주 | + 외부 사용자 블라인드 온보딩 피드백 반영 |
| **⑥ 독립 패키징** | 한글·공백 경로 외부 폴더 실행 100% | + `.bampak` + DDC 쿠킹 + 누수 자동 검사 | + 배포 가이드 및 크로스 플랫폼 Client(Linux/Web 선택) |
| **⑦ 법적·위생** | **`LICENSE` + `THIRD_PARTY_NOTICES` + 에셋 저작권 100% 정리** | 동일 + 릴리즈별 자동 라이선스/경로 감사 | 동일 |
| **⑧ 문서 & 진실성** | Quickstart + Known Issues + 실험 기능 태그 | + 3D/2D 튜토리얼 + API Reference 최신화 | + 영/한 문서 동등성 + 마이그레이션 가이드 + 시연 영상 |
