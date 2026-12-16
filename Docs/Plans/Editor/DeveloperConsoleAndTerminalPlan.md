# 개발자 콘솔(CVar) 및 에디터 내장 터미널(ConPTY) 개발 계획

## 0. 상태와 적용 범위

- 작성일: 2026-12-15 (최종 갱신: 2026-12-16) · 기준 커밋: `0d93e50e` / `70904551` · 상태: **Track A(A1~A3: `ConsoleRegistry`, `ConsoleBindings`, `ConsoleOverlay`/입력 바) 및 Track B(B1~B4: `ConPtyBackend`, `TerminalBuffer`, `TerminalSession`, `TerminalPanel`) `main` 병합 완료** (자동 검증 `ConsoleRegistryCheck`·`TerminalBufferCheck`·`ConPtySessionCheck` 작성·병합, 후속 실환경·Release 회귀만 별도 유지)
- 설계 배경·대안 비교 원본: [Notion 41 · Developer Console & Embedded Terminal](https://app.notion.com/p/43790b2f7c8f819dbcc0d06cf12e2b9a)
- 문서 역할 경계: 설계 이유·대안·장기 판단은 Notion 41번에 두고, 이 문서는 **Notion 연결 없이도 로컬에서 구현·검증할 수 있는 모듈 경계, API·포맷, 단축키·로캘·UI 계약 및 CTest/실환경 완료 기준**을 정의한다.
- 연관 문서:
  - [엔진·에디터·클라이언트 지침](../../Guidelines/EngineEditorClientGuidelines.md) (14절 로캘·입력·단축키, 19절 에디터 UI 통일성)
  - [소스 구성 지침](../../Guidelines/SourceOrganizationGuidelines.md)
  - [에디터 UX 검증 지침](../../Testing/EditorUXTestGuidelines.md)
  - [AI 에이전트 엔진 연동 개발 계획](../Core/AIAgentIntegrationPlan.md)
  - [통합 개발 우선순위](../Roadmap/DevelopmentPriorities.md)

### 현재 코드 기반 (2026-12-15 정적 확인)

| 영역 | 확인된 기존 구현 | 현재 부재 사항 |
| --- | --- | --- |
| 에디터 콘솔 | `Editor/Source/ImGui/ConsolePanel/Public/ConsolePanel.h` (`BAM_LOG` 필터·검색·복사 전용 로그 뷰어, 플러그인 패널) | 명령 입력 바, 자동완성, 히스토리, `` ` `` 드롭다운 오버레이 |
| CVar / 런타임 명령 | 없음 (`Engine/Source/Core`에 CVar·명령 레지스트리 미존재) | `ConsoleRegistry`, `ConsoleVariable`, `ConsoleCommand`, `AutoExec.cfg` 실행기 |
| 프로세스 실행 | `ModuleBuildManager.cpp`·`AssetWorkerHost.cpp`·`PluginSourceBuilder.h` (`CreateProcessW`), `ClientBuildJob.cpp` (`SDL_CreateProcessWithProperties`) | Win32 ConPTY(`CreatePseudoConsole`), Job Object 수명 관리, VT100 셀 버퍼, ImGui 터미널 패널 |
| 클라이언트 UI 의존 | `Client/CMakeLists.txt`는 `BamEngine`만 링크(ImGui 미링크, Shipping 시 `WIN32_EXECUTABLE TRUE`) | 비-Shipping Client용 CLI/경량 콘솔 경로 |
| 폰트·서드파티 | `vcpkg.json`에 VT100 파서 없음, `Engine/Resources/Fonts`는 FontAwesome만 포함(에디터는 시스템 `malgun.ttf` 로드) | `libvterm` 도입, 터미널 전용 고정폭 `ImFont*` 슬롯 |

---

## 1. 모듈 배치 및 의존 경계

두 트랙은 독립적으로 개발·검증 가능하도록 계층을 분리한다.

| 트랙 | 계층 | 제안 위치 | 의존 규칙 / 금지 사항 |
| --- | --- | --- | --- |
| **Track A**<br>(개발자 콘솔 · CVar) | 코어 레지스트리 | `Engine/Source/Core/Console/Public/`·`Private/` | **`Core` Fan-Out 0, 헤더 SCC 0 유지.** 표준 라이브러리와 `Core` 내부 타입만 참조. `EngineCoreLeaf` 또는 독립 non-Unity/non-PCH `OBJECT` 타깃으로 분리 |
| **Track A** | 엔진 기본 바인딩 | `Engine/Source/Runtime/Private/ConsoleBindings.cpp` | `Core/Console`에 렌더·물리·시간·로그·씬 명령 등록. `Editor` 의존 금지 |
| **Track A** | 에디터 UI | `Editor/Source/ImGui/ConsolePanel/` (입력 바) + `Editor/Source/ImGui/ConsoleOverlay/` (드롭다운 오버레이) | `ShortcutManager`·`EditorUI`·원본 CSV 로캘 준수 |
| **Track A** | 비-Shipping Client | `Client/Source/` | ImGui 의존 추가 금지. `BAM_SHIPPING=1`에서는 개발자 콘솔/치트 명령 컴파일 타임 비활성 |
| **Track B**<br>(내장 ConPTY 터미널) | PTY + VT100 코어 | `Editor/Source/Terminal/Public/`·`Private/` (Win32 구현은 `Private/Platform/Win32/`) | **Editor 전용 (`Engine`·`Client` 참조 금지).** ImGui 비의존으로 헤드리스 CTest 가능 |
| **Track B** | 에디터 패널 UI | `Editor/Source/ImGui/TerminalPanel/Public/`·`Private/` | `EShortcutContext::Terminal` 격리, 고정폭 폰트 전용 슬롯, 원본 CSV 로캘 준수 |

---

## 2. Track A 계약: 개발자 콘솔 & CVar

### 2.1 데이터 모델 및 실행 규약 (`Engine/Source/Core/Console/`)

```cpp
enum class ECVarFlags : std::uint32_t
{
    None     = 0,
    ReadOnly = 1u << 0,
    Cheat    = 1u << 1, // BAM_SHIPPING == 1에서 변경/실행 차단
    Archive  = 1u << 2, // 사용자 설정 저장 대상
    Latched  = 1u << 3, // 다음 프레임/리로드 경계에서 반영
};

using CVarValue = std::variant<bool, std::int32_t, float, std::string>;
```

- **식별자 및 소유권**:
  - 모든 CVar·명령 이름은 ASCII 소문자 점 표기(`r.vsync`, `time.scale`, `scene.entities`, `editor.layout`)를 표준으로 하며 대소문자 무시로 조회한다.
  - 동적 등록(C++ 게임 모듈·플러그인)은 `const void* owner` 토큰을 필수로 받아 `UnregisterByOwner(owner)` 호출로 모듈 언로드 시 stale 콜백을 원천 차단한다(`CommandPaletteIndex` 규약과 동일).
- **명령줄 파서 규약**:
  - 공백 구분, 큰따옴표(`"..."`) 및 `\"`·`\\` 이스케이프 지원, 세미콜론(`;`)으로 한 줄 다중 명령 실행, `//` 또는 `#` 시작 줄은 주석 처리(`AutoExec.cfg` 호환).
  - 실행 우선순위:
    1. 등록된 `ConsoleCommand`와 일치 → 핸들러 실행
    2. 등록된 `ConsoleVariable`과 일치 → 인자 없으면 현재값·기본값·설명 출력, 인자 있으면 타입/범위 검증 후 값 반영 및 `OnChanged` 호출
    3. 미등록 이름 → 유사 후보 제안 포함 오류 결과 반환
  - `BAM_SHIPPING == 1`에서 `ECVarFlags::Cheat` 항목은 실행·변경을 거부하고 진단 코드를 반환한다.
- **자동완성 및 히스토리**:
  - 결정적 정렬(완전 일치 > 접두사 > 부분 문자열 > 사전순), 각 후보에 현재값 또는 사용법 요약 포함.
  - 히스토리 최대 200개 저장, 직전과 동일한 명령은 연속 중복 저장하지 않음.

### 2.2 엔진·에디터 기본 제공 항목

- **코어 내장**: `help [name]`, `find <query>`, `cvar.list [prefix]`, `cvar.reset <name>`, `exec <path>`, `clear`
- **런타임 바인딩 (`Runtime`)**: `time.scale`, `r.vsync`, `r.fps.limit`, `r.gpudriven`, `log.level <category> <level>`, `scene.entities`
- **에디터 바인딩 (`Editor`)**: `editor.layout <default|2d_tilemap|wide_viewport|scripting_graph>`, `pie.start`, `pie.stop`, `editor.command <actionId>`

### 2.3 에디터 UI · 단축키 · 로캘 계약

- **진입점**:
  1. `ConsolePanel` 하단 고정 입력 바 + 자동완성 팝업(`Tab` 완성, `↑`/`↓` 히스토리 또는 후보 이동, `Enter` 실행)
  2. 상단 드롭다운 오버레이(`ConsoleOverlay`): `ShortcutManager`에 `Console.ToggleOverlay`(기본 `` ` `` / `EKeyCode::Grave`, `EShortcutContext::Global`) 등록. `WantTextInput` 충돌 방지는 `ShortcutManager` 중앙 평가 경로를 따른다.
- **로캘**: `Editor/Resources/Data/Localization/Editor.Console.csv` 및 `Editor.Action.csv` 원본 CSV에만 한/영 키를 추가한다(생성 JSON 직접 수정 금지).

### 2.4 Track A 단계별 마일스톤 및 완료 기준

- [x] **A1 — 순수 `ConsoleRegistry` 코어 + `ConsoleRegistryCheck` CTest** (2026-12-15 빌드·CTest 통과)
  - `Engine/Source/Core/Console/` 구현 및 독립 CMake `OBJECT` 타깃 `EngineCoreLeaf` 편입(`Core` Fan-Out 0, 헤더 SCC 0 유지)
  - `ConsoleRegistryCheck` 검증 항목: 따옴표/이스케이프/세미콜론 파싱, bool/int/float/string 범위 검증, `ReadOnly`/`Cheat` 거부, `Owner` 해제 후 stale 콜백 방지, 자동완성 결정적 정렬, 히스토리 중복 억제
- [x] **A2 — `Runtime` 기본 CVar/명령 + `AutoExec.cfg` + 모듈 핫리로드 회귀** (2026-12-15 빌드·CTest 통과)
  - `Runtime` 기본 바인딩(`time.scale`, `r.vsync`, `r.fps.limit`, `r.gpudriven`, `log.level`, `scene.entities`) 연결 및 `Config/AutoExec.cfg` 선택 로드(누락 시 무오류 통과), `ModuleManager`·`ModuleHotReloadManager` 언로드 시 `UnregisterByOwner` 자동 호출
  - `NativeScriptApiCheck` 및 `ConsoleRegistryCheck`에 PCH 비활성 단독 헤더 컴파일 검사 추가
- [x] **A3 — 에디터 `ConsolePanel` 입력 바 + `` ` `` 오버레이 + 비-Shipping Client `--exec`** (2026-12-15 빌드·CTest 통과, 에디터 실환경 수동 검증 대기)
  - `Editor.Console.csv`·`Editor.Action.csv` 추가 및 `AuditLocalization` 신규 위반 0건 확인 (`CommandHint` CSV 따옴표 수정 후 재생성 필요)
  - 실환경 검증(미검증): `ConsolePanel` 및 `` ` `` 오버레이에서 `r.vsync`, `time.scale`, `editor.layout` 실행, PIE 중 토글·입력 격리 확인

---

## 3. Track B 계약: 에디터 내장 ConPTY 터미널

### 3.1 계층별 인터페이스 (`Editor/Source/Terminal/`)

1. **`ITerminalBackend` (OS 프로세스·PTY 추상화)**:
   - 메서드: `Start(TerminalLaunchDesc)`, `WriteInput(std::string_view utf8)`, `Resize(uint16 cols, uint16 rows)`, `PollOutput(std::vector<char>& outBytes)`, `IsAlive()`, `GetExitCode()`, `Terminate()`.
   - **Win32 `ConPtyBackend` 규약**:
     - `CreatePipe` 2쌍 + `CreatePseudoConsole` + `STARTUPINFOEXW`(`PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE`) + `CreateProcessW`(`EXTENDED_STARTUPINFO_PRESENT`).
     - 자식 프로세스를 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`가 설정된 Win32 Job Object에 즉시 할당해 에디터 비정상 종료·패널 닫기 시 좀비 프로세스를 원천 방지한다.
     - 전용 백그라운드 리더 스레드가 출력 파이프를 블로킹 읽기하여 뮤텍스/링 버퍼에 적재하고, UI 스레드는 `PollOutput`으로 비블로킹 드레인한다(프레임당 최대 처리 바이트 상한 적용으로 대량 출력 시 60FPS 보호).
     - **종료 순서 불변식**: 프로세스 종료 신호/대기 → `ClosePseudoConsole(hPC)` → 출력 파이프 EOF로 리더 스레드 자연 종료 → 스레드 `join()` → 파이프 핸들 닫기.
   - 비-Windows 플랫폼: 컴파일은 통과하되 `Start`가 명시적 `Unsupported` 진단을 반환한다.

2. **`TerminalBuffer` (ImGui·OS 비의존 VT100 모델)**:
   - `libvterm`(MIT)을 감싸 셀 그리드 + 스크롤백 링 버퍼(기본 5,000줄) + Alternate Screen Buffer를 관리한다.
   - 셀 단위 속성: UTF-8 코드포인트(또는 클러스터), 표시 폭(`1`=반각, `2`=전각 한글/CJK), 전경/배경 RGBA, 스타일 플래그(Bold/Italic/Underline/Reverse), 커서 위치·가시성·스타일.
   - 마우스 드래그 선택 범위(행·열 시작/끝) → UTF-8 문자열 추출 및 공백 트리밍.

### 3.2 에디터 UI · 폰트 · 입력 · 단축키 계약 (`Editor/Source/ImGui/TerminalPanel/`)

- **고정폭 폰트 슬롯**:
  - `ImGuiManagerStyle`에 터미널 전용 고정폭 `ImFont*` 슬롯을 추가한다(Windows `CascadiaMono.ttf` → `consola.ttf` 폴백 + 한글 글리프 `malgun.ttf` 병합).
  - 모든 셀 좌표는 고정폭 `cellW`, `cellH` 기준으로 계산하고 `ImDrawList`에서 동일 색 연속 텍스트 런을 배칭해 드로우콜을 억제한다.
- **리사이즈 디바운싱**:
  - 가용 픽셀 영역 ÷ `(cellW, cellH)`로 `(cols, rows)`를 계산하며, 연속 드래그 중에는 50ms 디바운스 후 `ResizePseudoConsole` + `TerminalBuffer::Resize`를 동기 호출한다.
- **입력 및 단축키 격리**:
  - 터미널 패널에 포커스가 있을 때 **`EShortcutContext::Terminal`**을 활성화해 일반 에디터 단축키(`W`/`E`/`R`, `Ctrl+Z`, `Ctrl+S`, `Delete`)의 가로채기를 차단한다.
  - 키 변환: 방향키(`\x1b[A`~`D`), Home/End/PgUp/PgDn, Backspace(`\x7f`), Tab(`\t`), Enter(`\r`), `Ctrl+A`~`Z`(`0x01`~`0x1A`).
  - **`Ctrl+C` 정책**: 선택 텍스트가 있으면 클립보드 복사 후 선택 해제, 선택이 없으면 `0x03`(`SIGINT`) 전송.
  - **`Ctrl+V` / `Ctrl+Shift+V` 정책**: 클립보드 UTF-8 텍스트 전송(Bracketed Paste 모드 활성 시 `\x1b[200~`…`\x1b[201~` 래핑).
  - **한글 IME**: `SDL_EVENT_TEXT_INPUT` / ImGui 문자 입력 큐 UTF-8을 그대로 `WriteInput`으로 전달하고 조합 중 문자열은 커서 위치에 인라인 프리뷰 표시.
- **에디터 통합 및 로캘**:
  - 다중 탭 바(`+` 새 탭 `pwsh`/`cmd`, 닫기, 종료 코드 배지, 재시작, 작업 디렉터리 표시).
  - `ShortcutManager` 등록 액션: `Terminal.TogglePanel`(기본 `` Ctrl+` ``), `Terminal.NewTab`, `Terminal.Clear`.
  - 기본 작업 디렉터리: `ProjectSessionManager::GetActiveProjectRoot()` (콘텐츠 브라우저 폴더 우클릭 **"내장 터미널에서 열기"**는 선택 폴더 기준).
  - `Editor/Resources/Data/Localization/Editor.Terminal.csv` 및 `Editor.Action.csv` 원본 CSV에 한/영 키 추가.

### 3.3 Track B 단계별 마일스톤 및 완료 기준

- [x] **B1 — `libvterm` 도입 + `TerminalBuffer` + `TerminalBufferCheck` CTest** (2026-12-15 빌드·CTest 통과)
  - `Editor/CMake/LibVTerm.cmake` (`FetchContent`, `libvterm-0.3.3.tar.gz` MIT, SHA-256 고정) 연결
  - `TerminalBufferCheck` 검증 항목: SGR 16/256/24-bit 색상, 커서 이동·지우기, Alternate Screen 전환/복원, 한글 전각 폭(2셀) 정렬, 스크롤백 링 버퍼 경계, 범위 선택 UTF-8 추출
- [x] **B2 — Win32 `ConPtyBackend` + Job Object + `ConPtySessionCheck` CTest** (2026-12-15 빌드·CTest 통과)
  - `ConPtySessionCheck` 검증 항목: 셸 실행·`echo` 왕복, UTF-8 한글 입출력, `Resize` 연속 호출, 강제 `Terminate` 시 데드락/핸들 누수/좀비 자식 프로세스 0개 확인 (`STARTF_USESTDHANDLES` + `nullptr` 표준 핸들로 부모 리다이렉트 우회 차단)
- [x] **B3 — `TerminalPanel` ImGui UI + 고정폭 폰트 + 단축키/로캘/콘텐츠 브라우저 연동** (2026-12-15 빌드·CTest·`AuditLocalization` 신규 위반 0건 통과)
  - `EShortcutContext::Terminal` + `EditorAction::AllowInTerminal` 격리, `InputManager` 중앙 마우스 입력 준수
- [ ] **B4 — 실환경 TUI 스트레스 검증** (항목 1·2·3·4·6 사용자 확인 완료, 항목 5 미검증)
  - Pass 기준:
    1. [x] `pwsh` 한글 경로·한글 IME 입력 및 `git status`/`cmake` ANSI 컬러 정상 표시
    2. [ ] `claude` / `codex` 등 풀스크린 TUI 실행·커서·스크롤·종료 후 메인 화면 복원 정상 (미검증)
    3. [ ] 10만 줄 연속 출력 중 에디터 UI 멈춤 없음(프레임 예산 드레인 검증) (미검증)
    4. [x] 빠른 창 리사이즈, `Ctrl+C`(복사 vs SIGINT 분기), `Ctrl+V` 붙여넣기, 콘텐츠 브라우저 "내장 터미널에서 열기" 정상
    5. [x] 에디터 종료 후 작업 관리자에서 자식 `pwsh.exe`/`conhost.exe` 잔존 0개

---

## 4. 확정된 의사결정 (2026-12-15)

1. **진행 순서**: **Track B(내장 ConPTY 터미널) 우선 진행 후 Track A(CVar 콘솔)** — 확정
2. **`libvterm` 도입 방식**: **CMake `FetchContent`로 공식 `libvterm-0.3.3.tar.gz`(MIT, SHA-256 검증) 자동 다운로드** — 확정 (로컬 `I:\vcpkg\ports`에 포트 부재 확인)
3. **고정폭 폰트 정책**: **Windows 시스템 폰트 우선 로드 (`CascadiaMono.ttf` → `consola.ttf` + `malgun.ttf` 한글 병합)** — 확정
