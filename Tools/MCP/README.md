# BamEngine MCP Server (`Tools/MCP`)

AI 에이전트(Claude Code, Codex, Antigravity 등)가 **BamEngine**을 제어할 수 있도록 노출하는 통합 MCP(Model Context Protocol) 서버입니다.

## 동작 모드 자동 라우팅

도구 호출마다 `<projectRoot>/.bam/editor-bridge.json`을 읽고 `bridge.ping`으로 생존을 확인합니다.

- **`editor-live`**: 에디터의 **설정 → 일반 → AI Agent Bridge 활성화**가 켜져 있으면 로컬 루프백 JSON-RPC(`127.0.0.1`)로 실행됩니다. 모든 씬 편집이 `SceneEditHistory` Undo/Redo에 기록되며, 뷰포트 캡처 및 PIE 제어를 실시간으로 수행합니다.
- **`offline-cli`**: 에디터가 꺼져 있거나 브릿지가 응답하지 않으면(stale 파일은 삭제하지 않음) 자동으로 오프라인 모드로 폴백하여 `Config/engine-schema.json`, `BamTool`, `Client --screenshot`을 호출합니다.
- 모든 응답에는 `mode: "editor-live" | "offline-cli"` 필드가 포함됩니다.

## 설치 · 빌드 · 테스트

Node.js 20+ 환경에서 실행합니다.

```powershell
cd Tools/MCP
npm install
npm run build
npm test
```

## MCP 클라이언트 등록 및 전송 모드

기본 전송 모드는 로컬 표준 입출력(`stdio`)이며, 원격 클라이언트나 로컬 역프록시 터널 연동을 위해 `--transport http`(`BAM_MCP_TRANSPORT=http`)로 **Streamable HTTP** 서버 모드를 선택 실행할 수 있습니다.

### 1. 로컬 `stdio` 등록 예시 (기본값)

환경 변수 또는 CLI 인자(`--project`, `--engine-root`, `--bamtool`, `--client`)로 대상 프로젝트와 바이너리 경로를 지정할 수 있습니다. (`--bamtool` / `--client`를 생략하면 엔진 빌드 디렉터리에서 자동 탐색합니다.)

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

### 2. Streamable HTTP 모드 실행 및 원격 클라이언트 등록

`--transport http` 지정 시 단일 `BamToolRouter`를 공유하면서 `Mcp-Session-Id` 세션별로 독립된 `McpServer` + `StreamableHTTPServerTransport`를 운용합니다.

| CLI 인자 | 환경 변수 | 기본값 | 설명 |
| --- | --- | --- | --- |
| `--transport` | `BAM_MCP_TRANSPORT` | `stdio` | 전송 모드 선택 (`stdio` 또는 `http`) |
| `--host` | `BAM_MCP_HOST` | `127.0.0.1` | HTTP 바인딩 호스트 (비루프백 바인딩 시 인증 토큰 필수) |
| `--port` | `BAM_MCP_PORT` | `3333` | HTTP 바인딩 포트 (`0` 지정 시 OS 임시 포트 할당) |
| `--http-path` | `BAM_MCP_PATH` | `/mcp` | Streamable HTTP 엔드포인트 경로 |
| `--auth-token` | `BAM_MCP_AUTH_TOKEN` | 없음 | `Authorization: Bearer <token>` 인증 토큰 (SHA-256 타이밍 안전 비교) |
| `--allow-unauthenticated-remote` | `BAM_MCP_ALLOW_UNAUTHENTICATED_REMOTE` | `false` | 비루프백 호스트 무인증 바인딩 강제 허용 (비권장) |
| — | `BAM_MCP_SESSION_TTL_MS` | `1800000` (30분) | 유휴 HTTP 세션 자동 만료 시간(ms) |
| — | `BAM_MCP_MAX_SESSIONS` | `32` | 동시 활성 HTTP 세션 최대 수 (초과 시 `503` 반환) |

```powershell
# 로컬 루프백(127.0.0.1:3333)에서 Bearer 토큰을 걸고 Streamable HTTP 서버 기동
node Tools/MCP/dist/src/index.js --transport http --host 127.0.0.1 --port 3333 --auth-token "<비밀-토큰>"
```

원격 접속이 필요한 경우 서버는 `127.0.0.1`에 바인딩한 뒤 로컬 HTTPS 터널(Cloudflare Tunnel 등)로 포워딩하고, 클라이언트 설정의 `serverUrl`(Antigravity `mcp_config.json`) 또는 `httpUrl`(Gemini CLI `settings.json`)에 엔드포인트 주소(`/mcp`)와 `Authorization: Bearer <비밀-토큰>` 헤더를 등록합니다.

## 제공 도구 (16종)

| 분류 | 도구명 | 설명 |
| --- | --- | --- |
| 탐색 | `get_component_schema` | `engine-schema.json` 컴포넌트/타입/Enum 스키마 조회 |
| 탐색 | `list_assets` | `Assets/` 하위를 `Project://` URI 목록으로 조회 |
| 탐색 | `get_editor_state` | 에디터 연결 상태, 현재 씬, Dirty, PIE, Undo 가능 여부 조회 |
| 조회 | `get_scene_hierarchy` | 씬 엔티티 계층 및 부착 컴포넌트 목록 조회 |
| 조회 | `inspect_entity` | 특정 엔티티의 직렬화된 컴포넌트 데이터 전체 조회 |
| 조회 | `get_recent_logs` | 실시간 에디터 로그 링 버퍼 또는 `Logs/*.log` tail 조회 |
| 편집 | `create_entity` | 엔티티 생성 (온라인: Undo 지원 / 오프라인: `BamTool patch-scene`) |
| 편집 | `delete_entity` | 엔티티 삭제 |
| 편집 | `reparent_entity` | 부모 변경 (순환 계층 자동 거부) |
| 편집 | `add_component` | 컴포넌트 부착 및 초기 프로퍼티 적용 |
| 편집 | `patch_component` | 컴포넌트 부분 패치 (오타 키 Fail-Loud + `validProperties` 반환) |
| 편집 | `instantiate_prefab` | `.bamprefab.json` 인스턴스화 |
| 저장 | `save_scene` | 에디터 씬 문서 저장 |
| 검증 | `validate_scene` | 씬 아카이브/누락 리소스 검증 |
| 관찰 | `capture_viewport` | Scene/Game 뷰포트 PNG 캡처 + MCP 이미지 블록 반환 |
| 제어 | `control_pie` | PIE `play` / `stop` / `pause` / `resume` / `step` (온라인 전용) |
