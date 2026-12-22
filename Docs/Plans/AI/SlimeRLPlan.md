# ProjectSlime 강화학습 계획 (AI가 첫 코스를 클리어하게 하기)

2026-11-30 작성. 목표는 사용자가 만든 SlimeGame의 첫 코스(`SlimeFirstStage`)를 학습된 정책이 시작점부터 골까지 클리어하는 것이다. 이 문서는 계획이며 구현·학습·측정은 하지 않았다. 관련 문서: [ProjectSlimeStageDevelopmentPlan.md](../../ProjectSlimeStageDevelopmentPlan.md), [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md) P2-C, [RL API](../../APIReference/Simulation/RL.md).

## 1. 현재 상태

사실의 출처를 구분한다. "코드 확인"은 이 문서를 쓰며 소스를 읽은 것이고, "사용자 보고"는 실행 확인을 사용자가 알려 준 것이다.

| 영역 | 상태 | 출처 |
|---|---|---|
| RL 공통 인터페이스 | `IRLEnvironment`(`Reset`, `Step`, 관측·행동 공간), `RLAction`(이산/연속 중 하나), `RLSpace`(Discrete 또는 Box 중 하나) | 코드 확인 |
| 환경 | `CartPoleEnvironment`, `SceneRLEnvironment`(구체 하나가 힘으로 목표·웨이포인트 이동, 커리큘럼, 최고 에피소드 스냅샷), `VectorizedRLEnvironment` | 코드 확인 |
| 통신 | `RLServer`(TCP 9999, 개행 구분 JSON: `get_spaces`, `reset`, `step`, `close`, `VEC_*`), Python 어댑터 `Tools/RL/bam_gym_env.py`, `Client --rl` | 코드 확인 |
| 학습 실적 | 문서에는 "과거 2개 에피소드 관찰"만 있다. 수렴한 학습과 처리량 측정 기록 없음 | 문서 확인 |
| `RLSimulationCheck` | 이전에 실패(5초)로 기록되었으나 2026-11-30 사용자가 확인 완료를 보고했다 | 사용자 보고 |
| Slime 게임 | `ProjectSlimeModule` 약 6,600줄. `SlimeMovementSystem`이 이동, 접촉 상태(공중·지면·벽·천장), 점프 충전, 새총 조준, 스윙, 분열·합체를 처리 | 코드 확인 |
| 체크포인트·낙사 복귀 | 완성되어 있다 | 사용자 보고 |
| 골 트리거 | 목표에 트리거를 붙여 특정 동작이 발생하는 것까지 검증했다. **클리어 판정(상태·결과 화면)은 아직 없다** | 사용자 보고 |
| Slime 입력 | `InputManager`에서 직접 읽는다. 물리 처리 쪽(`OnFixedUpdate` → `HandlePlayerInputAndMovement`)이 쓰는 입력: W·A·S·D, LCtrl(미끄러짐·천장·낮은 단차), LShift(고탄력), V(구르기), Space(점프 충전), 마우스 왼쪽 + 마우스 이동(새총 당김), G(스윙), C(내려찍기), X(대시), Q(분열). 그 외 R(복귀), F5~F8, 숫자 1~6(프리셋), Tab·방향키·마우스(카메라, `OnUpdate`). 입력을 읽는 줄이 `SlimeMovementSystem.cpp`에 약 60개다 | 코드 확인(2026-11-30 조사, 모든 호출부를 읽지는 않음) |
| `InputManager` | 매 프레임 `Update()`가 `SDL_GetKeyboardState`·`SDL_GetMouseState`·상대 마우스 이동을 직접 읽어 키·버튼 상태를 덮어쓴다. 합성(가상) 입력 경로가 **없다**. `ProcessEvent`는 눌림·뗌 이벤트만 쌓고 상태 값은 매 프레임 SDL 값으로 대체된다. 새총 조준은 `HasRelativeMouseCapture(Gameplay)`가 참이어야 하는데, 이는 실제 SDL 창의 키보드 포커스와 상대 마우스 모드를 요구한다 | 코드 확인(`InputManager.cpp` 148~265, 268~275행, `SlimeMovementSystem.cpp` 2539~2540행) |
| `Client --rl` | 엔진을 초기화하지 않고 `CartPoleEnvironment` 하나만 `RLServer`에 넣는다. Slime 환경은 이 경로로 서버에 올릴 수 없다 | 코드 확인(`Client/Source/Main.cpp` 416~440행) |
| `SceneRLEnvironment` 구동 | 엔진 매니저 초기화 없이 `Scene::Create`와 `PhysicsSystem::Create`만으로 동작하고 `PhysicsSystem::OnFixedUpdate`만 호출한다. CTest(`RLSimulationCheck`)가 이 방식으로 돈다 | 코드 확인(실행 기록은 사용자 보고) |

## 2. 목표까지의 간격

1. **Slime 환경이 없다.** `SceneRLEnvironment`는 자체 장면을 만들고 `PhysicsSystem`만 갱신한다. Slime의 이동 시스템과 코스 씬은 이 경로에 연결되어 있지 않다.
2. **에이전트 입력 경로가 없다.** Slime은 장치 입력을 직접 읽고, `InputManager`는 SDL 상태를 매 프레임 읽어 덮어쓴다. 가상 입력 경로를 새로 만들어야 한다(9절).
3. **행동 공간이 복합이다.** 이동 축, 점프 충전·방출, 마우스로 당기는 새총 조준, 스윙 부착, 분열이 섞여 있다. 현재 `RLSpace`는 이산 하나 또는 연속 하나만 표현한다.
4. **헤드리스 실행은 부분적으로만 확인했다.** 물리 처리와 입력 처리는 `OnFixedUpdate`에 있고 카메라·시각 갱신·복귀 단축키는 `OnUpdate`에 있다. 렌더러·창 없이 `OnFixedUpdate`만 호출해 돌릴 수 있는지는 실행으로 확인하지 못했다(9절).
5. **에피소드 정의가 없다.** 클리어 판정, 보상, 종료·절단 규칙이 정해지지 않았다.
6. **학습 파이프라인 실증이 없다.** 학습 라이브러리 설치, 처리량, 재현성(같은 seed·같은 행동 열이 같은 궤적을 내는지)을 확인하지 않았다. 문서의 남은 항목에도 seed=0 재현이 있다.

## 3. 설계 결정 (진행 전에 정한다)

### 3.1 입력 주입 방식

| 방식 | 내용 | 장점 | 제약 |
|---|---|---|---|
| A. `InputManager`에 가상 입력 계층 추가 | `Update()`가 SDL 대신 가상 키·마우스 버튼·마우스 이동·휠 값을 쓰는 모드와, 상대 마우스 캡처·게임플레이 입력 활성 플래그를 가상으로 켜는 방법을 추가한다. 게임 코드는 바꾸지 않는다 | 게임 코드 변경이 없고 플레이와 학습이 같은 코드 경로를 쓴다. 변경은 엔진의 `InputManager` 한 곳이다 | **합성 입력 경로가 지금은 없어 새로 만들어야 한다**(위 표). 에디터·Client의 일반 입력 경로를 건드리므로 평소 입력 동작이 달라지지 않는지 확인이 필요하다. 마우스 이동이 새총 당김에 직접 쓰이므로 행동에 마우스 이동량이 들어간다 |
| B. 게임 쪽에 입력 추상(예: `SlimeIntent`) 도입 | 시스템이 의도 구조체(이동 벡터, 점프 충전, 조준 벡터 등)를 읽는다. 플레이는 장치→의도, 학습은 에이전트→의도 | 행동 공간과 일치하고 결정론에 유리하다. 새총 조준의 창 포커스 의존을 없앨 수 있다 | 입력을 읽는 약 60줄을 모두 고쳐야 한다. 사용자 코드 변경이 크다 |

권장: **A로 시작한다.** 2026-11-30 조사로 `InputManager`에 합성 입력 경로가 없음을 확인했으므로, A는 엔진에 가상 입력 계층을 새로 만드는 작업이다. 그래도 B(게임 코드 약 60줄 수정)보다 변경 범위가 작고 한 곳에 모인다. A로 새총 조준(`HasRelativeMouseCapture` 의존)까지 재현되지 않으면 그 부분만 B식으로 분리한다.

### 3.2 행동 공간

- **원시 입력:** 이동 2축(연속 또는 8방향), 버튼(Space, 마우스 왼쪽, G, C, X, Q, LCtrl, LShift, V), 마우스 이동량 2축(새총 당김). 학습 난도가 높다.
- **묶인 행동:** "각도 θ·충전 비율 c로 점프", "새총을 방향 d로 당겼다 놓기"처럼 여러 프레임을 묶는다. 탐색은 쉬워지지만 구현량이 늘고 행동을 설계하는 판단이 들어간다.
- 권장: 1차는 이동 + 점프 충전/방출만 있는 구간(시작 점프)을 원시 입력으로 학습하고, 새총·스윙 구간에서 묶인 행동 도입 여부를 결정한다.
- 엔진 변경: 복합 행동을 표현하려면 `RLSpace`에 다중 이산 또는 혼합 형태가 필요하다. 연속 Box 하나로 인코딩(예: 값 > 0.5이면 버튼)하는 임시 방법은 엔진 변경 없이 가능하다.

### 3.3 관측과 보상(초안)

- **관측:** 위치, 속도, 접촉 상태(공중·지면·벽·천장), 동작 상태, 점프 충전 비율, 새총 당김 벡터, 스윙 앵커 상대 위치(있을 때), 현재 체크포인트 번호, 다음 목표까지의 상대 벡터와 코스 진행 거리, 주변 레이 거리(8~16방향), 낙사 한계까지 높이.
- **보상:** 코스를 따라 앞으로 나아간 진행량(체크포인트·`SwingAnchor_*`·골을 잇는 기준 경로), 체크포인트 도달, 골 도달(큰 값), 낙사 벌점, 스텝 벌점. 정지·제자리 점프는 보상하지 않는다.
- **종료:** 골 도달은 `Terminated`, 최대 스텝은 `Truncated`. 낙사는 학습에서는 벌점과 함께 에피소드 종료로 시작하고(게임의 체크포인트 복귀는 플레이 전용), 체크포인트 복귀로 이어 학습하는 방식은 이후에 검토한다.
- 모든 가중치는 시작값이며 학습 결과로 조정한다.

## 4. 단계

각 단계는 이전 단계의 검증 결과가 있어야 진행한다. 빌드와 실행은 사용자가 한다.

### 단계 0. 게임 선행 항목 마무리
- 클리어 판정을 연결한다(골 트리거 → 한 번만 발동하는 클리어 상태). 계획서 P0-3과 같은 범위다. 체크포인트·낙사 복귀는 완성되어 있다(사용자 보고).
- 완료 기준: 사람이 PIE에서 첫 코스를 시작부터 끝까지 클리어하고 클리어 상태가 한 번만 발동한다. 이 클리어에 걸린 시간을 사람 기준값으로 기록한다.

### 단계 1. 학습 파이프라인 실증
- 대상: `CartPole`과 `SceneRLEnvironment`. Python에서 PPO 계열로 끝까지 학습한다. 학습 라이브러리의 설치 여부는 확인하지 않았다.
- 측정: 스텝/초(환경 1개, `VectorizedRLEnvironment` 4·8개), 같은 seed·같은 행동 열의 궤적 일치 여부, reset 반복 시 메모리 변화.
- 완료 기준: CartPole이 수렴하고 `SceneRLEnvironment`에서 성공률이 오르며, 재현성 시험 결과와 처리량이 문서에 기록된다. 재현이 안 되면 단계 2 전에 원인(물리 비결정성, 난수)을 정리한다.

### 단계 2. `SlimeEnvironment`
- 입력 주입 방식(3.1)과 헤드리스 실행 가능 여부(2-4)는 2026-11-30에 코드를 읽어 정리했다(9절). 남은 확인은 실행으로 한다.
- `IRLEnvironment` 구현: 코스 씬 로드, `SlimeMovementSystem`과 물리 갱신, 관측·행동·보상, `Reset(seed)`로 시작 위치 복원(체크포인트·상태 초기화 포함).
- 시각 갱신(변형·눈·그림자·궤적)을 학습 모드에서 끌 수 있는지 확인한다.
- 완료 기준: 헤드리스로 reset·step을 수천 번 반복해도 상태가 섞이지 않는다. 같은 seed와 행동 열이 같은 궤적을 낸다. 사람의 시연 입력을 재생하면 환경이 같은 구간을 통과한다(환경이 게임과 일치한다는 근거).

### 단계 3. 구간별 학습
- 코스를 구간으로 나눠 앞에서부터 학습한다: 시작 점프 → 벽타기 → 천장 이동 → 체크포인트 → 스윙 → 새총 도착. 구간마다 시작 위치를 고정하는 커리큘럼(`SceneRLEnvironment`의 웨이포인트·커리큘럼 설정과 유사)을 쓴다.
- 탐색이 막히면 순서대로 시도한다: 보상 조정 → 묶인 행동 도입 → 사람 시연으로 시작점·초기 정책 제공(모방학습).
- 구간 성공률을 기록하고, 구간을 이어 붙여 처음부터 골까지의 성공률을 측정한다.
- 완료 기준: 정한 시드 N개(예: 20개)에서 시작부터 골까지 성공률을 측정해 기록한다. 목표 성공률은 단계 2 결과를 본 뒤 정한다.

### 단계 4. 재생과 통합
- 학습된 정책을 게임에서 재생한다: Python 연결 방식(서버로 행동을 받음) 또는 ONNX Runtime 추론(엔진 15절 F). 어느 쪽이 필요한지는 단계 3 이후 정한다.
- 완료 기준: 에디터 또는 Client에서 AI가 첫 코스를 클리어하는 장면을 확인한다.

## 5. 위험과 불확실성

- **탐색이 희소하다.** 벽타기·천장·스윙·새총을 연속하는 코스를 처음부터 하나의 보상으로 학습하는 것은 실패할 가능성이 크다. 일반론이며 이 게임에서 확인하지 않았다. 구간 분할과 묶인 행동·시연이 이를 줄이기 위한 장치다.
- **물리 비결정성.** 같은 입력이 같은 결과를 내지 않으면 재현 시험과 시연 재생이 어렵다. 단계 1에서 먼저 확인한다.
- **게임 코드 수정 범위.** 방식 B를 택하면 `SlimeMovementSystem`의 입력 읽기 약 60줄을 건드린다. 학습용 변경이 플레이 동작을 바꾸지 않았는지 사람 플레이로 회귀 확인해야 한다.
- **학습 시간.** 처리량(스텝/초)이 낮으면 현실적이지 않다. 단계 1의 측정으로 판단한다.
- **환경 불일치.** 학습 환경이 실제 게임과 다르면 학습된 정책이 게임에서 동작하지 않는다. 시연 재생 시험(단계 2)으로 막는다.

## 6. 범위 밖

- 영상(픽셀) 관측, 멀티플레이어, 분열·합체 퍼즐(P1-1)과 두 번째 코스는 첫 코스 클리어 이후로 한다.
- 새 렌더링·물리 엔진 기능은 학습에 필요하다고 확인될 때만 만든다.

## 7. 기록 방식

- 단계마다 실행 결과(성공률, 스텝/초, 시드, 빌드 구성, 정책 파일 이름)를 `ImplementationLog.md`에 날짜와 함께 남긴다. 실행하지 않은 항목은 미검증으로 적는다.
- 학습 결과 파일과 로그는 `Saved/` 아래에 두고(`Saved/PerfCaptures`처럼 저장소에 올리지 않는다) 문서에는 요약만 적는다.

## 8. 진행 상태

| 단계 | 상태 |
|---|---|
| 0. 클리어 판정 | 미착수 (트리거 동작 검증됨) |
| 1. 파이프라인 실증 | 미착수 |
| 2. `SlimeEnvironment` | 진행 중. 9.3의 1번(가상 입력 계층)은 빌드·`InputManagerCheck` 통과(사용자 보고). 2번(시연 기록·재생 도구) 코드 반영, 빌드·PIE 실행 미확인. 3~5번 미착수 |
| 3. 구간별 학습 | 미착수 |
| 4. 재생·통합 | 미착수 |

## 9. 단계 2 선행 조사 결과 (2026-11-30, 코드 읽기, 실행 없음)

### 9.1 확인한 사실

- **입력 읽기 위치.** 이동·점프·새총·스윙·내려찍기·대시·분열은 `SlimeMovementSystem::OnFixedUpdate` 안의 `HandlePlayerInputAndMovement`(1447행 호출, 2352행 정의)에서 읽는다. 카메라 회전·시각 갱신·복귀 단축키는 `OnUpdate`(1488행)에서 처리한다. 물리 스텝마다 입력이 한 번 읽히므로 에이전트의 행동은 스텝 단위로 고정하기 쉽다.
- **이동 방향은 카메라 의존이다.** `ComputeCameraRelativeMoveDir`(4414행)은 `IsMainCamera`인 카메라의 yaw로 W·A·S·D를 월드 방향으로 바꾼다. 환경이 카메라를 고정하면 행동의 월드 방향이 결정적이다. 카메라가 없으면 월드 +z가 앞이다.
- **새총 조준은 창에 묶여 있다.** `canAim`(2539행)이 `IsGameplayInputEnabled()`와 `HasRelativeMouseCapture(Gameplay)`를 요구하고, 후자는 SDL 창의 키보드 포커스와 상대 마우스 모드를 확인한다(`InputManager.cpp` 268~275행). 가상 입력 계층은 이 두 값도 가상으로 켜야 한다.
- **`InputManager`에는 합성 입력 경로가 없다.** `Update()`가 SDL 키보드·마우스 상태로 매 프레임 덮어쓴다(148~265행). SDL 이벤트를 밀어 넣어도 눌림 상태가 유지되지 않는다.
- **`--rl` 서버는 CartPole만 올린다.** 엔진을 초기화하지 않으므로 Slime 환경을 올리려면 별도 실행 경로가 필요하다.
- **시스템은 게임 모듈에 있다.** `SlimeMovementSystem`은 모듈 `OnLoad`에서 `SystemManager`에 등록된다(`ProjectSlimeModule.cpp`). `SceneRLEnvironment`는 엔진 안에 있으므로 Slime 환경은 엔진에 둘 수 없고 게임 모듈에 두거나 모듈 DLL을 로드하는 헤드리스 호스트에서 시스템을 생성해야 한다.
- **`SceneRLEnvironment`의 구동 방식은 선례가 된다.** `Scene::Create`, `PhysicsSystem::Create`, `OnFixedUpdate` 직접 호출만으로 돈다. Slime도 같은 방식으로 `SlimeMovementSystem::OnFixedUpdate`를 직접 호출하는 구성이 가능한지가 핵심이다.

### 9.2 확인하지 못한 것

- `SlimeMovementSystem`이 `OnFixedUpdate` 안에서 렌더러·오디오·메시 자원에 의존하는지(메시·재질 리소스 생성이 RHI를 요구할 수 있다). 사운드 재생 함수 `PlaySlimeSfx`와 `StaticMeshRendererComponent` 사용이 보이지만 헤드리스에서 실패하는지는 확인하지 못했다.
- 코스 씬(`SlimeFirstStage.bamscene.json`)을 렌더러 없이 로드할 수 있는지, 로드에 필요한 매니저(`ResourceManager`, 리플렉션 등록, 컴포넌트 등록)의 최소 집합.
- `PhysicsSystem` 외에 `TransformSystem` 등 다른 시스템을 어떤 순서로 호출해야 월드 행렬·트리거가 갱신되는지(`ClientGameRuntime::InitializeSystems()`의 등록 순서가 기준).
- 체크포인트·낙사 복귀 로직이 어느 시스템에 있는지와 `Reset(seed)`에서 이를 초기화하는 방법.
- 게임 모듈 DLL을 헤드리스 호스트가 로드하는 경로(`LoadGameModule`)가 렌더러 없이 동작하는지.
- 같은 입력이 같은 궤적을 내는지(결정성).

### 9.3 단계 2 작업 순서 (확정안)

1. 엔진 `InputManager`에 가상 입력 계층을 추가한다: 가상 키·마우스 버튼·마우스 이동량·휠, 게임플레이 입력 활성과 상대 마우스 캡처를 가상으로 지정, 켜면 `Update()`가 SDL을 읽지 않는다. 기본은 꺼짐이며 에디터·Client의 기존 입력 동작은 바뀌지 않아야 한다. 가상 입력으로 키 눌림·눌림 시작·뗌(`IsKeyButtonDown/Up/Pressed`)이 같은 규칙으로 계산되는지 검사 예제를 만든다.
2. 가상 입력으로 사람 시연을 재생하는 작은 도구를 만들어, `SlimeMovementSystem`이 에디터 PIE와 같은 결과를 내는지 PIE에서 확인한다(사용자 실행).
3. 렌더러 없는 호스트에서 코스 씬과 `SlimeMovementSystem::OnFixedUpdate` 구동 가능 여부를 확인한다. 실패하는 의존(오디오·메시)은 헤드리스에서 건너뛰는 설정을 둔다.
4. `SlimeEnvironment`(게임 모듈 또는 호스트)에서 `IRLEnvironment`를 구현하고 `RLServer`에 올린다. 서버 실행 경로는 `--rl`을 환경 선택이 가능하게 확장한다.
5. 같은 seed·행동 열의 궤적 일치, reset 반복의 누수, 처리량을 측정해 기록한다.

위 1~3의 결과에 따라 B 전환이 필요하면 이 절을 갱신한다.

### 9.4 진행 기록

- **2026-11-30, 9.3의 1번 코드 반영(빌드·실행 미확인).** `InputManager`에 가상 입력 계층을 추가했다. 기본은 꺼짐이다.
  - API: `SetVirtualInputEnabled`, `SetVirtualKey`, `SetVirtualMouseButton`, `AddVirtualMouseDelta`, `AddVirtualMouseScroll`, `SetVirtualGameplayInput`, `ClearVirtualInput`, `IsVirtualInputEnabled`.
  - 켜면 `Update()`가 SDL 키보드·마우스·게임패드를 읽지 않고(`UpdateVirtual`) 가상 값만 쓴다. 눌림·뗌은 `Update()` 호출 사이의 변화로 계산하고 실제 장치 이벤트는 무시한다. `SetRelativeMouseCapture`와 `HasRelativeMouseCapture`는 창 없이 문맥만 기록하며 게임플레이 입력이 꺼져 있으면 거부한다(실제 캡처와 같은 규칙). 새총 조준의 `canAim` 조건(`SlimeMovementSystem.cpp:2539`)이 이 경로로 충족된다.
  - 한계: `Update()` 사이에 눌렀다 뗀 입력은 보이지 않는다(`shortcut` 주석). 한 번 누름이 필요하면 다음 `Update()`까지 누른 채로 둔다. 게임패드 입력은 가상 모드에서 읽지 않는다.
  - 검사: `Engine/examples/InputManagerCheck.cpp`에 반환 코드 28~42로 추가했다(켜기 직후 상태, 눌림 시작·유지·뗌, 마우스 이동량·휠, 장치 이벤트 격리, 캡처 규칙, 끌 때 상태 비움). 빌드와 실행은 하지 않았다.
- 변경 파일: `Engine/Source/Input/Public/InputManager.h`, `Engine/Source/Input/Private/InputManager.cpp`, `Engine/examples/InputManagerCheck.cpp`.
- 다음: 사용자가 `InputManagerCheck`를 실행해 통과를 확인한다. 이후 9.3의 2번(가상 입력으로 사람 시연 재생)과 3번(헤드리스 구동 확인)으로 간다.
- **2026-11-30, 1번 검증(사용자 보고).** 빌드 성공, 모든 테스트 통과(`InputManagerCheck` 포함), 에디터 입력은 평소와 같다.
- **2026-11-30, 9.3의 2번 코드 반영(빌드·PIE 실행 미확인).** 게임 프로젝트(`BamEngineProjects/ProjectSlime`, git 저장소 아님)에 시연 기록·재생 도구를 추가했다.
  - 파일: `Source/ProjectSlimeModule/SlimeDemoSystem.h`, `SlimeDemoSystem.cpp`(신규), `CMakeLists.txt`, `ProjectSlimeModule.cpp`(수정, `SlimeMovementSystem`보다 먼저 등록).
  - 사용: 씬을 막 시작한 상태에서 **F9**로 기록 시작·종료(`Saved/SlimeDemos/last.demo.csv`), 씬을 다시 시작한 직후 **F10**으로 재생. 재생이 끝나면 로그에 최대·평균 위치 오차와 처음 0.1m 이상 벌어진 스텝을 남긴다.
  - 기록: 물리 스텝마다 키 12개(W·A·S·D·LCtrl·LShift·V·Space·G·C·X·Q), 마우스 왼쪽, 마우스 이동량·휠, 상대 마우스 캡처 여부, 카메라 스프링 암(yaw·pitch·길이), 플레이어 위치·속도. 재생은 같은 스텝에서 이동 시스템이 읽기 전에 가상 입력을 주입하고 `InputManager::Update`를 직접 호출한다. 스프링 암 값은 기록값으로 되돌린다.
  - 한계: 이동 시스템 내부 상태(접촉, 쿨다운)는 복원하지 않고 시작 위치가 다르면 경고만 낸다. R·F키·숫자 프리셋·방향키·Tab은 기록하지 않는다. 재생 중 실제 키로 중단할 수 없다. 스텝 사이에 눌렀다 뗀 입력은 기록되지 않는다. 카메라 변환은 스프링 암 값으로만 복원하므로 카메라 갱신 시점 차이로 이동 방향이 한 프레임 어긋날 수 있다. 자동 시험은 없고 PIE에서 사람이 확인한다.
  - 확인 방법(사용자 실행): 모듈을 빌드하고 에디터를 다시 연 뒤, 첫 코스에서 F9 → 간단한 이동·점프 → F9, 씬을 다시 시작해 F10. 로그에서 오차를 확인한다. 성공 기준(초안): 최대 오차가 0.1m 미만이면 같은 궤적, 갈라지면 처음 갈라진 스텝의 입력(새총·스윙 등)을 조사한다.
  - 미검증: 빌드, F9·F10 동작, 새총 조준이 가상 입력으로 재현되는지, 오차 수치.
- **2026-11-30, 2번 실행 결과(사용자 실행, 로그 `Logs/Editor.log`).** 5022스텝(약 84초) 재생.
  - 스텝 0~472: 오차 정확히 0 m. 473부터 0.001 m, 이후 스텝마다 약 0.00006 m씩 증가해 0.0016 m에서 고정, 600스텝에서 다시 0 m. 700~1200스텝 0.0002~0.012 m. 1203스텝 부근 접촉(기록상 속도 급변) 이후 1300스텝 5 m, 최대 21.8 m, 평균 3.3 m. 2800스텝에서 다시 0 m.
  - 해석: 입력 주입과 스텝 동기화는 맞게 동작한다. 오차 시작 지점은 공중·무입력·마우스 이동량이 큰 구간과 겹치고, 0으로 돌아오는 지점이 있어 복원하지 않은 숨은 상태나 프레임 타이밍(`OnUpdate`의 마우스 룩, 변형)이 원인일 가능성이 있다. 코드로 확인하지 않았다. 같은 입력을 두 번 재생해 결정성을 비교하지 않았다.
  - **기준 변경(사용자 결정):** 접촉이 많은 물리에서는 작은 차이가 증폭되므로 "최대 오차 0.1 m 미만"은 합격 기준으로 쓰지 않는다. 합격 기준은 같은 입력이 같은 지점(체크포인트·목표)에 도달하는가로 하고 오차 수치는 참고용이다.
  - 남은 위험: 이 재생은 렌더 프레임이 있는 PIE에서만 확인했다. 헤드리스에서 `OnUpdate` 의존 상태가 없을 때 규칙이 달라지는지는 9.3의 3번에서 같은 기록을 재생해 비교한다.
  - 진단용으로 `SlimeDemoSystem`이 재생 중 100스텝마다, 그리고 오차가 0.001 m를 넘은 첫 40스텝을 로그로 남긴다(빌드 후 확인됨).

### 9.5 3번 조사 결과 (2026-11-30, 코드 읽기, 실행 없음)

- **`Runtime`은 렌더러 없이 만들 수 없다.** `Runtime::Create`가 `RendererDesc.rhiDesc`를 필수로 요구하고(`Runtime.cpp` 24행) `Renderer`, `SamplerManager`, 라이트·레이트레이싱 매니저를 RHI로 만든다. 헤드리스 호스트는 `Runtime`을 쓰지 말고 필요한 매니저만 직접 만들어야 한다(`SceneRLEnvironment`, `ResourcePreloaderCheck`가 선례). `ResourceManager`는 RHI 없이 동작하고 업로드를 건너뛰는 헤드리스 경로가 있다(`ResourcePreloaderCheck.cpp` 331행).
- **`SlimeMovementSystem::OnFixedUpdate`의 외부 의존.**
  - 사운드(`PlaySlimeSfx`)는 `AudioManager`·`ResourceManager`가 없으면 즉시 반환한다(`SlimeMovementSystem.cpp` 110행). 오디오는 헤드리스에서 문제 없다.
  - `ResourceManager::Get()`을 가드 없이 쓰는 곳이 많다: 재질(`Slime_Base`, `Slime_Eye`, `Slime_Bubble`, `Slime_AimDot`), 파티클 효과, `SphereMesh`, 물리 재질(`Project://PhysicsMaterials/Slime_*.bamphysmat.json`, 1775행). `ResourceManager`가 반드시 만들어져 있어야 하고, `Project://` 경로가 해석되어야 한다.
  - 물리 재질은 마찰·반발에 영향을 주므로 헤드리스에서도 실제로 로드되어야 PIE와 같은 규칙이 된다. 로드 실패 시 조용히 건너뛰므로(`IsValid` 검사) 헤드리스 검증에서 반드시 로드 여부를 확인해야 한다.
  - 시각 효과(눈, 거품, 에임 점, 트레일)는 `OnUpdate`와 `HandlePlayerInputAndMovement` 일부에서 생성한다. 물리 결과와 무관한지는 확인하지 못했다.
- **`OnFixedUpdate`가 하는 일은 입력만이 아니다.** `EnsureRoundPipes`, `SyncSceneSlimes`, 접촉 갱신, 분열·합체, 트리거 기믹 처리(`ProcessTriggerGimmicks`)를 한다. 따라서 체크포인트·낙사·기믹은 이 함수에 포함되고, 별도 시스템은 필요 없다. 카메라는 `SpringArmSystem`·`CameraSystem` 등 다른 시스템이 갱신하며, 이동 방향이 카메라 yaw에 의존하므로 헤드리스에서는 이 둘을 어떻게 대신할지 결정해야 한다.
- **미확인:** 첫 코스 씬을 렌더러 없이 로드하는 데 필요한 최소 매니저, 컴포넌트 리플렉션 등록 방법, 게임 모듈 DLL을 헤드리스 호스트가 로드하는 경로, 변형·카메라 등 `OnUpdate` 상태가 물리에 영향을 주는지.
- **다음 작업(제안):** 헤드리스 호스트를 `Engine/examples`에 작은 검사 프로그램으로 만든다(`ReflectionRegistry`, `ResourceManager`, `SceneManager`, 모듈 로드, `PhysicsSystem`·`TransformSystem`·`SlimeMovementSystem`만 등록, `Scene` 로드 후 `FixedUpdate`만 호출). 같은 시연 CSV를 재생해 PIE와 같은 지점에 도달하는지 비교한다.

### 9.6 3번 추가 조사 결과 (2026-11-30, 코드 읽기, 실행 없음)

- **렌더러 없이 만들 수 있는 매니저 집합이 분리되어 있다.** `Runtime::Initialize`(`Runtime.cpp` 50~63행)는 `ReflectionRegistry`, `ModuleManager`, `TimeManager`, `InputManager`, `AudioManager`, `ResourceManager`, `ResourceStreamer`, `SceneManager`, `SystemManager`, `LocalizationManager`, `RenderTargetManager`, `RenderPassManager`를 먼저 만들고 그 뒤에 `Renderer`와 RHI 의존 매니저를 만든다. 헤드리스 호스트는 앞 묶음(필요한 것만)을 직접 만들면 된다.
- **`Renderer`가 없으면 GPU 업로드는 자동으로 건너뛴다.** `GetResourceUploadRHI()`는 `Renderer`가 없으면 `nullptr`를 반환한다(`ResourceUpload.cpp` 22행). `ResourcePreloaderCheck`가 이 상태에서 리소스를 로드하는 선례다. 다만 `Mesh.cpp`·`Texture.cpp`의 `rhi` 사용 지점이 모두 null을 허용하는지는 전부 확인하지 못했다(`Mesh.cpp` 179행은 `rhi`가 없으면 실패를 반환한다. 이는 그리기 경로라 시뮬레이션에는 영향이 없을 것으로 보이나 확인하지 않았다).
- **씬 로드 경로는 렌더러에 의존하지 않는다.** `SceneManager::LoadScene`(571행)은 `PakMountManager`에서 읽고 `Scene::CreateFromArchive`로 만들어 `OpenScene`으로 연다. `SceneManager.cpp`·`Scene.cpp`에서 `Renderer`, `RenderTargetManager`, `PipelineManager` 참조는 없었다(`LightManager.h` include만 있음). `ReflectionRegistry::Initialize`(260행)가 생성된 엔진 타입과 컴포넌트 연산을 등록하므로, 엔진 컴포넌트 등록은 `ReflectionRegistry::Create()`만으로 된다. 게임 컴포넌트(`SlimeControllerComponent`)는 모듈 `OnLoad`가 등록한다.
- **게임 모듈 로드는 단순하다.** `ModuleManager::Create()` 후 `LoadModule(이름, dll 경로)`만 호출하면 된다(`ModuleManager.cpp` 18행). 호스트는 엔진 DLL과 같은 ABI 버전이어야 한다(`BamGetRuntimeModuleCompatibility`). 모듈 `OnLoad`는 `ReflectionRegistry`와 `SystemManager`가 있으면 컴포넌트와 시스템(`SlimeDemoSystem`, `SlimeMovementSystem`, `SlimeTitleMenu`)을 등록한다. 클라이언트의 모듈 경로 결정은 `Client/Source/Main.cpp` `LoadGameModule`(264행)이 기준이다(`.bamproject`의 `Modules`).
- **물리에 영향을 주는 `OnUpdate` 쪽 코드는 제한적이다.** 변형·눈·그림자·트레일·구르기 시각(3501~4400행)은 리지드바디·콜라이더를 쓰지 않는다. 물리 상태를 바꾸는 `OnUpdate` 경로는 복귀 단축키(`HandleRestartShortcuts`, 2305행)와 분열 표면(`UpdateSplitSurface`, 3203행, 몸체를 읽음)이다. 따라서 9.4의 재생 오차 원인은 시각 갱신이 아니라 다른 쪽(물리 타이밍, 보존되지 않은 내부 상태, `SpringArmSystem` 갱신 순서)일 가능성이 더 높다. 확인하지 못했다.
- **미확인으로 남은 것:** `SceneRLEnvironment`가 `TransformSystem` 없이 도는 이유(물리가 위치를 직접 쓴다고 추정)와 Slime이 부모·자식 월드 행렬에 의존하는지, `SpringArmSystem`·`CameraSystem`을 헤드리스에서 올릴 수 있는지(카메라 컴포넌트가 렌더러를 쓰는지), `Mesh.cpp`·`Texture.cpp`의 null `rhi` 처리, 첫 코스 씬이 참조하는 리소스가 모두 `rhi` 없이 로드되는지.
- **결론:** 렌더러 없는 호스트는 구조상 가능해 보인다. 막힐 만한 곳은 (1) null `rhi`에서 메시·텍스처·재질 로드가 끝까지 성공하는지, (2) 카메라 시스템의 렌더러 의존, (3) `TransformSystem` 필요 여부다. 호스트 검사 프로그램을 작성해 실행해야 확정된다.

### 9.7 3번 코드 반영: 헤드리스 호스트 검사 (2026-11-30, 빌드·실행 확인: 9.8)

- 추가: `BamEngineProjects/ProjectSlime/Source/SlimeHeadlessCheck/`(소스와 CMake, 게임 프로젝트 쪽, git 저장소 밖). 처음에는 `Engine/examples`에 두었으나 `Slime_Player`, 시연 CSV 형식, 모듈 이름 같은 게임 규칙이 엔진 코드에 들어가 EngineEditorClientGuidelines의 "개별 게임의 규칙을 공통 실행 코드에 넣지 않는다"를 어겨 프로젝트로 옮겼다. 엔진 쪽에는 이 검사의 흔적이 없다.
- 구성: SDL 이벤트 서브시스템과 `ReflectionRegistry`, `ModuleManager`, `InputManager`, `ResourceManager`, `AsyncResourceLoader`, `SceneManager`, `SystemManager`만 만든다(창·렌더러·RHI 없음). `TransformSystem`, `SpringArmSystem`, `CameraSystem`, `PhysicsSystem`을 등록한 뒤 `ProjectSlimeModule`을 로드하고(모듈이 Slime 시스템을 뒤에 추가), 씬을 `SceneManager::BeginAsyncLoadScene`·`StepAsyncLoadScene`으로 연다(`JsonArchive`는 Engine.dll이 내보내지 않아 외부 실행 파일에서 링크할 수 없다). `Slime_Player`(이름으로 찾음)와 주 카메라 스프링 암을 찾는다.
- 재생: 시연 CSV를 읽어 스텝마다 가상 입력을 넣고, 스프링 암 값을 기록값으로 맞춘 뒤 `LateUpdate`(카메라 변환) → `FixedUpdate` 순서로 호출한다. 위치 오차를 100스텝마다 출력하고 끝에 최대·평균 오차와 최종 위치를 출력한다. `Update`(변형·눈·그림자 같은 시각 갱신)는 호출하지 않는다.
- 빌드: 프로젝트의 `Source/CMakeLists.txt`가 `add_subdirectory(SlimeHeadlessCheck)`로 포함하고, `bamengine_configure_game_module`로 게임 모듈과 같은 출력 폴더(`Binaries/Win64/<역할>/<구성>`)와 런타임 설정을 쓴다. `Engine.dll`과 의존 DLL은 빌드 후 단계에서 실행 파일 옆으로 복사한다(CMake 재구성 때 DLL 목록을 읽는다). 이 복사가 없으면 0xc0000135로 종료한다.
- 사용(사용자 실행, 빌드 후): `SlimeHeadlessCheck <프로젝트 루트> <ProjectSlimeModule.dll> <씬 파일> <시연 csv> [Engine/Resources 폴더]`. 예: 프로젝트 루트 `BamEngineProjects/ProjectSlime`, 씬 `Assets/Scenes/SlimeFirstStage.bamscene.json`, 시연 `Saved/SlimeDemos/last.demo.csv`.
- 반환 코드: 2 인자, 3 매니저·시스템 생성, 4 모듈 로드, 5 씬 로드, 6 `Slime_Player` 없음, 7 시연 파일, 8 재생 중 위치가 유한하지 않음. 0은 끝까지 재생했다는 뜻이며 합격 판정은 아니다.
- 확인 기준: 코드 4~7이 나오면 해당 단계의 의존이 막힌 것이다(로그의 오류 메시지가 근거). 0이 나오면 PIE 재생(최대 오차 21.8 m, 0~472스텝 오차 0)과 비교한다. 같은 지점에 도달하는지, 시작 구간(0~472스텝)이 오차 0으로 일치하는지가 핵심이다.
- 알려진 한계: SDK 소비자 빌드에서 `<archive/JsonArchive.h>`가 공개 include에 있는지 확인하지 못했다. 안 보이면 씬 로드용 아카이브 헤더 경로를 조정해야 한다.
  -  모듈의 `OnLoad`가 `InitializeSystems` 뒤에 시스템을 추가하므로 모듈 시스템의 `OnAwake/OnInitialize`는 호출되지 않는다(클라이언트도 같은 순서). 모듈 ABI는 빌드 구성(Debug/Release, Editor/Client 역할)이 호스트와 같아야 한다. 오디오와 텍스트 로캘은 만들지 않는다.

### 9.8 헤드리스 재생 결과 (2026-11-30, 사용자 실행)

- 실행: Debug/Editor, 렌더러·창 없음. 모듈 로드, 씬 1개, 스프링 암 발견, `Slime_Player` 바인딩, 5022스텝 재생이 오류 없이 끝났다(종료 코드는 로그에 없음).
- 도달 지점: 최종 위치 (4.8355, 4.7995, 39.3535), 기록 마지막 (4.8355, 4.7995, 39.3536). 체크포인트 활성화 1회와 `Slingshot Target Reached` 2회가 로그에 나왔다. 변경한 합격 기준(같은 입력이 같은 지점에 도달)을 만족한다.
- 오차: 최대 20.3 m(낙하 후 리스폰이 있는 구간으로 추정, 미확인), 평균 0.247 m, 0.1 m를 처음 넘은 스텝 501. PIE 재생은 평균 3.3 m, 1205스텝이었다. 헤드리스가 기록에 더 가깝다. 이유는 확인하지 못했다(`Update`와 프레임 시간 영향 없음이 후보).
- 시작 구간: step 0 오차 0.0027 m, 100~400스텝 0.000000 m, 500스텝 0.099 m. PIE에서는 0~472스텝 오차가 0이었는데 여기서는 step 0부터 작은 차이가 있다. 원인 미확인(씬 초기 정착 차이 후보).
- 의미: `SlimeMovementSystem::OnFixedUpdate`와 코스 씬이 렌더러 없이 동작한다. 메시·텍스처·재질 로드가 로그상 오류 없이 지나갔다. `Project://PhysicsMaterials`가 실제로 적용됐는지는 조용히 건너뛸 수 있어 확인하지 못했다.
- 결정성(사용자 실행, 별도 프로세스 2회): 요약 줄이 완전히 같다. 최대 오차 20.304737 m, 평균 0.246623 m, 0.1 m 초과 첫 스텝 501, 최종 위치 같음. 평균이 5022스텝에 걸쳐 7자리까지 같으므로 같은 입력은 같은 궤적을 낸다고 본다. 100스텝마다의 줄은 비교하지 않았다. 같은 프로세스에서 씬을 다시 로드한 재생은 확인하지 못했다(RL 리셋 경로).
- 미검증: 5022스텝의 처리량, 반복 로드·리셋 시 누수와 결정성.

### 9.9 4번 코드 반영: SlimeEnvironment와 RL 서버 호스트 (2026-11-30, 코드 작성만, 빌드·실행 미확인)

- 위치(모두 게임 프로젝트, git 저장소 밖): `ProjectSlimeModule/SlimeEnvironment.h/.cpp`(환경), `ProjectSlimeModule.cpp`(C 팩토리 `SlimeCreateRLEnvironment`·`SlimeDestroyRLEnvironment` 내보내기), `SlimeMovementSystem.h`(공개 `ResetEpisode`), `SlimeHeadlessCheck/SlimeHeadlessHost.h`(호스트 공통 초기화·씬 로드·정리), `SlimeHeadlessCheck/SlimeRLServer.cpp`(RL 서버 실행 파일), `Tools/slime_rl_smoke.py`(연결·재현성·처리량 확인 스크립트). `SlimeHeadlessCheck.cpp`는 공통 헤더를 쓰도록 바꿨다(동작은 같아야 한다).
- `--rl` 환경 선택은 엔진 Client를 확장하지 않고 게임 프로젝트의 `SlimeRLServer`가 `RLServer`를 직접 띄운다. 이유: Client는 게임 모듈의 환경 이름을 모르며, 선택 기능을 엔진에 넣으면 환경 등록 규약이 새로 필요하다. 이 판단은 3.1의 "엔진에 게임 규칙을 넣지 않는다"를 따른 것이고, 게임이 둘 이상 생기면 재검토한다.
- 환경은 DLL 안에 있다(이동 시스템 내부 `ResetPlaygroundSlimes`에 접근해야 하고 그 클래스는 DLL 밖으로 내보내지 않는다). 호스트가 `GetProcAddress`로 팩토리를 얻고, 삭제도 DLL 안에서 한다.
- 행동: Box 3차원 `[x, z, jump]`(-1~1). x>0.5 D, x<-0.5 A, z>0.5 W, z<-0.5 S, jump>0.5 Space. 행동 하나는 물리 4스텝(기본) 동안 유지된다. 카메라는 씬의 스프링 암 값을 그대로 둔다(마우스 입력 없음). 새총·마우스 행동은 아직 없다.
- 관측 10차원: 위치, 속도, 목표(`Gimmick_TargetBlock`)까지 상대 벡터와 거리. 접촉 상태·충전량·체크포인트 번호 같은 시스템 내부 상태는 아직 없다(3.3 초안의 일부만 구현).
- 보상: 목표까지 거리 감소량 + 스텝 벌점(-0.01), 도달 반경 1.5 m 이내면 +100과 `Terminated`. 낙사는 게임이 한 스텝에 2 m 넘게 순간이동(체크포인트 복귀)시키는 것으로 감지해 -5와 `Terminated`. 최대 600행동이면 `Truncated`. 모든 값은 시작값이다. 목표 블록의 실제 크기와 반경 1.5 m의 적합성은 확인하지 못했다. 코스 전체 클리어 판정은 단계 0이 끝나야 정해진다.
- `Reset`: 이동 시스템의 R 키 처리와 같은 `ResetPlaygroundSlimes(scene)`로 시작 위치·체크포인트·상태를 되돌린다. 씬을 다시 로드하지 않는다. 이동 시스템 밖의 상태(문 개폐 `s_GateOpen`, 이동한 다른 물체, 물리 접촉 캐시)는 되돌리지 않으므로 같은 행동 열이 같은 궤적을 내는지 측정해야 한다. seed는 쓰지 않는다(시작 상태 고정).
- 한계: `close` 명령 뒤에는 환경이 닫혀 서버를 다시 띄워야 한다. 엔진의 `bam_gym_env.py`는 이산 행동만 지원해서 연속 행동 클라이언트는 따로 만들어야 한다(지금은 스모크 스크립트만 있다). `RLEnvironment.h`·`RLServer.h`가 게임 모듈과 호스트의 include 경로에 있는지 확인하지 못했다(빌드로 확인).
- 사용(사용자 실행): `SlimeRLServer <프로젝트 루트> <모듈 dll> <씬 파일> <엔진 Resources> [포트]`를 띄운 뒤 `python Tools/slime_rl_smoke.py`. 반환 코드: 2 인자, 3 매니저, 4 모듈, 5 씬, 6 환경 준비 실패, 7 서버 시작 실패.
- 확인 기준(5단계 시작): 스모크 스크립트가 reset 3회에서 같은 행동 열이 같은 관측 열을 내는지(`identical across resets: True`), 처리량(actions/s), 끝 사유(`reason`)를 출력한다. 불일치하면 첫 차이 스텝이 나온다.

### 9.10 4번 실행 결과 (2026-11-30, 사용자 실행)

- 빌드 통과(엔진을 다시 빌드한 뒤 모듈·서버). 서버가 뜨고 스모크 스크립트가 접속해 `get_spaces`(행동 box [3], 관측 box [10]), reset, step, close가 동작했다. 서버 로그에서 리셋(`Restarted from spawn positions`)과 낙사 복귀(`Respawned after a fall`)가 번갈아 나왔다.
- 무작위 행동 300개로 reset 3회: 매번 66행동에서 `fall`로 끝났고 보상 -13.0198, 마지막 관측이 3회 모두 같았다(`identical across resets: True`, 관측은 소수 6자리 직렬화 기준).
- 처리량: 198행동(물리 약 790스텝)을 1.80초에 처리, 약 110행동/초(물리 약 440스텝/초). Debug 빌드이고 소켓 왕복과 리셋이 포함되며, 병목 위치는 측정하지 않았다.
- 이 결과가 보이지 않는 것: 에피소드가 66행동(물리 264스텝)에서 끝나므로 긴 구간 재현성, 문·이동 물체가 있는 구간, `Truncated`, 목표 도달은 확인되지 않았다. 반복 3회로는 누수도 알 수 없다. 스크립트에 `idle`/`forward` 모드를 추가했다(최대 길이까지 가는 에피소드).
- 낙사 감지(2 m 순간이동)가 동작함을 확인했다. 마지막 관측 (0, 0.597, 0)이 낙사 복귀 위치로 보이나 코스 시작점인지는 확인하지 못했다.

### 9.11 긴 구간 재현성 결과 (2026-11-30, 사용자 실행, Debug)

- 스모크 스크립트를 고친 뒤(빈 관측·`not_ready`를 오류로 처리, `close`를 보내지 않음) 서버를 다시 띄워 실행했다. 직전의 `not_ready` 결과는 서버 환경이 이전 실행의 `close`로 닫혀 있었기 때문이며 판정에서 제외한다.
- `idle`(입력 없음, 600행동, reset 5회): 모두 `max_steps`로 끝났고 보상 -6.0003, 마지막 관측 (0, 0.594566, 0)이 5회 동일했다. `Truncated` 경로가 동작한다. 600행동은 물리 2400스텝이다. 입력 없이 가만히 있으면 낙사하지 않는다.
- `forward`(앞으로 + 주기적 점프, 600행동, reset 5회): 5회 모두 51행동에서 `fall`, 보상 8.7362, 마지막 관측 동일. 51행동 동안 목표 방향으로 진행해 양의 진행 보상을 받았다(진행량 구간·낙사 위치는 확인하지 않았다).
- 처리량: idle 131행동/초, forward 118행동/초(Debug). 움직임이 없는 idle도 비슷하므로 비용은 접촉 물리보다 스텝당 고정 비용(시스템 갱신, 소켓 왕복, Debug 빌드)에 가깝다고 보이나 측정하지 않았다.
- 결론(범위 한정): 같은 행동 열은 reset 후 5회 모두 같은 결과를 냈다. 확인된 범위는 idle 2400스텝과 forward 204스텝이다. 문·이동 물체·새총 구간, 반복 수백 회의 누수, 처리량 병목은 확인하지 못했다.

### 9.12 reset 반복 누수 측정 (2026-11-30, 사용자 실행, Debug)

- 방법: `SlimeRLServer` 재시작 직후와 `slime_rl_smoke.py 9999 30 500 forward`(reset 500회, 약 15000행동) 직후의 서버 프로세스 `PrivateMemorySize64`를 비교했다.
- 결과: 36.7 MB → 36.6 MB(증가 없음), 500회 reset 모두 같은 결과(`identical across resets: True`).
- 한계: 에피소드가 30행동뿐이라 분열 분신 생성·궤적·파티클 같은 에피소드 중 엔티티 생성 경로와 낙사 복귀는 거의 지나지 않았다. 렌더러가 없어 GPU 자원은 해당 없다. 핸들·스레드 수는 재지 않았다.
- 9.3의 5번 항목(같은 seed·행동 열의 궤적 일치, reset 반복의 누수, 처리량) 상태: 궤적 일치 확인(9.10~9.11 범위 한정), 누수 확인(이 절), 처리량은 Debug 약 110~150행동/초로 측정했고 병목 분석과 Release 비교는 남았다.

### 9.13 Release 처리량·재현성 측정 (2026-11-30, 사용자 실행)

- 구성: 프로젝트 `x64-Release`(엔진 `x64-ninja-release`), `SlimeRLServer` 1개, 스모크 스크립트 1개(같은 PC, 로컬 소켓). 서버 프로세스의 Private Bytes로 보아 Release 서버를 쓴 것으로 판단한다(14.3 MB, Debug는 36.7 MB). 출력 폴더 경로로는 확인하지 않았다.
- 처리량: idle 2826~2859행동/초, forward 2786행동/초(Debug 110~150의 약 20배). reset 500회·15000행동은 5.63초(약 2660행동/초). 한 행동은 물리 4스텝이므로 약 11000물리스텝/초(실시간 60스텝/초의 약 180배)다.
- 재현성: Release에서도 reset 5회 모두 같았다. 보상(idle -6.0003, forward 8.7362)과 마지막 관측이 Debug 결과와 소수 4~6자리까지 같았다.
- 누수: 500회 reset 전후 Private Bytes 14.3 MB로 증가 없음. Debug 측정(9.12)과 같은 한계(짧은 에피소드, 핸들·스레드 미측정)가 있다.
- 병목: 행동당 약 0.35 ms로, 이 값에서 물리와 소켓 왕복(Python 포함)이 얼마씩인지는 측정하지 않았다. 환경 1개 기준이며 `VectorizedRLEnvironment`는 쓰지 않았다.
- 이 결과의 의미: 환경 속도는 학습을 막는 수준이 아니다. 100만 행동은 약 6분으로 추정(관측·보상 계산과 학습 라이브러리의 추론·갱신 시간은 포함하지 않음).
- 9.3의 5번 항목(궤적 일치, 누수, 처리량) 측정 완료. 남은 것은 더 긴 코스 구간(문·새총 등)에서의 재현성이다.

### 9.14 관측 확장, 학습 스크립트, 코스 전체 재현성 검사 (2026-11-30, 코드 작성만, 빌드·실행 미확인)

- 관측 확장(36차원): 기존 10차원(위치, 속도, 목표 상대 벡터, 거리) 뒤에 접촉 원-핫(4), 동작 원-핫(5), 이동 방식 원-핫(3), 점프 충전 비율, 체크포인트 보유, 스윙 여부, 스윙 앵커 상대 벡터(3), 새총 조준 여부, 새총 당김(3), 접촉 법선(3), 낙하산 여부를 붙였다. 값은 `SlimeMovementSystem::GetObservationState`(읽기 전용, 상태를 바꾸지 않음)에서 읽는다. 아직 없는 것: 주변 레이 거리, 코스 진행 거리, 체크포인트 번호(3.3 초안의 나머지). 첫 고정 갱신 전에는 이 상태가 없어 원-핫이 모두 0이다. 이전 10차원 관측을 쓰던 정책·스크립트와 호환되지 않는다.
- 학습 스크립트: `Tools/slime_gym_env.py`(연속 행동 gymnasium 환경), `Tools/train_slime_ppo.py`(stable-baselines3 PPO 학습·평가). 설치 확인: 이 PC의 Python에는 `gymnasium` 1.4.0, `numpy` 2.5.4가 있고 `stable-baselines3`, `torch`는 없다(`pip list` 기준). 설치는 사용자가 한다(`pip install stable-baselines3`). 하이퍼파라미터는 시작값이며 검증하지 않았다.
- 코스 전체 재현성 검사: `SlimeHeadlessCheck`에 선택 인자 `twice`를 추가했다. 시연을 한 번 재생한 뒤 모듈이 내보내는 `SlimeResetEpisode`(환경 reset과 같은 호출)로 되돌리고 한 번 더 재생해 두 궤적을 스텝별로 비교한다. 문·새총·이동 물체를 지나는 구간을 포함한 reset 재현성을 확인하는 용도다. 출력 `TWICE: identical ...` 또는 `TWICE: DIFFERENT (... first difference at step N ...)`. 반환 코드 9는 reset 함수를 찾지 못한 것.
- 이 단계의 코드는 빌드·실행하지 않았다. 확인 순서: 모듈·서버 재빌드, `twice` 실행, 스모크 스크립트(관측 36차원), SB3 설치 후 짧은 학습.

### 9.15 첫 학습 시험과 에이전트 에피소드 재생 (2026-11-30, 사용자 실행 결과 + 코드 작성)

- 사용자 실행 결과(Release): 관측 36차원 서버 스모크 정상(보상 -6.0003, 8.7362 동일, 처리량 2400~2460행동/초, 확장 전 약 2800보다 낮음). `SlimeHeadlessCheck ... twice`는 로그의 이벤트 순서(낙사 4, 체크포인트, 낙사 1, 슬링샷 도달 2)가 두 재생에서 같았으나, `Select-String` 파이프로는 stdout 줄(`replay done`, `TWICE`)이 보이지 않아 위치 비교 결과는 확인하지 못했다. 원인은 확인하지 못했고(종료 중 버퍼 소실 추정), `main` 첫머리에서 stdout을 버퍼링하지 않도록 바꿨다.
- PPO 20만 스텝 학습(SB3, 단일 환경)은 끝까지 돌았다. 평가 20회는 모두 `fall`, 평균 보상 2.68, 성공률 0. 앞으로 가기만 하는 입력의 보상(8.74)보다 낮아 아직 의미 있는 정책이 아니다. 보상이 목표 블록까지 직선 거리 감소뿐이어서 코스 지형과 맞지 않을 가능성이 크지만 원인은 확인하지 않았다.
- 에이전트 에피소드 재생: `SlimeEnvironment`가 에피소드가 끝날 때 `Saved/SlimeDemos/agent_last.demo.csv`(마지막)와 `agent_best.demo.csv`(최고 보상)를 `SlimeDemoSystem`과 같은 형식으로 저장한다(`RecordDemos`, 기본 켜짐). 에디터 PIE에서 Shift+F10(last), Ctrl+F10(best)로 재생하고 F10은 기존 사람 시연이다. 빌드·실행 미확인. PIE 재생은 이전 측정에서 472스텝까지 오차 0이었고 그 뒤 갈라질 수 있다. 녹화 후 재생이며 실시간 관전은 아니다.

### 9.16 twice 결과와 서버 크래시 수정 (2026-11-30, 사용자 실행)

- `SlimeHeadlessCheck ... twice`(Release): 두 번째 재생(reset 후)의 step 0 오차는 0.000000 m로 기록의 시작 위치와 일치했다. 두 궤적의 최대 차이는 0.002723 m(첫 재생 step 0의 시작 차이와 같은 값)이고 5022스텝 전체의 이벤트(낙사 4, 체크포인트, 낙사 1, 슬링샷 도달 2)와 최종 위치(4.8355, 4.7995, 39.3535)가 같았다. 출력은 `DIFFERENT`(엄격한 `diff > 0` 비교)이나 차이가 시작 상태에서 비롯해 코스 동안 커지지 않았다. 첫 재생은 씬 로드 직후의 2.7 mm 다른 시작이고, 리셋 후 시작은 기록과 일치한다. 리셋 후 두 번의 재생끼리의 비교는 하지 않았다.
- 서버 크래시: 기록 기능 추가 후 `SlimeRLServer`가 환경 생성 직후 접근 위반(0xC0000005)으로 종료했다. 단계별 출력으로 `AdvanceOneStep`의 기록 블록 근처로 좁혔고, 객체를 만드는 파일(`ProjectSlimeModule.cpp`)이 낡은 헤더(멤버 적음)로 컴파일된 크기 불일치를 의심해 생성을 `SlimeEnvironment::Create()`(구현 파일 안)로 옮기고 해제를 가상 소멸자(`delete IRLEnvironment*`)로 바꾸고 모듈을 재빌드했다. 이후 서버가 정상 실행됐다. 재빌드와 생성 이동이 함께 적용되어 어느 쪽이 해결했는지는 구분하지 못했다. 진단 출력은 제거했다.
- `eval` 20회 재실행: 평균 보상 2.6839000061154366, 20회 모두 `fall`로 이전 실행과 소수 끝자리까지 같았다(결정적 환경에서의 같은 정책 평가).

### 9.17 코스 경로 보상과 학습 기록 (2026-11-30, 코드 작성만, 빌드·실행 미확인)

- 씬 조사(`SlimeFirstStage.bamscene.json`, 읽기 전용): 코스는 +z 방향 한 줄이다. 시작 플랫폼(0,0,0, 7x7) → `Stage_HopPlatform_01`(0,0.15,8, 4x4, 시작 플랫폼과 2.5 m 간격) → `Stage_ClimbWall`(0,3.2,13, 7x6.4x0.6) → `Stage_RoofTraverse`(0,6.7,18) → `Stage_CheckpointDeck`(0,6.1,23) + `Checkpoint_FirstStage` → `SwingAnchor_FirstStage_01`(0,9.5,27) → `Stage_SwingLanding`(0,4,31) → `Stage_GoalLanding`(5,4,39) + `Gimmick_TargetBlock`(5,4.75,39). 메인 카메라 스프링 암 Yaw는 0이라 W가 +z 방향이다. 낙사 한계 `Stage_FallLimit`은 y=-6.
- 직선 거리 보상이 막히는 이유(추정): 한 줄 경로지만 중간에 2.5 m 틈, 6.4 m 벽 등반, 위로 올라가는 구간이 있어 목표까지 직선 거리 감소와 실제 진행이 어긋난다. 이전 `forward` 입력의 보상 +8.7(진행 약 14 m 거리 감소, 벽 근처에서 낙사)과 맞는다. 벽 등반에 필요한 입력은 확인하지 못했다.
- 보상 변경: 위 엔티티로 만든 기준 경로(시작 → 홉 → 벽 앞 → 벽 위 → 지붕 → 데크 → 앵커 → 착지대 → 목표)에서 에피소드 중 처음으로 더 멀리 간 거리 1 m당 `ProgressScale`(1.0), 체크포인트 첫 활성화 +5, 목표 반경 1.5 m +100, 낙사 -5(진행 보상 없음), 스텝 -0.01. 후퇴와 제자리 왕복은 보상하지 않는다. 엔티티가 하나라도 없으면 경로 보상이 꺼진다. 이름·순서가 코드에 고정이다(shortcut 주석).
- 관측 40차원: 기존 36차원 + 경로 진행률 + 앞쪽 3 m 경로 점까지 상대 벡터. 이전 36차원 정책과 호환되지 않는다.
- 학습 기록(`Tools/train_slime_ppo.py`): 실행 이름별 폴더 `Saved/RL/<이름>/`에 `ckpt_<스텝>_steps.zip`(체크포인트와 관측 통계), `final.zip`, `run_info.json`을 저장하고, tensorboard가 설치되어 있으면 `tb/`에 보상·진행 거리·낙사율·목표 도달률을 남긴다(`tensorboard --logdir Saved/RL`). `eval`은 평균 진행 거리와 최대 진행 거리를 출력하고 체크포인트 스텝을 지정할 수 있다. 인자 형식이 바뀌었다(저장 접두사 대신 실행 이름).
- 이 기록은 계획서 4단계 이후의 대시보드(안 A), 체크포인트별 동시 재생(안 B), 에디터 모니터 패널(안 C)의 입력이 된다. B, C는 시작하지 않았다.

### 9.18 환경 구성: 5차원 행동, 단계 프리셋, 고스트 재생, 모니터 패널 (2026-11-30, 코드 작성만, 빌드·실행 미확인)

- 사용자 평가 결과(path1, 50만 스텝 이하 학습): 20회 모두 낙사, 평균·최대 진행 거리 12.21 m(결정적 정책이라 동일). 이 값은 벽 앞 위치와 비슷하다고 추정한다(계산해 확인하지 않았다). 직선 거리 보상 때의 평균 보상 2.68에서 6.84로 올랐다.
- 벽 막힘의 원인 후보: `SlimeMovementSystem.cpp:1990-1992`에서 벽 부착은 `ctrlHeld || Material.Adhesion >= 60`일 때만 된다. 기존 행동 `[x, z, jump]`에는 Ctrl이 없었다. 기본 재질의 Adhesion 값은 확인하지 않았다.
- 사용자 결정: 학습은 WASD → 점프 → 상호작용 단계로 쪼개고, 여러 에피소드를 동시에 렌더링해 지켜본다. 고스트 재생(안 B)과 라이브 다중 에이전트(안 D) 둘 다 적용하되, 이번은 고스트까지다. 라이브는 `InputManager::Get()` 호출 17곳과 플레이어 단일 가정 42곳을 정리하는 입력 분리가 선행되어 따로 설계한다.
- 행동 5차원: `[x, z, jump, ctrl(LCtrl 벽 붙기), shift(LShift)]`. 단계 프리셋의 `mask`가 막은 차원은 0으로 보낸다. 에디터 재생용 데모 CSV 키 비트에 Ctrl(4), Shift(5)가 들어간다. 이전 정책과 호환되지 않는다.
- 단계 프리셋: `Saved/RL/stage.cfg`(key=value)를 `Reset`마다 확인해 수정 시각이 바뀌면 다시 읽는다. 키: `mask`(xzjcs), `max_steps`, `goal_radius`, `path`(월드 좌표 경로, 마지막이 목표). 프리셋 파일은 `Tools/stages/1_move ~ 5_swing.cfg`이며 좌표는 씬 파일의 엔티티 위치·크기에서 계산한 값이고 실행으로 확인하지 않았다. 시작 위치는 항상 코스 시작이라 중간 지점에서 시작하는 단계는 아직 없다(후속 과제). 파일이 없으면 전체 코스다.
- 에피소드 수집: `Tools/rollout_checkpoints.py <run> [N]`이 체크포인트마다 N개 에피소드(0번은 결정적, 나머지는 확률적)를 굴려 `Saved/RL/<run>/episodes/<태그>_<번호>.demo.csv`와 `index.tsv`를 만들고 `Saved/RL/ghost_request.txt`에 index 경로를 쓴다. 서버가 저장하는 `agent_last.demo.csv`를 복사하는 방식이라 엔진 프로토콜은 바꾸지 않았다.
- 고스트 재생(`SlimeGhostSystem`, 게임 모듈): PIE에서 F4으로 시작/끝. index의 에피소드 최대 32개를 같은 시작 시점부터 동시에 재생한다. 물리는 돌리지 않는다. 고스트는 이동 시스템의 **시각 전용 슬라임**으로 등록한 엔티티다(`SlimeMovementSystem::AddVisualSlime/SetVisualSlimeMotion/RemoveVisualSlime`, `SlimeRuntimeState::IsVisualOnly`). `m_SceneSlimes`와 분리된 `m_VisualSlimes`에 두어 접촉·입력·기믹(`ProcessTriggerGimmicks`)이 순회하지 않고, `OnUpdate`에서 실제 슬라임과 같은 `UpdateVisualDeformation`이 도므로 플레이어와 같은 절차 메시(`SlimeProceduralMesh`)·재질·변형 스프링·눈·거품이 그려진다. 위치·속도는 데모 CSV의 스텝별 값(위치 px..pz, 속도 vx..vz)을 `SlimeGhostSystem`이 프레임마다 넣는다. 접촉 상태는 속도로 근사한다(|vy|<0.25면 접지, 착지·이륙 때 세로 스프링에 충격). 벽·천장 접촉, 새총·스윙·트레일·그림자·촉수는 재현하지 않는다. 등록 실패 시(플레이어가 아직 없는 등) 내장 `SphereMesh` 구로 대신한다. 근사 변형을 고스트 쪽에 따로 두는 안(A)은 B가 같은 메시·같은 변형 코드를 쓰므로 만들지 않았다(B에 포함). 체크포인트 구분은 머리 위의 DebugDraw 색 표시구와 꼬리선(4초)이 맡고, 색은 패널 범례와 같은 규칙(색상 0.8·k/max(K-1,1))이다. 모두 끝나면 2초 뒤 반복한다. F4를 다시 누르거나 PIE가 끝나면 엔티티를 지운다(씬이 사라졌으면 핸들만 버린다). 고스트 시스템은 이동 시스템보다 먼저 등록되어 같은 프레임의 위치로 변형·눈이 갱신된다. 변경한 기존 코드: `UpdateVisualDeformation`·`UpdateSlimeEyes`가 시각 전용 슬라임이면 리지드바디 대신 상태의 속도를 쓰고, 눈 바인딩과 거품 갱신 조건이 시각 전용을 포함한다. 미확인: 모든 것(빌드 전), 고스트 32개의 렌더링 비용, 같은 재질로 보이는지, 사람 조작 PIE(F9/F10 재생)와 일반 플레이가 이전과 같은지(회귀). `ghost_status.txt`에 상태를 남긴다.
- 학습 상태·제어: `train_slime_ppo.py`의 콜백이 `Saved/RL/<run>/status.json`(스텝, 최근 50 에피소드 평균 보상·진행·목표율·낙사율, 초당 스텝)을 갱신하고 `control.txt`의 `stop`/`save`를 처리한다(약 256스텝 간격으로 확인).
- 터미널 제어: `Tools/slime_rl_ctl.py`(`status`, `server-start/stop`, `stage`, `train`, `stop`, `save`, `rollout`, `ghost`). 서버와 학습은 분리된 백그라운드 프로세스이고 로그는 `Saved/RL`에 남는다.
- 에디터 패널: `Source/SlimeRLMonitorPlugin/Panel.cpp`(패널 플러그인, 게임 프로젝트 소유). 위 파일을 읽어 서버 상태, 단계 선택, 학습 시작·정지·저장, 진행 막대와 통계, 에피소드 표(범례 색), 로그를 보여 주고 제어는 `slime_rl_ctl.py`를 실행해서 한다. 플러그인 SDK 호환 문자열이 구성마다 달라서 `Plugins/SlimeRLMonitor_Debug`와 `_Release`가 따로 출력되고(에디터는 맞는 쪽만 로드), 각 폴더에 `plugin.json`이 있다. 호스트가 현지화 서비스를 주지 않아 문구는 영어/한국어 표로 두었다(로캘 CSV 규칙의 예외, shortcut 주석). 파이썬이 PATH에 있어야 한다. 프로젝트 루트는 DLL 위치에서 위로 `Tools/slime_rl_ctl.py`를 찾아 정한다.
- 확인 순서(모두 미실행): ① 모듈·서버·플러그인 빌드(행동 5차원이라 모듈 Rebuild), ② 서버 스모크 `observation_space` [40], `action_space` [5], ③ `slime_rl_ctl.py stage 1_move` 후 짧은 학습으로 단계 1 성공률 확인, ④ `rollout`으로 에피소드를 만들어 PIE에서 F4, ⑤ 에디터 Plugin Manager에서 패널 로드와 패널 동작 확인.
- 한계: 고스트는 녹화 재생이라 학습 도중 실시간 관전은 아니다. 패널의 서버 중지는 `taskkill`이라 학습 중이면 연결이 끊긴다. 에피소드 수집(rollout)은 학습과 같은 서버를 쓸 수 없다.

### 9.19 환경 구성 검증 결과 (2026-12-01, 사용자 실행)

- 에디터 패널(`SlimeRLMonitor`): 프로젝트 루트를 자동으로 찾았고(그림자 복사본 DLL이라 DLL 위치 대신 로드된 `*Slime*.dll` 위치로 찾도록 고친 뒤), 서버·학습 시작/정지 버튼이 동작했다. 승인(Approve and load)이 필요한 사용자 플러그인이며 DLL이 바뀌면 재승인이 필요하다.
- 단계 1(`1_move`, WASD만, 목표 3 m 앞): 10만 스텝 학습 후 최근 50 에피소드 `goal_rate` 1.0, `fall_rate` 0.0, 평균 진행 2.42 m(경로 3 m, 목표 반경 0.8 m), 초당 약 823스텝(학습 포함). 25k 체크포인트부터 이미 3/3 성공(보상 약 102). 단계 프리셋 기능이 의도대로 동작한 것이다. 단, 이 단계는 쉬워서 전체 코스 학습 가능성의 근거는 아니다.
- 고스트 재생: 사용자가 검증 순서 4번(고스트 확인 항목 전부)을 확인했다고 보고했다. 시각 전용 슬라임으로 플레이어와 같은 모양(절차 메시, 눈, 거품)이 그려지고 F4로 시작/끝이 동작한다. 검증 순서 2번(일반 플레이·F9/F10 데모 재생 회귀)은 별도로 보고받지 않았다.
- 발견·수정한 결함: (1) 고스트 키 F3이 `SlimeMovementSystem`의 DebugDraw 토글과 겹쳐 F4로 옮겼다. (2) `rollout`이 두 번째 체크포인트에서 멈췄다. `SlimeEnv.close()`가 `makefile` reader를 닫지 않아 연결이 남았고 서버가 단일 클라이언트라 다음 연결이 응답을 받지 못한 것이다. reader를 닫고 `shutdown`하도록 고쳤고, 연결 후 10초 안에 응답이 없으면 안내하며 종료하는 제한 시간을 넣었다(파이썬 윈도우는 블로킹 소켓 중 Ctrl+C가 먹지 않는다).
- 이전 결과(path1, 단계 개념 없이 전체 코스, 행동 3차원): 평가 20회 모두 낙사, 진행 거리 12.21 m. 벽 부착은 Ctrl 또는 재질 Adhesion 60 이상이어야 하므로 Ctrl이 없던 행동 공간이 막힘의 후보였다(아직 Ctrl 포함으로 다시 학습하지 않았다).

### 9.20 사람 시연 분석과 학습 단계 재정립 (2026-12-01, 코드 읽기 + `last.demo.csv` 분석, 학습 실행 없음)

**분석 대상**: 사람이 코스를 끝까지 깬 기록 `Saved/SlimeDemos/last.demo.csv`(5022 물리 스텝 = 83.7 s, 낙사·복귀 5회). 구간은 위치(z, y)로 나눴다.

| 구간 | 스텝(초) | 사용한 입력(해당 구간 스텝 중 비율) |
|---|---|---|
| 시작 플랫폼(z<3.5) | 1039 (17.3) | W 19%, Space 13%, 마우스 왼쪽 7% |
| 틈·홉(z 3.5~10) | 495 (8.2) | W 34%, S 5%, Space 27%, 마우스 12% |
| 벽(z 10~14.5) | 759 (12.7) | W 48%, D 9%, **LCtrl 59%**, Space 20% |
| 지붕(z 14.5~21, y>5) | 567 (9.4) | W 20%, LCtrl 14%, Space 9% |
| 데크(z 21~26) | 604 (10.1) | W 30%, S 16%, LCtrl 10%, Space 8%, **G 45%** |
| 스윙(z 26~35) | 974 (16.2) | W 35%, S 15%, Space 15%, **G 46%**, 마우스 9% |
| 골 착지대(z≥35) | 321 (5.3) | 없음(공중 비행) |

- 사용한 키: W A S D, LCtrl, Space, G, 마우스 왼쪽. **쓰지 않은 키: LShift, V, C, X, Q.**
- 마우스 왼쪽 누름 9번(2~86스텝). 마지막 86스텝(4355~4440)은 스윙 착지대(3.6, 5.9, 31.9)에서 눌렀고, 이후 골 착지대(4.84, 4.80, 39.35)에 도착했다. 즉 **마지막 구간은 새총 발사로 건넌다**(새총은 `SlimeMovementSystem.cpp:2641-2760`: 마우스 왼쪽을 누르는 동안 당김이 쌓이고 떼면 발사, 방향은 카메라가 바라보는 방향 + 고정 상향각, 세기는 당김 비율).
- 카메라 yaw가 -105.75°~395°까지 크게 변했다(W 방향은 카메라 기준이다). 환경은 카메라를 건드리지 않아 yaw 0 고정이다.
- 사람 시간 83.7 s는 에이전트 행동으로 약 1255회(행동당 물리 4스텝)다. 현재 전체 코스 `MaxSteps`는 600이라 사람 속도에도 모자란다.
- 키 의미(코드 읽기): LCtrl = 미끄러짐·벽 붙기·지붕 이동·낮은 단 오르기(`slideHeld`, 2524·2586·2597행), G = 촉수 스윙(2570행), Space = 충전 점프(누르고 떼기), LShift = 바운스, V = 구르기, C = 땅 찍기, X = 대시.

**현재 환경과 어긋나는 점 (실제 구현은 아직 없음)**

| 항목 | 현재 | 필요 |
|---|---|---|
| 행동 | `[x, z, jump, ctrl, shift]` | G(스윙) 없음 → 단계 5 불가능. 마우스 왼쪽(새총)과 카메라 yaw·pitch 조작 없음 → 단계 6 불가능. 쓰지 않는 shift는 탐색만 늘린다 |
| 관측 | 스윙 앵커 상대 위치는 스윙 중에만, 카메라 방향·yaw 없음 | 가장 가까운 앵커까지 상대 벡터, 카메라 yaw·pitch |
| 시작 위치 | 항상 코스 시작 | 단계 3 이후는 앞 구간을 매번 다시 풀게 된다. 중간 시작 필요 |
| 이어 학습 | 없음(단계마다 새로 학습) | 이전 단계 정책으로 시작 |
| 에피소드 길이 | 전체 600, 단계 5는 800 | 사람 기준 약 1255 → 여유를 두고 단계별 재산정 |
| 단계 프리셋 | 좌표는 씬 계산값(미검증), 단계 4 mask에 불필요한 shift | 시연 궤적의 실제 좌표로 교정 |
| 처리량 | 서버 1개, 학습 포함 약 823스텝/초 | 서버 N개(포트) + 병렬 환경(프로세스당 환경 하나라는 제약은 프로세스를 늘려 해결) |

**재정립한 단계 (목표와 필요한 입력)**

| 단계 | 목표 | 필요한 입력 | 상태 |
|---|---|---|---|
| S1 | 시작 플랫폼 3 m 이동 | x, z | 완료(goal_rate 1.0) |
| S2 | 2.5 m 틈 점프, 홉 플랫폼 도달 | + jump(충전: 누르고 떼기) | 프리셋 있음, 미학습 |
| S3 | 6.4 m 벽 오르기 | + ctrl(벽 붙기) | 프리셋 있음, 미학습, ctrl 행동은 이미 있음 |
| S4 | 지붕 건너 체크포인트 데크 | ctrl(지붕 이동), shift 불필요 | 프리셋 mask 교정 필요 |
| S5 | G 스윙으로 스윙 착지대 | + G | **행동에 G 추가 필요** |
| S6 | 새총으로 골 착지대 | + 마우스 왼쪽(누름 시간), 카메라 yaw·pitch | **행동·카메라 조작 추가 필요**, 사람은 약 86스텝 누름 |
| S7 | 전체 코스 | 위 전부 | MaxSteps 확대 필요 |

**필요한 작업 (우선순위 제안)**

1. 이어 학습(`--from <run>`)과 단계 승급 기준(최근 50 에피소드 `goal_rate ≥ 0.9`, 판정은 결정적 평가 100회로 재확인). 작음.
2. 단계 2~4 학습·평가(현재 행동으로 가능). 단계 3(벽)에서 정체하면 아래 5번을 앞당긴다.
3. 행동 확장: shift 제거, G(스윙) 추가(단계 5 전에). 관측: 가장 가까운 앵커 상대 벡터.
4. 단계 시작 위치(`start=x,y,z`, 속도 0)와 시연 기반 역방향 커리큘럼(시연 궤적의 뒤쪽 지점에서 시작해 점점 앞으로). 단계 3 이후의 학습 시간을 줄이고, 시연이 있어 탐색이 어려운 단계(벽, 스윙 타이밍, 새총)에 쓴다. 시연에서 복원되는 것은 위치·속도뿐이고 내부 상태(충전, 스윙 상태)는 복원되지 않는다.
5. 새총 행동(마우스 왼쪽 + 카메라 yaw·pitch 변화량)과 카메라 관측. 단계 6 전에. 가장 큰 설계 부분이다.
6. 병렬 환경(서버 N개, `SubprocVecEnv`). 처리량 측정 후 필요하면.
7. 사람 시연 모방(BC)은 보류. 시연이 한 개이고 카메라 yaw를 크게 바꿨으며 마우스 입력이 섞여 있어 그대로는 쓸 수 없고, 역방향 커리큘럼이 더 싸다.

**결정이 필요한 것(사용자)**: 새총 조작을 에이전트가 직접 하게 할지(5번), 단계 6을 "새총 발사 한 번으로 정해진 방향" 같은 높은 수준 행동으로 줄일지. 후자는 구현이 작고 학습이 쉽지만 에이전트가 조준을 배우지는 않는다.

### 9.21 학습 구역 씬 `SlimeMovementLearningZone`의 WASD 거리 기준 학습 (2026-12-01, 코드·씬 작성, 빌드·실행 미확인)

- 요청: 사용자가 만든 씬 `SlimeMovementLearningZone`에서 현재 `Slime_Player` 위치를 시작점으로 하고, 그 X, Y 대칭점에 골을 만들어, 골에 닿으면 달성하고 골까지의 거리로 점수를 주는 방식으로 일반 WASD 학습을 먼저 제대로 한다.
- 씬 조사(읽기): 바닥 `Floor_Main` 40x40(윗면 y=0), 사방 벽(`Wall_*`, 안쪽 면 약 ±18.5), `Slime_Player`(-16.36, 0.6, -16.43), 카메라 스프링 암 yaw 0(W=+z, D=+x), `Stage_FallLimit` y=-8. 장애물과 코스 구조물은 없다.
- 해석(사용자 확인 필요): "X, Y 대칭점"을 바닥 평면(X, Z)의 점대칭으로 해석했다. 골 위치 (16.3606, 0.6, 16.4304), 시작점까지 직선 거리 약 46.4 m(대각선이라 W와 D를 함께 눌러야 한다). Y를 높이로 해석하면 바닥 밖이라 쓰지 않았다.
- 씬 변경: `Learning_Goal` 엔티티를 추가했다(`CubeMesh` + `Playground_Accent` 재질, 크기 1.2, 콜라이더 없음, Id 42, `ResourceReferences`에 재질 추가). JSON을 다시 쓰면 파일 서식이 크게 바뀌어 기존 서식을 유지하는 텍스트 삽입으로 넣었다. 원본 백업은 임시 폴더에 있다. 에디터에 이 씬이 열려 있으면 다시 열어야 하고, 열린 채 저장하면 추가한 엔티티가 지워진다.
- 환경(`SlimeEnvironment`) 변경:
  - 목표는 `Learning_Goal`을 먼저 찾고 없으면 `Gimmick_TargetBlock`을 쓴다.
  - 코스 경로 엔티티(`Stage_*`)가 없고 목표가 있으면 **거리 기준 채점**이다. 보상 = 이번 에피소드에서 목표까지 거리가 최단 기록보다 줄어든 만큼 × `ProgressScale`(1.0, 후퇴·제자리 왕복은 보상하지 않음) + 목표 도달 +100(종료) + 스텝 -0.01 + 낙사 -5. 목표 도달은 중심 거리 `goal_radius`(프리셋 1.2 m, 골 절반 0.6 + 슬라임 반지름 0.5에 여유) 이내다.
  - `info`에 `score`(0~100: 목표 도달 100, 아니면 시작 거리 대비 가장 가까워진 비율), `path_length`(시작 거리)가 들어간다. 학습 스크립트가 `slime/score`(TensorBoard)와 `status.json`의 `mean_score`, 평가 출력에 기록한다.
  - 관측은 40차원 그대로이고 경로가 없으면 "앞쪽 경로 점" 자리에 목표 방향 벡터(최대 3 m)를 넣는다.
  - 선택 기능: `stage.cfg`의 `goal_area=x0,z0,x1,z1`을 주면 Reset마다 목표를 그 영역 안에서 무작위로 다시 뽑는다(`goal_min_distance`, 기본 8 m). 목표 위치를 관측의 상대 벡터로 읽어야 하므로 고정 위치를 외우는 것이 아니라 일반적인 이동을 배우게 한다. 난수 순서는 서버 시작마다 같고 클라이언트의 seed는 쓰지 않는다.
- 단계 프리셋: `Tools/stages/zone_move.cfg`(WASD, 500행동, 반경 1.2, 고정 골), `zone_random.cfg`(같은 설정 + `goal_area=-16,-16,16,16`). 첫 줄이 `# zone`이다.
- CLI: `slime_rl_ctl.py server-start [release|debug] [씬]`의 기본 씬이 `SlimeMovementLearningZone`으로 바뀌었다(코스 씬은 `SlimeFirstStage`를 인자로). 씬에 맞는 단계가 아니면 `stage.cfg`를 바꾼다(구역 씬은 `zone_move`, 코스 씬은 삭제). 이미 구역용 단계면 유지한다. 에디터 패널의 서버 시작도 이 기본 씬을 쓴다.
- 사용(사용자 실행): 모듈·서버 Rebuild → `python Tools\slime_rl_ctl.py server-start release` → `python Tools\slime_rl_smoke.py 9999 300 3 forward`(관측 [40], 행동 [5]) → `python Tools\slime_rl_ctl.py train 200000 zone1 50000` → `status`와 TensorBoard의 `slime/score`·`slime/goal_rate` 확인 → `python Tools\train_slime_ppo.py eval 50 zone1`. 일반화는 `stage zone_random` 후 `train 400000 zone2`.
- 기대와 불확실성: 거리 46 m는 행동당 약 0.27 m(이전 `forward` 측정)로 170행동 정도라 500행동 한도에 여유가 있다고 추정한다(측정하지 않음). 고정 골이면 한 경로를 외우는 정책이 되어 쉽고, 무작위 골이 실제 일반화 시험이다. 단계 1(3 m)은 25k 스텝 안에 풀렸지만 이 구역은 거리가 15배라 필요한 스텝은 알 수 없다. 벽에 부딪혀 멈추는 경우(남서 모서리 시작)와 `Stage_FallLimit`이 슬라임 복귀를 일으키는지는 확인하지 않았다.

### 9.22 RL Monitor 재구성과 학습 장면 실시간 보기 (2026-12-01, 코드 작성만, 빌드·실행 미확인)

- 사용자 요청: (1) RL Monitor UI 재구성, 앞으로 파이썬 명령은 RL Monitor로 진행. (2) 로그를 깔끔하게 나누고 창 폭을 넘지 않게(넘으면 줄이고 툴팁). (3) 학습하는 장면을 실시간으로 보기.
- 패널 구조(`Source/SlimeRLMonitorPlugin/Panel.cpp`): 탭 4개와 한 줄 요약 줄(서버 상태·실행 이름·학습 상태, 어느 탭에서나 보인다).
  - **제어**: 서버(씬 선택, Release/Debug, 시작/다시 시작/중지), 단계(프리셋 목록과 설명 툴팁, 적용), 학습(실행 이름 검증, 총 스텝, 체크포인트 간격, 시작/저장/정지), 평가(에피소드, 체크포인트 스텝, 실행), 도구(연결 확인, TensorBoard 시작/브라우저 열기/끄기). 터미널 명령이 필요했던 작업이 모두 버튼이다.
  - **상태**: 진행 막대, 통계 표(점수, 목표 도달률, 낙사율, 진행, 보상, 초당 스텝), 학습 곡선 3개(점수, 도달 %, 보상, `status.json` 갱신마다 한 점, 최대 240점).
  - **에피소드**: 실시간 보기 토글과 최근 학습 에피소드 표, 체크포인트 비교(굴리기 버튼, 표, F4 상태).
  - **로그**: 서브 탭 7개(서버, 학습, 평가, 굴리기, 연결 확인, 명령, TensorBoard). 로그마다 파일 열기·비우기 버튼, 맨 아래에 있으면 따라간다. 평가·굴리기·연결 확인은 시작할 때 해당 로그를 새로 쓰고 그 탭으로 이동한다.
- 폭 처리: 모든 글자 출력이 사용 가능한 폭을 재서 UTF-8 문자 경계에서 `...`로 줄이고, 줄였을 때만 마우스를 올리면 전체를 툴팁(줄바꿈)으로 보여 준다. 수평 스크롤은 쓰지 않는다. 버튼은 폭이 모자라면 다음 줄로 내리고 입력칸은 사용 가능한 폭의 비율로 정한다.
- `slime_rl_ctl.py` 추가 명령: `server-restart`, `eval`, `smoke`, `tensorboard`, `tensorboard-stop`, `live on|off`. 파이썬 출력을 버퍼링하지 않도록 `PYTHONUNBUFFERED=1`로 실행해 로그가 바로 보인다. 연결 확인 스크립트에도 연결 후 10초 제한 시간을 넣었다.
- 실시간 보기의 구조와 한계:
  - 학습 서버는 보는 속도보다 훨씬 빠르다(측정 약 2400행동/초, 행동 하나가 물리 4스텝 = 실시간 약 66 ms이므로 약 36배로 추정). 그래서 에피소드 **전부**를 스텝 단위로 보여 줄 수 없고, 서버(`SlimeEnvironment::WriteLiveEpisode`)가 0.4초에 에피소드 하나만 `Saved/RL/live/ep_<칸>.demo.csv`(16칸 링 버퍼)와 `state.txt`(seq, 칸, 보상, 진행, 점수, 결과)에 표본으로 남긴다.
  - 에디터 `SlimeGhostSystem`의 실시간 모드가 0.5초마다 `state.txt`를 읽어 **새로 나온 에피소드**를 실제 속도로 재생한다(동시에 최대 8개, 끝나면 약 1초 뒤 제거). 플레이어와 같은 슬라임(시각 전용 슬라임)으로 그리고 머리 위 표시구 색이 결과다(목표 도달 초록, 낙사 빨강, 그 밖 노랑). 켜진 직후에는 이미 있던 에피소드를 건너뛴다. 서버를 다시 띄워 번호가 줄어들면 처음부터 다시 센다.
  - 켜기: 패널의 "플레이 모드에서 학습 에피소드 보기" 체크(= `Saved/RL/live_request.txt`에 1). **PIE 플레이 중이고 학습 씬을 열었을 때만** 동작한다(편집 중인 씬에 고스트 엔티티를 남기지 않기 위해 게임플레이 입력이 켜진 때만 만든다). F4 체크포인트 비교와는 동시에 못 쓴다(F4가 켜져 있는 동안 실시간 모드는 쉰다).
  - 따라서 이것은 **에피소드 단위의 지연 재생**(수 초 지연, 표본)이며 학습 중인 에이전트가 물리로 실시간 움직이는 것이 아니다. 진짜 실시간 물리는 학습 프로세스를 에디터 안에 넣어야 하고 입력 계층이 전역 싱글턴이라 막혀 있어 별도 리팩터링(9.20의 라이브 다중 에이전트)이 필요하다.
- 기존 동작 변경: 고스트 시스템을 다시 썼다(체크포인트 모드 동작 유지, 실시간 모드 추가, 고스트 생성·제거 공용화). 환경은 에피소드 종료 때 `agent_last` 저장 외에 live 링을 쓴다(0.4초 제한이라 학습 속도 영향은 작다고 추정, 측정하지 않음).
- 확인 순서(모두 미실행): ① 모듈·서버·플러그인 Rebuild(에디터 구성에 맞는 플러그인 폴더, 재승인 필요 가능), ② 패널이 열리고 4개 탭과 로그 서브 탭이 보이는지, 긴 줄이 `...`로 줄고 툴팁이 뜨는지, ③ 제어 탭의 서버 시작·학습 시작·평가가 각 로그 탭에 출력되는지, ④ 학습 중 에피소드 탭의 실시간 보기를 켜고 학습 씬을 PIE로 열어 슬라임이 나타나는지, F4와 충돌 없는지, 끄면 사라지는지.

### 9.23 F4 고스트가 다른 씬의 에피소드를 재생한 문제와 씬 태그 (2026-12-01, 사용자 보고 + 파일 조사, 수정은 빌드·실행 미확인)

- 증상(사용자): LearningZone 씬에서 F4를 누르면 슬라임이 점프를 한두 번 하고 끝난다.
- 원인(파일로 확인): `Saved/RL/ghost_request.txt`가 `s1/episodes/index.tsv`(00:23 생성)를 가리켰고, 그 에피소드는 FirstStage 코스의 단계 1(시작 (0, 0.6, 0), 36~48물리 스텝 = 0.6~0.8초, 2.4 m 전진 후 도달)이었다. 고스트는 기록된 월드 좌표를 그대로 재생하므로 학습 구역 씬에서는 맵 중앙에서 짧게 움직이고 끝난다. 에피소드 파일에 씬 정보가 없어 알아챌 수 없었다.
- 겹친 문제: 02:09에 같은 실행 이름 `s1`로 2048스텝 구역 학습을 다시 해서 `final.zip`·`run_info.json`·`status.json`이 덮어써졌고 `s1` 폴더에 FirstStage 체크포인트(25k~100k)와 구역 체크포인트(2048)가 섞였다. 사용자는 이 폴더를 지우지 않았고 나도 지우지 않았다(새 이름 사용을 권한다).
- 같은 시각의 관찰: 실시간 보기 상태(`live/state.txt`)의 에피소드는 `max_steps`, 진행 0, 보상 -5.0(= -0.01 × 500)로 슬라임이 움직이지 않았다. 2048스텝만 학습한 정책을 결정적으로 평가한 것으로 추정한다(거의 학습되지 않은 정책은 평균 행동이 0에 가까워 가만히 있을 수 있다). 환경 결함이 아니다(같은 시각 학습 통계는 평균 진행 12 m).
- 수정(모두 미실행):
  - 서버를 띄울 때 `Saved/RL/server_scene.txt`에 씬 이름을 적는다. `train`은 `run_info.json`에 `scene`과 `stage`를 기록하고, `eval`은 학습한 씬과 평가하는 씬을 출력한다.
  - `rollout`이 `index.tsv` 첫 줄에 `# scene=<씬>`을 적는다. 학습 환경은 `live/scene.txt`에 학습 중인 씬 이름을 적는다.
  - `SlimeGhostSystem`이 F4 시작과 실시간 보기 전에 에디터의 현재 씬 이름(`Scene::GetName()`)과 태그를 비교한다(같거나 한쪽이 다른 쪽을 포함하면 같은 씬으로 본다). **다르거나 태그가 없으면 재생하지 않고** 로그와 `ghost_status.txt`/`live_status.txt`에 이유를 남긴다. 씬 태그가 없는 옛 index는 재생하지 않는다.
  - `slime_rl_ctl.py train`은 이미 있는 실행 이름이면 시작하지 않는다. 패널은 같은 이름이면 학습 시작을 막고 이유를 보여 주며, 학습 중(status가 running이고 최근 갱신)에는 평가·굴리기·연결 확인을 막는다(서버는 클라이언트를 하나만 받는다. 이전에 연결 확인이 응답 없이 끝난 것이 학습 중이었기 때문이다). 에피소드 탭에 기록한 씬과 서버 씬을 보여 주고 다르면 경고색으로 표시한다.
- 확인하지 못한 것: PIE 사본의 씬 이름이 원본과 같은지(다르면 일치 검사가 재생을 막을 수 있다. 막히면 에디터 씬 이름이 상태 메시지에 나오므로 알 수 있다).

### 9.24 빠른 도달 보너스와 성적순 필터 (2026-12-01, 코드 작성만, 빌드·실행 미확인)

- 사용자 요청: 성적순 필터를 추가하고, 에피소드 한도(스텝 제한)까지 남은 스텝마다 보너스를 줘서 빨리 도달하면 점수를 더 주게 한다.
- **빠른 도달 보너스**: 목표에 닿으면 `GoalReward(100) + time_bonus × (max_steps - 사용한 행동 수)`를 준다. `stage.cfg`의 `time_bonus`로 정하고 코스 씬 기본값은 0이라 기존 동작은 그대로다. 구역 프리셋(`zone_move`, `zone_random`)은 0.1이다(`max_steps` 500이면 즉시 도달 +50, 170행동에 도달 +33, 400행동에 도달 +10). 도달하지 못하면 보너스가 없다. 매 스텝 -0.01 페널티와 비슷한 방향이지만, 도달하지 못한 에피소드는 벌하지 않아 탐색을 덜 막는다. 에이전트는 남은 스텝 수를 관측하지 못하므로(관측 40차원 유지, 이전 정책과 호환) 보너스는 "더 짧은 경로가 이득"이라는 신호로만 작용한다. `info`에 `steps`(사용한 행동 수)가 추가되었고 학습 상태에 `mean_goal_steps`(최근 50 에피소드 중 도달한 것의 평균 행동 수), TensorBoard에 `slime/goal_steps`, 평가에 "mean actions to reach the goal"가 나온다. 점수(`score`)는 거리 기준 0~100 그대로다(보상에는 보너스가 들어가고 점수에는 들어가지 않는다).
- **실시간 보기 필터**(학습 서버 `SlimeEnvironment`가 적용): `Saved/RL/live_filter.txt`(`best`, `goal`, `min_score`)를 1초에 한 번 읽는다. `goal=1`은 목표에 닿은 에피소드만, `min_score=N`은 점수 하한, `best=1`은 0.4초 최신 표본 대신 **1초 구간마다 보상이 가장 높은 에피소드**를 남긴다(성적순 선택). 필터를 통과한 것만 live 링에 들어가므로 에디터에는 조건에 맞는 에피소드만 보인다. 패널 에피소드 탭의 체크박스·슬라이더가 이 파일을 쓴다(`slime_rl_ctl.py live-filter`도 같다).
- **F4 비교 필터**: `rollout`이 체크포인트마다 N번 굴리고 **보상 상위 K개만** 남긴다(나머지 파일은 삭제). 라벨의 번호는 성적 순위(0이 최고)다. 패널의 "체크포인트당 굴릴 횟수"(기본 6)와 "상위 몇 개만 남김"(기본 2).
- 주의: 보상에 보너스가 들어가서 이전 실행(`zone1` 등)의 보상 값과 직접 비교할 수 없다. 새 실행 이름으로 학습한다. 서버를 다시 시작해야 새 코드가 적용되고, `time_bonus`는 단계를 다시 적용해야(또는 서버 시작이 `zone_move`를 새로 복사해야) 들어간다. 이미 `Saved/RL/stage.cfg`가 구역 단계면 서버 시작이 덮어쓰지 않으므로 패널에서 단계를 다시 **적용**해야 한다.
- 미확인: 모든 것(빌드 전). 보너스 크기(0.1)가 적절한지(너무 크면 위험한 지름길을 택할 수 있고 너무 작으면 효과가 없다)는 학습 결과(`mean_goal_steps`가 줄어드는지)로 판단해야 한다.

### 9.25 장애물 회피 학습 준비: 레이 관측과 무작위 박스 (2026-12-01, 코드 작성만, 빌드·실행 미확인)

- 배경: 사용자가 학습 구역 씬에 `Cube`(0, 1.9, 0, 4x4x4)를 추가했다. 시작점(-16.4, -16.4)과 골(16.4, 16.4)을 잇는 대각선 한가운데다. 서버 프로세스는 06:14:23에 시작했고 씬 파일은 06:21:24에 수정되어, 서버는 큐브가 없는 옛 씬으로 돌고 있었다(서버는 시작 때 씬을 한 번 읽는다. 씬을 고치면 서버를 다시 시작해야 한다). 06:22 평가가 전부 같은 보상(144.33)으로 직행해 `goal`이었던 것이 그 증거다. 또한 관측에 주변 정보가 없어서 큐브가 길을 막아도 에이전트는 접촉하고 나서야 알 수 있다.
- 사용자 요청: 큐브를 피하는 방법, 그리고 에이전트를 실시간으로 변하는 환경에서 돌려 판단·우회·빠른 길 찾기를 보는 것. 합의한 순서는 1 장애물 감지(레이) → 2 무작위 장애물 학습 → 3 에디터에서 정책이 직접 조종(Agent Play) → 4 움직이는 장애물 → 5 필요하면 기억/계획기. 이번에는 1+2(박스만)를 작성했다.
- **레이 관측**: 관측 40 → 56차원. 슬라임 중심에서 수평 16방향(월드 +x에서 +z 쪽으로 22.5° 간격)으로 `PhysicsSystem::Raycast`를 쏴서 8 m 안의 가장 가까운 충돌체까지 거리/8(0~1, 없으면 1)을 관측 끝에 붙인다(자기 자신은 무시). 앞의 40개는 그대로다. 옛 정책(40차원)은 로드되지 않으므로 새 실행 이름으로 학습한다(`eval`과 `rollout`은 로드 실패 이유를 안내한다). 행동은 월드 축 기준이고 카메라 yaw가 0이라 레이와 행동의 방향이 일치한다.
- **무작위 박스**: `stage.cfg`의 `obstacles=min,max`, `obstacle_size=min,max`, `obstacle_height`, `obstacle_clearance`, `obstacle_area`(없으면 `goal_area`)로 켠다. Reset마다 이전 박스를 지우고 새로 만든다(`RL_Obstacle` 엔티티: 트랜스폼 스케일이 곱해지는 기본 1x1x1 박스 콜라이더). 이 엔진의 물리는 매 스텝 ECS 콜라이더와 월드 행렬을 직접 읽고 레이캐스트도 콜라이더를 직접 순회하므로(`PhysicsSystem.cpp`), 만들거나 옮기면 바로 충돌과 레이에 반영된다고 코드로 확인했다. 박스는 시작점·목표에서 `obstacle_clearance`만큼 떨어지고 씬에 원래 있던 구조물(예: 가운데 큐브) 위에 겹치지 않는다(중심과 네 모서리 아래로 쏜 레이가 바닥 높이를 넘는 것에 맞으면 제외, 40번 시도). 무작위 골도 같은 검사로 큐브 위를 피한다. 씬의 `Cube`는 그대로 남아 영구 장애물이 된다(순수 무작위로 하려면 씬에서 지우거나 끈다).
- **고스트 표시**: 학습은 헤드리스라 무작위 박스가 에디터 씬에 없다. 그래서 에피소드 파일에 `# goal=x,y,z`와 `# obstacles=cx,cy,cz,hx,hy,hz;...` 줄을 남기고(기존 `#` 줄은 기존 로더가 무시한다), 고스트가 그 배치를 고스트 색의 와이어 박스와 목표 구로 그린다(F4와 실시간 보기). 이렇게 하지 않으면 보이지 않는 장애물을 돌아가는 것처럼 보인다.
- 프리셋: `zone_obstacles_easy`(박스 1~2개, 변 1.5~3 m, 600행동), `zone_obstacles`(1~5개, 변 1.5~4 m, 700행동). 둘 다 `zone_random`처럼 골 무작위(-15..15, 시작점에서 12 m 이상)와 `time_bonus=0.1`.
- 사용(패널): 모듈·서버 Rebuild → 제어 탭 서버 **다시 시작**(씬 반영) → 단계 `zone_obstacles_easy` **적용** → 연결 확인(관측 56 확인) → 새 실행 이름으로 학습 → 평가 → 체크포인트 굴리기와 실시간 보기로 와이어 박스를 보며 확인. 쉬운 단계가 풀리면 `zone_obstacles`로 넘어간다.
- 미확인(모두 빌드 전): 레이 16개와 박스 생성·삭제가 학습 속도에 주는 영향, 엔티티 생성·삭제를 수십만 번 반복했을 때 메모리 증가 여부(이전 측정은 리셋만 500회였다), 새로 만든 콜라이더가 첫 관측 레이에 바로 잡히는지(활성 플래그 계산 시점), 슬라임이 박스 벽면에 붙거나 올라타는 동작(Ctrl과 점프가 마스크로 막혀 있다), 필요 학습 스텝. 반사적 정책(현재 관측만 보는 정책)이라 막다른 골목(U자)에서는 맴돌 수 있다.

### 9.26 "쉬운 단계에서 학습 후 어려운 단계 평가"가 실제로는 적용되지 않았던 문제 (2026-12-01, 사용자 질문 + 파일 조사, 패널 수정은 빌드·실행 미확인)

- 사용자 질문: 쉬운 장애물 단계에서 학습하고 어려운 단계로 바꿔 바로 정책 평가했더니 못 푸는데, 평가가 에피소드 재생이라 못 푸는 것인가.
- 답: **평가는 재생이 아니다.** `eval`은 학습 서버에서 정책이 매 스텝 관측을 보고 행동을 정하며 새로 굴리는 것이다(결정적 정책, 단계 설정이 만드는 무작위 배치를 매 에피소드 새로 뽑는다). 재생은 에디터의 F4 비교와 실시간 보기뿐이며 에디터에서 정책이 직접 판단하는 경로는 아직 없다(Agent Play, 합의한 3단계).
- 그러나 이번 경우는 평가 결과 자체가 없었다(`Saved/RL` 조사):
  - `stage.cfg`는 02:08 이후 바뀌지 않았고 내용이 `zone_move`(장애물·time_bonus 없음)다. 패널 로그에 단계 적용 기록이 없고 서버 로그의 "Stage loaded"도 장애물 없는 설정이다. 즉 쉬운·어려운 장애물 단계는 어느 쪽도 적용되지 않았고, 최신 실행 `s8`(관측 56, 20480스텝, 최근 50 에피소드 도달률 0.7, 평균 도달 행동 수 267)은 장애물 없는 빈 구역에서 학습한 것이다.
  - `s8/eval.log`는 `ConnectionResetError`로 끝났다(서버가 평가 도중 연결을 끊음. 패널 로그에 직후 서버 종료 기록이 있어 서버를 끄거나 다시 시작한 것으로 보이나 확정하지 못했다).
  - 최근 실시간 보기 에피소드는 `max_steps`로 끝나고 진행 45.03 m(시작 거리 46.4 m, 목표 반경 1.2 m 밖 약 1.3 m)였다. 골 근처에서 맴돌다 반경 안에 들어가지 못하는 패턴일 수 있다(아직 확인하지 않음).
- 원인 후보(패널): 단계 목록과 씬 목록을 패널이 처음 열릴 때 한 번만 읽어, 그 뒤에 추가한 프리셋(`zone_obstacles*`)이 콤보에 나타나지 않았을 수 있다. 폴더 수정 시각이 바뀌면 목록을 다시 읽고(선택한 씬·단계는 이름으로 유지) 있도록 고쳤다. 단계를 적용한 뒤에는 제어 탭의 "현재" 줄이 프리셋의 설명(첫 줄)으로 바뀌는지 확인하면 된다.
- 해석 주의: 쉬운 단계로 학습한 정책을 더 어려운 단계(박스 1~5개)에서 평가하는 것은 일반화 시험이다. 학습에서 본 적 없는 배치와 개수에서는 도달률이 떨어지는 것이 정상일 수 있다.

### 9.27 이어 학습 (2026-12-01, 코드 작성만, 빌드·실행 미확인)

- 목적: 쉬운 단계에서 학습한 정책으로 어려운 단계를 이어서 학습한다(커리큘럼). 지금까지는 단계마다 정책을 처음부터 학습했다.
- `train_slime_ppo.py train <스텝> <실행 이름> <간격> [이어받을 실행[:체크포인트 스텝]]`: 이전 실행의 `final`(또는 `ckpt_<스텝>`) 정책과 관측 정규화 통계(`VecNormalize`)를 불러와 이어서 학습한다. 정규화 통계는 `training=True`로 새 환경에 맞춰 계속 갱신하고, 새 실행의 스텝은 0부터 센다(체크포인트와 상태 파일은 새 실행 폴더에 저장). 하이퍼파라미터는 불러온 정책의 것을 쓴다. `run_info.json`에 `from`을 기록한다.
- 관측 크기가 같아야 한다. 장애물 레이가 없던 40차원 정책은 56차원 서버에서 이어 학습할 수 없고, 이 경우 이유를 알리며 종료한다. 이어받을 파일이 없어도 시작하지 않는다.
- `slime_rl_ctl.py train`이 이어받을 실행 인자를 전달한다. 패널 제어 탭 학습 구역에 "이어받을 실행" 콤보(최종 정책이 있는 실행 목록)와 "이어받을 체크포인트 스텝"(비우면 최종)이 생겼고, 고른 실행의 씬·관측 크기·단계 설명을 보여 준다. 실행 이름은 여전히 새 이름이어야 한다.
- 권장 사용: `zone_obstacles_easy`에서 학습 → 단계를 `zone_obstacles`로 바꿔 적용 → 새 실행 이름으로 학습하되 이어받을 실행을 쉬운 단계 실행으로 지정.
- 미확인: 모두 실행 전. 이어 학습의 효과(어려운 단계의 수렴 속도와 도달률)는 학습으로 확인해야 한다. 정책이 새 환경에 적응하며 앞의 기술을 잊을 수 있다(쉬운 단계 성적을 평가로 다시 확인할 것).

### 9.28 남은 작업 정리 (2026-12-01, 작업 일시 중단 시점의 기록)

- 이 시점까지 작성한 코드(레이 관측, 박스 장애물, 속도 보너스, 실시간 보기, 이어 학습, 패널 개편, 플러그인 자동 재로드)는 **모두 빌드·실행 전**이다. 다음 작업을 재개할 때 가장 먼저 확인할 것은 다음과 같다.
  - 빌드: ProjectSlimeModule, SlimeRLServer, SlimeRLMonitor(Debug/Release 패키지 각각), 에디터(PluginHost 변경). 서버는 재시작해야 새 씬·단계를 읽는다.
  - 로캘: `Editor.PluginManager.csv`에 추가한 두 행을 English/Korean.json으로 재생성(변환 파이프라인).
  - 동작 확인: 관측 56차원 서버 연결, 장애물 생성·삭제 반복 시 성능과 메모리 증가, 새로 만든 충돌체가 리셋 직후 첫 관측 레이에 보이는지, 이어 학습 시작, 패널 플러그인 재빌드 자동 재로드와 승인 흐름, 패널 재로드 시 상태 보존.
- 학습 절차(패널): `zone_obstacles_easy` 적용 → 새 이름으로 학습 → 도달률이 오르면 `zone_obstacles` 적용 후 이전 실행에서 이어 학습 → 두 단계 모두 평가해 망각 여부 확인.
- 미조사 관찰: `s8`에서 목표 반경(1.2 m) 바로 밖(약 1.3 m)에서 `max_steps`로 끝나는 에피소드가 많았다. 골 근처 맴돌기 가능성이 있으며 원인은 확인하지 않았다(목표 근접 보상 형태, 반경, 속도 보너스와의 상호작용 후보).
- 알려진 빈틈: 에디터 고스트의 씬 태그는 씬 이름만 비교한다(서버가 씬을 읽은 뒤 씬 파일이 바뀐 경우 구분 못 함). 서버는 시작 시 씬을 한 번만 읽는다.
- 합의했으나 시작하지 않은 단계:
  1. (3단계) 에디터 Agent Play: 정책 서버 + 게임 쪽 에이전트 시스템(관측 빌더 재사용), 패널 토글. 변하는 환경에서 정책이 실시간 판단하는 모습을 보는 목적.
  2. (4단계) 움직이는 장애물: 레이 변화량 또는 프레임 스택 관측이 필요할 수 있음.
  3. (5단계) 반응형 정책이 막다른 길에서 정체하면 기억(LSTM) 또는 경로 계획 도입.
- 이전 목록의 보류 항목: 단계 자동 승급, 중간 시작 위치/역방향 커리큘럼, 코스 후반용 G 스윙·슬링샷·카메라 행동, 병렬 서버/환경, 다중 에이전트 실시간 물리(입력 계층 리팩터링 필요), 씬·JSON 외부 수정 핫리로드(`DevelopmentPriorities.md` P4에 기록).
