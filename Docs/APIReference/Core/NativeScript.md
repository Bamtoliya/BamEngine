# Native Script

[API 목차](../README.md) · [API 감사](../APIAudit.md)

- 기준 커밋: `770e3adb81e3a4e9ea692996df09942e74587f28` (2026-11-28 KST)
- API 안정성: **Preview** (문서 작성자 제안 등급, 엔진의 공식 호환성 보증 아님)
- 검증: 공개 선언 및 일부 구현/예제 정적 확인. 신규 빌드·실행 미수행. 코드 조각은 별도 명시가 없으면 컴파일 미검증.

## 스크립트 수명
`ScriptableEntity`의 `OnCreate`, `OnDestroy`, `OnUpdate(float dt)`, `OnTriggerEnter/Stay/Exit(entt::entity other)`를 override한다. `GetScene()`과 `GetEntityHandle()`로 컨텍스트를 얻는다. `NativeScriptComponent::Bind<T>()`는 T 생성 factory를 저장하며 즉시 인스턴스가 생성된다고 가정하지 않는다.

```cpp
#include "NativeScriptComponent.h"
#include "Scene.h"
#include "TransformComponent.h"
class Spin final : public Engine::ScriptableEntity {
public:
    void OnUpdate(float dt) override {
        auto* scene = GetScene();
        if (!scene) return;
        auto& world = scene->GetRegistry();
        if (auto* t = world.try_get<Engine::TransformComponent>(GetEntityHandle()))
            (void)t->RotateLocal({0.f, 1.f, 0.f}, 90.f * dt);
    }
};
void Attach(Engine::Entity& entity) {
    auto& ns = entity.AddComponent<Engine::NativeScriptComponent>();
    ns.Bind<Spin>();
}
```
이 코드는 기존 컴포넌트가 없는 엔티티를 가정한다. 실제 script 실행 시스템 및 include/link 조건을 모듈 프로젝트에서 검증해야 한다.

## 지원 언어
### Lua 파일 실행

Native Script의 **Lua Script File**에서 프로젝트 `.lua` 파일을 선택한다. Lua 파일이 지정되면 해당 파일이 실행되며, 필드를 비우면 C++ 타입 바인딩으로 돌아간다. Lua 전역 함수 `OnCreate()`, `OnUpdate(dt)`, `OnTriggerEnter(other)`, `OnTriggerStay(other)`, `OnTriggerExit(other)`, `OnDestroy()`는 선택적으로 구현한다. 각 인스턴스는 독립 상태를 사용하며 `Log(message)`로 실행을 확인한다. 콜백 오류 이후 해당 인스턴스의 Lua 실행은 중단된다.

Lua 전역 `Fields` 테이블은 필드 이름과 `type`을 선언한다. 현재 지원 타입은 `float`와 `entity`다. `label`에는 선택적으로 프로젝트 로캘 키를 지정하고, `float`에는 `default`를 지정할 수 있다. Inspector에서 수정한 값은 파일 URI별로 씬에 저장된다. `OnCreate`에서 `Settings.필드명`으로 값을 읽는다. 씬 엔티티 ID는 실행 시작 시 엔티티 핸들로 해석하며, 대상이 없으면 `nil`이다. Lua 배포 검증은 후속 단계다.

### C# 어셈블리 실행

Windows x64 CMake 구성에서 .NET SDK 호스트 팩이 감지되면 `nethost.dll`을 Engine 옆에 배치한다. **C# Script Assembly**에서 프로젝트 에셋의 DLL을 지정한다. DLL 옆에 같은 이름의 `.runtimeconfig.json`이 필요하다. 첫 예제는 어셈블리당 `BamEngine.Managed.ScriptEntry.Dispatch` 하나를 사용하고 엔티티마다 관리 인스턴스를 생성한다. 여러 바인딩이 지정된 경우 C#, Lua, C++ 순으로 하나를 실행한다.

샘플 프로젝트는 .NET 10으로 빌드한다. C# 샘플의 `[ScriptProperty]` 필드에서 이름, 표시 이름과 기본값을 읽는다. 지원 타입은 `float`와 엔티티 참조용 `uint?`다. Inspector는 파일 URI별 편집값을 씬에 저장하고 첫 콜백 전에 관리 인스턴스에 적용한다. 관리 어셈블리는 Inspector에서도 현재 Editor 프로세스에 로드되므로 DLL을 다시 빌드할 때는 Editor를 닫고 빌드한 뒤 다시 연다. 어셈블리 Hot Reload와 Client 패키징은 이후 단계다.

### C++ 타입 등록

`NativeScriptRegistry::Register`에 설정 팩토리를 전달하면 Inspector의 Settings가 모듈 설정 타입의 `PROPERTY`로 구성된다. 엔티티마다 스크립트 ID별 ReflectionArchive 데이터를 보관한다. 모듈이 없는 동안에도 저장 데이터는 유지된다. 외부 TestModule의 `test.TriggerProbe`는 `TriggerProbeSettings`의 `logValue`와 `target`을 노출하고 `OnCreate`에서 `ReadSettings`로 읽는다. 표시 이름은 Test 프로젝트의 로캘 CSV에서 가져온다.

Inspector는 등록된 ID를 표시하며 등록이 누락된 기존 ID도 유지한다. 파일 바인딩과 타입 ID가 비어 있으면 기존 `Bind<T>()` 경로를 사용한다.

게임 모듈은 `OnLoad`에서 팩토리를 등록하고 `OnUnload`에서 같은 ID와 팩토리로 해제한다. 해제 시 등록 경로에서 생성한 인스턴스가 정리된다. `engine.TriggerProbe`는 게임 모듈 없이 선택할 수 있는 내장 확인용 타입이며, 진입 이벤트를 콘솔에 기록한다.

## 실행과 종료

Editor PIE와 Client의 Gameplay 단계에서 `NativeScriptSystem`이 활성 스크립트를 생성하고 `OnUpdate(dt)`를 호출한다. 물리 트리거도 같은 생성 경로를 사용하므로 트리거가 첫 Update보다 먼저 도착할 수 있다. 일시정지와 비활성 상태에서는 콜백을 건너뛴다. 시작한 인스턴스는 컴포넌트·엔티티 제거, 씬 정리, 실행 타입 교체 또는 팩토리 해제 시 `OnDestroy()`를 한 번 호출한다. 제거 처리 중에는 콜백에서 엔티티나 컴포넌트의 생성·삭제를 피한다. 고정 물리 제어가 필요하면 시스템에서 처리한다.

Lua와 C#에는 생명주기, 설정값, 엔티티 참조, 로그 경로가 연결되어 있다. Transform 등 엔진 기능 호출을 위한 언어별 바인딩은 후속 범위다.

## 관련 소스
- [ScriptableEntity.h](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Engine/Source/World/Entity/Public/ScriptableEntity.h) — `Engine/Source/World/Entity/Public/ScriptableEntity.h`
- [NativeScriptComponent.h](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Engine/Source/World/Entity/Public/NativeScriptComponent.h) — `Engine/Source/World/Entity/Public/NativeScriptComponent.h`
- [Scene.h](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Engine/Source/World/Scene/Public/Scene.h) — `Engine/Source/World/Scene/Public/Scene.h`

## 검증 및 참고 예제
- 외부 Test 프로젝트의 `Main` 씬에서 C++ 트리거 로그, Reflection 설정 Hot Reload, Lua 설정 복원·실행 로그, C# 어셈블리 선택, 첫 PIE Stop의 단일 `OnDestroy` 호출을 사용자가 확인했다.
- C# 설정의 독립 재열기, Lua BamPak 실행과 C# Client 배포는 별도 검증이 필요하다. `AssetReferenceCheck`에 Lua 파일 의존성 수집 검사가 있다. [Client 패키징](../../UserGuide/BuildAndPackaging.md)
