# 플러그인 개발

[사용자 가이드 목차](README.md)

> 2026-12-22(`46a9c5e2`)에 Runtime Plugin SDK, Built-in/Third-Party 멀티모듈(`Runtime`+`Editor`) 통합, 씬 누락 플러그인·미빌드 프로젝트 C++ 모듈 복구 모달을 반영했다. 설치형 패널 DLL 교체/종료 경로는 2026-12-13 확인분, 그 외 항목은 2026-12-05(`b1deac22`) 기준이다. [상태 표기](README.md#상태-표기)

**코드 확인 / 자동 검사 및 일부 실환경 검증.** `Engine/Source/Plugin/`의 Runtime Plugin SDK(`RuntimePluginInterface.h`, `RuntimePluginManager.h`, `RuntimePluginManifest.h`)와 에디터 `PluginManagerPanel`·`PluginHost`를 통해 Built-in 및 Third-Party 멀티모듈(`Runtime` + `Editor`) 플러그인과 단독 에디터 패널 DLL을 일관된 매니페스트(`plugin.json`)로 발견·승인·로드할 수 있다.

## 확장 경계 및 멀티모듈 구조 (`46a9c5e2`)

- **엔진–에디터 독립성**: 엔진 런타임은 에디터 모듈을 알지 못하며(`LAY-07` 역참조 0건), 하나의 플러그인 패키지 안에서 `Runtime` 모듈(엔진·클라이언트 공용)과 `Editor` 모듈(패널·인스펙터 확장)을 분리해 선언한다.
- **내장(Built-in) 및 서드파티(Third-Party) 통합**:
  - 내장 플러그인(`Plugins/BamAvatar` → `com.bam.avatar`, `Projects/Plugins/BamGameplay` → `com.bam.gameplay`)은 빌드 시 `BuiltinPlugins/<id>/`로 스테이징되며, 프로젝트 루트 `Plugins/` 및 외부 플러그인 폴더의 서드파티 플러그인과 동일한 발견·게이팅 규칙을 따른다.
  - 프로젝트별 활성 플러그인은 `.bamproject`의 `enabledPlugins`로 제어하며, 비활성 플러그인의 에디터 패널·컴포넌트 추가 메뉴는 `ReflectionRegistry`·`RuntimeSystemRegistry`·`EditorPanelRegistry` 소유자 메타데이터 기반으로 프로젝트 단위로 게이팅된다.
  - `plugin.json`에 선택적 `"provides": { "components": [...], "systems": [...], "panels": [...], "mcpCommands": [...] }`를 선언하면 플러그인이 언로드된 상태에서도 `PluginManagerPanel`과 오프라인 `Tools/MCP`(`list_editor_commands`)에 제공 컴포넌트·런타임 시스템·에디터 패널·MCP 명령 목록이 폴백 표시된다.
  - 선택형 모듈·플러그인의 에디터 번역 CSV는 `Plugins/<Module>/Editor/Resources/Data/Localization/`에 배치하고 소유 `.cpp`에서 `Engine::ScopedLocalizationCatalogRegistrar`(`Plugins://...`)로 자가 등록한다.
  - `ClientPackage` 패키징 시 활성화된 런타임 플러그인 DLL과 매니페스트가 독립 `Client` 출력에 자동 스테이징된다.
- **누락 플러그인·컴포넌트 및 미빌드 프로젝트 C++ 모듈 복구**:
  - 플러그인이 꺼져 있거나 누락된 상태에서 씬을 열어도 크래시하지 않고 `Engine::UnknownComponentsComponent`로 직렬화 데이터를 무손실 보존한다. 에디터는 `EditorSceneLoader::InspectSceneMissingPlugins`·`DrawMissingPluginsModal`과 `InspectorPanel` 경고 배너로 소유 플러그인을 안내하고 복구를 유도한다.
  - 프로젝트에 C++ 게임 모듈 소스가 있으나 아직 빌드되지 않은 경우에는 씬 누락 모달과 분리된 **미빌드 프로젝트 모듈 컴파일 모달**(`HotReloadManager` + `ImGuiManager::DrawUnbuiltProjectModuleModal`)을 띄워 즉시 컴파일·빌드 로그 확인·재시도 또는 모듈 없이 계속 진행을 선택할 수 있다.
- 게임 고유 규칙은 [C++ 프로젝트 개발](CppDevelopment.md)의 프로젝트 모듈에 우선 배치하고, 여러 프로젝트에서 재사용할 기능 패키지나 에디터 도구를 플러그인으로 분리한다.

## 에디터 플러그인 관리 및 확장 절차 (`PluginManagerPanel`)

1. **개발용 및 설치형 발견**:
   - 개발용 타깃은 CMake가 출력하는 `Plugins.txt`에서 읽고, 설치형 패키지는 실행 파일 옆 `BuiltinPlugins/<폴더>/plugin.json` 및 프로젝트 루트 `Plugins/<폴더>/plugin.json`에서 발견한다.
   - `PluginManagerPanel`의 외부 플러그인 폴더 등록(`ExternalPluginDirectories.txt` 영속 저장)으로 단일 플러그인 폴더 또는 복수 플러그인 상위 폴더를 추가 등록할 수 있다.
2. **Custom 승인 및 핫리로드**:
   - Custom 플러그인 DLL은 프로젝트 경로·패키지 ID·버전·DLL 경로·SHA-256을 `PluginApprovals.json`에 기록해 사용자 승인 후 섀도 복사로 로드한다.
   - 소스 수정 시 자동 재빌드·리로드를 켜면(`Auto-build on save`, `PollPluginSources`) 0.5초 폴링과 1회 디바운스를 거쳐 `BuildAndReloadPluginSource`를 실행한다.
3. **패널 생성, 경량 라이프사이클 모듈 및 MCP 실시간 조작 C ABI (`BamPlugin_GetBridgeApiV1`)**:
   - 관리자 UI에서 설치형 Editor V2 패널 템플릿(`manifestVersion: 1`, `BamGetPluginV2`) 스캐폴드를 생성할 수 있다.
   - 패널 없는 Blank Editor 모듈이나 Runtime 모듈은 `EditorPanelPluginApi.h`의 경량 C ABI(`PluginLifecycleApiV1` / `BamPlugin_GetLifecycleApiV1`, `Startup`/`Shutdown`)로 연결할 수 있다.
   - 외부 패널 DLL 또는 라이프사이클 DLL에서 기존 `PanelHostServicesV2` 바이너리 호환성을 깨지 않고 AI 에이전트(MCP)용 실시간 조작 도구를 노출하려면 `EditorPanelPluginApi.h`의 선택적 C ABI 진입점 `BamPlugin_GetBridgeApiV1`(`PluginBridgeApiV1`)을 함께 내보낸다. `PluginHost`(`PluginBridgeSession`)가 로드·핫리로드·언로드 시 64비트 세대 핸들 기반으로 `EditorBridgeCommandRegistry`에 자동 등록·무중단 교체·롤백·해제하며, `TargetPanelId` 지정 시 열려 있는 V2 패널 인스턴스 포인터(`void* PanelInstance`)를 콜백에 자동 주입한다(닫혀 있으면 `PANEL_NOT_OPEN` 반환). 내장 멀티모듈 플러그인(예: `BamAvatar` → `com.bam.avatar`)은 `ScopedEditorBridgeCommandRegistrar`로 자가 등록하며 `.bamproject` `enabledPlugins` 설정에 따라 프로젝트별로 게이팅(`PLUGIN_DISABLED`)된다.

## 패널 없는 DLL의 교체와 종료

1. [PluginHost::Update](../../Editor/Source/Plugin/Private/PluginHost.cpp)는 소스 빌드 결과를 확인한다. 승인 창이 열려 있으면 결과 처리를 기다린다. 처리 전에는 다음 소스 빌드를 시작하지 않는다. 빌드에 성공하면 목록을 갱신하고 패널 모듈이나 라이프사이클 모듈이 이미 있으면 Reload, 없으면 Load를 요청한다.
2. `ActivateInstalled`는 설치 정보와 승인 지문을 확인한 뒤 후보 DLL을 연다. 패널형과 라이프사이클형을 바꿀 때는 기존 모듈을 먼저 언로드하고 새로 로드한다.
3. [PluginLifecycleSession::Replace](../../Editor/Source/Plugin/Private/PluginLifecycleSession.h)는 기존 DLL이 살아 있는 동안 새 DLL의 `Startup`을 호출한다. 실패하면 후보만 버린다. 성공하면 새 세션을 연결하고 이전 세션의 `Shutdown`을 호출한 뒤 이전 DLL을 해제한다. 두 콜백 모두 생략할 수 있다.
4. 수동 언로드와 [ImGuiManager::ReleasePanels](../../Editor/Source/ImGui/Private/ImGuiManagerPanels.cpp)의 호스트 정리는 같은 세션을 해제한다. 프로젝트 전환으로 호스트를 비울 때는 빌드 작업을 기다리고 미처리 결과도 비운다.

교체 중에는 두 세대가 잠시 공존한다. 전역 등록을 공유한다면 이전 세대의 종료가 새 등록을 지우지 않도록 소유자를 구분한다. `Startup`이 실패할 때 이미 만든 외부 자원은 플러그인이 직접 정리해야 한다. 실패한 후보에는 `Shutdown`을 호출하지 않는다.

## 검증 및 주의 사항

- [PanelPluginGeneratorCheck](../../Editor/examples/PanelPluginGeneratorCheck.cpp)의 `CheckLifecycleReplacement`는 빈 모듈과 테스트 콜백으로 시작 실패, 교체 순서, 명시적 해제와 수명 종료를 검사한다. 실제 DLL을 로드하거나 빌드를 실행하지 않는다.
- 실제 DLL은 A를 로드하고 시작에 실패하는 후보를 시도한 후 B로 교체한다. A가 실패 시점까지 유지되고 B의 시작 성공 후 A가 한 번 종료되는지 확인한다. B를 수동으로 언로드한 뒤 프로젝트를 전환해 중복 종료가 없는지, B를 다시 로드한 뒤 바로 전환해도 한 번 종료되는지 확인한다.

- 비승인·SDK 비호환·빌드/로드 실패 시 기존 활성 모듈 유지와 오류 로그 확인.
- 프로젝트 전환 시 외부 마운트·플러그인 언로드와 패널 복원 확인.
- 외부 Blank/Runtime DLL 실실행, Metrics/Network Profiler 리로드 상태 보존, 다국어 외부 경로 회귀는 사용자 환경에서 별도 검증한다.

## 2026-12-23 최신 구현 대조 (b75a19b5)

M3~M5에서 기존 `BamGetPluginV2`와 별개로 `BamPlugin_GetBridgeApiV1`을 추가했으며 `provides.mcpCommands`로 동적 명령을 노출한다. 제공 도구 수는 활성 플러그인/패널에 따라 다르다. 기존 V2 패널 DLL을 무재빌드로 열 수 있었던 검증은 `1875392b`의 특정 실행 기준. [Bridge ABI 및 구현 계획](../Plans/Editor/EditorBridgeAndPluginMcpPlan.md).

## 관련 문서 및 소스

- [EditorPluginArchitecturePlan.md](../Plans/Editor/EditorPluginArchitecturePlan.md)
- [EditorBridgeAndPluginMcpPlan.md](../Plans/Editor/EditorBridgeAndPluginMcpPlan.md)
- [Plugin API Reference](../APIReference/Editor/Plugin.md)
- [EngineEditorClientGuidelines.md](../Guidelines/EngineEditorClientGuidelines.md)
- [전체 근거 및 검토 범위](Sources.md)

