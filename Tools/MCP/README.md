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

## MCP 클라이언트 등록 예시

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
