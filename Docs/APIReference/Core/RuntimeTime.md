# Runtime / System / Time

[API 목차](../README.md) · [API 감사](../APIAudit.md)

- 기준 커밋: `770e3adb81e3a4e9ea692996df09942e74587f28` (2026-11-28 KST)
- API 안정성: **Internal / Preview** (문서 작성자 제안 등급, 엔진의 공식 호환성 보증 아님)
- 검증: 공개 선언 및 일부 구현/예제 정적 확인. 신규 빌드·실행 미수행. 코드 조각은 별도 명시가 없으면 컴파일 미검증.

## 호출 책임
게임 프로젝트는 이미 초기화된 Runtime의 시스템을 사용한다. Editor/Client 실행 루프가 `FixedUpdate(dt)`, `Update(dt, updateInput, phaseMask)`, `LateUpdate(dt)`, `Render(dt)`를 호출한다. 게임 코드에서 중복으로 실행하지 않는다.

구현부에서 `FixedUpdate`는 시스템 실행 뒤 `ConsumeFixedStepActions()`를 호출한다. `Update`는 선택적으로 입력을 갱신하고 오디오 및 CombatEffectService를 처리한다. hitstop은 이 경로의 시스템 dt에 적용되며 fixed/late dt까지 동일하게 스케일된다고 가정하면 안 된다. `LateUpdate`는 hierarchy flags를 갱신한다. `Render`는 BeginFrame → streamer → `Sumbit`(실제 철자) → Render → EndFrame 순서로 진행한다.

## 고정 틱 소비
`IsFixedUpdateReady()`는 성공하면 누적 시간에서 한 틱을 차감한다. PIE처럼 프레임당 실행 횟수를 제한할 때는 `TryConsumeFixedStep(int stepsRan, int maxSteps)`을 사용한다. 한도에 도달하면 누적 시간을 그대로 두고 false를 반환한다. 호출자는 성공할 때마다 고정 업데이트를 한 번 실행하고 횟수를 증가시킨다. 초과 시간 폐기는 별도로 처리한다.

## 프로젝트 물리 프로파일

`Config/Project.json`의 `Settings`에서 아래 선택 필드를 지정한다. 에디터는 프로젝트 설정을 로드한 뒤 PIE 시작 시 적용하고, Client는 초기화 완료 시 적용한다. 파일 수정 후에는 프로젝트를 다시 연다.

| 필드 | 범위 | ProjectSlime 비교 시작값 |
| --- | --- | --- |
| PhysicsFixedHz | 0 또는 10–1000 Hz | 120 |
| PhysicsMaxSubSteps | 1–64틱/프레임 | 8 |
| JoltCollisionSteps | 1–4회/틱 | 1 |
| JoltVelocityIterations | 1–32 | 10 |
| JoltPositionIterations | 1–32 | 2 |

주파수가 없거나 0이면 기존 PIE 2틱 제한과 Client 누적 처리, 기존 솔버 설정을 유지한다. 활성 프로파일의 범위를 벗어나면 시작에 실패한다. Jolt 반복 수는 Box2D와 독립적이다. 물리 틱의 dt는 두 물리 백엔드가 공유한다.

`PhysicsSystem::BeginProjectPhysics`는 기존 시간 간격과 물리 설정을 보관하고 누적 시간을 초기화한다. 한도 도달 후 `TimeManager::DiscardWholeFixedSteps()`는 완전한 초과 틱만 총 시간과 누적 시간에서 빼고 Update/LateUpdate에 전달할 dt를 반환한다. 일시정지와 단일 스텝은 기존 경로를 사용한다. PIE 종료 또는 Client 해제 시 `EndProjectPhysics`가 설정을 복원하고 누적 시간을 비운다.

검증은 동일 코스에서 주파수만 60/120으로 바꿔 진행한다. 정상 속도 30 FPS에서 평균 2/4틱, 120 Hz에서 144·240 FPS의 무틱 프레임 이후 입력 1회 소비, 8틱 초과 시 잔여 시간 1틱 미만을 확인한다. 이후 별도로 반복 수 12/4를 비교한다.

## 공개 함수
`TimeManager::GetDeltaTime()`, `GetTotalTime()`, `GetFixedStep()`, `GetFixedAccumulator()`, `GetFPS()`, `SetTargetFPS(uint32)`, `SetFixedStep(f32) -> bool`, `IsFixedUpdateReady()`.
`SystemManager::AddSystem<T>(...)`, `GetSystem<T>()`, `RemoveSystem<T>()`는 모듈/시스템 등록 지점에서 사용한다. 등록 순서, phaseMask, 시뮬레이션·렌더 제출 분리는 실제 등록부를 추가 검증해야 한다.

```cpp
#include "TimeManager.h"
float FrameSeconds() { return Engine::TimeManager::Get().GetDeltaTime(); }
```

## 문제점
`Timer`는 public 생성 팩토리가 보이지 않고 생성자가 private이다. 또한 `SetTargetFPS(0)`에서 0으로 나누고, `Update`는 한 호출당 최대 한 스텝만 소비한다. 범용 타이머로 문서화하기보다 계약을 먼저 개선할 필요가 있다(A03). TimeManager의 fixed step 소비는 실행 루프 담당이며 게임 코드에서 readiness를 임의 소비하지 않는다.

## 관련 소스
- [Runtime.h](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Engine/Source/Runtime/Public/Runtime.h) — `Engine/Source/Runtime/Public/Runtime.h`
- [SystemManager.h](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Engine/Source/World/System/Public/SystemManager.h) — `Engine/Source/World/System/Public/SystemManager.h`
- [TimeManager.h](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Engine/Source/Time/Public/TimeManager.h) — `Engine/Source/Time/Public/TimeManager.h`
- [Timer.h](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Engine/Source/Time/Public/Timer.h) — `Engine/Source/Time/Public/Timer.h`
- [Runtime.cpp](https://github.com/Bamtoliya/BamEngine/blob/770e3adb81e3a4e9ea692996df09942e74587f28/Engine/Source/Runtime/Private/Runtime.cpp) — `Engine/Source/Runtime/Private/Runtime.cpp`

## 검증 및 참고 예제
- 이번 조사에서 이 API에 직접 대응하는 테스트를 확인하지 못함.
