# BamEngine `v0.1.0-alpha` Release Notes & Known Issues (Developer Preview)

- **릴리즈 등급**: `v0.1.0-alpha` (*Tier A · Developer Preview*, `ArchitectureQualityOverhaulPlan` §7.1 기준)
- **기준일**: 2026-12-23 (`main`)
- **문서 범위**: 바이너리/소스 프리뷰 사용자용 최소 사양, 3분 빠른 시작(Quickstart), 검증 완료 범위 vs `[Experimental]` 구분, 배포·라이선스 주의사항 및 알려진 제약(Known Issues).

> 릴리즈 준비 문서: 현재 소스/로컬 작업 트리 기준. 실제 릴리즈 태그·배포 및 패키지 위생 검증 성공은 별도 확인해야 한다.

## 1. 릴리즈 요약

`v0.1.0-alpha`는 대규모 아키텍처 개편(`Phase 0~4`), 모듈형 플러그인 인프라(`Phase P0~P4`), 애니메이션 타이밍 워프·커브 트랙(`Phase T1~T4`), 에디터·플러그인 실시간 MCP 조작 브리지(`Phase M0~M5`)를 통합한 첫 개발자 프리뷰 기준선입니다.

- **코어 & 동시성**: `enkiTS` 공용 `JobSystem`, 12B 값 타입 `EntityHandle`, 다중 `World` 격리(편집·PIE·3D 리소스 프리뷰·RL), 26개 모듈 전체 `.cpp`/헤더 순환 SCC `0`, `BinaryDDC`(LZ4+CRC32+BEVE) 및 타임슬라이싱 스트리밍.
- **렌더링 & 셰이더**: DirectX 12 + Vulkan 1.3 Explicit RHI 2.0(`RHICommandList`, Enhanced Barriers / Sync2, 전면 Bindless, `RGTransientHeapAllocator` 물리 힙 에일리어싱, `RenderThread`), Slang 단일 셰이더 툴체인(DXIL/SPIR-V/WGSL), Deferred PBR/IBL, DXR 그림자·반사, Probe GI, Volumetric Cloud/Fog/Fluid Smoke, GPU-Driven Foliage, 통합 수면·PBF 유체(`UnifiedWaterPipeline`), 자체 TSR / AMD FSR 2.4.0.
- **물리 & 게임플레이**: 3D **Jolt Physics 5.7.0** + 2D **Box2D v3**, KCC 경사로/계단 이동, 계층형 `GameplayTag`, `BamGameplay`(`SmartObject`, `GameplayAbility`, RPG 인벤토리/퀘스트, `DialogueRuntime`), FSM/BT AI 의사결정, 2D Lit Sprite / Tilemap.
- **에디터 & 라이브 AI 협업 (`Tools/MCP`)**: FreeType 고해상도 폰트·Per-Monitor DPI·한글 IME, Property-Diff 통합 Undo/Redo(10K 엔티티 p95 `< 1.0ms`), 5대 패널 순수 C++ ViewModel, `PluginHost` 멀티모듈(Runtime+Editor) 및 C ABI(`BamGetPluginV2`, `BamPlugin_GetBridgeApiV1`), 정적 59종 + 동적 승격 29종(**총 88종**, 특정 활성 플러그인 검증 구성) 실시간 MCP 도구.
- **독립 Client 패키징**: 의존성 기반 선택적 스테이징, 증분 하드링크 재사용, 2-팩 `.bampak`, `LICENSE`/`THIRD_PARTY_NOTICES.txt` 자동 동봉 및 `.pdb`·Editor DLL·개인 절대 경로(`I:\...`) 혼입 차단 게이트(`ClientPackageHygiene`).

## 2. 시스템 요구 사양 (Windows x64)

| 구분 | 최소 사양 (Minimum) | 권장 사양 (Recommended) |
| :--- | :--- | :--- |
| **OS** | Windows 10 64-bit (22H2 이상, DirectX 12 Agility / Enhanced Barriers 지원) | Windows 11 64-bit (23H2 이상) |
| **GPU** | DirectX 12 Feature Level 12_1 + Shader Model 6.6 (Bindless 지원, VRAM 6 GB+) | NVIDIA RTX 3060 / AMD RX 6700 XT 이상 (DXR 1.1 Tier, VRAM 8~12 GB+) |
| **CPU / RAM** | 6코어 x64 CPU / 16 GB RAM | 8코어+ x64 CPU / 32 GB RAM |
| **소스 빌드 도구** | Visual Studio 2026 (MSVC x64), CMake 3.24+, Ninja, vcpkg, Python 3.10+, LLVM/Clang 20.1.8, Vulkan SDK, 로컬 FMOD SDK | 동일 + SSD 여유 공간 40 GB 이상 |

## 3. 3분 빠른 시작 (Binary Preview OOBE)

1. 배포 압축 파일을 한글·공백 경로를 포함한 임의의 로컬 폴더에 압축 해제합니다 (`LICENSE`, `THIRD_PARTY_NOTICES.txt` 동봉 확인).
2. `Editor.exe`를 실행하고 **Project Hub**에서 샘플 프로젝트(`DemoProject` 등)를 열거나 4종 게임 템플릿으로 새 프로젝트를 생성합니다.
3. 상단 툴바 **Play (`F5`)**로 PIE 실행을 확인하고 `Esc` 또는 **Stop**으로 편집 모드로 복귀합니다.
4. `파일 > 빌드 및 패키징…`에서 출력 폴더를 지정해 독립 Windows `Client` 패키지를 내보내고, 외부 폴더에서 단독 실행을 확인합니다.

소스 빌드 환경 구성은 [한국어 시작하기](UserGuide/GettingStarted.md) 및 [English Getting Started](UserGuide/GettingStarted.en.md)를 참고하세요.

## 4. 기능 성숙도 및 `[Experimental]` 구분

`v0.1.0-alpha`에서는 저장 포맷(`SchemaVersion`)과 플러그인/C++ API가 `v0.5 Beta` 고정 전까지 변경될 수 있으며, 아래 기능은 **`[Experimental]`**로 분류됩니다.

| 기능 영역 | 현재 성숙도 | 비고 및 제약 |
| :--- | :--- | :--- |
| Windows DirectX 12 RHI & Editor 제작 흐름 | **Alpha Core (주력 검증)** | 씬·프리팹·타임라인·이펙트·애니메이터·PIE·Windows Client 패키징 주력 경로 |
| Vulkan 1.3 Explicit RHI 2.0 | **Preview (벤치마크 검증)** | Windows DX12 대비 동등성 벤치마크 확인; 다중 GPU 벤더·Linux 네이티브 실행은 미검증 |
| `BamAvatar` (`.vrm`, VMC/iFacialMocap, Mic LipSync, 2D Deformer, Spout2) | **`[Experimental]`** | 로컬 웹캠(`mediapipe_vmc_bridge.py`) 및 내장 `D3D11On12` Spout2 송출 동작 확인; 외부 리깅/웨이트 제작 도구는 미포함 |
| AI 강화학습 (`Track A`: Jolt PD Motor, MLP/ONNX Policy, Gymnasium) | **`[Experimental]`** | 단위 환경 학습·추론 검증 완료; 대규모 병렬 장기 학습 안정화 진행 중 |
| 네트워크 리플리케이션 & 신뢰성 UDP RPC | **`[Experimental]`** | 루프백(`NetworkRpcCheck`) 검증 완료; 실전 다중 프로세스·WAN/NAT 환경 미검증 |
| Meshlet/VisBuffer · VSM · ReSTIR GI · LWC/World Partition (`Phase 4`) | **`[Experimental]`** | 코어 패스 및 CTest 통과; 초대형 오픈월드(50km / 100만+ 삼각형) 실환경 튜닝 진행 중 |
| SDL GPU / Web (`WebGPU` Preview) | **`[Experimental]` (호환 계층)** | 정적 씬 Web 프리뷰 배관만 제공; 전체 Wasm Client 및 Compute/Bindless 동등성 미지원 |

## 5. 알려진 이슈 및 주의사항 (Known Issues)

1. **소스 빌드 로컬 경로 오버라이드 (`CMakePresets.json`)**:
   - 저장소의 기본 `CMakePresets.json`은 개발 기준 경로(`I:/vcpkg/...`)를 참조합니다. 다른 머신에서 소스 빌드할 때는 추적 파일을 수정해 커밋하지 말고 `.gitignore`에 제외된 **`CMakeUserPresets.json`**(또는 CLI `-DCMAKE_TOOLCHAIN_FILE=...`)으로 로컬 경로를 오버라이드하세요.
2. **FMOD 오디오 바이너리 재배포 제약**:
   - FMOD SDK 라이브러리(`fmod.dll`, `fmodL.dll`, `fmod_vc.lib`)는 라이선스 정책상 Git 저장소에 포함되지 않습니다. 패키징된 게임을 제3자에게 공개·상업 배포할 경우 Firelight Technologies의 FMOD 라이선스 등록 및 크레딧 표기 의무를 별도로 준수해야 합니다(`LICENSE` 및 `THIRD_PARTY_NOTICES.txt` 참조).
3. **간헐적 야외 조명 점멸 조사 도구 (`r.LightingDebug`)**:
   - `03_NatureAndWater` 등 일부 복합 조명·수면 장면에서 간헐적 그림자/노출 변동을 진단하기 위해 개발자 콘솔 `r.LightingDebug 0~26`가 포함되어 있습니다([RenderingFlickerDiagnostics.md](Testing/RenderingFlickerDiagnostics.md)).
4. **Qt 에디터 하이브리드 경로 보류**:
   - `BAM_ENABLE_QT_EDITOR`는 DX12 리사이즈 동기화 이슈로 기본 `OFF` 보류 상태이며([QtEditorMigrationPlan.md](Plans/Editor/QtEditorMigrationPlan.md)), 공식 에디터 UI는 FreeType·DPI·ViewModel 기반 Dear ImGui 경로입니다.
