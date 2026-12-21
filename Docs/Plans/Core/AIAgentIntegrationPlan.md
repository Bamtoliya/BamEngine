# AI 에이전트 엔진 연동 개발 계획 (외부 코딩 에이전트 · 에디터 실시간 협업)

## 0. 상태와 적용 범위

- 작성일: 2026-12-15 · 기준 커밋: `16ae6482` · 상태: **Phase 1 · Phase 2A(`BamTool`) · Phase 2B(`Client` 자동 캡처, `BL_Material.bamscene.json` 1280×720 실환경 캡처·`error: 0` 확인) 통과 완료, Phase 3(게임 프로젝트 AI 컨텍스트 패키지 스캐폴딩) 코드 작성 완료(빌드·CTest 대기)** — 워크트리 `Temp/ai-agent-phase1-schema`, 브랜치 `feat/ai-agent-phase1-schema`
- 설계 배경·대안 비교·로드맵 원본: [Notion 40 · AI Agent Integration](https://app.notion.com/p/43790b2f7c8f81869f29eced8469f38d)
- 문서 역할 경계: [Notion 29 · Documentation Governance](https://app.notion.com/p/43190b2f7c8f81c68d33d0e561022dd7)에 따라 설계 이유·대안·장기 판단은 Notion 40번에 두고, 이 문서는 **Notion 연결 없이도 로컬에서 구현·검증할 수 있는 포맷·CLI·RPC·MCP 계약과 완료 기준**을 정의한다.
- 연관 문서:
  - [엔진 Reflection 등록과 사용](../../Technical/Core/EngineReflectionIntegration.md)
  - [씬 저장·복원 구조](../../Technical/Core/ScenePersistence.md)
  - [게임 API 사용 지도](../../Technical/Core/GameApiCodeMap.md)
  - [에디터 씬 Undo/Redo](../../Technical/Editor/EditorUndoRedo.md)
  - [API 사용성 및 결함 감사](../../APIReference/APIAudit.md)
  - [Editor Plugin / Host Services](../../APIReference/Editor/Plugin.md)

### 목표

1. **목표 1 (외부 코딩 에이전트 게임 제작)**: Claude Code, Codex, Antigravity 등 외부 에이전트가 BamEngine 프로젝트에서 씬·프리팹·에셋·C++ 게임 모듈을 생성하고, 비대화형 CLI 검증 및 스크린샷 캡처로 결과를 스스로 확인한다.
2. **목표 2 (에디터 실시간 협업)**: 실행 중인 BamEngine Editor에 로컬 브리지와 MCP 서버를 연결해 현재 열린 씬을 실시간 조회·편집(Undo/Redo 보장)·캡처·PIE 제어한다.

### 범위 밖 (1차 제외)

- Editor 내장 채팅 UI 또는 LLM 클라이언트 통합
- 원격 네트워크 노출(`0.0.0.0` 바인딩) 및 멀티유저 동시 편집
- 게임 내부 NPC 의사결정([AIDecisionPlan.md](../AI/AIDecisionPlan.md)) 및 강화학습([SlimeRLPlan.md](../AI/SlimeRLPlan.md))

### 현재 코드 기반 (2026-12-15 정적 확인)

| 영역 | 확인된 기존 구현 | 현재 부재 사항 |
| --- | --- | --- |
| Reflection 코드젠 | `Projects/Reflection/generator/` (LLVM/Clang 20.1.8 기반 `ReflectionGenerator`), `Engine/CMake/ReflectionBuild.cmake`가 `BamEngine.gen.cpp`·`.gen.h`·`.gen.metadata.json` 생성 (`Tools/Codegen/ReflectionTool`은 구형 Python 도구) | `ReflectionUnit` 전체 구조(타입·프로퍼티 타입·상속·Enum 항목·함수 시그니처·메타데이터)를 통합한 기계 가독 JSON 스키마(`Config/engine-schema.json`) 출력기 — **Phase 1 코드 작성 완료(검증 대기)** |
| 씬·프리팹 직렬화 | `Engine/Source/World/Scene/Private/SceneArchive.cpp` (`WriteArchive`, `CreateFromArchive`), `MissingResourceRecoveryContext` | 비대화형 검증·조회·패치 CLI 및 구조화 JSON 진단 출력 부재 |
| GPU 텍스처 리드백 | `Editor/Source/ImGui/ViewportPanel/Private/BaseViewportPanel.cpp` (`ProcessScreenshotRequest`, `rhi->ReadTexturePixels`, `stbi_write_png`) | 출력 경로 지정·완료 콜백이 분리된 공용 캡처 헬퍼 및 Client CLI 캡처 옵션 부재 |
| 에디터 Undo/Redo | `Editor/Source/Command/Private/SceneEditHistory.cpp`, `EditorEditContext.cpp` (Reflection 컴포넌트 공통 스냅샷 복사) | 외부 명령을 메인 스레드 큐로 받아 `SceneEditHistory`로 감싸는 브리지 부재 |
| 실행 진입점 | `Editor/Source/Application/Private/Application.cpp` (GUI 허브·스플래시 고정), `Client/Source/Main.cpp` (`--rl` 소켓 서버 선례) | 비대화형 CLI 인자 처리, 로컬 RPC 브리지, MCP 서버 부재 |
| 게임 프로젝트 스캐폴드 | `Engine/Source/Core/Path/Private/ProjectDescriptor.cpp` (`ScaffoldNewProject`), `Docs/APIReference/APIAudit.md` (`A04`, `A05`) | 게임 제작용 AI 컨텍스트 패키지 및 템플릿별 초기 씬 구성 미완료 |

---

## 1. 전체 구조와 의존 경계

두 목표의 스키마·검증·직렬화 규칙이 중복되지 않도록 아래 계층으로 분리한다.

| 계층 | 책임 | 위치 (제안) | 의존 방향 / 금지 사항 |
| --- | --- | --- | --- |
| Schema Codegen | Clang AST `ReflectionUnit` → 결정적 JSON 스키마 출력 | `Projects/Reflection/generator/SchemaEmitter.h/.cpp` + `Engine/CMake/ReflectionBuild.cmake` → `Config/engine-schema.json` | `Projects/Reflection` 독립성 유지(BamEngine 전용 문자열 금지). 기존 `.gen.cpp`/`.gen.h`/`.metadata.json` 동작 보존 |
| Offline CLI & Capture | 씬 검증·요약 조회·구조화 패치, 지정 씬 N프레임 실행·캡처 | `Tools/BamTool` (또는 `Client` CLI 분기) + `Client/Source/Main.cpp` | `Engine` 공개 API 및 `SceneArchive`만 사용. `Editor` 의존 금지 |
| Game AI Context Kit | 외부 게임 프로젝트용 `AGENTS.md`, 치트시트, Golden Samples | `Templates/AIContext/` + `ScaffoldNewProject` 연동 | 엔진 내부 개발 규칙(`AGENTS.md`)과 혼용 금지 (`Game` API만 노출) |
| Editor Local Bridge | `127.0.0.1` JSON-RPC 수신, 메인 스레드 명령 큐, `SceneEditHistory`·뷰포트 캡처·PIE 연동 | `Editor/Source/Automation/` (또는 `Bridge/`) | `Editor` 내부 모듈. `Engine`·`Reflection`·`Archive`에 Editor 의존 역류 금지 |
| Unified MCP Adapter | 표준 MCP stdio 서버, Editor Bridge ↔ Offline CLI 이중 라우팅 | `Tools/MCP/bamengine_mcp.py` | 엔진 내부 링크 없음. 공개 CLI 및 로컬 JSON-RPC 프로토콜만 소비 |

---

## 2. Phase 1 계약 — `ReflectionGenerator` 기계 가독 스키마

### 2.1 생성 진입점과 출력 규칙

- 현행 Clang AST 기반 `Projects/Reflection/generator/` (`ReflectionGenerator`)에 선택 CLI 인자 `--schema-output <path>`를 추가하고, `Projects/Reflection/cmake/ReflectionGenerate.cmake`에 선택 인자 `SCHEMA_OUTPUT`을 추가한다.
- `Engine/CMake/ReflectionBuild.cmake`는 비-Emscripten 빌드에서 프로젝트 폴더의 Git 추적 경로인 `Config/engine-schema.json`을 `SCHEMA_OUTPUT`으로 지정한다(`AI-INT-03` 확정 반영).
- `SCHEMA_OUTPUT`은 CMake `add_custom_command`의 `OUTPUT`/`BYPRODUCTS`에 등록하지 않는다(클린 빌드 시 Git 추적 파일 삭제 방지). 대신 `SaveGeneratedFile`이 기존 파일과 바이트가 동일하면 쓰기를 생략해 불필요한 diff·mtime 변경을 막는다.
- 출력 파일은 diff 최소화를 위해 **모든 키와 배열을 결정적 순서**로 기록한다(`enums`·`types`는 `qualifiedName` 오름차순, `freeFunctions`는 `(qualifiedName, signature)` 오름차순, `metadata`는 키 오름차순, `properties`·`functions`·`enum entries`는 선언 순서 유지).

### 2.2 `Config/engine-schema.json` v1 포맷 계약

`Projects/Reflection` 독립 모듈 원칙([ReflectionArchiveGuidelines.md](../../Guidelines/ReflectionArchiveGuidelines.md))을 지키기 위해 `ReflectionGenerator`는 엔진 비종속 순수 Reflection 스키마를 출력한다.

```json
{
  "schemaVersion": 1,
  "module": "BamEngine",
  "enums": [
    {
      "name": "ETransformAbsolute",
      "qualifiedName": "Engine::ETransformAbsolute",
      "access": "none",
      "isScoped": true,
      "isUnsigned": true,
      "underlyingType": "uint8_t",
      "metadata": {
        "Bitmask": true,
        "DisplayName": "ENUM_TRANSFORM_ABSOLUTE"
      },
      "entries": [
        { "name": "None", "value": 0 },
        { "name": "Position", "value": 1 }
      ]
    }
  ],
  "types": [
    {
      "name": "TransformComponent",
      "qualifiedName": "Engine::TransformComponent",
      "kind": "struct",
      "access": "none",
      "isAbstract": false,
      "bases": [],
      "metadata": {
        "Category": "CATEGORY_CORE",
        "Component": true,
        "DisplayName": "STRUCT_TRANSFORM"
      },
      "properties": [
        {
          "name": "position",
          "qualifiedName": "Engine::TransformComponent::position",
          "access": "public",
          "type": "glm::vec3",
          "canonicalType": "glm::vec<3, float, glm::packed_highp>",
          "isBitField": false,
          "isReference": false,
          "isVolatile": false,
          "metadata": {
            "Category": "CATEGORY_TRANSFORM",
            "DisplayName": "PROP_POSITION",
            "Editable": true,
            "ResetValue": 0,
            "SnapStep": 1,
            "Step": 0.1
          }
        }
      ],
      "functions": []
    }
  ],
  "freeFunctions": []
}
```

- `int64_t` 범위를 초과하는 `uint64_t` Enum 값이나 메타데이터 숫자는 정밀도 손실 방지를 위해 문자열로 보존한다.
- 매크로에 이미 정의된 `Editable`, `ReadOnly`, `Optional`, `NoSerialize`, `Transient`, `RangeMin`, `RangeMax`, `Step`, `SnapStep`, `ResetValue`, `Units`, `Default`, `Bitmask`, `Component`, `ComponentEnable` 메타데이터가 그대로 포함된다.
- **주의 사항**: `Engine/CMake/ReflectionBuild.cmake`가 Debug(`-D_DEBUG`)와 Release에서 조건부 멤버를 따로 생성할 수 있으므로, Debug/Release 간 스키마 차이가 있는지 빌드 후 확인한다.

### 2.3 Phase 1 완료 및 검증 기준

- `ReflectionGenerator` 빌드 및 `Engine` 리플렉션 생성 시 기존 `BamEngine.gen.cpp`·`.gen.h`·`.gen.metadata.json` 출력 동작이 보존된다.
- `ReflectionExample`의 `ValidateGeneratedSchema` 테스트가 `Demo.schema.json`의 최상위 구조, 64비트 signed/unsigned Enum 경계값, 프로퍼티·메타데이터·함수, 결정적 오름차순 정렬을 통과한다.
- `Engine` 빌드 후 프로젝트 루트 `Config/engine-schema.json`이 생성되며, 유효한 UTF-8 JSON이고 연속 빌드 시 바이트가 변하지 않는다.

---

## 3. Phase 2 계약 — 오프라인 CLI 검증·패치 및 Client 자동 캡처

### 3.1 오프라인 씬·에셋 CLI 명령 계약

실행 타깃 형태(독립 `BamTool` vs `Client` 서브커맨드)는 `AI-INT-04` 결정 후 확정하되, 명령 인터페이스는 아래 계약을 따른다.

| 명령 | 목적 | 주요 인자 | 종료 코드 |
| --- | --- | --- | --- |
| `validate-scene` | 씬/프리팹 로드·스키마·참조·계층 무결성 검사 | `--project <dir> --scene <path\|uri> [--strict] [--json]` | `0` 오류 없음 / `1` 실행 오류 / `2` 검증 실패 |
| `inspect-scene` | 엔티티 트리·컴포넌트 목록 요약 출력 | `--project <dir> --scene <path\|uri> [--entity <id>] [--components] [--json]` | `0` 성공 / `1` 실패 |
| `patch-scene` | 구조화 패치 연산 적용 후 `WriteArchive` 원자적 저장 | `--project <dir> --scene <path\|uri> --ops <ops.json> [--dry-run] [--json]` | `0` 성공 / `1` 실행 오류 / `2` 검증·불변식 거부 |

#### 구조화 진단 JSON 포맷 (`validate-scene` / `patch-scene` 공통)

```json
{
  "ok": false,
  "scenePath": "Project://Scenes/Stage01.bamscene.json",
  "summary": { "entities": 42, "errors": 1, "warnings": 1 },
  "diagnostics": [
    {
      "severity": "error",
      "code": "RESOURCE_NOT_FOUND",
      "file": "Project://Scenes/Stage01.bamscene.json",
      "entityId": 12,
      "component": "Engine::MeshRendererComponent",
      "field": "meshHandle",
      "uri": "Project://Mesh/Missing.bammesh.json",
      "message": "Resolved asset file does not exist."
    }
  ]
}
```

#### `patch-scene` 지원 연산 (1차)

- `create_entity`: `{ "op": "create_entity", "ref": "tmp_hero", "name": "Hero", "parentId": 0 }`
- `delete_entity`: `{ "op": "delete_entity", "entityId": 12 }`
- `reparent_entity`: `{ "op": "reparent_entity", "entityId": 12, "newParentId": 3 }` (순환 계층 검출 시 전체 롤백·거부)
- `add_component`: `{ "op": "add_component", "entityId": 12, "type": "Engine::LightComponent", "data": { ... } }`
- `patch_component`: `{ "op": "patch_component", "entityId": 12, "type": "Engine::TransformComponent", "patch": { "position": [0, 2, 0] } }`
- `remove_component`: `{ "op": "remove_component", "entityId": 12, "type": "Engine::LightComponent" }`
- `instantiate_prefab`: `{ "op": "instantiate_prefab", "uri": "Project://Prefabs/Enemy.bamprefab.json", "parentId": 0 }`
- **원자성 규칙**: 패치 목록 중 하나라도 스키마·타입·계층 검사에 실패하면 원본 씬 파일을 절대 수정하지 않는다. 성공 시에도 기존 `IArchive::SaveToFile`의 임시 파일 + rename 경로로 저장한다.

### 3.2 Client 자동 실행 및 스크린샷 캡처 CLI 계약

`Client/Source/Main.cpp`에 개발/비-Shipping 빌드용 자동 캡처 옵션을 추가한다(`#if !BAM_SHIPPING`).

```text
BamClient --project <dir> --scene <Project://...bamscene.json> --frames <N> --screenshot <out.png> [--width 1280 --height 720] [--log-json <out.json>] [--exit]
```

- **리드백 공용화**: `BaseViewportPanel::ProcessScreenshotRequest()`의 RGBA8 포맷 확인·`rhi->ReadTexturePixels`·알파 255 정규화·`stbi_write_png` 경로를 공용 캡처 헬퍼로 추출해 `Editor`와 `Client`가 같은 코드를 사용한다.
- **안전 규칙**:
  - `--frames`는 최소 `1` 이상(기본 `5`, 후처리/히스토리 안정화 필요 시 `10` 이상 지정).
  - 지정 씬 로드 실패 또는 리드백 실패 시 비0 종료 코드 반환 및 `--log-json`에 실패 사유 기록.
  - GPU 드라이버가 없는 순수 CPU 환경에서는 캡처 불가 원인을 명확히 보고하고 조용히 빈 이미지를 쓰지 않는다.

### 3.3 Phase 2 완료 및 검증 기준

- 정상 씬, 누락 `Project://` URI 씬, 알 수 없는 컴포넌트/필드 씬, 순환 계층 패치 4가지 케이스에 대한 자동화 테스트 통과.
- `patch-scene --dry-run`이 파일을 수정하지 않고 검증 결과만 반환함을 확인.
- `BamClient --screenshot`으로 생성된 PNG가 유효한 이미지이며, `--log-json`에 Error 카운트와 경고 목록이 기록됨을 확인.

---

## 4. Phase 3 계약 — 게임 프로젝트 AI 컨텍스트 및 Golden Path

### 4.1 게임 프로젝트 전용 AI 컨텍스트 패키지

새 프로젝트 생성 시(`ProjectDescriptor::ScaffoldNewProject` — `GameTemplateService::CreateProjectFromTemplate`이 내부 호출) 프로젝트 루트에 아래 구성을 자동 배치한다(엔진 내부 개발 규칙인 저장소 루트 `AGENTS.md`와 명시적으로 분리하며, `GameTemplateService::ContainsAuthorAbsolutePath` 규칙을 준수해 작성자 절대 경로를 포함하지 않는다).

- `AGENTS.md` (게임 제작 전용): `Game` 공개 API 사용 원칙, `Internal` 헤더 금지, 좌표계·단위, 가상 URI 규칙, `BamTool` + `Client --screenshot` 검증 루프 절차.
- `Config/engine-schema.json`: `<EngineRoot>/Config/engine-schema.json`이 존재하면 자동 복사(Git 추적 가능).
- `Docs/GameQuickReference.md`: 엔티티 생성, 리소스 로드, `ScriptableEntity` 등록/콜백, `BamTool patch-scene` 연산 예시.

### 4.2 선행 결함 대조 결과 (2026-12-15 코드 확인)

- **프로젝트 템플릿(`APIAudit.md A05`)**: 커밋 `16ae6482`의 `Editor::GameTemplateService`에서 `Empty`/`Default3D`/`Default2D`/`FirstPerson3D` 템플릿 생성과 `GameTemplateCheck`가 이미 구현되었으며, 내부적으로 `ScaffoldNewProject`를 호출하므로 AI 컨텍스트 패키지가 모든 템플릿에 자동 포함된다.
- **외부 모듈 구성 일관성(`APIAudit.md A04`)**: `Engine/CMake/BamEngineConfig.cmake`에서 이미 `IMPORTED_CONFIGURATIONS`, `IMPORTED_IMPLIB_${_bam_config_upper}`, `IMPORTED_LOCATION_${_bam_config_upper}`가 적용되어 있음을 확인했다.
- **Golden Samples**: [GameApiCodeMap.md](../../Technical/Core/GameApiCodeMap.md)의 핵심 사용 패턴이 CTest(`SDKConsumerCheck` 등)에서 계속 컴파일 검증되도록 유지한다.

---

## 5. Phase 4 계약 — Editor 실시간 로컬 브리지

### 5.1 발견 파일 및 보안 계약

- 브리지가 활성화되면 `Editor`는 `127.0.0.1:0`(OS 에페메랄 포트)에 바인딩하고 256-bit 무작위 hex 토큰을 생성한다.
- 프로젝트 확정 후 `<ProjectRoot>/.bam/editor-bridge.json`에 아래 정보를 기록하고, 프로젝트 전환 또는 정상 종료 시 삭제한다(비정상 종료 잔여 파일은 클라이언트가 `pid` 생존·헬스체크로 stale 판별).

```json
{
  "protocolVersion": 1,
  "pid": 12345,
  "host": "127.0.0.1",
  "port": 54321,
  "token": "<64-hex-random-token>",
  "projectRoot": "I:/MyGame",
  "startedAtUtc": "2026-12-15T03:30:00Z"
}
```

- 모든 요청은 `Authorization: Bearer <token>`(또는 JSON-RPC 헤더/메타 토큰)이 일치해야 처리하며, 불일치 시 즉시 `401 / UNAUTHORIZED` 반환.
- 파일/캡처 경로 인자는 정규화 후 `projectRoot`(또는 허용된 `Saved/` 하위) 내부인지 검사하며, 외부 경로 접근은 `PATH_OUT_OF_PROJECT`로 거부.

### 5.2 스레드 경계와 상태 게이트

- **수신 스레드**: 소켓 읽기, JSON-RPC 파싱, 토큰 검증, 요청 큐 적재, 응답 직렬화만 수행.
- **메인 스레드(`Application::Run`)**: 프레임당 지정된 예산 내에서 큐의 명령을 꺼내 실행하고 결과를 promise/응답 큐로 돌려보낸다.
- **상태 게이트(필수 거부 조건)**:
  - `BUSY_SCENE_LOADING`: `ImGuiManager::Get().IsSceneLoading()`이 참일 때 씬 조회·편집 거부.
  - `BUSY_HOT_RELOAD`: 게임 모듈 언로드/리로드 중 편집 거부.
  - `PIE_ACTIVE`: PIE 실행 중 영속 씬 편집 명령 거부(조회·캡처·`pie.stop`은 허용).
  - `INVALID_STATE`: 열린 씬이 없거나 프리팹 격리 모드에서 허용되지 않는 명령일 때 명시적 코드 반환.

### 5.3 `SceneEditHistory` Undo/Redo 연동 계약

- `Docs/Technical/Editor/EditorUndoRedo.md`의 원칙대로, 브리지의 모든 씬 변경 명령은 **엔티티·컴포넌트 직접 수정 후 방치하지 않고 반드시 `SceneEditHistory`의 스냅샷/명령 경유**로 기록한다.
- 배치 편집 요청(`batch`)은 하나의 Undo 항목으로 묶는다.
- 스냅샷 캡처 또는 복원 전 검증에 실패하면 씬과 기존 이력을 오염시키지 않고 `EDIT_REJECTED` 오류를 반환한다.
- 편집 적용 후 Transform 계층, Camera/Light 캐시, Collider Dirty, Dirty(`*`) 표시 갱신은 기존 `EditorEditContext` 경로를 그대로 사용한다.

### 5.4 JSON-RPC 메서드 목록 (v1)

- 시스템/상태: `bridge.ping`, `editor.get_state`, `editor.get_logs`, `schema.get`, `assets.list`
- 씬 조회: `scene.get_hierarchy`, `scene.inspect_entity`, `scene.validate`
- 씬 편집(Undo 기록): `scene.create_entity`, `scene.delete_entity`, `scene.reparent_entity`, `scene.add_component`, `scene.patch_component`, `scene.remove_component`, `scene.instantiate_prefab`, `scene.batch`, `scene.save`
- 뷰포트·실행: `viewport.capture` (`view`: `"scene"` | `"game"`, 지정 경로 PNG 저장 완료 후 경로·해상도 반환), `pie.control` (`"play"` | `"stop"` | `"pause"`)

### 5.5 Phase 4 완료 및 검증 기준

- 토큰 누락/오류 요청 거부, 프로젝트 외부 경로 요청 거부 확인.
- AI가 `scene.create_entity` + `scene.patch_component` 호출 후 에디터에서 `Ctrl+Z` 1회로 원복되고 `Ctrl+Y`로 재적용됨을 실환경 확인.
- `viewport.capture` 호출 시 메인 스레드 렌더링 프레임 직후 PNG가 정상 저장되고 응답에 실제 크기와 경로가 반환됨을 확인.
- 씬 로딩 중·PIE 중 편집 명령이 크래시 없이 정의된 상태 게이트 코드로 거부됨을 확인.

---

## 6. Phase 5 계약 — 통합 MCP 서버 (`Tools/MCP/`)

### 6.1 노출 도구 코어 세트 (15개 이내 고정)

컴포넌트별 도구를 개별로 늘리지 않고, 스키마 조회 + 범용 패치 패턴을 유지한다.

| 분류 | MCP 도구명 | Editor 실행 중 (온라인) | Editor 미실행 (오프라인) |
| --- | --- | --- | --- |
| 탐색 | `get_component_schema` | 로컬 `engine-schema.json` / Bridge 조회 | 로컬 `engine-schema.json` 조회 |
| 탐색 | `list_assets` | Bridge `assets.list` | 프로젝트 `Assets/` 스캔 |
| 탐색 | `get_editor_state` | Bridge `editor.get_state` | `{ "connected": false, "mode": "offline" }` |
| 조회 | `get_scene_hierarchy` | Bridge `scene.get_hierarchy` | CLI `inspect-scene` |
| 조회 | `inspect_entity` | Bridge `scene.inspect_entity` | CLI `inspect-scene --entity` |
| 조회 | `get_recent_logs` | Bridge `editor.get_logs` | `Logs/*.log` tail |
| 편집 | `create_entity` | Bridge `scene.create_entity` (Undo 지원) | CLI `patch-scene` |
| 편집 | `delete_entity` | Bridge `scene.delete_entity` (Undo 지원) | CLI `patch-scene` |
| 편집 | `reparent_entity` | Bridge `scene.reparent_entity` (Undo 지원) | CLI `patch-scene` |
| 편집 | `add_component` | Bridge `scene.add_component` (Undo 지원) | CLI `patch-scene` |
| 편집 | `patch_component` | Bridge `scene.patch_component` (Undo 지원) | CLI `patch-scene` |
| 편집 | `instantiate_prefab` | Bridge `scene.instantiate_prefab` (Undo 지원) | CLI `patch-scene` |
| 저장 | `save_scene` | Bridge `scene.save` | 오프라인에서는 패치 시 명시 저장 안내 |
| 검증 | `validate_scene` | Bridge `scene.validate` | CLI `validate-scene` |
| 관찰 | `capture_viewport` / `control_pie` | Bridge `viewport.capture` / `pie.control` | `capture_viewport`는 `BamClient --screenshot` 폴백, `control_pie`는 온라인 전용 안내 |

### 6.2 라우팅 및 안전 규칙

- 도구 호출 시 `.bam/editor-bridge.json`을 읽고 `bridge.ping`으로 생존을 확인한다. 응답이 없으면 stale 파일로 간주하고 오프라인 모드로 라우팅한다(임의로 파일을 삭제하지 않음).
- 모든 도구 응답에는 `mode: "editor-live" | "offline-cli"`를 명시해 AI가 현재 작업이 열린 에디터에 반영됐는지, 디스크 파일에 반영됐는지 혼동하지 않게 한다.

---

## 7. 단계별 완료·검증 매트릭스

| 단계 | 주요 산출물 | 자동 검증 (단위/CTest/CLI) | 실환경 수동 검증 | 진행 상태 |
| --- | --- | --- | --- | --- |
| Phase 1 | `SchemaEmitter.h/.cpp`, `--schema-output`, `SCHEMA_OUTPUT`, `Config/engine-schema.json`, `SchemaTests.cpp` | `ReflectionExample`(`ValidateGeneratedSchema`) 통과, `Config/engine-schema.json` 생성(1,176,479 bytes, Enum 84 / Type 228 / Component 100 / FreeFunction 273) | 주요 컴포넌트 메타데이터·Enum 확인 | **완료 (2026-12-15)** |
| Phase 2 | `Tools/BamTool`, `TextureReadbackPng.h/.cpp`, `Client` 캡처 옵션(`--project`/`--scene`/`--frames`/`--width`/`--height`/`--screenshot`/`--log-json`/`--exit`), `ClientStartupCheck` | `BamToolCheck` 7종 통과, `ClientStartupCheck` 통과 | `BL_Material.bamscene.json` 1280×720 GPU 캡처 PNG·JSON 로그(`error: 0`, `fatal: 0`) 확인 | **완료 (2026-12-15)** |
| Phase 3 | `ProjectDescriptor.cpp` (`ScaffoldNewProject` 게임용 `AGENTS.md`, `Docs/GameQuickReference.md`, `Config/engine-schema.json` 복사), `VirtualPathCheck` | `VirtualPathCheck`·`GameTemplateCheck` 통과 | 외부 코딩 에이전트로 신규 게임 프로젝트 1회 스모크 제작 (미검증) | **구현·자동검증 완료 (2026-12-15)** |
| Phase 4 | `Editor/Source/Automation/` (`EditorBridgeProtocol`, `EditorBridgeServer`, `EditorBridgeService`), `EditorSettings::EnableAIBridge`, `Logger::SnapshotRecentEntries`, `BaseViewportPanel::CaptureToPath`, `EditorBridgeCheck` | `EditorBridgeCheck`·`EditorSettingsCheck`·`BamToolCheck` 통과 | Editor 실구동 중 PowerShell RPC로 `scene.create_entity` → Hierarchy 반영 → `Ctrl+Z` 원복 확인 (`viewport.capture`/`pie.control`/상태 게이트 실환경 미검증) | **구현·자동검증·기본 실환경 완료 (2026-12-15)** |
| Phase 5 | `Tools/MCP/` (Node/TypeScript MCP 서버, 16종 도구, `bridgeClient`, `offlineClient`, `router`, `router.test.ts`, `README.md`) | `npm run build` + `node --test` 2/2 통과, stdio `initialize`/`tools/list` 16종 도구 노출 및 `BamTool.exe`/`Client.exe` 자동 탐색 확인 | 외부 MCP 클라이언트(Claude/Codex/Antigravity) 연결 E2E (미검증) | **구현·자동검증 완료 (2026-12-15)** |
| Phase 6 (MCP 확장 A~E) | `AssetHotReloadManager::ReloadAsset`, `EditorBridgeService` 신규 RPC 14종, `Tools/MCP/` 확장 (총 34종 도구: 에셋 I/O·검증·핫리로드·재임포트·셰이더 진단, `remove_component`/`batch_scene_ops`, 프리팹·복제·선택·Undo/Redo, 지형 조회·샘플링·스컬프팅·레이어 페인팅) | 사용자 `Editor` C++ 빌드 및 `Tools/MCP` `npm run build`/`npm test` 완료 보고 | 실행 중 에디터 신규 RPC 실환경 E2E (미검증) | **구현·빌드·단위테스트 완료 (2026-12-16)** |
| Phase 7 (디버깅 확장 F~H) | `SceneViewportPanel` 디버그/RT/채널 접근자, `Engine::TimeManager` 전역 `TimeScale`, `EditorBridgeService` 신규 RPC 8종(`viewport.get_camera`, `viewport.get_debug_options`/`set_debug_options`, `editor.get_stats`, `scene.raycast`/`get_bounds`, `pie.inject_input`/`set_time_scale`) + `viewport.set_camera` 확장, `Tools/MCP/` 총 42종 도구 | 사용자 `Engine`/`Editor` C++ 빌드 및 `Tools/MCP` `npm run build`/`npm test` 통과 보고 | 실행 중 에디터 디버깅 RPC 실환경 E2E (미검증) | **구현·빌드·단위테스트 완료 (2026-12-16)** |
| Phase 8 (Streamable HTTP 전송 확장) | `Tools/MCP/src/httpServer.ts` 신설, `config.ts`(`--transport stdio\|http`, `--host`, `--port`, `--http-path`, `--auth-token`, 비루프백 무인증 바인딩 차단), `index.ts`(`createBamMcpServer` 팩토리 분리 및 직접 실행 가드), `test/httpServer.test.ts` | `npm test`(`tsc` 빌드 + `router.test.ts`·`httpServer.test.ts` 10/10 통과) 및 CLI 서브프로세스 스모크 검증 통과 | 외부 HTTPS 터널 연동 원격 클라이언트 실환경 호출 (Phase 9에서 확인) | **구현·자동검증 완료 (2026-12-21)** |
| Phase 9 (자체 내장 OAuth 2.1 및 원격 런처) | `Tools/MCP/src/oauth.ts` 신설(RFC 9728/8414/9207 메타데이터, RFC 7591 DCR, PKCE `S256`, 단일 사용자 승인 페이지, 토큰 회전·폐기), `config.ts`/`httpServer.ts`/`index.ts` OAuth 옵션·진단 로그 연동, `start-remote-mcp.ps1` 런처, `test/httpServer.test.ts` OAuth 전체 흐름 테스트 | `npm test`(`tsc` 빌드 + 11/11 통과) | Cloudflare Tunnel(`mcp.bamowl.com`) → Gemini 커스텀 커넥터 실연동 및 라이브 에디터(`DemoProject`, `04_SponzaGIAndVSM`) `get_editor_state`·`list_projects` 호출 성공 확인 | **구현·자동검증·실환경 E2E 완료 (2026-12-21)** |

---

## 8. 설계 결정 체크리스트

구현 착수 및 진행 과정에서 아래 항목을 모두 확정했으며 Notion 40번과 동기화한다.

| ID | 항목 | 확정 내용 | 상태 |
| --- | --- | --- | --- |
| `AI-INT-01` | Editor MCP 연결 구조 | Editor Local HTTP JSON-RPC(`127.0.0.1`) + 외부 얇은 MCP 서버(`Tools/MCP/`) | **확정 (2026-12-15)** |
| `AI-INT-02` | Editor 브리지 모듈 배치 | `Editor/Source/Automation/` 내부 모듈 (`PluginHost` ABI 안정화 시 재검토) | **확정 (2026-12-15)** |
| `AI-INT-03` | `engine-schema.json` 경로 및 Git 추적 여부 | `Config/engine-schema.json` (프로젝트 폴더 Git 추적 가능) | **확정 (2026-12-15)** |
| `AI-INT-04` | 오프라인 CLI 타깃 형태 | 독립 콘솔 타깃 `Tools/BamTool` (오프라인 검증·조회·패치) + `Client` CLI 플래그(렌더 캡처) 분리 | **확정 (2026-12-15)** |
| `AI-INT-05` | Editor 브리지 기본 활성 정책 | 기본 OFF, 에디터 설정(일반 → AI Agent Bridge 활성화) 토글 + `--enable-bridge` CLI 오버라이드 | **확정 (2026-12-15)** |
| `AI-INT-06` | MCP 서버 구현 언어 | Node/TypeScript (`@modelcontextprotocol/sdk`, `zod`, ESM) | **확정 (2026-12-15)** |
| `AI-INT-07` | MCP 전송 계층 확장 | 기본 `stdio` 유지 + 선택적 Stateful Streamable HTTP(`127.0.0.1` 기본 바인딩, SHA-256 `timingSafeEqual` Bearer 인증, 유휴 세션 TTL·최대 세션 상한) | **확정 (2026-12-21)** |
| `AI-INT-08` | 원격 MCP OAuth 인증 방식 | 외부 SaaS 없이 `Tools/MCP/src/oauth.ts`에 단일 사용자용 OAuth 2.1 + PKCE(`S256`) + DCR(RFC 7591, 파일 영속화) + RFC 9728/8414/9207 메타데이터 내장 (`$0`, Google Account OAuth 허용목록 및 소유자 비밀번호 모드 지원) | **확정 (2026-12-21)** |
