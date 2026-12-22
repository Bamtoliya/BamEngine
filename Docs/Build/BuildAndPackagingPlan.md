# 다음 목표: Client 실행 설정과 빌드·패키징

- 작성일: 2026-10-24 (최종 갱신: 2026-12-05)
- 상태: Editor의 Windows x64 Release 빌드 및 폴더 내보내기에 의존성 기반 선택적 패키징(기본 활성화), 2-팩(.bampak) 패키징, `BuildTarget` 표 치환 및 플랫폼/Shipping 영속화, 불변 리소스 증분 스테이징(하드링크 재사용), `Web (Preview)` 패널 내보내기 배관을 연결했다. 저장소 밖 실행과 Editor·Client 렌더링 일치, 증분 스테이징·Web Preview 실환경 동작은 사용자 검증 대기 상태다.
- 렌더링 공유 후속 설계: [Render Pipeline Profile](../Plans/Rendering/RenderPipelineProfilePlan.md)
- WebGPU 진행 상태: `Client/Web`에는 저장된 씬을 읽는 독립 프리뷰가 있다. Client의 공유 실행 계층을 플랫폼 호스트에서 분리했지만, 실제 Wasm Client·WebGPU 렌더링과 Editor 내보내기는 후속 범위다.
- 관련 지침: [EngineEditorClientGuidelines.md](../Guidelines/EngineEditorClientGuidelines.md)의 3절, 12절, 13절
- 직렬화 지침: [ReflectionArchiveGuidelines.md](../Guidelines/ReflectionArchiveGuidelines.md)
- 분류·이관 기준: [SourceOrganizationGuidelines.md](../Guidelines/SourceOrganizationGuidelines.md)
- 통합 우선순위: [DevelopmentPriorities.md](../Plans/Roadmap/DevelopmentPriorities.md)의 P2-E
- 최신 대조: [2026-11-14 점검](../History/Audits/CodeDocumentationAudit-2026-11-14.md) B01~B05 (이전 점검: [2026-11-06 점검](../History/Audits/CodeDocumentationAudit-2026-11-06.md) A01·A02·A08·A10). 이번 갱신에서 새 빌드·실행·패키징은 하지 않았다.

## 1. 진행 결정

2026-10-24에는 Client 시작 씬·빌드·패키징을 함께 보류했다.
2026-11-02 현재 코드는 실행 루트 탐색과 `StartupScenePath` 연결을 이미 포함하므로 그 부분은 구현 반영 상태로 갱신한다.
2026-11-13 기준 Editor 패널에 Windows Release 빌드와 폴더 내보내기가 연결됐다.
Client 시작 매니페스트 연결, 참조 기반 최소 에셋 수집과 저장소 밖 실행 검증이 남아 있다.
후속 작업에서는 제작 UI와 공용 로딩/변환 처리를 구분하고, Client에 Editor 의존성을 추가하지 않는다.

2026-11-02 우선순위 조정에서는 **삭제 범위 보호(F03)**와 **기존 Client의 설정 실패 보고(F05 일부)**를 작은 안정화 작업으로 분리한다.
바이너리/설정/참조 수집(F04), 매니페스트·에셋 루트·배포 렌더 경로와 Cook/Stage/Package는 배포 재개 경로에서 진행한다.
전체 배포 완료를 다른 제작·렌더링·애니메이션 작업의 공통 선행 조건으로 두지 않는다.
2026-11-06 사용자 결정에 따라 A01·A02의 출력 안전성과 A08의 Client 설정 정책을 포함한 Client 실행·배포 작업은 빌드·패키징 단계에서 함께 진행한다. 통합 작업 순서는 [DevelopmentPriorities.md 11절](../Plans/Roadmap/DevelopmentPriorities.md)을 따른다.

이 문서는 코드 반영 범위와 남은 개발 목표를 함께 기록한다. 1~2단계 전체나 배포 검증 완료를 의미하지 않는다.
현재 에디터 설정 저장·복원 작업과 Client 배포 작업의 범위를 구분한다.

## 2. 현재 코드에서 확인한 상태

- `Engine/Source/Core/Config/Public/Config.h`에 공용 `ProjectSettings`가 있다.
  `SchemaVersion`, `ProjectName`, `AssetDirectory`, `EngineResourceDirectory`, `StartupManifestPath`, `StartupScenePath`, `ShaderSourceDirectory`를 가진다.
- `Config/Project.json`의 `StartupScenePath`는 `Scenes/RaytracingScene.bamscene.json`이며, 내보내기 시 선택한 씬의 에셋 루트 상대 경로를 배포본에 기록한다.
- Editor는 `ConfigManager`로 프로젝트 설정을 읽고 `StartupManifestPath`를 시작 리소스 로드에 사용한다.
- 새 프로젝트는 `Engine://Config/Startup/StartupManifest.json`을 기본값으로 사용한다. 엔진이 공용 매니페스트와 하위 목록을 제공하므로 프로젝트마다 복사할 필요가 없다. Editor, Client 및 패키저는 공용 로더에서 같은 파일을 확인한다.
- 기존 `Config/Startup/StartupManifest.json` 설정은 프로젝트 루트에서 먼저 찾고, 없으면 Assets 아래의 기존 매니페스트와 엔진 기본 매니페스트를 순서대로 확인한다. 명시적인 프로젝트 전용 매니페스트는 `Project://Config/Startup/...`로 지정해 Assets에 저장한다. 해당 파일이나 참조 리소스가 누락되면 오류를 보고한다.
- Client는 실행 파일 위치와 프로젝트 마커로 루트를 찾고 Runtime/PlatformPath에 주입한다.
- `LoadProjectSettings()`가 설정을 읽고 `LoadStartupScene()`이 지정한 씬을 선택한다. 빈 `StartupScenePath`는 `InvalidArgument`로 실패하며 기본 씬으로 폴백하지 않는다.
- 설정 로드 결과·스키마 버전을 검사한다. 개발 실행에서 `NotFound`는 경고 후 기본값을 사용하지만 `.bam-client-package` 마커가 있으면 `Config/Project.json` 누락으로 실패한다. Runtime을 만들기 전에 설정을 읽어 리소스 루트를 전달한다.
- Client는 프로필 경로를 지정하면 Deferred 타깃, 조명, 씬 후처리, UI와 백버퍼 출력 패스를 구성한다. 빈 경로는 기존 단일 Forward 패스를 사용한다. [렌더 프로필 수동 검증](../Plans/Rendering/RenderPipelineProfilePlan.md#3단계-수동-검증)
  Editor의 디퍼드·조명·HDR/후처리와 동등한 렌더링 경로는 아니다.
- `Client/CMakeLists.txt`의 Visual Studio 디버거 작업 디렉터리는 소스 루트다. 해당 타깃에 과거 `BAMENGINE_PROJECT_ROOT` 정의는 없다.
- `StartupResourceLoader`는 Engine Resource의 공용 로더이며 Editor와 Client가 공유한다. 매니페스트 카테고리·설정 JSON·직접 참조 리소스를 검증하고 `Compute` 셰이더 타입을 지원하며 알 수 없는 타입은 실패한다.
- `Editor/Source/Build/Private/ClientPackage.cpp`는 에디터 내장 Windows Release 패키징 공식 경로로 `Assets/`·`Engine/Resources/` 분리 구조, `.bam-client-package` 마커, Render Pipeline Profile 및 `StartupResourceLoader::CollectPipelineFiles()` 검증, 스테이징·백업·원자적 게시와 `[Package inventory]` 비교 로그를 수행한다.
- 반면 `Tools/Scripts/PackageClient.ps1`은 공식 경로가 아닌 **로컬 개발용 CLI 스테이징 보조 스크립트**로 구분하며, 2026-11-14 `B05` 보강을 통해 구형 `Resources/` 복사를 제거하고 현행 `Engine/Resources` + `Assets` + `.bam-client-package` 구조로 동기화했다. 또한 `out/package/<하위폴더>` 전용 제한, `Client`/`Assets`/`Utility`/`ThirdParty` 등 핵심 폴더 차단, 리파스 포인트 거부, `.staging` 선행 작성 후 교체를 반영했고 경로 차단 가드 4건(`.`, `Client`, `Assets`, `Utility`)의 예외 차단을 확인했다(정상 스테이징·외부 실행 검증은 별도 확인 대상).

기존 ImplementationLog에는 다른 CWD에서 Client 초기화·지오메트리 표시를 확인한 기록이 있다.
이번 갱신은 소스와 기존 로그의 대조이며 해당 실행이나 저장소 밖 배포를 새로 검증한 결과가 아니다.

### 로컬 워크트리의 Windows Ninja 빌드 준비

새 워크트리에는 Git이 제외하는 SDK 바이너리가 복사되지 않는다. vcpkg 설치 완료와 CMake 구성 성공만으로 빌드 준비가 끝난 것은 아니다.

- `ThirdParty/FMOD/inc`와 같은 버전의 SDK에서 `ThirdParty/FMOD/lib/x64/`에 `fmodL_vc.lib`, `fmodL.dll`(Debug), `fmod_vc.lib`, `fmod.dll`(Release)을 준비한다. 기존 체크아웃에서 가져올 때도 헤더 버전을 대조한다. `.lib`·`.dll`은 `.gitignore` 제외 대상이므로 로컬에만 배치한다.
- Ninja의 `cl.exe` 사용에는 x64 MSVC 개발 환경이 필요하다. 일반 PowerShell에서는 아래처럼 초기화한다. Visual Studio 설치 경로는 실제 설치 위치에 맞춘다.

```powershell
& 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\Launch-VsDevShell.ps1' -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
Get-Command cl.exe
```

- `Projects/Reflection/dependencies/`도 Git 제외 대상이다. LLVM SDK를 별도로 준비하거나, 구성 시 기존 SDK의 `LLVM_DIR`, `Clang_DIR`, `REFLECTION_CLANG_RESOURCE_DIR`를 명시한다. 경로 준비 기준은 [Reflection·Archive 빌드 안내](ReflectionArchiveBuild.md#환경과-경로-준비)를 따른다.
- 구성 성공 후 필요한 타깃을 빌드하고, 빌드 성공을 확인한 뒤 CTest를 실행한다. 콘텐츠 브라우저 참조 검사의 예시는 다음과 같다.
- `AssetReferenceCheck`는 Editor의 Unity/PCH 없이 참조 구현을 별도 컴파일한다. 로그는 직접 포함한 `Logger.h`의 `BAM_LOG`를 사용하며 `Editor_Macros.h`의 간접 포함에 의존하지 않는다. MSVC의 C++ 예외 옵션 `/EHsc`는 `Engine`의 PUBLIC 사용 요구사항으로 선언한다. Engine 공개 헤더가 EnTT를 노출하므로 Engine·Editor·TextureConverter·Client·검사 및 Engine에 링크하는 모듈이 같은 예외 구성을 사용해야 한다. 타깃별로만 적용하면 `entt.noexcept`의 `try`/`if(true)` 차이로 LNK2038이 발생한다. 변경 후에는 같은 빌드 명령으로 Engine과 의존 타깃을 함께 다시 빌드한다.

```powershell
cmake --build --preset x64-ninja-debug --target Editor AssetReferenceCheck
if ($LASTEXITCODE -ne 0) { throw 'Editor / AssetReferenceCheck build failed' }
ctest --test-dir out/build/x64-ninja-debug --output-on-failure --no-tests=error -R '^AssetReferenceCheck$'
```

`AssetReferenceCheck (Not Run)`과 실행 파일 누락은 테스트 본문 실패와 구분한다. 2026-11-18에는 CMake 구성이 성공했지만 FMOD import library 누락으로 Ninja가 중단되어 이 결과가 발생했다. 누락된 4개 파일을 기존 체크아웃에서 복구하고 SHA-256 일치를 확인했다. 복구 후 빌드·CTest 통과 여부는 사용자 재실행으로 확인해야 한다.

## 3. 완료 목표

Editor에서 제작하고 저장한 프로젝트를 배포 폴더로 구성하고,
개발 저장소와 Editor 없이 Client에서 실행할 수 있게 한다.

- 배포된 프로젝트 설정으로 시작 씬과 시작 리소스를 선택한다.
- 실행 위치와 데이터 기준 경로를 명시하고, 임의의 현재 작업 디렉터리에 의존하지 않는다.
- 실행에 필요한 DLL, 프로젝트 모듈과 리소스를 포함한다.
- 누락된 설정·파일·의존성은 원인을 식별할 수 있는 로그와 실패 결과로 전달한다.
- Editor의 `파일 > 빌드 및 패키징…` 패널에서 설정, 실행, 결과 확인과 내보내기를 진행한다.

## 4. 구현 순서

### 선행 안전성 보완 (2026-11-06)

- 빌드·패키징 단계가 시작되면 A01/A02를 먼저 처리한다. 출력은 관리 영역의 전용 하위 폴더로 제한하고 실제 경로·입력 겹침을 검증한다.
- 모든 필수 바이너리·설정을 기존 출력 삭제 전에 검사한다. 지원되는 디렉터리 생성 API로 staging을 만든 뒤 성공한 결과만 교체한다.
- 경로 거부 검사는 삭제 없이 수행하며 소스 경로를 실제 재귀 삭제하는 테스트를 하지 않는다.
- A08 정책은 개발 실행의 기본값 폴백과 패키지 마커가 있는 실행의 설정 누락 실패로 반영했다. 실제 배포 실행 검증은 남아 있다.

### 1단계: 실행 경로와 설정 계약 — 누락·빈 시작 경로 정책 반영 / 실행 검증 대기

- 실행 파일, 프로젝트 루트, 설정, 리소스와 로그의 기준 경로를 정한다.
- 실행 파일 위치를 배포 루트의 기본 후보로 검토하고, 개발 실행과 배포 실행의 차이를 명시한다.
- `Config/Project.json`의 배치 위치와 경로 해석 규칙을 정한다.
- 시작 씬의 빈 값은 실패하고 잘못된 스키마 버전은 거부한다. 패키지 마커가 있는 실행에서 `Project.json`이 누락되면 실패한다. 실행 확인과 추가 경로 경계 검증은 남아 있다.
- 에디터 작업 복원용 `LastScenePath`와 배포 실행용 `StartupScenePath`의 용도를 구분한다.

### 2단계: Client 시작 흐름 연결 — 공용 시작 매니페스트 연결 / 실행 검증 대기

- ReflectionRegistry가 준비된 뒤 기존 `ConfigManager`로 `ProjectSettings`를 읽는다.
- 설정 기반 씬 선택과 빈 시작 씬 실패를 반영했다.
- Engine Resource의 공용 로더를 Client 초기화에 연결해 `StartupManifestPath`의 리소스를 씬 로드 전에 프리로드한다. Editor의 임포트 UI나 편집 상태를 Client 의존성으로 가져오지 않는다.
- Editor와 Client가 같은 매니페스트 해석을 사용한다. 패키저는 Windows D3D12 기준으로 카테고리 설정과 직접 참조 리소스를 검증하고 staging 및 인벤토리에 포함한다.
- 설정 파싱·경로 검증·리소스 초기화·씬 복원 실패를 구분해 보고한다.

### 3단계: Build와 Cook

- **Shipping 빌드 선택(2026-11-29)**: 빌드 프로필의 `Shipping으로 빌드`가 켜져 있으면 `BAMENGINE_SHIPPING=ON`, `BAMENGINE_BUILD_REFLECTION_CHECK=OFF`로 별도 `x64-client-shipping` 폴더에 빌드하고, 프로젝트 모듈은 `Shipping` 역할(`Build/Shipping/Release`, `Binaries/Win64/Shipping/Release`)로 빌드·패키징한다. 꺼져 있으면 기존 `Client` 역할이다. 선택값은 세션 한정이며 `BuildProfileWorkspace`에 저장하지 않는다.
- `BuildProfilePanel`의 `Client 빌드`가 기존 CMake `x64-release` 프리셋을 사용해 별도 `x64-client-release` 폴더에서 Editor 지원을 끈 Windows Release Client와 GameModule을 빌드한다. 패널은 완료 로그를 표시하고 복사할 수 있게 한다.
- 백그라운드 빌드 실행기(`ClientBuildJob`)는 Windows 시스템 스레드 풀 상주로 인한 CRT 메모리 누수 오탐지를 방지하기 위해 `std::async` 대신 명시적인 `std::thread`와 `join()`을 사용하고, `OutputCallback`을 통해 빌드 진행 로그를 UI로 실시간 스트리밍한다. ([EngineEditorClientGuidelines.md](../Guidelines/EngineEditorClientGuidelines.md) 20절 참고)
- `ClientBuildJob.cpp`는 Win32 문자 변환에 `windows.h`, 스레드 TLS 정리에 `SDL3/SDL_thread.h`를 직접 포함한다. Unity 묶음 첫 파일이 되면 다른 구현의 include가 먼저 공급되지 않으므로 해당 선언을 간접 포함에 의존하지 않는다. 사용자 빌드에서 확인된 누락을 수정했으며 수정 후 재빌드·CTest는 재실행 전이다.
- 시작 씬, 내보낼 상위 폴더, 패키지 폴더 이름과 프로그램 이름은 Editor Workspace에 저장한다. `현재 씬 사용`은 편집 모드에서 저장된 현재 씬을 선택한다.
- 선택한 시작 씬의 저장된 JSON 참조 검사는 패널에서 수행한다. 빌드가 생성하는 셰이더와 배포 대상 참조는 산출물을 기준으로 확인한다.
- `AnimatorComponent.controllerPath`와 컨트롤러 문서에 들어 있는 클립 참조를 같은 검사에서 따라간다. Runtime과 패키저는 동일한 컨트롤러 경로 해석을 사용한다.
- 실행에 필요한 셰이더와 에셋의 변환 결과를 확인한다.
- 비주얼 스크립트 그래프의 최적화 포장(바이너리 바이트코드 Baking 및 C++ Nativization, [VisualScriptingBlueprintPlan.md](../Plans/Graph/VisualScriptingBlueprintPlan.md) 참고) 대상을 구분한다.
- 원본 에셋과 실행용 데이터의 포함 기준을 정한다.
- 자동 참조 수집만으로 찾기 어려운 동적 로드 에셋은 명시적으로 포함할 방법을 마련한다.

### 4단계: Stage와 Package

같은 저장 씬을 PIE와 Windows 배포본에서 비교하는 절차와 첫 PIE 지연 계측은 [PIE·Windows Client 흐름 개선 계획](../Plans/Editor/PIEWindowsClientWorkflowPlan.md)을 따른다.

- `빌드 및 내보내기`는 Windows x64 Release 빌드 성공 후 사용자가 정한 폴더를 게시한다. 기본값은 `BamEngine-Windows-x64`와 `Client.exe`다. 프로그램 이름에는 확장자를 붙이지 않으며 같은 값을 배포 설정의 `WindowTitle`에 기록한다. 패널에서 최종 실행 파일 경로를 확인하고 성공 후 배포 폴더를 열 수 있다.
- 기존 BamEngine Client 폴더에는 전체 경로를 보여주는 **취소 / 덮어쓰기** 확인을 표시한다. 스테이징 검증이 끝나면 승인 시점의 폴더가 그대로인지 확인한 뒤 이전 패키지를 형제 백업 폴더로 옮기고 새 패키지를 게시한다. 게시 실패 시 복원하며, 복원 실패 또는 성공 후 이전 패키지의 위치는 로그에 남긴다. 기존 배포본은 백업에 보관한다.
- 대상이 일반 폴더가 아니거나 프로젝트 루트 또는 에셋·엔진 리소스·빌드 입력과 겹치면 내보내기를 거부한다. 이 기능이 만든 패키지는 `.bam-client-package` 마커로, 이전 기본 패키지는 `Client.exe`, `Engine.dll`, `Config/Project.json` 조합으로 식별한다.
- 첫 폴더 출력은 현재 Windows Client의 알려진 실행 바이너리, 검사로 확인한 파일 및 두 리소스 루트의 런타임 파일 형식을 보존한다. 배포본 `Config/Project.json`에 선택한 씬을 기록한다. 바이너리 참조 분석, 최소 에셋 수집과 실제 독립 실행은 후속 검증 항목이다.
- 전용 출력 폴더에 실행 파일, Engine DLL, 필요한 런타임 DLL과 프로젝트 모듈을 수집한다.
- 대용량 런타임 리소스 복사(`CopyRuntimeResources`)는 PPL 동시성 런타임 스레드 풀 상주로 인한 CRT 누수 오탐지를 방지하기 위해 `std::execution::par` 대신 명시적인 `std::thread` 워커 배치와 동기식 `join()`을 적용한다. ([EngineEditorClientGuidelines.md](../Guidelines/EngineEditorClientGuidelines.md) 20절 참고)
- [ResourceAndAssetSeparationPlan.md](../Plans/Resource/ResourceAndAssetSeparationPlan.md)의 원칙에 따라, 런타임 필수 엔진 빌트인 리소스(`Engine/Resources/`)와 시작 씬이 참조하는 프로젝트 애셋(`Assets/`)을 분리 수집한다.
- 프로젝트 설정, 시작 씬, 시작 매니페스트와 실행 리소스를 경로 규칙에 맞게 배치한다.
- 현재 패키저는 시작 매니페스트의 설정·직접 리소스 파일을 검증하고, 전체 런타임 리소스 스캔에서 빠진 파일도 명시적으로 staging한다. 선택적 수집은 아직 적용하지 않았다.
- 빌드 패널의 **추가 씬**과 **추가 에셋**은 에디터 작업공간에 `Project://` URI로 저장한다. 추가 씬의 검사 가능한 의존성과 적용되는 Gameplay 입력 계약을 함께 확인한다. 추가 에셋은 런타임에서 이름으로 로드하는 파일 등에 사용하며, 패키저는 해당 파일을 원래 프로젝트 상대 경로에 배치하고 포함 이유를 출력한다. 패키지의 시작 씬은 기존 시작 씬 선택에서 결정한다. 폴더 내보내기는 전체 런타임 리소스 스캔과 명시적 포함을 함께 사용한다.
- 2026-11-22 사용자는 추가 씬과 추가 에셋 내보내기를 확인했다. 공통 시작 화면의 최종 디자인은 정식 배포 전에 교체한다. [Windows Client 시작 화면](../Plans/Editor/PIEWindowsClientWorkflowPlan.md#windows-client-첫-화면)
- Editor 개인 설정, `.bam/User` 작업 상태, 에디터 전용 리소스(`Editor.csv`, 에디터 아이콘/셰이더 등), 미사용 원본 테스트 파일(`.zip`, `.blend`) 및 개발 로그는 배포 대상에서 제외한다.
- 첫 완료 목표는 실행 가능한 배포 폴더로 삼는다. 압축 배포나 설치 프로그램은 이후 범위로 둔다.

### 5단계: 선택적 쿠킹과 증분 스테이징

선택 수집 이후의 타입별 바이너리화, 데이터 팩 작성, Client 마운트와 검증은 [Client 리소스 쿠킹·바이너리화·팩 배포 계획](ClientAssetCookingAndPackingPlan.md)을 따른다.

**상태:** 2026-11-24 의존성 기반 선택적 패키징(`OnlyReferencedAssets = true` 기본 활성화)이 `ClientPackage`와 `BuildProfilePanel`에 반영되었다. `AssetReferenceValidator::ValidateBuildScene`의 재귀 탐색이 지형 `.bamterrain`, 머티리얼 셰이더 그래프(`.bamgraph`/`.bamgraph.json`), 셰이더 바이너리(DXIL/SPIR-V/WGSL)로 확장되었으며, `BuildProfilePanel`에서 체크박스로 제어된다. 전체 폴더 스캔 대비 미참조 에셋은 배포본에서 제외되며, 인벤토리 로그에 수집 정책 및 제외 통계가 기록된다. [패키저](../Editor/Source/Build/Private/ClientPackage.cpp) · [참조 검사](../Editor/Source/AssetManager/Private/AssetReferenceValidator.cpp)

#### 5.1 배포에 필요한 항목 수집

- **시작점:** 시작 씬, `AdditionalScenes`, `AdditionalAssets`, `StartupResourceLoader` 매니페스트 및 파이프라인 의존성, `RenderPipelineProfile` 및 필수 렌더 리소스, 엔진/프로젝트 로캘 카탈로그, 엔진 런타임 필수/폴백 리소스(`TerrainMaterial.bammat.json`, 런타임 DXIL `.cso` 등)를 수집 목록의 시작점으로 삼는다.
- 코드에서 동적으로 로드하는 공용 에셋은 프로젝트 `Config/Project.json`의 `Settings.RuntimeAssets` 배열에 `Project://` 또는 `Mount://` URI를 등록한다. 모든 패키지 프로필에 적용된다. 특정 프로필에만 필요한 에셋은 Additional Assets에 지정한다. 패키저는 두 목록의 머티리얼, 그래프 등에서 직렬화된 셰이더·텍스처 참조까지 수집하고, 누락된 대상이 있으면 출처를 로그에 남겨 실패한다.
- **프로젝트 애셋:** `ValidateBuildScene`이 씬 → 프리팹 → 컴포넌트 → 메시·머티리얼·텍스처·스프라이트·타일맵·VFX·오디오·지형 데이터(`.bamterrain`), 머티리얼 → 셰이더 그래프(`.bamgraph`), 셰이더 → 바이너리, Animator → 컨트롤러·클립, ActionTimeline → 모델·사운드·VFX를 재귀 순회하여 중복 없이 수집한다.
- **엔진 리소스:** Client 시작에 필요한 최소 리소스(Deferred/Forward 파이프라인 필수 셰이더, 기본 머티리얼·텍스처, 폰트, 로캘 JSON)를 선택 수집하며, 에디터 전용 리소스 및 미참조 파일은 제외한다.
- **누락과 진단:** 인벤토리 로그에 `[Package inventory]`와 함께 수집 정책(`dependency-based selective packaging` vs `full runtime resource scan`) 및 스테이징/제외 통계(수·바이트)를 출력한다.

#### 5.2 런타임 모듈과 시스템 선택

- **Windows 내보내기 구현:** `.bamproject`의 `Modules`에 등록한 `Runtime` 모듈을 Client Release 산출물에서 가져온다. 모듈이 직접 로드하거나 링크하는 보조 DLL은 해당 모듈의 `RuntimeLibraries`에 파일명으로 선언하고, 모듈 DLL과 같은 빌드 출력 폴더에 둔다. 내보내기는 이 DLL들을 실행 파일 옆에 복사하며, 누락되거나 같은 파일명에 서로 다른 원본이 지정되면 실패한다. 엔진 샘플의 `GameModule`을 포함하는 기존 패키지는 `GameplayScore.dll`도 포함한다.

- **모듈 선택:** 프로젝트에서 활성화한 런타임 모듈을 시작으로 전이 의존성을 확장한다. 각 모듈은 필요한 다른 모듈, 등록하는 컴포넌트와 시스템, 초기화 순서의 제약, 런타임 라이브러리와 리소스, 지원 대상 플랫폼을 선언한다. 빌드 작업은 선택 목록에 해당하는 타깃을 빌드하고, 스테이징은 그 바이너리와 의존 DLL을 포함한다. 네이티브 링크 의존성에 더해 `ModuleManager`로 동적 로드하는 모듈도 선언에 포함한다.
- **시스템 선택:** Client 기본 시스템, 선택 모듈이 등록하는 시스템, 포함 씬·프리팹이 요구하는 시스템을 합친다. 공용 여부는 2D/3D 구분보다 실제 의존성으로 판단한다. 예를 들어 둘 다 사용하는 Transform·입력 서비스는 공용으로, Tilemap이나 스키닝 애니메이션은 사용하는 기능이 요구할 때 포함할 후보다. 씬 데이터에 직접 나타나지 않는 입력 제어·스폰·전역 시스템은 모듈 또는 프로젝트에서 명시한다.
- **현재 코드에서의 전환:** Client는 `InitializeSystems()`에서 시스템을 직접 등록하고, `GameModule`은 `GameplayScore`를 직접 로드한다. 먼저 PIE와 Client가 같은 모듈·시스템 선택 목록을 소비하도록 한다. 시스템 등록을 건너뛰면 실행 작업은 줄지만, 시스템 코드가 `Engine.dll`에 링크되어 있으면 그 DLL의 크기는 그대로다. 바이너리 크기 절감은 필요한 경우 해당 기능을 별도 모듈 또는 선택 빌드 타깃으로 옮긴 뒤 측정한다. [Client 초기화](../Client/Source/Main.cpp) · [런타임 모듈 설계](../Plans/Editor/EditorPluginArchitecturePlan.md#7-gamemodule에서-사용하는-런타임-플러그인)

#### 5.3 Cook 캐시와 이전 배포본 재사용

- **Cook:** 수집된 리소스 중 변환이 필요한 항목만 대상 플랫폼의 런타임 형식으로 만든다. 이미 호환되는 메시·텍스처·셰이더는 기존 산출물을 쓴다. 캐시 키에는 입력과 변환에 영향을 주는 의존성의 내용 해시, 대상 플랫폼·아키텍처·백엔드, 변환 옵션과 도구·포맷 버전을 넣는다. 변환 결과는 배포 폴더 바깥의 빌드 캐시에 보관해 출력 경로를 바꿔도 재사용할 수 있게 한다.
- **Stage:** 현재 수집 목록으로 새 형제 스테이징을 구성한다. 같은 출력 경로에 다시 내보낼 때는 직전 배포본의 상대 경로와 내용이 일치하는 항목을 재사용한다. 첫 적용은 변경 빈도가 낮은 엔진 셰이더·텍스처부터 한다. 동일 NTFS 볼륨의 개발용 출력은 읽기 전용으로 관리하는 리소스에 한해 하드링크를 사용할 수 있다. 하드링크의 어느 경로에서 파일을 수정해도 모든 경로에 반영되므로, 편집 가능한 데이터와 다시 쓰는 설정·프로필은 독립 파일로 만든다. 링크를 사용할 수 없거나 독립 복사본이 필요하면 복사한다. 원본이 삭제됐거나 수집 목록에서 빠진 파일은 새 스테이징에 들어가지 않는다.
- **Publish:** 새 스테이징을 검사한 뒤 기존 결과를 형제 `.bam-previous-*` 폴더로 옮기고 게시한다. 실패 시 복원하는 기존 흐름을 유지한다. 최종 배포본은 개발 원본이나 캐시 경로에 의존하지 않고 실행되어야 한다.

#### 5.4 적용 순서와 완료 기준

1. Windows 폴더 내보내기의 `[Package inventory]`에서 스테이징한 프로젝트 애셋과 엔진 리소스의 전체 크기, 확인된 의존성, 분류가 필요한 파일의 수·바이트와 예시를 비교한다. 확인된 의존성은 시작 씬, 참조 검사 결과, 선택한 렌더 프로필과 필수 렌더 리소스를 포함한다. 런타임 바이너리는 현재 고정 목록의 이름·수·바이트를 기록한다. 생성 설정과 패키지 마커는 이 집계에서 제외한다. 분류가 필요한 파일에는 동적 로드·미지원 포맷 의존성이 있을 수 있으므로, 파일의 필요 여부를 확인한 뒤 선택적 수집을 적용한다.
2. `RaytracingScene3`로 선택적 수집을 검증한다. Fox의 조작·애니메이션·스키닝 그림자, 하늘 앞 파티클, 런타임에서 로드하는 프리팹이나 추가 씬이 PIE와 저장소 밖 Client에서 동작해야 한다. 미사용 대용량 에셋과 비활성 선택 모듈은 빠지고, 필수 파일이나 모듈 누락은 기존 배포본을 교체하기 전에 보고돼야 한다.
3. 같은 입력으로 다시 내보내고, 이후 텍스처 변경·애셋 삭제·렌더 프로필 변경을 각각 확인한다. 변경된 입력만 다시 변환·복사되고, 제거된 파일이 남지 않으며, 사용하던 출력 경로와 새 경로 모두 독립 실행이 가능해야 한다. Cook 캐시 적중률, 재사용 파일 수, 실제 복사 바이트, 단계별 시간과 최종 패키지 크기를 전체 수집 기준값과 비교한다.

### WebGPU 씬 프리뷰와 Client 이식

`Client/Web`은 별도 CMake 구성으로 정적 프리뷰를 만든다. CMake는 프로젝트의 `AssetDirectory`에서 지정한 씬을 찾고, 씬 원본과 `Config/InputActions.json`을 정적 페이지와 함께 `site`에 복사한다. 시작 씬을 지정하지 않으면 프로젝트의 `StartupScenePath`를 사용한다. Editor의 `빌드 및 패키징`은 현재 Windows x64 Release 폴더 내보내기를 수행한다.

- **2026-11-14 코드 반영 및 Windows 검증**: `ClientGameRuntime`이 프로젝트 설정, Engine Runtime, 시스템·씬 초기화와 프레임 갱신/렌더 제출을 담당한다. Windows `Application`은 SDL 창·이벤트·D3D12 RHI 생성과 게임 모듈 로드를 담당하며, 공용 실행 계층을 초기화 순서에 연결한다. 사용자가 Windows Client의 빌드와 실행 성공을 확인했다. 이 변경은 플랫폼 경계의 첫 분리이며 Wasm 빌드나 WebGPU 렌더링 지원을 의미하지 않는다.
- **2026-11-14 Emscripten 빌드 경계 코드 반영 (미검증)**: Emscripten에서 Engine을 정적 라이브러리로 구성하고 Windows·Vulkan·SDL GPU 구현, Win32 CrashHandler, 네트워크 소켓·RL 서버와 네이티브 셰이더/툴 타깃을 제외하도록 CMake 경계를 나눴다. Editor·동적 게임 모듈·현재 Client 타깃도 이 구성에서 생략한다. Reflection 코드는 별도 호스트용 생성기와 Clang 리소스 디렉터리가 필요하다. Emscripten 도구 체인이 현재 환경에 없어 구성과 빌드는 검증하지 않았으며, 이 경계는 WebGPU RHI나 Wasm Client 실행 파일을 제공하지 않는다.
- **2026-11-14 WGSL 자산 경로 초안 (미검증)**: `Shader` 메타데이터는 선택적 `wgslPath`를 보유하고, WebGPU RHI 선택 시 WGSL 파일을 전달한다. 기본 셰이더 빌드는 `BAMENGINE_BUILD_WGSL_SHADERS=ON`과 호스트 Tint 실행 파일을 지정해 SPIR-V에서 `Engine/Resources/Shader/bin/wgsl` sidecar를 생성한다. 네이티브 HLSL import·핫 리로드는 DXC → SPIR-V → Tint 변환을 사용하고, WebGPU에서 SPIR-V를 직접 import할 때도 WGSL sidecar를 생성한다. CMake 단계에는 `TINT_EXECUTABLE`, 네이티브 변환 실행에는 `TINT_EXECUTABLE` 환경 변수 또는 PATH가 필요하다. Emscripten 빌드에서 Tint를 실행하지 않는다. Tint 변환·Reflection 생성·Emscripten 빌드와 실행 검증은 남아 있다.
- **WebGPU 툴체인 사전 확인**: `Tools/WebGPUProbe`는 Engine 의존성을 거치지 않는 독립 Emscripten 타깃이다. Emscripten 설치 뒤 이 타깃을 빌드·브라우저 실행해 `emdawnwebgpu` 포트와 브라우저 WebGPU 초기화를 확인한다. 이는 Engine RHI나 Client 씬 렌더링 검증으로 간주하지 않는다.

```powershell
emcmake cmake -S Tools/WebGPUProbe -B out/build/webgpu-probe -G Ninja
cmake --build out/build/webgpu-probe --config Release
py -m http.server 8765 --bind 127.0.0.1 --directory out/build/webgpu-probe/site
```

브라우저에서 `http://localhost:8765/WebGPUProbe.html`을 연다. 이 프로브가 성공해도 Engine Client 통합은 아직 검증되지 않는다.

```powershell
cmake -S Client/Web -B out/build/webgpu-client -G Ninja "-DBAM_WEB_STARTUP_SCENE=Scenes/RaytracingScene3.bamscene.json"
py -m http.server 8765 --bind 127.0.0.1 --directory out/build/webgpu-client/site
```

WebGPU를 지원하는 브라우저에서 `http://localhost:8765/`를 연다. `RaytracingScene3`의 저장된 카메라와 큐브·구체의 배치를 확인한다. 화면을 클릭한 뒤 `Gameplay`의 WASD 바인딩으로 카메라를 이동하고, 포커스를 잃은 뒤 이동이 멈추는지 확인한다. 창 크기를 바꾸면 캔버스와 깊이 타깃이 함께 조정돼야 한다. 배포 시 `site` 폴더의 내용을 HTTPS 정적 호스팅에 올린다.

프리뷰는 씬 v1의 Transform, Camera, Flag와 `CubeMesh`·`SphereMesh` 정적 메시를 읽어 자체 WGSL로 그린다. 사용자는 `RaytracingScene3`가 브라우저에 표시된 뒤 Windows 화면과 다른 렌더링 및 Fox의 부재를 보고했다. 프리뷰의 입력·리사이즈 동작은 별도 확인 항목이다.

남은 작업은 Tint 변환을 실행 검증하고 Emscripten 빌드 경계를 도구 체인으로 검증하는 것이다. 이어서 WebGPU RHI의 디바이스·surface·자원·pipeline·draw 계약과 비동기 Client 시작 경로를 연결한다. 이후 Wasm Client 호스트와 정적 게임 코드 등록 경로를 연결해 같은 씬에서 Fox 모델과 이동 애니메이션을 실행한다. Editor 빌드 패널에는 씬·Wasm·필수 리소스를 함께 내보내는 WebGPU 대상을 추가하고, 같은 카메라에서 Deferred 조명과 후처리를 비교한다.

2026-11-14 정적 점검에서 확인한 이식 선결 과제 (`CodeDocumentationAudit-2026-11-14.md` B01~B03 — 2026-11-14 코드 반영 및 `x64-debug` CTest 36/36 통과로 해소 완료):

- **B01 (`StartupResourceLoader`↔`Shader` WGSL 경로 단절) [해소 완료: 2026-11-14]**: `ShaderItemConfig`에 `WgslPath`를 추가하고 `GetStartupShaderPath()`에 `ERHIType::WebGPU`·`Vulkan` 분기(`WgslPath` 우선 또는 `SpirvPath` 기반 `bin/wgsl/*.wgsl` 유도)를 연결했으며, `LoadShaders()`가 `dxilPath`·`spirvPath`·`wgslPath`를 채우도록 수정했다(`SceneArchiveCheck` WGSL 라운드트립 검증 통과).
- **B02 (`ShaderImporter` 구형 경로 하드코딩) [해소 완료: 2026-11-14]**: `Editor/Source/AssetManager/Importer/Private/ShaderImporter.cpp`의 `.hlsl` 분기가 `PlatformPath::ToVirtualUri(sourcePath)`(폴백 `Engine://Shader/<stem>`)와 `binRoot` 기준 `dxil`·`spirv`·`wgsl` 경로 및 후보 키 `UpdateBytecode`를 사용하도록 정규화했고, `ShaderHotReloadManager.cpp`에 `ERHIType::WebGPU` 분기 및 3종 백엔드 경로 등록을 반영했다. (참고: `ClientRenderPipeline.cpp`의 `UIMaterial` 키는 `Renderer.cpp`·`UIRenderSystem.cpp` 폴백 조회 키와 동기화 유지 대상이다.)
- **B03 (`ClientGameRuntime`의 Emscripten 빌드 경계 불일치) [해소 완료: 2026-11-14]**: `Systems.h` 및 `ClientGameRuntime::InitializeSystems()`의 `NetworkSystem` 포함·등록을 `#if !defined(__EMSCRIPTEN__)`로 감쌌고, `Engine/CMakeLists.txt`에 `EMSCRIPTEN` FMOD Wasm(`ThirdParty/FMOD/lib/w32/fmod*_wasm.a` + `fmod*_bindings.a`) 링크를 추가했으며, `ClientRenderPipeline.cpp`에서 `binRoot`(`Shader/bin`) 기반 3종 백엔드 경로와 RHI별 `desc.Path`를 사용하도록 수정했다(Emscripten 실 툴체인 검증은 추후 수행).

## 5. 초기 배포 폴더 후보

아래 구조는 제안이며, 1단계에서 경로 계약을 확정한 뒤 적용한다.

```text
Package/
├─ Client.exe
├─ Engine.dll
├─ 필요한 런타임 DLL
├─ GameModule.dll            # 해당 프로젝트가 사용하는 경우
├─ Config/
│  └─ Project.json
├─ Engine/
│  └─ Resources/             # 런타임 최소 엔진 빌트인 리소스 (Shaders, Textures, Meshes, Localization)
└─ Assets/                   # 프로젝트 사용자 애셋 (Scenes, Models, Materials 등)
```

## 6. 완료 검증

- [ ] 배포 폴더를 개발 저장소 밖으로 옮겨 실행한다.
- [ ] 현재 작업 디렉터리가 배포 폴더와 달라도 지정한 프로젝트·상대 컨트롤러 경로·미로드 리소스 탐색이 동작한다.
- [ ] `StartupScenePath`를 바꾸면 해당 씬이 선택된다.
- [ ] 시작 리소스와 씬의 에셋 참조가 복원되고 실제 화면·입력·필요한 게임 동작을 확인한다.
- [ ] Editor 실행 파일과 개인 작업 상태 없이 Client가 실행된다.
- [ ] 설정 누락은 현행 기본값 폴백과 배포용 실패 정책을 구분해 확정·검증한다. 파싱 실패·잘못된 버전·존재하지 않는 시작 씬은 실패 결과를 확인한다.
- [ ] 필수 리소스나 프로젝트 모듈 누락 시 원인을 확인할 수 있다.
- [ ] 빌드, 배포 폴더 생성, 실제 실행 결과를 각각 기록한다.
- [ ] 패키징 출력 경로가 소스/리소스/드라이브 루트이면 삭제 전 거부한다.
- [ ] 필수 바이너리·설정·씬 참조 누락 시 패키징을 실패로 처리한다.

## 7. 재개 시 확인할 파일

- `Client/Source/Main.cpp`
- `Client/CMakeLists.txt`
- `Engine/Source/Core/Config/Public/Config.h`
- `Engine/Source/Core/Config/Public/ConfigManager.h`
- `Engine/Source/Resource/Public/StartupResourceLoader.h`
- `Engine/Source/Resource/Private/StartupResourceLoader.cpp`
- `Engine/Source/Runtime/Private/Runtime.cpp`
- `Editor/Source/Application/Private/Application.cpp`
- `Editor/Source/Build/Private/ClientPackage.cpp`
- `Config/Project.json`
- `Assets/Config/Startup/StartupManifest.json`

재개할 때는 이 목록의 최신 코드와 실제 배포 산출물을 다시 확인한다.
이전에 제안한 Client 코드 조각은 적용 완료로 간주하지 않는다.
