# BamEngine

[한국어](README.md) | [English](README.en.md)

[![C++](https://img.shields.io/badge/C%2B%2B-20%20%2F%2023-blue.svg)](https://isocpp.org/)
[![CMake](https://img.shields.io/badge/CMake-3.21%2B-064F8C.svg)](https://cmake.org/)
[![vcpkg](https://img.shields.io/badge/vcpkg-manifest-5C2D91.svg)](https://github.com/microsoft/vcpkg)
[![Graphics](https://img.shields.io/badge/Graphics-DirectX%2012-A41E22.svg)](Engine/Source/Render/RHI)
[![Platform](https://img.shields.io/badge/Platform-Windows-informational.svg)](CMakePresets.json)
[![Status](https://img.shields.io/badge/Status-WIP-orange.svg)](Docs/Plans/Roadmap/DevelopmentPriorities.md)

**BamEngine**은 C++ 기반의 자체 개발 2D·3D 게임 엔진 및 에디터입니다. DirectX 12·Vulkan 1.3 렌더링 구현, EnTT 기반 ECS, 자체 Reflection·Archive 라이브러리, 콘텐츠 제작 도구와 독립 실행 Client를 하나의 개발 환경으로 연결합니다.

게임을 제작하고 배포할 수 있는 공통 기반을 먼저 구축하고, 장기적으로 AI 강화학습 시뮬레이션과 2D·3D 아바타 실행·제작 도구까지 확장하는 것을 목표로 합니다.

## 시연 영상

https://github.com/user-attachments/assets/905b768b-487f-4b3b-8b1d-44f6cb54f924

> 기존 시연 영상입니다. 최신 기능의 시연·사용법은 아래 가이드에서 기능별로 확인할 수 있습니다.

| 처음 보는 분께 | 직접 사용해 보기 |
| --- | --- |
| [기술 개발기 및 포트폴리오](https://bamowl.com/dev) | [시작하기](Docs/UserGuide/GettingStarted.md) |
| [기능별 시연·실습 안내](Docs/UserGuide/DemoAndTutorials.md) | [에디터 기본 작업](Docs/UserGuide/EditorWorkflow.md) |
| [렌더링](Docs/UserGuide/Rendering.md) · [지형과 식생](Docs/UserGuide/TerrainAndLandscape.md) | [머티리얼 그래프](Docs/UserGuide/MaterialEditor.md) · [애니메이션](Docs/UserGuide/Animation.md) |
| [AI 에이전트 MCP](Tools/MCP/README.md) | [콘솔·MCP 실습](Docs/UserGuide/TerminalConsoleAndAIGuide.md) |

**실제 시연 — 2026-12-23 Windows DX12 Release**

[![자연 씬 게임뷰 — 폭포와 호수](Docs/Images/Tutorials/nature-game-view.jpg)](Docs/UserGuide/DemoAndTutorials.md#실제-시연-자료)

**에디터 + MCP: 파티클 에디터의 방출률 변경과 패널 Undo**

![MCP 파티클 방출률 65에서 195, Undo로 65 복원](Docs/Images/Tutorials/mcp-particle-undo.gif)

[기능별 영상·따라하기](Docs/UserGuide/DemoAndTutorials.md#실제-시연-자료)에서 게임뷰 영상, 씬 생성·Undo, 파티클 편집 및 머티리얼 프리뷰를 볼 수 있습니다. 촬영 조건과 제한은 [시연 자료 기록](Docs/Images/Tutorials/README.md)을 참고하세요.

[현재 문서 동기화 및 검증 범위](Docs/History/DocumentationSync-2026-12-23.md) · MCP 도구 수는 활성 플러그인에 따라 다릅니다.

## 주요 기능

아래 기능은 현재 저장소에 구현 경로가 있는 기능입니다. 세부 기능별 실행 검증 및 미지원 범위는 [현재 개발 상태](#현재-개발-상태)와 각 설계 문서를 참고하세요.

### 렌더링 및 그래픽스

| 영역 | 구현 범위 |
| --- | --- |
| 렌더링 구조 | DirectX 12 + Vulkan 1.3 Explicit RHI 2.0(`RHICommandList`, Enhanced Barriers/Sync2, 전면 Bindless), RenderGraph 2.0 물리 힙 에일리어싱(`RGTransientHeapAllocator`), `RenderThread`, Slang 단일 셰이더 툴체인(DXIL/SPIR-V/WGSL), 경량 호환 계층(`SDLGPU`/`WebGPU` `[Experimental]`) |
| 재질 및 조명 | PBR, IBL, HDR, CSM/VSM(`[Experimental]`)·점광원 그림자, Tiled Light Culling, `r.LightingDebug` 실시간 진단, 셰이더 그래프 |
| 고급 렌더링 | DXR 기반 그림자·반사, Probe GI, ReSTIR GI/DI(`[Experimental]`), TAA 및 모션 벡터, 자체 TSR·CAS·AMD FidelityFX SDK 2.4.0 DX12 FSR·동적 해상도, GTAO/RTAO, 디퍼드 데칼 |
| 환경·수면 및 후처리 | 대기 산란, 볼류메트릭 구름·안개·3D 오일러 유체 연기, 통합 수면(`UnifiedWaterPipeline`·FFT Ocean·2D SWE·PBF 유체/SSFR), WeatherMap 적설/젖음, AgX 톤 매핑, 식생 GPU 컬링·임포스터 |
| 성능 및 GPU 자원 | `enkiTS` 공용 `JobSystem`, Meshlet/VisBuffer(`[Experimental]`), GPU 스키닝, `BinaryDDC`(LZ4+CRC32+BEVE)·`PSOPrewarm`, `VkPipelineCache`, 내장 CPU×GPU 타임라인 프로파일러·Size Map |

### 게임 런타임

| 영역 | 구현 범위 |
| --- | --- |
| 월드 및 실행 | EnTT ECS, 12B 값 타입 `EntityHandle`, 다중 `World` 격리, `SystemScheduler` DAG, LWC/World Partition(`[Experimental]`), 게임 모듈 및 런타임 플러그인 SDK(`IRuntimePlugin`) |
| 물리 및 캐릭터 | **Jolt Physics 5.7.0 (3D)** + **Box2D v3 (2D)**, 조인트/CCD/Heightfield, Raycast·Sweep·Overlap, Kinematic Character Controller |
| 애니메이션 및 시퀀스 | 스켈레탈·희소 Morph Target, Animator 상태 머신·Blend Tree, 이중 시간축 액션 타임라인(GLM 31종 이징 타이밍 핀·노티파이 리플·단조 `FloatCurve` 트랙), 스플라인 |
| 2D 및 UI | 2D Lit Sprite / Normal Atlas / 2D 광원·차폐, 타일맵·오토타일, Pixel Perfect Camera, OneWay UI 데이터 바인딩·가상화 리스트·테마·RichText |
| 게임 시스템 | 입력, FMOD 오디오·차폐·발소리 매핑, 계층형 `GameplayTag`, `BamGameplay`(`SmartObject`·`GameplayAbility`·RPG·대화), NavGrid/NavMesh, AI 의사결정(FSM/BT) |
| 아바타 (`BamAvatar`) | **`[Experimental]`** `.vrm` 직접 임포트, VMC/iFacialMocap OSC 추적, 2-Bone Arm IK, SpringBone 자동 체인, 마이크 립싱크, 2D 디포머·클리핑 마스크, `D3D11On12` Spout2 방송 송출 |
| 네트워크 | **`[Experimental]`** 소켓 전송, 신뢰성 UDP ACK/재전송, 스폰/파괴 및 `DirtyMask` 컴포넌트 델타 리플리케이션 (`NetworkRpcCheck` 루프백 검증 완료, WAN·다중 프로세스 검증 후속) |

### 에디터 및 제작 도구

| 영역 | 구현 범위 |
| --- | --- |
| 씬 제작 | Scene/Game View, Hierarchy, Inspector, 다중 선택, Gizmo, 피킹, PIE |
| 편집 데이터 | Property-Diff 통합 Undo/Redo(10K 엔티티 p95 `< 1.0ms`), 5대 패널 순수 C++ ViewModel, 누락 플러그인/컴포넌트 복구 모달, Prefab 격리 편집·오버라이드(`PrefabOverrideDiff`) |
| 콘텐츠 제작 | Out-of-Process `BamAssetWorker`, 모델·VRM·텍스처 배열(`TextureArrayBuilder`) 임포트·프리뷰, 스프라이트 슬라이싱, Tile Palette |
| 그래프 및 타임라인 | Logic·Animator·Shader·AI(FSM/BT) 공용 그래프(`GraphCommon`), 통합 커브 캔버스(`CurveCanvasWidget`), 액션 타임라인, 파티클·Composite VFX 편집기 |
| 개발 도구 & 라이브 MCP | FreeType/Per-Monitor DPI/한글 IME, 개발자 콘솔(CVar)·ConPTY 터미널, 멀티모듈 `PluginManager` 및 C ABI(`BamGetPluginV2`·`BamPlugin_GetBridgeApiV1`), **`Tools/MCP` 실시간 브리지(특정 검증 구성: 정적 59 + 동적 29 = 88종 도구)** |
| 빌드 및 배포 | `BuildTarget`, Windows Client 빌드·내보내기, 증분 하드링크 스테이징, `.bampak`, `LICENSE`/`THIRD_PARTY_NOTICES.txt` 자동 동봉 및 `.pdb`/Editor DLL/절대 경로 누수 자동 차단(`ClientPackageHygiene`) |

### Reflection 및 데이터 파이프라인

- Clang 기반 C++ Reflection 코드 생성: CLASS, STRUCT, ENUM, PROPERTY, FUNCTION 어노테이션을 분석하여 C++ 메타데이터를 생성합니다.
- 독립 라이브러리인 [Reflection](Projects/Reflection), [Archive](Projects/Archive), [ReflectionArchive](Projects/ReflectionArchive)를 엔진과 에디터에 통합합니다.
- 타입 메타데이터를 Inspector, ECS 컴포넌트, 씬·프리팹 저장/복원, 그래프 및 편집 이력에 재사용합니다.
- ResourceHandle(index + generation), Engine:// 및 Project:// 가상 URI, 비동기 로딩·프리로딩·스트리밍, 별도 AssetWorker 프로세스를 활용합니다.
- CMake 기반 셰이더 컴파일(HLSL → DXIL / SPIR-V), 현지화 CSV → JSON 및 코드 생성 자동화를 제공합니다.

### AI 강화학습 (`[Experimental]`)

- `--rl-env` CLI 일반화, `BamVectorRLEnv` 및 Gymnasium 호환 Python 어댑터([bam_gym_env.py](Tools/RL/bam_gym_env.py)).
- Jolt PD 모터 기반 `ArticulatedRig`, DeepMimic형 `ArticulatedMotionRLEnvironment`, 무의존성 `MlpRLPolicy` + 선택적 `OnnxRLPolicy` 추론 및 비파괴 `.bamrigopt.json` 파라미터 최적화.
- 단위 환경 학습·추론 CTest 검증을 마쳤으며 대규모 장기 병렬 학습 안정화는 진행 중입니다.

## 아키텍처

```mermaid
flowchart TD
    Editor[Editor / ImGui] --> Runtime[Engine Runtime]
    Client[Standalone Client] --> Runtime
    Game[GameModule / Plugins] --> Runtime
    Runtime --> World[World / ECS / Gameplay Systems]
    Runtime --> Renderer[Renderer / Render Pipeline]
    Runtime --> Resource[Resource / Streaming]
    World --> Data[Reflection / Archive]
    Editor --> Data
    Resource --> Data
    Renderer --> RHI[RHI]
    RHI --> DX12[DirectX 12 - primary]
    RHI --> SDL[SDL GPU - partial]
```

- **Engine**은 실행 시스템과 렌더링·리소스 계약을 담당합니다.
- **Editor**는 씬·에셋 제작, 속성 편집, 디버깅, 빌드·패키징을 담당합니다.
- **Client**는 에디터 없이 게임을 실행하는 호스트입니다.
- **GameModule / Plugins**는 게임별 기능 및 도구의 확장 경로입니다.

자세한 설계는 [기술 아키텍처](Docs/Technical/Core/Architecture.md) 및 [Engine·Editor·Client 지침](Docs/Guidelines/EngineEditorClientGuidelines.md)을 참고하세요.

## 프로젝트 구조

```text
BamEngine/
├── Engine/         # Runtime, rendering, ECS, built-in resources
├── Editor/         # Content authoring and development tools
├── Client/         # Standalone game host and Web preview
├── Projects/       # Reflection, Archive, GameModule, plugins
├── Tools/          # AssetWorker, converters, RL adapter, scripts
├── Assets/         # Project asset location
├── Config/         # Project configuration
├── Plugins/        # Plugin examples
├── Docs/           # Guides, architecture, plans, verification records
└── CMakeLists.txt
```

## 기술 스택 및 개발 환경

| 구분 | 기술 |
| --- | --- |
| 언어·빌드 | C++20 기반 / 일부 C++23 타깃, CMake 3.21+, vcpkg manifest |
| 개발 환경 | Windows, Visual Studio 18 2026, MSVC, Windows SDK |
| 그래픽스·셰이더 | DirectX 12, Vulkan 1.3, Slang (`slangc` DXIL/SPIR-V/WGSL), DXC, SPIRV-Cross, 선택적 AMD FidelityFX SDK 2.4.0 |
| 코어·물리·데이터 | EnTT, enkiTS (`JobSystem`), Jolt Physics 5.7.0, Box2D v3, GLM, Glaze, fmt, LZ4 |
| 에디터 | Dear ImGui + FreeType (`FTL`), ImGuizmo, imgui-node-editor, libvterm (`ConPTY`) |
| 에셋 | Assimp, DirectXTex, stb, meshoptimizer, efsw |
| 스크립팅·코드 생성·오디오 | Lua, LLVM/Clang 20.1.8, Python 3, Node.js (`Tools/MCP`), FMOD SDK |

소스 빌드 시 로컬 경로(`CMAKE_TOOLCHAIN_FILE` 등)는 추적 파일을 수정하는 대신 `.gitignore`에 제외된 `CMakeUserPresets.json`으로 오버라이드하는 것을 권장합니다. 바이너리 3분 실행 및 소스 빌드 상세 절차는 [시작하기](Docs/UserGuide/GettingStarted.md)와 [v0.1.0-alpha 릴리즈 노트](Docs/ReleaseNotes_v0.1_Alpha.md)를 참고하세요.

## 빌드 및 실행

### Editor

```powershell
git clone --recursive https://github.com/Bamtoliya/BamEngine.git
cd BamEngine
cmake --preset x64-debug
cmake --build --preset x64-debug --target Editor
.\out\build\x64-debug\bin\Debug\Editor.exe
```

위 명령은 저장소 루트에서 실행합니다. Windows Ninja 프리셋(x64-ninja-debug, x64-ninja-release)도 제공됩니다. 독립 Reflection·Archive 모듈의 구성과 설치는 [별도 빌드 가이드](Docs/Build/ReflectionArchiveBuild.md)를 참고하세요.

### Client 및 Shipping

Editor의 Build Profile에서 Windows Client를 빌드하고 배포 폴더로 내보낼 수 있습니다. 에디터 없는 Shipping 구성은 BAMENGINE_WITH_EDITOR=OFF 및 BAMENGINE_SHIPPING=ON을 사용합니다. .bampak 패키징 및 실행 정책은 [빌드·패키징 계획](Docs/Build/BuildAndPackagingPlan.md)을 참고하세요.

### 선택 검사

```powershell
cmake --preset x64-debug -DBAMENGINE_BUILD_REFLECTION_CHECK=ON -DBAMENGINE_BUILD_GRAPH_CHECK=ON -DBUILD_TESTING=ON
cmake --build --preset x64-debug --target SceneReflectionCheck SceneArchiveCheck GpuHeapPageAllocatorCheck TemporalAACheck
ctest --test-dir out/build/x64-debug -C Debug -R '^(SceneReflection|SceneArchive|GpuHeapPageAllocator|TemporalAA)Check$' --output-on-failure
```

이 명령은 대표 검사 타깃의 실행 예시이며 전체 검사나 GPU·UI 수동 테스트를 대신하지 않습니다.

## 현재 개발 상태

**2026-12-23 기준 · `v0.1.0-alpha` (Developer Preview 릴리즈 준비)** — 상세 사양과 제약은 [v0.1.0-alpha 릴리즈 노트](Docs/ReleaseNotes_v0.1_Alpha.md) 참조

| 구분 | 상태 |
| --- | --- |
| Windows / DirectX 12 | **Alpha Core** — 주력 제작·PIE·독립 Shipping Client 패키징 경로 |
| Vulkan 1.3 RHI | **Preview** — Explicit RHI 2.0·Sync2·Bindless·`DrawIndexedInstancedIndirect`·Slang SPIR-V 160/160 및 Release 벤치마크 검증 완료 |
| 아키텍처 · 플러그인 SDK | 26개 모듈 전체(`.cpp`/헤더) 순환 SCC **0**, Engine 싱글턴 `23→4`, 12B `EntityHandle`, Runtime/Editor 멀티모듈 플러그인 SDK(`P0~P4`) 완료 |
| 에디터 · 실시간 MCP (`Tools/MCP`) | FreeType/DPI/한글 IME, Property-Diff Undo, 5대 패널 ViewModel, 동적 `EditorBridgeCommandRegistry` + `PluginBridgeApiV1` + **특정 구성에서 88종 네이티브 MCP 도구 확인**([M0~M5 검증 기록](Docs/Plans/Editor/EditorBridgeAndPluginMcpPlan.md)) 완료 |
| 물리 · 애니메이션 · 게임플레이 | Jolt 5.7.0(3D) + Box2D v3(2D), 이중 시간축 타임라인 워프·커브 트랙(`T1~T4`), `BamGameplay`(GAS/SmartObject/RPG/대화), 2D Lit Sprite 구현 |
| 그래픽 품질 · 수면 · 진단 | UR-11 1~22차, `UnifiedWaterPipeline`(FFT Ocean·2D SWE·PBF 액체/SSFR·하천 단면), WeatherMap 적설/젖음; 야외 간헐적 조명 변동은 `r.LightingDebug`([진단 문서](Docs/Testing/RenderingFlickerDiagnostics.md))로 조사 중 |
| Windows 독립 Client 패키징 | `.bampak` 2-팩·증분 하드링크 스테이징·`LICENSE`/`THIRD_PARTY_NOTICES.txt` 자동 동봉 및 `.pdb`/Editor DLL/절대 경로 누수 자동 차단(`ClientPackageHygiene`) 반영 |
| `BamAvatar` (3D VRM / 2D / Spout2) | **`[Experimental]`** `.vrm` 임포트, VMC/iFacialMocap OSC, 마이크 립싱크, 2D 클리핑, `D3D11On12` Spout2 송출 구현 |
| AI 강화학습 (`Track A`) | **`[Experimental]`** Jolt PD 모터 `ArticulatedRig`, MLP/ONNX 정책 추론 및 파라미터 최적화 CTest 검증 (장기 병렬 학습 안정화 중) |
| 네트워크 · 대세계(`Phase 4`) · Web/SDLGPU | **`[Experimental]`** 루프백 UDP RPC / Meshlet·VSM·ReSTIR·LWC 코어 CTest 통과 (WAN 멀티프로세스·초대형 오픈월드·Wasm Client 미완) |

최신 단계별 검증 결과와 잔여 실환경 QA 항목은 [통합 개발 우선순위 11.10절](Docs/Plans/Roadmap/DevelopmentPriorities.md), [구현 기록](Docs/History/ImplementationLog.md), [v0.1.0-alpha 릴리즈 노트](Docs/ReleaseNotes_v0.1_Alpha.md)를 참고하세요.

## 개발 방향

현재는 기능 확장과 게임 제작 검증을 병행하는 단계입니다.

- 게임 제작: 실제 2D·3D 콘텐츠 제작, 편집 데이터 보호, 런타임 안정성, 배포 경로 검증.
- 그래픽스: GPU Driven Rendering, 고급 컬링, Probe GI 품질·성능, 백엔드 지원 범위 개선. Mesh Shader·가상화 지오메트리 등은 조건부 연구 목표입니다.
- 강화학습: Scene 기반 환경, 외부 학습, 병렬 실행, 정책 재생 검증.
- 아바타·제작 도구: VRM·추적·립싱크·2D 변형·방송 출력, 모델·리깅·웨이트 편집으로 장기 확장.

세부 범위와 우선순위는 아래 계획 문서를 기준으로 관리합니다.

## 문서

| 문서 | 내용 |
| --- | --- |
| [문서 목차](Docs/README.md) · [계층형 색인](Docs/INDEX.md) | 사용자·개발자 문서 및 AI 에이전트 탐색 |
| [사용자 가이드 목차](Docs/UserGuide/README.md) · [시작하기](Docs/UserGuide/GettingStarted.md) · [에디터 기본 작업](Docs/UserGuide/EditorWorkflow.md) | 시스템별 사용 가이드, 설치·빌드·제작 흐름 |
| [C++ API 레퍼런스](Docs/APIReference/README.md) | 시스템별 공개 C++ API 문서 |
| [아키텍처](Docs/Technical/Core/Architecture.md) · [씬 저장](Docs/Technical/Core/ScenePersistence.md) | 내부 구조 및 데이터 계약 |
| [엔진 개발 계획](Docs/Plans/Roadmap/EngineDevelopmentPlan.md) · [렌더링 개발 계획](Docs/Plans/Rendering/RenderingDevelopmentPlan.md) | 최종 목표 및 렌더링 로드맵 |
| [에디터 개발 계획](Docs/Plans/Editor/ImGuiDevelopmentPlan.md) · [빌드·패키징](Docs/Build/BuildAndPackagingPlan.md) | 제작 도구 및 배포 |
| [통합 개발 우선순위](Docs/Plans/Roadmap/DevelopmentPriorities.md) · [구현 기록](Docs/History/ImplementationLog.md) | 현재 작업·검증·남은 과제 |
| [Reflection 엔진 통합](Docs/Technical/Core/EngineReflectionIntegration.md) · [Reflection/Archive 빌드](Docs/Build/ReflectionArchiveBuild.md) | 코드 생성 및 독립 모듈 |

## 기여 및 라이선스

이슈와 PR을 환영합니다. 기존 C++ 코드 스타일과 모듈 경계, [공통 지침](Docs/Guidelines/EngineEditorClientGuidelines.md)을 따라 주세요. 큰 변경은 설계와 목표를 먼저 논의합니다.

BamEngine 자체 코드·도구·문서의 개발자 프리뷰 이용 조건은 루트 [LICENSE](LICENSE)(`Copyright (c) 2025-2026 Bamtoliya. All Rights Reserved.`)를 따르며, 엔진·에디터에 포함된 서드파티 오픈소스 및 상용 SDK(FreeType FTL, Slang Apache-2.0, Jolt/Box2D MIT, enkiTS/SDL3 zlib, FMOD EULA 등)의 저작권 고지는 [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt)(및 에디터 `도움말 > BamEngine 정보...`)에서 확인할 수 있습니다.
