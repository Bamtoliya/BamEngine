# 게임 API 사용 지도

게임에서 필요한 동작을 먼저 고른다. Game, Advanced, Extension은 [구조 개편 계획 4절](https://app.notion.com/p/43390b2f7c8f8123af64d1003819f7f0)의 사용 목적 구분이다. 현재 코드에서는 아래 헤더와 타입을 직접 사용한다.

## 엔티티 하나를 만들고 컴포넌트를 붙이려면

게임 모듈에서 [Scene.h](../../../Engine/Source/World/Scene/Public/Scene.h)와 사용할 컴포넌트 헤더를 포함한다. 다음 함수는 씬이 소유하는 엔티티를 만들고 나중에 생존 여부를 확인할 수 있는 약한 참조를 반환한다.

```cpp
#include "Scene.h"
#include "NameComponent.h"

Engine::Entity::WeakRef CreatePlayer(Engine::Scene& scene)
{
    auto& player = scene.CreateEntity();
    player.AddComponent<Engine::NameComponent>(L"Player");
    return player.GetWeakRef();
}
```

| 상황 | 사용할 API와 주의점 |
| --- | --- |
| 새 엔티티 생성 | `scene.CreateEntity()`가 IDComponent를 붙인다. 이름과 변환 등은 필요할 때 추가한다. |
| 컴포넌트 추가 | `entity.AddComponent<T>(args...)`는 새 컴포넌트를 생성한다. 같은 타입을 중복 추가하지 않는다. |
| 기존 값 읽기·수정 | `entity.GetComponent<T>()`는 참조를 반환한다. 존재가 불확실하면 소속 씬의 `scene.HasComponent<T>(entity)`를 먼저 확인한다. |
| 프레임을 넘겨 다시 접근 | `Engine::Entity::Resolve(ref)`가 반환한 포인터를 확인한다. 삭제에 성공하면 이전 약한 참조는 더 이상 해석되지 않는다. 저장 파일에서 대상을 찾을 때는 영속 ID와 `FindEntityById`를 쓴다. |
| 다수 엔티티 순회 | 시스템에서는 `scene.GetRegistry().view<...>()`로 필요한 조합을 순회하고 활성·일시정지 조건을 확인한다. |

[GameModule.cpp](../../../Projects/GameModule/Source/GameModule.cpp)의 `SpawnEffect`는 단일 엔티티 구성과 실패 시 삭제를 보여 준다. [BaselineChallengeSystem.cpp](../../../Projects/GameModule/Source/BaselineChallengeSystem.cpp)의 `CreateChallengeState`는 HUD 구성에 엔티티 API를 쓰고 씬별 상태는 레지스트리의 `ctx()`에 둔다.

약한 참조만 다룰 때는 `Entity.h`를 포함한다. `System.h`는 갱신 함수에 전달하는 Scene 포인터를 선언한다. `scene->GetRegistry()`처럼 씬 내부를 사용하는 구현 파일에서 `Scene.h`를 직접 포함한다. [World 헤더 선택 기준](RuntimeHeaderDependencies.md#world-헤더를-선택하는-기준)

**템플릿 정의 위치** — [Entity.h](../../../Engine/Source/World/Entity/Public/Entity.h)는 Scene을 전방 선언한다. Scene의 정의가 끝난 뒤 [Entity.inl](../../../Engine/Source/World/Entity/Public/Entity.inl)을 포함해야 게임 모듈의 타입으로도 함수를 생성할 수 있다. 호출부는 `Scene.h`를 포함한다. 컴포넌트 저장소는 [씬의 로컬 레지스트리](SceneEntityCodeMap.md) 하나다.

[SceneArchiveCheck](../../../Engine/examples/SceneArchiveCheck.cpp)의 `CheckEntityComponentAccess`는 생성한 ID, 이름 생성 인자, 레지스트리와의 참조 일치, 삭제 후 ID와 약한 참조의 무효화를 검사한다. [SDK 검사](RuntimeHeaderDependencies.md)는 소비자가 정의한 타입의 컴파일과 링크를 확인하는 용도다.

## 파일로 지정한 효과를 재생하려면

점프 효과를 만드는 [GameModule.cpp](../../../Projects/GameModule/Source/GameModule.cpp)의 `SpawnEffect`는 소유 스레드에서 파일을 불러온 뒤 실제 효과를 사용할 수 있을 때만 엔티티를 만든다.

| 목적 | 호출 | 실패 시 확인할 것 |
| --- | --- | --- |
| 이미 등록한 키로 찾기 | `manager.GetResourceHandle<T>(key)` | 등록 여부와 타입을 확인한다. 파일을 읽지 않는다. |
| 파일 경로 또는 URI로 불러오기 | `ResourceHandle<T> handle(manager.LoadFile(path))` | 파일과 로더, 실제 리소스 타입을 확인한다. 캐시에 같은 키가 있으면 파일을 읽기 전에 해당 슬롯을 반환할 수 있다. |
| 타입과 생성 인자를 직접 지정하기 | `manager.LoadResource<T>(...)` | [ResourceManager.inl](../../../Engine/Source/Resource/Public/ResourceManager.inl)의 키 결정, 캐시, 아카이브, 원본 생성 순서를 확인한다. |

다음은 이미 실행 중인 게임 모듈에서 효과를 가져오는 예다. `ResourceManager.h`와 `CompositeEffect.h`를 포함한다.

```cpp
Engine::ResourceHandle<Engine::CompositeEffect> LoadJumpEffect()
{
    constexpr auto path = L"Project://Effect/BaselineVerification_Hit.bamvfx.json";
    return Engine::ResourceHandle<Engine::CompositeEffect>(Engine::ResourceManager::Get().LoadFile(path));
}
```

1. `LoadFile`의 반환값인 `Handle`은 참조 수를 늘리지 않는다. [ResourceHandle.inl](../../../Engine/Source/Resource/Public/ResourceHandle.inl)에서 슬롯 세대와 타입을 검사하고 참조 획득에 성공하면 유효한 타입 핸들이 된다.
2. 호출자는 `auto effect = LoadJumpEffect();` 뒤에 `if (!effect.Get()) return;`으로 실패를 처리한다. 파일이 다른 타입으로 등록돼 있으면 효과 엔티티를 만들지 않는다.
3. 컴포넌트에 넘길 때는 `vfx.effectHandle = std::move(effect);`를 쓴다. 이후에는 컴포넌트가 가진 핸들을 사용한다. 포인터만 보관하면 핸들의 수명이 연장되지 않는다. [강제 삭제와 스레드 제약](ResourceLifetimeCodeMap.md)도 확인한다.

[ActionTimelineSystem.cpp](../../../Engine/Source/Animation/Timeline/Private/ActionTimelineSystem.cpp)의 사전 준비는 에셋을 읽는 동안 타입 핸들을 유지한다. 재생 시에는 알림마다 효과 타입을 확인한다. [ActionTimelinePlaybackCheck](../../../Engine/examples/ActionTimelinePlaybackCheck.cpp)의 `CheckCompositeNotifyResourceType`은 캐시에 등록된 타임라인과 정상 효과를 같은 프레임에 요청해 두 알림 중 정상 효과만 생성되는지 검사한다.

## 타임라인이 카메라를 돌려주지 않을 때

[ActionTimelineSystem.cpp](../../../Engine/Source/Animation/Timeline/Private/ActionTimelineSystem.cpp)에서 재생 중에는 `EvaluateCameraSequencerTracks`, 중단·종료·컴포넌트 제거 때는 `EndCameraOverride` 호출을 확인한다. [ActionTimelineCamera.cpp](../../../Engine/Source/Animation/Timeline/Private/ActionTimelineCamera.cpp)는 카메라별 원래 상태를 저장하고 컷·스플라인·시선 추적을 적용한다. 활성 카메라 트랙이 없는 구간으로 넘어갈 때도 여기서 복원한다.

[ActionTimelinePlaybackCheck](../../../Engine/examples/ActionTimelinePlaybackCheck.cpp)의 `CheckCameraCutTrackAndRestore`와 `CheckCameraSplinePathAndLookAt`에서 복원과 이동 경로를 각각 확인한다.

## 엔티티가 트리거에 들어오면 게임 코드를 실행하려면

| 할 일 | 진입점 | 누가 책임지는가 |
| --- | --- | --- |
| Game · 반응 작성 | [ScriptableEntity.h](../../../Engine/Source/World/Entity/Public/ScriptableEntity.h)의 `OnTriggerEnter` | 게임 코드가 상대 엔티티를 받아 처리한다. 자기 엔티티는 `GetEntityHandle()`로 얻는다. |
| Extension · 스크립트 등록 | [GameModule.cpp](../../../Projects/GameModule/Source/GameModule.cpp)의 `game.DoorTrigger` | 모듈이 로드될 때 ID와 팩토리를 등록하고 언로드할 때 같은 조합으로 해제한다. 이 예제의 팩토리는 기본 클래스만 생성한다. |
| Game · 엔티티에 연결 | [NativeScriptComponent.h](../../../Engine/Source/World/Entity/Public/NativeScriptComponent.h)의 `scriptTypeId` | 등록한 ID를 지정한다. C#과 Lua 파일 필드는 비워 둔다. |
| Advanced · 실행 조건 추적 | [NativeScriptSystem.cpp](../../../Engine/Source/World/System/Private/NativeScriptSystem.cpp)의 `FindRunnableScript → GetOrCreate` | 엔진이 씬·엔티티·컴포넌트 상태를 확인하고 인스턴스를 준비한다. |

### 가장 작은 반응 예제

[NativeScriptApiCheck.cpp](../../../Engine/examples/NativeScriptApiCheck.cpp)의 예제를 줄인 코드다. 이 헤더만으로 콜백을 작성할 수 있다. 아래 클래스 정의만으로 모듈 등록이나 물리 트리거 설정이 이루어지지는 않는다.

```cpp
#include "ScriptableEntity.h"

class TriggerScript final : public Engine::ScriptableEntity
{
public:
    void OnTriggerEnter(entt::entity other) override { lastTrigger = other; }
    entt::entity lastTrigger = entt::null;
};
```

씬의 멤버 함수를 호출하면 `Scene.h`를 직접 포함한다. `ScriptableEntity.h`는 `Scene`을 전방 선언한다. 기존에 이 헤더를 통해 Windows, 표준 라이브러리, 엔진 공통 타입을 가져오던 코드는 사용하는 선언의 헤더를 추가한다.

### 콜백이 오지 않을 때

1. 활성 씬인지, 씬이 일시정지됐는지, 엔티티가 유효한지 확인한다. Flag가 있으면 계층 비활성, Dead, Paused 상태도 확인한다. 스크립트 컴포넌트가 활성화돼 있어야 한다.
2. 바인딩은 C# 파일 → Lua 파일 → 등록 ID → 직접 지정한 `Bind<T>()` 팩토리 순으로 선택한다. 미등록 ID가 남아 있으면 직접 지정한 팩토리로 넘어가지 않는다.
3. [NativeScriptRegistry.cpp](../../../Engine/Source/World/Entity/Private/NativeScriptRegistry.cpp)의 `Register`는 빈 ID, 슬래시가 든 ID, 빈 팩토리, 중복 ID를 거부한다. `Create`는 인스턴스 슬롯을 만든다. 씬과 엔티티 연결 및 `OnCreate` 호출은 시스템이 담당한다.
4. `OnCreate`에서 바인딩이나 컴포넌트가 바뀌면 시스템은 기존 인스턴스로 실행을 이어가지 않는다. `OnDestroy`에서는 레지스트리 구조를 변경하지 않는다.

### 검사 범위

`NativeScriptApiCheck`는 직접 바인딩과 등록 ID 양쪽에서 컴포넌트 복사 시 실행 인스턴스가 공유되지 않는지 검사한다. 중복 등록 거부, 해제 후 기존 슬롯 비우기와 재생성 거부도 확인한다. 직접 호출하는 콜백 검사이므로 실제 물리 충돌, PIE 및 DLL 언로드는 별도 확인이 필요하다.

[SDK 단독 컴파일 절차](RuntimeHeaderDependencies.md)로 `ScriptableEntity.h`, `NativeScriptRegistry.h`, `NativeScriptComponent.h`를 각각 첫 헤더로 컴파일한다.
