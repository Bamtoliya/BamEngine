# 플러그인 개발

[사용자 가이드 목차](README.md)

> 기준: `b1deac22`, 2026-12-05 KST. 정적 조사 및 구현 기록 대조 기반이며 이번 문서 동기화에서 신규 빌드·실행 검증은 수행하지 않았다. [상태 표기](README.md#상태-표기)

**코드 확인 / 일부 실환경 검증.** `PluginManagerPanel`, `PluginHost`, `EditorPanelPluginApi`, `ResourcePanelPluginApi`를 통해 개발용/설치형(Builtin·Custom) 에디터 패널 DLL과 Blank/Runtime 라이프사이클 모듈을 발견·승인·로드할 수 있다. 외부 Blank/Runtime DLL의 실제 `Startup()`/`Shutdown()` 호출 시나리오와 다국어 외부 폴더 경로 회귀는 후속 실환경 검증 대상이다.

## 확장 경계

게임 규칙은 [C++ 프로젝트 개발](CppDevelopment.md)의 프로젝트 모듈에 우선 배치한다. 에디터 전용 패널과 리소스 편집기는 Client 런타임과 분리한다. 런타임 플러그인은 Engine 공개 API에 의존하도록 설계한다.

## 에디터 플러그인 관리 및 확장 절차 (`PluginManagerPanel`)

1. **개발용 및 설치형 발견**:
   - 개발용 타깃은 CMake가 출력하는 `Plugins.txt`에서 읽고, 설치형 패키지는 실행 파일 옆 `BuiltinPlugins/<폴더>/plugin.json` 및 프로젝트 루트 `Plugins/<폴더>/plugin.json`에서 발견한다.
   - `PluginManagerPanel`의 외부 플러그인 폴더 등록(`ExternalPluginDirectories.txt` 영속 저장)으로 단일 플러그인 폴더 또는 복수 플러그인 상위 폴더를 추가 등록할 수 있다.
2. **Custom 승인 및 핫리로드**:
   - Custom 플러그인 DLL은 프로젝트 경로·패키지 ID·버전·DLL 경로·SHA-256을 `PluginApprovals.json`에 기록해 사용자 승인 후 섀도 복사로 로드한다.
   - 소스 수정 시 자동 재빌드·리로드를 켜면(`Auto-build on save`, `PollPluginSources`) 0.5초 폴링과 1회 디바운스를 거쳐 `BuildAndReloadPluginSource`를 실행한다.
3. **패널 생성 및 경량 라이프사이클 모듈**:
   - 관리자 UI에서 설치형 Editor V2 패널 템플릿(`manifestVersion: 1`, `BamGetPluginV2`) 스캐폴드를 생성할 수 있다.
   - 패널 없는 Blank Editor 모듈이나 Runtime 모듈은 `EditorPanelPluginApi.h`의 경량 C ABI(`PluginLifecycleApiV1` / `BamPlugin_GetLifecycleApiV1`, `Startup`/`Shutdown`)로 연결할 수 있다.

## 검증 및 주의 사항

- 비승인·SDK 비호환·빌드/로드 실패 시 기존 활성 모듈 유지와 오류 로그 확인.
- 프로젝트 전환 시 외부 마운트·플러그인 언로드와 패널 복원 확인.
- 외부 Blank/Runtime DLL 실실행, Metrics/Network Profiler 리로드 상태 보존, 다국어 외부 경로 회귀는 사용자 환경에서 별도 검증한다.

## 관련 문서 및 소스

- [EditorPluginArchitecturePlan.md](../EditorPluginArchitecturePlan.md)
- [Plugin API Reference](../APIReference/Editor/Plugin.md)
- [EngineEditorClientGuidelines.md](../EngineEditorClientGuidelines.md)
- [전체 근거 및 검토 범위](Sources.md)

