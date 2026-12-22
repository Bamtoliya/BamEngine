# 멀티 플랫폼 패키징 · RHI 확장 · Web · Slang 통합 계획

- 작성일: 2026-11-29 (최종 갱신: 2026-12-19)
- 상태: **3절 1a~2단계(`BuildTarget` 표, `ClientBuildJob`/`ClientPackage`/`ProjectDescriptor` 치환, `BuildProfileWorkspace` 플랫폼·Shipping 영속화 및 패널 콤보박스), 5절 `Web (Preview)` 내보내기 패널 배관, 4절 순서 2~5·4d 및 Vulkan 1.3 에디터 실험 도입(`StartupProjectHub` 시작 설정 탭, `ImGuiManager` Vulkan 1.3 백엔드, DX12/Vulkan 시각 동등성, Material Graph DXIL+SPIR-V 동시 발행, Dynamic UBO, `[VulkanValidation] ERROR` 0건) 완료.** 나머지(Vulkan 정식 승격/성능 최적화 — Release/`BAM_VK_VALIDATION=0` 계측·`VkPipelineCache` 영속화, Linux 패키징, Wasm Client, Slang PoC)는 후속/미구현이다.
- 근거: 4개 조사(Slang, Web 빌드, 멀티 플랫폼 패키징, RHI 확장)와 2026-11-29 사용자 결정.
- 관련 문서: [BuildAndPackagingPlan.md](BuildAndPackagingPlan.md), [ShaderToolchainEvaluation.md](../Research/Shader/ShaderToolchainEvaluation.md), [RenderingDevelopmentPlan.md](../Plans/Rendering/RenderingDevelopmentPlan.md), [Shader/BINDING_LAYOUT.md](../Shader/BINDING_LAYOUT.md), [BuildConfigurationAndPreprocessing.md](BuildConfigurationAndPreprocessing.md), [DevelopmentPriorities.md](../Plans/Roadmap/DevelopmentPriorities.md)

> 주의: 이 문서의 `파일:줄` 표기는 조사 시점 값이며 조사자의 보고를 그대로 옮겼다. 구현 시작 전 해당 줄을 다시 확인한다.

## 1. 사용자 결정 (2026-11-29)

| 항목 | 결정 |
|---|---|
| FMOD Linux/macOS 바이너리 | 저장소에 없다. **오디오 스텁(비활성 빌드)을 먼저 둔다.** |
| Vulkan | **직접 구현한 `VulkanRHI`를 살린다.** SDL GPU는 유지보수만 하고 신규 투자는 하지 않는다. Metal은 나중에 SDL GPU 사용 여부를 다시 정한다. |
| Web | **WebGPU 방식.** 패널은 기존 JS 프리뷰(`Client/Web`)로 배관을 먼저 검증하며 `Web (Preview)`로 표시한다. |
| 툴체인 | emsdk는 `I:\BamtoliyaGithub\emsdk`에 있다. **Tint는 없다(2026-11-29 사용자 확인).** |
| Slang | 지금 도입하지 않는다. 독립 PoC로 게이트만 검증한다. |

## 2. 의존 관계와 우선순위

```
BuildTarget 표 ─► 모든 플랫폼 패키징의 공통 기반
RHICapabilities 정리 ─► RHIConformanceCheck ─► VulkanRHI ─► Linux 패키징
Emscripten 툴체인 ─► Engine Wasm 컴파일 ─► WebGPU RHI + Wasm Client ─► Web 패키징
Slang ─► 어느 작업에도 필수가 아님 (Tint가 없어 WGSL 직접 출력 검증 가치가 커졌다)
```

| 순서 | 작업 | 규모 |
|---|---|---|
| 1 | `BuildTarget` 표 리팩터링 (동작 불변) | 작음 |
| 2 | 기능 판정을 `RHICapabilities`로 이전 | 작음 |
| 3 | 헤드리스 `RHIConformanceCheck` | 중간 |
| 4 | `VulkanRHI` 최소 구현 | 큼 |
| 5 | Web 패널 배관(Preview), Engine Wasm 컴파일 가능성 판정 | 패널 작음, 엔진 큼 |
| 6 | Linux 패키징 (Vulkan + 오디오 스텁) | 큼 |
| 7 | Slang PoC S0~S3 (WGSL 직접 출력 우선) | 작음 |

앞 단계가 통과해야 다음 단계를 시작한다. 7번은 독립이므로 언제든 병행할 수 있다.

## 3. 멀티 플랫폼 패키징 (BuildTarget)

### 현황 (정적 확인)

- Windows 고정값이 최소 14곳에 흩어져 있다.
  - `ClientBuildJob.cpp`: 프리셋 `x64-release`, `-A x64`, 폴더 `out/build/x64-client-[release|shipping]`, 산출 `bin/Release`, 필수 파일 `Client.exe`/`Engine.dll`/`GameModule.dll`, 모듈용 `Visual Studio 18 2026` 생성기.
  - `ClientPackage.cpp`: `CoreRuntimeBinaries` DLL 목록, 모듈 `.dll` 접미사, `.exe` 이름, 셰이더 `dxil` 폴더, `CompareStringOrdinal`(Win32).
  - `ProjectDescriptor.cpp`: `Binaries/Win64/<Role>/<Config>`, `.dll`. 같은 규칙이 `Engine/CMake/BamEngineConfig.cmake`에 중복돼 있다.
- `BuildProfileWorkspace`(`EditorSettings.h`)에는 플랫폼·Shipping 필드가 없다. `m_ShippingBuild`는 세션 한정이다.
- 비Windows 차단 지점(Engine/Client): `ModuleManager`의 `LoadLibraryW`, `SaveGameManager`의 `MoveFileExW`, `CSharpScript`, `CrashHandler_Win32`, `Client/Source/Main.cpp`의 HWND와 `ERHIType::DirectX12` 고정, `Client/CMakeLists.txt`의 FMOD x64 DLL 복사(WIN32 조건 없음). `CMakePresets.json`의 실사용 프리셋은 모두 `windows-base`이며 vcpkg 절대 경로를 쓴다.
- Editor는 Windows 전용이며 비Windows 이식 대상이 아니다.

### 단계

설계: 데이터만 담은 `struct BuildTarget`(`Editor/Source/Build/Public/BuildTarget.h`)와 `constexpr` 표 1개. 가상 클래스와 레지스트리는 만들지 않는다. 필드 예: Id, 로캘 키, 프리셋, 빌드 폴더 접두사, 다중 구성 여부, 실행 파일 확장자, 모듈 확장자, 핵심 런타임 바이너리 목록, 셰이더 하위 폴더, RHI 종류, 추가 configure 인자.

| 단계 | 내용 | 완료 기준 |
|---|---|---|
| 1a | `ClientBuildJob`의 Windows 리터럴을 표로 치환 | 변경 전과 동일한 CMake 명령줄 로그 |
| 1b | `ClientPackage`의 `.dll`/`.exe`/마커를 표에서 읽음 | 내보낸 폴더의 파일 목록과 해시가 변경 전과 동일 |
| 1c | `ProjectDescriptor`에 플랫폼 인자 추가(기본 `Win64`) | 모듈 핫리로드와 Client 내보내기가 변경 전과 동일 |
| 2 | `BuildProfileWorkspace`에 `BuildPlatform`, `ShippingBuild` 저장, 패널 플랫폼 콤보 추가 | 재시작 후 복원, 옛 설정 파일도 로드. 로캘은 CSV만 수정 |
| 3 | Linux 엔진 이식(별도 트랙, 4번 RHI 이후) | Linux에서 `Client` 빌드와 실행 |
| 4 | Linux 항목 추가, `linux-client-release` 프리셋(`$env{VCPKG_ROOT}`) | Linux 패키지 실행 |
| 5 | macOS, Web은 표 항목 정의만 | 구현하지 않음 |

사용자 확인: 1a~1c는 Editor 빌드 후 `Client 빌드`/내보내기를 실행해 로그와 파일 해시를 변경 전과 비교한다.

### 위험과 결정

- 크로스 컴파일은 하지 않는다. 각 OS에서 네이티브로 빌드한다.
- 리플렉션 도구(`Projects/Reflection/dependencies/llvm-20.1.8`)의 Linux 지원은 미확인이며 Linux 이식의 최대 위험일 수 있다.
- Linux 실행 권한 비트와 패키지 형식(tar.gz 등)은 4단계에서 결정한다.
- 비Windows는 DX12 전용 기능(SSAO, 데칼, 자동노출)이 비활성이며, 기능 격차를 문서에 명시한다.

## 4. RHI 확장 (직접 구현 Vulkan)

### 현황 (정적 확인)

- 인터페이스: `Engine/Source/Render/RHI/Public/RHI.h`. Compute, Bindless, Raytracing, DynamicVB는 기본 `NotImplemented`/`INVALID`를 반환한다.
- `ERHIType`에 Vulkan, Metal, WebGPU가 있으나 `Renderer::Initialize`는 SDLGPU와 DirectX12만 생성한다.
- `VulkanRHI.h`는 전체가 주석이고 `VulkanRHI.cpp`는 include 한 줄, `MetalRHI.h`는 빈 파일이다.
- `SDLGPURHI`: 인스턴싱, 동적 정점 버퍼, 컴퓨트가 `NotImplemented`이며 `m_Capabilities`를 채우지 않는다. 그래서 스프라이트와 트레일이 조용히 건너뛰어진다.
- D3D12 전용 기능이 `GetRHIType()==DX12` 비교로 게이트되어 있다(SSAO, 데칼, 자동노출, 그래프 셰이더 프리뷰). `Capabilities`는 레이트레이싱과 Bindless에만 쓰인다.
- 바인딩 계약은 D3D12 루트 시그니처 모델(`space0~3`)이다. HLSL→SPIR-V는 `-fvk` 재매핑 없이 `space N → set N`이 된다. 직접 구현한 Vulkan은 이 규칙을 그대로 따를 수 있다.
- 헤드리스로 장치를 만드는 검사는 아직 없다. 기존 패턴은 `Engine/CMake/Checks.cmake`의 `add_executable` + `add_test`이다.

### 단계

| 단계 | 내용 | 완료 기준 |
|---|---|---|
| 2 | `RHICapabilities`에 실제 분기하는 항목만 추가(`SupportsInstancing`, `SupportsDynamicVertexBuffers`, `SupportsStorageTextures`, `SupportsTextureReadback`, `SupportsAdvancedDeferredPasses`). 렌더 기능 게이트의 `GetRHIType()==DX12` 비교를 `Capabilities`로 교체 | **검증 완료 (2026-12-18)** — `Engine`·`RHIConformanceCheck` 빌드 및 DX12 검증 통과 |
| 3 | `RHIConformanceCheck`: 숨김 Win32 창, 오프스크린 `RGBA32F` RT Clear와 삼각형 `Draw(3)` 후 픽셀 단언, 인스턴스 2개 `DrawInstanced(3, 2)` 단언, 미지원 기능은 `NotImplemented`를 돌려주는 계약 단언. 장치/컴파일러 부재 시 `SKIP_RETURN_CODE 77`로 SKIP | **검증 완료 (2026-12-18)** — RTX 4090 Debug Layer 환경에서 `RHIConformanceCheck` CTest 통과 (`SKIP_RETURN_CODE 77`) |
| 4a | `VulkanRHI` 최소: 인스턴스·디바이스·스왑체인, 버퍼·텍스처, SPIR-V 셰이더, 포워드 삼각형 | **검증 완료 (2026-12-18)** — `RHIConformanceCheck` (DX12) 및 `RHIConformanceCheck_Vulkan` (Vulkan 1.3 + Validation Layer) 통과 |
| 4b | 인스턴싱과 동적 정점 버퍼, 기본 씬 렌더 | **검증 완료 (2026-12-18)** — `RHIConformanceCheck` (DX12) · `RHIConformanceCheck_Vulkan` (Check 1~7) · `MaterialFeatureFlagsCheck` 통과 |
| 4c | 컴퓨트와 스토리지 바인딩(타일 컬링, 자동노출) | **검증 완료 (2026-12-18)** — `RHIConformanceCheck` (DX12) · `RHIConformanceCheck_Vulkan` (Check 1~9) 전체 통과 |
| 4d | (선택) descriptor indexing(Bindless), `VK_KHR_ray_query`(RTCS와 레이트레이싱 그림자) | **검증 완료 (2026-12-18)** — 12종 `*RTCS.hlsl` DXIL/SPIR-V 컴파일, `RHIConformanceCheck` (DX12) · `RHIConformanceCheck_Vulkan` (Vulkan 1.3 + Validation Layer, Check 1~11) · `MaterialFeatureFlagsCheck` 전체 통과 |
| 5 | 선택 경로 정리: `Editor_Macros.h`의 고정 매크로, `Application.cpp`의 무효 분기, Client의 HWND·DX12 하드코딩, 백엔드별 셰이더 경로 삼항 중복 통합 | **검증 완료 (2026-12-18)** — `Engine`·`Editor`·`Client`·`RHIConformanceCheck`(DX12/Vulkan)·`ClientStartupCheck` 빌드 및 전체 테스트 통과 |

SDL GPU는 이 계획에서 새로 투자하지 않는다. Metal은 SDL GPU를 쓸지 직접 구현할지 Linux 이후에 다시 결정한다. 이는 `BINDING_LAYOUT.md`의 SDL GPU 관련 서술과 문서상 불일치(`set=2` 서술 대 `-fvk` 없는 SPIR-V)를 해소하지 않는다. 문서 정리는 4a 착수 시점에 한다.

### 위험과 결정

- 직접 구현 Vulkan은 디스크립터, 장벽, 메모리 할당, 동기화를 모두 다루므로 학습 부담이 가장 크다. 4a의 범위를 삼각형 한 장으로 제한한다.
- 문서가 말하는 "Vulkan 백엔드"는 지금까지 SDL GPU의 Vulkan 드라이버를 가리켰다. 4a 착수 시 `ERHIType::Vulkan`의 의미를 문서에 정정한다.
- GPU가 없는 환경의 거짓 실패를 막기 위해 3단계에서 SKIP 처리가 필요하다.

## 5. Web (WebGPU)

### 현황 (정적 확인)

- `BuildProfilePanel`에 플랫폼 개념이 없다. Web 내보내기와 로컬 서버 실행도 없다.
- `Client/Web`은 `LANGUAGES NONE`의 정적 사이트(JS 프리뷰, Transform·Camera·큐브·구만 그림)이며 엔진 렌더링과 다르다. `../..`(엔진 저장소 루트)의 `Config/Project.json`을 읽으므로 외부 프로젝트 루트용 인자가 없다.
- Emscripten 구성에서 Engine은 정적 라이브러리이고 DirectX12, SDLGPU, Vulkan RHI와 Network, Lua 등을 제외한다. 루트 CMake는 Emscripten에서 `Client`, `GameModule`, 플러그인을 추가하지 않는다. 즉 Wasm Client 타깃이 없다.
- `ERHIType::WebGPU`와 WGSL 경로 선택은 있으나 `Platform/WebGPU` 구현은 없다.
- 셰이더: WGSL은 호스트에서 `BAMENGINE_BUILD_WGSL_SHADERS=ON`과 `TINT_EXECUTABLE`로 SPIR-V를 변환해 만든다. **Tint가 없으므로 현재 WGSL을 만들 수 없다.**
- 환경: `I:\BamtoliyaGithub\emsdk`에 `emcc.exe`, `emcmake.exe`, `Emscripten.cmake`, `emdawnwebgpu` 포트가 있다. 활성화 여부와 버전은 미확인이다.

### 단계

| 단계 | 내용 | 완료 기준 |
|---|---|---|
| W0 | 툴체인 준비. emsdk 활성화, Tint 확보(Dawn 빌드 등) 또는 Slang WGSL 직접 출력 PoC로 대체 | **검증 완료 (2026-12-19)** — `Tools/WebGPUProbe` 브라우저 WebGPU 삼각형 렌더 확인 |
| W1 | 패널 배관(Preview): `EClientPlatform`(또는 `BuildTarget`)에 Web 항목, `Web`일 때 `cmake -S Client/Web`으로 `site/`를 출력 폴더에 복사. `.exe` 표시와 `.exe` 이름 검증은 Windows일 때만 적용. `Client/Web/CMakeLists.txt`에 외부 프로젝트 루트 인자 추가 | **완료** (`web-preview` 타깃 및 외부 프로젝트 루트 인자 반영) |
| W2 | 툴체인 감지와 로컬 서버 UX: `EMSDK`/설정 경로의 `emcc` 존재, Tint/Slang·호스트 `ReflectionGenerator` 검사. 없으면 안내 문구와 비활성 버튼. "로컬 서버 시작" 버튼이 `localhost`로 서버를 열고 브라우저를 연다 | **검증 완료 (2026-12-19)** — Windows `Editor` 빌드, `Web (WebGPU Wasm)` 내보내기 및 `127.0.0.1:8765` 로컬 서버 브라우저 실행 확인 |
| W3 | Engine을 Emscripten 정적 라이브러리로 컴파일. 호스트 `ReflectionGenerator`를 먼저 빌드해 인자로 전달 | **검증 완료 (2026-12-19)** — `wasm-emscripten-release` `libEngine.a`(57.1 MB) 빌드 통과 |
| W4 | WebGPU RHI 최소: 디바이스, canvas surface, 버퍼·텍스처·샘플러, WGSL 셰이더, 파이프라인, draw. 컴퓨트·레이트레이싱·Deferred 제외 | **검증 완료 (2026-12-19)** — `WebGPURHI` 구현 및 `Tools/WebGPUCube` 브라우저 3D 큐브 렌더 확인 |
| W5 | Wasm Client 호스트(`Client/Source/Web/WebMain.cpp`), 에셋 전달(`--preload-file`), 입력 | **검증 완료 (2026-12-19)** — `Client.html`에서 `BuildSmokeTest.bamscene.json` 로드·렌더 및 WASD/마우스 조작 확인 (M1 달성) |
| W6 (경량 렌더러 검증) | `.bampak`과 fetch 스트리밍, Deferred/Shadow/Terrain/Foliage/Water/Sky 프로토타입 검증 | **W6-1~W6-7 브라우저 검증 완료 / W6-8 작성 완료 (2026-12-19)** — `.bamterrain` 로드, BC1~BC7 텍스처 전체 밉 체인 업로드(`WebGPUTexture.cpp`), MRT Deferred PBR, 2048 Shadow + 3x3 PCF, `TerrainUtility::GenerateFoliageInstances`/`CreateFoliageCardMesh` GPU 인스턴싱(`InstBatches=20, Instances=81557`), 14-step 3D 볼류메트릭 구름, `WaterBodyComponent`, `ParticleFluidVolumeComponent` 폭포 코어, `LocalFogVolume`/`FluidSmokeVolume` (`Client.html?v=12`, WebGPU 에러 0건 확인). 이후 수동 WGSL 복제 방식의 한계 확인으로 W7 공용 파이프라인 통합 트랙으로 전환 |
| W7-1 (셰이더 파이프라인) | HLSL `_WEBGPU_` 가드 + Slang → WGSL 자동 변환(`BuildWGSLShaders.py`, `b+0/t+16/s+48/u+64`) + `.bampak` WGSL 패키징 | **코드·정적 게이트 완료 (2026-12-19)** — `python Tools/BuildWGSLShaders.py --check-only` 비-RT HLSL **135/135 통과 (`FAIL=0`)**, 중복 바인딩·`@group(4+)`·`array<texture_*>` 0건. 실제 `.wgsl` 생성(`python Tools/BuildWGSLShaders.py`) 및 `Editor` 재빌드 대기 |
| W7-2 (`WebGPURHI` 풀 스펙) | `WebGPUShader` WGSL 바인딩 파서, `WebGPUTexture` 3D/Cube/Array/Depth/Storage 뷰, `WebGPUPipeline` Compute + 동적 `@group(0..3)` 레이아웃, `WebGPURHI` `Dispatch`/UAV/StorageBuffer/InstanceRing/DynamicVB/DepthSlice/BeginRenderPass/CopyTexture/Indirect | **코드 완료 / Emscripten 빌드 대기 (2026-12-19)** — 레거시 `@group(0)` 하위 호환 유지 |
| W7-3 (`ClientRenderPipeline` 웹 공용화) | `Client/CMakeLists.txt`에 `ClientRenderPipeline.cpp` 포함, `WebMain.cpp` 수동 렌더 루프 제거 후 PC 공용 `ClientRenderPipeline` + `TerrainSystem` + `PostProcessPipeline` 직접 구동 | **미착수 (후속 작업)** — Depth SRV(`texture_depth_2d` vs `texture_2d<f32>`), 6-MRT `maxColorAttachmentBytesPerSample`, `maxSampledTexturesPerShaderStage`(16→32 한도) 실브라우저 검증 필요 |
| W7-4 (Water·Underwater·PBF·FluidSmoke 1:1 패리티) | `waterSurfacePS`, `waterFoamHistoryCS`, `waterWakeCS`, `postProcessAtmospherePS`(수중 스넬 창·바닥 굴절·코스틱), `ParticleFluid`(PBF 입자/스플래쉬/화이트워터), `FluidSmoke`(3D 유체 연기) 활성화 | **미착수 (후속 작업)** — `RG16Float`/`R16Float` Compute Storage 텍스처의 WGSL `rgba16float` 승격 정합화(`textureStore` 타입 일치) 및 브라우저 실환경 대조 필요 |

### 후속 작업 체크리스트 (W7-3 ~ W7-4 재개 시)

1. **즉시 실행할 선행 검증 (W7-1/W7-2 마감 확인)**:
   - `python Tools/BuildWGSLShaders.py` 실행해 `Engine/Resources/Shader/bin/wgsl/*.wgsl` 135개 생성.
   - PC `Editor` 타깃 빌드(`ClientBuildJob.cpp`, `Shader.cpp` 반영) 후 `Editor.exe`에서 **Web (WebGPU Wasm) 빌드 및 내보내기** 실행 → 풀 스펙 `WebGPURHI` Emscripten 컴파일 및 `Engine.bampak` 내 135개 `.wgsl` 패키징 확인.
2. **W7-3 (`ClientRenderPipeline` 웹 공용 구동)에서 해결해야 할 핵심 항목**:
   - `Client/CMakeLists.txt` Emscripten 분기에 `ClientRenderPipeline.cpp` 연결 및 `WebMain.cpp`를 PC와 동일한 `Renderer` + `RenderPassManager` + `ClientRenderPipeline` 초기화/프레임 제출 경로로 전환.
   - 브라우저 Dawn/WebGPU 실검증 시 예상되는 WGSL 엄격성 보정:
     - **Uniformity analysis**: `gbufferPS` 등의 조건부 `discard` 이후 `textureSample` 호출이 Dawn에서 uniformity 오류를 내면 `SampleGrad(..., ddx, ddy)`로 통일.
     - **Depth 텍스처 샘플링**: `D32_FLOAT` 텍스처(`gDepth`, `gShadowDepth`, `gSceneDepth`, `gTranslucentDepth`)를 `textureSampleLevel` + filtering sampler로 읽는 HLSL 경로는 WebGPU에서 `UnfilterableFloat` + `NonFilteringSampler` 또는 `textureLoad` / `texture_depth_2d`로 정합화.
     - **Storage Texture 포맷**: `FluidSimulationManager` / `ParticleFluidSimulationManager`의 `R16G16_FLOAT`/`R16_FLOAT` `RWTexture`는 `WebGPUTexture`에서 `RGBA16Float`으로 승격되므로, 대응 WGSL의 `texture_storage_*<rg16float|r16float, write>` 선언과 `textureStore` 4채널 인자를 `BuildWGSLShaders.py` 또는 `_WEBGPU_` HLSL 분기로 일치시킴.
     - **Shader Graph 커스텀 머티리얼**: 프로젝트 내 Shader Graph 머티리얼(`.cso` 전용)도 WGSL 동반 발행하거나 `Shader.cpp` 내장 `.wgsl` 폴백 동작 확인.
3. **W7-4 (Water·Underwater·PBF Waterfall·FluidSmoke·UI 최종 대조)**:
   - `NatureValley.bamscene.json`의 `Shot_NV-Overview` 및 수중/폭포/연기 시점에서 PC Client와 1:1 캡처 비교(물속 바닥 텍스처·굴절·스넬 창·코스틱·착수 풀 거품·폭포 스플래쉬·3D 연기·3D 구름·동적 Sky IBL·CSM 그림자).
   - 브라우저별 `WGPULimits`(특히 `maxColorAttachmentBytesPerSample`, `maxSampledTexturesPerShaderStage`) 미달 시 안전한 퀄리티 다운그레이드 경로 추가.

### 위험과 결정

- W3과 W4가 엔진 작업의 대부분이다. W3의 서드파티 Wasm 포팅 여부가 일정을 크게 바꿀 수 있으므로 W1~W2로 패널 UX를 확정한 뒤 W3에서 가능성을 판정한다.
- pthread는 COOP/COEP 헤더가 필요해 서버와 배포가 복잡해진다. M1은 단일 스레드로 가고 `AsyncResourceLoader`에 동기 경로를 둔다(`std::thread`의 Emscripten 런타임 동작은 미검증).
- WebGPU adapter와 device는 비동기이나 현재 Client 시작은 블로킹 초기화다. 초기화를 콜백 단계로 쪼개고 Asyncify는 쓰지 않는 것을 추천한다. 판단을 바꿀 조건은 쪼개는 범위가 `ClientGameRuntime` 전체로 번질 때다.
- `emcmake`는 Windows에서 `.bat` 계열이라 직접 실행이 불안정할 수 있다. `cmake -DCMAKE_TOOLCHAIN_FILE=<EMSDK>/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake -G Ninja`를 `RunCMake`로 직접 호출하는 방식을 추천한다.
- 호스트 셰이더 빌드는 기존 Windows 빌드 폴더의 캐시를 바꾸므로 별도 폴더(`out/build/web-host`)를 쓴다.
- WebGPU는 보안 컨텍스트가 필요하다. 로컬 서버는 `localhost`로 연다.

## 6. Slang

### 현황 (정적 확인)

- HLSL 90개(전체 112개 파일, `.hlsli` 약 22개)가 `Engine/Resources/Shader/hlsl`에 있다. `glsl/` 33개는 어디서도 참조되지 않는 죽은 소스일 가능성이 있다(전수 확인은 못 함).
- 오프라인 빌드(`ShaderBuild.cmake`): DXIL은 `dxc`, SPIR-V는 `dxc -spirv`(`-fvk-*` 없음), WGSL은 SPIR-V를 `tint`로 변환. RTCS는 `cs_6_5` DXIL 전용.
- 런타임 컴파일(`ShaderCompiler.cpp`): `dxc.exe`와 `tint.exe`를 자식 프로세스로 실행한다. 캐시는 해시가 아니라 mtime 비교이며 컴파일러 종류·버전·옵션 변경을 감지하지 못한다.
- Slang은 소스에 없고 문서 3곳에만 언급된다. `ShaderToolchainEvaluation.md`의 `BAMENGINE_USE_SLANG` 옵션은 코드에 없다.
- 셰이더 그래프(`ShaderGraphCompiler.cpp`)는 HLSL 문자열 템플릿 emitter이며 머티리얼 cbuffer 패딩을 C++ 레이아웃에 맞춰 수동 삽입한다.

### 권고: 나중에 도입, 지금은 독립 PoC까지

`ShaderToolchainEvaluation.md`가 WebGPU 안정화 중 컴파일러 교체를 금지하고 있고 현행 경로가 동작 중이다. 다만 **Tint가 없는 상황**이므로 Slang이 WGSL을 직접 출력할 수 있다면 Tint 의존성을 없애는 실질 이득이 있다. 이 이득은 검증 전이다.

| 단계 | 내용 | 완료 기준 |
|---|---|---|
| S0 | `slangc` 설치본의 라이선스와 vcpkg 포트 유무 확인(미확인 항목) | **검증 완료 (2026-12-19)** — `Tools/Slang/bin/slangc.exe` (`2025.23.2`, Apache-2.0 WITH LLVM-exception, vcpkg `shader-slang`) |
| S1 | 저장소 밖 임시 폴더에서 CLI PoC. 대상: `fullscreenQuadVS`, `postprocess_tonemappingPS`, `lightingPS`(또는 `tiledLightCullingCS`)를 DXIL, SPIR-V, WGSL로. **WGSL 직접 출력 품질을 가장 먼저 본다.** 별도로 RTCS(RayQuery)도 시험 | **검증 완료 (2026-12-19)** — DXIL/SPIR-V 8/8 통과, 포워드 4종 WGSL 통과 (`Tools/Scripts/run_slang_poc.ps1`) |
| S2 | 바인딩 게이트: `space/register`를 그대로 유지하고 새 SPIR-V를 `ReflectSPIRV`로 덤프해 기존과 (set, binding, type, 크기)를 diff | **검증 완료 (2026-12-19)** — `-D __spirv__=1` 전달 시 8/8 완전 일치 |
| S3 | cbuffer 게이트: `MaterialConstants`와 `LightingPassData`(624B)의 오프셋·총 크기를 HLSL과 비교 | **검증 완료 (2026-12-19)** — 4/4 오프셋·총 크기 완전 일치 |
| S4 이후 | 엔진 통합(1개 셰이더), 빌드 통합, 이주 순서, 셰이더 그래프, 패키징 | **WGSL 오프라인 경로 통합 완료 (2026-12-19)** — `Tools/BuildWGSLShaders.py` 및 `Engine/CMake/ShaderBuild.cmake`에 Slang(`-D _WEBGPU_=1 -target wgsl`) + 바인딩 시프트 정규화 연동(135/135 정적 게이트 통과). DXIL/SPIR-V 컴파일러 교체는 기존 정책대로 보류 |

S4 이후의 상세(요지): `ShaderCompiler.cpp`에 `.slang` 분기와 `slangc` 탐색 추가, 캐시 키에 컴파일러 이름·버전·RHI·define·의존 파일 포함, 같은 이름의 `.hlsl`과 `.slang` 공존 금지, 후처리 PS부터 한 셰이더당 커밋 1개로 이주, 셰이더 그래프 emitter는 HLSL 출력 유지, Client는 사전 컴파일 산출물만 사용. `slangc` 설치는 DXC와 동일하게 개발자 설치와 캐시 변수(`SLANGC_COMPILER`)를 추천한다.

### 위험

- DXIL 서명과 `dxil.dll` 의존, SM6.5 RayQuery 지원은 일반 지식에 기반한 추정이다. S1에서 D3D12 PSO 생성까지 실측해야 한다.
- mtime 캐시는 Slang과 무관하게 이미 도구 교체에 취약하다.

## 7. 미검증·확인 필요 항목

- 위의 모든 현황은 정적 읽기 결과다. 빌드, CTest, 런타임 동작은 확인하지 않았다.
- Tint 확보 방법(Dawn 빌드 등)과 emsdk 활성화 여부, 버전.
- SDL3의 GPU API 지원 정도와 "SDL3에 WebGPU 백엔드가 없다"는 가정.
- 서드파티(Physics, 모델 로더, SDL3)의 Emscripten 포팅, vcpkg의 Emscripten 지원.
- `ReflectionGenerator`의 Linux 지원, FMOD의 Linux/macOS 대안.
- `DirectX12RHI`의 실제 루트 시그니처와 `BINDING_LAYOUT.md`의 대조.
- 90개 HLSL 중 SM6.0을 넘는 기능의 분포, `glsl/` 사용처 전수.

## 8. 갱신 규칙

각 단계를 마치면 `ImplementationLog.md`에 변경과 실제 검증 결과를 기록하고 이 문서의 단계 표에 상태를 반영한다. 사용자가 방향을 바꾸면 1절의 결정표를 먼저 갱신한다.
