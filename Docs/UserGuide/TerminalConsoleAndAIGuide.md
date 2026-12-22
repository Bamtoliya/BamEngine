# 터미널, 개발자 콘솔 및 AI(MCP) 연동 가이드

[목차](README.md)

> 검토 커밋: `8bc991212` (`feat/ai-agent-and-terminal`, `main` `9f25ba983` 기준 리베이스) / 날짜: 2026-12-15 / 검증 수준: 코드 확인 + 사용자 실환경 일부 검증 (미검증 항목은 6절에 분리 명시)

> **최신 동기화 (2026-12-23):** [현재 변경 대조 및 실습/검증 범위](#2026-12-23-최신-구현-대조-b75a19b5). 이 절이 변경된 부분에 우선하며 아래 원 작성 기준과 과거 검증 기록은 유지한다.

---

## 1. 개요: 3가지 도구의 역할 구분

BamEngine은 목적과 실행 계층이 다른 3가지 CLI/AI 도구를 제공합니다. 작업에 맞는 도구를 선택해 조합하면 에디터 안에서 코드 수정·엔진 튜닝·AI 자동화를 한 흐름으로 처리할 수 있습니다.

| 도구 | 진입점 | 실행 대상 | 주 용도 |
| --- | --- | --- | --- |
| **개발자 콘솔 (CVar / Command)** | 에디터 `` ` `` 오버레이, `Client --exec` | 엔진 내부 `ConsoleRegistry` (C++ 인프로세스) | 런타임 CVar 조회·변경(`time.scale`, `r.vsync` 등), PIE·레이아웃 제어, `AutoExec.cfg` 자동 설정 |
| **에디터 내장 ConPTY 터미널** | 에디터 `` Ctrl+` ``, 콘텐츠 브라우저 우클릭 → `내장 터미널에서 열기` | Windows ConPTY 실제 셸 (`pwsh` / `powershell` / `cmd`) | Git, CMake, Python 스크립트, `claude` / `codex` 같은 외부 AI CLI를 에디터 내부 탭에서 직접 실행 |
| **AI 에이전트 MCP 서버 (`Tools/MCP`)** | 외부 AI 클라이언트(Claude Code, Codex, Antigravity 등)의 MCP 설정 | **Live**: 에디터 로컬 브릿지(`127.0.0.1`)<br>**Offline**: `engine-schema.json` + `BamTool` + `Client` | AI가 리플렉션 스키마 조회, 씬/엔티티 편집(Undo 지원), 씬 검증, 뷰포트 PNG 캡처, PIE 제어를 직접 수행 |

---

## 2. 개발자 콘솔 & CVar 사용법

### 2.1 여는 방법

1. **상단 드롭다운 오버레이 (에디터 전역)**: 에디터에서 `` ` ``(백틱) 키를 눌러 열고 닫습니다. 텍스트 입력창이나 내장 터미널에 포커스가 있을 때는 열리지 않습니다. (기존 `Console` 패널은 순수 로그 뷰어로 유지됩니다.)
2. **Client 시작 시 자동 실행 (비-Shipping 빌드)**:
   ```powershell
   Client.exe --project "I:\BamtoliyaGithub\BamEngine" --exec "r.vsync false" --exec "r.fps.limit 120"
   ```
   - `--exec`는 여러 번 지정할 수 있으며, 런타임 초기화 직후 순서대로 실행됩니다.
3. **시작 설정 파일 (`Config/AutoExec.cfg`)**:
   - 프로젝트 루트의 `Config/AutoExec.cfg`가 존재하면 `Runtime::Initialize` 시 자동으로 실행됩니다(파일이 없어도 오류로 처리하지 않음).

### 2.2 입력 문법 및 조작

- **자동완성**: `Tab` 키로 접두사 후보(최대 8개, 결정적 사전순)를 순환·완성합니다.
- **히스토리**: `↑` / `↓` 키로 최근 실행 명령(최대 200건)을 탐색합니다.
- **다중 명령 / 주석 / 따옴표**:
  - `;`로 한 줄에 여러 명령을 이어 실행할 수 있습니다. 예: `r.vsync false; r.fps.limit 120`
  - `#` 또는 `//` 이후는 주석으로 무시됩니다(`AutoExec.cfg`에서도 동일).
  - 공백이 포함된 인자는 `"..."`로 감싸며 `\"` 이스케이프를 지원합니다.
- **CVar 조회/설정**:
  - 값 조회: `<cvar 이름>` (예: `r.fps.limit`)
  - 값 변경: `<cvar 이름> <값>` (예: `r.fps.limit 120`, `r.vsync false`)

### 2.3 내장 명령 및 주요 CVar 목록 (코드 확인)

**코어 내장 명령 (`Engine::ConsoleRegistry`)**

| 명령 | 사용법 | 설명 |
| --- | --- | --- |
| `help` | `help [이름]` | 전체 또는 특정 명령/CVar 도움말 출력 |
| `find` | `find <키워드>` | 이름/설명에 키워드가 포함된 명령·CVar 검색 |
| `cvar.list` | `cvar.list [접두사]` | 등록된 CVar 목록 및 현재 값 출력 |
| `cvar.reset` | `cvar.reset <이름>` | CVar를 기본값으로 복원 |
| `exec` | `exec <경로>` | `.cfg` 스크립트 파일 실행 |
| `clear` | `clear` | 콘솔 출력 버퍼 비우기 |

**엔진 런타임 바인딩 (`ConsoleBindings.cpp`)**

| 이름 | 종류 | 범위 / 사용법 | 설명 |
| --- | --- | --- | --- |
| `time.scale` | CVar (`Cheat`) | `0.0` ~ `10.0` (기본 `1.0`) | 전역 시뮬레이션 시간 배율 |
| `r.vsync` | CVar (`Archive`) | `true` / `false` | 스왑체인 수직 동기화 토글 |
| `r.fps.limit` | CVar (`Archive`) | `0` ~ `1000` (`0` = 무제한) | 목표 FPS 상한 |
| `r.gpudriven` | CVar | `true` / `false` | GPU 프러스텀 컬링 + 간접 드로우 토글 |
| `log.level` | 명령 | `log.level [category] <trace\|info\|warn\|error\|fatal>` | 런타임 최소 로그 레벨 변경 |
| `scene.entities` | 명령 | `scene.entities [filter]` | 활성 씬 엔티티의 영구 ID·이름 목록 조회 |

**에디터 전용 명령 (`ConsoleOverlay.cpp`)**

| 명령 | 사용법 | 설명 |
| --- | --- | --- |
| `editor.layout` | `editor.layout <default\|2d_tilemap\|wide_viewport\|scripting_graph>` | 내장 에디터 도킹 레이아웃 프리셋 적용 (`2d`, `wide`, `graph` 별칭 허용) |
| `pie.start` | `pie.start` | PIE 시작 또는 일시정지 해제 |
| `pie.stop` | `pie.stop` | PIE 정지 후 편집 모드 복귀 |
| `editor.command` | `editor.command <actionId>` | `ShortcutManager`에 등록된 에디터 액션 실행 |

> **참고**: `ReadOnly` 플래그가 붙은 CVar는 런타임 수정이 거부되며, `Cheat` 플래그(`time.scale` 등)는 Shipping 빌드에서 차단됩니다. 게임 모듈 DLL이 언로드·핫리로드되면 해당 모듈이 등록한 CVar/명령은 `Owner` 기준으로 자동 해제됩니다.

---

## 3. 에디터 내장 ConPTY 터미널 사용법

### 3.1 여는 방법 및 기본 단축키

| 동작 | 단축키 / 진입 경로 | 비고 |
| --- | --- | --- |
| 터미널 패널 열기·포커스 / 닫기 토글 | `` Ctrl+` `` | 에디터 전역 + 터미널 포커스 중에도 동작 (`AllowInTerminal = true`) |
| 새 터미널 탭 열기 | `Ctrl+Shift+T` (터미널 포커스 시) 또는 상단 `+` 버튼 | 셸 프로필 선택: `pwsh` / `powershell` / `cmd` |
| 현재 탭 화면 지우기 | `Ctrl+Shift+L` (터미널 포커스 시) 또는 우클릭 → 지우기 | 스크롤백 포함 화면 초기화 |
| 특정 폴더에서 바로 열기 | 콘텐츠 브라우저 폴더 우클릭 → **내장 터미널에서 열기** | 해당 폴더를 작업 디렉터리로 새 탭 생성 |
| 컨텍스트 메뉴 | 터미널 캔버스 우클릭 | 복사, 붙여넣기, 화면 지우기, 세션 재시작 |

### 3.2 입력 격리 및 복사/붙여넣기 규칙

- **에디터 단축키 격리**: 터미널 캔버스에 포커스가 있는 동안 `W`/`E`/`R`, `Delete`, `Ctrl+Z` 같은 일반 에디터 단축키는 차단되고 셸로 전달됩니다. `AllowInTerminal = true`가 지정된 액션(기본값 `` Ctrl+` ``)만 예외로 통과합니다.
- **`Ctrl+C` 동작 분기**:
  - 마우스 드래그로 텍스트가 선택되어 있으면 → **클립보드로 복사** (선택 해제)
  - 선택 영역이 없으면 → 실행 중인 프로세스에 **`SIGINT`(`\x03`) 전송**
- **`Ctrl+V` 붙여넣기**: 클립보드 텍스트를 Bracketed Paste 시퀀스로 전달해 여러 줄 붙여넣기 시 의도치 않은 즉시 실행을 방지합니다.
- **한글 및 고정폭 폰트**: Windows 시스템 폰트(`CascadiaMono.ttf` → 미설치 시 `consola.ttf` + `malgun.ttf` 병합)를 사용하며, 한글 IME 조합 중에는 커서 위치에 인라인 프리뷰가 표시됩니다.
- **종료 안정성**: 모든 ConPTY 자식 프로세스는 Windows Job Object(`KILL_ON_JOB_CLOSE`)에 묶여 있어 에디터 종료 시 좀비 `pwsh.exe`/`conhost.exe`가 남지 않습니다.

### 3.3 내장 터미널에서 AI CLI 실행하기

내장 터미널은 실제 Windows ConPTY 세션이므로, 별도 외부 터미널을 띄우지 않고 에디터 하단 탭에서 `claude`, `codex`, `gemini` 등의 CLI 에이전트를 바로 실행할 수 있습니다. 아래 4절의 MCP 연결을 함께 켜두면, **에디터 안에서 AI CLI에 지시 → AI가 MCP로 현재 열린 씬을 실시간 수정 → 뷰포트에서 즉시 확인 및 `Ctrl+Z`로 되돌리기** 흐름이 한 화면에서 완결됩니다.

---

## 4. AI 에이전트 MCP 연결 및 사용법

### 4.1 선행 준비 (최초 1회)

1. **Node.js 20+** 설치 확인 (`node -v`).
2. **엔진 및 도구 빌드** (사용자가 직접 실행):
   - `Engine` 타깃을 빌드하면 `Config/engine-schema.json`이 자동 생성·갱신됩니다.
   - 오프라인 폴백까지 쓰려면 `BamTool`과 `Client` 타깃도 함께 빌드해 둡니다.
3. **MCP 서버 설치 및 빌드**:
   ```powershell
   cd I:\BamtoliyaGithub\BamEngine\Tools\MCP
   npm install
   npm run build
   npm test
   ```
   - `npm test`에서 `2/2 pass`가 출력되면 준비 완료입니다.

### 4.2 실시간 에디터 브릿지 활성화 (`editor-live` 모드)

보안을 위해 에디터 실시간 브릿지는 **기본값이 OFF**입니다. 아래 두 방법 중 하나로 활성화합니다.

- **방법 A (에디터 UI 설정)**: 에디터 상단 `편집 → 설정 → 일반`에서 **AI Agent Bridge 활성화** 토글을 켭니다.
- **방법 B (CLI 실행 플래그)**: 에디터 실행 시 `--enable-bridge` 플래그를 전달합니다.

브릿지가 켜지면 에디터는 로컬 루프백(`127.0.0.1`)의 임시 포트에 바인딩하고, 프로젝트 루트에 `<projectRoot>/.bam/editor-bridge.json`을 생성합니다(64-hex 일회성 토큰 포함, 에디터 종료 시 자동 삭제).

- **자동 라우팅**: MCP 서버는 도구 호출마다 `.bam/editor-bridge.json`을 읽고 `bridge.ping`을 확인합니다.
  - 응답 성공 → **`editor-live`** 모드 (실시간 에디터 제어, 모든 씬 편집이 `SceneEditHistory` Undo 스택에 기록됨)
  - 에디터 미실행 / 브릿지 OFF / 응답 불가 → **`offline-cli`** 모드로 자동 폴백 (`engine-schema.json`, `BamTool.exe`, `Client.exe` 호출; stale discovery 파일은 삭제하지 않음)
- 모든 MCP 도구 응답 JSON에는 `"mode": "editor-live"` 또는 `"mode": "offline-cli"`가 포함됩니다.

### 4.3 MCP 클라이언트 등록 방법

Claude Code, Codex, Cursor, Antigravity 등 stdio MCP를 지원하는 클라이언트 설정 파일에 아래 항목을 추가합니다. (경로는 실제 저장소/워크트리 위치에 맞게 조정하세요.)

```json
{
  "mcpServers": {
    "bamengine": {
      "command": "node",
      "args": [
        "I:/BamtoliyaGithub/BamEngine/Tools/MCP/dist/src/index.js",
        "--project",
        "I:/BamtoliyaGithub/BamEngine"
      ],
      "env": {
        "BAM_ENGINE_ROOT": "I:/BamtoliyaGithub/BamEngine"
      }
    }
  }
}
```

**지원 CLI 인자 및 환경 변수 (`Tools/MCP/src/config.ts` 기준)**

| CLI 인자 | 대응 환경 변수 | 설명 |
| --- | --- | --- |
| `--project <dir>` | `BAM_PROJECT_ROOT` | 대상 게임 프로젝트 루트 (`.bam/editor-bridge.json`, `Assets/`, `Config/` 기준) |
| `--engine-root <dir>` | `BAM_ENGINE_ROOT` | BamEngine 루트 (`Config/engine-schema.json` 및 `out/build/.../bin` 자동 탐색 기준) |
| `--bamtool <path>` | `BAM_TOOL_PATH` | `BamTool.exe` 명시 경로 (생략 시 빌드 디렉터리 자동 탐색) |
| `--client <path>` | `BAM_CLIENT_PATH` | `Client.exe` 명시 경로 (생략 시 빌드 디렉터리 자동 탐색) |
| — | `BAM_BRIDGE_TIMEOUT_MS` | 실시간 브릿지 RPC 타임아웃(ms, 기본 `20000`) |
| — | `BAM_CLI_TIMEOUT_MS` | 오프라인 `BamTool`/`Client` 타임아웃(ms, 기본 `60000`) |

> **다른 게임 프로젝트를 열 때**: `--project`를 해당 게임 프로젝트 폴더로 지정하고 `--engine-root`만 BamEngine 루트로 유지하면 됩니다. 새 프로젝트를 에디터에서 생성할 때 `AGENTS.md`, `Docs/GameQuickReference.md`, `Config/engine-schema.json` 사본이 자동으로 함께 생성됩니다.

### 4.4 제공 MCP 도구 (초기 42종 목록 및 최신 동적 확장)

| 분류 | 도구명 | 동작 모드 | 설명 |
| --- | --- | --- | --- |
| 탐색 | `get_component_schema` | 공통 | `engine-schema.json`에서 컴포넌트·타입·Enum 스키마 조회 |
| 탐색 | `list_assets` | 공통 | `Assets/` 하위를 `Project://` URI로 목록 조회 |
| 탐색 | `get_editor_state` | 공통 | 현재 연결 모드, 열린 씬, Dirty, PIE 상태, Undo 가능 여부, 카메라 상태 조회 |
| 에셋 | `read_asset` | Offline(디스크) | `Assets/` 내 텍스트·JSON 에셋 읽기 (최대 2MB, 경로 탈출 차단) |
| 에셋 | `write_asset` | Offline(디스크) | `Assets/` 내 텍스트·JSON 에셋 원자적 쓰기 (`.json` 구문 검증) |
| 에셋 | `validate_asset` | Live / Offline | 에셋 파일 존재·형식·JSON 구문 검증 |
| 에셋 | `reload_asset` | Live 전용 | 마테리얼·텍스처·메시·타임라인·터레인 레이어·폴리지·물리 재질·로컬라이제이션·`.hlsl` 라이브 핫리로드 |
| 에셋 | `reimport_asset` | Live 전용 | 직접 에셋 또는 `.bamimport.json` 사이드카의 원본 에셋 재임포트/리로드 |
| 에셋 | `check_shader` | Live 전용 | `.hlsl`/`.hlsli` 재컴파일 전후 로그 델타 진단 또는 `.bamshader.json` JSON 검증 |
| 조회 | `get_scene_hierarchy` | Live / Offline | 엔티티 계층(부모·자식) 및 부착 컴포넌트 목록 조회 |
| 조회 | `inspect_entity` | Live / Offline | 특정 영구 ID 엔티티의 직렬화된 컴포넌트 데이터 전체 조회 |
| 조회 | `get_recent_logs` | Live / Offline | 에디터 실시간 로그 링 버퍼(최대 1024건) 또는 `Logs/*.log` 조회 |
| 조회 | `get_editor_stats` | Live 전용 | FPS, 델타타임, `TimeScale`, PIE 상태, 엔티티 수, RHI 드로우콜·프레임 통계 조회 |
| 조회 | `raycast_scene` | Live 전용 | 씬 물리 레이캐스트(`PhysicsSystem::Raycast`/`RaycastAll`)로 히트 엔티티·좌표·노멀 조회 |
| 조회 | `get_entity_bounds` | Live 전용 | 엔티티의 월드 AABB(`min`, `max`, `center`, `extents`) 조회 |
| 편집 | `create_entity` | Live(Undo) / Offline | 새 엔티티 생성 |
| 편집 | `delete_entity` | Live(Undo) / Offline | 영구 ID로 엔티티 삭제 |
| 편집 | `reparent_entity` | Live(Undo) / Offline | 부모 변경 (`0`이면 루트로 분리, 순환 계층 자동 거부) |
| 편집 | `add_component` | Live(Undo) / Offline | 리플렉션 등록 컴포넌트 부착 및 초기값 적용 |
| 편집 | `patch_component` | Live(Undo) / Offline | 특정 프로퍼티 부분 패치 (존재하지 않는 키는 `UNKNOWN_PROPERTY` + `validProperties` 반환) |
| 편집 | `remove_component` | Live(Undo) / Offline | 엔티티에서 리플렉션 컴포넌트 제거 |
| 편집 | `batch_scene_ops` | Live(Undo 1회) / Offline | 여러 씬 편집 연산을 원자적으로 일괄 실행 |
| 편집 | `instantiate_prefab` | Live(Undo) / Offline | `.bamprefab.json` 인스턴스화 |
| 편집 | `create_prefab` | Live 전용 | 엔티티(서브트리)를 `.bamprefab.json`으로 저장 |
| 편집 | `duplicate_entity` | Live(Undo) 전용 | 엔티티(서브트리) 복제 |
| 편집 | `select_entities` | Live 전용 | 에디터 선택 엔티티 설정 |
| 편집 | `undo_redo` | Live 전용 | `undo` / `redo` 다중 스텝 실행 |
| 씬 | `save_scene` | Live 전용 | 현재 에디터 씬 저장 (선택적으로 프로젝트 상대 경로 지정 가능) |
| 씬 | `open_scene` | Live 전용 | 에디터에서 다른 `.bamscene.json` 열기 (`SCENE_DIRTY` 보호, 로딩 대기) |
| 검증 | `validate_scene` | Live / Offline | 씬 아카이브·스키마·누락 리소스 검증 |
| 관찰 | `capture_viewport` | Live / Offline | Scene/Game 뷰포트(Live) 또는 `Client --screenshot`(Offline) PNG 캡처 + base64 이미지 블록 반환 |
| 관찰 | `get_viewport_camera` | Live 전용 | Scene 뷰포트 카메라 위치·방향·회전·투영 모드·FOV·클립 평면·이동 속도 조회 |
| 관찰 | `set_viewport_camera` | Live 전용 | Scene 뷰포트 카메라 이동·주시(`target`/`entityId`) 및 회전·투영·FOV·클립 평면·속도 제어 |
| 관찰 | `get_viewport_debug_options` | Live 전용 | 뷰포트 그리드·콜라이더·기즈모·NavGrid/NavMesh·실시간·RT 프리뷰·채널 필터 상태 조회 |
| 관찰 | `set_viewport_debug_options` | Live 전용 | 뷰포트 디버그 오버레이 및 렌더 타겟/채널 프리뷰 토글 |
| 제어 | `control_pie` | Live 전용 | PIE `play` / `stop` / `pause` / `resume` / `step` 제어 |
| 제어 | `inject_pie_input` | Live 전용 | PIE 실행 중 가상 키보드·마우스 입력(`InputManager` Virtual Input) 주입 |
| 제어 | `set_time_scale` | Live 전용 | `Engine::TimeManager` 전역 시간 배속(`0.0..10.0`) 설정 |
| 지형 | `terrain_get_info` | Live 전용 | 씬 내 `TerrainComponent`/`LandscapeComponent` 정보 조회 |
| 지형 | `terrain_sample_height` | Live 전용 | 월드 XZ 좌표의 지형 높이·속성 샘플링 |
| 지형 | `terrain_sculpt` | Live(Undo) 전용 | 지형 브러시 스컬프팅 (`raise`/`lower`/`smooth`/`flatten`/`noise`/`terrace`/`erode`/`pinch`/`clay`) |
| 지형 | `terrain_paint_layer` | Live(Undo) 전용 | 지형 스플랫 레이어 페인팅 |

### 4.5 실전 활용 워크플로우 예시

**시나리오 A: 에디터 안에서 AI와 실시간 씬 작업 (추천)**
1. 에디터 실행 후 `설정 → 일반 → AI Agent Bridge 활성화`를 켭니다.
2. `` Ctrl+` ``로 내장 터미널을 열고, MCP(`bamengine`)가 등록된 AI CLI(예: `claude` 또는 `codex`)를 실행합니다.
3. AI에게 예를 들어 다음과 같이 요청합니다:
   - *"현재 씬의 엔티티 구조를 확인하고(`get_scene_hierarchy`), `TransformComponent` 스키마를 조회한 뒤(`get_component_schema`), `HeroLight` 엔티티를 만들어 `Engine::LightComponent`를 붙이고 Scene 뷰포트를 캡처해(`capture_viewport`) 확인해 줘."*
4. 결과가 마음에 들지 않으면 에디터에서 바로 **`Ctrl+Z`**로 AI가 만든 변경을 되돌립니다.

**시나리오 B: 에디터 없이 오프라인 자동 검증·캡처**
- 에디터를 켜지 않은 상태에서도 AI가 `validate_scene`, `inspect_entity`, `patch_component`(`dryRun: true`로 사전 검증 가능), `capture_viewport`(내부적으로 `Client.exe --frames ... --screenshot ... --log-json ... --exit` 실행)를 호출해 씬 오류와 렌더링 결과를 자동 점검할 수 있습니다.
- 터미널에서 직접 CLI를 호출할 수도 있습니다:
  ```powershell
  # 오프라인 씬 검증
  BamTool.exe validate-scene --scene "Project://Scenes/BL_Material.bamscene.json" --project "I:\BamtoliyaGithub\BamEngine"

  # 오프라인 GPU 스크린샷 캡처 + JSON 로그
  Client.exe --project "I:\BamtoliyaGithub\BamEngine" --scene "Project://Scenes/BL_Material.bamscene.json" `
    --frames 10 --width 1280 --height 720 `
    --screenshot "I:\BamtoliyaGithub\BamEngine\Saved\Screenshots\check.png" `
    --log-json "I:\BamtoliyaGithub\BamEngine\Saved\Screenshots\check.json" --exit
  ```

---

### 4.6 동적 패널·플러그인 명령 (2026-12-23 추가)

기존 씬 편집뿐 아니라 리소스 에디터도 MCP에서 조작할 수 있다. 현재 명령 수와 이름은 연결된 에디터 및 활성 플러그인에 따라 달라진다.

1. `get_editor_state`에서 `editor-live`인지 확인한다.
2. `list_editor_commands`로 현재 명령과 JSON Schema를 확인한다. 예: `editor.ui.open_asset`, `editor.ui.history`, `editor.ui.capture_preview`, `timeline.edit_timing_pin`.
3. `invoke_editor_command`에 조회한 `method`와 스키마에 맞는 `params`를 전달한다. 동적 도구 목록을 지원하는 클라이언트는 네이티브 도구 이름(예: `editor_ui_open_asset`)으로 직접 호출할 수도 있다.
4. 복제한 타임라인 리소스를 열고 Timing Warp 키를 변경한 후 프리뷰를 캡처한다. 해당 패널의 이력(Undo/Redo)으로 원복하고 Dirty 상태를 확인한다. 씬 이력과 리소스 문서 이력은 구분한다.
5. 저장은 결과를 검토한 뒤 명시적으로 요청한다. `PANEL_BUSY` 또는 `UNSAVED_CHANGES_BLOCK`이 반환되면 진행 중인 편집·저장 여부를 먼저 UI에서 해결한다.

[2026-12-23 M0~M5 검증 기록](../Plans/Editor/EditorBridgeAndPluginMcpPlan.md)은 실제 Editor/MCP 연결에서 정적 59종과 동적 29종이 노출된 한 구성을 기록한다. 모든 프로젝트에서 88개로 고정된다는 뜻은 아니다. 오프라인에서는 라이브 명령 실행이 불가능하며 매니페스트의 요약만 조회될 수 있다. 연결 방법·보안 설정은 [MCP 서버 README](../../Tools/MCP/README.md)를 참조한다.

**추가 실환경 시연 (2026-12-23, Windows Release)**: [파티클 에디터 방출률 변경·Undo](DemoAndTutorials.md#실제-시연-자료). 실제 stdio MCP 연결에서 76개 도구(정적 59, 동적 17)를 조회했다. 현재 프로젝트에서는 일부 타임라인·AI·Render Graph 패널이 비활성화되어 있어 해당 도구까지 이번 촬영으로 검증하지 않았다. 원본 리소스의 방출률을 65 → 195로 일시 변경하고 패널 이력으로 65, Dirty=false를 확인했다.

## 5. 제약 및 문제 해결

| 증상 | 원인 | 해결 방법 |
| --- | --- | --- |
| 에디터가 켜져 있는데 MCP가 `offline-cli`로 응답함 | ① 에디터 설정의 `AI Agent Bridge 활성화`가 꺼져 있음<br>② MCP `--project` 경로와 에디터가 연 프로젝트 루트가 다름 | ① `편집 → 설정 → 일반`에서 브릿지 토글 ON 확인<br>② `<projectRoot>/.bam/editor-bridge.json` 파일 존재 여부와 `--project` 경로 일치 확인 |
| `patch_component`가 `UNKNOWN_PROPERTY`로 실패 | 리플렉션에 없는 프로퍼티 이름을 전달함 (Fail-Loud 정책) | 응답의 `validProperties` 또는 `get_component_schema`로 정확한 필드명 확인 후 재시도 |
| `save_scene` / `control_pie` 호출 실패 | 오프라인 모드에서는 지원하지 않는 Live 전용 도구이거나, PIE 실행 중 씬 편집이 차단됨 | 에디터 브릿지를 켜고(`get_editor_state`로 `mode: "editor-live"` 확인), 편집 도구는 Edit 모드에서 호출 |
| 편집 도구가 `UNSUPPORTED_IN_LIVE_MODE`로 실패 | 에디터 브릿지 연결 중에 `dryRun` 또는 `scenePath`를 전달함 (둘 다 오프라인 전용) | 열린 씬을 편집하려면 두 인자를 빼고, 미리 검증하거나 다른 씬 파일을 고치려면 에디터를 닫고 호출 |
| 콘솔 UI 문구가 키 이름 그대로 표시됨 | CSV 수정 후 로캘 JSON이 재생성되지 않음 | `cmake --build <buildDir> --target GenerateLocalization` 실행 |
| 내장 터미널에서 `pwsh` 탭이 열리지 않음 | PowerShell 7(`pwsh.exe`)이 시스템 PATH에 없음 | 터미널 탭 드롭다운에서 `powershell` 또는 `cmd` 선택 |
| `Client --screenshot` 실행 시 씬 로드 실패 | 워크트리에서 실행하며 `--project`를 지정하지 않아 리소스를 찾지 못함 | 실제 `Assets/`가 있는 경로를 `--project "<프로젝트 경로>"`로 명시 |

---

## 6. 검증 현황 및 미검증 항목

- **검증 완료 (2026-12-15 사용자 빌드·실행 보고 기준)**:
  - CTest 통과: `ReflectionExample`, `BamToolCheck`(7/7), `ClientStartupCheck`, `VirtualPathCheck`, `GameTemplateCheck`, `EditorBridgeCheck`, `EditorSettingsCheck`, `TerminalBufferCheck`, `ConPtySessionCheck`, `ShortcutManagerCheck`, `ConsoleRegistryCheck`, `NativeScriptApiCheck`.
  - MCP 서버: `Tools/MCP` `npm install`·`npm run build`·`npm test`(2/2) 통과, stdio `initialize` / `tools/list` 16종 도구 노출 확인.
  - 실환경 확인: `Client` 1280×720 GPU PNG 캡처 + JSON 로그, Live Editor Bridge `scene.create_entity` + `Ctrl+Z` 원복, 내장 터미널 `` Ctrl+` `` 토글·`pwsh`·한글 IME·`git status` ANSI 컬러·단축키 격리·`Ctrl+C`/`Ctrl+V`·콘텐츠 브라우저 우클릭 실행·종료 후 좀비 프로세스 0개.
- **미검증 항목**:
  - `main`(`9f25ba983`) 리베이스(`8bc991212`) 이후 전체 빌드·CTest 재실행
  - 외부 MCP 클라이언트(Claude Code / Codex / Antigravity)의 실제 라이브 연결 E2E 및 `viewport.capture` / `control_pie` / 상태 게이트 실환경 호출
  - 내장 터미널의 풀스크린 TUI(`claude`/`codex`) 화면 복원 및 대량 출력 스트레스 테스트
  - 실환경 `` ` `` 오버레이 제목 표시·`editor.layout` 명령 입력 및 `Client --exec` 실실행, Release 빌드

---

## 7. 관련 소스 및 문서

- **설계·계획 문서**:
  - [AI 에이전트 연동 계획 (계획 40번)](../Plans/Core/AIAgentIntegrationPlan.md)
  - [개발자 콘솔 및 내장 터미널 계획 (계획 41번)](../Plans/Editor/DeveloperConsoleAndTerminalPlan.md)
  - [구현 기록](../History/ImplementationLog.md)
- **핵심 소스**:
  - MCP 서버: `Tools/MCP/README.md`, `Tools/MCP/src/config.ts`, `Tools/MCP/src/index.ts`, `Tools/MCP/src/router.ts`
  - 에디터 브릿지: `Editor/Source/Automation/Public/EditorBridgeService.h`, `Editor/Source/Automation/Private/EditorBridgeServer.cpp`
  - 오프라인 CLI: `Tools/BamTool/main.cpp`, `Client/Source/ClientCliOptions.h`
  - 개발자 콘솔: `Engine/Source/Core/Console/Public/ConsoleRegistry.h`, `Engine/Source/Runtime/Private/ConsoleBindings.cpp`, `Editor/Source/ImGui/ConsoleOverlay/Private/ConsoleOverlay.cpp`
  - 내장 터미널: `Editor/Source/Terminal/Public/TerminalSession.h`, `Editor/Source/ImGui/TerminalPanel/Private/TerminalPanel.cpp`, `Editor/Source/Shortcut/Private/EditorActionRegistry.cpp`

## 2026-12-23 최신 구현 대조 (b75a19b5)

M3~M5의 특정 검증 구성은 59 정적 + 29 동적 = 88종, 재촬영 구성은 59 + 17 = 76종이었다. 현재 세션에서 listTools 및 list_editor_commands로 실제 스키마를 확인하고 임의 개수·활성 패널·권한을 가정하지 않는다. `r.LightingDebug` 0~26 및 `r.DX12SerializeFrame` 진단은 [렌더링 깜빡임 검증](../Testing/RenderingFlickerDiagnostics.md), 비디오·GIF는 [시연 가이드](DemoAndTutorials.md).
