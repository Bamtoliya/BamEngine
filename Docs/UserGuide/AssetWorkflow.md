# 에셋과 프리팹

[사용자 가이드 목차](README.md)

> 기준: [main / 770e3adb](https://github.com/Bamtoliya/BamEngine/commit/770e3adb81e3a4e9ea692996df09942e74587f28), 2026-11-28 KST. 정적 조사 기반이며 빌드·실행 검증은 별도다. [상태 표기](README.md#상태-표기)

> **최신 동기화 (2026-12-23):** [현재 변경 대조 및 실습/검증 범위](#2026-12-23-최신-구현-대조-b75a19b5). 이 절이 변경된 부분에 우선하며 아래 원 작성 기준과 과거 검증 기록은 유지한다.

## 임포트

`File → Import Asset`을 이용해 모델 및 텍스처를 가져온다. ToolBar 소스에서 FBX, OBJ, glTF, GLB 모델 분기와 PNG, JPG/JPEG 등 텍스처 분기를 확인했다. 나머지 포맷은 현재 파일 선택 필터 및 importer에서 확인한다.

1. 프로젝트 안에 Models, Textures, Materials 등의 작업 폴더를 만든다(권장 분류).
2. 원본 파일을 선택해 임포트하고 옵션 및 출력 경로를 검토한다.
3. 하단 작업 상태 및 알림에서 완료/실패를 확인한다.
4. Content Browser에서 생성된 에셋을 확인하고 모델·머티리얼·텍스처 편집기로 연다.
5. 대상 엔티티의 Inspector에서 리소스 선택기 또는 지원되는 Drag & Drop으로 연결한다.

## 생성

콘텐츠 브라우저의 빈 공간, 왼쪽 폴더 트리, 오른쪽 그리드의 폴더를 우클릭하고 **생성**을 선택한다. 트리와 그리드에서 폴더를 우클릭하면 그 폴더에 파일을 만든다. 생성한 항목은 브라우저에서 선택되고 이름을 바로 바꿀 수 있다. `Engine://` 등 쓰기 제한 경로에서는 생성 메뉴가 비활성화된다.

- **머티리얼과 렌더링** · 머티리얼, 머티리얼 인스턴스, 셰이더 그래프, 후처리 프리셋을 생성한다. 새 셰이더 그래프는 Material Editor의 **셰이더 그래프** 필드에서 선택한다. 후처리 프리셋은 Scene View 설정을 `.bampostfx.json`으로 저장한다. 파일을 열면 Post FX 패널이 표시되며, 수정한 설정은 **프리셋 에셋 저장**으로 다시 저장할 수 있다.
- **씬과 로직** · 씬, 프리팹, 지형 레이어, 물리 재질, 비주얼 스크립트, Animator Controller, 액션 타임라인을 생성한다. 새 Animator Controller에는 기본 `Idle` 상태가 들어 있다.
- **스프라이트와 이펙트** · 스프라이트는 텍스처를 선택해 생성한다. 스프라이트 애니메이션은 선택한 스프라이트를 첫 프레임으로 저장하며 Sprite Animation 컴포넌트에서 선택할 수 있다. 여러 슬라이스로 클립을 만들려면 Sprite Editor의 애니메이션 생성기를 사용한다. 파티클 이펙트와 합성 VFX를 각각 생성할 수 있다.
- **데이터** · CSV는 Data Table Editor에서 편집한다. **데이터 파일** 하위 메뉴에서 만든 JSON, INI, CFG, TOML, YAML, XML은 연결된 외부 편집기로 연다.

타일맵은 씬의 `TilemapComponent`와 타일 팔레트에서 작성한다. 지형 높이·스플랫 데이터인 `.bamterrain`은 지형이 포함된 씬을 저장할 때 생성한다. 텍스처·모델 등 임포트 결과를 이동할 때는 참조까지 갱신하는 에디터 파일 작업을 사용한다.

### 생성 흐름 확인

1. 서로 다른 프로젝트 폴더에서 빈 공간·트리·그리드 폴더 메뉴로 생성한다. 각 파일이 지정한 폴더에 생기고 이름 입력이 열리는지 확인한다. 같은 종류를 두 번 만들면 기존 파일을 유지하고 새 이름으로 생성해야 한다.
2. 텍스처나 스프라이트 선택을 취소하면 새 파일이 생기지 않아야 한다. 읽기 제한 폴더에서는 세 메뉴 모두 생성이 비활성화되어야 한다.
3. 생성한 Animator Controller와 합성 VFX를 전용 편집기에서 연다. 셰이더 그래프는 머티리얼에 연결하고, 후처리 프리셋은 Post FX 패널에서 열어 설정을 확인한다. 스프라이트 애니메이션은 컴포넌트에 연결해 첫 프레임이 표시되는지 확인한다.

다중 드래그 페이로드를 받는 코드가 Content Browser에 있으나 모든 드롭 대상과 컨텍스트 메뉴의 다중 작업 지원을 보장하지 않는다. 여러 파일 작업은 복사본에서 먼저 검증한다.

## 프리팹

**문서 확인, Hierarchy의 프리팹 저장 파일 필터와 배치 알림 경로 코드 확인.**

1. 플레이어 또는 아이템 등의 엔티티 계층과 컴포넌트를 구성한다.
2. Hierarchy에서 루트 선택 → Save As Prefab → `.bamprefab.json`으로 저장.
3. Content Browser의 프리팹을 씬에 배치한다.
4. 프리팹 원본을 열어 전용 편집 화면에서 수정하거나 씬 인스턴스를 개별 수정한다.
5. Apply All / Revert All / Unpack을 사용하기 전 원본과 씬을 저장한다.

현재 프리팹 워크플로 문서는 원본 경로를 가진 복제 스냅샷 방식을 설명한다. 기존 인스턴스 모두가 원본 저장 즉시 자동 갱신되는 Unity식 동작을 전제로 하지 않는다. 외부 엔티티 참조가 있는 Revert 작업은 안전 검사가 필요하며, 원본 및 인스턴스 동기화는 복사본 씬에서 검증한다. 최근 프리팹 열기 문제 및 드롭다운 겹침 문제가 최신 커밋에서 완전히 해소되었는지는 이번 검토에서 실행 확인하지 못했다.

## 2026-12-23 최신 구현 대조 (b75a19b5)

에셋 경로/ID와 실제 파일 위치는 분리해 확인한다. 프로젝트·Plugin·Mount URI를 사용하며 이동 후 Asset Reference Checker, 저장·재열기, 참조 기반 Client 패키징을 각각 확인한다. 원본 파일을 직접 지우기 전에 참조를 점검한다. [Asset Identity 설계](../Plans/Resource/AssetIdentityAndDeferredReferencesPlan.md) · [패키징](BuildAndPackaging.md).

## 관련 문서 및 소스

- [PrefabSceneWorkflowPlan.md](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Docs/PrefabSceneWorkflowPlan.md)
- [`ToolBar.cpp`](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Editor/Source/ImGui/ToolBar/Private/ToolBar.cpp) — `Editor/Source/ImGui/ToolBar/Private/ToolBar.cpp`
- [`HierarchyPanel.cpp`](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Editor/Source/ImGui/HierarchyPanel/Private/HierarchyPanel.cpp) — `Editor/Source/ImGui/HierarchyPanel/Private/HierarchyPanel.cpp`
- [`ContentBrowserPanel.cpp`](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Editor/Source/ImGui/ContentBrowserPanel/Private/ContentBrowserPanel.cpp) — `Editor/Source/ImGui/ContentBrowserPanel/Private/ContentBrowserPanel.cpp`
- [전체 근거 및 검토 범위](Sources.md)

