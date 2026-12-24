# 에디터·플러그인 실시간 조작을 위한 MCP 브리지 확장 계획 (`EditorBridgeAndPluginMcpPlan`)

- 작성일: 2026-12-22 (최종 갱신: 2026-12-23)
- 상태: 전체 6단계(Phase M0 ~ M5) 구현, 로컬 빌드·CTest·`Tools/MCP` 단위 테스트 및 라이브 `Editor.exe` 실플레이 End-to-End MCP 검증 완료 (`f498eeae`, `7f230a2a`)
- 기준 커밋선: `main` (`46a9c5e2` 이후 — Runtime/Editor 멀티모듈 플러그인 인프라 및 애니메이션 타이밍·커브 트랙 반영 기준)
- 관련 Notion 설계 원본: [Notion 55번 (`BamEngine | 55 · Editor & Plugin Live MCP Manipulation`)](https://app.notion.com/p/43e90b2f7c8f8191ab0cef3790770fcc)
- 연계 기준 문서:
  - [EditorPluginArchitecturePlan.md](EditorPluginArchitecturePlan.md) (`PluginHost`, `EditorPanelPluginApi.h`, `BamGetPluginV2`, `BamPlugin_GetLifecycleApiV1`)
  - [ModularPluginMigrationPlan.md](../Core/ModularPluginMigrationPlan.md) (`ScopedEditorPanelRegistrar`, `OwnerPluginId`, `.bamproject` `enabledPlugins` 게이팅)
  - [ImGuiDevelopmentPlan.md](ImGuiDevelopmentPlan.md) (`ResourceEditorInterface`, `CommandHistory`, `ShortcutManager`, 도메인 패널 구조)
  - [ResourceEditorAsyncOpenPlan.md](ResourceEditorAsyncOpenPlan.md) (리소스 패널 비동기 열기 및 미저장 변경 보호 흐름)
  - [PluginDevelopment.md](../../UserGuide/PluginDevelopment.md) (플러그인 핫리로드 2세대 공존 규칙 및 `provides` 매니페스트)

## 1. 목적 및 배경

현재 BamEngine의 AI 자동화 브리지(`EditorBridgeService` + `Tools/MCP`)는 씬 엔티티·컴포넌트 조작(`scene.*`), 뷰포트 캡처·렌더 설정(`viewport.*`), PIE 제어(`pie.*`), 테레인 편집(`terrain.*`), 에셋 파일 읽기·쓰기·재임포트(`assets.*`, `read_asset`, `write_asset`)까지 총 40여 종의 코어 RPC를 제공한다. 그러나 **개별 에디터 패널의 실시간 조작**과 **모듈·플러그인 확장** 관점에서 다음 네 가지 구조적 한계가 존재한다.

1. **디스크 JSON 덮어쓰기와 실제 에디터 조작 사이의 괴리**:
   - `write_asset`으로 `.bamtimeline.json`, `.animator`, `.bamvfx.json` 파일을 디스크에서 직접 수정하면 에셋 데이터 자체는 바꿀 수 있으나, 열려 있는 에디터 패널의 인메모리 문서(`DocumentSnapshot`), 연동 편집 부수효과(예: 타이밍 핀 이동 시 노티파이 비례 리플 이동 `MoveTimingPinWithRipple`), 비-PIE `PreviewViewportWidget` 실시간 포즈·소켓 VFX 갱신, `CommandHistory` 기반 단일 스냅샷 Undo/Redo, 탭 미저장(`*`) 표시, 교차 에디터 열기(`TryOpenNotifyEffectEditor`)는 전혀 검증하거나 구동할 수 없다.
2. **코어 디스패처(`EditorBridgeService::DispatchRpc`)의 정적 하드코딩**:
   - `Editor/Source/Automation/Private/EditorBridgeService.cpp`가 모든 메서드를 정적 `if (method == "...")` 분기로 처리하고 있어, 도메인 에디터 패널(`AnimationTimelinePanel`, VFX/파티클/애니메이터 패널 등)이나 선택형 모듈이 `EditorBridgeService`를 직접 수정하지 않고는 자신의 명령을 노출할 수 없다.
3. **플러그인 SDK(`PluginHost` / `EditorPanelPluginApi.h`)의 MCP 확장 진입점 부재**:
   - `Plugins/BamAvatar`(`com.bam.avatar`), `Projects/Plugins/BamGameplay`(`com.bam.gameplay`) 같은 멀티모듈 플러그인이나 외부 설치형 패널 DLL(`BamGetPluginV2`, `BamPlugin_GetLifecycleApiV1`)이 자기 전용 에디터 조작 기능을 MCP로 등록하고 핫리로드 시 안전하게 교체할 표준 C++ 레지스트리·C ABI 계약이 없다.
4. **`Tools/MCP` 서버의 정적 툴 선언**:
   - `Tools/MCP/src/index.ts`와 `router.ts`가 정적 Zod 스키마만 등록하므로, 에디터에서 플러그인이 새로 활성화·핫리로드되어도 AI 에이전트가 추가된 에디터 조작 도구를 동적으로 발견할 수 없다.

본 계획은 에셋 파일을 우회 수정하는 대신 **실제 에디터 UI와 동일한 편집 경로·이력·프리뷰를 구동하는 의미론적 에디터 액션 레지스트리(`EditorBridgeCommandRegistry`)**, **기존 V2 바이너리 호환성을 깨지 않는 플러그인 C ABI(`PluginBridgeApiV1`)**, 그리고 **`Tools/MCP` 동적 툴 디스커버리**를 단계별로 도입하는 규격을 정의한다.

## 2. 설계 원칙 및 조작 계층 분리

### 2.1 의미론적 에디터 액션(주력) vs 저수준 ImGui 입력 주입(보조)

에디터 조작 자동화는 목적에 따라 두 계층을 명확히 구분한다.

| 구분 | 계층 A — 의미론적 에디터 액션 API (본 계획의 주력) | 계층 B — 저수준 UI 입력 주입 (선택적 보조) |
| :--- | :--- | :--- |
| 실행 대상 | 패널·뷰모델의 공개 편집 메서드 + `CommitDocumentEdit()` / `CommandHistory` | ImGui IO 마우스 좌표 이동·드래그·클릭·키 이벤트 큐 |
| 보장 범위 | 도메인 로직(리플·베이킹·스냅), 프리뷰 뷰포트, 단일 스냅샷 Undo/Redo, 더티 상태(`*`), 교차 패널 열기 | 커스텀 `ImDrawList` 히트박스, 픽셀 단위 드래그 감도, 팝업 포커스 |
| 레이아웃 내성 | 창 해상도, 도킹 분할 비율, 스크롤·줌 배율과 무관하게 100% 결정론적 동작 | DPI, 도킹 배치, 트랙 스크롤 위치가 달라지면 좌표가 쉽게 깨짐 |
| 플러그인 확장 | 플러그인이 메서드 이름과 JSON Schema만 선언하면 즉시 MCP 툴로 노출 | 플러그인 커스텀 캔버스마다 좌표 역산 훅을 별도 작성해야 함 |

따라서 모든 내장 패널과 플러그인 조작은 **계층 A(의미론적 에디터 액션 API)**를 표준 계약으로 삼되, 패널 내부에서 **마우스 조작이 거치는 것과 동일한 편집 함수 및 `CommandHistory` 커밋 경로를 공유**하도록 강제한다(MCP 전용 우회 데이터 변조 금지). 캔버스 픽셀 좌표계 회귀 검증이 꼭 필요한 위젯(`CurveCanvasWidget` 등)만 계층 B 또는 CTest 단위 검증으로 보완한다.

### 2.2 핵심 아키텍처 불변식

1. **엔진–에디터 경계 유지 (`LAY-07`)**: 브리지 명령 레지스트리와 플러그인 브리지 ABI는 전량 `Editor` 계층(`Editor/Source/Automation/`, `Editor/Source/HotReload/`, `Editor/Source/Plugin/`)에 위치하며, `Engine` 런타임 및 독립 `Client.exe`에는 어떠한 의존성도 전파하지 않는다.
2. **메인 스레드 단일 실행**: 모든 동적 명령 핸들러는 기존과 동일하게 `EditorBridgeService::UpdateMainThread()`(렌더 커맨드 기록 밖 프레임 루프)에서만 호출되어 ImGui 컨텍스트·리소스 핸들·씬 레지스트리와 스레드 경합을 일으키지 않는다.
3. **진행 중 사용자 입력 보호**: 사용자가 마우스로 트랙 아이템을 드래그 중(`IsEditInProgress()`)이거나 미저장 파기 확인 모달(`HasPendingResourceAction()`)이 떠 있는 패널에 변이(mutation) 명령이 들어오면, 상태를 덮어쓰지 않고 즉시 `"PANEL_BUSY"` 오류를 반환한다.
4. **세대 안전 핫리로드**: `PluginLifecycleSession::Replace` 및 `PluginPanelModule::Adopt`에서 신구 DLL 세대가 잠시 공존할 때, 구세대의 `Shutdown()`이 신세대가 방금 등록한 명령을 지우지 못하도록 모든 등록은 **단조 증가 64비트 세대 핸들(`BridgeCommandHandle`)**로 식별한다.

## 3. 핵심 아키텍처 및 세부 규격

### 3.1 `EditorBridgeCommandRegistry` (코어 동적 디스패치 & 플러그인 게이팅)

`EditorPanelRegistry`·`ScopedEditorPanelRegistrar`(`Editor/Source/ImGui/Public/EditorPanelRegistry.h`)와 동일한 소유자 태그 패턴으로 동적 브리지 명령 레지스트리를 신설한다.

- **배치 경로**:
  - `Editor/Source/Automation/Public/EditorBridgeCommandRegistry.h`
  - `Editor/Source/Automation/Private/EditorBridgeCommandRegistry.cpp`

```cpp
namespace Editor
{
    using BridgeCommandHandle = std::uint64_t;
    inline constexpr BridgeCommandHandle InvalidBridgeCommandHandle = 0;

    struct EditorBridgeCommandContext
    {
        const std::filesystem::path& ProjectRoot;
        std::string_view Method;
        std::string_view OwnerPluginId; // 코어 명령은 빈 문자열("")
    };

    using EditorBridgeCommandHandler = std::function<BridgeRpcResponse(
        const EditorBridgeCommandContext& context,
        const BridgeJsonObject& params)>;

    struct EditorBridgeCommandDescriptor
    {
        std::string Method;               // 예: "timeline.move_timing_pin", "avatar.apply_pose_preset"
        std::string Summary;              // MCP tool description (UTF-8)
        std::string InputSchemaJson;      // JSON Schema Draft-07 문자열 (빈 문자열이면 빈 object 스키마)
        std::string OwnerPluginId;        // 코어는 "", 플러그인은 plugin.json의 id (예: "com.bam.avatar")
        std::wstring TargetPanelId;       // 특정 패널 종속 명령일 때 패널 ID (선택)
        bool ReadOnly = false;            // 상태 조회 전용 여부 (MCP readOnlyHint 매핑)
        bool SupportsUndo = false;        // 실행 시 CommandHistory/SceneEditHistory 적재 여부
        bool AllowCustomPluginOrigin = true;
        EditorBridgeCommandHandler Handler;
    };

    class EditorBridgeCommandRegistry
    {
    public:
        // 동일 OwnerPluginId의 핫리로드 재등록은 새 세대 핸들로 원자적 교체(Supersede)한다.
        // 서로 다른 OwnerPluginId 간 충돌이나 예약 접두사 침범은 거부하고 InvalidBridgeCommandHandle을 반환한다.
        static BridgeCommandHandle Register(EditorBridgeCommandDescriptor descriptor);
        static bool Unregister(BridgeCommandHandle handle);
        static void UnregisterAllByOwner(std::string_view ownerPluginId, BridgeCommandHandle maxHandleInclusive = UINT64_MAX);

        [[nodiscard]] static std::vector<EditorBridgeCommandDescriptor> GetActiveSnapshot(
            const std::function<bool(std::string_view ownerPluginId)>& isPluginEnabled);
        [[nodiscard]] static bool TryDispatch(
            std::string_view method,
            const BridgeJsonObject& params,
            const std::filesystem::path& projectRoot,
            const std::function<bool(std::string_view ownerPluginId)>& isPluginEnabled,
            BridgeRpcResponse& outResponse);

        // 등록·해제·플러그인 활성 상태 변경 시마다 단조 증가하는 카탈로그 리비전
        [[nodiscard]] static std::uint64_t GetCatalogRevision() noexcept;
        static void BumpCatalogRevision() noexcept;
    };

    class ScopedEditorBridgeCommandRegistrar final
    {
    public:
        explicit ScopedEditorBridgeCommandRegistrar(EditorBridgeCommandDescriptor descriptor);
        ~ScopedEditorBridgeCommandRegistrar();
        ScopedEditorBridgeCommandRegistrar(const ScopedEditorBridgeCommandRegistrar&) = delete;
        ScopedEditorBridgeCommandRegistrar& operator=(const ScopedEditorBridgeCommandRegistrar&) = delete;

        [[nodiscard]] BridgeCommandHandle GetHandle() const noexcept { return m_Handle; }
    private:
        BridgeCommandHandle m_Handle = InvalidBridgeCommandHandle;
    };
}
```

- **네임스페이스 보호 및 게이팅 규칙**:
  1. **코어 예약 접두사**: `bridge.`, `editor.`, `scene.`, `viewport.`, `pie.`, `assets.`, `schema.`, `shader.`, `terrain.`, `telemetry.`, `prefab.`는 `OwnerPluginId`가 비어 있는 에디터 본체만 등록할 수 있다(향후 `BamTerrain` 분리 시 `terrain.`은 `com.bam.terrain` Builtin 소유로 이관).
  2. **플러그인 네임스페이스 규칙**:
     - Builtin 플러그인(`EPluginOrigin::Builtin` / `Development`, 예: `com.bam.avatar`, `com.bam.gameplay`)은 승인된 도메인 접두사(`avatar.*`, `gameplay.*`) 또는 `plugin.<shortId>.*`를 사용할 수 있다.
     - Custom 플러그인(`EPluginOrigin::Custom`)은 반드시 `plugin.<pluginId>.*` 또는 매니페스트 `id`에 대응하는 고유 접두사만 등록 가능하며, 기존에 등록된 다른 `OwnerPluginId`의 메서드를 덮어쓸 수 없다.
  3. **프로젝트별 활성 플러그인 연동**: `TryDispatch` 시 `OwnerPluginId`가 비어 있지 않으면 현재 프로젝트(`.bamproject`)의 `enabledPlugins` 및 `PluginHost` 로드 상태를 확인한다. 비활성 플러그인 명령 호출 시 `-32000` / `"PLUGIN_DISABLED"` 에러와 소유 플러그인 ID를 반환한다.
  4. **세대 교체 안전성**: 세대 A(`handle = 10`)가 살아 있는 상태에서 핫리로드 후보 세대 B가 동일 `(OwnerPluginId, Method)`로 `Register`를 호출하면 `handle = 11`이 활성 슬롯을 대체한다. 직후 세대 A가 파괴되며 `Unregister(10)`을 호출해도 현재 활성 핸들(`11`)과 다르므로 세대 B의 등록은 보존된다. 세대 B의 `Startup()`이 중간에 실패해 롤백될 경우를 대비해 직전 세대 엔트리를 1단 스택으로 보관했다가 `Unregister(11)` 시 복원하고, 세대 A의 `Unregister(10)`이 호출되면 백업 슬롯만 정리한다.

### 3.2 공통 에디터 UI 및 `ResourceEditorInterface` 제어 계층 (`editor.ui.*`)

개별 패널 도메인 명령을 만들기 전에, 모든 `IImGui` 및 `ResourceEditorInterface` 파생 패널을 열기·포커스·저장·Undo/Redo·프리뷰 캡처할 수 있는 공통 UI 제어 명령군을 먼저 구축한다.

| RPC 메서드 | 주요 파라미터 | 동작 및 내부 연결 지점 |
| :--- | :--- | :--- |
| `editor.ui.list_panels` | `{ openOnly?: bool, ownerPluginId?: string }` | `ImGuiManager` 및 `EditorPanelRegistry`, `PluginHost`의 패널 목록 반환 (`panelId`, `title`, `isOpen`, `targetResource`, `isDirty`, `canUndo`, `canRedo`, `isAsyncLoading`, `ownerPluginId`) |
| `editor.ui.open_asset` | `{ path: string, panelId?: string, waitAsync?: bool }` | `ResolveProjectSafePath` 검증 후 `IsSupported(assetPath)`가 참인 `ResourceEditorInterface` 패널을 찾아 `SetOpen(true)`, `SetTargetResource`(또는 비동기 로드 완료 대기) 및 창 포커스 수행. 미저장 변경이 있으면 기본적으로 `"UNSAVED_CHANGES_BLOCK"`을 반환하고 `discardUnsaved: true` 명시 시에만 교체 |
| `editor.ui.focus_panel` | `{ panelId: string, openIfClosed?: bool }` | 일반 패널 및 플러그인 패널(`PluginHost::FocusPanel`)을 열고 도킹 탭 포커스 활성화 |
| `editor.ui.close_panel` | `{ panelId: string, discardUnsaved?: bool }` | `ResourceEditorInterface`의 미저장 보호를 존중하며 패널 닫기 수행 |
| `editor.ui.save_resource` | `{ panelId: string }` | 대상 `ResourceEditorInterface::SaveResource()` 실행 후 `HasUnsavedResourceChanges() == false` 결과 반환 |
| `editor.ui.history` | `{ panelId: string, action: "undo" \| "redo", steps?: int }` | 패널 로컬 `CanUndoDocument()` / `UndoDocument()` / `RedoDocument()` 실행 후 변경된 문서 더티·이력 상태 반환 (`editor.undo_redo` 씬 히스토리와 명확히 분리) |
| `editor.ui.trigger_shortcut` | `{ actionId: string, panelId?: string }` | 대상 패널을 활성 컨텍스트로 맞춘 뒤 `ShortcutManager`에 등록된 단축키 액션(예: `"AnimationTimeline.Save"`, `"AnimationTimeline.BakeCurve"`) 실행 |
| `editor.ui.capture_preview` | `{ panelId: string, outputPath?: string, includeBase64?: bool }` | 패널이 보유한 `PreviewViewportWidget` 렌더 타깃을 캡처해 비-PIE 에디터 프리뷰 화면을 이미지로 검증 |

- **`ResourceEditorInterface` 가상 이력 인터페이스 정합화**:
  - `ResourceEditorInterface.h`에는 이미 `CanUndoDocument()`, `CanRedoDocument()`, `UndoDocument()`, `RedoDocument()` 가상 메서드가 선언되어 있으나, `AnimationTimelinePanel` 등 일부 패널은 자체 비가상 `CanUndo()` / `Undo()`만 두고 오버라이드하지 않은 상태다.
  - 이를 정식 `override`로 연결하고 선택적 `virtual PreviewViewportWidget* GetPreviewViewportWidget() { return nullptr; }` 접근자를 `ResourceEditorInterface`에 추가하면 모든 리소스 에디터 패널이 별도 보일러플레이트 없이 `editor.ui.history`와 `editor.ui.capture_preview`를 즉시 지원한다.

### 3.3 도메인 패널 실조작 규약 (1호 레퍼런스: `AnimationTimelinePanel` `timeline.*`)

파일 직접 수정 없이 타임라인 에디터의 모든 핵심 인터랙션을 MCP로 구동·검증하기 위한 1호 도메인 명령 세트다. 모든 변이 명령은 내부적으로 UI 위젯이 호출하는 메서드와 `CommitDocumentEdit()`를 그대로 호출해 `m_History`(`CommandHistory`)에 단일 스냅샷을 남긴다.

| RPC 메서드 | 실제 호출되는 `AnimationTimelinePanel` 경로 | 검증 가능한 에디터 UI 동작 |
| :--- | :--- | :--- |
| `timeline.get_state` | `m_CurrentAssetPath`, `m_ModelAssetPath`, `m_CurrentClipName`, `m_CurrentTime`, `m_Duration`, `m_EndPolicy`, `m_LinkNotifiesOnRetime`, `m_ShowPoseCurveInline`, `m_IsDirty`, `CanUndo()`, `CanRedo()`, `m_Selection`, 핀·커브·노티파이 직렬 요약 | 현재 열려 있는 타임라인 창의 전체 UI·선택·이력·더티 상태 실시간 스냅샷 조회 |
| `timeline.transport` | `MoveCurrentTime()`, `TogglePlayPause()`, `StepFrame()`, `GoToFirstFrame()`, `GoToLastFrame()`, `ToggleLoop()` | 비-PIE 타임라인 프리뷰 스크럽·프레임 단위 전진 및 특정 시각 포즈 갱신 |
| `timeline.sample_preview_pose` | `GetSocketWorldTransform(boneName, offsetPos, offsetRot)`, `m_PreviewVFXEntities`, `m_PreviewHeldVFX`, `m_LastTriggeredNotifyName` | 특정 시각으로 스크럽했을 때 워프된 본/무기 소켓의 실제 월드 좌표와 프리뷰 VFX 발동 여부 수치 검증 |
| `timeline.set_retime_options` | `m_LinkNotifiesOnRetime`, `m_ClipTimingWarp.Mode`, `m_ClipTimingWarp.AllowReverse` + `CommitDocumentEdit()` | 사슬 아이콘(노티파이 연동 리타이밍) ON/OFF 및 역주행 허용(`BackIn`/`ElasticOut` 오버슈트) 토글 |
| `timeline.edit_timing_pin` | `AddTimingPinAt()`, `MoveTimingPinWithRipple(pinIdx, newTime)`, 핀 이징 변경, `DeleteSelected()` + `CommitDocumentEdit()` | 핀 드래그 시 구간 배속 변화 및 `LinkNotifies` 상태에 따른 인접 노티파이 비례 리플 이동 + `Ctrl+Z` 원자적 복원 |
| `timeline.bake_timing_to_curve` | `BakeClipTimingToCurve()`, `ToggleInlineCurveView()` | `Ctrl+B` 구간 핀 → `CustomCurve` 베이킹 전환 및 포즈 트랙 하단 인라인 커브 확장 상태 검증 |
| `timeline.edit_curve_track` | 트랙 추가/삭제, 키 추가/이동/삭제, `CycleSelectedKeyTangentMode()` 또는 명시적 `TangentMode`(`AutoClamped`/`Aligned`/`Broken`)·`InTangent`/`OutTangent` 설정 + `CommitDocumentEdit()` | `PlaybackRate`, `CameraFOVOffset`, `AnimatorLayerWeight` 등 커브 트랙과 비대칭 탄젠트 핸들 편집 및 Undo 검증 |
| `timeline.open_notify_effect` | 노티파이 선택(`m_Selection`) 후 `CanOpenNotifyEffectAsset()` → `TryOpenNotifyEffectEditor()` | `SpawnCompositeVFX`(`.bamvfx`), `Particle`(`.bameffect`), `MeshToParticles` 더블클릭 시 해당 이펙트 에디터 패널이 실제로 열리고 대상 에셋이 로드되는 교차 동선 검증 |

### 3.4 플러그인 C ABI 확장 (`EditorPanelPluginApi.h`) 및 `plugin.json` 매니페스트

플러그인은 빌드 형태에 따라 **① 멀티모듈/인프로세스 Editor C++ 모듈**과 **② 독립 설치형 C ABI DLL(`BamGetPluginV2` / `BamPlugin_GetLifecycleApiV1`)** 두 경로를 모두 지원한다.

#### 3.4.1 `PanelHostServicesV2` 바이너리 호환성 보존 전략

현재 `PluginPanelModule::Adopt`(`Editor/Source/ImGui/PanelLifecycleProbe/Private/PluginPanel.cpp:191`)는 `apiV2->HostServicesSize != sizeof(PanelHostServicesV2)`를 엄격히 검사한다. 따라서 `PanelHostServicesV2` 구조체에 필드를 직접 덧붙이면 기존 V2 패널 DLL(`ConsolePanel`, `MetricsPanel`, `NetworkProfilerPanel`, `AssetReferencePanel`, `UserPanel_*`)의 ABI 검사가 깨진다.

이를 피하기 위해 `PluginLifecycleApiV1`(`BamPlugin_GetLifecycleApiV1`)과 동일한 방식으로 **기존 V1/V2 심볼과 직교하는 선택적 C ABI 진입점 `BamPlugin_GetBridgeApiV1`**을 `EditorPanelPluginApi.h`에 추가한다.

```cpp
namespace Editor
{
    // 플러그인이 호스트로 JSON 응답(성공 결과 또는 에러)을 기록할 때 사용하는 할당자-독립 콜백.
    // STL 컨테이너나 힙 포인터를 DLL 경계 밖으로 넘기지 않고 UTF-8 바이트 슬라이스만 복사한다.
    using PluginBridgeWriteOkFn = void (*)(void* responseContext, const char* resultJsonUtf8, std::size_t resultLen);
    using PluginBridgeWriteErrorFn = void (*)(
        void* responseContext,
        const char* appErrorCodeUtf8,
        const char* messageUtf8,
        std::int32_t jsonRpcCode);

    struct PluginBridgeInvokeV1
    {
        std::uint32_t StructSize;          // sizeof(PluginBridgeInvokeV1)
        const char* MethodUtf8;            // 호출된 메서드 이름
        const char* ParamsJsonUtf8;        // 직렬화된 JSON object 문자열 ("{...}")
        std::size_t ParamsJsonLen;
        const wchar_t* ProjectRootWide;    // 현재 프로젝트 루트 경로
        void* PanelInstance;               // TargetPanelId가 지정된 경우 해당 V2 패널의 CreatePanelV2 인스턴스 포인터 (없으면 nullptr)
        void* UserData;                    // 명령 등록 시 플러그인이 넘긴 컨텍스트
        void* ResponseContext;             // WriteOk / WriteError 호출 시 그대로 전달할 불투명 포인터
        PluginBridgeWriteOkFn WriteOk;
        PluginBridgeWriteErrorFn WriteError;
    };

    using InvokePluginBridgeCommandV1Fn = void (*)(const PluginBridgeInvokeV1* call);

    inline constexpr std::uint32_t PluginBridgeFlagReadOnlyV1     = 1u << 0;
    inline constexpr std::uint32_t PluginBridgeFlagSupportsUndoV1 = 1u << 1;

    struct PluginBridgeCommandDescV1
    {
        const char* MethodUtf8;            // 예: "plugin.user_panel_test.set_filter"
        const char* SummaryUtf8;           // MCP 툴 설명
        const char* InputSchemaJsonUtf8;   // JSON Schema 문자열 (nullptr이면 "{ \"type\": \"object\" }")
        const wchar_t* TargetPanelId;      // 특정 패널 인스턴스와 바인딩할 경우 PanelRegistrationV2::Id (모듈 전역이면 nullptr)
        std::uint32_t Flags;               // PluginBridgeFlag* 비트마스크
        InvokePluginBridgeCommandV1Fn Invoke;
        void* UserData;
    };

    struct PluginBridgeApiV1
    {
        std::uint32_t ApiVersion;          // 1
        std::uint32_t StructSize;          // sizeof(PluginBridgeApiV1)
        std::uint32_t CommandDescSize;     // sizeof(PluginBridgeCommandDescV1)
        std::uint32_t CommandCount;
        const PluginBridgeCommandDescV1* Commands;
    };

    inline constexpr const char* PluginBridgeEntryPointName = "BamPlugin_GetBridgeApiV1";
    using GetPluginBridgeApiV1Fn = const PluginBridgeApiV1* (*)() noexcept;
}
```

- **`PluginHost` 수명 주기 연동**:
  1. `PluginHost::Load` / `Reload` / `ActivateInstalled`가 패널형(`PluginPanelModule`) 또는 라이프사이클형(`PluginLifecycleSession`) DLL을 열 때 `candidate.FindSymbol(PluginBridgeEntryPointName)`을 함께 조회한다.
  2. 심볼이 존재하면 `ApiVersion == 1` 및 구조체 크기를 검증한 뒤, 각 `PluginBridgeCommandDescV1`을 `OwnerPluginId = entry.Catalog.Id`로 `EditorBridgeCommandRegistry`에 일괄 등록하고 반환된 `std::vector<BridgeCommandHandle>`을 해당 세션 객체가 소유한다.
  3. `TargetPanelId`가 지정된 명령이 호출되면 `PluginHost`가 살아 있는 `PluginPanelModule`에서 해당 패널의 `void* Instance`를 찾아 `PluginBridgeInvokeV1::PanelInstance`에 주입한다. 패널이 아직 생성/열리지 않았다면 `"PANEL_NOT_OPEN"` 에러를 일관되게 반환한다.
  4. DLL 핫리로드(`Reload`) 시 새 후보 DLL의 `Startup()` 및 명령 등록이 모두 성공한 뒤 이전 세션이 소멸하면서 이전 `BridgeCommandHandle` 목록만 `Unregister`하므로 무중단 세대 교체가 보장된다.

#### 3.4.2 `plugin.json` 매니페스트 `provides.mcpCommands` 확장

플러그인이 아직 로드되지 않았거나 비활성화된 상태에서도 `PluginManagerPanel`과 오프라인 검사 도구가 플러그인의 MCP 제공 기능을 알 수 있도록 `PluginManifestProvides`(`Editor/Source/Plugin/Public/PluginDiscovery.h`)에 선택 필드 `mcpCommands`를 추가한다.

```json
{
    "manifestVersion": 1,
    "id": "com.bam.avatar",
    "name": "BamAvatar",
    "version": "1.0.0",
    "contentRoot": "Content",
    "modules": [
        {
            "id": "BamAvatarRuntime",
            "environment": "Both",
            "apiVersion": 1,
            "sdkCompatibility": "",
            "binary": "Binaries/BamAvatarRuntimePlugin.dll"
        },
        {
            "id": "BamAvatarEditor",
            "environment": "Editor",
            "apiVersion": 1,
            "sdkCompatibility": "",
            "binary": "Binaries/BamAvatarEditorPlugin.dll"
        }
    ],
    "provides": {
        "components": ["AvatarControllerComponent", "Avatar2DComponent"],
        "systems": ["AvatarSystem"],
        "panels": ["Avatar Editor"],
        "mcpCommands": [
            "avatar.get_editor_state",
            "avatar.apply_pose_preset",
            "avatar.set_expression_preview",
            "avatar.toggle_collider_gizmos"
        ]
    }
}
```

### 3.5 `Tools/MCP` 동적 툴 디스커버리 및 스키마 동기화

플러그인이나 패널 명령이 추가될 때마다 `Tools/MCP` TypeScript 코드를 수정·재빌드하지 않도록 **브리지 메타 RPC + 2계층 MCP 노출**을 도입한다.

1. **브리지 메타 RPC 추가 (`EditorBridgeService`)**:
   - `bridge.ping` 및 `editor.get_state` 응답에 `commandsRevision: uint64` 필드를 추가한다.
   - `bridge.list_commands` (`{ prefix?: string, ownerPluginId?: string, includeDisabled?: bool }`): 현재 등록된 동적 명령 목록(`method`, `mcpToolName`, `summary`, `inputSchema`, `ownerPluginId`, `targetPanelId`, `readOnly`, `supportsUndo`, `enabled`)과 `commandsRevision`을 반환한다.
   - `bridge.invoke` (`{ method: string, params?: object }`): 동적 명령을 실행한다. 동시에 `EditorBridgeService::DispatchRpc`의 마지막 폴백에서도 `EditorBridgeCommandRegistry::TryDispatch(method, params, ...)`를 호출해 `bridge.invoke`와 직접 메서드 호출 양쪽을 모두 허용한다.
2. **범용 디스커버리·호출 툴 2종 (모든 MCP 클라이언트 즉시 호환)**:
   - `list_editor_commands`: 에디터와 활성 플러그인이 제공하는 모든 동적 조작 명령과 입력 JSON Schema를 조회한다(오프라인 모드일 때는 프로젝트 `Plugins/*/plugin.json`의 `provides.mcpCommands` 정적 요약을 폴백 반환).
   - `invoke_editor_command`: `{ method: string, params?: Record<string, unknown> }` 형태로 임의의 내장 패널·플러그인 명령을 즉시 실행한다. 동적 툴 목록 갱신(`notifications/tools/list_changed`)을 지원하지 않는 MCP 호스트에서도 새 플러그인 로드 직후 100% 모든 기능을 호출할 수 있다.
3. **네이티브 MCP 툴 동적 승격 (`DynamicToolSync`)**:
   - `Tools/MCP/src/dynamicTools.ts`(신규)가 브리지의 `commandsRevision` 변화를 감지하면 `bridge.list_commands`를 조회해 각 `method`(예: `timeline.move_timing_pin`, `avatar.apply_pose_preset`)를 MCP 표준 툴 이름(`timeline_move_timing_pin`, `avatar_apply_pose_preset`)으로 변환하여 `McpServer`에 동적 등록·갱신하고 `sendToolListChanged()` 알림을 전송한다.
   - JSON Schema → MCP 입력 스키마 매핑 시 숫자·문자열·불리언·배열·중첩 객체 검증을 수행하며, 스키마가 비어 있는 외부 플러그인 명령은 `z.record(z.unknown())` 자유 객체로 안전하게 폴백한다.

## 4. 단계별 구현 로드맵 (`Phase M0 ~ M5`)

### Phase M0 — `EditorBridgeCommandRegistry` 및 코어 디스패치 개방

- **작업 내용**:
  1. `Editor/Source/Automation/Public/EditorBridgeCommandRegistry.h` 및 `Private/EditorBridgeCommandRegistry.cpp` 구현 (단조 증가 `BridgeCommandHandle`, 세대 교체 1단 백업 스택, 코어 예약 접두사 보호, `OwnerPluginId` 게이팅, `commandsRevision` 카운터).
  2. `EditorBridgeService::DispatchRpc` 하단 폴백을 `EditorBridgeCommandRegistry::TryDispatch`에 연결하고 `bridge.list_commands`, `bridge.invoke` RPC 및 `bridge.ping`/`editor.get_state`의 `commandsRevision` 필드 추가.
  3. `Editor/examples/EditorBridgeCheck.cpp`에 동적 명령 등록, 중복/예약 접두사 차단, 비활성 플러그인 게이팅, 핫리로드 2세대 공존(`Register B → Unregister A`) 단위 테스트 추가.
- **완료 기준 (Exit Gate) — [2026-12-23 완료]**:
  - `EditorBridgeCheck` CTest(`TestCommandRegistry` 포함) 100% 통과 및 기존 정적 RPC 회귀 0건 확인.

### Phase M1 — 공통 에디터 UI 제어(`editor.ui.*`) 및 `ResourceEditorInterface` 이력 통합

- **작업 내용**:
  1. `ResourceEditorInterface` 파생 패널들(`AnimationTimelinePanel`, VFX/파티클/애니메이터 등)의 로컬 `CommandHistory`를 `CanUndoDocument()` / `CanRedoDocument()` / `UndoDocument()` / `RedoDocument()` 가상 함수에 정식 연결하고 `GetPreviewViewportWidget()` 가상 접근자 추가.
  2. `Editor/Source/Automation/Private/EditorBridgeUiCommands.cpp`(신규)에서 `editor.ui.list_panels`, `editor.ui.open_asset`, `editor.ui.focus_panel`, `editor.ui.close_panel`, `editor.ui.save_resource`, `editor.ui.history`, `editor.ui.trigger_shortcut`, `editor.ui.capture_preview` 등록.
  3. 드래그/모달 진행 중(`HasPendingResourceAction()`) 안전 거부(`"PANEL_BUSY"`, `"UNSAVED_CHANGES_BLOCK"`) 처리.
- **완료 기준 (Exit Gate) — [2026-12-23 완료]**:
  - 라이브 `Editor.exe`(`127.0.0.1:11311`)에서 MCP 호출만으로 `.bamtimeline.json` 오픈, 비-PIE 3D 프리뷰 PNG 캡처(`1766x809`, `1730x1314`), `UNSAVED_CHANGES_BLOCK` 보호, 로컬 Undo/Redo 및 `save_resource`(`isDirty` 토글) 실측 통과.

### Phase M2 — 1호 도메인 패널 실조작 적용 (`AnimationTimelinePanel` `timeline.*`)

- **작업 내용**:
  1. `AnimationTimelinePanel`(전용 브리지 바인딩 TU `AnimationTimelineBridgeCommands.cpp`)에서 `timeline.get_state`, `timeline.transport`, `timeline.sample_preview_pose`, `timeline.set_retime_options`, `timeline.edit_timing_pin`, `timeline.bake_timing_to_curve`, `timeline.edit_curve_track`, `timeline.open_notify_effect` 등록.
  2. 모든 편집 명령이 UI 조작과 동일한 함수(`MoveTimingPinWithRipple`, `BakeClipTimingToCurve`, `CommitDocumentEdit` 등)를 경유하도록 연결.
- **완료 기준 (Exit Gate) — [2026-12-23 완료]**:
  - 라이브 `Editor.exe`에서 수동 마우스 조작 없이 MCP 호출만으로 전 항목 연속 통과:
    1. `RigMedium_Throw_TimingWarpTest.bamtimeline.json` 오픈 → `linkNotifiesOnRetime=true` 핀 이동(`0.70→0.50s`) 시 노티파이 비례 리플(`0.72→0.536s`, `0.76→0.608s`) 및 `false` 시 고정(`0.72s`, `0.76s`) 확인 → `editor.ui.history("undo")` 1회로 핀·노티파이 동시 복원(`isDirty=false`) 확인.
    2. `timeline.bake_timing_to_curve` 실행 → `CustomCurve`(19개 키, `showPoseCurveInline=true`) 전환 및 `hand.r` / `handslot.r` 소켓 월드 좌표·배속(`0.986 → 0.350`) 샘플링 확인.
    3. `timeline.edit_curve_track(cycle_tangent)`로 키 탄젠트 모드(`AutoClamped` → `Aligned`) 전환 및 Redo/Undo 왕복 원자성 확인.
    4. `timeline.open_notify_effect("Throw_Release_VFX")` 호출 → `Composite VFX Editor` 자동 오픈 및 `Fireball_Explosion_Composite.bamvfx.json` 로드·프리뷰 캡처 확인.

### Phase M3 — 플러그인 C ABI(`PluginBridgeApiV1`) 및 매니페스트 확장

- **작업 내용**:
  1. `Editor/Source/HotReload/Public/EditorPanelPluginApi.h`에 `PluginBridgeApiV1` / `BamPlugin_GetBridgeApiV1` 추가 (`PanelHostServicesV2` 크기 및 `BamGetPluginV2` 호환성 100% 유지).
  2. `PluginDiscovery.h` / `PluginDiscovery.cpp`의 `PluginManifestProvides`에 `mcpCommands` 배열 파싱을 추가하고 `PluginManagerPanel` 상세 뷰에 제공 MCP 명령 배지 표시.
  3. `PluginHost`가 패널형(`PluginPanelModule`) 및 라이프사이클형(`PluginLifecycleSession`) DLL 로드·핫리로드·언로드 시 `BamPlugin_GetBridgeApiV1` 심볼을 자동 탐색하여 `EditorBridgeCommandRegistry`에 등록·세대 교체·해제하도록 연결.
  4. `PanelPluginGenerator`("새 패널 플러그인" 스캐폴드)에 선택적 샘플 브리지 명령 주석/보일러플레이트를 포함하고, `PanelPluginGeneratorCheck.cpp`에 브리지 명령 핫리로드 교체·실패 롤백 테스트 추가.
- **완료 기준 (Exit Gate) — [2026-12-23 완료]**:
  - `EditorPanelPluginApi.h`의 `PanelHostServicesV2`·`PluginApiV2` 크기를 유지한 채 선택적 `BamPlugin_GetBridgeApiV1` 진입점을 추가했으며, 라이브 `Editor.exe`에서 등록 패널 **43개** 조회·`PluginManager` 포커스 및 기존 V2 패널 DLL 4종(`Console`, `Metrics`, `AssetReferenceChecker`, `Network Profiler`) 재빌드 없이 오픈·포커스 정상 동작 확인.
  - `PluginBridgeSession.h`와 `PluginHost` 연동을 통해 로드·2세대 공존 핫리로드·기동 실패 롤백·`TargetPanelId` 인스턴스 바인딩(`PANEL_NOT_OPEN`)·언로드 정리를 구현하고 `PanelPluginGeneratorCheck` CTest 통과 확인.

### Phase M4 — 멀티모듈 플러그인(`BamAvatar`) 및 핵심 리소스 에디터 확산

- **작업 내용**:
  1. 내장 멀티모듈 플러그인 1호 사례로 `BamAvatar` Editor 측(`Plugins/BamAvatar/Editor/Private/AvatarBridgeCommands.cpp`)에 `avatar.get_editor_state`, `avatar.apply_pose_preset`, `avatar.set_expression_preview`, `avatar.toggle_collider_gizmos` 등록 및 `Plugins/BamAvatar/plugin.json`의 `provides.mcpCommands` 갱신.
  2. 에디터 내 주요 그래프·이펙트 패널(`AnimatorGraphBridgeCommands.cpp`: `animator.get_state` / `edit_graph` / `preview_control`, `EffectEditorsBridgeCommands.cpp`: `vfx.get_state` / `transport` / `edit_track`, `particle.get_state` / `transport` / `edit_emitter`)의 상태 조회·편집(`CommandHistory` / `DocumentSnapshot` Undo)·프리뷰 구동 명령 등록.
- **완료 기준 (Exit Gate) — [2026-12-23 완료]**:
  - `.bamproject`에서 `com.bam.avatar` 활성화 시 `avatar.*` 4종 명령이 노출·동작하고 비활성화 시 `"PLUGIN_DISABLED"`로 게이팅(`EditorBridgeCheck`) 확인.
  - 라이브 `Editor.exe`(`PID 26096`, `127.0.0.1:1258`)에서 네이티브 승격 MCP 도구로 4대 에디터 실조작·비-PIE 3D 프리뷰 PNG 캡처·원자적 Undo 전 항목 통과:
    1. **Composite VFX Editor** (`Project://Effect/Fireball_Explosion_Composite.bamvfx.json`): `vfx_edit_track`으로 `Light` 트랙 추가·수정(`trackCount: 6 -> 7`, `isDirty: true`), `vfx_transport(scrub, 0.30s)` 30fps 스냅 시크(`currentTime = 0.300s`), 프리뷰 캡처(`Saved/Screenshots/mcp_m4_vfx_preview.png`, `1730x1314`) 후 `editor_ui_history(undo, steps=2)`로 `trackCount = 6`, `isDirty = false` 원자 복원.
    2. **Particle Editor** (`Project://Effect/Explosion_Fireball.bameffect.json`): `particle_edit_emitter`로 `MCP_LiveVerify_Sparks` 추가(`emitterCount: 4 -> 5`, `emissionRate=140`, `maxParticles=1200`), `particle_transport(scrub, 0.30s)`(`simulatedTime = 0.300s`), 프리뷰 캡처(`Saved/Screenshots/mcp_m4_particle_preview.png`, `1342x1294`) 후 `editor_ui_history(undo, steps=1)`로 `emitterCount = 4`, `isDirty = false` 복원.
    3. **Animator Graph**: 상태 2종(`MCP_Idle`, `MCP_Run`)·`MoveSpeed` 파라미터·전이 추가(`states: 1 -> 3`, `transitions: 0 -> 1`), 프리뷰 모델 미지정 시 Fail-Loud `PREVIEW_UNAVAILABLE` 반환, 뷰포트 캡처(`Saved/Screenshots/mcp_m4_animator_preview.png`, `605x382`) 후 `editor_ui_history(undo, steps=4)`로 초기 그래프(`states = 1`, `transitions = 0`) 복원.
    4. **Avatar Editor & 라이브 ECS 바인딩**: 패널 단독 프리뷰(`Wave`, `Joy`, `showSpringCollidersGizmo`) 검증에 더해 임시 `Entity 14`(`MCP_Temp_AvatarVerify`) + `Engine::AvatarControllerComponent` 스폰 상태에서 `avatar_apply_pose_preset(entityId=14, "HeroPose")`, `avatar_set_expression_preview(entityId=14, "Surprised")`, `avatar_toggle_collider_gizmos(entityId=14, enabled=false, enableSpringBone=false)` 실시간 반영 및 2단계 씬 `undo_redo`로 `dirty = false` 복원.

### Phase M5 — `Tools/MCP` 동적 툴 디스커버리 완성 및 회귀 테스트화

- **작업 내용**:
  1. `Tools/MCP/src/router.ts` 및 `index.ts`에 `list_editor_commands`(오프라인 시 `Plugins/*/plugin.json` `provides.mcpCommands` + `.bamproject` `enabledPlugins` 정적 폴백 포함), `invoke_editor_command`(`base64Png` 인라인 이미지 첨부 및 오프라인 `EDITOR_NOT_RUNNING` 반환) 구현.
  2. `Tools/MCP/src/dynamicTools.ts`(`DynamicToolSync`, `jsonSchemaToZodSchema`)를 구현해 에디터 라이브 연결 및 `commandsRevision` 변경 시 `bridge.list_commands` 결과를 네이티브 MCP 툴(`timeline_edit_timing_pin`, `avatar_apply_pose_preset` 등)로 동적 승격·갱신(`sendToolListChanged`)하고 오프라인 전환 시 라이브 전용 동적 툴 자동 해제.
  3. `Tools/MCP/test/dynamicTools.test.ts`에 JSON Schema → Zod 검증, 동적 툴 승격·핫리로드 리비전 알림·`PLUGIN_DISABLED` 전달·오프라인 매니페스트 폴백 테스트 추가 및 `Tools/MCP/README.md`·`Docs/UserGuide/PluginDevelopment.md` 동기화.
- **완료 기준 (Exit Gate) — [2026-12-23 완료]**:
  - `npm --prefix Tools/MCP test`(`dynamicTools.test.ts`, `router.test.ts`, `httpServer.test.ts`) 전체 통과 확인.
  - 실제 `Tools/MCP/dist/src/index.js`(`StdioClientTransport`) ↔ 실행 중인 `Editor.exe`(`PID 26096`, `127.0.0.1:1258`) End-to-End 연동에서 `commandsRevision = 30`, 동적 명령 **29종**(`animator` 3, `avatar` 4, `editor.ui` 8, `particle` 3, `timeline` 8, `vfx` 3)이 정적 코어 **59종**과 합쳐져 총 **88개** 네이티브 MCP 도구(`listTools()`)로 정상 노출·호출됨을 확인했고, `control_pie(play)` **93.0 FPS** 구동 중 게임 뷰포트 캡처(`Saved/Screenshots/mcp_m5_pie_game.png`, `1920x1080`) 및 `control_pie(stop)` 복귀 후 `errorLogs = 0`, 씬·패널 `dirty = false` 무결성까지 실측 통과.

## 5. 보안·안정성 및 호환성 체크리스트

- **Custom 플러그인 신뢰 경계**: 사용자 승인(`PluginApprovals.json` SHA-256 검증)을 통과해 실제로 로드된 DLL만 `EditorBridgeCommandRegistry`에 명령을 등록할 수 있다. 미승인 패키지는 `plugin.json`의 `provides.mcpCommands` 텍스트 메타데이터만 관리자 UI에 표시할 뿐 코드는 절대 실행하지 않는다.
- **파일 경로 샌드박스**: 패널·플러그인 명령이 에셋 경로를 인자로 받을 때는 반드시 `ResolveProjectSafePath(projectRoot, requestedPath, outResolved)`(또는 마운트된 플러그인 `ContentRoot` 안전 경로 해석기)를 거치도록 강제해 프로젝트 외부 파일 접근을 차단한다.
- **아키텍처 감사 스크립트 연동**: `Tools/Audit/ArchitectureAuditor/audit_layer_boundaries.py`에서 `Engine/` 타깃이 `EditorBridge*` 헤더를 참조하지 않는지(`LAY-07`), 코어 `EditorBridgeService.cpp`가 개별 플러그인/도메인 패널 헤더(`Avatar*`, `AnimationTimelinePanel.h` 등)를 직접 `#include`하지 않고 레지스트리 역제어(IoC)만 사용하는지 함께 검증한다.

## 6. 렌더링 진단용 MCP 확장 계약 (`2026-12-23` · `RF-01A` / `RF-01B` 진단 대응)

- **상태**: C++(`Engine`·`Editor`·CTest) 및 `Tools/MCP` 스키마·라우터·단위 테스트 코드 반영 완료 — Debug 빌드 CTest 전체 통과(`ClientPackageHygieneCheck` 한글 UTF-8 경로 리터럴 수정 포함) 및 `Tools/MCP` 테스트 통과 확인 (라이브 `Editor.exe` 실환경 6종 진단 호출·Release 확인 대기)
- **확장 항목 및 안전 가드**:
  1. **`capture_viewport` (`viewport.capture`)**: 단일 GPU 리드백으로 디스크 PNG 저장과 리사이즈 인라인 PNG(`includeImage`, `thumbnailWidth` 기본 `640` / 범위 `64..960`, `inlineBase64` 최대 `4 MB`)를 동시 반환하고, `renderTarget` 지정(`R16G16B16A16_FLOAT`, `R11G11B10_UFLOAT`, `R32_FLOAT`, `D32_FLOAT` 포함) 및 메인 스레드 논블로킹 `waitForFrames`(`0..16`, 비포커스 15 FPS 쓰로틀링 자동 우회)를 지원한다.
  2. **`get_editor_stats` (`editor.get_stats`)**: `EditorBridgeTelemetry::TickFrame`에서 씬 패스가 제출된 마지막 유효 프레임을 캐시하여 `realtime: false` 및 비포커스 유휴 프레임에서도 `hasSceneFrame`, `editorUiOnly`, `frameSource`(`"liveSceneFrame"` / `"lastCachedSceneFrame"`), `lastSceneFrame`, `editorUiFrame`을 분리 반환한다.
  3. **`list_cvars` (`telemetry.list_cvars`)**: `ConsoleRegistry::ListVariables`를 통해 `prefix`·`contains`(이름 및 설명 대소문자 무시)·`limit`(기본 `200`, 최대 `500`) 필터로 `name`, `value`, `defaultValue`, `type`, `flags`, `help`, `totalMatched`, `truncated`를 반환한다.
  4. **`get_render_graph_stats` 상세 모드 (`telemetry.get_render_graph_stats`)**: `detailed: true` 및 `maxBarriers`(기본 `256`) 지정 시 `RGTransientHeapAllocator::BuildPlan`과 `DeferredProfilePasses::GetLogicalTextureTargetsForView`를 결합해 `aliasedGroups`(힙 오프셋·바이트 구간·`boundRenderTarget`·포맷·해상도·`[firstPass, lastPass]`), `aliasingBarriers`, 패스별·에필로그 DX12 배리어 전이(`before` -> `after`, `barriersTruncated`)를 노출한다.
  5. **`readback_render_target` & `inspect_lighting_buffer` (`telemetry.readback_render_target`, `telemetry.inspect_lighting_buffer`)**:
     - `readback_render_target`: 최대 `64x64` ROI를 `frames` `1..16`(총 `1 MB` 상한) 연속 프레임에서 클램프 없이 선형 부동소수점으로 샘플링해 `minRgb`/`maxRgb`/`meanRgb`, `meanLuma`, `blueRatio`, `maxLumaSpike`, `maxBlueRatioDelta`, `totalNanInfCount`를 반환한다.
     - `inspect_lighting_buffer`: `LightManager::InspectLightingBuffer`로 활성 슬롯 및 전체 스왑체인 슬롯의 Upload Heap 영구 매핑 `LightBufferHeader`(`NumLights`, `Padding == 0`), `GPULight` 유한성, `shadowOwnerIndices`를 검증한다.
  6. **`get_runtime_info` 정합화 (`telemetry.get_runtime_info`)**: `EditorSettingsService::ApplyPreferences`의 `GpuDrivenGeometry` 변경 시 `r.gpudriven` CVar를 동기화하고, 기존 `gpuDrivenEnabled`와 함께 `gpuDrivenSupported`, `gpuDrivenCvar`, `gpuDrivenActive`를 분리 반환한다.
