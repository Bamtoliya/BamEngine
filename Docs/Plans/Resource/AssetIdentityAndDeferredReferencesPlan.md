# 에셋 고유 ID와 지연 참조 해석 계획

- 작성일: 2026-12-06
- 상태(2026-12-15 코드 대조 갱신): ID·메타데이터·색인, 핸들/직접 경로 직렬화·해석, **2단계**(기반 클래스·중첩 반사 객체·`Vector`/`Array` 컨테이너 원소 재귀 탐색), **3단계**(`PlanSceneMigration`·`PlanProjectReferenceMigration` 단일 스냅샷 통합), **4단계**(`ApplyProjectReferenceMigration` 미저장 문서 차단·백업·롤백·`journal.txt`), **5단계**(`CanSkipMoveReferenceScan` 기반 이동/이름 변경/Undo·Redo 전체 검색 생략 빠른 경로)까지 모두 코드에 반영되어 있다. 레거시(비-ID) 에셋을 위한 전체 검색 폴백은 호환성 유지를 위해 남아 있으며, 컨테이너 원소·`journal.txt` 빌드·테스트 및 독립 Client 패키징 재검증이 대기다.
- 범위: 프로젝트 에셋의 파일·폴더 이동 및 이름 변경, 저장된 참조와 열린 상태, 참조 검사, 런타임 로드와 배포.
- 결정: 이동할 때마다 프로젝트 전체의 참조 문서를 검색하거나 재기록하지 않는다. 참조 검사와 씬·에셋 로드에서 고유 ID로 현재 위치를 해석한다.
- 기존 동작과 검증 기록은 [파일 작업 계획](../Editor/ImGuiDevelopmentPlan.md#g-콘텐츠-브라우저-파일-작업과-계층-선택)과 [파일 이력](../../Technical/Editor/EditorUndoRedo.md#콘텐츠-브라우저-파일-이력)에 남긴다. 이 문서는 전환 목표이지 현재 동작의 설명이 아니다.

## 이어받기: 2026-12-07

**당초 목표는 아직 미달성이다.** 이동·이름 변경 및 Undo/Redo는 여전히 전체 참조 검색과 기존 문서 갱신 경로를 사용한다. 현재 단계는 레거시 이관의 **읽기 전용 미리보기와 실험적 메모리 제안**이며, 실제 이관 쓰기나 이동 전환은 연결하지 않았다.

### 현재 경계

- 에셋 ID·사이드카·색인과 일부 핸들·직접 경로의 ID 직렬화·해석, 참조 검사 및 빌드 의존성 해석은 구현돼 있다. 지원 소비자와 검증 근거는 1~3단계 기록 및 [구현 로그](../../History/ImplementationLog.md)를 참조한다. Shader 임포트의 실제 바이너리 사이드카 발급은 수동 확인이 남았다.
- `PreviewLegacyReferenceMigration()`은 지원 문서를 읽어 참조를 분류하고 패널에서 표시한다. `Ready`는 대상 ID의 시점별 확인이지 **전체 이관 가능 판정이 아니다**. UI 실환경 확인과 로캘 감사 결과는 별도 보고되지 않았다.
- `PlanResourcePathMigration()`, `PlanScenePathMigration()`, `PlanSceneResourceReferencesMigration()`, `PlanSceneDirectHandleMigration()`은 각각 다른 JSON 하위 범위의 원문 보존 메모리 제안이다. `PlanSpriteRendererHandleMigration()`은 이전 SpriteRenderer 한정 API다. 같은 원문에서 만든 별도 제안은 그대로 결합할 수 없으며 어떤 제안도 `ApplyMoveReferences()`에 전달하면 안 된다.
- 직접 핸들 제안은 등록된 컴포넌트의 직접 프로퍼티만 검사한다. 기반 클래스·중첩 객체·컨테이너·미등록 컴포넌트, 사용자 지정 읽기 코덱 및 대상 파일의 리소스 타입은 완료로 간주하지 않는다. `NoChanges` 역시 해당 API의 부분 범위에 대한 결과다.
- 키와 경로가 다른 핸들은 대상이 같다고 추정하지 않고 확인 필요로 반환한다. 이 정책은 안전을 우선하므로 실제 이관 전에 별칭을 다루는 명시적 복구 흐름이 필요하다.

### 검증 상태와 다음 순서

1. **먼저 사용자 검증:** SpriteRenderer 한정 제안까지 사용자가 테스트 통과를 보고했다. 그 다음 작성한 등록 컴포넌트 직접 핸들 확장과 UIImage 씬·프리팹 회귀 검사는 아직 빌드·실행 결과를 보고받지 못했다. AI는 프로젝트 지침에 따라 빌드·테스트를 실행하지 않는다. 사용자가 다음 명령을 실행하고 실패 시 출력을 공유해야 한다.

   ```powershell
   cmake --build --preset x64-debug --config Debug --target Editor AssetReferenceCheck SceneArchiveCheck
   ctest --preset x64-debug --output-on-failure -R "^(AssetReferenceCheck|SceneArchiveCheck)$"
   ```

2. 직접 핸들의 기반 클래스·중첩 구조·컨테이너와 미등록/사용자 정의 코덱을 조사해 지원·미지원 범위를 명시하고, 예상 리소스 타입을 검증한다. 지원하지 않는 데이터나 읽기 실패는 이관 완료로 취급하지 않는다. 필요한 검사는 실제 엔진 아카이브 생성·로드와 잘못된 타입·ID·별칭 사례를 포함한다.
3. 직접 경로·선로드 목록·컴포넌트 핸들을 **같은 원문 스냅샷에 대한 단일 문서 계획**으로 통합한다. 원문 외 바이트 보존, 미해결 시 부분 제안 금지, 재계획과 실제 로더의 결과를 검증한다. BEVE와 신규 ID 발급은 별도 설계·검증이 필요하다.
4. 열린 미저장 문서 보호, 적용 직전 ID·원문 재검사, 링크·잠금·읽기 전용 처리, 사용자 확인, 백업/저널, 부분 실패 복구와 중단 후 재실행을 구현한다. 기존 이동 적용 API는 이 조건을 보장하지 않으므로 재사용 전에 계약을 검토한다.
5. 전환 준비와 미지원 범위가 확인된 뒤에만 이동·이름 변경·Undo/Redo의 전체 참조 검색 및 참조 문서 재기록을 제거한다. 파일 안전, 라이브 상태 갱신과 실패 복원은 유지한다. 마지막으로 독립 Client 패키징·재시작 및 실제 에디터 작업 흐름을 검증한다.

주요 진입점은 [참조 검사·제안](../Editor/Source/AssetManager/Private/AssetReferenceValidator.cpp), [제안 계약](../Editor/Source/AssetManager/Public/AssetReferenceValidator.h), [회귀 검사](../Editor/examples/AssetReferenceCheck.cpp), [이동 UI](../Editor/Source/ImGui/ContentBrowserPanel/Private/ContentBrowserPanel.cpp), [이동 적용](../Editor/Source/AssetManager/Private/AssetReferenceMove.cpp)이다. 실제 작업 범위의 추가 문서와 `AGENTS.md`도 확인한다.

## 1. 현재 상태와 문제

`ContentBrowserPanel`은 빈 폴더가 아닌 이동을 준비할 때 `AssetReferenceValidator::PrepareMoveReferences()`로 저장 문서를 조사하고, 실행과 Undo/Redo 전에 `AnalyzeMove()`로 다시 검사한다. 지원 문서의 참조 기록, 파일 이동, 로드된 리소스·편집기 경로와 씬 이력을 같은 작업의 성공 경계에 묶는다. 참조 영향 표시와 문서 원문 보호가 장점이지만 이동마다 프로젝트 참조 검색을 기다려야 한다. 실제 소요 시간은 프로젝트와 환경에 따라 측정해야 한다. [이동 실행](../Editor/Source/ImGui/ContentBrowserPanel/Private/ContentBrowserPanel.cpp) · [참조 검사](../Editor/Source/AssetManager/Private/AssetReferenceValidator.cpp)

`ResourceHandleArchiveAdapter`와 `ResourceReference`는 `AssetKey`·`AssetPath`와 선택적 영속 `AssetId`를 기록한다. ID가 있으면 로드 시 같은 ID의 현재 URI를 찾고, ID가 없는 구형 참조만 기존 경로 해석을 사용한다. 씬의 Animator·타임라인·프리팹·그래프 등 직접 경로 필드도 일부 ID 매핑을 사용한다. 참조 검사와 빌드 의존성 수집은 이제 ID가 있는 핸들·지원 직접 경로를 현재 URI로 해석하지만, 레거시 참조 이관은 미구현이고 이동 준비·재검사에서는 여전히 프로젝트 전체 문서를 검색한다. ID-backed 참조 경로는 이동 준비에서 재기록하지 않도록 했으며, 실제 이동 검색 제거는 이관과 전체 지원 범위 확인 후 진행한다. [핸들 어댑터](../Engine/Source/Resource/Public/ResourceHandleArchiveAdapter.h) · [리소스 참조](../Engine/Source/Resource/Public/ResourceReference.h) · [경로 갱신](../Editor/Source/AssetManager/Private/AssetPathRelocation.cpp)

## 2. 목표와 범위

- 에디터의 파일·폴더 이동, F2, 잘라내기/붙여넣기, 드롭 및 해당 Undo/Redo는 **프로젝트 전체 참조 문서 검색 없이** 처리한다. 이동 묶음의 대상·충돌·안전성과 ID 색인 갱신은 검사한다.
- ID가 있는 참조는 저장된 경로가 낡았거나 원래 경로에 다른 파일이 있어도 같은 ID의 에셋을 찾는다. 정상 로드와 참조 검사 모두 같은 판정을 사용한다.
- 파일 이동만으로 다른 저장 문서를 재기록하지 않는다. 열려 있는 리소스·편집기·씬 이력의 경로와 검색 인덱스는 안전하게 동기화한다.
- 에디터 재시작, 폴더 이동, 복사, 삭제와 복원, 패키징 및 독립 Client에서도 지원 범위의 참조가 일관되게 유지된다.
- 삭제 영향 분석과 사용처 조회는 별도 기능이다. 이 계획은 삭제 시 확인을 제거하지 않으며, 사용자가 참조 검사를 요청하는 경우의 검색 자체를 금지하지 않는다.
- 동적 문자열, 코드에서 조합한 경로, 미지원 플러그인과 외부 파일을 자동으로 ID 참조라고 가정하지 않는다. 지원 범위와 차단·진단 정책을 명시한다.

## 3. 식별과 해석 계약

### 3.1 영속 ID와 소유권

- 에셋 ID는 경로나 파일명과 무관한 충돌 가능성이 극히 낮은 영속 값이다. 0 또는 빈 값은 미할당으로 구분하고 생성 실패는 오류로 전달한다. 구체 형식과 생성 API는 플랫폼·직렬화·배포 호환성을 확인한 뒤 정한다.
- **이동·이름 변경·재임포트는 같은 에셋이면 ID를 유지**하고, 에디터 복사·복제·새 에셋 생성은 새 ID를 부여한다. 복사본 문서 내부 참조는 원본을 계속 가리킨다. 폴더 복사 시 복사 묶음 내부 참조를 복사본으로 재연결할지는 별도 정책 결정 전까지 기존 복사 의미를 유지한다.
- 사용자가 선택한 방식은 원본 파일과 함께 버전 관리하는 에셋별 메타데이터다. 엔진 전용 포맷뿐 아니라 이미지·오디오·그래프에도 같은 원칙을 적용할 수 있다. 폴더 이동 시 메타데이터가 함께 이동하며 파일 이동 시에는 원본과 메타데이터를 하나의 작업으로 처리해야 한다. 엔진 내장 에셋 정책은 아직 미확정이다.
- 메타데이터 경로는 원본 파일명 전체 뒤에 `.bamassetid`를 붙인다. 이 확장자는 에셋이 아닌 메타데이터 용도로 예약한다. 버전 1은 UTF-8 ASCII 텍스트 `BamAssetId 1`과 소문자 ID를 각각 한 줄에 기록하며 마지막 줄바꿈을 포함한다. 알 수 없는 버전·잘못된 형식·빈 ID를 구분해 거부한다. 명시적 Windows 파일 입출력 API는 작성되었지만 생성·이관 작업에는 아직 연결하지 않았다.
- 메타데이터는 영속적인 원천이며 `ID → 현재 URI` 및 필요 시 역방향 색인은 재구축 가능한 파생 데이터다. 색인만을 원천으로 삼아 복구 불가능한 ID를 만들지 않는다. 메타데이터 유실 시 새 ID를 조용히 발급해 기존 참조와 연결된 것처럼 처리하지 않는다.
- 현재 ID 발급은 수동 브라우저 명령과 일부 에셋 생성 경로, `AssetManager::Import/ImportAsync` 성공 결과에 연결되어 있다. 디렉터리 순회는 `.bam*` 출력만 대상으로 하며, 단일 파일 발급 경로는 일반 파일도 처리할 수 있다. 외부 복사·감시 이벤트·모든 내부 저장 경로까지 포괄하지는 않으므로 지원 범위의 참조가 전부 ID화되었다고 볼 수 없다.
- 프로젝트 복제·버전 관리에서는 메타데이터를 에셋과 함께 보존한다. 중복 ID는 임의로 한쪽을 선택하지 않고 양쪽 경로와 원인을 표시한다. 외부 복사에서 생긴 중복은 사용자가 원본과 복사본을 구분해 복구한다.
- 탐색기 등 외부 도구가 파일만 옮기고 메타데이터를 남기면 동일성을 보장할 수 없다. 함께 옮긴 경우의 감지와 색인 갱신을 지원하고, 단독 이동·메타데이터 삭제·이벤트 누락의 복구는 명시적으로 진단한다. 감시자의 이벤트 순서만으로 다른 파일을 자동 연결하지 않는다.

### 3.2 참조 해석 순서와 실패

1. ID가 있으면 저장된 경로는 힌트다. 그 경로의 에셋 ID가 일치하면 사용하고, 없거나 불일치하면 색인으로 같은 ID의 현재 URI를 찾는다.
2. 색인의 결과도 ID·타입·허용 마운트와 접근 상태를 확인한다. 중복 ID, 누락, 읽기 오류, 타입 불일치 또는 불완전한 색인은 구분하여 보고하고 잘못된 에셋을 대체 로드하지 않는다.
3. ID가 없는 구형 참조만 기존 경로·확장자 폴백을 사용한다. 이관 전에 경로가 이미 끊겼다면 이름만으로 자동 확정하지 않는다. 복구 대상과 후보를 보여주고 사용자 선택이 필요하다.
4. 런타임 해석과 검사 결과는 동일한 ID 판정을 사용한다. 에디터 검사는 누락·충돌·불일치·미지원 범위를 표시하며, 열린 문서 및 디스크 원문 보호를 지켜 명시적 복구나 저장 시에만 영속 데이터를 변경한다.

색인이 아직 준비되지 않았거나 감시 이벤트를 놓친 경우 실패를 성공처럼 반환하지 않는다. 초기화·갱신 완료 조건을 명시하고 필요할 때 색인을 재구축하되, **이동 명령마다 전체 참조 문서를 검색하는 방식으로 돌아가지 않는다.** 패널이 열린 상태에서도 이동 성공 후 전체 참조 재검사가 자동으로 연쇄 실행되지 않도록 증분 갱신 또는 지연 갱신을 설계한다. 사용자가 검사를 요청한 경우에는 필요한 범위를 조사할 수 있다.

### 3.3 저장 형식과 소비자

- 핸들은 `ResourceReferences`에 ID와 경로 힌트를 함께 저장한다. 직접 경로는 리소스 선로드 목록과 섞지 않고 별도 `AssetPathReferences` 목록에 엔티티 ID·컴포넌트·속성명과 함께 저장한다. 런타임 `Handle`을 영속 ID로 사용하지 않는다.
- `controllerPath`, `timelinePath`, `prefabAssetPath`, `graphFile`, C# 스크립트 경로가 비어 있을 때의 `NativeScriptComponent.luaScriptFile`, `TerrainComponent.DataPath`, 타임라인·모델·셰이더 내부 경로 등 핸들이 아닌 참조도 타입별로 조사한다. ID를 표현·해석하는 경계와 구형 필드 이관을 각 소비자에 연결한다. 일반 문자열·동적 로드를 무차별 치환하지 않는다.
- 저장 포맷 변경의 버전, 누락 필드, 알 수 없는 ID, 타입 오류, 구버전 에디터와의 호환·롤백 정책을 정한다. 새 필드가 없는 문서는 기존 의미로 읽고, 읽거나 쓸 수 없는 문서를 성공한 것으로 처리하지 않는다.
- 엔진 내장 리소스, 제작용 원본과 프로젝트 외부 참조는 소유·읽기 전용·배포 정책이 다르므로 0단계 목록에서 분류한다. 지원하지 않는 유형은 전환 완료로 간주하지 않는다.

## 4. 이관과 전환 안전장치

1. 원본 프로젝트 백업과 복사본 검증 절차를 마련한다. 에셋과 참조 문서를 조사해 유효한 경로, 누락·모호함, 읽기 불가, 외부 참조, 미지원 포맷을 구분한다. 예상 변경 목록을 보여주고 사용자의 확인 전에는 파일을 바꾸지 않는다.
2. 유효한 에셋에 ID를 할당하고 현재 해석 결과가 확정된 참조에만 ID를 기록한다. 각 포맷은 구조를 이해하는 기존 Archive/전용 처리 경로를 이용한다. 기존 경로 표기, BOM 및 64비트 값을 필요한 범위에서 보존한다.
3. 배치별 원문·메타데이터 백업과 충돌·원문 재검사, 실패 시 복구 및 재실행 정책을 둔다. 다른 프로세스의 변경이나 미저장 문서는 덮어쓰지 않는다. 부분 성공과 복구 실패는 남은 파일과 백업 위치를 표시한다.
4. **경로 전용 참조가 남은 프로젝트에서 기존 참조 갱신을 무조건 제거하지 않는다.** 전체 지원 범위와 미지원·읽기 불가 항목을 보고하고, 전환 준비가 확인되기 전에는 기존 보호 경로를 유지한다. 그러므로 이관 완료 전에는 현재의 이동 검사 비용이 남는다.
5. 전환 후에도 과거 데이터나 외부에서 들어온 경로 전용 문서가 생길 수 있다. 이를 탐지·표시하고 재이관할 방법과 이동 허용 조건을 구현 전에 확정한다. 검사 불완전 상태에서 안전하다고 단정하지 않는다.

이관 전에 이미 이동되어 경로만 남은 참조는 ID로 자동 복원할 근거가 없다. 최초 이관은 아직 유효한 참조를 기준으로 수행하고, 누락된 항목은 사용자 확인을 거친다.

## 5. 파일 작업·열린 상태·배포

- 파일과 메타데이터의 이름 충돌, 원본·목적지 교체, 읽기 전용, 작업 중 경로 및 파일 ID 검사와 묶음 롤백을 유지한다. 성공 후에만 ID 색인·`ResourceManager` 조회 키·브라우저 이력·열린 편집기 저장 대상·참조 패널 표시를 갱신한다. 실패 또는 취소 때 파일·색인·메모리·이력 커서가 일치해야 한다.
- 폴더 이동은 하위 에셋의 ID를 유지하고 색인의 경로 접두사를 갱신한다. 하위 대상 열거는 참조 문서 전체 검색과 다르지만 비용은 계측한다. 파일 Undo/Redo도 ID와 충돌을 검증하며 전체 사용처를 재검색하지 않는다.
- 로드된 객체·핸들·재생 상태, 씬 Undo/Redo 및 엔티티 복사 버퍼의 보호는 현재 동작을 기준으로 유지한다. ID 전환으로 불필요해진 개별 보호는 해당 소비자의 저장·복원 및 실패 경로 검증 후에만 제거한다. 진행 중 임포트·저장 작업과의 경로 충돌도 보호한다.
- 참조 검사 결과는 ID를 기준으로 현재 대상과 사용처를 표시한다. 누락·중복·불일치·미이관을 구분하며 지원하지 않는 문서와 읽기 실패를 검사 성공과 구분한다. 수동 검사와 관계 조회는 프로젝트를 조사할 수 있다.
- 빌드 의존성 수집은 ID에서 현재 URI로 해석한 결과를 포함하고 누락·중복·미지원 필수 참조를 게시 전에 보고한다. 배포 대상이 실제 사용하는 ID 색인 또는 매니페스트를 함께 생성한다. Client는 에디터 메타데이터나 원본 프로젝트에 의존하지 않고 개별 파일과 팩 마운트의 해당 항목을 해석해야 한다. 기존 URI 기반 동적 로드와 명시적 포함 목록도 유지한다. [쿠킹·팩 계획](../../Build/ClientAssetCookingAndPackingPlan.md)

## 6. 단계별 작업과 완료 기준

### 0단계: 현황 조사와 계약 확정

- [ ] 참조 저장·로드·검사·패키징의 실제 소비자를 유형별로 목록화한다. `ResourceHandle`, 직접 경로, 바이너리/JSON, 엔진 내장, 동적 로드, 플러그인, 제작 원본을 분리한다.
- [ ] 메타데이터 명명·ID 형식·생성 및 충돌 처리, 외부 파일 작업, 복사 묶음, 내장 에셋, 구버전 호환과 이관 실패 정책을 확정한다. 파일 감시자의 이벤트 유실과 색인 재구축 범위를 확인한다.
- [ ] 대표 프로젝트의 현재 이동 준비·재검사·패널 자동 갱신 시간을 기존 계측으로 기록한다. 측정값 없이 성능 향상을 단정하지 않는다.
- **완료:** 지원/미지원 표와 단계별 전환 조건이 기록되고, 사용자 데이터 손실 없이 이관할 방법이 정해진다.

현재 확인한 소비자와 남은 조사 범위:

| 구분 | 확인한 경로 | 고유 ID 연결 상태 |
|---|---|---|
| 핸들·참조 목록 | `ResourceHandleArchiveAdapter`와 `ResourceReference`: `AssetKey`·`AssetPath`와 선택적 `AssetId` 저장·복원 | 구현 및 사용자 빌드·검사 통과 보고. 레거시 참조 이관과 검사기의 ID 인식은 미연결 |
| 직접 경로 | 씬의 Animator·타임라인·프리팹·그래프·Lua 스크립트·지형 데이터 및 타임라인 내부 경로: `AssetPathRelocation`과 참조 검사기 | 그래프·Animator·씬/프리팹 타임라인·프리팹 인스턴스·`ActionTimelineAsset` 내부 경로·Lua/Terrain·`MaterialInterface::m_ShaderGraphPath`는 사용자 테스트 통과 보고. `Shader`의 DXIL·SPIR-V·WGSL 경로 ID 매핑과 회귀 검사는 작성했으며 사용자 검증 대기. 임포터는 프로젝트 루트 안의 실제 생성 바이너리에만 사이드카 ID를 발급하도록 연결; Engine 내장 경로는 경로 전용. 그 밖의 잔여 경로는 조사 미완료 |
| 참조 검사 | `ScanProject`와 빌드 의존성 수집은 프로젝트 문서의 핸들·지원 직접 경로를 ID로 해석 | ID 누락·중복·잘못된 값·색인 준비 상태 진단과 stale 경로 해석을 구현했고 사용자가 전체 테스트 통과를 보고했다. 이관·미지원 범위 보고 및 전체 순회에서 제외되는 바이너리는 별도 조사 |
| 배포 | `ClientPackage`는 시작 씬·추가 씬·명시적 에셋을 `AssetReferenceValidator`로 검사 | 미연결; 팩·내장 리소스의 실제 로드 경로 조사 필요 |
| 동적 경로·플러그인·제작 원본 | 일반 문자열 및 외부 코드에 저장된 경로는 구조 기반 참조 검사만으로 보장할 수 없음 | 지원 범위와 차단 정책 미확정 |

### 1단계: ID 원천과 색인

- **부분 작성 (2026-12-06):** `Engine::AssetId`는 16바이트 값, 소문자 표준 문자열 변환, 엄격한 파싱과 Windows `CoCreateGuid` 생성 오류를 제공한다. 빈 ID는 유효하지 않다. 비 Windows 생성은 명시적으로 미지원 오류를 반환하며 파싱은 공통으로 제공한다. 사용자가 `AssetIdCheck` 빌드·통과를 보고했다. 에셋 사이드카와 일부 임포트·생성 경로에 연결했지만, 파일 이동 때의 참조 검색은 아직 그대로다.
- **메타데이터 형식 작성 (2026-12-06):** 사용자 선택에 따라 별도 파일 방식을 택하고 `AssetIdentityMetadata`에 위 경로·버전 1 텍스트 변환을 추가했다. 잘못된 입력이나 미지원 버전에서 기존 출력은 보존한다. 사용자가 기존 `AssetIdentityMetadataCheck`의 빌드·통과를 보고했다.
- **파일 입출력 작성 (2026-12-06):** Windows에서 지정 루트 안의 파일과 조상 디렉터리를 열어 재분석 지점·하드링크를 거부한다. 메타데이터 읽기는 크기를 제한하고, 생성은 신규 임시 파일을 플러시한 뒤 열린 핸들로 기존 대상을 덮어쓰지 않고 게시한다. 실패 정리가 불가능하면 임시 경로를 반환한다. 비 Windows 입출력은 미지원 오류다. 안전한 발급 함수는 일부 생성·임포트 경로와 수동 명령에 연결했지만, 모든 생성 경로와 기존 참조 이관에는 연결되지 않았다. 강제 종료 뒤 임시 파일 복구나 네트워크 파일 시스템의 원자성은 보장하지 않는다. 배치 `new`와 에디터 PCH의 매크로 충돌로 빌드가 실패해 `std::construct_at`으로 수정했다. 이후 사용자가 메타데이터 생성 후 읽기 실패를 보고했고, 임시 폴더에서 파일명 뒤에 불필요한 문자가 붙은 파일을 확인했다. 이름 변경 버퍼에 종료 문자를 추가하고 정확한 파일명 검사를 보강했다. 사용자가 수정 후 빌드·`AssetIdentityMetadataCheck` 통과를 보고했다.
- **색인 작성 (2026-12-06):** `AssetIdentityIndex`는 ID별 에셋 경로 목록을 보관한다. 같은 ID가 둘 이상이면 `Find`가 결과를 반환하지 않고 `FindAll`로 모든 경로를 노출한다. `RebuildAssetIdentityIndex`는 루트 아래 `.bamassetid`를 순회해 정상 항목을 색인하고, 에셋 없는 메타데이터·형식 오류·읽기 실패를 별도 항목으로 모은다. 순회 자체가 실패하면 기존 색인을 바꾸지 않는다. 에셋별 메타데이터 누락 검출, 파일 감시·증분 갱신은 아직 없다. 사용자가 `AssetIdentityMetadataCheck` 등 전체 검사 통과를 확인했다.
- **브라우저·임포트 연결 부분 작성 (2026-12-06):** 콘텐츠 브라우저의 파일 이동·이름 변경·삭제 보관·Undo/Redo가 공통으로 쓰는 `MoveContentBrowserEntry`가 파일 옆에 `.bamassetid`가 있으면 함께 옮기고, 둘째 이동이 실패하면 원본 이동을 되돌린다. 목적지에 같은 메타데이터가 이미 있으면 파일을 옮기기 전에 거부한다. 폴더 이동은 하위 메타데이터가 함께 이동한다. 복사는 새 에셋이므로 폴더 복사에서 복사된 메타데이터를 제거하며 단일 파일 복사는 메타데이터를 가져오지 않는다. `AssetManager::Import/ImportAsync` 성공 시 대상 폴더의 `.bam*` 결과물에 ID를 발급하고, 생성 일부와 수동 명령도 발급 함수를 사용한다. 목록·검색에서 `.bamassetid`는 숨긴다. 외부 복사·감시 이벤트·일부 내부 생성/저장 경로는 미지원이며, 빌드와 실제 브라우저 동작은 완료 기준으로 확인해야 한다.
- **남은 범위:** 색인은 에디터 초기화·프로젝트 루트 변경에 연결했고, 조회 중 오래된 경로를 발견하면 제한된 재구축을 시도한다. 이동·생성·삭제 시 즉시 증분 갱신하는 통합과 외부 변경 감시는 남았다.
- [ ] 생성·임포트·재임포트에서 ID를 보존하거나 새로 부여하고 프로젝트 초기화·파일 감시·재시작에서 색인을 구성한다. 메타데이터와 에셋의 파일 작업 및 오류 복구를 연결한다.
- [ ] 중복 ID, 누락 메타데이터, 손상, 한글 경로, 파일/폴더 이동, 외부 작업, 복사·삭제·복원과 색인 재구축을 검사한다.
- **완료:** 프로젝트를 다시 열어도 동일한 에셋이 같은 ID를 가지며 불확실한 경우 임의로 다른 파일을 선택하지 않는다. 기존 참조 갱신은 아직 유지한다.

### 2단계: 참조 직렬화와 로드

- **1차 구현 (2026-12-06, 사용자 빌드·검사 통과):** `ResourceHandle`과 `ResourceReferences`에 선택적 `AssetId`를 저장·복원한다. 이전 경로 전용 문서는 계속 읽는다. ID가 있으면 경로는 힌트로 취급하며, 준비된 리졸버가 `NotFound` 또는 `Ambiguous`를 반환하면 다른 에셋으로 폴백하지 않는다. 리졸버가 없거나 `NotReady`면 현재 어댑터는 기존 경로 해석으로 돌아간다. 엔진 리졸버 인터페이스와 씬 아카이브 검사를 추가했다. 참조 검사기는 아직 이 ID를 사용하지 않는다.
- **에디터 리졸버 작성 (2026-12-06, 사용자 빌드·전체 검사 통과):** `AssetManager`가 시작 시 색인을 구성하고 엔진 전역 리졸버를 등록한다. 경로에서 ID를 찾는 조회는 사이드카 수정 시간을 이용해 캐시하며, ID 조회의 누락이나 색인의 오래된 경로를 발견하면 1초 간격 제한으로 한 번 재색인한다. 유효한 중복은 `Ambiguous`로 유지한다.
- **그래프 직접 경로 작성 (2026-12-07, 사용자 빌드·전체 검사 통과):** 씬·프리팹에 `AssetPathReferences`를 별도로 저장한다. 각 항목은 엔티티 영속 ID, 컴포넌트, 속성, 경로 힌트와 에셋 ID를 담는다. `GraphBindingComponent.graphFile`을 연결했다. ID 누락·중복이면 문서 로드를 실패시켜 다른 그래프를 잘못 사용하지 않는다. 리졸버 미준비는 기존 경로 폴백을 허용한다.
- **Animator 경로 작성 (2026-12-07, 사용자 빌드·전체 검사 통과):** 공통 매핑에 `AnimatorComponent.controllerPath`를 추가했다. 저장 문자열을 가상 경로로 변환해 ID를 기록하고, 로드 시 stale 경로를 ID로 해석해 UTF-8 경로로 갱신한다. `SceneArchiveCheck`는 오래된 경로와 누락·중복 ID를 검사한다.
- **타임라인 경로 작성 (2026-12-07, 사용자 빌드·전체 검사 통과):** 공통 매핑에 `ActionTimelineComponent.timelinePath`를 추가했다. 씬 JSON·BEVE와 프리팹에서 ID를 저장·해석하며 누락·중복 ID도 거부한다.
- **프리팹 인스턴스 경로 작성 (2026-12-07, 사용자 빌드·전체 검사 통과):** 씬의 `PrefabInstanceComponent.prefabAssetPath`와 중첩 프리팹 경로를 공통 매핑에 추가했다. 프리팹 문서의 루트 연결 컴포넌트는 기존대로 제외하고, 하위 중첩 인스턴스 연결은 유지한다. `SceneArchiveCheck`에서 씬·프리팹 직렬화와 누락·중복 ID 실패를 검사했다.
- **타임라인 에셋 내부 경로 작성 (2026-12-07, 사용자 빌드·전체 검사 통과 보고):** `ActionTimelineAsset::WriteArchive/ReadArchive`에 선택적 `AssetPathReferences`를 추가했다. 필드 선택자는 `m_ModelPath`와 `m_NotifyTracks[i].Notifies[j]` 아래 사운드·VFX·파티클·메시 파티클 경로이며, 기존 매핑 없는 파일은 경로 전용으로 계속 읽는다. 해석 실패 시 후보 객체만 수정해 기존 리소스 상태를 보존하고, 리졸버 `NotReady`에서만 저장 경로를 유지한다. `SceneArchiveCheck`에 오래된 경로, 각 필드, 누락·중복 ID와 실패 시 원본 상태 보존 검사를 추가했다. `MeshParticleEffectPath`도 기존 이동 준비 경로 갱신에 포함했다.
- **문서와 함께 옮겨진 경로 전용 참조 대체 (2026-12-14, 작성·사용자 빌드 전):** 핸들 읽기에서 ID가 **없는** 참조가 해석되지 않으면 `detail::FindMovedWithDocument`가 읽는 문서(`ResourceArchiveContext::DocumentPath`)의 가까운 상위 폴더 3단계 중 저장 경로에도 있는 폴더 이름을 기준점으로 삼아 그 아래 같은 상대 경로를 찾는다(예: 탐색기로 폴더째 옮긴 모델의 `Meshes/*.bammesh`). 찾으면 경고 로그를 남기고 로드하며, 문서를 다시 저장해야 새 경로가 기록된다. ID가 있는 참조는 대체하지 않는다. 계기: 임포트 생성물은 모델 저장 뒤에 ID가 발급되어(`IssueImportedAssetIdentities`) 현재 `.bammodel`의 메시 참조 대부분에 `AssetId`가 없다. 폴더 이름 변경(기준 폴더 이름이 바뀐 경우)은 다루지 않는다. 검사: `ResourceHandleCheck`의 `CheckMovedWithDocument`.
- **씬 스크립트·지형 경로 작성 (2026-12-07, 사용자 빌드·전체 테스트 통과 보고):** 공통 `AssetPathReferences`에 `NativeScriptComponent.luaScriptFile`(C# 경로가 비어 있을 때만)과 `TerrainComponent.DataPath`를 추가했다. 씬·프리팹 아카이브가 같은 수집·해석 경로를 사용하며, `SceneArchiveCheck`에 씬 JSON·BEVE와 프리팹 JSON의 두 필드 저장 및 오래된 힌트 ID 재해석 검사를 추가했다.
- **머티리얼 셰이더 그래프 경로 작성 (2026-12-07, 사용자 테스트 통과 보고):** `MaterialInterface::m_ShaderGraphPath`를 `AssetPathReferences`의 단일 항목으로 저장하고 로드 시 ID로 현재 URI를 해석한다. 경로 전용 구형 문서는 그대로 읽는다. 색인 미준비 시 저장 경로를 보존하되, 편집된 경로와 캐시된 ID가 불일치하면 오래된 ID로 조용히 저장하지 않고 실패한다. `SceneArchiveCheck`에 stale 경로, NotReady·NotFound·Ambiguous·잘못된 ID, path-only 호환, NotReady 경로 갱신 검사를 추가했다. 첫 실행에서 테스트 픽스처의 raw JSON 경로 검색이 실패해 `JsonArchive::Decode/Write/Encode`로 수정했고, 사용자가 수정 후 테스트 통과를 보고했다.
- **셰이더 바이너리 경로 ID 매핑 작성 (2026-12-07, 사용자 빌드·`SceneArchiveCheck` 통과 보고):** `Shader::m_DxilPath`, `m_SpirvPath`, `m_WgslPath`의 프로젝트 경로만 선택적 `AssetPathReferences`로 저장하고, `ReadArchive`에서 ID 해석 결과를 보관한 뒤 `Resource::ReadArchive`가 호출하는 `OnPostLoad`에서 RHI 셰이더 생성 전에 적용한다. 오래된 경로가 다른 ID로 해석되더라도 캐시된 ID를 우선하고, `NotReady`는 원래 힌트와 ID를 보존하며 `NotFound`·`Ambiguous`는 실패한다. `ShaderImporter`는 프로젝트 루트 안에 실제 존재하는 생성 바이너리에만 ID 사이드카를 발급한다. 기존 경로 전용 아카이브는 계속 읽고, Engine 내장 경로는 경로 전용으로 남긴다. `SceneArchiveCheck`가 stale 힌트·NotReady·누락/중복 대상·path-only 호환을 검사한다. 실제 임포트로 생성 바이너리 사이드카 발급을 확인하는 수동 검증은 남았다.
- [ ] 직접 경로 소비자를 유형별로 전환한다. 열린 씬·프리팹·그래프·Animator·타임라인과 바이너리 의존성은 각각 별도 지원·검증 상태를 기록한다.
- **완료:** ID가 있는 참조는 파일 위치가 바뀌거나 옛 위치에 다른 파일이 있어도 올바른 대상을 찾는다. JSON·BEVE, 콜드 스타트와 씬 이력을 확인한다.

### 3단계: 참조 검사와 기존 프로젝트 이관

- **참조 검사 부분 구현 (2026-12-07, 사용자 빌드·전체 테스트 통과 보고):** `ScanProject`와 `ValidateBuildRoot`가 핸들 `AssetId` 및 씬·프리팹의 `AssetPathReferences`를 현재 URI로 해석한다. 잘못된 ID, ID 대상 누락, 중복 및 색인 미준비는 별도 문제로 표시하고 불완전한 이동 분석으로 취급한다. 이동 준비는 ID가 유효한 참조의 경로 힌트를 문서에 다시 쓰지 않는다. Asset Reference 및 Build Profile UI·CSV 번역 키를 연결했으며, stale handle/direct-path, 누락·중복·미준비·잘못된 ID와 legacy path-only 사례의 `AssetReferenceCheck` 회귀 검사를 추가했다.
- **읽기 전용 미리보기 API·UI 작성 (2026-12-07):** `PreviewLegacyReferenceMigration()`이 지원하는 JSON·BEVE 문서를 훑어 ID가 저장되지 않은 핸들·직접 경로를 분류한다. 현재 대상 파일이 프로젝트 에셋 루트 안에 있고, 경로→ID 및 ID→현재 경로가 같은 실제 파일을 가리킬 때만 `Ready`로 판정한다. 누락 파일·ID·중복 ID·색인 미준비·외부/프로젝트 외부 경로·ID와 경로 불일치·읽기 실패는 별도 상태다. 순회/파싱 실패는 미리보기를 불완전으로 표시한다. Asset Reference 패널에 사용자 요청 방식의 미리보기 탭을 추가하고 결과를 파일·필드·현재 대상·ID·상태로 표시한다. `Editor.AssetRefMigration.csv`에 새 표시 키를 두었다. `AssetReferenceCheck`는 직접 경로와 핸들, 누락 대상, 누락 ID, 중복/미준비 색인 및 원문 불변성을 검사한다. API와 UI는 미리보기 전용이며 에셋 메타데이터와 참조 문서를 쓰지 않는다. UI·로캘 검증은 사용자 실행 대기다.
- **미리보기 안전성 보강 (2026-12-07, 사용자 테스트 통과 보고):** 이전 미리보기는 같은 경로의 다른 항목에 ID가 있으면 미이관 핸들을 숨길 수 있었다. 핸들은 각 객체의 `AssetId`로 판정하고 잘못된 값은 별도로 표시한다. `Ready`는 대상 ID 확인일 뿐 이관 적용 가능 판정이 아니다. UI는 현재 결과가 일부 지원 문서에 대한 시점별 스냅샷이라고 안내한다. 사용자 테스트 통과를 보고받았으며 UI 수동 확인은 별도 보고되지 않았다.
- **씬·프리팹 개별 매핑 식별 (2026-12-07, 사용자 테스트 통과 보고):** 읽기 전용 미리보기에서 `EntityId`·컴포넌트·속성으로 실제 직접 경로와 ID 매핑을 대조한다. 같은 경로여도 ID가 없는 다른 엔티티는 별도로 표시하고, 중복·존재하지 않는 선택자·잘못된 ID·경로 불일치는 문서의 직접 경로를 미확인으로 처리한다. `AssetReferenceCheck`의 씬·프리팹 혼합 사례와 잘못된 매핑 사례에 대해 사용자가 테스트 통과를 보고했다.
- **리소스 `FieldPath` 개별 매핑 식별 (2026-12-07, 사용자 테스트 통과 보고):** 타임라인의 모델·트랙별 노티파이 경로, 머티리얼 그래프 및 셰이더 바이너리 경로를 실제 필드 선택자와 대조한다. 같은 경로의 다른 필드는 따로 분류하며 잘못된 인덱스·중복 선택자·잘못된 ID·경로 불일치·미지원 매핑과 손상 구조는 미확인으로 표시한다. JSON·BEVE 타임라인, 머티리얼·셰이더 및 오류 사례에 대해 사용자가 테스트 통과를 보고했다.
- **리소스 직접 경로 메모리 제안 작성 (2026-12-07, 사용자 테스트 통과 보고):** 프로젝트 에셋 루트의 JSON 타임라인·머티리얼·셰이더에서 기존 매핑을 검증하고 ID가 없는 직접 필드가 모두 `Ready`이면 원문과 ID 매핑을 추가한 제안을 반환한다. 누락·중복·미준비 ID 등 미해결 항목은 부분 제안 없이 반환한다. 기존 매핑 유지, 동일 대상의 개별 필드, BOM·64비트 값, 원문 불변, 재계획 및 원문 변경 검사에 대해 사용자가 테스트 통과를 보고했다.
- **원문 보존 제안 보강 (2026-12-07, 사용자 테스트 통과 보고):** 전체 재직렬화 대신 새 매핑만 직렬화해 원본의 루트 객체 또는 기존 배열 끝에 삽입하고, 결과를 다시 파싱해 매핑을 검사한다. 동일 객체의 중복 키는 이스케이프를 해석해 거부하며, 중첩 깊이 128을 초과하거나 위치를 확인할 수 없는 문서도 거부한다. BOM·공백·기존 필드와 숫자 표기는 삽입 부분 밖의 원본 바이트를 유지한다. 사용자가 회귀 테스트 통과를 보고했다.
- **실제 리소스 아카이브 회귀 검사 (2026-12-07, 사용자 테스트 통과 보고):** 엔진 `WriteArchive`로 생성한 경로 전용 타임라인·머티리얼·셰이더의 이관 제안을 각각의 `ReadArchive`로 읽는다. 원래 경로가 다른 ID를 가리켜도 기존 ID의 새 경로를 해석하고, 일반 속성을 유지하며, 대상 ID가 누락·중복되면 로드를 거부하는 사례에 대해 사용자가 테스트 통과를 보고했다. 실제 파일 적용이나 GPU 생성 검증은 아니다.
- **기존 ID 매핑 해석 검사 (2026-12-07, 사용자 테스트 통과 보고):** 리소스 JSON 이관 제안에서 이미 ID가 기록된 각 필드도 ID→현재 URI와 URI→ID를 조회하고 프로젝트 에셋 루트의 실파일인지 확인한다. 낡은 힌트가 없거나 다른 에셋에 재사용되어도 현재 ID 대상이 유효하면 허용한다. ID 누락·중복·색인 미준비·역조회 불일치·프로젝트 외부 대상은 `ExistingReferenceIssues`에 보고하고 변경 제안을 만들지 않는다. 이관할 경로가 없어도 오류를 확인하며 사용자가 테스트 통과를 보고했다.
- **`.actiontimeline` JSON 제안 확장 (2026-12-07, 사용자 테스트 통과 보고):** 기존 JSON 리소스와 같은 원문 보존·ID 검사를 타임라인 전용 확장자에도 적용한다. 확장자와 `ActionTimeline` 리소스 타입이 맞지 않으면 미지원, JSON이 아니면 읽기 실패로 반환한다. 실제 `LoadFromFile`로 제안의 사본을 읽는 검사와 부분 매핑·잘못된 매핑·재계획 사례에 대해 사용자가 테스트 통과를 보고했다.
- **씬·프리팹 직접 경로 제안 작성 (2026-12-07, 사용자 테스트 통과 보고):** `.bamscene.json`과 `.bamprefab.json`에서 엔티티 ID·컴포넌트·속성별 기존 매핑을 검사하고 경로 전용 참조의 ID 매핑을 원문 내부에 삽입한 메모리 제안을 만든다. 기존 ID의 현재 대상도 검증하며 하나라도 미해결이면 부분 제안을 만들지 않는다. 원문 보존·재계획·잘못된 매핑·씬과 프리팹 엔진 아카이브 읽기 검사에 대해 사용자가 테스트 통과를 보고했다.
- **씬·프리팹 선로드 목록 제안 작성 (2026-12-07, 사용자 테스트 통과 보고):** `ResourceReferences`의 각 항목에만 ID를 추가하는 별도 메모리 제안을 만든다. 경로 또는 키 하나만 있거나 둘이 완전히 같은 경우만 신규 이관하며 서로 다른 경우 별칭의 실제 대상이 같다고 추정하지 않고 확인 필요로 보고한다. 기존 ID, 중복 항목 및 ID 추가 후 중복을 검사하고 미해결이면 부분 제안을 만들지 않는다. 원문 보존과 엔진 `ReadResourceReferences` 재읽기 등에 대해 사용자가 테스트 통과를 보고했다. 컴포넌트의 핸들 객체는 변경하지 않는다.
- **SpriteRenderer 직접 핸들 제안 작성 (2026-12-07, 사용자 테스트 통과 보고):** 씬·프리팹의 `SpriteRendererComponent`에서 리플렉션 타입과 코덱이 일치하는 `spriteHandle`, `meshHandle`, `materialHandle`을 개별적으로 확인해 경로 전용 객체에 ID를 삽입하는 메모리 제안을 만들었다. 실제 아카이브 생성 및 이동된 Sprite 핸들의 씬·프리팹 로드, 원문 불변과 미해결 사례에 대해 사용자가 테스트 통과를 보고했다.
- **등록된 컴포넌트 직접 핸들 제안 확장 (2026-12-07, 검증 대기):** 생성된 리플렉션의 프로퍼티 타입 중 `ResourceHandle<T>`를 엔진 코덱 등록 시 기록하고, 등록된 컴포넌트의 직접 프로퍼티를 타입과 직렬화 정책에 따라 식별한다. `SpriteRendererComponent` 전용 API의 범위는 유지한다. 추가 컴포넌트와 엔진 아카이브 로드 검사는 사용자 검증 대기다. 대상 파일의 리소스 타입은 아직 검증하지 않는다.
- **통합 씬·프리팹 이관 계획 및 원자적 배치 적용 UI 작성 (2026-12-07, 빌드·테스트 통과 / 에디터 실환경 확인 대기):**
  - `PlanSceneMigration`이 씬·프리팹 JSON의 직접 경로(`AssetPathReferences`), `ResourceReferences`, 등록된 직접 컴포넌트 핸들(`PlanSceneDirectHandleMigration`) 단계를 순차 합성해 한 문서의 단일 `AssetReferenceEdit`를 만든다.
  - `PlanProjectReferenceMigration`이 프로젝트 에셋 루트 내 지원 JSON 문서를 순회해 적용 가능 `Edits`와 미해결·차단 문서를 분리 수집한다(BEVE 문서는 `BlockedDocuments`로 분류).
  - `ApplyProjectReferenceMigration`이 미저장 문서(`dirtyDocuments`) 차단, `.bam/asset-reference-migration/<pid>-<tick>-<index>` 백업 생성, `ApplyMoveReferences` 기반 쓰기 잠금·원문 바이트 재확인·일괄 쓰기 및 역순 롤백을 수행한다.
  - `AssetReferencePanel` 미리보기 탭에 적용 가능 요약, 확인 모달(`DrawMigrationConfirmModal`), `CanRepairAssetReferenceSource` 기반 미저장 문서 차단, 결과 배너/토스트 및 `Editor.AssetRefMigration.csv` 한·영 키를 연결했다.
  - `AssetReferenceCheck`에 `CheckUnifiedSceneMigration`(81번), `CheckProjectReferenceMigrationApply`(82번) 회귀 검사를 추가했다.
- **색인 준비 상태 구분 및 누락 ID 메타데이터 발급 보강 (2026-12-07, 빌드·테스트 통과 / 에디터 실환경 확인 대기):**
  - `IAssetIdResolver::LookupId`와 `EditorAssetIdResolver::LookupId`를 추가하고 `ClassifyLegacyReference`/`ClassifyExistingReference`에 연결해, 색인 미준비(`NotReady`)를 `MissingAssetId`가 아닌 `AssetIdIndexNotReady`로 정확히 구분한다.
  - `AssetReferenceValidator::IssueMissingAssetIdsForMigration`이 `MissingAssetId`로 분류된 프로젝트 내부 실파일에 `EnsureAssetIdentityMetadataFile`로 `.bamassetid`를 안전하게 발급한다(기존 손상 메타데이터는 덮어쓰지 않고 실패로 보고, 발급 후 `AssetManager::RebuildAssetIdentityIndex` 호출).
  - `AssetReferencePanel` 미리보기 탭에 `누락된 에셋 ID 발급 (N)` 버튼과 결과 배너를 연결했고, `AssetReferenceCheck`에 `CheckMigrationLookupNotReadyAndIdIssuance`(83번)를 추가했다.
- **제안의 제한:** `PlanProjectReferenceMigration`은 미등록 컴포넌트, 기반 클래스·중첩 객체·컨테이너의 핸들, 대상 리소스 타입 검증을 아직 다루지 않는다. BEVE·미지원 문서는 차단 목록으로 분리되므로 이관 완료 기준 충족 전에는 이동 시 전체 참조 검색을 유지한다.
- **선행 조건:** 문서별 구조를 이해하는 이관 준비 단계에서 씬·프리팹의 엔티티 ID/컴포넌트/속성과 타임라인 등의 `FieldPath`를 개별 검증해야 한다. 잘못되거나 중복된 매핑, 경로 불일치, 미지원 데이터, 미저장 문서 및 원문 변경을 식별하지 못하면 쓰기를 허용하지 않는다.
- [ ] 미리보기 결과를 패널에 표시하고 미지원 경로/문서 및 ID 오류를 사용자가 안전하게 복구하는 흐름을 완성한다.
- [ ] 미리보기·백업·사용자 확인·실패 복원·재실행을 갖춘 이관을 제공하고 지원 범위의 잔여 경로 전용 참조를 보고한다.
- **완료:** 복사한 기존 프로젝트에서 정상·누락·충돌·중단 후 재실행을 검증하고, 전환 준비 조건과 미지원 범위가 명확하다.

#### 세부 구현 순서

1. **읽기 전용 인벤토리 (현재):** 지원 JSON·BEVE 문서에서 ID가 없는 구조화된 참조를 열거한다. `Ready`는 프로젝트 내 대상 실파일과 양방향 고유 ID 매핑이 일치할 때만 부여한다. 어떤 파일도 만들거나 수정하지 않는다.
2. **사용자 미리보기 UI (코드 작성, 실환경 검증 대기):** 파일·필드·현재 대상·ID·상태를 보여준다. 스캔이 불완전하거나 항목이 불확실하면 UI에서 이를 명시하고, 미리보기 자체는 파일을 변경하지 않는다. 알려진 씬·프리팹 및 리소스의 직접 경로만 개별 대조하며, 다른 매핑은 미확인으로 보고한다. 알 수 없는 문서 포맷은 전환 완료로 간주하지 않는다.
3. **적용 계획과 원자적 배치 (코드 작성, 빌드·실환경 검증 대기):** JSON 리소스 및 씬·프리팹 통합 이관 계획(`PlanResourcePathMigration`, `PlanSceneMigration`, `PlanProjectReferenceMigration`)과 원문 재확인·미저장 문서 차단·백업·롤백 배치 적용(`ApplyProjectReferenceMigration`) 및 `AssetReferencePanel` 확인 모달을 연결했다. 기반 클래스·중첩 핸들·BEVE·ID 자동 발급·재실행 저널 복구는 후속 범위로 남는다.
4. **재실행 및 범위 판정:** 저널 복구, 사용자 취소, 외부 수정, 읽기 전용, 중복·미발견 ID 및 재실행을 검사한다. 지원하지 않는 데이터와 동적 참조를 따로 보고하고, 이관 완료 기준 충족 전에는 이동 시 전체 참조 검색을 유지한다.

### 4단계: 파일 이동 전환

- **코드 작성 및 자동 검증 통과 (2026-12-07, 에디터 실환경 재확인 대기):**
  - `AssetManager`에 프로젝트 루트 단위 이관 검증 상태(`SetIdentityMigrationVerified` / `IsIdentityMigrationVerifiedFor`)를 추가하고, `PlanProjectReferenceMigration`이 미해결·차단 없이 0건임을 확인하면 검증됨으로 기록한다.
  - `AssetReferenceValidator::CanSkipMoveReferenceScan`이 ID 색인 준비·무결성, 이관 검증 완료, 이동 대상(파일 및 폴더 하위)의 유효한 `.bamassetid` 보유 여부를 확인한다.
  - `ContentBrowserPanel::PrepareFileMove`는 `CanSkipMoveReferenceScan`이 참이면 `PrepareMoveReferences` 전체 프로젝트 검색 없이 즉시 준비 완료(`m_MoveIdentityMode = true`)하고, `ConfirmFileMove` / `ReplayAssetMove`(`SkipReferenceScan`)는 실행·Undo/Redo 시 `ValidateMoveReferences`·`AnalyzeMove`·`ApplyMoveReferences`를 생략하되 라이브 상태 갱신(`PrepareAssetMove`, `RelocateFileResources`, `relocation.Apply()`)과 파일·메타데이터 동반 이동(`ReplayFileMoves`) 및 색인 갱신(`RebuildAssetIdentityIndex`)은 유지한다.
  - `ContentBrowserPanel::SubmitFileMoves`는 이동된 참조 문서만 `RequiresFullScan = false`로 증분 갱신하고, `AssetReferencePanel::OnRelocationCommitted`는 이동 직후 전체 스캔을 예약하지 않는다.
  - `AssetReferenceCheck`에 `CheckIdentityMoveScanGate`(84번) 회귀 검사를 추가했다.
- [ ] 3단계의 전환 조건을 충족한 범위부터 이동 준비와 실행·Undo/Redo의 전체 참조 검색 및 참조 문서 재기록을 제거한다. 파일 자체의 안전 검사, 라이브 상태 갱신과 실패 복원은 남긴다.
- [ ] 참조 패널의 이동 후 자동 갱신이 전체 문서 검색을 유발하지 않도록 한다. 삭제 검사와 사용자의 명시적 참조 검사는 별도로 유지한다.
- **완료:** 파일·폴더 이동과 이름 변경, 잘라내기/드롭 및 Undo/Redo에서 전체 참조 검색이 실행되지 않는다. 참조 문서 바이트는 이동만으로 바뀌지 않고 로드·검사에서 ID를 해석한다.

### 5단계: 빌드·Client와 실환경 검증

- **코드 작성 및 자동 검증 통과 (2026-12-07, 독립 Client 실환경 검증 대기):**
  - `Engine::ManifestAssetIdResolver` (`AssetIdResolver.h/.cpp`): `Config/AssetIdManifest.json`(버전 1)을 로드해 정적 `AssetId -> 가상 URI` 및 역방향 조회를 제공하며, 중복 ID는 `Ambiguous`, 미등록 ID는 `NotFound`, 미로드 상태는 `NotReady`를 반환한다.
  - `ExportClientPackage` (`ClientPackage.cpp`): 스테이징된 `Assets/` 내 `.bamassetid` 에디터 메타데이터 파일을 제거하고, 활성 리졸버로 각 스테이징 프로젝트 에셋의 ID를 수집·중복 검증한 뒤 `Config/AssetIdManifest.json`을 생성·검증해 개별 파일 배포 및 `.bampak` 배포에 모두 포함한다.
  - `ClientGameRuntime` (`ClientGameRuntime.h/.cpp`): `TryMountPackages()` 직후 `TryLoadAssetIdManifest()`로 `Config/AssetIdManifest.json`을 로드해 `Engine::SetAssetIdResolver(&m_AssetIdResolver)`를 등록하고, `Free()`에서 해제한다.
  - `SceneArchiveCheck`에 `CheckManifestAssetIdResolver` 회귀 검사를 추가했다.
- [ ] 빌드의 의존성 수집·개별 파일 배포 및 팩 배포가 ID 색인과 누락 진단을 사용하도록 연결한다. 동적 경로와 미지원 의존성의 명시적 포함 정책을 유지한다.
- [ ] 독립 위치의 Client에서 재시작·씬/프리팹 전환과 대표 리소스를 검사하고, 개발 프로젝트가 누락을 가리지 않는지 확인한다.
- **완료:** 테스트·수동 점검·미지원 항목과 실제 측정 결과를 기록한다. 사용자 확인 전에는 완료로 표시하지 않는다.

## 7. 검증 매트릭스

| 구분 | 확인할 조건 | 통과 기준 |
|---|---|---|
| ID 수명 | 생성, 이동·이름 변경, 재임포트, 파일·폴더 복사, 삭제/Undo | 같은 에셋은 ID 유지, 새 복사본은 새 ID, 충돌은 진단 |
| 로드 | 저장 후 이동, 재시작, 옛 경로에 다른 동명 파일 생성 | ID가 같은 원래 에셋만 로드; 없거나 중복이면 명시적 실패 |
| 참조 검사 | ID 누락·중복·손상·타입 불일치·미지원 문서 | 로드와 일치하는 결과, 오류 원인과 원본 문서 표시 |
| 이관 | 유효 구형 참조, 이미 누락, 읽기 전용, 외부 수정, 중간 실패 | 미리보기와 백업; 불확실한 연결 거부; 실패·재실행에서 데이터 보존 |
| 파일 이력 | 다중 이동·폴더 이동, 충돌, Undo/Redo, 실패 복원 | 파일·메타데이터·색인·열린 상태·커서 일치; 다른 파일 덮어쓰지 않음 |
| 문서 불변 | 다른 씬·프리팹·바이너리가 대상 참조 중인 채 이동 | 이동만으로 해당 참조 문서 바이트 불변; 이후 로드와 검사는 성공 |
| 런타임 | 개별 파일과 팩, 독립 Client, 개발 경로 제거 | 필요한 대상 포함; 누락·중복 시 게시 또는 로드 오류 |
| UX·성능 | 한·영, 한글/공백 경로, 열린 편집기, 대규모 프로젝트 | 이동 전·직후·Undo/Redo에 전체 참조 검색 없음; UI 막힘과 시간은 실측 기록 |

기존 `AssetReferenceCheck`, `EditorHistoryCheck`, `SceneArchiveCheck`, `GraphExecutionCheck`와 패키징 관련 검사에 해당 단계의 회귀 사례를 추가한다. 에디터의 입력·로캘·공통 UI는 [지침 14·19절](../../Guidelines/EngineEditorClientGuidelines.md), 정적·헤드리스·실환경 판정은 [UX 검증](../../Testing/EditorUXTestGuidelines.md)을 따른다. 새 문구는 기존 키를 우선하고 필요한 경우 CSV 원본에 한·영을 추가하며 생성 JSON은 직접 수정하지 않는다.

구현 후 사용자가 기존 검사와 추가한 검사 대상을 확인하여 실행한다.

```powershell
cmake --preset x64-debug -DBUILD_TESTING=ON
cmake --build --preset x64-debug --config Debug --target Editor BamAssetWorker AuditLocalization SceneArchiveCheck AssetReferenceCheck EditorHistoryCheck GraphExecutionCheck
ctest --preset x64-debug --output-on-failure -R "AssetWorkerModelCheck|SceneArchiveCheck|AssetReferenceCheck|EditorHistoryCheck|GraphExecutionCheck|LocalizationAuditUtility"
```

위 명령은 기존 검사에 대한 출발점이다. 새 ID 색인·이관·Client 검사가 추가되면 해당 대상과 명령을 단계별로 보완한다. 이번 계획 작성에서는 빌드·테스트·실환경 검증을 실행하지 않았다.
