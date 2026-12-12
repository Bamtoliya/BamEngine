# 씬 저장·복원 구조

이 문서는 Engine의 씬 Archive와 Editor의 씬 문서 저장 경계를 설명합니다. 실행 중 씬과 엔티티의 수명은 [Scene·Entity·System 코드 지도](SceneEntityCodeMap.md)를, 사용 절차는 [에디터 기본 작업](../../UserGuide/EditorWorkflow.md)을, 범용 계약은 [Reflection·Archive 지침](../../Guidelines/ReflectionArchiveGuidelines.md)을 참고하세요. 호출 경로는 구조 개편 워크트리 기준 커밋 `72e67f12`에서 정적으로 확인했습니다.

## 책임 경계

- `Scene::WriteArchive`와 `Scene::CreateFromArchive`는 씬 데이터를 `archive::IArchive`에 기록하고 복원합니다. Engine 계층은 Archive 구현 형식에 직접 결합하지 않습니다.
- Editor의 `SceneDocument`는 씬 문서의 파일 경로, 저장 가능 여부와 편집 이력 기준점을 관리합니다. 현재 Editor 저장 경로는 `archive::JsonArchive`를 사용합니다.
- `SceneManager`는 파일에서 Archive를 읽거나 쓰고, 로드가 성공한 후보 씬을 현재 씬으로 엽니다.
- 씬 데이터 직렬화와 Editor의 Undo/Redo 이력은 별개입니다. 편집 이력은 저장 파일에 포함되지 않습니다.

## 저장 데이터 모양

현재 씬 Archive의 버전은 `1`입니다. 아래는 필드 관계를 보여주는 축약 예시이며, 실제 컴포넌트의 `Data` 내용은 Reflection 등록과 직렬화 정책에 따라 달라집니다.

```json
{
  "Scene": {
    "Version": 1,
    "Name": "Scene",
    "Active": true,
    "Entities": [
      {
        "Id": 1,
        "Hierarchy": {
          "Parent": 0,
          "Children": []
        },
        "Components": [
          {
            "Type": "Engine::TransformComponent",
            "Data": {}
          }
        ]
      }
    ],
    "ResourceReferences": []
  }
}
```

- `Id`는 저장용 엔티티 식별자입니다. 실행 중 사용하는 EnTT 핸들을 영속 ID로 취급하지 않습니다.
- `Hierarchy`가 있는 엔티티는 `Parent`와 순서가 보존되는 `Children` 목록을 별도 저장합니다. `IDComponent`와 `HierarchyComponent`는 일반 `Components` 배열에 중복 저장하지 않습니다.
- `Components`에는 Reflection에 등록되고 직렬화가 허용된 컴포넌트 타입이 `Type` 이름과 `Data` 값으로 들어갑니다. 엔티티는 ID 오름차순, 컴포넌트는 Reflection의 정규 타입 이름 순으로 기록됩니다.
- 비활성화한 컴포넌트도 `Data`를 저장합니다. 공통 활성 상태를 사용하는 컴포넌트가 꺼져 있으면 `Type`과 같은 위치에 선택 필드 `Enabled: false`를 기록합니다. 필드가 없는 파일은 기본값인 활성으로 읽습니다. 기존 활성 속성을 사용하는 컴포넌트는 해당 값을 `Data`에 저장합니다. 프리팹도 같은 형식을 사용합니다.
- 리소스 핸들에서 발견한 참조는 씬 객체의 `ResourceReferences`에 별도로 수집됩니다. 키·경로 형식과 URI 해석은 리소스 Archive 어댑터의 계약을 따릅니다.
- 직접 경로를 쓰는 지원 필드에는 선택 배열 `AssetPathReferences`가 있습니다. 항목은 `EntityId`, `Component`, `Property`, `AssetPath`, `AssetId`를 기록합니다. 파일에 배열이 없으면 기존 방식으로 읽습니다.
- 메시 핸들과 그래프 경로가 실제 로더에 도달하는 흐름은 [씬 리소스 참조 코드 지도](SceneResourceReferenceCodeMap.md)에서 이어서 확인할 수 있습니다.

## Scene과 Prefab이 공유하는 코드

[SceneArchive.cpp](../../../Engine/Source/World/Scene/Private/SceneArchive.cpp)에서 다음 순서로 확인합니다.

- 저장할 때 `WriteArchive`는 씬의 영속 ID 순서로, `WritePrefabArchive`는 선택한 하위 트리의 로컬 ID 순서로 레코드를 준비합니다. `PrepareEntityRecordsForWrite`가 부모·자식 ID 연결, 컴포넌트 수집, 계층 검증을 수행합니다. 프리팹 루트의 외부 부모는 기록하지 않습니다.
- 읽을 때 `ReadDocumentHeader`가 버전과 리소스 참조를 읽습니다. 씬은 이름·활성 상태·내비게이션 경로를, 프리팹은 루트 ID를 확인한 뒤 리소스를 미리 불러옵니다.
- `ReadEntityRecords`는 ID 중복 검사와 컴포넌트 참조 복원에 같은 핸들 표를 사용합니다. 씬에서는 `RestoreSceneHierarchy`가 이 표로 부모와 자식을 연결합니다. `RestoreSceneNavigation`은 변환 갱신이 성공한 뒤에만 호출합니다. 프리팹의 표는 임시 씬에만 유효하므로 대상 씬에 새로 만든 엔티티에는 별도의 매핑을 적용합니다.

## Editor 저장 흐름

`ToolBar::SaveScene` → `EditorDocumentController::RequestSave` → `ProcessPendingSave` → `SceneDocument::SaveTo` 순으로 진입합니다. 필요하면 파일 대화상자에서 경로를 받습니다. `SaveTo`는 현재 씬과 문서 연결, 쓰기 권한, 편집 이력을 확인하고 절대 경로를 정규화합니다. [EditorDocumentFileDialogs.cpp](../../../Editor/Source/Document/Private/EditorDocumentFileDialogs.cpp) · [SceneDocument.cpp](../../../Editor/Source/Document/Private/SceneDocument.cpp)

저장 단계는 다음과 같습니다.

1. `SceneEditHistory::Flush`로 편집을 반영하고 `CanMarkSaved`로 저장 기준점을 만들 수 있는지 확인합니다.
2. `SaveSceneSidecars`가 `TerrainDataFile::SaveSceneTerrains`를 호출한 뒤 NavGrid·NavMesh가 있으면 순서대로 파일에 쓰고 성공한 URI를 씬에 기록합니다. 그 다음에 `Scene::WriteArchive`가 엔티티 핸들→영속 ID 표를 만들고, 계층 관계를 ID로 바꿔 검증한 뒤 Reflection 컴포넌트와 리소스 참조를 기록합니다.
3. `JsonArchive`가 데이터를 인코딩합니다. 상속된 `IArchive::SaveToFile`은 대상의 부모 디렉터리 아래에 임시 디렉터리와 파일을 만들고, 쓰기와 닫기를 확인한 뒤 `std::filesystem::rename`으로 씬 JSON을 게시합니다. [ArchiveInterface.cpp](../../../Projects/Archive/src/ArchiveInterface.cpp)
4. JSON 쓰기가 성공하면 `MarkSaved`를 호출하고 문서 경로를 갱신합니다. `MarkSaved`가 실패하면 함수는 실패를 반환하고 문서 경로 갱신에는 도달하지 않습니다.

씬 JSON을 게시하기 전에 쓰인 지형·내비게이션 파일이나 씬의 경로 필드는 이후 단계 실패 시 이 함수에서 롤백하지 않습니다. JSON 게시가 끝난 뒤에도 편집 이력 확정 단계에서 실패할 수 있으므로 반환 결과 하나로 전체 파일 변경 여부를 판단할 수 없습니다.

Engine의 `SceneManager::SaveScene`은 `archive::IArchive`를 받아 `Scene::WriteArchive`와 `SaveToFile`을 호출하는 별도 경로입니다. 상대 경로는 `PlatformPath::ResolveProjectRelative`로 해석됩니다. 따라서 Editor 문서 저장 경로와 Engine의 일반 파일 저장 경로를 같은 계층으로 혼동하지 마세요.

## 로드와 검증 흐름

Editor의 일반 열기는 [ImGuiManager.cpp](../../../Editor/Source/ImGui/Private/ImGuiManager.cpp)의 `RequestOpenScene` → 문서 컨트롤러의 `RequestAction` → [EditorSceneLoader.cpp](../../../Editor/Source/ImGui/Private/EditorSceneLoader.cpp)의 `Begin` → `UpdateSceneLoad` → `FinalizeScene`로 진행합니다. 마무리 단계에서 누락 리소스 수집 범위 안에서 `CreateFromArchive`를 호출합니다. 후보 생성이 성공하면 레거시 지형 변환을 수행하고 `OpenScene`을 호출합니다. 씬 교체가 성공하면 선택을 비우고 `Application::AdoptSceneDocument`로 새 문서와 편집 이력 기준점을 설정합니다. 지형 변환이나 누락 리소스 복구 항목이 있으면 수정 상태로 표시합니다. [Application.cpp](../../../Editor/Source/Application/Private/Application.cpp)

Engine의 동기 경로인 `SceneManager::LoadScene`은 Archive 파일을 읽고 `CreateFromArchive`가 성공한 후보를 `OpenScene`에 넘깁니다. 두 경로는 같은 씬 복원 함수를 사용합니다.

`CreateFromArchive`는 기존 씬에 데이터를 부분 적용하지 않고 임시 후보를 구성합니다.

1. ReflectionRegistry와 Archive의 최상위 객체 상태를 확인하고 버전 `1`인지 검사합니다.
2. `ResourceReferences`를 읽고 가능한 리소스를 미리 불러옵니다. 해결되지 않은 참조는 경고를 남기고 지연 처리합니다.
3. `ReadEntityRecords`의 첫 순회에서 0·중복 ID를 걸러내고, 모든 엔티티의 새 핸들을 만들어 저장 ID→실행 핸들 표를 완성합니다. 두 번째 순회에서 그 표를 참조용 컨텍스트에 연결하고 계층 레코드와 Reflection 컴포넌트를 읽습니다. 앞에 놓인 엔티티가 뒤에 놓인 엔티티를 참조하는 경우에도 대상 핸들이 준비되어 있습니다.
4. 컴포넌트를 복원한 뒤 `ResolveDirectAssetPathReferences`가 지원하는 경로 필드를 확인합니다. 계층 검증은 잘못된 부모·자식, 순환 및 깊이 제한(256)을 검사합니다.
5. 검증을 통과하면 ID로 저장된 부모와 순서가 있는 자식 목록을 새 EnTT 핸들로 연결한 뒤 Transform 계층을 갱신합니다. NavGrid·NavMesh URI가 있으면 외부 파일 읽기도 시도하며, 해당 파일을 읽지 못한 경우에도 후보 반환을 계속합니다.
6. 후보 생성과 검증이 성공한 경우에만 소유권을 호출자에게 넘깁니다. 그 이전 실패 시 후보가 해제되고 기존 현재 씬은 교체되지 않습니다. 리소스 사전 로드는 그보다 앞서 실행됩니다. 이후 `OpenScene`은 영속 엔티티 이관을 호출하고 기존 씬을 닫으므로, 후보 생성과 씬 전환의 실패를 구분해서 확인합니다.

[SceneManagerPersistence.cpp](../../../Engine/Source/World/Scene/Private/SceneManagerPersistence.cpp)의 `ResolveSceneFilePath`는 동기·비동기·추가 씬 로드가 공유합니다. 팩과 디스크에 요청한 `World.json`이 없을 때만 `World.bamscene.json`을 확인합니다. 원래 파일의 파싱이 실패해도 다른 파일로 바꾸지 않습니다. 추가 씬은 `RegisterAdditiveScene`으로 등록하며 현재 씬을 교체하지 않습니다.

- **비동기 씬 로드**: `SceneManager::BeginAsyncLoadScene` / `StepAsyncLoadScene` / `CancelAsyncLoadScene` / `GetAsyncLoadState` / `GetAsyncLoadProgress`로 파일 읽기·파싱을 백그라운드 스레드에서 수행하고, 씬 생성·열기는 `StepAsyncLoadScene` 호출 시 메인 스레드에서 완료합니다.
- **에디터 누락 리소스 관대 로드·복구**: 에디터에서는 `MissingResourceRecoveryContext`([ResourceReference.h](../../../Engine/Source/Resource/Public/ResourceReference.h))를 통해 복구가 지원되는 누락 참조를 수집하고 복구 모달에서 대체 에셋 지정 또는 초기화를 허용합니다. Client 패키징과 `SceneArchiveCheck` 엄격 모드는 누락 참조 오류 정책을 유지합니다.
- **프리팹·복사 내부 참조 재매핑**: 계층 외에 `SceneEntityReference`(`EventBindingComponent::targetEntity` 등)처럼 명시적으로 리플렉션·재매핑을 지원하는 필드는 프리팹 저장/인스턴스화 및 엔티티 복사 시 새 엔티티 ID로 재매핑됩니다(`SceneArchiveCheck` 검증 경로 존재). 단, 임의 컴포넌트의 미등록 `entt::entity`·포인터·임의 컨테이너 참조까지 자동 재매핑되지는 않습니다.

## 현재 제약과 주의점

- 씬과 Prefab의 Archive 버전은 현재 `1`이며 다른 씬 버전은 거부됩니다. 자동 마이그레이션 경로가 있다고 가정하지 마세요.
- 등록되지 않았거나 실제 저장소 타입과 Reflection 등록이 맞지 않는 컴포넌트는 저장에 실패할 수 있습니다. 로드 시 알 수 없는 컴포넌트 타입도 지원되지 않는 타입 오류입니다.
- 계층의 부모·자식 관계는 영속 ID를 통해 다시 연결합니다. 다른 컴포넌트 필드의 `entt::entity`, 포인터, 중첩 참조가 복원되는지는 각 타입의 코덱과 참조 정책을 확인하세요. [Prefab 씬 워크플로 계획](../../Plans/Editor/PrefabSceneWorkflowPlan.md)
- Reflection 멤버의 누락 필드·기본값 정책은 [Reflection·Archive 지침](../../Guidelines/ReflectionArchiveGuidelines.md)의 계약을 따릅니다. 씬 최상위 버전 검사는 별도로 적용합니다.
- `SceneDocument::DiscardChanges`는 저장된 JSON을 다시 읽거나, 저장 경로가 없으면 빈 후보 씬을 만듭니다. `OpenScene`이 성공하면 같은 문서를 새 씬에 다시 연결하고 편집 이력 기준점을 초기화합니다. [편집 이력 문서](../Editor/EditorUndoRedo.md)

## 확인 위치

- 씬 직렬화 구현 ([SceneArchive.cpp](../../../Engine/Source/World/Scene/Private/SceneArchive.cpp))
- 파일 저장·로드는 [SceneManagerPersistence.cpp](../../../Engine/Source/World/Scene/Private/SceneManagerPersistence.cpp), 현재 씬 교체·등록·영속 엔티티 이관은 [SceneManager.cpp](../../../Engine/Source/World/Scene/Private/SceneManager.cpp)
- Editor 문서 어댑터 ([SceneDocument.cpp](../../../Editor/Source/Document/Private/SceneDocument.cpp))
- 씬 Archive 회귀 검사 ([SceneArchiveCheck.cpp](../../../Engine/examples/SceneArchiveCheck.cpp))

`CheckSceneFileLookup`은 세 로드 경로에서 같은 대체 파일을 사용하고 비동기 읽기가 Ready인 동안 현재 씬이 유지되는지 확인합니다. [SceneStreamingCheck](../../../Engine/examples/SceneStreamingCheck.cpp)는 이관된 엔티티의 위치·태그·영속 그룹을 검사합니다. [EditorHistoryCheck](../../../Editor/examples/EditorHistoryCheck.cpp)는 외부 씬 교체 후 이전 문서의 저장과 변경 취소가 거부되고 문서 경로·수정 상태·이력과 현재 씬이 유지되는지 확인합니다.

`SceneArchiveCheck`에는 JSON 및 BEVE 왕복, 잘못된 계층·ID, 리소스 참조 검사가 있습니다. Editor 검증에서 추가로 확인할 경우는 잘못된 씬을 열고 기존 문서·선택 유지 확인, 정상 씬의 부모·자식 순서와 참조 왕복, JSON 게시 직전 실패 시 보조 파일과 문서 상태 확인입니다. 이번 문서 변경은 정적 확인까지 수행했습니다.

잘못된 계층은 `CheckRejectedDocuments`에서 존재하지 않는 자식, 부모의 자식 목록 누락, 자식의 부모 ID 불일치를 각각 검사합니다. 지원하지 않는 프리팹 버전은 `Version` 오류와 함께 거부하고 대상 씬의 엔티티 수를 유지해야 합니다.

## English

[Scene Persistence Architecture](ScenePersistence.en.md)
