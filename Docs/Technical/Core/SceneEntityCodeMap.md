# Scene·Entity·System 코드 지도

기준 커밋은 `72e67f12`다. [Runtime 코드 지도](RuntimeCodeMap.md)에서 이어서, 한 엔티티가 씬에 생성되고 시스템의 처리 대상이 되며 삭제되는 경로를 따라간다.

## 상태와 수명은 어디에 있는가

| 상태 | 소유자 및 진입점 |
| --- | --- |
| 등록된 씬, 현재 씬, 활성 씬 목록 | [SceneManager.cpp](../../../Engine/Source/World/Scene/Private/SceneManager.cpp)의 `AddScene`, `OpenScene`, `RemoveScene`, `GetActiveScenes` |
| 저장 파일 탐색, 동기·비동기·추가 로드 | [SceneManagerPersistence.cpp](../../../Engine/Source/World/Scene/Private/SceneManagerPersistence.cpp)의 `SaveScene`, `ResolveSceneFilePath`, `LoadScene`, `StepAsyncLoadScene`, `LoadSceneAdditive` |
| 씬 로컬 컴포넌트, 엔티티 핸들과 래퍼의 연결 | [Scene.h](../../../Engine/Source/World/Scene/Public/Scene.h)와 [Scene.cpp](../../../Engine/Source/World/Scene/Private/Scene.cpp)의 `m_LocalRegistry`, `m_EntityMap` |
| 엔티티 접근과 생존 확인 | [Entity.h](../../../Engine/Source/World/Entity/Public/Entity.h)의 `GetEntityHandle`, `GetScene`, `GetWeakRef`, `Resolve` |
| 전체 시스템 등록과 호출 | [SystemManager.cpp](../../../Engine/Source/World/System/Private/SystemManager.cpp)의 고정 갱신·갱신·후처리·제출 단계 |

`SceneManager::AddScene`은 등록한 씬에 참조를 추가한다. `RemoveScene`은 등록을 해제하고 스크립트를 정지한 뒤 자신의 참조를 놓는다. Editor 문서나 Undo 스냅샷이 참조를 유지하면 실행 목록에서 빠진 씬도 살아 있을 수 있다. `GetActiveScenes`는 등록된 씬 중 `IsActive()`를 만족하는 포인터를 반환한다. 일시정지 여부는 여기서 필터링하지 않는다.

## 엔티티 하나를 따라가기

1. **Editor에서 만들기.** [HierarchyPanel.cpp](../../../Editor/Source/ImGui/HierarchyPanel/Private/HierarchyPanel.cpp)의 빈 엔티티 메뉴는 [EntityFactory.cpp](../../../Editor/Source/Application/Private/EntityFactory.cpp)의 `CreateEmptyEntity`를 호출한다. 팩토리가 `Scene::CreateEntity()`로 생성하고 편집용 기본 구성을 추가한다.
2. **씬에 등록하기.** `Scene::CreateEntity`는 사용할 ID를 정해 `CreateEntityWithId`에 전달한다. 이 함수가 씬 레지스트리에 EnTT 핸들과 `IDComponent`를 만들고 `Entity` 래퍼를 `m_EntityMap`에 등록한다. 실행 중 EnTT 핸들은 해당 레지스트리에서 조회한다. 씬을 저장·복원할 때 유지하는 식별자는 `IDComponent::id`다. `FindEntity`는 레지스트리 유효성과 맵 등록을 확인하고, `FindEntityById`는 ID 컴포넌트와 맵을 대조한다.
3. **시스템에서 처리하기.** Runtime은 공용 레지스트리와 활성 씬 목록을 `SystemManager`에 넘긴다. `SystemManager::Update`는 활성 시스템과 실행 단계 마스크를 검사한다. 예를 들어 [AnimationSystem.cpp](../../../Engine/Source/Animation/Private/AnimationSystem.cpp)의 `AnimationSystem::OnUpdate`는 활성·일시정지 씬 상태를 검사하고 씬 레지스트리에서 `AnimatorComponent` 처리 여부를 [ComponentEnable.h](../../../Engine/Source/World/Entity/Public/ComponentEnable.h)의 `IsComponentEnabled`로 확인한다. 새 컴포넌트 실행 조건은 [엔진·에디터·클라이언트 지침 5.1절](../../Guidelines/EngineEditorClientGuidelines.md#51-컴포넌트-활성화와-시스템-실행-조건)을 따른다.
4. **계층 상태 갱신하기.** `Runtime::LateUpdate`가 먼저 `Scene::UpdateHierarchyFlags`로 부모의 `Active`·`Visible`·`Dead` 영향을 자식 `effectiveFlags`에 반영한다. 이어서 `SystemManager::LateUpdate`가 활성 시스템을 호출한다. 예를 들어 [TransformSystem.cpp](../../../Engine/Source/World/Transform/Private/TransformSystem.cpp)의 `TransformSystem::OnLateUpdate`는 일시정지하지 않은 씬의 변환 계층을 갱신한다.
5. **삭제하기.** `HierarchyPanel::DeleteSelectedEntities`는 선택 중 상위가 같이 삭제되는 항목을 거르고 스냅샷을 캡처한 뒤 `Scene::DestroyEntity`를 호출한다. 하나 이상 삭제되면 전후 스냅샷을 편집 이력에 기록한다. `Scene::DestroyEntity`는 소속과 하위 트리 관계를 검증하고 삭제 범위 밖의 읽기 전용 참조가 있으면 실패한다. 검증을 통과하면 외부의 수정 가능한 참조와 계층 링크를 정리하고, 스크립트 제거 처리를 거쳐 레지스트리 항목과 래퍼를 제거한다. 래퍼 소멸 이후 `Entity::Resolve`는 기존 `WeakRef`에서 `nullptr`을 반환한다.

## 변경 전에 대조할 경계

- 씬 교체는 `SceneManager::OpenScene`에서 후보 등록 → 기존 씬의 영속 엔티티 이관 호출 → 기존 씬 닫기 → 현재 씬 지정과 리소스 준비 순서로 진행한다. 기존 씬 닫기에 실패하면 이번 호출에서 새로 등록한 후보를 제거한다. 영속 엔티티 이관 결과를 별도로 검사하는 분기는 `OpenScene`에 없다.
- `TransferPersistentEntities`는 영속 조상이 없는 루트만 골라 `TryTransferPersistentPrefab`으로 복제한다. 실패 시 `CopyPersistentSubtreeFallback`이 이름·태그·로컬 및 월드 변환·플래그·영속 표시와 자식 구조만 복사한다. 다른 컴포넌트가 사라지면 먼저 프리팹 복제 실패 여부를 확인한다.
- 씬 비활성, 씬 일시정지, 시스템 비활성, 컴포넌트 비활성은 적용 위치가 다르다. 호출 경로에서 실제 검사 위치를 확인하고 의미를 유지한다.
- 엔티티 삭제는 엔진의 데이터·참조 정리와 Editor의 Undo·선택 처리를 함께 거친다. 저장·재열기 또는 ID 복원까지 바꿀 때는 [씬 저장·복원 구조](ScenePersistence.md)의 Archive 경계와 호출부를 대조한다.

## 검증과 다음 조사

이 지도는 소스를 정적으로 대조했다. 엔티티 수명이나 계층을 변경할 때는 [엔진 검사](../../../Engine/CMake/Checks.cmake)의 `SceneArchiveCheck`, `SceneReflectionCheck`와 [Editor 검사](../../../Editor/CMake/Checks.cmake)의 `HierarchyEditorCheck`를 대상 변경에 맞게 실행한다. 실환경에서는 부모·자식 삭제와 Undo/Redo, 저장 후 재열기, 씬 전환 중 참조 유지를 확인한다.

영속 ID·계층·리소스 참조가 디스크에 기록되고 복원되는 경로는 [씬 저장·복원 구조](ScenePersistence.md)에서 이어서 확인한다.
