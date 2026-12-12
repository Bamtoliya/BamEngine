# 씬 리소스 참조 코드 지도

기준 커밋은 `72e67f12`다. [씬 저장·복원 구조](ScenePersistence.md)에서 이어서, 메시 핸들 하나와 그래프 경로 하나가 디스크를 거쳐 어느 로더에 도달하는지 정적으로 확인했다. 장기 이관 범위와 진행 기록은 [에셋 고유 ID 계획](../../Plans/Resource/AssetIdentityAndDeferredReferencesPlan.md)을 참고한다.

| 값 | 역할 |
| --- | --- |
| 엔티티 영속 ID | 씬 안에서 어떤 엔티티의 필드인지 찾는다. `AssetPathReferences.EntityId`에 쓰인다. |
| `AssetId` | 이동 후에도 에셋의 현재 URI를 검색하는 값이다. 호스트가 등록한 `IAssetIdResolver`가 해석한다. |
| `AssetKey`·`AssetPath` | 이미 등록된 리소스 조회와 파일 로드에 쓰인다. 참조 형식과 리졸버 상태에 따라 기존 경로 해석 또는 ID의 힌트로 사용한다. |
| `Handle`·`ResourceHandle<T>` | 현재 프로세스의 리소스 슬롯을 가리킨다. 타입이 맞는 핸들을 획득하면 참조 수를 유지하고 해제 시 반환한다. [ResourceHandle.inl](../../../Engine/Source/Resource/Public/ResourceHandle.inl) |

## 예시 1 · StaticMeshRenderer의 메시 핸들

1. **저장.** [StaticMeshRendererComponent.h](../../../Engine/Source/Render/Mesh/Public/StaticMeshRendererComponent.h)의 `meshHandle`은 Reflection에 노출된 `ResourceHandle<Mesh>`다. [ReflectionRegistry.cpp](../../../Engine/Source/Core/Reflection/Private/ReflectionRegistry.cpp)는 발견한 프로퍼티 타입에서 핸들 코덱을 등록한다. [ResourceHandleArchiveAdapter.h](../../../Engine/Source/Resource/Public/ResourceHandleArchiveAdapter.h)의 `WriteHandle<Mesh>`는 리소스의 키·경로를 기록하고 조회된 `AssetId`를 선택적으로 추가한다. 같은 참조를 씬 쓰기 컨텍스트에 넣어 문서의 `ResourceReferences` 목록으로도 기록한다. 이 예시는 일반 참조 형식의 경로다.
2. **사전 로드.** [SceneArchive.cpp](../../../Engine/Source/World/Scene/Private/SceneArchive.cpp)의 `PreloadDocumentResources`에서 `ResourceReferences`를 소비한다. [ResourcePreloader.cpp](../../../Engine/Source/Resource/Private/ResourcePreloader.cpp)의 `LoadBlocking`은 일정 개수 이상이면 작업 스레드에서 지원 파일을 준비하고 소유 스레드에서 리소스를 등록한다. 파일을 고르는 `ResolvePreloadFile`은 `AssetKey` 다음 `AssetPath`를 검사한다. 이어 `PreloadResourceReferences`가 `ResolveResourceReference`를 호출한다. 이 단계에서 해결되지 않은 목록은 경고로 기록한다.
3. **컴포넌트 바인딩.** 두 번째 엔티티 순회의 Reflection 읽기에서 `ReadHandle<Mesh>`가 필드 자체의 참조를 다시 읽고 `ResolveResourceReference`로 확인한다. 리소스가 로드되어 있지 않으면 `ResolveResourceHandle`을 거쳐 [ResourceManager.cpp](../../../Engine/Source/Resource/Private/ResourceManager.cpp)의 `LoadFile`에 도달할 수 있다. `LoadFile`은 소유 스레드에서 키·경로 캐시를 확인하고 `PlatformPath::ResolveUri`와 팩·디스크 조회를 거쳐 등록된 `.bammesh` 로더를 호출한다. `.bammesh.json` 또는 `.bammesh.beve`는 논리 확장자 `.bammesh`로 라우팅한다.
4. **사용과 실패.** `ReadHandle`은 유효한 슬롯과 `Mesh` 타입을 확인한 뒤 `ResourceHandle<Mesh>`를 만들어 필드에 넣는다. [MeshRenderSystem.cpp](../../../Engine/Source/Render/Mesh/Private/MeshRenderSystem.cpp)는 활성 컴포넌트의 `meshHandle.Get()`으로 메시에 접근한다. 바인딩 실패 또는 타입 불일치 때 Editor의 `MissingResourceRecoveryScope` 안에서는 복구 항목을 기록하고 빈 핸들을 사용한다. 복구 범위가 없으면 `InvalidValue`를 반환한다.

## 예시 2 · GraphBinding의 그래프 파일 경로

1. **저장.** [GraphBindingComponent.h](../../../Engine/Source/Graph/Public/GraphBindingComponent.h)의 `graphFile`은 문자열이다. 컴포넌트 데이터에 경로가 기록되며, `CollectDirectAssetPathReferences`는 리졸버로 ID를 확인한 경로를 `AssetPathReferences`에 별도로 기록한다. 이 항목에는 엔티티 영속 ID와 컴포넌트·프로퍼티 식별자도 들어간다.
2. **경로 바인딩.** `CreateFromArchive`는 먼저 컴포넌트를 복원하고 `ResolveDirectAssetPathReferences`를 호출한다. 해당 엔티티·지원 필드를 찾고 컴포넌트에 복원된 경로가 매핑의 `AssetPath`와 같은지 확인한다. 현재 경로가 같은 에셋 ID를 가리키면 유지하고, ID가 다른 URI로 해석되면 `graphFile`을 그 URI로 바꾼다. 리졸버가 없거나 `NotReady`면 기존 필드가 유지된다. `NotFound`·`Ambiguous` 또는 잘못된 바인딩은 후보 씬 오류로 이어진다.
3. **실제 파일 로드.** [GraphSystem.cpp](../../../Engine/Source/Graph/Private/GraphSystem.cpp)의 `PrepareSceneGraphs` 또는 `OnUpdate`가 `GetOrLoadGraph`를 호출한다. 이 함수는 경로를 해석하고 그래프 캐시를 확인한 뒤 `LoadGraphJson`으로 읽는다. Editor 빌드의 `SceneManager::OpenScene`은 씬 교체 후 준비를 호출한다. `OnUpdate`는 그래프 실행 상태를 처음 만들 때나 경로가 변경됐을 때 이 로더에 들어간다. 이 경로의 캐시는 `GraphSystem`이 관리한다.

## ID 해석과 호스트 경계

- [Editor AssetManager](../../../Editor/Source/AssetManager/Private/AssetManager.cpp)가 [EditorAssetIdResolver](../../../Editor/Source/AssetManager/Private/EditorAssetIdResolver.cpp)를 등록한다. Editor 리졸버는 프로젝트 에셋 색인을 사용하며, 미준비 또는 오래된 결과가 나타나는 경로에서 색인 재구축을 시도한다.
- [ClientGameRuntime](../../../Client/Source/Execution/Private/ClientGameRuntime.cpp)은 팩을 마운트한 뒤 `Config/AssetIdManifest.json`을 읽어 [ManifestAssetIdResolver](../../../Engine/Source/Resource/Private/AssetIdResolver.cpp)를 등록한다. 초기 씬 로드는 그 이후에 실행된다.
- 일반 핸들의 `ResolveResourceReference`는 ID가 유효하고 리졸버가 있으면 저장된 힌트의 ID를 먼저 확인한다. 일치하면 ID가 확인된 문자열 하나를 조회용 키와 경로에 사용한다. 일치하지 않으면 `FindPath`로 현재 URI를 조회한다. `Found`는 그 URI로, 리졸버 부재·`NotReady`는 기존 키·경로로 진행한다. 유효한 ID에 대해 `NotFound`나 `Ambiguous`가 반환되면 해석 실패로 처리한다. ID 없는 구형 참조는 키·경로 해석을 사용한다.

## 검증과 다음 조사

[SceneArchiveCheck](../../../Engine/examples/SceneArchiveCheck.cpp)의 `CheckResourceReferenceIds`, `CheckDirectGraphPathIdRemap`, `CheckResourcesAndHandlesRoundTrip`, `CheckManifestAssetIdResolver`가 ID·경로 이동·왕복·Client 매니페스트 검사 진입점이다. [Checks.cmake](../../../Engine/CMake/Checks.cmake)의 `ResourcePreloaderCheck`와 `ResourceHandleCheck`는 사전 로드와 핸들 수명 변경을 확인할 때 대조한다. 이번에는 테스트 본문과 소스를 정적으로 확인했다.

## 이동된 메시와 재사용된 경로

조건을 두 가지로 나누면 관찰할 문제가 분명해진다. 메시 A의 ID는 `mesh-a`로 표기하고, A의 현재 URI는 `Project://Mesh/New.bammesh.json`, 옛 URI는 `Project://Mesh/Old.bammesh.json`으로 둔다. B는 다른 ID를 가진 정상 메시이며 옛 URI를 사용한다. `mesh-a`는 설명용 표기이므로 테스트 문서에는 파싱 가능한 실제 ID를 사용한다.

| 저장된 참조와 캐시 조건 | 수정 전 코드에서 확인한 분기 |
| --- | --- |
| `AssetKey`와 `AssetPath`가 모두 옛 URI이고, 리졸버는 `mesh-a`의 새 URI를 반환 | `ResolvePreloadFile`은 옛 URI의 B를 사전 로드할 수 있다. 최종 `ResolveResourceReference`는 힌트 불일치 후 `FindPath`의 새 URI를 키와 경로 양쪽에 전달한다. 이 분기에서 B를 먼저 읽었다는 사실만으로 최종 오바인딩을 의미하지 않는다. |
| `AssetPath`는 A의 새 URI, `AssetKey`는 B의 옛 URI이고 B가 그 키로 등록됨 | `FindId(AssetPath)`가 A의 ID와 일치하면 `ResolveResourceReference`는 저장된 두 문자열을 그대로 전달한다. `ResolveResourceHandle`은 `AssetKey` 캐시 적중 시 즉시 B의 핸들을 반환한다. `ReadHandle<Mesh>`는 타입만 확인하므로 A와 B가 모두 `Mesh`일 때 이 분기를 걸러내지 못한다. |
| 위와 같은 키·경로이고 캐시는 비어 있으나 옛 URI의 B가 디스크에 존재 | `ResolveResourceHandle`의 정확한 가상 URI 키 로드가 `AssetPath` 파일 탐색보다 앞선다. `.bammesh` 로더가 B를 성공적으로 읽으면 빈 캐시에서도 같은 선택이 가능하다. |
| 유효한 ID에서 힌트 불일치 후 `FindPath`가 `NotFound` 또는 `Ambiguous` 반환 | 기존 키·경로 탐색으로 넘어가지 않는다. 핸들 읽기는 엄격 로드에서 실패하고, Editor 복구 범위에서는 빈 핸들과 복구 항목으로 이어진다. |

두 번째 행은 분기 조건과 반환값을 소스에서 확인했다. 해당 필드 조합이 일반 이동 작업에서 실제로 생성되는 빈도와 완전한 씬 재현은 확인하지 않았다.

### 재현 및 첫 회귀 검사 범위

1. [SceneArchiveCheck](../../../Engine/examples/SceneArchiveCheck.cpp)의 `CheckResourcesAndHandlesRoundTrip`에 있는 메시 생성과 정리 경로, 기존 테스트 리졸버를 재사용할 수 있다. A와 B의 정점 수를 다르게 만들고, 저장된 `AssetId`와 리졸버의 신규 URI가 A를 가리키게 구성한다. 판정은 `IsValid()` 단독으로 하지 않고 최종 핸들의 실제 경로 또는 정점 수가 A와 일치하는지 확인한다.
2. **최소 검사**는 `ReadHandle<Mesh>`에 두 번째 행의 참조를 전달한다. B를 옛 URI 키로 미리 등록한 경우와 빈 캐시에서 옛 URI에 B 파일이 있는 경우를 각각 둔다. 첫 번째 행을 대조 사례로 둬서 두 힌트가 모두 낡았을 때 ID를 통해 A로 갈 수 있는지도 확인한다.
3. **사전 로드 통합 검사**는 `ResourcePreloader::Start`와 `Update`를 명시적으로 호출한 뒤 `ReadHandle`을 호출하면 단일 참조로 구성할 수 있다. `CreateFromArchive`만 호출해 자동 작업 스레드 경로를 확인하는 경우 `LoadBlocking`의 미등록 참조 하한은 16개다. Editor 일반 열기의 `UpdateScenePreload`는 별도 `Start` 경로를 사용하므로 두 경로를 같은 조건으로 간주하지 않는다. [ResourcePreloader.cpp](../../../Engine/Source/Resource/Private/ResourcePreloader.cpp) · [EditorSceneLoader.cpp](../../../Editor/Source/ImGui/Private/EditorSceneLoader.cpp)

`SceneArchiveCheck`에 `CheckMeshHandlePrefersMatchingAssetId`를 추가했다. 스코프가 소유하는 두 메시 파일에 각각 인덱스 3개와 6개를 기록하고, 빈 캐시와 B가 등록된 캐시에서 `ReadHandle<Mesh>`가 A의 인덱스 3개를 반환하는지 검사한다. 사용자가 수정 전 검사 실패를 보고했다. `ResolveResourceReference`가 ID를 확인한 힌트만 조회에 전달하도록 수정했으며, 수정 후 빌드와 검사 결과는 확인 전이다. 직접 사전 로드 통합 검사와 양쪽 힌트가 낡은 대조 사례는 위의 후속 조사 범위에 남아 있다.
