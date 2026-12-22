# 모델 리소스 활용과 Foliage 다파트 메시 개선 계획

- 작성일: 2026-12-09
- 상태: M1·M2 코드 작성 중, 통합 빌드·실행 검증 대기. 외부 에셋 묶음 이식성도 미완료.
- 상위 진입점: [DevelopmentPriorities.md](../Roadmap/DevelopmentPriorities.md)
- 연관 문서:
  - [EnvironmentAndFoliageAdvancementPlan.md](EnvironmentAndFoliageAdvancementPlan.md) (Phase F4 Foliage GPU 인스턴싱·LOD·Billboard)
  - [InteractiveModelImportPreviewPlan.md](../Editor/InteractiveModelImportPreviewPlan.md) (모델 임포트, 메시 LOD 생성)
  - [TerrainLandscapeAdvancementPlan.md](TerrainLandscapeAdvancementPlan.md) (L5 식생 배치)

---

## 1. 목적

1. **Foliage가 여러 메시로 구성된 모델(예: 줄기 + 잎)을 하나의 식생 종류로 다루게 한다.** 배치 인스턴스 하나가 모든 파트를 함께 렌더링하고, 파트별 머티리얼·로컬 변환·LOD를 유지한다.
2. **Mesh · Material · Skeleton을 따로 받는 컴포넌트 대신 `Model`을 통째로 쓰는 방안을 마련한다.** 이번 문서의 구현 범위는 Foliage(정적 모델)까지이고, 일반 엔티티용 통째 사용은 검토 단계로 둔다.

## 2. 작업 전 코드 기준선 (2026-12-09 정적 확인)

이 절과 2.1절은 작업 전 상태다. 현재 진행 상황과 미완료 항목은 6절을 따른다.

| 영역 | 위치 | 현재 상태 |
|---|---|---|
| Model 리소스 | `Engine/Source/Model/Public/Model.h` | 노드 계층(`ModelNode`: `ParentIndex`, `LocalTransform`, `MeshIndices`), `Meshes`, `Materials`, `MeshMaterialIndices`, `Skeleton`, `Animations`, 메시별 LOD(`ModelMeshLOD`: LOD1/LOD2)를 보유 |
| Model 사용 경로 | `Engine/Source/World/Scene/Private/SceneModel.cpp` `Scene::InstantiateModelInternal` | 파트마다 엔티티를 만들고 `StaticMeshRendererComponent` / `SkinnedMeshRendererComponent`에 Mesh·Material·Skeleton 핸들을 복사한다. 스켈레탈 모델은 노드 엔티티 없이 메시 엔티티를 루트 직속에 만든다 |
| 원본과 복사본의 동기화 | `ModelInstanceComponent`, `ModelSourceComponent`(둘 다 HIDDEN), `RefreshLinkedModelParts` | 원본 Model이 바뀌면 복사된 핸들을 다시 맞춘다. `useModelMesh`/`useModelMaterial` 플래그로 오버라이드를 추적한다 |
| 렌더링 컴포넌트 | `StaticMeshRendererComponent`, `SkinnedMeshRendererComponent` | `Model`을 직접 참조하지 않는다. 스킨드는 `skeletonHandle`을 파트마다 중복 보유한다 |
| Foliage 레이어 | `Engine/Source/Terrain/Public/TerrainComponent.h` `TerrainFoliageLayer` | `ResourceHandle<Mesh> MeshHandle`, `MaterialHandle`, `Lod1MeshHandle`, `BillboardMaterialHandle` 각 하나 |
| Foliage 제출 | `Engine/Source/Terrain/Private/TerrainSystem.cpp` `RebuildFoliageDrawSources` | 레이어당 `FoliageDrawSource` 하나. `meshes[3]`/`materials[3]`은 **LOD 슬롯**(LOD0, LOD1, Billboard)이며 파트 목록이 아니다. 스킨드 메시(`IsSkinned()`)와 머티리얼 없는 레이어는 건너뛴다 |
| Foliage GPU 경로 | `Engine/Source/Render/GpuDriven/Public/FoliageRenderData.h`, `foliageCullCS` | 소스 단위로 인스턴스 버퍼, 컬링 디스패치, 간접 드로우를 만든다 |
| Mesh 구조 | `Engine/Source/Render/Mesh/Public/Mesh.h` | 서브메시·섹션 개념은 검색되지 않았다. Mesh 하나가 머티리얼 하나에 대응하고, 다중 머티리얼 모델은 여러 Mesh로 나뉜 `Model`로 표현된다(확인 필요: 임포터 동작) |

### 2.1 확인된 문제

| 등급 | 문제 | 근거 |
|---|---|---|
| 높음 | Foliage가 다파트 나무를 하나의 종류로 표현하지 못한다 | 레이어가 Mesh 하나와 Material 하나만 받는다. 줄기와 잎을 두 레이어로 나누면 인스턴스 위치가 달라져 잎이 줄기에서 떨어진다 |
| 보통 | 같은 LOD 개념이 세 곳에 따로 있다 | `ModelMeshLOD`(임포터 생성), `LODGroupComponent`, `TerrainFoliageLayer.Lod1MeshHandle`이 서로 연결되지 않아 Model의 LOD를 Foliage가 쓰지 못한다 |
| 보통 | Model 사용이 엔티티 인스턴스화에 묶여 있다 | 원본 Model과 복사된 컴포넌트 값이 공존해 동기화 코드가 필요하다 |
| 낮음 | `InstantiateModelInternal`이 Model에 머티리얼이 있어도 fallback `material`이 무효이면 `InvalidArgument`를 반환한다 | `SceneModel.cpp` 166행 |
| 낮음 | 스킨드 파트마다 `skeletonHandle`을 복제한다 | 파트가 모델의 스켈레톤과 어긋나는지 `ReplaceLinkedSkinnedPartMesh`가 따로 검사한다 |

## 3. 설계 방향 비교

| | 엔티티 파트 분해 (현재) | Model 직접 참조 |
|---|---|---|
| 장점 | 파트별 선택·머티리얼 교체·소켓 부착이 이미 동작 | 원본이 하나라 동기화 코드가 불필요. 엔티티를 만들 수 없는 곳(Foliage 인스턴스 수만 개)에서 사용 가능 |
| 한계 | Foliage 인스턴스를 엔티티로 만들 수 없다 | 파트별 편집(머티리얼 오버라이드, 개별 선택, 소켓)을 새로 설계해야 한다 |

**결정(권장안)**: 둘 중 하나로 전환하지 않는다. Foliage는 Model 직접 참조가 필수이고, 일반 엔티티는 엔티티 분해를 유지하되 같은 파트 목록을 공유하게 한 뒤 통째 사용을 따로 평가한다.

## 4. 단계별 계획

### M1: Model의 렌더 파트 목록 (공통 기반)

- **목표**: `Model`이 로드 후 정적 렌더링에 필요한 파트 목록을 제공한다.
- **내용**:
  - 파트마다 `Mesh`, 해석된 `MaterialInterface`(`MeshMaterialIndices` 적용), 노드 계층을 곱한 모델 로컬 행렬, 메시별 LOD1/LOD2를 담는다.
  - 새 데이터를 저장하지 않고 `Nodes`/`Meshes`/`Materials`에서 파생한다. 직렬화 형식을 바꾸지 않는다.
  - 스켈레톤이 있는 모델은 목록 대상에서 제외하거나 표시만 한다(스킨드는 M3에서 다룬다).
- **수정 후보**: `Model.h/.cpp`(`OnPostLoad`에서 계산, 접근자 추가)
- **완료 기준**: 다중 파트 정적 모델에서 파트 수·머티리얼·행렬이 노드 계층과 일치한다. 노드 순서가 부모가 앞에 오는 모델(`InstantiateModelInternal`의 `ParentIndex < i` 검사와 같은 전제)을 만족한다.
- **미검증 전제**: 노드 변환이 TRS로 표현되지 않는 경우(`TryAssignLocalMatrix` 실패)는 파트 행렬을 그대로 쓰므로 영향이 없는지 확인이 필요하다.

### M2: Foliage 레이어가 Model을 받는다

- **목표**: 레이어가 Model을 지정하면 인스턴스 하나가 모든 파트를 렌더링한다.
- **내용**:
  1. `TerrainFoliageLayer`에 `ResourceHandle<Model> ModelHandle`을 `ALLOW_MISSING`으로 추가한다. 유효하면 `MeshHandle`/`MaterialHandle`보다 우선하며, 기존 씬은 그대로 동작한다.
  2. `RebuildFoliageDrawSources`가 파트마다 `FoliageDrawSource`를 하나씩 만든다. 인스턴스 행렬은 `world × 인스턴스 로컬 × 파트 로컬`이다. `pickingData`의 인스턴스 번호는 모든 파트에서 같게 유지해 어느 파트를 선택해도 같은 나무가 선택된다.
  3. `MaterialHandle`은 선택적 오버라이드로 바꾼다. 현재는 `!material`이면 레이어를 건너뛴다(`TerrainSystem.cpp:607-608`).
  4. 파트별 LOD1은 `Model::GetMeshLOD`를 사용한다. 레이어의 `Lod1MeshHandle`은 `ModelHandle`이 없을 때만 유효하게 한다. Model 쪽 LOD가 있으면 그 값을 쓰고 Lod1 시작 거리는 레이어 값을 쓴다.
  5. 파트 소스의 인스턴스 버퍼는 먼저 파트 수만큼 복제한다. 측정에서 문제가 되면 버퍼를 공유하고 셰이더에서 파트 행렬을 곱하는 방식으로 바꾼다.
  6. **Billboard 처리**: 현재 Billboard는 소스 안의 LOD 슬롯이어서 줄기와 잎이 동시에 빌보드 하나로 바뀌는 것을 표현할 수 없다. 파트 소스는 빌보드 시작 거리에서 사라지게 하고, 그 거리부터 시작하는 빌보드 전용 소스를 하나 둔다. `FoliageDrawSource.range`에는 최대 거리만 있으므로 **최소 거리**가 필요하다.
  7. 컬링 반경은 파트 합집합 경계로 계산해 파트마다 사라지는 거리가 어긋나지 않게 한다.
- **수정 후보**: `TerrainComponent.h`, `TerrainSystem.cpp`, `FoliageRenderData.h`, `foliageCullCS`(최소 거리 지원 시), 터레인 에디터의 식생 레이어 UI, `Engine.csv` 로캘 키, `TerrainUtility.cpp`의 레이어 검증 경로(3225행 부근에서 `MeshHandle` 참조)
- **로캘**: 속성 표시 이름은 `Engine/Resources/Data/Localization/Engine.csv`에 행으로 추가한다. JSON 번역본은 직접 수정하지 않는다.
- **완료 기준**:
  - 줄기와 잎이 다른 머티리얼인 나무가 한 레이어로 같은 위치에서 렌더링된다.
  - 거리 컬링·페이드·LOD 전환에서 파트가 따로 사라지거나 튀지 않는다.
  - Scene View 피킹이 한 나무 단위로 동작한다.
  - 기존 단일 Mesh 레이어와 `TerrainDataCheck`의 결정적 인스턴스 생성 테스트가 계속 통과한다.
- **위험**: Billboard 전용 소스의 최소 거리 지원이 `foliageCullCS`까지 영향을 줄 수 있다. 그림자 패스의 LOD 선택(`SelectFoliageLods`의 `shadow` 경로)도 파트 소스마다 일관되어야 한다.

### M3: 일반 엔티티용 통째 사용 (검토 단계, 구현은 M2 결과 후 결정)

- **후보**: `ModelRendererComponent{ ModelHandle, 머티리얼 오버라이드 목록, castShadow ... }`. 렌더 시스템이 M1 파트 목록을 펼쳐 제출한다. 정적 모델부터 도입한다.
- **스킨드**: 컴포넌트가 스켈레톤을 한 번만 소유하게 해 파트별 중복을 없앤다.
- **영향 범위**: `MeshRenderSystem`, 애니메이터, 피킹, 그림자, 아웃라인, 인스펙터, 직렬화, 기존 `ModelInstanceComponent`/`ModelSourceComponent`와의 마이그레이션.
- **보류 조건**: 파트별 선택·머티리얼 오버라이드·소켓 요구가 정해지기 전에는 구현하지 않는다. 엔티티 분해 방식의 `InstantiateModelInternal` fallback 머티리얼 요구 같은 작은 정리(§2.1 낮음)는 별도 작업으로 한다.

## 5. 최초 확인 사항

아래는 계획 당시 질문이다. 현재 검증 상태는 6절을 따른다.

1. 나무 에셋이 실제로 `Model`로 임포트되고 줄기·잎이 별도 Mesh/머티리얼로 분리되어 있는가. 한 Mesh로 합쳐지면 M2의 필요성이 줄어든다.
2. 파트마다 머티리얼이 다른 대표 에셋 사례. M2의 Billboard·그림자 검증 대상으로 사용한다.
3. Foliage에 스킨드 모델(흔들리는 풀, 동물)이 필요한가. 현재 계획은 정적만 대상으로 한다.
4. `foliageCullCS`가 파트 소스 여러 개와 Billboard 전용 소스의 최소 거리를 지원하도록 바꾸는 비용(코드 미확인).
5. 파트 인스턴스 버퍼 복제의 메모리·디스패치 비용(측정 전).

## 6. 진행 상태

| 단계 | 상태 |
|---|---|
| M1 Model 렌더 파트 목록 | 코드 작성, 빌드·실행 검증 대기 |
| M2 Foliage 레이어 Model 지원 | 렌더링·선택 UI·임시 피킹 코드 작성, 통합 검증 대기 |
| M3 일반 엔티티용 Model 통째 사용 | 검토 (M2 결과 후 결정) |

### 작성된 코드와 검증 상태

- `Model::BuildRenderParts`는 노드 계층에서 메시·머티리얼·LOD·모델 로컬 행렬을 파생한다. 상주한 정적 모델을 대상으로 하며 파트 목록을 직렬화하지 않는다. 기본 파트의 LOD 슬롯과 같은 메시를 같은 모델 로컬 행렬에 연결한 노드는 기본 파트 목록에서 제외한다. 같은 메시를 다른 위치에 연결한 파트는 유지한다.
- `BL_Terrain`의 Quixel 잔디 모델은 A·B·C 기본 파트 3개와 그에 대응하는 LOD1·LOD2 노드 6개를 저장한다. 에셋의 메시 참조와 행렬을 대조한 결과 기본 파트는 3개다. Foliage는 기존 모델 LOD1 슬롯과 레이어에 별도 지정한 `BillboardMaterialHandle`을 사용한다. 한 배치에는 A·B·C 기본 파트가 함께 들어간다.
- Foliage는 모델 파트별 드로우와 공통 경계, LOD·빌보드, 공통 바람·수관 좌표 및 모델 선택 UI를 연결했다. 셰이더 상수 계약은 [BINDING_LAYOUT.md](../../Shader/BINDING_LAYOUT.md)를 따른다. 기존 단일 메시·카드와 CPU/GPU·그림자 경로의 회귀는 확인이 필요하다.
- 모델 배치 회전과 머티리얼 오버라이드를 적용한다. 정적·상주 리소스가 아닌 경우와 지원하지 않는 페이드·머티리얼 설정은 준비에 실패한다.
- 초기 Archive 컨텍스트·경로 및 일부 냉간 로드 단계는 사용자가 빌드·테스트 통과를 보고했다. 그 이후 누적된 묶음·Foliage 변경의 빌드, CTest, 셰이더 컴파일 및 UI/GPU 실행은 미검증이다. 작성된 회귀 사례는 통과 결과가 아니다.
- SampleTree는 구형 절대 참조를 갖고 있어 새 참조 기반만으로 자동 복구되지 않는다. 실제 모델 파트, 렌더링, 그림자·LOD·바람과 복사 후 재시작 흐름은 별도로 확인해야 한다.
- 중복 노드 수정 후 `BL_Terrain`에서 같은 카메라·밀도·스케일로 가까운 거리의 평면 카드 중복, 거리별 LOD와 별도 빌보드 전환을 확인한다. Geometry GPU 배치와 Shadow CPU 명령을 비교하고, 프레임 시간은 동일 조건에서 측정한다.

### 모델 변형 배치

- 식생 레이어의 `ModelHandle`에 모델을 지정하고 `Model Variants`에 변형을 등록한다. `BL_Terrain`의 잔디 모델은 각 `Model Root Node` 목록에서 `SM_rbojr_VarA`, `SM_rbojr_VarB`, `SM_rbojr_VarC`를 고른다. 목록은 모델 계층 경로를 보여 주고 렌더 가능한 파트가 없는 하위 계층을 제외한다. 선택은 원본 노드 키를 우선 저장하며 이전의 고유 노드 이름도 읽는다. 루트와 자식의 모델 로컬 변환을 유지한다.
- 한 레이어의 밀도로 배치 지점을 한 번 생성한 뒤 타일 좌표·배치 셀·레이어 시드에서 변형 하나를 결정한다. 모델/Lod1/빌보드가 같은 변형과 피킹 번호를 공유한다. 변형 목록이 비어 있는 기존 레이어는 전체 모델을 사용한다. 유효하지 않은 변형은 준비 단계에서 로그를 남기고 해당 드로우를 생략한다.
- 생성 쿼드는 변형의 `Billboard Material`에 단일 실루엣의 Masked Surface 재질을 지정한다. 비워 두면 모델 메시 LOD를 유지한다. 공용 아틀라스를 사용하는 원본 카드는 변형의 `UseAuthoredLod2`를 켠다. 이 경우 생성 쿼드 설정은 무시하고 [원본 LOD2 계약](LandscapeFoliageRestructurePlan.md#7-원본-lod2-카드-단계-2-2026-12-12)에 따라 모델 부착의 메시와 재질을 쓴다.
- 같은 시드·밀도·타일에서 배치를 다시 생성해 A·B·C 할당과 전체 배치 수를 비교한다. 카메라를 이동해 각 배치의 근거리 메시·LOD1·원거리 카드가 같은 변형인지 확인하고, 스플랫 재생성·씬 저장/재열기·피킹을 확인한다.
- 식생 탭과 인스펙터에서 같은 모델 노드가 검색되는지, LOD 전용 노드가 후보에서 빠지는지, 모델 변경으로 사라진 선택을 다시 지정할 수 있는지 확인한다. 좁은 폭에서 경로 축약과 툴팁을 확인하고 선택 후 Undo/Redo와 씬 재열기를 점검한다.

### 내장 바람과 그림자 배치 (2026-12-12, UR-01/02)

- 모델 파트와 빌보드는 내장 나무 바람을 켜도 공통 로컬 반경을 유지한다. 배치 시 스케일을 적용한 뒤 월드 공간에 8을 더한다. 현재 씬 바람 세기 2, 돌풍 배율 3, 난류 1에서 나무 변위 상한은 `6 × (0.85 + 0.22 × √(1 + 0.45²)) < 6.55`다. 입력 상한 또는 `foliageWind.hlsli` 변경 시 여유를 재검토한다. 그래프 변위가 미정인 경우에는 계속 음수 반경을 사용한다.
- 정적 그림자 드로우는 마스크 또는 전용 그림자 VS·PS를 쓰는 재질을 다른 재질과 합치지 않는다. 부모 재질에서 상속된 셰이더도 포함한다.
- 실행 확인 대기. `BL_Terrain`에서 같은 카메라·광원·해상도·시드·밀도로 CPU와 GPU 경로를 비교한다. 최대 바람에서 화면 가장자리와 그림자 캐스케이드를 지나며 파트 누락을 확인한다. 동일 메시의 기본 재질과 전용 그림자 재질을 번갈아 제출해 순서에 따라 그림자가 달라지지 않는지 확인한다. 프레임 시간 p50/p95, 그림자 드로우 수와 업로드 피크를 별도로 기록한다.

### 모델 로드와 그림자 CPU 비용 (2026-12-12, UR-02)

- 모델과 의존 리소스를 동기 로드한 뒤 모든 요청 모델 소스가 준비되면 준비 후 상태 해시를 저장한다. 준비 실패나 인스턴스 변환 오류가 있으면 기존처럼 준비 전 해시를 유지한다. 상태 변화가 없는 실패를 매 프레임 재시도하지 않는다. 모델 재질과 빌보드 재질의 블렌드·그래프 정보는 드로우 상태 해시로 추적한다.
- CPU 명령 생성 시 소스 AABB의 최근접점이 패스별 최대 거리보다 멀면 인스턴스 순회를 생략한다. 카메라가 없거나 거리가 무제한이거나 유효한 경계가 없으면 이 최적화를 적용하지 않는다.
- 정적 그림자 명령은 캐스케이드·큐브 면별로 순회한다. 같은 소스의 두 번째 명령에서 공통 경계가 완전히 안쪽 또는 바깥쪽이면 해당 판정을 재사용한다. 일부만 겹치면 개별 경계를 검사한다. 카메라 프러스텀으로 그림자 투사체를 미리 제거하지 않는다.
- 확인 대기. 첫 동기 로드 뒤 다른 변화가 없는 다음 프레임에 `RebuildFoliageDrawSources`가 재호출되지 않는지, 누락 의존성이 복구되면 다시 호출되는지 확인한다. 재질 블렌드만 변경할 때 배치 세대가 유지되는지 확인한다. 고정된 `BL_Terrain`에서 캐스케이드 경계·점광원 큐브 면·화면 밖 투사체를 비교한다. `FoliagePassSubmitCPUMs`는 명령 생성·제출 측정값이며 캐스케이드 순회 비용은 별도로 `RenderMeshes` CPU 프로파일에서 비교한다.

### 남은 작업과 확인

1. 묶음 머티리얼의 스냅샷·Undo/Redo·변경 버리기를 안전하게 지원한다. 현재는 편집을 피해야 한다.
2. 참조 출처가 사라질 수 있는 편집·복사 경로와 Save As·폴더 이동 정책을 확인하고, 파일 교체·이동·팩 게시 경쟁 및 실패 복구를 해결한 뒤에만 재저장 차단 해제를 검토한다.
3. 임포터에 자체 완결 묶음 출력을 연결하고 외부 텍스처, `.gltf` 동반 파일, 재임포트 원본과 전체 실패 복구를 처리한다. 구형 SampleTree 복구는 후보 확인·백업·실패 복구를 갖춘 별도 작업이다.
4. 사용자가 누적 변경을 빌드하고 JSON·BEVE, 참조 오류·경계 이탈, 이동 차단, BamPak 차단, 피킹과 셰이더 회귀를 실행한다. 에디터에서 단일 메시와 줄기·잎 모델의 LOD·빌보드·바람·그림자, GPU ID 선택 및 재생성 해제를 확인한다. 성능과 네트워크 파일시스템 동작은 별도 측정이 필요하다.

### 진행 중: 임시 개별 나무 선택

- GPU ID 피킹에서 모델 파트와 빌보드를 같은 나무로 식별한다. 선택한 배치의 원점에는 작은 상자 표시를 그린다.
- 선택은 읽기 전용 런타임 상태다. 식생 재생성·설정 변경, 지형 비활성화·숨김·삭제 시 무효화하며 저장하지 않는다. Ctrl 클릭은 기존 선택에 추가하고 중복 선택을 토글하지 않는다.
- 광선 피킹에는 개별 식생 선택이 없다. 모델 선택 UI를 리플렉션 리소스 피커에 연결했으며 사용성은 미검증이다.
- 구현은 빌드·셰이더 컴파일·자동 검사와 실제 CPU/GPU 드로우 및 뷰포트 조작 검증을 기다린다.

### 진행 중: 외부 에셋 묶음의 재저장

- 묶음 참조로 읽은 리소스 핸들에 원본 문서와 참조 경로를 기록하고 복사·이동 시 유지한다. 일반 참조는 출처 정보가 없다.
- 명시적인 아카이브 보존 모드에서 같은 문서의 출처와 현재 대상 경로가 일치하면 참조 종류를 직렬화한다. 다른 문서 출처, 대상 불일치와 신규 묶음 작성 모드의 동시 사용은 거부한다.
- 이 모드는 메모리 내 직렬화 기반일 뿐 안전한 파일 교체를 보장하지 않는다. 기존 묶음 문서의 재저장·덮어쓰기 차단은 유지되며 임포터 연결도 남아 있다.
- 공통 리소스 피커에서 같은 핸들을 다시 선택하면 출처를 유지하고, 다른 핸들로 교체하면 출처를 지운다. 다른 편집·복사·Undo/Redo 경로는 별도 확인이 필요하다.
- 묶음 참조를 가진 머티리얼은 현재 스냅샷 생성이 차단되어 Undo/Redo가 동작하지 않는다. 저장 요청은 그래프·셰이더 파일을 쓰기 전에 실패를 알리도록 했으며, 스냅샷과 버리기 복구 지원은 남아 있다.
- Archive의 임시 파일 교체는 저장 전 대상 검사와 교체 사이의 경쟁을 막지 못한다. 외부 변경·경로 교체 방지와 실패 복구를 해결하기 전에는 재저장 차단을 해제하지 않는다.
- 핸들 크기와 복사 비용이 증가한다. 성능과 빌드·실행 검사는 아직 확인하지 않았다.
