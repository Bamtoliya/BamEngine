# Runtime 코드 지도

Editor와 Client가 Runtime을 생성하고 한 프레임을 실행한 뒤 종료하는 경로를 따라간다. [한 프레임](#한-프레임-따라가기) · [시스템 실행 조건](#편집-중에-게임플레이가-실행될-때) · [기능별 수정 위치](#2차-개편-후-변경할-파일-찾기) · [종료 순서](#종료와-수명-경계)

## 어디서 읽기 시작하는가

| 확인할 내용 | 첫 파일과 함수 |
| --- | --- |
| Editor 진입과 실행 모드 | [Editor Main.cpp](../../../Editor/Source/Application/Private/Main.cpp)의 `main` → [Application.cpp](../../../Editor/Source/Application/Private/Application.cpp)의 `InitializeRuntime`, `Run`, `Free` |
| Client 진입과 창 프레임 전달 | [Client Main.cpp](../../../Client/Source/Main.cpp)의 `main` → [ClientGameRuntime.cpp](../../../Client/Source/Execution/Private/ClientGameRuntime.cpp)의 `Initialize`, `RunFrame`, `Free` |
| 호스트가 넘기는 경로와 프레임 API | [Runtime.h](../../../Engine/Source/Runtime/Public/Runtime.h)의 `RUNTIMEDESC`, `Runtime` |
| 공유 서비스 구성과 호출 순서 | [Runtime.cpp](../../../Engine/Source/Runtime/Private/Runtime.cpp)의 `Initialize`, `FixedUpdate`, `Update`, `LateUpdate`, `Render`, `Free` |
| 실행할 씬과 시스템 | [SceneManager.cpp](../../../Engine/Source/World/Scene/Private/SceneManager.cpp)의 `GetActiveScenes`와 [SystemManager.cpp](../../../Engine/Source/World/System/Private/SystemManager.cpp)의 네 단계 호출 |

## 초기화와 상태 소유권

- 호스트가 `RUNTIMEDESC`에 렌더러 설정과 프로젝트·리소스 경로를 채워 `Runtime::Create`로 넘긴다. `Runtime::Initialize`가 인자와 RHI 설정을 확인한 뒤 `ConfigurePaths`가 경로를 정규화해 `PlatformPath`에 등록한다. 프로젝트 루트가 비어 있으면 실행 파일 디렉터리를 사용한다. 상대 에셋 경로와 엔진 리소스 경로는 이때 정한 프로젝트 루트에 연결한다.
- Runtime의 생성 호출은 Reflection → Module → Time → Input → Audio → Resource → ResourceStreamer → Scene → System → Localization → RenderTarget → RenderPass 순이다. 다음으로 `Renderer`가 RHI를 만들고, 그 RHI로 Pipeline → Sampler → Light → RaytracingScene 관리자를 생성한다. Picking을 만든 뒤 `RuntimeSettingsManager`를 시간·로캘·오디오·RHI에 연결한다. 설정 관리자는 생성 후 사용 가능할 때 연결하며, 생성 실패를 `Runtime::Initialize` 실패로 반환하는 분기는 없다.
- Editor의 `Application`은 창, 편집 도구와 PIE를 조율한다. `ClientGameRuntime`은 시작 씬·패키지·런타임 UI 입력·렌더 파이프라인을 연결한다. 두 호스트에 각각 시스템 초기화 경로가 있다. Runtime은 `m_GlobalRegistry`를 갖고, 개별 씬의 레지스트리는 `Scene`에서 접근한다. `SceneManager::GetActiveScenes()`는 활성 씬 포인터 목록을 매번 다시 구성해 값으로 반환한다.

### 프로젝트 전환 후 이전 에셋이 보일 때

1. **마운트의 출처** — [ProjectContentMounts](../../../Engine/Source/Core/Path/Public/ProjectContentMounts.h)는 Editor 세션과 Client가 각각 하나씩 소유한다. [PlatformPath.cpp](../../../Engine/Source/Core/Path/Private/PlatformPath.cpp)는 대소문자를 구분하지 않는 별칭별로 등록을 보관하고 마지막 등록을 조회에 사용한다. 같은 별칭을 덮은 세션이 끝나면 살아 있는 이전 등록의 경로와 플래그가 다시 보인다. `Replace`는 해당 소유자의 목록을 한 번의 잠금 안에서 교체한다. 전체 소유자를 지우는 `ClearContentMounts`는 프로젝트 전환에 사용하지 않는다.
2. **Editor 시작** — [Application](../../../Editor/Source/Application/Private/Application.cpp)의 `SelectStartupProject`에서 루트를 정한다. `InitializeProjectSession`은 창 생성 뒤 선택 파일을 `ProjectSessionCreateInfo`로 전달한다. 새 세션은 초기화 시 한 번 동기화하고 기존 세션만 명시적으로 다시 동기화한다. Runtime 시작 전에 마운트를 준비하고 최종 에셋 경로를 설정한 후 시작 리소스를 읽기 전에 ID 색인을 확인한다.
3. **Editor 전환과 저장** — [ProjectSessionManager](../../../Editor/Source/Project/Private/ProjectSessionManager.cpp)의 `RebindPathsAndMounts` 다음에는 [AssetManager](../../../Editor/Source/AssetManager/Private/AssetManager.cpp)가 새 에셋 루트의 색인을 만든다. Content Browser를 열지 않아도 모듈과 시작 씬이 새 루트를 사용한다. 루트가 달라지면 이전 색인을 폐기하므로 새 색인 생성 실패 시 이전 ID로 연결되지 않는다. 마운트 추가·변경·제거는 `CommitContentMounts`에서 후보 설정을 저장한 뒤 활성 목록에 반영한다. 파일 저장 실패 시 메모리의 목록과 활성 파일 경로를 유지한다.
4. **Client 종료** — [ClientGameRuntime](../../../Client/Source/Execution/Private/ClientGameRuntime.cpp)이 프로젝트의 `Mounts` 하위 폴더를 읽기 전용으로 등록한다. AsyncResourceLoader와 Runtime의 ResourceStreamer가 종료된 뒤 이 등록을 해제한다. 마운트 별칭과 Asset ID 리졸버, Pak 파일은 서로 다른 상태다. Client는 기존처럼 실행 중인 AsyncResourceLoader를 인수하며 Pak은 전체 해제한다. 두 서비스를 여러 Runtime이 동시에 공유하는 구조는 지원 범위에 포함하지 않았다.

[VirtualPathCheck](../../../Engine/examples/VirtualPathCheck.cpp)는 소유자별 해제, 별칭 충돌·복원과 목록 교체를 검사한다. Windows의 [EditorAssetIdResolverCheck](../../../Editor/examples/EditorAssetIdResolverCheck.cpp)는 같은 URI를 가진 A와 B의 서로 다른 ID와 A로 돌아왔을 때의 중복 ID 상태를 검사한다. 실제 Editor에서는 Content Browser를 닫고 A → B → A로 전환하며 시작 씬과 외부 마운트의 읽기 전용 상태를 확인한다.

### 시스템을 추가했는데 실행되지 않을 때

1. `Runtime::Initialize`에서 `SceneManager`와 `SystemManager`를 차례로 생성한다. 두 매니저의 `Initialize`는 빈 상태로 성공을 반환한다.
2. [Editor의 Application::InitializeSystem](../../../Editor/Source/Application/Private/Application.cpp)은 `RegisterEditor`, [Client의 ClientGameRuntime::InitializeSystems](../../../Client/Source/Execution/Private/ClientGameRuntime.cpp)는 `RegisterClient`를 호출한다. [RuntimeSystemManifest.h](../../../Engine/Source/World/System/Public/RuntimeSystemManifest.h)에서 해당 경로의 등록 순서를 확인한다. Client는 등록이 끝난 뒤 `LoadStartupScene`을 호출한다.
3. [AddSystem<T>](../../../Engine/Source/World/System/Public/SystemManager.inl)는 같은 타입이 있으면 기존 포인터를 반환하고, 처음이면 `T::Create` 성공 후 실행 목록 끝에 추가한다. `OnAwake`와 `OnInitialize`를 순회 호출하는 `SystemManager::InitializeSystems`는 별도 함수다. 두 호스트의 등록 경로에서 이 함수를 직접 호출하지 않는다.

### 시스템을 어느 목록에 추가할까

| 경로 | 등록 시 확인할 차이 |
| --- | --- |
| Editor | Camera → SpringArm 순서다. Light를 항상 등록하고 Graph 뒤에 SplineFollow를 등록한다. |
| Client | SpringArm → Camera 순서다. Deferred 프로필 사용 시 Light를 생략한다. Graph가 마지막이다. |
| `RegisterCommonRuntimeSystems` | 기존 공용 호출부를 위한 목록이다. UISettingsMenu와 GameplayCombat이 들어가고 NativeScript는 빠진다. 이 목록만 수정하면 Editor와 Client에는 반영되지 않는다. |

세 경로가 공유하는 연속 구간은 `RegisterRendering`, `RegisterEffects`, `RegisterNavigation`, `RegisterWorld`에서 수정한다. 구간의 위치는 경로마다 다르다. Emscripten에서는 Network를 생략한다. 일부 호스트에서만 필요한 시스템은 해당 호스트 목록에 추가한다.

등록 도중 생성에 실패하면 다음 등록을 중단한다. 앞서 생성한 시스템은 매니저에 남는다. 종료 시 `Free → ClearSystems`가 등록 순서로 해제하고 실행 목록과 타입별 색인을 비운다.

[RuntimeSystemManifestCheck](../../../Engine/examples/RuntimeSystemManifestCheck.cpp)는 생성 요청을 기록해 순서, 조명 선택과 각 실패 지점의 중단 여부를 검사한다. 실제 시스템 생성, 중복 등록과 초기화 후 재등록은 [ActionTimelinePlaybackCheck](../../../Engine/examples/ActionTimelinePlaybackCheck.cpp)의 `CheckRuntimeSystemManifestRegistersCombat`에서 확인한다.

### 초기화 실패와 기존 싱글톤

1. 인자나 RHI 설명이 없으면 경로와 서비스를 건드리기 전에 반환한다. 이후 [RuntimePathScope](../../../Engine/Source/Core/Path/Private/RuntimePathScope.h)가 시작 루트, 활성 프로젝트 루트, 프로젝트 에셋 루트, 엔진 리소스 루트와 두 리소스 경로의 명시 지정 여부를 보관한다. [PlatformPath.cpp](../../../Engine/Source/Core/Path/Private/PlatformPath.cpp)에서 자동 탐색 전의 빈 값까지 보존한다.
2. 서비스 생성에 실패하면 `Runtime::Initialize`의 `fail`이 실패 단계를 기록한다. 시작 전에 존재하던 ReflectionRegistry와 LocalizationManager는 해제 대상에서 빼고 `ReleaseServices`로 나머지 획득한 서비스를 정리한다. 설정은 아직 연결 전이므로 파괴하지 않는다. 함수에서 나올 때 경로가 복원된다.
3. 성공하면 `Commit()`으로 새 경로를 유지한다. Runtime이 설정·로캘·Reflection 정리를 인수한다. 정상 종료 시 서비스 해제 후 시작 루트를 비우며 활성 프로젝트 경로는 유지한다. [파일 키와 셰이더의 기준 경로](RuntimeHeaderDependencies.md#resourcemanager의-프로젝트-루트-역참조)는 시작 루트와 활성 루트를 구분한다. 호스트가 Runtime 호출 전에 바꾼 경로, 콘텐츠 마운트와 리졸버는 이 복원 범위 밖이다.

[싱글톤 매크로](../../../Engine/Source/Core/Public/Macro.h)는 기존 객체를 추가 참조 없이 반환한다. 초기화 실패 시 객체를 삭제하고 포인터를 비우며 `Base::Release`를 호출하지 않는다. 따라서 실패 시점의 정리는 각 초기화 경로에서 확인한다.

## 한 프레임 따라가기

Editor와 Client는 각 호스트에서 입력을 갱신한 뒤 `Update(..., false)`로 같은 샘플을 재사용한다. 표의 `dt`는 호스트가 시간 관리자에서 얻은 프레임 간격이다.

| 실행 문맥 | Runtime 호출 순서와 조건 |
| --- | --- |
| Editor 편집과 정지 상태의 일반 경로 | 누적 고정 스텝을 소진한다. 현재 Scene Viewport의 `Realtime`이 켜져 있으면 `Update(dt, false, Presentation)`을 호출한다. 이후 `LateUpdate(dt)` → Scene/Game View 제출 → `Render(dt)`가 이어진다. |
| PIE 재생 | 조건을 충족하는 고정 스텝을 최대 두 번 실행하고, 한도에 도달하면 남은 준비 스텝을 소진한다. `Update(dt, false)` → `LateUpdate(dt)` → Scene/Game View 제출 → `Render(dt)` 순이다. |
| PIE 일시정지에서 단일 스텝 | 누적 스텝을 비우고 `FixedUpdate(fixedStep)` → `Update(fixedStep, false)` → `LateUpdate(fixedStep)`을 한 번 호출한다. 이후 일반 렌더 경로에 `dt`를 전달한다. |
| Client | `RunFrame`이 메인 스레드 리소스 작업, RHI·출력 크기 확인, UI·Gameplay 입력을 처리한다. 출력 폭이나 높이가 0이면 입력 상태를 정리하고 성공으로 반환한다. 일반 프레임은 준비된 `FixedUpdate` → `Update(dt, false)` → `LateUpdate(dt)` → 씬 전환 갱신 → Client 렌더 파이프라인 제출 → `Render(dt)` 순이다. `RunFrame`은 `Render` 결과를 호출자에게 반환한다. |

| Runtime 함수 | 실제 동작과 보존할 조건 |
| --- | --- |
| `FixedUpdate` | `SystemManager`가 활성 시스템의 `OnFixedUpdate`와 `OnPostFixedUpdate`를 각각 순회한 뒤 Runtime이 고정 스텝 입력 액션을 소비한다. `SystemManager`는 유한한 양수 `dt`만 처리한다. |
| `Update` | 오디오와 전역 히트스톱을 전달받은 `dt`로 갱신한다. 활성 씬마다 엔티티별 히트스톱을 같은 `dt`로 갱신한다. 날씨와 젖음은 씬이 일시정지되지 않았고 `Presentation` 비트가 있을 때만 배율을 곱한 `dt`로 갱신한다. `SystemManager::Update`는 활성 여부와 실행 단계 마스크로 `OnUpdate`를 필터링한다. 오디오와 히트스톱은 이 시스템 필터 앞에서 실행된다. |
| `LateUpdate` | 활성 씬의 계층 플래그를 갱신하고 활성 시스템의 `OnLateUpdate`를 호출한다. 이 루프에는 `OnUpdate`와 같은 단계 마스크 검사가 없다. |
| `Render` | 지연 삭제 처리 → RHI 측정과 Picking 시작 → `Renderer::BeginFrame` → 스트리머 갱신 → `SystemManager::Sumbit`을 통한 시스템 `OnSubmit` → `Renderer::Render` → `EndFrame` 순이다. `BeginFrame` 실패 시 프레임 큐를 비운다. 렌더 실패에도 `EndFrame`을 호출하고, 종료 실패가 있으면 그 결과를 우선 반환한다. 시작한 Picking·측정은 실패 반환에서도 종료한다. Light 갱신은 렌더와 종료 성공 경로에 있다. |

### 편집 중에 게임플레이가 실행될 때

**먼저 확인할 질문** — Scene View에서 Realtime을 켰을 때 전투 피해가 발생한다면, 어떤 함수가 프레임의 실행 범위를 정하고 어느 검사에서 피해량을 확인할 수 있는가? 답을 보기 전에 예상 파일과 검사 이름을 적는다.

1. [Application::Run](../../../Editor/Source/Application/Private/Application.cpp)에서 편집 프레임이 `Presentation`만 전달하는지 확인한다. [ClientGameRuntime::RunFrame](../../../Client/Source/Execution/Private/ClientGameRuntime.cpp)은 기본값 `All`을 사용한다.
2. [Runtime::Update](../../../Engine/Source/Runtime/Private/Runtime.cpp)가 전달한 마스크를 [SystemManager::Update](../../../Engine/Source/World/System/Private/SystemManager.cpp)가 저장한다. 일반 호출은 활성 시스템의 `GetExecutionPhases()`와 겹치는 비트가 있어야 진행된다. 이 필터는 `FixedUpdate`, `LateUpdate`, 렌더 제출에는 적용되지 않는다.
3. 중단점이 [GameplayCombatSystem::OnUpdate](../../../Engine/Source/Gameplay/Private/GameplayCombatSystem.cpp)에 걸리면 호출 스택에서 직접 호출 여부를 확인한다. 직접 호출은 스케줄러를 건너뛴다. 전투·AI·내비게이션·타임라인은 [SystemManager::IsGameplayUpdateAllowed](../../../Engine/Source/World/System/Public/SystemManager.h)로 마지막 마스크의 Gameplay 비트를 확인한다. 매니저가 없는 독립 호출은 허용하고 새 매니저를 만들지 않는다.

[ActionTimelinePlaybackCheck](../../../Engine/examples/ActionTimelinePlaybackCheck.cpp)의 `CheckRuntimeSystemManifestRegistersCombat`에서 Presentation 단계와 그 직후의 직접 호출은 체력 100을 유지하고, Gameplay로 전환하면 75가 되어야 한다. 새 시스템의 실행 단계만 바꾸려면 해당 시스템의 `GetExecutionPhases()`부터 확인한다.

```powershell
cmake --build --preset x64-ninja-release --target ActionTimelinePlaybackCheck AIDecisionCheck NavigationAICheck
ctest --preset x64-ninja-release -R '^(ActionTimelinePlaybackCheck|AIDecisionCheck|NavigationAICheck)$' --output-on-failure --no-tests=error
```

### 프로젝트를 바꾼 뒤 이전 저장 슬롯이 보일 때

[SaveGameManager::Get](../../../Engine/Source/Gameplay/Private/SaveGameManager.cpp)은 마지막 조회 때의 루트와 현재 `PlatformPath::GetProjectRoot()`를 비교한다. 루트가 달라지면 새 프로젝트의 `Saved/SaveGames`로 경로를 바꾼다. 파일을 옮기거나 삭제하지 않는다. 같은 루트에서 `SetSaveDirectory`로 지정한 경로는 유지한다.

- [그래프 슬롯 노드](../../../Engine/Source/Graph/Libraries/Private/GraphGameplayLibrary.cpp)는 슬롯 작업마다 `Get()`을 호출한다. 프로젝트 전환을 가로질러 참조를 보관한 호출자도 작업 전 다시 조회해야 한다.
- [SceneRLEnvironment](../../../Engine/Source/Simulation/Private/SceneRLEnvironment.cpp)는 주입한 매니저가 있으면 그 경로를 사용한다. 독립 인스턴스의 경로와 마이그레이션 등록은 이번 변경 대상에서 제외했다.
- [SaveGameCheck](../../../Engine/examples/SaveGameCheck.cpp)의 `TestProjectSlotIsolation`은 A와 B에 같은 이름으로 저장하고 B의 슬롯을 삭제한 뒤 A의 원래 값을 읽는다. 독립 SDK에서는 `SaveGameManager.h` 단독 포함을 검사한다.

### 저장 버전 변환과 DLL 해제

- 슬롯 파일을 읽고 쓰는 경로와 [버전 변환](../../../Engine/Source/Gameplay/Private/SaveGameMigration.cpp)을 분리했다. [GameplayCommonCheck](../../../Engine/examples/GameplayCommonCheck.cpp)의 `CheckSaveGameSchemaMigration`에서 구버전 폴백, 다단계 변환, 등록 교체와 실패 시 데이터 보존을 확인한다.
- [Editor](../../../Editor/Source/HotReload/Private/ModuleHotReloadManager.cpp)는 사전 정리가 성공한 뒤, [Client의 ModuleManager](../../../Engine/Source/Core/Module/Private/ModuleManager.cpp)는 모듈별로 `OnUnload → DestroyModule → FreeLibrary` 순서로 정리한다. 조사한 프로젝트 모듈에는 저장 변환 등록이 없다. DLL에서 등록할 때는 [콜백 수명](../../APIReference/Gameplay/SaveData.md#변환-콜백의-수명)을 따른다.

### ARCH-01부터 ARCH-05까지 검증 범위

[Notion 35번](https://app.notion.com/p/43390b2f7c8f8123af64d1003819f7f0)의 개편 범위를 기준으로 코드 적용과 실행 검증을 구분했다.

2026-12-12 사용자가 개편 워크트리의 전체 빌드·테스트와 독립 SDK, 비Unity·Release, PIE·DLL 재로드 및 Client 검증 완료를 보고했다. 아래 표는 개편 브랜치를 main에 병합한 시점(`cd3bbcaf`)의 검증 범위다.

| 범위 | 현재 적용 | 확인 범위 |
| --- | --- | --- |
| ARCH-01 의존성 조사 | [Engine 소스 연결과 순환 조사](./RuntimeHeaderDependencies.md#정적-그래프와-한계), 서비스·리소스 소유권 지도 | 실제 빌드 구성별 타깃 의존성은 파일 include 조사와 별개다. |
| ARCH-02 게임 API | [Game·Advanced·Extension 예제](./GameApiCodeMap.md), SDK 소비자 검사 | 독립 SDK 검증 완료 보고 |
| ARCH-03 공개 헤더 | 엔진 공개 헤더의 공통 헤더 의존 제거 | [정적 조사](./RuntimeHeaderDependencies.md#공개-헤더의-의존성-선택)에서 Engine_Includes.h를 포함하는 공개 헤더는 0개다. 전체 빌드·테스트와 독립 SDK 검증 완료 보고. 단독 포함 목록 91개. |
| ARCH-04 수명과 등록 | Runtime 서비스 해제, 프로젝트 마운트와 세션 정리, RuntimeSystemManifest | PIE·DLL 재로드 확인. 복원 실패와 외부 씬 참조로 인한 해제 거절 후 재시도는 개별 결과 미기록 |
| ARCH-05 기능별 등록 | [엔티티 참조와 충돌체 코덱](./EngineReflectionIntegration.md)은 각각 World/Entity와 Physics가 소유한다. ReflectionRegistry가 등록 순서와 실패 정리를 관리한다. | 전체 테스트 통과 보고. 개별 로그 미확인 |
| ARCH-05 빌드와 SDK | [EngineDataTable과 EngineShaderReflection](./RuntimeHeaderDependencies.md)은 기존 Engine 바이너리에 포함한다. | 독립 SDK 확인. 웹 정적 링크는 별도 확인 대상 |

병합 후 기존 식생 작업을 복원한 main에서 [ResourceHandleCheck](../../../Engine/examples/ResourceHandleCheck.cpp)의 식생 모델 생성 검사가 실패했다. [Model::OnPostLoad](../../../Engine/Source/Model/Private/Model.cpp)는 SourceNodeKey가 있는 노드에서 MeshAttachmentKeys와 MeshIndices의 개수가 같은지 확인한다. 테스트 데이터에 누락된 키를 추가한 후 사용자가 병합된 main에서 전체 테스트 통과를 확인했다. 이 결과는 2차 개편 적용 전 기준이다.

### 2차 구조 개편 결과

2026-12-13 로컬 main의 `6831c3a0`에서 합의한 2차 개편을 마쳤다. 65개 파일에서 렌더링, 그래프 노드, 리소스 진단, 타임라인 카메라와 Scene View 편집 책임을 분리했다. 기존 식생 배치·정렬 작업은 커밋에 포함하지 않았다.

| 확인 항목 | 결과와 범위 |
| --- | --- |
| 빌드와 테스트 | 사용자가 세 묶음의 통과를 보고했다. Release CTest 99개는 등록 수다. 독립 SDK는 공개 헤더 110개를 단독 컴파일 대상으로 두며 Release 로그에서 SDKConsumerCheck 1/1 통과를 확인했다. |
| 구조와 등록 | [헤더 의존성 조사](./RuntimeHeaderDependencies.md#2차-개편의-빌드-경계)에서 해석한 연결 중 파일 간 순환과 Public → Private 직접 참조는 각각 0건이다. Release 생성 코드에서 노드 ID 155개가 각각 한 번씩 나타났다. |
| 별도 확인 대상 | 위 결과는 다른 작업을 포함한 작업 디렉터리 기준이다. 분리한 커밋의 재빌드와 Editor에서 조명·AO 전환, 기즈모·지형·스플라인·타일맵 편집 후 실행 취소는 별도 결과가 없다. |

[Notion 18번](https://app.notion.com/p/43190b2f7c8f81289e61c8de28686881)은 작업 순서, [35번](https://app.notion.com/p/43390b2f7c8f8123af64d1003819f7f0)은 구조 개편 범위, [36번](https://app.notion.com/p/43390b2f7c8f81ee9acee6831931a298)은 제작자 관점의 평가 방법을 관리한다. 제작자가 스스로 수정 위치를 찾는 시간과 변경 영향 예측 정확도는 아직 측정하지 않았다.

### 2차 개편 후 변경할 파일 찾기

| 변경할 동작 | 시작 위치 |
| --- | --- |
| 프레임 순서와 개별 그리기 | [렌더링 코드 지도](./RenderCodeMap.md)에서 프레임, 패스, 그리기, 파이프라인을 구분한다. |
| 그래프 노드의 핀·기본값 | [GraphGameplayLibrary.h](../../../Engine/Source/Graph/Libraries/Public/GraphGameplayLibrary.h)는 기능별 헤더 16개를 모은다. 노드 구현은 해당 Graph*Nodes.h에서 수정한다. IK는 GraphAnimationNodes, 타임라인·스프라이트·애니메이터는 GraphAnimatorNodes, 저장·퀘스트·인벤토리·데이터 테이블은 GraphProgressNodes에 있다. |
| 그래프에서 대상 엔티티를 찾지 못할 때 | [GraphGameplayTarget.h](../../../Engine/Source/Graph/Libraries/Public/GraphGameplayTarget.h)에서 음수 ID의 현재 엔티티 선택과 레지스트리 유효성 검사를 확인한다. AI·이벤트·VFX 노드와 C++ 구현이 이 함수를 공유한다. |
| Scene View 스플라인과 타일맵 | [SceneViewportSpline.cpp](../../../Editor/Source/ImGui/ViewportPanel/Private/SceneViewportSpline.cpp)는 제어점 선택·드래그·롤 편집을, [SceneViewportTilemap.cpp](../../../Editor/Source/ImGui/ViewportPanel/Private/SceneViewportTilemap.cpp)는 셀 그리드와 브러시 작업을 맡는다. 화면 투영은 [SceneViewportCoordinates.h](../../../Editor/Source/ImGui/ViewportPanel/Private/SceneViewportCoordinates.h)에서 확인한다. |
| 리소스 참조 수와 의존 관계 | [ResourceDiagnostics.cpp](../../../Engine/Source/Resource/Private/ResourceDiagnostics.cpp)가 상태를 읽는다. [ResourceDependencySnapshot.cpp](../../../Engine/Source/Resource/Private/ResourceDependencySnapshot.cpp)는 이미 수집한 노드로 순환을 판정한다. |
| Scene View 기즈모 | [SceneViewportGizmos.cpp](../../../Editor/Source/ImGui/ViewportPanel/Private/SceneViewportGizmos.cpp)에서 변환·내비게이션 링크 착지점·뷰 회전을 확인한다. 드래그를 마칠 때 편집 이력과 프리팹 변경 표시를 확인한다. |
| Scene View 지형 브러시 | [SceneViewportTerrain.cpp](../../../Editor/Source/ImGui/ViewportPanel/Private/SceneViewportTerrain.cpp)의 `HandleTerrainSculpting`에서 레이 판정, 편집 대상 타일 수집과 스트로크별 복원 데이터를 추적한다. |
| Scene View 내비게이션 베이크 | [SceneViewportNavigation.cpp](../../../Editor/Source/ImGui/ViewportPanel/Private/SceneViewportNavigation.cpp)에서 그리드 생성과 비동기 메시 베이크의 시작·완료·취소를 추적한다. |
| Scene View HDR 캡처 | [SceneViewportHDRCapture.cpp](../../../Editor/Source/ImGui/ViewportPanel/Private/SceneViewportHDRCapture.cpp)에서 캡처 위치, 여섯 면의 읽기, 파일 저장과 취소를 추적한다. |

### 플레이 종료 뒤 퀘스트나 인벤토리가 남을 때

[GameplaySession](../../../Engine/Source/Gameplay/Private/GameplaySession.h)이 그래프의 CSV 테이블, 퀘스트, 인벤토리와 이 셋을 보호하는 잠금을 소유한다. `Reset`은 잠금을 놓은 뒤 [CombatEffectService](../../../Engine/Source/Gameplay/Private/ActionCombatHelpers.cpp)의 전역 히트스톱과 카메라 흔들림을 초기화한다. 엔티티별 효과는 각 씬 레지스트리에 남는다. 같은 프로세스의 게임 세션 하나를 전제로 하며 동시 실행하는 여러 월드를 격리하지 않는다.

| 경계 | 동작 |
| --- | --- |
| 그래프 노드 호출 | 기능별 헤더에서 직접 컴포넌트를 조작하거나 [공통 구현](../../../Engine/Source/Graph/Libraries/Private/GraphGameplayLibrary.cpp)을 호출한다. C++에서 공통 함수만 필요하면 [GraphGameplayApi.h](../../../Engine/Source/Graph/Libraries/Public/GraphGameplayApi.h)를 포함한다. |
| 일반 씬 교체·일시정지 | 게임 진행 상태와 테이블을 유지한다. |
| PIE | [FinishPlaySession](../../../Editor/Source/PIE/Private/PIEManager.cpp)은 편집 씬 복원 성공 또는 강제 정지 때만 실행한다. 복원 실패 시 게임 상태를 지우지 않는다. 기존 오디오 정지와 선택 해제는 복원 시도 전에 실행된다. |
| Editor 프로젝트 전환 | [SwitchProject](../../../Editor/Source/Project/Private/ProjectSessionManager.cpp)는 이전 프로젝트의 씬·리소스·모듈 해제가 성공한 뒤 새 경로를 적용하기 전에 초기화한다. |
| Runtime 종료 | [Runtime::Free](../../../Engine/Source/Runtime/Private/Runtime.cpp)는 서비스 종료 뒤 게임 상태를 비운다. 그래프 노드 헤더를 포함하지 않는다. |

[GameplayCommonCheck](../../../Engine/examples/GameplayCommonCheck.cpp)의 `CheckGameplaySession`은 상태를 채우고 두 번 초기화한 뒤 같은 ID의 퀘스트를 다시 시작한다. 실제 PIE와 프로젝트 전환은 [실환경 점검표](../../Testing/EditorUXTestGuidelines.md)를 따른다.

### 게임의 씬 전환이 끝나지 않을 때

1. [GraphGameplayLibrary](../../../Engine/Source/Graph/Libraries/Private/GraphGameplayLibrary.cpp)가 전환 요청 시 `SceneTransitionManager`를 필요할 때 생성한다. [GameViewportPanel](../../../Editor/Source/ImGui/ViewportPanel/Private/GameViewportPanel.cpp)은 PIE 재생 중에, [ClientGameRuntime](../../../Client/Source/Execution/Private/ClientGameRuntime.cpp)은 게임 프레임에서 `Update`를 호출한다.
2. [SceneManagerPersistence](../../../Engine/Source/World/Scene/Private/SceneManagerPersistence.cpp)가 하나의 읽기 작업과 스레드를 소유한다. `BeginTransitionLoad`에 성공한 작업에만 메인 스레드에서 `StartedByTransition`을 표시한다. [SceneTransitionManager](../../../Engine/Source/World/Scene/Private/SceneTransitionManager.cpp)는 그 작업만 진행하고 취소한다. 외부에서 취소한 뒤 같은 파일을 직접 다시 읽어도 이전 전환은 다음 갱신에서 완료 콜백 없이 Idle로 돌아간다.
3. PIE 정지 시 편집 씬 복원이 성공한 뒤 전환을 정리한다. 복원 실패 시 재생 상태와 전환을 유지한다. 강제 종료, 프로젝트의 이전 씬 해제, 모듈 교체용 빈 씬 준비, `SceneManager::Free`에서도 이전 전환과 콜백을 정리한다. 일반적인 `OpenScene`은 전환 자체가 호출하므로 여기서 전환을 파괴하지 않는다.

[SceneArchiveCheck](../../../Engine/examples/SceneArchiveCheck.cpp)의 `CheckTransitionOwnership`과 `TransitionSessionShutdown`에서 요청 교체, 취소, 재시작과 종료를 확인한다. 전환 관리자가 하나이고 읽기 작업도 한 번에 하나인 현재 구조에 적용한다.

## 종료와 수명 경계

- Editor는 Picking 상태와 `SceneManager`를 먼저 정리한 뒤 HotReload를 종료한다. 동적 컴포넌트 스토리지가 게임 DLL이 로드된 동안 소멸하도록 하는 순서다. 이후 Runtime을 파괴하고 SDL 창을 닫는다.
- Client는 AsyncResourceLoader를 종료하고 입력과 렌더 파이프라인을 정리한 다음 Runtime을 파괴한다. [ResourceStreamer::Free](../../../Engine/Source/Resource/Private/ResourceStreamer.cpp)가 작업 스레드 종료를 기다린 후 Client가 자기 리졸버와 Pak 마운트를 정리한다. Pak은 기존의 프로세스 전체 `UnmountAll` 정책을 유지한다.

정상 종료 시 [Runtime.cpp](../../../Engine/Source/Runtime/Private/Runtime.cpp)의 `Free`가 설정 연결을 해제하고 설정 관리자를 파괴한다. 이후 `ReleaseServices`가 `ReleaseWorldServices`와 `ReleaseRenderingServices`를 포함해 아래 순서로 정리한다.

| `Runtime::Free` 실제 순서 | 확인한 의존 관계 |
| --- | --- |
| RuntimeSettings → 렌더 큐 → ResourceStreamer → Picking | 설정 연결은 Time·Localization·Audio와 RHI가 살아 있을 때 해제한다. 렌더 큐를 비우는 함수는 Raytracing 요청도 비운다. 스트리머는 작업 스레드를 join하고, ResourceManager가 살아 있는 동안 등록된 스트림 슬롯을 지운다. [Renderer.cpp](../../../Engine/Source/Render/Private/Renderer.cpp) · [ResourceStreamer.cpp](../../../Engine/Source/Resource/Private/ResourceStreamer.cpp) |
| Scene → Module → System | SceneManager는 비동기 씬 로드를 취소하고 씬 스크립트를 중단한 뒤 참조를 놓는다. ModuleManager는 모듈의 `OnUnload`와 객체 파괴를 DLL 언로드 전에 호출한다. 이 시점에는 SystemManager가 살아 있다. [SceneManager.cpp](../../../Engine/Source/World/Scene/Private/SceneManager.cpp) · [ModuleManager.cpp](../../../Engine/Source/Core/Module/Private/ModuleManager.cpp) |
| Time → Input → Localization → IBL → Resource → Audio | IBL 정리는 ResourceManager가 있을 때 실행한다. ResourceManager를 해제하는 시점에 Renderer와 RHI가 살아 있다. |
| RaytracingScene → Light → Sampler → Pipeline → RenderTarget → RenderPass → Renderer → Reflection | Renderer가 RHI 참조를 놓는 시점까지 RHI를 전달받은 관리자는 해제된 상태다. ReflectionRegistry의 `Destroy`는 마지막이다. |

### 종료 중 객체가 사라지는 시점 확인

- Editor가 먼저 `SceneManager::Destroy`로 싱글톤을 비웠다면 이후 `Runtime::Free`의 `Safe_Destroy(m_SceneManager)`는 정적 `Destroy`에서 빈 싱글톤을 확인하고 Runtime의 멤버 포인터를 비운다. 멤버 포인터가 남아 있다는 사실만으로 씬에 접근할 수 있다고 판단하지 않는다.
- `SceneManager::Free`는 현재·활성·추가 씬 목록을 비운 뒤 보유한 씬마다 `NativeScriptSystem::StopScene → Safe_Release`를 수행한다. 외부 참조가 남으면 실제 씬 소멸 시점은 늦어질 수 있다. `SystemManager::Free`는 모듈 해제 후 남은 시스템을 실행 목록 순서대로 해제한다.
- `ResourceManager::Free → ReleaseAllResources(true)`는 소유 스레드에서 슬롯과 색인을 비운 뒤 지연 삭제 대기열, 남은 슬롯의 객체 순으로 잠금 밖에서 해제한다. 소유 스레드가 아니면 즉시 반환한다. 마지막 프레임의 `Runtime::Render` 이후에 해제된 리소스는 [리소스 수명 코드 지도](ResourceLifetimeCodeMap.md)에서 이 경로를 따라간다.

### Editor 프로젝트 생성과 전환을 추적하는 순서

1. [시작 허브](../../../Editor/Source/Application/Private/StartupProjectHub.cpp)와 [실행 중 허브](../../../Editor/Source/ImGui/ProjectHub/Private/ProjectHubModal.cpp)는 모두 `ProjectSessionManager::CreateProjectFiles`로 파일을 만들고 최근 목록에 기록한다. 이 단계에서는 세션을 만들거나 활성 마운트를 교체하지 않는다.
2. 시작 허브는 파일 경로를 Application에 반환한다. 시스템 등록 뒤 `InitializeHotReload`에서 씬 보관·해제·복원 콜백을 연결한다. `Initialize`가 `RebindForProject`의 결과를 `OpenStartupScene`에 전달한다. 핫 리로드 서비스 생성 실패는 초기화를 중단하고, 프로젝트 DLL 로드 실패는 허브에서 다른 프로젝트를 선택할 수 있게 한다.
3. 실행 중 허브는 `TrySwitchProject → ProcessPendingSwitch → RequestGuardedAction`을 거친다. 미저장 확인을 취소하면 생성한 파일은 남고 기존 프로젝트가 유지되어야 한다. 승인 뒤 `ExecuteSwitch`에서 세션을 전환한다. 비동기 씬 요청 접수와 실제 로드 완료는 따로 확인한다.
4. 종료 시 `ShutdownEditorServices`에서 문서와 UI를 정리하고 `ShutdownProjectModules`에서 Picking과 씬을 정리한 뒤 게임 DLL을 내린다. 단축키 저장 후 `ShutdownRuntimeAndHost`에서 Runtime, 프로젝트 세션, 창 순으로 해제한다.

수동 확인 시 같은 폴더에 프로젝트 파일이 여러 개 있으면 선택한 파일의 마운트와 시작 씬이 적용되는지 확인한다. 새 프로젝트 생성 실패 후 허브 취소, 미저장 씬이 있는 상태의 전환 취소와 승인, PIE 종료 뒤 Editor 종료도 확인한다.

### 프로젝트 전환 전에 무엇을 해제하는가

1. [ProjectHubModal](../../../Editor/Source/ImGui/ProjectHub/Private/ProjectHubModal.cpp)은 미저장 확인을 마친 다음 Update에서 전환을 실행한다. 승인 시 씬 문서 ID와 편집 이력의 Revision, 명령 상태 ID를 기록한다. 다음 Update에 문서 교체, 이력 변경, 아직 기록하지 않은 편집 또는 리소스 변경이 감지되면 전환을 취소한다. 직접 전환을 요청하는 호출자도 [ProjectSessionManager](../../../Editor/Source/Project/Private/ProjectSessionManager.cpp)의 미저장 검사에서 닫힌 편집기까지 확인한다.
2. [ImGuiManagerResourceEditors](../../../Editor/Source/ImGui/Private/ImGuiManagerResourceEditors.cpp)의 `CancelResourceOpens`가 예약 경로와 비동기 열기를 취소한다. 백그라운드 작업이 정리되면 `CloseProjectResourceDocuments`가 열려 있거나 편집 상태·경로를 보유한 문서를 즉시 닫는다. 일반 창 닫기는 다음 Draw까지 미룰 수 있으므로 이 경로에서 사용하지 않는다.
3. 문서를 닫고 패널과 선택을 정리한 뒤 [EditorSceneRetirement](../../../Editor/Source/Document/Private/EditorSceneRetirement.cpp)가 등록된 씬마다 임시 참조를 하나 잡는다. 추가 씬과 메인 씬을 닫고 문서와 렌더 큐를 비운 뒤 GPU 대기가 끝나면 외부 참조를 검사한다. 일부 씬만 닫혔다면 등록 목록에서 빠진 씬만 계속 추적한다.
   - 외부 참조가 남으면 프로젝트 리소스와 DLL을 유지한다. 다음 전환이나 모듈 교체 요청에서 다시 확인한다. 앱 종료 시에도 남은 참조와 종료 직전의 등록 씬을 함께 검사한다.
   - 이전 모듈을 내린 뒤에만 기존 프로젝트의 파일 감시와 복구 잠금을 정리한다. 언로드 거절 시 기존 루트를 유지하지만 이미 닫은 문서, 선택, 해제한 리소스를 자동으로 복원하지 않는다.
4. [Application](../../../Editor/Source/Application/Private/Application.cpp)의 `AdoptSceneDocument`는 편집 모드와 마지막 씬 기록 여부를 판단한다. [EditorDocumentManager](../../../Editor/Source/Document/Private/EditorDocumentManager.cpp)의 `AdoptCurrentScene`이 새 문서를 먼저 등록하고 이전 문서를 제거한 뒤 편집 이력의 저장 기준점을 초기화한다. 메인 씬이 없으면 이전 씬 문서만 제거한다. 활성 문서 ID와 씬 문서 ID는 다를 수 있다.

### 프로젝트는 바뀌었는데 시작 씬이 열리지 않을 때

[ProjectStartupScene](../../../Editor/Source/Project/Private/ProjectStartupScene.cpp)에서 두 진입점의 파일 선택 규칙을 비교할 수 있다.

| 진입점 | 파일 선택 | 마지막 씬 파일이 사라진 경우 |
| --- | --- | --- |
| 최초 실행 `ForLaunch` | 마지막 경로가 비어 있을 때만 설정 경로를 선택하고 `ResolveUri`로 해석한다. | 마지막 경로가 지정돼 있었다면 빈 문서를 준비하고 경로를 보존한다. |
| 실행 중 전환 `ForSwitch` | 마지막 경로, 설정 경로, `Scenes/Main.bamscene.json` 순이다. 상대 경로는 에셋 루트와 프로젝트 루트 순으로 확인한다. | 다음 후보 파일을 찾는다. 선택한 파일의 내용이 손상됐을 때는 다른 후보로 넘어가지 않는다. |

[EditorAssetIdResolverCheck](../../../Editor/examples/EditorAssetIdResolverCheck.cpp)는 임시 프로젝트에서 절대 경로·가상 URI·동명 파일·후보 누락과 에셋 루트 교체를 검사한다. 씬 역직렬화나 DLL 로드는 수행하지 않는다.

두 경로 모두 [RebindForProject](../../../Editor/Source/HotReload/Private/HotReloadManager.cpp)가 실패하면 시작 씬을 자동으로 읽지 않는다. 마지막 편집 경로를 유지하고 빈 문서 생성을 시도한다. [ShowStartupError](../../../Editor/Source/ImGui/ProjectHub/Private/ProjectHubModal.cpp)는 최근 프로젝트 탭에 오류를 표시한다. 허브를 닫아도 자동 재시도하지 않는다. 전환 중이었다면 결과는 `Failed`다. DLL 파일이 아직 없는 경우는 기존 미빌드 모듈 감시 경로를 따른다.

[RecoveryManager](../../../Editor/Source/Recovery/Private/RecoveryManager.cpp)는 새 프로젝트의 복구 정보를 읽기 전에 이전 후보와 모달 상태, 자동 저장 경과 시간을 초기화한다. 복구 창은 프로젝트 허브가 닫히고 씬 로딩이 끝난 뒤에 표시한다.

1. [ProjectSessionManager](../../../Editor/Source/Project/Private/ProjectSessionManager.cpp)의 `SwitchProject`는 새 루트와 모듈을 적용한 뒤 활성 프로젝트, 제목과 최근 목록을 갱신한다. `LoadStartupSceneOrFallback`은 마지막 씬, 설정의 시작 씬, 기본 Main 순으로 경로를 찾는다. 후보가 없으면 빈 씬을 만들고 `Empty`로 끝낸다.
2. [문서 전환](../../../Editor/Source/ImGui/Private/ImGuiManagerDocuments.cpp)의 `RestoreSceneOnStartup`이 요청을 받으면 전환 결과는 `Pending`이고 `Succeeded`는 false다. 요청을 시작하지 못한 경우에만 기존 동기 로드를 시도한다. 로드 중에는 재전환, PIE 시작과 자동 핫 리로드를 보류한다.
3. [EditorSceneLoader](../../../Editor/Source/ImGui/Private/EditorSceneLoader.cpp)의 `UpdateSceneLoad`와 `FinalizeScene`은 읽기·생성·열기 실패 또는 문서 등록 이후 `FinishSceneLoad`를 호출한다. [SceneLoadCompletion](../../../Editor/Source/ImGui/Public/SceneLoadCompletion.h)이 다음 Update에 결과를 한 번 전달한다. 종료 중에는 콜백을 폐기한다. 일반 씬 열기와 최초 Editor 시작에는 프로젝트 전환 콜백이 없다.
4. `FinishProjectSwitch`는 씬을 열었거나 빈 씬을 준비한 경우에만 완료를 통지한다. 손상된 씬 대신 빈 문서를 준비하면 `Recovered`, 빈 씬도 준비하지 못하면 `Failed`다. [ProjectHubModal](../../../Editor/Source/ImGui/ProjectHub/Private/ProjectHubModal.cpp)은 두 경우 모두 최근 프로젝트 탭에 오류를 표시한다. 이전 프로젝트로 자동 복귀하지 않는다.

### 비정상 종료 후 씬을 복원할 때

프로젝트마다 Temp/Session.lock 또는 Temp/Recovery.pending이 있으면 메타데이터와 스냅샷을 확인한다. 시작 허브에서 다른 프로젝트를 선택하거나 앱을 닫아 복원을 결정하지 못하면 실행 잠금을 Recovery.pending으로 옮긴다. 복원 또는 폐기를 마친 뒤 정상 종료할 때 두 표시를 정리한다.

1. 자동 저장과 비상 저장은 `WriteSnapshotInternal`에서 만난다. 복구 후보가 남아 있으면 쓰지 않는다. 편집 중인 지형은 기존 `ScopedRecoveryCopies`로 별도 보관한다.
2. [RecoveryFiles::Save](../../../Editor/Source/Recovery/Private/RecoveryFiles.h)는 씬 저장에 성공한 뒤 메타데이터를 교체한다. Archive가 파일별 임시 쓰기와 교체를 담당한다. 두 파일은 함께 커밋되지 않으므로 두 번째 쓰기가 실패하면 새 씬과 이전 메타데이터가 남을 수 있다.
3. `RestoreSnapshot`은 편집 모드에서만 씬을 연다. 실패하면 복구 창과 파일을 유지한다. 성공하면 원래 경로로 문서를 채택한 뒤 `NotifyUntrackedChange`로 미저장 상태를 표시한다. 복원 성공 또는 명시적 폐기 시 복구 후보를 정리한다.

### 미저장 확인과 누락 리소스 복구

- [문서 전환](../../../Editor/Source/ImGui/Private/ImGuiManagerDocuments.cpp)의 `RequestAfterUnsavedCheck`는 프로젝트 전환과 앱 종료가 공유한다. 앱 종료는 설정 초안과 프리팹 종료 확인을 거친다. 프로젝트 허브와 최근 프로젝트 메뉴는 변경 없는 프리팹에서 메인 씬으로 복귀한 뒤 문서를 확인한다. 미저장 프리팹이나 복귀 실패가 있으면 요청을 취소한다. 세션 직접 호출은 프리팹 모드에서 거절한다. [EditorDocumentController](../../../Editor/Source/Document/Private/EditorDocumentController.cpp)가 리소스 확인 중 후속 작업을 하나만 보관한다. 이때 새 종료 요청, 독립 저장, 문서 교체 요청을 거절해도 기존 작업은 유지한다.
- 취소하거나 편집기로 돌아가면 대기 작업을 폐기한다. 리소스 폐기를 승인하면 남은 미저장 편집기가 없는지 다시 확인한 뒤 `ConfirmSceneDocuments`로 진행한다. 리소스 확인을 승인해도 씬 문서의 저장·폐기·취소 확인은 생략하지 않는다.
- [MissingResourceRecovery](../../../Editor/Source/ImGui/Private/MissingResourceRecovery.cpp)가 누락 항목과 복구 창을 관리한다. 일반 씬 열기 실패 시 기존 씬의 목록을 남긴다. 씬 교체 성공 시 기존 목록을 비우고 새 항목을 등록한다. 프로젝트나 모듈을 내리기 전에는 `NotifyBeforeSceneUnload`에서 이전 목록을 정리한다.

### 씬 전환과 에셋 이동의 차단 이유를 찾을 때

- [문서 전환](../../../Editor/Source/ImGui/Private/ImGuiManagerDocuments.cpp)의 `CanRequestSceneAction`이 PIE와 다른 문서 작업, 씬 로딩 상태를 검사한다. `RequestSceneAction`은 현재 씬 문서의 미저장 확인을 예약한다. 실행 시점에 편집 모드를 다시 검사하고 열기는 로더에 넘긴다. 생성·닫기는 성공한 뒤 복구 목록과 선택을 비우고 문서 상태를 갱신한다.
- [Draw](../../../Editor/Source/ImGui/Private/ImGuiManager.cpp)는 입력 조작이 끝난 프레임에 단축키를 처리한 뒤 `ProcessPendingDocumentActions`를 호출한다. 저장 결과를 컨트롤러에 알린 다음 대기 작업을 진행한다. 저장 실패 시 전환 여부는 [EditorDocumentController](../../../Editor/Source/Document/Private/EditorDocumentController.cpp)에서 확인한다.
- [에셋 참조 보호](../../../Editor/Source/ImGui/Private/ImGuiManagerAssets.cpp)의 `CanRepairAssetReferenceSource`는 열린 문서와 편집기가 보유한 경로를 검사한다. 이동은 `PrepareAssetFileChanges`가 첫 거절 사유를 반환한다. 미저장 씬에서 참조 여부를 직렬화로 확인할 수 없으면 이동을 막는다. 최근 씬 경로 갱신, 그래프 캐시 무효화와 엔티티 클립보드 정리는 이동이 확정된 뒤 실행한다.

### 패널을 등록하거나 리소스 편집기를 열 때

1. [ImGuiManagerPanels](../../../Editor/Source/ImGui/Private/ImGuiManagerPanels.cpp)의 `CreateDefaultPanels`에서 기본 패널, 닫힌 리소스 편집기, 플러그인 호스트, 플러그인 관리 패널 순으로 준비한다. `FindRegisteredPanel`은 등록 대기 목록도 검색하므로 첫 프레임 전에 같은 패널을 다시 만들지 않는다.
2. `RestoreWorkspace`는 도킹 레이아웃을 읽고 저장된 추가 콘텐츠 브라우저를 만든 뒤 패널별 상태를 복원한다. `CaptureWorkspace`는 패널 상태와 레이아웃을 기록한다. 종료 시 `ReleasePanels`가 대기 중인 패널과 활성 패널을 해제한 다음 플러그인 호스트를 비운다.
3. [ResourceEditorTarget](../../../Editor/Source/ImGui/Private/ResourceEditorTarget.cpp)은 직접 경로와 Resources 후보, 확장자 보완과 메시의 원본 모델, 등록 키 순으로 파일을 찾는다. 이미 방문한 키로 돌아오면 빈 경로를 반환한다.
4. [리소스 열기](../../../Editor/Source/ImGui/Private/ImGuiManagerResourceEditors.cpp)는 지원하는 편집기가 있을 때만 경로를 예약한다. [Draw](../../../Editor/Source/ImGui/Private/ImGuiManager.cpp)에서 `ApplyPendingPanelChanges` 후 활성 편집기를 다시 찾는다. 열린 탭은 포커스하고, 다른 리소스로 교체할 때는 미저장 확인을 거친다. 종료 검사에는 닫힌 편집기도 포함한다.

### PIE와 게임 모듈 교체 후 편집 씬을 복원할 때

두 경로는 [EditorSceneSnapshot](../../../Editor/Source/Document/Private/EditorSceneSnapshot.cpp)을 각각 소유한다. `Capture`는 JSON 작성과 엔티티 ID별 지형 사본 준비를 마친 뒤 기존 사본을 교체한다. `Restore`는 후보 씬을 생성하고 `OpenScene`이 성공한 뒤 지형 높이·스플랫과 미저장 상태를 적용하고 사본을 비운다. 실패한 경우 같은 사본으로 재시도할 수 있다.

- [PIEManager](../../../Editor/Source/PIE/Private/PIEManager.cpp)의 `StartPlay`에서 저장하고 `Stop`에서 복원한다. 실패하면 편집 모드로 전환하지 않는다. 종료용 `ForceStopForShutdown`은 사본을 폐기한다.
- [Application](../../../Editor/Source/Application/Private/Application.cpp)의 `PrepareSceneForModuleReload`는 실제 DLL 교체 전에 씬 경로와 프로젝트 루트, 미저장 여부까지 저장한다. 저장 실패 시 [ModuleHotReloadManager](../../../Editor/Source/HotReload/Private/ModuleHotReloadManager.cpp)는 기존 DLL을 유지한다.
- `ReleaseSceneForModuleUnload`에서 선택·Picking·패널·문서·렌더 큐가 가진 참조를 정리한다. 외부 참조가 남으면 언로드를 중단하고 다음 시도에 다시 검사한다. 새 DLL 로드 또는 씬 복원 실패 후에는 같은 프로젝트의 변경되지 않은 임시 문서에서만 복원한다. 임시 문서가 바뀌면 자동 덮어쓰기를 막는다.
- 플러그인 관리 패널의 수동 로드와 언로드는 Update에서 처리한다. PIE와 씬 로드 중에는 버튼을 비활성화한다. 프로젝트 전환 중 언로드가 거부되면 새 루트로 변경하지 않는다. 이때 이미 정리한 이전 씬·프로젝트 리소스를 자동 복원하지는 않는다.

[EditorHistoryCheck](../../../Editor/examples/EditorHistoryCheck.cpp)의 `SceneSnapshotRoundTrip`은 원본 씬 해제, 잘못된 재캡처, 지형 복원과 중복 복원 거부를 검사한다. DLL 교체와 PIE는 [실환경 점검표](../../Testing/EditorUXTestGuidelines.md)에서 확인한다.

### Runtime 생성 전 종료와 재시도

| 경로 | 정리 책임과 확인할 상태 |
| --- | --- |
| [Editor 허브](../../../Editor/Source/Application/Private/StartupProjectHub.cpp) 취소 | 허브가 자체 ImGui 컨텍스트, 렌더러와 창을 정리한다. `StartupLocalizationScope`가 시작할 때 생성한 로캘을 정리한다. Application이 SDL 비디오 참조를 반납하고 [main](../../../Editor/Source/Application/Private/Main.cpp)이 SDL을 종료한다. |
| Editor 로거 초기화 실패 | [Application](../../../Editor/Source/Application/Private/Application.cpp)이 스플래시를 닫고 이번 시작에서 생성된 설정 서비스와 SDL 비디오 참조를 해제한다. 이 시점에는 시작 허브가 세션을 생성하지 않으며 기존 세션도 건드리지 않는다. |
| Client 프로젝트 설정 읽기 실패 | [ClientGameRuntime](../../../Client/Source/Execution/Private/ClientGameRuntime.cpp)이 `Free`를 호출한다. 설정 파일을 읽으려고 이번에 생성한 ReflectionRegistry만 해제한다. |
| Client 프로젝트 로드 후 Runtime 생성 전 종료 | Client가 직접 생성한 설정과 Reflection을 해제한다. 다른 곳에서 생성한 인스턴스는 유지한다. 프로젝트 상태는 매번 초기화하므로 `Free`를 반복하거나 다른 프로젝트로 다시 시작할 수 있다. |
| Runtime 생성 도중 실패 | 호출 전의 루트와 서비스 상태를 확인한다. Client는 `Free`에서 시작용 인스턴스를 정리하고 Editor는 시작용 로캘 범위를 빠져나오면서 정리한다. |

[VirtualPathCheck](../../../Engine/examples/VirtualPathCheck.cpp)는 경로 복원 후 루트를 바꿔 명시 경로와 자동 탐색의 차이를 검사한다. [ClientStartupCheck](../../../Client/examples/ClientStartupCheck.cpp)는 비 Shipping 검사 구성에서 설정 파일이 없는 두 경로로 로드와 반복 해제, 기존 인스턴스 보존을 검사한다. 두 검사 모두 실제 Renderer 생성 실패를 유발하지 않는다. 디버거로 확인할 때 `RuntimeSettingsManager::Get()`은 객체를 만들 수 있으므로 `IsCreated()`를 사용한다.

## 유지보수 작업에서 먼저 볼 곳

- 활성 씬에서 엔티티가 생성·처리·삭제되는 흐름은 [Scene·Entity·System 코드 지도](SceneEntityCodeMap.md)에서 이어서 확인한다.
- 헤더 정리에서는 [Runtime 공개 헤더 의존성](RuntimeHeaderDependencies.md)의 직접 소비자와 PCH 경로를 함께 확인한다.
- 재생·정지·스텝 동작을 바꿀 때는 `Application::Run`의 PIE 분기와 `ClientGameRuntime::RunFrame`의 고정 스텝 루프를 대조한다.
- 업데이트 순서나 시간 배율을 바꿀 때는 `Runtime::Update`와 `SystemManager::Update`를 함께 읽고, 편집 `Presentation`과 PIE·Client 전체 갱신을 각각 확인한다.
- 날씨와 젖음의 내부 순서는 [SceneEnvironment.cpp](../../../Engine/Source/Render/Atmosphere/Private/SceneEnvironment.cpp)의 `UpdateSceneWeatherAndWetness`가 관리한다. 순서는 날씨 상태 → 지면 젖음 → 표면 젖음이다. 호출 여부와 시간 배율은 `Runtime::Update`에서 결정한다.
- 서비스 수명을 바꿀 때는 `Runtime::Initialize`의 실패 정리 경로와 Editor·Client의 `Free`를 함께 읽는다. 렌더러가 소유하는 RHI와 이를 참조하는 관리자의 생성·해제 순서를 확인한다.

## 검증 기준

사용자는 환경 갱신 호출을 정리한 뒤 테스트 전체 통과를 보고했다. 종료 순서 조사는 정적 소스 대조까지 수행했다. 향후 Runtime 변경을 검증할 때는 아래를 사용자 환경에서 실행한다.

- [Checks.cmake](../../../Engine/CMake/Checks.cmake)에 등록된 `InputManagerCheck`, `SceneArchiveCheck`, `ResourceHandleCheck`로 입력·저장·핸들 동작을 확인한다. `x64-debug` 구성 및 해당 타깃을 빌드한 뒤 `ctest --preset x64-debug -R '^(InputManagerCheck|SceneArchiveCheck|ResourceHandleCheck)$' --output-on-failure`로 실행한다. 세 검사는 호스트 프레임 전체를 확인하는 용도가 아니다.
- Editor에서 실시간 미리보기 끔/켬, PIE 재생, 일시정지 단일 스텝, Stop 후 편집 복원, 게임 모듈 로드 상태에서 종료를 확인한다. Client에서 시작 씬 로딩, 최소화·복원, 창 크기 변경, 정상 종료를 확인한다.
- 수명 변경 전에는 Editor 프로젝트 허브 취소, Client가 Runtime 생성 전에 실패하는 경로, 그리고 Runtime의 Renderer 생성 실패를 각각 확인한다. 정상 종료와 초기화 실패를 분리해 테스트하고, 미리 생성된 싱글톤과 `PlatformPath` 루트가 각 경로에서 어떻게 남는지 기록한다.
- 초기화 실패 정리, 렌더 실패 정리, 실환경 UI·GPU 및 시간 측정은 실제 대상 변경이 생겼을 때 결과를 각각 기록한다.
