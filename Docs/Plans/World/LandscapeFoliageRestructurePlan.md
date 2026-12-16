# 랜드스케이프·터레인 식생 및 절차적 생성 개편 계획

2026-12-12 기준은 `main`의 `72e67f12`와 로컬 작업 트리다. 사용자 요청으로 M2 성능 검증보다 구조 개편을 먼저 진행한다. 단계 0의 재현 조건, 단계 1의 호환 입력, 단계 2의 고정 방향 원본 LOD2와 2A의 월드 타일 미리보기·적용 경로, 3단계의 배치·드로우 해시 분리, 4단계의 식생 그림자 정책을 작성했다. 2026-12-13 사용자가 3단계까지의 빌드·테스트 통과를 보고했다. 같은 날 4단계 빌드·테스트 통과도 보고되었다. M2와 각 단계의 Editor 실환경 판정, 4단계 비용 측정은 열려 있다. 2026-12-13 Editor 확인에서 원거리 LOD2 카드가 줄무늬로 보였고, 목표 화면을 위해 [카메라 주변 셀 생성](#8-카메라-주변-셀-생성과-원거리-잔디-2026-12-13-결정)으로 방향을 정했다.

## 1. 목표와 범위

**랜드스케이프가 어디에 얼마나 배치할지 정하고, 식생 타입 에셋이 각 변형을 어떻게 그릴지 소유한다.** 타일은 지형 원본을 유지하고, 배치와 드로우 소스는 타일의 데이터를 읽어 생성한다. 첫 완료 사례는 기존 `BL_Terrain`의 Quixel 잔디 A·B·C를 한 식생 타입으로 구성하고, 같은 배치가 원본 LOD의 UV·머티리얼·바닥 접점을 유지한 채 전환되는 것이다.

- 이번 범위는 식생 타입, 랜드스케이프와 단독 터레인의 배치 규칙, 생성된 배치의 수명, 렌더·그림자 제출, 기존 씬의 전환이다.
- 절차적 제작의 첫 목표는 시드와 레시피에서 높이·바이옴 가중치·지형 속성을 생성하고, 그 결과로 잔디·관목·정적 바위의 배치를 만드는 것이다. 에디터에서 미리보기·적용·저장한 결과를 PIE와 Client에서 사용할 수 있어야 한다.
- 타일 좌표·높이맵·스플랫·속성과 `.bamterrain` 포맷은 기존 계약을 사용한다. 충돌·내비게이션은 기존 지형 데이터 경로를 유지한다. 수면의 배치 제외 의미도 유지한다.
- 수동 Scatter 브러시, 상호작용 나무, 일반 엔티티용 ModelRenderer M3, VT, 파도·부력은 별도 계획에서 다룬다. 빌보드는 원본 한 장의 저작 데이터를 처리하는 범위에서 시작한다.

## 2. 근거와 현행 상태

### Notion에서 이어받는 결정

| Notion 근거 | 반영 내용 |
| --- | --- |
| [24 · World & Environment](https://app.notion.com/p/43190b2f7c8f811fbe08db31d8704613) | `LandscapeComponent`는 공유 설정의 단일 소유자다. 타일의 좌표·높이·스플랫·속성·인접 경계는 기존 규약을 유지한다. |
| [16 · Model/Foliage](https://app.notion.com/p/43190b2f7c8f81479b4fc8a2a00d1dbc) | 배치 하나의 파트는 로컬 변환과 공통 경계·피킹 ID를 공유한다. 모델 파트 추출 오류는 호출자의 기존 출력을 보전하며, 선택을 검증할 때 생성 세대를 확인한다. |
| [35 · Architecture Renewal](https://app.notion.com/p/43390b2f7c8f8123af64d1003819f7f0) | 지형 원본과 렌더링·물리·내비게이션 파생 데이터를 구별한다. 기존 기능의 호환 경로와 구조 이행을 단계로 나눈다. 전면 개편 전체는 제안 상태다. |
| [FP-01 · PCG](https://app.notion.com/p/43190b2f7c8f81cc95d2da853cacce30) | Terrain 레시피와 바이옴은 관련 기반이다. 시드 기반 후보 생성, 필터와 출력 연결을 이번 지형 제작 흐름에 적용한다. 범용 그래프·볼륨·런타임 생성은 기존 연구의 후속 후보로 둔다. [Git의 FP-01 원문](../../Research/ExpansionPlan/BamEngineFeatureExpansionPlans-2026-11-26.md#fp-01) |
| [FP-02 · Foliage / Scatter](https://app.notion.com/p/43190b2f7c8f81d7a953ff7d7064b186) | 재사용 타입과 공간 단위 인스턴스는 기존 식생 계획과 통합한다. 수동 배치·삭제, 개별 충돌과 엔티티 승격은 연구 항목의 후속 범위다. [Git의 FP-02 원문](../../Research/ExpansionPlan/BamEngineFeatureExpansionPlans-2026-11-26.md#fp-02) |

[Notion 문서 운영 정책](https://app.notion.com/p/43190b2f7c8f81c68d33d0e561022dd7)에 따라 위 페이지는 결정과 배경의 출처로 사용한다. 이행·저장·실행·검증 계약은 Git에서 관리한다.

### 현재 코드에서 확인한 경계

| 영역 | 확인 내용과 개편 이유 |
| --- | --- |
| 공유 설정 | [랜드스케이프 구조 계획](LandscapeRestructurePlan.md#44-공유-설정-전파)은 변경 시 전파를 설계했다. `TerrainSystem`이 매 프레임 `SyncLandscapeTiles`를 호출한다. 3단계부터 연결된 타일의 `FoliageLayers`는 값이 다를 때만 복사한다. [동기화 코드](../../../Engine/Source/Terrain/Private/TerrainUtility.cpp#L997) |
| 배치와 표현 | `TerrainFoliageLayer`에 대상 지형 슬롯·밀도·경사·시드와 모델·변형·머티리얼·LOD가 함께 있다. 현재 `ModelVariants`가 있으면 한 배치에 변형 하나를 고르며, 빈 목록의 전체 모델 경로도 존재한다. 레이어마다 같은 변형·카드 설정을 반복 편집해야 하고 배치 설정과 렌더 리소스 변경이 재생성 시점에서 섞일 수 있다. [레이어 정의](../../../Engine/Source/Terrain/Public/TerrainComponent.h#L118) · [현재 모델 식생 계획](ModelAndFoliageMeshPlan.md#모델-변형-배치) |
| 절차적 지형 | `EvaluateProceduralRecipe`가 노이즈·침식 등 고정 연산 목록을 평가하고, `ApplyBiomeAutoSplat`이 높이·경사로 스플랫과 속성을 작성한다. `GenerateWorldProceduralTiles`는 소속 타일을 순회하며 높이와 자동 스플랫을 적용한 후 지형 경계를 동기화한다. L6 문서의 `TerrainGraphAsset`과 FP-01의 범용 PCG 그래프는 이번에 확인한 생성 경로에서 발견되지 않았다. [L6 계획](TerrainLandscapeAdvancementPlan.md#phase-l6-procedural-landscape-making-비파괴-절차적-지형-제작) · [생성 코드](../../../Engine/Source/Terrain/Private/TerrainUtility.cpp#L4123) |
| 원본 LOD | Quixel `rbojr`의 A·B·C에는 각각 LOD0·1·2가 있다. 원본 glTF의 `extras.lod.index`와 `extras.lod.mesh`가 연결을 명시하고 마지막 메시의 UV가 아틀라스에서 자기 영역을 읽는다. 현재 모델 식생은 모델 LOD1과 레이어 또는 변형의 생성 쿼드를 사용한다. 임포터의 최종 저장 단계는 `LODLevel`·`OriginalMeshIndex`가 제공하는 메시를 연결하므로, 원본 glTF 메타데이터가 그 단계까지 보존되는지는 별도로 대조한다. [임포터 연결](../../../Editor/Source/AssetManager/Importer/Private/ModelImporter.cpp#L920) · [식생 드로우 생성](../../../Engine/Source/Terrain/Private/TerrainUtility.cpp#L3251) |
| 고밀도 | 배치 생성은 지형 타일의 레이어당 4096개에서 순회를 멈춘다. 타일 전체에 후보가 충분한 조건에서는 순회 후반에 밀도 편차가 생길 수 있다. 별도로 12월 12일 로그의 고정 20MiB 업로드 버퍼 초과는 방향광 그림자 캐스케이드에서 발생했다. 로컬 소스에 페이지 확장이 들어갔지만 고밀도 재현과 그림자 비용 감소는 아직 확인되지 않았다. [배치 생성](../../../Engine/Source/Terrain/Private/TerrainUtility.cpp#L3760) · [구현 기록](../../History/ImplementationLog.md) |

이전 모델 계획의 A·B·C 동시 제출 설명은 전체 모델을 쓰는 경로에 해당한다. 변형 목록이 설정된 경로에는 최신 구현 기록을 적용한다. 이번 조사는 정적 코드와 확인 가능한 로그에 근거한다.

## 3. 제안하는 구조

| 소유자 | 소유하는 데이터 | 경계 |
| --- | --- | --- |
| `LandscapeComponent` | 타일 격자와 공유 표면 설정, 식생 타입 참조와 배치 규칙 목록 | 대상 스플랫 슬롯, 최소 가중치, 높이·경사, 밀도, 회전·스케일, 정렬, 시드. 단독 `TerrainComponent`는 자체 규칙으로 같은 배치 경로를 사용한다. |
| `TerrainComponent` | 좌표와 높이·스플랫·속성 및 타일 런타임 캐시 | 지형 원본에서 월드 배치의 위치·법선과 구멍·수면 제외 여부를 얻는다. 스트리밍으로 타일이 내려가면 생성 상태를 해제한다. |
| 절차적 생성 레시피 | 시드, 높이 연산, 바이옴·표면 규칙과 연결할 배치 규칙 | 랜드스케이프에서 참조할 수 있는 재사용 저작 입력이다. 선택한 범위의 타일 결과를 생성하며, 미리보기와 적용된 지형의 수명을 구분한다. |
| 식생 타입 에셋 | 정적 모델 또는 메시, 변형별 파트·LOD·재질·바람과 그림자 기본 설정 | `FoliageTypeAsset`은 이름 후보다. 변형은 자기 근거리·중거리·원거리 표현을 함께 소유한다. 다른 랜드스케이프에서 같은 에셋을 참조할 수 있다. |
| 식생 배치·렌더 런타임 | 생성된 위치·변형 식별자·피킹 세대, 배치 경계와 드로우 소스 | 한 배치 지점의 변형 선택을 유지한다. 기존 `FoliageDrawSource`와 CPU/GPU 경로로 제출한다. 기존 지형 청크와 별도인 식생 패치는 측정 결과에 따라 도입한다. |

### 변형과 LOD

- 배치마다 시드로 변형 하나를 선택한다. 카메라와 패스 변경은 같은 변형의 표현만 바꾼다. 다파트 나무의 줄기·잎도 같은 배치 ID와 월드 위치를 공유한다. 레거시 규칙은 현재 시드·인덱스·순서를 보존한다. 신규 타입의 변형은 안정적인 식별자를 사용하고, 목록 편집 시 어떤 배치가 다시 계산되는지 검증한다.
- 원거리 표현은 메시 LOD, 저작된 빌보드, 생성 쿼드의 의도를 구분한다. 저작된 빌보드는 원본 메시·UV·재질·피벗을 한 묶음으로 검증한다. 카메라 대면 여부는 명시된 모드를 따른다. 생성 쿼드를 쓸 경우에는 카드의 폭·높이·바닥 기준과, 공용 아틀라스일 때 샘플링할 영역을 지정한다.
- 일반 LOD 메시의 기존 머티리얼 규약을 유지한다. LOD2 메시라는 이름에서 빌보드 여부를 추정하지 않는다. 임포트 연결 정보가 없거나 여러 후보가 충돌하면 타입 편집기에서 지정할 수 있게 하고 진단을 표시한다.
- 과도기에는 기존 노드 콤보를 타입 편집의 진입점으로 재사용한다. 첫 구현은 Quixel 원본의 저작된 한 장짜리 카드와 기존 단일 메시·카드의 호환 경로를 대상으로 한다.

[Megascans 식생 변형](https://dev.epicgames.com/documentation/twinmotion/quixel-megascans-assets-in-the-twinmotion-library#thevariationswindowfor3dplants)과 [Unity BillboardAsset](https://docs.unity.com/en-us/engine/6000.5/script-reference/unityengine/billboardasset)은 변형 묶음과 카드의 기하·아틀라스 데이터를 각각 검토하는 참고 사례다.

### 절차적 지형과 배치 연결

1. **지형 생성:** 기존 레시피 평가기를 사용해 선택한 타일의 높이 초안을 만든다. 좌표와 시드는 랜드스케이프 격자를 기준으로 고정한다. 타일 경계의 높이와 경사 평가에 필요한 이웃 샘플을 일치시킨 뒤, 최종 높이와 경사에 바이옴·표면 규칙을 적용한다. 침식처럼 이웃에 의존하는 연산은 연속성 검사를 거쳐 지원 범위를 정한다.
2. **배치 생성:** 생성된 높이·스플랫·속성에서 기존 배치 함수가 후보를 만든다. 예를 들어 초지에는 잔디, 완만한 숲 가장자리에는 관목, 암석 레이어에는 정적 바위 타입을 배치한다. 첫 단계는 식생과 정적 메시 인스턴스 출력 하나를 공유한다. 향후 스플라인 거리 필터와 프리팹 출력은 독립된 요구가 생기면 입력·출력으로 연결한다.
3. **결과 적용:** 에디터는 임시 결과를 미리보기로 보여 주고, 확인한 범위의 높이·스플랫·속성만 편집 이력으로 적용한다. 수동 스컬프트 델타와 사용자 지정 속성은 생성 결과와 구분해 보존한다. 출처가 없는 기존 스플랫 편집을 교체하는 경우에는 적용 범위를 표시하고 Undo로 복구할 수 있게 한다. Bake는 기존 `.bamterrain`과 씬 규칙을 저장하고, Editor·PIE·Client는 같은 데이터에서 식생 배치를 재현한다.
4. **부분 재생성:** 레시피 버전·시드·규칙·타일/셀 좌표로 생성 결과를 추적한다. 한 타일의 입력이 바뀌면 영향을 받는 타일과 경계 이웃만 다시 계산한다. 작업 순서나 카메라 이동이 배치 ID를 바꾸지 않는지 확인한다. 생성이 취소되거나 도중에 실패하면 이전에 적용한 결과를 유지한다.

2A 월드 일괄 생성은 높이 경계를 확정한 뒤 자동 스플랫과 식생 후보를 계산한다. 별도의 노드 그래프는 저작상 필요할 때 추가한다. [일괄 생성 구현](../../../Engine/Source/Terrain/Private/TerrainUtility.cpp) · [절차적 지형 사용법](../../UserGuide/TerrainAndLandscape.md#51-절차적-랜드스케이프-레시피-l6)

#### 2A 월드 타일 적용 계약 (2026-12-12)

- `PreviewWorldProceduralTiles`는 선택한 랜드스케이프 또는 씬의 단독 터레인 전체를 좌표순으로 처리한다. 미로드 타일, 중복 좌표, 서로 다른 격자 크기·해상도·최대 높이는 거부한다. CPU 초안에 편집 레이어를 합성하고 공유 정점의 높이와 부호 있는 기울기를 각각 평균한다. 모서리는 모든 기여 타일을 한 번에 처리한다. 침식 자체는 타일별로 계산한다.
- 기존 속성에는 출처가 없어 비어 있지 않은 값을 유지한다. 자동 스플랫은 두 RGBA 평면을 교체한다. 끄면 기존 페인트와 속성으로 배치한다. 소유자의 규칙 또는 단독 타일의 규칙으로 `GenerateFoliageInstances`를 호출하며 후보 수만 보관한다.
- `ApplyWorldProceduralPreview`는 전체 대상과 입력 해시·배열 크기를 검사한 뒤 버퍼를 교체한다. 에디터는 전후 스냅샷을 한 번 기록한다. 전체 초안과 Undo용 복사본의 메모리 및 동기 처리 시간은 미측정이다. 부분 재생성은 후속 범위다.
- `TerrainDataCheck`에 생성 순서, 높이·경사 경계, 두 스플랫 평면, 델타·속성 보존, 후보 수, 오래된 입력 및 마지막 타일 실패 사례를 추가했다. 실행 전이다. 실제 두 타입으로 취소·적용·Undo/Redo·저장 후 재열기와 PIE·Client 배치를 확인한다. 재열기 비교 대상은 합성 높이와 페인트·속성 및 씬 규칙이다. 편집 레이어별 델타는 현행 `.bamterrain`에 저장되지 않는다.

향후 플레이 중 생성이 필요하면 동일한 타일 입력·출력 계약을 스트리밍 작업에 연결한다. 이때 생성기 버전과 시드, 셀별 결과의 일관성, 프레임 비용과 작업 취소를 따로 검증한다. 초기 패키징 경로는 에디터에서 저장한 결과를 사용한다.

### 갱신과 그림자

- 배치 변경은 시드·규칙·스플랫·속성 또는 지형 높이/법선 변경과 연결한다. 높이만 바뀌고 배치 자격이 같은 경우에는 기존 배치를 재스냅하는 경로를 검토한다. 변형이나 재질의 렌더 리소스만 변경하면 배치 위치를 유지하고 필요한 렌더 소스만 갱신한다.
- 새 렌더 소스는 준비가 끝난 뒤 교체한다. 준비 실패 시 이전 결과를 쓸 수 있는 조건은 현재 배치 및 지형 데이터와 일치하고 기존 리소스 수명이 유효할 때다. 타일 언로드·삭제·배치 자격 변경은 해당 결과를 무효화한다.
- 랜드스케이프 공유 규칙의 변경 감지는 소유자에서 한 번 하고, 연결 타일의 추가·재연결·로드·Undo/Redo에도 최신 설정을 적용한다. 도입 초기에는 기존 동기화 계약을 좁게 보강한다. 타일의 파생 캐시가 원본을 바꾸는 쓰기 경로를 열지 않는다.
- 컬링과 그림자 정책은 카메라 표시 거리와 구별한다. 밀도가 높은 잔디는 그림자 끔 또는 근거리 제한을 설정할 수 있게 하고, 나무는 별도 그림자 거리와 메시 LOD를 사용할 수 있게 한다. 기존 레이어 기본값은 현재 그림자 동작을 이어받는다.
#### 3단계 갱신 경계 (2026-12-13)

| 입력 | 해시 | 결과 |
| --- | --- | --- |
| 크기·해상도·타일 좌표, 규칙의 슬롯·가중치·밀도·높이·경사·스케일·정렬·시드, 타입 사용 여부와 로드 상태, 변형 수와 노드 키 | `ComputeFoliageConfigHash` | 배치를 다시 만들고 `FoliageGeneration`을 올린다. 피킹 선택도 무효화된다. |
| 높이·스플랫·속성 편집 | `IsFoliageDirty` | 배치를 다시 만든다. |
| 메시·모델·재질과 상주 상태, 카드·바람·수관 법선, LOD·페이드·컬링 거리, 타입 버전, 지형 레이어 알베도 | `ComputeFoliageModelStateHash` | 기존 배치를 유지하고 `RebuildFoliageDrawSources`만 실행한다. |
| 타일 월드 행렬 | `FoliageDrawWorld` | 드로우 소스만 다시 만든다. |

- `SyncLandscapeTiles`는 스칼라 설정을 계속 매 프레임 쓴다. `Layers`와 `FoliageLayers`는 값이 다를 때만 복사한다. 타일 재연결, 로드, Undo/Redo 이후에도 다음 프레임 비교에서 최신 규칙이 적용된다.
- 카메라 이동은 위 입력을 바꾸지 않는다. 예외는 거리 스트리밍과 프록시 LOD다. 거리 스트리밍으로 언로드된 타일은 다시 로드될 때 배치를 재생성하고, 프록시 LOD 구간에서는 식생을 제출하지 않는다. 두 해시를 타일마다 매 프레임 계산하는 비용은 4단계에서 측정한다.

#### 4단계 그림자 정책 (2026-12-13)

- 인라인 규칙과 `FoliageTypeSettings`에 `CastShadows`(기본 true)와 `ShadowDistance`(m, 기본 0)를 추가했다. 기존 씬과 `.bamfoliage.json`은 필드가 없어 기본값으로 읽히고 그림자 동작이 같다. 타입은 음수·비유한 그림자 거리를 거부한다.
- `RebuildFoliageDrawSources`가 소스마다 `ApplyFoliageShadowPolicy`를 호출한다. 거리는 기존 그림자 범위(`shadowRange` 또는 `range`)를 넘지 않게 줄이고 페이드 시작도 그 안으로 맞춘다. 그림자를 끈 소스는 `TerrainSystem`의 그림자 대상과 `AppendFoliageCpuDraws` 그림자 패스에서 빠진다. 메인 패스와 GPU 경로는 바뀌지 않는다.
- 두 필드는 렌더 전용 해시에 들어가 배치와 피킹을 유지한다.
- 식생 셀 분할과 분산 배치 예산은 단계 0의 기준선 측정에서 타일·소스 컬링 비용이 확인될 때 도입한다. 현재 측정 결과가 없어 구현하지 않았다.
- `ShadowDistance`를 지정하면 그 소스는 `IsFoliageFadeConfigurationValid`의 범위·전환 검사를 받는다. 기존에 이 검사를 받지 않던 메시 레이어가 실패하면 경고와 함께 소스 전체가 제외된다. Editor에서 메시·카드·모델 레이어를 각각 확인한다.

- 먼저 기존 타일·소스 경계에서 비용을 기록한다. 타일이 지나치게 커 가시성이나 업로드 비용이 증가할 때 식생 셀 분할을 추가한다. 배치 예산으로 후보를 줄일 때는 순회 후반을 버리는 방식의 영역 편차를 검증한다. RHI 업로드 페이지 확장은 할당 실패 방지 경로로 취급하고, 피크 메모리와 실제 패스 비용을 따로 측정한다.

## 4. 이행 순서와 완료 기준

| 단계 | 변경 범위와 진입점 | 다음 단계로 가는 조건 |
| --- | --- | --- |
| **0. 기준선 기록** | 현재 `BL_Terrain`, 단독 터레인, 줄기·잎이 분리된 정적 나무, 고밀도 재현 조건을 고른다. 가능한 경우 기존 `FoliageStress`를 재사용한다. 동일 카메라·밀도·시드·그림자 설정을 기록한다. | 위치·배치 수·화면·패스별 비용을 비교할 수 있는 재현 절차가 있다. 기존 오류와 로컬 수정의 재현 결과를 구분한다. |
| **1. 타입 분리와 호환 경로** | `TerrainFoliageLayer`에 선택적인 타입 참조를 추가한다. 타입 에셋과 기존 인라인 규칙을 같은 런타임 입력으로 해석하고, 기존 `RebuildFoliageDrawSources`를 재사용한다. 리플렉션, 리소스 로더·저장 및 의존성 수집을 연결한다. | 기존 씬이 에셋 재작성 없이 열리고 동일 시드·설정의 배치와 렌더 경로를 유지한다. 새 에셋 참조를 저장·재열기하고 기본 CPU 경로에서 같은 화면을 확인한다. |
| **2. 원본 LOD와 첫 타입** | Quixel A·B·C의 원본 노드 연결, LOD2 메시 경계·변환·UV·재질을 대조한다. 기존 임포트 결과에서 안전하게 해석하거나 에디터에서 한 번 지정할 수 있게 한다. 범용 이름 기반 임포터 처리는 첫 타입 이후 판단한다. | 한 배치에서 A·B·C 중 하나만 나온다. 가까이서 멀리까지 같은 변형이고, 원본 카드에서 다른 변형의 아틀라스 띠가 나타나지 않으며 바닥 접점이 유지된다. 정적 다파트 나무도 한 배치로 유지된다. |
| **2A. 절차적 지형·스캐터 연결** | 기존 월드 타일 생성·바이옴 규칙과 단계 1의 타입 입력을 연결한다. 인접 타일 두 장에서 레시피 하나로 지형을 생성하고, 초지와 암석 레이어에 서로 다른 타입을 배치한다. 첫 구현은 CPU 레시피 평가와 에디터 명시적 적용을 사용한다. | 같은 입력을 두 번 생성해 높이·스플랫·속성·배치가 일치한다. 생성 순서를 바꿔도 경계가 일치하며, 취소·Undo·재열기에서 적용 결과와 수동 편집을 복원할 수 있다. |
| **3. 타일 갱신 경계** | `SyncLandscapeTiles`와 `TerrainSystem::OnSubmit`에서 식생 규칙 동기화, 배치 무효화, 렌더 소스 갱신을 나눈다. 단독 터레인, 타일 재연결·스트리밍, Undo/Redo를 함께 확인한다. | 카메라 이동만으로 배치와 원본 인스턴스 버퍼가 재생성되지 않는다. 규칙 변경은 해당 랜드스케이프에 전파되고, 브러시·리소스 변경은 영향받는 타일과 데이터만 갱신한다. |
| **4. 그림자와 고밀도 비용** | 기존 제출·측정 경로에서 그림자 거리와 정책을 연결한다. 앞 단계의 기준선에서 과도한 타일/소스 컬링 비용이 확인되면 식생 셀과 분산된 배치 예산을 적용한다. | 같은 장면에서 고밀도 업로드 초과 없이 렌더링하고, 줄어든 그림자 제출과 CPU/GPU 비용, 피크 메모리를 기록한다. 밀도 상한에 도달한 타일에서 순회 방향의 빈 띠와 타일 경계를 확인한다. |
| **5. 제작 경로 마감** | 타입 편집 진입점, 기존 규칙의 명시적 변환, 미리보기·Undo/Redo·리소스 누락 복구를 정리한다. 기존 에디터 공통 위젯과 배포를 사용한다. | 에디터에서 지정·저장·재열기한 타입을 PIE와 저장소 밖의 패키징 Client가 같은 리소스와 규칙으로 읽는다. [에디터 UX 지침](../../Testing/EditorUXTestGuidelines.md) · [배포 계획](../../Build/BuildAndPackagingPlan.md) |

단계 1은 변형 수, 저장 단위와 해석 경계를 먼저 다룬다. 새 아틀라스 베이커, GPU 간접 드로우 재작성 또는 모든 랜드스케이프의 일괄 변환을 선행 조건으로 두지 않는다.

### 저장 호환과 실패 처리

- 기존 인라인 필드는 읽을 수 있게 둔다. 타입 참조가 없는 씬에는 기존 동작을 적용한다. 타입 참조가 지정된 상태에서 에셋이 누락된 경우에는 해당 규칙과 누락 원인을 보여 주고, 다른 타입으로 자동 대체하지 않는다.
- 변환은 에디터의 명시적 작업으로 제공한다. 타입 에셋의 쓰기와 다시 읽기가 성공한 뒤에만 규칙 참조를 바꾸고, 실패 시 기존 씬 필드와 참조를 보전한다. 원본 지형 파일의 저장 형식·레이어 재정렬·다른 씬이 공유하는 타입 수정을 변환에 묶지 않는다.
- 리소스 참조는 기존 Asset ID/URI·Archive 경로로 다룬다. 새 타입을 참조하는 씬에서 타입, 모델, LOD 메시, 재질, 텍스처가 Windows 폴더 패키징에 함께 들어가는지 확인한다. BamPak 사용 여부에 맞춰 지원 상태와 실패 사례도 기록한다.
- 변경되는 로캘의 원본은 CSV를 사용한다. 일반 노드 선택과 속성 편집은 기존 모델 노드 선택기 및 편집 이력을 재사용한다. 선택한 노드가 재임포트로 사라지는 사례와 이전 고유 이름의 해석을 확인한다.

## 5. 검증 자료와 구현 착수 조건

| 확인 대상 | 기록할 결과 |
| --- | --- |
| 결정적 배치 | `TerrainDataCheck`에서 타입 미지정 씬, 같은 시드와 타일의 위치·개수·변형, Hole/Water와 인접 타일, 경사·스플랫 조건을 확인한다. 기존 위치를 유지하는 단계와 의도적으로 분포를 바꾸는 단계를 구별한다. |
| 절차적 생성 | 기존 `TerrainDataCheck::CheckProceduralRecipeAndBiomes`를 출발점으로 사용한다. 인접 타일을 서로 다른 순서로 생성하고 높이 경계·경사·바이옴 및 배치 ID를 대조한다. 한 타일만 변경하고 영향 범위, 수동 스컬프트·Hole 보존, 취소·Undo·저장 후 재열기를 확인한다. |
| 모델·참조·저장 | `ResourceHandleCheck`, `SceneArchiveCheck`, `AssetReferenceCheck`에서 원본 LOD 대응, 누락·재임포트·직렬화·의존성 수집을 확인한다. 셰이더 레이아웃을 수정하게 되면 [바인딩 계약](../../Shader/BINDING_LAYOUT.md)과 CPU/GPU 폴백을 함께 검증한다. |
| 화면과 편집 | `BL_Terrain`에서 근거리·LOD1·원거리, 경사면의 바닥 접점, 피킹·Undo/Redo·씬 재열기를 확인한다. 단독 타일과 랜드스케이프, Editor·PIE·Client, CPU와 GPU 경로를 각각 기록한다. |
| 성능 | 같은 빌드 구성·카메라·광원·해상도에서 인스턴스 개수와 프레임 시간 p50/p95, `FoliagePrepareCPUMs`, `FoliagePassSubmitCPUMs`, Geometry GPU 배치, Shadow CPU 명령, 업로드 페이지 피크를 비교한다. 제출 카운터와 실제 패스 실행 비용을 구분한다. [기존 식생 측정 절차](EnvironmentAndFoliageAdvancementPlan.md) |

## 6. 첫 구현과 재현 조건 (2026-12-12)

### 참고한 제작 방식

- [Unreal Engine Grass Quick Start](https://dev.epicgames.com/documentation/en-us/unreal-engine/grass-quick-start-in-unreal-engine)의 Landscape Grass Type에 여러 Grass Varieties를 묶는 방식에서 재사용 가능한 외형 에셋과 변형 목록을 가져왔다. BamEngine은 한 배치 지점마다 변형 하나만 선택한다.
- [Unity TerrainData](https://docs.unity3d.com/ja/6000.0/ScriptReference/TerrainData.html)의 디테일 프로토타입과 레이어별 밀도 데이터 분리를 참고했다. 현재는 스플랫과 기존 시드 기반 식생 규칙을 계속 사용한다. 별도 밀도 맵은 추가하지 않았다.

### 저장과 실행

1. `LandscapeComponent.FoliageLayers`가 배치 규칙을 소유하고 `SyncLandscapeTiles`가 타일에 전달한다. 단독 지형도 같은 규칙을 쓴다. 기존 씬에서 `UseFoliageType`의 기본값은 false다. 인라인 외형 필드는 보존되며 비활성 참조도 저장·의존성 수집 대상이 될 수 있다.
2. true이면 `TypeHandle`의 `FoliageTypeAsset`에서 모델·메시·카드, 변형, 재질, 바람·수관, LOD 및 소멸 거리를 읽는다. 배치 시드·밀도·스케일·경사·높이·스플랫 조건은 규칙에 남는다. 편집기 누락 복구가 핸들을 비워도 타입 사용 상태는 유지되며 해당 규칙은 배치하지 않는다. Client의 엄격한 참조 복원은 누락 시 로드에 실패할 수 있다.
3. `.bamfoliage.json`은 Content Browser에서 열면 `FoliageTypeEditor`(2026-12-13)로 편집한다. 기존 Resource Archive의 `AssetHeader`와 `m_Settings`를 쓴다. `EResourceType::FoliageType`은 21이다. 변경 파일은 임시 객체로 읽고 성공한 설정만 교체한다. 중복·공백 길이 0인 노드 키와 음수·비유한 거리를 거부한다. 타입은 ModelRoot 문자열 순서로 선택 슬롯을 계산하여 목록 재정렬 시 같은 노드가 선택된다. 키 이름이나 개수가 바뀌면 선택 결과가 달라질 수 있다. 인라인은 기존 배열 순서를 유지한다.
4. `GetFoliageAppearance`는 현재 외형을 참조로 읽는다. 배치·모델 상태 해시, 배치 생성, 모델 드로우 준비와 CPU/GPU 제출이 이 경계를 공유한다. 에셋 버전이 바뀌면 드로우를 다시 준비한다. 기존 인라인의 순서와 다른 타입으로 전환하면 변형 배정이 달라질 수 있다.

### 비교 절차

- 현재 로컬 `Assets/Samples/BaselineLab/BL_Terrain.bamscene.json`의 2×2 타일에서 시작한다. 원본은 보존하고 비교용 사본을 사용한다. 레이어 0, 최소 가중치 0.35, 밀도 0.025, 시드 1001, 스케일 10 고정, 경사 0~35°, LOD1 45, 컬링 1000이다. 저장된 카메라와 광원, 1920×1080 Game View, 동일 Release 구성에서 방향광 그림자를 켜고 CPU와 GPU를 따로 기록한다.
- 로컬 샘플 `BL_GrassClumps.bamfoliage.json`은 Git 제외 폴더에 있다. 모델은 `Project://Quixel/grass_clumps_rbojr_ue_high/standard/rbojr_tier_1_nonUE/rbojr_tier_1_nonUE.bammodel`이다. A·B·C 각각 `4:ROOT13:SM_rbojr_VarA`의 마지막 글자를 바꾼 원본 키를 사용한다. 세 변형의 `UseAuthoredLod2`를 켜고 생성 쿼드 재질은 비워 두었다. 인라인과 비교할 때도 이 옵션을 동일하게 설정한다.
- 동등성 비교는 먼저 인라인도 같은 세 루트와 빈 빌보드로 설정한다. 타입 사용을 켜고 샘플을 지정한 뒤 배치 수·위치·선택 노드·피킹·그림자를 대조한다. 단독 지형과 줄기·잎 모델에서도 반복한다. 타입 비우기, 다시 지정, Undo/Redo, 재열기, PIE, 파일 갱신 성공·실패, 패키징 Client에서 모델과 하위 리소스 포함 여부를 확인한다.
- 고밀도 비교는 같은 카메라로 밀도만 0.025 → 0.1 → 0.5 순서로 변경하고 단계별 CPU/GPU 시간, 업로드 피크와 캐스케이드 오류를 수집한다. `TerrainDataCheck`와 `ResourceHandleCheck`에 저장·실패·배치·파트 비교 코드를 추가했다. 빌드·CTest·실행·성능 캡처는 미실행이다.

## 7. 원본 LOD2 카드 (단계 2, 2026-12-12)

원본 glTF의 LOD 노드 메타데이터, 임포트된 모델 JSON의 메시 연결·행렬·재질 인덱스와 로컬 `.bammesh`의 Material 스트림을 대조했다. 세 변형 모두 기본 메시와 LOD1은 재질 슬롯 0, LOD2는 슬롯 1이다. 카드의 원본 정점 수와 첫 UV의 V 범위는 아래와 같다. 화면 캡처 결과는 아니다.

| 변형 | 메시 인덱스 (기본 / LOD1 / LOD2) | 카드 정점 | V 최소~최대 |
|---|---|---:|---|
| A | 0 / 1 / 2 | 8 | 0.7264~1.0000 |
| B | 3 / 4 / 5 | 6 | 0.2488~0.4839 |
| C | 6 / 7 / 8 | 8 | 0.4937~0.7188 |

- `Model::BuildRenderParts`는 명시적 LOD2 링크와 동일한 모델 로컬 행렬에 있는 부착이 하나일 때 그 재질을 보존한다. 이름으로 연결하지 않는다. 이 정보는 런타임 파생값이다.
- `UseAuthoredLod2`의 기본값은 false다. true일 때 기본 파트 하나, 선행 LOD1, 원본 정적 카드와 UV가 포함된 정점 스트림, Masked Surface 재질이 필요하다. 누락·모호성·거리 오류는 해당 변형 준비 실패로 처리한다. 여러 파트로 구성된 나무는 기존 경로를 유지한다.
- 슬롯 2는 원본 메시·재질과 기본 파트의 변환을 사용한다. 쿼드용 모드 -4를 적용하지 않는다. 원본 방향을 유지하므로 카메라가 옆으로 이동하면 단일 평면이 얇게 보일 수 있다. 원본 카드용 카메라 대면 회전은 구현하지 않았다.
- 기존 GPU 3슬롯과 CPU 전환 규칙을 사용한다. 그림자·모델 전용 패스는 LOD1까지 사용한다. 테스트 시 다른 전역 LOD 카메라를 고정하지 말고 배치 원점에서 44, 49, 54, 99, 104, 109 지점을 비교한다. 45~53은 기본 메시와 LOD1, 100~108은 LOD1과 카드 전환이다. 같은 배치의 피킹 ID, 바닥 접점, 아틀라스 띠, 좌우 시점과 CPU/GPU 일치를 확인한다. 1000 초과에서는 컬링된다.

## 8. 카메라 주변 셀 생성과 원거리 잔디 (2026-12-13 결정)

### 계기

[Editor 확인 목록](../../Testing/WorldEditorVerification.md) F-6이 실패했다. `BL_Terrain`의 원거리 잔디가 가로 줄무늬로 보였다(`Saved/Screenshots/Scene View_20261213_084224_142.png`).

- VarA의 LOD2 메시를 읽었다. 사각형 3개가 한 평면(메시 공간 y=0)에 놓인 세로판이고 원본 크기는 폭 0.85m, 높이 0.23m다. 씬의 스케일 10 고정으로 8.5m × 2.3m가 된다. 카메라를 향하지 않으므로 멀리서 가로 띠가 된다. 셰이더 그래프가 없어 바람도 꺼진다.
- 같은 씬은 `BillboardDistance` 100이 `LOD1Distance` 180보다 작다.
- 사용자가 목표로 둔 "동산을 잔디로 가득 채우고 바람이 보이며 멀리서도 풀밭으로 보이는 화면"은 레이어·타일당 4,096개 상한(`TerrainComponent::MaxFoliageInstancesPerLayer`) 때문에 만들 수 없다. 128m 타일에서 ㎡당 0.25개가 한계이고, 상한에 닿으면 `cz` 순회 순서대로 채우다 멈춰 빈 띠가 생긴다.

### 다른 엔진과 게임의 처리

| 사례 | 확인한 내용 | 출처 |
| --- | --- | --- |
| Unreal Landscape Grass | Grass Variety마다 Start·End Cull Distance로 `PerInstanceFadeAmount` 기반 페이드를 지정한다. `bEnableDensityScaling`이 켜진 타입은 엔진 품질 설정 `grass.DensityScale`을 따른다. 잔디는 런타임에 카메라 주변 구역 단위로 생성되며 프레임당 생성 수에 제한이 있다는 설명은 포럼 답변이다(공식 문서로 미확인). | [FGrassVariety API](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Landscape/FGrassVariety), [Open World Tools 속성](https://dev.epicgames.com/documentation/unreal-engine/open-world-tools-property-reference-in-unreal-engine), [Open World Tools 팁](https://dev.epicgames.com/documentation/unreal-engine/open-world-tools-tips-in-unreal-engine), [포럼: 잔디 생성 지연](https://forums.unrealengine.com/t/landscape-grass-slow-to-spawn/1980644) |
| Unity Terrain Detail | `Detail Distance`(카메라에서 이 거리 밖의 디테일을 컬링), `Detail Density Scale`(0~1 전역 밀도), 잔디 텍스처의 Billboard 옵션(사각형이 항상 카메라를 향함). 설정은 타일마다 따로 둔다. | [Terrain 기타 설정](https://docs.unity3d.com/Manual/terrain-OtherSettings.html), [잔디와 디테일](https://docs.unity3d.com/Manual/terrain-Grass.html) |
| Horizon Zero Dawn | CPU 배치에서 GPU 밀도 기반 배치로 옮겼다. 플레이어 주변 월드를 런타임에 만들고 결정성과 국소 안정성을 목표로 했다. 500종 이상, 10만 개 이상 객체, 평균 GPU 약 250µs(슬라이드 수치). | [GDC 2017 슬라이드 PDF](https://www.guerrilla-games.com/media/News/Files/GDC2017_VanMuijden_GPUBasedProceduralPlacementInHorizonZeroDawn.pdf), [GDC Vault](https://www.gdcvault.com/play/1024120/GPU-Based-Run-Time-Procedural) |
| Ghost of Tsushima | 넓은 잔디밭을 메모리·성능 예산 안에서 생성하고 잎 단위로 그리고 움직인다(세션 소개). 멀수록 잎 수를 줄이고 폭을 넓힌다는 설명은 2차 요약이라 원문 미확인이다. | [GDC 2021 세션](https://gdcvault.com/play/1027214/), 2차: [GodotGrass](https://github.com/2Retr0/GodotGrass), [요약 노트](https://publish.obsidian.md/xybre/3.+Reference/Creative/Development/Gamedev/Visuals/Shaders+-+Grass+and+Foliage) |

공통점: 빽빽한 잔디는 카메라 주변에서만 결정적으로 만들고, 거리에 따라 수를 줄이며 페이드하고, 그 너머는 그리지 않는다. 원거리를 지형 색으로 넘긴다는 점은 위 출처에 명시되어 있지 않은 일반적 관행으로 보고 이 프로젝트의 선택으로 기록한다.

### 결정

1. **카메라 주변 셀 생성:** 타일 전체를 한 번에 만드는 대신 타일을 고정 크기 셀로 나누고 카메라 반경 안의 셀만 생성·유지한다. 반경 밖 셀은 버린다. 상한은 타일·레이어당 4,096개에서 셀당·전체 예산으로 바뀐다. 셀 배치는 지금처럼 시드와 셀 좌표로 결정되어 다시 만들어도 같다.
2. **거리별 밀도:** 셀 거리에 따라 남길 배치 비율을 정하고, 솎아낸 비율만큼 남은 배치의 크기를 키워 덮는 면적을 유지한다. 페이드 구간에서 사라지는 배치는 기존 `FadeDistance` 경로를 쓴다.
3. **원거리:** 일정 거리 밖 잔디는 그리지 않고 지형 레이어 색으로 잇는다. 이 잔디 타입에서 원본 LOD2 카드는 쓰지 않는다. 카메라를 향하는 카드는 화면 확인 후 필요할 때 검토한다.
4. **첫 구현은 기존 CPU 생성 코드를 셀 단위로 나눈다.** GPU 생성(HZD·Ghost of Tsushima 방식)은 측정에서 CPU 생성이 병목으로 확인될 때 검토한다.

### 단계와 완료 기준

| 단계 | 범위 | 완료 기준 |
| --- | --- | --- |
| C0 | 시험 씬 `GrassHill`: 동산 지형, 잔디 레이어, `WindComponent`, 근거리·원거리 고정 카메라. 4,096개 상한에서의 화면과 비용 기록 | 상한에 걸린 빈 띠와 현재 비용이 기록된다 |
| C1 | 셀 분할과 카메라 반경 생성·폐기. 셀 결과의 결정성. 편집(브러시·규칙 변경)은 영향 셀만 무효화 | 같은 위치로 돌아오면 같은 배치다. 카메라 이동만으로 반경 안 셀이 재생성되지 않는다. 상한 빈 띠가 없다 |
| C2 | 거리별 솎아내기와 크기 보정, 페이드 | 근거리에서 원거리까지 밀도 단절이 보이지 않는다. 배치 수·CPU·GPU 시간 기록 |
| C3 | 원거리 지형 색 연결, 바람 적용 확인 | 원거리가 풀밭으로 이어지고 근·중거리 잔디가 바람에 흔들린다 |

- 셀 크기, 반경, 셀당 예산은 C0 측정 후 정한다.

### C0 시험 씬 (2026-12-13 생성)

- 생성: `python Tools/Scripts/generate_grass_hill.py` → `Assets/Samples/Baseline/GrassHill.bamscene.json`과 `GrassHill_x_z.bamterrain` 4개. `Assets/`는 Git 제외이므로 생성기가 원본이다. 다시 실행하면 덮어쓴다.
- 내용: 2×2 타일(256m)에 높이 18m·14m 동산 두 개, 전부 레이어 0. 랜드스케이프 설정·레이어는 로컬 `BL_Terrain`에서 복사한다. 카드 잔디(`BentCluster`, `MeadowGrassDetail`), 밀도 1.0, 스케일 0.5~0.9, 컬링 150m, 페이드 30m. `WindComponent`(속도 5, 세기 0.55). 샷 `GH-Near`·`GH-Mid`·`GH-Far`.
- 밀도 1.0은 타일당 후보 약 16,384개로 4,096개 상한을 넘는다. 각 타일의 `z` 앞쪽 약 1/4만 채워지는 것이 C0에서 기록할 현재 상태다.
- 측정: Release 1920×1080 Game View, 프리셋 D1, 각 샷에서 프레임 p50/p95, `FoliagePrepareCPUMs`, `FoliagePassSubmitCPUMs`, 인스턴스 수와 스크린샷.

### C0 결과 (2026-12-13, 사용자 Editor, RTX 4090, `build=NDEBUG`)

캡처: `Saved/PerfCaptures/capture_20261213_090748.csv`(Near)·`090809`(Mid)·`090821`(Far), 각 300프레임. 값은 p50 / p95.

| 샷 | DeltaMs | TotalCPUMs | TotalGPUMs | FoliagePassSubmitCPUMs | Shadow CPU 명령 | Shadow CpuBuildMs | Geometry |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Near | 17.5 / 18.0 | 8.45 / 9.27 | 2.72 / 4.64 | 4.16 / 4.63 | 11,446 | 3.47 / 3.91 | GPU 배치 4 |
| Mid | 17.5 / 18.0 | 5.82 / 6.43 | 2.79 / 4.77 | 2.17 / 2.56 | 6,498 | 1.77 / 2.12 | GPU 배치 4 |
| Far | 17.5 / 18.0 | 6.00 / 6.63 | 2.84 / 4.64 | 2.27 / 2.60 | 6,342 | 1.87 / 2.14 | GPU 배치 4 |

- DeltaMs는 수직 동기화(60Hz)에 묶여 비교 지표로 쓰지 않는다. `FoliagePrepareCPUMs`는 0.004 ms로 배치가 캐시된 상태다.
- 상한 확인: 각 타일이 `z` 앞쪽 32행(약 1/4)만 채워졌다. `GH-Near`(z=-30, +z 방향)는 채워진 띠(z -64~-32)를 등지고 있어 식생이 보이지 않았다. 버그가 아니라 상한의 결과다.
- **그림자 경로가 CPU 병목이다.** 기본 패스는 GPU 배치 4개지만 방향광 그림자는 인스턴스마다 CPU 명령을 만든다(Near 11,446개, 3.5 ms). 셀 생성으로 인스턴스를 늘리기 전에 잔디 그림자를 GPU 경로로 옮기거나 그림자 거리를 짧게 제한해야 한다.
- **바람이 개별로 흔들려 화면이 지글거린다(사용자 관찰).** `foliageWind.hlsli`의 잔디 파동은 주 파장 약 7.4m(`flow*0.85`), 보조 약 3.6m이고, 씬 세기 0.55는 0.5~0.9 스케일 카드에 비해 크다. 1m 간격의 성긴 카드가 서로 다른 위상으로 움직인다. 넓은 파장의 공통 물결과 작은 떨림으로 나누는 조정이 필요하다.

### C1a·C1b (2026-12-13 작성, 빌드·확인 전)

- 그림자 경로: `TerrainSystem` 식생 제출은 `Geometry` 패스만 `SubmitFoliage`(GPU)로 보내고 그림자 패스는 `AppendFoliageCpuDraws`로 인스턴스마다 CPU 명령을 만든다. C1a는 코드 변경 없이 시험 씬 잔디에 기존 `ShadowDistance` 25m를 지정한다. 셀 생성 후 목표 밀도(예: ㎡당 4개)에서는 반경 25m 안에도 약 7,800개 명령이 되므로, C1 측정에서 그림자 CPU 비용이 남으면 잔디 그림자의 GPU 경로나 그림자 제외를 결정한다.
- 바람: `foliageWind.hlsli`의 잔디 분기만 주 파장을 약 7.4m에서 약 20m로, 보조 파장을 약 3.3m로 바꾸고 보조 진폭을 0.15에서 0.07로 줄였다(주 진폭 0.30→0.38). 나무·모델 분기는 그대로다. 잔디를 쓰는 다른 씬(EnvironmentLab 등)의 흔들림도 바뀐다. 시험 씬 바람 세기는 0.55→0.3.
- `GH-Near`를 상한 띠 안쪽(z=-62)으로 옮겨 C1 전에도 근거리 잔디를 볼 수 있게 했다.
- 완료 기준: Near 그림자 CPU 명령과 `FoliagePassSubmitCPUMs`가 C0보다 줄고, 근거리 잔디가 넓은 물결로 함께 눕는다. 25m 밖 잔디 그림자가 사라지는 경계가 눈에 띄는지 기록한다.
- 결과(2026-12-13, 사용자 Editor, 캡처 `capture_20261213_091939`·`091946`·`091952`, p50): 넓은 물결로 함께 눕는 것을 확인했고 그림자 경계는 눈에 띄지 않았다.

| 샷 | TotalCPUMs | TotalGPUMs | FoliagePassSubmitCPUMs | Shadow CPU 명령 | Shadow CpuBuildMs |
| --- | --- | --- | --- | --- | --- |
| Near | 6.81 | 1.00 | 0.29 (C0 4.16) | 1,080 (C0 11,446) | 0.22 |
| Mid | 6.80 | 0.98 | 0.13 (C0 2.17) | 726 (C0 6,498) | 0.11 |
| Far | 6.78 | 2.13 | 0.002 (C0 2.27) | 0 (C0 6,342) | 0.0004 |

Near는 카메라 위치를 옮겨 C0와 화면이 다르다. 그림자 제출 비용은 거리 제한으로 대부분 사라졌다.

### C1 카메라 주변 셀 생성 (2026-12-13 작성, 사용자 확인 완료)

- `TerrainUtility::GenerateFoliageInstances`에 선택 인자 `localRect`(타일 모서리 기준 m)를 추가했다. 격자점은 기준 위치가 영역 안일 때만 만들고, 영역을 주면 레이어당 4,096개 상한을 쓰지 않는다. 인자가 없으면 기존 동작(전체 타일·상한)이며 절차 생성 미리보기가 이 경로를 쓴다.
- `TerrainComponent`에 런타임 캐시 `FoliageCellSize`(32m), `FoliageCellInstances`, `FoliageCellActive`를 추가했다. 공개 구조체 레이아웃이 바뀌었으므로 이 구조체를 쓰는 모듈 DLL(ProjectSlime 등)도 다시 빌드해야 한다.
- `TerrainSystem`: 그림자가 아닌 카메라 뷰의 LOD 카메라 위치를 모아, 규칙의 최대 컬링 거리 안 셀만 생성·유지한다. 활성 셀은 반 칸(16m) 더 유지해 경계 깜빡임을 막는다. 활성 셀이 바뀌면 새 셀만 생성하고 `FoliageInstances`를 다시 이어 드로우 소스를 재구성한다. 설정·지형 변경(`IsFoliageDirty`, 구성 해시)은 셀 캐시 전체를 비운다. 카메라가 없는 프레임은 현재 셀을 유지한다.
- 한계: 셀이 바뀌면 드로우 소스(인스턴스 버퍼)는 전체를 다시 올린다. 브러시 편집은 활성 셀 전체를 다시 만든다. 거리는 타일 로컬 XZ로 재므로 타일 스케일이 1이어야 한다(`shortcut:` 주석).
- `TerrainDataCheck`: 네 영역으로 나눠 만든 배치가 전체 생성과 위치·회전·크기까지 같은지 확인한다.
- 완료 기준: GrassHill에서 타일마다 앞쪽 1/4만 차던 빈 띠가 사라진다. 카메라를 32m 이상 옮길 때 끊김이 있는지, `FoliagePrepareCPUMs` 최대값과 인스턴스 수를 기록한다.

#### C1 결과 (2026-12-13, Release, RTX 4090, 사용자 실행)

- `TerrainDataCheck` 통과. GrassHill 컬링 반경 안은 빈 띠 없이 덮인다. 셀 경계를 넘는 이동에서 끊김을 느끼지 못했다.
- 캡처 `Saved/PerfCaptures/capture_20261213_172935/172941/172949.csv` (Near/Mid/Far, p50/최대):

| 샷 | TotalCPU | TotalGPU | Geometry GPU | FoliagePassSubmit | 그림자 CPU 명령 | 지오메트리 GPU 배치 |
| --- | --- | --- | --- | --- | --- | --- |
| Near | 6.81 / 12.73 ms | 1.59 / 6.66 ms | 0.62 / 4.22 ms | 0.34 ms | 1,077 | 4 |
| Mid | 6.80 / 14.37 ms | 1.52 / 6.60 ms | 0.66 / 3.86 ms | 0.44 ms | 1,372 | 4 |
| Far | 6.76 / 10.95 ms | 1.27 / 5.21 ms | 0.34 / 2.36 ms | 0.00 ms | 0 | 2 |

- C1a·C1b 대비 Geometry GPU p50이 0.36→0.62~0.66 ms로 늘었다(덮인 면적 증가). 최대값의 GPU 튐(4 ms 안팎)은 셀 교체 시 인스턴스 버퍼 재업로드로 추정하며 측정으로 확인하지 않았다.
- 남은 문제: 컬링 거리 150m 밖(Far 샷에서 동산 뒤쪽)은 비어 있다. Far 샷은 4개 타일 중 2개만 그린다. C2(거리 솎기로 컬링 거리 확장)와 C3(원거리 지형 색)의 대상이다.
- 랜드스케이프 원점은 타일 (0,0)의 중심이다(`TerrainUtility.cpp` 타일 격자 위치, 2×2 타일이면 -64~192m). 엔진 규약은 유지하고, 중앙에 두려면 Landscape 부모 Transform을 옮긴다.

### C2 거리 솎기와 크기 보정 (2026-12-13 작성, 사용자 확인 완료)

- 설정: `TerrainFoliageLayer`·`FoliageTypeSettings`에 `DensityFalloffDistance`(m, 0 비활성)를 추가했다. 잔디 카드 소스에만 적용한다(`TerrainSystem`). 모델·나무 소스는 LOD 교차 페이드와 겹치므로 제외했다. (2026-12-14 갱신: 모델 식생 소스에도 적용하고, 확대 기준을 인스턴스 뿌리로 바꿨다. 단일 메시 나무는 계속 제외한다. 구현 기록 참조.)
- 규칙(`ThinFoliageByDistance`, `FoliageRenderData.h`): 거리 d가 시작 거리 D보다 멀면 남는 비율 keep = max(D/d, 0.1)이다. 인스턴스마다 중심 X·Z의 비트 해시로 고정 난수 r을 정하고 r ≥ keep이면 버린다. 남은 인스턴스는 1/√keep배로 키워 덮는 면적을 유지한다. r이 keep의 80~100% 구간이면 디더 페이드로 사라져 경계가 튀지 않는다.
- 같은 규칙을 GPU 컬링(`foliageCullCS.hlsl`의 `ThinFoliage`, 상수 `Density`)과 CPU 제출(`AppendFoliageCpuDraws`, 그림자 포함)에 쓴다. 정수 해시라 두 경로의 선택이 같다. 절두체 검사 반경도 확대율을 반영한다.
- 비용: 남는 수는 링마다 거리에 비례하지 않고 일정하다(D~10D). 그 밖은 10%로 고정된다. 후보 인스턴스는 여전히 컬링 반경 안 전부를 GPU에 올린다(셀 단위 생성 단계 솎기는 하지 않았다).
- `FoliageDrawSource`(Render 공개 구조체)와 `TerrainFoliageLayer`에 필드가 늘었다. 모듈 DLL 재빌드가 필요하다.
- 검사: `TerrainDataCheck`에 시작 거리 안 무변화, 4D에서 25%·먼 거리에서 10% 유지(±2%), 확대율, CPU 제출 결과와 공용 규칙 일치를 추가했다.
- GrassHill: CullDistance 150→300, FadeDistance 40, DensityFalloffDistance 30.
- 완료 기준: Near→Far 사이 밀도 단절이 보이지 않는다. 동산 뒤쪽(150~300m)이 덮인다. Near/Mid/Far 캡처로 Geometry GPU와 CPU를 C1과 비교한다.

#### C2 결과 (2026-12-13, Release, RTX 4090, 사용자 실행)

- Far 샷에서 랜드스케이프 전체가 잔디로 덮인다(첫 확인은 컬링 300m에서 뒤쪽 345~368m 띠가 비어 400m로 올렸다).
- 측정 씬은 사용자가 에디터에서 Density 1→4, 크기 0.5~0.9→2.0으로 바꿔 저장한 상태다. 따라서 C1과 직접 비교하지 않는다.
- 캡처 `Saved/PerfCaptures/capture_20261213_175706/175711/175717.csv` (Near/Mid/Far, p50/최대):

| 샷 | TotalCPU | TotalGPU | Geometry GPU | FoliagePassSubmit | 그림자 CPU 명령 | 그림자 CpuBuild |
| --- | --- | --- | --- | --- | --- | --- |
| Near | 6.81 / 15.20 ms | 2.96 / 7.93 ms | 2.35 / 6.06 ms | 1.87 ms | 4,309 | 1.64 ms |
| Mid | 6.76 / 15.93 ms | 2.92 / 5.57 ms | 2.27 / 4.22 ms | 2.75 ms | 5,484 | 2.48 ms |
| Far | 6.80 / 10.45 ms | 2.73 / 4.70 ms | 1.89 / 3.07 ms | 0.00 ms | 0 | 0 |

- 그림자 CPU 명령이 C1의 4배인 것은 밀도 4배와 맞는다(25m 그림자 거리 안 인스턴스 수). 그림자 CPU 경로가 다시 Near/Mid CPU 비용의 대부분(1.6~2.5 ms)이 되었다. 밀도를 더 올리면 잔디 그림자의 GPU 경로가 필요하다.
- 시작 거리 30m의 반비례 솎기는 이 랜드스케이프(256m) 크기에서는 줄이는 양이 적다. 남는 수가 반경 1m마다 2π·30·밀도로 일정하기 때문이다.

### C3 원거리 지형 색 연결 (2026-12-13 작성, 사용자 확인 완료)

- 결정 3대로 엔진 코드는 바꾸지 않았다. 잔디가 자라는 지형 레이어를 잔디 색 텍스처로 칠하면 컬링 밖과 솎기 사이로 보이는 지형이 잔디와 같은 색이 된다. Unreal·Unity도 지형 레이어와 잔디 색을 아티스트가 맞춘다.
- 색 근거: 카드 `MeadowGrassAlbedo.png`의 불투명 픽셀 평균 알베도 (0.168, 0.255, 0.063), `LandScapeLab/Layers/Grass` 레이어(Quixel grass_pe1jvwp0) 평균 (0.170, 0.247, 0.036). 이전 레이어 0(`BL_Layer_0`, Quixel soil)은 갈색이었다.
- GrassHill 생성기: 레이어 0을 `Grass.bamterrainlayer.json`으로 바꾸고, 사용자가 정한 밀도 4.0·크기 2.0을 기본값으로 넣었다.
- 확인할 것: Far 샷에서 잔디 끝과 지형의 색 경계가 보이지 않는다. Near·Mid에서 잔디가 바람에 함께 흔들린다(C1b 물결).
- 결과(사용자 확인): 바람 적용 정상. 솎기 틈으로 갈색이 비치지 않는다. 다만 지형과 잔디의 밝기·색 차이가 커서 컬링 경계가 보인다. 텍스처 자체 색 차이로 보고 현재 단계에서는 수용했다.
- 정정: 잔디 뿌리 색은 지형 레이어를 따르지 않았다. `GetFoliageTerrainLayerColor`(`TerrainSystem.cpp`)는 비압축 RGBA8/BGRA8 알베도만 읽고(기존 `shortcut:`), Quixel 레이어는 압축 DDS라 기본 레이어 색으로 대체된다. 이전 흙 레이어도 같은 이유로 대체색이었다.
- 마무리(2026-12-13): 사용자 실행으로 빌드와 전체 테스트(`TerrainDataCheck`의 C1 영역 분할·C2 솎기 검사 포함) 통과. C0~C3를 완료로 닫는다.
- 후속 후보(미착수): ① 텍스처 임포트 시 대표색을 저장해 압축 알베도에서도 뿌리 색과 원거리 색을 얻는다. ② 컬링 경계 부근 지형을 잔디 대표색으로 섞는 셰이더 경로. ③ 밀도 4 이상을 기본으로 쓰면 잔디 그림자의 GPU 경로(C2 결과의 그림자 CPU 1.6~2.5 ms).
- 기존 4단계의 "식생 셀과 분산 배치 예산"은 이 결정으로 대체한다.
- Notion 설계 결정: [16 · Model/Foliage](https://app.notion.com/p/43190b2f7c8f81479b4fc8a2a00d1dbc) 2026-12-13 절.

## 9. 모델 잔디 빌보드 진단 (2026-12-14)

- 계기: `rbojr` 모델 잔디에서 원거리 깜빡임, 메시와 빌보드 사이 띠, 흐린 근거리 잔디, 길쭉한 빌보드 3줄.
- 완료: 모델 식생에도 거리 솎기를 적용하고 확대 기준을 인스턴스 뿌리로 바꿨다(구현 기록 2026-12-13 항목). 사용자 확인으로 깜빡임이 줄었다.
- 원인 확인: 빌보드 텍스처는 A·B·C 3줄 아틀라스다. 엔진 생성 쿼드는 UV 전체를 쓰므로 세 줄이 겹친다. 업계에서 흔한 방식(변형 여러 개, 아틀라스 하나, 머티리얼 하나)이고 Quixel만의 특이점이 아니다. 변형 선택은 원본 카드 메시의 UV가 맡는다.
- `UseAuthoredLod2`는 변형별 한 줄을 정확히 쓰지만 원본 카드가 고정 방향이라 멀리서 대시·가로 띠로 보인다(F-6과 같은 원인).
- 후속안 (미착수, 사용자 결정 대기):
  - A(추천): 원본 LOD2 카드를 정점 셰이더에서 인스턴스 위쪽 축 기준으로 카메라를 향하게 돌린다. 모드 비트 하나와 셰이더 한 경로. 새 머티리얼 그래프는 필요 없다.
  - B: 원본 카드가 없는 에셋용으로 엔진 쿼드에 변형별 UV 영역을 둔다. 필요가 생길 때 검토한다.
- 미확인: 카드·근거리 잔디가 희게 뜨는 원인, 메시와 빌보드 사이 띠(A 적용 후 같은 위치에서 재확인).
- 사용성 문제: `BillboardDistance`가 `CullDistance − FadeDistance` 이상이면 변형 준비가 실패해 잔디 전체가 조용히 사라진다(`TerrainUtility.cpp` 검증). 인스펙터 제한이나 빌보드만 끄는 처리가 후보다.

## 10. 5단계 제작 경로 마감 (2026-12-16 완료)

- **구현**:
  - `MissingResourceRecovery.cpp`: `MISSING_RECOVERY_RESOURCE(FoliageTypeAsset)`를 추가해 `.bamfoliage.json` 누락 시 복구 모달에서 대체 식생 타입 지정·비우기를 지원한다.
  - `TerrainEditor.cpp` / `Editor.TerrainEditor.csv`: 식생 탭의 각 레이어 행에 상태별 액션 버튼을 추가했다. 타입이 연결된 레이어는 **[타입 편집]**으로 `FoliageTypeEditor`를 바로 열고, 인라인 규칙은 **[타입으로 변환]**으로 `.bamfoliage.json`을 저장한 뒤 `UseFoliageType = true`·`TypeHandle`을 단일 `SceneEditHistory` Undo/Redo 단위로 연결한다.
- **검증 (2026-12-16, 사용자 빌드·실환경 확인)**:
  - `x64-ninja-debug` 빌드 및 `TerrainDataCheck`·`SceneArchiveCheck` 통과.
  - 에디터 실환경에서 인라인 → 타입 변환 및 `Ctrl+Z`/`Ctrl+Y`, 타입 편집·핫리로드, 누락 리소스 복구 모달, 저장·재열기·PIE 및 패키징 Client 로드까지 4개 항목 모두 정상 동작 확인.
- **관찰 기록**: 디버그 에디터에서 `GrassHillModelFar` 실행 시 프레임 드랍 관찰(모델 잔디 GPU 비용 + 그림자 패스 CPU 개별 제출 + Debug 오버헤드). 최신 프레임 캡처 분석으로 후속 최적화 여부 판단.

## 11. 식생 그림자 GPU 인스턴싱 경로 (2026-12-16 완료)

- **배경**: `capture_20261216_172654.csv`(`GrassHillModelFar`, RTX 4090 Debug)에서 식생 그림자 패스가 CPU 개별 명령 4,984개(`FoliagePassSubmitCPUMs` 9.76 ms, `ShadowPass.CPU` 21.23 ms)를 생성하며 CPU 1등 병목이 되었다.
- **구현**:
  - `GpuDrivenGeometry::CullFoliage(..., bool isShadow = false)`: 그림자 패스 시 `shadowRange` 적용.
  - `Renderer::RenderFoliageBatches`: `ERenderPassType::Shadow` 판별 후 `activeRange`·`CullFoliage`·CPU 폴백에 `isShadow` 전달.
  - `Renderer::RenderShadowJob`: `hasFoliageCasters` 추가 및 각 광원 뷰(`renderShadowCasters`)에서 `RenderFoliageBatches` 실행.
  - `TerrainSystem::OnSubmit`: `Shadow` 패스도 GPU Driven 경로(`SubmitFoliage`)로 제출.
- **검증 (`capture_20261216_173701.csv`, RTX 4090 Debug, 300프레임, p50)**:
  - `Foliage.ShadowPass.CpuCommands`: 4,984 → **0** (GPU 배치 40개)
  - `FoliagePassSubmitCPUMs`: 9.76 ms → **0.054 ms** (-99.4%)
  - `Scene View_ShadowPass.CPU`: 21.23 ms → **8.88 ms** (-58.2%)
  - `TotalCPUMs`: 57.94 ms → **36.84 ms** (-36.4%), `DeltaMs`: 59.06 ms → **38.16 ms** (-35.4%).
  - 미확인: 동일 고정 카메라·Release 빌드에서의 `ShadowPass.GPU` 정밀 비교.
