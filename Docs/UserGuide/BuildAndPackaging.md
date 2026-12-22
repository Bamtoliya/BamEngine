# PIE, 빌드 및 패키징

[사용자 가이드 목차](README.md)

> 기준: `b1deac22`, 2026-12-05 KST. 정적 조사 및 구현 기록 대조 기반이며 이번 문서 동기화에서 신규 빌드·실행 검증은 수행하지 않았다. [상태 표기](README.md#상태-표기)

> **최신 동기화 (2026-12-23):** [현재 변경 대조 및 실습/검증 범위](#2026-12-23-최신-구현-대조-b75a19b5). 이 절이 변경된 부분에 우선하며 아래 원 작성 기준과 과거 검증 기록은 유지한다.

## PIE

상단 Play Bar의 소스에서 확인한 조작:

| 버튼 | 동작 |
|---|---|
| Play | 편집 상태에서 실행 시작 |
| Pause / Resume | 일시정지 / 재개 |
| Step | 일시정지 상태에서 한 스텝 요청 |
| Stop | PIE 종료 |

권장 순서: 씬 저장 → Play → Game View 입력 테스트 → Pause/Step → Stop → 편집 씬 복원 확인. 실행 중 수정이 편집 씬에 자동 보존된다고 가정하지 않는다.

## Build Profile

`File → Build Profile`에서 패널을 연다. `BuildTarget.h` 테이블을 통해 대상 플랫폼을 선택하며, `BuildProfileWorkspace`에 선택한 플랫폼과 `ShippingBuild` 설정을 저장·복원한다.

- **빌드 대상(`BuildTarget`)**: `Windows x64 (D3D12)`(주력 빌드/내보내기 경로), `Web (WebGPU Preview)`(`Client/Web` CMake 구성 및 `.bam-web-preview` 마커 생성). `Web (Wasm)`도 별도 대상 식별자로 존재하나 완전한 브라우저 런타임을 검증해야 한다. `Linux x64 (Vulkan)`와 `macOS arm64`는 현재 Windows 호스트에서 미지원으로 표시된다.
- **증분 하드링크 스테이징**: 동일 출력 폴더로 재내보내기 시 크기·수정 시각이 일치하는 불변 리소스(셰이더·텍스처·모델·오디오·지형·폰트)는 `CreateHardLinkW`로 재사용하며(`.json` 설정은 항상 독립 복사), `[Package inventory]` 로그에 재사용/복사 통계를 출력한다. (증분 스테이징 적중률 및 `Web (Preview)` 로컬 HTTP 서버 구동은 실환경 수동 검증 대기 상태다.)

1. General에서 빌드 대상 플랫폼·Shipping 여부·게임 이름 등의 설정을 확인한다.
2. Scenes 카테고리에서 현재 씬 또는 씬 파일을 추가한다. 시작 씬이 지정되어 있는지 확인한다.
3. Assets 카테고리에서 추가로 포함할 파일/폴더를 지정한다. 런타임 코드에서 문자열로만 로드하는 에셋은 자동 참조 수집에서 누락될 수 있으므로 별도 추가한다.
4. Packaging에서 출력 디렉터리, 실행 이름, 패키지 폴더 이름을 설정한다.
5. 필요 시 BamPak Packaging 및 Only Referenced Assets 옵션을 사용한다.

Lua 파일은 전체 에셋 패키징에 포함된다. Only Referenced Assets에서는 씬과 프리팹을 검사해 Native Script의 Lua 바인딩을 포함한다. BamPak 사용 시 Client는 Pak에서 Lua 소스를 읽는다.
6. Check Scene References로 누락 경로를 확인한 다음 Build Client 또는 Build and Export를 실행한다.
7. Build Log와 알림에서 성공 여부를 확인한다.
8. 내보낸 폴더를 열고 독립 Client 실행을 검증한다.

마운트 리소스 패킹, 모듈 DLL 포함 등은 기존 멀티 프로젝트 설계에 반영되어 있지만 실제로 외부 마운트 원본이 없는 PC에서 성공하는지 확인해야 한다. Debug PIE 결과만으로 Windows Release 배포가 성공한 것으로 보지 않는다.

## 독립 실행 검사

- 내보낸 폴더를 엔진 저장소 밖으로 복사하고 실행한다.
- 시작 씬, 모델/텍스처/폰트, 입력, 사운드, 프로젝트 모듈, 그래프, 씬 전환을 검사한다.
- 원래 에셋/외부 마운트 경로가 없는 환경에서도 필요한 리소스가 로드되는지 확인한다.
- 프로젝트에 사용한 동적 로드 에셋과 FMOD 등 필요한 런타임 의존성이 포함되어 있는지 확인한다.
- 실패 시 패키지 실행 로그 및 Build Log를 보존한다.

## 2026-12-23 최신 구현 대조 (b75a19b5)

- `BuildTarget.h`의 현재 대상 표에는 Windows, Web Preview, Web Wasm, Linux, macOS가 별도 존재한다. **목록 존재 ≠ 실제 빌드/배포 지원 완료**. Windows DX12 독립 Client 기준으로 우선 검증하고 Web Preview와 전체 Wasm Client를 구분한다.
- 멀티모듈 플러그인은 프로젝트의 활성 플러그인 및 Runtime 모듈을 확인한다. Editor 전용 DLL을 게임 배포에 섞지 않는다. [플러그인](PluginDevelopment.md).
- `cbddee17`에 v0.1 Alpha 패키지 위생 검사 구현 및 ClientPackageHygieneCheck가 커밋되었다. LICENSE·THIRD_PARTY_NOTICES 동봉, PDB·Editor DLL·개인 절대 경로 혼입 검사, 패키지 밖 실행은 릴리즈 검증 항목으로 유지하며 새 테스트 통과는 확인되지 않았다. [릴리즈 노트](../ReleaseNotes_v0.1_Alpha.md).

## 관련 문서 및 소스

- [MultiPlatformAndRHIExpansionPlan.md](../Build/MultiPlatformAndRHIExpansionPlan.md)
- [BuildAndPackagingPlan.md](../Build/BuildAndPackagingPlan.md)
- [MultiProjectArchitecturePlan.md](../Plans/Core/MultiProjectArchitecturePlan.md)
- [`BuildTarget.h`](../../Editor/Source/Build/Public/BuildTarget.h) · [`ToolBar.cpp`](../../Editor/Source/ImGui/ToolBar/Private/ToolBar.cpp) · [`BuildProfilePanel.cpp`](../../Editor/Source/ImGui/BuildProfilePanel/Private/BuildProfilePanel.cpp)
- [전체 근거 및 검토 범위](Sources.md)

