# BamEngine MCP Server (`Tools/MCP`)

AI 에이전트(Claude Code, Codex, Antigravity 등)가 **BamEngine**을 제어할 수 있도록 노출하는 통합 MCP(Model Context Protocol) 서버입니다.

## 동작 모드 및 프로젝트 자동 인식

도구 호출마다 현재 대상 프로젝트의 `<projectRoot>/.bam/editor-bridge.json`을 읽고 `bridge.ping`으로 생존을 확인합니다.

- **실행 중 에디터 자동 인식**: 현재 `projectRoot`에 실행 중인 에디터가 없으면, 에디터가 게시한 사용자 전역 브릿지 레지스트리(`%LOCALAPPDATA%\BamEngine\bridges\bridge-*.json`)와 인접 프로젝트 디렉터리(`../BamEngineProjects/*`, `BAM_PROJECTS_DIR`)를 자동 스캔해 실행 중인 에디터의 프로젝트로 자동 전환합니다. (`--strict-project` 또는 `--no-auto-discover`로 비활성화 가능)
- **런타임 프로젝트 전환**: `list_projects`로 실행 중인 에디터 및 로컬 프로젝트 목록을 조회하고, `select_project`로 MCP 서버 재시작 없이 대상 프로젝트를 전환할 수 있습니다(`projectRoot: "auto"`로 자동 인식 복귀).
- **`editor-live`**: 에디터의 **설정 → 일반 → AI Agent Bridge 활성화**가 켜져 있으면 로컬 루프백 JSON-RPC(`127.0.0.1`)로 실행됩니다. 모든 씬 편집이 `SceneEditHistory` Undo/Redo에 기록되며, 애셋 일괄 임포트·뷰포트 캡처·PIE 제어를 실시간으로 수행합니다.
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

환경 변수 또는 CLI 인자(`--project`, `--engine-root`, `--projects-dir`, `--bamtool`, `--client`)로 대상 프로젝트와 바이너리 경로를 지정할 수 있습니다. (`--bamtool` / `--client`를 생략하면 엔진 빌드 디렉터리에서 자동 탐색합니다.)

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
        "BAM_ENGINE_ROOT": "I:/BamtoliyaGithub/BamEngine",
        "BAM_PROJECTS_DIR": "I:/BamtoliyaGithub/BamEngineProjects"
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
| `--oauth` | `BAM_MCP_OAUTH` | `false` | 자체 내장 OAuth 2.1 + PKCE(`S256`) + DCR(RFC 7591) 활성화 |
| `--oauth-password` | `BAM_MCP_OAUTH_PASSWORD` | 없음 | OAuth 승인 화면용 소유자 비밀번호 (설정 시 `--oauth` 자동 활성) |
| `--google-oauth-client-id` | `BAM_MCP_GOOGLE_CLIENT_ID` | 없음 | Google Account OAuth 2.0 Client ID (허용목록 모드) |
| `--google-oauth-client-secret` | `BAM_MCP_GOOGLE_CLIENT_SECRET` | 없음 | Google Account OAuth 2.0 Client Secret |
| `--allowed-google-emails` | `BAM_MCP_ALLOWED_EMAILS` | 없음 | 접속 허용할 검증된 Google 이메일 목록(쉼표 구분) |
| `--oauth-clients-file` | `BAM_MCP_OAUTH_CLIENTS_FILE` | `Tools/MCP/.bam-oauth-clients.json` | DCR 등록 클라이언트 영속 저장 파일(재시작 시 `invalid_client` 방지) |
| `--public-url` | `BAM_MCP_PUBLIC_URL` | 자동 추론 | 외부 공개 HTTPS Origin. 미지정 시 `X-Forwarded-Proto`/`Host` 기반 추론 |
| `--oauth-client-id` / `--oauth-client-secret` | `BAM_MCP_OAUTH_CLIENT_ID` / `BAM_MCP_OAUTH_CLIENT_SECRET` | 없음 | 선택적 사전 등록(static) OAuth 클라이언트 자격 증명 |
| `--allow-unauthenticated-remote` | `BAM_MCP_ALLOW_UNAUTHENTICATED_REMOTE` | `false` | 비루프백 호스트 무인증 바인딩 강제 허용 (비권장) |
| — | `BAM_MCP_SESSION_TTL_MS` | `1800000` (30분) | 유휴 HTTP 세션 자동 만료 시간(ms) |
| — | `BAM_MCP_MAX_SESSIONS` | `32` | 동시 활성 HTTP 세션 최대 수 (초과 시 `503` 반환) |

```powershell
# Bearer 토큰 모드로 기동
node Tools/MCP/dist/src/index.js --transport http --host 127.0.0.1 --port 3333 --auth-token "<비밀-토큰>"

# Gemini 커스텀 커넥터 등 표준 OAuth 2.1(PKCE S256) 모드로 기동 (권장 런처 사용)
.\Tools\MCP\start-remote-mcp.ps1 -PublicUrl "<외부-HTTPS-Origin>"
# Cloudflare Tunnel까지 한 번에 실행 (또는 start-bam-mcp.cmd 더블클릭)
.\Tools\MCP\start-remote-mcp.ps1 -PublicUrl "<외부-HTTPS-Origin>" -StartTunnel -TunnelName "bam-mcp"
```

비밀값·허용 이메일은 git에 포함되지 않는 `Tools/MCP/.env.local.json`에 두면 `start-remote-mcp.ps1` 및 `start-bam-mcp.cmd`가 자동으로 읽습니다. Google OAuth 모드에서는 Google Cloud Console의 승인된 리디렉션 URI에 `<외부-HTTPS-Origin>/oauth/google/callback`을 등록하고, 등록된 허용 이메일이 `email_verified: true`일 때만 MCP 인가 코드를 발급합니다.

OAuth 모드에서는 아래 표준 엔드포인트가 함께 노출되며, `401` 응답에 RFC 9728 `resource_metadata` 헤더를 포함합니다.
- `GET /.well-known/oauth-protected-resource` (및 `/mcp` suffix)
- `GET /.well-known/oauth-authorization-server` (`/.well-known/openid-configuration` 포함, RFC 9207 `iss` 지원)
- `POST /oauth/register`, `GET/POST /oauth/authorize`, `POST /oauth/token`, `POST /oauth/revoke`
- Google OAuth 모드 추가: `GET /oauth/google/start`, `GET /oauth/google/cancel`, `GET /oauth/google/callback`

원격 접속이 필요한 경우 서버는 `127.0.0.1`에 바인딩한 뒤 로컬 HTTPS 터널(Cloudflare Tunnel 등)로 포워딩하고, Gemini 커스텀 커넥터에는 공개 엔드포인트(`/mcp`)를 등록하거나 Antigravity(`serverUrl`)·Gemini CLI(`httpUrl`)에 엔드포인트 주소를 등록합니다.

## 제공 도구 (16종)

| 분류 | 도구명 | 설명 |
| --- | --- | --- |
| 프로젝트 | `list_projects` | 실행 중인 에디터 인스턴스 및 로컬 BamEngine 프로젝트 목록 조회 |
| 프로젝트 | `select_project` | MCP 서버 재시작 없이 대상 프로젝트 전환(`"auto"`로 자동 인식 복귀) |
| 임포트 | `import_assets` | 단일·다중 모델(`.gltf`/`.glb`/`.fbx`/`.obj`), 텍스처, 원본 애셋(`.hdr`/`.ogg` 등) 일괄 임포트 (온라인 전용) |
| 임포트 | `get_import_status` | 비동기 `import_assets` 작업 진행률 및 생성된 `Project://` URI 조회 (온라인 전용) |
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
| 편집 | `instantiate_model` | 임포트된 `.bammodel`을 씬에 배치. `placement: "compact"`는 단일 ModelRenderer, `"expanded"` 또는 생략은 기존 연결 계층 (온라인 전용) |
| 저장 | `save_scene` | 에디터 씬 문서 저장 |
| 검증 | `validate_scene` | 씬 아카이브/누락 리소스 검증 |
| 관찰 | `capture_viewport` | Scene/Game 뷰포트 PNG 캡처 + MCP 이미지 블록 반환 |
| 제어 | `control_pie` | PIE `play` / `stop` / `pause` / `resume` / `step` (온라인 전용) |
| 동적 확장 | `list_editor_commands` | 에디터 UI(`editor.ui.*`), 리소스 에디터(`timeline.*`, `vfx.*`, `particle.*`, `animator.*`), 활성 플러그인(`avatar.*`, `plugin.*`) 동적 조작 명령 및 JSON Schema 조회 (오프라인 시 `plugin.json` `provides.mcpCommands` 폴백) |
| 동적 확장 | `invoke_editor_command` | 등록된 내장 패널·플러그인 동적 명령을 에디터 메인 스레드에서 실행 (`CommandHistory` Undo/Redo 및 비-PIE 3D 프리뷰 연동) |

## 에디터 패널·플러그인 동적 네이티브 툴 승격 (`DynamicToolSync`)

- 에디터가 라이브 연결(`editor-live`)되면 `Tools/MCP/src/dynamicTools.ts`가 `bridge.ping` / `bridge.list_commands`의 `commandsRevision`을 감시해 에디터 및 활성 플러그인이 등록한 동적 명령(예: `editor.ui.open_asset`, `timeline.edit_timing_pin`, `vfx.edit_track`, `particle.edit_emitter`, `animator.edit_graph`, `avatar.apply_pose_preset`, 외부 C ABI DLL `plugin.<id>.*`)을 `editor_ui_open_asset`, `timeline_edit_timing_pin`, `avatar_apply_pose_preset` 형태의 **네이티브 MCP 도구**로 자동 등록합니다.
- 실행 중 플러그인이 로드·핫리로드·언로드되거나 `.bamproject`에서 활성화 상태가 바뀌어 `commandsRevision`이 증가하면, MCP 서버 재시작 없이 도구 스키마를 즉시 갱신하고 클라이언트에 `notifications/tools/list_changed` 알림을 전송합니다(동적 목록 알림을 지원하지 않는 호스트에서도 `list_editor_commands` + `invoke_editor_command` 2종으로 100% 동일하게 호출 가능).
- 에디터가 종료되어 `offline-cli`로 전환되면 라이브 전용 동적 도구는 목록에서 자동 정리되며, 오프라인 중 `list_editor_commands` 호출 시 `Plugins/*/plugin.json`의 `provides.mcpCommands` 선언 목록을 정적 폴백으로 반환합니다.
