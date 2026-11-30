# 애니메이션 레이어와 마스크 사용 가이드

기본 동작(걷기, 상태머신) 위에 몸의 일부(예: 상체)만 다른 동작을 덮어 재생하는 방법과, 이 기능이 만들어진 과정을 정리한다.
세부 개발 단계는 `AnimatorGraphPlan.md`, 작업 이력은 `ImplementationLog.md`(2026-11-30 항목들)를 따른다.

## 1. 개념

- **레이어**: `AnimatorComponent.layers`의 한 항목이다. 이름, 가중치(`weight`), 마스크(`mask`), 클립(`clip`), 재생 설정(`playRate`, `isLooping`, `isPlaying`, `currentTime`)을 가진다.
- **마스크(`BoneMask`)**: `rootBoneName`과 그 자손(`includeChildren`)에만 레이어를 적용한다. 본마다 가중치(`boneWeights`)로 만들어 둔다.
- **합성 순서**: 기본 포즈(상태머신 또는 `currentClip`)를 먼저 만든 뒤, 재생 중인 레이어를 마스크 본에만 덮어쓴다(`ApplyAnimatorLayers`). 상태머신이 있어도 레이어는 그 위에 얹힌다.
- **레이어가 적용되는 조건**: `isPlaying == true`, `weight > 0`, `clip` 지정, 마스크 루트 본이 스켈레톤에 존재.
- **`rootBoneName`이 비어 있으면 레이어는 아무 영향도 주지 않는다.** 전신에 적용하려면 루트 본(Hips 등)을 지정하고 `includeChildren`을 켠다.
- 비루프 레이어(`isLooping` 끔)는 한 번 재생한 뒤 마지막 포즈로 굳는다. 끝내려면 `StopLayer`나 `weight` 0을 쓴다.

## 2. 사용법

### 2.1 레이어 만들기 (인스펙터, 애니메이터 그래프 패널)
1. Animator 컴포넌트의 Layers에 레이어를 추가한다. 애니메이터 그래프 패널의 Layers 탭에서도 같은 항목을 편집한다(에디터 모드에서는 미리보기 모델의 Animator, PIE에서는 선택한 엔티티의 Animator).
2. `clip`, `mask.rootBoneName`(본 목록에서 고른다), `includeChildren`, `isLooping`을 설정한다.
3. 상시 적용이면 `weight` 1과 `isPlaying` 켬. 이벤트로 켜려면 `weight` 0과 `isPlaying` 켬으로 두고 아래 방법으로 제어한다.
4. 그래프 패널의 "처음부터 재생" 버튼으로 미리보기에서 레이어를 다시 시작한다.

### 2.2 블루프린트에서 제어
| 노드 | 동작 |
|---|---|
| `Animator.PlayLayer(layerName, weight)` | 이미 만들어 둔 레이어의 clip·mask를 유지한 채 `currentTime=0`, `isPlaying=true`로 처음부터 재생한다. 없는 이름이면 아무 일도 하지 않는다. |
| `Animator.SetLayerWeight(layerName, weight)` | 가중치만 바꾼다. 서서히 섞으려면 반복 호출한다. |
| `Animator.StopLayer(layerName)` | 재생을 멈추고 시간을 0으로 돌린다. 다시 켜는 노드는 `PlayLayer`다. |
| `Animator.GetLayerWeight(layerName)` | 현재 가중치를 읽는다. |

### 2.3 타임라인에서 제어 (레이어 노티파이)
1. 노티파이 트랙에서 우클릭 메뉴의 "애니메이터 레이어 노티파이 추가"를 고른다. 마커는 녹색이다.
2. 상세 패널에서 설정한다.
   - `LayerName`: 대상 레이어 이름.
   - `LayerClipName`: 모델의 클립 이름. 비우면 Animator의 같은 이름 레이어가 가진 클립을 쓴다.
   - `LayerMaskRoot`: 마스크 루트 본(자손 포함). 비우면 레이어의 마스크를 그대로 쓴다.
   - `LayerWeight`, `LayerLooping`.
   - `Duration`: 0보다 크면 그 시간 뒤에 `StopLayer`로 멈춘다. 0이면 클립이 끝날 때까지(루프면 계속).
3. 같은 이름의 레이어가 Animator에 없으면 노티파이가 만든다. 클립이 어디에도 없으면 재생하지 않고 `Layer notify ... has no clip` 경고를 남긴다.
4. 작성 클립이 있는 타임라인에서도 레이어가 적용된다.

### 2.4 페이드 인/아웃
- 레이어 노티파이의 `LayerFadeIn`(초)은 가중치를 0에서 `LayerWeight`까지 올린다. `LayerFadeOut`(초)은 `Duration` 끝에서 가중치를 0으로 내리고 멈춘다. 페이드 아웃은 `Duration`이 0보다 클 때만 쓰며, 시작은 `Duration - LayerFadeOut`이다.
- 코드에서는 `RestartLayer(name, weight, fadeInSeconds)`, `FadeLayer(name, target, seconds, stopAtEnd)`를 쓴다. `SetLayerWeight`, `StopLayer`, `PlayLayer`는 진행 중인 페이드를 취소한다.

### 2.5 확인 순서
1. 마스크 루트를 전신 루트 본으로 두고 레이어가 적용되는지 먼저 본다.
2. 상체 본으로 좁혀 하체는 기본 동작, 상체만 레이어 동작인지 본다.
3. `includeChildren`을 끄고 본 하나만 따르는지, 재생 중 `rootBoneName`을 바꿔 범위가 즉시 바뀌는지 본다.
4. `weight` 0.5에서 섞이는지, `Duration` 끝에서 원래 동작으로 돌아오는지 본다.
5. 비교가 쉽도록 기본 동작은 Idle처럼 정적인 동작, 레이어는 큰 동작(손 흔들기, 공격)을 쓴다.

## 3. 작업 과정 요약 (2026-11-30)

| 단계 | 내용 | 주요 위치 |
|---|---|---|
| 결함 수정 | 마스크 설정(`rootBoneName`, `includeChildren`)과 스켈레톤이 바뀌어도 `boneWeights`가 다시 만들어지지 않던 문제를 `EnsureWeights`로 고쳤다. | `BoneMask.h`, `AnimatorPoseUpdate.cpp` |
| 자동 검사 | 마스크 가중치, 마스크 합성, 레이어 API, 레이어 스키닝, 노티파이를 수치로 검사한다. | `Engine/examples/AnimationLayerCheck.cpp`, `Engine/CMake/Checks.cmake` |
| 본 이름 선택 | 본 이름 필드를 목록에서 고르게 했다(`META("BoneName", true)`, `DrawBoneNameCombo`, 스켈레톤 스코프). 마스크 루트(`std::wstring`)도 대상이다. | `BoneNamePicker.h`, `ReflectionPropertyDrawer.cpp`, `InspectorPanel.cpp` |
| 레이어 제어 | `RestartLayer`, `Animator.PlayLayer` 노드, 타임라인 `AnimatorLayer` 노티파이를 추가했다. | `AnimatorComponent.h`, `GraphGameplayLibrary.h`, `ActionTimelineAsset.h` |
| 타임라인 합성 | 레이어 적용 루프를 `ApplyAnimatorLayers`로 분리해 `UpdateAnimatorSkinning`과 타임라인 시스템, 타임라인 패널 미리보기가 같이 쓴다. | `AnimatorPoseUpdate.*`, `ActionTimelineSystem.cpp` |
| 미리보기 | 타임라인 패널 미리보기에서 레이어를 얹어 보여 주고, 그래프 패널 Layers 탭에 "처음부터 재생" 버튼을 넣었다. | `AnimationTimelinePanel.cpp`, `AnimatorGraphPanel.cpp` |

설계 결정:
- 본은 인덱스가 아니라 **이름**으로 저장한다. 스켈레톤이 바뀌어도 저장 포맷이 변하지 않는다.
- 레이어 노티파이는 클립·마스크를 스스로 지정할 수 있게 해서 타임라인 미리보기와 런타임이 같은 함수(`StartAnimatorLayerNotify`)로 같은 결과를 만들게 했다.
- 노티파이 열거값은 저장값이 정수이므로 끝에만 추가한다.

## 4. 검증 상태

- 확인함(사용자 보고): Engine·Editor 컴파일과 링크, 전체 자동 테스트 통과, 애니메이터 그래프 패널 미리보기에서의 레이어 합성, PIE에서의 레이어 동작.
- 확인함(2026-12-01): 레이어 페이드 인/아웃(`AnimationLayerCheck`, 타임라인 패널).
- 확인하지 못함: 타임라인 패널 미리보기에서의 레이어 합성과 `Duration` 끝 정지, 타임라인 `playRate` 변경 시 레이어 속도, 상태머신 전환 중의 레이어 합성, 루트모션을 켠 모델에서 루트 본 마스크의 영향. 이 항목들은 확인하는 대로 `ImplementationLog.md`에 반영한다.

## 5. 알려진 한계

- 마스크 루트가 비면 레이어가 적용되지 않는다(전신 적용이 아님).
- 타임라인 `playRate`는 레이어 진행 속도에 반영되지 않는다.
- 타임라인 패널 미리보기는 시크로 건너뛴 구간의 노티파이를 발동하지 않는다(다른 노티파이와 같다). 재생해서 지나갈 때만 시작한다.
- 그래프 패널의 레이어는 미리보기 모델을 바꾸면 사라진다(레이어가 모델 엔티티의 컴포넌트에 있다).
- 코드의 `AnimatorComponent::PlayLayer`로 새 레이어를 만들면 마스크가 `Spine`으로 고정된다.
- 루트모션을 켠 경우 레이어 적용 뒤 루트 본 값이 초기화되므로 루트 본에 마스크를 걸면 레이어의 루트 이동이 사라질 수 있다.
- `InspectorPanel` 밖에서 `ReflectionPropertyDrawer`로 그리는 편집기에는 본 목록 스코프가 없어 텍스트 입력으로 남는다.
